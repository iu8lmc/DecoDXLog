#include "core/RotorLink.h"
#include "core/SerialPorts.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSerialPort>
#include <QTcpSocket>
#include <QWebSocket>
#include <QUrlQuery>
#include <cmath>

namespace decolog::core {

QVariantMap RotorState::toMap() const
{
    return QVariantMap{
        {QStringLiteral("connected"), connected},
        {QStringLiteral("hasAz"), hasAz},
        {QStringLiteral("hasEl"), hasEl},
        {QStringLiteral("moving"), moving},
        {QStringLiteral("az"), az},
        {QStringLiteral("el"), el},
        {QStringLiteral("azTarget"), azTarget},
        {QStringLiteral("elTarget"), elTarget},
        {QStringLiteral("model"), model},
        {QStringLiteral("modelLabel"), modelLabel},
        {QStringLiteral("port"), port},
        {QStringLiteral("error"), error},
        {QStringLiteral("locator"), locator},
        {QStringLiteral("callsign"), callsign},
        {QStringLiteral("beamwidth"), beamwidth},
        {QStringLiteral("linkUp"), linkUp},
        {QStringLiteral("clients"), clients},
        {QStringLiteral("azMin"), azMin},
        {QStringLiteral("azMax"), azMax},
        {QStringLiteral("elMin"), elMin},
        {QStringLiteral("elMax"), elMax},
        {QStringLiteral("azLimitsKnown"), azLimitsKnown},
        {QStringLiteral("elLimitsKnown"), elLimitsKnown},
        {QStringLiteral("limitsInvalid"), limitsInvalid},
        {QStringLiteral("parkAz"), parkAz},
        {QStringLiteral("parkEl"), parkEl},
        {QStringLiteral("tolerance"), tolerance},
        {QStringLiteral("stallTimeout"), stallTimeout},
        {QStringLiteral("stopOnClientLoss"), stopOnClientLoss},
        {QStringLiteral("tokenRequired"), tokenRequired},
        {QStringLiteral("txFrames"), txFrames},
        {QStringLiteral("rxFrames"), rxFrames},
        {QStringLiteral("errorCount"), errorCount},
        {QStringLiteral("reconnects"), reconnects},
        {QStringLiteral("uptime"), uptime},
        {QStringLiteral("hasConfig"), hasConfig},
        {QStringLiteral("updated"), updated.isValid() ? updated.toString(Qt::ISODate) : QString()},
    };
}

namespace rotor {

double normalize(double degrees)
{
    double value = std::fmod(degrees, 360.0);
    if (value < 0.0)
        value += 360.0;
    return value;
}

RotorState parseState(const QJsonObject& o)
{
    RotorState s;
    s.connected = o.value(QStringLiteral("connected")).toBool();
    s.hasAz = o.value(QStringLiteral("has_az")).toBool(true);
    s.hasEl = o.value(QStringLiteral("has_el")).toBool(false);
    s.moving = o.value(QStringLiteral("moving")).toBool();
    s.az = o.value(QStringLiteral("az")).toDouble();
    s.el = o.value(QStringLiteral("el")).toDouble();
    // I bersagli sono null quando non c'e' niente in corso.
    const auto azTarget = o.value(QStringLiteral("az_target"));
    const auto elTarget = o.value(QStringLiteral("el_target"));
    s.azTarget = azTarget.isDouble() ? azTarget.toDouble() : -1.0;
    s.elTarget = elTarget.isDouble() ? elTarget.toDouble() : -1.0;
    s.model = o.value(QStringLiteral("model")).toString();
    s.modelLabel = o.value(QStringLiteral("model_label")).toString();
    s.port = o.value(QStringLiteral("port")).toString();
    s.error = o.value(QStringLiteral("error")).toString();
    s.locator = o.value(QStringLiteral("locator")).toString();
    s.callsign = o.value(QStringLiteral("callsign")).toString();
    if (o.value(QStringLiteral("beamwidth")).isDouble()) {
        s.beamwidth = o.value(QStringLiteral("beamwidth")).toDouble();
        s.beamwidthKnown = true;
    }
    s.clients = o.value(QStringLiteral("clients")).toInt();
    s.txFrames = o.value(QStringLiteral("tx_frames")).toInt();
    s.rxFrames = o.value(QStringLiteral("rx_frames")).toInt();
    s.errorCount = o.value(QStringLiteral("errors")).toInt();
    s.reconnects = o.value(QStringLiteral("reconnects")).toInt();
    s.uptime = o.value(QStringLiteral("uptime")).toDouble();
    s.updated = QDateTime::currentDateTimeUtc();
    return s;
}

bool parsePosition(const QString& reply, double* az, double* el, bool* hasEl)
{
    if (hasEl) *hasEl = false;
    // rotctld risponde con due righe di numeri, o con "RPRT -n" se qualcosa non va.
    if (reply.contains(QLatin1String("RPRT")))
        return false;
    const QStringList lines = reply.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    if (lines.isEmpty())
        return false;
    bool ok = false;
    // La forma lunga ("Azimuth: 128.40") si accetta lo stesso.
    auto number = [&ok](const QString& line) {
        const QString text = line.contains(QLatin1Char(':')) ? line.section(QLatin1Char(':'), 1).trimmed()
                                                             : line.trimmed();
        return text.toDouble(&ok);
    };
    const double a = number(lines.first());
    if (!ok || !std::isfinite(a))
        return false;
    if (az)
        *az = a;
    if (lines.size() > 1) {
        const double e = number(lines.at(1));
        if (ok && std::isfinite(e)) {
            if (el) *el = e;
            if (hasEl) *hasEl = true;
        }
    }
    return true;
}

bool parseExtendedPosition(const QString& reply, double* az, double* el)
{
    if (!reply.endsWith(QLatin1Char('\n'))) return false;
    const QStringList lines=reply.split(QLatin1Char('\n'),Qt::SkipEmptyParts);
    if (lines.size()!=4 || lines.at(0).trimmed()!=QLatin1String("get_pos:") || lines.at(3).trimmed()!=QLatin1String("RPRT 0")) return false;
    if (!lines.at(1).startsWith(QLatin1String("Azimuth:")) || !lines.at(2).startsWith(QLatin1String("Elevation:"))) return false;
    bool azOk=false, elOk=false;
    const double a=lines.at(1).mid(8).trimmed().toDouble(&azOk), e=lines.at(2).mid(10).trimmed().toDouble(&elOk);
    if (!azOk || !elOk || !std::isfinite(a) || !std::isfinite(e)) return false;
    if (az) *az=a; if (el) *el=e;
    return true;
}

bool parseGs232Position(const QString& reply, double* az, double* el, bool* hasEl)
{
    if (hasEl)
        *hasEl = false;
    // La forma A: "+0aaa" per il solo azimut, "+0aaa+0eee" con l'elevazione.
    static const QRegularExpression formA(QStringLiteral(R"(^\s*\+(\d{4})(?:\s*\+(\d{4}))?\s*$)"));
    const auto a = formA.match(reply);
    if (a.hasMatch()) {
        if (az)
            *az = a.captured(1).toInt();
        if (a.hasCaptured(2)) {
            if (el)
                *el = a.captured(2).toInt();
            if (hasEl)
                *hasEl = true;
        }
        return true;
    }
    // GS-232A risponde di norma "AZ=123.0 EL=000.0". ARCO puo' essere
    // configurato per solo azimut: in quel caso EL non e' obbligatorio.
    static const QRegularExpression azRe(QStringLiteral(R"(AZ\s*=\s*(-?\d+(?:\.\d+)?))"),
                                         QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression elRe(QStringLiteral(R"(EL\s*=\s*(-?\d+(?:\.\d+)?))"),
                                         QRegularExpression::CaseInsensitiveOption);
    const auto azMatch = azRe.match(reply);
    if (!azMatch.hasMatch())
        return false;
    bool ok = false;
    const double value = azMatch.captured(1).toDouble(&ok);
    if (!ok)
        return false;
    if (az)
        *az = value;
    const auto elMatch = elRe.match(reply);
    if (elMatch.hasMatch()) {
        const double elevation = elMatch.captured(1).toDouble(&ok);
        if (ok && el)
            *el = elevation;
        if (ok && hasEl)
            *hasEl = true;
    }
    return true;
}

} // namespace rotor

// ── Collegamento ──────────────────────────────────────────────────────────────

RotorLink::RotorLink(QObject* parent)
    : QObject(parent)
{
    m_retry.setSingleShot(true);
    connect(&m_retry, &QTimer::timeout, this, [this] {
        if (!m_running)
            return;
        if (m_backend == Backend::DecoRotor)
            openDecoRotor();
        else if (m_backend == Backend::Rotctld)
            openRotctld();
        else if (m_backend == Backend::ArcoGs232Tcp)
            openArcoTcp();
        else
            openArcoSerial();
    });

    m_poll.setInterval(1000);
    m_rotctldPartial.setSingleShot(true);
    m_rotctldPartial.setInterval(250);
    connect(&m_rotctldPartial, &QTimer::timeout, this, &RotorLink::finishRotctldResponse);
    m_rotctldPositionExpiry.setSingleShot(true);
    m_rotctldPositionExpiry.setInterval(3500);
    connect(&m_rotctldPositionExpiry, &QTimer::timeout, this, [this] {
        if (m_backend != Backend::Rotctld || !m_state.hasEl) return;
        m_state.hasEl=false; m_state.error=tr("rotctld position has expired"); emit stateChanged();
    });
    m_rotctldFrameTimeout.setSingleShot(true);
    connect(&m_rotctldFrameTimeout,&QTimer::timeout,this,[this] {
        if (m_rotctldProtocol==RotctldProtocol::Probe) { fallbackRotctld(); return; }
        if (m_rotctldProtocol==RotctldProtocol::Extended && m_rotctldAwaiting) {
            m_state.hasEl=false; m_state.error=tr("rotctld position has expired"); emit stateChanged();
            if (m_tcp) m_tcp->abort();
        }
    });
    connect(&m_poll, &QTimer::timeout, this, [this] {
        if (m_backend == Backend::Rotctld && m_tcp && m_tcp->state() == QAbstractSocket::ConnectedState)
            pollRotctld();
        else if (m_backend == Backend::ArcoGs232Tcp && m_tcp && m_tcp->state() == QAbstractSocket::ConnectedState)
            sendArco("C2\r");
        else if (m_backend == Backend::ArcoGs232Serial && m_serial && m_serial->isOpen())
            sendArco("C2\r");
    });
}

RotorLink::~RotorLink()
{
    stop();
}

void RotorLink::start(Backend backend, const QString& host, int port, const QString& token, const QString& clientId)
{
    stop();
    m_backend = backend;
    m_host = host.trimmed().isEmpty() ? QStringLiteral("127.0.0.1") : host.trimmed();
    m_port = port > 0 ? port : (backend == Backend::DecoRotor ? 8765
                                      : backend == Backend::Rotctld ? 4532
                                      : backend == Backend::ArcoGs232Tcp ? 4001 : 9600);
    m_token = token;
    m_clientId = clientId;
    m_running = true;
    m_rotctldProtocol=RotctldProtocol::Probe;
    m_attempts = 0;
    if (backend == Backend::DecoRotor)
        openDecoRotor();
    else if (backend == Backend::Rotctld)
        openRotctld();
    else if (backend == Backend::ArcoGs232Tcp)
        openArcoTcp();
    else
        openArcoSerial();
}

void RotorLink::stop()
{
    const bool hadPendingTarget = m_pendingAz >= 0.0;
    m_pendingAz = -1.0;
    m_pendingEl = -1.0;
    m_running = false;
    m_retry.stop();
    m_poll.stop();
    m_rotctldPartial.stop();
    m_rotctldPositionExpiry.stop();
    m_rotctldFrameTimeout.stop(); m_rotctldFrame.clear(); m_rotctldAwaiting=false;
    if (m_ws) {
        m_ws->abort();
        m_ws->deleteLater();
        m_ws = nullptr;
    }
    if (m_tcp) {
        m_tcp->abort();
        m_tcp->deleteLater();
        m_tcp = nullptr;
    }
    if (m_serial) {
        m_serial->close();
        m_serial->deleteLater();
        m_serial = nullptr;
    }
    if (m_state.connected || m_state.linkUp || hadPendingTarget || !m_state.error.isEmpty()) {
        m_state = RotorState{};
        emit stateChanged();
    }
}

void RotorLink::retryLater()
{
    if (!m_running)
        return;
    // Un rotore che non risponde non e' un'emergenza: si riprova piano, fino a
    // mezzo minuto, senza riempire il registro di righe uguali.
    ++m_attempts;
    m_retry.start(qMin(30'000, 2'000 * m_attempts));
}

void RotorLink::openDecoRotor()
{
    if (m_ws) {
        m_ws->abort();
        m_ws->deleteLater();
    }
    m_ws = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);

