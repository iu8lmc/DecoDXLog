#include "app/ClusterController.h"
#include "core/TestAudio.h"

#include "core/Bands.h"
#include "../StartupTrace.h"

#include <QElapsedTimer>
#include <QPointer>

#include "core/ConnectionProbe.h"
#include "core/CredentialStore.h"
#include "core/Dates.h"
#include "core/DecodeText.h"
#include "core/DecoLinkServer.h"
#include "core/LogDatabase.h"
#include "core/Maidenhead.h"
#include "core/NetworkError.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSettings>
#include <QStandardPaths>
#include <QUuid>

namespace decolog::app {

using namespace decolog::core;

namespace {

constexpr int kMaxConsole = 400;

QString lotwUsersPath()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
        .filePath(QStringLiteral("lotw-user-activity.csv"));
}

QVariantList jsonToList(const QString& json)
{
    return QJsonDocument::fromJson(json.toUtf8()).array().toVariantList();
}

QString listToJson(const QVariantList& list)
{
    return QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(list)).toJson(QJsonDocument::Compact));
}

QString clusterCredential(const QString& sourceId)
{
    return QStringLiteral("cluster:") + sourceId;
}

// Il continente dello spotter: "EA5WU-#" e "IK8XXX-2" sono EA5WU e IK8XXX.
QString spotterCall(const QString& spotter)
{
    QString c = spotter;
    const qsizetype dash = c.indexOf(QLatin1Char('-'));
    if (dash > 0)
        c = c.left(dash);
    return c;
}

} // namespace

// ── Regole ────────────────────────────────────────────────────────────────────

QVariantMap ClusterController::AlertRule::toMap() const
{
    return {{QStringLiteral("id"), id},           {QStringLiteral("name"), name},
            {QStringLiteral("enabled"), enabled}, {QStringLiteral("voice"), voice},
            {QStringLiteral("decodium"), decodium}, {QStringLiteral("popup"), popup},
            {QStringLiteral("sound"), sound},       {QStringLiteral("filter"), filter.toMap()}};
}

ClusterController::AlertRule ClusterController::AlertRule::fromMap(const QVariantMap& m)
{
    AlertRule r;
    r.id = m.value(QStringLiteral("id")).toString();
    if (r.id.isEmpty())
        r.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    r.name = m.value(QStringLiteral("name")).toString().trimmed();
    r.enabled = m.value(QStringLiteral("enabled"), true).toBool();
    r.voice = m.value(QStringLiteral("voice"), true).toBool();
    r.decodium = m.value(QStringLiteral("decodium"), true).toBool();
    r.popup = m.value(QStringLiteral("popup"), false).toBool();
    r.sound = m.value(QStringLiteral("sound"), false).toBool();
    r.filter = SpotFilter::fromMap(m.value(QStringLiteral("filter")).toMap());
    return r;
}

// ── Avvio e impostazioni ──────────────────────────────────────────────────────

ClusterController::ClusterController(Context context, QObject* parent)
    : QObject(parent)
    , m_ctx(std::move(context))
{
    QSettings s;
    const auto savedRoutes=QJsonDocument::fromJson(s.value(QStringLiteral("cluster/bandRadioRoutes")).toByteArray()).object().toVariantMap();
    for (auto it=savedRoutes.cbegin();it!=savedRoutes.cend();++it)
        if ((it.value().toInt()==1 || it.value().toInt()==2) && bands::all().contains(it.key())) m_bandRadioRoutes.insert(it.key(),it.value().toInt());
    const auto savedRotors=QJsonDocument::fromJson(s.value(QStringLiteral("cluster/bandRotorRoutes")).toByteArray()).object().toVariantMap();
    for (auto it=savedRotors.cbegin();it!=savedRotors.cend();++it)
        if ((it.value().toInt()==1 || it.value().toInt()==2) && bands::all().contains(it.key())) m_bandRotorRoutes.insert(it.key(),it.value().toInt());
    m_autoPointRotor=s.value(QStringLiteral("cluster/autoPointRotor"),false).toBool();
    m_routeBandChanges=s.value(QStringLiteral("cluster/routeBandChanges"),false).toBool();
    m_filter = SpotFilter::fromMap(QJsonDocument::fromJson(s.value(QStringLiteral("cluster/filter")).toString().toUtf8())
                                       .object().toVariantMap());
    m_followBand = s.value(QStringLiteral("cluster/followDecodiumBand"), false).toBool();
    m_savedFilters = QJsonDocument::fromJson(s.value(QStringLiteral("cluster/savedFilters")).toString().toUtf8())
                         .object().toVariantMap();
    m_sendToDecodium = s.value(QStringLiteral("cluster/sendToDecodium"), true).toBool();
    m_logSpotAlerts = s.value(QStringLiteral("cluster/logSpotAlerts"), false).toBool();
    const QVariantMap assistant = QJsonDocument::fromJson(
        s.value(QStringLiteral("cluster/assistantPreferences")).toString().toUtf8())
                                      .object().toVariantMap();
    m_assistantPreferences.newEntityWeight = assistant.value(QStringLiteral("newEntityWeight"), 40).toInt();
    m_assistantPreferences.newBandWeight = assistant.value(QStringLiteral("newBandWeight"), 25).toInt();
    m_assistantPreferences.newModeWeight = assistant.value(QStringLiteral("newModeWeight"), 15).toInt();
    m_assistantPreferences.newReferenceWeight = assistant.value(QStringLiteral("newReferenceWeight"), 20).toInt();
    m_assistantPreferences.propagationWeight = assistant.value(QStringLiteral("propagationWeight"), 20).toInt();
    m_assistantPreferences.freshnessMinutes = assistant.value(QStringLiteral("freshnessMinutes"), 30).toInt();
    m_assistantPreferences.rejectStale = assistant.value(QStringLiteral("rejectStale"), false).toBool();
    m_assistantPreferences.stalePenalty = assistant.value(QStringLiteral("stalePenalty"), 0.5).toDouble();
    m_assistantPreferences.awardAccount = assistant.value(QStringLiteral("awardAccount")).toString();
    m_assistantPreferences.prioritizeWorkedUnconfirmed = assistant.value(QStringLiteral("prioritizeWorkedUnconfirmed"), true).toBool();
    m_assistantPreferences.requireFeasible = assistant.value(QStringLiteral("requireFeasible"), false).toBool();
    m_assistantPreferences.availableBands = assistant.value(QStringLiteral("availableBands")).toStringList();
    m_assistantPreferences.availableModes = assistant.value(QStringLiteral("availableModes")).toStringList();
    m_assistantPreferences.availableRadios = assistant.value(QStringLiteral("availableRadios")).toStringList();
    m_assistantPreferences.availableAntennas = assistant.value(QStringLiteral("availableAntennas")).toStringList();
    m_voiceEnabled = s.value(QStringLiteral("cluster/voice/enabled"), true).toBool();
    m_voiceName = s.value(QStringLiteral("cluster/voice/name")).toString();
    m_voiceRate = s.value(QStringLiteral("cluster/voice/rate"), 0).toInt();
    m_voiceVolume = s.value(QStringLiteral("cluster/voice/volume"), 80).toInt();
    m_voicePhonetic = s.value(QStringLiteral("cluster/voice/phonetic"), false).toBool();
    m_voiceLanguage = s.value(QStringLiteral("cluster/voice/language"), QStringLiteral("it")).toString();
    m_voiceCooldown = s.value(QStringLiteral("cluster/voice/cooldownMinutes"), 20).toInt();
    if (!m_voiceName.isEmpty())
        m_voice.setVoice(m_voiceName);
    m_voice.setRate(m_voiceRate);
    m_voice.setVolume(m_voiceVolume);

    if (m_ctx.credentials) {
        connect(m_ctx.credentials, &CredentialStore::changed, this, &ClusterController::sourcesChanged);
        connect(m_ctx.credentials, &CredentialStore::finished, this,
                [this](const QString& service, bool ok, const QString& message) {
                    const QString prefix = QStringLiteral("cluster:");
                    if (!service.startsWith(prefix))
                        return;
                    const QString id = service.mid(prefix.size());
                    ClusterConnection* c = connectionFor(id);
                    if (!c) {
                        m_restartAfterPasswordSave.remove(id);
                        return;
                    }
                    m_passwordStatus.insert(id, message);
                    emit sourcesChanged();
                    const bool restart = m_restartAfterPasswordSave.remove(id);
                    if (!ok || !restart || !c->source().enabled)
                        return;
                    // Un errore di lettura del portachiavi arresta i tentativi:
                    // dopo avere salvato una password valida si riparte subito.
                    c->stop();
                    c->start();
                });
    }

    if (s.contains(QStringLiteral("cluster/rules"))) {
        for (const QVariant& v : jsonToList(s.value(QStringLiteral("cluster/rules")).toString()))
            m_rules << AlertRule::fromMap(v.toMap());
    } else {
        // Le due regole che quasi tutti vogliono: un DXCC nuovo si dice a voce, una
        // banda o un modo nuovi si segnalano senza parlare.
        AlertRule dxcc;
        dxcc.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        dxcc.name = tr("New DXCC");
        dxcc.filter.anyStatus = StatusNewDxcc;
        dxcc.filter.maxAgeMinutes = 10;
        AlertRule slot;
        slot.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        slot.name = tr("New band or mode");
        slot.voice = false;
        slot.filter.anyStatus = StatusNewBand | StatusNewMode;
        slot.filter.maxAgeMinutes = 10;
        m_rules << dxcc << slot;
    }

    m_indexDebounce.setSingleShot(true);
    m_indexDebounce.setInterval(1500);
    connect(&m_indexDebounce, &QTimer::timeout, this, [this] { rebuildIndexInBackground(); });
    m_indexPool.setMaxThreadCount(1);
    applyFilterToModel();
}

