#include "core/SettingsTransfer.h"
#include "core/CloudSettings.h"
#include "core/LogDatabase.h"
#include "core/FileIdentity.h"
#include "core/ActivityReport.h"
#include "core/ContestComparison.h"
#include "core/DxCampaign.h"
#include "core/QslPlanner.h"
#include "core/Awards.h"
#include "core/ClubLogCty.h"
#include "core/Countries.h"
#include "core/NewQsoFields.h"
#include "core/DecoLinkServer.h"
#include "core/DecoPortLog.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QSet>
#include <QSettings>
#include <QCoreApplication>
#include <QFile>
#include <QSaveFile>
#include <QDir>
#include <QFileInfo>
#include <QtEndian>
#include <QCryptographicHash>
#include <QDataStream>
#include <QIODevice>
#include <QBuffer>
#include <QImageReader>
#include <QImage>
#include <QColor>
#include <QSqlQuery>
#include <QSqlError>
#include <QScopeGuard>
#include <QUrl>
#include <QUrlQuery>
#include <QRegularExpression>
#include <QXmlStreamReader>
#include <QTime>
#include <QUuid>
#include <optional>
#include <utility>
#include <limits>
#include <cmath>

namespace decolog::core::settingstransfer {

bool exportQsoReferences(const LogDatabase& db, const QList<qint64>& ids, QStringList* uuids, QString* error)
{
    if (!uuids || !db.isOpen()) { if (error) *error=QStringLiteral("Log is not open"); return false; }
    QStringList result; QSet<QString> seen;
    for (const auto id : ids) {
        const auto meta=db.meta(id);
        if (!meta || meta->deleted || meta->uuid.isEmpty() || seen.contains(meta->uuid)) {
            if (error) *error=QStringLiteral("A QSO reference is missing, deleted or duplicated"); return false;
        }
        seen.insert(meta->uuid); result.append(meta->uuid);
    }
    *uuids=result; if (error) error->clear(); return true;
}

bool resolveQsoReferences(const LogDatabase& db, const QStringList& uuids, QList<qint64>* ids, QString* error)
{
    if (!ids || !db.isOpen()) { if (error) *error=QStringLiteral("Log is not open"); return false; }
    QList<qint64> result; QSet<QString> seen;
    for (const auto& uuid : uuids) {
        const auto id=db.idForUuid(uuid); const auto meta=id>0 ? db.meta(id) : std::nullopt;
        if (uuid.isEmpty() || seen.contains(uuid) || !meta || meta->deleted || meta->uuid!=uuid) {
            if (error) *error=QStringLiteral("A QSO reference is missing, deleted or duplicated"); return false;
        }
        seen.insert(uuid); result.append(id);
    }
    *ids=result; if (error) error->clear(); return true;
}

namespace {
std::optional<QsoReferenceIdentity> normalizedQsoIdentity(const AdifRecord& record)
{
    QsoReferenceIdentity identity{record.value("CALL").trimmed().toUpper(),record.value("QSO_DATE").trimmed(),
        record.value("TIME_ON").trimmed(),record.value("BAND").trimmed().toLower(),
        record.value("MODE").trimmed().toUpper(),record.value("SUBMODE").trimmed().toUpper(),
        record.value("STATION_CALLSIGN").trimmed().toUpper()};
    if (identity.time.size()==4) identity.time+=QStringLiteral("00");
    static const QRegularExpression datePattern(QStringLiteral("^[0-9]{8}$"));
    static const QRegularExpression timePattern(QStringLiteral("^[0-9]{6}$"));
    if (identity.call.isEmpty() || identity.stationCall.isEmpty() || identity.band.isEmpty() || identity.mode.isEmpty()
        || !datePattern.match(identity.date).hasMatch() || !timePattern.match(identity.time).hasMatch()
        || !QDate::fromString(identity.date,QStringLiteral("yyyyMMdd")).isValid()
        || !QTime::fromString(identity.time,QStringLiteral("hhmmss")).isValid()) return std::nullopt;
    return identity;
}
}

bool qsoReferenceIdentity(const LogDatabase& db, qint64 id, QsoReferenceIdentity* identity, QString* error)
{
    if (!identity || !db.isOpen()) { if (error) *error=QStringLiteral("Log is not open"); return false; }
    const auto meta=db.meta(id);
    if (!meta || meta->deleted) { if (error) *error=QStringLiteral("QSO is missing or deleted"); return false; }
    const auto record=db.recordChecked(id,error);
    if (!record) return false;
    const auto value=normalizedQsoIdentity(*record);
    if (!value) { if (error) *error=QStringLiteral("QSO identity is incomplete"); return false; }
    *identity=*value; if (error) error->clear(); return true;
}

bool suggestQsoReferenceCandidates(const LogDatabase& db, const QsoReferenceIdentity& identity,
                                   QList<qint64>* ids, QString* error)
{
    if (!ids || !db.isOpen()) { if (error) *error=QStringLiteral("Log is not open"); return false; }
    AdifRecord input{{"CALL",identity.call},{"QSO_DATE",identity.date},{"TIME_ON",identity.time},
        {"BAND",identity.band},{"MODE",identity.mode},{"SUBMODE",identity.submode},{"STATION_CALLSIGN",identity.stationCall}};
    const auto wanted=normalizedQsoIdentity(input);
    if (!wanted) { if (error) *error=QStringLiteral("QSO identity is incomplete"); return false; }
    QSqlQuery query(db.connection());
    // Narrow the bound to the UTC day, so a well-known callsign with many
    // contacts across years does not hide an otherwise reviewable match.
    query.prepare(QStringLiteral("SELECT id FROM qso WHERE deleted=0 AND call=? AND strftime('%Y%m%d',qso_datetime_on)=? ORDER BY id LIMIT 1001"));
    query.addBindValue(wanted->call); query.addBindValue(wanted->date);
    if (!query.exec()) { if (error) *error=query.lastError().text(); return false; }
    QList<qint64> candidates; int examined=0;
    while (query.next()) {
        if (++examined>1000) { if (error) *error=QStringLiteral("Too many QSO candidates"); return false; }
        const auto id=query.value(0).toLongLong(); QString why;
        const auto record=db.recordChecked(id,&why);
        if (!record) { if (error) *error=why; return false; }
        const auto candidate=normalizedQsoIdentity(*record);
        if (candidate && candidate->call==wanted->call && candidate->date==wanted->date
            && candidate->time==wanted->time && candidate->band==wanted->band && candidate->mode==wanted->mode
            && candidate->submode==wanted->submode && candidate->stationCall==wanted->stationCall) candidates.append(id);
    }
    if (query.lastError().isValid()) { if (error) *error=query.lastError().text(); return false; }
    *ids=candidates; if (error) error->clear(); return true;
}

namespace {
const QStringList claimIdKeys{"qsoIds","creditedQsoIds","rejectedQsoIds"};
const QStringList claimUuidKeys{"qsoUuids","creditedQsoUuids","rejectedQsoUuids"};
bool validClaimFields(const QJsonObject& row, bool portable)
{
    static const QSet<QString> fields{"id","awardId","accountId","category","ruleVersion","state",
        "createdAt","submittedAt","decidedAt","outcome","evidence","externalProvider"};
    for (auto it=row.constBegin();it!=row.constEnd();++it) {
        if (fields.contains(it.key())) { if (!it.value().isString()) return false; }
        else if (!(portable ? claimUuidKeys : claimIdKeys).contains(it.key())) return false;
    }
    for (const auto* key : {"createdAt","submittedAt","decidedAt"}) {
        const auto value=row.value(QLatin1String(key));
        if (value.isUndefined() || value.toString().isEmpty()) continue;
        if (!QDateTime::fromString(value.toString(),Qt::ISODateWithMs).isValid()) return false;
    }
    return true;
}

bool normalizeTransferClaims(const QJsonValue& value, QJsonArray* output, QString* error)
{
    if (value.isUndefined()) { *output=QJsonArray{}; return true; }
    if (!value.isArray() || value.toArray().size()>1000) { if (error) *error=QStringLiteral("Invalid award claims"); return false; }
    QSet<QString> seen; QJsonArray result;
    for (const auto& entry : value.toArray()) {
        if (!entry.isObject()) { if (error) *error=QStringLiteral("Invalid award claim"); return false; }
        const auto row=entry.toObject();
        if (!validClaimFields(row,true)) { if (error) *error=QStringLiteral("Unsupported or invalid award claim field"); return false; }
        for (const auto& key : claimIdKeys) if (row.contains(key)) { if (error) *error=QStringLiteral("Local QSO IDs cannot be imported"); return false; }
        QString why; const auto claim=awards::AwardClaim::fromJson(row,&why);
        if (!claim || seen.contains(claim->id)) { if (error) *error=QStringLiteral("Invalid or duplicated award claim"); return false; }
        auto clean=claim->toJson();
        for (const auto& key : claimIdKeys) clean.remove(key);
        for (const auto& key : claimUuidKeys) {
            const auto v=row.value(key); QSet<QString> refs;
            if (!v.isArray() || v.toArray().size()>100000) { if (error) *error=QStringLiteral("Invalid award claim references"); return false; }
            for (const auto& item : v.toArray()) {
                const auto uuid=item.toString();
                if (!item.isString() || uuid.isEmpty() || uuid.size()>128 || refs.contains(uuid)) { if (error) *error=QStringLiteral("Invalid award claim references"); return false; }
                refs.insert(uuid);
            }
            clean.insert(key,v);
        }
        seen.insert(claim->id); result.append(clean);
    }
    *output=result; return true;
}
QJsonObject identityJson(const QsoReferenceIdentity& identity)
{
    return {{"call",identity.call},{"date",identity.date},{"time",identity.time},{"band",identity.band},
            {"mode",identity.mode},{"submode",identity.submode},{"stationCall",identity.stationCall}};
}
bool normalizeReferenceIdentities(const QJsonValue& value, const QJsonArray& claims, QJsonObject* output, QString* error)
{
    if (value.isUndefined()) { *output={}; return true; }
    if (!value.isObject() || value.toObject().size()>100000) { if (error) *error=QStringLiteral("Invalid QSO identity list"); return false; }
    QSet<QString> referenced;
    for (const auto& claim : claims) for (const auto& key : claimUuidKeys)
        for (const auto& uuid : claim.toObject().value(key).toArray()) referenced.insert(uuid.toString());
    const auto source=value.toObject(); QJsonObject result;
    const QSet<QString> fields{"call","date","time","band","mode","submode","stationCall"};
    for (auto it=source.begin();it!=source.end();++it) {
        if (!referenced.contains(it.key()) || !it.value().isObject()) { if (error) *error=QStringLiteral("Unreferenced QSO identity"); return false; }
        const auto row=it.value().toObject();
        if (row.size()!=fields.size()) { if (error) *error=QStringLiteral("Invalid QSO identity"); return false; }
        for (auto f=row.begin();f!=row.end();++f)
            if (!fields.contains(f.key()) || !f.value().isString() || f.value().toString().size()>128) {
                if (error) *error=QStringLiteral("Invalid QSO identity"); return false;
            }
        AdifRecord record{{"CALL",row.value("call").toString()},{"QSO_DATE",row.value("date").toString()},
            {"TIME_ON",row.value("time").toString()},{"BAND",row.value("band").toString()},
            {"MODE",row.value("mode").toString()},{"SUBMODE",row.value("submode").toString()},
            {"STATION_CALLSIGN",row.value("stationCall").toString()}};
        const auto identity=normalizedQsoIdentity(record);
        if (!identity) { if (error) *error=QStringLiteral("Invalid QSO identity"); return false; }
        result.insert(it.key(),identityJson(*identity));
    }
    *output=result; return true;
}
bool readLocalAwardClaims(const LogDatabase& db, QJsonArray* saved, QSet<QString>* existing, QString* error)
{
    const auto raw=db.setting(QStringLiteral("awards/claims")); QJsonArray result;
    if (!raw.isEmpty()) {
        QJsonParseError parse; const auto document=QJsonDocument::fromJson(raw.toUtf8(),&parse);
        if (parse.error!=QJsonParseError::NoError || !document.isArray()) { if (error) *error=QStringLiteral("Invalid local award claims"); return false; }
        result=document.array();
    }
    QSet<QString> ids;
    for (const auto& value : result) {
        const auto id=value.toObject().value(QStringLiteral("id"));
        if (!value.isObject() || !id.isString() || id.toString().isEmpty() || ids.contains(id.toString())) {
            if (error) *error=QStringLiteral("Invalid local award claim identity"); return false;
        }
        ids.insert(id.toString());
    }
    *saved=result; *existing=ids; return true;
}
}

namespace {
bool protectedKeyCaseAlias(const QString& key)
{
    static const QStringList exact{
        "backup/time","backup/keep","logs/askAtStart","logs/defaultPath","awards/profile",
        "cards/card","cloud/server","cloud/auto","cloud/autoSync","cloud/conflictPolicy","cloud/callsign","cloud/lastSync",
        "qsl/crxLogId","qsl/crxLogName","qsl/crxSince",
        "qsl/wavelogStationId","qsl/wavelogStationRevision","qsl/wavelogStationServerHash","qsl/tqslPath",
        "ui/newQso/customFields","ui/newQso/visibleFields",
        "cluster/assistantPreferences","cluster/filter","cluster/savedFilters","cluster/rules","cluster/sources",
        "cluster/autoPointRotor","cluster/routeBandChanges","dvk/labels","layout/savedFilters",
        "rig/profiles","rig/activeProfile","rig/enabled","rig/host","rig/tciAddress","rig/flrigAddress",
        "rig/link","rig/port","rig/tciTrx","rig/omniRigNumber","rig/serialPort","rig/model","rig/baud",
        "rig/dataBits","rig/stopBits","rig/parity","rig/handshake","rig/dtrState","rig/rtsState",
        "rig/civAddress","rig/pttType","rig/pttPort","rig/keyerPort","rig/keyerLine",
        "cw/audioInput","cw/audioInputId","cw/neuralModel","serial/reserved","serial/leaveDecodium",
        "rig/share/enabled","rig/share/lan","rig/keyerAutoOpen","rotor/host","rotor2/host","rotor/followDx",
        "rotor/enabled","rotor2/enabled","so2r/enabled","net/enabled",
        "rotorGateway/live","watch/files","net/id","station/activeProfile","cw/neuralModelAutoLoad",
        "decodium/recoverFromLog","udp/preferLoggedAdif","rotorWindow/nightMode","n1mm/port","api/port",
        "udp/port","udp/multicastGroup","udp/forward","decolink/enabled","decolink/port",
        "hamhublink/enabled","hamhublink/port"};
    for (const auto& canonical : exact)
        if (key.compare(canonical,Qt::CaseInsensitive)==0 && key!=canonical) return true;
    for (const auto* prefix : {"qsl/auto/","awards/credits/","mirror/"}) {
        const auto canonical=QLatin1String(prefix);
        if (key.startsWith(canonical,Qt::CaseInsensitive) && !key.startsWith(canonical)) return true;
    }
    if (key.startsWith(QLatin1String("mirror/"))) {
        const auto field=key.section(QLatin1Char('/'),-1);
        for (const auto* canonical : {"target","x","y","w","h","forward","match"})
            if (field.compare(QLatin1String(canonical),Qt::CaseInsensitive)==0 && field!=QLatin1String(canonical)) return true;
    }
    return false;
}
bool sensitiveUrl(const QVariant& value)
{
    if (value.typeId()!=QMetaType::QString && value.typeId()!=QMetaType::QUrl) return false;
    const auto url=value.typeId()==QMetaType::QUrl ? value.toUrl() : QUrl::fromEncoded(value.toString().toUtf8(),QUrl::StrictMode);
    if (!url.isValid() || url.scheme().isEmpty() || url.host().isEmpty()) return false;
    if (!url.userInfo().isEmpty()) return true;
    for (const auto& item : QUrlQuery(url).queryItems(QUrl::FullyDecoded))
        if (classify(QStringLiteral("nested/")+item.first)==Classification::Sensitive) return true;
    return false;
}
bool endpointField(const QString& key)
{
    const auto lower=key.toLower();
    return lower.endsWith(QLatin1String("url")) || lower.endsWith(QLatin1String("uri"))
        || lower.endsWith(QLatin1String("endpoint")) || lower.endsWith(QLatin1String("server"))
        || lower.endsWith(QLatin1String("address"));
}
bool containsSensitiveNestedField(const QVariant& value, int depth=0)
{
    if (depth>64) return true;
    if (value.typeId()==QMetaType::QUrl && sensitiveUrl(value)) return true;
    if (value.typeId()==QMetaType::QVariantMap) {
        const auto map=value.toMap();
        for (auto it=map.cbegin();it!=map.cend();++it) {
            if (classify(QStringLiteral("nested/")+it.key())==Classification::Sensitive
                || (endpointField(it.key()) && sensitiveUrl(it.value())) || containsSensitiveNestedField(it.value(),depth+1)) return true;
        }
    } else if (value.typeId()==QMetaType::QVariantHash) {
        const auto map=value.toHash();
        for (auto it=map.cbegin();it!=map.cend();++it) {
            if (classify(QStringLiteral("nested/")+it.key())==Classification::Sensitive
                || (endpointField(it.key()) && sensitiveUrl(it.value())) || containsSensitiveNestedField(it.value(),depth+1)) return true;
        }
    } else if (value.typeId()==QMetaType::QVariantList) {
        for (const auto& entry : value.toList()) if (containsSensitiveNestedField(entry,depth+1)) return true;
    } else if (value.typeId()==QMetaType::QJsonObject) {
        return containsSensitiveNestedField(value.toJsonObject().toVariantMap(),depth+1);
    } else if (value.typeId()==QMetaType::QJsonArray) {
        return containsSensitiveNestedField(value.toJsonArray().toVariantList(),depth+1);
    }
    return false;
}
// Old settings may contain structured values encoded as JSON text rather than
// QVariant maps. Never duplicate a detected secret into the recovery record.
bool sensitiveRecoveryValue(const QVariant& value)
{
    if (containsSensitiveNestedField(value) || sensitiveUrl(value)) return true;
    if (value.typeId()!=QMetaType::QString && value.typeId()!=QMetaType::QByteArray) return false;
    QJsonParseError error;
    const auto json=QJsonDocument::fromJson(value.toByteArray(),&error);
    if (error.error!=QJsonParseError::NoError) return false;
    if (json.isObject()) return containsSensitiveNestedField(json.object().toVariantMap());
    if (json.isArray()) return containsSensitiveNestedField(json.array().toVariantList());
    return false;
}
bool containsNonFiniteNumber(const QVariant& value, int depth=0)
{
    if (depth>64) return true;
    if (value.typeId()==QMetaType::Double || value.typeId()==QMetaType::Float)
        return !std::isfinite(value.toDouble());
    if (value.typeId()==QMetaType::QVariantMap) {
        for (const auto& entry : value.toMap()) if (containsNonFiniteNumber(entry,depth+1)) return true;
    } else if (value.typeId()==QMetaType::QVariantHash) {
        for (const auto& entry : value.toHash()) if (containsNonFiniteNumber(entry,depth+1)) return true;
    } else if (value.typeId()==QMetaType::QVariantList) {
        for (const auto& entry : value.toList()) if (containsNonFiniteNumber(entry,depth+1)) return true;
    }
    return false;
}
bool validBackupPreference(const QString& key, const QVariant& value)
{
    if (key == QLatin1String("backup/time"))
        return value.typeId() == QMetaType::QString
            && QTime::fromString(value.toString(), QStringLiteral("HH:mm")).isValid();
    if (key == QLatin1String("backup/keep")) {
        bool ok = false;
        const auto count = value.toInt(&ok);
        return ok && count >= 1;
    }
    return true;
}
bool validAwardCreditPreference(const QString& key, const QVariant& value)
{
    if (!key.startsWith(QLatin1String("awards/credits/"))) return true;
    if (key.size()<=15 || value.typeId()!=QMetaType::QString) return false;
    const auto text=value.toString();
    if (text.isEmpty() || text==QLatin1String(",")) return true;
    const auto supported=awards::creditServices(); QSet<QString> seen;
    for (const auto& service : text.split(QLatin1Char(','),Qt::KeepEmptyParts)) {
        if (!supported.contains(service) || seen.contains(service)) return false;
        seen.insert(service);
    }
    return true;
}
bool validLegacyPortableBoolean(const QVariant& value)
{
    if (value.typeId() == QMetaType::Bool) return true;
    if (value.typeId() == QMetaType::QString) {
        const auto text=value.toString().trimmed().toLower();
        return text==QLatin1String("true") || text==QLatin1String("false")
            || text==QLatin1String("1") || text==QLatin1String("0");
    }
    if (value.typeId()==QMetaType::Int || value.typeId()==QMetaType::UInt
        || value.typeId()==QMetaType::LongLong || value.typeId()==QMetaType::ULongLong
        || value.typeId()==QMetaType::Double) {
        const double n=value.toDouble();
        return n==0.0 || n==1.0;
    }
    return false;
}
bool validListenerPort(const QVariant& value)
{
    if (value.typeId()==QMetaType::Bool) return false;
    bool ok=false; const auto number=value.toString().toInt(&ok);
    return ok && number>=0 && number<=65535;
}
bool validWavelogBinding(const QString& hash)
{
    static const QRegularExpression pattern(QStringLiteral("^[0-9a-f]{64}$"));
    return pattern.match(hash).hasMatch();
}
bool safeCloudServer(const QVariant& value)
{
    if (value.typeId()!=QMetaType::QString) return false;
    const QString text=value.toString().trimmed();
    if (text.isEmpty()) return true;
    if (text.size()>4096 || text.contains(QLatin1Char('\n')) || text.contains(QLatin1Char('\r'))
        || text.contains(QLatin1Char('\t'))) return false;
    const QUrl url=QUrl::fromEncoded(text.toUtf8(),QUrl::StrictMode);
    return url.isValid() && url.userInfo().isEmpty() && !url.hasQuery() && !url.hasFragment();
}
bool safeDeviceEndpoint(const QVariant& value)
{
    if (value.typeId()!=QMetaType::QString) return false;
    const auto text=value.toString();
    return text.size()<=4096 && !text.contains(QLatin1Char('@')) && !text.contains(QLatin1Char('?'))
        && !text.contains(QLatin1Char('#')) && !text.contains(QLatin1Char('\n'))
        && !text.contains(QLatin1Char('\r')) && !text.contains(QLatin1Char('\t'));
}
bool deviceEndpointKey(const QString& key)
{
    return key==QLatin1String("rig/host") || key==QLatin1String("rig/tciAddress")
        || key==QLatin1String("rig/flrigAddress") || key==QLatin1String("rotor/host")
        || key==QLatin1String("rotor2/host");
}
bool validCustomFieldSettings(const QVariant& value)
{
    if (value.typeId()!=QMetaType::QString || value.toString().size()>128*1024) return false;
    const auto text=value.toString();
    if (!text.trimmed().isEmpty()) {
        QJsonParseError error; const auto doc=QJsonDocument::fromJson(text.toUtf8(),&error);
        if (error.error!=QJsonParseError::NoError || !doc.isArray()) return false;
        static const QSet<QString> fields{"name","label","type","unit","formula","choices","requiredIf"};
        for (const auto& entry : doc.array()) {
            if (!entry.isObject()) return false;
            const auto row=entry.toObject();
            for (auto it=row.begin();it!=row.end();++it) {
                if (!fields.contains(it.key())) return false;
                if (it.key()==QLatin1String("choices")) {
                    if (!it.value().isArray()) return false;
                    for (const auto& choice : it.value().toArray()) if (!choice.isString()) return false;
                } else if (it.key()==QLatin1String("requiredIf")) {
                    if (!it.value().isObject()) return false;
                    const auto condition=it.value().toObject();
                    for (auto c=condition.begin();c!=condition.end();++c)
                        if ((c.key()!=QLatin1String("field") && c.key()!=QLatin1String("equals")) || !c.value().isString()) return false;
                } else if (!it.value().isString()) return false;
            }
        }
    }
    bool valid=false;
    newqso::decodeCustomFields(text,nullptr,&valid);
    return valid;
}
bool validAssistantPreferences(const QVariant& value)
{
    if (value.typeId()!=QMetaType::QString || value.toString().size()>128*1024) return false;
    if (value.toString().trimmed().isEmpty()) return true;
    QJsonParseError error; const auto doc=QJsonDocument::fromJson(value.toString().toUtf8(),&error);
    if (error.error!=QJsonParseError::NoError || !doc.isObject()) return false;
    const auto object=doc.object();
    const QSet<QString> weights{"newEntityWeight","newBandWeight","newModeWeight","newReferenceWeight","propagationWeight"};
    const QSet<QString> flags{"rejectStale","prioritizeWorkedUnconfirmed","requireFeasible"};
    const QSet<QString> lists{"availableBands","availableModes","availableRadios","availableAntennas"};
    for (auto it=object.begin();it!=object.end();++it) {
        const auto key=it.key(); const auto item=it.value();
        if (weights.contains(key) || key==QLatin1String("freshnessMinutes")) {
            if (!item.isDouble() || item.toDouble()!=item.toInt(-1)) return false;
            const int v=item.toInt();
            if (key==QLatin1String("freshnessMinutes") ? (v<1 || v>240) : (v<0 || v>100)) return false;
        } else if (key==QLatin1String("stalePenalty")) {
            if (!item.isDouble() || item.toDouble()<0 || item.toDouble()>1) return false;
        } else if (flags.contains(key)) {
            if (!item.isBool()) return false;
        } else if (key==QLatin1String("awardAccount")) {
            if (!item.isString() || item.toString().size()>4096) return false;
        } else if (lists.contains(key)) {
            if (!item.isArray() || item.toArray().size()>1000) return false;
            for (const auto& entry : item.toArray()) if (!entry.isString() || entry.toString().size()>4096) return false;
        } else return false;
    }
    return true;
}
bool validSpotFilterObject(const QJsonObject& object, bool saved)
{
    const QSet<QString> lists{"bands","modes","dxContinents","spotterContinents","sources","dxcc"};
    const QSet<QString> flags{"hideWorkedBand","onlyActivations","onlyLotw","skimmers"};
    const QSet<QString> numbers{"anyStatus","minSnr","maxAgeMinutes"};
    for (auto it=object.begin();it!=object.end();++it) {
        const auto key=it.key(); const auto value=it.value();
        if (lists.contains(key)) {
            if (!value.isArray() || value.toArray().size()>1000) return false;
            for (const auto& entry : value.toArray()) {
                if (key==QLatin1String("dxcc")) {
                    if (!entry.isDouble() || entry.toDouble()!=entry.toInt(-1) || entry.toInt()<0) return false;
                } else if (!entry.isString() || entry.toString().size()>4096) return false;
            }
        } else if (flags.contains(key) || (saved && key==QLatin1String("followDecodiumBand"))) {
            if (!value.isBool()) return false;
        } else if (numbers.contains(key)) {
            if (!value.isDouble() || value.toDouble()!=value.toInt()) return false;
        } else if (key==QLatin1String("calls") || key==QLatin1String("text")) {
            if (!value.isString() || value.toString().size()>4096) return false;
        } else return false;
    }
    return true;
}
bool validClusterFilterSettings(const QString& key, const QVariant& value)
{
    if (value.typeId()!=QMetaType::QString || value.toString().size()>1024*1024) return false;
    if (value.toString().trimmed().isEmpty()) return true;
    QJsonParseError error; const auto doc=QJsonDocument::fromJson(value.toString().toUtf8(),&error);
    if (error.error!=QJsonParseError::NoError) return false;
    if (key==QLatin1String("cluster/filter")) return doc.isObject() && validSpotFilterObject(doc.object(),false);
    if (key==QLatin1String("cluster/savedFilters")) {
        if (!doc.isObject() || doc.object().size()>1000) return false;
        const auto saved=doc.object();
        for (auto it=saved.begin();it!=saved.end();++it)
            if (it.key().size()>4096 || !it.value().isObject() || !validSpotFilterObject(it.value().toObject(),true)) return false;
        return true;
    }
    if (key==QLatin1String("cluster/rules")) {
        if (!doc.isArray() || doc.array().size()>1000) return false;
        const QSet<QString> flags{"enabled","voice","decodium","popup","sound"};
        for (const auto& row : doc.array()) {
            if (!row.isObject()) return false;
            const auto rule=row.toObject();
            for (auto it=rule.begin();it!=rule.end();++it) {
                if (it.key()==QLatin1String("id") || it.key()==QLatin1String("name")) {
                    if (!it.value().isString() || it.value().toString().size()>4096) return false;
                } else if (flags.contains(it.key())) {
                    if (!it.value().isBool()) return false;
                } else if (it.key()==QLatin1String("filter")) {
                    if (!it.value().isObject() || !validSpotFilterObject(it.value().toObject(),false)) return false;
                } else return false;
            }
        }
        return true;
    }
    return true;
}
bool validVoiceLabels(const QVariant& value)
{
    if (value.typeId()==QMetaType::QStringList) {
        const auto labels=value.toStringList();
        if (labels.size()>64) return false;
        for (const auto& label : labels) if (label.size()>256) return false;
        return true;
    }
    if (value.typeId()!=QMetaType::QVariantList) return false;
    const auto labels=value.toList(); if (labels.size()>64) return false;
    for (const auto& label : labels)
        if (label.typeId()!=QMetaType::QString || label.toString().size()>256) return false;
    return true;
}
bool cleanReportDefinition(const QJsonValue& value, QJsonObject* clean, QString* error)
{
    if (value.isUndefined() || value.isNull()) { *clean = {}; return true; }
    const auto row = value.toObject();
    const QString kind = row.value(QStringLiteral("kind")).toString();
    const int year = row.value(QStringLiteral("year")).toInt(-1);
    const QString band = row.value(QStringLiteral("band")).toString();
    const QString station = row.value(QStringLiteral("station")).toString();
    if (!value.isObject() || year < 0 || year > 9999 || band.size() > 24 || station.size() > 24
        || (kind != QLatin1String("activity") && kind != QLatin1String("confirmation")
            && kind != QLatin1String("club") && kind != QLatin1String("custom"))) {
        if (error) *error = QStringLiteral("Invalid activity report definition"); return false;
    }
    QJsonObject result{{"kind", kind}, {"year", year}, {"band", band}};
    if (kind == QLatin1String("club")) result.insert(QStringLiteral("station"), station);
    if (kind == QLatin1String("custom")) {
        const QStringList dimensions = row.value(QStringLiteral("dimensions")).toVariant().toStringList();
        const QString aggregate = row.value(QStringLiteral("aggregate")).toString();
        const QString mode = row.value(QStringLiteral("mode")).toString();
        if (!activityreport::validModeFilter(mode) || !activityreport::validateCustomSpec(dimensions, aggregate).isEmpty()) {
            if (error) *error = QStringLiteral("Invalid custom activity report"); return false;
        }
        result.insert(QStringLiteral("dimensions"), QJsonArray::fromStringList(dimensions));
        result.insert(QStringLiteral("aggregate"), aggregate);
        if (!mode.isEmpty()) result.insert(QStringLiteral("mode"), mode);
    }
    *clean = result;
    return true;
}
bool cleanSavedReports(const QJsonValue& value, QJsonArray* clean, QString* error)
{
    *clean = {};
    if (value.isUndefined() || value.isNull()) return true;
    if (!value.isArray() || value.toArray().size() > 1000) {
        if (error) *error = QStringLiteral("Invalid saved reports"); return false;
    }
    QSet<QString> ids;
    for (const auto& entry : value.toArray()) {
        if (!entry.isObject()) { if (error) *error = QStringLiteral("Invalid saved report"); return false; }
        const auto definition = activityreport::parseDefinition(QString::fromUtf8(QJsonDocument(entry.toObject()).toJson(QJsonDocument::Compact)));
        if (!definition || ids.contains(definition->id)) {
            if (error) *error = QStringLiteral("Invalid or duplicated saved report"); return false;
        }
        ids.insert(definition->id);
        clean->append(QJsonDocument::fromJson(activityreport::serializeDefinition(*definition).toUtf8()).object());
    }
    return true;
}
bool cleanCampaigns(const QJsonValue& value,QJsonArray* clean,QString* error)
{
    *clean={};
    if (value.isUndefined() || value.isNull()) return true;
    if (!value.isArray() || value.toArray().size()>1000) { if (error) *error=QStringLiteral("Invalid campaign transfer"); return false; }
    QSet<QString> ids;
    for (const auto& entry:value.toArray()) {
        const auto row=entry.toObject();
        if (!entry.isObject() || !dxcampaign::validatePortableSnapshot(row,error) || ids.contains(row.value("id").toString())) {
            if (error && error->isEmpty()) *error=QStringLiteral("Invalid or duplicated campaign"); return false;
        }
        ids.insert(row.value("id").toString()); clean->append(row);
    }
    return true;
}
QStringList resourceNames()
{
    QStringList names{QStringLiteral("MASTER.SCP"), QStringLiteral("cty.csv"),
                      QStringLiteral("cty.dat"), QStringLiteral("cty-eccezioni.txt"), QStringLiteral("clublog-cty.xml")};
    for (int i = 1; i <= 12; ++i) names << QStringLiteral("dvk/F%1.wav").arg(i);
    return names;
}

bool validClubLogCtyResource(const QByteArray& bytes, QString* error)
{
    QByteArray xml=bytes;
    if (bytes.size()>2 && uchar(bytes.at(0))==0x1f && uchar(bytes.at(1))==0x8b)
        xml=ClubLogCty::gunzip(bytes,error,32*1024*1024);
    if (xml.isEmpty()) { if (error && error->isEmpty()) *error=QStringLiteral("Invalid Club Log country file"); return false; }
    QXmlStreamReader reader(xml);
    while (!reader.atEnd()) reader.readNext();
    if (reader.hasError()) { if (error) *error=QStringLiteral("Invalid Club Log country file: %1").arg(reader.errorString()); return false; }
    ClubLogCty parsed;
    if (!parsed.load(xml,error)) return false;
    return true;
}

struct CountryExceptionLine { int dxcc; QByteArray line; };
bool parseCountryExceptionLines(const QByteArray& bytes, QMap<QString,CountryExceptionLine>* entries,
                                bool strict, QString* error)
{
    entries->clear();
    const auto lines=bytes.split('\n');
    for (const auto& raw : lines) {
        QString line=QString::fromUtf8(raw).trimmed();
        if (const int hash=line.indexOf(QLatin1Char('#')); hash>=0) line=line.left(hash).trimmed();
        if (line.isEmpty()) continue;
        const auto fields=line.split(QLatin1Char(' '),Qt::SkipEmptyParts);
        bool ok=false; const int dxcc=fields.size()==2 ? fields.at(1).toInt(&ok) : 0;
        const QString key=fields.isEmpty() ? QString() : fields.first().toUpper();
        if (!ok || key.isEmpty() || key==QLatin1String("=") || line.contains(QChar::ReplacementCharacter)) {
            if (strict) { if (error) *error=QStringLiteral("Invalid DXCC exception line"); return false; }
            continue;
        }
        // Countries::addExceptions applies the last entry for a key.
        entries->insert(key,{dxcc,raw.trimmed()});
    }
    return true;
}

std::optional<awards::AwardRulePackage> portableAwardRule(const QByteArray& bytes, QString* error)
{
    if (bytes.size()>1024*1024) { if (error) *error=QStringLiteral("Award rule is too large"); return {}; }
    const auto doc=QJsonDocument::fromJson(bytes);
    if (!doc.isObject()) { if (error) *error=QStringLiteral("Invalid award rule"); return {}; }
    const auto object=doc.object();
    static const QSet<QString> fields{"format","id","title","source","version","validFrom","validTo","keyField","conditions","target","total"};
    for (auto it=object.begin(); it!=object.end(); ++it) if (!fields.contains(it.key())) {
        if (error) *error=QStringLiteral("Unsupported award rule field"); return {};
    }
    if (sensitiveUrl(object.value(QStringLiteral("source")).toVariant())) {
        if (error) *error=QStringLiteral("Award rule source contains credentials"); return {};
    }
    if (object.contains(QStringLiteral("conditions"))) {
        if (!object.value(QStringLiteral("conditions")).isArray()) { if (error) *error=QStringLiteral("Invalid award rule conditions"); return {}; }
        for (const auto& entry : object.value(QStringLiteral("conditions")).toArray()) {
            if (!entry.isObject()) { if (error) *error=QStringLiteral("Invalid award rule condition"); return {}; }
            const auto condition=entry.toObject();
            for (auto it=condition.begin();it!=condition.end();++it) if (it.key()!=QLatin1String("field") && it.key()!=QLatin1String("values")) {
                if (error) *error=QStringLiteral("Unsupported award rule condition field"); return {};
            }
        }
    }
    return awards::AwardRulePackage::fromJson(bytes,error);
}

QString awardRuleResourceName(const awards::AwardRulePackage& package, bool history)
{
    return QStringLiteral("award-rules/")+(history ? QStringLiteral("history/") : QStringLiteral("active/"))
        +package.id+QStringLiteral("--")+package.version+QStringLiteral("--")+package.fingerprint+QStringLiteral(".json");
}
bool validResourceName(const QString& name)
{
    if (resourceNames().contains(name)) return true;
    if (name == QLatin1String("countries/reference.csv")) return true;
    static const QRegularExpression awardName(QStringLiteral("^award-rules/(active|history)/[a-z][a-z0-9_-]{1,31}--[A-Za-z0-9][A-Za-z0-9._-]{0,31}--[0-9a-f]{64}\\.json$"));
    if (awardName.match(name).hasMatch()) return true;
    if (name == QLatin1String("call-lists/lists.json")) return true;
    const QString listPrefix = QStringLiteral("call-lists/snapshot-");
    if (name.startsWith(listPrefix) && name.endsWith(QLatin1String(".txt"))
        && name.size() == listPrefix.size() + 64 + 4) {
        for (const QChar ch : name.mid(listPrefix.size(), 64))
            if (!((ch >= QLatin1Char('0') && ch <= QLatin1Char('9'))
                  || (ch >= QLatin1Char('a') && ch <= QLatin1Char('f')))) return false;
        return true;
    }
    const QString prefix = QStringLiteral("cards/template-");
    if (!name.startsWith(prefix) || name.size() != prefix.size() + 64) return false;
    const auto digest = name.mid(prefix.size());
    for (const QChar ch : digest)
        if (!((ch >= QLatin1Char('0') && ch <= QLatin1Char('9'))
              || (ch >= QLatin1Char('a') && ch <= QLatin1Char('f')))) return false;
    return true;
}
QString listSnapshotName(const QByteArray& bytes)
{
    return QStringLiteral("snapshot-") + QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex())
           + QStringLiteral(".txt");
}
bool validListCache(const QString& name)
{
    return !name.isEmpty() && name.size() <= 255 && name.endsWith(QLatin1String(".txt"))
        && name == QFileInfo(name).fileName() && !name.contains(QLatin1Char('\\'));
}
bool parseListManifest(const QByteArray& bytes, QJsonArray* rows, QString* error, bool strict=false, bool portable=false)
{
    QJsonParseError parse;
    const auto doc = QJsonDocument::fromJson(bytes, &parse);
    const auto obj = doc.object();
    if (parse.error != QJsonParseError::NoError || !doc.isObject()
        || obj.value(QStringLiteral("version")).toInt() != 1 || !obj.value(QStringLiteral("sources")).isArray()) {
        if (error) *error = QStringLiteral("Invalid callsign list configuration"); return false;
    }
    const auto sources = obj.value(QStringLiteral("sources")).toArray();
    if (strict) for (auto it=obj.begin();it!=obj.end();++it) {
        if (it.key()!=QLatin1String("version") && it.key()!=QLatin1String("sources")) {
            if (error) *error=QStringLiteral("Unsupported callsign list configuration field"); return false;
        }
    }
    QSet<QString> ids;
    for (const auto& value : sources) {
        const auto row = value.toObject();
        if (strict) {
            static const QSet<QString> fields{"id","label","path","cache","importedAt","enabled","options"};
            for (auto it=row.begin();it!=row.end();++it) if (!fields.contains(it.key())) {
                if (error) *error=QStringLiteral("Unsupported callsign list entry field"); return false;
            }
            if (portable && !row.value(QStringLiteral("path")).toString().isEmpty()) {
                if (error) *error=QStringLiteral("Callsign list source path is not portable"); return false;
            }
        }
        const QString id = row.value(QStringLiteral("id")).toString();
        if (!value.isObject() || id.isEmpty() || id.size() > 128 || ids.contains(id)
            || !validListCache(row.value(QStringLiteral("cache")).toString())
            || !row.value(QStringLiteral("options")).isObject()) {
            if (error) *error = QStringLiteral("Invalid callsign list entry"); return false;
        }
        for (const auto* key : {"label", "path", "importedAt"}) {
            const auto v = row.value(QLatin1String(key));
            if (!v.isUndefined() && (!v.isString() || v.toString().size() > 4096)) {
                if (error) *error = QStringLiteral("Invalid callsign list entry"); return false;
            }
        }
        const auto enabled = row.value(QStringLiteral("enabled"));
        if (!enabled.isUndefined() && !enabled.isBool()) {
            if (error) *error = QStringLiteral("Invalid callsign list entry"); return false;
        }
        const auto options = row.value(QStringLiteral("options")).toObject();
        if (strict) {
            static const QSet<QString> fields{"encoding","delimiter","header","callColumn","nameColumn","clubColumn","memberColumn","qthColumn"};
            for (auto it=options.begin();it!=options.end();++it) if (!fields.contains(it.key())) {
                if (error) *error=QStringLiteral("Unsupported callsign list option"); return false;
            }
        }
        for (const auto* key : {"encoding", "delimiter"}) {
            const auto v = options.value(QLatin1String(key));
            if (!v.isUndefined() && (!v.isString() || v.toString().size() > 64)) {
                if (error) *error = QStringLiteral("Invalid callsign list options"); return false;
            }
        }
        const auto header = options.value(QStringLiteral("header"));
        if (!header.isUndefined() && !header.isBool()) {
            if (error) *error = QStringLiteral("Invalid callsign list options"); return false;
        }
        for (const auto* key : {"callColumn", "nameColumn", "clubColumn", "memberColumn", "qthColumn"}) {
            const auto v = options.value(QLatin1String(key));
            if (!v.isUndefined() && (!v.isDouble() || v.toDouble() != v.toInt() || v.toInt() < -1 || v.toInt() > 65535)) {
                if (error) *error = QStringLiteral("Invalid callsign list options"); return false;
            }
        }
        ids.insert(id);
    }
    if (sources.size() > 64) { if (error) *error = QStringLiteral("Too many callsign lists"); return false; }
    *rows = sources;
    return true;
}
QString cardResourceName(const QByteArray& bytes)
{
    return QStringLiteral("cards/template-") + QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}
bool readableCardImage(const QByteArray& bytes)
{
    QBuffer buffer; buffer.setData(bytes);
    if (!buffer.open(QIODevice::ReadOnly)) return false;
    QImageReader reader(&buffer);
    return reader.canRead() && !reader.read().isNull();
}
bool validCardDesign(const QJsonObject& card)
{
    static const QSet<QString> cardFields{"template","fields"};
    static const QSet<QString> textFields{"key","text","color","align","family"};
    static const QSet<QString> numberFields{"x","y","size"};
    for (auto it=card.begin();it!=card.end();++it) if (!cardFields.contains(it.key())) return false;
    const auto background=card.value(QStringLiteral("template")), fields=card.value(QStringLiteral("fields"));
    if ((!background.isUndefined() && !background.isString()) || (!fields.isUndefined() && !fields.isArray())
        || fields.toArray().size()>10000) return false;
    for (const auto& value : fields.toArray()) {
        if (!value.isObject()) return false;
        const auto row=value.toObject();
        if (!row.value(QStringLiteral("key")).isString() || row.value(QStringLiteral("key")).toString().isEmpty()) return false;
        for (auto it=row.begin();it!=row.end();++it) {
            if (textFields.contains(it.key())) { if (!it.value().isString()) return false; }
            else if (numberFields.contains(it.key())) { if (!it.value().isDouble()) return false; }
            else if (it.key()==QLatin1String("bold")) { if (!it.value().isBool()) return false; }
            else return false;
        }
        for (const auto* key : {"x","y"}) {
            const auto v=row.value(QLatin1String(key));
            if (!v.isUndefined() && (v.toDouble()<0.0 || v.toDouble()>1.0)) return false;
        }
        const auto size=row.value(QStringLiteral("size"));
        if (!size.isUndefined() && (size.toDouble()<5 || size.toDouble()>400 || size.toDouble()!=size.toInt())) return false;
        const auto color=row.value(QStringLiteral("color"));
        if (!color.isUndefined() && !QColor::isValidColorName(color.toString())) return false;
        const auto align=row.value(QStringLiteral("align"));
        if (!align.isUndefined() && align.toString()!=QLatin1String("left") && align.toString()!=QLatin1String("center") && align.toString()!=QLatin1String("right")) return false;
    }
    return true;
}
QByteArray safeRadioProfiles(const QByteArray& raw, int* omittedUnknown = nullptr, int* omittedSensitive = nullptr)
{
    const auto doc = QJsonDocument::fromJson(raw);
    if (!doc.isArray()) return {};
    static const QSet<QString> fields{
        "id", "name", "link", "host", "port", "tciAddress", "tciTrx",
        "flrigAddress", "omniRigNumber", "serialPort", "rigModel", "baud",
        "dataBits", "stopBits", "parity", "handshake", "dtrState", "rtsState",
        "civAddress", "pttType", "pttPort", "keyerPort", "keyerLine",
        "audioInput", "audioInputId", "reservedPorts", "leaveDecodiumPort"};
    static const QSet<QString> numbers{"port","tciTrx","omniRigNumber","rigModel","baud"};
    QJsonArray rows; QSet<QString> ids;
    for (const auto& value : doc.array()) {
        if (!value.isObject()) return {};
        const auto src = value.toObject();
        QJsonObject filtered;
        for (auto it = src.begin(); it != src.end(); ++it) {
            if (!fields.contains(it.key())) {
                const auto field=it.key().toLower();
                const bool sensitive=field.contains(QLatin1String("password")) || field.contains(QLatin1String("token"))
                    || field.contains(QLatin1String("secret")) || field.contains(QLatin1String("credential"))
                    || field.contains(QLatin1String("apikey")) || field.contains(QLatin1String("api_key"));
                if (sensitive && omittedSensitive) ++*omittedSensitive;
                else if (!sensitive && omittedUnknown) ++*omittedUnknown;
                continue;
            }
            if (numbers.contains(it.key())) {
                if (!it.value().isDouble() || it.value().toDouble()!=it.value().toInt(-1) || it.value().toDouble()<0) return {};
            } else if (it.key()==QLatin1String("leaveDecodiumPort")) {
                if (!it.value().isBool()) return {};
            } else if (!it.value().isString() || it.value().toString().size()>4096) return {};
            if ((it.key()==QLatin1String("host") || it.key()==QLatin1String("tciAddress") || it.key()==QLatin1String("flrigAddress"))
                && !safeDeviceEndpoint(it.value().toVariant())) return {};
            filtered.insert(it.key(), it.value());
        }
        const auto id=filtered.value(QStringLiteral("id")).toString().trimmed();
        if (id.isEmpty() || ids.contains(id)) return {};
        filtered.insert(QStringLiteral("id"),id);
        ids.insert(id);
        rows.append(filtered);
    }
    return QJsonDocument(rows).toJson(QJsonDocument::Compact);
}

std::optional<QJsonArray> mergeRadioProfiles(const QJsonArray& existing, const QJsonArray& incoming,
                                             QStringList* added=nullptr, QStringList* conflicts=nullptr)
{
    auto rows=existing; QHash<QString,QJsonObject> byId;
    for (const auto& value : existing) {
        const auto row=value.toObject(); const auto id=row.value(QStringLiteral("id")).toString().trimmed();
        if (!value.isObject() || id.isEmpty() || byId.contains(id)) return std::nullopt;
        byId.insert(id,row);
    }
    for (const auto& value : incoming) {
        auto row=value.toObject(); const auto id=row.value(QStringLiteral("id")).toString().trimmed();
        if (!value.isObject() || id.isEmpty()) return std::nullopt;
        if (byId.contains(id)) {
            // Compare only supported fields; newer local fields remain intact.
            const auto checked=safeRadioProfiles(QJsonDocument(QJsonArray{byId.value(id)}).toJson(QJsonDocument::Compact));
            const auto local=QJsonDocument::fromJson(checked).array();
            if (local.size()==1 && local.first().toObject()==row) continue;
            static const QUuid ns(QStringLiteral("{11d72714-56bc-5f6e-b52e-6cccd88a2aa1}"));
            const auto alternate=QUuid::createUuidV5(ns,QJsonDocument(row).toJson(QJsonDocument::Compact)).toString(QUuid::WithoutBraces);
            const auto originalName=row.value(QStringLiteral("name")).toString().trimmed();
            row.insert(QStringLiteral("id"),alternate);
            row.insert(QStringLiteral("name"),(originalName.isEmpty() ? id : originalName).left(4070)+QStringLiteral(" [alternative]"));
            if (byId.contains(alternate)) {
                if (byId.value(alternate)!=row && conflicts) conflicts->append(alternate);
                continue;
            }
        }
        const auto newId=row.value(QStringLiteral("id")).toString();
        rows.append(row); byId.insert(newId,row); if (added) added->append(newId);
    }
    return rows;
}
QByteArray safeGatewayLive(const QByteArray& raw, int* omittedSensitive=nullptr, int* omittedUnknown=nullptr)
{
    QJsonParseError error;
    const auto doc=QJsonDocument::fromJson(raw,&error);
    if (error.error!=QJsonParseError::NoError || !doc.isObject()) return {};
    const auto source=doc.object(); QJsonObject result; int sensitive=0, unknown=0;
    const auto countExtra=[&](const QJsonObject& object,const QSet<QString>& allowed) {
        for (auto it=object.begin();it!=object.end();++it) if (!allowed.contains(it.key())) {
            if (classify(QStringLiteral("nested/")+it.key())==Classification::Sensitive || containsSensitiveNestedField(it.value().toVariant())) ++sensitive;
            else ++unknown;
        }
    };
    countExtra(source,{"my_locator","callsign","beamwidth","park_az","park_el","tolerance","stall_timeout","stop_on_client_loss","limits","presets"});
    for (const auto* key:{"my_locator","callsign"}) if (source.contains(QLatin1String(key))) {
        if (!source.value(QLatin1String(key)).isString()) return {};
        result.insert(QLatin1String(key),source.value(QLatin1String(key)));
    }
    for (const auto* key:{"beamwidth","park_az","park_el","tolerance","stall_timeout"}) if (source.contains(QLatin1String(key))) {
        if (!source.value(QLatin1String(key)).isDouble()) return {};
        result.insert(QLatin1String(key),source.value(QLatin1String(key)));
    }
    if (source.contains(QStringLiteral("stop_on_client_loss"))) {
        if (!source.value(QStringLiteral("stop_on_client_loss")).isBool()) return {};
        result.insert(QStringLiteral("stop_on_client_loss"),source.value(QStringLiteral("stop_on_client_loss")));
    }
    if (source.contains(QStringLiteral("limits"))) {
        if (!source.value(QStringLiteral("limits")).isObject()) return {};
        const auto limits=source.value(QStringLiteral("limits")).toObject(); QJsonObject safe;
        countExtra(limits,{"az_min","az_max","el_min","el_max"});
        for (const auto* key:{"az_min","az_max","el_min","el_max"})
            if (limits.contains(QLatin1String(key))) {
                if (!limits.value(QLatin1String(key)).isDouble()) return {};
                safe.insert(QLatin1String(key),limits.value(QLatin1String(key)));
            }
        result.insert(QStringLiteral("limits"),safe);
    }
    if (source.contains(QStringLiteral("presets"))) {
        if (!source.value(QStringLiteral("presets")).isArray()) return {};
        QJsonArray safe;
        for (const auto& entry:source.value(QStringLiteral("presets")).toArray()) {
            if (!entry.isObject()) return {};
            const auto preset=entry.toObject(); QJsonObject clean;
            countExtra(preset,{"name","az","el"});
            for (const auto* key:{"name","az","el"}) if (preset.contains(QLatin1String(key))) {
                const auto value=preset.value(QLatin1String(key));
                if ((QLatin1String(key)==QLatin1String("name") && !value.isString())
                    || (QLatin1String(key)!=QLatin1String("name") && !value.isDouble() && !value.isNull())) return {};
                clean.insert(QLatin1String(key),value);
            }
            safe.append(clean);
        }
        result.insert(QStringLiteral("presets"),safe);
    }
    if (omittedSensitive) *omittedSensitive+=sensitive;
    if (omittedUnknown) *omittedUnknown+=unknown;
    return QJsonDocument(result).toJson(QJsonDocument::Compact);
}
std::optional<QVariantList> safeWatchFiles(const QVariant& value, int* omittedSensitive=nullptr, int* omittedUnknown=nullptr)
{
    if (value.typeId()!=QMetaType::QVariantList) return std::nullopt;
    const auto list=value.toList(); if (list.size()>256) return std::nullopt;
    QVariantList result; int sensitive=0, unknown=0;
    for (const auto& entry : list) {
        if (entry.typeId()!=QMetaType::QVariantMap) return std::nullopt;
        const auto row=entry.toMap();
        for (auto it=row.cbegin();it!=row.cend();++it) {
            if (it.key()==QLatin1String("path") || it.key()==QLatin1String("label") || it.key()==QLatin1String("enabled")) continue;
            if (classify(QStringLiteral("nested/")+it.key())==Classification::Sensitive || containsSensitiveNestedField(it.value())) ++sensitive;
            else ++unknown;
        }
        const auto path=row.value(QStringLiteral("path")); const auto label=row.value(QStringLiteral("label"));
        const auto enabled=row.value(QStringLiteral("enabled"));
        if (path.typeId()!=QMetaType::QString || path.toString().trimmed().isEmpty() || path.toString().size()>4096
            || (label.isValid() && label.typeId()!=QMetaType::QString) || label.toString().size()>512
            || (enabled.isValid() && !validLegacyPortableBoolean(enabled))) return std::nullopt;
        result.append(QVariantMap{{QStringLiteral("path"),path.toString()},
                                  {QStringLiteral("label"),label.toString()},{QStringLiteral("enabled"),false}});
    }
    if (omittedSensitive) *omittedSensitive+=sensitive;
    if (omittedUnknown) *omittedUnknown+=unknown;
    return result;
}
std::optional<QString> safeClusterSources(const QVariant& value, int* omittedSensitive, int* omittedUnknown = nullptr)
{
    if (value.typeId()!=QMetaType::QString) return std::nullopt;
    QJsonParseError error; const auto doc=QJsonDocument::fromJson(value.toString().toUtf8(),&error);
    if (error.error!=QJsonParseError::NoError || !doc.isArray() || doc.array().size()>256) return std::nullopt;
    QJsonArray rows; QSet<QString> ids;
    for (const auto& entry : doc.array()) {
        const auto row=entry.toObject();
        const auto id=row.value("id").toString(); const auto host=row.value("host").toString();
        const auto type=row.value("type").toString(); const auto name=row.value("name").toString();
        const auto login=row.value("login").toString();
        const auto textFieldOk=[&row](const char* key) { const auto field=row.value(QLatin1String(key)); return field.isUndefined() || field.isString(); };
        const auto port=row.value("port");
        if (!entry.isObject() || id.trimmed().isEmpty() || id.size()>128 || ids.contains(id)
            || host.size()>512 || host.contains(QLatin1Char('@')) || host.contains(QLatin1Char('/'))
            || host.contains(QLatin1Char('?')) || host.contains(QLatin1Char('#')) || host.contains(QLatin1Char('\n'))
            || name.size()>256 || login.size()>256 || type.size()>32
            || !textFieldOk("id") || !textFieldOk("name") || !textFieldOk("type")
            || !textFieldOk("host") || !textFieldOk("login") || !textFieldOk("commands")
            || (!port.isUndefined() && (!port.isDouble() || port.toDouble()!=port.toInt(-1) || port.toInt()<0 || port.toInt()>65535))
            || (!row.value("enabled").isUndefined() && !row.value("enabled").isBool())) return std::nullopt;
        ids.insert(id);
        if (!row.value("commands").toString().isEmpty() && omittedSensitive) ++*omittedSensitive;
        static const QSet<QString> fields{"id","name","type","host","port","login","enabled","commands"};
        for (auto it=row.constBegin(); it!=row.constEnd(); ++it) {
            if (fields.contains(it.key())) continue;
            const auto field=it.key().toLower();
            const bool sensitive=field.contains(QLatin1String("password")) || field.contains(QLatin1String("token"))
                || field.contains(QLatin1String("secret")) || field.contains(QLatin1String("credential"))
                || field.contains(QLatin1String("apikey")) || field.contains(QLatin1String("api_key"));
            if (sensitive && omittedSensitive) ++*omittedSensitive;
            else if (!sensitive && omittedUnknown) ++*omittedUnknown;
        }
        QJsonObject safe{{"id",id},{"name",name},{"type",type},{"host",host},
                         {"port",row.value("port").toInt()},{"login",login},
                         {"enabled",row.value("enabled").toBool(true)},{"commands",QString()}};
        rows.append(safe);
    }
    return QString::fromUtf8(QJsonDocument(rows).toJson(QJsonDocument::Compact));
}
}