    connect(m_ws, &QWebSocket::connected, this, [this] {
        m_attempts = 0;
        m_state.linkUp = true;
        emit note(tr("Rotor: connected to DecoRotor on %1:%2").arg(m_host).arg(m_port), QStringLiteral("success"));
        // Lo stato arriva da solo a ogni giro di polling, ma il primo si chiede.
        sendJson({{QStringLiteral("cmd"), QStringLiteral("state")}});
        // Finecorsa, riposo, lobo e memorie: quello che il quadrante disegna.
        sendJson({{QStringLiteral("cmd"), QStringLiteral("config")}});
        sendJson({{QStringLiteral("cmd"), QStringLiteral("presets")}});
        if (m_pendingAz >= 0.0) {
            const double target = m_pendingAz;
            const double elevation = m_pendingEl;
            m_pendingAz = -1.0; m_pendingEl = -1.0;
            goTo(target,elevation);
        }
    });
    connect(m_ws, &QWebSocket::textMessageReceived, this, &RotorLink::handleJson);
    connect(m_ws, &QWebSocket::disconnected, this, [this] {
        if (m_state.connected) {
            m_state = RotorState{};
            emit stateChanged();
        }
        retryLater();
    });
    connect(m_ws, &QWebSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
        if (m_attempts <= 1 && m_ws)
            emit note(tr("Rotor: %1").arg(m_ws->errorString()), QStringLiteral("warning"));
        retryLater();
    });

