// DecoDXLog — il rotore: lo stato di DecoRotor e le risposte di rotctld.
#include "core/RotorLink.h"
#include "core/RotorOffsets.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QWebSocket>
#include <QWebSocketServer>
#include <QSignalSpy>
#include <QProcess>
#include <QStandardPaths>
#include <QTest>

using namespace decolog::core;

class TestRotor : public QObject {
    Q_OBJECT

private:
    static QJsonObject json(const char* text)
    {
        return QJsonDocument::fromJson(text).object();
    }

private slots:
    void degreesComeBackInRange()
    {
        QCOMPARE(rotor::normalize(0.0), 0.0);
        QCOMPARE(rotor::normalize(359.5), 359.5);
        QCOMPARE(rotor::normalize(360.0), 0.0);
        QCOMPARE(rotor::normalize(370.0), 10.0);
        QCOMPARE(rotor::normalize(-10.0), 350.0);
        QCOMPARE(rotor::normalize(-370.0), 350.0);
    }
    void rotctldElevationRequiresValidNumber()
    {
        double az=0,el=7; bool available=true;
        QVERIFY(rotor::parsePosition("90\ninvalid\n",&az,&el,&available)); QCOMPARE(az,90.0); QCOMPARE(el,7.0); QVERIFY(!available);
        QVERIFY(rotor::parsePosition("90\n5\n",&az,&el,&available)); QCOMPARE(el,5.0); QVERIFY(available);
        QVERIFY(rotor::parsePosition("90\n",&az,&el,&available)); QVERIFY(!available);
    }

    void extendedRotctldPositionRequiresCompleteSuccessfulFrame()
    {
        double az=7,el=8;
        const QString valid="get_pos:\nAzimuth: 128.40\nElevation: 12.00\nRPRT 0\n";
        QVERIFY(rotor::parseExtendedPosition(valid,&az,&el)); QCOMPARE(az,128.4); QCOMPARE(el,12.0);
        for (const QString& bad : {QString("get_pos:\nAzimuth: 128.40\n"), QString("get_pos:\nAzimuth: 128.40\nElevation: 12.00\n"),
                 QString("get_pos:\nAzimuth: 128.40\nElevation: 12.00\nRPRT -1\n"), QString("get_pos:\nAzimuth: nan\nElevation: 12.00\nRPRT 0\n"),
                 QString("set_pos:\nAzimuth: 128.40\nElevation: 12.00\nRPRT 0\n")}) {
            az=7; el=8; QVERIFY(!rotor::parseExtendedPosition(bad,&az,&el)); QCOMPARE(az,7.0); QCOMPARE(el,8.0);
        }
    }
    void decoRotorState()
    {
        const RotorState s = rotor::parseState(json(
            "{\"type\": \"state\", \"connected\": true, \"port\": \"COM4\","
            " \"model\": \"d_azel\", \"model_label\": \"Control box D - azimut + elevazione\","
            " \"has_az\": true, \"has_el\": true,"
            " \"az\": 128.4, \"az_target\": 130.0, \"az_moving\": true,"
            " \"el\": 12.0, \"el_target\": null, \"el_moving\": false,"
            " \"moving\": true, \"error\": null, \"ts\": 1787141355.85}"));
        QVERIFY(s.connected);
        QVERIFY(s.hasAz);
        QVERIFY(s.hasEl);
        QVERIFY(s.moving);
        QCOMPARE(s.az, 128.4);
        QCOMPARE(s.azTarget, 130.0);
        QCOMPARE(s.el, 12.0);
        // Nessun bersaglio in elevazione: null diventa -1, non 0, che sarebbe
        // una richiesta di puntare all'orizzonte.
        QCOMPARE(s.elTarget, -1.0);
        QCOMPARE(s.port, QStringLiteral("COM4"));
        QCOMPARE(s.model, QStringLiteral("d_azel"));
        QVERIFY(s.error.isEmpty());
    }

    void decoRotorStateWithoutElevation()
    {
        const RotorState s = rotor::parseState(json(
            "{\"connected\": true, \"has_az\": true, \"has_el\": false, \"az\": 300.0,"
            " \"az_target\": null, \"moving\": false}"));
        QVERIFY(s.connected);
        QVERIFY(!s.hasEl);
        QVERIFY(!s.moving);
        QCOMPARE(s.az, 300.0);
        QCOMPARE(s.azTarget, -1.0);
    }

