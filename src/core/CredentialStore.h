// DecoDXLog — credenziali dei servizi nel portachiavi del sistema.
//
// Password, chiavi API e token stanno solo nel portachiavi (Gestione credenziali
// su Windows, Portachiavi su macOS, Secret Service su Linux) tramite qtkeychain.
// Nel file delle impostazioni va soltanto quello che non e' segreto: il nome
// utente e il fatto che un segreto esiste. Se il portachiavi non c'e' (build
// senza qtkeychain, Linux senza Secret Service) non si salva niente altrove: un
// segreto in chiaro in un .ini e' peggio di nessun segreto.
#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <functional>
#include <memory>
#include <QLockFile>

class TestCredentials;
class TestCloud;
namespace decolog::app { class QslControllerTest; }

namespace decolog::core {

struct CredentialService {
    QString id;             // "qrz", "lotw"...
    QString label;          // "QRZ.com"
    QString accountLabel;   // "Username", "Email"...
    QString secretLabel;    // "Password", "API key"...
    QString hint;           // a cosa serve
};

class CredentialStore : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(QString backend READ backend CONSTANT)
    Q_PROPERTY(QVariantList services READ services NOTIFY changed)

public:
    // `keychainService` separa i segreti di DecoDXLog da quelli di altri programmi
    // (e quelli dei test da quelli veri).
    explicit CredentialStore(const QString& keychainService = QStringLiteral("DecoDXLog"),
                             QObject* parent = nullptr);

    static bool compiledWithKeychain();
    bool available() const { return compiledWithKeychain(); }
    QString backend() const;

    static QList<CredentialService> knownServices();

    // Per il QML: id, label, accountLabel, secretLabel, hint, account, stored,
    // busy, error.
    QVariantList services() const;

    QString account(const QString& service) const;
    bool hasSecret(const QString& service) const;
    // A replacement may be incomplete while an older keychain entry still exists.
    bool hasStoredOrPending(const QString& service) const;
    enum class Presence { Present, Absent, Unavailable };
    // Checks the keychain even if settings metadata is missing. Never returns
    // the secret; an error or timeout is not treated as an empty keychain.
    void probePresence(const QString& service, std::function<void(Presence)> done);
    // Imported node passwords may only be used for their recorded endpoint.
    // Existing unbound node credentials retain their original behaviour.
    bool clusterBindingMatches(const QString& service, const QVariantMap& source) const;
    bool setClusterBinding(const QString& service, const QVariantMap& source);
    bool prepareClusterPasswordReplacement(const QString& service, const QVariantMap& source);
    quint64 generation(const QString& service) const { return m_secretGeneration.value(service); }
    QString sharedRevision(const QString& service) const;
    static QString wavelogWriteLockPath();

    // Un profilo di stazione puo' avere i suoi account per QRZ Logbook ed eQSL
    // (un nominativo speciale ha il suo logbook e la sua casella): stanno sotto
    // "qrzlogbook@3", "eqsl@3". Senza, vale l'account generale.
    static QStringList profileServiceBases();
    static QString profileService(const QString& base, qint64 profileId);
    // Il profilo di un servizio di profilo ("eqsl@3" → 3), 0 per gli altri.
    static qint64 profileOf(const QString& service);
    // L'account da usare per i QSO di un profilo: il suo se ha il segreto, se no
    // quello generale.
    QString serviceFor(const QString& base, qint64 profileId) const;
    // Per la scheda del profilo: le righe come services(), ma per quel profilo.
    Q_INVOKABLE QVariantList profileServices(qint64 profileId) const;

    // Salva nome utente (in QSettings) e segreto (nel portachiavi). Un segreto
    // vuoto lascia quello gia' salvato. Esito con finished().
    Q_INVOKABLE void save(const QString& service, const QString& account, const QString& secret);
    void saveWithCallback(const QString& service, const QString& account, const QString& secret,
                          std::function<void(bool)> done);
    Q_INVOKABLE void remove(const QString& service);
    // Controlla che il segreto dichiarato ci sia davvero (il portachiavi puo'
    // essere stato svuotato a mano). Esito con finished().
    Q_INVOKABLE void verify(const QString& service);

    // Per chi usera' le credenziali (QRZ, LoTW...): il segreto arriva nella
    // callback, vuoto con errore se non c'e'.
    void readSecret(const QString& service,
                    std::function<void(const QString& secret, const QString& error)> done);

signals:
    void changed();
    void finished(const QString& service, bool ok, const QString& message);

private:
    friend class ::TestCredentials;
    friend class ::TestCloud;
    friend class decolog::app::QslControllerTest;
    QString settingsKey(const QString& service, const char* field) const;
    void setError(const QString& service, const QString& error);
    void setBusy(const QString& service, bool busy);

    QString m_keychainService;
    QHash<QString, QString> m_errors;
    QHash<QString, bool> m_busy;
    QHash<QString, QString> m_secretCache;
    QHash<QString, quint64> m_secretGeneration;
    std::unique_ptr<QLockFile> m_wavelogWriteLock;
    using ReadCallback = std::function<void(const QString&, const QString&)>;
    QHash<QString, QList<ReadCallback>> m_pendingReads;
    int m_readTimeoutMs{14000};
    std::function<void(const QString&, ReadCallback)> m_readBackendForTest;
    std::function<void(const QString&, const QString&, const QString&, std::function<void(bool)>)> m_writeBackendForTest;
    std::function<void(const QString&, std::function<void(bool)>)> m_removeBackendForTest;
    std::function<void(const QString&, std::function<void(Presence)>)> m_presenceBackendForTest;
};

} // namespace decolog::core