    QUrl url;
    url.setScheme(QStringLiteral("ws"));
    url.setHost(m_host);
    url.setPort(m_port);
    url.setPath(QStringLiteral("/"));
    QUrlQuery query;
    if (!m_token.isEmpty()) query.addQueryItem(QStringLiteral("token"),m_token);
    if (!m_clientId.isEmpty()) query.addQueryItem(QStringLiteral("client_id"),m_clientId);
    url.setQuery(query);
    m_ws->open(url);
}

void RotorLink::openRotctld()
{
    m_rotctldPartial.stop();
    m_rotctldPositionExpiry.stop();
    m_rotctldFrameTimeout.stop(); m_rotctldFrame.clear(); m_rotctldAwaiting=false;
    if (m_tcp) {
        m_tcp->abort();
        m_tcp->deleteLater();
    }
    m_buffer.clear();
    m_tcp = new QTcpSocket(this);

    connect(m_tcp, &QTcpSocket::connected, this, [this] {
        m_attempts = 0;
        m_state.linkUp = true;
        m_state.connected = m_rotctldProtocol == RotctldProtocol::Legacy;
        m_state.model = QStringLiteral("rotctld");
        m_state.modelLabel = tr("rotctld (Hamlib)");
        emit note(tr("Rotor: connected to rotctld on %1:%2").arg(m_host).arg(m_port), QStringLiteral("success"));
        emit stateChanged();
        pollRotctld();
        m_poll.start();
        if (m_pendingAz >= 0.0) {
            const double target = m_pendingAz;
            const double elevation = m_pendingEl;
            m_pendingAz = -1.0; m_pendingEl = -1.0;
            goTo(target,elevation);
        }
    });
    connect(m_tcp, &QTcpSocket::readyRead, this, &RotorLink::handleRotctld);
    connect(m_tcp, &QTcpSocket::disconnected, this, [this] {
        m_poll.stop();
        m_rotctldPartial.stop(); m_rotctldPositionExpiry.stop(); m_rotctldFrameTimeout.stop(); m_rotctldFrame.clear(); m_rotctldAwaiting=false; m_buffer.clear();
        if (m_state.connected) {
            m_state = RotorState{};
            emit stateChanged();
        }
        retryLater();
    });
    connect(m_tcp, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
        if (m_attempts <= 1 && m_tcp)
            emit note(tr("Rotor: %1").arg(m_tcp->errorString()), QStringLiteral("warning"));
        m_poll.stop();
        retryLater();
    });
    m_tcp->connectToHost(m_host, static_cast<quint16>(m_port));
}

