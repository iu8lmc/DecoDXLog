#include "app/CloudController.h"

#include "core/CloudSettings.h"
#include "core/CredentialStore.h"
#include "core/DxCampaign.h"
#include "core/LogDatabase.h"
#include "core/SecretVault.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QRegularExpression>
#include <memory>
#include <QSettings>
#include <QSqlQuery>
#include <QSet>
#include <QSysInfo>

namespace decolog::app {

using namespace decolog::core;

namespace {

// Quanti QSO per volta: un blocco che sta in un secondo di rete.
constexpr int kBatch = 200;

// Nel portachiavi, accanto al token: la chiave della cassaforte. Non e' un
// servizio con cui parlare, e' un attrezzo di DecoDXLog.
const QLatin1String kVaultService{"cloudvault"};


QString nowLabel()
{
    return QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm"));
}

} // namespace

CloudController::CloudController(Context context, QObject* parent)
    : QObject(parent)
    , m_ctx(std::move(context))
{
    QSettings s;
    m_server = s.value(QStringLiteral("cloud/server")).toString();
    m_callsign = s.value(QStringLiteral("cloud/callsign")).toString();
    m_autoMode = s.value(QStringLiteral("cloud/auto"), QStringLiteral("qso")).toString();
    m_sync.setServer(QUrl(m_server));
    // Il nome del dispositivo serve solo a riconoscerlo nella diagnostica.
    m_sync.setDevice(QSysInfo::machineHostName());

    connect(&m_sync, &CloudSync::teamReply, this, [this](const QString& what, const QVariantMap& answer) {
        if (what.startsWith(QLatin1String("capabilities:"))) {
            if (!m_campaignCapabilityPending || what!=QStringLiteral("capabilities:")+QString::number(m_campaignCapabilitySerial)) return;
            m_campaignCapabilityPending=false;
            if (!syncCycleCurrent()) { finish(tr("Cloud: the log or account changed; sync again"),QStringLiteral("warning")); return; }
            m_campaignCapability=cloudsync::supportsCampaignPreconditions(answer);
            if (!m_campaignCapability) note(tr("Cloud: this server cannot safely sync campaigns yet"),QStringLiteral("warning"));
            startPull(); return;
        }
        if (what == QLatin1String("qsohistory")) {
            m_historyBusy = false;
            const auto meta = m_ctx.db && m_historyLog && m_ctx.db->matchesSessionToken(*m_historyLog)
                && accountKey() == m_historyAccount ? m_ctx.db->meta(m_historyQsoId) : std::nullopt;
            if (!meta || meta->uuid != m_historyUuid || answer.value(QStringLiteral("uuid")).toString() != m_historyUuid
                || answer.value(QStringLiteral("history")).typeId() != QMetaType::QVariantList
                || answer.value(QStringLiteral("history")).toList().size() > 50) {
                m_qsoCloudHistory = {{QStringLiteral("error"), tr("Cloud: history is unavailable or the log changed")}};
            } else {
                m_qsoCloudHistory = answer;
            }
            emit qsoCloudHistoryChanged(); return;
        }
        if (what == QLatin1String("team")) {
            m_team = answer;
            m_teamStatus.clear();
        } else if (what == QLatin1String("invite")) {
            m_lastInvite = answer;
            m_teamStatus = tr("Invite created: give the code to the operator. It is shown only now.");
            refreshTeam();
        } else if (what == QLatin1String("join")) {
            const QString log = answer.value(QStringLiteral("log")).toString();
            m_teamStatus = tr("You are in the log of %1. Choose it for a log of yours below — better a new "
                              "log (Log → New log), so the club log and yours do not mix.").arg(log);
            note(tr("Cloud: you joined the shared log of %1").arg(log), QStringLiteral("success"));
            refreshTeam();
        } else {
            refreshTeam();
        }
        emit teamChanged();
    });
    connect(&m_sync, &CloudSync::teamFailed, this, [this](const QString& what, const QString& message) {
        if (what.startsWith(QLatin1String("capabilities:"))) {
            if (!m_campaignCapabilityPending || what!=QStringLiteral("capabilities:")+QString::number(m_campaignCapabilitySerial)) return;
            m_campaignCapabilityPending=false; m_campaignCapability=false;
            if (!syncCycleCurrent()) { finish(tr("Cloud: the log or account changed; sync again"),QStringLiteral("warning")); return; }
            note(tr("Cloud: this server cannot safely sync campaigns yet"),QStringLiteral("warning")); startPull(); return;
        }
        if (what == QLatin1String("qsohistory")) {
            m_historyBusy = false;
            m_qsoCloudHistory = {{QStringLiteral("error"), message}};
            emit qsoCloudHistoryChanged(); return;
        }
        m_teamStatus = message;
        emit teamChanged();
    });

    connect(&m_sync, &CloudSync::loggedIn, this, [this](const QString& token, const QString& callsign) {
        saveToken(token, callsign);
        m_busy = false;
        finish(tr("Cloud: %1 connected").arg(callsign), QStringLiteral("success"));
        syncNow();
    });
    connect(&m_sync, &CloudSync::pulled, this,
            [this](const QVariantList& qsos, const QVariantList& docs, qint64 cursor, bool more) {
        if (!syncCycleCurrent()) {
            m_pulling=false; m_verifyRemoteDeletion=false; m_verifyCampaignConflict=false; m_pushSnapshots.clear(); m_pushLog.reset(); m_cycleLog.reset();
            finish(tr("Cloud: the log or account changed during download; sync again"),QStringLiteral("warning"));
            return;
        }
        if (m_verifyCampaignConflict) {
            const QVariantMap conflict = campaignConflict();
            QVariantMap remote;
            int matches = 0;
            for (const QVariant& value : docs) {
                const QVariantMap item = value.toMap();
                if (item.value(QStringLiteral("kind")).toString() == QLatin1String("campaign") &&
                    item.value(QStringLiteral("key")).toString() == conflict.value(QStringLiteral("id")).toString()) {
                    remote = item;
                    ++matches;
                }
            }
            if (matches == 0 && more && cursor > m_campaignScanCursor) {
                m_campaignScanCursor = cursor;
                m_sync.pull(cursor);
                return;
            }
            m_verifyCampaignConflict = false;
            m_pulling = false;
            const auto expected = QJsonDocument::fromJson(conflict.value(QStringLiteral("remoteDetails")).toString().toUtf8());
            const auto local = QJsonDocument::fromJson(conflict.value(QStringLiteral("localDetails")).toString().toUtf8());
            const auto actual = QJsonObject::fromVariantMap(remote.value(QStringLiteral("data")).toMap());
            QString error;
            if ((more && cursor <= m_campaignScanCursor) || conflict.isEmpty() || matches != 1 || remote.value(QStringLiteral("deleted")).toBool() ||
                !expected.isObject() || !local.isObject() || actual != expected.object() ||
                remote.value(QStringLiteral("revision")).toInt() != conflict.value(QStringLiteral("remoteRevision")).toInt() ||
                !dxcampaign::resolvePortableConflict(*m_ctx.db, local.object(), actual,
                    m_server + QLatin1Char('\n') + accountKey(), m_campaignKeepLocal, &error)) {
                m_campaignConflict.clear(); m_campaignConflictLog.reset();
                finish(tr("Cloud: campaign changed or could not be saved; sync and review again"), QStringLiteral("warning"));
                return;
            }
            m_campaignConflict.clear(); m_campaignConflictLog.reset();
            emit campaignsChanged();
            finish(tr("Cloud: campaign decision saved; sync again"), QStringLiteral("info"));
            return;
        }
        if (m_verifyRemoteDeletion) {
            const QVariantMap conflict = remoteDeletionConflict();
            QVariantMap remote;
            int matches = 0;
            for (const QVariant& value : qsos) {
                const QVariantMap item = value.toMap();
                if (item.value(QStringLiteral("uuid")).toString() == conflict.value(QStringLiteral("uuid")).toString()) {
                    remote = item; ++matches;
                }
            }
            if (matches == 0 && more && cursor > m_deleteScanCursor) {
                m_deleteScanCursor = cursor; m_sync.pull(cursor); return;
            }
            m_verifyRemoteDeletion = false; m_pulling = false;
            if ((more && cursor <= m_deleteScanCursor) || conflict.isEmpty() || matches != 1 || !remote.value(QStringLiteral("deleted")).toBool()
                || remote.value(QStringLiteral("revision")).toInt() != conflict.value(QStringLiteral("remoteRevision")).toInt()) {
                m_remoteDeletion.clear(); m_remoteDeletionRecord.clear(); m_remoteDeletionLog.reset();
                finish(tr("Cloud: the remote QSO changed; sync again before resolving the deletion"), QStringLiteral("warning"));
                return;
            }
            if (!m_ctx.db->resolveCloudDeletion(*m_remoteDeletionLog, conflict.value(QStringLiteral("id")).toLongLong(),
                conflict.value(QStringLiteral("uuid")).toString(), conflict.value(QStringLiteral("localRevision")).toInt(),
                conflict.value(QStringLiteral("remoteRevision")).toInt(), m_remoteDeletionRecord, m_deleteKeepLocal)) {
                m_remoteDeletion.clear(); m_remoteDeletionRecord.clear(); m_remoteDeletionLog.reset();
                finish(tr("Cloud: the QSO changed; sync again before resolving the deletion"), QStringLiteral("warning"));
                return;
            }
            m_remoteDeletion.clear(); m_remoteDeletionRecord.clear(); m_remoteDeletionLog.reset();
            if (m_ctx.logChanged) m_ctx.logChanged();
            finish(tr("Cloud: deletion decision saved; sync again"), QStringLiteral("info"));
            return;
        }
        if (cursor < m_cursor || (more && cursor == m_cursor)) {
            m_pulling = false;
            finish(tr("Cloud: download could not be fully saved; sync again"), QStringLiteral("warning"));
            return;
        }
        int written = 0;
        bool failed = false;
        for (const QVariant& value : qsos) {
            const QVariantMap remoteQso = value.toMap();
            const auto result = m_ctx.db->applyRemote(remoteQso);
            if (result == LogDatabase::RemoteResult::Conflict) {
                const QString uuid = remoteQso.value(QStringLiteral("uuid")).toString();
                const qint64 id = m_ctx.db->idForUuid(uuid);
                const auto meta = m_ctx.db->meta(id);
                const auto record = m_ctx.db->record(id);
                if (!meta || !record || !m_cycleLog) { failed = true; break; }
                m_remoteDeletion = {{QStringLiteral("id"), id}, {QStringLiteral("uuid"), uuid},
                                    {QStringLiteral("localRevision"), meta->revision},
                                    {QStringLiteral("remoteRevision"), remoteQso.value(QStringLiteral("revision"))},
                                    {QStringLiteral("call"), record->value(QStringLiteral("CALL"))}};
                m_remoteDeletionRecord = m_ctx.db->syncRecord(id);
                m_remoteDeletionLog = m_cycleLog; m_remoteDeletionAccount = accountKey();
                if (written && m_ctx.logChanged) m_ctx.logChanged();
                m_pulling = false;
                finish(tr("Cloud: a remote deletion conflicts with a local edit; review the QSO"), QStringLiteral("warning"));
                return;
            }
            failed |= result == LogDatabase::RemoteResult::Failed;
            if (result == LogDatabase::RemoteResult::Inserted
                || result == LogDatabase::RemoteResult::Updated
                || result == LogDatabase::RemoteResult::Deleted) {
                ++written;
            }
        }
        // I documenti: profili stazione e impostazioni. Il log di una stazione
        // non e' solo l'elenco dei QSO.
        int profiles = 0;
        int campaigns = 0;
        QString campaignProblem;
        int settingsChanged = 0;
        int secretsChanged = 0;
        for (const QVariant& value : docs) {
            const QVariantMap document = value.toMap();
            const QString kind = document.value(QStringLiteral("kind")).toString();
            if (kind == QLatin1String("profile")) {
                const auto result = m_ctx.db->applyRemoteProfile(document);
                failed |= result == LogDatabase::RemoteResult::Failed;
                if (result == LogDatabase::RemoteResult::Inserted
                    || result == LogDatabase::RemoteResult::Updated
                    || result == LogDatabase::RemoteResult::Deleted) {
                    ++profiles;
                }
            } else if (kind == QLatin1String("setting")) {
                if (applyRemoteSettings(document))
                    ++settingsChanged;
                const int revision = document.value(QStringLiteral("revision")).toInt();
                if (m_pendingSettingsDocument.isEmpty() && revision > 0
                    && !document.value(QStringLiteral("data")).toMap().isEmpty()
                    && m_ctx.db->setting(QStringLiteral("cloud.settingsRevision")).toInt() < revision)
                    failed = true;
            } else if (kind == QLatin1String("secret")) {
                const auto result = applyRemoteSecrets(document);
                if (result == SecretApplyResult::Updated) ++secretsChanged;
                if (result == SecretApplyResult::Failed) failed = true;
            } else if (kind == QLatin1String("campaign")) {
                const auto data=QJsonObject::fromVariantMap(document.value(QStringLiteral("data")).toMap());
                const QString key=document.value(QStringLiteral("key")).toString();
                const int revision=document.value(QStringLiteral("revision")).toInt();
                QString error;
                if (document.value(QStringLiteral("deleted")).toBool() || key.isEmpty() ||
                    data.value(QStringLiteral("id")).toString()!=key || revision<1 ||
                    data.value(QStringLiteral("revision")).toInt()!=revision ||
                    !dxcampaign::installPortableSnapshot(*m_ctx.db,data,m_server+QLatin1Char('\n')+accountKey(),&error)) {
                    failed=true;
                    if (m_campaignConflict.isEmpty() && m_cycleLog && !document.value(QStringLiteral("deleted")).toBool()) {
                        const auto local = dxcampaign::load(*m_ctx.db, key);
                        const auto remote = dxcampaign::readPortableSnapshot(*m_ctx.db, data);
                        if (local && remote && dxcampaign::portableSnapshot(*m_ctx.db, *local) && remote->id == key && remote->revision == revision) {
                            m_campaignConflict = {{QStringLiteral("id"), key},
                                {QStringLiteral("localTitle"), local->title}, {QStringLiteral("localRevision"), local->revision},
                                {QStringLiteral("remoteTitle"), remote->title}, {QStringLiteral("remoteRevision"), remote->revision},
                                {QStringLiteral("localCalls"), local->calls.join(QStringLiteral(", "))},
                                {QStringLiteral("remoteCalls"), remote->calls.join(QStringLiteral(", "))},
                                {QStringLiteral("localStart"), local->start.toString(Qt::ISODate)},
                                {QStringLiteral("localEnd"), local->end.toString(Qt::ISODate)},
                                {QStringLiteral("remoteStart"), remote->start.toString(Qt::ISODate)},
                                {QStringLiteral("remoteEnd"), remote->end.toString(Qt::ISODate)},
                                {QStringLiteral("localDetails"), QString::fromUtf8(QJsonDocument(*dxcampaign::portableSnapshot(*m_ctx.db, *local)).toJson(QJsonDocument::Indented))},
                                {QStringLiteral("remoteDetails"), QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Indented))}};
                            m_campaignConflictLog = m_cycleLog;
                            m_campaignConflictAccount = accountKey();
                            m_campaignConflictServer = m_server;
                        }
                    }
                    if (campaignProblem.isEmpty()) {
                        const auto local=dxcampaign::load(*m_ctx.db,key);
                        QString label=local ? local->title : data.value(QStringLiteral("title")).toString();
                        label.remove(QRegularExpression(QStringLiteral("[<>&\\x00-\\x1f\\x7f\\x{200e}\\x{200f}\\x{202a}-\\x{202e}\\x{2066}-\\x{2069}]")));
                        campaignProblem=label.trimmed().left(80);
                        if (campaignProblem.isEmpty()) {
                            QString safeKey=key;
                            safeKey.remove(QRegularExpression(QStringLiteral("[^A-Za-z0-9-]")));
                            campaignProblem=safeKey.left(36);
                            if (campaignProblem.isEmpty()) campaignProblem=QStringLiteral("—");
                        }
                    }
                }
                else ++campaigns;
            }
        }
        if (profiles > 0) {
            note(tr("Cloud: %n station profile(s) updated", nullptr, profiles), QStringLiteral("success"));
            emit profilesChanged();
        }
        if (campaigns > 0) emit campaignsChanged();
        if (settingsChanged > 0) {
            note(tr("Cloud: settings updated from another device"), QStringLiteral("success"));
            emit settingsApplied();
        }
        if (secretsChanged > 0)
            note(tr("Cloud: %n service password(s) arrived", nullptr, secretsChanged),
                 QStringLiteral("success"));
        if (written > 0) {
            note(tr("Cloud: %n QSO arrived from another device", nullptr, written), QStringLiteral("success"));
            if (m_ctx.logChanged)
                m_ctx.logChanged();
        }
        if (!m_pendingSettingsDocument.isEmpty()) {
            m_pulling = false;
            finish(tr("Cloud: review the downloaded settings before continuing sync"), QStringLiteral("warning"));
            return;
        }
        if (failed || !m_ctx.db->setSyncState(accountKey(), {{QStringLiteral("cursor"), QString::number(cursor)},
                                               {QStringLiteral("device"), m_sync.device()},
                                               {QStringLiteral("lastPull"), nowLabel()},
                                               {QStringLiteral("lastError"), QString()}})) {
            m_pulling = false;
            finish(campaignProblem.isEmpty() ? tr("Cloud: download could not be fully saved; sync again")
                   : tr("Cloud: campaign %1 needs review before sync can continue").arg(campaignProblem), QStringLiteral("warning"));
            return;
        }
        m_cursor = cursor;
        if (more) {
            m_sync.pull(m_cursor);   // c'e' dell'altro: si continua
            return;
        }
        m_pulling = false;
        startPush();
    });
    connect(&m_sync, &CloudSync::pushed, this,
            [this](const QVariantList& results, const QVariantList& docResults, qint64 /*serverCursor*/) {
        if (!syncCycleCurrent() || !m_pushLog || !m_ctx.db->matchesSessionToken(*m_pushLog)) {
            m_pushSnapshots.clear(); m_pushLog.reset(); m_cycleLog.reset();
            finish(tr("Cloud: the log changed during upload; sync again"), QStringLiteral("warning"));
            return;
        }
        const bool pushResultsValid=applyPushResults(results);
        const bool docResultsValid=applyDocResults(docResults);
        if (!pushResultsValid || !docResultsValid) {
            if (m_ctx.logChanged) m_ctx.logChanged();
            finish(m_stalePush ? tr("Cloud: a newer remote QSO exists; the local edit is retained. Sync again to review it in history")
                               : tr("Cloud: upload response incomplete or could not be applied; sync again"), QStringLiteral("warning"));
            return;
        }
        m_pushSent += static_cast<int>(results.size());
        // The push cursor is the server's high-water mark, not evidence that
        // this client has pulled all intervening changes. Only pulls advance it.
        m_ctx.db->setSyncState(accountKey(), {{QStringLiteral("lastPush"), nowLabel()},
                                              {QStringLiteral("lastError"), QString()}});
        if (m_ctx.logChanged)
            m_ctx.logChanged();
        // Se ne restano altri in coda si continua.
        QString campaignQueueError;
        const auto remainingCampaigns=m_campaignCapability && m_sharedLog.isEmpty()
            ? dxcampaign::pendingPortableDocuments(*m_ctx.db,m_server+QLatin1Char('\n')+accountKey(),&campaignQueueError)
            : QVariantList{};
        if (!campaignQueueError.isEmpty()) { finish(tr("Cloud: campaign queue requires review"),QStringLiteral("warning")); return; }
        if (queued() > 0 || !remainingCampaigns.isEmpty()) {
            startPush();
            return;
        }
        // Il cursore si e' fermato prima della nostra spinta: un ultimo pull lo
        // porta in pari (i nostri tornano indietro una volta sola e si saltano
        // da soli, avendo la stessa revisione).
        if (!m_cursorCaughtUp) {
            m_cursorCaughtUp = true;
            m_sync.pull(m_cursor);
            return;
        }
        m_lastSync = nowLabel();
        if (!m_ephemeral)
            QSettings().setValue(QStringLiteral("cloud/lastSync"), m_lastSync);
        finish(tr("Cloud: up to date"), QStringLiteral("success"));
        m_sync.status();
    });
    connect(&m_sync, &CloudSync::purged, this, [this](const QVariantMap& deleted) {
        // Il server e' vuoto: il cursore locale deve tornare a zero, altrimenti
        // si aspetterebbe di ritrovare roba che non c'e' piu'.
        m_cursor = 0;
        m_cursorCaughtUp = false;
        if (m_ctx.db) {
            m_ctx.db->setSyncState(accountKey(), {{QStringLiteral("cursor"), QStringLiteral("0")}});
            m_ctx.db->markAllDirty();
            // Le impronte dicevano "lassu' c'e' gia' questa roba": adesso non
            // c'e' piu' niente, quindi si dimenticano e riparte tutto.
            for (const char* key : {"cloud.settingsRevision", "cloud.secretsRevision",
                                    "cloud.secretsFingerprint", "cloud.settingsBase"}) {
                m_ctx.db->setSetting(QLatin1String(key), QString());
            }
        }
        m_settingsSent.clear();
        m_secretsSent.clear();
        m_remote.clear();
        finish(tr("Cloud emptied: %1 QSO and %2 settings deleted. What is here stays, "
                  "and goes back up at the next sync.")
                   .arg(deleted.value(QStringLiteral("qsos")).toInt())
                   .arg(deleted.value(QStringLiteral("docs")).toInt()),
               QStringLiteral("warning"));
    });
    connect(&m_sync, &CloudSync::statusReady, this, [this](const QVariantMap& status) {
        m_remote = status;
        emit changed();
    });
    connect(&m_sync, &CloudSync::failed, this, [this](const CloudError& error) {
        if (error.operation == QLatin1String("status")) {
            note(tr("Cloud: status could not be refreshed: %1").arg(error.message), QStringLiteral("warning"));
            return;
        }
        m_busy = false;
        m_pulling = false;
        m_verifyRemoteDeletion = false;
        m_verifyCampaignConflict = false;
        m_batch.clear(); m_pushSnapshots.clear(); m_pushLog.reset(); m_cycleLog.reset();
        if (error.unauthorized) {
            // Token scaduto o revocato: si chiede di rientrare, senza insistere.
            m_token.clear();
            finish(tr("Cloud: sign in again (%1)").arg(error.message), QStringLiteral("warning"));
            return;
        }
        if (error.forbidden) {
            // Il token va bene: e' l'account che ancora non puo'. Succede quando
            // la registrazione aspetta il via libera di chi tiene il servizio.
            // Buttare il token e chiedere di rientrare non servirebbe a niente:
            // si rientrerebbe e si tornerebbe qui. Si dice com'e' e si aspetta.
            m_ctx.db->setSyncState(accountKey(), {{QStringLiteral("lastError"), error.message}});
            finish(tr("Cloud: %1").arg(error.message), QStringLiteral("warning"));
            return;
        }
        m_ctx.db->setSyncState(accountKey(), {{QStringLiteral("lastError"), error.message}});
        finish(error.retryLater ? tr("Cloud: not reachable, will retry (%1)").arg(error.message)
                                : tr("Cloud: %1").arg(error.message),
               error.retryLater ? QStringLiteral("warning") : QStringLiteral("error"));
    });

    // Sync a tempo: ogni cinque minuti, se c'e' qualcosa da fare.
    m_autoTimer.setInterval(5 * 60 * 1000);
    connect(&m_autoTimer, &QTimer::timeout, this, [this] {
        if (!m_token.isEmpty() && !m_busy)
            syncNow();
    });
    // La frequenza di adesso: una volta ogni venti secondi basta e avanza per
    // chi guarda da lontano, e non fa rumore in rete.
    m_presenceTimer.setSingleShot(true);
    m_presenceTimer.setInterval(20'000);
    connect(&m_presenceTimer, &QTimer::timeout, this, [this] {
        if (m_token.isEmpty() || m_presence.isEmpty())
            return;
        if (m_presence == m_presenceSent)
            return;   // niente di nuovo da dire
        m_sync.reportPresence(m_presence);
        m_presenceSent = m_presence;
    });

    // I QSO che arrivano a raffica si mandano insieme poco dopo, non uno a uno.
    m_afterQso.setSingleShot(true);
    m_afterQso.setInterval(20'000);
    connect(&m_afterQso, &QTimer::timeout, this, [this] {
        if (!m_token.isEmpty() && !m_busy)
            syncNow();
    });

    m_lastSync = s.value(QStringLiteral("cloud/lastSync")).toString();
}

void CloudController::start(bool automatic)
{
    if (!m_ctx.db || !m_ctx.db->isOpen())
        return;
    m_automatic = automatic;
    // Il log che questo file sincronizza: il proprio, o uno condiviso.
    m_sharedLog = m_ctx.db->syncState(QStringLiteral("cloud-target")).value(QStringLiteral("log")).toString();
    m_sync.setSharedLog(m_sharedLog);
    m_cursor = m_ctx.db->syncState(accountKey()).value(QStringLiteral("cursor")).toLongLong();
    m_storedCloudToken = !m_ephemeral
        && m_ctx.credentials
        && m_ctx.credentials->hasSecret(QStringLiteral("cloud"));
    if (m_storedCloudToken && m_status.isEmpty())
        m_status = tr("Cloud: linked — sync will unlock it when needed");
    if (automatic && m_autoMode != QLatin1String("manual") && !m_token.isEmpty())
        m_autoTimer.start();
    emit changed();
}

QString CloudController::accountKey() const
{
    // Un cursore per log: quello condiviso ha il suo.
    if (!m_sharedLog.isEmpty())
        return QStringLiteral("log:") + m_sharedLog;
    return m_callsign.isEmpty() ? QStringLiteral("cloud") : m_callsign;
}

void CloudController::setSharedLog(const QString& callsign)
{
    const QString clean = callsign.trimmed().toUpper() == m_callsign.toUpper() ? QString()
                                                                             : callsign.trimmed().toUpper();
    if (clean == m_sharedLog || !m_ctx.db || !m_ctx.db->isOpen())
        return;
    m_sharedLog = clean;
    m_ctx.db->setSyncState(QStringLiteral("cloud-target"), {{QStringLiteral("log"), clean}});
    m_sync.setSharedLog(clean);
    m_cursor = m_ctx.db->syncState(accountKey()).value(QStringLiteral("cursor")).toLongLong();
    m_remote.clear();
    note(clean.isEmpty() ? tr("Cloud: this log syncs with your own log again")
                         : tr("Cloud: this log syncs with the shared log of %1").arg(clean),
         QStringLiteral("info"));
    emit changed();
    if (!m_token.isEmpty() && m_automatic)
        syncNow();
}

void CloudController::refreshTeam()
{
    if (m_token.isEmpty()) {
        m_teamStatus = linked() ? tr("Sync once to open the keystore, then the team shows here.")
                                : tr("Sign in to the Cloud first.");
        emit teamChanged();
        return;
    }
    m_sync.team();
}

void CloudController::createInvite(const QString& role)
{
    if (m_token.isEmpty()) {
        refreshTeam();
        return;
    }
    m_lastInvite.clear();
    m_sync.teamInvite(role == QLatin1String("viewer") ? QStringLiteral("viewer") : QStringLiteral("operator"));
}

void CloudController::joinWithCode(const QString& code)
{
    if (m_token.isEmpty()) {
        refreshTeam();
        return;
    }
    m_sync.teamJoin(code);
}

void CloudController::removeMember(const QString& callsign)
{
    if (!m_token.isEmpty())
        m_sync.teamRemoveMember(callsign);
}

void CloudController::leaveLog(const QString& log)
{
    if (m_token.isEmpty())
        return;
    if (log.compare(m_sharedLog, Qt::CaseInsensitive) == 0)
        setSharedLog(QString());
    m_sync.teamLeave(log);
}

int CloudController::queued() const
{
    return m_ctx.db && m_ctx.db->isOpen() ? m_ctx.db->dirtyCount() : 0;
}

double CloudController::progress() const
{
    if (!m_busy || m_pulling || m_pushTotal <= 0)
        return -1.0;
    return qBound(0.0, static_cast<double>(m_pushSent) / m_pushTotal, 1.0);
}

void CloudController::note(const QString& text, const QString& level)
{
    if (m_ctx.activity)
        m_ctx.activity(QStringLiteral("SYNC"), text, level);
}

void CloudController::finish(const QString& text, const QString& level)
{
    m_busy = false;
    m_campaignCapabilityPending=false;
    m_pushTotal = 0;
    m_pushSent = 0;
    m_status = text;
    note(text, level);
    emit changed();
}

// ── Credenziali ───────────────────────────────────────────────────────────────

void CloudController::loadToken()
{
    if (m_ephemeral)
        return;   // collegamento di passaggio: il token lo da' chi prova
    if (!m_ctx.credentials || !m_ctx.credentials->hasSecret(QStringLiteral("cloud"))) {
        m_storedCloudToken = false;
        return;
    }
    m_storedCloudToken = true;
    m_ctx.credentials->readSecret(QStringLiteral("cloud"), [this](const QString& token, const QString& error) {
        if (token.isEmpty()) {
            m_status = tr("Cloud: token not readable (%1)").arg(error);
            emit changed();
            return;
        }
        m_token = token;
        m_storedCloudToken = true;
        m_sync.setToken(token);
        loadVaultKey();
        if (m_automatic && m_autoMode != QLatin1String("manual") && !m_autoTimer.isActive())
            m_autoTimer.start();
        emit changed();
        // Un giro subito: quello che e' cambiato altrove arriva senza chiederlo,
        // oppure quello gia' chiesto mentre il token era per strada.
        if (m_syncWhenReady || (m_automatic && m_autoMode != QLatin1String("manual"))) {
            m_syncWhenReady = false;
            syncNow();
        }
    });
}

void CloudController::saveToken(const QString& token, const QString& callsign)
{
    if (m_token != token || m_callsign.compare(callsign, Qt::CaseInsensitive) != 0) m_remote.clear();
    m_token = token;
    m_storedCloudToken = true;
    m_callsign = callsign;
    m_sync.setToken(token);
    if (m_ephemeral) {
        emit changed();
        return;
    }
    QSettings().setValue(QStringLiteral("cloud/callsign"), callsign);
    if (m_ctx.credentials) {
        m_ctx.credentials->save(QStringLiteral("cloud"), callsign, token);
        // La chiave della cassaforte resta nel portachiavi come il token: cosi'
        // domani si riapre senza richiedere la password.
        if (!m_vaultKey.isEmpty()) {
            m_ctx.credentials->save(kVaultService, callsign,
                                    QString::fromLatin1(m_vaultKey.toBase64()));
        }
        readSecrets();
    }
    emit changed();
}

void CloudController::setServer(const QString& url)
{
    const QString value = url.trimmed();
    if (value == m_server)
        return;
    m_remote.clear();
    m_server = value;
    m_sync.setServer(QUrl(value));
    QSettings().setValue(QStringLiteral("cloud/server"), value);
    emit changed();
}

void CloudController::overrideServer(const QString& url)
{
    // Una prova non deve poter scollegare la stazione vera: da qui in poi il
    // token vive solo in memoria.
    m_ephemeral = true;
    m_remote.clear();
    m_token.clear();
    m_storedCloudToken = false;
    m_sync.setToken(QString());
    m_server = url.trimmed();
    m_sync.setServer(QUrl(m_server));
    emit changed();
}

void CloudController::setAutoMode(const QString& mode)
{
    if (mode == m_autoMode)
        return;
    m_autoMode = mode;
    QSettings().setValue(QStringLiteral("cloud/auto"), mode);
    if (mode == QLatin1String("manual"))
        m_autoTimer.stop();
    else if (!m_token.isEmpty())
        m_autoTimer.start();
    emit changed();
}

// Il server chiede otto caratteri di password. Se si manda lo stesso, torna un
// errore di validazione: meglio dirlo qui, con parole, che far viaggiare una
// richiesta gia' persa.
//
// Sul nominativo non c'e' regola: 9H1SR, VY2XT, 9H1SR/M, un indicativo speciale
// corto — nel mondo ce n'e' di ogni forma, e un logbook non e' chi decide quali
// esistono. Basta che non sia vuoto.
bool CloudController::credentialsLookSane(const QString& callsign, const QString& password)
{
    if (callsign.trimmed().isEmpty()) {
        finish(tr("Cloud: write your callsign"), QStringLiteral("warning"));
        return false;
    }
    if (password.size() < 8) {
        finish(tr("Cloud: the password must be at least 8 characters"), QStringLiteral("warning"));
        return false;
    }
    return true;
}

void CloudController::signup(const QString& callsign, const QString& password)
{
    if (m_server.isEmpty()) {
        finish(tr("Cloud: set the server address first"), QStringLiteral("warning"));
        return;
    }
    if (!credentialsLookSane(callsign, password))
        return;
    m_busy = true;
    m_status = tr("Cloud: creating the account…");
    emit changed();
    m_callsign = callsign.trimmed().toUpper();
    // La password non si tiene: serve solo a fare la chiave della cassaforte.
    makeVaultKey(password);
    m_sync.signup(m_callsign, password);
}

void CloudController::login(const QString& callsign, const QString& password)
{
    if (m_server.isEmpty()) {
        finish(tr("Cloud: set the server address first"), QStringLiteral("warning"));
        return;
    }
    if (!credentialsLookSane(callsign, password))
        return;
    m_busy = true;
    m_status = tr("Cloud: signing in…");
    emit changed();
    m_callsign = callsign.trimmed().toUpper();
    makeVaultKey(password);
    m_sync.login(m_callsign, password);
}

void CloudController::purgeCloud(const QString& confirm)
{
    if (m_token.isEmpty()) {
        finish(tr("Cloud: sign in first"), QStringLiteral("warning"));
        return;
    }
    if (confirm.trimmed() != QLatin1String("DELETE")) {
        finish(tr("Cloud: nothing deleted — you have to write DELETE"), QStringLiteral("warning"));
        return;
    }
    m_busy = true;
    m_status = tr("Cloud: emptying…");
    emit changed();
    m_sync.purge(QStringLiteral("DELETE"));
}

void CloudController::logout()
{
    m_token.clear();
    m_storedCloudToken = false;
    m_sync.setToken(QString());
    // Staccare il dispositivo vuol dire anche buttare la chiave: le credenziali
    // dei servizi restano nel portachiavi, ma il blocco sul server non si apre
    // piu' da qui finche' non si rientra.
    m_vaultKey.clear();
    m_secrets.clear();
    if (m_ctx.credentials) {
        m_ctx.credentials->remove(QStringLiteral("cloud"));
        m_ctx.credentials->remove(kVaultService);
    }
    m_remote.clear();
    finish(tr("Cloud: this device is no longer linked"), QStringLiteral("info"));
}

// ── Il giro di sync ───────────────────────────────────────────────────────────

void CloudController::syncNow()
{
    m_campaignConflict.clear();
    m_campaignConflictLog.reset();
    emit changed();
    if (!m_pendingSettingsDocument.isEmpty() && (!m_ctx.db || !m_pendingSettingsLog
        || !m_ctx.db->matchesSessionToken(*m_pendingSettingsLog) || accountKey() != m_pendingSettingsAccount)) {
        m_pendingSettings.clear(); m_pendingSettingsDocument.clear(); m_pendingSettingsLog.reset();
        emit changed();
    }
    if (m_token.isEmpty() && m_storedCloudToken) {
        // Il token e' salvato, ma volutamente non viene letto allo startup:
        // si apre il portachiavi solo quando l'utente chiede davvero il sync.
        m_syncWhenReady = true;
        m_status = tr("Cloud: opening the keystore…");
        emit changed();
        loadToken();
        return;
    }
    if (!linked()) {
        finish(tr("Cloud: not linked yet"), QStringLiteral("warning"));
        return;
    }
    if (m_busy)
        return;
    m_cycleLog=m_ctx.db ? m_ctx.db->sessionToken() : std::nullopt;
    if (!m_cycleLog) { finish(tr("Cloud: open the log before syncing"),QStringLiteral("warning")); return; }
    m_cycleAccount=accountKey(); m_cycleSharedLog=m_sharedLog; m_cycleServer=m_server;
    m_remoteDeletion.clear(); m_remoteDeletionRecord.clear(); m_remoteDeletionLog.reset();
    m_busy = true;
    m_pushTotal = 0;
    m_pushSent = 0;
    m_cursorCaughtUp = false;
    m_status = tr("Cloud: syncing…");
    emit changed();
    m_campaignCapability=false; m_campaignCapabilityPending=false;
    QString campaignError;
    const auto pending=m_sharedLog.isEmpty() ? dxcampaign::pendingPortableDocuments(*m_ctx.db,m_server+QLatin1Char('\n')+accountKey(),&campaignError) : QVariantList{};
    if (!campaignError.isEmpty()) note(tr("Cloud: campaign queue requires review"),QStringLiteral("warning"));
    if (!pending.isEmpty()) { m_campaignCapabilityPending=true; m_sync.capabilities(QString::number(++m_campaignCapabilitySerial)); }
    else startPull();
}

bool CloudController::syncCycleCurrent() const
{
    return m_ctx.db && m_cycleLog && m_ctx.db->matchesSessionToken(*m_cycleLog) &&
           accountKey()==m_cycleAccount && m_sharedLog==m_cycleSharedLog && m_server==m_cycleServer;
}

void CloudController::startPull()
{
    m_pulling = true;
    m_sync.pull(m_cursor);
}

void CloudController::startPush()
{
    if (!syncCycleCurrent()) {
        m_cycleLog.reset(); finish(tr("Cloud: the log or account changed; sync again"),QStringLiteral("warning")); return;
    }
    m_pushLog=m_ctx.db->sessionToken(); m_pushSnapshots.clear();
    if (!m_pushLog) { finish(tr("Cloud: the log changed; reopen it and sync again"),QStringLiteral("warning")); return; }
    // Preparare i QSO da mandare costa: ognuno e' una lettura dal log piu' la
    // costruzione del record. Facendolo tutto in un colpo, con la coda piena,
    // la finestra restava ferma per secondi — e a chi opera sembra il
    // programma piantato. Si prepara a fette, tornando in mezzo a servire
    // l'interfaccia: ci si mette lo stesso tempo, ma il programma resta vivo.
    m_pushTotal = qMax(m_pushTotal, m_pushSent + queued());
    m_batch = m_ctx.db->dirtyQsos(kBatch);
    m_toPrepare = m_batch;
    m_prepared.clear();
    m_preparedIds.clear();
    prepareSomeAndPush();
}

void CloudController::prepareSomeAndPush()
{
    if (!syncCycleCurrent() || !m_pushLog || !m_ctx.db->matchesSessionToken(*m_pushLog)) {
        m_pushSnapshots.clear(); m_pushLog.reset(); m_cycleLog.reset();
        finish(tr("Cloud: the log changed during upload preparation; sync again"),QStringLiteral("warning")); return;
    }
    // Quanti per fetta: abbastanza da non perdere tempo in giri a vuoto, pochi
    // abbastanza da non far ballare l'interfaccia.
    constexpr int kSlice = 20;
    for (int n = 0; n < kSlice && !m_toPrepare.isEmpty(); ++n) {
        const qint64 id = m_toPrepare.takeFirst();
        const QVariantMap record = m_ctx.db->syncRecord(id);
        if (record.isEmpty())
            continue;
        m_prepared << record;
        m_preparedIds << id;
        m_pushSnapshots.insert(record.value(QStringLiteral("uuid")).toString(),
                               QVariantMap{{QStringLiteral("id"),id},{QStringLiteral("revision"),record.value(QStringLiteral("revision"))},{QStringLiteral("record"),record}});
    }
    if (!m_toPrepare.isEmpty()) {
        // Il resto al prossimo giro: prima lasciamo disegnare.
        QTimer::singleShot(0, this, &CloudController::prepareSomeAndPush);
        return;
    }

    const QVariantList payload = m_prepared;
    QList<qint64> sent = m_preparedIds;
    m_prepared.clear();
    m_preparedIds.clear();
    m_batch = sent;
    // Anche senza QSO in coda ci puo' essere da mandare: un profilo cambiato,
    // il tema, un filtro salvato. Il log non e' solo l'elenco dei collegamenti.
    QVariantList docs = pendingDocs();
    if (m_campaignCapability && m_sharedLog.isEmpty()) {
        QString error;
        const auto campaigns=dxcampaign::pendingPortableDocuments(*m_ctx.db,m_server+QLatin1Char('\n')+accountKey(),&error);
        if (!error.isEmpty()) { finish(tr("Cloud: campaign queue requires review"),QStringLiteral("warning")); return; }
        int room=qMax(0,kBatch-int(payload.size())-int(docs.size()));
        for (const auto& campaign : campaigns) { if (room--<=0) break; docs << campaign; }
    }
    m_docSnapshots.clear();
    for (const QVariant& value : docs) {
        const QVariantMap doc = value.toMap();
        const QString identity = doc.value(QStringLiteral("kind")).toString() + QChar(0)
            + doc.value(QStringLiteral("key")).toString();
        m_docSnapshots.insert(identity, doc);
    }
    if (payload.isEmpty() && docs.isEmpty()) {
        m_lastSync = nowLabel();
        if (!m_ephemeral)
            QSettings().setValue(QStringLiteral("cloud/lastSync"), m_lastSync);
        finish(tr("Cloud: up to date"), QStringLiteral("success"));
        m_sync.status();
        return;
    }
    m_status = payload.isEmpty()
        ? tr("Cloud: sending the station settings…")
        : tr("Cloud: sending %n QSO…", nullptr, static_cast<int>(payload.size()));
    emit changed();
    QVariantList wireDocs;
    for (const auto& value : docs) { auto doc=value.toMap(); doc.remove(QStringLiteral("_localBase")); wireDocs << doc; }
    m_sync.push(payload, wireDocs);
}

bool CloudController::applyPushResults(const QVariantList& results)
{
    if (!m_ctx.db || !m_pushLog) return false;
    m_stalePush = false;
    QSet<QString> seen;
    bool valid=true;
    int conflicts = 0;
    int duplicates = 0;
    for (const QVariant& value : results) {
        const QVariantMap result = value.toMap();
        const QString uuid = result.value(QStringLiteral("uuid")).toString();
        const QString status = result.value(QStringLiteral("status")).toString();
        const auto sent=m_pushSnapshots.value(uuid).toMap();
        const qint64 id=sent.value(QStringLiteral("id")).toLongLong();
        const int revision=sent.value(QStringLiteral("revision")).toInt();
        if (id<=0 || revision<=0 || seen.contains(uuid)) { valid=false; continue; }
        seen.insert(uuid);
        // A stale response did not store this QSO on the server. Keep it dirty;
        // the next pull can apply the newer remote version with local history.
        if (status==QLatin1String("stale")) { m_stalePush=true; valid=false; continue; }
        if (status!=QLatin1String("applied") && status!=QLatin1String("conflict") && status!=QLatin1String("duplicate")) { valid=false; continue; }
        const QString duplicateUuid=status==QLatin1String("duplicate") ? result.value(QStringLiteral("serverUuid")).toString() : QString();
        if (status==QLatin1String("duplicate") && duplicateUuid.isEmpty()) { valid=false; continue; }
        const int serverRevision=result.value(QStringLiteral("revision")).toInt();
        if ((status==QLatin1String("applied") || status==QLatin1String("conflict")) && serverRevision<=0) { valid=false; continue; }
        if (!m_ctx.db->acknowledgeCloudPush(*m_pushLog,id,uuid,revision,serverRevision,duplicateUuid,sent.value(QStringLiteral("record")).toMap())) {
            // A later local edit remains queued; a failure on an unchanged QSO
            // must stop this sync instead of spinning on the same response.
            if (!m_ctx.db->matchesSessionToken(*m_pushLog) || m_ctx.db->syncRecord(id)==sent.value(QStringLiteral("record")).toMap()) valid=false;
            continue;
        }
        if (status==QLatin1String("duplicate")) ++duplicates;
        if (status==QLatin1String("conflict")) ++conflicts;
    }
    if (seen.size()!=m_pushSnapshots.size()) valid=false;
    m_pushSnapshots.clear();
    if (conflicts > 0) {
        note(tr("Cloud: %n conflict(s) resolved, the other version is in the history", nullptr, conflicts),
             QStringLiteral("warning"));
    }
    if (duplicates > 0)
        note(tr("Cloud: %n duplicate(s) recognised", nullptr, duplicates), QStringLiteral("info"));
    return valid;
}

QVariantList CloudController::pendingDocs()
{
    QVariantList docs;
    m_profileSnapshots.clear();
    // In un log condiviso viaggiano solo i QSO: profili, impostazioni e
    // credenziali restano di chi lo tiene (e il server li ignorerebbe).
    if (!m_ctx.db || !m_ctx.db->isOpen() || !m_sharedLog.isEmpty())
        return docs;

    // I profili stazione con una modifica ancora da mandare.
    for (const QVariantMap& profile : m_ctx.db->dirtyProfiles()) {
        docs << profile;
        m_profileSnapshots.insert(profile.value(QStringLiteral("key")).toString(), profile);
    }

    // Le credenziali dei servizi, chiuse: il server ne vede solo i byte.
    const QVariantMap secrets = sealedSecrets();
    if (!secrets.isEmpty())
        docs << secrets;

    // Le impostazioni: un documento solo, con la sua revisione. Si manda quando
    // e' cambiato davvero qualcosa, non a ogni giro. L'impronta si segna solo
    // quando il server conferma: un server piu' vecchio, che i documenti non li
    // conosce, non deve farcele dare per mandate.
    m_settingsSent.clear();
    m_settingsSentValues.clear();
    const QVariantMap current = localSettings();
    const QString fingerprint = settingsFingerprint(current);
    const QString known = m_ctx.db->setting(QStringLiteral("cloud.settingsFingerprint"));
    if (fingerprint != known) {
        const int revision = qMax(1, m_ctx.db->setting(QStringLiteral("cloud.settingsRevision")).toInt() + 1);
        m_settingsSent = fingerprint;
        m_settingsSentValues = current;
        docs << QVariantMap{{QStringLiteral("kind"), QStringLiteral("setting")},
                            {QStringLiteral("key"), QStringLiteral("station")},
                            {QStringLiteral("revision"), revision},
                            {QStringLiteral("data"), current}};
    }
    return docs;
}

bool CloudController::applyDocResults(const QVariantList& results)
{
    if (!m_ctx.db || !m_pushLog)
        return false;
    bool valid = true;
    QSet<QString> seen;
    for (const QVariant& value : results) {
        const QVariantMap result = value.toMap();
        const QString identity = result.value(QStringLiteral("kind")).toString() + QChar(0)
            + result.value(QStringLiteral("key")).toString();
        const auto sent = m_docSnapshots.value(identity).toMap();
        const QString status = result.value(QStringLiteral("status")).toString();
        const int revision = result.value(QStringLiteral("revision")).toInt();
        if (sent.isEmpty() || seen.contains(identity) || revision <= 0
            || revision < sent.value(QStringLiteral("revision")).toInt()
            || (status != QLatin1String("applied") && status != QLatin1String("conflict"))
            || (result.value(QStringLiteral("kind")).toString()==QLatin1String("campaign") &&
                (status!=QLatin1String("applied") || revision!=sent.value(QStringLiteral("revision")).toInt())))
            return false;
        seen.insert(identity);
    }
    if (seen.size() != m_docSnapshots.size()) return false;
    const auto sentDocuments=m_docSnapshots;
    m_docSnapshots.clear();
    const auto saveMetadata = [this](const QVariantMap& updates) {
        QSqlQuery q(m_ctx.db->connection());
        if (!q.exec(QStringLiteral("SAVEPOINT cloud_document_ack"))) return false;
        const auto rollback = [&] {
            QSqlQuery r(m_ctx.db->connection()); r.exec(QStringLiteral("ROLLBACK TO SAVEPOINT cloud_document_ack"));
            r.exec(QStringLiteral("RELEASE SAVEPOINT cloud_document_ack"));
        };
        for (auto it = updates.cbegin(); it != updates.cend(); ++it) {
            q.prepare(QStringLiteral("INSERT INTO app_setting(key,value) VALUES(?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value"));
            q.addBindValue(it.key()); q.addBindValue(it.value().toString());
            if (!q.exec()) { rollback(); return false; }
        }
        if (!q.exec(QStringLiteral("RELEASE SAVEPOINT cloud_document_ack"))) { rollback(); return false; }
        return true;
    };
    QSet<QString> seenProfiles;
    for (const QVariant& value : results) {
        const QVariantMap result = value.toMap();
        const QString kind = result.value(QStringLiteral("kind")).toString();
        const QString key = result.value(QStringLiteral("key")).toString();
        const QString status = result.value(QStringLiteral("status")).toString();
        const int revision = result.value(QStringLiteral("revision")).toInt();
        if (kind == QLatin1String("profile")) {
            if (!m_profileSnapshots.contains(key) || seenProfiles.contains(key)
                || (status != QLatin1String("applied") && status != QLatin1String("conflict"))
                || revision <= 0) {
                valid = false;
                continue;
            }
            seenProfiles.insert(key);
            const QVariantMap sent = m_profileSnapshots.value(key).toMap();
            if (!m_ctx.db->acknowledgeCloudProfile(*m_pushLog, sent, revision)) {
                bool changed = false;
                for (const auto& current : m_ctx.db->dirtyProfiles()) {
                    if (current.value(QStringLiteral("key")).toString() == key && current != sent)
                        changed = true;
                }
                if (!changed) valid = false;
            }
        } else if (kind == QLatin1String("setting")) {
            QVariantMap updates{{QStringLiteral("cloud.settingsRevision"), QString::number(revision)},
                                {QStringLiteral("cloud.settingsFingerprint"), m_settingsSent}};
            if (!m_ephemeral)
                updates.insert(QStringLiteral("cloud.settingsBase"), QString::fromUtf8(
                    QJsonDocument(QJsonObject::fromVariantMap(m_settingsSentValues)).toJson(QJsonDocument::Compact)));
            if (!saveMetadata(updates)) valid = false;
            else { m_settingsSent.clear(); m_settingsSentValues.clear(); }
        } else if (kind == QLatin1String("secret")) {
            const QVariantMap updates{{QStringLiteral("cloud.secretsRevision"), QString::number(revision)},
                                      {QStringLiteral("cloud.secretsFingerprint"), m_secretsSent}};
            if (!saveMetadata(updates)) valid = false;
            else m_secretsSent.clear();
        } else if (kind == QLatin1String("campaign")) {
            const auto sent=sentDocuments.value(kind+QChar(0)+key).toMap();
            QString error;
            if (!dxcampaign::acknowledgePortableDocument(*m_ctx.db,sent,m_server+QLatin1Char('\n')+accountKey(),&error)) valid=false;
        }
    }
    if (seenProfiles.size() != m_profileSnapshots.size()) valid = false;
    m_profileSnapshots.clear();
    return valid;
}

QVariantMap CloudController::localSettings() const
{
    QSettings s;
    return cloudsettings::collect(s, [this](qint64 id) -> QString {
        if (!m_ctx.db || !m_ctx.db->isOpen())
            return {};
        const auto profile = m_ctx.db->stationProfile(id);
        return profile ? profile->uuid : QString();
    });
}

qint64 CloudController::profileIdForUuid(const QString& uuid) const
{
    if (uuid.isEmpty() || !m_ctx.db || !m_ctx.db->isOpen())
        return 0;
    for (const core::StationProfile& p : m_ctx.db->stationProfiles(false)) {
        if (p.uuid == uuid)
            return p.id;
    }
    return 0;
}

QString CloudController::settingsFingerprint(const QVariantMap& values)
{
    return cloudsettings::fingerprint(values);
}

bool CloudController::applyRemoteSettings(const QVariantMap& document)
{
    const int revision = document.value(QStringLiteral("revision")).toInt();
    const int known = m_ctx.db ? m_ctx.db->setting(QStringLiteral("cloud.settingsRevision")).toInt() : 0;
    if (revision <= known || document.value(QStringLiteral("data")).toMap().isEmpty())
        return false;

    QSettings s;
    const QVariantMap remote = document.value(QStringLiteral("data")).toMap();
    const QVariantMap base = settingsBase();
    const bool haveBase = !base.isEmpty();
    m_pendingSettings = cloudsettings::preview(s, remote, haveBase ? &base : nullptr);
    if (m_pendingSettings.isEmpty()) {
        // No applicable change needs confirmation. Keep the revision so this
        // document does not stop every subsequent download.
        m_ctx.db->setSetting(QStringLiteral("cloud.settingsRevision"), QString::number(revision));
        return false;
    }
    m_pendingSettingsDocument = document;
    m_pendingSettingsLog = m_cycleLog;
    m_pendingSettingsAccount = accountKey();
    m_status = tr("Cloud: settings waiting for confirmation (%n change(s))", nullptr,
                  m_pendingSettings.size());
    emit changed();
    return false;
}

bool CloudController::applyRemoteSettingsNow(const QVariantMap& document)
{
    if (!m_ctx.db)
        return false;
    const int revision = document.value(QStringLiteral("revision")).toInt();
    const int known = m_ctx.db->setting(QStringLiteral("cloud.settingsRevision")).toInt();
    if (revision <= known)
        return false;   // le nostre sono uguali o piu' nuove

    QSettings s;
    const QVariantMap remote = document.value(QStringLiteral("data")).toMap();
    // La base: com'erano le impostazioni l'ultima volta che qui e sul Cloud
    // erano uguali. Chi viene da una versione che non la teneva ancora ne fa
    // senza: se qui c'e' qualcosa di non mandato, vince tutto quello di qui;
    // se no arriva tutto.
    QVariantMap base = settingsBase();
    const bool haveBase = !base.isEmpty();
    const bool unsentHere = settingsFingerprint(localSettings())
                            != m_ctx.db->setting(QStringLiteral("cloud.settingsFingerprint"));
    if (!haveBase && !unsentHere)
        base = localSettings();
    QStringList kept;
    // Un collegamento di passaggio (le prove da riga di comando) non deve
    // riscrivere le impostazioni della stazione vera: si conta e basta.
    const int written = cloudsettings::apply(
        s, remote, m_ephemeral, [this](const QString& uuid) { return profileIdForUuid(uuid); },
        &base, &kept);

    m_ctx.db->setSetting(QStringLiteral("cloud.settingsRevision"), QString::number(revision));
    if (m_ephemeral)
        return written > 0;
    // La base nuova e' quello che e' arrivato, tranne le chiavi tenute: quelle
    // restano "cambiate qui" finche' non partono.
    QVariantMap next = haveBase ? settingsBase() : QVariantMap{};
    for (auto it = remote.cbegin(); it != remote.cend(); ++it) {
        if (!kept.contains(it.key()) || !next.contains(it.key()))
            next.insert(it.key(), it.value());
    }
    storeSettingsBase(next);
    // Con qualcosa tenuto qui l'impronta resta quella di lassu': al prossimo
    // giro le impostazioni di qui partono. Senza, qui e lassu' sono uguali.
    m_ctx.db->setSetting(QStringLiteral("cloud.settingsFingerprint"),
                         settingsFingerprint(kept.isEmpty() ? localSettings() : remote));
    if (!kept.isEmpty())
        note(tr("Cloud: %n setting(s) changed here kept (they go up at the next sync)", nullptr,
                int(kept.size())), QStringLiteral("info"));
    return written > 0;
}

void CloudController::applyPendingSettings()
{
    if (m_pendingSettingsDocument.isEmpty())
        return;
    if (!m_ctx.db || !m_pendingSettingsLog || !m_ctx.db->matchesSessionToken(*m_pendingSettingsLog)
        || accountKey() != m_pendingSettingsAccount) {
        m_pendingSettings.clear(); m_pendingSettingsDocument.clear(); m_pendingSettingsLog.reset();
        finish(tr("Cloud: the log or account changed; download settings again"), QStringLiteral("warning"));
        return;
    }
    const int revision = m_pendingSettingsDocument.value(QStringLiteral("revision")).toInt();
    const bool settingsChanged = applyRemoteSettingsNow(m_pendingSettingsDocument);
    if (revision > 0 && m_ctx.db->setting(QStringLiteral("cloud.settingsRevision")).toInt() < revision) {
        finish(tr("Cloud: could not save the settings decision; try again"), QStringLiteral("warning"));
        return;
    }
    m_pendingSettings.clear();
    m_pendingSettingsDocument.clear();
    m_pendingSettingsLog.reset();
    if (settingsChanged) {
        note(tr("Cloud: settings updated from another device"), QStringLiteral("success"));
        emit settingsApplied();
    }
    emit changed();
}

void CloudController::discardPendingSettings()
{
    if (m_pendingSettingsDocument.isEmpty())
        return;
    if (!m_ctx.db || !m_pendingSettingsLog || !m_ctx.db->matchesSessionToken(*m_pendingSettingsLog)
        || accountKey() != m_pendingSettingsAccount) {
        m_pendingSettings.clear(); m_pendingSettingsDocument.clear(); m_pendingSettingsLog.reset();
        finish(tr("Cloud: the log or account changed; download settings again"), QStringLiteral("warning"));
        return;
    }
    const int revision = m_pendingSettingsDocument.value(QStringLiteral("revision")).toInt();
    if (revision > 0)
        m_ctx.db->setSetting(QStringLiteral("cloud.settingsRevision"), QString::number(revision));
    if (revision > 0 && m_ctx.db->setting(QStringLiteral("cloud.settingsRevision")).toInt() < revision) {
        finish(tr("Cloud: could not save the settings decision; try again"), QStringLiteral("warning"));
        return;
    }
    m_pendingSettings.clear();
    m_pendingSettingsDocument.clear();
    m_pendingSettingsLog.reset();
    m_status = tr("Cloud: remote settings discarded on this device");
    emit changed();
}

QVariantMap CloudController::settingsBase() const
{
    if (!m_ctx.db)
        return {};
    const QString raw = m_ctx.db->setting(QStringLiteral("cloud.settingsBase"));
    return QJsonDocument::fromJson(raw.toUtf8()).object().toVariantMap();
}

void CloudController::storeSettingsBase(const QVariantMap& values)
{
    if (!m_ctx.db || m_ephemeral)
        return;
    m_ctx.db->setSetting(QStringLiteral("cloud.settingsBase"),
                         QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(values))
                                               .toJson(QJsonDocument::Compact)));
}

