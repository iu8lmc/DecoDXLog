// DecoDXLog — il log su SQLite.
//
// Le colonne hanno i nomi ADIF (db/schema.sql). Tutto quello che arriva in ADIF e
// non ha una colonna finisce in qso.adif_extra come JSON: un import seguito da
// un export restituisce gli stessi campi con gli stessi valori. Gli stati QSL
// (LoTW, eQSL, cartolina, Club Log, QRZ) vanno nella tabella qsl_status e
// tornano campi ADIF all'export.
#pragma once

#include "core/Adif.h"

#include <QDateTime>
#include <QByteArray>
#include <QJsonArray>
#include <QList>
#include <QSet>
#include <QSqlDatabase>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <functional>
#include <optional>

namespace decolog::core {

struct InsertResult {
    enum class Status { Inserted, Duplicate, Invalid, Error };
    Status  status{Status::Error};
    qint64  id{0};          // la riga scritta, o quella gia' presente se Duplicate
    QString message;
};

struct RoverInsertGuard {
    qint64 sessionId{0};
    QString sessionUuid;
    QString grid;
};

struct ExtensionQsoEvent {
    qint64 sequence{0};
    QString qsoUuid;
    QString previousQsoUuid;
    int revision{0};
    QString kind;
    QString service;
    QString recordedAt;
};

struct ExtensionQsoEventPage {
    bool ok{false};
    bool hasMore{false};
    bool gap{false};
    bool cursorAhead{false};
    qint64 prunedThrough{0};
    qint64 highWatermark{0};
    QList<ExtensionQsoEvent> events;
    QString error;
};

struct ContestNetChange {
    qint64 sequence{0};
    QString qsoUuid;
    QString previousQsoUuid;
    int revision{0};
    bool deleted{false};
};

struct ContestNetChangePage {
    bool ok{false};
    bool hasMore{false};
    QList<ContestNetChange> changes;
    QString error;
};

struct ArchivedContestReport {
    qint64 id{0};
    QString sha256;
    QString filename;
    QString contest;
    QString ownCall;
    QString importedAt;
};

struct ContestSerialReservation {
    bool ok{false};
    bool replayed{false};
    int serial{0};
    QString error;
};

struct ContestSerialRequest {
    bool ok{false};
    bool replayed{false};
    bool blocked{false};
    bool matchedGrant{false};
    QString scope, requester, requestId, authority, state, useId, error, blockReason;
    int minimum{0};
    int serial{0};
};

struct ImportResult {
    bool cancelled{false};
    int read{0};
    int inserted{0};
    int duplicates{0};
    int invalid{0};
    int missingUtc{0};
    int qslRecords{0};
    QStringList preservedExtraFields;
    QList<qint64> insertedIds;
    QStringList errors;     // i primi problemi, per mostrarli all'operatore
};

struct ImportUndoIssue {
    qint64 qsoId{0};
    QString call;
    QString reason; // unavailable, no_baseline, revision, changed, failed
};

struct ImportUndoResult {
    qint64 batchId{0};
    QString batchUuid;
    qint64 journalRevision{-1};
    int eligible{0};
    int deleted{0};
    int alreadyDeleted{0};
    int changed{0};
    int unavailable{0};
    int failed{0};
    bool cancelled{false};
    QStringList errors;
    QList<ImportUndoIssue> issues;
    int issuesOmitted{0};
};

struct EnrichmentEntry {
    qint64 qsoId{0};
    QString field;
    QString previousValue;
    QString value;
    QString source;
    QString kind; // received | declared | inferred
    QString acquiredAt;
    QString validFrom;
    QString validTo;
};

struct BulkEditResult {
    int changed{0};
    int unchanged{0};       // avevano gia' quel valore, o il campo pieno con "solo dove e' vuoto"
    int failed{0};
    QStringList errors;     // i primi, con il nominativo
    QList<qint64> changedIds;
    QStringList pendingServices;
};

struct MergeGroup {
    qint64 keep{0};
    QList<qint64> others;
    QHash<qint64, QString> expectedFingerprints; // optional for legacy callers
};

struct RepairBatchResult {
    BulkEditResult changes;
    QList<qint64> emptiedIds;
};

struct MergeBatchResult {
    QList<qint64> keptIds;
    QList<qint64> removedIds;
    int failed{0};
    QStringList errors;
    QStringList pendingServices;
};

struct ApiIdempotencyRecord {
    QByteArray requestBody;
    int status{0};
    QByteArray contentType;
    QByteArray responseBody;
    QString createdAt;
    std::optional<QByteArray> requestFormat;
    std::optional<QByteArray> requestApp;
};

struct ConfirmationResult {
    enum class Status { Confirmed, AlreadyConfirmed, Ambiguous, NotFound, Invalid, Error };
    Status  status{Status::NotFound};
    qint64  id{0};
    bool detailsUpdated{false};
    QStringList detailConflicts;
    QList<qint64> candidates;
    QString message;
};

struct WorkedEntry {
    QDateTime on;
    QString   band;
    QString   mode;         // il sottomodo se c'e': FT2, non MFSK
    QString   lotwRcvd;
};

struct WorkedBefore {
    int         count{0};
    QStringList bands;
    QStringList modes;
    QDateTime   last;
    QString     lastBand;
    QString     lastMode;
    QString     name;
    QString     qth;
    QString     gridsquare;
    QString     country;
    QString     state;          // stato USA, prefettura giapponese, provincia
    int         dxcc{0};
    int         cqz{0};
    int         ituz{0};
    qint64      lastId{0};
    QList<WorkedEntry> recent;   // le ultime cinque
};

struct QslState {
    QString service;        // lotw | qrz | clublog | eqsl | card
    QString sent{QStringLiteral("N")};
    QString sentDate;       // yyyyMMdd come in ADIF
    QString rcvd{QStringLiteral("N")};
    QString rcvdDate;
    QString remoteId;
    QString lastError;
    QString via;            // solo le cartacee: B bureau, D diretta, E elettronica
};

struct QslAttachment {
    qint64 id{0};
    QString sha256;
    QString filename;
    QString mime;
    qint64 size{0};
    QString createdAt;
};

struct StationProfile {
    qint64  id{0};
    QString uuid;
    QString name;
    QString stationCallsign;
    QString operatorCall;
    QString myGridsquare;
    int     myCqZone{0};
    int     myItuZone{0};
    int     myDxcc{0};
    QString myRig;
    QString myAntenna;
    double  defaultTxPwr{0.0};
    QString lotwStationLocation;
    QString awardAccount;
    QString operatingLocation;
    QString validFrom;
    QString validTo;
    qint64  operatorProfileId{0};
    qint64  operatingLocationId{0};
    int     dxccEntityId{0};
    bool    isDefault{false};
    bool    deleted{false};
    bool    dirty{true};
    int     revision{1};
    int     qsoCount{0};
};

struct HistoryEntry {
    qint64    id{0};
    int       revision{0};
    QString   reason;
    QDateTime recordedAt;
    AdifRecord record;
};

struct QsoMeta {
    QString uuid;
    int     revision{0};
    QString source;
    QString sourceApp;
    QString createdAt;
    QString updatedAt;
    bool    dirty{false};
    bool    deleted{false};
    qint64  stationProfileId{0};
};

struct CountRow {
    QString key;
    int     count{0};
};

// Su cosa contare le statistiche: un modo (FT2, FT8, CW, SSB...), un anno, una
// banda. Vuoto o zero vuol dire "tutto".
struct StatsFilter {
    QString mode;
    QString band;
    int     year{0};
    // I 60 metri nel DXCC anno per anno: come per i diplomi (AwardFilter).
    bool    count60m{false};
};

struct Ft2Award {
    int qsos{0};
    int dxccWorked{0};
    int dxccConfirmed{0};   // confermati su LoTW
    int gridsWorked{0};
    int gridsConfirmed{0};
};

struct LogSessionToken {
    QString path;
    QString identity;
    QByteArray fileIdentity;
    quint64 generation{0};
};

class LogDatabase {
public:
    LogDatabase();
    // Trusted schema column for a directly mapped ADIF field, or empty.
    static QString adifStorageColumn(const QString& name);
    // Trusted service and status column for a structured QSL ADIF field.
    static QPair<QString, QString> adifQslStorage(const QString& name);
    ~LogDatabase();
    LogDatabase(const LogDatabase&) = delete;
    LogDatabase& operator=(const LogDatabase&) = delete;

