// Real rigctld, with a loopback-only FTDX-3000 CAT simulator. No serial port,
// radio or RF is involved. This covers what a plain fake rigctld cannot:
// daemon connection lifetime and the actual CAT commands Hamlib generates.
#include "core/CatShare.h"
#include "core/RigControl.h"

#include <QElapsedTimer>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>

using decolog::core::CatShare;
using decolog::core::RigControl;

namespace {
class YaesuSimulator : public QTcpServer {
public:
    QStringList commands;
    qint64 dial{18100000};
    bool transmitting{false};
    bool retunedInTx{false};
    bool usb{false};
    bool rejectMetersInTx{false};
    YaesuSimulator()
    {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (auto* socket = nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, this,
                        [this, socket, buffer = QByteArray()]() mutable {
                    buffer += socket->readAll();
                    while (buffer.contains(';')) {
                        const int end = buffer.indexOf(';');
                        const QByteArray cmd = buffer.left(end);
                        if (qEnvironmentVariableIsSet("DECODXLOG_RIG_DEBUG"))
                            qDebug() << "simulated CAT" << cmd;
                        buffer.remove(0, end + 1);
                        commands << QString::fromLatin1(cmd);
                        if (cmd.startsWith("FA") && cmd.size() > 2) {
                            retunedInTx |= transmitting;
                            dial = cmd.mid(2).toLongLong();
                        }
                        if (cmd == "TX0" || cmd == "TX1")
                            transmitting = cmd == "TX1";
                        if (transmitting && rejectMetersInTx
                            && (cmd == "AC" || cmd == "MS" || cmd.startsWith("RM"))) {
                            socket->write("?;");
                            continue;
                        }
                        const auto hz = QByteArray::number(dial).rightJustified(8, '0');
                        const QHash<QByteArray, QByteArray> replies = {
                            {"PS", "PS1;"}, {"AI", "AI0;"}, {"ID", "ID0460;"},
                            {"FA", "FA" + hz + ";"}, {"FB", "FB18100000;"},
                            {"MD0", usb ? "MD02;" : "MD03;"}, {"MD1", usb ? "MD12;" : "MD13;"},
                            {"FR", "FR0;"}, {"FT", "FT0;"}, {"VS", "VS0;"},
                            {"TX", transmitting ? "TX1;" : "TX0;"},
                            {"KS", "KS025;"}, {"ST", "ST0;"}, {"SH0", "SH008;"},
                            {"NA0", "NA00;"}, {"MS", "MS0;"}, {"AC", "AC000;"},
                            {"RM6", "RM6000000;"}, {"RM4", "RM4000000;"}, {"RM5", "RM5000000;"},
                            // 27-byte NewCAT status: memory, 8-digit frequency,
                            // clarifier, RX/TX clarifier flags, mode, VFO, tone.
                            {"IF", "IF001" + hz + "+000000" + (usb ? "2" : "3") + "00000;"}
                        };
                        if (replies.contains(cmd))
                            socket->write(replies.value(cmd));
                        else if (cmd.size() <= 3 && !cmd.startsWith("TX")
                                 && !cmd.startsWith("KY") && !cmd.startsWith("AI"))
                            socket->write("?;");
                    }
                });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
    }
};

class Daemon : public QProcess {
public:
    ~Daemon() override
    {
        if (state() != NotRunning) {
            terminate();
            if (!waitForFinished(2000)) {
                kill();
                waitForFinished(2000);
            }
        }
    }
};
} // namespace

class TestRigHamlib : public QObject {
    Q_OBJECT
    static void startRadio(YaesuSimulator& radio, Daemon& daemon, RigControl& control)
    {
        const QString executable = QStandardPaths::findExecutable(QStringLiteral("rigctld"));
        if (executable.isEmpty())
            QSKIP("Optional integration test: rigctld is not installed");
        QVERIFY(radio.listen(QHostAddress::LocalHost, 0));
        QTcpServer probe;
        QVERIFY(probe.listen(QHostAddress::LocalHost, 0));
        const quint16 port = probe.serverPort();
        probe.close();
        daemon.setProcessChannelMode(QProcess::MergedChannels);
        daemon.start(executable, {QStringLiteral("-m"), QStringLiteral("1037"),
                     QStringLiteral("-r"), QStringLiteral("127.0.0.1:%1").arg(radio.serverPort()),
                     QStringLiteral("-T"), QStringLiteral("127.0.0.1"),
                     QStringLiteral("-t"), QString::number(port),
                     QStringLiteral("-P"), QStringLiteral("RIG"),
                     QStringLiteral("-C"), QStringLiteral("timeout=200,retry=0")});
        QVERIFY(daemon.waitForStarted(2000));
        control.setRigModel(1037);
        control.setYaesuKeyerMemoryMode(true);
        // CAT PTT already generates TX0; no redundant raw-CAT command.
        control.connectTo(QStringLiteral("127.0.0.1"), port);
        const auto mode = radio.usb ? QStringLiteral("USB") : QStringLiteral("CW");
        QTRY_COMPARE_WITH_TIMEOUT(control.mode(), mode, 15000);
    }

private slots:
    void sharedPttWithFakeSplit_data()
    {
        QTest::addColumn<bool>("rejectMeters");
        QTest::newRow("normal") << false;
        QTest::newRow("meters-unavailable-in-tx") << true;
    }