// ── La cassaforte dei servizi ─────────────────────────────────────────────────
//
// Le password di QRZ, LoTW, eQSL, Club Log, HamQTH, HamAlert stanno nel
// portachiavi del sistema. Perche' anche il secondo computer le abbia senza
// riscriverle a mano, viaggiano — ma chiuse qui dentro, con una chiave che
// nasce dalla password del Cloud. Al server arriva un blocco di byte che senza
// quella password non si apre: e' l'unico modo onesto di mandarle.

bool CloudController::syncSecrets() const
{
    return QSettings().value(QStringLiteral("cloud/syncSecrets"), true).toBool();
}

void CloudController::requestQsoCloudHistory(qint64 qsoId, qint64 afterId)
{
    if (m_historyBusy) return;
    const auto log = m_ctx.db ? m_ctx.db->sessionToken() : std::nullopt;
    const auto meta = log ? m_ctx.db->meta(qsoId) : std::nullopt;
    if (!meta || meta->uuid.isEmpty() || m_token.isEmpty() || afterId < 0) {
        m_qsoCloudHistory = {{QStringLiteral("error"), tr("Cloud: sign in and select a QSO to view its history")}};
        emit qsoCloudHistoryChanged(); return;
    }
    m_historyLog = log; m_historyQsoId = qsoId; m_historyUuid = meta->uuid; m_historyAccount = accountKey();
    m_historyBusy = true;
    m_qsoCloudHistory = {{QStringLiteral("uuid"), meta->uuid}, {QStringLiteral("busy"), true}};
    emit qsoCloudHistoryChanged();
    m_sync.qsoHistory(meta->uuid, afterId);
}