    // Crea il file e lo schema se mancano. ":memory:" per i test.
    bool open(const QString& path);
    // Read-only connection to an existing, already migrated log.
    bool openReadOnly(const QString& path, int busyTimeoutMs = 100);
    bool openExistingReadWrite(const QString& path);
    QString identity() const;
    // Connection-local SQLite change token; compare only on this same open connection.
    qint64 dataVersion() const;
    qint64 connectionChanges() const;
    void close();
    bool isOpen() const;
    QString path() const { return m_path; }
    QByteArray openFileIdentity() const { return m_openFileIdentity; }
    bool fileIdentityMatchesOpen() const;
    quint64 openGeneration() const { return m_openGeneration; }
    std::optional<LogSessionToken> sessionToken() const;
    bool matchesSessionToken(const LogSessionToken& token) const;
    QString lastError() const { return m_lastError; }
    int schemaVersion() const;

    QSqlDatabase connection() const;

    std::optional<ApiIdempotencyRecord> apiIdempotency(const QString& key, QString* error = nullptr) const;
    bool saveApiIdempotency(const QString& key, const ApiIdempotencyRecord& record);
    bool claimApiIdempotency(const QString& key, const ApiIdempotencyRecord& pending);
    bool finishApiIdempotency(const QString& key, const QByteArray& owner, const ApiIdempotencyRecord& result);
    // Stage only inside the transaction containing the keyed QSO write.
    bool stageApiPostCommit(const QString& key, const QByteArray& token, const QList<qint64>& ids);
    int apiPostCommitPendingCount(const QString& key, QString* error = nullptr) const;
    bool clearApiPostCommit(const QString& key, const QByteArray& token);
    QString apiIdempotencyLockPath(const QString& key) const;
    QVariantMap unresolvedApiRequests(const QString& after = {}) const;
    QVariantMap pendingApiDispatches(const QString& after = {}) const;
    QVariantMap pendingApiDispatchContacts(const QString& rowId, int offset, const QString& snapshot = {}) const;
    bool acknowledgeApiDispatch(const QString& rowId, const QString& reviewToken, QString* error = nullptr);
    bool markApiRequestReviewed(const QString& rowId, const QString& reviewToken, QString* error = nullptr);
    static bool reviewedApiRequestMatches(const QByteArray& stored, const QByteArray& body);

