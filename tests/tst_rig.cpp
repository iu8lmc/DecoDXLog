// La radio via rigctld: si parla col demone di Hamlib, e qui c'e' un finto
// rigctld che risponde come quello vero (protocollo esteso, "+f" → "get_freq:
// / Frequency: … / RPRT 0"), cosi' la prova non ha bisogno di una radio.
#include "core/RigControl.h"
#include "core/CatShare.h"
#include "core/Modes.h"

#include <QSignalSpy>
#include <QElapsedTimer>
#include <QProcess>
#include <QFileInfo>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>

using namespace decolog::core;

namespace {

class FakeRigctld : public QTcpServer {
public:
    QStringList received;
    QStringList rawReceived; // retain significant trailing spaces in Morse payloads
    qint64 frequency{14074000};
    QString mode{"CW"};
    int keyspd{22};
    bool morseWorks{true};
    // Il codice d'errore di un CW rifiutato: -1 (EINVAL, rifiutato quel
    // testo) o -11 (ENAVAIL, la radio non manipola).
    int morseError{-1};
    bool stopWorks{true};
    int stopError{-11};
    int connections{0};
    int replyDelayMs{0};
    bool failFrequencyWrite{false};
    QList<qint64> settlingFrequencies;
    bool simulatedPttState{false};
    bool simulatedPttEnabled{false};
    bool simulatedPttDelayed{false};
    int repliesLostOnDisconnect{0};
    // Il ponte CAT di Decodium risponde col valore e basta: niente eco del
    // comando, niente RPRT. DecoDXLog deve capire anche quello.
    bool plainAnswers{false};
    QString pttReply;
    QStringList pttReplies;
    QString pttOnReply;
    QStringList pttOffReplies;
    QStringList omit;
    QByteArray heldReply;
    QPointer<QTcpSocket> heldSocket;
    QString holdNext;
    QByteArray prefix;
    QByteArray suffix;
    bool labelledSpeed{false};
    // Split, VFO, RIT e XIT; una radio senza RIT risponde -11.
    bool split{false};
    qint64 txFrequency{0};
    QString vfo{"VFOA"};
    int rit{0};
    int xit{0};
    bool hasRit{true};
    // Il ponte di Decodium: "S" lo accetta e non lo fa; lo split lo accende e
    // lo spegne la frequenza TX ("I"), ma solo se in Decodium lo split non e'
    // "nessuno".
    bool bridgeSplits{false};
    // Decodium in split "Impianto"/"Simula": prende la frequenza TX e poi se
    // la rifa' da se' per l'FT8 (qui: 1 kHz sotto la ricezione).
    bool bridgeOverridesTx{false};

    FakeRigctld()
    {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket* s = nextPendingConnection()) {
                ++connections;
                connect(s, &QTcpSocket::readyRead, s, [this, s] {
                    while (s->canReadLine()) {
                        QString raw = QString::fromUtf8(s->readLine());
                        raw.chop(1); // LF only: trailing spaces are part of send_morse
                        rawReceived << raw;
                        const QString line = raw.trimmed();
                        received << line;
                        if (omit.removeOne(line))
                            continue;
                        const QByteArray reply = prefix + answer(raw).toUtf8() + suffix;
                        prefix.clear();
                        suffix.clear();
                        if (simulatedPttEnabled && simulatedPttDelayed && simulatedPttState && line == QLatin1String("+t")) {
                            simulatedPttDelayed = false;
                            const QPointer<QTcpSocket> socket(s);
                            QTimer::singleShot(450, this, [socket, reply] { if (socket) socket->write(reply); });
                        } else if (!holdNext.isEmpty() && line == holdNext) {
                            holdNext.clear();
                            heldReply = reply;
                            heldSocket = s;
                        } else if (replyDelayMs == 0) {
                            s->write(reply);
                        } else {
                            const QPointer<QTcpSocket> socket(s);
                            QTimer::singleShot(replyDelayMs, this, [this, socket, reply] {
                                if (socket && socket->state() == QAbstractSocket::ConnectedState)
                                    socket->write(reply);
                                else
                                    ++repliesLostOnDisconnect;
                            });
                        }
                    }
                });
                connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });
        listen(QHostAddress::LocalHost);
    }

    QString answer(const QString& line)
    {
        const QString cmd = line.startsWith(QLatin1Char('+')) ? line.mid(1) : line;
        if (simulatedPttEnabled && cmd.startsWith(QLatin1String("T ")))
            simulatedPttState = cmd.mid(2).trimmed().toInt() != 0;
        if (simulatedPttEnabled && cmd == QLatin1String("t"))
            return QStringLiteral("get_ptt:\nPTT: %1\nRPRT 0\n").arg(simulatedPttState ? 1 : 0);
        if (cmd == QLatin1String("t"))
            return pttReplies.isEmpty() ? pttReply : pttReplies.takeFirst();
        if (plainAnswers) {
            if (cmd == QLatin1String("f"))
                return QStringLiteral("%1\n").arg(frequency);
            if (cmd == QLatin1String("m"))
                return QStringLiteral("%1\n3000\n").arg(mode);
            if (cmd == QLatin1String("l KEYSPD"))
                return QStringLiteral("%1\n").arg(keyspd);
            if (cmd.startsWith(QLatin1String("b ")))
                return QStringLiteral("RPRT -11\n");
            if (cmd == QLatin1String("s"))
                return QStringLiteral("%1\nVFOB\n").arg(split ? 1 : 0);
            if (cmd == QLatin1String("i"))
                return QStringLiteral("%1\n").arg(txFrequency);
            if (cmd.startsWith(QLatin1String("I ")) && bridgeSplits) {
                txFrequency = cmd.mid(2).toLongLong();
                split = txFrequency > 0;
                if (split && bridgeOverridesTx)
                    txFrequency = frequency - 1000;
            }
            return QStringLiteral("RPRT 0\n");
        }
        if (cmd == QLatin1String("f"))
            return QStringLiteral("get_freq:\nFrequency: %1\nRPRT 0\n")
                .arg(settlingFrequencies.isEmpty() ? frequency : settlingFrequencies.takeFirst());
        if (cmd == QLatin1String("m"))
            return QStringLiteral("get_mode:\nMode: %1\nPassband: 500\nRPRT 0\n").arg(mode);
        if (cmd == QLatin1String("l KEYSPD"))
            return labelledSpeed
                ? QStringLiteral("get_level: KEYSPD\nLevel Value: %1.000000\nRPRT 0\n").arg(keyspd)
                : QStringLiteral("get_level: KEYSPD\n%1\nRPRT 0\n").arg(keyspd);
        if (cmd == QLatin1String("\\get_powerstat"))
            return QStringLiteral("get_powerstat:\nPower Status: 1\nRPRT 0\n");
        if (cmd == QLatin1String("l RFPOWER_METER_WATTS"))
            return QStringLiteral("get_level: RFPOWER_METER_WATTS\n4.75\nRPRT 0\n");
        if (cmd == QLatin1String("u TUNER"))
            return QStringLiteral("get_func: TUNER\n1\nRPRT 0\n");
        if (cmd == QLatin1String("l SWR"))
            return QStringLiteral("get_level: SWR\n1.2\nRPRT 0\n");
        if (cmd == QLatin1String("l ALC"))
            return QStringLiteral("get_level: ALC\n0.25\nRPRT 0\n");
        if (cmd == QLatin1String("T 0") && !pttOffReplies.isEmpty())
            return pttOffReplies.takeFirst();
        if (cmd == QLatin1String("T 1") && !pttOnReply.isEmpty())
            return pttOnReply;
        if (cmd.startsWith(QLatin1String("T ")))
            return QStringLiteral("set_ptt: %1\nRPRT 0\n").arg(cmd.mid(2));
        if (cmd.startsWith(QLatin1String("F "))) {
            if (failFrequencyWrite)
                return QStringLiteral("set_freq:\nRPRT -5\n");
            frequency = cmd.mid(2).toLongLong();
            return QStringLiteral("set_freq: %1\nRPRT 0\n").arg(frequency);
        }
        if (cmd.startsWith(QLatin1String("M "))) {
            mode = cmd.section(QLatin1Char(' '), 1, 1);
            return QStringLiteral("set_mode: %1\nRPRT 0\n").arg(mode);
        }
        if (cmd.startsWith(QLatin1String("L KEYSPD "))) {
            keyspd = cmd.section(QLatin1Char(' '), 2, 2).toInt();
            return QStringLiteral("set_level: KEYSPD %1\nRPRT 0\n").arg(keyspd);
        }
        if (cmd == QLatin1String("s"))
            return QStringLiteral("get_split_vfo:\nSplit: %1\nTX VFO: VFOB\nRPRT 0\n").arg(split ? 1 : 0);
        if (cmd.startsWith(QLatin1String("S "))) {
            split = cmd.section(QLatin1Char(' '), 1, 1) == QLatin1String("1");
            return QStringLiteral("set_split_vfo:\nRPRT 0\n");
        }
        if (cmd == QLatin1String("i"))
            return QStringLiteral("get_split_freq:\nTX Frequency: %1\nRPRT 0\n").arg(txFrequency);
        if (cmd.startsWith(QLatin1String("I "))) {
            txFrequency = cmd.mid(2).toLongLong();
            return QStringLiteral("set_split_freq:\nRPRT 0\n");
        }
        if (cmd == QLatin1String("v"))
            return QStringLiteral("get_vfo:\nVFO: %1\nRPRT 0\n").arg(vfo);
        if (cmd.startsWith(QLatin1String("V "))) {
            vfo = cmd.mid(2);
            return QStringLiteral("set_vfo:\nRPRT 0\n");
        }
        if (cmd == QLatin1String("j") || cmd.startsWith(QLatin1String("J "))) {
            if (!hasRit)
                return QStringLiteral("RPRT -11\n");
            if (cmd.startsWith(QLatin1String("J "))) {
                rit = cmd.mid(2).toInt();
                return QStringLiteral("set_rit: %1\nRPRT 0\n").arg(rit);
            }
            return QStringLiteral("get_rit:\nRIT: %1\nRPRT 0\n").arg(rit);
        }
        if (cmd == QLatin1String("z"))
            return QStringLiteral("get_xit:\nXIT: %1\nRPRT 0\n").arg(xit);
        if (cmd.startsWith(QLatin1String("Z "))) {
            xit = cmd.mid(2).toInt();
            return QStringLiteral("set_xit:\nRPRT 0\n");
        }
        if (cmd.startsWith(QLatin1String("b ")))
            return QStringLiteral("send_morse: %1\nRPRT %2\n").arg(cmd.mid(2)).arg(morseWorks ? 0 : morseError);
        if (cmd.contains(QLatin1String("stop_morse")))
            return QStringLiteral("stop_morse:\nRPRT %1\n").arg(stopWorks ? 0 : stopError);
        return QStringLiteral("%1:\nRPRT 0\n").arg(cmd);
    }
};

} // namespace

