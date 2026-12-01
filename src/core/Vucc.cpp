#include "core/Vucc.h"
#include "core/Maidenhead.h"
#include "core/LogTime.h"
#include "core/Bands.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonParseError>
#include <QDateTime>
#include <QCoreApplication>
#include <QRegularExpression>
#include <QSqlError>
#include <QSqlQuery>
#include <algorithm>
#include <cmath>
#include <utility>

namespace decolog::core::vucc {

namespace {
QString norm(const QString& value) { return value.trimmed().toUpper(); }

bool validLocator(const QString& grid)
{
    const QString value = norm(grid);
    return value.size() >= 4 && maidenhead::toLatLon(value).has_value();
}

std::optional<double> adifCoordinate(const QString& text, bool latitude)
{
    static const QRegularExpression pattern(QStringLiteral("^([NSEW])(\\d{3}) (\\d{2}\\.\\d{3})$"));
    const auto match=pattern.match(norm(text)); if (!match.hasMatch()) return {};
    const QChar direction=match.captured(1).at(0);
    if (latitude ? (direction!=QLatin1Char('N') && direction!=QLatin1Char('S'))
                 : (direction!=QLatin1Char('E') && direction!=QLatin1Char('W'))) return {};
    const int degrees=match.captured(2).toInt(), maximum=latitude ? 90 : 180;
    const double minutes=match.captured(3).toDouble();
    if (degrees>maximum || minutes>=60 || (degrees==maximum && minutes>0)) return {};
    const double magnitude=degrees+minutes/60.0;
    return (direction==QLatin1Char('S') || direction==QLatin1Char('W')) ? -magnitude : magnitude;
}
// Conservative enclosing path radius for a locator: using 112 km per
// degree for both latitude and longitude overestimates its WGS84 extent.
double locatorRadiusKm(const QString& locator)
{
    const int n=norm(locator).size();
    if (n==4) return 112.0*1.5;
    if (n==6) return 112.0*1.5/24.0;
    if (n==8) return 112.0*1.5/240.0;
    return -1.0;
}
QStringList boundaryGrids(const QString& text, const QString& primary)
{
    const QStringList values = norm(text).split(QLatin1Char(','), Qt::KeepEmptyParts);
    if (values.size() != 2 && values.size() != 4)
        return {};
    constexpr int longitudeCells = 180 * 24;
    struct Rectangle { int x, y, size; };
    QSet<QString> unique;
    QList<Rectangle> rectangles;
    QStringList result;
    const QString normalizedPrimary = norm(primary);
    bool primaryMatches = normalizedPrimary.isEmpty();
    if (!primaryMatches && !validLocator(normalizedPrimary))
        return {};
    for (const QString& part : values) {
        const QString grid = part.trimmed();
        if ((grid.size() != 4 && grid.size() != 6) || !validLocator(grid) || unique.contains(grid))
            return {};
        unique.insert(grid);
        int x = ((grid[0].unicode() - 'A') * 10 + grid[2].digitValue()) * 24;
        int y = ((grid[1].unicode() - 'A') * 10 + grid[3].digitValue()) * 24;
        const int size = grid.size() == 6 ? 1 : 24;
        if (grid.size() == 6) {
            x += grid[4].unicode() - 'A';
            y += grid[5].unicode() - 'A';
        }
        if (!rectangles.isEmpty()) {
            const int origin = rectangles.first().x;
            if (x - origin > longitudeCells / 2) x -= longitudeCells;
            if (x - origin < -longitudeCells / 2) x += longitudeCells;
        }
        rectangles.append({x, y, size});
        result.append(grid.left(4));
        const int common = qMin(int(normalizedPrimary.size()), int(grid.size()));
        if (common >= 4 && normalizedPrimary.left(common) == grid.left(common))
            primaryMatches = true;
    }
    if (!primaryMatches)
        return {};
    if (rectangles.size() == 2) {
        const auto a = rectangles[0], b = rectangles[1];
        const bool verticalEdge = (a.x + a.size == b.x || b.x + b.size == a.x)
                                  && qMax(a.y, b.y) < qMin(a.y + a.size, b.y + b.size);
        const bool horizontalEdge = (a.y + a.size == b.y || b.y + b.size == a.y)
                                    && qMax(a.x, b.x) < qMin(a.x + a.size, b.x + b.size);
        if (!verticalEdge && !horizontalEdge)
            return {};
    } else {
        int minUpperX = rectangles.first().x + rectangles.first().size;
        int minUpperY = rectangles.first().y + rectangles.first().size;
        int maxLowerX = rectangles.first().x, maxLowerY = rectangles.first().y;
        for (const auto& r : rectangles) {
            maxLowerX = qMax(maxLowerX, r.x); maxLowerY = qMax(maxLowerY, r.y);
            minUpperX = qMin(minUpperX, r.x + r.size); minUpperY = qMin(minUpperY, r.y + r.size);
        }
        if (maxLowerX != minUpperX || maxLowerY != minUpperY)
            return {};
        QSet<int> quadrants;
        for (const auto& r : rectangles) {
            const int xSide = r.x == maxLowerX ? 1 : r.x + r.size == maxLowerX ? 0 : -1;
            const int ySide = r.y == maxLowerY ? 1 : r.y + r.size == maxLowerY ? 0 : -1;
            if (xSide < 0 || ySide < 0)
                return {};
            quadrants.insert(xSide + 2 * ySide);
        }
        if (quadrants.size() != 4)
            return {};
    }
    result.removeDuplicates();
    return result;
}
}

bool validGrid4(const QString& grid)
{
    static const QRegularExpression pattern(QStringLiteral("^[A-R]{2}[0-9]{2}$"));
    return pattern.match(norm(grid)).hasMatch();
}

int initialThreshold(const QString& scope,const QString& band)
{
    if (scope==QLatin1String("satellite")) return 100;
    if (scope!=QLatin1String("terrestrial")) return 0;
    const QString b=norm(band);
    if (b==QLatin1String("6M") || b==QLatin1String("2M")) return 100;
    if (b==QLatin1String("1.25M") || b==QLatin1String("70CM")) return 50;
    if (b==QLatin1String("33CM") || b==QLatin1String("23CM")) return 25;
    if (b==QLatin1String("13CM")) return 10;
    static const QSet<QString> higher{QStringLiteral("9CM"),QStringLiteral("6CM"),QStringLiteral("3CM"),QStringLiteral("1.25CM"),
        QStringLiteral("6MM"),QStringLiteral("4MM"),QStringLiteral("2.5MM"),QStringLiteral("2MM"),QStringLiteral("1MM")};
    return higher.contains(b) ? 5 : 0;
}

bool Result::isValid(QString* error) const
{
    if (rules.target < 1 || rules.target > 10000) {
        if (error) *error = QStringLiteral("invalid VUCC target");
        return false;
    }
    if (rules.scope != QLatin1String("terrestrial") && rules.scope != QLatin1String("satellite")) {
        if (error) *error = QStringLiteral("invalid VUCC scope"); return false;
    }
    if (rules.scope == QLatin1String("terrestrial") && rules.band.trimmed().isEmpty()) {
        if (error) *error = QStringLiteral("VUCC band is required");
        return false;
    }
    if (initialThreshold(rules.scope,rules.band)==0 && !(rules.scope==QLatin1String("terrestrial") && norm(rules.band)==QLatin1String("SUBMM"))) {
        if (error) *error=QStringLiteral("Band is not in the supported VUCC band list"); return false;
    }
    return true;
}

Result select(const QList<Entry>& entries, const Rules& rules, const QMap<QString,qint64>& preferred, const QMap<QString,int>& offsets,
              const QMap<qint64,QPair<QString,int>>& groundedAeronautical)
{
    Result result;
    result.rules = rules;
    result.alternativeOffsets = offsets;
    QString error;
    if (!result.isValid(&error)) {
        result.exclusions << error;
        return result;
    }
    const QDateTime evaluatedAt = QDateTime::currentDateTimeUtc();
    QSet<QString> grids;
    QMap<QString,qsizetype> selectedIndex;
    QList<Entry> sorted = entries;
    std::stable_sort(sorted.begin(), sorted.end(), [](const Entry& a, const Entry& b) {
        return a.qsoId < b.qsoId;
    });
    for (const Entry& entry : sorted) {
        const bool grounded = !entry.qsoUuid.isEmpty() && entry.qsoRevision > 0 &&
            groundedAeronautical.contains(entry.qsoId) &&
            groundedAeronautical.value(entry.qsoId) == qMakePair(entry.qsoUuid,entry.qsoRevision);
        if (norm(entry.call).split(QLatin1Char('/')).contains(QStringLiteral("AM")) && !grounded) {
            result.exclusions << QStringLiteral("QSO %1: aeronautical mobile callsign requires review; contacts in flight are not eligible").arg(entry.qsoId);
            continue;
        }
        if ((!entry.myGrid.trimmed().isEmpty() && !validLocator(entry.myGrid)) ||
            (!entry.myGrids.trimmed().isEmpty() && boundaryGrids(entry.myGrids, entry.myGrid).isEmpty())) {
            result.exclusions << QStringLiteral("QSO %1: invalid or inconsistent operating locator data").arg(entry.qsoId);
            continue;
        }
        const QStringList candidates = entry.grids.trimmed().isEmpty()
            ? (validLocator(entry.grid) ? QStringList{norm(entry.grid).left(4)} : QStringList{})
            : boundaryGrids(entry.grids, entry.grid);
        if (entry.qsoId <= 0 || candidates.isEmpty()) {
            result.exclusions << QStringLiteral("QSO %1: invalid or inconsistent grid data").arg(entry.qsoId);
            continue;
        }
        const auto timestamp=QDateTime::fromString(entry.qsoUtc,Qt::ISODateWithMs);
        if (!timestamp.isValid() || timestamp.timeSpec()==Qt::LocalTime) {
            result.exclusions << QStringLiteral("QSO %1: valid UTC timestamp required").arg(entry.qsoId); continue;
        }
        if (timestamp.toUTC() > evaluatedAt) {
            result.exclusions << QStringLiteral("QSO %1: timestamp is in the future; review clock and date").arg(entry.qsoId); continue;
        }
        if (timestamp.toUTC().date()<QDate(1983,1,1)) {
            result.exclusions << QStringLiteral("QSO %1: before 1983-01-01 UTC").arg(entry.qsoId); continue;
        }
        const QString propagation=norm(entry.propMode), satelliteName=norm(entry.satName);
        if (!satelliteName.isEmpty() && propagation!=QLatin1String("SAT")) {
            result.exclusions << QStringLiteral("QSO %1: inconsistent satellite metadata; review propagation mode").arg(entry.qsoId); continue;
        }
        const bool viaSatellite=propagation==QLatin1String("SAT");
        // ADIF RPT includes repeaters/transponders, but does not establish
        // whether a particular device is active. Internet-assisted paths also
        // cannot be treated as ordinary direct radio contacts without review.
        static const QSet<QString> assisted{QStringLiteral("RPT"),QStringLiteral("ECH"),QStringLiteral("IRL"),QStringLiteral("INTERNET")};
        if (!viaSatellite && assisted.contains(propagation)) {
            result.exclusions << QStringLiteral("QSO %1: repeater or network-assisted propagation %2 needs review").arg(entry.qsoId).arg(propagation);
            continue;
        }
        if ((rules.scope==QLatin1String("satellite")) != viaSatellite) {
            result.exclusions << QStringLiteral("QSO %1: propagation scope mismatch").arg(entry.qsoId); continue;
        }
        if (!viaSatellite && !entry.rxFrequency.trimmed().isEmpty()) {
            bool ok=false; const double frequency=entry.rxFrequency.trimmed().toDouble(&ok);
            if (!ok || !std::isfinite(frequency) || frequency<=0) {
                result.exclusions << QCoreApplication::translate("Vucc", "QSO %1: invalid receive frequency needs review").arg(entry.qsoId); continue;
            }
            const QString frequencyBand=bands::fromMhz(frequency);
            if (frequencyBand.isEmpty()) {
                result.exclusions << QCoreApplication::translate("Vucc", "QSO %1: unrecognized receive frequency needs review").arg(entry.qsoId); continue;
            }
            if ((!entry.rxBand.trimmed().isEmpty() && norm(entry.rxBand)!=norm(frequencyBand)) || norm(entry.band)!=norm(frequencyBand)) {
                result.exclusions << QCoreApplication::translate("Vucc", "QSO %1: recorded crossband or inconsistent receive frequency needs review").arg(entry.qsoId); continue;
            }
        }
        if (!viaSatellite && !entry.rxBand.trimmed().isEmpty() && norm(entry.band)!=norm(entry.rxBand)) {
            result.exclusions << QStringLiteral("QSO %1: recorded crossband contact needs review").arg(entry.qsoId); continue;
        }
        if (!viaSatellite && norm(entry.band) != norm(rules.band)) {
            result.exclusions << QStringLiteral("QSO %1: band mismatch").arg(entry.qsoId);
            continue;
        }
        if (!rules.account.trimmed().isEmpty() && norm(entry.account) != norm(rules.account)) {
            result.exclusions << QStringLiteral("QSO %1: account mismatch").arg(entry.qsoId);
            continue;
        }
        if (!rules.site.trimmed().isEmpty() && norm(entry.site) != norm(rules.site)) {
            result.exclusions << QStringLiteral("QSO %1: operating site mismatch").arg(entry.qsoId);
            continue;
        }
        if (!entry.confirmed || entry.evidence.trimmed().isEmpty()) {
            result.exclusions << QStringLiteral("QSO %1: confirmation evidence required").arg(entry.qsoId);
            continue;
        }
        QStringList accepted, other;
        for (const auto& item : entry.evidence.split(QLatin1Char(','),Qt::SkipEmptyParts)) {
            const QString service=item.trimmed().toLower();
            if (service.isEmpty()) continue;
            QStringList& target=(service==QLatin1String("lotw") || service==QLatin1String("card")) ? accepted : other;
            if (!target.contains(service)) target.append(service);
        }
        accepted.sort(); other.sort();
        if (accepted.isEmpty()) {
            result.exclusions << QStringLiteral("QSO %1: unsupported confirmation sources: %2").arg(entry.qsoId).arg(other.join(QStringLiteral(", ")));
            continue;
        }
        for (const QString& grid : candidates) {
            Entry credited = entry;
            credited.grid = grid;
            QJsonArray compared;
            for (const auto& value : entry.lotwGridObservations) {
                QJsonObject observation=value.toObject();
                const QString observed=observation.value(QStringLiteral("grid")).toString();
                const QString reported=observation.value(QStringLiteral("vuccGrids")).toString();
                const QStringList observedGrids=reported.trimmed().isEmpty()
                    ? (validLocator(observed) ? QStringList{norm(observed).left(4)} : QStringList{})
                    : boundaryGrids(reported,observed);
                observation.insert(QStringLiteral("comparison"), observedGrids.isEmpty() ? QStringLiteral("unusable")
                    : observedGrids.contains(grid) ? QStringLiteral("included") : QStringLiteral("different"));
                compared.append(observation);
            }
            credited.lotwGridObservations=compared;
            credited.evidence=accepted.join(QLatin1Char(',')); credited.otherEvidence=other.join(QLatin1Char(','));
            credited.classification=viaSatellite ? (satelliteName.isEmpty() ? QStringLiteral("satellite-name-missing") : QStringLiteral("satellite"))
                : propagation.isEmpty() ? QStringLiteral("terrestrial-unreported") : QStringLiteral("terrestrial");
            if (grids.contains(grid)) {
                const int index=result.alternativeCounts[grid]++;
                auto& alternatives=result.alternatives[grid];
                const bool replace=preferred.value(grid,0)==entry.qsoId;
                const Entry& omitted=replace ? result.eligible[selectedIndex.value(grid)] : credited;
                if (index>=qMax(0,offsets.value(grid,0)) && alternatives.size()<10)
                    alternatives.append({omitted.qsoId,omitted.qsoUuid,omitted.qsoRevision,omitted.qsoUtc,omitted.evidence,omitted.call});
                result.exclusions << QStringLiteral("QSO %1: GRID4 %2 already selected").arg(omitted.qsoId).arg(grid);
                if (replace) result.eligible[selectedIndex.value(grid)]=credited;
                continue;
            }
            selectedIndex.insert(grid,result.eligible.size());
            result.eligible << credited;
            grids.insert(grid);
        }
    }
    // Compare unique reported locator areas, not assumed exact positions.
    // Bound quadratic work and report explicitly when the screen is partial.
    const bool vhf=rules.scope==QLatin1String("satellite") || QSet<QString>{QStringLiteral("6M"),QStringLiteral("2M"),QStringLiteral("1.25M"),QStringLiteral("70CM"),QStringLiteral("33CM"),QStringLiteral("23CM")}.contains(norm(rules.band));
    result.siteDistanceLimitKm=vhf ? 200.0 : 0.3;
    struct Site { QString grid; qint64 qsoId; maidenhead::LatLon center; double radius; };
    constexpr int maxSiteLocators=500;
    QList<Site> sites; QSet<qint64> inspected; QSet<QString> uniqueLocators;
    for (const auto& entry : std::as_const(result.eligible)) {
        if (inspected.contains(entry.qsoId)) continue;
        inspected.insert(entry.qsoId);
        QString own=norm(entry.myGrid);
        if (own.isEmpty() && !entry.myGrids.trimmed().isEmpty()) own=norm(entry.myGrids.split(QLatin1Char(',')).first());
        auto center=maidenhead::toLatLon(own); double radius=locatorRadiusKm(own);
        QString siteKey=own, label=own;
        const bool hasCoordinates=!entry.myLat.trimmed().isEmpty() || !entry.myLon.trimmed().isEmpty();
        if (hasCoordinates) {
            const auto lat=adifCoordinate(entry.myLat,true), lon=adifCoordinate(entry.myLon,false);
            bool compatible=lat && lon;
            if (compatible && !own.isEmpty()) {
                const QString coordinateGrid=maidenhead::fromLatLon(*lat,*lon,own.size());
                compatible=coordinateGrid==own;
            }
            if (compatible) {
                center=maidenhead::LatLon{*lat,*lon};
                // ADIF precision is thousandths of a minute. Use 10 m per
                // point only as an explicit assumption, not proof of accuracy.
                radius=0.01; siteKey=QStringLiteral("coord:")+norm(entry.myLat)+QLatin1Char('|')+norm(entry.myLon);
                label=QStringLiteral("%1 %2").arg(norm(entry.myLat),norm(entry.myLon));
            } else ++result.siteCoordinateProblemCount;
        }
        if (!center || radius<0) { ++result.siteMissingCount; continue; }
        if (uniqueLocators.contains(siteKey)) continue;
        uniqueLocators.insert(siteKey);
        if (sites.size()<maxSiteLocators) sites.append({label,entry.qsoId,*center,radius});
    }
    result.siteUniqueLocators=uniqueLocators.size(); result.siteComparedLocators=sites.size();
    result.siteScreenTruncated=result.siteUniqueLocators>result.siteComparedLocators;
    if (!sites.isEmpty()) { result.siteAnchorGrid=sites.first().grid; result.siteAnchorQsoId=sites.first().qsoId; }
    for (qsizetype i=0;i<sites.size();++i) for (qsizetype j=i+1;j<sites.size();++j) {
        const auto& a=sites[i]; const auto& b=sites[j];
        // Conservative spherical lower bound and enclosing cell radii.
        const double lower=qMax(0.0,maidenhead::distanceKm(a.center,b.center)*0.99-a.radius-b.radius);
        if (lower<=result.siteDistanceLimitKm) continue;
        ++result.siteDistantCount;
        if (result.siteDistanceWarnings.size()<10)
            result.siteDistanceWarnings << QStringLiteral("QSO %1 (%2) and QSO %3 (%4): conservative lower bound %5 km exceeds %6 km; review sites")
                .arg(a.qsoId).arg(a.grid).arg(b.qsoId).arg(b.grid).arg(lower,0,'f',1).arg(result.siteDistanceLimitKm,0,'f',1);
    }
    return result;
}

QList<Entry> loadEntries(const LogDatabase& db, QString* error)
{
    if (error) error->clear();
    QList<Entry> entries;
    QSqlQuery query(db.connection());
    query.setForwardOnly(true);
    if (!query.exec(QStringLiteral(
            "SELECT q.id, q.gridsquare, q.band, IFNULL(p.award_account, ''), "
            "IFNULL(p.operating_location, ''), "
            "EXISTS(SELECT 1 FROM qsl_status s WHERE s.qso_id = q.id AND (UPPER(TRIM(s.rcvd)) = 'Y' OR (LOWER(TRIM(s.service)) = 'card' AND UPPER(TRIM(s.rcvd)) = 'V'))), "
            "(SELECT group_concat(s.service, ',') FROM qsl_status s WHERE s.qso_id = q.id AND (UPPER(TRIM(s.rcvd)) = 'Y' OR (LOWER(TRIM(s.service)) = 'card' AND UPPER(TRIM(s.rcvd)) = 'V'))), "
            "IFNULL(q.adif_extra, ''), IFNULL(q.prop_mode,''), IFNULL(q.sat_name,''), IFNULL(q.band_rx,''), q.qso_datetime_on, "
            "(SELECT json_group_array(json_object('grid',grid,'vuccGrids',vucc_grids,'observedAt',observed_at,'sourceQsoId',source_id)) "
            "FROM (SELECT o.grid,o.vucc_grids,o.observed_at,o.qso_id AS source_id FROM lotw_grid_observation o "
            "WHERE o.id IN (SELECT id FROM lotw_grid_observation WHERE qso_id=q.id UNION "
            "SELECT observation_id FROM lotw_grid_observation_link WHERE qso_id=q.id) ORDER BY o.id DESC LIMIT 3)), "
            "(SELECT COUNT(*) FROM lotw_grid_observation o WHERE o.id IN (SELECT id FROM lotw_grid_observation WHERE qso_id=q.id UNION "
            "SELECT observation_id FROM lotw_grid_observation_link WHERE qso_id=q.id)), q.uuid, q.revision, q.call, q.freq_rx "
            "FROM qso q LEFT JOIN station_profile p ON p.id = q.station_profile_id "
            "WHERE q.deleted = 0 AND (IFNULL(q.gridsquare, '') <> '' OR EXISTS(SELECT 1 FROM json_each("
            "CASE WHEN json_valid(q.adif_extra) THEN q.adif_extra ELSE '{}' END) "
            "WHERE upper(key) IN ('VUCC_GRIDS','GRIDSQUARE'))) ORDER BY q.id"))) {
        if (error) *error = query.lastError().text();
        return {};
    }
    while (query.next()) {
        Entry entry;
        entry.qsoId = query.value(0).toLongLong();
        entry.grid = query.value(1).toString();
        entry.band = query.value(2).toString();
        entry.account = query.value(3).toString();
        entry.site = query.value(4).toString();
        entry.confirmed = query.value(5).toBool();
        entry.evidence = query.value(6).toString();
        entry.propMode=query.value(8).toString(); entry.satName=query.value(9).toString(); entry.rxBand=query.value(10).toString();
        entry.qsoUtc=query.value(11).toString();
        // Database legacy QSO timestamps without a zone are UTC wall time.
        // Inputs passed directly to select() still require an explicit zone.
        QDateTime recorded=QDateTime::fromString(entry.qsoUtc,Qt::ISODateWithMs);
        if (recorded.isValid() && recorded.timeSpec()==Qt::LocalTime) {
            recorded=logtime::fromStoredQso(entry.qsoUtc);
            entry.qsoUtc=recorded.toString(Qt::ISODateWithMs);
            if (recorded.time().msec()==0) entry.qsoUtc=recorded.toString(Qt::ISODate);
        }
        const auto observations=QJsonDocument::fromJson(query.value(12).toByteArray());
        if (!observations.isArray()) { if (error) *error=QStringLiteral("Cannot read LoTW grid observations"); return {}; }
        entry.lotwGridObservations=observations.array(); entry.lotwGridObservationCount=query.value(13).toInt();
        entry.qsoUuid=query.value(14).toString(); entry.qsoRevision=query.value(15).toInt(); entry.call=query.value(16).toString();
        entry.rxFrequency=query.value(17).toString();
        const QByteArray extra = query.value(7).toByteArray();
        if (!extra.isEmpty()) {
            QJsonParseError parseError;
            const QJsonDocument doc = QJsonDocument::fromJson(extra, &parseError);
            if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
                if (error) *error = QStringLiteral("QSO %1: invalid ADIF extra data").arg(entry.qsoId);
                return {};
            }
            QSqlQuery members(db.connection()); members.prepare(QStringLiteral("SELECT key FROM json_each(?)")); members.addBindValue(QString::fromUtf8(extra));
            if (!members.exec()) { if (error) *error=members.lastError().text(); return {}; }
            QSet<QString> seen;
            while (members.next()) {
                const QString key=members.value(0).toString().toUpper();
                if (seen.contains(key)) { if (error) *error=QCoreApplication::translate("Vucc", "QSO %1: ambiguous ADIF extra fields").arg(entry.qsoId); return {}; }
                seen.insert(key);
            }
            if (members.lastError().isValid()) { if (error) *error=members.lastError().text(); return {}; }
            QJsonObject object;
            const auto rawObject=doc.object();
            for (auto it=rawObject.constBegin(); it!=rawObject.constEnd(); ++it) object.insert(it.key().toUpper(),it.value());
            const QJsonValue grids = object.value(QStringLiteral("VUCC_GRIDS"));
            const QJsonValue myGrids = object.value(QStringLiteral("MY_VUCC_GRIDS"));
            const QJsonValue myGrid = object.value(QStringLiteral("MY_GRIDSQUARE"));
            const QJsonValue grid = object.value(QStringLiteral("GRIDSQUARE"));
            if ((!grids.isUndefined() && !grids.isString()) || (!myGrids.isUndefined() && !myGrids.isString()) ||
                (!myGrid.isUndefined() && !myGrid.isString()) || (!grid.isUndefined() && !grid.isString())) {
                if (error) *error = QStringLiteral("QSO %1: invalid VUCC grid field type").arg(entry.qsoId);
                return {};
            }
            entry.grids = grids.toString();
            if (!grid.isUndefined()) entry.grid=grid.toString();
            entry.myGrids = myGrids.toString();
            entry.myGrid = myGrid.toString();
            for (const auto* name : {"BAND", "PROP_MODE", "SAT_NAME", "BAND_RX", "FREQ_RX", "QSO_DATE", "TIME_ON", "CALL", "MY_LAT", "MY_LON"}) {
                const auto value=object.value(QLatin1String(name));
                if (!value.isUndefined() && !value.isString()) {
                    if (error) *error=QStringLiteral("QSO %1: invalid VUCC field type").arg(entry.qsoId);
                    return {};
                }
            }
            const auto overrideValue=[&object](const char* name,QString& value) {
                const auto v=object.value(QLatin1String(name)); if (!v.isUndefined()) value=v.toString();
            };
            overrideValue("MY_LAT",entry.myLat); overrideValue("MY_LON",entry.myLon);
            overrideValue("CALL",entry.call); overrideValue("BAND",entry.band); overrideValue("PROP_MODE",entry.propMode);
            overrideValue("SAT_NAME",entry.satName); overrideValue("BAND_RX",entry.rxBand);
            overrideValue("FREQ_RX",entry.rxFrequency);
            if (object.contains(QStringLiteral("QSO_DATE")) || object.contains(QStringLiteral("TIME_ON"))) {
                const auto original=logtime::fromStoredQso(entry.qsoUtc);
                QString date=original.isValid() ? original.toString(QStringLiteral("yyyyMMdd")) : QString();
                QString time=original.isValid() ? original.toString(QStringLiteral("HHmmss")) : QString();
                overrideValue("QSO_DATE",date); overrideValue("TIME_ON",time);
                entry.qsoUtc=LogDatabase::isoFromAdif(date,time);
            }
        }
        if (entry.grid.trimmed().isEmpty() && entry.grids.trimmed().isEmpty())
            continue;
        entries << entry;
    }
    if (query.lastError().isValid()) { if (error) *error=query.lastError().text(); return {}; }
    return entries;
}