    // Finestra dei duplicati, in secondi: per i QSO dai programmi digitali e per
    // quelli scritti a mano (l'ora a mano e' approssimativa).
    void setDedupWindows(int digitalSeconds, int manualSeconds);
    int dedupWindowSeconds(bool manual) const { return manual ? m_dedupManual : m_dedupDigital; }

    // ── QSO ──────────────────────────────────────────────────────────────────
    std::optional<InsertResult> preflightQso(const AdifRecord& record, bool manual = false) const;
    std::optional<bool> contestSerialUsedInSession(const QString& sessionUuid, int serial, QString* error = nullptr) const;
    std::optional<bool> contestSerialUsedInSessionBand(const QString& sessionUuid, int serial, const QString& band, QString* error = nullptr, qint64 excludeQsoId = 0, bool includeDeleted = false) const;
    static QString contestSerialBandScope(const QString& eventId, const QString& band);
    bool setContestBandEventBeforeRequests(const QString& sessionUuid, const QString& expectedEvent, const QString& newEvent, QString* error = nullptr);
    QVariantMap contestBandEventReview(const QString& sessionUuid, int offset = 0, const QString& expectedEvent = {}) const;
    InsertResult insertManualQsoWithSessionSerial(const AdifRecord& record, const QString& sourceApp,
                                                  qint64 stationProfileId, qint64 radioSessionId, qint64 radioMemberId,
                                                  std::optional<RoverInsertGuard> roverGuard = {});
    InsertResult insertQso(const AdifRecord& record,
                           const QString& source,
                           const QString& sourceApp = {},
                           bool manual = false,
                           qint64 stationProfileId = 0,
                           bool checkDuplicate = true,
                           qint64 radioSessionId = 0, qint64 radioMemberId = 0,
                           std::optional<RoverInsertGuard> roverGuard = {});
    // bandEventId selects a band-scoped grant bound to an active CQ WPX session;
    // the caller remains responsible for choosing the correct event identity.
    InsertResult insertQsoWithContestSerial(const AdifRecord& record, const QString& source,
                                            const QString& scope, const QString& requester,
                                            const QString& requestId, const QString& authority,
                                            const QString& sourceApp = {}, bool manual = false,
                                            qint64 stationProfileId = 0, bool checkDuplicate = true,
                                            qint64 radioSessionId = 0, qint64 radioMemberId = 0,
                                            std::optional<RoverInsertGuard> roverGuard = {}, const QString& bandEventId = {});
    // Metadata only, from schema 28 onwards. Existing QSO need an initial
    // inventory; the sequence is local to this database, not a peer ACK.
    ContestNetChangePage contestNetChangesAfter(qint64 sequence, int limit) const;
    ExtensionQsoEventPage extensionEventsAfter(const QString& logIdentity, qint64 sequence, int limit) const;

    // Riscrive un QSO: la versione precedente va in qso_history, revision sale di
    // uno, dirty torna a 1. `stationProfileId` < 0 lascia il profilo com'e'.
    InsertResult updateQso(qint64 id, const AdifRecord& record,
                           qint64 stationProfileId = -1,
                           const QString& reason = QStringLiteral("edit"));

    InsertResult updateQsoGuarded(qint64 id, AdifRecord record, qint64 stationProfileId,
                                  const QString& expectedUuid, int expectedRevision,
                                  const QSet<QString>& touchedFields, const QString& activationToken = {},
                                  const std::optional<AdifRecord>& expectedQsl = std::nullopt);
    InsertResult resolveAmbiguousExtra(qint64 id, const QString& expectedUuid, int expectedRevision,
                                      const QString& expectedRaw, const QMap<QString,QString>& chosenKeys);
    QString activationRunToken(const QString& uuid, bool includeHistory = true) const;

    // Preserves the complete original report bytes, without changing QSO.
    qint64 archiveContestReport(const QByteArray& bytes, const QString& filename, QString* error = nullptr,
                               const QString& expectedIdentity = {});
    QList<ArchivedContestReport> contestReports(int limit = 100) const;
    QByteArray contestReportBytes(qint64 id) const;