void RotorLink::openArcoTcp()
{
    if (m_tcp) {
        m_tcp->abort();
        m_tcp->deleteLater();
    }
    m_buffer.clear();
    m_tcp = new QTcpSocket(this);
    connect(m_tcp, &QTcpSocket::connected, this, [this] {
        m_attempts = 0;
        m_state.linkUp = m_state.connected = true;
        m_state.hasAz = true;
        m_state.hasEl = false;
        m_state.model = QStringLiteral("arco-gs232");
        m_state.modelLabel = tr("MicroHAM ARCO (Yaesu GS-232)");
        m_state.port = QStringLiteral("%1:%2").arg(m_host).arg(m_port);
        emit note(tr("Rotor: connected to MicroHAM ARCO on %1:%2").arg(m_host).arg(m_port), QStringLiteral("success"));
        emit stateChanged();
        sendArco("C2\r");
        m_poll.start();
        if (m_pendingAz >= 0.0) { const double target = m_pendingAz, elevation = m_pendingEl; m_pendingAz = -1.0; m_pendingEl = -1.0; goTo(target,elevation); }
    });
    connect(m_tcp, &QTcpSocket::readyRead, this, &RotorLink::handleArco);
    connect(m_tcp, &QTcpSocket::disconnected, this, [this] { m_poll.stop(); m_state = RotorState{}; emit stateChanged(); retryLater(); });
    connect(m_tcp, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
        if (m_attempts <= 1 && m_tcp) emit note(tr("ARCO: %1").arg(m_tcp->errorString()), QStringLiteral("warning"));
        m_poll.stop(); retryLater();
    });
    m_tcp->connectToHost(m_host, static_cast<quint16>(m_port));
}

void RotorLink::openArcoSerial()
{
    if (m_serial) { m_serial->close(); m_serial->deleteLater(); m_serial = nullptr; }
    m_buffer.clear();
    if (isSerialPortReserved(m_host)) {
        m_state.error = tr("%1 is reserved for another program (Decodium): not opened").arg(m_host);
        emit stateChanged();
        return;
    }
    m_serial = new QSerialPort(this);
    m_serial->setPortName(m_host);
    m_serial->setBaudRate(m_port);
    m_serial->setDataBits(QSerialPort::Data8);
    m_serial->setParity(QSerialPort::NoParity);
    m_serial->setStopBits(QSerialPort::OneStop);
    m_serial->setFlowControl(QSerialPort::NoFlowControl);
    connect(m_serial, &QSerialPort::readyRead, this, &RotorLink::handleArco);
    connect(m_serial, &QSerialPort::errorOccurred, this, [this](QSerialPort::SerialPortError error) {
        if (error != QSerialPort::NoError && m_running) { m_state.error = m_serial->errorString(); emit stateChanged(); retryLater(); }
    });
    if (!m_serial->open(QIODevice::ReadWrite)) { m_state.error = m_serial->errorString(); emit stateChanged(); retryLater(); return; }
    m_attempts = 0;
    m_state.linkUp = m_state.connected = true;
    m_state.hasAz = true; m_state.hasEl = false;
    m_state.model = QStringLiteral("arco-gs232");
    m_state.modelLabel = tr("MicroHAM ARCO (Yaesu GS-232)");
    m_state.port = m_host;
    emit note(tr("Rotor: connected to MicroHAM ARCO on %1").arg(m_host), QStringLiteral("success"));
    emit stateChanged(); sendArco("C2\r"); m_poll.start();
}

void RotorLink::sendJson(const QVariantMap& command)
{
    if (!m_ws || m_ws->state() != QAbstractSocket::ConnectedState)
        return;
    m_ws->sendTextMessage(QString::fromUtf8(
        QJsonDocument(QJsonObject::fromVariantMap(command)).toJson(QJsonDocument::Compact)));
}

void RotorLink::sendRotctld(const QString& line)
{
    if (!m_tcp || m_tcp->state() != QAbstractSocket::ConnectedState)
        return;
    m_tcp->write(line.toLatin1() + '\n');
}