// QTRY_* sleeps in steps of up to 50 ms. Here the client, CatShare and
// rigctld share the same event loop and each turn would eat the TX budget.
static QByteArray repliesFrom(QTcpSocket& client, int lines, int timeoutMs = 600)
{
    QDeadlineTimer deadline(timeoutMs);
    QByteArray result;
    do {
        result += client.readAll();
        if (result.count('\n') >= lines)
            break;
        QTest::qWait(1);
    } while (!deadline.hasExpired());
    return result;
}

class TestRig : public QObject {
    Q_OBJECT

private slots:
    void kenwoodDataPttAB()
    {
        FakeRigctld server; server.simulatedPttEnabled = true;
        RigControl rig; rig.setRigModel(2031); rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_COMPARE(rig.vfo(), QString("VFOA"));
        server.received.clear();
        rig.setPtt(true); QTRY_VERIFY(server.received.contains("+T 1"));
        rig.setPtt(false); QTRY_VERIFY(server.received.contains("+T 0"));
        server.received.clear(); rig.setDataPtt(true);
        rig.setPtt(true); QTRY_VERIFY(server.received.contains("+T 3"));
        rig.setPtt(false); QTRY_VERIFY(server.received.contains("+T 0"));
        server.received.clear();
        CatShare share; share.setRigProvider([&] { return &rig; });
        QVERIFY(share.configure(true, 0, true, true));
        QTcpSocket client; client.connectToHost("127.0.0.1", share.findChild<QTcpServer*>()->serverPort());
        QVERIFY(client.waitForConnected(1000));
        client.write("T 1\n"); QCOMPARE(repliesFrom(client, 1, 1500), QByteArray("RPRT 0\n"));
        QVERIFY(server.received.contains("+T 3"));
        client.write("T 0\n"); QCOMPARE(repliesFrom(client, 1, 1500), QByteArray("RPRT 0\n"));
        QVERIFY(!server.simulatedPttState);
    }
    void sharedPttAudioSourceAB_data()
    {
        QTest::addColumn<bool>("dataProfile");
        QTest::addColumn<int>("requested");
        QTest::addColumn<int>("forwarded");
        QTest::newRow("default-generic") << false << 1 << 1;
        QTest::newRow("data-generic") << true << 1 << 3;
        QTest::newRow("default-mic") << false << 2 << 2;
        QTest::newRow("data-mic") << true << 2 << 2;
        QTest::newRow("default-data") << false << 3 << 3;
        QTest::newRow("data-data") << true << 3 << 3;
    }
    void sharedPttAudioSourceAB()
    {
        QFETCH(bool, dataProfile);
        QFETCH(int, requested);
        QFETCH(int, forwarded);
        FakeRigctld server; server.simulatedPttEnabled = true;
        RigControl rig; rig.setRigModel(2031); rig.setDataPtt(dataProfile);
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_COMPARE(rig.vfo(), QString("VFOA"));
        CatShare share; share.setRigProvider([&] { return &rig; });
        QVERIFY(share.configure(true, 0, true, true));
        QTcpSocket client; client.connectToHost("127.0.0.1", share.findChild<QTcpServer*>()->serverPort());
        QVERIFY(client.waitForConnected(1000));
        server.received.clear();
        client.write(QByteArray("T ") + QByteArray::number(requested) + '\n');
        QCOMPARE(repliesFrom(client, 1, 1500), QByteArray("RPRT 0\n"));
        QVERIFY(server.received.contains(QStringLiteral("+T %1").arg(forwarded)));
        QVERIFY(server.simulatedPttState);
        client.write("T 0\n");
        QCOMPARE(repliesFrom(client, 1, 1500), QByteArray("RPRT 0\n"));
        QVERIFY(!server.simulatedPttState);
    }
    void jtdxMicDataCapabilityAB_data()
    {
        QTest::addColumn<int>("model");
        QTest::addColumn<bool>("dataProfile");
        QTest::addColumn<QString>("expectedCapability");
        QTest::addColumn<QString>("expectedCommand");
        QTest::newRow("ts590-standard") << 2031 << false << "0x1" << "+T 1";
        QTest::newRow("ts590-data") << 2031 << true << "0x5" << "+T 3";
        QTest::newRow("other-model") << 3073 << false << "0x1" << "+T 1";
    }
    void sharedPttCapabilityChangesWithRadioProfile()
    {
        FakeRigctld server;
        RigControl rig; rig.setRigModel(2031); rig.setDataPtt(true);
        CatShare share; share.setRigProvider([&] { return &rig; });
        QVERIFY(share.dumpState().contains("ptt_type=0x1\n")); // no backend yet
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_COMPARE(rig.vfo(), QString("VFOA"));
        QVERIFY(share.dumpState().contains("ptt_type=0x5\n"));
        rig.setDataPtt(false);
        QVERIFY(share.dumpState().contains("ptt_type=0x1\n"));
        rig.setDataPtt(true);
        rig.setRigModel(3073);
        QVERIFY(share.dumpState().contains("ptt_type=0x1\n"));
        rig.setRigModel(2031);
        QVERIFY(share.dumpState().contains("ptt_type=0x5\n"));
        rig.disconnectFromRig();
        QVERIFY(share.dumpState().contains("ptt_type=0x1\n"));
    }
    void jtdxMicDataCapabilityAB()
    {
        QFETCH(int, model);
        QFETCH(bool, dataProfile);
        QFETCH(QString, expectedCapability);
        QFETCH(QString, expectedCommand);
        const QString tool = QStringLiteral("/Applications/jtdx.app/Contents/MacOS/rigctl-jtdx");
        if (!QFileInfo::exists(tool)) QSKIP("JTDX rigctl is not installed");
        FakeRigctld server; server.simulatedPttEnabled = true;
        RigControl rig; rig.setRigModel(model); rig.setDataPtt(dataProfile);
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_COMPARE(rig.vfo(), QString("VFOA"));
        CatShare share; share.setRigProvider([&] { return &rig; });
        QVERIFY(share.configure(true, 0, true, true));
        QVERIFY(share.dumpState().contains(QStringLiteral("ptt_type=%1\n").arg(expectedCapability)));
        QProcess client;
        client.setProgram(tool);
        client.setArguments({"-m", "2", "-r", QString("127.0.0.1:%1").arg(share.findChild<QTcpServer*>()->serverPort())});
        client.start();
        QVERIFY(client.waitForStarted(3000));
        server.received.clear();
        client.write("T 3\n");
        QTRY_VERIFY_WITH_TIMEOUT(server.received.contains(expectedCommand), 5000);
        client.write("T 0\nq\n");
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), QProcess::NotRunning, 5000);
        QCOMPARE(client.exitCode(), 0);
        QVERIFY(server.received.contains("+T 0"));
    }
    void jtdxHamlibNetPttStaysOn_data()
    {
        QTest::addColumn<int>("readbackCase");
        QTest::addColumn<QString>("tool");
        const QString jtdx = QStringLiteral("/Applications/jtdx.app/Contents/MacOS/rigctl-jtdx");
        const QString decodiumHamlib = QStringLiteral("/opt/homebrew/bin/rigctl");
        QTest::newRow("JTDX immediate") << 0 << jtdx;
        QTest::newRow("JTDX delayed 450ms") << 1 << jtdx;
        QTest::newRow("JTDX missing") << 2 << jtdx;
        QTest::newRow("Decodium Hamlib immediate") << 0 << decodiumHamlib;
        QTest::newRow("Decodium Hamlib delayed 450ms") << 1 << decodiumHamlib;
        QTest::newRow("Decodium Hamlib missing") << 2 << decodiumHamlib;
    }
    void sharedPttLatencyAB_data()
    {
        QTest::addColumn<bool>("delayed");
        QTest::newRow("immediate") << false;
        QTest::newRow("delayed 450ms") << true;
    }
    void sharedPttLatencyAB()
    {
        QFETCH(bool, delayed);
        FakeRigctld server;
        RigControl rig;
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_COMPARE(rig.vfo(), QString("VFOA"));
        CatShare share;
        share.setRigProvider([&] { return &rig; });
        QVERIFY(share.configure(true, 0, true, true));
        server.simulatedPttEnabled = true;
        server.simulatedPttDelayed = delayed;
        QTcpSocket client;
        client.connectToHost("127.0.0.1", share.findChild<QTcpServer*>()->serverPort());
        QVERIFY(client.waitForConnected(1000));
        QElapsedTimer timer; timer.start();
        client.write("T 1\n");
        QCOMPARE(repliesFrom(client, 1, 1500), QByteArray("RPRT 0\n"));
        const qint64 elapsed = timer.elapsed();
        if (delayed) QVERIFY2(elapsed >= 400, qPrintable(QString::number(elapsed)));
        else QVERIFY2(elapsed < 300, qPrintable(QString::number(elapsed)));
        qInfo("PTT acknowledgement: %lld ms", static_cast<long long>(elapsed));
        client.write("T 0\n");
        QCOMPARE(repliesFrom(client, 1, 1000), QByteArray("RPRT 0\n"));
    }
    void jtdxHamlibNetPttStaysOn()
    {
        QFETCH(int, readbackCase);
        QFETCH(QString, tool);
        if (!QFileInfo::exists(tool)) QSKIP("Selected rigctl is not installed");
        FakeRigctld server;
        RigControl rig;
        QSignalSpy failures(&rig, &RigControl::failed);
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_COMPARE(rig.vfo(), QString("VFOA"));
        CatShare share;
        share.setRigProvider([&] { return &rig; });
        QVERIFY(share.configure(true, 0, true, true));
        server.simulatedPttEnabled = true;
        server.received.clear();
        if (readbackCase == 1) server.simulatedPttDelayed = true;
        if (readbackCase == 2) server.holdNext = "+t";
        QProcess client;
        client.setProgram(tool);
        client.setArguments({"-m", "2", "-r", QString("127.0.0.1:%1").arg(share.findChild<QTcpServer*>()->serverPort())});
        client.start();
        QVERIFY(client.waitForStarted(3000));
        // Fake It: the digital client retunes before asserting PTT.
        client.write("F 14075000\nT 1\n");
        QTRY_VERIFY_WITH_TIMEOUT(server.received.contains("+T 1"), 5000);
        if (readbackCase == 2) {
            QTRY_VERIFY_WITH_TIMEOUT(server.received.contains("+T 0"), 1500);
            QVERIFY(!failures.isEmpty());
        } else {
            QCOMPARE(server.frequency, 14075000LL);
            QTest::qWait(200); // WSJT-X TX delay
            client.write("t\n");
            QTest::qWait(2000);
            QVERIFY2(client.state() == QProcess::Running, client.readAllStandardError().constData());
            QVERIFY(!server.received.contains("+T 0"));
            QVERIFY(failures.isEmpty());
            server.pttReply = "get_ptt:\nPTT: 0\nRPRT 0\n";
            client.write("T 0\n");
            QTRY_VERIFY_WITH_TIMEOUT(server.received.contains("+T 0"), 3000);
        }
        client.write("q\n");
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), QProcess::NotRunning, 3000);
    }
    void sharedPttReply_data()
    {
        QTest::addColumn<QString>("onReply");
        QTest::addColumn<QString>("feedback");
        QTest::addColumn<bool>("readback");
        QTest::addColumn<bool>("success");
        const QString tx = QStringLiteral("get_ptt:\nPTT: 1\nRPRT 0\n");
        QTest::newRow("TX") << QString() << tx << true << true;
        QTest::newRow("RX") << QString() << QString("get_ptt:\nPTT: 0\nRPRT 0\n") << true << false;
        QTest::newRow("rejected") << QString("set_ptt: 1\nRPRT -5\n") << tx << true << false;
        QTest::newRow("wrong-ack") << QString("set_ptt: 0\nRPRT 0\n") << tx << true << false;
        QTest::newRow("missing-label") << QString("RPRT 0\n") << tx << true << false;
        QTest::newRow("timeout") << QString() << QString() << true << false;
        QTest::newRow("invalid") << QString() << QString("get_ptt:\nPTT: ???\nRPRT 0\n") << true << false;
        QTest::newRow("RTS-DTR") << QString() << QString() << false << true;
        QTest::newRow("no-get") << QString() << QString("get_ptt:\nRPRT -11\n") << true << true;
    }

    void sharedPttReply()
    {
        QFETCH(QString, onReply);
        QFETCH(QString, feedback);
        QFETCH(bool, readback);
        QFETCH(bool, success);
        FakeRigctld server;
        RigControl rig;
        rig.setPttReadbackAvailable(readback);
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_COMPARE(rig.vfo(), QString("VFOA"));
        CatShare share;
        share.setRigProvider([&] { return &rig; });
        QVERIFY(share.configure(true, 0, true, true));
        QTcpSocket client;
        client.connectToHost("127.0.0.1", share.findChild<QTcpServer*>()->serverPort());
        QVERIFY(client.waitForConnected(1000));
        server.received.clear();
        server.pttOnReply = onReply;
        server.pttReply = feedback;
        server.holdNext = "+f";
        client.write("T 1\nf\n");
        QDeadlineTimer waitForRead(150);
        while (!server.heldSocket && !waitForRead.hasExpired())
            QTest::qWait(1);
        QVERIFY(server.heldSocket);
        QCOMPARE(client.bytesAvailable(), 0);
        server.heldSocket->write(server.heldReply);
        QByteArray result = repliesFrom(client, 2, 1200);
        QCOMPARE(result, success ? QByteArray("RPRT 0\n14074000\n") : QByteArray("RPRT -9\n14074000\n"));
        QCOMPARE(server.received.mid(0, 2), QStringList({"+f", "+T 1"}));
        // OFF also has its own readback. Only the third command can
        // confirm the original key-up.
        QCOMPARE(server.received.value(2) == QLatin1String("+t"), readback && onReply.isEmpty());
        if (success) {
            QVERIFY(!server.received.contains("+T 0"));
            client.write("T 0\n");
        }
        QTRY_VERIFY_WITH_TIMEOUT(server.received.contains("+T 0"), 200);
    }

    void sharedPttVerifiesRequestedFrequency()
    {
        FakeRigctld server;
        RigControl rig;
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_COMPARE(rig.vfo(), QString("VFOA"));
        CatShare share;
        share.setRigProvider([&] { return &rig; });
        QVERIFY(share.configure(true, 0, true, true));
        QTcpSocket client;
        client.connectToHost("127.0.0.1", share.findChild<QTcpServer*>()->serverPort());
        QVERIFY(client.waitForConnected(1000));
        server.received.clear();
        server.failFrequencyWrite = true;
        server.pttReply = "get_ptt:\nPTT: 1\nRPRT 0\n";
        client.write("F 7072500\nT 1\n");
        QByteArray result = repliesFrom(client, 2, 400);
        QCOMPARE(result, QByteArray("RPRT 0\nRPRT -9\n"));
        QVERIFY(!server.received.contains("+T 1"));
        server.failFrequencyWrite = false;
        client.write("F 7072500\nT 1\n");
        result = repliesFrom(client, 2, 400);
        QCOMPARE(result, QByteArray("RPRT 0\nRPRT 0\n"));
        QCOMPARE(server.received.count("+T 1"), 1);
        QCOMPARE(server.frequency, 7072500LL);
    }

    void sharedPttSlowTransitionAndRecovery()
    {
        FakeRigctld server;
        RigControl rig;
        rig.setRigModel(3073); // keep the short IC-7300 release/retry budget
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_COMPARE(rig.vfo(), QString("VFOA"));
        CatShare share;
        share.setRigProvider([&] { return &rig; });
        QVERIFY(share.configure(true, 0, true, true));
        QTcpSocket client;
        client.connectToHost("127.0.0.1", share.findChild<QTcpServer*>()->serverPort());
        QVERIFY(client.waitForConnected(1000));
        server.received.clear();
        server.pttReplies = {"get_ptt:\nPTT: 0\nRPRT 0\n", "get_ptt:\nPTT: 1\nRPRT 0\n"};
        client.write("T 1\n");
        QCOMPARE(repliesFrom(client, 1, 400), QByteArray("RPRT 0\n"));
        QCOMPARE(server.received, QStringList({"+f", "+T 1", "+t", "+t"}));
        server.omit = {"+T 0", "+t"};
        client.write("T 0\n");
        QTRY_VERIFY_WITH_TIMEOUT(server.received.contains("+T 0"), 200);
        QCOMPARE(repliesFrom(client, 1, 420), QByteArray("RPRT -9\n"));
        rig.disconnectFromRig();
        QTest::qWait(50);
        server.received.clear();
        server.omit.clear();
        server.pttReply = "get_ptt:\nPTT: 0\nRPRT 0\n";
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(server.received.contains("+t"), 400);
        QCOMPARE(server.received.mid(0, 2), QStringList({"+T 0", "+t"}));
        QTest::qWait(30);
        server.pttReply = "get_ptt:\nPTT: 1\nRPRT 0\n";
        client.write("T 1\n");
        QCOMPARE(repliesFrom(client, 1, 400), QByteArray("RPRT 0\n"));
    }

    void sharedPttSettlingReadsAndCancellation()
    {
        FakeRigctld server;
        RigControl rig;
        rig.setRigModel(1037);
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_COMPARE(rig.vfo(), QString("VFOA"));
        QSignalSpy failures(&rig, &RigControl::failed);
        CatShare share;
        share.setRigProvider([&] { return &rig; });
        QVERIFY(share.configure(true, 0, true, true));
        QTcpSocket client;
        client.connectToHost("127.0.0.1", share.findChild<QTcpServer*>()->serverPort());
        QVERIFY(client.waitForConnected(1000));
        const QString rx = "get_ptt:\nPTT: 0\nRPRT 0\n";
        const QString tx = "get_ptt:\nPTT: 1\nRPRT 0\n";
        server.received.clear();
        server.settlingFrequencies = {14074000, 14074000};
        server.pttReplies = {rx, rx, rx, tx, rx};
        client.write("F 14075000\nT 1\n");
        QCOMPARE(repliesFrom(client, 2), QByteArray("RPRT 0\nRPRT 0\n"));
        QCOMPARE(server.received, QStringList({"+F 14075000", "+f", "+f", "+f", "+T 1",
                                               "+t", "+t", "+t", "+t"}));
        client.write("T 0\n");
        QCOMPARE(repliesFrom(client, 1), QByteArray("RPRT 0\n"));
        // A stop while the dial is settling must invalidate the scheduled read.
        server.received.clear();
        server.settlingFrequencies = {14075000, 14075000, 14075000};
        client.write("F 14074000\nT 1\n");
        QCOMPARE(repliesFrom(client, 1), QByteArray("RPRT 0\n"));
        QTRY_VERIFY_WITH_TIMEOUT(server.received.contains("+f"), 150);
        client.write("T 0\n");
        QCOMPARE(repliesFrom(client, 2), QByteArray("RPRT -9\nRPRT 0\n"));
        QTest::qWait(220);
        QVERIFY(!server.received.contains("+T 1"));
        QVERIFY(failures.isEmpty());
    }

    void sharedTxMeterRequests()
    {
        FakeRigctld server;
        server.simulatedPttEnabled = true;
        RigControl rig;
        rig.setRigModel(1037);
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_COMPARE(rig.vfo(), QString("VFOA"));
        rig.refresh();
        QTRY_VERIFY(rig.swrKnown() && rig.alcKnown() && rig.rfPowerKnown());
        CatShare share;
        share.setRigProvider([&] { return &rig; });
        QVERIFY(share.configure(true, 0, true, true));
        QTcpSocket owner, observer;
        for (auto* socket : {&owner, &observer}) {
            socket->connectToHost("127.0.0.1", share.findChild<QTcpServer*>()->serverPort());
            QVERIFY(socket->waitForConnected(1000));
        }
        owner.write("T 1\n");
        QCOMPARE(repliesFrom(owner, 1), QByteArray("RPRT 0\n"));
        server.received.clear();
        rig.refresh();
        observer.write("l SWR\n");
        QCOMPARE(repliesFrom(observer, 1), QByteArray("RPRT -11\n"));
        QVERIFY(!server.received.contains("+l SWR"));
        owner.write("l SWR\nl SWR\n+l ALC\nl RFPOWER_METER_WATTS\n");
        QCOMPARE(repliesFrom(owner, 6), QByteArray("1.200000\n1.200000\nget_level: ALC\n"
            "Level Value: 0.250000\nRPRT 0\n4.750000\n"));
        QCOMPARE(server.received.count("+l SWR"), 1);
        owner.write("T 0\n");
        QCOMPARE(repliesFrom(owner, 1), QByteArray("RPRT 0\n"));
        QVERIFY(!rig.swrKnown() && !rig.alcKnown() && !rig.rfPowerKnown());
        owner.write("T 1\n");
        QCOMPARE(repliesFrom(owner, 1), QByteArray("RPRT 0\n"));
        server.holdNext = "+l ALC";
        owner.write("l ALC\n");
        QTRY_VERIFY_WITH_TIMEOUT(!server.heldReply.isEmpty(), 150);
        owner.write("T 0\n");
        QCOMPARE(repliesFrom(owner, 2, 250), QByteArray("RPRT -11\nRPRT 0\n"));
        QVERIFY(!server.simulatedPttState);
        server.heldSocket->write(server.heldReply);
        QTest::qWait(320);
        QCOMPARE(owner.bytesAvailable(), 0);
        QVERIFY(!rig.alcKnown());
    }

    void sharedPttReleaseBudget_data()
    {
        QTest::addColumn<int>("model");
        QTest::addColumn<int>("delay");
        QTest::newRow("FT-DX3000") << 1037 << 430;
        QTest::newRow("TS-590S") << 2031 << 430;
        QTest::newRow("TS-590S no RX") << 2031 << -1;
        QTest::newRow("external rigctld") << 0 << 430;
        QTest::newRow("FT-DX3000 no RX") << 1037 << -1;
    }

    void sharedPttReleaseBudget()
    {
        QFETCH(int, model);
        QFETCH(int, delay);
        FakeRigctld server;
        RigControl rig;
        rig.setRigModel(model);
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_COMPARE(rig.vfo(), QString("VFOA"));
        QSignalSpy failures(&rig, &RigControl::failed);
        CatShare share;
        share.setRigProvider([&] { return &rig; });
        QVERIFY(share.configure(true, 0, true, true));
        QTcpSocket client;
        client.connectToHost("127.0.0.1", share.findChild<QTcpServer*>()->serverPort());
        QVERIFY(client.waitForConnected(1000));
        server.simulatedPttEnabled = true;
        client.write("F 14075000\nT 1\n");
        QCOMPARE(repliesFrom(client, 2), QByteArray("RPRT 0\nRPRT 0\n"));
        server.received.clear();
        if (delay < 0)
            server.omit = {"+T 0", "+t", "+T 0", "+t", "+T 0", "+t"};
        else
            server.replyDelayMs = delay;
        client.write("T 0\nF 14074000\n");
        QTRY_VERIFY_WITH_TIMEOUT(server.received.contains("+T 0"), 150);
        QTest::qWait(290);
        QCOMPARE(client.bytesAvailable(), 0);
        QCOMPARE(server.received, QStringList({"+T 0", "+t"}));
        const auto result = repliesFrom(client, 2, 900);
        if (delay < 0) {
            QVERIFY(result.startsWith("RPRT -9\n"));
            QVERIFY(!failures.isEmpty());
            QTest::qWait(1250);
            QCOMPARE(server.received.count("+T 0"), 3);
            QVERIFY(!server.received.contains("+F 14074000"));
            client.write("T 1\n");
            QCOMPARE(repliesFrom(client, 1), QByteArray("RPRT -9\n"));
            QVERIFY(!server.received.contains("+T 1"));
            return;
        }
        QCOMPARE(result, QByteArray("RPRT 0\nRPRT 0\n"));
        QTRY_COMPARE(server.frequency, 14074000LL);
        QTest::qWait(300);
        QCOMPARE(server.received.count("+T 0"), 1);
        QVERIFY(failures.isEmpty());
    }

    void sharedPttOfflineOrExpired()
    {
        FakeRigctld server;
        RigControl rig;
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_COMPARE(rig.vfo(), QString("VFOA"));
        CatShare share;
        share.setRigProvider([&] { return &rig; });
        QVERIFY(share.configure(true, 0, true, true));
        QTcpSocket client;
        client.connectToHost("127.0.0.1", share.findChild<QTcpServer*>()->serverPort());
        QVERIFY(client.waitForConnected(1000));
        server.received.clear();
        // Hold the answer until the client sees the timeout. A second wall
        // clock timer racing the deadline makes this test load-dependent.
        server.holdNext = "+f";
        client.write("+\\set_ptt 1\n");
        QTRY_VERIFY_WITH_TIMEOUT(!server.heldReply.isEmpty(), 300);
        QCOMPARE(repliesFrom(client, 1, 1000), QByteArray("RPRT -9\n"));
        server.heldSocket->write(server.heldReply);
        QTest::qWait(220);
        QVERIFY(!server.received.contains("+T 1"));
        server.pttReply = "get_ptt:\nPTT: 3\nRPRT 0\n";
        client.write("T 1\n");
        QCOMPARE(repliesFrom(client, 1, 400), QByteArray("RPRT 0\n"));
        QCOMPARE(server.received.count("+T 1"), 1);
        client.write("T 1\n");
        QCOMPARE(repliesFrom(client, 1), QByteArray("RPRT -9\n"));
        QCOMPARE(server.received.count("+T 1"), 1);
        client.disconnectFromHost();
        QTRY_VERIFY_WITH_TIMEOUT(server.received.contains("+T 0"), 200);
    }

    void sharedPttCancel()
    {
        FakeRigctld server;
        RigControl rig;
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_COMPARE(rig.vfo(), QString("VFOA"));
        CatShare share;
        share.setRigProvider([&] { return &rig; });
        QVERIFY(share.configure(true, 0, true, true));
        QTcpSocket client;
        client.connectToHost("127.0.0.1", share.findChild<QTcpServer*>()->serverPort());
        QVERIFY(client.waitForConnected(1000));
        server.received.clear();
        server.omit = {"+t", "+T 1"};
        server.pttReply = "get_ptt:\nPTT: 0\nRPRT 0\n";
        client.write("t\n");
        QTRY_VERIFY_WITH_TIMEOUT(server.received.contains("+t"), 200);
        client.write("T 0\n");
        QTRY_VERIFY_WITH_TIMEOUT(server.received.contains("+T 0"), 200);
        QByteArray result = repliesFrom(client, 2, 200);
        QCOMPARE(result, QByteArray("RPRT -11\nRPRT 0\n"));
        server.received.clear();
        client.write("T 1\n");
        QTRY_VERIFY_WITH_TIMEOUT(server.received.contains("+T 1"), 200);
        client.write("+T 0\n");
        QTRY_VERIFY_WITH_TIMEOUT(server.received.contains("+T 0"), 200);
        result = repliesFrom(client, 2, 200);
        QCOMPARE(result, QByteArray("RPRT -9\nRPRT 0\n"));
        client.write("T 1\nT 0\n");
        result = repliesFrom(client, 2, 200);
        QCOMPARE(result, QByteArray("RPRT -1\nRPRT 0\n"));
        QCOMPARE(server.received.count("+T 1"), 1);
    }

    void sharedPttOffRetriesOnlyOff()
    {
        FakeRigctld server;
        RigControl rig;
        rig.setRigModel(3073);
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_COMPARE(rig.vfo(), QString("VFOA"));
        CatShare share;
        share.setRigProvider([&] { return &rig; });
        QVERIFY(share.configure(true, 0, true, true));
        QTcpSocket client;
        client.connectToHost("127.0.0.1", share.findChild<QTcpServer*>()->serverPort());
        QVERIFY(client.waitForConnected(1000));
        server.received.clear();
        server.pttReply = "get_ptt:\nPTT: 1\nRPRT 0\n";
        client.write("T 1\n");
        QCOMPARE(repliesFrom(client, 1), QByteArray("RPRT 0\n"));
        server.pttOffReplies = {"set_ptt: 0\nRPRT -5\n"};
        server.pttReplies = {"get_ptt:\nPTT: 1\nRPRT 0\n", "get_ptt:\nPTT: 0\nRPRT 0\n"};
        client.write("T 0\n");
        QCOMPARE(repliesFrom(client, 1), QByteArray("RPRT 0\n"));
        QTRY_COMPARE_WITH_TIMEOUT(server.received.count("+T 0"), 2, 200);
        QTest::qWait(30);
        client.write("T 1\n");
        QCOMPARE(repliesFrom(client, 1), QByteArray("RPRT 0\n"));
        server.omit = {"+T 0", "+t", "+T 0", "+t", "+T 0", "+t"};
        client.write("T 0\nT 0\n");
        QCOMPARE(repliesFrom(client, 2, 420), QByteArray("RPRT -9\nRPRT -9\n"));
        QTest::qWait(780);
        QCOMPARE(server.received.count("+T 0"), 5);
        client.write("T 1\n");
        QCOMPARE(repliesFrom(client, 1), QByteArray("RPRT -9\n"));
        QCOMPARE(server.received.count("+T 1"), 2);
    }

    void sharedPttWaitsForRxBeforeRestoringDial()
    {
        FakeRigctld server;
        RigControl rig;
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_COMPARE(rig.vfo(), QString("VFOA"));
        CatShare share;
        share.setRigProvider([&] { return &rig; });
        QVERIFY(share.configure(true, 0, true, true));
        QTcpSocket client;
        client.connectToHost("127.0.0.1", share.findChild<QTcpServer*>()->serverPort());
        QVERIFY(client.waitForConnected(1000));
        server.pttReply = "get_ptt:\nPTT: 1\nRPRT 0\n";
        client.write("F 7072500\nT 3\n");
        QCOMPARE(repliesFrom(client, 2), QByteArray("RPRT 0\nRPRT 0\n"));
        server.received.clear();
        // OFF was acknowledged but the first readback still reports TX.
        server.pttReplies = {"get_ptt:\nPTT: 1\nRPRT 0\n", "get_ptt:\nPTT: 0\nRPRT 0\n"};
        client.write("T 0\nF 7074000\n");
        QCOMPARE(repliesFrom(client, 2), QByteArray("RPRT 0\nRPRT 0\n"));
        QTRY_VERIFY_WITH_TIMEOUT(server.received.contains("+F 7074000"), 400);
        QCOMPARE(server.received, QStringList({"+T 0", "+t", "+T 0", "+t", "+F 7074000"}));
    }

    void sharedPttOffWaitersAndDisconnect()
    {
        FakeRigctld server;
        RigControl rig;
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_COMPARE(rig.vfo(), QString("VFOA"));
        CatShare share;
        share.setRigProvider([&] { return &rig; });
        QVERIFY(share.configure(true, 0, true, true));
        QTcpSocket client, other;
        const auto port = share.findChild<QTcpServer*>()->serverPort();
        client.connectToHost("127.0.0.1", port);
        other.connectToHost("127.0.0.1", port);
        QVERIFY(client.waitForConnected(1000));
        QVERIFY(other.waitForConnected(1000));
        server.pttReply = "get_ptt:\nPTT: 1\nRPRT 0\n";
        client.write("T 1\n");
        QCOMPARE(repliesFrom(client, 1), QByteArray("RPRT 0\n"));
        server.received.clear();
        server.holdNext = "+t";
        server.pttReply = "get_ptt:\nPTT: 0\nRPRT 0\n";
        client.write("T 0\n+T 0\nf\n");
        other.write("\\set_ptt 0\n");
        QDeadlineTimer waitForRead(150);
        while (!server.heldSocket && !waitForRead.hasExpired())
            QTest::qWait(1);
        QVERIFY(server.heldSocket);
        QTest::qWait(10);
        QCOMPARE(client.bytesAvailable(), 0);
        QCOMPARE(other.bytesAvailable(), 0);
        server.heldSocket->write(server.heldReply);
        QCOMPARE(repliesFrom(client, 3), QByteArray("RPRT 0\nRPRT 0\n14074000\n"));
        QCOMPARE(repliesFrom(other, 1), QByteArray("RPRT 0\n"));
        QCOMPARE(server.received, QStringList({"+T 0", "+t"}));

        server.replyDelayMs = 0;
        server.pttReply = "get_ptt:\nPTT: 1\nRPRT 0\n";
        client.write("T 1\n");
        QCOMPARE(repliesFrom(client, 1), QByteArray("RPRT 0\n"));
        server.received.clear();
        server.replyDelayMs = 15;
        server.pttReplies = {"get_ptt:\nPTT: 1\nRPRT 0\n", "get_ptt:\nPTT: 0\nRPRT 0\n"};
        client.write("T 0\n");
        client.disconnectFromHost();
        QTRY_COMPARE_WITH_TIMEOUT(server.received.count("+T 0"), 2, 450);
        QTest::qWait(125);
        QCOMPARE(server.received.count("+T 0"), 2);
    }

    void requestedPttMustBeAvailableAndUnambiguous()
    {
        FakeRigctld server;
        RigControl rig;
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_VERIFY(rig.connected());
        QList<RigLink::TxState> observed;
        for (const auto& pair : QList<QPair<QString, RigLink::TxState>>{
                {"get_ptt:\nPTT: 0\nRPRT 0\n", RigLink::TxState::Receive},
                {"get_ptt:\nPTT: 2\nRPRT 0\n", RigLink::TxState::Transmit},
                {"get_ptt:\nPTT: 0\nRPRT -11\n", RigLink::TxState::Unknown},
                {"get_ptt:\nPTT: nope\nRPRT 0\n", RigLink::TxState::Unknown},
                {"0\n", RigLink::TxState::Unknown},
                {"RPRT 0\n", RigLink::TxState::Unknown}}) {
            server.pttReply = pair.first;
            observed.clear();
            rig.readTransmitState([&](auto state) { observed << state; });
            QTRY_COMPARE(observed.size(), 1);
            QCOMPARE(observed.first(), pair.second);
        }
        server.replyDelayMs = 1800;
        server.pttReply = "get_ptt:\nPTT: 0\nRPRT 0\n";
        observed.clear();
        rig.readTransmitState([&](auto state) { observed << state; });
        QTRY_COMPARE(observed.size(), 1);
        QCOMPARE(observed.first(), RigLink::TxState::Unknown);
        QTest::qWait(350);
        QCOMPARE(observed.size(), 1);
    }

    void missingPollRepliesDoNotShiftPtt()
    {
        FakeRigctld server;
        server.omit = {"+f", "+m", "+l KEYSPD", "+s"};
        server.pttReply = "get_ptt:\nPTT: 0\nRPRT 0\n";
        RigControl rig;
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_COMPARE(rig.vfo(), QString("VFOA"));
        QCOMPARE(rig.frequencyHz(), 0LL);
        QVERIFY(rig.mode().isEmpty());
        QList<RigLink::TxState> states;
        auto record = [&](auto state) { states << state; };
        rig.readTransmitState(record);
        QTRY_COMPARE_WITH_TIMEOUT(states.size(), 1, 600);
        QCOMPARE(states.first(), RigLink::TxState::Receive);

        // A missing meter value must not be filled by the following get_level.
        server.omit = {"+l SWR"};
        rig.refresh();
        server.pttReply = "get_ptt:\nPTT: 1\nRPRT 0\n";
        rig.readTransmitState(record);
        QTRY_COMPARE_WITH_TIMEOUT(states.size(), 2, 600);
        QCOMPARE(states.last(), RigLink::TxState::Transmit);
        QVERIFY(!rig.swrKnown());
        QVERIFY(rig.alcKnown());
        QCOMPARE(rig.alc(), 0.25);
        QCOMPARE(rig.frequencyHz(), server.frequency);
    }

    void skippedMetersInvalidatePreviousValuesBeforePttCallback()
    {
        FakeRigctld server;
        server.pttReply = "get_ptt:\nPTT: 1\nRPRT 0\n";
        RigControl rig;
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_COMPARE(rig.vfo(), QString("VFOA"));
        rig.refresh();
        QTRY_VERIFY(rig.tunerKnown());
        QVERIFY(rig.powerStateKnown() && rig.swrKnown() && rig.alcKnown() && rig.rfPowerKnown());

        // The next two poll cycles have no meters. After them, omit all
        // meter replies and let a labelled PTT response expose the gap.
        server.xit = 20;
        rig.refresh();
        rig.refresh();
        QTRY_COMPARE(rig.xitHz(), 20);
        server.omit = {"+\\get_powerstat", "+l SWR", "+l ALC", "+l RFPOWER_METER_WATTS", "+u TUNER"};
        QSignalSpy changed(&rig, &RigControl::changed);
        rig.refresh();
        QList<RigLink::TxState> states;
        bool unknownAtReply = false;
        rig.readTransmitState([&](auto state) {
            unknownAtReply = !rig.powerStateKnown() && !rig.swrKnown() && !rig.alcKnown()
                             && !rig.rfPowerKnown() && !rig.tunerKnown();
            states << state;
        });
        QTRY_COMPARE_WITH_TIMEOUT(states.size(), 1, 800);
        QCOMPARE(states.first(), RigLink::TxState::Transmit);
        QVERIFY(unknownAtReply);
        QTRY_VERIFY(!changed.isEmpty());
    }

    void labelledReadsAndWritesCannotAcknowledgeOneAnother()
    {
        FakeRigctld server;
        RigControl rig;
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_COMPARE(rig.vfo(), QString("VFOA"));
        QSignalSpy failures(&rig, &RigControl::failed);
        // Ignore an unsolicited PTT read preceding a failed frequency write.
        server.failFrequencyWrite = true;
        server.prefix = "get_ptt:\nPTT: 0\nRPRT 0\n";
        rig.setFrequency(7025000);
        QTRY_COMPARE(failures.count(), 1);
        QVERIFY(failures.first().first().toString().contains("CAT: F 7025000"));

        // An unrelated write cannot consume the next PTT read.
        server.prefix = "set_freq: 7025000\nRPRT 0\n";
        server.pttReply = "get_ptt:\nPTT: 1\nRPRT 0\n";
        QList<RigLink::TxState> states;
        rig.readTransmitState([&](auto state) { states << state; });
        QTRY_COMPARE(states.size(), 1);
        QCOMPARE(states.first(), RigLink::TxState::Transmit);
    }

    void missingPttAndReentrantReadDoNotReuseOldRx()
    {
        FakeRigctld server;
        RigControl rig;
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_COMPARE(rig.vfo(), QString("VFOA"));
        server.omit = {"+t"};
        server.failFrequencyWrite = true;
        server.pttReply = "get_ptt:\nPTT: 1\nRPRT 0\n";
        QSignalSpy failures(&rig, &RigControl::failed);
        QList<RigLink::TxState> states;
        rig.readTransmitState([&](auto state) {
            states << state;
            rig.readTransmitState([&](auto current) { states << current; });
        });
        // The server dropped t, then acknowledged the write. A stray RX
        // reply included in that packet predates the callback's new request.
        server.suffix = "get_ptt:\nPTT: 0\nRPRT 0\n";
        rig.setFrequency(7025000);
        QTRY_COMPARE_WITH_TIMEOUT(states.size(), 2, 800);
        QCOMPARE(states.first(), RigLink::TxState::Unknown);
        QCOMPARE(states.last(), RigLink::TxState::Transmit);
        QCOMPARE(failures.count(), 1);
        QCOMPARE(server.received.count("+t"), 2);
    }

    void bufferedPttCannotAnswerReadStartedByCallback()
    {
        FakeRigctld server;
        RigControl rig;
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_COMPARE(rig.vfo(), QString("VFOA"));
        server.pttReply = "get_ptt:\nPTT: 1\nRPRT 0\n";
        // Duplicate RX in the same packet predates the second request.
        server.suffix = "get_ptt:\nPTT: 0\nRPRT 0\n";
        QList<RigLink::TxState> states;
        rig.readTransmitState([&](auto state) {
            states << state;
            rig.readTransmitState([&](auto current) { states << current; });
        });
        QTRY_COMPARE_WITH_TIMEOUT(states.size(), 2, 800);
        QCOMPARE(states.first(), RigLink::TxState::Transmit);
        QCOMPARE(states.last(), RigLink::TxState::Transmit);
        QCOMPARE(server.received.count("+t"), 2);
    }

    void cancelledPttMustDrainBeforeNewRead()
    {
        FakeRigctld server;
        RigControl rig;
        rig.connectTo("127.0.0.1", server.serverPort());
        QTRY_COMPARE(rig.vfo(), QString("VFOA"));
        server.pttReply = "get_ptt:\nPTT: 0\nRPRT 0\n";
        server.replyDelayMs = 180;
        QList<RigLink::TxState> states;
        auto record = [&](auto state) { states << state; };
        rig.readTransmitState(record);
        QTRY_COMPARE(server.received.count("+t"), 1);
        rig.setPtt(true);
        rig.readTransmitState(record);
        QCOMPARE(states.size(), 2);
        QCOMPARE(states.at(0), RigLink::TxState::Unknown);
        QCOMPARE(states.at(1), RigLink::TxState::Unknown);
        QTest::qWait(260);
        QCOMPARE(server.received.count("+t"), 1);
        server.replyDelayMs = 0;
        server.pttReply = "get_ptt:\nPTT: 1\nRPRT 0\n";
        rig.readTransmitState(record);
        QTRY_COMPARE(states.size(), 3);
        QCOMPARE(states.last(), RigLink::TxState::Transmit);
    }

    void errorReportsTheFailedCommand()
    {
        FakeRigctld rig;
        rig.failFrequencyWrite = true;
        RigControl control;
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_VERIFY(control.connected());
        QSignalSpy failed(&control, &RigControl::failed);
        control.setFrequency(7025000);
        QTRY_VERIFY(!failed.isEmpty());
        const QString message = failed.last().at(0).toString();
        QVERIFY(message.contains(QStringLiteral("-5")));
        QVERIFY(message.contains(QStringLiteral("CAT: F 7025000")));
    }

    void readsSharedCatSpeedWithLabelAndDecimalValue()
    {
        FakeRigctld rig;
        rig.labelledSpeed = true;
        rig.keyspd = 37;
        RigControl control;
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_COMPARE_WITH_TIMEOUT(control.speedWpm(), 37, 5000);
    }
    void clusterFtAndRttySendDistinctHamlibModes()
    {
        FakeRigctld rig;
        RigControl control;
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(control.connected(), 5000);

        control.setFrequency(14074000);
        control.setMode(modes::catForClusterSpot("FT8", 14.074));
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+F 14074000")), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+M PKTUSB 0")), 5000);
        QVERIFY(!rig.received.contains(QStringLiteral("+M RTTY 0")));

        control.setMode(modes::catForClusterSpot("RTTY", 14.09));
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+M RTTY 0")), 5000);
    }

    void ts50FtSendsUsbAndIcomKeepsDataMode()
    {
        FakeRigctld rig;
        RigControl control;
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(control.connected(), 5000);
        control.setMode(modes::catForRig(modes::catForClusterSpot("FT8", 7.074), 2001));
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+M USB 0")), 5000);
        control.setMode(modes::catForRig(modes::catForClusterSpot("FT8", 14.074), 3073));
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+M PKTUSB 0")), 5000);
    }

    void latePollBeforeTuneDoesNotRestorePreviousModeOrFrequency()
    {
        FakeRigctld rig; rig.replyDelayMs=500; rig.frequency=7030000; rig.mode="CW";
        RigControl control; control.connectTo("127.0.0.1",rig.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(control.connected(),5000);
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains("+f") && rig.received.contains("+m"),1000);
        control.setFrequency(14074000); control.setMode("USB");
        QTest::qWait(800);
        QCOMPARE(control.frequencyHz(),qint64(0)); QVERIFY(control.mode().isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(control.frequencyHz(),qint64(14074000),5000);
        QTRY_COMPARE_WITH_TIMEOUT(control.mode(),QString("USB"),5000);
    }

    void readsWhereTheRadioIs()
    {
        FakeRigctld rig;
        RigControl control;
        QSignalSpy changed(&control, &RigControl::changed);
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());

        QTRY_VERIFY_WITH_TIMEOUT(control.connected(), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(control.frequencyHz(), 14074000LL, 5000);
        QCOMPARE(control.mode(), QStringLiteral("CW"));
        QTRY_COMPARE_WITH_TIMEOUT(control.speedWpm(), 22, 5000);
        QVERIFY(changed.size() > 0);

        // Si comanda anche: VFO, modo e velocita' arrivano alla radio.
        control.setFrequency(7025000);
        control.setMode(QStringLiteral("CW"));
        control.setSpeedWpm(28);
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+F 7025000")), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+L KEYSPD 28")), 5000);
        QCOMPARE(control.speedWpm(), 28);

        control.disconnectFromRig();
        QVERIFY(!control.connected());
    }

    void splitVfoRitAndXit()
    {
        FakeRigctld rig;
        RigControl control;
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(control.connected(), 5000);
        QCOMPARE(control.features(), int(RigLink::Split | RigLink::VfoSelect | RigLink::Rit | RigLink::Xit));

        // Split: in su di 1 kHz, sul VFO B.
        control.setSplit(true, 14075000);
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+S 1 VFOB")), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+I 14075000")), 5000);
        QVERIFY(control.split());
        // Quello che dice la radio si legge al giro dopo.
        rig.txFrequency = 14076000;
        QTRY_COMPARE_WITH_TIMEOUT(control.txFrequencyHz(), 14076000LL, 8000);
        control.setSplit(false);
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+S 0 VFOA")), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!control.split(), 8000);

        control.setVfo(QStringLiteral("VFOB"));
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+V VFOB")), 5000);
        QCOMPARE(control.vfo(), QString("VFOB"));

        control.setRit(150);
        control.setXit(-200);
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+J 150")), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+Z -200")), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(control.ritHz(), 150, 8000);
        QCOMPARE(control.xitHz(), -200);
    }

    // Col CAT che passa da Decodium e lo split "nessuno" la radio non va in
    // split: la pillola non deve tornare indietro in silenzio.
    void splitThroughDecodiumSaysWhyItDidNotGo()
    {
        FakeRigctld rig;
        rig.plainAnswers = true;
        RigControl control;
        QSignalSpy failed(&control, &RigControl::failed);
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(control.connected(), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(control.frequencyHz(), 14074000LL, 5000);

        control.setSplit(true, 14075000);
        QTRY_VERIFY_WITH_TIMEOUT(!control.split(), 8000);
        QTRY_VERIFY_WITH_TIMEOUT(failed.count() > 0, 8000);
        QVERIFY(failed.last().first().toString().contains(QStringLiteral("Decodium")));
        QVERIFY(control.features() & RigLink::Split);
    }

    // Con lo split permesso in Decodium va, e si spegne con la frequenza TX a zero.
    void splitThroughDecodiumOnAndOff()
    {
        FakeRigctld rig;
        rig.plainAnswers = true;
        rig.bridgeSplits = true;
        RigControl control;
        QSignalSpy failed(&control, &RigControl::failed);
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(control.connected(), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(control.frequencyHz(), 14074000LL, 5000);

        control.setSplit(true, 14075000);
        QTRY_VERIFY_WITH_TIMEOUT(rig.split, 5000);
        QTest::qWait(4500);
        QVERIFY(control.split());
        QCOMPARE(failed.count(), 0);

        control.setSplit(false);
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+I 0")), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!rig.split, 5000);
        QTest::qWait(4500);
        QVERIFY(!control.split());
        QCOMPARE(failed.count(), 0);
    }

    // Decodium tiene lo split ma sposta la trasmissione dove vuole lui: si dice.
    void splitThroughDecodiumMovedTxSaysSo()
    {
        FakeRigctld rig;
        rig.plainAnswers = true;
        rig.bridgeSplits = true;
        rig.bridgeOverridesTx = true;
        RigControl control;
        QSignalSpy failed(&control, &RigControl::failed);
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(control.connected(), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(control.frequencyHz(), 14074000LL, 5000);

        control.setSplit(true, 14075000);
        QTRY_VERIFY_WITH_TIMEOUT(failed.count() > 0, 8000);
        const QString message = failed.last().first().toString();
        QVERIFY(message.contains(QStringLiteral("Decodium")));
        QVERIFY(message.contains(QStringLiteral("14.0730")));
        QCOMPARE(control.txFrequencyHz(), 14073000LL);
    }

    void aRadioWithoutRitStopsBeingAsked()
    {
        FakeRigctld rig;
        rig.hasRit = false;
        RigControl control;
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(control.connected(), 5000);
        // Al primo "j" risponde -11: il RIT sparisce, il resto resta.
        QTRY_VERIFY_WITH_TIMEOUT(!(control.features() & RigLink::Rit), 8000);
        QVERIFY(control.features() & RigLink::Split);
        QSignalSpy failed(&control, &RigControl::failed);
        control.setRit(100);
        QTRY_VERIFY_WITH_TIMEOUT(failed.count() > 0, 5000);
    }

    void keysTheTextInCw()
    {
        FakeRigctld rig;
        RigControl control;
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(control.connected(), 5000);

        QSignalSpy sent(&control, &RigControl::morseSent);
        control.sendMorse(QStringLiteral("CQ TEST IU8LMC"));
        QVERIFY(sent.wait(5000));
        QCOMPARE(sent.first().at(0).toString(), QStringLiteral("CQ TEST IU8LMC"));
        QVERIFY(rig.received.contains(QStringLiteral("+b CQ TEST IU8LMC")));

        control.stopMorse();
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+\\stop_morse")), 5000);
    }

    void queuesShortCwMessagesInsteadOfOverwritingTheRadioKeyer()
    {
        FakeRigctld rig;
        RigControl control;
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(control.connected(), 5000);
        control.setSpeedWpm(60);

        QSignalSpy sent(&control, &RigControl::morseSent);
        control.sendMorse(QStringLiteral("?"));
        control.sendMorse(QStringLiteral("K"));

        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+b ?")), 5000);
        // Il secondo testo e' in coda finche' la radio non ha finito di
        // battere il primo. Senza questa attesa alcuni keyer CAT sovrascrivono
        // la memoria e un singolo '?' sembra semplicemente sparire.
        QTest::qWait(100);
        QVERIFY(!rig.received.contains(QStringLiteral("+b K")));
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+b K")), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 2, 3000);
        QCOMPARE(sent.at(0).at(0).toString(), QStringLiteral("?"));
        QCOMPARE(sent.at(1).at(0).toString(), QStringLiteral("K"));
    }

    void yaesuSingleCharactersAreLiteralText_data()
    {
        QTest::addColumn<QString>("text");
        QTest::newRow("question-mark") << QStringLiteral("?");
        QTest::newRow("letter-K") << QStringLiteral("K");
        QTest::newRow("digit-1-not-memory-1") << QStringLiteral("1");
        QTest::newRow("digit-5-not-memory-5") << QStringLiteral("5");
    }

    void yaesuSingleCharactersAreLiteralText()
    {
        QFETCH(QString, text);
        FakeRigctld rig;
        RigControl control;
        control.setYaesuKeyerMemoryMode(true);
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(control.connected(), 5000);
        QSignalSpy sent(&control, &RigControl::morseSent);
        control.sendMorse(text);
        QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 5000);
        QVERIFY(rig.rawReceived.contains(QStringLiteral("+b %1 ").arg(text)));
        QVERIFY(!rig.rawReceived.contains(QStringLiteral("+b %1").arg(text)));
        QCOMPARE(sent.first().at(0).toString(), text);

        // Changing to a different backend must not retain Yaesu formatting.
        control.stopMorse();
        control.setYaesuKeyerMemoryMode(false);
        control.sendMorse(text);
        QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 2, 5000);
        QVERIFY(rig.rawReceived.contains(QStringLiteral("+b %1").arg(text)));
    }

    void longYaesuMacrosAreQueuedWithoutTruncation_data()
    {
        QTest::addColumn<QString>("firstChunk");
        QTest::newRow("split-at-word-boundary") << (QString(49, QLatin1Char('E')) + QLatin1Char(' '));
        QTest::newRow("long-word") << QString(50, QLatin1Char('E'));
    }

    void longYaesuMacrosAreQueuedWithoutTruncation()
    {
        QFETCH(QString, firstChunk);
        FakeRigctld rig;
        rig.keyspd = 60;
        RigControl control;
        control.setYaesuKeyerMemoryMode(true);
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_COMPARE_WITH_TIMEOUT(control.speedWpm(), 60, 5000);
        QSignalSpy sent(&control, &RigControl::morseSent);
        control.sendMorse(firstChunk + QStringLiteral("K"));
        QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 5000);
        QCOMPARE(sent.first().at(0).toString(), firstChunk);
        QVERIFY(rig.rawReceived.contains(QStringLiteral("+b ") + firstChunk));
        QTest::qWait(100);
        QVERIFY(!rig.rawReceived.contains(QStringLiteral("+b K ")));
        QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 2, 8000);
        QCOMPARE(sent.at(0).at(0).toString() + sent.at(1).at(0).toString(), firstChunk + QStringLiteral("K"));
        QVERIFY(rig.rawReceived.contains(QStringLiteral("+b K ")));
    }

    void stopDropsCwMessagesStillQueuedForTheRadio_data()
    {
        QTest::addColumn<bool>("yaesu");
        QTest::newRow("generic") << false;
        QTest::newRow("yaesu") << true;
    }

    void stopDropsCwMessagesStillQueuedForTheRadio()
    {
        QFETCH(bool, yaesu);
        FakeRigctld rig;
        RigControl control;
        control.setYaesuKeyerMemoryMode(yaesu);
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(control.connected(), 5000);
        control.setSpeedWpm(20);

        control.sendMorse(QStringLiteral("CQ"));
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+b CQ")), 5000);
        control.sendMorse(QStringLiteral("?"));
        control.stopMorse();

        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+\\stop_morse")), 5000);
        QTest::qWait(1200);
        QVERIFY(!rig.received.contains(QStringLiteral("+b ?")));
    }

    // Il dekey e' il primo comando di Ferma, anche sulla connessione di fallback.
    void emergencyStopReleasesPttBeforeStoppingMorse()
    {
        FakeRigctld rig;
        RigControl control;
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(control.connected(), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(control.speedWpm(), 22, 5000);
        rig.received.clear();

        control.emergencyStop();
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+T 0")), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+\\stop_morse")), 5000);
        QVERIFY(rig.received.indexOf(QStringLiteral("+T 0"))
                < rig.received.indexOf(QStringLiteral("+\\stop_morse")));
    }

    void emergencyStopStillWorksAfterNormalSocketDrops()
    {
        FakeRigctld rig;
        RigControl control;
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(control.connected(), 5000);
        rig.received.clear();

        // Simulates the CAT socket disappearing while the radio/keyer is still
        // transmitting. The emergency connection must not depend on connected().
        control.disconnectFromRig();
        QVERIFY(!control.connected());
        control.emergencyStop();

        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+T 0")), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+\\stop_morse")), 5000);
        QVERIFY(rig.received.indexOf(QStringLiteral("+T 0"))
                < rig.received.indexOf(QStringLiteral("+\\stop_morse")));
    }

    void emergencyStopCanForceYaesuCatReceiveWithExternalPtt()
    {
        FakeRigctld rig;
        RigControl control;
        control.setEmergencyCatOffCommand(QStringLiteral("TX0;"));
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(control.connected(), 5000);
        rig.received.clear();

        control.emergencyStop();

        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+T 0")), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+w TX0;")), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+\\stop_morse")), 5000);
        const int configuredPttOff = rig.received.indexOf(QStringLiteral("+T 0"));
        const int catPttOff = rig.received.indexOf(QStringLiteral("+w TX0;"));
        const int stopMorse = rig.received.indexOf(QStringLiteral("+\\stop_morse"));
        QVERIFY(configuredPttOff < catPttOff);
        QVERIFY(catPttOff < stopMorse);
    }

    void repeatedStopUsesOneOrderedConnectionAndNeverResendsTheMacro()
    {
        FakeRigctld rig;
        RigControl control;
        control.setYaesuKeyerMemoryMode(true);
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_COMPARE(control.speedWpm(), 22);
        QSignalSpy sent(&control, &RigControl::morseSent);
        control.sendMorse(QStringLiteral("CQ TEST"));
        QTRY_COMPARE(sent.count(), 1);
        control.sendMorse(QStringLiteral("UP UP"));

        // Rapid double/triple clicks while a stop reply is still in flight.
        rig.replyDelayMs = 80;
        for (int i = 0; i < 20; ++i)
            control.emergencyStop();
        QTest::qWait(400);
        QCOMPARE(rig.connections, 1);
        QCOMPARE(rig.received.count(QStringLiteral("+T 0")), 1);
        QCOMPARE(rig.received.count(QStringLiteral("+\\stop_morse")), 1);

        // Further clicks after completion must still release PTT, without CW.
        rig.replyDelayMs = 0;
        control.emergencyStop();
        QTRY_COMPARE(rig.received.count(QStringLiteral("+T 0")), 2);
        QTest::qWait(1800);
        QCOMPARE(rig.connections, 1);
        QCOMPARE(rig.received.filter(QStringLiteral("+b ")),
                 QStringList{QStringLiteral("+b CQ TEST")});
        QCOMPARE(sent.count(), 1);

        // Only an explicit new Send may start a new message.
        control.sendMorse(QStringLiteral("TU"));
        QTRY_COMPARE(sent.count(), 2);
        QCOMPARE(rig.received.filter(QStringLiteral("+b ")),
                 QStringList({QStringLiteral("+b CQ TEST"), QStringLiteral("+b TU")}));
    }

    void emergencyConnectionWaitsForRepliesAndCoalescesRepeatedClicks()
    {
        FakeRigctld rig;
        RigControl control;
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_COMPARE(control.speedWpm(), 22);
        control.disconnectFromRig();
        rig.received.clear();
        rig.replyDelayMs = 100;
        for (int i = 0; i < 20; ++i)
            control.emergencyStop();
        QTRY_VERIFY(rig.received.contains(QStringLiteral("+\\stop_morse")));
        QTest::qWait(300);
        QCOMPARE(rig.connections, 2); // the old normal socket + one emergency
        QCOMPARE(rig.received.count(QStringLiteral("+T 0")), 1);
        QCOMPARE(rig.received.count(QStringLiteral("+\\stop_morse")), 1);
        QCOMPARE(rig.repliesLostOnDisconnect, 0);
    }

    void unsupportedMorseStopIsNotRetriedByTheEmergencyConnection()
    {
        FakeRigctld rig;
        rig.stopWorks = false; // FTDX-3000 backend: no native stop_morse
        RigControl control;
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_COMPARE(control.speedWpm(), 22);
        QSignalSpy failed(&control, &RigControl::failed);
        control.emergencyStop();
        QTRY_COMPARE(failed.count(), 1);
        QTest::qWait(100);
        control.disconnectFromRig();
        control.emergencyStop();
        QTest::qWait(300);
        QCOMPARE(rig.received.count(QStringLiteral("+\\stop_morse")), 1);
        QCOMPARE(rig.received.count(QStringLiteral("+T 0")), 2);
    }

    void stalledNormalConnectionStillGetsOneEmergencyFallback()
    {
        FakeRigctld rig;
        RigControl control;
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_COMPARE(control.speedWpm(), 22);
        rig.replyDelayMs = 900; // longer than the normal stop's fallback timer
        for (int i = 0; i < 20; ++i)
            control.emergencyStop();
        QTRY_COMPARE(rig.connections, 2);
        // New explicit CW must wait until both stop paths have drained.
        control.sendMorse(QStringLiteral("TU"));
        QVERIFY(!rig.received.contains(QStringLiteral("+b TU")));
        QTRY_VERIFY(rig.received.contains(QStringLiteral("+b TU")));
        QCOMPARE(rig.received.count(QStringLiteral("+T 0")), 2);
        QCOMPARE(rig.received.count(QStringLiteral("+\\stop_morse")), 2);
        QCOMPARE(rig.connections, 2);
        QCOMPARE(rig.repliesLostOnDisconnect, 0);
    }

    void lateMorseAcknowledgementCannotReviveStoppedQueue()
    {
        FakeRigctld rig;
        RigControl control;
        control.setYaesuKeyerMemoryMode(true);
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_COMPARE(control.speedWpm(), 22);
        rig.replyDelayMs = 150;
        QSignalSpy sent(&control, &RigControl::morseSent);
        control.sendMorse(QStringLiteral("CQ TEST"));
        control.sendMorse(QStringLiteral("UP UP"));
        QTRY_VERIFY(rig.received.contains(QStringLiteral("+b CQ TEST")));
        for (int i = 0; i < 10; ++i)
            control.emergencyStop();
        QTest::qWait(1600);
        QCOMPARE(sent.count(), 0);
        QCOMPARE(rig.received.filter(QStringLiteral("+b ")),
                 QStringList{QStringLiteral("+b CQ TEST")});
        QCOMPARE(rig.connections, 1);
    }

    void temporaryStopErrorCanBeRetried()
    {
        FakeRigctld rig;
        rig.stopWorks = false;
        rig.stopError = -5; // I/O failure is not an unsupported command
        RigControl control;
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_COMPARE(control.speedWpm(), 22);
        QSignalSpy failed(&control, &RigControl::failed);
        control.emergencyStop();
        QTRY_COMPARE(failed.count(), 1);
        control.emergencyStop();
        QTRY_COMPARE(failed.count(), 2);
        QCOMPARE(rig.received.count(QStringLiteral("+\\stop_morse")), 2);
    }

    void unacknowledgedEmergencyStopDoesNotBlockTheNextAttempt()
    {
        FakeRigctld rig;
        RigControl control;
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_COMPARE(control.speedWpm(), 22);
        control.disconnectFromRig();
        rig.replyDelayMs = 4000;
        QSignalSpy failed(&control, &RigControl::failed);
        control.emergencyStop();
        QTRY_VERIFY_WITH_TIMEOUT(!failed.isEmpty(), 5000);
        QVERIFY(failed.last().first().toString().contains(QStringLiteral("not acknowledged")));
        rig.replyDelayMs = 0;
        control.emergencyStop();
        QTRY_COMPARE(rig.received.count(QStringLiteral("+T 0")), 2);
    }

    void changingEndpointCancelsOldStopAndResetsUnsupportedCapability()
    {
        FakeRigctld oldRig;
        oldRig.stopWorks = false;
        FakeRigctld newRig;
        RigControl control;
        control.connectTo(QStringLiteral("127.0.0.1"), oldRig.serverPort());
        QTRY_COMPARE(control.speedWpm(), 22);
        QSignalSpy failed(&control, &RigControl::failed);
        control.emergencyStop();
        QTRY_COMPARE(failed.count(), 1);
        oldRig.replyDelayMs = 800;
        control.emergencyStop();
        QTRY_COMPARE(oldRig.received.count(QStringLiteral("+T 0")), 2);
        control.connectTo(QStringLiteral("127.0.0.1"), newRig.serverPort());
        QTRY_VERIFY(control.connected());
        control.emergencyStop();
        QTRY_COMPARE(newRig.received.count(QStringLiteral("+\\stop_morse")), 1);
        QTest::qWait(900);
        QCOMPARE(oldRig.connections, 1); // old fallback timer was cancelled
        QCOMPARE(newRig.connections, 1);
    }

    // rigctld risponde a "get_level" col valore nudo e *poi* con RPRT. Il
    // valore nudo bastava a chiudere la risposta, e il RPRT che arrivava dopo
    // si prendeva la domanda seguente: da li' in poi ogni risposta finiva sulla
    // domanda sbagliata, e l'errore del CW spariva del tutto.
    //
    // Qui si aspetta apposta che la velocita' sia arrivata — cioe' che quella
    // risposta col valore nudo sia stata chiusa — e solo allora si manda il CW.
    void theTailOfOneAnswerIsNotTheAnswerToTheNext()
    {
        FakeRigctld rig;
        rig.morseWorks = false;
        RigControl control;
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(control.connected(), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(control.speedWpm(), 22, 5000);

        QSignalSpy failed(&control, &RigControl::failed);
        control.sendMorse(QStringLiteral("TEST"));
        QVERIFY2(failed.wait(5000), "la risposta al CW e' stata attribuita a un'altra domanda");
        QVERIFY(failed.first().at(0).toString().contains(QStringLiteral("CW")));

        // E la radio continua a rispondere a tono anche dopo: la coda non e'
        // rimasta sfasata di uno.
        control.setFrequency(7025000);
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+F 7025000")), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(control.frequencyHz(), 7025000LL, 5000);
    }

    void aRadioThatDoesNotKeyCwSaysSo()
    {
        FakeRigctld rig;
        rig.morseWorks = false;
        RigControl control;
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(control.connected(), 5000);

        QSignalSpy failed(&control, &RigControl::failed);
        control.sendMorse(QStringLiteral("TEST"));
        QVERIFY(failed.wait(5000));
        QVERIFY(failed.first().at(0).toString().contains(QStringLiteral("CW")));
    }

    // La FTDX10 (e le altre Yaesu con Hamlib): leggeva la frequenza ma il CW
    // non partiva. Il testo arriva in maiuscolo e senza segni strani; un
    // messaggio rifiutato non spegne i tasti per sempre; in USB lo si dice;
    // lo STOP che la radio non sa fare si dice una volta sola.
    void yaesuStyleCw()
    {
        QCOMPARE(RigControl::morseText(QStringLiteral("cq cq de iu8lmc k")), QStringLiteral("CQ CQ DE IU8LMC K"));
        QCOMPARE(RigControl::morseText(QStringLiteral("tu 5nn {nr} ! ok?")), QStringLiteral("TU 5NN NR OK?"));
        QCOMPARE(RigControl::morseText(QStringLiteral("?")), QStringLiteral("?"));

        FakeRigctld rig;
        rig.mode = QStringLiteral("USB");
        RigControl control;
        QSignalSpy failed(&control, &RigControl::failed);
        QSignalSpy unsupported(&control, &RigControl::morseUnsupported);
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(control.connected(), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(control.mode(), QString("USB"), 5000);

        control.sendMorse(QStringLiteral("cq test iu8lmc"));
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+b CQ TEST IU8LMC")), 5000);
        QVERIFY(failed.size() >= 1);
        QVERIFY(failed.first().first().toString().contains(QStringLiteral("USB")));

        // La macro successiva ora aspetta che il keyer interno sia libero.
        // Qui non stiamo provando la coda (c'e' un test dedicato sopra), ma
        // l'errore del testo rifiutato: interrompiamo quindi quella iniziale.
        control.stopMorse();
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.contains(QStringLiteral("+\\stop_morse")), 5000);

        // Rifiutato quel messaggio (-1): si dice perche', i tasti restano.
        rig.morseWorks = false;
        failed.clear();
        control.sendMorse(QStringLiteral("TEST"));
        QTRY_VERIFY_WITH_TIMEOUT(!failed.isEmpty() && failed.last().first().toString().contains(QStringLiteral("BK-IN")), 5000);
        QCOMPARE(unsupported.size(), 0);

        // Lo STOP: la radio non lo sa fare, lo si dice una volta.
        rig.stopWorks = false;
        failed.clear();
        const qsizetype stopsBeforeUnsupportedStop = rig.received.count(QStringLiteral("+\\stop_morse"));
        control.stopMorse();
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 5000);
        control.stopMorse();
        QTest::qWait(300);
        QCOMPARE(failed.size(), 1);
        QCOMPARE(rig.received.count(QStringLiteral("+\\stop_morse")), stopsBeforeUnsupportedStop + 1);

        // -11: questa radio non manipola, i tasti si spengono.
        rig.morseError = -11;
        control.sendMorse(QStringLiteral("TEST"));
        QTRY_COMPARE_WITH_TIMEOUT(unsupported.size(), 1, 5000);
    }

    void withoutTheRadioNothingGoesOnAir()
    {
        RigControl control;
        QSignalSpy failed(&control, &RigControl::failed);
        control.sendMorse(QStringLiteral("CQ"));
        QCOMPARE(failed.size(), 1);
        QVERIFY(!control.connected());
    }

    void understandsARigctldThatAnswersPlainly()
    {
        // Come il ponte CAT di Decodium: "+f" -> "14084000", senza RPRT.
        FakeRigctld rig;
        rig.plainAnswers = true;
        rig.frequency = 14084000;
        rig.mode = QStringLiteral("PKTUSB");
        RigControl control;
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(control.connected(), 5000);

        QTRY_COMPARE_WITH_TIMEOUT(control.frequencyHz(), 14084000LL, 5000);
        QCOMPARE(control.mode(), QStringLiteral("PKTUSB"));
        // E la coda non si inceppa: al giro dopo chiede ancora.
        const qsizetype before = rig.received.size();
        QTRY_VERIFY_WITH_TIMEOUT(rig.received.size() > before + 2, 6000);
    }

    void aCatBridgeThatCannotKeyCwSaysItClearly()
    {
        FakeRigctld rig;
        rig.plainAnswers = true;
        RigControl control;
        control.connectTo(QStringLiteral("127.0.0.1"), rig.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(control.connected(), 5000);

        QSignalSpy unsupported(&control, &RigControl::morseUnsupported);
        control.sendMorse(QStringLiteral("CQ"));
        QVERIFY(unsupported.wait(5000));
        QVERIFY(control.status().contains(QStringLiteral("CW")));
    }
};

QTEST_MAIN(TestRig)
#include "tst_rig.moc"
