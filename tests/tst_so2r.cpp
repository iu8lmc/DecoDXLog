// SO2R: i comandi OTRSP e la radio 2 su un rigctld finto.
#include "app/So2rController.h"
#include "app/RotorController.h"

#include <QSettings>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QWebSocketServer>
#include <QWebSocket>
#include <QJsonDocument>
#include <QJsonObject>
#include <limits>
#include <algorithm>
#include <QTest>

using namespace decolog;

class TestSo2r : public QObject {
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName("DecoDXLogTest");
        QCoreApplication::setApplicationName("tst_so2r");
        QSettings().clear();
    }

    void otrspCommands()
    {
        QCOMPARE(core::otrsp::commands(1, false), QStringList({"TX1", "RX1"}));
        QCOMPARE(core::otrsp::commands(2, true), QStringList({"TX2", "RX2S"}));
    }

    void secondRotorIsIndependentAndRequiresConnection()
    {
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost)); QByteArray received;
        connect(&server,&QTcpServer::newConnection,&server,[&] {
            auto* socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&,socket] {
                while (socket->canReadLine()) {
                    const auto line=socket->readLine(); received+=line;
                    if (line.trimmed()=="p") socket->write("90\n0\n"); else socket->write("RPRT 0\n");
                }
            });
        });
        app::So2rController so2r({}); QCOMPARE(so2r.focus(),1); QVERIFY(!so2r.pointRotor2(100));
        so2r.setRotor2Host("127.0.0.1"); so2r.setRotor2Port(server.serverPort()); so2r.setRotor2Enabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(so2r.rotor2Connected(),5000);
        QVERIFY(!so2r.pointRotor2(-1)); QVERIFY(!so2r.pointRotor2(std::numeric_limits<double>::quiet_NaN()));
        QVERIFY(so2r.pointRotor2(123)); QTRY_VERIFY_WITH_TIMEOUT(received.contains("P 123"),5000);
        so2r.setRotor2Offset("2m",30); QVERIFY(so2r.pointRotor2Band(123,"2m"));
        QTRY_VERIFY_WITH_TIMEOUT(received.contains("P 93"),5000);
        QVERIFY(!so2r.pointRotor2Band(123,"not-a-band"));
        QCOMPARE(so2r.focus(),1); so2r.setRotor2Enabled(false); QVERIFY(!so2r.pointRotor2(200));
    }

    void secondRotorArcoTcp()
    {
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost)); QByteArray received;
        connect(&server,&QTcpServer::newConnection,&server,[&] {
            auto* socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&,socket] { received+=socket->readAll(); });
        });
        app::So2rController so2r({}); so2r.setRotor2Backend("arco"); so2r.setRotor2Port(server.serverPort()); so2r.setRotor2Enabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(so2r.rotor2Connected(),5000); QVERIFY(so2r.pointRotor2(123));
        QTRY_VERIFY_WITH_TIMEOUT(received.contains("W123 000\r"),5000); so2r.setRotor2Enabled(false);
    }
    void secondRotorDecoRotor()
    {
        QWebSocketServer server("rotor fixture",QWebSocketServer::NonSecureMode); QVERIFY(server.listen(QHostAddress::LocalHost));
        QList<QJsonObject> commands;
        connect(&server,&QWebSocketServer::newConnection,&server,[&] {
            auto* socket=server.nextPendingConnection();
            connect(socket,&QWebSocket::textMessageReceived,socket,[&,socket](const QString& text) {
                const auto command=QJsonDocument::fromJson(text.toUtf8()).object(); commands << command;
                if (command.value("cmd")=="state") socket->sendTextMessage("{\"type\":\"state\",\"connected\":true,\"az\":90}");
            });
        });
        app::So2rController so2r({}); so2r.setRotor2Backend("decorotor"); so2r.setRotor2Port(server.serverPort()); so2r.setRotor2Enabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(so2r.rotor2Connected(),5000); QVERIFY(so2r.pointRotor2(123));
        QTRY_VERIFY_WITH_TIMEOUT(std::any_of(commands.cbegin(),commands.cend(),[](const auto& c) { return c.value("cmd")=="goto" && c.value("az").toDouble()==123; }),5000);
        so2r.setRotor2Enabled(false);
    }
    void firstRotorUsesSpotBandOffsetWithoutChangingFocusBand()
    {
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost)); QByteArray received;
        connect(&server,&QTcpServer::newConnection,&server,[&] {
            auto* socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&,socket] {
                while (socket->canReadLine()) { const auto line=socket->readLine(); received+=line; socket->write(line.trimmed()=="p" ? "90\n0\n" : "RPRT 0\n"); }
            });
        });
        app::RotorController rotor({}); QVERIFY(!rotor.pointToBand(123,"2m"));
        rotor.setBand("20m"); rotor.addBandAntenna(); rotor.setBandAntenna(0,"2m","VHF",30);
        rotor.overrideConnection("rotctld","127.0.0.1",server.serverPort()); QTRY_VERIFY_WITH_TIMEOUT(rotor.connected(),5000);
        QVERIFY(rotor.pointToBand(123,"2m","fixture")); QTRY_VERIFY_WITH_TIMEOUT(received.contains("P 93"),5000);
        QVERIFY(rotor.activeAntenna().isEmpty());

        rotor.setFollowDx(true);
        rotor.dxBearing("K1ABC", 220, false);
        QCOMPARE(rotor.dxTarget().value("azimuth").toInt(), 220); // target remains visible
        rotor.dxBearing("K1ABC", 222, false); // later callbook update
        rotor.dxBearing("K1ABC", 223, true);  // same call, now on an unassigned band
        QTRY_VERIFY_WITH_TIMEOUT(received.contains("P 223"), 5000);
        QVERIFY(!received.contains("P 220"));
        QVERIFY(!received.contains("P 222"));
        QVERIFY(rotor.followDx());
        rotor.setFollowDx(false);
    }

    void focusAndRadio2()
    {
        // Un rigctld finto: risponde alla frequenza e al modo.
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        connect(&server, &QTcpServer::newConnection, &server, [&server] {
            QTcpSocket* s = server.nextPendingConnection();
            connect(s, &QTcpSocket::readyRead, s, [s] {
                while (s->canReadLine()) {
                    const QByteArray line = s->readLine().trimmed();
                    if (line == "+f") s->write("get_freq:\nFrequency: 7012300\nRPRT 0\n");
                    else if (line == "+m") s->write("get_mode:\nMode: CW\nPassband: 500\nRPRT 0\n");
                    else s->write("RPRT 0\n");
                }
            });
        });
        app::So2rController so2r({});
        QCOMPARE(so2r.focus(), 1);
        so2r.setAddress(QStringLiteral("127.0.0.1:%1").arg(server.serverPort()));
        so2r.setEnabled(true);
        QVERIFY(!so2r.radio2HasFocus());
        so2r.setFocus(2);
        QVERIFY(so2r.radio2HasFocus());
        QTRY_VERIFY_WITH_TIMEOUT(so2r.radio2Hz() == 7012300, 5000);
        so2r.toggleFocus();
        QCOMPARE(so2r.focus(), 1);
        so2r.setEnabled(false);
        QCOMPARE(so2r.focus(), 1);
    }
};

QTEST_GUILESS_MAIN(TestSo2r)
#include "tst_so2r.moc"