void ClusterController::rebuildIndexInBackground()
{
    // L'elenco di chi e' gia' stato lavorato si rifa' su un altro filo, con una
    // connessione sua al log: su un log grande costa un decimo di secondo, e
    // dopo ogni QSO era un decimo di secondo di finestra ferma.
    if (!m_ctx.db || !m_ctx.db->isOpen() || m_ctx.db->path().isEmpty() || m_ctx.db->path() == QLatin1String(":memory:")) {
        rebuildIndex();
        m_model.restatus([this](const EnrichedSpot& e) { return statusOf(e); });
        ++m_spotRevision;
        emit spotsUpdated();
        return;
    }
    bool lotw = true, card = true, eqsl = false;
    if (m_ctx.confirmations)
        m_ctx.confirmations(lotw, card, eqsl);
    const QString path = m_ctx.db->path();
    const quint64 generation = ++m_indexGeneration;
    QPointer<ClusterController> self(this);
    m_indexPool.start([self, path, lotw, card, eqsl, generation] {
        LogDatabase db;
        if (!db.open(path))
            return;
        LogIndex index;
        index.rebuild(db, lotw, card, eqsl);
        db.close();
        QMetaObject::invokeMethod(
            self.data(),
            [self, index, generation] {
                if (!self || generation != self->m_indexGeneration)
                    return;
                self->m_index = index;
                self->m_model.restatus([s = self.data()](const EnrichedSpot& e) { return s->statusOf(e); });
                ++self->m_spotRevision;
                emit self->spotsUpdated();
                emit self->indexRebuilt();
            },
            Qt::QueuedConnection);
    });
}

ClusterController::~ClusterController()
{
    for (ClusterConnection* c : m_connections)
        c->stop();
}

void ClusterController::start()
{
    if (m_started)
        return;
    m_started = true;
    rebuildIndexInBackground();
    loadLotwUsers();

    QSettings s;
    QList<ClusterSource> list;
    if (s.contains(QStringLiteral("cluster/sources"))) {
        for (const QVariant& v : jsonToList(s.value(QStringLiteral("cluster/sources")).toString()))
            list << ClusterSource::fromMap(v.toMap());
    } else {
        // Primo avvio: il nodo che usa gia' Decodium, acceso; gli altri si aggiungono.
        ClusterSource first = ClusterSource::presets().first();
        first.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        list << first;
    }
    for (const ClusterSource& src : list)
        createConnection(src);
    saveSources();
    emit sourcesChanged();
}

void ClusterController::createConnection(const ClusterSource& source)
{
    auto* c = new ClusterConnection(source, this);
    c->setLoginProvider([this] { return m_ctx.stationCall ? m_ctx.stationCall() : QString(); });
    c->setSecretReader([this, c](const QString& service, std::function<void(const QString&, const QString&)> done) {
        if (!m_ctx.credentials) {
            done({}, tr("no keystore"));
            return;
        }
        // Non interrogare il portachiavi per una password che l'app non ha mai
        // dichiarato di avere. "Nessuna password salvata" e "voce corrotta o
        // non decifrabile" sono due diagnosi diverse e richiedono azioni diverse.
        if (!m_ctx.credentials->hasSecret(service)) {
            done({}, {});
            return;
        }
        if (service.startsWith(QLatin1String("cluster:"))
            && !m_ctx.credentials->clusterBindingMatches(service,c->source().toMap())) {
            done({},tr("the saved node password belongs to a different source endpoint; review and save it again"));
            return;
        }
        m_ctx.credentials->readSecret(service, std::move(done));
    });
    connect(c, &ClusterConnection::spotReceived, this, &ClusterController::onSpot);
    connect(c, &ClusterConnection::lineReceived, this, [this, c](const QString& line) {
        addConsole(c->source().name, line);
    });
    connect(c, &ClusterConnection::stateChanged, this, [this, c] {
        addConsole(c->source().name, QStringLiteral("— %1").arg(c->stateText()));
        emit sourcesChanged();
    });
    m_connections << c;
    if (source.enabled)
        c->start();
}

ClusterConnection* ClusterController::connectionFor(const QString& id) const
{
    for (ClusterConnection* c : m_connections) {
        if (c->source().id == id)
            return c;
    }
    return nullptr;
}

void ClusterController::saveSources() const
{
    QVariantList list;
    for (const ClusterConnection* c : m_connections)
        list << c->source().toMap();
    QSettings().setValue(QStringLiteral("cluster/sources"), listToJson(list));
}

void ClusterController::saveRules() const
{
    QVariantList list;
    for (const AlertRule& r : m_rules)
        list << r.toMap();
    QSettings().setValue(QStringLiteral("cluster/rules"), listToJson(list));
}

QVariantList ClusterController::sources() const
{
    QVariantList out;
    for (const ClusterConnection* c : m_connections) {
        QVariantMap m = c->source().toMap();
        m.insert(QStringLiteral("state"), static_cast<int>(c->state()));
        m.insert(QStringLiteral("online"), c->state() == ClusterConnection::State::Online);
        m.insert(QStringLiteral("stateText"), c->stateText());
        m.insert(QStringLiteral("spotCount"), c->spotCount());
        m.insert(QStringLiteral("lastSpot"), c->lastSpotAt().isValid() ? c->lastSpotAt().toString(QStringLiteral("HH:mm")) : QString());
        m.insert(QStringLiteral("checking"), m_checking.contains(c->source().id));
        m.insert(QStringLiteral("checkText"), m_checkText.value(c->source().id));
        const QString service=clusterCredential(c->source().id);
        const bool stored=m_ctx.credentials && m_ctx.credentials->hasSecret(service);
        m.insert(QStringLiteral("passwordStored"),stored);
        QString status=m_passwordStatus.value(c->source().id);
        if (stored && status.isEmpty() && !m_ctx.credentials->clusterBindingMatches(service,c->source().toMap()))
            status=tr("The saved node password belongs to a different source endpoint; review and save it again.");
        m.insert(QStringLiteral("passwordStatus"),status);
        out << m;
    }
    return out;
}

QVariantList ClusterController::presets() const
{
    QVariantList out;
    for (const ClusterSource& s : ClusterSource::presets())
        out << s.toMap();
    return out;
}

int ClusterController::onlineCount() const
{
    return static_cast<int>(std::count_if(m_connections.cbegin(), m_connections.cend(), [](const ClusterConnection* c) {
        return c->state() == ClusterConnection::State::Online;
    }));
}

QString ClusterController::addSource(const QVariantMap& map)
{
    ClusterSource s = ClusterSource::fromMap(map);
    s.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (s.name.isEmpty())
        s.name = s.host;
    createConnection(s);
    saveSources();
    emit sourcesChanged();
    return s.id;
}

QString ClusterController::addPreset(int index)
{
    const auto list = ClusterSource::presets();
    if (index < 0 || index >= list.size())
        return {};
    return addSource(list.at(index).toMap());
}

void ClusterController::updateSource(const QString& id, const QVariantMap& map)
{
    ClusterConnection* c = connectionFor(id);
    if (!c)
        return;
    ClusterSource s = ClusterSource::fromMap(map);
    s.id = id;
    const bool wasEnabled = c->source().enabled;
    c->setSource(s);
    if (s.enabled && !wasEnabled)
        c->start();
    else if (!s.enabled && wasEnabled)
        c->stop();
    saveSources();
    emit sourcesChanged();
}

