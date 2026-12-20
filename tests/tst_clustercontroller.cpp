// Cluster nell'applicazione: spot arricchiti dal log e dal cty.csv, filtri, regole
// d'avviso e messaggi a Decodium (spot e tune) su un DecoLink vero.
#include "app/ClusterController.h"
#include "core/DecoLinkServer.h"
#include "core/LogDatabase.h"
#include "core/CredentialStore.h"
#include "core/CredentialTransferJob.h"
#include "core/SettingsTransfer.h"
#include "core/SecretVault.h"
#include "core/Modes.h"

#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>

using namespace decolog::core;
using decolog::app::ClusterController;
using decolog::app::SpotModel;

namespace {

class Client {
public:
    QTcpSocket socket;
    QList<QJsonObject> received;

    bool connectTo(quint16 port)
    {
        socket.connectToHost(QHostAddress::LocalHost, port);
        return socket.waitForConnected(3000);
    }
    void send(const QJsonObject& o) { socket.write(QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n'); }
    std::optional<QJsonObject> waitFor(const QString& type, int timeoutMs = 3000)
    {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < timeoutMs) {
            for (qsizetype i = m_consumed; i < received.size(); ++i) {
                if (received.at(i).value("type").toString() == type) {
                    m_consumed = i + 1;
                    return received.at(i);
                }
            }
            if (!socket.waitForReadyRead(50))
                QCoreApplication::processEvents();
            m_buffer += socket.readAll();
            qsizetype nl;
            while ((nl = m_buffer.indexOf('\n')) >= 0) {
                received << QJsonDocument::fromJson(m_buffer.left(nl)).object();
                m_buffer.remove(0, nl + 1);
            }
        }
        return std::nullopt;
    }

private:
    QByteArray m_buffer;
    qsizetype m_consumed{0};
};

} // namespace

class TestClusterController : public QObject {
    Q_OBJECT

private slots:
    void automaticSpotAndPreviewHonourSilentOutput()
    {
        const auto restore = qScopeGuard([] { qputenv("DECODXLOG_TEST_SILENT", "1"); });
        QStringList spoken;
        ClusterController::Context ctx;
        ctx.testVoiceOutput = [&](const QString& phrase) { spoken << phrase; };
        ClusterController cluster(std::move(ctx));
        cluster.setVoiceEnabled(true);
        cluster.saveAlertRule({{"name", "Speech fixture"}, {"popup", true}, {"voice", true}});
        QSignalSpy alerts(&cluster, &ClusterController::alertRaised);

        // Only the injected recorder can receive the unmuted positive controls.
        qputenv("DECODXLOG_TEST_SILENT", "0");
        cluster.testVoice();
        cluster.injectLine("DX de IK1AAA: 14025.0 K1XYZ CW 1200Z");
        QCOMPARE(alerts.count(), 1);
        QCOMPARE(spoken.size(), 2);
        cluster.setMuted(true);
        cluster.testVoice();
        QCOMPARE(spoken.size(), 2);

        qputenv("DECODXLOG_TEST_SILENT", "1");
        cluster.setMuted(false);
        cluster.saveAlertRule({{"name", "Sound fixture"}, {"popup", true}, {"sound", true}});
        QSignalSpy popups(&cluster, &ClusterController::alertNotify);
        cluster.testVoice();
        cluster.injectLine("DX de IK1AAA: 14025.0 K2XYZ CW 1200Z");
        QCOMPARE(alerts.count(), 2);
        QCOMPARE(popups.count(), 1);
        QVERIFY(popups.first().at(3).toBool());
        QVERIFY(!popups.first().at(4).toBool());
        QCOMPARE(spoken.size(), 2);
        QSettings().clear();
    }

#ifndef Q_OS_WIN
    void silentSpeechDoesNotLaunchSystemProgram()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile stub(dir.filePath("say"));
        QVERIFY(stub.open(QIODevice::WriteOnly));
        stub.write(R"SH(#!/bin/sh
printf '%s\n' "$*" >> "$DECOLOG_SPEECH_TRACE"
)SH");
        stub.close();
        QVERIFY(stub.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));

        const QByteArray previousPath = qgetenv("PATH");
        const QByteArray previousTrace = qgetenv("DECOLOG_SPEECH_TRACE");
        const auto restore = qScopeGuard([&] {
            qputenv("DECODXLOG_TEST_SILENT", "1");
            qputenv("PATH", previousPath);
            if (previousTrace.isNull()) qunsetenv("DECOLOG_SPEECH_TRACE");
            else qputenv("DECOLOG_SPEECH_TRACE", previousTrace);
        });
        QFile trace(dir.filePath("attempts"));
        qputenv("PATH", QFile::encodeName(dir.path()));
        qputenv("DECOLOG_SPEECH_TRACE", QFile::encodeName(trace.fileName()));
        VoiceAnnouncer voice;
        QCOMPARE(voice.backend(), stub.fileName());
        qputenv("DECODXLOG_TEST_SILENT", "1");
        voice.say("SILENT_BEFORE");
        qputenv("DECODXLOG_TEST_SILENT", "0");
        voice.say("POSITIVE_CONTROL");
        qputenv("DECODXLOG_TEST_SILENT", "1");
        voice.say("SILENT_AFTER");
        // A second control behind the test utterance drains the FIFO without
        // timing a negative assertion or ever calling the real system voice.
        qputenv("DECODXLOG_TEST_SILENT", "0");
        voice.say("END_OF_QUEUE");
        const auto attempts = [&] {
            if (!trace.open(QIODevice::ReadOnly)) return QByteArray();
            const QByteArray result = trace.readAll();
            trace.close();
            return result;
        };
        QTRY_VERIFY_WITH_TIMEOUT(attempts().contains("END_OF_QUEUE"), 3000);
        const QByteArray result = attempts();
        QVERIFY(result.contains("POSITIVE_CONTROL"));
        QVERIFY(!result.contains("SILENT"));
    }
