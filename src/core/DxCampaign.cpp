#include <limits>
#include "core/DxCampaign.h"
#include "core/LogDatabase.h"
#include "core/LogTime.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QCryptographicHash>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <limits>

namespace decolog::core::dxcampaign {
std::optional<ReviewContext> captureReviewContext(const LogDatabase& db)
{
    if (!db.isOpen() || db.path().isEmpty() || db.identity().isEmpty() || db.openFileIdentity().isEmpty() || !db.fileIdentityMatchesOpen()) return {};
    return ReviewContext{db.path(),db.identity(),db.openFileIdentity(),db.openGeneration()};
}
bool reviewContextCurrent(const LogDatabase& db,const ReviewContext& context)
{
    const auto current=captureReviewContext(db);
    return current && current->path==context.path && current->identity==context.identity &&
        current->fileIdentity==context.fileIdentity && current->generation==context.generation;
}
namespace {
const QString prefix=QStringLiteral("dx_campaign.");
QString cloudBaseKey(const QString& account,const QString& id)
{
    return QStringLiteral("dx_campaign_cloud_base.")+QString::fromLatin1(QCryptographicHash::hash(account.toUtf8(),QCryptographicHash::Sha256).toHex())+QLatin1Char('.')+id;
}
QString campaignMode(const QString& text)
{
    const QString mode=text.trimmed().toUpper();
    if (mode==QLatin1String("USB") || mode==QLatin1String("LSB")) return QStringLiteral("SSB");
    return mode;
}
// ISO timestamps with numeric offsets can be recorded on an adjacent local day.
// Widen the indexed text range, then apply the exact UTC-day check below.
QString lowerDateBound(const QDate& date)
{
    const QDate previous=date.addDays(-1);
    return !previous.isValid() || previous.year()<1 ? QString() : previous.toString(Qt::ISODate)+QStringLiteral("T00:00:00");
}
QString upperDateBound(const QDate& date)
{
    const QDate after=date.addDays(2);
    return !after.isValid() || after.year()>9999 ? QString(QChar(0xffff)) : after.toString(Qt::ISODate)+QStringLiteral("T00:00:00");
}
bool fail(QString* error,const QString& message) { if(error) *error=message; return false; }
bool valid(const Campaign& c,QString* error)
{
    static const QRegularExpression call(QStringLiteral("^[A-Z0-9/]{3,24}$"));
    static const QRegularExpression uuid(QStringLiteral("^[0-9a-f-]{36}$"));
    if ((!c.id.isEmpty() && !uuid.match(c.id).hasMatch()) || c.title.trimmed().isEmpty() || c.title.size()>200 ||
        !c.start.isValid() || !c.end.isValid() || c.start.year()<1 || c.end>=QDate(9999,12,31) || c.end<c.start || !c.verifiedAt.isValid() || c.verifiedAt.timeSpec()==Qt::LocalTime ||
        c.calls.isEmpty() || c.calls.size()>32 || c.bands.isEmpty() || c.bands.size()>30 || c.modes.isEmpty() || c.modes.size()>30 ||
        c.source.trimmed().isEmpty() || c.source.size()>2048 || c.stationProfileId<0) return fail(error,QStringLiteral("Invalid campaign details"));
    QSet<QString> seen;
    for (const auto& item : c.calls) {
        if (!call.match(item).hasMatch() || seen.contains(item)) return fail(error,QStringLiteral("Invalid or duplicate callsign"));
        seen.insert(item);
    }
    for (const QStringList& values : {c.bands,c.modes}) {
        QSet<QString> unique;
        for (const auto& value : values) {
            if (value.isEmpty() || value.size()>24 || unique.contains(value)) return fail(error,QStringLiteral("Invalid or duplicate matrix value"));
            unique.insert(value);
        }
    }
    for (const QString& band : c.bands) if (band!=band.trimmed().toLower()) return fail(error,QStringLiteral("Bands must be lowercase"));
    for (const QString& mode : c.modes) if (mode!=mode.trimmed().toUpper()) return fail(error,QStringLiteral("Modes must be uppercase"));
    if (c.goals.size()>900) return fail(error,QStringLiteral("Too many campaign goals"));
    QSet<QPair<QString,QString>> goals;
    for (const Goal& goal : c.goals) {
        const QPair<QString,QString> key{goal.band,goal.mode};
        if (goal.band.isEmpty() || goal.band.size()>24 || goal.band!=goal.band.trimmed().toLower() ||
            goal.mode.isEmpty() || goal.mode.size()>24 || goal.mode!=goal.mode.trimmed().toUpper() || goals.contains(key) ||
            (goal.target!=QLatin1String("worked") && goal.target!=QLatin1String("confirmed"))) return fail(error,QStringLiteral("Invalid or duplicate campaign goal"));
        goals.insert(key);
    }
    return true;
}
QJsonObject encode(const Campaign& c)
{
    QJsonArray goals; for (const Goal& goal : c.goals) goals.append(QJsonObject{{"band",goal.band},{"mode",goal.mode},{"target",goal.target}});
    return {{"format",1},{"id",c.id},{"title",c.title},{"calls",QJsonArray::fromStringList(c.calls)},
        {"start",c.start.toString(Qt::ISODate)},{"end",c.end.toString(Qt::ISODate)},{"source",c.source},
        {"verifiedAt",c.verifiedAt.toUTC().toString(Qt::ISODateWithMs)},{"bands",QJsonArray::fromStringList(c.bands)},
        {"modes",QJsonArray::fromStringList(c.modes)},{"stationProfileId",QString::number(c.stationProfileId)},
        {"archived",c.archived},{"watched",c.watched},{"watchGoalsOnly",c.watchGoalsOnly},{"goals",goals},{"revision",c.revision}, {"basedOnRevision",c.basedOnRevision}};
}
QStringList strings(const QJsonValue& v)
{
    QStringList out; if (!v.isArray()) return out;
    for (const auto& item : v.toArray()) { if (!item.isString()) return {}; out << item.toString(); } return out;
}
std::optional<Campaign> decode(const QString& raw)
{
    QJsonParseError e; const auto doc=QJsonDocument::fromJson(raw.toUtf8(),&e); if(e.error!=QJsonParseError::NoError || !doc.isObject()) return {};
    const auto o=doc.object(); if(o.value("format").toInt()!=1) return {};
    for (const auto* key : {"archived", "watched", "watchGoalsOnly"})
        if (o.contains(QLatin1String(key)) && !o.value(QLatin1String(key)).isBool()) return {};
    Campaign c; c.id=o.value("id").toString(); c.title=o.value("title").toString(); c.calls=strings(o.value("calls"));
    c.start=QDate::fromString(o.value("start").toString(),Qt::ISODate); c.end=QDate::fromString(o.value("end").toString(),Qt::ISODate);
    c.source=o.value("source").toString(); c.verifiedAt=QDateTime::fromString(o.value("verifiedAt").toString(),Qt::ISODate);
    if (o.contains("supersededAt")) {
        if (!o.value("supersededAt").isString()) return {};
        c.supersededAt=QDateTime::fromString(o.value("supersededAt").toString(),Qt::ISODateWithMs);
        if (!c.supersededAt.isValid() || c.supersededAt.timeSpec()==Qt::LocalTime) return {};
    }
    c.bands=strings(o.value("bands")); c.modes=strings(o.value("modes"));
    if (o.contains("goals")) {
        if (!o.value("goals").isArray()) return {};
        for (const auto& value : o.value("goals").toArray()) {
            if (!value.isObject()) return {}; const auto goal=value.toObject();
            c.goals.append({goal.value("band").toString(),goal.value("mode").toString(),goal.value("target").toString()});
        }
    }
    bool ok=false; c.stationProfileId=o.value("stationProfileId").toString().toLongLong(&ok);
    c.archived=o.value("archived").toBool(); c.watched=o.value("watched").toBool(false); c.watchGoalsOnly=o.value("watchGoalsOnly").toBool(false); c.revision=o.value("revision").toInt();
    if (o.contains("basedOnRevision")) {
        const auto value=o.value("basedOnRevision");
        if (!value.isDouble() || value.toDouble()!=value.toInt() || value.toInt()<0 || value.toInt()>=c.revision) return {};
        c.basedOnRevision=value.toInt();
    }
    if(!ok || c.id.isEmpty() || c.revision<1 || !valid(c,nullptr)) return {}; return c;
}
}
std::optional<QJsonObject> portableSnapshot(const LogDatabase& db,const Campaign& c,QString* error)
{
    if (!db.isOpen() || c.id.isEmpty() || c.revision<1 || !valid(c,error)) return {};
    QString profileUuid;
    if (c.stationProfileId) {
        const auto profile=db.stationProfile(c.stationProfileId);
        if (!profile || profile->deleted || profile->uuid.trimmed().isEmpty()) {
            fail(error,QStringLiteral("Campaign station profile unavailable")); return {};
        }
        profileUuid=profile->uuid;
    }
    QJsonObject data=encode(c);
    data.remove(QStringLiteral("stationProfileId"));
    data.remove(QStringLiteral("basedOnRevision")); // local history is not transferred by this snapshot
    data.insert(QStringLiteral("stationProfileUuid"),profileUuid);
    if (error) error->clear();
    return data;
}
bool validatePortableSnapshot(const QJsonObject& snapshot,QString* error)
{
    if (snapshot.contains(QStringLiteral("stationProfileId")) || snapshot.contains(QStringLiteral("basedOnRevision")) ||
        !snapshot.value(QStringLiteral("stationProfileUuid")).isString()) {
        return fail(error,QStringLiteral("Invalid portable campaign"));
    }
    static const QSet<QString> allowed={QStringLiteral("format"),QStringLiteral("id"),QStringLiteral("title"),QStringLiteral("calls"),
        QStringLiteral("start"),QStringLiteral("end"),QStringLiteral("source"),QStringLiteral("verifiedAt"),QStringLiteral("bands"),
        QStringLiteral("modes"),QStringLiteral("stationProfileUuid"),QStringLiteral("archived"),QStringLiteral("watched"),
        QStringLiteral("watchGoalsOnly"),QStringLiteral("goals"),QStringLiteral("revision")};
    for (auto it=snapshot.constBegin();it!=snapshot.constEnd();++it)
        if (!allowed.contains(it.key())) return fail(error,QStringLiteral("Unsupported portable campaign field"));
    if (snapshot.value(QStringLiteral("goals")).isArray()) {
        for (const auto& value : snapshot.value(QStringLiteral("goals")).toArray()) {
            if (!value.isObject()) return fail(error,QStringLiteral("Invalid portable campaign goal"));
            const auto goal=value.toObject();
            for (auto it=goal.constBegin();it!=goal.constEnd();++it)
                if (it.key()!=QLatin1String("band") && it.key()!=QLatin1String("mode") && it.key()!=QLatin1String("target")) {
                    return fail(error,QStringLiteral("Unsupported portable campaign goal field"));
                }
        }
    }
    if (snapshot.value(QStringLiteral("stationProfileUuid")).toString().size()>128)
        return fail(error,QStringLiteral("Invalid campaign station profile"));
    QJsonObject local=snapshot;
    local.remove(QStringLiteral("stationProfileUuid"));
    local.insert(QStringLiteral("stationProfileId"),QStringLiteral("0"));
    if (!decode(QString::fromUtf8(QJsonDocument(local).toJson(QJsonDocument::Compact))))
        return fail(error,QStringLiteral("Invalid portable campaign"));
    if (error) error->clear(); return true;
}
std::optional<Campaign> readPortableSnapshot(const LogDatabase& db,const QJsonObject& snapshot,QString* error)
{
    if (!db.isOpen()) { fail(error,QStringLiteral("Log is not open")); return {}; }
    if (!validatePortableSnapshot(snapshot,error)) return {};
    const QString uuid=snapshot.value(QStringLiteral("stationProfileUuid")).toString();
    qint64 id=0;
    if (!uuid.isEmpty()) {
        for (const auto& profile : db.stationProfiles(false)) {
            if (profile.uuid==uuid) {
                if (id) { fail(error,QStringLiteral("Ambiguous campaign station profile")); return {}; }
                id=profile.id;
            }
        }
        if (!id) { fail(error,QStringLiteral("Campaign station profile unavailable")); return {}; }
    }
    QJsonObject local=snapshot;
    local.remove(QStringLiteral("stationProfileUuid"));
    local.insert(QStringLiteral("stationProfileId"),QString::number(id));
    const auto campaign=decode(QString::fromUtf8(QJsonDocument(local).toJson(QJsonDocument::Compact)));
    if (!campaign) { fail(error,QStringLiteral("Invalid portable campaign")); return {}; }
    if (error) error->clear();
    return campaign;
}
bool importTransferSnapshots(LogDatabase& db,const QJsonArray& snapshots,QStringList* kept,QString* error)
{
    if (!db.isOpen() || snapshots.size()>1000) return fail(error,QStringLiteral("Invalid campaign transfer"));
    QSet<QString> ids;
    QList<Campaign> campaigns;
    for (const auto& value:snapshots) {
        if (!value.isObject()) return fail(error,QStringLiteral("Invalid campaign transfer"));
        const auto campaign=readPortableSnapshot(db,value.toObject(),error);
        if (!campaign || ids.contains(campaign->id)) return fail(error,QStringLiteral("Invalid or duplicated campaign"));
        ids.insert(campaign->id); campaigns.append(*campaign);
    }
    QSqlQuery query(db.connection());
    if (!query.exec(QStringLiteral("SAVEPOINT transfer_campaigns"))) return fail(error,QStringLiteral("Cannot prepare campaign import"));
    bool ok=true;
    for (const auto& campaign:campaigns) {
        query.prepare(QStringLiteral("INSERT OR IGNORE INTO app_setting(key,value) VALUES(?,?)"));
        query.addBindValue(prefix+campaign.id);
        query.addBindValue(QString::fromUtf8(QJsonDocument(encode(campaign)).toJson(QJsonDocument::Compact)));
        if (!query.exec()) { ok=false; break; }
        if (query.numRowsAffected()==0 && kept) kept->append(prefix+campaign.id);
    }
    if (ok && query.exec(QStringLiteral("RELEASE transfer_campaigns"))) { if (error) error->clear(); return true; }
    query.exec(QStringLiteral("ROLLBACK TO transfer_campaigns")); query.exec(QStringLiteral("RELEASE transfer_campaigns"));
    return fail(error,QStringLiteral("Cannot import campaigns"));
}
bool installPortableSnapshot(LogDatabase& db,const QJsonObject& snapshot,const QString& account,QString* error)
{
    if (!db.isOpen() || account.isEmpty()) return fail(error,QStringLiteral("Log or account unavailable"));
    QSqlQuery begin(db.connection());
    if (!begin.exec(QStringLiteral("BEGIN IMMEDIATE"))) return fail(error,begin.lastError().text());
    bool committed=false;
    const auto rollback=qScopeGuard([&] { if (!committed) db.connection().rollback(); });
    const auto campaign=readPortableSnapshot(db,snapshot,error);
    if (!campaign) return false;
    const auto incoming=portableSnapshot(db,*campaign);
    if (!incoming) return fail(error,QStringLiteral("Invalid portable campaign"));
    const QString baseKey=cloudBaseKey(account,campaign->id);
    QSqlQuery insert(db.connection());
    insert.prepare(QStringLiteral("INSERT INTO app_setting(key,value) VALUES(?,?) ON CONFLICT(key) DO NOTHING"));
    insert.addBindValue(prefix+campaign->id);
    insert.addBindValue(QString::fromUtf8(QJsonDocument(encode(*campaign)).toJson(QJsonDocument::Compact)));
    if (!insert.exec()) return fail(error,insert.lastError().text());
    if (insert.numRowsAffected()!=1) {
        const auto existing=load(db,campaign->id);
        const auto current=existing ? portableSnapshot(db,*existing) : std::nullopt;
        if (!current) return fail(error,QStringLiteral("Campaign already exists; review the conflict"));
        if (*current!=*incoming) {
            QSqlQuery base(db.connection()); base.prepare(QStringLiteral("SELECT value FROM app_setting WHERE key=?")); base.addBindValue(baseKey);
            if (!base.exec() || !base.next()) return fail(error,QStringLiteral("Campaign already exists; review the conflict"));
            const auto previous=QJsonDocument::fromJson(base.value(0).toByteArray());
            if (previous.isObject() && previous.object()==*incoming && existing->revision>campaign->revision) {
                if (!db.connection().commit()) return fail(error,db.connection().lastError().text());
                committed=true;
                if (error) error->clear();
                return true;
            }
            if (!previous.isObject() || previous.object()!=*current || campaign->revision<=existing->revision)
                return fail(error,QStringLiteral("Campaign already exists; review the conflict"));
            auto old=encode(*existing); old.insert(QStringLiteral("supersededAt"),QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
            QSqlQuery history(db.connection()); history.prepare(QStringLiteral("INSERT INTO app_setting(key,value) VALUES(?,?)"));
            history.addBindValue(QStringLiteral("dx_campaign_revision.")+existing->id+QLatin1Char('.')+QString::number(existing->revision));
            history.addBindValue(QString::fromUtf8(QJsonDocument(old).toJson(QJsonDocument::Compact)));
            if (!history.exec()) return fail(error,history.lastError().text());
            QSqlQuery update(db.connection()); update.prepare(QStringLiteral("UPDATE app_setting SET value=? WHERE key=?"));
            update.addBindValue(QString::fromUtf8(QJsonDocument(encode(*campaign)).toJson(QJsonDocument::Compact))); update.addBindValue(prefix+campaign->id);
            if (!update.exec() || update.numRowsAffected()!=1) return fail(error,QStringLiteral("Campaign update failed"));
        }
    }
    QSqlQuery setBase(db.connection()); setBase.prepare(QStringLiteral("INSERT INTO app_setting(key,value) VALUES(?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value"));
    setBase.addBindValue(baseKey); setBase.addBindValue(QString::fromUtf8(QJsonDocument(*incoming).toJson(QJsonDocument::Compact)));
    if (!setBase.exec()) return fail(error,setBase.lastError().text());
    if (!db.connection().commit()) return fail(error,db.connection().lastError().text());
    committed=true; if (error) error->clear(); return true;
}
bool resolvePortableConflict(LogDatabase& db, const QJsonObject& expectedLocal, const QJsonObject& verifiedRemote,
                             const QString& account, bool keepLocal, QString* error)
{
    if (!db.isOpen() || account.isEmpty()) return fail(error, QStringLiteral("Log or account unavailable"));
    QSqlQuery begin(db.connection());
    if (!begin.exec(QStringLiteral("BEGIN IMMEDIATE"))) return fail(error, begin.lastError().text());
    bool committed = false;
    const auto rollback = qScopeGuard([&] { if (!committed) db.connection().rollback(); });
    const auto remote = readPortableSnapshot(db, verifiedRemote, error);
    if (!remote) return false;
    const auto local = load(db, remote->id, error);
    const auto current = local ? portableSnapshot(db, *local, error) : std::nullopt;
    if (!current || *current != expectedLocal || local->id != remote->id)
        return fail(error, QStringLiteral("Campaign changed; review again"));
    const int highest = qMax(local->revision, remote->revision);
    if (highest == std::numeric_limits<int>::max()) return fail(error, QStringLiteral("Campaign revision exhausted"));
    Campaign chosen = keepLocal ? *local : *remote;
    chosen.revision = highest + 1;
    chosen.basedOnRevision = 0;
    auto previous = encode(*local);
    previous.insert(QStringLiteral("supersededAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    QSqlQuery history(db.connection());
    history.prepare(QStringLiteral("INSERT INTO app_setting(key,value) VALUES(?,?)"));
    history.addBindValue(QStringLiteral("dx_campaign_revision.") + local->id + QLatin1Char('.') + QString::number(local->revision));
    history.addBindValue(QString::fromUtf8(QJsonDocument(previous).toJson(QJsonDocument::Compact)));
    if (!history.exec()) return fail(error, history.lastError().text());
    QSqlQuery remoteHistory(db.connection());
    remoteHistory.prepare(QStringLiteral("INSERT INTO app_setting(key,value) VALUES(?,?)"));
    remoteHistory.addBindValue(QStringLiteral("dx_campaign_conflict_remote.") + local->id + QLatin1Char('.') + QString::number(chosen.revision));
    remoteHistory.addBindValue(QString::fromUtf8(QJsonDocument(verifiedRemote).toJson(QJsonDocument::Compact)));
    if (!remoteHistory.exec()) return fail(error, remoteHistory.lastError().text());
    QSqlQuery update(db.connection());
    update.prepare(QStringLiteral("UPDATE app_setting SET value=? WHERE key=?"));
    update.addBindValue(QString::fromUtf8(QJsonDocument(encode(chosen)).toJson(QJsonDocument::Compact)));
    update.addBindValue(prefix + local->id);
    if (!update.exec() || update.numRowsAffected()!=1) return fail(error, QStringLiteral("Campaign update failed"));
    QSqlQuery base(db.connection());
    base.prepare(QStringLiteral("INSERT INTO app_setting(key,value) VALUES(?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value"));
    base.addBindValue(cloudBaseKey(account, local->id));
    base.addBindValue(QString::fromUtf8(QJsonDocument(verifiedRemote).toJson(QJsonDocument::Compact)));
    if (!base.exec()) return fail(error, base.lastError().text());
    if (!db.connection().commit()) return fail(error, db.connection().lastError().text());
    committed = true;
    if (error) error->clear();
    return true;
}
bool save(LogDatabase& db,Campaign& c,QString* error,const std::optional<QString>& expectedProfileUuid,int basedOnRevision)
{
    if(!db.isOpen()) return fail(error,QStringLiteral("Log is not open"));
    if(!valid(c,error)) return false;
    const bool creating=c.id.isEmpty(); Campaign next=c;
    if (basedOnRevision<0 || (basedOnRevision>0 && (creating || basedOnRevision>=c.revision)))
        return fail(error,QStringLiteral("Invalid historical draft revision"));
    next.basedOnRevision=basedOnRevision;
    if(creating) { next.id=QUuid::createUuid().toString(QUuid::WithoutBraces); next.revision=1; }
    else if(c.revision<1 || c.revision==std::numeric_limits<int>::max()) return fail(error,QStringLiteral("Campaign revision invalid"));
    QSqlQuery begin(db.connection());
    if (!begin.exec(QStringLiteral("BEGIN IMMEDIATE"))) return fail(error,begin.lastError().text());
    bool committed=false;
    const auto rollback=qScopeGuard([&] { if (!committed) db.connection().rollback(); });
    if (c.stationProfileId==0) {
        if (expectedProfileUuid && !expectedProfileUuid->isEmpty()) return fail(error,QStringLiteral("Station profile changed; review the campaign again"));
    } else {
            QSqlQuery profile(db.connection());
            profile.prepare(expectedProfileUuid ? QStringLiteral("SELECT 1 FROM station_profile WHERE id=? AND uuid=? AND deleted=0")
                                                : QStringLiteral("SELECT 1 FROM station_profile WHERE id=? AND deleted=0"));
            profile.addBindValue(c.stationProfileId);
            if (expectedProfileUuid) profile.addBindValue(*expectedProfileUuid);
            if ((expectedProfileUuid && expectedProfileUuid->isEmpty()) || !profile.exec() || !profile.next())
                return fail(error,QStringLiteral("Station profile changed; review the campaign again"));
    }
    QSqlQuery query(db.connection());
    if(creating) {
        query.prepare(QStringLiteral("INSERT INTO app_setting(key,value) VALUES(?,?)"));
        query.addBindValue(prefix+next.id); query.addBindValue(QString::fromUtf8(QJsonDocument(encode(next)).toJson(QJsonDocument::Compact)));
    } else {
        QSqlQuery get(db.connection()); get.prepare(QStringLiteral("SELECT value FROM app_setting WHERE key=?")); get.addBindValue(prefix+c.id);
        if(!get.exec() || !get.next()) return fail(error,QStringLiteral("Campaign unavailable"));
        const QString old=get.value(0).toString(); const auto existing=decode(old);
        if(!existing || existing->revision!=c.revision) return fail(error,QStringLiteral("Campaign changed; reload before saving"));
        if (basedOnRevision>0) {
            QSqlQuery source(db.connection());
            source.prepare(QStringLiteral("SELECT value FROM app_setting WHERE key=?"));
            source.addBindValue(QStringLiteral("dx_campaign_revision.")+c.id+QLatin1Char('.')+QString::number(basedOnRevision));
            if (!source.exec() || !source.next()) return fail(error,QStringLiteral("Historical draft revision unavailable"));
            const auto historical=decode(source.value(0).toString());
            if (!historical || historical->id!=c.id || historical->revision!=basedOnRevision)
                return fail(error,QStringLiteral("Historical draft revision unavailable"));
        }
        QSqlQuery history(db.connection());
        history.prepare(QStringLiteral("INSERT INTO app_setting(key,value) VALUES(?,?)"));
        history.addBindValue(QStringLiteral("dx_campaign_revision.")+c.id+QLatin1Char('.')+QString::number(c.revision));
        auto snapshot=QJsonDocument::fromJson(old.toUtf8()).object();
        snapshot.insert(QStringLiteral("supersededAt"),QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
        history.addBindValue(QString::fromUtf8(QJsonDocument(snapshot).toJson(QJsonDocument::Compact)));
        if (!history.exec()) return fail(error,history.lastError().text());
        ++next.revision;
        query.prepare(QStringLiteral("UPDATE app_setting SET value=? WHERE key=? AND value=?"));
        query.addBindValue(QString::fromUtf8(QJsonDocument(encode(next)).toJson(QJsonDocument::Compact))); query.addBindValue(prefix+c.id); query.addBindValue(old);
    }
    if(!query.exec()) return fail(error,query.lastError().text());
    if(query.numRowsAffected()!=1) return fail(error,QStringLiteral("Campaign changed; reload before saving"));
    if (!db.connection().commit()) return fail(error,db.connection().lastError().text());
    committed=true;
    c=next; if(error) error->clear(); return true;
}
std::optional<Campaign> load(const LogDatabase& db,const QString& id,QString* error)
{
    if(!db.isOpen()) { fail(error,QStringLiteral("Log is not open")); return {}; }
    QSqlQuery q(db.connection()); q.prepare(QStringLiteral("SELECT value FROM app_setting WHERE key=?")); q.addBindValue(prefix+id);
    if(!q.exec()) { fail(error,q.lastError().text()); return {}; }
    if(!q.next()) { fail(error,QStringLiteral("Campaign unavailable")); return {}; }
    auto c=decode(q.value(0).toString()); if(!c || c->id!=id) { fail(error,QStringLiteral("Invalid campaign data")); return {}; }
    if(error) error->clear(); return c;
}
QList<Campaign> history(const LogDatabase& db,const QString& id,int beforeRevision,int limit,QString* error)
{
    QList<Campaign> out;
    if (beforeRevision<1 || limit<1 || limit>101) { fail(error,QStringLiteral("Invalid history page")); return out; }
    QString loadError;
    if (!load(db,id,&loadError)) { fail(error,loadError); return out; }
    const QString keyPrefix=QStringLiteral("dx_campaign_revision.")+id+QLatin1Char('.');
    QSqlQuery q(db.connection());
    q.prepare(QStringLiteral("SELECT key,value FROM app_setting WHERE substr(key,1,?)=? AND CAST(substr(key,?) AS INTEGER)<? ORDER BY CAST(substr(key,?) AS INTEGER) DESC LIMIT ?"));
    q.addBindValue(keyPrefix.size()); q.addBindValue(keyPrefix); q.addBindValue(keyPrefix.size()+1);
    q.addBindValue(beforeRevision); q.addBindValue(keyPrefix.size()+1); q.addBindValue(limit);
    if (!q.exec()) { fail(error,q.lastError().text()); return {}; }
    while (q.next()) {
        const auto row=decode(q.value(1).toString());
        if (!row || row->id!=id || q.value(0).toString()!=keyPrefix+QString::number(row->revision) || row->revision>=beforeRevision) {
            fail(error,QStringLiteral("Invalid campaign history")); return {};
        }
        out << *row;
    }
    if (q.lastError().isValid()) { fail(error,q.lastError().text()); return {}; }
    if (error) error->clear(); return out;
}
QList<Campaign> list(const LogDatabase& db,QString* error,int* invalidCount)
{
    if (invalidCount) *invalidCount=0;
    QList<Campaign> out; if(!db.isOpen()) { fail(error,QStringLiteral("Log is not open")); return out; }
    QSqlQuery q(db.connection()); q.prepare(QStringLiteral("SELECT key,value FROM app_setting WHERE substr(key,1,?)=? ORDER BY key"));
    q.addBindValue(prefix.size()); q.addBindValue(prefix); if(!q.exec()) { fail(error,q.lastError().text()); return out; }
    while(q.next()) { auto c=decode(q.value(1).toString()); if(!c || prefix+c->id!=q.value(0).toString()) {
        if (!invalidCount) { fail(error,QStringLiteral("Invalid campaign data")); return {}; }
        ++*invalidCount; continue;
    } out << *c; }
    if(q.lastError().isValid()) { fail(error,q.lastError().text()); return {}; } if(error) error->clear(); return out;
}
QVariantList pendingPortableDocuments(const LogDatabase& db,const QString& account,QString* error)
{
    if (!db.isOpen() || account.isEmpty()) { fail(error,QStringLiteral("Log or account unavailable")); return {}; }
    QString listError; const auto campaigns=list(db,&listError);
    if (!listError.isEmpty()) { fail(error,listError); return {}; }
    QVariantList out;
    for (const auto& campaign : campaigns) {
        const auto current=portableSnapshot(db,campaign,error); if (!current) return {};
        QSqlQuery q(db.connection()); q.prepare(QStringLiteral("SELECT value FROM app_setting WHERE key=?")); q.addBindValue(cloudBaseKey(account,campaign.id));
        if (!q.exec()) { fail(error,q.lastError().text()); return {}; }
        int baseRevision=0; QVariantMap baseSnapshot;
        if (q.next()) {
            const auto base=QJsonDocument::fromJson(q.value(0).toByteArray());
            if (!base.isObject() || base.object().value(QStringLiteral("id")).toString()!=campaign.id ||
                base.object().value(QStringLiteral("revision")).toInt()<1) { fail(error,QStringLiteral("Invalid campaign cloud base")); return {}; }
            if (base.object()==*current) continue;
            baseRevision=base.object().value(QStringLiteral("revision")).toInt();
            baseSnapshot=base.object().toVariantMap();
            if (campaign.revision<=baseRevision) { fail(error,QStringLiteral("Campaign revision conflicts with cloud base")); return {}; }
        }
        out << QVariantMap{{QStringLiteral("kind"),QStringLiteral("campaign")},{QStringLiteral("key"),campaign.id},
            {QStringLiteral("revision"),campaign.revision},{QStringLiteral("baseRevision"),baseRevision},{QStringLiteral("data"),current->toVariantMap()},
            {QStringLiteral("_localBase"),baseSnapshot}};
        if (out.size()>=100) break;
    }
    if (error) error->clear(); return out;
}
bool acknowledgePortableDocument(LogDatabase& db,const QVariantMap& sent,const QString& account,QString* error)
{
    if (!db.isOpen() || account.isEmpty() || sent.value(QStringLiteral("kind")).toString()!=QLatin1String("campaign"))
        return fail(error,QStringLiteral("Invalid campaign acknowledgement"));
    QSqlQuery begin(db.connection()); if (!begin.exec(QStringLiteral("BEGIN IMMEDIATE"))) return fail(error,begin.lastError().text());
    bool committed=false; const auto rollback=qScopeGuard([&] { if (!committed) db.connection().rollback(); });
    const auto data=QJsonObject::fromVariantMap(sent.value(QStringLiteral("data")).toMap());
    const auto campaign=readPortableSnapshot(db,data,error); if (!campaign) return false;
    bool ok=false; const int baseRevision=sent.value(QStringLiteral("baseRevision")).toInt(&ok);
    if (!ok || baseRevision<0 || campaign->id!=sent.value(QStringLiteral("key")).toString() ||
        campaign->revision!=sent.value(QStringLiteral("revision")).toInt() || campaign->revision<=baseRevision)
        return fail(error,QStringLiteral("Invalid campaign acknowledgement"));
    const auto local=load(db,campaign->id);
    if (!local || local->revision<campaign->revision) return fail(error,QStringLiteral("Campaign changed; review acknowledgement"));
    const QString key=cloudBaseKey(account,campaign->id); QSqlQuery q(db.connection());
    q.prepare(QStringLiteral("SELECT value FROM app_setting WHERE key=?")); q.addBindValue(key);
    if (!q.exec()) return fail(error,q.lastError().text());
    if (q.next()) {
        const auto previous=QJsonDocument::fromJson(q.value(0).toByteArray());
        const auto expected=QJsonObject::fromVariantMap(sent.value(QStringLiteral("_localBase")).toMap());
        if (!previous.isObject() || (previous.object()!=data && previous.object()!=expected))
            return fail(error,QStringLiteral("Campaign cloud base changed; sync again"));
    } else if (baseRevision!=0) return fail(error,QStringLiteral("Campaign cloud base changed; sync again"));
    q.prepare(QStringLiteral("INSERT INTO app_setting(key,value) VALUES(?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value"));
    q.addBindValue(key); q.addBindValue(QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact)));
    if (!q.exec() || !db.connection().commit()) return fail(error,QStringLiteral("Cannot save campaign acknowledgement"));
    committed=true; if (error) error->clear(); return true;
}
QList<Cell> matrix(const LogDatabase& db,const Campaign& c,QString* error)
{
    QList<Cell> out; if(!db.isOpen()) { fail(error,QStringLiteral("Log is not open")); return out; }
    if(!valid(c,error)) return out;
    for(const QString& band:c.bands) for(const QString& mode:c.modes) {
        Cell cell{band,mode,0,0,{},false};
        for (const Goal& goal : c.goals) if (goal.band==band && goal.mode==mode) { cell.target=goal.target; break; }
        out << cell;
    }
    QStringList placeholders; for(int i=0;i<c.calls.size();++i) placeholders << QStringLiteral("?");
    const QString sql=QStringLiteral("SELECT band,mode,IFNULL(submode,''),qso_datetime_on,EXISTS(SELECT 1 FROM qsl_status s WHERE s.qso_id=qso.id AND s.service IN ('lotw','card') AND s.rcvd='Y') FROM qso WHERE deleted=0 AND call IN (%1) AND qso_datetime_on>=? AND qso_datetime_on<? AND (?=0 OR station_profile_id=?)").arg(placeholders.join(','));
    QSqlQuery q(db.connection()); q.prepare(sql); for(const auto& call:c.calls) q.addBindValue(call);
    q.addBindValue(lowerDateBound(c.start)); q.addBindValue(upperDateBound(c.end));
    q.addBindValue(c.stationProfileId); q.addBindValue(c.stationProfileId);
    if(!q.exec()) { fail(error,q.lastError().text()); return {}; }
    while(q.next()) {
        const QString band=q.value(0).toString().toLower();
        const QString rawMode=(q.value(2).toString().isEmpty()?q.value(1).toString():q.value(2).toString()).trimmed().toUpper();
        const QString mode=campaignMode(rawMode);
        const QDateTime time=logtime::fromStoredQso(q.value(3).toString()); if(!time.isValid()) continue;
        const QDate day=time.toUTC().date(); if(day<c.start || day>c.end) continue;
        for(Cell& cell:out) if(!mode.isEmpty() && cell.band==band &&
            (c.modes.contains(rawMode) ? cell.mode==rawMode : campaignMode(cell.mode)==mode)) { ++cell.worked; if(q.value(4).toBool()) ++cell.confirmed; break; }
    }
    if(q.lastError().isValid()) { fail(error,q.lastError().text()); return {}; }
    for (Cell& cell : out) cell.needed=(cell.target==QLatin1String("worked") && cell.worked==0) ||
        (cell.target==QLatin1String("confirmed") && cell.confirmed==0);
    if(error) error->clear(); return out;
}
QString matrixMode(const Campaign& c,const QString& reportedMode)
{
    const QString raw=reportedMode.trimmed().toUpper();
    if (c.modes.contains(raw)) return raw;
    const QString normal=campaignMode(raw);
    if (normal.isEmpty()) return {};
    for (const QString& mode : c.modes) if (campaignMode(mode)==normal) return mode;
    return {};
}
bool watchGoalNeeded(const Campaign& c,const QList<Cell>& cells,const EnrichedSpot& spot)
{
    const QString band=spot.spot.band.trimmed().toLower();
    const QString mode=matrixMode(c,spot.spot.mode);
    for (const Cell& cell : cells) if (cell.band==band && cell.mode==mode) return !cell.target.isEmpty() && cell.needed;
    return false;
}
std::optional<bool> goalNeeded(const LogDatabase& db,const Campaign& c,const EnrichedSpot& spot,QString* error)
{
    if (!db.isOpen()) { fail(error,QStringLiteral("Log is not open")); return {}; }
    if (!valid(c,error)) return {};
    const QString band=spot.spot.band.trimmed().toLower(), mode=matrixMode(c,spot.spot.mode);
    QString target;
    for (const Goal& goal : c.goals) if (goal.band==band && goal.mode==mode) { target=goal.target; break; }
    if (target.isEmpty() || !c.bands.contains(band) || mode.isEmpty()) { if (error) error->clear(); return false; }
    QStringList placeholders; for (int i=0;i<c.calls.size();++i) placeholders << QStringLiteral("?");
    QString sql=QStringLiteral("SELECT band,mode,IFNULL(submode,''),qso_datetime_on FROM qso WHERE deleted=0 AND call IN (%1) AND qso_datetime_on>=? AND qso_datetime_on<? AND (?=0 OR station_profile_id=?)").arg(placeholders.join(','));
    if (target==QLatin1String("confirmed")) sql+=QStringLiteral(" AND EXISTS(SELECT 1 FROM qsl_status s WHERE s.qso_id=qso.id AND s.service IN ('lotw','card') AND s.rcvd='Y')");
    QSqlQuery q(db.connection()); q.prepare(sql); for (const auto& call : c.calls) q.addBindValue(call);
    q.addBindValue(lowerDateBound(c.start)); q.addBindValue(upperDateBound(c.end));
    q.addBindValue(c.stationProfileId); q.addBindValue(c.stationProfileId);
    if (!q.exec()) { fail(error,q.lastError().text()); return {}; }
    while (q.next()) {
        if (q.value(0).toString().toLower()!=band) continue;
        const QString raw=(q.value(2).toString().isEmpty()?q.value(1).toString():q.value(2).toString()).trimmed().toUpper();
        const QDateTime at=logtime::fromStoredQso(q.value(3).toString());
        if (at.isValid() && at.date()>=c.start && at.date()<=c.end && matrixMode(c,raw)==mode) {
            if (error) error->clear(); return false;
        }
    }
    if (q.lastError().isValid()) { fail(error,q.lastError().text()); return {}; }
    if (error) error->clear(); return true;
}
QList<EnrichedSpot> freshSpots(const Campaign& c,const QList<EnrichedSpot>& visible,
                               const QDateTime& now,int maxAgeMinutes)
{
    QList<EnrichedSpot> out;
    if (c.archived || !valid(c,nullptr) || !now.isValid() || now.timeSpec()==Qt::LocalTime || maxAgeMinutes<1 || maxAgeMinutes>60) return out;
    const QDateTime current=now.toUTC();
    for (const EnrichedSpot& e : visible) {
        const Spot& spot=e.spot;
        if (!spot.time.isValid() || spot.time.timeSpec()==Qt::LocalTime) continue;
        const QDateTime at=spot.time.toUTC(); const qint64 age=at.msecsTo(current);
        if (age<0 || age>qint64(maxAgeMinutes)*60000 || at.date()<c.start || at.date()>c.end) continue;
        if (!c.calls.contains(spot.dxCall.trimmed(),Qt::CaseInsensitive) || !c.bands.contains(spot.band.trimmed(),Qt::CaseInsensitive) || spot.mode.trimmed().isEmpty()) continue;
        const QString key=campaignMode(spot.mode); if (key.isEmpty() || key==QLatin1String("DIGI") || key==QLatin1String("DATA")) continue; bool modeMatches=false;
        for (const QString& mode : c.modes) if (campaignMode(mode)==key) { modeMatches=true; break; }
        if (modeMatches) out << e;
    }
    return out;
}
bool watchSnapshotCurrent(const LogDatabase& db, quint64 generation, qint64 dataVersion)
{
    return dataVersion >= 0 && db.isOpen() && db.openGeneration() == generation &&
           db.fileIdentityMatchesOpen() && db.dataVersion() == dataVersion;
}
bool watchMatches(const Campaign& c,const EnrichedSpot& spot,const QDateTime& now,qint64 activeProfileId)
{
    if (!c.watched || c.archived || !now.isValid() || now.timeSpec()==Qt::LocalTime ||
        now.toUTC().date()<c.start || now.toUTC().date()>c.end ||
        (c.stationProfileId>0 && c.stationProfileId!=activeProfileId)) return false;
    return !freshSpots(c,{spot},now,30).isEmpty();
}
}