void RotorLink::sendArco(const QByteArray& frame)
{
    if (m_backend == Backend::ArcoGs232Tcp && m_tcp && m_tcp->state() == QAbstractSocket::ConnectedState)
        m_tcp->write(frame);
    else if (m_backend == Backend::ArcoGs232Serial && m_serial && m_serial->isOpen())
        m_serial->write(frame);
}

void RotorLink::handleJson(const QString& message)
{
    const QJsonObject o = QJsonDocument::fromJson(message.toUtf8()).object();
    const QString type = o.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("state")) {
        const RotorState fresh = rotor::parseState(o);
        // Finecorsa, riposo e tolleranza arrivano solo con la config: lo stato
        // nuovo non deve cancellarli.
        const RotorState previous = m_state;
        m_state = fresh;
        m_state.hasConfig = previous.hasConfig;
        m_state.azMin = previous.azMin;
        m_state.azMax = previous.azMax;
        m_state.elMin = previous.elMin;
        m_state.elMax = previous.elMax;
        m_state.azLimitsKnown = previous.azLimitsKnown;
        m_state.elLimitsKnown = previous.elLimitsKnown;
        m_state.limitsInvalid = previous.limitsInvalid;
        m_state.parkAz = previous.parkAz;
        m_state.parkEl = previous.parkEl;
        m_state.tolerance = previous.tolerance;
        m_state.stallTimeout = previous.stallTimeout;
        m_state.stopOnClientLoss = previous.stopOnClientLoss;
        m_state.tokenRequired = previous.tokenRequired;
        m_state.linkUp = true;
        if (!fresh.beamwidthKnown && previous.beamwidthKnown) {
            m_state.beamwidth = previous.beamwidth;
            m_state.beamwidthKnown = true;
        }
        if (m_state.locator.isEmpty())
            m_state.locator = previous.locator;
        if (m_state.callsign.isEmpty())
            m_state.callsign = previous.callsign;
        emit stateChanged();
        return;
    }
    if (type == QLatin1String("error")) {
        m_state.error = o.value(QStringLiteral("message")).toString().trimmed();
        if (m_state.error.isEmpty()) m_state.error=tr("Rotor gateway reported an unspecified error");
        m_state.azTarget=-1.0; m_state.elTarget=-1.0;
        emit note(tr("Rotor: %1").arg(m_state.error), QStringLiteral("warning"));
        emit stateChanged();
        return;
    }
    if (type == QLatin1String("hello")) {
        // Dice solo se il gateway vuole un token: lo stato arriva subito dopo.
        m_state.tokenRequired = o.value(QStringLiteral("auth")).toBool();
        return;
    }
    if (type != QLatin1String("ack"))
        return;

    const QString cmd = o.value(QStringLiteral("cmd")).toString();
    if (cmd == QLatin1String("config")) {
        const QJsonObject config = o.value(QStringLiteral("config")).toObject();
        // La configurazione non porta la posizione: si tiene quella che c'e'.
        m_state.hasConfig = true;
        if (config.contains(QStringLiteral("my_locator")))
            m_state.locator = config.value(QStringLiteral("my_locator")).toString();
        if (config.contains(QStringLiteral("callsign")))
            m_state.callsign = config.value(QStringLiteral("callsign")).toString();
        if (config.value(QStringLiteral("beamwidth")).isDouble()) {
            m_state.beamwidth = config.value(QStringLiteral("beamwidth")).toDouble();
            m_state.beamwidthKnown = true;
        }
        if (config.value(QStringLiteral("park_az")).isDouble())
            m_state.parkAz = config.value(QStringLiteral("park_az")).toDouble();
        if (config.value(QStringLiteral("tolerance")).isDouble())
            m_state.tolerance = config.value(QStringLiteral("tolerance")).toDouble();
        if (config.value(QStringLiteral("stall_timeout")).isDouble())
            m_state.stallTimeout = config.value(QStringLiteral("stall_timeout")).toDouble();
        if (config.contains(QStringLiteral("stop_on_client_loss")))
            m_state.stopOnClientLoss = config.value(QStringLiteral("stop_on_client_loss")).toBool();
        m_state.parkEl = config.value(QStringLiteral("park_el")).isDouble()
                             ? config.value(QStringLiteral("park_el")).toDouble() : -1.0;
        const QJsonObject limits = config.value(QStringLiteral("limits")).toObject();
        const auto validPair=[&limits](const char* low,const char* high) {
            const auto a=limits.value(QLatin1String(low)), b=limits.value(QLatin1String(high));
            return a.isDouble() && b.isDouble() && std::isfinite(a.toDouble()) && std::isfinite(b.toDouble()) && a.toDouble()<=b.toDouble();
        };
        m_state.azLimitsKnown=validPair("az_min","az_max");
        m_state.elLimitsKnown=validPair("el_min","el_max");
        m_state.limitsInvalid=(config.contains(QStringLiteral("limits")) && !config.value(QStringLiteral("limits")).isObject()) ||
                              ((limits.contains(QStringLiteral("az_min")) || limits.contains(QStringLiteral("az_max"))) && !m_state.azLimitsKnown) ||
                              ((limits.contains(QStringLiteral("el_min")) || limits.contains(QStringLiteral("el_max"))) && !m_state.elLimitsKnown);
        if (limits.value(QStringLiteral("az_min")).isDouble())
            m_state.azMin = limits.value(QStringLiteral("az_min")).toDouble();
        if (limits.value(QStringLiteral("az_max")).isDouble())
            m_state.azMax = limits.value(QStringLiteral("az_max")).toDouble();
        if (m_state.elLimitsKnown) { m_state.elMin=limits.value(QStringLiteral("el_min")).toDouble(); m_state.elMax=limits.value(QStringLiteral("el_max")).toDouble(); }
        emit stateChanged();
        return;
    }
    if (cmd == QLatin1String("presets") || cmd == QLatin1String("preset_save")
        || cmd == QLatin1String("preset_delete")) {
        if (o.contains(QStringLiteral("presets"))) {
            m_presets.clear();
            for (const QJsonValue& value : o.value(QStringLiteral("presets")).toArray())
                m_presets << value.toObject().toVariantMap();
            emit presetsChanged();
        } else {
            // Dopo un salvataggio o una cancellazione l'elenco si richiede.
            requestPresets();
        }
        return;
    }
    if (cmd == QLatin1String("traffic")) {
        m_traffic.clear();
        for (const QJsonValue& value : o.value(QStringLiteral("traffic")).toArray())
            m_traffic << value.toObject().toVariantMap();
        emit trafficChanged();
        return;
    }
    if (cmd == QLatin1String("history")) {
        m_history.clear();
        for (const QJsonValue& value : o.value(QStringLiteral("history")).toArray())
            m_history << value.toObject().toVariantMap();
        emit historyChanged();
        return;
    }
    if (cmd == QLatin1String("config_set")) {
        // Il gateway ha salvato: si rilegge quello che ha davvero applicato.
        sendJson({{QStringLiteral("cmd"), QStringLiteral("config")}});
        return;
    }
    if (cmd == QLatin1String("bearing") || cmd == QLatin1String("goto_locator")) {
        const QJsonObject applied = o.value(QStringLiteral("applied")).toObject();
        QVariantMap result = applied.value(QStringLiteral("bearing")).toObject().toVariantMap();
        result.insert(QStringLiteral("locator"), applied.value(QStringLiteral("locator")).toString());
        emit bearingReady(result);
        return;
    }
}

