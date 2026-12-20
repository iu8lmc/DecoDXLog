// SO2R: i comandi OTRSP e la radio 2 su un rigctld finto.
#include "app/So2rController.h"
#include "app/RotorController.h"
#include "core/RotorGateway.h"
#include "core/SettingsTransfer.h"

#include <QSettings>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QWebSocketServer>
#include <QWebSocket>
#include <QTimer>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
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

    void importedRotorRequiresExplicitEnableAB()
    {
        using namespace core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QTcpServer local,foreign; QVERIFY(local.listen(QHostAddress::LocalHost,0));
        QVERIFY(foreign.listen(QHostAddress::LocalHost,0));
        QSettings source(dir.filePath("source.ini"),QSettings::IniFormat);
        source.setValue("rotor/backend","rotctld"); source.setValue("rotor/host","127.0.0.1");
        source.setValue("rotor/port",foreign.serverPort()); source.setValue("rotor/enabled",true);
        source.setValue("ui/theme","synthetic-theme");
        QVariantMap portable,device; QString error; const auto document=exportSettings(source);
        QVERIFY2(readSettings(document,&portable,&error),qPrintable(error));
        QVERIFY2(readDeviceSettings(document,&device,&error),qPrintable(error));
        for (const bool includeDevice : {false,true}) {
            QSettings settings; settings.clear();
            settings.setValue("rotor/backend","rotctld"); settings.setValue("rotor/host","127.0.0.1");
            settings.setValue("rotor/port",local.serverPort()); settings.setValue("rotor/enabled",true); settings.sync();
            importSettings(settings,portable); importDeviceSettings(settings,device,includeDevice); settings.sync();
            QCOMPARE(settings.value("ui/theme").toString(),QString("synthetic-theme"));
            app::RotorController rotor({}); rotor.start();
            if (includeDevice) {
                QVERIFY(!rotor.enabled()); QTest::qWait(250);
                QVERIFY(!local.hasPendingConnections()); QVERIFY(!foreign.hasPendingConnections());
                rotor.setEnabled(true);
            } else QVERIFY(rotor.enabled());
            auto& expected=includeDevice ? foreign : local;
            auto& unexpected=includeDevice ? local : foreign;
            QTRY_VERIFY_WITH_TIMEOUT(expected.hasPendingConnections(),3000); QVERIFY(!unexpected.hasPendingConnections());
            auto* connection=expected.nextPendingConnection(); QVERIFY(connection);
            connection->close(); delete connection; rotor.setEnabled(false);
        }
        QSettings().clear();
    }

    void builtinGatewayForwardsExternalRotorCommand()
    {
        auto freePort=[] { QTcpServer s; if (!s.listen(QHostAddress::LocalHost,0)) return 0; return int(s.serverPort()); };
        app::RotorController rotor({}); const int http=freePort(), rotctld=freePort(), ws=freePort(); QVERIFY(http>0 && rotctld>0 && ws>0);
        rotor.setHttpPort(http); rotor.setGatewayRotctldPort(rotctld); rotor.overrideConnection("builtin","sim",ws);
        QVERIFY(rotor.gateway()); QTRY_VERIFY_WITH_TIMEOUT(rotor.gateway()->snapshot().value("connected").toBool(),5000);
        QSignalSpy manual(&rotor,&app::RotorController::manualCommandStarting);
        rotor.gateway()->rotctldLine("p"); QCOMPARE(manual.size(),0);
        QCOMPARE(rotor.gateway()->rotctldLine("P 120 10"),QByteArray("RPRT 0\n")); QCOMPARE(manual.size(),1);
        QSignalSpy external(rotor.gateway(),&core::RotorGateway::externalCommandStarting);
        QTRY_VERIFY_WITH_TIMEOUT(rotor.connected(),5000); rotor.pointTo(45);
        QTRY_VERIFY_WITH_TIMEOUT(rotor.gateway()->snapshot().value("az_target").toDouble()==45,3000);
        QCOMPARE(external.size(),0);
        rotor.setEnabled(false);
    }
    void rotorExtendedPositionHandlesDelayedFragments()
    {
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost)); int extended=0;
        connect(&server,&QTcpServer::newConnection,&server,[&] { auto* socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&,socket] { while (socket->canReadLine()) {
                const auto line=socket->readLine().trimmed();
                if (line=="+p") { ++extended; socket->write("get_pos:\nAzimuth: 90.00\n");
                    QTimer::singleShot(700,socket,[socket] { socket->write("Elevation: 5.00\nRPRT 0\n"); }); }
                else if (line=="p") socket->write("90\n5\n");
                else socket->write("RPRT 0\n");
            } }); });
        app::RotorController rotor({}); rotor.overrideConnection("rotctld","127.0.0.1",server.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(extended>0,3000); QTRY_VERIFY_WITH_TIMEOUT(rotor.state().value("hasEl").toBool(),4000);
        QCOMPARE(rotor.state().value("az").toDouble(),90.0); QCOMPARE(rotor.state().value("el").toDouble(),5.0);
    }
    void rotorExtendedTimeoutInvalidatesAndReconnects()
    {
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost)); int connections=0, polls=0; bool lostElevation=false;
        connect(&server,&QTcpServer::newConnection,&server,[&] { const int session=++connections; auto* socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&,socket,session] { while (socket->canReadLine()) {
                const auto line=socket->readLine().trimmed(); if (line!="+p") { socket->write("RPRT 0\n"); continue; }
                ++polls;
                if (session==1 && polls>1) socket->write("get_pos:\nAzimuth: 180.00\n");
                else socket->write(session==1 ? "get_pos:\nAzimuth: 90.00\nElevation: 5.00\nRPRT 0\n" : "get_pos:\nAzimuth: 90.00\nElevation: 6.00\nRPRT 0\n");
            } }); });
        app::RotorController rotor({}); connect(&rotor,&app::RotorController::stateChanged,&rotor,[&] { if (polls>1 && !rotor.state().value("hasEl").toBool()) lostElevation=true; });
        rotor.overrideConnection("rotctld","127.0.0.1",server.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(rotor.state().value("hasEl").toBool(),4000);
        QTRY_VERIFY_WITH_TIMEOUT(lostElevation && connections>=2 && rotor.state().value("hasEl").toBool() && rotor.state().value("el").toDouble()==6,12000);
        QCOMPARE(rotor.state().value("az").toDouble(),90.0);
    }
    void rotorExtendedFallbackWhenProbeIgnored()
    {
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost)); int connections=0, legacy=0;
        connect(&server,&QTcpServer::newConnection,&server,[&] { ++connections; auto* socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&,socket] { while (socket->canReadLine()) {
                const auto line=socket->readLine().trimmed(); if (line=="p") { ++legacy; socket->write("90\n5\n"); }
            } }); });
        app::RotorController rotor({}); rotor.overrideConnection("rotctld","127.0.0.1",server.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(connections>=2 && legacy>0 && rotor.state().value("hasEl").toBool(),5000);
        QCOMPARE(rotor.state().value("az").toDouble(),90.0); QCOMPARE(rotor.state().value("el").toDouble(),5.0);
    }
    void rotorExtendedRealHamlibDummy()
    {
        const QString executable=QStandardPaths::findExecutable("rotctld"); if (executable.isEmpty()) QSKIP("rotctld not installed");
        QTcpServer port; QVERIFY(port.listen(QHostAddress::LocalHost)); const auto number=port.serverPort(); port.close();
        QProcess process; process.start(executable,{"-m","1","-T","127.0.0.1","-t",QString::number(number)}); QVERIFY(process.waitForStarted(5000));
        app::RotorController rotor({}); rotor.overrideConnection("rotctld","127.0.0.1",number);
        QTRY_VERIFY_WITH_TIMEOUT(rotor.connected() && rotor.state().value("hasEl").toBool(),8000);
        rotor.gotoPosition(12,5); QTRY_VERIFY_WITH_TIMEOUT(qAbs(rotor.state().value("az").toDouble()-12)<0.2 && qAbs(rotor.state().value("el").toDouble()-5)<0.2,12000);
        rotor.setEnabled(false); process.terminate(); if (!process.waitForFinished(3000)) { process.kill(); QVERIFY(process.waitForFinished(3000)); }
    }
    void rotorCombinedAzimuthElevation()
    {
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost)); QByteArray received;
        connect(&server,&QTcpServer::newConnection,&server,[&] { auto* socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&,socket] { while (socket->canReadLine()) { const auto line=socket->readLine(); received+=line; if (line.trimmed()=="p") socket->write("90\n5\n"); else socket->write("RPRT 0\n"); } }); });
        app::RotorController rotor({}); rotor.overrideConnection("rotctld","127.0.0.1",server.serverPort()); QTRY_VERIFY_WITH_TIMEOUT(rotor.connected(),5000);
        rotor.gotoPosition(123,35); QTRY_VERIFY_WITH_TIMEOUT(received.contains("P 123.0 35.0"),3000);
        received.clear(); rotor.gotoPosition(125,-1); QTRY_VERIFY_WITH_TIMEOUT(received.contains("P 125.0 5.0"),3000);
    }
    void rotorInvalidPositionClearsElevationCapability()
    {
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost)); int polls=0;
        connect(&server,&QTcpServer::newConnection,&server,[&] { auto* socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&,socket] { while (socket->canReadLine()) { const auto line=socket->readLine();
                if (line.trimmed()=="p") { ++polls; socket->write(polls==1 ? "90\n5\n" : "invalid\ninvalid\n"); } else socket->write("RPRT 0\n"); } }); });
        app::RotorController rotor({}); rotor.overrideConnection("rotctld","127.0.0.1",server.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(rotor.state().value("hasEl").toBool(),3000);
        QTRY_VERIFY_WITH_TIMEOUT(polls>=2 && !rotor.state().value("hasEl").toBool(),4000);
    }
    void rotorSilentPeerExpiresElevationCapability()
    {
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost)); int polls=0; bool respond=false;
        connect(&server,&QTcpServer::newConnection,&server,[&] { auto* socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&,socket] { while (socket->canReadLine()) { const auto line=socket->readLine();
                if (line.trimmed()=="p") { ++polls; if (polls==1 || respond) socket->write("90\n5\n"); } else socket->write("RPRT 0\n"); } }); });
        app::RotorController rotor({}); rotor.overrideConnection("rotctld","127.0.0.1",server.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(rotor.state().value("hasEl").toBool(),3000);
        QTRY_VERIFY_WITH_TIMEOUT(polls>=3 && !rotor.state().value("hasEl").toBool(),6000);
        QVERIFY(rotor.connected()); respond=true; QTRY_VERIFY_WITH_TIMEOUT(rotor.state().value("hasEl").toBool(),3000);
    }
    void satellitePointingHonoursReportedRotorLimits()
    {
        QWebSocketServer server("fixture",QWebSocketServer::NonSecureMode); QVERIFY(server.listen(QHostAddress::LocalHost)); QList<QJsonObject> commands;
        connect(&server,&QWebSocketServer::newConnection,&server,[&] { auto* socket=server.nextPendingConnection();
            connect(socket,&QWebSocket::textMessageReceived,socket,[&,socket](const QString& text) { const auto command=QJsonDocument::fromJson(text.toUtf8()).object(); commands << command;
                if (command.value("cmd")=="state") socket->sendTextMessage("{\"type\":\"state\",\"connected\":true,\"has_az\":true,\"has_el\":true,\"az\":90,\"el\":20}");
                if (command.value("cmd")=="config") socket->sendTextMessage("{\"type\":\"ack\",\"cmd\":\"config\",\"config\":{\"limits\":{\"az_min\":0,\"az_max\":180,\"el_min\":10,\"el_max\":50}}}"); }); });
        app::RotorController rotor({}); rotor.setBand("2m"); rotor.addBandAntenna(); rotor.setBandAntenna(0,"2m","VHF",30);
        rotor.overrideConnection("decorotor","127.0.0.1",server.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(rotor.connected() && rotor.state().value("hasConfig").toBool(),5000);
        QVERIFY(!rotor.pointSatellite(211,30)); QVERIFY(!rotor.pointSatellite(120,60));
        QVERIFY(rotor.pointSatellite(120,30)); QTRY_VERIFY_WITH_TIMEOUT(std::any_of(commands.cbegin(),commands.cend(),[](const auto& c) { return c.value("cmd")=="goto" && c.value("az").toDouble()==90 && c.value("el").toDouble()==30; }),5000);
        QCOMPARE(std::count_if(commands.cbegin(),commands.cend(),[](const auto& c) { return c.value("cmd")=="goto"; }),1);
        rotor.removeBandAntenna(0);
    }
    void satellitePointingRejectsGatewayErrorsEvenWithoutMessage()
    {
        for (const bool empty : {false,true}) {
            QWebSocketServer server("fixture",QWebSocketServer::NonSecureMode); QVERIFY(server.listen(QHostAddress::LocalHost)); int moves=0;
            connect(&server,&QWebSocketServer::newConnection,&server,[&] { auto* socket=server.nextPendingConnection();
                connect(socket,&QWebSocket::textMessageReceived,socket,[&,socket](const QString& text) {
                    const auto cmd=QJsonDocument::fromJson(text.toUtf8()).object().value("cmd").toString();
                    if (cmd=="state") socket->sendTextMessage("{\"type\":\"state\",\"connected\":true,\"has_az\":true,\"has_el\":true,\"az\":90,\"el\":5}");
                    if (cmd=="goto") { ++moves; socket->sendTextMessage(empty ? "{\"type\":\"error\",\"message\":\"\"}" : "{\"type\":\"error\",\"message\":\"motor fault\"}"); }
                }); });
            app::RotorController rotor({}); rotor.overrideConnection("decorotor","127.0.0.1",server.serverPort());
            QTRY_VERIFY_WITH_TIMEOUT(rotor.connected() && rotor.state().value("hasEl").toBool(),5000);
            QVERIFY(rotor.pointSatellite(120,30)); QTRY_COMPARE_WITH_TIMEOUT(moves,1,3000);
            QTRY_VERIFY_WITH_TIMEOUT(!rotor.state().value("error").toString().isEmpty(),3000);
            QVERIFY(!rotor.pointSatellite(130,35)); QCOMPARE(moves,1);
        }
    }

    void rotorCombinedDecoRotorAndOffset()
    {
        QWebSocketServer server("fixture",QWebSocketServer::NonSecureMode); QVERIFY(server.listen(QHostAddress::LocalHost)); QList<QJsonObject> commands;
        connect(&server,&QWebSocketServer::newConnection,&server,[&] { auto* socket=server.nextPendingConnection();
            connect(socket,&QWebSocket::textMessageReceived,socket,[&,socket](const QString& text) { const auto command=QJsonDocument::fromJson(text.toUtf8()).object(); commands << command;
                if (command.value("cmd")=="state") socket->sendTextMessage("{\"type\":\"state\",\"connected\":true,\"has_az\":true,\"has_el\":true,\"az\":90,\"el\":5}"); }); });
        app::RotorController rotor({}); rotor.setBand("2m"); rotor.addBandAntenna(); rotor.setBandAntenna(0,"2m","VHF",30);
        rotor.overrideConnection("decorotor","127.0.0.1",server.serverPort()); QTRY_VERIFY_WITH_TIMEOUT(rotor.connected(),5000); rotor.gotoPosition(123,35);
        QTRY_VERIFY_WITH_TIMEOUT(std::any_of(commands.cbegin(),commands.cend(),[](const auto& c) { return c.value("cmd")=="goto" && c.value("az").toDouble()==93 && c.value("el").toDouble()==35; }),5000);
        rotor.removeBandAntenna(0);
    }
    void arcoDoesNotSilentlyDiscardElevation()
    {
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost)); QByteArray received;
        connect(&server,&QTcpServer::newConnection,&server,[&] { auto* socket=server.nextPendingConnection(); connect(socket,&QTcpSocket::readyRead,socket,[&,socket] { received+=socket->readAll(); }); });
        app::RotorController rotor({}); rotor.overrideConnection("arco","127.0.0.1",server.serverPort()); QTRY_VERIFY_WITH_TIMEOUT(rotor.connected(),5000);
        received.clear(); rotor.gotoPosition(123,35); QTest::qWait(250); QVERIFY(!received.contains("W123"));
        rotor.gotoPosition(123,-1); QTRY_VERIFY_WITH_TIMEOUT(received.contains("W123"),5000);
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