    // A persistent allocator on this log only. Scope and requester identities
    // must be agreed by the network protocol; this does not elect a server.
    ContestSerialReservation reserveContestSerial(const QString& scope, const QString& requester,
                                                   const QString& requestId, int minimum);
    std::optional<int> contestSerialHighWater(const QString& scope, QString* error = nullptr) const;
    ContestSerialRequest beginContestSerialRequest(const QString& scope, const QString& requester, const QString& requestId,
                                                   const QString& authority, int minimum, const QString& activationSession = {},
                                                   const QString& expectedContestId = {}, const QString& bandEventId = {});
    QString contestSerialActivationSession(const QString& scope, const QString& requester, const QString& requestId,
                                           QString* error = nullptr) const;
    bool bindLegacyContestSerialRequest(const ContestSerialRequest& expected, const QString& activationSession, QString* error = nullptr,
                                       const QString& expectedContestId = {});
    ContestSerialRequest activeContestSerialRequest(const QString& scope, const QString& requester) const;
    ContestSerialRequest contestSerialRequest(const QString& scope, const QString& requester, const QString& requestId) const;
    QVariantMap consumedBandSerialForQso(const QString& qsoUuid) const;
    QVariantMap reviewMissingConsumedBandAssociation(qint64 qsoId) const;
    bool repairConsumedBandAssociation(qint64 qsoId, const QString& expectedUuid, int expectedRevision,
                                       const QString& scope, const QString& requester, const QString& requestId,
                                       const QString& authority, const QString& session, QString* error = nullptr);
    ContestSerialRequest acceptContestSerialGrant(const QString& scope, const QString& requester, const QString& requestId,
                                                  const QString& authority, int serial);
    bool retirePendingBandSerialRequest(const QString& session, const QString& scope, const QString& requester,
                                        const QString& requestId, const QString& authority, QString* error = nullptr);
    bool retireReviewedBandSerialRequest(const QString& session, const QString& scope, const QString& requester,
                                         const QString& requestId, const QString& authority, const QString& expectedState,
                                         int expectedSerial, QString* error = nullptr);
    ContestSerialRequest consumeContestSerialGrant(const QString& scope, const QString& requester, const QString& requestId,
                                                   const QString& useId);

    // Cancellazione morbida: la riga resta, marcata deleted, e lo storico la
    // conserva.
    bool softDeleteQso(qint64 id);
    BulkEditResult softDeleteBatch(const QList<qint64>& ids,
                                   const std::function<void(int, int)>& progress = {});
    bool recordEnrichment(const QList<EnrichmentEntry>& entries);
    bool confirmInferredState(qint64 qsoId);
    QList<EnrichmentEntry> enrichments(qint64 qsoId) const;
    bool readEnrichments(qint64 qsoId, QList<EnrichmentEntry>* rows, QString* error = nullptr) const;
    bool undoEnrichment(qint64 qsoId, const QString& field);

    // Lo stesso valore in un campo di molti QSO, ognuno con la sua revisione
    // nello storico ("bulk"): una correzione in blocco si disfa QSO per QSO.
    // `onlyEmpty`: solo dove il campo e' vuoto. Un valore vuoto svuota il campo.
    // Uno stato QSL messo a Y prende la data di oggi, se non ne ha una. Il campo
    // "@profile" e' il profilo di stazione (il valore e' il suo id). A blocchi
    // a blocchi, ognuno nella sua transazione, e dopo ogni blocco `progress`.
    BulkEditResult bulkEdit(const QList<qint64>& ids, const QString& field, const QString& value, bool onlyEmpty,
                            const std::function<void(int done, int total)>& progress = {},
                            const QStringList& automaticServices = {});

    // I doppioni: stesso nominativo, banda, gruppo di modo (CW, fonia, digitali)
    // e profilo di stazione, e ognuno entro `windowSeconds` dal QSO prima. Un
    // gruppo per lista, gli id in ordine di tempo; al massimo `limit` gruppi.
    QList<QList<qint64>> duplicateGroups(int windowSeconds, int limit = 5000, QString* error = nullptr) const;
    QString mergeReviewFingerprint(qint64 id) const;

    // Unisce dei doppioni in `keep`: prende dagli altri i campi che gli mancano,
    // le conferme (una Y vince), le etichette e il riferimento remoto dove lui
    // non ne ha; gli altri si cancellano (morbido, restano nello storico).
    InsertResult mergeQsos(qint64 keep, const QList<qint64>& others);
    MergeBatchResult mergeBatch(const QList<MergeGroup>& groups, const QStringList& automaticServices = {},
                                const std::function<void(int, int)>& progress = {});

    // Il log conosce gia' questo QSO? Stessa banda, ora entro la finestra dei
    // doppioni digitali, e lo stesso nominativo: adesso o in una versione
    // precedente, anche se poi e' stato cancellato. Per chi recupera QSO da un
    // altro log: un QSO corretto o cancellato qui non deve tornare.
    bool knowsQso(const AdifRecord& record) const;

    // Gli ultimi QSO (non cancellati), del nominativo se c'e', dal piu' recente.
    QList<qint64> latestIds(const QString& call, int limit) const;

    // Il QSO (non cancellato) che ha `value` nel campo ADIF senza colonna
    // `field` (in adif_extra), cercato vicino a `referenceTime` (un giorno prima e dopo)
    // se l'ora e' valida: l'ID di N1MM, il numero di un altro log.
    std::optional<qint64> findByExtra(const QString& field, const QString& value, const QDateTime& referenceTime = {}) const;