#endif

    void explicitBandRoutingDoesNotChangeEntryOrFallback()
    {
        QSettings().remove("cluster/bandRadioRoutes"); QSettings().remove("cluster/bandRotorRoutes"); QSettings().remove("cluster/autoPointRotor"); QSettings().remove("cluster/routeBandChanges");
        LogDatabase db; QVERIFY(db.open(":memory:")); int chosen=0, defaultCalls=0, entries=0, lookups=0; double mhz=0; QString mode; bool connected=true;
        int pointed=0, rotorNumber=0; QString rotorBand;
        ClusterController::Context ctx; ctx.db=&db;
        ctx.tuneRadio=[&](double,const QString&) { ++defaultCalls; return true; };
        ctx.tuneRadioDirect=[&](int radio,double frequency,const QString& requested, ClusterController::Context::RouteReply done) { chosen=radio; mhz=frequency; mode=requested; done(connected ? QString() : QStringLiteral("offline")); };
        ctx.pointRotorDirect=[&](int rotor,double azimuth,const QString& band,const QString&) { ++pointed; rotorNumber=rotor; rotorBand=band; return azimuth==123; };
        ctx.prepareQso=[&](const QVariantMap&) { ++entries; }; ctx.lookup=[&](const QString&, const QString&) { ++lookups; };
        ClusterController cluster(std::move(ctx)); cluster.setMuted(true);
        cluster.injectLine("DX de IK1AAA: 144174.0 K1XYZ FT8 1200Z");
        auto* model=qobject_cast<SpotModel*>(cluster.spots()); QVERIFY(model); QCOMPARE(model->count(),1);
        const QString key=model->get(0).value("spotKey").toString(); QSignalSpy picked(&cluster,&ClusterController::spotPicked);
        cluster.setBandRadioRoute("2m",2); cluster.tune(key);
        QCOMPARE(chosen,2); QCOMPARE(mhz,144.174); QCOMPARE(mode,QString("FT8"));
        QCOMPARE(defaultCalls,0); QCOMPARE(entries,0); QCOMPARE(lookups,0); QCOMPARE(picked.count(),0);
        QCOMPARE(cluster.routeBandChange(144.3,"SSB"),-1); cluster.setRouteBandChanges(true);
        QCOMPARE(cluster.routeBandChange(144.3,"SSB"),1); QCOMPARE(chosen,2); QCOMPARE(mhz,144.3);
        QCOMPARE(cluster.routeBandChange(14.2,"SSB"),-1); cluster.setRouteBandChanges(false);
        connected=false; cluster.tune(key); QCOMPARE(defaultCalls,0); QCOMPARE(entries,0); QVERIFY(cluster.lastRoute().contains("not sent"));
        connected=true; cluster.tuneOnRadio(key,1); QCOMPARE(chosen,1); QCOMPARE(defaultCalls,0);
        EnrichedSpot spot; spot.spot.dxCall="K1ABC"; spot.spot.band="2m"; spot.spot.mode="CW"; spot.spot.freqKhz=144100;
        spot.spot.time=QDateTime::currentDateTimeUtc(); spot.hasPosition=true; spot.azimuth=123; bool added=false; model->add(spot,&added); QVERIFY(added);
        const QString positionedKey=spot.key(); cluster.setBandRotorRoute("2m",2);
        cluster.tune(positionedKey); QCOMPARE(pointed,0); // automatic pointing starts disabled
        cluster.setAutoPointRotor(true); cluster.tune(positionedKey); QCOMPARE(pointed,1); QCOMPARE(rotorNumber,2); QCOMPARE(rotorBand,QString("2m"));
        connected=false; cluster.tune(positionedKey); QCOMPARE(pointed,1); // no movement on failed radio routing
        cluster.pointSpotRotor(positionedKey,1); QCOMPARE(pointed,2); QCOMPARE(rotorNumber,1); connected=true;
        cluster.setBandRadioRoute("2m",0); cluster.tune(key); QCOMPARE(defaultCalls,1); QCOMPARE(entries,1); QCOMPARE(lookups,1); QCOMPARE(picked.count(),1);
        cluster.setAutoPointRotor(false); cluster.setBandRotorRoute("2m",0);
        QSettings().remove("cluster/bandRadioRoutes"); QSettings().remove("cluster/bandRotorRoutes"); QSettings().remove("cluster/autoPointRotor"); QSettings().remove("cluster/routeBandChanges");
    }
    void filteredSpotNotificationHonoursClusterFilter()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ClusterController::Context ctx; ctx.db=&db;
        ClusterController cluster(std::move(ctx)); cluster.setFilter({{"bands",QStringList{"40m"}}});
        QStringList seen; connect(&cluster,&ClusterController::filteredSpotObserved,this,[&](const EnrichedSpot& e) { seen << e.spot.dxCall; });
        cluster.injectLine("DX de IK1AAA: 14025.0 3Y0J CW 1200Z"); QVERIFY(seen.isEmpty());
        cluster.injectLine("DX de IK1AAA: 7025.0 3Y0K CW 1200Z"); QCOMPARE(seen,QStringList({"3Y0K"}));
        cluster.setFilter({});
    }
    void campaignRankingUsesVisibleFreshSpots()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ClusterController::Context ctx; ctx.db=&db;
        ClusterController cluster(std::move(ctx)); cluster.setFilter({{"maxAgeMinutes",60}}); cluster.setAssistantPreferences({});
        auto* model=qobject_cast<SpotModel*>(cluster.spots()); QVERIFY(model);
        const QDateTime now=QDateTime::currentDateTimeUtc(); bool isNew=false;
        auto add=[&](const QString& call,const QString& band,const QString& mode,int age,int status) {
            EnrichedSpot e; e.spot.dxCall=call; e.spot.band=band; e.spot.mode=mode; e.spot.time=now.addSecs(-age); e.spot.freqKhz=band=="20m"?14025:7025; e.status=status; model->add(e,&isNew);
        };
        add("3Y0J","20m","CW",60,StatusNewDxcc); add("3Y0K","40m","CW",60,0);
        add("3Y0L","20m","FT8",31*60,StatusNewDxcc); add("K1XYZ","20m","CW",60,StatusNewDxcc);
        dxcampaign::Campaign c; c.title="Fixture"; c.calls={"3Y0J","3Y0K","3Y0L"}; c.start=now.date().addDays(-1); c.end=now.date();
        c.source="fixture"; c.verifiedAt=now; c.bands={"20m","40m"}; c.modes={"CW","FT8"};
        const auto ranked=cluster.campaignRecommendations(c,30); QCOMPARE(ranked.size(),2);
        QCOMPARE(ranked.first().toMap().value("call").toString(),QString("3Y0J"));
        QCOMPARE(ranked.first().toMap().value("spotKey").toString(),QString("3Y0J|20m|CW"));
        QVERIFY(ranked.first().toMap().value("reasons").toStringList().contains("new DXCC"));
        cluster.setFilter({{"bands",QStringList{"40m"}},{"maxAgeMinutes",60}});
        const auto filtered=cluster.campaignRecommendations(c,30); QCOMPARE(filtered.size(),1); QCOMPARE(filtered.first().toMap().value("call").toString(),QString("3Y0K"));
        c.archived=true; QVERIFY(cluster.campaignRecommendations(c,30).isEmpty());
        cluster.setFilter({});
    }
    void initTestCase()
    {
        qputenv("DECODXLOG_TEST_SILENT", "1");
        // Impostazioni e cache in una cartella di prova, non in quelle di DecoDXLog.
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("DecoDXLogTest");
        QCoreApplication::setApplicationName("tst_clustercontroller");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings().clear();
    }

    void portableClusterSettingsControllerAB()
    {
        using namespace decolog::core::settingstransfer;
        QSettings settings; settings.clear(); settings.sync();
        QVariantMap beforeFilter,beforeSaved,beforeAssistant; QVariantList beforeRules; QByteArray json;
        {
            ClusterController source({});
            source.setFilter({{"bands",QStringList{"60m"}},{"modes",QStringList{"FT8"}},{"onlyLotw",true}});
            source.saveFilter("60m FT8");
            source.saveAlertRule({{"name","Fixture alert"},{"enabled",true},{"voice",false},{"decodium",false},
                                  {"popup",true},{"filter",source.filter()}});
            auto preferences=source.assistantPreferences(); preferences["newEntityWeight"]=73;
            preferences["availableRadios"]=QStringList{"IC-9700"}; source.setAssistantPreferences(preferences);
            beforeFilter=source.filter(); beforeSaved=source.savedFilters(); beforeRules=source.alertRules();
            beforeAssistant=source.assistantPreferences(); settings.sync(); json=exportSettings(settings);
        }
        settings.clear(); settings.sync();
        {
            ClusterController baseline({});
            QVERIFY(baseline.filter()!=beforeFilter);
            QVERIFY(!baseline.savedFilters().contains("60m FT8"));
        }
        QVariantMap portable; QString error; QVERIFY2(readSettings(json,&portable,&error),qPrintable(error));
        for (const auto* key : {"cluster/filter","cluster/savedFilters","cluster/rules","cluster/assistantPreferences"})
            QVERIFY2(portable.contains(QLatin1String(key)),key);
        importSettings(settings,portable); settings.sync(); QVERIFY(settings.status()==QSettings::NoError);
        {
            ClusterController restored({});
            QCOMPARE(QJsonDocument::fromVariant(restored.filter()).object(),QJsonDocument::fromVariant(beforeFilter).object());
            QCOMPARE(QJsonDocument::fromVariant(restored.savedFilters()).object(),QJsonDocument::fromVariant(beforeSaved).object());
            QCOMPARE(QJsonDocument::fromVariant(restored.alertRules()).array(),QJsonDocument::fromVariant(beforeRules).array());
            QCOMPARE(QJsonDocument::fromVariant(restored.assistantPreferences()).object(),QJsonDocument::fromVariant(beforeAssistant).object());
            EnrichedSpot spot; spot.spot.band="60m"; spot.spot.mode="FT8"; spot.status=StatusLotwUser;
            QVERIFY(restored.acceptsSpot(spot)); spot.spot.band="20m"; QVERIFY(!restored.acceptsSpot(spot));
            restored.setFilter({}); QVERIFY(restored.acceptsSpot(spot));
            restored.applySavedFilter("60m FT8"); QVERIFY(!restored.acceptsSpot(spot));
            spot.spot.band="60m"; QVERIFY(restored.acceptsSpot(spot));
        }
        settings.clear(); settings.sync();
    }

    void protectedCommandsRestoreAB()
    {
        ClusterController::Context ctx; ClusterController cluster(std::move(ctx));
        const auto id=cluster.addSource({{"name","Fixture"},{"type","cluster"},{"host","example.invalid"},
                                         {"port",7300},{"login","K1AAA"},{"commands",""},{"enabled",false}});
        QVERIFY(!id.isEmpty());
        const QVariantMap source{{"id",id},{"type","cluster"},{"host","example.invalid"},{"port",7300},{"login","K1AAA"}};
        auto wrong=source; wrong["host"]="other.invalid";
        QVERIFY(!cluster.restoreProtectedCommands(wrong,"synthetic command"));
        QVERIFY(cluster.restoreProtectedCommands(source,"synthetic command"));
        QVERIFY(!cluster.restoreProtectedCommands(source,"replacement"));
        const auto rows=cluster.sources(); QCOMPARE(rows.size(),1);
        QCOMPARE(rows.first().toMap().value("commands").toString(),QString("synthetic command"));
        QVERIFY(!rows.first().toMap().value("enabled").toBool());
        cluster.removeSource(id);
    }

    void importedSourceDoesNotConnectUntilEnabledAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db;
        const auto log=dir.filePath("log.sqlite"); QVERIFY(db.open(log));
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0));
        QSettings source(dir.filePath("source.ini"),QSettings::IniFormat), destination;
        const auto previous=destination.value("cluster/sources");
        const bool existed=destination.contains("cluster/sources");
        const auto restore=qScopeGuard([&] { if (existed) destination.setValue("cluster/sources",previous); else destination.remove("cluster/sources"); destination.sync(); });
        destination.remove("cluster/sources"); destination.sync();
        QJsonObject row{{"id","imported-fixture"},{"name","fixture"},{"type","cluster"},
                        {"host","127.0.0.1"},{"port",int(server.serverPort())},
                        {"login","K1AAA"},{"enabled",true},{"commands",""}};
        source.setValue("cluster/sources",QString::fromUtf8(QJsonDocument(QJsonArray{row}).toJson(QJsonDocument::Compact)));
        QString error; const auto json=exportSettings(source);
        QVERIFY2(stageImport(destination,json,log,false,&error),qPrintable(error));
        QVERIFY2(applyStagedImport(destination,db,log,&error,dir.filePath("resources")),qPrintable(error));
        ClusterController::Context ctx; ClusterController cluster(std::move(ctx));
        cluster.start();
        QCOMPARE(cluster.sources().size(),1);
        QVERIFY(!cluster.sources().first().toMap().value("enabled").toBool());
        QVERIFY(!server.waitForNewConnection(300));
        cluster.setSourceEnabled("imported-fixture",true);
        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(),3000);
        cluster.setSourceEnabled("imported-fixture",false);
    }

    void protectedCommandsControllerRoundTripAB()
    {
        if (!CredentialStore::compiledWithKeychain() || !vault::available()) QSKIP("keychain or OpenSSL unavailable");
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        CredentialStore credentials("synthetic-cluster-transfer");
        ClusterController::Context ctx; ClusterController cluster(std::move(ctx));
        auto source=QVariantMap{{"name","Fixture"},{"type","cluster"},{"host","example.invalid"},
                                {"port",7300},{"login","K1AAA"},{"commands","set test-synthetic-secret"},{"enabled",false}};
        const auto id=cluster.addSource(source); QVERIFY(!id.isEmpty());
        CredentialTransferJob job(&credentials,&db); QSignalSpy finished(&job,&CredentialTransferJob::finished);
        job.setImportPreflight([] { return true; });
        job.setClusterCommandsImporter([&](const QVariantMap& expected,const QString& commands) {
            return cluster.restoreProtectedCommands(expected,commands);
        });
        const auto path=QUrl::fromLocalFile(dir.filePath("protected.json"));
        job.exportFile(path,"synthetic-passphrase");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY2(finished.first().at(0).toBool(),qPrintable(finished.first().at(1).toString())); finished.clear();
        QFile protectedFile(path.toLocalFile()); QVERIFY(protectedFile.open(QIODevice::ReadOnly));
        QVERIFY(!protectedFile.readAll().contains("test-synthetic-secret")); protectedFile.close();
        source["commands"]=""; cluster.updateSource(id,source);
        job.importFile(path,"synthetic-passphrase");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY2(finished.first().at(0).toBool(),qPrintable(finished.first().at(1).toString())); finished.clear();
        QCOMPARE(cluster.sources().first().toMap().value("commands").toString(),QString("set test-synthetic-secret"));
        QVERIFY(!cluster.sources().first().toMap().value("enabled").toBool());
        source["commands"]="local command"; cluster.updateSource(id,source);
        job.importFile(path,"synthetic-passphrase");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(finished.first().at(0).toBool());
        QCOMPARE(cluster.sources().first().toMap().value("commands").toString(),QString("local command"));
        cluster.removeSource(id);
    }

    void spotsAlertsAndDecodium()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        db.insertQso({{"CALL", "JA1XX"}, {"QSO_DATE", "20260101"}, {"TIME_ON", "1200"}, {"BAND", "20m"},
                      {"MODE", "FT8"}, {"DXCC", "339"}}, "import");

        Countries countries;
        QFile cty(":/decolog/cty.csv");
        QVERIFY(cty.open(QIODevice::ReadOnly));
        QVERIFY(countries.load(cty.readAll()));

        DecoLinkServer link;
        link.workedRows = [] { return QList<QJsonArray>{}; };
        link.awardState = [] { return QJsonObject{}; };
        link.resolveQuery = [](const QJsonObject&) { return QJsonArray{}; };
        QVERIFY(link.start(0));

        QStringList activity;
        QString looked;
        // La radio finta: si segna dove le e' stato detto di andare.
        double radioMhz = 0;
        QString radioMode;
        QString radioCatMode;
        bool radioThere = true;
        ClusterController::Context ctx;
        ctx.db = &db;
        ctx.countries = &countries;
        ctx.decoLink = &link;
        ctx.stationCall = [] { return QStringLiteral("IU8LMC"); };
        ctx.stationGrid = [] { return QStringLiteral("JN71DC"); };
        ctx.propagationForecast = [](const QString&, const QString& band, const QString&) {
            if (band == QStringLiteral("20m"))
                return QVariantMap{{QStringLiteral("available"), true},
                                   {QStringLiteral("quality"), 3},
                                   {QStringLiteral("engine"), QStringLiteral("voacap")}};
            return QVariantMap{{QStringLiteral("available"), false}};
        };
        ctx.activity = [&activity](const QString& cat, const QString& text, const QString&) { activity << cat + ": " + text; };
        ctx.lookup = [&looked](const QString& call, const QString&) { looked = call; };
        ctx.tuneRadio = [&](double mhz, const QString& mode) {
            if (!radioThere)
                return false;
            radioMhz = mhz;
            radioMode = mode;
            radioCatMode = modes::catForClusterSpot(mode, mhz);
            return true;
        };
        ClusterController cluster(std::move(ctx));
        cluster.setMuted(true);

        Client decodium;
        QVERIFY(decodium.connectTo(link.port()));
        decodium.send({{"type", "hello"}, {"app", "Decodium"}, {"version", "test"}, {"protocol", 1}});
        QVERIFY(decodium.waitFor("hello"));

        QSignalSpy alerts(&cluster, &ClusterController::alertRaised);
        auto* model = qobject_cast<SpotModel*>(cluster.spots());
        const QString hhmm = QDateTime::currentDateTimeUtc().toString("HHmm");

        // Nuovo DXCC: regola predefinita, avviso e spot a Decodium con alert.
        cluster.injectLine(QString("DX de EA5WU-#:  14025.1  3Y0J  CW 18 dB 24 WPM CQ  %1Z").arg(hhmm));
        QCOMPARE(model->count(), 1);
        QCOMPARE(alerts.size(), 1);
        const auto spot = decodium.waitFor("spot");
        QVERIFY(spot);
        QCOMPARE(spot->value("call").toString(), QString("3Y0J"));
        QVERIFY(spot->value("alert").toBool());
        QVERIFY(spot->value("statusBits").toInt() & StatusNewDxcc);
        QVERIFY(activity.filter(QStringLiteral("CLUSTER:")).isEmpty());

        const QVariantList recommendations = cluster.assistantRecommendations();
        QCOMPARE(recommendations.size(), 1);
        QCOMPARE(recommendations.first().toMap().value("call").toString(), QString("3Y0J"));
        QVERIFY(recommendations.first().toMap().value("reasons").toStringList().join(" ").contains("new DXCC"));
        QVERIFY(recommendations.first().toMap().value("reasons").toStringList().join(" ").contains("propagation quality 3/3"));
        QVERIFY(!recommendations.first().toMap().value("limitations").toStringList().join(" ").contains("propagation unavailable"));
        QCOMPARE(recommendations.first().toMap().value("propagationEngine").toString(), QStringLiteral("voacap"));

        QVariantMap preferences = cluster.assistantPreferences();
        preferences["newEntityWeight"] = 90;
        preferences["freshnessMinutes"] = 45;
        preferences["rejectStale"] = true;
        preferences["stalePenalty"] = 0.25;
        cluster.setAssistantPreferences(preferences);
        QCOMPARE(cluster.assistantPreferences().value("newEntityWeight").toInt(), 90);
        QCOMPARE(cluster.assistantPreferences().value("freshnessMinutes").toInt(), 45);
        QCOMPARE(cluster.assistantPreferences().value("rejectStale").toBool(), true);
        QCOMPARE(cluster.assistantPreferences().value("stalePenalty").toDouble(), 0.25);
        preferences["newEntityWeight"] = 999;
        preferences["freshnessMinutes"] = 0;
        cluster.setAssistantPreferences(preferences);
        QCOMPARE(cluster.assistantPreferences().value("newEntityWeight").toInt(), 100);
        QCOMPARE(cluster.assistantPreferences().value("freshnessMinutes").toInt(), 1);
        preferences["stalePenalty"] = 2.0;
        cluster.setAssistantPreferences(preferences);
        QCOMPARE(cluster.assistantPreferences().value("stalePenalty").toDouble(), 1.0);

        // Lo stesso DX da un altro skimmer: una riga con due spotter, nessun nuovo avviso.
        cluster.injectLine(QString("DX de DL1ABC-#:  14025.1  3Y0J  CW 22 dB 25 WPM CQ  %1Z").arg(hhmm));
        QCOMPARE(model->count(), 1);
        QCOMPARE(model->get(0).value("spotCount").toInt(), 2);
        QCOMPARE(alerts.size(), 1);

        // Gia' lavorato sulla banda: nessun avviso; il filtro "hide worked" lo nasconde.
        cluster.injectLine(QString("DX de IK8XXX:  14075.0  JA1XX  FT8 -12 dB  %1Z").arg(hhmm));
        QCOMPARE(model->count(), 2);
        QCOMPARE(model->get(0).value("statusLabel").toString(), QString("WORKED"));
        QCOMPARE(alerts.size(), 1);
        QVariantMap f = cluster.filter();
        f["hideWorkedBand"] = true;
        cluster.setFilter(f);
        QCOMPARE(model->count(), 1);

        // Doppio clic: tune con dial e audio per FT8.
        cluster.injectLine(QString("DX de SP9ABC:  18101.5  VK2DEF  FT8 -15 dB  %1Z").arg(hhmm));
        const QString key = model->get(0).value("spotKey").toString();
        QCOMPARE(model->get(0).value("call").toString(), QString("VK2DEF"));
        QVERIFY(model->get(0).value("distance").toInt() > 12000);
        // Lo spot scelto va anche all'inserimento veloce del contest: nominativo,
        // banda e modo. Con un clic e con il doppio clic.
        QSignalSpy picked(&cluster, &ClusterController::spotPicked);
        cluster.lookupSpot(key);
        QCOMPARE(picked.size(), 1);
        QCOMPARE(picked.at(0).at(0).toString(), QString("VK2DEF"));
        QCOMPARE(picked.at(0).at(1).toString(), QString("17m"));
        QCOMPARE(picked.at(0).at(2).toString(), QString("FT8"));
        cluster.tune(key);
        QCOMPARE(picked.size(), 2);
        QCOMPARE(looked, QString("VK2DEF"));
        const auto tune = decodium.waitFor("tune");
        QVERIFY(tune);
        QCOMPARE(tune->value("dialKhz").toDouble(), 18100.0);
        QCOMPARE(tune->value("audioHz").toInt(), 1500);
        QCOMPARE(tune->value("mode").toString(), QString("FT8"));

        // E la radio ci va davvero. Per un modo digitale il VFO sta sulla
        // sotto-banda, non sulla frequenza dello spot: il DX e' un tono
        // nell'audio, e una radio portata su 18101.5 non lo sentirebbe.
        QCOMPARE(radioMhz, 18.100);
        QCOMPARE(radioMode, QString("FT8"));
        QCOMPARE(radioCatMode, QString("PKTUSB"));

        // In CW il quadrante e' la frequenza dello spot, senza scarti.
        cluster.injectLine(QString("DX de F5ABC:  14025.1  3Y0J  CW 18 dB  %1Z").arg(hhmm));
        radioMhz = 0;
        radioMode.clear();
        for (int i = 0; i < model->count(); ++i) {
            if (model->get(i).value("call").toString() == QLatin1String("3Y0J")) {
                cluster.tune(model->get(i).value("spotKey").toString());
                break;
            }
        }
        QCOMPARE(radioMhz, 14.0251);
        QCOMPARE(radioMode, QString("CW"));
        QCOMPARE(radioCatMode, QString("CW"));

        // Senza Decodium la radio si muove lo stesso: chi lavora in CW non ha
        // Decodium aperto, e fino a ieri un doppio clic non muoveva un VFO.
        decodium.socket.disconnectFromHost();
        QTRY_COMPARE_WITH_TIMEOUT(link.clientCount(), 0, 4000);
        radioMhz = 0;
        activity.clear();
        for (int i = 0; i < model->count(); ++i) {
            if (model->get(i).value("call").toString() == QLatin1String("3Y0J")) {
                cluster.tune(model->get(i).value("spotKey").toString());
                break;
            }
        }
        QCOMPARE(radioMhz, 14.0251);
        QVERIFY2(activity.last().contains(QStringLiteral("radio")), qPrintable(activity.last()));

        // E senza ne' radio ne' Decodium si dice, invece di non fare niente in
        // silenzio.
        radioThere = false;
        activity.clear();
        for (int i = 0; i < model->count(); ++i) {
            if (model->get(i).value("call").toString() == QLatin1String("3Y0J")) {
                cluster.tune(model->get(i).value("spotKey").toString());
                break;
            }
        }
        QVERIFY2(activity.last().contains(QStringLiteral("Nowhere")), qPrintable(activity.last()));
        radioThere = true;

        // Un QSO nuovo nel log cambia lo stato degli spot gia' in lista.
        cluster.setFilter({});
        const QString dxcc = model->get(model->count() - 1).value("dxcc").toString();
        db.insertQso({{"CALL", "3Y0J"}, {"QSO_DATE", QDateTime::currentDateTimeUtc().toString("yyyyMMdd")}, {"TIME_ON", hhmm},
                      {"BAND", "20m"}, {"MODE", "CW"}, {"DXCC", dxcc}}, "manual");
        cluster.logChanged();
        QTRY_COMPARE_WITH_TIMEOUT(model->get(model->count() - 1).value("statusLabel").toString(), QString("WORKED"), 4000);
    }

    // Mandare uno spot: si controlla prima (nominativo, frequenza dentro le bande, commento
    // corto, gia' segnalata da poco), e parte al nodo che si e' scelto con il comando di
    // DX Spider, "DX <kHz> <nominativo> <commento>".
    void postingASpotChecksFirstAndSendsTheCommand()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        ClusterController::Context ctx;
        ctx.db = &db;
        ctx.stationCall = [] { return QStringLiteral("IU8LMC"); };
        QStringList activity;
        ctx.activity = [&activity](const QString& cat, const QString& text, const QString&) { activity << cat + ": " + text; };
        ClusterController cluster(std::move(ctx));
        cluster.setMuted(true);

        // I controlli, senza nodo.
        QVERIFY(!cluster.checkSpot("", "14074", "").value("ok").toBool());
        QVERIFY(!cluster.checkSpot("14074", "14074", "").value("ok").toBool());          // non e' un nominativo
        QVERIFY(cluster.checkSpot("PH40EUDXF", "14074", "").value("ok").toBool());
        QVERIFY(!cluster.checkSpot("BAD!CALL", "14074", "").value("ok").toBool());
        QVERIFY(!cluster.checkSpot("K1ABC", "", "").value("ok").toBool());               // niente frequenza
        QVERIFY(!cluster.checkSpot("K1ABC", "abc", "").value("ok").toBool());
        const QVariantMap outside = cluster.checkSpot("K1ABC", "15000", "");             // fra le bande
        QVERIFY(!outside.value("ok").toBool());
        QVERIFY(outside.value("error").toString().contains("outside"));
        const QVariantMap good = cluster.checkSpot(" k1abc ", "14074,06", "FT8   -10 dB   FN42");
        QVERIFY2(good.value("ok").toBool(), qPrintable(good.value("error").toString()));
        QCOMPARE(good.value("call").toString(), QString("K1ABC"));
        QCOMPARE(good.value("freqKhz").toString(), QString("14074.1"));                   // un decimale
        QCOMPARE(good.value("band").toString(), QString("20m"));
        QCOMPARE(good.value("comment").toString(), QString("FT8 -10 dB FN42"));           // spazi in meno
        QVERIFY(good.value("duplicate").toString().isEmpty());
        // In MHz, come si scrive spesso: 14.074 sono 14074 kHz.
        QCOMPARE(cluster.checkSpot("K1ABC", "14.074", "").value("freqKhz").toString(), QString("14074.0"));
        // Il commento dei nodi finisce a 30 caratteri.
        QCOMPARE(cluster.checkSpot("K1ABC", "14074", QString(50, 'x')).value("comment").toString().size(), 30);

        // Senza nodo collegato non parte, e lo dice.
        QVERIFY(cluster.postSpot("K1ABC", "14074.0", "FT8").contains("No cluster node"));

        // Un nodo che saluta, e il login fino a «online».
        QTcpServer node;
        QTcpSocket* client = nullptr;
        QByteArray received;
        QObject::connect(&node, &QTcpServer::newConnection, &node, [&] {
            client = node.nextPendingConnection();
            QObject::connect(client, &QTcpSocket::readyRead, client, [&] { received += client->readAll(); });
            client->write("Welcome to FAKE-1\r\nlogin: ");
        });
        QVERIFY(node.listen(QHostAddress::LocalHost));
        const QString id = cluster.addSource({{"name", "Fake"}, {"type", "cluster"}, {"host", "127.0.0.1"},
                                              {"port", node.serverPort()}, {"enabled", true}});
        QTRY_VERIFY_WITH_TIMEOUT(received.contains("IU8LMC"), 5000);
        client->write("IU8LMC-2 de FAKE-1 >\r\n");
        QTRY_VERIFY_WITH_TIMEOUT(cluster.onlineCount() == 1, 5000);

        QCOMPARE(cluster.postSpot("k1abc", "14074.0", "FT8 -10 dB", id), QString());
        QTRY_VERIFY_WITH_TIMEOUT(received.contains("DX 14074.0 K1ABC FT8 -10 dB\r\n"), 3000);
        QCOMPARE(cluster.postSpot("PH40EUDXF", "14074.0", "test", id), QString());
        QTRY_VERIFY_WITH_TIMEOUT(received.contains("DX 14074.0 PH40EUDXF test\r\n"), 3000);
        QVERIFY2(activity.last().contains("Spot sent"), qPrintable(activity.last()));
        // Un nodo che non c'e' non riceve niente, e non si finisce su un altro per caso.
        const qsizetype before = received.size();
        QVERIFY(!cluster.postSpot("K1ABC", "14074.0", "", "no-such-node").isEmpty());
        QTest::qWait(150);
        QCOMPARE(received.size(), before);

        // Gia' segnalata da poco sulla stessa frequenza: lo dice, ma non lo vieta.
        const QString hhmm = QDateTime::currentDateTimeUtc().toString("HHmm");
        cluster.injectLine(QString("DX de DL1XYZ:  14074.2  K1ABC  FT8 -12 dB  %1Z").arg(hhmm));
        const QVariantMap dup = cluster.checkSpot("K1ABC", "14074.0", "");
        QVERIFY(dup.value("ok").toBool());
        QVERIFY2(dup.value("duplicate").toString().contains("DL1XYZ"), qPrintable(dup.value("duplicate").toString()));
        // Altra frequenza o altra stazione: nessun avviso.
        QVERIFY(cluster.checkSpot("K1ABC", "14080.0", "").value("duplicate").toString().isEmpty());
        QVERIFY(cluster.checkSpot("K2XYZ", "14074.0", "").value("duplicate").toString().isEmpty());
    }

    // «Check» su una fonte: dove si ferma il collegamento, scritto nella fonte
    // stessa. Un nodo che parla, uno che accetta e chiude (il segno di un
    // antivirus in mezzo), e una fonte web che non ha niente da controllare.
    void checkSourceSaysWhereTheLinkStops()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        ClusterController::Context ctx;
        ctx.db = &db;
        ctx.stationCall = [] { return QStringLiteral("IU8LMC"); };
        ClusterController cluster(std::move(ctx));
        cluster.setMuted(true);

        bool closeAtOnce = false;
        QTcpServer node;
        QObject::connect(&node, &QTcpServer::newConnection, &node, [&] {
            QTcpSocket* c = node.nextPendingConnection();
            if (closeAtOnce)
                c->disconnectFromHost();
            else
                c->write("Welcome to FAKE-1\r\nlogin: ");
        });
        QVERIFY(node.listen(QHostAddress::LocalHost));

        const auto sourceOf = [&](const QString& id) {
            for (const QVariant& v : cluster.sources()) {
                if (v.toMap().value("id").toString() == id)
                    return v.toMap();
            }
            return QVariantMap{};
        };
        const auto added = [&](const char* type, const QString& host, int port) {
            return cluster.addSource({{"name", "Prova"}, {"type", type}, {"host", host}, {"port", port}, {"enabled", false}});
        };

        const QString talking = added("cluster", "127.0.0.1", node.serverPort());
        cluster.checkSource(talking);
        QVERIFY(sourceOf(talking).value("checking").toBool());
        QTRY_VERIFY2(!sourceOf(talking).value("checking").toBool(), "il controllo non finisce");
        QVERIFY2(sourceOf(talking).value("checkText").toString().contains(QStringLiteral("Welcome to FAKE-1")),
                 qPrintable(sourceOf(talking).value("checkText").toString()));

        closeAtOnce = true;
        cluster.checkSource(talking);
        QTRY_VERIFY(!sourceOf(talking).value("checking").toBool());
        QVERIFY2(sourceOf(talking).value("checkText").toString().contains(QStringLiteral("Avast")),
                 qPrintable(sourceOf(talking).value("checkText").toString()));

        const QString pota = added("pota", "api.pota.app", 443);
        cluster.checkSource(pota);
        QVERIFY(!sourceOf(pota).value("checking").toBool());
        QVERIFY(!sourceOf(pota).value("checkText").toString().isEmpty());

        // Tolta la fonte, un controllo in corso non la rimette in lista.
        cluster.checkSource(talking);
        cluster.removeSource(talking);
        QTest::qWait(300);
        QVERIFY(sourceOf(talking).isEmpty());
    }

    void spotActivityFollowsPreferenceAndVisibleFilter()
    {
        QSettings().clear();
        QStringList activity;
        QString radioBand = QStringLiteral("40m");
        ClusterController::Context ctx;
        ctx.decodiumBand = [&] { return radioBand; };
        ctx.activity = [&](const QString& category, const QString& message, const QString& level) {
            if (category == "CLUSTER" && level == "highlight")
                activity << message;
        };
        ClusterController cluster(ctx);
        cluster.saveAlertRule({{"name", "CW rule"}, {"voice", false}, {"popup", true},
                               {"filter", QVariantMap{{"modes", QStringList{"CW"}}}}});
        cluster.setFilter({{"bands", QStringList{"20m"}}});
        QSignalSpy notifications(&cluster, &ClusterController::alertNotify);
        const auto inject = [&](const QString& khz, const QString& call, const QString& mode = "CW") {
            cluster.injectLine(QStringLiteral("DX de IK1AAA:  %1  %2  %3  1200Z").arg(khz, call, mode));
        };

        QVERIFY(!cluster.logSpotAlerts());
        inject("14025", "DL1AAA");
        QCOMPARE(notifications.size(), 1);
        QVERIFY(activity.isEmpty());

        cluster.setLogSpotAlerts(true);
        ClusterController restored(ctx);
        QVERIFY(restored.logSpotAlerts());
        inject("7025", "DL2AAA");   // Rule matches outside the displayed band.
        QCOMPARE(notifications.size(), 2);
        QVERIFY(activity.isEmpty());
        inject("14074", "DL3AAA", "FT8");   // In the displayed band, outside the rule.
        QVERIFY(activity.isEmpty());
        inject("14025", "DL4AAA");
        QCOMPARE(activity.size(), 1);
        QVERIFY(activity.last().contains("DL4AAA"));
        inject("14025", "DL4AAA");   // A repeated spot is still on cooldown.
        QCOMPARE(activity.size(), 1);

        cluster.setFollowDecodiumBand(true);
        inject("14025", "DL5AAA");   // Explicit filter says 20m; the displayed band is 40m.
        QCOMPARE(activity.size(), 1);
        inject("7025", "DL6AAA");
        QCOMPARE(activity.size(), 2);
        QVERIFY(activity.last().contains("DL6AAA"));
        radioBand = QStringLiteral("17m");
        cluster.decodiumBandChanged();
        inject("18075", "DL7AAA");
        QCOMPARE(activity.size(), 3);

        cluster.setLogSpotAlerts(false);
        inject("18075", "DL8AAA");
        QCOMPARE(activity.size(), 3);
        QCOMPARE(notifications.size(), 7);
    }
};

QTEST_GUILESS_MAIN(TestClusterController)
#include "tst_clustercontroller.moc"