    void sharedPttWithFakeSplit()
    {
        QFETCH(bool, rejectMeters);
        YaesuSimulator radio;
        // Unlike CW, the FT-DX3000 Hamlib backend waits after USB PTT OFF.
        radio.usb = true;
        radio.rejectMetersInTx = rejectMeters;
        Daemon daemon;
        RigControl control;
        startRadio(radio, daemon, control);
        if (QTest::currentTestResolved())
            return;
        CatShare share;
        share.setRigProvider([&] { return &control; });
        QVERIFY(share.configure(true, 0, true, true));
        QTcpSocket client;
        client.connectToHost(QHostAddress::LocalHost, share.findChild<QTcpServer*>()->serverPort());
        QVERIFY(client.waitForConnected(1000));
        QSignalSpy failures(&control, &RigControl::failed);
        const auto readLine = [&client] {
            QDeadlineTimer deadline(1800);
            while (!client.canReadLine() && !deadline.hasExpired())
                QTest::qWait(1);
            return client.readLine();
        };
        for (int cycle = 1; cycle <= 2; ++cycle) {
            // Fake It retunes the RX dial, then restores it after release.
            client.write("F 18101000\nT 1\n");
            QCOMPARE(readLine(), QByteArray("RPRT 0\n"));
            QCOMPARE(readLine(), QByteArray("RPRT 0\n"));
            QCOMPARE(radio.dial, 18101000LL);
            QVERIFY(radio.transmitting);
            // Hold across the first background meter poll. An unsupported
            // meter can block a queued PTT read for longer than its deadline.
            for (int ms : {200, 1000, 1000}) {
                QTest::qWait(ms);
                client.write("t\n");
                QCOMPARE(readLine(), QByteArray("1\n"));
                QVERIFY(radio.transmitting);
                QCOMPARE(radio.commands.count("TX0"), cycle - 1);
            }
            QElapsedTimer timer;
            timer.start();
            client.write("T 0\nF 18100000\n");
            const auto response = readLine();
            qInfo() << "Shared CAT USB release reply after" << timer.elapsed() << "ms";
            QCOMPARE(response, QByteArray("RPRT 0\n"));
            QCOMPARE(readLine(), QByteArray("RPRT 0\n"));
            QTRY_COMPARE_WITH_TIMEOUT(radio.dial, 18100000LL, 1500);
            QVERIFY(!radio.transmitting);
            QVERIFY(!radio.retunedInTx);
            QCOMPARE(radio.commands.count("TX1"), cycle);
            QCOMPARE(radio.commands.count("TX0"), cycle);
            QCOMPARE(daemon.state(), QProcess::Running);
            QVERIFY(control.connected());
            QCOMPARE(share.clientCount(), 1);
            QVERIFY(failures.isEmpty());
        }
    }

    void repeatedStopNeverPlaysYaesuMemoryAgain()
    {
        YaesuSimulator radio;
        Daemon daemon;
        RigControl control;
        startRadio(radio, daemon, control);
        if (QTest::currentTestResolved())
            return;
        QSignalSpy sent(&control, &RigControl::morseSent);
        control.sendMorse(QStringLiteral("CQ TEST"));
        QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 1, 5000);
        // Newer Hamlib acknowledges enqueueing before its CW worker sends KY.
        QTRY_COMPARE_WITH_TIMEOUT(radio.commands.count(QStringLiteral("KY6")), 1, 5000);
        control.sendMorse(QStringLiteral("UP UP")); // must be cancelled
        for (int i = 0; i < 20; ++i)
            control.emergencyStop();
        QTRY_VERIFY(radio.commands.contains(QStringLiteral("TX0")));
        QTest::qWait(700);
        for (int i = 0; i < 4; ++i) {
            control.emergencyStop();
            QTest::qWait(200);
        }
        QCOMPARE(daemon.state(), QProcess::Running);
        QCOMPARE(radio.commands.filter(QStringLiteral("KM1")),
                 QStringList{QStringLiteral("KM1CQ TEST")});
        QCOMPARE(radio.commands.count(QStringLiteral("KY6")), 1);
        // Under load, further clicks may legitimately share a stop that has
        // not yet been acknowledged. Do not require one CAT write per click.
        QVERIFY(!radio.commands.contains(QStringLiteral("TX1")));
        QCOMPARE(sent.count(), 1);
        control.sendMorse(QStringLiteral("TU"));
        QTRY_COMPARE_WITH_TIMEOUT(sent.count(), 2, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(radio.commands.count(QStringLiteral("KY6")), 2, 5000);
        QVERIFY(radio.commands.contains(QStringLiteral("KM1TU")));
        control.emergencyStop();
        QTest::qWait(200);
        control.disconnectFromRig();
        // The same safety contract after losing the normal socket.
        const int offBefore = radio.commands.count(QStringLiteral("TX0"));
        for (int i = 0; i < 20; ++i)
            control.emergencyStop();
        QTRY_VERIFY(radio.commands.count(QStringLiteral("TX0")) > offBefore);
        QTest::qWait(500);
        QCOMPARE(daemon.state(), QProcess::Running);
        QCOMPARE(radio.commands.count(QStringLiteral("KY6")), 2);
    }
};

QTEST_GUILESS_MAIN(TestRigHamlib)
#include "tst_rig_hamlib.moc"