bool ClusterController::restoreProtectedCommands(const QVariantMap& expected, const QString& commands)
{
    auto* c=connectionFor(expected.value("id").toString());
    if (!c || commands.isEmpty()) return false;
    auto source=c->source();
    if (source.enabled || !source.commands.isEmpty()
        || source.host.trimmed().compare(expected.value("host").toString().trimmed(),Qt::CaseInsensitive)!=0
        || source.port!=expected.value("port").toInt()
        || source.login.trimmed()!=expected.value("login").toString().trimmed()
        || source.type!=expected.value("type").toString()) return false;
    source.commands=commands; c->setSource(source); saveSources();
    QSettings settings; settings.sync();
    emit sourcesChanged();
    return settings.status()==QSettings::NoError;
}

void ClusterController::removeSource(const QString& id)
{
    ClusterConnection* c = connectionFor(id);
    if (!c)
        return;
    c->stop();
    m_connections.removeOne(c);
    m_checkText.remove(id);
    m_passwordStatus.remove(id);
    m_checking.remove(id);
    if (m_ctx.credentials && m_ctx.credentials->hasSecret(clusterCredential(id)))
        m_ctx.credentials->remove(clusterCredential(id));
    c->deleteLater();
    saveSources();
    emit sourcesChanged();
}

void ClusterController::saveSourcePassword(const QString& id, const QString& password)
{
    ClusterConnection* c = connectionFor(id);
    if (!c || !m_ctx.credentials || password.isEmpty())
        return;
    if (!m_ctx.credentials->prepareClusterPasswordReplacement(clusterCredential(id),c->source().toMap())) {
        m_passwordStatus.insert(id,tr("Cannot save the node password endpoint; the password was not changed."));
        emit sourcesChanged(); return;
    }
    m_passwordStatus.insert(id, tr("Saving the node password in the system keystore…"));
    m_restartAfterPasswordSave.insert(id);
    emit sourcesChanged();
    m_ctx.credentials->save(clusterCredential(id), c->source().login, password);
}

void ClusterController::removeSourcePassword(const QString& id)
{
    if (!connectionFor(id) || !m_ctx.credentials)
        return;
    m_restartAfterPasswordSave.remove(id);
    m_passwordStatus.insert(id, tr("Removing the node password from the system keystore…"));
    emit sourcesChanged();
    m_ctx.credentials->remove(clusterCredential(id));
}

void ClusterController::checkSource(const QString& id)
{
    const ClusterConnection* c = connectionFor(id);
    if (!c || m_checking.contains(id))
        return;
    const ClusterSource s = c->source();
    if (s.type == QLatin1String("pota") || s.host.isEmpty()) {
        m_checkText.insert(id, tr("Nothing to check here: this source is read over the web, not through a node connection."));
        emit sourcesChanged();
        return;
    }
    m_checking.insert(id);
    m_checkText.insert(id, tr("Checking…"));
    emit sourcesChanged();
    auto* probe = new ConnectionProbe(this);
    connect(probe, &ConnectionProbe::finished, this, [this, id, probe](const ConnectionProbe::Result& result) {
        m_checking.remove(id);
        probe->deleteLater();
        if (!connectionFor(id))
            return;   // tolta mentre si controllava
        m_checkText.insert(id, result.text());
        emit sourcesChanged();
    });
    probe->start(s.host, static_cast<quint16>(s.port));
}

void ClusterController::setSourceEnabled(const QString& id, bool enabled)
{
    ClusterConnection* c = connectionFor(id);
    if (!c)
        return;
    ClusterSource s = c->source();
    s.enabled = enabled;
    c->setSource(s);
    if (enabled)
        c->start();
    else
        c->stop();
    saveSources();
    emit sourcesChanged();
}

QString ClusterController::sendCommand(const QString& sourceId, const QString& command)
{
    const QString cmd = command.trimmed();
    if (cmd.isEmpty())
        return {};
    // Un nodo scelto per nome che non c'e' piu' non e' un motivo per finire su un altro.
    ClusterConnection* target = sourceId.isEmpty() ? nullptr : connectionFor(sourceId);
    if (!sourceId.isEmpty() && !target)
        return tr("No cluster node connected");
    if (!target) {
        for (ClusterConnection* c : m_connections) {
            if (c->state() == ClusterConnection::State::Online && c->source().type == QLatin1String("cluster")) {
                target = c;
                break;
            }
        }
    }
    if (!target || !target->send(cmd))
        return tr("No cluster node connected");
    addConsole(target->source().name, QStringLiteral("> ") + cmd);
    return {};
}

QVariantMap ClusterController::checkSpot(const QString& call, const QString& freqKhz, const QString& comment) const
{
    constexpr int kMaxComment = 30;   // oltre, il nodo taglia
    QVariantMap out{{QStringLiteral("ok"), false}};
    const QString c = call.trimmed().toUpper();
    out.insert(QStringLiteral("call"), c);
    out.insert(QStringLiteral("comment"), comment.simplified().left(kMaxComment));

    bool numeric = false;
    double f = QString(freqKhz).trimmed().replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&numeric);
    // 14.074 e' in MHz: in kHz una frequenza cosi' bassa non c'e' nelle bande da spottare.
    if (numeric && f > 0 && f < 100)
        f *= 1000.0;

    // Special-event calls can have longer suffixes than decoded FT messages.
    // Keep this spot-entry check separate from the stricter decode parser.
    static const QRegularExpression spotCall(QStringLiteral(
        "^(?:[A-Z0-9]{1,4}/)?[A-Z0-9]{1,3}[0-9][A-Z0-9]{0,8}[A-Z](?:/[A-Z0-9]{1,4})?$"));
    if (!decodetext::looksLikeCall(c) && !spotCall.match(c).hasMatch()) {
        out.insert(QStringLiteral("error"), c.isEmpty() ? tr("Write the callsign to spot")
                                                       : tr("This does not look like a callsign"));
        return out;
    }
    if (!numeric || f <= 0) {
        out.insert(QStringLiteral("error"), tr("The frequency in kHz is needed (14074.0)"));
        return out;
    }
    const QString freq = QString::number(f, 'f', 1);
    out.insert(QStringLiteral("freqKhz"), freq);
    const QString band = bandOf(f);
    out.insert(QStringLiteral("band"), band);
    if (band.isEmpty()) {
        out.insert(QStringLiteral("error"), tr("%1 kHz is outside the amateur bands").arg(freq));
        return out;
    }

    // Gia' segnalata da poco, sulla stessa frequenza: mandarla di nuovo e' rumore per tutti.
    const QDateTime now = QDateTime::currentDateTimeUtc();
    const EnrichedSpot* latest = nullptr;
    const QList<EnrichedSpot> all = m_model.all();
    for (const EnrichedSpot& e : all) {
        if (e.spot.dxCall.compare(c, Qt::CaseInsensitive) != 0 || qAbs(e.spot.freqKhz - f) > 1.0 || !e.spot.time.isValid()
            || e.spot.time.secsTo(now) > 15 * 60)
            continue;
        if (!latest || e.spot.time > latest->spot.time)
            latest = &e;
    }
    if (latest) {
        const QString who = latest->spot.spotter.isEmpty() ? tr("someone") : latest->spot.spotter;
        out.insert(QStringLiteral("duplicate"),
                   tr("%1 was already spotted %2 min ago on %3 kHz by %4")
                       .arg(c).arg(qMax<qint64>(0, latest->spot.time.secsTo(now) / 60))
                       .arg(QString::number(latest->spot.freqKhz, 'f', 1), who));
    }
    out.insert(QStringLiteral("ok"), true);
    return out;
}

QString ClusterController::postSpot(const QString& call, const QString& freqKhz, const QString& comment,
                                    const QString& sourceId)
{
    const QVariantMap draft = checkSpot(call, freqKhz, comment);
    if (!draft.value(QStringLiteral("ok")).toBool())
        return draft.value(QStringLiteral("error")).toString();
    const QString c = draft.value(QStringLiteral("call")).toString();
    const QString f = draft.value(QStringLiteral("freqKhz")).toString();
    const QString error = sendCommand(sourceId, QStringLiteral("DX %1 %2 %3")
                                                    .arg(f, c, draft.value(QStringLiteral("comment")).toString())
                                                    .trimmed());
    if (!error.isEmpty())
        return error;
    // Il nodo rimanda lo spot: lo si vede in lista. Qui resta scritto cosa e' partito.
    if (m_ctx.activity)
        m_ctx.activity(QStringLiteral("CLUSTER"), tr("Spot sent: %1 on %2 kHz").arg(c, f), QStringLiteral("success"));
    return {};
}

// ── Spot ──────────────────────────────────────────────────────────────────────