    // Il record ADIF completo di un QSO: colonne, stati QSL e adif_extra.
    std::optional<AdifRecord> record(qint64 id) const;
    // Like record(), but reports QSO or QSL query failures instead of treating
    // an unreadable QSL table as an empty set.
    std::optional<AdifRecord> recordChecked(qint64 id, QString* error) const;
    std::optional<QsoMeta> meta(qint64 id) const;
    QList<QslState> qslStatus(qint64 id) const;
    bool readQslStatus(qint64 id, QList<QslState>* rows, QString* error = nullptr) const;
    QList<HistoryEntry> history(qint64 id) const;
    // Rimette in vigore una versione dello storico (diventa una nuova revisione).
    InsertResult restoreRevision(qint64 id, qint64 historyId);

    // Una conferma arrivata da un servizio ("lotw", "qrz", "eqsl"): il record ha
    // CALL, BAND (o FREQ), MODE/SUBMODE, QSO_DATE, TIME_ON e QSLRDATE, piu' i
    // dettagli che il servizio conosce (GRIDSQUARE, CQZ, ITUZ, DXCC, STATE, CNTY,
    // IOTA). Il QSO si cerca per nominativo, banda, gruppo di modi e ora entro
    // `windowSeconds` (LoTW tollera mezz'ora); diventa confermato con una nuova
    // revisione, e i dettagli riempiono solo i campi vuoti.
    // `onlyProfiles` e `exceptProfiles` limitano i QSO a quelli di alcuni profili
    // di stazione (0 = senza profilo): un account di un profilo conferma solo i
    // suoi QSO, quello generale tutti gli altri.
    ConfirmationResult applyConfirmation(const QString& service, const AdifRecord& confirmation,
                                         int windowSeconds = 1800, const QList<qint64>& onlyProfiles = {},
                                         const QList<qint64>& exceptProfiles = {}, bool retainLotwGridObservation = false,
                                         bool matchOnly = false);
    // Stores an observation separately; it does not assert a match or award credit.
    bool recordLotwGridObservation(qint64 qsoId, const QString& grid, const QString& vuccGrids, QString* error = nullptr);
    QVariantMap lotwGridObservationPage(qint64 qsoId, const QString& uuid, int revision, qint64 beforeId = 0) const;

    ImportResult importAdif(const QByteArray& data, const QString& source = QStringLiteral("import"),
                            qint64 stationProfileId = 0);
    // Lo stesso, a blocchi di `batchSize` QSO, ognuno nella sua transazione, e
    // dopo ogni blocco `progress(fatti, totale)`. Fra un blocco e l'altro chi
    // scrive un QSO dalla radio passa: un'importazione da un milione di QSO
    // non tiene il log chiuso per minuti. Optional cancellation rolls back the
    // current batch; previously committed batches remain and are reported.
    using ImportProgress = std::function<void(int done, int total)>;
    ImportResult importAdif(const QByteArray& data, const QString& source, qint64 stationProfileId,
                            const ImportProgress& progress, int batchSize, const std::function<bool()>& cancelled = {},
                            bool keepPossibleDuplicates = false, const QByteArray& expectedFileIdentity = {});
    // Called initially with total=-1, before each item and at completion. False cancels.
    ImportUndoResult undoLatestImport(const std::function<bool(int done, int total)>& progress = {},
                                      bool preview = false, qint64 expectedBatchId = 0,
                                      const QString& expectedBatchUuid = {}, qint64 expectedJournalRevision = -1,
                                      const QString& expectedLogIdentity = {}, const QByteArray& expectedFileIdentity = {});
    QByteArray   exportAdif(const QString& programVersion = {}) const;
    QByteArray   exportAdif(const QList<qint64>& ids, const QString& programVersion = {}) const;
    // Requires a connection without an active transaction; validates and exports
    // from one SQLite snapshot. Empty output means failure, with details in error.
    QByteArray   exportAdifChecked(const QList<qint64>& ids, bool all, const QString& programVersion, QString* error) const;

    int qsoCount() const;
    // I QSO fatti dal … al … (yyyy-MM-dd, in UTC, estremi compresi: «fino al»
    // comprende tutto quel giorno). Un estremo vuoto e' aperto: dal primo QSO,
    // o fino all'ultimo. In ordine di tempo, come li scrive l'export.
    QList<qint64> qsoIdsBetween(const QString& fromIso, const QString& toIso) const;
    int qsoCountBetween(const QString& fromIso, const QString& toIso) const;
    // Cambia ogni volta che il log cambia, da questa connessione o da un'altra
    // (un import o una modifica in blocco su un altro filo), e costa niente:
    // per sapere se vale la pena ricontare qualcosa.
    QString changeStamp() const;
    int dirtyCount() const;
    int conflictCount() const;
    WorkedBefore workedBefore(const QString& call, qint64 locationQsoId = 0) const;

    // Bande e modi (FT2, non MFSK) in cui un'entita' DXCC e' gia' stata lavorata.
    struct DxccWorked { int count{0}; QStringList bands; QStringList modes; };
    DxccWorked dxccWorked(int dxcc) const;