bool validRecoveryRadioProfiles(const QByteArray& data)
{
    const auto checked=safeRadioProfiles(data);
    const auto source=QJsonDocument::fromJson(data);
    const auto safe=QJsonDocument::fromJson(checked);
    return source.isArray() && !source.array().isEmpty() && safe.isArray() && source.array()==safe.array();
}

Classification classify(const QString& key)
{
    const QString lower = key.toLower();
    // Historical installations can still contain these outside the keychain.
    // Deny on both export and import, regardless of the advertised scope.
    if (lower.startsWith(QStringLiteral("credentials/"))
        || lower.contains(QStringLiteral("password"))
        || lower.contains(QStringLiteral("apikey"))
        || lower.contains(QStringLiteral("api_key"))
        || lower.contains(QStringLiteral("credential"))
        || lower.contains(QStringLiteral("secret"))
        || lower.contains(QStringLiteral("token")))
        return Classification::Sensitive;
    if (lower.startsWith(QLatin1String("watch/until/")) || lower == QLatin1String("decodium/recovereduntil"))
        return Classification::Unknown; // operational cursor belongs to the source log
    if (lower == QLatin1String("updates/lastcheck"))
        return Classification::Unknown; // each installation must schedule its own update check
    if (lower == QLatin1String("n1mm/importedport") || lower == QLatin1String("api/importedport")
        || lower == QLatin1String("udp/importedport") || lower == QLatin1String("udp/importedmulticastgroup")
        || lower == QLatin1String("udp/importedforward") || lower == QLatin1String("decolink/importedenabled")
        || lower == QLatin1String("decolink/importedport") || lower == QLatin1String("hamhublink/importedenabled")
        || lower == QLatin1String("hamhublink/importedport")) return Classification::Unknown; // local pending review
    // Recovery snapshots can contain arbitrary malformed user data. The active
    // validated custom-field definition is transferred separately.
    if (lower.startsWith(QLatin1String("ui/newqso/customfieldsrecovery/")))
        return Classification::Unknown;
    // Log-library entries contain machine-local paths and recent-use state.
    // Do not export them or accept them even with device settings selected.
    if (lower.startsWith(QLatin1String("logs/list/")) || lower==QLatin1String("logs/list"))
        return Classification::Unknown;
    if (lower == QLatin1String("qsl/wavelogtransferpending"))
        return Classification::Unknown; // destination-only transition
    if (lower == QLatin1String("dvk/transferreview") || lower == QLatin1String("dvk/transferreviewcanceled"))
        return Classification::Unknown; // local safety state after an interrupted import
    if (lower == QLatin1String("rig/importedprofilespending"))
        return Classification::Unknown; // locally reviewed candidate, not an active device profile
    if (lower == QLatin1String("rig/profilesrecovery"))
        return Classification::Sensitive; // may contain arbitrary damaged legacy data
    if (lower == QLatin1String("layout/contestmodeon") || lower == QLatin1String("layout/precontesthidden")
        || lower == QLatin1String("layout/precontestdetached") || lower == QLatin1String("layout/precontestvisibility"))
        return Classification::Unknown; // transient state of the source log's contest session
    // The schedule and retention are preferences, unlike the directory and
    // enable switch which need review on the destination machine.
    if (lower == QLatin1String("backup/time") || lower == QLatin1String("backup/keep"))
        return Classification::Portable;
    // This is a visual preference, not the rotor-window screen placement.
    if (lower == QLatin1String("rotorwindow/nightmode")) return Classification::Portable;
    // This controls how received QSO messages are interpreted; it is not a
    // local listener address or port.
    if (lower == QLatin1String("udp/preferloggedadif")) return Classification::Portable;
    // The startup prompt is a user preference; the log paths remain local.
    if (lower == QLatin1String("logs/askatstart")) return Classification::Portable;
    if (lower.startsWith(QLatin1String("qsl/explicitretryhistory/")))
        return Classification::Unknown; // history references the source log and QSO IDs
    static const QStringList connectionPrefixes{
        "rig/", "rotor/", "so2r/", "udp/", "net/", "logs/"};
    for (const auto& prefix : connectionPrefixes)
        if (lower.startsWith(prefix)) return Classification::Device;
    if (lower == QLatin1String("cluster/bandradioroutes") || lower == QLatin1String("cluster/bandrotorroutes")
        || lower == QLatin1String("cluster/autopointrotor") || lower == QLatin1String("cluster/routebandchanges"))
        return Classification::Device;
    static const QSet<QString> windowGeometry{
        QStringLiteral("layout/windowx"),QStringLiteral("layout/windowy"),
        QStringLiteral("layout/windowwidth"),QStringLiteral("layout/windowheight"),
        QStringLiteral("layout/popx"),QStringLiteral("layout/popy"),
        QStringLiteral("layout/popwidth"),QStringLiteral("layout/popheight")};
    if (windowGeometry.contains(lower)
        || (lower.startsWith(QLatin1String("layout/panel/"))
            && (lower.endsWith(QLatin1String("/windowx")) || lower.endsWith(QLatin1String("/windowy"))
                || lower.endsWith(QLatin1String("/windowwidth")) || lower.endsWith(QLatin1String("/windowheight")))))
        return Classification::Device;
    if (lower == QLatin1String("cards/card")) return Classification::Portable;
    // Automatic service uploads depend on credentials and station routing on
    // this computer. Preserve the setting for review, never enable it during
    // an import.
    if (lower.startsWith(QStringLiteral("qsl/auto/")))
        return Classification::Device;
    // Settings absent from the narrower Cloud sync policy still belong in an
    // explicit station transfer. Hardware and local listeners require review.
    static const QStringList portablePrefixes{
        "mail/", "logcolors/", "worldclock/", "solar/", "callbook/",
        "confirmations/", "log/", "lotw/", "bandmap/", "newqsoqueue/", "qslplanner/",
        "chat/", "map/"};
    for (const auto& prefix : portablePrefixes)
        if (lower.startsWith(prefix)) return Classification::Portable;
    if (lower == QLatin1String("dvk/labels") || lower == QLatin1String("dvk/repeat"))
        return Classification::Portable;
    if (lower == QLatin1String("cw/neuralmodelautoload")) return Classification::Device;
    static const QStringList devicePrefixes{
        "rotor2/", "rotorgateway/", "dvk/", "contestaudio/", "watch/",
        "decolink/", "hamhublink/", "decodium/", "serial/", "api/",
        "cardswindow/", "clusterwindow/", "rotorwindow/", "incomingballoon/",
        "chatwindow/", "contestwindow/", "statswindow/", "mirror/"};
    for (const auto& prefix : devicePrefixes)
        if (lower.startsWith(prefix)) return Classification::Device;
    switch (cloudsettings::scopeOf(key)) {
    case cloudsettings::Scope::Portable:
    case cloudsettings::Scope::Station: return Classification::Portable;
    case cloudsettings::Scope::Device: return Classification::Device;
    case cloudsettings::Scope::Unknown: return Classification::Unknown;
    }
    return Classification::Unknown;
}