void ClusterController::rebuildIndex()
{
    decolog::StartupSpan trace("ClusterController::rebuildIndex");
    if (!m_ctx.db || !m_ctx.db->isOpen())
        return;
    bool lotw = true, card = true, eqsl = false;
    if (m_ctx.confirmations)
        m_ctx.confirmations(lotw, card, eqsl);
    // Rileggere tutto il log per sapere chi e' gia' stato lavorato costa, e si
    // rifa' a ogni QSO nuovo: se un giorno costasse troppo, lo si scopre da
    // qui invece che dall'operatore che vede la finestra ferma.
    QElapsedTimer clock;
    clock.start();
    m_index.rebuild(*m_ctx.db, lotw, card, eqsl);
    emit indexRebuilt();
    if (clock.elapsed() >= 400 && m_ctx.activity) {
        m_ctx.activity(QStringLiteral("APP"),
                       tr("rebuilding the worked list: %1 s")
                           .arg(QString::number(clock.elapsed() / 1000.0, 'f', 1)),
                       QStringLiteral("warning"));
    }
}

void ClusterController::injectLine(const QString& line)
{
    if (!m_started) {
        rebuildIndex();
        loadLotwUsers();
        m_started = true;
    }
    std::optional<Spot> spot = line.startsWith(QLatin1Char('{')) ? spots::parseHamAlertJson(line.toUtf8())
                                                                  : spots::parseDxLine(line);
    if (spot) {
        spot->time = QDateTime::currentDateTimeUtc().addSecs(-60);
        if (spot->sourceName.isEmpty())
            spot->sourceName = QStringLiteral("demo");
        onSpot(*spot);
    }
}

void ClusterController::logChanged()
{
    m_indexDebounce.start();
}

int ClusterController::statusOf(const EnrichedSpot& e) const
{
    int st = m_index.status(e.spot, e.dxcc, e.cqZone);
    if (m_lotwUsers.isActive(e.spot.dxCall))
        st |= StatusLotwUser;
    return st;
}

ClusterController::CallClass ClusterController::classifyCall(const QString& call, const QString& band,
                                                              const QString& mode) const
{
    Spot spot;
    spot.dxCall = call.trimmed().toUpper();
    spot.band = band;
    spot.mode = mode;
    const EnrichedSpot e = enrich(spot);
    CallClass out;
    out.status = e.status;
    out.entity = e.entity;
    out.dxcc = e.dxcc;
    out.continent = e.continent;
    out.azimuth = e.azimuth;
    out.distanceKm = e.distanceKm;
    return out;
}

QString ClusterController::statusText(int status)
{
    return SpotModel::statusLabel(status);
}

EnrichedSpot ClusterController::enrich(const Spot& spot) const
{
    EnrichedSpot e;
    e.spot = spot;
    std::optional<maidenhead::LatLon> position;
    if (m_ctx.countries) {
        if (const auto entity = m_ctx.countries->lookup(spot.dxCall)) {
            e.dxcc = entity->dxcc;
            e.entity = entity->name;
            e.continent = entity->continent;
            e.cqZone = entity->cqZone;
            position = maidenhead::LatLon{entity->lat, entity->lon};
        }
        if (const auto spotter = m_ctx.countries->lookup(spotterCall(spot.spotter)))
            e.spotterContinent = spotter->continent;
    }
    if (const auto grid = maidenhead::toLatLon(spot.dxGrid))
        position = grid;
    if (position) {
        e.lat = position->lat;
        e.lon = position->lon;
        e.hasPosition = true;
    }
    const auto me = maidenhead::toLatLon(m_ctx.stationGrid ? m_ctx.stationGrid() : QString());
    if (position && me) {
        e.distanceKm = maidenhead::distanceKm(*me, *position);
        e.azimuth = qRound(maidenhead::azimuthDeg(*me, *position));
    }
    e.status = statusOf(e);
    return e;
}

void ClusterController::onSpot(const Spot& spot)
{
    static const bool trace = qEnvironmentVariableIntValue("DECODXLOG_TRACE_SPOTS") != 0;
    static qint64 t[6] = {0, 0, 0, 0, 0, 0};
    static int n = 0;
    QElapsedTimer clock;
    clock.start();
    bool isNew = false;
    const EnrichedSpot enriched = enrich(spot);
    t[0] += clock.nsecsElapsed(); clock.restart();
    const EnrichedSpot& stored = m_model.add(enriched, &isNew);
    const EnrichedSpot e = stored;   // copia: le regole possono toccare il modello
    t[1] += clock.nsecsElapsed(); clock.restart();
    if (m_ctx.spotSeen)
        m_ctx.spotSeen(e);
    if (m_model.filter().matches(e,QDateTime::currentDateTimeUtc()))
        emit filteredSpotObserved(e);
    t[2] += clock.nsecsElapsed(); clock.restart();
    ++m_spotRevision;
    emit spotsUpdated();
    t[3] += clock.nsecsElapsed(); clock.restart();
    checkRules(e, isNew);
    t[4] += clock.nsecsElapsed();
    if (trace && ++n % 200 == 0) {
        qWarning("SPOTS %d: enrich %.2f ms, model %.2f ms, seen %.2f ms, updated %.2f ms, rules %.2f ms (media per spot)", n,
                 t[0] / 200e6, t[1] / 200e6, t[2] / 200e6, t[3] / 200e6, t[4] / 200e6);
        for (qint64& x : t)
            x = 0;
    }
}

void ClusterController::checkRules(const EnrichedSpot& e, bool isNew)
{
    const QDateTime now = QDateTime::currentDateTimeUtc();
    bool alerted = false;
    bool speak = false;
    bool toDecodium = false;
    bool popup = false;
    bool sound = false;
    QStringList names;
    for (const AlertRule& r : m_rules) {
        if (!r.enabled || !r.filter.matches(e, now))
            continue;
        alerted = true;
        speak = speak || r.voice;
        popup = popup || r.popup;
        sound = sound || r.sound;
        toDecodium = toDecodium || r.decodium;
        names << r.name;
    }

    // A Decodium va quello che l'operatore sta guardando, piu' gli avvisi.
    if (m_sendToDecodium && (toDecodium || m_filter.matches(e, now)))
        sendSpotToDecodium(e, alerted);

    if (!alerted)
        return;
    // Lo stesso DX sulla stessa banda e modo si annuncia una volta ogni tanto, non a
    // ogni skimmer che lo sente.
    const QString key = e.key();
    const QDateTime last = m_announced.value(key);
    if (last.isValid() && last.secsTo(now) < m_voiceCooldown * 60)
        return;
    m_announced.insert(key, now);
    Q_UNUSED(isNew);

    ++m_alertCount;
    const QString title = SpotModel::statusLabel(e.status).isEmpty() ? names.first() : SpotModel::statusLabel(e.status);
    const QString text = QStringLiteral("%1 %2 %3 %4 · %5%6")
                             .arg(e.spot.dxCall, QString::number(e.spot.freqKhz, 'f', 1), e.spot.mode,
                                  e.entity.isEmpty() ? QStringLiteral("?") : e.entity, names.join(QStringLiteral(", ")),
                                  e.spot.potaRef.isEmpty() ? QString() : QStringLiteral(" · POTA ") + e.spot.potaRef);
    static const bool trace = qEnvironmentVariableIntValue("DECODXLOG_TRACE_SPOTS") != 0;
    QElapsedTimer clock;
    clock.start();
    if (m_logSpotAlerts && m_ctx.activity && m_model.filter().matches(e, now))
        m_ctx.activity(QStringLiteral("CLUSTER"), QStringLiteral("%1: %2").arg(title, text), QStringLiteral("highlight"));
    const qint64 tActivity = clock.nsecsElapsed();
    emit alertRaised(title, text);
    const qint64 tRaised = clock.nsecsElapsed();
    if (trace && m_alertCount % 50 == 0)
        qWarning("ALERT %d: activity %.2f ms, alertRaised %.2f ms", m_alertCount, tActivity / 1e6, (tRaised - tActivity) / 1e6);
    sound = sound && !testAudioSilent();
    if ((popup || sound) && !m_muted) {
        if (sound) {
            if (m_alertSound.source().isEmpty()) {
                m_alertSound.setSource(QUrl(QStringLiteral("qrc:/decolog/sounds/alert.wav")));
                m_alertSound.setVolume(0.8f);
            }
            m_alertSound.play();
        }
        emit alertNotify(title, text, e.key(), popup, sound);
    }
    if (speak && m_voiceEnabled && !m_muted) {
        clock.restart();
        this->speak(e);
        if (trace && m_alertCount % 50 == 0)
            qWarning("ALERT voice %.2f ms", clock.nsecsElapsed() / 1e6);
    }
}