    // Una casella della griglia banda x modo: quanti QSO ci sono dentro e come
    // sono confermati. E' quello che serve per rispondere alla domanda vera
    // mentre si chiama: "questo, su questa banda, mi manca?".
    struct BandModeSlot {
        QString band;
        QString group;        // CW | PHONE | DATA
        int     count{0};
        bool    lotw{false};
        bool    eqsl{false};
        bool    card{false};
        bool    clublog{false};
        bool    qrz{false};
        bool confirmed() const { return lotw || eqsl || card || clublog || qrz; }
    };
    // Le caselle di un nominativo e quelle di tutta la sua entita' DXCC.
    QList<BandModeSlot> bandModeSlotsForCall(const QString& call) const;
    QList<BandModeSlot> bandModeSlotsForDxcc(int dxcc) const;
    QVariantList qsosForBandModeSlot(const QString& call, int dxcc, const QString& band,
                                    const QString& group, bool* ok = nullptr) const;
    // Tutti i QSO in forma compatta per DecoLink: [call, banda, modo, data yyyyMMdd,
    // locatore a 4, confermato 0/1], con le conferme accettate indicate.
    QList<QJsonArray> workedRows(bool confirmLotw, bool confirmCard, bool confirmEqsl) const;
    // Gli id dei QSO confermati da almeno uno dei servizi scelti, in una query:
    // chi scorre tutto il log li guarda qui invece di chiederli QSO per QSO.
    QSet<qint64> confirmedIds(bool lotw, bool card, bool eqsl) const;
    // Gli id confermati da un servizio solo ("lotw", "card", "eqsl"...).
    QSet<qint64> confirmedIds(const QString& service, QString* error = nullptr) const;
    static QJsonArray workedRow(const QString& call, const QString& band, const QString& mode,
                                const QString& submode, const QString& isoOn, const QString& grid, bool confirmed);
    // QSO senza numero DXCC, per completarli dal cty.csv.
    QList<qint64> idsWithoutDxcc() const;

    // QSO senza locatore: quelli che vale la pena chiedere al callbook. Il nome
    // manca a quasi tutti i QSO digitali e non e' un buon motivo per bussare al
    // servizio ventimila volte; il locatore invece serve, e arriva col nome.
    // In ordine dal piu' recente, che e' quello che interessa prima.
    QList<qint64> idsMissingCallbookData(int limit = 0) const;

    // QSO con un campo di testo rovinato da un vecchio import ADIF: la lunghezza
    // contata in byte anziche' in caratteri tagliava il valore a meta' e ci
    // lasciava dentro il pezzo del tag successivo ("Vilnius<GRIDSQ").
    QList<qint64> idsWithDamagedText() const;
    RepairBatchResult repairDamagedFields(const std::function<void(int, int)>& progress = {});
    BulkEditResult updateRecordsBatch(const QList<qint64>& ids, const QString& reason,
                                      const std::function<bool(qint64, AdifRecord&)>& change,
                                      const std::function<void(int, int)>& progress = {});

    // E' il primo QSO FT2 con il suo DXCC, in ordine di tempo?
    bool isFirstFt2Dxcc(qint64 id) const;
    Ft2Award ft2Award() const;
    QList<CountRow> countByBand() const;
    QList<CountRow> countByMode() const;
    // Solo quali bande e modi ci sono, senza contarli: dall'indice delle bande
    // e dei modi, senza leggere il log. Per i menu dei filtri e le colonne dei
    // diplomi. Anche quelli dei QSO cancellati: in un menu non fanno danno.
    QStringList bandsInLog() const;
    QStringList modesInLog() const;
    // QSO per numero DXCC (chiave = numero), dal piu' lavorato.
    QList<CountRow> countByDxcc() const;
    // Statistiche nel tempo: chiave "2026", "2026-09", "00".."23", continente.
    QList<CountRow> countByYear(const StatsFilter& filter = {}) const;
    QList<CountRow> countByMonth(int months, const StatsFilter& filter = {}) const;
    QList<CountRow> countByHour(const StatsFilter& filter = {}) const;
    QList<CountRow> countByContinent(const StatsFilter& filter = {}) const;
    QList<CountRow> countByBand(const StatsFilter& filter) const;
    QList<CountRow> countByMode(const StatsFilter& filter) const;
    // Banda per ora UTC, per la mappa di calore: [{band, hour, count}].
    QList<QVariantMap> bandByHour(const StatsFilter& filter = {}) const;
    // Le entita' e i nominativi piu' lavorati.
    QList<CountRow> countByEntity(const StatsFilter& filter, int limit) const;
    QList<CountRow> countByCall(const StatsFilter& filter, int limit) const;
    // Banda per modo: [{band, mode, count}].
    QList<QVariantMap> bandByMode(const StatsFilter& filter = {}) const;
    // Come sono cresciuti i diplomi, anno per anno (cumulativo): [{year, dxcc,
    // dxccConfirmed, zones, grids, qsos}]. Confermato = LoTW o cartolina.
    QList<QVariantMap> awardProgress(const StatsFilter& filter = {}) const;
    // Totali: QSO, nominativi, entita', primo e ultimo QSO, giorno e ora migliori.
    QVariantMap statsSummary(const StatsFilter& filter = {}) const;
    // Gli anni presenti nel log, dal piu' recente.
    QStringList yearsInLog() const;
    // Per servizio: in coda (R/Q), inviati (Y), confermati (rcvd Y).
    QList<QVariantMap> qslSummary() const;
    // Locatori a quattro caratteri gia' lavorati, per la mappa.
    QStringList workedGrids(int limit = 4000) const;