void RotorLink::fallbackRotctld()
{
    if (!m_running || m_backend!=Backend::Rotctld || m_rotctldProtocol!=RotctldProtocol::Probe) return;
    m_rotctldProtocol=RotctldProtocol::Legacy;
    m_poll.stop(); m_rotctldFrameTimeout.stop(); m_rotctldFrame.clear(); m_buffer.clear(); m_rotctldAwaiting=false;
    m_state.hasEl=false; m_state.connected=false; m_state.linkUp=false; emit stateChanged();
    if (m_tcp) { m_tcp->disconnect(this); m_tcp->abort(); }
    openRotctld();
}

void RotorLink::pollRotctld()
{
    if (m_rotctldProtocol==RotctldProtocol::Legacy) { sendRotctld(QStringLiteral("p")); return; }
    if (m_rotctldAwaiting) return;
    m_rotctldAwaiting=true; m_rotctldFrame.clear();
    sendRotctld(QStringLiteral("+p"));
    m_rotctldFrameTimeout.start(m_rotctldProtocol==RotctldProtocol::Probe ? 1000 : 3500);
}

void RotorLink::handleRotctld()
{
    if (!m_tcp)
        return;
    m_buffer += m_tcp->readAll();
    if (m_buffer.size()>4096) { m_buffer.clear(); m_rotctldPartial.stop(); m_state.hasEl=false; emit stateChanged(); return; }
    if (m_rotctldProtocol!=RotctldProtocol::Legacy) {
        while (m_buffer.contains('\n')) {
            const qsizetype end=m_buffer.indexOf('\n');
            const QByteArray line=m_buffer.left(end).trimmed(); m_buffer.remove(0,end+1);
            if (m_rotctldProtocol==RotctldProtocol::Probe) {
                if (line==QByteArrayLiteral("get_pos:")) {
                    m_rotctldProtocol=RotctldProtocol::Extended; m_rotctldFrame="get_pos:\n"; m_rotctldFrameTimeout.start(3500);
                } else if (!line.isEmpty()) { fallbackRotctld(); return; }
                continue;
            }
            if (m_rotctldFrame.isEmpty()) {
                if (line==QByteArrayLiteral("get_pos:") && m_rotctldAwaiting) m_rotctldFrame="get_pos:\n";
                else if (line.startsWith(QByteArrayLiteral("RPRT ")) && line!=QByteArrayLiteral("RPRT 0")) {
                    m_state.error=tr("rotctld command rejected: %1").arg(QString::fromLatin1(line));
                    m_state.azTarget=-1.0;
                    emit note(m_state.error,QStringLiteral("warning"));
                    emit stateChanged();
                }
                continue; // An acknowledgement of a separate command.
            }
            m_rotctldFrame+=line+'\n';
            if (m_rotctldFrame.size()>4096) { if (m_tcp) m_tcp->abort(); return; }
            if (line.startsWith("RPRT ")) {
                double az=m_state.az,el=m_state.el;
                const bool valid=rotor::parseExtendedPosition(QString::fromLatin1(m_rotctldFrame),&az,&el);
                m_rotctldFrame.clear(); m_rotctldAwaiting=false; m_rotctldFrameTimeout.stop();
                m_state.connected=true;
                if (valid) {
                    m_state.moving=std::abs(az-m_state.az)>0.05; m_state.az=az; m_state.el=el; m_state.hasEl=true;
                    m_state.updated=QDateTime::currentDateTimeUtc(); m_state.error.clear(); m_rotctldPositionExpiry.start();
                } else {
                    m_state.hasEl=false; m_state.error=tr("Invalid rotctld position response"); m_rotctldPositionExpiry.stop();
                }
                emit stateChanged();
            }
        }
        return;
    }
    // Successful acknowledgements can share a TCP read with a position.
    // Remove complete acknowledgement lines without discarding position data.
    QByteArray filtered;
    const auto parts=m_buffer.split('\n');
    for (qsizetype i=0;i<parts.size();++i) {
        if (i+1<parts.size()) {
            if (parts.at(i).trimmed() != QByteArrayLiteral("RPRT 0")) { filtered += parts.at(i); filtered += '\n'; }
        } else filtered += parts.at(i);
    }
    m_buffer=filtered;
    if (!m_buffer.contains('\n')) return;
    if (m_buffer.count('\n') < 2 && !m_buffer.startsWith("RPRT")) {
        if (m_state.hasEl) { m_state.hasEl=false; emit stateChanged(); }
        m_rotctldPartial.start();
        return;
    }
    m_rotctldPartial.stop();
    finishRotctldResponse();
}

