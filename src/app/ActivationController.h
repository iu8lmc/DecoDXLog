// DecoDXLog — la sessione di attivazione o di contest.
//
// Finche' e' aperta: ogni QSO prende la referenza dell'attivatore, il locatore del
// posto, l'etichetta e il numero progressivo; un nominativo gia' lavorato sulla
// stessa banda e nello stesso modo dentro la sessione e' un duplicato, anche se il
// QSO di prima e' di tre ore fa; i conteggi dicono quanto manca perche'
// l'attivazione valga (dieci QSO per POTA, quattro per SOTA).
#pragma once

#include "core/Activation.h"
#include "core/CallHistory.h"
#include "core/ContestRules.h"

#include <QObject>
#include <QUrl>
#include <QVariantList>
#include <QSet>
#include <QThreadPool>
#include <atomic>
#include <memory>
#include <QVariantMap>
#include <functional>

namespace decolog::core { class LogDatabase; class SotaCatalogue; class PotaCatalogue; }

namespace decolog::app {

class ActivationController : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(QObject* sotaCatalogue READ sotaCatalogue CONSTANT)
    Q_PROPERTY(QObject* potaCatalogue READ potaCatalogue CONSTANT)
    Q_PROPERTY(bool previewBusy READ previewBusy NOTIFY previewChanged)
    Q_PROPERTY(bool potaPageBusy READ potaPageBusy NOTIFY potaPageBusyChanged)
    Q_PROPERTY(bool contestReportBusy READ contestReportBusy NOTIFY contestReportBusyChanged)
    Q_PROPERTY(bool wpxSerialReviewBusy READ wpxSerialReviewBusy NOTIFY wpxSerialReviewBusyChanged)
    Q_PROPERTY(bool partitionExportBusy READ partitionExportBusy NOTIFY partitionExportChanged)
    Q_PROPERTY(QVariantMap previewResult READ previewResult NOTIFY previewChanged)
    Q_PROPERTY(QVariantMap state READ state NOTIFY changed)
    Q_PROPERTY(QString title READ title NOTIFY changed)
    Q_PROPERTY(int qsoCount READ qsoCount NOTIFY changed)
    Q_PROPERTY(int uncertainCount READ uncertainCount NOTIFY changed)
    Q_PROPERTY(int uniqueCalls READ uniqueCalls NOTIFY changed)
    Q_PROPERTY(int requiredQsos READ requiredQsos NOTIFY changed)
    Q_PROPERTY(int nextSerial READ nextSerial NOTIFY changed)
    Q_PROPERTY(QVariantList perBand READ perBand NOTIFY changed)
    Q_PROPERTY(QString lastQso READ lastQso NOTIFY changed)
    Q_PROPERTY(QString elapsed READ elapsed NOTIFY changed)
    Q_PROPERTY(QStringList kinds READ kinds CONSTANT)

public:
    struct Context {
        core::LogDatabase* db{nullptr};
        std::function<QString()> stationCall;
        std::function<QString()> stationGrid;
        std::function<qint64()> activeProfileId;
        std::function<void(const QString& category, const QString& text, const QString& level)> activity;
        std::function<void()> logChanged;
        std::function<void(qint64)> contestGeographySaved;
        // Dove sta la propria stazione: paese, continente e zone. Serve a sapere
        // quanto vale un QSO, che nei contest dipende da dove sono i due.
        std::function<core::ContestStation()> station;
        // Il paese e le zone di un nominativo, secondo il cty.csv.
        std::function<core::ContestStation(const QString& call)> locate;
        // Il nome di un'entita' DXCC, per le finestre dei moltiplicatori.
        std::function<QString(int dxcc)> dxccName;
        // Il progressivo da mandare quando e' condiviso sulla rete.
        std::function<int(int localNext)> takeSerial;
        std::function<void(bool on)> shareSerials;
        QString sotaCataloguePath; // Optional override, e.g. for isolated logs/tests.
        QString potaCataloguePath;
    };

    struct RecoveryAssignment {
        enum class Status { None, Resolved, Uncertain };
        Status status{Status::None};
        core::Activation session;
    };
    // Read-only, conservative lookup of a complete QSO interval in the journal.
    RecoveryAssignment recoveryAssignment(const core::AdifRecord& record) const;