namespace {
const QString kFilterProfileUuid = QStringLiteral("__transferProfileUuid");
QVariantMap cleanLogFilter(const QVariantMap& filter, int* unknown, int* sensitive, bool* usable)
{
    if (usable) *usable=true;
    static const QSet<QString> allowed{"text","bands","modes","month","dxcc","qsl","profile","tag","dateFrom","dateTo","fields",kFilterProfileUuid};
    QVariantMap result;
    for (auto it=filter.cbegin();it!=filter.cend();++it) {
        if (!allowed.contains(it.key())) {
            if (classify(QStringLiteral("layout/")+it.key())==Classification::Sensitive) { if (sensitive) ++*sensitive; }
            else if (unknown) ++*unknown;
            // An unknown property may be a filter criterion introduced by a
            // newer version; dropping it could silently broaden the search.
            if (usable) *usable=false;
            continue;
        }
        // Field filters are plain text. Reject nested structures so they
        // cannot carry unrelated objects into an unprotected settings file.
        if (it.key()==QLatin1String("fields")) {
            if (it.value().typeId()!=QMetaType::QVariantMap) { if (unknown) ++*unknown; if (usable) *usable=false; continue; }
            QVariantMap fields;
            const auto original=it.value().toMap();
            for (auto f=original.cbegin();f!=original.cend();++f) {
                if (f.value().typeId()!=QMetaType::QString) { if (unknown) ++*unknown; if (usable) *usable=false; continue; }
                fields.insert(f.key(),f.value());
            }
            result.insert(it.key(),fields);
        } else if (it.key()==QLatin1String("bands") || it.key()==QLatin1String("modes")) {
            bool valid=it.value().typeId()==QMetaType::QStringList;
            if (it.value().typeId()==QMetaType::QVariantList) {
                valid=true; for (const auto& v : it.value().toList()) if (v.typeId()!=QMetaType::QString) { valid=false; break; }
            }
            if (valid) result.insert(it.key(),it.value()); else { if (unknown) ++*unknown; if (usable) *usable=false; }
        } else {
            const auto type=it.value().typeId();
            const bool number=it.key()==QLatin1String("profile") || it.key()==QLatin1String("dxcc");
            bool valid=type==QMetaType::QString;
            if (number) {
                valid=type==QMetaType::QString || type==QMetaType::Int || type==QMetaType::UInt
                    || type==QMetaType::LongLong || type==QMetaType::ULongLong || type==QMetaType::Double;
                if (valid && type==QMetaType::Double) {
                    const double v=it.value().toDouble();
                    valid=std::isfinite(v) && v>=0 && v<=std::numeric_limits<int>::max() && std::floor(v)==v;
                } else if (valid) {
                    bool ok=false; const auto v=it.value().toLongLong(&ok);
                    valid=ok && v>=0 && v<=std::numeric_limits<int>::max();
                }
            }
            if (valid)
                result.insert(it.key(),it.value());
            else { if (unknown) ++*unknown; if (usable) *usable=false; }
        }
    }
    return result;
}
QVariantMap exportLogFilters(const QVariantMap& filters, const QList<StationProfile>& profiles, int* omitted, int* sensitive)
{
    QHash<qint64, QString> uuids;
    for (const auto& p : profiles)
        if (!p.deleted && p.id > 0 && !p.uuid.trimmed().isEmpty()) uuids.insert(p.id, p.uuid);
    QVariantMap result;
    for (auto it=filters.cbegin(); it!=filters.cend(); ++it) {
        if (it.value().typeId()!=QMetaType::QVariantMap) { ++*omitted; continue; }
        const auto original=it.value().toMap();
        bool usable=false; auto filter=cleanLogFilter(original,omitted,sensitive,&usable); filter.remove(kFilterProfileUuid);
        if (!usable) continue;
        if (original.contains(QStringLiteral("profile")) && !filter.contains(QStringLiteral("profile"))) { ++*omitted; continue; }
        bool ok=true; const auto id=filter.contains(QStringLiteral("profile"))
            ? filter.value(QStringLiteral("profile")).toLongLong(&ok) : 0;
        if (!ok || id<0 || (id>0 && !uuids.contains(id))) { ++*omitted; continue; }
        if (id>0) { filter.remove(QStringLiteral("profile")); filter.insert(kFilterProfileUuid,uuids.value(id)); }
        result.insert(it.key(),filter);
    }
    return result;
}
QVariantMap restoreLogFilters(const QVariantMap& incoming, const QVariantMap& existing,
                              const QList<StationProfile>& profiles, QStringList* kept)
{
    QHash<QString, qint64> ids;
    for (const auto& p : profiles) if (!p.deleted && p.id>0) ids.insert(p.uuid,p.id);
    QVariantMap result=existing;
    for (auto it=incoming.cbegin(); it!=incoming.cend(); ++it) {
        bool valid=it.value().typeId()==QMetaType::QVariantMap;
        const auto original=it.value().toMap();
        bool usable=false; auto filter=cleanLogFilter(original,nullptr,nullptr,&usable); valid=valid && usable;
        if ((original.contains(QStringLiteral("profile")) && !filter.contains(QStringLiteral("profile")))
            || (original.contains(kFilterProfileUuid) && !filter.contains(kFilterProfileUuid))) valid=false;
        if (filter.contains(kFilterProfileUuid)) {
            const auto v=filter.take(kFilterProfileUuid);
            const auto uuid=v.toString();
            valid=valid && v.typeId()==QMetaType::QString && !uuid.isEmpty() && ids.contains(uuid)
                  && !filter.contains(QStringLiteral("profile"));
            if (valid) filter.insert(QStringLiteral("profile"),ids.value(uuid));
        } else if (filter.contains(QStringLiteral("profile"))) {
            bool ok=false; const auto id=filter.value(QStringLiteral("profile")).toLongLong(&ok);
            valid=valid && ok && id==0; // old row IDs cannot identify a station in this log
        }
        if (valid && (!existing.contains(it.key()) || existing.value(it.key()).toMap()==filter))
            result.insert(it.key(),filter);
        else if (valid) {
            if (kept) kept->append(QStringLiteral("layout/savedFilters/")+it.key());
        }
        else {
            if (existing.contains(it.key())) result.insert(it.key(),existing.value(it.key()));
            if (kept) kept->append(QStringLiteral("layout/savedFilters/")+it.key());
        }
    }
    return result;
}
bool mergeClusterSources(const QVariant& incomingValue, const QVariant& existingValue,
                         QString* result, QStringList* kept, QString* error)
{
    const auto incoming=safeClusterSources(incomingValue,nullptr);
    if (!incoming) { if (error) *error=QStringLiteral("Invalid cluster sources"); return false; }
    QJsonArray rows;
    if (existingValue.isValid() && !existingValue.toString().isEmpty()) {
        QJsonParseError parse; const auto doc=QJsonDocument::fromJson(existingValue.toString().toUtf8(),&parse);
        if (existingValue.typeId()!=QMetaType::QString || parse.error!=QJsonParseError::NoError || !doc.isArray()) {
            if (error) *error=QStringLiteral("Cannot merge existing cluster sources"); return false;
        }
        rows=doc.array();
    }
    QSet<QString> ids;
    for (const auto& value : rows) {
        if (!value.isObject() || value.toObject().value("id").toString().isEmpty()) {
            if (error) *error=QStringLiteral("Cannot merge existing cluster sources"); return false;
        }
        ids.insert(value.toObject().value("id").toString());
    }
    for (const auto& value : QJsonDocument::fromJson(incoming->toUtf8()).array()) {
        const auto id=value.toObject().value("id").toString();
        if (ids.contains(id)) { if (kept) kept->append(QStringLiteral("cluster/sources/")+id); continue; }
        if (rows.size()>=256) { if (error) *error=QStringLiteral("Too many cluster sources"); return false; }
        auto source=value.toObject();
        // Do not connect before protected login commands and credentials have
        // been restored and the operator has reviewed the destination.
        source.insert(QStringLiteral("enabled"),false);
        ids.insert(id); rows.append(source);
    }
    *result=QString::fromUtf8(QJsonDocument(rows).toJson(QJsonDocument::Compact));
    return true;
}
}

QVariant encodeValue(const QVariant& value)
{
    const QVariant ordinary = cloudsettings::pack(value);
    // QJsonValue cannot represent unsigned integers above INT64_MAX as an
    // integer. Preserve these in the existing pinned Qt stream envelope.
    const bool largeUnsigned = value.typeId() == QMetaType::ULongLong
        && value.toULongLong() > static_cast<quint64>(std::numeric_limits<qint64>::max());
    if (!largeUnsigned && (ordinary.typeId() != QMetaType::QVariantMap
        || !ordinary.toMap().contains(QStringLiteral("__qvariant__")))) return ordinary;
    QByteArray bytes;
    QDataStream stream(&bytes, QIODevice::WriteOnly);
    stream.setVersion(QDataStream::Qt_6_0);
    stream << value;
    return QVariantMap{{QStringLiteral("__qvariant_qt6_0__"), QString::fromLatin1(bytes.toBase64())}};
}

QVariant decodeValue(const QVariant& value)
{
    if (value.typeId() != QMetaType::QVariantMap) return value;
    const auto wrapper = value.toMap();
    const bool pinned = wrapper.contains(QStringLiteral("__qvariant_qt6_0__"));
    const bool legacy = wrapper.contains(QStringLiteral("__qvariant__"));
    if (!pinned && !legacy) return value;
    if (pinned == legacy || wrapper.size() != 1) return {};
    const QVariant encodedValue = wrapper.value(pinned ? QStringLiteral("__qvariant_qt6_0__") : QStringLiteral("__qvariant__"));
    if (encodedValue.typeId() != QMetaType::QString) return {};
    const auto encoded = encodedValue.toString().toLatin1();
    const auto decoded = QByteArray::fromBase64Encoding(encoded, QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded || decoded.decoded.size() > 16 * 1024 * 1024) return {};
    QDataStream stream(decoded.decoded);
    if (pinned) stream.setVersion(QDataStream::Qt_6_0);
    QVariant result;
    stream >> result;
    return stream.status() == QDataStream::Ok && stream.atEnd() ? result : QVariant();
}

QByteArray exportSettings(QSettings& settings)
{
    return exportSettings(settings, {}, {});
}

QByteArray exportSettings(QSettings& settings, const QList<StationProfile>& profiles,
                          const QString& activeProfileUuid)
{
    QVariantMap portable, device;
    int omittedUnknown = 0, omittedSensitive = 0;
    QVariant awardProfileUuid;
    for (const QString& key : settings.allKeys()) {
        if (protectedKeyCaseAlias(key)) { ++omittedUnknown; continue; }
        if ((key==QLatin1String("n1mm/port") || key==QLatin1String("api/port") || key==QLatin1String("udp/port")) && !validListenerPort(settings.value(key))) { ++omittedUnknown; continue; }
        if ((key==QLatin1String("udp/multicastGroup") || key==QLatin1String("udp/forward")) && !safeDeviceEndpoint(settings.value(key))) { ++omittedUnknown; continue; }
        if ((key==QLatin1String("decolink/enabled") || key==QLatin1String("hamhublink/enabled")) && !validLegacyPortableBoolean(settings.value(key))) { ++omittedUnknown; continue; }
        if ((key==QLatin1String("decolink/port") || key==QLatin1String("hamhublink/port")) && (!validListenerPort(settings.value(key)) || settings.value(key).toInt()==0)) { ++omittedUnknown; continue; }
        if (!validBackupPreference(key, settings.value(key))) { ++omittedUnknown; continue; }
        if (!validAwardCreditPreference(key,settings.value(key))) { ++omittedUnknown; continue; }
        if (key==QLatin1String("logs/askAtStart") && !validLegacyPortableBoolean(settings.value(key))) { ++omittedUnknown; continue; }
        if (key == QLatin1String("cloud/server") && !safeCloudServer(settings.value(key))) {
            ++omittedSensitive; continue;
        }
        if (deviceEndpointKey(key) && !safeDeviceEndpoint(settings.value(key))) { ++omittedSensitive; continue; }
        if (key==QLatin1String("ui/newQso/customFields") && !validCustomFieldSettings(settings.value(key))) {
            ++omittedUnknown; continue;
        }
        if (key==QLatin1String("ui/newQso/visibleFields") && !validVoiceLabels(settings.value(key))) {
            ++omittedUnknown; continue;
        }
        if (key==QLatin1String("cluster/assistantPreferences") && !validAssistantPreferences(settings.value(key))) {
            ++omittedUnknown; continue;
        }
        if ((key==QLatin1String("cluster/filter") || key==QLatin1String("cluster/savedFilters") || key==QLatin1String("cluster/rules"))
            && !validClusterFilterSettings(key,settings.value(key))) { ++omittedUnknown; continue; }
        if (key==QLatin1String("dvk/labels") && !validVoiceLabels(settings.value(key))) { ++omittedUnknown; continue; }
        // Award filters store a local SQLite row ID. A different log may use
        // that same number for a different station; only UUIDs travel.
        if (key == QLatin1String("awards/profile")) {
            bool ok = false;
            const qint64 id = settings.value(key).toLongLong(&ok);
            if (ok && id == 0) awardProfileUuid = QString();
            else if (ok && id > 0) {
                for (const auto& profile : profiles)
                    if (!profile.deleted && profile.id == id && !profile.uuid.trimmed().isEmpty()) {
                        awardProfileUuid = profile.uuid; break;
                    }
            }
            if (!awardProfileUuid.isValid()) ++omittedUnknown;
            continue;
        }
        if (key == QLatin1String("layout/savedFilters")) {
            const QVariant filters=settings.value(key);
            if (filters.typeId()==QMetaType::QVariantMap)
                portable.insert(key,encodeValue(exportLogFilters(filters.toMap(),profiles,&omittedUnknown,&omittedSensitive)));
            else ++omittedUnknown;
            continue;
        }
        if (key == QLatin1String("cluster/sources")) {
            const auto sources=safeClusterSources(settings.value(key),&omittedSensitive,&omittedUnknown);
            if (sources) portable.insert(key,*sources); else ++omittedUnknown;
            continue;
        }
        const auto group = classify(key);
        if ((group==Classification::Portable || group==Classification::Device) && containsNonFiniteNumber(settings.value(key))) {
            ++omittedUnknown; continue;
        }
        if ((group==Classification::Portable || group==Classification::Device)
            && key!=QLatin1String("rig/profiles") && key!=QLatin1String("watch/files")
            && key!=QLatin1String("rotorGateway/live")
            && (containsSensitiveNestedField(settings.value(key)) || (endpointField(key) && sensitiveUrl(settings.value(key))))) { ++omittedSensitive; continue; }
        if (group == Classification::Portable)
            portable.insert(key, encodeValue(settings.value(key)));
        else if (group == Classification::Device) {
            if (key == QLatin1String("rig/profiles")) {
                const auto profilesJson = safeRadioProfiles(settings.value(key).toByteArray(),&omittedUnknown,&omittedSensitive);
                if (!profilesJson.isEmpty()) device.insert(key, encodeValue(profilesJson));
                else ++omittedUnknown;
            } else if (key == QLatin1String("watch/files")) {
                const auto watches=safeWatchFiles(settings.value(key),&omittedSensitive,&omittedUnknown);
                if (watches) device.insert(key,encodeValue(*watches)); else ++omittedUnknown;
            } else if (key == QLatin1String("rotorGateway/live")) {
                const auto live = safeGatewayLive(settings.value(key).toByteArray(),&omittedSensitive,&omittedUnknown);
                if (!live.isEmpty()) device.insert(key, encodeValue(live)); else ++omittedUnknown;
            } else {
                device.insert(key, encodeValue(settings.value(key)));
            }
        } else if (group == Classification::Sensitive) ++omittedSensitive;
        else ++omittedUnknown;
    }
    // Contest mode temporarily detaches the normal dashboard. Export the
    // saved normal state instead of that transient arrangement.
    if (settings.value(QStringLiteral("layout/contestModeOn"),false).toBool()) {
        for (const auto& pair : {qMakePair(QStringLiteral("layout/preContestHidden"),QStringLiteral("layout/hiddenPanels")),
                                 qMakePair(QStringLiteral("layout/preContestDetached"),QStringLiteral("layout/detachedPanels"))}) {
            const auto value=settings.value(pair.first);
            if (settings.contains(pair.first) && value.typeId()==QMetaType::QString && value.toString().size()<=4096)
                portable.insert(pair.second,encodeValue(value));
            else { portable.remove(pair.second); ++omittedUnknown; }
        }
    }
    const auto stationKey=QStringLiteral("qsl/wavelogStationId");
    const auto bindingKey=QStringLiteral("qsl/wavelogStationServerHash");
    if (!decodeValue(portable.value(stationKey)).toString().isEmpty()
        && !validWavelogBinding(decodeValue(portable.value(bindingKey)).toString())) {
        const auto account=settings.value(QStringLiteral("credentials/wavelog/account")).toString().trimmed();
        if (!account.isEmpty()) {
            portable.insert(bindingKey,QString::fromLatin1(QCryptographicHash::hash(account.toUtf8(),QCryptographicHash::Sha256).toHex()));
        } else {
            portable.remove(stationKey); portable.remove(bindingKey);
            portable.remove(QStringLiteral("qsl/wavelogStationRevision"));
            ++omittedUnknown;
        }
    }
    QVariantList stations;
    for (const auto& p : profiles) {
        if (p.deleted || p.uuid.trimmed().isEmpty()) continue;
        stations.append(QVariantMap{{"uuid", p.uuid}, {"name", p.name},
            {"stationCallsign", p.stationCallsign}, {"operatorCall", p.operatorCall},
            {"myGridsquare", p.myGridsquare}, {"myCqZone", p.myCqZone},
            {"myItuZone", p.myItuZone}, {"myDxcc", p.myDxcc}, {"myRig", p.myRig},
            {"myAntenna", p.myAntenna}, {"defaultTxPwr", p.defaultTxPwr},
            {"lotwStationLocation", p.lotwStationLocation}, {"awardAccount", p.awardAccount},
            {"operatingLocation", p.operatingLocation}, {"validFrom", p.validFrom},
            {"validTo", p.validTo}, {"isDefault", p.isDefault}});
    }
    QVariantMap document{
        {QStringLiteral("format"), QStringLiteral("DecoDXLog settings")},
        {QStringLiteral("version"), 1},
        {QStringLiteral("portable"), portable},
        {QStringLiteral("device"), device},
        {QStringLiteral("omittedUnknownCount"), omittedUnknown},
        {QStringLiteral("omittedSensitiveCount"), omittedSensitive},
        {QStringLiteral("stationProfiles"), stations},
        {QStringLiteral("activeStationUuid"), activeProfileUuid}};
    if (awardProfileUuid.isValid()) document.insert(QStringLiteral("awardProfileUuid"), awardProfileUuid);
    return QJsonDocument::fromVariant(document).toJson(QJsonDocument::Indented);
}

