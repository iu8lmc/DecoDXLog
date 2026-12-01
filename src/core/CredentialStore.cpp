#include "core/CredentialStore.h"

#include <QSettings>
#include <QPointer>
#include <QTimer>
#include <QUuid>
#include <QDir>
#include <QFileInfo>
#include <memory>
#include <utility>

#ifdef DECODXLOG_HAVE_KEYCHAIN
#include <qt6keychain/keychain.h>
#endif

namespace decolog::core {

namespace {
bool markWavelogCredentialChange()
{
    QSettings settings;
    settings.setValue(QStringLiteral("credentialRevisions/wavelog"), QUuid::createUuid().toString(QUuid::WithoutBraces));
    settings.sync();
    return settings.status()==QSettings::NoError;
}
}

CredentialStore::CredentialStore(const QString& keychainService, QObject* parent)
    : QObject(parent)
    , m_keychainService(keychainService)
{
}

bool CredentialStore::compiledWithKeychain()
{
#ifdef DECODXLOG_HAVE_KEYCHAIN
    return true;
#else
    return false;
#endif
}

QString CredentialStore::backend() const
{
#ifndef DECODXLOG_HAVE_KEYCHAIN
    return tr("not available in this build");
#elif defined(Q_OS_WIN)
    return tr("Windows Credential Manager");
#elif defined(Q_OS_MACOS)
    return tr("macOS Keychain");
#else
    return tr("Secret Service (GNOME Keyring / KWallet)");
#endif
}

QList<CredentialService> CredentialStore::knownServices()
{
    return {
        {QStringLiteral("cloud"), QStringLiteral("DecoDXLog Cloud"), tr("Account"), tr("Token"),
         tr("Sync between devices (Phase 3)")},
        {QStringLiteral("qrz"), QStringLiteral("QRZ.com"), tr("Username"), tr("Password"),
         tr("Callbook lookups (XML subscription)")},
        {QStringLiteral("qrzlogbook"), QStringLiteral("QRZ Logbook"), tr("Callsign"), tr("API key"),
         tr("Upload and confirmations of the QRZ Logbook")},
        {QStringLiteral("lotw"), QStringLiteral("LoTW"), tr("Username"), tr("Password"),
         tr("Downloading confirmations; upload goes through the local TQSL")},
        {QStringLiteral("clublog"), QStringLiteral("Club Log"), tr("Email (legacy)"), tr("Personal token or app password"),
         tr("Real-time upload and OQRS")},
        {QStringLiteral("eqsl"), QStringLiteral("eQSL"), tr("Username"), tr("Password"),
         tr("Upload and eQSL confirmations")},
        {QStringLiteral("crx"), QStringLiteral("CRX Logbook"), tr("Callsign"), tr("API key"),
         tr("Upload to the CRX Logbook (crx.cloud): the key starts with HAM-")},
        {QStringLiteral("hrdlog"), QStringLiteral("HRDLog.net"), tr("Callsign"), tr("Upload code"),
         tr("Upload to HRDLog.net: the upload code is in your HRDLog profile, it is not the password")},
        {QStringLiteral("wavelog"), QStringLiteral("Wavelog"), tr("Site address"), tr("API key"),
         tr("Upload to your Wavelog (or Cloudlog): the address of the site and a read/write API key")},
        {QStringLiteral("on4kst"), QStringLiteral("ON4KST Chat"), tr("Callsign"), tr("Password"),
         tr("The VHF, EME and low band chat (www.on4kst.info)")},
        {QStringLiteral("hamqth"), QStringLiteral("HamQTH"), tr("Username"), tr("Password"),
         tr("Free callbook lookups")},
        {QStringLiteral("hamalert"), QStringLiteral("HamAlert"), tr("Username"), tr("Password"),
         tr("Spots from your HamAlert triggers (telnet)")},
        {QStringLiteral("hamhub"), QStringLiteral("HamHub HH"), tr("Callsign"), tr("Password"),
         tr("The QSOs go to HH, the HamHub Log bridge, over DecoPort. Type the same password in HH: nothing is sent without it")},
        {QStringLiteral("mail"), tr("Outgoing mailbox"), tr("Address"), tr("Password"),
         tr("Sending QSL cards by email. With Gmail it wants an app password, not the account one.")},
    };
}

QString CredentialStore::settingsKey(const QString& service, const char* field) const
{
    return QStringLiteral("credentials/%1/%2").arg(service, QLatin1String(field));
}

QString CredentialStore::account(const QString& service) const
{
    return QSettings().value(settingsKey(service, "account")).toString();
}

QString CredentialStore::sharedRevision(const QString& service) const
{
    QSettings settings; settings.sync();
    return settings.value(QStringLiteral("credentialRevisions/") + service).toString();
}

QString CredentialStore::wavelogWriteLockPath()
{
    const QString file=QSettings().fileName();
    return file.isEmpty() ? QString() : file + QStringLiteral(".wavelog-credential.lock");
}

bool CredentialStore::hasSecret(const QString& service) const
{
    QSettings settings;
    return settings.value(settingsKey(service, "stored"), false).toBool()
        && !settings.value(settingsKey(service, "replacementPending"), false).toBool();
}

QStringList CredentialStore::profileServiceBases()
{
    return {QStringLiteral("qrzlogbook"), QStringLiteral("eqsl")};
}

QString CredentialStore::profileService(const QString& base, qint64 profileId)
{
    return profileId > 0 ? QStringLiteral("%1@%2").arg(base).arg(profileId) : base;
}

qint64 CredentialStore::profileOf(const QString& service)
{
    const qsizetype at = service.indexOf(QLatin1Char('@'));
    return at > 0 ? service.mid(at + 1).toLongLong() : 0;
}

QString CredentialStore::serviceFor(const QString& base, qint64 profileId) const
{
    const QString own = profileService(base, profileId);
    if (profileId > 0 && hasSecret(own))
        return own;
    return base;
}

QVariantList CredentialStore::profileServices(qint64 profileId) const
{
    QVariantList out;
    if (profileId <= 0)
        return out;
    for (const CredentialService& s : knownServices()) {
        if (!profileServiceBases().contains(s.id))
            continue;
        const QString id = profileService(s.id, profileId);
        out << QVariantMap{
            {QStringLiteral("id"), id},
            {QStringLiteral("label"), s.label},
            {QStringLiteral("accountLabel"), s.accountLabel},
            {QStringLiteral("secretLabel"), s.secretLabel},
            {QStringLiteral("hint"), tr("Only for the QSOs of this profile; empty = the general account")},
            {QStringLiteral("account"), account(id)},
            {QStringLiteral("stored"), hasSecret(id)},
            {QStringLiteral("busy"), m_busy.value(id, false)},
            {QStringLiteral("error"), m_errors.value(id)},
        };
    }
    return out;
}

QVariantList CredentialStore::services() const
{
    QVariantList out;
    for (const CredentialService& s : knownServices()) {
        out << QVariantMap{
            {QStringLiteral("id"), s.id},
            {QStringLiteral("label"), s.label},
            {QStringLiteral("accountLabel"), s.accountLabel},
            {QStringLiteral("secretLabel"), s.secretLabel},
            {QStringLiteral("hint"), s.hint},
            {QStringLiteral("account"), account(s.id)},
            {QStringLiteral("stored"), hasSecret(s.id)},
            {QStringLiteral("recoveryRequired"), s.id == QLatin1String("wavelog") && QSettings().value(settingsKey(s.id, "replacementPending"), false).toBool()},
            {QStringLiteral("busy"), m_busy.value(s.id, false)},
            {QStringLiteral("error"), m_errors.value(s.id)},
        };
    }
    return out;
}

void CredentialStore::setError(const QString& service, const QString& error)
{
    if (error.isEmpty())
        m_errors.remove(service);
    else
        m_errors.insert(service, error);
}

void CredentialStore::setBusy(const QString& service, bool busy)
{
    m_busy.insert(service, busy);
    emit changed();
}

void CredentialStore::save(const QString& service, const QString& accountName, const QString& secret)
{
    saveWithCallback(service, accountName, secret, {});
}

void CredentialStore::saveWithCallback(const QString& service, const QString& accountName, const QString& secret,
                                       std::function<void(bool)> done)
{
    if (m_busy.value(service, false)) {
        emit finished(service, false, tr("A credential operation is already in progress for this service"));
        if (done) done(false);
        return;
    }
    ++m_secretGeneration[service];
    if (m_writeBackendForTest && service != QLatin1String("wavelog")) {
        setBusy(service, true);
        QPointer<CredentialStore> self(this);
        m_writeBackendForTest(service, accountName, secret, [self, service, done = std::move(done)](bool ok) {
            if (self) self->setBusy(service, false);
            if (done) done(ok);
        });
        return;
    }
    if (service == QLatin1String("wavelog")) {
        const QString path=wavelogWriteLockPath();
        if (!path.isEmpty()) QDir().mkpath(QFileInfo(path).absolutePath());
        m_wavelogWriteLock=path.isEmpty() ? nullptr : std::make_unique<QLockFile>(path);
        if (!m_wavelogWriteLock || !m_wavelogWriteLock->tryLock(0)) {
            m_wavelogWriteLock.reset(); setError(service, tr("Wavelog credentials are being changed by another process"));
            emit changed(); emit finished(service, false, m_errors.value(service)); if (done) done(false); return;
        }
    }
    if (service == QLatin1String("wavelog") && !markWavelogCredentialChange()) {
        m_wavelogWriteLock.reset();
        setError(service, tr("Cannot record the credential change"));
        emit changed(); emit finished(service, false, m_errors.value(service));
        if (done) done(false);
        return;
    }
    QSettings().setValue(settingsKey(service, "account"), accountName.trimmed());
    if (secret.isEmpty()) {
        if (service == QLatin1String("wavelog")) m_wavelogWriteLock.reset();
        setError(service, {});
        emit changed();
        emit finished(service, true, tr("Account saved"));
        if (done) done(true);
        return;
    }

    m_secretCache.remove(service);
    if (service == QLatin1String("clublog") || service == QLatin1String("wavelog")) {
        // A failed replacement must not silently reactivate an older token.
        QSettings settings;
        settings.setValue(settingsKey(service, "replacementPending"), true);
        settings.sync();
        if (settings.status() != QSettings::NoError) {
            setError(service, tr("Cannot save the credential replacement checkpoint"));
            if (service == QLatin1String("wavelog")) m_wavelogWriteLock.reset();
            emit changed();
            emit finished(service, false, m_errors.value(service));
            if (done) done(false);
            return;
        }
    }
    if (m_writeBackendForTest && service == QLatin1String("wavelog")) {
        setBusy(service, true); QPointer<CredentialStore> self(this);
        m_writeBackendForTest(service,accountName,secret,[self,service,done=std::move(done)](bool ok) {
            if (self) {
                if (ok) { QSettings settings; settings.setValue(self->settingsKey(service,"stored"),true); settings.remove(self->settingsKey(service,"replacementPending")); settings.sync(); ok=settings.status()==QSettings::NoError; }
                self->m_wavelogWriteLock.reset(); self->setBusy(service,false);
            }
            if (done) done(ok);
        });
        return;
    }
#ifdef DECODXLOG_HAVE_KEYCHAIN
    auto* job = new QKeychain::WritePasswordJob(m_keychainService, this);
    job->setAutoDelete(true);
    job->setInsecureFallback(false);
    job->setKey(service);
    job->setTextData(secret);
    connect(job, &QKeychain::Job::finished, this, [this, service, secret, done = std::move(done)](QKeychain::Job* j) {
        bool ok = j->error() == QKeychain::NoError;
        QString error = j->errorString();
        if (!secret.isEmpty()) error.replace(secret, QStringLiteral("[redacted]"), Qt::CaseInsensitive);
        if (ok) {
            QSettings settings;
            settings.setValue(settingsKey(service, "stored"), true);
            if (service == QLatin1String("clublog") || service == QLatin1String("wavelog"))
                settings.remove(settingsKey(service, "replacementPending"));
            settings.sync();
            if (settings.status() != QSettings::NoError) {
                ok = false;
                error = tr("Cannot save the credential state");
            }
        }
        if (ok) {
            m_secretCache.insert(service, secret);
        } else {
            m_secretCache.remove(service);
        }
        setError(service, ok ? QString() : error);
        if (service == QLatin1String("wavelog")) m_wavelogWriteLock.reset();
        setBusy(service, false);
        emit finished(service, ok, ok ? tr("Stored in the system keystore") : error);
        if (done) done(ok);
    });
    setBusy(service, true);
    job->start();
#else
    if (service == QLatin1String("wavelog")) m_wavelogWriteLock.reset();
    setError(service, tr("No system keystore in this build: the secret was not saved"));
    emit changed();
    emit finished(service, false, m_errors.value(service));
    if (done) done(false);
#endif
}

void CredentialStore::remove(const QString& service)
{
    if (m_busy.value(service, false)) {
        emit finished(service, false, tr("A credential operation is already in progress for this service"));
        return;
    }
    m_secretCache.remove(service);
    ++m_secretGeneration[service];

    if (service == QLatin1String("wavelog")) {
        const QString path=wavelogWriteLockPath();
        if (!path.isEmpty()) QDir().mkpath(QFileInfo(path).absolutePath());
        m_wavelogWriteLock=path.isEmpty() ? nullptr : std::make_unique<QLockFile>(path);
        if (!m_wavelogWriteLock || !m_wavelogWriteLock->tryLock(0)) {
            m_wavelogWriteLock.reset(); setError(service, tr("Wavelog credentials are being changed by another process"));
            emit changed(); emit finished(service, false, m_errors.value(service)); return;
        }
    }
    if (service == QLatin1String("wavelog") && !markWavelogCredentialChange()) {
        m_wavelogWriteLock.reset();
        setError(service, tr("Cannot record the credential change"));
        emit changed(); emit finished(service, false, m_errors.value(service)); return;
    }

    QSettings s;
    if (service == QLatin1String("clublog") || service == QLatin1String("wavelog")) {
        // Do not reactivate a token if the keystore deletion fails or the
        // process exits before its asynchronous completion.
        s.setValue(settingsKey(service, "replacementPending"), true);
        s.sync();
        if (s.status() != QSettings::NoError) {
            if (service == QLatin1String("wavelog")) m_wavelogWriteLock.reset();
            setError(service, tr("Cannot save the credential replacement checkpoint"));
            emit changed();
            emit finished(service, false, m_errors.value(service));
            return;
        }
    } else {
        s.remove(QStringLiteral("credentials/%1").arg(service));
    }

#ifdef DECODXLOG_HAVE_KEYCHAIN
    auto* job = new QKeychain::DeletePasswordJob(m_keychainService, this);
    job->setAutoDelete(true);
    job->setKey(service);
    connect(job, &QKeychain::Job::finished, this, [this, service](QKeychain::Job* j) {
        // Un segreto che non c'era gia' e' comunque tolto.
        bool ok = j->error() == QKeychain::NoError || j->error() == QKeychain::EntryNotFound;
        QString error = j->errorString();
        if (ok && (service == QLatin1String("clublog") || service == QLatin1String("wavelog"))) {
            QSettings settings;
            settings.remove(QStringLiteral("credentials/%1").arg(service));
            settings.sync();
            if (settings.status() != QSettings::NoError) {
                ok = false;
                error = tr("Cannot save the credential state");
            }
        }
        setError(service, ok ? QString() : error);
        if (service == QLatin1String("wavelog")) m_wavelogWriteLock.reset();
        setBusy(service, false);
        emit finished(service, ok, ok ? tr("Removed") : error);
    });
    setBusy(service, true);
    job->start();
#else
    if (service == QLatin1String("wavelog")) m_wavelogWriteLock.reset();
    if (service == QLatin1String("clublog") || service == QLatin1String("wavelog")) {
        setError(service, tr("No system keystore in this build: the secret could not be removed"));
        emit changed();
        emit finished(service, false, m_errors.value(service));
        return;
    }
    setError(service, {});
    emit changed();
    emit finished(service, true, tr("Removed"));
#endif
}

void CredentialStore::readSecret(const QString& service,
                                 std::function<void(const QString&, const QString&)> done)
{
    if (QSettings().value(settingsKey(service, "replacementPending"), false).toBool()) {
        done({}, tr("Credential replacement was not completed; save it again"));
        return;
    }
    if (service == QLatin1String("clublog") && !hasSecret(service)) {
        done({}, tr("No Club Log credential is stored"));
        return;
    }
    if (m_secretCache.contains(service)) {
        done(m_secretCache.value(service), {});
        return;
    }

#ifdef DECODXLOG_HAVE_KEYCHAIN
    const quint64 generation = m_secretGeneration.value(service);
    const QString readKey = service + QChar(0) + QString::number(generation);
    auto it = m_pendingReads.find(readKey);
    if (it != m_pendingReads.end()) {
        it->append(std::move(done));
        return;
    }
    m_pendingReads.insert(readKey, {std::move(done)});
    const auto completed = std::make_shared<bool>(false);
    auto complete = [this, service, readKey, generation, completed](const QString& value, const QString& backendError) {
        if (std::exchange(*completed, true)) return;
        const auto callbacks = m_pendingReads.take(readKey);
        QString secret;
        QString error;
        if (generation != m_secretGeneration.value(service)
            || QSettings().value(settingsKey(service, "replacementPending"), false).toBool()) {
            error = tr("Credential changed while it was being read; try again");
        } else if (backendError.isEmpty()) {
            secret = value;
            if (!secret.isEmpty())
                m_secretCache.insert(service, secret);
        } else {
            m_secretCache.remove(service);
            error = backendError;
        }
        QPointer<CredentialStore> guard(this);
        for (const auto& callback : callbacks) {
            if (generation != m_secretGeneration.value(service)
                || QSettings().value(settingsKey(service, "replacementPending"), false).toBool())
                callback({}, tr("Credential changed while it was being read; try again"));
            else
                callback(secret, error);
            if (!guard) return;
        }
    };
    QTimer::singleShot(m_readTimeoutMs, this, [complete] { complete({}, tr("System keystore did not respond; check for a permission request")); });
    if (m_readBackendForTest) {
        m_readBackendForTest(service, complete);
        return;
    }
    auto* job = new QKeychain::ReadPasswordJob(m_keychainService, this);
    job->setAutoDelete(true);
    job->setInsecureFallback(false);
    job->setKey(service);
    connect(job, &QKeychain::Job::finished, this, [job, complete](QKeychain::Job* j) {
        if (j->error() == QKeychain::NoError)
            complete(job->textData(), {});
        else
            complete({}, j->errorString().isEmpty() ? tr("Cannot read the system keystore") : j->errorString());
    });
    job->start();
#else
    Q_UNUSED(service);
    done({}, tr("No system keystore in this build"));
#endif
}

void CredentialStore::verify(const QString& service)
{
    setBusy(service, true);
    readSecret(service, [this, service](const QString& secret, const QString& error) {
        const bool ok = error.isEmpty() && !secret.isEmpty();
        // Il portachiavi fa fede: se il segreto non c'e' piu', non lo si dichiara.
        QSettings().setValue(settingsKey(service, "stored"), ok);
        setError(service, ok ? QString() : error);
        setBusy(service, false);
        emit finished(service, ok, ok ? tr("Secret present in the keystore") : error);
    });
}

} // namespace decolog::core