    explicit ActivationController(Context context, QObject* parent = nullptr);
    ~ActivationController() override;
    QObject* sotaCatalogue() const;
    QObject* potaCatalogue() const;
    bool previewBusy() const { return m_previewBusy; }
    bool potaPageBusy() const { return m_potaPageBusy; }
    Q_INVOKABLE bool startPagedRunPartitionPreview(const QString& uuid);
    Q_INVOKABLE bool requestPotaReviewPage(qint64 afterId);
    Q_INVOKABLE bool requestExcludedPage(qint64 afterId);
    bool contestReportBusy() const { return m_contestReportBusy; }
    Q_INVOKABLE bool startContestReportPreview(const QUrl& file);
    Q_INVOKABLE bool startContestFindings(const QUrl &a, const QUrl &b, const QString &contest, const QString &fromA, const QString &toA, const QString &fromB, const QString &toB);
    Q_INVOKABLE bool startContestComparison(const QString &contest, const QString &fromA, const QString &toA, const QString &fromB, const QString &toB);
    Q_INVOKABLE bool requestContestGoals(const QString &contest, const QString &fromA, const QString &toA, const QString &fromB, const QString &toB,
                                         bool save, int targetA, int targetB, int revisionA, int revisionB, bool remove=false);
    Q_INVOKABLE bool startContestReportCandidates(const QVariantMap& row, int toleranceMinutes=0);
    Q_INVOKABLE bool isContestReportCandidateCurrent(qint64 id, const QString& uuid, int revision) const;
    Q_INVOKABLE bool archiveContestReportPreview();
    Q_INVOKABLE bool startContestReportHistory(qint64 beforeId = 0);
    Q_INVOKABLE bool startArchivedContestReportPreview(qint64 id, const QString& sha256);
    Q_INVOKABLE bool startContestReportExport(qint64 id, const QString& sha256, const QUrl& destination);
    bool partitionExportBusy() const { return m_partitionExportBusy; }
    Q_INVOKABLE bool startPartitionExport(const QVariantMap& group, const QUrl& destination);
    Q_INVOKABLE void cancelPartitionExport();
    QVariantMap previewResult() const { return m_previewResult; }
    Q_INVOKABLE bool startPartitionPreview();
    Q_INVOKABLE bool startRunPartitionPreview(const QString& uuid);
    Q_INVOKABLE QVariantList closedRuns(qint64 beforeRowId = 0) const;
    Q_INVOKABLE QString sessionReviewToken(const QString& uuid) const;
    Q_INVOKABLE QString sessionReviewSummary(const QString& uuid) const;
    Q_INVOKABLE QVariantMap sessionReviewTokens(const QString& uuid) const;
    Q_INVOKABLE QVariantMap sessionReviewHistory(const QString& uuid, const QString& token, qint64 afterId = 0) const;
    Q_INVOKABLE void cancelPartitionPreview();

    // Da chiamare quando il log e' aperto: la sessione sopravvive a una chiusura
    // del programma (sta nel database, non nelle impostazioni: e' del log).
    void load();

    bool active() const { return m_session.active; }
    QVariantMap state() const;
    QString title() const { return m_session.title(); }
    int qsoCount() const { return m_qsoCount; }
    int uncertainCount() const { return m_uncertainCount; }
    int uniqueCalls() const { return m_uniqueCalls; }
    int requiredQsos() const { return m_session.requiredQsos(); }
    int nextSerial() const { return m_session.nextSerial; }
    QVariantList perBand() const { return m_perBand; }
    QString lastQso() const { return m_lastQso; }
    QString elapsed() const;
    QStringList kinds() const;