QString ClusterController::announcement(const EnrichedSpot& e) const
{
    const bool it = m_voiceLanguage == QLatin1String("it");
    QString status;
    if (e.status & StatusNewDxcc)      status = it ? QStringLiteral("Nuovo DXCC") : QStringLiteral("New DXCC");
    else if (e.status & StatusNewBand) status = it ? QStringLiteral("Nuova banda") : QStringLiteral("New band");
    else if (e.status & StatusNewMode) status = it ? QStringLiteral("Nuovo modo") : QStringLiteral("New mode");
    else if (e.status & StatusNewSlot) status = it ? QStringLiteral("Nuovo slot") : QStringLiteral("New slot");
    else                               status = QStringLiteral("Spot");

    QString band = e.spot.band;
    if (band.endsWith(QLatin1String("cm")))
        band = band.chopped(2) + (it ? QStringLiteral(" centimetri") : QStringLiteral(" centimeters"));
    else if (band.endsWith(QLatin1Char('m')))
        band = band.chopped(1) + (it ? QStringLiteral(" metri") : QStringLiteral(" meters"));

    QString mode = e.spot.mode;
    if (mode.startsWith(QLatin1String("FT")) || mode == QLatin1String("SSB") || mode == QLatin1String("CW"))
        mode = VoiceAnnouncer::spell(mode, false);

    QStringList parts{status};
    if (!e.entity.isEmpty())
        parts << e.entity;
    parts << VoiceAnnouncer::spell(e.spot.dxCall, m_voicePhonetic);
    if (!band.isEmpty())
        parts << band;
    if (!mode.isEmpty())
        parts << mode;
    if (!e.spot.potaRef.isEmpty())
        parts << (it ? QStringLiteral("attivazione POTA") : QStringLiteral("POTA activation"));
    else if (!e.spot.sotaRef.isEmpty())
        parts << (it ? QStringLiteral("attivazione SOTA") : QStringLiteral("SOTA activation"));
    return parts.join(QStringLiteral(". ")) + QLatin1Char('.');
}

void ClusterController::sendSpotToDecodium(const EnrichedSpot& e, bool alert)
{
    if (!m_ctx.decoLink || m_ctx.decoLink->clientCount() == 0)
        return;
    const auto tuning = spots::tuningFor(e.spot.freqKhz, e.spot.mode);
    m_ctx.decoLink->broadcast(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("spot")},
        {QStringLiteral("call"), e.spot.dxCall},
        {QStringLiteral("freqKhz"), e.spot.freqKhz},
        {QStringLiteral("dialKhz"), tuning.dialKhz},
        {QStringLiteral("audioHz"), tuning.audioHz},
        {QStringLiteral("band"), e.spot.band},
        {QStringLiteral("mode"), e.spot.mode},
        {QStringLiteral("spotter"), e.spot.spotter},
        {QStringLiteral("comment"), e.spot.comment},
        {QStringLiteral("time"), e.spot.time.toString(Qt::ISODate)},
        {QStringLiteral("source"), e.spot.source},
        {QStringLiteral("entity"), e.entity},
        {QStringLiteral("dxcc"), e.dxcc},
        {QStringLiteral("status"), SpotModel::statusLabel(e.status)},
        {QStringLiteral("statusBits"), e.status},
        {QStringLiteral("count"), e.count},
        {QStringLiteral("alert"), alert},
    });
}

void ClusterController::tune(const QString& spotKey)
{
    const EnrichedSpot* e = m_model.find(spotKey);
    if (!e)
        return;
    const QString band=bands::fromMhz(e->spot.freqKhz/1000.0);
    const int routed=m_bandRadioRoutes.value(band).toInt();
    if (routed==1 || routed==2) { tuneOnRadio(spotKey,routed); return; }
    ++m_routeRequest;
    m_lastRoute=tr("Default radio / Decodium"); emit settingsChanged();
    selectSpot(*e);

    // Per i modi digitali la frequenza dello spot non e' quella del VFO: il
    // quadrante sta sulla sotto-banda e il segnale e' un tono nell'audio. La
    // radio va sul quadrante, non sullo spot.
    const auto tuning = spots::tuningFor(e->spot.freqKhz, e->spot.mode);

    // Prima la radio: e' quella che l'operatore guarda. Va fatto anche quando
    // Decodium non c'e' — chi lavora in CW o in SSB non ha Decodium aperto, e
    // fino a ieri un doppio clic sullo spot non muoveva un VFO.
    const bool toRadio = m_ctx.tuneRadio && m_ctx.tuneRadio(tuning.dialKhz / 1000.0, e->spot.mode);

    // Il QSO si prepara comunque, anche senza radio e senza Decodium: chi
    // clicca su uno spot vuole quella stazione nel riquadro, e da li' parte il
    // callbook con nome, QTH e locatore.
    if (m_ctx.prepareQso) {
        m_ctx.prepareQso(QVariantMap{
            {QStringLiteral("call"), e->spot.dxCall},
            {QStringLiteral("mhz"), e->spot.freqKhz / 1000.0},
            {QStringLiteral("dialMhz"), tuning.dialKhz / 1000.0},
            {QStringLiteral("mode"), e->spot.mode},
            {QStringLiteral("grid"), e->spot.dxGrid},
        });
    }

    const bool toDecodium = m_ctx.decoLink && m_ctx.decoLink->clientCount() > 0;
    if (toDecodium) {
        m_ctx.decoLink->broadcast(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("tune")},
            {QStringLiteral("call"), e->spot.dxCall},
            {QStringLiteral("freqKhz"), e->spot.freqKhz},
            {QStringLiteral("dialKhz"), tuning.dialKhz},
            {QStringLiteral("audioHz"), tuning.audioHz},
            {QStringLiteral("mode"), e->spot.mode},
            {QStringLiteral("grid"), e->spot.dxGrid},
        });
    }

    if ((toRadio || toDecodium) && m_autoPointRotor) {
        const int rotor=m_bandRotorRoutes.value(bands::fromMhz(e->spot.freqKhz/1000.0)).toInt();
        if (rotor==1 || rotor==2) pointSpotRotor(spotKey,rotor);
    }

    if (!m_ctx.activity)
        return;
    const QString what = QStringLiteral("%1 %2 kHz %3")
                             .arg(e->spot.dxCall, QString::number(e->spot.freqKhz, 'f', 1), e->spot.mode);
    if (toRadio && toDecodium)
        m_ctx.activity(QStringLiteral("CLUSTER"), tr("Tune radio and Decodium: %1").arg(what), QStringLiteral("info"));
    else if (toRadio)
        m_ctx.activity(QStringLiteral("CLUSTER"), tr("Tune radio: %1").arg(what), QStringLiteral("info"));
    else if (toDecodium)
        m_ctx.activity(QStringLiteral("CLUSTER"), tr("Tune Decodium: %1").arg(what), QStringLiteral("info"));
    else
        m_ctx.activity(QStringLiteral("CLUSTER"),
                       tr("Nowhere to send %1: the radio is not connected and Decodium is not there either.")
                           .arg(e->spot.dxCall),
                       QStringLiteral("warning"));
}

void ClusterController::setBandRadioRoute(const QString& band,int radio)
{
    if (!bands::all().contains(band) || radio<0 || radio>2) return;
    if (radio==0) m_bandRadioRoutes.remove(band); else m_bandRadioRoutes.insert(band,radio);
    QSettings().setValue(QStringLiteral("cluster/bandRadioRoutes"),QJsonDocument(QJsonObject::fromVariantMap(m_bandRadioRoutes)).toJson(QJsonDocument::Compact));
    emit settingsChanged();
}

QVariantMap ClusterController::routeForSpot(const QString& spotKey) const
{
    const auto* e=m_model.find(spotKey); if (!e) return {};
    const QString band=bands::fromMhz(e->spot.freqKhz/1000.0);
    return {{QStringLiteral("band"),band},{QStringLiteral("radio"),m_bandRadioRoutes.value(band,0)},
            {QStringLiteral("rotor"),m_bandRotorRoutes.value(band,0)},{QStringLiteral("automaticRotor"),m_autoPointRotor}};
}

void ClusterController::tuneOnRadio(const QString& spotKey,int radio)
{
    if (radio!=1 && radio!=2) return;
    const EnrichedSpot* e=m_model.find(spotKey); if (!e) return;
    const auto tuning=spots::tuningFor(e->spot.freqKhz,e->spot.mode);
    requestRadioRoute(radio, tuning.dialKhz / 1000.0, e->spot.mode, spotKey);
}