    void rotctldPosition()
    {
        double az = 0.0;
        double el = 0.0;
        QVERIFY(rotor::parsePosition(QStringLiteral("128.40\n12.00\n"), &az, &el));
        QCOMPARE(az, 128.4);
        QCOMPARE(el, 12.0);

        // La forma lunga di "+p".
        az = el = 0.0;
        QVERIFY(rotor::parsePosition(QStringLiteral("Azimuth: 90.00\nElevation: 5.00\n"), &az, &el));
        QCOMPARE(az, 90.0);
        QCOMPARE(el, 5.0);

        // Solo azimut: l'elevazione resta com'era.
        az = 0.0;
        el = 7.0;
        QVERIFY(rotor::parsePosition(QStringLiteral("45.00\n"), &az, &el));
        QCOMPARE(az, 45.0);
        QCOMPARE(el, 7.0);
    }

    // MicroHAM ARCO in GS-232: le due forme della risposta a "C2".
    void gs232Position()
    {
        double az = -1, el = -1;
        bool hasEl = true;
        QVERIFY(rotor::parseGs232Position(QStringLiteral("AZ=123 EL=045"), &az, &el, &hasEl));
        QCOMPARE(az, 123.0);
        QCOMPARE(el, 45.0);
        QVERIFY(hasEl);
        QVERIFY(rotor::parseGs232Position(QStringLiteral("AZ=270"), &az, &el, &hasEl));
        QCOMPARE(az, 270.0);
        QVERIFY(!hasEl);
        QVERIFY(rotor::parseGs232Position(QStringLiteral("+0310+0010"), &az, &el, &hasEl));
        QCOMPARE(az, 310.0);
        QCOMPARE(el, 10.0);
        QVERIFY(hasEl);
        QVERIFY(rotor::parseGs232Position(QStringLiteral("+0090"), &az, &el, &hasEl));
        QCOMPARE(az, 90.0);
        QVERIFY(!hasEl);
        QVERIFY(!rotor::parseGs232Position(QStringLiteral("?>"), &az, &el, &hasEl));
    }

