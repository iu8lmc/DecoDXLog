#include "app/FreeDvReporterController.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTest>
#include <QWebSocketServer>

using decolog::app::FreeDvReporterController;

class FreeDvReporterTest final : public QObject {
    Q_OBJECT
private slots:
    void readOnlyHandshakeAndFeedUpdates();
    void connectionFailureIsReported();
    void livePublicFeedWhenRequested();
};

void FreeDvReporterTest::connectionFailureIsReported()
{
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));
    const auto port = server.serverPort();
    server.close();
    FreeDvReporterController reporter(QUrl(QStringLiteral("ws://127.0.0.1:%1/").arg(port)));
    QSignalSpy changes(&reporter, &FreeDvReporterController::stateChanged);
    reporter.start();
    QTRY_VERIFY_WITH_TIMEOUT(!reporter.error().isEmpty(), 3000);
    QVERIFY(!reporter.connected());
    QVERIFY(!changes.isEmpty());
    reporter.stop();
}

void FreeDvReporterTest::readOnlyHandshakeAndFeedUpdates()
{
    QWebSocketServer server(QStringLiteral("FreeDV feed test"), QWebSocketServer::NonSecureMode);
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));
    const QUrl endpoint(QStringLiteral("ws://127.0.0.1:%1/socket.io/?EIO=4&transport=websocket")
                        .arg(server.serverPort()));
    FreeDvReporterController reporter(endpoint);

    reporter.start();
    QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 2000);
    QWebSocket* peer = server.nextPendingConnection();
    QVERIFY(peer);
    QSignalSpy packets(peer, &QWebSocket::textMessageReceived);

    peer->sendTextMessage(QStringLiteral("0{\"sid\":\"server-sid\"}"));
    QTRY_VERIFY_WITH_TIMEOUT(packets.count() >= 1, 2000);
    const QString hello = packets.at(0).at(0).toString();
    QVERIFY(hello.startsWith(QLatin1String("40")));
    QVERIFY(hello.contains(QLatin1String("\"role\":\"view\"")));
    QVERIFY(hello.contains(QLatin1String("\"protocol_version\":2")));
    QVERIFY(!hello.contains(QLatin1String("\"role\":\"report\"")));

    peer->sendTextMessage(QStringLiteral("2"));
    QTRY_VERIFY_WITH_TIMEOUT(packets.count() >= 2, 2000);
    QCOMPARE(packets.at(1).at(0).toString(), QStringLiteral("3"));

    const QJsonArray initial{{QStringLiteral("new_connection"), QJsonObject{
        {QStringLiteral("sid"), QStringLiteral("abc")},
        {QStringLiteral("callsign"), QStringLiteral("f1abc")},
        {QStringLiteral("grid_square"), QStringLiteral("jn25aa")},
        {QStringLiteral("freq"), 145500000.0},
        {QStringLiteral("version"), QStringLiteral("FreeDV test")}}}};
    const QJsonArray tx{{QStringLiteral("tx_report"), QJsonObject{
        {QStringLiteral("sid"), QStringLiteral("abc")},
        {QStringLiteral("mode"), QStringLiteral("RADEV1")},
        {QStringLiteral("transmitting"), true}}}};
    const QJsonArray bulk{initial, tx};
    peer->sendTextMessage(QStringLiteral("42") + QString::fromUtf8(
        QJsonDocument(QJsonArray{QStringLiteral("bulk_update"), bulk}).toJson(QJsonDocument::Compact)));
    QTRY_COMPARE_WITH_TIMEOUT(reporter.count(), 1, 2000);
    QCOMPARE(reporter.data(reporter.index(0), FreeDvReporterController::CallsignRole).toString(), QStringLiteral("F1ABC"));
    QCOMPARE(reporter.data(reporter.index(0), FreeDvReporterController::GridRole).toString(), QStringLiteral("JN25AA"));
    QCOMPARE(reporter.data(reporter.index(0), FreeDvReporterController::FrequencyMHzRole).toDouble(), 145.5);
    QCOMPARE(reporter.data(reporter.index(0), FreeDvReporterController::ModeRole).toString(), QStringLiteral("RADEV1"));
    QCOMPARE(reporter.data(reporter.index(0), FreeDvReporterController::StatusRole).toString(), QStringLiteral("TX"));

    peer->sendTextMessage(QStringLiteral("42[\"remove_connection\",{\"sid\":\"abc\"}]"));
    QTRY_COMPARE_WITH_TIMEOUT(reporter.count(), 0, 2000);
    reporter.stop();
    QVERIFY(!reporter.running());
    QVERIFY(!reporter.connected());
    peer->close();
}

void FreeDvReporterTest::livePublicFeedWhenRequested()
{
    if (qEnvironmentVariableIntValue("DECODXLOG_FREEDV_LIVE_CHECK") != 1)
        QSKIP("Set DECODXLOG_FREEDV_LIVE_CHECK=1 for the read-only public-source check.");

    FreeDvReporterController reporter;
    reporter.start();
    QTRY_VERIFY_WITH_TIMEOUT(reporter.connected(), 15'000);
    QTest::qWait(5'000);
    int rowsWithCallsign = 0;
    int rowsWithGrid = 0;
    int rowsWithFrequency = 0;
    int radeV1 = 0;
    int radeV2 = 0;
    int transmitting = 0;
    for (int i = 0; i < reporter.rowCount(); ++i) {
        const QModelIndex index = reporter.index(i);
        rowsWithCallsign += !reporter.data(index, FreeDvReporterController::CallsignRole).toString().isEmpty();
        rowsWithGrid += !reporter.data(index, FreeDvReporterController::GridRole).toString().isEmpty();
        rowsWithFrequency += reporter.data(index, FreeDvReporterController::FrequencyMHzRole).toDouble() > 0.0;
        const QString mode = reporter.data(index, FreeDvReporterController::ModeRole).toString();
        radeV1 += mode == QLatin1String("RADEV1");
        radeV2 += mode == QLatin1String("RADEV2");
        transmitting += reporter.data(index, FreeDvReporterController::StatusRole).toString() == QLatin1String("TX");
    }
    qInfo().noquote() << "LIVE_REPORTER_JSON=" << QString::fromUtf8(QJsonDocument(
        QJsonObject{{QStringLiteral("connected"), reporter.connected()},
                    {QStringLiteral("count"), reporter.count()},
                    {QStringLiteral("rows_with_callsign"), rowsWithCallsign},
                    {QStringLiteral("rows_with_grid"), rowsWithGrid},
                    {QStringLiteral("rows_with_frequency"), rowsWithFrequency},
                    {QStringLiteral("rade_v1"), radeV1},
                    {QStringLiteral("rade_v2"), radeV2},
                    {QStringLiteral("transmitting"), transmitting}}).toJson(QJsonDocument::Compact));
    reporter.stop();
}

QTEST_MAIN(FreeDvReporterTest)
#include "tst_freedvreporter.moc"
