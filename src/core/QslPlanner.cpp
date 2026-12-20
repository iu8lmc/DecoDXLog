#include "core/QslPlanner.h"
#include <QCoreApplication>
#include <QSqlQuery>
#include <QSqlError>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <algorithm>
#include <queue>
#include <utility>

namespace decolog::core::qslplanner {
namespace {
bool validGoalSelection(int profileId, const QStringList& goals)
{
    if (profileId < 0 || goals.size() > 128) return false;
    QSet<QString> seen;
    for (const auto& id : goals) {
        if (id.isEmpty() || id.size() > 256 || seen.contains(id)) return false;
        seen.insert(id);
    }
    return true;
}
QString goalSelectionKey(int profileId)
{
    return QStringLiteral("qslplanner.goals.v1.profile.%1").arg(profileId);
}
}
static std::optional<QStringList> loadGoalSelectionAtKey(const LogDatabase& db, int profileId, const QString& key, QString* error)
{
    if (error) error->clear();
    if (!db.isOpen() || !db.fileIdentityMatchesOpen() || profileId < 0) {
        if (error) *error = QStringLiteral("Log unavailable or profile invalid"); return {};
    }
    QSqlQuery q(db.connection()); q.prepare(QStringLiteral("SELECT value FROM app_setting WHERE key=?"));
    q.addBindValue(key);
    if (!q.exec()) { if (error) *error=q.lastError().text(); return {}; }
    if (!q.next()) { if (error && q.lastError().isValid()) *error=q.lastError().text(); return {}; }
    QJsonParseError parse; const auto doc=QJsonDocument::fromJson(q.value(0).toString().toUtf8(),&parse);
    if (parse.error!=QJsonParseError::NoError || !doc.isArray()) { if (error) *error=QStringLiteral("Invalid saved QSL goals"); return {}; }
    QStringList goals; for (const auto& value:doc.array()) {
        if (!value.isString()) { if (error) *error=QStringLiteral("Invalid saved QSL goals"); return {}; }
        goals << value.toString();
    }
    if (!validGoalSelection(profileId,goals)) { if (error) *error=QStringLiteral("Invalid saved QSL goals"); return {}; }
    return goals;
}
static bool saveGoalSelectionAtKey(LogDatabase& db, int profileId, const QString& key, const QStringList& goals, QString* error)
{
    if (error) error->clear();
    if (!db.isOpen() || !db.fileIdentityMatchesOpen() || !validGoalSelection(profileId,goals)) {
        if (error) *error=QStringLiteral("Log unavailable or QSL goals invalid"); return false;
    }
    const auto json=QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(goals)).toJson(QJsonDocument::Compact));
    QSqlQuery q(db.connection()); q.prepare(QStringLiteral("INSERT INTO app_setting(key,value) VALUES(?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value"));
    q.addBindValue(key); q.addBindValue(json);
    if (!q.exec()) { if (error) *error=q.lastError().text(); return false; }
    return true;
}
PendingDetail pendingSince(const QslState& state,QDate today)
{
    PendingDetail out; out.service=state.service; out.rawDate=state.sentDate.trimmed();
    if (out.rawDate.isEmpty()) { out.dateStatus=QStringLiteral("missing"); return out; }
    const QDate date=QDate::fromString(out.rawDate,QStringLiteral("yyyyMMdd"));
    if (!today.isValid() || !date.isValid() || date.toString(QStringLiteral("yyyyMMdd"))!=out.rawDate) { out.dateStatus=QStringLiteral("invalid"); return out; }
    out.date=date.toString(Qt::ISODate);
    if (date>today) { out.dateStatus=QStringLiteral("future"); return out; }
    out.dateStatus=QStringLiteral("valid"); out.days=int(date.daysTo(today)); return out;
}
std::optional<QStringList> loadGoalSelection(const LogDatabase& db, int profileId, QString* error)
{
    return loadGoalSelectionAtKey(db,profileId,goalSelectionKey(profileId),error);
}
bool saveGoalSelection(LogDatabase& db, int profileId, const QStringList& goals, QString* error)
{
    return saveGoalSelectionAtKey(db,profileId,goalSelectionKey(profileId),goals,error);
}
static QString accountGoalKey(int profileId, const QString& account)
{
    const auto digest=QCryptographicHash::hash(account.toUtf8(),QCryptographicHash::Sha256).toHex();
    return QStringLiteral("qslplanner.goals.v2.profile.%1.account.%2").arg(profileId).arg(QString::fromLatin1(digest));
}
bool normalizeTransferSelections(const QJsonValue& input,QJsonArray* output,QString* error)
{
    if (!output) return false;
    *output={};
    if (input.isUndefined() || input.isNull()) return true;
    if (!input.isArray() || input.toArray().size()>10000) { if (error) *error=QStringLiteral("Invalid QSL selections"); return false; }
    static const QRegularExpression digest(QStringLiteral("\\A[0-9a-f]{64}\\z"));
    QSet<QPair<QString,QString>> seen;
    for (const auto& value:input.toArray()) {
        const auto row=value.toObject();
        if (!value.isObject() || !row.value("profileUuid").isString() || !row.value("accountKey").isString() || !row.value("goals").isArray()) {
            if (error) *error=QStringLiteral("Invalid QSL selection"); return false;
        }
        const QString uuid=row.value("profileUuid").toString(), account=row.value("accountKey").toString();
        QStringList goals;
        for (const auto& goal:row.value("goals").toArray()) {
            if (!goal.isString()) { if (error) *error=QStringLiteral("Invalid QSL selection"); return false; }
            goals << goal.toString();
        }
        const QPair<QString,QString> key{uuid,account};
        if (uuid.size()>128 || (!account.isEmpty() && !digest.match(account).hasMatch())
            || !validGoalSelection(0,goals) || seen.contains(key)) {
            if (error) *error=QStringLiteral("Invalid or duplicated QSL selection"); return false;
        }
        seen.insert(key);
        output->append(QJsonObject{{"profileUuid",uuid},{"accountKey",account},{"goals",QJsonArray::fromStringList(goals)}});
    }
    if (error) error->clear(); return true;
}
bool exportTransferSelections(const LogDatabase& db,QJsonArray* output,QString* error)
{
    if (!db.isOpen() || !db.fileIdentityMatchesOpen()) { if (error) *error=QStringLiteral("Log unavailable"); return false; }
    static const QRegularExpression keyPattern(QStringLiteral("\\Aqslplanner\\.goals\\.(?:v1\\.profile\\.(0|[1-9][0-9]*)|v2\\.profile\\.(0|[1-9][0-9]*)\\.account\\.([0-9a-f]{64}))\\z"));
    const QString prefix=QStringLiteral("qslplanner.goals."); QSqlQuery query(db.connection());
    query.prepare(QStringLiteral("SELECT key,value FROM app_setting WHERE substr(key,1,?)=? ORDER BY key LIMIT 10001"));
    query.addBindValue(prefix.size()); query.addBindValue(prefix);
    if (!query.exec()) { if (error) *error=QStringLiteral("Cannot read QSL selections"); return false; }
    QJsonArray rows;
    while (query.next()) {
        if (rows.size()>=10000) { if (error) *error=QStringLiteral("Too many QSL selections"); return false; }
        const auto match=keyPattern.match(query.value(0).toString());
        bool ok=false; const int id=(match.captured(1).isEmpty()?match.captured(2):match.captured(1)).toInt(&ok);
        if (!match.hasMatch() || !ok) { if (error) *error=QStringLiteral("Invalid QSL selection key"); return false; }
        QString uuid;
        if (id) {
            const auto profile=db.stationProfile(id);
            if (!profile || profile->deleted || profile->uuid.isEmpty()) { if (error) *error=QStringLiteral("QSL selection station profile unavailable"); return false; }
            uuid=profile->uuid;
        }
        const auto doc=QJsonDocument::fromJson(query.value(1).toString().toUtf8());
        if (!doc.isArray()) { if (error) *error=QStringLiteral("Invalid QSL selection"); return false; }
        rows.append(QJsonObject{{"profileUuid",uuid},{"accountKey",match.captured(3)},{"goals",doc.array()}});
    }
    if (query.lastError().isValid()) { if (error) *error=QStringLiteral("Cannot read QSL selections"); return false; }
    return normalizeTransferSelections(rows,output,error);
}
bool importTransferSelections(LogDatabase& db,const QJsonArray& input,QStringList* kept,QString* error)
{
    QJsonArray rows;
    if (!db.isOpen() || !db.fileIdentityMatchesOpen() || !normalizeTransferSelections(input,&rows,error)) return false;
    QHash<QString,int> profiles;
    for (const auto& profile:db.stationProfiles(false)) profiles.insert(profile.uuid,int(profile.id));
    QSqlQuery query(db.connection());
    if (!query.exec(QStringLiteral("SAVEPOINT transfer_qsl_goals"))) { if (error) *error=QStringLiteral("Cannot prepare QSL selections"); return false; }
    bool ok=true; QString detail;
    for (const auto& value:rows) {
        const auto row=value.toObject(); const QString uuid=row.value("profileUuid").toString();
        if (!uuid.isEmpty() && !profiles.contains(uuid)) { ok=false; detail=QStringLiteral("QSL selection station profile unavailable"); break; }
        const int id=uuid.isEmpty()?0:profiles.value(uuid); const QString account=row.value("accountKey").toString();
        const QString key=account.isEmpty()?goalSelectionKey(id):QStringLiteral("qslplanner.goals.v2.profile.%1.account.%2").arg(id).arg(account);
        query.prepare(QStringLiteral("INSERT OR IGNORE INTO app_setting(key,value) VALUES(?,?)"));
        query.addBindValue(key); query.addBindValue(QString::fromUtf8(QJsonDocument(row.value("goals").toArray()).toJson(QJsonDocument::Compact)));
        if (!query.exec()) { ok=false; break; }
        if (query.numRowsAffected()==0 && kept) kept->append(key);
    }
    if (ok && query.exec(QStringLiteral("RELEASE transfer_qsl_goals"))) { if (error) error->clear(); return true; }
    query.exec(QStringLiteral("ROLLBACK TO transfer_qsl_goals")); query.exec(QStringLiteral("RELEASE transfer_qsl_goals"));
    if (error) *error=detail.isEmpty()?QStringLiteral("Cannot import QSL selections"):detail; return false;
}
std::optional<QStringList> loadGoalSelectionForAccount(const LogDatabase& db, int profileId, const QString& account, QString* error)
{
    if (account.isEmpty()) return loadGoalSelection(db,profileId,error);
    if (account.size()>256 || account!=account.trimmed()) { if (error) *error=QStringLiteral("Invalid award account"); return {}; }
    QString localError; auto result=loadGoalSelectionAtKey(db,profileId,accountGoalKey(profileId,account),&localError);
    if (!localError.isEmpty()) { if (error) *error=localError; return {}; }
    if (result) { if (error) error->clear(); return result; }
    return loadGoalSelection(db,profileId,error);
}
bool saveGoalSelectionForAccount(LogDatabase& db, int profileId, const QString& account, const QStringList& goals, QString* error)
{
    if (account.isEmpty()) return saveGoalSelection(db,profileId,goals,error);
    if (account.size()>256 || account!=account.trimmed()) { if (error) *error=QStringLiteral("Invalid award account"); return false; }
    return saveGoalSelectionAtKey(db,profileId,accountGoalKey(profileId,account),goals,error);
}
QString goalSelectionToken(const LogDatabase& db, int profileId, const QString& account, QString* error)
{
    if (error) error->clear();
    if (!db.isOpen() || !db.fileIdentityMatchesOpen() || profileId<0 || account.size()>256 || account!=account.trimmed()) {
        if (error) *error=QStringLiteral("Log unavailable or award account invalid"); return {};
    }
    QStringList keys{goalSelectionKey(profileId)};
    if (!account.isEmpty()) keys << accountGoalKey(profileId,account);
    QJsonArray state{db.identity(),QString::number(db.openGeneration()),QString::number(profileId),account};
    for (const QString& key : keys) {
        QSqlQuery q(db.connection()); q.prepare(QStringLiteral("SELECT value FROM app_setting WHERE key=?")); q.addBindValue(key);
        if (!q.exec()) { if (error) *error=q.lastError().text(); return {}; }
        if (q.next()) state.append(QJsonArray{key,true,q.value(0).toString()});
        else { if (q.lastError().isValid()) { if (error) *error=q.lastError().text(); return {}; } state.append(QJsonArray{key,false}); }
    }
    return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(state).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());
}
bool saveGoalSelectionGuarded(LogDatabase& db, int profileId, const QString& account, const QStringList& goals,
                              const QString& expectedToken, QString* error)
{
    const auto fail=[&](const QString& text) { if (error) *error=text; return false; };
    if (expectedToken.isEmpty() || !validGoalSelection(profileId,goals)) return fail(QStringLiteral("The saved QSL goals changed; reload them before saving."));
    QSqlDatabase sql=db.connection(); QSqlQuery q(sql);
    if (!q.exec(QStringLiteral("BEGIN IMMEDIATE"))) return fail(q.lastError().text());
    QString detail; const QString current=goalSelectionToken(db,profileId,account,&detail);
    if (current.isEmpty() || current!=expectedToken) { sql.rollback(); return fail(detail.isEmpty() ? QStringLiteral("The saved QSL goals changed; reload them before saving.") : detail); }
    if (!saveGoalSelectionForAccount(db,profileId,account,goals,&detail) || !db.fileIdentityMatchesOpen()) {
        sql.rollback(); return fail(detail.isEmpty() ? QStringLiteral("The log changed; reload QSL goals.") : detail);
    }
    if (!sql.commit()) { const QString message=sql.lastError().text(); sql.rollback(); return fail(message); }
    if (error) error->clear(); return true;
}
int Benefit::alternativeCount(qint64 self, bool pendingOnly) const
{
    if (!group) return 0;
    const auto& ids=pendingOnly ? group->pendingIds : group->ids;
    return int(ids.size()) - (std::binary_search(ids.cbegin(),ids.cend(),self) ? 1 : 0);
}
QList<qint64> Benefit::alternativePage(qint64 self, int offset, int limit, bool pendingOnly) const
{
    QList<qint64> out; if (!group || limit<=0) return out;
    const auto& ids=pendingOnly ? group->pendingIds : group->ids;
    offset=qMax(0,offset); limit=qMin(limit,100);
    const auto selfIt=std::lower_bound(ids.cbegin(),ids.cend(),self);
    const qsizetype selfIndex=selfIt!=ids.cend() && *selfIt==self ? selfIt-ids.cbegin() : -1;
    qsizetype index=offset;
    if (selfIndex>=0 && index>=selfIndex) ++index;
    while (index<ids.size() && out.size()<limit) {
        if (index!=selfIndex) out.append(ids.at(index));
        ++index;
    }
    return out;
}
namespace {
QString costKey(const QString& manager, const QString& channel)
{
    const QString name=manager.simplified().toUpper(), via=channel.trimmed().toUpper();
    if (name.isEmpty() || name.size()>200 || (via!=QLatin1String("B") && via!=QLatin1String("D"))) return {};
    const QByteArray route=QJsonDocument(QJsonArray{name,via}).toJson(QJsonDocument::Compact);
    return QStringLiteral("qslplanner.paper-cost.")+QString::fromLatin1(QCryptographicHash::hash(route,QCryptographicHash::Sha256).toHex());
}
bool validCost(const RouteCost& cost)
{
    static const QRegularExpression amount(QStringLiteral("\\A(?:0|[1-9][0-9]{0,7})(?:\\.[0-9]{1,4})?\\z"));
    static const QRegularExpression currency(QStringLiteral("\\A[A-Z]{3}\\z"));
    if (!amount.match(cost.amount).hasMatch() || !currency.match(cost.currency).hasMatch() || cost.source.size()>1000 ||
        (cost.basis!=QLatin1String("estimate") && cost.basis!=QLatin1String("sourced"))) return false;
    if (cost.basis==QLatin1String("sourced") && (cost.source.trimmed().isEmpty() || cost.observedDate.isEmpty())) return false;
    if (!cost.observedDate.isEmpty()) {
        const QDate date=QDate::fromString(cost.observedDate,Qt::ISODate);
        if (!date.isValid() || date.toString(Qt::ISODate)!=cost.observedDate || date>QDate::currentDate()) return false;
    }
    return true;
}
}
bool normalizeTransferCosts(const QJsonValue& input,QJsonArray* output,QString* error)
{
    if (!output) return false;
    *output={};
    if (input.isUndefined() || input.isNull()) return true;
    if (!input.isArray() || input.toArray().size()>10000) { if (error) *error=QStringLiteral("Invalid QSL route costs"); return false; }
    QSet<QString> keys;
    for (const auto& value:input.toArray()) {
        const auto row=value.toObject();
        for (const auto* field : {"manager","channel","amount","currency","basis","source","observedDate"})
            if (!value.isObject() || !row.value(QLatin1String(field)).isString()) {
                if (error) *error=QStringLiteral("Invalid QSL route cost"); return false;
            }
        const QString manager=row.value("manager").toString(), channel=row.value("channel").toString();
        const QString key=costKey(manager,channel);
        const RouteCost cost{row.value("amount").toString(),row.value("currency").toString(),row.value("basis").toString(),
                             row.value("source").toString(),row.value("observedDate").toString()};
        if (key.isEmpty() || manager!=manager.simplified().toUpper() || channel!=channel.trimmed().toUpper()
            || !validCost(cost) || keys.contains(key)) {
            if (error) *error=QStringLiteral("Invalid or duplicated QSL route cost"); return false;
        }
        keys.insert(key);
        output->append(QJsonObject{{"manager",manager},{"channel",channel},{"amount",cost.amount},{"currency",cost.currency},
                                   {"basis",cost.basis},{"source",cost.source},{"observedDate",cost.observedDate}});
    }
    if (error) error->clear(); return true;
}
bool exportTransferCosts(const LogDatabase& db,QJsonArray* output,QString* error)
{
    if (!db.isOpen() || !db.fileIdentityMatchesOpen()) { if (error) *error=QStringLiteral("Log unavailable"); return false; }
    const QString prefix=QStringLiteral("qslplanner.paper-cost."); QSqlQuery query(db.connection());
    query.prepare(QStringLiteral("SELECT key,value FROM app_setting WHERE substr(key,1,?)=? ORDER BY key LIMIT 10001"));
    query.addBindValue(prefix.size()); query.addBindValue(prefix);
    if (!query.exec()) { if (error) *error=QStringLiteral("Cannot read QSL route costs"); return false; }
    QJsonArray rows;
    while (query.next()) {
        if (rows.size()>=10000) { if (error) *error=QStringLiteral("Too many QSL route costs"); return false; }
        const auto doc=QJsonDocument::fromJson(query.value(1).toString().toUtf8()); QJsonArray clean;
        if (!doc.isObject() || !normalizeTransferCosts(QJsonArray{doc.object()},&clean,error)) return false;
        const auto row=clean.first().toObject();
        if (query.value(0).toString()!=costKey(row.value("manager").toString(),row.value("channel").toString())) {
            if (error) *error=QStringLiteral("QSL route cost does not match its key"); return false;
        }
        rows.append(row);
    }
    if (query.lastError().isValid()) { if (error) *error=QStringLiteral("Cannot read QSL route costs"); return false; }
    return normalizeTransferCosts(rows,output,error);
}
bool importTransferCosts(LogDatabase& db,const QJsonArray& input,QStringList* kept,QString* error)
{
    QJsonArray rows;
    if (!db.isOpen() || !db.fileIdentityMatchesOpen() || !normalizeTransferCosts(input,&rows,error)) return false;
    QSqlQuery query(db.connection());
    if (!query.exec(QStringLiteral("SAVEPOINT transfer_qsl_costs"))) { if (error) *error=QStringLiteral("Cannot prepare QSL costs"); return false; }
    bool ok=true;
    for (const auto& value:rows) {
        const auto row=value.toObject(); const QString key=costKey(row.value("manager").toString(),row.value("channel").toString());
        query.prepare(QStringLiteral("INSERT OR IGNORE INTO app_setting(key,value) VALUES(?,?)"));
        query.addBindValue(key); query.addBindValue(QString::fromUtf8(QJsonDocument(row).toJson(QJsonDocument::Compact)));
        if (!query.exec()) { ok=false; break; }
        if (query.numRowsAffected()==0 && kept) kept->append(key);
    }
    if (ok && query.exec(QStringLiteral("RELEASE transfer_qsl_costs"))) { if (error) error->clear(); return true; }
    query.exec(QStringLiteral("ROLLBACK TO transfer_qsl_costs")); query.exec(QStringLiteral("RELEASE transfer_qsl_costs"));
    if (error) *error=QStringLiteral("Cannot import QSL route costs"); return false;
}
std::optional<RouteCost> routeCost(const LogDatabase& db, const QString& manager, const QString& channel, QString* error)
{
    if (error) error->clear();
    const auto fail=[&](const QString& message) -> std::optional<RouteCost> { if (error) *error=message; return std::nullopt; };
    const QString key=costKey(manager,channel); if (key.isEmpty() || !db.isOpen() || !db.fileIdentityMatchesOpen()) return fail(QCoreApplication::translate("QslPlanner","Log unavailable or route invalid"));
    QSqlQuery q(db.connection()); q.prepare(QStringLiteral("SELECT value FROM app_setting WHERE key=?")); q.addBindValue(key);
    if (!q.exec()) return fail(q.lastError().text());
    if (!q.next()) { if (q.lastError().isValid()) return fail(q.lastError().text()); return std::nullopt; }
    QJsonParseError parseError; const auto json=QJsonDocument::fromJson(q.value(0).toString().toUtf8(),&parseError);
    if (parseError.error!=QJsonParseError::NoError || !json.isObject()) return fail(QCoreApplication::translate("QslPlanner","Invalid saved QSL route cost"));
    const auto obj=json.object();
    for (const auto* field : {"manager", "channel", "amount", "currency", "basis", "source", "observedDate"})
        if (!obj.value(QLatin1String(field)).isString()) return fail(QCoreApplication::translate("QslPlanner","Invalid saved QSL route cost"));
    if (obj.value(QStringLiteral("manager")).toString()!=manager.simplified().toUpper() ||
        obj.value(QStringLiteral("channel")).toString()!=channel.trimmed().toUpper()) return fail(QCoreApplication::translate("QslPlanner","Saved QSL route cost does not match the route"));
    RouteCost cost{obj.value(QStringLiteral("amount")).toString(),obj.value(QStringLiteral("currency")).toString(),
                   obj.value(QStringLiteral("basis")).toString(),obj.value(QStringLiteral("source")).toString(),
                   obj.value(QStringLiteral("observedDate")).toString()};
    return validCost(cost) ? std::optional<RouteCost>(cost) : fail(QCoreApplication::translate("QslPlanner","Invalid saved QSL route cost"));
}
bool saveRouteCost(LogDatabase& db, const QString& manager, const QString& channel, const RouteCost& cost, QString* error)
{
    const QString key=costKey(manager,channel);
    if (!db.isOpen() || !db.fileIdentityMatchesOpen() || key.isEmpty() || !validCost(cost)) { if (error) *error=QStringLiteral("Log unavailable or route or cost invalid"); return false; }
    const QJsonObject obj{{QStringLiteral("manager"),manager.simplified().toUpper()},{QStringLiteral("channel"),channel.trimmed().toUpper()},
        {QStringLiteral("amount"),cost.amount},{QStringLiteral("currency"),cost.currency},{QStringLiteral("basis"),cost.basis},
        {QStringLiteral("source"),cost.source},{QStringLiteral("observedDate"),cost.observedDate}};
    QSqlQuery q(db.connection()); q.prepare(QStringLiteral("INSERT INTO app_setting(key,value) VALUES(?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value"));
    q.addBindValue(key); q.addBindValue(QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact)));
    if (!q.exec()) { if (error) *error=q.lastError().text(); return false; }
    if (error) error->clear(); return true;
}
bool clearRouteCost(LogDatabase& db, const QString& manager, const QString& channel, QString* error)
{
    const QString key=costKey(manager,channel);
    if (!db.isOpen() || !db.fileIdentityMatchesOpen() || key.isEmpty()) { if (error) *error=QStringLiteral("Log unavailable or route invalid"); return false; }
    QSqlQuery q(db.connection()); q.prepare(QStringLiteral("DELETE FROM app_setting WHERE key=?")); q.addBindValue(key);
    if (!q.exec()) { if (error) *error=q.lastError().text(); return false; }
    if (error) error->clear(); return true;
}
static qint64 localChangeCount(const LogDatabase& db)
{
    QSqlQuery q(db.connection());
    if (!q.exec(QStringLiteral("SELECT total_changes()")) || !q.next()) return -1;
    bool ok=false; const qint64 count=q.value(0).toLongLong(&ok);
    return ok && count>=0 ? count : -1;
}
RouteCostOrigin routeCostOrigin(const LogDatabase& db)
{
    if (!db.isOpen() || !db.fileIdentityMatchesOpen()) return {};
    return {db.path(),db.identity(),db.openFileIdentity(),db.openGeneration(),db.dataVersion(),localChangeCount(db)};
}
bool changeRouteCostGuarded(LogDatabase& db, const RouteCostOrigin& origin, const QString& manager, const QString& channel,
                            const std::optional<RouteCost>& cost, QString* error)
{
    const auto fail=[&](const QString& text) { if (error) *error=text; return false; };
    if (!db.isOpen() || origin.path.isEmpty() || origin.identity.isEmpty() || origin.fileIdentity.isEmpty() || origin.dataVersion<0 || origin.localChanges<0)
        return fail(QStringLiteral("The reviewed log or plan changed; reopen the cost editor."));
    QSqlDatabase sql=db.connection(); QSqlQuery begin(sql);
    if (!begin.exec(QStringLiteral("BEGIN IMMEDIATE"))) return fail(begin.lastError().text());
    if (db.path()!=origin.path || db.identity()!=origin.identity || db.openGeneration()!=origin.generation ||
        db.openFileIdentity()!=origin.fileIdentity || !db.fileIdentityMatchesOpen() || db.dataVersion()!=origin.dataVersion || localChangeCount(db)!=origin.localChanges) {
        sql.rollback(); return fail(QStringLiteral("The reviewed log or plan changed; reopen the cost editor."));
    }
    QString detail;
    if (!(cost ? saveRouteCost(db,manager,channel,*cost,&detail) : clearRouteCost(db,manager,channel,&detail))) {
        sql.rollback(); return fail(detail);
    }
    if (!sql.commit()) { const QString detail=sql.lastError().text(); sql.rollback(); return fail(detail); }
    if (error) error->clear(); return true;
}
Plan build(const LogDatabase& db, const AwardFilter& filter, const QSet<QString>& goals,
           const AwardCalculator& calculator)
{
    Plan result;
    if (!db.isOpen() || !db.fileIdentityMatchesOpen()) { result.error=QStringLiteral("Log is unavailable or its file changed"); return result; }
    QSqlQuery savepoint(db.connection());
    if (!savepoint.exec(QStringLiteral("SAVEPOINT qsl_planner_read"))) { result.error=savepoint.lastError().text(); return result; }
    struct Scope { QSqlDatabase db; ~Scope() { QSqlQuery q(db); q.exec(QStringLiteral("RELEASE SAVEPOINT qsl_planner_read")); } } scope{db.connection()};
    AwardContributions contributions; contributions.awards=goals;
    QString awardError; const auto results=calculator.compute(db,filter,&contributions,&awardError);
    if (!awardError.isEmpty()) { result.error=QCoreApplication::translate("QslPlanner","Cannot read award data while planning: %1").arg(awardError); return result; }
    QSet<QString> available;
    for (const auto& award : results) available.insert(award.id);
    for (const QString& goal : goals) if (!available.contains(goal)) { result.error=QStringLiteral("Unknown award: ")+goal; return result; }
    QHash<qint64,Candidate> candidates;
    QHash<QPair<QString,QString>,QSharedPointer<AlternativeGroup>> alternativeGroups;
    for (const auto& award : results) {
        if (!goals.contains(award.id)) continue;
        for (const AwardItem& item : award.items) {
            if (!item.countsForAward || item.confirmed()) continue;
            const auto alternatives=contributions.qsoIds.value(award.id).value(item.key);
            if (alternatives.isEmpty()) continue;
            ++result.uniqueBenefits;
            const auto group=QSharedPointer<AlternativeGroup>::create();
            group->ids=alternatives.values(); std::sort(group->ids.begin(),group->ids.end());
            alternativeGroups.insert({award.id,item.key},group);
            for (qint64 id : alternatives) {
                Benefit benefit{award.id,item.key,awards::creditsFor(award.id,filter),group};
                Candidate& candidate=candidates[id]; candidate.qsoId=id; candidate.benefits.append(benefit);
            }
        }
    }
    const QDate today=QDateTime::currentDateTimeUtc().date();
    for (auto it=candidates.begin(); it!=candidates.end(); ++it) {
        Candidate& candidate=it.value();
        QString recordError;
        const auto record=db.recordChecked(candidate.qsoId,&recordError);
        if (!record) {
            if (recordError==QLatin1String("Invalid ADIF extra fields")) recordError=QCoreApplication::translate("QslPlanner","Invalid ADIF extra fields");
            else if (recordError==QLatin1String("Invalid ADIF extra field value")) recordError=QCoreApplication::translate("QslPlanner","Invalid ADIF extra field value");
            else if (recordError==QLatin1String("Ambiguous ADIF extra fields")) recordError=QCoreApplication::translate("QslPlanner","Ambiguous ADIF extra fields");
            result=Plan{}; result.error=QCoreApplication::translate("QslPlanner","Cannot read QSO %1 while planning: %2").arg(candidate.qsoId).arg(recordError); return result;
        }
        const auto meta=db.meta(candidate.qsoId);
        if (!meta || meta->deleted || meta->uuid.isEmpty()) { result.error=QStringLiteral("QSO identity unavailable while planning"); result.candidates.clear(); return result; }
        candidate.qsoUuid=meta->uuid; candidate.revision=meta->revision;
        candidate.call=record->value(QStringLiteral("CALL"));
        candidate.manager=record->value(QStringLiteral("QSL_VIA")).trimmed();
        if (!candidate.manager.isEmpty()) candidate.managerSource=QStringLiteral("QSO");
        QList<EnrichmentEntry> provenance; QString provenanceError;
        if (!db.readEnrichments(candidate.qsoId,&provenance,&provenanceError)) {
            result=Plan{}; result.error=QStringLiteral("Cannot read QSL route provenance while planning: %1").arg(provenanceError); return result;
        }
        for (const EnrichmentEntry& entry : std::as_const(provenance)) {
            if (entry.field==QLatin1String("QSL_VIA")) {
                candidate.managerSource=QStringLiteral("QSO");
                candidate.managerObservedAt=QDateTime();
                if (entry.value.trimmed().compare(candidate.manager,Qt::CaseInsensitive)!=0) continue;
                candidate.managerSource=entry.source;
                const auto observed=QDateTime::fromString(entry.acquiredAt,Qt::ISODateWithMs);
                candidate.managerObservedAt=observed.isValid() && observed.timeSpec()!=Qt::LocalTime &&
                    observed.toUTC()<=QDateTime::currentDateTimeUtc() ? observed.toUTC() : QDateTime();
            }
        }
        QList<QslState> states; QString statusError;
        if (!db.readQslStatus(candidate.qsoId,&states,&statusError)) {
            result=Plan{}; result.error=QStringLiteral("Cannot read QSL status while planning: %1").arg(statusError); return result;
        }
        for (const QslState& state : std::as_const(states)) {
            if (state.sent.compare(QLatin1String("R"),Qt::CaseInsensitive)==0) candidate.requestedByStationServices.append(state.service);
            if (state.sent.compare(QLatin1String("I"),Qt::CaseInsensitive)==0) candidate.ignoredSentServices.append(state.service);
            const bool ignored=state.rcvd.compare(QLatin1String("I"),Qt::CaseInsensitive)==0;
            if (ignored) candidate.ignoredReceivedServices.append(state.service);
            const bool supportsVerified=state.service==QLatin1String("card") || state.service==QLatin1String("lotw") || state.service==QLatin1String("eqsl");
            const bool received=state.rcvd.compare(QLatin1String("Y"),Qt::CaseInsensitive)==0 ||
                (supportsVerified && state.rcvd.compare(QLatin1String("V"),Qt::CaseInsensitive)==0);
            if (received) candidate.receivedServices.append(state.service);
            else {
                if (state.sent.compare(QLatin1String("Q"),Qt::CaseInsensitive)==0) candidate.queuedServices.append(state.service);
                if (state.rcvd.compare(QLatin1String("R"),Qt::CaseInsensitive)==0) candidate.requestedServices.append(state.service);
            }
            if (state.sent.compare(QLatin1String("Y"),Qt::CaseInsensitive)==0 && !received && !ignored) {
                candidate.pendingServices.append(state.service);
                candidate.pendingDetails.append(pendingSince(state,today));
            }
            if (state.service==QLatin1String("card")) {
                const QString via=state.via.trimmed().toUpper();
                if (via==QLatin1String("B") || via==QLatin1String("D")) candidate.paperChannel=via;
            }
        }
        std::sort(candidate.benefits.begin(),candidate.benefits.end(),[](const Benefit& a,const Benefit& b) { return a.award==b.award ? a.key<b.key : a.award<b.award; });
    }
    for (auto it=alternativeGroups.begin(); it!=alternativeGroups.end(); ++it) {
        const QStringList accepted=awards::creditsFor(it.key().first,filter);
        for (qint64 id : it.value()->ids) {
            const auto candidate=candidates.constFind(id); if (candidate==candidates.cend()) continue;
            for (const QString& service : candidate->pendingServices) {
                if (accepted.contains(service)) { it.value()->pendingIds.append(id); break; }
            }
        }
    }
    for (auto it=candidates.cbegin(); it!=candidates.cend(); ++it) result.candidates.append(it.value());
    std::sort(result.candidates.begin(),result.candidates.end(),[](const Candidate& a,const Candidate& b) { return a.qsoId<b.qsoId; });
    // Greedy coverage: maximize still-uncovered award/items; on ties, prefer
    // already sent/unconfirmed accepted services, then the lower QSO ID.
    // This is explanatory prioritization, not a minimum-cost or success model.
    using Key=QPair<QString,QString>;
    struct Score { int remaining; int pending; qint64 id; int index; int generation; };
    struct Less { bool operator()(const Score& a,const Score& b) const {
        if (a.remaining!=b.remaining) return a.remaining<b.remaining;
        if (a.pending!=b.pending) return a.pending<b.pending;
        return a.id>b.id;
    }};
    struct Work { int remaining{0}; int pending{0}; int generation{0}; bool chosen{false}; };
    QList<Work> work(result.candidates.size());
    QHash<Key,QList<int>> owners;
    auto alreadySent=[](const Candidate& candidate,const Benefit& benefit) {
        for (const QString& service : candidate.pendingServices)
            if (benefit.acceptedServices.contains(service)) return true;
        return false;
    };
    auto hasUsableService=[](const Candidate& candidate,const Benefit& benefit) {
        for (const QString& service : benefit.acceptedServices)
            if (!candidate.ignoredReceivedServices.contains(service)
                && !(candidate.ignoredSentServices.contains(service)
                     && !candidate.requestedServices.contains(service))) return true;
        return false;
    };
    std::priority_queue<Score,std::vector<Score>,Less> queue;
    for (int i=0; i<result.candidates.size(); ++i) {
        const Candidate& candidate=result.candidates.at(i);
        for (const Benefit& benefit : candidate.benefits) {
            if (!hasUsableService(candidate,benefit)) continue;
            owners[{benefit.award,benefit.key}].append(i); ++work[i].remaining;
            if (alreadySent(candidate,benefit)) ++work[i].pending;
        }
        result.candidates[i].usableBenefitCount=work[i].remaining;
        queue.push({work[i].remaining,work[i].pending,candidate.qsoId,i,0});
    }
    QSet<Key> covered; int rank=0;
    while (!queue.empty()) {
        const Score score=queue.top(); queue.pop(); Work& current=work[score.index];
        if (current.chosen || score.generation!=current.generation || score.remaining<=0) continue;
        current.chosen=true; Candidate& chosen=result.candidates[score.index]; chosen.priorityRank=++rank;
        for (const Benefit& benefit : chosen.benefits) {
            if (!hasUsableService(chosen,benefit)) continue;
            const Key key{benefit.award,benefit.key}; if (covered.contains(key)) continue;
            covered.insert(key); chosen.marginalBenefits.append(key);
            if (alreadySent(chosen,benefit)) ++chosen.pendingMarginalCount;
            for (int index : owners.value(key)) {
                Work& other=work[index]; if (other.chosen) continue;
                const Candidate& candidate=result.candidates.at(index);
                const auto found=std::find_if(candidate.benefits.cbegin(),candidate.benefits.cend(),[&](const Benefit& b) { return b.award==key.first && b.key==key.second; });
                --other.remaining;
                if (found!=candidate.benefits.cend() && alreadySent(candidate,*found)) --other.pending;
                ++other.generation; queue.push({other.remaining,other.pending,candidate.qsoId,index,other.generation});
            }
        }
    }
    struct Group { QList<qint64> ids; QSet<QPair<QString,QString>> benefits; int queued{0}; int requested{0}; };
    QMap<QPair<QString,QString>,Group> routes;
    for (const Candidate& candidate : result.candidates) {
        if (candidate.ignoredReceivedServices.contains(QStringLiteral("card")) || candidate.ignoredSentServices.contains(QStringLiteral("card"))) continue;
        QSet<QPair<QString,QString>> paperBenefits;
        for (const Benefit& benefit : candidate.benefits)
            if (benefit.acceptedServices.contains(QStringLiteral("card"))) paperBenefits.insert({benefit.award,benefit.key});
        if (paperBenefits.isEmpty()) continue;
        const QString manager=candidate.manager.simplified().toUpper();
        if (manager.isEmpty() || candidate.paperChannel.isEmpty()) {
            result.ungroupedPaperQsoIds.append(candidate.qsoId); continue;
        }
        Group& group=routes[{manager,candidate.paperChannel}];
        group.ids.append(candidate.qsoId); group.benefits.unite(paperBenefits);
    }
    QMap<QString,Group> electronic;
    QMap<QString,Group> unverifiedElectronic;
    for (const Candidate& candidate : std::as_const(result.candidates)) {
        for (const QString& service : candidate.pendingServices) {
            if (service != QLatin1String("lotw") && service != QLatin1String("eqsl") && service != QLatin1String("qrz")) continue;
            QSet<QPair<QString,QString>> benefits;
            for (const Benefit& benefit : candidate.benefits)
                if (benefit.acceptedServices.contains(service)) benefits.insert({benefit.award,benefit.key});
            if (benefits.isEmpty()) continue;
            Group& group=electronic[service]; group.ids.append(candidate.qsoId); group.benefits.unite(benefits);
        }
        for (const QString& service : {QStringLiteral("lotw"),QStringLiteral("eqsl"),QStringLiteral("qrz")}) {
            if (candidate.pendingServices.contains(service) || candidate.receivedServices.contains(service) || candidate.ignoredReceivedServices.contains(service)
                || (candidate.ignoredSentServices.contains(service) && !candidate.requestedServices.contains(service))) continue;
            QSet<QPair<QString,QString>> benefits;
            for (const Benefit& benefit : candidate.benefits)
                if (benefit.acceptedServices.contains(service)) benefits.insert({benefit.award,benefit.key});
            if (benefits.isEmpty()) continue;
            Group& group=unverifiedElectronic[service]; group.ids.append(candidate.qsoId); group.benefits.unite(benefits);
            if (candidate.queuedServices.contains(service)) ++group.queued;
            if (candidate.requestedServices.contains(service)) ++group.requested;
        }
    }
    for (auto it=electronic.cbegin(); it!=electronic.cend(); ++it)
        result.pendingElectronic.append({it.key(),it->ids,int(it->benefits.size())});
    for (auto it=unverifiedElectronic.cbegin(); it!=unverifiedElectronic.cend(); ++it)
        result.unverifiedElectronic.append({it.key(),it->ids,int(it->benefits.size()),it->queued,it->requested});
    for (auto it=routes.cbegin(); it!=routes.cend(); ++it) {
        QString error; const auto cost=routeCost(db,it.key().first,it.key().second,&error);
        result.paperRoutes.append({it.key().first,it.key().second,it->ids,int(it->benefits.size()),cost,error});
    }
    if (!db.fileIdentityMatchesOpen()) { result=Plan{}; result.error=QStringLiteral("Log file changed while planning"); }
    return result;
}
}