    // ── Invio QSL ────────────────────────────────────────────────────────────
    // Lo stato di un servizio su un QSO, senza creare una revisione: l'invio di una
    // QSL non cambia il QSO, cambia quello che se ne e' fatto.
    bool setQslState(qint64 id, const QslState& state);
    bool writeQslState(qint64 id, const QslState& state, bool includeReceived);
    // I QSO ancora da mandare a un servizio (nessuna riga, o "N"/"R"/"Q"), dal piu'
    // vecchio. `limit` 0 = tutti.
    // `since`: solo i QSO da quel giorno in poi (UTC); non valida = tutti.
    QList<qint64> qsosToUpload(const QString& service, int limit = 0, const QDate& since = {}) const;
    // Preserve changes made by background QSL operations while an editor is open.
    static void mergeUneditedQslFields(AdifRecord& edited, const AdifRecord& current,
                                       const QSet<QString>& touched);
    // Conta anche le cancellazioni da mandare (CRX).
    int uploadPendingCount(const QString& service, const QDate& since = {}) const;
    // I servizi dove un QSO si corregge e si cancella, non solo si aggiunge:
    // oggi CRX Logbook.
    static QStringList editableServices();
    // Un QSO gia' su quei servizi e poi corretto qui torna in coda ("R"), e
    // partira' come modifica del QSO che hanno gia'.
    bool queueRemoteEdit(qint64 id);
    // Il nominativo di un QSO e' stato corretto: quello che LoTW, QRZ, Club Log, HRDLog ed eQSL
    // hanno ricevuto, senza che nessuno lo confermasse, e' il QSO sbagliato, e il giusto non e'
    // mai partito. Quei servizi tornano «da mandare» (R); i confermati restano come sono — una
    // conferma vuol dire che dall'altra parte il nominativo era giusto. Torna i servizi toccati.
    QStringList markSentForResend(qint64 id);
    // I QSO cancellati qui che il servizio ha ancora ("D"): {id, remote_id}.
    QList<QPair<qint64, QString>> remoteDeletions(const QString& service) const;
    // Il servizio non ha piu' il QSO: si dimentica il suo numero.
    bool forgetRemote(qint64 id, const QString& service);

    // ── Sync con DecoDXLog Cloud ───────────────────────────────────────────────
    // I QSO ancora da mandare, dal piu' vecchio. `limit` 0 = tutti.
    QList<qint64> dirtyQsos(int limit = 0) const;
    // Rimette in coda per il Cloud tutto il log: serve dopo aver svuotato il
    // server, quando lassu' non c'e' piu' niente da confrontare.
    int markAllDirty();
    // Il QSO come lo vuole il Cloud: uuid, revisione, le chiavi del confronto e
    // tutti i campi ADIF dentro "fields".
    QVariantMap syncRecord(qint64 id) const;
    qint64 idForUuid(const QString& uuid) const;
    // Il server l'ha preso: esce dalla coda, con la revisione che dice lui
    // (che puo' essere piu' alta, se ha risolto un conflitto).
    bool markSynced(qint64 id, int revision);
    // Only acknowledge the exact local revision sent to Cloud.
    bool acknowledgeCloudPush(const LogSessionToken& token, qint64 id, const QString& uuid, int sentRevision,
                              int serverRevision, const QString& duplicateUuid, const QVariantMap& sentRecord);
    // Il server dice che quel collegamento da lui sta sotto un altro uuid: ci si
    // allinea, o si toglie di mezzo il doppione se quell'uuid c'e' gia'.
    bool adoptUuid(qint64 id, const QString& serverUuid);
    // Un QSO che arriva dal Cloud: si scrive senza rimetterlo in coda.
    enum class RemoteResult { Inserted, Updated, Deleted, Skipped, Conflict, Failed };
    RemoteResult applyRemote(const QVariantMap& record);
    bool resolveCloudDeletion(const LogSessionToken& token, qint64 id, const QString& uuid,
                              int localRevision, int remoteRevision, const QVariantMap& sentRecord, bool keepLocal);
    // Il log non e' solo i QSO: i profili stazione viaggiano come documenti,
    // con la stessa regola di revisione.
    QList<QVariantMap> dirtyProfiles() const;
    bool markProfileSynced(const QString& uuid, int revision);
    bool acknowledgeCloudProfile(const LogSessionToken& token, const QVariantMap& sent, int revision);
    RemoteResult applyRemoteProfile(const QVariantMap& document);

