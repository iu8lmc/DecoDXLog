#include "app/FreeDvReporterController.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QUrlQuery>
#include <algorithm>

namespace decolog::app {
namespace {
const QUrl kReporterUrl(QStringLiteral("ws://qso.freedv.org:80/socket.io/?EIO=4&transport=websocket"));

QString upperTrimmed(const QJsonValue& value)
{
    return value.toString().trimmed().toUpper();
}

QVariant numericOrNull(const QJsonValue& value)
{
    if (value.isDouble())
        return value.toDouble();
    bool ok = false;
    const double number = value.toString().toDouble(&ok);
    return ok ? QVariant(number) : QVariant();
}
}

FreeDvReporterController::FreeDvReporterController(QObject* parent)
    : FreeDvReporterController(kReporterUrl, parent)
{
}

FreeDvReporterController::FreeDvReporterController(const QUrl& endpoint, QObject* parent)
    : QAbstractListModel(parent), endpoint_(endpoint), socket_()
{
    reconnectTimer_.setSingleShot(true);
    connect(&reconnectTimer_, &QTimer::timeout, this, &FreeDvReporterController::connectNow);
    staleTimer_.setInterval(60'000);
    connect(&staleTimer_, &QTimer::timeout, this, &FreeDvReporterController::pruneStaleRows);
    connect(&socket_, &QWebSocket::connected, this, [this] {
        error_.clear();
        emit stateChanged();
    });
    connect(&socket_, &QWebSocket::disconnected, this, [this] {
        if (connected_) {
            connected_ = false;
            emit stateChanged();
        }
        if (running_)
            scheduleReconnect();
    });
    connect(&socket_, &QWebSocket::textMessageReceived,
            this, &FreeDvReporterController::onTextMessage);
    connect(&socket_, &QWebSocket::errorOccurred, this,
            [this](QAbstractSocket::SocketError) {
        if (!running_)
            return;
        error_ = socket_.errorString();
        emit stateChanged();
    });
}

FreeDvReporterController::~FreeDvReporterController()
{
    stop();
}

int FreeDvReporterController::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : rows_.size();
}

QVariant FreeDvReporterController::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= rows_.size())
        return {};
    const Station& s = rows_.at(index.row());
    switch (role) {
    case SidRole: return s.sid;
    case CallsignRole: return s.callsign;
    case GridRole: return s.grid;
    case FrequencyMHzRole: return s.frequencyMHz;
    case ModeRole: return s.mode;
    case StatusRole: return s.status;
    case RxOnlyRole: return s.rxOnly;
    case VersionRole: return s.version;
    case MessageRole: return s.message;
    case SnrRole: return s.snr;
    case HeardSnrRole: return s.heardSnr;
    case HeardByRole: return s.heardBy;
    case RxCallsignRole: return s.rxCallsign;
    case UpdatedAtRole: return s.updatedAt;
    case ConnectTimeRole: return s.connectTime;
    default: return {};
    }
}

QHash<int, QByteArray> FreeDvReporterController::roleNames() const
{
    return {{SidRole, "sid"}, {CallsignRole, "callsign"}, {GridRole, "grid"},
            {FrequencyMHzRole, "frequencyMHz"}, {ModeRole, "mode"},
            {StatusRole, "status"}, {RxOnlyRole, "rxOnly"}, {VersionRole, "version"},
            {MessageRole, "message"}, {SnrRole, "snr"}, {HeardSnrRole, "heardSnr"},
            {HeardByRole, "heardBy"}, {RxCallsignRole, "rxCallsign"},
            {UpdatedAtRole, "updatedAt"}, {ConnectTimeRole, "connectTime"}};
}

void FreeDvReporterController::start()
{
    if (running_)
        return;
    running_ = true;
    connected_ = false;
    error_.clear();
    reconnectDelayMs_ = 2000;
    staleTimer_.start();
    emit stateChanged();
    connectNow();
}

void FreeDvReporterController::stop()
{
    const bool stateWasVisible = running_ || connected_ || !error_.isEmpty();
    running_ = false;
    connected_ = false;
    reconnectTimer_.stop();
    staleTimer_.stop();
    if (socket_.state() != QAbstractSocket::UnconnectedState)
        socket_.close();
    if (!rows_.isEmpty()) {
        beginRemoveRows({}, 0, rows_.size() - 1);
        rows_.clear();
        rowBySid_.clear();
        endRemoveRows();
        emit countChanged();
    }
    error_.clear();
    if (stateWasVisible)
        emit stateChanged();
}

void FreeDvReporterController::connectNow()
{
    if (!running_ || socket_.state() != QAbstractSocket::UnconnectedState)
        return;
    socket_.open(endpoint_);
}

