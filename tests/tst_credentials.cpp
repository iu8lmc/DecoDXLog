// Credenziali: il segreto va nel portachiavi e torna uguale, nel file delle
// impostazioni resta solo il nome utente.
//
// Usa il portachiavi vero dell'utente, sotto un nome di servizio proprio del
// test, e alla fine cancella quello che ha scritto. Dove il portachiavi non c'e'
// (CI Linux senza Secret Service) il test si salta, non fallisce.
#include "core/CredentialStore.h"
#include "core/CredentialTransferJob.h"
#include "core/CredentialTransfer.h"
#include "core/LogDatabase.h"
#include <QSqlQuery>
#include "core/SecretVault.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QSignalSpy>
#include <QTest>
#include <QTemporaryDir>

using namespace decolog::core;

class TestCredentials : public QObject {
    Q_OBJECT

    CredentialStore* m_store{nullptr};
    const QString m_secret = QStringLiteral("s3cr3t-äöü-%1").arg(QCoreApplication::applicationPid());

    bool waitFinished(QSignalSpy& spy) { return spy.count() > 0 || spy.wait(10000); }

private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("Decodium"));
        QCoreApplication::setApplicationName(QStringLiteral("DecoDXLog-test"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings().clear();
        m_store = new CredentialStore(QStringLiteral("DecoDXLog-test-%1").arg(QCoreApplication::applicationPid()), this);
    }

    void cleanupTestCase()
    {
        if (m_store && m_store->available()) {
            QSignalSpy spy(m_store, &CredentialStore::finished);
            m_store->remove(QStringLiteral("qrz"));
            waitFinished(spy);
        }
        const QString file = QSettings().fileName();
        QSettings().clear();
        QFile::remove(file);
    }

    void knownServices()
    {
        const auto services = CredentialStore::knownServices();
        QStringList ids;
        for (const auto& s : services)
            ids << s.id;
        for (const char* id : {"cloud", "qrz", "lotw", "clublog", "eqsl"})
            QVERIFY2(ids.contains(QLatin1String(id)), id);
    }

    void clusterCredentialBindingAB()
    {
        const QString service="cluster:node-test";
        const QVariantMap source{{"id","node-test"},{"host","cluster.example"},{"port",7300},
                                 {"login","K1AAA"},{"type","cluster"}};
        QSettings settings; settings.remove("credentials/"+service); settings.sync();
        CredentialStore store("synthetic-cluster");
        settings.setValue("credentials/"+service+"/stored",true); settings.sync();
        QVERIFY(store.clusterBindingMatches(service,source)); // legacy entry
        QVERIFY(store.prepareClusterPasswordReplacement(service,source));
        QVERIFY(!store.hasSecret(service)); // an old secret is unusable until replacement succeeds
        store.m_writeBackendForTest=[](const QString&,const QString&,const QString&,std::function<void(bool)> done) { done(false); };
        bool result=true; store.saveWithCallback(service,"K1AAA","synthetic",[&](bool ok){result=ok;});
        QVERIFY(!result); QVERIFY(!store.hasSecret(service));
        QVERIFY(store.prepareClusterPasswordReplacement(service,source));
        store.m_writeBackendForTest=[](const QString&,const QString&,const QString&,std::function<void(bool)> done) { done(true); };
        store.saveWithCallback(service,"K1AAA","synthetic",[&](bool ok){result=ok;});
        QVERIFY(result); QVERIFY(store.hasSecret(service)); QVERIFY(store.clusterBindingMatches(service,source));
        auto other=source; other["host"]="other.example";
        QVERIFY(!store.clusterBindingMatches(service,other));
        settings.remove("credentials/"+service); settings.sync();
    }

    void protectedExportPreservesOtherLibraryLogAB()
    {
        if (!CredentialStore::compiledWithKeychain() || !vault::available()) QSKIP("keychain or OpenSSL unavailable");
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("active.sqlite")));
        const auto other=dir.filePath("other.sqlite"); QFile file(other);
        QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write("other-log"),qint64(9)); file.close();
        QSettings settings; settings.remove("logs/list"); settings.beginWriteArray("logs/list");
        settings.setArrayIndex(0); settings.setValue("path",other); settings.endArray();
        settings.setValue("credentials/qrz/stored",true); settings.setValue("credentials/qrz/account","TEST1"); settings.sync();
        CredentialStore store("synthetic-library-protection");
        store.m_readBackendForTest=[](const QString&,CredentialStore::ReadCallback done){done("synthetic-secret",{});};
        CredentialTransferJob job(&store,&db); QSignalSpy finished(&job,&CredentialTransferJob::finished);
        job.exportFile(QUrl::fromLocalFile(other),"test-passphrase-long");
        QCOMPARE(finished.size(),1); QVERIFY(!finished.takeFirst().at(0).toBool());
        QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(),QByteArray("other-log")); file.close();
        const auto safe=dir.filePath("credentials.json"); job.exportFile(QUrl::fromLocalFile(safe),"test-passphrase-long");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY2(finished.first().at(0).toBool(),qPrintable(finished.first().at(1).toString()));
        QVERIFY(QFileInfo::exists(safe)); settings.remove("logs/list"); settings.remove("credentials/qrz"); settings.sync();
    }

    void protectedClusterTransferAB()
    {
        if (!CredentialStore::compiledWithKeychain() || !vault::available()) QSKIP("keychain or OpenSSL unavailable");
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const QString service="cluster:node-transfer";
        QJsonObject source{{"id","node-transfer"},{"host","cluster.example"},{"port",7300},{"login","K1AAA"},{"type","cluster"}};
        auto saveSource=[&](const QJsonObject& row) {
            QSettings s; s.setValue("cluster/sources",QString::fromUtf8(QJsonDocument(QJsonArray{row}).toJson(QJsonDocument::Compact))); s.sync();
        };
        QSettings settings; const QVariant oldSources=settings.value("cluster/sources");
        const bool hadSources=settings.contains("cluster/sources");
        settings.remove("credentials/"+service); saveSource(source);
        settings.setValue("credentials/"+service+"/stored",true);
        settings.setValue("credentials/"+service+"/account","K1AAA"); settings.sync();
        CredentialStore src("synthetic-source");
        src.m_readBackendForTest=[](const QString&,CredentialStore::ReadCallback done){done("synthetic-node-secret",{});};
        CredentialTransferJob exportJob(&src,&db); QSignalSpy exported(&exportJob,&CredentialTransferJob::finished);
        const QString path=dir.filePath("credentials.json");
        exportJob.exportFile(QUrl::fromLocalFile(path),"test-passphrase-long");
        QTRY_COMPARE_WITH_TIMEOUT(exported.size(),1,5000); QVERIFY2(exported.first().at(0).toBool(),qPrintable(exported.first().at(1).toString()));
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); QVERIFY(!file.readAll().contains("synthetic-node-secret")); file.close();
        settings.remove("credentials/"+service); settings.sync();
        CredentialStore dest("synthetic-dest"); int writes=0;
        dest.m_presenceBackendForTest=[](const QString&,std::function<void(CredentialStore::Presence)> done){done(CredentialStore::Presence::Absent);};
        dest.m_writeBackendForTest=[&](const QString& id,const QString&,const QString& secret,std::function<void(bool)> done){
            QCOMPARE(id,service); QCOMPARE(secret,QString("synthetic-node-secret")); ++writes; done(true);
        };
        CredentialTransferJob importJob(&dest,&db); importJob.setImportPreflight([]{return true;});
        QSignalSpy imported(&importJob,&CredentialTransferJob::finished);
        auto other=source; other["host"]="other.example"; saveSource(other);
        importJob.importFile(QUrl::fromLocalFile(path),"test-passphrase-long");
        QCOMPARE(imported.size(),1); QVERIFY(!imported.takeFirst().at(0).toBool()); QCOMPARE(writes,0);
        saveSource(source); importJob.importFile(QUrl::fromLocalFile(path),"test-passphrase-long");
        QTRY_COMPARE_WITH_TIMEOUT(imported.size(),1,5000); QVERIFY2(imported.first().at(0).toBool(),qPrintable(imported.first().at(1).toString()));
        QCOMPARE(writes,1); QVERIFY(dest.clusterBindingMatches(service,source.toVariantMap()));
        QVERIFY(!dest.clusterBindingMatches(service,other.toVariantMap()));
        settings.remove("credentials/"+service);
        if (hadSources) settings.setValue("cluster/sources",oldSources); else settings.remove("cluster/sources");
        settings.sync();
    }

    void protectedClusterCommandsAB()
    {
        if (!CredentialStore::compiledWithKeychain() || !vault::available()) QSKIP("keychain or OpenSSL unavailable");
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        QSettings settings; const bool hadSources=settings.contains("cluster/sources");
        const auto oldSources=settings.value("cluster/sources");
        QJsonObject source{{"id","commands-test"},{"host","cluster.example"},{"port",7300},{"login","K1AAA"},
                           {"type","cluster"},{"enabled",false},{"commands","login synthetic-command-secret"}};
        auto save=[&](const QJsonObject& row) { QSettings s; s.setValue("cluster/sources",QString::fromUtf8(QJsonDocument(QJsonArray{row}).toJson(QJsonDocument::Compact))); s.sync(); };
        save(source); CredentialStore store("synthetic-commands");
        CredentialTransferJob job(&store,&db); QSignalSpy finished(&job,&CredentialTransferJob::finished);
        const QString path=dir.filePath("commands.json");
        job.exportFile(QUrl::fromLocalFile(path),"test-passphrase-long");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY2(finished.takeFirst().at(0).toBool(),"export failed");
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); QVERIFY(!file.readAll().contains("synthetic-command-secret")); file.close();
        source["commands"]=""; save(source); int writes=0;
        job.setImportPreflight([]{return true;});
        job.setClusterCommandsImporter([&](const QVariantMap& row,const QString& commands) {
            if (row.value("id").toString()!=QLatin1String("commands-test")
                || commands!=QLatin1String("login synthetic-command-secret")) return false;
            ++writes; source["commands"]=commands; save(source); return true;
        });
        job.importFile(QUrl::fromLocalFile(path),"incorrect");
        QCOMPARE(finished.size(),1); QVERIFY(!finished.takeFirst().at(0).toBool()); QCOMPARE(writes,0);
        auto other=source; other["host"]="other.example"; save(other);
        job.importFile(QUrl::fromLocalFile(path),"test-passphrase-long");
        QCOMPARE(finished.size(),1); QVERIFY(!finished.takeFirst().at(0).toBool()); QCOMPARE(writes,0);
        save(source);
        job.setClusterCommandsImporter([](const QVariantMap&,const QString&) { return false; });
        job.importFile(QUrl::fromLocalFile(path),"test-passphrase-long");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(!finished.takeFirst().at(0).toBool()); QCOMPARE(writes,0);
        job.setClusterCommandsImporter([&](const QVariantMap& row,const QString& commands) {
            if (row.value("id").toString()!=QLatin1String("commands-test") || commands!=QLatin1String("login synthetic-command-secret")) return false;
            ++writes; source["commands"]=commands; save(source); return true;
        });
        job.importFile(QUrl::fromLocalFile(path),"test-passphrase-long");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(finished.takeFirst().at(0).toBool()); QCOMPARE(writes,1);
        job.importFile(QUrl::fromLocalFile(path),"test-passphrase-long");
        QCOMPARE(finished.size(),1); QVERIFY(finished.takeFirst().at(0).toBool()); QCOMPARE(writes,1);
        if (hadSources) settings.setValue("cluster/sources",oldSources); else settings.remove("cluster/sources"); settings.sync();
    }

    void protectedTransferWithProfileMappingAB()
    {
        if (!CredentialStore::compiledWithKeychain() || !vault::available()) QSKIP("keychain or OpenSSL unavailable");
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase source,dest;
        QVERIFY(source.open(dir.filePath("source.sqlite"))); QVERIFY(dest.open(dir.filePath("dest.sqlite")));
        StationProfile wanted; wanted.uuid="transfer-station"; wanted.name="Station"; wanted.stationCallsign="K1AAA";
        const auto srcId=source.saveStationProfile(wanted); QVERIFY(srcId>0);
        StationProfile local; local.uuid="local-station"; local.name="Local"; local.stationCallsign="K1BBB";
        QCOMPARE(dest.saveStationProfile(local),srcId);
        const auto destId=dest.saveStationProfile(wanted); QVERIFY(destId>0 && destId!=srcId);
        const auto srcProfile=CredentialStore::profileService("eqsl",srcId);
        const auto destProfile=CredentialStore::profileService("eqsl",destId);
        QSettings settings; settings.remove("credentials/lotw"); settings.remove("credentials/"+srcProfile);
        settings.remove("credentials/"+destProfile);
        settings.setValue("credentials/lotw/stored",true); settings.setValue("credentials/lotw/account","SOURCE");
        settings.setValue("credentials/"+srcProfile+"/stored",true);
        settings.setValue("credentials/"+srcProfile+"/account","PROFILE"); settings.sync();
        CredentialStore sourceStore("synthetic-source");
        sourceStore.m_readBackendForTest=[&](const QString& service,CredentialStore::ReadCallback done) {
            done(service=="lotw" ? "synthetic-lotw-secret" : "synthetic-profile-secret",{});
        };
        CredentialTransferJob exportJob(&sourceStore,&source); QSignalSpy exported(&exportJob,&CredentialTransferJob::finished);
        const QString path=dir.filePath("protected.json");
        exportJob.exportFile(QUrl::fromLocalFile(path),"test-passphrase-long");
        QTRY_COMPARE_WITH_TIMEOUT(exported.size(),1,5000); QVERIFY(exported.first().at(0).toBool());
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); const auto bytes=file.readAll(); file.close();
        QVERIFY(!bytes.contains("synthetic-lotw-secret")); QVERIFY(!bytes.contains("synthetic-profile-secret"));
        settings.sync(); QFile ini(settings.fileName()); QVERIFY(ini.open(QIODevice::ReadOnly));
        const auto persisted=ini.readAll(); ini.close();
        QVERIFY(!persisted.contains("synthetic-lotw-secret")); QVERIFY(!persisted.contains("synthetic-profile-secret"));
        QVERIFY(!persisted.contains("test-passphrase-long"));