bool readProfiles(const QByteArray& json, QList<StationProfile>* profiles,
                  QString* activeProfileUuid, QString* error)
{
    QVariantMap unused;
    if (!profiles || !activeProfileUuid || !readSettings(json, &unused, error)) return false;
    const QJsonObject root = QJsonDocument::fromJson(json).object();
    if (!root.value(QStringLiteral("stationProfiles")).isArray()
        || !root.value(QStringLiteral("activeStationUuid")).isString()) {
        if (error) *error = QStringLiteral("Missing station profiles");
        return false;
    }
    const QJsonArray rows = root.value(QStringLiteral("stationProfiles")).toArray();
    if (rows.size() > 10000) { if (error) *error = QStringLiteral("Too many station profiles"); return false; }
    QList<StationProfile> result;
    QSet<QString> seen;
    static const QSet<QString> supportedFields{"uuid", "name", "stationCallsign", "operatorCall",
        "myGridsquare", "myCqZone", "myItuZone", "myDxcc", "myRig", "myAntenna",
        "defaultTxPwr", "lotwStationLocation", "awardAccount", "operatingLocation",
        "validFrom", "validTo", "isDefault"};
    for (const QJsonValue& value : rows) {
        if (!value.isObject()) { if (error) *error = QStringLiteral("Invalid station profile"); return false; }
        const auto row = value.toObject();
        for (auto it=row.constBegin();it!=row.constEnd();++it) {
            if (!supportedFields.contains(it.key())) {
                if (error) *error=QCoreApplication::translate("SettingsTransfer", "Unsupported station profile field: %1").arg(it.key());
                return false;
            }
        }
        for (const char* field : {"uuid","name","stationCallsign","operatorCall","myGridsquare","myRig","myAntenna",
                                  "lotwStationLocation","awardAccount","operatingLocation","validFrom","validTo"}) {
            const auto v=row.value(QLatin1String(field));
            if ((!v.isUndefined() && (!v.isString() || v.toString().size()>4096))
                || ((QLatin1String(field)==QLatin1String("uuid") || QLatin1String(field)==QLatin1String("name")) && !v.isString())) {
                if (error) *error=QStringLiteral("Invalid station profile field: %1").arg(QLatin1String(field)); return false;
            }
        }
        for (const char* field : {"myCqZone","myItuZone","myDxcc"}) {
            const auto v=row.value(QLatin1String(field));
            if (!v.isUndefined() && (!v.isDouble() || v.toDouble()<0 || v.toDouble()>std::numeric_limits<int>::max()
                || v.toDouble()!=v.toInt(-1))) {
                if (error) *error=QStringLiteral("Invalid station profile field: %1").arg(QLatin1String(field)); return false;
            }
        }
        const auto power=row.value("defaultTxPwr"), isDefault=row.value("isDefault");
        if ((!power.isUndefined() && (!power.isDouble() || power.toDouble()<0))
            || (!isDefault.isUndefined() && !isDefault.isBool())) {
            if (error) *error=QStringLiteral("Invalid station profile values"); return false;
        }
        StationProfile p;
        p.uuid = row.value("uuid").toString().trimmed();
        p.name = row.value("name").toString();
        p.stationCallsign = row.value("stationCallsign").toString();
        if (p.uuid.isEmpty() || p.uuid.size() > 128 || p.name.isEmpty() || seen.contains(p.uuid)) {
            if (error) *error = QStringLiteral("Invalid or duplicated station profile identity"); return false;
        }
        seen.insert(p.uuid);
        p.operatorCall = row.value("operatorCall").toString();
        p.myGridsquare = row.value("myGridsquare").toString();
        p.myCqZone = row.value("myCqZone").toInt(); p.myItuZone = row.value("myItuZone").toInt();
        p.myDxcc = row.value("myDxcc").toInt(); p.myRig = row.value("myRig").toString();
        p.myAntenna = row.value("myAntenna").toString(); p.defaultTxPwr = row.value("defaultTxPwr").toDouble();
        p.lotwStationLocation = row.value("lotwStationLocation").toString();
        p.awardAccount = row.value("awardAccount").toString(); p.operatingLocation = row.value("operatingLocation").toString();
        p.validFrom = row.value("validFrom").toString(); p.validTo = row.value("validTo").toString();
        p.isDefault = row.value("isDefault").toBool();
        result.append(p);
    }
    const QString active = root.value(QStringLiteral("activeStationUuid")).toString();
    if (!active.isEmpty() && !seen.contains(active)) {
        if (error) *error = QStringLiteral("Active station profile is missing"); return false;
    }
    const auto awardProfile = root.value(QStringLiteral("awardProfileUuid"));
    if (!awardProfile.isUndefined() && (!awardProfile.isString()
        || (!awardProfile.toString().isEmpty() && !seen.contains(awardProfile.toString())))) {
        if (error) *error = QStringLiteral("Award station profile is missing or invalid"); return false;
    }
    *profiles = result; *activeProfileUuid = active;
    if (error) error->clear();
    return true;
}

bool readSettings(const QByteArray& json, QVariantMap* portable, QString* error)
{
    if (!portable || json.size() > 96 * 1024 * 1024) {
        if (error) *error = QStringLiteral("Invalid or oversized settings file");
        return false;
    }
    QJsonParseError parseError;
    const auto doc = QJsonDocument::fromJson(json, &parseError);
    const auto root = doc.object();
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()
        || root.value(QStringLiteral("format")).toString() != QLatin1String("DecoDXLog settings")
        || (root.value(QStringLiteral("version")).toInt(-1) != 1
            && root.value(QStringLiteral("version")).toInt(-1) != 2)
        || (root.value(QStringLiteral("version")).toInt(-1) == 2
            && !root.value(QStringLiteral("awardClaims")).isArray())
        || !root.value(QStringLiteral("portable")).isObject()
        || !root.value(QStringLiteral("device")).isObject()) {
        if (error) *error = QStringLiteral("Unrecognised settings file or version");
        return false;
    }
    // Unknown sections may contain settings from a newer version. Staging
    // rebuilds the document, so accepting them would silently discard data.
    static const QSet<QString> supportedSections{"format","version","portable","device",
        "omittedUnknownCount","omittedSensitiveCount","stationProfiles","activeStationUuid",
        "awardProfileUuid","resources","activityReport","savedReports","contestGoals",
        "dxCampaigns","qslRouteCosts","qslSelections","awardClaims","qsoReferenceIdentities",
        "approvedQsoMatches"};
    for (auto it=root.constBegin();it!=root.constEnd();++it) {
        if (!supportedSections.contains(it.key())) {
            if (error) *error=QCoreApplication::translate("SettingsTransfer", "Unsupported settings section: %1").arg(it.key());
            return false;
        }
    }
    QVariantMap safe;
    auto incoming = root.value(QStringLiteral("portable")).toObject().toVariantMap();
    // Earlier v1 files classified these preferences as device settings. They
    // are safe to migrate even on portable-only import; a portable entry wins
    // if a file happens to contain both copies.
    const auto oldDevice=root.value(QStringLiteral("device")).toObject().toVariantMap();
    for (const auto* key : {"backup/time", "backup/keep", "rotorWindow/nightMode", "udp/preferLoggedAdif", "logs/askAtStart"}) {
        const QString name=QLatin1String(key);
        if (incoming.contains(name) || !oldDevice.contains(name)) continue;
        const auto encoded=oldDevice.value(name), value=decodeValue(encoded);
        if (!value.isValid() || !validBackupPreference(name,value)
            || ((name==QLatin1String("rotorWindow/nightMode") || name==QLatin1String("udp/preferLoggedAdif") || name==QLatin1String("logs/askAtStart"))
                && !validLegacyPortableBoolean(value))) {
            if (error) *error=QStringLiteral("Invalid legacy preference: %1").arg(name); return false;
        }
        incoming.insert(name,encoded);
    }
    for (auto it = incoming.cbegin(); it != incoming.cend(); ++it) {
        if (protectedKeyCaseAlias(it.key())) { if (error) *error=QStringLiteral("Invalid setting name: %1").arg(it.key()); return false; }
        if (classify(it.key()) == Classification::Portable && it.key() != QLatin1String("awards/profile")) {
            if (containsNonFiniteNumber(decodeValue(it.value()))) {
                if (error) *error=QStringLiteral("Invalid numeric setting: %1").arg(it.key()); return false;
            }
            if (!validAwardCreditPreference(it.key(),decodeValue(it.value()))) {
                if (error) *error=QStringLiteral("Invalid award confirmation preference: %1").arg(it.key()); return false;
            }
            if (it.key()==QLatin1String("logs/askAtStart") && !validLegacyPortableBoolean(decodeValue(it.value()))) {
                if (error) *error=QStringLiteral("Invalid log startup preference"); return false;
            }
            if (it.key()!=QLatin1String("layout/savedFilters") && (containsSensitiveNestedField(decodeValue(it.value()))
                || (endpointField(it.key()) && sensitiveUrl(decodeValue(it.value()))))) {
                if (error) *error=QStringLiteral("Sensitive nested setting: %1").arg(it.key()); return false;
            }
            if (!validBackupPreference(it.key(), decodeValue(it.value()))) {
                if (error) *error=QStringLiteral("Invalid backup preference: %1").arg(it.key()); return false;
            }
            if (it.key()==QLatin1String("ui/newQso/customFields") && !validCustomFieldSettings(decodeValue(it.value()))) {
                if (error) *error=QStringLiteral("Invalid custom QSO fields"); return false;
            }
            if (it.key()==QLatin1String("ui/newQso/visibleFields") && !validVoiceLabels(decodeValue(it.value()))) {
                if (error) *error=QStringLiteral("Invalid visible QSO fields"); return false;
            }
            if (it.key()==QLatin1String("cluster/assistantPreferences") && !validAssistantPreferences(decodeValue(it.value()))) {
                if (error) *error=QStringLiteral("Invalid cluster assistant preferences"); return false;
            }
            if ((it.key()==QLatin1String("cluster/filter") || it.key()==QLatin1String("cluster/savedFilters") || it.key()==QLatin1String("cluster/rules"))
                && !validClusterFilterSettings(it.key(),decodeValue(it.value()))) {
                if (error) *error=QStringLiteral("Invalid cluster filter or alert rules: %1").arg(it.key()); return false;
            }
            if (it.key()==QLatin1String("dvk/labels") && !validVoiceLabels(decodeValue(it.value()))) {
                if (error) *error=QStringLiteral("Invalid voice message labels"); return false;
            }
            if (it.key()==QLatin1String("cloud/server") && !safeCloudServer(decodeValue(it.value()))) {
                if (error) *error=QStringLiteral("Invalid or sensitive cloud server URL"); return false;
            }
            if ((it.value().toMap().contains(QStringLiteral("__qvariant_qt6_0__"))
                 || it.value().toMap().contains(QStringLiteral("__qvariant__"))) && !decodeValue(it.value()).isValid()) {
                if (error) *error = QStringLiteral("Invalid packed setting: %1").arg(it.key()); return false;
            }
            if (it.key() == QLatin1String("layout/savedFilters")
                && (decodeValue(it.value()).typeId()!=QMetaType::QVariantMap || decodeValue(it.value()).toMap().size()>10000)) {
                if (error) *error = QStringLiteral("Invalid saved log filters"); return false;
            }
            if (it.key()==QLatin1String("layout/savedFilters")) {
                const auto filters=decodeValue(it.value()).toMap(); QVariantMap cleaned;
                for (auto f=filters.cbegin();f!=filters.cend();++f) {
                    if (f.value().typeId()!=QMetaType::QVariantMap) {
                        if (error) *error=QStringLiteral("Invalid saved filter: %1").arg(f.key()); return false;
                    }
                    const auto original=f.value().toMap(); bool usable=false;
                    const auto filter=cleanLogFilter(original,nullptr,nullptr,&usable);
                    if (!usable) { if (error) *error=QStringLiteral("Invalid saved filter: %1").arg(f.key()); return false; }
                    if ((original.contains(QStringLiteral("profile")) && !filter.contains(QStringLiteral("profile")))
                        || (original.contains(kFilterProfileUuid) && !filter.contains(kFilterProfileUuid))) continue;
                    cleaned.insert(f.key(),filter);
                }
                safe.insert(it.key(),encodeValue(cleaned));
            } else if (it.key()==QLatin1String("cluster/sources")) {
                int omittedUnknown=0;
                const auto sources=safeClusterSources(decodeValue(it.value()),nullptr,&omittedUnknown);
                if (!sources || omittedUnknown) {
                    if (error) *error=QCoreApplication::translate("SettingsTransfer", "Invalid or unsupported cluster sources"); return false;
                }
                safe.insert(it.key(),*sources);
            } else safe.insert(it.key(), it.value());
        }
    }
    *portable = safe;
    if (error) error->clear();
    return true;
}

bool readDeviceSettings(const QByteArray& json, QVariantMap* device, QString* error)
{
    QVariantMap unused;
    if (!device || !readSettings(json, &unused, error)) return false;
    const auto incoming = QJsonDocument::fromJson(json).object()
        .value(QStringLiteral("device")).toObject().toVariantMap();
    QVariantMap safe;
    for (auto it = incoming.cbegin(); it != incoming.cend(); ++it) {
        if (protectedKeyCaseAlias(it.key())) { if (error) *error=QStringLiteral("Invalid setting name: %1").arg(it.key()); return false; }
        // IDs and sync state are local even when a user reviews device data.
        if (classify(it.key()) == Classification::Device
            && it.key() != QLatin1String("net/id")
            && it.key() != QLatin1String("station/activeProfile")
            && !it.key().startsWith(QLatin1String("cloud/"))) {
            if (containsNonFiniteNumber(decodeValue(it.value()))) {
                if (error) *error=QStringLiteral("Invalid numeric setting: %1").arg(it.key()); return false;
            }
            if ((it.key()==QLatin1String("n1mm/port") || it.key()==QLatin1String("api/port") || it.key()==QLatin1String("udp/port")) && !validListenerPort(decodeValue(it.value()))) {
                if (error) *error=QStringLiteral("Invalid listener port"); return false;
            }
            if ((it.key()==QLatin1String("udp/multicastGroup") || it.key()==QLatin1String("udp/forward")) && !safeDeviceEndpoint(decodeValue(it.value()))) {
                if (error) *error=QStringLiteral("Invalid UDP setting"); return false;
            }
            if ((it.key()==QLatin1String("decolink/enabled") || it.key()==QLatin1String("hamhublink/enabled")) && !validLegacyPortableBoolean(decodeValue(it.value()))) {
                if (error) *error=QStringLiteral("Invalid link setting"); return false;
            }
            if ((it.key()==QLatin1String("decolink/port") || it.key()==QLatin1String("hamhublink/port")) && (!validListenerPort(decodeValue(it.value())) || decodeValue(it.value()).toInt()==0)) {
                if (error) *error=QStringLiteral("Invalid link port"); return false;
            }
            if (it.key()!=QLatin1String("rig/profiles") && it.key()!=QLatin1String("watch/files")
                && it.key()!=QLatin1String("rotorGateway/live") && (containsSensitiveNestedField(decodeValue(it.value()))
                    || (endpointField(it.key()) && sensitiveUrl(decodeValue(it.value()))))) {
                if (error) *error=QStringLiteral("Sensitive nested setting: %1").arg(it.key()); return false;
            }
            if ((it.value().toMap().contains(QStringLiteral("__qvariant_qt6_0__"))
                 || it.value().toMap().contains(QStringLiteral("__qvariant__"))) && !decodeValue(it.value()).isValid()) {
                if (error) *error = QStringLiteral("Invalid packed setting: %1").arg(it.key()); return false;
            }
            if (deviceEndpointKey(it.key()) && !safeDeviceEndpoint(decodeValue(it.value()))) {
                if (error) *error=QStringLiteral("Invalid or sensitive device endpoint: %1").arg(it.key()); return false;
            }
            if (it.key()==QLatin1String("rig/profiles")) {
                int omittedUnknown=0,omittedSensitive=0;
                const auto profiles=safeRadioProfiles(decodeValue(it.value()).toByteArray(),&omittedUnknown,&omittedSensitive);
                if (profiles.isEmpty() || omittedUnknown || omittedSensitive) {
                    if (error) *error=QCoreApplication::translate("SettingsTransfer", "Invalid or unsupported radio profile field"); return false;
                }
                safe.insert(it.key(),encodeValue(profiles)); continue;
            }
            if (it.key()==QLatin1String("rotorGateway/live")) {
                int omittedSensitive=0,omittedUnknown=0;
                const auto live=safeGatewayLive(decodeValue(it.value()).toByteArray(),&omittedSensitive,&omittedUnknown);
                if (live.isEmpty() || omittedSensitive || omittedUnknown) { if (error) *error=QCoreApplication::translate("SettingsTransfer", "Invalid or unsupported rotor gateway configuration"); return false; }
                safe.insert(it.key(),encodeValue(live)); continue;
            }
            if (it.key()==QLatin1String("watch/files")) {
                int omittedSensitive=0,omittedUnknown=0;
                const auto watches=safeWatchFiles(decodeValue(it.value()),&omittedSensitive,&omittedUnknown);
                if (!watches || omittedSensitive || omittedUnknown) { if (error) *error=QCoreApplication::translate("SettingsTransfer", "Invalid or unsupported watched files"); return false; }
                safe.insert(it.key(),encodeValue(*watches));
            } else safe.insert(it.key(), it.value());
        }
    }
    // Files exported before window geometry was classified as device data may
    // carry it in the portable section. Preserve it for explicit device import
    // only; a value already present in the device section takes precedence.
    const auto legacy=QJsonDocument::fromJson(json).object().value(QStringLiteral("portable")).toObject().toVariantMap();
    for (auto it=legacy.cbegin(); it!=legacy.cend(); ++it) {
        const auto key=it.key().toLower();
        const bool geometry=key==QLatin1String("layout/windowx") || key==QLatin1String("layout/windowy")
            || key==QLatin1String("layout/windowwidth") || key==QLatin1String("layout/windowheight")
            || key==QLatin1String("layout/popx") || key==QLatin1String("layout/popy")
            || key==QLatin1String("layout/popwidth") || key==QLatin1String("layout/popheight")
            || (key.startsWith(QLatin1String("layout/panel/"))
                && (key.endsWith(QLatin1String("/windowx")) || key.endsWith(QLatin1String("/windowy"))
                    || key.endsWith(QLatin1String("/windowwidth")) || key.endsWith(QLatin1String("/windowheight"))));
        if (geometry && !safe.contains(it.key()) && decodeValue(it.value()).isValid()) safe.insert(it.key(),it.value());
    }
    *device = safe;
    return true;
}

bool writeSettingsFile(const QString& path, const QByteArray& json, QString* error)
{
    QVariantMap portable, device, resources;
    QList<StationProfile> profiles;
    QString active;
    if (!readSettings(json, &portable, error) || !readDeviceSettings(json, &device, error)
        || !readProfiles(json, &profiles, &active, error) || !readResources(json, &resources, error)
        || !validateTransferMetadata(json, error)) return false;
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) *error = file.errorString();
        return false;
    }
    if (file.write(json) != json.size() || !file.commit()) {
        if (error) *error = file.errorString();
        return false;
    }
    if (error) error->clear();
    return true;
}

bool readSettingsFile(const QString& path, QByteArray* json, QString* error)
{
    if (!json) { if (error) *error = QStringLiteral("Missing output"); return false; }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) { if (error) *error = file.errorString(); return false; }
    if (file.size() > 96 * 1024 * 1024) { if (error) *error = QStringLiteral("Settings file is too large"); return false; }
    const QByteArray contents = file.readAll();
    if (file.error() != QFileDevice::NoError) { if (error) *error = file.errorString(); return false; }
    QVariantMap portable;
    QList<StationProfile> profiles;
    QString active;
    if (!readSettings(contents, &portable, error) || !readProfiles(contents, &profiles, &active, error)) return false;
    *json = contents;
    if (error) error->clear();
    return true;
}

bool protectedKnownLogDestination(QSettings& settings, const QString& destination)
{
    if (destination.isEmpty()) return false;
    settings.sync();
    if (settings.status()!=QSettings::NoError) return true;
    const QFileInfo target(destination);
    const auto targetIdentity=fileidentity::read(destination);
    const auto targetCanonical=target.canonicalFilePath();
    const int count=settings.beginReadArray(QStringLiteral("logs/list"));
    bool found=false;
    for (int i=0;i<count && !found;++i) {
        settings.setArrayIndex(i);
        const auto log=settings.value(QStringLiteral("path")).toString();
        if (log.isEmpty()) continue;
        for (const auto& suffix : {QString(),QStringLiteral("-wal"),QStringLiteral("-shm"),QStringLiteral("-journal")}) {
            const QFileInfo candidate(log+suffix);
            const auto candidateIdentity=fileidentity::read(candidate.filePath());
            const auto absoluteMatch=target.absoluteFilePath().compare(candidate.absoluteFilePath(),
#ifdef Q_OS_WIN
                Qt::CaseInsensitive
#else
                Qt::CaseSensitive
#endif
                )==0;
            if (absoluteMatch
                || (!targetCanonical.isEmpty() && targetCanonical==candidate.canonicalFilePath())
                || (!targetIdentity.isEmpty() && targetIdentity==candidateIdentity)) { found=true; break; }
        }
    }
    settings.endArray(); return found || settings.status()!=QSettings::NoError;
}

bool attachResources(QByteArray* json, const QString& resourceRoot, QString* error, const QString& localResourceRoot)
{
    QVariantMap portable;
    if (!json || !readSettings(*json, &portable, error)) return false;
    const QDir root(resourceRoot);
    QJsonObject resources;
    qint64 total = 0;
    QByteArray sourceCsv;
    for (const QString& name : resourceNames()) {
        const QDir source(name == QLatin1String("clublog-cty.xml") && !localResourceRoot.isEmpty()
                              ? localResourceRoot : root.path());
        const QFileInfo info(source.filePath(name));
        if (!info.exists()) continue;
        if (!info.isFile() || info.isSymLink() || QFileInfo(info.absolutePath()).isSymLink()
            || info.size() > 32 * 1024 * 1024
            || (total += info.size()) > 64 * 1024 * 1024) {
            if (error) *error = QStringLiteral("Resource is unsafe or too large: %1").arg(name);
            return false;
        }
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly)) { if (error) *error = file.errorString(); return false; }
        const QByteArray bytes = file.readAll();
        if (file.error() != QFileDevice::NoError || bytes.size() != info.size()) {
            if (error) *error = QStringLiteral("Could not read resource: %1").arg(name); return false;
        }
        if (name==QLatin1String("cty-eccezioni.txt")) {
            QMap<QString,CountryExceptionLine> entries;
            if (!parseCountryExceptionLines(bytes,&entries,true,error)) return false;
        }
        if (name==QLatin1String("clublog-cty.xml") && !validClubLogCtyResource(bytes,error)) return false;
        if (name==QLatin1String("cty.csv")) sourceCsv=bytes;
        resources.insert(name, QStringLiteral("z:") + QString::fromLatin1(qCompress(bytes, 9).toBase64()));
    }
    if (resources.contains(QStringLiteral("cty.dat"))) {
        QFile bundled(QStringLiteral(":/decolog/cty.csv")); Countries builtIn,local;
        if (!bundled.open(QIODevice::ReadOnly)) { if (error) *error=QStringLiteral("Cannot read the built-in CTY.CSV reference"); return false; }
        const auto bundledBytes=bundled.readAll();
        if (!builtIn.load(bundledBytes)) { if (error) *error=QStringLiteral("Invalid built-in CTY.CSV reference"); return false; }
        const auto effective=!sourceCsv.isEmpty() && local.load(sourceCsv) && local.version()>=builtIn.version() ? sourceCsv : bundledBytes;
        if (effective.size()>32*1024*1024 || (total+=effective.size())>64*1024*1024) {
            if (error) *error=QStringLiteral("Country reference is too large"); return false;
        }
        resources.insert(QStringLiteral("countries/reference.csv"),QStringLiteral("z:")+QString::fromLatin1(qCompress(effective,9).toBase64()));
    }
    const QDir awardBase(QDir(localResourceRoot.isEmpty() ? resourceRoot : localResourceRoot).filePath(QStringLiteral("awards")));
    if (QFileInfo(awardBase.path()).isSymLink() || QFileInfo(awardBase.filePath(QStringLiteral(".history"))).isSymLink()) {
        if (error) *error=QStringLiteral("Award rules directory is a symbolic link"); return false;
    }
    awards::AwardRuleCatalog awardCatalog;
    for (const bool history : {true,false}) {
        const QDir folder(history ? awardBase.filePath(QStringLiteral(".history")) : awardBase.path());
        const auto files=folder.entryInfoList({QStringLiteral("*.json")},QDir::Files|QDir::Hidden,QDir::Name);
        if (files.size()>1000) { if (error) *error=QStringLiteral("Too many award rule files"); return false; }
        for (const auto& info : files) {
            if (info.isSymLink() || info.size()>1024*1024 || total+info.size()>64*1024*1024) {
                if (error) *error=QStringLiteral("Award rule is unsafe or too large: %1").arg(info.fileName()); return false;
            }
            QFile file(info.filePath());
            if (!file.open(QIODevice::ReadOnly)) { if (error) *error=QStringLiteral("Cannot read award rule: %1").arg(info.fileName()); return false; }
            const auto bytes=file.readAll();
            if (file.error()!=QFileDevice::NoError || bytes.size()!=info.size()) { if (error) *error=QStringLiteral("Cannot read award rule: %1").arg(info.fileName()); return false; }
            QString why; const auto package=portableAwardRule(bytes,&why);
            if (!package || !awardCatalog.add(*package,&why)) { if (error) *error=QStringLiteral("Invalid award rule %1: %2").arg(info.fileName(),why); return false; }
            const auto name=awardRuleResourceName(*package,history);
            if (!resources.contains(name)) { total+=bytes.size(); resources.insert(name,QStringLiteral("z:")+QString::fromLatin1(qCompress(bytes,9).toBase64())); }
        }
    }
    const QDir lists(root.filePath(QStringLiteral("call-lists")));
    const QFileInfo manifestInfo(lists.filePath(QStringLiteral("lists.json")));
    if (manifestInfo.exists()) {
        if (QFileInfo(lists.path()).isSymLink() || manifestInfo.isSymLink() || !manifestInfo.isFile()
            || manifestInfo.size() > 1024 * 1024) {
            if (error) *error = QStringLiteral("Invalid callsign list configuration file"); return false;
        }
        QFile manifest(manifestInfo.filePath());
        if (!manifest.open(QIODevice::ReadOnly)) { if (error) *error = manifest.errorString(); return false; }
        QJsonArray rows;
        if (!parseListManifest(manifest.readAll(), &rows, error,true)) return false;
        QJsonArray portableRows;
        for (const auto& value : rows) {
            const auto row = value.toObject();
            const QFileInfo info(lists.filePath(row.value(QStringLiteral("cache")).toString()));
            if (!info.isFile() || info.isSymLink() || info.size() > 32 * 1024 * 1024) {
                if (error) *error = QStringLiteral("Missing or unsafe callsign list snapshot"); return false;
            }
            QFile snapshot(info.filePath());
            if (!snapshot.open(QIODevice::ReadOnly)) { if (error) *error = snapshot.errorString(); return false; }
            const QByteArray bytes = snapshot.readAll();
            if (snapshot.error() != QFileDevice::NoError || bytes.size() != info.size()) {
                if (error) *error = QStringLiteral("Cannot read callsign list snapshot"); return false;
            }
            const QString cache = listSnapshotName(bytes);
            const QString resource = QStringLiteral("call-lists/") + cache;
            if (!resources.contains(resource)) {
                if (total + bytes.size() > 64 * 1024 * 1024) {
                    if (error) *error = QStringLiteral("Callsign lists are too large"); return false;
                }
                total += bytes.size();
                resources.insert(resource, QStringLiteral("z:") + QString::fromLatin1(qCompress(bytes, 9).toBase64()));
            }
            QJsonObject options;
            const auto sourceOptions = row.value(QStringLiteral("options")).toObject();
            for (const auto& key : {"encoding", "delimiter", "header", "callColumn", "nameColumn", "clubColumn", "memberColumn", "qthColumn"})
                if (sourceOptions.contains(QLatin1String(key))) options.insert(QLatin1String(key), sourceOptions.value(QLatin1String(key)));
            portableRows.append(QJsonObject{{"id", row.value("id")}, {"label", row.value("label")},
                {"path", QString()}, {"cache", cache}, {"importedAt", row.value("importedAt")},
                {"enabled", row.value("enabled")}, {"options", options}});
        }
        const auto data = QJsonDocument(QJsonObject{{"version", 1}, {"sources", portableRows}}).toJson(QJsonDocument::Compact);
        if ((total += data.size()) > 64 * 1024 * 1024) { if (error) *error = QStringLiteral("Callsign lists are too large"); return false; }
        resources.insert(QStringLiteral("call-lists/lists.json"), QStringLiteral("z:") + QString::fromLatin1(qCompress(data, 9).toBase64()));
    }
    auto rootObject = QJsonDocument::fromJson(*json).object();
    auto portableObject = rootObject.value(QStringLiteral("portable")).toObject();
    if (portableObject.contains(QStringLiteral("cards/card"))) {
        QJsonParseError cardError;
        const auto cardDoc = QJsonDocument::fromJson(portableObject.value(QStringLiteral("cards/card")).toString().toUtf8(), &cardError);
        if (cardError.error != QJsonParseError::NoError || !cardDoc.isObject() || !validCardDesign(cardDoc.object())) {
            if (error) *error = QStringLiteral("Invalid QSL card design"); return false;
        }
        auto card = cardDoc.object();
        const QString path = card.value(QStringLiteral("template")).toString();
        if (!path.isEmpty()) {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly) || file.size() > 32 * 1024 * 1024
                || total + file.size() > 64 * 1024 * 1024) {
                if (error) *error = QStringLiteral("Cannot include QSL card image"); return false;
            }
            const auto bytes = file.readAll();
            if (file.error() != QFileDevice::NoError || bytes.size() != file.size()) {
                if (error) *error = QStringLiteral("Cannot read QSL card image"); return false;
            }
            if (!readableCardImage(bytes)) {
                if (error) *error = QStringLiteral("QSL card template is not a readable image"); return false;
            }
            total += bytes.size();
            const auto name = cardResourceName(bytes);
            resources.insert(name, QStringLiteral("z:") + QString::fromLatin1(qCompress(bytes, 9).toBase64()));
            card.insert(QStringLiteral("template"), QStringLiteral("@resource:") + name);
            portableObject.insert(QStringLiteral("cards/card"), QString::fromUtf8(QJsonDocument(card).toJson(QJsonDocument::Compact)));
        }
    }
    rootObject.insert(QStringLiteral("portable"), portableObject);
    rootObject.insert(QStringLiteral("resources"), resources);
    const QByteArray result = QJsonDocument(rootObject).toJson(QJsonDocument::Indented);
    if (result.size() > 96 * 1024 * 1024) { if (error) *error = QStringLiteral("Settings file is too large"); return false; }
    *json = result;
    if (error) error->clear();
    return true;
}