QVariantMap CloudController::campaignConflict() const
{
    if (!m_ctx.db || !m_campaignConflictLog || !m_ctx.db->matchesSessionToken(*m_campaignConflictLog)
        || accountKey() != m_campaignConflictAccount || m_server != m_campaignConflictServer || !linked()) return {};
    const auto local = dxcampaign::load(*m_ctx.db, m_campaignConflict.value(QStringLiteral("id")).toString());
    if (!local || local->revision != m_campaignConflict.value(QStringLiteral("localRevision")).toInt()) return {};
    return m_campaignConflict;
}

void CloudController::resolveCampaignConflict(bool keepLocal)
{
    if (m_busy || m_token.isEmpty()) return;
    if (campaignConflict().isEmpty() || !m_campaignConflictLog) {
        if (!m_campaignConflict.isEmpty()) {
            m_campaignConflict.clear();
            m_campaignConflictLog.reset();
            finish(tr("Cloud: campaign changed or could not be saved; sync and review again"), QStringLiteral("warning"));
        }
        return;
    }
    m_cycleLog = m_campaignConflictLog;
    m_cycleAccount = accountKey();
    m_cycleSharedLog = m_sharedLog;
    m_campaignKeepLocal = keepLocal;
    m_campaignScanCursor = m_ctx.db->syncState(accountKey()).value(QStringLiteral("cursor")).toLongLong();
    m_verifyCampaignConflict = true;
    m_busy = true;
    m_pulling = true;
    m_status = tr("Cloud: checking the remote campaign…");
    emit changed();
    m_sync.pull(m_campaignScanCursor);
}

