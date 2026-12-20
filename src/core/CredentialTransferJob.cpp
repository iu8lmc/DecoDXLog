#include "core/CredentialTransferJob.h"
#include "core/CredentialStore.h"
#include "core/FileIdentity.h"
#include "core/LogDatabase.h"
#include "core/SettingsTransfer.h"
#include "core/SecretVault.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QSettings>
#include <QTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QCryptographicHash>

namespace decolog::core {
namespace {
QJsonObject clusterSource(const QString& id)
{
    QSettings settings; settings.sync();
    if (settings.status()!=QSettings::NoError) return {};
    const auto doc=QJsonDocument::fromJson(settings.value(QStringLiteral("cluster/sources")).toString().toUtf8());
    if (!doc.isArray()) return {};
    QJsonObject result; int matches=0;
    for (const auto& value : doc.array()) {
        const auto row=value.toObject();
        if (row.value("id").toString()==id) { result=row; ++matches; }
    }
    return matches==1 ? result : QJsonObject();
}
}
CredentialTransferJob::CredentialTransferJob(CredentialStore* store, LogDatabase* db, QObject* parent)
    : QObject(parent), m_store(store), m_db(db) {}
bool CredentialTransferJob::available() const { return m_store && m_store->available() && vault::available(); }

bool CredentialTransferJob::currentLogMatches() const
{
    return m_db && m_db->isOpen() && m_db->path()==m_logPath && m_db->identity()==m_logIdentity
        && m_db->openGeneration()==m_logGeneration && m_db->fileIdentityMatchesOpen();
}
bool CredentialTransferJob::profileMatches(const Task& task) const
{
    if (task.service==QLatin1String("cluster-node") || task.service==QLatin1String("cluster-commands")) {
        const auto row=clusterSource(task.sourceId);
        return !row.isEmpty() && task.target==QStringLiteral("cluster:")+task.sourceId
            && row.value("host").toString().trimmed().compare(task.sourceHost,Qt::CaseInsensitive)==0
            && row.value("port").toInt(-1)==task.sourcePort
            && row.value("login").toString().trimmed()==task.sourceLogin
            && row.value("type").toString()==task.sourceType;
    }
    if (task.profileUuid.isEmpty()) return task.target==task.service;
    const auto id=CredentialStore::profileOf(task.target);
    const auto profile=m_db->stationProfile(id);
    return id>0 && profile && !profile->deleted && profile->uuid==task.profileUuid;
}
bool CredentialTransferJob::exportTaskMatches(const Task& task) const
{
    if (task.service==QLatin1String("clublog-legacy-apikey") && !task.commandSnapshot.isEmpty()) {
        QSettings settings; settings.sync();
        return settings.status()==QSettings::NoError && !task.commandSnapshot.isEmpty()
            && settings.value(QStringLiteral("qsl/clubLogApiKey")).toString()==task.commandSnapshot;
    }
    if (task.service==QLatin1String("cluster-commands"))
        return profileMatches(task) && clusterSource(task.sourceId).value("commands").toString()==task.commandSnapshot;
    return profileMatches(task) && m_store->hasSecret(task.target)
        && m_store->generation(task.target)==task.generation && m_store->account(task.target)==task.account
        && (task.service!=QLatin1String("cluster-node")
            || m_store->clusterBindingMatches(task.target,clusterSource(task.sourceId).toVariantMap()));
}
QByteArray CredentialTransferJob::exportInventory() const
{
    if (!currentLogMatches()) return {};
    QSettings settings; settings.sync(); if (settings.status()!=QSettings::NoError) return {};
    QJsonObject metadata;
    settings.beginGroup(QStringLiteral("credentials"));
    for (const auto& group : settings.childGroups()) {
        // Unknown groups can make a complete export incomplete too, including
        // one added while a keychain read is in flight.
        if (group==QLatin1String("cloud")) continue;
        const auto prefix=group+QLatin1Char('/');
        metadata.insert(group,QJsonObject{{"stored",settings.value(prefix+"stored",false).toBool()},
                                          {"pending",settings.value(prefix+"replacementPending",false).toBool()},
                                          {"account",settings.value(prefix+"account").toString()},
                                          {"endpoint",QJsonObject::fromVariantMap(settings.value(prefix+"endpointBinding").toMap())}});
    }
    settings.endGroup();
    QJsonArray profiles;
    for (const auto& profile : m_db->stationProfiles(false))
        profiles.append(QJsonObject{{"id",QString::number(profile.id)},{"uuid",profile.uuid}});
    QJsonObject snapshot{{"credentials",metadata},{"profiles",profiles},
                         {"legacyClubLogApiKey",settings.value(QStringLiteral("qsl/clubLogApiKey")).toString()},
                         {"sources",settings.value(QStringLiteral("cluster/sources")).toString()}};
    return QCryptographicHash::hash(QJsonDocument(snapshot).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256);
}
bool CredentialTransferJob::destinationSafe(const QString& path) const
{
    const QFileInfo target(path);
    if (path.isEmpty() || target.isDir() || target.isSymLink()) return false;
    QSettings librarySettings;
    if (settingstransfer::protectedKnownLogDestination(librarySettings,path)) return false;
    const QString absolute=target.absoluteFilePath();
    const auto identity=fileidentity::read(path);
    QStringList protectedPaths{QSettings().fileName()};
    for (const QString& suffix : {QString(),QStringLiteral("-wal"),QStringLiteral("-shm"),QStringLiteral("-journal")})
        protectedPaths.append(m_logPath+suffix);
    for (const QString& protectedPath : protectedPaths) {
        if (protectedPath.isEmpty()) continue;
        const QFileInfo protectedFile(protectedPath);
        if (absolute==protectedFile.absoluteFilePath()
            || (!identity.isEmpty() && identity==fileidentity::read(protectedPath))) return false;
    }
    return true;
}
void CredentialTransferJob::finish(bool ok, const QString& message)
{
    for (auto& entry : m_entries) entry.secret.fill(QChar('\0'));
    for (auto& task : m_tasks) task.commandSnapshot.fill(QChar('\0'));
    m_entries.clear(); m_tasks.clear(); m_password.fill(QChar('\0')); m_password.clear();
    m_busy=false; m_message=message; emit changed(); emit finished(ok,message);
}
void CredentialTransferJob::exportFile(const QUrl& file, const QString& password)
{
    startExport(file,password,false);
}
void CredentialTransferJob::exportAvailableFile(const QUrl& file, const QString& password)
{
    startExport(file,password,true);
}
void CredentialTransferJob::startExport(const QUrl& file, const QString& password, bool allowIncomplete)
{
    if (m_busy) return;
    m_logPath=m_db ? m_db->path() : QString(); m_logIdentity=m_db ? m_db->identity() : QString();
    m_logGeneration=m_db ? m_db->openGeneration() : 0;
    if (!m_store || !m_store->available() || !currentLogMatches() || !file.isLocalFile()
        || !destinationSafe(file.toLocalFile()) || password.size()<12) {
        finish(false,tr("Open a saved log, choose a safe local file and use a password of at least 12 characters.")); return;
    }
    m_tasks.clear(); m_entries.clear();
    m_exportInventory=exportInventory();
    if (m_exportInventory.isEmpty()) { finish(false,tr("Cannot read credential settings; no file was written.")); return; }
    QSet<QString> unavailable, profileTargets, knownTargets;
    auto add=[this,&unavailable](const QString& service,const QString& uuid,const QString& target) {
        if (m_store->hasSecret(target)) m_tasks.append({service,target,uuid,m_store->account(target),m_store->generation(target)});
        else if (m_store->hasStoredOrPending(target)) unavailable.insert(target);
    };
    for (const auto& service : CredentialStore::knownServices()) {
        knownTargets.insert(service.id);
        if (service.id==QLatin1String("cloud")) continue;
        add(service.id,{},service.id);
        if (CredentialStore::profileServiceBases().contains(service.id))
            for (const auto& profile : m_db->stationProfiles(false)) {
                const auto target=CredentialStore::profileService(service.id,profile.id);
                profileTargets.insert(target);
                if (profile.uuid.trimmed().isEmpty() && m_store->hasStoredOrPending(target)) unavailable.insert(target);
                else add(service.id,profile.uuid,target);
            }
    }
    const QString secureLegacy=QStringLiteral("clublog-legacy-apikey");
    knownTargets.insert(secureLegacy);
    if (m_store->hasSecret(secureLegacy)) add(secureLegacy,{},secureLegacy);
    else if (m_store->hasStoredOrPending(secureLegacy)) unavailable.insert(secureLegacy);
    QSettings settings; settings.sync(); settings.beginGroup(QStringLiteral("credentials"));
    const auto groups=settings.childGroups(); settings.endGroup();
    if (settings.status()!=QSettings::NoError) { finish(false,tr("Cannot read credential settings; no file was written.")); return; }
    const auto legacyKey=settings.value(QStringLiteral("qsl/clubLogApiKey")).toString();
    if (!legacyKey.trimmed().isEmpty()) {
        // A personal token must never be restored to the legacy plain setting.
        if (legacyKey.trimmed().startsWith(QLatin1String("cl_"))) unavailable.insert(QStringLiteral("Club Log personal token in legacy field"));
        else if (m_store->hasStoredOrPending(secureLegacy)) unavailable.insert(QStringLiteral("Conflicting Club Log legacy API keys"));
        else {
            Task task{QStringLiteral("clublog-legacy-apikey"),QStringLiteral("clublog-legacy-apikey"),{}, {},0};
            task.commandSnapshot=legacyKey; m_tasks.append(task);
        }
    }
    for (const QString& target : groups) {
        // A stored credential from a newer or retired service must not vanish
        // silently from a file described as complete. Cloud session tokens are
        // intentionally excluded and cluster entries are handled below.
        if (!knownTargets.contains(target) && !profileTargets.contains(target)
            && !target.startsWith(QLatin1String("cluster:")) && m_store->hasStoredOrPending(target))
            unavailable.insert(target);
        for (const QString& base : CredentialStore::profileServiceBases()) {
            if (target.startsWith(base+QLatin1Char('@')) && m_store->hasStoredOrPending(target)
                && !profileTargets.contains(target)) unavailable.insert(target);
        }
    }
    if (!unavailable.isEmpty() && !allowIncomplete) {
        auto names=unavailable.values(); names.sort();
        finish(false,tr("Some credentials need review: %1. You can export the available credentials separately.").arg(names.join(QStringLiteral(", ")))); return;
    }
    m_exportOmitted=unavailable.size();
    for (const QString& target : groups) {
        if (!target.startsWith(QLatin1String("cluster:")) || !m_store->hasStoredOrPending(target)) continue;
        const QString id=target.mid(8); const auto row=clusterSource(id);
        if (!m_store->hasSecret(target) || row.isEmpty()) {
            if (allowIncomplete) { ++m_exportOmitted; continue; }
            finish(false,tr("A saved cluster password has no matching source or needs review; no file was written.")); return;
        }
        Task task{QStringLiteral("cluster-node"),target,{},m_store->account(target),m_store->generation(target)};
        task.sourceId=id; task.sourceHost=row.value("host").toString().trimmed(); task.sourcePort=row.value("port").toInt(-1);
        task.sourceLogin=row.value("login").toString().trimmed(); task.sourceType=row.value("type").toString();
        if (!exportTaskMatches(task)) {
            if (allowIncomplete) { ++m_exportOmitted; continue; }
            finish(false,tr("A saved cluster password has no matching source or needs review; no file was written.")); return;
        }
        m_tasks.append(task);
    }
    const auto sources=QJsonDocument::fromJson(settings.value(QStringLiteral("cluster/sources")).toString().toUtf8());
    if (settings.contains(QStringLiteral("cluster/sources")) && !sources.isArray()) {
        finish(false,tr("Cannot read the cluster sources; no file was written.")); return;
    }
    for (const auto& value : sources.array()) {
        const auto row=value.toObject(); const QString commands=row.value("commands").toString();
        if (commands.isEmpty()) continue;
        Task task{QStringLiteral("cluster-commands"),QStringLiteral("cluster:")+row.value("id").toString(),{}, {},0};
        task.sourceId=row.value("id").toString(); task.sourceHost=row.value("host").toString().trimmed();
        task.sourcePort=row.value("port").toInt(-1); task.sourceLogin=row.value("login").toString().trimmed();
        task.sourceType=row.value("type").toString(); task.commandSnapshot=commands;
        if (!exportTaskMatches(task)) { finish(false,tr("A cluster source changed; no file was written.")); return; }
        m_tasks.append(task);
    }
    if (m_tasks.isEmpty()) { finish(false,tr("There are no stored service credentials to export.")); return; }
    if (exportInventory()!=m_exportInventory) { finish(false,tr("A credential or station changed during export; no file was written.")); return; }
    m_path=file.toLocalFile(); m_password=password; m_index=0; m_busy=true; ++m_sequence;
    m_message=tr("Reading credentials from the system keychain…"); emit changed();
    QTimer::singleShot(0,this,&CredentialTransferJob::nextRead);
}
void CredentialTransferJob::nextRead()
{
    if (!m_busy) return;
    if (!currentLogMatches()) { finish(false,tr("The log changed; no credential file was written.")); return; }
    if (m_index>=m_tasks.size()) {
        if (exportInventory()!=m_exportInventory) { finish(false,tr("A credential or station changed during export; no file was written.")); return; }
        for (const auto& task : m_tasks)
            if (!exportTaskMatches(task)) {
                finish(false,tr("A credential or station changed during export; no file was written.")); return;
            }
        QByteArray bytes; QString error;
        if (!credentialtransfer::seal(m_entries,m_password,&bytes,&error,m_exportOmitted)) {
            finish(false,tr("Could not protect the credentials; no file was written.")); return;
        }
        if (!destinationSafe(m_path)) { finish(false,tr("Choose a safe file outside the log database.")); return; }
        QSaveFile out(m_path); out.setDirectWriteFallback(false);
        if (!out.open(QIODevice::WriteOnly)
#ifdef Q_OS_UNIX
            || !out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)
#endif
            || out.write(bytes)!=bytes.size() || !out.commit()) {
            finish(false,tr("Could not write the protected credential file.")); return;
        }
        finish(true,m_exportOmitted ? tr("Protected credentials exported; %1 unavailable credentials were omitted.").arg(m_exportOmitted)
                                   : tr("Protected credentials exported.")); return;
    }
    const Task task=m_tasks.at(m_index);
    if (task.service==QLatin1String("clublog-legacy-apikey") && !task.commandSnapshot.isEmpty()) {
        if (!exportTaskMatches(task)) { finish(false,tr("A credential or station changed during export; no file was written.")); return; }
        m_entries.append({task.service,{}, {},task.commandSnapshot}); ++m_index;
        QTimer::singleShot(0,this,&CredentialTransferJob::nextRead); return;
    }
    if (task.service==QLatin1String("cluster-commands")) {
        if (!exportTaskMatches(task)) { finish(false,tr("A cluster source changed; no file was written.")); return; }
        credentialtransfer::Entry entry{task.service,{}, {},task.commandSnapshot};
        entry.sourceId=task.sourceId; entry.sourceHost=task.sourceHost; entry.sourcePort=task.sourcePort;
        entry.sourceLogin=task.sourceLogin; entry.sourceType=task.sourceType;
        m_entries.append(entry); ++m_index; QTimer::singleShot(0,this,&CredentialTransferJob::nextRead); return;
    }
    QPointer<CredentialTransferJob> self(this);
    m_store->readSecret(task.target,[self,task](const QString& secret,const QString& error) {
        if (!self || !self->m_busy) return;
        if (!error.isEmpty() || secret.isEmpty() || !self->currentLogMatches() || !self->exportTaskMatches(task)) {
            self->finish(false,self->tr("A credential could not be read or changed during export; no file was written.")); return;
        }
        credentialtransfer::Entry entry{task.service,task.profileUuid,task.account,secret};
        entry.sourceId=task.sourceId; entry.sourceHost=task.sourceHost; entry.sourcePort=task.sourcePort;
        entry.sourceLogin=task.sourceLogin; entry.sourceType=task.sourceType;
        self->m_entries.append(entry); ++self->m_index;
        QTimer::singleShot(0,self,&CredentialTransferJob::nextRead);
    });
}
void CredentialTransferJob::importFile(const QUrl& file, const QString& password)
{
    if (m_busy) return;
    m_logPath=m_db ? m_db->path() : QString(); m_logIdentity=m_db ? m_db->identity() : QString();
    m_logGeneration=m_db ? m_db->openGeneration() : 0;
    if (!m_store || !m_store->available() || !currentLogMatches() || !file.isLocalFile() || password.isEmpty()) {
        finish(false,tr("Open a saved log and choose a protected credential file.")); return;
    }
    QFile input(file.toLocalFile());
    if (!input.open(QIODevice::ReadOnly) || input.size()>4*1024*1024) {
        finish(false,tr("Could not read the protected credential file.")); return;
    }
    QString error; QList<credentialtransfer::Entry> entries;
    if (!credentialtransfer::open(input.readAll(),password,&entries,&error,&m_importOmitted)) {
        finish(false,tr("Password incorrect or protected credential file invalid.")); return;
    }
    QHash<QString,qint64> profiles;
    for (const auto& p : m_db->stationProfiles(false)) profiles.insert(p.uuid,p.id);
    m_tasks.clear(); m_entries.clear(); m_skipped=0; m_written=0;
    for (const auto& entry : entries) {
        if (entry.service==QLatin1String("clublog-legacy-apikey")) {
            QSettings settings; settings.sync();
            if (settings.status()!=QSettings::NoError) { finish(false,tr("Cannot read credential settings; no file was written.")); return; }
            if (!settings.value(QStringLiteral("qsl/clubLogApiKey")).toString().isEmpty()
                || m_store->hasStoredOrPending(entry.service)) { ++m_skipped; continue; }
            m_tasks.append({entry.service,entry.service,{}, {},m_store->generation(entry.service)}); m_entries.append(entry); continue;
        }
        if (entry.service==QLatin1String("cluster-node") || entry.service==QLatin1String("cluster-commands")) {
            Task task{entry.service,QStringLiteral("cluster:")+entry.sourceId,{},entry.account,0};
            task.sourceId=entry.sourceId; task.sourceHost=entry.sourceHost; task.sourcePort=entry.sourcePort;
            task.sourceLogin=entry.sourceLogin; task.sourceType=entry.sourceType;
            if (!profileMatches(task)) {
                finish(false,tr("A cluster source is missing or differs in host, port or login. Import and review the sources first.")); return;
            }
            if (entry.service==QLatin1String("cluster-commands")) {
                if (!clusterSource(task.sourceId).value("commands").toString().isEmpty()) { ++m_skipped; continue; }
                m_tasks.append(task); m_entries.append(entry); continue;
            }
            if (m_store->hasStoredOrPending(task.target)) { ++m_skipped; continue; }
            task.generation=m_store->generation(task.target); m_tasks.append(task); m_entries.append(entry); continue;
        }
        if (!entry.profileUuid.isEmpty() && !profiles.contains(entry.profileUuid)) {
            finish(false,tr("A station profile is missing. Import the settings and profiles first.")); return;
        }
        const QString target=entry.profileUuid.isEmpty() ? entry.service
            : CredentialStore::profileService(entry.service,profiles.value(entry.profileUuid));
        if (m_store->hasStoredOrPending(target)) { ++m_skipped; continue; }
        m_tasks.append({entry.service,target,entry.profileUuid,entry.account,m_store->generation(target)});
        m_entries.append(entry);
    }
    if (m_tasks.isEmpty()) {
        finish(true,m_importOmitted ? tr("No credentials imported; %1 already exist. The file omitted %2 unavailable credentials.").arg(m_skipped).arg(m_importOmitted)
                                    : tr("No credentials imported; %1 already exist.").arg(m_skipped)); return;
    }
    if (!m_importPreflight || !m_importPreflight()) {
        finish(false,tr("Wait for the current QSL upload to finish before importing credentials.")); return;
    }
    m_index=0; m_busy=true; ++m_sequence; m_message=tr("Saving credentials in the system keychain…"); emit changed();
    QTimer::singleShot(0,this,&CredentialTransferJob::nextWrite);
}
void CredentialTransferJob::nextWrite()
{
    if (!m_busy) return;
    if (!currentLogMatches()) { finish(false,tr("The log changed; %1 credentials were imported.").arg(m_written)); return; }
    if (m_index>=m_tasks.size()) {
        finish(true,m_importOmitted ? tr("Imported %1 credentials; %2 existing credentials were kept. The file omitted %3 unavailable credentials.").arg(m_written).arg(m_skipped).arg(m_importOmitted)
                                    : tr("Imported %1 credentials; %2 existing credentials were kept.").arg(m_written).arg(m_skipped)); return;
    }
    const Task task=m_tasks.at(m_index);
    if (!profileMatches(task)) { finish(false,tr("A station profile changed; %1 credentials were imported.").arg(m_written)); return; }
    if (task.service==QLatin1String("clublog-legacy-apikey")) {
        QSettings settings; settings.sync();
        if (settings.status()!=QSettings::NoError) { finish(false,tr("Cannot read credential settings; no file was written.")); return; }
        if (!settings.value(QStringLiteral("qsl/clubLogApiKey")).toString().isEmpty()) { ++m_skipped; ++m_index; QTimer::singleShot(0,this,&CredentialTransferJob::nextWrite); return; }
    }
    if (task.service==QLatin1String("cluster-commands")) {
        const auto row=clusterSource(task.sourceId);
        if (!row.value("commands").toString().isEmpty()) { ++m_skipped; ++m_index; QTimer::singleShot(0,this,&CredentialTransferJob::nextWrite); return; }
        if (!m_clusterCommandsImporter || !m_clusterCommandsImporter(row.toVariantMap(),m_entries.at(m_index).secret)) {
            finish(false,tr("Could not restore cluster commands; disconnect the source and retry. %1 entries were imported.").arg(m_written)); return;
        }
        ++m_written; ++m_index; QTimer::singleShot(0,this,&CredentialTransferJob::nextWrite); return;
    }
    if (m_store->hasStoredOrPending(task.target) || m_store->generation(task.target)!=task.generation) {
        ++m_skipped; ++m_index; QTimer::singleShot(0,this,&CredentialTransferJob::nextWrite); return;
    }
    QPointer<CredentialTransferJob> self(this);
    const auto sequence=m_sequence; const auto index=m_index;
    QTimer::singleShot(15000,this,[self,sequence,index] {
        if (self && self->m_busy && self->m_sequence==sequence && self->m_index==index) {
            self->m_message=self->tr("Waiting for the system keychain. Check for an authorization request.");
            emit self->changed();
        }
    });
    m_store->probePresence(task.target,[self,task,sequence,index](CredentialStore::Presence presence) {
        if (!self || !self->m_busy || self->m_sequence!=sequence || self->m_index!=index) return;
        if (!self->currentLogMatches() || !self->profileMatches(task)) {
            self->finish(false,self->tr("A station profile changed; %1 credentials were imported.").arg(self->m_written)); return;
        }
        if (presence==CredentialStore::Presence::Unavailable) {
            self->finish(false,self->tr("Could not check the system keychain; %1 credentials were imported. You can retry.").arg(self->m_written)); return;
        }
        if (presence==CredentialStore::Presence::Present || self->m_store->hasStoredOrPending(task.target)
            || self->m_store->generation(task.target)!=task.generation) {
            ++self->m_skipped; ++self->m_index; QTimer::singleShot(0,self,&CredentialTransferJob::nextWrite); return;
        }
        if (task.service==QLatin1String("clublog-legacy-apikey")) {
            QSettings settings; settings.sync();
            if (settings.status()!=QSettings::NoError) { self->finish(false,self->tr("Cannot read credential settings; no file was written.")); return; }
            if (!settings.value(QStringLiteral("qsl/clubLogApiKey")).toString().isEmpty()) {
                ++self->m_skipped; ++self->m_index; QTimer::singleShot(0,self,&CredentialTransferJob::nextWrite); return;
            }
        }
        if (self->m_servicePreflight && !self->m_servicePreflight(task.service)) {
            self->finish(false,self->tr("Could not prepare the services for credential import.")); return;
        }
        if (task.service==QLatin1String("cluster-node")
            && !self->m_store->setClusterBinding(task.target,clusterSource(task.sourceId).toVariantMap())) {
            self->finish(false,self->tr("Could not bind the node password to its source; %1 credentials were imported.").arg(self->m_written)); return;
        }
        const auto entry=self->m_entries.at(index);
        self->m_store->saveWithCallback(task.target,entry.account,entry.secret,[self,sequence,index,task](bool ok) {
            if (!self || !self->m_busy || self->m_sequence!=sequence || self->m_index!=index) return;
            if (!ok) { self->finish(false,self->tr("Could not save a credential; %1 were imported. You can retry.").arg(self->m_written)); return; }
            if (task.service==QLatin1String("clublog-legacy-apikey") && self->m_legacyClubLogKeyLoaded
                && !self->m_legacyClubLogKeyLoaded(self->m_entries.at(index).secret)) {
                ++self->m_written;
                self->finish(false,self->tr("The legacy Club Log key was stored securely, but another key is active. Review the setting.")); return;
            }
            ++self->m_written; ++self->m_index; QTimer::singleShot(0,self,&CredentialTransferJob::nextWrite);
        });
    });
}
}