bool attachReportSettings(QByteArray* json, LogDatabase& db, QString* error)
{
    if (!json || !db.isOpen()) { if (error) *error = QStringLiteral("Log is not open"); return false; }
    QVariantMap portable;
    if (!readSettings(*json, &portable, error)) return false;
    auto root = QJsonDocument::fromJson(*json).object();
    const QString v1 = db.setting(QStringLiteral("activity_report_v1"));
    if (!v1.isEmpty()) {
        auto doc = QJsonDocument::fromJson(v1.toUtf8());
        if (doc.object().value(QStringLiteral("kind")) == QLatin1String("mode-filter-v2"))
            doc = QJsonDocument::fromJson(db.setting(QStringLiteral("activity_report_v2")).toUtf8());
        QJsonObject clean;
        if (!doc.isObject() || !cleanReportDefinition(doc.object(), &clean, error) || clean.isEmpty()) {
            if (error && error->isEmpty()) *error = QStringLiteral("Invalid saved activity report"); return false;
        }
        root.insert(QStringLiteral("activityReport"), clean);
    }
    QString listError;
    const auto definitions = activityreport::listDefinitions(db, &listError);
    if (!listError.isEmpty()) { if (error) *error = listError; return false; }
    QJsonArray saved;
    for (const auto& definition : definitions)
        saved.append(QJsonDocument::fromJson(activityreport::serializeDefinition(definition).toUtf8()).object());
    root.insert(QStringLiteral("savedReports"), saved);
    QJsonArray contestGoals;
    if (!contestcomparison::exportTransferGoals(db.connection(), &contestGoals, error)) return false;
    root.insert(QStringLiteral("contestGoals"), contestGoals);
    QString campaignError;
    const auto campaigns=dxcampaign::list(db,&campaignError);
    if (!campaignError.isEmpty() || campaigns.size()>1000) {
        if (error) *error=campaignError.isEmpty()?QStringLiteral("Too many campaigns"):campaignError; return false;
    }
    QJsonArray snapshots;
    for (const auto& campaign:campaigns) {
        const auto snapshot=dxcampaign::portableSnapshot(db,campaign,error);
        if (!snapshot) return false;
        snapshots.append(*snapshot);
    }
    root.insert(QStringLiteral("dxCampaigns"),snapshots);
    QJsonArray qslCosts;
    if (!qslplanner::exportTransferCosts(db,&qslCosts,error)) return false;
    root.insert(QStringLiteral("qslRouteCosts"),qslCosts);
    QJsonArray qslSelections;
    if (!qslplanner::exportTransferSelections(db,&qslSelections,error)) return false;
    root.insert(QStringLiteral("qslSelections"),qslSelections);
    // AwardClaim::fromJson tolerates malformed ID entries by dropping them.
    // Export must not turn a damaged claim into an apparently complete one.
    const auto rawClaims=db.setting(QStringLiteral("awards/claims"));
    if (!rawClaims.isEmpty()) {
        QJsonParseError parse; const auto document=QJsonDocument::fromJson(rawClaims.toUtf8(),&parse);
        if (parse.error!=QJsonParseError::NoError || !document.isArray()) {
            if (error) *error=QStringLiteral("Invalid saved award claims"); return false;
        }
        for (const auto& entry : document.array()) {
            if (!entry.isObject()) { if (error) *error=QStringLiteral("Invalid saved award claim"); return false; }
            const auto row=entry.toObject();
            if (!validClaimFields(row,false)) { if (error) *error=QStringLiteral("Unsupported or invalid saved award claim field"); return false; }
            for (const auto& key : claimIdKeys) {
                const auto ids=row.value(key);
                if (ids.isUndefined()) continue;
                if (!ids.isArray()) { if (error) *error=QStringLiteral("Invalid saved award claim references"); return false; }
                for (const auto& id : ids.toArray()) {
                    const double number=id.toDouble();
                    if (!id.isDouble() || !std::isfinite(number) || number<1 || number>9007199254740991.0 || std::floor(number)!=number) {
                        if (error) *error=QStringLiteral("Invalid saved award claim references"); return false;
                    }
                }
            }
        }
    }
    QString claimError; const auto claims=awards::AwardClaimStore::load(db,&claimError);
    if (!claimError.isEmpty() || claims.size()>1000) { if (error) *error=claimError.isEmpty()?QStringLiteral("Too many award claims"):claimError; return false; }
    QJsonArray portableClaims; QJsonObject referenceIdentities;
    for (const auto& claim : claims) {
        auto row=claim.toJson();
        const QList<QList<qint64>> lists{claim.qsoIds,claim.creditedQsoIds,claim.rejectedQsoIds};
        for (int i=0;i<claimIdKeys.size();++i) {
            QStringList uuids; if (!exportQsoReferences(db,lists.at(i),&uuids,error)) return false;
            for (int j=0;j<uuids.size();++j) {
                if (referenceIdentities.contains(uuids.at(j))) continue;
                QsoReferenceIdentity identity; QString why;
                if (qsoReferenceIdentity(db,lists.at(i).at(j),&identity,&why))
                    referenceIdentities.insert(uuids.at(j),identityJson(identity));
                else if (why!=QLatin1String("QSO identity is incomplete")) { if (error) *error=why; return false; }
            }
            row.remove(claimIdKeys.at(i)); row.insert(claimUuidKeys.at(i),QJsonArray::fromStringList(uuids));
        }
        portableClaims.append(row);
    }
    root.insert(QStringLiteral("awardClaims"),portableClaims);
    root.remove(QStringLiteral("qsoReferenceIdentities"));
    if (!referenceIdentities.isEmpty()) root.insert(QStringLiteral("qsoReferenceIdentities"),referenceIdentities);
    // Older readers ignore unknown sections. Require a newer format when the
    // file actually contains claims so they cannot silently discard them.
    if (!portableClaims.isEmpty()) root.insert(QStringLiteral("version"),2);
    QJsonArray checkedClaims; QJsonObject checkedIdentities;
    if (!normalizeTransferClaims(portableClaims,&checkedClaims,error)
        || !normalizeReferenceIdentities(root.value(QStringLiteral("qsoReferenceIdentities")),checkedClaims,&checkedIdentities,error)) return false;
    *json = QJsonDocument(root).toJson(QJsonDocument::Indented);
    return true;
}

bool validateTransferMetadata(const QByteArray& json,QString* error)
{
    QVariantMap portable;
    if (!readSettings(json,&portable,error)) return false;
    const auto root=QJsonDocument::fromJson(json).object();
    QJsonObject report,identities; QJsonArray saved,goals,campaigns,costs,selections,claims;
    return cleanReportDefinition(root.value(QStringLiteral("activityReport")),&report,error)
        && cleanSavedReports(root.value(QStringLiteral("savedReports")),&saved,error)
        && contestcomparison::normalizeTransferGoals(root.value(QStringLiteral("contestGoals")),&goals,error)
        && cleanCampaigns(root.value(QStringLiteral("dxCampaigns")),&campaigns,error)
        && qslplanner::normalizeTransferCosts(root.value(QStringLiteral("qslRouteCosts")),&costs,error)
        && qslplanner::normalizeTransferSelections(root.value(QStringLiteral("qslSelections")),&selections,error)
        && normalizeTransferClaims(root.value(QStringLiteral("awardClaims")),&claims,error)
        && normalizeReferenceIdentities(root.value(QStringLiteral("qsoReferenceIdentities")),claims,&identities,error);
}

bool previewAwardClaims(const QByteArray& json, const LogDatabase& db, QVariantMap* result, QString* error)
{
    if (!result || !db.isOpen()) { if (error) *error=QStringLiteral("Log is not open"); return false; }
    QVariantMap portable; QJsonArray claims, local; QJsonObject identities; QSet<QString> existing;
    const auto root=QJsonDocument::fromJson(json).object();
    if (!readSettings(json,&portable,error)
        || !normalizeTransferClaims(root.value(QStringLiteral("awardClaims")),&claims,error)
        || !normalizeReferenceIdentities(root.value(QStringLiteral("qsoReferenceIdentities")),claims,&identities,error)
        || (!claims.isEmpty() && !readLocalAwardClaims(db,&local,&existing,error))) return false;
    QStringList ready, kept, missing, missingDetails, suggestions; QVariantList choices; QSet<QString> seenReferences;
    for (const auto& value : claims) {
        const auto row=value.toObject(); const auto id=row.value(QStringLiteral("id")).toString();
        if (existing.contains(id)) { kept.append(id); continue; }
        bool ok=true;
        for (const auto& key : claimUuidKeys) {
            QStringList uuids; for (const auto& entry : row.value(key).toArray()) uuids.append(entry.toString());
            QList<qint64> ids; QString why;
            if (!resolveQsoReferences(db,uuids,&ids,&why)) { ok=false; break; }
        }
        (ok ? ready : missing).append(id);
        if (!ok && missingDetails.size()<5) {
            const auto award=row.value(QStringLiteral("awardId")).toString().left(64);
            missingDetails.append(QStringLiteral("%1 (%2)").arg(award,id.left(80)));
        }
        if (!ok) {
            QSet<QString> visited;
            for (const auto& key : claimUuidKeys) for (const auto& item : row.value(key).toArray()) {
                const auto uuid=item.toString(); if (visited.contains(uuid) || seenReferences.contains(uuid) || db.idForUuid(uuid)>0) continue;
                visited.insert(uuid); seenReferences.insert(uuid);
                const auto ref=identities.value(uuid).toObject(); if (ref.isEmpty()) continue;
                QsoReferenceIdentity identity{ref.value("call").toString(),ref.value("date").toString(),ref.value("time").toString(),
                    ref.value("band").toString(),ref.value("mode").toString(),ref.value("submode").toString(),ref.value("stationCall").toString()};
                QList<qint64> candidates; QString why;
                if (!suggestQsoReferenceCandidates(db,identity,&candidates,&why)) { if (error) *error=why; return false; }
                if (!candidates.isEmpty() && suggestions.size()<5)
                    suggestions.append(QStringLiteral("%1 %2 %3 %4 %5 (%6)").arg(identity.call,identity.date,identity.time,identity.band,identity.mode,QString::number(candidates.size())));
                if (!candidates.isEmpty()) {
                    QVariantList rows;
                    for (const auto candidate : candidates) {
                        const auto meta=db.meta(candidate); const auto record=db.record(candidate);
                        if (!meta || meta->deleted || !record) continue;
                        rows.append(QVariantMap{{"uuid",meta->uuid},{"label",QStringLiteral("#%1 · %2 · %3 · %4")
                            .arg(candidate).arg(record->value("NAME"),record->value("GRIDSQUARE"),record->value("QTH"))}});
                    }
                    if (!rows.isEmpty()) {
                        choices.append(QVariantMap{{"sourceUuid",uuid},{"label",QStringLiteral("%1 · %2 %3 UTC · %4 · %5 · %6")
                            .arg(identity.call,identity.date,identity.time,identity.band,identity.mode,identity.stationCall)},{"candidates",rows}});
                    }
                }
            }
        }
    }
    *result={{QStringLiteral("ready"),ready},{QStringLiteral("existing"),kept},{QStringLiteral("missing"),missing},
             {QStringLiteral("missingDetails"),missingDetails},{QStringLiteral("suggestions"),suggestions},{QStringLiteral("choices"),choices}};
    if (error) error->clear(); return true;
}

bool readResources(const QByteArray& json, QVariantMap* resources, QString* error)
{
    QVariantMap portable;
    if (!resources || !readSettings(json, &portable, error)) return false;
    const auto value = QJsonDocument::fromJson(json).object().value(QStringLiteral("resources"));
    if (!value.isUndefined() && !value.isObject()) { if (error) *error = QStringLiteral("Invalid resource list"); return false; }
    const auto object = value.isUndefined() ? QJsonObject{} : value.toObject();
    QVariantMap decoded;
    qint64 total = 0;
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (!validResourceName(it.key()) || !it.value().isString()) {
            if (error) *error = QStringLiteral("Invalid resource name"); return false;
        }
        QByteArray encoded = it.value().toString().toLatin1();
        const bool compressed = encoded.startsWith("z:");
        if (compressed) encoded.remove(0, 2);
        const auto result = QByteArray::fromBase64Encoding(encoded, QByteArray::AbortOnBase64DecodingErrors);
        if (!result) { if (error) *error = QStringLiteral("Invalid resource data"); return false; }
        QByteArray bytes = result.decoded;
        if (compressed) {
            if (bytes.size() < 4 || qFromBigEndian<quint32>(bytes.constData()) > 32u * 1024 * 1024) {
                if (error) *error = QStringLiteral("Invalid resource size"); return false;
            }
            const auto expected = qFromBigEndian<quint32>(bytes.constData());
            bytes = qUncompress(bytes);
            if (static_cast<quint32>(bytes.size()) != expected) { if (error) *error = QStringLiteral("Invalid compressed resource"); return false; }
        }
        if (bytes.size() > 32 * 1024 * 1024 || (total += bytes.size()) > 64 * 1024 * 1024) {
            if (error) *error = QStringLiteral("Invalid resource data"); return false;
        }
        if (it.key().startsWith(QLatin1String("cards/template-")) && cardResourceName(bytes) != it.key()) {
            if (error) *error = QStringLiteral("QSL card image does not match its identifier"); return false;
        }
        if (it.key().startsWith(QLatin1String("cards/template-")) && !readableCardImage(bytes)) {
            if (error) *error = QStringLiteral("QSL card template is not a readable image"); return false;
        }
        if (it.key()==QLatin1String("cty-eccezioni.txt")) {
            QMap<QString,CountryExceptionLine> entries;
            if (!parseCountryExceptionLines(bytes,&entries,true,error)) return false;
        }
        if (it.key()==QLatin1String("clublog-cty.xml") && !validClubLogCtyResource(bytes,error)) return false;
        if (it.key().startsWith(QLatin1String("award-rules/"))) {
            const auto package=portableAwardRule(bytes,error);
            if (!package || awardRuleResourceName(*package,it.key().startsWith(QLatin1String("award-rules/history/")))!=it.key()) {
                if (error && error->isEmpty()) *error=QStringLiteral("Invalid award rule resource"); return false;
            }
        }
        if (it.key().startsWith(QLatin1String("call-lists/snapshot-"))
            && QStringLiteral("call-lists/") + listSnapshotName(bytes) != it.key()) {
            if (error) *error = QStringLiteral("Callsign list snapshot does not match its identifier"); return false;
        }
        decoded.insert(it.key(), bytes);
    }
    QSet<QString> listSnapshots;
    if (decoded.contains(QStringLiteral("countries/reference.csv"))) {
        Countries reference;
        if (!decoded.contains(QStringLiteral("cty.dat")) || !reference.load(decoded.value(QStringLiteral("countries/reference.csv")).toByteArray()) || reference.version().isEmpty()) {
            if (error) *error=QStringLiteral("Invalid source country reference"); return false;
        }
    }
    for (auto it = decoded.cbegin(); it != decoded.cend(); ++it)
        if (it.key().startsWith(QLatin1String("call-lists/snapshot-"))) listSnapshots.insert(it.key());
    if (!listSnapshots.isEmpty() && !decoded.contains(QStringLiteral("call-lists/lists.json"))) {
        if (error) *error = QStringLiteral("Missing callsign list configuration"); return false;
    }
    if (decoded.contains(QStringLiteral("call-lists/lists.json"))) {
        QJsonArray rows;
        if (!parseListManifest(decoded.value(QStringLiteral("call-lists/lists.json")).toByteArray(), &rows, error,true,true)) return false;
        QSet<QString> referenced;
        for (const auto& value : rows) {
            const QString name = QStringLiteral("call-lists/") + value.toObject().value(QStringLiteral("cache")).toString();
            if (!name.startsWith(QLatin1String("call-lists/snapshot-")) || !decoded.contains(name)) {
                if (error) *error = QStringLiteral("Callsign list snapshot is missing"); return false;
            }
            referenced.insert(name);
        }
        if (referenced != listSnapshots) { if (error) *error = QStringLiteral("Unreferenced callsign list snapshot"); return false; }
    }
    if (portable.contains(QStringLiteral("cards/card"))) {
        const auto cardDoc=QJsonDocument::fromJson(decodeValue(portable.value(QStringLiteral("cards/card"))).toString().toUtf8());
        const auto templateValue=cardDoc.object().value(QStringLiteral("template"));
        const auto path=templateValue.toString();
        const auto marker=QStringLiteral("@resource:");
        const auto name=path.mid(marker.size());
        if (!cardDoc.isObject() || !validCardDesign(cardDoc.object()) || (!templateValue.isUndefined() && !templateValue.isString()) || (!path.isEmpty() && (!path.startsWith(marker)
            || !name.startsWith(QLatin1String("cards/template-")) || !validResourceName(name) || !decoded.contains(name)))) {
            if (error) *error=QStringLiteral("QSL card image is missing or invalid"); return false;
        }
    }
    *resources = decoded;
    if (error) error->clear();
    return true;
}