QVariantMap CloudController::remoteDeletionConflict() const
{
    if (!m_ctx.db || !m_remoteDeletionLog || !m_ctx.db->matchesSessionToken(*m_remoteDeletionLog)
        || accountKey() != m_remoteDeletionAccount) return {};
    return m_remoteDeletion;
}

void CloudController::resolveRemoteDeletion(bool keepLocal)
{
    const QVariantMap conflict = remoteDeletionConflict();
    if (conflict.isEmpty() || m_busy || m_token.isEmpty()) return;
    // Re-read from the last applied cursor. Other pages are scanned without
    // applying them; the original cursor remains unchanged until a real sync.
    m_cycleLog = m_remoteDeletionLog; m_cycleAccount = accountKey(); m_cycleSharedLog = m_sharedLog;
    m_deleteKeepLocal = keepLocal; m_deleteScanCursor = m_cursor;
    m_verifyRemoteDeletion = true; m_busy = true; m_pulling = true;
    m_status = tr("Cloud: checking the remote deletion…"); emit changed();
    m_sync.pull(m_deleteScanCursor);
}

QString CloudController::passwordImportKey() const
{
    return QStringLiteral("cloud.passwordImportPending.") + QString::fromLatin1(
        QCryptographicHash::hash(accountKey().toUtf8(), QCryptographicHash::Sha256).toHex());
}