    // {kind, reference, name, contestId, myGrid, tag, band, mode, serialEnabled, nextSerial}
    Q_INVOKABLE QString start(const QVariantMap& session);
    Q_INVOKABLE QString update(const QVariantMap& session);
    Q_INVOKABLE void stop();
    Q_INVOKABLE void refresh();
    // Gli id dei QSO della sessione, dal primo.
    Q_INVOKABLE QVariantList qsoIds() const;
    // Read-only, bounded internal period review for the currently open ARRL-10 session.
    Q_INVOKABLE QVariantMap arrl10SessionPeriodPreview(const QString& reviewedStartUtc) const;
    Q_INVOKABLE QString arrl10SuggestedStart(int year) const;
    Q_INVOKABLE bool isArrl10PeriodRowCurrent(const QVariantMap& row, const QVariantMap& preview) const;
    Q_INVOKABLE QVariantMap arrl10ReviewedScore(const QVariantMap& preview, const QVariantList& reviews) const;
    Q_INVOKABLE QVariantMap arrl10ExportSnapshot() const;
    Q_INVOKABLE qint64 firstArrl10UncertainQso() const;
    Q_INVOKABLE QVariantMap arrl10ReviewedScoreForMode(const QVariantMap& preview, const QVariantList& reviews, const QString& mode) const;
    Q_INVOKABLE QVariantMap arrl10OperatingReview(const QVariantMap& preview, const QString& intervals, bool complete) const;
    // Read-only grouped view of QSO reporting the active session UUID.
    Q_INVOKABLE QVariantMap partitionPreview() const;
    // Internal building block for paged review. Callers must compare the
    // returned group fingerprints before combining pages from separate reads.
    QVariantMap partitionPreviewPage(qint64 afterId, int limit) const;
    // Nome del file suggerito per l'invio (POTA e compagnia).
    Q_INVOKABLE QString suggestedFileName() const;
    // I contest che il programma conosce (quelli dell'enumerazione ADIF piu' i
    // contest ARI), filtrati per testo: {id, name, label}. Serve a scegliere
    // invece di scrivere a memoria un CONTEST_ID.
    Q_INVOKABLE QVariantList contests(const QString& search = {}) const;
    // Il nome di un identificativo, vuoto se non e' uno di quelli conosciuti.
    Q_INVOKABLE QString contestName(const QString& id) const;
    // Punti, moltiplicatori e punteggio della sessione, secondo il regolamento
    // del contest: {valid, points, geographyReview, multipliers, score, exchangeLabel, source,
    // bands: [{band, qsos, points, multipliers}]}. `valid` falso vuol dire che
    // di quel contest non si sanno le regole, e allora non si inventa un numero.
    Q_INVOKABLE QVariantMap score() const;
    Q_INVOKABLE bool isGeographyReviewCurrent(const QVariantMap& row) const;
    Q_INVOKABLE QVariantMap geographyReviewPage(int offset, const QString& expectedVersion = {}) const;
    Q_INVOKABLE QVariantMap duplicateReviewPage(int offset, const QString& expectedVersion = {}) const;
    Q_INVOKABLE QVariantMap exchangeReviewPage(int offset, const QString& expectedVersion = {}) const;
    Q_INVOKABLE QVariantMap eligibilityReviewPage(int offset, const QString& expectedVersion = {}) const;
    Q_INVOKABLE QString acceptContestGeography(const QVariantMap& row, const QString& expectedVersion);
    // Lo scambio ricevuto ha la forma che il contest vuole? Vuoto se va bene.
    Q_INVOKABLE QString checkExchange(const QString& exchange) const;
    // Quanto vale questo spot per il contest aperto: {points, pointsKnown, newMultiplier,
    // duplicate, label}. Serve al cluster, per far vedere subito quali spot
    // portano un moltiplicatore che non si ha ancora.
    // I moltiplicatori della gara, banda per banda: {bands: [...], kinds: [{kind,
    // label, perBand, rows: [{value, name, worked: {banda: true}, any}]}]}. Per le
    // zone e le province ci sono anche quelle che mancano, per vederle.
    Q_INVOKABLE QVariantMap multiplierMatrix() const;
    // Per un nominativo: i suoi moltiplicatori, dove sono gia' lavorati e dove
    // mancano. [{label, worked: [bande], needed: [bande], newHere}].
    Q_INVOKABLE QVariantList multiplierCheck(const QString& call, const QString& band) const;
    Q_INVOKABLE QVariantMap spotValue(const QString& call, const QString& band,
                                      const QString& mode) const;
    // Vero quando il contest aperto si fa in telegrafia: la finestra CW serve
    // solo allora.
    Q_INVOKABLE bool isCwContest() const;
    // Lo scambio che questa stazione probabilmente mandera', da mettere nel
    // campo mentre si scrive il nominativo: {value, from}. `from` e' "log" se
    // viene da un QSO gia' fatto con lei, "cty" se dal paese (le zone), vuoto
    // se non si puo' sapere (il progressivo, una sezione mai lavorata).
    Q_INVOKABLE QVariantMap suggestExchange(const QString& call) const;
    // Il file "call history" (formato N1MM) della gara aperta: "" se e' andata.
    Q_INVOKABLE QString loadCallHistory(const QUrl& file);
    Q_INVOKABLE void clearCallHistory();
    // Le regole di questa edizione: la scheda piu' quello che si e' cambiato.
    Q_INVOKABLE QVariantMap editionRules() const;
    // Il log e' cambiato fuori dalla sessione (un QSO corretto, cancellato,
    // importato): il punteggio in memoria non vale piu'.
    void invalidateScore();
    void geographySourceChanged();
    // Scrive l'ADIF della sessione. Restituisce un messaggio d'errore, o "".
    Q_INVOKABLE QString exportAdif(const QUrl& file);
    // Scrive il Cabrillo del contest. `info` sono le righe della testata:
    // {contest, callsign, categoryOperator, categoryPower, categoryMode,
    //  categoryBand, categoryAssisted, gridLocator, location, club, name,
    //  address, email, operators, claimedScore, soapbox}. Torna "" se e' andata.
    Q_INVOKABLE QString exportCabrillo(const QUrl& file, const QVariantMap& info);
    // La testata gia' riempita con quello che il programma sa.
    Q_INVOKABLE QVariantMap cabrilloDefaults() const;
    Q_INVOKABLE QVariantMap wpxSerialReview() const;
    Q_INVOKABLE bool requestWpxSerialReview();
    bool wpxSerialReviewBusy() const { return m_wpxSerialReviewBusy; }