void FreeDvReporterController::scheduleReconnect()
{
    if (!running_ || reconnectTimer_.isActive())
        return;
    reconnectTimer_.start(reconnectDelayMs_);
    reconnectDelayMs_ = std::min(reconnectDelayMs_ * 2, 30'000);
}

void FreeDvReporterController::sendPacket(const QString& text)
{
    if (socket_.state() == QAbstractSocket::ConnectedState)
        socket_.sendTextMessage(text);
}

void FreeDvReporterController::onTextMessage(const QString& text)
{
    if (text.isEmpty())
        return;
    if (text.startsWith(QLatin1Char('0'))) {
        // Engine.IO open packet. This app always identifies as a viewer.
        sendPacket(QStringLiteral("40{\"role\":\"view\",\"protocol_version\":2}"));
        return;
    }
    if (text == QLatin1String("2")) {
        sendPacket(QStringLiteral("3"));
        return;
    }
    if (!text.startsWith(QLatin1String("42")))
        return;
    QJsonParseError parseError;
    const QJsonDocument packet = QJsonDocument::fromJson(text.mid(2).toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !packet.isArray())
        return;
    const QJsonArray array = packet.array();
    if (array.isEmpty() || !array.at(0).isString())
        return;
    const QString event = array.at(0).toString();
    const QJsonValue payload = array.size() > 1 ? array.at(1) : QJsonValue(QJsonObject{});
    if (event != QLatin1String("bulk_update")) {
        handleEvent(event, payload.toObject());
        return;
    }
    if (!payload.isArray())
        return;
    for (const QJsonValue& item : payload.toArray()) {
        if (!item.isArray())
            continue;
        const QJsonArray pair = item.toArray();
        if (pair.size() < 1 || !pair.at(0).isString())
            continue;
        handleEvent(pair.at(0).toString(), pair.size() > 1 ? pair.at(1).toObject() : QJsonObject{});
    }
}

FreeDvReporterController::Station FreeDvReporterController::stationFrom(const QJsonObject& data,
                                                                        qint64 nowMs)
{
    Station s;
    s.sid = data.value(QStringLiteral("sid")).toString();
    s.callsign = upperTrimmed(data.value(QStringLiteral("callsign")));
    s.grid = upperTrimmed(data.value(QStringLiteral("grid_square")));
    const double frequencyHz = data.value(QStringLiteral("freq")).toDouble();
    s.frequencyMHz = frequencyHz > 0.0 ? frequencyHz / 1e6 : 0.0;
    s.rxOnly = data.value(QStringLiteral("rx_only")).toBool();
    s.version = data.value(QStringLiteral("version")).toString();
    s.status = s.rxOnly ? QStringLiteral("RX Only") : QStringLiteral("RX");
    const QDateTime connectTime = QDateTime::fromString(data.value(QStringLiteral("connect_time")).toString(),
                                                        Qt::ISODateWithMs);
    s.connectTime = connectTime.isValid() ? connectTime.toMSecsSinceEpoch() : nowMs;
    s.updatedAt = nowMs;
    return s;
}

void FreeDvReporterController::handleEvent(const QString& event, const QJsonObject& data)
{
    if (event == QLatin1String("connection_successful")) {
        if (!connected_) {
            connected_ = true;
            reconnectDelayMs_ = 2000;
            error_.clear();
            emit stateChanged();
        }
        return;
    }
    const QString sid = data.value(QStringLiteral("sid")).toString();
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (event == QLatin1String("new_connection")) {
        if (!sid.isEmpty()) {
            Station station = stationFrom(data, now);
            upsert(station);
        }
        return;
    }
    if (event == QLatin1String("freq_change")) {
        if (sid.isEmpty())
            return;
        int row = rowForSid(sid);
        if (row < 0) {
            Station station = stationFrom(data, now);
            station.sid = sid;
            upsert(station);
            row = rowForSid(sid);
        }
        if (row < 0)
            return;
        Station& station = rows_[row];
        if (!data.value(QStringLiteral("callsign")).toString().isEmpty())
            station.callsign = upperTrimmed(data.value(QStringLiteral("callsign")));
        if (!data.value(QStringLiteral("grid_square")).toString().isEmpty())
            station.grid = upperTrimmed(data.value(QStringLiteral("grid_square")));
        const double frequencyHz = data.value(QStringLiteral("freq")).toDouble();
        if (frequencyHz > 0.0)
            station.frequencyMHz = frequencyHz / 1e6;
        if (!station.rxOnly && station.status != QLatin1String("TX"))
            station.status = QStringLiteral("RX");
        station.updatedAt = now;
        touchRow(row);
        return;
    }
    if (event == QLatin1String("tx_report")) {
        const int row = rowForSid(sid);
        if (row < 0)
            return;
        Station& station = rows_[row];
        if (!data.value(QStringLiteral("mode")).toString().isEmpty())
            station.mode = data.value(QStringLiteral("mode")).toString();
        if (!station.rxOnly)
            station.status = data.value(QStringLiteral("transmitting")).toBool()
                ? QStringLiteral("TX") : QStringLiteral("RX");
        station.updatedAt = now;
        touchRow(row);
        return;
    }
    if (event == QLatin1String("rx_report")) {
        const QString transmittingCall = upperTrimmed(data.value(QStringLiteral("callsign")));
        const QString receiverCall = upperTrimmed(data.value(QStringLiteral("receiver_callsign")));
        const QString mode = data.value(QStringLiteral("mode")).toString();
        const QVariant snr = numericOrNull(data.value(QStringLiteral("snr")));
        const int receiverRow = rowForSid(sid);
        if (receiverRow >= 0) {
            Station& receiver = rows_[receiverRow];
            receiver.rxCallsign = transmittingCall;
            receiver.snr = (!mode.isEmpty() || !transmittingCall.isEmpty()) ? snr : QVariant();
            if (!mode.isEmpty())
                receiver.mode = mode;
            receiver.updatedAt = now;
            touchRow(receiverRow);
        }
        if (!transmittingCall.isEmpty() && snr.isValid() && !mode.isEmpty()) {
            const auto heard = std::find_if(rows_.begin(), rows_.end(), [&transmittingCall](const Station& s) {
                return s.callsign == transmittingCall;
            });
            if (heard != rows_.end()) {
                const int row = int(std::distance(rows_.begin(), heard));
                heard->heardSnr = snr;
                heard->heardBy = receiverCall;
                heard->updatedAt = now;
                touchRow(row);
            }
        }
        return;
    }
    if (event == QLatin1String("message_update")) {
        const int row = rowForSid(sid);
        if (row < 0)
            return;
        rows_[row].message = data.value(QStringLiteral("message")).toString().left(512);
        rows_[row].updatedAt = now;
        touchRow(row);
        return;
    }
    if (event == QLatin1String("remove_connection")) {
        const int row = rowForSid(sid);
        if (row >= 0)
            eraseRow(row);
    }
}

void FreeDvReporterController::upsert(const Station& station)
{
    if (station.sid.isEmpty())
        return;
    const int existing = rowForSid(station.sid);
    if (existing >= 0) {
        Station& current = rows_[existing];
        const QString oldCallsign = current.callsign;
        const double oldFrequency = current.frequencyMHz;
        const QString oldMode = current.mode;
        const QString oldStatus = current.status;
        const QString oldGrid = current.grid;
        const bool oldRxOnly = current.rxOnly;
        if (!station.callsign.isEmpty()) current.callsign = station.callsign;
        if (!station.grid.isEmpty()) current.grid = station.grid;
        if (station.frequencyMHz > 0.0) current.frequencyMHz = station.frequencyMHz;
        if (!station.version.isEmpty()) current.version = station.version;
        current.rxOnly = station.rxOnly;
        if (current.rxOnly) current.status = QStringLiteral("RX Only");
        if (station.connectTime > 0) current.connectTime = station.connectTime;
        current.updatedAt = station.updatedAt;
        if (oldCallsign != current.callsign || oldFrequency != current.frequencyMHz
                || oldMode != current.mode || oldStatus != current.status || oldGrid != current.grid
                || oldRxOnly != current.rxOnly)
            touchRow(existing);
        return;
    }
    if (rows_.size() >= kMaxStations) {
        const auto oldest = std::min_element(rows_.cbegin(), rows_.cend(), [](const Station& a, const Station& b) {
            return a.updatedAt < b.updatedAt;
        });
        if (oldest != rows_.cend())
            eraseRow(int(std::distance(rows_.cbegin(), oldest)));
    }
    const int row = rows_.size();
    beginInsertRows({}, row, row);
    rows_.push_back(station);
    rowBySid_.insert(station.sid, row);
    endInsertRows();
    emit countChanged();
}

void FreeDvReporterController::touchRow(int row)
{
    if (row < 0 || row >= rows_.size())
        return;
    const QModelIndex changed = index(row, 0);
    emit dataChanged(changed, changed);
}

void FreeDvReporterController::eraseRow(int row)
{
    if (row < 0 || row >= rows_.size())
        return;
    beginRemoveRows({}, row, row);
    rows_.removeAt(row);
    rowBySid_.clear();
    for (int i = 0; i < rows_.size(); ++i)
        rowBySid_.insert(rows_.at(i).sid, i);
    endRemoveRows();
    emit countChanged();
}

void FreeDvReporterController::pruneStaleRows()
{
    const qint64 cutoff = QDateTime::currentMSecsSinceEpoch() - kStaleAfterMs;
    for (int i = rows_.size() - 1; i >= 0; --i) {
        if (rows_.at(i).updatedAt < cutoff)
            eraseRow(i);
    }
}

int FreeDvReporterController::rowForSid(const QString& sid) const
{
    return rowBySid_.value(sid, -1);
}

} // namespace decolog::app