ResourceImportResult importResources(const QVariantMap& resources, const QString& resourceRoot,
                                     const QString& localResourceRoot)
{
    ResourceImportResult result;
    if (resources.isEmpty()) return result;
    if (resourceRoot.isEmpty()) { result.error = QStringLiteral("Missing resource directory"); return result; }
    QDir root(resourceRoot);
    if (resources.contains(QStringLiteral("countries/reference.csv"))) {
        Countries reference;
        if (!resources.contains(QStringLiteral("cty.dat")) || resources.value(QStringLiteral("countries/reference.csv")).typeId()!=QMetaType::QByteArray
            || !reference.load(resources.value(QStringLiteral("countries/reference.csv")).toByteArray()) || reference.version().isEmpty()) {
            result.error=QStringLiteral("Invalid source country reference"); return result;
        }
    }
    bool hasListSnapshots = false;
    bool hasAwardRules = false;
    for (auto it = resources.cbegin(); it != resources.cend(); ++it) {
        if (!validResourceName(it.key()) || it.value().typeId()!=QMetaType::QByteArray
            || (it.key().startsWith(QLatin1String("cards/template-")) && cardResourceName(it.value().toByteArray())!=it.key())) {
            result.error=QStringLiteral("Invalid resource name or value"); return result;
        }
        if (it.key()==QLatin1String("countries/reference.csv")) continue;
        if (it.key()==QLatin1String("cty-eccezioni.txt")) {
            QMap<QString,CountryExceptionLine> entries;
            if (!parseCountryExceptionLines(it.value().toByteArray(),&entries,true,&result.error)) return result;
        }
        if (it.key()==QLatin1String("clublog-cty.xml") && !validClubLogCtyResource(it.value().toByteArray(),&result.error)) return result;
        if (it.key().startsWith(QLatin1String("award-rules/"))) {
            const auto package=portableAwardRule(it.value().toByteArray(),&result.error);
            if (!package || awardRuleResourceName(*package,it.key().startsWith(QLatin1String("award-rules/history/")))!=it.key()) {
                if (result.error.isEmpty()) result.error=QStringLiteral("Invalid award rule resource"); return result;
            }
            hasAwardRules=true; continue;
        }
        hasListSnapshots |= it.key().startsWith(QLatin1String("call-lists/snapshot-"));
        if (!it.key().startsWith(QLatin1String("call-lists/"))) {
            const QDir destination(it.key()==QLatin1String("clublog-cty.xml") && !localResourceRoot.isEmpty()
                                   ? localResourceRoot : root.path());
            const auto path=destination.filePath(it.key());
            const QFileInfo target(path), parent(target.absolutePath());
            if (parent.isSymLink() || target.isSymLink()) {
                result.error=QStringLiteral("Resource path is a symbolic link: %1").arg(it.key()); return result;
            }
            if (target.exists()) {
                QFile old(path);
                if (!target.isFile() || !old.open(QIODevice::ReadOnly)) {
                    result.error=QStringLiteral("Cannot read destination resource: %1").arg(it.key()); return result;
                }
            }
        }
    }
    if (hasListSnapshots && !resources.contains(QStringLiteral("call-lists/lists.json"))) {
        result.error = QStringLiteral("Missing callsign list configuration"); return result;
    }
    const QDir awardBase(QDir(localResourceRoot.isEmpty() ? resourceRoot : localResourceRoot).filePath(QStringLiteral("awards")));
    QSet<QString> acceptedAwardRules;
    if (hasAwardRules) {
        if (QFileInfo(awardBase.path()).isSymLink() || QFileInfo(awardBase.filePath(QStringLiteral(".history"))).isSymLink()) {
            result.error=QStringLiteral("Award rules directory is a symbolic link"); return result;
        }
        awards::AwardRuleCatalog catalog; int count=0;
        for (const bool history : {true,false}) {
            const QDir folder(history ? awardBase.filePath(QStringLiteral(".history")) : awardBase.path());
            for (const auto& info : folder.entryInfoList({QStringLiteral("*.json")},QDir::Files|QDir::Hidden,QDir::Name)) {
                if (++count>1000 || info.isSymLink() || info.size()>1024*1024) { result.error=QStringLiteral("Invalid local award rule file"); return result; }
                QFile file(info.filePath()); if (!file.open(QIODevice::ReadOnly)) { result.error=QStringLiteral("Cannot read local award rule"); return result; }
                QString why; const auto package=awards::AwardRulePackage::fromJson(file.readAll(),&why);
                if (package && !catalog.add(*package,&why)) { result.error=QStringLiteral("Conflicting local award rules: %1").arg(why); return result; }
            }
        }
        for (auto it=resources.cbegin();it!=resources.cend();++it) {
            if (!it.key().startsWith(QLatin1String("award-rules/"))) continue;
            if (++count>2000) { result.error=QStringLiteral("Too many award rule files"); return result; }
            QString why; const auto package=portableAwardRule(it.value().toByteArray(),&why);
            if (!package) { result.error=why; return result; }
            if (!catalog.add(*package,&why)) { result.kept << it.key(); continue; }
            acceptedAwardRules.insert(it.key());
        }
    }
    // Validate the existing and incoming list configuration before writing any
    // unrelated resources. A bad local manifest must not leave a half import.
    if (resources.contains(QStringLiteral("call-lists/lists.json"))) {
        const QDir lists(root.filePath(QStringLiteral("call-lists")));
        const QString path=lists.filePath(QStringLiteral("lists.json"));
        if (QFileInfo(lists.path()).isSymLink() || QFileInfo(path).isSymLink()) {
            result.error=QStringLiteral("Callsign list path is a symbolic link"); return result;
        }
        QJsonArray incoming, existing;
        if (!parseListManifest(resources.value(QStringLiteral("call-lists/lists.json")).toByteArray(),&incoming,&result.error,true,true)) return result;
        if (QFileInfo::exists(path)) {
            QFile old(path);
            if (!old.open(QIODevice::ReadOnly) || old.size()>1024*1024) {
                result.error=QStringLiteral("Cannot read destination callsign list configuration"); return result;
            }
            if (!parseListManifest(old.readAll(),&existing,&result.error)) return result;
        }
        QSet<QString> ids; for (const auto& value : existing) ids.insert(value.toObject().value(QStringLiteral("id")).toString());
        int count=existing.size();
        for (const auto& value : incoming) {
            const auto row=value.toObject(); const auto id=row.value(QStringLiteral("id")).toString();
            const auto cache=row.value(QStringLiteral("cache")).toString(); const auto key=QStringLiteral("call-lists/")+cache;
            const auto bytes=resources.value(key).toByteArray();
            if (!validResourceName(key) || !key.startsWith(QLatin1String("call-lists/snapshot-"))
                || !resources.contains(key) || cache!=listSnapshotName(bytes)) {
                result.error=QStringLiteral("Invalid callsign list snapshot"); return result;
            }
            if (ids.contains(id)) continue;
            if (++count>64) { result.error=QStringLiteral("Too many callsign lists on destination"); return result; }
            ids.insert(id);
            const auto snapshot=lists.filePath(cache);
            if (QFileInfo(snapshot).isSymLink()) { result.error=QStringLiteral("Callsign snapshot is a symbolic link"); return result; }
            if (QFileInfo::exists(snapshot)) {
                QFile old(snapshot);
                if (!old.open(QIODevice::ReadOnly) || old.readAll()!=bytes) {
                    result.error=QStringLiteral("Conflicting callsign list snapshot"); return result;
                }
            }
        }
    }
    // The destination keeps existing files. Check the pair that will actually
    // be loaded, not just the two files from the archive: an imported DAT can
    // need mappings absent from a retained CSV (or vice versa).
    const QString csvPath=root.filePath(QStringLiteral("cty.csv")), datPath=root.filePath(QStringLiteral("cty.dat"));
    const bool newCsv=resources.contains(QStringLiteral("cty.csv")) && !QFileInfo::exists(csvPath);
    const bool newDat=resources.contains(QStringLiteral("cty.dat")) && !QFileInfo::exists(datPath);
    if (newCsv || newDat) {
        QByteArray dat;
        if (QFileInfo::exists(datPath)) {
            QFile file(datPath);
            if (!file.open(QIODevice::ReadOnly) || file.size()>32*1024*1024) {
                result.error=QStringLiteral("Cannot verify the existing CTY.DAT"); return result;
            }
            dat=file.readAll();
            if (file.error()!=QFileDevice::NoError) { result.error=QStringLiteral("Cannot read the existing CTY.DAT"); return result; }
        } else if (newDat) dat=resources.value(QStringLiteral("cty.dat")).toByteArray();
        if (newDat && dat.isEmpty()) { result.error=QStringLiteral("The imported CTY.DAT is empty"); return result; }
        if (!dat.isEmpty()) {
            QFile bundled(QStringLiteral(":/decolog/cty.csv")); Countries reference;
            if (!bundled.open(QIODevice::ReadOnly) || !reference.load(bundled.readAll())) {
                result.error=QStringLiteral("Cannot load the built-in CTY.CSV reference"); return result;
            }
            const Countries builtInReference=reference;
            QByteArray csv;
            if (QFileInfo::exists(csvPath)) {
                QFile file(csvPath);
                if (!file.open(QIODevice::ReadOnly) || file.size()>32*1024*1024) {
                    result.error=QStringLiteral("Cannot verify the existing CTY.CSV"); return result;
                }
                csv=file.readAll();
                if (file.error()!=QFileDevice::NoError) { result.error=QStringLiteral("Cannot read the existing CTY.CSV"); return result; }
            } else if (newCsv) csv=resources.value(QStringLiteral("cty.csv")).toByteArray();
            Countries local;
            if (!csv.isEmpty() && local.load(csv) && local.version()>=reference.version()) reference=std::move(local);
            Countries parsed; QString why;
            if (!parsed.loadDat(dat,reference,&why)) {
                result.error=QStringLiteral("CTY.DAT is incompatible with the destination CTY.CSV; update the country files and retry: %1").arg(why);
                return result;
            }
            // A DAT has no DXCC numbers of its own. Successful parsing is not
            // enough: two CSVs can map the same prefix to different entities.
            Countries previousReference=builtInReference;
            if (newDat && resources.contains(QStringLiteral("countries/reference.csv"))) {
                Countries sourceReference;
                if (!sourceReference.load(resources.value(QStringLiteral("countries/reference.csv")).toByteArray())) {
                    result.error=QStringLiteral("Invalid source country reference"); return result;
                }
                previousReference=std::move(sourceReference);
            } else if (newDat && resources.contains(QStringLiteral("cty.csv"))) {
                Countries sourceReference;
                if (sourceReference.load(resources.value(QStringLiteral("cty.csv")).toByteArray())
                    && sourceReference.version()>=builtInReference.version()) previousReference=std::move(sourceReference);
            }
            Countries previous; QString priorError;
            const bool hadMapping=previous.loadDat(dat,previousReference,&priorError);
            if ((newDat && !hadMapping) || (hadMapping && previous.entityPrefixMappings()!=parsed.entityPrefixMappings())) {
                result.error=QStringLiteral("CTY.DAT is incompatible with the destination CTY.CSV; update the country files and retry: DXCC mappings differ");
                return result;
            }
        }
    }
    if (!QDir().mkpath(resourceRoot)) { result.error = QStringLiteral("Cannot create resource directory"); return result; }
    for (auto it = resources.cbegin(); it != resources.cend(); ++it) {
        if (!validResourceName(it.key()) || it.value().typeId() != QMetaType::QByteArray
            || (it.key().startsWith(QLatin1String("cards/template-")) && cardResourceName(it.value().toByteArray()) != it.key())) {
            result.error = QStringLiteral("Invalid resource name or value"); return result;
        }
        if (it.key()==QLatin1String("countries/reference.csv") || it.key().startsWith(QLatin1String("call-lists/")) || it.key().startsWith(QLatin1String("award-rules/"))) continue;
        const QDir destination(it.key() == QLatin1String("clublog-cty.xml") && !localResourceRoot.isEmpty()
                                   ? localResourceRoot : root.path());
        const QString path = destination.filePath(it.key());
        const QFileInfo parent(QFileInfo(path).absolutePath());
        if (parent.isSymLink() || QFileInfo(path).isSymLink()) {
            result.error = QStringLiteral("Resource path is a symbolic link: %1").arg(it.key()); return result;
        }
        if (QFileInfo::exists(path)) {
            QFile old(path);
            if (!old.open(QIODevice::ReadOnly)) { result.error = old.errorString(); return result; }
            const auto localBytes=old.readAll(); old.close();
            if (localBytes == it.value().toByteArray()) { ++result.identical; continue; }
            if (it.key()==QLatin1String("cty-eccezioni.txt")) {
                QMap<QString,CountryExceptionLine> local, incoming;
                parseCountryExceptionLines(localBytes,&local,false,nullptr);
                if (!parseCountryExceptionLines(it.value().toByteArray(),&incoming,true,&result.error)) return result;
                QByteArray merged=localBytes; bool added=false, conflict=false;
                for (auto line=incoming.cbegin(); line!=incoming.cend(); ++line) {
                    if (local.contains(line.key())) {
                        if (local.value(line.key()).dxcc!=line.value().dxcc) {
                            result.kept << it.key()+QLatin1Char('/')+line.key(); conflict=true;
                        }
                        continue;
                    }
                    if (!merged.isEmpty() && !merged.endsWith('\n')) merged+='\n';
                    merged+=line.value().line; merged+='\n'; added=true;
                }
                if (added) {
                    QSaveFile file(path);
                    if (!file.open(QIODevice::WriteOnly) || file.write(merged)!=merged.size() || !file.commit()) {
                        result.error=file.errorString(); return result;
                    }
                    ++result.added;
                } else if (!conflict) ++result.identical;
            } else result.kept << it.key();
            continue;
        }
        if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
            result.error = QStringLiteral("Cannot create resource folder"); return result;
        }
        QSaveFile file(path);
        const auto bytes = it.value().toByteArray();
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
            result.error = file.errorString(); return result;
        }
        if (it.key().startsWith(QLatin1String("dvk/"))) {
            const auto identity=fileidentity::read(path);
            if (!identity.isEmpty()) result.createdVoiceIdentities.insert(it.key(),identity);
        }
        ++result.added;
    }
    for (const auto& name : std::as_const(acceptedAwardRules)) {
        const bool history=name.startsWith(QLatin1String("award-rules/history/"));
        const QDir folder(history ? awardBase.filePath(QStringLiteral(".history")) : awardBase.path());
        const QString path=folder.filePath(name.section(QLatin1Char('/'),-1));
        if (QFileInfo(folder.path()).isSymLink() || QFileInfo(path).isSymLink()) { result.error=QStringLiteral("Award rule path is a symbolic link"); return result; }
        const auto bytes=resources.value(name).toByteArray();
        if (QFileInfo::exists(path)) {
            QFile old(path); if (!old.open(QIODevice::ReadOnly)) { result.error=QStringLiteral("Cannot read destination award rule"); return result; }
            if (old.readAll()==bytes) ++result.identical; else result.kept << name;
            continue;
        }
        if (!QDir().mkpath(folder.path())) { result.error=QStringLiteral("Cannot create award rules directory"); return result; }
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes)!=bytes.size() || !file.commit()) { result.error=file.errorString(); return result; }
        ++result.added;
    }
    const QString manifestKey = QStringLiteral("call-lists/lists.json");
    if (resources.contains(manifestKey)) {
        const QDir lists(root.filePath(QStringLiteral("call-lists")));
        const QFileInfo dirInfo(lists.path());
        const QString path = lists.filePath(QStringLiteral("lists.json"));
        if (dirInfo.isSymLink() || QFileInfo(path).isSymLink()) {
            result.error = QStringLiteral("Callsign list path is a symbolic link"); return result;
        }
        QJsonArray incoming, existing;
        if (!parseListManifest(resources.value(manifestKey).toByteArray(), &incoming, &result.error,true,true)) return result;
        if (QFileInfo::exists(path)) {
            QFile old(path);
            if (!old.open(QIODevice::ReadOnly) || old.size() > 1024 * 1024) {
                result.error = QStringLiteral("Cannot read destination callsign list configuration"); return result;
            }
            if (!parseListManifest(old.readAll(), &existing, &result.error)) return result;
        }
        QSet<QString> ids;
        for (const auto& value : existing) ids.insert(value.toObject().value(QStringLiteral("id")).toString());
        QJsonArray merged = existing;
        for (const auto& value : incoming) {
            auto row = value.toObject();
            const QString id = row.value(QStringLiteral("id")).toString();
            const QString cache = row.value(QStringLiteral("cache")).toString();
            const QString key = QStringLiteral("call-lists/") + cache;
            const auto bytes = resources.value(key).toByteArray();
            if (!validResourceName(key) || !key.startsWith(QLatin1String("call-lists/snapshot-"))
                || !resources.contains(key) || cache != listSnapshotName(bytes)) {
                result.error = QStringLiteral("Invalid callsign list snapshot"); return result;
            }
            if (ids.contains(id)) { result.kept << QStringLiteral("call-lists/") + id; continue; }
            if (merged.size() >= 64) { result.error = QStringLiteral("Too many callsign lists on destination"); return result; }
            if (!QDir().mkpath(lists.path())) { result.error = QStringLiteral("Cannot create callsign list directory"); return result; }
            const QString snapshotPath = lists.filePath(cache);
            if (QFileInfo(snapshotPath).isSymLink()) { result.error = QStringLiteral("Callsign snapshot is a symbolic link"); return result; }
            if (QFileInfo::exists(snapshotPath)) {
                QFile old(snapshotPath);
                if (!old.open(QIODevice::ReadOnly) || old.readAll() != bytes) {
                    result.error = QStringLiteral("Conflicting callsign list snapshot"); return result;
                }
            } else {
                QSaveFile file(snapshotPath);
                if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
                    result.error = file.errorString(); return result;
                }
            }
            QJsonObject options;
            const auto supplied = row.value(QStringLiteral("options")).toObject();
            for (const auto& option : {"encoding", "delimiter", "header", "callColumn", "nameColumn", "clubColumn", "memberColumn", "qthColumn"})
                if (supplied.contains(QLatin1String(option))) options.insert(QLatin1String(option), supplied.value(QLatin1String(option)));
            merged.append(QJsonObject{{"id", id}, {"label", row.value("label")}, {"path", QString()},
                {"cache", cache}, {"importedAt", row.value("importedAt")}, {"enabled", row.value("enabled")}, {"options", options}});
            ids.insert(id); ++result.added;
        }
        if (merged != existing) {
            const QByteArray output = QJsonDocument(QJsonObject{{"version", 1}, {"sources", merged}}).toJson();
            QSaveFile file(path);
            if (!file.open(QIODevice::WriteOnly) || file.write(output) != output.size() || !file.commit()) {
                result.error = file.errorString(); return result;
            }
        }
    }
    return result;
}

void rollbackCreatedVoiceResources(const QVariantMap& resources, const QString& resourceRoot,
                                   const QVariantMap& createdVoiceIdentities)
{
    for (auto it=createdVoiceIdentities.cbegin();it!=createdVoiceIdentities.cend();++it) {
        // Never allow an arbitrary path or a caller-provided empty identity.
        if (!it.key().startsWith(QLatin1String("dvk/")) || !validResourceName(it.key()) || it.value().toByteArray().isEmpty()) continue;
        const auto path=QDir(resourceRoot).filePath(it.key());
        if (QFileInfo(path).isSymLink() || fileidentity::read(path)!=it.value().toByteArray()) continue;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly) || file.readAll()!=resources.value(it.key()).toByteArray()) continue;
        file.close();
        if (fileidentity::read(path)==it.value().toByteArray()) QFile::remove(path);
    }
}

namespace {
bool validateImportedProfileLocations(LogDatabase& db, const QList<StationProfile>& profiles, QString* error)
{
    QSet<QString> existingProfiles;
    for (const auto& profile : db.stationProfiles(true)) existingProfiles.insert(profile.uuid);
    QHash<QString,QPair<QString,int>> incoming;
    for (const auto& profile : profiles) {
        if (existingProfiles.contains(profile.uuid)) continue;
        const auto key=profile.operatingLocation.trimmed();
        if (key.isEmpty()) continue;
        const auto grid=profile.myGridsquare.trimmed();
        const int dxcc=qMax(0,profile.myDxcc);
        const auto same=[&](const QPair<QString,int>& value) {
            return value.first.compare(grid,Qt::CaseInsensitive)==0 && value.second==dxcc;
        };
        if (incoming.contains(key) && !same(incoming.value(key))) {
            if (error) *error=QStringLiteral("Imported station profiles disagree about operating location: %1").arg(key);
            return false;
        }
        QSqlQuery query(db.connection());
        query.prepare(QStringLiteral("SELECT gridsquare,dxcc FROM operating_location WHERE location_key=?"));
        query.addBindValue(key);
        if (!query.exec()) { if (error) *error=query.lastError().text(); return false; }
        if (query.next() && !same({query.value(0).toString().trimmed(),query.value(1).toInt()})) {
            if (error) *error=QStringLiteral("Operating location conflicts with the destination: %1").arg(key);
            return false;
        }
        incoming.insert(key,{grid,dxcc});
    }
    return true;
}
}

ProfileImportResult importProfiles(LogDatabase& db, const QList<StationProfile>& profiles)
{
    ProfileImportResult result;
    if (!db.isOpen()) {
        result.error = QStringLiteral("The log is not open");
        return result;
    }
    if (!validateImportedProfileLocations(db,profiles,&result.error)) return result;
    QHash<QString,StationProfile> existing;
    bool hasDefault = false;
    for (const auto& p : db.stationProfiles(true)) {
        existing.insert(p.uuid,p);
        hasDefault |= p.isDefault && !p.deleted;
    }
    QSet<QString> incoming;
    for (const auto& p : profiles) {
        if (p.uuid.trimmed().isEmpty() || incoming.contains(p.uuid)) {
            result.error = QStringLiteral("Invalid or duplicated station profile identity");
            return result;
        }
        incoming.insert(p.uuid);
    }
    QSqlQuery transaction(db.connection());
    if (!transaction.exec(QStringLiteral("SAVEPOINT transfer_station_profiles"))) {
        result.error=transaction.lastError().text(); return result;
    }
    bool released=false;
    const auto rollback=qScopeGuard([&] {
        if (!released) {
            transaction.exec(QStringLiteral("ROLLBACK TO transfer_station_profiles"));
            transaction.exec(QStringLiteral("RELEASE transfer_station_profiles"));
        }
    });
    for (auto p : profiles) {
        if (existing.contains(p.uuid)) {
            ++result.existing;
            const auto local=existing.value(p.uuid);
            if (local.deleted || local.name!=p.name || local.stationCallsign!=p.stationCallsign
                || local.operatorCall!=p.operatorCall || local.myGridsquare!=p.myGridsquare
                || local.myCqZone!=p.myCqZone || local.myItuZone!=p.myItuZone || local.myDxcc!=p.myDxcc
                || local.myRig!=p.myRig || local.myAntenna!=p.myAntenna || local.defaultTxPwr!=p.defaultTxPwr
                || local.lotwStationLocation!=p.lotwStationLocation || local.awardAccount!=p.awardAccount
                || local.operatingLocation!=p.operatingLocation || local.validFrom!=p.validFrom || local.validTo!=p.validTo
                || local.isDefault!=p.isDefault)
                result.kept.append(QStringLiteral("station-profile/")+p.uuid);
            continue;
        }
        p.id = 0;
        // Never unset the destination's chosen default as a side effect.
        if (hasDefault) p.isDefault = false;
        if (!db.saveStationProfile(p, true)) {
            result.error = db.lastError();
            if (result.error.isEmpty()) result.error = QStringLiteral("Cannot save station profile");
            result.added=0;
            return result;
        }
        hasDefault |= p.isDefault;
        existing.insert(p.uuid,p);
        ++result.added;
    }
    if (!transaction.exec(QStringLiteral("RELEASE transfer_station_profiles"))) {
        result.error=transaction.lastError().text(); result.added=0; return result;
    }
    released=true;
    return result;
}

int importSettings(QSettings& settings, const QVariantMap& portable, QStringList* kept)
{
    // Remote identifiers are meaningful only within their service account.
    // Never replace a destination account's routing with another installation's.
    const bool keepCrx=settings.value(QStringLiteral("credentials/crx/stored"),false).toBool()
        || settings.value(QStringLiteral("credentials/crx/replacementPending"),false).toBool()
        || settings.value(QStringLiteral("qsl/crxLogId"),0).toLongLong()>0;
    const bool keepWavelog=settings.value(QStringLiteral("credentials/wavelog/stored"),false).toBool()
        || settings.value(QStringLiteral("credentials/wavelog/replacementPending"),false).toBool()
        || !settings.value(QStringLiteral("qsl/wavelogStationId")).toString().isEmpty();
    const bool keepCloud=settings.value(QStringLiteral("credentials/cloud/stored"),false).toBool()
        || settings.value(QStringLiteral("credentials/cloud/replacementPending"),false).toBool()
        || !settings.value(QStringLiteral("credentials/cloud/account")).toString().trimmed().isEmpty()
        || !settings.value(QStringLiteral("cloud/callsign")).toString().trimmed().isEmpty();
    static const QSet<QString> crxRouting{"qsl/crxLogId","qsl/crxLogName","qsl/crxSince"};
    static const QSet<QString> wavelogRouting{"qsl/wavelogStationId","qsl/wavelogStationRevision","qsl/wavelogStationServerHash"};
    static const QSet<QString> cloudRouting{"cloud/server","cloud/auto","cloud/autoSync","cloud/conflictPolicy"};
    const bool unboundWavelog=!decodeValue(portable.value(QStringLiteral("qsl/wavelogStationId"))).toString().isEmpty()
        && !validWavelogBinding(decodeValue(portable.value(QStringLiteral("qsl/wavelogStationServerHash"))).toString());
    int changed = 0;
    for (auto it = portable.cbegin(); it != portable.cend(); ++it) {
        if (protectedKeyCaseAlias(it.key())) continue;
        if (classify(it.key()) != Classification::Portable
            || it.key() == cloudsettings::kActiveProfileUuid
            || it.key() == QLatin1String("awards/profile")
            || it.key() == QLatin1String("layout/savedFilters")
            || it.key() == QLatin1String("cluster/sources")) continue;
        const QVariant value = decodeValue(it.value());
        if (containsNonFiniteNumber(value)) continue;
        if (!validAwardCreditPreference(it.key(),value)) continue;
        if (it.key()==QLatin1String("logs/askAtStart") && !validLegacyPortableBoolean(value)) continue;
        if ((keepCrx && crxRouting.contains(it.key())) || ((keepWavelog || unboundWavelog) && wavelogRouting.contains(it.key()))
            || (keepCloud && cloudRouting.contains(it.key()))) {
            if (kept && settings.value(it.key())!=value) kept->append(it.key());
            continue;
        }
        if (it.key()==QLatin1String("ui/newQso/customFields") && !validCustomFieldSettings(value)) continue;
        if (it.key()==QLatin1String("ui/newQso/visibleFields") && !validVoiceLabels(value)) continue;
        if (it.key()==QLatin1String("cluster/assistantPreferences") && !validAssistantPreferences(value)) continue;
        if ((it.key()==QLatin1String("cluster/filter") || it.key()==QLatin1String("cluster/savedFilters") || it.key()==QLatin1String("cluster/rules"))
            && !validClusterFilterSettings(it.key(),value)) continue;
        if (!validBackupPreference(it.key(), value)) continue;
        if (settings.value(it.key()) == value) continue;
        settings.setValue(it.key(), value);
        ++changed;
    }
    if (!keepWavelog && portable.contains(QStringLiteral("qsl/wavelogStationId"))
        && portable.contains(QStringLiteral("qsl/wavelogStationServerHash"))
        && settings.value(QStringLiteral("credentials/wavelog/account")).toString().trimmed().isEmpty()
        && !settings.value(QStringLiteral("qsl/wavelogStationId")).toString().isEmpty()
        && !settings.value(QStringLiteral("qsl/wavelogStationServerHash")).toString().isEmpty()) {
        settings.setValue(QStringLiteral("qsl/wavelogTransferPending"),true);
        ++changed;
    }
    if (changed) settings.sync();
    return changed;
}

static const QStringList& transferDeviceSafetyKeys()
{
    static const QStringList keys{QStringLiteral("rig/enabled"),QStringLiteral("rotor/enabled"),
        QStringLiteral("rotor2/enabled"),QStringLiteral("so2r/enabled"),QStringLiteral("net/enabled"),
        QStringLiteral("rig/share/enabled"),QStringLiteral("rig/share/lan"),QStringLiteral("rotor/followDx"),
        QStringLiteral("rig/keyerAutoOpen"),QStringLiteral("cw/neuralModelAutoLoad"),
        QStringLiteral("cluster/autoPointRotor"),QStringLiteral("cluster/routeBandChanges"),
        QStringLiteral("decodium/recoverFromLog")};
    return keys;
}

static const QList<QPair<QString,QString>>& transferRadioFields()
{
    static const QList<QPair<QString,QString>> fields{
        {"rig/link","link"},{"rig/host","host"},{"rig/port","port"},{"rig/tciAddress","tciAddress"},
        {"rig/tciTrx","tciTrx"},{"rig/flrigAddress","flrigAddress"},{"rig/omniRigNumber","omniRigNumber"},
        {"rig/serialPort","serialPort"},{"rig/model","rigModel"},{"rig/baud","baud"},{"rig/dataBits","dataBits"},
        {"rig/stopBits","stopBits"},{"rig/parity","parity"},{"rig/handshake","handshake"},{"rig/dtrState","dtrState"},
        {"rig/rtsState","rtsState"},{"rig/civAddress","civAddress"},{"rig/pttType","pttType"},{"rig/pttPort","pttPort"},
        {"rig/keyerPort","keyerPort"},{"rig/keyerLine","keyerLine"},{"cw/audioInput","audioInput"},
        {"cw/audioInputId","audioInputId"},{"serial/reserved","reservedPorts"},{"serial/leaveDecodium","leaveDecodiumPort"}};
    return fields;
}

static QVariantMap deviceWithLegacyRadioProfiles(const QVariantMap& device, bool* rejected)
{
    const auto& radioFields=transferRadioFields();
    QVariantMap effectiveDevice=device;
    bool rejectedLegacyRadio=false;
    // Older exports stored the active radio only as individual settings. Give
    // that radio a stable profile so it can coexist with a local radio and be
    // imported repeatedly without accumulating duplicates.
    const auto sourceProfiles=decodeValue(device.value(QStringLiteral("rig/profiles"))).toByteArray();
    const auto sourceDoc=QJsonDocument::fromJson(sourceProfiles);
    if (sourceProfiles.isEmpty() || (sourceDoc.isArray() && sourceDoc.array().isEmpty())) {
        const QSet<QString> identifying{"rig/link","rig/host","rig/port","rig/serialPort","rig/model",
                                        "rig/baud","rig/tciAddress","rig/flrigAddress","rig/omniRigNumber"};
        const QSet<QString> numbers{"port","tciTrx","omniRigNumber","rigModel","baud"};
        bool hasRadio=false, valid=true;
        QJsonObject profile;
        for (const auto& field : radioFields) {
            if (!device.contains(field.first)) continue;
            hasRadio |= identifying.contains(field.first);
            const auto value=decodeValue(device.value(field.first));
            if (numbers.contains(field.second)) {
                bool ok=false; const int n=value.toInt(&ok);
                if (!ok || n<0) { valid=false; break; }
                profile.insert(field.second,n);
            } else if (field.second==QLatin1String("leaveDecodiumPort")) {
                if (!validLegacyPortableBoolean(value)) { valid=false; break; }
                profile.insert(field.second,value.toBool());
            } else {
                if (!value.canConvert<QString>()) { valid=false; break; }
                profile.insert(field.second,value.toString());
            }
        }
        if (hasRadio && valid) {
            static const QUuid namespaceId(QStringLiteral("{69e85ad9-3c22-5bf4-92b8-d9fd2a8b7b9b}"));
            const auto id=QUuid::createUuidV5(namespaceId,QJsonDocument(profile).toJson(QJsonDocument::Compact)).toString(QUuid::WithoutBraces);
            profile.insert(QStringLiteral("id"),id);
            profile.insert(QStringLiteral("name"),QStringLiteral("Imported radio"));
            const auto checked=safeRadioProfiles(QJsonDocument(QJsonArray{profile}).toJson(QJsonDocument::Compact));
            if (!checked.isEmpty()) {
                effectiveDevice.insert(QStringLiteral("rig/profiles"),encodeValue(checked));
                effectiveDevice.insert(QStringLiteral("rig/activeProfile"),id);
            } else rejectedLegacyRadio=true;
        } else if (hasRadio && !valid) rejectedLegacyRadio=true;
    }
    if (rejected) *rejected=rejectedLegacyRadio;
    return effectiveDevice;
}

