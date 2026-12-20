#include "core/LogDatabase.h"
#include <cmath>
#include "../StartupTrace.h"

#include "core/Modes.h"
#include "core/FileIdentity.h"
#include "core/LogTime.h"

#include "core/Bands.h"
#include "core/Maidenhead.h"
#include "core/LogMigration.h"
#include "core/ContestReport.h"

#include <QFile>
#include <QCoreApplication>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QCryptographicHash>
#include <QDataStream>
#include <QLockFile>
#include <QSaveFile>
#include <QScopeGuard>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QTimeZone>
#include <QUrl>
#include <QUrlQuery>
#include <QUuid>
#include <QVariant>
#include <algorithm>
#include <array>
#include <limits>
#include <memory>

namespace decolog::core {

namespace {

constexpr int kCurrentSchemaVersion = 48;

bool hasEssentialLogTables(const QSqlDatabase& db, QString* error)
{
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral("SELECT count(*) FROM sqlite_master WHERE type='table' AND name IN ('qso','qsl_status')")) || !q.next()) {
        if (error) *error=q.lastError().text(); return false;
    }
    if (q.value(0).toInt()!=2) {
        if (error) *error=QCoreApplication::translate("LogDatabase","Incomplete log database: essential QSO or QSL tables are missing."); return false;
    }
    for (const auto& check : {qMakePair(QStringLiteral("qso"),QSet<QString>{QStringLiteral("id"),QStringLiteral("call")}),
                              qMakePair(QStringLiteral("qsl_status"),QSet<QString>{QStringLiteral("qso_id"),QStringLiteral("service"),QStringLiteral("sent"),QStringLiteral("rcvd")})}) {
        q.prepare(QStringLiteral("SELECT name FROM pragma_table_info(?)")); q.addBindValue(check.first);
        if (!q.exec()) { if (error) *error=q.lastError().text(); return false; }
        QSet<QString> columns; while (q.next()) columns.insert(q.value(0).toString().toLower());
        if (q.lastError().isValid()) { if (error) *error=q.lastError().text(); return false; }
        QSet<QString> missing=check.second; missing.subtract(columns);
        if (!missing.isEmpty()) {
            if (error) *error=QCoreApplication::translate("LogDatabase","Incomplete log database: essential QSO or QSL columns are missing."); return false;
        }
    }
    return true;
}

enum class Kind { Text, Upper, Lower, Real, Integer };

struct Column {
    const char* adif;
    const char* column;
    Kind kind;
};

// I campi ADIF che hanno una colonna. CALL, BAND e MODE sono obbligatori; date e
// ore sono trattate a parte perche' due campi ADIF diventano una colonna sola.
constexpr std::array kColumns{
    Column{"CALL", "call", Kind::Upper},
    Column{"BAND", "band", Kind::Lower},
    Column{"BAND_RX", "band_rx", Kind::Lower},
    Column{"FREQ", "freq", Kind::Real},
    Column{"FREQ_RX", "freq_rx", Kind::Real},
    Column{"MODE", "mode", Kind::Upper},
    Column{"SUBMODE", "submode", Kind::Upper},
    Column{"RST_SENT", "rst_sent", Kind::Text},
    Column{"RST_RCVD", "rst_rcvd", Kind::Text},
    Column{"GRIDSQUARE", "gridsquare", Kind::Text},
    Column{"NAME", "name", Kind::Text},
    Column{"QTH", "qth", Kind::Text},
    Column{"COUNTRY", "country", Kind::Text},
    Column{"DXCC", "dxcc", Kind::Integer},
    Column{"CQZ", "cqz", Kind::Integer},
    Column{"ITUZ", "ituz", Kind::Integer},
    Column{"CONT", "cont", Kind::Text},
    Column{"STATE", "state", Kind::Text},
    Column{"CNTY", "cnty", Kind::Text},
    Column{"IOTA", "iota", Kind::Text},
    Column{"SOTA_REF", "sota_ref", Kind::Text},
    Column{"POTA_REF", "pota_ref", Kind::Text},
    Column{"WWFF_REF", "wwff_ref", Kind::Text},
    // Il programma di un QSO e il suo riferimento: "DCI" e "PR001", "GMA" e
    // "I/PI-001". I diplomi italiani viaggiano qui dentro.
    Column{"SIG", "sig", Kind::Text},
    Column{"SIG_INFO", "sig_info", Kind::Text},
    Column{"PROP_MODE", "prop_mode", Kind::Text},
    Column{"SAT_NAME", "sat_name", Kind::Text},
    Column{"SAT_MODE", "sat_mode", Kind::Text},
    Column{"TX_PWR", "tx_pwr", Kind::Real},
    Column{"COMMENT", "comment", Kind::Text},
    Column{"NOTES", "notes", Kind::Text},
    Column{"APP_DECOLOG_TAGS", "tags", Kind::Text},
};

// Campi ADIF degli stati QSL, un servizio per riga di qsl_status. Club Log non
// ha un "ricevuto" in ADIF.
struct QslFields {
    const char* service;
    const char* sent;
    const char* sentDate;
    const char* rcvd;
    const char* rcvdDate;
};

constexpr std::array kQslFields{
    QslFields{"lotw", "LOTW_QSL_SENT", "LOTW_QSLSDATE", "LOTW_QSL_RCVD", "LOTW_QSLRDATE"},
    QslFields{"qrz", "QRZCOM_QSO_UPLOAD_STATUS", "QRZCOM_QSO_UPLOAD_DATE",
              "QRZCOM_QSO_DOWNLOAD_STATUS", "QRZCOM_QSO_DOWNLOAD_DATE"},
    QslFields{"clublog", "CLUBLOG_QSO_UPLOAD_STATUS", "CLUBLOG_QSO_UPLOAD_DATE", "", ""},
    QslFields{"hrdlog", "HRDLOG_QSO_UPLOAD_STATUS", "HRDLOG_QSO_UPLOAD_DATE", "", ""},
    QslFields{"eqsl", "EQSL_QSL_SENT", "EQSL_QSLSDATE", "EQSL_QSL_RCVD", "EQSL_QSLRDATE"},
    QslFields{"card", "QSL_SENT", "QSLSDATE", "QSL_RCVD", "QSLRDATE"},
};

const Column* columnFor(const QString& adifName)
{
    for (const auto& c : kColumns) {
        if (adifName == QLatin1String(c.adif))
            return &c;
    }
    return nullptr;
}

QString nowIso()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
}

QDateTime parseIso(const QString& iso)
{
    return logtime::fromStoredQso(iso);
}

// Il valore nella forma che va in colonna. nullopt = non rappresentabile (es.
// DXCC non numerico): il campo resta intatto in adif_extra.
std::optional<QVariant> toColumnValue(const Column& c, const QString& value)
{
    switch (c.kind) {
    case Kind::Text:
        return QVariant(value);
    case Kind::Upper:
        return QVariant(value.trimmed().toUpper());
    case Kind::Lower:
        return QVariant(value.trimmed().toLower());
    case Kind::Real: {
        bool ok = false;
        const double v = value.trimmed().toDouble(&ok);
        if (!ok)
            return std::nullopt;
        return QVariant(v);
    }
    case Kind::Integer: {
        bool ok = false;
        const qlonglong v = value.trimmed().toLongLong(&ok);
        if (!ok)
            return std::nullopt;
        return QVariant(v);
    }
    }
    return std::nullopt;
}

QString fromColumnValue(const Column& c, const QVariant& v)
{
    if (v.isNull())
        return {};
    switch (c.kind) {
    case Kind::Real:
        // Frequenze in MHz con 6 decimali; le potenze senza zeri inutili.
        if (qstrcmp(c.column, "tx_pwr") == 0)
            return QString::number(v.toDouble());
        return QString::number(v.toDouble(), 'f', 6);
    case Kind::Integer:
        return QString::number(v.toLongLong());
    default:
        return v.toString();
    }
}

void addDateTime(AdifRecord& r, const QString& iso, const char* dateField, const char* timeField)
{
    if (iso.isEmpty())
        return;
    const QDateTime dt = parseIso(iso);
    if (!dt.isValid())
        return;
    r.set(QLatin1String(dateField), dt.toString(QStringLiteral("yyyyMMdd")));
    r.set(QLatin1String(timeField), dt.toString(QStringLiteral("HHmmss")));
}

bool isStatusFlag(const QString& v)
{
    return v.size() == 1 && v.at(0).isLetter();
}

// Il modo come lo legge un operatore: FT2 e non MFSK, ma SSB e non USB.
QString displayMode(const QString& mode, const QString& submode)
{
    return submode.isEmpty() || mode == QLatin1String("SSB") ? mode : submode;
}

AdifRecord recordFromSnapshot(const QString& json)
{
    AdifRecord r;
    const QJsonObject obj = QJsonDocument::fromJson(json.toUtf8()).object();
    const QJsonArray fields = obj.value(QStringLiteral("fields")).toArray();
    for (const auto& f : fields) {
        const QJsonArray pair = f.toArray();
        if (pair.size() == 2)
            r.set(pair.at(0).toString(), pair.at(1).toString());
    }
    return r;
}

} // namespace

// Un record ADIF gia' tradotto in colonne, stati QSL e campi extra.
struct LogDatabase::Prepared {
    QString call;
    QString band;
    QString mode;
    QString submode;
    QString on;
    QString off;
    QList<QPair<QString, QVariant>> columns;   // solo le colonne ADIF di kColumns
    QString extraJson;
    QList<QslState> qsl;
};

LogDatabase::LogDatabase()
    : m_connectionName(QStringLiteral("decolog-") + QUuid::createUuid().toString(QUuid::WithoutBraces))
{
}

LogDatabase::~LogDatabase()
{
    close();
}

QSqlDatabase LogDatabase::connection() const
{
    return QSqlDatabase::database(m_connectionName, false);
}

bool LogDatabase::isOpen() const
{
    return QSqlDatabase::contains(m_connectionName) && connection().isOpen();
}

bool LogDatabase::open(const QString& path)
{
    ++m_openGeneration;
    decolog::StartupSpan trace("LogDatabase::open");
    close();
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connectionName);
    db.setDatabaseName(path);
    if (!db.open()) {
        m_lastError = db.lastError().text();
        return false;
    }
    m_path = path;
    m_openFileIdentity=(path.isEmpty() || path==QLatin1String(":memory:")) ? QByteArray() : fileidentity::read(path);

    {
        QSqlQuery q(db);
        // Per connessione, non per file: vanno ripetute a ogni apertura.
        q.exec(QStringLiteral("PRAGMA foreign_keys = ON"));
        q.exec(QStringLiteral("PRAGMA busy_timeout = 3000"));
    }

    if (!applySchema()) {
        // Release this local handle before close() removes the named connection.
        db = QSqlDatabase();
        close();
        return false;
    }
    // Le statistiche per il pianificatore di SQLite: senza, un indice che
    // copre quasi tutto il log sembra una scorciatoia e rende lente le letture
    // di tutto il log. analysis_limit le tiene a pochi millisecondi anche su
    // un milione di QSO, e optimize le rifa' solo quando il log e' cambiato
    // molto.
    {
        QSqlQuery q(db);
        q.exec(QStringLiteral("PRAGMA analysis_limit = 400"));
        q.exec(QStringLiteral("PRAGMA optimize = 0x10002"));
    }
    return true;
}

bool LogDatabase::openReadOnly(const QString& path, int busyTimeoutMs)
{
    ++m_openGeneration;
    close();
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connectionName);
    db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=%1").arg(qBound(0,busyTimeoutMs,30000)));
    db.setDatabaseName(path);
    if (!db.open()) { m_lastError = db.lastError().text(); return false; }
    m_path = path;
    m_openFileIdentity=(path.isEmpty() || path==QLatin1String(":memory:")) ? QByteArray() : fileidentity::read(path);
    return true;
}

bool LogDatabase::openExistingReadWrite(const QString& path)
{
    ++m_openGeneration;
    close();
    QSqlDatabase db=QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),m_connectionName);
    db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_URI;QSQLITE_BUSY_TIMEOUT=3000"));
    QUrl uri=QUrl::fromLocalFile(QFileInfo(path).absoluteFilePath());
    QUrlQuery query; query.addQueryItem(QStringLiteral("mode"),QStringLiteral("rw")); uri.setQuery(query);
    db.setDatabaseName(uri.toString(QUrl::FullyEncoded));
    if (!db.open()) { m_lastError=db.lastError().text(); return false; }
    m_path=path;
    m_openFileIdentity=(path.isEmpty() || path==QLatin1String(":memory:")) ? QByteArray() : fileidentity::read(path);
    { QSqlQuery pragma(db);
      if (!pragma.exec(QStringLiteral("PRAGMA foreign_keys=ON"))) { m_lastError=pragma.lastError().text(); pragma=QSqlQuery(); db=QSqlDatabase(); close(); return false; } }
    const int schema=schemaVersion();
    if (schema<=0 || schema>kCurrentSchemaVersion) {
        if (schema<=0) m_lastError=QCoreApplication::translate("LogDatabase","Invalid or unreadable database schema version.");
        else
        m_lastError=QCoreApplication::translate("LogDatabase","This log uses a newer database schema. Open it with a newer version of DecoDXLog.");
        db=QSqlDatabase(); close(); return false;
    }
    if (!hasEssentialLogTables(db,&m_lastError)) { db=QSqlDatabase(); close(); return false; }
    return true;
}

QString LogDatabase::identity() const
{
    QSqlQuery q(connection());
    if (q.exec(QStringLiteral("SELECT uuid FROM log_identity WHERE id=1")) && q.next()) return q.value(0).toString();
    return {};
}

bool LogDatabase::fileIdentityMatchesOpen() const
{
    if (!isOpen()) return false;
    if (m_path.isEmpty() || m_path==QLatin1String(":memory:")) return true;
    return !m_openFileIdentity.isEmpty() && fileidentity::read(m_path)==m_openFileIdentity;
}

std::optional<LogSessionToken> LogDatabase::sessionToken() const
{
    if (!isOpen() || m_openFileIdentity.isEmpty() || !fileIdentityMatchesOpen()) return std::nullopt;
    const QString id=identity();
    if (id.isEmpty()) return std::nullopt;
    return LogSessionToken{m_path,id,m_openFileIdentity,m_openGeneration};
}

bool LogDatabase::matchesSessionToken(const LogSessionToken& token) const
{
    return isOpen() && !token.fileIdentity.isEmpty() && m_path==token.path && m_openGeneration==token.generation
        && m_openFileIdentity==token.fileIdentity && fileIdentityMatchesOpen() && identity()==token.identity;
}

qint64 LogDatabase::dataVersion() const
{
    if (!isOpen()) return -1;
    QSqlQuery q(connection());
    if (!q.exec(QStringLiteral("PRAGMA data_version")) || !q.next()) return -1;
    bool ok=false; const qint64 version=q.value(0).toLongLong(&ok);
    return ok ? version : -1;
}

qint64 LogDatabase::connectionChanges() const
{
    if (!isOpen()) return -1;
    QSqlQuery q(connection());
    if (!q.exec(QStringLiteral("SELECT total_changes()")) || !q.next()) return -1;
    bool ok=false; const qint64 changes=q.value(0).toLongLong(&ok);
    return ok ? changes : -1;
}

void LogDatabase::close()
{
    m_openFileIdentity.clear();
    if (!QSqlDatabase::contains(m_connectionName))
        return;
    {
        QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
        if (db.isOpen())
            db.close();
    }
    QSqlDatabase::removeDatabase(m_connectionName);
}

int LogDatabase::schemaVersion() const
{
    QSqlQuery q(connection());
    if (q.exec(QStringLiteral("SELECT MAX(version),COUNT(*),SUM(CASE WHEN typeof(version)!='integer' OR version<1 THEN 1 ELSE 0 END) FROM schema_version")) && q.next()
        && q.value(1).toLongLong()>0 && q.value(2).toLongLong()==0) {
        bool ok=false; const qlonglong version=q.value(0).toLongLong(&ok);
        if (ok && version>0) return version>std::numeric_limits<int>::max() ? std::numeric_limits<int>::max() : int(version);
    }
    return 0;
}

void LogDatabase::setDedupWindows(int digitalSeconds, int manualSeconds)
{
    m_dedupDigital = qMax(0, digitalSeconds);
    m_dedupManual = qMax(0, manualSeconds);
}

bool LogDatabase::applySchema()
{
    QSqlDatabase db = connection();
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral("SELECT 1 FROM sqlite_master WHERE type='table' AND name='schema_version'"))) {
        m_lastError=q.lastError().text(); return false;
    }
    const bool hasSchema=q.next();
    if (!hasSchema && q.lastError().isValid()) { m_lastError=q.lastError().text(); return false; }
    q.finish();
    if (hasSchema) {
        const int version=schemaVersion();
        if (version<=0 || version>kCurrentSchemaVersion) return migrate();
        if (!hasEssentialLogTables(db,&m_lastError)) return false;
        return migrate();
    }
    if (!q.exec(QStringLiteral("SELECT 1 FROM sqlite_master WHERE name NOT LIKE 'sqlite_%' AND type IN ('table','view','trigger','index') LIMIT 1"))) {
        m_lastError=q.lastError().text(); return false;
    }
    if (q.next()) { m_lastError=QCoreApplication::translate("LogDatabase","Existing database has no DecoDXLog schema; it was not initialized."); return false; }
    if (q.lastError().isValid()) { m_lastError=q.lastError().text(); return false; }
    q.finish();

    QFile file(QStringLiteral(":/decolog/schema.sql"));
    if (!file.open(QIODevice::ReadOnly)) {
        m_lastError = QStringLiteral("schema.sql missing from resources");
        return false;
    }

    // Via i commenti, poi un'istruzione per ';'. Lo schema non ha trigger, quindi
    // non ci sono ';' dentro le istruzioni.
    QString sql;
    for (const QString& line : QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'))) {
        const qsizetype comment = line.indexOf(QLatin1String("--"));
        sql += (comment >= 0 ? line.left(comment) : line) + QLatin1Char('\n');
    }

    QStringList pragmas;
    QStringList statements;
    for (const QString& raw : sql.split(QLatin1Char(';'))) {
        const QString stmt = raw.trimmed();
        if (stmt.isEmpty())
            continue;
        (stmt.startsWith(QLatin1String("PRAGMA"), Qt::CaseInsensitive) ? pragmas : statements) << stmt;
    }

    // journal_mode non si puo' cambiare dentro una transazione.
    for (const QString& p : pragmas)
        q.exec(p);

    if (!db.transaction()) {
        m_lastError = db.lastError().text();
        return false;
    }
    for (const QString& stmt : statements) {
        if (!q.exec(stmt)) {
            m_lastError = q.lastError().text() + QStringLiteral(" in: ") + stmt.left(80);
            db.rollback();
            return false;
        }
    }
    if (!db.commit()) {
        m_lastError = db.lastError().text();
        return false;
    }
    // New databases start from the resource schema and receive the same
    // transactional migrations as existing databases (including triggers).
    return migrate();
}

// Un log creato da una versione precedente si porta avanti un passo alla volta,
// ogni passo nella sua transazione. Gli schemi successivi non si aprono in scrittura.
bool LogDatabase::migrate()
{
    QSqlDatabase db = connection();
    const int version = schemaVersion();
    if (version<=0) { m_lastError=QCoreApplication::translate("LogDatabase","Invalid or unreadable database schema version."); return false; }
    if (version>kCurrentSchemaVersion) {
        m_lastError=QCoreApplication::translate("LogDatabase","This log uses a newer database schema. Open it with a newer version of DecoDXLog.");
        return false;
    }
    struct Step {
        int to;
        QStringList statements;
        // Un indice su una colonna che un log molto vecchio non ha: se manca, il
        // passo si segna fatto senza indice.
        const char* needsQsoColumn{nullptr};
    };
    const QList<Step> steps{
        {2, {QStringLiteral("ALTER TABLE qso ADD COLUMN tags TEXT")}},
        {3, {QStringLiteral("ALTER TABLE qsl_status ADD COLUMN via TEXT")}},
        {4, {QStringLiteral("ALTER TABLE qso ADD COLUMN sat_mode TEXT")}},
        {5, {QStringLiteral("ALTER TABLE qso ADD COLUMN sig TEXT"),
             QStringLiteral("ALTER TABLE qso ADD COLUMN sig_info TEXT")}},
        // I conti dell'FT2 cercano per sottomodo: senza indice, su un log da
        // un milione, erano sei secondi a ogni scheda di QSO aperta. E la
        // tabella chiede i QSO non cancellati in ordine di tempo: con un
        // indice solo di quelli, gli id escono senza toccare la tabella.
        {6, {QStringLiteral("CREATE INDEX IF NOT EXISTS idx_qso_submode ON qso(submode)"),
             QStringLiteral("CREATE INDEX IF NOT EXISTS idx_qso_live_time ON qso(qso_datetime_on) WHERE deleted = 0"),
             // Le etichette e i QSO per profilo: indici piccoli, solo delle
             // righe che servono, per i menu e l'elenco dei profili.
             QStringLiteral("CREATE INDEX IF NOT EXISTS idx_qso_tags ON qso(tags) WHERE IFNULL(tags, '') <> ''"),
             QStringLiteral("CREATE INDEX IF NOT EXISTS idx_qso_profile ON qso(station_profile_id) WHERE deleted = 0")},
         "submode"},
        {7, {QStringLiteral("CREATE TABLE IF NOT EXISTS qso_enrichment ("
                         "id INTEGER PRIMARY KEY, qso_id INTEGER NOT NULL REFERENCES qso(id) ON DELETE CASCADE, "
                         "field TEXT NOT NULL, previous_value TEXT, value TEXT NOT NULL, source TEXT NOT NULL, "
                         "kind TEXT NOT NULL, acquired_at TEXT NOT NULL, valid_from TEXT, valid_to TEXT)"),
             QStringLiteral("CREATE INDEX IF NOT EXISTS idx_enrichment_qso ON qso_enrichment(qso_id, field)"),
         }, nullptr},
        {8, {QStringLiteral("CREATE TABLE IF NOT EXISTS qsl_attachment ("
                         "id INTEGER PRIMARY KEY, sha256 TEXT NOT NULL UNIQUE, filename TEXT NOT NULL, "
                         "mime TEXT NOT NULL, size INTEGER NOT NULL, data BLOB NOT NULL, created_at TEXT NOT NULL)"),
             QStringLiteral("CREATE TABLE IF NOT EXISTS qsl_attachment_qso ("
                         "attachment_id INTEGER NOT NULL REFERENCES qsl_attachment(id) ON DELETE CASCADE, "
                         "qso_id INTEGER NOT NULL REFERENCES qso(id) ON DELETE CASCADE, "
                         "PRIMARY KEY (attachment_id, qso_id))"),
             QStringLiteral("CREATE INDEX IF NOT EXISTS idx_qsl_attachment_qso ON qsl_attachment_qso(qso_id)")}, nullptr},
        {9, {QStringLiteral("CREATE TABLE IF NOT EXISTS api_idempotency ("
                         "key TEXT PRIMARY KEY, request_body BLOB NOT NULL, status INTEGER NOT NULL, "
                         "content_type TEXT NOT NULL, response_body BLOB NOT NULL, created_at TEXT NOT NULL)"),
             QStringLiteral("CREATE INDEX IF NOT EXISTS idx_api_idempotency_created ON api_idempotency(created_at)")}, nullptr},
        {10, {QStringLiteral("ALTER TABLE station_profile ADD COLUMN award_account TEXT"),
              QStringLiteral("ALTER TABLE station_profile ADD COLUMN operating_location TEXT"),
              QStringLiteral("ALTER TABLE station_profile ADD COLUMN valid_from TEXT"),
              QStringLiteral("ALTER TABLE station_profile ADD COLUMN valid_to TEXT")}, nullptr},
        {11, {QStringLiteral("CREATE TABLE IF NOT EXISTS operator_profile (id INTEGER PRIMARY KEY, callsign TEXT NOT NULL UNIQUE, display_name TEXT, updated_at TEXT NOT NULL)"),
              QStringLiteral("CREATE TABLE IF NOT EXISTS operating_location (id INTEGER PRIMARY KEY, location_key TEXT NOT NULL UNIQUE, label TEXT, gridsquare TEXT, dxcc INTEGER, updated_at TEXT NOT NULL)"),
              QStringLiteral("CREATE TABLE IF NOT EXISTS dxcc_entity (id INTEGER PRIMARY KEY, name TEXT, updated_at TEXT NOT NULL)"),
              QStringLiteral("ALTER TABLE station_profile ADD COLUMN operator_profile_id INTEGER REFERENCES operator_profile(id)"),
              QStringLiteral("ALTER TABLE station_profile ADD COLUMN operating_location_id INTEGER REFERENCES operating_location(id)"),
              QStringLiteral("ALTER TABLE station_profile ADD COLUMN dxcc_entity_id INTEGER REFERENCES dxcc_entity(id)"),
              QStringLiteral("INSERT OR IGNORE INTO operator_profile(callsign, display_name, updated_at) SELECT DISTINCT operator, operator, strftime('%Y-%m-%dT%H:%M:%SZ','now') FROM station_profile WHERE IFNULL(operator,'') <> ''"),
              QStringLiteral("INSERT OR IGNORE INTO operating_location(location_key, label, gridsquare, dxcc, updated_at) SELECT DISTINCT operating_location, operating_location, my_gridsquare, my_dxcc, strftime('%Y-%m-%dT%H:%M:%SZ','now') FROM station_profile WHERE IFNULL(operating_location,'') <> ''"),
              QStringLiteral("INSERT OR IGNORE INTO dxcc_entity(id, name, updated_at) SELECT DISTINCT my_dxcc, '', strftime('%Y-%m-%dT%H:%M:%SZ','now') FROM station_profile WHERE IFNULL(my_dxcc,0) > 0"),
              QStringLiteral("UPDATE station_profile SET operator_profile_id = (SELECT id FROM operator_profile WHERE callsign = station_profile.operator), operating_location_id = (SELECT id FROM operating_location WHERE location_key = station_profile.operating_location), dxcc_entity_id = my_dxcc WHERE operator_profile_id IS NULL OR operating_location_id IS NULL OR dxcc_entity_id IS NULL")}, nullptr},
        {12, {QStringLiteral("CREATE TABLE IF NOT EXISTS import_batch (id INTEGER PRIMARY KEY AUTOINCREMENT, uuid TEXT NOT NULL UNIQUE, created_at TEXT NOT NULL)"),
              QStringLiteral("CREATE TABLE IF NOT EXISTS import_qso (batch_id INTEGER NOT NULL REFERENCES import_batch(id), qso_id INTEGER NOT NULL, qso_uuid TEXT NOT NULL, imported_revision INTEGER NOT NULL, PRIMARY KEY (batch_id, qso_uuid))")}, nullptr},
        {13, {QStringLiteral("ALTER TABLE import_qso ADD COLUMN baseline_hash TEXT")}, nullptr},
        {14, {QStringLiteral("CREATE INDEX IF NOT EXISTS idx_import_qso_page ON import_qso(batch_id, qso_id, qso_uuid)")}, nullptr},
        {15, {QStringLiteral("ALTER TABLE import_batch ADD COLUMN journal_revision INTEGER NOT NULL DEFAULT 0"),
              QStringLiteral("CREATE TRIGGER IF NOT EXISTS import_qso_revision_insert AFTER INSERT ON import_qso BEGIN UPDATE import_batch SET journal_revision=journal_revision+1 WHERE id=NEW.batch_id; END"),
              QStringLiteral("CREATE TRIGGER IF NOT EXISTS import_qso_revision_update AFTER UPDATE ON import_qso BEGIN UPDATE import_batch SET journal_revision=journal_revision+1 WHERE id=OLD.batch_id OR id=NEW.batch_id; END"),
              QStringLiteral("CREATE TRIGGER IF NOT EXISTS import_qso_revision_delete AFTER DELETE ON import_qso BEGIN UPDATE import_batch SET journal_revision=journal_revision+1 WHERE id=OLD.batch_id; END")}, nullptr},
        {16, {QStringLiteral("CREATE TABLE IF NOT EXISTS radio_net_session (id INTEGER PRIMARY KEY, uuid TEXT NOT NULL UNIQUE, title TEXT NOT NULL, station_profile_id INTEGER REFERENCES station_profile(id), started_at TEXT NOT NULL, ended_at TEXT, current_member_id INTEGER)"),
              QStringLiteral("CREATE TABLE IF NOT EXISTS radio_net_member (id INTEGER PRIMARY KEY, session_id INTEGER NOT NULL REFERENCES radio_net_session(id), call TEXT NOT NULL COLLATE NOCASE, name TEXT NOT NULL DEFAULT '', notes TEXT NOT NULL DEFAULT '', status TEXT NOT NULL CHECK(status IN ('present','waiting','absent','departed')), sort_order INTEGER NOT NULL, first_seen TEXT NOT NULL, last_seen TEXT NOT NULL, UNIQUE(session_id,call))"),
              QStringLiteral("CREATE TABLE IF NOT EXISTS radio_net_event (id INTEGER PRIMARY KEY, session_id INTEGER NOT NULL REFERENCES radio_net_session(id), member_id INTEGER REFERENCES radio_net_member(id), event TEXT NOT NULL, recorded_at TEXT NOT NULL, detail TEXT NOT NULL DEFAULT '')"),
              QStringLiteral("CREATE INDEX IF NOT EXISTS idx_radio_net_member_order ON radio_net_member(session_id,sort_order,id)"),
              QStringLiteral("CREATE INDEX IF NOT EXISTS idx_radio_net_event_session ON radio_net_event(session_id,id)")}, nullptr},
        {17, {QStringLiteral("CREATE TABLE IF NOT EXISTS rover_session (id INTEGER PRIMARY KEY, uuid TEXT NOT NULL UNIQUE, title TEXT NOT NULL, station_profile_id INTEGER REFERENCES station_profile(id), started_at TEXT NOT NULL, ended_at TEXT)"),
              QStringLiteral("CREATE UNIQUE INDEX IF NOT EXISTS idx_rover_one_active ON rover_session((1)) WHERE ended_at IS NULL"),
              QStringLiteral("CREATE TABLE IF NOT EXISTS rover_position (id INTEGER PRIMARY KEY, session_id INTEGER NOT NULL REFERENCES rover_session(id), gridsquare TEXT NOT NULL, effective_at TEXT NOT NULL, recorded_at TEXT NOT NULL)"),
              QStringLiteral("CREATE INDEX IF NOT EXISTS idx_rover_position_time ON rover_position(session_id,effective_at,id)")}, nullptr},
        {18, {QStringLiteral("CREATE INDEX IF NOT EXISTS idx_qso_reported_radio_net ON qso((CASE WHEN json_valid(adif_extra) THEN json_extract(adif_extra,'$.APP_DECOLOG_RADIO_NET_SESSION') END)) WHERE deleted=0 AND (CASE WHEN json_valid(adif_extra) THEN json_extract(adif_extra,'$.APP_DECOLOG_RADIO_NET_SESSION') END) IS NOT NULL")}, "adif_extra"},
        {19, {QStringLiteral("CREATE TABLE IF NOT EXISTS qsl_ocr_acquisition (id INTEGER PRIMARY KEY, uuid TEXT NOT NULL UNIQUE, attachment_id INTEGER NOT NULL REFERENCES qsl_attachment(id), sha256 TEXT NOT NULL, source_name TEXT NOT NULL, ocr_text TEXT NOT NULL, created_at TEXT NOT NULL)"),
              QStringLiteral("CREATE TABLE IF NOT EXISTS qsl_ocr_acquisition_qso (acquisition_id INTEGER NOT NULL REFERENCES qsl_ocr_acquisition(id), qso_id INTEGER NOT NULL, qso_uuid TEXT NOT NULL, qso_revision INTEGER NOT NULL, newly_linked INTEGER NOT NULL CHECK(newly_linked IN (0,1)), PRIMARY KEY(acquisition_id,qso_uuid))"),
              QStringLiteral("CREATE INDEX IF NOT EXISTS idx_qsl_ocr_acquisition_qso ON qsl_ocr_acquisition_qso(qso_uuid,acquisition_id)")}, nullptr},
        {20, {QStringLiteral("ALTER TABLE qsl_attachment_qso ADD COLUMN link_token TEXT"),
              QStringLiteral("ALTER TABLE qsl_attachment_qso ADD COLUMN link_revision INTEGER NOT NULL DEFAULT 1"),
              QStringLiteral("ALTER TABLE qsl_ocr_acquisition_qso ADD COLUMN link_token TEXT"),
              QStringLiteral("ALTER TABLE qsl_ocr_acquisition_qso ADD COLUMN link_revision INTEGER"),
              QStringLiteral("ALTER TABLE qsl_ocr_acquisition ADD COLUMN undone_at TEXT")}, nullptr},
        {21, {QStringLiteral("CREATE TABLE IF NOT EXISTS activation_run (uuid TEXT PRIMARY KEY, started_at TEXT NOT NULL, ended_at TEXT, initial_json TEXT NOT NULL, last_json TEXT NOT NULL)"),
              QStringLiteral("CREATE TABLE IF NOT EXISTS activation_run_change (id INTEGER PRIMARY KEY, session_uuid TEXT NOT NULL REFERENCES activation_run(uuid), changed_at TEXT NOT NULL, event TEXT NOT NULL, state_json TEXT NOT NULL)"),
              QStringLiteral("CREATE INDEX IF NOT EXISTS idx_activation_run_change ON activation_run_change(session_uuid,id)")}, nullptr},
        {22, {QStringLiteral("CREATE INDEX IF NOT EXISTS idx_qso_reported_activation ON qso((CASE WHEN json_valid(adif_extra) THEN json_extract(adif_extra,'$.APP_DECOLOG_ACTIVATION_UUID') END)) WHERE deleted=0 AND (CASE WHEN json_valid(adif_extra) THEN json_extract(adif_extra,'$.APP_DECOLOG_ACTIVATION_UUID') END) IS NOT NULL")}, "adif_extra"},
        {23, {QStringLiteral("CREATE TABLE IF NOT EXISTS qsl_ocr_review (id INTEGER PRIMARY KEY, acquisition_id INTEGER NOT NULL REFERENCES qsl_ocr_acquisition(id), reviewed_text TEXT NOT NULL, created_at TEXT NOT NULL)"),
              QStringLiteral("CREATE INDEX IF NOT EXISTS idx_qsl_ocr_review_acquisition ON qsl_ocr_review(acquisition_id,id)")}, nullptr},
        {24, {QStringLiteral("CREATE TABLE IF NOT EXISTS contest_serial_reservation ("
              "scope TEXT NOT NULL, requester TEXT NOT NULL, request_id TEXT NOT NULL, "
              "minimum INTEGER NOT NULL CHECK(minimum > 0), serial INTEGER NOT NULL CHECK(serial > 0), "
              "created_at TEXT NOT NULL, PRIMARY KEY(scope,requester,request_id), UNIQUE(scope,serial))")}, nullptr},
        {25, {QStringLiteral("CREATE TABLE IF NOT EXISTS contest_report_archive ("
              "id INTEGER PRIMARY KEY, sha256 TEXT NOT NULL UNIQUE, filename TEXT NOT NULL, "
              "contest TEXT NOT NULL, own_call TEXT NOT NULL, original BLOB NOT NULL, imported_at TEXT NOT NULL)")}, nullptr},
        {26, {QStringLiteral("CREATE TABLE IF NOT EXISTS log_identity (id INTEGER PRIMARY KEY CHECK(id=1), uuid TEXT NOT NULL)"),
              QStringLiteral("INSERT OR IGNORE INTO log_identity(id,uuid) VALUES(1,lower(hex(randomblob(16))))")}, nullptr},
        {27, {QStringLiteral("CREATE TABLE IF NOT EXISTS contest_serial_request ("
              "scope TEXT NOT NULL, requester TEXT NOT NULL, request_id TEXT NOT NULL, authority TEXT NOT NULL, "
              "minimum INTEGER NOT NULL CHECK(minimum>0), serial INTEGER CHECK(serial>0), "
              "state TEXT NOT NULL CHECK(state IN ('pending','granted','consumed')), use_id TEXT, created_at TEXT NOT NULL, updated_at TEXT NOT NULL, "
              "CHECK((state='pending' AND serial IS NULL AND use_id IS NULL) OR (state='granted' AND serial IS NOT NULL AND use_id IS NULL) OR (state='consumed' AND serial IS NOT NULL AND use_id IS NOT NULL)), "
              "PRIMARY KEY(scope,requester,request_id))"),
              QStringLiteral("CREATE UNIQUE INDEX IF NOT EXISTS idx_serial_request_active ON contest_serial_request(scope,requester) WHERE state IN ('pending','granted')"),
              QStringLiteral("CREATE UNIQUE INDEX IF NOT EXISTS idx_serial_request_grant ON contest_serial_request(scope,authority,serial) WHERE serial IS NOT NULL"),
              QStringLiteral("CREATE UNIQUE INDEX IF NOT EXISTS idx_serial_request_use ON contest_serial_request(scope,requester,use_id) WHERE use_id IS NOT NULL")}, nullptr},
        {28, {QStringLiteral("CREATE TABLE IF NOT EXISTS contest_net_change ("
              "sequence INTEGER PRIMARY KEY AUTOINCREMENT, qso_uuid TEXT NOT NULL, previous_qso_uuid TEXT, revision INTEGER NOT NULL, "
              "deleted INTEGER NOT NULL CHECK(deleted IN (0,1)), recorded_at TEXT NOT NULL)"),
              QStringLiteral("CREATE TRIGGER IF NOT EXISTS contest_net_qso_insert AFTER INSERT ON qso BEGIN "
              "INSERT INTO contest_net_change(qso_uuid,revision,deleted,recorded_at) VALUES(NEW.uuid,NEW.revision,NEW.deleted,strftime('%Y-%m-%dT%H:%M:%fZ','now')); END"),
              QStringLiteral("CREATE TRIGGER IF NOT EXISTS contest_net_qso_revision AFTER UPDATE OF uuid,revision,deleted ON qso "
              "WHEN OLD.uuid<>NEW.uuid OR OLD.revision<>NEW.revision OR OLD.deleted<>NEW.deleted BEGIN "
              "INSERT INTO contest_net_change(qso_uuid,previous_qso_uuid,revision,deleted,recorded_at) VALUES(NEW.uuid,CASE WHEN OLD.uuid<>NEW.uuid THEN OLD.uuid ELSE NULL END,NEW.revision,NEW.deleted,strftime('%Y-%m-%dT%H:%M:%fZ','now')); END")}, nullptr},
        {29, {QStringLiteral("CREATE TRIGGER IF NOT EXISTS contest_net_qsl_insert AFTER INSERT ON qsl_status BEGIN "
              "INSERT INTO contest_net_change(qso_uuid,revision,deleted,recorded_at) SELECT uuid,revision,deleted,strftime('%Y-%m-%dT%H:%M:%fZ','now') FROM qso WHERE id=NEW.qso_id; END"),
              QStringLiteral("CREATE TRIGGER IF NOT EXISTS contest_net_qsl_update AFTER UPDATE OF qso_id,service,sent,sent_date,rcvd,rcvd_date,via ON qsl_status "
              "WHEN OLD.qso_id IS NOT NEW.qso_id OR OLD.service IS NOT NEW.service OR OLD.sent IS NOT NEW.sent OR OLD.sent_date IS NOT NEW.sent_date OR OLD.rcvd IS NOT NEW.rcvd OR OLD.rcvd_date IS NOT NEW.rcvd_date OR OLD.via IS NOT NEW.via BEGIN "
              "INSERT INTO contest_net_change(qso_uuid,revision,deleted,recorded_at) SELECT uuid,revision,deleted,strftime('%Y-%m-%dT%H:%M:%fZ','now') FROM qso WHERE id=NEW.qso_id; "
              "INSERT INTO contest_net_change(qso_uuid,revision,deleted,recorded_at) SELECT uuid,revision,deleted,strftime('%Y-%m-%dT%H:%M:%fZ','now') FROM qso WHERE id=OLD.qso_id AND OLD.qso_id IS NOT NEW.qso_id; END"),
              QStringLiteral("CREATE TRIGGER IF NOT EXISTS contest_net_qsl_delete AFTER DELETE ON qsl_status BEGIN "
              "INSERT INTO contest_net_change(qso_uuid,revision,deleted,recorded_at) SELECT uuid,revision,deleted,strftime('%Y-%m-%dT%H:%M:%fZ','now') FROM qso WHERE id=OLD.qso_id; END")}, nullptr},
        {30, {QStringLiteral("ALTER TABLE api_idempotency ADD COLUMN request_format BLOB"),
              QStringLiteral("ALTER TABLE api_idempotency ADD COLUMN request_app BLOB")}, nullptr},
        {31, {QStringLiteral("CREATE TABLE IF NOT EXISTS lotw_grid_observation ("
              "id INTEGER PRIMARY KEY, qso_id INTEGER NOT NULL REFERENCES qso(id) ON DELETE CASCADE, "
              "grid TEXT NOT NULL, vucc_grids TEXT NOT NULL, observed_at TEXT NOT NULL, "
              "UNIQUE(qso_id, grid, vucc_grids))")}, nullptr},
        {32, {QStringLiteral("CREATE TABLE IF NOT EXISTS lotw_grid_match_context ("
              "id INTEGER PRIMARY KEY, observation_id INTEGER NOT NULL REFERENCES lotw_grid_observation(id) ON DELETE CASCADE, "
              "distance_seconds INTEGER NOT NULL CHECK(distance_seconds>=0), station_call TEXT NOT NULL, "
              "source_qso_time TEXT NOT NULL, rxqsl TEXT NOT NULL, recorded_at TEXT NOT NULL, "
              "UNIQUE(observation_id,distance_seconds,station_call,source_qso_time,rxqsl))")}, nullptr},
        {33, {QStringLiteral("CREATE INDEX IF NOT EXISTS idx_lotw_grid_match_latest ON lotw_grid_match_context(observation_id,id DESC)")}, nullptr},
        {34, {QStringLiteral("CREATE TABLE IF NOT EXISTS lotw_grid_observation_link ("
              "qso_id INTEGER NOT NULL REFERENCES qso(id) ON DELETE CASCADE, "
              "observation_id INTEGER NOT NULL REFERENCES lotw_grid_observation(id) ON DELETE CASCADE, "
              "linked_at TEXT NOT NULL, PRIMARY KEY(qso_id,observation_id))")}, nullptr},
        {35, {QStringLiteral("CREATE TABLE IF NOT EXISTS extension_qso_event ("
              "sequence INTEGER PRIMARY KEY AUTOINCREMENT, qso_uuid TEXT NOT NULL, previous_qso_uuid TEXT, "
              "revision INTEGER NOT NULL, kind TEXT NOT NULL CHECK(kind IN ('added','updated','deleted','confirmed')), "
              "service TEXT NOT NULL DEFAULT '', recorded_at TEXT NOT NULL)"),
              QStringLiteral("CREATE TRIGGER IF NOT EXISTS extension_qso_insert AFTER INSERT ON qso BEGIN "
              "INSERT INTO extension_qso_event(qso_uuid,revision,kind,recorded_at) VALUES(NEW.uuid,NEW.revision,CASE WHEN NEW.deleted=1 THEN 'deleted' ELSE 'added' END,strftime('%Y-%m-%dT%H:%M:%fZ','now')); END"),
              QStringLiteral("CREATE TRIGGER IF NOT EXISTS extension_qso_update AFTER UPDATE OF uuid,revision,deleted ON qso "
              "WHEN OLD.uuid IS NOT NEW.uuid OR OLD.revision IS NOT NEW.revision OR OLD.deleted IS NOT NEW.deleted BEGIN "
              "INSERT INTO extension_qso_event(qso_uuid,previous_qso_uuid,revision,kind,recorded_at) VALUES(NEW.uuid,CASE WHEN OLD.uuid IS NOT NEW.uuid THEN OLD.uuid ELSE NULL END,NEW.revision,CASE WHEN NEW.deleted=1 THEN 'deleted' ELSE 'updated' END,strftime('%Y-%m-%dT%H:%M:%fZ','now')); END"),
              QStringLiteral("CREATE TRIGGER IF NOT EXISTS extension_qso_delete AFTER DELETE ON qso WHEN OLD.deleted=0 BEGIN "
              "INSERT INTO extension_qso_event(qso_uuid,revision,kind,recorded_at) VALUES(OLD.uuid,OLD.revision,'deleted',strftime('%Y-%m-%dT%H:%M:%fZ','now')); END"),
              QStringLiteral("CREATE TRIGGER IF NOT EXISTS extension_qsl_insert AFTER INSERT ON qsl_status WHEN NEW.rcvd='Y' BEGIN "
              "INSERT INTO extension_qso_event(qso_uuid,revision,kind,service,recorded_at) SELECT uuid,revision,'confirmed',NEW.service,strftime('%Y-%m-%dT%H:%M:%fZ','now') FROM qso WHERE id=NEW.qso_id AND deleted=0; END"),
              QStringLiteral("CREATE TRIGGER IF NOT EXISTS extension_qsl_update AFTER UPDATE OF qso_id,service,rcvd ON qsl_status "
              "WHEN NEW.rcvd='Y' AND (OLD.rcvd IS NOT 'Y' OR OLD.qso_id IS NOT NEW.qso_id OR OLD.service IS NOT NEW.service) BEGIN "
              "INSERT INTO extension_qso_event(qso_uuid,revision,kind,service,recorded_at) SELECT uuid,revision,'confirmed',NEW.service,strftime('%Y-%m-%dT%H:%M:%fZ','now') FROM qso WHERE id=NEW.qso_id AND deleted=0; END")}, nullptr},
        {36, {QStringLiteral("CREATE TABLE IF NOT EXISTS extension_qso_event_state (id INTEGER PRIMARY KEY CHECK(id=1), pruned_through INTEGER NOT NULL, high_watermark INTEGER NOT NULL)"),
              QStringLiteral("INSERT OR IGNORE INTO extension_qso_event_state(id,pruned_through,high_watermark) "
              "SELECT 1,coalesce((SELECT max(sequence) FROM extension_qso_event WHERE sequence<=coalesce((SELECT seq FROM sqlite_sequence WHERE name='extension_qso_event'),0)-100000),0),coalesce((SELECT seq FROM sqlite_sequence WHERE name='extension_qso_event'),0)"),
              QStringLiteral("DELETE FROM extension_qso_event WHERE sequence<=(SELECT high_watermark-100000 FROM extension_qso_event_state WHERE id=1)"),
              QStringLiteral("CREATE TRIGGER IF NOT EXISTS extension_qso_event_retention AFTER INSERT ON extension_qso_event BEGIN "
              "UPDATE extension_qso_event_state SET high_watermark=NEW.sequence, pruned_through=max(pruned_through,coalesce((SELECT max(sequence) FROM extension_qso_event WHERE sequence<=NEW.sequence-100000),0)) WHERE id=1; "
              "DELETE FROM extension_qso_event WHERE sequence<=NEW.sequence-100000; END")}, nullptr},
        {37, {QStringLiteral("CREATE TABLE IF NOT EXISTS api_postcommit_pending ("
              "key TEXT PRIMARY KEY, dispatch_token BLOB NOT NULL, qso_json TEXT NOT NULL, created_at TEXT NOT NULL)")}, nullptr},
        {38, {QStringLiteral("INSERT OR IGNORE INTO operator_profile(callsign,display_name,updated_at) "
                             "SELECT DISTINCT operator,operator,strftime('%Y-%m-%dT%H:%M:%SZ','now') FROM station_profile WHERE IFNULL(operator,'') <> ''"),
              QStringLiteral("INSERT OR IGNORE INTO operating_location(location_key,label,gridsquare,dxcc,updated_at) "
                             "SELECT DISTINCT operating_location,operating_location,my_gridsquare,my_dxcc,strftime('%Y-%m-%dT%H:%M:%SZ','now') "
                             "FROM station_profile WHERE IFNULL(operating_location,'') <> ''"),
              QStringLiteral("INSERT OR IGNORE INTO dxcc_entity(id,name,updated_at) "
                             "SELECT DISTINCT my_dxcc,'',strftime('%Y-%m-%dT%H:%M:%SZ','now') FROM station_profile WHERE IFNULL(my_dxcc,0) > 0"),
              QStringLiteral("UPDATE station_profile SET "
                             "operator_profile_id=(SELECT id FROM operator_profile WHERE callsign=station_profile.operator), "
                             "operating_location_id=(SELECT id FROM operating_location WHERE location_key=station_profile.operating_location), "
                             "dxcc_entity_id=(SELECT id FROM dxcc_entity WHERE id=station_profile.my_dxcc) "
                             "WHERE operator_profile_id IS NOT (SELECT id FROM operator_profile WHERE callsign=station_profile.operator) "
                             "OR operating_location_id IS NOT (SELECT id FROM operating_location WHERE location_key=station_profile.operating_location) "
                             "OR dxcc_entity_id IS NOT (SELECT id FROM dxcc_entity WHERE id=station_profile.my_dxcc)")}, nullptr},
        {39, {QStringLiteral("CREATE TABLE IF NOT EXISTS contest_serial_activation (scope TEXT NOT NULL, requester TEXT NOT NULL, request_id TEXT NOT NULL, activation_session TEXT NOT NULL CHECK(length(activation_session)>0), PRIMARY KEY(scope,requester,request_id), FOREIGN KEY(scope,requester,request_id) REFERENCES contest_serial_request(scope,requester,request_id))")}, nullptr},
        {40, {QStringLiteral("CREATE TABLE IF NOT EXISTS qso_extra_repair (id INTEGER PRIMARY KEY, qso_uuid TEXT NOT NULL, prior_revision INTEGER NOT NULL, original_extra TEXT NOT NULL, resolved_extra TEXT NOT NULL, chosen_keys TEXT NOT NULL, recorded_at TEXT NOT NULL)")}, nullptr},
        {41, {QStringLiteral("CREATE INDEX IF NOT EXISTS idx_band_serial_activation_session ON contest_serial_activation(activation_session,scope,requester,request_id)"),
              QStringLiteral("CREATE INDEX IF NOT EXISTS idx_band_serial_use ON contest_serial_request(use_id) WHERE state='consumed'")}, nullptr},
        {42, {QStringLiteral("CREATE TABLE IF NOT EXISTS contest_serial_retired (scope TEXT NOT NULL, requester TEXT NOT NULL, request_id TEXT NOT NULL, authority TEXT NOT NULL, minimum INTEGER NOT NULL, activation_session TEXT NOT NULL, retired_at TEXT NOT NULL, PRIMARY KEY(scope,requester,request_id))")}, nullptr},
        {43, {QStringLiteral("CREATE INDEX IF NOT EXISTS idx_band_serial_retired_session ON contest_serial_retired(activation_session,scope,requester,request_id)")}, nullptr},
        {44, {QStringLiteral("ALTER TABLE contest_serial_retired ADD COLUMN retired_serial INTEGER"),
              QStringLiteral("ALTER TABLE contest_serial_retired ADD COLUMN original_state TEXT NOT NULL DEFAULT 'pending'")}, nullptr},
        {45, {QStringLiteral("CREATE INDEX IF NOT EXISTS idx_band_serial_retired_grant ON contest_serial_retired(scope,authority,retired_serial) WHERE retired_serial IS NOT NULL")}, nullptr},
        {46, {QStringLiteral("CREATE TABLE IF NOT EXISTS contest_serial_block (scope TEXT NOT NULL, requester TEXT NOT NULL, request_id TEXT NOT NULL, serial INTEGER NOT NULL, blocked_at TEXT NOT NULL, PRIMARY KEY(scope,requester,request_id))")}, nullptr},
        {47, {QStringLiteral("ALTER TABLE contest_serial_block ADD COLUMN reason TEXT NOT NULL DEFAULT 'retired'")}, nullptr},
        {48, {QStringLiteral("CREATE TABLE IF NOT EXISTS contest_serial_repair (id INTEGER PRIMARY KEY, qso_uuid TEXT NOT NULL, qso_revision INTEGER NOT NULL, scope TEXT NOT NULL, requester TEXT NOT NULL, request_id TEXT NOT NULL, authority TEXT NOT NULL, activation_session TEXT NOT NULL, serial INTEGER NOT NULL, recorded_at TEXT NOT NULL)")}, nullptr},
    };
    if (steps.isEmpty() || steps.constLast().to!=kCurrentSchemaVersion) {
        m_lastError=QStringLiteral("Database schema version does not match the migration list"); return false;
    }
    for (const Step& step : steps) {
        if (version >= step.to)
            continue;
        if (!db.transaction()) {
            m_lastError = db.lastError().text();
            return false;
        }
        QSqlQuery q(db);
        QStringList statements = step.statements;
        if (step.to == 47) {
            QSqlQuery columns(db);
            if (!columns.exec(QStringLiteral("PRAGMA table_info(contest_serial_block)"))) { m_lastError=columns.lastError().text(); db.rollback(); return false; }
            bool found=false; while (columns.next()) if (columns.value(1).toString()==QLatin1String("reason")) found=true;
            if (columns.lastError().isValid()) { m_lastError=columns.lastError().text(); db.rollback(); return false; }
            if (found) statements.clear();
        }
        if (step.to == 44) {
            QSqlQuery columns(db);
            if (!columns.exec(QStringLiteral("PRAGMA table_info(contest_serial_retired)"))) { m_lastError=columns.lastError().text(); db.rollback(); return false; }
            QSet<QString> names; while (columns.next()) names.insert(columns.value(1).toString());
            if (columns.lastError().isValid()) { m_lastError=columns.lastError().text(); db.rollback(); return false; }
            if (names.contains(QStringLiteral("retired_serial"))) statements.removeAll(QStringLiteral("ALTER TABLE contest_serial_retired ADD COLUMN retired_serial INTEGER"));
            if (names.contains(QStringLiteral("original_state"))) statements.removeAll(QStringLiteral("ALTER TABLE contest_serial_retired ADD COLUMN original_state TEXT NOT NULL DEFAULT 'pending'"));
        }
        if (step.to == 30) {
            QSqlQuery columns(db);
            if (!columns.exec(QStringLiteral("PRAGMA table_info(api_idempotency)"))) {
                m_lastError = columns.lastError().text();
                db.rollback();
                return false;
            }
            QSet<QString> names;
            while (columns.next()) names.insert(columns.value(1).toString());
            if (names.contains(QStringLiteral("request_format"))) statements.removeAt(0);
            if (names.contains(QStringLiteral("request_app"))) statements.removeAll(QStringLiteral("ALTER TABLE api_idempotency ADD COLUMN request_app BLOB"));
        }
        if (step.to == 10) {
            QSqlQuery exists(db);
            if (!exists.exec(QStringLiteral("SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name='station_profile'"))
                || !exists.next()) {
                db.rollback();
                m_lastError = QStringLiteral("cannot inspect station_profile during migration");
                return false;
            }
            if (exists.value(0).toInt() == 0) {
                statements = {QStringLiteral(
                    "CREATE TABLE station_profile (id INTEGER PRIMARY KEY, uuid TEXT NOT NULL UNIQUE, "
                    "name TEXT NOT NULL, station_callsign TEXT NOT NULL, operator TEXT, my_gridsquare TEXT, "
                    "my_cq_zone INTEGER, my_itu_zone INTEGER, my_dxcc INTEGER, my_rig TEXT, my_antenna TEXT, "
                    "default_tx_pwr REAL, lotw_station_loc TEXT, award_account TEXT, operating_location TEXT, "
                    "valid_from TEXT, valid_to TEXT, is_default INTEGER NOT NULL DEFAULT 0, "
                    "revision INTEGER NOT NULL DEFAULT 1, updated_at TEXT NOT NULL, deleted INTEGER NOT NULL DEFAULT 0, "
                    "dirty INTEGER NOT NULL DEFAULT 1)")};
            } else {
                const QStringList columns{QStringLiteral("award_account"), QStringLiteral("operating_location"),
                                          QStringLiteral("valid_from"), QStringLiteral("valid_to")};
                statements.clear();
                for (const QString& column : columns) {
                    QSqlQuery columnQuery(db);
                    columnQuery.prepare(QStringLiteral("SELECT COUNT(*) FROM pragma_table_info('station_profile') WHERE name = ?"));
                    columnQuery.addBindValue(column);
                    if (!columnQuery.exec() || !columnQuery.next()) {
                        db.rollback();
                        m_lastError = QStringLiteral("cannot inspect station_profile columns during migration");
                        return false;
                    }
                    if (columnQuery.value(0).toInt() == 0)
                        statements << QStringLiteral("ALTER TABLE station_profile ADD COLUMN %1 TEXT").arg(column);
                }
            }
        }
        if (step.to == 11) {
            // Older databases may already contain one or more of the new
            // columns when a migration was interrupted; add only missing
            // columns, while keeping the whole step transactional.
            QStringList filtered;
            for (const QString& statement : statements) {
                if (!statement.startsWith(QStringLiteral("ALTER TABLE station_profile ADD COLUMN"))) {
                    filtered << statement;
                    continue;
                }
                const QStringList tokens = statement.split(QLatin1Char(' '), Qt::SkipEmptyParts);
                const QString column = tokens.value(5);
                if (column.isEmpty()) {
                    db.rollback();
                    m_lastError = QStringLiteral("cannot parse normalized profile column during migration");
                    return false;
                }
                QSqlQuery columnQuery(db);
                columnQuery.prepare(QStringLiteral("SELECT COUNT(*) FROM pragma_table_info('station_profile') WHERE name = ?"));
                columnQuery.addBindValue(column);
                if (!columnQuery.exec() || !columnQuery.next()) {
                    db.rollback();
                    m_lastError = QStringLiteral("cannot inspect normalized profile columns during migration");
                    return false;
                }
                if (columnQuery.value(0).toInt() == 0)
                    filtered << statement;
            }
            statements = filtered;
        }
        if (step.to == 15) {
            QSqlQuery columnQuery(db);
            if (!columnQuery.exec(QStringLiteral("SELECT COUNT(*) FROM pragma_table_info('import_batch') WHERE name='journal_revision'"))
                || !columnQuery.next()) {
                db.rollback();
                m_lastError = QStringLiteral("cannot inspect import journal revision column");
                return false;
            }
            if (columnQuery.value(0).toInt() != 0) statements.removeFirst();
        }
        if (step.to == 20) {
            QStringList filtered;
            for (const QString &statement : statements) {
                const auto tokens = statement.split(QLatin1Char(' '), Qt::SkipEmptyParts);
                QSqlQuery columns(db);
                columns.prepare(QStringLiteral("SELECT COUNT(*) FROM pragma_table_info(?) WHERE name=?"));
                columns.addBindValue(tokens.value(2)); columns.addBindValue(tokens.value(5));
                if (!columns.exec() || !columns.next()) {
                    db.rollback(); m_lastError = QStringLiteral("cannot inspect QSL acquisition columns during migration"); return false;
                }
                if (columns.value(0).toInt() == 0) filtered << statement;
            }
            statements = filtered;
        }
        if (step.needsQsoColumn) {
            q.prepare(QStringLiteral("SELECT COUNT(*) FROM pragma_table_info('qso') WHERE name = ?"));
            q.addBindValue(QLatin1String(step.needsQsoColumn));
            if (!q.exec() || !q.next() || q.value(0).toInt() == 0)
                statements.clear();
        }
        if ((step.to == 18 || step.to == 22) && !statements.isEmpty()) {
            QSqlQuery columnQuery(db);
            if (!columnQuery.exec(QStringLiteral("SELECT COUNT(*) FROM pragma_table_info('qso') WHERE name='deleted'")) ||
                !columnQuery.next()) {
                db.rollback();
                m_lastError = QStringLiteral("cannot inspect QSO columns during radio net index migration");
                return false;
            }
            if (columnQuery.value(0).toInt() == 0)
                statements.clear();
        }
        for (const QString& stmt : statements + QStringList{
                 QStringLiteral("INSERT INTO schema_version (version) VALUES (%1)").arg(step.to)}) {
            if (!q.exec(stmt)) {
                m_lastError = q.lastError().text() + QStringLiteral(" in migration to v%1").arg(step.to);
                db.rollback();
                return false;
            }
        }
        if (!db.commit()) {
            m_lastError = db.lastError().text();
            return false;
        }
    }
    return true;
}

std::optional<ApiIdempotencyRecord> LogDatabase::apiIdempotency(const QString& key, QString* error) const
{
    if (error) error->clear();
    if (key.isEmpty() || !isOpen()) {
        if (error) *error = QStringLiteral("idempotency key or database unavailable");
        return std::nullopt;
    }
    QSqlQuery cleanup(connection());
    cleanup.prepare(QStringLiteral("DELETE FROM api_idempotency WHERE status > 0 AND created_at < ? AND NOT EXISTS (SELECT 1 FROM api_postcommit_pending p WHERE p.key=api_idempotency.key)"));
    cleanup.addBindValue(QDateTime::currentDateTimeUtc().addDays(-30).toString(Qt::ISODate));
    if (!cleanup.exec()) {
        if (error) *error = cleanup.lastError().text().isEmpty() ? QStringLiteral("idempotency cleanup failed") : cleanup.lastError().text();
        return std::nullopt;
    }

    QSqlQuery q(connection());
    q.prepare(QStringLiteral("SELECT request_body, status, content_type, response_body, created_at "
                             " , request_format, request_app FROM api_idempotency WHERE key = ?"));
    q.addBindValue(key);
    if (!q.exec()) {
        if (error) *error = q.lastError().text().isEmpty() ? QStringLiteral("idempotency lookup failed") : q.lastError().text();
        return std::nullopt;
    }
    if (!q.next()) {
        if (error && q.lastError().isValid()) *error = q.lastError().text().isEmpty() ? QStringLiteral("idempotency lookup failed") : q.lastError().text();
        return std::nullopt;
    }
    return ApiIdempotencyRecord{q.value(0).toByteArray(), q.value(1).toInt(), q.value(2).toByteArray(),
                                q.value(3).toByteArray(), q.value(4).toString(),
                                q.value(5).isNull() ? std::nullopt : std::optional<QByteArray>(q.value(5).toByteArray()),
                                q.value(6).isNull() ? std::nullopt : std::optional<QByteArray>(q.value(6).toByteArray())};
}

namespace {
constexpr int kApiReviewCallLength=32, kApiReviewDateLength=16, kApiReviewTimeLength=16,
    kApiReviewBandLength=16, kApiReviewModeLength=32, kApiReviewSerialLength=32, kApiReviewExchangeLength=128;
QString apiReviewToken(const QString& key, const QString& created, const QByteArray& app,
                       const QByteArray& format, const QByteArray& body, const QByteArray& owner)
{
    QByteArray bytes; QDataStream stream(&bytes,QIODevice::WriteOnly);
    stream << key << created << app << format << body << owner;
    return QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
}

QString apiDispatchSnapshot(QSqlDatabase db, const QString& key, const QString& created,
                            const QByteArray& body, const QByteArray& owner)
{
    QJsonParseError parse; const auto doc=QJsonDocument::fromJson(body,&parse);
    if (parse.error!=QJsonParseError::NoError || !doc.isArray() || doc.array().isEmpty()) return {};
    for (const auto& value : doc.array()) {
        const auto item=value.toObject(); bool ok=false;
        const qint64 id=item.value(QStringLiteral("id")).toString().toLongLong(&ok);
        const QString uuid=item.value(QStringLiteral("uuid")).toString();
        if (!ok || id<=0 || uuid.isEmpty()) return {};
    }
    QSqlQuery q(db); q.setForwardOnly(true);
    q.prepare(QStringLiteral("SELECT json_extract(j.value,'$.id'),json_extract(j.value,'$.uuid'),q.id,"
                             "q.call,q.qso_datetime_on,q.band,q.mode,q.revision,q.deleted FROM json_each(?) j "
                             "LEFT JOIN qso q ON q.id=CAST(json_extract(j.value,'$.id') AS INTEGER) "
                             "AND q.uuid=json_extract(j.value,'$.uuid') ORDER BY CAST(j.key AS INTEGER)"));
    q.addBindValue(QString::fromUtf8(body)); if (!q.exec()) return {};
    QByteArray state; QDataStream stream(&state,QIODevice::WriteOnly); qsizetype seen=0;
    while (q.next()) {
        const bool found=!q.value(2).isNull(); stream << q.value(0).toLongLong() << q.value(1).toString() << found;
        if (found) for (int column=3;column<9;++column) stream << q.value(column);
        ++seen;
    }
    if (q.lastError().isValid() || seen!=doc.array().size()) return {};
    return apiReviewToken(key,created,QCryptographicHash::hash(state,QCryptographicHash::Sha256),{},body,owner);
}

bool apiReviewDocument(const QByteArray& body, const QByteArray& format, AdifDocument* document)
{
    QByteArray input=body;
    if (format==QByteArray("json")) {
        QJsonParseError error; const auto json=QJsonDocument::fromJson(body,&error);
        if (error.error!=QJsonParseError::NoError || !json.isObject() || !json.object().value(QStringLiteral("adif")).isString()) return false;
        input=json.object().value(QStringLiteral("adif")).toString().toUtf8();
    } else if (format!=QByteArray("adif")) return false;
    *document=adif::parse(input);
    if (document->records.isEmpty() || document->records.size()>10 || document->unterminatedRecord ||
        document->unterminatedTag || document->invalidFieldLength || document->conflictingRecordFields) return false;
    for (const auto& record : document->records) {
        if (record.value(QStringLiteral("CALL")).size()>kApiReviewCallLength || record.value(QStringLiteral("QSO_DATE")).size()>kApiReviewDateLength ||
            record.value(QStringLiteral("TIME_ON")).size()>kApiReviewTimeLength || record.value(QStringLiteral("BAND")).size()>kApiReviewBandLength ||
            record.value(QStringLiteral("MODE")).size()>kApiReviewModeLength || record.value(QStringLiteral("STX")).size()>kApiReviewSerialLength ||
            record.value(QStringLiteral("STX_STRING")).size()>kApiReviewExchangeLength) return false;
    }
    return true;
}
}

QString LogDatabase::apiIdempotencyLockPath(const QString& key) const
{
    if (!isOpen() || key.isEmpty() || !fileIdentityMatchesOpen()) return {};
    const QString canonical=QFileInfo(path()).canonicalFilePath();
    if (canonical.isEmpty()) return {};
    return canonical+QStringLiteral(".api-idempotency-")
        +QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(),QCryptographicHash::Sha256).toHex())+QStringLiteral(".lock");
}

QVariantMap LogDatabase::unresolvedApiRequests(const QString& after) const
{
    QVariantMap result{{QStringLiteral("rows"),QVariantList{}},{QStringLiteral("hasMore"),false}};
    if (!isOpen()) { result[QStringLiteral("error")]=QStringLiteral("Log unavailable"); return result; }
    bool cursorOk = after.isEmpty();
    const qint64 cursor = after.isEmpty() ? 0 : after.toLongLong(&cursorOk);
    if (!cursorOk || cursor < 0) { result[QStringLiteral("error")]=QStringLiteral("Invalid request cursor"); return result; }
    QSqlQuery q(connection()); q.setForwardOnly(true);
    q.prepare(QStringLiteral("SELECT key,created_at,request_app,request_format,length(request_body), "
                               "CASE WHEN length(request_body)<=65536 THEN request_body END "
                               ",rowid,CASE WHEN length(response_body)<=256 THEN response_body END "
                               "FROM api_idempotency WHERE status=0 AND rowid>? ORDER BY rowid LIMIT 51"));
    q.addBindValue(cursor);
    if (!q.exec()) {
        result[QStringLiteral("error")]=QStringLiteral("Cannot read unresolved API requests"); return result;
    }
    QVariantList rows;
    while (q.next()) {
        if (rows.size()==50) { result[QStringLiteral("hasMore")]=true; break; }
        QVariantList contacts;
        const bool oversized=q.value(4).toLongLong()>65536;
        AdifDocument document;
        const bool complete=!oversized && apiReviewDocument(q.value(5).toByteArray(),q.value(3).toByteArray(),&document);
        for (qsizetype i=0; !document.conflictingRecordFields && i<qMin(qsizetype(10),document.records.size()); ++i) {
            const auto& record=document.records.at(i);
            const auto match=preflightQso(record);
            const QString matchState=!match ? QStringLiteral("none") : match->status==InsertResult::Status::Duplicate ? QStringLiteral("possible") : QStringLiteral("unknown");
            contacts << QVariantMap{{QStringLiteral("call"),record.value(QStringLiteral("CALL")).left(kApiReviewCallLength)},
                {QStringLiteral("date"),record.value(QStringLiteral("QSO_DATE")).left(kApiReviewDateLength)},
                {QStringLiteral("time"),record.value(QStringLiteral("TIME_ON")).left(kApiReviewTimeLength)},
                {QStringLiteral("band"),record.value(QStringLiteral("BAND")).left(kApiReviewBandLength)},
                {QStringLiteral("mode"),record.value(QStringLiteral("MODE")).left(kApiReviewModeLength)},
                {QStringLiteral("sentSerial"),record.value(QStringLiteral("STX")).left(kApiReviewSerialLength)},
                {QStringLiteral("sentExchange"),record.value(QStringLiteral("STX_STRING")).left(kApiReviewExchangeLength)},
                {QStringLiteral("matchState"),matchState}};
        }
        const QByteArray owner=q.value(7).toByteArray();
        const QString token=complete && !owner.isEmpty() ? apiReviewToken(q.value(0).toString(),q.value(1).toString(),q.value(2).toByteArray(),q.value(3).toByteArray(),q.value(5).toByteArray(),owner) : QString();
        rows << QVariantMap{{QStringLiteral("fingerprint"),QString::fromLatin1(QCryptographicHash::hash(q.value(0).toString().toUtf8(),QCryptographicHash::Sha256).toHex())},
            {QStringLiteral("recordedAt"),q.value(1).toString()}, {QStringLiteral("source"),q.value(2).toString().left(60)},
            {QStringLiteral("contacts"),contacts}, {QStringLiteral("truncated"),!complete},
            {QStringLiteral("conflictingField"),document.conflictingRecordFields ? document.firstConflictingField.left(64) : QString()},
            {QStringLiteral("rowId"),QString::number(q.value(6).toLongLong())},{QStringLiteral("reviewToken"),token}};
        result[QStringLiteral("nextCursor")]=QString::number(q.value(6).toLongLong());
    }
    if (q.lastError().isValid()) { result[QStringLiteral("error")]=QStringLiteral("Cannot read unresolved API requests"); return result; }
    result[QStringLiteral("rows")]=rows; return result;
}

QVariantMap LogDatabase::pendingApiDispatches(const QString& after) const
{
    QVariantMap result{{QStringLiteral("rows"),QVariantList{}},{QStringLiteral("hasMore"),false}};
    bool ok=after.isEmpty(); const qint64 cursor=after.isEmpty() ? 0 : after.toLongLong(&ok);
    if (!isOpen() || !ok || cursor<0) { result[QStringLiteral("error")]=QStringLiteral("Log unavailable or invalid cursor"); return result; }
    QSqlQuery q(connection()); q.setForwardOnly(true);
    q.prepare(QStringLiteral("SELECT rowid,key,created_at,qso_json,dispatch_token FROM api_postcommit_pending WHERE rowid>? ORDER BY rowid LIMIT 51"));
    q.addBindValue(cursor);
    if (!q.exec()) { result[QStringLiteral("error")]=QStringLiteral("Cannot read pending API dispatches"); return result; }
    QVariantList rows;
    while (q.next()) {
        if (rows.size()==50) { result[QStringLiteral("hasMore")]=true; break; }
        QJsonParseError error; const auto document=QJsonDocument::fromJson(q.value(3).toString().toUtf8(),&error);
        if (error.error!=QJsonParseError::NoError || !document.isArray() || document.array().isEmpty()) {
            result[QStringLiteral("error")]=QStringLiteral("Invalid pending API dispatch record"); return result;
        }
        const auto contacts=document.array(); QVariantList ids;
        for (qsizetype i=0; i<qMin(qsizetype(10),contacts.size()); ++i) {
            const auto item=contacts.at(i).toObject(); bool idOk=false;
            const qint64 id=item.value(QStringLiteral("id")).toString().toLongLong(&idOk);
            if (!idOk || id<=0 || item.value(QStringLiteral("uuid")).toString().isEmpty()) {
                result[QStringLiteral("error")]=QStringLiteral("Invalid pending API dispatch record"); return result;
            }
            QVariantMap contact{{QStringLiteral("id"),QString::number(id)},{QStringLiteral("uuid"),item.value(QStringLiteral("uuid")).toString()},
                                {QStringLiteral("revision"),item.value(QStringLiteral("revision")).toInt()}};
            QSqlQuery current(connection());
            current.prepare(QStringLiteral("SELECT call,qso_datetime_on,band,mode,revision,deleted FROM qso WHERE id=? AND uuid=?"));
            current.addBindValue(id); current.addBindValue(item.value(QStringLiteral("uuid")).toString());
            if (!current.exec()) { result[QStringLiteral("error")]=QStringLiteral("Cannot read pending contact details"); return result; }
            if (current.next()) {
                contact[QStringLiteral("call")]=current.value(0).toString().left(32);
                contact[QStringLiteral("dateTime")]=current.value(1).toString().left(32);
                contact[QStringLiteral("band")]=current.value(2).toString().left(16);
                contact[QStringLiteral("mode")]=current.value(3).toString().left(32);
                contact[QStringLiteral("currentRevision")]=current.value(4).toInt();
                contact[QStringLiteral("state")]=current.value(5).toBool() ? QStringLiteral("deleted")
                    : current.value(4).toInt()!=item.value(QStringLiteral("revision")).toInt() ? QStringLiteral("changed") : QStringLiteral("current");
            } else {
                if (current.lastError().isValid()) { result[QStringLiteral("error")]=QStringLiteral("Cannot read pending contact details"); return result; }
                contact[QStringLiteral("state")]=QStringLiteral("missing");
            }
            ids << contact;
        }
        const QString token=contacts.size()<=10 && !q.value(4).toByteArray().isEmpty()
            ? apiDispatchSnapshot(connection(),q.value(1).toString(),q.value(2).toString(),q.value(3).toByteArray(),q.value(4).toByteArray()) : QString();
        if (contacts.size()<=10 && !q.value(4).toByteArray().isEmpty() && token.isEmpty()) {
            result[QStringLiteral("error")]=QStringLiteral("Cannot read pending contact details"); return result;
        }
        rows << QVariantMap{{QStringLiteral("fingerprint"),QString::fromLatin1(QCryptographicHash::hash(q.value(1).toString().toUtf8(),QCryptographicHash::Sha256).toHex())},
            {QStringLiteral("rowId"),QString::number(q.value(0).toLongLong())},{QStringLiteral("reviewToken"),token},
            {QStringLiteral("recordedAt"),q.value(2).toString()},{QStringLiteral("contacts"),ids},
            {QStringLiteral("contactCount"),contacts.size()},{QStringLiteral("truncated"),contacts.size()>10}};
        result[QStringLiteral("nextCursor")]=QString::number(q.value(0).toLongLong());
    }
    if (q.lastError().isValid()) { result[QStringLiteral("error")]=QStringLiteral("Cannot read pending API dispatches"); return result; }
    result[QStringLiteral("rows")]=rows; return result;
}

QVariantMap LogDatabase::pendingApiDispatchContacts(const QString& rowId, int offset, const QString& snapshot) const
{
    const auto fail=[](const QString& message) { return QVariantMap{{QStringLiteral("error"),message}}; };
    bool ok=false; const qint64 id=rowId.toLongLong(&ok);
    if (!isOpen() || !ok || id<=0 || offset<0 || (offset>0 && snapshot.isEmpty()))
        return fail(QStringLiteral("Invalid notification or page"));
    QSqlDatabase db=connection(); QSqlQuery scope(db);
    if (!scope.exec(QStringLiteral("SAVEPOINT api_dispatch_page"))) return fail(QStringLiteral("Cannot start notification read"));
    struct ReleasePage { QSqlDatabase db; ~ReleasePage() { QSqlQuery q(db); q.exec(QStringLiteral("RELEASE SAVEPOINT api_dispatch_page")); } } release{db};
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT key,created_at,qso_json,dispatch_token FROM api_postcommit_pending WHERE rowid=?"));
    q.addBindValue(id);
    if (!q.exec() || !q.next()) return fail(QStringLiteral("Notification no longer pending"));
    const auto key=q.value(0).toString(), created=q.value(1).toString();
    const auto data=q.value(2).toByteArray(), owner=q.value(3).toByteArray();
    if (owner.isEmpty()) return fail(QStringLiteral("Invalid pending API dispatch record"));
    const QString current=apiDispatchSnapshot(connection(),key,created,data,owner);
    if (current.isEmpty()) return fail(QStringLiteral("Cannot read pending contact details"));
    if (!snapshot.isEmpty() && snapshot!=current) return fail(QStringLiteral("Notification changed; reload"));
    QJsonParseError parse; const auto doc=QJsonDocument::fromJson(data,&parse);
    if (parse.error!=QJsonParseError::NoError || !doc.isArray() || doc.array().isEmpty() || offset>=doc.array().size())
        return fail(QStringLiteral("Invalid pending API dispatch record or page"));
    const auto contacts=doc.array(); QVariantList rows;
    for (int i=offset; i<qMin(offset+10, int(contacts.size())); ++i) {
        const auto item=contacts.at(i).toObject(); bool idOk=false;
        const qint64 qsoId=item.value(QStringLiteral("id")).toString().toLongLong(&idOk);
        const QString uuid=item.value(QStringLiteral("uuid")).toString();
        if (!idOk || qsoId<=0 || uuid.isEmpty()) return fail(QStringLiteral("Invalid pending API dispatch record"));
        QVariantMap contact{{QStringLiteral("id"),QString::number(qsoId)},{QStringLiteral("uuid"),uuid},
                            {QStringLiteral("revision"),item.value(QStringLiteral("revision")).toInt()}};
        QSqlQuery detail(connection()); detail.prepare(QStringLiteral("SELECT call,qso_datetime_on,band,mode,revision,deleted FROM qso WHERE id=? AND uuid=?"));
        detail.addBindValue(qsoId); detail.addBindValue(uuid);
        if (!detail.exec()) return fail(QStringLiteral("Cannot read pending contact details"));
        if (detail.next()) {
            contact[QStringLiteral("call")]=detail.value(0).toString().left(32);
            contact[QStringLiteral("dateTime")]=detail.value(1).toString().left(32);
            contact[QStringLiteral("band")]=detail.value(2).toString().left(16);
            contact[QStringLiteral("mode")]=detail.value(3).toString().left(32);
            contact[QStringLiteral("currentRevision")]=detail.value(4).toInt();
            contact[QStringLiteral("state")]=detail.value(5).toBool() ? QStringLiteral("deleted")
                : detail.value(4).toInt()!=item.value(QStringLiteral("revision")).toInt() ? QStringLiteral("changed") : QStringLiteral("current");
        } else {
            if (detail.lastError().isValid()) return fail(QStringLiteral("Cannot read pending contact details"));
            contact[QStringLiteral("state")]=QStringLiteral("missing");
        }
        rows << contact;
    }
    return {{QStringLiteral("contacts"),rows},{QStringLiteral("snapshot"),current},
            {QStringLiteral("offset"),offset},{QStringLiteral("contactCount"),contacts.size()},
            {QStringLiteral("hasMore"),offset+rows.size()<contacts.size()}};
}

bool LogDatabase::acknowledgeApiDispatch(const QString& rowId, const QString& reviewToken, QString* error)
{
    const auto fail=[&](const QString& message) { if (error) *error=message; return false; };
    if (error) error->clear();
    bool ok=false; const qint64 id=rowId.toLongLong(&ok);
    if (!isOpen() || !ok || id<=0 || reviewToken.size()!=64 || !fileIdentityMatchesOpen()) return fail(QStringLiteral("Cannot verify log or record"));
    QSqlDatabase db=connection(); QSqlQuery lookup(db);
    lookup.prepare(QStringLiteral("SELECT key FROM api_postcommit_pending WHERE rowid=?")); lookup.addBindValue(id);
    if (!lookup.exec() || !lookup.next()) return fail(QStringLiteral("Notification no longer pending"));
    const QString key=lookup.value(0).toString(); lookup.finish();
    const QString path=apiIdempotencyLockPath(key);
    if (path.isEmpty()) return fail(QStringLiteral("Cannot lock request"));
    QLockFile lock(path); lock.setStaleLockTime(0);
    if (!lock.tryLock(0)) return fail(QStringLiteral("Request is in use"));
    QSqlQuery begin(db); if (!begin.exec(QStringLiteral("BEGIN IMMEDIATE"))) return fail(QStringLiteral("Cannot start review"));
    QSqlQuery check(db); check.prepare(QStringLiteral("SELECT key,created_at,qso_json,dispatch_token FROM api_postcommit_pending WHERE rowid=?")); check.addBindValue(id);
    if (!fileIdentityMatchesOpen() || !check.exec() || !check.next() || check.value(0).toString()!=key ||
        check.value(3).toByteArray().isEmpty()) {
        db.rollback(); return fail(QStringLiteral("Notification changed; reload"));
    }
    QJsonParseError parseError; const auto json=QJsonDocument::fromJson(check.value(2).toByteArray(),&parseError);
    if (parseError.error!=QJsonParseError::NoError || !json.isArray() || json.array().isEmpty()) {
        db.rollback(); return fail(QStringLiteral("Notification details incomplete"));
    }
    const QString expected=apiDispatchSnapshot(db,key,check.value(1).toString(),check.value(2).toByteArray(),check.value(3).toByteArray());
    if (expected.isEmpty() || expected!=reviewToken) { db.rollback(); return fail(QStringLiteral("Notification changed; reload")); }
    for (const auto& value : json.array()) {
        const auto contact=value.toObject(); bool idOk=false;
        const qint64 contactId=contact.value(QStringLiteral("id")).toString().toLongLong(&idOk);
        if (!idOk || contactId<=0 || contact.value(QStringLiteral("uuid")).toString().isEmpty()) {
            db.rollback(); return fail(QStringLiteral("Notification details incomplete"));
        }
    }
    check.finish(); QSqlQuery update(db);
    update.prepare(QStringLiteral("UPDATE api_idempotency SET created_at=? WHERE key=? AND status>0"));
    update.addBindValue(QDateTime::currentDateTimeUtc().toString(Qt::ISODate)); update.addBindValue(key);
    if (!update.exec() || update.numRowsAffected()!=1) { db.rollback(); return fail(QStringLiteral("Completed request unavailable")); }
    QSqlQuery remove(db); remove.prepare(QStringLiteral("DELETE FROM api_postcommit_pending WHERE rowid=? AND key=?")); remove.addBindValue(id); remove.addBindValue(key);
    if (!remove.exec() || remove.numRowsAffected()!=1 || !db.commit()) { db.rollback(); return fail(QStringLiteral("Cannot save review")); }
    return true;
}

bool LogDatabase::markApiRequestReviewed(const QString& rowId, const QString& reviewToken, QString* error)
{
    const auto fail=[&](const QString& message) { if (error) *error=message; return false; };
    if (error) error->clear();
    bool valid=false; const qint64 id=rowId.toLongLong(&valid);
    if (!isOpen() || !valid || id<=0 || reviewToken.size()!=64 || !fileIdentityMatchesOpen())
        return fail(QStringLiteral("Cannot verify the request or open log"));
    QSqlDatabase db=connection(); QSqlQuery lookup(db);
    lookup.prepare(QStringLiteral("SELECT key FROM api_idempotency WHERE rowid=? AND status=0")); lookup.addBindValue(id);
    if (!lookup.exec() || !lookup.next()) return fail(QStringLiteral("Request is no longer unresolved"));
    const QString key=lookup.value(0).toString(); lookup.finish();
    const QString lockPath=apiIdempotencyLockPath(key);
    if (lockPath.isEmpty()) return fail(QStringLiteral("Cannot lock the request"));
    QLockFile lock(lockPath); lock.setStaleLockTime(0);
    if (!lock.tryLock(0)) return fail(QStringLiteral("Request is in use or its lock is unavailable"));
    QSqlQuery begin(db);
    if (!begin.exec(QStringLiteral("BEGIN IMMEDIATE"))) return fail(QStringLiteral("Cannot start request review"));
    QSqlQuery check(db);
    check.prepare(QStringLiteral("SELECT key,created_at,request_app,request_format,request_body,response_body FROM api_idempotency "
                                 "WHERE rowid=? AND status=0 AND length(request_body)<=65536 AND length(response_body)<=256"));
    check.addBindValue(id);
    if (!fileIdentityMatchesOpen() || !check.exec() || !check.next() || check.value(0).toString()!=key ||
        apiReviewToken(key,check.value(1).toString(),check.value(2).toByteArray(),check.value(3).toByteArray(),check.value(4).toByteArray(),check.value(5).toByteArray())!=reviewToken) {
        db.rollback(); return fail(QStringLiteral("Request or log changed; reload before review"));
    }
    AdifDocument document;
    if (check.value(5).toByteArray().isEmpty() || !apiReviewDocument(check.value(4).toByteArray(),check.value(3).toByteArray(),&document)) {
        db.rollback(); return fail(QStringLiteral("Request details are incomplete; inspect the original request"));
    }
    const QByteArray digest=QByteArray("sha256:")+QCryptographicHash::hash(check.value(4).toByteArray(),QCryptographicHash::Sha256).toHex();
    check.finish(); QSqlQuery update(db);
    update.prepare(QStringLiteral("UPDATE api_idempotency SET status=-1,response_body='',request_body=?,created_at=? WHERE rowid=? AND status=0"));
    update.addBindValue(digest); update.addBindValue(QDateTime::currentDateTimeUtc().toString(Qt::ISODate)); update.addBindValue(id);
    if (!update.exec() || update.numRowsAffected()!=1 || !db.commit()) {
        db.rollback(); return fail(QStringLiteral("Cannot save the review"));
    }
    return true;
}

bool LogDatabase::reviewedApiRequestMatches(const QByteArray& stored, const QByteArray& body)
{
    if (stored.size()==71 && stored.startsWith("sha256:"))
        return stored == QByteArray("sha256:")+QCryptographicHash::hash(body,QCryptographicHash::Sha256).toHex();
    // A reviewed record created by an older version still contains the body.
    return stored == body;
}

bool LogDatabase::claimApiIdempotency(const QString& key, const ApiIdempotencyRecord& pending)
{
    if (!isOpen() || key.isEmpty() || pending.status != 0 || pending.responseBody.isEmpty() || !pending.requestFormat || !pending.requestApp)
        return false;
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("INSERT INTO api_idempotency (key,request_body,status,content_type,response_body,created_at,request_format,request_app) "
                             "VALUES (?,?,0,?,?,?,?,?) ON CONFLICT(key) DO NOTHING"));
    q.addBindValue(key); q.addBindValue(pending.requestBody); q.addBindValue(pending.contentType); q.addBindValue(pending.responseBody);
    q.addBindValue(pending.createdAt.isEmpty() ? QDateTime::currentDateTimeUtc().toString(Qt::ISODate) : pending.createdAt);
    q.addBindValue(*pending.requestFormat); q.addBindValue(*pending.requestApp);
    return q.exec() && q.numRowsAffected() == 1;
}

bool LogDatabase::finishApiIdempotency(const QString& key, const QByteArray& owner, const ApiIdempotencyRecord& result)
{
    if (!isOpen() || key.isEmpty() || owner.isEmpty() || result.status <= 0 || !result.requestFormat || !result.requestApp)
        return false;
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("UPDATE api_idempotency SET status=?,content_type=?,response_body=?,created_at=? "
                             "WHERE key=? AND status=0 AND response_body=? AND request_body=? AND request_format=? AND request_app=?"));
    q.addBindValue(result.status); q.addBindValue(result.contentType); q.addBindValue(result.responseBody);
    q.addBindValue(result.createdAt.isEmpty() ? QDateTime::currentDateTimeUtc().toString(Qt::ISODate) : result.createdAt);
    q.addBindValue(key); q.addBindValue(owner); q.addBindValue(result.requestBody); q.addBindValue(*result.requestFormat); q.addBindValue(*result.requestApp);
    return q.exec() && q.numRowsAffected() == 1;
}

bool LogDatabase::stageApiPostCommit(const QString& key, const QByteArray& token, const QList<qint64>& ids)
{
    if (!isOpen() || key.isEmpty() || token.isEmpty() || ids.isEmpty()) return false;
    QJsonArray contacts;
    for (qint64 id : ids) {
        QSqlQuery q(connection()); q.prepare(QStringLiteral("SELECT uuid,revision FROM qso WHERE id=? AND deleted=0")); q.addBindValue(id);
        if (id<=0 || !q.exec() || !q.next() || q.value(0).toString().isEmpty()) return false;
        contacts.append(QJsonObject{{QStringLiteral("id"),QString::number(id)}, {QStringLiteral("uuid"),q.value(0).toString()}, {QStringLiteral("revision"),q.value(1).toInt()}});
    }
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("INSERT INTO api_postcommit_pending(key,dispatch_token,qso_json,created_at) VALUES(?,?,?,?)"));
    q.addBindValue(key); q.addBindValue(token); q.addBindValue(QString::fromUtf8(QJsonDocument(contacts).toJson(QJsonDocument::Compact)));
    q.addBindValue(QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    return q.exec() && q.numRowsAffected()==1;
}

int LogDatabase::apiPostCommitPendingCount(const QString& key, QString* error) const
{
    if (error) error->clear();
    if (!isOpen() || key.isEmpty()) { if (error) *error=QStringLiteral("post-commit journal unavailable"); return -1; }
    QSqlQuery q(connection()); q.prepare(QStringLiteral("SELECT qso_json FROM api_postcommit_pending WHERE key=?")); q.addBindValue(key);
    if (!q.exec()) { if (error) *error=QStringLiteral("post-commit journal unavailable"); return -1; }
    if (!q.next()) { if (q.lastError().isValid()) { if (error) *error=QStringLiteral("post-commit journal unavailable"); return -1; } return 0; }
    QJsonParseError parseError; const auto json=QJsonDocument::fromJson(q.value(0).toString().toUtf8(),&parseError);
    if (parseError.error!=QJsonParseError::NoError || !json.isArray() || json.array().isEmpty()) {
        if (error) *error=QStringLiteral("post-commit journal invalid"); return -1;
    }
    return json.array().size();
}

bool LogDatabase::clearApiPostCommit(const QString& key, const QByteArray& token)
{
    if (!isOpen() || key.isEmpty() || token.isEmpty()) return false;
    QSqlQuery q(connection()); q.prepare(QStringLiteral("DELETE FROM api_postcommit_pending WHERE key=? AND dispatch_token=?"));
    q.addBindValue(key); q.addBindValue(token); return q.exec() && q.numRowsAffected()==1;
}

bool LogDatabase::saveApiIdempotency(const QString& key, const ApiIdempotencyRecord& record)
{
    if (key.isEmpty() || !isOpen())
        return false;
    const QString createdAt = record.createdAt.isEmpty()
                                  ? QDateTime::currentDateTimeUtc().toString(Qt::ISODate)
                                  : record.createdAt;
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("INSERT INTO api_idempotency "
                             "(key, request_body, status, content_type, response_body, created_at, request_format, request_app) "
                             "VALUES (?, ?, ?, ?, ?, ?, ?, ?) "
                             "ON CONFLICT(key) DO NOTHING"));
    q.addBindValue(key);
    q.addBindValue(record.requestBody);
    q.addBindValue(record.status);
    q.addBindValue(record.contentType);
    q.addBindValue(record.responseBody);
    q.addBindValue(createdAt);
    q.addBindValue(record.requestFormat ? QVariant(*record.requestFormat) : QVariant(QMetaType::fromType<QByteArray>()));
    q.addBindValue(record.requestApp ? QVariant(*record.requestApp) : QVariant(QMetaType::fromType<QByteArray>()));
    if (!q.exec())
        return false;
    if (q.numRowsAffected() > 0)
        return true;

    // Un'altra richiesta ha vinto la gara sulla stessa chiave. Non sostituire
    // mai il suo esito: una chiave riutilizzata con un corpo diverso deve
    // restare un conflitto anche in presenza di richieste concorrenti.
    const auto existing = apiIdempotency(key);
    return existing && existing->requestBody == record.requestBody
        && existing->status == record.status
        && existing->contentType == record.contentType
        && existing->responseBody == record.responseBody
        && existing->requestFormat == record.requestFormat && existing->requestApp == record.requestApp;
}

QString LogDatabase::isoFromAdif(const QString& date, const QString& time)
{
    const QDate d = QDate::fromString(date.trimmed(), QStringLiteral("yyyyMMdd"));
    // L'ADIF vuole date dal 1930 in poi. Il 30/12/1899 in particolare e' lo
    // "zero" delle date di Excel e di certi log: un programma che lo scrive ha
    // perso la data vera, e un QSO con quella data non e' un QSO del 1899.
    static const QDate first(1930, 1, 1);
    if (!d.isValid() || d < first)
        return {};
    const QString t = time.trimmed();
    QTime tm;
    if (t.size() == 6)
        tm = QTime::fromString(t, QStringLiteral("HHmmss"));
    else if (t.size() == 4)
        tm = QTime::fromString(t, QStringLiteral("HHmm"));
    if (!tm.isValid())
        return {};
    return QDateTime(d, tm, QTimeZone::UTC).toString(Qt::ISODate);
}

std::optional<qint64> LogDatabase::findDuplicate(const QString& call, const QString& band,
                                                 const QString& mode, const QString& submode,
                                                 const QDateTime& on, int windowSeconds, QString* error) const
{
    if (error) error->clear();
    // Keep the indexed prefilter bounded, including ISO timezone offsets.
    // The final window comparison uses UTC instants rather than text.
    QSqlQuery q(connection());
    q.prepare(QStringLiteral(
        "SELECT id,qso_datetime_on FROM qso WHERE deleted = 0 AND call = ? AND band = ? AND mode = ? "
        "AND IFNULL(submode, '') = ? AND qso_datetime_on BETWEEN ? AND ?"));
    q.addBindValue(call);
    q.addBindValue(band);
    q.addBindValue(mode);
    // Un sottomodo che manca (FT8, CW, SSB) e' '' e non NULL: con NULL il
    // confronto non e' mai vero, e un QSO senza sottomodo non trovava mai il
    // suo doppione — ne' da WSJT-X che rimanda, ne' importando due volte.
    q.addBindValue(submode.isEmpty() ? QStringLiteral("") : submode);
    const auto lower=on.addSecs(-qint64(windowSeconds)).addDays(-1), upper=on.addSecs(qint64(windowSeconds)).addDays(1);
    q.addBindValue(lower.isValid()?lower.toString(Qt::ISODate):QString());
    q.addBindValue(upper.isValid()?upper.toString(Qt::ISODate):QString(QChar(0xffff)));
    if (!q.exec()) { if (error) *error=q.lastError().text().isEmpty() ? QStringLiteral("duplicate query failed") : q.lastError().text(); return std::nullopt; }
    bool invalidTimestamp=false;
    while (q.next()) {
        const auto recorded=parseIso(q.value(1).toString());
        if (!recorded.isValid()) { invalidTimestamp=true; continue; }
        if (recorded.isValid() && qAbs(recorded.msecsTo(on))<=qint64(windowSeconds)*1000)
            return q.value(0).toLongLong();
    }
    if (q.lastError().isValid() && error) *error=q.lastError().text().isEmpty() ? QStringLiteral("duplicate query failed") : q.lastError().text();
    else if (invalidTimestamp && error) *error=QStringLiteral("duplicate candidate has an invalid timestamp");
    return std::nullopt;
}

std::optional<qint64> LogDatabase::findByExtra(const QString& field, const QString& value, const QDateTime& referenceTime) const
{
    if (field.isEmpty() || value.isEmpty())
        return std::nullopt;
    QString sql = QStringLiteral("SELECT id, adif_extra FROM qso WHERE deleted = 0 AND adif_extra LIKE ?");
    if (referenceTime.isValid())
        sql += QStringLiteral(" AND qso_datetime_on BETWEEN ? AND ?");
    QSqlQuery q(connection());
    q.prepare(sql);
    q.addBindValue(QStringLiteral("%") + value + QStringLiteral("%"));
    if (referenceTime.isValid()) {
        q.addBindValue(referenceTime.toUTC().addDays(-1).toString(Qt::ISODate));
        q.addBindValue(referenceTime.toUTC().addDays(1).toString(Qt::ISODate));
    }
    if (!q.exec())
        return std::nullopt;
    while (q.next()) {
        const QJsonObject extra = QJsonDocument::fromJson(q.value(1).toString().toUtf8()).object();
        if (extra.value(field).toString() == value)
            return q.value(0).toLongLong();
    }
    return std::nullopt;
}

QList<qint64> LogDatabase::latestIds(const QString& call, int limit) const
{
    QList<qint64> out;
    const QString c = call.trimmed().toUpper();
    QSqlQuery q(connection());
    q.prepare(c.isEmpty()
                  ? QStringLiteral("SELECT id FROM qso WHERE deleted = 0 ORDER BY qso_datetime_on DESC LIMIT ?")
                  : QStringLiteral("SELECT id FROM qso WHERE deleted = 0 AND call = ? "
                                   "ORDER BY qso_datetime_on DESC LIMIT ?"));
    if (!c.isEmpty())
        q.addBindValue(c);
    q.addBindValue(qBound(1, limit, 500));
    if (q.exec()) {
        while (q.next())
            out << q.value(0).toLongLong();
    }
    return out;
}

bool LogDatabase::knowsQso(const AdifRecord& input) const
{
    AdifRecord record = input;
    if (record.value(QStringLiteral("BAND")).isEmpty()) {
        bool ok = false;
        const double mhz = record.value(QStringLiteral("FREQ")).toDouble(&ok);
        if (ok)
            record.set(QStringLiteral("BAND"), bands::fromMhz(mhz));
    }
    const QString call = record.value(QStringLiteral("CALL")).trimmed().toUpper();
    const QString band = record.value(QStringLiteral("BAND")).trimmed().toLower();
    const QString iso = isoFromAdif(record.value(QStringLiteral("QSO_DATE")), record.value(QStringLiteral("TIME_ON")));
    if (call.isEmpty() || band.isEmpty() || iso.isEmpty())
        return false;
    const QDateTime on = parseIso(iso);

    // Anche i cancellati: per questo non c'e' "deleted = 0".
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("SELECT id, call FROM qso WHERE qso_datetime_on BETWEEN ? AND ? AND band = ?"));
    q.addBindValue(on.addSecs(-m_dedupDigital).toString(Qt::ISODate));
    q.addBindValue(on.addSecs(m_dedupDigital).toString(Qt::ISODate));
    q.addBindValue(band);
    if (!q.exec())
        return false;
    QList<qint64> others;
    while (q.next()) {
        if (q.value(1).toString().trimmed().toUpper() == call)
            return true;
        others << q.value(0).toLongLong();
    }
    // Un nominativo corretto dopo: quello di prima sta nello storico.
    for (const qint64 id : std::as_const(others)) {
        for (const HistoryEntry& h : history(id)) {
            if (h.record.value(QStringLiteral("CALL")).trimmed().toUpper() == call)
                return true;
        }
    }
    return false;
}

std::optional<LogDatabase::Prepared> LogDatabase::prepare(const AdifRecord& input, InsertResult& error) const
{
    AdifRecord record = input;
    adif::normalizeMode(record);

    // La banda si ricava dalla frequenza quando manca: molti log la omettono.
    if (record.value(QStringLiteral("BAND")).isEmpty()) {
        bool ok = false;
        const double mhz = record.value(QStringLiteral("FREQ")).toDouble(&ok);
        if (ok)
            record.set(QStringLiteral("BAND"), bands::fromMhz(mhz));
    }

    if (record.contains(QStringLiteral("APP_DECOLOG_TAGS")))
        record.set(QStringLiteral("APP_DECOLOG_TAGS"), joinTags(splitTags(record.value(QStringLiteral("APP_DECOLOG_TAGS")))));

    Prepared p;
    p.call = record.value(QStringLiteral("CALL")).trimmed().toUpper();
    p.band = record.value(QStringLiteral("BAND")).trimmed().toLower();
    p.mode = record.value(QStringLiteral("MODE")).trimmed().toUpper();
    p.submode = record.value(QStringLiteral("SUBMODE")).trimmed().toUpper();
    p.on = isoFromAdif(record.value(QStringLiteral("QSO_DATE")), record.value(QStringLiteral("TIME_ON")));
    p.off = isoFromAdif(record.value(QStringLiteral("QSO_DATE_OFF")), record.value(QStringLiteral("TIME_OFF")));

    QStringList missing;
    if (p.call.isEmpty()) missing << QStringLiteral("CALL");
    if (p.on.isEmpty()) {
        const QString date = record.value(QStringLiteral("QSO_DATE")).trimmed();
        missing << (date.isEmpty() ? QStringLiteral("QSO_DATE/TIME_ON")
                                   : QStringLiteral("a valid QSO_DATE/TIME_ON (%1 %2)")
                                         .arg(date, record.value(QStringLiteral("TIME_ON")).trimmed()));
    }
    if (p.band.isEmpty()) missing << QStringLiteral("BAND/FREQ");
    if (p.mode.isEmpty()) missing << QStringLiteral("MODE");
    if (!missing.isEmpty()) {
        error.status = InsertResult::Status::Invalid;
        error.message = QStringLiteral("%1: missing %2")
                            .arg(p.call.isEmpty() ? QStringLiteral("?") : p.call,
                                 missing.join(QStringLiteral(", ")));
        return std::nullopt;
    }

    // Stati QSL: in tabella solo quelli diversi da "N", che e' il valore
    // predefinito. Un "N" esplicito resta in adif_extra, cosi' l'export
    // restituisce esattamente quello che e' entrato.
    QSet<QString> consumed;
    for (const auto& f : kQslFields) {
        QslState st;
        st.service = QLatin1String(f.service);
        bool any = false;
        const QString sent = record.value(QLatin1String(f.sent)).trimmed().toUpper();
        if (isStatusFlag(sent) && sent != QLatin1String("N")) {
            st.sent = sent;
            consumed << QLatin1String(f.sent);
            const QString date = record.value(QLatin1String(f.sentDate));
            if (!date.isEmpty()) {
                st.sentDate = date;
                consumed << QLatin1String(f.sentDate);
            }
            any = true;
        }
        if (*f.rcvd) {
            const QString rcvd = record.value(QLatin1String(f.rcvd)).trimmed().toUpper();
            if (isStatusFlag(rcvd) && rcvd != QLatin1String("N")) {
                st.rcvd = rcvd;
                consumed << QLatin1String(f.rcvd);
                const QString date = record.value(QLatin1String(f.rcvdDate));
                if (!date.isEmpty()) {
                    st.rcvdDate = date;
                    consumed << QLatin1String(f.rcvdDate);
                }
                any = true;
            }
        }
        if (st.service == QLatin1String("card")) {
            const QString via = record.value(QStringLiteral("QSL_SENT_VIA")).trimmed().toUpper();
            if (!via.isEmpty()) {
                st.via = via;
                consumed << QStringLiteral("QSL_SENT_VIA");
                any = true;
            }
        }
        if (any)
            p.qsl << st;
    }

    QJsonObject extra;
    QSet<QString> used;
    for (const auto& f : record.fields()) {
        // Date e ore valide stanno nelle colonne; se non si leggono restano come
        // sono, cosi' l'export non le perde.
        if (f.name == QLatin1String("QSO_DATE") || f.name == QLatin1String("TIME_ON"))
            continue;
        if ((f.name == QLatin1String("QSO_DATE_OFF") || f.name == QLatin1String("TIME_OFF")) && !p.off.isEmpty())
            continue;
        if (consumed.contains(f.name))
            continue;
        const Column* c = columnFor(f.name);
        const auto value = c ? toColumnValue(*c, f.value) : std::nullopt;
        if (c && value && !used.contains(f.name)) {
            used << f.name;
            p.columns.append({QLatin1String(c->column), *value});
        } else {
            extra.insert(f.name, f.value);
        }
    }
    if (!extra.isEmpty())
        p.extraJson = QString::fromUtf8(QJsonDocument(extra).toJson(QJsonDocument::Compact));
    return p;
}

bool LogDatabase::writeQsl(qint64 qsoId, const QList<QslState>& states, bool keepRemote)
{
    QSqlDatabase db = connection();
    QHash<QString, QslState> remote;
    if (keepRemote) {
        QSqlQuery r(db);
        r.prepare(QStringLiteral("SELECT service, sent, sent_date, rcvd, rcvd_date, remote_id, last_error, via "
                                 "FROM qsl_status WHERE qso_id = ?"));
        r.addBindValue(qsoId);
        if (!r.exec()) {
            m_lastError = r.lastError().text();
            return false;
        }
        while (r.next()) {
            QslState st;
            st.service = r.value(0).toString();
            st.sent = r.value(1).toString();
            st.sentDate = r.value(2).toString();
            st.rcvd = r.value(3).toString();
            st.rcvdDate = r.value(4).toString();
            st.remoteId = r.value(5).toString();
            st.lastError = r.value(6).toString();
            st.via = r.value(7).toString();
            remote.insert(st.service, st);
        }
        if (r.lastError().isValid()) {
            m_lastError = r.lastError().text();
            return false;
        }
    }

    QSqlQuery del(db);
    del.prepare(QStringLiteral("DELETE FROM qsl_status WHERE qso_id = ?"));
    del.addBindValue(qsoId);
    if (!del.exec())
        return false;

    QSet<QString> written;
    QSqlQuery ins(db);
    ins.prepare(QStringLiteral(
        "INSERT INTO qsl_status (qso_id, service, sent, sent_date, rcvd, rcvd_date, remote_id, last_error, via) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    auto nullable = [](const QString& s) { return s.isEmpty() ? QVariant() : QVariant(s); };
    for (const QslState& st : states) {
        const auto kept = remote.value(st.service);
        ins.addBindValue(qsoId);
        ins.addBindValue(st.service);
        ins.addBindValue(st.sent);
        ins.addBindValue(nullable(st.sentDate));
        ins.addBindValue(st.rcvd);
        ins.addBindValue(nullable(st.rcvdDate));
        ins.addBindValue(nullable(st.remoteId.isEmpty() ? kept.remoteId : st.remoteId));
        // An operator marking an upload as sent has resolved the previous
        // upload failure. Editing unrelated fields or received status must not
        // silently clear the diagnostic from an unsuccessful upload.
        const bool manuallyMarkedSent = st.sent == QLatin1String("Y") && kept.sent != QLatin1String("Y");
        ins.addBindValue(nullable(manuallyMarkedSent ? st.lastError
                                                   : (st.lastError.isEmpty() ? kept.lastError : st.lastError)));
        ins.addBindValue(nullable(st.via));
        if (!ins.exec())
            return false;
        written << st.service;
    }
    // I servizi senza campi ADIF non sono rappresentati nel record editato:
    // conservarne tutto lo stato, altrimenti un edit li rimette da inviare.
    // Per i servizi ADIF, un errore o id remoto sopravvive a un ritorno a N.
    for (auto it = remote.cbegin(); it != remote.cend(); ++it) {
        if (written.contains(it.key()))
            continue;
        const bool adifMapped = std::any_of(kQslFields.cbegin(), kQslFields.cend(),
                                            [&it](const QslFields& f) { return it.key() == QLatin1String(f.service); });
        const QslState& kept = it.value();
        if (adifMapped && kept.remoteId.isEmpty() && kept.lastError.isEmpty())
            continue;
        ins.addBindValue(qsoId);
        ins.addBindValue(it.key());
        ins.addBindValue(adifMapped ? QStringLiteral("N") : kept.sent);
        ins.addBindValue(adifMapped ? QVariant() : nullable(kept.sentDate));
        ins.addBindValue(adifMapped ? QStringLiteral("N") : kept.rcvd);
        ins.addBindValue(adifMapped ? QVariant() : nullable(kept.rcvdDate));
        ins.addBindValue(nullable(kept.remoteId));
        ins.addBindValue(nullable(kept.lastError));
        ins.addBindValue(adifMapped ? QVariant() : nullable(kept.via));
        if (!ins.exec())
            return false;
    }
    return true;
}

std::optional<InsertResult> LogDatabase::preflightQso(const AdifRecord& record, bool manual) const
{
    InsertResult error;
    if (!isOpen()) { error.message=QStringLiteral("database not open"); return error; }
    const auto prepared=prepare(record,error);
    if (!prepared) return error;
    QString duplicateError;
    const auto duplicate=findDuplicate(prepared->call,prepared->band,prepared->mode,prepared->submode,
                                       parseIso(prepared->on),dedupWindowSeconds(manual),&duplicateError);
    if (!duplicateError.isEmpty()) { error.message=QStringLiteral("Cannot check duplicate QSO: %1").arg(duplicateError); return error; }
    if (duplicate) {
        error.status=InsertResult::Status::Duplicate; error.id=*duplicate;
        error.message=QStringLiteral("%1 %2 %3: already in log")
            .arg(prepared->call,prepared->band,displayMode(prepared->mode,prepared->submode));
        return error;
    }
    return std::nullopt;
}

InsertResult LogDatabase::insertQso(const AdifRecord& input, const QString& source,
                                    const QString& sourceApp, bool manual, qint64 stationProfileId,
                                    bool checkDuplicate, qint64 radioSessionId, qint64 radioMemberId,
                                    std::optional<RoverInsertGuard> roverGuard)
{
    return insertQsoImpl(input,source,sourceApp,manual,stationProfileId,checkDuplicate,radioSessionId,radioMemberId,roverGuard,false);
}

InsertResult LogDatabase::insertQsoImpl(const AdifRecord& input, const QString& source,
                                    const QString& sourceApp, bool manual, qint64 stationProfileId,
                                    bool checkDuplicate, qint64 radioSessionId, qint64 radioMemberId,
                                    std::optional<RoverInsertGuard> roverGuard, bool verifiedBandGrant)
{
    InsertResult result;
    if (!isOpen()) {
        result.message = QStringLiteral("database not open");
        return result;
    }

    const auto p = prepare(input, result);
    if (!p)
        return result;

    // Un'attivazione puo' ripassare la stessa stazione: il chiamante decide se il doppione conta.
    if (const auto dup = checkDuplicate ? findDuplicate(p->call, p->band, p->mode, p->submode, parseIso(p->on),
                                                        dedupWindowSeconds(manual))
                                        : std::nullopt) {
        result.status = InsertResult::Status::Duplicate;
        result.id = *dup;
        result.message = QStringLiteral("%1 %2 %3: already in log")
                             .arg(p->call, p->band, displayMode(p->mode, p->submode));
        return result;
    }

    const QString now = nowIso();
    QStringList columns{QStringLiteral("uuid"), QStringLiteral("qso_datetime_on"),
                        QStringLiteral("qso_datetime_off"), QStringLiteral("source"),
                        QStringLiteral("source_app"), QStringLiteral("created_at"),
                        QStringLiteral("updated_at"), QStringLiteral("station_profile_id"),
                        QStringLiteral("adif_extra")};
    QVariantList values{QUuid::createUuid().toString(QUuid::WithoutBraces), p->on,
                        p->off.isEmpty() ? QVariant() : QVariant(p->off), source,
                        sourceApp.isEmpty() ? QVariant() : QVariant(sourceApp), now, now,
                        stationProfileId > 0 ? QVariant(stationProfileId) : QVariant(),
                        p->extraJson.isEmpty() ? QVariant() : QVariant(p->extraJson)};
    for (const auto& [column, value] : p->columns) {
        columns << column;
        values << value;
    }

    QSqlDatabase db = connection();
    QSqlQuery savepoint(db);
    if (!savepoint.exec(QStringLiteral("SAVEPOINT decolog_insert_qso"))) {
        result.message = savepoint.lastError().text();
        m_lastError = result.message;
        return result;
    }
    const auto rollbackInsert = [&] {
        QSqlQuery rollback(db);
        rollback.exec(QStringLiteral("ROLLBACK TO SAVEPOINT decolog_insert_qso"));
        rollback.exec(QStringLiteral("RELEASE SAVEPOINT decolog_insert_qso"));
    };
    const QString contestSession=input.value(QStringLiteral("APP_DECOLOG_ACTIVATION_UUID")).trimmed();
    if (!verifiedBandGrant && !contestSession.isEmpty()) {
        QSqlQuery mode(db);
        if (!mode.exec(QStringLiteral("UPDATE app_setting SET value=value WHERE 0"))) {
            result.message=mode.lastError().text(); rollbackInsert(); return result;
        }
        mode.prepare(QStringLiteral("SELECT 1 FROM app_setting WHERE key=?"));
        mode.addBindValue(QStringLiteral("contest.bandSerialEvent.")+contestSession);
        if (!mode.exec()) { result.message=mode.lastError().text(); rollbackInsert(); return result; }
        if (mode.next()) { result.message=QStringLiteral("This contest requires a band-scoped serial grant"); rollbackInsert(); return result; }
    }
    if (roverGuard) {
        const auto reject=[&] { rollbackInsert(); result.message=QCoreApplication::translate("LogDatabase", "Rover session or position changed; review the locator before saving."); m_lastError=result.message; return result; };
        QSqlQuery rover(db);
        if (!rover.exec(QStringLiteral("SELECT id,uuid,COALESCE(station_profile_id,0) FROM rover_session WHERE ended_at IS NULL LIMIT 1"))) return reject();
        const bool active=rover.next();
        if (rover.lastError().isValid() || active!=(roverGuard->sessionId>0)) return reject();
        if (active) {
            if (rover.value(0).toLongLong()!=roverGuard->sessionId || rover.value(1).toString()!=roverGuard->sessionUuid ||
                rover.value(2).toLongLong()!=stationProfileId || roverGuard->grid.isEmpty() ||
                input.value(QStringLiteral("MY_GRIDSQUARE")).compare(roverGuard->grid,Qt::CaseInsensitive)!=0) return reject();
            const QDateTime when=parseIso(p->on); if (!when.isValid()) return reject();
            QSqlQuery position(db); position.prepare(QStringLiteral("SELECT MIN(gridsquare),COUNT(DISTINCT gridsquare) FROM rover_position WHERE session_id=? AND effective_at=(SELECT MAX(effective_at) FROM rover_position WHERE session_id=? AND effective_at<=?)"));
            position.addBindValue(roverGuard->sessionId); position.addBindValue(roverGuard->sessionId);
            position.addBindValue(when.toUTC().toString(QStringLiteral("yyyy-MM-dd'T'HH:mm'Z'")));
            if (!position.exec() || !position.next() || position.value(1).toInt()!=1 ||
                position.value(0).toString()!=roverGuard->grid) return reject();
        }
    }
    if (radioSessionId || radioMemberId) {
        QSqlQuery radio(db);
        radio.prepare(QStringLiteral("SELECT s.uuid,m.call,COALESCE(s.station_profile_id,0) FROM radio_net_session s "
                                     "JOIN radio_net_member m ON m.session_id=s.id "
                                     "WHERE s.id=? AND m.id=? AND s.ended_at IS NULL"));
        radio.addBindValue(radioSessionId); radio.addBindValue(radioMemberId);
        if (!radio.exec() || !radio.next() || radio.value(0).toString()!=input.value(QStringLiteral("APP_DECOLOG_RADIO_NET_SESSION")) ||
            radio.value(1).toString().compare(p->call,Qt::CaseInsensitive)!=0 ||
            radio.value(1).toString().compare(input.value(QStringLiteral("APP_DECOLOG_RADIO_NET_CALL")),Qt::CaseInsensitive)!=0 ||
            (radio.value(2).toLongLong()>0 && radio.value(2).toLongLong()!=stationProfileId)) {
            rollbackInsert(); result.message=QStringLiteral("The radio net session or participant no longer matches this QSO.");
            m_lastError=result.message; return result;
        }
    }
    QSqlQuery q(db);
    QStringList marks;
    marks.fill(QStringLiteral("?"), columns.size());
    q.prepare(QStringLiteral("INSERT INTO qso (%1) VALUES (%2)")
                  .arg(columns.join(QLatin1Char(',')), marks.join(QLatin1Char(','))));
    for (const auto& v : values)
        q.addBindValue(v);
    if (!q.exec()) {
        result.message = q.lastError().text();
        rollbackInsert();
        result.status = InsertResult::Status::Error;
        m_lastError = result.message;
        return result;
    }
    result.id = q.lastInsertId().toLongLong();
    if (!p->qsl.isEmpty() && !writeQsl(result.id, p->qsl, false)) {
        rollbackInsert();
        result.status = InsertResult::Status::Error;
        result.id = 0;
        result.message = QStringLiteral("cannot write QSL status");
        m_lastError = result.message;
        return result;
    }
    if (!savepoint.exec(QStringLiteral("RELEASE SAVEPOINT decolog_insert_qso"))) {
        result.message = savepoint.lastError().text();
        rollbackInsert();
        result.status = InsertResult::Status::Error;
        result.id = 0;
        m_lastError = result.message;
        return result;
    }
    result.status = InsertResult::Status::Inserted;
    return result;
}

std::optional<bool> LogDatabase::contestSerialUsedInSession(const QString& sessionUuid, int serial, QString* error) const
{
    if (error) error->clear();
    if (!isOpen() || sessionUuid.isEmpty() || serial<=0) { if (error) *error=QStringLiteral("Invalid contest serial query"); return std::nullopt; }
    QSqlQuery used(connection());
    used.prepare(QStringLiteral("SELECT 1 FROM qso WHERE deleted=0 AND "
        "(CASE WHEN json_valid(adif_extra) THEN json_extract(adif_extra,'$.APP_DECOLOG_ACTIVATION_UUID') END)=? "
        "AND trim(COALESCE(CASE WHEN json_valid(adif_extra) THEN json_extract(adif_extra,'$.STX') END,''))<>'' "
        "AND trim(COALESCE(CASE WHEN json_valid(adif_extra) THEN json_extract(adif_extra,'$.STX') END,'')) NOT GLOB '*[^0-9]*' "
        "AND CAST(json_extract(adif_extra,'$.STX') AS INTEGER)=? LIMIT 1"));
    used.addBindValue(sessionUuid); used.addBindValue(serial);
    if (!used.exec()) { if (error) *error=used.lastError().text(); return std::nullopt; }
    const bool found=used.next();
    if (used.lastError().isValid()) { if (error) *error=used.lastError().text(); return std::nullopt; }
    return found;
}

std::optional<bool> LogDatabase::contestSerialUsedInSessionBand(const QString& sessionUuid, int serial, const QString& band, QString* error, qint64 excludeQsoId, bool includeDeleted) const
{
    if (error) error->clear();
    const QString target=band.trimmed().toLower();
    if (!isOpen() || sessionUuid.isEmpty() || serial<=0 || !bands::all().contains(target)) {
        if (error) *error=QStringLiteral("Invalid contest serial band query"); return std::nullopt;
    }
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("SELECT id FROM qso WHERE ") + (includeDeleted ? QString() : QStringLiteral("deleted=0 AND ")) + QStringLiteral("id<>? AND "
        "(CASE WHEN json_valid(adif_extra) THEN json_extract(adif_extra,'$.APP_DECOLOG_ACTIVATION_UUID') END)=? "
        "AND EXISTS(SELECT 1 FROM json_each(CASE WHEN json_valid(qso.adif_extra) THEN qso.adif_extra ELSE '{}' END) e "
        "WHERE UPPER(e.key) IN ('STX','STX_STRING') AND e.type IN ('text','integer','real') AND trim(e.value)<>'' "
        "AND trim(e.value) NOT GLOB '*[^0-9]*' AND CAST(e.value AS INTEGER)=?)"));
    query.addBindValue(excludeQsoId); query.addBindValue(sessionUuid); query.addBindValue(serial);
    if (!query.exec()) { if (error) *error=query.lastError().text(); return std::nullopt; }
    bool found=false;
    while (query.next()) {
        QString reason; const auto record=recordChecked(query.value(0).toLongLong(),&reason);
        if (!record) { if (error) *error=reason; return std::nullopt; }
        const QString stx=record->value(QStringLiteral("STX")).trimmed(), exchange=record->value(QStringLiteral("STX_STRING")).trimmed();
        static const QRegularExpression digits(QStringLiteral("^[0-9]+$"));
        if (digits.match(stx).hasMatch() && digits.match(exchange).hasMatch()) {
            bool a=false,b=false; const qlonglong first=stx.toLongLong(&a), second=exchange.toLongLong(&b);
            if (!a || !b || first!=second) { if (error) *error=QStringLiteral("Existing contest serial fields disagree"); return std::nullopt; }
        }
        const QString candidate=record->value(QStringLiteral("BAND")).trimmed().toLower();
        if (!bands::all().contains(candidate)) { if (error) *error=QStringLiteral("Existing contest serial has an unknown band"); return std::nullopt; }
        if (candidate==target) found=true;
    }
    if (query.lastError().isValid()) { if (error) *error=query.lastError().text(); return std::nullopt; }
    return found;
}

QString LogDatabase::contestSerialBandScope(const QString& eventId, const QString& band)
{
    static const QRegularExpression eventPattern(QStringLiteral("^[A-Za-z0-9._-]{1,160}$"));
    const QString target=band.trimmed().toLower();
    if (!eventPattern.match(eventId).hasMatch() || !bands::all().contains(target)) return {};
    return QStringLiteral("band-v1:")+eventId+QLatin1Char(':')+target;
}

QVariantMap LogDatabase::contestBandEventReview(const QString& sessionUuid, int offset, const QString& expectedEvent) const
{
    if (!isOpen() || sessionUuid.trimmed().isEmpty() || offset<0 || offset>1000000) return {{QStringLiteral("error"),QStringLiteral("Invalid contest session or review page")}};
    const auto db=connection(); QSqlQuery tx(db);
    if (!tx.exec(QStringLiteral("SAVEPOINT contest_band_review"))) return {{QStringLiteral("error"),tx.lastError().text()}};
    const auto fail=[&](const QString& error) { QSqlQuery undo(db); undo.exec(QStringLiteral("ROLLBACK TO SAVEPOINT contest_band_review")); undo.exec(QStringLiteral("RELEASE SAVEPOINT contest_band_review")); return QVariantMap{{QStringLiteral("error"),error}}; };
    QSqlQuery q(db); q.prepare(QStringLiteral("SELECT value FROM app_setting WHERE key=?"));
    q.addBindValue(QStringLiteral("contest.bandSerialEvent.")+sessionUuid);
    if (!q.exec()) return fail(q.lastError().text());
    if (!q.next()) {
        if (q.lastError().isValid()) return fail(q.lastError().text());
        if (!expectedEvent.isEmpty()) return fail(QCoreApplication::translate("LogDatabase", "Contest event changed; refresh the review"));
        q.finish(); if (!tx.exec(QStringLiteral("RELEASE SAVEPOINT contest_band_review"))) return fail(tx.lastError().text());
        return {};
    }
    const QString event=q.value(0).toString(); q.finish();
    if (!expectedEvent.isEmpty() && event!=expectedEvent) return fail(QCoreApplication::translate("LogDatabase", "Contest event changed; refresh the review"));
    q.prepare(QStringLiteral("SELECT 1 FROM contest_serial_activation a LEFT JOIN contest_serial_request r "
        "ON r.scope=a.scope AND r.requester=a.requester AND r.request_id=a.request_id "
        "WHERE a.activation_session=? AND r.scope IS NULL LIMIT 1"));
    q.addBindValue(sessionUuid); if (!q.exec()) return fail(q.lastError().text());
    if (q.next()) return fail(QCoreApplication::translate("LogDatabase", "A contest serial request is missing; the review is incomplete."));
    if (q.lastError().isValid()) return fail(q.lastError().text());
    q.finish();
    q.prepare(QStringLiteral("SELECT scope,requester,request_id,authority,minimum,serial,state,use_id,retired_at,original_state,blocked_serial,blocked_reason FROM ("
                             "SELECT r.scope AS scope,r.requester AS requester,r.request_id AS request_id,r.authority AS authority,r.minimum AS minimum,r.serial AS serial,r.state AS state,r.use_id AS use_id,'' AS retired_at,'' AS original_state,b.serial AS blocked_serial,b.reason AS blocked_reason "
                             "FROM contest_serial_activation a JOIN contest_serial_request r ON r.scope=a.scope AND r.requester=a.requester AND r.request_id=a.request_id LEFT JOIN contest_serial_block b ON b.scope=r.scope AND b.requester=r.requester AND b.request_id=r.request_id WHERE a.activation_session=? "
                             "UNION ALL SELECT scope,requester,request_id,authority,minimum,retired_serial,'retired',NULL,retired_at,original_state,NULL,NULL FROM contest_serial_retired WHERE activation_session=?"
                             ") ORDER BY scope,requester,request_id LIMIT 51 OFFSET ?"));
    q.addBindValue(sessionUuid); q.addBindValue(sessionUuid); q.addBindValue(offset); if (!q.exec()) return fail(q.lastError().text());
    QVariantList rows; bool more=false;
    while (q.next()) {
        if (rows.size()==50) { more=true; break; }
        rows.append(QVariantMap{{QStringLiteral("scope"),q.value(0)},{QStringLiteral("requester"),q.value(1)},
            {QStringLiteral("requestId"),q.value(2)},{QStringLiteral("authority"),q.value(3)},
            {QStringLiteral("minimum"),q.value(4)},{QStringLiteral("serial"),q.value(5)},
            {QStringLiteral("state"),q.value(6)},{QStringLiteral("useId"),q.value(7)},{QStringLiteral("retiredAt"),q.value(8)},{QStringLiteral("originalState"),q.value(9)},
            {QStringLiteral("blockedSerial"),q.value(10)},{QStringLiteral("blockReason"),q.value(11)}});
    }
    if (q.lastError().isValid()) return fail(q.lastError().text());
    q.finish(); if (!tx.exec(QStringLiteral("RELEASE SAVEPOINT contest_band_review"))) return fail(tx.lastError().text());
    return {{QStringLiteral("session"),sessionUuid},{QStringLiteral("event"),event},{QStringLiteral("requests"),rows},{QStringLiteral("offset"),offset},{QStringLiteral("hasMore"),more}};
}

bool LogDatabase::setContestBandEventBeforeRequests(const QString& sessionUuid, const QString& expectedEvent, const QString& newEvent, QString* error)
{
    if (error) error->clear();
    if (!isOpen() || sessionUuid.trimmed().isEmpty() || contestSerialBandScope(newEvent,QStringLiteral("20m")).isEmpty()) {
        if (error) *error=QStringLiteral("Invalid contest event selection"); return false;
    }
    auto db=connection(); QSqlQuery q(db);
    if (!q.exec(QStringLiteral("BEGIN IMMEDIATE"))) { if (error) *error=q.lastError().text(); return false; }
    const auto fail=[&](const QString& message) { db.rollback(); if (error) *error=message; return false; };
    q.prepare(QStringLiteral("SELECT last_json FROM activation_run WHERE uuid=? AND ended_at IS NULL")); q.addBindValue(sessionUuid);
    if (!q.exec()) return fail(q.lastError().text());
    if (!q.next()) return fail(QStringLiteral("Contest session changed"));
    const auto doc=QJsonDocument::fromJson(q.value(0).toByteArray()); const auto state=doc.object(); q.finish();
    const QString contest=state.value(QStringLiteral("contestId")).toString().trimmed().toUpper();
    if (!doc.isObject() || !state.value(QStringLiteral("active")).toBool() || !state.value(QStringLiteral("serialEnabled")).toBool()
        || state.value(QStringLiteral("kind")).toString()!=QLatin1String("contest")
        || (contest!=QLatin1String("CQ-WPX-CW") && contest!=QLatin1String("CQ-WPX-SSB") && contest!=QLatin1String("CQ-WPX-RTTY")))
        return fail(QStringLiteral("Band serial event requires an active serial-enabled CQ WPX contest"));
    const QString key=QStringLiteral("contest.bandSerialEvent.")+sessionUuid;
    q.prepare(QStringLiteral("SELECT value FROM app_setting WHERE key=?")); q.addBindValue(key);
    if (!q.exec()) return fail(q.lastError().text());
    const bool foundEvent=q.next();
    if (!foundEvent && q.lastError().isValid()) return fail(q.lastError().text());
    const QString current=foundEvent ? q.value(0).toString() : QString(); q.finish();
    if (current!=expectedEvent) return fail(QStringLiteral("Band serial event changed; review it again"));
    if (current!=newEvent) {
        q.prepare(QStringLiteral("SELECT 1 FROM contest_serial_activation WHERE activation_session=? LIMIT 1")); q.addBindValue(sessionUuid);
        if (!q.exec()) return fail(q.lastError().text());
        if (q.next()) return fail(QStringLiteral("Serial requests already exist for this session; reconciliation is required"));
        if (q.lastError().isValid()) return fail(q.lastError().text());
        q.finish();
        q.prepare(QStringLiteral("SELECT 1 FROM qso WHERE (CASE WHEN json_valid(adif_extra) THEN json_extract(adif_extra,'$.APP_DECOLOG_ACTIVATION_UUID') END)=? LIMIT 1"));
        q.addBindValue(sessionUuid);
        if (!q.exec()) return fail(q.lastError().text());
        if (q.next()) return fail(QStringLiteral("Contest QSOs already exist for this session; reconciliation is required"));
        if (q.lastError().isValid()) return fail(q.lastError().text());
        q.finish();
        q.prepare(QStringLiteral("INSERT INTO app_setting(key,value) VALUES(?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value"));
        q.addBindValue(key); q.addBindValue(newEvent); if (!q.exec()) return fail(q.lastError().text());
    }
    if (!db.commit()) return fail(db.lastError().text());
    return true;
}

InsertResult LogDatabase::insertManualQsoWithSessionSerial(const AdifRecord& record, const QString& sourceApp,
                                                          qint64 stationProfileId, qint64 radioSessionId, qint64 radioMemberId,
                                                          std::optional<RoverInsertGuard> roverGuard)
{
    InsertResult result; QSqlDatabase db=connection(); QSqlQuery tx(db);
    if (!isOpen() || !tx.exec(QStringLiteral("SAVEPOINT manual_contest_serial"))) { result.message=QStringLiteral("Cannot start contest serial check"); return result; }
    const auto fail=[&](const QString& message) { QSqlQuery undo(db); undo.exec(QStringLiteral("ROLLBACK TO SAVEPOINT manual_contest_serial"));
        undo.exec(QStringLiteral("RELEASE SAVEPOINT manual_contest_serial")); InsertResult failed; failed.message=message; return failed; };
    bool valid=false; const int serial=record.value(QStringLiteral("STX")).trimmed().toInt(&valid);
    const QString session=record.value(QStringLiteral("APP_DECOLOG_ACTIVATION_UUID")).trimmed();
    if (!valid || serial<=0 || session.isEmpty()) return fail(QStringLiteral("Tracked contest session or serial is unavailable"));
    QSqlQuery mode(db); mode.prepare(QStringLiteral("SELECT 1 FROM app_setting WHERE key=?"));
    mode.addBindValue(QStringLiteral("contest.bandSerialEvent.")+session);
    if (!mode.exec()) return fail(mode.lastError().text());
    if (mode.next()) return fail(QStringLiteral("This contest requires a band-scoped serial grant"));
    mode.finish();
    QString error; const auto used=contestSerialUsedInSession(session,serial,&error);
    if (!used) return fail(QStringLiteral("Cannot check contest serials: %1").arg(error));
    if (*used) return fail(QStringLiteral("Contest serial is already used in this session"));
    result=insertQso(record,QStringLiteral("manual"),sourceApp,true,stationProfileId,false,radioSessionId,radioMemberId,roverGuard);
    if (result.status!=InsertResult::Status::Inserted) { const QString message=result.message; auto failed=fail(message); failed.status=result.status; return failed; }
    if (!tx.exec(QStringLiteral("RELEASE SAVEPOINT manual_contest_serial"))) return fail(QStringLiteral("Cannot commit contest QSO"));
    return result;
}

InsertResult LogDatabase::insertQsoWithContestSerial(const AdifRecord& input, const QString& source,
                                                     const QString& scope, const QString& requester,
                                                     const QString& requestId, const QString& authority,
                                                     const QString& sourceApp, bool manual,
                                                     qint64 stationProfileId, bool checkDuplicate,
                                                     qint64 radioSessionId, qint64 radioMemberId,
                                                     std::optional<RoverInsertGuard> roverGuard, const QString& bandEventId)
{
    InsertResult result;
    if (!isOpen()) { result.message=QStringLiteral("database not open"); return result; }
    QSqlDatabase db=connection(); QSqlQuery q(db);
    if (!q.exec(QStringLiteral("SAVEPOINT contest_serial_insert"))) { result.message=q.lastError().text(); return result; }
    const auto rollback=[&] {
        QSqlQuery undo(db); undo.exec(QStringLiteral("ROLLBACK TO SAVEPOINT contest_serial_insert"));
        undo.exec(QStringLiteral("RELEASE SAVEPOINT contest_serial_insert"));
    };
    const auto fail=[&](const QString& error) {
        rollback(); InsertResult r; r.message=error; return r;
    };
    const QString band=input.value(QStringLiteral("BAND")).trimmed().toLower();
    if (!bandEventId.isEmpty()) {
        const QString expected=contestSerialBandScope(bandEventId,band);
        if (expected.isEmpty() || scope!=expected || input.value(QStringLiteral("APP_DECOLOG_ACTIVATION_UUID")).trimmed().isEmpty())
            return fail(QStringLiteral("Band serial grant does not match the contest session and band"));
        const QString frequency=input.value(QStringLiteral("FREQ")).trimmed();
        if (!frequency.isEmpty()) {
            bool ok=false; const double mhz=frequency.toDouble(&ok);
            if (!ok || !std::isfinite(mhz) || mhz<=0 || bands::fromMhz(mhz)!=band)
                return fail(QStringLiteral("QSO frequency does not match the serial band"));
        }
        // Acquire the SQLite write reservation before reading the grant. A
        // deferred read followed by a write cannot be upgraded reliably when
        // another connection commits in between. WHERE 0 changes no rows.
        if (!q.exec(QStringLiteral("UPDATE contest_serial_request SET state=state WHERE 0")))
            return fail(q.lastError().text());
        q.prepare(QStringLiteral("SELECT r.last_json FROM contest_serial_activation a JOIN activation_run r ON r.uuid=a.activation_session "
                                 "WHERE a.scope=? AND a.requester=? AND a.request_id=? AND a.activation_session=? AND r.ended_at IS NULL"));
        q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(requestId);
        q.addBindValue(input.value(QStringLiteral("APP_DECOLOG_ACTIVATION_UUID")).trimmed());
        if (!q.exec()) return fail(q.lastError().text());
        if (!q.next()) return fail(QStringLiteral("Band serial grant is not bound to the active contest session"));
        const QJsonDocument doc=QJsonDocument::fromJson(q.value(0).toByteArray()); const QJsonObject state=doc.object(); q.finish();
        const QString contest=state.value(QStringLiteral("contestId")).toString().trimmed().toUpper();
        if (!doc.isObject() || !state.value(QStringLiteral("active")).toBool() || !state.value(QStringLiteral("serialEnabled")).toBool()
            || state.value(QStringLiteral("kind")).toString()!=QLatin1String("contest")
            || (contest!=QLatin1String("CQ-WPX-CW") && contest!=QLatin1String("CQ-WPX-SSB") && contest!=QLatin1String("CQ-WPX-RTTY")))
            return fail(QStringLiteral("Band serial grant requires an active serial-enabled CQ WPX contest"));
        const QString eventKey=QStringLiteral("contest.bandSerialEvent.")+input.value(QStringLiteral("APP_DECOLOG_ACTIVATION_UUID")).trimmed();
        q.prepare(QStringLiteral("INSERT OR IGNORE INTO app_setting(key,value) VALUES(?,?)")); q.addBindValue(eventKey); q.addBindValue(bandEventId);
        if (!q.exec()) return fail(q.lastError().text());
        q.prepare(QStringLiteral("SELECT value FROM app_setting WHERE key=?")); q.addBindValue(eventKey);
        if (!q.exec()) return fail(q.lastError().text());
        if (!q.next() || q.value(0).toString()!=bandEventId) return fail(QStringLiteral("Band serial event differs from the event already bound to this session"));
        q.finish();
    }
    q.prepare(QStringLiteral("SELECT authority,serial,state FROM contest_serial_request WHERE scope=? AND requester=? AND request_id=?"));
    q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(requestId);
    if (!q.exec()) return fail(q.lastError().text());
    if (!q.next()) return fail(QStringLiteral("Unknown serial request"));
    const QString storedAuthority=q.value(0).toString(); const int serial=q.value(1).toInt(); const QString state=q.value(2).toString(); q.finish();
    if (storedAuthority!=authority || state!=QLatin1String("granted") || serial<1)
        return fail(QStringLiteral("The requested serial grant is unavailable or does not match the authority"));
    const QString session=input.value(QStringLiteral("APP_DECOLOG_ACTIVATION_UUID")).trimmed();
    if (!session.isEmpty()) {
        if (bandEventId.isEmpty()) {
            q.prepare(QStringLiteral("SELECT 1 FROM app_setting WHERE key=?"));
            q.addBindValue(QStringLiteral("contest.bandSerialEvent.")+session);
            if (!q.exec()) return fail(q.lastError().text());
            if (q.next()) return fail(QStringLiteral("This contest requires a band-scoped serial grant"));
            q.finish();
        }
        QString error; const auto used=bandEventId.isEmpty() ? contestSerialUsedInSession(session,serial,&error) : contestSerialUsedInSessionBand(session,serial,band,&error);
        if (!used) return fail(QStringLiteral("Cannot check contest serials: %1").arg(error));
        if (*used) return fail(QStringLiteral("Contest serial is already used in this session"));
    }
    const QString existing=input.value(QStringLiteral("STX")).trimmed();
    if (!existing.isEmpty()) {
        bool ok=false; const int number=existing.toInt(&ok);
        if (!ok || number!=serial) return fail(QStringLiteral("The QSO serial differs from the granted serial"));
    }
    const QString exchange=input.value(QStringLiteral("STX_STRING")).trimmed();
    static const QRegularExpression numericExchange(QStringLiteral("^[0-9]+$"));
    if (numericExchange.match(exchange).hasMatch()) {
        bool ok=false; const int number=exchange.toInt(&ok);
        if (!ok || number!=serial) return fail(QStringLiteral("The numeric sent exchange differs from the granted serial"));
    }
    AdifRecord record=input; if (existing.isEmpty()) record.set(QStringLiteral("STX"),QString::number(serial));
    result=insertQsoImpl(record,source,sourceApp,manual,stationProfileId,checkDuplicate,radioSessionId,radioMemberId,roverGuard,!bandEventId.isEmpty());
    if (result.status!=InsertResult::Status::Inserted) { rollback(); return result; }
    const auto qso=meta(result.id);
    if (!qso || qso->uuid.isEmpty()) return fail(QStringLiteral("Cannot identify the inserted QSO"));
    q.prepare(QStringLiteral("UPDATE contest_serial_request SET state='consumed',use_id=?,updated_at=? WHERE scope=? AND requester=? AND request_id=? AND authority=? AND state='granted' AND serial=?"));
    q.addBindValue(qso->uuid); q.addBindValue(nowIso()); q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(requestId); q.addBindValue(authority); q.addBindValue(serial);
    if (!q.exec() || q.numRowsAffected()!=1) return fail(q.lastError().text().isEmpty()?QStringLiteral("Could not bind the serial to the QSO"):q.lastError().text());
    if (!q.exec(QStringLiteral("RELEASE SAVEPOINT contest_serial_insert"))) return fail(q.lastError().text());
    return result;
}

ContestNetChangePage LogDatabase::contestNetChangesAfter(qint64 sequence, int limit) const
{
    ContestNetChangePage page;
    if (!isOpen()) { page.error=QStringLiteral("database not open"); return page; }
    if (sequence<0 || limit<1 || limit>500) { page.error=QStringLiteral("Invalid journal cursor or page size"); return page; }
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("SELECT sequence,qso_uuid,previous_qso_uuid,revision,deleted FROM contest_net_change WHERE sequence>? ORDER BY sequence LIMIT ?"));
    q.addBindValue(sequence); q.addBindValue(limit+1);
    if (!q.exec()) { page.error=q.lastError().text(); return page; }
    while (q.next()) {
        if (page.changes.size()==limit) { page.hasMore=true; break; }
        page.changes.append({q.value(0).toLongLong(),q.value(1).toString(),q.value(2).toString(),q.value(3).toInt(),q.value(4).toBool()});
    }
    page.ok=true;
    return page;
}

ExtensionQsoEventPage LogDatabase::extensionEventsAfter(const QString& logIdentity, qint64 sequence, int limit) const
{
    ExtensionQsoEventPage page;
    if (!isOpen()) { page.error=QStringLiteral("database not open"); return page; }
    if (logIdentity.isEmpty() || sequence<0 || limit<1 || limit>500) { page.error=QStringLiteral("invalid event cursor or page size"); return page; }
    if (!fileIdentityMatchesOpen() || identity()!=logIdentity) { page.error=QStringLiteral("log changed"); return page; }
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("SELECT s.pruned_through,s.high_watermark,e.sequence,e.qso_uuid,e.previous_qso_uuid,e.revision,e.kind,e.service,e.recorded_at "
                             "FROM extension_qso_event_state s LEFT JOIN extension_qso_event e ON e.sequence>? WHERE s.id=1 ORDER BY e.sequence LIMIT ?"));
    q.addBindValue(sequence); q.addBindValue(limit+1);
    if (!q.exec()) { page.error=q.lastError().text(); return page; }
    bool stateSeen=false;
    while (q.next()) {
        if (!stateSeen) {
            stateSeen=true; page.prunedThrough=q.value(0).toLongLong(); page.highWatermark=q.value(1).toLongLong();
            if (sequence<page.prunedThrough) { page.gap=true; page.error=QStringLiteral("event history pruned"); break; }
            if (sequence>page.highWatermark) { page.cursorAhead=true; page.error=QStringLiteral("event cursor ahead"); break; }
        }
        if (q.value(2).isNull()) continue;
        if (page.events.size()==limit) { page.hasMore=true; break; }
        page.events.append({q.value(2).toLongLong(),q.value(3).toString(),q.value(4).toString(),q.value(5).toInt(),q.value(6).toString(),q.value(7).toString(),q.value(8).toString()});
    }
    if (!stateSeen || q.lastError().isValid()) { page.events.clear(); page.error=QStringLiteral("event journal unavailable"); return page; }
    if (!fileIdentityMatchesOpen() || identity()!=logIdentity) { page.events.clear(); page.gap=false; page.cursorAhead=false; page.error=QStringLiteral("log changed"); return page; }
    page.ok=!page.gap && !page.cursorAhead;
    return page;
}

QString LogDatabase::snapshotJson(qint64 id, QString* error) const
{
    const auto r = recordChecked(id, error);
    if (!r)
        return {};
    const auto m = meta(id);
    if (!m) {
        if (error) *error = QStringLiteral("cannot read QSO metadata for history");
        return {};
    }
    QJsonArray fields;
    for (const auto& f : r->fields())
        fields.append(QJsonArray{f.name, f.value});
    QJsonObject obj{
        {QStringLiteral("fields"), fields},
        {QStringLiteral("uuid"), m->uuid},
        {QStringLiteral("revision"), m->revision},
        {QStringLiteral("source"), m->source},
        {QStringLiteral("source_app"), m->sourceApp},
        {QStringLiteral("station_profile_id"), m->stationProfileId},
        {QStringLiteral("updated_at"), m->updatedAt},
    };
    return QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

namespace {
class ImportFingerprintReader {
public:
    explicit ImportFingerprintReader(const QSqlDatabase& db)
        : m_queries{QSqlQuery(db), QSqlQuery(db), QSqlQuery(db), QSqlQuery(db)}
    {
        const std::array<QString, 4> statements{
            QStringLiteral("SELECT * FROM qso WHERE id=?"),
            QStringLiteral("SELECT service,sent,sent_date,rcvd,rcvd_date,remote_id,last_error,via FROM qsl_status WHERE qso_id=? ORDER BY service"),
            QStringLiteral("SELECT a.id,a.sha256,a.filename,a.mime,a.size,a.created_at FROM qsl_attachment_qso x "
                           "JOIN qsl_attachment a ON a.id=x.attachment_id WHERE x.qso_id=? ORDER BY a.id"),
            QStringLiteral("SELECT id,field,previous_value,value,source,kind,acquired_at,valid_from,valid_to FROM qso_enrichment WHERE qso_id=? ORDER BY id")
        };
        for (size_t i = 0; i < statements.size(); ++i)
            if (!m_queries[i].prepare(statements[i])) m_ready = false;
    }

    QString read(qint64 id)
    {
        if (!m_ready) return {};
        QJsonArray parts;
        for (size_t index = 0; index < m_queries.size(); ++index) {
            QSqlQuery& q = m_queries[index];
            q.bindValue(0, id);
            if (!q.exec()) return {};
            QJsonArray rows;
            const int columns = q.record().count();
            while (q.next()) {
                QJsonArray row;
                for (int i = 0; i < columns; ++i) row.append(QJsonValue::fromVariant(q.value(i)));
                rows.append(row);
            }
            if (q.lastError().isValid()) { q.finish(); return {}; }
            q.finish();
            if (index == 0 && rows.size() != 1) return {};
            parts.append(rows);
        }
        return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(parts).toJson(QJsonDocument::Compact),
                                                            QCryptographicHash::Sha256).toHex());
    }
private:
    std::array<QSqlQuery, 4> m_queries;
    bool m_ready{true};
};
} // namespace

QString LogDatabase::mergeReviewFingerprint(qint64 id) const
{
    if (!isOpen() || id<=0) return {};
    ImportFingerprintReader reader(connection());
    const QString base=reader.read(id); if (base.isEmpty()) return {};
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("SELECT o.id,o.qso_id,o.grid,o.vucc_grids,o.observed_at, l.linked_at, "
        "c.id,c.distance_seconds,c.station_call,c.source_qso_time,c.rxqsl,c.recorded_at "
        "FROM lotw_grid_observation o LEFT JOIN lotw_grid_observation_link l ON l.observation_id=o.id AND l.qso_id=? "
        "LEFT JOIN lotw_grid_match_context c ON c.observation_id=o.id "
        "WHERE o.qso_id=? OR l.qso_id IS NOT NULL ORDER BY o.id,c.id"));
    q.addBindValue(id); q.addBindValue(id); if (!q.exec()) return {};
    QByteArray bytes; QDataStream stream(&bytes,QIODevice::WriteOnly); stream.setVersion(QDataStream::Qt_6_0); stream << base;
    while (q.next()) for (int i=0;i<12;++i) stream << q.value(i);
    if (q.lastError().isValid() || stream.status()!=QDataStream::Ok) return {};
    return QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
}

/* Fingerprints retain the schema-13 JSON representation; only SQL statements
 * are reused. Older stored hashes therefore remain valid. */

InsertResult LogDatabase::resolveAmbiguousExtra(qint64 id,const QString& expectedUuid,int expectedRevision,
                                                const QString& expectedRaw,const QMap<QString,QString>& chosenKeys)
{
    InsertResult result; result.id=id;
    if (!isOpen() || !fileIdentityMatchesOpen() || id<=0 || expectedUuid.isEmpty() || expectedRevision<1 || expectedRaw.isEmpty() || chosenKeys.isEmpty()) {
        result.message=QStringLiteral("Invalid reviewed QSO or selection"); return result;
    }
    QSqlDatabase db=connection(); QSqlQuery q(db);
    if (!q.exec(QStringLiteral("BEGIN IMMEDIATE"))) { result.message=q.lastError().text(); return result; }
    auto fail=[&](const QString& message) { db.rollback(); result.message=message; return result; };
    if (!fileIdentityMatchesOpen()) return fail(QStringLiteral("Log file changed; reopen it"));
    q.prepare(QStringLiteral("SELECT uuid,revision,adif_extra FROM qso WHERE id=? AND deleted=0")); q.addBindValue(id);
    if (!q.exec()) return fail(q.lastError().text());
    if (!q.next() || q.value(0).toString()!=expectedUuid || q.value(1).toInt()!=expectedRevision || q.value(2).toString()!=expectedRaw)
        return fail(QStringLiteral("QSO changed; review it again"));
    q.finish(); QJsonParseError parse; const auto doc=QJsonDocument::fromJson(expectedRaw.toUtf8(),&parse);
    if (parse.error!=QJsonParseError::NoError || !doc.isObject()) return fail(QStringLiteral("Invalid ADIF extra fields"));
    const QJsonObject original=doc.object(); QMap<QString,QStringList> groups;
    // Qt's object parser discards repeated identical JSON keys. Do not rewrite
    // an object unless every original string pair survived parsing.
    static const QRegularExpression pairPattern(QStringLiteral(R"re(\s*"(?:[^"\\]|\\.)*"\s*:\s*"(?:[^"\\]|\\.)*"\s*(?:,|(?=\})))re"));
    qsizetype pos=expectedRaw.indexOf(QLatin1Char('{'))+1; int pairCount=0;
    while (pos>0) {
        const auto match=pairPattern.match(expectedRaw,pos,QRegularExpression::NormalMatch,QRegularExpression::AnchorAtOffsetMatchOption);
        if (!match.hasMatch()) break;
        ++pairCount; pos=match.capturedEnd();
    }
    if (pairCount!=original.size()) return fail(QStringLiteral("ADIF extra contains repeated or unsupported raw fields"));
    for (auto it=original.constBegin();it!=original.constEnd();++it) {
        if (!it.value().isString()) return fail(QStringLiteral("Invalid ADIF extra field value"));
        groups[it.key().toUpper()].append(it.key());
    }
    QJsonObject resolved=original, choices;
    int conflicts=0;
    for (auto it=groups.cbegin();it!=groups.cend();++it) {
        if (it.value().size()<2) continue;
        ++conflicts; const QString chosen=chosenKeys.value(it.key());
        if (!it.value().contains(chosen)) return fail(QStringLiteral("Choose one original value for every conflicting field"));
        choices.insert(it.key(),chosen);
        for (const QString& key : it.value()) if (key!=chosen) resolved.remove(key);
    }
    if (!conflicts || conflicts!=chosenKeys.size()) return fail(QStringLiteral("Conflicting fields changed; review them again"));
    const QString updated=QString::fromUtf8(QJsonDocument(resolved).toJson(QJsonDocument::Compact));
    QSqlQuery journal(db); journal.prepare(QStringLiteral("INSERT INTO qso_extra_repair(qso_uuid,prior_revision,original_extra,resolved_extra,chosen_keys,recorded_at) VALUES(?,?,?,?,?,?)"));
    journal.addBindValue(expectedUuid); journal.addBindValue(expectedRevision); journal.addBindValue(expectedRaw); journal.addBindValue(updated);
    journal.addBindValue(QString::fromUtf8(QJsonDocument(choices).toJson(QJsonDocument::Compact))); journal.addBindValue(nowIso());
    if (!journal.exec()) return fail(journal.lastError().text());
    q.prepare(QStringLiteral("UPDATE qso SET adif_extra=?,revision=revision+1,updated_at=?,dirty=1 WHERE id=? AND uuid=? AND revision=? AND deleted=0 AND adif_extra=?"));
    q.addBindValue(updated); q.addBindValue(nowIso()); q.addBindValue(id); q.addBindValue(expectedUuid); q.addBindValue(expectedRevision); q.addBindValue(expectedRaw);
    if (!q.exec() || q.numRowsAffected()!=1) return fail(q.lastError().isValid()?q.lastError().text():QStringLiteral("QSO changed; review it again"));
    if (!fileIdentityMatchesOpen()) return fail(QStringLiteral("Log file changed; reopen it"));
    if (!db.commit()) return fail(db.lastError().text());
    result.status=InsertResult::Status::Inserted; return result;
}

InsertResult LogDatabase::updateQso(qint64 id, const AdifRecord& input, qint64 stationProfileId,
                                    const QString& reason)
{
    InsertResult result;
    result.id = id;
    const auto m = meta(id);
    if (!m) {
        result.message = QStringLiteral("QSO %1 not found").arg(id);
        return result;
    }
    // A savepoint protects the entire edit even within a caller's transaction.
    QSqlDatabase db = connection();
    QSqlQuery savepoint(db);
    if (!savepoint.exec(QStringLiteral("SAVEPOINT decolog_update_qso"))) {
        result.message = savepoint.lastError().text();
        m_lastError = result.message;
        return result;
    }
    const auto rollbackUpdate = [&] {
        QSqlQuery rollback(db);
        rollback.exec(QStringLiteral("ROLLBACK TO SAVEPOINT decolog_update_qso"));
        rollback.exec(QStringLiteral("RELEASE SAVEPOINT decolog_update_qso"));
    };

    // A consumed per-band grant binds the QSO to its session, band and
    // serial. Ordinary corrections stay available; changing that identity
    // requires an explicit reconciliation workflow.
    QSqlQuery bandGrant(db);
    if (!bandGrant.exec(QStringLiteral("UPDATE contest_serial_request SET state=state WHERE 0"))) {
        result.message=bandGrant.lastError().text(); rollbackUpdate(); return result;
    }
    bandGrant.prepare(QStringLiteral("SELECT r.scope,r.serial,a.activation_session,s.value FROM contest_serial_request r "
        "LEFT JOIN contest_serial_activation a ON a.scope=r.scope AND a.requester=r.requester AND a.request_id=r.request_id "
        "LEFT JOIN app_setting s ON s.key='contest.bandSerialEvent.' || a.activation_session "
        "WHERE r.use_id=? AND r.state='consumed' AND r.scope LIKE 'band-v1:%'"));
    bandGrant.addBindValue(m->uuid);
    if (!bandGrant.exec()) { result.message=bandGrant.lastError().text(); rollbackUpdate(); return result; }
    if (bandGrant.next()) {
        const QString scope=bandGrant.value(0).toString(), session=bandGrant.value(2).toString(), event=bandGrant.value(3).toString();
        const int serial=bandGrant.value(1).toInt();
        const auto previous=recordChecked(id,nullptr); bool serialOk=false;
        const int editedSerial=input.value(QStringLiteral("STX")).trimmed().toInt(&serialOk);
        const QString band=input.value(QStringLiteral("BAND")).trimmed().toLower();
        const QString frequency=input.value(QStringLiteral("FREQ")).trimmed(); bool frequencyOk=true;
        if (!frequency.isEmpty()) { bool ok=false; const double mhz=frequency.toDouble(&ok); frequencyOk=ok && std::isfinite(mhz) && mhz>0 && bands::fromMhz(mhz)==band; }
        if (!previous || session.isEmpty() || event.isEmpty() || bandGrant.next() || bandGrant.lastError().isValid() || scope!=contestSerialBandScope(event,band) ||
            input.value(QStringLiteral("APP_DECOLOG_ACTIVATION_UUID")).trimmed()!=session || !serialOk || editedSerial!=serial || !frequencyOk ||
            input.value(QStringLiteral("STX_STRING")).trimmed()!=previous->value(QStringLiteral("STX_STRING")).trimmed()) {
            result.message=QCoreApplication::translate("LogDatabase", "This QSO has a consumed band serial; reconcile it before changing its session, band or sent serial.");
            rollbackUpdate(); return result;
        }
    }
    else {
        if (bandGrant.lastError().isValid()) { result.message=bandGrant.lastError().text(); rollbackUpdate(); return result; }
        const auto previous=recordChecked(id,nullptr);
        if (previous) {
            const QString session=previous->value(QStringLiteral("APP_DECOLOG_ACTIVATION_UUID")).trimmed();
            if (!session.isEmpty()) {
                QSqlQuery bound(db); bound.prepare(QStringLiteral("SELECT 1 FROM app_setting WHERE key=?"));
                bound.addBindValue(QStringLiteral("contest.bandSerialEvent.")+session);
                if (!bound.exec()) { result.message=bound.lastError().text(); rollbackUpdate(); return result; }
                if (bound.next()) {
                    result.message=QCoreApplication::translate("LogDatabase","Contest serial history is incomplete; review this QSO before editing.");
                    rollbackUpdate(); return result;
                }
                if (bound.lastError().isValid()) { result.message=bound.lastError().text(); rollbackUpdate(); return result; }
            }
        }
    }
    bandGrant.finish();

    QString integrityError;
    if (!recordChecked(id,&integrityError)) {
        result.message=QStringLiteral("Cannot safely update QSO %1: %2").arg(id).arg(integrityError);
        rollbackUpdate(); m_lastError=result.message; return result;
    }

    AdifRecord edited=input;
    const QString trackerKey=QStringLiteral("APP_DECOLOG_TRACKER_SNAPSHOT_UTC");
    if ((reason==QLatin1String("edit") || reason==QLatin1String("bulk")) && !edited.value(trackerKey).isEmpty()) {
        const auto previous=record(id);
        if (!previous) {
            result.message=QStringLiteral("Cannot read QSO before tracker provenance update");
            rollbackUpdate(); return result;
        }
        if (edited.value(trackerKey)==previous->value(trackerKey)) {
            const auto changed=[&](const char* name, bool numeric) {
                const QString a=previous->value(QLatin1String(name)).trimmed();
                const QString b=edited.value(QLatin1String(name)).trimmed();
                if (numeric) { bool okA=false,okB=false; const double x=a.toDouble(&okA),y=b.toDouble(&okB);
                    if (okA && okB) return x!=y; }
                return a.compare(b,Qt::CaseInsensitive)!=0;
            };
            if (changed("FREQ",true) || changed("FREQ_RX",true) || changed("SAT_NAME",false) || changed("PROP_MODE",false))
                edited.remove(trackerKey);
        }
    }
    const auto p=prepare(edited,result);
    if (!p) { rollbackUpdate(); return result; }

    QString snapshotError;
    const QString snapshot = snapshotJson(id, &snapshotError);
    if (snapshot.isEmpty()) {
        result.message = snapshotError.isEmpty() ? QStringLiteral("cannot read QSO history snapshot") : snapshotError;
        rollbackUpdate();
        m_lastError = result.message;
        return result;
    }
    QSqlQuery h(db);
    h.prepare(QStringLiteral(
        "INSERT INTO qso_history (qso_uuid, revision, snapshot, reason, recorded_at) VALUES (?, ?, ?, ?, ?)"));
    h.addBindValue(m->uuid);
    h.addBindValue(m->revision);
    h.addBindValue(snapshot);
    h.addBindValue(reason);
    h.addBindValue(nowIso());
    if (!h.exec()) {
        result.message = h.lastError().text();
        rollbackUpdate();
        m_lastError = result.message;
        return result;
    }

    // Tutte le colonne ADIF: quelle che il record non ha piu' tornano NULL.
    QStringList sets{QStringLiteral("qso_datetime_on = ?"), QStringLiteral("qso_datetime_off = ?"),
                     QStringLiteral("adif_extra = ?"), QStringLiteral("revision = revision + 1"),
                     QStringLiteral("updated_at = ?"), QStringLiteral("dirty = 1")};
    QVariantList values{p->on, p->off.isEmpty() ? QVariant() : QVariant(p->off),
                        p->extraJson.isEmpty() ? QVariant() : QVariant(p->extraJson), nowIso()};
    for (const auto& c : kColumns) {
        const QLatin1String name(c.column);
        sets << name + QStringLiteral(" = ?");
        QVariant v;
        for (const auto& [column, value] : p->columns) {
            if (column == name) {
                v = value;
                break;
            }
        }
        values << v;
    }
    if (stationProfileId >= 0) {
        sets << QStringLiteral("station_profile_id = ?");
        values << (stationProfileId > 0 ? QVariant(stationProfileId) : QVariant());
    }

    QSqlQuery u(db);
    u.prepare(QStringLiteral("UPDATE qso SET %1 WHERE id = ?").arg(sets.join(QStringLiteral(", "))));
    for (const auto& v : values)
        u.addBindValue(v);
    u.addBindValue(id);
    if (!u.exec()) {
        result.message = u.lastError().text();
        rollbackUpdate();
        m_lastError = result.message;
        return result;
    }
    if (!writeQsl(id, p->qsl, true)) {
        result.message = QStringLiteral("cannot write QSL status");
        rollbackUpdate();
        m_lastError = result.message;
        return result;
    }
    if (!savepoint.exec(QStringLiteral("RELEASE SAVEPOINT decolog_update_qso"))) {
        result.message = savepoint.lastError().text();
        rollbackUpdate();
        m_lastError = result.message;
        return result;
    }
    result.status = InsertResult::Status::Inserted;
    return result;
}

QString LogDatabase::activationRunToken(const QString& uuid, bool includeHistory) const
{
    if (uuid.isEmpty()) return {};
    QSqlDatabase db=connection(); QSqlQuery scope(db);
    if (!scope.exec(QStringLiteral("SAVEPOINT activation_token"))) return {};
    struct Release { QSqlDatabase db; ~Release() { QSqlQuery q(db); q.exec(QStringLiteral("RELEASE SAVEPOINT activation_token")); } } release{db};
    QSqlQuery run(db); run.prepare(QStringLiteral("SELECT uuid,started_at,ended_at,initial_json,last_json FROM activation_run WHERE uuid=?")); run.addBindValue(uuid);
    if (!run.exec() || !run.next()) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    QJsonArray row; for (int i=0;i<5;++i) row.append(QJsonValue::fromVariant(run.value(i)));
    hash.addData(QJsonDocument(row).toJson(QJsonDocument::Compact));
    if (!includeHistory) return QString::fromLatin1(hash.result().toHex());
    QSqlQuery events(db); events.prepare(QStringLiteral("SELECT id,changed_at,event,state_json FROM activation_run_change WHERE session_uuid=? ORDER BY id")); events.addBindValue(uuid);
    if (!events.exec()) return {};
    while (events.next()) {
        QJsonArray event; for (int i=0;i<4;++i) event.append(QJsonValue::fromVariant(events.value(i)));
        const QByteArray encoded=QJsonDocument(event).toJson(QJsonDocument::Compact);
        hash.addData(QByteArray::number(encoded.size())); hash.addData(":"); hash.addData(encoded);
    }
    if (events.lastError().isValid()) return {};
    return QString::fromLatin1(hash.result().toHex());
}

InsertResult LogDatabase::updateQsoGuarded(qint64 id, AdifRecord record, qint64 stationProfileId,
                                          const QString& expectedUuid, int expectedRevision,
                                          const QSet<QString>& touchedFields, const QString& activationToken,
                                          const std::optional<AdifRecord>& expectedQsl)
{
    InsertResult result;
    result.id = id;
    QSqlDatabase db = connection();
    QSqlQuery transaction(db);
    if (!transaction.exec(QStringLiteral("BEGIN IMMEDIATE"))) {
        result.message = transaction.lastError().text();
        return result;
    }
    const auto currentMeta = meta(id);
    if (expectedUuid.isEmpty() || !currentMeta || currentMeta->deleted ||
        currentMeta->uuid != expectedUuid || currentMeta->revision != expectedRevision) {
        db.rollback();
        result.message = QStringLiteral("The QSO changed; reload and review before saving.");
        return result;
    }
    const auto current = this->record(id);
    if (!current) {
        db.rollback();
        result.message = QStringLiteral("The QSO changed; reload and review before saving.");
        return result;
    }
    if (expectedQsl) {
        QSet<QString> qslFields{QStringLiteral("QSL_SENT_VIA")};
        for (const auto& f : kQslFields)
            for (const char* name : {f.sent, f.sentDate, f.rcvd, f.rcvdDate})
                if (*name) qslFields.insert(QLatin1String(name));
        for (const QString& field : touchedFields) {
            if (qslFields.contains(field) && current->value(field) != expectedQsl->value(field)
                && current->value(field) != record.value(field)) {
                db.rollback();
                result.message = QStringLiteral("The QSL status changed; reload and review before saving.");
                return result;
            }
        }
    }
    const QString activationKey = QStringLiteral("APP_DECOLOG_ACTIVATION_UUID");
    const QString activationUuid = record.value(activationKey).trimmed();
    if (touchedFields.contains(activationKey) && !activationUuid.isEmpty()) {
        QSqlQuery run(db);
        run.prepare(QStringLiteral("SELECT 1 FROM activation_run WHERE uuid=?"));
        run.addBindValue(activationUuid);
        if (!run.exec() || !run.next()) {
            db.rollback();
            result.message = QStringLiteral("The selected activation session is unavailable; reload and review before saving.");
            return result;
        }
        if (!activationToken.isEmpty() && activationRunToken(activationUuid)!=activationToken) {
            db.rollback(); result.message=QStringLiteral("The selected activation session changed; reload and review before saving."); return result;
        }
    }
    mergeUneditedQslFields(record, *current, touchedFields);
    result = updateQso(id, record, stationProfileId);
    if (result.status != InsertResult::Status::Inserted) {
        db.rollback();
        return result;
    }
    if (!db.commit()) {
        result.status = InsertResult::Status::Error;
        result.message = db.lastError().text();
        db.rollback();
    }
    return result;
}

qint64 LogDatabase::archiveContestReport(const QByteArray& bytes, const QString& filename, QString* error,
                                         const QString& expectedIdentity)
{
    if (error) error->clear();
    const auto parsed = contestreport::parseCqWw(bytes);
    if (!parsed.error.isEmpty()) { if (error) *error=parsed.error; return 0; }
    QSqlDatabase db=connection(); QSqlQuery begin(db);
    if (!begin.exec(QStringLiteral("BEGIN IMMEDIATE"))) { if (error) *error=begin.lastError().text(); return 0; }
    const auto fail=[&](const QString& message) { db.rollback(); if (error) *error=message; return qint64(0); };
    if (!expectedIdentity.isEmpty() && identity()!=expectedIdentity)
        return fail(QStringLiteral("The reviewed log identity changed."));
    const QString hash=QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
    QSqlQuery existing(db); existing.prepare(QStringLiteral("SELECT id,original FROM contest_report_archive WHERE sha256=?"));
    existing.addBindValue(hash);
    if (!existing.exec()) return fail(existing.lastError().text());
    qint64 id=0;
    if (existing.next()) {
        if (existing.value(1).toByteArray()!=bytes) return fail(QStringLiteral("Report hash collision"));
        id=existing.value(0).toLongLong();
    } else {
        QSqlQuery insert(db);
        insert.prepare(QStringLiteral("INSERT INTO contest_report_archive(sha256,filename,contest,own_call,original,imported_at) VALUES(?,?,?,?,?,?)"));
        insert.addBindValue(hash); insert.addBindValue(QFileInfo(filename).fileName().left(255));
        insert.addBindValue(parsed.contest); insert.addBindValue(parsed.ownCall); insert.addBindValue(bytes); insert.addBindValue(nowIso());
        if (!insert.exec()) return fail(insert.lastError().text());
        id=insert.lastInsertId().toLongLong();
    }
    if (!db.commit()) return fail(db.lastError().text());
    return id;
}

QList<ArchivedContestReport> LogDatabase::contestReports(int limit) const
{
    QList<ArchivedContestReport> reports; QSqlQuery q(connection());
    q.prepare(QStringLiteral("SELECT id,sha256,filename,contest,own_call,imported_at FROM contest_report_archive ORDER BY id DESC LIMIT ?"));
    q.addBindValue(qBound(1,limit,500));
    if (q.exec()) while (q.next()) reports.append({q.value(0).toLongLong(),q.value(1).toString(),q.value(2).toString(),
                                                   q.value(3).toString(),q.value(4).toString(),q.value(5).toString()});
    return reports;
}

QByteArray LogDatabase::contestReportBytes(qint64 id) const
{
    QSqlQuery q(connection()); q.prepare(QStringLiteral("SELECT original FROM contest_report_archive WHERE id=?"));
    q.addBindValue(id); return q.exec() && q.next() ? q.value(0).toByteArray() : QByteArray();
}

std::optional<int> LogDatabase::contestSerialHighWater(const QString& scope, QString* error) const
{
    if (error) error->clear();
    if (!isOpen() || scope.trimmed().isEmpty() || scope.size()>256) {
        if (error) *error=QStringLiteral("Invalid serial reservation scope or log");
        return std::nullopt;
    }
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("SELECT COALESCE(MAX(serial),0) FROM contest_serial_reservation WHERE scope=?"));
    q.addBindValue(scope);
    if (!q.exec() || !q.next()) {
        if (error) *error=q.lastError().text().isEmpty() ? QStringLiteral("Cannot read serial reservations") : q.lastError().text();
        return std::nullopt;
    }
    bool ok=false; const qint64 high=q.value(0).toLongLong(&ok);
    if (!ok || high<0 || high>std::numeric_limits<int>::max()) {
        if (error) *error=QStringLiteral("Invalid serial reservation high-water mark");
        return std::nullopt;
    }
    return int(high);
}

ContestSerialReservation LogDatabase::reserveContestSerial(const QString& scope, const QString& requester,
                                                              const QString& requestId, int minimum)
{
    ContestSerialReservation result;
    if (scope.trimmed().isEmpty() || requester.trimmed().isEmpty() || requestId.trimmed().isEmpty() ||
        scope.size() > 256 || requester.size() > 256 || requestId.size() > 256 || minimum < 1) {
        result.error = QStringLiteral("Invalid serial reservation request");
        return result;
    }
    QSqlDatabase db = connection();
    QSqlQuery begin(db);
    if (!begin.exec(QStringLiteral("BEGIN IMMEDIATE"))) {
        result.error = begin.lastError().text();
        return result;
    }
    auto fail = [&](const QString& error) {
        db.rollback();
        result.error = error;
        return result;
    };
    QSqlQuery existing(db);
    existing.prepare(QStringLiteral("SELECT minimum,serial FROM contest_serial_reservation "
                                    "WHERE scope=? AND requester=? AND request_id=?"));
    existing.addBindValue(scope); existing.addBindValue(requester); existing.addBindValue(requestId);
    if (!existing.exec()) return fail(existing.lastError().text());
    if (existing.next()) {
        if (existing.value(0).toInt() != minimum)
            return fail(QStringLiteral("Serial request identity reused with different parameters"));
        result.serial = existing.value(1).toInt();
        result.replayed = true;
    } else {
        QSqlQuery highest(db);
        highest.prepare(QStringLiteral("SELECT COALESCE(MAX(serial),0) FROM contest_serial_reservation WHERE scope=?"));
        highest.addBindValue(scope);
        if (!highest.exec() || !highest.next()) return fail(highest.lastError().text());
        const qint64 previous = highest.value(0).toLongLong();
        if (previous >= std::numeric_limits<int>::max())
            return fail(QStringLiteral("Serial number range exhausted"));
        const qint64 next = qMax(qint64(minimum), previous + 1);
        if (next > std::numeric_limits<int>::max())
            return fail(QStringLiteral("Serial number range exhausted"));
        QSqlQuery insert(db);
        insert.prepare(QStringLiteral("INSERT INTO contest_serial_reservation "
                                      "(scope,requester,request_id,minimum,serial,created_at) VALUES (?,?,?,?,?,?)"));
        insert.addBindValue(scope); insert.addBindValue(requester); insert.addBindValue(requestId);
        insert.addBindValue(minimum); insert.addBindValue(next); insert.addBindValue(nowIso());
        if (!insert.exec()) return fail(insert.lastError().text());
        result.serial = int(next);
    }
    if (!db.commit()) return fail(db.lastError().text());
    result.ok = true;
    return result;
}

namespace {
bool validSerialKey(const QString& s) { return !s.trimmed().isEmpty() && s.size()<=256; }
ContestSerialRequest serialRequestRow(QSqlQuery& q)
{
    ContestSerialRequest r; r.ok=true; r.scope=q.value(0).toString(); r.requester=q.value(1).toString();
    r.requestId=q.value(2).toString(); r.authority=q.value(3).toString(); r.minimum=q.value(4).toInt();
    r.serial=q.value(5).toInt(); r.state=q.value(6).toString(); r.useId=q.value(7).toString(); return r;
}
constexpr auto serialRequestColumns="scope,requester,request_id,authority,minimum,serial,state,use_id";
}

ContestSerialRequest LogDatabase::activeContestSerialRequest(const QString& scope,const QString& requester) const
{
    ContestSerialRequest result;
    if (!validSerialKey(scope) || !validSerialKey(requester)) { result.error=QStringLiteral("Invalid serial request scope or requester"); return result; }
    QSqlQuery q(connection()); q.prepare(QStringLiteral("SELECT ")+QLatin1String(serialRequestColumns)+
        QStringLiteral(" FROM contest_serial_request WHERE scope=? AND requester=? AND state IN ('pending','granted')"));
    q.addBindValue(scope); q.addBindValue(requester);
    if (!q.exec()) result.error=q.lastError().text();
    else if (!q.next()) result.error=q.lastError().isValid()?q.lastError().text():QStringLiteral("No active serial request");
    else {
        result=serialRequestRow(q); q.finish();
        q.prepare(QStringLiteral("SELECT reason FROM contest_serial_block WHERE scope=? AND requester=? AND request_id=?"));
        q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(result.requestId);
        if (!q.exec()) { result.ok=false; result.error=q.lastError().text(); }
        else { result.blocked=q.next(); if (result.blocked) result.blockReason=q.value(0).toString(); else if (q.lastError().isValid()) { result.ok=false; result.error=q.lastError().text(); } }
    }
    return result;
}

ContestSerialRequest LogDatabase::contestSerialRequest(const QString& scope,const QString& requester,const QString& requestId) const
{
    ContestSerialRequest result;
    if (!validSerialKey(scope) || !validSerialKey(requester) || !validSerialKey(requestId)) { result.error=QStringLiteral("Invalid serial request identity"); return result; }
    QSqlQuery q(connection()); q.prepare(QStringLiteral("SELECT ")+QLatin1String(serialRequestColumns)+
        QStringLiteral(" FROM contest_serial_request WHERE scope=? AND requester=? AND request_id=?"));
    q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(requestId);
    if (!q.exec()) result.error=q.lastError().text();
    else if (!q.next()) result.error=q.lastError().isValid()?q.lastError().text():QStringLiteral("Unknown serial request");
    else result=serialRequestRow(q);
    return result;
}

QVariantMap LogDatabase::consumedBandSerialForQso(const QString& qsoUuid) const
{
    if (qsoUuid.isEmpty()) return {};
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("SELECT r.scope,r.serial,r.authority,a.activation_session,s.value FROM contest_serial_request r "
        "LEFT JOIN contest_serial_activation a ON a.scope=r.scope AND a.requester=r.requester AND a.request_id=r.request_id "
        "LEFT JOIN app_setting s ON s.key='contest.bandSerialEvent.' || a.activation_session "
        "WHERE r.use_id=? AND r.state='consumed' AND r.scope LIKE 'band-v1:%'"));
    q.addBindValue(qsoUuid);
    if (!q.exec()) return {{QStringLiteral("error"),q.lastError().text()}};
    if (!q.next()) {
        if (q.lastError().isValid()) return {{QStringLiteral("error"),q.lastError().text()}};
        q.finish(); q.prepare(QStringLiteral("SELECT 1 FROM qso JOIN app_setting s ON s.key='contest.bandSerialEvent.' || "
            "(CASE WHEN json_valid(qso.adif_extra) THEN json_extract(qso.adif_extra,'$.APP_DECOLOG_ACTIVATION_UUID') END) WHERE qso.uuid=? LIMIT 1"));
        q.addBindValue(qsoUuid); if (!q.exec()) return {{QStringLiteral("error"),q.lastError().text()}};
        if (q.next()) return {{QStringLiteral("error"),QCoreApplication::translate("LogDatabase","Contest serial history is incomplete; review this QSO before editing.")}};
        return q.lastError().isValid() ? QVariantMap{{QStringLiteral("error"),q.lastError().text()}} : QVariantMap{};
    }
    const QString scope=q.value(0).toString(),event=q.value(4).toString();
    const QString prefix=QStringLiteral("band-v1:")+event+QLatin1Char(':');
    const QString band=scope.startsWith(prefix) ? scope.mid(prefix.size()) : QString();
    QVariantMap result{{QStringLiteral("event"),event},{QStringLiteral("band"),band},{QStringLiteral("serial"),q.value(1).toInt()},
                       {QStringLiteral("authority"),q.value(2).toString()},{QStringLiteral("session"),q.value(3).toString()}};
    if (q.value(3).toString().isEmpty() || contestSerialBandScope(event,band)!=scope || q.next() || q.lastError().isValid())
        return {{QStringLiteral("error"),QStringLiteral("Cannot identify a unique band serial grant")}};
    return result;
}

QVariantMap LogDatabase::reviewMissingConsumedBandAssociation(qint64 qsoId) const
{
    const auto fail=[](const QString& message) { return QVariantMap{{QStringLiteral("error"),message}}; };
    if (!isOpen() || !fileIdentityMatchesOpen() || qsoId<=0) return fail(QStringLiteral("Log or QSO unavailable"));
    QSqlDatabase db=connection(); QSqlQuery tx(db);
    if (!tx.exec(QStringLiteral("SAVEPOINT band_repair_review"))) return fail(tx.lastError().text());
    const auto done=[&](QVariantMap value) { QSqlQuery release(db); if (!release.exec(QStringLiteral("RELEASE SAVEPOINT band_repair_review"))) return fail(release.lastError().text()); return value; };
    QString error; const auto current=meta(qsoId); const auto record=recordChecked(qsoId,&error);
    if (!current || current->deleted || !record) return done(fail(error.isEmpty()?QStringLiteral("QSO unavailable"):error));
    const QString session=record->value(QStringLiteral("APP_DECOLOG_ACTIVATION_UUID")).trimmed();
    if (session.isEmpty()) return done({});
    QSqlQuery q(db); q.prepare(QStringLiteral("SELECT r.scope,r.requester,r.request_id,r.authority,r.serial,s.value FROM contest_serial_request r "
        "LEFT JOIN contest_serial_activation a ON a.scope=r.scope AND a.requester=r.requester AND a.request_id=r.request_id "
        "JOIN app_setting s ON s.key='contest.bandSerialEvent.' || ? WHERE r.use_id=? AND r.state='consumed' "
        "AND r.scope LIKE 'band-v1:%' AND a.scope IS NULL LIMIT 2"));
    q.addBindValue(session); q.addBindValue(current->uuid); if (!q.exec()) return done(fail(q.lastError().text()));
    if (!q.next()) return done(q.lastError().isValid()?fail(q.lastError().text()):QVariantMap{});
    const QString scope=q.value(0).toString(),requester=q.value(1).toString(),requestId=q.value(2).toString(),authority=q.value(3).toString(),event=q.value(5).toString();
    const int serial=q.value(4).toInt();
    if (q.next() || q.lastError().isValid()) return done(fail(QStringLiteral("Multiple or unreadable serial repair candidates")));
    const QString band=record->value(QStringLiteral("BAND")).trimmed().toLower(); bool valid=false;
    const int recorded=record->value(QStringLiteral("STX")).trimmed().toInt(&valid);
    if (!valid || recorded!=serial || scope!=contestSerialBandScope(event,band)) return done(fail(QStringLiteral("QSO and serial candidate do not match")));
    return done({{QStringLiteral("id"),qsoId},{QStringLiteral("uuid"),current->uuid},{QStringLiteral("revision"),current->revision},
                 {QStringLiteral("scope"),scope},{QStringLiteral("requester"),requester},{QStringLiteral("requestId"),requestId},
                 {QStringLiteral("authority"),authority},{QStringLiteral("session"),session},{QStringLiteral("event"),event},
                 {QStringLiteral("band"),band},{QStringLiteral("serial"),serial},{QStringLiteral("call"),record->value(QStringLiteral("CALL"))}});
}

bool LogDatabase::repairConsumedBandAssociation(qint64 qsoId,const QString& expectedUuid,int expectedRevision,
                                                 const QString& scope,const QString& requester,const QString& requestId,
                                                 const QString& authority,const QString& session,QString* error)
{
    if (error) error->clear();
    if (!isOpen() || !fileIdentityMatchesOpen() || qsoId<=0 || expectedUuid.isEmpty() || expectedRevision<1 ||
        scope.isEmpty() || requester.isEmpty() || requestId.isEmpty() || authority.isEmpty() || session.isEmpty()) {
        if (error) *error=QStringLiteral("Invalid contest serial repair selection"); return false;
    }
    QSqlDatabase db=connection(); QSqlQuery q(db);
    if (!q.exec(QStringLiteral("BEGIN IMMEDIATE"))) { if (error) *error=q.lastError().text(); return false; }
    const auto fail=[&](const QString& message) { db.rollback(); if (error) *error=message; return false; };
    const auto current=meta(qsoId); QString detail; const auto record=recordChecked(qsoId,&detail);
    if (!current || current->deleted || current->uuid!=expectedUuid || current->revision!=expectedRevision || !record)
        return fail(detail.isEmpty()?QStringLiteral("QSO changed; review it again"):detail);
    if (record->value(QStringLiteral("APP_DECOLOG_ACTIVATION_UUID")).trimmed()!=session)
        return fail(QStringLiteral("QSO contest session differs"));
    q.prepare(QStringLiteral("SELECT r.serial,s.value,a.activation_session FROM contest_serial_request r "
        "LEFT JOIN contest_serial_activation a ON a.scope=r.scope AND a.requester=r.requester AND a.request_id=r.request_id "
        "JOIN app_setting s ON s.key='contest.bandSerialEvent.' || ? "
        "WHERE r.scope=? AND r.requester=? AND r.request_id=? AND r.authority=? AND r.state='consumed' AND r.use_id=? "
        "AND EXISTS(SELECT 1 FROM activation_run WHERE uuid=?)"));
    q.addBindValue(session); q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(requestId); q.addBindValue(authority); q.addBindValue(expectedUuid); q.addBindValue(session);
    if (!q.exec()) return fail(q.lastError().text());
    if (!q.next()) return fail(q.lastError().isValid()?q.lastError().text():QStringLiteral("Consumed request or session changed"));
    const int serial=q.value(0).toInt(); const QString event=q.value(1).toString(); const bool alreadyBound=!q.value(2).isNull(); q.finish();
    bool serialOk=false; const int recorded=record->value(QStringLiteral("STX")).trimmed().toInt(&serialOk);
    const QString band=record->value(QStringLiteral("BAND")).trimmed().toLower(),freq=record->value(QStringLiteral("FREQ")).trimmed();
    bool freqOk=true; if (!freq.isEmpty()) { bool ok=false; const double mhz=freq.toDouble(&ok); freqOk=ok && std::isfinite(mhz) && mhz>0 && bands::fromMhz(mhz)==band; }
    if (alreadyBound || serial<1 || !serialOk || recorded!=serial || !freqOk || scope!=contestSerialBandScope(event,band))
        return fail(QStringLiteral("QSO or consumed serial does not match the reviewed event"));
    QString usedError; const auto used=contestSerialUsedInSessionBand(session,serial,band,&usedError,qsoId,true);
    if (!used) return fail(usedError.isEmpty()?QStringLiteral("Cannot check existing contest serials"):usedError);
    if (*used) return fail(QStringLiteral("Contest serial is already used by another QSO"));
    q.prepare(QStringLiteral("SELECT count(*) FROM contest_serial_request WHERE scope=? AND serial=? AND state IN ('granted','consumed')")); q.addBindValue(scope); q.addBindValue(serial);
    if (!q.exec() || !q.next()) return fail(q.lastError().text());
    if (q.value(0).toInt()!=1) return fail(QStringLiteral("Serial number is ambiguous in this log")); q.finish();
    q.prepare(QStringLiteral("SELECT 1 FROM contest_serial_retired WHERE scope=? AND retired_serial=? LIMIT 1")); q.addBindValue(scope); q.addBindValue(serial);
    if (!q.exec()) return fail(q.lastError().text()); if (q.next()) return fail(QStringLiteral("Serial number was also retired"));
    if (q.lastError().isValid()) return fail(q.lastError().text()); q.finish();
    q.prepare(QStringLiteral("INSERT INTO contest_serial_activation(scope,requester,request_id,activation_session) VALUES(?,?,?,?)"));
    q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(requestId); q.addBindValue(session); if (!q.exec()) return fail(q.lastError().text());
    q.prepare(QStringLiteral("INSERT INTO contest_serial_repair(qso_uuid,qso_revision,scope,requester,request_id,authority,activation_session,serial,recorded_at) VALUES(?,?,?,?,?,?,?,?,?)"));
    q.addBindValue(expectedUuid); q.addBindValue(expectedRevision); q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(requestId); q.addBindValue(authority); q.addBindValue(session); q.addBindValue(serial); q.addBindValue(nowIso());
    if (!q.exec()) return fail(q.lastError().text());
    if (!fileIdentityMatchesOpen()) return fail(QStringLiteral("Log file changed; reopen it"));
    if (!db.commit()) return fail(db.lastError().text()); return true;
}

QString LogDatabase::contestSerialActivationSession(const QString& scope,const QString& requester,const QString& requestId,QString* error) const
{
    if (error) error->clear();
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("SELECT activation_session FROM contest_serial_activation WHERE scope=? AND requester=? AND request_id=?"));
    q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(requestId);
    if (!q.exec()) { if (error) *error=q.lastError().text(); return {}; }
    if (q.next()) return q.value(0).toString();
    if (q.lastError().isValid() && error) *error=q.lastError().text();
    return {};
}

bool LogDatabase::bindLegacyContestSerialRequest(const ContestSerialRequest& expected,const QString& activationSession,QString* error,const QString& expectedContestId)
{
    if (error) error->clear();
    if (!expected.ok || !validSerialKey(expected.scope) || !validSerialKey(expected.requester) ||
        !validSerialKey(expected.requestId) || !validSerialKey(expected.authority) || !validSerialKey(activationSession) ||
        (expected.state!=QLatin1String("pending") && expected.state!=QLatin1String("granted"))) {
        if (error) *error=QStringLiteral("Invalid serial request review"); return false;
    }
    QSqlDatabase db=connection(); QSqlQuery q(db);
    if (!q.exec(QStringLiteral("BEGIN IMMEDIATE"))) { if (error) *error=q.lastError().text(); return false; }
    q.prepare(QStringLiteral("SELECT 1 FROM app_setting WHERE key=?"));
    q.addBindValue(QStringLiteral("contest.bandSerialEvent.")+activationSession);
    if (!q.exec()) { if (error) *error=q.lastError().text(); db.rollback(); return false; }
    if (q.next()) { if (error) *error=QStringLiteral("This contest requires a band-scoped serial request"); db.rollback(); return false; }
    q.finish();
    if (!expectedContestId.isEmpty()) {
        q.prepare(QStringLiteral("SELECT last_json FROM activation_run WHERE uuid=? AND ended_at IS NULL")); q.addBindValue(activationSession);
        if (!q.exec() || !q.next()) { if (error) *error=QStringLiteral("Contest session changed or is unavailable"); db.rollback(); return false; }
        const QJsonDocument doc=QJsonDocument::fromJson(q.value(0).toString().toUtf8()); const QJsonObject state=doc.object(); q.finish();
        if (!doc.isObject() || !state.value(QStringLiteral("active")).toBool() ||
            state.value(QStringLiteral("kind")).toString()!=QLatin1String("contest") || !state.value(QStringLiteral("serialEnabled")).toBool() ||
            state.value(QStringLiteral("contestId")).toString().compare(expectedContestId,Qt::CaseInsensitive)!=0) {
            if (error) *error=QStringLiteral("Contest session changed"); db.rollback(); return false;
        }
    }
    q.prepare(QStringLiteral("INSERT INTO contest_serial_activation(scope,requester,request_id,activation_session) "
        "SELECT scope,requester,request_id,? FROM contest_serial_request "
        "WHERE scope=? AND requester=? AND request_id=? AND authority=? AND minimum=? AND state=? "
        "AND coalesce(serial,0)=? AND NOT EXISTS (SELECT 1 FROM contest_serial_activation a WHERE a.scope=contest_serial_request.scope AND a.requester=contest_serial_request.requester AND a.request_id=contest_serial_request.request_id)"));
    q.addBindValue(activationSession); q.addBindValue(expected.scope); q.addBindValue(expected.requester); q.addBindValue(expected.requestId);
    q.addBindValue(expected.authority); q.addBindValue(expected.minimum); q.addBindValue(expected.state); q.addBindValue(expected.serial);
    if (!q.exec() || q.numRowsAffected()!=1) {
        if (error) *error=q.lastError().isValid()?q.lastError().text():QStringLiteral("Serial request changed or is already bound");
        db.rollback(); return false;
    }
    if (!db.commit()) { if (error) *error=db.lastError().text(); db.rollback(); return false; }
    return true;
}

ContestSerialRequest LogDatabase::beginContestSerialRequest(const QString& scope,const QString& requester,const QString& requestId,
                                                             const QString& authority,int minimum,const QString& activationSession,const QString& expectedContestId,const QString& bandEventId)
{
    ContestSerialRequest result;
    if (!validSerialKey(scope) || !validSerialKey(requester) || !validSerialKey(requestId) || !validSerialKey(authority) || minimum<1 ||
        (!activationSession.isEmpty() && !validSerialKey(activationSession))) {
        result.error=QStringLiteral("Invalid serial request"); return result;
    }
    QSqlDatabase db=connection(); QSqlQuery q(db);
    if (!q.exec(QStringLiteral("BEGIN IMMEDIATE"))) { result.error=q.lastError().text(); return result; }
    const auto fail=[&](const QString& error) { db.rollback(); ContestSerialRequest r; r.error=error; return r; };
    q.prepare(QStringLiteral("SELECT 1 FROM contest_serial_retired WHERE scope=? AND requester=? AND request_id=?"));
    q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(requestId);
    if (!q.exec()) return fail(q.lastError().text());
    if (q.next()) return fail(QStringLiteral("Serial request was retired"));
    if (q.lastError().isValid()) return fail(q.lastError().text());
    q.finish();
    if (!expectedContestId.isEmpty()) {
        q.prepare(QStringLiteral("SELECT last_json FROM activation_run WHERE uuid=? AND ended_at IS NULL"));
        q.addBindValue(activationSession);
        if (!q.exec()) return fail(q.lastError().text());
        if (!q.next()) return fail(QStringLiteral("Contest session changed"));
        const QJsonDocument doc=QJsonDocument::fromJson(q.value(0).toString().toUtf8());
        const QJsonObject state=doc.object(); q.finish();
        if (!doc.isObject() || !state.value(QStringLiteral("active")).toBool() ||
            state.value(QStringLiteral("kind")).toString()!=QLatin1String("contest") ||
            !state.value(QStringLiteral("serialEnabled")).toBool() ||
            state.value(QStringLiteral("contestId")).toString().compare(expectedContestId,Qt::CaseInsensitive)!=0)
            return fail(QStringLiteral("Contest session changed"));
    }
    if (bandEventId.isEmpty() && !activationSession.isEmpty()) {
        q.prepare(QStringLiteral("SELECT 1 FROM app_setting WHERE key=?")); q.addBindValue(QStringLiteral("contest.bandSerialEvent.")+activationSession);
        if (!q.exec()) return fail(q.lastError().text());
        if (q.next()) return fail(QStringLiteral("Band serial event identity is required for this session"));
        q.finish();
    }
    if (!bandEventId.isEmpty()) {
        const QString contest=expectedContestId.trimmed().toUpper();
        if (activationSession.isEmpty() || (contest!=QLatin1String("CQ-WPX-CW") && contest!=QLatin1String("CQ-WPX-SSB") && contest!=QLatin1String("CQ-WPX-RTTY")))
            return fail(QStringLiteral("Band serial requests require an active CQ WPX contest"));
        const QString prefix=QStringLiteral("band-v1:")+bandEventId+QLatin1Char(':');
        const QString band=scope.startsWith(prefix) ? scope.mid(prefix.size()) : QString();
        if (contestSerialBandScope(bandEventId,band)!=scope) return fail(QStringLiteral("Band serial request scope is invalid"));
        const QString eventKey=QStringLiteral("contest.bandSerialEvent.")+activationSession;
        q.prepare(QStringLiteral("SELECT value FROM app_setting WHERE key=?")); q.addBindValue(eventKey);
        if (!q.exec()) return fail(q.lastError().text());
        const bool alreadyBound=q.next();
        if (!alreadyBound && q.lastError().isValid()) return fail(q.lastError().text());
        q.finish();
        if (!alreadyBound) {
            q.prepare(QStringLiteral("SELECT 1 FROM contest_serial_activation WHERE activation_session=? LIMIT 1")); q.addBindValue(activationSession);
            if (!q.exec()) return fail(q.lastError().text());
            if (q.next()) return fail(QStringLiteral("Existing serial requests require reconciliation before choosing a band event"));
            if (q.lastError().isValid()) return fail(q.lastError().text());
            q.finish();
            q.prepare(QStringLiteral("SELECT 1 FROM qso WHERE (CASE WHEN json_valid(adif_extra) THEN json_extract(adif_extra,'$.APP_DECOLOG_ACTIVATION_UUID') END)=? LIMIT 1")); q.addBindValue(activationSession);
            if (!q.exec()) return fail(q.lastError().text());
            if (q.next()) return fail(QStringLiteral("Existing contest QSOs require reconciliation before choosing a band event"));
            if (q.lastError().isValid()) return fail(q.lastError().text());
            q.finish();
        }
        q.prepare(QStringLiteral("INSERT OR IGNORE INTO app_setting(key,value) VALUES(?,?)")); q.addBindValue(eventKey); q.addBindValue(bandEventId);
        if (!q.exec()) return fail(q.lastError().text());
        q.prepare(QStringLiteral("SELECT value FROM app_setting WHERE key=?")); q.addBindValue(eventKey);
        if (!q.exec()) return fail(q.lastError().text());
        if (!q.next() || q.value(0).toString()!=bandEventId) return fail(QStringLiteral("Band serial event differs from the event already bound to this session"));
        q.finish();
    }
    q.prepare(QStringLiteral("SELECT ")+QLatin1String(serialRequestColumns)+QStringLiteral(" FROM contest_serial_request WHERE scope=? AND requester=? AND request_id=?"));
    q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(requestId);
    if (!q.exec()) return fail(q.lastError().text());
    if (q.next()) {
        result=serialRequestRow(q); q.finish();
        if (result.authority!=authority || result.minimum!=minimum) return fail(QStringLiteral("Serial request identity reused with different parameters"));
        QString error; const QString bound=contestSerialActivationSession(scope,requester,requestId,&error);
        if (!error.isEmpty()) return fail(error);
        if (bound!=activationSession) return fail(QStringLiteral("Serial request activation differs or is unbound"));
        result.replayed=true;
    } else {
        q.finish(); q.prepare(QStringLiteral("INSERT INTO contest_serial_request(scope,requester,request_id,authority,minimum,state,created_at,updated_at) VALUES(?,?,?,?,?,'pending',?,?)"));
        q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(requestId); q.addBindValue(authority); q.addBindValue(minimum);
        q.addBindValue(nowIso()); q.addBindValue(nowIso()); if (!q.exec()) return fail(q.lastError().text());
        if (!activationSession.isEmpty()) {
            q.finish(); q.prepare(QStringLiteral("INSERT INTO contest_serial_activation(scope,requester,request_id,activation_session) VALUES(?,?,?,?)"));
            q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(requestId); q.addBindValue(activationSession);
            if (!q.exec()) return fail(q.lastError().text());
        }
        result.ok=true; result.scope=scope; result.requester=requester; result.requestId=requestId; result.authority=authority; result.minimum=minimum; result.state=QStringLiteral("pending");
    }
    if (!db.commit()) return fail(db.lastError().text()); return result;
}

bool LogDatabase::retirePendingBandSerialRequest(const QString& session,const QString& scope,const QString& requester,
                                                 const QString& requestId,const QString& authority,QString* error)
{
    return retireReviewedBandSerialRequest(session,scope,requester,requestId,authority,QStringLiteral("pending"),0,error);
}

bool LogDatabase::retireReviewedBandSerialRequest(const QString& session,const QString& scope,const QString& requester,
                                                  const QString& requestId,const QString& authority,const QString& expectedState,
                                                  int expectedSerial,QString* error)
{
    if (error) error->clear();
    if (!isOpen() || !validSerialKey(session) || !validSerialKey(scope) || !validSerialKey(requester) ||
        !validSerialKey(requestId) || !validSerialKey(authority) ||
        !((expectedState==QLatin1String("pending") && expectedSerial==0) || (expectedState==QLatin1String("granted") && expectedSerial>0))) {
        if (error) *error=QStringLiteral("Invalid serial request identity"); return false;
    }
    QSqlDatabase db=connection(); QSqlQuery q(db);
    if (!q.exec(QStringLiteral("BEGIN IMMEDIATE"))) { if (error) *error=q.lastError().text(); return false; }
    const auto fail=[&](const QString& message) { db.rollback(); if (error) *error=message; return false; };
    q.prepare(QStringLiteral("SELECT r.minimum,s.value FROM contest_serial_request r JOIN contest_serial_activation a "
                             "ON a.scope=r.scope AND a.requester=r.requester AND a.request_id=r.request_id "
                             "JOIN app_setting s ON s.key='contest.bandSerialEvent.' || a.activation_session "
                             "WHERE r.scope=? AND r.requester=? AND r.request_id=? AND r.authority=? "
                             "AND r.state=? AND coalesce(r.serial,0)=? AND a.activation_session=?"));
    q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(requestId); q.addBindValue(authority); q.addBindValue(expectedState); q.addBindValue(expectedSerial); q.addBindValue(session);
    if (!q.exec()) return fail(q.lastError().text());
    if (!q.next()) return fail(q.lastError().isValid()?q.lastError().text():QStringLiteral("Pending band request changed or is unavailable"));
    const int minimum=q.value(0).toInt(); const QString event=q.value(1).toString(); q.finish();
    const QString prefix=QStringLiteral("band-v1:")+event+QLatin1Char(':');
    const QString band=scope.startsWith(prefix) ? scope.mid(prefix.size()) : QString();
    if (contestSerialBandScope(event,band)!=scope) return fail(QStringLiteral("Band request event does not match the session"));
    q.prepare(QStringLiteral("INSERT INTO contest_serial_retired(scope,requester,request_id,authority,minimum,activation_session,retired_at,retired_serial,original_state) VALUES(?,?,?,?,?,?,?,?,?)"));
    q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(requestId); q.addBindValue(authority); q.addBindValue(minimum); q.addBindValue(session); q.addBindValue(nowIso()); q.addBindValue(expectedSerial>0 ? QVariant(expectedSerial) : QVariant()); q.addBindValue(expectedState);
    if (!q.exec()) return fail(q.lastError().text());
    q.prepare(QStringLiteral("DELETE FROM contest_serial_block WHERE scope=? AND requester=? AND request_id=?"));
    q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(requestId); if (!q.exec()) return fail(q.lastError().text());
    q.prepare(QStringLiteral("DELETE FROM contest_serial_activation WHERE scope=? AND requester=? AND request_id=? AND activation_session=?"));
    q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(requestId); q.addBindValue(session);
    if (!q.exec() || q.numRowsAffected()!=1) return fail(QStringLiteral("Could not retire serial request association"));
    q.prepare(QStringLiteral("DELETE FROM contest_serial_request WHERE scope=? AND requester=? AND request_id=? AND authority=? AND state=? AND coalesce(serial,0)=?"));
    q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(requestId); q.addBindValue(authority); q.addBindValue(expectedState); q.addBindValue(expectedSerial);
    if (!q.exec() || q.numRowsAffected()!=1) return fail(QStringLiteral("Could not retire pending serial request"));
    if (!db.commit()) return fail(db.lastError().text());
    return true;
}

ContestSerialRequest LogDatabase::acceptContestSerialGrant(const QString& scope,const QString& requester,const QString& requestId,
                                                            const QString& authority,int serial)
{
    ContestSerialRequest result;
    if (!validSerialKey(scope) || !validSerialKey(requester) || !validSerialKey(requestId) || !validSerialKey(authority) || serial<1) {
        result.error=QStringLiteral("Invalid serial grant"); return result;
    }
    QSqlDatabase db=connection(); QSqlQuery q(db);
    if (!q.exec(QStringLiteral("BEGIN IMMEDIATE"))) { result.error=q.lastError().text(); return result; }
    const auto fail=[&](const QString& error) { db.rollback(); ContestSerialRequest r; r.error=error; return r; };
    q.prepare(QStringLiteral("SELECT ")+QLatin1String(serialRequestColumns)+QStringLiteral(" FROM contest_serial_request WHERE scope=? AND requester=? AND request_id=?"));
    q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(requestId);
    if (!q.exec()) return fail(q.lastError().text());
    if (!q.next()) return fail(QStringLiteral("Unknown serial request"));
    result=serialRequestRow(q); q.finish();
    if (result.authority!=authority || serial<result.minimum) return fail(QStringLiteral("Serial grant authority or minimum mismatch"));
    const auto block=[&](const QString& reason,const QString& message) {
        if (result.state!=QLatin1String("pending")) return fail(message);
        q.finish(); q.prepare(QStringLiteral("INSERT INTO contest_serial_block(scope,requester,request_id,serial,blocked_at,reason) VALUES(?,?,?,?,?,?) ON CONFLICT(scope,requester,request_id) DO UPDATE SET serial=excluded.serial,blocked_at=excluded.blocked_at,reason=excluded.reason"));
        q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(requestId); q.addBindValue(serial); q.addBindValue(nowIso()); q.addBindValue(reason);
        if (!q.exec()) return fail(q.lastError().text());
        if (!db.commit()) return fail(db.lastError().text());
        ContestSerialRequest rejected; rejected.error=message; return rejected;
    };
    const bool bandScope=scope.startsWith(QLatin1String("band-v1:"));
    if (bandScope) {
        q.prepare(QStringLiteral("SELECT 1 FROM contest_serial_request WHERE scope=? AND serial=? AND state IN ('granted','consumed') AND NOT (requester=? AND request_id=?) LIMIT 1"));
        q.addBindValue(scope); q.addBindValue(serial); q.addBindValue(requester); q.addBindValue(requestId);
        if (!q.exec()) return fail(q.lastError().text());
        if (q.next()) return block(QStringLiteral("assigned"),QStringLiteral("Serial grant conflicts with another request"));
        if (q.lastError().isValid()) return fail(q.lastError().text());
        q.finish();
    }
    q.prepare(bandScope ? QStringLiteral("SELECT 1 FROM contest_serial_retired WHERE scope=? AND retired_serial=? LIMIT 1")
                        : QStringLiteral("SELECT 1 FROM contest_serial_retired WHERE scope=? AND retired_serial=? AND authority=? LIMIT 1"));
    q.addBindValue(scope); q.addBindValue(serial); if (!bandScope) q.addBindValue(authority);
    if (!q.exec()) return fail(q.lastError().text());
    if (q.next()) return block(QStringLiteral("retired"),QStringLiteral("Serial grant was already retired"));
    if (q.lastError().isValid()) return fail(q.lastError().text());
    q.finish();
    if (result.state!=QLatin1String("pending")) {
        if (result.serial!=serial) return fail(QStringLiteral("Conflicting serial grant"));
        result.replayed=true;
    } else {
        q.prepare(QStringLiteral("UPDATE contest_serial_request SET serial=?,state='granted',updated_at=? WHERE scope=? AND requester=? AND request_id=? AND state='pending'"));
        q.addBindValue(serial); q.addBindValue(nowIso()); q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(requestId);
        if (!q.exec() || q.numRowsAffected()!=1) return fail(q.lastError().text().isEmpty()?QStringLiteral("Could not save serial grant"):q.lastError().text());
        result.serial=serial; result.state=QStringLiteral("granted");
    }
    q.prepare(QStringLiteral("DELETE FROM contest_serial_block WHERE scope=? AND requester=? AND request_id=?"));
    q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(requestId); if (!q.exec()) return fail(q.lastError().text());
    if (!db.commit()) return fail(db.lastError().text()); return result;
}

ContestSerialRequest LogDatabase::consumeContestSerialGrant(const QString& scope,const QString& requester,const QString& requestId,const QString& useId)
{
    ContestSerialRequest result;
    if (!validSerialKey(scope) || !validSerialKey(requester) || !validSerialKey(requestId) || !validSerialKey(useId)) {
        result.error=QStringLiteral("Invalid serial use identity"); return result;
    }
    QSqlDatabase db=connection(); QSqlQuery q(db);
    if (!q.exec(QStringLiteral("BEGIN IMMEDIATE"))) { result.error=q.lastError().text(); return result; }
    const auto fail=[&](const QString& error) { db.rollback(); ContestSerialRequest r; r.error=error; return r; };
    q.prepare(QStringLiteral("SELECT ")+QLatin1String(serialRequestColumns)+QStringLiteral(" FROM contest_serial_request WHERE scope=? AND requester=? AND request_id=?"));
    q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(requestId);
    if (!q.exec()) return fail(q.lastError().text());
    if (!q.next()) return fail(QStringLiteral("Unknown serial request"));
    result=serialRequestRow(q); q.finish();
    if (result.state==QLatin1String("pending")) return fail(QStringLiteral("Serial grant is not available"));
    if (result.state==QLatin1String("consumed")) {
        if (result.useId!=useId) return fail(QStringLiteral("Serial grant already bound to another use"));
        result.replayed=true;
    } else {
        q.prepare(QStringLiteral("UPDATE contest_serial_request SET state='consumed',use_id=?,updated_at=? WHERE scope=? AND requester=? AND request_id=? AND state='granted'"));
        q.addBindValue(useId); q.addBindValue(nowIso()); q.addBindValue(scope); q.addBindValue(requester); q.addBindValue(requestId);
        if (!q.exec() || q.numRowsAffected()!=1) return fail(q.lastError().text().isEmpty()?QStringLiteral("Could not consume serial grant"):q.lastError().text());
        result.state=QStringLiteral("consumed"); result.useId=useId;
    }
    if (!db.commit()) return fail(db.lastError().text()); return result;
}

bool LogDatabase::softDeleteQso(qint64 id)
{
    const auto m = meta(id);
    if (!m || m->deleted)
        return false;
    QSqlDatabase db = connection();
    QSqlQuery savepoint(db);
    if (!savepoint.exec(QStringLiteral("SAVEPOINT decolog_delete_qso"))) {
        m_lastError = savepoint.lastError().text();
        return false;
    }
    const auto rollbackDelete = [&] {
        QSqlQuery rollback(db);
        rollback.exec(QStringLiteral("ROLLBACK TO SAVEPOINT decolog_delete_qso"));
        rollback.exec(QStringLiteral("RELEASE SAVEPOINT decolog_delete_qso"));
    };
    QString snapshotError;
    const QString snapshot = snapshotJson(id, &snapshotError);
    if (snapshot.isEmpty()) {
        m_lastError = snapshotError.isEmpty() ? QStringLiteral("cannot read QSO history snapshot") : snapshotError;
        rollbackDelete();
        return false;
    }
    QSqlQuery h(db);
    h.prepare(QStringLiteral(
        "INSERT INTO qso_history (qso_uuid, revision, snapshot, reason, recorded_at) VALUES (?, ?, ?, 'delete', ?)"));
    h.addBindValue(m->uuid);
    h.addBindValue(m->revision);
    h.addBindValue(snapshot);
    h.addBindValue(nowIso());
    QSqlQuery u(db);
    u.prepare(QStringLiteral(
        "UPDATE qso SET deleted = 1, dirty = 1, revision = revision + 1, updated_at = ? WHERE id = ?"));
    u.addBindValue(nowIso());
    u.addBindValue(id);
    // Sui servizi che sanno cancellare, il QSO che hanno va tolto anche li':
    // resta in coda ("D") finche' non si riesce a dirglielo.
    QSqlQuery d(db);
    d.prepare(QStringLiteral("UPDATE qsl_status SET sent = 'D' WHERE qso_id = ? AND IFNULL(remote_id, '') <> '' "
                             "AND service IN ('%1')").arg(editableServices().join(QStringLiteral("','"))));
    d.addBindValue(id);
    if (!h.exec()) {
        m_lastError = h.lastError().text();
        rollbackDelete();
        return false;
    }
    if (!u.exec()) {
        m_lastError = u.lastError().text();
        rollbackDelete();
        return false;
    }
    if (!d.exec()) {
        m_lastError = d.lastError().text();
        rollbackDelete();
        return false;
    }
    if (!savepoint.exec(QStringLiteral("RELEASE SAVEPOINT decolog_delete_qso"))) {
        m_lastError = savepoint.lastError().text();
        rollbackDelete();
        return false;
    }
    return true;
}

namespace {
// The caller uses a worker-owned connection. Publish changed IDs only after
// their transaction has committed, so the UI never reports rolled-back work.
BulkEditResult runMutationBatches(LogDatabase& log, const QList<qint64>& ids,
                                 const std::function<int(qint64, QString&)>& mutate,
                                 const std::function<void(int, int)>& progress)
{
    BulkEditResult out;
    QSqlDatabase db = log.connection();
    constexpr int batchSize = 100;
    int done = 0;
    while (done < ids.size()) {
        const int end = qMin(int(ids.size()), done + batchSize);
        QSqlQuery begin(db);
        if (!begin.exec(QStringLiteral("BEGIN IMMEDIATE"))) {
            out.failed += int(ids.size()) - done;
            out.errors << begin.lastError().text();
            break;
        }
        QList<qint64> changed;
        bool batchFailed = false;
        QElapsedTimer held;
        held.start();
        while (done < end) {
            const qint64 id = ids.at(done++);
            QSqlQuery checkpoint(db);
            if (!checkpoint.exec(QStringLiteral("SAVEPOINT decolog_mutation_item"))) {
                if (out.errors.size() < 5) out.errors << checkpoint.lastError().text();
                ++out.failed;
                batchFailed = true;
                break;
            }
            QString error;
            const int result = mutate(id, error);
            if (result < 0 && !checkpoint.exec(QStringLiteral("ROLLBACK TO decolog_mutation_item"))) {
                if (out.errors.size() < 5) out.errors << checkpoint.lastError().text();
                ++out.failed;
                batchFailed = true;
                break;
            }
            if (!checkpoint.exec(QStringLiteral("RELEASE decolog_mutation_item"))) {
                if (out.errors.size() < 5) out.errors << checkpoint.lastError().text();
                ++out.failed;
                batchFailed = true;
                break;
            }
            if (result > 0) changed << id;
            else if (result == 0) ++out.unchanged;
            else {
                ++out.failed;
                if (out.errors.size() < 5) out.errors << error;
            }
            if (held.elapsed() >= 250) break;
        }
        if (batchFailed) {
            db.rollback();
            out.failed += int(changed.size()) + int(ids.size()) - done;
            break;
        }
        if (!db.commit()) {
            const QString error = db.lastError().text();
            db.rollback();
            out.failed += int(changed.size()) + int(ids.size()) - done;
            if (out.errors.size() < 5) out.errors << error;
            break;
        }
        out.changed += int(changed.size());
        out.changedIds += changed;
        if (progress) progress(done, int(ids.size()));
    }
    return out;
}
} // namespace

BulkEditResult LogDatabase::softDeleteBatch(const QList<qint64>& ids,
                                             const std::function<void(int, int)>& progress)
{
    QHash<qint64, QStringList> pending;
    BulkEditResult result = runMutationBatches(*this, ids, [this, &pending](qint64 id, QString& error) {
        const auto old = meta(id);
        if (!old || old->deleted) return 0;
        if (softDeleteQso(id)) {
            for (const QslState& state : qslStatus(id)) {
                if (editableServices().contains(state.service) && state.sent == QLatin1String("D")
                    && !state.remoteId.isEmpty())
                    pending[id] << state.service;
            }
            return 1;
        }
        error = QStringLiteral("QSO #%1: %2").arg(id).arg(connection().lastError().text());
        return -1;
    }, progress);
    for (qint64 id : std::as_const(result.changedIds)) {
        for (const QString& service : pending.value(id)) {
            if (!result.pendingServices.contains(service)) result.pendingServices << service;
        }
    }
    return result;
}

bool LogDatabase::recordEnrichment(const QList<EnrichmentEntry>& entries)
{
    if (entries.isEmpty())
        return true;
    QSqlDatabase db = connection();
    const bool ownTransaction = db.transaction();
    QSqlQuery q(db);
    q.prepare(QStringLiteral("INSERT INTO qso_enrichment "
                             "(qso_id, field, previous_value, value, source, kind, acquired_at, valid_from, valid_to) "
                             "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    for (const EnrichmentEntry& e : entries) {
        q.addBindValue(e.qsoId); q.addBindValue(e.field); q.addBindValue(e.previousValue);
        q.addBindValue(e.value); q.addBindValue(e.source); q.addBindValue(e.kind);
        q.addBindValue(e.acquiredAt); q.addBindValue(e.validFrom); q.addBindValue(e.validTo);
        if (!q.exec()) {
            m_lastError = q.lastError().text();
            if (ownTransaction) db.rollback();
            return false;
        }
        q.finish();
        q.prepare(QStringLiteral("INSERT INTO qso_enrichment "
                                 "(qso_id, field, previous_value, value, source, kind, acquired_at, valid_from, valid_to) "
                                 "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    }
    return !ownTransaction || db.commit();
}

bool LogDatabase::confirmInferredState(qint64 qsoId)
{
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("SELECT e.value FROM qso_enrichment e JOIN qso ON qso.id=e.qso_id "
        "WHERE e.qso_id=? AND e.field='STATE' AND e.kind='inferred' AND qso.deleted=0 "
        "AND e.id=(SELECT MAX(id) FROM qso_enrichment WHERE qso_id=e.qso_id AND field=e.field) "
        "AND UPPER(TRIM(qso.state))=UPPER(TRIM(e.value)) AND TRIM(e.value)<>''"));
    q.addBindValue(qsoId);
    if (!q.exec() || !q.next()) return false;
    const QString value = q.value(0).toString();
    return recordEnrichment({EnrichmentEntry{qsoId, QStringLiteral("STATE"), value, value,
        QStringLiteral("user"), QStringLiteral("confirmed"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs), {}, {}}});
}

QList<EnrichmentEntry> LogDatabase::enrichments(qint64 qsoId) const
{
    QList<EnrichmentEntry> out;
    readEnrichments(qsoId,&out);
    return out;
}

bool LogDatabase::readEnrichments(qint64 qsoId, QList<EnrichmentEntry>* rows, QString* error) const
{
    if (!rows) { if (error) *error=QStringLiteral("Missing enrichment output"); return false; }
    rows->clear();
    QSqlQuery q(connection());
    if (!q.prepare(QStringLiteral("SELECT qso_id, field, previous_value, value, source, kind, acquired_at, valid_from, valid_to "
                                  "FROM qso_enrichment WHERE qso_id = ? ORDER BY id"))) {
        if (error) *error=q.lastError().text(); return false;
    }
    q.addBindValue(qsoId);
    if (!q.exec()) { if (error) *error=q.lastError().text(); return false; }
    while (q.next()) {
        EnrichmentEntry e;
        e.qsoId = q.value(0).toLongLong(); e.field = q.value(1).toString();
        e.previousValue = q.value(2).toString(); e.value = q.value(3).toString();
        e.source = q.value(4).toString(); e.kind = q.value(5).toString();
        e.acquiredAt = q.value(6).toString(); e.validFrom = q.value(7).toString();
        e.validTo = q.value(8).toString(); rows->append(e);
    }
    if (q.lastError().isValid()) { rows->clear(); if (error) *error=q.lastError().text(); return false; }
    if (error) error->clear(); return true;
}

bool LogDatabase::undoEnrichment(qint64 qsoId, const QString& field)
{
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("SELECT previous_value FROM qso_enrichment WHERE qso_id = ? AND field = ? "
                             "ORDER BY id DESC LIMIT 1"));
    q.addBindValue(qsoId); q.addBindValue(field);
    if (!q.exec() || !q.next())
        return false;
    const auto current = record(qsoId);
    if (!current)
        return false;
    AdifRecord restored = *current;
    restored.set(field, q.value(0).toString());
    if (updateQso(qsoId, restored, -1, QStringLiteral("enrichment-undo")).status != InsertResult::Status::Inserted)
        return false;
    QSqlQuery remove(connection());
    remove.prepare(QStringLiteral("DELETE FROM qso_enrichment WHERE qso_id = ? AND field = ?"));
    remove.addBindValue(qsoId); remove.addBindValue(field);
    return remove.exec();
}

// Il campo della data che va con uno stato QSL ("LOTW_QSL_RCVD" →
// "LOTW_QSLRDATE"); vuoto se il campo non e' uno stato QSL.
void LogDatabase::mergeUneditedQslFields(AdifRecord& edited, const AdifRecord& current,
                                        const QSet<QString>& touched)
{
    auto merge = [&](const QString& field) {
        if (field.isEmpty() || touched.contains(field)) return;
        const QString value = current.value(field);
        if (value.isEmpty()) edited.remove(field);
        else edited.set(field, value);
    };
    for (const auto& f : kQslFields) {
        merge(QLatin1String(f.sent));
        merge(QLatin1String(f.sentDate));
        merge(QLatin1String(f.rcvd));
        merge(QLatin1String(f.rcvdDate));
    }
    merge(QStringLiteral("QSL_SENT_VIA"));
}

static QString qslDateFieldFor(const QString& status)
{
    for (const auto& f : kQslFields) {
        if (status == QLatin1String(f.sent))
            return QLatin1String(f.sentDate);
        if (*f.rcvd && status == QLatin1String(f.rcvd))
            return QLatin1String(f.rcvdDate);
    }
    return {};
}

static bool isQslDateField(const QString& name)
{
    for (const auto& f : kQslFields) {
        if (name == QLatin1String(f.sentDate) || (*f.rcvd && name == QLatin1String(f.rcvdDate)))
            return true;
    }
    return false;
}

BulkEditResult LogDatabase::bulkEdit(const QList<qint64>& ids, const QString& field, const QString& value,
                                     bool onlyEmpty, const std::function<void(int, int)>& progress,
                                     const QStringList& automaticServices)
{
    BulkEditResult out;
    const bool profile = field == QLatin1String("@profile");
    const QString name = field.trimmed().toUpper();
    const QString clean = value.trimmed();
    const QString dateField = qslDateFieldFor(name);
    const QString today = QDateTime::currentDateTimeUtc().date().toString(QStringLiteral("yyyyMMdd"));
    QSqlDatabase db = connection();
    if (ids.isEmpty()) return out;
    auto beginBatch = [&db](QString* message) {
        QSqlQuery start(db);
        if (start.exec(QStringLiteral("BEGIN IMMEDIATE"))) return true;
        if (message) *message = start.lastError().text();
        return false;
    };
    QString beginError;
    if (!beginBatch(&beginError)) {
        out.failed = int(ids.size());
        out.errors << beginError;
        return out;
    }
    QElapsedTimer held;
    held.start();
    QList<qint64> blockChanged;
    QSet<QString> blockPending, committedPending;
    const QSet<QString> automatic(automaticServices.cbegin(), automaticServices.cend());
    int done = 0;
    auto error = [&out](const QString& message) {
        if (out.errors.size() < 5) out.errors << message;
    };
    auto commitBlock = [&] {
        const bool committed = db.commit();
        if (committed) {
            out.changed += int(blockChanged.size());
            out.changedIds += blockChanged;
            committedPending.unite(blockPending);
        } else {
            const QString message = db.lastError().text();
            db.rollback();
            out.failed += int(blockChanged.size());
            error(message.isEmpty() ? QStringLiteral("Cannot commit bulk edit") : message);
        }
        blockChanged.clear();
        blockPending.clear();
        return committed;
    };
    // False means the savepoint or surrounding transaction is no longer
    // reliable; stop before another row can accidentally run in autocommit.
    auto editOne = [&](qint64 id) -> bool {
        auto r = record(id);
        const auto m = meta(id);
        if (!r || !m || m->deleted) {
            ++out.failed;
            return true;
        }
        if (profile) {
            const qint64 target = clean.toLongLong();
            if (m->stationProfileId == target || (onlyEmpty && m->stationProfileId > 0)) {
                ++out.unchanged;
                return true;
            }
        } else {
            const QString current = r->value(name);
            // Uno stato QSL a N e' vuoto: non e' ne' mandato ne' ricevuto.
            const bool empty = current.isEmpty() || (!dateField.isEmpty() && current == QLatin1String("N"));
            if (!onlyEmpty && name == QLatin1String("STATE") && !clean.isEmpty()
                && current.compare(clean, Qt::CaseInsensitive) == 0 && confirmInferredState(id)) {
                blockChanged << id;
                return true;
            }
            if ((onlyEmpty && !empty) || current.compare(clean, Qt::CaseInsensitive) == 0) {
                ++out.unchanged;
                return true;
            }
            r->set(name, clean);
            if (!dateField.isEmpty() && clean.compare(QLatin1String("Y"), Qt::CaseInsensitive) == 0
                && r->value(dateField).isEmpty())
                r->set(dateField, today);
        }
        QSqlQuery savepoint(db);
        if (!savepoint.exec(QStringLiteral("SAVEPOINT bulk_row"))) {
            ++out.failed;
            error(savepoint.lastError().text());
            return false;
        }
        const InsertResult res = updateQso(id, *r, profile ? clean.toLongLong() : -1, QStringLiteral("bulk"));
        const bool stateRecorded = res.status == InsertResult::Status::Inserted && (name != QLatin1String("STATE") || clean.isEmpty()
            || recordEnrichment({EnrichmentEntry{id, QStringLiteral("STATE"), {}, clean, QStringLiteral("user"),
                QStringLiteral("confirmed"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs), {}, {}}}));
        const bool remoteQueued = stateRecorded && queueRemoteEdit(id);
        if (!remoteQueued || !savepoint.exec(QStringLiteral("RELEASE SAVEPOINT bulk_row"))) {
            const QString message = res.status != InsertResult::Status::Inserted ? res.message
                                  : !remoteQueued ? m_lastError : savepoint.lastError().text();
            QSqlQuery rollback(db);
            const bool rolledBack = rollback.exec(QStringLiteral("ROLLBACK TO SAVEPOINT bulk_row"));
            const QString rollbackError = rolledBack ? QString() : rollback.lastError().text();
            const bool released = rolledBack && rollback.exec(QStringLiteral("RELEASE SAVEPOINT bulk_row"));
            ++out.failed;
            error(QStringLiteral("%1: %2").arg(r->value(QStringLiteral("CALL")), message));
            if (!released) {
                error(rolledBack ? rollback.lastError().text() : rollbackError);
                return false;
            }
            return true;
        }
        blockChanged << id;
        const QSet<QString> remaining = automatic - committedPending - blockPending;
        if (!remaining.isEmpty()) {
            QHash<QString, QString> status;
            for (const QslState& s : qslStatus(id)) status.insert(s.service, s.sent);
            for (const QString& service : remaining) {
                const QString flag = status.value(service);
                if (flag.isEmpty() || flag == QLatin1String("N") || flag == QLatin1String("R")
                    || flag == QLatin1String("Q") || flag == QLatin1String("D"))
                    blockPending.insert(service);
            }
        }
        return true;
    };
    for (const qint64 id : ids) {
        ++done;
        if (!editOne(id)) {
            db.rollback();
            out.failed += int(blockChanged.size()) + int(ids.size()) - done;
            blockChanged.clear();
            blockPending.clear();
            break;
        }
        // Keep write locks short even on a slow disk, including long runs of
        // unchanged or invalid records. Commit results only after success.
        if (done % 200 == 0 || held.elapsed() >= 250) {
            if (!commitBlock()) {
                out.failed += int(ids.size()) - done;
                break;
            }
            if (progress) progress(done, int(ids.size()));
            if (done < ids.size() && !beginBatch(&beginError)) {
                out.failed += int(ids.size()) - done;
                error(beginError);
                break;
            }
            held.restart();
        } else if (done == ids.size()) {
            commitBlock();
        }
    }
    out.pendingServices = committedPending.values();
    if (progress) progress(done, int(ids.size()));
    return out;
}

QList<QList<qint64>> LogDatabase::duplicateGroups(int windowSeconds, int limit, QString* error) const
{
    if (error) error->clear();
    QList<QList<qint64>> out;
    QSqlQuery q(connection());
    q.setForwardOnly(true);
    if (!q.exec(QStringLiteral("SELECT id, call, band, mode, submode, qso_datetime_on, IFNULL(station_profile_id, 0) "
                               "FROM qso NOT INDEXED WHERE deleted = 0 ORDER BY call, band, julianday(qso_datetime_on), id"))) {
        if (error) *error=q.lastError().text();
        return out;
    }
    // Per nominativo e banda, un gruppo che si forma per ogni gruppo di modo
    // e profilo: un FT8 e un CW nella stessa ora non sono doppioni.
    struct Forming {
        QList<qint64> ids;
        qint64 last{0};
    };
    QHash<QString, Forming> forming;
    QString current;
    auto flush = [&out](Forming& g) {
        if (g.ids.size() > 1)
            out << g.ids;
        g.ids.clear();
    };
    while (q.next() && (limit <= 0 || out.size() < limit)) {
        const QString call = q.value(1).toString();
        if (call.isEmpty())
            continue;
        const QString key = call + QLatin1Char('|') + q.value(2).toString();
        if (key != current) {
            for (Forming& g : forming)
                flush(g);
            forming.clear();
            current = key;
        }
        const QDateTime instant=parseIso(q.value(5).toString());
        if (!instant.isValid())
            continue;
        const qint64 when=instant.toMSecsSinceEpoch();
        Forming& g = forming[adif::modeGroup(q.value(3).toString(), q.value(4).toString()) + QLatin1Char('|')
                             + q.value(6).toString()];
        if (!g.ids.isEmpty() && when - g.last > qint64(windowSeconds)*1000)
            flush(g);
        g.ids << q.value(0).toLongLong();
        g.last = when;
    }
    if (q.lastError().isValid()) { if (error) *error=q.lastError().text(); return {}; }
    for (Forming& g : forming)
        flush(g);
    if (limit > 0 && out.size() > limit)
        out.resize(limit);
    return out;
}

InsertResult LogDatabase::mergeQsos(qint64 keep, const QList<qint64>& others)
{
    InsertResult result;
    result.id = keep;
    auto base = record(keep);
    const auto baseMeta = meta(keep);
    if (!base || !baseMeta || baseMeta->deleted) {
        result.message = QStringLiteral("QSO %1 not found").arg(keep);
        return result;
    }
    qint64 profile = -1;
    QList<qint64> merged;
    for (const qint64 id : others) {
        if (id == keep)
            continue;
        const auto other = record(id);
        const auto otherMeta = meta(id);
        if (!other || !otherMeta || otherMeta->deleted)
            continue;
        merged << id;
        for (const AdifField& f : other->fields()) {
            const QString dateField = qslDateFieldFor(f.name);
            if (!dateField.isEmpty()) {
                // Una conferma vince sempre; altrimenti si riempie solo il vuoto.
                const QString mine = base->value(f.name);
                if ((f.value == QLatin1String("Y") && mine != QLatin1String("Y")) || mine.isEmpty()) {
                    base->set(f.name, f.value);
                    base->set(dateField, other->value(dateField));
                }
                continue;
            }
            if (isQslDateField(f.name))
                continue;
            if (f.name == QLatin1String("APP_DECOLOG_TAGS")) {
                QStringList tags = base->value(f.name).split(QLatin1Char(','), Qt::SkipEmptyParts);
                for (QString& t : tags)
                    t = t.trimmed();
                for (const QString& t : f.value.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                    if (!tags.contains(t.trimmed(), Qt::CaseInsensitive))
                        tags << t.trimmed();
                }
                base->set(f.name, tags.join(QLatin1Char(',')));
                continue;
            }
            if (base->value(f.name).isEmpty())
                base->set(f.name, f.value);
        }
        if (baseMeta->stationProfileId <= 0 && otherMeta->stationProfileId > 0 && profile < 0)
            profile = otherMeta->stationProfileId;
    }
    if (merged.isEmpty()) {
        result.message = QStringLiteral("nothing to merge");
        return result;
    }

    QSqlDatabase db = connection();
    QSqlQuery transaction(db);
    if (!transaction.exec(QStringLiteral("SAVEPOINT decolog_merge_qsos"))) {
        result.message=transaction.lastError().text(); return result;
    }
    const auto rollback=[&] { QSqlQuery q(db); q.exec(QStringLiteral("ROLLBACK TO SAVEPOINT decolog_merge_qsos")); q.exec(QStringLiteral("RELEASE SAVEPOINT decolog_merge_qsos")); };
    result = updateQso(keep, *base, profile, QStringLiteral("merge"));
    if (result.status != InsertResult::Status::Inserted) {
        rollback();
        return result;
    }
    for (const qint64 id : std::as_const(merged)) {
        QSqlQuery link(db);
        link.prepare(QStringLiteral("INSERT INTO lotw_grid_observation_link(qso_id,observation_id,linked_at) "
            "SELECT ?,o.id,? FROM lotw_grid_observation o WHERE o.qso_id<>? AND (o.qso_id=? OR o.id IN "
            "(SELECT observation_id FROM lotw_grid_observation_link WHERE qso_id=?)) "
            "ON CONFLICT(qso_id,observation_id) DO NOTHING"));
        link.addBindValue(keep); link.addBindValue(nowIso()); link.addBindValue(keep); link.addBindValue(id); link.addBindValue(id);
        if (!link.exec()) { result.status=InsertResult::Status::Error; result.message=link.lastError().text(); rollback(); return result; }
        // Il riferimento remoto (il QSO che un servizio ha gia') passa a chi
        // resta, se lui non ne ha: altrimenti il servizio cancellerebbe l'unica
        // copia che ha.
        QSqlQuery move(db);
        move.prepare(QStringLiteral(
            "INSERT INTO qsl_status (qso_id, service, sent, rcvd, remote_id) "
            "SELECT ?, service, sent, 'N', remote_id FROM qsl_status WHERE qso_id = ? AND IFNULL(remote_id, '') <> '' "
            "ON CONFLICT(qso_id, service) DO UPDATE SET remote_id = excluded.remote_id, sent = excluded.sent "
            "WHERE IFNULL(qsl_status.remote_id, '') = ''"));
        move.addBindValue(keep);
        move.addBindValue(id);
        QSqlQuery clear(db);
        clear.prepare(QStringLiteral(
            "UPDATE qsl_status SET remote_id = NULL WHERE qso_id = ? AND remote_id IS NOT NULL AND remote_id = "
            "(SELECT k.remote_id FROM qsl_status k WHERE k.qso_id = ? AND k.service = qsl_status.service)"));
        clear.addBindValue(id);
        clear.addBindValue(keep);
        if (!move.exec() || !clear.exec() || !softDeleteQso(id)) {
            result.status = InsertResult::Status::Error;
            result.message = move.lastError().isValid() ? move.lastError().text() : clear.lastError().text();
            rollback();
            return result;
        }
    }
    if (!transaction.exec(QStringLiteral("RELEASE SAVEPOINT decolog_merge_qsos"))) {
        result.status = InsertResult::Status::Error;
        result.message = transaction.lastError().text(); rollback();
    }
    return result;
}

MergeBatchResult LogDatabase::mergeBatch(const QList<MergeGroup>& groups, const QStringList& automaticServices,
                                         const std::function<void(int, int)>& progress)
{
    struct CommittedGroup { qint64 keep; QList<qint64> removed; QStringList services; };
    QHash<qint64, CommittedGroup> prepared;
    QList<qint64> indices;
    for (qsizetype i = 0; i < groups.size(); ++i) indices << i + 1;
    const BulkEditResult mutations = runMutationBatches(*this, indices,
        [this, &groups, &automaticServices, &prepared](qint64 index, QString& error) {
            const MergeGroup& group = groups.at(index - 1);
            if (!group.expectedFingerprints.isEmpty()) {
                if (!fileIdentityMatchesOpen()) { error=QStringLiteral("Log file changed since review; search again"); return -1; }
                QSet<qint64> ids{group.keep}; for (const qint64 id:group.others) ids.insert(id);
                if (ids.contains(0) || ids.size()!=group.others.size()+1 || group.expectedFingerprints.size()!=ids.size()) {
                    error=QStringLiteral("Invalid reviewed merge group"); return -1;
                }
                for (const qint64 id:ids) {
                    const QString expected=group.expectedFingerprints.value(id);
                    const QString actual=mergeReviewFingerprint(id);
                    const auto current=meta(id);
                    if (expected.isEmpty() || actual.isEmpty() || actual!=expected || !current || current->deleted) {
                        error=QStringLiteral("QSO #%1 changed since review; search again").arg(id); return -1;
                    }
                }
            }
            QList<qint64> others;
            QSet<qint64> seen;
            for (const qint64 id : group.others) {
                if (id <= 0 || id == group.keep || seen.contains(id)) continue;
                seen.insert(id);
                const auto existing = meta(id);
                if (existing && !existing->deleted) others << id;
            }
            if (group.keep <= 0 || others.isEmpty()) return 0;
            const InsertResult merged = mergeQsos(group.keep, others);
            if (merged.status != InsertResult::Status::Inserted || !queueRemoteEdit(group.keep)) {
                error = QStringLiteral("QSO #%1: %2").arg(group.keep)
                            .arg(merged.message.isEmpty() ? lastError() : merged.message);
                return -1;
            }
            QStringList services;
            QHash<QString, QString> sent;
            for (const QslState& state : qslStatus(group.keep)) sent.insert(state.service, state.sent);
            for (const QString& service : automaticServices) {
                const QString status = sent.value(service);
                if ((status.isEmpty() || status == QLatin1String("N") || status == QLatin1String("R")
                     || status == QLatin1String("Q") || status == QLatin1String("D")) && !services.contains(service))
                    services << service;
            }
            for (const qint64 id : std::as_const(others)) {
                for (const QslState& state : qslStatus(id)) {
                    if (editableServices().contains(state.service) && state.sent == QLatin1String("D")
                        && !state.remoteId.isEmpty() && !services.contains(state.service))
                        services << state.service;
                }
            }
            prepared.insert(index, {group.keep, others, services});
            return 1;
        }, progress);
    MergeBatchResult result;
    result.failed = mutations.failed;
    result.errors = mutations.errors;
    for (const qint64 index : mutations.changedIds) {
        const CommittedGroup group = prepared.value(index);
        result.keptIds << group.keep;
        result.removedIds += group.removed;
        for (const QString& service : group.services) {
            if (!result.pendingServices.contains(service)) result.pendingServices << service;
        }
    }
    return result;
}

namespace {

// Dove sta ogni colonna in un "SELECT * FROM qso": si cerca una volta per
// query, non una per QSO — con un milione di QSO da esportare, cercare i
// nomi delle colonne a ogni riga costava piu' di tutto il resto.
struct RowLayout {
    int call{-1};
    int on{-1};
    int off{-1};
    int extra{-1};
    QList<int> columns;   // una per kColumns

    static RowLayout of(const QSqlRecord& rec)
    {
        RowLayout l;
        l.call = rec.indexOf(QStringLiteral("call"));
        l.on = rec.indexOf(QStringLiteral("qso_datetime_on"));
        l.off = rec.indexOf(QStringLiteral("qso_datetime_off"));
        l.extra = rec.indexOf(QStringLiteral("adif_extra"));
        for (const auto& c : kColumns)
            l.columns << rec.indexOf(QLatin1String(c.column));
        return l;
    }
};

// Le colonne di qsl_status nell'ordine di qslStatus() e delle query a blocchi.
QslState qslFromQuery(const QSqlQuery& q, int offset)
{
    QslState st;
    st.service = q.value(offset).toString();
    st.sent = q.value(offset + 1).toString();
    st.sentDate = q.value(offset + 2).toString();
    st.rcvd = q.value(offset + 3).toString();
    st.rcvdDate = q.value(offset + 4).toString();
    st.remoteId = q.value(offset + 5).toString();
    st.lastError = q.value(offset + 6).toString();
    st.via = q.value(offset + 7).toString();
    return st;
}

const char kQslColumns[] = "service, sent, sent_date, rcvd, rcvd_date, remote_id, last_error, via";

// Il QSO come record ADIF, dalla riga di un "SELECT * FROM qso" e dai suoi stati QSL.
AdifRecord adifFromRow(const QSqlQuery& q, const RowLayout& l, const QList<QslState>& qsl)
{
    AdifRecord r;
    r.set(QStringLiteral("CALL"), q.value(l.call).toString());
    addDateTime(r, q.value(l.on).toString(), "QSO_DATE", "TIME_ON");
    addDateTime(r, q.value(l.off).toString(), "QSO_DATE_OFF", "TIME_OFF");
    for (qsizetype i = 0; i < l.columns.size(); ++i) {
        const auto& c = kColumns[i];
        r.set(QLatin1String(c.adif), fromColumnValue(c, l.columns.at(i) >= 0 ? q.value(l.columns.at(i)) : QVariant()));
    }

    // QSL values in adif_extra can be explicit defaults from an earlier
    // import. The current structured QSL status must take precedence after an
    // upload or confirmation changes it.
    const QString extra = l.extra >= 0 ? q.value(l.extra).toString() : QString();
    if (!extra.isEmpty()) {
        const QJsonObject obj = QJsonDocument::fromJson(extra.toUtf8()).object();
        for (auto it = obj.begin(); it != obj.end(); ++it)
            r.set(it.key(), it.value().toString());
    }

    for (const QslState& st : qsl) {
        // Le cartacee portano anche la via: bureau, diretta o elettronica.
        if (st.service == QLatin1String("card") && !st.via.isEmpty())
            r.set(QStringLiteral("QSL_SENT_VIA"), st.via);
        for (const auto& f : kQslFields) {
            if (st.service != QLatin1String(f.service))
                continue;
            const QString sentField = QLatin1String(f.sent);
            if (st.sent != QLatin1String("N"))
                r.set(sentField, st.sent);
            else if (r.value(sentField).trimmed().toUpper() != QLatin1String("N"))
                r.remove(sentField);
            r.set(QLatin1String(f.sentDate), st.sentDate);
            if (*f.rcvd) {
                const QString receivedField = QLatin1String(f.rcvd);
                if (st.rcvd != QLatin1String("N"))
                    r.set(receivedField, st.rcvd);
                else if (r.value(receivedField).trimmed().toUpper() != QLatin1String("N"))
                    r.remove(receivedField);
                r.set(QLatin1String(f.rcvdDate), st.rcvdDate);
            }
        }
    }

    return r;
}

} // namespace

std::optional<AdifRecord> LogDatabase::record(qint64 id) const
{
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("SELECT * FROM qso WHERE id = ?"));
    q.addBindValue(id);
    if (!q.exec() || !q.next())
        return std::nullopt;
    return adifFromRow(q, RowLayout::of(q.record()), qslStatus(id));
}

namespace {
bool validateAdifExtra(const QSqlDatabase& db, const QString& raw, QString* error)
{
    if (raw.isEmpty()) return true;
    QJsonParseError parseError;
    const auto extra=QJsonDocument::fromJson(raw.toUtf8(),&parseError);
    if (parseError.error!=QJsonParseError::NoError || !extra.isObject()) {
        if (error) *error=QStringLiteral("Invalid ADIF extra fields"); return false;
    }
    QSqlQuery members(db); members.prepare(QStringLiteral("SELECT key,type FROM json_each(?)")); members.addBindValue(raw);
    if (!members.exec()) { if (error) *error=members.lastError().text(); return false; }
    QSet<QString> names;
    while (members.next()) {
        if (members.value(1).toString()!=QLatin1String("text")) { if (error) *error=QStringLiteral("Invalid ADIF extra field value"); return false; }
        const QString name=members.value(0).toString().toUpper();
        if (names.contains(name)) { if (error) *error=QStringLiteral("Ambiguous ADIF extra fields"); return false; }
        names.insert(name);
    }
    if (members.lastError().isValid()) { if (error) *error=members.lastError().text(); return false; }
    return true;
}
}

std::optional<AdifRecord> LogDatabase::recordChecked(qint64 id, QString* error) const
{
    if (error) error->clear();
    if (!isOpen()) { if (error) *error=QStringLiteral("database not open"); return std::nullopt; }
    QSqlQuery q(connection()); q.prepare(QStringLiteral("SELECT * FROM qso WHERE id = ?")); q.addBindValue(id);
    if (!q.exec()) { if (error) *error=q.lastError().text(); return std::nullopt; }
    if (!q.next()) { if (error) *error=QStringLiteral("QSO not found"); return std::nullopt; }
    const int extraColumn=q.record().indexOf(QStringLiteral("adif_extra"));
    if (extraColumn>=0 && !validateAdifExtra(connection(),q.value(extraColumn).toString(),error)) return std::nullopt;
    QSqlQuery s(connection()); s.prepare(QStringLiteral("SELECT %1 FROM qsl_status WHERE qso_id = ?").arg(QLatin1String(kQslColumns))); s.addBindValue(id);
    if (!s.exec()) { if (error) *error=s.lastError().text(); return std::nullopt; }
    QList<QslState> states;
    while (s.next()) states.append(qslFromQuery(s,0));
    if (s.lastError().isValid()) { if (error) *error=s.lastError().text(); return std::nullopt; }
    return adifFromRow(q,RowLayout::of(q.record()),states);
}

std::optional<QsoMeta> LogDatabase::meta(qint64 id) const
{
    QSqlQuery q(connection());
    q.prepare(QStringLiteral(
        "SELECT uuid, revision, source, source_app, created_at, updated_at, dirty, deleted, station_profile_id "
        "FROM qso WHERE id = ?"));
    q.addBindValue(id);
    if (!q.exec() || !q.next())
        return std::nullopt;
    QsoMeta m;
    m.uuid = q.value(0).toString();
    m.revision = q.value(1).toInt();
    m.source = q.value(2).toString();
    m.sourceApp = q.value(3).toString();
    m.createdAt = q.value(4).toString();
    m.updatedAt = q.value(5).toString();
    m.dirty = q.value(6).toBool();
    m.deleted = q.value(7).toBool();
    m.stationProfileId = q.value(8).toLongLong();
    return m;
}

QList<QslState> LogDatabase::qslStatus(qint64 id) const
{
    QList<QslState> out;
    readQslStatus(id,&out);
    return out;
}

bool LogDatabase::readQslStatus(qint64 id, QList<QslState>* rows, QString* error) const
{
    if (!rows) { if (error) *error=QStringLiteral("Missing QSL status output"); return false; }
    rows->clear();
    QSqlQuery q(connection());
    if (!q.prepare(QStringLiteral("SELECT %1 FROM qsl_status WHERE qso_id = ?").arg(QLatin1String(kQslColumns)))) {
        if (error) *error=q.lastError().text(); return false;
    }
    q.addBindValue(id);
    if (!q.exec()) { if (error) *error=q.lastError().text(); return false; }
    while (q.next())
        rows->append(qslFromQuery(q, 0));
    if (q.lastError().isValid()) { rows->clear(); if (error) *error=q.lastError().text(); return false; }
    if (error) error->clear(); return true;
}

QList<HistoryEntry> LogDatabase::history(qint64 id) const
{
    QList<HistoryEntry> out;
    const auto m = meta(id);
    if (!m)
        return out;
    QSqlQuery q(connection());
    q.prepare(QStringLiteral(
        "SELECT id, revision, reason, recorded_at, snapshot FROM qso_history WHERE qso_uuid = ? "
        "ORDER BY revision DESC, id DESC"));
    q.addBindValue(m->uuid);
    if (!q.exec())
        return out;
    while (q.next()) {
        HistoryEntry e;
        e.id = q.value(0).toLongLong();
        e.revision = q.value(1).toInt();
        e.reason = q.value(2).toString();
        e.recordedAt = parseIso(q.value(3).toString());
        e.record = recordFromSnapshot(q.value(4).toString());
        out << e;
    }
    return out;
}

InsertResult LogDatabase::restoreRevision(qint64 id, qint64 historyId)
{
    for (const HistoryEntry& e : history(id)) {
        if (e.id != historyId) continue;
        QSqlQuery transaction(connection());
        InsertResult result;
        if (!transaction.exec(QStringLiteral("SAVEPOINT decolog_restore_revision"))) {
            result.message = transaction.lastError().text(); return result;
        }
        const auto rollback = [&] {
            QSqlQuery q(connection()); q.exec(QStringLiteral("ROLLBACK TO SAVEPOINT decolog_restore_revision"));
            q.exec(QStringLiteral("RELEASE SAVEPOINT decolog_restore_revision"));
        };
        result = updateQso(id, e.record, -1, QStringLiteral("edit"));
        if (result.status != InsertResult::Status::Inserted) { rollback(); return result; }
        QSqlQuery restore(connection());
        restore.prepare(QStringLiteral("UPDATE qso SET deleted = 0 WHERE id = ?")); restore.addBindValue(id);
        if (!restore.exec() || restore.numRowsAffected() != 1) {
            result.status = InsertResult::Status::Error;
            result.message = restore.lastError().text(); rollback(); return result;
        }
        if (!transaction.exec(QStringLiteral("RELEASE SAVEPOINT decolog_restore_revision"))) {
            result.status = InsertResult::Status::Error;
            result.message = transaction.lastError().text(); rollback();
        }
        return result;
    }
    InsertResult r;
    r.message = QStringLiteral("revision not found");
    return r;
}

QVariantMap LogDatabase::lotwGridObservationPage(qint64 qsoId, const QString& uuid, int revision, qint64 beforeId) const
{
    const auto fail=[](const QString& message) { return QVariantMap{{QStringLiteral("error"),message},{QStringLiteral("rows"),QVariantList{}}}; };
    if (!isOpen() || qsoId<=0 || uuid.isEmpty() || revision<=0 || beforeId<0) return fail(QStringLiteral("Invalid observation history request"));
    QSqlDatabase db=connection(); QSqlQuery transaction(db);
    if (!transaction.exec(QStringLiteral("SAVEPOINT decolog_lotw_history"))) return fail(transaction.lastError().text());
    const auto rollback=[&] { QSqlQuery q(db); q.exec(QStringLiteral("ROLLBACK TO SAVEPOINT decolog_lotw_history")); q.exec(QStringLiteral("RELEASE SAVEPOINT decolog_lotw_history")); };
    const auto current=meta(qsoId);
    if (!current || current->deleted || current->uuid!=uuid || current->revision!=revision) {
        rollback(); return fail(QStringLiteral("QSO changed; refresh the preview"));
    }
    QSqlQuery q(db); q.prepare(QStringLiteral("SELECT o.id,o.grid,o.vucc_grids,o.observed_at, "
        "(SELECT COUNT(*) FROM lotw_grid_match_context c WHERE c.observation_id=o.id), "
        "(SELECT distance_seconds FROM lotw_grid_match_context c WHERE c.observation_id=o.id ORDER BY id DESC LIMIT 1), "
        "(SELECT station_call FROM lotw_grid_match_context c WHERE c.observation_id=o.id ORDER BY id DESC LIMIT 1), "
        "(SELECT rxqsl FROM lotw_grid_match_context c WHERE c.observation_id=o.id ORDER BY id DESC LIMIT 1),o.qso_id "
        "FROM lotw_grid_observation o WHERE o.id IN (SELECT id FROM lotw_grid_observation WHERE qso_id=? "
        "UNION SELECT observation_id FROM lotw_grid_observation_link WHERE qso_id=?) AND o.id<? ORDER BY o.id DESC LIMIT 51"));
    q.addBindValue(qsoId); q.addBindValue(qsoId); q.addBindValue(beforeId>0 ? beforeId : std::numeric_limits<qint64>::max());
    if (!q.exec()) { const QString error=q.lastError().text(); rollback(); return fail(error); }
    QVariantList rows; qint64 last=0; bool more=false;
    while (q.next()) {
        if (rows.size()==50) { more=true; break; }
        last=q.value(0).toLongLong(); rows << QVariantMap{{QStringLiteral("id"),QString::number(last)},
            {QStringLiteral("grid"),q.value(1)}, {QStringLiteral("vuccGrids"),q.value(2)}, {QStringLiteral("observedAt"),q.value(3)},
            {QStringLiteral("contextCount"),q.value(4)}, {QStringLiteral("distanceSeconds"),q.value(5)},
            {QStringLiteral("stationCall"),q.value(6)}, {QStringLiteral("rxqsl"),q.value(7)},
            {QStringLiteral("sourceQsoId"),QString::number(q.value(8).toLongLong())}};
    }
    if (q.lastError().isValid()) { const QString error=q.lastError().text(); rollback(); return fail(error); }
    q.finish();
    if (!transaction.exec(QStringLiteral("RELEASE SAVEPOINT decolog_lotw_history"))) { const QString error=transaction.lastError().text(); rollback(); return fail(error); }
    return {{QStringLiteral("rows"),rows},{QStringLiteral("hasMore"),more},
            {QStringLiteral("nextBeforeId"),more ? QString::number(last) : QString()}, {QStringLiteral("error"),QString()}};
}

bool LogDatabase::recordLotwGridObservation(qint64 qsoId, const QString& grid, const QString& vuccGrids, QString* error)
{
    if (error) error->clear();
    const auto current = meta(qsoId);
    if (!current || current->deleted || (grid.trimmed().isEmpty() && vuccGrids.trimmed().isEmpty()) ||
        grid.size() > 1024 || vuccGrids.size() > 1024) {
        if (error) *error=QStringLiteral("Invalid QSO or grid observation");
        return false;
    }
    QSqlQuery query(connection());
    query.prepare(QStringLiteral("INSERT INTO lotw_grid_observation(qso_id,grid,vucc_grids,observed_at) VALUES(?,?,?,?) "
                                 "ON CONFLICT(qso_id,grid,vucc_grids) DO NOTHING"));
    query.addBindValue(qsoId); query.addBindValue(grid.isNull() ? QStringLiteral("") : grid);
    query.addBindValue(vuccGrids.isNull() ? QStringLiteral("") : vuccGrids); query.addBindValue(nowIso());
    if (!query.exec()) { if (error) *error=query.lastError().text(); return false; }
    return true;
}

ConfirmationResult LogDatabase::applyConfirmation(const QString& service, const AdifRecord& c, int windowSeconds,
                                                  const QList<qint64>& onlyProfiles,
                                                  const QList<qint64>& exceptProfiles, bool retainLotwGridObservation, bool matchOnly)
{
    ConfirmationResult res;
    if (windowSeconds < 0) { res.status=ConfirmationResult::Status::Error; res.message=QStringLiteral("Invalid confirmation window"); return res; }
    const QslFields* fields = nullptr;
    for (const auto& f : kQslFields) {
        if (service == QLatin1String(f.service) && *f.rcvd)
            fields = &f;
    }
    if (!fields) {
        res.status = ConfirmationResult::Status::Error;
        res.message = QStringLiteral("%1 has no confirmations").arg(service);
        return res;
    }

    const QString call = c.value(QStringLiteral("CALL")).trimmed().toUpper();
    QString band = c.value(QStringLiteral("BAND")).trimmed().toLower();
    bool frequencyOk=false;
    const QString frequencyText=c.value(QStringLiteral("FREQ")).trimmed();
    const double frequencyMhz=frequencyText.toDouble(&frequencyOk);
    if (!frequencyText.isEmpty() && (!frequencyOk || !std::isfinite(frequencyMhz) || frequencyMhz<=0)) {
        res.status=ConfirmationResult::Status::Invalid;
        res.message=QCoreApplication::translate("LogDatabase", "Confirmation has an invalid frequency; review it before matching");
        return res;
    }
    const QString frequencyBand=frequencyOk ? bands::fromMhz(frequencyMhz) : QString();
    if (!frequencyText.isEmpty() && frequencyBand.isEmpty()) {
        res.status=ConfirmationResult::Status::Invalid;
        res.message=QCoreApplication::translate("LogDatabase", "Confirmation has an unrecognized frequency; review it before matching");
        return res;
    }
    if (!band.isEmpty() && !frequencyBand.isEmpty() && frequencyBand!=band) {
        res.status=ConfirmationResult::Status::Invalid;
        res.message=QCoreApplication::translate("LogDatabase", "Confirmation frequency and band disagree; review it before matching");
        return res;
    }
    if (band.isEmpty()) {
        bool ok = false;
        const double mhz = c.value(QStringLiteral("FREQ")).toDouble(&ok);
        if (ok)
            band = bands::fromMhz(mhz);
    }
    const QString iso = isoFromAdif(c.value(QStringLiteral("QSO_DATE")), c.value(QStringLiteral("TIME_ON")));
    const QString group = adif::modeGroup(c.value(QStringLiteral("MODE")), c.value(QStringLiteral("SUBMODE")));
    const QString propagation = c.value(QStringLiteral("PROP_MODE")).trimmed().toUpper();
    const bool satelliteConfirmation = propagation==QLatin1String("SAT");
    const QString satelliteName = c.value(QStringLiteral("SAT_NAME")).trimmed().toUpper();
    QString receivedBand = c.value(QStringLiteral("BAND_RX")).trimmed().toLower();
    const QString receivedFrequencyText=c.value(QStringLiteral("FREQ_RX")).trimmed();
    bool receivedFrequencyOk=false;
    const double receivedFrequency=receivedFrequencyText.toDouble(&receivedFrequencyOk);
    if (!receivedFrequencyText.isEmpty() && (!receivedFrequencyOk || !std::isfinite(receivedFrequency) || receivedFrequency<=0)) {
        res.status=ConfirmationResult::Status::Invalid;
        res.message=QCoreApplication::translate("LogDatabase", "Confirmation has an invalid receive frequency; review it before matching");
        return res;
    }
    const QString receivedFrequencyBand=receivedFrequencyOk ? bands::fromMhz(receivedFrequency) : QString();
    if (!receivedFrequencyText.isEmpty() && receivedFrequencyBand.isEmpty()) {
        res.status=ConfirmationResult::Status::Invalid;
        res.message=QCoreApplication::translate("LogDatabase", "Confirmation has an unrecognized receive frequency; review it before matching");
        return res;
    }
    if (!receivedBand.isEmpty() && !receivedFrequencyBand.isEmpty() && receivedBand!=receivedFrequencyBand) {
        res.status=ConfirmationResult::Status::Invalid;
        res.message=QCoreApplication::translate("LogDatabase", "Confirmation receive frequency and band disagree; review it before matching");
        return res;
    }
    if (receivedBand.isEmpty()) receivedBand=receivedFrequencyBand;
    QString lotwStation;
    if (service == QLatin1String("lotw")) {
        lotwStation = c.value(QStringLiteral("STATION_CALLSIGN")).trimmed().toUpper();
        if (lotwStation.isEmpty())
            lotwStation = c.value(QStringLiteral("APP_LOTW_OWNCALL")).trimmed().toUpper();
    }
    res.message = QStringLiteral("%1 %2 %3 %4").arg(call, band, c.value(QStringLiteral("MODE")), iso.left(16));
    if (c.value(QStringLiteral("MODE")).trimmed().isEmpty() || group.isEmpty()) {
        res.status = ConfirmationResult::Status::Invalid;
        res.message = QCoreApplication::translate("LogDatabase", "Confirmation has no mode; review it before matching");
        return res;
    }
    if (satelliteConfirmation && satelliteName.isEmpty()) {
        res.status = ConfirmationResult::Status::Invalid;
        res.message = QCoreApplication::translate("LogDatabase", "Satellite confirmation has no satellite name; review it before matching");
        return res;
    }
    if (!satelliteConfirmation && !satelliteName.isEmpty()) {
        res.status = ConfirmationResult::Status::Invalid;
        res.message = QCoreApplication::translate("LogDatabase", "Confirmation names a satellite without satellite propagation; review it before matching");
        return res;
    }
    if (call.isEmpty() || band.isEmpty() || iso.isEmpty()) {
        res.status = ConfirmationResult::Status::Invalid;
        return res;
    }

    const QDateTime on = parseIso(iso);
    // I profili sono numeri: si scrivono nella query cosi' come sono.
    auto idList = [](const QList<qint64>& ids) {
        QStringList out;
        for (const qint64 id : ids)
            out << QString::number(id);
        return out.join(QLatin1Char(','));
    };
    QString profiles;
    if (!onlyProfiles.isEmpty())
        profiles += QStringLiteral(" AND IFNULL(station_profile_id, 0) IN (%1)").arg(idList(onlyProfiles));
    if (!exceptProfiles.isEmpty())
        profiles += QStringLiteral(" AND IFNULL(station_profile_id, 0) NOT IN (%1)").arg(idList(exceptProfiles));
    QSqlQuery q(connection());
    q.prepare(QStringLiteral(
        "SELECT id, mode, IFNULL(submode, ''), qso_datetime_on, "
        "(SELECT rcvd FROM qsl_status s WHERE s.qso_id = qso.id AND s.service = ?), adif_extra, IFNULL(prop_mode, ''), IFNULL(sat_name, ''), IFNULL(band_rx, ''), freq_rx "
        "FROM qso WHERE deleted = 0 AND call = ? AND band = ? AND qso_datetime_on BETWEEN ? AND ?")
              + profiles);
    q.addBindValue(service);
    q.addBindValue(call);
    q.addBindValue(band);
    // Widen the indexed text range for zoned timestamps, then enforce the
    // actual interval on parsed UTC instants below.
    const QDateTime broadLower=on.addSecs(-qint64(windowSeconds)).addDays(-1);
    const QDateTime broadUpper=on.addSecs(qint64(windowSeconds)).addDays(1);
    q.addBindValue(broadLower.isValid()?broadLower.toString(Qt::ISODate):QString());
    q.addBindValue(broadUpper.isValid()?broadUpper.toString(Qt::ISODate):QString(QChar(0xffff)));
    if (!q.exec()) {
        res.status = ConfirmationResult::Status::Error;
        res.message = q.lastError().text();
        return res;
    }
    // Il QSO piu' vicino nel tempo fra quelli dello stesso gruppo di modi.
    qint64 bestDistance = std::numeric_limits<qint64>::max();
    QList<QPair<qint64, bool>> bestMatches;
    QList<qint64> knownStationCandidates, unknownStationCandidates;
    QList<qint64> propagationCandidates;
    QSet<QString> candidateReceiveBands;
    bool unknownCandidateReceiveBand=false;
    bool unknownPropagationSatellite=false;
    bool incompleteSatelliteContext=false;
    bool contradictoryLocalSatellite=false;
    bool incompleteReceiveBand=false;
    bool contradictoryReceiveBand=false;
    while (q.next()) {
        const QString localPropagation=q.value(6).toString().trimmed().toUpper();
        const QString localSatelliteName=q.value(7).toString().trimmed().toUpper();
        QString localReceiveBand=q.value(8).toString().trimmed().toLower();
        QString localFrequencyText=q.value(9).toString().trimmed();
        bool extraReceiveConflict=false;
        const QString extraText=q.value(5).toString();
        if (!extraText.trimmed().isEmpty()) {
            QSqlQuery extraFields(connection());
            extraFields.prepare(QStringLiteral("SELECT UPPER(key),type,value FROM json_each(CASE WHEN json_valid(?) THEN ? ELSE '{}' END) WHERE UPPER(key) IN ('FREQ_RX','BAND_RX')"));
            extraFields.addBindValue(extraText); extraFields.addBindValue(extraText);
            if (!extraFields.exec()) { res.status=ConfirmationResult::Status::Error; res.message=extraFields.lastError().text(); return res; }
            QSet<QString> seenReceiveFields;
            while (extraFields.next()) {
                const QString key=extraFields.value(0).toString();
                if (seenReceiveFields.contains(key) || extraFields.value(1).toString()!=QLatin1String("text")) { extraReceiveConflict=true; continue; }
                seenReceiveFields.insert(key);
                const QString value=extraFields.value(2).toString().trimmed();
                if (key==QLatin1String("BAND_RX")) {
                    if (!localReceiveBand.isEmpty() && localReceiveBand!=value.toLower()) extraReceiveConflict=true;
                    localReceiveBand=value.toLower();
                } else {
                    bool oldOk=false,newOk=false; const double oldValue=localFrequencyText.toDouble(&oldOk), newValue=value.toDouble(&newOk);
                    if (!localFrequencyText.isEmpty() && (!oldOk || !newOk || oldValue!=newValue)) extraReceiveConflict=true;
                    localFrequencyText=value;
                }
            }
            if (extraFields.lastError().isValid()) { res.status=ConfirmationResult::Status::Error; res.message=extraFields.lastError().text(); return res; }
        }
        bool localFrequencyOk=false;
        const double localFrequency=localFrequencyText.toDouble(&localFrequencyOk);
        localFrequencyOk=localFrequencyOk && std::isfinite(localFrequency) && localFrequency>0;
        const QString inferredReceiveBand=localFrequencyOk ? bands::fromMhz(localFrequency) : QString();
        const bool localReceiveConflict=extraReceiveConflict || (!localFrequencyText.isEmpty() && (!localFrequencyOk || inferredReceiveBand.isEmpty()))
            || (!localReceiveBand.isEmpty() && !inferredReceiveBand.isEmpty() && localReceiveBand!=inferredReceiveBand);
        if (localReceiveBand.isEmpty()) localReceiveBand=inferredReceiveBand;
        const bool localSatellite=localPropagation==QLatin1String("SAT");
        bool incompleteSatellite=false;
        if (satelliteConfirmation) {
            if (!localSatelliteName.isEmpty() && localSatelliteName!=satelliteName) continue;
            if (localSatellite && localSatelliteName==satelliteName) {
                // Complete satellite identity.
            } else if ((localSatellite && localSatelliteName.isEmpty()) || localSatelliteName==satelliteName) {
                incompleteSatellite=true;
            } else continue;
        }
        if (!satelliteConfirmation && !propagation.isEmpty() && localSatellite) continue;
        if (!receivedBand.isEmpty() && !localReceiveBand.isEmpty() && receivedBand!=localReceiveBand && !localReceiveConflict) continue;
        if (!group.isEmpty() && adif::modeGroup(q.value(1).toString(), q.value(2).toString()) != group)
            continue;
        bool stationKnown=false;
        if (!lotwStation.isEmpty()) {
            const auto extra = QJsonDocument::fromJson(q.value(5).toString().toUtf8()).object();
            const QString localStation = extra.value(QStringLiteral("STATION_CALLSIGN")).toString().trimmed().toUpper();
            if (!localStation.isEmpty() && localStation != lotwStation)
                continue;
            stationKnown=!localStation.isEmpty();
        }
        const QDateTime recorded=parseIso(q.value(3).toString());
        if (!recorded.isValid()) continue;
        const qint64 distanceMs=qAbs(recorded.msecsTo(on));
        if (distanceMs>qint64(windowSeconds)*1000) continue;
        propagationCandidates.append(q.value(0).toLongLong());
        if (satelliteConfirmation && receivedBand.isEmpty() && !localReceiveBand.isEmpty())
            candidateReceiveBands.insert(localReceiveBand);
        if (satelliteConfirmation && receivedBand.isEmpty() && (localReceiveBand.isEmpty() || localReceiveConflict))
            unknownCandidateReceiveBand=true;
        contradictoryReceiveBand |= (satelliteConfirmation || !receivedBand.isEmpty()) && localReceiveConflict;
        incompleteReceiveBand |= !receivedBand.isEmpty() && localReceiveBand.isEmpty() && receivedBand!=band;
        unknownPropagationSatellite |= propagation.isEmpty() && (localSatellite || !localSatelliteName.isEmpty());
        incompleteSatelliteContext |= incompleteSatellite;
        contradictoryLocalSatellite |= !localPropagation.isEmpty() && !localSatellite && !localSatelliteName.isEmpty();
        if (!lotwStation.isEmpty()) (stationKnown ? knownStationCandidates : unknownStationCandidates).append(q.value(0).toLongLong());
        const qint64 distance=distanceMs/1000;
        if (distance < bestDistance) {
            bestDistance = distance;
            bestMatches.clear();
        }
        if (distance == bestDistance)
            bestMatches.append({q.value(0).toLongLong(), q.value(4).toString() == QLatin1String("Y")});
    }
    if (q.lastError().isValid()) { res.status=ConfirmationResult::Status::Error; res.message=q.lastError().text(); return res; }
    if (candidateReceiveBands.size()>1) {
        res.candidates=propagationCandidates;
        res.status=ConfirmationResult::Status::Ambiguous;
        res.message=QCoreApplication::translate("LogDatabase", "Confirmation has no receive band and matching satellite QSOs have different receive bands");
        return res;
    }
    if (unknownCandidateReceiveBand && propagationCandidates.size()>1) {
        res.candidates=propagationCandidates;
        res.status=ConfirmationResult::Status::Ambiguous;
        res.message=QCoreApplication::translate("LogDatabase", "Confirmation and a possible satellite QSO lack a reliable receive band");
        return res;
    }
    if (contradictoryReceiveBand) {
        res.candidates=propagationCandidates;
        res.status=ConfirmationResult::Status::Ambiguous;
        res.message=QCoreApplication::translate("LogDatabase", "A possible matching QSO has invalid or inconsistent receive frequency and band");
        return res;
    }
    if (incompleteReceiveBand) {
        res.candidates=propagationCandidates;
        res.status=ConfirmationResult::Status::Ambiguous;
        res.message=QCoreApplication::translate("LogDatabase", "A possible matching QSO has no receive band; review it before matching");
        return res;
    }
    if (contradictoryLocalSatellite) {
        res.candidates=propagationCandidates;
        res.status=ConfirmationResult::Status::Ambiguous;
        res.message=QCoreApplication::translate("LogDatabase", "A possible matching QSO has contradictory satellite information");
        return res;
    }
    if (incompleteSatelliteContext) {
        res.candidates=propagationCandidates;
        res.status=ConfirmationResult::Status::Ambiguous;
        res.message=QCoreApplication::translate("LogDatabase", "A possible matching QSO has incomplete satellite information");
        return res;
    }
    if (unknownPropagationSatellite) {
        res.candidates=propagationCandidates;
        res.status=ConfirmationResult::Status::Ambiguous;
        res.message=QCoreApplication::translate("LogDatabase", "Confirmation lacks propagation information for a possible satellite QSO");
        return res;
    }
    if (!knownStationCandidates.isEmpty() && !unknownStationCandidates.isEmpty()) {
        res.candidates=knownStationCandidates+unknownStationCandidates;
        res.status=ConfirmationResult::Status::Ambiguous;
        res.message=QStringLiteral("Matching QSOs include both known and unknown station callsigns");
        return res;
    }
    if (bestMatches.isEmpty()) {
        if (satelliteConfirmation)
            res.message=QCoreApplication::translate("LogDatabase", "No matching QSO for satellite %1").arg(satelliteName);
        return res;
    }
    if (bestMatches.size() > 1) {
        for (const auto& match : bestMatches)
            res.candidates << match.first;
        res.status = ConfirmationResult::Status::Ambiguous;
        res.message = QStringLiteral("%1 candidate QSOs have the same matching distance").arg(bestMatches.size());
        return res;
    }
    const qint64 best = bestMatches.first().first;
    const bool bestConfirmed = bestMatches.first().second;
    res.id = best;
    q.finish();
    if (matchOnly) {
        res.status = bestConfirmed ? ConfirmationResult::Status::AlreadyConfirmed : ConfirmationResult::Status::Confirmed;
        return res;
    }
    const QString observedGrid = c.value(QStringLiteral("GRIDSQUARE"));
    const QString observedGrids = c.value(QStringLiteral("VUCC_GRIDS"));
    const bool retain = retainLotwGridObservation && service == QLatin1String("lotw")
        && (!observedGrid.trimmed().isEmpty() || !observedGrids.trimmed().isEmpty());
    const bool guardDetails = retain || service == QLatin1String("lotw");
    QSqlQuery observationTransaction(connection());
    if (guardDetails && !observationTransaction.exec(QStringLiteral("SAVEPOINT decolog_lotw_grid_observation"))) {
        res.status = ConfirmationResult::Status::Error; res.message = observationTransaction.lastError().text(); return res;
    }
    const auto rollbackObservation = [&] {
        if (!guardDetails) return;
        QSqlQuery rollback(connection()); rollback.exec(QStringLiteral("ROLLBACK TO SAVEPOINT decolog_lotw_grid_observation"));
        rollback.exec(QStringLiteral("RELEASE SAVEPOINT decolog_lotw_grid_observation"));
    };
    if (retain && !recordLotwGridObservation(best, observedGrid, observedGrids, &res.message)) {
        rollbackObservation(); res.status = ConfirmationResult::Status::Error; return res;
    }
    if (retain) {
        const QString rxqsl=c.value(QStringLiteral("APP_LOTW_RXQSL"));
        if (lotwStation.size()>1024 || rxqsl.size()>1024) {
            rollbackObservation(); res.status=ConfirmationResult::Status::Error;
            res.message=QStringLiteral("Invalid LoTW match context"); return res;
        }
        QSqlQuery context(connection());
        context.prepare(QStringLiteral("INSERT INTO lotw_grid_match_context(observation_id,distance_seconds,station_call,source_qso_time,rxqsl,recorded_at) "
            "SELECT id,?,?,?,?,? FROM lotw_grid_observation WHERE qso_id=? AND grid=? AND vucc_grids=? "
            "ON CONFLICT(observation_id,distance_seconds,station_call,source_qso_time,rxqsl) DO NOTHING"));
        context.addBindValue(bestDistance); context.addBindValue(lotwStation.isNull()?QStringLiteral(""):lotwStation);
        context.addBindValue(iso); context.addBindValue(rxqsl.isNull()?QStringLiteral(""):rxqsl); context.addBindValue(nowIso());
        context.addBindValue(best); context.addBindValue(observedGrid.isNull()?QStringLiteral(""):observedGrid);
        context.addBindValue(observedGrids.isNull()?QStringLiteral(""):observedGrids);
        if (!context.exec()) { res.message=context.lastError().text(); rollbackObservation(); res.status=ConfirmationResult::Status::Error; return res; }
    }
    // QSL location belongs to the confirmed contact. Keep each replaced value
    // in the QSO revision and in the provenance journal.
    auto applyLotwDetails = [&]() -> bool {
        if (service != QLatin1String("lotw")) return true;
        auto existing = record(best);
        if (!existing) { res.message=QStringLiteral("Cannot read QSO while updating LoTW details"); return false; }
        bool changed=false;
        QList<EnrichmentEntry> verified;
        for (const QString& field : {QStringLiteral("STATE"), QStringLiteral("DXCC"), QStringLiteral("GRIDSQUARE"),
                                     QStringLiteral("CNTY"), QStringLiteral("CQZ"), QStringLiteral("ITUZ"),
                                     QStringLiteral("IOTA"), QStringLiteral("CONT"), QStringLiteral("MY_GRIDSQUARE")}) {
            const QString rawValue=c.value(field).trimmed();
            QString value=field == QLatin1String("CNTY") ? rawValue : rawValue.toUpper();
            if (value.isEmpty() || value.size()>128) continue;
            if (field == QLatin1String("DXCC") || field == QLatin1String("CQZ") || field == QLatin1String("ITUZ")) {
                bool ok=false; const int n=value.toInt(&ok);
                if (!ok || n<=0 || (field == QLatin1String("CQZ") && n>40) || (field == QLatin1String("ITUZ") && n>90)) continue;
                value=QString::number(n);
            }
            if ((field == QLatin1String("GRIDSQUARE") || field == QLatin1String("MY_GRIDSQUARE")) && !maidenhead::toLatLon(value)) continue;
            const QString current=field == QLatin1String("CNTY") ? existing->value(field).trimmed() : existing->value(field).trimmed().toUpper();
            // A LoTW square may be less precise than the locally recorded
            // locator. Preserve compatible extra precision without attributing
            // those extra characters to LoTW.
            if ((field == QLatin1String("GRIDSQUARE") || field == QLatin1String("MY_GRIDSQUARE"))
                && current.size() > value.size() && current.startsWith(value)
                && maidenhead::toLatLon(current))
                continue;
            if (field == QLatin1String("CONT") && !QStringList{QStringLiteral("AF"), QStringLiteral("AN"), QStringLiteral("AS"), QStringLiteral("EU"), QStringLiteral("NA"), QStringLiteral("OC"), QStringLiteral("SA")}.contains(value)) continue;
            if (field == QLatin1String("IOTA") && !QRegularExpression(QStringLiteral("^[A-Z]{2}-[0-9]{3}$")).match(value).hasMatch()) continue;
            if (field == QLatin1String("DXCC") && !current.isEmpty() && current != QLatin1String("0") && current != value) {
                res.detailConflicts << QStringLiteral("%1: %2 / LoTW %3").arg(field,current,value);
                continue;
            }
            // Only the precision actually supplied by LoTW is confirmed.
            const QString effective = value;
            if (current.compare(effective,Qt::CaseInsensitive) != 0) {
                const QString previous=existing->value(field);
                existing->set(field,effective); changed=true;
                verified << EnrichmentEntry{best,field,previous,effective,QStringLiteral("lotw"),QStringLiteral("confirmed"),nowIso(),{}, {}};
            } else {
                QSqlQuery last(connection());
                last.prepare(QStringLiteral("SELECT value,kind FROM qso_enrichment WHERE qso_id=? AND field=? ORDER BY id DESC LIMIT 1"));
                last.addBindValue(best); last.addBindValue(field);
                if (!last.exec()) { res.message=last.lastError().text(); return false; }
                if (last.next() && last.value(1).toString()==QLatin1String("inferred") &&
                    last.value(0).toString().trimmed().compare(current,Qt::CaseInsensitive)==0)
                    verified << EnrichmentEntry{best,field,current,current,QStringLiteral("lotw"),QStringLiteral("confirmed"),nowIso(),{}, {}};
            }
        }
        if (changed) {
            const auto updated=updateQso(best,*existing,-1,QStringLiteral("lotw"));
            if (updated.status != InsertResult::Status::Inserted) { res.message=updated.message; return false; }
        }
        if (!recordEnrichment(verified)) { res.message=QStringLiteral("Cannot save LoTW detail provenance"); return false; }
        res.detailsUpdated |= changed || !verified.isEmpty();
        return true;
    };
    if (bestConfirmed) {
        if (!applyLotwDetails()) { rollbackObservation(); res.status=ConfirmationResult::Status::Error; return res; }
        if (guardDetails && !observationTransaction.exec(QStringLiteral("RELEASE SAVEPOINT decolog_lotw_grid_observation"))) {
            res.status = ConfirmationResult::Status::Error; res.message = observationTransaction.lastError().text(); rollbackObservation(); return res;
        }
        res.status = ConfirmationResult::Status::AlreadyConfirmed;
        return res;
    }

    auto r = record(best);
    if (!r) {
        rollbackObservation();
        res.status = ConfirmationResult::Status::Error;
        return res;
    }
    r->set(QLatin1String(fields->rcvd), QStringLiteral("Y"));
    QString date = c.value(QStringLiteral("QSLRDATE")).trimmed().remove(QLatin1Char('-')).left(8);
    if (!QDate::fromString(date, QStringLiteral("yyyyMMdd")).isValid())
        date = QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd"));
    r->set(QLatin1String(fields->rcvdDate), date);
    // Confermato vuol dire che il QSO e' arrivato al servizio.
    const QString sent = r->value(QLatin1String(fields->sent)).toUpper();
    if (sent.isEmpty() || sent == QLatin1String("N") || sent == QLatin1String("R") || sent == QLatin1String("Q"))
        r->set(QLatin1String(fields->sent), QStringLiteral("Y"));

    // I dettagli del corrispondente: solo dove il log non ha niente. Un locatore
    // a quattro caratteri si allunga se la conferma dice lo stesso quadrato.
    const QString grid = r->value(QStringLiteral("GRIDSQUARE")).trimmed().toUpper();
    const QString confirmedGrid = c.value(QStringLiteral("GRIDSQUARE")).trimmed().toUpper();
    if (confirmedGrid.size() >= 4 && (grid.isEmpty() || (confirmedGrid.size() > grid.size() && confirmedGrid.startsWith(grid))))
        r->set(QStringLiteral("GRIDSQUARE"), confirmedGrid);
    for (const char* name : {"DXCC", "COUNTRY", "CQZ", "ITUZ", "STATE", "CNTY", "IOTA"}) {
        const QString field = QLatin1String(name);
        const QString value = c.value(field).trimmed();
        if (r->value(field).trimmed().isEmpty() && !value.isEmpty())
            r->set(field, value);
    }

    const InsertResult u = updateQso(best, *r, -1, service);
    if (u.status != InsertResult::Status::Inserted) {
        rollbackObservation();
        res.status = ConfirmationResult::Status::Error;
        res.message = u.message;
        return res;
    }
    if (!applyLotwDetails()) { rollbackObservation(); res.status=ConfirmationResult::Status::Error; return res; }
    if (guardDetails && !observationTransaction.exec(QStringLiteral("RELEASE SAVEPOINT decolog_lotw_grid_observation"))) {
        res.status = ConfirmationResult::Status::Error; res.message = observationTransaction.lastError().text(); rollbackObservation(); return res;
    }
    res.status = ConfirmationResult::Status::Confirmed;
    return res;
}

ImportResult LogDatabase::importAdif(const QByteArray& data, const QString& source, qint64 stationProfileId)
{
    // Una transazione sola: diecimila QSO in secondi invece che in minuti.
    return importAdif(data, source, stationProfileId, {}, std::numeric_limits<int>::max());
}

ImportResult LogDatabase::importAdif(const QByteArray& data, const QString& source, qint64 stationProfileId,
                                     const ImportProgress& progress, int batchSize, const std::function<bool()>& cancelled,
                                     bool keepPossibleDuplicates, const QByteArray& expectedFileIdentity)
{
    ImportResult result;
    if (cancelled && cancelled()) { result.cancelled=true; return result; }
    const AdifDocument doc = adif::parse(data);
    if (doc.invalidFieldLength || doc.unterminatedTag) {
        result.read=static_cast<int>(doc.records.size()); result.invalid=result.read;
        result.errors << QCoreApplication::translate("LogDatabase", "ADIF contains an invalid field length or incomplete tag; review the source before importing.");
        return result;
    }
    if (doc.conflictingRecordFields) {
        result.read=static_cast<int>(doc.records.size()); result.invalid=result.read;
        result.errors << QCoreApplication::translate("LogDatabase", "ADIF record %1 has conflicting values for repeated field %2; review the source before importing.").arg(doc.firstConflictingRecord).arg(doc.firstConflictingField);
        return result;
    }
    const QString programId = doc.header.value(QStringLiteral("PROGRAMID"));
    const int total = static_cast<int>(doc.records.size());
    const int batch = qMax(1, batchSize);
    const QString importUuid = source == QLatin1String("import")
        ? QUuid::createUuid().toString(QUuid::WithoutBraces) : QString();

    QSqlDatabase db = connection();
    std::unique_ptr<ImportFingerprintReader> fingerprintReader;
    QSqlQuery batchJournal(db), itemJournal(db);
    if (!importUuid.isEmpty()) {
        fingerprintReader = std::make_unique<ImportFingerprintReader>(db);
        if (!batchJournal.prepare(QStringLiteral("INSERT OR IGNORE INTO import_batch(uuid, created_at) VALUES (?, ?)"))
            || !itemJournal.prepare(QStringLiteral("INSERT INTO import_qso(batch_id, qso_id, qso_uuid, imported_revision, baseline_hash) "
                "SELECT b.id, q.id, q.uuid, q.revision, ? FROM import_batch b, qso q WHERE b.uuid = ? AND q.id = ?"))) {
            result.errors << QStringLiteral("Cannot prepare import journal");
            return result;
        }
    }
    int done = 0;
    while (done < total) {
        if (!expectedFileIdentity.isEmpty() && (openFileIdentity()!=expectedFileIdentity || !fileIdentityMatchesOpen())) {
            result.errors << QCoreApplication::translate("LogDatabase", "The log file changed during import; remaining QSO were not imported.");
            break;
        }
        const int end = total - done > batch ? done + batch : total;
        if (!db.transaction()) {
            m_lastError = db.lastError().text();
            result.errors << QStringLiteral("Cannot begin import batch: %1").arg(m_lastError);
            break;
        }
        const int insertedBeforeBatch = result.inserted;
        const int duplicatesBeforeBatch = result.duplicates;
        const qsizetype idsBeforeBatch = result.insertedIds.size();
        for (; done < end; ++done) {
            if (cancelled && cancelled()) {
                db.rollback(); result.inserted=insertedBeforeBatch; result.duplicates=duplicatesBeforeBatch;
                result.insertedIds.resize(idsBeforeBatch); result.cancelled=true; return result;
            }
            AdifRecord record = doc.records.at(done);
            ++result.read;
            if (!record.contains(QStringLiteral("QSO_DATE")) || !record.contains(QStringLiteral("TIME_ON")))
                ++result.missingUtc;
            if (record.contains(QStringLiteral("LOTW_QSL_RCVD")) || record.contains(QStringLiteral("EQSL_QSL_RCVD"))
                || record.contains(QStringLiteral("QSL_RCVD")) || record.contains(QStringLiteral("CARD_QSL_RCVD")))
                ++result.qslRecords;
            static const QSet<QString> knownFields{
                QStringLiteral("CALL"), QStringLiteral("QSO_DATE"), QStringLiteral("TIME_ON"),
                QStringLiteral("QSO_DATE_OFF"), QStringLiteral("TIME_OFF"), QStringLiteral("BAND"),
                QStringLiteral("FREQ"), QStringLiteral("MODE"), QStringLiteral("SUBMODE"),
                QStringLiteral("RST_SENT"), QStringLiteral("RST_RCVD"), QStringLiteral("NAME"),
                QStringLiteral("QTH"), QStringLiteral("GRIDSQUARE"), QStringLiteral("DXCC"),
                QStringLiteral("CQZ"), QStringLiteral("ITUZ"), QStringLiteral("STATE"),
                QStringLiteral("CNTY"), QStringLiteral("CONT"), QStringLiteral("IOTA"),
                QStringLiteral("POTA_REF"), QStringLiteral("SOTA_REF"), QStringLiteral("WWFF_REF"),
                QStringLiteral("SIG"), QStringLiteral("SIG_INFO"), QStringLiteral("COMMENT"),
                QStringLiteral("NOTES"), QStringLiteral("PROP_MODE"), QStringLiteral("SAT_NAME"),
                QStringLiteral("STATION_CALLSIGN"), QStringLiteral("OPERATOR"),
                QStringLiteral("QSL_RCVD"), QStringLiteral("QSL_RDATE"), QStringLiteral("QSL_VIA"),
                QStringLiteral("LOTW_QSL_SENT"), QStringLiteral("LOTW_QSLSDATE"),
                QStringLiteral("LOTW_QSL_RCVD"), QStringLiteral("LOTW_QSLRDATE"),
                QStringLiteral("EQSL_QSL_SENT"), QStringLiteral("EQSL_QSLSDATE"),
                QStringLiteral("EQSL_QSL_RCVD"), QStringLiteral("EQSL_QSLRDATE"),
                QStringLiteral("CLUBLOG_QSO_SENT"), QStringLiteral("CLUBLOG_QSO_RCVD"),
                QStringLiteral("QRZCOM_QSO_SENT"), QStringLiteral("QRZCOM_QSO_RCVD")};
            for (const AdifField& field : record.fields())
                if (!knownFields.contains(field.name) && !result.preservedExtraFields.contains(field.name)
                    && !field.name.startsWith(QStringLiteral("APP_")))
                    result.preservedExtraFields << field.name;
            // Le conferme scritte nei campi di un altro programma (QRZ) diventano
            // quelle ADIF.
            migration::mapProgramFields(record);
            QSqlQuery savepoint(db);
            if (!savepoint.exec(QStringLiteral("SAVEPOINT decolog_import_item"))) {
                m_lastError = savepoint.lastError().text();
                db.rollback();
                result.inserted = insertedBeforeBatch;
                result.duplicates = duplicatesBeforeBatch;
                result.insertedIds.resize(idsBeforeBatch);
                result.errors << QStringLiteral("Cannot start import item: %1").arg(m_lastError);
                return result;
            }
            InsertResult r = insertQso(record, source, programId, false, stationProfileId, !keepPossibleDuplicates);
            if (r.status == InsertResult::Status::Inserted && !importUuid.isEmpty()) {
                batchJournal.bindValue(0, importUuid);
                batchJournal.bindValue(1, nowIso());
                bool journalOk = batchJournal.exec();
                QString journalError = batchJournal.lastError().text();
                batchJournal.finish();
                if (journalOk) {
                    const QString fingerprint = fingerprintReader->read(r.id);
                    journalOk = !fingerprint.isEmpty();
                    itemJournal.bindValue(0, fingerprint);
                    itemJournal.bindValue(1, importUuid);
                    itemJournal.bindValue(2, r.id);
                    if (journalOk) {
                        journalOk = itemJournal.exec() && itemJournal.numRowsAffected() == 1;
                        journalError = itemJournal.lastError().text();
                    } else {
                        journalError = QStringLiteral("fingerprint unavailable");
                    }
                    itemJournal.finish();
                }
                if (!journalOk) {
                    r.status = InsertResult::Status::Error;
                    r.message = QStringLiteral("Cannot record imported QSO: %1").arg(journalError);
                }
            }
            if (r.status != InsertResult::Status::Inserted
                && !savepoint.exec(QStringLiteral("ROLLBACK TO decolog_import_item"))) {
                m_lastError = savepoint.lastError().text();
                db.rollback();
                result.inserted = insertedBeforeBatch;
                result.duplicates = duplicatesBeforeBatch;
                result.insertedIds.resize(idsBeforeBatch);
                result.errors << QStringLiteral("Cannot roll back import item: %1").arg(m_lastError);
                return result;
            }
            if (!savepoint.exec(QStringLiteral("RELEASE decolog_import_item"))) {
                m_lastError = savepoint.lastError().text();
                db.rollback();
                result.inserted = insertedBeforeBatch;
                result.duplicates = duplicatesBeforeBatch;
                result.insertedIds.resize(idsBeforeBatch);
                result.errors << QStringLiteral("Cannot finish import item: %1").arg(m_lastError);
                return result;
            }
            switch (r.status) {
            case InsertResult::Status::Inserted:
                ++result.inserted;
                result.insertedIds << r.id;
                break;
            case InsertResult::Status::Duplicate: ++result.duplicates; break;
            case InsertResult::Status::Invalid:
            case InsertResult::Status::Error:
                ++result.invalid;
                if (result.errors.size() < 20)
                    result.errors << r.message;
                break;
            }
        }
        if (!expectedFileIdentity.isEmpty() && (openFileIdentity()!=expectedFileIdentity || !fileIdentityMatchesOpen())) {
            db.rollback(); result.inserted=insertedBeforeBatch; result.duplicates=duplicatesBeforeBatch;
            result.insertedIds.resize(idsBeforeBatch);
            result.errors << QCoreApplication::translate("LogDatabase", "The log file changed during import; remaining QSO were not imported.");
            break;
        }
        if (!db.commit()) {
            m_lastError = db.lastError().text();
            db.rollback();
            result.inserted = insertedBeforeBatch;
            result.duplicates = duplicatesBeforeBatch;
            result.insertedIds.resize(idsBeforeBatch);
            result.errors << QStringLiteral("Cannot commit import batch: %1").arg(m_lastError);
            break;
        }
        if (progress)
            progress(done, total);
    }
    return result;
}

ImportUndoResult LogDatabase::undoLatestImport(const std::function<bool(int, int)>& progress,
                                              bool preview, qint64 expectedBatchId,
                                              const QString& expectedBatchUuid, qint64 expectedJournalRevision,
                                              const QString& expectedLogIdentity, const QByteArray& expectedFileIdentity)
{
    ImportUndoResult out;
    QSqlDatabase db = connection();
    const bool guarded=!expectedLogIdentity.isEmpty() || !expectedFileIdentity.isEmpty();
    const auto originMatches=[&] {
        return !guarded || (!expectedLogIdentity.isEmpty() && !expectedFileIdentity.isEmpty() &&
            isOpen() && openFileIdentity()==expectedFileIdentity && fileIdentityMatchesOpen() && identity()==expectedLogIdentity);
    };
    if (!originMatches()) { out.errors << QStringLiteral("Log file changed; reopen it and preview the import undo again"); return out; }
    // Allow cancellation before counting or fetching a potentially large journal.
    if (progress && !progress(0, -1)) {
        out.cancelled = true;
        return out;
    }
    ImportFingerprintReader fingerprintReader(db);
    QSqlQuery batch(db);
    if (!batch.exec(QStringLiteral("SELECT id,uuid,journal_revision FROM import_batch ORDER BY id DESC LIMIT 1"))) {
        out.errors << batch.lastError().text();
        return out;
    }
    if (!batch.next()) return out;
    out.batchId = batch.value(0).toLongLong();
    out.batchUuid = batch.value(1).toString();
    out.journalRevision = batch.value(2).toLongLong();
    batch.finish();
    if ((expectedBatchId > 0 && out.batchId != expectedBatchId)
        || (!expectedBatchUuid.isEmpty() && out.batchUuid != expectedBatchUuid)
        || (expectedJournalRevision >= 0 && out.journalRevision != expectedJournalRevision)) {
        out.errors << QStringLiteral("The latest import changed after preview; preview again");
        return out;
    }
    QSqlQuery bounds(db);
    bounds.prepare(QStringLiteral("SELECT COUNT(*),COALESCE(MAX(qso_id),0) FROM import_qso WHERE batch_id=?"));
    bounds.addBindValue(out.batchId);
    if (!bounds.exec() || !bounds.next()) {
        out.errors << bounds.lastError().text();
        return out;
    }
    const qint64 count = bounds.value(0).toLongLong();
    const qint64 maxId = bounds.value(1).toLongLong();
    if (count > std::numeric_limits<int>::max()) {
        out.errors << QStringLiteral("Import journal is too large to scan safely");
        return out;
    }
    const int total = int(count);
    bounds.finish();
    QSqlQuery items(db);
    items.prepare(QStringLiteral("SELECT qso_id,qso_uuid,imported_revision,baseline_hash FROM import_qso "
        "WHERE batch_id=? AND (qso_id>? OR (qso_id=? AND qso_uuid>?)) AND qso_id<=? "
        "ORDER BY qso_id,qso_uuid LIMIT 128"));
    struct Item { qint64 id; QString uuid; int revision; QString fingerprint; };
    QSqlQuery revision(db);
    revision.prepare(QStringLiteral("SELECT journal_revision FROM import_batch WHERE id=?"));
    QSqlQuery observations(db);
    observations.prepare(QStringLiteral("SELECT EXISTS(SELECT 1 FROM lotw_grid_observation WHERE qso_id=?) OR "
                                        "EXISTS(SELECT 1 FROM lotw_grid_observation_link WHERE qso_id=?)"));
    const auto membershipUnchanged = [&revision, &out] {
        revision.bindValue(0, out.batchId);
        const bool ok = revision.exec() && revision.next()
            && revision.value(0).toLongLong() == out.journalRevision;
        revision.finish();
        return ok;
    };
    const auto addIssue = [&out, &db](qint64 id, const QString& reason, bool showCall) {
        // Keep diagnostics bounded for large imports; total counts remain exact.
        if (out.issues.size() >= 200) { ++out.issuesOmitted; return; }
        QString call;
        if (showCall) {
            QSqlQuery q(db);
            q.prepare(QStringLiteral("SELECT call FROM qso WHERE id=?"));
            q.addBindValue(id);
            if (q.exec() && q.next()) call = q.value(0).toString();
        }
        out.issues << ImportUndoIssue{id, call, reason};
    };
    int done = 0;
    qint64 lastId = -1;
    QString lastUuid;
    bool membershipChanged = false;
    while (done < total) {
        items.bindValue(0, out.batchId);
        items.bindValue(1, lastId);
        items.bindValue(2, lastId);
        items.bindValue(3, lastUuid);
        items.bindValue(4, maxId);
        if (!items.exec()) {
            out.errors << items.lastError().text();
            break;
        }
        QList<Item> rows;
        while (items.next()) rows << Item{items.value(0).toLongLong(), items.value(1).toString(),
                                           items.value(2).toInt(), items.value(3).toString()};
        items.finish();
        if (rows.isEmpty()) {
            out.errors << QStringLiteral("Import journal changed during scan; preview again");
            break;
        }
        for (const Item& item : std::as_const(rows)) {
            if (done >= total) break;
            if (!originMatches()) { out.errors << QStringLiteral("Log file changed; reopen it and preview the import undo again"); membershipChanged=true; break; }
            if (progress && !progress(done, total)) {
                out.cancelled = true;
                break;
            }
            ++done;
            lastId = item.id;
            lastUuid = item.uuid;
            if (!db.transaction()) {
                ++out.failed;
                addIssue(item.id, QStringLiteral("failed"), false);
                if (out.errors.size() < 20) out.errors << db.lastError().text();
                continue;
            }
            if (!membershipUnchanged()) {
                db.rollback();
                out.errors << QStringLiteral("Import journal changed during scan; preview again");
                membershipChanged = true;
                break;
            }
            if (!originMatches()) { db.rollback(); out.errors << QStringLiteral("Log file changed; reopen it and preview the import undo again"); membershipChanged=true; break; }
            const auto current = meta(item.id);
            if (!current || current->uuid != item.uuid) {
                ++out.unavailable;
                addIssue(item.id, QStringLiteral("unavailable"), false);
                db.rollback();
                continue;
            }
            if (current->deleted) {
                ++out.alreadyDeleted;
                db.rollback();
                continue;
            }
            if (item.fingerprint.isEmpty() || current->revision != item.revision
                || fingerprintReader.read(item.id) != item.fingerprint) {
                ++out.changed;
                const QString reason = item.fingerprint.isEmpty() ? QStringLiteral("no_baseline")
                    : current->revision != item.revision ? QStringLiteral("revision") : QStringLiteral("changed");
                addIssue(item.id, reason, true);
                db.rollback();
                continue;
            }
            observations.bindValue(0,item.id); observations.bindValue(1,item.id);
            if (!observations.exec() || !observations.next()) {
                const QString error=observations.lastError().text(); observations.finish();
                ++out.failed; addIssue(item.id,QStringLiteral("failed"),true);
                if (out.errors.size()<20) out.errors << QStringLiteral("QSO %1: cannot inspect LoTW observations: %2").arg(item.id).arg(error);
                db.rollback(); continue;
            }
            const bool hasObservations=observations.value(0).toBool(); observations.finish();
            if (hasObservations) {
                ++out.changed; addIssue(item.id,QStringLiteral("lotw_observation"),true); db.rollback(); continue;
            }
            if (preview) {
                ++out.eligible;
                db.rollback();
                continue;
            }
            if (!softDeleteQso(item.id)) {
                ++out.failed;
                addIssue(item.id, QStringLiteral("failed"), true);
                if (out.errors.size() < 20)
                    out.errors << QStringLiteral("QSO %1: cannot move to recycle history").arg(item.id);
                db.rollback();
                continue;
            }
            if (!originMatches()) { db.rollback(); out.errors << QStringLiteral("Log file changed; reopen it and preview the import undo again"); membershipChanged=true; break; }
            if (!db.commit()) {
                ++out.failed;
                addIssue(item.id, QStringLiteral("failed"), true);
                if (out.errors.size() < 20) out.errors << db.lastError().text();
                db.rollback();
                continue;
            }
            ++out.deleted;
        }
        if (out.cancelled || membershipChanged) break;
    }
    if (!out.cancelled && !membershipChanged && !membershipUnchanged())
        out.errors << QStringLiteral("Import journal changed during scan; preview again");
    if (!out.cancelled && out.errors.isEmpty() && progress) progress(done, total);
    return out;
}

namespace {

AdifDocument exportHeader(const QString& programVersion)
{
    AdifDocument doc;
    doc.header.set(QStringLiteral("ADIF_VER"), QStringLiteral("3.1.5"));
    doc.header.set(QStringLiteral("PROGRAMID"), QStringLiteral("DecoDXLog"));
    doc.header.set(QStringLiteral("PROGRAMVERSION"), programVersion);
    doc.header.set(QStringLiteral("CREATED_TIMESTAMP"),
                   QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd HHmmss")));
    return doc;
}

} // namespace

QByteArray LogDatabase::exportAdifChecked(const QList<qint64>& ids, bool all, const QString& programVersion, QString* error) const
{
    if (error) error->clear();
    if (!isOpen()) { if (error) *error=QStringLiteral("database not open"); return {}; }
    QSqlDatabase db=connection();
    QSqlQuery scope(db);
    if (!scope.exec(QStringLiteral("SAVEPOINT checked_adif_export"))) { if (error) *error=scope.lastError().text(); return {}; }
    auto fail=[&](const QString& message) { QSqlQuery undo(db); undo.exec(QStringLiteral("ROLLBACK TO SAVEPOINT checked_adif_export"));
        undo.exec(QStringLiteral("RELEASE SAVEPOINT checked_adif_export")); if (error) *error=message; return QByteArray(); };
    AdifDocument document=exportHeader(programVersion);
    if (all) {
        QHash<qint64,QList<QslState>> statuses;
        QSqlQuery s(db); s.setForwardOnly(true);
        if (!s.exec(QStringLiteral("SELECT qso_id, %1 FROM qsl_status").arg(QLatin1String(kQslColumns)))) return fail(s.lastError().text());
        while (s.next()) statuses[s.value(0).toLongLong()].append(qslFromQuery(s,1));
        if (s.lastError().isValid()) return fail(s.lastError().text());
        QSqlQuery q(db); q.setForwardOnly(true);
        if (!q.exec(QStringLiteral("SELECT * FROM qso NOT INDEXED WHERE deleted=0 ORDER BY qso_datetime_on,id"))) return fail(q.lastError().text());
        const RowLayout layout=RowLayout::of(q.record());
        const int idColumn=q.record().indexOf(QStringLiteral("id"));
        const int extraColumn=q.record().indexOf(QStringLiteral("adif_extra"));
        while (q.next()) {
            const qint64 id=q.value(idColumn).toLongLong(); QString reason;
            if (extraColumn>=0 && !validateAdifExtra(db,q.value(extraColumn).toString(),&reason)) return fail(QStringLiteral("QSO %1: %2").arg(id).arg(reason));
            document.records.append(adifFromRow(q,layout,statuses.value(id)));
        }
        if (q.lastError().isValid()) return fail(q.lastError().text());
    } else {
        QHash<qint64,AdifRecord> records;
        for (qsizetype from=0;from<ids.size();from+=500) {
            const auto chunk=ids.mid(from,500); QStringList marks;
            for (qsizetype i=0;i<chunk.size();++i) marks.append(QStringLiteral("?"));
            const QString in=marks.join(QLatin1Char(',')); QHash<qint64,QList<QslState>> statuses;
            QSqlQuery s(db); s.setForwardOnly(true);
            if (!s.prepare(QStringLiteral("SELECT qso_id, %1 FROM qsl_status WHERE qso_id IN (%2)").arg(QLatin1String(kQslColumns),in))) return fail(s.lastError().text());
            for (qint64 id : chunk) s.addBindValue(id);
            if (!s.exec()) return fail(s.lastError().text());
            while (s.next()) statuses[s.value(0).toLongLong()].append(qslFromQuery(s,1));
            if (s.lastError().isValid()) return fail(s.lastError().text());
            QSqlQuery q(db); q.setForwardOnly(true);
            if (!q.prepare(QStringLiteral("SELECT * FROM qso WHERE id IN (%1)").arg(in))) return fail(q.lastError().text());
            for (qint64 id : chunk) q.addBindValue(id);
            if (!q.exec()) return fail(q.lastError().text());
            const RowLayout layout=RowLayout::of(q.record());
            const int idColumn=q.record().indexOf(QStringLiteral("id")); const int extraColumn=q.record().indexOf(QStringLiteral("adif_extra"));
            while (q.next()) {
                const qint64 id=q.value(idColumn).toLongLong(); QString reason;
                if (extraColumn>=0 && !validateAdifExtra(db,q.value(extraColumn).toString(),&reason)) return fail(QStringLiteral("QSO %1: %2").arg(id).arg(reason));
                records.insert(id,adifFromRow(q,layout,statuses.value(id)));
            }
            if (q.lastError().isValid()) return fail(q.lastError().text());
        }
        for (qint64 id : ids) {
            const auto it=records.constFind(id);
            if (it==records.cend()) return fail(QStringLiteral("QSO %1: QSO not found").arg(id));
            document.records.append(*it);
        }
    }
    const QByteArray result=adif::writeDocument(document);
    if (result.isEmpty()) return fail(QStringLiteral("ADIF export failed"));
    if (!scope.exec(QStringLiteral("RELEASE SAVEPOINT checked_adif_export"))) return fail(scope.lastError().text());
    return result;
}

QByteArray LogDatabase::exportAdif(const QString& programVersion) const
{
    // Tutto il log in due passate, non due query per QSO: gli stati QSL in
    // memoria, poi i QSO in ordine di tempo.
    AdifDocument doc = exportHeader(programVersion);
    QHash<qint64, QList<QslState>> qsl;
    QSqlQuery s(connection());
    s.setForwardOnly(true);
    if (s.exec(QStringLiteral("SELECT qso_id, %1 FROM qsl_status").arg(QLatin1String(kQslColumns)))) {
        while (s.next())
            qsl[s.value(0).toLongLong()] << qslFromQuery(s, 1);
    }
    QSqlQuery q(connection());
    q.setForwardOnly(true);
    if (q.exec(QStringLiteral("SELECT * FROM qso NOT INDEXED WHERE deleted = 0 ORDER BY qso_datetime_on, id"))) {
        const RowLayout layout = RowLayout::of(q.record());
        const int idColumn = q.record().indexOf(QStringLiteral("id"));
        while (q.next())
            doc.records.append(adifFromRow(q, layout, qsl.value(q.value(idColumn).toLongLong())));
    }
    return adif::writeDocument(doc);
}

QByteArray LogDatabase::exportAdif(const QList<qint64>& ids, const QString& programVersion) const
{
    // A blocchi di cinquecento: una selezione di migliaia di QSO non fa
    // migliaia di query, e l'ordine resta quello chiesto.
    AdifDocument doc = exportHeader(programVersion);
    QHash<qint64, AdifRecord> found;
    for (qsizetype from = 0; from < ids.size(); from += 500) {
        const QList<qint64> chunk = ids.mid(from, 500);
        QStringList marks;
        for (qsizetype i = 0; i < chunk.size(); ++i)
            marks << QStringLiteral("?");
        const QString in = marks.join(QLatin1Char(','));
        QHash<qint64, QList<QslState>> qsl;
        QSqlQuery s(connection());
        s.setForwardOnly(true);
        s.prepare(QStringLiteral("SELECT qso_id, %1 FROM qsl_status WHERE qso_id IN (%2)")
                      .arg(QLatin1String(kQslColumns), in));
        for (qint64 id : chunk)
            s.addBindValue(id);
        if (s.exec()) {
            while (s.next())
                qsl[s.value(0).toLongLong()] << qslFromQuery(s, 1);
        }
        QSqlQuery q(connection());
        q.setForwardOnly(true);
        q.prepare(QStringLiteral("SELECT * FROM qso WHERE id IN (%1)").arg(in));
        for (qint64 id : chunk)
            q.addBindValue(id);
        if (q.exec()) {
            const RowLayout layout = RowLayout::of(q.record());
            const int idColumn = q.record().indexOf(QStringLiteral("id"));
            while (q.next()) {
                const qint64 id = q.value(idColumn).toLongLong();
                found.insert(id, adifFromRow(q, layout, qsl.value(id)));
            }
        }
    }
    for (qint64 id : ids) {
        const auto it = found.constFind(id);
        if (it != found.constEnd())
            doc.records.append(*it);
    }
    return adif::writeDocument(doc);
}

QString LogDatabase::changeStamp() const
{
    // data_version sale quando scrive un'altra connessione, total_changes()
    // conta quello che ha scritto questa.
    QSqlQuery q(connection());
    QString stamp;
    if (q.exec(QStringLiteral("PRAGMA data_version")) && q.next())
        stamp = q.value(0).toString();
    if (q.exec(QStringLiteral("SELECT total_changes()")) && q.next())
        stamp += QLatin1Char('|') + q.value(0).toString();
    return stamp;
}

int LogDatabase::qsoCount() const
{
    decolog::StartupSpan trace("LogDatabase::qsoCount");
    QSqlQuery q(connection());
    if (q.exec(QStringLiteral("SELECT COUNT(*) FROM qso WHERE deleted = 0")) && q.next())
        return q.value(0).toInt();
    return 0;
}

namespace {

// «dal … al …» come condizione SQL. Le date nel database sono ISO-8601 a
// lunghezza fissa: il confronto fra stringhe basta, e il giorno di «al» si
// prende intero scegliendo come limite l'inizio del giorno dopo.
QString periodClause(const QString& fromIso, const QString& toIso, QVariantList* binds)
{
    QString sql;
    if (!fromIso.isEmpty()) {
        sql += QStringLiteral(" AND qso_datetime_on >= ?");
        *binds << fromIso;
    }
    if (!toIso.isEmpty()) {
        const QDate to = QDate::fromString(toIso, Qt::ISODate);
        sql += QStringLiteral(" AND qso_datetime_on < ?");
        *binds << (to.isValid() ? to.addDays(1).toString(Qt::ISODate) : toIso);
    }
    return sql;
}

} // namespace

QList<qint64> LogDatabase::qsoIdsBetween(const QString& fromIso, const QString& toIso) const
{
    QVariantList binds;
    const QString where = periodClause(fromIso, toIso, &binds);
    QSqlQuery q(connection());
    q.setForwardOnly(true);
    q.prepare(QStringLiteral("SELECT id FROM qso WHERE deleted = 0%1 ORDER BY qso_datetime_on, id").arg(where));
    for (const QVariant& b : binds)
        q.addBindValue(b);
    QList<qint64> ids;
    if (q.exec()) {
        while (q.next())
            ids << q.value(0).toLongLong();
    }
    return ids;
}

int LogDatabase::qsoCountBetween(const QString& fromIso, const QString& toIso) const
{
    QVariantList binds;
    const QString where = periodClause(fromIso, toIso, &binds);
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("SELECT COUNT(*) FROM qso WHERE deleted = 0%1").arg(where));
    for (const QVariant& b : binds)
        q.addBindValue(b);
    if (q.exec() && q.next())
        return q.value(0).toInt();
    return 0;
}

int LogDatabase::dirtyCount() const
{
    decolog::StartupSpan trace("LogDatabase::dirtyCount");
    QSqlQuery q(connection());
    if (q.exec(QStringLiteral("SELECT COUNT(*) FROM qso WHERE dirty = 1")) && q.next())
        return q.value(0).toInt();
    return 0;
}

int LogDatabase::conflictCount() const
{
    QSqlQuery q(connection());
    if (q.exec(QStringLiteral("SELECT COUNT(*) FROM qso_history WHERE reason = 'conflict_lost'")) && q.next())
        return q.value(0).toInt();
    return 0;
}

WorkedBefore LogDatabase::workedBefore(const QString& call, qint64 locationQsoId) const
{
    decolog::StartupSpan trace("LogDatabase::workedBefore");
    WorkedBefore wb;
    const QString c = call.trimmed().toUpper();
    if (c.isEmpty())
        return wb;

    QSqlQuery q(connection());
    q.prepare(QStringLiteral(
        "SELECT band, mode, submode, qso_datetime_on, name, gridsquare, country, qth, dxcc, cqz, ituz, id, "
        "(SELECT rcvd FROM qsl_status s WHERE s.qso_id = qso.id AND s.service = 'lotw'), IFNULL(state, '') "
        "FROM qso WHERE deleted = 0 AND call = ? ORDER BY qso_datetime_on DESC, id DESC"));
    q.addBindValue(c);
    if (!q.exec())
        return wb;

    const QStringList order = bands::all();
    while (q.next()) {
        const QString band = q.value(0).toString();
        const QString mode = displayMode(q.value(1).toString(), q.value(2).toString());
        const QDateTime on = parseIso(q.value(3).toString());
        if (wb.count == 0) {
            wb.last = on;
            wb.lastBand = band;
            wb.lastMode = mode;
            wb.lastId = q.value(11).toLongLong();
        }
        // A selected contact belongs to its own operating location, even when some
        // fields are blank. Callsign lookups retain the historical summary.
        if (locationQsoId == 0 || q.value(11).toLongLong() == locationQsoId) {
            if (wb.name.isEmpty()) wb.name = q.value(4).toString();
            if (wb.gridsquare.isEmpty()) wb.gridsquare = q.value(5).toString();
            if (wb.country.isEmpty()) wb.country = q.value(6).toString();
            if (wb.qth.isEmpty()) wb.qth = q.value(7).toString();
            if (wb.dxcc == 0) wb.dxcc = q.value(8).toInt();
            if (wb.cqz == 0) wb.cqz = q.value(9).toInt();
            if (wb.ituz == 0) wb.ituz = q.value(10).toInt();
            if (wb.state.isEmpty()) wb.state = q.value(13).toString();
        }
        if (!wb.bands.contains(band)) wb.bands << band;
        if (!wb.modes.contains(mode)) wb.modes << mode;
        if (wb.recent.size() < 5)
            wb.recent << WorkedEntry{on, band, mode, q.value(12).toString()};
        ++wb.count;
    }
    std::sort(wb.bands.begin(), wb.bands.end(), [&order](const QString& a, const QString& b) {
        return order.indexOf(a) < order.indexOf(b);
    });
    return wb;
}

LogDatabase::DxccWorked LogDatabase::dxccWorked(int dxcc) const
{
    DxccWorked w;
    if (dxcc <= 0)
        return w;
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("SELECT band, mode, submode FROM qso WHERE deleted = 0 AND dxcc = ?"));
    q.addBindValue(dxcc);
    if (!q.exec())
        return w;
    while (q.next()) {
        const QString band = q.value(0).toString();
        const QString mode = displayMode(q.value(1).toString(), q.value(2).toString());
        if (!w.bands.contains(band)) w.bands << band;
        if (!w.modes.contains(mode)) w.modes << mode;
        ++w.count;
    }
    return w;
}

namespace {

// Le caselle della griglia: una query sola, gia' raggruppata dal database, con
// le conferme accanto. Il gruppo del modo (CW, fonia, digitale) lo decide
// modes::groupFor, che e' lo stesso criterio dei diplomi.
QList<LogDatabase::BandModeSlot> slotsFrom(QSqlQuery& q)
{
    QHash<QString, LogDatabase::BandModeSlot> byKey;
    QStringList order;
    while (q.next()) {
        const QString band = q.value(0).toString();
        const QString group = modes::groupFor(displayMode(q.value(1).toString(), q.value(2).toString()));
        const QString key = band + QLatin1Char('|') + group;
        if (!byKey.contains(key)) {
            LogDatabase::BandModeSlot slot;
            slot.band = band;
            slot.group = group;
            byKey.insert(key, slot);
            order << key;
        }
        LogDatabase::BandModeSlot& slot = byKey[key];
        slot.count += q.value(3).toInt();
        slot.lotw    = slot.lotw    || q.value(4).toInt() > 0;
        slot.eqsl    = slot.eqsl    || q.value(5).toInt() > 0;
        slot.card    = slot.card    || q.value(6).toInt() > 0;
        slot.clublog = slot.clublog || q.value(7).toInt() > 0;
        slot.qrz     = slot.qrz     || q.value(8).toInt() > 0;
    }
    QList<LogDatabase::BandModeSlot> out;
    out.reserve(order.size());
    for (const QString& key : order)
        out << byKey.value(key);
    return out;
}

const char* kSlotColumns =
    "SELECT q.band, q.mode, q.submode, COUNT(DISTINCT q.id),"
    " MAX(CASE WHEN s.service = 'lotw'    AND s.rcvd = 'Y' THEN 1 ELSE 0 END),"
    " MAX(CASE WHEN s.service = 'eqsl'    AND s.rcvd = 'Y' THEN 1 ELSE 0 END),"
    " MAX(CASE WHEN s.service = 'card'    AND s.rcvd = 'Y' THEN 1 ELSE 0 END),"
    " MAX(CASE WHEN s.service = 'clublog' AND s.rcvd = 'Y' THEN 1 ELSE 0 END),"
    " MAX(CASE WHEN s.service = 'qrz'     AND s.rcvd = 'Y' THEN 1 ELSE 0 END)"
    " FROM qso q LEFT JOIN qsl_status s ON s.qso_id = q.id"
    " WHERE q.deleted = 0 AND ";

} // namespace

QList<LogDatabase::BandModeSlot> LogDatabase::bandModeSlotsForCall(const QString& call) const
{
    if (call.trimmed().isEmpty())
        return {};
    QSqlQuery q(connection());
    q.prepare(QLatin1String(kSlotColumns)
              + QStringLiteral("q.call = ? GROUP BY q.band, q.mode, q.submode"));
    q.addBindValue(call.trimmed().toUpper());
    if (!q.exec())
        return {};
    return slotsFrom(q);
}

QList<LogDatabase::BandModeSlot> LogDatabase::bandModeSlotsForDxcc(int dxcc) const
{
    if (dxcc <= 0)
        return {};
    QSqlQuery q(connection());
    q.prepare(QLatin1String(kSlotColumns)
              + QStringLiteral("q.dxcc = ? GROUP BY q.band, q.mode, q.submode"));
    q.addBindValue(dxcc);
    if (!q.exec())
        return {};
    return slotsFrom(q);
}

QVariantList LogDatabase::qsosForBandModeSlot(const QString& call, int dxcc, const QString& band,
                                             const QString& group, bool* ok) const
{
    if (ok) *ok = false;
    if ((dxcc <= 0 && call.trimmed().isEmpty()) || band.isEmpty()
        || (group != QLatin1String("CW") && group != QLatin1String("DATA") && group != QLatin1String("PHONE")))
        return {};
    QSqlQuery q(connection());
    q.prepare(QStringLiteral(
        "SELECT q.id, q.call, q.qso_datetime_on, q.band, q.mode, q.submode, "
        "GROUP_CONCAT(CASE WHEN s.rcvd = 'Y' AND s.service IN ('lotw','eqsl','card','clublog','qrz') "
        "THEN s.service END) FROM qso q LEFT JOIN qsl_status s ON s.qso_id = q.id "
        "WHERE q.deleted = 0 AND q.band = ? AND ")
        + (dxcc > 0 ? QStringLiteral("q.dxcc = ? ") : QStringLiteral("q.call = ? "))
        + QStringLiteral("GROUP BY q.id ORDER BY q.qso_datetime_on DESC, q.id DESC"));
    q.addBindValue(band);
    q.addBindValue(dxcc > 0 ? QVariant(dxcc) : QVariant(call.trimmed().toUpper()));
    if (!q.exec()) return {};
    QVariantList result;
    while (q.next()) {
        const QString mode = displayMode(q.value(4).toString(), q.value(5).toString());
        if (modes::groupFor(mode) != group) continue;
        result << QVariantMap{{QStringLiteral("id"), q.value(0)}, {QStringLiteral("call"), q.value(1)},
                              {QStringLiteral("date"), q.value(2)}, {QStringLiteral("band"), q.value(3)},
                              {QStringLiteral("mode"), mode}, {QStringLiteral("confirmed"), !q.value(6).toString().isEmpty()},
                              {QStringLiteral("services"), q.value(6)}};
    }
    if (ok) *ok = true;
    return result;
}

QJsonArray LogDatabase::workedRow(const QString& call, const QString& band, const QString& mode,
                                  const QString& submode, const QString& isoOn, const QString& grid, bool confirmed)
{
    return QJsonArray{call, band, displayMode(mode, submode),
                      isoOn.left(10).remove(QLatin1Char('-')), grid.left(4).toUpper(), confirmed ? 1 : 0};
}

// NOT INDEXED, nelle query che leggono tutto il log: SQLite prenderebbe un
// indice per avere le righe gia' in ordine, e poi salterebbe da una pagina
// all'altra del file per leggerle. Su un log da un milione una lettura in fila
// piu' un ordinamento e' tre-cinque volte piu' veloce.

QSet<qint64> LogDatabase::confirmedIds(bool lotw, bool card, bool eqsl) const
{
    QSet<qint64> out;
    QStringList services;
    if (lotw)
        services << QStringLiteral("'lotw'");
    if (card)
        services << QStringLiteral("'card'");
    if (eqsl)
        services << QStringLiteral("'eqsl'");
    if (services.isEmpty())
        return out;
    QSqlQuery q(connection());
    q.setForwardOnly(true);
    if (q.exec(QStringLiteral("SELECT DISTINCT qso_id FROM qsl_status WHERE rcvd = 'Y' AND service IN (%1)")
                   .arg(services.join(QLatin1Char(','))))) {
        while (q.next())
            out.insert(q.value(0).toLongLong());
    }
    return out;
}

QSet<qint64> LogDatabase::confirmedIds(const QString& service, QString* error) const
{
    if (error) error->clear();
    QSet<qint64> out;
    QSqlQuery q(connection());
    q.setForwardOnly(true);
    q.prepare(QStringLiteral("SELECT qso_id FROM qsl_status WHERE rcvd = 'Y' AND service = ?"));
    q.addBindValue(service);
    if (!q.exec()) { if (error) *error=q.lastError().text(); return out; }
    while (q.next()) out.insert(q.value(0).toLongLong());
    if (q.lastError().isValid()) { out.clear(); if (error) *error=q.lastError().text(); }
    return out;
}

QList<QJsonArray> LogDatabase::workedRows(bool confirmLotw, bool confirmCard, bool confirmEqsl) const
{
    decolog::StartupSpan trace("LogDatabase::workedRows");
    // Le conferme in una query sola: una sottoquery per ogni QSO, su un log da
    // un milione, erano venti secondi.
    QList<QJsonArray> rows;
    const QSet<qint64> confirmed = confirmedIds(confirmLotw, confirmCard, confirmEqsl);
    QSqlQuery q(connection());
    q.setForwardOnly(true);
    if (!q.exec(QStringLiteral("SELECT id, call, band, mode, IFNULL(submode, ''), qso_datetime_on, "
                               "IFNULL(gridsquare, '') FROM qso NOT INDEXED WHERE deleted = 0 ORDER BY qso_datetime_on")))
        return rows;
    while (q.next()) {
        rows << workedRow(q.value(1).toString(), q.value(2).toString(), q.value(3).toString(),
                          q.value(4).toString(), q.value(5).toString(), q.value(6).toString(),
                          confirmed.contains(q.value(0).toLongLong()));
    }
    return rows;
}

int LogDatabase::markAllDirty()
{
    QSqlQuery q(connection());
    if (!q.exec(QStringLiteral("UPDATE qso SET dirty = 1")))
        return 0;
    return q.numRowsAffected();
}

QList<qint64> LogDatabase::idsMissingCallbookData(int limit) const
{
    QList<qint64> ids;
    QSqlQuery q(connection());
    QString sql = QStringLiteral(
        "SELECT id FROM qso WHERE deleted = 0 AND IFNULL(gridsquare, '') = '' "
        "ORDER BY qso_datetime_on DESC");
    if (limit > 0)
        sql += QStringLiteral(" LIMIT %1").arg(limit);
    if (q.exec(sql)) {
        while (q.next())
            ids << q.value(0).toLongLong();
    }
    return ids;
}

QList<qint64> LogDatabase::idsWithDamagedText() const
{
    decolog::StartupSpan trace("LogDatabase::idsWithDamagedText");
    QList<qint64> ids;
    QSqlQuery q(connection());
    // Un '<' o il carattere di sostituzione dentro nome, QTH, indirizzo o note:
    // in un QSO scritto bene non ci stanno.
    if (q.exec(QStringLiteral(
            "SELECT id FROM qso WHERE deleted = 0 AND ("
            "  IFNULL(name, '') LIKE '%<%' OR IFNULL(qth, '') LIKE '%<%'"
            "  OR IFNULL(comment, '') LIKE '%<%' OR IFNULL(notes, '') LIKE '%<%'"
            "  OR IFNULL(country, '') LIKE '%<%'"
            "  OR IFNULL(name, '') LIKE '%' || CHAR(65533) || '%'"
            "  OR IFNULL(qth, '') LIKE '%' || CHAR(65533) || '%'"
            "  OR IFNULL(comment, '') LIKE '%' || CHAR(65533) || '%'"
            "  OR IFNULL(notes, '') LIKE '%' || CHAR(65533) || '%')"
            " ORDER BY id"))) {
        while (q.next())
            ids << q.value(0).toLongLong();
    }
    return ids;
}

RepairBatchResult LogDatabase::repairDamagedFields(const std::function<void(int, int)>& progress)
{
    const QList<qint64> ids = idsWithDamagedText();
    QSet<qint64> emptied;
    RepairBatchResult result;
    result.changes = runMutationBatches(*this, ids, [this, &emptied](qint64 id, QString& error) {
        auto record = this->record(id);
        const auto metadata = meta(id);
        if (!record || !metadata || metadata->deleted) return 0;
        bool changed = false, emptiedHere = false;
        for (const char* name : {"NAME", "QTH", "ADDRESS", "COMMENT", "NOTES", "COUNTRY", "QSL_VIA"}) {
            const QString old = record->value(QLatin1String(name));
            if (old.isEmpty()) continue;
            const QString clean = adif::repairTruncated(old);
            if (clean == old) continue;
            record->set(QLatin1String(name), clean);
            changed = true;
            emptiedHere |= clean.isEmpty();
        }
        if (!changed) return 0;
        const InsertResult saved = updateQso(id, *record, -1, QStringLiteral("repair"));
        if (saved.status != InsertResult::Status::Inserted) {
            error = QStringLiteral("QSO #%1: %2").arg(id).arg(saved.message);
            return -1;
        }
        if (emptiedHere) emptied.insert(id);
        return 1;
    }, progress);
    for (qint64 id : std::as_const(result.changes.changedIds)) {
        if (emptied.contains(id)) result.emptiedIds << id;
    }
    return result;
}

BulkEditResult LogDatabase::updateRecordsBatch(const QList<qint64>& ids, const QString& reason,
                                               const std::function<bool(qint64, AdifRecord&)>& change,
                                               const std::function<void(int, int)>& progress)
{
    return runMutationBatches(*this, ids, [this, &reason, &change](qint64 id, QString& error) {
        auto record = this->record(id);
        const auto metadata = meta(id);
        if (!record || !metadata || metadata->deleted || !change(id, *record)) return 0;
        const InsertResult saved = updateQso(id, *record, -1, reason);
        if (saved.status == InsertResult::Status::Inserted) return 1;
        error = QStringLiteral("QSO #%1: %2").arg(id).arg(saved.message);
        return -1;
    }, progress);
}

QList<qint64> LogDatabase::idsWithoutDxcc() const
{
    decolog::StartupSpan trace("LogDatabase::idsWithoutDxcc");
    QList<qint64> ids;
    QSqlQuery q(connection());
    if (q.exec(QStringLiteral("SELECT id FROM qso WHERE deleted = 0 AND (dxcc IS NULL OR dxcc = 0)"))) {
        while (q.next())
            ids << q.value(0).toLongLong();
    }
    return ids;
}

bool LogDatabase::isFirstFt2Dxcc(qint64 id) const
{
    QSqlQuery q(connection());
    q.prepare(QStringLiteral(
        "SELECT q.dxcc, (SELECT COUNT(*) FROM qso o WHERE o.deleted = 0 AND o.submode = 'FT2' "
        "AND o.dxcc = q.dxcc AND o.id <> q.id AND (o.qso_datetime_on < q.qso_datetime_on "
        "OR (o.qso_datetime_on = q.qso_datetime_on AND o.id < q.id))) "
        "FROM qso q WHERE q.id = ? AND q.submode = 'FT2'"));
    q.addBindValue(id);
    if (!q.exec() || !q.next() || q.value(0).isNull())
        return false;
    return q.value(1).toInt() == 0;
}

Ft2Award LogDatabase::ft2Award() const
{
    decolog::StartupSpan trace("LogDatabase::ft2Award");
    Ft2Award a;
    QSqlQuery q(connection());
    const QString ft2 = QStringLiteral("FROM qso WHERE deleted = 0 AND submode = 'FT2'");
    const QString lotw = QStringLiteral(
        " AND EXISTS (SELECT 1 FROM qsl_status s WHERE s.qso_id = qso.id AND s.service = 'lotw' AND s.rcvd = 'Y')");
    auto scalar = [&q](const QString& sql) {
        return q.exec(sql) && q.next() ? q.value(0).toInt() : 0;
    };
    a.qsos = scalar(QStringLiteral("SELECT COUNT(*) ") + ft2);
    a.dxccWorked = scalar(QStringLiteral("SELECT COUNT(DISTINCT dxcc) ") + ft2 + QStringLiteral(" AND dxcc > 0"));
    a.dxccConfirmed = scalar(QStringLiteral("SELECT COUNT(DISTINCT dxcc) ") + ft2 + QStringLiteral(" AND dxcc > 0") + lotw);
    const QString grid = QStringLiteral("SELECT COUNT(DISTINCT UPPER(SUBSTR(gridsquare, 1, 4))) ");
    const QString hasGrid = QStringLiteral(" AND LENGTH(gridsquare) >= 4");
    a.gridsWorked = scalar(grid + ft2 + hasGrid);
    a.gridsConfirmed = scalar(grid + ft2 + hasGrid + lotw);
    return a;
}

QList<CountRow> LogDatabase::countByBand() const
{
    decolog::StartupSpan trace("LogDatabase::countByBand");
    QList<CountRow> out;
    QSqlQuery q(connection());
    if (q.exec(QStringLiteral("SELECT band, COUNT(*) FROM qso NOT INDEXED WHERE deleted = 0 GROUP BY band"))) {
        while (q.next())
            out << CountRow{q.value(0).toString(), q.value(1).toInt()};
    }
    const QStringList order = bands::all();
    std::sort(out.begin(), out.end(), [&order](const CountRow& a, const CountRow& b) {
        return order.indexOf(a.key) < order.indexOf(b.key);
    });
    return out;
}

QStringList LogDatabase::bandsInLog() const
{
    decolog::StartupSpan trace("LogDatabase::bandsInLog");
    QStringList out;
    QSqlQuery q(connection());
    if (q.exec(QStringLiteral("SELECT DISTINCT band FROM qso WHERE IFNULL(band, '') <> ''"))) {
        while (q.next())
            out << q.value(0).toString();
    }
    const QStringList order = bands::all();
    std::sort(out.begin(), out.end(), [&order](const QString& a, const QString& b) {
        const qsizetype ia = order.indexOf(a), ib = order.indexOf(b);
        if (ia != ib)
            return (ia < 0 ? order.size() : ia) < (ib < 0 ? order.size() : ib);
        return a < b;
    });
    return out;
}

QStringList LogDatabase::modesInLog() const
{
    decolog::StartupSpan trace("LogDatabase::modesInLog");
    QStringList out;
    QSqlQuery q(connection());
    if (q.exec(QStringLiteral("SELECT DISTINCT mode, IFNULL(submode, '') FROM qso"))) {
        while (q.next()) {
            const QString m = displayMode(q.value(0).toString(), q.value(1).toString());
            if (!m.isEmpty() && !out.contains(m))
                out << m;
        }
    }
    // I modi di sempre prima, nell'ordine in cui si usano; gli altri dopo.
    static const QStringList common{QStringLiteral("FT8"), QStringLiteral("FT4"), QStringLiteral("FT2"),
                                    QStringLiteral("CW"), QStringLiteral("SSB"), QStringLiteral("RTTY"),
                                    QStringLiteral("FM"), QStringLiteral("AM"), QStringLiteral("JT65"),
                                    QStringLiteral("PSK31")};
    std::sort(out.begin(), out.end(), [](const QString& a, const QString& b) {
        const qsizetype ia = common.indexOf(a), ib = common.indexOf(b);
        if (ia != ib)
            return (ia < 0 ? common.size() : ia) < (ib < 0 ? common.size() : ib);
        return a < b;
    });
    return out;
}

QList<CountRow> LogDatabase::countByMode() const
{
    decolog::StartupSpan trace("LogDatabase::countByMode");
    QList<CountRow> out;
    QSqlQuery q(connection());
    if (q.exec(QStringLiteral(
            "SELECT CASE WHEN IFNULL(submode, '') = '' OR mode = 'SSB' THEN mode ELSE submode END AS m, COUNT(*) AS n "
            "FROM qso NOT INDEXED WHERE deleted = 0 GROUP BY m ORDER BY n DESC"))) {
        while (q.next())
            out << CountRow{q.value(0).toString(), q.value(1).toInt()};
    }
    return out;
}

QList<CountRow> LogDatabase::countByDxcc() const
{
    QList<CountRow> out;
    QSqlQuery q(connection());
    if (q.exec(QStringLiteral(
            "SELECT dxcc, COUNT(*) AS n FROM qso NOT INDEXED WHERE deleted = 0 AND dxcc > 0 GROUP BY dxcc ORDER BY n DESC, dxcc"))) {
        while (q.next())
            out << CountRow{q.value(0).toString(), q.value(1).toInt()};
    }
    return out;
}

namespace {

// Le condizioni comuni alle statistiche: modo (FT2 e' un sottomodo), banda, anno.
QString statsWhere(const StatsFilter& f, QVariantList& binds)
{
    QString where = QStringLiteral("deleted = 0");
    if (!f.mode.isEmpty()) {
        where += QStringLiteral(" AND (CASE WHEN IFNULL(submode, '') = '' OR mode = 'SSB' THEN mode ELSE submode END) = ?");
        binds << f.mode.toUpper();
    }
    if (!f.band.isEmpty()) {
        where += QStringLiteral(" AND band = ?");
        binds << f.band.toLower();
    }
    if (f.year > 0) {
        where += QStringLiteral(" AND SUBSTR(qso_datetime_on, 1, 4) = ?");
        binds << QString::number(f.year);
    }
    return where;
}

QList<CountRow> groupedCount(const QSqlDatabase& db, const QString& expression, const StatsFilter& filter,
                             const QString& order, int limit = 0)
{
    QList<CountRow> out;
    QVariantList binds;
    const QString where = statsWhere(filter, binds);
    QString sql = QStringLiteral("SELECT %1 AS k, COUNT(*) AS n FROM qso NOT INDEXED WHERE %2 AND k IS NOT NULL AND k <> '' "
                                 "GROUP BY k ORDER BY %3").arg(expression, where, order);
    if (limit > 0)
        sql += QStringLiteral(" LIMIT %1").arg(limit);
    QSqlQuery q(db);
    q.setForwardOnly(true);
    q.prepare(sql);
    for (const QVariant& b : binds)
        q.addBindValue(b);
    if (!q.exec())
        return out;
    while (q.next())
        out << CountRow{q.value(0).toString(), q.value(1).toInt()};
    return out;
}

} // namespace

QList<CountRow> LogDatabase::countByEntity(const StatsFilter& filter, int limit) const
{
    return groupedCount(connection(), QStringLiteral("country"), filter, QStringLiteral("n DESC, k"), limit);
}

QList<CountRow> LogDatabase::countByCall(const StatsFilter& filter, int limit) const
{
    return groupedCount(connection(), QStringLiteral("call"), filter, QStringLiteral("n DESC, k"), limit);
}

QList<QVariantMap> LogDatabase::bandByMode(const StatsFilter& filter) const
{
    QList<QVariantMap> out;
    QVariantList binds;
    const QString where = statsWhere(filter, binds);
    QSqlQuery q(connection());
    q.setForwardOnly(true);
    q.prepare(QStringLiteral("SELECT band, CASE WHEN IFNULL(submode, '') = '' OR mode = 'SSB' THEN mode ELSE submode END AS m, "
                             "COUNT(*) FROM qso NOT INDEXED WHERE %1 AND band <> '' GROUP BY band, m").arg(where));
    for (const QVariant& b : binds)
        q.addBindValue(b);
    if (!q.exec())
        return out;
    while (q.next())
        out << QVariantMap{{QStringLiteral("band"), q.value(0).toString()},
                           {QStringLiteral("mode"), q.value(1).toString()},
                           {QStringLiteral("count"), q.value(2).toInt()}};
    return out;
}

QList<QVariantMap> LogDatabase::awardProgress(const StatsFilter& filter) const
{
    QList<QVariantMap> out;
    StatsFilter all = filter;
    all.year = 0;       // la crescita si vede su tutti gli anni
    QVariantList binds;
    const QString where = statsWhere(all, binds);
    QSqlQuery q(connection());
    q.setForwardOnly(true);
    q.prepare(QStringLiteral(
        "SELECT SUBSTR(qso_datetime_on, 1, 4), IFNULL(dxcc, 0), IFNULL(cqz, 0), UPPER(SUBSTR(IFNULL(gridsquare, ''), 1, 4)), "
        "EXISTS (SELECT 1 FROM qsl_status s WHERE s.qso_id = qso.id AND s.rcvd = 'Y' AND s.service IN ('lotw', 'card')), "
        "LOWER(IFNULL(band, '')) "
        "FROM qso NOT INDEXED WHERE %1 ORDER BY qso_datetime_on").arg(where));
    for (const QVariant& b : binds)
        q.addBindValue(b);
    if (!q.exec())
        return out;
    QSet<int> dxcc;
    QSet<int> confirmed;
    QSet<int> zones;
    QSet<QString> grids;
    QString year;
    int qsos = 0;
    auto flush = [&] {
        if (year.isEmpty())
            return;
        out << QVariantMap{{QStringLiteral("year"), year},
                           {QStringLiteral("dxcc"), int(dxcc.size())},
                           {QStringLiteral("dxccConfirmed"), int(confirmed.size())},
                           {QStringLiteral("zones"), int(zones.size())},
                           {QStringLiteral("grids"), int(grids.size())},
                           {QStringLiteral("qsos"), qsos}};
    };
    static const QRegularExpression gridRe(QStringLiteral("^[A-R]{2}[0-9]{2}$"));
    while (q.next()) {
        const QString y = q.value(0).toString();
        if (y != year) {
            flush();
            year = y;
        }
        ++qsos;
        // Il DXCC: per l'ARRL i 60 metri non valgono, e si tolgono se
        // l'operatore ha scelto il conto ufficiale.
        if (const int d = q.value(1).toInt(); d > 0 && (all.count60m || q.value(5).toString() != QLatin1String("60m"))) {
            dxcc.insert(d);
            if (q.value(4).toBool())
                confirmed.insert(d);
        }
        if (const int z = q.value(2).toInt(); z > 0 && z <= 40)
            zones.insert(z);
        const QString g = q.value(3).toString();
        if (gridRe.match(g).hasMatch())
            grids.insert(g);
    }
    flush();
    return out;
}

QList<CountRow> LogDatabase::countByYear(const StatsFilter& filter) const
{
    return groupedCount(connection(), QStringLiteral("SUBSTR(qso_datetime_on, 1, 4)"), filter, QStringLiteral("k"));
}

QList<CountRow> LogDatabase::countByMonth(int months, const StatsFilter& filter) const
{
    QList<CountRow> all = groupedCount(connection(), QStringLiteral("SUBSTR(qso_datetime_on, 1, 7)"), filter,
                                       QStringLiteral("k DESC"), months);
    std::reverse(all.begin(), all.end());
    return all;
}

QList<CountRow> LogDatabase::countByHour(const StatsFilter& filter) const
{
    return groupedCount(connection(), QStringLiteral("SUBSTR(qso_datetime_on, 12, 2)"), filter, QStringLiteral("k"));
}

QList<CountRow> LogDatabase::countByContinent(const StatsFilter& filter) const
{
    return groupedCount(connection(), QStringLiteral("cont"), filter, QStringLiteral("n DESC"));
}

QList<CountRow> LogDatabase::countByBand(const StatsFilter& filter) const
{
    QList<CountRow> out = groupedCount(connection(), QStringLiteral("band"), filter, QStringLiteral("n DESC"));
    const QStringList order = bands::all();
    std::sort(out.begin(), out.end(), [&order](const CountRow& a, const CountRow& b) {
        return order.indexOf(a.key) < order.indexOf(b.key);
    });
    return out;
}

QList<CountRow> LogDatabase::countByMode(const StatsFilter& filter) const
{
    return groupedCount(connection(),
                        QStringLiteral("CASE WHEN IFNULL(submode, '') = '' OR mode = 'SSB' THEN mode ELSE submode END"),
                        filter, QStringLiteral("n DESC"));
}

QList<QVariantMap> LogDatabase::bandByHour(const StatsFilter& filter) const
{
    QList<QVariantMap> out;
    QVariantList binds;
    const QString where = statsWhere(filter, binds);
    QSqlQuery q(connection());
    q.setForwardOnly(true);
    q.prepare(QStringLiteral("SELECT band, CAST(SUBSTR(qso_datetime_on, 12, 2) AS INTEGER) AS h, COUNT(*) "
                             "FROM qso NOT INDEXED WHERE %1 AND band <> '' GROUP BY band, h").arg(where));
    for (const QVariant& b : binds)
        q.addBindValue(b);
    if (!q.exec())
        return out;
    while (q.next()) {
        out << QVariantMap{{QStringLiteral("band"), q.value(0).toString()},
                           {QStringLiteral("hour"), q.value(1).toInt()},
                           {QStringLiteral("count"), q.value(2).toInt()}};
    }
    return out;
}

QVariantMap LogDatabase::statsSummary(const StatsFilter& filter) const
{
    decolog::StartupSpan trace("LogDatabase::statsSummary");
    QVariantMap out;
    QVariantList binds;
    const QString where = statsWhere(filter, binds);
    QSqlQuery q(connection());
    q.prepare(QStringLiteral(
        "SELECT COUNT(*), COUNT(DISTINCT call), COUNT(DISTINCT CASE WHEN dxcc > 0 THEN dxcc END), "
        "MIN(qso_datetime_on), MAX(qso_datetime_on), "
        "COUNT(DISTINCT UPPER(SUBSTR(gridsquare, 1, 4))) FROM qso NOT INDEXED WHERE %1").arg(where));
    for (const QVariant& b : binds)
        q.addBindValue(b);
    if (q.exec() && q.next()) {
        out.insert(QStringLiteral("qsos"), q.value(0).toInt());
        out.insert(QStringLiteral("calls"), q.value(1).toInt());
        out.insert(QStringLiteral("dxcc"), q.value(2).toInt());
        out.insert(QStringLiteral("first"), q.value(3).toString().left(10));
        out.insert(QStringLiteral("last"), q.value(4).toString().left(10));
        out.insert(QStringLiteral("grids"), q.value(5).toInt());
    }

    // Il giorno con piu' QSO e l'ora piu' produttiva: sono quelli che si raccontano.
    const QList<CountRow> days = groupedCount(connection(), QStringLiteral("SUBSTR(qso_datetime_on, 1, 10)"),
                                              filter, QStringLiteral("n DESC"), 1);
    if (!days.isEmpty()) {
        out.insert(QStringLiteral("bestDay"), days.first().key);
        out.insert(QStringLiteral("bestDayCount"), days.first().count);
    }
    const QList<CountRow> hours = groupedCount(connection(), QStringLiteral("SUBSTR(qso_datetime_on, 12, 2)"),
                                               filter, QStringLiteral("n DESC"), 1);
    if (!hours.isEmpty()) {
        out.insert(QStringLiteral("bestHour"), hours.first().key);
        out.insert(QStringLiteral("bestHourCount"), hours.first().count);
    }
    return out;
}

QStringList LogDatabase::yearsInLog() const
{
    decolog::StartupSpan trace("LogDatabase::yearsInLog");
    QStringList out;
    QSqlQuery q(connection());
    if (q.exec(QStringLiteral("SELECT DISTINCT SUBSTR(qso_datetime_on, 1, 4) AS y FROM qso NOT INDEXED WHERE deleted = 0 "
                              "ORDER BY y DESC"))) {
        while (q.next())
            out << q.value(0).toString();
    }
    return out;
}

QList<QVariantMap> LogDatabase::qslSummary() const
{
    decolog::StartupSpan trace("LogDatabase::qslSummary");
    QList<QVariantMap> out;
    for (const auto& f : kQslFields) {
        QSqlQuery q(connection());
        q.prepare(QStringLiteral(
            "SELECT SUM(sent IN ('R','Q')), SUM(sent = 'Y'), SUM(rcvd = 'Y'), SUM(IFNULL(last_error, '') <> '') "
            "FROM qsl_status s JOIN qso ON qso.id = s.qso_id WHERE qso.deleted = 0 AND s.service = ?"));
        q.addBindValue(QLatin1String(f.service));
        QVariantMap row{{QStringLiteral("service"), QLatin1String(f.service)}};
        if (q.exec() && q.next()) {
            row[QStringLiteral("queued")] = q.value(0).toInt();
            row[QStringLiteral("sent")] = q.value(1).toInt();
            row[QStringLiteral("confirmed")] = q.value(2).toInt();
            row[QStringLiteral("errors")] = q.value(3).toInt();
        }
        out << row;
    }
    return out;
}

QStringList LogDatabase::workedGrids(int limit) const
{
    decolog::StartupSpan trace("LogDatabase::workedGrids");
    QStringList out;
    QSqlQuery q(connection());
    q.prepare(QStringLiteral(
        "SELECT DISTINCT UPPER(SUBSTR(gridsquare, 1, 4)) FROM qso WHERE deleted = 0 "
        "AND LENGTH(gridsquare) >= 4 LIMIT ?"));
    q.addBindValue(limit);
    if (q.exec()) {
        while (q.next())
            out << q.value(0).toString();
    }
    return out;
}

// ── Invio QSL ─────────────────────────────────────────────────────────────────

bool LogDatabase::setCardState(qint64 id, const QslState& state)
{
    QslState card = state;
    card.service = QStringLiteral("card");
    return writeQslState(id, card, true);
}

qint64 LogDatabase::addQslAttachment(const QByteArray& data, const QString& filename, const QString& mime,
                                      const QList<qint64>& qsoIds, QslAttachmentError* error)
{
    if (error) *error=QslAttachmentError::StorageFailure;
    if (data.isEmpty() || qsoIds.isEmpty())
        return 0;
    const QString hash = QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
    QSqlDatabase db = connection();
    QSqlQuery scope(db);
    if (!scope.exec(QStringLiteral("SAVEPOINT add_qsl_attachment"))) return 0;
    const auto fail=[&db] { QSqlQuery rollback(db); rollback.exec(QStringLiteral("ROLLBACK TO SAVEPOINT add_qsl_attachment"));
                            rollback.exec(QStringLiteral("RELEASE SAVEPOINT add_qsl_attachment")); return qint64(0); };
    QSet<qint64> checked;
    QSqlQuery qso(db); qso.prepare(QStringLiteral("SELECT 1 FROM qso WHERE id=? AND deleted=0"));
    for (const qint64 qsoId : qsoIds) {
        if (qsoId<=0 || checked.contains(qsoId)) { if (error) *error=QslAttachmentError::QsoUnavailable; return fail(); }
        checked.insert(qsoId); qso.bindValue(0,qsoId);
        if (!qso.exec()) return fail();
        if (!qso.next()) { if (error) *error=QslAttachmentError::QsoUnavailable; return fail(); }
        qso.finish();
    }
    QSqlQuery find(db);
    find.prepare(QStringLiteral("SELECT id,size,data FROM qsl_attachment WHERE sha256 = ?"));
    find.addBindValue(hash);
    qint64 id = 0;
    if (!find.exec()) return fail();
    if (find.next()) {
        if (find.value(1).toLongLong()!=data.size() || find.value(2).toByteArray()!=data) {
            if (error) *error=QslAttachmentError::InconsistentExisting;
            return fail();
        }
        id = find.value(0).toLongLong();
    } else {
        if (find.lastError().isValid()) return fail();
        QSqlQuery insert(db);
        insert.prepare(QStringLiteral("INSERT INTO qsl_attachment (sha256, filename, mime, size, data, created_at) VALUES (?, ?, ?, ?, ?, ?)"));
        insert.addBindValue(hash);
        insert.addBindValue(filename.trimmed().isEmpty() ? QStringLiteral("qsl") : filename.trimmed());
        insert.addBindValue(mime.trimmed().isEmpty() ? QStringLiteral("application/octet-stream") : mime.trimmed());
        insert.addBindValue(data.size());
        insert.addBindValue(data);
        insert.addBindValue(nowIso());
        if (!insert.exec()) return fail();
        id = insert.lastInsertId().toLongLong();
    }
    QSqlQuery link(db);
    link.prepare(QStringLiteral("INSERT INTO qsl_attachment_qso (attachment_id, qso_id) VALUES (?, ?) "
                                "ON CONFLICT(attachment_id,qso_id) DO UPDATE SET link_revision=link_revision+1"));
    for (const qint64 qsoId : qsoIds) {
        link.bindValue(0, id);
        link.bindValue(1, qsoId);
        if (!link.exec()) return fail();
    }
    if (!scope.exec(QStringLiteral("RELEASE SAVEPOINT add_qsl_attachment"))) return fail();
    if (error) *error=QslAttachmentError::None;
    return id;
}

QList<QslAttachment> LogDatabase::qslAttachments(qint64 qsoId) const
{
    QList<QslAttachment> out;
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("SELECT a.id, a.sha256, a.filename, a.mime, a.size, a.created_at FROM qsl_attachment a "
                             "JOIN qsl_attachment_qso x ON x.attachment_id = a.id WHERE x.qso_id = ? ORDER BY a.created_at, a.id"));
    q.addBindValue(qsoId);
    if (!q.exec())
        return out;
    while (q.next())
        out << QslAttachment{q.value(0).toLongLong(), q.value(1).toString(), q.value(2).toString(),
                              q.value(3).toString(), q.value(4).toLongLong(), q.value(5).toString()};
    return out;
}

QByteArray LogDatabase::qslAttachmentData(qint64 attachmentId, QslAttachmentError* error) const
{
    if (error) *error=QslAttachmentError::StorageFailure;
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("SELECT data,size,sha256 FROM qsl_attachment WHERE id = ?"));
    q.addBindValue(attachmentId);
    if (!q.exec()) return {};
    if (!q.next()) { if (error) *error=q.lastError().isValid() ? QslAttachmentError::StorageFailure : QslAttachmentError::AttachmentNotFound; return {}; }
    const QByteArray data=q.value(0).toByteArray();
    const QByteArray actual=QCryptographicHash::hash(data,QCryptographicHash::Sha256).toHex();
    if (data.isEmpty() || q.value(1).toLongLong()!=data.size() || actual.compare(q.value(2).toByteArray(),Qt::CaseInsensitive)!=0) {
        if (error) *error=QslAttachmentError::InconsistentExisting;
        return {};
    }
    if (error) *error=QslAttachmentError::None;
    return data;
}

bool LogDatabase::setQslState(qint64 id, const QslState& st)
{
    return writeQslState(id, st, false);
}

bool LogDatabase::writeQslState(qint64 id, const QslState& st, bool includeReceived)
{
    QSqlDatabase db = connection();
    const bool ownTransaction = db.transaction();
    QSqlQuery q(db);
    q.prepare(QStringLiteral(
        "INSERT INTO qsl_status (qso_id, service, sent, sent_date, rcvd, rcvd_date, remote_id, last_error, via) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(qso_id, service) DO UPDATE SET sent = excluded.sent, sent_date = excluded.sent_date, "
        "remote_id = COALESCE(excluded.remote_id, qsl_status.remote_id), last_error = excluded.last_error, "
        "via = COALESCE(excluded.via, qsl_status.via)")
        + (includeReceived ? QStringLiteral(", rcvd = excluded.rcvd, rcvd_date = excluded.rcvd_date")
                           : QString()));
    auto nullable = [](const QString& v) { return v.isEmpty() ? QVariant() : QVariant(v); };
    q.addBindValue(id);
    q.addBindValue(st.service);
    q.addBindValue(st.sent.isEmpty() ? QStringLiteral("N") : st.sent);
    q.addBindValue(nullable(st.sentDate));
    q.addBindValue(st.rcvd.isEmpty() ? QStringLiteral("N") : st.rcvd);
    q.addBindValue(nullable(st.rcvdDate));
    q.addBindValue(nullable(st.remoteId));
    q.addBindValue(nullable(st.lastError));
    q.addBindValue(nullable(st.via));
    if (!q.exec()) {
        m_lastError = q.lastError().text();
        if (ownTransaction)
            db.rollback();
        return false;
    }
    // Il QSO e' cambiato per il cloud, ma non e' una revisione nuova.
    QSqlQuery u(db);
    u.prepare(QStringLiteral("UPDATE qso SET dirty = 1, updated_at = ? WHERE id = ?"));
    u.addBindValue(nowIso());
    u.addBindValue(id);
    if (!u.exec()) {
        m_lastError = u.lastError().text();
        if (ownTransaction) db.rollback();
        return false;
    }
    if (ownTransaction && !db.commit()) {
        m_lastError = db.lastError().text();
        db.rollback();
        return false;
    }
    return true;
}

QList<qint64> LogDatabase::qsosToUpload(const QString& service, int limit, const QDate& since) const
{
    decolog::StartupSpan trace("LogDatabase::qsosToUpload");
    QList<qint64> ids;
    QSqlQuery q(connection());
    q.setForwardOnly(true);
    q.prepare(QStringLiteral(
        "SELECT qso.id FROM qso NOT INDEXED LEFT JOIN qsl_status s ON s.qso_id = qso.id AND s.service = ? "
        "WHERE qso.deleted = 0 AND (s.sent IS NULL OR s.sent IN ('N', 'R', 'Q', 'D')) ")
        + (since.isValid() ? QStringLiteral("AND (qso.qso_datetime_on >= ? OR IFNULL(s.remote_id, '') <> '') ")
                           : QString())
        + QStringLiteral("ORDER BY qso.qso_datetime_on, qso.id") + (limit > 0 ? QStringLiteral(" LIMIT ?") : QString()));
    q.addBindValue(service);
    if (since.isValid())
        q.addBindValue(since.toString(Qt::ISODate));
    if (limit > 0)
        q.addBindValue(limit);
    if (!q.exec())
        return ids;
    while (q.next())
        ids << q.value(0).toLongLong();
    return ids;
}

int LogDatabase::uploadPendingCount(const QString& service, const QDate& since) const
{
    decolog::StartupSpan trace("LogDatabase::uploadPendingCount");
    QSqlQuery q(connection());
    if (!since.isValid()) {
        // Tutti i QSO meno quelli gia' andati: si contano solo le righe del
        // servizio, non si passa tutto il log. Su un milione di QSO, da sei
        // secondi a un decimo — e la pagina QSL lo chiede per ogni servizio.
        q.prepare(QStringLiteral(
            "SELECT (SELECT COUNT(*) FROM qso WHERE deleted = 0) - "
            "(SELECT COUNT(*) FROM qsl_status s JOIN qso ON qso.id = s.qso_id "
            " WHERE s.service = ? AND qso.deleted = 0 AND s.sent NOT IN ('N', 'R', 'Q', 'D'))"));
        q.addBindValue(service);
    } else {
        q.prepare(QStringLiteral(
            "SELECT COUNT(*) FROM qso NOT INDEXED LEFT JOIN qsl_status s ON s.qso_id = qso.id AND s.service = ? "
            "WHERE qso.deleted = 0 AND (s.sent IS NULL OR s.sent IN ('N', 'R', 'Q', 'D')) "
            "AND (qso.qso_datetime_on >= ? OR IFNULL(s.remote_id, '') <> '')"));
        q.addBindValue(service);
        q.addBindValue(since.toString(Qt::ISODate));
    }
    const int toSend = q.exec() && q.next() ? q.value(0).toInt() : 0;
    return toSend + static_cast<int>(remoteDeletions(service).size());
}

QStringList LogDatabase::editableServices()
{
    return {QStringLiteral("crx")};
}

bool LogDatabase::queueRemoteEdit(qint64 id)
{
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("UPDATE qsl_status SET sent = 'R' WHERE qso_id = ? AND sent = 'Y' "
                             "AND IFNULL(remote_id, '') <> '' AND service IN ('%1')").arg(editableServices().join(QStringLiteral("','"))));
    q.addBindValue(id);
    if (!q.exec()) {
        m_lastError = q.lastError().text();
        return false;
    }
    return true;
}

QStringList LogDatabase::markSentForResend(qint64 id)
{
    // Gli stessi servizi della colonna QSL del log; la cartolina e CRX hanno altre vie.
    const QString where = QStringLiteral("qso_id = ? AND sent = 'Y' AND IFNULL(rcvd, '') <> 'Y' "
                                         "AND service IN ('lotw', 'qrz', 'clublog', 'hrdlog', 'eqsl')");
    QStringList touched;
    QSqlQuery s(connection());
    s.prepare(QStringLiteral("SELECT service FROM qsl_status WHERE %1 ORDER BY service").arg(where));
    s.addBindValue(id);
    if (s.exec()) {
        while (s.next())
            touched << s.value(0).toString();
    }
    if (touched.isEmpty())
        return {};
    // Il remote_id resta: se il servizio ne ha uno, tiene il QSO fra i da-mandare anche
    // quando e' piu' vecchio del «da quel giorno».
    QSqlQuery u(connection());
    u.prepare(QStringLiteral("UPDATE qsl_status SET sent = 'R', sent_date = NULL, last_error = NULL WHERE %1").arg(where));
    u.addBindValue(id);
    u.exec();
    return touched;
}

QList<QPair<qint64, QString>> LogDatabase::remoteDeletions(const QString& service) const
{
    QList<QPair<qint64, QString>> out;
    QSqlQuery q(connection());
    q.setForwardOnly(true);
    q.prepare(QStringLiteral(
        "SELECT s.qso_id, s.remote_id FROM qsl_status s JOIN qso ON qso.id = s.qso_id "
        "WHERE s.service = ? AND s.sent = 'D' AND qso.deleted = 1 AND IFNULL(s.remote_id, '') <> '' "
        "ORDER BY s.qso_id"));
    q.addBindValue(service);
    if (!q.exec())
        return out;
    while (q.next())
        out.append({q.value(0).toLongLong(), q.value(1).toString()});
    return out;
}

bool LogDatabase::forgetRemote(qint64 id, const QString& service)
{
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("UPDATE qsl_status SET sent = 'N', sent_date = NULL, remote_id = NULL, "
                             "last_error = NULL WHERE qso_id = ? AND service = ?"));
    q.addBindValue(id);
    q.addBindValue(service);
    return q.exec();
}

// ── Sync con DecoDXLog Cloud ────────────────────────────────────────────────────

QList<qint64> LogDatabase::dirtyQsos(int limit) const
{
    QList<qint64> ids;
    QSqlQuery q(connection());
    q.setForwardOnly(true);
    q.prepare(QStringLiteral("SELECT id FROM qso WHERE dirty = 1 ORDER BY updated_at, id")
              + (limit > 0 ? QStringLiteral(" LIMIT ?") : QString()));
    if (limit > 0)
        q.addBindValue(limit);
    if (!q.exec())
        return ids;
    while (q.next())
        ids << q.value(0).toLongLong();
    return ids;
}

qint64 LogDatabase::idForUuid(const QString& uuid) const
{
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("SELECT id FROM qso WHERE uuid = ?"));
    q.addBindValue(uuid);
    return q.exec() && q.next() ? q.value(0).toLongLong() : 0;
}

QVariantMap LogDatabase::syncRecord(qint64 id) const
{
    const auto m = meta(id);
    const auto r = record(id);
    if (!m || !r)
        return {};

    QVariantMap fields;
    for (const auto& f : r->fields())
        fields.insert(f.name, f.value);

    QSqlQuery q(connection());
    q.prepare(QStringLiteral(
        "SELECT call, band, mode, submode, qso_datetime_on FROM qso WHERE id = ?"));
    q.addBindValue(id);
    QString call;
    QString band;
    QString mode;
    QString submode;
    QString on;
    if (q.exec() && q.next()) {
        call = q.value(0).toString();
        band = q.value(1).toString();
        mode = q.value(2).toString();
        submode = q.value(3).toString();
        on = q.value(4).toString();
    }

    return QVariantMap{
        {QStringLiteral("uuid"), m->uuid},
        {QStringLiteral("revision"), m->revision},
        {QStringLiteral("deleted"), m->deleted},
        // L'ora scritta a mano e' approssimativa: il server allarga la finestra.
        {QStringLiteral("manual"), m->source == QLatin1String("manual")},
        {QStringLiteral("call"), call},
        {QStringLiteral("band"), band},
        {QStringLiteral("mode"), mode},
        {QStringLiteral("submode"), submode},
        {QStringLiteral("startedAt"), on},
        {QStringLiteral("fields"), fields},
    };
}

bool LogDatabase::markSynced(qint64 id, int revision)
{
    QSqlQuery q(connection());
    if (revision > 0) {
        q.prepare(QStringLiteral("UPDATE qso SET dirty = 0, revision = ? WHERE id = ?"));
        q.addBindValue(revision);
    } else {
        q.prepare(QStringLiteral("UPDATE qso SET dirty = 0 WHERE id = ?"));
    }
    q.addBindValue(id);
    return q.exec();
}

bool LogDatabase::acknowledgeCloudPush(const LogSessionToken& token, qint64 id, const QString& uuid, int sentRevision,
                                       int serverRevision, const QString& duplicateUuid, const QVariantMap& sentRecord)
{
    if (id<=0 || uuid.isEmpty() || sentRevision<=0 || sentRecord.isEmpty() || !matchesSessionToken(token)) return false;
    QSqlDatabase db=connection(); QSqlQuery begin(db);
    if (!begin.exec(QStringLiteral("BEGIN IMMEDIATE"))) return false;
    const auto current=meta(id);
    if (!matchesSessionToken(token) || !current || current->uuid!=uuid || current->revision!=sentRevision ||
        syncRecord(id)!=sentRecord) {
        db.rollback(); return false;
    }
    const bool ok=duplicateUuid.isEmpty() ? markSynced(id,serverRevision) : adoptUuid(id,duplicateUuid);
    if (!ok || !matchesSessionToken(token) || !db.commit()) { db.rollback(); return false; }
    return true;
}

bool LogDatabase::adoptUuid(qint64 id, const QString& serverUuid)
{
    if (serverUuid.isEmpty())
        return false;
    const qint64 existing = idForUuid(serverUuid);
    if (existing == id)
        return markSynced(id, 0);
    if (existing > 0) {
        // Quel collegamento e' gia' qui sotto l'uuid del server: questo e' un
        // doppione locale, e si toglie di mezzo com'e' d'uso, in morbido.
        if (!softDeleteQso(id)) return false;
        QSqlQuery q(connection());
        q.prepare(QStringLiteral("UPDATE qso SET dirty = 0 WHERE id = ?"));
        q.addBindValue(id);
        return q.exec();
    }
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("UPDATE qso SET uuid = ?, dirty = 0 WHERE id = ?"));
    q.addBindValue(serverUuid);
    q.addBindValue(id);
    return q.exec();
}

LogDatabase::RemoteResult LogDatabase::applyRemote(const QVariantMap& remote)
{
    const QString uuid = remote.value(QStringLiteral("uuid")).toString();
    if (uuid.isEmpty())
        return RemoteResult::Failed;
    QSqlQuery transaction(connection());
    if (!transaction.exec(QStringLiteral("SAVEPOINT cloud_apply_qso"))) {
        m_lastError = transaction.lastError().text();
        return RemoteResult::Failed;
    }
    bool committed = false;
    const auto cleanup = qScopeGuard([&] {
        if (!committed) {
            QSqlQuery rollback(connection());
            rollback.exec(QStringLiteral("ROLLBACK TO SAVEPOINT cloud_apply_qso"));
            rollback.exec(QStringLiteral("RELEASE SAVEPOINT cloud_apply_qso"));
        }
    });
    const int revision = remote.value(QStringLiteral("revision")).toInt();
    const bool deleted = remote.value(QStringLiteral("deleted")).toBool();

    AdifRecord record;
    const QVariantMap fields = remote.value(QStringLiteral("fields")).toMap();
    for (auto it = fields.cbegin(); it != fields.cend(); ++it)
        record.set(it.key(), it.value().toString());

    qint64 id = idForUuid(uuid);

    if (id > 0) {
        const auto m = meta(id);
        if (m && deleted && !m->deleted && m->dirty && revision >= m->revision)
            return RemoteResult::Conflict;
        if (m && m->revision > revision) {
            // Qui c'e' gia' qualcosa di piu' nuovo: resta, e ripartira' in coda.
            return RemoteResult::Skipped;
        }
        if (m && m->revision == revision && !m->dirty && !deleted) {
            // Stessa revisione: per il protocollo e' lo stesso contenuto. Succede
            // al giro dopo una spinta, quando il server ci rimanda i nostri.
            return RemoteResult::Skipped;
        }
        if (m && m->dirty && m->revision >= revision) {
            // C'e' una modifica locale ancora da mandare, e il server non ne sa
            // di piu': non si sovrascrive. Parte lei, e il conflitto lo decide
            // il server, che conserva la versione che perde.
            return RemoteResult::Skipped;
        }
        if (deleted) {
            if ((!m || !m->deleted) && !softDeleteQso(id))
                return RemoteResult::Failed;
        } else {
            InsertResult updated = updateQso(id, record, -1, QStringLiteral("cloud"));
            if (updated.status != InsertResult::Status::Inserted)
                return RemoteResult::Failed;
        }
    } else {
        if (deleted)
            return RemoteResult::Skipped;   // non l'abbiamo mai avuto: niente da fare
        InsertResult inserted = insertQso(record, QStringLiteral("cloud"));
        if (inserted.status == InsertResult::Status::Duplicate && inserted.id > 0) {
            // Lo stesso collegamento c'era gia' con un altro uuid: ci si allinea
            // a quello del server, che e' il nome comune.
            id = inserted.id;
        } else if (inserted.status != InsertResult::Status::Inserted) {
            return RemoteResult::Failed;
        } else {
            id = inserted.id;
        }
    }

    // Quello che arriva dal Cloud non torna in coda, e porta con se' la sua
    // revisione: e' gia' quella del server.
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("UPDATE qso SET uuid = ?, revision = ?, dirty = 0, deleted = ? WHERE id = ?"));
    q.addBindValue(uuid);
    q.addBindValue(revision > 0 ? revision : 1);
    q.addBindValue(deleted ? 1 : 0);
    q.addBindValue(id);
    if (!q.exec()) {
        m_lastError = q.lastError().text();
        return RemoteResult::Failed;
    }
    if (!transaction.exec(QStringLiteral("RELEASE SAVEPOINT cloud_apply_qso"))) {
        m_lastError = transaction.lastError().text();
        return RemoteResult::Failed;
    }
    committed = true;
    return deleted ? RemoteResult::Deleted
                   : (id > 0 ? RemoteResult::Updated : RemoteResult::Inserted);
}

bool LogDatabase::resolveCloudDeletion(const LogSessionToken& token, qint64 id, const QString& uuid,
                                       int localRevision, int remoteRevision, const QVariantMap& expected, bool keepLocal)
{
    if (id <= 0 || uuid.isEmpty() || localRevision <= 0 || remoteRevision < localRevision
        || remoteRevision >= std::numeric_limits<int>::max() || expected.isEmpty() || !matchesSessionToken(token)) return false;
    QSqlDatabase db = connection(); QSqlQuery transaction(db);
    if (!transaction.exec(QStringLiteral("BEGIN IMMEDIATE"))) return false;
    const auto current = meta(id);
    if (!matchesSessionToken(token) || !current || current->uuid != uuid || current->revision != localRevision
        || current->deleted || !current->dirty || syncRecord(id) != expected) { db.rollback(); return false; }
    if (!keepLocal && !softDeleteQso(id)) { db.rollback(); return false; }
    QSqlQuery q(db);
    q.prepare(QStringLiteral("UPDATE qso SET revision = ?, dirty = ? WHERE id = ? AND uuid = ?"));
    q.addBindValue(keepLocal ? remoteRevision + 1 : remoteRevision); q.addBindValue(keepLocal ? 1 : 0);
    q.addBindValue(id); q.addBindValue(uuid);
    if (!q.exec() || q.numRowsAffected() != 1 || !matchesSessionToken(token) || !db.commit()) { db.rollback(); return false; }
    return true;
}

QList<QVariantMap> LogDatabase::dirtyProfiles() const
{
    QList<QVariantMap> out;
    for (const StationProfile& p : stationProfiles(true)) {
        if (!p.dirty)
            continue;
        out << QVariantMap{
            {QStringLiteral("kind"), QStringLiteral("profile")},
            {QStringLiteral("key"), p.uuid},
            {QStringLiteral("revision"), p.revision},
            {QStringLiteral("deleted"), p.deleted},
            {QStringLiteral("data"), QVariantMap{
                {QStringLiteral("name"), p.name},
                {QStringLiteral("stationCallsign"), p.stationCallsign},
                {QStringLiteral("operatorCall"), p.operatorCall},
                {QStringLiteral("myGridsquare"), p.myGridsquare},
                {QStringLiteral("myCqZone"), p.myCqZone},
                {QStringLiteral("myItuZone"), p.myItuZone},
                {QStringLiteral("myDxcc"), p.myDxcc},
                {QStringLiteral("myRig"), p.myRig},
                {QStringLiteral("myAntenna"), p.myAntenna},
                {QStringLiteral("defaultTxPwr"), p.defaultTxPwr},
                {QStringLiteral("lotwStationLocation"), p.lotwStationLocation},
                {QStringLiteral("awardAccount"), p.awardAccount},
                {QStringLiteral("operatingLocation"), p.operatingLocation},
                {QStringLiteral("validFrom"), p.validFrom},
                {QStringLiteral("validTo"), p.validTo},
                {QStringLiteral("isDefault"), p.isDefault},
            }},
        };
    }
    return out;
}

bool LogDatabase::markProfileSynced(const QString& uuid, int revision)
{
    QSqlQuery q(connection());
    if (revision > 0) {
        q.prepare(QStringLiteral("UPDATE station_profile SET dirty = 0, revision = ? WHERE uuid = ?"));
        q.addBindValue(revision);
    } else {
        q.prepare(QStringLiteral("UPDATE station_profile SET dirty = 0 WHERE uuid = ?"));
    }
    q.addBindValue(uuid);
    return q.exec();
}

bool LogDatabase::acknowledgeCloudProfile(const LogSessionToken& token, const QVariantMap& sent, int revision)
{
    const QString uuid = sent.value(QStringLiteral("key")).toString();
    if (uuid.isEmpty() || revision <= 0 || !matchesSessionToken(token)) return false;
    QSqlDatabase db = connection(); QSqlQuery begin(db);
    if (!begin.exec(QStringLiteral("BEGIN IMMEDIATE"))) return false;
    bool same = false;
    for (const auto& profile : dirtyProfiles()) {
        if (profile.value(QStringLiteral("key")).toString() == uuid) {
            same = profile == sent;
            break;
        }
    }
    if (!same || !matchesSessionToken(token) || !markProfileSynced(uuid, revision)
        || !matchesSessionToken(token) || !db.commit()) {
        db.rollback(); return false;
    }
    return true;
}

LogDatabase::RemoteResult LogDatabase::applyRemoteProfile(const QVariantMap& document)
{
    const QString uuid = document.value(QStringLiteral("key")).toString();
    if (uuid.isEmpty())
        return RemoteResult::Failed;
    const int revision = document.value(QStringLiteral("revision")).toInt();
    const bool deleted = document.value(QStringLiteral("deleted")).toBool();
    const QVariantMap data = document.value(QStringLiteral("data")).toMap();

    QSqlQuery find(connection());
    find.prepare(QStringLiteral("SELECT id, revision, dirty FROM station_profile WHERE uuid = ?"));
    find.addBindValue(uuid);
    if (!find.exec()) { m_lastError = find.lastError().text(); return RemoteResult::Failed; }
    const bool exists = find.next();
    const qint64 id = exists ? find.value(0).toLongLong() : 0;
    const int localRevision = exists ? find.value(1).toInt() : 0;
    const bool localDirty = exists && find.value(2).toInt() != 0;

    if (exists) {
        if (localRevision > revision)
            return RemoteResult::Skipped;
        if (localRevision == revision && !localDirty)
            return RemoteResult::Skipped;   // e' lo stesso profilo
        if (localDirty && localRevision >= revision)
            return RemoteResult::Skipped;   // c'e' una modifica locale da mandare
    }

    QSqlQuery transaction(connection());
    if (!transaction.exec(QStringLiteral("SAVEPOINT cloud_apply_profile"))) {
        m_lastError = transaction.lastError().text(); return RemoteResult::Failed;
    }
    bool committed = false;
    const auto cleanup = qScopeGuard([&] {
        if (!committed) {
            QSqlQuery rollback(connection());
            rollback.exec(QStringLiteral("ROLLBACK TO SAVEPOINT cloud_apply_profile"));
            rollback.exec(QStringLiteral("RELEASE SAVEPOINT cloud_apply_profile"));
        }
    });
    QSqlQuery q(connection());
    if (exists) {
        q.prepare(QStringLiteral(
            "UPDATE station_profile SET name = ?, station_callsign = ?, operator = ?, my_gridsquare = ?, "
            "my_cq_zone = ?, my_itu_zone = ?, my_dxcc = ?, my_rig = ?, my_antenna = ?, default_tx_pwr = ?, "
            "lotw_station_loc = ?, award_account = ?, operating_location = ?, valid_from = ?, valid_to = ?, "
            "is_default = ?, updated_at = ?, revision = ?, deleted = ?, dirty = 0 "
            "WHERE uuid = ?"));
    } else {
        q.prepare(QStringLiteral(
            "INSERT INTO station_profile (name, station_callsign, operator, my_gridsquare, my_cq_zone, "
            "my_itu_zone, my_dxcc, my_rig, my_antenna, default_tx_pwr, lotw_station_loc, award_account, "
            "operating_location, valid_from, valid_to, is_default, updated_at, revision, deleted, dirty, uuid) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 0, ?)"));
    }
    auto text = [&data](const char* key) {
        const QString value = data.value(QLatin1String(key)).toString().trimmed();
        return value.isEmpty() ? QVariant() : QVariant(value);
    };
    auto number = [&data](const char* key) {
        const int value = data.value(QLatin1String(key)).toInt();
        return value > 0 ? QVariant(value) : QVariant();
    };
    q.addBindValue(data.value(QStringLiteral("name")).toString());
    q.addBindValue(data.value(QStringLiteral("stationCallsign")).toString().toUpper());
    const QString operatorCall = data.value(QStringLiteral("operatorCall")).toString().trimmed().toUpper();
    q.addBindValue(operatorCall.isEmpty() ? QVariant() : QVariant(operatorCall));
    q.addBindValue(text("myGridsquare"));
    q.addBindValue(number("myCqZone"));
    q.addBindValue(number("myItuZone"));
    q.addBindValue(number("myDxcc"));
    q.addBindValue(text("myRig"));
    q.addBindValue(text("myAntenna"));
    const double power = data.value(QStringLiteral("defaultTxPwr")).toDouble();
    q.addBindValue(power > 0 ? QVariant(power) : QVariant());
    q.addBindValue(text("lotwStationLocation"));
    const auto existing = exists ? stationProfile(id) : std::optional<StationProfile>{};
    const auto compatibleText = [&](const char* key, const QString& oldValue) -> QVariant {
        if (data.contains(QLatin1String(key))) return text(key);
        return oldValue.isEmpty() ? QVariant() : QVariant(oldValue);
    };
    q.addBindValue(compatibleText("awardAccount", existing ? existing->awardAccount : QString()));
    q.addBindValue(compatibleText("operatingLocation", existing ? existing->operatingLocation : QString()));
    q.addBindValue(compatibleText("validFrom", existing ? existing->validFrom : QString()));
    q.addBindValue(compatibleText("validTo", existing ? existing->validTo : QString()));
    q.addBindValue(data.value(QStringLiteral("isDefault")).toBool() ? 1 : 0);
    q.addBindValue(nowIso());
    q.addBindValue(revision > 0 ? revision : 1);
    q.addBindValue(deleted ? 1 : 0);
    q.addBindValue(uuid);
    if (!q.exec()) {
        m_lastError = q.lastError().text();
        return RemoteResult::Failed;
    }
    const QStringList normalizeStatements{
        QStringLiteral("INSERT INTO operator_profile(callsign, display_name, updated_at) "
                       "SELECT operator, operator, ? FROM station_profile WHERE uuid = ? AND operator IS NOT NULL AND operator <> '' "
                       "ON CONFLICT(callsign) DO NOTHING"),
        QStringLiteral("INSERT INTO operating_location(location_key, label, gridsquare, dxcc, updated_at) "
                       "SELECT operating_location, operating_location, my_gridsquare, my_dxcc, ? FROM station_profile "
                       "WHERE uuid = ? AND operating_location IS NOT NULL AND operating_location <> '' "
                       "ON CONFLICT(location_key) DO NOTHING"),
        QStringLiteral("INSERT INTO dxcc_entity(id, name, updated_at) "
                       "SELECT my_dxcc, '', ? FROM station_profile WHERE uuid = ? AND my_dxcc > 0 "
                       "ON CONFLICT(id) DO NOTHING")
    };
    for (const QString& sql : normalizeStatements) {
        QSqlQuery normalized(connection()); normalized.prepare(sql);
        normalized.addBindValue(nowIso()); normalized.addBindValue(uuid);
        if (!normalized.exec()) { m_lastError = normalized.lastError().text(); return RemoteResult::Failed; }
    }
    QSqlQuery links(connection());
    links.prepare(QStringLiteral("UPDATE station_profile SET "
        "operator_profile_id = (SELECT id FROM operator_profile WHERE callsign = station_profile.operator), "
        "operating_location_id = (SELECT id FROM operating_location WHERE location_key = station_profile.operating_location), "
        "dxcc_entity_id = (SELECT id FROM dxcc_entity WHERE id = station_profile.my_dxcc) WHERE uuid = ?"));
    links.addBindValue(uuid);
    if (!links.exec()) { m_lastError = links.lastError().text(); return RemoteResult::Failed; }
    if (!transaction.exec(QStringLiteral("RELEASE SAVEPOINT cloud_apply_profile"))) {
        m_lastError = transaction.lastError().text(); return RemoteResult::Failed;
    }
    committed = true;
    if (deleted)
        return RemoteResult::Deleted;
    return exists && id > 0 ? RemoteResult::Updated : RemoteResult::Inserted;
}

QVariantMap LogDatabase::syncState(const QString& account) const
{
    QSqlQuery q(connection());
    q.prepare(QStringLiteral(
        "SELECT device_id, pull_cursor, last_push_at, last_pull_at, last_error FROM sync_state WHERE account = ?"));
    q.addBindValue(account);
    if (!q.exec() || !q.next())
        return {};
    return QVariantMap{
        {QStringLiteral("device"), q.value(0).toString()},
        {QStringLiteral("cursor"), q.value(1).toString()},
        {QStringLiteral("lastPush"), q.value(2).toString()},
        {QStringLiteral("lastPull"), q.value(3).toString()},
        {QStringLiteral("lastError"), q.value(4).toString()},
    };
}

bool LogDatabase::setSyncState(const QString& account, const QVariantMap& values)
{
    const QVariantMap before = syncState(account);
    auto pick = [&](const char* key) {
        const QString name = QLatin1String(key);
        return values.contains(name) ? values.value(name).toString() : before.value(name).toString();
    };
    QSqlQuery q(connection());
    q.prepare(QStringLiteral(
        "INSERT INTO sync_state (account, device_id, pull_cursor, last_push_at, last_pull_at, last_error) "
        "VALUES (?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(account) DO UPDATE SET device_id = excluded.device_id, "
        "pull_cursor = excluded.pull_cursor, last_push_at = excluded.last_push_at, "
        "last_pull_at = excluded.last_pull_at, last_error = excluded.last_error"));
    q.addBindValue(account);
    // device_id e' NOT NULL, e una QString vuota si lega come NULL: meglio un
    // nome qualsiasi che una riga che non entra.
    const QString device = pick("device");
    q.addBindValue(device.isEmpty() ? QStringLiteral("decolog") : device);
    q.addBindValue(pick("cursor"));
    q.addBindValue(pick("lastPush"));
    q.addBindValue(pick("lastPull"));
    q.addBindValue(pick("lastError"));
    if (!q.exec()) {
        m_lastError = q.lastError().text();
        return false;
    }
    return true;
}

// ── QSL di carta ──────────────────────────────────────────────────────────────

QVariantMap LogDatabase::cardCounts() const
{
    decolog::StartupSpan trace("LogDatabase::cardCounts");
    QVariantMap out{{QStringLiteral("queue"), 0}, {QStringLiteral("sent"), 0},
                    {QStringLiteral("received"), 0}, {QStringLiteral("unanswered"), 0}};
    QSqlQuery q(connection());
    if (q.exec(QStringLiteral(
            "SELECT IFNULL(SUM(s.sent IN ('R', 'Q')), 0), IFNULL(SUM(s.sent = 'Y'), 0), IFNULL(SUM(s.rcvd = 'Y'), 0), "
            "IFNULL(SUM(s.rcvd = 'Y' AND s.sent <> 'Y'), 0) "
            "FROM qsl_status s JOIN qso ON qso.id = s.qso_id WHERE s.service = 'card' AND qso.deleted = 0"))
        && q.next()) {
        out[QStringLiteral("queue")] = q.value(0).toInt();
        out[QStringLiteral("sent")] = q.value(1).toInt();
        out[QStringLiteral("received")] = q.value(2).toInt();
        out[QStringLiteral("unanswered")] = q.value(3).toInt();
    }
    return out;
}

QList<QVariantMap> LogDatabase::cardRows(const QString& state, int limit, const QList<qint64>& ids) const
{
    decolog::StartupSpan trace("LogDatabase::cardRows");
    QString where = QStringLiteral("qso.deleted = 0");
    if (state == QLatin1String("queue"))
        where += QStringLiteral(" AND s.sent IN ('R', 'Q')");
    else if (state == QLatin1String("sent"))
        where += QStringLiteral(" AND s.sent = 'Y'");
    else if (state == QLatin1String("received"))
        where += QStringLiteral(" AND s.rcvd = 'Y'");
    else
        where += QStringLiteral(" AND (s.sent IN ('R', 'Q', 'Y') OR s.rcvd = 'Y')");
    if (!ids.isEmpty()) {
        QStringList placeholders;
        for (qsizetype i = 0; i < ids.size(); ++i) placeholders << QStringLiteral("?");
        where += QStringLiteral(" AND qso.id IN (%1)").arg(placeholders.join(QLatin1Char(',')));
    }

    QList<QVariantMap> out;
    QSqlQuery q(connection());
    q.setForwardOnly(true);
    q.prepare(QStringLiteral(
        "SELECT qso.id, qso.call, qso.qso_datetime_on, qso.band, qso.mode, qso.submode, qso.freq, "
        "qso.rst_sent, qso.name, qso.country, s.sent, s.sent_date, s.rcvd, s.rcvd_date, s.via, qso.uuid "
        "FROM qsl_status s JOIN qso ON qso.id = s.qso_id "
        "WHERE s.service = 'card' AND ") + where
        + QStringLiteral(" ORDER BY qso.call, qso.qso_datetime_on")
        + (limit > 0 ? QStringLiteral(" LIMIT ?") : QString()));
    for (qint64 id : ids)
        q.addBindValue(id);
    if (limit > 0)
        q.addBindValue(limit);
    if (!q.exec())
        return out;
    while (q.next()) {
        const QDateTime when = QDateTime::fromString(q.value(2).toString(), Qt::ISODate);
        const QString submode = q.value(5).toString();
        QVariantMap row{
            {QStringLiteral("id"), q.value(0).toLongLong()},
            {QStringLiteral("call"), q.value(1).toString()},
            {QStringLiteral("date"), when.toString(QStringLiteral("yyyy-MM-dd"))},
            {QStringLiteral("time"), when.toString(QStringLiteral("hhmm"))},
            {QStringLiteral("band"), q.value(3).toString()},
            {QStringLiteral("mode"), submode.isEmpty() ? q.value(4).toString() : submode},
            {QStringLiteral("freq"), q.value(6).toString()},
            {QStringLiteral("rst"), q.value(7).toString()},
            {QStringLiteral("name"), q.value(8).toString()},
            {QStringLiteral("country"), q.value(9).toString()},
            {QStringLiteral("sent"), q.value(10).toString()},
            {QStringLiteral("sentDate"), q.value(11).toString()},
            {QStringLiteral("rcvd"), q.value(12).toString()},
            {QStringLiteral("rcvdDate"), q.value(13).toString()},
            {QStringLiteral("via"), q.value(14).toString()},
            {QStringLiteral("uuid"), q.value(15).toString()},
        };
        out << row;
    }
    return out;
}

// ── Etichette ─────────────────────────────────────────────────────────────────

QStringList LogDatabase::splitTags(const QString& tags)
{
    QStringList out;
    for (const QString& raw : tags.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const QString tag = raw.simplified();
        if (tag.isEmpty())
            continue;
        const bool seen = std::any_of(out.cbegin(), out.cend(), [&tag](const QString& t) {
            return t.compare(tag, Qt::CaseInsensitive) == 0;
        });
        if (!seen)
            out << tag;
    }
    return out;
}

QString LogDatabase::joinTags(const QStringList& tags)
{
    return tags.join(QLatin1Char(','));
}

QList<CountRow> LogDatabase::tagCounts() const
{
    decolog::StartupSpan trace("LogDatabase::tagCounts");
    QHash<QString, CountRow> counts;
    QSqlQuery q(connection());
    q.setForwardOnly(true);
    if (q.exec(QStringLiteral("SELECT tags FROM qso WHERE deleted = 0 AND IFNULL(tags, '') <> ''"))) {
        while (q.next()) {
            for (const QString& tag : splitTags(q.value(0).toString())) {
                CountRow& row = counts[tag.toLower()];
                if (row.key.isEmpty())
                    row.key = tag;
                ++row.count;
            }
        }
    }
    QList<CountRow> out = counts.values();
    std::sort(out.begin(), out.end(), [](const CountRow& a, const CountRow& b) {
        return a.count != b.count ? a.count > b.count : a.key.compare(b.key, Qt::CaseInsensitive) < 0;
    });
    return out;
}

BulkEditResult LogDatabase::setTagBatch(const QList<qint64>& ids, const QString& tag, bool add,
                                        const std::function<void(int, int)>& progress)
{
    const QString clean = tag.simplified().remove(QLatin1Char(','));
    if (clean.isEmpty()) return {};
    return runMutationBatches(*this, ids, [this, clean, add](qint64 id, QString& error) {
        auto record = this->record(id);
        const auto metadata = meta(id);
        if (!record || !metadata || metadata->deleted) return 0;
        QStringList tags = splitTags(record->value(QStringLiteral("APP_DECOLOG_TAGS")));
        const auto it = std::find_if(tags.cbegin(), tags.cend(), [&clean](const QString& item) {
            return item.compare(clean, Qt::CaseInsensitive) == 0;
        });
        const qsizetype index = it - tags.cbegin();
        if (add == (index < tags.size())) return 0;
        if (add) tags << clean;
        else tags.removeAt(index);
        record->set(QStringLiteral("APP_DECOLOG_TAGS"), joinTags(tags));
        const auto result = updateQso(id, *record, -1, QStringLiteral("tag"));
        if (result.status == InsertResult::Status::Inserted) return 1;
        error = QStringLiteral("QSO #%1: %2").arg(id).arg(result.message);
        return -1;
    }, progress);
}

int LogDatabase::setTag(const QList<qint64>& ids, const QString& tag, bool add)
{
    const QString clean = tag.simplified().remove(QLatin1Char(','));
    if (clean.isEmpty())
        return 0;
    int changed = 0;
    QSqlDatabase db = connection();
    const bool ownTransaction = db.transaction();
    for (qint64 id : ids) {
        auto r = record(id);
        if (!r)
            continue;
        QStringList tags = splitTags(r->value(QStringLiteral("APP_DECOLOG_TAGS")));
        const qsizetype at = std::find_if(tags.cbegin(), tags.cend(), [&clean](const QString& t) {
                                 return t.compare(clean, Qt::CaseInsensitive) == 0;
                             }) - tags.cbegin();
        const bool present = at < tags.size();
        if (add == present)
            continue;
        if (add)
            tags << clean;
        else
            tags.removeAt(at);
        r->set(QStringLiteral("APP_DECOLOG_TAGS"), joinTags(tags));
        if (updateQso(id, *r, -1, QStringLiteral("tag")).status == InsertResult::Status::Inserted)
            ++changed;
    }
    if (ownTransaction)
        db.commit();
    return changed;
}

// ── Profili stazione ───────────────────────────────────────────────────────────

namespace {

StationProfile profileFromQuery(const QSqlQuery& q)
{
    StationProfile p;
    p.id = q.value(0).toLongLong();
    p.uuid = q.value(1).toString();
    p.name = q.value(2).toString();
    p.stationCallsign = q.value(3).toString();
    p.operatorCall = q.value(4).toString();
    p.myGridsquare = q.value(5).toString();
    p.myCqZone = q.value(6).toInt();
    p.myItuZone = q.value(7).toInt();
    p.myDxcc = q.value(8).toInt();
    p.myRig = q.value(9).toString();
    p.myAntenna = q.value(10).toString();
    p.defaultTxPwr = q.value(11).toDouble();
    p.lotwStationLocation = q.value(12).toString();
    p.awardAccount = q.value(13).toString();
    p.operatingLocation = q.value(14).toString();
    p.validFrom = q.value(15).toString();
    p.validTo = q.value(16).toString();
    p.isDefault = q.value(17).toBool();
    p.revision = q.value(18).toInt();
    p.deleted = q.value(19).toBool();
    p.dirty = q.value(20).toBool();
    p.qsoCount = q.value(21).toInt();
    p.operatorProfileId = q.value(22).toLongLong();
    p.operatingLocationId = q.value(23).toLongLong();
    p.dxccEntityId = q.value(24).toInt();
    return p;
}

const QString kProfileSelect = QStringLiteral(
    "SELECT id, uuid, name, station_callsign, operator, my_gridsquare, my_cq_zone, my_itu_zone, my_dxcc, "
    "my_rig, my_antenna, default_tx_pwr, lotw_station_loc, award_account, operating_location, valid_from, valid_to, "
    "is_default, revision, deleted, dirty, "
    "(SELECT COUNT(*) FROM qso WHERE qso.station_profile_id = station_profile.id AND qso.deleted = 0), "
    "operator_profile_id, operating_location_id, dxcc_entity_id "
    "FROM station_profile");

} // namespace

QList<StationProfile> LogDatabase::stationProfiles(bool includeDeleted) const
{
    decolog::StartupSpan trace("LogDatabase::stationProfiles");
    QList<StationProfile> out;
    QSqlQuery q(connection());
    const QString where = includeDeleted ? QString() : QStringLiteral(" WHERE deleted = 0");
    if (q.exec(kProfileSelect + where + QStringLiteral(" ORDER BY deleted, is_default DESC, name COLLATE NOCASE"))) {
        while (q.next())
            out << profileFromQuery(q);
    }
    return out;
}

std::optional<StationProfile> LogDatabase::stationProfile(qint64 id) const
{
    QSqlQuery q(connection());
    q.prepare(kProfileSelect + QStringLiteral(" WHERE id = ?"));
    q.addBindValue(id);
    if (q.exec() && q.next())
        return profileFromQuery(q);
    return std::nullopt;
}

qint64 LogDatabase::saveStationProfile(const StationProfile& p, bool preserveSharedMetadata)
{
    QSqlDatabase db = connection();
    QSqlQuery transaction(db);
    if (!transaction.exec(QStringLiteral("SAVEPOINT station_profile_write"))) {
        m_lastError = transaction.lastError().text();
        return 0;
    }
    bool released=false;
    const auto rollback=qScopeGuard([&] {
        if (!released) {
            transaction.exec(QStringLiteral("ROLLBACK TO station_profile_write"));
            transaction.exec(QStringLiteral("RELEASE station_profile_write"));
        }
    });
    auto nullableInt = [](int v) { return v > 0 ? QVariant(v) : QVariant(); };
    auto nullableText = [](const QString& s) { return s.trimmed().isEmpty() ? QVariant() : QVariant(s.trimmed()); };
    const QString timestamp = nowIso();
    QString normalizationError;

    auto operatorId = [&]() -> qint64 {
        const QString callsign = p.operatorCall.trimmed().toUpper();
        if (callsign.isEmpty()) return 0;
        QSqlQuery normalized(db);
        normalized.prepare(preserveSharedMetadata
            ? QStringLiteral("INSERT INTO operator_profile(callsign, display_name, updated_at) VALUES (?, ?, ?) ON CONFLICT(callsign) DO NOTHING")
            : QStringLiteral("INSERT INTO operator_profile(callsign, display_name, updated_at) VALUES (?, ?, ?) ON CONFLICT(callsign) DO UPDATE SET display_name = excluded.display_name, updated_at = excluded.updated_at"));
        normalized.addBindValue(callsign);
        normalized.addBindValue(callsign);
        normalized.addBindValue(timestamp);
        if (!normalized.exec()) return 0;
        normalized.prepare(QStringLiteral("SELECT id FROM operator_profile WHERE callsign = ?"));
        normalized.addBindValue(callsign);
        return normalized.exec() && normalized.next() ? normalized.value(0).toLongLong() : 0;
    };
    auto locationId = [&]() -> qint64 {
        const QString key = p.operatingLocation.trimmed();
        if (key.isEmpty()) return 0;
        QSqlQuery normalized(db);
        normalized.prepare(preserveSharedMetadata
            ? QStringLiteral("INSERT INTO operating_location(location_key, label, gridsquare, dxcc, updated_at) VALUES (?, ?, ?, ?, ?) ON CONFLICT(location_key) DO NOTHING")
            : QStringLiteral("INSERT INTO operating_location(location_key, label, gridsquare, dxcc, updated_at) VALUES (?, ?, ?, ?, ?) ON CONFLICT(location_key) DO UPDATE SET label = excluded.label, gridsquare = excluded.gridsquare, dxcc = excluded.dxcc, updated_at = excluded.updated_at"));
        normalized.addBindValue(key);
        normalized.addBindValue(key);
        normalized.addBindValue(nullableText(p.myGridsquare));
        normalized.addBindValue(nullableInt(p.myDxcc));
        normalized.addBindValue(timestamp);
        if (!normalized.exec()) return 0;
        normalized.prepare(QStringLiteral("SELECT id, gridsquare, dxcc FROM operating_location WHERE location_key = ?"));
        normalized.addBindValue(key);
        if (!normalized.exec() || !normalized.next()) return 0;
        if (preserveSharedMetadata && (normalized.value(1).toString().trimmed().compare(p.myGridsquare.trimmed(),Qt::CaseInsensitive)!=0
                                      || normalized.value(2).toInt()!=qMax(0,p.myDxcc))) {
            normalizationError=QStringLiteral("Operating location conflicts with the destination: %1").arg(key);
            return 0;
        }
        return normalized.value(0).toLongLong();
    };
    const qint64 normalizedOperatorId = operatorId();
    const qint64 normalizedLocationId = locationId();
    if ((!p.operatorCall.trimmed().isEmpty() && normalizedOperatorId <= 0)
        || (!p.operatingLocation.trimmed().isEmpty() && normalizedLocationId <= 0)) {
        m_lastError = normalizationError.isEmpty() ? QStringLiteral("cannot normalize station profile entities") : normalizationError;
        return 0;
    }
    if (p.myDxcc > 0) {
        QSqlQuery normalized(db);
        normalized.prepare(QStringLiteral(
            "INSERT INTO dxcc_entity(id, name, updated_at) VALUES (?, '', ?) "
            "ON CONFLICT(id) DO UPDATE SET updated_at = excluded.updated_at"));
        normalized.addBindValue(p.myDxcc);
        normalized.addBindValue(timestamp);
        if (!normalized.exec()) {
            m_lastError = normalized.lastError().text();
            return 0;
        }
    }

    // Un solo profilo predefinito alla volta.
    if (p.isDefault) {
        QSqlQuery clear(db);
        clear.prepare(QStringLiteral(
            "UPDATE station_profile SET is_default = 0, dirty = 1, revision = revision + 1, updated_at = ? "
            "WHERE is_default = 1 AND id <> ?"));
        clear.addBindValue(nowIso());
        clear.addBindValue(p.id);
        if (!clear.exec()) { m_lastError=clear.lastError().text(); return 0; }
    }

    QSqlQuery q(db);
    if (p.id <= 0) {
        q.prepare(QStringLiteral(
            "INSERT INTO station_profile (uuid, name, station_callsign, operator, my_gridsquare, my_cq_zone, "
            "my_itu_zone, my_dxcc, my_rig, my_antenna, default_tx_pwr, lotw_station_loc, award_account, "
            "operating_location, valid_from, valid_to, operator_profile_id, operating_location_id, dxcc_entity_id, "
            "is_default, updated_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
        const QString profileUuid = p.uuid.trimmed().isEmpty()
            ? QUuid::createUuid().toString(QUuid::WithoutBraces)
            : p.uuid.trimmed();
        q.addBindValue(profileUuid);
    } else {
        q.prepare(QStringLiteral(
            "UPDATE station_profile SET name = ?, station_callsign = ?, operator = ?, my_gridsquare = ?, "
            "my_cq_zone = ?, my_itu_zone = ?, my_dxcc = ?, my_rig = ?, my_antenna = ?, default_tx_pwr = ?, "
            "lotw_station_loc = ?, award_account = ?, operating_location = ?, valid_from = ?, valid_to = ?, "
            "operator_profile_id = ?, operating_location_id = ?, dxcc_entity_id = ?, is_default = ?, updated_at = ?, "
            "revision = revision + 1, dirty = 1 WHERE id = ?"));
    }
    q.addBindValue(p.name.trimmed());
    q.addBindValue(p.stationCallsign.trimmed().toUpper());
    q.addBindValue(nullableText(p.operatorCall.toUpper()));
    q.addBindValue(nullableText(p.myGridsquare));
    q.addBindValue(nullableInt(p.myCqZone));
    q.addBindValue(nullableInt(p.myItuZone));
    q.addBindValue(nullableInt(p.myDxcc));
    q.addBindValue(nullableText(p.myRig));
    q.addBindValue(nullableText(p.myAntenna));
    q.addBindValue(p.defaultTxPwr > 0 ? QVariant(p.defaultTxPwr) : QVariant());
    q.addBindValue(nullableText(p.lotwStationLocation));
    q.addBindValue(nullableText(p.awardAccount));
    q.addBindValue(nullableText(p.operatingLocation));
    q.addBindValue(nullableText(p.validFrom));
    q.addBindValue(nullableText(p.validTo));
    q.addBindValue(normalizedOperatorId > 0 ? QVariant(normalizedOperatorId) : QVariant());
    q.addBindValue(normalizedLocationId > 0 ? QVariant(normalizedLocationId) : QVariant());
    q.addBindValue(p.myDxcc > 0 ? QVariant(p.myDxcc) : QVariant());
    q.addBindValue(p.isDefault ? 1 : 0);
    q.addBindValue(nowIso());
    if (p.id > 0)
        q.addBindValue(p.id);
    if (!q.exec()) {
        m_lastError = q.lastError().text();
        return 0;
    }
    if (!transaction.exec(QStringLiteral("RELEASE station_profile_write"))) {
        m_lastError=transaction.lastError().text(); return 0;
    }
    released=true;
    return p.id > 0 ? p.id : q.lastInsertId().toLongLong();
}

bool LogDatabase::deleteStationProfile(qint64 id)
{
    // I QSO restano legati al profilo: cancellarlo non deve cambiare il log.
    QSqlQuery q(connection());
    q.prepare(QStringLiteral(
        "UPDATE station_profile SET deleted = 1, is_default = 0, dirty = 1, revision = revision + 1, "
        "updated_at = ? WHERE id = ?"));
    q.addBindValue(nowIso());
    q.addBindValue(id);
    return q.exec() && q.numRowsAffected() > 0;
}

qint64 LogDatabase::profileForCallsign(const QString& stationCallsign) const
{
    const QString c = stationCallsign.trimmed().toUpper();
    if (c.isEmpty())
        return 0;
    QSqlQuery q(connection());
    q.prepare(QStringLiteral(
        "SELECT id FROM station_profile WHERE deleted = 0 AND station_callsign = ? ORDER BY is_default DESC"));
    q.addBindValue(c);
    // Con piu' profili sullo stesso nominativo vince quello predefinito.
    if (q.exec() && q.next())
        return q.value(0).toLongLong();
    return 0;
}

qint64 LogDatabase::profileForIdentity(const QString& stationCallsign, const QString& operatorCall) const
{
    const QString station = stationCallsign.trimmed();
    if (!station.isEmpty()) {
        const qint64 byStation = profileForCallsign(station);
        if (byStation > 0)
            return byStation;
    }

    const QString op = operatorCall.trimmed();
    if (op.isEmpty())
        return 0;

    QSqlQuery q(connection());
    q.prepare(QStringLiteral(
        "SELECT id FROM station_profile WHERE deleted = 0 AND operator = ? COLLATE NOCASE "
        "ORDER BY id"));
    q.addBindValue(op.toUpper());
    if (!q.exec())
        return 0;

    qint64 only = 0;
    int matches = 0;
    while (q.next()) {
        only = q.value(0).toLongLong();
        ++matches;
    }
    return matches == 1 ? only : 0;
}

// ── Impostazioni e manutenzione ────────────────────────────────────────────────

QString LogDatabase::setting(const QString& key, const QString& fallback) const
{
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("SELECT value FROM app_setting WHERE key = ?"));
    q.addBindValue(key);
    if (q.exec() && q.next())
        return q.value(0).toString();
    return fallback;
}

QString LogDatabase::adifStorageColumn(const QString& name)
{
    const Column* column = columnFor(name);
    return column ? QLatin1String(column->column) : QString();
}

QPair<QString, QString> LogDatabase::adifQslStorage(const QString& name)
{
    if (name == QLatin1String("QSL_SENT_VIA"))
        return {QStringLiteral("card"), QStringLiteral("via")};
    for (const auto& field : kQslFields) {
        if (*field.sent && name == QLatin1String(field.sent)) return {QLatin1String(field.service), QStringLiteral("sent")};
        if (*field.sentDate && name == QLatin1String(field.sentDate)) return {QLatin1String(field.service), QStringLiteral("sent_date")};
        if (*field.rcvd && name == QLatin1String(field.rcvd)) return {QLatin1String(field.service), QStringLiteral("rcvd")};
        if (*field.rcvdDate && name == QLatin1String(field.rcvdDate)) return {QLatin1String(field.service), QStringLiteral("rcvd_date")};
    }
    return {};
}

void LogDatabase::setSetting(const QString& key, const QString& value)
{
    setSettingChecked(key, value);
}

bool LogDatabase::setSettingChecked(const QString& key, const QString& value)
{
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("INSERT INTO app_setting (key, value) VALUES (?, ?) "
                             "ON CONFLICT(key) DO UPDATE SET value = excluded.value"));
    q.addBindValue(key);
    q.addBindValue(value);
    return q.exec();
}

bool LogDatabase::backupTo(const QString& filePath)
{
    // Scrivere prima in un temporaneo evita di perdere la copia precedente
    // se VACUUM o il filesystem falliscono. Il commit finale di QSaveFile e'
    // atomico sullo stesso filesystem.
    const QString temporary = filePath + QStringLiteral(".partial");
    QFile::remove(temporary);
    QSqlQuery q(connection());
    q.prepare(QStringLiteral("VACUUM INTO ?"));
    q.addBindValue(temporary);
    if (!q.exec()) {
        m_lastError = q.lastError().text();
        QFile::remove(temporary);
        return false;
    }

    QFile source(temporary);
    if (!source.open(QIODevice::ReadOnly)) {
        m_lastError = source.errorString();
        QFile::remove(temporary);
        return false;
    }
    QSaveFile committed(filePath);
    if (!committed.open(QIODevice::WriteOnly)) {
        m_lastError = committed.errorString();
        source.close();
        QFile::remove(temporary);
        return false;
    }
    while (!source.atEnd()) {
        const QByteArray block = source.read(1024 * 1024);
        if (block.isEmpty() && source.error() != QFileDevice::NoError) {
            m_lastError = source.errorString();
            committed.cancelWriting();
            source.close();
            QFile::remove(temporary);
            return false;
        }
        if (committed.write(block) != block.size()) {
            m_lastError = committed.errorString();
            committed.cancelWriting();
            source.close();
            QFile::remove(temporary);
            return false;
        }
    }
    source.close();
    if (!committed.commit()) {
        m_lastError = committed.errorString();
        QFile::remove(temporary);
        return false;
    }
    QFile::remove(temporary);
    return true;
}

} // namespace decolog::core