void RotorLink::finishRotctldResponse()
{
    const QString reply = QString::fromLatin1(m_buffer);
    if (!reply.endsWith(QLatin1Char('\n')))
        return;
    m_buffer.clear();

    double az = m_state.az;
    double el = m_state.el;
    bool hasEl = false;
    if (rotor::parsePosition(reply, &az, &el, &hasEl)) {
        const bool moving = std::abs(az - m_state.az) > 0.05;
        m_state.az = az;
        m_state.el = el;
        m_state.hasEl = hasEl;
        if (hasEl) m_rotctldPositionExpiry.start(); else m_rotctldPositionExpiry.stop();
        m_state.moving = moving;
        m_state.updated = QDateTime::currentDateTimeUtc();
        m_state.error.clear();
        emit stateChanged();
    } else if (reply.contains(QLatin1String("RPRT")) && !reply.contains(QLatin1String("RPRT 0"))) {
        m_rotctldPositionExpiry.stop();
        m_state.hasEl = false;
        m_state.error = reply.trimmed();
        emit stateChanged();
    } else if (!reply.contains(QLatin1String("RPRT 0"))) {
        m_rotctldPositionExpiry.stop();
        m_state.hasEl = false;
        m_state.error = tr("Invalid rotctld position response");
        emit stateChanged();
    }
}

void RotorLink::handleArco()
{
    if (m_backend == Backend::ArcoGs232Tcp && m_tcp) m_buffer += m_tcp->readAll();
    else if (m_backend == Backend::ArcoGs232Serial && m_serial) m_buffer += m_serial->readAll();
    else return;
    // La risposta finisce col ritorno a capo: si legge solo quando e' arrivata
    // intera. Sulla seriale arriva a pezzi ("AZ=1", poi "23 EL=000"): letta a
    // meta', l'indice saltava a 1 grado e poi tornava a 123.
    const qsizetype end = qMax(m_buffer.lastIndexOf('\r'), m_buffer.lastIndexOf('\n'));
    if (end < 0) {
        if (m_buffer.size() > 512)   // tanta roba senza un a capo: rumore sulla linea
            m_buffer.clear();
        return;
    }
    static const QRegularExpression breaks(QStringLiteral("[\r\n]+"));
    const QStringList lines = QString::fromLatin1(m_buffer.left(end)).split(breaks, Qt::SkipEmptyParts);
    m_buffer.remove(0, end + 1);
    // Se ne sono arrivate piu' d'una, conta l'ultima.
    for (qsizetype i = lines.size() - 1; i >= 0; --i) {
        double az = m_state.az, el = m_state.el;
        bool hasEl = false;
        if (!rotor::parseGs232Position(lines.at(i), &az, &el, &hasEl))
            continue;
        const bool moving = std::abs(az - m_state.az) > 0.05;
        m_state.az = rotor::normalize(az); m_state.el = el;
        m_state.hasEl = hasEl;
        m_state.moving = moving; m_state.updated = QDateTime::currentDateTimeUtc(); m_state.error.clear();
        emit stateChanged();
        return;
    }
}

// ── Comandi ───────────────────────────────────────────────────────────────────

