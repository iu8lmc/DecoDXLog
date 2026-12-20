#include "core/CqMarathon.h"
#include "core/CqMarathonEntityCodes.h"
#include "core/Bands.h"
#include "core/Maidenhead.h"
#include "core/Modes.h"
#include "core/LogTime.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <QSqlQuery>
#include <QSqlError>

namespace decolog::core::cqmarathon {

namespace {
bool rawMembersMatch(const QSqlDatabase& db,const QByteArray& raw,int parsedSize,QString* error)
{
    QSqlQuery members(db); members.prepare(QStringLiteral("SELECT count(*) FROM json_each(?)")); members.addBindValue(QString::fromUtf8(raw));
    if (!members.exec() || !members.next()) { if (error) *error=members.lastError().isValid()?members.lastError().text():QStringLiteral("cannot read ADIF extra fields"); return false; }
    if (members.value(0).toInt()!=parsedSize) { if (error) *error=QStringLiteral("ambiguous repeated ADIF fields"); return false; }
    return true;
}
}

ReviewAdif reviewAdif(const LogDatabase& database,int year,qint64 stationProfileId,const QString& expectedIdentity,const QByteArray& expectedFileIdentity)
{
    ReviewAdif out;
    if (!database.isOpen() || year<1900 || year>2200 || stationProfileId<=0) { out.error=QStringLiteral("Choose a valid year and station profile"); return out; }
    const auto fileValid = [&] { return database.fileIdentityMatchesOpen() &&
        (expectedFileIdentity.isEmpty() || database.openFileIdentity()==expectedFileIdentity); };
    if (!fileValid()) { out.error=QStringLiteral("Log file changed"); return out; }
    QSqlDatabase db=database.connection();
    if (!db.transaction()) { out.error=db.lastError().text(); return out; }
    if (!expectedIdentity.isEmpty() && database.identity()!=expectedIdentity) { db.rollback(); out.error=QStringLiteral("Log identity changed"); return out; }
    if (!database.stationProfile(stationProfileId)) { db.rollback(); out.error=QStringLiteral("Station profile unavailable"); return out; }
    QSqlQuery q(db); q.setForwardOnly(true);
    q.prepare(QStringLiteral("SELECT id,qso_datetime_on,qso_datetime_off,adif_extra FROM qso WHERE deleted=0 AND station_profile_id=? ORDER BY id")); q.addBindValue(stationProfileId);
    if (!q.exec()) { out.error=q.lastError().text(); db.rollback(); return out; }
    QList<qint64> ids; QList<QDateTime> starts,ends;
    while (q.next()) {
        auto timestamp=logtime::fromStoredQso(q.value(1).toString());
        const QString rawEnd=q.value(2).toString(); QDateTime end=logtime::fromStoredQso(rawEnd);
        bool hasEnd=!rawEnd.isEmpty();
        const QByteArray extra=q.value(3).toByteArray();
        if (!extra.isEmpty()) {
            QJsonParseError parseError; const auto document=QJsonDocument::fromJson(extra,&parseError);
            if (parseError.error!=QJsonParseError::NoError || !document.isObject()) { q.finish(); db.rollback(); out.error=QStringLiteral("Invalid ADIF extra fields"); return out; }
            if (!rawMembersMatch(db,extra,document.object().size(),&out.error)) { q.finish(); db.rollback(); return out; }
            QJsonObject fields; const auto raw=document.object();
            for (auto it=raw.constBegin();it!=raw.constEnd();++it) {
                const QString key=it.key().toUpper();
                if (fields.contains(key)) { q.finish(); db.rollback(); out.error=QStringLiteral("A QSO has ambiguous ADIF fields differing only by case"); return out; }
                fields.insert(key,it.value());
            }
            for (const char* key : {"QSO_DATE","TIME_ON","QSO_DATE_OFF","TIME_OFF"}) {
                const auto value=fields.value(QLatin1String(key));
                if (!value.isUndefined() && !value.isString()) { q.finish(); db.rollback(); out.error=QStringLiteral("Invalid ADIF timestamp field type"); return out; }
            }
            const auto applyTime=[&fields](QDateTime original,const char* dateKey,const char* timeKey) {
                QString date=original.isValid()?original.toUTC().toString(QStringLiteral("yyyyMMdd")):QString();
                QString time=original.isValid()?original.toUTC().toString(QStringLiteral("HHmmss")):QString();
                const auto dateValue=fields.value(QLatin1String(dateKey)),timeValue=fields.value(QLatin1String(timeKey));
                if (!dateValue.isUndefined()) date=dateValue.toString();
                if (!timeValue.isUndefined()) time=timeValue.toString();
                return logtime::fromStoredQso(LogDatabase::isoFromAdif(date,time));
            };
            if (fields.contains(QStringLiteral("QSO_DATE")) || fields.contains(QStringLiteral("TIME_ON"))) timestamp=applyTime(timestamp,"QSO_DATE","TIME_ON");
            if (fields.contains(QStringLiteral("QSO_DATE_OFF")) || fields.contains(QStringLiteral("TIME_OFF"))) {
                hasEnd=true;
                const bool implicitDate=rawEnd.isEmpty() && !fields.contains(QStringLiteral("QSO_DATE_OFF")) && fields.contains(QStringLiteral("TIME_OFF"));
                end=applyTime(implicitDate ? timestamp : end,"QSO_DATE_OFF","TIME_OFF");
                if (implicitDate && end.isValid() && timestamp.isValid() && end<timestamp) end=end.addDays(1);
            }
        }
        if (!timestamp.isValid()) { ++out.invalidTimestamp; continue; }
        if (timestamp.toUTC().date().year()==year) {
            if (hasEnd && !end.isValid()) { q.finish(); db.rollback(); out.error=QStringLiteral("A selected QSO has an invalid end timestamp"); return out; }
            if (end.isValid() && end<timestamp) { q.finish(); db.rollback(); out.error=QStringLiteral("A selected QSO ends before it starts"); return out; }
            ids.append(q.value(0).toLongLong()); starts.append(timestamp.toUTC()); ends.append(end.isValid()?end.toUTC():QDateTime());
        }
    }
    if (q.lastError().isValid()) { out.error=q.lastError().text(); q.finish(); db.rollback(); return out; }
    q.finish();
    if (ids.isEmpty()) { db.rollback(); out.error=QStringLiteral("No QSO found for this profile and year"); return out; }
    QString exportError;
    const QByteArray bytes=database.exportAdifChecked(ids,false,{},&exportError);
    if (!exportError.isEmpty() || bytes.isEmpty()) { db.rollback(); out.error=exportError.isEmpty() ? QStringLiteral("Could not export selected QSO") : exportError; return out; }
    auto parsed=adif::parse(bytes);
    if (parsed.invalidFieldLength || parsed.unterminatedTag || parsed.conflictingRecordFields || parsed.records.size()!=ids.size()) {
        db.rollback(); out.error=QStringLiteral("Could not export all selected QSO"); return out;
    }
    for (qsizetype i=0;i<parsed.records.size();++i) {
        auto& record=parsed.records[i];
        record.set(QStringLiteral("QSO_DATE"),starts[i].toString(QStringLiteral("yyyyMMdd"))); record.set(QStringLiteral("TIME_ON"),starts[i].toString(QStringLiteral("HHmmss")));
        if (ends[i].isValid()) { record.set(QStringLiteral("QSO_DATE_OFF"),ends[i].toString(QStringLiteral("yyyyMMdd"))); record.set(QStringLiteral("TIME_OFF"),ends[i].toString(QStringLiteral("HHmmss"))); }
        for (const char* field:{"QSO_DATE","TIME_ON","CALL","BAND","MODE"})
            if (record.value(QLatin1String(field)).trimmed().isEmpty()) { db.rollback(); out.error=QStringLiteral("A selected QSO is missing an ADIF field required by the submission tool"); return out; }
    }
    if (!fileValid()) { db.rollback(); out.error=QStringLiteral("Log file changed"); return out; }
    if (!db.rollback()) { out.error=db.lastError().text(); return out; }
    if (!fileValid()) { out.error=QStringLiteral("Log file changed"); return out; }
    out.bytes=adif::writeDocument(parsed); out.count=ids.size(); return out;
}

namespace {
QString normalizedCategory(const QString& value)
{
    return value.trimmed().toLower();
}
const QSet<QString>& supportedBands()
{
    static const QSet<QString> bands{QStringLiteral("160m"),QStringLiteral("80m"),QStringLiteral("60m"),QStringLiteral("40m"),
        QStringLiteral("30m"),QStringLiteral("20m"),QStringLiteral("17m"),QStringLiteral("15m"),QStringLiteral("12m"),QStringLiteral("10m"),QStringLiteral("6m")};
    return bands;
}

bool categoryMatches(const Entry& entry, const QString& category)
{
    const QString c = normalizedCategory(category);
    if (c.isEmpty() || c == QLatin1String("mixed")) return true;
    const QString mode = entry.mode.trimmed();
    if (mode.isEmpty()) return false;
    const QString group = mode.compare(QStringLiteral("DSB"), Qt::CaseInsensitive) == 0
        ? QStringLiteral("PHONE") : modes::groupFor(mode);
    if (c == QLatin1String("cw")) return group == QLatin1String("CW");
    if (c == QLatin1String("phone")) return group == QLatin1String("PHONE");
    if (c == QLatin1String("digital")) return group == QLatin1String("DATA");
    if (c.startsWith(QLatin1String("mode:"))) {
        const QString wanted=c.mid(5).toUpper();
        const QString effective=entry.submode.trimmed().isEmpty()?mode.toUpper():entry.submode.trimmed().toUpper();
        if (wanted==QLatin1String("SSB")) return effective==QLatin1String("SSB") || effective==QLatin1String("USB") || effective==QLatin1String("LSB");
        return effective==wanted;
    }
    return false;
}
bool knownMarathonMode(const QString& value)
{
    static const QSet<QString> known=[] {
        QSet<QString> result{QStringLiteral("SSB"),QStringLiteral("PHONE"),QStringLiteral("DSB"),QStringLiteral("CWR"),
            QStringLiteral("DIGITALVOICE"),QStringLiteral("DSTAR"),QStringLiteral("C4FM"),QStringLiteral("DMR"),
            QStringLiteral("ARDOP"),QStringLiteral("CHIP"),QStringLiteral("CLO"),QStringLiteral("DYNAMIC"),QStringLiteral("DOMINO"),
            QStringLiteral("FAX"),QStringLiteral("FSK441"),QStringLiteral("ISCAT"),QStringLiteral("JT4"),QStringLiteral("JT6M"),
            QStringLiteral("JT44"),QStringLiteral("MT63"),QStringLiteral("OPERA"),QStringLiteral("PAC"),QStringLiteral("PAX"),
            QStringLiteral("PKT"),QStringLiteral("PSK"),QStringLiteral("PSK2K"),QStringLiteral("Q15"),QStringLiteral("QRA64"),
            QStringLiteral("ROS"),QStringLiteral("RTTYM"),QStringLiteral("ATV"),QStringLiteral("T10"),QStringLiteral("THOR"),
            QStringLiteral("THRB"),QStringLiteral("TOR"),QStringLiteral("V4"),QStringLiteral("WINMOR")};
        for (const auto& mode : modes::all()) result.insert(mode.name.toUpper());
        return result;
    }();
    return known.contains(value.trimmed().toUpper());
}
}

bool Result::isValid(QString* error) const
{
    if (rules.year < 1900 || rules.year > 2200) {
        if (error) *error = QStringLiteral("invalid CQ DX Marathon edition year");
        return false;
    }
    if (!QStringList{QStringLiteral("mixed"), QStringLiteral("cw"), QStringLiteral("phone"), QStringLiteral("digital"),
                     QStringLiteral("mode:ft8"), QStringLiteral("mode:ft4"), QStringLiteral("mode:ft2"),
                     QStringLiteral("mode:rtty"), QStringLiteral("mode:ssb")}
            .contains(normalizedCategory(rules.category))) {
        if (error) *error = QStringLiteral("unsupported CQ DX Marathon category");
        return false;
    }
    if (rules.maxPerEntity < 1 || rules.maxPerEntity > 10) {
        if (error) *error = QStringLiteral("invalid CQ DX Marathon entity limit");
        return false;
    }
    if (rules.year==2026 && rules.maxPerEntity!=1) {
        if (error) *error=QStringLiteral("2026 CQ DX Marathon requires one candidate per entity");
        return false;
    }
    if (!rules.band.trimmed().isEmpty() && !supportedBands().contains(rules.band.trimmed().toLower())) {
        if (error) *error=QStringLiteral("unsupported CQ DX Marathon band filter");
        return false;
    }
    return true;
}

Result select(const QList<Entry>& entries, const Rules& rules)
{
    Result result;
    result.rules = rules;
    QString error;
    if (!result.isValid(&error)) {
        result.exclusions << error;
        return result;
    }
    QList<Entry> sorted = entries;
    std::stable_sort(sorted.begin(), sorted.end(), [](const Entry& a, const Entry& b) {
        if (a.timestamp != b.timestamp) return a.timestamp < b.timestamp;
        return a.qsoId < b.qsoId;
    });
    QHash<int, int> entityCount;
    QSet<int> zones;
    for (const Entry& entry : sorted) {
        if (!entry.timestamp.isValid() || entry.timestamp.timeSpec()==Qt::LocalTime) {
            result.exclusions << QStringLiteral("QSO %1: valid UTC timestamp required").arg(entry.qsoId); continue;
        }
        if (entry.timestamp.toUTC().date().year() != rules.year) {
            result.exclusions << QStringLiteral("QSO %1: outside edition year").arg(entry.qsoId);
            continue;
        }
        if (entry.qsoId <= 0 || entry.call.trimmed().isEmpty()) {
            result.exclusions << QStringLiteral("QSO %1: missing required identity").arg(entry.qsoId);
            continue;
        }
        if (rules.stationProfileId > 0 && entry.stationProfileId != rules.stationProfileId) {
            result.exclusions << QStringLiteral("QSO %1: outside selected station profile").arg(entry.qsoId);
            continue;
        }
        if (rules.year==2026 && entry.mode.trimmed().isEmpty()) {
            result.exclusions << QStringLiteral("QSO %1: missing recorded mode").arg(entry.qsoId); continue;
        }
        if (rules.year==2026 && !knownMarathonMode(entry.mode)) {
            if (normalizedCategory(rules.category)!=QLatin1String("mixed")) {
                result.exclusions << QStringLiteral("QSO %1: unrecognised mode classification; review before single-mode selection").arg(entry.qsoId); continue;
            }
            result.warnings << QStringLiteral("QSO %1: unrecognised mode %2; review classification and eligibility").arg(entry.qsoId).arg(entry.mode);
        }
        if (!categoryMatches(entry, rules.category)) {
            result.exclusions << QStringLiteral("QSO %1: category mismatch").arg(entry.qsoId);
            continue;
        }
        if (!rules.band.trimmed().isEmpty() && entry.band.trimmed().compare(rules.band.trimmed(),Qt::CaseInsensitive)!=0) {
            result.exclusions << QStringLiteral("QSO %1: band mismatch").arg(entry.qsoId); continue;
        }
        if (rules.year==2026) {
            if (!supportedBands().contains(entry.band.trimmed().toLower())) {
                result.exclusions << QStringLiteral("QSO %1: outside supported 2026 bands").arg(entry.qsoId); continue;
            }
            const QString prop=entry.propMode.trimmed().toUpper();
            if (!entry.satName.trimmed().isEmpty() && prop!=QLatin1String("SAT")) {
                result.exclusions << QStringLiteral("QSO %1: inconsistent satellite metadata; review propagation mode").arg(entry.qsoId);
                continue;
            }
            static const QSet<QString> assisted{QStringLiteral("RPT"),QStringLiteral("ECH"),QStringLiteral("IRL"),QStringLiteral("INTERNET"),QStringLiteral("SAT")};
            if (assisted.contains(prop)) {
                result.exclusions << QStringLiteral("QSO %1: recorded propagation %2; relay or assisted path requires review").arg(entry.qsoId).arg(prop);
                continue;
            }
            // ADIF 3.1.8 propagation values that do not themselves denote a
            // satellite or relay. An unfamiliar value cannot establish that
            // the path meets the edition's restrictions.
            static const QSet<QString> direct{QStringLiteral("AS"),QStringLiteral("AUE"),QStringLiteral("AUR"),QStringLiteral("BS"),
                QStringLiteral("EME"),QStringLiteral("ES"),QStringLiteral("F2"),QStringLiteral("FAI"),QStringLiteral("GWAVE"),
                QStringLiteral("ION"),QStringLiteral("LOS"),QStringLiteral("MS"),QStringLiteral("RS"),QStringLiteral("TEP"),QStringLiteral("TR")};
            if (!prop.isEmpty() && !direct.contains(prop)) {
                result.exclusions << QStringLiteral("QSO %1: unrecognised propagation %2; review recorded path").arg(entry.qsoId).arg(prop.left(80));
                continue;
            }
            const QString call=entry.call.trimmed().toUpper();
            if (call.endsWith(QLatin1String("/AM"))) {
                result.exclusions << QStringLiteral("QSO %1: aeronautical mobile designation").arg(entry.qsoId); continue;
            }
            if (call.endsWith(QLatin1String("/MM"))) {
                result.exclusions << QStringLiteral("QSO %1: maritime mobile designation; location requires review").arg(entry.qsoId); continue;
            }
        }
        if (entry.invalidFrequency) {
            result.warnings << QStringLiteral("QSO %1: invalid recorded frequency; review band").arg(entry.qsoId);
        } else if (entry.frequencyMhz) {
            double low=0,high=0;
            if (bands::edges(entry.band,&low,&high) && (*entry.frequencyMhz<low || *entry.frequencyMhz>high))
                result.warnings << QStringLiteral("QSO %1: recorded frequency %2 MHz outside recorded band %3; review both fields")
                                       .arg(entry.qsoId).arg(QString::number(*entry.frequencyMhz,'g',12)).arg(entry.band);
        }
        const QString ownGrid=entry.myGrid.trimmed().toUpper();
        if (entry.invalidExtra) ++result.locationInvalid;
        else if (ownGrid.isEmpty()) ++result.locationMissing;
        else if (ownGrid.size()<4 || !maidenhead::toLatLon(ownGrid)) ++result.locationInvalid;
        else if (!result.locationGrids.contains(ownGrid.left(4))) result.locationGrids << ownGrid.left(4);
        if (entry.cqZone >= 1 && entry.cqZone <= 40) result.zoneAlternatives << entry;
        const bool newZone = entry.cqZone >= 1 && entry.cqZone <= 40 && !zones.contains(entry.cqZone);
        if (newZone) {
            result.zoneCandidates << entry;
            zones.insert(entry.cqZone);
        }
        if (entry.dxcc <= 0) {
            if (!newZone) result.exclusions << QStringLiteral("QSO %1: no recorded entity or new valid zone").arg(entry.qsoId);
            continue;
        }
        Entry candidate = entry;
        candidate.entityCode = entry.dxcc;
        candidate.entityBasis = QStringLiteral("recorded DXCC; special regions may require review");
        if (rules.year == 2026) {
            // CQ DX Marathon entity list v1.1, published 2025-11-18. REGION
            // values are meaningful only in combination with their parent DXCC.
            struct Special { int dxcc; const char* region; int code; };
            static constexpr Special special[] = {{206,"IV",901},{279,"SI",902},{248,"AI",903},
                                                   {248,"SY",904},{259,"BI",905},{390,"ET",906}};
            const QString region = entry.region.trimmed().toUpper();
            for (const auto& item : special) {
                if (entry.dxcc == item.dxcc && region == QLatin1String(item.region)) {
                    candidate.entityCode = item.code;
                    candidate.entityBasis = QStringLiteral("recorded DXCC and REGION %1").arg(region);
                    break;
                }
            }
            if (entry.dxcc >= 901 && entry.dxcc <= 906)
                candidate.entityBasis = QStringLiteral("recorded Marathon special code; verify source");
            if (!std::binary_search(detail::publishedEntityCodes.begin(), detail::publishedEntityCodes.end(), candidate.entityCode)) {
                result.exclusions << QStringLiteral("QSO %1: entity code %2 not in published list v1.1; zone considered independently")
                                         .arg(entry.qsoId).arg(candidate.entityCode);
                continue;
            }
            if (entry.cqZone >= 1 && entry.cqZone <= 40) {
                const auto it = std::lower_bound(detail::publishedEntityCodes.begin(), detail::publishedEntityCodes.end(), candidate.entityCode);
                const auto index = static_cast<std::size_t>(it - detail::publishedEntityCodes.begin());
                if ((detail::publishedZoneMasks[index] & (std::uint64_t{1} << (entry.cqZone - 1))) == 0)
                    result.warnings << QStringLiteral("QSO %1: CQ zone %2 is not listed for entity %3 in v1.1; review recorded data")
                                           .arg(entry.qsoId).arg(entry.cqZone).arg(candidate.entityCode);
            }
        }
        result.entityAlternatives << candidate;
        if (entityCount.value(candidate.entityCode) >= rules.maxPerEntity) {
            if (!newZone)
                result.exclusions << QStringLiteral("QSO %1: entity limit reached and no new valid zone").arg(entry.qsoId);
            continue;
        }
        result.selected << candidate;
        ++entityCount[candidate.entityCode];
    }
    result.locationGrids.sort();
    if (result.locationGrids.size()>1)
        result.warnings << QStringLiteral("Multiple recorded own grid squares (%1); verify single operating location and grid boundaries").arg(result.locationGrids.join(QStringLiteral(", ")));
    return result;
}

bool applyReviewChoices(Result& result, const QList<qint64>& entityIds, const QList<qint64>& zoneIds, QString* error)
{
    const auto resolve = [](const QList<Entry>& original, const QList<Entry>& alternatives,
                            const QList<qint64>& ids, bool entity, QList<Entry>& chosen) {
        if (ids.size()!=original.size()) return false;
        QHash<qint64,Entry> byId;
        for (const auto& entry : alternatives) byId.insert(entry.qsoId,entry);
        QHash<int,int> expected, actual;
        for (const auto& entry : original) ++expected[entity ? entry.entityCode : entry.cqZone];
        QSet<qint64> seen;
        for (qint64 id : ids) {
            if (id<=0 || seen.contains(id) || !byId.contains(id)) return false;
            seen.insert(id);
            const Entry entry=byId.value(id);
            ++actual[entity ? entry.entityCode : entry.cqZone];
            chosen << entry;
        }
        return expected==actual;
    };
    QList<Entry> entities,zones;
    if (!resolve(result.selected,result.entityAlternatives,entityIds,true,entities) ||
        !resolve(result.zoneCandidates,result.zoneAlternatives,zoneIds,false,zones)) {
        if (error) *error=QStringLiteral("Reviewed choices are no longer eligible or do not preserve entity and zone coverage");
        return false;
    }
    result.selected=entities; result.zoneCandidates=zones; result.reviewed=true;
    return true;
}

bool restoreReviewChoices(Result& result, const QJsonObject& file, const QString& expectedSnapshot, QString* error)
{
    const auto fail=[&]() { if (error) *error=QStringLiteral("Review file does not match the current log and preview"); return false; };
    if (expectedSnapshot.isEmpty() || file.value(QStringLiteral("previewSnapshot")).toString()!=expectedSnapshot ||
        file.value(QStringLiteral("format")).toString()!=QLatin1String("decodxlog-cq-marathon-1") ||
        file.value(QStringLiteral("selectionKind")).toString()!=QLatin1String("reviewed") ||
        file.value(QStringLiteral("edition")).toInt(-1)!=result.rules.year ||
        file.value(QStringLiteral("category")).toString()!=normalizedCategory(result.rules.category) ||
        file.value(QStringLiteral("band")).toString()!=result.rules.band.trimmed().toLower() ||
        file.value(QStringLiteral("maxPerEntity")).toInt(-1)!=result.rules.maxPerEntity ||
        file.value(QStringLiteral("stationProfileId")).toDouble(-1)!=double(result.rules.stationProfileId)) return fail();
    const auto ids=[](const QJsonValue& value,QList<qint64>& out) {
        if (!value.isArray()) return false;
        for (const auto& item : value.toArray()) {
            if (!item.isObject()) return false;
            const auto raw=item.toObject().value(QStringLiteral("qsoId"));
            if (!raw.isDouble()) return false;
            const double number=raw.toDouble();
            if (!std::isfinite(number) || number<1 || number>9007199254740991.0 || std::floor(number)!=number) return false;
            out << static_cast<qint64>(number);
        }
        return true;
    };
    QList<qint64> entities,zones;
    if (!ids(file.value(QStringLiteral("selected")),entities) || !ids(file.value(QStringLiteral("zoneCandidates")),zones)) return fail();
    return applyReviewChoices(result,entities,zones,error);
}

QList<Entry> loadEntries(const LogDatabase& db, QString* error)
{
    QList<Entry> entries;
    QSqlQuery query(db.connection());
    query.setForwardOnly(true);
    if (!query.exec(QStringLiteral(
            "SELECT id, call, dxcc, cqz, band, mode, qso_datetime_on, station_profile_id, adif_extra, prop_mode, sat_name, freq, submode "
            "FROM qso WHERE deleted = 0 ORDER BY qso_datetime_on, id"))) {
        if (error) *error = query.lastError().text();
        return {};
    }
    while (query.next()) {
        Entry entry;
        entry.qsoId = query.value(0).toLongLong();
        entry.call = query.value(1).toString();
        entry.dxcc = query.value(2).toInt();
        entry.cqZone = query.value(3).toInt();
        entry.band = query.value(4).toString();
        entry.mode = query.value(5).toString();
        entry.submode = query.value(12).toString();
        const auto timestamp=logtime::fromStoredQso(query.value(6).toString());
        if (timestamp.isValid()) entry.timestamp=timestamp;
        entry.stationProfileId = query.value(7).toLongLong();
        entry.propMode=query.value(9).toString(); entry.satName=query.value(10).toString();
        if (!query.value(11).isNull()) {
            bool ok=false; const double mhz=query.value(11).toDouble(&ok);
            if (!ok || !std::isfinite(mhz) || mhz<=0) entry.invalidFrequency=true;
            else entry.frequencyMhz=mhz;
        }
        const QByteArray extra=query.value(8).toByteArray();
        if (!extra.isEmpty()) {
            QJsonParseError parseError; const auto doc=QJsonDocument::fromJson(extra,&parseError);
            if (parseError.error!=QJsonParseError::NoError || !doc.isObject()) entry.invalidExtra=true;
            else {
                QString rawError;
                if (!rawMembersMatch(db.connection(),extra,doc.object().size(),&rawError)) {
                    if (error) *error=QStringLiteral("QSO %1: %2").arg(entry.qsoId).arg(rawError); return {};
                }
                QJsonObject object; const auto raw=doc.object();
                for (auto it=raw.constBegin();it!=raw.constEnd();++it) {
                    const QString key=it.key().toUpper();
                    if (object.contains(key)) { if (error) *error=QStringLiteral("QSO %1: ambiguous ADIF fields differing only by case").arg(entry.qsoId); return {}; }
                    object.insert(key,it.value());
                }
                for (const char* name : {"PROP_MODE","SAT_NAME","CALL","BAND","MODE","SUBMODE","DXCC","CQZ","FREQ","QSO_DATE","TIME_ON"}) {
                    const auto value=object.value(QLatin1String(name));
                    if (!value.isUndefined() && !value.isString()) {
                        if (error) *error=QStringLiteral("QSO %1: invalid Marathon field type").arg(entry.qsoId);
                        return {};
                    }
                }
                const auto overrideString=[&object](const char* name,QString& target) {
                    const auto value=object.value(QLatin1String(name)); if (!value.isUndefined()) target=value.toString();
                };
                overrideString("PROP_MODE",entry.propMode); overrideString("SAT_NAME",entry.satName);
                overrideString("CALL",entry.call); overrideString("BAND",entry.band); overrideString("MODE",entry.mode); overrideString("SUBMODE",entry.submode);
                for (const auto pair : {qMakePair("DXCC",&entry.dxcc),qMakePair("CQZ",&entry.cqZone)}) {
                    const auto value=object.value(QLatin1String(pair.first));
                    if (!value.isUndefined()) { bool ok=false; const int parsed=value.toString().toInt(&ok); *pair.second=ok ? parsed : 0; }
                }
                const auto frequency=object.value(QStringLiteral("FREQ"));
                if (!frequency.isUndefined()) {
                    bool ok=false; const double mhz=frequency.toString().toDouble(&ok);
                    entry.invalidFrequency=!ok || !std::isfinite(mhz) || mhz<=0;
                    entry.frequencyMhz=entry.invalidFrequency ? std::optional<double>{} : std::optional<double>{mhz};
                }
                if (object.contains(QStringLiteral("QSO_DATE")) || object.contains(QStringLiteral("TIME_ON"))) {
                    QString date=entry.timestamp.isValid() ? entry.timestamp.toUTC().toString(QStringLiteral("yyyyMMdd")) : QString();
                    QString time=entry.timestamp.isValid() ? entry.timestamp.toUTC().toString(QStringLiteral("HHmmss")) : QString();
                    overrideString("QSO_DATE",date); overrideString("TIME_ON",time);
                    entry.timestamp=logtime::fromStoredQso(LogDatabase::isoFromAdif(date,time));
                }
                const auto grid=object.value(QStringLiteral("MY_GRIDSQUARE"));
                entry.region=object.value(QStringLiteral("REGION")).toString();
                if (!grid.isUndefined() && !grid.isString()) entry.invalidExtra=true;
                else entry.myGrid=grid.toString();
            }
        }
        entries << entry;
    }
    return entries;
}

QJsonDocument Result::toJson() const
{
    QJsonArray qsos;
    const auto row = [](const Entry& entry) {
        QJsonObject object{{QStringLiteral("qsoId"), static_cast<double>(entry.qsoId)},
                                {QStringLiteral("call"), entry.call},
                                {QStringLiteral("dxcc"), entry.dxcc},
                                {QStringLiteral("region"), entry.region},
                                {QStringLiteral("myGrid"), entry.myGrid},
                                {QStringLiteral("entityCode"), entry.entityCode},
                                {QStringLiteral("entityBasis"), entry.entityBasis},
                                {QStringLiteral("cqZone"), entry.cqZone},
                                {QStringLiteral("band"), entry.band},
                                {QStringLiteral("mode"), entry.mode},
                                {QStringLiteral("timestamp"), entry.timestamp.toUTC().toString(Qt::ISODateWithMs)}};
        if (!entry.propMode.isEmpty()) object.insert(QStringLiteral("propMode"),entry.propMode);
        if (!entry.submode.isEmpty()) object.insert(QStringLiteral("submode"),entry.submode);
        if (!entry.satName.isEmpty()) object.insert(QStringLiteral("satName"),entry.satName);
        if (entry.frequencyMhz) object.insert(QStringLiteral("frequencyMhz"),*entry.frequencyMhz);
        if (entry.invalidFrequency) object.insert(QStringLiteral("invalidFrequency"),true);
        return object;
    };
    for (const Entry& entry : selected) qsos.append(row(entry));
    QJsonArray zones;
    for (const Entry& entry : zoneCandidates) zones.append(row(entry));
    QJsonArray entityAlternativesJson, zoneAlternativesJson;
    for (const Entry& entry : entityAlternatives) entityAlternativesJson.append(row(entry));
    for (const Entry& entry : zoneAlternatives) zoneAlternativesJson.append(row(entry));
    QJsonArray exclusions;
    for (const QString& value : this->exclusions) exclusions.append(value);
    QJsonArray warnings;
    for (const QString& value : this->warnings) warnings.append(value);
    QJsonObject object{{QStringLiteral("format"), QStringLiteral("decodxlog-cq-marathon-1")},
                                     {QStringLiteral("edition"), rules.year},
                                     {QStringLiteral("selectionKind"), reviewed ? QStringLiteral("reviewed") : QStringLiteral("automatic")},
                                     {QStringLiteral("exclusionsScope"), QStringLiteral("automatic selection")},
                                     {QStringLiteral("category"), normalizedCategory(rules.category)},
                                     {QStringLiteral("maxPerEntity"), rules.maxPerEntity},
                                     {QStringLiteral("stationProfileId"), static_cast<double>(rules.stationProfileId)},
                                     {QStringLiteral("selected"), qsos},
                                     {QStringLiteral("zoneCandidates"), zones},
                                     {QStringLiteral("entityAlternatives"), entityAlternativesJson},
                                     {QStringLiteral("zoneAlternatives"), zoneAlternativesJson},
                                     {QStringLiteral("locationGrids"), QJsonArray::fromStringList(locationGrids)},
                                     {QStringLiteral("locationMissing"), locationMissing},
                                     {QStringLiteral("locationInvalid"), locationInvalid},
                                     {QStringLiteral("entityListVersion"), rules.year == 2026 ? QStringLiteral("DX Marathon v1.1; list as of 2023") : QString()},
                                     {QStringLiteral("officialRulesVerified"), false},
                                     {QStringLiteral("warnings"), warnings},
                                     {QStringLiteral("exclusions"), exclusions}};
    if (!rules.band.trimmed().isEmpty()) object.insert(QStringLiteral("band"),rules.band.trimmed().toLower());
    return QJsonDocument(object);
}

} // namespace decolog::core::cqmarathon