bool CloudController::passwordImportPending() const
{
    return !m_secretApplyInFlight && m_ctx.db && m_ctx.db->isOpen()
        && !m_ctx.db->setting(passwordImportKey()).isEmpty();
}

void CloudController::retryPasswordImport()
{
    if (!passwordImportPending() || m_busy) return;
    const QString pending = m_ctx.db->setting(passwordImportKey());
    const int allowedRevision = pending.section(QLatin1Char(':'), 0, 0).toInt();
    const QString allowedFingerprint = pending.section(QLatin1Char(':'), 1, 1);
    const auto allowedLog = m_ctx.db->sessionToken();
    if (allowedRevision <= 0 || !allowedLog) return;
    m_ctx.db->setSetting(passwordImportKey(), QStringLiteral(""));
    if (!m_ctx.db->setting(passwordImportKey()).isEmpty()) {
        finish(tr("Cloud: cannot reset the password import; try again"), QStringLiteral("warning"));
        return;
    }
    m_passwordImportAllowedRevision = allowedRevision;
    m_passwordImportAllowedKey = passwordImportKey();
    m_passwordImportAllowedFingerprint = allowedFingerprint;
    m_passwordImportAllowedLog = allowedLog;
    finish(tr("Cloud: password import ready to retry; sync again"), QStringLiteral("info"));
}