void RotorLink::goTo(double az, double el)
{
    const double target = rotor::normalize(az);
    const bool ready = m_backend == Backend::DecoRotor
        ? (m_ws && m_ws->state() == QAbstractSocket::ConnectedState)
        : m_backend == Backend::ArcoGs232Serial
        ? (m_serial && m_serial->isOpen())
        : (m_tcp && m_tcp->state() == QAbstractSocket::ConnectedState);
    if (!ready) {
        // Il gateway sta ancora arrivando: il puntamento non si perde, parte
        // appena c'e'.
        m_pendingAz = target;
        m_pendingEl = el;
        m_state.azTarget = target;
        emit stateChanged();
        return;
    }
    if (m_backend == Backend::DecoRotor) {
        QVariantMap command{{QStringLiteral("cmd"), QStringLiteral("goto")},
                            {QStringLiteral("az"), target}};
        if (el >= 0.0)
            command.insert(QStringLiteral("el"), el);
        sendJson(command);
    } else if (m_backend == Backend::Rotctld) {
        sendRotctld(QStringLiteral("P %1 %2").arg(target, 0, 'f', 1).arg(el >= 0.0 ? el : m_state.el, 0, 'f', 1));
    } else {
        sendArco(QStringLiteral("W%1 %2\r").arg(qRound(target), 3, 10, QLatin1Char('0')).arg(0, 3, 10, QLatin1Char('0')).toLatin1());
    }
    // Il bersaglio si mostra subito: la conferma arriva col giro dopo.
    m_state.azTarget = target;
    emit stateChanged();
}

void RotorLink::goToLocator(const QString& locator, bool longPath)
{
    if (m_backend != Backend::DecoRotor)
        return;
    sendJson({{QStringLiteral("cmd"), QStringLiteral("goto_locator")},
              {QStringLiteral("locator"), locator.trimmed().toUpper()},
              {QStringLiteral("long_path"), longPath}});
}

void RotorLink::requestPresets()
{
    if (m_backend == Backend::DecoRotor)
        sendJson({{QStringLiteral("cmd"), QStringLiteral("presets")}});
}

void RotorLink::recallPreset(const QString& name)
{
    if (m_backend != Backend::DecoRotor || name.isEmpty())
        return;
    sendJson({{QStringLiteral("cmd"), QStringLiteral("preset_recall")},
              {QStringLiteral("name"), name}});
}

void RotorLink::savePreset(const QString& name, double az, double el)
{
    if (m_backend != Backend::DecoRotor || name.trimmed().isEmpty())
        return;
    QVariantMap command{{QStringLiteral("cmd"), QStringLiteral("preset_save")},
                        {QStringLiteral("name"), name.trimmed()},
                        {QStringLiteral("az"), rotor::normalize(az)}};
    if (el >= 0.0)
        command.insert(QStringLiteral("el"), el);
    sendJson(command);
    requestPresets();
}

void RotorLink::deletePreset(const QString& name)
{
    if (m_backend != Backend::DecoRotor || name.isEmpty())
        return;
    sendJson({{QStringLiteral("cmd"), QStringLiteral("preset_delete")},
              {QStringLiteral("name"), name}});
    requestPresets();
}

void RotorLink::requestTraffic(int limit)
{
    if (m_backend == Backend::DecoRotor) {
        sendJson({{QStringLiteral("cmd"), QStringLiteral("traffic")},
                  {QStringLiteral("limit"), qBound(1, limit, 500)}});
    }
}

void RotorLink::requestHistory(int limit)
{
    if (m_backend == Backend::DecoRotor) {
        sendJson({{QStringLiteral("cmd"), QStringLiteral("history")},
                  {QStringLiteral("limit"), qBound(1, limit, 2000)}});
    }
}

void RotorLink::invalidateLimits()
{
    m_state.limitsInvalid=true;
    emit stateChanged();
}

void RotorLink::requestConfig()
{
    if (m_backend==Backend::DecoRotor) sendJson({{QStringLiteral("cmd"),QStringLiteral("config")}});
}

void RotorLink::setConfig(const QVariantMap& values)
{
    if (m_backend != Backend::DecoRotor || values.isEmpty())
        return;
    sendJson({{QStringLiteral("cmd"), QStringLiteral("config_set")},
              {QStringLiteral("values"), values}});
}

void RotorLink::requestBearing(const QString& locator)
{
    if (m_backend != Backend::DecoRotor || locator.trimmed().size() < 4)
        return;
    sendJson({{QStringLiteral("cmd"), QStringLiteral("bearing")},
              {QStringLiteral("locator"), locator.trimmed().toUpper()}});
}

void RotorLink::halt(bool fast)
{
    m_pendingAz = -1.0;
    m_pendingEl = -1.0;
    if (m_backend == Backend::DecoRotor) {
        sendJson({{QStringLiteral("cmd"), QStringLiteral("stop")},
                  {QStringLiteral("axis"), QStringLiteral("all")},
                  {QStringLiteral("fast"), fast}});
    } else if (m_backend == Backend::Rotctld) {
        sendRotctld(QStringLiteral("S"));
    } else {
        sendArco("S\r");
    }
    m_state.azTarget = -1.0;
    emit stateChanged();
}

void RotorLink::park()
{
    m_pendingAz = -1.0;
    m_pendingEl = -1.0;
    if (m_backend == Backend::DecoRotor || m_backend == Backend::Rotctld) {
        m_state.azTarget = -1.0;
        emit stateChanged();
    }
    if (m_backend == Backend::DecoRotor)
        sendJson({{QStringLiteral("cmd"), QStringLiteral("park")}});
    else if (m_backend == Backend::Rotctld)
        sendRotctld(QStringLiteral("K"));
    else
        goTo(0.0);
}

} // namespace decolog::core
