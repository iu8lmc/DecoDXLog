#include "app/QslController.h"
#include "StartupTrace.h"
#include <QThread>
#include "core/ClubLogUploadJournal.h"
#include "core/CrxUploadJournal.h"
#include "core/HrdLogUploadJournal.h"
#include "core/ClubLogDownload.h"
#include "core/ClubLogBatchReconcile.h"
#include "core/CredentialStore.h"
#include "core/Adif.h"
#include "core/LogDatabase.h"
#include "core/SettingsTransfer.h"
#include "core/CredentialTransfer.h"
#include "core/CredentialTransferJob.h"
#include "core/SecretVault.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QFile>
#include <QDir>
#include <QSettings>
#include <QSqlQuery>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QElapsedTimer>
#include <QSignalSpy>
#include <QUuid>
#include <QLibrary>
#include <QSqlDriver>
#include <cstring>
#include <cstdio>
#include <algorithm>

namespace decolog::app {
using namespace decolog::core;

class QslControllerTest : public QObject {
    Q_OBJECT
    QTemporaryDir m_dir;
private slots:
    void adoptSecureLegacyClubLogKeyKeepsLocalValueAB()
    {
        QSettings settings; settings.remove("qsl/clubLogApiKey"); settings.sync();
        LogDatabase db; QVERIFY(db.open(":memory:"));
        QslController::Context ctx; ctx.db=&db; QslController controller(ctx);
        QVERIFY(!controller.adoptSecureLegacyClubLogApiKey("cl_personal-token"));
        QVERIFY(controller.adoptSecureLegacyClubLogApiKey("synthetic-legacy-key"));
        QCOMPARE(controller.clubLogApiKey(),QString("synthetic-legacy-key"));
        QVERIFY(!settings.contains("qsl/clubLogApiKey"));
        QVERIFY(!controller.adoptSecureLegacyClubLogApiKey("different-key"));
        QCOMPARE(controller.clubLogApiKey(),QString("synthetic-legacy-key"));
        settings.remove("qsl/clubLogApiKey"); settings.sync();
    }
    void protectedLegacyClubLogKeyUpdatesQslControllerAB()
    {
        if (!CredentialStore::compiledWithKeychain() || !vault::available()) QSKIP("keychain or OpenSSL unavailable");
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("source.sqlite")));
        QSettings settings; settings.remove("credentials"); settings.setValue("qsl/clubLogApiKey","synthetic-legacy-key"); settings.sync();
        CredentialStore store("synthetic-legacy-integration");
        QString secureKey;
        store.m_presenceBackendForTest=[](const QString&,std::function<void(CredentialStore::Presence)> done){done(CredentialStore::Presence::Absent);};
        store.m_writeBackendForTest=[&](const QString& id,const QString&,const QString& key,std::function<void(bool)> done){
            secureKey=key; QSettings s; s.setValue("credentials/"+id+"/stored",true); s.sync(); done(true);
        };
        store.m_readBackendForTest=[&](const QString&,CredentialStore::ReadCallback done){done(secureKey,{});};
        CredentialTransferJob job(&store,&db); QSignalSpy finished(&job,&CredentialTransferJob::finished);
        const auto path=QUrl::fromLocalFile(dir.filePath("protected.json"));
        job.exportFile(path,"synthetic-long-password");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(finished.takeFirst().at(0).toBool());
        settings.remove("qsl/clubLogApiKey"); settings.sync();
        QslController::Context ctx; ctx.db=&db; ctx.credentials=&store; QslController controller(ctx);
        QVERIFY(controller.clubLogApiKey().isEmpty());
        job.setImportPreflight([] { return true; });
        job.setLegacyClubLogKeyLoaded([&](const QString& key) { return controller.adoptSecureLegacyClubLogApiKey(key); });
        job.importFile(path,"synthetic-long-password");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(finished.takeFirst().at(0).toBool());
        QCOMPARE(controller.clubLogApiKey(),QString("synthetic-legacy-key"));
        QVERIFY(!settings.contains("qsl/clubLogApiKey")); QCOMPARE(secureKey,QString("synthetic-legacy-key"));
        QslController restarted(ctx); QCOMPARE(restarted.clubLogApiKey(),QString("synthetic-legacy-key"));
        settings.remove("qsl/clubLogApiKey"); settings.remove("credentials/clublog-legacy-apikey"); settings.sync();
    }
    void protectedLegacyClubLogNativeKeychainAB()
    {
        if (!CredentialStore::compiledWithKeychain() || !vault::available()) QSKIP("keychain or OpenSSL unavailable");
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("source.sqlite")));
        QSettings settings; settings.remove("credentials"); settings.setValue("qsl/clubLogApiKey","synthetic-native-key"); settings.sync();
        const QString serviceName=QStringLiteral("DecoDXLog-test-legacy-")+QUuid::createUuid().toString(QUuid::WithoutBraces);
        CredentialStore store(serviceName);
        bool probed=false; CredentialStore::Presence presence=CredentialStore::Presence::Unavailable;
        store.probePresence("clublog-legacy-apikey",[&](CredentialStore::Presence result) { presence=result; probed=true; });
        QTRY_VERIFY_WITH_TIMEOUT(probed,20000);
        if (presence==CredentialStore::Presence::Unavailable) QSKIP("native keychain is unavailable");
        QCOMPARE(presence,CredentialStore::Presence::Absent);
        struct Cleanup { CredentialStore& store; bool done{false}; ~Cleanup() {
            if (done) return; QSignalSpy spy(&store,&CredentialStore::finished);
            store.remove(QStringLiteral("clublog-legacy-apikey")); if (spy.isEmpty()) spy.wait(15000);
        } } cleanup{store};
        CredentialTransferJob job(&store,&db); QSignalSpy finished(&job,&CredentialTransferJob::finished);
        const auto path=QUrl::fromLocalFile(dir.filePath("protected.json"));
        job.exportFile(path,"synthetic-long-password");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY2(finished.first().at(0).toBool(),qPrintable(finished.first().at(1).toString())); finished.clear();
        settings.remove("qsl/clubLogApiKey"); settings.sync();
        QslController::Context ctx; ctx.db=&db; ctx.credentials=&store; QslController controller(ctx);
        job.setImportPreflight([] { return true; });
        job.setLegacyClubLogKeyLoaded([&](const QString& key) { return controller.adoptSecureLegacyClubLogApiKey(key); });
        job.importFile(path,"synthetic-long-password");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,20000); QVERIFY2(finished.first().at(0).toBool(),qPrintable(finished.first().at(1).toString()));
        QCOMPARE(controller.clubLogApiKey(),QString("synthetic-native-key")); QVERIFY(!settings.contains("qsl/clubLogApiKey"));
        CredentialStore freshStore(serviceName); QslController::Context freshCtx; freshCtx.db=&db; freshCtx.credentials=&freshStore;
        QslController restarted(freshCtx); QTRY_COMPARE_WITH_TIMEOUT(restarted.clubLogApiKey(),QString("synthetic-native-key"),20000);
        QSignalSpy removed(&store,&CredentialStore::finished); store.remove("clublog-legacy-apikey");
        QTRY_COMPARE_WITH_TIMEOUT(removed.size(),1,20000); QVERIFY2(removed.first().at(1).toBool(),qPrintable(removed.first().at(2).toString()));
        cleanup.done=true; settings.remove("credentials"); settings.remove("qsl/clubLogApiKey"); settings.sync();
    }
    void legacyClubLogWaitsForKeychainAndHonoursCancelAB()
    {
        QSettings settings; settings.remove("qsl/clubLogApiKey"); settings.remove("credentials");
        settings.setValue("credentials/clublog/stored",true); settings.setValue("credentials/clublog/account","synthetic@example.test");
        settings.setValue("credentials/clublog-legacy-apikey/stored",true); settings.sync();
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto qso=db.insertQso({{"CALL","K1TEST"},{"QSO_DATE","20261220"},{"TIME_ON","1200"},
                                     {"BAND","20m"},{"MODE","FT8"},{"STATION_CALLSIGN","K1LOCAL"}},"test");
        QVERIFY(qso.id>0);
        CredentialStore store("synthetic-legacy-wait"); CredentialStore::ReadCallback pending;
        store.m_readBackendForTest=[&](const QString& service,CredentialStore::ReadCallback done) {
            if (service==QLatin1String("clublog")) done("legacy-app-password",{});
            else pending=std::move(done);
        };
        QslController::Context ctx; ctx.db=&db; ctx.credentials=&store; ctx.stationCallsign=[] { return QString("K1LOCAL"); };
        QslController controller(ctx); controller.m_busyService="clublog"; controller.m_batch={qso.id};
        controller.startNext(); QVERIFY(controller.busy()); QVERIFY(bool(pending));
        QVERIFY(controller.clubLogApiKey().isEmpty());
        controller.cancel(); QVERIFY(!controller.busy());
        pending("synthetic-legacy-key",{}); QCoreApplication::processEvents();
        QVERIFY(!controller.busy());
        settings.remove("credentials"); settings.sync();
    }
    void protectedLegacyClubLogReportsLateConflictAB()
    {
        if (!CredentialStore::compiledWithKeychain() || !vault::available()) QSKIP("keychain or OpenSSL unavailable");
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("source.sqlite")));
        QSettings settings; settings.remove("credentials"); settings.setValue("qsl/clubLogApiKey","synthetic-source-key"); settings.sync();
        CredentialStore store("synthetic-legacy-late"); CredentialTransferJob job(&store,&db);
        QSignalSpy finished(&job,&CredentialTransferJob::finished);
        const auto path=QUrl::fromLocalFile(dir.filePath("protected.json"));
        job.exportFile(path,"synthetic-long-password");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(finished.takeFirst().at(0).toBool());
        settings.remove("qsl/clubLogApiKey"); settings.sync();
        QslController::Context ctx; ctx.db=&db; ctx.credentials=&store; QslController controller(ctx);
        store.m_presenceBackendForTest=[](const QString&,std::function<void(CredentialStore::Presence)> done){done(CredentialStore::Presence::Absent);};
        std::function<void(bool)> pending;
        store.m_writeBackendForTest=[&](const QString&,const QString&,const QString&,std::function<void(bool)> done){pending=std::move(done);};
        job.setImportPreflight([] { return true; });
        job.setLegacyClubLogKeyLoaded([&](const QString& key) { return controller.adoptSecureLegacyClubLogApiKey(key) || controller.clubLogApiKey()==key; });
        job.importFile(path,"synthetic-long-password"); QTRY_VERIFY_WITH_TIMEOUT(bool(pending),1000);
        controller.setClubLogApiKey("synthetic-local-key");
        settings.setValue("credentials/clublog-legacy-apikey/stored",true); settings.sync(); pending(true);
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); const auto result=finished.takeFirst();
        QVERIFY(!result.at(0).toBool()); QVERIFY(result.at(1).toString().contains("another key is active"));
        QCOMPARE(controller.clubLogApiKey(),QString("synthetic-local-key"));
        QCOMPARE(settings.value("qsl/clubLogApiKey").toString(),QString("synthetic-local-key"));
        settings.remove("credentials"); settings.remove("qsl/clubLogApiKey"); settings.sync();
    }
    void secureLegacyClubLogEditingAB()
    {
        QSettings settings; settings.remove("qsl/clubLogApiKey"); settings.remove("credentials");
        settings.setValue("credentials/clublog-legacy-apikey/stored",true); settings.sync();
        LogDatabase db; QVERIFY(db.open(":memory:")); CredentialStore store("synthetic-legacy-edit");
        store.m_readBackendForTest=[](const QString&,CredentialStore::ReadCallback done){done("old-key",{});};
        std::function<void(bool)> pendingWrite, pendingRemove; QString written;
        store.m_writeBackendForTest=[&](const QString&,const QString&,const QString& secret,std::function<void(bool)> done){written=secret; pendingWrite=std::move(done);};
        store.m_removeBackendForTest=[&](const QString&,std::function<void(bool)> done){pendingRemove=std::move(done);};
        QslController::Context ctx; ctx.db=&db; ctx.credentials=&store; QslController controller(ctx);
        QCOMPARE(controller.clubLogApiKey(),QString("old-key"));
        controller.setClubLogApiKey("new-key"); QVERIFY(bool(pendingWrite)); QCOMPARE(written,QString("new-key"));
        QCOMPARE(controller.clubLogApiKey(),QString("old-key")); QVERIFY(!settings.contains("qsl/clubLogApiKey"));
        auto write=std::move(pendingWrite); write(true); QCOMPARE(controller.clubLogApiKey(),QString("new-key"));
        controller.setClubLogApiKey("failed-key"); QVERIFY(bool(pendingWrite)); write=std::move(pendingWrite); write(false);
        QCOMPARE(controller.clubLogApiKey(),QString("new-key")); QVERIFY(!settings.contains("qsl/clubLogApiKey"));
        QVERIFY(settings.value("credentials/clublog-legacy-apikey/replacementPending").toBool());
        controller.setClubLogApiKey({}); QVERIFY(bool(pendingRemove)); auto remove=std::move(pendingRemove); remove(false);
        QCOMPARE(controller.clubLogApiKey(),QString("new-key"));
        QVERIFY(settings.value("credentials/clublog-legacy-apikey/replacementPending").toBool());
        controller.setClubLogApiKey({}); QVERIFY(bool(pendingRemove)); remove=std::move(pendingRemove); remove(true);
        QVERIFY(controller.clubLogApiKey().isEmpty()); QVERIFY(!store.hasStoredOrPending("clublog-legacy-apikey"));
        QVERIFY(!settings.contains("qsl/clubLogApiKey")); settings.remove("credentials"); settings.sync();
    }
    void missingCredentialsLargeQueueRemainsResponsive_data()
    {
        QTest::addColumn<QString>("service");
        QTest::newRow("eqsl") << QStringLiteral("eqsl");
        QTest::newRow("qrz") << QStringLiteral("qrz");
    }
    void missingCredentialsLargeQueueRemainsResponsive()
    {
        QFETCH(QString, service);
        LogDatabase db; QVERIFY(db.open(":memory:"));
        CredentialStore credentials("test-only");
        QSettings().remove("credentials/eqsl");
        QSettings().remove("credentials/qrzlogbook");
        QList<qint64> ids;
        for (int i = 0; i < 1200; ++i) {
            const auto result = db.insertQso({{"CALL", QString("K%1ABC").arg(i)}, {"QSO_DATE", "20261215"},
                                             {"TIME_ON", "1200"}, {"BAND", "20m"}, {"MODE", "FT8"}}, "test");
            QVERIFY(result.id > 0); ids.append(result.id);
        }
        QslController::Context ctx; ctx.db = &db; ctx.credentials = &credentials;
        QslController controller(ctx);
        controller.m_busyService = service;
        controller.m_batch = ids;
        int ticks = 0;
        QTimer heartbeat; heartbeat.setInterval(0);
        connect(&heartbeat, &QTimer::timeout, this, [&] { ++ticks; }); heartbeat.start();
        controller.startNext();
        QVERIFY(controller.busy());
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 30000);
        QVERIFY(ticks > 5);
        QCOMPARE(db.uploadPendingCount(service), ids.size());
        QVERIFY(controller.m_lastResult.value(service).contains("1200"));
    }
    void missingProfileCredentialsUseGeneralAccount()
    {
        CredentialStore credentials("test-only");
        QSettings().remove("credentials/eqsl@17");
        QSettings().setValue("credentials/eqsl/stored", true);
        QSettings().setValue("credentials/eqsl/account", "K1TEST");
        QCOMPARE(credentials.serviceFor("eqsl", 17), QString("eqsl"));
        QSettings().remove("credentials/eqsl");
    }
    void cancelledMissingCredentialsDoesNotResumeOldBatch()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto first = db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20261215"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","FT8"}},"test");
        const auto second = db.insertQso({{"CALL","K1BBB"},{"QSO_DATE","20261215"},{"TIME_ON","1201"},{"BAND","20m"},{"MODE","FT8"}},"test");
        QVERIFY(first.id > 0 && second.id > 0);
        QslController::Context ctx; ctx.db = &db;
        QslController controller(ctx);
        controller.m_busyService = "eqsl"; controller.m_batch = {first.id, second.id};
        controller.startNext(); QVERIFY(controller.busy());
        controller.cancel(); QTest::qWait(50);
        QVERIFY(!controller.busy()); QCOMPARE(db.uploadPendingCount("eqsl"), 2);
        QCOMPARE(db.qslStatus(second.id).size(), 0);
    }
    void loggedQsoWithMissingCredentialsKeepsContact()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        QSettings().remove("credentials/eqsl");
        CredentialStore credentials("test-only");
        QslController::Context ctx; ctx.db = &db; ctx.credentials = &credentials;
        QslController controller(ctx);
        controller.setAutoUpload("eqsl", true);
        controller.m_autoDelay.setInterval(1);
        const auto qso = db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20261215"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","FT8"}},"test");
        QVERIFY(qso.id > 0);
        controller.qsoLogged(qso.id);
        QTRY_VERIFY_WITH_TIMEOUT(!controller.m_lastResult.value("eqsl").isEmpty(), 5000);
        QVERIFY(db.record(qso.id));
        QCOMPARE(db.uploadPendingCount("eqsl"), 1);
        QVERIFY(db.qslStatus(qso.id).first().lastError.contains("credentials"));
        controller.setAutoUpload("eqsl", false);
    }
    void explicitRetryWorksWithFreshSettingsDirectory()
    {
        QTemporaryDir temp; QVERIFY(temp.isValid());
        struct Restore { QString path; ~Restore() { QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,path); } } restore{m_dir.path()};
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,temp.filePath("fresh"));
        QslController controller({});
        for (const QString service : {QStringLiteral("hrdlog"), QStringLiteral("wavelog"), QStringLiteral("crx"), QStringLiteral("lotw")})
            QVERIFY2(controller.prepareExplicitUploadRetry(service), qPrintable(service));
    }
    void explicitRetryArchivesUncertainUploads()
    {
        QSettings settings;
        settings.remove("hrdlogPendingUpload/checkpoint");
        settings.remove("wavelogPendingUpload/checkpoint");
        settings.remove("qsl/explicitRetryHistory");
        QslController::Context ctx; QslController controller(ctx);
        for (const QString service : {QStringLiteral("hrdlog"), QStringLiteral("wavelog")}) {
            const bool wave=service==QLatin1String("wavelog");
            HrdLogUploadJournal journal(settings,wave ? HrdLogUploadJournal::Kind::Wavelog : HrdLogUploadJournal::Kind::HrdLog);
            HrdLogUploadJournal::Entry entry{"nonce-A","log-A","/tmp/test-log","file-A","uuid-A","K1ABC",42,3};
            if (wave) { entry.targetHash="target"; entry.stationId="1"; entry.targetLabel="test"; }
            QVERIFY(journal.begin(entry));
            QLockFile flight(settings.fileName()+(wave ? ".wavelog-flight.lock" : ".hrdlog-flight.lock"));
            QVERIFY(flight.tryLock(0)); QVERIFY(!controller.prepareExplicitUploadRetry(service)); QVERIFY(journal.pending()); flight.unlock();
            QVERIFY(controller.prepareExplicitUploadRetry(service)); settings.sync(); QVERIFY(!journal.pending());
            const auto history=QJsonDocument::fromJson(settings.value("qsl/explicitRetryHistory/"+service).toByteArray()).array();
            QCOMPARE(history.size(),1); QCOMPARE(history.first().toObject().value("nonce").toString(),QString("nonce-A"));
        }
        for (const QString service : {QStringLiteral("crx"), QStringLiteral("lotw")}) {
            const QString key=service==QLatin1String("crx") ? "crxPendingUpload/checkpoint" : "lotwPendingUpload/checkpoint";
            QJsonObject entry{{"nonce","nonce-B"},{"operation","upload"},{"call","K1ABC"}};
            settings.setValue(key,QJsonDocument(entry).toJson(QJsonDocument::Compact)); settings.sync();
            QLockFile flight(settings.fileName()+(service==QLatin1String("crx") ? ".crx-flight.lock" : ".lotw-flight.lock"));
            QVERIFY(flight.tryLock(0)); QVERIFY(!controller.prepareExplicitUploadRetry(service)); QVERIFY(settings.contains(key)); flight.unlock();
            QVERIFY(controller.prepareExplicitUploadRetry(service)); settings.sync(); QVERIFY(!settings.contains(key));
            const auto history=QJsonDocument::fromJson(settings.value("qsl/explicitRetryHistory/"+service).toByteArray()).array();
            QCOMPARE(history.size(),1); QCOMPARE(history.first().toObject().value("nonce").toString(),QString("nonce-B"));
        }
        settings.remove("qsl/explicitRetryHistory");
    }
    void wavelogStationIsClearedWhenServerChanges()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        CredentialStore credentials("unused-test");
        QSettings().setValue(credentials.settingsKey("wavelog","account"),"https://first.invalid");
        QslController::Context ctx; ctx.db=&db; ctx.credentials=&credentials; QslController controller(ctx);
        controller.setWavelogStationId("3"); QCOMPARE(controller.wavelogStationId(),QString("3"));
        credentials.save("wavelog","https://first.invalid",{}); QCOMPARE(controller.wavelogStationId(),QString("3"));
        credentials.save("wavelog","https://second.invalid",{}); QVERIFY(controller.wavelogStationId().isEmpty());
    }
    void wavelogStationBindingSurvivesRestart()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        CredentialStore credentials("unused-test"); QSettings().setValue(credentials.settingsKey("wavelog","account"),"https://first.invalid");
        QslController::Context ctx; ctx.db=&db; ctx.credentials=&credentials;
        { QslController first(ctx); first.setWavelogStationId("3"); }
        { QslController unchanged(ctx); QCOMPARE(unchanged.wavelogStationId(),QString("3")); }
        QSettings().sync(); QProcess child; auto env=QProcessEnvironment::systemEnvironment(); env.insert("DECOLOG_WAVE_SETTING_CHILD_ROOT",m_dir.path());
        child.setProcessEnvironment(env); child.start(QCoreApplication::applicationFilePath(),{"wavelogExternalAccountSettingChild"});
        QVERIFY(child.waitForFinished(5000)); QCOMPARE(child.exitCode(),0);
        QslController changed(ctx); QVERIFY(changed.wavelogStationId().isEmpty());
    }
    void importedWavelogStationWaitsForMatchingServerAB()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const QString original="https://source.example";
        const auto hash=QString::fromLatin1(QCryptographicHash::hash(original.toUtf8(),QCryptographicHash::Sha256).toHex());
        QSettings source(dir.filePath("source.ini"),QSettings::IniFormat);
        source.setValue("qsl/wavelogStationId","3"); source.setValue("qsl/wavelogStationServerHash",hash);
        QVariantMap portable; QString error;
        QVERIFY(settingstransfer::readSettings(settingstransfer::exportSettings(source),&portable,&error));
        for (const bool same : {true,false}) {
            QSettings settings; settings.clear(); settingstransfer::importSettings(settings,portable); settings.sync();
            QVERIFY(settings.value("qsl/wavelogTransferPending").toBool());
            QProcess child; auto env=QProcessEnvironment::systemEnvironment();
            env.insert("DECOLOG_WAVE_SETTING_CHILD_ROOT",m_dir.path());
            env.insert("DECOLOG_WAVE_TRANSFER_ACCOUNT",same ? original : QString("https://other.example"));
            child.setProcessEnvironment(env);
            child.start(QCoreApplication::applicationFilePath(),{"wavelogImportedStationChild"});
            QVERIFY(child.waitForFinished(5000));
            QVERIFY2(child.exitCode()==0,child.readAllStandardOutput().constData());
            settings.sync(); QVERIFY(!settings.contains("qsl/wavelogTransferPending"));
            CredentialStore credentials("unused-synthetic-test"); QslController::Context ctx; ctx.db=&db; ctx.credentials=&credentials;
            QslController controller(ctx);
            QCOMPARE(controller.wavelogStationId(),same ? QString("3") : QString());
        }
    }
    void wavelogImportedStationChild()
    {
        if (qEnvironmentVariableIsEmpty("DECOLOG_WAVE_TRANSFER_ACCOUNT")) QSKIP("Child fixture only");
        LogDatabase db; QVERIFY(db.open(":memory:")); CredentialStore credentials("unused-synthetic-test");
        QslController::Context ctx; ctx.db=&db; ctx.credentials=&credentials;
        { QslController before(ctx); QCOMPARE(before.wavelogStationId(),QString("3")); }
        { QslController after(ctx); QCOMPARE(after.wavelogStationId(),QString("3"));
          credentials.save("wavelog",qEnvironmentVariable("DECOLOG_WAVE_TRANSFER_ACCOUNT"),{}); }
    }
    void protectedWavelogTransferReconcilesStationAB()
    {
        if (!CredentialStore::compiledWithKeychain() || !vault::available()) QSKIP("keychain or OpenSSL unavailable");
        QTemporaryDir dir; LogDatabase db; const auto log=dir.filePath("log.sqlite"); QVERIFY(db.open(log));
        const QString original="https://source.example";
        const auto binding=QString::fromLatin1(QCryptographicHash::hash(original.toUtf8(),QCryptographicHash::Sha256).toHex());
        QSettings source(dir.filePath("source.ini"),QSettings::IniFormat);
        source.setValue("qsl/wavelogStationId","3"); source.setValue("qsl/wavelogStationServerHash",binding);
        const auto settingsFile=settingstransfer::exportSettings(source); QString error;
        for (const bool same : {true,false}) {
            QSettings settings; settings.clear();
            QVERIFY2(settingstransfer::stageImport(settings,settingsFile,log,false,&error),qPrintable(error));
            QVERIFY2(settingstransfer::applyStagedImport(settings,db,log,&error,dir.filePath("resources")),qPrintable(error));
            CredentialStore credentials("unused-synthetic-test");
            credentials.m_presenceBackendForTest=[](const QString&,std::function<void(CredentialStore::Presence)> done){done(CredentialStore::Presence::Absent);};
            int writes=0;
            credentials.m_writeBackendForTest=[&](const QString& service,const QString&,const QString& secret,std::function<void(bool)> done){
                QCOMPARE(service,QString("wavelog")); QCOMPARE(secret,QString("synthetic-secret")); ++writes; done(true);
            };
            QslController::Context ctx; ctx.db=&db; ctx.credentials=&credentials; QslController controller(ctx);
            QCOMPARE(controller.wavelogStationId(),QString("3"));
            QByteArray envelope;
            QVERIFY2(credentialtransfer::seal({{"wavelog",{},same ? original : QString("https://other.example"),"synthetic-secret"}},"synthetic-file-password",&envelope,&error),qPrintable(error));
            QFile file(dir.filePath("credentials.json")); QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write(envelope),qint64(envelope.size())); file.close();
            CredentialTransferJob job(&credentials,&db); job.setImportPreflight([]{return true;}); QSignalSpy finished(&job,&CredentialTransferJob::finished);
            job.importFile(QUrl::fromLocalFile(file.fileName()),"synthetic-file-password");
            QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY2(finished.first().at(0).toBool(),qPrintable(finished.first().at(1).toString()));
            QCOMPARE(writes,1); QVERIFY(credentials.hasSecret("wavelog"));
            QCOMPARE(controller.wavelogStationId(),same ? QString("3") : QString());
            settings.sync(); QVERIFY(!settings.contains("qsl/wavelogTransferPending"));
        }
    }
    void wavelogCheckpointRejectsStationFromDifferentServer()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        CredentialStore credentials("unused-test");
        QSettings().setValue(credentials.settingsKey("wavelog","account"),"https://first.invalid");
        QslController::Context ctx; ctx.db=&db; ctx.credentials=&credentials; QslController controller(ctx);
        controller.setWavelogStationId("3"); controller.m_account="https://first.invalid";
        QVERIFY(controller.beginHrdLogCheckpoint(qso.id,true)); QVERIFY(controller.clearHrdLogCheckpoint());
        QSettings().setValue(credentials.settingsKey("wavelog","account"),"https://second.invalid");
        controller.m_account="https://second.invalid";
        QVERIFY(!controller.beginHrdLogCheckpoint(qso.id,true)); QVERIFY(!controller.wavelogPendingInfo().value("pending").toBool());
        controller.m_batch={qso.id}; controller.m_busyService="wavelog"; controller.m_secret="TESTKEY";
        controller.setAutoUpload("wavelog",true); controller.uploadNextWeb();
        QVERIFY(!controller.busy()); QVERIFY(!controller.autoUpload("wavelog"));
        QVERIFY(controller.m_lastResult.value("wavelog").contains("choose the station"));
        QVERIFY(!controller.wavelogPendingInfo().value("pending").toBool()); QVERIFY(db.qsosToUpload("wavelog",0).contains(qso.id));
    }
    void wavelogServerMismatchPreservesExistingCheckpoint()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        CredentialStore credentials("unused-test"); QSettings().setValue(credentials.settingsKey("wavelog","account"),"https://first.invalid");
        QslController::Context ctx; ctx.db=&db; ctx.credentials=&credentials;
        QString nonce;
        { QslController first(ctx); first.setWavelogStationId("3"); first.m_account="https://first.invalid";
          QVERIFY(first.beginHrdLogCheckpoint(qso.id,true)); nonce=first.wavelogPendingInfo().value("nonce").toString(); QVERIFY(!nonce.isEmpty()); }
        QslController second(ctx); QSettings().setValue(credentials.settingsKey("wavelog","account"),"https://second.invalid");
        second.m_batch={qso.id}; second.m_busyService="wavelog"; second.m_account="https://second.invalid"; second.m_secret="TESTKEY";
        second.uploadNextWeb(); QVERIFY(!second.busy());
        QCOMPARE(second.wavelogPendingInfo().value("nonce").toString(),nonce);
        QVERIFY(!second.m_lastResult.value("wavelog").contains("choose the station"));
        QVERIFY(db.qsosToUpload("wavelog",0).contains(qso.id));
    }
    void wavelogStationListRejectsStaleServer_data()
    {
        QTest::addColumn<int>("changed"); QTest::newRow("unchanged") << 0; QTest::newRow("changed") << 1; QTest::newRow("station-reverted") << 2;
    }
    void wavelogStationListRejectsStaleServer()
    {
        QFETCH(int,changed); QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); QPointer<QTcpSocket> socket;
        connect(&server,&QTcpServer::newConnection,&server,[&] { socket=server.nextPendingConnection(); });
        CredentialStore credentials("unused-test");
        const QString url=QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
        QSettings().setValue(credentials.settingsKey("wavelog","account"),url); QSettings().setValue(credentials.settingsKey("wavelog","stored"),true);
        credentials.m_readBackendForTest=[](const QString&,CredentialStore::ReadCallback cb) { cb("TESTKEY",{}); };
        QslController::Context ctx; ctx.db=&db; ctx.credentials=&credentials; QslController controller(ctx);
        controller.fetchWavelogStations(); QTRY_VERIFY_WITH_TIMEOUT(socket,5000);
        QTRY_VERIFY_WITH_TIMEOUT(socket->bytesAvailable()>0,5000); socket->readAll();
        if (changed==1) QSettings().setValue(credentials.settingsKey("wavelog","account"),"https://other.invalid");
        if (changed==2) { QSettings().sync(); QProcess child; auto env=QProcessEnvironment::systemEnvironment(); env.insert("DECOLOG_WAVE_SETTING_CHILD_ROOT",m_dir.path());
            child.setProcessEnvironment(env); child.start(QCoreApplication::applicationFilePath(),{"wavelogExternalStationRevertedChild"});
            QVERIFY(child.waitForFinished(5000)); QCOMPARE(child.exitCode(),0); }
        const QByteArray body=R"([{"station_id":"3","station_profile_name":"Casa","station_callsign":"K1ABC","station_active":"1"}])";
        socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body); socket->disconnectFromHost();
        QTRY_VERIFY_WITH_TIMEOUT(!controller.m_wavelogStatus.contains("asking"),5000);
        QCOMPARE(controller.wavelogStations().size(),changed ? 0 : 1);
        QCOMPARE(controller.wavelogStationId(),changed ? QString() : QString("3"));
    }
    void hrdLogCheckpointKeepsFirstRequestUntilMatchingClear()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("settings.ini");
        QSettings a(path,QSettings::IniFormat), b(path,QSettings::IniFormat);
        HrdLogUploadJournal first(a), second(b);
        HrdLogUploadJournal::Entry entry{"nonce-A","log-A","/tmp/test-log","file-A","uuid-A","K1ABC",42,3};
        QVERIFY(first.begin(entry)); b.sync(); QVERIFY(second.pending()); QCOMPARE(second.info().value("qsoId").toString(),QString("42"));
        entry.nonce="nonce-B"; entry.qsoId=43; QVERIFY(!second.begin(entry)); QVERIFY(!second.clear("nonce-B"));
        a.sync(); QCOMPARE(first.info().value("nonce").toString(),QString("nonce-A"));
        QVERIFY(second.clear("nonce-A")); a.sync(); QVERIFY(!first.pending()); QVERIFY(first.begin(entry));
        QCOMPARE(first.info().value("nonce").toString(),QString("nonce-B"));
    }
    void uploadJournalsKeepServiceCheckpointsIndependent()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("settings.ini");
        QSettings settings(path,QSettings::IniFormat); HrdLogUploadJournal hrd(settings),wave(settings,HrdLogUploadJournal::Kind::Wavelog);
        HrdLogUploadJournal::Entry first{"hrd-nonce","log-A","/tmp/test-log","file-A","uuid-A","K1ABC",42,3};
        HrdLogUploadJournal::Entry second{"wave-nonce","log-A","/tmp/test-log","file-A","uuid-B","K1XYZ",43,2};
        second.targetHash="target-hash"; second.stationId="1"; second.targetLabel="example.test";
        QVERIFY(hrd.begin(first)); QVERIFY(!wave.pending());
        QLockFile lock(path+QStringLiteral(".wavelog-submit.lock")); QVERIFY(lock.tryLock(0)); QVERIFY(!wave.begin(second)); lock.unlock();
        QVERIFY(wave.begin(second)); QVERIFY(hrd.pending()); QVERIFY(!wave.clear("hrd-nonce"));
        QVERIFY(wave.clear("wave-nonce")); QVERIFY(hrd.pending()); QVERIFY(hrd.clear("hrd-nonce"));
    }
    void hrdLogCheckpointPersistsAndHonoursSubmitLock()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("settings.ini");
        HrdLogUploadJournal::Entry entry{"nonce-A","log-A","/tmp/test-log","file-A","uuid-A","K1ABC",42,3};
        {
            QSettings settings(path,QSettings::IniFormat); HrdLogUploadJournal journal(settings);
            QLockFile lock(path+QStringLiteral(".hrdlog-submit.lock")); QVERIFY(lock.tryLock(0));
            QVERIFY(!journal.begin(entry)); QVERIFY(!journal.pending());
            lock.unlock(); QVERIFY(journal.begin(entry));
        }
        {
            QSettings settings(path,QSettings::IniFormat); HrdLogUploadJournal journal(settings);
            QVERIFY(journal.pending()); QCOMPARE(journal.info().value("nonce").toString(),QString("nonce-A"));
            QLockFile lock(path+QStringLiteral(".hrdlog-submit.lock")); QVERIFY(lock.tryLock(0));
            QVERIFY(!journal.clear("nonce-A")); QVERIFY(journal.pending());
            lock.unlock(); QVERIFY(journal.clear("nonce-A"));
        }
        QSettings settings(path,QSettings::IniFormat); HrdLogUploadJournal journal(settings); QVERIFY(!journal.pending());
    }
    void hrdLogRecoveryRequiresOriginalLogAndMatchingNonce()
    {
        LogDatabase original, other;
        QVERIFY(original.open(m_dir.filePath("hrd-original.sqlite")));
        QVERIFY(other.open(m_dir.filePath("hrd-other.sqlite")));
        QSettings settings; HrdLogUploadJournal journal(settings);
        HrdLogUploadJournal::Entry entry{"review-A",original.identity(),original.path(),
            QString::fromLatin1(original.openFileIdentity().toBase64()),"uuid-A","K1ABC",42,3};
        QVERIFY(journal.begin(entry));
        QslController wrong({&other}); QVERIFY(wrong.hrdLogPendingInfo().value("pending").toBool());
        QVERIFY(!wrong.acknowledgeHrdLogPending("review-A"));
        QslController right({&original}); QVERIFY(!right.acknowledgeHrdLogPending("incorrect"));
        QVERIFY(right.hrdLogPendingInfo().value("pending").toBool());
        QVERIFY(right.acknowledgeHrdLogPending("review-A")); QVERIFY(!right.hrdLogPendingInfo().value("pending").toBool());
    }
    void hrdLogRefusedConnectionKeepsAutomaticUploadEnabled()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); const quint16 port=server.serverPort(); server.close();
        QslController controller({&db}); controller.m_web.setHrdLogEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1/").arg(port)));
        controller.m_batch={qso.id}; controller.m_busyService="hrdlog"; controller.m_account="TESTCALL"; controller.m_secret="TESTCODE";
        controller.setAutoUpload("hrdlog",true); controller.uploadNextWeb(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
        QVERIFY(controller.autoUpload("hrdlog")); QCOMPARE(db.qslStatus(qso.id).first().sent,QString("N"));
    }
    void hrdLogPendingCheckpointBlocksNextRequest()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        { QslController previous({&db}); QVERIFY(previous.beginHrdLogCheckpoint(qso.id)); }
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0));
        QslController next({&db}); next.m_web.setHrdLogEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort())));
        QVERIFY(next.hrdLogPendingInfo().value("pending").toBool());
        next.setAutoUpload("hrdlog",true); QVERIFY(next.autoUpload("hrdlog"));
        QVERIFY(!next.hrdLogPendingInfo().value("pending").toBool());
        QVERIFY(db.qsosToUpload("hrdlog",0).contains(qso.id));
        QVERIFY(!server.hasPendingConnections());
    }
    void wavelogUncertainResponsePausesAutomaticUpload_data()
    {
        QTest::addColumn<bool>("uncertain"); QTest::addColumn<bool>("rejected");
        QTest::newRow("valid") << false << false; QTest::newRow("contradictory-http") << true << false; QTest::newRow("rejected-qso") << false << true;
    }
    void wavelogUncertainResponsePausesAutomaticUpload()
    {
        QFETCH(bool,uncertain); QFETCH(bool,rejected); QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int requests=0;
        connect(&server,&QTcpServer::newConnection,&server,[&] { auto *socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&,socket] { socket->readAll(); ++requests;
                const QByteArray body=rejected ? "{\"status\":\"created\",\"adif_errors\":1,\"messages\":[\"Missing mode\"]}" : "{\"status\":\"created\",\"adif_count\":1,\"adif_errors\":0}";
                socket->write(QByteArray("HTTP/1.1 ")+(uncertain ? "500 Error" : "201 Created")+"\r\nConnection: close\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body); socket->disconnectFromHost(); }); });
        QslController controller({&db}); controller.m_batch={qso.id}; controller.m_busyService="wavelog";
        controller.m_account=QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()); controller.m_secret="TESTKEY"; controller.m_wavelogStationId="1";
        controller.setAutoUpload("wavelog",true); controller.uploadNextWeb(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
        QCOMPARE(requests,1); QCOMPARE(controller.autoUpload("wavelog"),!uncertain);
        QCOMPARE(db.qsosToUpload("wavelog",0).contains(qso.id),uncertain || rejected);
        if (rejected) QVERIFY(db.qslStatus(qso.id).first().lastError.contains("Missing mode"));
    }
    void wavelogLostResponsePausesAutomaticUpload()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int requests=0;
        connect(&server,&QTcpServer::newConnection,&server,[&] { auto *socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&,socket] { socket->readAll(); ++requests; socket->disconnectFromHost(); }); });
        QslController controller({&db}); controller.m_batch={qso.id}; controller.m_busyService="wavelog";
        controller.m_account=QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()); controller.m_secret="TESTKEY"; controller.m_wavelogStationId="1";
        controller.setAutoUpload("wavelog",true); controller.uploadNextWeb(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
        QCOMPARE(requests,1); QVERIFY(!controller.autoUpload("wavelog")); QVERIFY(db.qsosToUpload("wavelog",0).contains(qso.id));
        const auto info=controller.wavelogPendingInfo(); QVERIFY(info.value("pending").toBool());
        QCOMPARE(info.value("stationId").toString(),QString("1")); QVERIFY(info.value("targetLabel").toString().startsWith("127.0.0.1:"));
        const QString nonce=info.value("nonce").toString(); QVERIFY(!nonce.isEmpty());
        LogDatabase other; QVERIFY(other.open(dir.filePath("other.sqlite"))); QslController wrong({&other});
        QVERIFY(!wrong.acknowledgeWavelogPending(nonce));
        QslController reopened({&db}); QVERIFY(reopened.wavelogPendingInfo().value("pending").toBool());
        QVERIFY(!reopened.acknowledgeWavelogPending("wrong"));
        reopened.setAutoUpload("wavelog",true); QVERIFY(reopened.autoUpload("wavelog"));
        QVERIFY(!reopened.wavelogPendingInfo().value("pending").toBool()); QCOMPARE(requests,1);
        QVERIFY(db.qsosToUpload("wavelog",0).contains(qso.id));
    }
    void wavelogStationChangeDuringUploadRequiresReview_data()
    {
        QTest::addColumn<int>("scenario"); QTest::newRow("station") << 0; QTest::newRow("station-reverted") << 1; QTest::newRow("server") << 2; QTest::newRow("account") << 3; QTest::newRow("external-account") << 4; QTest::newRow("external-reverted") << 5; QTest::newRow("external-station") << 6; QTest::newRow("external-station-reverted") << 7;
    }
    void wavelogCheckpointWaitsForCredentialWrite()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        CredentialStore credentials("unused-test"); QslController::Context ctx; ctx.db=&db; ctx.credentials=&credentials;
        QSettings().setValue(credentials.settingsKey("wavelog","account"),"http://127.0.0.1");
        QslController controller(ctx); controller.m_account="http://127.0.0.1"; controller.setWavelogStationId("1");
        const QString lockPath=CredentialStore::wavelogWriteLockPath(); QVERIFY(QDir().mkpath(QFileInfo(lockPath).absolutePath()));
        QLockFile writer(lockPath); QVERIFY(writer.tryLock(0));
        QSignalSpy credentialResult(&credentials,&CredentialStore::finished);
        credentials.save("wavelog","another-account",{});
        QCOMPARE(credentialResult.size(),1); QVERIFY(!credentialResult.first().at(1).toBool());
        QVERIFY(!controller.beginHrdLogCheckpoint(qso.id,true)); QVERIFY(!controller.wavelogPendingInfo().value("pending").toBool());
        writer.unlock(); QVERIFY(controller.beginHrdLogCheckpoint(qso.id,true)); QVERIFY(controller.wavelogPendingInfo().value("pending").toBool());
        QVERIFY(controller.clearHrdLogCheckpoint());
    }
    void wavelogInterruptedCredentialReplacementNeedsResave()
    {
        CredentialStore initial("unused-test"); QSettings().setValue(initial.settingsKey("wavelog","stored"),true);
        QVERIFY(initial.hasSecret("wavelog"));
        { CredentialStore writer("unused-test");
          writer.m_writeBackendForTest=[](const QString&,const QString&,const QString&,std::function<void(bool)>) {};
          writer.save("wavelog","server","TESTKEY"); QVERIFY(!writer.hasSecret("wavelog")); }
        CredentialStore reopened("unused-test"); QVERIFY(!reopened.hasSecret("wavelog"));
        bool needsRecovery=false;
        for (const auto& item:reopened.services()) if (item.toMap().value("id")=="wavelog") needsRecovery=item.toMap().value("recoveryRequired").toBool();
        QVERIFY(needsRecovery);
        QString error; reopened.readSecret("wavelog",[&](const QString&,const QString& e) { error=e; }); QVERIFY(!error.isEmpty());
        reopened.m_writeBackendForTest=[](const QString&,const QString&,const QString&,std::function<void(bool)> done) { done(true); };
        bool saved=false; reopened.saveWithCallback("wavelog","server","TESTKEY",[&](bool ok) { saved=ok; });
        QVERIFY(saved); QVERIFY(reopened.hasSecret("wavelog"));
        for (const auto& item:reopened.services()) if (item.toMap().value("id")=="wavelog") QVERIFY(!item.toMap().value("recoveryRequired").toBool());
    }
    void wavelogCredentialWriterChild()
    {
        if (qEnvironmentVariableIsEmpty("DECOLOG_WAVE_SETTING_CHILD_ROOT")) QSKIP("Child fixture only");
        CredentialStore writer("unused-test");
        writer.m_writeBackendForTest=[](const QString&,const QString&,const QString&,std::function<void(bool)>) {};
        writer.save("wavelog","server","TESTKEY"); QVERIFY(!writer.hasSecret("wavelog"));
        qInfo("WAVE_WRITER_PENDING"); fflush(stderr);
        QEventLoop loop; QTimer::singleShot(30000,&loop,&QEventLoop::quit); loop.exec();
    }
    void wavelogKilledCredentialWriterLeavesRecoveryMarker()
    {
        CredentialStore initial("unused-test"); QSettings().setValue(initial.settingsKey("wavelog","stored"),true); QSettings().sync();
        QProcess child; auto env=QProcessEnvironment::systemEnvironment(); env.insert("DECOLOG_WAVE_SETTING_CHILD_ROOT",m_dir.path());
        child.setProcessEnvironment(env); child.setProcessChannelMode(QProcess::MergedChannels);
        child.start(QCoreApplication::applicationFilePath(),{"wavelogCredentialWriterChild"}); QVERIFY(child.waitForStarted(5000));
        QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("WAVE_WRITER_PENDING") && timer.elapsed()<5000) { child.waitForReadyRead(200); output+=child.readAll(); }
        QVERIFY2(output.contains("WAVE_WRITER_PENDING"),output.constData()); child.kill(); QVERIFY(child.waitForFinished(5000));
        CredentialStore reopened("unused-test"); QVERIFY(!reopened.hasSecret("wavelog"));
        reopened.m_writeBackendForTest=[](const QString&,const QString&,const QString&,std::function<void(bool)> done) { done(true); };
        bool saved=false; reopened.saveWithCallback("wavelog","server","TESTKEY",[&](bool ok) { saved=ok; });
        QVERIFY(saved); QVERIFY(reopened.hasSecret("wavelog"));
    }
    void wavelogCredentialChangeDuringSecretReadDoesNotSend_data()
    {
        QTest::addColumn<bool>("changed"); QTest::newRow("unchanged") << false; QTest::newRow("changed-and-restored") << true;
    }
    void wavelogCredentialChangeDuringSecretReadDoesNotSend()
    {
        QFETCH(bool,changed);
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0));
        int requests=0; connect(&server,&QTcpServer::newConnection,&server,[&] { auto *socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&,socket] { socket->readAll(); ++requests;
                const QByteArray body="{\"status\":\"created\",\"adif_count\":1,\"adif_errors\":0}";
                socket->write("HTTP/1.1 201 Created\r\nConnection: close\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body); socket->disconnectFromHost(); }); });
        CredentialStore credentials("unused-test"); const QString target=QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
        QSettings().setValue(credentials.settingsKey("wavelog","account"),target); QSettings().setValue(credentials.settingsKey("wavelog","stored"),true);
        CredentialStore::ReadCallback complete;
        credentials.m_readBackendForTest=[&](const QString&,CredentialStore::ReadCallback cb) { complete=std::move(cb); };
        QslController::Context ctx; ctx.db=&db; ctx.credentials=&credentials; QslController controller(ctx);
        controller.setWavelogStationId("1"); controller.uploadQso(qso.id,"wavelog"); QVERIFY(bool(complete));
        if (changed) { QSettings().sync(); QProcess child; auto env=QProcessEnvironment::systemEnvironment(); env.insert("DECOLOG_WAVE_SETTING_CHILD_ROOT",m_dir.path());
            child.setProcessEnvironment(env); child.start(QCoreApplication::applicationFilePath(),{"wavelogExternalAccountRevertedChild"});
            QVERIFY(child.waitForFinished(5000)); QCOMPARE(child.exitCode(),0); }
        complete("TESTKEY",{}); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
        QCOMPARE(requests,changed ? 0 : 1); QCOMPARE(db.qsosToUpload("wavelog",0).contains(qso.id),changed);
    }
    void wavelogStationChangeDuringUploadRequiresReview()
    {
        QFETCH(int,scenario);
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); QPointer<QTcpSocket> socket; int requests=0;
        connect(&server,&QTcpServer::newConnection,&server,[&] { socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&] { socket->readAll(); ++requests; }); });
        CredentialStore credentials("unused-test"); QslController::Context ctx; ctx.db=&db; ctx.credentials=&credentials;
        QSettings().setValue(credentials.settingsKey("wavelog","account"),QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
        QslController controller(ctx); controller.m_batch={qso.id}; controller.m_busyService="wavelog";
        controller.m_account=QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()); controller.m_secret="TESTKEY"; controller.setWavelogStationId("1");
        controller.setAutoUpload("wavelog",true); controller.uploadNextWeb(); QTRY_VERIFY_WITH_TIMEOUT(requests==1,5000);
        if (scenario==0 || scenario==1) controller.setWavelogStationId("2");
        if (scenario==1) controller.setWavelogStationId("1");
        if (scenario==2) controller.m_account="http://other.example.test";
        if (scenario==3) QSettings().setValue(credentials.settingsKey("wavelog","account"),"other-account");
        if (scenario==6) QSettings().setValue("qsl/wavelogStationId","2");
        if (scenario==4 || scenario==5 || scenario==7) {
            QSettings().sync(); QProcess child; auto env=QProcessEnvironment::systemEnvironment();
            env.insert("DECOLOG_WAVE_SETTING_CHILD_ROOT",m_dir.path()); child.setProcessEnvironment(env);
            child.start(QCoreApplication::applicationFilePath(),{scenario==4 ? "wavelogExternalAccountSettingChild" : scenario==5 ? "wavelogExternalAccountRevertedChild" : "wavelogExternalStationRevertedChild"});
            QVERIFY(child.waitForFinished(5000)); QCOMPARE(child.exitCode(),0);
        }
        const QByteArray body="{\"status\":\"created\",\"adif_count\":1,\"adif_errors\":0}";
        socket->write("HTTP/1.1 201 Created\r\nConnection: close\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body); socket->disconnectFromHost();
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
        QVERIFY(controller.wavelogPendingInfo().value("pending").toBool()); QVERIFY(!controller.autoUpload("wavelog"));
        QVERIFY(db.qsosToUpload("wavelog",0).contains(qso.id)); QCOMPARE(controller.wavelogPendingInfo().value("stationId").toString(),QString("1"));
    }
    void wavelogRefusedConnectionKeepsAutomaticUploadEnabled()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); const auto port=server.serverPort(); server.close();
        QslController controller({&db}); controller.m_batch={qso.id}; controller.m_busyService="wavelog";
        controller.m_account=QStringLiteral("http://127.0.0.1:%1").arg(port); controller.m_secret="TESTKEY"; controller.m_wavelogStationId="1";
        controller.setAutoUpload("wavelog",true); controller.uploadNextWeb(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
        QVERIFY(controller.autoUpload("wavelog")); QVERIFY(db.qsosToUpload("wavelog",0).contains(qso.id));
    }
    void hrdLogBatchStopsOnUncertainResponse_data()
    {
        QTest::addColumn<bool>("uncertain");
        QTest::newRow("successful first QSO") << false;
        QTest::newRow("uncertain first QSO") << true;
    }
    void hrdLogReportedContactAndControl_data()
    {
        QTest::addColumn<QString>("call");
        QTest::addColumn<int>("responseKind");
        for (const QString &call : {QStringLiteral("SV1CQN"), QStringLiteral("K1ABC")}) {
            for (int kind=0; kind<3; ++kind) {
                const QByteArray label=(call+QStringLiteral(" response ")+QString::number(kind)).toUtf8();
                QTest::newRow(label.constData()) << call << kind;
            }
        }
    }
    void hrdLogReportedContactAndControl()
    {
        QFETCH(QString,call); QFETCH(int,responseKind);
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto first=db.insertQso({{"CALL",call},{"QSO_DATE","20261205"},{"TIME_ON","1541"},{"BAND","15m"},{"MODE","FT8"},{"RST_SENT","+01"},{"RST_RCVD","+01"},{"GRIDSQUARE","KN08"}},"fixture");
        const auto second=db.insertQso({{"CALL","K1BBB"},{"QSO_DATE","20261205"},{"TIME_ON","1542"},{"BAND","15m"},{"MODE","FT8"}},"fixture");
        QVERIFY(first.id>0); QVERIFY(second.id>0);
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int requests=0; QByteArray firstRequest;
        connect(&server,&QTcpServer::newConnection,&server,[&] { auto *socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&,socket] {
                QByteArray request=socket->property("request").toByteArray()+socket->readAll();
                socket->setProperty("request",request);
                const int headerEnd=request.indexOf("\r\n\r\n"); if (headerEnd<0) return;
                static const QRegularExpression length(QStringLiteral("(?:^|\\r\\n)Content-Length:\\s*(\\d+)"),QRegularExpression::CaseInsensitiveOption);
                const auto match=length.match(QString::fromLatin1(request.left(headerEnd))); if (!match.hasMatch()) return;
                if (request.size()-headerEnd-4<match.captured(1).toInt()) return;
                ++requests;
                if (requests==1) firstRequest=request;
                const QByteArray body=(requests==1 && responseKind==1) ? "<RobotRequest><error>invalid contact</error></RobotRequest>" : (requests==1 && responseKind==2) ? "<RobotRequest><insert>0</insert></RobotRequest>" : "<RobotRequest><insert>1</insert></RobotRequest>";
                socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body); socket->disconnectFromHost(); }); });
        QslController controller({&db}); controller.m_web.setHrdLogEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort())));
        controller.m_batch={first.id,second.id}; controller.m_busyService="hrdlog"; controller.m_account="TESTCALL"; controller.m_secret="TESTCODE";
        controller.setAutoUpload("hrdlog",true); controller.uploadNextWeb(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
        QCOMPARE(requests,responseKind==2 ? 1 : 2);
        const auto form=firstRequest.mid(firstRequest.indexOf("\r\n\r\n")+4).split('&'); QByteArray encodedAdif;
        for (const auto &part : form) if (part.startsWith("ADIFData=")) encodedAdif=part.mid(9);
        QVERIFY(!encodedAdif.isEmpty()); QCOMPARE(encodedAdif.count("%2B01"),2);
        const auto parsed=adif::parse(QUrl::fromPercentEncoding(encodedAdif).toUtf8()); QCOMPARE(parsed.records.size(),1);
        const auto &record=parsed.records.first();
        QCOMPARE(record.value("CALL"),call); QCOMPARE(record.value("QSO_DATE"),QString("20261205")); QCOMPARE(record.value("TIME_ON"),QString("154100"));
        QCOMPARE(record.value("BAND"),QString("15m")); QCOMPARE(record.value("MODE"),QString("FT8")); QCOMPARE(record.value("GRIDSQUARE"),QString("KN08"));
        QCOMPARE(record.value("RST_SENT"),QString("+01")); QCOMPARE(record.value("RST_RCVD"),QString("+01"));
        QVERIFY(controller.autoUpload("hrdlog")); QVERIFY(!controller.hrdLogPendingInfo().value("pending").toBool());
        QCOMPARE(db.qsosToUpload("hrdlog",0).contains(first.id),responseKind!=0);
        QCOMPARE(db.qsosToUpload("hrdlog",0).contains(second.id),responseKind==2);
    }
    void hrdLogCancelWaitsForCurrentRequest_data()
    {
        QTest::addColumn<bool>("uncertain");
        QTest::newRow("confirmed response") << false;
        QTest::newRow("lost response") << true;
    }
    void hrdLogCancelWaitsForCurrentRequest()
    {
        QFETCH(bool,uncertain); QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto first=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture");
        const auto second=db.insertQso({{"CALL","K1BBB"},{"QSO_DATE","20240228"},{"TIME_ON","1201"},{"BAND","20m"},{"MODE","CW"}},"fixture");
        QVERIFY(first.id>0); QVERIFY(second.id>0); QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0));
        int requests=0; QPointer<QTcpSocket> socket;
        connect(&server,&QTcpServer::newConnection,&server,[&] { socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&] { socket->readAll(); ++requests; }); });
        QslController controller({&db}); controller.m_web.setHrdLogEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort())));
        controller.m_batch={first.id,second.id}; controller.m_busyService="hrdlog"; controller.m_account="TESTCALL"; controller.m_secret="TESTCODE";
        controller.setAutoUpload("hrdlog",true); controller.uploadNextWeb(); QTRY_VERIFY_WITH_TIMEOUT(requests==1,5000);
        controller.cancel(); QVERIFY(controller.busy()); QVERIFY(!controller.autoUpload("hrdlog"));
        if (!uncertain) { const QByteArray body="<RobotRequest><insert>1</insert></RobotRequest>";
            socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body); }
        socket->disconnectFromHost(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000); QTest::qWait(100); QCOMPARE(requests,1);
        QCOMPARE(controller.hrdLogPendingInfo().value("pending").toBool(),uncertain);
        QCOMPARE(db.qsosToUpload("hrdlog",0).size(),uncertain ? 2 : 1);
        QVERIFY(db.qsosToUpload("hrdlog",0).contains(second.id));
    }
    void hrdLogBatchStopsOnUncertainResponse()
    {
        QFETCH(bool,uncertain); QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto first=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture");
        const auto second=db.insertQso({{"CALL","K1BBB"},{"QSO_DATE","20240228"},{"TIME_ON","1201"},{"BAND","20m"},{"MODE","CW"}},"fixture");
        QVERIFY(first.id>0); QVERIFY(second.id>0);
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int requests=0;
        connect(&server,&QTcpServer::newConnection,&server,[&] { auto *socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&,socket] { socket->readAll(); ++requests;
                if (uncertain) { socket->disconnectFromHost(); return; }
                const QByteArray body="<RobotRequest><insert>1</insert></RobotRequest>";
                socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body); socket->disconnectFromHost(); }); });
        QslController controller({&db}); controller.m_web.setHrdLogEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort())));
        controller.m_batch={first.id,second.id}; controller.m_busyService="hrdlog"; controller.m_account="TESTCALL"; controller.m_secret="TESTCODE";
        controller.setAutoUpload("hrdlog",true); controller.uploadNextWeb(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
        QCOMPARE(requests,uncertain ? 1 : 2);
        QCOMPARE(controller.hrdLogPendingInfo().value("pending").toBool(),uncertain);
        QCOMPARE(db.qsosToUpload("hrdlog",0).size(),uncertain ? 2 : 0);
        QCOMPARE(controller.autoUpload("hrdlog"),!uncertain);
    }
    void hrdLogRedirectRequiresRemoteReview_data()
    {
        QTest::addColumn<bool>("redirect"); QTest::newRow("redirect") << true; QTest::newRow("excess-insert-count") << false;
    }
    void hrdLogRedirectRequiresRemoteReview()
    {
        QFETCH(bool,redirect);
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QTcpServer target; QVERIFY(target.listen(QHostAddress::LocalHost,0)); QSignalSpy redirected(&target,&QTcpServer::newConnection);
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int requests=0;
        connect(&server,&QTcpServer::newConnection,&server,[&] { auto *socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&,socket] { socket->readAll(); ++requests;
                const QByteArray body=redirect ? "<RobotRequest><insert>1</insert></RobotRequest>" : "<RobotRequest><insert>2</insert></RobotRequest>";
                const QByteArray location=redirect ? QByteArray("Location: http://127.0.0.1:")+QByteArray::number(target.serverPort())+"/other\r\n" : QByteArray();
                socket->write(QByteArray("HTTP/1.1 ")+(redirect ? "302 Found" : "200 OK")+"\r\n"+location+"Connection: close\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body); socket->disconnectFromHost(); }); });
        QslController controller({&db}); controller.m_web.setHrdLogEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort())));
        controller.m_batch={qso.id}; controller.m_busyService="hrdlog"; controller.m_account="TESTCALL"; controller.m_secret="TESTCODE";
        controller.setAutoUpload("hrdlog",true); controller.uploadNextWeb(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
        QCOMPARE(requests,1); QVERIFY(controller.hrdLogPendingInfo().value("pending").toBool()); QVERIFY(!controller.autoUpload("hrdlog"));
        QVERIFY(db.qsosToUpload("hrdlog",0).contains(qso.id)); QTest::qWait(100); QCOMPARE(redirected.size(),0);
    }
    void hrdLogResponseHonoursConcurrentChanges_data()
    {
        QTest::addColumn<int>("editKind");
        QTest::newRow("unchanged") << 0;
        QTest::newRow("QSO edited") << 1;
        QTest::newRow("QSL status edited") << 2;
        QTest::newRow("QSO edited by another process") << 3;
    }
    void hrdLogResponseRequiresOriginalOpenLog_data()
    {
        QTest::addColumn<int>("change");
        QTest::newRow("original log remains open") << 0;
        QTest::newRow("different log opened") << 1;
        QTest::newRow("file replaced at same path") << 2;
    }
    void hrdLogResponseRequiresOriginalOpenLog()
    {
        QFETCH(int,change); QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db;
        const QString original=dir.filePath("original.sqlite"), other=dir.filePath("other.sqlite"); QVERIFY(db.open(original));
        const auto first=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(first.id>0);
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int requests=0; QPointer<QTcpSocket> socket;
        connect(&server,&QTcpServer::newConnection,&server,[&] { socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&] { socket->readAll(); ++requests; }); });
        QslController controller({&db}); controller.m_web.setHrdLogEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort())));
        controller.m_batch={first.id}; controller.m_busyService="hrdlog"; controller.m_account="TESTCALL"; controller.m_secret="TESTCODE";
        controller.setAutoUpload("hrdlog",true); controller.uploadNextWeb(); QTRY_VERIFY_WITH_TIMEOUT(requests==1,5000);
        if (change==1) {
            db.close(); QVERIFY(db.open(other));
            const auto otherQso=db.insertQso({{"CALL","K1BBB"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QCOMPARE(otherQso.id,first.id);
        }
        if (change==2) { QVERIFY(QFile::rename(original,dir.filePath("saved.sqlite"))); QVERIFY(QFile::copy(dir.filePath("saved.sqlite"),original)); }
        const QByteArray body="<RobotRequest><insert>1</insert></RobotRequest>";
        socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body); socket->disconnectFromHost();
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
        QCOMPARE(controller.hrdLogPendingInfo().value("pending").toBool(),change!=0);
        if (change!=2) QCOMPARE(db.qsosToUpload("hrdlog",0).contains(first.id),change!=0);
        if (change==1) {
            QVERIFY(!controller.acknowledgeHrdLogPending(controller.hrdLogPendingInfo().value("nonce").toString()));
            db.close(); QVERIFY(db.open(original)); QVERIFY(db.qsosToUpload("hrdlog",0).contains(first.id));
            QVERIFY(controller.acknowledgeHrdLogPending(controller.hrdLogPendingInfo().value("nonce").toString()));
        }
        if (change==2) {
            QVERIFY(!controller.acknowledgeHrdLogPending(controller.hrdLogPendingInfo().value("nonce").toString()));
            db.close(); QVERIFY(QFile::remove(original)); QVERIFY(QFile::rename(dir.filePath("saved.sqlite"),original));
            QVERIFY(db.open(original)); QVERIFY(db.qsosToUpload("hrdlog",0).contains(first.id));
            QVERIFY(controller.acknowledgeHrdLogPending(controller.hrdLogPendingInfo().value("nonce").toString()));
        }
    }
    void hrdLogResponseHonoursConcurrentChanges()
    {
        QFETCH(int,editKind); QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int requests=0; QPointer<QTcpSocket> socket;
        connect(&server,&QTcpServer::newConnection,&server,[&] { socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&] { socket->readAll(); ++requests; }); });
        QslController controller({&db}); controller.m_web.setHrdLogEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort())));
        controller.m_batch={qso.id}; controller.m_busyService="hrdlog"; controller.m_account="TESTCALL"; controller.m_secret="TESTCODE";
        controller.setAutoUpload("hrdlog",true); controller.uploadNextWeb(); QTRY_VERIFY_WITH_TIMEOUT(requests==1,5000);
        if (editKind==1) { auto changed=db.record(qso.id); QVERIFY(changed); changed->set("COMMENT","edited during upload");
            QVERIFY(db.updateQso(qso.id,*changed).status==InsertResult::Status::Inserted); }
        if (editKind==2) { QslState state; state.service="hrdlog"; state.sent="N"; state.remoteId="changed"; QVERIFY(db.setQslState(qso.id,state)); }
        if (editKind==3) {
            QProcess child; auto env=QProcessEnvironment::systemEnvironment(); env.insert("DECOLOG_CRX_EDIT_PATH",dir.filePath("log.sqlite"));
            child.setProcessEnvironment(env); child.setProcessChannelMode(QProcess::MergedChannels);
            child.start(QCoreApplication::applicationFilePath(),{"crxExternalEditChild"}); QVERIFY(child.waitForStarted(5000));
            QVERIFY(child.waitForFinished(5000)); const auto output=child.readAll(); QVERIFY2(child.exitCode()==0,output.constData());
        }
        const QByteArray body="<RobotRequest><insert>1</insert></RobotRequest>";
        socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body); socket->disconnectFromHost();
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
        QCOMPARE(controller.hrdLogPendingInfo().value("pending").toBool(),editKind!=0);
        QCOMPARE(db.qsosToUpload("hrdlog",0).contains(qso.id),editKind!=0);
        QCOMPARE(controller.autoUpload("hrdlog"),editKind==0);
        if (editKind==1 || editKind==3) QCOMPARE(db.record(qso.id)->value("COMMENT"),QString("edited during upload"));
        if (editKind==2) QCOMPARE(db.qslStatus(qso.id).first().remoteId,QString("changed"));
    }
    void hrdLogInterruptedProcessChild()
    {
        const QString root=qEnvironmentVariable("DECOLOG_HRD_CHILD_ROOT"); if (root.isEmpty()) QSKIP("Child fixture only");
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,root); QSettings().clear();
        LogDatabase db; QVERIFY(db.open(QDir(root).filePath("log.sqlite")));
        const auto id=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id; QVERIFY(id>0);
        QslController controller({&db}); controller.m_web.setHrdLogEndpoint(QUrl(qEnvironmentVariable("DECOLOG_HRD_CHILD_ENDPOINT")));
        controller.m_batch={id}; controller.m_busyService="hrdlog"; controller.m_account="TESTCALL"; controller.m_secret="TESTCODE";
        controller.setAutoUpload("hrdlog",true); controller.uploadNextWeb();
        for (;;) QTest::qWait(1000);
    }
    void hrdLogCheckpointSurvivesAbruptProcessExit()
    {
        QTemporaryDir temp; QVERIFY(temp.isValid()); QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0));
        int requests=0; QPointer<QTcpSocket> socket;
        connect(&server,&QTcpServer::newConnection,&server,[&] { socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&] { socket->readAll(); ++requests; }); });
        QProcess child; auto env=QProcessEnvironment::systemEnvironment(); env.insert("DECOLOG_HRD_CHILD_ROOT",temp.path());
        env.insert("DECOLOG_HRD_CHILD_ENDPOINT",QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        child.setProcessEnvironment(env); child.setProcessChannelMode(QProcess::MergedChannels);
        child.start(QCoreApplication::applicationFilePath(),{"hrdLogInterruptedProcessChild"}); QVERIFY(child.waitForStarted(5000));
        QTRY_VERIFY_WITH_TIMEOUT(requests>0 || child.state()==QProcess::NotRunning,10000);
        if (requests==0) { const auto output=child.readAll(); if (child.state()!=QProcess::NotRunning) { child.kill(); child.waitForFinished(5000); } QFAIL(output.constData()); }
        struct RestoreSettingsPath { QString path; ~RestoreSettingsPath() { QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,path); } } restore{m_dir.path()};
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,temp.path()); LogDatabase db; QVERIFY(db.open(temp.filePath("log.sqlite")));
        { QslController concurrent({&db}); const auto pending=concurrent.hrdLogPendingInfo(); QVERIFY(pending.value("pending").toBool());
          QVERIFY(!concurrent.acknowledgeHrdLogPending(pending.value("nonce").toString())); }
        { QSettings settings; settings.setValue("qsl/auto/hrdlog",true); settings.sync(); }
        child.kill(); QVERIFY(child.waitForFinished(5000));
        QslController restarted({&db}); const auto pending=restarted.hrdLogPendingInfo(); QVERIFY(pending.value("pending").toBool());
        QCOMPARE(pending.value("call").toString(),QString("K1AAA")); QVERIFY(!restarted.autoUpload("hrdlog"));
        QCOMPARE(pending.value("date").toString(),QString("20240228")); QCOMPARE(pending.value("time").toString(),QString("120000")); QCOMPARE(pending.value("band").toString(),QString("20m"));
        QVERIFY(!restarted.acknowledgeHrdLogPending("stale"));
        restarted.setAutoUpload("hrdlog",true); QVERIFY(restarted.autoUpload("hrdlog"));
        QVERIFY(!restarted.hrdLogPendingInfo().value("pending").toBool()); QCOMPARE(requests,1);
        QCOMPARE(db.qsosToUpload("hrdlog",0).size(),1);
    }
    void wavelogInterruptedProcessChild()
    {
        const QString root=qEnvironmentVariable("DECOLOG_WAVE_CHILD_ROOT"); if (root.isEmpty()) QSKIP("Child fixture only");
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,root); QSettings().clear();
        LogDatabase db; QVERIFY(db.open(QDir(root).filePath("log.sqlite")));
        const auto id=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id; QVERIFY(id>0);
        QslController controller({&db}); controller.m_batch={id}; controller.m_busyService="wavelog";
        controller.m_account=qEnvironmentVariable("DECOLOG_WAVE_CHILD_ENDPOINT"); controller.m_secret="TESTKEY"; controller.m_wavelogStationId="1";
        controller.setAutoUpload("wavelog",true); controller.uploadNextWeb();
        for (;;) QTest::qWait(1000);
    }
    void wavelogCheckpointSurvivesAbruptProcessExit()
    {
        QTemporaryDir temp; QVERIFY(temp.isValid()); QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0));
        int requests=0; QPointer<QTcpSocket> socket;
        connect(&server,&QTcpServer::newConnection,&server,[&] { socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&] { socket->readAll(); ++requests; }); });
        QProcess child; auto env=QProcessEnvironment::systemEnvironment(); env.insert("DECOLOG_WAVE_CHILD_ROOT",temp.path());
        env.insert("DECOLOG_WAVE_CHILD_ENDPOINT",QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        child.setProcessEnvironment(env); child.setProcessChannelMode(QProcess::MergedChannels);
        child.start(QCoreApplication::applicationFilePath(),{"wavelogInterruptedProcessChild"}); QVERIFY(child.waitForStarted(5000));
        QTRY_VERIFY_WITH_TIMEOUT(requests>0 || child.state()==QProcess::NotRunning,10000);
        if (requests==0) { const auto output=child.readAll(); if (child.state()!=QProcess::NotRunning) { child.kill(); child.waitForFinished(5000); } QFAIL(output.constData()); }
        struct RestoreSettingsPath { QString path; ~RestoreSettingsPath() { QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,path); } } restore{m_dir.path()};
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,temp.path()); LogDatabase db; QVERIFY(db.open(temp.filePath("log.sqlite")));
        { QslController concurrent({&db}); const auto pending=concurrent.wavelogPendingInfo(); QVERIFY(pending.value("pending").toBool());
          QVERIFY(!concurrent.acknowledgeWavelogPending(pending.value("nonce").toString())); }
        child.kill(); QVERIFY(child.waitForFinished(5000));
        QslController restarted({&db}); const auto pending=restarted.wavelogPendingInfo(); QVERIFY(pending.value("pending").toBool());
        QCOMPARE(pending.value("call").toString(),QString("K1AAA")); QVERIFY(!restarted.autoUpload("wavelog"));
        QVERIFY(!restarted.acknowledgeWavelogPending("stale"));
        restarted.setAutoUpload("wavelog",true); QVERIFY(restarted.autoUpload("wavelog"));
        QVERIFY(!restarted.wavelogPendingInfo().value("pending").toBool()); QCOMPARE(requests,1);
        QCOMPARE(db.qsosToUpload("wavelog",0).size(),1);
    }
    void hrdLogConflictingResponsePausesAutomaticUpload()
    {
        for (const int mode : {0,1,2,3,4}) {
            const bool conflicting=mode>=3;
            QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
            const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
            QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0));
            connect(&server,&QTcpServer::newConnection,&server,[&] { auto *s=server.nextPendingConnection();
                connect(s,&QTcpSocket::readyRead,s,[s,mode] { s->readAll(); if (mode==3) { s->disconnectFromHost(); return; } const QByteArray body=mode==1
                    ? "<RobotRequest><insert>1</insert><error>Upload failed</error></RobotRequest>" : mode==2
                    ? "<RobotRequest><insert>1</insert>" : "<RobotRequest><insert>1</insert></RobotRequest>";
                    s->write((mode==4 ? QByteArray("HTTP/1.1 500 Error\r\n") : QByteArray("HTTP/1.1 200 OK\r\n"))+"Connection: close\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body); s->disconnectFromHost(); }); });
            QslController controller({&db}); controller.m_web.setHrdLogEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort())));
            controller.m_batch={qso.id}; controller.m_busyService="hrdlog"; controller.m_account="TESTCALL"; controller.m_secret="TESTCODE";
            controller.setAutoUpload("hrdlog",true); controller.uploadNextWeb(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
            const auto states=db.qslStatus(qso.id); QCOMPARE(states.size(),1);
            QCOMPARE(states.first().sent,conflicting ? QString("N") : QString("Y"));
            QCOMPARE(controller.autoUpload("hrdlog"),!conflicting);
            QCOMPARE(controller.hrdLogPendingInfo().value("pending").toBool(),conflicting);
            if (conflicting) {
                QVERIFY(!states.first().lastError.isEmpty());
                QVERIFY(controller.acknowledgeHrdLogPending(controller.hrdLogPendingInfo().value("nonce").toString()));
            }
        }
    }
    void clubLogBatchLiveOptIn() {
        const QString fixturePath = qEnvironmentVariable("DECODXLOG_CLUBLOG_LIVE_FIXTURE");
        const QString auditDir = qEnvironmentVariable("DECODXLOG_CLUBLOG_LIVE_AUDIT");
        if (fixturePath.isEmpty() || auditDir.isEmpty()) QSKIP("Live Club Log test not requested");
        QFile fixtureFile(fixturePath); QVERIFY(fixtureFile.open(QIODevice::ReadOnly));
        const auto fixture = QJsonDocument::fromJson(fixtureFile.readAll()).object();
        const QString station = fixture.value("station").toString();
        const auto records = fixture.value("records").toArray();
        QVERIFY(!station.isEmpty()); QCOMPARE(records.size(), 2);
        QVERIFY(QDir().mkpath(auditDir));
        QFile marker(QDir(auditDir).filePath("attempted"));
        if (!marker.open(QIODevice::WriteOnly | QIODevice::NewOnly)) QSKIP("Live test already attempted; no repeat will be made");
        marker.write("One permitted attempt; retain if outcome is uncertain.\n"); marker.close();
        char secretBuffer[256] = {};
        QVERIFY(std::fgets(secretBuffer, sizeof(secretBuffer), stdin));
        const QString token = QString::fromUtf8(secretBuffer).trimmed();
        std::fill(std::begin(secretBuffer), std::end(secretBuffer), char(0));
        QVERIFY(token.startsWith(QLatin1String("cl_")));
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, auditDir);
        QSettings settings; settings.setValue("credentials/clublog/stored", true); settings.sync();
        LogDatabase db;
        QVERIFY(db.open(QDir(auditDir).filePath("test.sqlite")));
        QByteArray adif;
        for (const auto& record : records) adif += record.toString().toUtf8() + '\n';
        QCOMPARE(db.importAdif(adif).inserted, 2);
        CredentialStore credentials("unused-live-test");
        credentials.m_secretCache.insert("clublog", token);
        QslController::Context ctx; ctx.db = &db; ctx.credentials = &credentials;
        ctx.stationCallsign = [station] { return station; };
        QslController controller(ctx);
        controller.uploadPending("clublog", 0);
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 45000);
        QSettings after;
        QVERIFY2(!ClubLogUploadJournal(after).pending(), "Live batch outcome is not fully reconciled; do not resend");
        const auto sent = db.qsosToUpload("clublog", 0);
        QVERIFY2(sent.isEmpty(), "Some live contacts remain unconfirmed; do not resend blindly");
        QSqlQuery verified(db.connection());
        QVERIFY(verified.exec("SELECT COUNT(*) FROM qsl_status WHERE service='clublog' AND sent='Y' AND CAST(remote_id AS INTEGER)>0"));
        QVERIFY(verified.next()); QCOMPARE(verified.value(0).toInt(), 2);
    }
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        QCoreApplication::setOrganizationName("DecoDXLogTests");
        QCoreApplication::setApplicationName("QslControllerBatch");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, qEnvironmentVariable("DECOLOG_WAVE_SETTING_CHILD_ROOT",m_dir.path()));
    }
    void init() { if (qEnvironmentVariableIsEmpty("DECOLOG_WAVE_SETTING_CHILD_ROOT")) QSettings().clear(); }

    void wavelogExternalAccountSettingChild() {
        if (qEnvironmentVariableIsEmpty("DECOLOG_WAVE_SETTING_CHILD_ROOT")) QSKIP("Child fixture only");
        QSettings settings; settings.setValue("credentials/wavelog/account","other-account"); settings.sync();
        QCOMPARE(settings.status(),QSettings::NoError);
    }
    void wavelogExternalStationRevertedChild() {
        if (qEnvironmentVariableIsEmpty("DECOLOG_WAVE_SETTING_CHILD_ROOT")) QSKIP("Child fixture only");
        QslController controller({}); const QString original=controller.wavelogStationId(); controller.setWavelogStationId("2"); controller.setWavelogStationId(original); QSettings().sync();
    }
    void wavelogExternalAccountRevertedChild() {
        if (qEnvironmentVariableIsEmpty("DECOLOG_WAVE_SETTING_CHILD_ROOT")) QSKIP("Child fixture only");
        CredentialStore credentials("unused-test"); const QString original=credentials.account("wavelog");
        credentials.save("wavelog","other-account",{}); credentials.save("wavelog",original,{}); QSettings().sync();
    }

    void crxJournalRejectsReplacementAndStaleAcknowledgement()
    {
        QTemporaryDir temp; QVERIFY(temp.isValid()); const QString path=temp.filePath("settings.ini");
        QSettings first(path,QSettings::IniFormat), second(path,QSettings::IniFormat);
        CrxUploadJournal journal(first), other(second);
        const QJsonObject entry{{"nonce","first"},{"operation","upload"},{"logIdentity","log-a"},{"logPath","/tmp/log-a"},{"qsoId","42"},{"call","K1AAA"}};
        QVERIFY(journal.begin(entry)); QVERIFY(journal.pending());
        QJsonObject replacement=entry; replacement["nonce"]="second";
        QVERIFY(!other.begin(replacement)); QVERIFY(!other.clear("second"));
        second.sync(); QCOMPARE(other.info().value("nonce").toString(),QString("first"));
        QVERIFY(other.clear("first")); QVERIFY(other.begin(replacement));
        QVERIFY(!journal.clear("first")); first.sync(); QCOMPARE(journal.info().value("nonce").toString(),QString("second"));
        QVERIFY(journal.clear("second")); QVERIFY(!journal.pending());
        QJsonObject malformed=entry; malformed.remove("qsoId"); QVERIFY(!journal.begin(malformed));
    }

    void crxInterruptedProcessChild()
    {
        const QString root=qEnvironmentVariable("DECOLOG_CRX_CHILD_ROOT"); if (root.isEmpty()) QSKIP("Child fixture only");
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,root); QSettings().clear();
        LogDatabase db; QVERIFY(db.open(QDir(root).filePath("log.sqlite")));
        const auto id=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id; QVERIFY(id>0);
        QslController controller({&db}); controller.m_web.setCrxEndpoint(QUrl(qEnvironmentVariable("DECOLOG_CRX_CHILD_ENDPOINT")));
        controller.m_batch={id}; controller.m_busyService="crx"; controller.m_crxLogId=123; controller.m_secret="TEST-KEY";
        controller.setAutoUpload("crx",true); controller.uploadNextWeb();
        for (;;) QTest::qWait(1000);
    }

    void crxCheckpointSurvivesAbruptProcessExit()
    {
        QTemporaryDir temp; QVERIFY(temp.isValid()); QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0));
        int requests=0; QPointer<QTcpSocket> socket;
        connect(&server,&QTcpServer::newConnection,&server,[&] { socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&] { socket->readAll(); ++requests; }); });
        QProcess child; auto env=QProcessEnvironment::systemEnvironment(); env.insert("DECOLOG_CRX_CHILD_ROOT",temp.path());
        env.insert("DECOLOG_CRX_CHILD_ENDPOINT",QStringLiteral("http://127.0.0.1:%1/api/").arg(server.serverPort()));
        child.setProcessEnvironment(env); child.setProcessChannelMode(QProcess::MergedChannels);
        child.start(QCoreApplication::applicationFilePath(),{"crxInterruptedProcessChild"}); QVERIFY(child.waitForStarted(5000));
        QTRY_VERIFY_WITH_TIMEOUT(requests>0 || child.state()==QProcess::NotRunning,10000);
        if (requests==0) { const auto output=child.readAll(); if (child.state()!=QProcess::NotRunning) { child.kill(); child.waitForFinished(5000); } QFAIL(output.constData()); }
        struct RestoreSettingsPath { QString path; ~RestoreSettingsPath() { QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,path); } } restore{m_dir.path()};
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,temp.path()); LogDatabase db; QVERIFY(db.open(temp.filePath("log.sqlite")));
        { QslController concurrent({&db}); const auto pending=concurrent.crxPendingInfo(); QVERIFY(pending.value("pending").toBool());
          QVERIFY(!concurrent.acknowledgeCrxPending(pending.value("nonce").toString())); }
        { QSettings settings; settings.setValue("qsl/auto/crx",true); settings.sync(); }
        child.kill(); QVERIFY(child.waitForFinished(5000));
        QslController restarted({&db}); const auto pending=restarted.crxPendingInfo(); QVERIFY(pending.value("pending").toBool());
        QCOMPARE(pending.value("call").toString(),QString("K1AAA")); QVERIFY(!restarted.autoUpload("crx"));
        QVERIFY(!restarted.acknowledgeCrxPending("stale"));
        restarted.setAutoUpload("crx",true); QVERIFY(restarted.autoUpload("crx"));
        QVERIFY(!restarted.crxPendingInfo().value("pending").toBool()); QCOMPARE(requests,1);
        QCOMPARE(db.qsosToUpload("crx",0).size(),1);
    }

    void crxCheckpointReviewRequiresOriginalLogAndNonce()
    {
        QTemporaryDir temp; QVERIFY(temp.isValid()); LogDatabase db; QVERIFY(db.open(temp.filePath("first.sqlite")));
        const auto id=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id; QVERIFY(id>0);
        const QString path=db.path(),identity=db.identity(),fileIdentity=QString::fromLatin1(db.openFileIdentity().toBase64()); QVERIFY(!identity.isEmpty()); QVERIFY(!fileIdentity.isEmpty());
        QSettings settings; CrxUploadJournal journal(settings);
        const QJsonObject entry{{"nonce","first"},{"operation","upload"},{"logIdentity",identity},{"fileIdentity",fileIdentity},{"logPath",path},{"qsoId",QString::number(id)},{"call","K1AAA"}};
        QVERIFY(journal.begin(entry)); QslController controller({&db});
        QCOMPARE(controller.crxPendingInfo().value("call").toString(),QString("K1AAA"));
        QVERIFY(!controller.acknowledgeCrxPending("stale")); QVERIFY(journal.pending());
        db.close(); QVERIFY(db.open(temp.filePath("other.sqlite"))); QVERIFY(!controller.acknowledgeCrxPending("first"));
        db.close(); const QString backup=temp.filePath("original.sqlite"); QVERIFY(QFile::rename(path,backup)); QVERIFY(QFile::copy(backup,path));
        QVERIFY(db.open(path)); QCOMPARE(db.identity(),identity); QVERIFY(!controller.acknowledgeCrxPending("first"));
        db.close(); QVERIFY(QFile::remove(path)); QVERIFY(QFile::rename(backup,path));
        QVERIFY(db.open(path)); QVERIFY(controller.acknowledgeCrxPending("first"));
        QSettings after; QVERIFY(!CrxUploadJournal(after).pending()); QCOMPARE(db.qsoCount(),qint64(1)); QVERIFY(db.qslStatus(id).isEmpty());
    }

    void crxRecoveryWithoutOriginalIsExplicitAndRecorded()
    {
        QTemporaryDir temp; QVERIFY(temp.isValid()); LogDatabase db; QVERIFY(db.open(temp.filePath("other.sqlite")));
        const auto id=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id; QVERIFY(id>0);
        QSettings settings; CrxUploadJournal journal(settings);
        const QJsonObject entry{{"nonce","first"},{"operation","upload"},{"logIdentity","missing-log"},{"fileIdentity","missing-file"},
            {"logPath",temp.filePath("missing.sqlite")},{"qsoId",QString::number(id)},{"call","K1AAA"}};
        QVERIFY(journal.begin(entry)); QslController controller({&db});
        QVERIFY(!controller.acknowledgeCrxPending("first")); QVERIFY(!controller.recoverCrxPendingWithoutOriginal("stale")); QVERIFY(journal.pending());
        { QLockFile flight(settings.fileName()+QStringLiteral(".crx-flight.lock")); QVERIFY(flight.tryLock(0));
          QVERIFY(!controller.recoverCrxPendingWithoutOriginal("first")); QVERIFY(journal.pending()); }
        QVERIFY(controller.recoverCrxPendingWithoutOriginal("first")); QSettings after; QVERIFY(!CrxUploadJournal(after).pending());
        const auto history=QJsonDocument::fromJson(after.value("crxPendingUpload/reviewHistory").toByteArray()).array(); QCOMPARE(history.size(),1);
        QCOMPARE(history.first().toObject().value("nonce").toString(),QString("first"));
        QCOMPARE(history.first().toObject().value("reviewOutcome").toString(),QString("operator_reviewed_original_unavailable"));
        QCOMPARE(db.qsoCount(),qint64(1)); QVERIFY(db.qslStatus(id).isEmpty());
    }

    void crxInvalidDateDoesNotBlockNextContact()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto bad=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture");
        const auto good=db.insertQso({{"CALL","K1BBB"},{"QSO_DATE","20240229"},{"TIME_ON","1201"},{"BAND","20m"},{"MODE","CW"}},"fixture");
        QVERIFY(bad.id>0 && good.id>0); QSqlQuery q(db.connection());
        QVERIFY(q.exec(QStringLiteral("UPDATE qso SET qso_datetime_on='2024-02-30T12:00:00Z' WHERE id=%1").arg(bad.id)));
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); QList<QByteArray> requests;
        connect(&server,&QTcpServer::newConnection,&server,[&] {
            auto *socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[socket,&requests] {
                const auto request=socket->readAll(); requests.append(request);
                const QByteArray body=R"({"success":true,"qso_id":457})";
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body);
                socket->disconnectFromHost();
            });
        });
        QslController controller({&db}); controller.m_web.setCrxEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1/api/").arg(server.serverPort())));
        controller.m_batch={bad.id,good.id}; controller.m_busyService="crx"; controller.m_crxLogId=123; controller.m_secret="TEST-KEY";
        controller.uploadNextWeb(); QTRY_VERIFY_WITH_TIMEOUT(controller.m_batch.isEmpty(),5000);
        QCOMPARE(requests.size(),1); QVERIFY(requests.first().contains("K1BBB")); QVERIFY(!requests.first().contains("K1AAA"));
        const auto a=db.qslStatus(bad.id), b=db.qslStatus(good.id); QCOMPARE(a.size(),1); QCOMPARE(b.size(),1);
        QCOMPARE(a.first().sent,QString("N")); QVERIFY(a.first().lastError.contains("date"));
        QCOMPARE(b.first().sent,QString("Y")); QCOMPARE(b.first().remoteId,QString("123:457"));
        QVERIFY(controller.crxPendingInfo().isEmpty());
    }

    void crxLocalStatusFailureStopsBatchAndAutoUpload()
    {
        QTemporaryDir temp; QVERIFY(temp.isValid()); LogDatabase db; QVERIFY(db.open(temp.filePath("log.sqlite")));
        const auto first=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture");
        const auto second=db.insertQso({{"CALL","K1BBB"},{"QSO_DATE","20240229"},{"TIME_ON","1201"},{"BAND","20m"},{"MODE","CW"}},"fixture");
        QVERIFY(first.id>0 && second.id>0); QSqlQuery q(db.connection());
        QVERIFY(q.exec(QStringLiteral("CREATE TRIGGER reject_status BEFORE INSERT ON qsl_status WHEN NEW.qso_id=%1 BEGIN SELECT RAISE(FAIL,'injected'); END").arg(first.id)));
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int requests=0;
        connect(&server,&QTcpServer::newConnection,&server,[&] { auto *s=server.nextPendingConnection();
            connect(s,&QTcpSocket::readyRead,s,[s,&requests] { s->readAll(); ++requests; const QByteArray body=R"({"success":true,"qso_id":457})";
                s->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body); s->disconnectFromHost(); }); });
        QslController controller({&db}); controller.m_web.setCrxEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1/api/").arg(server.serverPort())));
        controller.m_batch={first.id,second.id}; controller.m_busyService="crx"; controller.m_crxLogId=123; controller.m_secret="TEST-KEY";
        controller.setAutoUpload("crx",true); controller.m_automaticUploads.append({QStringLiteral("crx")}); controller.uploadNextWeb();
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
        QTest::qWait(100);
        QCOMPARE(requests,1); QVERIFY(!controller.autoUpload("crx"));
        QVERIFY(controller.m_lastResult.value("crx").contains("remote",Qt::CaseInsensitive));
        QVERIFY(db.qslStatus(first.id).isEmpty()); QVERIFY(db.qslStatus(second.id).isEmpty());
        const auto pending=db.qsosToUpload("crx",0); QVERIFY(pending.contains(first.id)); QVERIFY(pending.contains(second.id));
        QSettings().sync(); QslController reopened({&db}); QVERIFY(!reopened.autoUpload("crx"));
    }

    void crxFailedDeletePreservesRemoteLink()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QslState state; state.service="crx"; state.sent="Y"; state.remoteId="123:457"; QVERIFY(db.setQslState(qso.id,state));
        QslController controller({&db}); controller.m_busyService="crx"; controller.m_deletingId=qso.id;
        QslUploadResult denied; denied.httpStatus=403; denied.message="Permission denied";
        controller.m_web.finished(denied);
        const auto states=db.qslStatus(qso.id); QCOMPARE(states.size(),1);
        QCOMPARE(states.first().remoteId,QString("123:457")); QCOMPARE(states.first().sent,QString("Y"));
        QVERIFY(!controller.busy());
        controller.m_busyService="crx"; controller.m_deletingId=qso.id;
        QslUploadResult absent; absent.httpStatus=404; absent.message="QSO not found or already deleted";
        controller.m_web.finished(absent);
        QCOMPARE(db.qslStatus(qso.id).first().remoteId,QString());
    }

    void crxLostResponsePausesAutomaticUpload()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int requests=0;
        connect(&server,&QTcpServer::newConnection,&server,[&] { auto *s=server.nextPendingConnection();
            connect(s,&QTcpSocket::readyRead,s,[s,&requests] { s->readAll(); ++requests; s->disconnectFromHost(); }); });
        QslController controller({&db}); controller.m_web.setCrxEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1/api/").arg(server.serverPort())));
        controller.m_batch={qso.id}; controller.m_busyService="crx"; controller.m_crxLogId=123; controller.m_secret="TEST-KEY";
        controller.setAutoUpload("crx",true); controller.uploadNextWeb(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
        QVERIFY(requests>0); QVERIFY(!controller.autoUpload("crx"));
        QVERIFY(controller.m_lastResult.value("crx").contains("remote",Qt::CaseInsensitive));
        QCOMPARE(controller.crxPendingInfo().value("call").toString(),QString("K1AAA"));
        QCOMPARE(controller.crxPendingInfo().value("operation").toString(),QString("upload"));
        controller.setAutoUpload("crx",true); QVERIFY(controller.autoUpload("crx"));
        QslController reopened({&db}); QVERIFY(reopened.autoUpload("crx")); QVERIFY(!reopened.crxPendingInfo().value("pending").toBool());
        const auto states=db.qslStatus(qso.id); QCOMPARE(states.size(),1); QCOMPARE(states.first().sent,QString("N"));
    }

    void crxServerErrorPersistsPendingReview_data()
    {
        QTest::addColumn<int>("httpStatus"); QTest::newRow("server-error") << 500; QTest::newRow("redirect") << 302;
    }
    void crxServerErrorPersistsPendingReview()
    {
        QFETCH(int,httpStatus);
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QTcpServer target; QVERIFY(target.listen(QHostAddress::LocalHost,0)); QSignalSpy redirected(&target,&QTcpServer::newConnection);
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int requests=0;
        connect(&server,&QTcpServer::newConnection,&server,[&] { auto *s=server.nextPendingConnection();
            connect(s,&QTcpSocket::readyRead,s,[s,&requests,&target,httpStatus] { s->readAll(); ++requests; const QByteArray body="{\"error\":\"server failure\"}";
                const QByteArray location=httpStatus==302 ? QByteArray("Location: http://127.0.0.1:")+QByteArray::number(target.serverPort())+"/redirected\r\n" : QByteArray();
                s->write("HTTP/1.1 "+QByteArray::number(httpStatus)+" Error\r\n"+location+"Connection: close\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body); s->disconnectFromHost(); }); });
        QslController controller({&db}); controller.m_web.setCrxEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1/api/").arg(server.serverPort())));
        controller.m_batch={qso.id}; controller.m_busyService="crx"; controller.m_crxLogId=123; controller.m_secret="TEST-KEY";
        controller.setAutoUpload("crx",true); controller.uploadNextWeb(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
        QCOMPARE(requests,1); QVERIFY(!controller.autoUpload("crx")); QVERIFY(controller.crxPendingInfo().value("pending").toBool());
        QslController reopened({&db}); QVERIFY(!reopened.autoUpload("crx")); QVERIFY(reopened.crxPendingInfo().value("pending").toBool());
        reopened.setAutoUpload("crx",true); QVERIFY(reopened.autoUpload("crx")); QVERIFY(!reopened.crxPendingInfo().value("pending").toBool()); QCOMPARE(requests,1);
        QTest::qWait(100); QCOMPARE(redirected.size(),0);
        QCOMPARE(db.qslStatus(qso.id).first().sent,QString("N"));
    }
    void crxMissingResponseId_data()
    {
        QTest::addColumn<bool>("existing");
        QTest::addColumn<QByteArray>("answer");
        QTest::addColumn<bool>("expectedSent");
        QTest::newRow("new QSO") << false << QByteArray(R"({"success":true})") << false;
        QTest::newRow("new QSO success and error") << false << QByteArray(R"({"success":true,"error":"Upload failed","qso_id":457})") << false;
        QTest::newRow("new QSO confirmed") << false << QByteArray(R"({"success":true,"qso_id":457})") << true;
        QTest::newRow("new QSO unrecognised response") << false << QByteArray(R"({"unexpected":1})") << false;
        QTest::newRow("new QSO contradictory duplicate fields") << false << QByteArray(R"({"success":false,"success":true,"qso_id":457})") << false;
        QTest::newRow("existing QSO unrecognised response") << true << QByteArray(R"({"unexpected":1})") << false;
        QTest::newRow("existing QSO success and error") << true << QByteArray(R"({"success":true,"error":"Update failed","qso_id":457})") << false;
        QTest::newRow("existing ambiguous duplicate") << true << QByteArray(R"({"error":"duplicate request"})") << false;
        QTest::newRow("fractional ID") << false << QByteArray(R"({"success":true,"qso_id":457.5})") << false;
        QTest::newRow("invalid ID string") << false << QByteArray(R"({"success":true,"qso_id":"457x"})") << false;
        QTest::newRow("existing QSO") << true << QByteArray(R"({"success":true})") << true;
        QTest::newRow("different existing ID") << true << QByteArray(R"({"success":true,"qso_id":458})") << false;
    }
    void crxMissingResponseId()
    {
        QFETCH(bool,existing); QFETCH(bool,expectedSent); QFETCH(QByteArray,answer); LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        if (existing) { QslState state; state.service="crx"; state.sent="N"; state.remoteId="123:457"; QVERIFY(db.setQslState(qso.id,state)); }
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0));
        connect(&server,&QTcpServer::newConnection,&server,[&] { auto *s=server.nextPendingConnection();
            connect(s,&QTcpSocket::readyRead,s,[s,answer] { s->readAll(); const QByteArray body=answer;
                s->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body); s->disconnectFromHost(); }); });
        QslController controller({&db}); controller.m_web.setCrxEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1/api/").arg(server.serverPort())));
        controller.m_batch={qso.id}; controller.m_busyService="crx"; controller.m_crxLogId=123; controller.m_secret="TEST-KEY";
        controller.setAutoUpload("crx",true); controller.uploadNextWeb(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
        const auto state=db.qslStatus(qso.id).first();
        QCOMPARE(state.sent,expectedSent ? QString("Y") : QString("N"));
        QCOMPARE(controller.crxPendingInfo().value("pending").toBool(),!expectedSent);
        QCOMPARE(controller.autoUpload("crx"),expectedSent);
        if (existing) QCOMPARE(state.remoteId,QString("123:457"));
    }

    void crxRefusedConnectionKeepsAutomaticUploadEnabled()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); const quint16 port=server.serverPort(); server.close();
        QslController controller({&db}); controller.m_web.setCrxEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1/api/").arg(port)));
        controller.m_batch={qso.id}; controller.m_busyService="crx"; controller.m_crxLogId=123; controller.m_secret="TEST-KEY";
        controller.setAutoUpload("crx",true); controller.uploadNextWeb(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
        QVERIFY(controller.autoUpload("crx")); QCOMPARE(db.qslStatus(qso.id).first().sent,QString("N"));
    }

    void crxCancelWaitsForCurrentRequestAndStopsBatch()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto first=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture");
        const auto second=db.insertQso({{"CALL","K1BBB"},{"QSO_DATE","20240229"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(first.id>0 && second.id>0);
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int requests=0; QPointer<QTcpSocket> socket;
        connect(&server,&QTcpServer::newConnection,&server,[&] { socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&] { socket->readAll(); ++requests; }); });
        QslController controller({&db}); controller.m_web.setCrxEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1/api/").arg(server.serverPort())));
        controller.m_batch={first.id,second.id}; controller.m_busyService="crx"; controller.m_crxLogId=123; controller.m_secret="TEST-KEY";
        controller.uploadNextWeb(); QTRY_VERIFY_WITH_TIMEOUT(requests==1,5000); QVERIFY(controller.crxPendingInfo().value("pending").toBool());
        controller.cancel(); QVERIFY(controller.busy());
        const QByteArray body=R"({"success":true,"qso_id":457})";
        socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body); socket->disconnectFromHost();
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000); QTest::qWait(100); QCOMPARE(requests,1);
        QCOMPARE(db.qslStatus(first.id).first().sent,QString("Y")); QVERIFY(db.qslStatus(second.id).isEmpty()); QVERIFY(controller.crxPendingInfo().isEmpty());
    }

    void crxDoesNotMarkEditedQsoAsSent_data()
    {
        QTest::addColumn<int>("editKind");
        QTest::newRow("QSO changed") << 0;
        QTest::newRow("CRX status changed") << 1;
        QTest::newRow("external process changed QSO") << 2;
    }
    void crxExternalEditChild()
    {
        const QString path=qEnvironmentVariable("DECOLOG_CRX_EDIT_PATH"); if (path.isEmpty()) QSKIP("Child fixture only");
        LogDatabase db; QVERIFY(db.open(path)); auto record=db.record(1); QVERIFY(record);
        record->set("COMMENT","edited during upload"); QVERIFY(db.updateQso(1,*record).status==InsertResult::Status::Inserted);
    }
    void crxDoesNotMarkEditedQsoAsSent()
    {
        QFETCH(int,editKind);
        QTemporaryDir temp; QVERIFY(temp.isValid()); LogDatabase db; QVERIFY(db.open(temp.filePath("log.sqlite")));
        const auto first=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(first.id>0);
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int requests=0; QPointer<QTcpSocket> socket;
        connect(&server,&QTcpServer::newConnection,&server,[&] { socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[&] { socket->readAll(); ++requests; }); });
        QslController controller({&db}); controller.m_web.setCrxEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1/api/").arg(server.serverPort())));
        controller.m_batch={first.id}; controller.m_busyService="crx"; controller.m_crxLogId=123; controller.m_secret="TEST-KEY";
        controller.setAutoUpload("crx",true); controller.uploadNextWeb(); QTRY_VERIFY_WITH_TIMEOUT(requests==1,5000);
        if (editKind==1) { QslState state; state.service="crx"; state.sent="N"; state.remoteId="123:999"; QVERIFY(db.setQslState(first.id,state)); }
        else if (editKind==2) {
            QProcess child; auto env=QProcessEnvironment::systemEnvironment(); env.insert("DECOLOG_CRX_EDIT_PATH",temp.filePath("log.sqlite"));
            child.setProcessEnvironment(env); child.setProcessChannelMode(QProcess::MergedChannels);
            child.start(QCoreApplication::applicationFilePath(),{"crxExternalEditChild"}); QVERIFY(child.waitForStarted(5000));
            QVERIFY(child.waitForFinished(5000)); const auto output=child.readAll(); QVERIFY2(child.exitCode()==0,output.constData());
        }
        else { auto changed=db.record(first.id); QVERIFY(changed); changed->set("COMMENT","edited during upload");
               QVERIFY(db.updateQso(first.id,*changed).status==InsertResult::Status::Inserted); }
        const QByteArray body=R"({"success":true,"qso_id":457})";
        socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body); socket->disconnectFromHost();
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
        QVERIFY(db.qsosToUpload("crx",0).contains(first.id)); QVERIFY(controller.crxPendingInfo().value("pending").toBool());
        QVERIFY(!controller.autoUpload("crx"));
        if (editKind==1) QCOMPARE(db.qslStatus(first.id).first().remoteId,QString("123:999"));
        else QCOMPARE(db.record(first.id)->value("COMMENT"),QString("edited during upload"));
    }

    void crxLostDeletionPersistsCheckpoint()
    {
        QTemporaryDir temp; QVERIFY(temp.isValid()); LogDatabase db; QVERIFY(db.open(temp.filePath("log.sqlite")));
        const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QslState state; state.service="crx"; state.sent="Y"; state.remoteId="123:457"; QVERIFY(db.setQslState(qso.id,state));
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int requests=0;
        connect(&server,&QTcpServer::newConnection,&server,[&] { auto *s=server.nextPendingConnection();
            connect(s,&QTcpSocket::readyRead,s,[s,&requests] { s->readAll(); ++requests; s->disconnectFromHost(); }); });
        QslController controller({&db}); controller.m_web.setCrxEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1/api/").arg(server.serverPort())));
        controller.m_busyService="crx"; controller.m_deletions={{qso.id,"123:457"}}; controller.m_crxLogId=999; controller.m_secret="TEST-KEY";
        controller.uploadNextWeb(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000); QVERIFY(requests>0);
        const auto info=controller.crxPendingInfo(); QCOMPARE(info.value("operation").toString(),QString("delete"));
        QCOMPARE(info.value("remoteLogId").toString(),QString("123"));
        QCOMPARE(info.value("remoteQsoId").toString(),QString("457")); QCOMPARE(db.qslStatus(qso.id).first().remoteId,QString("123:457"));
        const QString nonce=info.value("nonce").toString(); QVERIFY(controller.acknowledgeCrxPending(nonce));
        QVERIFY(controller.crxPendingInfo().isEmpty()); QCOMPARE(db.qslStatus(qso.id).first().remoteId,QString("123:457"));
    }

    void crxDeletionHttpOutcomes_data()
    {
        QTest::addColumn<int>("status"); QTest::addColumn<QByteArray>("body"); QTest::addColumn<bool>("keepLink");
        QTest::newRow("forbidden") << 403 << QByteArray(R"({"error":"Permission denied"})") << true;
        QTest::newRow("contradictory success") << 500 << QByteArray(R"({"success":true,"qso_id":457})") << true;
        QTest::newRow("success with error") << 200 << QByteArray(R"({"success":true,"error":"Delete failed"})") << true;
        QTest::newRow("success with empty error") << 200 << QByteArray(R"({"success":true,"error":""})") << false;
        QTest::newRow("not found") << 404 << QByteArray(R"({"error":"QSO not found or already deleted"})") << false;
        QTest::newRow("account not found") << 404 << QByteArray(R"({"error":"User not found"})") << true;
        QTest::newRow("log not found") << 404 << QByteArray(R"({"error":"Log not found"})") << true;
        QTest::newRow("duplicate response on delete") << 200 << QByteArray(R"({"error":"duplicate QSO"})") << true;
        QTest::newRow("response lost") << 0 << QByteArray() << true;
        QTest::newRow("deleted") << 200 << QByteArray(R"({"success":true})") << false;
    }
    void crxDeletionHttpOutcomes()
    {
        QFETCH(int,status); QFETCH(QByteArray,body); QFETCH(bool,keepLink);
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20240228"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QslState state; state.service="crx"; state.sent="Y"; state.remoteId="123:457"; QVERIFY(db.setQslState(qso.id,state));
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int requests=0;
        connect(&server,&QTcpServer::newConnection,&server,[&] { auto *s=server.nextPendingConnection();
            connect(s,&QTcpSocket::readyRead,s,[s,&requests,status,body] { s->readAll(); ++requests;
                if (status) s->write("HTTP/1.1 "+QByteArray::number(status)+" X\r\nConnection: close\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body);
                s->disconnectFromHost(); }); });
        QslController controller({&db}); controller.m_web.setCrxEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1/api/").arg(server.serverPort())));
        controller.m_busyService="crx"; controller.m_deletingId=qso.id; controller.setAutoUpload("crx",true);
        controller.m_web.deleteCrx("TEST-KEY",457); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
        QVERIFY(requests>0); QCOMPARE(db.qslStatus(qso.id).first().remoteId,keepLink ? QString("123:457") : QString());
        if (keepLink) QVERIFY(!controller.autoUpload("crx"));
    }

    void clubLogCheckpointDoesNotReserveAmbiguousAdif()
    {
        const QByteArray bad="<CALL:5>K1ABC<BAND:3>20m<BAND:3>40m<EOR>";
        const QByteArray good="<CALL:5>K1ABC<BAND:3>20m<BAND:3>20m<EOR>";
        QSettings settings; ClubLogUploadJournal journal(settings);
        QVERIFY(ClubLogUploadJournal::recordsFingerprint(bad,1).isEmpty());
        QVERIFY(!journal.begin("temporary-log","K1TEST",{"1"},ClubLogUploadJournal::recordsFingerprint(bad,1)));
        QVERIFY(!journal.pending());
        QVERIFY(journal.begin("temporary-log","K1TEST",{"1"},ClubLogUploadJournal::recordsFingerprint(good,1)));
        QVERIFY(journal.pending());
    }

    void clubLogResumeRejectsAmbiguousQso()
    {
        LogDatabase db; QVERIFY(db.open(m_dir.filePath("club-resume-ambiguous.sqlite")));
        const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QSqlQuery query(db.connection()); QVERIFY(query.exec("UPDATE qso SET adif_extra=json_object('QSL_VIA','A')"));
        QSettings settings; const QStringList ids{QString::number(qso.id)};
        ClubLogUploadJournal journal(settings); QVERIFY(journal.begin(db.path(),"K1TEST",ids,ClubLogUploadJournal::recordsFingerprint(db.exportAdif({qso.id}),1)));
        const QString nonce=journal.nonce(); QVERIFY(journal.queued("123",nonce));
        QVERIFY(query.exec("UPDATE qso SET adif_extra=json_object('QSL_VIA','A','qsl_via','B')"));
        settings.setValue("credentials/clublog/stored",true); CredentialStore credentials("fixture"); credentials.m_secretCache.insert("clublog","cl_fixture");
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0));
        QslController::Context ctx; ctx.db=&db; ctx.credentials=&credentials; QslController controller(ctx);
        controller.m_web.setClubLogRestBatchBaseUrl(QUrl(QStringLiteral("http://127.0.0.1:%1/api/").arg(server.serverPort())));
        controller.resumeClubLogPendingUpload(); QTest::qWait(100); QVERIFY(!server.hasPendingConnections()); QVERIFY(!controller.busy());
        QSettings after; ClubLogUploadJournal retained(after); QCOMPARE(retained.nonce(),nonce); QCOMPARE(retained.localIds(),ids); QCOMPARE(retained.phase(),QString("queued"));
        QVERIFY(query.exec("UPDATE qso SET adif_extra=json_object('QSL_VIA','A')")); controller.resumeClubLogPendingUpload();
        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(),3000); delete server.nextPendingConnection(); controller.cancel();
    }

    void clubLogBatchRejectsAmbiguousQso()
    {
        LogDatabase db; QVERIFY(db.open(m_dir.filePath("club-ambiguous.sqlite")));
        const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        const auto good=db.insertQso({{"CALL","K1BBB"},{"QSO_DATE","20261101"},{"TIME_ON","1300"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(good.id>0);
        QSqlQuery query(db.connection()); QVERIFY(query.exec(QStringLiteral("UPDATE qso SET adif_extra=json_object('QSL_VIA','A','qsl_via','B') WHERE id=%1").arg(qso.id)));
        QSettings().setValue("credentials/clublog/stored",true); CredentialStore credentials("fixture"); credentials.m_secretCache.insert("clublog","cl_fixture");
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0));
        QStringList activity;
        QslController::Context ctx; ctx.db=&db; ctx.credentials=&credentials; ctx.stationCallsign=[] { return QStringLiteral("K1TEST"); };
        ctx.activity=[&](const QString&,const QString& text,const QString&) { activity << text; };
        QslController controller(ctx); controller.m_web.setClubLogRestEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1/api/qso").arg(server.serverPort())));
        controller.m_web.setClubLogRestBatchBaseUrl(QUrl(QStringLiteral("http://127.0.0.1:%1/api/").arg(server.serverPort())));
        controller.uploadPending("clublog",0); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),3000);
        QVERIFY(!server.hasPendingConnections()); QSettings settings; QVERIFY(!ClubLogUploadJournal(settings).pending());
        QCOMPARE(db.qsosToUpload("clublog",0).size(),2);
        QVERIFY2(activity.join("\n").contains("cannot prepare batch",Qt::CaseInsensitive),qPrintable(activity.join("\n")));
        for (const qint64 id : {qso.id,good.id}) for (const auto& state : db.qslStatus(id))
            if (state.service==QLatin1String("clublog")) QVERIFY(state.sent!=QLatin1String("Y"));
        QVERIFY(query.exec(QStringLiteral("UPDATE qso SET adif_extra=json_object('QSL_VIA','A') WHERE id=%1").arg(qso.id))); controller.uploadPending("clublog",0);
        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(),3000); delete server.nextPendingConnection(); controller.cancel();
    }

    void webUploadRejectsAmbiguousQso()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QSqlQuery query(db.connection()); QVERIFY(query.exec("UPDATE qso SET adif_extra=json_object('QSL_VIA','A','qsl_via','B')"));
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0));
        const QUrl endpoint(QStringLiteral("http://127.0.0.1:%1/test").arg(server.serverPort()));
        QslController controller({&db}); controller.m_web.setEndpoints(endpoint,endpoint);
        controller.m_busyService="eqsl"; controller.m_batch={qso.id}; controller.m_secret="fixture"; controller.m_account="K1TEST"; controller.m_credential="eqsl";
        controller.uploadNextWeb(); QTest::qWait(100); QVERIFY(!server.hasPendingConnections());
        QVERIFY(query.exec("UPDATE qso SET adif_extra=json_object('QSL_VIA','A')"));
        controller.m_busyService="eqsl"; controller.m_batch={qso.id}; controller.m_secret="fixture"; controller.m_account="K1TEST"; controller.m_credential="eqsl";
        controller.uploadNextWeb(); QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(),3000);
        delete server.nextPendingConnection();
    }

    void selectedUploadOnTwentyThousandQsoLog_data()
    {
        QTest::addColumn<QString>("service");
        QTest::newRow("eqsl") << QStringLiteral("eqsl");
        QTest::newRow("qrz") << QStringLiteral("qrz");
    }

    void selectedUploadOnTwentyThousandQsoLog()
    {
        QFETCH(QString, service);
        LogDatabase db; QVERIFY(db.open(m_dir.filePath("large-" + service + ".sqlite")));
        QByteArray adif;
        for (int i = 0; i < 20000; ++i) {
            const QByteArray call = "K" + QByteArray::number(i) + "ABC";
            adif += "<CALL:" + QByteArray::number(call.size()) + ">" + call
                + "<QSO_DATE:8>20261117<TIME_ON:6>120000<BAND:3>20m<MODE:3>FT8<EOR>\n";
        }
        QCOMPARE(db.importAdif(adif).inserted, 20000);
        QSqlQuery q(db.connection());
        QVERIFY(q.exec("SELECT id FROM qso ORDER BY qso_datetime_on DESC,id DESC LIMIT 1 OFFSET 10000"));
        QVERIFY(q.next()); const qint64 selected = q.value(0).toLongLong();
        const QString credential = service == QLatin1String("qrz") ? QStringLiteral("qrzlogbook") : service;
        QSettings().setValue(QStringLiteral("credentials/%1/stored").arg(credential), true);
        QSettings().setValue(QStringLiteral("credentials/%1/account").arg(credential), QStringLiteral("K1TEST"));
        CredentialStore credentials("test-only-large-log");
        credentials.m_secretCache.insert(credential, QStringLiteral("fixture-password"));
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost));
        int requests = 0, ticks = 0; QElapsedTimer heartbeatClock; qint64 lastTick=0, maxGap=0;
        QTimer heartbeat; heartbeat.setInterval(10);
        connect(&heartbeat, &QTimer::timeout, this, [&] { const qint64 now=heartbeatClock.elapsed(); maxGap=qMax(maxGap,now-lastTick); lastTick=now; ++ticks; });
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket* socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                socket->readAll();
                if (socket->property("answered").toBool()) return;
                socket->setProperty("answered", true); ++requests;
                QTimer::singleShot(120, socket, [&, socket] {
                    const QByteArray body = service == QLatin1String("qrz") ? QByteArray("RESULT=OK&LOGID=12")
                                                                              : QByteArray("Result: 0 out of 1 record. Duplicate");
                    socket->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size())
                                  + "\r\nConnection: close\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
            });
        });
        int refreshes = 0;
        QslController::Context ctx; ctx.db = &db; ctx.credentials = &credentials;
        QSet<qint64> refreshedIds;
        ctx.uploadStateChanged = [&](const QSet<qint64>& ids) { ++refreshes; refreshedIds = ids; };
        QslController controller(ctx);
        const QUrl endpoint(QStringLiteral("http://127.0.0.1:%1/test").arg(server.serverPort()));
        controller.m_web.setEndpoints(endpoint, endpoint);
        heartbeatClock.start(); heartbeat.start();
        QElapsedTimer prepare; prepare.start();
        QCOMPARE(controller.uploadQsos({selected, selected}, service), 1);
        const qint64 prepareMs = prepare.elapsed();
        QTRY_COMPARE_WITH_TIMEOUT(requests, 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 5000);
        maxGap=qMax(maxGap,heartbeatClock.elapsed()-lastTick);
        QVERIFY2(ticks > 0 && maxGap < 1000, qPrintable(QStringLiteral("No heartbeat or event-loop gap %1 ms").arg(maxGap)));
        QCOMPARE(refreshes, 1);
        QCOMPARE(refreshedIds, QSet<qint64>{selected});
        QCOMPARE(db.qslStatus(selected).first().sent, QStringLiteral("Y"));
        QCOMPARE(controller.uploadQsos({selected}, service), 0);
        QCOMPARE(requests, 1);
        qInfo() << service << "one selected of 20000, preparation ms" << prepareMs << "heartbeat ticks" << ticks << "max gap ms" << maxGap;
    }

    void bulkSchedulingWakesOnlyEnabledRequestedServices()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        QslController::Context ctx; ctx.db = &db;
        QslController controller(ctx);
        controller.setAutoUpload("eqsl", true);
        controller.setAutoUpload("crx", true);
        QCOMPARE(controller.enabledAutomaticServices(), (QStringList{"eqsl", "crx"}));
        controller.setAutoUpload("eqsl", false);
        controller.scheduleAutomaticServices({"eqsl", "crx", "qrz"});
        QVERIFY(controller.m_autoDelay.isActive());
        QCOMPARE(controller.m_autoServices, QSet<QString>{QStringLiteral("crx")});
        controller.cancel();
    }

    void batchStatusWriteAB()
    {
        LogDatabase db;
        QVERIFY(db.open(m_dir.filePath("lotw-batch.sqlite")));
        QList<qint64> ids;
        for (int i = 0; i < 500; ++i) {
            const auto contact = db.insertQso({{"CALL", QStringLiteral("K%1ABC").arg(i)},
                                                {"QSO_DATE", "20261121"}, {"TIME_ON", "1900"},
                                                {"BAND", "20m"}, {"MODE", "FT8"}}, "test");
            QVERIFY(contact.id > 0);
            ids.append(contact.id);
        }
        QslState received;
        received.service = "lotw";
        received.rcvd = "Y";
        received.rcvdDate = "20261121";
        QVERIFY(db.writeQslState(ids.first(), received, true));
        QslController::Context ctx;
        ctx.db = &db;
        QSet<qint64> notified;
        ctx.uploadStateChanged = [&](const auto& changed) { notified = changed; };
        QslController controller(ctx);
        QslUploadResult result;
        result.ok = true;
        result.accepted = 1;

        QElapsedTimer clock;
        clock.start();
        for (qint64 id : ids)
            QVERIFY(controller.markSent(id, "lotw", result));
        const qint64 separateUs = clock.nsecsElapsed() / 1000;
        notified.clear();
        controller.m_uploadChanges.clear();
        controller.m_accepted = 0;
        controller.m_batch = ids;

        clock.restart();
        QVERIFY(controller.saveBatchStates("lotw", result));
        const qint64 transactionUs = clock.nsecsElapsed() / 1000;
        controller.publishUploadChanges();
        QCOMPARE(notified.size(), ids.size());
        QCOMPARE(controller.m_accepted, ids.size());
        QCOMPARE(db.qslStatus(ids.first()).first().sent, QString("Y"));
        QCOMPARE(db.qslStatus(ids.first()).first().rcvd, QString("Y"));
        QCOMPARE(db.qslStatus(ids.first()).first().rcvdDate, QString("20261121"));
        qInfo() << "LoTW status A/B, 500 writes: individual commits" << separateUs
                << "us; one transaction" << transactionUs << "us";

        QslUploadResult failure;
        failure.message = "test rollback";
        notified.clear();
        controller.m_batch = {ids.first(), -1}; // second write fails its foreign key
        QVERIFY(!controller.saveBatchStates("lotw", failure));
        controller.publishUploadChanges();
        QVERIFY(notified.isEmpty());
        QCOMPARE(db.qslStatus(ids.first()).first().sent, QString("Y"));
    }

    void editorMergesConcurrentQslChanges()
    {
        AdifRecord stale{{"EQSL_QSL_SENT", "N"}, {"LOTW_QSL_RCVD", "N"},
                         {"QRZCOM_QSO_UPLOAD_STATUS", "Y"}};
        AdifRecord current{{"EQSL_QSL_SENT", "Y"}, {"EQSL_QSLSDATE", "20261118"},
                           {"LOTW_QSL_RCVD", "Y"}};
        LogDatabase::mergeUneditedQslFields(stale, current, {QStringLiteral("LOTW_QSL_RCVD")});
        QCOMPARE(stale.value("EQSL_QSL_SENT"), QStringLiteral("Y"));
        QCOMPARE(stale.value("EQSL_QSLSDATE"), QStringLiteral("20261118"));
        QCOMPARE(stale.value("LOTW_QSL_RCVD"), QStringLiteral("N"));
        QVERIFY(stale.value("QRZCOM_QSO_UPLOAD_STATUS").isEmpty());
    }

    void editedSentContactDoesNotWakeUnrelatedServices_data()
    {
        QTest::addColumn<QString>("service");
        for (const char* service : {"lotw", "qrz", "clublog", "eqsl", "crx", "hrdlog", "wavelog"})
            QTest::newRow(service) << QString::fromLatin1(service);
    }

    void editedSentContactDoesNotWakeUnrelatedServices()
    {
        QFETCH(QString, service);
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto a = db.insertQso({{"CALL", "K1AAA"}, {"QSO_DATE", "20261117"},
                                     {"TIME_ON", "1200"}, {"BAND", "20m"}, {"MODE", "FT8"}}, "test").id;
        const auto b = db.insertQso({{"CALL", "K1BBB"}, {"QSO_DATE", "20261117"},
                                     {"TIME_ON", "1201"}, {"BAND", "20m"}, {"MODE", "FT8"}}, "test").id;
        QslState state; state.service = service; state.sent = "Y";
        QVERIFY(db.setQslState(a, state));
        QVERIFY(db.qsosToUpload(service).contains(b));
        QslController::Context ctx; ctx.db = &db;
        QslController controller(ctx);
        controller.setAutoUpload(service, true);
        controller.qsoEdited(a);
        QVERIFY(!controller.m_autoDelay.isActive());
        QVERIFY(controller.m_autoServices.isEmpty());
        controller.qsoEdited(b);
        QVERIFY(controller.m_autoDelay.isActive());
        QVERIFY(controller.m_autoServices.contains(service));
        controller.cancel();
        QVERIFY(!controller.m_autoDelay.isActive());
        QVERIFY(controller.m_autoServices.isEmpty());
    }

    void eqslBadModeIsReportedAndRemainsPending()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto id = db.insertQso({{"CALL", "EG4WWA"}, {"QSO_DATE", "20260111"},
                                      {"TIME_ON", "1903"}, {"BAND", "40m"}, {"MODE", "DATA"}}, "test").id;
        QSettings().setValue("credentials/eqsl/stored", true);
        QSettings().setValue("credentials/eqsl/account", "K1TEST");
        CredentialStore credentials("test-only");
        credentials.m_secretCache.insert("eqsl", "test-password");
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost));
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket* socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [socket] {
                socket->readAll();
                if (socket->property("answered").toBool()) return;
                socket->setProperty("answered", true);
                const QByteArray body = "Warning: Y=2026 M=01 D=11 EG4WWA 40M Bad Mode: DATA Result: 0 out of 1 records added";
                socket->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
        QStringList notices;
        QslController::Context ctx; ctx.db = &db; ctx.credentials = &credentials;
        ctx.activity = [&](const QString&, const QString& message, const QString&) { notices << message; };
        QslController controller(ctx);
        controller.m_web.setEndpoints(QUrl(), QUrl(QStringLiteral("http://127.0.0.1:%1/eqsl").arg(server.serverPort())));
        QCOMPARE(controller.uploadQsos({id}, "eqsl"), 1);
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 3000);
        QCOMPARE(db.uploadPendingCount("eqsl"), 1);
        const auto state = db.qslStatus(id).first();
        QCOMPARE(state.sent, QString("N"));
        QVERIFY(state.lastError.contains("Bad Mode: DATA"));
        QVERIFY(std::any_of(notices.cbegin(), notices.cend(), [](const QString& s) { return s.contains("Bad Mode: DATA"); }));
        QVERIFY(controller.m_lastResult.value("eqsl").contains("1 rejected"));
    }

    void eqslDuplicateAndAutomaticEditAB_data()
    {
        QTest::addColumn<bool>("legacyTrigger");
        QTest::newRow("A-previous-edit-trigger") << true;
        QTest::newRow("B-filtered-edit-trigger") << false;
    }

    void eqslDuplicateAndAutomaticEditAB()
    {
        QFETCH(bool, legacyTrigger);
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto a = db.insertQso({{"CALL", "K1AAA"}, {"QSO_DATE", "20261117"},
                                     {"TIME_ON", "1200"}, {"BAND", "20m"}, {"MODE", "FT8"}}, "test").id;
        const auto b = db.insertQso({{"CALL", "K1BBB"}, {"QSO_DATE", "20261117"},
                                     {"TIME_ON", "1201"}, {"BAND", "20m"}, {"MODE", "FT8"}}, "test").id;
        QslState state; state.service = "eqsl"; state.sent = "Y";
        QVERIFY(db.setQslState(a, state));
        QSettings().setValue("credentials/eqsl/stored", true);
        QSettings().setValue("credentials/eqsl/account", "K1TEST");
        CredentialStore credentials("test-only");
        credentials.m_secretCache.insert("eqsl", "test-password");
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost));
        int requests = 0, ticks = 0;
        QTimer heartbeat; heartbeat.setInterval(5);
        connect(&heartbeat, &QTimer::timeout, this, [&] { ++ticks; }); heartbeat.start();
        QPointer<QTcpSocket> pendingResponse;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket* socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                socket->readAll();
                if (socket->property("answered").toBool()) return;
                socket->setProperty("answered", true);
                ++requests;
                pendingResponse = socket;
            });
        });
        QslController::Context ctx; ctx.db = &db; ctx.credentials = &credentials;
        QslController controller(ctx);
        controller.m_web.setEndpoints(QUrl(), QUrl(QStringLiteral("http://127.0.0.1:%1/eqsl").arg(server.serverPort())));
        controller.setAutoUpload("eqsl", true);
        controller.m_autoDelay.setInterval(1);
        if (legacyTrigger) controller.qsoLogged(a); else controller.qsoEdited(a);
        if (!legacyTrigger) {
            QTest::qWait(200);
            QCOMPARE(requests, 0);
            controller.qsoEdited(b);
        }
        QTRY_COMPARE_WITH_TIMEOUT(requests, 1, 3000);
        QVERIFY(pendingResponse);
        QVERIFY(controller.busy());

        // Keep the HTTP response pending until the UI event loop has actually
        // processed ten timer events. Counting timers across fixed qWait calls
        // is platform-dependent and does not establish responsiveness during
        // the upload itself.
        const int ticksAtRequest = ticks;
        QElapsedTimer responsiveness; responsiveness.start();
        QTRY_VERIFY_WITH_TIMEOUT(ticks >= ticksAtRequest + 10, 3000);
        QVERIFY2(responsiveness.elapsed() < 3000, "UI stopped responding during the pending eQSL upload");
        QVERIFY(controller.busy());
        QCOMPARE(requests, 1);
        const QByteArray body = "Result: 0 out of 1 record. Duplicate";
        pendingResponse->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size())
                               + "\r\nConnection: close\r\n\r\n" + body);
        pendingResponse->disconnectFromHost();
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 3000);
        QCOMPARE(db.qslStatus(b).first().sent, QStringLiteral("Y"));
        controller.qsoEdited(b);
        QTest::qWait(100);
        QCOMPARE(requests, 1);
    }


    void clubLogStatusEditResponsiveness_data()
    {
        QTest::addColumn<bool>("automatic");
        QTest::newRow("automatic-off") << false;
        QTest::newRow("automatic-on") << true;
    }

    void clubLogStatusEditResponsiveness()
    {
        QFETCH(bool, automatic);
        LogDatabase db;
        QVERIFY(db.open(m_dir.filePath(automatic ? "edit-auto.sqlite" : "edit-manual.sqlite")));
        const auto inserted = db.insertQso({{"CALL", "K1ABC"}, {"QSO_DATE", "20261117"},
                                          {"TIME_ON", "123456"}, {"BAND", "20m"}, {"MODE", "FT8"}}, "test");
        QCOMPARE(inserted.status, InsertResult::Status::Inserted);
        QslController::Context context;
        context.db = &db;
        QslController controller(context);
        controller.setAutoUpload(QStringLiteral("clublog"), automatic);
        QElapsedTimer timer;
        qint64 longest = 0;
        int ticks = 0;
        QTimer heartbeat;
        heartbeat.setInterval(10);
        connect(&heartbeat, &QTimer::timeout, this, [&ticks] { ++ticks; });
        heartbeat.start();
        for (int i = 0; i < 20; ++i) {
            timer.start();
            AdifRecord record = *db.record(inserted.id);
            record.set("CLUBLOG_QSO_UPLOAD_STATUS", i % 2 ? "N" : "Y");
            QCOMPARE(db.updateQso(inserted.id, record).status, InsertResult::Status::Inserted);
            controller.qsoLogged(inserted.id);
            longest = qMax(longest, timer.elapsed());
            QTest::qWait(20);
        }
        // Stop the delayed auto queue: this test does not send contacts.
        controller.m_autoDelay.stop();
        QCOMPARE(db.record(inserted.id)->value("CLUBLOG_QSO_UPLOAD_STATUS"), QString("N"));
        QVERIFY(ticks >= 10);
        qInfo() << "Club Log status edits; automatic" << automatic
                << "longest synchronous edit ms" << longest << "heartbeat ticks" << ticks;
    }


    void slowOperationIsCapturedOnUiThread()
    {
        auto& slow = decolog::lastSlowOp();
        slow.name.store(nullptr);
        slow.durationMs.store(0);
        {
            decolog::StartupSpan fast("fast operation");
        }
        QVERIFY(slow.name.load() == nullptr);
        {
            decolog::StartupSpan blocked("simulated QSL processing");
            QThread::msleep(320);
        }
        QVERIFY(slow.name.load() != nullptr);
        QCOMPARE(QString::fromLatin1(slow.name.load()), QStringLiteral("simulated QSL processing"));
        QVERIFY(slow.durationMs.load() >= 300);
        slow.name.store(nullptr);
        slow.durationMs.store(0);
    }

    void automaticClubLogRecheckRespectsSwitchAndCredential()
    {
        QSettings settings;
        settings.setValue(QStringLiteral("clubLogRestUpload/phase"), QStringLiteral("queued"));
        settings.setValue(QStringLiteral("credentials/clublog/stored"), true);
        settings.sync();
        CredentialStore credentials(QStringLiteral("DecoDXLog-test-unused"));
        QslController::Context context;
        context.credentials = &credentials;
        QslController controller(context);
        QVERIFY(!controller.m_clubLogRecheck.isActive());
        controller.setAutoUpload(QStringLiteral("clublog"), true);
        QVERIFY(controller.m_clubLogRecheck.isActive());
        controller.setAutoUpload(QStringLiteral("clublog"), false);
        QVERIFY(!controller.m_clubLogRecheck.isActive());
        QVERIFY(ClubLogUploadJournal(settings).pending());
        settings.setValue(QStringLiteral("credentials/clublog/stored"), false);
        settings.sync();
        controller.setAutoUpload(QStringLiteral("clublog"), true);
        QVERIFY(!controller.m_clubLogRecheck.isActive());
    }

    void clubLogDownloadRealOptIn()
    {
        if (!qEnvironmentVariableIsSet("DECODXLOG_TEST_REAL_DOWNLOAD")) QSKIP("Live download not requested");
        LogDatabase db; QVERIFY(db.open(m_dir.filePath("clublog-live-readonly.db")));
        QSettings().setValue("credentials/clublog/stored", true);
        char tokenBuffer[512] = {};
        QVERIFY(std::fgets(tokenBuffer, sizeof(tokenBuffer), stdin));
        const QString token = QString::fromUtf8(tokenBuffer).trimmed();
        std::fill(std::begin(tokenBuffer), std::end(tokenBuffer), char(0));
        QVERIFY(token.startsWith(QLatin1String("cl_")));
        CredentialStore credentials("unused-test");
        credentials.m_secretCache.insert("clublog", token);
        QslController::Context ctx; ctx.db = &db; ctx.credentials = &credentials;
        ctx.stationCallsign = [] { return QStringLiteral("9H1SR"); };
        QslController controller(ctx);
        QSignalSpy ready(&controller, &QslController::clubLogDownloadReady);
        int ticks = 0; QTimer heartbeat; heartbeat.setInterval(20);
        connect(&heartbeat, &QTimer::timeout, this, [&] { ++ticks; }); heartbeat.start();
        controller.downloadClubLog();
        QTRY_VERIFY_WITH_TIMEOUT(!controller.clubLogDownloadBusy(), 60000);
        QVERIFY2(ready.size() == 1, qPrintable(controller.clubLogDownloadStatus()));
        QVERIFY(ticks > 0);
        QFile file(ready.first().at(0).toUrl().toLocalFile()); QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray data = file.readAll();
        QVERIFY(data.toUpper().contains("<EOR>"));
        const auto document = adif::parse(data);
        QVERIFY(!document.records.isEmpty());
        for (const auto& record : document.records) {
            QVERIFY(!record.value(QStringLiteral("APP_CLUBLOG_QSOID")).isEmpty());
            QVERIFY(!record.value(QStringLiteral("STATION_CALLSIGN")).isEmpty());
        }
        const QByteArray prepared = prepareClubLogDownload(data, QStringLiteral("9H1SR")).adif;
        QVERIFY(!prepared.isEmpty());
        const ImportResult first = db.importAdif(prepared, "test");
        QVERIFY(first.inserted > 0);
        const ImportResult second = db.importAdif(prepared, "test");
        QCOMPARE(second.inserted, 0);
        QVERIFY(second.duplicates > 0);
        QVERIFY(db.qsosToUpload("clublog", 0).isEmpty());
        qInfo() << "Live ADIF isolated import:" << first.inserted << "new," << second.duplicates << "duplicates on repeat; heartbeat ticks" << ticks;
    }

    void invalidClubLogDownloadIsRejected()
    {
        QVERIFY(prepareClubLogDownload("<html>error</html>", "K1TEST").adif.isEmpty());
        QVERIFY(prepareClubLogDownload("<CALL:5>K1AAA", "K1TEST").adif.isEmpty());
        const QByteArray mismatch = "<EOH><CALL:5>K1AAA<STATION_CALLSIGN:5>K2BAD<EOR>";
        QCOMPARE(prepareClubLogDownload(mismatch, "K1TEST").error, ClubLogDownloadResult::Error::StationMismatch);
        const QByteArray invalidId = "<EOH><CALL:5>K1AAA<APP_CLUBLOG_QSOID:3>bad<EOR>";
        QCOMPARE(prepareClubLogDownload(invalidId, "K1TEST").error, ClubLogDownloadResult::Error::InvalidRemoteId);
        const QByteArray mixed = "<EOH><CALL:5>K1AAA<APP_CLUBLOG_QSOID:2>42<STATION_CALLSIGN:6>K1TEST<EOR>"
                                 "<CALL:5>K1BBB<EOR>";
        const auto prepared = prepareClubLogDownload(mixed, "K1TEST");
        QCOMPARE(prepared.missingRemoteIds, 1);
        QCOMPARE(prepared.filledStations, 1);
        const auto records = adif::parse(prepared.adif).records;
        QCOMPARE(records.size(), 2);
        QCOMPARE(records.first().value("APP_CLUBLOG_QSOID"), QString("42"));
        QCOMPARE(records.last().value("STATION_CALLSIGN"), QString("K1TEST"));
        QCOMPARE(records.last().value("CLUBLOG_QSO_UPLOAD_STATUS"), QString("Y"));
        QVERIFY(prepareClubLogDownload(mixed + "<CALL:5>K1CCC", "K1TEST").adif.isEmpty());
    }

    void clubLogDownloadAsyncAB_data()
    {
        QTest::addColumn<bool>("failure");
        QTest::newRow("A valid ADIF") << false;
        QTest::newRow("B server failure") << true;
    }
    void clubLogDownloadAsyncAB()
    {
        QFETCH(bool, failure);
        LogDatabase db;
        QVERIFY(db.open(m_dir.filePath(failure ? "download-b.db" : "download-a.db")));
        QSettings().setValue("credentials/clublog/stored", true);
        CredentialStore credentials("unused-test");
        credentials.m_secretCache.insert("clublog", "cl_download_fixture");
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost));
        QByteArray received;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket* socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, this, [&, socket] {
                received += socket->readAll();
                if (!received.contains("\r\n\r\n{}")) return;
                QTimer::singleShot(500, socket, [socket, failure] {
                    const QByteArray body = failure ? QByteArray("error") : QByteArray("<EOH><CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW<EOR>");
                    socket->write(QByteArray("HTTP/1.1 ") + (failure ? "500 Error" : "200 OK") + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
            });
        });
        QslController::Context ctx; ctx.db = &db; ctx.credentials = &credentials;
        ctx.stationCallsign = [] { return QStringLiteral("K1TEST"); };
        QslController controller(ctx);
        controller.m_downloadBase = QUrl(QStringLiteral("http://127.0.0.1:%1/api/v1/").arg(server.serverPort()));
        QSignalSpy ready(&controller, &QslController::clubLogDownloadReady);
        int ticks = 0; QTimer heartbeat; heartbeat.setInterval(10);
        connect(&heartbeat, &QTimer::timeout, this, [&] { ++ticks; }); heartbeat.start();
        QTRY_VERIFY_WITH_TIMEOUT(ticks >= 3, 3000);
        const int idleTicks = ticks;
        Q_UNUSED(idleTicks);
        ticks = 0;
        controller.downloadClubLog();
        QVERIFY(controller.clubLogDownloadBusy());
        QTRY_VERIFY_WITH_TIMEOUT(!controller.clubLogDownloadBusy(), 5000);
        QVERIFY(ticks >= 3);
        QVERIFY(received.startsWith("POST /api/v1/logs/K1TEST/adif-export "));
        QCOMPARE(ready.size(), failure ? 0 : 1);
        QCOMPARE(db.latestIds("K1AAA", 1).size(), 0);
        if (!failure) {
            QFile file(ready.first().at(0).toUrl().toLocalFile()); QVERIFY(file.open(QIODevice::ReadOnly));
            const QByteArray adif = file.readAll();
            QVERIFY(adif.contains("<CALL:5>K1AAA"));
            // A: the old validation required both optional fields on every QSO.
            const auto raw = adif::parse(adif);
            QVERIFY(raw.records.first().value("APP_CLUBLOG_QSOID").isEmpty());
            QVERIFY(raw.records.first().value("STATION_CALLSIGN").isEmpty());
            const auto oldValidatorAccepts = [](const AdifDocument& doc) {
                if (doc.records.isEmpty()) return false;
                for (const auto& record : doc.records) {
                    bool ok = false;
                    const auto id = record.value("APP_CLUBLOG_QSOID").toLongLong(&ok);
                    if (!ok || id <= 0 || record.value("STATION_CALLSIGN").trimmed().isEmpty()) return false;
                }
                return true;
            };
            QVERIFY(!oldValidatorAccepts(raw));
            // B: a download tied to the authenticated station is importable.
            const auto prepared = prepareClubLogDownload(adif, ready.first().at(1).toString());
            QCOMPARE(prepared.missingRemoteIds, 1);
            QCOMPARE(prepared.filledStations, 1);
            QVERIFY(!prepared.adif.isEmpty());
            QCOMPARE(db.importAdif(prepared.adif, "test").inserted, 1);
            const auto repeated = db.importAdif(prepared.adif, "test");
            QCOMPARE(repeated.inserted, 0);
            QCOMPARE(repeated.duplicates, 1);
            QVERIFY(db.qsosToUpload("clublog", 0).isEmpty());
        }
    }

    void lotwInterruptedProcessChild()
    {
#ifndef Q_OS_UNIX
        QSKIP("POSIX fake process fixture");
#endif
        const QString root=qEnvironmentVariable("DECOLOG_LOTW_CHILD_ROOT"); if (root.isEmpty()) QSKIP("Child fixture only");
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,root); QSettings().clear();
        LogDatabase db; QVERIFY(db.open(QDir(root).filePath("log.sqlite"))); QVERIFY(db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0);
        QslController::Context ctx; ctx.db=&db; ctx.tqslCertificateCheck=[] { return true; }; QslController controller(ctx);
        controller.m_tqsl.setProgram(QDir(root).filePath("fake-tqsl")); controller.setAutoUpload("lotw",true); controller.uploadPending("lotw",0);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(QDir(root).filePath("started")),5000);
        std::fprintf(stdout,"LOTW_CHILD_READY\n"); std::fflush(stdout);
        for (;;) QTest::qWait(1000);
    }
    void lotwCheckpointSurvivesAbruptControllerProcessExit()
    {
#ifndef Q_OS_UNIX
        QSKIP("POSIX fake process fixture");
#endif
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString root=dir.path(), script=dir.filePath("fake-tqsl"), started=dir.filePath("started"), ended=dir.filePath("ended");
        QFile f(script); QVERIFY(f.open(QIODevice::WriteOnly)); f.write("#!/bin/sh\necho start >> "+QFile::encodeName(started)+"\nread ignored || true\ntouch "+QFile::encodeName(ended)+"\n"); f.close(); QVERIFY(f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
        QProcess child; auto env=QProcessEnvironment::systemEnvironment(); env.insert("DECOLOG_LOTW_CHILD_ROOT",root); child.setProcessEnvironment(env); child.setProcessChannelMode(QProcess::MergedChannels);
        child.start(QCoreApplication::applicationFilePath(),{"lotwInterruptedProcessChild"}); QVERIFY(child.waitForStarted(5000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("LOTW_CHILD_READY") && timer.elapsed()<10000 && child.state()!=QProcess::NotRunning) { child.waitForReadyRead(100); output+=child.readAll(); }
        const bool ready=output.contains("LOTW_CHILD_READY"); if (!ready) { child.kill(); child.waitForFinished(5000); } QVERIFY2(ready,output.constData());
        struct RestoreSettingsPath { QString path; ~RestoreSettingsPath() { QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,path); } } restore{m_dir.path()};
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,root); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        QslController::Context ctx; ctx.db=&db; ctx.tqslCertificateCheck=[] { return true; };
        { QslController concurrent(ctx); const auto pending=concurrent.lotwPendingInfo(); QVERIFY(pending.value("pending").toBool());
          QVERIFY(!concurrent.acknowledgeLotwPending(pending.value("nonce").toString())); QVERIFY(concurrent.lotwPendingInfo().value("pending").toBool()); }
        child.kill(); QVERIFY(child.waitForFinished(5000)); QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(ended),5000);
        QslController restarted(ctx); restarted.m_tqsl.setProgram(script);
        const auto checkpoint=restarted.lotwPendingInfo(); QVERIFY(checkpoint.value("pending").toBool()); QCOMPARE(checkpoint.value("count").toInt(),1); QVERIFY(!restarted.autoUpload("lotw"));
        QVERIFY(!restarted.acknowledgeLotwPending("wrong"));
        restarted.setAutoUpload("lotw",true); QVERIFY(restarted.autoUpload("lotw"));
        QVERIFY(!restarted.lotwPendingInfo().value("pending").toBool());
        QCOMPARE(db.qsosToUpload("lotw",0).size(),1);
    }

    void lotwSuccessfulProcessDoesNotMarkEditedQsoSent()
    {
#ifdef Q_OS_WIN
        QSKIP("POSIX fake process fixture");
#endif
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString script=dir.filePath("fake-tqsl"), ready=dir.filePath("ready"), release=dir.filePath("release");
        QFile file(script); QVERIFY(file.open(QIODevice::WriteOnly)); file.write("#!/bin/sh\ntouch "+QFile::encodeName(ready)+"\nwhile [ ! -e "+QFile::encodeName(release)+" ]; do sleep 0.05; done\nexit 0\n"); file.close(); QVERIFY(file.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
        const QString path=dir.filePath("log.sqlite"); LogDatabase db,other; QVERIFY(db.open(path)); QVERIFY(other.open(path));
        const auto qso=db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QslController::Context ctx; ctx.db=&db; ctx.tqslCertificateCheck=[] { return true; }; QslController controller(ctx); controller.m_tqsl.setProgram(script); controller.setAutoUpload("lotw",true); controller.uploadPending("lotw",0);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(ready),5000); auto changed=other.record(qso.id); QVERIFY(changed); changed->set("COMMENT","edited after export"); QVERIFY(other.updateQso(qso.id,*changed).status==InsertResult::Status::Inserted);
        QFile gate(release); QVERIFY(gate.open(QIODevice::WriteOnly)); gate.close(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
        QVERIFY(controller.lotwPendingInfo().value("pending").toBool()); QVERIFY(!controller.autoUpload("lotw")); QCOMPARE(db.qsosToUpload("lotw",0).size(),1); QCOMPARE(db.record(qso.id)->value("COMMENT"),QString("edited after export"));
    }

    void lotwSuccessDoesNotOverwriteConcurrentQslChange()
    {
#ifdef Q_OS_WIN
        QSKIP("POSIX fake process fixture");
#endif
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString script=dir.filePath("fake-tqsl"), ready=dir.filePath("ready"), release=dir.filePath("release");
        QFile file(script); QVERIFY(file.open(QIODevice::WriteOnly)); file.write("#!/bin/sh\ntouch "+QFile::encodeName(ready)+"\nwhile [ ! -e "+QFile::encodeName(release)+" ]; do sleep 0.05; done\nexit 0\n"); file.close(); QVERIFY(file.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
        const QString path=dir.filePath("log.sqlite"); LogDatabase db,other; QVERIFY(db.open(path)); QVERIFY(other.open(path));
        const auto qso=db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QslController::Context ctx; ctx.db=&db; ctx.tqslCertificateCheck=[] { return true; }; QslController controller(ctx); controller.m_tqsl.setProgram(script); controller.setAutoUpload("lotw",true); controller.uploadPending("lotw",0);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(ready),5000); QslState edited; edited.service="lotw"; edited.sent="N"; edited.lastError="operator review"; QVERIFY(other.setQslState(qso.id,edited));
        QFile gate(release); QVERIFY(gate.open(QIODevice::WriteOnly)); gate.close(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
        QVERIFY(controller.lotwPendingInfo().value("pending").toBool()); QVERIFY(!controller.autoUpload("lotw")); QCOMPARE(db.qsosToUpload("lotw",0).size(),1);
        QSqlQuery check(db.connection()); QVERIFY(check.exec("SELECT last_error FROM qsl_status WHERE service='lotw'")); QVERIFY(check.next()); QCOMPARE(check.value(0).toString(),QString("operator review"));
    }

    void lotwSuccessAfterLogSwitchDoesNotTouchNewLog()
    {
#ifdef Q_OS_WIN
        QSKIP("POSIX fake process fixture");
#endif
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString script=dir.filePath("fake-tqsl"), ready=dir.filePath("ready"), release=dir.filePath("release");
        QFile file(script); QVERIFY(file.open(QIODevice::WriteOnly)); file.write("#!/bin/sh\ntouch "+QFile::encodeName(ready)+"\nwhile [ ! -e "+QFile::encodeName(release)+" ]; do sleep 0.05; done\nexit 0\n"); file.close(); QVERIFY(file.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
        const QString first=dir.filePath("first.sqlite"), second=dir.filePath("second.sqlite"); LogDatabase db; QVERIFY(db.open(first));
        const auto one=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(one.id>0);
        { LogDatabase other; QVERIFY(other.open(second)); QVERIFY(other.insertQso({{"CALL","K1BBB"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0); }
        QslController::Context ctx; ctx.db=&db; ctx.tqslCertificateCheck=[] { return true; }; QslController controller(ctx); controller.m_tqsl.setProgram(script); controller.uploadPending("lotw",0);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(ready),5000); const auto checkpoint=controller.lotwPendingInfo(); db.close(); QVERIFY(db.open(second));
        QFile gate(release); QVERIFY(gate.open(QIODevice::WriteOnly)); gate.close(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
        QVERIFY(controller.lotwPendingInfo().value("pending").toBool()); QCOMPARE(db.record(1)->value("CALL"),QString("K1BBB")); QCOMPARE(db.qsosToUpload("lotw",0).size(),1);
        QVERIFY(!controller.acknowledgeLotwPending(checkpoint.value("nonce").toString())); db.close(); QVERIFY(db.open(first)); QCOMPARE(db.qsosToUpload("lotw",0).size(),1);
        QVERIFY(controller.acknowledgeLotwPending(checkpoint.value("nonce").toString()));
    }
    void malformedLotwCheckpointFailsClosed()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        QVERIFY(db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0);
        QSettings settings; settings.setValue("lotwPendingUpload/checkpoint",QByteArray("not-json")); settings.setValue("qsl/auto/lotw",true); settings.sync();
        QslController::Context ctx; ctx.db=&db; QslController controller(ctx); QVERIFY(!controller.autoUpload("lotw")); QVERIFY(controller.lotwPendingInfo().value("pending").toBool());
        controller.uploadPending("lotw",0); QVERIFY(!controller.busy()); QVERIFY(!controller.acknowledgeLotwPending("anything")); QVERIFY(QSettings().contains("lotwPendingUpload/checkpoint")); QCOMPARE(db.qsosToUpload("lotw",0).size(),1);
    }

    void lotwAmbiguousQsoDoesNotLaunchTqsl()
    {
#ifdef Q_OS_WIN
        QSKIP("POSIX fake process fixture");
#endif
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString script=dir.filePath("fake-tqsl"), ready=dir.filePath("ready");
        QFile f(script); QVERIFY(f.open(QIODevice::WriteOnly)); f.write("#!/bin/sh\ntouch "+QFile::encodeName(ready)+"\nexit 0\n"); f.close(); QVERIFY(f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
        LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite"))); const auto qso=db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra=json_object('QSL_VIA','A','qsl_via','B')"));
        QslController::Context ctx; ctx.db=&db; ctx.tqslCertificateCheck=[] { return true; }; QslController controller(ctx); controller.m_tqsl.setProgram(script);
        controller.uploadPending("lotw",0); QVERIFY(!controller.busy()); QVERIFY(!QFile::exists(ready)); QVERIFY(!controller.lotwPendingInfo().value("pending").toBool());
        QVERIFY(q.exec("UPDATE qso SET adif_extra=json_object('QSL_VIA','A')")); controller.uploadPending("lotw",0);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(ready),5000); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
    }

    void lotwCheckpointLockFailurePreventsLaunch()
    {
#ifdef Q_OS_WIN
        QSKIP("POSIX fake process fixture");
#endif
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString script=dir.filePath("fake-tqsl"), ready=dir.filePath("ready"); QFile f(script);
        QVERIFY(f.open(QIODevice::WriteOnly)); f.write("#!/bin/sh\ntouch "+QFile::encodeName(ready)+"\n"); f.close(); QVERIFY(f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
        LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite"))); QVERIFY(db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0);
        QslController::Context ctx; ctx.db=&db; ctx.tqslCertificateCheck=[] { return true; }; QslController controller(ctx); controller.m_tqsl.setProgram(script); controller.setAutoUpload("lotw",true);
        QSettings settings; QLockFile lock(settings.fileName()+QStringLiteral(".lotw-submit.lock")); QVERIFY(lock.tryLock(0)); controller.uploadPending("lotw",0);
        QVERIFY(!controller.busy()); QVERIFY(!controller.autoUpload("lotw")); QVERIFY(!QFile::exists(ready)); QCOMPARE(db.qsosToUpload("lotw",0).size(),1);
    }

    void lotwCheckpointTracksSuccessAndUncertainBatch()
    {
#ifdef Q_OS_WIN
        QSKIP("POSIX fake process fixture");
#endif
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString script=dir.filePath("fake-tqsl"), ready=dir.filePath("ready");
        QFile executable(script); QVERIFY(executable.open(QIODevice::WriteOnly)); executable.write("#!/bin/sh\ntouch "+QFile::encodeName(ready)+"\nexec sleep 30\n"); executable.close(); QVERIFY(executable.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
        LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite"))); const auto qso=db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"COMMENT","DO_NOT_LOG_PRIVATE_DATA"}},"fixture"); QVERIFY(qso.id>0);
        QslController::Context ctx; ctx.db=&db; ctx.tqslCertificateCheck=[] { return true; }; ctx.stationLocation=[] { return QStringLiteral("synthetic station"); };
        { QslController controller(ctx); controller.m_tqsl.setProgram(script); controller.setAutoUpload("lotw",true); controller.uploadPending("lotw",0);
          QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(ready),5000); const QVariantMap pending=controller.lotwPendingInfo(); QVERIFY(!QSettings().value("lotwPendingUpload/checkpoint").toByteArray().contains("DO_NOT_LOG_PRIVATE_DATA")); QVERIFY(pending.value("pending").toBool()); QCOMPARE(pending.value("count").toInt(),1);
          QCOMPARE(pending.value("logIdentity").toString(),db.identity()); QCOMPARE(pending.value("location").toString(),QString("synthetic station"));
          { LogDatabase secondDb; QVERIFY(secondDb.open(db.path())); QslController::Context secondCtx; secondCtx.db=&secondDb; QslController secondController(secondCtx);
            QVERIFY(!secondController.acknowledgeLotwPending(pending.value("nonce").toString())); QVERIFY(secondController.lotwPendingInfo().value("pending").toBool()); }
          QFile transmitted(controller.m_adifFile); QVERIFY(transmitted.open(QIODevice::ReadOnly));
          QCOMPARE(QString::fromLatin1(QCryptographicHash::hash(transmitted.readAll(),QCryptographicHash::Sha256).toHex()),pending.value("sha256").toString()); transmitted.close();
          const auto contacts=pending.value("contacts").toList(); QCOMPARE(contacts.size(),1); QCOMPARE(contacts.first().toMap().value("call").toString(),QString("K1ABC")); QCOMPARE(contacts.first().toMap().value("band").toString(),QString("20m")); QVERIFY(!controller.acknowledgeLotwPending(pending.value("nonce").toString()));
          controller.cancel(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000); QVERIFY(controller.lotwPendingInfo().value("pending").toBool()); QVERIFY(!controller.autoUpload("lotw")); QCOMPARE(db.qsosToUpload("lotw",0).size(),1); }
        { QslController restarted(ctx); const auto pending=restarted.lotwPendingInfo(); QVERIFY(pending.value("pending").toBool()); QVERIFY(!restarted.acknowledgeLotwPending("wrong"));
          QVERIFY(restarted.acknowledgeLotwPending(pending.value("nonce").toString())); QVERIFY(!restarted.lotwPendingInfo().value("pending").toBool()); QCOMPARE(db.qsosToUpload("lotw",0).size(),1); }
        QVERIFY(executable.open(QIODevice::WriteOnly|QIODevice::Truncate)); executable.write("#!/bin/sh\nexit 0\n"); executable.close();
        { QslController controller(ctx); controller.m_tqsl.setProgram(script); controller.uploadPending("lotw",0); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
          QVERIFY(!controller.lotwPendingInfo().value("pending").toBool()); QVERIFY(db.qsosToUpload("lotw",0).isEmpty()); }
    }

    void lotwPendingCheckpointBlocksAutomaticAndManualSends()
    {
#ifdef Q_OS_WIN
        QSKIP("POSIX fake process fixture");
#endif
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString script=dir.filePath("fake-tqsl"), started=dir.filePath("started");
        QFile file(script); QVERIFY(file.open(QIODevice::WriteOnly)); file.write("#!/bin/sh\ntouch "+QFile::encodeName(started)+"\nexec sleep 30\n"); file.close(); QVERIFY(file.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
        LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite"))); const auto qso=db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QJsonObject checkpoint{{"version",1},{"nonce","synthetic-nonce"},{"logIdentity",db.identity()},{"logPath",db.path()},{"location","test"},{"sha256",QString(64,'a')},{"contacts",QJsonArray{QJsonObject{{"id",QString::number(qso.id)},{"uuid",db.meta(qso.id)->uuid},{"revision",1}}}}};
        QSettings settings; settings.setValue("lotwPendingUpload/checkpoint",QString::fromUtf8(QJsonDocument(checkpoint).toJson(QJsonDocument::Compact))); settings.setValue("qsl/auto/lotw",true); settings.sync();
        QslController::Context ctx; ctx.db=&db; ctx.tqslCertificateCheck=[] { return true; }; QslController controller(ctx); controller.m_tqsl.setProgram(script); QVERIFY(!controller.autoUpload("lotw")); controller.setAutoUpload("lotw",true);
        QVERIFY(controller.autoUpload("lotw")); QVERIFY(!controller.lotwPendingInfo().value("pending").toBool());
        controller.uploadPending("lotw",0); QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(started),5000);
        QVERIFY(controller.m_tqsl.busy()); controller.cancel(); QTRY_VERIFY_WITH_TIMEOUT(!controller.m_tqsl.busy(),5000);
        QCOMPARE(db.qsosToUpload("lotw",0).size(),1);
    }

    void tqslCrashPausesAutomaticUploadAndPersistsPause()
    {
#ifdef Q_OS_WIN
        QSKIP("POSIX fake process fixture");
#endif
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString script=dir.filePath("fake-tqsl"), adif=dir.filePath("batch.adi");
        QFile file(script); QVERIFY(file.open(QIODevice::WriteOnly)); file.write("#!/bin/sh\nkill -SEGV $$\n"); file.close(); QVERIFY(file.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
        QFile input(adif); QVERIFY(input.open(QIODevice::WriteOnly)); input.write("fixture"); input.close();
        LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite"))); const auto qso=db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QslController::Context ctx; ctx.db=&db; ctx.tqslCertificateCheck=[] { return true; };
        { QslController controller(ctx); controller.m_tqsl.setProgram(script); controller.setAutoUpload("lotw",true); controller.m_busyService="lotw"; controller.m_batchMode=true; controller.m_batch={qso.id}; controller.m_adifFile=adif;
          QSignalSpy done(&controller.m_tqsl,&TqslUploader::finished); controller.m_tqsl.upload(adif,{},1); QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,5000); QTest::qWait(100); QCOMPARE(done.size(),1);
          QVERIFY(!controller.busy()); QVERIFY(!controller.autoUpload("lotw")); QVERIFY(!QFile::exists(adif)); QCOMPARE(db.qsosToUpload("lotw",0).size(),1); }
        QslController restarted(ctx); QVERIFY(!restarted.autoUpload("lotw")); QCOMPARE(db.qsoCount(),qint64(1));
    }

    void cancellingRunningTqslPausesAutomaticUploadAndKeepsBatchUntilExit()
    {
#ifdef Q_OS_WIN
        QSKIP("POSIX fake process fixture");
#endif
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString script=dir.filePath("fake-tqsl"), ready=dir.filePath("ready"), adif=dir.filePath("batch.adi");
        QFile file(script); QVERIFY(file.open(QIODevice::WriteOnly)); file.write("#!/bin/sh\ntouch "+QFile::encodeName(ready)+"\nexec sleep 30\n"); file.close(); QVERIFY(file.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
        QFile input(adif); QVERIFY(input.open(QIODevice::WriteOnly)); input.write("fixture"); input.close();
        LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite"))); const auto qso=db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QslController::Context ctx; ctx.db=&db; ctx.tqslCertificateCheck=[] { return true; }; QStringList notices; ctx.activity=[&](const QString&,const QString& text,const QString&) { notices << text; };
        { QslController controller(ctx); controller.m_tqsl.setProgram(script); controller.setAutoUpload("lotw",true); controller.m_busyService="lotw"; controller.m_batchMode=true; controller.m_batch={qso.id}; controller.m_adifFile=adif;
          controller.m_tqsl.upload(adif,{},1); QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(ready),5000); QVERIFY(controller.m_tqsl.busy()); controller.cancel();
          QVERIFY(!controller.autoUpload("lotw")); QVERIFY(controller.busy()); QCOMPARE(controller.m_batch.size(),1); QVERIFY(QFile::exists(adif));
          QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000); QVERIFY(!QFile::exists(adif)); QVERIFY(!controller.autoUpload("lotw")); QVERIFY(!notices.filter("LoTW").isEmpty());
          QCOMPARE(db.qsosToUpload("lotw",0).size(),1); }
        QslController restarted(ctx); QVERIFY(!restarted.autoUpload("lotw")); QCOMPARE(db.qsoCount(),qint64(1));
    }

    void serverErrorDoesNotScheduleAnotherAutomaticRecheck()
    {
        QSettings settings;
        settings.setValue(QStringLiteral("clubLogRestUpload/phase"), QStringLiteral("queued"));
        settings.setValue(QStringLiteral("credentials/clublog/stored"), true);
        settings.sync();
        CredentialStore credentials(QStringLiteral("DecoDXLog-test-unused"));
        QslController::Context context;
        context.credentials = &credentials;
        QslController controller(context);
        controller.setAutoUpload(QStringLiteral("clublog"), true);
        controller.m_clubLogRecheck.stop(); // The timer has just fired.
        controller.m_busyService = QStringLiteral("clublog");
        QslUploadResult failure;
        failure.httpStatus = 500;
        failure.requiresReconciliation = true;
        controller.finishBatch(failure);
        QVERIFY(!controller.m_clubLogRecheck.isActive());
        QVERIFY(ClubLogUploadJournal(settings).pending());
    }

    void misplacedPersonalTokenIsRemovedFromLegacySettings()
    {
        QSettings settings;
        settings.setValue(QStringLiteral("qsl/clubLogApiKey"), QStringLiteral("cl_synthetic_fixture"));
        settings.sync();
        QslController controller({nullptr});
        QVERIFY(controller.clubLogApiKey().isEmpty());
        QSettings after;
        QVERIFY(!after.contains(QStringLiteral("qsl/clubLogApiKey")));
        QFile file(after.fileName());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(!file.readAll().contains("cl_synthetic_fixture"));
    }

    void migrationDoesNotReplaceAnExistingSecureCredential()
    {
        QSettings settings;
        settings.setValue(QStringLiteral("qsl/clubLogApiKey"), QStringLiteral("cl_stale_fixture"));
        settings.setValue(QStringLiteral("credentials/clublog/stored"), true);
        settings.sync();
        CredentialStore credentials(QStringLiteral("DecoDXLog-test-unused"));
        QslController::Context context;
        context.credentials = &credentials;
        QslController controller(context);
        QVERIFY(controller.clubLogApiKey().isEmpty());
        QVERIFY(credentials.hasSecret(QStringLiteral("clublog")));
        QSettings after;
        QVERIFY(!after.contains(QStringLiteral("qsl/clubLogApiKey")));
        QVERIFY(!after.value(QStringLiteral("credentials/clublog/replacementPending")).toBool());
    }

    void directOqrsRequestsNeverChangeQslConfirmation()
    {
        LogDatabase db;
        QVERIFY(db.open(m_dir.filePath(QStringLiteral("oqrs-display.db"))));
        QCOMPARE(db.importAdif("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>").inserted, 1);
        const qint64 id = db.latestIds(QStringLiteral("K1AAA"), 1).first();
        QString station = QStringLiteral("K1TEST");
        QslController::Context context;
        context.db = &db;
        context.stationCallsign = [&station] { return station; };
        QslController controller(context);
        controller.m_oqrsCall = station;
        controller.m_oqrsRequestGeneration = controller.m_oqrsGeneration;
        const QVariantList rows{QVariantMap{{"dxcall", "K1AAA"}, {"band", "20"}, {"mode", "CW"}}};
        controller.m_oqrs.finished(true, rows, {});
        QCOMPARE(controller.clubLogOqrsRequests().size(), 1);
        QVERIFY(controller.clubLogOqrsStatus().contains(QStringLiteral("not QSL confirmations")));
        QVERIFY(db.qslStatus(id).isEmpty());
        controller.m_oqrs.finished(false, {}, QStringLiteral("network error"));
        QCOMPARE(controller.clubLogOqrsRequests().size(), 1);
        QCOMPARE(controller.clubLogOqrsStatus(), QStringLiteral("network error"));
        station = QStringLiteral("K1OTHER");
        QVERIFY(controller.clubLogOqrsRequests().isEmpty());
        QVERIFY(controller.clubLogOqrsStatus().contains(QStringLiteral("Station changed")));
        QVERIFY(db.qslStatus(id).isEmpty());
    }

    void clubLogFinalResultsRetainCheckpointOnStatusReadFailure()
    {
#ifndef Q_OS_MACOS
        QSKIP("Native authorizer fixture requires the verified system SQLite driver on macOS");
#endif
        if (!qEnvironmentVariableIsSet("DECOLOG_TEST_SYSTEM_SQLITE_AUTHORIZER")) QSKIP("System SQLite authorizer test is opt-in");
        LogDatabase db; QVERIFY(db.open(m_dir.filePath("clublog-status-failure.sqlite")));
        const QByteArray adi="<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<APP_CLUBLOG_QSOID:3>101<EOR>"
                             "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1100<BAND:3>20m<MODE:2>CW<APP_CLUBLOG_QSOID:3>102<EOR>";
        QCOMPARE(db.importAdif(adi).inserted,2); const auto a=db.latestIds("K1AAA",1).first(), b=db.latestIds("K1BBB",1).first();
        QslState state; state.service="clublog"; state.sent="N"; state.remoteId="101"; QVERIFY(db.setQslState(a,state)); state.remoteId="102"; QVERIFY(db.setQslState(b,state));
        QSettings settings; ClubLogUploadJournal journal(settings); QVERIFY(journal.begin(db.path(),"K1TEST",{QString::number(a),QString::number(b)},ClubLogUploadJournal::recordsFingerprint(db.exportAdif(QList<qint64>{a,b}),2))); QVERIFY(journal.queued("123",journal.nonce()));
        QslController controller({&db}); controller.m_web.setClubLogRestBatchBaseUrl(QUrl("http://127.0.0.1:9/api/")); controller.m_batch={a,b}; controller.m_batchMode=true; controller.m_busyService="clublog";
        controller.m_clubLogRestStage="polling"; controller.m_clubLogRestJournalThisRun=true; controller.m_clubLogJournalNonce=journal.nonce();
        QLibrary sqlite(QStringLiteral("sqlite3")); using Authorizer=int(*)(void*,int,const char*,const char*,const char*,const char*); using SetAuthorizer=int(*)(void*,Authorizer,void*);
        const auto setAuthorizer=reinterpret_cast<SetAuthorizer>(sqlite.resolve("sqlite3_set_authorizer")); QVariant handle=db.connection().driver()->handle();
        if (!setAuthorizer || QByteArray(handle.typeName())!="sqlite3*" || !handle.data()) QSKIP("SQLite native authorizer unavailable"); void* nativeDb=*static_cast<void**>(handle.data()); QVERIFY(nativeDb);
        const auto deny=+[](void*,int action,const char* table,const char* column,const char*,const char*) { return action==20 && table && column && std::strcmp(table,"qsl_status")==0 && std::strcmp(column,"last_error")==0 ? 1 : 0; };
        QslUploadResult result; result.requiresReconciliation=true; result.clubLogBatchRecords={QVariantMap{{"qsoid",102},{"status","duplicate"}},QVariantMap{{"qsoid",101},{"status","created"}}};
        QCOMPARE(setAuthorizer(nativeDb,deny,nullptr),0); controller.m_web.finished(result); QCOMPARE(setAuthorizer(nativeDb,nullptr,nullptr),0);
        QVERIFY(!controller.busy()); QSettings after; QVERIFY(ClubLogUploadJournal(after).pending());
        QCOMPARE(db.qslStatus(a).first().sent,QString("N")); QCOMPARE(db.qslStatus(b).first().sent,QString("N")); QCOMPARE(db.qslStatus(a).first().remoteId,QString("101")); QCOMPARE(db.qslStatus(b).first().remoteId,QString("102"));
    }
    void clubLogTransactionRechecksLocalRemoteIds()
    {
#ifndef Q_OS_MACOS
        QSKIP("Native authorizer fixture requires the verified system SQLite driver on macOS");
#endif
        if (!qEnvironmentVariableIsSet("DECOLOG_TEST_SYSTEM_SQLITE_AUTHORIZER")) QSKIP("System SQLite authorizer test is opt-in");
        LogDatabase db; QVERIFY(db.open(m_dir.filePath("clublog-status-transaction.sqlite")));
        const QByteArray adi="<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>";
        QCOMPARE(db.importAdif(adi).inserted,1); const auto id=db.latestIds("K1AAA",1).first(); QslState state; state.service="clublog"; state.sent="N"; state.remoteId="101"; QVERIFY(db.setQslState(id,state));
        QSettings settings; ClubLogUploadJournal journal(settings); QVERIFY(journal.begin(db.path(),"K1TEST",{QString::number(id)},ClubLogUploadJournal::recordsFingerprint(db.exportAdif(QList<qint64>{id}),1))); QVERIFY(journal.queued("123",journal.nonce()));
        QslController controller({&db}); controller.m_batch={id}; controller.m_batchMode=true; controller.m_busyService="clublog"; controller.m_clubLogJournalNonce=journal.nonce();
        const QHash<qint64,QString> identities{{id,"101"}}; const QVariantList rows{QVariantMap{{"qsoid",101},{"status","duplicate"}}};
        state.remoteId="999"; QVERIFY(db.setQslState(id,state)); QVERIFY(!controller.reconcileClubLogBatch(identities,rows)); QCOMPARE(db.qslStatus(id).first().remoteId,QString("999")); QVERIFY(ClubLogUploadJournal(settings).pending());
        state.remoteId="101"; QVERIFY(db.setQslState(id,state)); QLibrary sqlite(QStringLiteral("sqlite3")); using Authorizer=int(*)(void*,int,const char*,const char*,const char*,const char*); using SetAuthorizer=int(*)(void*,Authorizer,void*);
        const auto setAuthorizer=reinterpret_cast<SetAuthorizer>(sqlite.resolve("sqlite3_set_authorizer")); QVariant handle=db.connection().driver()->handle();
        if (!setAuthorizer || QByteArray(handle.typeName())!="sqlite3*" || !handle.data()) QSKIP("SQLite native authorizer unavailable"); void* nativeDb=*static_cast<void**>(handle.data()); QVERIFY(nativeDb);
        const auto deny=+[](void*,int action,const char* table,const char* column,const char*,const char*) { return action==20 && table && column && std::strcmp(table,"qsl_status")==0 && std::strcmp(column,"last_error")==0 ? 1 : 0; };
        QCOMPARE(setAuthorizer(nativeDb,deny,nullptr),0); const bool saved=controller.reconcileClubLogBatch(identities,rows); QCOMPARE(setAuthorizer(nativeDb,nullptr,nullptr),0);
        QVERIFY(!saved); QVERIFY(ClubLogUploadJournal(settings).pending()); QCOMPARE(db.qslStatus(id).first().sent,QString("N"));
        QVERIFY(controller.reconcileClubLogBatch(identities,rows)); QVERIFY(!ClubLogUploadJournal(settings).pending()); QCOMPARE(db.qslStatus(id).first().sent,QString("Y"));
    }
    void clubLogFullReconciliationRejectsChangedContact()
    {
        LogDatabase db; QVERIFY(db.open(m_dir.filePath("clublog-reconcile-changed.sqlite")));
        QCOMPARE(db.importAdif("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>").inserted,1);
        const auto id=db.latestIds("K1AAA",1).first();
        QSettings settings; ClubLogUploadJournal journal(settings);
        QVERIFY(journal.begin(db.path(),"K1TEST",{QString::number(id)},ClubLogUploadJournal::recordsFingerprint(db.exportAdif(QList<qint64>{id}),1)));
        QVERIFY(journal.queued("123",journal.nonce()));
        QslController controller({&db}); controller.m_batch={id}; controller.m_batchMode=true;
        controller.m_busyService="clublog"; controller.m_clubLogJournalNonce=journal.nonce();
        const QHash<qint64,QString> identities{{id,"101"}};
        const QVariantList rows{QVariantMap{{"qsoid",101},{"status","duplicate"}}};
        QSqlQuery edit(db.connection()); QVERIFY(edit.exec("UPDATE qso SET comment='changed' WHERE id="+QString::number(id)));
        QVERIFY(!controller.reconcileClubLogBatch(identities,rows));
        QVERIFY(db.qslStatus(id).isEmpty()); QVERIFY(ClubLogUploadJournal(settings).pending());
        QVERIFY(edit.exec("UPDATE qso SET comment='' WHERE id="+QString::number(id)));
        QVERIFY(controller.reconcileClubLogBatch(identities,rows));
        QCOMPARE(db.qslStatus(id).first().sent,QString("Y")); QVERIFY(!ClubLogUploadJournal(settings).pending());
    }
    void clubLogSingleUploadRetainsCheckpointWhenQsoChanges()
    {
        for (bool change : {false,true}) {
            LogDatabase db; QVERIFY(db.open(m_dir.filePath(change ? "single-changed.sqlite" : "single-unchanged.sqlite")));
            QCOMPARE(db.importAdif("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>").inserted,1);
            const auto id=db.latestIds("K1AAA",1).first(); QSettings settings; ClubLogUploadJournal journal(settings);
            QVERIFY(journal.begin(db.path(),"K1TEST",{QString::number(id)},ClubLogUploadJournal::recordsFingerprint(db.exportAdif(QList<qint64>{id}),1)));
            QslController controller({&db}); controller.m_batch={id}; controller.m_batchMode=true; controller.m_busyService="clublog";
            controller.m_clubLogRestJournalThisRun=true; controller.m_clubLogJournalNonce=journal.nonce();
            if (change) { QSqlQuery edit(db.connection()); QVERIFY(edit.exec("UPDATE qso SET comment='changed' WHERE id="+QString::number(id))); }
            QslUploadResult result; result.ok=true; result.accepted=1; result.remoteId="101"; controller.finishBatch(result);
            QSettings after; ClubLogUploadJournal pending(after);
            QCOMPARE(pending.pending(),change);
            const auto states=db.qslStatus(id);
            if (change) { QVERIFY(states.isEmpty()); QVERIFY(controller.m_lastResult.value("clublog").contains("could not save"));
                          QVERIFY(pending.clearAfterReconciliation(pending.nonce())); }
            else { QCOMPARE(states.size(),1); QCOMPARE(states.first().sent,QString("Y")); }
        }
    }
    void finishedResultsUpdateOnlyTheirOwnContacts_data() {
        QTest::addColumn<int>("scenario");
        QTest::newRow("identified, reverse order") << 0;
        QTest::newRow("duplicate remote identity") << 1;
        QTest::newRow("database write fails after first record") << 2;
        QTest::newRow("one rejected contact identified by elimination") << 3;
        QTest::newRow("two rejections with unmatched reasons") << 4;
    }
    void finishedResultsUpdateOnlyTheirOwnContacts() {
        QFETCH(int, scenario);
        const bool ambiguous = scenario == 1;
        LogDatabase db;
        QVERIFY(db.open(m_dir.filePath(QStringLiteral("scenario-%1.db").arg(scenario))));
        const QByteArray adi = "<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<APP_CLUBLOG_QSOID:3>101<EOR>"
                               "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1100<BAND:3>20m<MODE:2>CW<APP_CLUBLOG_QSOID:3>102<EOR>";
        QCOMPARE(db.importAdif(adi).inserted, 2);
        const auto a = db.latestIds("K1AAA", 1).first();
        const auto b = db.latestIds("K1BBB", 1).first();
        if (scenario == 2) {
            QSqlQuery trigger(db.connection());
            QVERIFY(trigger.exec(QStringLiteral("CREATE TRIGGER fail_second BEFORE INSERT ON qsl_status "
                "WHEN NEW.qso_id = %1 BEGIN SELECT RAISE(ABORT, 'test failure'); END").arg(b)));
        }
        QSettings settings;
        ClubLogUploadJournal journal(settings);
        QVERIFY(journal.begin(db.path(), "K1TEST", {QString::number(a), QString::number(b)},
                              ClubLogUploadJournal::recordsFingerprint(db.exportAdif(QList<qint64>{a, b}), 2)));
        QVERIFY(journal.queued("123", journal.nonce()));
        QslController controller({&db});
        controller.m_batch = {a, b};
        controller.m_batchMode = true;
        controller.m_busyService = "clublog";
        controller.m_clubLogRestStage = "polling";
        controller.m_clubLogRestJournalThisRun = true;
        controller.m_clubLogJournalNonce = journal.nonce();
        QCOMPARE(controller.clubLogPendingInfo().value(QStringLiteral("uploadId")).toString(), QStringLiteral("123"));
        QCOMPARE(controller.clubLogPendingInfo().value(QStringLiteral("count")).toInt(), 2);
        QVERIFY(controller.clubLogPendingInfo().value(QStringLiteral("currentLog")).toBool());
        QslUploadResult result;
        result.requiresReconciliation = true;
        result.clubLogBatchRecords = {QVariantMap{{"qsoid", 102}, {"status", "duplicate"}},
                                      QVariantMap{{"qsoid", ambiguous ? 102 : 101}, {"status", "created"}}};
        if (scenario == 3)
            result.clubLogBatchRecords[1] = QVariantMap{{"qsoid", QVariant()}, {"status", "rejected"}, {"message", "invalid contact"}};
        if (scenario == 4)
            result.clubLogBatchRecords = {QVariantMap{{"qsoid", QVariant()}, {"status", "rejected"}, {"message", "invalid contact"}},
                                         QVariantMap{{"qsoid", QVariant()}, {"status", "rejected"}, {"message", "invalid band"}}};
        controller.m_web.finished(result);
        QSettings after;
        ClubLogUploadJournal remaining(after);
        QCOMPARE(remaining.pending(), scenario == 1 || scenario == 2);
        const auto statesA = db.qslStatus(a);
        const auto statesB = db.qslStatus(b);
        if (scenario == 1 || scenario == 2) {
            QVERIFY(statesA.isEmpty());
            QVERIFY(statesB.isEmpty());
        } else {
            QCOMPARE(statesA.size(), 1);
            QCOMPARE(statesB.size(), 1);
            QCOMPARE(statesA.first().remoteId, scenario >= 3 ? QString() : QStringLiteral("101"));
            QCOMPARE(statesB.first().remoteId, scenario == 4 ? QString() : QStringLiteral("102"));
            QCOMPARE(statesA.first().sent, scenario >= 3 ? QStringLiteral("N") : QStringLiteral("Y"));
            QCOMPARE(statesB.first().sent, scenario == 4 ? QStringLiteral("N") : QStringLiteral("Y"));
            if (scenario == 3) QCOMPARE(statesA.first().lastError, QStringLiteral("invalid contact"));
            if (scenario == 4) {
                QVERIFY(statesA.first().lastError.contains(QStringLiteral("individual reason is unknown")));
                QCOMPARE(statesA.first().lastError, statesB.first().lastError);
                QVERIFY(statesA.first().lastError.contains(QStringLiteral("invalid contact")));
                QVERIFY(statesA.first().lastError.contains(QStringLiteral("invalid band")));
            }
        }
    }

    void newQsoCanSendWhileOlderUploadIsPending() {
        LogDatabase db;
        QVERIFY(db.open(m_dir.filePath(QStringLiteral("parallel-pending.db"))));
        QCOMPARE(db.importAdif("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>"
                               "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1100<BAND:3>20m<MODE:2>CW<EOR>").inserted, 2);
        const auto old = db.latestIds("K1AAA", 1).first();
        const auto fresh = db.latestIds("K1BBB", 1).first();
        QSettings settings;
        ClubLogUploadJournal journal(settings);
        QVERIFY(journal.begin(db.path(), "K1TEST", {QString::number(old)},
                              ClubLogUploadJournal::recordsFingerprint(db.exportAdif(QList<qint64>{old}), 1)));
        const QString oldNonce = journal.nonce();
        QVERIFY(journal.queued("123", oldNonce));
        settings.setValue("credentials/clublog/stored", true);
        settings.sync();
        CredentialStore credentials("unused-test");
        credentials.m_secretCache.insert("clublog", "cl_new_upload_fixture");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QByteArray observed;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket* socket = server.nextPendingConnection();
            auto request = std::make_shared<QByteArray>();
            connect(socket, &QTcpSocket::readyRead, this, [&, socket, request] {
                *request += socket->readAll();
                const int head = request->indexOf("\r\n\r\n");
                if (head < 0) return;
                int length = 0;
                for (const QByteArray& line : request->left(head).split('\n'))
                    if (line.toLower().startsWith("content-length:")) length = line.mid(15).trimmed().toInt();
                if (request->size() < head + 4 + length) return;
                observed = *request;
                const QByteArray body = R"({"status":"created","qsoid":456})";
                socket->write("HTTP/1.1 201 Created\r\nContent-Type: application/json\r\nContent-Length: "
                              + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
        QslController::Context ctx; ctx.db = &db; ctx.credentials = &credentials;
        ctx.stationCallsign = [] { return QStringLiteral("K1TEST"); };
        QslController controller(ctx);
        controller.m_web.setClubLogRestEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1/api/qso").arg(server.serverPort())));
        controller.uploadPending("clublog", 0);
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 5000);
        QVERIFY(observed.contains("K1BBB")); QVERIFY(!observed.contains("K1AAA"));
        QCOMPARE(db.qslStatus(fresh).size(), 1);
        QCOMPARE(db.qslStatus(fresh).first().sent, QStringLiteral("Y"));
        QVERIFY(db.qslStatus(old).isEmpty());
        QSettings after;
        QCOMPARE(ClubLogUploadJournal(after).nonce(), oldNonce);
        QCOMPARE(ClubLogUploadJournal(after).localIds(), QStringList({QString::number(old)}));
    }

    void clubLogNeverSendsAnotherStationUnderActiveCall() {
        LogDatabase db;
        QVERIFY(db.open(m_dir.filePath("different-station.db")));
        QCOMPARE(db.importAdif("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<STATION_CALLSIGN:6>K1TEST<EOR>"
                               "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1100<BAND:3>20m<MODE:2>CW<STATION_CALLSIGN:7>K1OTHER<EOR>").inserted, 2);
        const auto a = db.latestIds("K1AAA", 1).first();
        const auto b = db.latestIds("K1BBB", 1).first();
        QSettings().setValue("credentials/clublog/stored", true);
        CredentialStore credentials("unused-test");
        credentials.m_secretCache.insert("clublog", "cl_station_check_fixture");
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost));
        QByteArray observed;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket* socket = server.nextPendingConnection();
            auto request = std::make_shared<QByteArray>();
            connect(socket, &QTcpSocket::readyRead, this, [&, socket, request] {
                *request += socket->readAll();
                const int head = request->indexOf("\r\n\r\n"); if (head < 0) return;
                int length = 0;
                for (const QByteArray& line : request->left(head).split('\n'))
                    if (line.toLower().startsWith("content-length:")) length = line.mid(15).trimmed().toInt();
                if (request->size() < head + 4 + length) return;
                observed = *request;
                const QByteArray body = R"({"status":"created","qsoid":101})";
                socket->write("HTTP/1.1 201 Created\r\nContent-Type: application/json\r\nContent-Length: "
                              + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
        QslController::Context ctx; ctx.db = &db; ctx.credentials = &credentials;
        ctx.stationCallsign = [] { return QStringLiteral("K1TEST"); };
        QslController controller(ctx);
        controller.m_web.setClubLogRestEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1/api/qso").arg(server.serverPort())));
        controller.uploadPending("clublog", 0);
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 5000);
        QVERIFY(observed.contains("K1AAA")); QVERIFY(!observed.contains("K1BBB"));
        QCOMPARE(db.qslStatus(a).size(), 1); QVERIFY(db.qslStatus(b).isEmpty());
    }

    void twoNewQsosUseRealtimeBatchAndReconcile_data() {
        QTest::addColumn<bool>("ambiguous"); QTest::newRow("valid") << false; QTest::newRow("duplicate-status") << true;
    }
    void twoNewQsosUseRealtimeBatchAndReconcile() {
        QFETCH(bool,ambiguous);
        LogDatabase db;
        QVERIFY(db.open(m_dir.filePath(ambiguous ? "realtime-batch-ambiguous.db" : "realtime-batch.db")));
        QCOMPARE(db.importAdif("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>"
                               "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1100<BAND:3>20m<MODE:2>CW<EOR>").inserted, 2);
        const auto a = db.latestIds("K1AAA", 1).first();
        const auto b = db.latestIds("K1BBB", 1).first();
        QSettings().setValue("credentials/clublog/stored", true);
        CredentialStore credentials("unused-test");
        credentials.m_secretCache.insert("clublog", "cl_realtime_batch_test");
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost));
        int batches = 0, queries = 0;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket* socket = server.nextPendingConnection();
            auto request = std::make_shared<QByteArray>();
            connect(socket, &QTcpSocket::readyRead, this, [&, socket, request] {
                *request += socket->readAll();
                const int head = request->indexOf("\r\n\r\n");
                if (head < 0) return;
                int length = 0;
                for (const QByteArray& line : request->left(head).split('\n'))
                    if (line.toLower().startsWith("content-length:")) length = line.mid(15).trimmed().toInt();
                if (request->size() < head + 4 + length) return;
                QByteArray body;
                if (request->startsWith("POST /api/qso/batch ")) {
                    ++batches;
                    const auto sent = QJsonDocument::fromJson(request->mid(head + 4)).object().value("qsos").toArray();
                    QCOMPARE(sent.size(), 2);
                    body = ambiguous ? QByteArray("{\"results\":[{\"status\":\"updated\",\"qsoid\":101},{\"status\":\"rejected\",\"status\":\"updated\",\"qsoid\":102}]}")
                                     : QByteArray(R"({"results":[{"status":"updated","qsoid":101},{"status":"updated","qsoid":102}]})");
                } else {
                    QVERIFY(request->startsWith("POST /api/logs/K1TEST/qsos/query "));
                    ++queries;
                    const auto filters = QJsonDocument::fromJson(request->mid(head + 4)).object().value("filters").toArray();
                    QJsonArray results;
                    for (const auto& item : filters) {
                        const auto filter = item.toObject();
                        const int id = filter.value("dxcall").toString() == QLatin1String("K1AAA") ? 101 : 102;
                        results.append(QJsonObject{{"filter", filter}, {"qsos", ambiguous ? QJsonArray{} : QJsonArray{QJsonObject{{"qsoid", id}}}}});
                    }
                    body = QJsonDocument(QJsonObject{{"results", results}}).toJson(QJsonDocument::Compact);
                }
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                              + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
        QslController::Context ctx; ctx.db = &db; ctx.credentials = &credentials;
        ctx.stationCallsign = [] { return QStringLiteral("K1TEST"); };
        QslController controller(ctx);
        controller.m_web.setClubLogRestBatchBaseUrl(QUrl(QStringLiteral("http://127.0.0.1:%1/api/").arg(server.serverPort())));
        controller.uploadPending("clublog", 0);
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 5000);
        QCOMPARE(batches, 1);
        QSettings after;
        if (ambiguous) {
            QCOMPARE(queries,1); QVERIFY(ClubLogUploadJournal(after).pending());
            QVERIFY(db.qslStatus(a).isEmpty()); QVERIFY(db.qslStatus(b).isEmpty());
            QslController reopened(ctx); QSettings reopenedSettings; QVERIFY(ClubLogUploadJournal(reopenedSettings).pending());
        } else {
            QCOMPARE(queries,1); QCOMPARE(db.qslStatus(a).first().remoteId,QStringLiteral("101"));
            QCOMPARE(db.qslStatus(b).first().remoteId,QStringLiteral("102")); QVERIFY(!ClubLogUploadJournal(after).pending());
        }
    }

    void clubLogUnsafeUploadIdRetainsSubmittingJournal() {
        LogDatabase db; QVERIFY(db.open(m_dir.filePath("unsafe-upload-id.db")));
        for (int i=0;i<21;++i) {
            const auto result=db.insertQso({{"CALL",QString("K%1ABC").arg(i)},{"QSO_DATE","20260101"},{"TIME_ON","1000"},{"BAND","20m"},{"MODE","CW"}},"fixture");
            QVERIFY(result.id>0);
        }
        QSettings().setValue("credentials/clublog/stored",true);
        CredentialStore credentials("unused-test"); credentials.m_secretCache.insert("clublog","cl_unsafe_id_fixture");
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost)); int submissions=0, queries=0;
        connect(&server,&QTcpServer::newConnection,this,[&] {
            auto *socket=server.nextPendingConnection(); auto request=std::make_shared<QByteArray>();
            connect(socket,&QTcpSocket::readyRead,this,[&,socket,request] {
                *request+=socket->readAll(); const int head=request->indexOf("\r\n\r\n"); if (head<0) return;
                int length=0; for (const QByteArray& line:request->left(head).split('\n')) if (line.toLower().startsWith("content-length:")) length=line.mid(15).trimmed().toInt();
                if (request->size()<head+4+length) return;
                QByteArray body; QByteArray status;
                if (request->startsWith("POST /api/logs/K1TEST/uploads ")) {
                    ++submissions; status="202 Accepted"; body="{\"status\":\"queued\",\"upload_id\":9007199254740992}";
                } else {
                    ++queries; status="200 OK"; QJsonArray rows;
                    const auto filters=QJsonDocument::fromJson(request->mid(head+4)).object().value("filters").toArray();
                    for (const auto& filter:filters) rows.append(QJsonObject{{"filter",filter},{"qsos",QJsonArray{}}});
                    body=QJsonDocument(QJsonObject{{"results",rows}}).toJson(QJsonDocument::Compact);
                }
                socket->write("HTTP/1.1 "+status+"\r\nConnection: close\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body); socket->disconnectFromHost();
            });
        });
        QslController::Context ctx; ctx.db=&db; ctx.credentials=&credentials; ctx.stationCallsign=[] { return QStringLiteral("K1TEST"); };
        QslController controller(ctx); controller.m_web.setClubLogRestBatchBaseUrl(QUrl(QStringLiteral("http://127.0.0.1:%1/api/").arg(server.serverPort())));
        controller.uploadPending("clublog",0); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),5000);
        QCOMPARE(submissions,1); QCOMPARE(queries,0);
        QSettings after; ClubLogUploadJournal journal(after); QVERIFY(journal.pending()); QVERIFY(journal.uploadId().isEmpty());
        QCOMPARE(journal.phase(),QString("submitting")); QCOMPARE(journal.localIds().size(),21);
        for (const auto& id:journal.localIds()) QVERIFY(db.qslStatus(id.toLongLong()).isEmpty());
        QslController reopened(ctx); QSettings reopenedSettings; QVERIFY(ClubLogUploadJournal(reopenedSettings).pending());
        QCOMPARE(submissions,1);
    }
    void statusServerErrorFallsBackToPresence_data() {
        QTest::addColumn<int>("scenario");
        QTest::newRow("all present") << 0;
        QTest::newRow("one absent") << 1;
        QTest::newRow("ambiguous match") << 2;
        QTest::newRow("unauthorised does not query") << 3;
        QTest::newRow("local conflict while presence lookup is pending") << 4;
        QTest::newRow("restart after local result committed") << 5;
    }
    void statusServerErrorFallsBackToPresence() {
        QFETCH(int, scenario);
        LogDatabase db;
        QVERIFY(db.open(m_dir.filePath(QStringLiteral("presence-%1.db").arg(scenario))));
        QCOMPARE(db.importAdif("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>"
                               "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1100<BAND:3>20m<MODE:2>CW<EOR>").inserted, 2);
        const auto a = db.latestIds("K1AAA", 1).first();
        const auto b = db.latestIds("K1BBB", 1).first();
        QSettings settings;
        ClubLogUploadJournal journal(settings);
        QVERIFY(journal.begin(db.path(), "K1TEST", {QString::number(a), QString::number(b)},
                              ClubLogUploadJournal::recordsFingerprint(db.exportAdif(QList<qint64>{a, b}), 2)));
        QVERIFY(journal.queued("123", journal.nonce()));
        if (scenario == 5) {
            // Simulate a crash after the database commit but before checkpoint removal.
            for (const auto& item : QList<QPair<qint64,QString>>{{a,"101"},{b,"102"}}) {
                QslState state; state.service="clublog"; state.sent="Y"; state.sentDate="20260101"; state.remoteId=item.second;
                QVERIFY(db.setQslState(item.first,state));
            }
        }
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int statusRequests = 0, queryRequests = 0;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket* socket = server.nextPendingConnection();
            auto request = std::make_shared<QByteArray>();
            connect(socket, &QTcpSocket::readyRead, this, [&, socket, request] {
                *request += socket->readAll();
                const int head = request->indexOf("\r\n\r\n");
                if (head < 0) return;
                if (request->startsWith("GET ")) {
                    ++statusRequests;
                    const QByteArray body = R"({"error":{"code":"server_error","message":"failure"}})";
                    socket->write(QByteArray(scenario == 3 ? "HTTP/1.1 401 Error\r\n" : "HTTP/1.1 500 Error\r\n") + "Content-Type: application/json\r\nContent-Length: "
                                  + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                    socket->disconnectFromHost();
                    return;
                }
                int length = 0;
                for (const QByteArray& line : request->left(head).split('\n'))
                    if (line.toLower().startsWith("content-length:")) length = line.mid(15).trimmed().toInt();
                if (request->size() < head + 4 + length) return;
                QVERIFY(request->startsWith("POST /api/logs/K1TEST/qsos/query "));
                ++queryRequests;
                const auto filters = QJsonDocument::fromJson(request->mid(head + 4)).object().value("filters").toArray();
                QJsonArray results;
                for (const QJsonValue& value : filters) {
                    const auto filter = value.toObject();
                    const bool second = filter.value("dxcall").toString() == QLatin1String("K1BBB");
                    QJsonArray qsos;
                    if (!(second && (scenario == 1 || scenario == 4))) qsos.append(QJsonObject{{"qsoid", second ? 102 : 101}});
                    if (second && scenario == 2) qsos.append(QJsonObject{{"qsoid", 103}});
                    results.append(QJsonObject{{"filter", filter}, {"qsos", qsos}});
                }
                if (scenario == 4) {
                    QSqlQuery changed(db.connection());
                    QVERIFY(changed.exec("UPDATE qso SET adif_extra=json_object('QSL_VIA','A','qsl_via','B') WHERE call='K1BBB'"));
                }
                const auto body = QJsonDocument(QJsonObject{{"results", results}}).toJson(QJsonDocument::Compact);
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                              + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
        QslController controller({&db});
        controller.m_web.setClubLogRestBatchBaseUrl(QUrl(QStringLiteral("http://127.0.0.1:%1/api/").arg(server.serverPort())));
        controller.m_secret = "cl_presence_fixture";
        controller.m_clubLogRestCall = "K1TEST";
        controller.m_batch = {a, b}; controller.m_batchMode = true; controller.m_busyService = "clublog";
        controller.m_clubLogRestStage = "polling"; controller.m_clubLogRestJournalThisRun = true;
        controller.m_clubLogJournalNonce = journal.nonce();
        controller.m_web.pollClubLogRestBatch("K1TEST", "cl_presence_fixture", "123", 2);
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 5000);
        QCOMPARE(statusRequests, 1); QCOMPARE(queryRequests, scenario == 3 ? 0 : 1);
        QSettings after;
        QCOMPARE(ClubLogUploadJournal(after).pending(), scenario != 0 && scenario != 5);
        const auto sa = db.qslStatus(a), sb = db.qslStatus(b);
        if (scenario == 0 || scenario == 5) {
            QCOMPARE(sa.size(), 1); QCOMPARE(sb.size(), 1);
            QCOMPARE(sa.first().sent, QStringLiteral("Y")); QCOMPARE(sb.first().sent, QStringLiteral("Y"));
            QCOMPARE(sa.first().remoteId, QStringLiteral("101")); QCOMPARE(sb.first().remoteId, QStringLiteral("102"));
        } else if (scenario == 1 || scenario == 2) {
            QCOMPARE(sa.size(), 1); QCOMPARE(sa.first().sent, QStringLiteral("Y"));
            QVERIFY(sb.isEmpty());
            QCOMPARE(ClubLogUploadJournal(after).localIds(), QStringList({QString::number(b)}));
        } else if (scenario == 4) {
            QVERIFY(sa.isEmpty()); QVERIFY(sb.isEmpty());
            QCOMPARE(ClubLogUploadJournal(after).localIds(),QStringList({QString::number(a),QString::number(b)}));
        } else {
            QVERIFY(sa.isEmpty()); QVERIFY(sb.isEmpty());
        }
    }

    void newContactsAreResolvedThroughReadOnlyQuery_data() {
        QTest::addColumn<bool>("rejected");
        QTest::newRow("both accepted") << false;
        QTest::newRow("one rejected") << true;
    }
    void newContactsAreResolvedThroughReadOnlyQuery() {
        QFETCH(bool, rejected);
        LogDatabase db;
        QVERIFY(db.open(m_dir.filePath(rejected ? "new-rejected.db" : "new-contacts.db")));
        const QByteArray adi = "<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>"
                               "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1100<BAND:3>20m<MODE:2>CW<EOR>";
        QCOMPARE(db.importAdif(adi).inserted, 2);
        const auto a = db.latestIds("K1AAA", 1).first();
        const auto b = db.latestIds("K1BBB", 1).first();
        QSettings settings;
        ClubLogUploadJournal journal(settings);
        QVERIFY(journal.begin(db.path(), "K1TEST", {QString::number(a), QString::number(b)},
                              ClubLogUploadJournal::recordsFingerprint(db.exportAdif(QList<qint64>{a, b}), 2)));
        QVERIFY(journal.queued("123", journal.nonce()));
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QByteArray observed;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket* socket = server.nextPendingConnection();
            auto request = std::make_shared<QByteArray>();
            connect(socket, &QTcpSocket::readyRead, this, [&, socket, request] {
                *request += socket->readAll();
                const int headerEnd = request->indexOf("\r\n\r\n");
                if (headerEnd < 0) return;
                int length = 0;
                for (const QByteArray& line : request->left(headerEnd).split('\n'))
                    if (line.toLower().startsWith("content-length:")) length = line.mid(15).trimmed().toInt();
                if (request->size() < headerEnd + 4 + length) return;
                observed = *request;
                const auto filters = QJsonDocument::fromJson(request->mid(headerEnd + 4)).object().value("filters").toArray();
                QJsonArray results;
                for (const QJsonValue& value : filters) {
                    const QJsonObject filter = value.toObject();
                    const int remote = filter.value("dxcall").toString() == QLatin1String("K1AAA") ? 101 : 102;
                    const QJsonArray qsos = rejected && remote == 102 ? QJsonArray{}
                        : QJsonArray{QJsonObject{{"qsoid", remote}}};
                    results.prepend(QJsonObject{{"filter", filter}, {"qsos", qsos}});
                }
                const QByteArray body = QJsonDocument(QJsonObject{{"results", results}}).toJson(QJsonDocument::Compact);
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                              + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
        QslController controller({&db});
        controller.m_web.setClubLogRestBatchBaseUrl(QUrl(QStringLiteral("http://127.0.0.1:%1/api/").arg(server.serverPort())));
        controller.m_secret = "cl_fixture";
        controller.m_clubLogRestCall = "K1TEST";
        controller.m_batch = {a, b};
        controller.m_batchMode = true;
        controller.m_busyService = "clublog";
        controller.m_clubLogRestStage = "polling";
        controller.m_clubLogRestJournalThisRun = true;
        controller.m_clubLogJournalNonce = journal.nonce();
        QslUploadResult final;
        final.requiresReconciliation = true;
        final.clubLogBatchRecords = {QVariantMap{{"qsoid", 102}, {"status", "duplicate"}},
                                    QVariantMap{{"qsoid", 101}, {"status", "created"}}};
        if (rejected)
            final.clubLogBatchRecords[0] = QVariantMap{{"qsoid", QVariant()}, {"status", "rejected"}, {"message", "invalid contact"}};
        controller.m_web.finished(final);
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 5000);
        QVERIFY(observed.startsWith("POST /api/logs/K1TEST/qsos/query "));
        QCOMPARE(db.qslStatus(a).first().remoteId, QStringLiteral("101"));
        QCOMPARE(db.qslStatus(b).first().remoteId, rejected ? QString() : QStringLiteral("102"));
        QCOMPARE(db.qslStatus(b).first().sent, rejected ? QStringLiteral("N") : QStringLiteral("Y"));
        if (rejected) QCOMPARE(db.qslStatus(b).first().lastError, QStringLiteral("invalid contact"));
        QSettings after;
        QVERIFY(!ClubLogUploadJournal(after).pending());
    }
};
}

QTEST_GUILESS_MAIN(decolog::app::QslControllerTest)
#include "tst_qslcontroller.moc"