void CloudController::setSyncSecrets(bool on)
{
    if (on == syncSecrets())
        return;
    if (on && m_busy) {
        note(tr("Cloud: wait for the current sync before enabling password sync"), QStringLiteral("warning"));
        emit changed();
        return;
    }
    if (on && m_ctx.db && m_ctx.db->isOpen()) {
        // Disabled devices may have skipped encrypted documents. Replay from
        // the start rather than permanently missing those credentials.
        if (!m_ctx.db->setSyncState(accountKey(), {{QStringLiteral("cursor"), QStringLiteral("0")}})) {
            finish(tr("Cloud: cannot enable password sync; cursor could not be reset"), QStringLiteral("warning"));
            return;
        }
        m_cursor = 0;
    }
    QSettings().setValue(QStringLiteral("cloud/syncSecrets"), on);
    if (on)
        readSecrets();
    else
        m_secrets.clear();
    emit changed();
}

bool CloudController::vaultAvailable() const
{
    return core::vault::available();
}

void CloudController::unlockVault(const QString& password)
{
    if (!linked()) {
        finish(tr("Cloud: sign in first"), QStringLiteral("warning"));
        return;
    }
    makeVaultKey(password);
    if (m_vaultKey.isEmpty()) {
        finish(tr("Cloud: the vault did not open"), QStringLiteral("warning"));
        return;
    }
    // La chiave e' giusta se quello che c'e' sul server si apre; se sul server
    // non c'e' ancora niente, e' il primo dispositivo e va bene cosi'.
    if (m_ctx.credentials) {
        m_ctx.credentials->save(kVaultService, m_callsign,
                                QString::fromLatin1(m_vaultKey.toBase64()));
    }
    readSecrets();
    emit changed();
    note(tr("Cloud: vault open on this device"), QStringLiteral("success"));
    syncNow();
}

