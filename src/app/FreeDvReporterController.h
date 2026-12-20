#pragma once

#include <QAbstractListModel>
#include <QHash>
#include <QJsonObject>
#include <QTimer>
#include <QUrl>
#include <QVector>
#include <QWebSocket>

namespace decolog::app {

// Read-only viewer for the public FreeDV Reporter feed. It only sends the
// Socket.IO viewer handshake and Engine.IO pong packets; it never reports or
// changes station state.
class FreeDvReporterController final : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(bool running READ running NOTIFY stateChanged)
    Q_PROPERTY(bool connected READ connected NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum Role {
        SidRole = Qt::UserRole + 1,
        CallsignRole,
        GridRole,
        FrequencyMHzRole,
        ModeRole,
        StatusRole,
        RxOnlyRole,
        VersionRole,
        MessageRole,
        SnrRole,
        HeardSnrRole,
        HeardByRole,
        RxCallsignRole,
        UpdatedAtRole,
        ConnectTimeRole
    };
    Q_ENUM(Role)

    explicit FreeDvReporterController(QObject* parent = nullptr);
    explicit FreeDvReporterController(const QUrl& endpoint, QObject* parent = nullptr);
    ~FreeDvReporterController() override;

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;
    int count() const { return rows_.size(); }
    bool running() const { return running_; }
    bool connected() const { return connected_; }
    QString error() const { return error_; }

    Q_INVOKABLE void start();
    Q_INVOKABLE void stop();

signals:
    void stateChanged();
    void countChanged();

private:
    struct Station {
        QString sid;
        QString callsign;
        QString grid;
        double frequencyMHz{0.0};
        QString mode;
        QString status{QStringLiteral("RX")};
        bool rxOnly{false};
        QString version;
        QString message;
        QVariant snr;
        QVariant heardSnr;
        QString heardBy;
        QString rxCallsign;
        qint64 updatedAt{0};
        qint64 connectTime{0};
    };

    void connectNow();
    void scheduleReconnect();
    void onTextMessage(const QString& text);
    void handleEvent(const QString& event, const QJsonObject& data);
    void sendPacket(const QString& text);
    void upsert(const Station& station);
    void touchRow(int row);
    void eraseRow(int row);
    void pruneStaleRows();
    int rowForSid(const QString& sid) const;
    static Station stationFrom(const QJsonObject& data, qint64 nowMs);

    QUrl endpoint_;
    QWebSocket socket_;
    QTimer reconnectTimer_;
    QTimer staleTimer_;
    QVector<Station> rows_;
    QHash<QString, int> rowBySid_;
    bool running_{false};
    bool connected_{false};
    QString error_;
    int reconnectDelayMs_{2000};
    static constexpr int kMaxStations = 500;
    static constexpr qint64 kStaleAfterMs = 10 * 60 * 1000;
};

} // namespace decolog::app
