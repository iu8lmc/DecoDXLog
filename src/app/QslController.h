// DecoDXLog — l'invio delle QSL: coda, stato per servizio, risultati.
//
// LoTW parte in blocco (un file ADIF firmato da TQSL), QRZ Logbook ed eQSL un QSO
// alla volta. Quello che il servizio accetta diventa "inviato" nella tabella
// qsl_status; un duplicato conta come inviato, perche' ritentarlo non serve; un
// rifiuto resta scritto sul QSO con il motivo, e non blocca gli altri.
#pragma once

#include "core/QslUpload.h"
#include "core/ClubLogOqrsClient.h"

#include <QDir>
#include <QHash>
#include <QObject>
#include <QLockFile>
#include <memory>
#include <QQueue>
#include <QSet>
#include <QStringList>
#include <QThreadPool>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <functional>
#include <QUrl>

class QNetworkAccessManager;
class QTemporaryFile;

namespace decolog::core {
class CredentialStore;
class LogDatabase;
}

namespace decolog::app {

class QslController : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList services READ services NOTIFY changed)
    Q_PROPERTY(QString tqslPath READ tqslPath WRITE setTqslPath NOTIFY changed)
    Q_PROPERTY(QStringList tqslLocations READ tqslLocations NOTIFY changed)
    Q_PROPERTY(QString tqslLocation READ tqslLocation WRITE setTqslLocation NOTIFY changed)
    Q_PROPERTY(bool tqslReady READ tqslReady NOTIFY changed)
    Q_PROPERTY(QString clubLogApiKey READ clubLogApiKey WRITE setClubLogApiKey NOTIFY changed)
    Q_PROPERTY(QVariantMap lotwPendingInfo READ lotwPendingInfo NOTIFY changed)
    Q_PROPERTY(QVariantMap crxPendingInfo READ crxPendingInfo NOTIFY changed)
    Q_PROPERTY(QVariantMap hrdLogPendingInfo READ hrdLogPendingInfo NOTIFY changed)
    Q_PROPERTY(QVariantMap wavelogPendingInfo READ wavelogPendingInfo NOTIFY changed)
    Q_PROPERTY(QVariantList crxRecoveryHistory READ crxRecoveryHistory NOTIFY changed)
    Q_PROPERTY(QString clubLogPendingState READ clubLogPendingState NOTIFY changed)
    Q_PROPERTY(QVariantMap clubLogPendingInfo READ clubLogPendingInfo NOTIFY changed)
    Q_PROPERTY(QVariantList clubLogOqrsRequests READ clubLogOqrsRequests NOTIFY changed)
    Q_PROPERTY(QString clubLogOqrsStatus READ clubLogOqrsStatus NOTIFY changed)
    Q_PROPERTY(bool clubLogDownloadBusy READ clubLogDownloadBusy NOTIFY changed)
    Q_PROPERTY(QString clubLogDownloadStatus READ clubLogDownloadStatus NOTIFY changed)
    Q_PROPERTY(bool clubLogOqrsBusy READ clubLogOqrsBusy NOTIFY changed)
    // CRX Logbook: in quale logbook dell'account si scrive, e da che giorno.
    Q_PROPERTY(qint64 crxLogId READ crxLogId WRITE setCrxLogId NOTIFY changed)
    Q_PROPERTY(QString crxLogName READ crxLogName NOTIFY changed)
    Q_PROPERTY(QVariantList crxLogs READ crxLogs NOTIFY changed)
    Q_PROPERTY(QString crxStatus READ crxStatus NOTIFY changed)
    Q_PROPERTY(QString crxSince READ crxSince WRITE setCrxSince NOTIFY changed)
    // Wavelog: la stazione del sito in cui scrivere.
    Q_PROPERTY(QString wavelogStationId READ wavelogStationId WRITE setWavelogStationId NOTIFY changed)
    Q_PROPERTY(QVariantList wavelogStations READ wavelogStations NOTIFY changed)
    Q_PROPERTY(QString wavelogStatus READ wavelogStatus NOTIFY changed)
    Q_PROPERTY(QString tqslStatus READ tqslStatus NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(QString busyService READ busyService NOTIFY changed)

public:
    struct Context {
        core::LogDatabase* db{nullptr};
        core::CredentialStore* credentials{nullptr};
        std::function<QString()> stationLocation;   // la station location del profilo attivo
        std::function<QString()> stationCallsign;   // il nominativo del profilo attivo
        std::function<QString()> stationProfileName; // nome del profilo attivo
        std::function<void(const QString& category, const QString& text, const QString& level)> activity;
        std::function<void(const QSet<qint64>&)> uploadStateChanged;
        std::function<bool()> tqslCertificateCheck; // Optional dependency injection; defaults to the real TQSL check.
    };

    explicit QslController(Context context, QObject* parent = nullptr);

    // I servizi con cui si puo' caricare: id, label, in coda, inviati, confermati,
    // errori, configurato, automatico, ultimo esito.
    QVariantList services() const;
    QString tqslPath() const { return m_tqslPath; }
    void setTqslPath(const QString& path);
    QStringList tqslLocations() const { return core::qsl::tqslStationLocations(); }
    QString tqslLocation() const { return m_tqslLocation; }
    void setTqslLocation(const QString& location);
    bool tqslReady() const;
    QString clubLogApiKey() const { return m_clubLogApiKey; }
    void setClubLogApiKey(const QString& key);
    bool adoptSecureLegacyClubLogApiKey(const QString& key);
    QVariantMap lotwPendingInfo() const;
    Q_INVOKABLE bool acknowledgeLotwPending(const QString& nonce);
    QVariantMap crxPendingInfo() const;
    QVariantMap hrdLogPendingInfo() const;
    Q_INVOKABLE bool acknowledgeHrdLogPending(const QString& nonce);
    QVariantMap wavelogPendingInfo() const;
    Q_INVOKABLE bool acknowledgeWavelogPending(const QString& nonce);
    QVariantList crxRecoveryHistory() const;
    Q_INVOKABLE bool acknowledgeCrxPending(const QString& nonce);
    Q_INVOKABLE bool recoverCrxPendingWithoutOriginal(const QString& nonce);
    QString clubLogPendingState() const;
    QVariantMap clubLogPendingInfo() const;
    Q_INVOKABLE void resumeClubLogPendingUpload();
    QVariantList clubLogOqrsRequests() const;
    QString clubLogOqrsStatus() const;
    bool clubLogOqrsBusy() const { return m_oqrsBusy; }
    Q_INVOKABLE void fetchClubLogOqrs();
    Q_INVOKABLE void downloadClubLog();
    bool clubLogDownloadBusy() const { return m_downloadBusy; }
    QString clubLogDownloadStatus() const { return m_downloadStatus; }
    QString tqslStatus() const;
    qint64 crxLogId() const { return m_crxLogId; }
    void setCrxLogId(qint64 id);
    QString crxLogName() const { return m_crxLogName; }
    QVariantList crxLogs() const { return m_crxLogs; }
    QString crxStatus() const { return m_crxStatus; }
    QString wavelogStationId() const { return m_wavelogStationId; }
    void setWavelogStationId(const QString& id);
    QVariantList wavelogStations() const { return m_wavelogStations; }
    QString wavelogStatus() const { return m_wavelogStatus; }
    Q_INVOKABLE void fetchWavelogStations();
    QString crxSince() const { return m_crxSince.toString(Qt::ISODate); }
    void setCrxSince(const QString& date);
    // Chiede a CRX l'elenco dei logbook dell'account (serve la chiave API).
    Q_INVOKABLE void fetchCrxLogs();
    // Dove TQSL tiene certificati e station location: serve per capirci qualcosa
    // quando qualcosa non torna.
    Q_INVOKABLE QString tqslDataDirectory() const { return QDir::toNativeSeparators(core::qsl::tqslDataDirectory()); }
    bool busy() const { return !m_busyService.isEmpty(); }
    QString busyService() const { return m_busyService; }

    // Manda i QSO in attesa; `limit` 0 = tutti.
    Q_INVOKABLE void uploadPending(const QString& service, int limit = 0);
    // Un QSO solo (dalla sua scheda).
    Q_INVOKABLE void uploadQso(qint64 id, const QString& service);
    // Un gruppo di QSO scelti nel log. Torna quanti ne parte davvero: quelli
    // gia' inviati a quel servizio non si rimandano.
    Q_INVOKABLE int uploadQsos(const QVariantList& ids, const QString& service);
    Q_INVOKABLE void setAutoUpload(const QString& service, bool automatic);
    Q_INVOKABLE bool autoUpload(const QString& service) const;
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void refresh() { emit changed(); }

    // Un QSO appena scritto nel log: se il servizio e' automatico, parte da solo.
    void qsoLogged(qint64 id);
    // An edit should wake only services for which this contact needs upload.
    void qsoEdited(qint64 id);
    QStringList enabledAutomaticServices() const;
    void scheduleAutomaticServices(const QStringList& services);
    // Il log e' cambiato: i conti (in coda, inviati, confermati) si rifanno su
    // un altro filo; fino ad allora valgono quelli di prima.
    void countsDirty();

signals:
    void changed();
    void clubLogDownloadReady(const QUrl& file, const QString& stationCall);

private:
    friend class QslControllerTest;
    void startNext();
    void startNextAutomaticUpload();
    bool prepareExplicitUploadRetry(const QString& service);
    bool m_automaticUploadDispatch{false};
    void uploadNextWeb();
    void finishBatch(const core::QslUploadResult& result);
    bool markSent(qint64 id, const QString& service, const core::QslUploadResult& result);
    bool beginCrxCheckpoint(qint64 id, const QString& operation, qint64 remoteId, qint64 remoteLogId);
    bool clearCrxCheckpoint();
    bool crxSnapshotCurrent(qint64 id) const;
    bool beginHrdLogCheckpoint(qint64 id, bool wavelog=false);
    bool hrdLogSnapshotCurrent(qint64 id) const;
    bool clearHrdLogCheckpoint();
    bool saveBatchStates(const QString& service, const core::QslUploadResult& state);
    void publishUploadChanges();
    bool reconcileClubLogBatch(const QHash<qint64, QString>& identities, const QVariantList& rows);
    void reconcileClubLogPresence(const core::QslUploadResult& pending);
    bool clubLogCheckpointMatches() const;
    void note(const QString& text, const QString& level);
    void readSecret(const QString& service, std::function<void(const QString&, const QString&)> done);
    bool wavelogStationFetchCurrent() const;
    void reconcileWavelogStationServer();

    Context m_ctx;
    // Declared before the uploader so its subprocess is destroyed before the lock.
    std::unique_ptr<QLockFile> m_lotwFlightLock;
    std::unique_ptr<QLockFile> m_crxFlightLock;
    std::unique_ptr<QLockFile> m_hrdLogFlightLock;
    bool m_hrdLogCancelAfterRequest{false};
    bool m_checkpointIsWavelog{false};
    QString m_wavelogStationSnapshot, m_wavelogServerSnapshot, m_wavelogCredentialAccountSnapshot;
    QString m_wavelogCredentialSharedRevision;
    QString m_wavelogStationSharedRevision;
    QString m_wavelogSecretRevision, m_wavelogSecretAccount;
    QString m_wavelogFetchAccount, m_wavelogFetchRevision;
    QString m_wavelogFetchStationId, m_wavelogFetchStationRevision;
    quint64 m_wavelogFetchGeneration{0}, m_wavelogFetchStationGeneration{0};
    bool m_wavelogFetchBusy{false};
    bool m_wavelogBindingMismatch{false};
    quint64 m_wavelogSecretGeneration{0};
    bool m_wavelogSecretBound{false};
    quint64 m_wavelogStationGeneration{0}, m_wavelogStationSnapshotGeneration{0}, m_wavelogCredentialGeneration{0};
    QString m_hrdLogCheckpointNonce, m_hrdLogQsoUuid, m_hrdLogIdentity, m_hrdLogPath;
    QByteArray m_hrdLogFileIdentity;
    quint64 m_hrdLogOpenGeneration{0};
    int m_hrdLogQsoRevision{0};
    bool m_hrdLogQsoDeleted{false};
    QVariantList m_hrdLogQslSnapshot;
    QString m_crxCheckpointNonce;
    bool m_crxCancelAfterRequest{false};
    QString m_crxQsoUuid, m_crxLogIdentity, m_crxLogPath;
    QByteArray m_crxFileIdentity;
    quint64 m_crxOpenGeneration{0};
    int m_crxQsoRevision{0};
    bool m_crxQsoDeleted{false};
    QVariantList m_crxQslSnapshot;
    core::TqslUploader m_tqsl;
    core::WebQslUploader m_web;
    core::ClubLogOqrsClient m_oqrs;
    QNetworkAccessManager* m_downloadNet{nullptr};
    QTemporaryFile* m_downloadFile{nullptr};
    QUrl m_downloadBase{QStringLiteral("https://clublog.org/api/v1/")};
    QString m_downloadStatus;
    bool m_downloadBusy{false};
    QVariantList m_oqrsRequests;
    QString m_oqrsStatus, m_oqrsCall, m_oqrsResultCall;
    quint64 m_oqrsGeneration{0}, m_oqrsRequestGeneration{0};
    bool m_oqrsBusy{false};
    QString m_tqslPath;
    QString m_clubLogApiKey;
    bool m_legacyClubLogKeyChangePending{false};
    qint64 m_crxLogId{0};
    QString m_crxLogName;
    QVariantList m_crxLogs;
    QString m_crxStatus;
    QString m_wavelogStationId;
    QVariantList m_wavelogStations;
    QString m_wavelogStatus;
    QDate m_crxSince;
    // Per CRX si parte da un giorno: senza, al primo collegamento partirebbe
    // tutto il log di una vita.
    QDate sinceFor(const QString& service) const;
    QString m_tqslLocation;
    QString m_busyService;
    quint64 m_uploadGeneration{0};
    QList<qint64> m_batch;          // i QSO dell'invio in corso
    QSet<qint64> m_uploadChanges;
    bool m_clubLogRestJournalThisRun{false};
    QString m_clubLogRestStage;
    QString m_clubLogRestCall;
    QString m_clubLogJournalNonce;
    bool m_batchMode{false};        // LoTW e Club Log: tutto il blocco in una volta
    QQueue<qint64> m_pending;       // per QRZ ed eQSL, uno alla volta
    QString m_secret;               // credenziale del servizio in corso, solo durante l'invio
    QString m_account;
    QString m_credential;           // quale account sta usando l'invio (QRZ/eQSL: puo' essere di un profilo)
    QHash<QString, QString> m_lastResult;
    QHash<QString, bool> m_auto;
    QString m_adifFile;             // file temporaneo di TQSL
    QString m_lotwCheckpointNonce, m_lotwLogIdentity, m_lotwLogPath;
    QByteArray m_lotwFileIdentity;
    quint64 m_lotwOpenGeneration{0};
    QHash<qint64, QPair<QString, int>> m_lotwQsoVersions;
    QHash<qint64, QVariantList> m_lotwQslSnapshots;
    int m_accepted{0};
    int m_duplicates{0};
    int m_rejected{0};
    int m_removed{0};
    // CRX: i QSO cancellati qui da togliere anche li' ({id, "log:qso"}), e
    // quello per cui si aspetta la risposta.
    QList<QPair<qint64, QString>> m_deletions;
    qint64 m_deletingId{0};
    QTimer m_autoDelay;
    QTimer m_clubLogRecheck;
    QSet<QString> m_autoServices;
    core::qsl::AutomaticUploadQueue m_automaticUploads;
    // I conti della pagina, tenuti qui: services() si legge a ogni changed(),
    // anche durante un invio, e contarli ogni volta su un log grande fermava
    // il programma per secondi.
    bool backgroundReady() const;
    void refreshCounts();
    mutable bool m_countsValid{false};
    mutable bool m_countsScheduled{false};
    QHash<QString, int> m_pendingCounts;
    QList<QVariantMap> m_summaryRows;
    QThreadPool m_countPool;
    int m_countGeneration{0};
};

} // namespace decolog::app