    // La risposta che arriva a pezzi si legge intera: l'indice non passa
    // per un grado sbagliato.
    void arcoReadsWholeLines()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QTcpSocket* peer = nullptr;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] { peer = server.nextPendingConnection(); });

        RotorLink link;
        QList<double> seen;
        QObject::connect(&link, &RotorLink::stateChanged, &link, [&] {
            if (link.state().connected && link.state().updated.isValid())
                seen << link.state().az;
        });
        link.start(RotorLink::Backend::ArcoGs232Tcp, QStringLiteral("127.0.0.1"), server.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(peer != nullptr, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(peer->bytesAvailable() > 0, 5000);
        QVERIFY(peer->readAll().startsWith("C2"));

        peer->write("AZ=1");
        peer->flush();
        QTest::qWait(150);
        QVERIFY(seen.isEmpty());
        peer->write("23 EL=000\r");
        peer->flush();
        QTRY_VERIFY_WITH_TIMEOUT(!seen.isEmpty(), 5000);
        QCOMPARE(seen, QList<double>{123.0});
        link.stop();
    }

    // Un dipolo dei 40 a croce sulla direttiva dei 20: sui 40 il quadrante
    // mostra dove guarda il dipolo, e "punta a 45°" gira il rotore a 315°.
    void antennasPerBand()
    {
        using namespace decolog::core::rotoroffsets;
        const QList<Entry> table = fromJson(QStringLiteral(
            R"([{"band":"40M","antenna":"Dipolo rotativo","offset":90},{"band":"2m","antenna":"Yagi","offset":540}])"));
        QCOMPARE(table.size(), 2);
        QCOMPARE(table.at(0).band, QString("40m"));
        QCOMPARE(table.at(1).offset, 180);   // 540 e' 180
        QVERIFY(forBand(table, QStringLiteral("20m")) == nullptr);
        QCOMPARE(forBand(table, QStringLiteral("40m"))->offset, 90);

        QCOMPARE(antennaAz(10.0, 90), 100.0);
        QCOMPARE(antennaAz(300.0, 90), 30.0);
        QCOMPARE(rotorAz(45.0, 90), 315.0);
        QCOMPARE(rotorAz(antennaAz(123.0, -45), -45), 123.0);
        // Andata e ritorno dalle impostazioni.
        QCOMPARE(fromJson(toJson(table)).at(0).antenna, QString("Dipolo rotativo"));
    }

    void rotctldErrors()
    {
        double az = 0.0;
        double el = 0.0;
        QVERIFY(!rotor::parsePosition(QStringLiteral("RPRT -8\n"), &az, &el));
        QVERIFY(!rotor::parsePosition(QStringLiteral(""), &az, &el));
        QVERIFY(!rotor::parsePosition(QStringLiteral("boh\n"), &az, &el));
        // Niente e' stato toccato.
        QCOMPARE(az, 0.0);
        QCOMPARE(el, 0.0);
    }

    void disconnectedHaltCancelsQueuedTarget()
    {
        for (const bool halt : {false,true}) {
            QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost)); const quint16 port=server.serverPort(); server.close();
            RotorLink link; link.start(RotorLink::Backend::ArcoGs232Tcp,QStringLiteral("127.0.0.1"),port);
            link.goTo(120.0); if (halt) link.halt();
            QVERIFY(server.listen(QHostAddress::LocalHost,port));
            QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(),7000); QTcpSocket* peer=server.nextPendingConnection(); QVERIFY(peer);
            QTest::qWait(300); const QByteArray commands=peer->readAll(); QVERIFY(commands.contains("C2"));
            QCOMPARE(commands.contains("W120"),!halt); link.stop();
        }
    }

    void stoppedLinkDoesNotReplayTargetOnNewConnection()
    {
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost)); RotorLink link;
        link.goTo(120.0); link.stop(); link.start(RotorLink::Backend::ArcoGs232Tcp,QStringLiteral("127.0.0.1"),server.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(),5000); QTcpSocket* peer=server.nextPendingConnection(); QVERIFY(peer);
        QTest::qWait(300); const QByteArray commands=peer->readAll(); QVERIFY(commands.contains("C2")); QVERIFY(!commands.contains("W120")); link.stop();
    }

    void disconnectedParkCancelsQueuedRotctldTarget()
    {
        for (const bool park : {false,true}) {
            QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost)); const quint16 port=server.serverPort(); server.close();
            RotorLink link; link.start(RotorLink::Backend::Rotctld,QStringLiteral("127.0.0.1"),port);
            link.goTo(120.0); if (park) { link.park(); QCOMPARE(link.state().azTarget,-1.0); }
            QVERIFY(server.listen(QHostAddress::LocalHost,port));
            QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(),7000); QTcpSocket* peer=server.nextPendingConnection(); QVERIFY(peer);
            QTest::qWait(300); const QByteArray commands=peer->readAll(); QVERIFY(commands.contains("+p"));
            QCOMPARE(commands.contains("P 120.0"),!park); link.stop();
        }
    }

    void queuedRotctldPointingRetainsElevation()
    {
        for (const bool halt : {false,true}) {
            QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost)); const quint16 port=server.serverPort(); server.close();
            RotorLink link; link.start(RotorLink::Backend::Rotctld,QStringLiteral("127.0.0.1"),port);
            link.goTo(120.0,30.0); if (halt) link.halt(); QVERIFY(server.listen(QHostAddress::LocalHost,port));
            QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(),7000); QTcpSocket* peer=server.nextPendingConnection(); QVERIFY(peer);
            QTest::qWait(300); const QByteArray commands=peer->readAll(); QVERIFY(commands.contains("+p"));
            QCOMPARE(commands.contains("P 120.0 30.0"),!halt); QVERIFY(!commands.contains("P 120.0 0.0")); link.stop();
        }
    }

    void queuedDecoRotorPointingRetainsElevationAndCanBeCancelled()
    {
        for (const bool halt : {false,true}) {
            QWebSocketServer server(QStringLiteral("rotor fixture"),QWebSocketServer::NonSecureMode);
            QVERIFY(server.listen(QHostAddress::LocalHost)); QList<QJsonObject> commands;
            connect(&server,&QWebSocketServer::newConnection,&server,[&] { auto* peer=server.nextPendingConnection();
                connect(peer,&QWebSocket::textMessageReceived,peer,[&](const QString& text) { commands << QJsonDocument::fromJson(text.toUtf8()).object(); }); });
            RotorLink link; link.start(RotorLink::Backend::DecoRotor,QStringLiteral("127.0.0.1"),server.serverPort());
            link.goTo(120.0,30.0); if (halt) link.halt();
            QTRY_VERIFY_WITH_TIMEOUT(commands.size()>=3,5000); QTest::qWait(300);
            QList<QJsonObject> gotos; for (const auto& command : commands) if (command.value("cmd").toString()==QLatin1String("goto")) gotos << command;
            QCOMPARE(gotos.size(),halt?0:1);
            if (!halt) { QCOMPARE(gotos.first().value("az").toDouble(),120.0); QCOMPARE(gotos.first().value("el").toDouble(),30.0); }
            link.stop();
        }
    }

    void extendedRotctldCommandErrorsAreReported()
    {
        for (const bool rejected : {false,true}) {
            QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost)); int commands=0;
            connect(&server,&QTcpServer::newConnection,&server,[&] { auto* peer=server.nextPendingConnection();
                connect(peer,&QTcpSocket::readyRead,peer,[&,peer] { while (peer->canReadLine()) {
                    const QByteArray line=peer->readLine().trimmed();
                    if (line=="+p") peer->write("get_pos:\nAzimuth: 90.00\nElevation: 5.00\nRPRT 0\n");
                    else if (line.startsWith("P ")) { ++commands; peer->write(rejected?"RPRT -8\n":"RPRT 0\n"); }
                } }); });
            RotorLink link; link.start(RotorLink::Backend::Rotctld,QStringLiteral("127.0.0.1"),server.serverPort());
            QTRY_VERIFY_WITH_TIMEOUT(link.state().connected && link.state().hasEl,4000); QSignalSpy notes(&link,&RotorLink::note);
            link.goTo(120.0,30.0); QTRY_COMPARE_WITH_TIMEOUT(commands,1,3000);
            QTest::qWait(250);
            bool warning=false; for (const auto& note : notes) if (note.at(1).toString()==QLatin1String("warning") && note.at(0).toString().contains("RPRT -8")) warning=true;
            QCOMPARE(warning,rejected); QCOMPARE(link.state().azTarget,rejected?-1.0:120.0); link.stop();
        }
    }

    void realHamlibDummyRotorOptIn()
    {
        if (!qEnvironmentVariableIsSet("DECODXLOG_TEST_HAMLIB_DUMMY")) QSKIP("Real Hamlib dummy test not requested");
        const QString binary=QStandardPaths::findExecutable(QStringLiteral("rotctld")); QVERIFY(!binary.isEmpty());
        QTcpServer reserve; QVERIFY(reserve.listen(QHostAddress::LocalHost,0)); const quint16 port=reserve.serverPort(); reserve.close();
        QProcess server; server.setProcessChannelMode(QProcess::MergedChannels);
        server.start(binary,{"-m","1","-T","127.0.0.1","-t",QString::number(port)}); QVERIFY(server.waitForStarted(5000));
        RotorLink link; link.start(RotorLink::Backend::Rotctld,QStringLiteral("127.0.0.1"),port);
        QTRY_VERIFY_WITH_TIMEOUT(link.state().connected && link.state().hasEl,10000);
        link.goTo(5.0,2.0);
        QTRY_VERIFY_WITH_TIMEOUT(qAbs(link.state().az-5.0)<0.2 && qAbs(link.state().el-2.0)<0.2,15000);
        link.goTo(10.0,4.0);
        QTRY_VERIFY_WITH_TIMEOUT(qAbs(link.state().az-10.0)<0.2 && qAbs(link.state().el-4.0)<0.2,15000);
        link.stop(); server.terminate(); if (!server.waitForFinished(3000)) { server.kill(); QVERIFY(server.waitForFinished(3000)); }
    }
    void linkStartsAndStopsWithoutAGateway()
    {
        // Senza nessuno dall'altra parte non deve succedere niente di brutto:
        // il collegamento resta spento e lo stato non e' collegato.
        RotorLink link;
        link.start(RotorLink::Backend::Rotctld, QStringLiteral("127.0.0.1"), 4599);
        QVERIFY(link.running());
        QVERIFY(!link.state().connected);
        link.goTo(120.0);
        link.halt();
        link.park();
        link.stop();
        QVERIFY(!link.running());
    }
};

QTEST_MAIN(TestRotor)
#include "tst_rotor.moc"