void CloudController::makeVaultKey(const QString& password)
{
    // Un collegamento di passaggio (le prove da riga di comando) non apre la
    // cassaforte della stazione vera: senza chiave, dal portachiavi non si
    // legge niente e non parte niente.
    if (m_ephemeral || password.isEmpty() || !core::vault::available())
        return;
    m_vaultKey = core::vault::deriveKey(password, m_callsign);
}

void CloudController::loadVaultKey()
{
    if (m_ephemeral || !core::vault::available())
        return;
    if (!m_ctx.credentials || !m_ctx.credentials->hasSecret(kVaultService))
        return;
    m_ctx.credentials->readSecret(kVaultService, [this](const QString& stored, const QString&) {
        if (stored.isEmpty())
            return;
        m_vaultKey = QByteArray::fromBase64(stored.toLatin1());
        readSecrets();
        emit changed();
    });
}

void CloudController::readSecrets()
{
    if (!m_ctx.credentials || m_vaultKey.isEmpty() || !syncSecrets())
        return;
    for (const core::CredentialService& service : core::CredentialStore::knownServices()) {
        // Il token di questo dispositivo e la chiave della cassaforte non
        // viaggiano: il primo e' di questa macchina, la seconda si rifa' dalla
        // password.
        if (service.id == QLatin1String("cloud") || service.id == kVaultService)
            continue;
        if (!m_ctx.credentials->hasSecret(service.id))
            continue;
        const QString account = m_ctx.credentials->account(service.id);
        m_ctx.credentials->readSecret(service.id, [this, id = service.id, account](const QString& secret,
                                                                                   const QString&) {
            if (secret.isEmpty())
                return;
            m_secrets.insert(id, QVariantMap{{QStringLiteral("account"), account},
                                             {QStringLiteral("secret"), secret}});
        });
    }
}

QVariantMap CloudController::sealedSecrets()
{
    m_secretsSent.clear();
    if (m_secrets.isEmpty() || m_vaultKey.isEmpty() || !m_ctx.db || !syncSecrets())
        return {};

    const QByteArray plain = QJsonDocument(QJsonObject::fromVariantMap(m_secrets))
                                 .toJson(QJsonDocument::Compact);
    // L'impronta e' del contenuto, non del blocco chiuso: ogni chiusura ha il
    // suo nonce e sarebbe diversa ogni volta.
    const QString fingerprint = QString::fromLatin1(
        QCryptographicHash::hash(plain, QCryptographicHash::Sha256).toHex());
    if (fingerprint == m_ctx.db->setting(QStringLiteral("cloud.secretsFingerprint")))
        return {};

    const QString sealed = core::vault::seal(m_vaultKey, plain);
    if (sealed.isEmpty())
        return {};

    m_secretsSent = fingerprint;
    const int revision = qMax(1, m_ctx.db->setting(QStringLiteral("cloud.secretsRevision")).toInt() + 1);
    return QVariantMap{{QStringLiteral("kind"), QStringLiteral("secret")},
                       {QStringLiteral("key"), QStringLiteral("vault")},
                       {QStringLiteral("revision"), revision},
                       {QStringLiteral("data"), QVariantMap{{QStringLiteral("alg"),
                                                             QStringLiteral("aes-256-gcm")},
                                                            {QStringLiteral("sealed"), sealed}}}};
}