    // Dove siamo arrivati col sync di questo account.
    QVariantMap syncState(const QString& account) const;
    bool setSyncState(const QString& account, const QVariantMap& values);

    // ── QSL di carta ─────────────────────────────────────────────────────────
    // La coda delle cartacee: `state` e' "queue" (da mandare), "sent", "received"
    // o "all". Ogni riga ha quello che serve a un'etichetta e alla tabella.
    QList<QVariantMap> cardRows(const QString& state, int limit = 0, const QList<qint64>& ids = {}) const;
    // Quante cartoline in coda, inviate, ricevute, e ricevute senza risposta:
    // contate da SQLite, senza leggere le righe.
    QVariantMap cardCounts() const;
    // Lo stato di una cartacea, conferma compresa (setQslState non tocca il
    // ricevuto, perche' per gli altri servizi lo scrive il download).
    bool setCardState(qint64 id, const QslState& state);
    // Allegati ricevuti: il contenuto resta nel database, viene deduplicato
    // per hash e puo' essere collegato a piu' QSO senza copie.
    enum class QslAttachmentError { None, StorageFailure, InconsistentExisting, QsoUnavailable, AttachmentNotFound };
    qint64 addQslAttachment(const QByteArray& data, const QString& filename, const QString& mime,
                            const QList<qint64>& qsoIds, QslAttachmentError* error = nullptr);
    QList<QslAttachment> qslAttachments(qint64 qsoId) const;
    QByteArray qslAttachmentData(qint64 attachmentId, QslAttachmentError* error = nullptr) const;

    // ── Etichette ────────────────────────────────────────────────────────────
    // Le etichette di un QSO (attivazione, contest, evento, portatile) stanno in
    // APP_DECOLOG_TAGS, separate da virgola: tornano uguali in un export ADIF.
    static QStringList splitTags(const QString& tags);
    static QString joinTags(const QStringList& tags);
    // Tutte le etichette del log con quanti QSO le hanno, dalla piu' usata.
    QList<CountRow> tagCounts() const;
    // Aggiunge o toglie un'etichetta a piu' QSO; ognuno cambiato diventa una
    // nuova revisione. Restituisce quanti QSO sono cambiati.
    int setTag(const QList<qint64>& ids, const QString& tag, bool add);
    BulkEditResult setTagBatch(const QList<qint64>& ids, const QString& tag, bool add,
                               const std::function<void(int, int)>& progress = {});

    // ── Profili stazione ─────────────────────────────────────────────────────
    QList<StationProfile> stationProfiles(bool includeDeleted = true) const;
    std::optional<StationProfile> stationProfile(qint64 id) const;
    // Crea (id 0) o aggiorna. Restituisce l'id, 0 in caso d'errore.
    qint64 saveStationProfile(const StationProfile& profile, bool preserveSharedMetadata = false);
    bool deleteStationProfile(qint64 id);
    // Il profilo che corrisponde a un nominativo di stazione (il predefinito, se piu' d'uno).
    qint64 profileForCallsign(const QString& stationCallsign) const;
    // Risolve l'identita' dichiarata da un QSO ricevuto da un programma esterno.
    // Prima usa STATION_CALLSIGN, poi OPERATOR se identifica un solo profilo.
    // In caso di ambiguita' torna 0: un QSO non deve finire in silenzio nel log
    // di un altro operatore.
    qint64 profileForIdentity(const QString& stationCallsign, const QString& operatorCall) const;

    // ── Impostazioni e manutenzione ──────────────────────────────────────────
    QString setting(const QString& key, const QString& fallback = {}) const;
    void    setSetting(const QString& key, const QString& value);
    bool    setSettingChecked(const QString& key, const QString& value);
    // Copia coerente del database, anche mentre e' aperto (VACUUM INTO).
    bool backupTo(const QString& filePath);

    // Data e ora ADIF (QSO_DATE + TIME_ON) in ISO-8601 UTC, come nello schema.
    static QString isoFromAdif(const QString& date, const QString& time);

private:
    InsertResult insertQsoImpl(const AdifRecord& record, const QString& source, const QString& sourceApp,
                               bool manual, qint64 stationProfileId, bool checkDuplicate,
                               qint64 radioSessionId, qint64 radioMemberId,
                               std::optional<RoverInsertGuard> roverGuard, bool verifiedBandGrant);
    struct Prepared;
    std::optional<Prepared> prepare(const AdifRecord& input, InsertResult& error) const;
    bool writeQsl(qint64 qsoId, const QList<QslState>& states, bool keepRemote);
    QString snapshotJson(qint64 id, QString* error = nullptr) const;
    bool applySchema();
    bool migrate();
    std::optional<qint64> findDuplicate(const QString& call, const QString& band,
                                        const QString& mode, const QString& submode,
                                        const QDateTime& on, int windowSeconds, QString* error = nullptr) const;

    QString m_connectionName;
    QString m_path;
    QByteArray m_openFileIdentity;
    quint64 m_openGeneration{0};
    int m_dedupDigital{120};
    int m_dedupManual{600};
    mutable QString m_lastError;
};

} // namespace decolog::core
