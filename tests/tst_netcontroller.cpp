#include "app/NetController.h"
#include "app/ActivationController.h"
#include "core/ContestSerialProtocol.h"
#include "core/ContestNetSecure.h"
#include "core/ContestHandoff.h"
#include "core/LogDatabase.h"

#include <QTest>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSemaphore>
#include <atomic>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QSettings>
#include <QSqlQuery>
#include <QJsonDocument>
#include <QSqlError>
#include <QFile>
#include <QElapsedTimer>
#include <QUdpSocket>
#include <memory>
#include <limits>

class TestNetController : public QObject {
    Q_OBJECT
private slots:
    void loggedExternalSerialAdvancesVolatileAllocator()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("ExternalSerialTest"); QCoreApplication::setApplicationName("SerialNote"); QSettings().setValue("net/enabled",false);
        LogDatabase db; QVERIFY(db.open(dir.filePath("serial.sqlite")));
        const AdifRecord qso{{"CALL","K1ABC"},{"QSO_DATE","20261212"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"},{"STX","77"}};
        const auto saved=db.insertQso(qso,"fixture"); QVERIFY(saved.id>0);
        NetController::Context ctx; ctx.db=&db; NetController net(ctx);
        net.setSerialSharing(true); net.qsoLogged(saved.id);
        QCOMPARE(net.takeSerial(1),78); QCOMPARE(db.qsoCount(),qint64(1));
    }
    void peerSerialRequestAdvancesPastLoggedExternalSerial()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("ExternalSerialPeerTest"); QCoreApplication::setApplicationName("SerialPeer"); QSettings().setValue("net/enabled",false);
        LogDatabase db; QVERIFY(db.open(dir.filePath("serial-peer.sqlite")));
        const AdifRecord qso{{"CALL","K1ABC"},{"QSO_DATE","20261212"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"},{"STX","77"}};
        const auto saved=db.insertQso(qso,"fixture"); QVERIFY(saved.id>0);
        QUdpSocket portProbe; QVERIFY(portProbe.bind(QHostAddress::LocalHost,0)); const auto port=portProbe.localPort(); portProbe.close();
        NetController::Context ctx; ctx.db=&db; NetController net(ctx); net.setIdForTests("authority");
        net.setGroup("FIELD"); net.setPort(port); net.setTarget(QHostAddress::LocalHost); net.qsoLogged(saved.id);
        net.setSerialSharing(true); net.setEnabled(true); QTRY_VERIFY_WITH_TIMEOUT(net.running(),4000);
        QUdpSocket peer; QJsonObject body{{"seq",1},{"session","peer-fixture"}};
        const auto request=ContestNet::pack("FIELD","client","serialreq",body);
        QCOMPARE(peer.writeDatagram(request,QHostAddress::LocalHost,port),qint64(request.size()));
        QTRY_VERIFY_WITH_TIMEOUT(net.received()>=1,4000);
        QCOMPARE(net.takeSerial(1),79); QCOMPARE(db.qsoCount(),qint64(1)); net.setEnabled(false);
    }
    void peerAcceptsAddressedVolatileSerialGrant()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("ExternalSerialPeerTest"); QCoreApplication::setApplicationName("SerialRecipient"); QSettings().setValue("net/enabled",false);
        LogDatabase db; QVERIFY(db.open(dir.filePath("recipient.sqlite")));
        QUdpSocket portProbe; QVERIFY(portProbe.bind(QHostAddress::LocalHost,0)); const auto port=portProbe.localPort(); portProbe.close();
        NetController::Context ctx; ctx.db=&db; NetController client(ctx); client.setIdForTests("client");
        client.setGroup("FIELD"); client.setPort(port); client.setTarget(QHostAddress::LocalHost);
        client.setSerialSharing(true); client.setEnabled(true); QTRY_VERIFY_WITH_TIMEOUT(client.running(),4000);
        QUdpSocket relay; const QJsonObject body{{"seq",1},{"session","authority-fixture"},{"to","client"},{"n",78}};
        const auto grant=ContestNet::pack("FIELD","authority","serialgrant",body);
        QCOMPARE(relay.writeDatagram(grant,QHostAddress::LocalHost,port),qint64(grant.size()));
        QTRY_VERIFY_WITH_TIMEOUT(client.received()>=1,4000);
        int sequence=1;
        QJsonObject later{{"seq",++sequence},{"session","authority-fixture"},{"to","client"},{"n",79}};
        const auto laterPacket=ContestNet::pack("FIELD","authority","serialgrant",later);
        QCOMPARE(relay.writeDatagram(laterPacket,QHostAddress::LocalHost,port),qint64(laterPacket.size()));
        for (const int invalid : {0,-1,std::numeric_limits<int>::max()}) {
            QJsonObject bad{{"seq",++sequence},{"session","authority-fixture"},{"to","client"},{"n",invalid}};
            const auto packet=ContestNet::pack("FIELD","authority","serialgrant",bad);
            QCOMPARE(relay.writeDatagram(packet,QHostAddress::LocalHost,port),qint64(packet.size()));
        }
        QTRY_VERIFY_WITH_TIMEOUT(client.received()>=5,4000);
        QCOMPARE(client.takeSerial(1),78);
        QJsonObject repeated{{"seq",++sequence},{"session","authority-fixture"},{"to","client"},{"n",78}};
        const auto repeatedPacket=ContestNet::pack("FIELD","authority","serialgrant",repeated);
        QCOMPARE(relay.writeDatagram(repeatedPacket,QHostAddress::LocalHost,port),qint64(repeatedPacket.size()));
        QTRY_VERIFY_WITH_TIMEOUT(client.received()>=6,4000);
        QCOMPARE(client.takeSerial(1),80); QCOMPARE(db.qsoCount(),qint64(0)); client.setEnabled(false);
    }
    void authorityHonoursActivationCounterForPeer()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("RestartedSerialAuthority"); QCoreApplication::setApplicationName("SerialFloor"); QSettings().setValue("net/enabled",false);
        const QString path=dir.filePath("authority.sqlite");
        { LogDatabase initial; QVERIFY(initial.open(path)); decolog::app::ActivationController::Context activationCtx; activationCtx.db=&initial;
          decolog::app::ActivationController activation(std::move(activationCtx));
          QVERIFY(activation.start({{"kind","contest"},{"contestId","TEST"},{"serialEnabled",true},{"sharedSerial",true},{"nextSerial",78}}).isEmpty()); }
        LogDatabase db; QVERIFY(db.open(path)); decolog::app::ActivationController::Context activationCtx; activationCtx.db=&db;
        decolog::app::ActivationController activation(std::move(activationCtx)); activation.load();
        QVERIFY(activation.active()); QCOMPARE(activation.nextSerial(),78);
        QUdpSocket portProbe; QVERIFY(portProbe.bind(QHostAddress::LocalHost,0)); const auto port=portProbe.localPort(); portProbe.close();
        bool exhaustedFloor=false; QString activity;
        NetController::Context ctx; ctx.db=&db; ctx.nextContestSerial=[&] { return exhaustedFloor ? std::numeric_limits<int>::max() : activation.nextSerial(); };
        ctx.activity=[&](const QString&,const QString& message,const QString& level) { if (level=="error") activity=message; };
        NetController authority(ctx); authority.setIdForTests("authority"); authority.setGroup("FIELD");
        authority.setPort(port); authority.setTarget(QHostAddress::LocalHost); authority.setSerialSharing(true); authority.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(authority.running(),4000);
        QUdpSocket peer; const QJsonObject body{{"seq",1},{"session","peer-fixture"}};
        const auto request=ContestNet::pack("FIELD","client","serialreq",body);
        QCOMPARE(peer.writeDatagram(request,QHostAddress::LocalHost,port),qint64(request.size()));
        QTRY_VERIFY_WITH_TIMEOUT(authority.received()>=1,4000);
        QCOMPARE(authority.takeSerial(1),79);
        exhaustedFloor=true; QJsonObject exhausted{{"seq",2},{"session","peer-fixture"}};
        const auto exhaustedRequest=ContestNet::pack("FIELD","client","serialreq",exhausted);
        QCOMPARE(peer.writeDatagram(exhaustedRequest,QHostAddress::LocalHost,port),qint64(exhaustedRequest.size()));
        QTRY_VERIFY_WITH_TIMEOUT(!activity.isEmpty(),4000); QVERIFY(activity.contains("no grant sent"));
        QCOMPARE(authority.takeSerial(1),80); authority.setEnabled(false);
    }
    void sharedSerialRecoveryGatesAllocationAndRestoresWatermark()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("LegacySerialRecovery"); QCoreApplication::setApplicationName("Recover"); QSettings().setValue("net/enabled",false);
        const QString path=dir.filePath("authority.sqlite");
        { LogDatabase old; QVERIFY(old.open(path)); QVERIFY(old.reserveContestSerial("legacy:activation-fixture:authority","client","request",78).ok); }
        LogDatabase db; QVERIFY(db.open(path)); NetController::Context ctx; ctx.db=&db;
        ctx.sharedSerialSession=[] { return QStringLiteral("activation-fixture"); };
        NetController authority(ctx); authority.setIdForTests("authority"); authority.setSerialSharing(true);
        QCOMPARE(authority.takeSerial(1),0);
        QTRY_VERIFY_WITH_TIMEOUT(authority.serialRecoveryReady(),10000);
        QCOMPARE(authority.takeSerial(1),79); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void sharedSerialRecoveryReadFailureBlocksAndRetries()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("LegacySerialRecoveryFailure"); QCoreApplication::setApplicationName("Recover"); QSettings().setValue("net/enabled",false);
        LogDatabase db; QVERIFY(db.open(dir.filePath("authority.sqlite"))); QSqlQuery q(db.connection());
        QVERIFY(q.exec("ALTER TABLE contest_serial_reservation RENAME TO hidden_serial_reservation"));
        QString activity; NetController::Context ctx; ctx.db=&db; ctx.sharedSerialSession=[] { return QStringLiteral("activation-fixture"); };
        ctx.activity=[&](const QString&,const QString& message,const QString& level) { if (level=="error") activity=message; };
        NetController authority(ctx); authority.setIdForTests("authority"); authority.setSerialSharing(true);
        QTRY_VERIFY_WITH_TIMEOUT(!activity.isEmpty(),10000); QVERIFY(!authority.serialRecoveryReady());
        QVERIFY(q.exec("ALTER TABLE hidden_serial_reservation RENAME TO contest_serial_reservation"));
        QCOMPARE(authority.takeSerial(1),0); QTRY_VERIFY_WITH_TIMEOUT(authority.serialRecoveryReady(),10000);
        QCOMPARE(authority.takeSerial(1),1); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void peerRequestDuringSerialRecoveryUsesRecoveredWatermark()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("LegacySerialRecoveryPeer"); QCoreApplication::setApplicationName("Recover"); QSettings().setValue("net/enabled",false);
        LogDatabase db; QVERIFY(db.open(dir.filePath("authority.sqlite")));
        QVERIFY(db.reserveContestSerial("legacy:activation-fixture:authority","client","old",78).ok);
        QUdpSocket portProbe; QVERIFY(portProbe.bind(QHostAddress::LocalHost,0)); const auto port=portProbe.localPort(); portProbe.close();
        NetController::Context ctx; ctx.db=&db; ctx.sharedSerialSession=[] { return QStringLiteral("activation-fixture"); };
        NetController authority(ctx); authority.setIdForTests("authority"); authority.setGroup("FIELD"); authority.setPort(port);
        authority.setTarget(QHostAddress::LocalHost); authority.setEnabled(true); QTRY_VERIFY_WITH_TIMEOUT(authority.running(),4000);
        authority.setSerialSharing(true); QUdpSocket peer; const QJsonObject body{{"seq",1},{"session","peer-fixture"}};
        const auto request=ContestNet::pack("FIELD","client","serialreq",body);
        QCOMPARE(peer.writeDatagram(request,QHostAddress::LocalHost,port),qint64(request.size()));
        QTRY_VERIFY_WITH_TIMEOUT(authority.serialRecoveryReady() && authority.received()>=1,10000);
        QTRY_VERIFY_WITH_TIMEOUT(!authority.serialReservationBusy(),10000);
        QCOMPARE(authority.takeSerial(1),80); QCOMPARE(db.qsoCount(),qint64(0)); authority.setEnabled(false);
    }
    void legacyPeerGrantsSurviveAuthorityRecreation()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("LegacySerialPersistence"); QCoreApplication::setApplicationName("Authority"); QSettings().setValue("net/enabled",false);
        LogDatabase db; QVERIFY(db.open(dir.filePath("authority.sqlite")));
        QUdpSocket portProbe; QVERIFY(portProbe.bind(QHostAddress::LocalHost,0)); const auto port=portProbe.localPort(); portProbe.close();
        NetController::Context ctx; ctx.db=&db; ctx.nextContestSerial=[] { return 78; }; ctx.sharedSerialSession=[] { return QStringLiteral("activation-fixture"); };
        const auto savedSerials=[&] { QList<int> values; QSqlQuery q(db.connection());
            if (q.exec("SELECT serial FROM contest_serial_reservation WHERE scope LIKE 'legacy:%' ORDER BY serial")) while (q.next()) values << q.value(0).toInt(); return values; };
        QUdpSocket peer;
        for (int cycle=0;cycle<2;++cycle) {
            QSettings().setValue("net/enabled",false); NetController authority(ctx); authority.setIdForTests("authority");
            authority.setGroup("FIELD"); authority.setPort(port); authority.setTarget(QHostAddress::LocalHost);
            authority.setSerialSharing(true); authority.setEnabled(true); QTRY_VERIFY_WITH_TIMEOUT(authority.running(),4000);
            const QJsonObject body{{"seq",cycle+1},{"session","peer-fixture"}};
            const auto request=ContestNet::pack("FIELD","client","serialreq",body);
            QCOMPARE(peer.writeDatagram(request,QHostAddress::LocalHost,port),qint64(request.size()));
            QTRY_COMPARE_WITH_TIMEOUT(savedSerials().size(),cycle+1,10000);
            QTRY_VERIFY_WITH_TIMEOUT(!authority.serialReservationBusy(),10000);
            QCOMPARE(authority.takeSerial(1),79+cycle);
            authority.setEnabled(false); QCoreApplication::processEvents();
        }
        QCOMPARE(savedSerials(),QList<int>({78,79})); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void pendingLegacyGrantBlocksLocalSerialUntilCommit()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("LegacySerialPending"); QCoreApplication::setApplicationName("Authority"); QSettings().setValue("net/enabled",false);
        LogDatabase db; QVERIFY(db.open(dir.filePath("authority.sqlite"))); QUdpSocket portProbe;
        QVERIFY(portProbe.bind(QHostAddress::LocalHost,0)); const auto port=portProbe.localPort(); portProbe.close();
        NetController::Context ctx; ctx.db=&db; ctx.nextContestSerial=[] { return 78; }; ctx.sharedSerialSession=[] { return QStringLiteral("activation-fixture"); };
        NetController authority(ctx); authority.setIdForTests("authority"); authority.setGroup("FIELD"); authority.setPort(port);
        authority.setTarget(QHostAddress::LocalHost); authority.setSerialSharing(true); authority.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(authority.running() && authority.serialRecoveryReady(),10000);
        QSqlQuery lock(db.connection()); QVERIFY(lock.exec("BEGIN IMMEDIATE"));
        QUdpSocket peer; const QJsonObject body{{"seq",1},{"session","peer-fixture"}};
        const auto request=ContestNet::pack("FIELD","client","serialreq",body);
        QCOMPARE(peer.writeDatagram(request,QHostAddress::LocalHost,port),qint64(request.size()));
        QTRY_VERIFY_WITH_TIMEOUT(authority.serialReservationBusy(),4000);
        QCOMPARE(authority.takeSerial(1),0); QVERIFY(db.connection().commit());
        QTRY_VERIFY_WITH_TIMEOUT(!authority.serialReservationBusy(),10000);
        QSqlQuery verify(db.connection()); QVERIFY(verify.exec("SELECT serial FROM contest_serial_reservation")); QVERIFY(verify.next()); QCOMPARE(verify.value(0).toInt(),78);
        QCOMPARE(authority.takeSerial(1),79); QCOMPARE(db.qsoCount(),qint64(0)); authority.setEnabled(false);
    }
    void legacyGrantWriteFailureDoesNotSendOrConsume()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("LegacySerialWriteFailure"); QCoreApplication::setApplicationName("Authority"); QSettings().setValue("net/enabled",false);
        LogDatabase db; QVERIFY(db.open(dir.filePath("authority.sqlite"))); QUdpSocket portProbe;
        QVERIFY(portProbe.bind(QHostAddress::LocalHost,0)); const auto port=portProbe.localPort(); portProbe.close();
        QString activity; NetController::Context ctx; ctx.db=&db; ctx.nextContestSerial=[] { return 78; };
        ctx.sharedSerialSession=[] { return QStringLiteral("activation-fixture"); };
        ctx.activity=[&](const QString&,const QString& message,const QString& level) { if (level=="error") activity=message; };
        NetController authority(ctx); authority.setIdForTests("authority"); authority.setGroup("FIELD"); authority.setPort(port);
        authority.setTarget(QHostAddress::LocalHost); authority.setSerialSharing(true); authority.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(authority.running() && authority.serialRecoveryReady(),10000);
        QSqlQuery q(db.connection()); QVERIFY(q.exec("CREATE TRIGGER fail_legacy_grant BEFORE INSERT ON contest_serial_reservation BEGIN SELECT RAISE(FAIL,'injected'); END"));
        QUdpSocket peer; const auto sendRequest=[&](int seq) { const auto packet=ContestNet::pack("FIELD","client","serialreq",QJsonObject{{"seq",seq},{"session","peer-fixture"}}); return peer.writeDatagram(packet,QHostAddress::LocalHost,port)==packet.size(); };
        const int sentBefore=authority.sent(); QVERIFY(sendRequest(1)); QTRY_VERIFY_WITH_TIMEOUT(!activity.isEmpty(),10000);
        QCOMPARE(authority.sent(),sentBefore); QVERIFY(q.exec("SELECT COUNT(*) FROM contest_serial_reservation")); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),0); q.finish();
        QVERIFY(q.exec("DROP TRIGGER fail_legacy_grant")); QVERIFY(sendRequest(2));
        QTRY_VERIFY_WITH_TIMEOUT(authority.sent()>sentBefore && !authority.serialReservationBusy(),10000);
        QVERIFY(q.exec("SELECT serial FROM contest_serial_reservation")); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),78);
        QCOMPARE(authority.takeSerial(1),79); authority.setEnabled(false);
    }
    void sessionChangeDuringLegacyReservationDiscardsReply()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("LegacySerialSwitch"); QCoreApplication::setApplicationName("Authority"); QSettings().setValue("net/enabled",false);
        LogDatabase db; QVERIFY(db.open(dir.filePath("authority.sqlite"))); QUdpSocket probe;
        QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const auto port=probe.localPort(); probe.close();
        QString session="first"; NetController::Context ctx; ctx.db=&db; ctx.nextContestSerial=[] { return 78; };
        ctx.sharedSerialSession=[&] { return session; };
        NetController authority(ctx); authority.setIdForTests("authority"); authority.setGroup("FIELD"); authority.setPort(port);
        authority.setTarget(QHostAddress::LocalHost); authority.setSerialSharing(true); authority.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(authority.running() && authority.serialRecoveryReady(),10000);
        QSqlQuery lock(db.connection()); QVERIFY(lock.exec("BEGIN IMMEDIATE"));
        QUdpSocket peer; const auto packet=ContestNet::pack("FIELD","client","serialreq",QJsonObject{{"seq",1},{"session","peer-fixture"}});
        const int before=authority.sent(); QCOMPARE(peer.writeDatagram(packet,QHostAddress::LocalHost,port),qint64(packet.size()));
        QTRY_VERIFY_WITH_TIMEOUT(authority.serialReservationBusy(),4000); session="second";
        QVERIFY(db.connection().commit()); QTRY_VERIFY_WITH_TIMEOUT(!authority.serialReservationBusy(),10000);
        QCOMPARE(authority.sent(),before);
        QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT scope,serial FROM contest_serial_reservation"));
        QVERIFY(q.next()); QCOMPARE(q.value(0).toString(),QString("legacy:first:authority")); QCOMPARE(q.value(1).toInt(),78); QVERIFY(!q.next());
        QCOMPARE(authority.takeSerial(78),0); QTRY_VERIFY_WITH_TIMEOUT(authority.serialRecoveryReady(),10000);
        QCOMPARE(authority.takeSerial(78),78); authority.setEnabled(false);
    }
    void sharingRestartDuringLegacyReservationDiscardsReply()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("LegacySerialRestartSharing"); QCoreApplication::setApplicationName("Authority"); QSettings().setValue("net/enabled",false);
        LogDatabase db; QVERIFY(db.open(dir.filePath("authority.sqlite"))); QUdpSocket probe;
        QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const auto port=probe.localPort(); probe.close();
        NetController::Context ctx; ctx.db=&db; ctx.nextContestSerial=[] { return 78; }; ctx.sharedSerialSession=[] { return QStringLiteral("session"); };
        NetController authority(ctx); authority.setIdForTests("authority"); authority.setGroup("FIELD"); authority.setPort(port);
        authority.setTarget(QHostAddress::LocalHost); authority.setSerialSharing(true); authority.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(authority.running() && authority.serialRecoveryReady(),10000);
        QSqlQuery lock(db.connection()); QVERIFY(lock.exec("BEGIN IMMEDIATE"));
        QUdpSocket peer; const auto packet=ContestNet::pack("FIELD","client","serialreq",QJsonObject{{"seq",1},{"session","peer-fixture"}});
        const int before=authority.sent(); QCOMPARE(peer.writeDatagram(packet,QHostAddress::LocalHost,port),qint64(packet.size()));
        QTRY_VERIFY_WITH_TIMEOUT(authority.serialReservationBusy(),4000);
        authority.setSerialSharing(false); authority.setSerialSharing(true);
        QVERIFY(db.connection().commit()); QTRY_VERIFY_WITH_TIMEOUT(!authority.serialReservationBusy(),10000);
        QCOMPARE(authority.sent(),before); QTRY_VERIFY_WITH_TIMEOUT(authority.serialRecoveryReady(),10000);
        QCOMPARE(authority.takeSerial(1),79); authority.setEnabled(false);
    }
    void networkRestartDuringLegacyReservationDiscardsReply()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("LegacySerialRestartNetwork"); QCoreApplication::setApplicationName("Authority"); QSettings().setValue("net/enabled",false);
        LogDatabase db; QVERIFY(db.open(dir.filePath("authority.sqlite"))); QUdpSocket probe;
        QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const auto port=probe.localPort(); probe.close();
        NetController::Context ctx; ctx.db=&db; ctx.nextContestSerial=[] { return 78; }; ctx.sharedSerialSession=[] { return QStringLiteral("session"); };
        NetController authority(ctx); authority.setIdForTests("authority"); authority.setGroup("FIELD"); authority.setPort(port);
        authority.setTarget(QHostAddress::LocalHost); authority.setSerialSharing(true); authority.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(authority.running() && authority.serialRecoveryReady(),10000);
        QSqlQuery lock(db.connection()); QVERIFY(lock.exec("BEGIN IMMEDIATE"));
        QUdpSocket peer; const auto packet=ContestNet::pack("FIELD","client","serialreq",QJsonObject{{"seq",1},{"session","peer-fixture"}});
        QCOMPARE(peer.writeDatagram(packet,QHostAddress::LocalHost,port),qint64(packet.size()));
        QTRY_VERIFY_WITH_TIMEOUT(authority.serialReservationBusy(),4000);
        authority.setEnabled(false); authority.setEnabled(true); QTRY_VERIFY_WITH_TIMEOUT(authority.running(),4000);
        const int before=authority.sent(); QVERIFY(db.connection().commit());
        QTRY_VERIFY_WITH_TIMEOUT(!authority.serialReservationBusy(),10000); QCOMPARE(authority.sent(),before);
        QTRY_VERIFY_WITH_TIMEOUT(authority.serialRecoveryReady(),10000);
        QCOMPARE(authority.takeSerial(1),79); authority.setEnabled(false);
    }
    void automaticLegacyGrantThroughLocalRelay()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("LegacyAutoRelay"); QCoreApplication::setApplicationName("Controllers"); QSettings().setValue("net/enabled",false);
        LogDatabase authorityDb, clientDb; QVERIFY(authorityDb.open(dir.filePath("authority.sqlite"))); QVERIFY(clientDb.open(dir.filePath("client.sqlite")));
        QUdpSocket pa,pb,relay; QVERIFY(pa.bind(QHostAddress::LocalHost,0)); QVERIFY(pb.bind(QHostAddress::LocalHost,0)); QVERIFY(relay.bind(QHostAddress::LocalHost,0));
        const auto authorityPort=pa.localPort(), clientPort=pb.localPort(), relayPort=relay.localPort(); pa.close(); pb.close();
        NetController::Context aCtx; aCtx.db=&authorityDb; aCtx.nextContestSerial=[] { return 78; }; aCtx.sharedSerialSession=[] { return QStringLiteral("session"); };
        NetController::Context bCtx; bCtx.db=&clientDb; NetController authority(aCtx), client(bCtx);
        authority.setIdForTests("a-authority"); client.setIdForTests("z-client"); authority.setGroup("FIELD"); client.setGroup("FIELD");
        authority.setPort(authorityPort); client.setPort(clientPort);
        for (auto* node : {&authority,&client}) { node->setTarget(QHostAddress::LocalHost); node->setTargetPortForTests(relayPort); node->setSerialSharing(true); node->setEnabled(true); }
        QByteArray grant; bool requested=false, allocated=false; int fallback=0; QElapsedTimer timer; timer.start();
        while (grant.isEmpty() && timer.elapsed()<12000) {
            QCoreApplication::processEvents();
            if (!allocated && client.running() && !client.isSerialServer()) { fallback=client.takeSerial(1); allocated=true; }
            while (relay.hasPendingDatagrams()) {
                QByteArray packet(relay.pendingDatagramSize(),Qt::Uninitialized); relay.readDatagram(packet.data(),packet.size());
                QString from,type; QJsonObject body; if (!ContestNet::unpack(packet,"FIELD",&from,&type,&body)) continue;
                if (from=="z-client" && type=="serialreq") requested=true;
                if (from=="a-authority" && type=="serialgrant" && body.value("to").toString()=="z-client") { grant=packet; continue; }
                if (from=="a-authority" || from=="z-client") relay.writeDatagram(packet,QHostAddress::LocalHost,from=="a-authority" ? clientPort : authorityPort);
            }
            if (grant.isEmpty()) QTest::qWait(10);
        }
        QVERIFY(requested); QVERIFY(!grant.isEmpty()); QVERIFY(!client.isSerialServer()); QVERIFY(authority.isSerialServer());
        QCOMPARE(authorityDb.contestSerialHighWater("legacy:session:a-authority").value_or(0),78);
        QVERIFY(allocated); QCOMPARE(fallback,1);
        const int receivedBefore=client.received(); QCOMPARE(relay.writeDatagram(grant,QHostAddress::LocalHost,clientPort),qint64(grant.size()));
        QTRY_VERIFY_WITH_TIMEOUT(client.received()>receivedBefore,4000); QCOMPARE(client.takeSerial(1),78);
        authority.setEnabled(false); client.setEnabled(false);
    }
    void legacyGrantDeliveredThroughLocalRelay()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("LegacySerialRelay"); QCoreApplication::setApplicationName("Controllers"); QSettings().setValue("net/enabled",false);
        LogDatabase authorityDb, clientDb; QVERIFY(authorityDb.open(dir.filePath("authority.sqlite"))); QVERIFY(clientDb.open(dir.filePath("client.sqlite")));
        QUdpSocket probeA, probeB, relay; QVERIFY(probeA.bind(QHostAddress::LocalHost,0)); QVERIFY(probeB.bind(QHostAddress::LocalHost,0)); QVERIFY(relay.bind(QHostAddress::LocalHost,0));
        const auto authorityPort=probeA.localPort(), clientPort=probeB.localPort(), relayPort=relay.localPort(); probeA.close(); probeB.close();
        NetController::Context aCtx; aCtx.db=&authorityDb; aCtx.nextContestSerial=[] { return 78; }; aCtx.sharedSerialSession=[] { return QStringLiteral("session"); };
        NetController::Context bCtx; bCtx.db=&clientDb; NetController authority(aCtx), client(bCtx);
        authority.setIdForTests("authority"); client.setIdForTests("client"); authority.setGroup("FIELD"); client.setGroup("FIELD");
        authority.setPort(authorityPort); client.setPort(clientPort); authority.setTarget(QHostAddress::LocalHost); client.setTarget(QHostAddress::LocalHost);
        authority.setTargetPortForTests(relayPort); authority.setSerialSharing(true); client.setSerialSharing(true); authority.setEnabled(true); client.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(authority.running() && client.running() && authority.serialRecoveryReady(),10000);
        QCOMPARE(client.takeSerial(1),1);
        QUdpSocket requestSocket; const auto request=ContestNet::pack("FIELD","client","serialreq",QJsonObject{{"seq",1},{"session","fixture"}});
        QCOMPARE(requestSocket.writeDatagram(request,QHostAddress::LocalHost,authorityPort),qint64(request.size()));
        QByteArray grant; QElapsedTimer timer; timer.start();
        while (grant.isEmpty() && timer.elapsed()<5000) {
            QCoreApplication::processEvents();
            while (relay.hasPendingDatagrams()) {
                QByteArray packet(relay.pendingDatagramSize(),Qt::Uninitialized); relay.readDatagram(packet.data(),packet.size());
                QString from,type; QJsonObject body;
                if (ContestNet::unpack(packet,"FIELD",&from,&type,&body) && type=="serialgrant" && body.value("to").toString()=="client") grant=packet;
            }
            if (grant.isEmpty()) QTest::qWait(10);
        }
        QVERIFY(!grant.isEmpty()); QCOMPARE(authorityDb.contestSerialHighWater("legacy:session:authority").value_or(0),78);
        QCOMPARE(relay.writeDatagram(grant,QHostAddress::LocalHost,clientPort),qint64(grant.size()));
        QTRY_VERIFY_WITH_TIMEOUT(client.received()>0,4000); QCOMPARE(client.takeSerial(1),78);
        authority.setEnabled(false); client.setEnabled(false);
    }
    void newPeerRequestDuringNetworkRestartIsServed()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("LegacySerialRestartQueue"); QCoreApplication::setApplicationName("Authority"); QSettings().setValue("net/enabled",false);
        LogDatabase db; QVERIFY(db.open(dir.filePath("authority.sqlite"))); QUdpSocket probe;
        QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const auto port=probe.localPort(); probe.close();
        NetController::Context ctx; ctx.db=&db; ctx.nextContestSerial=[] { return 78; }; ctx.sharedSerialSession=[] { return QStringLiteral("session"); };
        NetController authority(ctx); authority.setIdForTests("authority"); authority.setGroup("FIELD"); authority.setPort(port);
        authority.setTarget(QHostAddress::LocalHost); authority.setSerialSharing(true); authority.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(authority.running() && authority.serialRecoveryReady(),10000);
        QSqlQuery lock(db.connection()); QVERIFY(lock.exec("BEGIN IMMEDIATE")); QUdpSocket peer;
        const auto oldRequest=ContestNet::pack("FIELD","old-client","serialreq",QJsonObject{{"seq",1},{"session","old"}});
        QCOMPARE(peer.writeDatagram(oldRequest,QHostAddress::LocalHost,port),qint64(oldRequest.size()));
        QTRY_VERIFY_WITH_TIMEOUT(authority.serialReservationBusy(),4000);
        authority.setEnabled(false); authority.setEnabled(true); QVERIFY(authority.running());
        const auto newRequest=ContestNet::pack("FIELD","new-client","serialreq",QJsonObject{{"seq",1},{"session","new"}});
        QCOMPARE(peer.writeDatagram(newRequest,QHostAddress::LocalHost,port),qint64(newRequest.size()));
        QTest::qWait(100); QVERIFY(db.connection().commit());
        QTRY_VERIFY_WITH_TIMEOUT(!authority.serialReservationBusy() && authority.serialRecoveryReady(),10000);
        QTRY_COMPARE_WITH_TIMEOUT(db.contestSerialHighWater("legacy:session:authority").value_or(0),79,5000);
        QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT serial, requester FROM contest_serial_reservation ORDER BY serial"));
        QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),78); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),79);
        QCOMPARE(q.value(1).toString(),QString("new-client")); QVERIFY(!q.next()); authority.setEnabled(false);
    }
    void networkRestartInvalidatesPendingSerialRecovery()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("LegacySerialRecoveryRestart"); QCoreApplication::setApplicationName("Authority"); QSettings().setValue("net/enabled",false);
        LogDatabase db; QVERIFY(db.open(dir.filePath("authority.sqlite"))); QUdpSocket probe;
        QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const auto port=probe.localPort(); probe.close();
        QSemaphore readDone, continueRead; std::atomic<int> reads{0};
        NetController::Context ctx; ctx.db=&db; ctx.sharedSerialSession=[] { return QStringLiteral("session"); };
        ctx.serialRecoveryReadForTests=[&] { if (reads.fetch_add(1)==0) { readDone.release(); continueRead.tryAcquire(1,5000); } };
        NetController authority(ctx); authority.setIdForTests("authority"); authority.setGroup("FIELD"); authority.setPort(port);
        authority.setTarget(QHostAddress::LocalHost); authority.setSerialSharing(true);
        QVERIFY(readDone.tryAcquire(1,4000));
        QVERIFY(db.reserveContestSerial("legacy:session:authority","client","request",78).ok);
        authority.setEnabled(true); QVERIFY(authority.running());
        continueRead.release();
        QTRY_VERIFY_WITH_TIMEOUT(authority.serialRecoveryReady(),10000);
        QCOMPARE(authority.takeSerial(1),79); QCOMPARE(reads.load(),2); authority.setEnabled(false);
    }
    void legacyPeerGrantSurvivesProcessRestart()
    {
        using namespace decolog::core; using decolog::app::NetController;
        const QString childPath=qEnvironmentVariable("DECOLOG_LEGACY_SERIAL_RESTART_DB");
        if (!childPath.isEmpty()) {
            QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,QFileInfo(childPath).absolutePath());
            QCoreApplication::setOrganizationName("LegacySerialProcess"); QCoreApplication::setApplicationName("Authority"); QSettings().setValue("net/enabled",false);
            LogDatabase db; QVERIFY(db.open(childPath)); QUdpSocket probe; QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const auto port=probe.localPort(); probe.close();
            NetController::Context ctx; ctx.db=&db; ctx.nextContestSerial=[] { return 78; }; ctx.sharedSerialSession=[] { return QStringLiteral("activation-fixture"); };
            NetController authority(ctx); authority.setIdForTests("authority"); authority.setGroup("FIELD"); authority.setPort(port);
            authority.setTarget(QHostAddress::LocalHost); authority.setSerialSharing(true); authority.setEnabled(true);
            QTRY_VERIFY_WITH_TIMEOUT(authority.running() && authority.serialRecoveryReady(),10000);
            QUdpSocket peer; const auto packet=ContestNet::pack("FIELD","client","serialreq",QJsonObject{{"seq",1},{"session","peer-fixture"}});
            const int before=authority.sent(); QCOMPARE(peer.writeDatagram(packet,QHostAddress::LocalHost,port),qint64(packet.size()));
            QTRY_VERIFY_WITH_TIMEOUT(authority.sent()>before && !authority.serialReservationBusy(),10000);
            authority.setEnabled(false); return;
        }
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("authority.sqlite");
        for (int iteration=0;iteration<2;++iteration) {
            QProcess child; auto env=QProcessEnvironment::systemEnvironment(); env.insert("DECOLOG_LEGACY_SERIAL_RESTART_DB",path); child.setProcessEnvironment(env);
            child.start(QCoreApplication::applicationFilePath(),{"legacyPeerGrantSurvivesProcessRestart"}); QVERIFY(child.waitForStarted(10000));
            QVERIFY(child.waitForFinished(30000)); QVERIFY2(child.exitStatus()==QProcess::NormalExit && child.exitCode()==0,child.readAllStandardOutput().constData());
        }
        LogDatabase db; QVERIFY(db.open(path)); QSqlQuery q(db.connection());
        QVERIFY(q.exec("SELECT serial FROM contest_serial_reservation WHERE scope LIKE 'legacy:%' ORDER BY serial"));
        QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),78); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),79); QVERIFY(!q.next());
        QCOMPARE(db.qsoCount(),qint64(0));
    }

    void skedBacklogDoesNotSpinWhenAllClaimsFail()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("SkedFailureTest"); QCoreApplication::setApplicationName("Reminders"); QSettings().setValue("net/enabled",false);
        LogDatabase db; QVERIFY(db.open(dir.filePath("skeds.sqlite"))); int messages=0;
        NetController::Context ctx; ctx.db=&db; ctx.activity=[&](const QString& cat,const QString&,const QString&) { if(cat=="SKED") ++messages; };
        NetController net(ctx); net.setIdForTests("receiver"); QVERIFY(net.configureHandoffScope("event").isEmpty()); QCoreApplication::processEvents();
        const auto now=QDateTime::currentDateTimeUtc(); QVERIFY(db.connection().transaction()); QSqlQuery q(db.connection()); QVERIFY(q.prepare("INSERT INTO app_setting(key,value) VALUES(?,?)"));
        for (int i=1;i<=65;++i) {
            const QString id=QStringLiteral("00000000-0000-0000-0000-%1").arg(i,12,16,QLatin1Char('0'));
            contesthandoff::Offer o{id,"event","sender","receiver",QStringLiteral("K%1AAA").arg(i),14025000,now.toString(Qt::ISODate)}; o.scheduledUtc=now.addSecs(120).toString(Qt::ISODate);
            const auto frame=contesthandoff::offerFrame(o); QVERIFY(!frame.isEmpty());
            q.bindValue(0,"contest_handoff.in."+id); q.bindValue(1,QString::fromUtf8(QJsonDocument(frame).toJson(QJsonDocument::Compact))); QVERIFY(q.exec());
            q.bindValue(0,"contest_handoff.state."+id); q.bindValue(1,"accepted"); QVERIFY(q.exec());
        }
        QVERIFY(db.connection().commit()); QVERIFY(q.exec("CREATE TABLE sked_attempt_counter(n INTEGER NOT NULL)")); QVERIFY(q.exec("INSERT INTO sked_attempt_counter VALUES(0)"));
        QVERIFY(q.exec("CREATE TRIGGER reject_all_sked BEFORE INSERT ON app_setting WHEN NEW.key LIKE 'contest_handoff.reminder.%' BEGIN UPDATE sked_attempt_counter SET n=n+1; SELECT RAISE(FAIL,'injected'); END"));
        net.checkSkedReminders(now); QTest::qWait(250); QVERIFY(q.exec("SELECT n FROM sked_attempt_counter")); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),64);
        QCOMPARE(messages,0); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void skedBacklogContinuesWithoutWaitingThirtySeconds()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("SkedBacklogTest"); QCoreApplication::setApplicationName("Reminders"); QSettings().setValue("net/enabled",false);
        LogDatabase db; QVERIFY(db.open(dir.filePath("skeds.sqlite"))); QStringList messages;
        NetController::Context ctx; ctx.db=&db; ctx.activity=[&](const QString& cat,const QString& message,const QString&) { if(cat=="SKED") messages << message; };
        NetController net(ctx); net.setIdForTests("receiver"); QVERIFY(net.configureHandoffScope("event").isEmpty()); QCoreApplication::processEvents();
        const auto now=QDateTime::currentDateTimeUtc(); const auto due=now.addSecs(120).toString(Qt::ISODate);
        QVERIFY(db.connection().transaction()); QSqlQuery q(db.connection()); QVERIFY(q.prepare("INSERT INTO app_setting(key,value) VALUES(?,?)"));
        for (int i=1;i<=130;++i) {
            const QString id=QStringLiteral("00000000-0000-0000-0000-%1").arg(i,12,16,QLatin1Char('0'));
            contesthandoff::Offer o{id,"event","sender","receiver",QStringLiteral("K%1AAA").arg(i),14025000,now.toString(Qt::ISODate)}; o.scheduledUtc=due;
            const auto frame=contesthandoff::offerFrame(o); QVERIFY(!frame.isEmpty());
            q.bindValue(0,"contest_handoff.in."+id); q.bindValue(1,QString::fromUtf8(QJsonDocument(frame).toJson(QJsonDocument::Compact))); QVERIFY(q.exec());
            q.bindValue(0,"contest_handoff.state."+id); q.bindValue(1,"accepted"); QVERIFY(q.exec());
        }
        QVERIFY(db.connection().commit()); net.checkSkedReminders(now); QCOMPARE(messages.size(),64);
        QTRY_COMPARE_WITH_TIMEOUT(messages.size(),130,3000); QTest::qWait(100); QCOMPARE(messages.size(),130); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void benchmarkSkedReminderScan()
    {
        if (!qEnvironmentVariableIsSet("DECOLOG_BENCH_SKED_SCAN")) QSKIP("Opt-in synthetic timing comparison");
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("SkedBenchmark"); QCoreApplication::setApplicationName("Reminders"); QSettings().setValue("net/enabled",false);
        LogDatabase db; QVERIFY(db.open(dir.filePath("skeds.sqlite"))); QVERIFY(db.connection().transaction()); QSqlQuery q(db.connection());
        QVERIFY(q.prepare("INSERT INTO app_setting(key,value) VALUES(?,?)"));
        for (int i=1;i<=1500;++i) {
            const QString id=QStringLiteral("00000000-0000-0000-0000-%1").arg(i,12,16,QLatin1Char('0'));
            contesthandoff::Offer o{id,"event","sender","receiver",QStringLiteral("K%1AAA").arg(i),14025000,"2026-11-24T12:00:00Z"}; o.scheduledUtc="2030-01-01T12:00:00Z";
            const auto frame=contesthandoff::offerFrame(o); QVERIFY(!frame.isEmpty());
            q.bindValue(0,"contest_handoff.in."+id); q.bindValue(1,QString::fromUtf8(QJsonDocument(frame).toJson(QJsonDocument::Compact))); QVERIFY(q.exec());
            q.bindValue(0,"contest_handoff.state."+id); q.bindValue(1,"accepted"); QVERIFY(q.exec());
        }
        QVERIFY(db.connection().commit()); const auto now=QDateTime::fromString("2030-01-01T12:00:00Z",Qt::ISODate);
        for (int i=0;i<3;++i) {
            int reminders=0; NetController::Context ctx; ctx.db=&db; ctx.activity=[&](const QString& cat,const QString&,const QString&) { if(cat=="SKED") ++reminders; };
            NetController net(ctx); net.setIdForTests("receiver"); QVERIFY(net.configureHandoffScope("event").isEmpty());
            QElapsedTimer timer; timer.start(); net.checkSkedReminders(now); const auto elapsed=timer.elapsed(); QCOMPARE(reminders,64);
            qInfo() << "SKED_SCAN_BENCH offers=1500 reminders=" << reminders << "sample=" << i << "elapsed_ms=" << elapsed;
        }
        QCOMPARE(db.qsoCount(),qint64(0));
    }
    void skedReminderDoesNotStarveLaterOffersAfterFailures()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("SkedFairnessTest"); QCoreApplication::setApplicationName("Reminders"); QSettings().setValue("net/enabled",false);
        LogDatabase db; QVERIFY(db.open(dir.filePath("skeds.sqlite"))); QString last;
        for (int i=1;i<=65;++i) {
            const QString id=QStringLiteral("00000000-0000-0000-0000-%1").arg(i,12,16,QLatin1Char('0'));
            contesthandoff::Offer o{id,"event","sender","receiver",QStringLiteral("K%1AAA").arg(i),14025000,"2026-11-24T12:00:00Z"};
            o.scheduledUtc="2030-01-01T12:00:00Z"; QVERIFY(contesthandoff::receiveOffer(db,"event","receiver","sender",contesthandoff::offerFrame(o)).ok);
            QVERIFY(contesthandoff::setIncomingState(db,"event","receiver",id,"accepted").ok); last=id;
        }
        QSqlQuery q(db.connection()); const QString lastKey="contest_handoff.reminder."+last;
        QVERIFY2(q.exec(QStringLiteral("CREATE TRIGGER reject_sked_reminders BEFORE INSERT ON app_setting WHEN NEW.key LIKE 'contest_handoff.reminder.%%' AND NEW.key != '%1' BEGIN SELECT RAISE(FAIL,'injected'); END").arg(lastKey)),qPrintable(q.lastError().text()));
        QStringList messages; NetController::Context ctx; ctx.db=&db; ctx.activity=[&](const QString& cat,const QString& message,const QString&) { if(cat=="SKED") messages << message; };
        NetController net(ctx); net.setIdForTests("receiver"); QVERIFY(net.configureHandoffScope("event").isEmpty());
        const auto now=QDateTime::fromString("2030-01-01T12:00:00Z",Qt::ISODate);
        net.checkSkedReminders(now); QVERIFY(messages.isEmpty());
        net.checkSkedReminders(now); QCOMPARE(messages.size(),1); QVERIFY(messages.first().contains("K65AAA"));
        net.checkSkedReminders(now); QCOMPARE(messages.size(),1); QCOMPARE(db.qsoCount(),qint64(0));
        QVERIFY(q.exec("DROP TRIGGER reject_sked_reminders")); net.checkSkedReminders(now); net.checkSkedReminders(now);
        QCOMPARE(messages.size(),65); net.checkSkedReminders(now); QCOMPARE(messages.size(),65);
    }
    void skedReminderFiresOnceAndSurvivesReopen()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("SkedReminderTest"); QCoreApplication::setApplicationName("Reminders"); QSettings().setValue("net/enabled",false);
        LogDatabase db; const auto path=dir.filePath("sked.sqlite"); QVERIFY(db.open(path));
        contesthandoff::Offer o{"8f3b7450-8e62-4dbd-8671-001122334455","event","sender","receiver","K1ABC",14025000,"2026-11-24T12:00:00Z"};
        o.scheduledUtc="2026-11-25T18:30:00Z"; QVERIFY(contesthandoff::receiveOffer(db,"event","receiver","sender",contesthandoff::offerFrame(o)).ok);
        QStringList messages; NetController::Context ctx; ctx.db=&db; ctx.activity=[&](const QString& cat,const QString& message,const QString&) { if(cat=="SKED") messages << message; };
        NetController net(ctx); net.setIdForTests("receiver"); QVERIFY(net.configureHandoffScope("event").isEmpty());
        const auto scheduled=QDateTime::fromString(o.scheduledUtc,Qt::ISODate);
        net.checkSkedReminders(scheduled); QVERIFY(messages.isEmpty());
        QVERIFY(net.setHandoffState(o.id,"accepted").isEmpty()); net.checkSkedReminders(scheduled.addSecs(-301)); QVERIFY(messages.isEmpty());
        net.checkSkedReminders(scheduled.addSecs(-300)); QCOMPARE(messages.size(),1); QVERIFY(messages.first().contains("K1ABC"));
        net.checkSkedReminders(scheduled); QCOMPARE(messages.size(),1);
        db.close(); QVERIFY(db.open(path)); QVERIFY(net.configureHandoffScope("event").isEmpty()); net.checkSkedReminders(scheduled); QCOMPARE(messages.size(),1);
        NetController restarted(ctx); restarted.setIdForTests("receiver"); QVERIFY(restarted.configureHandoffScope("event").isEmpty());
        restarted.checkSkedReminders(scheduled); QCOMPARE(messages.size(),2);
        restarted.checkSkedReminders(scheduled); QCOMPARE(messages.size(),2);
        QCOMPARE(db.qsoCount(),qint64(0));
        db.close(); QVERIFY(db.open(dir.filePath("another.sqlite")));
        QVERIFY(contesthandoff::receiveOffer(db,"event","receiver","sender",contesthandoff::offerFrame(o)).ok);
        QVERIFY(contesthandoff::setIncomingState(db,"event","receiver",o.id,"accepted").ok);
        QVERIFY(net.configureHandoffScope("event").isEmpty()); net.checkSkedReminders(scheduled); QCOMPARE(messages.size(),3);
    }
    void addressedHandoffTravelsBetweenControllersAndPersists()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("HandoffTest"); QCoreApplication::setApplicationName("Pair"); QSettings().setValue("net/enabled",false);
        LogDatabase source,target; QVERIFY(source.open(dir.filePath("source.sqlite"))); QVERIFY(target.open(dir.filePath("target.sqlite")));
        QUdpSocket p1,p2; QVERIFY(p1.bind(QHostAddress::LocalHost,0)); QVERIFY(p2.bind(QHostAddress::LocalHost,0)); const auto senderPort=p1.localPort(),receiverPort=p2.localPort(); p1.close(); p2.close();
        NetController::Context aCtx; aCtx.db=&source; NetController a(aCtx); NetController::Context bCtx; bCtx.db=&target; NetController b(bCtx);
        a.setIdForTests("sender"); b.setIdForTests("receiver"); a.setGroup("FIELD"); b.setGroup("FIELD"); a.setPort(senderPort); b.setPort(receiverPort);
        a.setTarget(QHostAddress::LocalHost); b.setTarget(QHostAddress::LocalHost); a.setEnabled(true); b.setEnabled(true);
        QVERIFY(a.configureHandoffScope("cqww-2026").isEmpty()); QVERIFY(b.configureHandoffScope("cqww-2026").isEmpty());
        QVERIFY(!a.sendHandoffOffer("sender","K1ABC",14025000).isEmpty()); QVERIFY(!a.sendHandoffOffer("receiver","bad call",14025000).isEmpty());
        QSignalSpy sent(&a,&NetController::handoffOfferSent), statuses(&b,&NetController::handoffStatusSent); QVERIFY(a.sendHandoffOffer("receiver","K1ABC",14025000).isEmpty()); QCOMPARE(sent.size(),1);
        QCOMPARE(a.handoffOutbox().size(),1); QCOMPARE(b.handoffInbox().size(),0);
        const auto offerId=a.handoffOutbox().first().toMap().value("id").toString(); QVERIFY(!offerId.isEmpty());
        QVERIFY(a.retryHandoffOffer(offerId).isEmpty()); QCOMPARE(sent.size(),2); QCOMPARE(sent.last().first().toJsonObject(),sent.first().first().toJsonObject());
        QCOMPARE(a.handoffOutbox().size(),1); QVERIFY(!a.retryHandoffOffer("missing").isEmpty());
        auto body=sent.first().first().toJsonObject(); QUdpSocket relay;
        auto deliver=[&](int seq) { QJsonObject packet{{"offer",body},{"seq",seq},{"session","relay"}}; const auto bytes=ContestNet::pack("FIELD","sender","handoff_offer_v1",packet); return relay.writeDatagram(bytes,QHostAddress::LocalHost,receiverPort); };
        QVERIFY(b.configureHandoffScope("other-contest").isEmpty()); QVERIFY(deliver(7)>0); QTest::qWait(100); QVERIFY(b.handoffInbox().isEmpty());
        QVERIFY(b.configureHandoffScope("cqww-2026").isEmpty());
        QVERIFY(deliver(1)>0); QTRY_COMPARE_WITH_TIMEOUT(b.handoffInbox().size(),1,3000);
        QTRY_COMPARE(statuses.size(),1);
        auto deliverStatus=[&](int index,int seq) { QJsonObject packet{{"offer",statuses.at(index).at(0).toJsonObject()},{"state",statuses.at(index).at(1).toString()},{"seq",seq},{"session","status-relay"}}; const auto bytes=ContestNet::pack("FIELD","receiver","handoff_state_v1",packet); return relay.writeDatagram(bytes,QHostAddress::LocalHost,senderPort); };
        QVERIFY(deliverStatus(0,1)>0); QTRY_COMPARE_WITH_TIMEOUT(a.handoffOutbox().first().toMap().value("state").toString(),QString("pending"),3000);
        QCOMPARE(b.handoffInbox().first().toMap().value("state").toString(),QString("pending"));
        QVERIFY(!b.setHandoffState(offerId,"completed").isEmpty()); QVERIFY(b.setHandoffState(offerId,"accepted").isEmpty());
        // Drop the first accepted status, as can happen with UDP. Retrying the
        // same offer must elicit the stored status without creating another.
        QCOMPARE(statuses.size(),2);
        QCOMPARE(a.handoffOutbox().first().toMap().value("state").toString(),QString("pending"));
        QVERIFY(deliver(2)>0); QTRY_COMPARE_WITH_TIMEOUT(statuses.size(),3,3000);
        QCOMPARE(b.handoffInbox().size(),1);
        QCOMPARE(statuses.last().at(1).toString(),QString("accepted"));
        QVERIFY(deliverStatus(2,2)>0); QTRY_COMPARE_WITH_TIMEOUT(a.handoffOutbox().first().toMap().value("state").toString(),QString("accepted"),3000);
        QCOMPARE(b.handoffInbox().first().toMap().value("call").toString(),QString("K1ABC"));
        QSqlQuery corrupt(target.connection()); QVERIFY(corrupt.exec("INSERT INTO app_setting(key,value) VALUES('contest_handoff.in.bad','broken')"));
        QVERIFY(!b.handoffError().isEmpty()); QVERIFY(b.handoffInbox().isEmpty());
        QVERIFY(corrupt.exec("DELETE FROM app_setting WHERE key='contest_handoff.in.bad'")); QVERIFY(b.handoffError().isEmpty());
        QCOMPARE(source.qsoCount(),qint64(0)); QCOMPARE(target.qsoCount(),qint64(0));
        a.setEnabled(false); b.setEnabled(false); source.close(); target.close(); QVERIFY(source.open(dir.filePath("source.sqlite"))); QVERIFY(target.open(dir.filePath("target.sqlite")));
        QVERIFY(a.handoffOutbox().isEmpty()); QVERIFY(b.handoffInbox().isEmpty()); QVERIFY(!a.handoffError().isEmpty());
        QVERIFY(a.configureHandoffScope("cqww-2026").isEmpty()); QVERIFY(b.configureHandoffScope("cqww-2026").isEmpty());
        QCOMPARE(a.handoffOutbox().size(),1); QCOMPARE(b.handoffInbox().size(),1);
        QCOMPARE(a.handoffOutbox().first().toMap().value("state").toString(),QString("accepted"));
        QCOMPARE(b.handoffInbox().first().toMap().value("state").toString(),QString("accepted"));
        QVERIFY(b.setHandoffState(offerId,"completed").isEmpty());
        a.setEnabled(true); b.setEnabled(true); QVERIFY(a.retryHandoffOffer(offerId).isEmpty()); QCOMPARE(sent.size(),3);
        QVERIFY(b.sendHandoffStatus(offerId).isEmpty()); const int completedIndex=statuses.size()-1;
        QVERIFY(deliverStatus(completedIndex,3)>0); QTRY_COMPARE_WITH_TIMEOUT(a.handoffOutbox().first().toMap().value("state").toString(),QString("completed"),3000);
        QVERIFY(deliverStatus(1,4)>0); QTest::qWait(100); QCOMPARE(a.handoffOutbox().first().toMap().value("state").toString(),QString("completed"));
        QVERIFY(deliver(3)>0); QTest::qWait(100); QCOMPARE(b.handoffInbox().size(),1);
        QVERIFY(!a.sendSkedOffer("receiver","K2ABC",14026000,"2026-11-25T18:30:00+01:00").isEmpty());
        QVERIFY(a.sendSkedOffer("receiver","K2ABC",14026000,"2026-11-25T18:30:00Z").isEmpty());
        body=sent.last().first().toJsonObject(); QCOMPARE(body.value("version").toInt(),2);
        QVERIFY(deliver(4)>0); QTRY_COMPARE_WITH_TIMEOUT(b.handoffInbox().size(),2,3000);
        bool foundSked=false; for (const auto& item:b.handoffInbox()) if (item.toMap().value("call").toString()=="K2ABC")
            foundSked=item.toMap().value("scheduledUtc").toString()=="2026-11-25T18:30:00Z";
        QVERIFY(foundSked); QCOMPARE(source.qsoCount(),qint64(0)); QCOMPARE(target.qsoCount(),qint64(0));
        QSignalSpy changed(&a,&NetController::handoffChanged); a.setGroup("OTHER"); QVERIFY(!changed.isEmpty());
        QVERIFY(!a.handoffError().isEmpty()); QVERIFY(a.handoffOutbox().isEmpty()); QVERIFY(!a.retryHandoffOffer(offerId).isEmpty());
        a.setGroup("FIELD"); QVERIFY(!a.handoffError().isEmpty()); QVERIFY(a.handoffOutbox().isEmpty());
        QVERIFY(a.configureHandoffScope("cqww-2026").isEmpty()); QCOMPARE(a.handoffOutbox().size(),2);
        changed.clear(); source.close(); QVERIFY(source.open(dir.filePath("source.sqlite")));
        QTRY_VERIFY_WITH_TIMEOUT(!changed.isEmpty(),3000); QVERIFY(!a.handoffError().isEmpty()); QVERIFY(a.handoffOutbox().isEmpty());
        a.setEnabled(false); b.setEnabled(false);
    }
    void experimentalQsoTransferBetweenControllersRecoversMissingFragment()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("DecoNetTransferTest"); QCoreApplication::setApplicationName("Pair"); QSettings().setValue("net/enabled",false);
        LogDatabase source,destination; QVERIFY(source.open(dir.filePath("source.sqlite"))); QVERIFY(destination.open(dir.filePath("dest.sqlite")));
        AdifRecord record{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"COMMENT",QString(1800,'x')}};
        const auto q=source.insertQso(record,"fixture"); QVERIFY(q.id>0); const auto uuid=source.meta(q.id)->uuid;
        QUdpSocket p1,p2; QVERIFY(p1.bind(QHostAddress::LocalHost,0)); QVERIFY(p2.bind(QHostAddress::LocalHost,0)); const auto senderPort=p1.localPort(),receiverPort=p2.localPort(); p1.close(); p2.close();
        NetController::Context aCtx; aCtx.db=&source; NetController a(aCtx); NetController::Context bCtx; bCtx.db=&destination; NetController b(bCtx);
        a.setIdForTests("sender"); b.setIdForTests("receiver"); a.setGroup("FIELD"); b.setGroup("FIELD"); a.setPort(senderPort); b.setPort(receiverPort);
        a.setTarget(QHostAddress::LocalHost); b.setTarget(QHostAddress::LocalHost); a.setEnabled(true); b.setEnabled(true);
        QVERIFY(b.armExperimentalQsoReceiver("sender","transfer").isEmpty());
        QUdpSocket relay; int seq=0; QList<QJsonObject> captured; bool retries=false;
        auto forward=[&](const QString& from,const QString& type,QJsonObject body,quint16 port) {
            body.insert("seq",++seq); body.insert("session","relay"); const auto packet=ContestNet::pack("FIELD",from,type,body); relay.writeDatagram(packet,QHostAddress::LocalHost,port);
        };
        connect(&a,&NetController::experimentalQsoFrameSent,&relay,[&](const QString& type,const QJsonObject& frame) {
            if (type!="qso_chunk_v1") return; if (!retries) captured.append(frame); else forward("sender",type,frame,receiverPort);
        });
        connect(&b,&NetController::experimentalQsoFrameSent,&relay,[&](const QString& type,const QJsonObject& frame) { if (type=="qso_missing_v1") forward("receiver",type,frame,senderPort); });
        QVERIFY(a.sendExperimentalQso("receiver",uuid,"transfer").isEmpty()); QTRY_VERIFY_WITH_TIMEOUT(!a.experimentalQsoSending(),10000); QVERIFY(captured.size()>=4);
        for (int i=0;i<captured.size();++i) {
            auto altered=captured.at(i); if (i==0) { auto bytes=QByteArray::fromBase64(altered.value("data").toString().toLatin1()); bytes[0]='X'; altered.insert("data",QString::fromLatin1(bytes.toBase64())); }
            forward("sender","qso_chunk_v1",altered,receiverPort);
        }
        QTRY_VERIFY_WITH_TIMEOUT(b.experimentalQsoStatus().contains("integrity"),3000); QVERIFY(!b.experimentalQsoPreview().value("complete").toBool()); QVERIFY(!b.requestExperimentalQsoMissing().isEmpty());
        QSignalSpy stoppedRetries(&b,&NetController::experimentalQsoFrameSent); QTest::qWait(2200); QCOMPARE(stoppedRetries.size(),0);
        QVERIFY(b.armExperimentalQsoReceiver("sender","transfer").isEmpty());
        forward("intruder","qso_chunk_v1",captured.first(),receiverPort); QTest::qWait(80); QVERIFY(!b.experimentalQsoPreview().value("complete").toBool());
        for (int i=captured.size()-1;i>0;--i) forward("sender","qso_chunk_v1",captured.at(i),receiverPort);
        QTest::qWait(150); QVERIFY(!b.experimentalQsoPreview().value("complete").toBool()); QCOMPARE(destination.qsoCount(),qint64(0));
        retries=true; QVERIFY(b.requestExperimentalQsoMissing().isEmpty()); QTRY_VERIFY_WITH_TIMEOUT(b.experimentalQsoPreview().value("complete").toBool(),10000);
        QCOMPARE(b.experimentalQsoPreview().value("uuid").toString(),uuid); QCOMPARE(b.experimentalQsoPreview().value("call").toString(),QString("K1AAA"));
        QCOMPARE(destination.qsoCount(),qint64(0)); QVERIFY(b.reviewExperimentalQso()); QTRY_VERIFY_WITH_TIMEOUT(!b.qsoReviewBusy(),10000);
        QVERIFY(b.qsoReview().value("fromNetwork").toBool()); QVERIFY(!b.qsoReview().value("transportSecure").toBool()); QVERIFY(b.qsoReview().value("canInsert").toBool());
        QVERIFY(b.applyReviewedMissingQso().isEmpty()); QCOMPARE(destination.qsoCount(),qint64(1)); QCOMPARE(source.qsoCount(),qint64(1)); a.setEnabled(false); b.setEnabled(false); QVERIFY(b.experimentalQsoPreview().isEmpty());
    }
    void experimentalQsoTransferAutomaticallyRecoversAllInitialLoss()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("DecoNetTransferTest"); QCoreApplication::setApplicationName("AutoRetry"); QSettings().setValue("net/enabled",false);
        LogDatabase source,destination; QVERIFY(source.open(dir.filePath("source.sqlite"))); QVERIFY(destination.open(dir.filePath("dest.sqlite")));
        const auto q=source.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"COMMENT",QString(1800,'x')}},"fixture"); QVERIFY(q.id>0);
        QUdpSocket p1,p2; QVERIFY(p1.bind(QHostAddress::LocalHost,0)); QVERIFY(p2.bind(QHostAddress::LocalHost,0)); const auto senderPort=p1.localPort(),receiverPort=p2.localPort(); p1.close(); p2.close();
        NetController::Context aCtx; aCtx.db=&source; NetController a(aCtx); NetController::Context bCtx; bCtx.db=&destination; NetController b(bCtx);
        a.setIdForTests("sender"); b.setIdForTests("receiver"); a.setGroup("FIELD"); b.setGroup("FIELD"); a.setPort(senderPort); b.setPort(receiverPort); a.setTarget(QHostAddress::LocalHost); b.setTarget(QHostAddress::LocalHost);
        QUdpSocket relay; int seq=0, firstRequests=0,missingRequests=0,retryFrames=0; bool dropInitial=true;
        auto forward=[&](const QString& from,const QString& type,QJsonObject body,quint16 port) { body.insert("seq",++seq); body.insert("session","auto-relay"); const auto bytes=ContestNet::pack("FIELD",from,type,body); relay.writeDatagram(bytes,QHostAddress::LocalHost,port); };
        connect(&a,&NetController::experimentalQsoFrameSent,&relay,[&](const QString& type,const QJsonObject& frame) { if (type!="qso_chunk_v1" || dropInitial) return; ++retryFrames; forward("sender",type,frame,receiverPort); });
        connect(&b,&NetController::experimentalQsoFrameSent,&relay,[&](const QString& type,const QJsonObject& frame) { if (type=="qso_first_v1") ++firstRequests; else if (type=="qso_missing_v1") ++missingRequests; else return; forward("receiver",type,frame,senderPort); });
        a.setEnabled(true); b.setEnabled(true); QVERIFY(b.armExperimentalQsoReceiver("sender","transfer").isEmpty()); QVERIFY(a.sendExperimentalQso("receiver",source.meta(q.id)->uuid,"transfer").isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!a.experimentalQsoSending(),10000); QVERIFY(!b.experimentalQsoPreview().value("complete").toBool()); dropInitial=false;
        QTRY_VERIFY_WITH_TIMEOUT(b.experimentalQsoPreview().value("complete").toBool(),9000); QVERIFY(firstRequests>0 && missingRequests>0); QCOMPARE(destination.qsoCount(),qint64(0));
        QTest::qWait(1100); const int before=retryFrames; for (int i=0;i<5;++i) forward("receiver","qso_first_v1",QJsonObject{{"version",1},{"transfer","transfer"},{"to","sender"}},senderPort);
        QTRY_VERIFY_WITH_TIMEOUT(retryFrames>before,3000); QTest::qWait(500); QCOMPARE(retryFrames-before,1);
        a.setEnabled(false); b.setEnabled(false);
    }
    void experimentalSecureQsoTransferRecoversInitialLoss()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("DecoNetTransferTest"); QCoreApplication::setApplicationName("SecureRetry"); QSettings().setValue("net/enabled",false);
        LogDatabase source,destination; QVERIFY(source.open(dir.filePath("source.sqlite"))); QVERIFY(destination.open(dir.filePath("dest.sqlite")));
        const auto q=source.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"COMMENT",QString(1800,'x')}},"fixture"); QVERIFY(q.id>0);
        QUdpSocket p1,p2; QVERIFY(p1.bind(QHostAddress::LocalHost,0)); QVERIFY(p2.bind(QHostAddress::LocalHost,0)); const auto senderPort=p1.localPort(),receiverPort=p2.localPort(); p1.close(); p2.close();
        NetController::Context aCtx; aCtx.db=&source; NetController a(aCtx); NetController::Context bCtx; bCtx.db=&destination; NetController b(bCtx);
        a.setIdForTests("sender"); b.setIdForTests("receiver"); a.setGroup("FIELD"); b.setGroup("FIELD"); a.setPort(senderPort); b.setPort(receiverPort); a.setTarget(QHostAddress::LocalHost); b.setTarget(QHostAddress::LocalHost); a.setEnabled(true); b.setEnabled(true);
        const QString key(64,'a'); QVERIFY(a.setExperimentalQsoKey(key).isEmpty()); QVERIFY(b.setExperimentalQsoKey(key).isEmpty());
        QUdpSocket relay; int seq=0,requests=0,retryFrames=0; bool dropInitial=true;
        auto forward=[&](const QString& from,const QString& type,QJsonObject body,quint16 port) { body.insert("seq",++seq); body.insert("session","secure-auto-relay"); const auto bytes=ContestNet::pack("FIELD",from,type,body); relay.writeDatagram(bytes,QHostAddress::LocalHost,port); };
        connect(&a,&NetController::experimentalQsoFrameSent,&relay,[&](const QString& type,const QJsonObject& frame) { if (type!="qso_secure_v1" || dropInitial) return; ++retryFrames; forward("sender",type,frame,receiverPort); });
        connect(&b,&NetController::experimentalQsoFrameSent,&relay,[&](const QString& type,const QJsonObject& frame) { if (type!="qso_secure_v1") return; ++requests; forward("receiver",type,frame,senderPort); });
        QVERIFY(b.armExperimentalQsoReceiver("sender","transfer").isEmpty()); QVERIFY(a.sendExperimentalQso("receiver",source.meta(q.id)->uuid,"transfer").isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!a.experimentalQsoSending(),10000); QVERIFY(!b.experimentalQsoPreview().value("complete").toBool()); dropInitial=false;
        QTRY_VERIFY_WITH_TIMEOUT(b.experimentalQsoPreview().value("complete").toBool(),9000); QVERIFY(requests>=2 && retryFrames>=4); QCOMPARE(destination.qsoCount(),qint64(0));
        QTest::qWait(1100); const int before=retryFrames; const auto rawKey=QByteArray::fromHex(key.toLatin1());
        for (int i=0;i<5;++i) { const auto protectedRequest=contestsecure::seal(rawKey,"FIELD","receiver","sender","qso_first_v1",QJsonObject{{"version",1},{"transfer","transfer"},{"to","sender"}}); QVERIFY(protectedRequest.ok); forward("receiver","qso_secure_v1",protectedRequest.frame,senderPort); }
        QTRY_VERIFY_WITH_TIMEOUT(retryFrames>before,3000); QTest::qWait(500); QCOMPARE(retryFrames-before,1);
        a.setEnabled(false); b.setEnabled(false); QVERIFY(!a.experimentalQsoSecure() && !b.experimentalQsoSecure());
    }
    void experimentalSecureQsoTransferRejectsWrongKeyAndReplay()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("DecoNetTransferTest"); QCoreApplication::setApplicationName("SecurePair"); QSettings().setValue("net/enabled",false);
        LogDatabase source,destination; QVERIFY(source.open(dir.filePath("source.sqlite"))); QVERIFY(destination.open(dir.filePath("dest.sqlite")));
        const auto q=source.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"COMMENT",QString(1800,'x')}},"fixture"); QVERIFY(q.id>0);
        QUdpSocket p1,p2; QVERIFY(p1.bind(QHostAddress::LocalHost,0)); QVERIFY(p2.bind(QHostAddress::LocalHost,0)); const auto senderPort=p1.localPort(),receiverPort=p2.localPort(); p1.close(); p2.close();
        NetController::Context aCtx; aCtx.db=&source; NetController a(aCtx); NetController::Context bCtx; bCtx.db=&destination; NetController b(bCtx);
        a.setIdForTests("sender"); b.setIdForTests("receiver"); a.setGroup("FIELD"); b.setGroup("FIELD"); a.setPort(senderPort); b.setPort(receiverPort); a.setTarget(QHostAddress::LocalHost); b.setTarget(QHostAddress::LocalHost); a.setEnabled(true); b.setEnabled(true);
        const QString key(64,'a'),wrong(64,'b'); QCOMPARE(a.generateExperimentalQsoKey().size(),64); QVERIFY(!a.setExperimentalQsoKey("invalid").isEmpty());
        QVERIFY(a.setExperimentalQsoKey(key).isEmpty()); QVERIFY(b.setExperimentalQsoKey(wrong).isEmpty()); QVERIFY(a.experimentalQsoSecure() && b.experimentalQsoSecure()); QVERIFY(b.armExperimentalQsoReceiver("sender","transfer").isEmpty());
        QSignalSpy sent(&a,&NetController::experimentalQsoFrameSent); QUdpSocket relay; int seq=0; QList<QJsonObject> frames;
        auto forward=[&](const QString& from,const QString& type,QJsonObject body,quint16 port) { body.insert("seq",++seq); body.insert("session","secure-relay"); const auto bytes=ContestNet::pack("FIELD",from,type,body); relay.writeDatagram(bytes,QHostAddress::LocalHost,port); };
        QVERIFY(a.sendExperimentalQso("receiver",source.meta(q.id)->uuid,"transfer").isEmpty()); QTRY_VERIFY_WITH_TIMEOUT(!a.experimentalQsoSending(),10000); QVERIFY(sent.size()>=4);
        int largestDatagram=0;
        for (const auto& item:sent) { QCOMPARE(item.at(0).toString(),QString("qso_secure_v1")); const auto frame=item.at(1).toJsonObject(); QVERIFY(!QJsonDocument(frame).toJson().contains("K1AAA"));
            auto envelope=frame; envelope.insert("seq",1); envelope.insert("session",QString(36,'s')); envelope.insert("protocol",2); envelope.insert("name","station");
            largestDatagram=qMax(largestDatagram,int(ContestNet::pack("FIELD","sender","qso_secure_v1",envelope).size())); frames.append(frame); forward("sender","qso_secure_v1",frame,receiverPort); }
        qInfo("Synthetic protected QSO largest datagram: %d bytes",largestDatagram); QVERIFY(largestDatagram<=1472);
        QTest::qWait(200); QVERIFY(!b.experimentalQsoPreview().value("complete").toBool());
        QVERIFY(b.setExperimentalQsoKey(key).isEmpty()); QVERIFY(b.armExperimentalQsoReceiver("sender","transfer").isEmpty());
        ContestNetInventory inventory; QVERIFY(inventory.begin(dir.filePath("source.sqlite"))); const auto page=inventory.findUuid(source.meta(q.id)->uuid); QVERIFY(page.ok && page.rows.size()==1);
        contestqso::Encoder plain("transfer",inventory.logIdentity(),page.rows.first()); QVERIFY(plain.ok());
        for (int i=0;i<plain.count();++i) { auto body=plain.frame(i); body.insert("to","receiver"); forward("sender","qso_chunk_v1",body,receiverPort); }
        QTest::qWait(120); QVERIFY(!b.experimentalQsoPreview().value("complete").toBool());
        for (const auto& frame:frames) forward("sender","qso_secure_v1",frame,receiverPort);
        QTRY_VERIFY_WITH_TIMEOUT(b.experimentalQsoPreview().value("complete").toBool(),5000); QCOMPARE(b.experimentalQsoPreview().value("call").toString(),QString("K1AAA"));
        QSignalSpy changed(&b,&NetController::experimentalQsoChanged); forward("sender","qso_secure_v1",frames.first(),receiverPort); QTest::qWait(200); QCOMPARE(changed.size(),0);
        QVERIFY(b.reviewExperimentalQso()); QTRY_VERIFY_WITH_TIMEOUT(!b.qsoReviewBusy(),10000); QVERIFY(b.qsoReview().value("ok").toBool()); QVERIFY(b.qsoReview().value("fromNetwork").toBool()); QVERIFY(b.qsoReview().value("canInsert").toBool());
        AdifRecord independent{{"CALL","K1BBB"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}}; QVERIFY(destination.insertQso(independent,"fixture").id>0);
        QVERIFY(!b.applyReviewedMissingQso().isEmpty()); QCOMPARE(destination.qsoCount(),qint64(1));
        QVERIFY(b.reviewExperimentalQso()); QTRY_VERIFY_WITH_TIMEOUT(!b.qsoReviewBusy(),10000); QVERIFY(b.qsoReview().value("canInsert").toBool());
        QVERIFY(b.applyReviewedMissingQso().isEmpty()); QCOMPARE(destination.qsoCount(),qint64(2)); QVERIFY(destination.idForUuid(source.meta(q.id)->uuid)>0);
        a.setStationName(QString(1000,'n')); const int beforeOversize=sent.size(); QVERIFY(a.sendExperimentalQso("receiver",source.meta(q.id)->uuid,"oversized").isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!a.experimentalQsoSending(),10000); QVERIFY(a.experimentalQsoStatus().contains("too large")); QCOMPARE(sent.size(),beforeOversize);
        QCOMPARE(destination.qsoCount(),qint64(2)); a.setEnabled(false); b.setEnabled(false);
    }
    void experimentalSecureQsoReviewAppliesEditAndDeletion()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("DecoNetTransferTest"); QCoreApplication::setApplicationName("NetworkReview"); QSettings().setValue("net/enabled",false);
        LogDatabase source,target; QVERIFY(source.open(dir.filePath("source.sqlite"))); QVERIFY(target.open(dir.filePath("target.sqlite")));
        AdifRecord record{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"COMMENT",QString(2050,'x')},{"NAME","Remote"}};
        const auto aQso=source.insertQso(record,"fixture"); record.set("NAME","Local"); const auto bQso=target.insertQso(record,"fixture"); QVERIFY(aQso.id>0 && bQso.id>0); const auto uuid=source.meta(aQso.id)->uuid; QVERIFY(target.adoptUuid(bQso.id,uuid));
        QUdpSocket p1,p2; QVERIFY(p1.bind(QHostAddress::LocalHost,0)); QVERIFY(p2.bind(QHostAddress::LocalHost,0)); const auto senderPort=p1.localPort(),receiverPort=p2.localPort(); p1.close(); p2.close();
        int changes=0; bool deleted=false; NetController::Context aCtx; aCtx.db=&source; NetController a(aCtx); NetController::Context bCtx; bCtx.db=&target;
        bCtx.reviewedQsoChanged=[&](qint64 id,bool isDeleted,const QString&) { QCOMPARE(id,bQso.id); ++changes; deleted=isDeleted; }; NetController b(bCtx);
        a.setIdForTests("sender"); b.setIdForTests("receiver"); a.setGroup("FIELD"); b.setGroup("FIELD"); a.setPort(senderPort); b.setPort(receiverPort); a.setTarget(QHostAddress::LocalHost); b.setTarget(QHostAddress::LocalHost); a.setEnabled(true); b.setEnabled(true);
        const QString key(64,'a'); QVERIFY(a.setExperimentalQsoKey(key).isEmpty()); QVERIFY(b.setExperimentalQsoKey(key).isEmpty()); QUdpSocket relay; int seq=0;
        auto forward=[&](const QString& from,const QString& type,QJsonObject body,quint16 port) { body.insert("seq",++seq); body.insert("session","network-review-relay"); const auto bytes=ContestNet::pack("FIELD",from,type,body); relay.writeDatagram(bytes,QHostAddress::LocalHost,port); };
        connect(&a,&NetController::experimentalQsoFrameSent,&relay,[&](const QString& type,const QJsonObject& frame) { if (type=="qso_secure_v1") forward("sender",type,frame,receiverPort); });
        connect(&b,&NetController::experimentalQsoFrameSent,&relay,[&](const QString& type,const QJsonObject& frame) { if (type=="qso_secure_v1") forward("receiver",type,frame,senderPort); });
        QVERIFY(b.armExperimentalQsoReceiver("sender","edit").isEmpty()); QVERIFY(a.sendExperimentalQso("receiver",uuid,"edit").isEmpty()); QTRY_VERIFY_WITH_TIMEOUT(b.experimentalQsoPreview().value("complete").toBool(),10000);
        auto readLong=[&] {
            const auto fields=b.qsoReview().value("fields").toList();
            for (int i=0;i<fields.size();++i) for (const auto& part:{QStringLiteral("name"),QStringLiteral("local"),QStringLiteral("remote")}) {
                if (fields[i].toMap().value(part).toString().size()<=2048) continue; int offset=0;
                for (;;) { const auto page=b.qsoLongFieldPage(i,part,offset); QVERIFY(!page.isEmpty()); if (page.value("done").toBool()) break; offset=page.value("next").toInt(); }
            }
        };
        QVERIFY(b.reviewExperimentalQso()); QTRY_VERIFY_WITH_TIMEOUT(!b.qsoReviewBusy(),10000); QVERIFY(!b.qsoReview().value("canApply").toBool()); QVERIFY(b.qsoReview().value("hasLongFields").toBool()); readLong(); QVERIFY(b.qsoReview().value("canApply").toBool()); QVERIFY(b.qsoReview().value("transportSecure").toBool());
        auto local=*target.record(bQso.id); local.set("NAME","Concurrent"); QVERIFY(target.updateQso(bQso.id,local).status==InsertResult::Status::Inserted);
        QVERIFY(!b.applyReviewedExistingQso().isEmpty()); QCOMPARE(target.record(bQso.id)->value("NAME"),QString("Concurrent")); QCOMPARE(changes,0);
        QVERIFY(b.reviewExperimentalQso()); QTRY_VERIFY_WITH_TIMEOUT(!b.qsoReviewBusy(),10000); readLong(); QVERIFY(b.applyReviewedExistingQso().isEmpty()); QCOMPARE(target.record(bQso.id)->value("NAME"),QString("Remote")); QCOMPARE(changes,1); QVERIFY(!deleted);
        QVERIFY(source.softDeleteQso(aQso.id)); QVERIFY(b.armExperimentalQsoReceiver("sender","delete").isEmpty()); QVERIFY(a.sendExperimentalQso("receiver",uuid,"delete").isEmpty()); QTRY_VERIFY_WITH_TIMEOUT(b.experimentalQsoPreview().value("complete").toBool(),10000);
        QVERIFY(b.reviewExperimentalQso()); QTRY_VERIFY_WITH_TIMEOUT(!b.qsoReviewBusy(),10000); readLong(); QVERIFY(b.qsoReview().value("canApply").toBool()); QVERIFY(b.qsoReview().value("remoteDeleted").toBool());
        b.clearExperimentalQso(); QVERIFY(!b.applyReviewedExistingQso().isEmpty()); QVERIFY(!target.meta(bQso.id)->deleted);
        QVERIFY(b.setExperimentalQsoKey(key).isEmpty()); QVERIFY(b.armExperimentalQsoReceiver("sender","delete-retry").isEmpty()); QVERIFY(a.sendExperimentalQso("receiver",uuid,"delete-retry").isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(b.experimentalQsoPreview().value("complete").toBool(),10000); QVERIFY(b.reviewExperimentalQso()); QTRY_VERIFY_WITH_TIMEOUT(!b.qsoReviewBusy(),10000); readLong();
        QVERIFY(b.applyReviewedExistingQso().isEmpty()); QVERIFY(target.meta(bQso.id)->deleted); QCOMPARE(changes,2); QVERIFY(deleted); a.setEnabled(false); b.setEnabled(false);
    }
    void offlineQsoComparisonShowsDifferencesAndExpiresOnLocalEdit()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("DecoComparisonTest"); QCoreApplication::setApplicationName("Preview"); QSettings().setValue("net/enabled",false);
        const auto localPath=dir.filePath("local.sqlite"),remotePath=dir.filePath("remote.sqlite");
        LogDatabase local,remote; QVERIFY(local.open(localPath)); QVERIFY(remote.open(remotePath));
        auto insert=[](LogDatabase& db,const QString& call,const QString& name,const QString& uuid) {
            const auto qso=db.insertQso(AdifRecord{{"CALL",call},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"NAME",name}},"fixture",{},false,0,false);
            return qso.id>0 && db.adoptUuid(qso.id,uuid) ? qso.id : qint64(0);
        };
        const auto localId=insert(local,"K1AAA","Local","shared"), remoteId=insert(remote,"K1AAA","Remote","shared"); QVERIFY(localId>0 && remoteId>0);
        QVERIFY(insert(local,"K1BBB","Only here","local-only")>0); QVERIFY(insert(remote,"K1CCC","Only there","remote-only")>0);
        NetController::Context ctx; ctx.db=&local; NetController net(ctx); QSignalSpy changes(&net,&NetController::qsoComparisonChanged);
        QVERIFY(net.startQsoComparison(QUrl::fromLocalFile(remotePath))); QTRY_VERIFY_WITH_TIMEOUT(!net.qsoComparisonBusy(),10000);
        const auto summary=net.qsoComparisonSummary(); QCOMPARE(summary.value("contentConflict").toInt(),1); QCOMPARE(summary.value("localOnly").toInt(),1); QCOMPARE(summary.value("remoteOnly").toInt(),1);
        const auto rows=net.qsoComparisonRows(); QCOMPARE(rows.size(),3); bool hasCall=false, hasNameDiff=false;
        for (const auto& item:rows) if (item.toMap().value("localCall").toString()=="K1AAA") {
            hasCall=true; for (const auto& field:item.toMap().value("fields").toList()) {
                const auto values=field.toMap(); if (values.value("name").toString()=="NAME" && values.value("local").toString()=="Local" && values.value("remote").toString()=="Remote") hasNameDiff=true;
            }
        }
        QVERIFY(hasCall); QVERIFY(hasNameDiff);
        QCOMPARE(local.record(localId)->value("NAME"),QString("Local")); QCOMPARE(remote.record(remoteId)->value("NAME"),QString("Remote"));
        auto changed=*local.record(localId); changed.set("NAME","After comparison"); QVERIFY(local.updateQso(localId,changed).status==InsertResult::Status::Inserted);
        QTRY_VERIFY_WITH_TIMEOUT(net.qsoComparisonSummary().value("stale").toBool(),4000); QVERIFY(changes.size()>0);
        net.cancelQsoComparison(); QVERIFY(net.qsoComparisonSummary().isEmpty()); QVERIFY(net.qsoComparisonRows().isEmpty());
    }
    void offlineQsoComparisonReviewsOneRecordWithoutChangingLogs()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("DecoComparisonTest"); QCoreApplication::setApplicationName("RecordReview"); QSettings().setValue("net/enabled",false);
        const auto localPath=dir.filePath("local.sqlite"), remotePath=dir.filePath("remote.sqlite"); LogDatabase local,remote; QVERIFY(local.open(localPath)); QVERIFY(remote.open(remotePath));
        AdifRecord record{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"COMMENT",QString(400,'a')}};
        const auto a=local.insertQso(record,"fixture"); QVERIFY(a.id>0); record.set("COMMENT",QString(400,'b')); const auto b=remote.insertQso(record,"fixture"); QVERIFY(b.id>0);
        QVERIFY(local.adoptUuid(a.id,"shared")); QVERIFY(remote.adoptUuid(b.id,"shared")); NetController::Context ctx; ctx.db=&local; NetController net(ctx);
        QVERIFY(!net.reviewQsoComparison("shared")); QVERIFY(net.startQsoComparison(QUrl::fromLocalFile(remotePath))); QTRY_VERIFY_WITH_TIMEOUT(!net.qsoComparisonBusy(),10000);
        QVERIFY(net.reviewQsoComparison("shared")); QTRY_VERIFY_WITH_TIMEOUT(!net.qsoReviewBusy(),10000); const auto review=net.qsoReview(); QVERIFY2(review.value("ok").toBool(),qPrintable(review.value("error").toString()));
        bool found=false; for (const auto& item:review.value("fields").toList()) { const auto field=item.toMap(); if (field.value("name")=="COMMENT") { QCOMPARE(field.value("local").toString(),QString(400,'a')); QCOMPARE(field.value("remote").toString(),QString(400,'b')); found=true; } } QVERIFY(found);
        QCOMPARE(local.record(a.id)->value("COMMENT"),QString(400,'a')); QCOMPARE(remote.record(b.id)->value("COMMENT"),QString(400,'b'));
        record.set("COMMENT","remote changed"); QVERIFY(remote.updateQso(b.id,record).status==InsertResult::Status::Inserted);
        QVERIFY(!net.reviewQsoComparison("shared"));
    }
    void offlineComparisonImportsOnlyReviewedMissingRecord()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("DecoComparisonTest"); QCoreApplication::setApplicationName("ImportReview"); QSettings().setValue("net/enabled",false);
        const auto localPath=dir.filePath("local.sqlite"), remotePath=dir.filePath("remote.sqlite"); LogDatabase local,remote; QVERIFY(local.open(localPath)); QVERIFY(remote.open(remotePath));
        AdifRecord record{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"COMMENT","review"}};
        const auto inserted=remote.insertQso(record,"fixture"); QVERIFY(inserted.id>0); const auto uuid=remote.meta(inserted.id)->uuid;
        int notifications=0; NetController::Context ctx; ctx.db=&local; ctx.reviewedQsoInserted=[&](qint64){ ++notifications; }; NetController net(ctx);
        QVERIFY(!net.applyReviewedMissingQso().isEmpty()); QCOMPARE(local.qsoCount(),qint64(0));
        QVERIFY(net.startQsoComparison(QUrl::fromLocalFile(remotePath))); QTRY_VERIFY_WITH_TIMEOUT(!net.qsoComparisonBusy(),10000);
        QVERIFY(net.reviewQsoComparison(uuid)); QTRY_VERIFY_WITH_TIMEOUT(!net.qsoReviewBusy(),10000); QVERIFY(net.qsoReview().value("canInsert").toBool());
        record.set("COMMENT","changed"); QVERIFY(remote.updateQso(inserted.id,record).status==InsertResult::Status::Inserted);
        QVERIFY(!net.applyReviewedMissingQso().isEmpty()); QCOMPARE(local.qsoCount(),qint64(0)); QCOMPARE(notifications,0);
        QVERIFY(net.startQsoComparison(QUrl::fromLocalFile(remotePath))); QTRY_VERIFY_WITH_TIMEOUT(!net.qsoComparisonBusy(),10000);
        QVERIFY(net.reviewQsoComparison(uuid)); QTRY_VERIFY_WITH_TIMEOUT(!net.qsoReviewBusy(),10000); QVERIFY(net.qsoReview().value("canInsert").toBool());
        QVERIFY(net.applyReviewedMissingQso().isEmpty()); QCOMPARE(local.qsoCount(),qint64(1)); QCOMPARE(notifications,1);
        const auto id=local.idForUuid(uuid); QVERIFY(id>0); QCOMPARE(local.record(id)->value("COMMENT"),QString("changed")); QVERIFY(net.qsoComparisonSummary().value("stale").toBool());
        QVERIFY(!net.applyReviewedMissingQso().isEmpty()); QCOMPARE(local.qsoCount(),qint64(1)); QCOMPARE(notifications,1);
    }
    void offlineComparisonAppliesOnlyReviewedChanges()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("DecoComparisonTest"); QCoreApplication::setApplicationName("ApplyReview"); QSettings().setValue("net/enabled",false);
        const auto localPath=dir.filePath("local.sqlite"), remotePath=dir.filePath("remote.sqlite"); LogDatabase local,remote; QVERIFY(local.open(localPath)); QVERIFY(remote.open(remotePath));
        AdifRecord record{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"NAME","Local"}};
        const auto a=local.insertQso(record,"fixture"); record.set("NAME","Remote"); const auto b=remote.insertQso(record,"fixture"); QVERIFY(a.id>0 && b.id>0);
        QVERIFY(local.adoptUuid(a.id,"shared")); QVERIFY(remote.adoptUuid(b.id,"shared")); int notifications=0; bool deleted=false;
        NetController::Context ctx; ctx.db=&local; ctx.reviewedQsoChanged=[&](qint64 id,bool isDeleted,const QString&){ QCOMPARE(id,a.id); ++notifications; deleted=isDeleted; }; NetController net(ctx);
        QVERIFY(!net.applyReviewedExistingQso().isEmpty()); QVERIFY(net.startQsoComparison(QUrl::fromLocalFile(remotePath))); QTRY_VERIFY_WITH_TIMEOUT(!net.qsoComparisonBusy(),10000);
        QVERIFY(net.reviewQsoComparison("shared")); QTRY_VERIFY_WITH_TIMEOUT(!net.qsoReviewBusy(),10000); QVERIFY(net.qsoReview().value("canApply").toBool());
        auto edited=*local.record(a.id); edited.set("NAME","Concurrent"); QVERIFY(local.updateQso(a.id,edited).status==InsertResult::Status::Inserted);
        QVERIFY(!net.applyReviewedExistingQso().isEmpty()); QCOMPARE(local.record(a.id)->value("NAME"),QString("Concurrent")); QCOMPARE(notifications,0);
        QVERIFY(net.startQsoComparison(QUrl::fromLocalFile(remotePath))); QTRY_VERIFY_WITH_TIMEOUT(!net.qsoComparisonBusy(),10000); QVERIFY(net.reviewQsoComparison("shared")); QTRY_VERIFY_WITH_TIMEOUT(!net.qsoReviewBusy(),10000);
        QVERIFY(net.applyReviewedExistingQso().isEmpty()); QCOMPARE(local.record(a.id)->value("NAME"),QString("Remote")); QCOMPARE(notifications,1); QVERIFY(!deleted);
        QVERIFY(remote.softDeleteQso(b.id)); QVERIFY(net.startQsoComparison(QUrl::fromLocalFile(remotePath))); QTRY_VERIFY_WITH_TIMEOUT(!net.qsoComparisonBusy(),10000);
        QVERIFY(net.reviewQsoComparison("shared")); QTRY_VERIFY_WITH_TIMEOUT(!net.qsoReviewBusy(),10000); QVERIFY(net.qsoReview().value("canApply").toBool()); QVERIFY(net.qsoReview().value("remoteDeleted").toBool());
        QVERIFY(net.applyReviewedExistingQso().isEmpty()); QVERIFY(local.meta(a.id)->deleted); QCOMPARE(notifications,2); QVERIFY(deleted);
    }
    void offlineComparisonDoesNotApplyUnseenLongValues()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("DecoComparisonTest"); QCoreApplication::setApplicationName("LongReview"); QSettings().setValue("net/enabled",false);
        const auto localPath=dir.filePath("local.sqlite"), remotePath=dir.filePath("remote.sqlite"); LogDatabase local,remote; QVERIFY(local.open(localPath)); QVERIFY(remote.open(remotePath));
        AdifRecord record{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"COMMENT",QString(2047,'x')+QString::fromUtf8("😀")+QStringLiteral("x")},{"NAME",QString(2050,'n')}};
        const auto q=remote.insertQso(record,"fixture"); QVERIFY(q.id>0); NetController::Context ctx; ctx.db=&local; NetController net(ctx);
        QVERIFY(net.startQsoComparison(QUrl::fromLocalFile(remotePath))); QTRY_VERIFY_WITH_TIMEOUT(!net.qsoComparisonBusy(),10000);
        QVERIFY(net.reviewQsoComparison(remote.meta(q.id)->uuid)); QTRY_VERIFY_WITH_TIMEOUT(!net.qsoReviewBusy(),10000);
        QVERIFY(net.qsoReview().value("ok").toBool()); QVERIFY(net.qsoReview().value("hasLongFields").toBool()); QVERIFY(!net.qsoReview().value("canInsert").toBool());
        QVERIFY(!net.applyReviewedMissingQso().isEmpty()); QCOMPARE(local.qsoCount(),qint64(0));
        int index=-1; const auto fields=net.qsoReview().value("fields").toList(); for (int i=0;i<fields.size();++i) if (fields[i].toMap().value("name")=="COMMENT") index=i; QVERIFY(index>=0);
        QVERIFY(net.qsoLongFieldPage(index,"remote",2048).isEmpty());
        const auto first=net.qsoLongFieldPage(index,"remote",0); QCOMPARE(first.value("text").toString(),QString(2047,'x')); QVERIFY(!first.value("done").toBool());
        QVERIFY(!net.qsoReview().value("canInsert").toBool());
        const auto last=net.qsoLongFieldPage(index,"remote",first.value("next").toInt()); QCOMPARE(last.value("text").toString(),QString::fromUtf8("😀x")); QVERIFY(last.value("done").toBool());
        QVERIFY(!net.qsoReview().value("canInsert").toBool()); int nameIndex=-1;
        for (int i=0;i<fields.size();++i) if (fields[i].toMap().value("name")=="NAME") nameIndex=i; QVERIFY(nameIndex>=0);
        const auto nameFirst=net.qsoLongFieldPage(nameIndex,"remote",0); QVERIFY(!nameFirst.isEmpty());
        const auto nameLast=net.qsoLongFieldPage(nameIndex,"remote",nameFirst.value("next").toInt()); QVERIFY(nameLast.value("done").toBool());
        QVERIFY(net.qsoReview().value("canInsert").toBool());
        QVERIFY(!net.qsoLongFieldPage(nameIndex,"remote",0).isEmpty()); QVERIFY(!net.qsoReview().value("canInsert").toBool());
        QVERIFY(net.qsoLongFieldPage(nameIndex,"remote",2048).value("done").toBool());
        QVERIFY(net.qsoReview().value("canInsert").toBool()); QVERIFY(net.applyReviewedMissingQso().isEmpty()); QCOMPARE(local.qsoCount(),qint64(1));
    }
    void offlineQsoComparisonCancelsWithoutPublishingPartialRows()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("DecoComparisonTest"); QCoreApplication::setApplicationName("Cancel"); QSettings().setValue("net/enabled",false);
        const auto localPath=dir.filePath("local.sqlite"),remotePath=dir.filePath("remote.sqlite"); LogDatabase local,remote; QVERIFY(local.open(localPath)); QVERIFY(remote.open(remotePath));
        for (int i=0;i<200;++i) QVERIFY(local.insertQso(AdifRecord{{"CALL",QString("K%1TEST").arg(i)},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture",{},false,0,false).id>0);
        NetController::Context ctx; ctx.db=&local; NetController net(ctx); QVERIFY(!net.startQsoComparison(QUrl::fromLocalFile(dir.filePath("missing.sqlite"))));
        QVERIFY(net.startQsoComparison(QUrl::fromLocalFile(remotePath))); net.cancelQsoComparison(); QTRY_VERIFY_WITH_TIMEOUT(!net.qsoComparisonBusy(),10000);
        QVERIFY(net.qsoComparisonRows().isEmpty()); QVERIFY(net.qsoComparisonSummary().value("error").toString().contains("cancelled")); QCOMPARE(local.qsoCount(),200); QCOMPARE(remote.qsoCount(),0);
    }
    void offlineQsoComparisonDetectsSelectedFileReplacement()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("DecoComparisonTest"); QCoreApplication::setApplicationName("Replacement"); QSettings().setValue("net/enabled",false);
        const auto localPath=dir.filePath("local.sqlite"),remotePath=dir.filePath("remote.sqlite"),clone=dir.filePath("clone.sqlite"); LogDatabase local,remote; QVERIFY(local.open(localPath)); QVERIFY(remote.open(remotePath));
        QSqlQuery q(remote.connection()); q.prepare("VACUUM INTO ?"); q.addBindValue(clone); QVERIFY2(q.exec(),qPrintable(q.lastError().text())); q.finish();
        NetController::Context ctx; ctx.db=&local; NetController net(ctx); QVERIFY(net.startQsoComparison(QUrl::fromLocalFile(remotePath))); QTRY_VERIFY_WITH_TIMEOUT(!net.qsoComparisonBusy(),10000);
        QVERIFY(!net.qsoComparisonSummary().contains("error"));
        if (!QFile::rename(remotePath,remotePath+".original")) QSKIP("Platform does not allow replacing an open SQLite file");
        QVERIFY(QFile::rename(clone,remotePath)); QTRY_VERIFY_WITH_TIMEOUT(net.qsoComparisonSummary().value("stale").toBool(),4000);
    }
    void offlineQsoComparisonDetectsSelectedLogEditsAndQslUpdates()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("DecoComparisonTest"); QCoreApplication::setApplicationName("RemoteChanges"); QSettings().setValue("net/enabled",false);
        const auto localPath=dir.filePath("local.sqlite"),remotePath=dir.filePath("remote.sqlite"); LogDatabase local,remote; QVERIFY(local.open(localPath)); QVERIFY(remote.open(remotePath));
        const auto qso=remote.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        NetController::Context ctx; ctx.db=&local; NetController net(ctx); QVERIFY(net.startQsoComparison(QUrl::fromLocalFile(remotePath))); QTRY_VERIFY_WITH_TIMEOUT(!net.qsoComparisonBusy(),10000);
        QVERIFY(!net.qsoComparisonSummary().value("stale").toBool()); const auto identity=remote.openFileIdentity(); auto record=*remote.record(qso.id); record.set("NAME","Changed");
        QVERIFY(remote.updateQso(qso.id,record).status==InsertResult::Status::Inserted); QCOMPARE(remote.openFileIdentity(),identity); QVERIFY(remote.fileIdentityMatchesOpen());
        QTRY_VERIFY_WITH_TIMEOUT(net.qsoComparisonSummary().value("stale").toBool(),4000);
        QVERIFY(net.startQsoComparison(QUrl::fromLocalFile(remotePath))); QTRY_VERIFY_WITH_TIMEOUT(!net.qsoComparisonBusy(),10000); QVERIFY(!net.qsoComparisonSummary().value("stale").toBool());
        const auto revision=remote.meta(qso.id)->revision; QslState qsl; qsl.service="lotw"; qsl.sent="Y"; QVERIFY(remote.setQslState(qso.id,qsl)); QCOMPARE(remote.meta(qso.id)->revision,revision);
        QTRY_VERIFY_WITH_TIMEOUT(net.qsoComparisonSummary().value("stale").toBool(),4000);
    }
    void offlineQsoComparisonDetectsSelectedLogWriteDuringScan()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("DecoComparisonTest"); QCoreApplication::setApplicationName("DuringScan"); QSettings().setValue("net/enabled",false);
        const auto localPath=dir.filePath("local.sqlite"),remotePath=dir.filePath("remote.sqlite"); LogDatabase local,remote; QVERIFY(local.open(localPath)); QVERIFY(remote.open(remotePath));
        const auto qso=remote.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        NetController::Context ctx; ctx.db=&local; NetController net(ctx); QVERIFY(net.startQsoComparison(QUrl::fromLocalFile(remotePath)));
        auto record=*remote.record(qso.id); record.set("NAME","Changed during work"); QVERIFY(remote.updateQso(qso.id,record).status==InsertResult::Status::Inserted);
        QTRY_VERIFY_WITH_TIMEOUT(!net.qsoComparisonBusy(),10000); QVERIFY(!net.qsoComparisonSummary().contains("error")); QVERIFY(net.qsoComparisonSummary().value("stale").toBool());
    }
    void offlineQsoComparisonCountsBeyondPreviewLimit()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("DecoComparisonTest"); QCoreApplication::setApplicationName("Limit"); QSettings().setValue("net/enabled",false);
        const auto localPath=dir.filePath("local.sqlite"),remotePath=dir.filePath("remote.sqlite"); LogDatabase local,remote; QVERIFY(local.open(localPath)); QVERIFY(remote.open(remotePath));
        for (int i=0;i<201;++i) QVERIFY(local.insertQso(AdifRecord{{"CALL",QString("K%1TEST").arg(i)},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture",{},false,0,false).id>0);
        NetController::Context ctx; ctx.db=&local; NetController net(ctx); QVERIFY(net.startQsoComparison(QUrl::fromLocalFile(remotePath))); QTRY_VERIFY_WITH_TIMEOUT(!net.qsoComparisonBusy(),10000);
        QCOMPARE(net.qsoComparisonSummary().value("localOnly").toInt(),201); QCOMPARE(net.qsoComparisonSummary().value("differences").toInt(),201);
        QVERIFY(net.qsoComparisonSummary().value("truncated").toBool()); QCOMPARE(net.qsoComparisonRows().size(),200);
    }
    void delayedConsumedGrantDoesNotReplaceCurrentStatus()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path()); QCoreApplication::setOrganizationName("DecoNetStaleGrantTest"); QCoreApplication::setApplicationName("Stale"); QSettings().setValue("net/enabled",false);
        LogDatabase db,authority; QVERIFY(db.open(dir.filePath("requester.sqlite"))); QVERIFY(authority.open(dir.filePath("authority.sqlite")));
        const auto old=db.beginContestSerialRequest("event","client-a","old","authority",5); QVERIFY(old.ok);
        const auto reply=contestserial::handleRequest(authority,"event","authority","client-a",contestserial::requestFrame(old)); QVERIFY(reply.ok);
        QVERIFY(db.acceptContestSerialGrant("event","client-a","old","authority",5).ok); QVERIFY(db.consumeContestSerialGrant("event","client-a","old","qso-old").ok);
        QVERIFY(db.beginContestSerialRequest("event","client-a","new","authority",6).ok); QVERIFY(db.acceptContestSerialGrant("event","client-a","new","authority",6).ok);
        QUdpSocket probe; QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const int port=probe.localPort(); probe.close();
        NetController::Context ctx; ctx.db=&db; NetController net(ctx); net.setIdForTests("client-a"); net.setGroup("FIELD"); net.setPort(port); net.setTarget(QHostAddress::LocalHost);
        QVERIFY(net.configureDurableSerialAuthority("event","authority").isEmpty()); QSignalSpy accepted(&net,&NetController::durableSerialGrantAccepted);
        net.setEnabled(true); QTRY_VERIFY_WITH_TIMEOUT(net.durableSerialStatus().contains("grant: 6"),4000);
        QUdpSocket sender; auto body=reply.body; body.insert("seq",1); body.insert("session","delayed-authority");
        const auto frame=ContestNet::pack("FIELD","authority","serial_grant_v3",body); QCOMPARE(sender.writeDatagram(frame,QHostAddress::LocalHost,quint16(port)),qint64(frame.size()));
        QTest::qWait(300); QCOMPARE(accepted.size(),0); QVERIFY(net.durableSerialStatus().contains("grant: 6"));
        QCOMPARE(net.durableSerialGrantForQso().value("requestId").toString(),QString("new")); net.setEnabled(false);
    }
    void threeNodesRecoverLostAndReorderedGrantsAfterAuthorityRestart()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path()); QCoreApplication::setOrganizationName("DecoNetThreeNodeTest"); QCoreApplication::setApplicationName("ThreeNode"); QSettings().setValue("net/enabled",false);
        const QString authorityPath=dir.filePath("authority.sqlite"), aPath=dir.filePath("a.sqlite"), bPath=dir.filePath("b.sqlite");
        LogDatabase authorityDb,aDb,bDb; QVERIFY(authorityDb.open(authorityPath)); QVERIFY(aDb.open(aPath)); QVERIFY(bDb.open(bPath));
        QUdpSocket p0,p1,p2; QVERIFY(p0.bind(QHostAddress::LocalHost,0)); QVERIFY(p1.bind(QHostAddress::LocalHost,0)); QVERIFY(p2.bind(QHostAddress::LocalHost,0));
        const int authorityPort=p0.localPort(), aPort=p1.localPort(), bPort=p2.localPort(); p0.close(); p1.close(); p2.close();
        NetController::Context aCtx; aCtx.db=&aDb; NetController a(aCtx); NetController::Context bCtx; bCtx.db=&bDb; NetController b(bCtx);
        a.setIdForTests("client-a"); b.setIdForTests("client-b"); a.setPort(aPort); b.setPort(bPort);
        for (auto* node : {&a,&b}) { node->setGroup("FIELD"); node->setTarget(QHostAddress::LocalHost); QVERIFY(node->configureDurableSerialAuthority("event","authority").isEmpty()); }
        QUdpSocket relay; int seq=0; int lostRequests=0, duplicateRequests=0; bool deliverGrants=false;
        QJsonObject heldA,heldB;
        auto forward=[&](const QString& from,const QString& type,QJsonObject body,int port) {
            body.insert("seq",++seq); body.insert("session","three-node-relay");
            const auto bytes=ContestNet::pack("FIELD",from,type,body); relay.writeDatagram(bytes,QHostAddress::LocalHost,quint16(port));
        };
        NetController::Context authorityCtx; authorityCtx.db=&authorityDb;
        std::unique_ptr<NetController> authority;
        auto createAuthority=[&] {
            QSettings().setValue("net/enabled",false); authority=std::make_unique<NetController>(authorityCtx);
            authority->setIdForTests("authority"); authority->setGroup("FIELD"); authority->setPort(authorityPort); authority->setTarget(QHostAddress::LocalHost);
            authority->configureDurableSerialAuthority("event","authority");
            connect(authority.get(),&NetController::durableSerialGrantReady,&relay,[&](const QJsonObject& body) {
                const QString node=body.value("requester").toString();
                if (!deliverGrants) { if (node=="client-a" && heldA.isEmpty()) heldA=body; if (node=="client-b" && heldB.isEmpty()) heldB=body; return; }
                forward("authority","serial_grant_v3",body,node=="client-a"?aPort:bPort);
            });
        };
        createAuthority();
        auto relayRequest=[&](const QString& id,const QJsonObject& body) {
            if (!authority || !authority->running()) { ++lostRequests; return; }
            forward(id,"serial_request_v3",body,authorityPort);
            if (duplicateRequests++==0) forward(id,"serial_request_v3",body,authorityPort);
        };
        connect(&a,&NetController::durableSerialRequestSent,&relay,[&](const QJsonObject& body) { relayRequest("client-a",body); });
        connect(&b,&NetController::durableSerialRequestSent,&relay,[&](const QJsonObject& body) { relayRequest("client-b",body); });
        QSignalSpy aSent(&a,&NetController::durableSerialRequestSent),bSent(&b,&NetController::durableSerialRequestSent);
        a.setEnabled(true); b.setEnabled(true); QVERIFY(a.requestDurableSerial(1).isEmpty()); QVERIFY(b.requestDurableSerial(1).isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(aSent.size()>0 && bSent.size()>0,4000); QVERIFY(lostRequests>=2);
        QCOMPARE(aDb.activeContestSerialRequest("event","client-a").state,QString("pending")); QCOMPARE(bDb.activeContestSerialRequest("event","client-b").state,QString("pending"));
        authority->setEnabled(true); QTRY_VERIFY_WITH_TIMEOUT(!heldA.isEmpty() && !heldB.isEmpty(),30000);
        QVERIFY(heldA.value("serial").toInt()!=heldB.value("serial").toInt()); QVERIFY(duplicateRequests>0);
        authority->setEnabled(false); authority.reset(); authorityDb.close(); QVERIFY(authorityDb.open(authorityPath)); createAuthority(); authority->setEnabled(true);
        deliverGrants=true;
        forward("authority","serial_grant_v3",heldB,bPort); forward("authority","serial_grant_v3",heldB,bPort);
        QTRY_VERIFY_WITH_TIMEOUT(!a.durableSerialGrantForQso().isEmpty() && !b.durableSerialGrantForQso().isEmpty(),12000);
        QCOMPARE(a.durableSerialGrantForQso().value("serial").toInt(),heldA.value("serial").toInt());
        QCOMPARE(b.durableSerialGrantForQso().value("serial").toInt(),heldB.value("serial").toInt());
        QCOMPARE(a.durableSerialGrantForQso().value("requestId").toString(),heldA.value("requestId").toString());
        QCOMPARE(b.durableSerialGrantForQso().value("requestId").toString(),heldB.value("requestId").toString());
        a.setEnabled(false); b.setEnabled(false); authority->setEnabled(false);
        aDb.close(); bDb.close(); QVERIFY(aDb.open(aPath)); QVERIFY(bDb.open(bPath));
        const auto aSaved=aDb.activeContestSerialRequest("event","client-a"), bSaved=bDb.activeContestSerialRequest("event","client-b");
        QVERIFY(aSaved.ok); QVERIFY(bSaved.ok); QCOMPARE(aSaved.state,QString("granted")); QCOMPARE(bSaved.state,QString("granted"));
        QCOMPARE(aSaved.serial,heldA.value("serial").toInt()); QCOMPARE(bSaved.serial,heldB.value("serial").toInt());
        QCOMPARE(aSaved.requestId,heldA.value("requestId").toString()); QCOMPARE(bSaved.requestId,heldB.value("requestId").toString());
    }
    void legacyReviewRejectsContestEditedInPlace()
    {
        using namespace decolog::core; using decolog::app::NetController; using decolog::app::ActivationController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path()); QCoreApplication::setOrganizationName("DecoNetReviewContest"); QCoreApplication::setApplicationName("Review"); QSettings().setValue("net/enabled",false);
        LogDatabase db; QVERIFY(db.open(dir.filePath("review.sqlite"))); ActivationController::Context actCtx; actCtx.db=&db; ActivationController act(std::move(actCtx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"},{"serialEnabled",true}}).isEmpty());
        QVERIFY(db.beginContestSerialRequest("event","self","old","self",20).ok); QVERIFY(db.acceptContestSerialGrant("event","self","old","self",20).ok);
        NetController::Context ctx; ctx.db=&db; ctx.durableSerialSession=[&] { return act.session().sessionUuid; }; ctx.durableSerialContestId=[&] { return act.session().contestId; };
        NetController net(ctx); net.setIdForTests("self"); QVERIFY(net.configureDurableSerialAuthority("event","self").isEmpty());
        const auto review=net.legacySerialReview(); QVERIFY(!review.isEmpty());
        auto state=act.state(); state.insert("contestId","ARRL-10"); QVERIFY(act.update(state).isEmpty());
        QVERIFY(!net.bindReviewedLegacySerial(review).isEmpty()); QVERIFY(db.contestSerialActivationSession("event","self","old").isEmpty());
        const auto revised=net.legacySerialReview(); QVERIFY(!revised.isEmpty()); QVERIFY(net.bindReviewedLegacySerial(revised).isEmpty());
    }
    void durableBandRequestsFollowConfiguredScope()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("bands.sqlite")));
        QSqlQuery q(db.connection()); const QString state=QStringLiteral("{\"active\":true,\"kind\":\"contest\",\"contestId\":\"CQ-WPX-CW\",\"serialEnabled\":true}");
        q.prepare("INSERT INTO activation_run(uuid,started_at,initial_json,last_json) VALUES('session','2026-01-01',?,?)"); q.addBindValue(state); q.addBindValue(state); QVERIFY(q.exec());
        QUdpSocket probe; QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const int port=probe.localPort(); probe.close();
        NetController::Context ctx; ctx.db=&db; ctx.durableSerialSession=[] { return QString("session"); }; ctx.durableSerialContestId=[] { return QString("CQ-WPX-CW"); };
        NetController net(ctx); net.setIdForTests("self"); net.setGroup("FIELD"); net.setPort(port); net.setTarget(QHostAddress::LocalHost);
        QVERIFY(!net.configureDurableBandSerialAuthority("event","invalid","self").isEmpty());
        QVERIFY(net.configureDurableBandSerialAuthority("first","20m","self").isEmpty()); QCOMPARE(db.setting("contest.bandSerialEvent.session"),QString("first"));
        QVERIFY(net.configureDurableBandSerialAuthority("event","20m","self").isEmpty()); QCOMPARE(db.setting("contest.bandSerialEvent.session"),QString("event")); net.setEnabled(true);
        QVERIFY(net.requestDurableSerial(1).isEmpty()); QTRY_VERIFY_WITH_TIMEOUT(!net.durableSerialGrantForQso().isEmpty(),5000);
        auto grant=net.durableSerialGrantForQso(); QCOMPARE(grant.value("scope").toString(),LogDatabase::contestSerialBandScope("event","20m")); QCOMPARE(grant.value("serial").toInt(),1); QCOMPARE(grant.value("bandEvent").toString(),QString("event")); QCOMPARE(grant.value("band").toString(),QString("20m"));
        const auto review=net.bandSerialEventReview(); QCOMPARE(review.value("event").toString(),QString("event"));
        QVERIFY(!net.bandSerialEventReview(50,"event","other-session").value("error").toString().isEmpty());
        QCOMPARE(review.value("requests").toList().size(),1); QCOMPARE(review.value("requests").toList().first().toMap().value("state").toString(),QString("granted"));
        QVERIFY(!net.configureDurableBandSerialAuthority("other","20m","self").isEmpty());
        QCOMPARE(net.durableSerialGrantForQso().value("requestId").toString(),grant.value("requestId").toString());
        AdifRecord row{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"APP_DECOLOG_ACTIVATION_UUID","session"}};
        auto wrong=row; wrong.set("BAND","40m");
        QVERIFY(db.insertQsoWithContestSerial(wrong,"fixture",grant.value("scope").toString(),"self",grant.value("requestId").toString(),"self",{},true,0,false,0,0,{},grant.value("bandEvent").toString()).status!=InsertResult::Status::Inserted);
        QCOMPARE(db.contestSerialRequest(grant.value("scope").toString(),"self",grant.value("requestId").toString()).state,QString("granted"));
        QCOMPARE(db.insertQsoWithContestSerial(row,"fixture",grant.value("scope").toString(),"self",grant.value("requestId").toString(),"self",{},true,0,false,0,0,{},grant.value("bandEvent").toString()).status,InsertResult::Status::Inserted);
        QVERIFY(net.configureDurableBandSerialAuthority("event","40m","self").isEmpty());
        QVERIFY(net.requestDurableSerial(1).isEmpty()); QTRY_VERIFY_WITH_TIMEOUT(!net.durableSerialGrantForQso().isEmpty(),5000);
        grant=net.durableSerialGrantForQso(); QCOMPARE(grant.value("scope").toString(),LogDatabase::contestSerialBandScope("event","40m")); QCOMPARE(grant.value("serial").toInt(),1);
        net.setEnabled(false);
    }
    void reviewedPendingBandRequestCanBeRetired()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("retire.sqlite")));
        QSqlQuery q(db.connection()); const QString state=QStringLiteral("{\"active\":true,\"kind\":\"contest\",\"contestId\":\"CQ-WPX-CW\",\"serialEnabled\":true}");
        q.prepare("INSERT INTO activation_run(uuid,started_at,initial_json,last_json) VALUES('session','2026',?,?)"); q.addBindValue(state); q.addBindValue(state); QVERIFY(q.exec());
        NetController::Context ctx; ctx.db=&db; ctx.durableSerialSession=[] { return QString("session"); }; ctx.durableSerialContestId=[] { return QString("CQ-WPX-CW"); };
        NetController net(ctx); net.setIdForTests("client"); QVERIFY(net.configureDurableBandSerialAuthority("event","20m","authority").isEmpty());
        const auto scope=LogDatabase::contestSerialBandScope("event","20m");
        QVERIFY(db.beginContestSerialRequest(scope,"client","req","authority",1,"session","CQ-WPX-CW","event").ok);
        const auto review=net.bandSerialEventReview(); const auto request=review.value("requests").toList().first().toMap();
        QVERIFY(!net.retireReviewedBandRequest(request,"other","event").isEmpty());
        QVERIFY(!net.retireReviewedBandRequest(request,"session","other").isEmpty());
        auto wrong=request; wrong.insert("requester","other"); QVERIFY(!net.retireReviewedBandRequest(wrong,"session","event").isEmpty());
        wrong=request; wrong.insert("logGeneration",qulonglong(db.openGeneration()+1)); QVERIFY(!net.retireReviewedBandRequest(wrong,"session","event").isEmpty());
        QVERIFY(net.retireReviewedBandRequest(request,"session","event").isEmpty());
        QVERIFY(!net.retireReviewedBandRequest(request,"session","event").isEmpty());
        QVERIFY(!db.acceptContestSerialGrant(scope,"client","req","authority",1).ok);
        QVERIFY(net.configureDurableBandSerialAuthority("new-event","20m","authority").isEmpty());
    }
    void retiredBandRequestRejectsLateUdpGrant()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("late.sqlite")));
        QSqlQuery q(db.connection()); const QString state=QStringLiteral("{\"active\":true,\"kind\":\"contest\",\"contestId\":\"CQ-WPX-CW\",\"serialEnabled\":true}");
        q.prepare("INSERT INTO activation_run(uuid,started_at,initial_json,last_json) VALUES('session','2026',?,?)"); q.addBindValue(state); q.addBindValue(state); QVERIFY(q.exec());
        QUdpSocket probe; QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const int port=probe.localPort(); probe.close();
        NetController::Context ctx; ctx.db=&db; ctx.durableSerialSession=[] { return QString("session"); }; ctx.durableSerialContestId=[] { return QString("CQ-WPX-CW"); };
        NetController net(ctx); net.setIdForTests("client"); net.setGroup("FIELD"); net.setPort(port); net.setTarget(QHostAddress::LocalHost);
        QVERIFY(net.configureDurableBandSerialAuthority("event","20m","authority").isEmpty());
        QSignalSpy sent(&net,&NetController::durableSerialRequestSent), accepted(&net,&NetController::durableSerialGrantAccepted);
        net.setEnabled(true); QVERIFY(net.requestDurableSerial(1).isEmpty()); QTRY_VERIFY_WITH_TIMEOUT(sent.size()>=1,4000);
        const auto request=net.bandSerialEventReview().value("requests").toList().first().toMap();
        QVERIFY(net.retireReviewedBandRequest(request,"session","event").isEmpty());
        auto body=sent.first().first().toJsonObject(); body.insert("serial",7); body.insert("session","late-relay"); QUdpSocket relay;
        auto send=[&](int sequence) { body.insert("seq",sequence); const auto packet=ContestNet::pack("FIELD","authority","serial_grant_v3",body);
            return relay.writeDatagram(packet,QHostAddress::LocalHost,quint16(port))==packet.size(); };
        auto before=net.received(); QVERIFY(send(1)); QTRY_VERIFY_WITH_TIMEOUT(net.received()>before,4000); QTest::qWait(300); QCOMPARE(accepted.size(),0);
        QVERIFY(net.configureDurableBandSerialAuthority("other","20m","authority").isEmpty());
        before=net.received(); QVERIFY(send(2)); QTRY_VERIFY_WITH_TIMEOUT(net.received()>before,4000); QTest::qWait(300); QCOMPARE(accepted.size(),0);
        QVERIFY(net.durableSerialGrantForQso().isEmpty());
        QVERIFY(!db.contestSerialRequest(request.value("scope").toString(),"client",request.value("requestId").toString()).ok);
        const auto history=net.bandSerialEventReview().value("requests").toList(); QCOMPARE(history.size(),1);
        QCOMPARE(history.first().toMap().value("state").toString(),QString("retired"));
        net.setEnabled(false);
    }
    void retiredSerialReissueReportsErrorAndCanRecover()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("reissue.sqlite")));
        QSqlQuery q(db.connection()); const QString state=QStringLiteral("{\"active\":true,\"kind\":\"contest\",\"contestId\":\"CQ-WPX-CW\",\"serialEnabled\":true}");
        q.prepare("INSERT INTO activation_run(uuid,started_at,initial_json,last_json) VALUES('session','2026',?,?)"); q.addBindValue(state); q.addBindValue(state); QVERIFY(q.exec());
        const auto scope=LogDatabase::contestSerialBandScope("event","20m"); QString error;
        QVERIFY(db.setContestBandEventBeforeRequests("session",{},"event",&error));
        QVERIFY(db.beginContestSerialRequest(scope,"client","old","authority",1,"session","CQ-WPX-CW","event").ok);
        QVERIFY(db.acceptContestSerialGrant(scope,"client","old","authority",7).ok);
        QVERIFY(db.retireReviewedBandSerialRequest("session",scope,"client","old","authority","granted",7,&error));
        QUdpSocket probe; QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const int port=probe.localPort(); probe.close();
        NetController::Context ctx; ctx.db=&db; ctx.durableSerialSession=[] { return QString("session"); }; ctx.durableSerialContestId=[] { return QString("CQ-WPX-CW"); };
        NetController net(ctx); net.setIdForTests("client"); net.setGroup("FIELD"); net.setPort(port); net.setTarget(QHostAddress::LocalHost);
        QVERIFY(net.configureDurableBandSerialAuthority("event","20m","authority").isEmpty());
        QSignalSpy sent(&net,&NetController::durableSerialRequestSent), accepted(&net,&NetController::durableSerialGrantAccepted);
        net.setEnabled(true); QVERIFY(net.requestDurableSerial(1).isEmpty()); QTRY_VERIFY_WITH_TIMEOUT(sent.size()>=1,4000);
        auto body=sent.first().first().toJsonObject(); body.insert("session","relay"); QUdpSocket relay;
        auto send=[&](int sequence,int serial) { body.insert("seq",sequence); body.insert("serial",serial); const auto p=ContestNet::pack("FIELD","authority","serial_grant_v3",body); return relay.writeDatagram(p,QHostAddress::LocalHost,quint16(port))==p.size(); };
        QVERIFY(q.exec("ALTER TABLE contest_serial_request RENAME TO hidden_serial_request"));
        QVERIFY(send(1,7)); QTRY_VERIFY_WITH_TIMEOUT(net.durableSerialStatus().contains("Unable to save serial grant"),4000);
        QVERIFY(q.exec("ALTER TABLE hidden_serial_request RENAME TO contest_serial_request"));
        QVERIFY(net.requestDurableSerial(1).isEmpty()); QTRY_VERIFY_WITH_TIMEOUT(sent.size()>=2,4000);
        QVERIFY(q.exec("ALTER TABLE contest_serial_block RENAME TO hidden_serial_block"));
        QVERIFY(send(2,7)); QTRY_VERIFY_WITH_TIMEOUT(net.durableSerialStatus().contains("Unable to save serial grant"),4000);
        QVERIFY(q.exec("ALTER TABLE hidden_serial_block RENAME TO contest_serial_block"));
        QVERIFY(net.requestDurableSerial(1).isEmpty()); QTRY_VERIFY_WITH_TIMEOUT(sent.size()>=3,4000);
        QVERIFY(q.exec("CREATE TRIGGER block_write_fault BEFORE INSERT ON contest_serial_block BEGIN SELECT RAISE(FAIL,'injected block failure'); END"));
        QVERIFY(send(3,7)); QTRY_VERIFY_WITH_TIMEOUT(net.durableSerialStatus().contains("Unable to save serial grant"),4000);
        QVERIFY(!db.activeContestSerialRequest(scope,"client").blocked);
        const auto failedCount=sent.size(); QTest::qWait(2500); QCOMPARE(sent.size(),failedCount);
        QVERIFY(q.exec("DROP TRIGGER block_write_fault"));
        QVERIFY(send(4,7)); QTRY_VERIFY_WITH_TIMEOUT(net.durableSerialStatus().contains("already retired"),4000);
        QVERIFY(db.activeContestSerialRequest(scope,"client").blocked);
        const auto reviewed=net.bandSerialEventReview().value("requests").toList(); bool foundBlocked=false;
        for (const auto& entry:reviewed) { const auto row=entry.toMap(); if (row.value("state").toString()==QLatin1String("pending")) {
            foundBlocked=true; QCOMPARE(row.value("blockedSerial").toInt(),7); } } QVERIFY(foundBlocked);
        net.setEnabled(false); db.close(); QVERIFY(db.open(dir.filePath("reissue.sqlite")));
        QVERIFY(net.configureDurableBandSerialAuthority("event","20m","authority").isEmpty());
        const auto count=sent.size(); net.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(net.durableSerialStatus().contains("already retired"),4000);
        QTest::qWait(2500); QCOMPARE(sent.size(),count); QVERIFY(net.durableSerialGrantForQso().isEmpty());
        QVERIFY(net.requestDurableSerial(1).isEmpty()); QTest::qWait(500); QCOMPARE(sent.size(),count);
        QVERIFY(net.durableSerialStatus().contains("already retired"));
        QVERIFY(send(5,8)); QTRY_COMPARE_WITH_TIMEOUT(accepted.size(),1,4000); QCOMPARE(net.durableSerialGrantForQso().value("serial").toInt(),8);
        QVERIFY(!db.activeContestSerialRequest(scope,"client").blocked);
        const auto resolved=net.bandSerialEventReview().value("requests").toList();
        for (const auto& entry:resolved) { const auto row=entry.toMap(); if (row.value("state").toString()==QLatin1String("granted")) QVERIFY(row.value("blockedSerial").isNull()); }
        net.setEnabled(false);
    }
    void crossAuthorityCollisionPausesAndSurvivesReopen()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("collision.sqlite")));
        QSqlQuery q(db.connection()); const QString state=QStringLiteral("{\"active\":true,\"kind\":\"contest\",\"contestId\":\"CQ-WPX-CW\",\"serialEnabled\":true}");
        q.prepare("INSERT INTO activation_run(uuid,started_at,initial_json,last_json) VALUES('session','2026',?,?)"); q.addBindValue(state); q.addBindValue(state); QVERIFY(q.exec());
        const auto scope=LogDatabase::contestSerialBandScope("event","20m"); QString error;
        QVERIFY(db.setContestBandEventBeforeRequests("session",{},"event",&error));
        QVERIFY(db.beginContestSerialRequest(scope,"other-node","old","authority-a",1,"session","CQ-WPX-CW","event").ok);
        QVERIFY(db.acceptContestSerialGrant(scope,"other-node","old","authority-a",7).ok);
        QUdpSocket probe; QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const int port=probe.localPort(); probe.close();
        NetController::Context ctx; ctx.db=&db; ctx.durableSerialSession=[] { return QString("session"); }; ctx.durableSerialContestId=[] { return QString("CQ-WPX-CW"); };
        NetController net(ctx); net.setIdForTests("client"); net.setGroup("FIELD"); net.setPort(port); net.setTarget(QHostAddress::LocalHost);
        QVERIFY(net.configureDurableBandSerialAuthority("event","20m","authority-b").isEmpty());
        QSignalSpy sent(&net,&NetController::durableSerialRequestSent), accepted(&net,&NetController::durableSerialGrantAccepted);
        net.setEnabled(true); QVERIFY(net.requestDurableSerial(1).isEmpty()); QTRY_VERIFY_WITH_TIMEOUT(sent.size()>=1,4000);
        auto body=sent.first().first().toJsonObject(); body.insert("session","relay"); QUdpSocket relay;
        auto send=[&](int sequence,int serial) { body.insert("seq",sequence); body.insert("serial",serial); const auto p=ContestNet::pack("FIELD","authority-b","serial_grant_v3",body); return relay.writeDatagram(p,QHostAddress::LocalHost,quint16(port))==p.size(); };
        QVERIFY(send(1,7)); QTRY_VERIFY_WITH_TIMEOUT(net.durableSerialStatus().contains("already assigned"),4000);
        QCOMPARE(db.activeContestSerialRequest(scope,"client").blockReason,QString("assigned"));
        bool reviewed=false; for (const auto& item:net.bandSerialEventReview().value("requests").toList()) { const auto row=item.toMap();
            if (row.value("requester").toString()==QLatin1String("client")) { reviewed=true; QCOMPARE(row.value("blockReason").toString(),QString("assigned")); QCOMPARE(row.value("blockedSerial").toInt(),7); } } QVERIFY(reviewed);
        net.setEnabled(false); db.close(); QVERIFY(db.open(dir.filePath("collision.sqlite")));
        QVERIFY(net.configureDurableBandSerialAuthority("event","20m","authority-b").isEmpty()); const auto count=sent.size(); net.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(net.durableSerialStatus().contains("already assigned"),4000); QTest::qWait(2500); QCOMPARE(sent.size(),count);
        QVERIFY(send(2,8)); QTRY_COMPARE_WITH_TIMEOUT(accepted.size(),1,4000); QCOMPARE(net.durableSerialGrantForQso().value("serial").toInt(),8);
        net.setEnabled(false);
    }
    void bandAuthorityServesSameEventBandsOnly()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("authority.sqlite")));
        QUdpSocket probe; QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const int port=probe.localPort(); probe.close();
        NetController::Context ctx; ctx.db=&db; NetController net(ctx); net.setIdForTests("authority"); net.setGroup("FIELD"); net.setPort(port); net.setTarget(QHostAddress::LocalHost);
        QVERIFY(net.configureDurableBandSerialAuthority("event","20m","authority").isEmpty());
        QSignalSpy grants(&net,&NetController::durableSerialGrantReady); net.setEnabled(true); QVERIFY(net.running());
        QTRY_VERIFY_WITH_TIMEOUT(net.durableSerialStatus().contains("No saved serial request"),5000);
        QUdpSocket sender; int seq=0;
        auto send=[&](const QString& scope,const QString& id) {
            QJsonObject body{{"serialProtocol",1},{"scope",scope},{"requester","client"},{"authority","authority"},{"requestId",id},{"minimum",1},{"session","test"},{"seq",++seq}};
            const auto wire=ContestNet::pack("FIELD","client","serial_request_v3",body);
            return sender.writeDatagram(wire,QHostAddress::LocalHost,quint16(port))==wire.size();
        };
        const auto band20=LogDatabase::contestSerialBandScope("event","20m"), band40=LogDatabase::contestSerialBandScope("event","40m");
        QVERIFY(send(band20,"a")); QTRY_COMPARE_WITH_TIMEOUT(grants.size(),1,5000); QCOMPARE(grants.at(0).at(0).toJsonObject().value("serial").toInt(),1);
        QVERIFY(send(band40,"b")); QTRY_COMPARE_WITH_TIMEOUT(grants.size(),2,5000); QCOMPARE(grants.at(1).at(0).toJsonObject().value("serial").toInt(),1);
        QVERIFY(send(LogDatabase::contestSerialBandScope("other","40m"),"c")); QTest::qWait(300); QCOMPARE(grants.size(),2);
        QVERIFY(send("band-v1:event:invalid","d")); QTest::qWait(300); QCOMPARE(grants.size(),2);
        QCOMPARE(db.contestSerialHighWater(band20),1); QCOMPARE(db.contestSerialHighWater(band40),1);
        net.setEnabled(false);
    }
    void bandRequesterRejectsMisroutedUdpGrant()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("requester.sqlite")));
        const QString state=QStringLiteral("{\"active\":true,\"kind\":\"contest\",\"contestId\":\"CQ-WPX-CW\",\"serialEnabled\":true}");
        QSqlQuery q(db.connection()); q.prepare("INSERT INTO activation_run(uuid,started_at,initial_json,last_json) VALUES('session','2026',?,?)"); q.addBindValue(state); q.addBindValue(state); QVERIFY(q.exec());
        QUdpSocket probe; QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const int port=probe.localPort(); probe.close();
        NetController::Context ctx; ctx.db=&db; ctx.durableSerialSession=[] { return QString("session"); }; ctx.durableSerialContestId=[] { return QString("CQ-WPX-CW"); };
        NetController net(ctx); net.setIdForTests("client"); net.setGroup("FIELD"); net.setPort(port); net.setTarget(QHostAddress::LocalHost);
        QVERIFY(net.configureDurableBandSerialAuthority("event","20m","authority").isEmpty());
        QSignalSpy sent(&net,&NetController::durableSerialRequestSent), accepted(&net,&NetController::durableSerialGrantAccepted);
        net.setEnabled(true); QVERIFY(net.requestDurableSerial(1).isEmpty()); QTRY_VERIFY_WITH_TIMEOUT(sent.size()>=1,4000);
        auto body=sent.first().first().toJsonObject(); body.insert("serial",7); body.insert("session","relay");
        QUdpSocket relay; int seq=0;
        auto send=[&](QJsonObject frame) { frame.insert("seq",++seq); const auto bytes=ContestNet::pack("FIELD","authority","serial_grant_v3",frame); return relay.writeDatagram(bytes,QHostAddress::LocalHost,quint16(port))==bytes.size(); };
        auto wrong=body; wrong.insert("scope",LogDatabase::contestSerialBandScope("other","20m")); QVERIFY(send(wrong));
        QTest::qWait(300); QCOMPARE(accepted.size(),0); QVERIFY(net.durableSerialGrantForQso().isEmpty());
        QVERIFY(!net.configureDurableBandSerialAuthority("other","20m","authority").isEmpty());
        QVERIFY(send(body)); QTRY_COMPARE_WITH_TIMEOUT(accepted.size(),1,4000);
        const auto grant=net.durableSerialGrantForQso(); QCOMPARE(grant.value("bandEvent").toString(),QString("event")); QCOMPARE(grant.value("serial").toInt(),7);
        net.setEnabled(false);
    }
    void durableGrantFollowsTrackedActivation()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path()); QCoreApplication::setOrganizationName("DecoNetBoundTest"); QCoreApplication::setApplicationName("Bound"); QSettings().setValue("net/enabled",false);
        LogDatabase db; QVERIFY(db.open(dir.filePath("bound.sqlite"))); QUdpSocket probe; QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const int port=probe.localPort(); probe.close();
        QString session="session-a"; NetController::Context ctx; ctx.db=&db; ctx.durableSerialSession=[&] { return session; };
        NetController net(ctx); net.setIdForTests("self"); net.setGroup("FIELD"); net.setPort(port); net.setTarget(QHostAddress::LocalHost);
        QVERIFY(net.configureDurableSerialAuthority("event","self").isEmpty()); net.setEnabled(true);
        QVERIFY(net.requestDurableSerial(10).isEmpty()); QTRY_VERIFY_WITH_TIMEOUT(!net.durableSerialGrantForQso().isEmpty(),5000);
        const auto grant=net.durableSerialGrantForQso(); const QString requestId=grant.value("requestId").toString();
        QCOMPARE(db.contestSerialActivationSession("event","self",requestId),QString("session-a"));
        session="session-b"; QVERIFY(net.durableSerialGrantForQso().isEmpty());
        QString requestError;
        QElapsedTimer retryTimer; retryTimer.start();
        do {
            requestError=net.requestDurableSerial(10);
            if (requestError.isEmpty() || !requestError.contains("operation in progress")) break;
            QTest::qWait(20);
        } while (retryTimer.elapsed()<5000);
        QVERIFY2(requestError.isEmpty(),qPrintable(requestError)); QTRY_VERIFY_WITH_TIMEOUT(net.durableSerialStatus().contains("another activation"),5000);
        session="session-a"; QCOMPARE(net.durableSerialGrantForQso().value("requestId").toString(),requestId);
        QVERIFY(db.beginContestSerialRequest("legacy","self","old","self",20).ok);
        QVERIFY(db.acceptContestSerialGrant("legacy","self","old","self",20).ok);
        QVERIFY(net.configureDurableSerialAuthority("legacy","self").isEmpty());
        QVERIFY(net.durableSerialGrantForQso().isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(net.durableSerialStatus().contains("needs review"),5000);
        QCOMPARE(db.contestSerialRequest("legacy","self","old").state,QString("granted"));
        const auto review=net.legacySerialReview(); QCOMPARE(review.value("requestId").toString(),QString("old"));
        session="session-b"; QVERIFY(!net.bindReviewedLegacySerial(review).isEmpty());
        QVERIFY(db.contestSerialActivationSession("legacy","self","old").isEmpty());
        session="session-a"; QVERIFY(net.bindReviewedLegacySerial(review).isEmpty());
        QCOMPARE(db.contestSerialActivationSession("legacy","self","old"),QString("session-a"));
        QCOMPARE(net.durableSerialGrantForQso().value("serial").toInt(),20);
        QVERIFY(!net.bindReviewedLegacySerial(review).isEmpty());
        net.setEnabled(false);
    }
    void selfAuthoritySharesDurableSequenceAndRecovers()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path()); QCoreApplication::setOrganizationName("DecoNetSelfTest"); QCoreApplication::setApplicationName("Self"); QSettings().setValue("net/enabled",false);
        LogDatabase db; QVERIFY(db.open(dir.filePath("self.sqlite"))); QUdpSocket probe; QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const int port=probe.localPort(); probe.close();
        NetController::Context ctx; ctx.db=&db; NetController net(ctx); net.setIdForTests("self"); net.setGroup("FIELD"); net.setPort(port); net.setTarget(QHostAddress::LocalHost);
        QVERIFY(net.configureDurableSerialAuthority("event","self").isEmpty()); net.setEnabled(true);
        QVERIFY(net.requestDurableSerial(10).isEmpty()); QTRY_VERIFY_WITH_TIMEOUT(!net.durableSerialGrantForQso().isEmpty(),4000);
        auto grant=net.durableSerialGrantForQso(); QCOMPARE(grant.value("serial").toInt(),10); const auto requestId=grant.value("requestId").toString();
        const auto peer=db.reserveContestSerial("event","remote","req-peer",1); QVERIFY(peer.ok); QCOMPARE(peer.serial,11);
        net.setEnabled(false); db.close(); QVERIFY(db.open(dir.filePath("self.sqlite")));
        QVERIFY(net.configureDurableSerialAuthority("event","self").isEmpty()); net.setEnabled(true); QTRY_VERIFY_WITH_TIMEOUT(net.durableSerialStatus().contains("Experimental grant: 10"),4000);
        grant=net.durableSerialGrantForQso(); QCOMPARE(grant.value("requestId").toString(),requestId);
        QVERIFY(db.consumeContestSerialGrant("event","self",requestId,"test-use").ok);
        QVERIFY(net.requestDurableSerial(1).isEmpty()); QTRY_VERIFY_WITH_TIMEOUT(net.durableSerialGrantForQso().value("serial").toInt()==12,4000); net.setEnabled(false);
    }
    void selfAuthorityRecoversReservationBeforeGrant()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path()); QCoreApplication::setOrganizationName("DecoNetSelfRestartTest"); QCoreApplication::setApplicationName("SelfRestart"); QSettings().setValue("net/enabled",false);
        const QString path=dir.filePath("self.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); QVERIFY(db.beginContestSerialRequest("event","self","saved-request","self",5).ok); const auto held=db.reserveContestSerial("event","self","saved-request",5); QVERIFY(held.ok); QCOMPARE(held.serial,5); }
        LogDatabase db; QVERIFY(db.open(path)); QUdpSocket probe; QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const int port=probe.localPort(); probe.close();
        NetController::Context ctx; ctx.db=&db; NetController net(ctx); net.setIdForTests("self"); net.setGroup("FIELD"); net.setPort(port); net.setTarget(QHostAddress::LocalHost);
        QVERIFY(net.configureDurableSerialAuthority("event","self").isEmpty()); net.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(!net.durableSerialGrantForQso().isEmpty(),4000); const auto grant=net.durableSerialGrantForQso();
        QCOMPARE(grant.value("requestId").toString(),QString("saved-request")); QCOMPARE(grant.value("serial").toInt(),5);
        const auto peer=db.reserveContestSerial("event","remote","peer",1); QVERIFY(peer.ok); QCOMPARE(peer.serial,6); net.setEnabled(false);
    }
    void retryDoesNotCreateNewRequestAfterExternalConsumption()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path()); QCoreApplication::setOrganizationName("DecoNetExternalTest"); QCoreApplication::setApplicationName("Retry"); QSettings().setValue("net/enabled",false);
        LogDatabase db; QVERIFY(db.open(dir.filePath("requester.sqlite"))); QUdpSocket probe; QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const int port=probe.localPort(); probe.close();
        NetController::Context ctx; ctx.db=&db; NetController net(ctx); net.setIdForTests("client-a"); net.setGroup("FIELD"); net.setPort(port); net.setTarget(QHostAddress::LocalHost);
        QVERIFY(net.configureDurableSerialAuthority("event","authority").isEmpty()); QSignalSpy sent(&net,&NetController::durableSerialRequestSent); net.setEnabled(true);
        QVERIFY(net.requestDurableSerial(9).isEmpty()); QTRY_COMPARE_WITH_TIMEOUT(sent.size(),1,4000);
        const auto id=sent.at(0).at(0).toJsonObject().value("requestId").toString(); QVERIFY(db.acceptContestSerialGrant("event","client-a",id,"authority",9).ok);
        QVERIFY(db.consumeContestSerialGrant("event","client-a",id,"external-use").ok);
        QTest::qWait(2500); QCOMPARE(sent.size(),1); QVERIFY(net.durableSerialStatus().contains("no longer active"));
        QVERIFY(!db.activeContestSerialRequest("event","client-a").ok); net.setEnabled(false);
    }
    void configuredNetworkRecoversPendingRequestWithoutCreatingOne()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path()); QCoreApplication::setOrganizationName("DecoNetResumeTest"); QCoreApplication::setApplicationName("Resume");
        QSettings().setValue("net/enabled",false); const QString path=dir.filePath("requester.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); QVERIFY(db.beginContestSerialRequest("event","client-a","persisted","authority",19).ok); }
        LogDatabase db; QVERIFY(db.open(path)); QUdpSocket probe; QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const int port=probe.localPort(); probe.close();
        NetController::Context ctx; ctx.db=&db; NetController net(ctx); net.setIdForTests("client-a"); net.setGroup("FIELD"); net.setPort(port); net.setTarget(QHostAddress::LocalHost);
        QVERIFY(net.configureDurableSerialAuthority("event","authority").isEmpty()); QSignalSpy sent(&net,&NetController::durableSerialRequestSent);
        net.setEnabled(true); QTRY_COMPARE_WITH_TIMEOUT(sent.size(),1,4000);
        const auto frame=sent.at(0).at(0).toJsonObject(); QCOMPARE(frame.value("requestId").toString(),QString("persisted")); QCOMPARE(frame.value("minimum").toInt(),19);
        const auto saved=db.activeContestSerialRequest("event","client-a"); QCOMPARE(saved.state,QString("pending")); QCOMPARE(saved.serial,0);
        QVERIFY(net.configureDurableSerialAuthority("event","other-authority").isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(net.durableSerialStatus().contains("different authority"),4000); QCOMPARE(sent.size(),1);
        QVERIFY(net.configureDurableSerialAuthority("new-event","authority").isEmpty()); const auto count=sent.size(); QTest::qWait(800); QCOMPARE(sent.size(),count);
        QVERIFY(!db.activeContestSerialRequest("new-event","client-a").ok); net.setEnabled(false);
    }
    void twoControllersRecoverRequestAfterAuthorityStarts_data()
    {
        QTest::addColumn<bool>("loseFirstGrant");
        QTest::addColumn<bool>("restartAuthority");
        QTest::newRow("normal delivery") << false << false;
        QTest::newRow("first grant lost") << true << false;
        QTest::newRow("grant lost and authority reopened") << true << true;
    }
    void twoControllersRecoverRequestAfterAuthorityStarts()
    {
        QFETCH(bool,loseFirstGrant); QFETCH(bool,restartAuthority);
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path()); QCoreApplication::setOrganizationName("DecoNetPairTest"); QCoreApplication::setApplicationName("Pair");
        QSettings().setValue("net/enabled",false); LogDatabase requesterDb,authorityDb;
        QVERIFY(requesterDb.open(dir.filePath("requester.sqlite"))); QVERIFY(authorityDb.open(dir.filePath("authority.sqlite")));
        QUdpSocket probe; QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const int port=probe.localPort();
        QUdpSocket authorityProbe; QVERIFY(authorityProbe.bind(QHostAddress::LocalHost,0)); const int authorityPort=authorityProbe.localPort(); probe.close(); authorityProbe.close();
        NetController::Context requesterCtx; requesterCtx.db=&requesterDb; NetController requester(requesterCtx);
        NetController::Context authorityCtx; authorityCtx.db=&authorityDb; NetController authority(authorityCtx);
        requester.setIdForTests("client-a"); authority.setIdForTests("authority");
        requester.setPort(port); authority.setPort(authorityPort);
        for (auto* net : {&requester,&authority}) { net->setGroup("FIELD"); net->setTarget(QHostAddress::LocalHost); QVERIFY(net->configureDurableSerialAuthority("event","authority").isEmpty()); }
        QUdpSocket relay; int seq=0;
        auto forward=[&](const QString& from,const QString& type,QJsonObject body,int targetPort) {
            body.insert("seq",++seq); body.insert("session","local-relay"); const auto bytes=ContestNet::pack("FIELD",from,type,body);
            relay.writeDatagram(bytes,QHostAddress::LocalHost,quint16(targetPort));
        };
        connect(&requester,&NetController::durableSerialRequestSent,&requester,[&](const QJsonObject& body) { if (authority.running()) forward("client-a","serial_request_v3",body,authorityPort); });
        int grantCount=0; QList<int> allocated;
        connect(&authority,&NetController::durableSerialGrantReady,&authority,[&](const QJsonObject& body) {
            ++grantCount; allocated << body.value("serial").toInt();
            if (restartAuthority && grantCount==1) {
                QTimer::singleShot(0,&authority,[&] {
                    authority.setEnabled(false); authorityDb.close();
                    QVERIFY(authorityDb.open(dir.filePath("authority.sqlite"))); authority.setEnabled(true);
                });
            }
            if (!loseFirstGrant || grantCount>1) forward("authority","serial_grant_v3",body,port);
        });
        QSignalSpy sent(&requester,&NetController::durableSerialRequestSent), accepted(&requester,&NetController::durableSerialGrantAccepted);
        requester.setEnabled(true); QVERIFY(requester.running()); QVERIFY(requester.requestDurableSerial(11).isEmpty()); QTRY_COMPARE_WITH_TIMEOUT(sent.size(),1,10000);
        QTest::qWait(200); QCOMPARE(accepted.size(),0); auto pending=requesterDb.activeContestSerialRequest("event","client-a"); QVERIFY(pending.ok); QCOMPARE(pending.state,QString("pending"));
        authority.setEnabled(true); QVERIFY(authority.running());
        QTRY_COMPARE_WITH_TIMEOUT(accepted.size(),1,10000); QVERIFY(sent.size()>=2); auto granted=requesterDb.activeContestSerialRequest("event","client-a");
        QCOMPARE(granted.requestId,pending.requestId); QCOMPARE(granted.state,QString("granted")); QCOMPARE(granted.serial,11);
        QVERIFY(grantCount >= (loseFirstGrant ? 2 : 1));
        for (const int serial : allocated) QCOMPARE(serial,11);
        QSqlQuery reservations(authorityDb.connection()); QVERIFY(reservations.exec("SELECT COUNT(*) FROM contest_serial_reservation WHERE scope='event'"));
        QVERIFY(reservations.next()); QCOMPARE(reservations.value(0).toInt(),1);
        reservations.finish(); const auto next=authorityDb.reserveContestSerial("event","client-b","new-request",1);
        QVERIFY(next.ok); QCOMPARE(next.serial,12);
        const auto count=sent.size(); QTest::qWait(2500); QCOMPARE(sent.size(),count);
        requester.setEnabled(false); authority.setEnabled(false);
    }
    void bandAuthorityServesTwoControllerStations_data()
    {
        QTest::addColumn<QString>("secondBand");
        QTest::addColumn<bool>("restartAuthority");
        QTest::newRow("different bands") << QString("40m") << false;
        QTest::newRow("same band") << QString("20m") << false;
        QTest::newRow("different bands after authority restart") << QString("40m") << true;
    }
    void bandAuthorityServesTwoControllerStations()
    {
        QFETCH(QString,secondBand);
        QFETCH(bool,restartAuthority);
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path()); QCoreApplication::setOrganizationName("DecoBandPair"); QCoreApplication::setApplicationName("Pair"); QSettings().setValue("net/enabled",false);
        LogDatabase authorityDb,aDb,bDb; QVERIFY(authorityDb.open(dir.filePath("authority.sqlite"))); QVERIFY(aDb.open(dir.filePath("a.sqlite"))); QVERIFY(bDb.open(dir.filePath("b.sqlite")));
        const QString state=QStringLiteral("{\"active\":true,\"kind\":\"contest\",\"contestId\":\"CQ-WPX-CW\",\"serialEnabled\":true}");
        for (auto* db : {&aDb,&bDb}) { QSqlQuery q(db->connection()); q.prepare("INSERT INTO activation_run(uuid,started_at,initial_json,last_json) VALUES('session','2026',?,?)"); q.addBindValue(state); q.addBindValue(state); QVERIFY(q.exec()); }
        QUdpSocket p1,p2,p3; QVERIFY(p1.bind(QHostAddress::LocalHost,0)); QVERIFY(p2.bind(QHostAddress::LocalHost,0)); QVERIFY(p3.bind(QHostAddress::LocalHost,0));
        const int authorityPort=p1.localPort(),aPort=p2.localPort(),bPort=p3.localPort(); p1.close(); p2.close(); p3.close();
        NetController::Context ac; ac.db=&authorityDb; NetController authority(ac);
        NetController::Context ca; ca.db=&aDb; ca.durableSerialSession=[] { return QString("session"); }; ca.durableSerialContestId=[] { return QString("CQ-WPX-CW"); }; NetController a(ca);
        NetController::Context cb; cb.db=&bDb; cb.durableSerialSession=ca.durableSerialSession; cb.durableSerialContestId=ca.durableSerialContestId; NetController b(cb);
        authority.setIdForTests("authority"); a.setIdForTests("a"); b.setIdForTests("b"); authority.setPort(authorityPort); a.setPort(aPort); b.setPort(bPort);
        for (auto* net : {&authority,&a,&b}) { net->setGroup("FIELD"); net->setTarget(QHostAddress::LocalHost); }
        QVERIFY(authority.configureDurableBandSerialAuthority("event","20m","authority").isEmpty());
        QVERIFY(a.configureDurableBandSerialAuthority("event","20m","authority").isEmpty()); QVERIFY(b.configureDurableBandSerialAuthority("event",secondBand,"authority").isEmpty());
        QUdpSocket relay; int seq=0, bGrants=0; bool authorityRestarted=false;
        auto forward=[&](const QString& from,const QString& type,QJsonObject body,int port) { body.insert("seq",++seq); body.insert("session","relay"); const auto bytes=ContestNet::pack("FIELD",from,type,body); relay.writeDatagram(bytes,QHostAddress::LocalHost,quint16(port)); };
        connect(&a,&NetController::durableSerialRequestSent,&a,[&](const QJsonObject& body){ forward("a","serial_request_v3",body,authorityPort); });
        connect(&b,&NetController::durableSerialRequestSent,&b,[&](const QJsonObject& body){ forward("b","serial_request_v3",body,authorityPort); });
        connect(&authority,&NetController::durableSerialGrantReady,&authority,[&](const QJsonObject& body){
            const bool isB=body.value("requester").toString()=="b";
            if (isB && ++bGrants==1) {
                if (restartAuthority) QTimer::singleShot(0,&authority,[&] {
                    authority.setEnabled(false); authorityDb.close();
                    QVERIFY(authorityDb.open(dir.filePath("authority.sqlite"))); authority.setEnabled(true); authorityRestarted=true;
                });
                return;
            }
            forward("authority","serial_grant_v3",body,isB?bPort:aPort);
        });
        authority.setEnabled(true); a.setEnabled(true); b.setEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(authority.durableSerialStatus().contains("No saved serial request"),5000);
        QTRY_VERIFY_WITH_TIMEOUT(a.durableSerialStatus().contains("No saved serial request"),5000);
        QTRY_VERIFY_WITH_TIMEOUT(b.durableSerialStatus().contains("No saved serial request"),5000);
        QVERIFY(a.requestDurableSerial(1).isEmpty()); QVERIFY(b.requestDurableSerial(1).isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!a.durableSerialGrantForQso().isEmpty(),12000);
        QTRY_VERIFY_WITH_TIMEOUT(!b.durableSerialGrantForQso().isEmpty(),12000);
        const int aSerial=a.durableSerialGrantForQso().value("serial").toInt(), bSerial=b.durableSerialGrantForQso().value("serial").toInt();
        if (secondBand=="20m") { QCOMPARE(qMin(aSerial,bSerial),1); QCOMPARE(qMax(aSerial,bSerial),2); }
        else { QCOMPARE(aSerial,1); QCOMPARE(bSerial,1); }
        QVERIFY(bGrants>=2);
        QCOMPARE(authorityRestarted,restartAuthority);
        QCOMPARE(a.durableSerialGrantForQso().value("band").toString(),QString("20m")); QCOMPARE(b.durableSerialGrantForQso().value("band").toString(),secondBand);
        QCOMPARE(authorityDb.contestSerialHighWater(LogDatabase::contestSerialBandScope("event","20m")),secondBand=="20m"?2:1);
        QCOMPARE(authorityDb.contestSerialHighWater(LogDatabase::contestSerialBandScope("event","40m")),secondBand=="20m"?0:1);
        authority.setEnabled(false); a.setEnabled(false); b.setEnabled(false);
    }
    void bandAuthorityRecoversAfterProcessKill()
    {
        using namespace decolog::core; using decolog::app::NetController;
        const QString path=qEnvironmentVariable("DECOLOG_BAND_AUTHORITY_DB");
        if (!path.isEmpty()) {
            QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,QFileInfo(path).absolutePath());
            QCoreApplication::setOrganizationName("BandAuthorityChild"); QCoreApplication::setApplicationName("Authority"); QSettings().setValue("net/enabled",false);
            LogDatabase db; QVERIFY(db.open(path)); NetController::Context ctx; ctx.db=&db; NetController net(ctx);
            net.setIdForTests("authority"); net.setGroup("FIELD"); net.setPort(qEnvironmentVariableIntValue("DECOLOG_BAND_AUTHORITY_PORT")); net.setTarget(QHostAddress::LocalHost);
            QVERIFY(net.configureDurableBandSerialAuthority("event","20m","authority").isEmpty()); net.setEnabled(true);
            QTRY_VERIFY_WITH_TIMEOUT(net.running() && net.durableSerialStatus().contains("No saved serial request"),5000);
            connect(&net,&NetController::durableSerialGrantReady,&net,[](const QJsonObject& body) {
                const auto msg=QString("BAND_GRANT %1 %2\n").arg(body.value("scope").toString()).arg(body.value("serial").toInt()).toUtf8();
                fwrite(msg.constData(),1,size_t(msg.size()),stdout); fflush(stdout);
            });
            fputs("BAND_READY\n",stdout); fflush(stdout); QEventLoop loop; QTimer::singleShot(30000,&loop,&QEventLoop::quit); loop.exec(); return;
        }
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString dbPath=dir.filePath("authority.sqlite");
        QUdpSocket probe; QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const quint16 port=probe.localPort(); probe.close();
        QProcess child; auto env=QProcessEnvironment::systemEnvironment(); env.insert("DECOLOG_BAND_AUTHORITY_DB",dbPath); env.insert("DECOLOG_BAND_AUTHORITY_PORT",QString::number(port)); child.setProcessEnvironment(env); child.setProcessChannelMode(QProcess::MergedChannels);
        auto start=[&] { child.start(QCoreApplication::applicationFilePath(),{"bandAuthorityRecoversAfterProcessKill"}); return child.waitForStarted(5000); };
        QByteArray output;
        auto waitFor=[&](const QByteArray& marker) { QElapsedTimer timer; timer.start(); while(timer.elapsed()<10000) { output+=child.readAll(); if(output.contains(marker)) return true; if(child.state()==QProcess::NotRunning) break; child.waitForReadyRead(100); } return false; };
        QUdpSocket sender; int seq=0;
        auto request=[&](const QString& band,const QString& requester,const QString& id) {
            const auto scope=LogDatabase::contestSerialBandScope("event",band);
            QJsonObject body{{"serialProtocol",1},{"scope",scope},{"requester",requester},{"requestId",id},{"authority","authority"},{"minimum",1},{"session","peer"},{"seq",++seq}};
            const auto packet=ContestNet::pack("FIELD",requester,"serial_request_v3",body);
            return sender.writeDatagram(packet,QHostAddress::LocalHost,port)==packet.size();
        };
        QVERIFY(start()); QVERIFY2(waitFor("BAND_READY"),output.constData()); output.clear(); QVERIFY(request("20m","client","request"));
        QVERIFY2(waitFor("BAND_GRANT band-v1:event:20m 1"),output.constData()); child.kill(); QVERIFY(child.waitForFinished(5000));
        output.clear(); QVERIFY(start()); QVERIFY2(waitFor("BAND_READY"),output.constData()); output.clear();
        QVERIFY(request("20m","client","request")); QVERIFY2(waitFor("BAND_GRANT band-v1:event:20m 1"),output.constData()); output.clear();
        QVERIFY(request("40m","client","other-band")); QVERIFY2(waitFor("BAND_GRANT band-v1:event:40m 1"),output.constData()); output.clear();
        QVERIFY(request("20m","other","next")); QVERIFY2(waitFor("BAND_GRANT band-v1:event:20m 2"),output.constData());
        child.kill(); QVERIFY(child.waitForFinished(5000)); LogDatabase db; QVERIFY(db.open(dbPath));
        QCOMPARE(db.contestSerialHighWater(LogDatabase::contestSerialBandScope("event","20m")),2);
        QCOMPARE(db.contestSerialHighWater(LogDatabase::contestSerialBandScope("event","40m")),1);
    }
    void requesterRetriesSamePersistedRequestWithoutAuthority()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path()); QCoreApplication::setOrganizationName("DecoNetRequestTest"); QCoreApplication::setApplicationName("Request");
        QSettings().setValue("net/enabled",false); LogDatabase db; QVERIFY(db.open(dir.filePath("requester.sqlite")));
        QUdpSocket probe; QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const int port=probe.localPort(); probe.close();
        NetController::Context ctx; ctx.db=&db; NetController net(ctx); net.setIdForTests("client-a"); net.setGroup("FIELD"); net.setPort(port); net.setTarget(QHostAddress::LocalHost);
        net.setTarget(QHostAddress::LocalHost); QVERIFY(net.configureDurableSerialAuthority("event","authority").isEmpty()); net.setEnabled(true); QVERIFY(net.running());
        QSignalSpy requests(&net,&NetController::durableSerialRequestSent);
        QVERIFY(net.requestDurableSerial(7).isEmpty()); QTRY_COMPARE_WITH_TIMEOUT(requests.size(),1,10000);
        const auto first=requests.at(0).at(0).toJsonObject(); const auto requestId=first.value("requestId").toString(); QVERIFY(!requestId.isEmpty());
        auto stored=db.activeContestSerialRequest("event","client-a"); QVERIFY(stored.ok); QCOMPARE(stored.state,QString("pending")); QCOMPARE(stored.serial,0); QCOMPARE(stored.requestId,requestId);
        QVERIFY(net.requestDurableSerial(7).isEmpty()); QTRY_COMPARE_WITH_TIMEOUT(requests.size(),2,10000);
        QCOMPARE(requests.at(1).at(0).toJsonObject().value("requestId").toString(),requestId);
        QVERIFY(net.requestDurableSerial(8).isEmpty()); QTRY_VERIFY_WITH_TIMEOUT(net.durableSerialStatus().contains("different authority or minimum"),10000);
        QCOMPARE(requests.size(),2); QCOMPARE(db.activeContestSerialRequest("event","client-a").requestId,requestId);
        db.close(); QVERIFY(db.open(dir.filePath("requester.sqlite")));
        QTRY_VERIFY_WITH_TIMEOUT(net.durableSerialStatus().contains("Retry stopped"),4000); QCOMPARE(requests.size(),2); net.setEnabled(false);
        stored=db.activeContestSerialRequest("event","client-a"); QCOMPARE(stored.state,QString("pending")); QCOMPARE(stored.requestId,requestId);
    }
    void requesterPersistsValidatedGrantFromUdp()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path()); QCoreApplication::setOrganizationName("DecoNetGrantTest"); QCoreApplication::setApplicationName("Grant");
        QSettings().setValue("net/enabled",false);
        LogDatabase db, authority; QVERIFY(db.open(dir.filePath("requester.sqlite"))); QVERIFY(authority.open(dir.filePath("authority.sqlite")));
        auto req=db.beginContestSerialRequest("event","client-a","request-a","authority",7); QVERIFY(req.ok);
        const auto reply=contestserial::handleRequest(authority,"event","authority","client-a",contestserial::requestFrame(req)); QVERIFY(reply.ok);
        QUdpSocket probe; QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const int port=probe.localPort(); probe.close();
        NetController::Context ctx; ctx.db=&db; NetController net(ctx); net.setIdForTests("client-a"); net.setGroup("FIELD"); net.setPort(port); net.setTarget(QHostAddress::LocalHost);
        QVERIFY(net.configureDurableSerialAuthority("event","authority").isEmpty()); QSignalSpy accepted(&net,&NetController::durableSerialGrantAccepted);
        net.setEnabled(true); QVERIFY(net.running()); QUdpSocket sender;
        auto transmit=[&](const QString& from,int seq,const QJsonObject& payload) { auto body=payload; body.insert("seq",seq); body.insert("session","authority-session");
            const auto bytes=ContestNet::pack("FIELD",from,"serial_grant_v3",body); return sender.writeDatagram(bytes,QHostAddress::LocalHost,quint16(port))==bytes.size(); };
        QVERIFY(transmit("impostor",1,reply.body)); QTest::qWait(150); QCOMPARE(accepted.size(),0);
        QCOMPARE(db.contestSerialRequest("event","client-a","request-a").state,QString("pending"));
        auto wrongScope=reply.body; wrongScope.insert("scope","another-event");
        QVERIFY(transmit("authority",2,wrongScope)); QTest::qWait(150); QCOMPARE(accepted.size(),0);
        QCOMPARE(db.contestSerialRequest("event","client-a","request-a").state,QString("pending"));
        auto belowMinimum=reply.body; belowMinimum.insert("serial",6);
        QVERIFY(transmit("authority",3,belowMinimum)); QTest::qWait(150); QCOMPARE(accepted.size(),0);
        QCOMPARE(db.contestSerialRequest("event","client-a","request-a").state,QString("pending"));
        QVERIFY(transmit("authority",4,reply.body)); QTRY_COMPARE_WITH_TIMEOUT(accepted.size(),1,10000);
        auto saved=db.contestSerialRequest("event","client-a","request-a"); QVERIFY(saved.ok); QCOMPARE(saved.state,QString("granted")); QCOMPARE(saved.serial,7);
        QVERIFY(db.consumeContestSerialGrant("event", "client-a", "request-a", "qso-a").ok);
        const auto next = db.beginContestSerialRequest("event", "client-a", "request-b", "authority", 7);
        QVERIFY(next.ok);
        const auto nextReply = contestserial::handleRequest(authority, "event", "authority", "client-a", contestserial::requestFrame(next));
        QVERIFY(nextReply.ok);
        QCOMPARE(nextReply.body.value("serial").toInt(), 8);
        QVERIFY(transmit("authority",5,reply.body));
        QTest::qWait(300);
        QCOMPARE(accepted.size(),1);
        QCOMPARE(db.activeContestSerialRequest("event","client-a").state,QString("pending"));
        QVERIFY(transmit("authority",6,nextReply.body));
        QTRY_COMPARE_WITH_TIMEOUT(accepted.size(),2,10000);
        QCOMPARE(db.activeContestSerialRequest("event","client-a").serial,8);
        net.setEnabled(false); db.close(); QVERIFY(db.open(dir.filePath("requester.sqlite")));
        saved=db.contestSerialRequest("event","client-a","request-a"); QCOMPARE(saved.state,QString("consumed")); QCOMPARE(saved.serial,7);
        saved=db.contestSerialRequest("event","client-a","request-b"); QCOMPARE(saved.state,QString("granted")); QCOMPARE(saved.serial,8);
    }
    void explicitAuthorityPersistsRequestsAcrossUdpRetryAndRestart()
    {
        using namespace decolog::core; using decolog::app::NetController;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path()); QCoreApplication::setOrganizationName("DecoNetTest"); QCoreApplication::setApplicationName("SerialAuthority");
        QSettings().setValue("net/enabled",false);
        const auto path=dir.filePath("authority.sqlite"); LogDatabase db,client; QVERIFY(db.open(path)); QVERIFY(client.open(dir.filePath("client.sqlite")));
        const auto req=client.beginContestSerialRequest("event","client-a","req-a","authority",10); QVERIFY(req.ok);
        QUdpSocket probe; QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const int port=probe.localPort(); probe.close(); QUdpSocket sender;
        auto transmit=[&](int seq,const QJsonObject& payload,const QString& from=QStringLiteral("client-a")) {
            QJsonObject body=payload; body.insert("seq",seq); body.insert("session","client-session");
            const auto bytes=ContestNet::pack("FIELD",from,"serial_request_v3",body);
            return sender.writeDatagram(bytes,QHostAddress::LocalHost,quint16(port))==bytes.size();
        };
        { NetController::Context ctx; ctx.db=&db; NetController net(ctx); net.setIdForTests("authority"); net.setGroup("FIELD"); net.setPort(port); net.setTarget(QHostAddress::LocalHost);
          QVERIFY(net.configureDurableSerialAuthority("event","authority").isEmpty()); QSignalSpy grants(&net,&NetController::durableSerialGrantReady);
          net.setEnabled(true); QVERIFY(net.running()); QTRY_VERIFY_WITH_TIMEOUT(net.durableSerialStatus().contains("No saved serial request"),4000); const auto body=contestserial::requestFrame(req);
          QVERIFY(transmit(1,body)); QTRY_COMPARE_WITH_TIMEOUT(grants.size(),1,10000);
          const auto first=grants.at(0).at(0).toJsonObject(); QCOMPARE(first.value("serial").toInt(),10);
          QVERIFY(transmit(2,body)); QTRY_COMPARE_WITH_TIMEOUT(grants.size(),2,10000); QCOMPARE(grants.at(1).at(0).toJsonObject().value("serial").toInt(),10);
          auto wrong=body; wrong.insert("scope","other"); QVERIFY(transmit(3,wrong)); QTest::qWait(150); QCOMPARE(grants.size(),2); net.setEnabled(false); }
        db.close(); QVERIFY(db.open(path));
        { NetController::Context ctx; ctx.db=&db; NetController net(ctx); net.setIdForTests("authority"); net.setGroup("FIELD"); net.setPort(port); net.setTarget(QHostAddress::LocalHost);
          QVERIFY(net.configureDurableSerialAuthority("event","authority").isEmpty()); QSignalSpy grants(&net,&NetController::durableSerialGrantReady);
          net.setEnabled(true); QTRY_VERIFY_WITH_TIMEOUT(net.durableSerialStatus().contains("No saved serial request"),4000); QVERIFY(transmit(4,contestserial::requestFrame(req))); QTRY_COMPARE_WITH_TIMEOUT(grants.size(),1,10000);
          QCOMPARE(grants.at(0).at(0).toJsonObject().value("serial").toInt(),10);
          QVERIFY(!net.configureDurableSerialAuthority("event", "").isEmpty());
          QVERIFY(net.configureDurableSerialAuthority("event", "other-authority").isEmpty());
          QVERIFY(transmit(5,contestserial::requestFrame(req))); QTest::qWait(150); QCOMPARE(grants.size(),1);
          QVERIFY(net.configureDurableSerialAuthority("", "").isEmpty());
          QVERIFY(transmit(6,contestserial::requestFrame(req))); QTest::qWait(150); QCOMPARE(grants.size(),1); net.setEnabled(false); }
    }
    void queuedCallsKeepOrderAndRejectDuplicates()
    {
        decolog::app::NetController net({});
        QVERIFY(net.queueCall(" k1abc ").isEmpty());
        QVERIFY(net.queueCall("DL1XYZ/P").isEmpty());
        QVERIFY(!net.queueCall("K1ABC").isEmpty());
        QVERIFY(!net.queueCall("bad call").isEmpty());
        QCOMPARE(net.queuedCalls(),QStringList({"K1ABC","DL1XYZ/P"}));
        QVERIFY(net.moveQueuedCall(1,-1));
        QCOMPARE(net.takeQueuedCall(),QString("DL1XYZ/P"));
        QCOMPARE(net.queuedCalls(),QStringList({"K1ABC"}));
        QVERIFY(net.removeQueuedCall(0)); QVERIFY(net.takeQueuedCall().isEmpty());
    }
    void sessionMakesSequenceRestartSafe()
    {
        QCOMPARE(decolog::app::NetController::frameKey(QStringLiteral("session-a"), 1),
                 QStringLiteral("session-a:1"));
        QVERIFY(decolog::app::NetController::frameKey(QStringLiteral("session-a"), 1)
                != decolog::app::NetController::frameKey(QStringLiteral("session-b"), 1));
        QVERIFY(decolog::app::NetController::frameKey(QStringLiteral("legacy"), 1)
                != decolog::app::NetController::frameKey(QStringLiteral("session-a"), 1));
    }
};

QTEST_MAIN(TestNetController)
#include "tst_netcontroller.moc"