CloudController::SecretApplyResult CloudController::applyRemoteSecrets(const QVariantMap& document)
{
    if (!syncSecrets()) return SecretApplyResult::Skipped;
    if (passwordImportPending()) {
        note(tr("Cloud: review the interrupted password import before retrying"), QStringLiteral("warning"));
        return SecretApplyResult::Failed;
    }
    if (!m_ctx.db || !m_ctx.credentials)
        return SecretApplyResult::Failed;
    const int revision = document.value(QStringLiteral("revision")).toInt();
    const int known = m_ctx.db->setting(QStringLiteral("cloud.secretsRevision")).toInt();
    if (revision <= 0) return SecretApplyResult::Failed;
    if (revision <= known)
        return SecretApplyResult::Skipped;

    if (m_vaultKey.isEmpty()) {
        note(tr("Cloud: the service passwords are waiting for you to sign in on this device"),
             QStringLiteral("info"));
        return SecretApplyResult::Failed;
    }
    const QString sealed = document.value(QStringLiteral("data")).toMap()
                               .value(QStringLiteral("sealed")).toString();
    const QString sealedFingerprint = QString::fromLatin1(
        QCryptographicHash::hash(sealed.toUtf8(), QCryptographicHash::Sha256).toHex());
    const auto plain = core::vault::unseal(m_vaultKey, sealed);
    if (!plain) {
        // Chiave sbagliata (la password del Cloud e' cambiata) o blocco toccato:
        // non si indovina, si dice.
        note(tr("Cloud: the service passwords did not open with this password"),
             QStringLiteral("warning"));
        return SecretApplyResult::Failed;
    }

    QJsonParseError parseError;
    const QJsonDocument parsed = QJsonDocument::fromJson(*plain, &parseError);
    if (parseError.error != QJsonParseError::NoError || !parsed.isObject())
        return SecretApplyResult::Failed;
    const QVariantMap arrived = parsed.object().toVariantMap();
    QVariantMap toWrite;
    for (auto it = arrived.cbegin(); it != arrived.cend(); ++it) {
        const QVariantMap entry = it.value().toMap();
        const QString secret = entry.value(QStringLiteral("secret")).toString();
        if (secret.isEmpty()) continue;
        if (it.key() == QLatin1String("cloud") || it.key() == kVaultService)
            return SecretApplyResult::Failed;
        if (m_secrets.value(it.key()).toMap() != entry) toWrite.insert(it.key(), entry);
    }
    const QString fingerprint = QString::fromLatin1(QCryptographicHash::hash(*plain, QCryptographicHash::Sha256).toHex());
    if (m_ephemeral || toWrite.isEmpty()) {
        m_ctx.db->setSetting(QStringLiteral("cloud.secretsFingerprint"), fingerprint);
        if (m_ctx.db->setting(QStringLiteral("cloud.secretsFingerprint")) != fingerprint)
            return SecretApplyResult::Failed;
        m_ctx.db->setSetting(QStringLiteral("cloud.secretsRevision"), QString::number(revision));
        if (m_ctx.db->setting(QStringLiteral("cloud.secretsRevision")).toInt() < revision)
            return SecretApplyResult::Failed;
        if (!m_ephemeral) m_secrets = arrived;
        return toWrite.isEmpty() ? SecretApplyResult::Skipped : SecretApplyResult::Updated;
    }
    if (m_secretApplyInFlight || !m_cycleLog) return SecretApplyResult::Failed;
    bool couldReplaceLocal = false;
    for (auto it = toWrite.cbegin(); it != toWrite.cend(); ++it) {
        if (m_ctx.credentials->hasSecret(it.key()) || !m_secrets.value(it.key()).toMap().isEmpty()) {
            couldReplaceLocal = true;
            break;
        }
    }
    const bool allowed = m_passwordImportAllowedRevision == revision
        && m_passwordImportAllowedFingerprint == sealedFingerprint
        && m_passwordImportAllowedKey == passwordImportKey() && m_passwordImportAllowedLog
        && m_ctx.db->matchesSessionToken(*m_passwordImportAllowedLog);
    if (couldReplaceLocal && !allowed) {
        const QString pendingKey = passwordImportKey(), pendingValue = QString::number(revision) + QLatin1Char(':') + sealedFingerprint;
        m_ctx.db->setSetting(pendingKey, pendingValue);
        if (m_ctx.db->setting(pendingKey) != pendingValue) return SecretApplyResult::Failed;
        note(tr("Cloud: remote passwords may replace local passwords; review before retrying"), QStringLiteral("warning"));
        emit changed();
        return SecretApplyResult::Failed;
    }
    struct Batch { int remaining; bool failed{false}; QVariantMap arrived; QHash<QString, quint64> generations; };
    auto batch = std::make_shared<Batch>(); batch->remaining = toWrite.size(); batch->arrived = arrived;
    const auto log = *m_cycleLog;
    const QString account = accountKey(), shared = m_sharedLog, token = m_token, pendingKey = passwordImportKey();
    const QString pendingValue = QString::number(revision) + QLatin1Char(':') + sealedFingerprint;
    m_ctx.db->setSetting(pendingKey, pendingValue);
    if (m_ctx.db->setting(pendingKey) != pendingValue) return SecretApplyResult::Failed;
    m_secretApplyInFlight = true;
    emit changed();
    for (auto it = toWrite.cbegin(); it != toWrite.cend(); ++it)
        batch->generations.insert(it.key(), m_ctx.credentials->generation(it.key()) + 1);
    QPointer<CloudController> self(this);
    for (auto it = toWrite.cbegin(); it != toWrite.cend(); ++it) {
        const QVariantMap entry = it.value().toMap();
        m_ctx.credentials->saveWithCallback(it.key(), entry.value(QStringLiteral("account")).toString(),
            entry.value(QStringLiteral("secret")).toString(),
            [self, batch, log, account, shared, token, revision, fingerprint, pendingKey, pendingValue](bool ok) {
                if (!self) return;
                batch->failed |= !ok;
                if (--batch->remaining != 0) return;
                self->m_secretApplyInFlight = false;
                emit self->changed();
                if (!self->m_ctx.credentials) batch->failed = true;
                else for (auto it = batch->generations.cbegin(); it != batch->generations.cend(); ++it)
                    if (self->m_ctx.credentials->generation(it.key()) != it.value()) batch->failed = true;
                if (batch->failed || !self->m_ctx.db || !self->m_ctx.db->matchesSessionToken(log)
                    || self->accountKey() != account || self->m_sharedLog != shared || self->m_token != token
                    || !self->syncSecrets()) {
                    self->note(self->tr("Cloud: service passwords were not fully saved; sync again"), QStringLiteral("warning"));
                    return;
                }
                self->m_ctx.db->setSetting(QStringLiteral("cloud.secretsFingerprint"), fingerprint);
                if (self->m_ctx.db->setting(QStringLiteral("cloud.secretsFingerprint")) != fingerprint) {
                    self->note(self->tr("Cloud: password sync state could not be saved; sync again"), QStringLiteral("warning"));
                    return;
                }
                self->m_ctx.db->setSetting(QStringLiteral("cloud.secretsRevision"), QString::number(revision));
                if (self->m_ctx.db->setting(QStringLiteral("cloud.secretsRevision")).toInt() < revision) {
                    self->note(self->tr("Cloud: password sync state could not be saved; sync again"), QStringLiteral("warning"));
                    return;
                }
                if (self->m_ctx.db->setting(pendingKey) != pendingValue) return;
                self->m_ctx.db->setSetting(pendingKey, QStringLiteral(""));
                if (!self->m_ctx.db->setting(pendingKey).isEmpty()) {
                    self->note(self->tr("Cloud: password import checkpoint could not be cleared"), QStringLiteral("warning"));
                    emit self->changed();
                    return;
                }
                self->m_secrets = batch->arrived;
                self->m_passwordImportAllowedRevision = 0;
                self->m_passwordImportAllowedKey.clear();
                self->m_passwordImportAllowedFingerprint.clear();
                self->m_passwordImportAllowedLog.reset();
                emit self->changed();
                self->note(self->tr("Cloud: service passwords saved; sync again"), QStringLiteral("info"));
            });
    }
    // The pull must retain its cursor until the asynchronous writes complete.
    return SecretApplyResult::Failed;
}

void CloudController::qsoLogged()
{
    if (!m_token.isEmpty() && m_autoMode == QLatin1String("qso"))
        m_afterQso.start();
}

// ── Dov'e' la stazione adesso ─────────────────────────────────────────────────
//
// La frequenza cambia a ogni giro di VFO: mandarla come si manda un QSO
// significherebbe svegliare gli altri dispositivi cento volte al minuto. Va per
// la sua strada — un POST che non aspetta risposta, niente cursore, niente
// storia — e con misura: al massimo ogni venti secondi, ma subito se cambia
// qualcosa che si vede.

void CloudController::clientStateChanged(const QVariantMap& state)
{
    // Vale anche per un collegamento di passaggio: la frequenza non si scrive da
    // nessuna parte qui, va al server che si sta provando e basta.
    if (m_token.isEmpty())
        return;
    m_presence = state;

    auto same = [this](const char* key) {
        return m_presence.value(QLatin1String(key)) == m_presenceSent.value(QLatin1String(key));
    };
    const bool worthSaying = m_presenceSent.isEmpty()
        || !same("band") || !same("mode") || !same("transmitting") || !same("dxCall");

    if (worthSaying) {
        m_presenceTimer.stop();
        m_sync.reportPresence(m_presence);
        m_presenceSent = m_presence;
        // Da qui in poi, per venti secondi, il resto aspetta.
        m_presenceTimer.start();
        return;
    }
    if (!m_presenceTimer.isActive())
        m_presenceTimer.start();
}

} // namespace decolog::app