int importDeviceSettings(QSettings& settings, const QVariantMap& device, bool selected, QStringList* kept)
{
    if (!selected) return 0;
    const auto& radioFields=transferRadioFields();
    bool rejectedLegacyRadio=false;
    const QVariantMap effectiveDevice=deviceWithLegacyRadioProfiles(device,&rejectedLegacyRadio);
    if (rejectedLegacyRadio && kept) kept->append(QStringLiteral("rig/profiles"));
    // Older radio profiles may omit fields and rely on the current legacy
    // settings as defaults. Preserve those defaults along with an active local
    // profile, otherwise importing another machine silently changes it.
    bool preserveActiveRadio=false;
    QString resolvedLocalRadio;
    auto existingProfiles=settings.value(QStringLiteral("rig/profiles")).toByteArray();
    int changed = 0;
    const auto existingDoc=QJsonDocument::fromJson(existingProfiles);
    const bool noLocalProfiles=existingProfiles.isEmpty() || (existingDoc.isArray() && existingDoc.array().isEmpty());
    const auto incomingProfiles=safeRadioProfiles(decodeValue(effectiveDevice.value(QStringLiteral("rig/profiles"))).toByteArray());
    const auto incomingArray=QJsonDocument::fromJson(incomingProfiles).array();
    bool hasLegacyRadio=false;
    for (const auto& field : radioFields) hasLegacyRadio |= settings.contains(field.first);
    if (noLocalProfiles && hasLegacyRadio && !incomingArray.isEmpty()) {
        QSet<QString> incomingIds;
        for (const auto& item : incomingArray) incomingIds.insert(item.toObject().value(QStringLiteral("id")).toString().trimmed());
        QString id;
        do { id=QUuid::createUuid().toString(QUuid::WithoutBraces); } while (incomingIds.contains(id));
        QJsonObject local{{QStringLiteral("id"),id},{QStringLiteral("name"),QStringLiteral("Radio 1")}};
        const QSet<QString> numbers{"port","tciTrx","omniRigNumber","rigModel","baud"};
        for (const auto& field : radioFields) {
            if (!settings.contains(field.first)) continue;
            const auto value=settings.value(field.first);
            if (numbers.contains(field.second)) local.insert(field.second,value.toInt());
            else if (field.second==QLatin1String("leaveDecodiumPort")) local.insert(field.second,value.toBool());
            else local.insert(field.second,value.toString());
        }
        existingProfiles=QJsonDocument(QJsonArray{local}).toJson(QJsonDocument::Compact);
        settings.setValue(QStringLiteral("rig/profiles"),existingProfiles);
        settings.setValue(QStringLiteral("rig/activeProfile"),id);
        changed+=2;
    }
    if (!existingProfiles.isEmpty()) {
        QJsonParseError error; const auto doc=QJsonDocument::fromJson(existingProfiles,&error);
        if (error.error!=QJsonParseError::NoError || !doc.isArray()) preserveActiveRadio=true;
        else {
            const auto active=settings.value(QStringLiteral("rig/activeProfile")).toString().trimmed();
            QString first;
            for (const auto& item : doc.array()) {
                const auto id=item.toObject().value(QStringLiteral("id")).toString().trimmed();
                if (id.isEmpty()) continue;
                if (first.isEmpty()) first=id;
                if (id==active) resolvedLocalRadio=id;
            }
            // RadioProfileModel::ensureActive selects the first valid profile
            // when the stored selection is absent or invalid.
            if (resolvedLocalRadio.isEmpty()) resolvedLocalRadio=first;
            preserveActiveRadio=!resolvedLocalRadio.isEmpty() || !doc.array().isEmpty();
        }
    }
    static const QSet<QString> profileDefaults{
        "rig/link","rig/host","rig/port","rig/tciAddress","rig/tciTrx","rig/flrigAddress",
        "rig/omniRigNumber","rig/serialPort","rig/model","rig/baud","rig/dataBits","rig/stopBits",
        "rig/parity","rig/handshake","rig/dtrState","rig/rtsState","rig/civAddress","rig/pttType",
        "rig/pttPort","rig/keyerPort","rig/keyerLine","cw/audioInput","cw/audioInputId",
        "serial/reserved","serial/leaveDecodium"};
    QSet<QString> existingMirrors;
    for (const auto& key : settings.allKeys()) {
        const auto slash=key.lastIndexOf(QLatin1Char('/'));
        if (key.startsWith(QLatin1String("mirror/"),Qt::CaseInsensitive) && slash>6) existingMirrors.insert(key.left(slash).toCaseFolded());
    }
    if (!resolvedLocalRadio.isEmpty()
        && settings.value(QStringLiteral("rig/activeProfile")).toString().trimmed()!=resolvedLocalRadio) {
        settings.setValue(QStringLiteral("rig/activeProfile"),resolvedLocalRadio); ++changed;
    }
    for (auto it = effectiveDevice.cbegin(); it != effectiveDevice.cend(); ++it) {
        const QString key = it.key();
        if (protectedKeyCaseAlias(key)) continue;
        // Do not fall back to writing invalid legacy fields individually when
        // the synthetic profile failed validation on an empty destination.
        if (rejectedLegacyRadio && (profileDefaults.contains(key)
            || key==QLatin1String("rig/activeProfile") || key==QLatin1String("rig/profiles"))) continue;
        if (preserveActiveRadio && profileDefaults.contains(key)) continue;
        if (preserveActiveRadio && key==QLatin1String("rig/activeProfile")) {
            if (kept && decodeValue(it.value()).toString().trimmed()!=resolvedLocalRadio) kept->append(key);
            continue;
        }
        if (classify(key) != Classification::Device || key == QLatin1String("net/id")
            || key == QLatin1String("station/activeProfile") || key == QLatin1String("rig/enabled")
            || key == QLatin1String("logs/defaultPath")
            || key == QLatin1String("rig/share/enabled") || key == QLatin1String("rig/share/lan")
            || key == QLatin1String("rig/keyerAutoOpen")
            || key == QLatin1String("cw/neuralModelAutoLoad")
            || key == QLatin1String("rotor/followDx") || key == QLatin1String("cluster/autoPointRotor")
            || key == QLatin1String("cluster/routeBandChanges")
            || key == QLatin1String("decodium/recoverFromLog")
            || key.startsWith(QLatin1String("qsl/auto/"))
            || key.startsWith(QLatin1String("cloud/"))) continue;
        QVariant value = decodeValue(it.value());
        if (containsNonFiniteNumber(value)) continue;
        if (key==QLatin1String("n1mm/port") || key==QLatin1String("api/port")) {
            if (!validListenerPort(value)) continue;
            const auto imported=value.toInt();
            const auto pending=key==QLatin1String("n1mm/port") ? QStringLiteral("n1mm/importedPort") : QStringLiteral("api/importedPort");
            if (settings.contains(pending)) {
                if (settings.value(pending).toInt()!=imported && kept) kept->append(pending);
            } else if (settings.value(key,0).toInt()!=imported) {
                settings.setValue(pending,imported); ++changed;
            }
            continue;
        }
        if (key==QLatin1String("udp/port") || key==QLatin1String("udp/multicastGroup") || key==QLatin1String("udp/forward")) {
            const bool port=key==QLatin1String("udp/port");
            if (port ? !validListenerPort(value) : !safeDeviceEndpoint(value)) continue;
            const auto pending=port ? QStringLiteral("udp/importedPort")
                : key==QLatin1String("udp/multicastGroup") ? QStringLiteral("udp/importedMulticastGroup") : QStringLiteral("udp/importedForward");
            const QVariant normalized=port ? QVariant(value.toInt())
                : key==QLatin1String("udp/forward") ? QVariant(value.toString().simplified()) : QVariant(value.toString().trimmed());
            const QVariant local=port ? QVariant(settings.value(key,2237).toInt()) : QVariant(settings.value(key,QString()).toString());
            if (settings.contains(pending)) {
                if (settings.value(pending)!=normalized && kept) kept->append(pending);
            } else if (local!=normalized) {
                settings.setValue(pending,normalized); ++changed;
            }
            continue;
        }
        if (key==QLatin1String("decolink/enabled") || key==QLatin1String("decolink/port")
            || key==QLatin1String("hamhublink/enabled") || key==QLatin1String("hamhublink/port")) {
            const bool enabled=key.endsWith(QLatin1String("/enabled"));
            if (enabled ? !validLegacyPortableBoolean(value) : (!validListenerPort(value) || value.toInt()==0)) continue;
            const auto group=key.section(QLatin1Char('/'),0,0);
            const auto pending=group+(enabled ? QStringLiteral("/importedEnabled") : QStringLiteral("/importedPort"));
            const QVariant normalized=enabled ? QVariant(value.toBool()) : QVariant(value.toInt());
            const QVariant fallback=enabled ? QVariant(true) : QVariant(group==QLatin1String("decolink")
                ? DecoLinkServer::kDefaultPort : int(decoportlog::kDefaultSessionPort));
            const QVariant local=enabled ? QVariant(settings.value(key,fallback).toBool()) : QVariant(settings.value(key,fallback).toInt());
            if (settings.contains(pending)) {
                if (settings.value(pending)!=normalized && kept) kept->append(pending);
            } else if (local!=normalized) {
                settings.setValue(pending,normalized); ++changed;
            }
            continue;
        }
        if (key.startsWith(QLatin1String("mirror/"))) {
            const auto slash=key.lastIndexOf(QLatin1Char('/'));
            if (slash>6 && existingMirrors.contains(key.left(slash).toCaseFolded())) {
                if (kept && settings.value(key)!=value) kept->append(key);
                continue;
            }
            // A new mirror can show another application's window, but cannot
            // forward mouse input until the operator explicitly enables it.
            if (key.endsWith(QLatin1String("/forward"))) value=false;
        }
        if (deviceEndpointKey(key) && !safeDeviceEndpoint(value)) continue;
        if (key == QLatin1String("rig/activeProfile")) {
            const auto existing=settings.value(QStringLiteral("rig/profiles")).toByteArray();
            if (!existing.isEmpty()) {
                QJsonParseError error; const auto doc=QJsonDocument::fromJson(existing,&error);
                if (error.error!=QJsonParseError::NoError || !doc.isArray()) continue;
                const auto active=settings.value(key).toString().trimmed();
                bool found=false;
                for (const auto& item : doc.array())
                    if (item.toObject().value(QStringLiteral("id")).toString().trimmed()==active && !active.isEmpty()) found=true;
                if (found) continue;
            }
        }
        if (key == QLatin1String("watch/files")) {
            const auto imported=safeWatchFiles(value); if (!imported) continue;
            const auto existing=settings.value(key);
            if (existing.isValid() && existing.typeId()!=QMetaType::QVariantList) continue;
            auto merged=existing.toList();
            for (const auto& row : *imported) {
                const QString path=QDir::cleanPath(row.toMap().value(QStringLiteral("path")).toString());
                bool found=false;
                for (const auto& local : std::as_const(merged)) {
                    const QString other=QDir::cleanPath(local.toMap().value(QStringLiteral("path")).toString());
#ifdef Q_OS_WIN
                    if (path.compare(other,Qt::CaseInsensitive)==0) { found=true; break; }
#else
                    if (path==other) { found=true; break; }
#endif
                }
                if (!found) merged.append(row);
            }
            value=merged;
        }
        if (key == QLatin1String("rig/profiles")) {
            const auto checked = safeRadioProfiles(value.toByteArray());
            if (checked.isEmpty()) continue;
            const auto existing=settings.value(key).toByteArray();
            QJsonArray rows;
            if (!existing.isEmpty()) {
                QJsonParseError error;
                const auto doc=QJsonDocument::fromJson(existing,&error);
                if (error.error!=QJsonParseError::NoError || !doc.isArray()) {
                    if (kept) kept->append(QStringLiteral("rig/profiles"));
                    continue;
                }
                rows=doc.array();
            }
            QStringList conflicts;
            const auto merged=mergeRadioProfiles(rows,QJsonDocument::fromJson(checked).array(),nullptr,&conflicts);
            if (!merged) { if (kept) kept->append(QStringLiteral("rig/profiles")); continue; }
            if (kept) for (const auto& id : conflicts) kept->append(QStringLiteral("rig/profiles/")+id);
            value = QJsonDocument(*merged).toJson(QJsonDocument::Compact);
        }
        if (key == QLatin1String("rotorGateway/live")) {
            const auto checked = safeGatewayLive(value.toByteArray());
            if (checked.isEmpty()) continue;
            value = checked;
        }
        if (settings.value(key) == value) continue;
        settings.setValue(key, value);
        ++changed;
    }
    // Applying a profile must not connect or expose control on its own.
    for (const QString& key : transferDeviceSafetyKeys()) {
        const bool defaultOn = key == QLatin1String("decodium/recoverFromLog") || key == QLatin1String("rig/keyerAutoOpen")
                            || key == QLatin1String("cw/neuralModelAutoLoad");
        if (settings.value(key, defaultOn).toBool()) { settings.setValue(key, false); ++changed; }
    }
    for (const QString& key : settings.allKeys()) {
        if (key.startsWith(QLatin1String("qsl/auto/")) && settings.value(key).toBool()) {
            settings.setValue(key, false);
            ++changed;
        }
    }
    if (changed) settings.sync();
    return changed;
}

namespace {
QVariantMap snapshotTransferState(QSettings& settings)
{
    QVariantMap snapshot; settings.beginGroup(QStringLiteral("settingsTransfer"));
    for (const auto& key : settings.allKeys()) snapshot.insert(key,settings.value(key));
    settings.endGroup(); return snapshot;
}
void restoreTransferState(QSettings& settings, const QVariantMap& snapshot)
{
    settings.remove(QStringLiteral("settingsTransfer")); settings.beginGroup(QStringLiteral("settingsTransfer"));
    for (auto it=snapshot.cbegin();it!=snapshot.cend();++it) settings.setValue(it.key(),it.value());
    settings.endGroup(); settings.sync();
}
bool clearTransferState(QSettings& settings)
{
    const auto previous=snapshotTransferState(settings);
    settings.remove(QStringLiteral("settingsTransfer")); settings.sync();
    if (settings.status()==QSettings::NoError) return true;
    restoreTransferState(settings,previous);
    return false;
}
}

bool stageImport(QSettings& settings, const QByteArray& json, const QString& logPath,
                 bool includeDevice, QString* error, const QVariantMap& approvedQsoMatches)
{
    if (settings.contains(QStringLiteral("settingsTransfer/pending"))) {
        if (error) *error = QStringLiteral("Another settings import is pending; cancel it first");
        return false;
    }
    QVariantMap portable, device, resources;
    QList<StationProfile> profiles;
    QString active;
    const QByteArray logIdentity = fileidentity::read(logPath);
    if (logPath.isEmpty() || logIdentity.isEmpty() || !readSettings(json, &portable, error)
        || !readDeviceSettings(json, &device, error) || !readProfiles(json, &profiles, &active, error)
        || !readResources(json, &resources, error)) {
        if (error && error->isEmpty()) *error = QStringLiteral("Cannot stage settings import");
        return false;
    }
    if (portable.contains(QStringLiteral("cards/card"))) {
        const auto cardDoc = QJsonDocument::fromJson(portable.value(QStringLiteral("cards/card")).toString().toUtf8());
        const QString path = cardDoc.object().value(QStringLiteral("template")).toString();
        const QString marker = QStringLiteral("@resource:");
        if (!cardDoc.isObject() || (!path.isEmpty() && (!path.startsWith(marker)
            || !path.mid(marker.size()).startsWith(QLatin1String("cards/template-"))
            || !validResourceName(path.mid(marker.size())) || !resources.contains(path.mid(marker.size()))))) {
            if (error) *error = QStringLiteral("QSL card image is missing or invalid"); return false;
        }
    }
    // Do not keep arbitrary fields from an imported file, including secrets
    // masquerading as portable values, in the unencrypted settings store.
    if (device.contains(QStringLiteral("rig/profiles"))) {
        const auto checked = safeRadioProfiles(decodeValue(device.value(QStringLiteral("rig/profiles"))).toByteArray());
        if (checked.isEmpty()) device.remove(QStringLiteral("rig/profiles"));
        else device.insert(QStringLiteral("rig/profiles"), encodeValue(checked));
    }
    if (device.contains(QStringLiteral("rotorGateway/live"))) {
        const auto checked=safeGatewayLive(decodeValue(device.value(QStringLiteral("rotorGateway/live"))).toByteArray());
        if (checked.isEmpty()) device.remove(QStringLiteral("rotorGateway/live"));
        else device.insert(QStringLiteral("rotorGateway/live"),encodeValue(checked));
    }
    QJsonObject root = QJsonDocument::fromJson(json).object();
    QJsonObject report;
    if (!cleanReportDefinition(root.value(QStringLiteral("activityReport")), &report, error)) return false;
    QJsonArray savedReports;
    if (!cleanSavedReports(root.value(QStringLiteral("savedReports")), &savedReports, error)) return false;
    QJsonArray contestGoals;
    if (!contestcomparison::normalizeTransferGoals(root.value(QStringLiteral("contestGoals")), &contestGoals, error)) return false;
    QJsonArray campaigns;
    if (!cleanCampaigns(root.value(QStringLiteral("dxCampaigns")),&campaigns,error)) return false;
    QJsonArray qslCosts;
    if (!qslplanner::normalizeTransferCosts(root.value(QStringLiteral("qslRouteCosts")),&qslCosts,error)) return false;
    QJsonArray qslSelections;
    if (!qslplanner::normalizeTransferSelections(root.value(QStringLiteral("qslSelections")),&qslSelections,error)) return false;
    QJsonArray awardClaims; QJsonObject referenceIdentities;
    if (!normalizeTransferClaims(root.value(QStringLiteral("awardClaims")),&awardClaims,error)
        || !normalizeReferenceIdentities(root.value(QStringLiteral("qsoReferenceIdentities")),awardClaims,&referenceIdentities,error)) return false;
    QSet<QString> selectedTargets;
    for (auto it=approvedQsoMatches.cbegin();it!=approvedQsoMatches.cend();++it) {
        if (!referenceIdentities.contains(it.key()) || it.value().typeId()!=QMetaType::QString
            || it.value().toString().isEmpty() || it.value().toString().size()>128 || selectedTargets.contains(it.value().toString())) {
            if (error) *error=QStringLiteral("Invalid approved QSO match"); return false;
        }
        selectedTargets.insert(it.value().toString());
    }
    root.insert(QStringLiteral("portable"), QJsonObject::fromVariantMap(portable));
    root.insert(QStringLiteral("device"), QJsonObject::fromVariantMap(device));
    static const QSet<QString> profileFields{"uuid", "name", "stationCallsign", "operatorCall",
        "myGridsquare", "myCqZone", "myItuZone", "myDxcc", "myRig", "myAntenna",
        "defaultTxPwr", "lotwStationLocation", "awardAccount", "operatingLocation",
        "validFrom", "validTo", "isDefault"};
    QJsonArray filtered;
    for (const auto& value : root.value(QStringLiteral("stationProfiles")).toArray()) {
        QJsonObject clean;
        const auto row = value.toObject();
        for (auto it = row.begin(); it != row.end(); ++it)
            if (profileFields.contains(it.key())) clean.insert(it.key(), it.value());
        filtered.append(clean);
    }
    root = {{QStringLiteral("format"), root.value(QStringLiteral("format"))},
            {QStringLiteral("version"), root.value(QStringLiteral("version"))},
            {QStringLiteral("portable"), root.value(QStringLiteral("portable"))},
            {QStringLiteral("device"), root.value(QStringLiteral("device"))},
            {QStringLiteral("stationProfiles"), filtered},
            {QStringLiteral("resources"), root.value(QStringLiteral("resources"))},
            {QStringLiteral("activityReport"), report.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(report)},
            {QStringLiteral("savedReports"), savedReports},
            {QStringLiteral("contestGoals"), contestGoals},
            {QStringLiteral("dxCampaigns"), campaigns},
            {QStringLiteral("qslRouteCosts"), qslCosts},
            {QStringLiteral("qslSelections"), qslSelections},
            {QStringLiteral("awardClaims"), awardClaims},
            {QStringLiteral("qsoReferenceIdentities"), referenceIdentities},
            {QStringLiteral("approvedQsoMatches"), QJsonObject::fromVariantMap(approvedQsoMatches)},
            {QStringLiteral("activeStationUuid"), active}};
    const auto awardProfile = QJsonDocument::fromJson(json).object().value(QStringLiteral("awardProfileUuid"));
    if (!awardProfile.isUndefined()) root.insert(QStringLiteral("awardProfileUuid"), awardProfile);
    const auto previous=snapshotTransferState(settings);
    settings.setValue(QStringLiteral("settingsTransfer/pending"), QJsonDocument(root).toJson(QJsonDocument::Compact));
    settings.setValue(QStringLiteral("settingsTransfer/logPath"), logPath);
    settings.setValue(QStringLiteral("settingsTransfer/logIdentity"), logIdentity);
    settings.setValue(QStringLiteral("settingsTransfer/device"), includeDevice);
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        restoreTransferState(settings,previous);
        if (error) *error = QStringLiteral("Cannot save pending import");
        return false;
    }
    if (error) error->clear();
    return true;
}

bool stagedLogMatches(QSettings& settings, const QString& logPath)
{
    const QByteArray expected = settings.value(QStringLiteral("settingsTransfer/logIdentity")).toByteArray();
    return !expected.isEmpty() && expected == fileidentity::read(logPath);
}

static const QSet<QString>& transferReviewKeys()
{
    static const QSet<QString> keys{
        QStringLiteral("n1mm/importedPort"),QStringLiteral("api/importedPort"),
        QStringLiteral("udp/importedPort"),QStringLiteral("udp/importedMulticastGroup"),
        QStringLiteral("udp/importedForward"),QStringLiteral("decolink/importedEnabled"),
        QStringLiteral("decolink/importedPort"),QStringLiteral("hamhublink/importedEnabled"),
        QStringLiteral("hamhublink/importedPort"),QStringLiteral("qsl/wavelogTransferPending")};
    return keys;
}

static bool recoverableTransferSetting(const QString& key)
{
    const auto kind=classify(key);
    return kind==Classification::Portable || kind==Classification::Device;
}

bool recoverPendingProfileSelections(QSettings& settings, QString* error)
{
    const auto key=QStringLiteral("settingsTransfer/selectionRecovery");
    if (!settings.contains(key)) { if (error) error->clear(); return true; }
    const auto value=settings.value(key);
    const auto saved=value.toMap();
    if (value.typeId()!=QMetaType::QVariantMap || saved.value("stationPresent").typeId()!=QMetaType::Bool
        || saved.value("awardPresent").typeId()!=QMetaType::Bool
        || (saved.value("stationPresent").toBool() && !saved.contains("stationValue"))
        || (saved.value("awardPresent").toBool() && !saved.contains("awardValue"))
        || (saved.contains("filtersPresent") && (saved.value("filtersPresent").typeId()!=QMetaType::Bool
            || (saved.value("filtersPresent").toBool() && !saved.contains("filtersValue"))))) {
        if (error) *error=QStringLiteral("Invalid pending profile selection recovery"); return false;
    }
    if (saved.contains(QStringLiteral("reviewSnapshot"))) {
        const auto snapshot=saved.value(QStringLiteral("reviewSnapshot"));
        if (snapshot.typeId()!=QMetaType::QVariantMap) {
            if (error) *error=QStringLiteral("Invalid pending profile selection recovery"); return false;
        }
        const auto values=snapshot.toMap();
        for (auto it=values.cbegin();it!=values.cend();++it) {
            if (!transferReviewKeys().contains(it.key())) {
                if (error) *error=QStringLiteral("Invalid pending profile selection recovery"); return false;
            }
        }
    }
    if (saved.contains(QStringLiteral("settingsSnapshot"))) {
        const auto snapshot=saved.value(QStringLiteral("settingsSnapshot"));
        if (snapshot.typeId()!=QMetaType::QVariantMap) {
            if (error) *error=QStringLiteral("Invalid pending profile selection recovery"); return false;
        }
        const auto values=snapshot.toMap();
        const auto keyList=saved.value(QStringLiteral("settingsSnapshotKeys"));
        if (saved.contains(QStringLiteral("settingsSnapshotKeys")) && keyList.typeId()!=QMetaType::QStringList) {
            if (error) *error=QStringLiteral("Invalid pending profile selection recovery"); return false;
        }
        const auto keyValues=keyList.toStringList();
        const QSet<QString> keys(keyValues.cbegin(),keyValues.cend());
        for (auto it=values.cbegin();it!=values.cend();++it) {
            if (!recoverableTransferSetting(it.key()) || (saved.contains(QStringLiteral("settingsSnapshotKeys")) && !keys.contains(it.key()))) {
                if (error) *error=QStringLiteral("Invalid pending profile selection recovery"); return false;
            }
        }
        for (const auto& settingKey : keys) if (!recoverableTransferSetting(settingKey)) {
            if (error) *error=QStringLiteral("Invalid pending profile selection recovery"); return false;
        }
    }
    // Some legacy cluster records contain local login commands. Recovery
    // records must not duplicate them; only imported source IDs are journaled.
    std::optional<QJsonArray> recoveredCluster;
    if (saved.contains(QStringLiteral("clusterAddedIds"))) {
        const auto added=saved.value(QStringLiteral("clusterAddedIds"));
        if (added.typeId()!=QMetaType::QStringList || saved.value(QStringLiteral("clusterWasPresent")).typeId()!=QMetaType::Bool) {
            if (error) *error=QStringLiteral("Invalid pending profile selection recovery"); return false;
        }
        const auto ids=added.toStringList(); const QSet<QString> imported(ids.cbegin(),ids.cend());
        QJsonParseError parse; const auto document=QJsonDocument::fromJson(settings.value(QStringLiteral("cluster/sources")).toString().toUtf8(),&parse);
        if (parse.error!=QJsonParseError::NoError || !document.isArray()) {
            if (error) *error=QStringLiteral("Cannot recover previous cluster sources"); return false;
        }
        QJsonArray rows;
        for (const auto& entry : document.array()) {
            if (!entry.isObject() || !entry.toObject().value(QStringLiteral("id")).isString()) {
                if (error) *error=QStringLiteral("Cannot recover previous cluster sources"); return false;
            }
            if (!imported.contains(entry.toObject().value(QStringLiteral("id")).toString())) rows.append(entry);
        }
        recoveredCluster=rows;
    }
    std::optional<QJsonArray> recoveredRadio;
    if (saved.contains(QStringLiteral("radioAddedIds"))) {
        const auto added=saved.value(QStringLiteral("radioAddedIds"));
        if (added.typeId()!=QMetaType::QStringList) {
            if (error) *error=QStringLiteral("Invalid pending profile selection recovery"); return false;
        }
        const auto ids=added.toStringList(); const QSet<QString> imported(ids.cbegin(),ids.cend());
        QJsonParseError parse; const auto document=QJsonDocument::fromJson(settings.value(QStringLiteral("rig/profiles")).toByteArray(),&parse);
        if (parse.error!=QJsonParseError::NoError || !document.isArray()) {
            if (error) *error=QStringLiteral("Cannot recover previous radio profiles"); return false;
        }
        QJsonArray rows;
        for (const auto& entry : document.array()) {
            if (!entry.isObject() || !entry.toObject().value(QStringLiteral("id")).isString()) {
                if (error) *error=QStringLiteral("Cannot recover previous radio profiles"); return false;
            }
            if (!imported.contains(entry.toObject().value(QStringLiteral("id")).toString().trimmed())) rows.append(entry);
        }
        recoveredRadio=rows;
    }
    // The snapshot is local to this settings store and is never exported. It
    // excludes credentials, pending-import metadata and voice safety markers.
    if (saved.contains(QStringLiteral("settingsSnapshot"))) {
        const auto values=saved.value(QStringLiteral("settingsSnapshot")).toMap();
        const auto keys=saved.contains(QStringLiteral("settingsSnapshotKeys"))
            ? saved.value(QStringLiteral("settingsSnapshotKeys")).toStringList() : settings.allKeys();
        for (const auto& settingKey : keys) {
            if (!recoverableTransferSetting(settingKey)) continue;
            if (values.contains(settingKey)) settings.setValue(settingKey,values.value(settingKey));
            else settings.remove(settingKey);
        }
        // Older broad snapshots can contain keys no longer present in settings.
        if (!saved.contains(QStringLiteral("settingsSnapshotKeys")))
            for (auto it=values.cbegin();it!=values.cend();++it) settings.setValue(it.key(),it.value());
    }
    for (const auto& pair : {qMakePair(QStringLiteral("station/activeProfile"),QStringLiteral("station")),
                             qMakePair(QStringLiteral("awards/profile"),QStringLiteral("award"))}) {
        if (saved.value(pair.second+QStringLiteral("Present")).toBool())
            settings.setValue(pair.first,saved.value(pair.second+QStringLiteral("Value")));
        else settings.remove(pair.first);
    }
    // Older recovery records did not include filters; leave those untouched.
    if (saved.contains(QStringLiteral("filtersPresent"))) {
        if (saved.value(QStringLiteral("filtersPresent")).toBool())
            settings.setValue(QStringLiteral("layout/savedFilters"),saved.value(QStringLiteral("filtersValue")));
        else settings.remove(QStringLiteral("layout/savedFilters"));
    }
    if (saved.contains(QStringLiteral("reviewSnapshot"))) {
        const auto values=saved.value(QStringLiteral("reviewSnapshot")).toMap();
        for (const auto& reviewKey : transferReviewKeys()) {
            if (values.contains(reviewKey)) settings.setValue(reviewKey,values.value(reviewKey));
            else settings.remove(reviewKey);
        }
    }
    if (recoveredCluster) {
        if (recoveredCluster->isEmpty() && !saved.value(QStringLiteral("clusterWasPresent")).toBool())
            settings.remove(QStringLiteral("cluster/sources"));
        else settings.setValue(QStringLiteral("cluster/sources"),QString::fromUtf8(QJsonDocument(*recoveredCluster).toJson(QJsonDocument::Compact)));
    }
    if (recoveredRadio)
        settings.setValue(QStringLiteral("rig/profiles"),QJsonDocument(*recoveredRadio).toJson(QJsonDocument::Compact));
    settings.remove(key); settings.sync();
    if (settings.status()!=QSettings::NoError) {
        settings.setValue(key,value);
        if (error) *error=QStringLiteral("Cannot recover previous profile selections"); return false;
    }
    if (error) error->clear(); return true;
}

bool cancelStagedImport(QSettings& settings, QString* error)
{
    if (!recoverPendingProfileSelections(settings,error)) return false;
    if (settings.value(QStringLiteral("dvk/transferReview"),false).toBool()) {
        settings.setValue(QStringLiteral("dvk/transferReviewCanceled"),true); settings.sync();
        if (settings.status()!=QSettings::NoError) {
            if (error) *error=QStringLiteral("Could not cancel pending import"); return false;
        }
    }
    if (!clearTransferState(settings)) {
        if (error) *error = QStringLiteral("Could not cancel pending import");
        return false;
    }
    if (error) error->clear();
    return true;
}