void ClusterController::requestRadioRoute(int radio, double mhz, const QString& mode, const QString& spotKey)
{
    const quint64 request = ++m_routeRequest;
    m_lastRoute = tr("Radio %1 · checking TX state").arg(radio);
    emit settingsChanged();
    auto finish = [this, request, radio, spotKey](const QString& failure) {
        if (request != m_routeRequest)
            return;
        const bool sent = failure.isEmpty();
        m_lastRoute = sent ? tr("Radio %1 · command sent").arg(radio)
                           : tr("Radio %1 · command not sent").arg(radio) + QStringLiteral(" · ") + failure;
        emit settingsChanged();
        if (m_ctx.activity)
            m_ctx.activity(QStringLiteral("CLUSTER"), m_lastRoute, sent ? QStringLiteral("info") : QStringLiteral("warning"));
        if (sent && m_autoPointRotor && !spotKey.isEmpty()) {
            const int rotor = routeForSpot(spotKey).value(QStringLiteral("rotor")).toInt();
            if (rotor)
                pointSpotRotor(spotKey, rotor);
        }
    };
    if (m_ctx.tuneRadioDirect)
        m_ctx.tuneRadioDirect(radio, mhz, mode, std::move(finish));
    else
        finish(tr("Radio unavailable"));
}

void ClusterController::setBandRotorRoute(const QString& band,int rotor)
{
    if (!bands::all().contains(band) || rotor<0 || rotor>2) return;
    if (rotor==0) m_bandRotorRoutes.remove(band); else m_bandRotorRoutes.insert(band,rotor);
    QSettings().setValue(QStringLiteral("cluster/bandRotorRoutes"),QJsonDocument(QJsonObject::fromVariantMap(m_bandRotorRoutes)).toJson(QJsonDocument::Compact));
    emit settingsChanged();
}
void ClusterController::setRouteBandChanges(bool enabled)
{
    if (m_routeBandChanges==enabled) return;
    m_routeBandChanges=enabled; QSettings().setValue(QStringLiteral("cluster/routeBandChanges"),enabled); emit settingsChanged();
}
int ClusterController::routeBandChange(double mhz,const QString& mode)
{
    if (!m_routeBandChanges || mhz<=0) return -1;
    const int radio=m_bandRadioRoutes.value(bands::fromMhz(mhz),0).toInt();
    if (radio!=1 && radio!=2) return -1;
    requestRadioRoute(radio, mhz, mode);
    return 1;
}
void ClusterController::setAutoPointRotor(bool enabled)
{
    if (m_autoPointRotor==enabled) return;
    m_autoPointRotor=enabled; QSettings().setValue(QStringLiteral("cluster/autoPointRotor"),enabled); emit settingsChanged();
}
void ClusterController::pointSpotRotor(const QString& spotKey,int rotor)
{
    if (rotor!=1 && rotor!=2) return;
    const EnrichedSpot* e=m_model.find(spotKey); if (!e) return;
    const bool sent=e->hasPosition && e->azimuth>=0 && m_ctx.pointRotorDirect && m_ctx.pointRotorDirect(rotor,e->azimuth,bands::fromMhz(e->spot.freqKhz/1000.0),e->spot.dxCall);
    m_lastRotorRoute=sent ? tr("Rotor %1 · command sent").arg(rotor) : tr("Rotor %1 unavailable or bearing unknown").arg(rotor);
    emit settingsChanged();
    if (m_ctx.activity) m_ctx.activity(QStringLiteral("CLUSTER"),m_lastRotorRoute,sent ? QStringLiteral("info") : QStringLiteral("warning"));
}

void ClusterController::selectSpot(const EnrichedSpot& e)
{
    const QString band = bands::fromMhz(e.spot.freqKhz / 1000.0);
    // Install the spot context before entry panels echo this callsign into a lookup.
    emit spotAimed(e.spot.dxCall, e.hasPosition, e.lat, e.lon, e.azimuth, band);
    if (m_ctx.lookup)
        m_ctx.lookup(e.spot.dxCall, band);
    emit spotPicked(e.spot.dxCall, e.spot.band, e.spot.mode, e.spot.freqKhz);
}

void ClusterController::lookupSpot(const QString& spotKey)
{
    decolog::StartupSpan trace("ClusterController::lookupSpot");
    const EnrichedSpot* e = m_model.find(spotKey);
    if (!e)
        return;
    selectSpot(*e);
}

QVariantList ClusterController::mapSpots() const
{
    QVariantList out;
    for (const EnrichedSpot& e : m_model.visible()) {
        if (!e.hasPosition)
            continue;
        out << QVariantMap{
            {QStringLiteral("key"), e.key()},
            {QStringLiteral("call"), e.spot.dxCall},
            {QStringLiteral("lat"), e.lat},
            {QStringLiteral("lon"), e.lon},
            {QStringLiteral("band"), e.spot.band},
            {QStringLiteral("mode"), e.spot.mode},
            {QStringLiteral("freq"), e.spot.freqKhz},
            {QStringLiteral("status"), e.status},
            {QStringLiteral("statusLabel"), SpotModel::statusLabel(e.status)},
            {QStringLiteral("entity"), e.entity},
            // Quello che serve alla mappa del rotore: rotta, distanza, eta'.
            {QStringLiteral("grid"), e.spot.dxGrid},
            {QStringLiteral("az"), e.azimuth},
            {QStringLiteral("km"), e.distanceKm < 0 ? 0 : qRound(e.distanceKm)},
            {QStringLiteral("snr"), e.spot.hasSnr ? QVariant(e.spot.snr) : QVariant()},
            {QStringLiteral("age"), e.spot.time.isValid()
                                        ? e.spot.time.secsTo(QDateTime::currentDateTimeUtc()) : 0},
            {QStringLiteral("spotter"), e.spot.spotter},
        };
    }
    return out;
}

QVariantList ClusterController::assistantRecommendations() const
{
    return rankVisibleSpots(m_model.visible(),QDateTime::currentDateTimeUtc());
}

QVariantList ClusterController::campaignRecommendations(const core::dxcampaign::Campaign& campaign, int maxAgeMinutes) const
{
    const QDateTime now=QDateTime::currentDateTimeUtc();
    return rankVisibleSpots(core::dxcampaign::freshSpots(campaign,m_model.visible(),now,maxAgeMinutes),now);
}

QVariantList ClusterController::rankVisibleSpots(const QList<EnrichedSpot>& visible, const QDateTime& now) const
{
    QList<core::dxassistant::Candidate> candidates;
    for (const EnrichedSpot& e : visible) {
        core::dxassistant::Candidate c;
        c.call = e.spot.dxCall;
        c.band = e.spot.band;
        c.mode = e.spot.mode;
        c.spottedAt = e.spot.time;
        c.status = e.status;
        c.worked = (e.status & core::StatusWorkedBand) != 0;
        c.confirmed = (e.status & core::StatusUnconfirmed) == 0;
        c.observed = true;
        c.source = e.spot.source;
        c.spotKey = e.key();
        c.frequencyKhz = e.spot.freqKhz;
        c.hasHistory = m_index.qsoCount() > 0;
        if (m_ctx.propagationForecast) {
            const QVariantMap forecast = m_ctx.propagationForecast(e.spot.dxGrid, e.spot.band,
                                                                     e.spot.mode);
            c.hasPropagation = forecast.value(QStringLiteral("available")).toBool();
            c.propagationQuality = forecast.value(QStringLiteral("quality"), -1).toInt();
            c.propagationEngine = forecast.value(QStringLiteral("engine")).toString();
        }
        candidates.append(c);
    }
    QVariantList out;
    for (const auto& r : core::dxassistant::rank(candidates, m_assistantPreferences, now)) {
        out << QVariantMap{
            {QStringLiteral("call"), r.candidate.call},
            {QStringLiteral("band"), r.candidate.band},
            {QStringLiteral("mode"), r.candidate.mode},
            {QStringLiteral("source"), r.candidate.source},
            {QStringLiteral("spotKey"), r.candidate.spotKey},
            {QStringLiteral("frequencyKhz"), r.candidate.frequencyKhz},
            {QStringLiteral("spottedAt"), r.candidate.spottedAt.toUTC().toString(Qt::ISODateWithMs)},
            {QStringLiteral("score"), r.score},
            {QStringLiteral("reasons"), r.reasons},
            {QStringLiteral("limitations"), r.limitations},
            {QStringLiteral("evidence"), r.evidence},
            {QStringLiteral("propagationEngine"), r.candidate.propagationEngine},
        };
    }
    return out;
}