#ifdef Q_OS_UNIX
        QVERIFY(!(QFileInfo(path).permissions() & (QFileDevice::ReadGroup | QFileDevice::ReadOther)));
#endif
        // Simulate a destination that already has LoTW. It must not be overwritten.
        settings.remove("credentials/"+srcProfile); settings.setValue("credentials/lotw/account","LOCAL"); settings.sync();
        CredentialStore destStore("synthetic-dest"); QStringList writes;
        CredentialStore::Presence presence=CredentialStore::Presence::Present;
        destStore.m_presenceBackendForTest=[&presence](const QString&,std::function<void(CredentialStore::Presence)> done) { done(presence); };
        destStore.m_writeBackendForTest=[&](const QString& id,const QString& account,const QString& secret,std::function<void(bool)> done) {
            writes << id; QCOMPARE(account,QString("PROFILE")); QCOMPARE(secret,QString("synthetic-profile-secret"));
            QSettings s; s.setValue("credentials/"+id+"/account",account); s.setValue("credentials/"+id+"/stored",true); s.sync(); done(true);
        };
        CredentialTransferJob importJob(&destStore,&dest); QSignalSpy imported(&importJob,&CredentialTransferJob::finished);
        bool ready=false; importJob.setImportPreflight([&ready] { return ready; });
        importJob.importFile(QUrl::fromLocalFile(path),"wrong-password");
        QCOMPARE(imported.size(),1); QVERIFY(!imported.takeFirst().at(0).toBool()); QVERIFY(writes.isEmpty());
        importJob.importFile(QUrl::fromLocalFile(path),"test-passphrase-long");
        QCOMPARE(imported.size(),1); QVERIFY(!imported.takeFirst().at(0).toBool()); QVERIFY(writes.isEmpty());
        ready=true;
        settings.setValue("credentials/"+destProfile+"/replacementPending",true); settings.sync();
        importJob.importFile(QUrl::fromLocalFile(path),"test-passphrase-long");
        QCOMPARE(imported.size(),1); QVERIFY(imported.takeFirst().at(0).toBool()); QVERIFY(writes.isEmpty());
        settings.remove("credentials/"+destProfile+"/replacementPending"); settings.sync();
        // A keychain entry without settings metadata is still preserved.
        importJob.importFile(QUrl::fromLocalFile(path),"test-passphrase-long");
        QTRY_COMPARE_WITH_TIMEOUT(imported.size(),1,5000); QVERIFY(imported.takeFirst().at(0).toBool()); QVERIFY(writes.isEmpty());
        presence=CredentialStore::Presence::Unavailable;
        importJob.importFile(QUrl::fromLocalFile(path),"test-passphrase-long");
        QTRY_COMPARE_WITH_TIMEOUT(imported.size(),1,5000); QVERIFY(!imported.takeFirst().at(0).toBool()); QVERIFY(writes.isEmpty());
        std::function<void(CredentialStore::Presence)> delayed;
        destStore.m_readTimeoutMs=30;
        destStore.m_presenceBackendForTest=[&](const QString&,std::function<void(CredentialStore::Presence)> done) { delayed=std::move(done); };
        importJob.importFile(QUrl::fromLocalFile(path),"test-passphrase-long");
        QTRY_COMPARE_WITH_TIMEOUT(imported.size(),1,1000); QVERIFY(!imported.takeFirst().at(0).toBool()); QVERIFY(writes.isEmpty());
        QVERIFY(bool(delayed)); delayed(CredentialStore::Presence::Absent); QCOMPARE(imported.size(),0); QVERIFY(writes.isEmpty());
        presence=CredentialStore::Presence::Absent;
        destStore.m_presenceBackendForTest=[&presence](const QString&,std::function<void(CredentialStore::Presence)> done) { done(presence); };
        importJob.importFile(QUrl::fromLocalFile(path),"test-passphrase-long");
        QTRY_COMPARE_WITH_TIMEOUT(imported.size(),1,5000); QVERIFY(imported.takeFirst().at(0).toBool());
        QCOMPARE(writes,QStringList{destProfile}); QCOMPARE(QSettings().value("credentials/lotw/account").toString(),QString("LOCAL"));
        importJob.importFile(QUrl::fromLocalFile(path),"test-passphrase-long");
        QCOMPARE(imported.size(),1); QVERIFY(imported.takeFirst().at(0).toBool()); QCOMPARE(writes.size(),1);
        exportJob.exportFile(QUrl::fromLocalFile(source.path()),"test-passphrase-long");
        QCOMPARE(exported.size(),2); QVERIFY(!exported.last().at(0).toBool());
        settings.remove("credentials/lotw"); settings.remove("credentials/"+destProfile); settings.sync();
    }

    void protectedTransferNativeBackendAB()
    {
        if (!CredentialStore::compiledWithKeychain() || !vault::available()) QSKIP("keychain or OpenSSL unavailable");
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const QString suffix=QString::number(QCoreApplication::applicationPid());
        CredentialStore source("DecoDXLog-transfer-source-test-"+suffix);
        CredentialStore destination("DecoDXLog-transfer-destination-test-"+suffix);
        QSettings settings; settings.remove("credentials/qrz"); settings.sync();
        const QString secret="synthetic-native-transfer-"+suffix;
        QSignalSpy sourceEvents(&source,&CredentialStore::finished);
        source.save("qrz","SYNTHETIC",secret);
        QTRY_VERIFY_WITH_TIMEOUT(!sourceEvents.isEmpty(),10000);
        if (!sourceEvents.takeFirst().at(1).toBool()) QSKIP("system credential backend unavailable");
        source.m_secretCache.clear();
        CredentialTransferJob exportJob(&source,&db); QSignalSpy exported(&exportJob,&CredentialTransferJob::finished);
        const auto path=QUrl::fromLocalFile(dir.filePath("protected.json"));
        exportJob.exportFile(path,"synthetic-long-password");
        QTRY_COMPARE_WITH_TIMEOUT(exported.size(),1,10000); QVERIFY2(exported.first().at(0).toBool(),qPrintable(exported.first().at(1).toString()));
        QFile file(path.toLocalFile()); QVERIFY(file.open(QIODevice::ReadOnly)); QVERIFY(!file.readAll().contains(secret.toUtf8())); file.close();
        source.remove("qrz"); QTRY_VERIFY_WITH_TIMEOUT(!sourceEvents.isEmpty(),10000); QVERIFY(sourceEvents.takeFirst().at(1).toBool());
        CredentialTransferJob importJob(&destination,&db); importJob.setImportPreflight([] {return true;});
        QSignalSpy imported(&importJob,&CredentialTransferJob::finished);
        importJob.importFile(path,"incorrect-password"); QCOMPARE(imported.size(),1); QVERIFY(!imported.takeFirst().at(0).toBool());
        QVERIFY(!destination.hasStoredOrPending("qrz"));
        importJob.importFile(path,"synthetic-long-password");
        QTRY_COMPARE_WITH_TIMEOUT(imported.size(),1,10000); QVERIFY2(imported.first().at(0).toBool(),qPrintable(imported.first().at(1).toString()));
        QVERIFY(destination.hasSecret("qrz")); QCOMPARE(destination.account("qrz"),QString("SYNTHETIC"));
        destination.m_secretCache.clear(); bool done=false; QString restored,readError;
        destination.readSecret("qrz",[&](const QString& value,const QString& error){restored=value;readError=error;done=true;});
        QTRY_VERIFY_WITH_TIMEOUT(done,10000); QVERIFY2(readError.isEmpty(),qPrintable(readError)); QCOMPARE(restored,secret);
        imported.clear(); importJob.importFile(path,"synthetic-long-password");
        QCOMPARE(imported.size(),1); QVERIFY(imported.first().at(0).toBool());
        QVERIFY(imported.first().at(1).toString().contains("1"));
        QSignalSpy destinationEvents(&destination,&CredentialStore::finished);
        destination.remove("qrz"); QTRY_VERIFY_WITH_TIMEOUT(!destinationEvents.isEmpty(),10000); QVERIFY(destinationEvents.first().at(1).toBool());
    }

    void protectedTransferRejectsChangedSourceAB()
    {
        if (!CredentialStore::compiledWithKeychain() || !vault::available()) QSKIP("keychain or OpenSSL unavailable");
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("source.sqlite")));
        QSettings settings; settings.remove("credentials/qrz"); settings.setValue("credentials/qrz/stored",true);
        settings.setValue("credentials/qrz/account","BEFORE"); settings.sync();
        CredentialStore store("synthetic-stale"); CredentialStore::ReadCallback reply;
        store.m_readBackendForTest=[&](const QString&,CredentialStore::ReadCallback cb) { reply=std::move(cb); };
        CredentialTransferJob job(&store,&db); QSignalSpy finished(&job,&CredentialTransferJob::finished);
        const QString path=dir.filePath("out.json"); job.exportFile(QUrl::fromLocalFile(path),"test-passphrase-long");
        QTRY_VERIFY_WITH_TIMEOUT(bool(reply),1000);
        settings.setValue("credentials/qrz/account","AFTER"); settings.sync(); reply("synthetic-secret",{});
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,1000); QVERIFY(!finished.first().at(0).toBool());
        QVERIFY(!QFileInfo::exists(path));
        settings.setValue("credentials/qrz/account","BEFORE"); settings.sync();
        store.m_secretCache.clear(); reply={};
        const QString changed=dir.filePath("new-credential.json");
        job.exportFile(QUrl::fromLocalFile(changed),"test-passphrase-long");
        QTRY_VERIFY_WITH_TIMEOUT(bool(reply),1000);
        settings.setValue("credentials/lotw/stored",true); settings.setValue("credentials/lotw/account","NEW"); settings.sync();
        reply("synthetic-secret",{});
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),2,1000); QVERIFY(!finished.last().at(0).toBool());
        QVERIFY(!QFileInfo::exists(changed)); settings.remove("credentials/lotw"); settings.sync();
        store.m_secretCache.clear(); reply={};
        const QString changedProfile=dir.filePath("new-profile.json");
        job.exportFile(QUrl::fromLocalFile(changedProfile),"test-passphrase-long");
        QTRY_VERIFY_WITH_TIMEOUT(bool(reply),1000);
        StationProfile station; station.uuid="added-during-export"; station.name="Station"; station.stationCallsign="K1AAA";
        QVERIFY(db.saveStationProfile(station)>0); reply("synthetic-secret",{});
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),3,1000); QVERIFY(!finished.last().at(0).toBool());
        QVERIFY(!QFileInfo::exists(changedProfile));
        store.m_secretCache.clear(); store.m_readTimeoutMs=30; reply={};
        const QString second=dir.filePath("timeout.json");
        job.exportFile(QUrl::fromLocalFile(second),"test-passphrase-long");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),4,1000); QVERIFY(!finished.last().at(0).toBool());
        QVERIFY(!QFileInfo::exists(second));
        if (reply) reply("late-secret",{});
        QCOMPARE(finished.size(),4);
        settings.remove("credentials/qrz"); settings.sync();
    }
    void protectedTransferKeepsExistingFileOnFailureAB()
    {
        if (!CredentialStore::compiledWithKeychain() || !vault::available()) QSKIP("keychain or OpenSSL unavailable");
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("source.sqlite")));
        QSettings settings; settings.remove("credentials/qrz"); settings.setValue("credentials/qrz/stored",true);
        settings.setValue("credentials/qrz/account","SYNTHETIC"); settings.sync();
        CredentialStore store("synthetic-safe-target"); CredentialStore::ReadCallback pending;
        store.m_readBackendForTest=[&](const QString&,CredentialStore::ReadCallback done){pending=std::move(done);};
        CredentialTransferJob job(&store,&db); QSignalSpy finished(&job,&CredentialTransferJob::finished);
        const auto target=dir.filePath("existing.json"); QFile file(target); QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("original-file"),qint64(13)); file.close();
        job.exportFile(QUrl::fromLocalFile(target),"test-passphrase-long");
        QTRY_VERIFY_WITH_TIMEOUT(bool(pending),1000);
        pending({},"synthetic-keychain-failure");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,1000); QVERIFY(!finished.takeFirst().at(0).toBool());
        QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(),QByteArray("original-file")); file.close();
        job.exportFile(QUrl::fromLocalFile(db.path()),"test-passphrase-long");
        QCOMPARE(finished.size(),1); QVERIFY(!finished.takeFirst().at(0).toBool());
        store.m_secretCache.clear(); pending={};
        job.exportFile(QUrl::fromLocalFile(target),"test-passphrase-long");
        QTRY_VERIFY_WITH_TIMEOUT(bool(pending),1000); pending("synthetic-secret",{});
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(finished.takeFirst().at(0).toBool());
        QVERIFY(file.open(QIODevice::ReadOnly)); const auto replacement=file.readAll(); file.close();
        QVERIFY(replacement!=QByteArray("original-file")); QVERIFY(!replacement.contains("synthetic-secret"));
        QSqlQuery check(db.connection()); QVERIFY(check.exec("PRAGMA integrity_check")); QVERIFY(check.next()); QCOMPARE(check.value(0).toString(),QString("ok"));
        settings.remove("credentials/qrz"); settings.sync();
    }

    void protectedTransferRejectsIncompleteProfilesAB()
    {
        if (!CredentialStore::compiledWithKeychain() || !vault::available()) QSKIP("keychain or OpenSSL unavailable");
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("source.sqlite")));
        QSettings settings; const QString orphan="qrzlogbook@999999";
        settings.remove("credentials/lotw"); settings.remove("credentials/"+orphan);
        settings.setValue("credentials/lotw/stored",true); settings.setValue("credentials/lotw/account","TEST"); settings.sync();
        CredentialStore store("synthetic-incomplete");
        store.m_readBackendForTest=[](const QString&,CredentialStore::ReadCallback done){done("synthetic-secret",{});};
        CredentialTransferJob job(&store,&db); QSignalSpy finished(&job,&CredentialTransferJob::finished);
        const auto path=QUrl::fromLocalFile(dir.filePath("safe.json"));
        job.exportFile(path,"test-passphrase-long");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(finished.takeFirst().at(0).toBool());
        QVERIFY(QFile::remove(path.toLocalFile()));
        settings.setValue("credentials/lotw/replacementPending",true); settings.sync();
        job.exportFile(path,"test-passphrase-long");
        QCOMPARE(finished.size(),1); QVERIFY(!finished.takeFirst().at(0).toBool()); QVERIFY(!QFile::exists(path.toLocalFile()));
        settings.remove("credentials/lotw/replacementPending"); settings.setValue("credentials/"+orphan+"/stored",true); settings.sync();
        job.exportFile(path,"test-passphrase-long");
        QCOMPARE(finished.size(),1); QVERIFY(!finished.takeFirst().at(0).toBool()); QVERIFY(!QFile::exists(path.toLocalFile()));
        job.exportAvailableFile(path,"test-passphrase-long");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(finished.first().at(0).toBool());
        QVERIFY(finished.takeFirst().at(1).toString().contains("1"));
        QVERIFY(settings.value("credentials/"+orphan+"/stored").toBool());
        QFile partial(path.toLocalFile()); QVERIFY(partial.open(QIODevice::ReadOnly));
        QList<credentialtransfer::Entry> entries; QString error; int omitted=0;
        QVERIFY(credentialtransfer::open(partial.readAll(),"test-passphrase-long",&entries,&error,&omitted));
        QCOMPARE(omitted,1);
        QCOMPARE(entries.size(),1); QCOMPARE(entries.first().service,QString("lotw"));
        partial.close(); job.importFile(path,"test-passphrase-long");
        QCOMPARE(finished.size(),1); QVERIFY(finished.first().at(0).toBool());
        QVERIFY(finished.takeFirst().at(1).toString().contains("omitted 1"));
        settings.remove("credentials/"+orphan); settings.remove("credentials/lotw"); settings.sync();
    }

    void protectedTransferLegacyClubLogKeyAB()
    {
        if (!CredentialStore::compiledWithKeychain() || !vault::available()) QSKIP("keychain or OpenSSL unavailable");
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("source.sqlite")));
        QSettings settings; settings.remove("credentials"); settings.remove("qsl/clubLogApiKey"); settings.sync();
        CredentialStore store("synthetic-legacy-key");
        QString secureKey, loadedKey;
        store.m_presenceBackendForTest=[](const QString&,std::function<void(CredentialStore::Presence)> done){done(CredentialStore::Presence::Absent);};
        store.m_writeBackendForTest=[&](const QString& id,const QString&,const QString& key,std::function<void(bool)> done){
            secureKey=key; QSettings s; s.setValue("credentials/"+id+"/stored",true); s.sync(); done(true);
        };
        store.m_readBackendForTest=[&](const QString&,CredentialStore::ReadCallback done){done(secureKey,{});};
        CredentialTransferJob job(&store,&db); QSignalSpy finished(&job,&CredentialTransferJob::finished);
        job.setImportPreflight([] { return true; });
        job.setLegacyClubLogKeyLoaded([&](const QString& key) { loadedKey=key; return true; });
        const auto path=QUrl::fromLocalFile(dir.filePath("protected.json"));
        job.exportFile(path,"test-passphrase-long");
        QCOMPARE(finished.size(),1); QVERIFY(!finished.takeFirst().at(0).toBool());
        settings.setValue("qsl/clubLogApiKey","synthetic-legacy-key"); settings.sync();
        job.exportFile(path,"test-passphrase-long");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(finished.takeFirst().at(0).toBool());
        QFile before(path.toLocalFile()); QVERIFY(before.open(QIODevice::ReadOnly)); const auto data=before.readAll(); before.close();
        QVERIFY(!data.contains("synthetic-legacy-key"));
        QList<credentialtransfer::Entry> entries; QString error; int omitted=0;
        QVERIFY2(credentialtransfer::open(data,"test-passphrase-long",&entries,&error,&omitted),qPrintable(error));
        QCOMPARE(omitted,0); QCOMPARE(entries.size(),1); QCOMPARE(entries.first().service,QString("clublog-legacy-apikey"));
        QCOMPARE(entries.first().secret,QString("synthetic-legacy-key"));
        QByteArray invalid;
        QVERIFY(!credentialtransfer::seal({{"clublog-legacy-apikey",{}, {},"cl_personal-token"}},"test-passphrase-long",&invalid,&error));
        // A key created after the import starts must still win at write time.
        settings.remove("qsl/clubLogApiKey"); settings.sync(); job.importFile(path,"test-passphrase-long");
        settings.setValue("qsl/clubLogApiKey","late-local-key"); settings.sync();
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(finished.takeFirst().at(0).toBool());
        QCOMPARE(settings.value("qsl/clubLogApiKey").toString(),QString("late-local-key"));
        settings.setValue("qsl/clubLogApiKey","local-key"); settings.sync(); job.importFile(path,"test-passphrase-long");
        QCOMPARE(finished.size(),1); QVERIFY(finished.takeFirst().at(0).toBool());
        QCOMPARE(settings.value("qsl/clubLogApiKey").toString(),QString("local-key"));
        store.m_writeBackendForTest=[](const QString&,const QString&,const QString&,std::function<void(bool)> done){done(false);};
        settings.remove("qsl/clubLogApiKey"); settings.sync(); job.importFile(path,"test-passphrase-long");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(!finished.takeFirst().at(0).toBool());
        QVERIFY(!settings.contains("qsl/clubLogApiKey")); QVERIFY(!store.hasStoredOrPending("clublog-legacy-apikey"));
        store.m_writeBackendForTest=[&](const QString& id,const QString&,const QString& key,std::function<void(bool)> done){
            secureKey=key; QSettings s; s.setValue("credentials/"+id+"/stored",true); s.sync(); done(true);
        };
        settings.remove("qsl/clubLogApiKey"); settings.sync(); job.importFile(path,"test-passphrase-long");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(finished.takeFirst().at(0).toBool());
        QVERIFY(!settings.contains("qsl/clubLogApiKey")); QCOMPARE(secureKey,QString("synthetic-legacy-key")); QCOMPARE(loadedKey,secureKey);
        job.importFile(path,"test-passphrase-long"); QCOMPARE(finished.size(),1); QVERIFY(finished.takeFirst().at(0).toBool());
        const auto second=QUrl::fromLocalFile(dir.filePath("protected-again.json"));
        job.exportFile(second,"test-passphrase-long"); QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(finished.takeFirst().at(0).toBool());
        QFile reexport(second.toLocalFile()); QVERIFY(reexport.open(QIODevice::ReadOnly));
        entries.clear(); QVERIFY2(credentialtransfer::open(reexport.readAll(),"test-passphrase-long",&entries,&error),qPrintable(error));
        QCOMPARE(entries.size(),1); QCOMPARE(entries.first().secret,secureKey);
        settings.remove("qsl/clubLogApiKey"); settings.remove("credentials/clublog-legacy-apikey"); settings.sync();
    }

    void protectedTransferLegacyKeyChangedDuringExportAB()
    {
        if (!CredentialStore::compiledWithKeychain() || !vault::available()) QSKIP("keychain or OpenSSL unavailable");
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("source.sqlite")));
        QSettings settings; settings.remove("credentials");
        settings.setValue("credentials/lotw/stored",true); settings.setValue("credentials/lotw/account","TEST");
        settings.setValue("qsl/clubLogApiKey","first-key"); settings.sync();
        CredentialStore store("synthetic-legacy-race"); CredentialStore::ReadCallback pending;
        store.m_readBackendForTest=[&](const QString&,CredentialStore::ReadCallback done){pending=std::move(done);};
        CredentialTransferJob job(&store,&db); QSignalSpy finished(&job,&CredentialTransferJob::finished);
        const auto path=QUrl::fromLocalFile(dir.filePath("protected.json"));
        QFile existing(path.toLocalFile()); QVERIFY(existing.open(QIODevice::WriteOnly)); QCOMPARE(existing.write("previous"),qint64(8)); existing.close();
        job.exportFile(path,"test-passphrase-long"); QTRY_VERIFY_WITH_TIMEOUT(bool(pending),1000);
        settings.setValue("qsl/clubLogApiKey","changed-key"); settings.sync(); pending("synthetic-secret",{});
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(!finished.takeFirst().at(0).toBool());
        QVERIFY(existing.open(QIODevice::ReadOnly)); QCOMPARE(existing.readAll(),QByteArray("previous")); existing.close();
        settings.remove("credentials/lotw"); settings.remove("qsl/clubLogApiKey"); settings.sync();
    }

    void protectedTransferAllRegisteredServicesAB()
    {
        if (!CredentialStore::compiledWithKeychain() || !vault::available()) QSKIP("keychain or OpenSSL unavailable");
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase srcDb,dstDb;
        QVERIFY(srcDb.open(dir.filePath("source.sqlite"))); QVERIFY(dstDb.open(dir.filePath("destination.sqlite")));
        StationProfile station; station.uuid="portable-station"; station.name="Station"; station.stationCallsign="K1AAA";
        const auto srcId=srcDb.saveStationProfile(station); QVERIFY(srcId>0);
        StationProfile local; local.uuid="local-station"; local.name="Local"; local.stationCallsign="K1BBB";
        QVERIFY(dstDb.saveStationProfile(local)>0); const auto dstId=dstDb.saveStationProfile(station);
        QVERIFY(dstId>0); QVERIFY(dstId!=srcId);
        QSettings settings; settings.remove("credentials");
        QStringList expected;
        for (const auto& service : CredentialStore::knownServices()) {
            if (service.id==QLatin1String("cloud")) continue;
            expected << service.id;
            settings.setValue("credentials/"+service.id+"/stored",true);
            settings.setValue("credentials/"+service.id+"/account","ACCOUNT");
        }
        for (const auto& base : CredentialStore::profileServiceBases()) {
            const auto target=CredentialStore::profileService(base,srcId);
            settings.setValue("credentials/"+target+"/stored",true);
            settings.setValue("credentials/"+target+"/account","PROFILE");
            expected << CredentialStore::profileService(base,dstId);
        }
        settings.setValue("credentials/cloud/stored",true); settings.setValue("credentials/cloud/account","LOCAL-CLOUD"); settings.sync();
        CredentialStore source("synthetic-all-source"),destination("synthetic-all-destination");
        source.m_readBackendForTest=[](const QString& id,CredentialStore::ReadCallback done){done("synthetic-"+id,{});};
        CredentialTransferJob exportJob(&source,&srcDb); QSignalSpy exported(&exportJob,&CredentialTransferJob::finished);
        const auto path=QUrl::fromLocalFile(dir.filePath("all.json")); exportJob.exportFile(path,"test-passphrase-long");
        QTRY_COMPARE_WITH_TIMEOUT(exported.size(),1,5000); QVERIFY2(exported.first().at(0).toBool(),qPrintable(exported.first().at(1).toString()));
        settings.remove("credentials"); settings.setValue("credentials/cloud/stored",true); settings.setValue("credentials/cloud/account","LOCAL-CLOUD");
        settings.setValue("credentials/qrz/stored",true); settings.setValue("credentials/qrz/account","LOCAL-QRZ"); settings.sync();
        destination.m_presenceBackendForTest=[](const QString&,std::function<void(CredentialStore::Presence)> done){done(CredentialStore::Presence::Absent);};
        QStringList written; QMap<QString,QString> restoredSecrets;
        destination.m_writeBackendForTest=[&](const QString& id,const QString& account,const QString& secret,std::function<void(bool)> done){
            written << id; restoredSecrets.insert(id,secret); QSettings s; s.setValue("credentials/"+id+"/stored",true); s.setValue("credentials/"+id+"/account",account); s.sync(); done(true);
        };
        CredentialTransferJob importJob(&destination,&dstDb); importJob.setImportPreflight([]{return true;});
        QSignalSpy imported(&importJob,&CredentialTransferJob::finished); importJob.importFile(path,"test-passphrase-long");
        QTRY_COMPARE_WITH_TIMEOUT(imported.size(),1,5000); QVERIFY2(imported.first().at(0).toBool(),qPrintable(imported.first().at(1).toString()));
        expected.removeAll("qrz"); expected.sort(); written.sort(); QCOMPARE(written,expected);
        for (const auto& id : expected) {
            QString sourceId=id;
            for (const auto& base : CredentialStore::profileServiceBases())
                if (id==CredentialStore::profileService(base,dstId)) sourceId=CredentialStore::profileService(base,srcId);
            QCOMPARE(restoredSecrets.value(id),QString("synthetic-")+sourceId);
        }
        QCOMPARE(QSettings().value("credentials/qrz/account").toString(),QString("LOCAL-QRZ"));
        QCOMPARE(QSettings().value("credentials/cloud/account").toString(),QString("LOCAL-CLOUD"));
        imported.clear(); importJob.importFile(path,"test-passphrase-long");
        QCOMPARE(imported.size(),1); QVERIFY(imported.first().at(0).toBool());
        settings.remove("credentials"); settings.sync();
    }

    void protectedTransferUnknownStoredServiceAB()
    {
        if (!CredentialStore::compiledWithKeychain() || !vault::available()) QSKIP("keychain or OpenSSL unavailable");
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("source.sqlite")));
        QSettings settings; settings.remove("credentials/lotw"); settings.remove("credentials/future-service");
        settings.setValue("credentials/lotw/stored",true); settings.setValue("credentials/lotw/account","TEST"); settings.sync();
        CredentialStore store("synthetic-unknown-service");
        store.m_readBackendForTest=[](const QString&,CredentialStore::ReadCallback done){done("synthetic-secret",{});};
        CredentialTransferJob job(&store,&db); QSignalSpy finished(&job,&CredentialTransferJob::finished);
        const auto path=QUrl::fromLocalFile(dir.filePath("protected.json"));
        job.exportFile(path,"test-passphrase-long");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(finished.takeFirst().at(0).toBool());
        QFile original(path.toLocalFile()); QVERIFY(original.open(QIODevice::ReadOnly)); const auto before=original.readAll(); original.close();
        CredentialStore::ReadCallback pending; store.m_secretCache.clear();
        store.m_readBackendForTest=[&](const QString&,CredentialStore::ReadCallback done){pending=std::move(done);};
        job.exportFile(path,"test-passphrase-long"); QTRY_VERIFY_WITH_TIMEOUT(bool(pending),1000);
        settings.setValue("credentials/future-service/stored",true); settings.sync(); pending("synthetic-secret",{});
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(!finished.takeFirst().at(0).toBool());
        QVERIFY(original.open(QIODevice::ReadOnly)); QCOMPARE(original.readAll(),before); original.close();
        store.m_secretCache.clear();
        store.m_readBackendForTest=[](const QString&,CredentialStore::ReadCallback done){done("synthetic-secret",{});};
        job.exportFile(path,"test-passphrase-long");
        QCOMPARE(finished.size(),1); QVERIFY(!finished.takeFirst().at(0).toBool());
        QVERIFY(original.open(QIODevice::ReadOnly)); QCOMPARE(original.readAll(),before); original.close();
        job.exportAvailableFile(path,"test-passphrase-long");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(finished.takeFirst().at(0).toBool());
        QVERIFY(original.open(QIODevice::ReadOnly)); QList<credentialtransfer::Entry> entries; QString error; int omitted=0;
        QVERIFY(credentialtransfer::open(original.readAll(),"test-passphrase-long",&entries,&error,&omitted));
        QCOMPARE(omitted,1); QCOMPARE(entries.size(),1); QCOMPARE(entries.first().service,QString("lotw"));
        QVERIFY(settings.value("credentials/future-service/stored").toBool());
        settings.remove("credentials/future-service"); settings.remove("credentials/lotw"); settings.sync();
    }

    void protectedTransferPartialWriteRetryAB()
    {
        if (!CredentialStore::compiledWithKeychain() || !vault::available()) QSKIP("keychain or OpenSSL unavailable");
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        QSettings settings; settings.remove("credentials/lotw"); settings.remove("credentials/eqsl"); settings.sync();
        const QList<credentialtransfer::Entry> entries{{"lotw",{},"USER1","SECRET1"},{"eqsl",{},"USER2","SECRET2"}};
        QByteArray sealed; QString error; QVERIFY(credentialtransfer::seal(entries,"test-passphrase-long",&sealed,&error));
        const auto path=dir.filePath("credentials.json"); QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write(sealed),sealed.size()); file.close();
        CredentialStore store("synthetic-partial"); bool failEqsl=true; QStringList attempts;
        store.m_presenceBackendForTest=[](const QString&,std::function<void(CredentialStore::Presence)> done) { done(CredentialStore::Presence::Absent); };
        store.m_writeBackendForTest=[&](const QString& id,const QString& account,const QString&,std::function<void(bool)> done) {
            attempts << id; if (id=="eqsl" && failEqsl) { done(false); return; }
            QSettings s; s.setValue("credentials/"+id+"/stored",true); s.setValue("credentials/"+id+"/account",account); s.sync(); done(true);
        };
        CredentialTransferJob job(&store,&db); job.setImportPreflight([] { return true; });
        QSignalSpy finished(&job,&CredentialTransferJob::finished);
        QByteArray missing; QVERIFY(credentialtransfer::seal({{"eqsl","missing-profile","USER","SECRET"}},"test-passphrase-long",&missing,&error));
        QFile bad(dir.filePath("missing.json")); QVERIFY(bad.open(QIODevice::WriteOnly)); QCOMPARE(bad.write(missing),missing.size()); bad.close();
        job.importFile(QUrl::fromLocalFile(bad.fileName()),"test-passphrase-long");
        QCOMPARE(finished.size(),1); QVERIFY(!finished.takeFirst().at(0).toBool()); QVERIFY(attempts.isEmpty());
        job.importFile(QUrl::fromLocalFile(path),"test-passphrase-long");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(!finished.takeFirst().at(0).toBool());
        QCOMPARE(attempts,QStringList({"lotw","eqsl"})); QVERIFY(store.hasSecret("lotw")); QVERIFY(!store.hasSecret("eqsl"));
        failEqsl=false; job.importFile(QUrl::fromLocalFile(path),"test-passphrase-long");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(finished.takeFirst().at(0).toBool());
        QCOMPARE(attempts,QStringList({"lotw","eqsl","eqsl"})); QVERIFY(store.hasSecret("eqsl"));
        settings.remove("credentials/lotw"); settings.remove("credentials/eqsl"); settings.sync();
    }

    void protectedTransferPreparesHamHubOnlyWhenImportedAB()
    {
        if (!CredentialStore::compiledWithKeychain() || !vault::available()) QSKIP("keychain or OpenSSL unavailable");
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        QSettings settings; settings.remove("credentials/hamhub"); settings.sync();
        QByteArray envelope; QString error;
        QVERIFY(credentialtransfer::seal({{"hamhub",{},"TEST","synthetic-hamhub-secret"}},"synthetic-long-password",&envelope,&error));
        QFile file(dir.filePath("credentials.json")); QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write(envelope),qint64(envelope.size())); file.close();
        CredentialStore store("synthetic-hamhub"); int writes=0, preflights=0; bool ready=false;
        auto presence=CredentialStore::Presence::Present;
        store.m_presenceBackendForTest=[&](const QString&,std::function<void(CredentialStore::Presence)> done) {done(presence);};
        store.m_writeBackendForTest=[&](const QString& id,const QString& account,const QString&,std::function<void(bool)> done) {
            ++writes; QSettings s; s.setValue("credentials/"+id+"/stored",true); s.setValue("credentials/"+id+"/account",account); s.sync(); done(true);
        };
        CredentialTransferJob job(&store,&db); QSignalSpy finished(&job,&CredentialTransferJob::finished);
        job.setImportPreflight([]{return true;});
        job.setServicePreflight([&](const QString& service) { ++preflights; return ready && service=="hamhub"; });
        const auto path=QUrl::fromLocalFile(file.fileName());
        job.importFile(path,"synthetic-long-password");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(finished.takeFirst().at(0).toBool()); QCOMPARE(writes,0); QCOMPARE(preflights,0);
        presence=CredentialStore::Presence::Absent;
        job.importFile(path,"synthetic-long-password");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(!finished.takeFirst().at(0).toBool()); QCOMPARE(writes,0); QCOMPARE(preflights,1);
        ready=true; job.importFile(path,"synthetic-long-password");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(finished.takeFirst().at(0).toBool()); QCOMPARE(writes,1); QCOMPARE(preflights,2);
        job.importFile(path,"synthetic-long-password");
        QCOMPARE(finished.size(),1); QVERIFY(finished.takeFirst().at(0).toBool()); QCOMPARE(writes,1); QCOMPARE(preflights,2);
        settings.remove("credentials/hamhub"); settings.sync();
    }

    void profileAccounts()
    {
        // Un profilo con il suo account QRZ Logbook: i suoi QSO usano quello,
        // gli altri profili quello generale.
        QCOMPARE(CredentialStore::profileService(QStringLiteral("qrzlogbook"), 3), QString("qrzlogbook@3"));
        QCOMPARE(CredentialStore::profileService(QStringLiteral("qrzlogbook"), 0), QString("qrzlogbook"));
        QCOMPARE(CredentialStore::profileOf(QStringLiteral("eqsl@12")), qint64(12));
        QCOMPARE(CredentialStore::profileOf(QStringLiteral("eqsl")), qint64(0));
        QVERIFY(CredentialStore::profileServiceBases().contains(QStringLiteral("eqsl")));

        // "stored" e' quello che dice il file delle impostazioni: qui lo si scrive
        // a mano, senza passare dal portachiavi.
        QSettings().setValue(QStringLiteral("credentials/qrzlogbook@3/stored"), true);
        QSettings().setValue(QStringLiteral("credentials/qrzlogbook@3/account"), QStringLiteral("II8XYZ"));
        QCOMPARE(m_store->serviceFor(QStringLiteral("qrzlogbook"), 3), QString("qrzlogbook@3"));
        QCOMPARE(m_store->serviceFor(QStringLiteral("qrzlogbook"), 4), QString("qrzlogbook"));
        QCOMPARE(m_store->serviceFor(QStringLiteral("qrzlogbook"), 0), QString("qrzlogbook"));

        const QVariantList rows = m_store->profileServices(3);
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows.at(0).toMap().value("id").toString(), QString("qrzlogbook@3"));
        QCOMPARE(rows.at(0).toMap().value("account").toString(), QString("II8XYZ"));
        QVERIFY(rows.at(0).toMap().value("stored").toBool());
        QCOMPARE(rows.at(1).toMap().value("id").toString(), QString("eqsl@3"));
        QVERIFY(!rows.at(1).toMap().value("stored").toBool());
        QVERIFY(m_store->profileServices(0).isEmpty());
        QSettings().remove(QStringLiteral("credentials/qrzlogbook@3"));
    }

    void pendingClubLogReplacementCannotReadAnOldToken()
    {
        QSettings settings;
        settings.setValue(QStringLiteral("credentials/clublog/stored"), true);
        settings.setValue(QStringLiteral("credentials/clublog/replacementPending"), true);
        settings.sync();
        QVERIFY(!m_store->hasSecret(QStringLiteral("clublog")));
        bool done = false;
        QString value, error;
        m_store->readSecret(QStringLiteral("clublog"), [&](const QString& secret, const QString& failure) {
            value = secret; error = failure; done = true;
        });
        QVERIFY(done);
        QVERIFY(value.isEmpty());
        QVERIFY(!error.isEmpty());
        settings.remove(QStringLiteral("credentials/clublog"));
    }

    void overlappingClubLogChangesAreRejected()
    {
        const QString service = QStringLiteral("clublog");
        QSettings settings;
        settings.setValue(QStringLiteral("credentials/clublog/account"), QStringLiteral("old-account"));
        settings.setValue(QStringLiteral("credentials/clublog/stored"), true);
        settings.sync();
        m_store->setBusy(service, true);
        QSignalSpy spy(m_store, &CredentialStore::finished);
        m_store->save(service, QStringLiteral("new-account"), QStringLiteral("cl_fixture"));
        QCOMPARE(spy.size(), 1);
        QVERIFY(!spy.takeFirst().at(1).toBool());
        m_store->remove(service);
        QCOMPARE(spy.size(), 1);
        QVERIFY(!spy.takeFirst().at(1).toBool());
        QCOMPARE(m_store->account(service), QStringLiteral("old-account"));
        QVERIFY(m_store->hasSecret(service));
        QVERIFY(!settings.value(QStringLiteral("credentials/clublog/replacementPending")).toBool());
        m_store->setBusy(service, false);
        settings.remove(QStringLiteral("credentials/clublog"));
    }

    void removedClubLogCredentialCannotBeReadFromCache()
    {
        const QString service = QStringLiteral("clublog");
        QSettings settings;
        settings.remove(QStringLiteral("credentials/clublog"));
        settings.sync();
        m_store->m_secretCache.insert(service, QStringLiteral("cl_old_fixture"));
        bool done = false;
        m_store->readSecret(service, [&](const QString& secret, const QString& error) {
            QVERIFY(secret.isEmpty());
            QVERIFY(!error.isEmpty());
            done = true;
        });
        QVERIFY(done);
        m_store->m_secretCache.remove(service);
    }

    void simultaneousReadsShareBackendAndRejectStaleResults()
    {
        if (!CredentialStore::compiledWithKeychain()) QSKIP("built without qtkeychain");
        CredentialStore store(QStringLiteral("isolated-mock"));
        QList<CredentialStore::ReadCallback> backendReplies;
        store.m_readBackendForTest = [&](const QString&, CredentialStore::ReadCallback reply) {
            backendReplies.append(std::move(reply));
        };
        QStringList received;
        auto collect = [&](const QString& value, const QString&) { received << value; };
        store.readSecret("qrz", collect);
        store.readSecret("qrz", collect);
        QCOMPARE(backendReplies.size(), 1);
        backendReplies.takeFirst()("first", {});
        QCOMPARE(received, QStringList({"first", "first"}));
        store.m_secretCache.remove("qrz");
        store.readSecret("qrz", collect);
        QCOMPARE(backendReplies.size(), 1);
        ++store.m_secretGeneration["qrz"];
        store.m_secretCache.insert("qrz", "replacement");
        backendReplies.takeFirst()("stale", {});
        QCOMPARE(received.last(), QString());
        QCOMPARE(store.m_secretCache.value("qrz"), QString("replacement"));
    }

    void stuckReadTimesOutAndLateReplyCannotAffectRetry()
    {
        if (!CredentialStore::compiledWithKeychain()) QSKIP("built without qtkeychain");
        CredentialStore store(QStringLiteral("isolated-timeout"));
        store.m_readTimeoutMs = 30;
        QList<CredentialStore::ReadCallback> replies;
        store.m_readBackendForTest = [&](const QString&, CredentialStore::ReadCallback reply) { replies << reply; };
        int completed = 0;
        QString firstError, retryValue;
        store.readSecret("qrz", [&](const QString&, const QString& error) { firstError = error; ++completed; });
        QTRY_COMPARE_WITH_TIMEOUT(completed, 1, 1000);
        QVERIFY(firstError.contains("did not respond"));
        QCOMPARE(store.m_pendingReads.size(), 0);
        store.readSecret("qrz", [&](const QString& value, const QString&) { retryValue = value; ++completed; });
        QCOMPARE(replies.size(), 2);
        replies[0]("stale", {});
        QCOMPARE(completed, 1);
        replies[1]("fresh", {});
        QCOMPARE(completed, 2);
        QCOMPARE(retryValue, QString("fresh"));
        QCOMPARE(store.m_secretCache.value("qrz"), QString("fresh"));
    }

    void deletingClubLogCredentialBlocksReadsBeforeKeystoreCompletes()
    {
        const QString service = QStringLiteral("clublog");
        QSettings settings;
        settings.setValue(QStringLiteral("credentials/clublog/stored"), true);
        settings.sync();
        CredentialStore isolated(QStringLiteral("DecoDXLog-test-delete-%1").arg(QCoreApplication::applicationPid()));
        isolated.m_secretCache.insert(service, QStringLiteral("cl_old_fixture"));
        isolated.remove(service);
        settings.sync();
        QVERIFY(settings.value(QStringLiteral("credentials/clublog/replacementPending")).toBool());
        QVERIFY(!isolated.hasSecret(service));
        bool done = false;
        isolated.readSecret(service, [&](const QString& secret, const QString& error) {
            QVERIFY(secret.isEmpty());
            QVERIFY(!error.isEmpty());
            done = true;
        });
        QVERIFY(done);
        settings.remove(QStringLiteral("credentials/clublog"));
        settings.sync();
    }

    void saveReadRemove()
    {
        if (!m_store->available())
            QSKIP("built without qtkeychain");

        QSignalSpy spy(m_store, &CredentialStore::finished);
        m_store->save(QStringLiteral("qrz"), QStringLiteral(" IU8LMC "), m_secret);
        if (!waitFinished(spy))
            QSKIP("no response from the system keystore");
        if (!spy.first().at(1).toBool())
            QSKIP(qPrintable("no usable system keystore: " + spy.first().at(2).toString()));

        QCOMPARE(m_store->account(QStringLiteral("qrz")), QString("IU8LMC"));
        QVERIFY(m_store->hasSecret(QStringLiteral("qrz")));

        // Nel file delle impostazioni il segreto non c'e'.
        QSettings().sync();
        QFile ini(QSettings().fileName());
        QVERIFY(ini.open(QIODevice::ReadOnly));
        QVERIFY(!QString::fromUtf8(ini.readAll()).contains(QStringLiteral("s3cr3t")));

        QString read, error;
        bool done = false;
        m_store->readSecret(QStringLiteral("qrz"), [&](const QString& s, const QString& e) {
            read = s;
            error = e;
            done = true;
        });
        QTRY_VERIFY_WITH_TIMEOUT(done, 10000);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(read, m_secret);

        // A: concurrent requests for one service share one keystore job.
        m_store->m_secretCache.remove(QStringLiteral("qrz"));
        int completed = 0;
        QStringList values;
        for (int i = 0; i < 2; ++i) {
            m_store->readSecret(QStringLiteral("qrz"), [&](const QString& value, const QString& failure) {
                if (failure.isEmpty()) values << value;
                ++completed;
            });
        }
        QCOMPARE(m_store->m_pendingReads.size(), 1);
        QCOMPARE(m_store->m_pendingReads.cbegin().value().size(), 2);
        QTRY_COMPARE_WITH_TIMEOUT(completed, 2, 10000);
        QCOMPARE(values, QStringList({m_secret, m_secret}));

        // B: a read started before replacement must not overwrite a new cache.
        m_store->m_secretCache.remove(QStringLiteral("qrz"));
        completed = 0;
        QString staleError;
        m_store->readSecret(QStringLiteral("qrz"), [&](const QString&, const QString& failure) {
            staleError = failure; ++completed;
        });
        ++m_store->m_secretGeneration[QStringLiteral("qrz")];
        m_store->m_secretCache.insert(QStringLiteral("qrz"), QStringLiteral("new-fixture"));
        QTRY_COMPARE_WITH_TIMEOUT(completed, 1, 10000);
        QVERIFY(!staleError.isEmpty());
        QCOMPARE(m_store->m_secretCache.value(QStringLiteral("qrz")), QString("new-fixture"));
        m_store->m_secretCache.remove(QStringLiteral("qrz"));

        // Un segreto vuoto cambia l'account e lascia il segreto.
        spy.clear();
        m_store->save(QStringLiteral("qrz"), QStringLiteral("IU8LMC/P"), QString());
        QVERIFY(waitFinished(spy));
        QCOMPARE(m_store->account(QStringLiteral("qrz")), QString("IU8LMC/P"));
        QVERIFY(m_store->hasSecret(QStringLiteral("qrz")));

        spy.clear();
        m_store->remove(QStringLiteral("qrz"));
        QVERIFY(waitFinished(spy));
        QVERIFY(spy.first().at(1).toBool());
        QVERIFY(!m_store->hasSecret(QStringLiteral("qrz")));
        QVERIFY(m_store->account(QStringLiteral("qrz")).isEmpty());

        // Dopo la rimozione verify() non lo dichiara piu'.
        spy.clear();
        m_store->verify(QStringLiteral("qrz"));
        QVERIFY(waitFinished(spy));
        QVERIFY(!spy.first().at(1).toBool());
        QVERIFY(!m_store->hasSecret(QStringLiteral("qrz")));
    }
};

QTEST_GUILESS_MAIN(TestCredentials)
#include "tst_credentials.moc"