bool clearVoiceReviewAfterImport(QSettings& settings, QString* error)
{
    if (settings.value(QStringLiteral("dvk/transferReviewCanceled"),false).toBool()) return true;
    settings.remove(QStringLiteral("dvk/transferReview")); settings.sync();
    if (settings.status()!=QSettings::NoError) {
        // QSettings retains a failed removal in its in-process cache.
        settings.setValue(QStringLiteral("dvk/transferReview"),true);
        if (error) *error=QStringLiteral("Could not apply settings");
        return false;
    }
    return true;
}

bool applyStagedImport(QSettings& settings, LogDatabase& db, const QString& logPath, QString* error,
                       const QString& resourceRoot, QStringList* keptResources, const QString& localResourceRoot)
{
    const QByteArray json = settings.value(QStringLiteral("settingsTransfer/pending")).toByteArray();
    if (json.isEmpty()) { if (error) error->clear(); return true; }
    if (!recoverPendingProfileSelections(settings,error)) return false;
    if (!stagedLogMatches(settings, logPath)) {
        if (error) *error = QStringLiteral("The pending settings import belongs to a different log");
        return false;
    }
    if (!db.isOpen() || !db.fileIdentityMatchesOpen() || db.path()!=logPath) {
        if (error) *error=QStringLiteral("The destination log is not open or has changed"); return false;
    }
    QVariantMap portable, device, resources;
    QList<StationProfile> profiles;
    QString active;
    if (!readSettings(json, &portable, error) || !readDeviceSettings(json, &device, error)
        || !readProfiles(json, &profiles, &active, error) || !readResources(json, &resources, error)) return false;
    QJsonObject report;
    const auto root = QJsonDocument::fromJson(json).object();
    QJsonArray savedReports;
    QJsonArray contestGoals;
    QJsonArray campaigns;
    QJsonArray qslCosts;
    QJsonArray qslSelections;
    QJsonArray awardClaims;
    QJsonObject referenceIdentities;
    if (!cleanReportDefinition(root.value(QStringLiteral("activityReport")), &report, error)
        || !cleanSavedReports(root.value(QStringLiteral("savedReports")), &savedReports, error)
        || !contestcomparison::normalizeTransferGoals(root.value(QStringLiteral("contestGoals")), &contestGoals, error)
        || !cleanCampaigns(root.value(QStringLiteral("dxCampaigns")),&campaigns,error)
        || !qslplanner::normalizeTransferCosts(root.value(QStringLiteral("qslRouteCosts")),&qslCosts,error)
        || !qslplanner::normalizeTransferSelections(root.value(QStringLiteral("qslSelections")),&qslSelections,error)
        || !normalizeTransferClaims(root.value(QStringLiteral("awardClaims")),&awardClaims,error)
        || !normalizeReferenceIdentities(root.value(QStringLiteral("qsoReferenceIdentities")),awardClaims,&referenceIdentities,error)) return false;
    const auto selectedValue=root.value(QStringLiteral("approvedQsoMatches"));
    if (!selectedValue.isUndefined() && !selectedValue.isObject()) { if (error) *error=QStringLiteral("Invalid approved QSO matches"); return false; }
    const auto selected=selectedValue.toObject(); QHash<QString,qint64> approved; QSet<QString> selectedTargets;
    for (auto it=selected.begin();it!=selected.end();++it) {
        const auto uuid=it.value().toString(); const auto ref=referenceIdentities.value(it.key()).toObject();
        if (!it.value().isString() || uuid.isEmpty() || selectedTargets.contains(uuid) || ref.isEmpty() || db.idForUuid(it.key())>0) {
            if (error) *error=QStringLiteral("Approved QSO match is invalid or has changed"); return false;
        }
        const auto id=db.idForUuid(uuid); const auto meta=id>0 ? db.meta(id) : std::nullopt;
        QsoReferenceIdentity identity{ref.value("call").toString(),ref.value("date").toString(),ref.value("time").toString(),
            ref.value("band").toString(),ref.value("mode").toString(),ref.value("submode").toString(),ref.value("stationCall").toString()};
        QList<qint64> candidates; QString why;
        if (!meta || meta->deleted || !suggestQsoReferenceCandidates(db,identity,&candidates,&why) || !candidates.contains(id)) {
            if (error) *error=QStringLiteral("Approved QSO match is no longer available or no longer matches"); return false;
        }
        selectedTargets.insert(uuid); approved.insert(it.key(),id);
    }
    // Validate profile references before touching files or creating any profiles.
    // A deleted destination UUID is not available: importProfiles preserves it
    // rather than reviving it implicitly.
    QSet<QString> availableProfiles, deletedProfiles;
    for (const auto& profile : db.stationProfiles(true)) {
        if (profile.deleted) deletedProfiles.insert(profile.uuid);
        else availableProfiles.insert(profile.uuid);
    }
    for (const auto& profile : profiles)
        if (!deletedProfiles.contains(profile.uuid)) availableProfiles.insert(profile.uuid);
    const auto profileAvailable=[&availableProfiles](const QString& uuid) { return uuid.isEmpty() || availableProfiles.contains(uuid); };
    if (!profileAvailable(active)) { if (error) *error=QStringLiteral("Active station profile unavailable"); return false; }
    const auto awardSelection=root.value(QStringLiteral("awardProfileUuid"));
    if (awardSelection.isString() && !profileAvailable(awardSelection.toString())) {
        if (error) *error=QStringLiteral("Award station profile unavailable"); return false;
    }
    for (const auto& value : qslSelections)
        if (!profileAvailable(value.toObject().value("profileUuid").toString())) {
            if (error) *error=QStringLiteral("QSL selection station profile unavailable"); return false;
        }
    for (const auto& value : campaigns)
        if (!profileAvailable(value.toObject().value("stationProfileUuid").toString())) {
            if (error) *error=QStringLiteral("Campaign station profile unavailable"); return false;
        }
    if (!validateImportedProfileLocations(db,profiles,error)) return false;
    if (!awardClaims.isEmpty()) {
        QJsonArray localClaims; QSet<QString> localIds;
        if (!readLocalAwardClaims(db,&localClaims,&localIds,error)) return false;
    }
    QSet<QString> localValuesToReview;
    QStringList sensitiveLocalKept;
    std::optional<QStringList> radioAddedIds;
    const auto normalizedRadioDevice=deviceWithLegacyRadioProfiles(device,nullptr);
    for (auto it=portable.cbegin();it!=portable.cend();++it) localValuesToReview.insert(it.key());
    if (settings.value(QStringLiteral("settingsTransfer/device")).toBool()) {
        for (auto it=device.cbegin();it!=device.cend();++it) localValuesToReview.insert(it.key());
        localValuesToReview.insert(QStringLiteral("rig/profiles"));
    }
    for (const auto& settingKey : localValuesToReview) {
        // Existing cluster lists have their own ID-only recovery mechanism.
        if (settingKey==QLatin1String("cluster/sources") || !recoverableTransferSetting(settingKey)
            || !settings.contains(settingKey)) continue;
        const auto localValue=settings.value(settingKey);
        const bool unreadableRadio=settingKey==QLatin1String("rig/profiles")
            && !localValue.toByteArray().isEmpty()
            && !QJsonDocument::fromJson(localValue.toByteArray()).isArray();
        if (unreadableRadio || sensitiveRecoveryValue(localValue)) {
            if (settingKey==QLatin1String("rig/profiles") && normalizedRadioDevice.contains(settingKey)) {
                const auto local=QJsonDocument::fromJson(settings.value(settingKey).toByteArray());
                const auto incoming=QJsonDocument::fromJson(safeRadioProfiles(decodeValue(normalizedRadioDevice.value(settingKey)).toByteArray()));
                if (local.isArray() && incoming.isArray() && !incoming.array().isEmpty()) {
                    QStringList added;
                    if (mergeRadioProfiles(local.array(),incoming.array(),&added)) {
                        radioAddedIds=added;
                        continue;
                    }
                }
            }
            sensitiveLocalKept.append(settingKey);
            portable.remove(settingKey); device.remove(settingKey);
            if (settingKey==QLatin1String("rig/profiles")) {
                // Legacy radio fields can synthesize a profile; preserve the
                // existing sensitive list and defer that radio import too.
                for (auto it=device.begin();it!=device.end();) {
                    if (it.key().startsWith(QLatin1String("rig/"))) it=device.erase(it);
                    else ++it;
                }
            }
        }
    }
    QString mergedClusterSources;
    QStringList clusterSourcesKept;
    if (portable.contains(QStringLiteral("cluster/sources"))
        && !mergeClusterSources(decodeValue(portable.value(QStringLiteral("cluster/sources"))),
                                settings.value(QStringLiteral("cluster/sources")),&mergedClusterSources,&clusterSourcesKept,error)) return false;
    if (keptResources) { keptResources->clear(); keptResources->append(clusterSourcesKept); keptResources->append(sensitiveLocalKept); }
    // Keep all log-backed transfer stages together. Resource files and native
    // settings are separate stores and remain retriable if a later step fails.
    QSqlQuery logTransfer(db.connection());
    if (!logTransfer.exec(QStringLiteral("SAVEPOINT transfer_log_data"))) {
        if (error) *error=QStringLiteral("Cannot prepare log settings import"); return false;
    }
    bool logReleased=false;
    const auto rollbackLog=qScopeGuard([&] {
        if (!logReleased) {
            logTransfer.exec(QStringLiteral("ROLLBACK TO transfer_log_data"));
            logTransfer.exec(QStringLiteral("RELEASE transfer_log_data"));
        }
    });
    const auto imported = importProfiles(db, profiles);
    if (!imported.error.isEmpty()) { if (error) *error = imported.error; return false; }
    if (keptResources) keptResources->append(imported.kept);
    if (!contestcomparison::importTransferGoals(db.connection(), contestGoals, keptResources, error)) return false;
    if (!dxcampaign::importTransferSnapshots(db,campaigns,keptResources,error)) return false;
    if (!qslplanner::importTransferCosts(db,qslCosts,keptResources,error)) return false;
    if (!qslplanner::importTransferSelections(db,qslSelections,keptResources,error)) return false;
    if (!awardClaims.isEmpty()) {
        QSqlQuery transaction(db.connection());
        if (!transaction.exec(QStringLiteral("SAVEPOINT transfer_award_claims"))) {
            if (error) *error=QStringLiteral("Cannot prepare award claims import"); return false;
        }
        bool released=false;
        const auto rollback=qScopeGuard([&] { if (!released) { transaction.exec(QStringLiteral("ROLLBACK TO transfer_award_claims")); transaction.exec(QStringLiteral("RELEASE transfer_award_claims")); } });
        QJsonArray saved; QSet<QString> existing;
        if (!readLocalAwardClaims(db,&saved,&existing,error)) return false;
        QString why; bool changed=false;
        for (const auto& value : awardClaims) {
            const auto row=value.toObject(); auto claim=awards::AwardClaim::fromJson(row,&why);
            if (!claim) { if (error) *error=why; return false; }
            if (existing.contains(claim->id)) {
                if (keptResources) keptResources->append(QStringLiteral("award-claim-existing/")+claim->id);
                continue;
            }
            QList<qint64> refs[3]; bool ok=true;
            for (int i=0;ok && i<3;++i) {
                QSet<qint64> used;
                for (const auto& item : row.value(claimUuidKeys.at(i)).toArray()) {
                    const auto uuid=item.toString(); QList<qint64> exact;
                    qint64 id=0;
                    if (resolveQsoReferences(db,{uuid},&exact,&why)) id=exact.first();
                    else id=approved.value(uuid,0);
                    if (id<=0 || used.contains(id)) { ok=false; break; }
                    used.insert(id); refs[i].append(id);
                }
            }
            if (!ok) { if (keptResources) keptResources->append(QStringLiteral("award-claim-unmatched/")+claim->id); continue; }
            claim->qsoIds=refs[0]; claim->creditedQsoIds=refs[1]; claim->rejectedQsoIds=refs[2];
            saved.append(claim->toJson()); existing.insert(claim->id); changed=true;
        }
        if (changed && !db.setSettingChecked(QStringLiteral("awards/claims"),QString::fromUtf8(QJsonDocument(saved).toJson(QJsonDocument::Compact)))) {
            if (error) *error=QStringLiteral("Cannot import award claims"); return false;
        }
        if (!transaction.exec(QStringLiteral("RELEASE transfer_award_claims"))) {
            if (error) *error=QStringLiteral("Cannot finish award claims import"); return false;
        }
        released=true;
    }
    if (!report.isEmpty() || !savedReports.isEmpty()) {
        QSqlQuery query(db.connection());
        if (!query.exec(QStringLiteral("SAVEPOINT transfer_report"))) {
            if (error) *error = QStringLiteral("Cannot prepare activity report import"); return false;
        }
        bool ok = true;
        if (!report.isEmpty()) {
            const bool extended = !report.value(QStringLiteral("mode")).toString().isEmpty();
            if (extended) ok = db.setSettingChecked(QStringLiteral("activity_report_v2"), QString::fromUtf8(QJsonDocument(report).toJson(QJsonDocument::Compact)));
            else ok = query.exec(QStringLiteral("DELETE FROM app_setting WHERE key='activity_report_v2'"));
            const auto first = extended ? QJsonObject{{"kind", "mode-filter-v2"}} : report;
            ok = ok && db.setSettingChecked(QStringLiteral("activity_report_v1"), QString::fromUtf8(QJsonDocument(first).toJson(QJsonDocument::Compact)));
        }
        for (const auto& value : savedReports) {
            if (!ok) break;
            const auto row = value.toObject();
            query.prepare(QStringLiteral("INSERT OR IGNORE INTO app_setting(key,value) SELECT ?,? WHERE (SELECT COUNT(*) FROM app_setting WHERE substr(key,1,13)='saved_report.')<1000 OR EXISTS(SELECT 1 FROM app_setting WHERE key=?)"));
            const QString key = QStringLiteral("saved_report.") + row.value(QStringLiteral("id")).toString();
            query.addBindValue(key); query.addBindValue(QString::fromUtf8(QJsonDocument(row).toJson(QJsonDocument::Compact))); query.addBindValue(key);
            ok = query.exec();
            if (ok && query.numRowsAffected() == 0) {
                query.prepare(QStringLiteral("SELECT 1 FROM app_setting WHERE key=?")); query.addBindValue(key);
                ok = query.exec() && query.next();
                if (ok && keptResources) keptResources->append(key);
            }
        }
        if (!ok || !query.exec(QStringLiteral("RELEASE transfer_report"))) {
            query.exec(QStringLiteral("ROLLBACK TO transfer_report")); query.exec(QStringLiteral("RELEASE transfer_report"));
            if (error) *error = QStringLiteral("Cannot import activity report"); return false;
        }
    }
    // Persist the review guard before touching voice files. It survives a
    // process interruption and cancellation of the pending import.
    bool hasVoiceResources=false;
    for (int slot=1;slot<=8;++slot) hasVoiceResources |= resources.contains(QStringLiteral("dvk/F%1.wav").arg(slot));
    if (hasVoiceResources) {
        settings.setValue(QStringLiteral("dvk/transferReview"),true); settings.sync();
        if (settings.status()!=QSettings::NoError) { if (error) *error=QStringLiteral("Could not apply settings"); return false; }
    }
    // Wait until log-backed stages succeed before writing external resources.
    const auto resourceResult = importResources(resources, resourceRoot, localResourceRoot);
    // On a reported failure, remove only newly created, unchanged voice files.
    // Existing or concurrently replaced files are never intentionally removed.
    const auto rollbackVoice=qScopeGuard([&] {
        if (logReleased) return;
        rollbackCreatedVoiceResources(resources,resourceRoot,resourceResult.createdVoiceIdentities);
    });
    if (!resourceResult.error.isEmpty()) { if (error) *error = resourceResult.error; return false; }
    // Voice labels describe what will be transmitted. If a local recording is
    // kept, never attach the incoming recording's label to that local audio.
    QStringList keptVoiceLabels;
    bool incomingVoice=false;
    for (int slot=1;slot<=8;++slot) incomingVoice |= resources.contains(QStringLiteral("dvk/F%1.wav").arg(slot));
    const bool incomingVoiceLabels=portable.contains(QStringLiteral("dvk/labels"));
    if (incomingVoiceLabels || incomingVoice) {
        const auto value=incomingVoiceLabels ? decodeValue(portable.value(QStringLiteral("dvk/labels"))) : QVariant(QStringList{});
        if (value.typeId()!=QMetaType::QStringList && value.typeId()!=QMetaType::QVariantList) {
            portable.remove(QStringLiteral("dvk/labels"));
            keptVoiceLabels.append(QStringLiteral("dvk/labels"));
        } else {
            QStringList incoming=value.toStringList(), local=settings.value(QStringLiteral("dvk/labels")).toStringList();
            const QStringList defaults{"CQ","Call","Exch","TU","?","AGN","NR?","73"};
            while (incoming.size()<defaults.size()) incoming.append(defaults.at(incoming.size()));
            while (local.size()<defaults.size()) local.append(defaults.at(local.size()));
            for (int slot=1;slot<=defaults.size();++slot) {
                const QString name=QStringLiteral("dvk/F%1.wav").arg(slot);
                const QFileInfo target(QDir(resourceRoot).filePath(name));
                const bool existingWithoutIncoming=!resourceRoot.isEmpty() && !resources.contains(name)
                    && target.isFile() && target.size()>44;
                if (resourceResult.kept.contains(name) || existingWithoutIncoming || (!incomingVoiceLabels && !resources.contains(name))) {
                    incoming[slot-1]=local.at(slot-1);
                    keptVoiceLabels.append(QStringLiteral("dvk/labels/F%1").arg(slot));
                }
            }
            portable.insert(QStringLiteral("dvk/labels"),encodeValue(incoming));
        }
    }
    if (portable.contains(QStringLiteral("cards/card"))) {
        auto card = QJsonDocument::fromJson(portable.value(QStringLiteral("cards/card")).toString().toUtf8()).object();
        const QString marker = QStringLiteral("@resource:");
        const QString path = card.value(QStringLiteral("template")).toString();
        if (!path.isEmpty()) {
            const QString name = path.mid(marker.size());
            if (!path.startsWith(marker) || !name.startsWith(QLatin1String("cards/template-"))
                || !validResourceName(name) || !resources.contains(name)
                || resourceResult.kept.contains(name)) {
                if (error) *error = QStringLiteral("Cannot restore QSL card image"); return false;
            }
            card.insert(QStringLiteral("template"), QDir(resourceRoot).filePath(name));
            portable.insert(QStringLiteral("cards/card"), QString::fromUtf8(QJsonDocument(card).toJson(QJsonDocument::Compact)));
        }
    }
    if (keptResources) { keptResources->append(resourceResult.kept); keptResources->append(keptVoiceLabels); }
    // The following selections may refer to profiles created in this
    // transaction. Restore them in memory if settings or the log commit fail.
    const QStringList profileSelections{QStringLiteral("station/activeProfile"),QStringLiteral("awards/profile"),QStringLiteral("layout/savedFilters")};
    QHash<QString,QVariant> previousSelections;
    for (const auto& key : profileSelections) if (settings.contains(key)) previousSelections.insert(key,settings.value(key));
    bool settingsSynced=false;
    const auto restoreSelections=qScopeGuard([&] {
        if (logReleased) return;
        for (const auto& key : profileSelections) {
            if (previousSelections.contains(key)) settings.setValue(key,previousSelections.value(key));
            else settings.remove(key);
        }
        if (settingsSynced) settings.sync();
    });
    QVariantMap recovery{{QStringLiteral("stationPresent"),previousSelections.contains(profileSelections.at(0))},
                         {QStringLiteral("awardPresent"),previousSelections.contains(profileSelections.at(1))},
                         {QStringLiteral("filtersPresent"),previousSelections.contains(profileSelections.at(2))}};
    if (previousSelections.contains(profileSelections.at(0))) recovery.insert(QStringLiteral("stationValue"),previousSelections.value(profileSelections.at(0)));
    if (previousSelections.contains(profileSelections.at(1))) recovery.insert(QStringLiteral("awardValue"),previousSelections.value(profileSelections.at(1)));
    if (previousSelections.contains(profileSelections.at(2))) recovery.insert(QStringLiteral("filtersValue"),previousSelections.value(profileSelections.at(2)));
    QVariantMap reviewSnapshot;
    for (const auto& reviewKey : transferReviewKeys())
        if (settings.contains(reviewKey)) reviewSnapshot.insert(reviewKey,settings.value(reviewKey));
    recovery.insert(QStringLiteral("reviewSnapshot"),reviewSnapshot);
    QSet<QString> snapshotKeys;
    for (auto it=portable.cbegin();it!=portable.cend();++it)
        if (recoverableTransferSetting(it.key())) snapshotKeys.insert(it.key());
    if (settings.value(QStringLiteral("settingsTransfer/device")).toBool()) {
        for (auto it=device.cbegin();it!=device.cend();++it)
            if (recoverableTransferSetting(it.key())) snapshotKeys.insert(it.key());
        for (const auto& settingKey : transferDeviceSafetyKeys()) snapshotKeys.insert(settingKey);
        if (!sensitiveLocalKept.contains(QStringLiteral("rig/profiles")) && !radioAddedIds) snapshotKeys.insert(QStringLiteral("rig/profiles"));
        snapshotKeys.insert(QStringLiteral("rig/activeProfile"));
        for (const auto& settingKey : settings.allKeys())
            if (settingKey.startsWith(QLatin1String("qsl/auto/"))) snapshotKeys.insert(settingKey);
    }
    if (radioAddedIds) {
        recovery.insert(QStringLiteral("radioAddedIds"),*radioAddedIds);
        snapshotKeys.remove(QStringLiteral("rig/profiles"));
    }
    if (snapshotKeys.contains(QStringLiteral("cluster/sources")) && settings.contains(QStringLiteral("cluster/sources"))) {
        const auto current=settings.value(QStringLiteral("cluster/sources"));
        if (!current.toString().isEmpty()) {
            QSet<QString> existingIds;
            for (const auto& value : QJsonDocument::fromJson(current.toString().toUtf8()).array())
                existingIds.insert(value.toObject().value(QStringLiteral("id")).toString());
            QStringList added;
            for (const auto& value : QJsonDocument::fromJson(mergedClusterSources.toUtf8()).array()) {
                const auto id=value.toObject().value(QStringLiteral("id")).toString();
                if (!existingIds.contains(id)) added.append(id);
            }
            recovery.insert(QStringLiteral("clusterAddedIds"),added);
            recovery.insert(QStringLiteral("clusterWasPresent"),true);
            snapshotKeys.remove(QStringLiteral("cluster/sources"));
        }
    }
    QVariantMap settingsSnapshot;
    for (const auto& settingKey : snapshotKeys)
        if (settings.contains(settingKey)) settingsSnapshot.insert(settingKey,settings.value(settingKey));
    recovery.insert(QStringLiteral("settingsSnapshot"),settingsSnapshot);
    auto sortedSnapshotKeys=QStringList(snapshotKeys.values()); sortedSnapshotKeys.sort();
    recovery.insert(QStringLiteral("settingsSnapshotKeys"),sortedSnapshotKeys);
    settings.setValue(QStringLiteral("settingsTransfer/selectionRecovery"),recovery); settings.sync();
    if (settings.status()!=QSettings::NoError) {
        if (error) *error=QStringLiteral("Could not apply settings"); return false;
    }
    // A database commit can fail after QSettings has already been synced.
    // Restore the affected settings on an in-process failure; the persistent
    // selection recovery and voice-review markers have their own safeguards.
    QHash<QString,QVariant> previousSettings;
    // Destination-only review entries can be created by device imports even
    // though they are deliberately not transferable.
    auto rollbackKeys=snapshotKeys | transferReviewKeys();
    if (recovery.contains(QStringLiteral("clusterAddedIds"))) rollbackKeys.insert(QStringLiteral("cluster/sources"));
    if (radioAddedIds) rollbackKeys.insert(QStringLiteral("rig/profiles"));
    for (const auto& key : rollbackKeys)
        if (settings.contains(key)) previousSettings.insert(key,settings.value(key));
    const auto restoreSettings=qScopeGuard([&] {
        if (logReleased) return;
        for (const auto& key : rollbackKeys) {
            if (previousSettings.contains(key)) settings.setValue(key,previousSettings.value(key));
            else settings.remove(key);
        }
        settings.sync();
    });
    if (!active.isEmpty()) {
        for (const auto& profile : db.stationProfiles(false)) {
            if (profile.uuid == active) {
                settings.setValue(QStringLiteral("station/activeProfile"), profile.id);
                break;
            }
        }
    }
    importSettings(settings, portable, keptResources);
    if (portable.contains(QStringLiteral("cluster/sources")))
        settings.setValue(QStringLiteral("cluster/sources"),mergedClusterSources);
    if (portable.contains(QStringLiteral("layout/savedFilters"))) {
        const auto incoming=decodeValue(portable.value(QStringLiteral("layout/savedFilters")));
        if (incoming.typeId()!=QMetaType::QVariantMap) {
            if (error) *error=QStringLiteral("Invalid saved log filters"); return false;
        }
        const auto filters=restoreLogFilters(incoming.toMap(),settings.value(QStringLiteral("layout/savedFilters")).toMap(),
                                             db.stationProfiles(false),keptResources);
        settings.setValue(QStringLiteral("layout/savedFilters"),filters);
    }
    const auto awardProfile = root.value(QStringLiteral("awardProfileUuid"));
    if (awardProfile.isString()) {
        const QString uuid = awardProfile.toString();
        if (uuid.isEmpty()) settings.setValue(QStringLiteral("awards/profile"), 0);
        else for (const auto& profile : db.stationProfiles(false)) {
            if (profile.uuid == uuid) { settings.setValue(QStringLiteral("awards/profile"), profile.id); break; }
        }
    }
    importDeviceSettings(settings, device, settings.value(QStringLiteral("settingsTransfer/device")).toBool(), keptResources);
    // Some profile selections and merged values bypass importSettings(), which
    // only syncs when ordinary portable values changed. Persist them before
    // removing the retry record so an I/O failure leaves the import pending.
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        if (error) *error = QStringLiteral("Could not apply settings");
        return false;
    }
    settingsSynced=true;
    if (!logTransfer.exec(QStringLiteral("RELEASE transfer_log_data"))) {
        if (error) *error=QStringLiteral("Cannot finish log settings import"); return false;
    }
    logReleased=true;
    if (sensitiveLocalKept.contains(QStringLiteral("rig/profiles"))) {
        const auto candidate=safeRadioProfiles(decodeValue(normalizedRadioDevice.value(QStringLiteral("rig/profiles"))).toByteArray());
        if (!candidate.isEmpty() && !QJsonDocument::fromJson(candidate).array().isEmpty()) {
            const auto key=QStringLiteral("rig/importedProfilesPending");
            QByteArray merged=candidate;
            if (settings.contains(key)) {
                const auto existing=settings.value(key).toByteArray();
                if (!validRecoveryRadioProfiles(existing)) {
                    if (keptResources) keptResources->append(key);
                    merged.clear();
                } else {
                    QStringList conflicts;
                    const auto rows=mergeRadioProfiles(QJsonDocument::fromJson(existing).array(),
                                                       QJsonDocument::fromJson(candidate).array(),nullptr,&conflicts);
                    if (!rows) { if (keptResources) keptResources->append(key); merged.clear(); }
                    else merged=QJsonDocument(*rows).toJson(QJsonDocument::Compact);
                    if (keptResources) for (const auto& id : conflicts) keptResources->append(key+QLatin1Char('/')+id);
                }
            }
            if (!merged.isEmpty() && settings.value(key).toByteArray()!=merged) {
                settings.setValue(key,merged); settings.sync();
                if (settings.status()!=QSettings::NoError) {
                    if (error) *error=QStringLiteral("Could not save imported radio profiles for review"); return false;
                }
            }
        }
    }
    if (hasVoiceResources && !clearVoiceReviewAfterImport(settings,error)) return false;
    if (!clearTransferState(settings)) {
        if (error) *error = QStringLiteral("Could not clear pending settings import");
        return false;
    }
    if (error) error->clear();
    return true;
}
}