    // ── Finestra contest ────────────────────────────────────────────────────
    // Gli ultimi QSO della sessione, dal piu' recente.
    Q_INVOKABLE QVariantList recentQsos(int limit = 12) const;
    // QSO all'ora sugli ultimi 10 e 60 minuti, moltiplicatori, ultimo scambio.
    Q_INVOKABLE QVariantMap rate() const;
    // Questo nominativo e' gia' stato lavorato in questa sessione, su questa
    // banda e in questo modo?
    Q_INVOKABLE bool wouldDuplicate(const QString& call, const QString& band, const QString& mode) const
    {
        return isDuplicate(call, band, mode);
    }

    // ── Usate dal controller principale ─────────────────────────────────────
    const core::Activation& session() const { return m_session; }
    // Il QSO sarebbe un duplicato di questa attivazione?
    bool isDuplicate(const QString& call, const QString& band, const QString& mode) const;
    // Aggiunge al record quello che la sessione impone.
    bool applyTo(core::AdifRecord& record, int serialOverride = 0) const;
    // Prepare a local serial inside a caller-owned batch without consuming it or
    // changing m_lastSerial. Returns false for shared/inactive sessions.
    bool applyLocalBatchSerial(core::AdifRecord& record, int serial, bool allowSharedSupplied = false) const;
    // Only call stage inside the caller's active write transaction. The in-memory
    // state is adopted separately after that transaction commits.
    bool stageLocalBatchSerial(int expectedNext, int newNext, const QString& sessionUuid, bool allowSharedSupplied = false);
    bool adoptCommittedLocalBatchSerial(int expectedNext, int newNext, const QString& sessionUuid, bool allowSharedSupplied = false);
    // Un QSO e' stato scritto: numero progressivo avanti e conteggi aggiornati.
    void qsoLogged();

signals:
    void changed();
    void previewChanged();
    void contestReportBusyChanged();
    void contestReportFinished(const QVariantMap& result);
    void wpxSerialReviewBusyChanged();
    void wpxSerialReviewFinished(const QVariantMap& result);
    void contestComparisonFinished(const QVariantMap& result);
    void contestFindingsFinished(const QVariantMap& result);
    void contestGoalsFinished(const QVariantMap& result);
    void contestReportCandidatesFinished(const QVariantMap& result);
    void contestReportArchiveFinished(bool success, const QString& message);
    void contestReportHistoryFinished(const QVariantMap& result);
    void contestReportExportFinished(bool success, const QString& message);
    void previewFinished(bool success);
    void potaPageBusyChanged();
    void potaReviewPageFinished(const QVariantMap& result);
    void excludedPageFinished(const QVariantMap& result);
    void partitionExportChanged();
    void partitionExportFinished(bool success, const QString& message);

private:
    bool requestActivationReviewPage(qint64 afterId, bool exclusions);
    void invalidatePreview();
    core::SotaCatalogue* m_sotaCatalogue{nullptr};
    core::PotaCatalogue* m_potaCatalogue{nullptr};
    QThreadPool m_previewPool;
    QThreadPool m_potaPagePool;
    std::shared_ptr<std::atomic_bool> m_potaPageCancel;
    bool m_potaPageBusy{false};
    bool m_nextPreviewPaged{false};
    QThreadPool m_contestReportPool;
    QThreadPool m_wpxSerialReviewPool;
    bool m_wpxSerialReviewBusy{false};
    QStringList m_goalSelection;
    QString m_goalLogPath, m_goalLogIdentity;
    quint64 m_goalLogGeneration{0};
    int m_goalRevisionA{-1}, m_goalRevisionB{-1}, m_goalGeneration{-1};
    QHash<qint64, QPair<QString,int>> m_contestCandidates;
    QString m_contestCandidatesLogPath;
    QString m_contestCandidatesLogIdentity;
    quint64 m_contestCandidatesLogGeneration{0};
    bool m_contestReportBusy{false};
    QByteArray m_contestReportSnapshot;
    QString m_contestReportLogPath;
    QString m_contestReportLogIdentity;
    QString m_contestReportSourceName;
    quint64 m_contestReportLogGeneration{0};
    QHash<qint64, QString> m_contestReportHistoryIds;
    QString m_contestReportHistoryPath;
    quint64 m_contestReportHistoryGeneration{0};
    QThreadPool m_partitionExportPool;
    std::shared_ptr<std::atomic_bool> m_partitionExportCancel;
    bool m_partitionExportBusy{false};
    std::shared_ptr<std::atomic_bool> m_previewCancel;
    quint64 m_previewGeneration{0};
    bool m_previewBusy{false};
    QVariantMap m_previewResult;
    QString m_previewSessionUuid;
    QString m_previewLogPath, m_previewLogIdentity;
    QByteArray m_previewFileIdentity;
    quint64 m_previewLogGeneration{0};
    // Il punteggio e i moltiplicatori gia' presi, calcolati una volta per QSO
    // e non una volta per ogni riquadro che li mostra: in gara li leggono
    // quattro finestre e ogni riga del cluster, e ricalcolarli ogni volta
    // voleva dire secondi di programma fermo a ogni QSO.
    struct ScoreCache {
        bool valid{false};
        QVariantMap score;
        QSet<QString> multipliers;
        QVariantList geographyRows;
        QVariantList duplicateRows;
        QVariantList exchangeRows;
        QVariantList eligibilityRows;
        quint64 version{0};
        qint64 dataVersion{-1};
        qint64 connectionChanges{-1};
        quint64 logGeneration{0};
    };
    mutable ScoreCache m_score;
    void buildScore() const;
    void ensureScoreCurrent() const;
    // I QSO della sessione come servono al conto, letti con una query sola.
    QList<core::ContestQso> sessionQsos() const;
    // Le chiavi dei moltiplicatori gia' in tasca, per sapere quali mancano.
    QSet<QString> workedMultipliers() const;
    void save();
    bool persistTransition(const core::Activation& next, const QString& event);
    void recount();
    // La scheda della gara aperta con le modifiche di questa edizione.
    core::ContestRules currentRules() const;
    // Lo scambio dal log o dal paese, senza il call history.
    QVariantMap suggestFromLog(const QString& call) const;
    void loadHistoryOfSession();
    core::CallHistory m_history;
    mutable int m_lastSerial{0};

    Context m_ctx;
    core::Activation m_session;
    int m_qsoCount{0};
    int m_uncertainCount{0};
    int m_uniqueCalls{0};
    QVariantList m_perBand;
    QString m_lastQso;
};

} // namespace decolog::app
