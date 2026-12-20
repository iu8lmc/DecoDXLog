#include "core/ClubLogDownload.h"
#include "app/DecoLogController.h"
#include "app/NotificationPosition.h"

#include "core/NetworkError.h"
#include "core/Diagnostics.h"
#include "core/Performance.h"
#include "core/CloudSettings.h"
#include "core/SettingsTransfer.h"
#include "core/LotwReportText.h"
#include "core/QslUpload.h"
#include "core/QslPlanner.h"
#include "core/FileIdentity.h"
#include "core/ActivityReport.h"
#include "core/ClubLogCtyRequest.h"
#include "core/UsCallZones.h"
#include "core/ClubLogAccessGuard.h"
#include "core/LogMigration.h"
#include "../StartupTrace.h"

#include "core/Bands.h"
#include "core/Dates.h"
#include "core/Maidenhead.h"
#include "core/Modes.h"
#include "core/NewQsoFields.h"
#include "core/Spots.h"
#include "ThemeManager.h"

#include <QMetaObject>
#include <QPointer>
#include <QProcess>
#include <QCoreApplication>
#include <QBuffer>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QScreen>
#include <QMouseEvent>
#include <QWindow>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QSaveFile>
#include <QHostAddress>
#include <QLocale>
#include <QJsonArray>
#include <QScopeGuard>
#include <QScopedValueRollback>
#include <QThread>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QRegularExpression>
#include <QSettings>
#include <QSysInfo>
#include <QTimeZone>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUdpSocket>
#include <QXmlStreamWriter>
#include <QCryptographicHash>
#include <QLockFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QStandardPaths>
#include <limits>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace decolog::app {

QVariantMap DecoLogController::visibleNotificationPosition(int x, int y, int width, int height, int fallbackX, int fallbackY) const
{
    const auto screens = QGuiApplication::screens();
    QScreen *fallbackScreen = QGuiApplication::screenAt(QPoint(fallbackX, fallbackY));
    if (!fallbackScreen) fallbackScreen = QGuiApplication::primaryScreen();
    QList<QRect> areas;
    for (QScreen *screen : screens) areas.append(screen->availableGeometry());
    const QPoint result = notificationPosition(areas, QRect(x,y,width,height), QPoint(fallbackX,fallbackY), screens.indexOf(fallbackScreen));
    return {{QStringLiteral("x"), result.x()}, {QStringLiteral("y"), result.y()}};
}

using namespace decolog::core;

QVariantList DecoLogController::dxccChoices() const
{
    QVariantList out;
    for (const auto& entity : m_countries.entities())
        out << QVariantMap{{QStringLiteral("dxcc"), entity.dxcc}, {QStringLiteral("name"), entity.name},
                           {QStringLiteral("prefix"), entity.prefix}, {QStringLiteral("continent"), entity.continent},
                           {QStringLiteral("cqZone"), entity.cqZone}, {QStringLiteral("ituZone"), entity.ituZone}};
    return out;
}

QVariantMap DecoLogController::dxccZoneSuggestion(const QString& callsign, int selectedDxcc) const
{
    const auto entity = m_countries.lookup(callsign);
    if (!entity || (selectedDxcc > 0 && entity->dxcc != selectedDxcc))
        return {};
    return {{QStringLiteral("dxcc"), entity->dxcc}, {QStringLiteral("name"), entity->name},
            {QStringLiteral("cqZone"), entity->cqZone}, {QStringLiteral("ituZone"), entity->ituZone},
            {QStringLiteral("cqSource"), entity->cqZoneSource}, {QStringLiteral("ituSource"), entity->ituZoneSource},
            {QStringLiteral("version"), m_countries.version()}};
}

QVariantList DecoLogController::dxccZoneSuggestions(const QString& callsign) const
{
    QVariantList out;
    for (const auto& item : {qMakePair(&m_countriesDat, QStringLiteral("CTY.DAT")),
                             qMakePair(&m_countriesCsv, QStringLiteral("CTY.CSV"))}) {
        const auto entity = item.first->lookup(callsign);
        if (!entity) continue;
        out << QVariantMap{{QStringLiteral("source"), item.second}, {QStringLiteral("version"), item.first->version()},
                           {QStringLiteral("dxcc"), entity->dxcc}, {QStringLiteral("name"), entity->name},
                           {QStringLiteral("cqZone"), entity->cqZone}, {QStringLiteral("ituZone"), entity->ituZone},
                           {QStringLiteral("cqSource"), entity->cqZoneSource}, {QStringLiteral("ituSource"), entity->ituZoneSource}};
    }
    return out;
}

namespace {
bool reportDestinationIsProtected(const QString& destination, const QString& logPath);
QString countriesDatPath();
QString marathonSnapshot(const cqmarathon::Result& result, const QString& identity)
{
    const QByteArray id=identity.toUtf8();
    const QByteArray data=QByteArray::number(id.size())+':'+id+result.toJson().toJson(QJsonDocument::Compact);
    return QString::fromLatin1(QCryptographicHash::hash(data,QCryptographicHash::Sha256).toHex());
}
void removeMarathonFrequencyEvidence(QJsonObject& object)
{
    for (const QString& key : {QStringLiteral("selected"),QStringLiteral("zoneCandidates"),QStringLiteral("entityAlternatives"),QStringLiteral("zoneAlternatives")}) {
        QJsonArray rows; for (const auto& value : object.value(key).toArray()) {
            auto row=value.toObject(); row.remove(QStringLiteral("frequencyMhz")); row.remove(QStringLiteral("invalidFrequency")); rows.append(row);
        } object.insert(key,rows);
    }
    QJsonArray warnings; for (const auto& value : object.value(QStringLiteral("warnings")).toArray()) {
        const auto text=value.toString();
        if (!text.startsWith(QLatin1String("QSO ")) || (!text.contains(QLatin1String(": recorded frequency ")) && !text.contains(QLatin1String(": invalid recorded frequency;")))) warnings.append(value);
    } object.insert(QStringLiteral("warnings"),warnings);
}
QString marathonPreFrequencySnapshot(const cqmarathon::Result& result, const QString& identity)
{
    auto object=result.toJson().object(); removeMarathonFrequencyEvidence(object);
    const QByteArray id=identity.toUtf8(); const QByteArray data=QByteArray::number(id.size())+':'+id+QJsonDocument(object).toJson(QJsonDocument::Compact);
    return QString::fromLatin1(QCryptographicHash::hash(data,QCryptographicHash::Sha256).toHex());
}
QString marathonPrePropagationSnapshot(const cqmarathon::Result& result, const QString& identity)
{
    auto object=result.toJson().object();
    removeMarathonFrequencyEvidence(object);
    for (const QString& key : {QStringLiteral("selected"),QStringLiteral("zoneCandidates"),QStringLiteral("entityAlternatives"),QStringLiteral("zoneAlternatives")}) {
        QJsonArray rows; for (const auto& value : object.value(key).toArray()) {
            auto row=value.toObject(); row.remove(QStringLiteral("propMode")); row.remove(QStringLiteral("satName")); rows.append(row);
        } object.insert(key,rows);
    }
    const QByteArray id=identity.toUtf8(); const QByteArray data=QByteArray::number(id.size())+':'+id+QJsonDocument(object).toJson(QJsonDocument::Compact);
    return QString::fromLatin1(QCryptographicHash::hash(data,QCryptographicHash::Sha256).toHex());
}
// Snapshot representation immediately before own-grid evidence was added.
// Re-check the current location summary after restoring such a review.
QString marathonLegacySnapshot(const cqmarathon::Result& result, const QString& identity)
{
    auto object=result.toJson().object();
    removeMarathonFrequencyEvidence(object);
    object.remove(QStringLiteral("locationGrids")); object.remove(QStringLiteral("locationMissing")); object.remove(QStringLiteral("locationInvalid"));
    for (const QString& key : {QStringLiteral("selected"),QStringLiteral("zoneCandidates"),QStringLiteral("entityAlternatives"),QStringLiteral("zoneAlternatives")}) {
        QJsonArray rows; for (const auto& value : object.value(key).toArray()) { auto row=value.toObject(); row.remove(QStringLiteral("myGrid")); rows.append(row); }
        object.insert(key,rows);
    }
    QJsonArray warnings; for (const auto& value : object.value(QStringLiteral("warnings")).toArray())
        if (!value.toString().startsWith(QLatin1String("Multiple recorded own grid squares ("))) warnings.append(value);
    object.insert(QStringLiteral("warnings"),warnings);
    const QByteArray id=identity.toUtf8(); const QByteArray data=QByteArray::number(id.size())+':'+id+QJsonDocument(object).toJson(QJsonDocument::Compact);
    return QString::fromLatin1(QCryptographicHash::hash(data,QCryptographicHash::Sha256).toHex());
}
QVariantList marathonRows(const QList<cqmarathon::Entry>& entries)
{
    QVariantList list;
    for (const auto& entry : entries) list << QVariantMap{{QStringLiteral("qsoId"),entry.qsoId}, {QStringLiteral("call"),entry.call},
        {QStringLiteral("dxcc"),entry.dxcc}, {QStringLiteral("region"),entry.region}, {QStringLiteral("myGrid"),entry.myGrid}, {QStringLiteral("entityCode"),entry.entityCode},
        {QStringLiteral("entityBasis"),entry.entityBasis}, {QStringLiteral("cqZone"),entry.cqZone}, {QStringLiteral("band"),entry.band},
        {QStringLiteral("mode"),entry.mode}, {QStringLiteral("submode"),entry.submode}, {QStringLiteral("propMode"),entry.propMode}, {QStringLiteral("satName"),entry.satName},
        {QStringLiteral("frequencyMhz"),entry.frequencyMhz ? QVariant(*entry.frequencyMhz) : QVariant()}, {QStringLiteral("invalidFrequency"),entry.invalidFrequency},
        {QStringLiteral("timestamp"),entry.timestamp.toUTC().toString(Qt::ISODateWithMs)}};
    return list;
}
bool marathonTargetIsLog(const QString& targetPath, const QString& dbPath)
{
    if (dbPath.isEmpty() || dbPath==QLatin1String(":memory:")) return false;
    const QFileInfo target(targetPath), source(dbPath);
    for (const QString& suffix : QStringList{QString(),QStringLiteral("-wal"),QStringLiteral("-shm"),QStringLiteral("-journal")}) {
        const QFileInfo protectedFile(source.absoluteFilePath()+suffix);
        if (target.absoluteFilePath()==protectedFile.absoluteFilePath() ||
            (!target.canonicalFilePath().isEmpty() && target.canonicalFilePath()==protectedFile.canonicalFilePath())) return true;
    }
    return false;
}

// Un client che non si fa sentire da tre battiti (15 s l'uno) e' andato via.
constexpr qint64 kClientTimeoutMs = 45'000;
constexpr int kMaxActivity = 300;
constexpr int kMaxIncoming = 50;

QString nowUtcLabel()
{
    return QDateTime::currentDateTimeUtc().toString(QStringLiteral("HH:mm:ss"));
}

QString serviceLabel(const QString& service)
{
    if (service == QLatin1String("lotw"))    return QStringLiteral("LoTW");
    if (service == QLatin1String("qrz"))     return QStringLiteral("QRZ");
    if (service == QLatin1String("clublog")) return QStringLiteral("ClubLog");
    if (service == QLatin1String("eqsl"))    return QStringLiteral("eQSL");
    if (service == QLatin1String("card"))    return QStringLiteral("Card");
    return service;
}

QList<core::awards::AwardRulePackage> localAwardRulePackages()
{
    const QString testRoot=qEnvironmentVariable("DECODXLOG_DATA_ROOT");
    const QString base=testRoot.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
                                          : QDir(testRoot).filePath(QStringLiteral("Decodium-local/DecoDXLog"));
    const QString directory = QDir(base)
                                  .filePath(QStringLiteral("awards"));
    return core::awards::AwardRuleCatalog::loadDirectory(directory).packages();
}

const QStringList kServices{QStringLiteral("lotw"), QStringLiteral("qrz"), QStringLiteral("clublog"),
                            QStringLiteral("eqsl"), QStringLiteral("card")};

QString n1mmBand(const QString& adifBand, double mhz)
{
    // N1MM non trasmette la frequenza del QSO nel campo band: usa il bordo
    // basso della banda (20m = 14, 80m = 3.5). HamConnect usa proprio questo
    // valore per riconoscere la banda dell'attivazione.
    double lowMhz = 0.0;
    if (bands::edges(adifBand, &lowMhz, nullptr)) {
        QString value = QString::number(lowMhz, 'f', lowMhz < 10.0 ? 1 : 3);
        value.remove(QRegularExpression(QStringLiteral("0+$")));
        value.remove(QRegularExpression(QStringLiteral("\\.$")));
        return value;
    }
    if (mhz > 0.0) {
        QString value = QString::number(mhz, 'f', mhz < 10.0 ? 1 : 3);
        value.remove(QRegularExpression(QStringLiteral("0+$")));
        value.remove(QRegularExpression(QStringLiteral("\\.$")));
        return value;
    }
    QString value = adifBand.trimmed().toLower();
    if (value.endsWith(QLatin1Char('m')))
        value.chop(1);
    return value;
}

QString n1mmMode(const QString& mode)
{
    const QString upper = mode.trimmed().toUpper();
    return upper == QLatin1String("SSB") ? QStringLiteral("USB") : upper;
}

// La griglia gia' montata: le colonne, e per ogni riga (CW, digitale, fonia) una
// casella per colonna. Vuota dove non si e' lavorato: in QML resta un buco grigio.
QVariantMap slotGrid(const QList<LogDatabase::BandModeSlot>& worked, const QStringList& columns)
{
    struct Row { const char* group; QString label; };
    const QVector<Row> rows{
        {"CW",    QStringLiteral("CW")},
        {"DATA",  DecoLogController::tr("Digital")},
        {"PHONE", DecoLogController::tr("Phone")},
    };

    QVariantList out;
    for (const Row& r : rows) {
        QVariantList cells;
        for (const QString& band : std::as_const(columns)) {
            QVariantMap cell{{QStringLiteral("band"), band}, {QStringLiteral("count"), 0}};
            for (const auto& s : worked) {
                if (s.band != band || s.group != QLatin1String(r.group))
                    continue;
                // Le lettere sono quelle dei diplomi: L LoTW, e eQSL, C Club Log,
                // Q QRZ, K la cartolina in mano.
                QString marks;
                if (s.lotw)    marks += QLatin1Char('L');
                if (s.eqsl)    marks += QLatin1Char('e');
                if (s.clublog) marks += QLatin1Char('C');
                if (s.qrz)     marks += QLatin1Char('Q');
                if (s.card)    marks += QLatin1Char('K');
                cell[QStringLiteral("count")] = s.count;
                cell[QStringLiteral("confirmed")] = s.confirmed();
                cell[QStringLiteral("marks")] = marks;
                break;
            }
            cells << cell;
        }
        out << QVariantMap{{QStringLiteral("group"), QString::fromLatin1(r.group)},
                           {QStringLiteral("label"), r.label},
                           {QStringLiteral("cells"), cells}};
    }
    return QVariantMap{{QStringLiteral("bands"), columns}, {QStringLiteral("rows"), out}};
}

// Campi che la scheda del QSO mostra nelle sue schede; tutto il resto e' "ADIF extra".
const QStringList kKnownFields{
    QStringLiteral("CALL"), QStringLiteral("QSO_DATE"), QStringLiteral("TIME_ON"), QStringLiteral("QSO_DATE_OFF"),
    QStringLiteral("TIME_OFF"), QStringLiteral("BAND"), QStringLiteral("BAND_RX"), QStringLiteral("FREQ"),
    QStringLiteral("FREQ_RX"), QStringLiteral("MODE"), QStringLiteral("SUBMODE"), QStringLiteral("RST_SENT"),
    QStringLiteral("RST_RCVD"), QStringLiteral("GRIDSQUARE"), QStringLiteral("NAME"), QStringLiteral("QTH"),
    QStringLiteral("COUNTRY"), QStringLiteral("DXCC"), QStringLiteral("CQZ"), QStringLiteral("ITUZ"),
    QStringLiteral("CONT"), QStringLiteral("STATE"), QStringLiteral("CNTY"), QStringLiteral("IOTA"),
    QStringLiteral("SOTA_REF"), QStringLiteral("POTA_REF"), QStringLiteral("WWFF_REF"),
    QStringLiteral("SIG"), QStringLiteral("SIG_INFO"), QStringLiteral("PROP_MODE"),
    QStringLiteral("SAT_NAME"), QStringLiteral("SAT_MODE"), QStringLiteral("TX_PWR"), QStringLiteral("COMMENT"), QStringLiteral("NOTES"),
    QStringLiteral("STATION_CALLSIGN"), QStringLiteral("OPERATOR"), QStringLiteral("MY_GRIDSQUARE"),
    QStringLiteral("LOTW_QSL_SENT"), QStringLiteral("LOTW_QSLSDATE"), QStringLiteral("LOTW_QSL_RCVD"),
    QStringLiteral("LOTW_QSLRDATE"), QStringLiteral("QRZCOM_QSO_UPLOAD_STATUS"), QStringLiteral("QRZCOM_QSO_UPLOAD_DATE"),
    QStringLiteral("QRZCOM_QSO_DOWNLOAD_STATUS"), QStringLiteral("QRZCOM_QSO_DOWNLOAD_DATE"),
    QStringLiteral("CLUBLOG_QSO_UPLOAD_STATUS"), QStringLiteral("CLUBLOG_QSO_UPLOAD_DATE"),
    QStringLiteral("EQSL_QSL_SENT"), QStringLiteral("EQSL_QSLSDATE"), QStringLiteral("EQSL_QSL_RCVD"),
    QStringLiteral("EQSL_QSLRDATE"), QStringLiteral("QSL_SENT"), QStringLiteral("QSLSDATE"), QStringLiteral("QSL_RCVD"),
    QStringLiteral("QSLRDATE"), QStringLiteral("APP_DECOLOG_TAGS")};

QVariantMap positionMap(const std::optional<maidenhead::LatLon>& p)
{
    if (!p)
        return {};
    return {{QStringLiteral("lat"), p->lat}, {QStringLiteral("lon"), p->lon}};
}

} // namespace

DecoLogController::DecoLogController(QObject* parent)
    : QObject(parent)
{
    m_activityModel = new ActivityModel(kMaxActivity, this);
    m_freeDvReporter = new FreeDvReporterController(this);
    m_qslPlanPool.setMaxThreadCount(1);
    m_dxCampaignPool.setMaxThreadCount(1);
    m_dxCampaignMonitor.setInterval(1000);
    connect(&m_dxCampaignMonitor,&QTimer::timeout,this,[this] {
        if (m_shuttingDown || m_dxCampaign.isEmpty()) return;
        if (!m_dxCampaignContext || !dxcampaign::reviewContextCurrent(m_db,*m_dxCampaignContext) ||
            m_dxCampaignDataVersion<0 || m_db.dataVersion()!=m_dxCampaignDataVersion || m_logVersion!=m_dxCampaignLogVersion)
            refreshDxCampaign();
    });
    m_dxCampaignMonitor.start();
    m_dxWatchPool.setMaxThreadCount(1);
    m_activityReportPool.setMaxThreadCount(1);
    connect(this, &DecoLogController::logChanged, this, [this] {
        if (!m_shuttingDown && m_dxWatchPath!=m_db.path()) reloadDxCampaignWatches();
        if (!m_shuttingDown && !m_dxCampaign.isEmpty()) refreshDxCampaign();
        else if (!m_shuttingDown) emit dxCampaignChanged();
    });
    auto invalidateQslPlan = [this] {
        if (!m_qslPlanBusy && m_qslPlan.isEmpty()) return;
        ++m_qslPlanGeneration;
        m_qslPlanPool.clear();
        m_qslPlanSnapshot.reset();
        m_qslPlanBusy = false;
        m_qslPlanDataVersion=-1;
        m_qslPlanConnectionChanges=-1;
        m_qslPlanVersionTimer.stop();
        m_qslPlan.insert(QStringLiteral("stale"), true);
        emit qslPlanChanged();
    };
    connect(this, &DecoLogController::awardsChanged, this, invalidateQslPlan);
    connect(this, &DecoLogController::logChanged, this, invalidateQslPlan);
    m_qslPlanVersionTimer.setInterval(1000);
    connect(&m_qslPlanVersionTimer,&QTimer::timeout,this,[this,invalidateQslPlan] {
        if (m_qslPlanDataVersion<0 || !m_db.isOpen() || !m_db.fileIdentityMatchesOpen() || m_db.openGeneration()!=m_qslPlanOpenGeneration ||
            m_db.dataVersion()!=m_qslPlanDataVersion || m_qslPlanConnectionChanges<0 || m_db.connectionChanges()!=m_qslPlanConnectionChanges) invalidateQslPlan();
    });
    m_traffic = new TrafficMonitor(&m_udp, &m_decoLink, this);
    // I conteggi si rifanno un attimo dopo che il log e' cambiato, non mentre
    // si registra: una raffica di QSO costa un conteggio solo.
    m_countsTimer.setSingleShot(true);
    m_countsTimer.setInterval(400);
    connect(&m_countsTimer, &QTimer::timeout, this, [this] {
        // Si contano su un altro filo, con una connessione propria al log.
        if (!m_db.isOpen() || m_db.path().isEmpty() || m_db.path() == QLatin1String(":memory:")) {
            m_counts.valid = false;
            emit countsChanged();
            return;
        }
        const QString path = m_db.path();
        QPointer<DecoLogController> self(this);
        m_countsPool.start([self, path] {
            LogDatabase db;
            if (!db.open(path))
                return;
            Counts c;
            c.qsos = db.qsoCount();
            c.dirty = db.dirtyCount();
            c.conflicts = db.conflictCount();
            c.missingDxcc = static_cast<int>(db.idsWithoutDxcc().size());
            const QList<QVariantMap> summary = db.qslSummary();
            db.close();
            QMetaObject::invokeMethod(
                self.data(),
                [self, c, summary]() mutable {
                    if (!self)
                        return;
                    for (QVariantMap row : summary) {
                        row[QStringLiteral("label")] = serviceLabel(row.value(QStringLiteral("service")).toString());
                        c.qslSummary << row;
                    }
                    c.valid = true;
                    self->m_counts = c;
                    emit self->countsChanged();
                },
                Qt::QueuedConnection);
        });
    });
    m_countsPool.setMaxThreadCount(1);
    m_backupPool.setMaxThreadCount(1);
    connect(this, &DecoLogController::logChanged, this, [this] { m_countsTimer.start(); });
    // Register before QML observers: a notification must expose fresh data.
    connect(this, &DecoLogController::logChanged, this, [this] {
        m_gridPointsValid = false;
    });
    QSettings s;
    m_udpPort = s.value(QStringLiteral("udp/port"), 2237).toInt();
    m_multicast = s.value(QStringLiteral("udp/multicastGroup")).toString();
    m_udpForward = s.value(QStringLiteral("udp/forward")).toString();
    m_n1mmPort = s.value(QStringLiteral("n1mm/port"), 0).toInt();
    m_apiPort = s.value(QStringLiteral("api/port"), 0).toInt();
    m_apiToken = s.value(QStringLiteral("api/token")).toString();
    m_apiReadOnlyToken = s.value(QStringLiteral("api/readOnlyToken")).toString();
    connect(&m_n1mm, &N1mmReceiver::contactReceived, this, [this](const AdifRecord& record, const QString&) {
        onQsoReceived(record, QStringLiteral("n1mm"), QStringLiteral("N1MM Logger+"));
    });
    connect(&m_n1mm, &N1mmReceiver::contactReplaced, this, &DecoLogController::onN1mmReplaced);
    connect(&m_n1mm, &N1mmReceiver::contactDeleted, this, &DecoLogController::onN1mmDeleted);
    m_udp.setForwardTargets(UdpReceiver::parseTargets(m_udpForward));
    m_udp.setPreferLoggedAdif(s.value(QStringLiteral("udp/preferLoggedAdif"), true).toBool());
    m_followDx = s.value(QStringLiteral("udp/followDxCall"), true).toBool();
    m_db.setDedupWindows(s.value(QStringLiteral("log/dedupDigitalMinutes"), 2).toInt() * 60,
                         s.value(QStringLiteral("log/dedupManualMinutes"), 10).toInt() * 60);

    m_backupEnabled = s.value(QStringLiteral("backup/enabled"), true).toBool();
    m_backupDir = s.value(QStringLiteral("backup/dir")).toString();
    m_backupTime = s.value(QStringLiteral("backup/time"), QStringLiteral("02:00")).toString();
    m_backupKeep = s.value(QStringLiteral("backup/keep"), 14).toInt();

    m_cloudServer = s.value(QStringLiteral("cloud/server")).toString();
    m_autoSync = s.value(QStringLiteral("cloud/autoSync"), QStringLiteral("qso+5min")).toString();
    m_conflictPolicy = s.value(QStringLiteral("cloud/conflictPolicy"), QStringLiteral("lastEdit")).toString();

    connect(&m_udp, &UdpReceiver::qsoReceived, this, &DecoLogController::onQsoReceived);
    connect(&m_udp, &UdpReceiver::loggedAdifRejected, this, [this](const QString& client, bool conflicting) {
        addActivity(QStringLiteral("UDP"), conflicting
            ? tr("%1: ADIF rejected because repeated fields have different values; checking for a structured QSO.").arg(client)
            : tr("%1: malformed ADIF rejected; checking for a structured QSO.").arg(client), QStringLiteral("warning"));
    });
    connect(&m_udp, &UdpReceiver::listeningChanged, this, &DecoLogController::udpChanged);
    connect(&m_udp, &UdpReceiver::clientSeen, this, [this](const UdpClientInfo& c) {
        const bool wasConnected = clientConnected();
        const bool changed = c.id != m_clientName || (!c.version.isEmpty() && c.version != m_clientVersion);
        m_clientName = c.id;
        if (!c.version.isEmpty())
            m_clientVersion = c.version;
        m_clientLastSeen = c.lastSeen;
        if (!wasConnected)
            addActivity(QStringLiteral("UDP"), tr("%1 connected from %2").arg(c.id, c.address.toString()));
        if (changed || !wasConnected)
            emit clientChanged();
    });
    connect(&m_udp, &UdpReceiver::clientClosed, this, [this](const QString& id) {
        addActivity(QStringLiteral("UDP"), tr("%1 closed").arg(id));
        m_clientLastSeen = {};
        m_status = {};
        emit clientChanged();
    });
    connect(&m_udp, &UdpReceiver::statusReceived, this,
            [this](const QString&, const wsjtx::Status& st) {
                const bool dxChanged = st.dxCall != m_status.dxCall;
                const bool gridChanged = st.deGrid != m_status.deGrid;
                m_status = st;
                emit clientChanged();
                // Dove si e' adesso lo sa solo questo computer: il Cloud lo
                // riceve perche' lo si veda da lontano, con misura.
                reportPresenceToCloud();
                if (gridChanged)
                    emit stationChanged();
                maybeCreateProfileFromDecodium();
                // Il nominativo che Decodium sta lavorando e' quello che interessa
                // adesso: il pannello a destra lo segue da solo.
                if (m_followDx && dxChanged && !st.dxCall.isEmpty())
                    setLookupCall(st.dxCall);
            });

    m_clientWatch.setInterval(5000);
    connect(&m_clientWatch, &QTimer::timeout, this, [this] {
        if (m_clientLastSeen.isValid()
            && m_clientLastSeen.msecsTo(QDateTime::currentDateTimeUtc()) > kClientTimeoutMs) {
            addActivity(QStringLiteral("UDP"), tr("%1 not heard for 45 s").arg(m_clientName), QStringLiteral("warning"));
            m_clientLastSeen = {};
            emit clientChanged();
        }
    });
    m_clientWatch.start();

    loadCountries();
    const QFileInfo initialDat(countriesDatPath());
    if (!initialDat.exists() || m_countriesDat.isEmpty() || m_countriesDat.version()<m_countriesCsv.version()
        || initialDat.lastModified().daysTo(QDateTime::currentDateTime()) > 30)
        QTimer::singleShot(initialDat.exists() ? 5000 : 0, this, [this] {
            // A pending transfer may need this exact destination file state
            // for the operator to resolve a CSV/DAT conflict. Manual update
            // remains available from Setup while the conflict is reviewed.
            if (m_countryImportConflict) m_countryUpdateDeferred=true;
            else updateCountriesDat();
        });

    m_awardFilter.band = s.value(QStringLiteral("awards/band")).toString();
    m_awardFilter.modeGroup = s.value(QStringLiteral("awards/modeGroup")).toString();
    m_awardFilter.confirmLotw = s.value(QStringLiteral("awards/confirmLotw"), true).toBool();
    m_awardFilter.confirmCard = s.value(QStringLiteral("awards/confirmCard"), true).toBool();
    m_awardFilter.confirmEqsl = s.value(QStringLiteral("awards/confirmEqsl"), false).toBool();
    // Il profilo ufficiale ARRL esclude i 60 metri; il valore true salvato e'
    // l'override personale dell'operatore.
    m_awardFilter.count60m = s.value(QStringLiteral("awards/count60m"), false).toBool();
    // Un account DXCC ufficiale non deve sommare automaticamente casa,
    // portatile e altri nominativi. Per una nuova installazione si parte dal
    // profilo attivo; una scelta gia' salvata (anche "All stations" = 0) e'
    // invece una decisione esplicita dell'operatore e viene rispettata.
    m_awardFilter.stationProfileId = s.contains(QStringLiteral("awards/profile"))
        ? s.value(QStringLiteral("awards/profile")).toLongLong()
        : (m_profiles ? m_profiles->activeProfileId() : 0);
    m_awardFilter.tag = s.value(QStringLiteral("awards/tag")).toString();
    // Le conferme scelte per i singoli diplomi.
    s.beginGroup(QStringLiteral("awards/credits"));
    for (const QString& award : s.childKeys())
        m_awardFilter.credits.insert(award, s.value(award).toString().split(QLatin1Char(','), Qt::SkipEmptyParts));
    s.endGroup();
    // Gli award si ricalcolano quando il log cambia, e solo quando qualcuno li guarda.
    // I diplomi e le statistiche di tutto il log si rifanno quando si smette di
    // scrivere, non a ogni QSO: rifarli subito voleva dire tenere il programma
    // fermo proprio mentre si registra, che in gara e' il momento peggiore.
    m_statsDebounce.setSingleShot(true);
    m_statsDebounce.setInterval(1200);
    m_statsPool.setMaxThreadCount(1);
    connect(&m_statsDebounce, &QTimer::timeout, this, [this] {
        // Diplomi, FT2 e conti si rifanno tutti in secondo piano; fino al
        // risultato vale quello di prima, senza fermare la finestra.
        refreshStatsInBackground();
    });
    connect(this, &DecoLogController::logChanged, this, [this] { m_statsDebounce.start(); });
    // DecoLink: il log verso Decodium. I dati li fornisce il controller.
    m_decoLinkEnabled = s.value(QStringLiteral("decolink/enabled"), true).toBool();
    m_decoLinkPort = s.value(QStringLiteral("decolink/port"), DecoLinkServer::kDefaultPort).toInt();
    m_hamHubLinkEnabled = s.value(QStringLiteral("hamhublink/enabled"), true).toBool();
    m_hamHubLinkPort = s.value(QStringLiteral("hamhublink/port"), decoportlog::kDefaultSessionPort).toInt();
    m_decoLink.workedRows = [this] {
        return m_db.workedRows(m_awardFilter.confirmLotw, m_awardFilter.confirmCard, m_awardFilter.confirmEqsl);
    };
    // L'elenco per Decodium si prepara su un altro filo, con una connessione
    // sua: su un log da un milione sono decine di secondi, e il programma non
    // deve fermarsi quando Decodium si collega.
    m_linkPool.setMaxThreadCount(1);
    m_importPool.setMaxThreadCount(1);
    m_exportPool.setMaxThreadCount(1);
    m_statsViewPool.setMaxThreadCount(1);
    m_callInfoPool.setMaxThreadCount(1);
    // Ogni cambio del log fa vecchi i conti dell'entita' nella scheda.
    connect(this, &DecoLogController::logChanged, this, [this] { ++m_logVersion; });
    m_decoLink.buildSnapshot = [this](std::function<void(const QList<QByteArray>&)> done) {
        const bool lotw = m_awardFilter.confirmLotw;
        const bool card = m_awardFilter.confirmCard;
        const bool eqsl = m_awardFilter.confirmEqsl;
        const QString path = m_db.path();
        if (path.isEmpty() || path == QLatin1String(":memory:")) {
            done(DecoLinkServer::snapshotLines(m_db.workedRows(lotw, card, eqsl)));
            return;
        }
        QPointer<DecoLogController> self(this);
        m_linkPool.start([self, path, lotw, card, eqsl, done] {
            QList<QByteArray> lines;
            {
                LogDatabase db;
                if (db.open(path))
                    lines = DecoLinkServer::snapshotLines(db.workedRows(lotw, card, eqsl));
            }
            QMetaObject::invokeMethod(
                self.data(), [self, done, lines] {
                    if (self)
                        done(lines);
                },
                Qt::QueuedConnection);
        });
    };
    m_decoLink.awardState = [this] { return decoLinkAward(); };
    m_decoLink.resolveQuery = [this](const QJsonObject& q) { return decoLinkQuery(q); };
    connect(&m_decoLink, &DecoLinkServer::listeningChanged, this, &DecoLogController::decoLinkChanged);
    connect(&m_decoLink, &DecoLinkServer::listeningRecovered, this, [this] {
        addActivity(QStringLiteral("LINK"),
                    tr("DecoLink: the port is free again, listening on 127.0.0.1:%1").arg(m_decoLinkPort),
                    QStringLiteral("success"));
    });
    connect(&m_decoLink, &DecoLinkServer::clientsChanged, this, [this] {
        const int n = m_decoLink.clientCount();
        static int previous = 0;
        if (n != previous)
            addActivity(QStringLiteral("LINK"), n > previous ? tr("DecoLink: client connected (%1)").arg(n)
                                                             : tr("DecoLink: client disconnected (%1 left)").arg(n));
        previous = n;
        emit decoLinkChanged();
    });
    // HH su DecoPort: chi si collega, e se i QSO sono arrivati.
    connect(&m_hamHubLink, &DecoPortLogServer::clientsChanged, this, [this] {
        static int previous = 0;
        const int n = m_hamHubLink.clientCount();
        if (n != previous)
            addActivity(QStringLiteral("HAMHUB"), n > previous ? tr("HH connected over DecoPort")
                                                                : tr("HH disconnected"));
        previous = n;
        emit hamHubLinkChanged();
    });
    connect(&m_hamHubLink, &DecoPortLogServer::qsoAcked, this, [this] { emit hamHubLinkChanged(); });
    connect(&m_hamHubLink, &DecoPortLogServer::qsoGaveUp, this, [this](qint64 id) {
        addActivity(QStringLiteral("HAMHUB"), tr("HH did not confirm QSO #%1: it was not delivered over DecoPort").arg(id),
                    QStringLiteral("warning"));
        emit hamHubLinkChanged();
    });
    connect(&m_hamHubLink, &DecoPortLogServer::diagnostic, this,
            [this](const QString& line) { addActivity(QStringLiteral("HAMHUB"), line, QStringLiteral("warning")); });
    // Lo stato dell'award non a ogni QSO di un import: al piu' uno al secondo.
    m_decoLinkAwardDebounce.setSingleShot(true);
    m_decoLinkAwardDebounce.setInterval(1000);
    connect(&m_decoLinkAwardDebounce, &QTimer::timeout, this, [this] { m_decoLink.broadcastAward(); });
    // Il broadcast dei diplomi lo fa il conto in secondo piano, quando ha finito.

    // Un cty.csv nuovo cambia i nomi delle entita'.
    connect(this, &DecoLogController::countriesChanged, this, [this] {
        m_awardsDirty = m_globalAwardsDirty = true;
        emit awardsChanged();
    });

    m_credentials = new CredentialStore(QStringLiteral("DecoDXLog"), this);
    m_credentialTransfer = new core::CredentialTransferJob(m_credentials, &m_db, this);
    m_credentialTransfer->setLegacyClubLogKeyLoaded([this](const QString& key) {
        return m_qsl && (m_qsl->adoptSecureLegacyClubLogApiKey(key) || m_qsl->clubLogApiKey()==key.trimmed());
    });
    m_credentialTransfer->setClusterCommandsImporter([this](const QVariantMap& source,const QString& commands) {
        return m_cluster && m_cluster->restoreProtectedCommands(source,commands);
    });
    m_credentialTransfer->setImportPreflight([this] {
        if (!m_qsl || m_qsl->busy()) return false;
        for (const auto* service : {"lotw", "qrzlogbook", "clublog", "eqsl", "crx", "hrdlog", "wavelog"})
            m_qsl->setAutoUpload(QLatin1String(service), false);
        return true;
    });
    m_credentialTransfer->setServicePreflight([this](const QString& service) {
        if (service != QLatin1String("hamhub")) return true;
        setHamHubLinkEnabled(false);
        QSettings settings;
        settings.setValue(QStringLiteral("hamhublink/enabled"), false);
        settings.sync();
        return settings.status() == QSettings::NoError && !m_hamHubLinkEnabled && !m_hamHubLink.isListening();
    });
    for (auto* verifier : {&m_qrzProfile, &m_hamqthProfile})
        verifier->setCredentialReaders(
            [this](const QString& service) {
                return m_credentials->hasSecret(service) ? m_credentials->account(service) : QString();
            },
            [this](const QString& service, std::function<void(const QString&, const QString&)> done) {
                m_credentials->readSecret(service, std::move(done));
            });
    connect(&m_qrzProfile, &CallbookProfileVerifier::changed, this, &DecoLogController::qrzProfileChanged);
    connect(&m_eqslMembers, &EqslMemberList::changed, this, [this] {
        ++m_eqslMemberRevision;
        emit eqslMembersChanged();
    });
    m_eqslMembers.start();
    connect(&m_hamqthProfile, &CallbookProfileVerifier::changed, this, &DecoLogController::hamqthProfileChanged);
    connect(m_credentials, &CredentialStore::finished, this,
            [this](const QString& service, bool ok, const QString& message) {
                // Mai il segreto: solo il servizio e l'esito.
                addActivity(QStringLiteral("KEYS"), QStringLiteral("%1: %2").arg(service, message),
                            ok ? QStringLiteral("info") : QStringLiteral("error"));
                // La password del collegamento con HH: la sessione si riapre con la nuova chiave.
                if (service == QLatin1String("hamhub"))
                    startHamHubLink();
                if (service == QLatin1String("clublog"))
                    emit ctyChanged();
                // Credenziali cambiate: la sessione del callbook va rifatta.
                if (service == QLatin1String("qrz") || service == QLatin1String("hamqth")) {
                    m_callbook.reset();
                    (service == QLatin1String("qrz") ? m_qrzProfile : m_hamqthProfile).invalidateCredentials();
                    m_primaryProfileAttempted.clear();
                    m_callbookErrors.clear();
                    m_callbookStatus.clear();
                    updateCallbookProfiles();
                    emit callbookChanged();
                    requestCallbook();
                }
            });

    m_callbook.setCredentialReaders(
        [this](const QString& service) {
            return m_credentials->hasSecret(service) ? m_credentials->account(service) : QString();
        },
        [this](const QString& service, std::function<void(const QString&, const QString&)> done) {
            if (!m_credentials->hasSecret(service)) {
                done({}, tr("no credentials configured"));
                return;
            }
            m_credentials->readSecret(service, std::move(done));
        });
    m_callbook.setProvider(CallbookClient::providerFromId(
        s.value(QStringLiteral("callbook/provider"), QStringLiteral("off")).toString()));
    m_callbookAutofill = s.value(QStringLiteral("callbook/autofill"), true).toBool();
    // Completare i QSO appena scritti: chi ha un callbook lo vuole, e chi non
    // ce l'ha non se ne accorge.
    m_callbookComplete = s.value(QStringLiteral("callbook/completeLogged"), true).toBool();
    m_callbookFallback = s.value(QStringLiteral("callbook/fallback"), true).toBool();
    m_callbook.setFallbackEnabled(m_callbookFallback);
    connect(&m_callbook, &CallbookClient::providerResult, this,
            [this](const QString& call, const QString& provider, const QString& returned) {
        if (call != m_lookupCall || (provider != QLatin1String("qrz") && provider != QLatin1String("hamqth")))
            return;
        m_primaryProfileAttempted.insert(provider);
        auto& verifier = provider == QLatin1String("qrz") ? m_qrzProfile : m_hamqthProfile;
        if (!returned.isEmpty() && returned.trimmed().compare(call, Qt::CaseInsensitive) == 0)
            verifier.observeVerified(call, returned);
        else
            verifier.observeUnverified(call);
    });
    connect(&m_callbook, &CallbookClient::found, this, [this](const QString& call, const CallbookRecord& record) {
        m_callbookResults.insert(call, record.toMap());
        finishCallbookProfiles(call);
        m_callbookErrors.remove(call);
        if (call == m_callbookPending)
            m_callbookPending.clear();
        m_callbookStatus = tr("%1: %2 found").arg(record.source, call);
        emit callbookChanged();
        if (call == m_lookupCall)
            refreshCallInfo();
        // Chi aspettava l'email di questo nominativo — l'invio delle QSL —
        // la riceve adesso, una risposta per tutti.
        const QString email = record.email.trimmed();
        for (const auto& done : m_awaitingEmail.take(call)) {
            done(email, email.isEmpty()
                            ? tr("%1 is in the callbook but has no email there").arg(call)
                            : QString());
        }
        // I QSO che aspettavano questo nominativo si completano adesso.
        const QList<qint64> waiting = m_awaitingCallbook.take(call);
        for (qint64 id : waiting) {
            const QStringList filled = applyCallbookToQso(id, record.toMap());
            if (!filled.isEmpty()) {
                addActivity(QStringLiteral("CALLBOOK"),
                            tr("%1: %2 completed from %3 (%4)")
                                .arg(call, tr("QSO"), record.source, filled.join(QStringLiteral(", "))),
                            QStringLiteral("success"));
            }
        }
    });
    connect(&m_callbook, &CallbookClient::failed, this, [this](const QString& call, const QString& message) {
        m_callbookErrors.insert(call, message);
        finishCallbookProfiles(call);
        if (call == m_callbookPending)
            m_callbookPending.clear();
        // Chi aspettava resta com'e': un QSO senza nome e' meglio di un QSO con
        // un nome inventato.
        m_awaitingCallbook.remove(call);
        for (const auto& done : m_awaitingEmail.take(call))
            done(QString(), message);
        // Credenziali sbagliate o rete assente: una riga nel registro, non una per nominativo.
        if (message != m_callbookStatus && !message.contains(QLatin1String("not found"), Qt::CaseInsensitive))
            addActivity(QStringLiteral("CALLBOOK"), message, QStringLiteral("warning"));
        m_callbookStatus = message;
        emit callbookChanged();
        if (call == m_lookupCall)
            refreshCallInfo();
    });
    // La coda dei lavori di gruppo: una ricerca ogni mezzo secondo, cosi' il
    // servizio non si arrabbia e il programma resta vivo.
    m_callbookQueueTimer.setInterval(500);
    connect(&m_callbookQueueTimer, &QTimer::timeout, this, &DecoLogController::serveCallbookQueue);

    // Si cerca quando si smette di scrivere, non a ogni lettera.
    m_callbookDebounce.setSingleShot(true);
    m_callbookDebounce.setInterval(600);
    connect(&m_callbookDebounce, &QTimer::timeout, this, &DecoLogController::requestCallbook);

    m_backupTimer.setInterval(60'000);
    connect(&m_backupTimer, &QTimer::timeout, this, &DecoLogController::checkBackupSchedule);

    m_lotwAutoHours = s.value(QStringLiteral("lotw/autoSyncHours"), 12).toInt();
    m_confirmAutoHours = s.value(QStringLiteral("confirmations/autoSyncHours"), 12).toInt();
    m_confirmQrzAuto = s.value(QStringLiteral("confirmations/qrzAutomatic"), false).toBool();
    m_recoveryEnabled = s.value(QStringLiteral("decodium/recoverFromLog"), true).toBool();
    m_decodiumLogPath = s.value(QStringLiteral("decodium/logPath")).toString();
    m_recoveryPool.setMaxThreadCount(1);
    m_ctyPool.setMaxThreadCount(1);
    // Il cty.xml di Club Log, se c'e', si legge su un altro filo: sono alcuni MB.
    QTimer::singleShot(0, this, &DecoLogController::loadClubLogCty);
    m_recoveryTimer.setInterval(5 * 60'000);
    connect(&m_recoveryTimer, &QTimer::timeout, this, &DecoLogController::checkDecodiumRecovery);
    connect(&m_lotw, &LotwClient::finished, this, &DecoLogController::onLotwReport);
    connect(&m_confirmDownloader, &ConfirmationDownloader::finished, this, &DecoLogController::onConfirmationReport);
    connect(&m_eqslCards, &EqslCardFetcher::ready, this,
            [this](const QString& key, const QString& file, const QString& error) {
                emit eqslCardReady(key, file.isEmpty() ? QString() : QUrl::fromLocalFile(file).toString(), error);
            });
    connect(&m_lotw, &LotwClient::progress, this, [this](qint64 bytes) {
        m_lotwStatus = tr("LoTW: downloading… %1 kB").arg(bytes / 1024);
        emit lotwChanged();
    });
    // Il sync automatico si controlla ogni dieci minuti; il primo poco dopo
    // l'avvio, quando la finestra e' gia' su.
    m_lotwTimer.setInterval(10 * 60'000);
    connect(&m_lotwTimer, &QTimer::timeout, this, &DecoLogController::checkLotwSchedule);
    connect(&m_lotwTimer, &QTimer::timeout, this, &DecoLogController::checkConfirmSchedule);
}

void DecoLogController::testPointer(QObject* target, const QString& kind, qreal x, qreal y)
{
    auto* window = qobject_cast<QWindow*>(target);
    if (!window)
        return;
    const QPointF local(x, y);
    const QPointF global = window->mapToGlobal(local);
    QEvent::Type type = QEvent::MouseMove;
    Qt::MouseButton button = Qt::NoButton;
    Qt::MouseButtons buttons = Qt::LeftButton;
    if (kind == QLatin1String("press")) {
        type = QEvent::MouseButtonPress;
        button = Qt::LeftButton;
    } else if (kind == QLatin1String("hover")) {
        buttons = Qt::NoButton;
    } else if (kind == QLatin1String("release")) {
        type = QEvent::MouseButtonRelease;
        button = Qt::LeftButton;
        buttons = Qt::NoButton;
    }
    QMouseEvent event(type, local, local, global, button, buttons, Qt::NoModifier);
    QCoreApplication::sendEvent(window, &event);
}

DecoLogController::~DecoLogController()
{
    // Chiudendo il programma i membri si distruggono uno per uno, e alcuni
    // mandano ancora un segnale mentre se ne vanno: DecoLink, fermandosi,
    // dice che i client se ne sono andati, e quel segnale scriveva nel
    // registro attivita' — che a quel punto era gia' stato distrutto. Era la
    // caduta "in emplace<QVariant>" del registro di Windows, dalla 1.7 in poi.
    // Adesso DecoLink si ferma qui, con tutto ancora in piedi, e poi niente di
    // quello che resta puo' piu' chiamare questo oggetto.
    shutdown();
}

void DecoLogController::shutdown()
{
    if (m_shuttingDown)
        return;
    m_shuttingDown = true;

    // Fermare prima le sorgenti di eventi: durante la distruzione non devono
    // piu' arrivare datagrammi, scadenze o callback che riempiono l'attivita'.
    m_clientWatch.stop();
    m_recoveryTimer.stop();
    m_lotwTimer.stop();
    m_statsDebounce.stop();
    m_callbookQueueTimer.stop();
    m_callbookDebounce.stop();
    m_countsTimer.stop();
    m_backupTimer.stop();
    m_decoLinkAwardDebounce.stop();
    m_freezeBeat.stop();
    m_udp.stop();
    m_n1mm.stop();
    m_api.stop();
    m_decoLink.stop();
    m_hamHubLink.stop();

    if (m_contestAudio)
        m_contestAudio->stop();
    if (m_dvk)
        m_dvk->stop();
    if (m_rig)
        m_rig->shutdown();
    if (m_cluster)
        m_cluster->stopVoice();
    if (m_chat)
        m_chat->disconnectChat();

    // Le richieste gia' in esecuzione terminano sulle loro copie e non hanno
    // piu' motivo di produrre un risultato; quelle in coda non devono allungare
    // l'uscita dell'applicazione.
    ++m_statsGeneration;
    ++m_logVersion;
    m_statsLatest->fetch_add(1);
    ++m_qslPlanGeneration;
    ++m_dxCampaignGeneration;
    ++m_activityReportGeneration;
    if (m_importPreviewCancel) m_importPreviewCancel->store(true);
    for (QThreadPool* pool : {&m_ctyPool, &m_recoveryPool, &m_statsPool, &m_qslPlanPool, &m_dxCampaignPool, &m_dxWatchPool, &m_activityReportPool,
                              &m_countsPool, &m_backupPool, &m_linkPool,
                              &m_statsViewPool, &m_callInfoPool})
        pool->clear();
    // A confirmed import or mutation may be queued behind an earlier scan.
    // Do not silently discard accepted writes when the application closes.
    // Wait while this object and all the callbacks' targets are still alive.
    if (m_bulkProgress < 0 && m_importProgress < 0)
        m_importPool.clear();
    m_importPool.waitForDone();
    m_qslPlanPool.waitForDone();
    m_dxCampaignPool.waitForDone();
    m_dxWatchPool.waitForDone();
    m_activityReportPool.waitForDone();
    // ADIF exports use QSaveFile and must also finish once accepted.
    m_exportPool.waitForDone();
}

// Diplomi e statistiche di tutto il log, calcolati fuori dal thread della
// finestra: su un log di quindicimila QSO sono un quarto di secondo abbondante,
// e in gara un quarto di secondo fermo dopo ogni QSO si sente.
//
// Il thread lavora su copie (il percorso del log, il filtro, i nomi delle
// entita') e su una connessione sua: niente di quello che tocca e' condiviso
// con la finestra. Il risultato torna qui con un evento, e se nel frattempo e'
// partito un calcolo piu' nuovo, o e' cambiato il filtro, si butta.
void DecoLogController::refreshStatsInBackground()
{
    if (!m_db.isOpen())
        return;
    const QString path = m_db.path();
    const AwardStatsOrigin origin{path,m_db.identity(),m_db.openFileIdentity(),m_db.openGeneration(),m_logVersion};
    const AwardFilter filter = m_awardFilter;
    QHash<int, QString> names;
    for (const auto& entity : m_countries.entities())
        names.insert(entity.dxcc, entity.name);
    const quint64 generation = ++m_statsGeneration;
    const qint64 startedAt = QDateTime::currentMSecsSinceEpoch();
    QPointer<DecoLogController> self(this);
    const AwardCalculator calc = awardCalculator(names);

    m_statsPool.start([self, path, origin, filter, calc, generation, startedAt] {
        LogDatabase db;
        const auto failOpen = [self,origin,generation] {
            if (!self) return;
            QMetaObject::invokeMethod(self.data(), [self,origin,generation] {
                if (!self || generation!=self->m_statsGeneration || self->m_db.path()!=origin.path ||
                    self->m_db.openGeneration()!=origin.openGeneration || self->m_logVersion!=origin.logVersion) return;
                self->m_awardCache.clear(); self->m_globalAwardCache.clear();
                self->m_awardsDirty=false; self->m_globalAwardsDirty=false;
                self->m_awardCalculationError=tr("Cannot open the log for award calculation; check the file and reopen it.");
                emit self->awardsChanged();
            }, Qt::QueuedConnection);
        };
        if (!awards::openStatsDatabase(db,path)) { failOpen(); return; }
        if (path != QLatin1String(":memory:") && (db.identity()!=origin.identity || db.openFileIdentity()!=origin.fileIdentity || !db.fileIdentityMatchesOpen())) {
            failOpen();
            return;
        }
        QString awardError;
        const QList<AwardResult> awards = calc.compute(db, filter, nullptr, &awardError);
        // Quelli di tutto il log, per Decodium: prima si rifacevano sul filo
        // dell'interfaccia alla prima domanda di DecoLink dopo ogni QSO.
        AwardFilter all;
        all.confirmLotw = filter.confirmLotw;
        all.confirmCard = filter.confirmCard;
        all.confirmEqsl = filter.confirmEqsl;
        all.count60m = filter.count60m;
        all.credits = filter.credits;
        // Senza banda, modo, profilo o etichetta scelti sono gli stessi: un
        // conto solo, che su un log grande sono secondi risparmiati.
        const bool unfiltered = filter.canReuseForGlobal();
        QString globalError;
        const QList<AwardResult> global = unfiltered ? awards : calc.compute(db, all, nullptr, &globalError);
        const Ft2Award ft2 = db.ft2Award();
        const QList<CountRow> bands = db.countByBand();
        const QList<CountRow> modes = db.countByMode();
        db.close();

        QMetaObject::invokeMethod(
            self.data(),
            [self, origin, filter, awards, global, awardError, globalError, ft2, bands, modes, generation, startedAt] {
                if (!self || generation != self->m_statsGeneration)
                    return;
                const AwardStatsOrigin current{self->m_db.path(),self->m_db.identity(),self->m_db.openFileIdentity(),self->m_db.openGeneration(),self->m_logVersion};
                if (!origin.matches(current) || !self->m_db.fileIdentityMatchesOpen()) {
                    if (self->m_db.isOpen() && self->m_db.fileIdentityMatchesOpen()) self->scheduleStatsRefresh();
                    return;
                }
                self->recordUiLatency(QStringLiteral("stats.awards"),
                                      QDateTime::currentMSecsSinceEpoch() - startedAt);
                const AwardFilter& now = self->m_awardFilter;
                const bool sameGlobal = now.hasSameGlobalSettings(filter);
                if (sameGlobal) {
                    self->m_globalAwardCache = global;
                    self->m_globalAwardsDirty = false;
                } else {
                    self->m_globalAwardsDirty = true;
                    self->scheduleStatsRefresh();
                }
                const bool sameFilter = now.band == filter.band && now.modeGroup == filter.modeGroup
                                        && now.confirmLotw == filter.confirmLotw
                                        && now.confirmCard == filter.confirmCard
                                        && now.confirmEqsl == filter.confirmEqsl
                                        && now.count60m == filter.count60m
                                        && now.stationProfileId == filter.stationProfileId
                                        && now.awardAccountUuid == filter.awardAccountUuid
                                        && now.tag == filter.tag
                                        && now.credits == filter.credits;
                if (sameFilter) {
                    self->m_awardCache = awards;
                    self->m_awardCalculationError = awardError;
                    self->m_awardsDirty = false;
                }
                QVariantList bandRows;
                for (const auto& row : bands)
                    bandRows << QVariantMap{{QStringLiteral("key"), row.key},
                                            {QStringLiteral("count"), row.count}};
                QVariantList modeRows;
                for (const auto& row : modes)
                    modeRows << QVariantMap{{QStringLiteral("key"), row.key},
                                            {QStringLiteral("count"), row.count}};
                self->m_statsCache.clear();
                self->m_statsCache.insert(QStringLiteral("ft2"), QVariantMap{
                    {QStringLiteral("qsos"), ft2.qsos},
                    {QStringLiteral("dxccWorked"), ft2.dxccWorked},
                    {QStringLiteral("dxccConfirmed"), ft2.dxccConfirmed},
                    {QStringLiteral("gridsWorked"), ft2.gridsWorked},
                    {QStringLiteral("gridsConfirmed"), ft2.gridsConfirmed},
                });
                self->m_statsCache.insert(QStringLiteral("bands"), bandRows);
                self->m_statsCache.insert(QStringLiteral("modes"), modeRows);
                // Se il filtro e' cambiato mentre si contava, i diplomi si
                // rifanno alla prima lettura, con il filtro giusto.
                if (!sameFilter)
                    self->m_awardsDirty = true;
                emit self->statsChanged();
                emit self->awardsChanged();
                // Decodium sente i diplomi nuovi adesso che sono pronti.
                if (sameGlobal && awardError.isEmpty() && globalError.isEmpty() && self->m_decoLink.clientCount() > 0)
                    self->m_decoLink.broadcastAward();
            },
            Qt::QueuedConnection);
    });
}

bool DecoLogController::openDatabase(const QString& path)
{
    m_lookupQsoId = 0;
    m_gridPointsValid = false;
    m_gridPointsCache.clear();
    const bool ok = m_db.open(path);
    // L'elenco dei log si tiene aggiornato da solo: quello che si apre entra
    // nell'elenco e diventa il piu' recente.
    if (!m_logs)
        m_logs = new LogLibrary(this);
    if (ok)
        m_logs->setCurrent(path);
    if (ok) {
        addActivity(QStringLiteral("LOG"), tr("Log opened: %1 (%n QSO)", nullptr, m_db.qsoCount()).arg(path));
    } else {
        addActivity(QStringLiteral("LOG"), tr("Cannot open log %1: %2").arg(path, m_db.lastError()),
                    QStringLiteral("error"));
    }
    if (m_backupDir.isEmpty())
        m_backupDir = QDir(QFileInfo(path).absolutePath()).filePath(QStringLiteral("backup"));
    if (ok) {
        // L'ultimo riepilogo delle conferme scaricate: si riapre anche domani.
        m_qslImport = QJsonDocument::fromJson(m_db.setting(QStringLiteral("qsl.import_summary")).toUtf8())
                          .object().toVariantMap();
    }

    // Giapponese e cinese senza i caratteri giusti: la finestra si riempie di
    // quadratini e sembra rotto il programma. Non lo e': mancano i caratteri.
    if (decodium::ui::ThemeManager::ideographsMissing()) {
        addActivity(QStringLiteral("LOG"),
                    tr("This computer has no font with ideographs: the writing shows up as "
                       "little boxes. On Windows they arrive with the language: Settings → "
                       "Time & language → Language → Add a language."),
                    QStringLiteral("warning"));
    }

    timed(tr("loading the log table"), [this] { m_model = new QsoTableModel(&m_db, this); });
    // Le righe prendono la prima categoria che ha un colore acceso: il modello
    // deve sapere quali sono, adesso e ogni volta che cambiano.
    m_model->setActiveCategories(logColors().keys());
    connect(this, &DecoLogController::logColorsChanged, m_model,
            [this] { m_model->setActiveCategories(logColors().keys()); });
    m_profiles = new StationProfileModel(&m_db, this);
    connect(m_profiles, &StationProfileModel::activeChanged, this, [this] {
        emit stationChanged();
        refreshCallInfo();
    });
    connect(m_profiles, &StationProfileModel::profilesChanged, this, &DecoLogController::stationChanged);

    ClusterController::Context ctx;
    ctx.db = &m_db;
    ctx.countries = &m_countries;
    ctx.credentials = m_credentials;
    ctx.decoLink = &m_decoLink;
    ctx.stationCall = [this] {
        const QString call = m_profiles->activeProfile().value(QStringLiteral("stationCallsign")).toString();
        return call.isEmpty() ? m_status.deCall : call;
    };
    ctx.stationGrid = [this] { return myGrid(); };
    ctx.spotSeen = [this](const EnrichedSpot& e) {
        if (!m_rotor || !e.hasPosition)
            return;
        if (auto* gw = m_rotor->gateway(); gw && gw->running())
            gw->noteCluster(e.spot.dxCall, e.lat, e.lon, e.entity, e.spot.mode,
                            static_cast<quint64>(e.spot.freqKhz * 1000.0), e.spot.comment);
    };
    ctx.propagationForecast = [this](const QString& grid, const QString& band,
                                     const QString& mode) {
        if (!m_solar || grid.trimmed().isEmpty())
            return QVariantMap{{QStringLiteral("available"), false}};
        const QVariantMap forecast = m_solar->pathForecast(grid);
        const QStringList bands = forecast.value(QStringLiteral("bands")).toStringList();
        const QVariantList hours = forecast.value(QStringLiteral("hours")).toList();
        const int hour = forecast.value(QStringLiteral("currentHour"), -1).toInt();
        const int bandIndex = bands.indexOf(band);
        if (bandIndex < 0 || hour < 0 || hour >= hours.size())
            return QVariantMap{{QStringLiteral("available"), false},
                               {QStringLiteral("engine"), forecast.value(QStringLiteral("engine"))}};
        const QVariantList quality = hours.at(hour).toMap().value(QStringLiteral("quality")).toList();
        if (bandIndex >= quality.size() || !quality.at(bandIndex).isValid())
            return QVariantMap{{QStringLiteral("available"), false},
                               {QStringLiteral("engine"), forecast.value(QStringLiteral("engine"))}};
        return QVariantMap{{QStringLiteral("available"), true},
                           {QStringLiteral("quality"), quality.at(bandIndex).toInt()},
                           {QStringLiteral("engine"), forecast.value(QStringLiteral("engine"))},
                           {QStringLiteral("mode"), mode}};
    };
    ctx.decodiumBand = [this] { return clientConnected() ? dialBand() : QString(); };
    ctx.confirmations = [this](bool& lotw, bool& card, bool& eqsl) {
        lotw = m_awardFilter.confirmLotw;
        card = m_awardFilter.confirmCard;
        eqsl = m_awardFilter.confirmEqsl;
    };
    ctx.activity = [this](const QString& category, const QString& text, const QString& level) {
        addActivity(category, text, level);
    };
    ctx.lookup = [this](const QString& call, const QString& band) { setLookupCallOnBand(call, band); };
    ctx.prepareQso = [this](const QVariantMap& fields) {
        // The entry form clears and refills its callsign synchronously. Its lookup
        // already ran with the spot band, so keep that context during both edits.
        QScopedValueRollback<bool> applying(m_applyingClusterQso, true);
        emit qsoPrepared(fields);
    };
    // Il doppio clic su uno spot porta la radio dove sta il DX: frequenza e
    // modo, tradotto in quello che vuole Hamlib.
    ctx.tuneRadio = [this](double mhz, const QString& mode) {
        ++m_radioRouteRequest; // supersede a pending routed PTT read
        auto* rig = qobject_cast<RigController*>(m_rig);
        if (!rig || !rig->connected() || mhz <= 0)
            return false;
        rig->tuneTo(static_cast<qint64>(std::llround(mhz * 1e6)),
                    mode.isEmpty() ? QString() : modes::catForClusterSpot(mode, mhz, rig->link()));
        return true;
    };
    ctx.tuneRadioDirect = [this](int radio, double mhz, const QString& mode,
                                 ClusterController::Context::RouteReply done) {
        const quint64 request = ++m_radioRouteRequest;
        auto* primary = qobject_cast<RigController*>(m_rig);
        const auto destination = [this, radio, primary]() -> RigLink* {
            if (radio == 1)
                return primary ? primary->activeLink() : nullptr;
            if (radio != 2 || !m_so2r || !m_so2r->enabled())
                return nullptr;
            if (primary && primary->connected() && primary->link() == QLatin1String("network")
                    && m_so2r->link() == QLatin1String("network")) {
                const QString address = m_so2r->address();
                const QString host = address.section(QLatin1Char(':'), 0, 0).trimmed();
                const int port = address.section(QLatin1Char(':'), 1, 1).toInt();
                if (host.compare(primary->host().trimmed(), Qt::CaseInsensitive) == 0 && port == primary->port())
                    return nullptr;
            }
            return m_so2r->radio2();
        };
        RigLink* target = destination();
        if (!target || !target->connected() || mhz <= 0) {
            done(tr("Radio unavailable or duplicate connection"));
            return;
        }
        if (clientConnected() && m_status.transmitting) {
            done(tr("The digital client is transmitting"));
            return;
        }
        target->readTransmitState([this, self = QPointer<DecoLogController>(this), request, radio, mhz, mode, primary, target, destination,
                                   done = std::move(done)](RigLink::TxState state) {
            if (!self || m_shuttingDown)
                return;
            if (state == RigLink::TxState::Unknown) {
                done(tr("CAT cannot confirm that the radio is receiving"));
                return;
            }
            if (request != m_radioRouteRequest || destination() != target || !target->connected()) {
                done(tr("Radio selection or connection changed"));
                return;
            }
            if ((clientConnected() && m_status.transmitting) || state == RigLink::TxState::Transmit) {
                done(tr("Transmission in progress"));
                return;
            }
            const auto hz = static_cast<qint64>(std::llround(mhz * 1e6));
            const QString catMode = mode.isEmpty() ? QString() :
                modes::catForClusterSpot(mode, mhz, radio == 1 ? primary->link() : m_so2r->link());
            if (radio == 1) {
                primary->tuneTo(hz, catMode);
            } else {
                target->setFrequency(hz);
                if (!catMode.isEmpty())
                    target->setMode(catMode);
            }
            done({});
        });
    };
    ctx.pointRotorDirect = [this](int rotor,double azimuth,const QString& band,const QString& call) {
        if (rotor==1 && m_rotor) return m_rotor->pointToBand(azimuth,band,call);
        if (rotor==2 && m_so2r) {
            if (m_rotor && m_rotor->enabled() && m_rotor->backend()==m_so2r->rotor2Backend() &&
                m_rotor->host().trimmed().compare(m_so2r->rotor2Host().trimmed(),Qt::CaseInsensitive)==0 &&
                m_rotor->port()==m_so2r->rotor2Port()) return false;
            return m_so2r->pointRotor2Band(azimuth,band);
        }
        return false;
    };
    m_cluster = new ClusterController(std::move(ctx), this);
    reloadDxCampaignWatches();
    connect(m_cluster, &ClusterController::filteredSpotObserved, this, &DecoLogController::noteDxCampaignSpot);

    // Full Spectrum e Signal RX di Decodium, ricostruiti dal protocollo UDP e
    // colorati con quello che solo il log sa.
    {
        DecodeFeed::Context feed;
        feed.myCalls = [this] {
            QStringList calls;
            if (m_profiles) {
                const QString profile = m_profiles->activeProfile().value(QStringLiteral("stationCallsign")).toString();
                if (!profile.isEmpty())
                    calls << profile;
            }
            if (!m_status.deCall.isEmpty() && !calls.contains(m_status.deCall))
                calls << m_status.deCall;
            return calls;
        };
        feed.classify = [this](const QString& call, const QString& band, const QString& mode) {
            const auto c = m_cluster->classifyCall(call, band, mode);
            return DecodeFeed::Classification{c.status, c.entity, c.azimuth, c.distanceKm};
        };
        feed.bandOf = [](const wsjtx::Status& st) {
            return st.dialFrequencyHz > 0 ? bands::fromMhz(static_cast<double>(st.dialFrequencyHz) / 1e6) : QString();
        };
        feed.statusLabel = [](int status) { return ClusterController::statusText(status); };
        feed.lookup = [this](const QString& call) { setLookupCall(call); };
        feed.prepareQso = [this](const QVariantMap& fields) { emit qsoPrepared(fields); };
        feed.historyPath = [] {
            // %LOCALAPPDATA%\Decodium\Decodium\db.sqlite: le decodifiche di Decodium 4.
            return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
                   + QStringLiteral("/Decodium/Decodium/db.sqlite");
        };
        m_decodeFeed = new DecodeFeed(&m_udp, std::move(feed), this);
        // L'elenco di chi e' stato lavorato e' stato rifatto: gli stati vanno ricalcolati.
        connect(m_cluster, &ClusterController::indexRebuilt, m_decodeFeed, &DecodeFeed::restatus);
    }

    QslController::Context qslCtx;
    qslCtx.db = &m_db;
    qslCtx.credentials = m_credentials;
    qslCtx.stationLocation = [this] {
        return m_profiles->activeProfile().value(QStringLiteral("lotwStationLocation")).toString();
    };
    qslCtx.stationCallsign = [this] {
        return m_profiles->activeProfile().value(QStringLiteral("stationCallsign")).toString();
    };
    qslCtx.stationProfileName = [this] {
        return m_profiles->activeProfile().value(QStringLiteral("name")).toString();
    };
    qslCtx.activity = [this](const QString& category, const QString& text, const QString& level) {
        addActivity(category, text, level);
    };
    qslCtx.uploadStateChanged = [this](const QSet<qint64>& ids) {
        timed(tr("updating QSL upload status in the log table"), [this, &ids] { m_model->refreshQslUpload(ids); });
        m_countsTimer.start();
    };
    m_qsl = new QslController(std::move(qslCtx), this);
    connect(m_qsl, &QslController::changed, this, &DecoLogController::ctyChanged);
    connect(m_profiles, &StationProfileModel::activeChanged, m_qsl, &QslController::refresh);
    // I conti della pagina QSL si rifanno quando cambia il log, su un altro filo.
    connect(this, &DecoLogController::logChanged, m_qsl, &QslController::countsDirty);

    QslCardController::Context cardCtx;
    cardCtx.db = &m_db;
    cardCtx.credentials = m_credentials;
    // Il Cloud come ponte per le QSL: cosi' la password di una casella non sta
    // sul computer di chi opera, ma solo sul server.
    cardCtx.cloudAccess = [this]() -> QPair<QString, QString> {
        auto* cloud = qobject_cast<CloudController*>(m_cloud);
        if (!cloud)
            return {};
        return {cloud->server(), cloud->token()};
    };
    cardCtx.replyTo = [this] {
        return m_profiles->activeProfile().value(QStringLiteral("email")).toString();
    };
    // L'email del corrispondente per mandargli la cartolina: la sa il callbook.
    cardCtx.emailFor = [this](const QString& call,
                              std::function<void(const QString&, const QString&)> done) {
        emailFor(call, std::move(done));
    };
    cardCtx.station = [this] {
        const QVariantMap profile = m_profiles->activeProfile();
        return QVariantMap{{QStringLiteral("call"), profile.value(QStringLiteral("stationCallsign"))},
                           {QStringLiteral("grid"), myGrid()}};
    };
    cardCtx.activity = [this](const QString& category, const QString& text, const QString& level) {
        addActivity(category, text, level);
    };
    cardCtx.logChanged = [this] {
        timed(tr("reloading the log table"), [this] { m_model->reloadAfterQslUpdate(); });
        emit logChanged();
    };
    m_cards = new QslCardController(std::move(cardCtx), this);
    connect(this, &DecoLogController::logChanged, m_cards, &QslCardController::invalidateCache);

    SolarController::Context solarCtx;
    solarCtx.db = &m_db;
    solarCtx.activity = [this](const QString& category, const QString& text, const QString& level) {
        addActivity(category, text, level);
    };
    solarCtx.stationPosition = [this] { return myPosition(); };
    m_solar = new SolarController(std::move(solarCtx), this);

    // Gli aggiornamenti: una volta al giorno si guarda se e' uscita una
    // versione nuova, e se c'e' lo si dice. Scaricare e installare lo decide
    // chi opera.
    UpdateController::Context updCtx;
    updCtx.activity = [this](const QString& category, const QString& text, const QString& level) {
        addActivity(category, text, level);
    };
    updCtx.quit = [] { QCoreApplication::quit(); };
    m_updates = new UpdateController(std::move(updCtx), this);

    SuperCheckController::Context scpCtx;
    scpCtx.db = &m_db;
    scpCtx.activity = [this](const QString& category, const QString& text, const QString& level) {
        addActivity(category, text, level);
    };
    m_scp = new SuperCheckController(std::move(scpCtx), this);
    m_callLists = new CallListController({}, this);
    m_callLists->start();

    ChatController::Context chatCtx;
    chatCtx.credentials = m_credentials;
    chatCtx.activity = [this](const QString& category, const QString& text, const QString& level) {
        addActivity(category, text, level);
    };
    m_chat = new ChatController(std::move(chatCtx), this);

    WorldClockController::Context clockCtx;
    clockCtx.stationGrid = [this] { return myGrid(); };
    clockCtx.stationPosition = [this] { return myPosition(); };
    m_worldClock = new WorldClockController(std::move(clockCtx), this);

    RotorController::Context rotorCtx;
    rotorCtx.activity = [this](const QString& category, const QString& text, const QString& level) {
        addActivity(category, text, level);
    };
    rotorCtx.stationGrid = [this] { return myGrid(); };
    rotorCtx.stationCall = [this] {
        const QString call = m_profiles ? m_profiles->activeProfile().value(QStringLiteral("stationCallsign")).toString()
                                        : QString();
        return call.isEmpty() ? m_status.deCall : call;
    };
    m_rotor = new RotorController(std::move(rotorCtx), this);
    connect(this, &DecoLogController::stationChanged, m_rotor, &RotorController::stationChanged);
    // La banda della radio: col cambio di banda cambia l'antenna, e con lei
    // dove guarda (le antenne per banda del rotore).
    connect(this, &DecoLogController::tuningChanged, m_rotor, [this] {
        bool ok = false;
        const double mhz = shownFrequency().toDouble(&ok);
        if (ok && mhz > 0.0)
            m_rotor->setBand(bands::fromMhz(mhz));
    });
    // Uno spot scelto nel cluster: il rotore ne sa subito la rotta, anche se il
    // QTH della stazione non c'e' (allora conta dal QTH del gateway).
    connect(m_cluster, &ClusterController::spotAimed, this,
            [this](const QString& call, bool hasPosition, double lat, double lon, int azimuth, const QString& band) {
                const double az = azimuth >= 0 ? azimuth : hasPosition ? m_rotor->bearingTo(lat, lon) : -1.0;
                updateRotorDxBearing(call, az, band);
            });
    // Il gateway integrato del rotore mette sulla mappa dell'app quello che
    // Decodium sente e che lavora, come faceva DecoRotor ascoltando la 2239.
    connect(&m_udp, &UdpReceiver::decodeReceived, this, [this](const QString&, const wsjtx::Decode& d) {
        if (auto* gw = m_rotor->gateway(); gw && gw->running())
            gw->noteDecode(d.message, d.snr, d.mode, m_status.dialFrequencyHz);
    });
    connect(&m_udp, &UdpReceiver::statusReceived, this, [this](const QString&, const wsjtx::Status& st) {
        if (auto* gw = m_rotor->gateway(); gw && gw->running())
            gw->noteStatus(st.dxCall, st.dxGrid, st.mode, st.dialFrequencyHz);
    });

    So2rController::Context so2rCtx;
    so2rCtx.activity = [this](const QString& category, const QString& text, const QString& level) {
        addActivity(category, text, level);
    };
    m_so2r = new So2rController(std::move(so2rCtx), this);

    VoiceKeyerController::Context dvkCtx;
    dvkCtx.activity = [this](const QString& category, const QString& text, const QString& level) {
        addActivity(category, text, level);
    };
    // Il PTT della radio che ha il fuoco.
    dvkCtx.ptt = [this](bool on) {
        if (m_so2r && m_so2r->radio2HasFocus() && m_so2r->radio2Connected())
            m_so2r->radio2()->setPtt(on);
        else if (auto* rig = qobject_cast<RigController*>(m_rig))
            rig->ptt(on);
    };
    m_dvk = new VoiceKeyerController(std::move(dvkCtx), this);
    m_contestAudio = new ContestAudioController(this);

    RigController::Context rigCtx;
    rigCtx.alternateRig = [this]() -> core::RigLink* {
        return m_so2r && m_so2r->radio2HasFocus() ? m_so2r->radio2() : nullptr;
    };
    rigCtx.activity = [this](const QString& category, const QString& text, const QString& level) {
        addActivity(category, text, level);
    };
    rigCtx.stationCallsign = [this] {
        return m_profiles ? m_profiles->activeProfile().value(QStringLiteral("stationCallsign")).toString()
                          : QString();
    };
    // Le stazioni che lo skimmer CW sente: nuova entita', gia' lavorata… come per gli spot.
    rigCtx.classifyCall = [this](const QString& call, const QString& band, const QString& mode) -> QVariantMap {
        if (!m_cluster)
            return {};
        const auto c = m_cluster->classifyCall(call, band, mode);
        return QVariantMap{
            {QStringLiteral("status"), c.status},
            {QStringLiteral("label"), ClusterController::statusText(c.status)},
            {QStringLiteral("entity"), c.entity},
            {QStringLiteral("azimuth"), c.azimuth},
            {QStringLiteral("distanceKm"), c.distanceKm},
        };
    };
    m_rig = new RigController(std::move(rigCtx), this);
    // Il VFO che si muove e' una notizia quanto un QSO: il Cloud lo sappia.
    // Il CloudController manda al massimo una volta ogni venti secondi, quindi
    // girare la manopola non intasa niente.
    connect(m_rig, SIGNAL(stateChanged()), this, SLOT(reportPresenceToCloud()));
    // La barra in cima mostra la radio: quando la radio si muove, si rifa'.
    connect(m_rig, SIGNAL(stateChanged()), this, SIGNAL(tuningChanged()));
    connect(m_so2r, &So2rController::stateChanged, this, &DecoLogController::tuningChanged);
    connect(m_so2r, &So2rController::focusChanged, this, &DecoLogController::tuningChanged);
    connect(this, &DecoLogController::clientChanged, this, &DecoLogController::tuningChanged);

    CloudController::Context cloudCtx;
    cloudCtx.db = &m_db;
    cloudCtx.credentials = m_credentials;
    cloudCtx.activity = [this](const QString& category, const QString& text, const QString& level) {
        addActivity(category, text, level);
    };
    cloudCtx.logChanged = [this] {
        timed(tr("reloading the log table"), [this] { m_model->reloadAfterQslUpdate(); });
        emit logChanged();
    };
    m_cloud = new CloudController(std::move(cloudCtx), this);
    // I profili arrivati dal Cloud vanno riletti come quelli scritti qui.
    connect(m_cloud, &CloudController::profilesChanged, this, [this] { m_profiles->reload(); });
    connect(m_cloud, &CloudController::campaignsChanged, this, [this] { reloadDxCampaignWatches(); emit dxCampaignChanged(); });
    // Le macro CW arrivate da un altro computer: rilette subito, se no la
    // prossima modifica fatta qui rimetterebbe quelle vecchie.
    connect(m_cloud, &CloudController::settingsApplied, this, [this] {
        if (auto* rig = qobject_cast<RigController*>(m_rig))
            rig->reloadMacros();
        emit newQsoSettingsChanged();
    });

    ActivationController::Context actCtx;
    actCtx.db = &m_db;
    actCtx.stationCall = [this] {
        return m_profiles->activeProfile().value(QStringLiteral("stationCallsign")).toString();
    };
    actCtx.stationGrid = [this] { return myGrid(); };
    actCtx.activeProfileId = [this] { return m_profiles->activeProfileId(); };
    actCtx.activity = [this](const QString& category, const QString& text, const QString& level) {
        addActivity(category, text, level);
    };
    actCtx.logChanged = [this] { emit logChanged(); };
    actCtx.contestGeographySaved = [this](qint64 id) {
        m_model->reloadAfterEdit(id);
        m_cloud->qsoLogged();
        emit logChanged();
    };
    // Dove sta la propria stazione e dove stanno gli altri: nei contest il
    // valore di un QSO dipende da questo, e il cty.csv lo sa gia'.
    actCtx.dxccName = [this](int dxcc) { return m_countries.nameFor(dxcc); };
    actCtx.locate = [this](const QString& call) {
        core::ContestStation out;
        if (const auto e = m_countries.lookup(call)) {
            out.dxcc = e->dxcc;
            out.continent = e->continent;
            out.cqZone = e->cqZone;
            out.ituZone = e->ituZone;
        }
        return out;
    };
    // La propria stazione: il nominativo del profilo, risolto dal cty.csv.
    actCtx.station = [this] {
        core::ContestStation out;
        const QString call = m_profiles->activeProfile()
                                 .value(QStringLiteral("stationCallsign")).toString();
        if (const auto e = m_countries.lookup(call)) {
            out.dxcc = e->dxcc;
            out.continent = e->continent;
            out.cqZone = e->cqZone;
            out.ituZone = e->ituZone;
        }
        return out;
    };
    // I progressivi condivisi passano dalla rete, che nasce dopo.
    actCtx.takeSerial = [this](int localNext) { return m_net ? m_net->takeSerial(localNext) : localNext; };
    actCtx.shareSerials = [this](bool on) {
        if (m_net)
            m_net->setSerialSharing(on);
    };
    m_activation = new ActivationController(std::move(actCtx), this);
    m_radioNet = new core::RadioNet(&m_db, this);
    m_rover = new core::RoverSession(&m_db, this);
    m_qslOcr = new core::TesseractOcr(QString(), this);
    m_qslOcrSearch = new core::QslOcrSearch(&m_db, this);
    m_qslOcrAcquisition = new core::QslOcrAcquisition(&m_db, m_qslOcr, this);
    connect(m_qslOcrAcquisition, &core::QslOcrAcquisition::finished, this, [this](bool success) {
        if (success) emit logChanged();
        const auto result=m_qslOcrAcquisition->result();
        if (result.value(QStringLiteral("originChanged")).toBool())
            addActivity(QStringLiteral("OCR"), QStringLiteral("%1 (%2)").arg(m_qslOcrAcquisition->error(), result.value(QStringLiteral("originPath")).toString()), QStringLiteral("warning"));
    });
    m_predictTracker = new core::PredictTracker(this);
    m_predictPassPlanner = new core::PredictPassPlanner(this);
    m_predictPassSchedule = new core::PredictPassSchedule(this);
    m_radioNet->load();
    // Un QSO corretto, cancellato o importato cambia il punteggio della gara:
    // quello in memoria non vale piu'. Collegato qui, prima delle finestre,
    // cosi' le finestre leggono gia' il conto nuovo.
    connect(this, &DecoLogController::logChanged, m_activation,
            [this] { m_activation->invalidateScore(); });
    m_activation->load();
    connect(this, &DecoLogController::logChanged, m_cluster, &ClusterController::logChanged);
    connect(this, &DecoLogController::logChanged, m_scp, &SuperCheckController::logChanged);

    // La rete multi-operatore: nasce qui perche' vuole il cluster e la gara.
    NetController::Context netCtx;
    netCtx.db = &m_db;
    netCtx.activity = [this](const QString& category, const QString& text, const QString& level) {
        addActivity(category, text, level);
    };
    netCtx.insertRemote = [this](const AdifRecord& record, const QString& station) {
        const InsertResult res = m_db.insertQso(record, QStringLiteral("network"),
                                                QStringLiteral("DecoDXLog net %1").arg(station), false,
                                                m_activation->active() && m_activation->session().stationProfileId > 0
                                                    ? m_activation->session().stationProfileId
                                                    : (m_profiles ? m_profiles->activeProfileId() : 0));
        if (res.status != InsertResult::Status::Inserted)
            return false;
        m_model->insertQso(res.id);
        m_activation->qsoLogged();
        addActivity(QStringLiteral("NET"), tr("%1 %2 %3 from %4").arg(record.value(QStringLiteral("CALL")),
                                                                      record.value(QStringLiteral("BAND")),
                                                                      record.value(QStringLiteral("MODE")), station),
                    QStringLiteral("success"));
        emit logChanged();
        return true;
    };
    netCtx.reviewedQsoInserted = [this](qint64 id) {
        m_model->insertQso(id);
        m_cloud->qsoLogged();
        emit logChanged();
    };
    netCtx.reviewedQsoChanged = [this](qint64 id, bool deleted, const QString& oldCall) {
        if (deleted) {
            QStringList pending;
            for (const auto& state:m_db.qslStatus(id))
                if (LogDatabase::editableServices().contains(state.service) && state.sent==QLatin1String("D") && !state.remoteId.isEmpty() && !pending.contains(state.service)) pending << state.service;
            m_qsl->scheduleAutomaticServices(pending);
            m_model->removeDeletedIds({id});
        } else {
            const auto current=m_db.record(id);
            if (current && !oldCall.isEmpty() && oldCall.trimmed().compare(current->value(QStringLiteral("CALL")).trimmed(),Qt::CaseInsensitive)!=0)
                m_db.markSentForResend(id);
            m_db.queueRemoteEdit(id);
            m_qsl->qsoEdited(id);
            m_model->reloadAfterEdit(id);
        }
        emit logChanged();
        m_decoLink.resendSnapshot();
        refreshCallInfo();
    };
    netCtx.spot = [this](const QString& call, double khz, const QString& comment, const QString& station) {
        if (!m_cluster)
            return;
        QString spotter = station.toUpper();
        spotter.remove(QRegularExpression(QStringLiteral("[^A-Z0-9/-]")));
        m_cluster->injectLine(QStringLiteral("DX de %1: %2 %3 %4 %5Z")
                                  .arg(spotter.isEmpty() ? QStringLiteral("NET") : spotter)
                                  .arg(khz, 0, 'f', 1)
                                  .arg(call, comment.isEmpty() ? QStringLiteral("NET") : comment,
                                       QDateTime::currentDateTimeUtc().toString(QStringLiteral("HHmm"))));
    };
    netCtx.here = [this] {
        const double mhz = shownFrequency().toDouble();
        const QString call = m_profiles ? m_profiles->activeProfile().value(QStringLiteral("stationCallsign")).toString()
                                        : QString();
        return QVariantMap{{QStringLiteral("band"), mhz > 0 ? bandForFrequency(shownFrequency()) : QString()},
                           {QStringLiteral("mode"), shownMode()},
                           {QStringLiteral("freqKhz"), mhz * 1000.0},
                           {QStringLiteral("op"), call}};
    };
    netCtx.sessionStart = [this] {
        return m_activation->active() ? m_activation->session().startedAt : QDateTime();
    };
    netCtx.nextContestSerial = [this] {
        return m_activation->active() && m_activation->session().serialEnabled && m_activation->session().sharedSerial
            ? m_activation->nextSerial() : 0;
    };
    netCtx.sharedSerialSession = [this] {
        if (!m_activation->active() || !m_activation->session().serialEnabled || !m_activation->session().sharedSerial) return QString();
        const auto session=m_activation->session();
        return session.sessionUuid.isEmpty() ? QStringLiteral("started:")+session.startedAt.toUTC().toString(Qt::ISODateWithMs) : session.sessionUuid;
    };
    netCtx.durableSerialSession = [this] {
        const auto session=m_activation->session();
        return m_activation->active() && session.kind==core::Activation::Kind::Contest && session.serialEnabled
            ? session.sessionUuid : QString();
    };
    netCtx.durableSerialContestId = [this] { return m_activation->session().contestId; };
    m_net = new NetController(std::move(netCtx), this);
    m_net->setSerialSharing(m_activation->active() && m_activation->session().serialEnabled
                            && m_activation->session().sharedSerial);
    connect(this, &DecoLogController::countriesChanged, m_cluster, &ClusterController::logChanged);
    connect(this, &DecoLogController::clientChanged, m_cluster, &ClusterController::decodiumBandChanged);

    m_backupTimer.start();
    m_lotwTimer.start();
    QTimer::singleShot(30'000, this, &DecoLogController::checkLotwSchedule);
    // Dopo LoTW, per non partire tutti insieme all'avvio.
    QTimer::singleShot(60'000, this, &DecoLogController::checkConfirmSchedule);
    // I QSO rimasti nel log di Decodium: presto, perche' sono quelli fatti
    // mentre DecoDXLog era chiuso; poi ogni cinque minuti.
    m_recoveryTimer.start();
    QTimer::singleShot(20'000, this, &DecoLogController::checkDecodiumRecovery);
    // Il cty.xml di Club Log, una volta alla settimana, se c'e' la chiave.
    QTimer::singleShot(90'000, this, [this] {
        const QVariantMap info = clublogCty();
        const int age = info.value(QStringLiteral("age")).toInt();
        if (info.value(QStringLiteral("hasKey")).toBool() && (age < 0 || age >= 7))
            updateClubLogCty();
    });
    return ok;
}

void DecoLogController::startCluster()
{
    if (m_cluster)
        m_cluster->start();
    if (m_scp)
        m_scp->start();
    // La propagazione parte insieme al cluster: sono due cose che si guardano
    // mentre si opera, e nessuna delle due serve prima che il log sia aperto.
    if (m_solar)
        m_solar->start();
    if (m_updates)
        m_updates->start();
}

void DecoLogController::startCloud(bool automatic)
{
    if (m_cloud)
        m_cloud->start(automatic);
}

void DecoLogController::startRotor()
{
    if (m_rotor)
        m_rotor->start();
    if (m_rig)
        m_rig->start();
    if (m_so2r)
        m_so2r->start();
}

void DecoLogController::startDecoLink()
{
    m_decoLink.setIdentity(version(), m_profiles ? m_profiles->activeProfile().value(QStringLiteral("stationCallsign")).toString()
                                                 : QString());
    if (!m_decoLinkEnabled) {
        m_decoLink.stop();
        emit decoLinkChanged();
        return;
    }
    if (m_decoLink.start(static_cast<quint16>(m_decoLinkPort)))
        addActivity(QStringLiteral("LINK"), tr("DecoLink listening on 127.0.0.1:%1").arg(m_decoLinkPort));
    else
        addActivity(QStringLiteral("LINK"),
                    tr("DecoLink cannot listen on %1: %2 — another DecoDXLog is probably open. "
                       "Retrying every %3 seconds.")
                        .arg(m_decoLinkPort).arg(m_decoLink.lastError()).arg(DecoLinkServer::kRetrySeconds),
                    QStringLiteral("warning"));
    emit decoLinkChanged();
}

void DecoLogController::startHamHubLink()
{
    m_hamHubLink.setIdentity(version(), m_profiles ? m_profiles->activeProfile().value(QStringLiteral("stationCallsign")).toString()
                                                   : QString());
    m_hamHubLink.stop();
    m_hamHubLinkNote.clear();
    m_hamHubLinkHasPassword = m_credentials && m_credentials->hasSecret(QStringLiteral("hamhub"));
    if (!m_hamHubLinkEnabled || !m_hamHubLinkHasPassword) {
        // DecoPort non ha una modalita' senza firma: senza password non si parte.
        if (m_hamHubLinkEnabled)
            addActivity(QStringLiteral("HAMHUB"),
                        tr("HH link is waiting for a password: set it under HamHub in Setup, the same one as in HH"),
                        QStringLiteral("warning"));
        emit hamHubLinkChanged();
        return;
    }
    m_credentials->readSecret(QStringLiteral("hamhub"), [this](const QString& secret, const QString& error) {
        if (!m_hamHubLinkEnabled)
            return;
        if (secret.isEmpty()) {
            m_hamHubLinkNote = error.isEmpty() ? tr("the password is not in the system keystore") : error;
        } else if (m_hamHubLink.start(static_cast<quint16>(m_hamHubLinkPort), secret)) {
            addActivity(QStringLiteral("HAMHUB"), tr("HH link listening on 127.0.0.1:%1 (DecoPort)").arg(m_hamHubLinkPort));
        } else {
            addActivity(QStringLiteral("HAMHUB"),
                        tr("HH link cannot listen on %1: %2").arg(m_hamHubLinkPort).arg(m_hamHubLink.lastError()),
                        QStringLiteral("warning"));
        }
        emit hamHubLinkChanged();
    });
}

void DecoLogController::setHamHubLinkEnabled(bool enabled)
{
    if (enabled == m_hamHubLinkEnabled)
        return;
    m_hamHubLinkEnabled = enabled;
    QSettings().setValue(QStringLiteral("hamhublink/enabled"), enabled);
    startHamHubLink();
}

void DecoLogController::setHamHubLinkPort(int port)
{
    if (port == m_hamHubLinkPort || port <= 0 || port > 65535)
        return;
    m_hamHubLinkPort = port;
    QSettings().setValue(QStringLiteral("hamhublink/port"), port);
    startHamHubLink();
}

QString DecoLogController::hamHubLinkError() const
{
    return m_hamHubLink.lastError().isEmpty() ? m_hamHubLinkNote : m_hamHubLink.lastError();
}

void DecoLogController::hamHubQso(const AdifRecord& record, qint64 id)
{
    if (!m_hamHubLink.isListening() || m_hamHubLink.clientCount() == 0)
        return;
    if (m_hamHubLink.publishQso(id, adif::writeRecord(record)) > 0) {
        addActivity(QStringLiteral("HAMHUB"), tr("%1 sent to HH").arg(record.value(QStringLiteral("CALL")).toUpper()),
                    QStringLiteral("success"));
        emit hamHubLinkChanged();
    }
}

void DecoLogController::setDecoLinkEnabled(bool enabled)
{
    if (enabled == m_decoLinkEnabled)
        return;
    m_decoLinkEnabled = enabled;
    QSettings().setValue(QStringLiteral("decolink/enabled"), enabled);
    startDecoLink();
}

QVariantMap DecoLogController::importedInterAppLinks() const
{
    QSettings settings; QVariantMap result;
    for (const auto& service : {QStringLiteral("decolink"),QStringLiteral("hamhublink")}) {
        QVariantMap link;
        if (settings.contains(service+QStringLiteral("/importedEnabled"))) link.insert(QStringLiteral("enabled"),settings.value(service+QStringLiteral("/importedEnabled")).toBool());
        if (settings.contains(service+QStringLiteral("/importedPort"))) link.insert(QStringLiteral("port"),settings.value(service+QStringLiteral("/importedPort")).toInt());
        if (!link.isEmpty()) result.insert(service,link);
    }
    return result;
}

QString DecoLogController::discardImportedInterAppLink(const QString& service)
{
    if (service!=QLatin1String("decolink") && service!=QLatin1String("hamhublink")) return tr("Invalid link");
    QSettings settings; const auto enabled=service+QStringLiteral("/importedEnabled"), port=service+QStringLiteral("/importedPort");
    const bool hadEnabled=settings.contains(enabled), hadPort=settings.contains(port);
    const auto oldEnabled=settings.value(enabled), oldPort=settings.value(port);
    settings.remove(enabled); settings.remove(port); settings.sync();
    if (settings.status()!=QSettings::NoError) {
        if (hadEnabled) settings.setValue(enabled,oldEnabled);
        if (hadPort) settings.setValue(port,oldPort);
        settings.sync(); emit udpChanged(); return tr("Could not save link settings; the proposal is kept for review.");
    }
    emit udpChanged(); return {};
}

QString DecoLogController::applyImportedInterAppLink(const QString& service)
{
    if (service!=QLatin1String("decolink") && service!=QLatin1String("hamhublink")) return tr("Invalid link");
    const auto row=importedInterAppLinks().value(service).toMap();
    if (row.isEmpty()) return tr("No imported link settings to apply.");
    bool ok=false; const int port=row.value(QStringLiteral("port")).toInt(&ok);
    if (row.contains(QStringLiteral("port")) && (!ok || port<1 || port>65535)) return tr("Invalid imported link port.");
    QSettings settings;
    const auto enabledKey=service+QStringLiteral("/enabled"), portKey=service+QStringLiteral("/port");
    const auto pendingEnabled=service+QStringLiteral("/importedEnabled"), pendingPort=service+QStringLiteral("/importedPort");
    const QStringList keys{enabledKey,portKey,pendingEnabled,pendingPort}; QVariantMap previous; QSet<QString> present;
    for (const auto& key : keys) if (settings.contains(key)) { present.insert(key); previous.insert(key,settings.value(key)); }
    if (row.contains(QStringLiteral("enabled"))) settings.setValue(enabledKey,row.value(QStringLiteral("enabled")).toBool());
    if (row.contains(QStringLiteral("port"))) settings.setValue(portKey,port);
    settings.remove(pendingEnabled); settings.remove(pendingPort); settings.sync();
    if (settings.status()!=QSettings::NoError) {
        for (const auto& key : keys) { if (present.contains(key)) settings.setValue(key,previous.value(key)); else settings.remove(key); }
        settings.sync(); emit udpChanged(); return tr("Could not save link settings; the proposal is kept for review.");
    }
    const bool isDeco=service==QLatin1String("decolink");
    if (row.contains(QStringLiteral("enabled")) && !row.value(QStringLiteral("enabled")).toBool()) {
        if (isDeco) setDecoLinkEnabled(false); else setHamHubLinkEnabled(false);
    }
    if (row.contains(QStringLiteral("port"))) { if (isDeco) setDecoLinkPort(port); else setHamHubLinkPort(port); }
    if (row.contains(QStringLiteral("enabled")) && row.value(QStringLiteral("enabled")).toBool()) {
        if (isDeco) setDecoLinkEnabled(true); else setHamHubLinkEnabled(true);
    }
    emit udpChanged(); return {};
}

void DecoLogController::setDecoLinkPort(int port)
{
    if (port == m_decoLinkPort || port <= 0 || port > 65535)
        return;
    m_decoLinkPort = port;
    QSettings().setValue(QStringLiteral("decolink/port"), port);
    startDecoLink();
}

QVariantList DecoLogController::decoLinkClients() const
{
    QVariantList out;
    for (const auto& c : m_decoLink.clients()) {
        out << QVariantMap{{QStringLiteral("app"), c.app.isEmpty() ? tr("(not introduced yet)") : c.app},
                           {QStringLiteral("version"), c.version},
                           {QStringLiteral("station"), c.station}};
    }
    return out;
}

QJsonObject DecoLogController::decoLinkAward() const
{
    Ft2Award ft2;
    const auto cached = m_statsCache.constFind(QStringLiteral("ft2"));
    if (cached != m_statsCache.constEnd()) {
        const QVariantMap m = cached->toMap();
        ft2.qsos = m.value(QStringLiteral("qsos")).toInt();
        ft2.gridsWorked = m.value(QStringLiteral("gridsWorked")).toInt();
        ft2.gridsConfirmed = m.value(QStringLiteral("gridsConfirmed")).toInt();
    } else {
        ft2 = m_db.ft2Award();
    }
    int ft2Worked = 0, ft2Confirmed = 0, dxccWorked = 0, dxccConfirmed = 0;
    for (const AwardResult& r : globalAwardResults()) {
        if (r.id == QLatin1String("ft2")) {
            ft2Worked = r.worked();
            ft2Confirmed = r.confirmed();
        } else if (r.id == QLatin1String("dxcc")) {
            dxccWorked = r.worked();
            dxccConfirmed = r.confirmed();
        }
    }
    return QJsonObject{
        {QStringLiteral("ft2"), QJsonObject{{QStringLiteral("qsos"), ft2.qsos},
                                            {QStringLiteral("dxccWorked"), ft2Worked},
                                            {QStringLiteral("dxccConfirmed"), ft2Confirmed},
                                            {QStringLiteral("gridsWorked"), ft2.gridsWorked},
                                            {QStringLiteral("gridsConfirmed"), ft2.gridsConfirmed}}},
        {QStringLiteral("dxcc"), QJsonObject{{QStringLiteral("worked"), dxccWorked},
                                             {QStringLiteral("confirmed"), dxccConfirmed}}},
    };
}

QJsonArray DecoLogController::decoLinkQuery(const QJsonObject& query) const
{
    const QString band = query.value(QStringLiteral("band")).toString().trimmed().toLower();
    // Le entita' confermate, secondo le conferme scelte negli award.
    QSet<int> confirmedDxcc;
    for (const AwardResult& r : globalAwardResults()) {
        if (r.id != QLatin1String("dxcc"))
            continue;
        for (const AwardItem& i : r.items) {
            if (i.confirmed())
                confirmedDxcc.insert(i.key.toInt());
        }
    }
    QJsonArray out;
    for (const QJsonValue& v : query.value(QStringLiteral("calls")).toArray()) {
        const QString call = v.toString().trimmed().toUpper();
        if (call.isEmpty())
            continue;
        const WorkedBefore wb = m_db.workedBefore(call);
        QJsonObject result{
            {QStringLiteral("call"), call},
            {QStringLiteral("workedCall"), wb.count > 0},
            {QStringLiteral("workedCallBand"), !band.isEmpty() && wb.bands.contains(band)},
        };
        if (const auto e = m_countries.lookup(call)) {
            const auto worked = m_db.dxccWorked(e->dxcc);
            result.insert(QStringLiteral("dxcc"), e->dxcc);
            result.insert(QStringLiteral("entity"), e->name);
            result.insert(QStringLiteral("workedDxcc"), worked.count > 0);
            result.insert(QStringLiteral("workedDxccBand"), !band.isEmpty() && worked.bands.contains(band));
            result.insert(QStringLiteral("workedDxccFt2"), worked.modes.contains(QStringLiteral("FT2")));
            result.insert(QStringLiteral("confirmedDxcc"), confirmedDxcc.contains(e->dxcc));
        }
        out.append(result);
    }
    return out;
}

void DecoLogController::decoLinkQso(const AdifRecord& record, const QString& status, qint64 id,
                                    const QString& source, const QString& app, const QString& message)
{
    if (m_decoLink.clientCount() == 0)
        return;
    const QString iso = LogDatabase::isoFromAdif(record.value(QStringLiteral("QSO_DATE")),
                                                 record.value(QStringLiteral("TIME_ON")));
    QString band = record.value(QStringLiteral("BAND")).toLower();
    if (band.isEmpty())
        band = bandForFrequency(record.value(QStringLiteral("FREQ")));
    AdifRecord normalized = record;
    adif::normalizeMode(normalized);
    const auto meta = id > 0 ? m_db.meta(id) : std::nullopt;
    QJsonObject msg{
        {QStringLiteral("type"), QStringLiteral("qso")},
        {QStringLiteral("row"), LogDatabase::workedRow(record.value(QStringLiteral("CALL")).toUpper(), band,
                                                       normalized.value(QStringLiteral("MODE")),
                                                       normalized.value(QStringLiteral("SUBMODE")), iso,
                                                       record.value(QStringLiteral("GRIDSQUARE")), false)},
        {QStringLiteral("status"), status},
        {QStringLiteral("source"), source},
        {QStringLiteral("app"), app},
    };
    if (meta)
        msg.insert(QStringLiteral("uuid"), meta->uuid);
    if (!message.isEmpty())
        msg.insert(QStringLiteral("message"), message);
    m_decoLink.broadcast(msg);
}

void DecoLogController::timed(const QString& what, const std::function<void()>& work)
{
    QElapsedTimer clock;
    clock.start();
    work();
    const qint64 spent = clock.elapsed();
    if (spent >= 400) {
        addActivity(QStringLiteral("APP"), tr("%1: %2 s").arg(what, QString::number(spent / 1000.0, 'f', 1)),
                    QStringLiteral("warning"));
        m_freezeDiagnostics.append(QStringLiteral("%1 slow: %2 (%3 ms)")
            .arg(QDateTime::currentDateTimeUtc().toString(Qt::ISODate), what).arg(spent));
        while (m_freezeDiagnostics.size() > 20)
            m_freezeDiagnostics.removeFirst();
    }
}

QVariantMap DecoLogController::about() const
{
    return {
        {QStringLiteral("name"), QStringLiteral("DecoDXLog")},
        {QStringLiteral("version"), version()},
        {QStringLiteral("author"), QStringLiteral("Martino Merola — IU8LMC")},
        {QStringLiteral("email"), QStringLiteral("iu8lmc@gmail.com")},
        {QStringLiteral("license"), QStringLiteral("GPL-3.0-or-later")},
        {QStringLiteral("home"), QStringLiteral("https://github.com/elisir80/DecodxLog")},
        {QStringLiteral("repository"), QStringLiteral(DECODXLOG_DISTRIBUTION_REPOSITORY)},
        {QStringLiteral("commit"), QStringLiteral(DECODXLOG_GIT_COMMIT)},
        {QStringLiteral("channel"), QStringLiteral("fork")},
        {QStringLiteral("family"), QStringLiteral("Decodium")},
        {QStringLiteral("qt"), QStringLiteral(QT_VERSION_STR)},
        {QStringLiteral("built"), QStringLiteral(__DATE__)},
        {QStringLiteral("qsoCount"), m_db.qsoCount()},
    };
}

void DecoLogController::startFreezeWatch()
{
    // Un quarto di secondo fra un battito e l'altro; si dice qualcosa solo
    // oltre il secondo e mezzo, che e' il punto in cui un blocco si sente.
    constexpr int kBeatMs = 250;
    constexpr qint64 kSayItMs = 1500;
    m_freezeClock.start();
    m_lastBeat = m_freezeClock.elapsed();
    m_freezeBeat.setInterval(kBeatMs);
    connect(&m_freezeBeat, &QTimer::timeout, this, [this] {
        const qint64 now = m_freezeClock.elapsed();
        const qint64 late = now - m_lastBeat - m_freezeBeat.interval();
        m_lastBeat = now;
        if (late < kSayItMs) {
            decolog::lastSlowOp().name.store(nullptr);
            decolog::lastSlowOp().durationMs.store(0);
            return;
        }
        ++m_freezeCount;
        // Cosa stava facendo: l'ultima operazione lunga conclusa dentro il blocco.
        const decolog::SlowOp& slow = decolog::lastSlowOp();
        const char* busyWith = slow.name.load();
        const long long endedAgo = decolog::steadyNowMs() - slow.endMs.load();
        const bool known = busyWith && endedAgo >= 0 && endedAgo <= late + kBeatMs
                           && slow.durationMs.load() >= late / 3;
        const QString seconds = QString::number(late / 1000.0, 'f', 1);
        const QString service = m_qsl && m_qsl->busy() ? m_qsl->busyService() : QStringLiteral("none");
        const QString detail = QStringLiteral("%1 freeze: delay=%2 ms; count=%3; QSL active after recovery=%4; QSO=%5; %6")
            .arg(QDateTime::currentDateTimeUtc().toString(Qt::ISODate))
            .arg(late).arg(m_freezeCount).arg(service).arg(m_model ? m_model->count() : 0)
            .arg(known ? QStringLiteral("slow operation=%1 (%2 ms)")
                             .arg(QString::fromLatin1(busyWith)).arg(slow.durationMs.load())
                       : QStringLiteral("slow operation=unknown"));
        addActivity(QStringLiteral("APP"),
                    tr("The window stopped answering for %1 s (%n time(s) since the start)",
                       nullptr, m_freezeCount).arg(seconds), QStringLiteral("warning"));
        addActivity(QStringLiteral("APP"), detail, QStringLiteral("warning"));
        m_freezeDiagnostics.append(detail);
        while (m_freezeDiagnostics.size() > 20)
            m_freezeDiagnostics.removeFirst();
        decolog::lastSlowOp().name.store(nullptr);
        decolog::lastSlowOp().durationMs.store(0);
    });
    m_freezeBeat.start();
}

void DecoLogController::startN1mm()
{
    if (m_n1mmPort <= 0) {
        m_n1mm.stop();
        emit udpChanged();
        return;
    }
    if (m_n1mm.start(static_cast<quint16>(m_n1mmPort)))
        addActivity(QStringLiteral("N1MM"), tr("Listening for N1MM Logger+ on UDP %1").arg(m_n1mmPort));
    else
        addActivity(QStringLiteral("N1MM"), tr("Cannot listen on UDP %1: %2").arg(m_n1mmPort).arg(m_n1mm.lastError()),
                    QStringLiteral("error"));
    emit udpChanged();
}

int DecoLogController::importedN1mmPort() const
{
    QSettings settings; const auto key=QStringLiteral("n1mm/importedPort");
    if (!settings.contains(key)) return -1;
    bool ok=false; const int value=settings.value(key).toInt(&ok);
    return ok && value>=0 && value<=65535 ? value : -1;
}

namespace {
bool removeImportedSettings(QSettings& settings, const QStringList& keys)
{
    QVariantMap previous;
    for (const auto& key : keys)
        if (settings.contains(key)) previous.insert(key, settings.value(key));
    if (previous.isEmpty()) return true;
    for (auto it=previous.cbegin(); it!=previous.cend(); ++it) settings.remove(it.key());
    settings.sync();
    if (settings.status()==QSettings::NoError) return true;
    for (auto it=previous.cbegin(); it!=previous.cend(); ++it) settings.setValue(it.key(),it.value());
    settings.sync();
    return false;
}
}

QString DecoLogController::clearImportedN1mmPort()
{
    QSettings settings;
    const bool saved=removeImportedSettings(settings,{QStringLiteral("n1mm/importedPort")});
    emit udpChanged();
    return saved ? QString() : tr("Could not save network settings; the proposal is kept for review.");
}

void DecoLogController::setN1mmPort(int port)
{
    if (port == m_n1mmPort || port < 0 || port > 65535)
        return;
    m_n1mmPort = port;
    QSettings().setValue(QStringLiteral("n1mm/port"), port);
    startN1mm();
}

// N1MM ha corretto un contatto: si ritrova dal suo ID e si riscrive, tenendo
// quello che N1MM non sa (conferme, note, callbook).
void DecoLogController::onN1mmReplaced(const AdifRecord& record, const QString& id)
{
    const QDateTime referenceTime = QDateTime::fromString(LogDatabase::isoFromAdif(record.value(QStringLiteral("QSO_DATE")),
                                                             record.value(QStringLiteral("TIME_ON"))), Qt::ISODate);
    const auto found = m_db.findByExtra(QStringLiteral("APP_N1MM_ID"), id, referenceTime);
    if (!found) {
        onQsoReceived(record, QStringLiteral("n1mm"), QStringLiteral("N1MM Logger+"));
        return;
    }
    auto merged = m_db.record(*found);
    if (!merged)
        return;
    for (const auto& field : record.fields()) {
        if (!field.value.trimmed().isEmpty())
            merged->set(field.name, field.value);
    }
    applyEntity(*merged);
    const InsertResult r = m_db.updateQso(*found, *merged, -1, QStringLiteral("n1mm"));
    if (r.status != InsertResult::Status::Inserted) {
        addActivity(QStringLiteral("N1MM"), tr("Correction not saved: %1").arg(r.message), QStringLiteral("error"));
        return;
    }
    m_qsl->qsoLogged(*found);
    m_model->refreshQso(*found);
    addActivity(QStringLiteral("N1MM"), tr("Corrected by N1MM: %1").arg(record.value(QStringLiteral("CALL"))));
    emit logChanged();
}

void DecoLogController::onN1mmDeleted(const QString& id, const AdifRecord& record)
{
    const QDateTime referenceTime = QDateTime::fromString(LogDatabase::isoFromAdif(record.value(QStringLiteral("QSO_DATE")),
                                                             record.value(QStringLiteral("TIME_ON"))), Qt::ISODate);
    const auto found = m_db.findByExtra(QStringLiteral("APP_N1MM_ID"), id, referenceTime);
    if (!found)
        return;
    deleteQsos({QVariant::fromValue(*found)});
}

void DecoLogController::startListening()
{
    QHostAddress group;
    if (!m_multicast.trimmed().isEmpty())
        group = QHostAddress(m_multicast.trimmed());
    if (m_udp.start(static_cast<quint16>(m_udpPort), group)) {
        addActivity(QStringLiteral("UDP"),
                    group.isNull() ? tr("Listening on UDP %1").arg(m_udpPort)
                                   : tr("Listening on UDP %1, multicast %2").arg(m_udpPort).arg(group.toString()));
    } else if (m_udpPort > 0) {
        addActivity(QStringLiteral("UDP"), tr("Cannot listen on UDP %1: %2").arg(m_udpPort).arg(m_udp.lastError()),
                    QStringLiteral("error"));
    }
    emit udpChanged();
}

QString DecoLogController::version() const
{
    return QCoreApplication::applicationVersion();
}

QString DecoLogController::qtVersion() const
{
    return QString::fromLatin1(qVersion());
}

QString DecoLogController::buildInfo() const
{
    return tr("built on %1 · %2 @ %3")
        .arg(QLocale::c().toDate(QString::fromLatin1(__DATE__).simplified(),
                                 QStringLiteral("MMM d yyyy")).toString(Qt::ISODate),
             QStringLiteral(DECODXLOG_DISTRIBUTION_REPOSITORY),
             QStringLiteral(DECODXLOG_GIT_COMMIT));
}

// ── Impostazioni del collegamento ─────────────────────────────────────────────

QVariantMap DecoLogController::importedUdpSettings() const
{
    QSettings settings; QVariantMap result;
    for (const auto& pair : {qMakePair(QStringLiteral("udp/importedPort"),QStringLiteral("port")),
                             qMakePair(QStringLiteral("udp/importedMulticastGroup"),QStringLiteral("multicastGroup")),
                             qMakePair(QStringLiteral("udp/importedForward"),QStringLiteral("forward"))})
        if (settings.contains(pair.first)) result.insert(pair.second,settings.value(pair.first));
    return result;
}

QString DecoLogController::clearImportedUdpSettings(bool onlyMatching)
{
    QSettings settings; QStringList keys;
    for (const auto& pair : {qMakePair(QStringLiteral("udp/importedPort"),QStringLiteral("udp/port")),
                             qMakePair(QStringLiteral("udp/importedMulticastGroup"),QStringLiteral("udp/multicastGroup")),
                             qMakePair(QStringLiteral("udp/importedForward"),QStringLiteral("udp/forward"))}) {
        if (!settings.contains(pair.first)) continue;
        const QVariant value=settings.value(pair.first);
        const QVariant current=settings.value(pair.second,pair.second==QLatin1String("udp/port") ? QVariant(2237) : QVariant(QString()));
        const bool same=pair.second==QLatin1String("udp/port") ? value.toInt()==current.toInt() : value.toString()==current.toString();
        if (!onlyMatching || same) keys.append(pair.first);
    }
    const bool saved=removeImportedSettings(settings,keys);
    emit udpChanged();
    return saved ? QString() : tr("Could not save network settings; the proposal is kept for review.");
}

QString DecoLogController::applyNetworkSettings(int udpPort, const QString& multicastGroup,
                                                 const QString& udpForward, int n1mmPort, int apiPort)
{
    if (udpPort<0 || udpPort>65535 || n1mmPort<0 || n1mmPort>65535 || apiPort<0 || apiPort>65535)
        return tr("Invalid network port.");
    const QVariantMap values{{QStringLiteral("udp/port"),udpPort},
                             {QStringLiteral("udp/multicastGroup"),multicastGroup.trimmed()},
                             {QStringLiteral("udp/forward"),udpForward.simplified()},
                             {QStringLiteral("n1mm/port"),n1mmPort},
                             {QStringLiteral("api/port"),apiPort}};
    const QMap<QString,QString> pending{{QStringLiteral("udp/importedPort"),QStringLiteral("udp/port")},
        {QStringLiteral("udp/importedMulticastGroup"),QStringLiteral("udp/multicastGroup")},
        {QStringLiteral("udp/importedForward"),QStringLiteral("udp/forward")},
        {QStringLiteral("n1mm/importedPort"),QStringLiteral("n1mm/port")},
        {QStringLiteral("api/importedPort"),QStringLiteral("api/port")}};
    QSettings settings; QVariantMap previous; QSet<QString> present; QStringList keys=values.keys();
    keys.append(pending.keys());
    for (const auto& key : keys) if (settings.contains(key)) { present.insert(key); previous.insert(key,settings.value(key)); }
    for (auto it=values.cbegin();it!=values.cend();++it) settings.setValue(it.key(),it.value());
    for (auto it=pending.cbegin();it!=pending.cend();++it) {
        if (!settings.contains(it.key())) continue;
        const auto candidate=settings.value(it.key()), selected=values.value(it.value());
        const bool same=it.value().endsWith(QLatin1String("/port"))
            ? candidate.toInt()==selected.toInt() : candidate.toString()==selected.toString();
        if (same) settings.remove(it.key());
    }
    settings.sync();
    if (settings.status()!=QSettings::NoError) {
        for (const auto& key : keys) { if (present.contains(key)) settings.setValue(key,previous.value(key)); else settings.remove(key); }
        settings.sync(); emit udpChanged();
        return tr("Could not save network settings; the proposal is kept for review.");
    }
    setUdpPort(udpPort); setMulticastGroup(multicastGroup.trimmed()); setUdpForward(udpForward);
    setN1mmPort(n1mmPort); setApiPort(apiPort); emit udpChanged();
    return {};
}

void DecoLogController::setUdpPort(int port)
{
    if (port == m_udpPort || port < 0 || port > 65535)
        return;
    m_udpPort = port;
    QSettings().setValue(QStringLiteral("udp/port"), port);
    startListening();
}

void DecoLogController::setUdpForward(const QString& targets)
{
    const QString clean = targets.simplified();
    QStringList rejected;
    const auto parsed = UdpReceiver::parseTargets(clean, &rejected);
    m_udpForwardError = rejected.isEmpty() ? QString()
                                           : tr("Not understood: %1 (write address:port)").arg(rejected.join(QStringLiteral(", ")));
    if (clean != m_udpForward) {
        m_udpForward = clean;
        QSettings().setValue(QStringLiteral("udp/forward"), clean);
        m_udp.setForwardTargets(parsed);
        QStringList names;
        for (const auto& t : parsed)
            names << QStringLiteral("%1:%2").arg(t.address.toString()).arg(t.port);
        addActivity(QStringLiteral("UDP"), names.isEmpty() ? tr("UDP forwarding off")
                                                           : tr("UDP forwarded to %1").arg(names.join(QStringLiteral(", "))));
    }
    emit udpChanged();
}

void DecoLogController::setMulticastGroup(const QString& group)
{
    if (group == m_multicast)
        return;
    m_multicast = group;
    QSettings().setValue(QStringLiteral("udp/multicastGroup"), group);
    startListening();
}

void DecoLogController::setPreferLoggedAdif(bool prefer)
{
    if (prefer == m_udp.prefersLoggedAdif())
        return;
    m_udp.setPreferLoggedAdif(prefer);
    QSettings().setValue(QStringLiteral("udp/preferLoggedAdif"), prefer);
    emit udpChanged();
}

void DecoLogController::setDedupDigitalMinutes(int minutes)
{
    if (minutes == dedupDigitalMinutes())
        return;
    m_db.setDedupWindows(minutes * 60, m_db.dedupWindowSeconds(true));
    QSettings().setValue(QStringLiteral("log/dedupDigitalMinutes"), minutes);
    emit udpChanged();
}

void DecoLogController::setDedupManualMinutes(int minutes)
{
    if (minutes == dedupManualMinutes())
        return;
    m_db.setDedupWindows(m_db.dedupWindowSeconds(false), minutes * 60);
    QSettings().setValue(QStringLiteral("log/dedupManualMinutes"), minutes);
    emit udpChanged();
}

void DecoLogController::setFollowDxCall(bool follow)
{
    if (follow == m_followDx)
        return;
    m_followDx = follow;
    QSettings().setValue(QStringLiteral("udp/followDxCall"), follow);
    emit udpChanged();
}

bool DecoLogController::clientConnected() const
{
    return m_clientLastSeen.isValid();
}

void DecoLogController::emailFor(const QString& call,
                                 std::function<void(const QString&, const QString&)> done)
{
    if (!done)
        return;
    const QString c = call.trimmed().toUpper();
    if (c.isEmpty()) {
        done(QString(), tr("no callsign"));
        return;
    }
    // Gia' chiesta prima: si risponde senza disturbare di nuovo il callbook.
    if (const auto it = m_callbookResults.constFind(c); it != m_callbookResults.constEnd()) {
        const QString email = it->value(QStringLiteral("email")).toString().trimmed();
        done(email, email.isEmpty()
                        ? tr("%1 is in the callbook but has no email there").arg(c)
                        : QString());
        return;
    }
    if (m_callbook.provider() == CallbookClient::Provider::None) {
        done(QString(), tr("no callbook is set up: Setup -> Callbook"));
        return;
    }
    // Una ricerca sola per nominativo, anche se ad aspettarla sono in tanti.
    const bool alreadyAsked = m_awaitingEmail.contains(c);
    m_awaitingEmail[c].append(std::move(done));
    if (!alreadyAsked)
        m_callbook.lookup(c);
}

QString DecoLogController::shownFrequency() const
{
    // SO2R: si vede la radio che ha il fuoco.
    if (m_so2r && m_so2r->radio2HasFocus())
        return m_so2r->radio2Hz() > 0 ? QString::number(static_cast<double>(m_so2r->radio2Hz()) / 1e6, 'f', 6) : QString();
    auto* rig = qobject_cast<RigController*>(m_rig);
    if (rig && rig->connected() && rig->frequencyHz() > 0)
        return QString::number(static_cast<double>(rig->frequencyHz()) / 1e6, 'f', 6);
    return dialFrequency();
}

bool DecoLogController::phoneMode() const
{
    const QString m = shownMode().toUpper();
    return m == QLatin1String("USB") || m == QLatin1String("LSB") || m == QLatin1String("SSB")
        || m == QLatin1String("AM") || m == QLatin1String("FM") || m == QLatin1String("PKTFM");
}

void DecoLogController::functionKey(int index, const QVariantMap& context)
{
    const QString asked = context.value(QStringLiteral("mode")).toString().toUpper();
    const bool phone = asked.isEmpty() ? phoneMode()
                                       : (asked == QLatin1String("SSB") || asked == QLatin1String("USB")
                                          || asked == QLatin1String("LSB") || asked == QLatin1String("AM")
                                          || asked == QLatin1String("FM"));
    if (phone && m_dvk) {
        m_dvk->play(index);
        return;
    }
    if (auto* rig = qobject_cast<RigController*>(m_rig))
        rig->sendMacro(index, context);
}

void DecoLogController::stopSending()
{
    if (m_dvk)
        m_dvk->stop();
    if (auto* rig = qobject_cast<RigController*>(m_rig))
        rig->stop();
}

QString DecoLogController::shownMode() const
{
    if (m_so2r && m_so2r->radio2HasFocus())
        return m_so2r->radio2Mode();
    auto* rig = qobject_cast<RigController*>(m_rig);
    const QString fromDecodium = currentMode();
    if (!rig || !rig->connected() || rig->mode().isEmpty())
        return fromDecodium;
    // Se Decodium e la radio stanno sulla stessa cosa, si mostra il nome di
    // Decodium: "FT8" dice piu' di "PKTUSB". Se no comanda la radio, che e'
    // quella che trasmette davvero.
    if (!fromDecodium.isEmpty() && modes::catFor(fromDecodium) == rig->mode())
        return fromDecodium;
    return rig->mode();
}

QString DecoLogController::dialFrequency() const
{
    if (m_status.dialFrequencyHz == 0)
        return {};
    return QString::number(static_cast<double>(m_status.dialFrequencyHz) / 1e6, 'f', 6);
}

QString DecoLogController::dialBand() const
{
    if (m_status.dialFrequencyHz == 0)
        return {};
    return bands::fromMhz(static_cast<double>(m_status.dialFrequencyHz) / 1e6);
}

// ── Il QSO che si completa da solo ────────────────────────────────────────────
//
// Da Decodium arriva l'essenziale: nominativo, rapporto, banda, modo. Il nome di
// chi c'era dall'altra parte, il suo locatore, la citta' e l'indirizzo li sa il
// callbook — ed e' un peccato che restino li' mentre nel log c'e' una riga nuda.
// Appena il QSO e' scritto si chiede, e quello che torna riempie **solo i campi
// vuoti**: quello che ha scritto l'operatore non si tocca mai.

void DecoLogController::completeFromCallbook(qint64 id, const QString& call)
{
    if (id <= 0 || call.isEmpty() || !m_callbookComplete)
        return;
    if (m_callbook.provider() == CallbookClient::Provider::None)
        return;

    // Se l'abbiamo gia' cercato in questa sessione, la risposta e' qui.
    if (const auto it = m_callbookResults.constFind(call); it != m_callbookResults.constEnd()) {
        applyCallbookToQso(id, *it);
        return;
    }
    // Altrimenti si mette in coda: la ricerca e' una sola anche per piu' QSO.
    m_awaitingCallbook[call].append(id);
    m_callbook.lookup(call);
}

QStringList DecoLogController::applyCallbookToQso(qint64 id, const QVariantMap& cb)
{
    const auto current = m_db.record(id);
    if (!current)
        return {};

    AdifRecord updated = *current;
    CallbookRecord found;
    found.name = cb.value(QStringLiteral("name")).toString();
    found.qth = cb.value(QStringLiteral("qth")).toString();
    found.grid = cb.value(QStringLiteral("grid")).toString();
    found.address = cb.value(QStringLiteral("address")).toString();
    found.state = cb.value(QStringLiteral("state")).toString();
    found.county = cb.value(QStringLiteral("county")).toString();
    found.country = cb.value(QStringLiteral("country")).toString();
    found.iota = cb.value(QStringLiteral("iota")).toString();
    found.email = cb.value(QStringLiteral("email")).toString();
    found.qslVia = cb.value(QStringLiteral("qslVia")).toString();
    found.cqZone = cb.value(QStringLiteral("cqZone")).toInt();
    found.ituZone = cb.value(QStringLiteral("ituZone")).toInt();
    found.dxcc = cb.value(QStringLiteral("dxcc")).toInt();
    // La posizione serve per ricavare il locatore quando il callbook non lo scrive.
    found.lat = cb.value(QStringLiteral("lat")).toDouble();
    found.lon = cb.value(QStringLiteral("lon")).toDouble();
    found.hasPosition = cb.value(QStringLiteral("hasPosition")).toBool();

    const QStringList filled = callbook::fillMissing(updated, found);
    if (filled.isEmpty())
        return {};

    const InsertResult r = m_db.updateQso(id, updated, -1, QStringLiteral("callbook"));
    if (r.status != InsertResult::Status::Inserted)
        return {};

    QList<EnrichmentEntry> provenance;
    const QString acquiredAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    for (const QString& field : filled) {
        provenance << EnrichmentEntry{id, field, current->value(field), updated.value(field),
                                      QStringLiteral("callbook"), QStringLiteral("inferred"), acquiredAt,
                                      current->value(QStringLiteral("QSO_DATE")), QString()};
    }
    if (!m_db.recordEnrichment(provenance))
        addActivity(QStringLiteral("CALLBOOK"), tr("Could not record provenance for QSO %1").arg(id),
                    QStringLiteral("warning"));

    m_model->refreshQso(id);
    m_cloud->qsoLogged();
    emit logChanged();
    if (m_lookupCall == updated.value(QStringLiteral("CALL")).toUpper())
        refreshCallInfo();
    return filled;
}

void DecoLogController::reportPresenceToCloud()
{
    if (!m_cloud)
        return;
    // Quello che si vede guardando la radio: dove si ascolta, in che modo, chi
    // si sta lavorando, e se in questo momento si trasmette.
    //
    // La frequenza puo' arrivare da due parti: da Decodium (o WSJT-X) via UDP
    // mentre lavora, oppure dal CAT. Prima si guardava solo l'UDP: chi opera in
    // SSB o in CW, senza un programma che manda lo stato, dal browser risultava
    // senza frequenza — la radio era li' accesa e il Cloud non lo sapeva.
    qint64 frequency = static_cast<qint64>(m_status.dialFrequencyHz);
    QString band = dialBand();
    QString mode = currentMode();
    QString client = m_clientName;
    if (frequency <= 0) {
        if (auto* rig = qobject_cast<RigController*>(m_rig); rig && rig->connected()) {
            frequency = rig->frequencyHz();
            band = frequency > 0 ? bands::fromMhz(static_cast<double>(frequency) / 1e6) : QString();
            if (!rig->mode().isEmpty())
                mode = rig->mode();
            if (client.isEmpty())
                client = tr("radio (CAT)");
        }
    }
    m_cloud->clientStateChanged(QVariantMap{
        {QStringLiteral("frequencyHz"), frequency},
        {QStringLiteral("band"), band},
        {QStringLiteral("mode"), mode},
        {QStringLiteral("dxCall"), m_status.dxCall},
        {QStringLiteral("transmitting"), m_status.transmitting},
        {QStringLiteral("client"), client},
    });
}

QString DecoLogController::subdivisionName(const QString& code, int dxcc) const
{
    // Uno stato USA, una prefettura giapponese: nel log c'e' la sigla o il
    // numero, ma chi guarda vuole leggere il nome.
    const QString text = code.trimmed().toUpper();
    if (text.isEmpty())
        return {};
    static const QSet<int> usa{291, 6, 110};
    if (usa.contains(dxcc) && awards::usStates().contains(text))
        return awards::usStates().value(text);
    if (dxcc == 339) {
        const QString prefecture = awards::japanPrefecture(text);
        if (!prefecture.isEmpty())
            return awards::japanPrefectures().value(prefecture);
    }
    return text;
}

QStringList DecoLogController::bands() const
{
    return bands::all();
}

QString DecoLogController::uiLanguage() const
{
    return QSettings().value(QStringLiteral("ui/language"), QStringLiteral("auto")).toString();
}

void DecoLogController::setUiLanguage(const QString& language)
{
    if (language == uiLanguage())
        return;
    QSettings().setValue(QStringLiteral("ui/language"), language);
    addActivity(QStringLiteral("LOG"), tr("Interface language: %1 — it changes at the next start").arg(language));
    emit uiLanguageChanged();
}

double DecoLogController::bandFrequency(const QString& band, const QString& mode) const
{
    return core::bands::defaultFrequency(band, mode);
}

QString DecoLogController::bandForFrequency(const QString& mhz) const
{
    bool ok = false;
    const double f = QString(mhz).replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&ok);
    return ok ? bands::fromMhz(f) : QString();
}

// ── Entita' DXCC ──────────────────────────────────────────────────────────────

namespace {

QString countriesDataDirectory()
{
    const QString testRoot=qEnvironmentVariable("DECODXLOG_DATA_ROOT");
    return testRoot.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
                              : QDir(testRoot).filePath(QStringLiteral("Decodium/DecoDXLog"));
}

QString countriesOverridePath()
{
    return QDir(countriesDataDirectory()).filePath(QStringLiteral("cty.csv"));
}

QString countriesDatPath()
{
    return QDir(countriesDataDirectory()).filePath(QStringLiteral("cty.dat"));
}

// Le eccezioni dell'utente sopravvivono agli aggiornamenti del cty.csv: stanno
// in un file a parte, che si crea la prima volta con un esempio.
QString countriesExceptionsPath()
{
    return QDir(countriesDataDirectory())
        .filePath(QStringLiteral("cty-eccezioni.txt"));
}

void ensureCountriesExceptionsFile()
{
    const QString path = countriesExceptionsPath();
    if (QFileInfo::exists(path))
        return;
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
        return;
    file.write("# Eccezioni ai paesi, una per riga, nel formato del cty.csv.\n"
               "# =NOMINATIVO numero-DXCC per un nominativo esatto; PREFISSO numero-DXCC per un prefisso.\n"
               "# Si applicano all'avvio del programma. Esempio: E51MWA e' North Cook Islands (DXCC 191),\n"
               "# ma il cty.csv lo da' a South Cook Islands.\n"
               "=E51MWA 191\n");
}

} // namespace

// Il cty.csv delle risorse, o quello nella cartella dei dati se e' piu' recente:
// AD1C lo aggiorna a ogni DXpedition, una versione di DecoDXLog no.
void DecoLogController::loadCountries()
{
    Countries fromResources;
    QFile bundled(QStringLiteral(":/decolog/cty.csv"));
    if (bundled.open(QIODevice::ReadOnly))
        fromResources.load(bundled.readAll());

    Countries fromFile;
    QFile local(countriesOverridePath());
    if (local.open(QIODevice::ReadOnly) && fromFile.load(local.readAll())
        && fromFile.version() >= fromResources.version()) {
        m_countriesCsv = fromFile;
        m_countriesSource = QDir::toNativeSeparators(local.fileName());
    } else {
        m_countriesCsv = fromResources;
        m_countriesSource = tr("built-in");
    }
    ensureCountriesExceptionsFile();
    QFile exceptions(countriesExceptionsPath());
    if (exceptions.open(QIODevice::ReadOnly))
        m_countriesCsv.addExceptions(exceptions.readAll());
    m_countriesDat = Countries{};
    QFile dat(countriesDatPath());
    if (dat.exists()) {
        QString error;
        if (!dat.open(QIODevice::ReadOnly)) error = dat.errorString();
        else if (m_countriesDat.loadDat(dat.readAll(), m_countriesCsv, &error))
            m_countriesDatStatus = tr("%1 (CSV %2)").arg(m_countriesDat.version(), m_countriesCsv.version());
        if (!error.isEmpty()) m_countriesDatStatus = tr("Not loaded: %1").arg(error);
    } else {
        m_countriesDatStatus = tr("Not installed");
    }
    if (!m_countriesDat.isEmpty()) {
        QFile overrides(countriesExceptionsPath());
        if (overrides.open(QIODevice::ReadOnly)) m_countriesDat.addExceptions(overrides.readAll());
        m_countries = m_countriesDat;
        m_countriesSource = tr("CTY.DAT %1 (DXCC mapping: CTY.CSV)").arg(m_countriesDat.version());
    } else m_countries = m_countriesCsv;
    if (m_activation) m_activation->geographySourceChanged();
    emit countriesChanged();
}

void DecoLogController::updateCountriesDat(int sourceIndex)
{
    QStringList urls={QStringLiteral("https://www.country-files.com/bigcty/cty.dat"),
                      QStringLiteral("https://www.country-files.com/cty/cty.dat")};
    // Isolated integration tests may substitute a loopback server only.
    const QUrl testUrl(qEnvironmentVariable("DECODXLOG_TEST_CTY_URL"));
    if (!qEnvironmentVariableIsEmpty("DECODXLOG_DATA_ROOT") && testUrl.scheme()==QLatin1String("http") &&
        testUrl.host()==QLatin1String("127.0.0.1") && testUrl.port()>0) urls={testUrl.toString()};
    if (sourceIndex==0) {
        if (m_countriesDatUpdating) return;
        m_countriesDatUpdating=true;
        m_countriesDatStatus=tr("Updating CTY.DAT in the background…"); emit countriesChanged();
    }
    if (sourceIndex>=urls.size()) {
        m_countriesDatUpdating=false; m_countriesDatStatus=tr("Update failed; using the saved country data");
        emit countriesChanged(); return;
    }
    auto* net=new QNetworkAccessManager(this);
    QNetworkRequest req{QUrl(urls.at(sourceIndex))};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setRawHeader("User-Agent","DecoDXLog CTY updater"); req.setTransferTimeout(30000);
    auto* reply=net->get(req);
    auto bytes=std::make_shared<QByteArray>();
    connect(reply,&QNetworkReply::readyRead,this,[reply,bytes] {
        bytes->append(reply->readAll());
        if (bytes->size()>5*1024*1024) reply->abort();
    });
    connect(reply,&QNetworkReply::finished,this,[this,reply,net,bytes,sourceIndex] {
        bytes->append(reply->readAll());
        const bool failed=reply->error()!=QNetworkReply::NoError || bytes->size()>5*1024*1024 || bytes->isEmpty();
        reply->deleteLater(); net->deleteLater();
        if (failed) { updateCountriesDat(sourceIndex+1); return; }
        const Countries reference=m_countriesCsv;
        QPointer<DecoLogController> self(this);
        QThreadPool::globalInstance()->start([self,bytes,reference,sourceIndex] {
            Countries candidate; QString error;
            const bool valid=candidate.loadDat(*bytes,reference,&error);
            if (!self) return;
            QMetaObject::invokeMethod(self.data(),[self,bytes,reference,candidate,valid,sourceIndex] {
                if (!self) return;
                if (!valid || reference.version()!=self->m_countriesCsv.version()
                    || (!self->m_countriesDat.isEmpty() && candidate.version()<self->m_countriesDat.version())) {
                    self->updateCountriesDat(sourceIndex+1); return;
                }
                const QString path=countriesDatPath(); QDir().mkpath(QFileInfo(path).absolutePath()); QSaveFile out(path);
                if (!out.open(QIODevice::WriteOnly) || out.write(*bytes)!=bytes->size() || !out.commit()) {
                    self->m_countriesDatUpdating=false; self->m_countriesDatStatus=tr("Could not save CTY.DAT; using saved country data"); emit self->countriesChanged(); return;
                }
                self->m_countriesDatUpdating=false; self->loadCountries(); self->refreshCallInfo();
            },Qt::QueuedConnection);
        });
    });
}

QString DecoLogController::installCountries(const QUrl& url)
{
    QFile file(url.isLocalFile() ? url.toLocalFile() : url.toString());
    if (!file.open(QIODevice::ReadOnly))
        return file.errorString();
    const QByteArray data = file.readAll();
    Countries candidate;
    if (!candidate.load(data))
        return tr("Not a cty.csv file");
    if (candidate.version() < m_countriesCsv.version())
        return tr("%1 is older than the one in use (%2)").arg(candidate.version(), m_countriesCsv.version());
    QDir().mkpath(QFileInfo(countriesOverridePath()).absolutePath());
    QFile out(countriesOverridePath());
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return out.errorString();
    out.write(data);
    out.close();
    loadCountries();
    addActivity(QStringLiteral("LOG"), tr("cty.csv %1 installed: %2 DXCC entities")
                                           .arg(m_countries.version()).arg(m_countries.entityCount()),
                QStringLiteral("success"));
    refreshCallInfo();
    return {};
}

namespace {
bool applyEntitySnapshot(AdifRecord& record, const Countries& countries, const ClubLogCty& cty)
{
    const QString call = record.value(QStringLiteral("CALL"));
    const auto entity = countries.lookup(call);
    CtyMatch dated;
    if (!cty.isEmpty()) {
        const QDateTime when = QDateTime::fromString(
            LogDatabase::isoFromAdif(record.value(QStringLiteral("QSO_DATE")), record.value(QStringLiteral("TIME_ON"))),
            Qt::ISODate);
        dated = cty.lookup(call, when);
    }
    if (!dated.found && !entity)
        return false;
    const int dxcc = dated.found ? dated.adif : entity->dxcc;
    const QString existing = record.value(QStringLiteral("DXCC"));
    if (!existing.isEmpty() && existing.toInt() != dxcc)
        return false;

    const bool sameEntity = entity && entity->dxcc == dxcc;
    int cq = dated.found ? dated.cqz : entity->cqZone;
    int itu = sameEntity ? entity->ituZone : 0;
    if (dxcc == 291) {
        const auto location = usCallZones(dxcc, record.value(QStringLiteral("STATE")),
                                         record.value(QStringLiteral("GRIDSQUARE")));
        if (!dated.specificCqZone) {
            cq = location.cq;
            if (!cq && sameEntity && entity->cqZoneSource != QLatin1String("entity"))
                cq = entity->cqZone;
        }
        itu = location.itu;
        // A state that spans an ITU boundary needs a locator or an exact
        // callsign override. A call-area prefix does not resolve that boundary.
        if (!itu && sameEntity && (entity->ituZoneSource == QLatin1String("exact")
                || (!location.cq && entity->ituZoneSource == QLatin1String("prefix"))))
            itu = entity->ituZone;
    }
    bool changed = false;
    auto fill = [&record, &changed](const char* field, const QString& value) {
        if (record.value(QLatin1String(field)).isEmpty() && !value.isEmpty()) {
            record.set(QLatin1String(field), value);
            changed = true;
        }
    };
    fill("DXCC", QString::number(dxcc));
    fill("COUNTRY", sameEntity ? entity->name : dated.name);
    fill("CQZ", cq > 0 ? QString::number(cq) : QString());
    fill("ITUZ", itu > 0 ? QString::number(itu) : QString());
    fill("CONT", dated.found ? dated.cont : entity->continent);
    return changed;
}
} // namespace

bool DecoLogController::applyEntity(AdifRecord& record) const
{
    return applyEntitySnapshot(record, m_countries, m_ctyXml);
}

// ── Il cty.xml di Club Log ────────────────────────────────────────────────────

QString DecoLogController::clublogCtyPath() const
{
    const QString testRoot=qEnvironmentVariable("DECODXLOG_DATA_ROOT");
    const QString directory=testRoot.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
                                               : QDir(testRoot).filePath(QStringLiteral("Decodium-local/DecoDXLog"));
    return QDir(directory).filePath(QStringLiteral("clublog-cty.xml"));
}

AwardCalculator DecoLogController::awardCalculator(const QHash<int, QString>& names) const
{
    // I nomi delle entita' cancellate li sa solo il cty.xml.
    QHash<int, QString> all = names;
    const ClubLogCty cty = m_ctyXml;
    AwardCalculator calc([all, cty](int dxcc) {
        const QString name = all.value(dxcc);
        if (!name.isEmpty())
            return name;
        const CtyEntity* e = cty.entity(dxcc);
        return e ? e->name : QString();
    });
    calc.setRulePackages(localAwardRulePackages());
    if (!cty.isEmpty()) {
        AwardCalculator::DxccRules rules;
        rules.invalid = [cty](const QString& call, const QDateTime& when) { return cty.lookup(call, when).invalid; };
        rules.deleted = [cty](int dxcc) {
            const CtyEntity* e = cty.entity(dxcc);
            return e && e->deleted;
        };
        calc.setDxccRules(rules);
    }
    return calc;
}

namespace {
QVariantMap campaignMap(const dxcampaign::Campaign& c)
{
    QVariantList goals;
    for (const auto& goal : c.goals) goals << QVariantMap{{QStringLiteral("band"),goal.band},{QStringLiteral("mode"),goal.mode},{QStringLiteral("target"),goal.target}};
    return {{QStringLiteral("id"),c.id},{QStringLiteral("title"),c.title},{QStringLiteral("calls"),c.calls},
        {QStringLiteral("start"),c.start.toString(Qt::ISODate)},{QStringLiteral("end"),c.end.toString(Qt::ISODate)},
        {QStringLiteral("source"),c.source},{QStringLiteral("observedAt"),c.verifiedAt.toUTC().toString(Qt::ISODate)},
        {QStringLiteral("supersededAt"),c.supersededAt.isValid() ? c.supersededAt.toUTC().toString(Qt::ISODateWithMs) : QString()},
        {QStringLiteral("bands"),c.bands},{QStringLiteral("modes"),c.modes},{QStringLiteral("goals"),goals},{QStringLiteral("profileId"),c.stationProfileId},
        {QStringLiteral("archived"),c.archived},{QStringLiteral("watched"),c.watched},{QStringLiteral("watchGoalsOnly"),c.watchGoalsOnly},{QStringLiteral("revision"),c.revision},{QStringLiteral("basedOnRevision"),c.basedOnRevision}};
}
}

QVariantList DecoLogController::dxCampaigns() const
{
    QVariantList out; QString error; int invalid=0;
    for (const auto& c : dxcampaign::list(m_db,&error,&invalid)) out << campaignMap(c);
    return out;
}

QString DecoLogController::dxCampaignListWarning() const
{
    if (!m_db.isOpen()) return {};
    QString error; int invalid=0; dxcampaign::list(m_db,&error,&invalid);
    if (!error.isEmpty()) return tr("Cannot load campaigns: %1").arg(error);
    if (invalid) return tr("%1 campaign(s) could not be read and are not shown or watched.").arg(invalid);
    return {};
}

void DecoLogController::reloadDxCampaignWatches()
{
    if (m_dxWatchPath!=m_db.path()) m_dxWatchRecent.clear();
    m_dxWatchPath=m_db.path(); m_dxWatchedCampaigns.clear();
    m_dxWatchDataVersion=-1;
    m_dxWatchGeneration=m_db.openGeneration();
    if (!m_db.isOpen()) return;
    const qint64 before=m_db.dataVersion();
    if (before<0) return;
    QString error; int invalid=0;
    for (const auto& c : dxcampaign::list(m_db,&error,&invalid)) if (c.watched && !c.archived) m_dxWatchedCampaigns << c;
    const qint64 after=m_db.dataVersion();
    if (!error.isEmpty() || before!=after || after<0) m_dxWatchedCampaigns.clear();
    else m_dxWatchDataVersion=after;
    if (!error.isEmpty()) addActivity(QStringLiteral("DXCAMPAIGN"),tr("Cannot load campaign watchlist: %1").arg(error),QStringLiteral("warning"));
    else if (invalid) addActivity(QStringLiteral("DXCAMPAIGN"),tr("%1 campaign(s) could not be read and are not shown or watched.").arg(invalid),QStringLiteral("warning"));
    emit dxCampaignChanged();
}

void DecoLogController::noteDxCampaignSpot(const EnrichedSpot& spot)
{
    noteDxCampaignSpotImpl(spot, {}, 0);
}

void DecoLogController::noteDxCampaignSpotImpl(const EnrichedSpot& spot, const QString& onlyCampaign, int retryCount)
{
    if (m_shuttingDown || m_dxWatchPath!=m_db.path() || !m_db.isOpen()) return;
    const qint64 currentVersion=m_db.dataVersion();
    if (currentVersion<0) return;
    if (currentVersion!=m_dxWatchDataVersion || m_dxWatchGeneration!=m_db.openGeneration()) reloadDxCampaignWatches();
    if (m_dxWatchDataVersion<0 || m_dxWatchedCampaigns.isEmpty()) return;
    const QDateTime now=QDateTime::currentDateTimeUtc();
    const qint64 profile=m_profiles ? m_profiles->activeProfileId() : 0;
    for (const auto& campaign : std::as_const(m_dxWatchedCampaigns)) {
        if (!onlyCampaign.isEmpty() && campaign.id != onlyCampaign) continue;
        if (!dxcampaign::watchMatches(campaign,spot,now,profile)) continue;
        // Another process may have edited or disabled this campaign. Never
        // emit using a stale cached revision; refresh and wait for a new spot.
        const auto current=dxcampaign::load(m_db,campaign.id);
        if (!current || current->revision!=campaign.revision) { reloadDxCampaignWatches(); return; }
        if (!campaign.watchGoalsOnly) { emitDxCampaignAlert(campaign,spot); continue; }
        const QString recentKey=campaign.id+QLatin1Char('|')+spot.key();
        const QDateTime last=m_dxWatchRecent.value(recentKey);
        if (last.isValid() && last.secsTo(now)<600) continue;
        const QString band=spot.spot.band.trimmed().toLower(), mode=dxcampaign::matrixMode(campaign,spot.spot.mode);
        bool hasGoal=false;
        for (const auto& goal : campaign.goals) if (goal.band==band && goal.mode==mode) { hasGoal=true; break; }
        if (!hasGoal) continue;
        const QString pendingKey=m_db.path()+QLatin1Char('|')+campaign.id+QLatin1Char('|')+QString::number(campaign.revision)+QLatin1Char('|')+spot.key();
        if (m_dxWatchPending.contains(pendingKey) || m_dxWatchPending.size()>=128 || m_db.path().isEmpty() || m_db.path()==QLatin1String(":memory:")) continue;
        const qint64 dataVersion=m_db.dataVersion();
        const quint64 generation=m_db.openGeneration();
        if (!dxcampaign::watchSnapshotCurrent(m_db,generation,dataVersion)) continue;
        m_dxWatchPending.insert(pendingKey);
        const QString path=m_db.path(); const quint64 logVersion=m_logVersion;
        QPointer<DecoLogController> self(this);
        m_dxWatchPool.start([self,path,campaign,spot,profile,logVersion,generation,dataVersion,pendingKey,retryCount] {
            LogDatabase db; QString error; bool needed=false;
            if (db.openReadOnly(path)) { const auto result=dxcampaign::goalNeeded(db,campaign,spot,&error); needed=result && *result; }
            if (qEnvironmentVariableIsSet("DECOLOG_TEST_DX_WATCH_TRACE"))
                qWarning("PROBE dxgoalrace worker needed=%d", needed ? 1 : 0);
            if (!self) return;
            QMetaObject::invokeMethod(self.data(),[self,path,campaign,spot,profile,logVersion,generation,dataVersion,pendingKey,needed,retryCount] {
                if (!self) return; self->m_dxWatchPending.remove(pendingKey);
                if (self->m_shuttingDown || self->m_db.path()!=path || self->m_logVersion!=logVersion ||
                    !self->m_cluster || !self->m_cluster->acceptsSpot(spot) ||
                    (self->m_profiles ? self->m_profiles->activeProfileId() : 0)!=profile ||
                    !dxcampaign::watchMatches(campaign,spot,QDateTime::currentDateTimeUtc(),profile)) return;
                if (!dxcampaign::watchSnapshotCurrent(self->m_db,generation,dataVersion)) {
                    const qint64 latest=self->m_db.dataVersion();
                    if (retryCount < 8 && latest>=0 && latest!=dataVersion && self->m_db.openGeneration()==generation &&
                        self->m_db.fileIdentityMatchesOpen())
                        self->noteDxCampaignSpotImpl(spot,campaign.id,retryCount+1);
                    return;
                }
                if (!needed) return;
                const auto current=dxcampaign::load(self->m_db,campaign.id);
                if (!current || current->revision!=campaign.revision) { self->reloadDxCampaignWatches(); return; }
                self->emitDxCampaignAlert(campaign,spot);
            },Qt::QueuedConnection);
        });
    }
}

void DecoLogController::emitDxCampaignAlert(const dxcampaign::Campaign& campaign,const EnrichedSpot& spot)
{
    const QDateTime now=QDateTime::currentDateTimeUtc(); const QString key=campaign.id+QLatin1Char('|')+spot.key();
    const QDateTime last=m_dxWatchRecent.value(key); if (last.isValid() && last.secsTo(now)<600) return;
    if (m_dxWatchRecent.size()>=4096) {
        for (auto it=m_dxWatchRecent.begin();it!=m_dxWatchRecent.end();) {
            if (!it.value().isValid() || it.value().secsTo(now)>=600) it=m_dxWatchRecent.erase(it); else ++it;
        }
        if (m_dxWatchRecent.size()>=4096) return;
    }
    m_dxWatchRecent.insert(key,now);
    addActivity(QStringLiteral("DXCAMPAIGN"),tr("Watched %1: %2 · %3 · %4 (%5 kHz)")
        .arg(campaign.title,spot.spot.dxCall,spot.spot.band,spot.spot.mode,QString::number(spot.spot.freqKhz,'f',1)),QStringLiteral("highlight"));
}

QVariantMap DecoLogController::dxCampaignReviewContext() const
{
    const auto context=dxcampaign::captureReviewContext(m_db);
    if (!context) return {};
    return {{QStringLiteral("path"),context->path},{QStringLiteral("identity"),context->identity},
        {QStringLiteral("fileIdentity"),QString::fromLatin1(context->fileIdentity.toHex())},
        {QStringLiteral("generation"),QString::number(context->generation)}};
}
QVariantMap DecoLogController::dxCampaignHistory(const QString& id,int beforeRevision,const QVariantMap& context) const
{
    if (context.isEmpty() || context!=dxCampaignReviewContext()) return {{QStringLiteral("error"),tr("The log changed; reopen the campaign review.")}};
    QString error; const auto records=dxcampaign::history(m_db,id,beforeRevision,51,&error);
    if (!error.isEmpty()) return {{QStringLiteral("error"),error}};
    if (context!=dxCampaignReviewContext()) return {{QStringLiteral("error"),tr("The log changed; reopen the campaign review.")}};
    QVariantList rows; for (int i=0;i<qMin(50,int(records.size()));++i) rows << campaignMap(records.at(i));
    return {{QStringLiteral("rows"),rows},{QStringLiteral("hasMore"),records.size()>50}};
}
bool DecoLogController::saveDxCampaign(const QVariantMap& values)
{
    if (values.contains(QStringLiteral("_reviewContext"))) {
        const auto expected=values.value(QStringLiteral("_reviewContext")).toMap();
        const auto current=dxCampaignReviewContext();
        if (expected.isEmpty() || current.isEmpty() || expected!=current) {
            m_dxCampaignError=tr("The log changed; reopen the campaign review."); emit dxCampaignChanged(); return false;
        }
    }
    dxcampaign::Campaign c;
    c.id=values.value(QStringLiteral("id")).toString(); c.title=values.value(QStringLiteral("title")).toString().trimmed();
    c.calls=values.value(QStringLiteral("calls")).toStringList();
    for (QString& call : c.calls) call=call.trimmed().toUpper();
    c.start=QDate::fromString(values.value(QStringLiteral("start")).toString(),Qt::ISODate);
    c.end=QDate::fromString(values.value(QStringLiteral("end")).toString(),Qt::ISODate);
    c.source=values.value(QStringLiteral("source")).toString().trimmed();
    c.verifiedAt=QDateTime::fromString(values.value(QStringLiteral("observedAt")).toString(),Qt::ISODate);
    c.bands=values.value(QStringLiteral("bands")).toStringList(); for (QString& band : c.bands) band=band.trimmed().toLower();
    c.modes=values.value(QStringLiteral("modes")).toStringList(); for (QString& mode : c.modes) mode=mode.trimmed().toUpper();
    if (values.contains(QStringLiteral("goals"))) {
        for (const QVariant& value : values.value(QStringLiteral("goals")).toList()) {
            const auto goal=value.toMap(); c.goals.append({goal.value(QStringLiteral("band")).toString().trimmed().toLower(),
                goal.value(QStringLiteral("mode")).toString().trimmed().toUpper(),goal.value(QStringLiteral("target")).toString()});
        }
    } else if (!c.id.isEmpty()) {
        const auto existing=dxcampaign::load(m_db,c.id); if (existing) c.goals=existing->goals;
    }
    c.stationProfileId=values.value(QStringLiteral("profileId")).toLongLong(); c.archived=values.value(QStringLiteral("archived")).toBool();
    if (values.contains(QStringLiteral("watched"))) c.watched=values.value(QStringLiteral("watched")).toBool();
    else if (!c.id.isEmpty()) {
        const auto existing=dxcampaign::load(m_db,c.id);
        if (existing) c.watched=existing->watched;
    }
    if (values.contains(QStringLiteral("watchGoalsOnly"))) c.watchGoalsOnly=values.value(QStringLiteral("watchGoalsOnly")).toBool();
    else if (!c.id.isEmpty()) { const auto existing=dxcampaign::load(m_db,c.id); if (existing) c.watchGoalsOnly=existing->watchGoalsOnly; }
    c.revision=values.value(QStringLiteral("revision")).toInt();
    const auto expectedProfile=values.contains(QStringLiteral("_reviewProfileUuid"))
        ? std::optional<QString>(values.value(QStringLiteral("_reviewProfileUuid")).toString()) : std::nullopt;
    if (!dxcampaign::save(m_db,c,&m_dxCampaignError,expectedProfile,values.value(QStringLiteral("_basedOnRevision"),0).toInt())) {
        if (m_dxCampaignError==QLatin1String("Station profile changed; review the campaign again"))
            m_dxCampaignError=tr("The station profile changed; review the campaign again.");
        emit dxCampaignChanged(); return false;
    }
    reloadDxCampaignWatches();
    m_dxCampaign=campaignMap(c); m_dxCampaignPath=m_db.path(); m_dxCampaignContext=dxcampaign::captureReviewContext(m_db); m_dxCampaignError.clear(); emit dxCampaignChanged(); refreshDxCampaign(); return true;
}

bool DecoLogController::selectDxCampaign(const QString& id)
{
    const auto c=dxcampaign::load(m_db,id,&m_dxCampaignError);
    if (!c) { emit dxCampaignChanged(); return false; }
    m_dxCampaign=campaignMap(*c); m_dxCampaignPath=m_db.path(); m_dxCampaignContext=dxcampaign::captureReviewContext(m_db); m_dxCampaignError.clear(); emit dxCampaignChanged(); refreshDxCampaign(); return true;
}

void DecoLogController::refreshDxCampaign()
{
    if (m_shuttingDown || m_dxCampaign.isEmpty()) return;
    if (!m_dxCampaignContext || !dxcampaign::reviewContextCurrent(m_db,*m_dxCampaignContext)) {
        ++m_dxCampaignGeneration; m_dxCampaignPool.clear(); m_dxCampaign.clear(); m_dxCampaignMatrix.clear();
        m_dxCampaignContext.reset();
        m_dxCampaignBusy=false; m_dxCampaignError=tr("Log changed"); emit dxCampaignChanged(); return;
    }
    const auto context=*m_dxCampaignContext;
    const qint64 dataVersion=m_db.dataVersion();
    if (dataVersion<0) { m_dxCampaignDataVersion=-1; m_dxCampaignMatrix.clear(); m_dxCampaignBusy=false; m_dxCampaignError=tr("Cannot check campaign log changes"); emit dxCampaignChanged(); return; }
    const quint64 logVersion=m_logVersion;
    m_dxCampaignDataVersion=dataVersion; m_dxCampaignLogVersion=logVersion;
    const QString id=m_dxCampaign.value(QStringLiteral("id")).toString(), path=m_db.path();
    const quint64 generation=++m_dxCampaignGeneration; m_dxCampaignPool.clear();
    m_dxCampaignMatrix.clear(); m_dxCampaignBusy=true; m_dxCampaignError.clear(); emit dxCampaignChanged();
    QPointer<DecoLogController> self(this);
    m_dxCampaignPool.start([self,path,id,generation,context,dataVersion,logVersion] {
        LogDatabase db; QString error; QVariantList rows; QVariantMap campaign; bool workerChanged=false;
        if (!db.open(path)) error=db.lastError();
        else if (db.identity()!=context.identity || db.openFileIdentity()!=context.fileIdentity || !db.fileIdentityMatchesOpen()) error=QStringLiteral("Log changed");
        else {
            const qint64 workerVersion=db.dataVersion();
            const auto c=dxcampaign::load(db,id,&error);
            if (c) {
                campaign=campaignMap(*c);
                const auto matrix=dxcampaign::matrix(db,*c,&error);
                for (const auto& cell : matrix) rows << QVariantMap{{QStringLiteral("band"),cell.band},
                    {QStringLiteral("mode"),cell.mode},{QStringLiteral("worked"),cell.worked},{QStringLiteral("confirmed"),cell.confirmed},
                    {QStringLiteral("target"),cell.target},{QStringLiteral("needed"),cell.needed}};
                if (qEnvironmentVariableIsSet("DECOLOG_TEST_DX_MATRIX_TRACE") && !rows.isEmpty())
                    qWarning("PROBE dxmatrixrace worker worked=%d",rows.first().toMap().value(QStringLiteral("worked")).toInt());
            }
            workerChanged=workerVersion<0 || db.dataVersion()!=workerVersion;
        }
        if (!self) return;
        QMetaObject::invokeMethod(self.data(),[self,generation,context,campaign,rows,error,dataVersion,logVersion,workerChanged] {
            if (!self || generation!=self->m_dxCampaignGeneration) return;
            self->m_dxCampaignBusy=false;
            if (!dxcampaign::reviewContextCurrent(self->m_db,context) || error==QLatin1String("Log changed")) {
                self->m_dxCampaign.clear(); self->m_dxCampaignContext.reset(); self->m_dxCampaignMatrix.clear(); self->m_dxCampaignError=self->tr("Log changed"); }
            else if (workerChanged || self->m_db.dataVersion()!=dataVersion || self->m_logVersion!=logVersion) {
                self->m_dxCampaignDataVersion=-1; self->m_dxCampaignMatrix.clear(); self->m_dxCampaignError=self->tr("Campaign data changed; updating"); }
            else { if (!campaign.isEmpty()) self->m_dxCampaign=campaign; self->m_dxCampaignMatrix=rows; self->m_dxCampaignError=error; }
            emit self->dxCampaignChanged();
        },Qt::QueuedConnection);
    });
}

QVariantList DecoLogController::dxCampaignSpots(int maxAgeMinutes) const
{
    if (!m_cluster || m_dxCampaign.isEmpty() || !m_dxCampaignContext || !dxcampaign::reviewContextCurrent(m_db,*m_dxCampaignContext)) return {};
    const auto campaign=dxcampaign::load(m_db,m_dxCampaign.value(QStringLiteral("id")).toString());
    if (!campaign || campaign->revision!=m_dxCampaign.value(QStringLiteral("revision")).toInt()) return {};
    QVariantList spots=m_cluster->campaignRecommendations(*campaign,maxAgeMinutes);
    if (m_dxCampaignBusy || m_dxCampaignMatrix.isEmpty() || !m_dxCampaignError.isEmpty() || m_dxCampaignDataVersion<0 ||
        m_db.dataVersion()!=m_dxCampaignDataVersion || m_logVersion!=m_dxCampaignLogVersion) return spots;
    for (QVariant& item : spots) {
        QVariantMap spot=item.toMap();
        const QString band=spot.value(QStringLiteral("band")).toString().trimmed().toLower();
        const QString mode=dxcampaign::matrixMode(*campaign,spot.value(QStringLiteral("mode")).toString());
        for (const QVariant& value : m_dxCampaignMatrix) {
            const QVariantMap cell=value.toMap();
            if (cell.value(QStringLiteral("band")).toString()!=band || cell.value(QStringLiteral("mode")).toString()!=mode) continue;
            spot.insert(QStringLiteral("goalTarget"),cell.value(QStringLiteral("target")));
            spot.insert(QStringLiteral("goalNeeded"),cell.value(QStringLiteral("needed")));
            break;
        }
        item=spot;
    }
    std::stable_sort(spots.begin(),spots.end(),[](const QVariant& a,const QVariant& b) {
        const auto priority=[](const QVariant& v) { const auto row=v.toMap(); return row.value(QStringLiteral("goalNeeded")).toBool() ? 2 : row.value(QStringLiteral("goalTarget")).toString().isEmpty() ? 1 : 0; };
        return priority(a)>priority(b);
    });
    return spots;
}

QVariantMap DecoLogController::qslGoalSelection() const
{
    const int profile=m_awardFilter.stationProfileId;
    QString error;
    const QString account=m_awardFilter.awardAccountUuid;
    QSqlQuery snapshot(m_db.connection());
    if (!snapshot.exec(QStringLiteral("SAVEPOINT qsl_goal_snapshot")))
        return {{QStringLiteral("error"),snapshot.lastError().text()}};
    const auto goals=qslplanner::loadGoalSelectionForAccount(m_db,profile,account,&error);
    QString token;
    if (error.isEmpty()) token=qslplanner::goalSelectionToken(m_db,profile,account,&error);
    QSqlQuery release(m_db.connection());
    if (!release.exec(QStringLiteral("RELEASE SAVEPOINT qsl_goal_snapshot")) && error.isEmpty()) error=release.lastError().text();
    const auto accountHash=QCryptographicHash::hash(account.toUtf8(),QCryptographicHash::Sha256).toHex();
    const QString scope=QStringLiteral("%1:%2:%3").arg(m_db.openGeneration()).arg(profile).arg(QString::fromLatin1(accountHash));
    return {{QStringLiteral("scope"),scope},{QStringLiteral("token"),token},{QStringLiteral("found"),bool(goals)},
            {QStringLiteral("goals"),goals ? QVariant(*goals) : QVariant(QStringList{})},
            {QStringLiteral("error"),error}};
}

QString DecoLogController::saveQslGoalSelection(const QStringList& goals, const QString& expectedToken)
{
    QString error;
    if (!qslplanner::saveGoalSelectionGuarded(m_db,m_awardFilter.stationProfileId,m_awardFilter.awardAccountUuid,goals,expectedToken,&error)) {
        if (error == QLatin1String("The saved QSL goals changed; reload them before saving."))
            return tr("The saved QSL goals changed. Reload them before saving.");
        return error.isEmpty() ? tr("Cannot save QSL goals") : error;
    }
    return {};
}

void DecoLogController::buildQslPlan(const QStringList& requested)
{
    const QSet<QString> goals(requested.cbegin(), requested.cend());
    if (goals.isEmpty() || !m_db.isOpen() || m_db.path().isEmpty() || m_db.path() == QLatin1String(":memory:")) {
        m_qslPlanSnapshot.reset(); m_qslPlanPool.clear();
        m_qslPlanVersionTimer.stop(); m_qslPlanDataVersion=-1;
        m_qslPlan = {{QStringLiteral("error"), tr("Choose at least one award and open a log")}};
        m_qslPlanBusy = false; ++m_qslPlanGeneration; emit qslPlanChanged(); return;
    }
    if (!m_db.fileIdentityMatchesOpen()) {
        m_qslPlanSnapshot.reset(); m_qslPlanPool.clear(); m_qslPlanVersionTimer.stop(); m_qslPlanDataVersion=-1;
        m_qslPlan={{QStringLiteral("error"),tr("Log file changed; reopen it before planning")}}; m_qslPlanBusy=false; ++m_qslPlanGeneration; emit qslPlanChanged(); return;
    }
    const QString path=m_db.path(), identity=m_db.identity(); const AwardFilter filter=m_awardFilter;
    const QByteArray fileToken=m_db.openFileIdentity();
    const qint64 dataVersion=m_db.dataVersion(), connectionChanges=m_db.connectionChanges(); const quint64 openGeneration=m_db.openGeneration(), logVersion=m_logVersion;
    if (identity.isEmpty() || dataVersion<0 || connectionChanges<0) {
        m_qslPlanSnapshot.reset(); m_qslPlanPool.clear(); m_qslPlanVersionTimer.stop(); m_qslPlanDataVersion=-1;
        m_qslPlan={{QStringLiteral("error"),tr("Cannot verify the log snapshot")}}; m_qslPlanBusy=false; ++m_qslPlanGeneration; emit qslPlanChanged(); return;
    }
    m_qslPlanDataVersion=dataVersion; m_qslPlanConnectionChanges=connectionChanges; m_qslPlanOpenGeneration=openGeneration; m_qslPlanIdentity=identity;
    m_qslPlanVersionTimer.start();
    QHash<int, QString> names;
    for (const auto& entity : m_countries.entities()) names.insert(entity.dxcc,entity.name);
    const AwardCalculator calc=awardCalculator(names);
    const quint64 generation=++m_qslPlanGeneration;
    m_qslPlanSnapshot.reset(); m_qslPlan.clear(); m_qslPlanBusy=true; emit qslPlanChanged();
    QPointer<DecoLogController> self(this);
    m_qslPlanPool.clear();
    m_qslPlanPool.start([self,path,identity,fileToken,dataVersion,connectionChanges,openGeneration,logVersion,filter,goals,calc,generation] {
        LogDatabase db; qslplanner::Plan plan;
        if (!db.openReadOnly(path)) plan.error=db.lastError();
        else if (!db.fileIdentityMatchesOpen() || db.openFileIdentity()!=fileToken || db.identity()!=identity) plan.error=QStringLiteral("Log identity or file changed");
        else plan=qslplanner::build(db,filter,goals,calc);
        QVariantList rows;
        QVariantList routes;
        for (const auto& route : plan.paperRoutes) {
            QVariantList ids; for (qint64 id : route.qsoIds) ids << id;
            QVariantMap row{{QStringLiteral("manager"),route.manager},{QStringLiteral("channel"),route.channel},
                {QStringLiteral("qsoIds"),ids},{QStringLiteral("uniqueBenefits"),route.uniqueBenefits},
                {QStringLiteral("costError"),route.costError}};
            if (route.cost) row.insert(QStringLiteral("cost"),QVariantMap{
                {QStringLiteral("amount"),route.cost->amount},{QStringLiteral("currency"),route.cost->currency},
                {QStringLiteral("basis"),route.cost->basis},{QStringLiteral("source"),route.cost->source},
                {QStringLiteral("observedDate"),route.cost->observedDate}});
            routes << row;
        }
        QVariantList electronic;
        for (const auto& group : plan.pendingElectronic)
            electronic << QVariantMap{{QStringLiteral("service"),group.service},{QStringLiteral("qsoCount"),group.qsoIds.size()},
                                      {QStringLiteral("uniqueBenefits"),group.uniqueBenefits}};
        QVariantList unverifiedElectronic;
        for (const auto& group : plan.unverifiedElectronic) {
            unverifiedElectronic << QVariantMap{{QStringLiteral("service"),group.service},
                {QStringLiteral("qsoCount"),group.qsoIds.size()},{QStringLiteral("uniqueBenefits"),group.uniqueBenefits},
                {QStringLiteral("queuedCount"),group.queuedCount},{QStringLiteral("requestedCount"),group.requestedCount}};
        }
        QVariantList ungrouped; for (qint64 id : plan.ungroupedPaperQsoIds) ungrouped << id;
        for (const auto& candidate : plan.candidates) {
            QVariantList benefits;
            QVariantList pendingDetails;
            for (const auto& pending : candidate.pendingDetails) pendingDetails << QVariantMap{
                {QStringLiteral("service"),pending.service},{QStringLiteral("date"),pending.date},
                {QStringLiteral("rawDate"),pending.rawDate},{QStringLiteral("dateStatus"),pending.dateStatus},
                {QStringLiteral("days"),pending.days}};
            QStringList marginal;
            for (const auto& key : candidate.marginalBenefits) marginal << key.first.toUpper()+QLatin1Char(' ')+key.second;
            for (const auto& benefit : candidate.benefits) {
                auto toVariants=[](const QList<qint64>& ids) {
                    QVariantList result; for (qint64 id : ids) result << id; return result;
                };
                benefits << QVariantMap{{QStringLiteral("award"),benefit.award},{QStringLiteral("key"),benefit.key},
                    {QStringLiteral("services"),benefit.acceptedServices},
                    {QStringLiteral("alternatives"),toVariants(benefit.alternativePage(candidate.qsoId,0,5))},
                    {QStringLiteral("alternativeCount"),benefit.alternativeCount(candidate.qsoId)},
                    {QStringLiteral("pendingAlternatives"),toVariants(benefit.alternativePage(candidate.qsoId,0,5,true))},
                    {QStringLiteral("pendingAlternativeCount"),benefit.alternativeCount(candidate.qsoId,true)}};
            }
            rows << QVariantMap{{QStringLiteral("id"),candidate.qsoId},{QStringLiteral("call"),candidate.call},
                {QStringLiteral("uuid"),candidate.qsoUuid},{QStringLiteral("revision"),candidate.revision},
                {QStringLiteral("manager"),candidate.manager},{QStringLiteral("managerSource"),candidate.managerSource},
                {QStringLiteral("paperChannel"),candidate.paperChannel},
                {QStringLiteral("managerObservedAt"),candidate.managerObservedAt.toString(Qt::ISODate)},
                {QStringLiteral("pending"),candidate.pendingServices},{QStringLiteral("queued"),candidate.queuedServices},{QStringLiteral("requested"),candidate.requestedServices},{QStringLiteral("requestedByStation"),candidate.requestedByStationServices},{QStringLiteral("ignoredReceived"),candidate.ignoredReceivedServices},{QStringLiteral("ignoredSent"),candidate.ignoredSentServices},{QStringLiteral("received"),candidate.receivedServices},{QStringLiteral("pendingDetails"),pendingDetails},{QStringLiteral("benefits"),benefits},
                {QStringLiteral("priorityRank"),candidate.priorityRank},{QStringLiteral("usableBenefitCount"),candidate.usableBenefitCount},{QStringLiteral("marginalBenefits"),marginal},
                {QStringLiteral("pendingMarginalCount"),candidate.pendingMarginalCount}};
        }
        if (!self) return;
        const auto snapshot=std::make_shared<const qslplanner::Plan>(std::move(plan));
        QMetaObject::invokeMethod(self.data(),[self,path,identity,dataVersion,connectionChanges,openGeneration,logVersion,generation,snapshot,rows,routes,electronic,unverifiedElectronic,ungrouped] {
            if (!self || generation!=self->m_qslPlanGeneration) return;
            self->m_qslPlanBusy=false;
            if (self->m_db.path()!=path || !self->m_db.fileIdentityMatchesOpen() || self->m_db.identity()!=identity || self->m_db.openGeneration()!=openGeneration ||
                self->m_db.dataVersion()!=dataVersion || self->m_db.connectionChanges()!=connectionChanges || self->m_logVersion!=logVersion) {
                self->m_qslPlanVersionTimer.stop(); self->m_qslPlanDataVersion=-1; self->m_qslPlan={{QStringLiteral("stale"),true}};
            }
            else { self->m_qslPlanSnapshot=snapshot; self->m_qslPlan={{QStringLiteral("error"),snapshot->error},{QStringLiteral("uniqueBenefits"),snapshot->uniqueBenefits},
                                 {QStringLiteral("logPath"),path},
                                 {QStringLiteral("candidates"),rows},{QStringLiteral("paperRoutes"),routes},{QStringLiteral("pendingElectronic"),electronic},
                                 {QStringLiteral("unverifiedElectronic"),unverifiedElectronic},
                                 {QStringLiteral("ungroupedPaperQsoIds"),ungrouped},{QStringLiteral("stale"),false}}; }
            emit self->qslPlanChanged();
        },Qt::QueuedConnection);
    });
}

bool DecoLogController::qslPlanCurrent() const
{
    return !m_qslPlanBusy && m_qslPlanSnapshot && !m_qslPlan.value(QStringLiteral("stale")).toBool() &&
           m_qslPlanDataVersion>=0 && m_db.isOpen() && m_db.fileIdentityMatchesOpen() && m_db.openGeneration()==m_qslPlanOpenGeneration &&
           m_db.identity()==m_qslPlanIdentity && m_qslPlanConnectionChanges>=0 && m_db.dataVersion()==m_qslPlanDataVersion && m_db.connectionChanges()==m_qslPlanConnectionChanges;
}

QVariantMap DecoLogController::qslPlanAlternativePage(qint64 id, const QString& award, const QString& key, int offset) const
{
    if (!qslPlanCurrent()) return {{QStringLiteral("error"),tr("Plan is no longer current")}};
    const auto& candidates=m_qslPlanSnapshot->candidates;
    const auto candidate=std::lower_bound(candidates.cbegin(),candidates.cend(),id,
        [](const qslplanner::Candidate& c,qint64 value) { return c.qsoId<value; });
    if (candidate==candidates.cend() || candidate->qsoId!=id) return {{QStringLiteral("error"),tr("QSO is not in the plan")}};
    for (const auto& benefit : candidate->benefits) {
        if (benefit.award!=award || benefit.key!=key) continue;
        const int count=benefit.alternativeCount(id); offset=qBound(0,offset,qMax(0,count-1));
        QVariantList rows;
        for (qint64 alternate : benefit.alternativePage(id,offset,50)) {
            const auto& pending=benefit.group->pendingIds;
            rows << QVariantMap{{QStringLiteral("id"),alternate},
                                {QStringLiteral("pending"),std::binary_search(pending.cbegin(),pending.cend(),alternate)}};
        }
        return {{QStringLiteral("ids"),rows},{QStringLiteral("total"),count},{QStringLiteral("offset"),offset}};
    }
    return {{QStringLiteral("error"),tr("Benefit is not in the plan")}};
}

QString DecoLogController::saveQslRouteCost(const QString& manager, const QString& channel, const QVariantMap& values)
{
    const qslplanner::RouteCost cost{values.value(QStringLiteral("amount")).toString().trimmed(),
        values.value(QStringLiteral("currency")).toString().trimmed().toUpper(),
        values.value(QStringLiteral("basis")).toString(),values.value(QStringLiteral("source")).toString().trimmed(),
        values.value(QStringLiteral("observedDate")).toString().trimmed()};
    QString error;
    if (!qslplanner::saveRouteCost(m_db,manager,channel,cost,&error)) return error;
    ++m_qslPlanGeneration; m_qslPlanPool.clear(); m_qslPlanSnapshot.reset(); m_qslPlanBusy=false; m_qslPlan.insert(QStringLiteral("stale"),true);
    emit qslPlanChanged(); return {};
}

QString DecoLogController::clearQslRouteCost(const QString& manager, const QString& channel)
{
    QString error;
    if (!qslplanner::clearRouteCost(m_db,manager,channel,&error)) return error;
    ++m_qslPlanGeneration; m_qslPlanPool.clear(); m_qslPlanSnapshot.reset(); m_qslPlanBusy=false; m_qslPlan.insert(QStringLiteral("stale"),true);
    emit qslPlanChanged(); return {};
}

QString DecoLogController::beginQslRouteCostReview()
{
    m_qslCostReviewToken.clear();
    if (!qslPlanCurrent()) return {};
    m_qslCostReviewOrigin=qslplanner::routeCostOrigin(m_db);
    if (m_qslCostReviewOrigin.identity.isEmpty() || m_qslCostReviewOrigin.fileIdentity.isEmpty() || m_qslCostReviewOrigin.dataVersion<0 || m_qslCostReviewOrigin.localChanges<0) return {};
    m_qslCostReviewPlanGeneration=m_qslPlanGeneration;
    m_qslCostReviewToken=QUuid::createUuid().toString(QUuid::WithoutBraces);
    return m_qslCostReviewToken;
}

QString DecoLogController::changeReviewedQslRouteCost(const QString& token, const QString& manager, const QString& channel, const QVariantMap& values, bool clear)
{
    if (token.isEmpty() || token!=m_qslCostReviewToken || m_qslCostReviewPlanGeneration!=m_qslPlanGeneration || !qslPlanCurrent())
        return tr("The reviewed log or plan changed; reopen the cost editor.");
    const qslplanner::RouteCost cost{values.value(QStringLiteral("amount")).toString().trimmed(),
        values.value(QStringLiteral("currency")).toString().trimmed().toUpper(), values.value(QStringLiteral("basis")).toString(),
        values.value(QStringLiteral("source")).toString().trimmed(), values.value(QStringLiteral("observedDate")).toString().trimmed()};
    QString error;
    if (!qslplanner::changeRouteCostGuarded(m_db,m_qslCostReviewOrigin,manager,channel,clear ? std::optional<qslplanner::RouteCost>{} : std::optional<qslplanner::RouteCost>{cost},&error)) return error;
    m_qslCostReviewToken.clear();
    ++m_qslPlanGeneration; m_qslPlanPool.clear(); m_qslPlanSnapshot.reset(); m_qslPlanBusy=false; m_qslPlan.insert(QStringLiteral("stale"),true);
    emit qslPlanChanged(); return {};
}

void DecoLogController::loadClubLogCty()
{
    const QString path = clublogCtyPath();
    if (!QFileInfo::exists(path)) {
        emit ctyChanged();
        return;
    }
    QPointer<DecoLogController> self(this);
    m_ctyPool.start([self, path] {
        ClubLogCty cty;
        QString error;
        const bool ok = cty.loadFile(path, &error);
        QMetaObject::invokeMethod(
            self.data(),
            [self, cty, ok, error] {
                if (!self)
                    return;
                if (ok) {
                    self->m_ctyXml = cty;
                    self->m_awardsDirty = self->m_globalAwardsDirty = true;
                    emit self->awardsChanged();
                } else {
                    self->m_ctyXmlStatus = tr("Club Log cty.xml not readable: %1").arg(error);
                }
                emit self->ctyChanged();
            },
            Qt::QueuedConnection);
    });
}

QVariantMap DecoLogController::clublogCty() const
{
    const QFileInfo file(clublogCtyPath());
    return QVariantMap{
        {QStringLiteral("loaded"), !m_ctyXml.isEmpty()},
        {QStringLiteral("date"), m_ctyXml.date().isValid() ? dates::show(m_ctyXml.date().date().toString(Qt::ISODate))
                                                          : QString()},
        {QStringLiteral("entities"), m_ctyXml.entityCount()},
        {QStringLiteral("status"), m_ctyXmlStatus},
        {QStringLiteral("busy"), m_ctyXmlBusy},
        {QStringLiteral("hasKey"), (m_qsl && !m_qsl->clubLogApiKey().isEmpty())
                                  || (m_credentials && (m_credentials->hasSecret(QStringLiteral("clublog"))
                                      || m_credentials->hasSecret(QStringLiteral("clublog-legacy-apikey"))))},
        {QStringLiteral("age"), file.exists() ? int(file.lastModified().daysTo(QDateTime::currentDateTime())) : -1},
    };
}

void DecoLogController::updateClubLogCty()
{
    if (m_ctyXmlBusy)
        return;
    const QString key = m_qsl ? m_qsl->clubLogApiKey() : QString();
    const bool hasCredential = m_credentials && m_credentials->hasSecret(QStringLiteral("clublog"));
    const bool hasSecureLegacy = m_credentials && m_credentials->hasSecret(QStringLiteral("clublog-legacy-apikey"));
    if (key.isEmpty() && !hasCredential && !hasSecureLegacy) {
        m_ctyXmlStatus = tr("A Club Log personal token or legacy API key is needed (Setup → QSL services)");
        emit ctyChanged();
        return;
    }
    m_ctyXmlBusy = true;
    const quint64 generation = ++m_ctyDownloadGeneration;
    m_ctyXmlStatus = (hasCredential || (key.isEmpty() && hasSecureLegacy)) ? tr("Reading the Club Log credential from the system keystore…")
                                   : tr("Downloading cty.xml from Club Log…");
    emit ctyChanged();
    const auto download = [this, generation](const QString& credential, const QString& key) {
    if (generation != m_ctyDownloadGeneration || !m_ctyXmlBusy) return;
    m_ctyXmlStatus = tr("Downloading cty.xml from Club Log…");
    emit ctyChanged();
    const bool personalToken = credential.startsWith(QLatin1String("cl_"));
    if (personalToken) {
        const QString restriction = ClubLogAccessGuard::restriction(credential);
        if (!restriction.isEmpty()) {
            m_ctyXmlBusy = false; m_ctyXmlStatus = restriction; emit ctyChanged(); return;
        }
    }
    QNetworkRequest request = clubLogCtyRequest(credential, key);
    if (request.url().isEmpty()) {
        m_ctyXmlBusy = false;
        m_ctyXmlStatus = tr("A Club Log personal token or legacy API key is needed (Setup → QSL services)");
        emit ctyChanged();
        return;
    }
    auto* net = new QNetworkAccessManager(this);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("DecoDXLog/%1").arg(QCoreApplication::applicationVersion()));
    request.setTransferTimeout(120'000);
    QNetworkReply* reply = net->get(request);
    QTimer::singleShot(120000, reply, [reply] {
        if (reply->isRunning()) {
            reply->setProperty("ctyDownloadTimedOut", true);
            reply->abort();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, net, key, credential, personalToken, generation] {
        if (generation != m_ctyDownloadGeneration) { reply->deleteLater(); net->deleteLater(); return; }
        if (personalToken)
            ClubLogAccessGuard::record(credential, reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(),
                                       reply->rawHeader("Retry-After"));
        reply->deleteLater();
        net->deleteLater();
        m_ctyXmlBusy = false;
        QByteArray data = reply->readAll();
        if (reply->error() != QNetworkReply::NoError) {
            if (reply->property("ctyDownloadTimedOut").toBool() || reply->error() == QNetworkReply::TimeoutError) {
                m_ctyXmlStatus = tr("Club Log: cty.xml download timed out; try again.");
                emit ctyChanged();
                return;
            }
            m_ctyXmlStatus = tr("Club Log: %1").arg(ClubLogAccessGuard::redact(
                qsl::withoutKey(network::safeErrorString(reply), key), credential));
            emit ctyChanged();
            return;
        }
        QString error;
        if (data.size() > 2 && uchar(data.at(0)) == 0x1f && uchar(data.at(1)) == 0x8b)
            data = ClubLogCty::gunzip(data, &error);
        ClubLogCty cty;
        if (data.isEmpty() || !cty.load(data, &error)) {
            m_ctyXmlStatus = tr("Club Log: the file is not a cty.xml (%1)").arg(error.left(120));
            emit ctyChanged();
            return;
        }
        QDir().mkpath(QFileInfo(clublogCtyPath()).absolutePath());
        QSaveFile out(clublogCtyPath());
        if (!out.open(QIODevice::WriteOnly) || out.write(data) != data.size() || !out.commit()) {
            m_ctyXmlStatus = tr("Club Log: could not save cty.xml; the existing file was preserved");
            emit ctyChanged();
            return;
        }
        m_ctyXml = cty;
        m_ctyXmlStatus = tr("cty.xml of %1: %2 entities").arg(dates::show(cty.date().date().toString(Qt::ISODate))).arg(cty.entityCount());
        addActivity(QStringLiteral("DXCC"), m_ctyXmlStatus, QStringLiteral("success"));
        m_awardsDirty = m_globalAwardsDirty = true;
        emit awardsChanged();
        emit ctyChanged();
    });
    };
    const auto resolveKey = [this, download, key, hasSecureLegacy, generation](const QString& credential) {
        if (generation != m_ctyDownloadGeneration || !m_ctyXmlBusy) return;
        const QString currentKey=m_qsl && !m_qsl->clubLogApiKey().isEmpty() ? m_qsl->clubLogApiKey() : key;
        const bool needsKey=clubLogCtyNeedsStoredLegacyKey(credential,currentKey,hasSecureLegacy);
        m_ctyCredentialPending=needsKey;
        resolveClubLogCtyKey(credential,currentKey,hasSecureLegacy,
          [this](ClubLogCtyKeyCallback done) { m_credentials->readSecret(QStringLiteral("clublog-legacy-apikey"),std::move(done)); },
          [this,download,credential,generation,needsKey](const QString& legacy,const QString& error) {
            if (generation != m_ctyDownloadGeneration || !m_ctyXmlBusy) return;
            m_ctyCredentialPending=false;
            if (needsKey && m_qsl && !legacy.isEmpty()) m_qsl->adoptSecureLegacyClubLogApiKey(legacy);
            const QString selected=needsKey && m_qsl ? m_qsl->clubLogApiKey() : legacy;
            if (needsKey && selected.isEmpty()) {
                m_ctyXmlBusy=false; m_ctyXmlStatus=tr("Club Log credential unavailable: %1").arg(error); emit ctyChanged(); return;
            }
            download(credential,selected);
          });
    };
    if (hasCredential || hasSecureLegacy) {
        m_ctyCredentialPending = true;
        QTimer::singleShot(15000, this, [this, generation] {
            if (generation != m_ctyDownloadGeneration || !m_ctyXmlBusy || !m_ctyCredentialPending) return;
            m_ctyCredentialPending = false;
            ++m_ctyDownloadGeneration;
            m_ctyXmlBusy = false;
            m_ctyXmlStatus = tr("Club Log: the system keystore did not respond. Check for a permission request and try again.");
            emit ctyChanged();
        });
    }
    if (hasCredential) {
        m_credentials->readSecret(QStringLiteral("clublog"), [this, resolveKey, key, hasSecureLegacy, generation](const QString& secret, const QString& error) {
            if (generation != m_ctyDownloadGeneration || !m_ctyXmlBusy) return;
            if (secret.isEmpty() && key.isEmpty() && !hasSecureLegacy) {
                m_ctyCredentialPending = false;
                m_ctyXmlBusy = false;
                m_ctyXmlStatus = tr("Club Log credential unavailable: %1").arg(error);
                emit ctyChanged();
                return;
            }
            resolveKey(secret);
        });
    } else {
        resolveKey({});
    }
}

void DecoLogController::checkEntitiesByDate()
{
    if (m_ctyXml.isEmpty() || !m_db.isOpen() || m_ctyXmlBusy)
        return;
    m_ctyXmlBusy = true;
    m_entityFixes.clear();
    m_entityFixesInfo = QVariantMap{{QStringLiteral("busy"), true}};
    emit ctyChanged();
    const QString path = m_db.path();
    const quint64 logVersion = m_logVersion;
    const ClubLogCty cty = m_ctyXml;
    const Countries countries = m_countries;
    QPointer<DecoLogController> self(this);
    m_ctyPool.start([self, path, logVersion, cty, countries] {
        QList<EntityFix> fixes;
        QVariantList examples;
        int checked = 0;
        LogDatabase db;
        if (db.open(path)) {
            QSqlQuery q(db.connection());
            q.setForwardOnly(true);
            q.exec(QStringLiteral("SELECT id, call, qso_datetime_on, IFNULL(dxcc, 0) FROM qso NOT INDEXED WHERE deleted = 0"));
            while (q.next()) {
                ++checked;
                const QString call = q.value(1).toString();
                const QDateTime when = QDateTime::fromString(q.value(2).toString(), Qt::ISODate);
                const int stored = q.value(3).toInt();
                const CtyMatch m = cty.lookup(call, when);
                if (!m.found || m.adif == stored)
                    continue;
                // Si corregge solo un DXCC vuoto o messo dal cty.csv di adesso:
                // quello scritto da LoTW o dall'operatore resta.
                const auto current = countries.lookup(call);
                if (stored != 0 && !(current && current->dxcc == stored))
                    continue;
                EntityFix fix;
                fix.id = q.value(0).toLongLong();
                fix.oldDxcc = stored;
                fix.oldCall = call;
                fix.oldDateTime = q.value(2).toString();
                fix.dxcc = m.adif;
                fix.country = current && current->dxcc == m.adif ? current->name : m.name;
                fix.cqz = m.cqz;
                fix.cont = m.cont;
                fixes << fix;
                if (examples.size() < 12) {
                    examples << QVariantMap{
                        {QStringLiteral("call"), call},
                        {QStringLiteral("date"), when.date().toString(Qt::ISODate)},
                        {QStringLiteral("from"), stored},
                        {QStringLiteral("to"), m.adif},
                        {QStringLiteral("name"), fix.country},
                        {QStringLiteral("deleted"), m.deleted},
                    };
                }
            }
            db.close();
        }
        QMetaObject::invokeMethod(
            self.data(),
            [self, path, logVersion, fixes, examples, checked] {
                if (!self)
                    return;
                self->m_ctyXmlBusy = false;
                if (self->m_db.path() != path || self->m_logVersion != logVersion) {
                    self->m_entityFixes.clear();
                    self->m_entityFixesInfo = {{QStringLiteral("stale"), true}};
                    self->addActivity(QStringLiteral("DXCC"), tr("The log changed while checking entities; run the check again"),
                                      QStringLiteral("warning"));
                    emit self->ctyChanged();
                    return;
                }
                self->m_entityFixes = fixes;
                self->m_entityFixesInfo = QVariantMap{{QStringLiteral("count"), int(fixes.size())},
                                                      {QStringLiteral("checked"), checked},
                                                      {QStringLiteral("examples"), examples}};
                emit self->ctyChanged();
            },
            Qt::QueuedConnection);
    });
}

BulkEditResult DecoLogController::processDxccBatch(LogDatabase& db, bool historical,
        const QList<EntityFix>& fixes, const Countries& countries, const ClubLogCty& cty,
        int& requested, const std::function<void(int, int)>& progress)
{
    QHash<qint64, EntityFix> byId;
    QList<qint64> ids;
    if (historical) {
        for (const EntityFix& fix : fixes) {
            if (!byId.contains(fix.id)) ids << fix.id;
            byId.insert(fix.id, fix);
        }
    } else {
        ids = db.idsWithoutDxcc();
    }
    requested = int(ids.size());
    return db.updateRecordsBatch(ids, historical ? QStringLiteral("dxcc-date") : QStringLiteral("edit"),
        [historical, &byId, &countries, &cty](qint64 id, AdifRecord& record) {
            if (!historical) return applyEntitySnapshot(record, countries, cty);
            const EntityFix fix = byId.value(id);
            const QString currentDate = LogDatabase::isoFromAdif(record.value(QStringLiteral("QSO_DATE")),
                                                                  record.value(QStringLiteral("TIME_ON")));
            // Do not apply a stale preview after an operator changed the QSO.
            if (record.value(QStringLiteral("CALL")).compare(fix.oldCall, Qt::CaseInsensitive) != 0
                || record.value(QStringLiteral("DXCC")).toInt() != fix.oldDxcc
                || QDateTime::fromString(currentDate, Qt::ISODate) != QDateTime::fromString(fix.oldDateTime, Qt::ISODate))
                return false;
            record.set(QStringLiteral("DXCC"), QString::number(fix.dxcc));
            record.set(QStringLiteral("COUNTRY"), fix.country);
            if (fix.cqz > 0) record.set(QStringLiteral("CQZ"), QString::number(fix.cqz));
            if (!fix.cont.isEmpty()) record.set(QStringLiteral("CONT"), fix.cont);
            return true;
        }, progress);
}

int DecoLogController::finishDxccBatch(bool historical, const BulkEditResult& result, int requested,
                                        const QString& version)
{
    if (historical) {
        const QSet<qint64> changed(result.changedIds.cbegin(), result.changedIds.cend());
        m_entityFixes.erase(std::remove_if(m_entityFixes.begin(), m_entityFixes.end(),
                                           [&changed](const EntityFix& fix) { return changed.contains(fix.id); }),
                            m_entityFixes.end());
        m_entityFixesInfo[QStringLiteral("count")] = int(m_entityFixes.size());
        m_entityFixesInfo[QStringLiteral("examples")] = QVariantList{};
        emit ctyChanged();
    }
    addActivity(QStringLiteral("DXCC"),
                tr("DXCC updated on %1 of %2 QSO (%3 unchanged, %4 failed; data %5)")
                    .arg(result.changed).arg(requested).arg(result.unchanged).arg(result.failed).arg(version),
                result.failed ? QStringLiteral("warning") : result.changed ? QStringLiteral("success") : QStringLiteral("info"));
    for (const QString& error : result.errors) addActivity(QStringLiteral("DXCC"), error, QStringLiteral("error"));
    if (result.changed > 0) {
        m_model->reloadAfterQslUpdate();
        m_awardsDirty = m_globalAwardsDirty = true;
        emit awardsChanged();
        emit logChanged();
        m_decoLink.resendSnapshot();
        refreshCallInfo();
    }
    emit dxccBatchFinished(historical, result.changed, result.failed);
    return result.changed;
}

int DecoLogController::applyEntityFixes()
{
    if (m_bulkProgress >= 0 || !m_db.isOpen() || m_entityFixes.isEmpty()) return 0;
    int requested = 0;
    const auto result = processDxccBatch(m_db, true, m_entityFixes, m_countries, m_ctyXml, requested);
    return finishDxccBatch(true, result, requested, m_ctyXml.date().date().toString(Qt::ISODate));
}

int DecoLogController::fillMissingDxcc()
{
    if (m_bulkProgress >= 0 || !m_db.isOpen()) return 0;
    int requested = 0;
    const auto result = processDxccBatch(m_db, false, {}, m_countries, m_ctyXml, requested);
    return finishDxccBatch(false, result, requested, m_countries.version());
}

bool DecoLogController::applyEntityFixesAsync() { return startDxccBatch(true); }
bool DecoLogController::fillMissingDxccAsync() { return startDxccBatch(false); }

bool DecoLogController::startDxccBatch(bool historical)
{
    if (m_bulkProgress >= 0 || m_ctyXmlBusy || !m_db.isOpen() || (historical && m_entityFixes.isEmpty())) return false;
    const QString path = m_db.path();
    if (path.isEmpty() || path == QLatin1String(":memory:")) {
        if (historical) applyEntityFixes(); else fillMissingDxcc();
        return true;
    }
    const QList<EntityFix> fixes = historical ? m_entityFixes : QList<EntityFix>{};
    const Countries countries = m_countries;
    const ClubLogCty cty = m_ctyXml;
    const QString version = historical ? cty.date().date().toString(Qt::ISODate) : countries.version();
    m_bulkProgress = 0;
    emit bulkChanged();
    QPointer<DecoLogController> self(this);
    m_importPool.start([self, path, historical, fixes, countries, cty, version] {
        LogDatabase db;
        BulkEditResult result;
        int requested = 0;
        if (!db.open(path)) {
            result.failed = historical ? int(fixes.size()) : 1;
            requested = result.failed;
            result.errors << db.lastError();
        } else {
            int lastPercent = -1;
            result = processDxccBatch(db, historical, fixes, countries, cty, requested,
                [self, &lastPercent](int done, int total) {
                    const int percent = total ? done * 100 / total : 100;
                    if (percent == lastPercent) return;
                    lastPercent = percent;
                    if (!self) return;
                    QMetaObject::invokeMethod(self.data(), [self, percent] {
                        if (!self) return;
                        self->m_bulkProgress = percent / 100.0;
                        emit self->bulkChanged();
                    }, Qt::QueuedConnection);
                });
        }
        if (!self) return;
        QMetaObject::invokeMethod(self.data(), [self, path, historical, version, result, requested] {
            if (!self) return;
            self->m_bulkProgress = -1;
            emit self->bulkChanged();
            if (!self->m_db.isOpen() || self->m_db.path() != path) {
                self->addActivity(QStringLiteral("DXCC"),
                                  tr("A background log change finished on a log that is no longer open"),
                                  QStringLiteral("warning"));
                return;
            }
            self->finishDxccBatch(historical, result, requested, version);
        }, Qt::QueuedConnection);
    });
    return true;
}

// ── Award ─────────────────────────────────────────────────────────────────────

const QList<AwardResult>& DecoLogController::awardResults() const
{
    decolog::StartupSpan trace("DecoLogController::awardResults");
    if (m_awardsDirty && m_db.isOpen()) {
        // Su un log in un file si contano su un altro filo: fino al risultato
        // vale quello di prima (vuoto all'avvio), e awardsChanged() lo dice.
        if (backgroundReady()) {
            scheduleStatsRefresh();
            return m_awardCache;
        }
        QHash<int, QString> names;
        for (const auto& entity : m_countries.entities())
            names.insert(entity.dxcc, entity.name);
        m_awardCache = awardCalculator(names).compute(m_db, m_awardFilter, nullptr, &m_awardCalculationError);
        m_awardsDirty = false;
    }
    return m_awardCache;
}

const QList<AwardResult>& DecoLogController::globalAwardResults() const
{
    decolog::StartupSpan trace("DecoLogController::globalAwardResults");
    if (m_globalAwardsDirty && m_db.isOpen()) {
        if (backgroundReady()) {
            scheduleStatsRefresh();
            return m_globalAwardCache;
        }
        AwardFilter filter;
        filter.confirmLotw = m_awardFilter.confirmLotw;
        filter.confirmCard = m_awardFilter.confirmCard;
        filter.confirmEqsl = m_awardFilter.confirmEqsl;
        filter.count60m = m_awardFilter.count60m;
        filter.credits = m_awardFilter.credits;
        QHash<int, QString> names;
        for (const auto& entity : m_countries.entities())
            names.insert(entity.dxcc, entity.name);
        m_globalAwardCache = awardCalculator(names).compute(m_db, filter);
        m_globalAwardsDirty = false;
    }
    return m_globalAwardCache;
}

QVariantList DecoLogController::awardSummary() const
{
    decolog::StartupSpan trace("DecoLogController::awardSummary");
    QVariantList out;
    const QStringList bands = awardBands();
    for (const AwardResult& r : awardResults()) {
        const bool officialOnly = r.id == QLatin1String("wac");
        int slotsWorked = 0, slotsConfirmed = 0;
        for (const BandTotal& t : r.bandTotals(bands, officialOnly)) {
            slotsWorked += t.worked;
            slotsConfirmed += t.confirmed;
        }
        out << QVariantMap{
            {QStringLiteral("id"), r.id},
            {QStringLiteral("title"), r.title},
            {QStringLiteral("officialRules"), r.officialRules},
            {QStringLiteral("rulesSource"), r.rulesSource},
            {QStringLiteral("verifier"), r.verifier},
            {QStringLiteral("worked"), r.worked(officialOnly)},
            {QStringLiteral("confirmed"), r.confirmed(officialOnly)},
            // Il traguardo del WAAC non e' un numero inventato: sono tutte le
            // entita' africane che il cty.csv conosce.
            {QStringLiteral("target"), r.id == QLatin1String("waac") && africanEntities() > 0
                                           ? africanEntities() : r.target},
            {QStringLiteral("total"), (r.id == QLatin1String("dxcc") || r.id == QLatin1String("dxcc_sat")) && m_countries.entityCount() > 0
                                          ? m_countries.entityCount()
                                          : r.id == QLatin1String("waac") ? africanEntities() : r.total},
            {QStringLiteral("slotsWorked"), slotsWorked},
            {QStringLiteral("slotsConfirmed"), slotsConfirmed},
            {QStringLiteral("official60m"),
             (r.id == QLatin1String("dxcc") || r.id == QLatin1String("challenge")
              || r.id == QLatin1String("was")) && !m_awardFilter.count60m},
            {QStringLiteral("personal60m"),
             (r.id == QLatin1String("dxcc") || r.id == QLatin1String("challenge")
              || r.id == QLatin1String("was")) && m_awardFilter.count60m},
            // Quello che il regolamento chiede oltre al numero: vuoto per quasi
            // tutti, una riga per chi ne ha (il DCI vuole anche le regioni).
            {QStringLiteral("requirement"), r.requirement},
        };

        // Il DXCC Challenge non e' un altro elenco di entita': sono gli stessi
        // DXCC contati banda per banda, dai 160 ai 6 metri. Per l'ARRL sono
        // dieci bande, senza i 60; con i 60 contati sono undici. Mille slot e'
        // il traguardo del primo riconoscimento.
        if (r.id == QLatin1String("dxcc")) {
            QStringList challengeBands{
                QStringLiteral("160m"), QStringLiteral("80m"),
                QStringLiteral("40m"), QStringLiteral("30m"), QStringLiteral("20m"),
                QStringLiteral("17m"), QStringLiteral("15m"), QStringLiteral("12m"),
                QStringLiteral("10m"), QStringLiteral("6m")};
            if (m_awardFilter.count60m)
                challengeBands.insert(2, QStringLiteral("60m"));
            int worked = 0, confirmed = 0;
            for (const BandTotal& t : r.bandTotals(challengeBands)) {
                worked += t.worked;
                confirmed += t.confirmed;
            }
            out << QVariantMap{
                {QStringLiteral("id"), QStringLiteral("challenge")},
                {QStringLiteral("title"), QStringLiteral("DXCC Challenge")},
                {QStringLiteral("worked"), worked},
                {QStringLiteral("confirmed"), confirmed},
                {QStringLiteral("target"), 1000},
                {QStringLiteral("total"), 0},
                {QStringLiteral("slotsWorked"), worked},
                {QStringLiteral("slotsConfirmed"), confirmed},
                // Non e' un award con i suoi elementi: la tabella per banda non
                // lo riguarda, il numero si legge nel riquadro.
                {QStringLiteral("derived"), true},
            };
        }
    }
    return out;
}

int DecoLogController::africanEntities() const
{
    // Quante entita' DXCC stanno in Africa: lo dice il cty.csv, e cambia quando
    // si aggiorna. Si conta una volta sola per file caricato.
    static QString countedFor;
    static int count = 0;
    if (countedFor != m_countries.version() || count == 0) {
        count = 0;
        for (const DxccEntity& e : m_countries.entities()) {
            if (e.continent.trimmed().toUpper() == QLatin1String("AF"))
                ++count;
        }
        countedFor = m_countries.version();
    }
    return count;
}

QStringList DecoLogController::awardBands() const
{
    // Le colonne della tabella: le bande presenti nel log, in ordine.
    return m_db.bandsInLog();
}

bool DecoLogController::awardHasMissing(const QString& awardId) const
{
    return awardId == QLatin1String("dxcc") || awardId == QLatin1String("dxcc_sat") || awardId == QLatin1String("ft2") || awardId == QLatin1String("waz")
        || awardId == QLatin1String("was");
}

QVariantList DecoLogController::awardBandTotals(const QString& awardId) const
{
    QVariantList out;
    for (const AwardResult& r : awardResults()) {
        if (r.id != awardId)
            continue;
        for (const BandTotal& t : r.bandTotals(awardBands(), r.id == QLatin1String("wac"))) {
            out << QVariantMap{{QStringLiteral("band"), t.band},
                               {QStringLiteral("worked"), t.worked},
                               {QStringLiteral("confirmed"), t.confirmed}};
        }
    }
    return out;
}

QVariantMap DecoLogController::cqMarathonPreview(int year, const QString& category,
                                                  int maxPerEntity, qint64 stationProfileId, const QString& band) const
{
    core::cqmarathon::Rules rules;
    rules.year = year;
    rules.category = category;
    rules.maxPerEntity = maxPerEntity;
    rules.stationProfileId = stationProfileId;
    rules.band = band;

    QString error;
    const QList<core::cqmarathon::Entry> entries = core::cqmarathon::loadEntries(m_db, &error);
    if (!error.isEmpty())
        return QVariantMap{{QStringLiteral("valid"), false},
                           {QStringLiteral("error"), error},
                           {QStringLiteral("selected"), QVariantList()},
                           {QStringLiteral("exclusions"), QStringList()}};

    const core::cqmarathon::Result result = core::cqmarathon::select(entries, rules);
    QString validationError;
    return QVariantMap{{QStringLiteral("valid"), result.isValid(&validationError)},
                       {QStringLiteral("error"), validationError},
                       {QStringLiteral("selected"), marathonRows(result.selected)},
                       {QStringLiteral("zoneCandidates"), marathonRows(result.zoneCandidates)},
                       {QStringLiteral("entityAlternatives"), marathonRows(result.entityAlternatives)},
                       {QStringLiteral("zoneAlternatives"), marathonRows(result.zoneAlternatives)},
                       {QStringLiteral("zoneCandidateCount"), result.zoneCandidates.size()},
                       {QStringLiteral("exclusions"), result.exclusions},
                       {QStringLiteral("warnings"), result.warnings},
                       {QStringLiteral("locationGrids"), result.locationGrids},
                       {QStringLiteral("locationMissing"), result.locationMissing},
                       {QStringLiteral("locationInvalid"), result.locationInvalid},
                       {QStringLiteral("snapshot"), marathonSnapshot(result,m_db.identity())},
                       {QStringLiteral("json"), QString::fromUtf8(result.toJson().toJson(QJsonDocument::Indented))},
                       {QStringLiteral("edition"), rules.year},
                       {QStringLiteral("category"), rules.category.trimmed().toLower()},
                       {QStringLiteral("band"), rules.band.trimmed().toLower()},
                       {QStringLiteral("maxPerEntity"), rules.maxPerEntity},
                       {QStringLiteral("stationProfileId"), rules.stationProfileId}};
}

bool DecoLogController::saveCqMarathonExport(const QUrl& file, int year, const QString& category,
                                              int maxPerEntity, qint64 stationProfileId) const
{
    if (!file.isLocalFile() || marathonTargetIsLog(file.toLocalFile(),m_db.path()))
        return false;
    core::cqmarathon::Rules rules{year, category, maxPerEntity, stationProfileId};
    QString error;
    const auto entries = core::cqmarathon::loadEntries(m_db, &error);
    if (!error.isEmpty())
        return false;
    const auto result = core::cqmarathon::select(entries, rules);
    if (!result.isValid(&error))
        return false;
    QSaveFile output(file.toLocalFile());
    if (!output.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    const QByteArray data = result.toJson().toJson(QJsonDocument::Indented);
    return output.write(data) == data.size() && output.commit();
}

QString DecoLogController::saveReviewedCqMarathonExport(const QUrl& file, int year, const QString& category,
        int maxPerEntity, qint64 stationProfileId, const QString& snapshot,
        const QVariantList& entityIds, const QVariantList& zoneIds, const QString& band) const
{
    if (!file.isLocalFile() || file.toLocalFile().isEmpty()) return tr("Choose a local JSON file");
    if (!m_db.isOpen() || m_db.identity().isEmpty() || stationProfileId<=0 || !m_db.stationProfile(stationProfileId))
        return tr("The log or station profile is unavailable");
    if (marathonTargetIsLog(file.toLocalFile(),m_db.path())) return tr("Choose a file other than the log database");
    QString error;
    const auto entries=cqmarathon::loadEntries(m_db,&error);
    if (!error.isEmpty()) return error;
    auto result=cqmarathon::select(entries,{year,category,maxPerEntity,stationProfileId,band});
    if (!result.isValid(&error)) return error;
    if (snapshot.isEmpty() || snapshot!=marathonSnapshot(result,m_db.identity())) return tr("The preview changed; refresh it before exporting");
    const auto ids=[](const QVariantList& values, QList<qint64>& out) {
        for (const auto& value : values) { bool ok=false; const qint64 id=value.toLongLong(&ok); if (!ok || id<=0) return false; out << id; }
        return true;
    };
    QList<qint64> entities,zones;
    if (!ids(entityIds,entities) || !ids(zoneIds,zones) || !cqmarathon::applyReviewChoices(result,entities,zones,&error))
        return error.isEmpty() ? tr("Invalid reviewed choices") : error;
    QSaveFile output(file.toLocalFile());
    if (!output.open(QIODevice::WriteOnly)) return output.errorString();
    auto document=result.toJson().object(); document.insert(QStringLiteral("previewSnapshot"),snapshot);
    const auto bytes=QJsonDocument(document).toJson(QJsonDocument::Indented);
    if (output.write(bytes)!=bytes.size() || !output.commit()) return output.errorString();
    return {};
}

QVariantMap DecoLogController::loadReviewedCqMarathonExport(const QUrl& file, int year, const QString& category,
        int maxPerEntity, qint64 stationProfileId, const QString& snapshot, const QString& band) const
{
    const auto fail=[](const QString& error) { return QVariantMap{{QStringLiteral("error"),error}}; };
    if (!file.isLocalFile() || file.toLocalFile().isEmpty()) return fail(tr("Choose a local JSON file"));
    if (!m_db.isOpen() || m_db.identity().isEmpty() || stationProfileId<=0 || !m_db.stationProfile(stationProfileId)) return fail(tr("The log or station profile is unavailable"));
    QFile input(file.toLocalFile());
    if (!input.open(QIODevice::ReadOnly)) return fail(input.errorString());
    if (input.size()>128*1024*1024) return fail(tr("Review file exceeds 128 MiB"));
    QJsonParseError parseError; const auto json=QJsonDocument::fromJson(input.readAll(),&parseError);
    if (parseError.error!=QJsonParseError::NoError || !json.isObject()) return fail(tr("Invalid review JSON"));
    QString error; const auto entries=cqmarathon::loadEntries(m_db,&error);
    if (!error.isEmpty()) return fail(error);
    auto result=cqmarathon::select(entries,{year,category,maxPerEntity,stationProfileId,band});
    if (!result.isValid(&error)) return fail(error);
    if (snapshot.isEmpty() || snapshot!=marathonSnapshot(result,m_db.identity())) return fail(tr("The preview changed; refresh it before importing"));
    const QString savedSnapshot=json.object().value(QStringLiteral("previewSnapshot")).toString();
    const bool legacy=savedSnapshot!=snapshot && (savedSnapshot==marathonLegacySnapshot(result,m_db.identity()) ||
                                                   savedSnapshot==marathonPrePropagationSnapshot(result,m_db.identity()) ||
                                                   savedSnapshot==marathonPreFrequencySnapshot(result,m_db.identity()));
    if (!cqmarathon::restoreReviewChoices(result,json.object(),legacy ? savedSnapshot : snapshot,&error)) return fail(error);
    return {{QStringLiteral("error"),QString()}, {QStringLiteral("selected"),marathonRows(result.selected)},
            {QStringLiteral("zoneCandidates"),marathonRows(result.zoneCandidates)},
            {QStringLiteral("notice"), legacy ? tr("Restored an older review; recheck current location, propagation and frequency evidence") : QString()}};
}

QString DecoLogController::exportCqMarathonReviewAdif(const QUrl& file,int year,qint64 stationProfileId)
{
    if (m_marathonAdifBusy) return tr("A Marathon export is already running");
    if (!m_db.isOpen() || m_db.path().isEmpty() || m_db.path()==QLatin1String(":memory:"))
        return tr("Choose a file-backed log, valid year and station profile");
    if (!m_db.fileIdentityMatchesOpen() || m_db.openFileIdentity().isEmpty()) return tr("The log file changed or cannot be identified; reopen it before exporting.");
    if (m_db.identity().isEmpty() || year<1900 || year>2200 || stationProfileId<=0 || !m_db.stationProfile(stationProfileId))
        return tr("Choose a file-backed log, valid year and station profile");
    if (!file.isLocalFile() || file.toLocalFile().isEmpty()) return tr("Choose a local ADIF file");
    const QByteArray fileIdentity=m_db.openFileIdentity();
    const QString dbPath=m_db.path(), identity=m_db.identity(), path=file.toLocalFile(); const QFileInfo target(path), source(dbPath);
    const QString targetPath=target.absoluteFilePath(), sourcePath=source.absoluteFilePath(), canonical=target.canonicalFilePath();
    for (const QString& suffix:QStringList{QString(),QStringLiteral("-wal"),QStringLiteral("-shm"),QStringLiteral("-journal")}) {
        const QFileInfo protectedFile(sourcePath+suffix);
        if (targetPath==protectedFile.absoluteFilePath() || (!canonical.isEmpty() && canonical==protectedFile.canonicalFilePath())) return tr("Choose a file other than the log database");
    }
    m_marathonAdifBusy=true; ++m_exportsPending; emit exportBusyChanged(); QPointer<DecoLogController> self(this);
    m_exportPool.start([self,dbPath,identity,fileIdentity,path,year,stationProfileId] {
        core::cqmarathon::ReviewAdif report; LogDatabase db;
        if (!db.openReadOnly(dbPath)) report.error=db.lastError();
        else report=core::cqmarathon::reviewAdif(db,year,stationProfileId,identity,fileIdentity);
        if (report.error.isEmpty()) {
            QSaveFile output(path);
            if (!output.open(QIODevice::WriteOnly) || output.write(report.bytes)!=report.bytes.size()) report.error=output.errorString();
            else if (!db.fileIdentityMatchesOpen() || db.openFileIdentity()!=fileIdentity) report.error=QStringLiteral("Log file changed");
            else if (!output.commit()) report.error=output.errorString();
        }
        if (!self) return;
        QMetaObject::invokeMethod(self.data(),[self,report] {
            if (!self) return; self->m_marathonAdifBusy=false; --self->m_exportsPending; emit self->exportBusyChanged();
            const QString error = report.error == QLatin1String("Log file changed")
                ? self->tr("The log file changed or cannot be identified; reopen it before exporting.") : report.error;
            emit self->cqMarathonAdifFinished(error.isEmpty(),report.count,report.invalidTimestamp,error);
        },Qt::QueuedConnection);
    });
    return {};
}

int DecoLogController::vuccInitialThreshold(const QString& scope,const QString& band) const
{
    return core::vucc::initialThreshold(scope,band);
}

QVariantMap DecoLogController::vuccPreview(const QString& band, const QString& account,
                                            const QString& site, int target, const QString& scope, const QVariantMap& preferred, const QVariantMap& offsets, const QVariantMap& groundedAeronautical) const
{
    core::vucc::Rules rules{account, site, band, target,scope};
    QString error;
    const auto entries = core::vucc::loadEntries(m_db, &error);
    if (!error.isEmpty())
        return QVariantMap{{QStringLiteral("valid"), false}, {QStringLiteral("error"), error},
                           {QStringLiteral("eligible"), QVariantList()}, {QStringLiteral("exclusions"), QStringList()}};
    QMap<QString,qint64> choices;
    QHash<qint64,const core::vucc::Entry*> entriesById;
    if (!preferred.isEmpty() || !groundedAeronautical.isEmpty()) for (const auto& entry : entries) entriesById.insert(entry.qsoId,&entry);
    if (preferred.size()>50000) return {{QStringLiteral("valid"),false},{QStringLiteral("error"),tr("Too many VUCC choices.")}};
    for (auto it=preferred.cbegin(); it!=preferred.cend(); ++it) {
        const auto choice=it.value().toMap(); bool idOk=false;
        const qint64 id=choice.value(QStringLiteral("qsoId")).toLongLong(&idOk);
        const auto* found=entriesById.value(id,nullptr);
        if (!idOk || id<=0 || !core::vucc::validGrid4(it.key()) || !found ||
            found->qsoUuid!=choice.value(QStringLiteral("qsoUuid")).toString() ||
            found->qsoRevision!=choice.value(QStringLiteral("qsoRevision")).toInt())
            return {{QStringLiteral("valid"),false},{QStringLiteral("error"),tr("A selected QSO changed; refresh the VUCC review.")}};
        choices.insert(it.key().trimmed().toUpper(),id);
    }
    QMap<QString,int> pages;
    if (offsets.size()>50000) return {{QStringLiteral("valid"),false},{QStringLiteral("error"),tr("Too many VUCC pages.")}};
    for (auto it=offsets.cbegin(); it!=offsets.cend(); ++it) {
        bool ok=false; const int offset=it.value().toInt(&ok);
        if (!ok || offset<0 || offset%10!=0 || !core::vucc::validGrid4(it.key()))
            return {{QStringLiteral("valid"),false},{QStringLiteral("error"),tr("Invalid VUCC alternative page.")}};
        pages.insert(it.key().trimmed().toUpper(),offset);
    }
    QMap<qint64,QPair<QString,int>> grounded;
    if (groundedAeronautical.size()>50000) return {{QStringLiteral("valid"),false},{QStringLiteral("error"),tr("Too many VUCC choices.")}};
    for (auto it=groundedAeronautical.cbegin(); it!=groundedAeronautical.cend(); ++it) {
        bool ok=false; const qint64 id=it.key().toLongLong(&ok); const auto item=it.value().toMap();
        const auto* found=entriesById.value(id,nullptr);
        if (!ok || id<=0 || !found || found->qsoUuid.isEmpty() || found->qsoRevision<=0 ||
            found->qsoUuid!=item.value(QStringLiteral("qsoUuid")).toString() ||
            found->qsoRevision!=item.value(QStringLiteral("qsoRevision")).toInt() ||
            !found->call.trimmed().toUpper().split(QLatin1Char('/')).contains(QStringLiteral("AM")))
            return {{QStringLiteral("valid"),false},{QStringLiteral("error"),tr("A selected QSO changed; refresh the VUCC review.")}};
        grounded.insert(id,qMakePair(found->qsoUuid,found->qsoRevision));
    }
    const auto result = core::vucc::select(entries, rules, choices, pages, grounded);
    QVariantList aeronautical;
    for (const auto& entry : entries) if (entry.call.trimmed().toUpper().split(QLatin1Char('/')).contains(QStringLiteral("AM")))
        aeronautical << QVariantMap{{QStringLiteral("qsoId"),entry.qsoId},{QStringLiteral("qsoUuid"),entry.qsoUuid},
            {QStringLiteral("qsoRevision"),entry.qsoRevision},{QStringLiteral("call"),entry.call},{QStringLiteral("qsoUtc"),entry.qsoUtc},
            {QStringLiteral("groundedReview"),grounded.contains(entry.qsoId)}};
    QMap<QString,qint64> selectedByGrid;
    for (const auto& entry : result.eligible) selectedByGrid.insert(entry.grid,entry.qsoId);
    for (auto it=choices.cbegin(); it!=choices.cend(); ++it) {
        if (selectedByGrid.value(it.key(),0)!=it.value()) return {{QStringLiteral("valid"),false},{QStringLiteral("error"),tr("A selected QSO no longer qualifies for this preview.")}};
    }
    QVariantList eligible;
    for (const auto& entry : result.eligible)
        eligible << QVariantMap{{QStringLiteral("qsoId"), entry.qsoId},
                                {QStringLiteral("qsoUuid"),entry.qsoUuid}, {QStringLiteral("qsoRevision"),entry.qsoRevision},
                                {QStringLiteral("grid4"), entry.grid}, {QStringLiteral("call"),entry.call},
                                {QStringLiteral("gridEvidence"), QStringLiteral("local-qso-unverified")},
                                {QStringLiteral("lotwGridObservations"), entry.lotwGridObservations.toVariantList()},
                                {QStringLiteral("lotwGridObservationCount"), entry.lotwGridObservationCount},
                                {QStringLiteral("band"), entry.band},
                                {QStringLiteral("account"), entry.account},
                                {QStringLiteral("site"), entry.site},
                                {QStringLiteral("reportedVuccGrids"), entry.grids},
                                {QStringLiteral("reportedMyVuccGrids"), entry.myGrids},
                                {QStringLiteral("reportedMyGrid"), entry.myGrid},
                                {QStringLiteral("evidence"), entry.evidence},
                                {QStringLiteral("otherEvidence"), entry.otherEvidence}};
    for (qsizetype i=0;i<result.eligible.size();++i) {
        auto row=eligible[i].toMap(); const auto& e=result.eligible[i];
        QVariantList alternatives;
        for (const auto& option : result.alternatives.value(e.grid))
            alternatives << QVariantMap{{QStringLiteral("qsoId"),option.qsoId},{QStringLiteral("qsoUuid"),option.qsoUuid},
                {QStringLiteral("qsoRevision"),option.qsoRevision},{QStringLiteral("qsoUtc"),option.qsoUtc},{QStringLiteral("evidence"),option.evidence},{QStringLiteral("call"),option.call}};
        row.insert(QStringLiteral("alternatives"),alternatives);
        row.insert(QStringLiteral("alternativeCount"),result.alternativeCounts.value(e.grid));
        row.insert(QStringLiteral("alternativeOffset"),result.alternativeOffsets.value(e.grid));
        row.insert(QStringLiteral("propMode"),e.propMode); row.insert(QStringLiteral("satName"),e.satName);
        row.insert(QStringLiteral("rxBand"),e.rxBand); row.insert(QStringLiteral("classification"),e.classification); row.insert(QStringLiteral("qsoUtc"),e.qsoUtc);
        row.insert(QStringLiteral("groundedReview"),grounded.contains(e.qsoId)); eligible[i]=row;
    }
    QString validationError;
    const QByteArray resultJson=result.toJson().toJson(QJsonDocument::Compact);
    const QByteArray snapshotData=m_db.identity().toUtf8()+QByteArray("\0",1)+QByteArray::number(m_db.openGeneration())+QByteArray("\0",1)+resultJson;
    const QString snapshot=QString::fromLatin1(QCryptographicHash::hash(snapshotData,QCryptographicHash::Sha256).toHex());
    return QVariantMap{{QStringLiteral("valid"), result.isValid(&validationError)},
                       {QStringLiteral("snapshot"),snapshot},
                       {QStringLiteral("logGeneration"),QString::number(m_db.openGeneration())},
                       {QStringLiteral("error"), validationError},
                       {QStringLiteral("officialRulesVerified"), result.officialRulesVerified},{QStringLiteral("scope"),rules.scope},
                       {QStringLiteral("initialThreshold"),core::vucc::initialThreshold(rules.scope,rules.band)},
                       {QStringLiteral("siteAnchorGrid"),result.siteAnchorGrid},{QStringLiteral("siteAnchorQsoId"),result.siteAnchorQsoId},
                       {QStringLiteral("siteDistanceLimitKm"),result.siteDistanceLimitKm},{QStringLiteral("siteMissingCount"),result.siteMissingCount},
                       {QStringLiteral("siteCoordinateProblemCount"),result.siteCoordinateProblemCount},
                       {QStringLiteral("siteDistantCount"),result.siteDistantCount},{QStringLiteral("siteDistanceWarnings"),result.siteDistanceWarnings},
                       {QStringLiteral("siteUniqueLocators"),result.siteUniqueLocators},{QStringLiteral("siteComparedLocators"),result.siteComparedLocators},
                       {QStringLiteral("siteScreenTruncated"),result.siteScreenTruncated},
                       {QStringLiteral("eligible"), eligible},
                       {QStringLiteral("aeronauticalReview"), aeronautical},
                       {QStringLiteral("exclusions"), result.exclusions},
                       {QStringLiteral("json"), QString::fromUtf8(result.toJson().toJson(QJsonDocument::Indented))}};
}

QString DecoLogController::saveVuccReview(const QUrl& file, const QString& band, const QString& account, const QString& site,
        int target, const QString& scope, const QVariantMap& preferred, const QVariantMap& offsets, const QString& snapshot, const QVariantMap& groundedAeronautical) const
{
    if (!file.isLocalFile() || file.toLocalFile().isEmpty()) return tr("Choose a local JSON file.");
    if (!m_db.isOpen() || m_db.identity().isEmpty() || !m_db.fileIdentityMatchesOpen() || m_db.openFileIdentity().isEmpty())
        return tr("The log changed; reopen it.");
    const QString path=file.toLocalFile();
    if (marathonTargetIsLog(path,m_db.path())) return tr("Choose a file other than the log database.");
    const auto destination=core::fileidentity::read(path);
    for (const auto& suffix : {QString(),QStringLiteral("-wal"),QStringLiteral("-shm"),QStringLiteral("-journal")}) {
        const auto protectedIdentity=core::fileidentity::read(m_db.path()+suffix);
        if (!destination.isEmpty() && destination==protectedIdentity) return tr("Choose a file other than the log database.");
    }
    const auto displayed=vuccPreview(band,account,site,target,scope,preferred,offsets,groundedAeronautical);
    if (!displayed.value(QStringLiteral("valid")).toBool() || snapshot.isEmpty() || snapshot!=displayed.value(QStringLiteral("snapshot")).toString())
        return tr("The VUCC preview changed; refresh it before saving.");
    const auto normalized=vuccPreview(band,account,site,target,scope,preferred,{},groundedAeronautical);
    if (!normalized.value(QStringLiteral("valid")).toBool()) return tr("The VUCC preview changed; refresh it before saving.");
    const QByteArray digest=QCryptographicHash::hash(normalized.value(QStringLiteral("json")).toString().toUtf8(),QCryptographicHash::Sha256).toHex();
    const QJsonObject data{{QStringLiteral("format"),QStringLiteral("decodxlog-vucc-review-1")},
        {QStringLiteral("logIdentity"),m_db.identity()},{QStringLiteral("fileIdentity"),QString::fromLatin1(m_db.openFileIdentity().toBase64())},
        {QStringLiteral("band"),band},{QStringLiteral("account"),account},{QStringLiteral("site"),site},{QStringLiteral("target"),target},
        {QStringLiteral("scope"),scope},{QStringLiteral("choices"),QJsonObject::fromVariantMap(preferred)},
        {QStringLiteral("groundedAeronautical"),QJsonObject::fromVariantMap(groundedAeronautical)},{QStringLiteral("previewDigest"),QString::fromLatin1(digest)}};
    const auto bytes=QJsonDocument(data).toJson(QJsonDocument::Indented);
    if (bytes.size()>1024*1024) return tr("The review is too large to save.");
    QSaveFile output(path); output.setDirectWriteFallback(false);
    if (!output.open(QIODevice::WriteOnly) || output.write(bytes)!=bytes.size() || !output.commit()) return tr("Could not save the VUCC review.");
    return {};
}

QVariantMap DecoLogController::loadVuccReview(const QUrl& file) const
{
    const auto fail=[](const QString& message) { return QVariantMap{{QStringLiteral("error"),message}}; };
    if (!file.isLocalFile() || file.toLocalFile().isEmpty()) return fail(tr("Choose a local JSON file."));
    if (!m_db.isOpen() || m_db.identity().isEmpty() || !m_db.fileIdentityMatchesOpen() || m_db.openFileIdentity().isEmpty()) return fail(tr("The log changed; reopen it."));
    QFile input(file.toLocalFile()); if (!input.open(QIODevice::ReadOnly)) return fail(tr("Cannot open the VUCC review."));
    if (input.size()>1024*1024) return fail(tr("The VUCC review is too large."));
    QJsonParseError error; const auto json=QJsonDocument::fromJson(input.readAll(),&error);
    if (error.error!=QJsonParseError::NoError || !json.isObject()) return fail(tr("Invalid VUCC review file."));
    const auto obj=json.object();
    if (obj.value(QStringLiteral("format")).toString()!=QLatin1String("decodxlog-vucc-review-1") ||
        obj.value(QStringLiteral("logIdentity")).toString()!=m_db.identity() ||
        obj.value(QStringLiteral("fileIdentity")).toString()!=QString::fromLatin1(m_db.openFileIdentity().toBase64()) ||
        !obj.value(QStringLiteral("choices")).isObject() || (!obj.value(QStringLiteral("groundedAeronautical")).isUndefined() && !obj.value(QStringLiteral("groundedAeronautical")).isObject()) || !obj.value(QStringLiteral("target")).isDouble() ||
        !obj.value(QStringLiteral("band")).isString() || !obj.value(QStringLiteral("account")).isString() ||
        !obj.value(QStringLiteral("site")).isString() || !obj.value(QStringLiteral("scope")).isString())
        return fail(tr("This VUCC review is invalid or belongs to another log file."));
    const QString band=obj.value(QStringLiteral("band")).toString(),account=obj.value(QStringLiteral("account")).toString(),
        site=obj.value(QStringLiteral("site")).toString(),scope=obj.value(QStringLiteral("scope")).toString();
    const int target=obj.value(QStringLiteral("target")).toInt(); const auto choices=obj.value(QStringLiteral("choices")).toObject().toVariantMap();
    const auto grounded=obj.value(QStringLiteral("groundedAeronautical")).toObject().toVariantMap();
    const auto fresh=vuccPreview(band,account,site,target,scope,choices,{},grounded);
    const auto digest=QCryptographicHash::hash(fresh.value(QStringLiteral("json")).toString().toUtf8(),QCryptographicHash::Sha256).toHex();
    if (!fresh.value(QStringLiteral("valid")).toBool() || obj.value(QStringLiteral("previewDigest")).toString()!=QString::fromLatin1(digest))
        return fail(tr("The log or VUCC preview changed; this review cannot be restored."));
    return {{QStringLiteral("error"),QString()},{QStringLiteral("band"),band},{QStringLiteral("account"),account},
        {QStringLiteral("site"),site},{QStringLiteral("scope"),scope},{QStringLiteral("target"),target},{QStringLiteral("choices"),choices},{QStringLiteral("groundedAeronautical"),grounded}};
}

QString DecoLogController::exportVuccReviewCsv(const QUrl& file, const QString& band, const QString& account,
        const QString& site, int target, const QString& scope, const QVariantMap& preferred,
        const QVariantMap& offsets, const QString& snapshot, const QVariantMap& groundedAeronautical) const
{
    if (!file.isLocalFile() || file.toLocalFile().isEmpty()) return tr("Choose a local CSV file.");
    if (!m_db.isOpen() || !m_db.fileIdentityMatchesOpen() || m_db.openFileIdentity().isEmpty()) return tr("The log changed; reopen it.");
    const QString path=file.toLocalFile();
    if (marathonTargetIsLog(path,m_db.path())) return tr("Choose a file other than the log database.");
    const auto destinationIdentity=core::fileidentity::read(path);
    for (const auto& suffix : {QString(),QStringLiteral("-wal"),QStringLiteral("-shm"),QStringLiteral("-journal")}) {
        const auto protectedIdentity=core::fileidentity::read(m_db.path()+suffix);
        if (!destinationIdentity.isEmpty() && destinationIdentity==protectedIdentity) return tr("Choose a file other than the log database.");
    }
    const auto fresh=vuccPreview(band,account,site,target,scope,preferred,offsets,groundedAeronautical);
    if (!fresh.value(QStringLiteral("valid")).toBool() || snapshot.isEmpty() || snapshot!=fresh.value(QStringLiteral("snapshot")).toString())
        return tr("The VUCC preview changed; refresh it before exporting.");
    auto rows=fresh.value(QStringLiteral("eligible")).toList();
    std::sort(rows.begin(),rows.end(),[](const QVariant& a,const QVariant& b) {
        return a.toMap().value(QStringLiteral("grid4")).toString()<b.toMap().value(QStringLiteral("grid4")).toString();
    });
    const auto csv=[](QString text) {
        if (!text.isEmpty() && QStringLiteral("=+-@\t\r").contains(text.front())) text.prepend(QLatin1Char('\''));
        text.replace(QStringLiteral("\""),QStringLiteral("\"\"")); return QStringLiteral("\"")+text+QStringLiteral("\"");
    };
    QByteArray bytes("grid,callsign,qso_utc,band,evidence,qso_id,review_status\r\n");
    for (const auto& value : rows) {
        const auto row=value.toMap(); const QString call=row.value(QStringLiteral("call")).toString().trimmed();
        if (call.isEmpty()) return tr("A candidate has no callsign; review it before exporting.");
        const QStringList cells{row.value(QStringLiteral("grid4")).toString(),call,row.value(QStringLiteral("qsoUtc")).toString(),
            row.value(QStringLiteral("band")).toString(),row.value(QStringLiteral("evidence")).toString(),row.value(QStringLiteral("qsoId")).toString(),
            groundedAeronautical.contains(row.value(QStringLiteral("qsoId")).toString()) ? QStringLiteral("local_preview_grounded_operator_review_not_arrl_credit") : QStringLiteral("local_preview_not_arrl_credit")};
        QStringList quoted; for (const auto& cell : cells) quoted << csv(cell);
        bytes+=quoted.join(QLatin1Char(',')).toUtf8()+QByteArray("\r\n");
    }
    QSaveFile output(path); output.setDirectWriteFallback(false);
    if (!output.open(QIODevice::WriteOnly) || output.write(bytes)!=bytes.size() || !output.commit())
        return tr("Could not write the VUCC review file.");
    return {};
}

QVariantMap DecoLogController::vuccLotwObservationPage(qint64 qsoId, const QString& uuid, int revision,
                                                        const QString& generation, const QString& beforeId) const
{
    bool generationOk=false, cursorOk=beforeId.isEmpty();
    const quint64 requestedGeneration=generation.toULongLong(&generationOk);
    const qint64 cursor=beforeId.isEmpty() ? 0 : beforeId.toLongLong(&cursorOk);
    if (!generationOk || !cursorOk || requestedGeneration!=m_db.openGeneration() || !m_db.sessionToken())
        return {{QStringLiteral("error"),tr("The log changed; refresh the preview.")},{QStringLiteral("rows"),QVariantList{}}};
    return m_db.lotwGridObservationPage(qsoId,uuid,revision,cursor);
}

QVariantList DecoLogController::awardGrids() const
{
    QVariantList out;
    for (const AwardResult& r : awardResults()) {
        if (r.id != QLatin1String("grids"))
            continue;
        for (const AwardItem& i : r.items)
            out << QVariantMap{{QStringLiteral("grid"), i.key}, {QStringLiteral("confirmed"), i.confirmed()}};
    }
    return out;
}

QVariantList DecoLogController::awardItems(const QString& awardId, const QString& search, const QString& view) const
{
    QVariantList out;
    const QString needle = search.trimmed().toUpper();
    const bool entityAward = awardId == QLatin1String("dxcc") || awardId == QLatin1String("dxcc_sat")
        || awardId == QLatin1String("ft2") || awardId == QLatin1String("waac");
    QHash<QString, QString> prefixes;
    if (entityAward)
        for (const DxccEntity& entity : m_countries.entities())
            prefixes.insert(QString::number(entity.dxcc), entity.prefix);
    auto matches = [&needle, &prefixes](const QString& key, const QString& name) {
        return needle.isEmpty() || key.toUpper().contains(needle) || name.toUpper().contains(needle)
            || prefixes.value(key).toUpper().contains(needle);
    };

    if (view == QLatin1String("missing")) {
        // L'elenco completo meno quello che c'e' nei risultati.
        QSet<QString> worked;
        for (const AwardResult& r : awardResults()) {
            if (r.id == awardId) {
                for (const AwardItem& i : r.items)
                    worked.insert(i.key);
            }
        }
        auto missing = [&](const QString& key, const QString& name) {
            if (worked.contains(key) || !matches(key, name))
                return;
            out << QVariantMap{
                {QStringLiteral("key"), key}, {QStringLiteral("name"), name},
                {QStringLiteral("prefix"), prefixes.value(key)},
                {QStringLiteral("bandsWorked"), QStringList()}, {QStringLiteral("bandsConfirmed"), QStringList()},
                {QStringLiteral("bandCalls"), QVariantMap()},
                {QStringLiteral("qsoCount"), 0}, {QStringLiteral("first"), QString()}, {QStringLiteral("last"), QString()},
                {QStringLiteral("firstQsoId"), 0}, {QStringLiteral("firstCall"), QString()},
                {QStringLiteral("confirmed"), false}, {QStringLiteral("missing"), true},
            };
        };
        if (awardId == QLatin1String("dxcc") || awardId == QLatin1String("dxcc_sat") || awardId == QLatin1String("ft2")) {
            for (const DxccEntity& e : m_countries.entities())
                missing(QString::number(e.dxcc), e.name);
        } else if (awardId == QLatin1String("waz")) {
            for (int zone = 1; zone <= 40; ++zone)
                missing(QString::number(zone), QString());
        } else if (awardId == QLatin1String("was")) {
            const auto& states = awards::usStates();
            for (auto it = states.cbegin(); it != states.cend(); ++it)
                missing(it.key(), it.value());
        }
        return out;
    }

    const bool onlyUnconfirmed = view == QLatin1String("unconfirmed");
    for (const AwardResult& r : awardResults()) {
        if (r.id != awardId)
            continue;
        for (const AwardItem& i : r.items) {
            if (onlyUnconfirmed && i.confirmed())
                continue;
            if (!matches(i.key, i.name) && !i.firstCall.toUpper().contains(needle))
                continue;
            QVariantMap bandCalls;
            for (auto it = i.bandCalls.cbegin(); it != i.bandCalls.cend(); ++it) bandCalls.insert(it.key(), it.value());
            out << QVariantMap{
                {QStringLiteral("key"), i.key},
                {QStringLiteral("name"), i.name},
                {QStringLiteral("prefix"), prefixes.value(i.key)},
                {QStringLiteral("bandsWorked"), QStringList(i.bandsWorked.cbegin(), i.bandsWorked.cend())},
                {QStringLiteral("bandsConfirmed"), QStringList(i.bandsConfirmed.cbegin(), i.bandsConfirmed.cend())},
                {QStringLiteral("bandCalls"), bandCalls},
                {QStringLiteral("qsoCount"), i.qsoCount},
                {QStringLiteral("first"), i.first.isValid() ? i.first.toString(dates::format()) : QString()},
                {QStringLiteral("last"), i.last.isValid() ? i.last.toString(dates::format()) : QString()},
                {QStringLiteral("firstQsoId"), i.firstQsoId},
                {QStringLiteral("firstCall"), i.firstCall},
                {QStringLiteral("confirmed"), i.confirmed()},
            };
        }
    }
    return out;
}

void DecoLogController::awardFilterChanged()
{
    QSettings s;
    s.setValue(QStringLiteral("awards/band"), m_awardFilter.band);
    s.setValue(QStringLiteral("awards/modeGroup"), m_awardFilter.modeGroup);
    s.setValue(QStringLiteral("awards/confirmLotw"), m_awardFilter.confirmLotw);
    s.setValue(QStringLiteral("awards/confirmCard"), m_awardFilter.confirmCard);
    s.setValue(QStringLiteral("awards/confirmEqsl"), m_awardFilter.confirmEqsl);
    s.setValue(QStringLiteral("awards/count60m"), m_awardFilter.count60m);
    s.setValue(QStringLiteral("awards/profile"), m_awardFilter.stationProfileId);
    s.setValue(QStringLiteral("awards/tag"), m_awardFilter.tag);
    m_awardsDirty = m_globalAwardsDirty = true;
    emit awardsChanged();
}

void DecoLogController::setAwardBand(const QString& band)
{
    if (band == m_awardFilter.band) return;
    m_awardFilter.band = band;
    awardFilterChanged();
}

void DecoLogController::setAwardModeGroup(const QString& group)
{
    if (group == m_awardFilter.modeGroup) return;
    m_awardFilter.modeGroup = group;
    awardFilterChanged();
}

QVariantMap DecoLogController::awardCredits(const QString& awardId) const
{
    return QVariantMap{
        {QStringLiteral("services"), awards::creditsFor(awardId, m_awardFilter)},
        {QStringLiteral("official"), awards::officialCredits(awardId)},
        {QStringLiteral("custom"), m_awardFilter.credits.contains(awardId)},
    };
}

void DecoLogController::setAwardCredit(const QString& awardId, const QString& service, bool on)
{
    if (!awards::creditServices().contains(service))
        return;
    QStringList list = awards::creditsFor(awardId, m_awardFilter);
    if (on && !list.contains(service))
        list << service;
    if (!on)
        list.removeAll(service);
    m_awardFilter.credits.insert(awardId, list);
    // "Nessuna" si scrive come tale: una lista vuota nel file non si distingue
    // da una che non c'e'.
    QSettings().setValue(QStringLiteral("awards/credits/") + awardId,
                         list.isEmpty() ? QStringLiteral(",") : list.join(QLatin1Char(',')));
    m_awardsDirty = m_globalAwardsDirty = true;
    emit awardsChanged();
}

void DecoLogController::resetAwardCredits(const QString& awardId)
{
    if (!m_awardFilter.credits.remove(awardId))
        return;
    QSettings().remove(QStringLiteral("awards/credits/") + awardId);
    m_awardsDirty = m_globalAwardsDirty = true;
    emit awardsChanged();
}

QVariantList DecoLogController::awardClaims() const
{
    QString error;
    const QList<core::awards::AwardClaim> claims = core::awards::AwardClaimStore::load(m_db, &error);
    QVariantList out;
    for (const auto& claim : claims) {
        QVariantMap item{
            {QStringLiteral("id"), claim.id},
            {QStringLiteral("awardId"), claim.awardId},
            {QStringLiteral("accountId"), claim.accountId},
            {QStringLiteral("category"), claim.category},
            {QStringLiteral("ruleVersion"), claim.ruleVersion},
            {QStringLiteral("state"), core::awards::AwardClaim::stateName(claim.state)},
            {QStringLiteral("createdAt"), claim.createdAt.toUTC().toString(Qt::ISODateWithMs)},
            {QStringLiteral("submittedAt"), claim.submittedAt.isValid() ? claim.submittedAt.toUTC().toString(Qt::ISODateWithMs) : QString()},
            {QStringLiteral("decidedAt"), claim.decidedAt.isValid() ? claim.decidedAt.toUTC().toString(Qt::ISODateWithMs) : QString()},
            {QStringLiteral("qsoIds"), QVariant::fromValue(claim.qsoIds)},
            {QStringLiteral("outcome"), claim.outcome},
            {QStringLiteral("evidence"), claim.evidence},
            {QStringLiteral("externalProvider"), claim.externalProvider},
            {QStringLiteral("creditedQsoIds"), QVariant::fromValue(claim.creditedQsoIds)},
            {QStringLiteral("rejectedQsoIds"), QVariant::fromValue(claim.rejectedQsoIds)}};
        out << item;
    }
    return out;
}

QString DecoLogController::createAwardClaim(const QString& awardId, const QString& ruleVersion,
                                             const QVariantList& qsoIds)
{
    if (awardId.trimmed().isEmpty() || ruleVersion.trimmed().isEmpty() || qsoIds.isEmpty())
        return {};
    core::awards::AwardClaim claim;
    claim.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    claim.awardId = awardId.trimmed();
    claim.ruleVersion = ruleVersion.trimmed();
    claim.createdAt = QDateTime::currentDateTimeUtc();
    for (const QVariant& value : qsoIds) {
        const qint64 id = value.toLongLong();
        if (id > 0)
            claim.qsoIds << id;
    }
    if (claim.qsoIds.isEmpty())
        return {};
    QString error;
    auto claims = core::awards::AwardClaimStore::load(m_db, &error);
    claims << claim;
    if (!core::awards::AwardClaimStore::save(m_db, claims, &error))
        return {};
    emit awardsChanged();
    return claim.id;
}

bool DecoLogController::transitionAwardClaim(const QString& claimId, const QString& state,
                                              const QString& note, const QString& evidence)
{
    const auto target = core::awards::AwardClaim::stateFromName(state);
    if (!target)
        return false;
    QString error;
    auto claims = core::awards::AwardClaimStore::load(m_db, &error);
    for (auto& claim : claims) {
        if (claim.id != claimId)
            continue;
        if (!claim.transitionTo(*target, QDateTime::currentDateTimeUtc(), note, &error))
            return false;
        if (!evidence.isEmpty())
            claim.evidence = evidence;
        if (!core::awards::AwardClaimStore::save(m_db, claims, &error))
            return false;
        emit awardsChanged();
        return true;
    }
    return false;
}

QString DecoLogController::reconcileAwardResult(const QString& json)
{
    QString error;
    if (!core::awards::AwardClaimStore::reconcileExternalResult(m_db, json.toUtf8(), &error))
        return error.isEmpty() ? tr("External result was rejected") : error;
    emit awardsChanged();
    return {};
}

void DecoLogController::setAwardConfirmLotw(bool on)
{
    if (on == m_awardFilter.confirmLotw) return;
    m_awardFilter.confirmLotw = on;
    awardFilterChanged();
}

void DecoLogController::setAwardConfirmCard(bool on)
{
    if (on == m_awardFilter.confirmCard) return;
    m_awardFilter.confirmCard = on;
    awardFilterChanged();
}

void DecoLogController::setAwardProfile(int profileId)
{
    if (profileId == m_awardFilter.stationProfileId) return;
    m_awardFilter.stationProfileId = qMax(0, profileId);
    awardFilterChanged();
}

void DecoLogController::setAwardAccount(const QString& account)
{
    const QString normalized=account.trimmed();
    if (normalized.size()>256 || normalized==m_awardFilter.awardAccountUuid) return;
    m_awardFilter.awardAccountUuid=normalized;
    awardFilterChanged();
}

void DecoLogController::setAwardTag(const QString& tag)
{
    if (tag.simplified() == m_awardFilter.tag) return;
    m_awardFilter.tag = tag.simplified();
    awardFilterChanged();
}

void DecoLogController::setAwardConfirmEqsl(bool on)
{
    if (on == m_awardFilter.confirmEqsl) return;
    m_awardFilter.confirmEqsl = on;
    awardFilterChanged();
}

void DecoLogController::setAwardCount60m(bool on)
{
    if (on == m_awardFilter.count60m) return;
    m_awardFilter.count60m = on;
    awardFilterChanged();
}

// ── Stazione ──────────────────────────────────────────────────────────────────

QString DecoLogController::myGrid() const
{
    const QString grid = m_profiles ? m_profiles->activeProfile().value(QStringLiteral("myGridsquare")).toString()
                                    : QString();
    return grid.isEmpty() ? m_status.deGrid : grid;
}

QVariantMap DecoLogController::myPosition() const
{
    return positionMap(maidenhead::toLatLon(myGrid()));
}

// Al primo avvio non ci sono profili: se Decodium dice chi e' e dove sta, se ne
// crea uno. L'operatore lo ritrova in "Station profiles" e lo puo' correggere.
void DecoLogController::maybeCreateProfileFromDecodium()
{
    if (!m_profiles || m_profiles->count() > 0 || m_status.deCall.isEmpty())
        return;
    QVariantMap p{
        {QStringLiteral("name"), m_status.deGrid.isEmpty()
                                     ? m_status.deCall
                                     : QStringLiteral("%1 %2").arg(m_status.deCall, m_status.deGrid.left(6))},
        {QStringLiteral("stationCallsign"), m_status.deCall},
        {QStringLiteral("myGridsquare"), m_status.deGrid},
        {QStringLiteral("isDefault"), true},
    };
    if (m_profiles->save(p) > 0)
        addActivity(QStringLiteral("LOG"), tr("Station profile created from Decodium: %1").arg(p.value("name").toString()),
                    QStringLiteral("success"));
}

void DecoLogController::applyProfile(AdifRecord& record, qint64 profileId) const
{
    if (!m_profiles || profileId <= 0)
        return;
    const QVariantMap p = m_profiles->byId(profileId);
    auto fill = [&record](const char* field, const QString& value) {
        if (record.value(QLatin1String(field)).isEmpty() && !value.isEmpty())
            record.set(QLatin1String(field), value);
    };
    fill("STATION_CALLSIGN", p.value(QStringLiteral("stationCallsign")).toString());
    fill("OPERATOR", p.value(QStringLiteral("operatorCall")).toString());
    fill("MY_GRIDSQUARE", p.value(QStringLiteral("myGridsquare")).toString());
    fill("MY_RIG", p.value(QStringLiteral("myRig")).toString());
    fill("MY_ANTENNA", p.value(QStringLiteral("myAntenna")).toString());
    const double pwr = p.value(QStringLiteral("defaultTxPwr")).toDouble();
    if (pwr > 0)
        fill("TX_PWR", QString::number(pwr));
}

// ── QSO in arrivo ─────────────────────────────────────────────────────────────

InsertResult DecoLogController::onQsoReceived(const AdifRecord& input, const QString& source, const QString& sourceApp)
{
    return receiveIncomingQso(input,source,sourceApp,nullptr);
}

InsertResult DecoLogController::receiveIncomingQso(const AdifRecord& input, const QString& source, const QString& sourceApp,
                                                    QList<PendingIncomingQso>* deferred, int localBatchSerial, const QVariantMap* durableGrant)
{
    if (input.value(QStringLiteral("APP_DECOLOG_DIAGNOSTIC")) == QLatin1String("1")) {
        InsertResult isolated;
        isolated.status = InsertResult::Status::Invalid;
        isolated.message = QStringLiteral("diagnostic QSO is isolated and is not written to the log");
        return isolated;
    }
    // Il profilo viene risolto dall'identita' dichiarata dal programma esterno:
    // prima STATION_CALLSIGN, poi OPERATOR. Se piu' profili hanno lo stesso
    // operatore e manca il nominativo di stazione, il QSO resta senza profilo
    // invece di finire in silenzio nel log sbagliato. Senza identita' si conserva
    // il comportamento storico del profilo attivo.
    const QString stationCall = input.value(QStringLiteral("STATION_CALLSIGN")).trimmed();
    const QString operatorCall = input.value(QStringLiteral("OPERATOR")).trimmed();
    qint64 profileId = m_db.profileForIdentity(stationCall, operatorCall);
    const int liveProfiles = m_db.stationProfiles(false).size();
    if (profileId == 0 && stationCall.isEmpty() && operatorCall.isEmpty() && m_profiles)
        profileId = m_profiles->activeProfileId();
    else if (profileId == 0 && liveProfiles <= 1 && m_profiles)
        profileId = m_profiles->activeProfileId();
    if (profileId == 0 && (!stationCall.isEmpty() || !operatorCall.isEmpty()) && liveProfiles > 1) {
        addActivity(QStringLiteral("LOG"),
                    tr("Incoming QSO %1 has no unique station profile; it was kept unassigned")
                        .arg(input.value(QStringLiteral("CALL")).toUpper()),
                    QStringLiteral("warning"));
    }

    // Decodium manda zone e locatore ma non il numero DXCC: senza, il QSO non
    // conta per l'FT2 Award.
    AdifRecord enriched = input;
    applyEntity(enriched);
    if (m_activation->active() && m_activation->session().serialEnabled && m_activation->session().sharedSerial &&
        !m_activation->session().sessionUuid.isEmpty() && !durableGrant) {
        QSqlQuery mode(m_db.connection());
        mode.prepare(QStringLiteral("SELECT 1 FROM app_setting WHERE key=?"));
        mode.addBindValue(QStringLiteral("contest.bandSerialEvent.")+m_activation->session().sessionUuid);
        if (!mode.exec() || mode.next()) {
            InsertResult failure; failure.status=InsertResult::Status::Invalid;
            failure.message=tr("A band-scoped serial grant is required for this contest; QSO not saved.");
            if (!deferred && source!=QLatin1String("api")) finalizeIncomingQso(input,enriched,source,sourceApp,failure);
            return failure;
        }
    }
    int suppliedSerial=0;
    if (m_activation->active() && m_activation->session().serialEnabled) {
        const QString serial=enriched.value(QStringLiteral("STX")).trimmed();
        const QString exchange=enriched.value(QStringLiteral("STX_STRING")).trimmed();
        if (!serial.isEmpty()) {
            bool valid=false; suppliedSerial=serial.toInt(&valid);
            if (!valid || suppliedSerial<=0 || suppliedSerial>=std::numeric_limits<int>::max()) {
                InsertResult failure; failure.status=InsertResult::Status::Invalid;
                failure.message=tr("Invalid supplied contest serial; QSO not saved."); return failure;
            }
        }
        static const QRegularExpression numeric(QStringLiteral("^[0-9]+$"));
        if (!serial.isEmpty() && numeric.match(exchange).hasMatch()) {
            bool serialOk=false, exchangeOk=false;
            const auto serialNumber=serial.toULongLong(&serialOk), exchangeNumber=exchange.toULongLong(&exchangeOk);
            if (!serialOk || !exchangeOk || serialNumber!=exchangeNumber) {
                InsertResult failure; failure.status=InsertResult::Status::Invalid;
                failure.message=tr("Sent serial and numeric exchange do not match; QSO not saved."); return failure;
            }
        }
    }
    // Check fields unaffected by activation before asking a shared allocator.
    // A duplicate must not consume a serial reservation.
    AdifRecord normalizedForDupe = enriched;
    adif::normalizeMode(normalizedForDupe);
    const QString dupeMode = normalizedForDupe.value(QStringLiteral("SUBMODE")).isEmpty()
                                 ? normalizedForDupe.value(QStringLiteral("MODE"))
                                 : normalizedForDupe.value(QStringLiteral("SUBMODE"));
    const bool activationDuplicate=m_activation->isDuplicate(enriched.value(QStringLiteral("CALL")), enriched.value(QStringLiteral("BAND")), dupeMode);
    if (!activationDuplicate && m_activation->active() && m_activation->session().serialEnabled && m_activation->session().sharedSerial) {
        if (const auto checked=m_db.preflightQso(enriched)) {
            if (checked->status==InsertResult::Status::Duplicate) {
                m_activation->session().applyTo(enriched,0);
                if (deferred) deferred->append(PendingIncomingQso{input,enriched,source,sourceApp,*checked});
                else finalizeIncomingQso(input,enriched,source,sourceApp,*checked);
            }
            return *checked;
        }
        // Only compare explicitly assigned serials inside this tracked session.
        // The atomic API path holds a write transaction across this check and insert.
        const int serialToCheck=localBatchSerial>0 ? localBatchSerial : suppliedSerial;
        if (serialToCheck>0 && !m_activation->session().sessionUuid.isEmpty()) {
            const auto used=durableGrant && !durableGrant->value(QStringLiteral("bandEvent")).toString().isEmpty()
                ? m_db.contestSerialUsedInSessionBand(m_activation->session().sessionUuid,serialToCheck,enriched.value(QStringLiteral("BAND")))
                : m_db.contestSerialUsedInSession(m_activation->session().sessionUuid,serialToCheck);
            if (!used) { InsertResult failure; failure.status=InsertResult::Status::Error;
                failure.message=tr("Cannot check contest serials; QSO not saved."); return failure; }
            if (*used) { InsertResult failure; failure.status=InsertResult::Status::Invalid;
                failure.message=tr("Contest serial %1 is already used in this session; QSO not saved.").arg(serialToCheck); return failure; }
        }
    }
    // Decorate duplicates without allocating a serial; other records keep the
    // ordinary or transaction-staged activation behaviour.
    if (activationDuplicate) m_activation->session().applyTo(enriched,0);
    else if (localBatchSerial > 0) {
        if (!m_activation->applyLocalBatchSerial(enriched,localBatchSerial,suppliedSerial>0 || durableGrant)) {
            InsertResult failure; failure.status=InsertResult::Status::Error;
            failure.message=QStringLiteral("local serial session changed"); return failure;
        }
    } else if (!m_activation->applyTo(enriched,suppliedSerial)) {
        InsertResult failure; failure.status=InsertResult::Status::Error;
        failure.message=tr("Contest serial unavailable or exhausted; QSO not saved."); return failure;
    }
    if (m_activation->active() && m_activation->session().stationProfileId > 0)
        profileId = m_activation->session().stationProfileId;
    // Fill the selected profile only when every identity supplied by the
    // sender agrees with it. Otherwise a missing operator could be falsely
    // attributed to a different station; keep the sender's data and warn.
    if (m_activation->active() && profileId > 0 && m_profiles) {
        const QVariantMap profile = m_profiles->byId(profileId);
        const auto compatible = [](const QString& reported, const QString& expected) {
            return reported.isEmpty() || (!expected.trimmed().isEmpty() && reported.compare(expected.trimmed(), Qt::CaseInsensitive) == 0);
        };
        const bool agrees = !profile.isEmpty() &&
            compatible(stationCall, profile.value(QStringLiteral("stationCallsign")).toString()) &&
            compatible(operatorCall, profile.value(QStringLiteral("operatorCall")).toString());
        if (agrees) {
            const auto fill = [&enriched](const char* field, const QString& value) {
                if (enriched.value(QLatin1String(field)).isEmpty() && !value.isEmpty())
                    enriched.set(QLatin1String(field), value);
            };
            fill("STATION_CALLSIGN", profile.value(QStringLiteral("stationCallsign")).toString());
            fill("OPERATOR", profile.value(QStringLiteral("operatorCall")).toString());
            fill("MY_GRIDSQUARE", profile.value(QStringLiteral("myGridsquare")).toString());
        } else if (!stationCall.isEmpty() || !operatorCall.isEmpty()) {
            profileId = 0;
            addActivity(QStringLiteral("ACT"), tr("Incoming QSO %1 has an identity conflicting with the activation profile; profile fields were not filled and the profile is unassigned.")
                            .arg(input.value(QStringLiteral("CALL")).toUpper()), QStringLiteral("warning"));
        }
    }
    InsertResult r;
    if (activationDuplicate) {
        r.status = InsertResult::Status::Duplicate;
        r.message = tr("%1 %2 %3: already worked in this activation")
                        .arg(enriched.value(QStringLiteral("CALL")).toUpper(),
                             enriched.value(QStringLiteral("BAND")), dupeMode);
    } else {
        decolog::StartupSpan trace("Incoming QSO: SQLite insert");
        const auto incomingWrite = m_incomingWriteActive;
        incomingWrite->store(true, std::memory_order_release);
        const auto clearIncomingWrite = qScopeGuard([incomingWrite] { incomingWrite->store(false, std::memory_order_release); });
        r = durableGrant ? m_db.insertQsoWithContestSerial(enriched,source,
                durableGrant->value(QStringLiteral("scope")).toString(),durableGrant->value(QStringLiteral("requester")).toString(),
                durableGrant->value(QStringLiteral("requestId")).toString(),durableGrant->value(QStringLiteral("authority")).toString(),sourceApp,false,profileId,true,0,0,{},durableGrant->value(QStringLiteral("bandEvent")).toString())
                         : m_db.insertQso(enriched, source, sourceApp, false, profileId);
    }

    if (deferred) deferred->append(PendingIncomingQso{input,enriched,source,sourceApp,r});
    else finalizeIncomingQso(input, enriched, source, sourceApp, r);
    return r;
}

void DecoLogController::finalizeIncomingQso(const AdifRecord& input, const AdifRecord& enriched,
                                             const QString& source, const QString& sourceApp, const InsertResult& r,
                                             bool activationAlreadyUpdated)
{
    const QString call = input.value(QStringLiteral("CALL")).toUpper();
    AdifRecord normalized = input;
    adif::normalizeMode(normalized);
    const QString submode = normalized.value(QStringLiteral("SUBMODE"));
    const QString mode = submode.isEmpty() ? normalized.value(QStringLiteral("MODE")) : submode;
    const QString freq = input.value(QStringLiteral("FREQ"));
    QVariantMap item{
        {QStringLiteral("time"), nowUtcLabel()},
        {QStringLiteral("call"), call},
        {QStringLiteral("band"), input.value(QStringLiteral("BAND"))},
        {QStringLiteral("freq"), freq.isEmpty() ? QString() : QString::number(freq.toDouble(), 'f', 3)},
        {QStringLiteral("mode"), mode},
        {QStringLiteral("rstSent"), input.value(QStringLiteral("RST_SENT"))},
        {QStringLiteral("rstRcvd"), input.value(QStringLiteral("RST_RCVD"))},
        {QStringLiteral("grid"), input.value(QStringLiteral("GRIDSQUARE"))},
        {QStringLiteral("app"), sourceApp},
        {QStringLiteral("message"), source == QLatin1String("n1mm") ? QStringLiteral("N1MM")
                                    : m_udp.prefersLoggedAdif() && source.startsWith(QLatin1String("udp"))
                                        ? QStringLiteral("LoggedADIF") : QStringLiteral("QSOLogged")},
        {QStringLiteral("id"), r.id},
    };

    switch (r.status) {
    case InsertResult::Status::Inserted: {
        item[QStringLiteral("status")] = QStringLiteral("logged");
        decoLinkQso(enriched, QStringLiteral("logged"), r.id, source, sourceApp);
        hamHubQso(enriched, r.id);
        m_qsl->qsoLogged(r.id);
        if (!activationAlreadyUpdated) m_activation->qsoLogged();
        if (m_net)
            m_net->qsoLogged(r.id);
        m_cloud->qsoLogged();
        {
            decolog::StartupSpan trace("Incoming QSO: update log table");
            m_model->insertQso(r.id);
        }
        const auto meta = m_db.meta(r.id);
        QString text = tr("%1 from %2 → %3 %4 %5 saved (uuid %6)")
                           .arg(item.value(QStringLiteral("message")).toString(), sourceApp, call,
                                item.value(QStringLiteral("band")).toString(), mode,
                                meta ? meta->uuid.left(4) + QStringLiteral("…") + meta->uuid.right(2) : QString());
        const bool newDxcc = mode == QLatin1String("FT2") && m_db.isFirstFt2Dxcc(r.id);
        if (newDxcc)
            text += tr(" · new DXCC on FT2: %1").arg(enriched.value(QStringLiteral("COUNTRY")).isEmpty()
                                                         ? enriched.value(QStringLiteral("DXCC"))
                                                         : enriched.value(QStringLiteral("COUNTRY")));
        item[QStringLiteral("newDxcc")] = newDxcc;
        addActivity(QStringLiteral("UDP"), text, newDxcc ? QStringLiteral("highlight") : QStringLiteral("success"));
        {
            decolog::StartupSpan trace("Incoming QSO: notify panels");
            emit logChanged();
        }
        // Decodium manda l'essenziale: nome, locatore e indirizzo li sa il
        // callbook, e il QSO se li prende da solo.
        completeFromCallbook(r.id, call);
        break;
    }
    case InsertResult::Status::Duplicate:
        item[QStringLiteral("status")] = QStringLiteral("duplicate");
        decoLinkQso(enriched, QStringLiteral("duplicate"), r.id, source, sourceApp);
        addActivity(QStringLiteral("UDP"), tr("Duplicate ignored: %1").arg(r.message), QStringLiteral("warning"));
        break;
    case InsertResult::Status::Invalid:
    case InsertResult::Status::Error:
        item[QStringLiteral("status")] = QStringLiteral("error");
        decoLinkQso(enriched, QStringLiteral("error"), 0, source, sourceApp, r.message);
        addActivity(QStringLiteral("UDP"), tr("QSO not logged: %1").arg(r.message), QStringLiteral("error"));
        break;
    }

    m_incoming.prepend(item);
    while (m_incoming.size() > kMaxIncoming)
        m_incoming.removeLast();
    emit incomingChanged();

    // LoggedADIF can arrive without a prior status packet. Follow the contact
    // when enabled, but do not replace a different active DX from the decoder.
    if (m_followDx && source.startsWith(QLatin1String("udp")) && !call.isEmpty()
        && (m_status.dxCall.trimmed().isEmpty() || m_status.dxCall.trimmed().compare(call, Qt::CaseInsensitive) == 0))
        setLookupCall(call);
    if (call == m_lookupCall.toUpper())
        refreshCallInfo();
}

// ── L'interfaccia HTTP locale ─────────────────────────────────────────────────
//
// Per chi scrive un programma accanto a DecoDXLog: sapere se un nominativo e'
// gia' stato lavorato, leggere gli ultimi QSO, registrarne uno. Tutto JSON, e
// la chiave in ogni richiesta (X-DecoDXLog-Token o Authorization: Bearer).

int DecoLogController::importedApiPort() const
{
    QSettings settings; const auto key=QStringLiteral("api/importedPort");
    if (!settings.contains(key)) return -1;
    bool ok=false; const int value=settings.value(key).toInt(&ok);
    return ok && value>=0 && value<=65535 ? value : -1;
}

QString DecoLogController::clearImportedApiPort()
{
    QSettings settings;
    const bool saved=removeImportedSettings(settings,{QStringLiteral("api/importedPort")});
    emit udpChanged();
    return saved ? QString() : tr("Could not save network settings; the proposal is kept for review.");
}

void DecoLogController::setApiPort(int port)
{
    if (port == m_apiPort || port < 0 || port > 65535)
        return;
    m_apiPort = port;
    QSettings().setValue(QStringLiteral("api/port"), port);
    startApi();
}

void DecoLogController::newApiToken()
{
    m_apiToken = LocalApiServer::newToken();
    QSettings().setValue(QStringLiteral("api/token"), m_apiToken);
    m_api.setToken(m_apiToken);
    addActivity(QStringLiteral("API"), tr("New key for the local interface: the programs using the old one must be updated"),
                QStringLiteral("warning"));
    emit udpChanged();
}

void DecoLogController::newApiReadOnlyToken()
{
    do { m_apiReadOnlyToken = LocalApiServer::newToken(); } while (m_apiReadOnlyToken == m_apiToken);
    QSettings().setValue(QStringLiteral("api/readOnlyToken"), m_apiReadOnlyToken);
    m_api.setReadOnlyToken(m_apiReadOnlyToken);
    emit udpChanged();
}

void DecoLogController::revokeApiReadOnlyToken()
{
    m_apiReadOnlyToken.clear();
    QSettings().remove(QStringLiteral("api/readOnlyToken"));
    m_api.setReadOnlyToken({});
    emit udpChanged();
}

QVariantList DecoLogController::apiExtensionCredentials() const
{
    const QByteArray raw = QSettings().value(QStringLiteral("api/extensionCredentials")).toByteArray();
    QHash<QString, ExtensionCredential> parsed;
    if (!LocalApiServer::parseExtensionCredentials(raw, &parsed) || raw.isEmpty()) return {};
    return QJsonDocument::fromJson(raw).array().toVariantList();
}

QString DecoLogController::createApiExtensionCredential(const QString& id, const QStringList& permissions)
{
    QSettings settings;
    const QByteArray raw = settings.value(QStringLiteral("api/extensionCredentials")).toByteArray();
    QHash<QString, ExtensionCredential> parsed;
    if (!LocalApiServer::parseExtensionCredentials(raw, &parsed)) return tr("Extension credential configuration is invalid.");
    QJsonArray entries = raw.isEmpty() ? QJsonArray{} : QJsonDocument::fromJson(raw).array();
    for (const auto& entry : entries)
        if (entry.toObject().value(QStringLiteral("id")).toString() == id) return tr("An extension with this ID already has a key.");
    QString token;
    do { token = LocalApiServer::newToken(); } while (token == m_apiToken || token == m_apiReadOnlyToken || parsed.contains(token));
    QJsonArray grants; for (const auto& permission : permissions) grants.append(permission);
    entries.append(QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("token"), token}, {QStringLiteral("permissions"), grants}});
    const QByteArray updated = QJsonDocument(entries).toJson(QJsonDocument::Compact);
    if (!LocalApiServer::parseExtensionCredentials(updated, &parsed)) return tr("Invalid extension ID or permissions.");
    settings.setValue(QStringLiteral("api/extensionCredentials"), updated); settings.sync();
    if (settings.status() != QSettings::NoError) return tr("Could not save extension credentials.");
    m_api.setExtensionCredentials(parsed); emit udpChanged(); return {};
}

QString DecoLogController::revokeApiExtensionCredential(const QString& id)
{
    QSettings settings;
    const QByteArray raw = settings.value(QStringLiteral("api/extensionCredentials")).toByteArray();
    QHash<QString, ExtensionCredential> parsed;
    if (!LocalApiServer::parseExtensionCredentials(raw, &parsed)) return tr("Extension credential configuration is invalid.");
    QJsonArray entries; bool found = false;
    for (const auto& entry : QJsonDocument::fromJson(raw).array()) {
        if (entry.toObject().value(QStringLiteral("id")).toString() == id) found = true;
        else entries.append(entry);
    }
    if (!found) return tr("Extension key was not found.");
    const QByteArray updated = QJsonDocument(entries).toJson(QJsonDocument::Compact);
    if (!LocalApiServer::parseExtensionCredentials(updated, &parsed)) return tr("Extension credential configuration is invalid.");
    settings.setValue(QStringLiteral("api/extensionCredentials"), updated); settings.sync();
    if (settings.status() != QSettings::NoError) return tr("Could not save extension credentials.");
    m_api.setExtensionCredentials(parsed); emit udpChanged(); return {};
}

QVariantMap DecoLogController::unresolvedApiRequests(const QString& after) const
{
    return m_db.unresolvedApiRequests(after);
}

QVariantMap DecoLogController::pendingApiDispatches(const QString& after) const
{
    return m_db.pendingApiDispatches(after);
}

QVariantMap DecoLogController::pendingApiDispatchContacts(const QString& rowId, int offset, const QString& snapshot) const
{
    return m_db.pendingApiDispatchContacts(rowId, offset, snapshot);
}

QString DecoLogController::acknowledgeApiDispatch(const QString& rowId, const QString& token, const QString& logPath)
{
    if (logPath.isEmpty() || logPath != QDir::toNativeSeparators(m_db.path())) return tr("The log changed; reload the notification.");
    QString error;
    if (!m_db.acknowledgeApiDispatch(rowId,token,&error)) return tr("The request is in use, changed, or could not be reviewed; reload and try again.");
    return {};
}

QString DecoLogController::markApiRequestReviewed(const QString& rowId, const QString& token, const QString& logPath)
{
    if (logPath.isEmpty() || logPath != QDir::toNativeSeparators(m_db.path()))
        return tr("The log changed; reload the request before review.");
    QString error;
    if (!m_db.markApiRequestReviewed(rowId,token,&error))
        return tr("The request is in use, changed, or could not be reviewed; reload and try again.");
    return {};
}

void DecoLogController::startApi()
{
    if (m_apiPort <= 0) {
        m_api.stop();
        emit udpChanged();
        return;
    }
    if (m_apiToken.isEmpty()) {
        m_apiToken = LocalApiServer::newToken();
        QSettings().setValue(QStringLiteral("api/token"), m_apiToken);
    }
    m_api.setToken(m_apiToken);
    m_api.setReadOnlyToken(m_apiReadOnlyToken);
    QHash<QString, ExtensionCredential> extensionCredentials;
    if (!LocalApiServer::parseExtensionCredentials(QSettings().value(QStringLiteral("api/extensionCredentials")).toByteArray(), &extensionCredentials))
        addActivity(QStringLiteral("API"), tr("Invalid extension credentials; extension access is disabled"), QStringLiteral("error"));
    m_api.setExtensionCredentials(extensionCredentials);
    m_api.setHandler([this](const HttpRequest& r) { return handleApi(r); });
    if (m_api.start(static_cast<quint16>(m_apiPort)))
        addActivity(QStringLiteral("API"), tr("Local interface on http://127.0.0.1:%1/api/v1/").arg(m_apiPort));
    else
        addActivity(QStringLiteral("API"), tr("Cannot open the local interface on port %1: %2").arg(m_apiPort).arg(m_api.lastError()),
                    QStringLiteral("error"));
    emit udpChanged();
}

namespace {

QJsonObject qsoJson(qint64 id, const AdifRecord& r)
{
    QJsonObject o{{QStringLiteral("id"), id}};
    for (const auto& f : r.fields()) {
        if (!f.value.isEmpty())
            o.insert(f.name.toLower(), f.value);
    }
    return o;
}

} // namespace

HttpResponse DecoLogController::handleApi(const HttpRequest& request)
{
    const QString path = request.path.endsWith(QLatin1Char('/')) ? request.path.chopped(1) : request.path;
    if (!m_db.isOpen())
        return HttpResponse::error(503, QStringLiteral("no log open"));

    if (path == QLatin1String("/api/v1/capabilities")) {
        if (request.method != "GET")
            return HttpResponse::error(405, QStringLiteral("use GET"));
        const QString requested = request.query.queryItemValue(QStringLiteral("apiVersion"));
        if (!requested.isEmpty() && requested != QLatin1String("1"))
            return HttpResponse::error(400, QStringLiteral("unsupported API version"));
        if (request.extensionCredential) {
            QJsonArray operations;
            for (const QString& permission : {QStringLiteral("status.read"), QStringLiteral("worked.read"),
                                              QStringLiteral("qso.read"), QStringLiteral("tracker.read"), QStringLiteral("qso.events")})
                if (request.extensionPermissions.contains(permission)) operations.append(permission);
            const bool eventsAllowed = request.extensionPermissions.contains(QStringLiteral("qso.events"));
            const QString eventIdentity = eventsAllowed && m_db.fileIdentityMatchesOpen() ? m_db.identity() : QString();
            if (eventsAllowed && eventIdentity.isEmpty()) return HttpResponse::error(503, QStringLiteral("event log unavailable"));
            return HttpResponse::json(200, QJsonObject{
                {QStringLiteral("eventLogIdentity"), eventIdentity},
                {QStringLiteral("apiVersion"), 1},
                {QStringLiteral("permissionModel"), QStringLiteral("extension-token")},
                {QStringLiteral("extensionId"), request.extensionId},
                {QStringLiteral("operations"), operations},
                {QStringLiteral("events"), eventsAllowed}, {QStringLiteral("txControl"), false},
                {QStringLiteral("perExtensionPermissions"), true},
                {QStringLiteral("durableAtomicIdempotency"), false}});
        }
        return HttpResponse::json(200, QJsonObject{
            {QStringLiteral("apiVersion"), 1},
            {QStringLiteral("permissionModel"), request.readOnly ? QStringLiteral("read-only-token") : QStringLiteral("shared-token")},
            {QStringLiteral("operations"), request.readOnly
                ? QJsonArray{QStringLiteral("status.read"), QStringLiteral("worked.read"), QStringLiteral("qso.read"), QStringLiteral("tracker.read")}
                : QJsonArray{QStringLiteral("status.read"), QStringLiteral("worked.read"), QStringLiteral("qso.read"), QStringLiteral("tracker.read"), QStringLiteral("qso.write"), QStringLiteral("idempotency.inspect"), QStringLiteral("qso.events")}},
            {QStringLiteral("eventLogIdentity"), request.readOnly ? QString() : m_db.identity()},
            {QStringLiteral("events"), !request.readOnly},
            {QStringLiteral("txControl"), false},
            {QStringLiteral("perExtensionPermissions"), false},
            {QStringLiteral("experimentalDurableGrantBatchV1"), !request.readOnly},
            {QStringLiteral("experimentalDurableGrantReadV1"), !request.readOnly},
            {QStringLiteral("durableAtomicIdempotency"), false},
        });
    }

    if (path == QLatin1String("/api/v1/events")) {
        if (request.method != "GET") return HttpResponse::error(405, QStringLiteral("use GET"));
        const QString expected = request.query.queryItemValue(QStringLiteral("log"));
        const QString afterText = request.query.queryItemValue(QStringLiteral("after"));
        const QString limitText = request.query.queryItemValue(QStringLiteral("limit"));
        static const QRegularExpression digits(QStringLiteral("^[0-9]{1,19}$"));
        bool afterOk=false, limitOk=false;
        const qint64 after=afterText.isEmpty() ? 0 : afterText.toLongLong(&afterOk);
        const int limit=limitText.isEmpty() ? 100 : limitText.toInt(&limitOk);
        if (expected.isEmpty() || (!afterText.isEmpty() && (!digits.match(afterText).hasMatch() || !afterOk)) ||
            (!limitText.isEmpty() && (!digits.match(limitText).hasMatch() || !limitOk)) || after<0 || limit<1 || limit>500)
            return HttpResponse::error(400, QStringLiteral("invalid event cursor, log or limit"));
        if (!m_db.fileIdentityMatchesOpen() || m_db.identity()!=expected) return HttpResponse::error(409, QStringLiteral("event log changed"));
        const auto page=m_db.extensionEventsAfter(expected,after,limit);
        if (page.gap) return HttpResponse::json(410, QJsonObject{{QStringLiteral("error"),QStringLiteral("event history pruned")},
            {QStringLiteral("prunedThrough"),QString::number(page.prunedThrough)}, {QStringLiteral("highWatermark"),QString::number(page.highWatermark)}});
        if (page.cursorAhead) return HttpResponse::json(409, QJsonObject{{QStringLiteral("error"),QStringLiteral("event cursor ahead")},
            {QStringLiteral("highWatermark"),QString::number(page.highWatermark)}});
        if (!page.ok) return HttpResponse::error(503, QStringLiteral("event journal unavailable or log changed"));
        QJsonArray events;
        for (const auto& event : page.events) {
            QJsonObject row{{QStringLiteral("sequence"),QString::number(event.sequence)},
                            {QStringLiteral("qsoUuid"),event.qsoUuid}, {QStringLiteral("revision"),event.revision},
                            {QStringLiteral("kind"),event.kind}, {QStringLiteral("recordedAt"),event.recordedAt}};
            if (!event.previousQsoUuid.isEmpty()) row.insert(QStringLiteral("previousQsoUuid"),event.previousQsoUuid);
            if (!event.service.isEmpty()) row.insert(QStringLiteral("service"),event.service);
            events.append(row);
        }
        return HttpResponse::json(200, QJsonObject{{QStringLiteral("log"),expected}, {QStringLiteral("events"),events},
            {QStringLiteral("hasMore"),page.hasMore},
            {QStringLiteral("next"),page.events.isEmpty() ? QString::number(after) : QString::number(page.events.last().sequence)}});
    }

    if (path == QLatin1String("/api/v1/tracker")) {
        if (request.method != "GET")
            return HttpResponse::error(405, QStringLiteral("use GET"));
        if (!m_predictTracker)
            return HttpResponse::error(503, QStringLiteral("tracker unavailable"));
        return HttpResponse::json(200,QJsonObject::fromVariantMap(m_predictTracker->publicStatus()));
    }

    if (path == QLatin1String("/api/v1/status")) {
        if (request.method != "GET")
            return HttpResponse::error(405, QStringLiteral("use GET"));
        const bool serialActive=m_activation && m_activation->active() && m_activation->session().serialEnabled;
        const QString serialPolicy=!serialActive ? QStringLiteral("disabled")
            : m_activation->session().sharedSerial ? QStringLiteral("shared_volatile") : QStringLiteral("local");
        return HttpResponse::json(200, QJsonObject{
            {QStringLiteral("app"), QStringLiteral("DecoDXLog")},
            {QStringLiteral("version"), QCoreApplication::applicationVersion()},
            {QStringLiteral("log"), QFileInfo(m_db.path()).completeBaseName()},
            {QStringLiteral("qsos"), m_db.qsoCount()},
            {QStringLiteral("station"), m_profiles ? m_profiles->activeProfile().value(QStringLiteral("stationCallsign")).toString()
                                                   : QString()},
            {QStringLiteral("decodium"), clientConnected()},
            {QStringLiteral("contestSerialPolicy"),serialPolicy},
        });
    }

    if (path == QLatin1String("/api/v1/worked")) {
        if (request.method != "GET")
            return HttpResponse::error(405, QStringLiteral("use GET"));
        const QString call = request.query.queryItemValue(QStringLiteral("call")).trimmed().toUpper();
        if (call.isEmpty())
            return HttpResponse::error(400, QStringLiteral("call is required"));
        const QString band = request.query.queryItemValue(QStringLiteral("band")).trimmed().toLower();
        const QString mode = request.query.queryItemValue(QStringLiteral("mode")).trimmed().toUpper();
        const WorkedBefore w = m_db.workedBefore(call);
        QJsonObject o{
            {QStringLiteral("call"), call},
            {QStringLiteral("count"), w.count},
            {QStringLiteral("bands"), QJsonArray::fromStringList(w.bands)},
            {QStringLiteral("modes"), QJsonArray::fromStringList(w.modes)},
            {QStringLiteral("last"), w.last.isValid() ? w.last.toUTC().toString(Qt::ISODate) : QString()},
            {QStringLiteral("dxcc"), w.dxcc},
            {QStringLiteral("country"), w.country},
        };
        if (!band.isEmpty())
            o.insert(QStringLiteral("workedBand"), w.bands.contains(band, Qt::CaseInsensitive));
        if (!mode.isEmpty())
            o.insert(QStringLiteral("workedMode"), w.modes.contains(mode, Qt::CaseInsensitive));
        return HttpResponse::json(200, o);
    }

    if (path == QLatin1String("/api/v1/qsos")) {
        if (request.method != "GET")
            return HttpResponse::error(405, QStringLiteral("use GET"));
        const int limit = request.query.hasQueryItem(QStringLiteral("limit"))
                              ? request.query.queryItemValue(QStringLiteral("limit")).toInt()
                              : 20;
        QJsonArray list;
        for (const qint64 id : m_db.latestIds(request.query.queryItemValue(QStringLiteral("call")), limit)) {
            if (const auto r = m_db.record(id))
                list << qsoJson(id, *r);
        }
        return HttpResponse::json(200, QJsonObject{{QStringLiteral("qsos"), list}});
    }

    if (path == QLatin1String("/api/v1/contest/serial-grant")) {
        if (request.method != "GET") return HttpResponse::error(405, QStringLiteral("use GET"));
        if (request.readOnly || request.extensionCredential) return HttpResponse::error(403, QStringLiteral("full token required"));
        QVariantMap grant;
        QString grantError;
        if (m_activation->active() && m_activation->session().serialEnabled && m_activation->session().sharedSerial && m_net)
            grant=m_net->durableSerialGrantForQsoChecked(&grantError);
        if (!grantError.isEmpty()) return HttpResponse::error(503,grantError);
        const int serial=grant.value(QStringLiteral("serial")).toInt();
        if (grant.isEmpty() || serial<=0 || serial>=std::numeric_limits<int>::max())
            return HttpResponse::json(200,QJsonObject{{QStringLiteral("available"),false}});
        return HttpResponse::json(200,QJsonObject{{QStringLiteral("available"),true},
                                                   {QStringLiteral("grant"),QJsonObject::fromVariantMap(grant)}});
    }

    if (path == QLatin1String("/api/v1/idempotency")) {
        if (request.method != "GET") return HttpResponse::error(405, QStringLiteral("use GET"));
        const QByteArray rawKey = request.headers.value("idempotency-key");
        const QString decodedKey = QString::fromUtf8(rawKey);
        if (decodedKey.toUtf8()!=rawKey) return HttpResponse::error(400, QStringLiteral("idempotency key must be valid UTF-8"));
        const QString key = decodedKey.trimmed();
        if (key.isEmpty() || key.size() > 128) return HttpResponse::error(400, QStringLiteral("valid idempotency key required"));
        QString lookupError;
        const auto entry = m_db.apiIdempotency(key, &lookupError);
        if (!lookupError.isEmpty()) return HttpResponse::error(503, QStringLiteral("idempotency lookup unavailable"));
        if (!entry) return HttpResponse::error(404, QStringLiteral("idempotency key not found"));
        QString postCommitError;
        const int pendingDispatch=m_db.apiPostCommitPendingCount(key,&postCommitError);
        if (pendingDispatch<0) return HttpResponse::error(503,QStringLiteral("post-commit journal unavailable"));
        QJsonObject answer{{QStringLiteral("state"), entry->status == 0 ? QStringLiteral("unresolved") : entry->status == -1 ? QStringLiteral("reviewed-unknown") : QStringLiteral("completed")},
                           {QStringLiteral("recordedAt"), entry->createdAt},
                           {QStringLiteral("postCommitDispatchPending"),pendingDispatch>0},
                           {QStringLiteral("postCommitQsoCount"),pendingDispatch}};
        if (entry->status <= 0) answer.insert(QStringLiteral("retrySafe"), false);
        else answer.insert(QStringLiteral("responseStatus"), entry->status);
        return HttpResponse::json(200, answer);
    }

    if (path == QLatin1String("/api/v1/qso")) {
        if (request.method != "POST")
            return HttpResponse::error(405, QStringLiteral("use POST"));
        const QByteArray rawKey = request.headers.value("idempotency-key");
        const QString decodedKey = QString::fromUtf8(rawKey);
        if (decodedKey.toUtf8()!=rawKey) return HttpResponse::error(400, QStringLiteral("idempotency key must be valid UTF-8"));
        const QString idempotencyKey = decodedKey.trimmed();
        if (idempotencyKey.size() > 128)
            return HttpResponse::error(400, QStringLiteral("idempotency key is too long"));
        const QByteArray requestFormat = request.headers.value("content-type").contains("json") ? QByteArray("json") : QByteArray("adif");
        const QString app = QString::fromUtf8(request.headers.value("x-app")).trimmed();
        const QByteArray requestApp = (app.isEmpty() ? QStringLiteral("API") : app.left(60)).toUtf8();
        std::unique_ptr<QLockFile> flightLock;
        if (!idempotencyKey.isEmpty()) {
            const QString lockPath=m_db.apiIdempotencyLockPath(idempotencyKey);
            if (lockPath.isEmpty()) return HttpResponse::error(503,QStringLiteral("idempotency lock unavailable; request was not processed"));
            flightLock=std::make_unique<QLockFile>(lockPath);
            flightLock->setStaleLockTime(0);
            if (!flightLock->tryLock(0)) return HttpResponse::json(503,QJsonObject{
                {QStringLiteral("error"),QStringLiteral("request lock unavailable or in use; reconcile before retry")},
                {QStringLiteral("retrySafe"),false}});
        }
        const auto priorResponse = [&]() -> std::optional<HttpResponse> {
            QString lookupError;
            const auto previous = m_db.apiIdempotency(idempotencyKey, &lookupError);
            if (!lookupError.isEmpty())
                return HttpResponse::error(503, QStringLiteral("idempotency lookup unavailable; request was not processed"));
            if (previous) {
                if ((previous->status == -1 ? !LogDatabase::reviewedApiRequestMatches(previous->requestBody,request.body)
                                             : previous->requestBody != request.body) ||
                    (previous->requestFormat && *previous->requestFormat != requestFormat) ||
                    (previous->requestApp && *previous->requestApp != requestApp))
                    return HttpResponse::error(409, QStringLiteral("idempotency key was used with a different request"));
                if (previous->status == 0)
                    return HttpResponse::json(503, QJsonObject{
                        {QStringLiteral("error"), QStringLiteral("previous request is unresolved; QSO may have been saved; reconcile before retry")},
                        {QStringLiteral("retrySafe"), false}});
                if (previous->status == -1)
                    return HttpResponse::json(409, QJsonObject{
                        {QStringLiteral("error"), QStringLiteral("request reviewed; original outcome remains unknown; do not retry blindly")},
                        {QStringLiteral("retrySafe"), false}});
                return HttpResponse{previous->status, previous->contentType, previous->responseBody};
            }
            return std::nullopt;
        };
        if (!idempotencyKey.isEmpty()) {
            if (const auto previous = priorResponse()) return *previous;
        }
        // ADIF nel corpo, o JSON {"adif": "..."}.
        QByteArray adifText = request.body;
        QJsonObject requestObject;
        if (request.headers.value("content-type").contains("json")) {
            requestObject = QJsonDocument::fromJson(request.body).object();
            adifText = requestObject.value(QStringLiteral("adif")).toString().toUtf8();
        }
        const AdifDocument doc = adif::parse(adifText);
        if (doc.records.isEmpty())
            return HttpResponse::error(400, QStringLiteral("no ADIF record in the body"));
        // A shared request can be staged only when every record carries its
        // own serial: allocating one from the network is an external effect.
        const bool localSerial = m_activation->active() && m_activation->session().serialEnabled && !m_activation->session().sharedSerial;
        const bool sharedSupplied = m_activation->active() && m_activation->session().serialEnabled && m_activation->session().sharedSerial &&
            std::all_of(doc.records.cbegin(),doc.records.cend(),[](const AdifRecord& r) { return !r.value(QStringLiteral("STX")).trimmed().isEmpty(); });
        if (sharedSupplied) {
            QSet<int> serials;
            for (const AdifRecord& record : doc.records) {
                bool valid=false; const int serial=record.value(QStringLiteral("STX")).trimmed().toInt(&valid);
                if (valid && serial>0 && serial<std::numeric_limits<int>::max()) {
                    if (serials.contains(serial)) return HttpResponse::error(400,QStringLiteral("duplicate contest serial in batch"));
                    serials.insert(serial);
                }
            }
        }
        QVariantMap durableGrant;
        const bool wantsDurable=requestObject.contains(QStringLiteral("serialGrant"));
        if (wantsDurable) {
            if (idempotencyKey.isEmpty() || !requestObject.value(QStringLiteral("serialGrant")).isObject() ||
                !m_activation->active() || !m_activation->session().serialEnabled || !m_activation->session().sharedSerial || !m_net)
                return HttpResponse::error(400,QStringLiteral("a keyed shared-serial session and selected durable grant are required"));
            const auto missing=std::count_if(doc.records.cbegin(),doc.records.cend(),[](const AdifRecord& r) { return r.value(QStringLiteral("STX")).trimmed().isEmpty(); });
            if (missing!=1) return HttpResponse::error(400,QStringLiteral("exactly one record must require the durable grant"));
            const QVariantMap selected=requestObject.value(QStringLiteral("serialGrant")).toObject().toVariantMap();
            QString grantError;
            durableGrant=m_net->durableSerialGrantForQsoChecked(&grantError);
            if (!grantError.isEmpty()) return HttpResponse::error(503,grantError);
            if (durableGrant.isEmpty()) return HttpResponse::error(409,QStringLiteral("selected durable grant is unavailable"));
            if (!durableGrant.value(QStringLiteral("bandEvent")).toString().isEmpty() && doc.records.size()!=1)
                return HttpResponse::error(400,QStringLiteral("band-scoped serial grants require a single QSO per request"));
            for (const QString& field : {QStringLiteral("scope"),QStringLiteral("requester"),QStringLiteral("requestId"),QStringLiteral("authority"),QStringLiteral("bandEvent")})
                if (selected.value(field).toString()!=durableGrant.value(field).toString()) return HttpResponse::error(409,QStringLiteral("selected durable grant changed"));
            bool serialOk=false; const int selectedSerial=selected.value(QStringLiteral("serial")).toString().toInt(&serialOk);
            if (!serialOk || selectedSerial<=0 || selectedSerial>=std::numeric_limits<int>::max() ||
                selectedSerial!=durableGrant.value(QStringLiteral("serial")).toInt()) return HttpResponse::error(409,QStringLiteral("selected durable grant changed or unavailable"));
            QSet<int> usedSerials{selectedSerial};
            for (const AdifRecord& record : doc.records) {
                const QString supplied=record.value(QStringLiteral("STX")).trimmed();
                if (supplied.isEmpty()) continue;
                bool valid=false;
                const int serial=supplied.toInt(&valid);
                if (valid && serial>0 && serial<std::numeric_limits<int>::max()) {
                    if (usedSerials.contains(serial)) return HttpResponse::error(400,QStringLiteral("duplicate contest serial in batch"));
                    usedSerials.insert(serial);
                }
            }
        }
        const bool sharedStaged=sharedSupplied || wantsDurable;
        const bool batchSerial=localSerial || sharedStaged;
        const bool atomic = !idempotencyKey.isEmpty() && (!m_activation->session().serialEnabled || batchSerial);
        const int originalSerial = batchSerial ? m_activation->session().nextSerial : 0;
        int nextSerial = originalSerial;
        const QString serialSession = batchSerial ? m_activation->session().sessionUuid : QString();
        const auto dispatchLogToken=m_db.sessionToken();
        if (atomic && !dispatchLogToken) return HttpResponse::error(503,QStringLiteral("log identity unavailable; request was not processed"));
        QSqlDatabase atomicDb = m_db.connection();
        if (atomic) {
            QSqlQuery begin(atomicDb);
            if (!begin.exec(QStringLiteral("BEGIN IMMEDIATE")))
                return HttpResponse::error(503, QStringLiteral("cannot begin idempotent transaction; request was not processed"));
        }
        QList<PendingIncomingQso> deferred;
        QByteArray owner;
        if (!idempotencyKey.isEmpty()) {
            owner = QUuid::createUuid().toString(QUuid::WithoutBraces).toUtf8();
            const ApiIdempotencyRecord pending{request.body,0,"application/json",owner,
                QDateTime::currentDateTimeUtc().toString(Qt::ISODate),requestFormat,requestApp};
            if (!m_db.claimApiIdempotency(idempotencyKey,pending)) {
                if (atomic && !atomicDb.rollback())
                    return HttpResponse::json(503, QJsonObject{{QStringLiteral("error"),QStringLiteral("transaction rollback failed; reconcile before retry")},{QStringLiteral("retrySafe"),false}});
                if (const auto previous = priorResponse()) return *previous;
                return HttpResponse::error(503, QStringLiteral("idempotency reservation unavailable; request was not processed"));
            }
        }
        QJsonArray results;
        int saved = 0;
        bool durableConsumed=false;
        for (AdifRecord record : doc.records) {
            adif::normalizeMode(record);
            if (atomic && batchSerial && (nextSerial<=0 || nextSerial==std::numeric_limits<int>::max())) {
                const bool rolledBack=atomicDb.rollback();
                return HttpResponse::json(503,QJsonObject{{QStringLiteral("error"),QStringLiteral("local serial unavailable; no QSO committed")},{QStringLiteral("retrySafe"),rolledBack}});
            }
            int serialForRecord=nextSerial;
            const bool useDurable=wantsDurable && record.value(QStringLiteral("STX")).trimmed().isEmpty();
            if (useDurable) serialForRecord=durableGrant.value(QStringLiteral("serial")).toInt();
            if (atomic && batchSerial && !record.value(QStringLiteral("STX")).trimmed().isEmpty()) {
                bool valid=false;
                serialForRecord=record.value(QStringLiteral("STX")).trimmed().toInt(&valid);
                if (!valid || serialForRecord<=0 || serialForRecord>=std::numeric_limits<int>::max()) {
                    results << QJsonObject{{QStringLiteral("status"),QStringLiteral("error")},{QStringLiteral("id"),0},
                                           {QStringLiteral("message"),QStringLiteral("invalid supplied contest serial")}};
                    continue;
                }
            }
            const InsertResult r = receiveIncomingQso(record, QStringLiteral("api"),
                app.isEmpty() ? QStringLiteral("API") : app.left(60), atomic ? &deferred : nullptr,
                atomic && batchSerial ? serialForRecord : 0, useDurable ? &durableGrant : nullptr);
            if (wantsDurable && r.status==InsertResult::Status::Error) {
                const bool rolledBack=atomicDb.rollback();
                return HttpResponse::json(503,QJsonObject{
                    {QStringLiteral("error"), rolledBack ? QStringLiteral("durable serial batch rolled back; request was not processed") : QStringLiteral("transaction rollback failed; reconcile before retry")},
                    {QStringLiteral("retrySafe"),rolledBack}});
            }
            if (useDurable && r.status==InsertResult::Status::Inserted) durableConsumed=true;
            if (atomic && batchSerial && r.status==InsertResult::Status::Inserted)
                nextSerial=sharedStaged ? qMax(nextSerial,serialForRecord)+1 : qMax(nextSerial,serialForRecord+1);
            const QString status = r.status == InsertResult::Status::Inserted    ? QStringLiteral("logged")
                                 : r.status == InsertResult::Status::Duplicate ? QStringLiteral("duplicate")
                                                                               : QStringLiteral("error");
            if (r.status == InsertResult::Status::Inserted)
                ++saved;
            results << QJsonObject{{QStringLiteral("status"), status}, {QStringLiteral("id"), r.id},
                                   {QStringLiteral("message"), r.message}};
        }
        const HttpResponse response = HttpResponse::json(saved > 0 ? 201 : 409,
                                                          QJsonObject{{QStringLiteral("results"), results}});
        if (atomic && batchSerial && nextSerial!=originalSerial &&
            !m_activation->stageLocalBatchSerial(originalSerial,nextSerial,serialSession,sharedStaged)) {
            const bool rolledBack=atomicDb.rollback();
            return HttpResponse::json(503,QJsonObject{{QStringLiteral("error"),QStringLiteral("local serial could not be staged; reconcile if rollback failed")},{QStringLiteral("retrySafe"),rolledBack}});
        }
        QList<qint64> postCommitIds;
        if (atomic) {
            for (const auto& item : deferred)
                if (item.result.status==InsertResult::Status::Inserted) postCommitIds.append(item.result.id);
            if (!postCommitIds.isEmpty() && !m_db.stageApiPostCommit(idempotencyKey,owner,postCommitIds)) {
                const bool rolledBack=atomicDb.rollback();
                return HttpResponse::json(503,QJsonObject{{QStringLiteral("error"),QStringLiteral("post-commit journal could not be staged; reconcile if rollback failed")},{QStringLiteral("retrySafe"),rolledBack}});
            }
        }
        if (!idempotencyKey.isEmpty() &&
            !m_db.finishApiIdempotency(idempotencyKey,owner,
                                     ApiIdempotencyRecord{request.body, response.status, response.contentType,
                                                          response.body, QDateTime::currentDateTimeUtc().toString(Qt::ISODate),
                                                          requestFormat, requestApp})) {
            if (atomic) {
                const bool rolledBack = atomicDb.rollback();
                return HttpResponse::json(503, QJsonObject{
                    {QStringLiteral("error"), rolledBack ? QStringLiteral("idempotent transaction rolled back; request was not processed") : QStringLiteral("transaction rollback failed; reconcile before retry")},
                    {QStringLiteral("retrySafe"), rolledBack}});
            }
            return HttpResponse::json(503, QJsonObject{
                {QStringLiteral("error"), QStringLiteral("idempotency response could not be saved; QSO may have been saved; reconcile before retry")},
                {QStringLiteral("results"), results},
                {QStringLiteral("retrySafe"), false}});
        }
        if (atomic) {
            if (!atomicDb.commit()) {
                atomicDb.rollback();
                return HttpResponse::json(503,QJsonObject{{QStringLiteral("error"),QStringLiteral("commit failed; reconcile before retry")},{QStringLiteral("retrySafe"),false}});
            }
            if (batchSerial && nextSerial!=originalSerial &&
                !m_activation->adoptCommittedLocalBatchSerial(originalSerial,nextSerial,serialSession,sharedStaged))
                qWarning("Committed API serial session changed; reloaded persisted activation");
            if (durableConsumed && m_net) m_net->durableSerialQsoSaved();
            for (const auto& item : deferred)
                finalizeIncomingQso(item.input,item.enriched,item.source,item.sourceApp,item.result,batchSerial);
            if (!postCommitIds.isEmpty() && m_db.matchesSessionToken(*dispatchLogToken) &&
                !m_db.clearApiPostCommit(idempotencyKey,owner))
                qWarning("API post-commit dispatch remains pending review");
        }
        return response;
    }

    return HttpResponse::error(404, QStringLiteral("unknown path: see /api/v1/capabilities, /status, /worked, /qsos, /qso"));
}

// ── Il VFO della barra in alto ────────────────────────────────────────────────
//
// Chi opera gira la manopola: qui la manopola e' la rotellina sopra le cifre, e
// la cifra che cambia e' quella sotto il puntatore. Quello che si decide qui
// va alla radio (via Hamlib) e a Decodium (via DecoLink), cosi' i due restano
// d'accordo invece di raccontarsi due frequenze diverse.

void DecoLogController::tuneTo(double mhz, const QString& mode)
{
    if (mhz <= 0 && mode.isEmpty())
        return;
    ++m_radioRouteRequest;
    if (m_cluster && mhz > 0 && m_cluster->routeBandChange(mhz, mode) >= 0)
        return;
    const double khz = mhz * 1000.0;
    // SO2R: la sintonia va alla radio che ha il fuoco.
    if (m_so2r && m_so2r->radio2HasFocus() && m_so2r->radio2Connected()) {
        if (mhz > 0)
            m_so2r->radio2()->setFrequency(static_cast<qint64>(std::llround(mhz * 1e6)));
        if (!mode.isEmpty())
            m_so2r->radio2()->setMode(modes::catFor(mode, mhz));
        return;
    }
    auto* rig = qobject_cast<RigController*>(m_rig);
    const bool toRadio = rig && rig->connected();
    // A Decodium si manda solo quando c'e' una frequenza: un "vai" senza dire
    // dove non vuol dire niente.
    const bool toDecodium = m_decoLink.clientCount() > 0 && mhz > 0;

    if (!toRadio && !toDecodium) {
        addActivity(QStringLiteral("RIG"),
                    tr("Nowhere to send the frequency: the radio is not connected and "
                       "Decodium is not there either."),
                    QStringLiteral("warning"));
        return;
    }

    if (toRadio) {
        // Il modo si tocca solo se e' stato chiesto: girando la rotellina si
        // cambia la frequenza, non il modo.
        rig->tuneTo(mhz > 0 ? static_cast<qint64>(std::llround(mhz * 1e6)) : 0,
                    mode.isEmpty() ? QString() : modes::catFor(mode, mhz));
    }

    if (toDecodium) {
        // Per i modi digitali Decodium vuole la frequenza del VFO e il tono
        // nell'audio: se quella scritta cade in una sotto-banda conosciuta, si
        // separano le due cose come fa il cluster.
        const auto tuning = spots::tuningFor(khz, mode);
        m_decoLink.broadcast(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("tune")},
            {QStringLiteral("freqKhz"), khz},
            {QStringLiteral("dialKhz"), tuning.dialKhz},
            {QStringLiteral("audioHz"), tuning.audioHz},
            {QStringLiteral("mode"), mode},
        });
    }

    const QString where = toRadio && toDecodium ? tr("radio and Decodium")
                        : toRadio               ? tr("radio")
                                                : QStringLiteral("Decodium");
    if (mhz > 0) {
        addActivity(QStringLiteral("RIG"),
                    tr("Tuned to %1 MHz %2 (%3)")
                        .arg(QString::number(mhz, 'f', 6), mode.isEmpty() ? QStringLiteral("—") : mode, where));
    } else {
        addActivity(QStringLiteral("RIG"), tr("Mode %1 (%2)").arg(mode, where));
    }
}

QVariantList DecoLogController::operatingModes() const
{
    QVariantList out;
    for (const auto& e : modes::all()) {
        out.append(QVariantMap{{QStringLiteral("name"), e.name},
                               {QStringLiteral("cat"), e.cat},
                               {QStringLiteral("group"), e.group}});
    }
    return out;
}

// ── QSO a mano ────────────────────────────────────────────────────────────────

QVariantMap DecoLogController::utcNow() const
{
    const QDateTime now = QDateTime::currentDateTimeUtc();
    return {{QStringLiteral("date"), now.toString(QStringLiteral("yyyy-MM-dd"))},
            {QStringLiteral("time"), now.toString(QStringLiteral("HH:mm"))}};
}

QString DecoLogController::showDate(const QString& isoOrAdif) const
{
    return dates::show(isoOrAdif);
}

QString DecoLogController::readDate(const QString& text) const
{
    return dates::read(text);
}

QString DecoLogController::dateHint() const
{
    if (!dates::dayFirst())
        return tr("yyyy-mm-dd");
    //: How a date is typed, day first; the separator is replaced by the language's own.
    return tr("dd/mm/yyyy").replace(QLatin1Char('/'), dates::format().mid(2, 1));
}

QStringList DecoLogController::newQsoVisibleFields() const
{
    QSettings settings;
    const QString key = QStringLiteral("ui/newQso/visibleFields");
    QStringList fields = settings.contains(key) ? settings.value(key).toStringList()
                                                : newqso::defaultVisibleFields();
    bool legacyIota = false;
    newqso::decodeCustomFields(settings.value(QStringLiteral("ui/newQso/customFields")).toString(), &legacyIota);
    if (legacyIota)
        fields.append(QStringLiteral("IOTA"));
    return newqso::normalizeVisibleFields(fields);
}

QVariantList DecoLogController::newQsoCustomFields() const
{
    return newqso::decodeCustomFields(
        QSettings().value(QStringLiteral("ui/newQso/customFields")).toString());
}

bool DecoLogController::enterToLogQso() const
{
    return QSettings().value(QStringLiteral("ui/newQso/enterToLogQso"), false).toBool();
}

QVariantList DecoLogController::newQsoFieldOptions() const
{
    const QStringList defaults = newqso::defaultVisibleFields();
    auto option = [&defaults](const QString& key, const QString& label) {
        return QVariantMap{{QStringLiteral("key"), key}, {QStringLiteral("label"), label},
                           {QStringLiteral("defaultVisible"), defaults.contains(key)}};
    };
    return {
        option(QStringLiteral("GRIDSQUARE"), tr("Grid locator")),
        option(QStringLiteral("NAME"), tr("Operator name")),
        option(QStringLiteral("QTH"), tr("QTH")),
        option(QStringLiteral("STATE"), tr("State / province")),
        option(QStringLiteral("IOTA"), QStringLiteral("Islands on the Air")),
        option(QStringLiteral("TX_PWR"), tr("TX power")),
        option(QStringLiteral("PROP_MODE"), tr("Propagation mode")),
        option(QStringLiteral("SAT_NAME"), tr("Satellite")),
        option(QStringLiteral("SAT_MODE"), tr("Satellite mode")),
        option(QStringLiteral("COMMENT"), tr("Comment")),
    };
}

QString DecoLogController::saveNewQsoPanelSettings(const QStringList& visibleFields,
                                                   const QVariantList& customFields)
{
    return saveNewQsoPanelSettings(visibleFields, customFields, enterToLogQso());
}

QString DecoLogController::saveNewQsoPanelSettingsGuarded(const QStringList& visibleFields,
    const QVariantList& customFields, bool enterToLog, const QVariantList& originalCustomFields)
{
    return saveNewQsoPanelSettingsLocked(visibleFields,customFields,enterToLog,originalCustomFields);
}

QVariantMap DecoLogController::customFieldSettingsForRepair() const
{
    QSettings settings; settings.sync();
    if (settings.status()!=QSettings::NoError) return {{QStringLiteral("available"),false}};
    const QString raw=settings.value(QStringLiteral("ui/newQso/customFields")).toString();
    bool valid=false; newqso::decodeCustomFields(raw,nullptr,&valid);
    return {{QStringLiteral("available"),true},{QStringLiteral("valid"),valid},{QStringLiteral("raw"),raw}};
}

QVariantList DecoLogController::customFieldSettingsRecovery() const
{
    return customFieldSettingsRecoveryPage(0).value(QStringLiteral("rows")).toList();
}

QVariantMap DecoLogController::customFieldSettingsRecoveryPage(int offset) const
{
    QSettings settings; settings.sync();
    if (settings.status()!=QSettings::NoError || offset<0) return {{QStringLiteral("ok"),false}};
    settings.beginGroup(QStringLiteral("ui/newQso/customFieldsRecovery"));
    const QStringList keys=settings.childKeys(); QVariantList rows;
    for (int i=offset; i<keys.size(); ++i) {
        if (rows.size()>=100) break;
        const QString& key=keys.at(i);
        const QString raw=settings.value(key).toString();
        qsizetype end=qMin(qsizetype(65536),raw.size());
        if (end<raw.size() && raw.at(end-1).isHighSurrogate() && raw.at(end).isLowSurrogate()) --end;
        rows.append(QVariantMap{{QStringLiteral("id"),key},{QStringLiteral("text"),raw.left(end)},
                                {QStringLiteral("truncated"),raw.size()>65536}});
    }
    return {{QStringLiteral("ok"),true},{QStringLiteral("rows"),rows},{QStringLiteral("offset"),offset},
            {QStringLiteral("total"),keys.size()},{QStringLiteral("hasMore"),offset+rows.size()<keys.size()}};
}

QVariantMap DecoLogController::customFieldSettingsRecoveryChunk(const QString& id, int offset) const
{
    QSettings settings; settings.sync();
    if (settings.status()!=QSettings::NoError || offset<0) return {{QStringLiteral("ok"),false}};
    settings.beginGroup(QStringLiteral("ui/newQso/customFieldsRecovery"));
    if (!settings.childKeys().contains(id)) return {{QStringLiteral("ok"),false}};
    const QString raw=settings.value(id).toString();
    if (offset>raw.size() || (offset>0 && offset<raw.size() && raw.at(offset).isLowSurrogate() && raw.at(offset-1).isHighSurrogate()))
        return {{QStringLiteral("ok"),false}};
    qsizetype end=qMin(qsizetype(offset)+65536,raw.size());
    if (end<raw.size() && end>offset && raw.at(end-1).isHighSurrogate() && raw.at(end).isLowSurrogate()) --end;
    return {{QStringLiteral("ok"),true},{QStringLiteral("text"),raw.mid(offset,end-offset)},
            {QStringLiteral("offset"),offset},{QStringLiteral("nextOffset"),end},{QStringLiteral("total"),raw.size()},
            {QStringLiteral("hasMore"),end<raw.size()}};
}

QString DecoLogController::repairCustomFieldSettings(const QString& original, const QString& replacement)
{
    bool replacementValid=false;
    const auto fields=newqso::decodeCustomFields(replacement,nullptr,&replacementValid);
    if (!replacementValid || replacement.trimmed().isEmpty()) return tr("Enter valid custom field definitions as a JSON array.");
    QSettings settings;
    if (!QDir().mkpath(QFileInfo(settings.fileName()).absolutePath())) return tr("The New QSO field settings could not be saved.");
    QLockFile lock(settings.fileName()+QStringLiteral(".newqso-fields.lock"));
    if (!lock.tryLock(0)) return tr("The New QSO field settings could not be saved.");
    settings.sync(); if (settings.status()!=QSettings::NoError) return tr("The New QSO field settings could not be saved.");
    const QString current=settings.value(QStringLiteral("ui/newQso/customFields")).toString();
    bool currentValid=false; newqso::decodeCustomFields(current,nullptr,&currentValid);
    if (current!=original || currentValid) return tr("Custom field settings changed; reopen and review before saving.");
    const auto digest=QCryptographicHash::hash(current.toUtf8(),QCryptographicHash::Sha256).toHex();
    const QString backup=QStringLiteral("ui/newQso/customFieldsRecovery/")+QString::fromLatin1(digest);
    settings.setValue(backup,current);
    settings.setValue(QStringLiteral("ui/newQso/customFields"),newqso::encodeCustomFields(fields));
    settings.sync(); if (settings.status()!=QSettings::NoError) return tr("The New QSO field settings could not be saved.");
    emit newQsoSettingsChanged(); return {};
}

QString DecoLogController::saveNewQsoPanelSettings(const QStringList& visibleFields,
                                                   const QVariantList& customFields, bool enterToLog)
{
    return saveNewQsoPanelSettingsLocked(visibleFields,customFields,enterToLog,std::nullopt);
}

QString DecoLogController::saveNewQsoPanelSettingsLocked(const QStringList& visibleFields,
    const QVariantList& customFields, bool enterToLog, const std::optional<QVariantList>& originalCustomFields)
{
    const newqso::CustomFieldsResult checked = newqso::validateCustomFields(customFields);
    if (!checked.ok()) {
        switch (checked.error) {
        case newqso::CustomFieldError::InvalidName:
            return tr("Invalid ADIF field name: %1. Use 1–32 letters, digits or underscores, starting with a letter.")
                .arg(checked.field.isEmpty() ? tr("(empty)") : checked.field);
        case newqso::CustomFieldError::Duplicate:
            return tr("The ADIF field %1 is listed more than once.").arg(checked.field);
        case newqso::CustomFieldError::StandardField:
            return tr("%1 is already available as a standard field. Enable it above instead.").arg(checked.field);
        case newqso::CustomFieldError::ProtectedField:
            return tr("%1 is managed by DecoDXLog and cannot be replaced by a custom field.").arg(checked.field);
        case newqso::CustomFieldError::TooMany:
            return tr("You can add at most %1 custom ADIF fields.").arg(newqso::kMaxCustomFields);
        case newqso::CustomFieldError::InvalidType:
            return tr("Invalid type for custom field %1.").arg(checked.field);
        case newqso::CustomFieldError::InvalidChoices:
            return tr("Provide unique, non-empty allowed values for %1.").arg(checked.field);
        case newqso::CustomFieldError::InvalidUnit:
            return tr("The unit for %1 is too long.").arg(checked.field);
        case newqso::CustomFieldError::InvalidCondition:
            return tr("The condition for %1 must refer to a different configured custom field and have a value.").arg(checked.field);
        case newqso::CustomFieldError::InvalidFormula:
            return tr("The formula for %1 is invalid, has an invalid dependency or forms a cycle.").arg(checked.field);
        case newqso::CustomFieldError::None:
            break;
        }
    }

    QSettings settings;
    if (!QDir().mkpath(QFileInfo(settings.fileName()).absolutePath()))
        return tr("The New QSO field settings could not be saved.");
    QLockFile lock(settings.fileName()+QStringLiteral(".newqso-fields.lock"));
    if (!lock.tryLock(0)) return tr("The New QSO field settings could not be saved.");
    settings.sync();
    if (settings.status()!=QSettings::NoError) return tr("The New QSO field settings could not be saved.");
    bool existingValid=false;
    const auto existing=newqso::decodeCustomFields(settings.value(QStringLiteral("ui/newQso/customFields")).toString(),nullptr,&existingValid);
    if (!existingValid) return tr("Saved custom field settings are invalid; repair them before saving.");
    if (originalCustomFields && existing!=*originalCustomFields)
        return tr("Custom field settings changed; reopen and review before saving.");
    settings.setValue(QStringLiteral("ui/newQso/visibleFields"),
                      newqso::normalizeVisibleFields(visibleFields));
    settings.setValue(QStringLiteral("ui/newQso/customFields"),
                      newqso::encodeCustomFields(checked.fields));
    settings.setValue(QStringLiteral("ui/newQso/enterToLogQso"), enterToLog);
    settings.sync();
    if (settings.status() != QSettings::NoError)
        return tr("The New QSO field settings could not be saved.");
    emit newQsoSettingsChanged();
    return {};
}

void DecoLogController::resetNewQsoPanelSettings()
{
    QSettings settings;
    if (!QDir().mkpath(QFileInfo(settings.fileName()).absolutePath())) return;
    QLockFile lock(settings.fileName()+QStringLiteral(".newqso-fields.lock"));
    if (!lock.tryLock(0)) return;
    settings.sync();
    if (settings.status()!=QSettings::NoError) return;
    settings.remove(QStringLiteral("ui/newQso/visibleFields"));
    settings.remove(QStringLiteral("ui/newQso/customFields"));
    settings.remove(QStringLiteral("ui/newQso/enterToLogQso"));
    settings.sync();
    emit newQsoSettingsChanged();
}

QString DecoLogController::logManualQso(const QVariantMap& fields)
{
    auto text = [&fields](const char* key) { return fields.value(QLatin1String(key)).toString().trimmed(); };
    const bool historical = fields.value(QStringLiteral("historical_entry")).toBool();
    const bool experimentalSerial = fields.value(QStringLiteral("experimental_serial")).toBool();
    QVariantMap serialGrant;
    if (experimentalSerial) {
        if (historical || !m_activation->active() || m_activation->session().kind != core::Activation::Kind::Contest ||
            !m_activation->session().serialEnabled)
            return tr("Open a serial-enabled contest session to use an experimental grant.");
        if (!m_net || (serialGrant=m_net->durableSerialGrantForQso()).isEmpty())
            return tr("No matching experimental serial grant is available; request one first.");
        const QVariantMap selected=fields.value(QStringLiteral("experimental_serial_grant")).toMap();
        for (const QString& key : {QStringLiteral("scope"),QStringLiteral("requester"),QStringLiteral("requestId"),QStringLiteral("authority"),QStringLiteral("bandEvent")})
            if (selected.value(key).toString()!=serialGrant.value(key).toString())
                return tr("The selected serial grant changed; review it before logging.");
        if (selected.value(QStringLiteral("serial")).toInt()!=serialGrant.value(QStringLiteral("serial")).toInt())
            return tr("The selected serial grant changed; review it before logging.");
    }

    AdifRecord r;
    r.set(QStringLiteral("CALL"), text("call").toUpper());
    const QDate date = QDate::fromString(dates::read(text("date")), QStringLiteral("yyyy-MM-dd"));
    if (!date.isValid())
        return tr("Enter a valid UTC date");
    QTime time = QTime::fromString(text("time"), QStringLiteral("HH:mm"));
    if (!time.isValid())
        time = QTime::fromString(text("time"), QStringLiteral("HH:mm:ss"));
    if (!time.isValid())
        time = QTime::fromString(text("time"), QStringLiteral("HHmm"));
    if (historical && !time.isValid())
        return tr("Enter an explicit valid historical UTC time");
    if (date.isValid())
        r.set(QStringLiteral("QSO_DATE"), date.toString(QStringLiteral("yyyyMMdd")));
    if (time.isValid())
        r.set(QStringLiteral("TIME_ON"), time.toString(QStringLiteral("HHmmss")));

    QString freq = text("freq");
    freq.replace(QLatin1Char(','), QLatin1Char('.'));
    // In split la frequenza del QSO e' quella di trasmissione, e quella di
    // ricezione va in FREQ_RX: se la frequenza e' quella che la radio sta
    // ascoltando, la trasmissione la sa la radio.
    QString freqRx = text("freq_rx");
    freqRx.replace(QLatin1Char(','), QLatin1Char('.'));
    bool inferredSplitTx = false;
    if (!freqRx.isEmpty()) {
        bool valid = false;
        const double mhz = freqRx.toDouble(&valid);
        if (!valid || !std::isfinite(mhz) || mhz <= 0)
            return tr("Enter a valid receive frequency in MHz");
    }
    if (auto* rig = qobject_cast<RigController*>(m_rig); !historical && rig && rig->connected() && rig->split()
        && rig->txFrequencyHz() > 0 && freqRx.isEmpty()) {
        const double typed = freq.toDouble();
        const double rx = rig->frequencyHz() / 1e6;
        if (freq.isEmpty() || qAbs(typed - rx) < 0.001) {
            freqRx = QString::number(rx, 'f', 6);
            freq = QString::number(rig->txFrequencyHz() / 1e6, 'f', 6);
            inferredSplitTx = true;
        }
    }
    r.set(QStringLiteral("FREQ"), freq);
    if (!freqRx.isEmpty() && freqRx != freq) {
        r.set(QStringLiteral("FREQ_RX"), freqRx);
        r.set(QStringLiteral("BAND_RX"), bandForFrequency(freqRx));
    }
    const QString derivedBand = bandForFrequency(freq);
    if (text("prop_mode").compare(QLatin1String("SAT"),Qt::CaseInsensitive)==0) {
        if (!freq.isEmpty()) {
            bool valid=false; const double mhz=freq.toDouble(&valid);
            if (!valid || !std::isfinite(mhz) || mhz<=0 || mhz>1000000)
                return tr("Enter a valid satellite transmit frequency in MHz.");
        }
        if (!freqRx.isEmpty() && freqRx.toDouble()>1000000)
            return tr("Enter a valid satellite receive frequency in MHz.");
        const QString selectedBand=text("band").trimmed();
        if (!inferredSplitTx && !derivedBand.isEmpty() && !selectedBand.isEmpty() && selectedBand.compare(derivedBand,Qt::CaseInsensitive)!=0)
            return tr("The satellite transmit frequency does not match the selected band.");
    }
    r.set(QStringLiteral("BAND"), (text("band").isEmpty() || (inferredSplitTx && !derivedBand.isEmpty()))
                                      ? derivedBand : text("band"));
    r.set(QStringLiteral("MODE"), text("mode").toUpper());
    r.set(QStringLiteral("SUBMODE"), text("submode").toUpper());
    r.set(QStringLiteral("RST_SENT"), text("rst_sent"));
    r.set(QStringLiteral("RST_RCVD"), text("rst_rcvd"));
    r.set(QStringLiteral("NAME"), text("name"));
    r.set(QStringLiteral("QTH"), text("qth"));
    r.set(QStringLiteral("GRIDSQUARE"), text("gridsquare").toUpper());
    const QString explicitMyGrid = text("my_gridsquare").toUpper();
    if (!explicitMyGrid.isEmpty()) {
        if (explicitMyGrid.size() < 4 || !maidenhead::toLatLon(explicitMyGrid))
            return tr("Enter a valid station locator");
        r.set(QStringLiteral("MY_GRIDSQUARE"), explicitMyGrid);
    }
    r.set(QStringLiteral("TX_PWR"), text("tx_pwr"));
    r.set(QStringLiteral("POTA_REF"), text("pota_ref").toUpper());
    r.set(QStringLiteral("SOTA_REF"), text("sota_ref").toUpper());
    r.set(QStringLiteral("IOTA"), text("iota").toUpper());
    r.set(QStringLiteral("WWFF_REF"), text("wwff_ref").toUpper());
    // Il castello si scrive come viene — "na 015", "NA-015" — e si mette a
    // posto qui: il regolamento lo vuole attaccato, "NA015".
    const QString castle = text("dci").toUpper().remove(QLatin1Char(' ')).remove(QLatin1Char('-'));
    if (!castle.isEmpty()) {
        r.set(QStringLiteral("SIG"), QStringLiteral("DCI"));
        r.set(QStringLiteral("SIG_INFO"), castle);
    }
    r.set(QStringLiteral("PROP_MODE"), text("prop_mode").toUpper());
    r.set(QStringLiteral("SAT_NAME"), text("sat_name").toUpper());
    r.set(QStringLiteral("SAT_MODE"), text("sat_mode").toUpper());
    const QString trackerAt=text("tracker_snapshot_utc");
    static const QRegularExpression explicitZone(QStringLiteral("(?:Z|[+-]\\d{2}:\\d{2})$"),QRegularExpression::CaseInsensitiveOption);
    const QDateTime trackerTime=QDateTime::fromString(trackerAt,Qt::ISODateWithMs);
    if (text("prop_mode").compare(QStringLiteral("SAT"),Qt::CaseInsensitive)==0 &&
        explicitZone.match(trackerAt).hasMatch() && trackerTime.isValid())
        r.set(QStringLiteral("APP_DECOLOG_TRACKER_SNAPSHOT_UTC"),trackerTime.toUTC().toString(Qt::ISODateWithMs));
    r.set(QStringLiteral("COMMENT"), text("comment"));
    // Quello che dice il callbook e che prima si poteva scrivere solo dopo:
    // nazione, citta', zone, stato e contea entrano subito nel QSO.
    r.set(QStringLiteral("COUNTRY"), text("country"));
    r.set(QStringLiteral("ADDRESS"), text("address"));
    r.set(QStringLiteral("STATE"), text("state").toUpper());
    r.set(QStringLiteral("CNTY"), text("cnty"));
    r.set(QStringLiteral("CONT"), text("cont").toUpper());
    if (!text("cqz").isEmpty())
        r.set(QStringLiteral("CQZ"), text("cqz"));
    if (!text("ituz").isEmpty())
        r.set(QStringLiteral("ITUZ"), text("ituz"));
    if (!text("dxcc").isEmpty())
        r.set(QStringLiteral("DXCC"), text("dxcc"));
    r.set(QStringLiteral("EMAIL"), text("email"));
    r.set(QStringLiteral("QSL_VIA"), text("qsl_via").toUpper());
    r.set(QStringLiteral("APP_DECOLOG_TAGS"), text("tags"));
    // Campi aggiunti dall'operatore nel pannello compatto. I campi fondamentali
    // e quelli standard del pannello non si possono mascherare con una seconda
    // casella dallo stesso nome; i veri campi extra finiscono in adif_extra e
    // tornano nell'export ADIF senza perdere nulla.
    QVariantMap customFields = fields.value(QStringLiteral("custom_fields")).toMap();
    const QStringList standardPanelFields = newqso::standardFields();
    std::unique_ptr<QLockFile> customDefinitionLock;
    if (fields.contains(QStringLiteral("custom_definitions_snapshot")) || !customFields.isEmpty()) {
        QSettings settings;
        if (!QDir().mkpath(QFileInfo(settings.fileName()).absolutePath())) return tr("Cannot read custom field settings; the QSO was not saved.");
        customDefinitionLock=std::make_unique<QLockFile>(settings.fileName()+QStringLiteral(".newqso-fields.lock"));
        if (!customDefinitionLock->tryLock(0)) return tr("Custom field settings are being edited. Retry saving the QSO shortly.");
        settings.sync();
        if (settings.status()!=QSettings::NoError) return tr("Cannot read custom field settings; the QSO was not saved.");
    }
    const QVariantList definitions=newQsoCustomFields();
    if (fields.contains(QStringLiteral("custom_definitions_snapshot"))) {
        const auto captured=fields.value(QStringLiteral("custom_definitions_snapshot")).toList();
        if (QJsonDocument::fromVariant(captured).toJson(QJsonDocument::Compact) !=
            QJsonDocument::fromVariant(definitions).toJson(QJsonDocument::Compact))
            return tr("Custom field settings changed while this draft was open. Refresh the fields and review their values before saving.");
    }
    const auto derived=newqso::computeDerivedValues(definitions,customFields,QLocale());
    if (!derived.error.isEmpty()) return derived.error;
    QVariantMap normalizedCustom;
    for (auto it=customFields.cbegin();it!=customFields.cend();++it) normalizedCustom.insert(newqso::normalizeAdifName(it.key()),it.value());
    for (auto it=derived.values.cbegin();it!=derived.values.cend();++it) normalizedCustom.insert(it.key(),it.value());
    customFields=normalizedCustom;
    const QString customError=newqso::validateCustomValues(definitions,customFields,QLocale());
    if (!customError.isEmpty()) return customError;
    for (auto it = customFields.cbegin(); it != customFields.cend(); ++it) {
        const QString name = newqso::normalizeAdifName(it.key());
        if (!newqso::isValidAdifName(name))
            return tr("Invalid custom ADIF field: %1").arg(it.key());
        if (newqso::isProtectedAdifField(name))
            return tr("The ADIF field %1 is managed by DecoDXLog.").arg(name);
        if (standardPanelFields.contains(name))
            return tr("Use the standard %1 field instead of a custom field.").arg(name);
        r.set(name, it.value().toString().trimmed());
    }
    if (!derived.values.isEmpty()) {
        const QString traceField=QStringLiteral("APP_DECOLOG_DERIVED_V1");
        if (customFields.contains(traceField)) return tr("%1 conflicts with derived-field provenance; remove that custom value before logging.").arg(traceField);
        const QString trace=newqso::makeDerivedTrace(definitions,customFields,derived.values,QLocale());
        if (trace.isEmpty()) return tr("Cannot record derived-field provenance");
        r.set(traceField,trace);
    }
    if (historical)
        r.set(QStringLiteral("APP_DECOLOG_ENTRY_CONTEXT"), QStringLiteral("HISTORICAL"));
    // Contest: il numero ricevuto, come lo vuole ADIF.
    if (!text("srx").isEmpty()) {
        r.set(QStringLiteral("SRX"), text("srx"));
        r.set(QStringLiteral("SRX_STRING"), text("srx"));
    }
    const QString activeContest=m_activation->session().contestId.trimmed().toUpper();
    if (!historical && m_activation->active() && (activeContest==QLatin1String("CQ-WW-RTTY") || activeContest==QLatin1String("CQ-WPX-CW") || activeContest==QLatin1String("CQ-WPX-SSB") || activeContest==QLatin1String("CQ-WPX-RTTY"))) {
        const QString received=text("rtty_received_exchange").simplified().toUpper();
        const QString transmitter=text("rtty_transmitter");
        if (activeContest==QLatin1String("CQ-WW-RTTY") && !received.isEmpty()) r.set(QStringLiteral("SRX_STRING"),received);
        if (!transmitter.isEmpty()) {
            if (transmitter != QLatin1String("0") && transmitter != QLatin1String("1")) return tr("Contest transmitter must be 0 or 1.");
            r.set(QStringLiteral("APP_DECOLOG_CONTEST_TX_ID"),transmitter);
        }
    }

    qint64 profileId = m_profiles ? m_profiles->activeProfileId() : 0;
    const qint64 requestedProfileId = fields.value(QStringLiteral("station_profile_id")).toLongLong();
    if (requestedProfileId > 0) {
        const auto requested = m_db.stationProfile(requestedProfileId);
        if (!requested || requested->deleted)
            return tr("The selected station profile is not available.");
        profileId = requestedProfileId;
    }
    if (!historical && m_activation->active() && m_activation->session().stationProfileId > 0)
        profileId = m_activation->session().stationProfileId;
    if (historical && !fields.value(QStringLiteral("historical_use_profile")).toBool())
        profileId = 0;
    const qint64 radioSessionId = fields.value(QStringLiteral("radio_net_session_id")).toLongLong();
    const qint64 radioMemberId = fields.value(QStringLiteral("radio_net_member_id")).toLongLong();
    if (historical && (radioSessionId || radioMemberId))
        return tr("Historical entry cannot be assigned to a current radio net session.");
    if (radioSessionId || radioMemberId) {
        const auto expectedContext=fields.value(QStringLiteral("radio_net_log_context")).toMap();
        const auto currentContext=radioNetDraftContext();
        const QString expectedUuid=fields.value(QStringLiteral("radio_net_session_uuid")).toString();
        if (expectedContext.isEmpty() || currentContext.isEmpty() || expectedContext!=currentContext || expectedUuid.isEmpty())
            return tr("The radio net draft's log or session changed; reopen the draft.");
        QSqlQuery radio(m_db.connection());
        radio.prepare(QStringLiteral("SELECT s.uuid,m.call,s.station_profile_id FROM radio_net_session s "
                                     "JOIN radio_net_member m ON m.session_id=s.id "
                                     "WHERE s.id=? AND m.id=? AND s.ended_at IS NULL"));
        radio.addBindValue(radioSessionId);
        radio.addBindValue(radioMemberId);
        if (!radio.exec() || !radio.next() || radio.value(0).toString()!=expectedUuid ||
            radio.value(1).toString().compare(r.value(QStringLiteral("CALL")), Qt::CaseInsensitive) != 0)
            return tr("The radio net session or participant no longer matches this QSO.");
        const qint64 radioProfileId = radio.value(2).toLongLong();
        if (radioProfileId > 0 && radioProfileId != profileId)
            return tr("The radio net session uses a different station profile.");
        r.set(QStringLiteral("APP_DECOLOG_RADIO_NET_SESSION"), radio.value(0).toString());
        r.set(QStringLiteral("APP_DECOLOG_RADIO_NET_CALL"), radio.value(1).toString());
    }
    QVariantMap roverSession;
    std::optional<RoverInsertGuard> roverGuard;
    if (!historical && m_rover && explicitMyGrid.isEmpty()) {
        QString roverReadError;
        if (!m_rover->readSession(&roverSession,&roverReadError)) return tr("Cannot read rover session: %1").arg(roverReadError);
        roverGuard=RoverInsertGuard{roverSession.value(QStringLiteral("id")).toLongLong(),
                                    roverSession.value(QStringLiteral("uuid")).toString(),{}};
    }
    if (!roverSession.isEmpty()) {
        if (m_activation->active())
            return tr("Enter the station locator explicitly when rover and activation are both active.");
        const qint64 roverProfile = roverSession.value(QStringLiteral("profileId")).toLongLong();
        if (roverProfile != profileId)
            return tr("The rover session uses a different station profile; enter the locator explicitly.");
        QString roverError;
        const QString roverGrid = m_rover->gridAt(QDateTime(date, time, QTimeZone::UTC), &roverError);
        if (!roverError.isEmpty() || roverGrid.isEmpty())
            return roverError.isEmpty() ? tr("The rover locator is unavailable") : roverError;
        r.set(QStringLiteral("MY_GRIDSQUARE"), roverGrid);
        roverGuard->grid=roverGrid;
    }
    if (fields.value(QStringLiteral("force_dxcc")).toBool()) {
        for (const auto& zone : {qMakePair(QStringLiteral("cqz"), 40), qMakePair(QStringLiteral("ituz"), 90)}) {
            const QString value = text(zone.first.toUtf8().constData());
            bool valid = false;
            const int number = value.toInt(&valid);
            if (!value.isEmpty() && (!valid || number < 1 || number > zone.second))
                return tr("Enter a valid %1 zone (1–%2), or leave it empty.").arg(zone.first.toUpper()).arg(zone.second);
        }
    }
    if (!historical) {
        if (!fields.value(QStringLiteral("force_dxcc")).toBool())
            applyEntity(r);
        // Explicit QSO/rover fields remain first; the activation supplies its
        // site before the station profile fills any remaining blanks.
        if (!m_activation->applyTo(r, experimentalSerial ? serialGrant.value(QStringLiteral("serial")).toInt() : 0))
            return tr("Contest serial unavailable or exhausted; QSO not saved.");
    }
    applyProfile(r, profileId);
    // A mano non si rifiuta nessun QSO per doppione: chi scrive sa cosa ha gia' nel log, e
    // ripassare la stessa stazione (in un'attivazione, o un'altra volta) e' normale.
    // Il controllo dei doppioni resta per Decodium e per i QSO che arrivano via UDP.
    const InsertResult res = experimentalSerial
        ? m_db.insertQsoWithContestSerial(r, QStringLiteral("manual"), serialGrant.value(QStringLiteral("scope")).toString(),
            serialGrant.value(QStringLiteral("requester")).toString(), serialGrant.value(QStringLiteral("requestId")).toString(),
            serialGrant.value(QStringLiteral("authority")).toString(), QStringLiteral("DecoDXLog ") + version(), true, profileId, false, radioSessionId, radioMemberId,roverGuard,serialGrant.value(QStringLiteral("bandEvent")).toString())
        : (!historical && m_activation->active() && m_activation->session().serialEnabled && m_activation->session().sharedSerial && !m_activation->session().sessionUuid.isEmpty())
        ? m_db.insertManualQsoWithSessionSerial(r,QStringLiteral("DecoDXLog ")+version(),profileId,radioSessionId,radioMemberId,roverGuard)
        : m_db.insertQso(r, QStringLiteral("manual"), QStringLiteral("DecoDXLog ") + version(), true, profileId, false, radioSessionId, radioMemberId,roverGuard);
    customDefinitionLock.reset();
    switch (res.status) {
    case InsertResult::Status::Inserted: {
        if (experimentalSerial) m_net->durableSerialQsoSaved();
        decolog::StartupSpan t1("logManual: model insert");
        m_model->insertQso(res.id);
        if (!historical) {
            broadcastN1mmQso(r, res.id);
            hamHubQso(r, res.id);
        }
        }
        {
        decolog::StartupSpan t2("logManual: decolink+qsl+cloud+activation");
        if (!historical) {
            decoLinkQso(r, QStringLiteral("logged"), res.id, QStringLiteral("manual"), QStringLiteral("DecoDXLog"));
            m_qsl->qsoLogged(res.id);
        }
        m_cloud->qsoLogged();
        if (!historical) m_activation->qsoLogged();
        if (!historical && m_net)
            m_net->qsoLogged(res.id);
        addActivity(QStringLiteral("LOG"), tr("Logged %1 %2 %3 (manual)")
                                               .arg(r.value(QStringLiteral("CALL")), r.value(QStringLiteral("BAND")),
                                                    r.value(QStringLiteral("MODE"))),
                    QStringLiteral("success"));
        }
        {
        decolog::StartupSpan t3("logManual: logChanged");
        emit logChanged();
        }
        {
        decolog::StartupSpan t4("logManual: lookup+callinfo");
        if (!historical) {
            setLookupCall(r.value(QStringLiteral("CALL")));
            refreshCallInfo();
        }
        }
        // Anche quello scritto a mano si completa: chi lo scrive di fretta,
        // fra un QSO e l'altro, non ha tempo di cercare il locatore.
        if (!historical) completeFromCallbook(res.id, r.value(QStringLiteral("CALL")).toUpper());
        return {};
    case InsertResult::Status::Duplicate:
        return tr("Already in log (within %n minute(s))", nullptr, dedupManualMinutes());
    default:
        if (res.message==QLatin1String("Contest serial is already used in this session"))
            return tr("Contest serial %1 is already used in this session; QSO not saved.").arg(r.value(QStringLiteral("STX")));
        return res.message;
    }
}

// ── Scheda QSO ────────────────────────────────────────────────────────────────

QVariantMap DecoLogController::inspectDerivedQso(const QVariantMap& fields) const
{
    return newqso::inspectDerivedTrace(fields);
}
QVariantMap DecoLogController::previewDerivedQso(const QVariantMap& fields) const
{
    return newqso::previewDerivedRecalculation(fields);
}
QString DecoLogController::resolveQsoExtraConflicts(qint64 id,const QString& uuid,int revision,
                                                       const QString& logGeneration,const QString& raw,const QVariantMap& choices)
{
    bool ok=false; const quint64 generation=logGeneration.toULongLong(&ok);
    if (!ok || generation!=m_db.openGeneration() || !m_db.fileIdentityMatchesOpen())
        return tr("The log changed; reopen and review the QSO.");
    QMap<QString,QString> selected;
    for (auto it=choices.cbegin();it!=choices.cend();++it) {
        if (it.value().metaType().id()!=QMetaType::QString) return tr("Choose one value for each conflicting field.");
        selected.insert(it.key(),it.value().toString());
    }
    const auto result=m_db.resolveAmbiguousExtra(id,uuid,revision,raw,selected);
    if (result.status!=InsertResult::Status::Inserted)
        return tr("Could not resolve the fields; reopen and review the QSO. %1").arg(result.message);
    m_db.queueRemoteEdit(id); m_qsl->qsoEdited(id); m_model->reloadAfterEdit(id);
    if (m_activation->active()) m_activation->refresh();
    emit logChanged(); m_decoLink.resendSnapshot(); refreshCallInfo();
    return {};
}
QVariantMap DecoLogController::reviewBandSerialRepair(qint64 id) const
{
    auto review=m_db.reviewMissingConsumedBandAssociation(id);
    if (review.contains(QStringLiteral("id"))) {
        review.insert(QStringLiteral("logGeneration"),QString::number(m_db.openGeneration()));
        review.insert(QStringLiteral("logIdentity"),m_db.identity());
    }
    return review;
}

QString DecoLogController::restoreReviewedBandSerial(const QVariantMap& review)
{
    const qint64 id=review.value(QStringLiteral("id")).toLongLong();
    const auto current=reviewBandSerialRepair(id);
    bool matches=id>0 && m_db.fileIdentityMatchesOpen() && current.contains(QStringLiteral("id"));
    for (const auto* key : {"id", "revision", "serial"})
        matches = matches && review.contains(QLatin1String(key)) && review.value(QLatin1String(key)).toLongLong()==current.value(QLatin1String(key)).toLongLong();
    for (const auto* key : {"uuid", "scope", "requester", "requestId", "authority", "session", "event", "band", "call", "logGeneration", "logIdentity"})
        matches = matches && review.contains(QLatin1String(key)) && review.value(QLatin1String(key)).toString()==current.value(QLatin1String(key)).toString();
    if (!matches)
        return tr("The QSO or log changed; review the serial association again.");
    QString error;
    if (!m_db.repairConsumedBandAssociation(id,review.value(QStringLiteral("uuid")).toString(),review.value(QStringLiteral("revision")).toInt(),
            review.value(QStringLiteral("scope")).toString(),review.value(QStringLiteral("requester")).toString(),review.value(QStringLiteral("requestId")).toString(),
            review.value(QStringLiteral("authority")).toString(),review.value(QStringLiteral("session")).toString(),&error)) {
        if (error==QLatin1String("QSO or consumed serial does not match the reviewed event"))
            error=tr("The QSO band, frequency or serial does not match the contest event.");
        else if (error==QLatin1String("Contest serial is already used by another QSO"))
            error=tr("This serial is already used by another QSO in the same band.");
        else if (error==QLatin1String("Serial number is ambiguous in this log"))
            error=tr("More than one request uses this serial in the log.");
        else if (error==QLatin1String("Serial number was also retired"))
            error=tr("This serial has also been retired.");
        else if (error==QLatin1String("Consumed request or session changed"))
            error=tr("The consumed request or contest session is no longer available.");
        return tr("Could not restore the serial association: %1").arg(error);
    }
    emit logChanged();
    return {};
}

QVariantMap DecoLogController::qsoDetail(qint64 id) const
{
    decolog::StartupSpan trace("QSO detail read");
    const auto record = m_db.record(id);
    const auto meta = m_db.meta(id);
    if (!record || !meta)
        return {};
    QString checkedError;
    m_db.recordChecked(id,&checkedError);
    QVariantList ambiguousFields;
    QString ambiguousRaw;
    bool repeatedExactExtraNames=false;
    if (checkedError==QLatin1String("Ambiguous ADIF extra fields")) {
        QSqlQuery q(m_db.connection()); q.prepare(QStringLiteral("SELECT adif_extra FROM qso WHERE id=?")); q.addBindValue(id);
        if (q.exec() && q.next()) {
            ambiguousRaw=q.value(0).toString();
            const auto values=QJsonDocument::fromJson(ambiguousRaw.toUtf8()).object();
            QSqlQuery members(m_db.connection()); members.prepare(QStringLiteral("SELECT count(*) FROM json_each(?)")); members.addBindValue(ambiguousRaw);
            repeatedExactExtraNames=!members.exec() || !members.next() || members.value(0).toInt()!=values.size();
            QMap<QString,QVariantList> groups;
            for (auto it=values.constBegin();it!=values.constEnd();++it)
                groups[it.key().toUpper()].append(QVariantMap{{QStringLiteral("name"),it.key()},{QStringLiteral("value"),it.value().toString()}});
            for (auto it=groups.cbegin();it!=groups.cend();++it)
                if (it.value().size()>1) ambiguousFields.append(QVariantMap{{QStringLiteral("field"),it.key()},{QStringLiteral("variants"),it.value()}});
        }
    }

    QVariantMap fields;
    QVariantList extra;
    for (const auto& f : record->fields()) {
        fields.insert(f.name, f.value);
        if (!kKnownFields.contains(f.name))
            extra << QVariantMap{{QStringLiteral("name"), f.name}, {QStringLiteral("value"), f.value}};
    }

    QVariantList qsl;
    const QList<QslState> states = m_db.qslStatus(id);
    for (const QString& service : kServices) {
        QslState st;
        st.service = service;
        for (const auto& s : states) {
            if (s.service == service)
                st = s;
        }
        qsl << QVariantMap{
            {QStringLiteral("service"), service},
            {QStringLiteral("label"), serviceLabel(service)},
            {QStringLiteral("sent"), st.sent},
            {QStringLiteral("sentDate"), st.sentDate},
            {QStringLiteral("rcvd"), st.rcvd},
            {QStringLiteral("rcvdDate"), st.rcvdDate},
            {QStringLiteral("lastError"), st.lastError},
            {QStringLiteral("hasRcvd"), service != QLatin1String("clublog")},
        };
    }

    QVariantList history;
    for (const HistoryEntry& h : m_db.history(id)) {
        history << QVariantMap{
            {QStringLiteral("id"), h.id},
            {QStringLiteral("revision"), h.revision},
            {QStringLiteral("reason"), h.reason},
            {QStringLiteral("recordedAt"), h.recordedAt.toString(dates::format() + QStringLiteral(" HH:mm:ss"))},
            {QStringLiteral("summary"), QStringLiteral("%1 %2 %3 %4")
                                            .arg(h.record.value(QStringLiteral("CALL")),
                                                 h.record.value(QStringLiteral("BAND")),
                                                 h.record.value(QStringLiteral("SUBMODE")).isEmpty()
                                                     ? h.record.value(QStringLiteral("MODE"))
                                                     : h.record.value(QStringLiteral("SUBMODE")),
                                                 h.record.value(QStringLiteral("NAME")))},
        };
    }

    QVariantList attachments;
    for (const QslAttachment& a : m_db.qslAttachments(id))
        attachments << QVariantMap{{QStringLiteral("id"), a.id}, {QStringLiteral("sha256"), a.sha256},
                                   {QStringLiteral("filename"), a.filename}, {QStringLiteral("mime"), a.mime},
                                   {QStringLiteral("size"), a.size}, {QStringLiteral("createdAt"), a.createdAt}};

    QVariantList extraRepairs; QString extraRepairError;
    {
        QSqlQuery q(m_db.connection());
        q.prepare(QStringLiteral("SELECT prior_revision,recorded_at,substr(original_extra,1,16384),length(original_extra),substr(resolved_extra,1,16384),length(resolved_extra),substr(chosen_keys,1,16384),length(chosen_keys) FROM qso_extra_repair WHERE qso_uuid=? ORDER BY id DESC LIMIT 20"));
        q.addBindValue(meta->uuid);
        if (!q.exec()) extraRepairError=tr("Cannot read ADIF repair history.");
        else {
            while (q.next()) extraRepairs << QVariantMap{{QStringLiteral("revision"),q.value(0)}, {QStringLiteral("recordedAt"),q.value(1)},
                {QStringLiteral("original"),q.value(2)}, {QStringLiteral("originalTruncated"),q.value(3).toLongLong()>16384},
                {QStringLiteral("resolved"),q.value(4)}, {QStringLiteral("resolvedTruncated"),q.value(5).toLongLong()>16384}, {QStringLiteral("choices"),q.value(6)}, {QStringLiteral("choicesTruncated"),q.value(7).toLongLong()>16384}};
            if (q.lastError().isValid()) { extraRepairs.clear(); extraRepairError=tr("Cannot read ADIF repair history."); }
        }
    }

    QVariantMap detail{
        {QStringLiteral("id"), id},
        {QStringLiteral("ambiguousExtra"), checkedError==QLatin1String("Ambiguous ADIF extra fields")},
        {QStringLiteral("integrityError"), !checkedError.isEmpty()},
        {QStringLiteral("repeatedExactExtraNames"), repeatedExactExtraNames},
        {QStringLiteral("ambiguousFields"), ambiguousFields},
        {QStringLiteral("ambiguousRaw"), ambiguousRaw},
        {QStringLiteral("logGeneration"), QString::number(m_db.openGeneration())},
        {QStringLiteral("fields"), fields},
        {QStringLiteral("bandSerialGrant"), m_db.consumedBandSerialForQso(meta->uuid)},
        {QStringLiteral("extra"), extra},
        {QStringLiteral("qsl"), qsl},
        {QStringLiteral("history"), history},
        {QStringLiteral("extraRepairs"),extraRepairs}, {QStringLiteral("extraRepairError"),extraRepairError},
        {QStringLiteral("attachments"), attachments},
        {QStringLiteral("uuid"), meta->uuid},
        {QStringLiteral("revision"), meta->revision},
        {QStringLiteral("source"), meta->source},
        {QStringLiteral("sourceApp"), meta->sourceApp},
        {QStringLiteral("createdAt"), meta->createdAt},
        {QStringLiteral("updatedAt"), meta->updatedAt},
        {QStringLiteral("dirty"), meta->dirty},
        {QStringLiteral("deleted"), meta->deleted},
        {QStringLiteral("stationProfileId"), meta->stationProfileId},
        {QStringLiteral("firstFt2Dxcc"), m_db.isFirstFt2Dxcc(id)},
    };

    const auto dx = maidenhead::toLatLon(record->value(QStringLiteral("GRIDSQUARE")));
    const QString ownGrid = record->value(QStringLiteral("MY_GRIDSQUARE")).isEmpty()
                                ? myGrid() : record->value(QStringLiteral("MY_GRIDSQUARE"));
    const auto me = maidenhead::toLatLon(ownGrid);
    if (dx && me) {
        detail[QStringLiteral("distanceKm")] = qRound(maidenhead::distanceKm(*me, *dx));
        detail[QStringLiteral("azimuth")] = qRound(maidenhead::azimuthDeg(*me, *dx));
    }
    if (dx || me) {
        // Dal conto gia' fatto: rifarlo a ogni scheda aperta costava secondi
        // sui log grandi.
        detail[QStringLiteral("ft2DxccWorked")] = ft2Award().value(QStringLiteral("dxccWorked")).toInt();
    }
    return detail;
}

QString DecoLogController::importQslAttachment(const QVariantList& qsoIds, const QUrl& file)
{
    const QString path = file.isLocalFile() ? file.toLocalFile() : file.toString();
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly))
        return tr("Cannot read attachment: %1").arg(input.errorString());
    const QByteArray data = input.readAll();
    QList<qint64> ids;
    for (const QVariant& value : qsoIds) {
        bool ok=false; const qint64 id = value.toLongLong(&ok);
        if (!ok || id<=0) return tr("A selected QSO is unavailable; select the contacts again");
        ids << id;
    }
    if (ids.isEmpty() || data.isEmpty())
        return tr("Choose at least one QSO and a non-empty file");
    const QFileInfo info(path);
    core::LogDatabase::QslAttachmentError attachmentError;
    const qint64 id = m_db.addQslAttachment(data, info.fileName(), QMimeDatabase().mimeTypeForFile(info).name(), ids, &attachmentError);
    if (attachmentError==core::LogDatabase::QslAttachmentError::QsoUnavailable)
        return tr("A selected QSO is unavailable; select the contacts again");
    if (attachmentError==core::LogDatabase::QslAttachmentError::InconsistentExisting)
        return tr("The existing attachment does not match this file; review the QSL archive");
    if (id <= 0)
        return tr("Cannot store QSL attachment");
    addActivity(QStringLiteral("QSL"), tr("Attached %1 to %n QSO(s)").arg(info.fileName()).arg(ids.size()), QStringLiteral("info"));
    emit logChanged();
    return {};
}

QString DecoLogController::saveQslAttachment(qint64 attachmentId, const QUrl& file) const
{
    const QString path = file.isLocalFile() ? file.toLocalFile() : file.toString();
    if (!path.isEmpty() && reportDestinationIsProtected(path,m_db.path()))
        return tr("Choose a file other than the log database");
    if (m_db.path()!=QLatin1String(":memory:") && !m_db.fileIdentityMatchesOpen())
        return tr("The log file changed or cannot be identified; reopen it before exporting.");
    core::LogDatabase::QslAttachmentError attachmentError;
    const QByteArray data = m_db.qslAttachmentData(attachmentId,&attachmentError);
    if (attachmentError==core::LogDatabase::QslAttachmentError::InconsistentExisting)
        return tr("The archived attachment is damaged; review the QSL archive before exporting");
    if (data.isEmpty() || path.isEmpty())
        return tr("Attachment not found");
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly) || output.write(data) != data.size() || !output.commit())
        return tr("Cannot write attachment");
    return {};
}

QVariantList DecoLogController::integrationDiagnostics() const
{
    const bool logOpen = m_db.isOpen();
    const bool decodium = clientConnected();
    const QVariantList qslServices = m_qsl ? m_qsl->services() : QVariantList{};
    int qslReady = 0;
    for (const QVariant& item : qslServices)
        qslReady += item.toMap().value(QStringLiteral("ready")).toBool() ? 1 : 0;
    QVariantList out = {
        QVariantMap{{QStringLiteral("id"), QStringLiteral("receive")}, {QStringLiteral("label"), tr("Receive")},
                    {QStringLiteral("state"), decodium ? QStringLiteral("ok") : QStringLiteral("warning")},
                    {QStringLiteral("detail"), decodium ? tr("Decodium connection is active") : tr("No Decodium client is connected")}},
        QVariantMap{{QStringLiteral("id"), QStringLiteral("parse")}, {QStringLiteral("label"), tr("Parse")},
                    {QStringLiteral("state"), QStringLiteral("ok")},
                    {QStringLiteral("detail"), tr("ADIF parser is available")}},
        QVariantMap{{QStringLiteral("id"), QStringLiteral("dedupe")}, {QStringLiteral("label"), tr("Deduplicate")},
                    {QStringLiteral("state"), QStringLiteral("ok")},
                    {QStringLiteral("detail"), tr("Duplicate protection is enabled")}},
        QVariantMap{{QStringLiteral("id"), QStringLiteral("save")}, {QStringLiteral("label"), tr("Save")},
                    {QStringLiteral("state"), logOpen ? QStringLiteral("ok") : QStringLiteral("error")},
                    {QStringLiteral("detail"), logOpen ? tr("Local log is open") : tr("No local log is open")}},
        QVariantMap{{QStringLiteral("id"), QStringLiteral("qsl")}, {QStringLiteral("label"), tr("QSL")},
                    {QStringLiteral("state"), qslReady > 0 ? QStringLiteral("ok") : QStringLiteral("info")},
                    {QStringLiteral("detail"), tr("%1 QSL service(s) ready; diagnostic mode never uploads").arg(qslReady)}}
    };
    const bool rigConnected = m_rig && m_rig->connected();
    diagnostics::StationContext station;
    if (m_rig) {
        station.backend = m_rig->link();
        station.model = m_rig->rigModel() > 0 ? QString::number(m_rig->rigModel()) : QStringLiteral("not selected");
        station.firmware = QStringLiteral("not reported by CAT backend");
    }
    const auto checklist = diagnostics::operationalChecklist(logOpen, rigConnected,
                                                              m_rig ? m_rig->frequencyHz() : 0,
                                                              m_rig ? m_rig->features() : 0, station);
    for (const auto& step : checklist)
        out << QVariantMap{{QStringLiteral("id"), step.id},
                           {QStringLiteral("label"), step.id.toUpper()},
                           {QStringLiteral("state"), step.state},
                           {QStringLiteral("detail"), step.detail}};
    return out;
}

QString DecoLogController::diagnosticSupportText() const
{
    QStringList lines;
    lines << QStringLiteral("DecoDXLog diagnostic summary")
          << QStringLiteral("version=%1").arg(QCoreApplication::applicationVersion())
          << QStringLiteral("log_open=%1").arg(m_db.isOpen() ? QStringLiteral("yes") : QStringLiteral("no"))
          << QStringLiteral("os=%1; architecture=%2; Qt=%3")
                 .arg(QSysInfo::prettyProductName(), QSysInfo::currentCpuArchitecture(), QString::fromLatin1(qVersion()));
    lines << m_freezeDiagnostics;
    for (const QVariant& item : integrationDiagnostics()) {
        const QVariantMap row = item.toMap();
        lines << QStringLiteral("%1: %2 — %3").arg(row.value(QStringLiteral("label")).toString(),
                                                   row.value(QStringLiteral("state")).toString(),
                                                   row.value(QStringLiteral("detail")).toString());
    }
    for (auto it = m_uiLatencySamples.cbegin(); it != m_uiLatencySamples.cend(); ++it)
        lines << core::performance::toText(core::performance::summarize(it.value()),
                                           QStringLiteral("ui.%1").arg(it.key()));
    return diagnostics::redactSecrets(lines.join(QLatin1Char('\n')));
}

QString DecoLogController::diagnosticSupportJson() const
{
    QJsonObject report;
    report.insert(QStringLiteral("schema"), QStringLiteral("decodxlog.diagnostics/v1"));
    report.insert(QStringLiteral("generatedAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    report.insert(QStringLiteral("applicationVersion"), QCoreApplication::applicationVersion());
    report.insert(QStringLiteral("verificationScope"), QStringLiteral("local-observation; hardware and external services not exercised automatically"));
    report.insert(QStringLiteral("supportText"), diagnosticSupportText());
    QJsonArray steps;
    for (const QVariant& item : integrationDiagnostics())
        steps.append(QJsonObject::fromVariantMap(item.toMap()));
    report.insert(QStringLiteral("steps"), steps);
    QJsonArray performance;
    for (auto it = m_uiLatencySamples.cbegin(); it != m_uiLatencySamples.cend(); ++it) {
        const auto summary = core::performance::summarize(it.value());
        performance.append(QJsonObject{{QStringLiteral("scenario"), it.key()},
                                       {QStringLiteral("samples"), summary.samples},
                                       {QStringLiteral("p50Ms"), summary.p50Ms},
                                       {QStringLiteral("p95Ms"), summary.p95Ms},
                                       {QStringLiteral("maxMs"), summary.maxMs}});
    }
    report.insert(QStringLiteral("uiLatency"), performance);
    return QString::fromUtf8(QJsonDocument(report).toJson(QJsonDocument::Indented));
}

void DecoLogController::recordUiLatency(const QString& scenario, qint64 elapsedMs)
{
    const QString key = scenario.trimmed().left(80);
    if (key.isEmpty())
        return;
    QList<qint64>& samples = m_uiLatencySamples[key];
    samples.append(qMax<qint64>(0, elapsedMs));
    while (samples.size() > 256)
        samples.removeFirst();
    if (key.startsWith(QLatin1String("qso.detail.")) && elapsedMs >= 400) {
        const QString detail = QStringLiteral("%1 slow: %2 (%3 ms)")
            .arg(QDateTime::currentDateTimeUtc().toString(Qt::ISODate), key).arg(elapsedMs);
        addActivity(QStringLiteral("APP"), detail, QStringLiteral("warning"));
        m_freezeDiagnostics.append(detail);
        while (m_freezeDiagnostics.size() > 20)
            m_freezeDiagnostics.removeFirst();
    }
}

QString DecoLogController::saveDiagnosticReport(const QUrl& file) const
{
    const QString path = file.isLocalFile() ? file.toLocalFile() : file.toString();
    if (path.isEmpty())
        return tr("Choose a file first");
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly))
        return tr("Cannot write diagnostic report: %1").arg(output.errorString());
    const QByteArray text = diagnosticSupportText().toUtf8();
    if (output.write(text) != text.size() || !output.commit())
        return tr("Cannot save diagnostic report");
    return {};
}

QString DecoLogController::saveDiagnosticJsonReport(const QUrl& file) const
{
    const QString path = file.isLocalFile() ? file.toLocalFile() : file.toString();
    if (path.isEmpty())
        return tr("Choose a file first");
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly))
        return tr("Cannot write diagnostic report: %1").arg(output.errorString());
    const QByteArray json = diagnosticSupportJson().toUtf8();
    if (output.write(json) != json.size() || !output.commit())
        return tr("Cannot save diagnostic report");
    return {};
}

QVariantMap DecoLogController::qslManagerSuggestion(qint64 qsoId) const
{
    decolog::StartupSpan trace("QSO QSL manager read");
    const auto record = m_db.record(qsoId);
    if (!record)
        return {};
    const QString via = record->value(QStringLiteral("QSL_VIA")).trimmed().toUpper();
    QVariantMap out{{QStringLiteral("available"), !via.isEmpty()},
                    {QStringLiteral("manager"), via},
                    {QStringLiteral("requiresApproval"), true},
                    {QStringLiteral("automaticSend"), false}};
    if (via.isEmpty()) {
        out.insert(QStringLiteral("message"), tr("No QSL manager is recorded for this QSO"));
        return out;
    }
    QStringList potentialCredits;
    for (const QslState& state : m_db.qslStatus(qsoId)) {
        if (state.rcvd.trimmed().isEmpty() || state.rcvd == QLatin1String("N"))
            potentialCredits << state.service;
    }
    potentialCredits.removeDuplicates();
    out.insert(QStringLiteral("potentialCredits"), potentialCredits);
    QString source = tr("entered in the QSO");
    QString acquired;
    for (const EnrichmentEntry& e : m_db.enrichments(qsoId)) {
        if (e.field == QLatin1String("QSL_VIA") && e.value.trimmed().compare(via, Qt::CaseInsensitive) == 0) {
            source = e.source;
            acquired = e.acquiredAt;
        }
    }
    const QDateTime seen = QDateTime::fromString(acquired, Qt::ISODate);
    const bool stale = seen.isValid() && seen.daysTo(QDateTime::currentDateTimeUtc()) > 180;
    out.insert(QStringLiteral("source"), source);
    out.insert(QStringLiteral("acquiredAt"), acquired);
    out.insert(QStringLiteral("stale"), stale);
    const QString credits = potentialCredits.isEmpty()
        ? tr("no unconfirmed service is recorded")
        : tr("potentially useful for: %1").arg(potentialCredits.join(QStringLiteral(", ")));
    out.insert(QStringLiteral("message"), stale
                   ? tr("Manager %1 may be outdated; verify the route before sending; %2").arg(via, credits)
                   : tr("Manager %1 could resolve the paper QSL for this QSO; %2; review and approve the route")
                         .arg(via, credits));
    return out;
}

namespace {

// Le colonne del log che si correggono sul posto, e il campo ADIF di ognuna.
QString inlineField(const QString& columnKey)
{
    static const QHash<QString, QString> fields{
        {QStringLiteral("call"), QStringLiteral("CALL")},
        {QStringLiteral("rst_sent"), QStringLiteral("RST_SENT")},
        {QStringLiteral("rst_rcvd"), QStringLiteral("RST_RCVD")},
        {QStringLiteral("grid"), QStringLiteral("GRIDSQUARE")},
        {QStringLiteral("name"), QStringLiteral("NAME")},
        {QStringLiteral("qth"), QStringLiteral("QTH")},
        {QStringLiteral("comment"), QStringLiteral("COMMENT")},
    };
    return fields.value(columnKey);
}

} // namespace

bool DecoLogController::canEditInline(const QString& columnKey) const
{
    return !inlineField(columnKey).isEmpty();
}

QString DecoLogController::editQsoField(qint64 id, const QString& columnKey, const QString& value)
{
    const QString field = inlineField(columnKey);
    if (field.isEmpty())
        return tr("This column cannot be edited here: open the QSO card");
    auto record = m_db.record(id);
    if (!record)
        return tr("QSO %1 not found").arg(id);
    QString text = value.simplified();
    if (field == QLatin1String("CALL") || field == QLatin1String("GRIDSQUARE"))
        text = text.toUpper();
    if (field == QLatin1String("CALL")) {
        if (text.isEmpty())
            return tr("The callsign cannot be empty");
        if (text.contains(QLatin1Char(' ')))
            return tr("A callsign has no spaces");
    }
    // Niente da correggere: non si scrive una revisione per niente.
    if (record->value(field) == text)
        return {};
    record->set(field, text);   // vuoto toglie il campo
    return saveRecord(id, *record, -1);
}

QString DecoLogController::saveQso(qint64 id, const QVariantMap& fields, qint64 stationProfileId,
                                   const QStringList& touchedFields)
{
    AdifRecord r;
    for (auto it = fields.cbegin(); it != fields.cend(); ++it)
        r.set(it.key(), it.value().toString().trimmed());
    if (const auto current = m_db.record(id))
        LogDatabase::mergeUneditedQslFields(r, *current, QSet<QString>(touchedFields.cbegin(), touchedFields.cend()));
    return saveRecord(id, r, stationProfileId);
}

QString DecoLogController::saveQsoGuarded(qint64 id, const QVariantMap& fields, qint64 stationProfileId,
                                          const QStringList& touchedFields, const QString& uuid, int revision,
                                          const QString& logPath, const QVariantMap& originalFields)
{
    if (uuid.isEmpty() || logPath != QDir::toNativeSeparators(m_db.path()))
        return tr("The QSO changed; reload and review before saving.");
    AdifRecord r;
    for (auto it = fields.cbegin(); it != fields.cend(); ++it)
        r.set(it.key(), it.value().toString().trimmed());
    AdifRecord original; for (auto it=originalFields.cbegin(); it!=originalFields.cend(); ++it) original.set(it.key(),it.value().toString().trimmed());
    return saveRecord(id, r, stationProfileId, uuid, revision,
                      QSet<QString>(touchedFields.cbegin(), touchedFields.cend()), {}, original);
}

QString DecoLogController::saveQsoActivationGuarded(qint64 id, const QVariantMap& fields, qint64 stationProfileId,
                                          const QStringList& touchedFields, const QString& uuid, int revision,
                                          const QString& logPath, const QString& activationToken, const QVariantMap& originalFields)
{
    if (activationToken.isEmpty() || uuid.isEmpty() || logPath != QDir::toNativeSeparators(m_db.path()))
        return tr("The QSO or activation session changed; reload and review before saving.");
    AdifRecord r;
    for (auto it=fields.cbegin(); it!=fields.cend(); ++it) r.set(it.key(),it.value().toString().trimmed());
    AdifRecord original; for (auto it=originalFields.cbegin(); it!=originalFields.cend(); ++it) original.set(it.key(),it.value().toString().trimmed());
    return saveRecord(id,r,stationProfileId,uuid,revision,QSet<QString>(touchedFields.cbegin(),touchedFields.cend()),activationToken,original);
}

QString DecoLogController::saveRecord(qint64 id, AdifRecord r, qint64 stationProfileId,
                                      const QString& expectedUuid, int expectedRevision,
                                      const QSet<QString>& touchedFields, const QString& activationToken,
                                      const std::optional<AdifRecord>& expectedQsl)
{
    decolog::StartupSpan trace("save QSO");
    // Un nominativo sbagliato e corretto: quello che veniva dal vecchio (nazione, DXCC, zone,
    // continente) si rifa' dal nuovo — a meno che l'operatore l'abbia toccato nello stesso
    // salvataggio — e i servizi che hanno ricevuto il QSO sbagliato lo rimandano.
    const auto before = m_db.record(id);
    const QString oldCall = before ? before->value(QStringLiteral("CALL")).trimmed().toUpper() : QString();
    const QString newCall = r.value(QStringLiteral("CALL")).trimmed().toUpper();
    const bool callChanged = !oldCall.isEmpty() && !newCall.isEmpty() && oldCall != newCall;
    if (callChanged) {
        r.set(QStringLiteral("CALL"), newCall);
        for (const char* name : {"COUNTRY", "DXCC", "CQZ", "ITUZ", "CONT"}) {
            const QString key = QLatin1String(name);
            if (r.value(key) == before->value(key))
                r.remove(key);
        }
        applyEntity(r);
    }
    InsertResult res;
    timed(tr("Saving the QSO in the database"), [&] {
        res = expectedUuid.isEmpty() ? m_db.updateQso(id, r, stationProfileId)
              : m_db.updateQsoGuarded(id, r, stationProfileId, expectedUuid, expectedRevision, touchedFields, activationToken, expectedQsl);
    });
    if (res.status != InsertResult::Status::Inserted && res.message == QLatin1String("The QSL status changed; reload and review before saving."))
        return tr("The QSL status changed; reload and review before saving.");
    if (res.status != InsertResult::Status::Inserted)
        return res.message.isEmpty() ? tr("Cannot save the QSO") : res.message;
    if (m_activation->active()) {
        const QString session = m_activation->session().sessionUuid;
        const QString key = QStringLiteral("APP_DECOLOG_ACTIVATION_UUID");
        if (session.isEmpty() || (before && before->value(key) == session) || r.value(key) == session)
            m_activation->refresh();
    }
    QStringList resent;
    if (callChanged) {
        for (const QString& service : m_db.markSentForResend(id))
            resent << serviceLabel(service);
    }
    // Dove il QSO si puo' correggere (CRX), la correzione va anche li'.
    timed(tr("Queueing the remote edit"), [&] { m_db.queueRemoteEdit(id); });
    timed(tr("Queueing automatic QSL"), [&] { m_qsl->qsoEdited(id); });
    const auto meta = m_db.meta(id);
    const int revision = meta ? meta->revision : 0;
    addActivity(QStringLiteral("LOG"),
                callChanged ? tr("Call corrected: %1 → %2 · revision %3").arg(oldCall, newCall).arg(revision)
                            : tr("Edited %1 · revision %2").arg(r.value(QStringLiteral("CALL"))).arg(revision),
                QStringLiteral("success"));
    if (!resent.isEmpty()) {
        addActivity(QStringLiteral("QSL"),
                    tr("%1 had already gone to %2 with the wrong call: it will be sent again").arg(newCall, resent.join(QStringLiteral(", "))),
                    QStringLiteral("warning"));
    }
    timed(tr("reloading the log table"), [this, id] { m_model->reloadAfterEdit(id); });
    timed(tr("Notifying views and services of the edited QSO"), [this] { emit logChanged(); });
    timed(tr("Updating the DecoLink snapshot"), [this] { m_decoLink.resendSnapshot(); });
    timed(tr("Refreshing callsign information"), [this] { refreshCallInfo(); });
    return {};
}

int DecoLogController::broadcastN1mmQso(const AdifRecord& record, qint64 id, bool report)
{
    const auto targets = m_udp.forwardTargets();
    if (targets.isEmpty())
        return 0;

    bool frequencyOk = false;
    const double mhz = record.value(QStringLiteral("FREQ")).toDouble(&frequencyOk);
    const QDateTime timestamp = QDateTime::fromString(
        LogDatabase::isoFromAdif(record.value(QStringLiteral("QSO_DATE")), record.value(QStringLiteral("TIME_ON"))),
        Qt::ISODate);
    const QString call = record.value(QStringLiteral("CALL")).trimmed().toUpper();
    const QString myCall = record.value(QStringLiteral("STATION_CALLSIGN")).trimmed().toUpper();
    if (call.isEmpty() || !timestamp.isValid())
        return 0;
    if (myCall.isEmpty()) {
        if (report)
            addActivity(QStringLiteral("UDP"), tr("N1MM QSO not sent: station callsign is missing"), QStringLiteral("warning"));
        return 0;
    }

    QByteArray data;
    QBuffer buffer(&data);
    buffer.open(QIODevice::WriteOnly);
    QXmlStreamWriter xml(&buffer);
    xml.setAutoFormatting(false);
    xml.writeStartDocument(QStringLiteral("1.0"), true);
    xml.writeStartElement(QStringLiteral("contactinfo"));
    const auto field = [&xml](const QString& name, const QString& value) { xml.writeTextElement(name, value); };
    const QString mode = n1mmMode(record.value(QStringLiteral("SUBMODE")).isEmpty()
                                       ? record.value(QStringLiteral("MODE"))
                                       : record.value(QStringLiteral("SUBMODE")));
    const QString stamp = timestamp.toUTC().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    const qint64 frequency10Hz = frequencyOk ? qRound64(mhz * 100000.0) : 0;
    field(QStringLiteral("app"), QStringLiteral("DecoDXLog"));
    field(QStringLiteral("contestname"), QString());
    field(QStringLiteral("contestnr"), QStringLiteral("0"));
    field(QStringLiteral("timestamp"), stamp);
    field(QStringLiteral("mycall"), myCall);
    field(QStringLiteral("band"), n1mmBand(record.value(QStringLiteral("BAND")), frequencyOk ? mhz : 0.0));
    field(QStringLiteral("rxfreq"), QString::number(frequency10Hz));
    field(QStringLiteral("txfreq"), QString::number(frequency10Hz));
    field(QStringLiteral("operator"), myCall);
    field(QStringLiteral("mode"), mode);
    field(QStringLiteral("call"), call);
    field(QStringLiteral("snt"), record.value(QStringLiteral("RST_SENT")));
    field(QStringLiteral("rcv"), record.value(QStringLiteral("RST_RCVD")));
    field(QStringLiteral("gridsquare"), record.value(QStringLiteral("GRIDSQUARE")).toUpper());
    field(QStringLiteral("comment"), record.value(QStringLiteral("COMMENT")));
    field(QStringLiteral("qth"), record.value(QStringLiteral("QTH")));
    field(QStringLiteral("name"), record.value(QStringLiteral("NAME")));
    field(QStringLiteral("radionr"), QStringLiteral("1"));
    field(QStringLiteral("IsOriginal"), QStringLiteral("True"));
    field(QStringLiteral("ID"), QString::number(id));
    field(QStringLiteral("oldtimestamp"), stamp);
    field(QStringLiteral("oldcall"), call);
    xml.writeEndElement();
    xml.writeEndDocument();

    QUdpSocket socket;
    int sent = 0;
    for (const auto& target : targets) {
        if (socket.writeDatagram(data, target.address, target.port) == data.size())
            ++sent;
    }
    if (report) {
        addActivity(QStringLiteral("UDP"),
                    sent > 0 ? tr("N1MM QSO sent to %n destination(s)", nullptr, sent)
                             : tr("N1MM QSO was not sent"),
                    sent > 0 ? QStringLiteral("success") : QStringLiteral("warning"));
    }
    return sent;
}

int DecoLogController::resendQsosViaUdp(const QVariantList& ids)
{
    if (m_udp.forwardTargets().isEmpty()) {
        addActivity(QStringLiteral("UDP"), tr("QSO not sent: configure a UDP forwarding destination first"),
                    QStringLiteral("warning"));
        return 0;
    }

    QList<qint64> uniqueIds;
    QSet<qint64> seenIds;
    for (const QVariant& value : ids) {
        const qint64 id = value.toLongLong();
        if (id > 0 && !seenIds.contains(id)) {
            uniqueIds.append(id);
            seenIds.insert(id);
        }
    }

    int resent = 0;
    int datagrams = 0;
    for (const qint64 id : uniqueIds) {
        const auto record = m_db.record(id);
        if (!record)
            continue;
        const int sent = broadcastN1mmQso(*record, id, false);
        if (sent > 0) {
            ++resent;
            datagrams += sent;
        }
    }

    addActivity(QStringLiteral("UDP"),
                resent > 0 ? tr("Resent %n QSO via UDP (%1 datagram(s))", nullptr, resent).arg(datagrams)
                           : tr("No selected QSO was sent via UDP"),
                resent > 0 ? QStringLiteral("success") : QStringLiteral("warning"));
    return resent;
}

bool DecoLogController::resendQsosViaUdpAsync(const QVariantList& values)
{
    if (m_udpResendActive) {
        addActivity(QStringLiteral("UDP"), tr("A UDP resend is already in progress"), QStringLiteral("warning"));
        return false;
    }
    if (!m_db.isOpen() || m_udp.forwardTargets().isEmpty()) {
        addActivity(QStringLiteral("UDP"), tr("QSO not sent: configure a UDP forwarding destination first"),
                    QStringLiteral("warning"));
        return false;
    }
    struct Job { QList<qint64> ids; int next{0}; int sent{0}; int datagrams{0}; QString path; };
    auto job = std::make_shared<Job>();
    QSet<qint64> seen;
    for (const QVariant& value : values) {
        const qint64 id = value.toLongLong();
        if (id > 0 && !seen.contains(id)) { seen.insert(id); job->ids << id; }
    }
    if (job->ids.isEmpty()) return false;
    job->path = m_db.path();
    m_udpResendActive = true;
    emit udpChanged();
    auto* timer = new QTimer(this);
    timer->setInterval(0);
    connect(timer, &QTimer::timeout, this, [this, timer, job] {
        QElapsedTimer slice; slice.start();
        while (job->next < job->ids.size() && slice.elapsed() < 8
               && m_db.isOpen() && m_db.path() == job->path && !m_udp.forwardTargets().isEmpty()) {
            const qint64 id = job->ids.at(job->next++);
            const auto record = m_db.record(id);
            if (!record) continue;
            const int sent = broadcastN1mmQso(*record, id, false);
            if (sent > 0) { ++job->sent; job->datagrams += sent; }
        }
        if (job->next < job->ids.size() && m_db.isOpen() && m_db.path() == job->path
            && !m_udp.forwardTargets().isEmpty()) return;
        timer->stop();
        timer->deleteLater();
        m_udpResendActive = false;
        emit udpChanged();
        if (job->next < job->ids.size()) {
            addActivity(QStringLiteral("UDP"), tr("UDP resend stopped after %1 of %2 QSO")
                        .arg(job->sent).arg(job->ids.size()), QStringLiteral("warning"));
            return;
        }
        addActivity(QStringLiteral("UDP"),
                    job->sent > 0 ? tr("Resent %n QSO via UDP (%1 datagram(s))", nullptr, job->sent).arg(job->datagrams)
                                  : tr("No selected QSO was sent via UDP"),
                    job->sent > 0 ? QStringLiteral("success") : QStringLiteral("warning"));
    });
    timer->start();
    return true;
}

bool DecoLogController::deleteQso(qint64 id)
{
    return deleteQsos({QVariant::fromValue(id)}) == 1;
}

// Cancellare piu' QSO in un colpo solo: una riga di diario, un ricarico.
int DecoLogController::deleteQsos(const QVariantList& ids)
{
    int done = 0;
    QString lastCall;
    QList<qint64> removedIds;
    QStringList pendingServices;
    for (const auto& value : ids) {
        const qint64 id = value.toLongLong();
        const auto record = m_db.record(id);
        if (!m_db.softDeleteQso(id))
            continue;
        ++done;
        removedIds << id;
        for (const QslState& state : m_db.qslStatus(id)) {
            if (LogDatabase::editableServices().contains(state.service) && state.sent == QLatin1String("D")
                && !state.remoteId.isEmpty() && !pendingServices.contains(state.service))
                pendingServices << state.service;
        }
        if (record)
            lastCall = record->value(QStringLiteral("CALL"));
    }
    if (done == 0)
        return 0;
    m_qsl->scheduleAutomaticServices(pendingServices);
    addActivity(QStringLiteral("LOG"),
                done == 1 ? tr("Deleted %1 (kept in history)").arg(lastCall)
                          : tr("Deleted %1 QSO (kept in history)").arg(done),
                QStringLiteral("warning"));
    timed(tr("reloading the log table"), [this, &removedIds] { m_model->removeDeletedIds(removedIds); });
    emit logChanged();
    m_decoLink.resendSnapshot();
    refreshCallInfo();
    return done;
}

QString DecoLogController::restoreRevision(qint64 id, qint64 historyId)
{
    const InsertResult res = m_db.restoreRevision(id, historyId);
    if (res.status != InsertResult::Status::Inserted)
        return res.message;
    m_db.queueRemoteEdit(id);
    m_qsl->qsoEdited(id);
    addActivity(QStringLiteral("LOG"), tr("Restored an earlier revision of QSO #%1").arg(id), QStringLiteral("success"));
    timed(tr("reloading the log table"), [this, id] { m_model->reloadAfterEdit(id); });
    emit logChanged();
    m_decoLink.resendSnapshot();
    refreshCallInfo();
    return {};
}

// ── Etichette ─────────────────────────────────────────────────────────────────

int DecoLogController::tagQsos(const QVariantList& ids, const QString& tag, bool add)
{
    QList<qint64> list;
    for (const auto& v : ids)
        list << v.toLongLong();
    const QString clean = tag.simplified().remove(QLatin1Char(','));
    if (list.isEmpty() || clean.isEmpty())
        return 0;
    const int changed = m_db.setTag(list, clean, add);
    addActivity(QStringLiteral("LOG"),
                add ? tr("Tag \"%1\" added to %2 QSO (%3 already had it)").arg(clean).arg(changed).arg(list.size() - changed)
                    : tr("Tag \"%1\" removed from %2 QSO").arg(clean).arg(changed),
                changed > 0 ? QStringLiteral("success") : QStringLiteral("info"));
    if (changed > 0) {
        timed(tr("reloading the log table"), [this] { m_model->reloadAfterQslUpdate(); });
        emit logChanged();
    }
    return changed;
}

bool DecoLogController::deleteQsosAsync(const QVariantList& ids)
{
    return startLogMutation(ids, {}, false, true);
}

bool DecoLogController::tagQsosAsync(const QVariantList& ids, const QString& tag, bool add)
{
    return startLogMutation(ids, tag, add, false);
}

bool DecoLogController::startLogMutation(const QVariantList& values, const QString& tag, bool add, bool deleting)
{
    if (m_bulkProgress >= 0) {
        addActivity(QStringLiteral("LOG"), tr("A change on many QSO is already running: wait for it to finish."),
                    QStringLiteral("warning"));
        return false;
    }
    QList<qint64> ids;
    QSet<qint64> seen;
    for (const auto& value : values) {
        const qint64 id = value.toLongLong();
        if (id > 0 && !seen.contains(id)) { ids << id; seen.insert(id); }
    }
    const QString clean = tag.simplified().remove(QLatin1Char(','));
    if (ids.isEmpty() || (!deleting && clean.isEmpty()) || !m_db.isOpen()) return false;
    const QString path = m_db.path();
    // An in-memory SQLite database cannot be opened by a worker connection.
    if (path.isEmpty() || path == QLatin1String(":memory:")) {
        if (deleting) deleteQsos(values); else tagQsos(values, clean, add);
        return true;
    }
    m_bulkProgress = 0;
    emit bulkChanged();
    QPointer<DecoLogController> self(this);
    const auto incomingWrite = m_incomingWriteActive;
    m_importPool.start([self, incomingWrite, path, ids, clean, add, deleting] {
        LogDatabase db;
        BulkEditResult result;
        if (!db.open(path)) {
            result.failed = int(ids.size());
            result.errors << db.lastError();
        } else {
            int lastPercent = -1;
            auto progress = [self, incomingWrite, &lastPercent](int done, int total) {
                const int percent = total ? (done * 100 / total) : 100;
                if (percent != lastPercent) {
                    lastPercent = percent;
                    if (self) QMetaObject::invokeMethod(self.data(), [self, percent] {
                        if (!self) return;
                        self->m_bulkProgress = percent / 100.0;
                        emit self->bulkChanged();
                    }, Qt::QueuedConnection);
                }
                // The batch committed; give an incoming QSO the writer lock
                // before beginning the next batch, even if progress is unchanged.
                if (done < total)
                    while (incomingWrite->load(std::memory_order_acquire)) QThread::msleep(2);
            };
            result = deleting ? db.softDeleteBatch(ids, progress) : db.setTagBatch(ids, clean, add, progress);
        }
        if (!self) return;
        QMetaObject::invokeMethod(self.data(), [self, path, clean, add, deleting, result] {
            if (!self) return;
            self->m_bulkProgress = -1;
            emit self->bulkChanged();
            if (!self->m_db.isOpen() || self->m_db.path() != path) {
                self->addActivity(QStringLiteral("LOG"),
                                  tr("A background log change finished on a log that is no longer open"),
                                  QStringLiteral("warning"));
                return;
            }
            self->addActivity(QStringLiteral("LOG"),
                deleting ? tr("Deleted %1 QSO (kept in history); %2 failed").arg(result.changed).arg(result.failed)
                         : add ? tr("Tag \"%1\" added to %2 QSO (%3 unchanged, %4 failed)")
                                      .arg(clean).arg(result.changed).arg(result.unchanged).arg(result.failed)
                               : tr("Tag \"%1\" removed from %2 QSO (%3 unchanged, %4 failed)")
                                      .arg(clean).arg(result.changed).arg(result.unchanged).arg(result.failed),
                result.failed ? QStringLiteral("warning") : result.changed ? QStringLiteral("success") : QStringLiteral("info"));
            for (const QString& error : result.errors)
                self->addActivity(QStringLiteral("LOG"), error, QStringLiteral("error"));
            if (!result.changed) return;
            if (deleting) {
                self->m_qsl->scheduleAutomaticServices(result.pendingServices);
                self->m_model->removeDeletedIds(result.changedIds);
            } else {
                self->m_model->reloadAfterQslUpdate();
            }
            emit self->logChanged();
            if (deleting) {
                self->m_decoLink.resendSnapshot();
                self->refreshCallInfo();
            }
        }, Qt::QueuedConnection);
    });
    return true;
}

// ── Lavori sul log: modifica in blocco, doppioni ─────────────────────────────

QVariantList DecoLogController::bulkFields() const
{
    auto choice = [](const QString& value, const QString& label) {
        return QVariantMap{{QStringLiteral("value"), value}, {QStringLiteral("label"), label}};
    };
    const QVariantList qsl{choice(QStringLiteral("Y"), tr("Y · yes")), choice(QStringLiteral("N"), tr("N · no")),
                           choice(QStringLiteral("R"), tr("R · requested")), choice(QStringLiteral("Q"), tr("Q · queued")),
                           choice(QStringLiteral("I"), tr("I · ignore"))};
    const QVariantList upload{choice(QStringLiteral("Y"), tr("Y · uploaded")), choice(QStringLiteral("N"), tr("N · not uploaded")),
                              choice(QStringLiteral("M"), tr("M · changed, upload again"))};
    const QVariantList via{choice(QStringLiteral("B"), tr("B · bureau")), choice(QStringLiteral("D"), tr("D · direct")),
                           choice(QStringLiteral("E"), tr("E · electronic"))};
    QVariantList propagation;
    for (const char* p : {"SAT", "EME", "ES", "F2", "TEP", "MS", "TR", "AUR", "RPT", "INTERNET"})
        propagation << choice(QLatin1String(p), QLatin1String(p));
    QVariantList profiles{choice(QStringLiteral("0"), tr("No profile"))};
    for (int i = 0; m_profiles && i < m_profiles->count(); ++i) {
        const QVariantMap p = m_profiles->get(i);
        profiles << choice(p.value(QStringLiteral("id")).toString(), p.value(QStringLiteral("name")).toString());
    }
    auto field = [](const QString& adif, const QString& label, const QVariantList& choices = {}) {
        return QVariantMap{{QStringLiteral("field"), adif}, {QStringLiteral("label"), label},
                           {QStringLiteral("choices"), choices}};
    };
    return {
        // Il locatore di casa per primo: e' quello che manca di piu' dopo un import.
        field(QStringLiteral("MY_GRIDSQUARE"), tr("My locator")),
        field(QStringLiteral("STATION_CALLSIGN"), tr("Station callsign")),
        field(QStringLiteral("OPERATOR"), tr("Operator")),
        field(QStringLiteral("@profile"), tr("Station profile"), profiles),
        field(QStringLiteral("MY_RIG"), tr("My rig")),
        field(QStringLiteral("MY_ANTENNA"), tr("My antenna")),
        field(QStringLiteral("TX_PWR"), tr("Power (W)")),
        field(QStringLiteral("MY_POTA_REF"), tr("My POTA reference")),
        field(QStringLiteral("MY_SOTA_REF"), tr("My SOTA reference")),
        field(QStringLiteral("MY_WWFF_REF"), tr("My WWFF reference")),
        field(QStringLiteral("MY_SIG"), tr("My special activity (MY_SIG)")),
        field(QStringLiteral("MY_SIG_INFO"), tr("My special activity reference (MY_SIG_INFO)")),
        field(QStringLiteral("POTA_REF"), tr("POTA reference")),
        field(QStringLiteral("SOTA_REF"), tr("SOTA reference")),
        field(QStringLiteral("WWFF_REF"), tr("WWFF reference")),
        field(QStringLiteral("IOTA"), tr("IOTA")),
        field(QStringLiteral("STATE"), tr("State / province")),
        field(QStringLiteral("SIG"), tr("Special activity (SIG)")),
        field(QStringLiteral("SIG_INFO"), tr("Special activity reference (SIG_INFO)")),
        field(QStringLiteral("CONTEST_ID"), tr("Contest")),
        field(QStringLiteral("PROP_MODE"), tr("Propagation"), propagation),
        field(QStringLiteral("SAT_NAME"), tr("Satellite")),
        field(QStringLiteral("MODE"), tr("Mode")),
        field(QStringLiteral("SUBMODE"), tr("Submode")),
        field(QStringLiteral("RST_SENT"), tr("RST sent")),
        field(QStringLiteral("RST_RCVD"), tr("RST received")),
        field(QStringLiteral("COMMENT"), tr("Comment")),
        field(QStringLiteral("NOTES"), tr("Notes")),
        field(QStringLiteral("QSL_SENT"), tr("Paper QSL sent"), qsl),
        field(QStringLiteral("QSL_RCVD"), tr("Paper QSL received"), qsl),
        field(QStringLiteral("QSL_SENT_VIA"), tr("Paper QSL via"), via),
        field(QStringLiteral("LOTW_QSL_SENT"), tr("LoTW: sent"), qsl),
        field(QStringLiteral("EQSL_QSL_SENT"), tr("eQSL: sent"), qsl),
        field(QStringLiteral("QRZCOM_QSO_UPLOAD_STATUS"), tr("QRZ.com: uploaded"), upload),
        field(QStringLiteral("CLUBLOG_QSO_UPLOAD_STATUS"), tr("Club Log: uploaded"), upload),
        field(QStringLiteral("HRDLOG_QSO_UPLOAD_STATUS"), tr("HRDLog: uploaded"), upload),
    };
}

void DecoLogController::bulkEdit(const QVariantList& ids, const QString& field, const QString& value, bool onlyEmpty)
{
    QList<qint64> list;
    for (const QVariant& v : ids) {
        if (v.toLongLong() > 0)
            list << v.toLongLong();
    }
    if (list.isEmpty() || field.trimmed().isEmpty()) {
        emit bulkEditFinished(0,0,0,tr("Select QSO and a field first."));
        return;
    }
    if (m_bulkProgress >= 0) {
        addActivity(QStringLiteral("LOG"), tr("A change on many QSO is already running: wait for it to finish."),
                    QStringLiteral("warning"));
        emit bulkEditFinished(0,0,int(list.size()),tr("A change on many QSO is already running: wait for it to finish."));
        return;
    }
    const QString dbPath = m_db.path();
    const QStringList automaticServices = m_qsl->enabledAutomaticServices();
    // Un log di prova in memoria non si apre da un altro filo.
    if (dbPath.isEmpty() || dbPath == QLatin1String(":memory:")) {
        finishBulk(field, value, m_db.bulkEdit(list, field, value, onlyEmpty, {}, automaticServices));
        return;
    }
    m_bulkProgress = 0;
    emit bulkChanged();
    QPointer<DecoLogController> self(this);
    const auto incomingWrite = m_incomingWriteActive;
    m_importPool.start([self, incomingWrite, dbPath, list, field, value, onlyEmpty, automaticServices] {
        LogDatabase db;
        BulkEditResult result;
        if (!db.open(dbPath)) {
            result.failed = int(list.size());
            result.errors << db.lastError();
        } else {
            result = db.bulkEdit(list, field, value, onlyEmpty, [self, incomingWrite](int done, int total) {
                const double progress = total > 0 ? double(done) / total : 1.0;
                QMetaObject::invokeMethod(
                    self.data(), [self, progress] {
                        if (!self)
                            return;
                        self->m_bulkProgress = progress;
                        emit self->bulkChanged();
                    },
                    Qt::QueuedConnection);
                // The batch transaction has committed at this point. Let an
                // incoming QSO acquire SQLite's writer lock before the next batch.
                if (done < total)
                    while (incomingWrite->load(std::memory_order_acquire)) QThread::msleep(2);
            }, automaticServices);
        }
        QMetaObject::invokeMethod(
            self.data(), [self, dbPath, field, value, result] {
                if (!self) return;
                if (!self->m_db.isOpen() || self->m_db.path() != dbPath) {
                    self->m_bulkProgress = -1;
                    emit self->bulkChanged();
                    self->addActivity(QStringLiteral("LOG"),
                        self->tr("A background log change finished on a log that is no longer open"),
                        QStringLiteral("warning"));
                    emit self->bulkEditFinished(0,0,0,self->tr("The open log changed. Check the original log for the result."));
                    return;
                }
                self->finishBulk(field, value, result);
            },
            Qt::QueuedConnection);
    });
}

void DecoLogController::finishBulk(const QString& field, const QString& value, const BulkEditResult& r)
{
    m_bulkProgress = -1;
    emit bulkChanged();
    QString label = field;
    QString shown = value.trimmed().isEmpty() ? tr("(empty)") : value.trimmed();
    for (const QVariant& f : bulkFields()) {
        const QVariantMap m = f.toMap();
        if (m.value(QStringLiteral("field")).toString() != field)
            continue;
        label = m.value(QStringLiteral("label")).toString();
        for (const QVariant& c : m.value(QStringLiteral("choices")).toList()) {
            if (c.toMap().value(QStringLiteral("value")).toString() == value.trimmed())
                shown = c.toMap().value(QStringLiteral("label")).toString();
        }
    }
    addActivity(QStringLiteral("LOG"),
                tr("%1 → %2 on %3 QSO (%4 unchanged, %5 failed)").arg(label, shown).arg(r.changed).arg(r.unchanged).arg(r.failed),
                r.failed > 0 ? QStringLiteral("warning") : r.changed > 0 ? QStringLiteral("success") : QStringLiteral("info"));
    for (const QString& e : r.errors)
        addActivity(QStringLiteral("LOG"), e, QStringLiteral("error"));
    emit bulkEditFinished(r.changed,r.unchanged,r.failed,r.errors.isEmpty() ? QString() : r.errors.first());
    if (r.changed == 0)
        return;
    // Remote edits were queued with each committed batch in the worker.
    // Wake only services that have an edited contact actually pending.
    m_qsl->scheduleAutomaticServices(r.pendingServices);
    timed(tr("reloading the log table"), [this] { m_model->reloadAfterQslUpdate(); });
    m_awardsDirty = m_globalAwardsDirty = true;
    emit awardsChanged();
    emit logChanged();
    m_decoLink.resendSnapshot();
    refreshCallInfo();
}

namespace {

// I gruppi di doppioni come li mostra la finestra, con quello che conviene
// tenere: il piu' confermato, poi quello con piu' campi, poi il primo.
QVariantList describeDuplicates(const LogDatabase& db, int windowSeconds, bool* limited, QString* error)
{
    constexpr int kLimit = 2000;
    const QList<QList<qint64>> groups = db.duplicateGroups(windowSeconds, kLimit, error);
    if (error && !error->isEmpty()) return {};
    if (limited)
        *limited = groups.size() >= kLimit;
    QVariantList out;
    for (const QList<qint64>& group : groups) {
        QVariantList rows;
        qint64 keep = 0;
        int best = -1;
        for (const qint64 id : group) {
            const auto r = db.record(id);
            const auto m = db.meta(id);
            const QString fingerprint=db.mergeReviewFingerprint(id);
            if (!r || !m || m->deleted || fingerprint.isEmpty()) {
                if (error) *error=QStringLiteral("Cannot review QSO #%1; search again").arg(id);
                return {};
            }
            QStringList confirmed;
            if (r->value(QStringLiteral("LOTW_QSL_RCVD")) == QLatin1String("Y"))
                confirmed << QStringLiteral("LoTW");
            if (r->value(QStringLiteral("EQSL_QSL_RCVD")) == QLatin1String("Y"))
                confirmed << QStringLiteral("eQSL");
            if (r->value(QStringLiteral("QRZCOM_QSO_DOWNLOAD_STATUS")) == QLatin1String("Y"))
                confirmed << QStringLiteral("QRZ");
            if (r->value(QStringLiteral("QSL_RCVD")) == QLatin1String("Y"))
                confirmed << QStringLiteral("QSL");
            const int fields = int(r->fields().size());
            const int score = int(confirmed.size()) * 1000 + fields;
            if (score > best) {
                best = score;
                keep = id;
            }
            const QString date = r->value(QStringLiteral("QSO_DATE"));
            const QString time = r->value(QStringLiteral("TIME_ON")).leftJustified(6, QLatin1Char('0'));
            const QString submode = r->value(QStringLiteral("SUBMODE"));
            rows << QVariantMap{
                {QStringLiteral("id"), id},
                {QStringLiteral("fingerprint"), fingerprint},
                {QStringLiteral("call"), r->value(QStringLiteral("CALL"))},
                {QStringLiteral("when"), QStringLiteral("%1-%2-%3 %4:%5:%6")
                                             .arg(date.mid(0, 4), date.mid(4, 2), date.mid(6, 2), time.mid(0, 2),
                                                  time.mid(2, 2), time.mid(4, 2))},
                {QStringLiteral("band"), r->value(QStringLiteral("BAND"))},
                {QStringLiteral("mode"), submode.isEmpty() ? r->value(QStringLiteral("MODE")) : submode},
                {QStringLiteral("freq"), r->value(QStringLiteral("FREQ"))},
                {QStringLiteral("source"), m->sourceApp.isEmpty() ? m->source : m->sourceApp},
                {QStringLiteral("confirmed"), confirmed.join(QLatin1Char(' '))},
                {QStringLiteral("fields"), fields},
            };
        }
        if (rows.size() > 1)
            out << QVariantMap{{QStringLiteral("keep"), keep}, {QStringLiteral("rows"), rows}};
    }
    return out;
}

} // namespace

void DecoLogController::findDuplicates(int windowMinutes)
{
    if (m_duplicates.value(QStringLiteral("busy")).toBool() || m_bulkProgress >= 0)
        return;
    m_duplicatesOrigin.reset(); m_duplicatesGeneration=m_db.openGeneration();
    m_duplicatesLogVersion=m_logVersion; m_duplicatesDataVersion=m_db.dataVersion();
    const QString dbPath = m_db.path();
    if (!dbPath.isEmpty() && dbPath!=QLatin1String(":memory:")) m_duplicatesOrigin=m_db.sessionToken();
    if (!m_db.isOpen() || m_duplicatesDataVersion<0 || (!dbPath.isEmpty() && dbPath!=QLatin1String(":memory:") && !m_duplicatesOrigin)) {
        m_duplicates={{QStringLiteral("error"),tr("Cannot verify the open log; reopen it and search again")}}; emit duplicatesChanged(); return;
    }
    const int minutes = std::clamp(windowMinutes, 1, 24 * 60);
    m_duplicates = {{QStringLiteral("busy"), true}, {QStringLiteral("windowMinutes"), minutes},
                    {QStringLiteral("groups"), QVariantList{}}};
    emit duplicatesChanged();
    const auto origin=m_duplicatesOrigin; const auto generation=m_duplicatesGeneration;
    const auto version=m_duplicatesLogVersion; const auto dataVersion=m_duplicatesDataVersion;
    auto done = [this, minutes, origin, generation, version, dataVersion](const QVariantList& groups, bool limited, const QString& error) {
        const bool stale=!m_db.isOpen() || m_db.openGeneration()!=generation || m_logVersion!=version || m_db.dataVersion()!=dataVersion ||
            (origin && !m_db.matchesSessionToken(*origin));
        const QString finalError=stale ? tr("The log changed during the search; search again") : error;
        m_duplicates = {{QStringLiteral("busy"), false}, {QStringLiteral("windowMinutes"), minutes},
                        {QStringLiteral("searched"), finalError.isEmpty()}, {QStringLiteral("limited"), limited}, {QStringLiteral("error"), finalError},
                        {QStringLiteral("groups"), finalError.isEmpty()?groups:QVariantList{}}};
        emit duplicatesChanged();
    };
    if (dbPath.isEmpty() || dbPath == QLatin1String(":memory:")) {
        bool limited = false;
        QString error;
        const QVariantList groups = describeDuplicates(m_db, minutes * 60, &limited, &error);
        done(groups, limited, error);
        return;
    }
    // Su un milione di QSO si legge tutto il log: su un altro filo.
    QPointer<DecoLogController> self(this);
    m_importPool.start([self, dbPath, minutes, done, origin] {
        LogDatabase db;
        QVariantList groups;
        bool limited = false;
        QString error;
        if (!db.openReadOnly(dbPath)) error=db.lastError();
        else if (!origin || db.identity()!=origin->identity || db.openFileIdentity()!=origin->fileIdentity || !db.fileIdentityMatchesOpen())
            error=QStringLiteral("Log identity changed; search again");
        else if (!db.connection().transaction()) error=db.connection().lastError().text();
        else { groups=describeDuplicates(db, minutes * 60, &limited, &error); db.connection().rollback(); }
        QMetaObject::invokeMethod(
            self.data(), [self, groups, limited, error, done] {
                if (self)
                    done(groups, limited, error);
            },
            Qt::QueuedConnection);
    });
}

namespace {
QList<MergeGroup> mergeGroups(const QVariantList& groups, const QVariantList& reviewed)
{
    QList<MergeGroup> out;
    QSet<qint64> used;
    for (const QVariant& g : groups) {
        const QVariantMap m = g.toMap();
        MergeGroup group;
        group.keep = m.value(QStringLiteral("keep")).toLongLong();
        QSet<qint64> selected;
        for (const QVariant& v : m.value(QStringLiteral("ids")).toList()) {
            const qint64 id=v.toLongLong();
            if (id<=0 || selected.contains(id) || used.contains(id)) return {};
            selected.insert(id); if (id!=group.keep) group.others << id;
        }
        if (!selected.contains(group.keep) || group.others.isEmpty()) return {};
        bool matched=false;
        for (const auto& candidate:reviewed) {
            QSet<qint64> ids; QHash<qint64,QString> fingerprints;
            for (const auto& item:candidate.toMap().value(QStringLiteral("rows")).toList()) {
                const auto row=item.toMap(); const qint64 id=row.value(QStringLiteral("id")).toLongLong();
                ids.insert(id); fingerprints.insert(id,row.value(QStringLiteral("fingerprint")).toString());
            }
            if (ids!=selected) continue;
            for (const auto& fingerprint:fingerprints) if (fingerprint.isEmpty()) return {};
            group.expectedFingerprints=fingerprints; matched=true; break;
        }
        if (!matched) return {};
        used.unite(selected); out << group;
    }
    return out;
}
} // namespace

int DecoLogController::finishMergeBatch(const MergeBatchResult& result)
{
    for (const QString& e : result.errors)
        addActivity(QStringLiteral("LOG"), e, QStringLiteral("error"));
    if (result.failed) {
        m_duplicates[QStringLiteral("error")]=tr("Some duplicate groups could not be merged; search and review again");
        m_duplicates[QStringLiteral("searched")]=false;
        m_duplicates[QStringLiteral("groups")]=QVariantList{};
        emit duplicatesChanged();
    }
    if (result.keptIds.isEmpty()) {
        if (result.failed)
            addActivity(QStringLiteral("LOG"), tr("Could not merge %1 duplicate group(s)").arg(result.failed),
                        QStringLiteral("warning"));
        return 0;
    }
    m_qsl->scheduleAutomaticServices(result.pendingServices);
    const QSet<qint64> removed(result.removedIds.cbegin(), result.removedIds.cend());
    QVariantList left;
    for (const QVariant& g : m_duplicates.value(QStringLiteral("groups")).toList()) {
        bool merged = false;
        for (const QVariant& row : g.toMap().value(QStringLiteral("rows")).toList())
            merged |= removed.contains(row.toMap().value(QStringLiteral("id")).toLongLong());
        if (!merged) left << g;
    }
    m_duplicates[QStringLiteral("groups")] = left;
    emit duplicatesChanged();
    addActivity(QStringLiteral("LOG"),
                tr("Merged %1 group(s) of duplicates: %2 QSO deleted (kept in history); %3 failed")
                    .arg(result.keptIds.size()).arg(result.removedIds.size()).arg(result.failed),
                result.failed ? QStringLiteral("warning") : QStringLiteral("success"));
    m_model->removeDeletedIds(result.removedIds);
    m_awardsDirty = m_globalAwardsDirty = true;
    emit awardsChanged();
    emit logChanged();
    m_decoLink.resendSnapshot();
    refreshCallInfo();
    return int(result.keptIds.size());
}

int DecoLogController::mergeDuplicates(const QVariantList& groups)
{
    if (m_bulkProgress >= 0 || !m_db.isOpen()) return 0;
    if (!m_duplicates.value(QStringLiteral("searched")).toBool() || m_db.openGeneration()!=m_duplicatesGeneration ||
        m_logVersion!=m_duplicatesLogVersion || m_db.dataVersion()!=m_duplicatesDataVersion ||
        (m_duplicatesOrigin && !m_db.matchesSessionToken(*m_duplicatesOrigin))) return 0;
    const auto reviewed=mergeGroups(groups,m_duplicates.value(QStringLiteral("groups")).toList());
    if (reviewed.isEmpty()) return 0;
    return finishMergeBatch(m_db.mergeBatch(reviewed, m_qsl->enabledAutomaticServices()));
}

bool DecoLogController::mergeDuplicatesAsync(const QVariantList& values)
{
    if (m_bulkProgress >= 0 || m_duplicates.value(QStringLiteral("busy")).toBool()) return false;
    if (!m_db.isOpen() || !m_duplicates.value(QStringLiteral("searched")).toBool() ||
        m_db.openGeneration()!=m_duplicatesGeneration || m_logVersion!=m_duplicatesLogVersion ||
        m_db.dataVersion()!=m_duplicatesDataVersion || (m_duplicatesOrigin && !m_db.matchesSessionToken(*m_duplicatesOrigin))) {
        m_duplicates[QStringLiteral("error")]=tr("The log changed after review; search again");
        m_duplicates[QStringLiteral("searched")]=false; m_duplicates[QStringLiteral("groups")]=QVariantList{};
        emit duplicatesChanged(); return false;
    }
    const QList<MergeGroup> groups = mergeGroups(values,m_duplicates.value(QStringLiteral("groups")).toList());
    if (groups.isEmpty()) return false;
    const QString path = m_db.path();
    if (path.isEmpty() || path == QLatin1String(":memory:")) {
        mergeDuplicates(values);
        return true;
    }
    const QStringList automatic = m_qsl->enabledAutomaticServices();
    m_bulkProgress = 0;
    m_duplicates[QStringLiteral("merging")] = true;
    emit bulkChanged();
    emit duplicatesChanged();
    QPointer<DecoLogController> self(this);
    const auto origin=m_duplicatesOrigin;
    m_importPool.start([self, path, groups, automatic, origin] {
        LogDatabase db;
        MergeBatchResult result;
        if (!db.open(path)) {
            result.failed = int(groups.size());
            result.errors << db.lastError();
        } else if (!origin || db.identity()!=origin->identity || db.openFileIdentity()!=origin->fileIdentity || !db.fileIdentityMatchesOpen()) {
            result.failed=int(groups.size()); result.errors << QStringLiteral("Log identity changed; search again");
        } else {
            int lastPercent = -1;
            result = db.mergeBatch(groups, automatic, [self, &lastPercent](int done, int total) {
                const int percent = total ? done * 100 / total : 100;
                if (percent == lastPercent) return;
                lastPercent = percent;
                if (!self) return;
                QMetaObject::invokeMethod(self.data(), [self, percent] {
                    if (!self) return;
                    self->m_bulkProgress = percent / 100.0;
                    emit self->bulkChanged();
                }, Qt::QueuedConnection);
            });
        }
        if (!self) return;
        QMetaObject::invokeMethod(self.data(), [self, path, result, origin] {
            if (!self) return;
            self->m_bulkProgress = -1;
            self->m_duplicates[QStringLiteral("merging")] = false;
            emit self->bulkChanged();
            emit self->duplicatesChanged();
            if (!origin || !self->m_db.matchesSessionToken(*origin)) {
                self->addActivity(QStringLiteral("LOG"),
                                  tr("A background log change finished on a log that is no longer open"),
                                  QStringLiteral("warning"));
                return;
            }
            self->finishMergeBatch(result);
        }, Qt::QueuedConnection);
    });
    return true;
}

void DecoLogController::clearDuplicates()
{
    if (m_duplicates.value(QStringLiteral("busy")).toBool() || m_bulkProgress >= 0)
        return;
    m_duplicates.clear();
    emit duplicatesChanged();
}

QVariantList DecoLogController::dxccInLog() const
{
    decolog::StartupSpan trace("DecoLogController::dxccInLog");
    QVariantList out;
    for (const auto& row : m_db.countByDxcc()) {
        const int dxcc = row.key.toInt();
        out << QVariantMap{{QStringLiteral("dxcc"), dxcc},
                           {QStringLiteral("name"), m_countries.nameFor(dxcc)},
                           {QStringLiteral("count"), row.count}};
    }
    return out;
}

// ── Import, export, backup ────────────────────────────────────────────────────

void DecoLogController::importAdif(const QUrl& url)
{
    importAdifWithOptions(url,false);
}

void DecoLogController::importAdifKeepingPossibleDuplicates(const QUrl& url)
{
    importAdifWithOptions(url,true);
}

void DecoLogController::importAdifWithOptions(const QUrl& url, bool keepPossibleDuplicates)
{
    const QString path = url.isLocalFile() ? url.toLocalFile() : url.toString();
    const bool reviewed = m_importPreviewFile == url && !m_importPreviewAdif.isEmpty();
    if (keepPossibleDuplicates && !reviewed) {
        addActivity(QStringLiteral("IMPORT"), tr("Preview the import again before keeping possible duplicates."), QStringLiteral("warning"));
        return;
    }
    if (reviewed && (m_importPreviewLogPath != m_db.path() || m_importPreviewIdentity != m_db.identity() || m_importPreviewLogGeneration != m_db.openGeneration()
        || m_importPreviewFileIdentity.isEmpty() || m_importPreviewFileIdentity != m_db.openFileIdentity() || !m_db.fileIdentityMatchesOpen()
        || m_importPreviewDataVersion < 0 || m_db.dataVersion() != m_importPreviewDataVersion
        || m_importPreviewConnectionChanges < 0 || m_db.connectionChanges() != m_importPreviewConnectionChanges
        || m_importPreviewLogVersion != m_logVersion
        || m_importPreviewProfile != (m_profiles ? m_profiles->activeProfileId() : 0))) {
        addActivity(QStringLiteral("IMPORT"), tr("Logbook or station changed; preview the import again"), QStringLiteral("warning"));
        return;
    }
    if (m_importProgress >= 0) {
        addActivity(QStringLiteral("IMPORT"), tr("An import is already running: wait for it to finish."),
                    QStringLiteral("warning"));
        return;
    }
    if (!reviewed) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            addActivity(QStringLiteral("IMPORT"), tr("Cannot read %1: %2").arg(path, file.errorString()), QStringLiteral("error"));
            return;
        }
    }
    const QByteArray reviewedAdif=reviewed ? m_importPreviewAdif : QByteArray();
    m_importPreviewAdif.clear(); m_importPreviewFile=QUrl();
    const qint64 profile = m_profiles ? m_profiles->activeProfileId() : 0;
    const qint64 startedAt = QDateTime::currentMSecsSinceEpoch();
    const QString dbPath = m_db.path(), dbIdentity=m_db.identity();
    const QByteArray dbFileIdentity=m_db.openFileIdentity(); const quint64 dbGeneration=m_db.openGeneration();
    // Un log di prova in memoria non si apre da un altro filo: li' si importa qui.
    if (dbPath.isEmpty() || dbPath == QLatin1String(":memory:")) {
        QString error;
        const QByteArray adif = reviewed ? reviewedAdif : migration::asAdif(path, &error);
        ImportResult result = adif.isEmpty() ? ImportResult{} : m_db.importAdif(adif, QStringLiteral("import"), profile,{},1000,{},keepPossibleDuplicates);
        if (adif.isEmpty()) {
            result.invalid = 1;
            result.errors << error;
        }
        finishImport(path, result);
        recordUiLatency(QStringLiteral("import.adif"), QDateTime::currentMSecsSinceEpoch() - startedAt);
        return;
    }

    // Su un altro filo, con una connessione sua, a blocchi di mille QSO: il
    // programma resta vivo, e i QSO che arrivano dalla radio passano fra un
    // blocco e l'altro.
    m_importProgress = 0;
    emit importChanged();
    addActivity(QStringLiteral("IMPORT"), tr("Importing %1…").arg(QFileInfo(path).fileName()));
    const int digital = m_db.dedupWindowSeconds(false);
    const int manual = m_db.dedupWindowSeconds(true);
    QPointer<DecoLogController> self(this);
    m_importPool.start([self, path, dbPath, dbIdentity, dbFileIdentity, dbGeneration, reviewedAdif, profile, digital, manual, startedAt, keepPossibleDuplicates] {
        ImportResult result;
        // ADIF com'e'; un CSV o un database di N1MM convertiti prima.
        QString readError;
        const QByteArray adif = reviewedAdif.isEmpty() ? migration::asAdif(path, &readError) : reviewedAdif;
        LogDatabase db;
        if (adif.isEmpty() || !db.openExistingReadWrite(dbPath)) {
            result.invalid = 1;
            result.errors << (adif.isEmpty() ? readError : db.lastError());
        } else if (dbIdentity.isEmpty() || dbFileIdentity.isEmpty() || db.identity()!=dbIdentity || db.openFileIdentity()!=dbFileIdentity || !db.fileIdentityMatchesOpen()) {
            result.invalid=1; result.errors << tr("Log identity changed; import cancelled.");
        } else {
            db.setDedupWindows(digital, manual);
            int lastPercent = -1;
            result = db.importAdif(adif, QStringLiteral("import"), profile,
                                   [self, &lastPercent](int done, int total) {
                                       const int percent = total > 0 ? done * 100 / total : 100;
                                       if (percent == lastPercent)
                                           return;
                                       lastPercent = percent;
                                       QMetaObject::invokeMethod(
                                           self.data(), [self, percent] {
                                               if (!self)
                                                   return;
                                               self->m_importProgress = percent / 100.0;
                                               emit self->importChanged();
                                           },
                                           Qt::QueuedConnection);
                                   },
                                   1000, {}, keepPossibleDuplicates, dbFileIdentity);
        }
        QMetaObject::invokeMethod(
            self.data(), [self, path, dbPath, dbIdentity, dbFileIdentity, dbGeneration, result, startedAt] {
                if (self) {
                    self->recordUiLatency(QStringLiteral("import.adif"),
                                          QDateTime::currentMSecsSinceEpoch() - startedAt);
                    if (!self->m_db.isOpen() || self->m_db.path() != dbPath || self->m_db.identity()!=dbIdentity || self->m_db.openFileIdentity()!=dbFileIdentity || self->m_db.openGeneration()!=dbGeneration || !self->m_db.fileIdentityMatchesOpen()) {
                        self->m_importProgress = -1;
                        emit self->importChanged();
                        self->addActivity(QStringLiteral("IMPORT"),
                                          tr("Import finished on a different or replaced log: %1. %2 QSO saved, %3 duplicates, %4 rejected. Review the original log before retrying.")
                                              .arg(dbPath).arg(result.inserted).arg(result.duplicates).arg(result.invalid),
                                          QStringLiteral("warning"));
                        for (const QString& error : result.errors)
                            self->addActivity(QStringLiteral("IMPORT"), QStringLiteral("  ") + error, QStringLiteral("warning"));
                        return;
                    }
                    self->finishImport(path, result);
                }
            },
            Qt::QueuedConnection);
    });
}

static QVariantMap makeImportPreview(const QUrl& url, LogDatabase& sourceDb, QByteArray* snapshot, const std::shared_ptr<std::atomic_bool>& cancel)
{
    const QString path = url.isLocalFile() ? url.toLocalFile() : url.toString();
    QFile file(path);
    QVariantMap out{{QStringLiteral("path"), path}, {QStringLiteral("ok"), false}};
    if (!file.open(QIODevice::ReadOnly)) {
        out.insert(QStringLiteral("error"), file.errorString());
        return out;
    }
    QString error;
    QString kind;
    const QByteArray adif = migration::asAdif(path, &error, &kind);
    if (adif.isEmpty()) {
        out.insert(QStringLiteral("error"), error);
        return out;
    }
    const AdifDocument doc = adif::parse(adif);
    if (doc.invalidFieldLength || doc.unterminatedTag) {
        out.insert(QStringLiteral("error"),QCoreApplication::translate("LogDatabase", "ADIF contains an invalid field length or incomplete tag; review the source before importing."));
        return out;
    }
    if (doc.conflictingRecordFields) {
        out.insert(QStringLiteral("error"),QCoreApplication::translate("LogDatabase", "ADIF record %1 has conflicting values for repeated field %2; review the source before importing.").arg(doc.firstConflictingRecord).arg(doc.firstConflictingField));
        return out;
    }
    if (doc.records.isEmpty()) {
        out.insert(QStringLiteral("error"), QObject::tr("No valid QSO records found in this file"));
        return out;
    }
    int missingUtc = 0;
    int qsl = 0;
    int csvUnmappedRecords=0;
    QSet<QString> csvUnmappedColumns;
    int n1mmUnmappedRecords=0;
    QSet<QString> n1mmUnmappedColumns;
    QSet<QString> extra;
    QMap<QString, int> mappedFields;
    const QSet<QString> known{QStringLiteral("CALL"), QStringLiteral("QSO_DATE"), QStringLiteral("TIME_ON"),
                              QStringLiteral("BAND"), QStringLiteral("MODE"), QStringLiteral("SUBMODE"),
                              QStringLiteral("LOTW_QSL_RCVD"), QStringLiteral("EQSL_QSL_RCVD"),
                              QStringLiteral("QSL_RCVD"), QStringLiteral("QSL_VIA"), QStringLiteral("DXCC"),
                              QStringLiteral("CQZ"), QStringLiteral("STATE"), QStringLiteral("GRIDSQUARE"),
                              QStringLiteral("RST_SENT"), QStringLiteral("RST_RCVD"), QStringLiteral("NAME"),
                              QStringLiteral("QTH"), QStringLiteral("COMMENT"), QStringLiteral("NOTES")};
    for (const AdifRecord& record : doc.records) {
        if (kind==QLatin1String("n1mm") && record.contains(QStringLiteral("APP_DECOLOG_N1MM_UNMAPPED_V1"))) {
            ++n1mmUnmappedRecords;
            const auto values=QJsonDocument::fromJson(record.value(QStringLiteral("APP_DECOLOG_N1MM_UNMAPPED_V1")).toUtf8()).array();
            for (const auto& value : values) {
                const auto entry=value.toObject(); const int column=entry.value(QStringLiteral("column")).toInt();
                const QString name=entry.value(QStringLiteral("name")).toString().left(120);
                if (column>0 && n1mmUnmappedColumns.size()<100)
                    n1mmUnmappedColumns.insert(QStringLiteral("%1: %2").arg(column).arg(name.isEmpty() ? QStringLiteral("—") : name));
            }
        }
        if (kind==QLatin1String("csv") && record.contains(QStringLiteral("APP_DECOLOG_CSV_UNMAPPED_V1"))) {
            ++csvUnmappedRecords;
            const auto values=QJsonDocument::fromJson(record.value(QStringLiteral("APP_DECOLOG_CSV_UNMAPPED_V1")).toUtf8()).array();
            for (const auto& value : values) {
                const auto entry=value.toObject(); const int column=entry.value(QStringLiteral("column")).toInt();
                const QString header=entry.value(QStringLiteral("header")).toString().left(120);
                if (column>0 && csvUnmappedColumns.size()<100)
                    csvUnmappedColumns.insert(QStringLiteral("%1: %2").arg(column).arg(header.isEmpty() ? QStringLiteral("—") : header));
            }
        }
        if (!record.contains(QStringLiteral("QSO_DATE")) || !record.contains(QStringLiteral("TIME_ON")))
            ++missingUtc;
        for (const AdifField& field : record.fields())
            if (!known.contains(field.name))
                extra.insert(field.name);
        AdifRecord mapped = record;
        migration::mapProgramFields(mapped);
        if (mapped.contains(QStringLiteral("LOTW_QSL_RCVD")) || mapped.contains(QStringLiteral("EQSL_QSL_RCVD"))
            || mapped.contains(QStringLiteral("QSL_RCVD")) || mapped.contains(QStringLiteral("CARD_QSL_RCVD"))
            || mapped.contains(QStringLiteral("QRZCOM_QSO_DOWNLOAD_STATUS")))
            ++qsl;
        const QList<QPair<QString, QString>> mappings{
            {QStringLiteral("APP_QRZLOG_STATUS"), QStringLiteral("QRZCOM_QSO_DOWNLOAD_STATUS")},
            {QStringLiteral("APP_QRZLOG_QSLDATE"), QStringLiteral("QRZCOM_QSO_DOWNLOAD_DATE")},
            {QStringLiteral("APP_EQSL_QSL_RCVD"), QStringLiteral("EQSL_QSL_RCVD")}};
        for (const auto& mapping : mappings)
            if (mapped.value(mapping.second) != record.value(mapping.second))
                ++mappedFields[mapping.first + QStringLiteral(" -> ") + mapping.second];
    }
    out.insert(QStringLiteral("ok"), true);
    out.insert(QStringLiteral("kind"), kind);
    out.insert(QStringLiteral("read"), doc.records.size());
    out.insert(QStringLiteral("unterminatedRecord"), doc.unterminatedRecord);
    out.insert(QStringLiteral("missingUtc"), missingUtc);
    out.insert(QStringLiteral("qslRecords"), qsl);
    out.insert(QStringLiteral("csvUnmappedRecords"),csvUnmappedRecords);
    QStringList unmappedSummary=csvUnmappedColumns.values(); unmappedSummary.sort();
    out.insert(QStringLiteral("csvUnmappedColumns"),unmappedSummary);
    out.insert(QStringLiteral("n1mmUnmappedRecords"),n1mmUnmappedRecords);
    QStringList n1mmSummary=n1mmUnmappedColumns.values(); n1mmSummary.sort();
    out.insert(QStringLiteral("n1mmUnmappedColumns"),n1mmSummary);
    QStringList extraFields = extra.values();
    extraFields.sort();
    out.insert(QStringLiteral("extraFields"), extraFields);
    QStringList mappingSummary;
    for (auto it = mappedFields.cbegin(); it != mappedFields.cend(); ++it)
        mappingSummary << QStringLiteral("%1: %2").arg(it.key()).arg(it.value());
    out.insert(QStringLiteral("mappedFields"), mappingSummary);

    // Dry-run against a private in-memory copy of the current log.  This gives
    // the operator a before/after comparison without writing the real log.
    ImportResult estimate;
    if (!migration::estimateImport(sourceDb,adif,&estimate,&error,[cancel] { return cancel->load(); })) {
        out.insert(QStringLiteral("ok"),false); out.insert(QStringLiteral("error"),QObject::tr("Cannot estimate this import: %1").arg(error)); return out;
    }
    out.insert(QStringLiteral("estimatedInserted"), estimate.inserted);
    out.insert(QStringLiteral("estimatedDuplicates"), estimate.duplicates);
    out.insert(QStringLiteral("estimatedInvalid"), estimate.invalid);
    if (snapshot) *snapshot=adif;
    return out;
}

void DecoLogController::cancelImportPreview()
{
    if (m_importPreviewCancel) m_importPreviewCancel->store(true);
    m_importPreviewCancel.reset();
    ++m_importPreviewGeneration; m_importPreviewFile=QUrl(); m_importPreviewAdif.clear(); m_importPreviewIdentity.clear(); m_importPreviewFileIdentity.clear(); m_importPreviewDataVersion=-1; m_importPreviewConnectionChanges=-1;
    if (m_importPreviewBusy) { m_importPreviewBusy=false; emit importChanged(); }
}

void DecoLogController::previewImport(const QUrl& url, bool fromClubLog, const QString& stationCall)
{
    if (m_importPreviewCancel) m_importPreviewCancel->store(true);
    const auto cancel=std::make_shared<std::atomic_bool>(false); m_importPreviewCancel=cancel;
    const QString dbPath = m_db.path(), dbIdentity=m_db.identity(); const QByteArray dbFileIdentity=m_db.openFileIdentity(); const quint64 dbGeneration=m_db.openGeneration(); const qint64 dataVersion=m_db.dataVersion(), connectionChanges=m_db.connectionChanges();
    const int digital = m_db.dedupWindowSeconds(false);
    const int manual = m_db.dedupWindowSeconds(true);
    const quint64 generation = ++m_importPreviewGeneration;
    const quint64 logVersion = m_logVersion;
    const qint64 profile = m_profiles ? m_profiles->activeProfileId() : 0;
    m_importPreviewFile = QUrl(); m_importPreviewAdif.clear(); m_importPreviewIdentity.clear(); m_importPreviewFileIdentity.clear(); m_importPreviewDataVersion=-1; m_importPreviewConnectionChanges=-1;
    m_importPreviewBusy=true; emit importChanged();
    QPointer<DecoLogController> self(this);
    m_importPool.start([self, url, dbPath, dbIdentity, dbFileIdentity, dbGeneration, dataVersion, connectionChanges, digital, manual, generation, logVersion, profile, fromClubLog, stationCall, cancel] {
        QVariantMap result;
        QByteArray snapshot;
        if (cancel->load()) return;
        LogDatabase db;
        if (dbPath.isEmpty() || dbIdentity.isEmpty() || dbFileIdentity.isEmpty() || dataVersion<0 || connectionChanges<0 || dbPath == QLatin1String(":memory:") || !db.openExistingReadWrite(dbPath) || db.identity()!=dbIdentity || db.openFileIdentity()!=dbFileIdentity || !db.fileIdentityMatchesOpen()) {
            result = {{QStringLiteral("ok"), false}, {QStringLiteral("error"), QObject::tr("Cannot open logbook for preview")}};
        } else {
            db.setDedupWindows(digital, manual);
            bool valid = true;
            QString error;
            if (fromClubLog) {
                if (cancel->load()) return;
                QFile input(url.toLocalFile());
                if (!input.open(QIODevice::ReadOnly)) valid = false;
                const auto prepared = valid ? prepareClubLogDownload(input.readAll(), stationCall) : ClubLogDownloadResult{};
                const QByteArray converted = prepared.adif;
                input.close();
                valid = !converted.isEmpty();
                if (!valid) {
                    using Error = ClubLogDownloadResult::Error;
                    if (prepared.error == Error::StationMismatch)
                        error = QObject::tr("Club Log download contains a different station callsign; nothing was imported");
                    else if (prepared.error == Error::InvalidRemoteId)
                        error = QObject::tr("Club Log download contains an invalid remote QSO identifier; nothing was imported");
                    else
                        error = QObject::tr("Club Log returned an empty or unrecognised ADIF download; nothing was imported");
                }
                if (valid) {
                    if (cancel->load()) return;
                    QSaveFile output(url.toLocalFile());
                    valid = output.open(QIODevice::WriteOnly) && output.write(converted) == converted.size() && output.commit();
                    if (!valid) error = QObject::tr("Cannot prepare the temporary Club Log download for preview");
                }
            }
            result = valid ? makeImportPreview(url, db, &snapshot, cancel)
                           : QVariantMap{{QStringLiteral("ok"), false}, {QStringLiteral("error"), error}};
        }
        if (!self || cancel->load()) return;
        QMetaObject::invokeMethod(self.data(), [self, url, dbPath, dbIdentity, dbFileIdentity, dbGeneration, dataVersion, connectionChanges, generation, logVersion, profile, result, snapshot] {
            if (!self || generation != self->m_importPreviewGeneration) return;
            self->m_importPreviewCancel.reset(); self->m_importPreviewBusy=false; emit self->importChanged();
            if (self->m_db.path() != dbPath || self->m_db.identity()!=dbIdentity || self->m_db.openFileIdentity()!=dbFileIdentity || !self->m_db.fileIdentityMatchesOpen() || self->m_db.openGeneration()!=dbGeneration || self->m_db.dataVersion()!=dataVersion || self->m_db.connectionChanges()!=connectionChanges || self->m_logVersion != logVersion
                || (self->m_profiles ? self->m_profiles->activeProfileId() : 0) != profile) {
                emit self->importPreviewReady(url, {{QStringLiteral("ok"), false}, {QStringLiteral("error"), QObject::tr("Logbook changed; preview again")}});
                return;
            }
            if (result.value(QStringLiteral("ok")).toBool()) {
                self->m_importPreviewFile = url; self->m_importPreviewLogPath = dbPath;
                self->m_importPreviewAdif=snapshot; self->m_importPreviewIdentity=dbIdentity; self->m_importPreviewLogGeneration=dbGeneration;
                self->m_importPreviewFileIdentity=dbFileIdentity;
                self->m_importPreviewDataVersion=dataVersion;
                self->m_importPreviewConnectionChanges=connectionChanges;
                self->m_importPreviewLogVersion = logVersion; self->m_importPreviewProfile = profile;
            }
            emit self->importPreviewReady(url, result);
        }, Qt::QueuedConnection);
    });
}

void DecoLogController::finishImport(const QString& path, const ImportResult& r)
{
    m_importProgress = -1;
    emit importChanged();
    addActivity(QStringLiteral("IMPORT"), tr("%1: %2 read, %3 new, %4 duplicates, %5 rejected, %6 with QSL status")
                                              .arg(QFileInfo(path).fileName()).arg(r.read).arg(r.inserted)
                                              .arg(r.duplicates).arg(r.invalid).arg(r.qslRecords),
                (r.invalid || !r.errors.isEmpty()) ? QStringLiteral("warning") : QStringLiteral("success"));
    if (r.missingUtc > 0)
        addActivity(QStringLiteral("IMPORT"), tr("%1 record(s) had no complete UTC date/time")
                                                .arg(r.missingUtc), QStringLiteral("warning"));
    if (!r.preservedExtraFields.isEmpty())
        addActivity(QStringLiteral("IMPORT"), tr("Preserved unmapped ADIF fields: %1")
                                                .arg(r.preservedExtraFields.join(QStringLiteral(", "))),
                    QStringLiteral("info"));
    for (const QString& e : r.errors)
        addActivity(QStringLiteral("IMPORT"), QStringLiteral("  ") + e, QStringLiteral("warning"));
    timed(tr("reloading the log table"), [this] { m_model->reload(); });
    m_profiles->reload();
    emit logChanged();
    m_decoLink.resendSnapshot();
    refreshCallInfo();
}

bool DecoLogController::undoLastImport(qint64 expectedBatchId, const QString& expectedBatchUuid,
                                      qint64 expectedJournalRevision)
{
    if (expectedBatchId > 0 && (expectedBatchUuid.isEmpty()
        || m_importUndoPreviewPath != m_db.path() || m_importUndoPreviewLogIdentity != m_db.identity()
        || m_importUndoPreviewFileIdentity.isEmpty() || m_importUndoPreviewFileIdentity != m_db.openFileIdentity()
        || m_importUndoPreviewGeneration != m_db.openGeneration() || !m_db.fileIdentityMatchesOpen() || m_importUndoPreviewBatchId != expectedBatchId
        || m_importUndoPreviewUuid != expectedBatchUuid || expectedJournalRevision < 0
        || m_importUndoPreviewJournalRevision != expectedJournalRevision)) {
        addActivity(QStringLiteral("IMPORT"), tr("The log or import changed; preview the undo again"), QStringLiteral("warning"));
        return false;
    }
    return startImportUndo(false, expectedBatchId, expectedBatchUuid, expectedJournalRevision);
}

bool DecoLogController::previewImportUndo()
{
    m_importUndoPreviewPath.clear();
    m_importUndoPreviewLogIdentity.clear();
    m_importUndoPreviewFileIdentity.clear();
    m_importUndoPreviewGeneration=0;
    m_importUndoPreviewUuid.clear();
    m_importUndoPreviewBatchId = 0;
    m_importUndoPreviewJournalRevision = -1;
    return startImportUndo(true, 0, {}, -1);
}

bool DecoLogController::startImportUndo(bool preview, qint64 expectedBatchId, const QString& expectedBatchUuid,
                                       qint64 expectedJournalRevision)
{
    const QString dbPath = m_db.path();
    if (m_importProgress >= 0 || !m_db.isOpen() || dbPath.isEmpty() || dbPath == QLatin1String(":memory:"))
        return false;
    const QString logIdentity=m_db.identity(); const QByteArray fileIdentity=m_db.openFileIdentity(); const quint64 logGeneration=m_db.openGeneration();
    if (logIdentity.isEmpty() || fileIdentity.isEmpty() || !m_db.fileIdentityMatchesOpen()) {
        addActivity(QStringLiteral("IMPORT"),tr("The log or import changed; preview the undo again"),QStringLiteral("warning")); return false;
    }
    m_importUndoCancel = std::make_shared<std::atomic_bool>(false);
    const auto cancel = m_importUndoCancel;
    m_importUndoRunning = true;
    m_importUndoPreviewing = preview;
    m_importProgress = 0;
    emit importChanged();
    QPointer<DecoLogController> self(this);
    m_importPool.start([self, dbPath, logIdentity, fileIdentity, logGeneration, cancel, preview, expectedBatchId, expectedBatchUuid, expectedJournalRevision] {
        core::ImportUndoResult result;
        core::LogDatabase db;
        if (!db.open(dbPath)) {
            result.errors << db.lastError();
            result.failed = 1;
        } else {
            int lastPercent = -1;
            result = db.undoLatestImport([self, cancel, &lastPercent](int done, int total) {
                const int percent = total > 0 ? int(qint64(done) * 100 / total) : 0;
                if (percent != lastPercent) {
                    lastPercent = percent;
                    QMetaObject::invokeMethod(self.data(), [self, percent] {
                        if (self && self->m_importUndoRunning) {
                            self->m_importProgress = percent / 100.0;
                            emit self->importChanged();
                        }
                    }, Qt::QueuedConnection);
                }
                return !cancel->load();
            }, preview, expectedBatchId, expectedBatchUuid, expectedJournalRevision, logIdentity, fileIdentity);
        }
        QMetaObject::invokeMethod(self.data(), [self, dbPath, logIdentity, fileIdentity, logGeneration, result, preview] {
            if (!self) return;
            self->m_importProgress = -1;
            self->m_importUndoRunning = false;
            self->m_importUndoPreviewing = false;
            self->m_importUndoCancel.reset();
            emit self->importChanged();
            if (!self->m_db.isOpen() || self->m_db.path() != dbPath || self->m_db.openGeneration()!=logGeneration ||
                self->m_db.openFileIdentity()!=fileIdentity || !self->m_db.fileIdentityMatchesOpen() || self->m_db.identity()!=logIdentity) {
                self->addActivity(QStringLiteral("IMPORT"), !preview && result.deleted>0
                    ? tr("Import undo moved %1 QSO in the original log before its context changed; inspect that log before retrying.").arg(result.deleted)
                    : tr("Import undo finished on a log that is no longer open"), QStringLiteral("warning"));
                return;
            }
            if (preview && result.batchId > 0 && !result.cancelled && result.errors.isEmpty()) {
                self->m_importUndoPreviewPath = dbPath;
                self->m_importUndoPreviewLogIdentity = logIdentity;
                self->m_importUndoPreviewFileIdentity = fileIdentity;
                self->m_importUndoPreviewGeneration = logGeneration;
                self->m_importUndoPreviewUuid = result.batchUuid;
                self->m_importUndoPreviewBatchId = result.batchId;
                self->m_importUndoPreviewJournalRevision = result.journalRevision;
            }
            if (!preview && (result.changed || result.unavailable || result.failed || !result.errors.isEmpty()))
                self->addActivity(QStringLiteral("IMPORT"),
                    tr("Import undo: %1 changed, %2 unavailable, %3 failed. Review these QSO before proceeding.")
                        .arg(result.changed).arg(result.unavailable).arg(result.failed), QStringLiteral("warning"));
            for (const QString& error : result.errors)
                self->addActivity(QStringLiteral("IMPORT"), error, QStringLiteral("warning"));
            if (result.cancelled && !preview)
                self->addActivity(QStringLiteral("IMPORT"), tr("Import undo cancelled; unprocessed QSO remain available for retry."), QStringLiteral("warning"));
            if (!preview && !result.cancelled && !result.batchId && result.errors.isEmpty())
                self->addActivity(QStringLiteral("IMPORT"), tr("No recorded import is available to undo."), QStringLiteral("warning"));
            if (result.deleted > 0) {
                self->addActivity(QStringLiteral("IMPORT"), tr("Undid the last import: %1 QSO(s) moved to the recycle history.")
                                      .arg(result.deleted), QStringLiteral("warning"));
                self->m_model->reload();
                self->m_profiles->reload();
                emit self->logChanged();
                self->m_decoLink.resendSnapshot();
                self->refreshCallInfo();
            }
            QVariantList issues;
            for (const auto& issue : result.issues) {
                QString reason;
                if (issue.reason == QLatin1String("no_baseline")) reason = tr("No verified import baseline");
                else if (issue.reason == QLatin1String("revision")) reason = tr("QSO edited after import");
                else if (issue.reason == QLatin1String("changed")) reason = tr("QSO, QSL or attachment changed");
                else if (issue.reason == QLatin1String("lotw_observation")) reason = tr("LoTW grid observation added or linked after import");
                else if (issue.reason == QLatin1String("unavailable")) reason = tr("QSO unavailable or identity changed");
                else reason = tr("Could not move QSO to recycle history");
                issues << QVariantMap{{QStringLiteral("qsoId"), issue.qsoId},
                                      {QStringLiteral("call"), issue.call},
                                      {QStringLiteral("reason"), reason}};
            }
            const QVariantMap summary{
                {QStringLiteral("batchId"), result.batchId}, {QStringLiteral("batchUuid"), result.batchUuid},
                {QStringLiteral("journalRevision"), result.journalRevision},
                {QStringLiteral("deleted"), result.deleted},
                {QStringLiteral("eligible"), result.eligible},
                {QStringLiteral("alreadyDeleted"), result.alreadyDeleted}, {QStringLiteral("changed"), result.changed},
                {QStringLiteral("unavailable"), result.unavailable}, {QStringLiteral("failed"), result.failed},
                {QStringLiteral("cancelled"), result.cancelled}, {QStringLiteral("issues"), issues},
                {QStringLiteral("issuesOmitted"), result.issuesOmitted}, {QStringLiteral("errors"), result.errors}};
            if (preview) emit self->importUndoPreviewReady(summary);
            else emit self->importUndoFinished(summary);
        }, Qt::QueuedConnection);
    });
    return true;
}

void DecoLogController::cancelImportUndo()
{
    if (m_importUndoCancel) m_importUndoCancel->store(true);
}

QVariantList DecoLogController::qsoEnrichments(qint64 qsoId) const
{
    decolog::StartupSpan trace("QSO enrichments read");
    QVariantList out;
    for (const EnrichmentEntry& e : m_db.enrichments(qsoId))
        out << QVariantMap{{QStringLiteral("field"), e.field},
                           {QStringLiteral("previousValue"), e.previousValue},
                           {QStringLiteral("value"), e.value},
                           {QStringLiteral("source"), e.source},
                           {QStringLiteral("kind"), e.kind},
                           {QStringLiteral("acquiredAt"), e.acquiredAt},
                           {QStringLiteral("validFrom"), e.validFrom},
                           {QStringLiteral("validTo"), e.validTo}};
    return out;
}

bool DecoLogController::undoQsoEnrichment(qint64 qsoId, const QString& field)
{
    if (!m_db.undoEnrichment(qsoId, field))
        return false;
    m_model->reloadAfterEdit(qsoId);
    emit logChanged();
    return true;
}

bool DecoLogController::confirmInferredState(qint64 qsoId)
{
    if (!m_db.confirmInferredState(qsoId)) return false;
    emit logChanged();
    return true;
}

void DecoLogController::exportAdif(const QUrl& url)
{
    exportInBackground({}, true, url.isLocalFile() ? url.toLocalFile() : url.toString());
}

void DecoLogController::exportInBackground(const QList<qint64>& ids, bool all, const QString& path,
                                           const std::optional<std::pair<QString, QString>>& period)
{
    const QString dbPath = m_db.path();
    const QString programVersion = version();
    // Un log di prova in memoria non si apre da un altro filo: li' si scrive qui.
    if (dbPath.isEmpty() || dbPath == QLatin1String(":memory:")) {
        QSaveFile file(path);
        const QList<qint64> chosen = period ? m_db.qsoIdsBetween(period->first, period->second) : ids;
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            addActivity(QStringLiteral("EXPORT"), tr("Cannot write %1: %2").arg(path, file.errorString()),
                        QStringLiteral("error"));
            return;
        }
        QString exportError;
        const QByteArray data = m_db.exportAdifChecked(chosen, all, programVersion, &exportError);
        if (!exportError.isEmpty() || data.isEmpty()) {
            file.cancelWriting();
            addActivity(QStringLiteral("EXPORT"), tr("Cannot write %1: %2").arg(path, exportError), QStringLiteral("error"));
            return;
        }
        if (file.write(data) != data.size() || !file.commit()) {
            addActivity(QStringLiteral("EXPORT"), tr("Cannot write %1: %2").arg(path, file.errorString()),
                        QStringLiteral("error"));
            return;
        }
        addActivity(QStringLiteral("EXPORT"),
                    tr("%n QSO → %1", nullptr, all ? m_db.qsoCount() : static_cast<int>(chosen.size())).arg(path),
                    QStringLiteral("success"));
        return;
    }
    addActivity(QStringLiteral("EXPORT"), tr("Exporting to %1…").arg(QFileInfo(path).fileName()));
    ++m_exportsPending;
    emit exportBusyChanged();
    QPointer<DecoLogController> self(this);
    m_exportPool.start([self, dbPath, programVersion, ids, all, path, period] {
        QString error;
        int count = 0;
        {
            LogDatabase db;
            QSaveFile file(path);
            if (!db.open(dbPath)) {
                error = db.lastError();
            } else if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                error = file.errorString();
            } else {
                const QList<qint64> chosen = period ? db.qsoIdsBetween(period->first, period->second) : ids;
                count = all ? db.qsoCount() : static_cast<int>(chosen.size());
                const QByteArray data = db.exportAdifChecked(chosen, all, programVersion, &error);
                if (error.isEmpty() && data.isEmpty()) error = tr("ADIF export failed");
                if (error.isEmpty() && (file.write(data) != data.size() || !file.commit()))
                    error = file.errorString();
            }
        }
        if (!self)
            return;
        QMetaObject::invokeMethod(
            self.data(), [self, path, error, count] {
                if (!self)
                    return;
                --self->m_exportsPending;
                emit self->exportBusyChanged();
                if (error.isEmpty())
                    self->addActivity(QStringLiteral("EXPORT"), tr("%n QSO → %1", nullptr, count).arg(path),
                                      QStringLiteral("success"));
                else
                    self->addActivity(QStringLiteral("EXPORT"), tr("Cannot write %1: %2").arg(path, error),
                                      QStringLiteral("error"));
            },
            Qt::QueuedConnection);
    });
}

void DecoLogController::exportQsos(const QVariantList& ids, const QUrl& url)
{
    QList<qint64> list;
    for (const auto& v : ids)
        list << v.toLongLong();
    exportInBackground(list, false, url.isLocalFile() ? url.toLocalFile() : url.toString());
}

int DecoLogController::countQsoBetween(const QString& fromIso, const QString& toIso) const
{
    return m_db.isOpen() ? m_db.qsoCountBetween(fromIso.trimmed(), toIso.trimmed()) : 0;
}

void DecoLogController::exportPeriod(const QString& fromIso, const QString& toIso, const QUrl& url)
{
    const QDate from = QDate::fromString(fromIso.trimmed(), Qt::ISODate);
    const QDate to = QDate::fromString(toIso.trimmed(), Qt::ISODate);
    if (!from.isValid() && !to.isValid()) {
        addActivity(QStringLiteral("EXPORT"), tr("Choose the first or the last day of the period"),
                    QStringLiteral("warning"));
        return;
    }
    if (from.isValid() && to.isValid() && from > to) {
        addActivity(QStringLiteral("EXPORT"), tr("The period starts after it ends"), QStringLiteral("warning"));
        return;
    }
    // Solo date vere: quello che non lo e' resta aperto, non un confronto fra stringhe.
    exportInBackground({}, false, url.isLocalFile() ? url.toLocalFile() : url.toString(),
                       std::make_pair(from.isValid() ? from.toString(Qt::ISODate) : QString(),
                                      to.isValid() ? to.toString(Qt::ISODate) : QString()));
}

void DecoLogController::setBackupEnabled(bool enabled)
{
    if (enabled == m_backupEnabled)
        return;
    m_backupEnabled = enabled;
    QSettings().setValue(QStringLiteral("backup/enabled"), enabled);
    emit backupChanged();
}

void DecoLogController::setBackupDir(const QString& dir)
{
    if (dir == m_backupDir || dir.trimmed().isEmpty())
        return;
    m_backupDir = dir.trimmed();
    QSettings().setValue(QStringLiteral("backup/dir"), m_backupDir);
    emit backupChanged();
}

void DecoLogController::setBackupTime(const QString& hhmm)
{
    if (hhmm == m_backupTime || !QTime::fromString(hhmm, QStringLiteral("HH:mm")).isValid())
        return;
    m_backupTime = hhmm;
    QSettings().setValue(QStringLiteral("backup/time"), hhmm);
    emit backupChanged();
}

void DecoLogController::setBackupKeep(int keep)
{
    if (keep == m_backupKeep || keep < 1)
        return;
    m_backupKeep = keep;
    QSettings().setValue(QStringLiteral("backup/keep"), keep);
    emit backupChanged();
}

QString DecoLogController::lastBackup() const
{
    const QDateTime at = QDateTime::fromString(m_db.setting(QStringLiteral("backup.last_at")), Qt::ISODate);
    if (!at.isValid())
        return {};
    const QDateTime utc = at.toUTC();
    return utc.date() == QDateTime::currentDateTimeUtc().date()
               ? utc.toString(QStringLiteral("HH:mm")) + QStringLiteral("Z")
               : utc.toString(QStringLiteral("MM-dd HH:mm")) + QStringLiteral("Z");
}

QString DecoLogController::lastBackupInfo() const
{
    const QString file = m_db.setting(QStringLiteral("backup.last_file"));
    if (file.isEmpty())
        return {};
    const QFileInfo info(file);
    return tr("%1 · %2 MB").arg(info.fileName()).arg(QString::number(info.size() / 1048576.0, 'f', 1));
}

namespace {

QList<QPair<QString, QString>> stationBackupResources()
{
    const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QList<QPair<QString, QString>> resources;
    resources << qMakePair(QDir(appData).filePath(QStringLiteral("MASTER.SCP")),
                           QStringLiteral("contest/MASTER.SCP"));
    resources << qMakePair(QDir(appData).filePath(QStringLiteral("cty.csv")),
                           QStringLiteral("countries/cty.csv"));
    resources << qMakePair(QDir(appData).filePath(QStringLiteral("cty.dat")),
                           QStringLiteral("countries/cty.dat"));
    resources << qMakePair(QDir(appData).filePath(QStringLiteral("clublog-cty.xml")),
                           QStringLiteral("countries/clublog-cty.xml"));
    for (int i = 1; i <= 12; ++i)
        resources << qMakePair(QDir(appData).filePath(QStringLiteral("dvk/F%1.wav").arg(i)),
                               QStringLiteral("dvk/F%1.wav").arg(i));
    return resources;
}

QString newStationBackupPath(const QString& backupDir)
{
    const QString stamp = QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyy-MM-ddTHHmmsszzz"));
    QString stem = QStringLiteral("decolog-%1").arg(stamp);
    int suffix = 0;
    while (QFileInfo::exists(QDir(backupDir).filePath(stem + QStringLiteral(".sqlite")))
           || QFileInfo::exists(QDir(backupDir).filePath(stem + QStringLiteral(".sqlite.partial")))
           || QFileInfo::exists(QDir(backupDir).filePath(stem + QStringLiteral(".bundle")))
           || QFileInfo::exists(QDir(backupDir).filePath(stem + QStringLiteral(".bundle.partial")))) {
        stem = QStringLiteral("decolog-%1-%2").arg(stamp).arg(++suffix);
    }
    return QDir(backupDir).filePath(stem + QStringLiteral(".sqlite"));
}

} // namespace

void DecoLogController::persistLogbookSavedFilters(const QVariantMap& filters)
{
    QSettings().setValue(QStringLiteral("layout/savedFilters"), filters);
    emit logbookPreferenceChanged(QStringLiteral("savedFilters"), filters);
}

void DecoLogController::publishLogbookPreference(const QString& key, const QVariant& value)
{
    static const QSet<QString> keys{QStringLiteral("hiddenColumns"), QStringLiteral("columnLayout"),
        QStringLiteral("journeyColumnMigrated"), QStringLiteral("columnWidths"), QStringLiteral("qslTint"),
        QStringLiteral("sortKey"), QStringLiteral("sortAscending")};
    if (keys.contains(key)) emit logbookPreferenceChanged(key, value);
}

void DecoLogController::publishSharedPanelPreference(const QString& scope, const QString& key, const QVariant& value)
{
    static const QHash<QString,QSet<QString>> keys{
        {QStringLiteral("clusterColumns"), {QStringLiteral("clusterColumns"), QStringLiteral("clusterColumnsContest"),
            QStringLiteral("clusterWidths"), QStringLiteral("clusterWidthsContest")}},
        {QStringLiteral("bandmap"), {QStringLiteral("band"), QStringLiteral("zoom"), QStringLiteral("useFilter"), QStringLiteral("follow")}},
        {QStringLiteral("decodiumpanel"), {QStringLiteral("splitRows"), QStringLiteral("splitColumns"), QStringLiteral("newestOnTop")}},
        {QStringLiteral("cwpanel"), {QStringLiteral("skimmerDetail")}}
    };
    if (keys.value(scope).contains(key))
        emit sharedPanelPreferenceChanged(scope, key, value);
}

QString DecoLogController::exportSettingsFile(const QUrl& file)
{
    if (!file.isLocalFile()) return tr("Choose a local settings file.");
    if (!m_db.isOpen()) return tr("Open a log before exporting settings.");
    if (reportDestinationIsProtected(file.toLocalFile(), m_db.path()))
        return tr("Choose a file other than the log database");
    QSettings settings;
    if (core::settingstransfer::protectedKnownLogDestination(settings,file.toLocalFile()))
        return tr("Choose a file other than the log database");
    const QFileInfo target(file.toLocalFile()), configuration(settings.fileName());
    if (!settings.fileName().isEmpty()) {
        const auto targetIdentity=core::fileidentity::read(target.absoluteFilePath());
        const auto configurationIdentity=core::fileidentity::read(configuration.absoluteFilePath());
        if (target.absoluteFilePath()==configuration.absoluteFilePath()
            || (!target.canonicalFilePath().isEmpty() && target.canonicalFilePath()==configuration.canonicalFilePath())
            || (!targetIdentity.isEmpty() && targetIdentity==configurationIdentity))
            return tr("Choose a file other than the active application settings.");
    }
    const auto active = m_db.stationProfile(settings.value(QStringLiteral("station/activeProfile")).toLongLong());
    auto data = core::settingstransfer::exportSettings(settings, m_db.stationProfiles(false),
                                                        active && !active->deleted ? active->uuid : QString());
    QString error;
    const QString testRoot = qEnvironmentVariable("DECODXLOG_DATA_ROOT");
    const QString localRoot = testRoot.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
        : QDir(testRoot).filePath(QStringLiteral("Decodium-local/DecoDXLog"));
    if (!core::settingstransfer::attachReportSettings(&data, m_db, &error)
        || !core::settingstransfer::attachResources(&data, countriesDataDirectory(), &error, localRoot))
        return tr("Could not export settings resources: %1").arg(error);
    if (!core::settingstransfer::writeSettingsFile(file.toLocalFile(), data, &error))
        return tr("Could not export settings: %1").arg(error);
    return {};
}

QVariantMap DecoLogController::previewSettingsFile(const QUrl& file) const
{
    if (!file.isLocalFile()) return {{QStringLiteral("error"), tr("Choose a local settings file.")}};
    QByteArray data;
    QString error, active;
    QVariantMap portable, device, resources;
    QList<core::StationProfile> profiles;
    if (!core::settingstransfer::readSettingsFile(file.toLocalFile(), &data, &error)
        || !core::settingstransfer::readSettings(data, &portable, &error)
        || !core::settingstransfer::readDeviceSettings(data, &device, &error)
        || !core::settingstransfer::readProfiles(data, &profiles, &active, &error)
        || !core::settingstransfer::readResources(data, &resources, &error)
        || !core::settingstransfer::validateTransferMetadata(data, &error))
        return {{QStringLiteral("error"), error}};
    QSet<QString> existing;
    if (m_db.isOpen())
        for (const auto& profile : m_db.stationProfiles(true)) existing.insert(profile.uuid);
    int newProfiles = 0;
    for (const auto& profile : profiles)
        if (!existing.contains(profile.uuid)) ++newProfiles;
    const auto root = QJsonDocument::fromJson(data).object();
    QVariantMap claimPreview;
    if (!root.value(QStringLiteral("awardClaims")).toArray().isEmpty()
        && !core::settingstransfer::previewAwardClaims(data,m_db,&claimPreview,&error))
        return {{QStringLiteral("error"),error}};
    return {{QStringLiteral("error"), QString()},
            {QStringLiteral("portableCount"), portable.size()},
            {QStringLiteral("deviceCount"), device.size()},
            {QStringLiteral("profileCount"), profiles.size()},
            {QStringLiteral("resourceCount"), resources.size()},
            {QStringLiteral("savedReportCount"), root.value(QStringLiteral("savedReports")).toArray().size()},
            {QStringLiteral("contestGoalCount"), root.value(QStringLiteral("contestGoals")).toArray().size()},
            {QStringLiteral("campaignCount"), root.value(QStringLiteral("dxCampaigns")).toArray().size()},
            {QStringLiteral("qslCostCount"), root.value(QStringLiteral("qslRouteCosts")).toArray().size()},
            {QStringLiteral("qslSelectionCount"), root.value(QStringLiteral("qslSelections")).toArray().size()},
            {QStringLiteral("awardClaimCount"), root.value(QStringLiteral("awardClaims")).toArray().size()},
            {QStringLiteral("awardClaimsReady"),claimPreview.value(QStringLiteral("ready")).toStringList().size()},
            {QStringLiteral("awardClaimsExisting"),claimPreview.value(QStringLiteral("existing")).toStringList().size()},
            {QStringLiteral("awardClaimsMissing"),claimPreview.value(QStringLiteral("missing")).toStringList().size()},
            {QStringLiteral("awardClaimsMissingDetails"),claimPreview.value(QStringLiteral("missingDetails")).toStringList()},
            {QStringLiteral("awardClaimSuggestions"),claimPreview.value(QStringLiteral("suggestions")).toStringList()},
            {QStringLiteral("awardClaimChoices"),claimPreview.value(QStringLiteral("choices")).toList()},
            {QStringLiteral("hasActivityReport"), root.value(QStringLiteral("activityReport")).isObject()},
            {QStringLiteral("omittedUnknownCount"), root.value(QStringLiteral("omittedUnknownCount")).toInt()},
            {QStringLiteral("omittedSensitiveCount"), root.value(QStringLiteral("omittedSensitiveCount")).toInt()},
            {QStringLiteral("newProfileCount"), newProfiles},
            {QStringLiteral("portableKeys"), portable.keys()},
            {QStringLiteral("deviceKeys"), device.keys()},
            {QStringLiteral("fingerprint"), QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex())},
            {QStringLiteral("activeStationUuid"), active}};
}

QString DecoLogController::stageSettingsFile(const QUrl& file, const QString& fingerprint, bool includeDevice, const QVariantMap& approvedQsoMatches)
{
    if (!file.isLocalFile() || !m_db.isOpen() || m_db.path().isEmpty() || m_db.path() == QLatin1String(":memory:"))
        return tr("Open a saved log and choose a local settings file.");
    QByteArray data;
    QString error;
    if (!core::settingstransfer::readSettingsFile(file.toLocalFile(), &data, &error))
        return tr("Could not read settings: %1").arg(error);
    const auto actual = QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
    if (fingerprint.isEmpty() || actual != fingerprint)
        return tr("The file changed after the preview. Please review it again.");
    if (!approvedQsoMatches.isEmpty()) {
        QVariantMap preview;
        if (!core::settingstransfer::previewAwardClaims(data,m_db,&preview,&error))
            return tr("Could not review QSO matches: %1").arg(error);
        QHash<QString,QSet<QString>> available;
        for (const auto& value : preview.value(QStringLiteral("choices")).toList()) {
            const auto row=value.toMap();
            auto& ids=available[row.value(QStringLiteral("sourceUuid")).toString()];
            for (const auto& candidate : row.value(QStringLiteral("candidates")).toList())
                ids.insert(candidate.toMap().value(QStringLiteral("uuid")).toString());
        }
        for (auto it=approvedQsoMatches.cbegin();it!=approvedQsoMatches.cend();++it)
            if (!available.value(it.key()).contains(it.value().toString()))
                return tr("A QSO match changed. Please review the settings file again.");
    }
    QSettings settings;
    if (!core::settingstransfer::stageImport(settings, data, m_db.path(), includeDevice, &error, approvedQsoMatches))
        return tr("Could not prepare settings import: %1").arg(error);
    return {};
}

QVariantMap DecoLogController::pendingSettingsImport() const
{
    QSettings settings;
    return {{QStringLiteral("pending"), settings.contains(QStringLiteral("settingsTransfer/pending"))},
            {QStringLiteral("logPath"), settings.value(QStringLiteral("settingsTransfer/logPath")).toString()},
            {QStringLiteral("includeDevice"), settings.value(QStringLiteral("settingsTransfer/device")).toBool()},
            {QStringLiteral("error"), m_settingsImportError}};
}

QString DecoLogController::cancelSettingsImport()
{
    QSettings settings; QString error;
    if (!core::settingstransfer::cancelStagedImport(settings, &error))
        return tr("Could not cancel settings import: %1").arg(error);
    const bool resumeCountryUpdate=m_countryUpdateDeferred;
    m_settingsImportError.clear();
    m_countryImportConflict=false;
    m_countryUpdateDeferred=false;
    if (resumeCountryUpdate)
        QTimer::singleShot(0,this,[this] { if (!m_countryImportConflict) updateCountriesDat(); });
    return {};
}

void DecoLogController::reportSettingsImport(const QString& error, const QStringList& kept)
{
    m_settingsImportError=error;
    const QString conflict=QStringLiteral("Operating location conflicts with the destination: ");
    const QString incoming=QStringLiteral("Imported station profiles disagree about operating location: ");
    const QString countryConflict=QStringLiteral("CTY.DAT is incompatible with the destination CTY.CSV;");
    m_countryImportConflict=error.startsWith(countryConflict);
    if (error.startsWith(conflict))
        m_settingsImportError=tr("Operating location %1 has a different grid or DXCC in this log. Review the station profiles, then restart to retry.").arg(error.mid(conflict.size()));
    else if (error.startsWith(incoming))
        m_settingsImportError=tr("Imported station profiles disagree about the grid or DXCC for operating location %1. Correct the source profiles and export again.").arg(error.mid(incoming.size()));
    else if (error.startsWith(countryConflict))
        m_settingsImportError=tr("CTY.DAT and CTY.CSV would not work together on this computer. Update the country files so they match, then restart to retry, or cancel the import.");
    const QString message=!error.isEmpty()
        ? tr("Settings import is pending: %1. Some items may already have been imported. Fix the problem and restart to retry, or cancel the pending import in Settings.").arg(m_settingsImportError)
        : !kept.isEmpty() ? tr("Settings import finished with items kept or not imported. Check the details below, device connections and service credentials.")
        : tr("Settings import completed. Check device connections and service credentials.");
    addActivity(QStringLiteral("SETTINGS"),message,
        !error.isEmpty() ? QStringLiteral("error") : !kept.isEmpty() ? QStringLiteral("warning") : QStringLiteral("success"));
}

void DecoLogController::reportSettingsResourcesKept(const QStringList& paths)
{
    QStringList other, missing, existing;
    for (const auto& path : paths) {
        if (path.startsWith(QLatin1String("award-claim-unmatched/"))) missing.append(path.mid(22));
        else if (path.startsWith(QLatin1String("award-claim-existing/"))) existing.append(path.mid(21));
        else other.append(path);
    }
    if (!other.isEmpty())
        addActivity(QStringLiteral("SETTINGS"), tr("Existing items kept: %1").arg(other.join(QStringLiteral(", "))),
                    QStringLiteral("warning"));
    if (!existing.isEmpty())
        addActivity(QStringLiteral("SETTINGS"), tr("Existing award claims kept: %1").arg(existing.join(QStringLiteral(", "))),QStringLiteral("warning"));
    if (!missing.isEmpty())
        addActivity(QStringLiteral("SETTINGS"), tr("Award claims not imported: referenced QSOs were not found or were deleted: %1").arg(missing.join(QStringLiteral(", "))),QStringLiteral("warning"));
}

void DecoLogController::backupNow()
{
    if (m_backupRunning)
        return;
    QDir().mkpath(m_backupDir);
    const QString path = newStationBackupPath(m_backupDir);
    const QString name = QFileInfo(path).fileName();
    const QString bundle = QDir(m_backupDir).filePath(QFileInfo(name).completeBaseName() + QStringLiteral(".bundle"));
    const auto resources = stationBackupResources();
    QSettings settings;
    const auto portableSettings = core::cloudsettings::collect(settings);
    const QString dbPath = m_db.path();
    const qint64 startedAt = QDateTime::currentMSecsSinceEpoch();
    // La copia si fa su un altro filo, con una sua connessione: VACUUM INTO di
    // un log da un milione sono secondi, e il programma non si deve fermare.
    if (dbPath.isEmpty() || dbPath == QLatin1String(":memory:")) {
        QString error;
        if (!m_db.backupTo(path))
            error = m_db.lastError();
        else {
            const auto made = logbackup::createBundle(path, bundle, resources, portableSettings);
            if (!made.ok)
                error = made.error;
        }
        finishBackup(path, error);
        recordUiLatency(QStringLiteral("backup.station"), QDateTime::currentMSecsSinceEpoch() - startedAt);
        return;
    }
    m_backupRunning = true;
    QPointer<DecoLogController> self(this);
    m_backupPool.start([self, dbPath, path, bundle, resources, portableSettings, startedAt] {
        QString error;
        {
            LogDatabase db;
            if (!db.open(dbPath) || !db.backupTo(path))
                error = db.lastError();
            else {
                const auto made = logbackup::createBundle(path, bundle, resources, portableSettings);
                if (!made.ok)
                    error = made.error;
            }
        }
        QMetaObject::invokeMethod(
            self.data(), [self, path, error, startedAt] {
                if (!self)
                    return;
                self->m_backupRunning = false;
                self->recordUiLatency(QStringLiteral("backup.station"),
                                      QDateTime::currentMSecsSinceEpoch() - startedAt);
                self->finishBackup(path, error);
            },
            Qt::QueuedConnection);
    });
}

void DecoLogController::finishBackup(const QString& path, const QString& error)
{
    if (!error.isEmpty()) {
        addActivity(QStringLiteral("BACKUP"), tr("Backup failed: %1").arg(error), QStringLiteral("error"));
        return;
    }
    m_db.setSetting(QStringLiteral("backup.last_at"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    m_db.setSetting(QStringLiteral("backup.last_file"), path);

    // Solo le copie fatte da DecoDXLog, dalla piu' recente: le altre non si toccano.
    QFileInfoList copies = QDir(m_backupDir).entryInfoList({QStringLiteral("decolog-*.sqlite")}, QDir::Files, QDir::Name | QDir::Reversed);
    for (qsizetype i = m_backupKeep; i < copies.size(); ++i) {
        QFile::remove(copies.at(i).absoluteFilePath());
        QDir(QDir(copies.at(i).absolutePath()).filePath(copies.at(i).completeBaseName()
                                                      + QStringLiteral(".bundle"))).removeRecursively();
    }

    addActivity(QStringLiteral("BACKUP"), tr("%1 → %2 (%3 MB)")
                                              .arg(QFileInfo(m_db.path()).fileName(), path,
                                                   QString::number(QFileInfo(path).size() / 1048576.0, 'f', 1)));
    emit backupChanged();
}

namespace {

QString pathFromQml(const QString& pathOrUrl)
{
    const QUrl url(pathOrUrl);
    return url.isLocalFile() ? url.toLocalFile() : pathOrUrl;
}

QString qsoDate(const QDateTime& when)
{
    return when.isValid() ? when.toUTC().toString(dates::format() + QStringLiteral(" HH:mm")) + QStringLiteral("Z")
                          : QString();
}

} // namespace

QVariantList DecoLogController::backupFiles() const
{
    QVariantList out;
    for (const QFileInfo& f : logbackup::backupsIn(m_backupDir)) {
        // Quando esiste il bundle completo, non mostrare anche il suo SQLite
        // interno come una seconda copia selezionabile.
        if (f.isFile() && f.suffix() == QLatin1String("sqlite")
            && QFileInfo(QDir(f.absolutePath()).filePath(f.completeBaseName() + QStringLiteral(".bundle"))).isDir())
            continue;
        out << QVariantMap{
            {QStringLiteral("path"), f.absoluteFilePath()},
            {QStringLiteral("name"), f.fileName()},
            {QStringLiteral("when"), QLocale().toString(f.lastModified(), QLocale::ShortFormat)},
            {QStringLiteral("size"), QLocale().formattedDataSize(f.size())},
            {QStringLiteral("safety"), logbackup::isSafetyCopy(f.fileName())},
        };
    }
    return out;
}

QVariantMap DecoLogController::currentLogInfo() const
{
    QString last;
    QSqlQuery q(m_db.connection());
    if (q.exec(QStringLiteral("SELECT MAX(qso_datetime_on) FROM qso WHERE deleted = 0")) && q.next())
        last = qsoDate(QDateTime::fromString(q.value(0).toString(), Qt::ISODate));
    return {{QStringLiteral("path"), QDir::toNativeSeparators(m_db.path())},
            {QStringLiteral("name"), QFileInfo(m_db.path()).fileName()},
            {QStringLiteral("qsos"), m_db.qsoCount()},
            {QStringLiteral("last"), last}};
}

void DecoLogController::inspectBackup(const QString& pathOrUrl)
{
    const QString path = pathFromQml(pathOrUrl);
    const int current = m_db.qsoCount();
    QPointer<DecoLogController> self(this);
    m_backupPool.start([self, path, current] {
        const QString inspected = logbackup::isBundle(path)
            ? QDir(path).filePath(QStringLiteral("log.sqlite")) : path;
        const logbackup::Snapshot s = logbackup::inspect(inspected);
        const QVariantMap info{
            {QStringLiteral("path"), path},
            {QStringLiteral("name"), QFileInfo(path).fileName()},
            {QStringLiteral("ok"), s.readable},
            {QStringLiteral("problem"), s.problem},
            {QStringLiteral("qsos"), s.qsos},
            {QStringLiteral("first"), qsoDate(s.firstQso)},
            {QStringLiteral("last"), qsoDate(s.lastQso)},
            {QStringLiteral("size"), QLocale().formattedDataSize(s.bytes)},
            {QStringLiteral("diff"), s.qsos - current},
        };
        QMetaObject::invokeMethod(
            self.data(), [self, info] {
                if (self)
                    emit self->backupInspected(info);
            },
            Qt::QueuedConnection);
    });
}

QString DecoLogController::restoreBackup(const QString& pathOrUrl)
{
    const QString path = pathFromQml(pathOrUrl);
    if (!QFileInfo(path).isFile() && !logbackup::isBundle(path))
        return tr("%1 is not there.").arg(QDir::toNativeSeparators(path));
    if (m_db.path().isEmpty() || m_db.path() == QLatin1String(":memory:"))
        return tr("There is no log file to restore over.");
    if (QFileInfo(path).canonicalFilePath() == QFileInfo(m_db.path()).canonicalFilePath())
        return tr("The backup is the log itself.");

    // Il programma riparte e rimette la copia prima di aprire il log, quando
    // questo processo e' uscito. Le impostazioni di prova (--settings, --port)
    // passano al programma nuovo.
    QStringList args{QStringLiteral("--db"), m_db.path(), QStringLiteral("--restore-from"), path,
                     QStringLiteral("--restore-wait-pid"), QString::number(QCoreApplication::applicationPid())};
    const QStringList mine = QCoreApplication::arguments();
    for (const char* keep : {"--settings", "--port"}) {
        const qsizetype at = mine.indexOf(QLatin1String(keep));
        if (at > 0 && at + 1 < mine.size())
            args << mine.at(at)
                 << (at == mine.indexOf(QLatin1String("--settings")) ? QFileInfo(mine.at(at + 1)).absoluteFilePath()
                                                                     : mine.at(at + 1));
    }
    if (!QProcess::startDetached(QCoreApplication::applicationFilePath(), args))
        return tr("The program could not be restarted to restore the backup.");
    QCoreApplication::quit();
    return {};
}

void DecoLogController::reportRestore(const logbackup::RestoreResult& result, const QString& backup)
{
    if (result.ok) {
        addActivity(QStringLiteral("BACKUP"),
                    tr("Log restored from %1: %2 QSO").arg(QDir::toNativeSeparators(backup)).arg(result.qsos),
                    QStringLiteral("success"));
        if (!result.safetyCopy.isEmpty())
            addActivity(QStringLiteral("BACKUP"),
                        tr("The log as it was before is saved in %1").arg(QDir::toNativeSeparators(result.safetyCopy)),
                        QStringLiteral("info"));
    } else {
        addActivity(QStringLiteral("BACKUP"), tr("Restore not done: %1").arg(result.error), QStringLiteral("error"));
    }
}

void DecoLogController::checkBackupSchedule()
{
    if (!m_backupEnabled || !m_db.isOpen())
        return;
    const QTime when = QTime::fromString(m_backupTime, QStringLiteral("HH:mm"));
    const QDateTime now = QDateTime::currentDateTime();
    if (!when.isValid() || now.time() < when)
        return;
    const QDateTime last = QDateTime::fromString(m_db.setting(QStringLiteral("backup.last_at")), Qt::ISODate).toLocalTime();
    // Una copia al giorno, alla prima occasione dopo l'ora scelta: se il PC era
    // spento alle 02:00, la copia si fa appena DecoDXLog e' aperto.
    if (last.isValid() && QDateTime(now.date(), when) <= last)
        return;
    backupNow();
}

// ── LoTW ──────────────────────────────────────────────────────────────────────

QString DecoLogController::lotwLastSync() const
{
    const QDateTime at = QDateTime::fromString(m_db.setting(QStringLiteral("lotw.last_sync_at")), Qt::ISODate);
    if (!at.isValid())
        return {};
    return at.toUTC().toString(dates::format() + QStringLiteral(" HH:mm")) + QStringLiteral("Z");
}

void DecoLogController::setLotwAutoHours(int hours)
{
    if (hours == m_lotwAutoHours || hours < 0)
        return;
    m_lotwAutoHours = hours;
    QSettings().setValue(QStringLiteral("lotw/autoSyncHours"), hours);
    emit lotwChanged();
}

void DecoLogController::checkLotwSchedule()
{
    if (m_lotwAutoHours <= 0 || lotwBusy() || !m_db.isOpen() || m_db.qsoCount() == 0)
        return;
    // Senza credenziali il sync automatico tace: l'operatore non ha chiesto LoTW.
    if (m_credentials->account(QStringLiteral("lotw")).isEmpty() || !m_credentials->hasSecret(QStringLiteral("lotw")))
        return;
    const QDateTime last = QDateTime::fromString(m_db.setting(QStringLiteral("lotw.last_sync_at")), Qt::ISODate);
    if (last.isValid() && last.secsTo(QDateTime::currentDateTimeUtc()) < m_lotwAutoHours * 3600)
        return;
    m_lotwAuto = true;
    syncLotw(false);
}

// ── I colori delle righe del log ──────────────────────────────────────────────

namespace {

struct LogColorDefault {
    const char* key;
    const char* label;
    const char* fg;      // quelli di Decodium 4
    bool fgOn;
    const char* bg;      // un fondo leggero dello stesso colore
};

// Acceso di serie quello che fa notizia (entita', continente, zone); nuovo
// locatore e nuovo nominativo sono quasi tutte le righe di un log, e si
// accendono se li si vuole.
const LogColorDefault kLogColors[] = {
    {"colorNewDxcc", QT_TRANSLATE_NOOP("LogColors", "New DXCC"), "#FF00FF", true, "#55FF00FF"},
    {"colorNewDxccBand", QT_TRANSLATE_NOOP("LogColors", "New DXCC on Band"), "#F8AAD0", true, "#40F8AAD0"},
    {"colorNewContinent", QT_TRANSLATE_NOOP("LogColors", "New Continent"), "#E91E63", true, "#55E91E63"},
    {"colorNewContinentBand", QT_TRANSLATE_NOOP("LogColors", "New Continent on Band"), "#F5B7C7", true, "#40F5B7C7"},
    {"colorNewCqZone", QT_TRANSLATE_NOOP("LogColors", "New CQ Zone"), "#F0A030", true, "#55F0A030"},
    {"colorNewCqZoneBand", QT_TRANSLATE_NOOP("LogColors", "New CQ Zone on Band"), "#F5DDA0", true, "#40F5DDA0"},
    {"colorNewItuZone", QT_TRANSLATE_NOOP("LogColors", "New ITU Zone"), "#9ACD32", true, "#559ACD32"},
    {"colorNewItuZoneBand", QT_TRANSLATE_NOOP("LogColors", "New ITU Zone on Band"), "#D4E89F", true, "#40D4E89F"},
    {"colorNewGrid", QT_TRANSLATE_NOOP("LogColors", "New Grid"), "#FF8C00", false, "#55FF8C00"},
    {"colorNewGridBand", QT_TRANSLATE_NOOP("LogColors", "New Grid on Band"), "#FFCAA0", false, "#40FFCAA0"},
    {"colorNewCall", QT_TRANSLATE_NOOP("LogColors", "New Callsign"), "#00E0E0", false, "#4000E0E0"},
    {"colorNewCallBand", QT_TRANSLATE_NOOP("LogColors", "New Callsign on Band"), "#B5E8E8", false, "#40B5E8E8"},
    {"colorLotwConfirmed", QT_TRANSLATE_NOOP("LogColors", "Confirmed on LoTW"), "#33FF33", false, "#4033FF33"},
    {"colorCardConfirmed", QT_TRANSLATE_NOOP("LogColors", "Confirmed by card (no LoTW)"), "#4FC3F7", false, "#404FC3F7"},
    {"colorEqslConfirmed", QT_TRANSLATE_NOOP("LogColors", "Confirmed only on eQSL / QRZ"), "#FFD54F", false, "#40FFD54F"},
    {"colorB4", QT_TRANSLATE_NOOP("LogColors", "B4 (Worked)"), "#888888", false, "#40888888"},
};

} // namespace

QVariantList DecoLogController::logColorCategories() const
{
    QSettings s;
    QVariantList out;
    for (const LogColorDefault& d : kLogColors) {
        const QString key = QLatin1String(d.key);
        out << QVariantMap{
            {QStringLiteral("key"), key},
            {QStringLiteral("label"), QCoreApplication::translate("LogColors", d.label)},
            {QStringLiteral("fg"), s.value(QStringLiteral("logColors/%1").arg(key), QLatin1String(d.fg)).toString()},
            {QStringLiteral("fgOn"), s.value(QStringLiteral("logColors/%1_on").arg(key), d.fgOn).toBool()},
            {QStringLiteral("bg"), s.value(QStringLiteral("logColors/bg_%1").arg(key), QLatin1String(d.bg)).toString()},
            {QStringLiteral("bgOn"), s.value(QStringLiteral("logColors/bgOn_%1").arg(key), false).toBool()},
            {QStringLiteral("defaultFg"), QLatin1String(d.fg)},
        };
    }
    return out;
}

QVariantMap DecoLogController::logColors() const
{
    QVariantMap out;
    for (const QVariant& v : logColorCategories()) {
        const QVariantMap c = v.toMap();
        const bool fg = c.value(QStringLiteral("fgOn")).toBool();
        const bool bg = c.value(QStringLiteral("bgOn")).toBool();
        if (!fg && !bg)
            continue;
        out.insert(c.value(QStringLiteral("key")).toString(),
                   QVariantMap{{QStringLiteral("fg"), fg ? c.value(QStringLiteral("fg")) : QVariant(QString())},
                               {QStringLiteral("bg"), bg ? c.value(QStringLiteral("bg")) : QVariant(QString())}});
    }
    return out;
}

void DecoLogController::setLogColor(const QString& category, const QString& what, const QVariant& value)
{
    QSettings s;
    if (what == QLatin1String("fg"))
        s.setValue(QStringLiteral("logColors/%1").arg(category), value.toString());
    else if (what == QLatin1String("fgOn"))
        s.setValue(QStringLiteral("logColors/%1_on").arg(category), value.toBool());
    else if (what == QLatin1String("bg"))
        s.setValue(QStringLiteral("logColors/bg_%1").arg(category), value.toString());
    else if (what == QLatin1String("bgOn"))
        s.setValue(QStringLiteral("logColors/bgOn_%1").arg(category), value.toBool());
    else
        return;
    emit logColorsChanged();
}

void DecoLogController::resetLogColors()
{
    QSettings s;
    s.remove(QStringLiteral("logColors"));
    emit logColorsChanged();
}

void DecoLogController::syncLotwRange(const QString& fromIso, const QString& toIso)
{
    const QDate from = QDate::fromString(fromIso.trimmed(), Qt::ISODate);
    const QDate to = QDate::fromString(toIso.trimmed(), Qt::ISODate);
    if (!from.isValid() && !to.isValid()) {
        syncLotw(true);
        return;
    }
    if (from.isValid() && to.isValid() && from > to) {
        m_lotwStatus = tr("LoTW: the period starts after it ends");
        addActivity(QStringLiteral("LOTW"), m_lotwStatus, QStringLiteral("warning"));
        emit lotwChanged();
        return;
    }
    m_lotwFrom = from;
    m_lotwTo = to;
    syncLotw(true);
}

void DecoLogController::syncLotw(bool full)
{
    if (lotwBusy() || !m_db.isOpen())
        return;
    // Un periodo scelto vale per questo scarico soltanto.
    const QDate from = m_lotwFrom;
    const QDate to = m_lotwTo;
    m_lotwFrom = QDate();
    m_lotwTo = QDate();
    m_lotwRange = from.isValid() || to.isValid();
    const QString user = m_credentials->account(QStringLiteral("lotw"));
    if (user.isEmpty() || !m_credentials->hasSecret(QStringLiteral("lotw"))) {
        m_lotwStatus = tr("LoTW: add username and password in Setup → QSL services");
        addActivity(QStringLiteral("LOTW"), m_lotwStatus, QStringLiteral("warning"));
        emit lotwChanged();
        return;
    }
    m_lotwOrigin = m_db.sessionToken();
    if (!m_lotwOrigin) {
        m_lotwStatus = tr("LoTW: cannot verify the open log; reopen it before syncing");
        m_lotwAuto = false; m_lotwRange = false; emit lotwChanged(); return;
    }
    const QString since = full ? QString() : m_db.setting(QStringLiteral("lotw.last_qsl"));
    m_lotwFull = full;
    m_lotwStarting = true;
    m_lotwStatus = m_lotwRange
        ? tr("LoTW: downloading the confirmations of the QSOs from %1 to %2…")
              .arg(from.isValid() ? dates::show(from.toString(Qt::ISODate)) : QStringLiteral("…"),
                   to.isValid() ? dates::show(to.toString(Qt::ISODate)) : QStringLiteral("…"))
        : since.isEmpty() ? tr("LoTW: downloading all confirmations…")
                          : tr("LoTW: downloading confirmations since %1…").arg(since);
    addActivity(QStringLiteral("LOTW"), m_lotwStatus);
    emit lotwChanged();

    m_credentials->readSecret(QStringLiteral("lotw"), [this, user, since, from, to](const QString& secret, const QString& error) {
        m_lotwStarting = false;
        if (!m_lotwOrigin || !m_db.matchesSessionToken(*m_lotwOrigin)) {
            lotw::Report failed; failed.error=tr("LoTW: the log changed during download; no confirmations were applied");
            onLotwReport(failed); return;
        }
        if (!error.isEmpty() || secret.isEmpty()) {
            lotw::Report failed;
            failed.error = tr("LoTW: password not available (%1)").arg(error);
            onLotwReport(failed);
            return;
        }
        m_lotw.download(user, secret, since, from, to, m_lotwFull && !m_lotwAuto);
        emit lotwChanged();
    });
}

QSet<QString> DecoLogController::confirmedAwardKeys(const QString& awardId) const
{
    QSet<QString> keys;
    for (const AwardResult& r : globalAwardResults()) {
        if (r.id != awardId)
            continue;
        for (const AwardItem& i : r.items) {
            if (awardId == QLatin1String("wac") && !i.countsForAward)
                continue;
            if (i.confirmed())
                keys.insert(i.key);
        }
    }
    return keys;
}

void DecoLogController::onLotwReport(const lotw::Report& report)
{
    const bool automatic = m_lotwAuto;
    m_lotwAuto = false;
    const bool ranged = m_lotwRange;
    m_lotwRange = false;
    const bool full = m_lotwFull;
    m_lotwFull = false;
    const bool sameOrigin = m_lotwOrigin && m_db.matchesSessionToken(*m_lotwOrigin);
    m_lotwOrigin.reset();
    if (!sameOrigin) {
        m_lotwStatus=tr("LoTW: the log changed during download; no confirmations were applied");
        emit lotwChanged(); return;
    }
    if (!report.ok) {
        m_lotwStatus = report.error;
        m_db.setSetting(QStringLiteral("lotw.last_result"), report.error);
        // Un sync automatico fallito si riprova al giro dopo, non a ogni controllo.
        if (automatic)
            m_db.setSetting(QStringLiteral("lotw.last_sync_at"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
        addActivity(QStringLiteral("LOTW"), report.error, QStringLiteral("error"));
        recordQslImport(QStringLiteral("LoTW"), QStringLiteral("lotw"), {}, !automatic, report.error);
        emit lotwChanged();
        return;
    }

    // Quello che era confermato prima, per dire all'operatore cosa c'e' di nuovo.
    const QSet<QString> dxccBefore = confirmedAwardKeys(QStringLiteral("dxcc"));
    const QSet<QString> ft2Before = confirmedAwardKeys(QStringLiteral("ft2"));

    ConfirmTally tally = applyConfirmations(QStringLiteral("lotw"), report.confirmations, {}, {},
                                            QStringLiteral("LoTW"));
    if (full && !automatic && !report.unconfirmed.isEmpty()) {
        QSqlDatabase db = m_db.connection();
        if (!db.transaction()) {
            ++tally.errors;
        } else {
            QVariantList ownRows;
            bool failed = false;
            for (const auto& c : report.unconfirmed) {
                const QString grid = c.value(QStringLiteral("MY_GRIDSQUARE")).trimmed().toUpper();
                if (grid.isEmpty() || !maidenhead::toLatLon(grid)) continue;
                const auto match = m_db.applyConfirmation(QStringLiteral("lotw"), c, 1800, {}, {}, false, true);
                if (match.status == ConfirmationResult::Status::Error) { failed = true; break; }
                if (match.status != ConfirmationResult::Status::Confirmed && match.status != ConfirmationResult::Status::AlreadyConfirmed) continue;
                auto record = m_db.record(match.id);
                if (!record) { failed = true; break; }
                const QString previous = record->value(QStringLiteral("MY_GRIDSQUARE"));
                if (previous.compare(grid, Qt::CaseInsensitive) == 0) continue;
                // A shorter LoTW square corroborates the existing locator without
                // supplying a more precise position to replace it.
                if (previous.size() > grid.size() && previous.startsWith(grid, Qt::CaseInsensitive)
                    && maidenhead::toLatLon(previous)) continue;
                record->set(QStringLiteral("MY_GRIDSQUARE"), grid);
                const auto updated = m_db.updateQso(match.id, *record, -1, QStringLiteral("lotw"));
                if (updated.status != InsertResult::Status::Inserted) { failed = true; break; }
                const QString iso = LogDatabase::isoFromAdif(c.value(QStringLiteral("QSO_DATE")), c.value(QStringLiteral("TIME_ON")));
                ownRows << QVariantMap{{QStringLiteral("kind"), QStringLiteral("own_location_updated")},
                    {QStringLiteral("service"), QStringLiteral("lotw")}, {QStringLiteral("label"), QStringLiteral("LoTW")},
                    {QStringLiteral("utc"), iso}, {QStringLiteral("on"), iso}, {QStringLiteral("call"), c.value(QStringLiteral("CALL"))},
                    {QStringLiteral("band"), c.value(QStringLiteral("BAND"))}, {QStringLiteral("mode"), c.value(QStringLiteral("MODE"))},
                    {QStringLiteral("reason"), QStringLiteral("MY_GRIDSQUARE: %1 → %2").arg(previous, grid)},
                    {QStringLiteral("qsoId"), match.id}};
            }
            if (failed || !db.commit()) { db.rollback(); ++tally.errors; }
            else tally.rows << ownRows;
        }
    }
    recordQslImport(QStringLiteral("LoTW"), QStringLiteral("lotw"), tally, !automatic);
    const int confirmed = tally.confirmed;
    const int already = tally.already;
    const int notFound = tally.notFound;
    const int invalid = tally.invalid;
    const QStringList& missing = tally.missing;

    // Il segno dell'ultimo scarico si sposta solo con lo scarico di tutto: uno
    // scarico per periodo lo porterebbe avanti e il prossimo "solo le nuove"
    // salterebbe le conferme degli altri QSO arrivate nel frattempo.
    const QString previousCursor=m_db.setting(QStringLiteral("lotw.last_qsl"));
    const QString nextCursor=confirmations::lotwCursorAfterSync(previousCursor,report.lastQsl,full,ranged,
                                                               tally.errors,tally.ambiguous,tally.invalid);
    if (nextCursor!=previousCursor)
        m_db.setSetting(QStringLiteral("lotw.last_qsl"),nextCursor);
    m_db.setSetting(QStringLiteral("lotw.last_sync_at"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));

    m_lotwStatus = tr("LoTW: %1 new confirmations, %2 already marked, %3 not in the log")
                       .arg(confirmed).arg(already).arg(notFound);
    if (tally.detailsUpdated > 0)
        m_lotwStatus += tr("; %1 previously confirmed QSO(s) updated with LoTW location details").arg(tally.detailsUpdated);
    if (tally.detailConflicts > 0)
        m_lotwStatus += tr("; %1 QSO(s) have location differences to review (first 10 in activity)").arg(tally.detailConflicts);
    if (tally.errors > 0)
        m_lotwStatus += tr("; %1 database error(s), download cursor not advanced").arg(tally.errors);
    if (tally.ambiguous > 0 || tally.invalid > 0)
        m_lotwStatus += tr("; %1 ambiguous and %2 invalid records, download cursor not advanced").arg(tally.ambiguous).arg(tally.invalid);
    if (!ranged && full && (tally.errors || tally.ambiguous || tally.invalid) && nextCursor!=previousCursor)
        m_lotwStatus += tr("; the next sync will recheck the full history");
    m_db.setSetting(QStringLiteral("lotw.last_result"), m_lotwStatus);
    addActivity(QStringLiteral("LOTW"), m_lotwStatus, tally.errors > 0 ? QStringLiteral("error") : (tally.ambiguous > 0 || tally.invalid > 0 || tally.detailConflicts > 0) ? QStringLiteral("warning") : confirmed > 0 ? QStringLiteral("success") : QStringLiteral("info"));
    for (const QString& m : missing)
        addActivity(QStringLiteral("LOTW"), tr("  not in the log: %1").arg(m), QStringLiteral("warning"));
    if (invalid > 0)
        addActivity(QStringLiteral("LOTW"), tr("  %1 records need review because required data is missing or inconsistent").arg(invalid), QStringLiteral("warning"));

    if (confirmed > 0 || tally.detailsUpdated > 0)
        confirmationsApplied(QStringLiteral("LOTW"), dxccBefore, ft2Before);
    emit lotwChanged();
}

DecoLogController::ConfirmTally DecoLogController::applyConfirmations(const QString& service,
                                                                      const QList<AdifRecord>& list,
                                                                      const QList<qint64>& onlyProfiles,
                                                                      const QList<qint64>& exceptProfiles,
                                                                      const QString& label, const QString& account)
{
    ConfirmTally t;
    QSqlDatabase db = m_db.connection();
    // Le entita' gia' confermate (LoTW o cartolina) prima di questo scarico:
    // una conferma nuova di un'entita' fuori da qui e' un DXCC nuovo.
    const bool countsForDxcc = service == QLatin1String("lotw") || service == QLatin1String("card");
    QSet<int> dxccBefore;
    if (countsForDxcc) {
        QSqlQuery q(db);
        if (q.exec(QStringLiteral("SELECT DISTINCT qso.dxcc FROM qso JOIN qsl_status s ON s.qso_id = qso.id "
                                  "WHERE qso.deleted = 0 AND qso.dxcc > 0 AND s.rcvd = 'Y' "
                                  "AND s.service IN ('lotw', 'card')"))) {
            while (q.next())
                dxccBefore.insert(q.value(0).toInt());
        }
    }
    QSet<int> dxccNow = dxccBefore;
    QSqlQuery one(db);
    one.prepare(QStringLiteral("SELECT IFNULL(dxcc, 0), IFNULL(country, '') FROM qso WHERE id = ?"));
    QSqlQuery known(db);
    known.prepare(QStringLiteral("SELECT COUNT(*) FROM qso WHERE deleted = 0 AND call = ?"));
    // Le righe del riepilogo: tante, ma non infinite (il primo scarico di
    // tutto LoTW sono decine di migliaia di conferme).
    constexpr int kRows = 20000;
    auto row = [&](const AdifRecord& c, const QString& kind, const QString& reason, qint64 id) {
        if (t.rows.size() >= kRows)
            return QVariantMap{};
        const QString iso = LogDatabase::isoFromAdif(c.value(QStringLiteral("QSO_DATE")), c.value(QStringLiteral("TIME_ON")));
        const QDateTime on = QDateTime::fromString(iso, Qt::ISODate);
        QString station = c.value(QStringLiteral("STATION_CALLSIGN")).trimmed().toUpper();
        if (station.isEmpty())
            station = c.value(QStringLiteral("OWNCALL")).trimmed().toUpper();
        QString mode = c.value(QStringLiteral("SUBMODE")).trimmed().toUpper();
        if (mode.isEmpty())
            mode = c.value(QStringLiteral("MODE")).trimmed().toUpper();
        QString displayBand=c.value(QStringLiteral("BAND")).trimmed().toLower();
        if (displayBand.isEmpty()) {
            bool validFrequency=false;
            const double frequency=c.value(QStringLiteral("FREQ")).trimmed().toDouble(&validFrequency);
            if (validFrequency && std::isfinite(frequency) && frequency>0) displayBand=bands::fromMhz(frequency);
        }
        return QVariantMap{
            {QStringLiteral("label"), label.isEmpty() ? service : label},
            {QStringLiteral("service"), service},
            {QStringLiteral("account"), account},
            {QStringLiteral("kind"), kind},
            {QStringLiteral("on"), iso},
            {QStringLiteral("utc"), on.isValid() ? on.toUTC().toString(dates::shortFormat() + QStringLiteral(" HH:mm"))
                                                 : QString()},
            {QStringLiteral("call"), c.value(QStringLiteral("CALL")).trimmed().toUpper()},
            {QStringLiteral("band"), displayBand},
            {QStringLiteral("mode"), mode},
            // Il modo come lo scrive il servizio: eQSL lo vuole identico per la cartolina.
            {QStringLiteral("rawMode"), c.value(QStringLiteral("MODE")).trimmed().toUpper()},
            {QStringLiteral("station"), station},
            {QStringLiteral("reason"), reason},
            {QStringLiteral("qsoId"), id},
        };
    };
    const bool transaction = db.transaction();
    if (!transaction) { ++t.errors; return t; }
    int detailConflictWarnings=0;
    for (const AdifRecord& c : list) {
        std::optional<AdifRecord> before;
        if (service == QLatin1String("lotw")) {
            const auto match = m_db.applyConfirmation(service, c, 1800, onlyProfiles, exceptProfiles, false, true);
            if (match.id > 0) before = m_db.record(match.id);
        }
        const ConfirmationResult r = m_db.applyConfirmation(service, c, 1800, onlyProfiles, exceptProfiles,
                                                           service == QLatin1String("lotw"));
        if (before && (r.status == ConfirmationResult::Status::Confirmed || r.status == ConfirmationResult::Status::AlreadyConfirmed)) {
            const auto after = m_db.record(r.id);
            if (after) {
                QStringList changes;
                QStringList ownChanges;
                for (const QString& field : {QStringLiteral("GRIDSQUARE"), QStringLiteral("STATE"), QStringLiteral("CNTY"),
                                             QStringLiteral("CQZ"), QStringLiteral("ITUZ"), QStringLiteral("DXCC"),
                                             QStringLiteral("IOTA"), QStringLiteral("CONT"), QStringLiteral("COUNTRY"),
                                             QStringLiteral("MY_GRIDSQUARE")}) {
                    const QString oldValue = before->value(field), newValue = after->value(field);
                    if (oldValue != newValue) {
                        const QString change = QStringLiteral("%1: %2 → %3").arg(field, oldValue, newValue);
                        if (field == QLatin1String("MY_GRIDSQUARE")) ownChanges << change;
                        else changes << change;
                    }
                }
                if (!changes.isEmpty()) {
                    const auto m = row(c, QStringLiteral("details_updated"), changes.join(QStringLiteral("; ")), r.id);
                    if (!m.isEmpty()) t.rows << m;
                }
                if (!ownChanges.isEmpty()) {
                    const auto m = row(c, QStringLiteral("own_location_updated"), ownChanges.join(QStringLiteral("; ")), r.id);
                    if (!m.isEmpty()) t.rows << m;
                }
            }
        }
        if (!r.detailConflicts.isEmpty() && (r.status == ConfirmationResult::Status::Confirmed || r.status == ConfirmationResult::Status::AlreadyConfirmed)) {
            ++t.detailConflicts;
            const QVariantMap conflictRow = row(c, QStringLiteral("location_conflict"), r.detailConflicts.join(QStringLiteral(", ")), r.id);
            if (!conflictRow.isEmpty()) t.rows << conflictRow;
            if (detailConflictWarnings++ < 10)
                addActivity(QStringLiteral("LOTW"), tr("%1 %2 %3: location differs from LoTW (%4); review the QSO")
                            .arg(c.value(QStringLiteral("CALL")), c.value(QStringLiteral("QSO_DATE")), c.value(QStringLiteral("TIME_ON")), r.detailConflicts.join(QStringLiteral(", "))), QStringLiteral("warning"));
        }
        if ((r.status == ConfirmationResult::Status::Confirmed || r.status == ConfirmationResult::Status::AlreadyConfirmed) && r.id > 0)
            t.matchedIds << r.id;
        switch (r.status) {
        case ConfirmationResult::Status::Confirmed: {
            ++t.confirmed;
            QVariantMap m = row(c, QStringLiteral("new"), QString(), r.id);
            if (m.isEmpty())
                break;
            one.bindValue(0, r.id);
            if (one.exec() && one.next()) {
                const int dxcc = one.value(0).toInt();
                m.insert(QStringLiteral("dxcc"), dxcc);
                const QString name = dxcc > 0 ? m_countries.nameFor(dxcc) : QString();
                m.insert(QStringLiteral("country"), name.isEmpty() ? one.value(1).toString() : name);
                if (countsForDxcc && dxcc > 0 && !dxccNow.contains(dxcc)) {
                    m.insert(QStringLiteral("newDxcc"), true);
                    dxccNow.insert(dxcc);
                }
            }
            t.rows << m;
            break;
        }
        case ConfirmationResult::Status::AlreadyConfirmed: ++t.already; if (r.detailsUpdated) ++t.detailsUpdated; break;
        case ConfirmationResult::Status::Ambiguous: {
            ++t.ambiguous;
            QVariantMap m = row(c, QStringLiteral("ambiguous"), r.message, 0);
            if (!m.isEmpty()) {
                const QVariantMap details=confirmations::ambiguousCandidateSummary(m_db,r.candidates);
                for (auto it=details.cbegin(); it!=details.cend(); ++it) m.insert(it.key(),it.value());
                t.rows << m;
            }
            break;
        }
        case ConfirmationResult::Status::NotFound: {
            // Check the other scopes without changing their confirmations.
            if (!exceptProfiles.isEmpty() || !onlyProfiles.isEmpty()) {
                const auto other = m_db.applyConfirmation(service, c, 1800, exceptProfiles, onlyProfiles, false, true);
                if (other.status == ConfirmationResult::Status::Error) {
                    ++t.errors;
                    const auto m = row(c, QStringLiteral("database_error"), other.message, 0);
                    if (!m.isEmpty()) t.rows << m;
                    break;
                }
                if (other.status == ConfirmationResult::Status::Ambiguous) {
                    ++t.ambiguous;
                    QVariantMap m = row(c, QStringLiteral("ambiguous"), other.message, 0);
                    if (!m.isEmpty()) {
                        const QVariantMap details = confirmations::ambiguousCandidateSummary(m_db, other.candidates);
                        for (auto it = details.cbegin(); it != details.cend(); ++it) m.insert(it.key(), it.value());
                        t.rows << m;
                    }
                    break;
                }
                if (other.status == ConfirmationResult::Status::Confirmed || other.status == ConfirmationResult::Status::AlreadyConfirmed) {
                    if (!m_confirmDownloadId.isEmpty() && m_confirmProcessedIds.value(m_confirmDownloadId).contains(other.id))
                        break;
                    const auto m = row(c, QStringLiteral("other_profile"),
                                       tr("QSO belongs to another station profile; check its account download"), other.id);
                    if (!m.isEmpty()) t.rows << m;
                    break;
                }
            }
            if ((service == QLatin1String("qrz") || service == QLatin1String("eqsl")) && !m_confirmDownloadId.isEmpty()) {
                const QByteArray fingerprint = QCryptographicHash::hash(adif::writeRecord(c).toUtf8(), QCryptographicHash::Sha256);
                if (m_confirmMissingFingerprints.value(m_confirmDownloadId).contains(fingerprint)) break;
                t.missingFingerprints.insert(fingerprint);
            }
            ++t.notFound;
            if (t.missing.size() < 10)
                t.missing << r.message;
            // Perche' non si trova: il nominativo non c'e' proprio, o c'e' ma
            // non a quell'ora su quella banda e con quel modo.
            known.bindValue(0, c.value(QStringLiteral("CALL")).trimmed().toUpper());
            const bool callKnown = known.exec() && known.next() && known.value(0).toInt() > 0;
            const bool satellite = c.value(QStringLiteral("PROP_MODE")).trimmed().compare(QLatin1String("SAT"),Qt::CaseInsensitive)==0;
            const QVariantMap m = row(c, QStringLiteral("notfound"),
                                      callKnown && satellite ? tr("no QSO with this call within 30 minutes on this band and mode for satellite %1").arg(c.value(QStringLiteral("SAT_NAME")))
                                      : callKnown ? tr("no QSO with this call within 30 minutes on this band and mode")
                                                : tr("this call is not in the log"),
                                      0);
            if (!m.isEmpty())
                t.rows << m;
            break;
        }
        case ConfirmationResult::Status::Invalid:
        case ConfirmationResult::Status::Error: {
            if (r.status == ConfirmationResult::Status::Error) ++t.errors; else ++t.invalid;
            const QVariantMap m = row(c, r.status == ConfirmationResult::Status::Error ? QStringLiteral("database_error") : QStringLiteral("invalid"),
                                      r.message.isEmpty() ? tr("call, band or date missing") : r.message, 0);
            if (!m.isEmpty())
                t.rows << m;
            break;
        }
        }
    }
    if (!db.commit()) { db.rollback(); ++t.errors; t.confirmed=0; t.already=0; t.detailsUpdated=0; t.rows.clear(); }
    return t;
}

void DecoLogController::recordQslImport(const QString& label, const QString& service, const ConfirmTally& t,
                                        bool manual, const QString& error)
{
    // Persist only matches needed to reconcile a previous other-profile row.
    QSet<qint64> otherProfileIds;
    if (!m_confirmDownloadId.isEmpty() && service != QLatin1String("lotw")) {
        for (const QVariant& value : m_qslImport.value(QStringLiteral("rows")).toList()) {
            const QVariantMap previous = value.toMap();
            if (previous.value(QStringLiteral("downloadId")).toString() == m_confirmDownloadId &&
                previous.value(QStringLiteral("kind")).toString() == QLatin1String("other_profile"))
                otherProfileIds.insert(previous.value(QStringLiteral("qsoId")).toLongLong());
        }
    }
    QVariantList relevantMatchedIds;
    for (const QVariant& id : t.matchedIds) {
        if (otherProfileIds.contains(id.toLongLong())) relevantMatchedIds << id;
    }
    QVariantList runs;
    for (const QVariant& v : m_qslImport.value(QStringLiteral("runs")).toList()) {
        if (v.toMap().value(QStringLiteral("label")).toString() != label)
            runs << v;
    }
    runs << QVariantMap{{QStringLiteral("label"), label},
                        {QStringLiteral("service"), service},
                        {QStringLiteral("when"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
                        {QStringLiteral("whenText"), QDateTime::currentDateTime().toString(dates::shortFormat() + QStringLiteral(" HH:mm"))},
                        {QStringLiteral("confirmed"), t.confirmed},
                        {QStringLiteral("already"), t.already},
                        {QStringLiteral("downloadId"), service == QLatin1String("lotw") ? QString() : m_confirmDownloadId},
                        {QStringLiteral("matchedIds"), relevantMatchedIds},
                        {QStringLiteral("detailConflicts"), t.detailConflicts},
                        {QStringLiteral("ambiguous"), t.ambiguous},
                        {QStringLiteral("notFound"), t.notFound},
                        {QStringLiteral("invalid"), t.invalid},
                        {QStringLiteral("databaseErrors"), t.errors},
                        // Uno scarico non riuscito resta nel riepilogo, col motivo:
                        // prima la finestra restava vuota e non si capiva perche'.
                        {QStringLiteral("error"), error}};
    QVariantList rows;
    for (const QVariant& v : m_qslImport.value(QStringLiteral("rows")).toList()) {
        if (v.toMap().value(QStringLiteral("label")).toString() != label)
            rows << v;
    }
    for (const QVariant& value : t.rows) {
        QVariantMap item = value.toMap();
        if (service != QLatin1String("lotw")) item.insert(QStringLiteral("downloadId"), m_confirmDownloadId);
        rows << item;
    }
    m_qslImport = {{QStringLiteral("runs"), runs}, {QStringLiteral("rows"), rows}};
    m_db.setSetting(QStringLiteral("qsl.import_summary"),
                    QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(m_qslImport)).toJson(QJsonDocument::Compact)));
    emit qslImportChanged();
    if (manual && (!t.rows.isEmpty() || !error.isEmpty()))
        emit qslImportReady();
}

void DecoLogController::clearQslImport()
{
    m_qslImport.clear();
    m_db.setSetting(QStringLiteral("qsl.import_summary"), QString());
    emit qslImportChanged();
}

QString DecoLogController::exportLotwReport(const QUrl& file) const
{
    if (!file.isLocalFile()) return tr("Choose a local file.");
    if (reportDestinationIsProtected(file.toLocalFile(),m_db.path())) return tr("Choose a file other than the log database");
    const QString report=core::lotwreporttext::format(m_qslImport);
    if (report.isEmpty()) return tr("No LoTW download report is available.");
    QSaveFile out(file.toLocalFile());
    const QByteArray bytes=report.toUtf8();
    if (!out.open(QIODevice::WriteOnly) || out.write(bytes)!=bytes.size() || !out.commit())
        return tr("Could not save LoTW report: %1").arg(out.errorString());
    return {};
}

QString DecoLogController::requestEqslCard(const QVariantMap& row)
{
    QString credential = row.value(QStringLiteral("account")).toString();
    if (credential.isEmpty())
        credential = QStringLiteral("eqsl");
    EqslCardFetcher::Request r;
    r.user = m_credentials->account(credential);
    r.call = row.value(QStringLiteral("call")).toString();
    r.on = QDateTime::fromString(row.value(QStringLiteral("on")).toString(), Qt::ISODate).toUTC();
    r.band = row.value(QStringLiteral("band")).toString();
    r.mode = row.value(QStringLiteral("rawMode")).toString();
    if (r.mode.isEmpty())
        r.mode = row.value(QStringLiteral("mode")).toString();
    const QString key = EqslCardFetcher::keyOf(r);
    if (r.user.isEmpty() || !m_credentials->hasSecret(credential)) {
        QMetaObject::invokeMethod(this, [this, key] {
            emit eqslCardReady(key, QString(), tr("eQSL: no account in Setup → QSL services"));
        }, Qt::QueuedConnection);
        return key;
    }
    m_eqslCards.setCacheDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
                            + QStringLiteral("/cache/eqsl"));
    // Gia' scaricata: niente password, niente eQSL.
    if (!m_eqslCards.cachedFile(key).isEmpty()) {
        m_eqslCards.fetch(r);
        return key;
    }
    m_credentials->readSecret(credential, [this, r](const QString& secret, const QString& error) {
        if (secret.isEmpty()) {
            emit eqslCardReady(EqslCardFetcher::keyOf(r), QString(), tr("eQSL: password not available (%1)").arg(error));
            return;
        }
        EqslCardFetcher::Request with = r;
        with.password = secret;
        m_eqslCards.fetch(with);
    });
    return key;
}

void DecoLogController::confirmationsApplied(const QString& category, const QSet<QString>& dxccBefore,
                                             const QSet<QString>& ft2Before)
{
    timed(tr("reloading the log table"), [this] { m_model->reload(); });
    m_awardsDirty = m_globalAwardsDirty = true;
    emit logChanged();
    m_decoLink.resendSnapshot();
    refreshCallInfo();
    // I nuovi DXCC confermati meritano una riga a parte.
    for (const QString& key : confirmedAwardKeys(QStringLiteral("dxcc")) - dxccBefore)
        addActivity(category, tr("New DXCC confirmed: %1").arg(m_countries.nameFor(key.toInt())),
                    QStringLiteral("highlight"));
    for (const QString& key : confirmedAwardKeys(QStringLiteral("ft2")) - ft2Before)
        addActivity(category, tr("New FT2 Award entity confirmed: %1").arg(m_countries.nameFor(key.toInt())),
                    QStringLiteral("highlight"));
}

namespace {

QString confirmLabel(const QString& service)
{
    return service == QLatin1String("qrz") ? QStringLiteral("QRZ") : QStringLiteral("eQSL");
}

} // namespace

QList<DecoLogController::ConfirmAccount> DecoLogController::confirmAccounts(const QString& service) const
{
    // La chiave di QRZ Logbook sta sotto "qrzlogbook"; eQSL vuole anche il nome.
    const QString base = service == QLatin1String("qrz") ? QStringLiteral("qrzlogbook") : service;
    auto usable = [this, &service](const QString& credential) {
        return m_credentials->hasSecret(credential)
               && (service != QLatin1String("eqsl") || !m_credentials->account(credential).trimmed().isEmpty());
    };
    QList<ConfirmAccount> out;
    QList<qint64> own;
    for (const StationProfile& p : m_db.stationProfiles(false)) {
        const QString credential = CredentialStore::profileService(base, p.id);
        if (!usable(credential))
            continue;
        own << p.id;
        ConfirmAccount a;
        a.service = service;
        a.credential = credential;
        a.key = CredentialStore::profileService(service, p.id);
        a.label = confirmLabel(service) + QLatin1Char(' ') + (p.stationCallsign.isEmpty() ? p.name : p.stationCallsign);
        a.only = {p.id};
        out << a;
    }
    if (usable(base)) {
        ConfirmAccount a;
        a.service = service;
        a.credential = base;
        a.key = service;
        a.label = confirmLabel(service);
        a.except = own;
        out.prepend(a);
    }
    return out;
}

void DecoLogController::syncConfirmations(const QString& service, bool full)
{
    startConfirmations(service, full, QDate(), QDate());
}

void DecoLogController::syncConfirmationsRange(const QString& service, const QString& fromIso, const QString& toIso)
{
    const QDate from = QDate::fromString(fromIso.trimmed(), Qt::ISODate);
    const QDate to = QDate::fromString(toIso.trimmed(), Qt::ISODate);
    if (!from.isValid() && !to.isValid()) {
        startConfirmations(service, true, QDate(), QDate());
        return;
    }
    if (from.isValid() && to.isValid() && from > to) {
        if (confirmBusy())
            return;
        m_confirmFailed = true;
        m_confirmStatus = tr("%1: the period starts after it ends").arg(confirmLabel(service));
        addActivity(confirmLabel(service).toUpper(), m_confirmStatus, QStringLiteral("warning"));
        emit confirmChanged();
        return;
    }
    startConfirmations(service, true, from, to);
}

void DecoLogController::startConfirmations(const QString& service, bool full, const QDate& from, const QDate& to)
{
    if (confirmBusy() || !m_db.isOpen())
        return;
    if (service != QLatin1String("eqsl") && service != QLatin1String("qrz"))
        return;
    m_confirmOrigin = m_db.sessionToken();
    if (!m_confirmOrigin) {
        m_confirmFailed=true; m_confirmAuto=false;
        m_confirmStatus=tr("Confirmations: cannot verify the open log; reopen it before syncing");
        emit confirmChanged(); return;
    }
    const QList<ConfirmAccount> accounts = confirmAccounts(service);
    if (accounts.isEmpty()) {
        m_confirmOrigin.reset();
        m_confirmFailed = true;
        m_confirmStatus = service == QLatin1String("qrz")
                              ? tr("QRZ: add the logbook API key in Setup → QSL services")
                              : tr("eQSL: add username and password in Setup → QSL services");
        addActivity(confirmLabel(service).toUpper(), m_confirmStatus, QStringLiteral("warning"));
        emit confirmChanged();
        return;
    }
    // Il tentativo, riuscito o no, sposta l'orario dello scarico automatico;
    // "da quando" lo sposta solo uno scarico riuscito, account per account.
    m_db.setSetting(service + QStringLiteral(".last_attempt_at"),
                    QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    m_confirmQueue = accounts;
    m_confirmDownloaded.clear();
    m_confirmDownloadIds.clear();
    m_confirmProcessedIds.clear();
    m_confirmMissingFingerprints.clear();
    m_confirmFingerprint.clear();
    m_confirmDownloadId.clear();
    m_confirmCancelled = false;
    // Each credential may be shared by multiple profiles with different
    // cursors. The oldest requested window covers every account safely.
    m_confirmSharedSince = QDateTime();
    bool firstWindow = true;
    if (!from.isValid() && !to.isValid()) {
        for (const ConfirmAccount& account : accounts) {
            const QDateTime last = QDateTime::fromString(m_db.setting(account.key + QStringLiteral(".last_sync_at")), Qt::ISODate);
            const bool retry = m_db.setting(account.key + QStringLiteral(".retry_full")) == QLatin1String("1");
            const QDateTime window = confirmations::downloadSince(last, full || retry);
            if (!window.isValid()) { m_confirmSharedSince = {}; break; }
            if (firstWindow || window < m_confirmSharedSince) m_confirmSharedSince = window;
            firstWindow = false;
        }
    }
    m_confirmFull = full;
    m_confirmFrom = from;
    m_confirmTo = to;
    m_confirmFailed = false;
    m_confirmIssues.clear();
    startNextConfirmAccount();
}

void DecoLogController::abortConfirmationsForChangedLog()
{
    m_confirmQueue.clear(); m_confirmOrigin.reset(); m_confirmStarting.clear(); m_confirmService.clear();
    m_confirmDownloaded.clear(); m_confirmDownloadIds.clear(); m_confirmProcessedIds.clear(); m_confirmMissingFingerprints.clear(); m_confirmFingerprint.clear(); m_confirmDownloadId.clear();
    m_confirmFrom=QDate(); m_confirmTo=QDate(); m_confirmAuto=false; m_confirmFailed=true; m_confirmIssues.clear();
    m_confirmStatus=tr("Confirmations: the log changed during download; no further confirmations were applied");
    emit confirmChanged();
}

void DecoLogController::startNextConfirmAccount()
{
    if (!m_confirmOrigin || !m_db.matchesSessionToken(*m_confirmOrigin)) {
        abortConfirmationsForChangedLog(); return;
    }
    if (m_confirmAuto && m_confirmService == QLatin1String("qrz") && !m_confirmQrzAuto)
        m_confirmQueue.clear();
    if (m_confirmQueue.isEmpty()) {
        m_confirmStatus = m_confirmCancelled ? tr("Confirmation download cancelled")
                                            : m_confirmIssues.appendToStatus(m_confirmStatus);
        m_confirmOrigin.reset();
        m_confirmDownloaded.clear();
        m_confirmDownloadIds.clear();
        m_confirmProcessedIds.clear();
        m_confirmMissingFingerprints.clear();
        m_confirmFingerprint.clear();
        m_confirmDownloadId.clear();
        m_confirmService.clear();
        // Un periodo vale per questo scarico soltanto.
        m_confirmFrom = QDate();
        m_confirmTo = QDate();
        // Finito uno scarico automatico, tocca all'altro servizio se e' ora.
        if (std::exchange(m_confirmAuto, false))
            QTimer::singleShot(10'000, this, &DecoLogController::checkConfirmSchedule);
        emit confirmChanged();
        return;
    }
    m_confirmAccount = m_confirmQueue.takeFirst();
    m_confirmFingerprint.clear();
    m_confirmDownloadId.clear();
    const ConfirmAccount a = m_confirmAccount;
    const bool ranged = m_confirmFrom.isValid() || m_confirmTo.isValid();
    const QString retryFullKey = a.key + QStringLiteral(".retry_full");
    if (!ranged && m_confirmFull && !m_db.setSettingChecked(retryFullKey, QStringLiteral("1"))) {
        m_confirmFailed = true;
        m_confirmIssues.record(a.label);
        m_confirmStatus = tr("Cannot save confirmation retry state; download not started");
        addActivity(confirmLabel(a.service).toUpper(), m_confirmStatus, QStringLiteral("error"));
        recordQslImport(a.label, a.service, {}, !m_confirmAuto, m_confirmStatus);
        startNextConfirmAccount();
        return;
    }
    // Un periodo si chiede per intero, non dall'ultimo scarico.
    const QDateTime since = ranged ? QDateTime() : m_confirmSharedSince;
    const QDate from = m_confirmFrom;
    const QDate to = m_confirmTo;
    m_confirmStarting = a.service;
    m_confirmService = a.service;
    m_confirmStatus = ranged
        ? tr("%1: downloading the confirmations of the QSOs from %2 to %3…")
              .arg(a.label,
                   from.isValid() ? dates::show(from.toString(Qt::ISODate)) : QStringLiteral("…"),
                   to.isValid() ? dates::show(to.toString(Qt::ISODate)) : QStringLiteral("…"))
        : since.isValid()
              ? tr("%1: downloading the confirmations since %2…")
                    .arg(a.label, dates::show(since.date().toString(Qt::ISODate)))
              : tr("%1: downloading all the confirmations…").arg(a.label);
    emit confirmChanged();
    const QString account = m_credentials->account(a.credential);
    m_credentials->readSecret(a.credential, [this, a, account, since, from, to](const QString& secret, const QString& error) {
        m_confirmStarting.clear();
        if (!m_confirmOrigin || !m_db.matchesSessionToken(*m_confirmOrigin)) {
            abortConfirmationsForChangedLog(); return;
        }
        if (m_confirmCancelled) { startNextConfirmAccount(); return; }
        if (m_confirmAuto && a.service == QLatin1String("qrz") && !m_confirmQrzAuto) {
            startNextConfirmAccount();
            return;
        }
        if (!error.isEmpty() || secret.trimmed().isEmpty() || !m_credentials->hasSecret(a.credential)
            || (a.service == QLatin1String("eqsl") && account.trimmed().isEmpty())) {
            confirmations::Report failed;
            failed.service = a.service;
            failed.error = tr("%1: password or key not available (%2)").arg(a.label, error);
            onConfirmationReport(failed);
            return;
        }
        QCryptographicHash fingerprint(QCryptographicHash::Sha256);
        fingerprint.addData(a.service.toUtf8());
        fingerprint.addData(QByteArray(1, '\0'));
        if (a.service == QLatin1String("eqsl")) fingerprint.addData(account.trimmed().toUpper().toUtf8());
        fingerprint.addData(QByteArray(1, '\0'));
        fingerprint.addData(secret.toUtf8());
        m_confirmFingerprint = fingerprint.result();
        if (!m_confirmDownloadIds.contains(m_confirmFingerprint))
            m_confirmDownloadIds.insert(m_confirmFingerprint, QUuid::createUuid().toString(QUuid::WithoutBraces));
        m_confirmDownloadId = m_confirmDownloadIds.value(m_confirmFingerprint);
        const auto cached = m_confirmDownloaded.constFind(m_confirmFingerprint);
        if (cached != m_confirmDownloaded.cend()) {
            const confirmations::Report report = cached.value();
            m_confirmStarting = a.service;
            QTimer::singleShot(0, this, [this, report] {
                m_confirmStarting.clear();
                if (m_confirmCancelled) { startNextConfirmAccount(); return; }
                onConfirmationReport(report);
            });
            return;
        }
        addActivity(confirmLabel(a.service).toUpper(), m_confirmStatus);
        if (a.service == QLatin1String("qrz"))
            m_confirmDownloader.downloadQrz(secret, since.isValid() ? since.date() : QDate(), from, to);
        else
            m_confirmDownloader.downloadEqsl(account, secret, since, from, to);
        emit confirmChanged();
    });
}

// ── I QSO rimasti nel log di Decodium e negli altri log ADIF ──────────────────
//
// Decodium scrive ogni QSO anche in decodium_log.adi. Ogni cinque minuti si
// guardano quelli registrati dall'ultimo controllo (con dieci minuti di
// margine) e si salvano quelli che il log non conosce. Il segno di fin dove si
// e' guardato e' uno solo per tutti i log: i QSO fatti mentre era aperto un
// altro log (una gara) sono arrivati a quello, e non si tirano dentro qui.
//
// Allo stesso modo si tengono d'occhio altri log ADIF scelti dall'operatore:
// fldigi, WSJT-X, JTDX, o qualunque programma che scrive un .adi. Per quelli si
// parte dal momento in cui si aggiungono; il passato si prende a mano.

namespace {

// Quelli degli ultimi tre minuti no: stanno ancora arrivando via UDP.
constexpr int kRecoveryLagSeconds = 180;
constexpr int kRecoveryMarginSeconds = 600;
constexpr int kRecoveryFirstDays = 7;
// Oltre questi, tutti insieme: una transazione, la tabella ricaricata una
// volta, una riga sola nel registro e niente callbook per ognuno.
constexpr int kRecoveryOneByOne = 20;

QString watchKey(const QString& path)
{
    return QString::fromLatin1(QCryptographicHash::hash(QDir::cleanPath(path).toLower().toUtf8(),
                                                        QCryptographicHash::Sha1)
                                   .toHex()
                                   .left(16));
}

QDateTime settingTime(const QString& key)
{
    return QDateTime::fromString(QSettings().value(key).toString(), Qt::ISODate);
}

} // namespace

void DecoLogController::setDecodiumRecovery(bool on)
{
    if (on == m_recoveryEnabled)
        return;
    m_recoveryEnabled = on;
    QSettings().setValue(QStringLiteral("decodium/recoverFromLog"), on);
    emit recoveryChanged();
    if (on)
        QTimer::singleShot(0, this, &DecoLogController::checkDecodiumRecovery);
}

void DecoLogController::setDecodiumLogPath(const QString& path)
{
    const QString clean = path.trimmed();
    if (clean == m_decodiumLogPath)
        return;
    m_decodiumLogPath = clean;
    QSettings().setValue(QStringLiteral("decodium/logPath"), clean);
    emit recoveryChanged();
}

QString DecoLogController::decodiumLogInUse() const
{
    if (!m_decodiumLogPath.isEmpty())
        return QFileInfo(m_decodiumLogPath).isFile() ? m_decodiumLogPath : QString();
    return decodiumlog::candidates().value(0);
}

DecoLogController::RecoverySource DecoLogController::decodiumSource() const
{
    RecoverySource s;
    s.path = decodiumLogInUse();
    s.label = QStringLiteral("Decodium");
    s.untilKey = QStringLiteral("decodium/recoveredUntil");
    s.source = QStringLiteral("decodium_adif");
    s.category = QStringLiteral("DECODIUM");
    s.decodium = true;
    return s;
}

QList<DecoLogController::RecoverySource> DecoLogController::watchSources(bool enabledOnly) const
{
    QList<RecoverySource> out;
    for (const QVariant& v : QSettings().value(QStringLiteral("watch/files")).toList()) {
        const QVariantMap m = v.toMap();
        if (enabledOnly && !m.value(QStringLiteral("enabled"), true).toBool())
            continue;
        RecoverySource s;
        s.path = m.value(QStringLiteral("path")).toString();
        s.label = m.value(QStringLiteral("label")).toString();
        if (s.label.isEmpty())
            s.label = QFileInfo(s.path).fileName();
        s.untilKey = QStringLiteral("watch/until/") + watchKey(s.path);
        s.source = QStringLiteral("adif_watch");
        s.category = QStringLiteral("ADIF");
        out << s;
    }
    return out;
}

QVariantList DecoLogController::adifWatches() const
{
    QVariantList out;
    const QVariantList stored = QSettings().value(QStringLiteral("watch/files")).toList();
    for (const QVariant& v : stored) {
        QVariantMap m = v.toMap();
        const QString path = m.value(QStringLiteral("path")).toString();
        if (m.value(QStringLiteral("label")).toString().isEmpty())
            m.insert(QStringLiteral("label"), QFileInfo(path).fileName());
        m.insert(QStringLiteral("enabled"), m.value(QStringLiteral("enabled"), true).toBool());
        m.insert(QStringLiteral("exists"), QFileInfo(path).isFile());
        m.insert(QStringLiteral("status"), m_recoveryStatuses.value(path));
        m.insert(QStringLiteral("nativePath"), QDir::toNativeSeparators(path));
        out << m;
    }
    return out;
}

QVariantList DecoLogController::adifWatchSuggestions() const
{
    // I log dei programmi che si trovano gia' al loro posto.
    const QString data = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    const QString home = QDir::homePath();
    const QList<QPair<QString, QString>> known{
#if defined(Q_OS_WIN)
        {QStringLiteral("fldigi"), home + QStringLiteral("/fldigi.files/logs/logbook.adif")},
#else
        {QStringLiteral("fldigi"), home + QStringLiteral("/.fldigi/logs/logbook.adif")},
#endif
        {QStringLiteral("WSJT-X"), data + QStringLiteral("/WSJT-X/wsjtx_log.adi")},
        {QStringLiteral("JTDX"), data + QStringLiteral("/JTDX/wsjtx_log.adi")},
        {QStringLiteral("JS8Call"), data + QStringLiteral("/JS8Call/js8call_log.adi")},
    };
    QStringList watched;
    for (const RecoverySource& s : watchSources(false))
        watched << QDir::cleanPath(s.path).toLower();
    QVariantList out;
    for (const auto& [label, path] : known) {
        if (!QFileInfo(path).isFile() || watched.contains(QDir::cleanPath(path).toLower()))
            continue;
        out << QVariantMap{{QStringLiteral("label"), label}, {QStringLiteral("path"), path}};
    }
    return out;
}

void DecoLogController::addAdifWatch(const QString& path, const QString& label)
{
    const QString clean = QDir::cleanPath(path.trimmed());
    if (clean.isEmpty())
        return;
    QVariantList stored = QSettings().value(QStringLiteral("watch/files")).toList();
    for (const QVariant& v : std::as_const(stored)) {
        if (QDir::cleanPath(v.toMap().value(QStringLiteral("path")).toString()).compare(clean, Qt::CaseInsensitive) == 0)
            return;
    }
    const QString name = label.trimmed().isEmpty() ? QFileInfo(clean).fileName() : label.trimmed();
    stored << QVariantMap{{QStringLiteral("path"), clean}, {QStringLiteral("label"), name},
                          {QStringLiteral("enabled"), true}};
    QSettings s;
    s.setValue(QStringLiteral("watch/files"), stored);
    // Da adesso: il passato si prende a mano, con "tutto il file".
    s.setValue(QStringLiteral("watch/until/") + watchKey(clean),
               QDateTime::currentDateTimeUtc().addSecs(-kRecoveryLagSeconds).toString(Qt::ISODate));
    addActivity(QStringLiteral("ADIF"), tr("Keeping an eye on %1 (%2)").arg(name, QDir::toNativeSeparators(clean)));
    emit recoveryChanged();
}

void DecoLogController::removeAdifWatch(const QString& path)
{
    QVariantList stored = QSettings().value(QStringLiteral("watch/files")).toList();
    for (qsizetype i = stored.size() - 1; i >= 0; --i) {
        if (stored.at(i).toMap().value(QStringLiteral("path")).toString() == path)
            stored.removeAt(i);
    }
    QSettings s;
    s.setValue(QStringLiteral("watch/files"), stored);
    s.remove(QStringLiteral("watch/until/") + watchKey(path));
    m_recoveryStatuses.remove(path);
    emit recoveryChanged();
}

void DecoLogController::setAdifWatchEnabled(const QString& path, bool on)
{
    QVariantList stored = QSettings().value(QStringLiteral("watch/files")).toList();
    for (QVariant& v : stored) {
        QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("path")).toString() == path) {
            m.insert(QStringLiteral("enabled"), on);
            v = m;
        }
    }
    QSettings().setValue(QStringLiteral("watch/files"), stored);
    emit recoveryChanged();
}

QDateTime DecoLogController::recoveryFrom(const RecoverySource& source, const QDateTime& to) const
{
    const QDateTime until = settingTime(source.untilKey);
    // Decodium la prima volta guarda indietro una settimana; gli altri file
    // partono da quando si sono aggiunti.
    QDateTime from = until.isValid()    ? until.addSecs(-kRecoveryMarginSeconds)
                   : source.decodium    ? to.addDays(-kRecoveryFirstDays)
                                        : to.addSecs(-kRecoveryMarginSeconds);
    if (from >= to)
        from = to.addSecs(-kRecoveryMarginSeconds);
    return from;
}

void DecoLogController::checkDecodiumRecovery()
{
    if (m_recoveryRunning || !m_recoveryQueue.isEmpty())
        return;
    const QDateTime to = QDateTime::currentDateTimeUtc().addSecs(-kRecoveryLagSeconds);
    if (m_recoveryEnabled) {
        const RecoverySource decodium = decodiumSource();
        m_recoveryQueue << RecoveryJob{decodium, recoveryFrom(decodium, to), to, false};
    }
    for (const RecoverySource& s : watchSources(true))
        m_recoveryQueue << RecoveryJob{s, recoveryFrom(s, to), to, false};
    runNextRecovery();
}

void DecoLogController::recoverFromDecodium(int days)
{
    const QDateTime to = QDateTime::currentDateTimeUtc().addSecs(-kRecoveryLagSeconds);
    m_recoveryQueue << RecoveryJob{decodiumSource(), days > 0 ? to.addDays(-days) : QDateTime(), to, true};
    runNextRecovery();
}

void DecoLogController::checkAdifWatch(const QString& path, int days)
{
    const QDateTime to = QDateTime::currentDateTimeUtc().addSecs(-kRecoveryLagSeconds);
    for (const RecoverySource& s : watchSources(false)) {
        if (s.path == path)
            m_recoveryQueue << RecoveryJob{s, days > 0 ? to.addDays(-days) : QDateTime(), to, true};
    }
    runNextRecovery();
}

void DecoLogController::runNextRecovery()
{
    if (m_recoveryRunning || m_recoveryQueue.isEmpty())
        return;
    startRecovery(m_recoveryQueue.takeFirst());
}

void DecoLogController::startRecovery(const RecoveryJob& job)
{
    if (!m_db.isOpen() || m_db.path().isEmpty() || m_db.path() == QLatin1String(":memory:")) {
        m_recoveryQueue.clear();
        return;
    }
    const RecoverySource& source = job.source;
    if (source.path.isEmpty() || !QFileInfo(source.path).isFile()) {
        const QString status = source.decodium && m_decodiumLogPath.isEmpty()
                                   ? tr("Decodium log not found")
                                   : tr("%1 does not exist").arg(QDir::toNativeSeparators(
                                         source.path.isEmpty() ? m_decodiumLogPath : source.path));
        if (source.decodium)
            m_recoveryStatus = status;
        else
            m_recoveryStatuses.insert(source.path, status);
        if (job.manual)
            addActivity(source.category, status, QStringLiteral("warning"));
        emit recoveryChanged();
        QTimer::singleShot(0, this, &DecoLogController::runNextRecovery);
        return;
    }
    m_recoveryRunning = true;
    emit recoveryChanged();
    // Il file e il confronto con il log su un altro filo: i file crescono con
    // gli anni, e il log puo' avere un milione di QSO.
    const QString dbPath = m_db.path();
    // Per i QSO di Decodium la finestra dei digitali; gli altri programmi
    // (fldigi, scritti a mano) quella piu' larga dei QSO a mano.
    const int window = m_db.dedupWindowSeconds(!source.decodium);
    const int manualWindow = m_db.dedupWindowSeconds(true);
    // Anche gli altri log dell'elenco: un QSO fatto mentre era aperto il log di
    // una gara e' arrivato a quello, e qui non va.
    QStringList others;
    if (m_logs) {
        const QString current = QFileInfo(dbPath).canonicalFilePath();
        for (const QString& p : m_logs->paths()) {
            const QFileInfo info(p);
            if (info.isFile() && info.canonicalFilePath().compare(current, Qt::CaseInsensitive) != 0)
                others << p;
        }
    }
    QPointer<DecoLogController> self(this);
    m_recoveryPool.start([self, job, dbPath, others, window, manualWindow] {
        decodiumlog::Tail tail = decodiumlog::recent(job.source.path, job.from, job.to);
        QList<AdifRecord> missing;
        if (tail.ok) {
            LogDatabase db;
            if (db.open(dbPath)) {
                db.setDedupWindows(window, manualWindow);
                for (const AdifRecord& r : std::as_const(tail.records)) {
                    if (!db.knowsQso(r))
                        missing << r;
                }
                db.close();
            } else {
                tail.ok = false;
                tail.error = QStringLiteral("cannot open the log");
            }
        }
        for (const QString& other : others) {
            if (missing.isEmpty())
                break;
            LogDatabase db;
            if (!db.open(other))
                continue;
            db.setDedupWindows(window, manualWindow);
            QList<AdifRecord> still;
            for (const AdifRecord& r : std::as_const(missing)) {
                if (!db.knowsQso(r))
                    still << r;
            }
            db.close();
            missing = still;
        }
        QMetaObject::invokeMethod(
            self.data(),
            [self, job, tail, missing] {
                if (self)
                    self->finishRecovery(job, tail, missing);
            },
            Qt::QueuedConnection);
    });
}

void DecoLogController::finishRecovery(const RecoveryJob& job, const decodiumlog::Tail& tail,
                                       const QList<AdifRecord>& missing)
{
    m_recoveryRunning = false;
    const RecoverySource& source = job.source;
    const QString when = QDateTime::currentDateTimeUtc().toString(QStringLiteral("HH:mm")) + QStringLiteral("Z");
    auto setStatus = [this, &source](const QString& status) {
        if (source.decodium)
            m_recoveryStatus = status;
        else
            m_recoveryStatuses.insert(source.path, status);
    };
    if (!tail.ok) {
        // Il segno non si sposta: al prossimo giro si riguarda lo stesso tratto.
        const QString status = source.decodium ? tr("%1 · Decodium log not readable: %2").arg(when, tail.error)
                                               : tr("%1 · %2 not readable: %3").arg(when, source.label, tail.error);
        setStatus(status);
        addActivity(source.category, status, QStringLiteral("warning"));
        emit recoveryChanged();
        runNextRecovery();
        return;
    }
    const bool bulk = missing.size() > kRecoveryOneByOne;
    QSqlDatabase db = m_db.connection();
    const bool transaction = bulk && db.transaction();
    int saved = 0;
    int activationDuplicates = 0;
    int activationNeedsReview = 0;
    for (const AdifRecord& r : missing) {
        switch (saveRecoveredQso(r, bulk, source)) {
        case Recovered::Saved: ++saved; break;
        case Recovered::SavedNeedsReview: ++saved; ++activationNeedsReview; break;
        case Recovered::ActivationDuplicate: ++activationDuplicates; break;
        case Recovered::Known:
        case Recovered::Failed: break;
        }
    }
    if (transaction)
        db.commit();
    if (saved > 0) {
        if (m_activation->active()) m_activation->refresh();
        if (bulk)
            timed(tr("reloading the log table"), [this] { m_model->reload(); });
        emit logChanged();
        m_decoLink.resendSnapshot();
        refreshCallInfo();
    }
    const QDateTime until = settingTime(source.untilKey);
    if (!until.isValid() || job.to > until)
        QSettings().setValue(source.untilKey, job.to.toString(Qt::ISODate));

    QString status;
    if (source.decodium)
        status = saved > 0 ? tr("%1 · %n QSO(s) recovered from the Decodium log", "", saved).arg(when)
                           : tr("%1 · nothing missing (%n QSO(s) checked)", "", int(tail.records.size())).arg(when);
    else
        status = saved > 0 ? tr("%1 · %n QSO(s) recovered from %2", "", saved).arg(when, source.label)
                           : tr("%1 · nothing missing (%n QSO(s) checked)", "", int(tail.records.size())).arg(when);
    // Quelli che l'attivazione (o la gara) aperta rifiuta come doppioni, come
    // farebbe con quelli via UDP: si dice, perche' un'attivazione dimenticata
    // aperta li fa sparire.
    if (activationDuplicates > 0)
        status += tr(" · %n skipped as duplicates of the open activation “%1”", "", activationDuplicates)
                      .arg(m_activation->session().title());
    if (activationNeedsReview > 0)
        status += tr(" · %n QSO(s) need activation-period review", "", activationNeedsReview);
    setStatus(status);
    if (saved > 0 || job.manual || activationDuplicates > 0)
        addActivity(source.category, status,
                    activationDuplicates > 0 || activationNeedsReview > 0 ? QStringLiteral("warning")
                    : saved > 0              ? QStringLiteral("success")
                                             : QStringLiteral("info"));
    emit recoveryChanged();
    runNextRecovery();
}

DecoLogController::Recovered DecoLogController::saveRecoveredQso(const AdifRecord& input, bool bulk,
                                                                 const RecoverySource& source)
{
    if (m_db.knowsQso(input)) return Recovered::Known;
    const QString stationCall = input.value(QStringLiteral("STATION_CALLSIGN")).trimmed();
    const QString operatorCall = input.value(QStringLiteral("OPERATOR")).trimmed();
    qint64 profileId = m_db.profileForIdentity(stationCall, operatorCall);
    const auto assignment = m_activation->recoveryAssignment(input);
    const bool inTrackedPeriod = assignment.status == ActivationController::RecoveryAssignment::Status::Resolved;
    const bool needsReview = assignment.status == ActivationController::RecoveryAssignment::Status::Uncertain;
    if (inTrackedPeriod || needsReview) {
        // A current profile is not proof of a historical operator or site.
        if (stationCall.isEmpty() && operatorCall.isEmpty()) profileId = 0;
        else if (profileId > 0 && m_profiles) {
            const auto profile = m_profiles->byId(profileId);
            const auto agrees = [](const QString& reported, const QString& expected) {
                return reported.isEmpty() || (!expected.trimmed().isEmpty() && reported.compare(expected.trimmed(), Qt::CaseInsensitive) == 0);
            };
            if (profile.isEmpty() || !agrees(stationCall, profile.value(QStringLiteral("stationCallsign")).toString()) ||
                !agrees(operatorCall, profile.value(QStringLiteral("operatorCall")).toString())) profileId = 0;
        }
    } else if (profileId == 0 && stationCall.isEmpty() && operatorCall.isEmpty() && m_profiles)
        profileId = m_profiles->activeProfileId();
    else if (profileId == 0 && m_db.stationProfiles(false).size() <= 1 && m_profiles)
        profileId = m_profiles->activeProfileId();
    AdifRecord enriched = input;
    adif::normalizeMode(enriched);
    applyEntity(enriched);
    if (inTrackedPeriod) {
        // Do not allocate or guess a contest serial for a recovered QSO.
        assignment.session.applyTo(enriched, 0);
    } else if (needsReview && enriched.value(QStringLiteral("APP_DECOLOG_ACTIVATION_REVIEW")).isEmpty()) {
        enriched.set(QStringLiteral("APP_DECOLOG_ACTIVATION_REVIEW"), QStringLiteral("PERIOD_UNCERTAIN"));
    }
    const QDateTime at = decodiumlog::loggedAt(input);
    const QString call = enriched.value(QStringLiteral("CALL")).trimmed().toUpper();
    const QString mode = enriched.value(QStringLiteral("SUBMODE")).isEmpty()
        ? enriched.value(QStringLiteral("MODE")) : enriched.value(QStringLiteral("SUBMODE"));
    if (inTrackedPeriod && m_activation->active() &&
        assignment.session.sessionUuid == m_activation->session().sessionUuid &&
        m_activation->isDuplicate(call, enriched.value(QStringLiteral("BAND")), mode))
        return Recovered::ActivationDuplicate;
    const QString sourceApp = source.decodium ? QStringLiteral("Decodium") : source.label;
    const InsertResult r = m_db.insertQso(enriched, source.source, sourceApp, false, profileId);
    if (r.status != InsertResult::Status::Inserted) {
        // Un doppione e' normale (Decodium a volte scrive due volte lo stesso
        // QSO); il resto si dice.
        if (r.status != InsertResult::Status::Duplicate)
            addActivity(source.category, tr("Not recovered: %1 (%2)").arg(call, r.message), QStringLiteral("warning"));
        return r.status == InsertResult::Status::Duplicate ? Recovered::Known : Recovered::Failed;
    }
    m_qsl->qsoLogged(r.id);
    if (m_net)
        m_net->qsoLogged(r.id);
    m_cloud->qsoLogged();
    if (bulk)
        return needsReview ? Recovered::SavedNeedsReview : Recovered::Saved;
    m_model->insertQso(r.id);
    const QString band = enriched.value(QStringLiteral("BAND")).toLower();
    const QString time = at.isValid() ? at.toString(dates::format() + QStringLiteral(" HH:mm")) + QStringLiteral("Z")
                                      : QString();
    addActivity(source.category,
                source.decodium ? tr("Recovered from the Decodium log → %1 %2 %3 %4").arg(call, band, mode, time)
                                : tr("Recovered from %1 → %2 %3 %4 %5").arg(source.label, call, band, mode, time),
                QStringLiteral("success"));
    completeFromCallbook(r.id, call);
    return needsReview ? Recovered::SavedNeedsReview : Recovered::Saved;
}

void DecoLogController::setConfirmAutoHours(int hours)
{
    if (hours == m_confirmAutoHours || hours < 0)
        return;
    m_confirmAutoHours = hours;
    QSettings().setValue(QStringLiteral("confirmations/autoSyncHours"), hours);
    emit confirmChanged();
}

void DecoLogController::setConfirmQrzAuto(bool enabled)
{
    if (enabled == m_confirmQrzAuto)
        return;
    m_confirmQrzAuto = enabled;
    QSettings().setValue(QStringLiteral("confirmations/qrzAutomatic"), enabled);
    emit confirmChanged();
}

QVariantMap DecoLogController::confirmLastSync() const
{
    QVariantMap out;
    for (const QString& service : {QStringLiteral("eqsl"), QStringLiteral("qrz")}) {
        const QDateTime at =
            QDateTime::fromString(m_db.setting(service + QStringLiteral(".last_sync_at")), Qt::ISODate);
        out.insert(service, at.isValid() ? at.toUTC().toString(dates::format() + QStringLiteral(" HH:mm"))
                                               + QStringLiteral("Z")
                                         : QString());
    }
    return out;
}

void DecoLogController::checkConfirmSchedule()
{
    if (m_confirmAutoHours <= 0 || confirmBusy() || !m_db.isOpen() || m_db.qsoCount() == 0)
        return;
    const QDateTime now = QDateTime::currentDateTimeUtc();
    for (const QString& service : {QStringLiteral("eqsl"), QStringLiteral("qrz")}) {
        const QDateTime success =
            QDateTime::fromString(m_db.setting(service + QStringLiteral(".last_sync_at")), Qt::ISODate);
        const QDateTime attempt =
            QDateTime::fromString(m_db.setting(service + QStringLiteral(".last_attempt_at")), Qt::ISODate);
        const bool enabled = service != QLatin1String("qrz") || m_confirmQrzAuto;
        if (!confirmations::autoDownloadDue(success, attempt, now, m_confirmAutoHours, enabled)
            || confirmAccounts(service).isEmpty())
            continue;
        // Uno alla volta: l'altro al giro dopo questo (onConfirmationReport).
        m_confirmAuto = true;
        syncConfirmations(service, false);
        if (!confirmBusy())
            m_confirmAuto = false;
        return;
    }
}

void DecoLogController::onConfirmationReport(const confirmations::Report& report)
{
    if (!m_confirmOrigin || !m_db.matchesSessionToken(*m_confirmOrigin)) {
        abortConfirmationsForChangedLog(); return;
    }
    if (m_confirmCancelled) {
        m_confirmQueue.clear();
        startNextConfirmAccount();
        return;
    }
    const QString category = confirmLabel(report.service).toUpper();
    const ConfirmAccount a = m_confirmAccount;
    if (report.ok && !m_confirmFingerprint.isEmpty())
        m_confirmDownloaded.insert(m_confirmFingerprint, report);
    else if (!m_confirmFingerprint.isEmpty())
        m_confirmDownloadIds.remove(m_confirmFingerprint);
    m_confirmFingerprint.clear();
    if (!report.ok) {
        m_confirmFailed = true;
        m_confirmIssues.record(a.label);
        if (report.service == QLatin1String("qrz")) {
            const QString source = a.only.isEmpty() ? tr("General QSL settings") : tr("Station profile: %1").arg(a.label);
            m_confirmStatus = source + QStringLiteral(" · ") + report.error;
        } else {
            m_confirmStatus = a.only.isEmpty() ? report.error : a.label + QStringLiteral(" · ") + report.error;
        }
        if (!m_confirmFrom.isValid() && !m_confirmTo.isValid()
            && m_db.setting(a.key + QStringLiteral(".retry_full")) == QLatin1String("1"))
            m_confirmStatus += tr("; the next sync will recheck the full history");
        m_db.setSetting(a.key + QStringLiteral(".last_result"), m_confirmStatus);
        addActivity(category, m_confirmStatus, QStringLiteral("error"));
        recordQslImport(a.label, report.service, {}, !m_confirmAuto, report.error);
        startNextConfirmAccount();
        return;
    }
    const QSet<QString> dxccBefore = confirmedAwardKeys(QStringLiteral("dxcc"));
    const QSet<QString> ft2Before = confirmedAwardKeys(QStringLiteral("ft2"));
    ConfirmTally t = applyConfirmations(report.service, report.confirmations, a.only, a.except, a.label,
                                         a.credential);
    t.invalid += report.invalidRecords;
    if (confirmations::syncHasUnresolvedRecords(t.errors, t.ambiguous, t.invalid)) m_confirmFailed = true;
    // Uno scarico per un periodo non e' un «siamo allineati»: lo scarico di
    // sempre riparte da dove era.
    const bool ranged = m_confirmFrom.isValid() || m_confirmTo.isValid();
    if (confirmations::mayAdvanceCursor(ranged, t.errors, t.ambiguous, t.invalid)) {
        if (!confirmations::saveSuccessfulSync(m_db, a.key, QDateTime::currentDateTimeUtc().toString(Qt::ISODate))) {
            ++t.errors;
            m_confirmFailed = true;
        }
    }
    if (confirmations::syncHasUnresolvedRecords(t.errors, t.ambiguous, t.invalid)) m_confirmIssues.record(a.label);
    if (!m_confirmDownloadId.isEmpty() && !t.errors && !t.ambiguous && !t.invalid) {
        auto& processed = m_confirmProcessedIds[m_confirmDownloadId];
        for (const QVariant& id : t.matchedIds) processed.insert(id.toLongLong());
        m_confirmMissingFingerprints[m_confirmDownloadId].unite(t.missingFingerprints);
    }
    recordQslImport(a.label, report.service, t, !m_confirmAuto);
    m_confirmStatus = ranged
        ? tr("%1: %2 new confirmations in the period, %3 already marked, %4 not in the log")
              .arg(a.label)
              .arg(t.confirmed)
              .arg(t.already)
              .arg(t.notFound)
        : tr("%1: %2 new confirmations, %3 already marked, %4 not in the log")
              .arg(a.label)
              .arg(t.confirmed)
              .arg(t.already)
              .arg(t.notFound);
    if (t.errors > 0)
        m_confirmStatus += tr("; %1 database error(s), download cursor not advanced").arg(t.errors);
    if (t.ambiguous > 0 || t.invalid > 0)
        m_confirmStatus += (ranged ? tr("; %1 ambiguous and %2 invalid records require review")
                                   : tr("; %1 ambiguous and %2 invalid records, download cursor not advanced"))
                               .arg(t.ambiguous).arg(t.invalid);
    if (!ranged && m_db.setting(a.key + QStringLiteral(".retry_full")) == QLatin1String("1"))
        m_confirmStatus += tr("; the next sync will recheck the full history");
    m_db.setSetting(a.key + QStringLiteral(".last_result"), m_confirmStatus);
    addActivity(category, m_confirmStatus, t.errors > 0 ? QStringLiteral("error")
        : (t.ambiguous > 0 || t.invalid > 0) ? QStringLiteral("warning")
        : t.confirmed > 0 ? QStringLiteral("success") : QStringLiteral("info"));
    for (const QString& m : t.missing)
        addActivity(category, tr("  not in the log: %1").arg(m), QStringLiteral("warning"));
    if (t.invalid > 0)
        addActivity(category, tr("  %1 records need review because required data is missing or inconsistent").arg(t.invalid), QStringLiteral("warning"));
    if (t.confirmed > 0)
        confirmationsApplied(category, dxccBefore, ft2Before);
    startNextConfirmAccount();
}

void DecoLogController::openDatabaseFolder() const
{
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(m_db.path()).absolutePath()));
}

// ── Cloud ─────────────────────────────────────────────────────────────────────

void DecoLogController::setCloudServer(const QString& url)
{
    if (url == m_cloudServer)
        return;
    m_cloudServer = url.trimmed();
    QSettings().setValue(QStringLiteral("cloud/server"), m_cloudServer);
    emit cloudChanged();
}

void DecoLogController::setAutoSync(const QString& mode)
{
    if (mode == m_autoSync)
        return;
    m_autoSync = mode;
    QSettings().setValue(QStringLiteral("cloud/autoSync"), mode);
    emit cloudChanged();
}

void DecoLogController::setConflictPolicy(const QString& policy)
{
    if (policy == m_conflictPolicy)
        return;
    m_conflictPolicy = policy;
    QSettings().setValue(QStringLiteral("cloud/conflictPolicy"), policy);
    emit cloudChanged();
}

// ── Statistiche e pannello del nominativo ─────────────────────────────────────

QVariantMap DecoLogController::ft2Award() const
{
    decolog::StartupSpan trace("DecoLogController::ft2Award");
    const auto cached = m_statsCache.constFind(QStringLiteral("ft2"));
    if (cached != m_statsCache.constEnd())
        return cached->toMap();
    if (backgroundReady()) {
        scheduleStatsRefresh();
        return QVariantMap{{QStringLiteral("qsos"), 0}, {QStringLiteral("dxccWorked"), 0},
                           {QStringLiteral("dxccConfirmed"), 0}, {QStringLiteral("gridsWorked"), 0},
                           {QStringLiteral("gridsConfirmed"), 0}};
    }
    const Ft2Award a = m_db.ft2Award();
    const QVariantMap out{
        {QStringLiteral("qsos"), a.qsos},
        {QStringLiteral("dxccWorked"), a.dxccWorked},
        {QStringLiteral("dxccConfirmed"), a.dxccConfirmed},
        {QStringLiteral("gridsWorked"), a.gridsWorked},
        {QStringLiteral("gridsConfirmed"), a.gridsConfirmed},
    };
    m_statsCache.insert(QStringLiteral("ft2"), out);
    return out;
}

QVariantList DecoLogController::bandStats() const
{
    const auto cached = m_statsCache.constFind(QStringLiteral("bands"));
    if (cached != m_statsCache.constEnd())
        return cached->toList();
    if (backgroundReady()) {
        scheduleStatsRefresh();
        return {};
    }
    QVariantList out;
    for (const auto& row : m_db.countByBand())
        out << QVariantMap{{QStringLiteral("key"), row.key}, {QStringLiteral("count"), row.count}};
    m_statsCache.insert(QStringLiteral("bands"), out);
    return out;
}

QVariantList DecoLogController::modeStats() const
{
    const auto cached = m_statsCache.constFind(QStringLiteral("modes"));
    if (cached != m_statsCache.constEnd())
        return cached->toList();
    if (backgroundReady()) {
        scheduleStatsRefresh();
        return {};
    }
    QVariantList out;
    for (const auto& row : m_db.countByMode())
        out << QVariantMap{{QStringLiteral("key"), row.key}, {QStringLiteral("count"), row.count}};
    m_statsCache.insert(QStringLiteral("modes"), out);
    return out;
}

QVariantList DecoLogController::qslSummary() const
{
    ensureCounts();
    return m_counts.qslSummary;
}

bool DecoLogController::backgroundReady() const
{
    return m_db.isOpen() && !m_db.path().isEmpty() && m_db.path() != QLatin1String(":memory:");
}

void DecoLogController::scheduleStatsRefresh() const
{
    if (m_statsRefreshScheduled)
        return;
    m_statsRefreshScheduled = true;
    auto* self = const_cast<DecoLogController*>(this);
    QMetaObject::invokeMethod(
        self, [self] {
            self->m_statsRefreshScheduled = false;
            self->refreshStatsInBackground();
        },
        Qt::QueuedConnection);
}

void DecoLogController::ensureCounts() const
{
    if (m_counts.valid || !m_db.isOpen())
        return;
    // Su un log in un file i conti si fanno su un altro filo (m_countsTimer):
    // fino ad allora valgono zero, e countsChanged() dice quando ci sono.
    if (backgroundReady()) {
        if (!m_countsTimer.isActive())
            QMetaObject::invokeMethod(const_cast<QTimer*>(&m_countsTimer), qOverload<>(&QTimer::start),
                                      Qt::QueuedConnection);
        return;
    }
    m_counts.qsos = m_db.qsoCount();
    m_counts.dirty = m_db.dirtyCount();
    m_counts.conflicts = m_db.conflictCount();
    m_counts.missingDxcc = static_cast<int>(m_db.idsWithoutDxcc().size());
    m_counts.qslSummary.clear();
    for (QVariantMap row : m_db.qslSummary()) {
        row[QStringLiteral("label")] = serviceLabel(row.value(QStringLiteral("service")).toString());
        m_counts.qslSummary << row;
    }
    m_counts.valid = true;
}

namespace {

QVariantList rowsToList(const QList<CountRow>& rows)
{
    QVariantList out;
    for (const CountRow& r : rows)
        out << QVariantMap{{QStringLiteral("key"), r.key}, {QStringLiteral("count"), r.count}};
    return out;
}

StatsFilter statsFilterFor(const QString& mode, int year)
{
    StatsFilter f;
    f.mode = mode;
    f.year = year;
    // Come nei diplomi: i 60 metri nel DXCC se l'operatore li conta. Si legge
    // dalle impostazioni perche' qui si arriva anche da un altro filo.
    f.count60m = QSettings().value(QStringLiteral("awards/count60m"), false).toBool();
    return f;
}

} // namespace

QVariantList DecoLogController::landmasses() const
{
    if (!m_land.isEmpty())
        return m_land;
    QFile file(QStringLiteral(":/decolog/map/land.json"));
    if (!file.open(QIODevice::ReadOnly))
        return m_land;
    const QJsonArray rings = QJsonDocument::fromJson(file.readAll()).object()
                                 .value(QStringLiteral("rings")).toArray();
    for (const QJsonValue& ring : rings)
        m_land.append(QVariant(ring.toArray().toVariantList()));
    return m_land;
}

QVariantList DecoLogController::coastline() const
{
    if (!m_coastline.isEmpty())
        return m_coastline;
    QFile file(QStringLiteral(":/decolog/map/coastline.json"));
    if (!file.open(QIODevice::ReadOnly))
        return m_coastline;
    const QJsonArray lines = QJsonDocument::fromJson(file.readAll()).object()
                                 .value(QStringLiteral("lines")).toArray();
    for (const QJsonValue& line : lines) {
        // append, non <<: con una lista l'operatore concatena, e le coste
        // diventerebbero duemila punti sciolti invece di centotrentaquattro linee.
        m_coastline.append(QVariant(line.toArray().toVariantList()));
    }
    return m_coastline;
}

namespace {

// Le ventiquattro ore, anche quelle vuote: un buco nel grafico e' un dato.
QVariantList allHours(const QList<CountRow>& hours)
{
    QVariantList out;
    for (int h = 0; h < 24; ++h) {
        const QString key = QStringLiteral("%1").arg(h, 2, 10, QLatin1Char('0'));
        int count = 0;
        for (const CountRow& r : hours) {
            if (r.key == key)
                count = r.count;
        }
        out << QVariantMap{{QStringLiteral("key"), key}, {QStringLiteral("count"), count}};
    }
    return out;
}

QVariantList mapsToList(const QList<QVariantMap>& rows)
{
    QVariantList out;
    for (const QVariantMap& row : rows)
        out << row;
    return out;
}

// Tutto quello che mostra la finestra delle statistiche, dalle due pagine.
QVariantMap computeStats(const LogDatabase& db, const QString& mode, int year)
{
    const StatsFilter f = statsFilterFor(mode, year);
    return {
        {QStringLiteral("mode"), mode},
        {QStringLiteral("year"), year},
        {QStringLiteral("summary"), db.statsSummary(f)},
        {QStringLiteral("years"), db.yearsInLog()},
        {QStringLiteral("byYear"), rowsToList(db.countByYear(statsFilterFor(mode, 0)))},
        {QStringLiteral("byMonth"), rowsToList(db.countByMonth(24, statsFilterFor(mode, 0)))},
        {QStringLiteral("byHour"), allHours(db.countByHour(f))},
        {QStringLiteral("byBand"), rowsToList(db.countByBand(f))},
        {QStringLiteral("byMode"), rowsToList(db.countByMode(statsFilterFor({}, year)))},
        {QStringLiteral("byContinent"), rowsToList(db.countByContinent(f))},
        {QStringLiteral("bandHour"), mapsToList(db.bandByHour(f))},
        {QStringLiteral("progress"), mapsToList(db.awardProgress(statsFilterFor(mode, 0)))},
        {QStringLiteral("entities"), rowsToList(db.countByEntity(f, 15))},
        {QStringLiteral("calls"), rowsToList(db.countByCall(f, 15))},
        {QStringLiteral("bandMode"), mapsToList(db.bandByMode(statsFilterFor(QString(), year)))},
    };
}

} // namespace

void DecoLogController::requestActivityReport(int year,const QString& requestedBand)
{
    startStationReport(QStringLiteral("activity"),year,requestedBand);
}
void DecoLogController::requestConfirmationReport(int year,const QString& requestedBand)
{
    startStationReport(QStringLiteral("confirmation"),year,requestedBand);
}
void DecoLogController::requestClubReport(int year,const QString& band,const QString& station)
{
    startStationReport(QStringLiteral("club"),year,band,station);
}
void DecoLogController::requestCustomReport(int year,const QString& band,const QStringList& dimensions,const QString& aggregate)
{
    startStationReport(QStringLiteral("custom"),year,band,{},dimensions,aggregate);
}
void DecoLogController::requestCustomReportMode(int year,const QString& band,const QStringList& dimensions,const QString& aggregate,const QString& mode)
{
    startStationReport(QStringLiteral("custom"),year,band,{},dimensions,aggregate,mode.trimmed().toUpper());
}
void DecoLogController::startStationReport(const QString& kind,int year,const QString& requestedBand,const QString& requestedStation,const QStringList& dimensions,const QString& aggregate,const QString& mode)
{
    const QString path=m_db.path(), identity=m_db.identity(), band=requestedBand.trimmed().toLower(), station=requestedStation.trimmed().toUpper(); const QByteArray fileIdentity=m_db.openFileIdentity(); const quint64 generation=++m_activityReportGeneration, logGeneration=m_db.openGeneration();
    m_activityReport.clear(); m_activityReportPool.clear();
    if (!m_db.isOpen() || identity.isEmpty() || path.isEmpty() || path==QLatin1String(":memory:") || year<0 || year>9999 || band.size()>24 || station.size()>24 || (kind==QLatin1String("custom") && (!activityreport::validModeFilter(mode) || !activityreport::validateCustomSpec(dimensions,aggregate).isEmpty()))) {
        emit activityReportReady({{QStringLiteral("error"),tr("Choose a file-backed log and valid report filters")}}); return;
    }
    if (fileIdentity.isEmpty() || !m_db.fileIdentityMatchesOpen()) {
        emit activityReportReady({{QStringLiteral("error"),tr("The log file changed or cannot be identified; reopen it before exporting.")}}); return;
    }
    QPointer<DecoLogController> self(this);
    m_activityReportPool.start([self,path,identity,fileIdentity,logGeneration,band,station,year,generation,kind,dimensions,aggregate,mode] {
        activityreport::Result report; const QString connection=QStringLiteral("activity-report-")+QUuid::createUuid().toString();
        {
            QSqlDatabase db=QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),connection);
            db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=250")); db.setDatabaseName(path);
            if (!db.open()) report.error=QStringLiteral("Cannot open log for report");
            else if (activityreport::beginVerifiedSnapshot(db,identity,&report.error,fileIdentity)) {
                report=kind==QLatin1String("custom") ? activityreport::runCustom(db,year,band,dimensions,aggregate,mode) : kind==QLatin1String("club") ? activityreport::runClub(db,year,band,station) : kind==QLatin1String("confirmation") ? activityreport::runConfirmations(db,year,band) : activityreport::run(db,year,band);
                if (core::fileidentity::read(path)!=fileIdentity) { report.rows.clear(); report.error=QStringLiteral("Log file changed"); }
                if (!db.rollback() && report.error.isEmpty()) { report.rows.clear(); report.error=QStringLiteral("Cannot close report snapshot"); }
            }
            db.close();
        }
        QSqlDatabase::removeDatabase(connection); if (!self) return;
        const QString generated=QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
        QMetaObject::invokeMethod(self.data(),[self,path,identity,fileIdentity,logGeneration,band,station,year,generation,report,generated,kind,dimensions,aggregate,mode] {
            if (!self || self->m_shuttingDown || generation!=self->m_activityReportGeneration) return;
            if (!self->m_db.isOpen() || self->m_db.path()!=path || self->m_db.openGeneration()!=logGeneration || self->m_db.identity()!=identity || self->m_db.openFileIdentity()!=fileIdentity || !self->m_db.fileIdentityMatchesOpen()) {
                self->m_activityReport.clear(); emit self->activityReportReady({{QStringLiteral("error"),self->tr("The open log changed")}}); return;
            }
            self->m_activityReport={{QStringLiteral("path"),path},{QStringLiteral("logIdentity"),identity},{QStringLiteral("fileIdentity"),fileIdentity},{QStringLiteral("logGeneration"),QVariant::fromValue(logGeneration)},{QStringLiteral("band"),band},{QStringLiteral("station"),station},{QStringLiteral("year"),year},{QStringLiteral("kind"),kind},
                {QStringLiteral("dimensions"),dimensions},{QStringLiteral("aggregate"),aggregate},{QStringLiteral("mode"),mode},
                {QStringLiteral("generatedAt"),generated},{QStringLiteral("rows"),report.rows},
                {QStringLiteral("truncated"),report.truncated},{QStringLiteral("error"),report.error}};
            emit self->activityReportReady(self->m_activityReport);
        },Qt::QueuedConnection);
    });
}
QString DecoLogController::saveActivityReportSettings(int year,const QString& rawBand)
{
    return saveSelectedReportSettings(QStringLiteral("activity"),year,rawBand);
}
QString DecoLogController::saveSelectedReportSettings(const QString& kind,int year,const QString& rawBand)
{
    return saveStationReportSettings(kind,year,rawBand,{});
}
QString DecoLogController::saveClubReportSettings(int year,const QString& band,const QString& station)
{
    return saveStationReportSettings(QStringLiteral("club"),year,band,station);
}
QString DecoLogController::saveCustomReportSettings(int year,const QString& rawBand,const QStringList& dimensions,const QString& aggregate)
{
    return saveCustomReportModeSettings(year,rawBand,dimensions,aggregate,{});
}
namespace {
bool storeReportSettings(QSqlDatabase db,const QJsonObject& object,bool extended)
{
    QSqlQuery q(db); if (!q.exec(QStringLiteral("SAVEPOINT report_settings_save"))) return false;
    auto put=[&](const QString& key,const QJsonObject& value) {
        q.prepare(QStringLiteral("INSERT INTO app_setting(key,value) VALUES(?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value"));
        q.addBindValue(key); q.addBindValue(QString::fromUtf8(QJsonDocument(value).toJson(QJsonDocument::Compact))); return q.exec();
    };
    bool ok;
    if (extended) ok=put(QStringLiteral("activity_report_v2"),object) && put(QStringLiteral("activity_report_v1"),QJsonObject{{QStringLiteral("kind"),QStringLiteral("mode-filter-v2")}});
    else { q.prepare(QStringLiteral("DELETE FROM app_setting WHERE key='activity_report_v2'")); ok=q.exec() && put(QStringLiteral("activity_report_v1"),object); }
    if (ok && q.exec(QStringLiteral("RELEASE report_settings_save"))) return true;
    q.exec(QStringLiteral("ROLLBACK TO report_settings_save")); q.exec(QStringLiteral("RELEASE report_settings_save")); return false;
}
}
QString DecoLogController::saveCustomReportModeSettings(int year,const QString& rawBand,const QStringList& dimensions,const QString& aggregate,const QString& rawMode)
{
    const QString band=rawBand.trimmed().toLower(), mode=rawMode.trimmed().toUpper();
    if (!m_db.isOpen() || year<0 || year>9999 || band.size()>24 || !activityreport::validModeFilter(mode) || !activityreport::validateCustomSpec(dimensions,aggregate).isEmpty()) return tr("Invalid report definition");
    QJsonObject object{{QStringLiteral("year"),year},{QStringLiteral("band"),band},{QStringLiteral("kind"),QStringLiteral("custom")},
        {QStringLiteral("dimensions"),QJsonArray::fromStringList(dimensions)},{QStringLiteral("aggregate"),aggregate}};
    if (!mode.isEmpty()) object.insert(QStringLiteral("mode"),mode);
    return storeReportSettings(m_db.connection(),object,!mode.isEmpty()) ? QString() : tr("Cannot save report filters");
}
QString DecoLogController::saveStationReportSettings(const QString& kind,int year,const QString& rawBand,const QString& rawStation)
{
    const QString band=rawBand.trimmed().toLower(), station=rawStation.trimmed().toUpper();
    if (!m_db.isOpen() || year<0 || year>9999 || band.size()>24 || station.size()>24 || (kind!=QLatin1String("activity") && kind!=QLatin1String("confirmation") && kind!=QLatin1String("club"))) return tr("Invalid report filters");
    QJsonObject object{{QStringLiteral("year"),year},{QStringLiteral("band"),band},{QStringLiteral("kind"),kind}};
    if (kind==QLatin1String("club")) object.insert(QStringLiteral("station"),station);
    return storeReportSettings(m_db.connection(),object,false) ? QString() : tr("Cannot save report filters");
}
QVariantMap DecoLogController::activityReportSettings() const
{
    if (!m_db.isOpen()) return {};
    auto doc=QJsonDocument::fromJson(m_db.setting(QStringLiteral("activity_report_v1")).toUtf8());
    if (doc.isObject() && doc.object().value(QStringLiteral("kind")).toString()==QLatin1String("mode-filter-v2")) doc=QJsonDocument::fromJson(m_db.setting(QStringLiteral("activity_report_v2")).toUtf8());
    if (!doc.isObject()) return {}; const auto o=doc.object(); const int year=o.value(QStringLiteral("year")).toInt(-1); const QString band=o.value(QStringLiteral("band")).toString();
    const QString kind=o.value(QStringLiteral("kind")).toString(QStringLiteral("activity"));
    const QString station=o.value(QStringLiteral("station")).toString();
    if (year<0 || year>9999 || band.size()>24 || station.size()>24 || (kind!=QLatin1String("activity") && kind!=QLatin1String("confirmation") && kind!=QLatin1String("club") && kind!=QLatin1String("custom"))) return {};
    QVariantMap result{{QStringLiteral("year"),year},{QStringLiteral("band"),band},{QStringLiteral("kind"),kind}};
    if (kind==QLatin1String("club")) result.insert(QStringLiteral("station"),station);
    if (kind==QLatin1String("custom")) {
        const QStringList dims=o.value(QStringLiteral("dimensions")).toVariant().toStringList(); const QString aggregate=o.value(QStringLiteral("aggregate")).toString();
        const QString mode=o.value(QStringLiteral("mode")).toString();
        if (!activityreport::validModeFilter(mode) || !activityreport::validateCustomSpec(dims,aggregate).isEmpty()) return {};
        if (!mode.isEmpty()) result.insert(QStringLiteral("mode"),mode);
        result.insert(QStringLiteral("dimensions"),dims); result.insert(QStringLiteral("aggregate"),aggregate);
    }
    return result;
}
namespace {
bool reportDestinationIsProtected(const QString& destination, const QString& logPath)
{
    const QFileInfo target(destination);
    const QString absolute=target.absoluteFilePath(), canonical=target.canonicalFilePath();
    const QByteArray targetIdentity=core::fileidentity::read(destination);
    for (const QString& path : {logPath, logPath+QStringLiteral("-wal"), logPath+QStringLiteral("-shm"), logPath+QStringLiteral("-journal")}) {
        const QFileInfo protectedFile(path);
        if (absolute==protectedFile.absoluteFilePath()) return true;
        const QString protectedCanonical=protectedFile.canonicalFilePath();
        if (!canonical.isEmpty() && !protectedCanonical.isEmpty() && canonical==protectedCanonical) return true;
        const QByteArray protectedIdentity=core::fileidentity::read(path);
        if (!targetIdentity.isEmpty() && !protectedIdentity.isEmpty() && targetIdentity==protectedIdentity) return true;
    }
    return false;
}
QByteArray activityReportCsvBytes(const QVariantMap& snapshot)
{
    activityreport::Result report; report.rows=snapshot.value(QStringLiteral("rows")).toList();
    const QString kind=snapshot.value(QStringLiteral("kind")).toString();
    return kind==QLatin1String("custom") ? activityreport::customCsv(report,snapshot.value(QStringLiteral("dimensions")).toStringList(),snapshot.value(QStringLiteral("aggregate")).toString(),snapshot.value(QStringLiteral("mode")).toString()) : kind==QLatin1String("club") ? activityreport::clubCsv(report) : kind==QLatin1String("confirmation") ? activityreport::confirmationsCsv(report) : activityreport::csv(report);
}
bool activityReportSourceMatches(const QVariantMap& snapshot)
{
    const QByteArray expected=snapshot.value(QStringLiteral("fileIdentity")).toByteArray();
    return !expected.isEmpty() && core::fileidentity::read(snapshot.value(QStringLiteral("path")).toString())==expected;
}
}
QString DecoLogController::exportActivityReport(const QUrl& file)
{
    if (m_activityReport.isEmpty() || !m_db.isOpen() || !m_db.fileIdentityMatchesOpen() || !activityReportSourceMatches(m_activityReport) || m_activityReport.value(QStringLiteral("fileIdentity")).toByteArray()!=m_db.openFileIdentity() || m_activityReport.value(QStringLiteral("path")).toString()!=m_db.path() || m_activityReport.value(QStringLiteral("logIdentity")).toString()!=m_db.identity() || m_activityReport.value(QStringLiteral("logGeneration")).toULongLong()!=m_db.openGeneration() ||
        !m_activityReport.value(QStringLiteral("error")).toString().isEmpty() || m_activityReport.value(QStringLiteral("truncated")).toBool()) return tr("Run a complete report for the current log first");
    if (!file.isLocalFile() || file.toLocalFile().isEmpty()) return tr("Choose a local CSV file");
    if (reportDestinationIsProtected(file.toLocalFile(),m_db.path())) return tr("Choose a file other than the log database");
    const QByteArray bytes=activityReportCsvBytes(m_activityReport);
    QSaveFile out(file.toLocalFile()); if (!out.open(QIODevice::WriteOnly) || out.write(bytes)!=bytes.size() || !activityReportSourceMatches(m_activityReport) || !out.commit()) return tr("Cannot write the CSV file");
    return {};
}
QString DecoLogController::exportActivityReportContext(const QUrl& file)
{
    if (m_activityReport.isEmpty() || !m_db.isOpen() || !m_db.fileIdentityMatchesOpen() || !activityReportSourceMatches(m_activityReport) || m_activityReport.value(QStringLiteral("fileIdentity")).toByteArray()!=m_db.openFileIdentity() || m_activityReport.value(QStringLiteral("path")).toString()!=m_db.path() || m_activityReport.value(QStringLiteral("logIdentity")).toString()!=m_db.identity() || m_activityReport.value(QStringLiteral("logGeneration")).toULongLong()!=m_db.openGeneration() ||
        !m_activityReport.value(QStringLiteral("error")).toString().isEmpty() || m_activityReport.value(QStringLiteral("truncated")).toBool()) return tr("Run a complete report for the current log first");
    if (!file.isLocalFile() || file.toLocalFile().isEmpty()) return tr("Choose a local JSON file");
    if (reportDestinationIsProtected(file.toLocalFile(),m_db.path())) return tr("Choose a file other than the log database");
    const QByteArray csv=activityReportCsvBytes(m_activityReport);
    if (csv.isEmpty()) return tr("Cannot prepare the CSV report");
    QJsonObject object{{QStringLiteral("format"),QStringLiteral("decodxlog-report-context/1")},
        {QStringLiteral("generatedAt"),m_activityReport.value(QStringLiteral("generatedAt")).toString()},
        {QStringLiteral("kind"),m_activityReport.value(QStringLiteral("kind")).toString()},
        {QStringLiteral("utcYear"),m_activityReport.value(QStringLiteral("year")).toInt()},
        {QStringLiteral("band"),m_activityReport.value(QStringLiteral("band")).toString()},
        {QStringLiteral("station"),m_activityReport.value(QStringLiteral("station")).toString()},
        {QStringLiteral("mode"),m_activityReport.value(QStringLiteral("mode")).toString()},
        {QStringLiteral("dimensions"),QJsonArray::fromStringList(m_activityReport.value(QStringLiteral("dimensions")).toStringList())},
        {QStringLiteral("aggregate"),m_activityReport.value(QStringLiteral("aggregate")).toString()},
        {QStringLiteral("rows"),int(m_activityReport.value(QStringLiteral("rows")).toList().size())},
        {QStringLiteral("csvSha256"),QString::fromLatin1(QCryptographicHash::hash(csv,QCryptographicHash::Sha256).toHex())}};
    const QByteArray bytes=QJsonDocument(object).toJson(QJsonDocument::Indented);
    QSaveFile out(file.toLocalFile()); if (!out.open(QIODevice::WriteOnly) || out.write(bytes)!=bytes.size() || !activityReportSourceMatches(m_activityReport) || !out.commit()) return tr("Cannot write the report context");
    return {};
}
QString DecoLogController::exportActivityReportPdf(const QUrl& file)
{
    if (m_activityPdfBusy) return tr("A report PDF is already being exported");
    if (m_activityReport.isEmpty() || !m_db.isOpen() || !m_db.fileIdentityMatchesOpen() || !activityReportSourceMatches(m_activityReport) || m_activityReport.value(QStringLiteral("fileIdentity")).toByteArray()!=m_db.openFileIdentity() || m_activityReport.value(QStringLiteral("path")).toString()!=m_db.path() || m_activityReport.value(QStringLiteral("logIdentity")).toString()!=m_db.identity() || m_activityReport.value(QStringLiteral("logGeneration")).toULongLong()!=m_db.openGeneration() ||
        !m_activityReport.value(QStringLiteral("error")).toString().isEmpty() || m_activityReport.value(QStringLiteral("truncated")).toBool()) return tr("Run a complete report for the current log first");
    if (!file.isLocalFile() || file.toLocalFile().isEmpty()) return tr("Choose a local PDF file");
    if (reportDestinationIsProtected(file.toLocalFile(),m_db.path())) return tr("Choose a file other than the log database");
    const QVariantMap snapshot=m_activityReport; const QString path=file.toLocalFile(); QPointer<DecoLogController> self(this);
    m_activityPdfBusy=true; ++m_exportsPending; emit exportBusyChanged();
    m_exportPool.start([self,snapshot,path] {
        QString error; QSaveFile output(path);
        if (!output.open(QIODevice::WriteOnly)) error=output.errorString();
        else if (!activityreport::writePdf(&output,snapshot,&error)) output.cancelWriting();
        else if (!activityReportSourceMatches(snapshot)) { output.cancelWriting(); error=QStringLiteral("Log file changed"); }
        else if (!output.commit()) error=output.errorString();
        if (!self) return;
        QMetaObject::invokeMethod(self.data(),[self,error] {
            if (!self) return; self->m_activityPdfBusy=false; --self->m_exportsPending; emit self->exportBusyChanged();
            emit self->activityReportPdfFinished(error.isEmpty(),error);
        },Qt::QueuedConnection);
    });
    return {};
}
namespace {
QVariantMap reportDefinitionMap(const activityreport::Definition& d)
{
    return {{QStringLiteral("id"),d.id},{QStringLiteral("name"),d.name},{QStringLiteral("kind"),d.kind},
        {QStringLiteral("year"),d.year},{QStringLiteral("band"),d.band},{QStringLiteral("station"),d.station},
        {QStringLiteral("dimensions"),d.dimensions},{QStringLiteral("aggregate"),d.aggregate},{QStringLiteral("mode"),d.mode},{QStringLiteral("revision"),d.revision}};
}
}
QVariantMap DecoLogController::savedReportDefinitions() const
{
    QString error; QVariantList rows; const auto definitions=activityreport::listDefinitions(m_db,&error);
    for (const auto& d : definitions) rows << reportDefinitionMap(d);
    return {{QStringLiteral("path"),m_db.path()},{QStringLiteral("rows"),rows},{QStringLiteral("error"),error}};
}
QVariantMap DecoLogController::saveReportDefinition(const QVariantMap& values,const QString& expectedLogPath)
{
    if (!m_db.isOpen() || expectedLogPath.isEmpty() || expectedLogPath!=m_db.path()) return {{QStringLiteral("error"),tr("The open log changed; reload the report list")}};
    activityreport::Definition d; d.id=values.value(QStringLiteral("id")).toString(); d.revision=values.value(QStringLiteral("revision")).toInt();
    d.name=values.value(QStringLiteral("name")).toString().trimmed(); d.kind=values.value(QStringLiteral("kind")).toString();
    bool yearOk=false; d.year=values.value(QStringLiteral("year")).toInt(&yearOk);
    if (!yearOk) return {{QStringLiteral("error"),tr("Invalid report year")}};
    d.band=values.value(QStringLiteral("band")).toString().trimmed().toLower();
    if (d.kind==QLatin1String("club")) d.station=values.value(QStringLiteral("station")).toString().trimmed().toUpper();
    if (d.kind==QLatin1String("custom")) { d.dimensions=values.value(QStringLiteral("dimensions")).toStringList(); d.aggregate=values.value(QStringLiteral("aggregate")).toString(); d.mode=values.value(QStringLiteral("mode")).toString().trimmed().toUpper(); }
    QString error; if (!activityreport::saveDefinition(m_db,d,&error)) return {{QStringLiteral("error"),error}};
    return {{QStringLiteral("definition"),reportDefinitionMap(d)}};
}
QString DecoLogController::removeReportDefinition(const QString& id,int revision,const QString& expectedLogPath)
{
    if (!m_db.isOpen() || expectedLogPath.isEmpty() || expectedLogPath!=m_db.path()) return tr("The open log changed; reload the report list");
    activityreport::Definition d; d.id=id; d.revision=revision; QString error;
    return activityreport::removeDefinition(m_db,d,&error) ? QString() : error;
}

void DecoLogController::requestStats(const QString& mode, int year)
{
    const int request = ++(*m_statsLatest);
    const auto latest = m_statsLatest;
    const QString path = m_db.path();
    QPointer<DecoLogController> self(this);
    // Un log di prova in memoria si legge qui, ma la risposta arriva lo stesso
    // dopo, come per quello vero.
    if (path.isEmpty() || path == QLatin1String(":memory:")) {
        const QVariantMap stats = computeStats(m_db, mode, year);
        QMetaObject::invokeMethod(
            this, [self, stats] {
                if (self)
                    emit self->statsReady(stats);
            },
            Qt::QueuedConnection);
        return;
    }
    m_statsViewPool.start([self, path, mode, year, request, latest] {
        // Chi ha cambiato filtro nel frattempo non vuole piu' questo conto.
        if (request != latest->load())
            return;
        QVariantMap stats;
        {
            LogDatabase db;
            if (db.open(path))
                stats = computeStats(db, mode, year);
        }
        QMetaObject::invokeMethod(
            self.data(), [self, stats, request, latest] {
                if (self && request == latest->load())
                    emit self->statsReady(stats);
            },
            Qt::QueuedConnection);
    });
}

QStringList DecoLogController::statsYears() const
{
    return m_db.yearsInLog();
}

QVariantMap DecoLogController::statsSummary(const QString& mode, int year) const
{
    return m_db.statsSummary(statsFilterFor(mode, year));
}

QVariantList DecoLogController::statsByYear(const QString& mode) const
{
    return rowsToList(m_db.countByYear(statsFilterFor(mode, 0)));
}

QVariantList DecoLogController::statsByMonth(int months, const QString& mode) const
{
    return rowsToList(m_db.countByMonth(months, statsFilterFor(mode, 0)));
}

QVariantList DecoLogController::statsByHour(const QString& mode, int year) const
{
    // Tutte le ventiquattro ore, anche quelle vuote: un buco nel grafico e' un
    // dato, non un'assenza.
    QList<CountRow> hours = m_db.countByHour(statsFilterFor(mode, year));
    QVariantList out;
    for (int h = 0; h < 24; ++h) {
        const QString key = QStringLiteral("%1").arg(h, 2, 10, QLatin1Char('0'));
        int count = 0;
        for (const CountRow& r : hours) {
            if (r.key == key)
                count = r.count;
        }
        out << QVariantMap{{QStringLiteral("key"), key}, {QStringLiteral("count"), count}};
    }
    return out;
}

QVariantList DecoLogController::statsByBand(const QString& mode, int year) const
{
    return rowsToList(m_db.countByBand(statsFilterFor(mode, year)));
}

QVariantList DecoLogController::statsByMode(int year) const
{
    return rowsToList(m_db.countByMode(statsFilterFor({}, year)));
}

QVariantList DecoLogController::statsByContinent(const QString& mode, int year) const
{
    return rowsToList(m_db.countByContinent(statsFilterFor(mode, year)));
}

QVariantList DecoLogController::statsTopEntities(const QString& mode, int year, int limit) const
{
    return rowsToList(m_db.countByEntity(statsFilterFor(mode, year), limit));
}

QVariantList DecoLogController::statsTopCalls(const QString& mode, int year, int limit) const
{
    return rowsToList(m_db.countByCall(statsFilterFor(mode, year), limit));
}

QVariantList DecoLogController::statsBandMode(int year) const
{
    QVariantList out;
    for (const QVariantMap& row : m_db.bandByMode(statsFilterFor(QString(), year)))
        out << row;
    return out;
}

QVariantList DecoLogController::statsAwardProgress(const QString& mode) const
{
    QVariantList out;
    for (const QVariantMap& row : m_db.awardProgress(statsFilterFor(mode, 0)))
        out << row;
    return out;
}

QVariantList DecoLogController::statsBandHour(const QString& mode, int year) const
{
    QVariantList out;
    for (const QVariantMap& row : m_db.bandByHour(statsFilterFor(mode, year)))
        out << row;
    return out;
}

QVariantList DecoLogController::gridPoints() const
{
    decolog::StartupSpan trace("DecoLogController::gridPoints");
    // QML sequence access can call this getter for each marker/element.
    // Never run a full SQLite scan on each property read, including empty logs.
    if (m_gridPointsValid)
        return m_gridPointsCache;
    QVariantList out;
    for (const QString& grid : m_db.workedGrids()) {
        if (const auto p = maidenhead::toLatLon(grid))
            out << positionMap(p);
    }
    m_gridPointsCache = out;
    m_gridPointsValid = true;
    return m_gridPointsCache;
}

void DecoLogController::setLookupCall(const QString& call)
{
    // Programmatic entry-field changes can echo the spot we just selected.
    if (!m_applyingClusterQso && (m_lookupQsoId != 0 || call.trimmed().toUpper() != m_lookupCall))
        setLookupCallOnBand(call, {});
}

void DecoLogController::lookupLogbookRow(int row)
{
    if (!m_model)
        return;
    const qint64 id = m_model->idAt(row);
    if (id > 0)
        setLookupCallOnBand(m_model->callAt(row), {}, id);
}

void DecoLogController::setLookupCallOnBand(const QString& call, const QString& band, qint64 qsoId)
{
    decolog::StartupSpan trace("DecoLogController::setLookupCall");
    const bool contextChanged = band != m_lookupSpotBand || qsoId != m_lookupQsoId;
    m_lookupQsoId = qsoId;
    m_lookupSpotBand = band;
    const QString c = call.trimmed().toUpper();
    if (c == m_lookupCall) {
        if (contextChanged)
            refreshCallInfo();
        return;
    }
    m_lookupCall = c;
    m_primaryProfileAttempted.clear();
    updateCallbookProfiles();
    refreshCallInfo();
    if (m_callbook.provider() != CallbookClient::Provider::None)
        m_callbookDebounce.start();
}

void DecoLogController::updateCallbookProfiles()
{
    const QString call = m_lookupCall;
    const auto found = m_callbookResults.constFind(call);
    const bool cached = found != m_callbookResults.constEnd();
    struct Profile { const char* id; const char* source; CallbookClient::Provider provider; CallbookProfileVerifier* verifier; };
    const Profile profiles[] = {{"qrz", "QRZ.com", CallbookClient::Provider::Qrz, &m_qrzProfile},
                                {"hamqth", "HamQTH", CallbookClient::Provider::HamQth, &m_hamqthProfile}};
    for (const auto& profile : profiles) {
        const QString service = QLatin1String(profile.id);
        const bool hasCredential = m_credentials && m_credentials->hasSecret(service)
                                   && !m_credentials->account(service).isEmpty();
        // A merged record retains the primary provider's callsign only.
        const bool cachedPrimary = cached && found->value(QStringLiteral("source")).toString().startsWith(QLatin1String(profile.source));
        const bool independent = hasCredential && !cachedPrimary
                                 && m_callbook.provider() != profile.provider
                                 && (m_callbook.provider() == CallbookClient::Provider::None || cached);
        profile.verifier->setCall(call, independent);
        if (cachedPrimary) {
            const QString returned = found->value(QStringLiteral("call")).toString();
            if (returned.trimmed().compare(call, Qt::CaseInsensitive) == 0)
                profile.verifier->observeVerified(call, returned);
            else
                profile.verifier->observeUnverified(call);
        } else if (!hasCredential || (cached && m_callbook.provider() == profile.provider)) {
            profile.verifier->observeUnverified(call);
        }
    }
}

void DecoLogController::finishCallbookProfiles(const QString& call)
{
    if (call != m_lookupCall) return;
    const auto cached = m_callbookResults.constFind(call);
    struct Profile { const char* id; const char* source; CallbookClient::Provider provider; CallbookProfileVerifier* verifier; };
    const Profile profiles[] = {{"qrz", "QRZ.com", CallbookClient::Provider::Qrz, &m_qrzProfile},
                                {"hamqth", "HamQTH", CallbookClient::Provider::HamQth, &m_hamqthProfile}};
    for (const auto& profile : profiles) {
        const QString service = QLatin1String(profile.id);
        if (m_primaryProfileAttempted.contains(service) || profile.verifier->state() == QLatin1String("available"))
            continue;
        if (cached != m_callbookResults.constEnd()
            && cached->value(QStringLiteral("source")).toString().startsWith(QLatin1String(profile.source))) {
            const QString returned = cached->value(QStringLiteral("call")).toString();
            if (returned.trimmed().compare(call, Qt::CaseInsensitive) == 0)
                profile.verifier->observeVerified(call, returned);
            else
                profile.verifier->observeUnverified(call);
        } else if (m_callbook.provider() != profile.provider && m_credentials->hasSecret(service)
                   && !m_credentials->account(service).isEmpty()) {
            profile.verifier->setCall(call, true);
        } else {
            profile.verifier->observeUnverified(call);
        }
    }
}

void DecoLogController::requestCallbook()
{
    // Almeno una lettera e una cifra: "EA" o "123" a meta' digitazione non si cercano.
    static const QRegularExpression letter(QStringLiteral("[A-Z]"));
    static const QRegularExpression digit(QStringLiteral("[0-9]"));
    const QString call = m_lookupCall;
    if (m_callbook.provider() == CallbookClient::Provider::None || call.size() < 3
        || !call.contains(letter) || !call.contains(digit) || m_callbookResults.contains(call))
        return;
    m_callbookPending = call;
    emit callbookChanged();
    m_callbook.lookup(call);
}

void DecoLogController::setCallbookProvider(const QString& id)
{
    const auto provider = CallbookClient::providerFromId(id);
    if (provider == m_callbook.provider())
        return;
    m_callbook.setProvider(provider);
    m_callbookResults.clear();
    m_callbookErrors.clear();
    m_callbookStatus.clear();
    m_primaryProfileAttempted.clear();
    updateCallbookProfiles();
    QSettings().setValue(QStringLiteral("callbook/provider"), CallbookClient::providerId(provider));
    emit callbookChanged();
    refreshCallInfo();
    requestCallbook();
}

void DecoLogController::setCallbookFallback(bool enabled)
{
    if (enabled == m_callbookFallback)
        return;
    m_callbookFallback = enabled;
    m_callbook.setFallbackEnabled(enabled);
    QSettings().setValue(QStringLiteral("callbook/fallback"), enabled);
    emit callbookChanged();
}

void DecoLogController::setCallbookComplete(bool complete)
{
    if (complete == m_callbookComplete)
        return;
    m_callbookComplete = complete;
    QSettings().setValue(QStringLiteral("callbook/completeLogged"), complete);
    emit callbookChanged();
}

int DecoLogController::completeQsoFromCallbook(qint64 id)
{
    const auto record = m_db.record(id);
    if (!record)
        return 0;
    const QString call = record->value(QStringLiteral("CALL")).toUpper();
    if (call.isEmpty() || m_callbook.provider() == CallbookClient::Provider::None)
        return 0;

    // A comando si fa comunque, anche se il completamento automatico e' spento.
    if (const auto it = m_callbookResults.constFind(call); it != m_callbookResults.constEnd())
        return applyCallbookToQso(id, *it).isEmpty() ? 0 : 1;

    m_awaitingCallbook[call].append(id);
    m_callbook.lookup(call);
    return 1;
}

int DecoLogController::completeShownFromCallbook()
{
    const QString path = m_db.path();
    if (!m_db.isOpen() || m_callbook.provider() == CallbookClient::Provider::None)
        return 0;
    if (!path.isEmpty() && path != QLatin1String(":memory:")) {
        const QVariantList shown = m_model->shownIds();
        const quint64 generation = ++m_callbookScanGeneration;
        m_callbookScanPending = true;
        emit callbookChanged();
        QPointer<DecoLogController> self(this);
        m_importPool.start([self, path, shown, generation] {
            QList<qint64> ids;
            QString error;
            LogDatabase db;
            if (!db.open(path)) {
                error = db.lastError();
            } else {
                QSet<QString> seen;
                for (const QVariant& value : shown) {
                    const qint64 id = value.toLongLong();
                    const auto record = db.record(id);
                    if (!record || (!record->value(QStringLiteral("NAME")).isEmpty()
                                    && !record->value(QStringLiteral("GRIDSQUARE")).isEmpty()))
                        continue;
                    const QString call = record->value(QStringLiteral("CALL")).toUpper();
                    if (call.isEmpty() || seen.contains(call))
                        continue;
                    seen.insert(call);
                    ids << id;
                    if (ids.size() >= 50)
                        break;
                }
            }
            if (!self) return;
            QMetaObject::invokeMethod(self.data(), [self, path, generation, ids, error] {
                if (!self || generation != self->m_callbookScanGeneration) return;
                self->m_callbookScanPending = false;
                emit self->callbookChanged();
                if (!self->m_db.isOpen() || self->m_db.path() != path) return;
                if (!error.isEmpty()) {
                    self->addActivity(QStringLiteral("CALLBOOK"), error, QStringLiteral("error"));
                    return;
                }
                self->enqueueCallbook(ids);
            }, Qt::QueuedConnection);
        });
        return 0; // The count is reported when the asynchronous scan completes.
    }
    // Le righe che si stanno guardando, non tutto il log: una ricerca per
    // nominativo costa, e l'abbonamento ha un limite.
    int asked = 0;
    QSet<QString> seen;
    for (const QVariant& value : m_model->shownIds()) {
        const qint64 id = value.toLongLong();
        const auto record = m_db.record(id);
        if (!record)
            continue;
        // Solo quelli a cui manca qualcosa: gli altri sono gia' a posto.
        if (!record->value(QStringLiteral("NAME")).isEmpty()
            && !record->value(QStringLiteral("GRIDSQUARE")).isEmpty()) {
            continue;
        }
        const QString call = record->value(QStringLiteral("CALL")).toUpper();
        if (call.isEmpty() || seen.contains(call))
            continue;
        seen.insert(call);
        if (completeQsoFromCallbook(id) > 0)
            ++asked;
        if (asked >= 50)
            break;   // un blocco per volta: si ripete, non si esagera
    }
    if (asked > 0) {
        addActivity(QStringLiteral("CALLBOOK"),
                    tr("Completing %n QSO from the callbook…", nullptr, asked),
                    QStringLiteral("info"));
    }
    return asked;
}

int DecoLogController::completeMissingFromCallbook()
{
    const QString path = m_db.path();
    if (!m_db.isOpen() || m_callbook.provider() == CallbookClient::Provider::None)
        return 0;
    if (!path.isEmpty() && path != QLatin1String(":memory:")) {
        const quint64 generation = ++m_callbookScanGeneration;
        m_callbookScanPending = true;
        emit callbookChanged();
        QPointer<DecoLogController> self(this);
        m_importPool.start([self, path, generation] {
            LogDatabase db;
            QList<qint64> ids;
            QString error;
            if (db.open(path)) ids = db.idsMissingCallbookData();
            else error = db.lastError();
            if (!self) return;
            QMetaObject::invokeMethod(self.data(), [self, path, generation, ids, error] {
                if (!self || generation != self->m_callbookScanGeneration) return;
                self->m_callbookScanPending = false;
                emit self->callbookChanged();
                if (!self->m_db.isOpen() || self->m_db.path() != path) return;
                if (!error.isEmpty()) {
                    self->addActivity(QStringLiteral("CALLBOOK"), error, QStringLiteral("error"));
                } else if (ids.isEmpty() && self->m_callbookQueue.isEmpty()) {
                    self->addActivity(QStringLiteral("CALLBOOK"), tr("Every QSO already has its grid."),
                                      QStringLiteral("info"));
                } else {
                    self->enqueueCallbook(ids);
                }
            }, Qt::QueuedConnection);
        });
        return 0;
    }
    const QList<qint64> ids = m_db.idsMissingCallbookData();
    if (ids.isEmpty() && m_callbookQueue.isEmpty()) {
        addActivity(QStringLiteral("CALLBOOK"), tr("Every QSO already has its grid."),
                    QStringLiteral("info"));
        return 0;
    }
    return enqueueCallbook(ids);
}

int DecoLogController::enqueueCallbook(const QList<qint64>& ids)
{
    if (m_callbook.provider() == core::CallbookClient::Provider::None || ids.isEmpty())
        return 0;
    if (m_callbookQueue.isEmpty()) {
        m_callbookQueueDone = 0;
        m_callbookQueueTotal = 0;
    }
    m_callbookQueue += ids;
    m_callbookQueueTotal += static_cast<int>(ids.size());
    addActivity(QStringLiteral("CALLBOOK"),
                tr("%n QSO to complete from the callbook: one search at a time, it takes a while.",
                   nullptr, static_cast<int>(ids.size())),
                QStringLiteral("info"));
    m_callbookQueueTimer.start(500);
    emit callbookChanged();
    return static_cast<int>(ids.size());
}

void DecoLogController::stopCallbookQueue()
{
    if (m_callbookQueue.isEmpty() && !m_callbookQueueTimer.isActive() && !m_callbookScanPending)
        return;
    ++m_callbookScanGeneration;
    m_callbookScanPending = false;
    m_callbookQueue.clear();
    m_callbookQueueTimer.stop();
    addActivity(QStringLiteral("CALLBOOK"),
                tr("Stopped: %1 of %2 QSO done.").arg(m_callbookQueueDone).arg(m_callbookQueueTotal),
                QStringLiteral("warning"));
    emit callbookChanged();
}

void DecoLogController::serveCallbookQueue()
{
    // Even cached results can require disk writes. Yield after each record so
    // that a long run of cached calls cannot monopolise the UI event loop.
    bool cached = false;
    while (!m_callbookQueue.isEmpty()) {
        const qint64 id = m_callbookQueue.takeFirst();
        ++m_callbookQueueDone;
        const auto record = m_db.record(id);
        if (!record) {
            cached = true;
            break;
        }
        const QString call = record->value(QStringLiteral("CALL")).toUpper();
        cached = m_callbookResults.contains(call);
        completeQsoFromCallbook(id);
        break;
    }
    if (m_callbookQueue.isEmpty()) {
        m_callbookQueueTimer.stop();
        addActivity(QStringLiteral("CALLBOOK"),
                    tr("Callbook: %1 QSO looked at.").arg(m_callbookQueueDone),
                    QStringLiteral("success"));
    } else {
        // A cached result does not need a network rate limit, but still gets a
        // separate event-loop turn. Network lookups retain their 500 ms delay.
        m_callbookQueueTimer.start(cached ? 0 : 500);
        if (m_callbookQueueDone % 50 == 0)
            addActivity(QStringLiteral("CALLBOOK"),
                        tr("Callbook: %1 of %2…").arg(m_callbookQueueDone).arg(m_callbookQueueTotal),
                        QStringLiteral("info"));
    }
    emit callbookChanged();
}

int DecoLogController::damagedFieldCount() const
{
    return static_cast<int>(m_db.idsWithDamagedText().size());
}

int DecoLogController::repairImportedFields()
{
    if (m_bulkProgress >= 0 || !m_db.isOpen()) return 0;
    return finishRepairBatch(m_db.repairDamagedFields());
}

int DecoLogController::finishRepairBatch(const RepairBatchResult& result)
{
    const int repaired = result.changes.changed;
    if (repaired > 0 || result.changes.failed > 0) {
        addActivity(QStringLiteral("LOG"),
                    tr("Repaired %1 QSO from an old import; %2 failed (previous text stays in history)")
                        .arg(repaired).arg(result.changes.failed),
                    result.changes.failed ? QStringLiteral("warning") : QStringLiteral("success"));
    }
    for (const QString& error : result.changes.errors)
        addActivity(QStringLiteral("LOG"), error, QStringLiteral("error"));
    if (repaired > 0) {
        m_model->reloadAfterQslUpdate();
        emit logChanged();
        enqueueCallbook(result.emptiedIds);
    }
    return repaired;
}

bool DecoLogController::repairImportedFieldsAsync()
{
    if (m_bulkProgress >= 0 || !m_db.isOpen()) return false;
    const QString path = m_db.path();
    if (path.isEmpty() || path == QLatin1String(":memory:")) {
        repairImportedFields();
        return true;
    }
    m_bulkProgress = 0;
    emit bulkChanged();
    QPointer<DecoLogController> self(this);
    m_importPool.start([self, path] {
        LogDatabase db;
        RepairBatchResult result;
        if (!db.open(path)) {
            result.changes.failed = 1;
            result.changes.errors << db.lastError();
        } else {
            int lastPercent = -1;
            result = db.repairDamagedFields([self, &lastPercent](int done, int total) {
                const int percent = total ? done * 100 / total : 100;
                if (percent == lastPercent) return;
                lastPercent = percent;
                if (!self) return;
                QMetaObject::invokeMethod(self.data(), [self, percent] {
                    if (!self) return;
                    self->m_bulkProgress = percent / 100.0;
                    emit self->bulkChanged();
                }, Qt::QueuedConnection);
            });
        }
        if (!self) return;
        QMetaObject::invokeMethod(self.data(), [self, path, result] {
            if (!self) return;
            self->m_bulkProgress = -1;
            emit self->bulkChanged();
            if (!self->m_db.isOpen() || self->m_db.path() != path) {
                self->addActivity(QStringLiteral("LOG"),
                                  tr("A background log change finished on a log that is no longer open"),
                                  QStringLiteral("warning"));
                return;
            }
            self->finishRepairBatch(result);
        }, Qt::QueuedConnection);
    });
    return true;
}

void DecoLogController::refreshDamagedFieldCount()
{
    const quint64 generation = ++m_damagedCountGeneration;
    const QString path = m_db.path();
    const quint64 logVersion = m_logVersion;
    m_damagedFieldCount = -1;
    emit damagedFieldCountChanged();
    if (!m_db.isOpen()) {
        m_damagedFieldCount = -2;
        emit damagedFieldCountChanged();
        return;
    }
    if (path.isEmpty() || path == QLatin1String(":memory:")) {
        m_damagedFieldCount = damagedFieldCount();
        emit damagedFieldCountChanged();
        return;
    }
    QPointer<DecoLogController> self(this);
    m_importPool.start([self, path, logVersion, generation] {
        LogDatabase db;
        const int count = db.open(path) ? int(db.idsWithDamagedText().size()) : -2;
        if (!self) return;
        QMetaObject::invokeMethod(self.data(), [self, path, logVersion, generation, count] {
            if (!self || generation != self->m_damagedCountGeneration || self->m_db.path() != path) return;
            if (logVersion != self->m_logVersion) {
                self->refreshDamagedFieldCount();
                return;
            }
            self->m_damagedFieldCount = count;
            emit self->damagedFieldCountChanged();
        }, Qt::QueuedConnection);
    });
}

void DecoLogController::setCallbookAutofill(bool autofill)
{
    if (autofill == m_callbookAutofill)
        return;
    m_callbookAutofill = autofill;
    QSettings().setValue(QStringLiteral("callbook/autofill"), autofill);
    emit callbookChanged();
}

void DecoLogController::updateRotorDxBearing(const QString& call, double azimuth, const QString& band)
{
    const QString targetBand = band.isEmpty() ? bands::fromMhz(shownFrequency().toDouble()) : band;
    const bool routed = m_cluster && m_cluster->bandRotorRoutes().contains(targetBand);
    m_rotor->dxBearing(call, azimuth, !routed);
}

namespace {
// A legacy QSO can have the continental-US default saved as its own zone.
// Keep the logged value and expose any independent, conflicting location evidence.
void setUsCardZones(QVariantMap& info, const WorkedBefore& wb, const QVariantMap& book,
                    const std::optional<DxccEntity>& cty)
{
    const QString state = info.value(QStringLiteral("state")).toString();
    const auto geo = usCallZones(291, state, info.value(QStringLiteral("gridsquare")).toString());
    auto zone = [&](const char* key, int saved, int byLocation, int byBook, int byCty,
                    const QString& ctySource, int maxZone) {
        int estimate = byLocation;
        QString source = state;
        if (estimate == 0 && byBook > 0 && byBook <= maxZone) {
            estimate = byBook;
            source = book.value(QStringLiteral("source")).toString();
        }
        // A prefix cannot locate the station within a state split between ITU zones.
        if (estimate == 0 && (ctySource == QLatin1String("exact") ||
                             (geo.cq == 0 && ctySource == QLatin1String("prefix")))) {
            estimate = byCty;
            source = ctySource == QLatin1String("exact") ? QStringLiteral("CTY") : QStringLiteral("CTY ~");
        }
        const QString field = QLatin1String(key);
        const bool logged = saved > 0 && saved <= maxZone;
        info[field] = logged ? saved : estimate;
        info[field + QStringLiteral("Source")] = logged ? QStringLiteral("QSO") : source;
        if (logged && estimate > 0 && estimate != saved) {
            info[field + QStringLiteral("Alternative")] = estimate;
            info[field + QStringLiteral("AlternativeSource")] = source;
        }
    };
    const DxccEntity e = cty && cty->dxcc == 291 ? *cty : DxccEntity{};
    zone("cqz", wb.cqz, geo.cq, book.value(QStringLiteral("cqZone")).toInt(), e.cqZone, e.cqZoneSource, 40);
    zone("ituz", wb.ituz, geo.itu, book.value(QStringLiteral("ituZone")).toInt(), e.ituZone, e.ituZoneSource, 90);
}
}

void DecoLogController::refreshCallInfo()
{
    decolog::StartupSpan trace("DecoLogController::refreshCallInfo");
    const quint64 generation = m_db.openGeneration();
    const qint64 dataVersion = m_db.dataVersion();
    const qint64 changes = m_db.connectionChanges();
    if (m_callInfoBandsLogVersion != m_logVersion || m_callInfoBandsGeneration != generation
        || m_callInfoBandsDataVersion != dataVersion || m_callInfoBandsChanges != changes) {
        m_callInfoBands.clear();
        for (const CountRow& row : m_db.countByBand()) {
            if (!row.key.isEmpty())
                m_callInfoBands << row.key;
        }
        const QStringList order = bands::all();
        std::sort(m_callInfoBands.begin(), m_callInfoBands.end(), [&order](const QString& a, const QString& b) {
            const qsizetype left = order.indexOf(a), right = order.indexOf(b);
            if (left != right)
                return (left < 0 ? order.size() : left) < (right < 0 ? order.size() : right);
            return a < b;
        });
        m_callInfoBandsLogVersion = m_logVersion;
        m_callInfoBandsGeneration = generation;
        m_callInfoBandsDataVersion = dataVersion;
        m_callInfoBandsChanges = changes;
    }
    const WorkedBefore wb = m_db.workedBefore(m_lookupCall, m_lookupQsoId);
    QVariantList recent;
    for (const WorkedEntry& e : wb.recent) {
        recent << QVariantMap{
            {QStringLiteral("date"), e.on.toString(dates::format())},
            {QStringLiteral("band"), e.band},
            {QStringLiteral("mode"), e.mode},
            {QStringLiteral("lotw"), e.lotwRcvd == QLatin1String("Y")},
        };
    }

    QVariantMap info{
        {QStringLiteral("call"), m_lookupCall},
        {QStringLiteral("count"), wb.count},
        {QStringLiteral("bands"), wb.bands},
        {QStringLiteral("modes"), wb.modes},
        {QStringLiteral("last"), wb.last.isValid() ? wb.last.toString(dates::format() + QStringLiteral(" HH:mm")) : QString()},
        {QStringLiteral("lastBand"), wb.lastBand},
        {QStringLiteral("lastMode"), wb.lastMode},
        {QStringLiteral("lastId"), wb.lastId},
        {QStringLiteral("name"), wb.name},
        {QStringLiteral("qth"), wb.qth},
        {QStringLiteral("gridsquare"), wb.gridsquare},
        {QStringLiteral("country"), wb.country},
        {QStringLiteral("state"), wb.state},
        {QStringLiteral("dxcc"), wb.dxcc},
        {QStringLiteral("cqz"), wb.cqz},
        {QStringLiteral("ituz"), wb.ituz},
        {QStringLiteral("recent"), recent},
        {QStringLiteral("workedFt2"), wb.modes.contains(QStringLiteral("FT2"))},
        {QStringLiteral("slots"), slotGrid(m_db.bandModeSlotsForCall(m_lookupCall), m_callInfoBands)},
    };

    // Il callbook completa quello che il log non sa: nome, QTH, locatore. Quello
    // che c'e' nel log resta, perche' e' quello che l'operatore ha confermato.
    const auto e = m_countries.lookup(m_lookupCall);
    QVariantMap locationBook;
    if (const auto it = m_callbookResults.constFind(m_lookupCall); it != m_callbookResults.constEnd()) {
        const QVariantMap& cb = *it;
        info[QStringLiteral("callbook")] = cb;
        auto prefer = [&info](const char* key, const QVariant& value) {
            if (info.value(QLatin1String(key)).toString().isEmpty() && !value.toString().isEmpty())
                info[QLatin1String(key)] = value;
        };
        prefer("name", cb.value(QStringLiteral("name")));
        prefer("qth", cb.value(QStringLiteral("qth")));
        const QString grid = cb.value(QStringLiteral("grid")).toString().trimmed();
        const QString state = cb.value(QStringLiteral("state")).toString().trimmed();
        const int bookDxcc = cb.value(QStringLiteral("dxcc")).toInt() > 0 ? cb.value(QStringLiteral("dxcc")).toInt()
                              : m_countries.dxccForCountryName(cb.value(QStringLiteral("country")).toString());
        const bool gridAgrees = grid.startsWith(wb.gridsquare, Qt::CaseInsensitive)
                                || wb.gridsquare.startsWith(grid, Qt::CaseInsensitive);
        const bool stateAgrees = wb.state.isEmpty() || state.isEmpty() || wb.state.compare(state, Qt::CaseInsensitive) == 0;
        const bool matchesCty = !e || !bookDxcc || bookDxcc == e->dxcc;
        if (matchesCty && (!m_lookupQsoId || (gridAgrees && stateAgrees && (!bookDxcc || !wb.dxcc || bookDxcc == wb.dxcc)))) {
            locationBook = cb;
            prefer("gridsquare", cb.value(QStringLiteral("grid")));
            prefer("country", cb.value(QStringLiteral("country")));
            prefer("state", cb.value(QStringLiteral("state")));
            if (wb.cqz == 0 && cb.value(QStringLiteral("cqZone")).toInt() > 0)
                info[QStringLiteral("cqz")] = cb.value(QStringLiteral("cqZone"));
            if (wb.ituz == 0 && cb.value(QStringLiteral("ituZone")).toInt() > 0)
                info[QStringLiteral("ituz")] = cb.value(QStringLiteral("ituZone"));
        }
    } else if (m_callbookErrors.contains(m_lookupCall)) {
        info[QStringLiteral("callbookError")] = m_callbookErrors.value(m_lookupCall);
    }
    if (m_callbook.provider() != CallbookClient::Provider::None)
        info[QStringLiteral("callbookSource")] = m_callbook.provider() == CallbookClient::Provider::Qrz
                                                     ? QStringLiteral("QRZ.com") : QStringLiteral("HamQTH");

    // L'entita' dal nominativo: vale anche per chi non e' ancora nel log.
    std::optional<maidenhead::LatLon> dx = maidenhead::toLatLon(info.value(QStringLiteral("gridsquare")).toString());
    if (e) {
        info[QStringLiteral("entity")] = e->name;
        info[QStringLiteral("entityDxcc")] = e->dxcc;
        info[QStringLiteral("entityCont")] = e->continent;
        const auto cb=info.value(QStringLiteral("callbook")).toMap();
        const int callbookDxcc=m_countries.callbookDxccMismatch(m_lookupCall,cb.value(QStringLiteral("dxcc")).toInt(),
                                                                cb.value(QStringLiteral("country")).toString());
        if (callbookDxcc>0) {
            info[QStringLiteral("entityMismatch")]=true;
            info[QStringLiteral("callbookDxcc")]=callbookDxcc;
            info[QStringLiteral("callbookEntity")]=cb.value(QStringLiteral("country")).toString();
        }
        if (const auto s = entitySummary(e->dxcc)) {
            info[QStringLiteral("entityWorked")] = s->worked.count;
            info[QStringLiteral("entityBands")] = s->worked.bands;
            info[QStringLiteral("entityModes")] = s->worked.modes;
            info[QStringLiteral("entitySlots")] = slotGrid(s->cells, m_callInfoBands);
        } else {
            // Si stanno contando: la scheda si completa da sola fra un attimo, e
            // intanto non dice "nuovo DXCC" a vuoto.
            info[QStringLiteral("entityCounting")] = true;
        }
        if (info.value(QStringLiteral("country")).toString().isEmpty())
            info[QStringLiteral("country")] = e->name;
        if (info.value(QStringLiteral("cqz")).toInt() == 0)
            info[QStringLiteral("cqz")] = e->cqZone;
        if (info.value(QStringLiteral("ituz")).toInt() == 0)
            info[QStringLiteral("ituz")] = e->ituZone;
        if (!dx) {
            // Senza locatore la posizione e' il centro dell'entita': basta per
            // l'azimut, la distanza e' indicativa.
            dx = maidenhead::LatLon{e->lat, e->lon};
            info[QStringLiteral("positionApprox")] = true;
        }
    }
    const int bookDxcc = locationBook.value(QStringLiteral("dxcc")).toInt();
    const int locationDxcc = wb.dxcc > 0 ? wb.dxcc : bookDxcc > 0 ? bookDxcc : e ? e->dxcc : 0;
    if (locationDxcc == 291)
        setUsCardZones(info, wb, locationBook, e);
    const auto me = maidenhead::toLatLon(myGrid());
    if (dx) {
        info[QStringLiteral("position")] = positionMap(dx);
        // Ora locale approssimata dal fuso "solare": basta per capire se dall'altra
        // parte e' notte fonda.
        info[QStringLiteral("utcOffsetHours")] = static_cast<int>(std::lround(dx->lon / 15.0));
    }
    if (dx && me) {
        info[QStringLiteral("distanceKm")] = qRound(maidenhead::distanceKm(*me, *dx));
        info[QStringLiteral("azimuth")] = qRound(maidenhead::azimuthDeg(*me, *dx));
    }

    if (wb.lastId > 0) {
        QVariantList qsl;
        const QList<QslState> states = m_db.qslStatus(wb.lastId);
        for (const QString& service : kServices) {
            QString sent = QStringLiteral("N"), rcvd = QStringLiteral("N");
            for (const auto& s : states) {
                if (s.service == service) {
                    sent = s.sent;
                    rcvd = s.rcvd;
                }
            }
            qsl << QVariantMap{{QStringLiteral("label"), serviceLabel(service)},
                               {QStringLiteral("sent"), sent},
                               {QStringLiteral("rcvd"), rcvd}};
        }
        info[QStringLiteral("qsl")] = qsl;
    }
    m_callInfo = info;
    // Se il rotore deve seguire quello che si lavora, questa e' la rotta buona.
    if (m_rotor && info.contains(QStringLiteral("azimuth"))) {
        updateRotorDxBearing(m_lookupCall, info.value(QStringLiteral("azimuth")).toDouble(), m_lookupSpotBand);
    } else if (m_rotor && dx) {
        // Senza il QTH della stazione, la rotta si conta da quello del
        // gateway del rotore: "Punta il DX" funziona lo stesso.
        updateRotorDxBearing(m_lookupCall, m_rotor->bearingTo(dx->lat, dx->lon), m_lookupSpotBand);
    }
    emit lookupChanged();
}

void DecoLogController::requestBandModeQsos(const QString& token, const QString& call, int dxcc,
                                            const QString& band, const QString& group)
{
    const QString path = m_db.path();
    if (path.isEmpty() || path == QLatin1String(":memory:")) {
        bool ok = false;
        const auto rows = m_db.qsosForBandModeSlot(call, dxcc, band, group, &ok);
        emit bandModeQsosReady(token, rows, ok);
        return;
    }
    QPointer<DecoLogController> self(this);
    m_callInfoPool.start([self, path, token, call, dxcc, band, group] {
        bool ok = false;
        QVariantList rows;
        {
            LogDatabase db;
            if (db.open(path)) rows = db.qsosForBandModeSlot(call, dxcc, band, group, &ok);
        }
        if (self) QMetaObject::invokeMethod(self.data(), [self, token, rows, ok] {
            if (self) emit self->bandModeQsosReady(token, rows, ok);
        }, Qt::QueuedConnection);
    });
}

void DecoLogController::requestAwardEntityQsos(const QString& token, const QString& award, const QString& key, const QString& band)
{
    const QString path = m_db.path(), identity = m_db.identity();
    const quint64 generation = m_db.openGeneration(), version = m_logVersion, statsGeneration = m_statsGeneration;
    AwardFilter filter = m_awardFilter;
    if (!band.isEmpty()) filter.band = band;
    QHash<int, QString> names;
    for (const auto& entity : m_countries.entities()) names.insert(entity.dxcc, entity.name);
    const AwardCalculator calc = awardCalculator(names);
    const auto collect = [calc, filter, award, key](LogDatabase& db, bool* ok) {
        AwardContributions contributions; contributions.awards.insert(award);
        QString error;
        calc.compute(db, filter, &contributions, &error);
        if (!error.isEmpty()) { *ok = false; return QVariantList(); }
        QList<qint64> ids = contributions.qsoIds.value(award).value(key).values();
        std::sort(ids.begin(), ids.end(), std::greater<qint64>());
        QVariantList rows;
        for (qint64 id : ids) {
            const auto record = db.record(id); if (!record) continue;
            QStringList services;
            for (const auto& state : db.qslStatus(id)) {
                if (state.rcvd.compare(QLatin1String("Y"),Qt::CaseInsensitive)==0) services << state.service;
                else if ((state.service==QLatin1String("card") || state.service==QLatin1String("lotw") || state.service==QLatin1String("eqsl")) &&
                         state.rcvd.compare(QLatin1String("V"),Qt::CaseInsensitive)==0) services << state.service + QStringLiteral(" (V)");
            }
            const QString credit=record->value(QStringLiteral("CREDIT_GRANTED"));
            rows << QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("call"), record->value("CALL")},
                {QStringLiteral("date"), record->value("QSO_DATE")}, {QStringLiteral("time"), record->value("TIME_ON")},
                {QStringLiteral("band"), record->value("BAND")}, {QStringLiteral("mode"), record->value("SUBMODE").isEmpty() ? record->value("MODE") : record->value("SUBMODE")},
                {QStringLiteral("services"), services.join(QStringLiteral(", "))},
                {QStringLiteral("creditGranted"),credit.left(512)+(credit.size()>512 ? QStringLiteral("…") : QString())}};
        }
        return rows;
    };
    if (path.isEmpty() || path == QLatin1String(":memory:")) {
        bool ok=m_db.isOpen(); const auto rows=ok ? collect(m_db,&ok) : QVariantList();
        emit awardEntityQsosReady(token, rows, ok); return;
    }
    QPointer<DecoLogController> self(this);
    m_callInfoPool.start([self, path, identity, generation, version, statsGeneration, token, collect] {
        LogDatabase db; bool ok = db.openReadOnly(path, 3000) && db.identity() == identity;
        const QVariantList rows = ok ? collect(db,&ok) : QVariantList();
        if (self) QMetaObject::invokeMethod(self.data(), [self, token, rows, ok, path, identity, generation, version, statsGeneration] {
            if (self) emit self->awardEntityQsosReady(token, rows, ok && self->m_db.path() == path
                && self->m_db.identity() == identity && self->m_db.openGeneration() == generation && self->m_logVersion == version
                && self->m_statsGeneration == statsGeneration);
        }, Qt::QueuedConnection);
    });
}

std::optional<DecoLogController::EntitySummary> DecoLogController::entitySummary(int dxcc)
{
    const QString dbPath = m_db.path();
    // Un log di prova in memoria non si apre da un altro filo: si conta qui.
    if (dbPath.isEmpty() || dbPath == QLatin1String(":memory:"))
        return EntitySummary{m_logVersion, m_db.dxccWorked(dxcc), m_db.bandModeSlotsForDxcc(dxcc)};
    const auto it = m_entitySummaries.constFind(dxcc);
    const bool fresh = it != m_entitySummaries.constEnd() && it->version == m_logVersion;
    if (!fresh && !m_entityCounting.contains(dxcc)) {
        m_entityCounting.insert(dxcc);
        const quint64 version = m_logVersion;
        QPointer<DecoLogController> self(this);
        m_callInfoPool.start([self, dbPath, dxcc, version] {
            LogDatabase db;
            const bool ok = db.open(dbPath);
            EntitySummary s;
            s.version = version;
            if (ok) {
                s.worked = db.dxccWorked(dxcc);
                s.cells = db.bandModeSlotsForDxcc(dxcc);
            }
            QMetaObject::invokeMethod(
                self.data(), [self, dxcc, s, ok] {
                    if (!self)
                        return;
                    self->m_entityCounting.remove(dxcc);
                    if (!ok)
                        return;
                    self->m_entitySummaries.insert(dxcc, s);
                    // La scheda aperta su quell'entita' si completa.
                    if (self->m_callInfo.value(QStringLiteral("entityDxcc")).toInt() == dxcc)
                        self->refreshCallInfo();
                },
                Qt::QueuedConnection);
        });
    }
    if (it == m_entitySummaries.constEnd())
        return std::nullopt;
    return *it;
}

void DecoLogController::addActivity(const QString& category, const QString& text, const QString& level)
{
    if (!m_activityModel)
        m_activityModel = new ActivityModel(kMaxActivity, this);
    m_activityModel->add(nowUtcLabel(), category, text, level);
    // Per le prove dall'esterno (tst_udppipeline): il registro attivita' anche
    // su stderr, una riga per voce.
    static const bool trace = qEnvironmentVariableIntValue("DECODXLOG_TRACE_ACTIVITY") == 1;
    if (trace)
        fprintf(stderr, "[activity] %s|%s|%s\n", qPrintable(category), qPrintable(level), qPrintable(text));
}

void DecoLogController::clearActivity()
{
    if (m_activityModel)
        m_activityModel->clear();
}

} // namespace decolog::app