QJsonDocument Result::toJson() const
{
    QJsonArray rows;
    for (const Entry& entry : eligible) {
        QJsonArray choices;
        for (const auto& alternative : alternatives.value(entry.grid))
            choices.append(QJsonObject{{QStringLiteral("qsoId"),static_cast<double>(alternative.qsoId)},
                {QStringLiteral("qsoUuid"),alternative.qsoUuid},{QStringLiteral("qsoRevision"),alternative.qsoRevision},
                {QStringLiteral("qsoUtc"),alternative.qsoUtc},{QStringLiteral("evidence"),alternative.evidence},{QStringLiteral("call"),alternative.call}});
        rows.append(QJsonObject{{QStringLiteral("alternatives"),choices},{QStringLiteral("alternativeCount"),alternativeCounts.value(entry.grid)},{QStringLiteral("alternativeOffset"),alternativeOffsets.value(entry.grid)},{QStringLiteral("qsoId"), static_cast<double>(entry.qsoId)},
                                {QStringLiteral("qsoUuid"),entry.qsoUuid}, {QStringLiteral("qsoRevision"),entry.qsoRevision}, {QStringLiteral("call"),entry.call},
                                {QStringLiteral("grid4"), entry.grid},
                                {QStringLiteral("gridEvidence"), QStringLiteral("local-qso-unverified")},
                                {QStringLiteral("lotwGridObservations"), entry.lotwGridObservations},
                                {QStringLiteral("lotwGridObservationCount"), entry.lotwGridObservationCount},
                                {QStringLiteral("band"), entry.band},
                                {QStringLiteral("account"), entry.account},
                                {QStringLiteral("site"), entry.site},
                                {QStringLiteral("reportedVuccGrids"), entry.grids},
                                {QStringLiteral("reportedMyVuccGrids"), entry.myGrids},
                                {QStringLiteral("reportedMyGrid"), entry.myGrid},
                                {QStringLiteral("reportedMyLat"),entry.myLat},{QStringLiteral("reportedMyLon"),entry.myLon},
                                {QStringLiteral("evidence"), entry.evidence},
                                {QStringLiteral("otherEvidence"), entry.otherEvidence},
                                {QStringLiteral("propMode"),entry.propMode},{QStringLiteral("satName"),entry.satName},
                                {QStringLiteral("rxBand"),entry.rxBand},{QStringLiteral("classification"),entry.classification},{QStringLiteral("qsoUtc"),entry.qsoUtc}});
    }
    QJsonArray exclusions;
    for (const auto& value : this->exclusions) exclusions.append(value);
    return QJsonDocument(QJsonObject{{QStringLiteral("format"), QStringLiteral("decodxlog-vucc-1")},
                                     {QStringLiteral("officialRulesVerified"), officialRulesVerified},
                                     {QStringLiteral("siteDistanceLimitKm"),siteDistanceLimitKm},
                                     {QStringLiteral("siteAnchorGrid"),siteAnchorGrid},{QStringLiteral("siteAnchorQsoId"),static_cast<double>(siteAnchorQsoId)},
                                     {QStringLiteral("siteMissingCount"),siteMissingCount},{QStringLiteral("siteCoordinateProblemCount"),siteCoordinateProblemCount},{QStringLiteral("siteDistantCount"),siteDistantCount},
                                     {QStringLiteral("siteUniqueLocators"),siteUniqueLocators},{QStringLiteral("siteComparedLocators"),siteComparedLocators},
                                     {QStringLiteral("siteScreenTruncated"),siteScreenTruncated},
                                     {QStringLiteral("siteDistanceWarnings"),QJsonArray::fromStringList(siteDistanceWarnings)},
                                     {QStringLiteral("account"), rules.account},
                                     {QStringLiteral("site"), rules.site},
                                     {QStringLiteral("band"), rules.band},
                                     {QStringLiteral("scope"), rules.scope},
                                     {QStringLiteral("initialThreshold"), initialThreshold(rules.scope,rules.band)},
                                     {QStringLiteral("target"), rules.target},
                                     {QStringLiteral("eligible"), rows},
                                     {QStringLiteral("exclusions"), exclusions}});
}

} // namespace decolog::core::vucc