QVariantMap ClusterController::assistantPreferences() const
{
    return {
        {QStringLiteral("newEntityWeight"), m_assistantPreferences.newEntityWeight},
        {QStringLiteral("newBandWeight"), m_assistantPreferences.newBandWeight},
        {QStringLiteral("newModeWeight"), m_assistantPreferences.newModeWeight},
        {QStringLiteral("newReferenceWeight"), m_assistantPreferences.newReferenceWeight},
        {QStringLiteral("propagationWeight"), m_assistantPreferences.propagationWeight},
        {QStringLiteral("freshnessMinutes"), m_assistantPreferences.freshnessMinutes},
        {QStringLiteral("rejectStale"), m_assistantPreferences.rejectStale},
        {QStringLiteral("stalePenalty"), m_assistantPreferences.stalePenalty},
        {QStringLiteral("awardAccount"), m_assistantPreferences.awardAccount},
        {QStringLiteral("prioritizeWorkedUnconfirmed"), m_assistantPreferences.prioritizeWorkedUnconfirmed},
        {QStringLiteral("requireFeasible"), m_assistantPreferences.requireFeasible},
        {QStringLiteral("availableBands"), m_assistantPreferences.availableBands},
        {QStringLiteral("availableModes"), m_assistantPreferences.availableModes},
        {QStringLiteral("availableRadios"), m_assistantPreferences.availableRadios},
        {QStringLiteral("availableAntennas"), m_assistantPreferences.availableAntennas},
    };
}

void ClusterController::setAssistantPreferences(const QVariantMap& preferences)
{
    auto bounded = [&](const char* key, int fallback, int low, int high) {
        return qBound(low, preferences.value(QString::fromLatin1(key), fallback).toInt(), high);
    };
    m_assistantPreferences.newEntityWeight = bounded("newEntityWeight", 40, 0, 100);
    m_assistantPreferences.newBandWeight = bounded("newBandWeight", 25, 0, 100);
    m_assistantPreferences.newModeWeight = bounded("newModeWeight", 15, 0, 100);
    m_assistantPreferences.newReferenceWeight = bounded("newReferenceWeight", 20, 0, 100);
    m_assistantPreferences.propagationWeight = bounded("propagationWeight", 20, 0, 100);
    m_assistantPreferences.freshnessMinutes = bounded("freshnessMinutes", 30, 1, 240);
    m_assistantPreferences.rejectStale = preferences.value(QStringLiteral("rejectStale"), false).toBool();
    m_assistantPreferences.stalePenalty = std::clamp(preferences.value(QStringLiteral("stalePenalty"), 0.5).toDouble(), 0.0, 1.0);
    m_assistantPreferences.awardAccount = preferences.value(QStringLiteral("awardAccount")).toString().trimmed();
    m_assistantPreferences.prioritizeWorkedUnconfirmed = preferences.value(QStringLiteral("prioritizeWorkedUnconfirmed"), true).toBool();
    m_assistantPreferences.requireFeasible = preferences.value(QStringLiteral("requireFeasible"), false).toBool();
    m_assistantPreferences.availableBands = preferences.value(QStringLiteral("availableBands")).toStringList();
    m_assistantPreferences.availableModes = preferences.value(QStringLiteral("availableModes")).toStringList();
    m_assistantPreferences.availableRadios = preferences.value(QStringLiteral("availableRadios")).toStringList();
    m_assistantPreferences.availableAntennas = preferences.value(QStringLiteral("availableAntennas")).toStringList();
    QSettings().setValue(QStringLiteral("cluster/assistantPreferences"),
                         QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(assistantPreferences()))
                                               .toJson(QJsonDocument::Compact)));
    emit settingsChanged();
}

void ClusterController::clearSpots()
{
    m_model.clear();
    ++m_spotRevision;
    emit spotsUpdated();
}

QString ClusterController::bandOf(double khz) const
{
    return core::bands::fromMhz(khz / 1000.0);
}

QVariantMap ClusterController::bandMap(const QString& band, bool useFilter) const
{
    double low = 0.0;
    double high = 0.0;
    QVariantMap out;
    out.insert(QStringLiteral("band"), band);
    if (!core::bands::edges(band, &low, &high))
        return out;
    out.insert(QStringLiteral("lowKhz"), low * 1000.0);
    out.insert(QStringLiteral("highKhz"), high * 1000.0);

    const QDateTime now = QDateTime::currentDateTimeUtc();
    SpotFilter filter = m_filter;
    filter.bands.clear();
    QVariantList list;
    for (const EnrichedSpot& e : m_model.all()) {
        if (e.spot.band != band)
            continue;
        if (useFilter ? !filter.matches(e, now)
                      : (e.spot.time.isValid() && e.spot.time.secsTo(now) > qMax(10, m_filter.maxAgeMinutes) * 60))
            continue;
        list << QVariantMap{
            {QStringLiteral("key"), e.key()},
            {QStringLiteral("call"), e.spot.dxCall},
            {QStringLiteral("freqKhz"), e.spot.freqKhz},
            {QStringLiteral("mode"), e.spot.mode},
            {QStringLiteral("status"), e.status},
            {QStringLiteral("statusLabel"), SpotModel::statusLabel(e.status)},
            {QStringLiteral("ageMinutes"), e.spot.time.isValid() ? int(e.spot.time.secsTo(now) / 60) : 0},
            {QStringLiteral("count"), e.count},
            {QStringLiteral("entity"), e.entity},
            {QStringLiteral("comment"), e.spot.comment},
        };
    }
    out.insert(QStringLiteral("spots"), list);
    return out;
}

void ClusterController::addConsole(const QString& source, const QString& line)
{
    m_console << QStringLiteral("%1 %2 │ %3").arg(QDateTime::currentDateTimeUtc().toString(QStringLiteral("HH:mm:ss")),
                                                  source, line);
    while (m_console.size() > kMaxConsole)
        m_console.removeFirst();
    emit consoleChanged();
}

void ClusterController::clearConsole()
{
    m_console.clear();
    emit consoleChanged();
}

// ── Filtri ────────────────────────────────────────────────────────────────────

void ClusterController::applyFilterToModel()
{
    SpotFilter f = m_filter;
    if (m_followBand && m_ctx.decodiumBand) {
        const QString band = m_ctx.decodiumBand();
        if (!band.isEmpty())
            f.bands = {band};
    }
    m_model.setFilter(f);
}

void ClusterController::setFilter(const QVariantMap& map)
{
    m_filter = SpotFilter::fromMap(map);
    QSettings().setValue(QStringLiteral("cluster/filter"),
                         QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(m_filter.toMap())).toJson(QJsonDocument::Compact)));
    applyFilterToModel();
    emit filterChanged();
}

void ClusterController::setFollowDecodiumBand(bool on)
{
    if (on == m_followBand)
        return;
    m_followBand = on;
    QSettings().setValue(QStringLiteral("cluster/followDecodiumBand"), on);
    applyFilterToModel();
    emit filterChanged();
}

void ClusterController::decodiumBandChanged()
{
    if (m_followBand)
        applyFilterToModel();
}

QVariantList ClusterController::statusNames() const
{
    return {
        QVariantMap{{QStringLiteral("bit"), int(StatusNewDxcc)}, {QStringLiteral("label"), QStringLiteral("NEW DXCC")}},
        QVariantMap{{QStringLiteral("bit"), int(StatusNewBand)}, {QStringLiteral("label"), QStringLiteral("NEW BAND")}},
        QVariantMap{{QStringLiteral("bit"), int(StatusNewMode)}, {QStringLiteral("label"), QStringLiteral("NEW MODE")}},
        QVariantMap{{QStringLiteral("bit"), int(StatusNewSlot)}, {QStringLiteral("label"), QStringLiteral("NEW SLOT")}},
        QVariantMap{{QStringLiteral("bit"), int(StatusNewCall)}, {QStringLiteral("label"), QStringLiteral("NEW CALL")}},
        QVariantMap{{QStringLiteral("bit"), int(StatusUnconfirmed)}, {QStringLiteral("label"), QStringLiteral("UNCONFIRMED")}},
        QVariantMap{{QStringLiteral("bit"), int(StatusLotwUser)}, {QStringLiteral("label"), QStringLiteral("LoTW")}},
        QVariantMap{{QStringLiteral("bit"), int(StatusNewZone)}, {QStringLiteral("label"), QStringLiteral("NEW ZONE")}},
        QVariantMap{{QStringLiteral("bit"), int(StatusNewIota)}, {QStringLiteral("label"), QStringLiteral("NEW IOTA")}},
        QVariantMap{{QStringLiteral("bit"), int(StatusIotaUnconfirmed)}, {QStringLiteral("label"), QStringLiteral("IOTA UNCONF.")}},
        QVariantMap{{QStringLiteral("bit"), int(StatusNewReference)}, {QStringLiteral("label"), QStringLiteral("NEW REF")}},
    };
}

void ClusterController::saveFilter(const QString& name)
{
    const QString n = name.trimmed();
    if (n.isEmpty())
        return;
    QVariantMap f = m_filter.toMap();
    f.insert(QStringLiteral("followDecodiumBand"), m_followBand);
    m_savedFilters.insert(n, f);
    QSettings().setValue(QStringLiteral("cluster/savedFilters"),
                         QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(m_savedFilters)).toJson(QJsonDocument::Compact)));
    emit filterChanged();
}

void ClusterController::applySavedFilter(const QString& name)
{
    if (!m_savedFilters.contains(name))
        return;
    const QVariantMap f = m_savedFilters.value(name).toMap();
    m_followBand = f.value(QStringLiteral("followDecodiumBand"), false).toBool();
    setFilter(f);
}

void ClusterController::deleteSavedFilter(const QString& name)
{
    if (m_savedFilters.remove(name) == 0)
        return;
    QSettings().setValue(QStringLiteral("cluster/savedFilters"),
                         QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(m_savedFilters)).toJson(QJsonDocument::Compact)));
    emit filterChanged();
}

QVariantList ClusterController::alertRules() const
{
    QVariantList out;
    for (const AlertRule& r : m_rules)
        out << r.toMap();
    return out;
}

QString ClusterController::saveAlertRule(const QVariantMap& map)
{
    AlertRule rule = AlertRule::fromMap(map);
    if (rule.name.isEmpty())
        rule.name = tr("Alert");
    bool replaced = false;
    for (AlertRule& r : m_rules) {
        if (r.id == rule.id) {
            r = rule;
            replaced = true;
        }
    }
    if (!replaced)
        m_rules << rule;
    saveRules();
    emit rulesChanged();
    return rule.id;
}

void ClusterController::removeAlertRule(const QString& id)
{
    const auto before = m_rules.size();
    m_rules.removeIf([&id](const AlertRule& r) { return r.id == id; });
    if (m_rules.size() == before)
        return;
    saveRules();
    emit rulesChanged();
}

// ── Voce ──────────────────────────────────────────────────────────────────────

void ClusterController::setSendToDecodium(bool on)
{
    if (on == m_sendToDecodium) return;
    m_sendToDecodium = on;
    QSettings().setValue(QStringLiteral("cluster/sendToDecodium"), on);
    emit settingsChanged();
}

void ClusterController::setLogSpotAlerts(bool on)
{
    if (on == m_logSpotAlerts) return;
    m_logSpotAlerts = on;
    QSettings().setValue(QStringLiteral("cluster/logSpotAlerts"), on);
    emit settingsChanged();
}

void ClusterController::setVoiceEnabled(bool on)
{
    if (on == m_voiceEnabled) return;
    m_voiceEnabled = on;
    if (!on)
        m_voice.stop();
    QSettings().setValue(QStringLiteral("cluster/voice/enabled"), on);
    emit settingsChanged();
}

void ClusterController::setVoiceName(const QString& name)
{
    if (name == m_voiceName) return;
    m_voiceName = name;
    m_voice.setVoice(name);
    QSettings().setValue(QStringLiteral("cluster/voice/name"), name);
    emit settingsChanged();
}

void ClusterController::setVoiceRate(int rate)
{
    if (rate == m_voiceRate) return;
    m_voiceRate = qBound(-10, rate, 10);
    m_voice.setRate(m_voiceRate);
    QSettings().setValue(QStringLiteral("cluster/voice/rate"), m_voiceRate);
    emit settingsChanged();
}

void ClusterController::setVoiceVolume(int volume)
{
    if (volume == m_voiceVolume) return;
    m_voiceVolume = qBound(0, volume, 100);
    m_voice.setVolume(m_voiceVolume);
    QSettings().setValue(QStringLiteral("cluster/voice/volume"), m_voiceVolume);
    emit settingsChanged();
}

void ClusterController::setVoicePhonetic(bool on)
{
    if (on == m_voicePhonetic) return;
    m_voicePhonetic = on;
    QSettings().setValue(QStringLiteral("cluster/voice/phonetic"), on);
    emit settingsChanged();
}

void ClusterController::setVoiceLanguage(const QString& language)
{
    if (language == m_voiceLanguage) return;
    m_voiceLanguage = language;
    QSettings().setValue(QStringLiteral("cluster/voice/language"), language);
    emit settingsChanged();
}

void ClusterController::setVoiceCooldownMinutes(int minutes)
{
    if (minutes == m_voiceCooldown) return;
    m_voiceCooldown = qBound(1, minutes, 240);
    QSettings().setValue(QStringLiteral("cluster/voice/cooldownMinutes"), m_voiceCooldown);
    emit settingsChanged();
}

void ClusterController::setMuted(bool muted)
{
    m_muted = muted;
    if (muted) {
        m_voice.stop();
        if (m_alertSound.isPlaying())
            m_alertSound.stop();
    }
}

void ClusterController::speak(const EnrichedSpot& e)
{
    if (m_muted || testAudioSilent())
        return;
    if (m_ctx.testVoiceOutput)
        m_ctx.testVoiceOutput(announcement(e));
    else
        m_voice.say(announcement(e));
}

void ClusterController::testVoice()
{
    EnrichedSpot e;
    e.spot.dxCall = QStringLiteral("3Y0J");
    e.spot.band = QStringLiteral("20m");
    e.spot.mode = QStringLiteral("CW");
    e.entity = QStringLiteral("Bouvet");
    e.status = StatusNewDxcc;
    speak(e);
}

// ── Utenti LoTW ───────────────────────────────────────────────────────────────

void ClusterController::loadLotwUsers()
{
    const QString path = lotwUsersPath();
    const QFileInfo info(path);
    if (info.exists()) {
        // Il file dell'ARRL ha centinaia di migliaia di righe: si legge su un
        // altro filo, cosi' l'avvio non resta fermo mezzo secondo ad aspettarlo.
        QPointer<ClusterController> self(this);
        const QDateTime modified = info.lastModified();
        m_indexPool.start([self, path, modified] {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly))
                return;
            LotwUsers users;
            users.load(file.readAll());
            QMetaObject::invokeMethod(
                self.data(),
                [self, users, modified] {
                    if (!self)
                        return;
                    self->m_lotwUsers = users;
                    self->m_lotwUsersInfo = tr("%1 LoTW users · list of %2").arg(self->m_lotwUsers.size())
                                                .arg(modified.toString(core::dates::format()));
                    emit self->lotwUsersChanged();
                    // Chi carica su LoTW si segna sugli spot che ci sono gia'.
                    self->m_model.restatus([s = self.data()](const EnrichedSpot& e) { return s->statusOf(e); });
                },
                Qt::QueuedConnection);
        });
    }
    // La lista ARRL cambia piano: una volta alla settimana basta.
    if (!info.exists() || info.lastModified().daysTo(QDateTime::currentDateTime()) >= 7)
        QTimer::singleShot(20'000, this, &ClusterController::refreshLotwUsers);
}

void ClusterController::refreshLotwUsers()
{
    if (!m_net)
        m_net = new QNetworkAccessManager(this);
    QNetworkRequest request(QUrl(QStringLiteral("https://lotw.arrl.org/lotw-user-activity.csv")));
    network::useHttp11(request);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("DecoDXLog/%1").arg(QCoreApplication::applicationVersion()));
    request.setTransferTimeout(120'000);
    m_lotwUsersInfo = tr("downloading the LoTW user list…");
    emit lotwUsersChanged();
    QNetworkReply* reply = m_net->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            m_lotwUsersInfo = tr("LoTW user list: %1").arg(network::safeErrorString(reply));
            emit lotwUsersChanged();
            return;
        }
        const QByteArray data = reply->readAll();
        LotwUsers fresh;
        if (fresh.load(data) < 1000) {
            m_lotwUsersInfo = tr("LoTW user list: unexpected content");
            emit lotwUsersChanged();
            return;
        }
        QDir().mkpath(QFileInfo(lotwUsersPath()).absolutePath());
        QFile out(lotwUsersPath());
        if (out.open(QIODevice::WriteOnly | QIODevice::Truncate))
            out.write(data);
        m_lotwUsers = fresh;
        m_lotwUsersInfo = tr("%1 LoTW users · updated today").arg(m_lotwUsers.size());
        emit lotwUsersChanged();
        m_model.restatus([this](const EnrichedSpot& e) { return statusOf(e); });
    });
}

} // namespace decolog::app
