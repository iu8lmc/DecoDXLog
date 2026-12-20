#include <QUrl>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFileInfo>
#include <QFile>
#include <QImage>
#include <QColor>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTcpServer>
#include <QTcpSocket>
#include <QSettings>
#include <QStandardPaths>
#include <QStringConverter>
#include <QRegularExpression>
#include <QSqlQuery>
#include <QSqlError>
#include <QLockFile>
#include <QTemporaryDir>
#include <QTest>
#include "core/LogDatabase.h"
#include "core/SettingsTransfer.h"
#include "core/ContestNet.h"
#include "core/ContestHandoff.h"
#include "core/ContestNetSecure.h"
#include "core/ContestNetQsoTransfer.h"
#include "core/CqMarathon.h"
#include "core/Activation.h"
#include "core/ContestAudioFile.h"
#include "core/QslPlanner.h"
#include "core/DxCampaign.h"
#include "core/ActivityReport.h"
#include "core/NewQsoFields.h"
#include "core/WsjtxProtocol.h"
#include <QUdpSocket>
#include <QElapsedTimer>
#include "core/RadioNet.h"
#include "core/RoverSession.h"
#include "core/TesseractOcr.h"
#include "core/QslOcrAcquisition.h"
#include <QCryptographicHash>
#include "core/FileIdentity.h"
#ifdef Q_OS_UNIX
#include <unistd.h>
#endif
#include <algorithm>
#include <atomic>
#include <thread>

class TestJourneyColumn : public QObject {
    Q_OBJECT
private:
    static QString iniPath(const QTemporaryDir& dir)
    {
        return dir.filePath(QStringLiteral("settings/Decodium/DecoDXLog.ini"));
    }
    static void seed(const QTemporaryDir& dir, const QString& layout, bool migrated)
    {
        QDir().mkpath(QFileInfo(iniPath(dir)).absolutePath());
        QSettings s(iniPath(dir), QSettings::IniFormat);
        s.setValue(QStringLiteral("layout/columnLayout"), layout);
        if (migrated)
            s.setValue(QStringLiteral("layout/journeyColumnMigrated"), true);
        s.sync();
    }
    static bool launch(const QTemporaryDir& dir, const QString& probe, QByteArray& output, int grabMs = 2800, bool traceActivity = false)
    {
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
        env.insert(QStringLiteral("QT_QUICK_BACKEND"), QStringLiteral("software"));
        env.insert(QStringLiteral("DECODXLOG_DATA_ROOT"), dir.filePath(QStringLiteral("data")));
        env.insert(QStringLiteral("DECODXLOG_GRAB_MS"), QString::number(grabMs));
        if (probe.startsWith(QStringLiteral("qslocruncertain:")) || probe.startsWith(QStringLiteral("qslocrfiltered:")))
            env.insert(QStringLiteral("PATH"),dir.filePath("bin")+QDir::listSeparator()+env.value(QStringLiteral("PATH")));
        if (traceActivity) env.insert(QStringLiteral("DECODXLOG_TRACE_ACTIVITY"),QStringLiteral("1"));
        if (probe.startsWith(QStringLiteral("netreceive")) || probe==QLatin1String("nethandoffprobe")) env.insert(QStringLiteral("DECODXLOG_TEST_LOOPBACK"),QStringLiteral("1"));
        QProcess app;
        app.setProcessEnvironment(env);
        app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP), {
            QStringLiteral("--software-renderer"), QStringLiteral("--settings"), dir.filePath(QStringLiteral("settings")),
            QStringLiteral("--db"), dir.filePath(QStringLiteral("test.sqlite")), QStringLiteral("--port"), QStringLiteral("0"),
            QStringLiteral("--show"), probe, QStringLiteral("--grab"), dir.filePath(QStringLiteral("screen.png"))
        });
        if (!app.waitForStarted(10000) || !app.waitForFinished(40000)) {
            output = app.errorString().toUtf8() + app.readAll();
            return false;
        }
        output = app.readAll();
        return app.exitStatus() == QProcess::NormalExit && app.exitCode() == 0;
    }
private slots:
    void settingsCountryFileConflictRetryAB()
    {
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite"),sourceRoot=dir.filePath("source"),
                   destinationRoot=dir.filePath("Decodium/DecoDXLog");
        QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium"))); QVERIFY(QDir().mkpath(sourceRoot)); QVERIFY(QDir().mkpath(destinationRoot));
        { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
        const QByteArray csv("ZZ99,New Entity,999,NA,5,8,37,-91,-5,ZZ99 =VER99991231;\n");
        const QByteArray dat("New Entity: 05: 08: NA: 37: 91: 5: ZZ99:\n ZZ99,=VER99991231;\n");
        for (const auto& pair : {qMakePair(QStringLiteral("cty.csv"),csv),qMakePair(QStringLiteral("cty.dat"),dat)}) {
            QFile file(QDir(sourceRoot).filePath(pair.first)); QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write(pair.second),qint64(pair.second.size()));
        }
        QFile bundled(QStringLiteral(QT_TESTCASE_SOURCEDIR)+QStringLiteral("/resources/cty/cty.csv")); QVERIFY(bundled.open(QIODevice::ReadOnly));
        const auto oldBytes=bundled.readAll(); QFile local(QDir(destinationRoot).filePath("cty.csv")); QVERIFY(local.open(QIODevice::WriteOnly));
        QCOMPARE(local.write(oldBytes),qint64(oldBytes.size())); local.close();
        { QSettings src(dir.filePath("source.ini"),QSettings::IniFormat); QByteArray transfer=exportSettings(src); QString error;
          QVERIFY2(attachResources(&transfer,sourceRoot,&error),qPrintable(error));
          QSettings target(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
          target.setValue("ui/language","it"); target.setValue("rig/enabled",false); target.setValue("cluster/sources",QStringLiteral("[]")); target.sync();
          QVERIFY2(stageImport(target,transfer,log,false,&error),qPrintable(error)); }
        QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly)); QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
        QTcpServer updates; QVERIFY(updates.listen(QHostAddress::LocalHost,0));
        const auto run=[&](QByteArray* output,bool cancel=false) {
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","3000");
            env.insert("DECODXLOG_TEST_CTY_URL",QStringLiteral("http://127.0.0.1:%1/cty.dat").arg(updates.serverPort()));
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show",cancel ? "settingspendingprobe:cancel" : "settingspendingprobe:review","--grab",dir.filePath("screen.png")});
            if (!app.waitForStarted(10000) || !app.waitForFinished(30000)) return false;
            *output=app.readAll(); return app.exitStatus()==QProcess::NormalExit && app.exitCode()==0;
        };
        QByteArray output; QVERIFY2(run(&output),output.constData());
        QVERIFY2(output.contains("PROBE pending settings pending=true errorShown=true") && output.contains("non sarebbero compatibili") && output.contains("cancelShown=true"),output.constData());
        QVERIFY(!QFileInfo::exists(QDir(destinationRoot).filePath("cty.dat")));
        QVERIFY(!updates.waitForNewConnection(250));
        QVERIFY(local.open(QIODevice::WriteOnly|QIODevice::Truncate)); QCOMPARE(local.write(csv),qint64(csv.size())); local.close();
        QVERIFY2(run(&output),output.constData());
        QSettings after(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat); after.sync(); QVERIFY(!after.contains("settingsTransfer/pending"));
        QFile restored(QDir(destinationRoot).filePath("cty.dat")); QVERIFY(restored.open(QIODevice::ReadOnly)); QCOMPARE(restored.readAll(),dat);
        restored.close(); QVERIFY(restored.remove());
        QVERIFY2(run(&output),output.constData());
        QVERIFY(updates.hasPendingConnections() || updates.waitForNewConnection(1000));
        if (auto* connection=updates.nextPendingConnection()) { connection->close(); delete connection; }
        QVERIFY(local.open(QIODevice::WriteOnly|QIODevice::Truncate)); QCOMPARE(local.write(oldBytes),qint64(oldBytes.size())); local.close();
        { QSettings src(dir.filePath("source.ini"),QSettings::IniFormat); QByteArray transfer=exportSettings(src); QString error;
          QVERIFY2(attachResources(&transfer,sourceRoot,&error),qPrintable(error));
          QSettings target(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
          QVERIFY2(stageImport(target,transfer,log,false,&error),qPrintable(error)); }
        QVERIFY2(run(&output,true),output.constData());
        QVERIFY2(output.contains("PROBE pending settings afterCancel=false"),output.constData());
        QVERIFY(updates.hasPendingConnections() || updates.waitForNewConnection(1000));
    }
    void settingsImportedCtyDatAB()
    {
        using namespace decolog::core::settingstransfer;
        for (const bool conflict : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite"),sourceRoot=dir.filePath("source"),
                       destinationRoot=dir.filePath("Decodium/DecoDXLog");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium"))); QVERIFY(QDir().mkpath(sourceRoot)); QVERIFY(QDir().mkpath(destinationRoot));
            { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
            const auto dat=[](bool local) { return QByteArray("United States: 05: 08: NA: 37: 91: 5: K:\n AA,K,=AA0BY")
                +(local ? QByteArray("(4)[7]") : QByteArray("(3)[6]"))+",=VER20261219;\n"; };
            const auto sourceFile=QDir(sourceRoot).filePath("cty.dat");
            { QFile f(sourceFile); QVERIFY(f.open(QIODevice::WriteOnly)); const auto bytes=dat(false); QCOMPARE(f.write(bytes),qint64(bytes.size())); }
            if (conflict) { QFile f(QDir(destinationRoot).filePath("cty.dat")); QVERIFY(f.open(QIODevice::WriteOnly)); const auto bytes=dat(true); QCOMPARE(f.write(bytes),qint64(bytes.size())); }
            { QSettings src(dir.filePath("source.ini"),QSettings::IniFormat); QByteArray transfer=exportSettings(src); QString error;
              QVERIFY2(attachResources(&transfer,sourceRoot,&error),qPrintable(error));
              QSettings target(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              target.setValue("rig/enabled",false); target.setValue("cluster/sources",QStringLiteral("[]")); target.sync();
              QVERIFY2(stageImport(target,transfer,log,false,&error),qPrintable(error)); }
            QVERIFY(QFile::remove(sourceFile));
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show","settingsctydatprobe","--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            QVERIFY2(output.contains(conflict ? "PROBE cty dat dxcc=291 cq=4 itu=7" : "PROBE cty dat dxcc=291 cq=3 itu=6"),output.constData());
            QFile restored(QDir(destinationRoot).filePath("cty.dat")); QVERIFY(restored.open(QIODevice::ReadOnly)); QCOMPARE(restored.readAll(),dat(conflict));
        }
    }
    void settingsImportedClubCtyAB()
    {
        using namespace decolog::core::settingstransfer;
        for (const bool conflict : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite"),sourceRoot=dir.filePath("source"),
                       sourceLocal=dir.filePath("source-local"),destinationLocal=dir.filePath("Decodium-local/DecoDXLog");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium"))); QVERIFY(QDir().mkpath(sourceRoot));
            QVERIFY(QDir().mkpath(sourceLocal)); QVERIFY(QDir().mkpath(destinationLocal));
            { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
            const QByteArray first("<entity><adif>1</adif><name>Test A</name><prefix>VE</prefix></entity>");
            const QByteArray second("<entity><adif>291</adif><name>Test B</name><prefix>K</prefix></entity>");
            const auto xml=[&](bool two) { return QByteArray("<clublog date=\"2026-01-01T00:00:00Z\"><entities>")+first+(two?second:QByteArray())+"</entities></clublog>"; };
            const auto sourceFile=QDir(sourceLocal).filePath("clublog-cty.xml");
            { QFile f(sourceFile); QVERIFY(f.open(QIODevice::WriteOnly)); const auto bytes=xml(false); QCOMPARE(f.write(bytes),qint64(bytes.size())); }
            if (conflict) { QFile f(QDir(destinationLocal).filePath("clublog-cty.xml")); QVERIFY(f.open(QIODevice::WriteOnly)); const auto bytes=xml(true); QCOMPARE(f.write(bytes),qint64(bytes.size())); }
            { QSettings src(dir.filePath("source.ini"),QSettings::IniFormat); QByteArray transfer=exportSettings(src); QString error;
              QVERIFY2(attachResources(&transfer,sourceRoot,&error,sourceLocal),qPrintable(error));
              QSettings target(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              target.setValue("rig/enabled",false); target.setValue("cluster/sources",QStringLiteral("[]")); target.sync();
              QVERIFY2(stageImport(target,transfer,log,false,&error),qPrintable(error)); }
            QVERIFY(QFile::remove(sourceFile));
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show","settingsclubctyprobe","--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            QVERIFY2(output.contains(conflict ? "PROBE club cty entities=2" : "PROBE club cty entities=1"),output.constData());
            QFile restored(QDir(destinationLocal).filePath("clublog-cty.xml")); QVERIFY(restored.open(QIODevice::ReadOnly)); QCOMPARE(restored.readAll(),xml(conflict));
        }
    }
    void settingsImportedQslCardAB()
    {
        using namespace decolog::core::settingstransfer;
        for (const bool conflict : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite"),sourceRoot=dir.filePath("source"),
                       destinationRoot=dir.filePath("Decodium/DecoDXLog"),sourceImage=dir.filePath("source.png"),localImage=dir.filePath("local.png");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium"))); QVERIFY(QDir().mkpath(sourceRoot));
            QVERIFY(QDir().mkpath(destinationRoot)); { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
            QImage source(16,12,QImage::Format_ARGB32); source.fill(QColor(210,45,70)); QVERIFY(source.save(sourceImage));
            QImage local(24,12,QImage::Format_ARGB32); local.fill(QColor(20,40,60)); QVERIFY(local.save(localImage));
            const auto card=[](const QString& path,const QString& text) {
                return QString::fromUtf8(QJsonDocument(QJsonObject{{"template",path},{"fields",QJsonArray{QJsonObject{{"key","text"},{"text",text}}}}}).toJson(QJsonDocument::Compact));
            };
            QSettings src(dir.filePath("source.ini"),QSettings::IniFormat); src.setValue("cards/card",card(sourceImage,"source"));
            QByteArray transfer=exportSettings(src); QString error;
            QVERIFY2(attachResources(&transfer,sourceRoot,&error),qPrintable(error));
            QVERIFY(!transfer.contains(sourceImage.toUtf8())); QVariantMap resources;
            QVERIFY2(readResources(transfer,&resources,&error),qPrintable(error));
            if (conflict) {
                QString name; for (auto it=resources.cbegin();it!=resources.cend();++it) if (it.key().startsWith("cards/template-")) name=it.key();
                QVERIFY(!name.isEmpty()); const auto path=QDir(destinationRoot).filePath(name);
                QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath())); QFile blocker(path); QVERIFY(blocker.open(QIODevice::WriteOnly));
                QCOMPARE(blocker.write("different local file"),qint64(20)); blocker.close();
            }
            { QSettings target(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              target.setValue("rig/enabled",false); target.setValue("cluster/sources",QStringLiteral("[]")); target.setValue("cards/card",card(localImage,"local")); target.sync();
              QVERIFY2(stageImport(target,transfer,log,false,&error),qPrintable(error)); }
            QVERIFY(QFile::remove(sourceImage));
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show","settingscardprobe","--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            QVERIFY2(output.contains(conflict ? "PROBE card width=24 height=12 text=local" : "PROBE card width=16 height=12 text=source"),output.constData());
            QSettings target(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat); target.sync();
            QCOMPARE(target.contains("settingsTransfer/pending"),conflict);
        }
    }
    void settingsImportedCallListsAB()
    {
        using namespace decolog::core::settingstransfer;
        for (const bool conflict : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite"),source=dir.filePath("source"),
                       destination=dir.filePath("Decodium/DecoDXLog");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium")));
            QVERIFY(QDir().mkpath(QDir(source).filePath("call-lists"))); QVERIFY(QDir().mkpath(QDir(destination).filePath("call-lists")));
            { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
            const auto writeList=[](const QString& root,const QByteArray& csv) {
                const QDir folder(QDir(root).filePath("call-lists")); QFile data(folder.filePath("source.txt"));
                if (!data.open(QIODevice::WriteOnly) || data.write(csv)!=csv.size()) return false;
                data.close();
                const QJsonObject row{{"id","shared"},{"label","Test"},{"path",QString()}, {"cache","source.txt"},
                    {"importedAt","2026-01-01"},{"enabled",true},{"options",QJsonObject{}}};
                const auto bytes=QJsonDocument(QJsonObject{{"version",1},{"sources",QJsonArray{row}}}).toJson();
                QFile manifest(folder.filePath("lists.json")); return manifest.open(QIODevice::WriteOnly) && manifest.write(bytes)==bytes.size();
            };
            QVERIFY(writeList(source,"Call,Name\nK1SRC,Source\n"));
            if (conflict) QVERIFY(writeList(destination,"Call,Name\nW1LOCAL,Local\n"));
            { QSettings src(dir.filePath("source.ini"),QSettings::IniFormat); QByteArray transfer=exportSettings(src); QString error;
              QVERIFY2(attachResources(&transfer,source,&error),qPrintable(error));
              QSettings target(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              target.setValue("rig/enabled",false); target.setValue("cluster/sources",QStringLiteral("[]")); target.sync();
              QVERIFY2(stageImport(target,transfer,log,false,&error),qPrintable(error)); }
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show","settingscalllistsprobe","--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            QVERIFY2(output.contains(conflict ? "PROBE call lists source=0 local=1" : "PROBE call lists source=1 local=0"),output.constData());
        }
    }
    void settingsImportedSuperCheckAB()
    {
        using namespace decolog::core::settingstransfer;
        for (const bool conflict : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"), log=dir.filePath("test.sqlite"), source=dir.filePath("source"),
                       destination=dir.filePath("Decodium/DecoDXLog");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium"))); QVERIFY(QDir().mkpath(source)); QVERIFY(QDir().mkpath(destination));
            { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
            { QFile f(QDir(source).filePath("MASTER.SCP")); QVERIFY(f.open(QIODevice::WriteOnly)); QCOMPARE(f.write("K1SRC\n"),qint64(6)); }
            if (conflict) { QFile f(QDir(destination).filePath("MASTER.SCP")); QVERIFY(f.open(QIODevice::WriteOnly)); QCOMPARE(f.write("W1LOCAL\n"),qint64(8)); }
            { QSettings src(dir.filePath("source.ini"),QSettings::IniFormat); QByteArray transfer=exportSettings(src); QString error;
              QVERIFY2(attachResources(&transfer,source,&error),qPrintable(error));
              QSettings target(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              target.setValue("rig/enabled",false); target.setValue("cluster/sources",QStringLiteral("[]")); target.sync();
              QVERIFY2(stageImport(target,transfer,log,false,&error),qPrintable(error)); }
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show","settingsscpprobe","--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            QVERIFY2(output.contains(conflict ? "PROBE scp source=false local=true" : "PROBE scp source=true local=false"),output.constData());
        }
    }
    void settingsImportedAwardRulesAB()
    {
        using namespace decolog::core::settingstransfer;
        for (const bool conflict : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite"),sourceRoot=dir.filePath("source"),
                       sourceLocal=dir.filePath("source-local"),destinationLocal=dir.filePath("Decodium-local/DecoDXLog");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium"))); QVERIFY(QDir().mkpath(sourceRoot));
            QVERIFY(QDir().mkpath(QDir(sourceLocal).filePath("awards/.history"))); QVERIFY(QDir().mkpath(QDir(destinationLocal).filePath("awards")));
            { using namespace decolog::core; LogDatabase db; QVERIFY(db.open(log));
              for (const auto& row : QList<AdifRecord>{
                       {{"CALL","K1OLD"},{"QSO_DATE","20250301"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"}},
                       {{"CALL","DL1NEW"},{"QSO_DATE","20260301"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","230"}}})
                  QCOMPARE(db.insertQso(row,"fixture").status,InsertResult::Status::Inserted); }
            const QByteArray incoming=R"({"format":"decodxlog-award-rule-1","id":"club_dx","title":"Source rule","source":"fixture","version":"2026","validFrom":"2026-01-01","validTo":"2026-12-31","keyField":"DXCC","target":1})";
            const QByteArray history=R"({"format":"decodxlog-award-rule-1","id":"club_dx","title":"Older rule","source":"fixture","version":"2025","validFrom":"2025-01-01","validTo":"2025-12-31","keyField":"DXCC","target":1})";
            const QByteArray local=R"({"format":"decodxlog-award-rule-1","id":"club_dx","title":"Local rule","source":"fixture","version":"2026","validFrom":"2026-01-01","validTo":"2026-12-31","keyField":"DXCC","target":2})";
            { QFile f(QDir(sourceLocal).filePath("awards/source.json")); QVERIFY(f.open(QIODevice::WriteOnly)); QCOMPARE(f.write(incoming),qint64(incoming.size())); }
            { QFile f(QDir(sourceLocal).filePath("awards/.history/older.json")); QVERIFY(f.open(QIODevice::WriteOnly)); QCOMPARE(f.write(history),qint64(history.size())); }
            if (conflict) { QFile f(QDir(destinationLocal).filePath("awards/local.json")); QVERIFY(f.open(QIODevice::WriteOnly)); QCOMPARE(f.write(local),qint64(local.size())); }
            { QSettings source(dir.filePath("source.ini"),QSettings::IniFormat); QByteArray transfer=exportSettings(source); QString error;
              QVERIFY2(attachResources(&transfer,sourceRoot,&error,sourceLocal),qPrintable(error));
              QSettings target(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              target.setValue("ui/language","en"); target.setValue("rig/enabled",false); target.setValue("cluster/sources",QStringLiteral("[]")); target.sync();
              QVERIFY2(stageImport(target,transfer,log,false,&error),qPrintable(error)); }
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_TRACE_ACTIVITY","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path());
            env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show","settingsawardrulesprobe","--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            QVERIFY2(output.contains(conflict ? "PROBE award rules found=true title=Local rule worked=2" : "PROBE award rules found=true title=Source rule worked=2"),output.constData());
            if (conflict) QVERIFY2(output.contains("award-rules/active/club_dx--2026--"),output.constData());
            QSettings target(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat); target.sync(); QVERIFY(!target.contains("settingsTransfer/pending"));
        }
    }
    void settingsImportedCountryExceptionsAB()
    {
        using namespace decolog::core::settingstransfer;
        for (const bool conflict : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite"),sourceRoot=dir.filePath("source"),
                       destinationRoot=dir.filePath("Decodium/DecoDXLog");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium"))); QVERIFY(QDir().mkpath(sourceRoot)); QVERIFY(QDir().mkpath(destinationRoot));
            { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
            { QFile source(QDir(sourceRoot).filePath("cty-eccezioni.txt")); QVERIFY(source.open(QIODevice::WriteOnly));
              source.write("=K1TEST 248\n=VP0SG 240\n"); }
            { QFile local(QDir(destinationRoot).filePath("cty-eccezioni.txt")); QVERIFY(local.open(QIODevice::WriteOnly));
              local.write(conflict ? "# destination\n=VP0SG 250\n" : "# destination\n"); }
            { QSettings source(dir.filePath("source.ini"),QSettings::IniFormat); QByteArray transfer=exportSettings(source); QString error;
              QVERIFY2(attachResources(&transfer,sourceRoot,&error),qPrintable(error));
              QSettings target(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              target.setValue("ui/language","en"); target.setValue("rig/enabled",false); target.setValue("cluster/sources",QStringLiteral("[]")); target.sync();
              QVERIFY2(stageImport(target,transfer,log,false,&error),qPrintable(error)); }
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_TRACE_ACTIVITY","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path());
            env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show","settingscountryexceptionsprobe","--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            QVERIFY2(output.contains(conflict ? "PROBE country exceptions added=248 conflict=250" : "PROBE country exceptions added=248 conflict=240"),output.constData());
            if (conflict) QVERIFY2(output.contains("cty-eccezioni.txt/=VP0SG"),output.constData());
            QSettings target(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat); target.sync();
            QVERIFY(!target.contains("settingsTransfer/pending"));
        }
    }
    void settingsImportedBalloonViaUdpAB()
    {
        using namespace decolog::core;
        using namespace decolog::core::settingstransfer;
        for (const bool includeDevice : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium")));
            { LogDatabase db; QVERIFY(db.open(log)); }
            { QSettings source(dir.filePath("source.ini"),QSettings::IniFormat);
              source.setValue("incomingBalloon/screenX",200000); source.setValue("incomingBalloon/screenY",100);
              source.setValue("incomingBalloon/hasScreenPosition",true); source.sync();
              QSettings target(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              target.setValue("ui/language","en"); target.setValue("rig/enabled",false); target.setValue("cluster/sources",QStringLiteral("[]"));
              target.setValue("incomingBalloon/screenX",100); target.setValue("incomingBalloon/screenY",100);
              target.setValue("incomingBalloon/hasScreenPosition",true); target.sync();
              QString error; QVERIFY2(stageImport(target,exportSettings(source),log,includeDevice,&error),qPrintable(error)); }
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            quint16 port=0; { QUdpSocket probe; QVERIFY(probe.bind(QHostAddress::LocalHost,0)); port=probe.localPort(); }
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_TRACE_ACTIVITY","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path());
            env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","8000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port",QString::number(port),"--show","settingsballoonudprecoveryprobe","--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
            while (!output.contains("[activity] UDP|info|") && timer.elapsed()<15000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(100); output+=app.readAll(); }
            QVERIFY2(output.contains("[activity] UDP|info|"),output.constData());
            const auto now=QDateTime::currentDateTimeUtc();
            AdifRecord record{{"CALL","K1TEST"},{"QSO_DATE",now.toString("yyyyMMdd")},{"TIME_ON",now.toString("HHmmss")},
                              {"BAND","20m"},{"MODE","FT8"},{"GRIDSQUARE","FN31"},{"RST_SENT","-10"},{"RST_RCVD","-09"}};
            const QByteArray data=wsjtx::buildLoggedAdif("WSJT-X",adif::writeRecord(record).toUtf8());
            QUdpSocket sender; QCOMPARE(sender.writeDatagram(data,QHostAddress::LocalHost,port),qint64(data.size()));
            QVERIFY(app.waitForFinished(20000)); output+=app.readAll(); QCOMPARE(app.exitCode(),0);
            const auto match=QRegularExpression(QStringLiteral("PROBE UDP balloon recovery visible=true savedX=(-?\\d+) x=(-?\\d+) y=(-?\\d+) inside=true")).match(QString::fromUtf8(output));
            QVERIFY2(match.hasMatch(),output.constData()); const int savedX=match.captured(1).toInt(), x=match.captured(2).toInt(), y=match.captured(3).toInt();
            QCOMPARE(savedX,includeDevice ? 200000 : 100); QVERIFY(x!=200000);
            if (!includeDevice) { QCOMPARE(x,100); QCOMPARE(y,100); }
            QSettings target(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat); target.sync();
            QVERIFY(!target.contains("settingsTransfer/pending"));
            LogDatabase db; QVERIFY(db.open(log)); QCOMPARE(db.qsoCount(),qint64(1));
        }
    }
    void settingsImportedBalloonPositionRecoveryAB()
    {
        using namespace decolog::core::settingstransfer;
        for (const bool includeDevice : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium")));
            { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
            { QSettings source(dir.filePath("source.ini"),QSettings::IniFormat);
              source.setValue("incomingBalloon/screenX",200000); source.setValue("incomingBalloon/screenY",100);
              source.setValue("incomingBalloon/hasScreenPosition",true); source.setValue("logColors/colorB4","#123456"); source.sync();
              QSettings target(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              target.setValue("ui/language","en"); target.setValue("rig/enabled",false); target.setValue("cluster/sources",QStringLiteral("[]"));
              target.setValue("incomingBalloon/screenX",100); target.setValue("incomingBalloon/screenY",100);
              target.setValue("incomingBalloon/hasScreenPosition",true); target.setValue("logColors/colorB4","#654321"); target.sync();
              QString error; QVERIFY2(stageImport(target,exportSettings(source),log,includeDevice,&error),qPrintable(error)); }
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show","settingsballoonrecoveryprobe","--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            const auto match=QRegularExpression(QStringLiteral("PROBE balloon recovery visible=true savedX=(-?\\d+) x=(-?\\d+) y=(-?\\d+)")).match(QString::fromUtf8(output));
            QVERIFY2(match.hasMatch(),output.constData()); const int savedX=match.captured(1).toInt(), x=match.captured(2).toInt(), y=match.captured(3).toInt();
            QVERIFY2(output.contains(" inside=true"),output.constData());
            QCOMPARE(savedX,includeDevice ? 200000 : 100); QVERIFY(x!=200000);
            if (!includeDevice) { QCOMPARE(x,100); QCOMPARE(y,100); }
            QSettings target(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat); target.sync();
            QVERIFY(!target.contains("settingsTransfer/pending")); QCOMPARE(target.value("logColors/colorB4").toString(),QString("#123456"));
        }
    }
    void settingsExportImmediateBalloonPositionAB()
    {
        for (const bool second : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite"),outputFile=dir.filePath("export.json");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium")));
            { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
            { QSettings s(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              s.setValue("ui/language","en"); s.setValue("rig/enabled",false); s.setValue("cluster/sources",QStringLiteral("[]"));
              s.setValue("incomingBalloon/screenX",second ? -800 : 1400); s.setValue("incomingBalloon/screenY",second ? 100 : 200);
              s.setValue("incomingBalloon/hasScreenPosition",false); s.sync(); }
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            const auto probe=QStringLiteral("settingsballoonflushprobe:")+(second?QStringLiteral("second:"):QStringLiteral("first:"))+outputFile;
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show",probe,"--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            QVERIFY2(output.contains(second ? "PROBE balloon transfer second=true exported=true" : "PROBE balloon transfer second=false exported=true"),output.constData());
            QFile file(outputFile); QVERIFY(file.open(QIODevice::ReadOnly)); const auto json=file.readAll(); QVariantMap portable,device; QString error;
            QVERIFY2(decolog::core::settingstransfer::readSettings(json,&portable,&error),qPrintable(error));
            QVERIFY2(decolog::core::settingstransfer::readDeviceSettings(json,&device,&error),qPrintable(error));
            QVERIFY(!portable.contains("incomingBalloon/screenX"));
            QCOMPARE(decolog::core::settingstransfer::decodeValue(device.value("incomingBalloon/screenX")).toInt(),second ? 1400 : -800);
            QCOMPARE(decolog::core::settingstransfer::decodeValue(device.value("incomingBalloon/screenY")).toInt(),second ? 200 : 100);
            QCOMPARE(decolog::core::settingstransfer::decodeValue(device.value("incomingBalloon/hasScreenPosition")).toBool(),true);
        }
    }
    void settingsExportConcurrentPanelViewsAB()
    {
        for (const bool swap : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite"),outputFile=dir.filePath("export.json");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium")));
            { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
            { QSettings s(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              s.setValue("ui/language","en"); s.setValue("rig/enabled",false); s.setValue("cluster/sources",QStringLiteral("[]")); s.sync(); }
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            const auto probe=QStringLiteral("settingsdualpanelsflushprobe:")+(swap?QStringLiteral("swap:"):QStringLiteral("normal:"))+outputFile;
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show",probe,"--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            QVERIFY2(output.contains(swap ? "PROBE dual panels swap=true exported=true" : "PROBE dual panels swap=false exported=true"),output.constData());
            QFile file(outputFile); QVERIFY(file.open(QIODevice::ReadOnly)); QVariantMap portable; QString error;
            QVERIFY2(decolog::core::settingstransfer::readSettings(file.readAll(),&portable,&error),qPrintable(error));
            const QVariantMap expected{{"bandmap/band","20m"},{"bandmap/zoom",3},{"bandmap/useFilter",true},{"bandmap/follow",false},
                {"layout/decodiumpanel/splitRows",0.7},{"layout/decodiumpanel/splitColumns",0.8},{"layout/decodiumpanel/newestOnTop",true},
                {"layout/cwpanel/skimmerDetail",true},{"Map/nightOpacity",0.6}};
            QSettings persisted(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat); persisted.sync();
            for (auto it=expected.cbegin(); it!=expected.cend(); ++it) {
                QCOMPARE(decolog::core::settingstransfer::decodeValue(portable.value(it.key())).toString(),it.value().toString());
                QCOMPARE(persisted.value(it.key()).toString(),it.value().toString());
            }
        }
    }
    void settingsExportConcurrentClusterViewsAB()
    {
        for (const bool swap : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite"),outputFile=dir.filePath("export.json");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium")));
            { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
            { QSettings s(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              s.setValue("ui/language","en"); s.setValue("rig/enabled",false); s.setValue("cluster/sources",QStringLiteral("[]"));
              s.setValue("layout/clusterColumns","call,spotter"); s.setValue("layout/clusterWidths","{\"call\":111}");
              s.setValue("layout/clusterColumnsContest","call,spotter"); s.setValue("layout/clusterWidthsContest","{\"call\":111}"); s.sync(); }
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            const auto probe=QStringLiteral("settingsdualclusterflushprobe:")+(swap?QStringLiteral("swap:"):QStringLiteral("normal:"))+outputFile;
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show",probe,"--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            QVERIFY2(output.contains(swap ? "PROBE dual cluster swap=true exported=true" : "PROBE dual cluster swap=false exported=true"),output.constData());
            QFile file(outputFile); QVERIFY(file.open(QIODevice::ReadOnly)); QVariantMap portable; QString error;
            QVERIFY2(decolog::core::settingstransfer::readSettings(file.readAll(),&portable,&error),qPrintable(error));
            const QMap<QString,QString> expected{{"layout/clusterColumns","call,mode,band"}, {"layout/clusterWidths","{\"call\":115}"},
                {"layout/clusterColumnsContest","call,band,mode"}, {"layout/clusterWidthsContest","{\"call\":175}"}};
            QSettings persisted(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat); persisted.sync();
            for (auto it=expected.cbegin(); it!=expected.cend(); ++it) {
                QCOMPARE(decolog::core::settingstransfer::decodeValue(portable.value(it.key())).toString(),it.value());
                QCOMPARE(persisted.value(it.key()).toString(),it.value());
            }
        }
    }
    void settingsExportConcurrentLogbookViewsAB()
    {
        for (const bool swap : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite"),outputFile=dir.filePath("export.json");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium")));
            { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
            { QSettings s(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              s.setValue("ui/language","en"); s.setValue("rig/enabled",false); s.setValue("cluster/sources",QStringLiteral("[]"));
              s.setValue("layout/hiddenColumns","name"); s.setValue("layout/columnWidths","{\"call\":111}");
              s.setValue("layout/savedFilters",QVariantMap{{"Old",QVariantMap{{"text","OLD"}}}}); s.sync(); }
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            const auto probe=QStringLiteral("settingsduallogflushprobe:")+(swap?QStringLiteral("swap:"):QStringLiteral("normal:"))+outputFile;
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show",probe,"--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            QVERIFY2(output.contains(swap ? "PROBE dual log transfer swap=true exported=true" : "PROBE dual log transfer swap=false exported=true"),output.constData());
            QFile file(outputFile); QVERIFY(file.open(QIODevice::ReadOnly)); QVariantMap portable; QString error;
            QVERIFY2(decolog::core::settingstransfer::readSettings(file.readAll(),&portable,&error),qPrintable(error));
            QCOMPARE(decolog::core::settingstransfer::decodeValue(portable.value("layout/hiddenColumns")).toString(),QString("dxcc,source"));
            QCOMPARE(decolog::core::settingstransfer::decodeValue(portable.value("layout/columnWidths")).toString(),QString("{\"call\":173}"));
            QCOMPARE(decolog::core::settingstransfer::decodeValue(portable.value("layout/savedFilters")).toMap().value("Recent").toMap().value("text").toString(),QString("SYNTHETIC"));
            QSettings persisted(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat); persisted.sync();
            QCOMPARE(persisted.value("layout/hiddenColumns").toString(),QString("dxcc,source"));
            QCOMPARE(persisted.value("layout/columnWidths").toString(),QString("{\"call\":173}"));
            QCOMPARE(persisted.value("layout/savedFilters").toMap().value("Recent").toMap().value("text").toString(),QString("SYNTHETIC"));
            QProcess reopened; reopened.setProcessEnvironment(env); reopened.setProcessChannelMode(QProcess::MergedChannels);
            reopened.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show","settingsduallogreadprobe","--grab",dir.filePath("reopened.png")});
            QVERIFY(reopened.waitForStarted(10000)); QVERIFY(reopened.waitForFinished(30000)); const auto readOutput=reopened.readAll(); QCOMPARE(reopened.exitCode(),0);
            QVERIFY2(readOutput.contains("PROBE dual log read hidden=dxcc,source widths={\"call\":173} filter=SYNTHETIC"),readOutput.constData());
        }
    }
    void settingsImportedWindowPositionRecoveryAB()
    {
        using namespace decolog::core::settingstransfer;
        for (const bool includeDevice : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium")));
            { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
            { QSettings source(dir.filePath("source.ini"),QSettings::IniFormat);
              source.setValue("layout/windowX",200000); source.setValue("layout/windowY",100);
              source.setValue("logColors/colorB4","#123456"); source.sync();
              QSettings target(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              target.setValue("ui/language","en"); target.setValue("rig/enabled",false); target.setValue("cluster/sources",QStringLiteral("[]"));
              target.setValue("layout/windowX",100); target.setValue("layout/windowY",100); target.setValue("logColors/colorB4","#654321"); target.sync();
              QString error; QVERIFY2(stageImport(target,exportSettings(source),log,includeDevice,&error),qPrintable(error)); }
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show","settingswindowrecoveryprobe","--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            const auto match=QRegularExpression(QStringLiteral("PROBE window recovery visible=true x=(-?\\d+) y=(-?\\d+)")).match(QString::fromUtf8(output));
            QVERIFY2(match.hasMatch(),output.constData()); const int x=match.captured(1).toInt();
            QVERIFY(x!=200000);
            if (includeDevice) QVERIFY2(x!=100,output.constData()); else QCOMPARE(x,100);
            QSettings target(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat); target.sync();
            QVERIFY(!target.contains("settingsTransfer/pending")); QCOMPARE(target.value("logColors/colorB4").toString(),QString("#123456"));
        }
    }
    void settingsWindowPositionRecoveryAB()
    {
        for (const bool offscreen : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium")));
            { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
            { QSettings s(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              s.setValue("ui/language","en"); s.setValue("rig/enabled",false); s.setValue("cluster/sources",QStringLiteral("[]"));
              s.setValue("layout/windowX",offscreen ? 200000 : 100); s.setValue("layout/windowY",100); s.sync(); }
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show","settingswindowrecoveryprobe","--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            QVERIFY2(output.contains("PROBE window recovery visible=true"),output.constData());
            QVERIFY2(!output.contains("PROBE window recovery visible=true x=200000"),output.constData());
            if (!offscreen) QVERIFY2(output.contains("PROBE window recovery visible=true x=100 y=100"),output.constData());
        }
    }
    void settingsExportImmediateWindowPlacementsAB()
    {
        for (const bool second : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite"),outputFile=dir.filePath("export.json");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium")));
            { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
            { QSettings s(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              s.setValue("ui/language","en"); s.setValue("rig/enabled",false); s.setValue("cluster/sources",QStringLiteral("[]"));
              for (const auto* key : {"statsWindow/width","cardsWindow/width","chatWindow/width","layout/popWidth","contestWindow/width"})
                  s.setValue(QLatin1String(key),second ? 1000 : 1100);
              s.sync(); }
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            const auto probe=QStringLiteral("settingswindowsflushprobe:")+(second?QStringLiteral("second:"):QStringLiteral("first:"))+outputFile;
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show",probe,"--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            QVERIFY2(output.contains(second ? "PROBE windows transfer second=true width=1100 exported=true" : "PROBE windows transfer second=false width=1000 exported=true"),output.constData());
            QFile file(outputFile); QVERIFY(file.open(QIODevice::ReadOnly)); const auto json=file.readAll(); QVariantMap device; QString error;
            QVERIFY2(decolog::core::settingstransfer::readDeviceSettings(json,&device,&error),qPrintable(error));
            for (const auto* key : {"statsWindow/width","cardsWindow/width","chatWindow/width","layout/popWidth","contestWindow/width"})
                QCOMPARE(decolog::core::settingstransfer::decodeValue(device.value(QLatin1String(key))).toInt(),second ? 1100 : 1000);
        }
    }
    void settingsExportImmediateGeometryAndMapAB()
    {
        for (const bool second : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite"),outputFile=dir.filePath("export.json");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium")));
            { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
            { QSettings s(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              s.setValue("ui/language","en"); s.setValue("rig/enabled",false); s.setValue("cluster/sources",QStringLiteral("[]"));
              s.setValue("Map/nightOpacity",second ? 0.2 : 0.6);
              s.setValue("layout/panel/logbook/windowWidth",second ? 700 : 860); s.setValue("layout/panel/logbook/windowHeight",second ? 500 : 640);
              s.setValue("rotor/enabled",false); s.setValue("rotorWindow/nightMode",!second);
              s.setValue("clusterWindow/width",second ? 920 : 1120); s.setValue("rotorWindow/width",second ? 1000 : 1100); s.sync(); }
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            const auto probe=QStringLiteral("settingsgeometryflushprobe:")+(second?QStringLiteral("second:"):QStringLiteral("first:"))+outputFile;
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show",probe,"--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            QVERIFY2(output.contains(second ? "PROBE geometry transfer second=true width=860 height=640 exported=true" : "PROBE geometry transfer second=false width=700 height=500 exported=true"),output.constData());
            QFile file(outputFile); QVERIFY(file.open(QIODevice::ReadOnly)); const auto json=file.readAll(); QVariantMap portable,device; QString error;
            QVERIFY2(decolog::core::settingstransfer::readSettings(json,&portable,&error),qPrintable(error));
            QVERIFY2(decolog::core::settingstransfer::readDeviceSettings(json,&device,&error),qPrintable(error));
            QCOMPARE(decolog::core::settingstransfer::decodeValue(device.value("layout/panel/logbook/windowWidth")).toInt(),second ? 860 : 700);
            QCOMPARE(decolog::core::settingstransfer::decodeValue(device.value("layout/panel/logbook/windowHeight")).toInt(),second ? 640 : 500);
            QCOMPARE(decolog::core::settingstransfer::decodeValue(portable.value("Map/nightOpacity")).toDouble(),second ? 0.6 : 0.2);
            QCOMPARE(decolog::core::settingstransfer::decodeValue(device.value("clusterWindow/width")).toInt(),second ? 1120 : 920);
            QCOMPARE(decolog::core::settingstransfer::decodeValue(device.value("rotorWindow/width")).toInt(),second ? 1100 : 1000);
            QCOMPARE(decolog::core::settingstransfer::decodeValue(portable.value("rotorWindow/nightMode")).toBool(),second);
        }
    }
    void settingsExportImmediateClusterPreferencesAB()
    {
        for (const bool second : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite"),outputFile=dir.filePath("export.json");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium")));
            { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
            { QSettings s(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              s.setValue("ui/language","en"); s.setValue("rig/enabled",false); s.setValue("cluster/sources",QStringLiteral("[]"));
              s.setValue("layout/clusterColumns",second ? "call,mode,band" : "call,band,mode");
              s.setValue("layout/clusterWidths",second ? "{\"call\":115}" : "{\"call\":175}");
              s.setValue("layout/clusterColumnsContest","call,spotter"); s.sync(); }
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            const auto probe=QStringLiteral("settingsclusterflushprobe:")+(second?QStringLiteral("second:"):QStringLiteral("first:"))+outputFile;
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show",probe,"--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            QVERIFY2(output.contains(second ? "PROBE cluster preferences second=true exported=true" : "PROBE cluster preferences second=false exported=true"),output.constData());
            QFile file(outputFile); QVERIFY(file.open(QIODevice::ReadOnly)); QVariantMap portable; QString error;
            QVERIFY2(decolog::core::settingstransfer::readSettings(file.readAll(),&portable,&error),qPrintable(error));
            auto value=[&](const char* key) { return decolog::core::settingstransfer::decodeValue(portable.value(QLatin1String(key))); };
            QCOMPARE(value("layout/clusterColumns").toString(),second ? QString("call,band,mode") : QString("call,mode,band"));
            QCOMPARE(value("layout/clusterWidths").toString(),second ? QString("{\"call\":175}") : QString("{\"call\":115}"));
            QCOMPARE(value("layout/clusterColumnsContest").toString(),QString("call,spotter"));
        }
    }
    void settingsExportImmediateContestPreferencesAB()
    {
        for (const bool second : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite"),outputFile=dir.filePath("export.json");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium")));
            { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
            { QSettings s(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              s.setValue("ui/language","en"); s.setValue("rig/enabled",false); s.setValue("cluster/sources",QStringLiteral("[]"));
              s.setValue("contest/esm",!second); s.setValue("contest/run",second);
              s.setValue("contest/mults/kind",second ? 0 : 1); s.setValue("contest/mults/onlyMissing",!second);
              s.setValue("layout/clusterColumnsContest",second ? "call,mode,band" : "call,band,mode");
              s.setValue("layout/clusterWidthsContest",second ? "{\"call\":115}" : "{\"call\":175}"); s.sync(); }
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            const auto probe=QStringLiteral("settingscontestflushprobe:")+(second?QStringLiteral("second:"):QStringLiteral("first:"))+outputFile;
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show",probe,"--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            QVERIFY2(output.contains(second ? "PROBE contest preferences second=true exported=true" : "PROBE contest preferences second=false exported=true"),output.constData());
            QFile file(outputFile); QVERIFY(file.open(QIODevice::ReadOnly)); QVariantMap portable; QString error;
            QVERIFY2(decolog::core::settingstransfer::readSettings(file.readAll(),&portable,&error),qPrintable(error));
            auto value=[&](const char* key) { return decolog::core::settingstransfer::decodeValue(portable.value(QLatin1String(key))); };
            QCOMPARE(value("contest/esm").toBool(),second); QCOMPARE(value("contest/run").toBool(),!second);
            QCOMPARE(value("contest/mults/kind").toInt(),second ? 1 : 0); QCOMPARE(value("contest/mults/onlyMissing").toBool(),second);
            QCOMPARE(value("layout/clusterColumnsContest").toString(),second ? QString("call,band,mode") : QString("call,mode,band"));
            QCOMPARE(value("layout/clusterWidthsContest").toString(),second ? QString("{\"call\":175}") : QString("{\"call\":115}"));
        }
    }
    void settingsExportImmediatePanelPreferencesAB()
    {
        for (const bool second : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite"),outputFile=dir.filePath("export.json");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium")));
            { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
            { QSettings s(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              s.setValue("ui/language","en"); s.setValue("rig/enabled",false); s.setValue("cluster/sources",QStringLiteral("[]"));
              s.setValue("bandmap/band",second ? "40m" : "20m"); s.setValue("bandmap/zoom",second ? 1 : 3);
              s.setValue("bandmap/useFilter",!second); s.setValue("bandmap/follow",second);
              s.setValue("layout/decodiumpanel/splitRows",second ? 0.3 : 0.7); s.setValue("layout/decodiumpanel/splitColumns",second ? 0.4 : 0.8);
              s.setValue("layout/decodiumpanel/newestOnTop",!second); s.setValue("layout/cwpanel/skimmerDetail",!second);
              s.setValue("qslPlanner/goalsJson",second ? "[\"dxcc\"]" : "[\"waz\"]"); s.sync(); }
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            const auto probe=QStringLiteral("settingspanelsflushprobe:")+(second?QStringLiteral("second:"):QStringLiteral("first:"))+outputFile;
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show",probe,"--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            QVERIFY2(output.contains(second ? "PROBE panels transfer second=true exported=true" : "PROBE panels transfer second=false exported=true"),output.constData());
            QFile file(outputFile); QVERIFY(file.open(QIODevice::ReadOnly)); QVariantMap portable; QString error;
            QVERIFY2(decolog::core::settingstransfer::readSettings(file.readAll(),&portable,&error),qPrintable(error));
            auto value=[&](const char* key) { return decolog::core::settingstransfer::decodeValue(portable.value(QLatin1String(key))); };
            QCOMPARE(value("bandmap/band").toString(),second ? QString("20m") : QString("40m"));
            QCOMPARE(value("bandmap/zoom").toInt(),second ? 3 : 1);
            QCOMPARE(value("bandmap/useFilter").toBool(),second); QCOMPARE(value("bandmap/follow").toBool(),!second);
            QCOMPARE(value("layout/decodiumpanel/splitRows").toDouble(),second ? 0.7 : 0.3);
            QCOMPARE(value("layout/decodiumpanel/splitColumns").toDouble(),second ? 0.8 : 0.4);
            QCOMPARE(value("layout/decodiumpanel/newestOnTop").toBool(),second);
            QCOMPARE(value("layout/cwpanel/skimmerDetail").toBool(),second);
            QCOMPARE(value("qslPlanner/goalsJson").toString(),second ? QString("[\"waz\"]") : QString("[\"dxcc\"]"));
            QSettings persisted(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
            QCOMPARE(persisted.value("bandmap/band").toString(),second ? QString("20m") : QString("40m"));
            QCOMPARE(persisted.value("layout/decodiumpanel/newestOnTop").toBool(),second);
            QCOMPARE(persisted.value("layout/cwpanel/skimmerDetail").toBool(),second);
            QCOMPARE(persisted.value("qslPlanner/goalsJson").toString(),second ? QString("[\"waz\"]") : QString("[\"dxcc\"]"));
        }
    }
    void settingsExportImmediateAwardSortAB()
    {
        for (const bool prefix : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite"),outputFile=dir.filePath("export.json");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium")));
            { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
            { QSettings s(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              s.setValue("ui/language","en"); s.setValue("rig/enabled",false); s.setValue("cluster/sources",QStringLiteral("[]"));
              s.setValue("awards/dxccOrder",prefix ? "name" : "prefix"); s.sync(); }
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            const auto order=prefix ? QStringLiteral("prefix") : QStringLiteral("name");
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show",QStringLiteral("settingsawardflushprobe:")+order+":"+outputFile,"--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            QVERIFY2(output.contains(QByteArray("PROBE award transfer order=")+order.toUtf8()+" exported=true"),output.constData());
            QFile file(outputFile); QVERIFY(file.open(QIODevice::ReadOnly)); QVariantMap portable; QString error;
            QVERIFY2(decolog::core::settingstransfer::readSettings(file.readAll(),&portable,&error),qPrintable(error));
            QCOMPARE(decolog::core::settingstransfer::decodeValue(portable.value("awards/dxccOrder")).toString(),order);
        }
    }
    void settingsExportImmediateQueueVisibilityAB()
    {
        for (const bool shown : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite"),outputFile=dir.filePath("export.json");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium")));
            { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
            { QSettings s(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              s.setValue("ui/language","en"); s.setValue("rig/enabled",false); s.setValue("cluster/sources",QStringLiteral("[]"));
              s.setValue("newQsoQueue/shown",!shown); s.sync(); }
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            const auto probe=QStringLiteral("settingsqueueflushprobe:")+(shown?QStringLiteral("shown:"):QStringLiteral("hidden:"))+outputFile;
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show",probe,"--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            QVERIFY2(output.contains(shown ? "PROBE queue transfer shown=true exported=true" : "PROBE queue transfer shown=false exported=true"),output.constData());
            QFile file(outputFile); QVERIFY(file.open(QIODevice::ReadOnly)); QVariantMap portable; QString error;
            QVERIFY2(decolog::core::settingstransfer::readSettings(file.readAll(),&portable,&error),qPrintable(error));
            QVERIFY(portable.contains("newQsoQueue/shown"));
            QCOMPARE(decolog::core::settingstransfer::decodeValue(portable.value("newQsoQueue/shown")).toBool(),shown);
        }
    }
    void settingsExportImmediateLogbookAB()
    {
        for (const bool detached : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite"),outputFile=dir.filePath("export.json");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium")));
            { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
            { QSettings s(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              s.setValue("ui/language","en"); s.setValue("rig/enabled",false); s.setValue("cluster/sources",QStringLiteral("[]")); s.sync(); }
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            const auto probe=QStringLiteral("settingslogbookflushprobe:")+(detached?QStringLiteral("detached:"):QStringLiteral("docked:"))+outputFile;
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show",probe,"--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            QVERIFY2(output.contains(detached ? "PROBE logbook transfer detached=true exported=true" : "PROBE logbook transfer detached=false exported=true"),output.constData());
            QFile file(outputFile); QVERIFY(file.open(QIODevice::ReadOnly)); QVariantMap portable; QString error;
            QVERIFY2(decolog::core::settingstransfer::readSettings(file.readAll(),&portable,&error),qPrintable(error));
            QCOMPARE(decolog::core::settingstransfer::decodeValue(portable.value("layout/hiddenColumns")).toString(),QString("dxcc,source"));
            QCOMPARE(decolog::core::settingstransfer::decodeValue(portable.value("layout/columnWidths")).toString(),QString("{\"call\":173}"));
            const auto filters=decolog::core::settingstransfer::decodeValue(portable.value("layout/savedFilters")).toMap();
            QCOMPARE(filters.value("Recent").toMap().value("text").toString(),QString("SYNTHETIC"));
        }
    }
    void settingsExportDuringContestLayoutAB()
    {
        for (const bool active : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite"),outputFile=dir.filePath("export.json");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium")));
            { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
            { QSettings s(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              s.setValue("ui/language","en"); s.setValue("rig/enabled",false); s.setValue("cluster/sources",QStringLiteral("[]")); s.sync(); }
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            const auto probe=QStringLiteral("settingscontestlayoutprobe:")+(active?QStringLiteral("active:"):QStringLiteral("inactive:"))+outputFile;
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show",probe,"--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            const QByteArray expected=active ? "PROBE contest layout active=true exported=true" : "PROBE contest layout active=false exported=true";
            QVERIFY2(output.contains(expected),output.constData()); QFile file(outputFile); QVERIFY(file.open(QIODevice::ReadOnly));
            QVariantMap portable; QString error; const auto content=file.readAll();
            QVERIFY2(decolog::core::settingstransfer::readSettings(content,&portable,&error),qPrintable(error));
            QVERIFY2(portable.contains("layout/hiddenPanels"),content.constData());
            QCOMPARE(decolog::core::settingstransfer::decodeValue(portable.value("layout/hiddenPanels")).toString(),QString("cw,bandmap"));
            QCOMPARE(decolog::core::settingstransfer::decodeValue(portable.value("layout/detachedPanels")).toString(),QString("callinfo"));
            QCOMPARE(decolog::core::settingstransfer::decodeValue(portable.value("layout/layoutLocked")).toBool(),true);
            QCOMPARE(decolog::core::settingstransfer::decodeValue(portable.value("layout/mainboard/order")).toString(),QString("newqso,logbook"));
            QCOMPARE(decolog::core::settingstransfer::decodeValue(portable.value("layout/board/order")).toString(),QString("contest,score"));
            QVERIFY(!portable.contains("layout/contestModeOn"));
        }
    }
    void voiceTransferReviewPanelAB()
    {
        for (const bool needsReview : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite");
            QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium")));
            { decolog::core::LogDatabase db; QVERIFY(db.open(log)); }
            { QSettings s(QDir(settings).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
              s.setValue("ui/language","it"); s.setValue("rig/enabled",false); s.setValue("cluster/sources",QStringLiteral("[]"));
              s.setValue("layout/panel/dvk/windowWidth",360); s.setValue("layout/panel/dvk/windowHeight",250);
              s.setValue("dvk/transferReview",needsReview); s.sync(); }
            QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","4000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show","voicetransferreviewprobe","--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000));
            const auto output=app.readAll(); QCOMPARE(app.exitCode(),0);
            const QByteArray expected=needsReview ? "PROBE voice transfer review=true notice=true confirm=true" : "PROBE voice transfer review=false notice=false confirm=false";
            QVERIFY2(output.contains(expected),output.constData());
            QVERIFY2(output.contains("scrollable=true"),output.constData());
            QVERIFY2(output.contains("scrolled=true"),output.constData());
            if (needsReview) QVERIFY2(output.contains("Importazione delle impostazioni interrotta"),output.constData());
        }
    }
    void settingsUnsupportedSectionIsVisibleAB()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto settings=dir.filePath("settings"),log=dir.filePath("test.sqlite");
        QVERIFY(QDir().mkpath(QDir(settings).filePath("Decodium")));
        { LogDatabase db; QVERIFY(db.open(log)); }
        const auto ini=QDir(settings).filePath("Decodium/DecoDXLog.ini");
        { QSettings s(ini,QSettings::IniFormat); s.setValue("ui/language","it"); s.setValue("rig/enabled",false); s.setValue("cluster/sources",QStringLiteral("[]")); s.sync(); }
        QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
        QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
        QSettings source(dir.filePath("source.ini"),QSettings::IniFormat); source.setValue("ui/language","it");
        const auto valid=settingstransfer::exportSettings(source); auto invalid=QJsonDocument::fromJson(valid).object();
        invalid.insert("futureSection",true);
        auto run=[&](const QByteArray& data,QByteArray& output) {
            const auto file=dir.filePath("transfer.json"); QFile f(file); if (!f.open(QIODevice::WriteOnly|QIODevice::Truncate)) return false;
            if (f.write(data)!=data.size()) return false; f.close();
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","3500");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show",QStringLiteral("settingsimportprobe:")+file,"--grab",dir.filePath("screen.png")});
            if (!app.waitForStarted(10000) || !app.waitForFinished(30000)) { output=app.errorString().toUtf8()+app.readAll(); return false; }
            output=app.readAll(); return app.exitStatus()==QProcess::NormalExit && app.exitCode()==0;
        };
        QByteArray output; QVERIFY2(run(QJsonDocument(invalid).toJson(),output),output.constData());
        QVERIFY2(output.contains("preview=false prepared=false"),output.constData());
        QVERIFY2(output.contains("messageVisible=true"),output.constData());
        QVERIFY2(output.contains("Sezione delle impostazioni non supportata: futureSection"),output.constData());
        QVERIFY2(run(valid,output),output.constData());
        QVERIFY2(output.contains("preview=true prepared=true"),output.constData());
    }
    void savedFilterProfileTransfersBetweenRunningAppsAB()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto srcSettings=dir.filePath("source/settings"),dstSettings=dir.filePath("destination/settings");
        const auto srcLog=dir.filePath("source/log.sqlite"),dstLog=dir.filePath("destination/log.sqlite");
        QVERIFY(QDir().mkpath(QDir(srcSettings).filePath("Decodium"))); QVERIFY(QDir().mkpath(QDir(dstSettings).filePath("Decodium")));
        qint64 sourceId=0,localId=0;
        { LogDatabase db; QVERIFY(db.open(srcLog)); StationProfile p; p.uuid="source-station"; p.name="Source"; p.stationCallsign="K1SRC"; p.isDefault=true; sourceId=db.saveStationProfile(p); QVERIFY(sourceId>0); }
        { LogDatabase db; QVERIFY(db.open(dstLog)); StationProfile p; p.uuid="local-station"; p.name="Local"; p.stationCallsign="K1LOC"; p.isDefault=true; localId=db.saveStationProfile(p); QVERIFY(localId>0); }
        for (const auto& pair : {qMakePair(srcSettings,sourceId),qMakePair(dstSettings,localId)}) {
            QSettings s(QDir(pair.first).filePath("Decodium/DecoDXLog.ini"),QSettings::IniFormat);
            s.setValue("ui/language","en"); s.setValue("station/activeProfile",pair.second); s.setValue("rig/enabled",false); s.setValue("cluster/sources",QStringLiteral("[]")); s.sync();
        }
        QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
        QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
        auto run=[&](const QString& settings,const QString& log,const QString& probe,QByteArray& output) {
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","3500");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show",probe,"--grab",dir.filePath("screen.png")});
            if (!app.waitForStarted(10000) || !app.waitForFinished(30000)) { output=app.errorString().toUtf8()+app.readAll(); return false; }
            output=app.readAll(); return app.exitStatus()==QProcess::NormalExit && app.exitCode()==0;
        };
        QByteArray output; const auto archive=dir.filePath("settings.json");
        QVERIFY2(run(srcSettings,srcLog,"portablefilterfixture",output),output.constData());
        QVERIFY2(output.contains("PROBE transfer savedFilter profile="),output.constData());
        QVERIFY2(run(srcSettings,srcLog,QStringLiteral("settingstransferprobe:")+archive,output),output.constData());
        QVERIFY2(output.contains("PROBE settings transfer export=true preview=true prepared=true"),output.constData());
        QVERIFY2(run(dstSettings,dstLog,QStringLiteral("settingsimportprobe:")+archive,output),output.constData());
        QVERIFY2(output.contains("PROBE settings import device=false preview=true prepared=true"),output.constData());
        QVERIFY2(run(dstSettings,dstLog,"portablefilterread",output),output.constData());
        qint64 importedId=0;
        { LogDatabase db; QVERIFY(db.open(dstLog)); for (const auto& p : db.stationProfiles(false)) if (p.uuid==QLatin1String("source-station")) importedId=p.id; }
        QVERIFY(importedId>0); QVERIFY(importedId!=localId); QVERIFY(importedId!=sourceId);
        const auto expected=QByteArray("PROBE transfer savedFilter restored=true profile=")+QByteArray::number(importedId)+" text=SYNTHETIC";
        QVERIFY2(output.contains(expected),output.constData());
    }

    void settingsConflictIsVisibleAndCancellableAB_data()
    {
        QTest::addColumn<bool>("cancel");
        QTest::newRow("leave-pending") << false;
        QTest::newRow("cancel-pending") << true;
    }
    void settingsConflictIsVisibleAndCancellableAB()
    {
        using namespace decolog::core;
        using namespace decolog::core::settingstransfer;
        QFETCH(bool,cancel); QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto dbPath=dir.filePath("test.sqlite"), settingsRoot=dir.filePath("settings");
        { LogDatabase db; QVERIFY(db.open(dbPath)); StationProfile local;
          local.uuid="local"; local.name="Local"; local.stationCallsign="K1LOC";
          local.operatingLocation="Home"; local.myGridsquare="FN31"; local.myDxcc=291;
          QVERIFY(db.saveStationProfile(local)>0); }
        QVERIFY(QDir().mkpath(QDir(settingsRoot).filePath("Decodium")));
        { QSettings source(dir.filePath("source.ini"),QSettings::IniFormat), settings(iniPath(dir),QSettings::IniFormat);
          settings.setValue("ui/language","en"); settings.setValue("rig/enabled",false); settings.setValue("cluster/sources",QStringLiteral("[]"));
          StationProfile incoming; incoming.uuid="incoming"; incoming.name="Incoming"; incoming.stationCallsign="K1SRC";
          incoming.operatingLocation="Home"; incoming.myGridsquare="EM10"; incoming.myDxcc=291;
          QString error; QVERIFY2(stageImport(settings,exportSettings(source,{incoming},{}),dbPath,false,&error),qPrintable(error)); }
        QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
        QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen");
        env.insert("QT_QUICK_BACKEND","software"); env.insert("DECODXLOG_TEST_SILENT","1");
        env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","2500");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settingsRoot,"--db",dbPath,"--port","0",
                  "--show",cancel ? "settingspendingprobe:cancel" : "settingspendingprobe:review","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000));
        const auto output=app.readAll(); QVERIFY2(app.exitStatus()==QProcess::NormalExit && app.exitCode()==0,output.constData());
        QVERIFY2(output.contains("PROBE pending settings pending=true errorShown=true") && output.contains("different grid or DXCC")
                 && output.contains("cancelShown=true"),output.constData());
        if (cancel) QVERIFY2(output.contains("PROBE pending settings afterCancel=false"),output.constData());
        QSettings after(iniPath(dir),QSettings::IniFormat); after.sync(); QCOMPARE(after.contains("settingsTransfer/pending"),!cancel);
        LogDatabase db; QVERIFY(db.open(dbPath)); QCOMPARE(db.stationProfiles(false).size(),1);
        QCOMPARE(db.stationProfiles(false).first().myGridsquare,QString("FN31"));
    }

    void settingsWindowExportImportAcrossProcessesAB_data()
    {
        QTest::addColumn<bool>("includeDevice");
        QTest::newRow("portable-only") << false;
        QTest::newRow("include-device") << true;
    }
    void settingsWindowExportImportAcrossProcessesAB()
    {
        using namespace decolog::core;
        QFETCH(bool,includeDevice);
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto srcDir=dir.filePath("source"), dstDir=dir.filePath("destination");
        const auto srcSettings=QDir(srcDir).filePath("settings"), dstSettings=QDir(dstDir).filePath("settings");
        const auto srcLog=QDir(srcDir).filePath("source.sqlite"), dstLog=QDir(dstDir).filePath("destination.sqlite");
        QVERIFY(QDir().mkpath(QDir(srcSettings).filePath("Decodium")));
        QVERIFY(QDir().mkpath(QDir(dstSettings).filePath("Decodium")));
        { LogDatabase db; QVERIFY(db.open(srcLog)); }
        { LogDatabase db; QVERIFY(db.open(dstLog)); }
        const auto srcIni=QDir(srcSettings).filePath("Decodium/DecoDXLog.ini");
        const auto dstIni=QDir(dstSettings).filePath("Decodium/DecoDXLog.ini");
        { QSettings source(srcIni,QSettings::IniFormat); source.setValue("ui/language","en");
          source.setValue("logColors/colorB4","#123456"); source.setValue("logColors/colorB4_on",true);
          source.setValue("custom/password",QStringLiteral("synthetic-source-private"));
          source.setValue("credentials/fixture/account",QStringLiteral("synthetic-source-account"));
          source.setValue("rig/profiles",QByteArray(R"([{"id":"source-radio","name":"Source","serialPort":"source-port"},{"id":"local-radio","name":"Alternate","serialPort":"alternate-port"}])"));
          source.setValue("rig/activeProfile","source-radio");
          source.setValue("rig/serialPort","source-port"); source.setValue("rig/enabled",false); source.setValue("cluster/sources",QStringLiteral("[]")); source.sync(); }
        { QSettings target(dstIni,QSettings::IniFormat); target.setValue("ui/language","en");
          target.setValue("logColors/colorB4","#654321"); target.setValue("rig/serialPort","local-port");
          target.setValue("custom/password",QStringLiteral("synthetic-local-private"));
          target.setValue("rig/profiles",QByteArray(R"([{"id":"local-radio","name":"Local","serialPort":"local-port"}])"));
          target.setValue("rig/activeProfile","local-radio");
          target.setValue("rig/enabled",false); target.setValue("cluster/sources",QStringLiteral("[]")); target.sync(); }
        QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
        QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
        const auto archive=dir.filePath("settings-export.json");
        auto run=[&](const QString& settings,const QString& log,const QString& probe,QByteArray& output) {
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment();
            env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.path());
            env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","2500");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",settings,"--db",log,"--port","0","--show",probe,"--grab",dir.filePath("screen.png")});
            if (!app.waitForStarted(10000) || !app.waitForFinished(30000)) { output=app.errorString().toUtf8()+app.readAll(); return false; }
            output=app.readAll(); return app.exitStatus()==QProcess::NormalExit && app.exitCode()==0;
        };
        QByteArray output;
        QVERIFY2(run(srcSettings,srcLog,QStringLiteral("settingstransferprobe:")+archive,output),output.constData());
        QVERIFY2(output.contains("PROBE settings transfer export=true preview=true prepared=true"),output.constData());
        QVERIFY(QFileInfo::exists(archive));
        { QFile exported(archive); QVERIFY(exported.open(QIODevice::ReadOnly)); const auto bytes=exported.readAll();
          QVERIFY(!bytes.contains("synthetic-source-private")); QVERIFY(!bytes.contains("synthetic-source-account"));
          const auto root=QJsonDocument::fromJson(bytes).object(); QVERIFY(root.value("omittedSensitiveCount").toInt()>=2); }
        const auto probe=includeDevice ? QStringLiteral("settingsimportdeviceprobe:") : QStringLiteral("settingsimportprobe:");
        QVERIFY2(run(dstSettings,dstLog,probe+archive,output),output.constData());
        const auto expected=includeDevice ? QByteArray("PROBE settings import device=true preview=true prepared=true") : QByteArray("PROBE settings import device=false preview=true prepared=true");
        QVERIFY2(output.contains(expected),output.constData());
        { QSettings target(dstIni,QSettings::IniFormat); QVERIFY(target.contains("settingsTransfer/pending"));
          QCOMPARE(target.value("logColors/colorB4").toString(),QString("#654321")); }
        QVERIFY2(run(dstSettings,dstLog,QStringLiteral("badge"),output),output.constData());
        QSettings target(dstIni,QSettings::IniFormat); target.sync();
        QVERIFY(!target.contains("settingsTransfer/pending"));
        QCOMPARE(target.value("logColors/colorB4").toString(),QString("#123456"));
        QVERIFY(target.value("logColors/colorB4_on").toBool());
        QCOMPARE(target.value("rig/serialPort").toString(),QString("local-port"));
        QCOMPARE(target.value("custom/password").toString(),QString("synthetic-local-private"));
        QCOMPARE(target.value("rig/activeProfile").toString(),QString("local-radio"));
        const auto profiles=QJsonDocument::fromJson(target.value("rig/profiles").toByteArray()).array();
        bool foundSource=false, foundLocal=false, foundAlternative=false;
        for (const auto& value : profiles) {
            const auto profile=value.toObject();
            if (profile.value("id").toString()==QLatin1String("source-radio")) {
                foundSource=true; QCOMPARE(profile.value("serialPort").toString(),QString("source-port"));
            }
            if (profile.value("id").toString()==QLatin1String("local-radio")) foundLocal=true;
            if (profile.value("name").toString()==QLatin1String("Alternate [alternative]")) {
                foundAlternative=true; QCOMPARE(profile.value("serialPort").toString(),QString("alternate-port"));
            }
        }
        QVERIFY(foundLocal); QCOMPARE(foundSource,includeDevice); QCOMPARE(foundAlternative,includeDevice);
    }

    void profileImportStartupConflictAB_data()
    {
        QTest::addColumn<bool>("conflict");
        QTest::newRow("matching-location") << false;
        QTest::newRow("conflicting-location") << true;
    }
    void profileImportStartupConflictAB()
    {
        using namespace decolog::core;
        using namespace decolog::core::settingstransfer;
        QFETCH(bool,conflict); QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto logPath=dir.filePath("test.sqlite");
        {
            LogDatabase db; QVERIFY(db.open(logPath));
            StationProfile local; local.uuid="local"; local.name="Local"; local.stationCallsign="K1LOC";
            local.operatingLocation="Home"; local.myGridsquare="FN31"; local.myDxcc=291;
            QVERIFY(db.saveStationProfile(local)>0);
        }
        QDir().mkpath(QFileInfo(iniPath(dir)).absolutePath());
        {
            QSettings source(dir.filePath("source.ini"),QSettings::IniFormat), settings(iniPath(dir),QSettings::IniFormat);
            settings.setValue("ui/language","en"); settings.setValue("rig/enabled",false); settings.setValue("cluster/sources",QStringLiteral("[]"));
            StationProfile incoming; incoming.uuid="incoming"; incoming.name="Incoming"; incoming.stationCallsign="K1SRC";
            incoming.operatingLocation="Home"; incoming.myGridsquare=conflict ? "EM10" : "FN31"; incoming.myDxcc=291;
            QString error; QVERIFY2(stageImport(settings,exportSettings(source,{incoming},{}),logPath,false,&error),qPrintable(error));
        }
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("badge"),output,2000,true),output.constData());
        QSettings after(iniPath(dir),QSettings::IniFormat); after.sync();
        QCOMPARE(after.contains("settingsTransfer/pending"),conflict);
        LogDatabase db; QVERIFY(db.open(logPath));
        QCOMPARE(db.stationProfiles(false).size(),conflict ? 1 : 2);
        if (conflict) {
            QVERIFY2(output.contains("[activity] SETTINGS|error|") && output.contains("different grid or DXCC"),output.constData());
            QCOMPARE(db.stationProfiles(false).first().myGridsquare,QString("FN31"));
        } else QVERIFY2(output.contains("[activity] SETTINGS|success|"),output.constData());
    }

    void radioImportOutcomeAtStartupAB_data()
    {
        QTest::addColumn<bool>("malformed");
        QTest::newRow("valid") << false;
        QTest::newRow("malformed-kept") << true;
    }
    void radioImportOutcomeAtStartupAB()
    {
        using namespace decolog::core;
        using namespace decolog::core::settingstransfer;
        QFETCH(bool,malformed); QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto path=dir.filePath("test.sqlite"); { LogDatabase db; QVERIFY(db.open(path)); }
        QDir().mkpath(QFileInfo(iniPath(dir)).absolutePath());
        const QByteArray original=R"({"password":"synthetic")";
        {
            QSettings source(dir.filePath("source.ini"),QSettings::IniFormat),settings(iniPath(dir),QSettings::IniFormat);
            source.setValue("rig/profiles",QByteArray(R"([{"id":"incoming","name":"Incoming"}])"));
            settings.setValue("ui/language","en"); settings.setValue("rig/enabled",false);
            settings.setValue("cluster/sources",QStringLiteral("[]"));
            if (malformed) { settings.setValue("rig/profiles",original); settings.setValue("rig/activeProfile","local"); }
            QString error; QVERIFY2(stageImport(settings,exportSettings(source),path,true,&error),qPrintable(error));
        }
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("badge"),output,2000,true),output.constData());
        QSettings after(iniPath(dir),QSettings::IniFormat); after.sync();
        if (malformed) {
            QVERIFY2(output.contains("[activity] SETTINGS|warning|Settings import finished with items kept or not imported"),output.constData());
            QVERIFY2(output.contains("Existing items kept: rig/profiles"),output.constData());
            QCOMPARE(after.value("rig/profiles").toByteArray(),original);
        } else {
            QVERIFY2(output.contains("[activity] SETTINGS|success|Settings import completed"),output.constData());
            QCOMPARE(QJsonDocument::fromJson(after.value("rig/profiles").toByteArray()).array().size(),1);
        }
        QVERIFY(!after.contains("settingsTransfer/pending"));
    }

    void importedRadioRecoveryThroughSetup()
    {
        using namespace decolog::core;
        using namespace decolog::core::settingstransfer;
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("test.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); }
        QDir().mkpath(QFileInfo(iniPath(dir)).absolutePath());
        const QByteArray original=R"({"password":"synthetic")";
        {
            QSettings source(dir.filePath("source.ini"),QSettings::IniFormat),settings(iniPath(dir),QSettings::IniFormat);
            source.setValue("rig/profiles",QByteArray(R"([{"id":"incoming","name":"Incoming"}])"));
            settings.setValue("ui/language","en"); settings.setValue("rig/enabled",false); settings.setValue("rig/profiles",original);
            settings.setValue("rig/activeProfile","old"); settings.setValue("cluster/sources",QStringLiteral("[]"));
            QString error; QVERIFY2(stageImport(settings,exportSettings(source),path,true,&error),qPrintable(error));
        }
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("badge"),output,2000,true),output.constData());
        { QSettings staged(iniPath(dir),QSettings::IniFormat); staged.sync();
          QCOMPARE(staged.value("rig/profiles").toByteArray(),original);
          QVERIFY(!staged.value("rig/importedProfilesPending").toByteArray().isEmpty()); }
        {
            QSettings source(dir.filePath("source-second.ini"),QSettings::IniFormat),settings(iniPath(dir),QSettings::IniFormat);
            source.setValue("rig/profiles",QByteArray(R"([{"id":"incoming","name":"Different"},{"id":"second","name":"Second"}])"));
            QString error; QVERIFY2(stageImport(settings,exportSettings(source),path,true,&error),qPrintable(error));
        }
        QVERIFY2(launch(dir,QStringLiteral("badge"),output,2000,true),output.constData());
        QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
        QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen");
        env.insert("QT_QUICK_BACKEND","software"); env.insert("DECODXLOG_TEST_SILENT","1");
        env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","2500");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,
            "--port","0","--show","radioprofilerecoveryprobe:use","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000)); output=app.readAll();
        QVERIFY2(app.exitStatus()==QProcess::NormalExit && app.exitCode()==0,output.constData());
        QVERIFY2(output.contains("PROBE imported radio available=true names=Incoming, Different [alternative], Second"),output.constData());
        QVERIFY2(output.contains("PROBE radio profile prepared=true"),output.constData());
        { QSettings prepared(iniPath(dir),QSettings::IniFormat); prepared.sync();
          QCOMPARE(prepared.value("rig/profilesRecovery").toByteArray(),original);
          QCOMPARE(prepared.value("rig/activeProfile").toString(),QString("incoming"));
          QVERIFY(!prepared.value("rig/enabled").toBool()); QVERIFY(!prepared.value("rig/keyerAutoOpen",true).toBool());
          QVERIFY(!prepared.contains("rig/importedProfilesPending")); }
        QVERIFY2(launch(dir,QStringLiteral("badge"),output,2000,true),output.constData());
        QVERIFY(!output.contains("Radio profiles could not be read"));
        QSettings final(iniPath(dir),QSettings::IniFormat); final.sync();
        QCOMPARE(final.value("rig/profilesRecovery").toByteArray(),original);
        QCOMPARE(final.value("rig/activeProfile").toString(),QString("incoming"));
        QCOMPARE(QJsonDocument::fromJson(final.value("rig/profiles").toByteArray()).array().size(),3);
    }

    void interruptedImportRecoversAtStartup_data()
    {
        QTest::addColumn<bool>("sameLog");
        QTest::newRow("matching-log-retries") << true;
        QTest::newRow("different-log-keeps-pending") << false;
    }
    void interruptedImportRecoversAtStartup()
    {
        using namespace decolog::core;
        using namespace decolog::core::settingstransfer;
        QFETCH(bool,sameLog);
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto otherPath=dir.filePath("test.sqlite"), originalPath=sameLog ? otherPath : dir.filePath("source-log.sqlite");
        qint64 localId=0;
        {
            if (!sameLog) { LogDatabase original; QVERIFY(original.open(originalPath)); }
            LogDatabase other; QVERIFY(other.open(otherPath));
            StationProfile p; p.uuid="other-local"; p.name="Local"; p.stationCallsign="K1LOC"; p.isDefault=true;
            localId=other.saveStationProfile(p); QVERIFY(localId>0);
        }
        QDir().mkpath(QFileInfo(iniPath(dir)).absolutePath());
        {
            QSettings source(dir.filePath("source.ini"),QSettings::IniFormat), settings(iniPath(dir),QSettings::IniFormat);
            settings.setValue("station/activeProfile",localId); settings.setValue("awards/profile",0);
            const QVariantMap filters{{"Local",QVariantMap{{"profile",localId},{"text","K1AAA"}}}};
            settings.setValue("layout/savedFilters",filters);
            settings.setValue("rig/enabled",false); settings.setValue("cluster/sources",QStringLiteral("[]"));
            QString error; QVERIFY2(stageImport(settings,exportSettings(source),originalPath,false,&error),qPrintable(error));
            settings.setValue("settingsTransfer/selectionRecovery",QVariantMap{{"stationPresent",true},{"stationValue",localId},{"awardPresent",true},{"awardValue",0},{"filtersPresent",true},{"filtersValue",filters},
                {"reviewSnapshot",QVariantMap{{"udp/importedForward","127.0.0.1:26000"}}}});
            settings.setValue("station/activeProfile",qint64(999)); settings.setValue("awards/profile",qint64(999));
            settings.setValue("api/importedPort",4521); settings.setValue("udp/importedForward","127.0.0.1:25002");
            settings.setValue("layout/savedFilters",QVariantMap{{"Stale",QVariantMap{{"profile",qint64(999)}}}}); settings.sync();
            QCOMPARE(settings.status(),QSettings::NoError);
        }
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("badge"),output,2000),output.constData());
        QSettings after(iniPath(dir),QSettings::IniFormat); after.sync();
        QCOMPARE(after.value("station/activeProfile").toLongLong(),localId);
        QCOMPARE(after.value("awards/profile").toLongLong(),qint64(0));
        QVERIFY(!after.contains("api/importedPort"));
        QCOMPARE(after.value("udp/importedForward").toString(),QString("127.0.0.1:26000"));
        const auto filters=after.value("layout/savedFilters").toMap();
        QVERIFY(!filters.contains("Stale")); QCOMPARE(filters.value("Local").toMap().value("profile").toLongLong(),localId);
        QCOMPARE(after.contains("settingsTransfer/pending"),!sameLog);
        QVERIFY(!after.contains("settingsTransfer/selectionRecovery"));
    }

    void killedImportRecoversAtStartup_data()
    {
        QTest::addColumn<bool>("legacyRadio");
        QTest::newRow("radio-profile") << false;
        QTest::newRow("legacy-radio-fields") << true;
    }
    void killedImportRecoversAtStartup()
    {
        using namespace decolog::core;
        using namespace decolog::core::settingstransfer;
        QFETCH(bool,legacyRadio);
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("test.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); }
        QDir().mkpath(QFileInfo(iniPath(dir)).absolutePath());
        {
            QSettings source(dir.filePath("source.ini"),QSettings::IniFormat), settings(iniPath(dir),QSettings::IniFormat);
            source.setValue("api/port",4521); source.setValue("ui/theme","light");
            if (legacyRadio) { source.setValue("rig/model",2031); source.setValue("rig/serialPort","COM3"); }
            else source.setValue("rig/profiles",QByteArray(R"([{"id":"local-radio","name":"Incoming"}])"));
            settings.setValue("rig/profiles",QByteArray(R"([{"id":"local-radio","name":"Local","password":"synthetic-radio-secret"}])"));
            settings.setValue("rig/activeProfile","local-radio");
            settings.setValue("ui/theme","dark"); settings.setValue("udp/importedForward","127.0.0.1:26000");
            settings.setValue("credentials/synthetic/secret","synthetic-test-secret");
            const auto cluster=[](const QString& id,const QString& commands) {
                return QString::fromUtf8(QJsonDocument(QJsonArray{QJsonObject{{"id",id},{"name",id},{"type","cluster"},
                    {"host","example.test"},{"port",7300},{"login","K1AAA"},{"enabled",false},{"commands",commands}}}).toJson(QJsonDocument::Compact));
            };
            source.setValue("cluster/sources",cluster("incoming",""));
            settings.setValue("rig/enabled",false); settings.setValue("cluster/sources",cluster("local","PASSWORD synthetic-local-secret"));
            StationProfile incoming; incoming.uuid="killed-import"; incoming.name="Imported"; incoming.stationCallsign="K1AAA";
            QString error; QVERIFY2(stageImport(settings,exportSettings(source,{incoming},incoming.uuid),path,true,&error),qPrintable(error));
        }
        const QString connectionName=QStringLiteral("transfer-kill-reader");
        QString importedRadioId;
        {
            QSqlDatabase reader=QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),connectionName);
            reader.setDatabaseName(path); QVERIFY(reader.open()); QSqlQuery query(reader);
            QVERIFY2(query.exec("PRAGMA journal_mode=DELETE"),qPrintable(query.lastError().text())); query.finish();
            QVERIFY(query.exec("BEGIN")); QVERIFY(query.exec("SELECT count(*) FROM station_profile")); QVERIFY(query.next());
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen");
            env.insert("QT_QUICK_BACKEND","software"); env.insert("DECODXLOG_TEST_SILENT","1");
            env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","2000");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),
                "--db",path,"--port","0","--show","badge","--grab",dir.filePath("screen.png")});
            QVERIFY2(app.waitForStarted(10000),qPrintable(app.errorString()));
            QElapsedTimer timer; timer.start(); bool staged=false;
            while (timer.elapsed()<10000 && app.state()!=QProcess::NotRunning) {
                QSettings observed(iniPath(dir),QSettings::IniFormat); observed.sync();
                if (observed.value("api/importedPort").toInt()==4521 && observed.contains("settingsTransfer/selectionRecovery")) {
                    const auto recovery=observed.value("settingsTransfer/selectionRecovery").toMap();
                    const auto snapshot=recovery.value("settingsSnapshot").toMap();
                    QCOMPARE(snapshot.value("ui/theme").toString(),QString("dark"));
                    QVERIFY(!snapshot.contains("credentials/synthetic/secret"));
                    QVERIFY(!snapshot.contains("dvk/transferReview"));
                    QVERIFY(!snapshot.contains("cluster/sources"));
                    QCOMPARE(recovery.value("clusterAddedIds").toStringList(),QStringList{"incoming"});
                    QVERIFY(!snapshot.contains("rig/profiles"));
                    const auto ids=recovery.value("radioAddedIds").toStringList(); QCOMPARE(ids.size(),1);
                    importedRadioId=ids.first(); QVERIFY(importedRadioId!=QLatin1String("local-radio"));
                    staged=true; break;
                }
                QTest::qWait(10);
            }
            QVERIFY2(staged,app.readAll().constData());
            // The held reader prevents the log transaction from committing in
            // DELETE mode after settings have been persisted.
            QVERIFY(app.state()!=QProcess::NotRunning); app.kill(); QVERIFY(app.waitForFinished(5000));
            query.finish(); QVERIFY(query.exec("ROLLBACK")); reader.close();
        }
        QSqlDatabase::removeDatabase(connectionName);
        { LogDatabase db; QVERIFY(db.open(path)); QVERIFY(db.stationProfiles(false).isEmpty()); }
        // A separate instance may save an unrelated preference before recovery.
        { QSettings independent(iniPath(dir),QSettings::IniFormat); independent.setValue("ui/language","it"); independent.sync(); }
        const auto otherPath=dir.filePath("other.sqlite"); { LogDatabase other; QVERIFY(other.open(otherPath)); }
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen");
        env.insert("QT_QUICK_BACKEND","software"); env.insert("DECODXLOG_TEST_SILENT","1");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","2000");
        QProcess other; other.setProcessEnvironment(env); other.setProcessChannelMode(QProcess::MergedChannels);
        other.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),
            "--db",otherPath,"--port","0","--show","badge","--grab",dir.filePath("other-screen.png")});
        QVERIFY(other.waitForStarted(10000)); QVERIFY2(other.waitForFinished(40000),qPrintable(other.errorString()));
        QCOMPARE(other.exitStatus(),QProcess::NormalExit); QCOMPARE(other.exitCode(),0);
        { QSettings recovered(iniPath(dir),QSettings::IniFormat); recovered.sync();
          QVERIFY(!recovered.contains("api/importedPort")); QVERIFY(recovered.contains("settingsTransfer/pending"));
          QCOMPARE(recovered.value("ui/theme").toString(),QString("dark"));
          QCOMPARE(recovered.value("ui/language").toString(),QString("it"));
          QCOMPARE(recovered.value("credentials/synthetic/secret").toString(),QString("synthetic-test-secret"));
          const auto clusters=QJsonDocument::fromJson(recovered.value("cluster/sources").toByteArray()).array();
          QCOMPARE(clusters.size(),1); QCOMPARE(clusters.first().toObject().value("commands").toString(),QString("PASSWORD synthetic-local-secret"));
          const auto radios=QJsonDocument::fromJson(recovered.value("rig/profiles").toByteArray()).array();
          QCOMPARE(radios.size(),1); QCOMPARE(radios.first().toObject().value("password").toString(),QString("synthetic-radio-secret"));
          QCOMPARE(recovered.value("udp/importedForward").toString(),QString("127.0.0.1:26000")); }
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("badge"),output,2000),output.constData());
        QSettings after(iniPath(dir),QSettings::IniFormat); after.sync();
        QCOMPARE(after.value("api/importedPort").toInt(),4521);
        QCOMPARE(after.value("udp/importedForward").toString(),QString("127.0.0.1:26000"));
        QCOMPARE(QJsonDocument::fromJson(after.value("cluster/sources").toByteArray()).array().size(),2);
        const auto finalRadios=QJsonDocument::fromJson(after.value("rig/profiles").toByteArray()).array();
        QCOMPARE(finalRadios.size(),2); QCOMPARE(finalRadios.last().toObject().value("id").toString(),importedRadioId);
        QVERIFY(!after.contains("settingsTransfer/pending")); QVERIFY(!after.contains("settingsTransfer/selectionRecovery"));
        LogDatabase db; QVERIFY(db.open(path)); QCOMPARE(db.stationProfiles(false).size(),1);
    }

    void radioProfileRecoveryNoticeAB_data()
    {
        QTest::addColumn<bool>("malformed");
        QTest::newRow("malformed") << true;
        QTest::newRow("valid") << false;
    }
    void radioProfileRecoveryNoticeAB()
    {
        QFETCH(bool,malformed); QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QByteArray original=malformed ? QByteArray(R"({"password":"synthetic")")
            : QByteArray(R"([{"id":"original","name":"Local"}])");
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("rig/profiles",original);
          settings.setValue("rig/activeProfile","original"); settings.setValue("rig/enabled",false); settings.setValue("ui/language","en"); settings.sync(); }
        QFile marker(dir.filePath(".decodxlog-bulk-test")); QVERIFY(marker.open(QIODevice::WriteOnly));
        QCOMPARE(marker.write("synthetic-test-only\n"),qint64(20)); marker.close();
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen");
        env.insert("QT_QUICK_BACKEND","software"); env.insert("DECODXLOG_TEST_SILENT","1");
        env.insert("DECODXLOG_DATA_ROOT",dir.path()); env.insert("DECODXLOG_BULK_TEST_MODE","1"); env.insert("DECODXLOG_GRAB_MS","2500");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",dir.filePath("test.sqlite"),
            "--port","0","--show","radioprofilerecoveryprobe","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QVERIFY(app.waitForFinished(30000));
        const auto output=app.readAll(); QVERIFY2(app.exitStatus()==QProcess::NormalExit && app.exitCode()==0,output.constData());
        const auto expected=malformed ? "PROBE radio profile recovery warning=true controlsEnabled=false"
                                      : "PROBE radio profile recovery warning=false controlsEnabled=true";
        QVERIFY2(output.contains(expected),output.constData());
        QSettings after(iniPath(dir),QSettings::IniFormat); after.sync(); QCOMPARE(after.value("rig/profiles").toByteArray(),original);
    }
    void malformedRadioProfilesSurviveAppStartup()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        QTcpServer radio; QVERIFY(radio.listen(QHostAddress::LocalHost,0));
        const QByteArray original=R"({"password":"synthetic")";
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("rig/profiles",original);
          settings.setValue("rig/activeProfile","original"); settings.setValue("rig/enabled",true);
          settings.setValue("rig/link","network"); settings.setValue("rig/host","127.0.0.1");
          settings.setValue("rig/port",radio.serverPort()); settings.setValue("ui/language","en"); settings.sync(); }
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("badge"),output,2000,true),output.constData());
        QVERIFY(!radio.hasPendingConnections());
        QSettings after(iniPath(dir),QSettings::IniFormat); after.sync();
        QCOMPARE(after.value("rig/profiles").toByteArray(),original);
        QCOMPARE(after.value("rig/activeProfile").toString(),QString("original"));
        QVERIFY(after.value("rig/enabled").toBool());
        QVERIFY2(output.contains("[activity] CAT|warning|") && output.contains("Radio profiles could not be read"),output.constData());
    }

    void csvEncodingErrorsReachDesktopPreview()
    {
        using namespace decolog::core;
        QStringEncoder encoder(QStringConverter::Utf16LE);
        const QByteArray complete = QByteArray::fromHex("fffe") + encoder(QStringLiteral("Call,Name\nK1ABC,Jose\n"));
        const QByteArray truncated = complete.left(complete.size() - 1);
        const QByteArray badUtf8 = QByteArray::fromHex("efbbbf") + QByteArray("Name,Call\nJose,K1ABC") + char(0xff);
        for (const char* language : {"en", "it"}) {
            for (const auto& fixture : {qMakePair(truncated, QStringLiteral("UTF-16")), qMakePair(badUtf8, QStringLiteral("UTF-8"))}) {
                QTemporaryDir dir;
                QVERIFY(dir.isValid());
                seed(dir, "", true);
                { QSettings settings(iniPath(dir), QSettings::IniFormat); settings.setValue("ui/language", language); settings.sync(); }
                const QString path = dir.filePath("invalid.csv");
                QFile file(path);
                QVERIFY(file.open(QIODevice::WriteOnly));
                QCOMPARE(file.write(fixture.first), qint64(fixture.first.size()));
                file.close();
                QByteArray output;
                QVERIFY2(launch(dir, "importerrorprobe:" + path, output, 4000), output.constData());
                QVERIFY2(output.contains("PROBE importerror open=true ok=false importEnabled=false"), output.constData());
                QVERIFY2(output.contains(fixture.second.toUtf8()), output.constData());
                const QByteArray expected = QByteArray(language) == "it" ? "Il CSV dichiara" : "CSV declares";
                QVERIFY2(output.contains(expected), output.constData());
                LogDatabase db;
                QVERIFY(db.open(dir.filePath("test.sqlite")));
                QCOMPARE(db.qsoCount(), qint64(0));
                QVERIFY(file.open(QIODevice::ReadOnly));
                QCOMPARE(file.readAll(), fixture.first);
            }
        }
    }

    void utf16CsvImportsThroughDesktopPreview()
    {
        using namespace decolog::core;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        seed(dir, "", true);
        QStringEncoder encoder(QStringConverter::Utf16LE);
        const QString content = QString::fromUtf8("Call\tDate\tTime\tBand\tMode\tName\nK1ABC\t2026-09-10\t12:05\t20m\tCW\tJos\xc3\xa9\n");
        const QByteArray source = QByteArray::fromHex("fffe") + encoder(content);
        const QString path = dir.filePath("source.csv");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(source), qint64(source.size()));
        file.close();
        QByteArray output;
        QVERIFY2(launch(dir, "importsnapshotprobe:" + path, output, 7000), output.constData());
        QVERIFY2(output.contains("PROBE importsnapshot ready"), output.constData());
        LogDatabase db;
        QVERIFY(db.open(dir.filePath("test.sqlite")));
        QCOMPARE(db.qsoCount(), qint64(1));
        const auto records = adif::parse(db.exportAdif()).records;
        QCOMPARE(records.size(), 1);
        QCOMPARE(records.first().value("CALL"), QString("K1ABC"));
        QCOMPARE(records.first().value("NAME"), QString::fromUtf8("Jos\xc3\xa9"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), source);
    }

    void unresolvedApiReviewShowsSerialInDesktop()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","en"); settings.sync(); }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          QVERIFY(db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20260101"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0);
          QVERIFY(db.claimApiIdempotency("key",{"<CALL:5>K1ABC<QSO_DATE:8>20260101<TIME_ON:6>120000<BAND:3>20m<MODE:2>CW<STX:2>77<STX_STRING:3>599<EOR>",0,"application/json","owner",{},QByteArray("adif"),QByteArray("fixture")})); }
        QByteArray output; QVERIFY2(launch(dir,"apipendingprobe",output,4000),output.constData());
        QVERIFY2(output.contains("Requested serial: 77") && output.contains("exchange: 599") && output.contains("Possible match in log"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.apiIdempotency("key")->status,0);
    }
    void unresolvedContestConflictIsVisibleAndCannotBeMarked()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","en"); settings.sync(); }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          const QByteArray body="<CALL:5>K1ABC<STX:2>77<STX:2>78<EOR>";
          QVERIFY(db.claimApiIdempotency("key",{body,0,"application/json","owner",{},QByteArray("adif"),QByteArray("fixture")})); }
        QByteArray output; QVERIFY2(launch(dir,"apipendingprobe",output,4000),output.constData());
        QVERIFY2(output.contains("contacts=0") && output.contains("truncated=true canMark=false") &&
                 output.contains("Repeated field STX has conflicting values"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.apiIdempotency("key")->status,0);
    }

    void manualQsoRejectsAmbiguousCustomFieldNames()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QByteArray output;
        QVERIFY2(launch(dir,"customcollisionprobe",output,4000),output.constData());
        const QByteArray marker="PROBE custom collision "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
        const auto obj=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
        QVERIFY(!obj.value("error").toString().isEmpty()); QVERIFY(obj.value("valid").toString().isEmpty());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(1));
        const auto q=db.record(1); QVERIFY(q); QCOMPARE(q->value("CALL"),QString("K1DEF")); QCOMPARE(q->value("APP_TEST_VALUE"),QString("one"));
    }
    void clusterFilterPopupContainsControlsWithManyPresets()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QByteArray output;
        QVERIFY2(launch(dir,"clusterfilterlayoutprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE filterLayout fits=true popupFits=true count=25 chipsFit=true") &&
                 output.contains("PROBE filterLayout lastVisible=true nameIntact=true deleted=true remaining=24") &&
                 output.contains("PROBE filterLayout edited=true savedAndLoaded=true remaining=24") &&
                 output.contains("PROBE filterLayout closed=true"),output.constData());
    }
    void clusterFilterPopupWorksWithoutPresets()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QByteArray output;
        QVERIFY2(launch(dir,"clusterfilteremptyprobe",output,4000),output.constData());
        QVERIFY2(output.contains("PROBE filterEmpty fits=true count=0 chipsFit=true") && output.contains("PROBE filterEmpty closed=true"),output.constData());
    }
    void clusterAlertFilterEditorStillWorks()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QByteArray output;
        QVERIFY2(launch(dir,"clusteralertfilterprobe",output,4000),output.constData());
        QVERIFY2(output.contains("PROBE alertFilter chipsFit=true toggled=true saved=true closed=true"),output.constData());
    }

    void unsupportedCqContestShowsNoScoreInDesktop()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","en"); settings.sync(); }
        QByteArray output; QVERIFY2(launch(dir,"contestunsupportedprobe",output,4000),output.constData());
        QVERIFY2(output.contains("PROBE contestUnsupported valid=false warning=true") && output.contains("scoring and Cabrillo export require a verified rule sheet"),output.constData());
    }

    void radioNetParticipantEditRejectsExternalCallChange()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        auto env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","7000");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",dir.filePath("test.sqlite"),"--port","0","--show","radionetcallprobe","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE participantCall ready") && timer.elapsed()<10000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(100); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE participantCall ready"),output.constData());
        { LogDatabase external; QVERIFY(external.openExistingReadWrite(dir.filePath("test.sqlite"))); QSqlQuery q(external.connection());
          QVERIFY2(q.exec("UPDATE radio_net_member SET call='K1BBB' WHERE call='K1AAA'"),qPrintable(q.lastError().text())); QCOMPARE(q.numRowsAffected(),qint64(1)); }
        QVERIFY(app.waitForFinished(15000)); output+=app.readAll();
        QVERIFY2(output.contains("PROBE participantCall rejected=true visible=true"),output.constData()); QCOMPARE(app.exitCode(),0);
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); RadioNet net(&db); net.load();
        QCOMPARE(net.members().first().toMap().value("call").toString(),QString("K1BBB"));
        QCOMPARE(net.members().first().toMap().value("name").toString(),QString("Alice")); QCOMPARE(db.qsoCount(),qint64(0));
    }

    void radioNetDoesNotHighlightDepartedCurrentTurn()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QByteArray output;
        QVERIFY2(launch(dir,"radionetdepartedprobe",output,4000),output.constData());
        QVERIFY2(output.contains("PROBE departed turn before=true hidden=true next=true") && !output.contains("TypeError"),output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }

    void radioNetParticipantEditInDesktop()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QByteArray output;
        QVERIFY2(launch(dir,QStringLiteral("radioneteditprobe"),output,4000),output.constData());
        QVERIFY2(output.contains("PROBE participantEdit stale=true visible=true"),output.constData());
        QVERIFY2(output.contains("PROBE participantEdit saved=true name=Alicia notes="),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); RadioNet net(&db); net.load();
        QCOMPARE(net.members().first().toMap().value("name").toString(),QString("Alicia"));
        QCOMPARE(net.members().first().toMap().value("notes").toString(),QString());
        QCOMPARE(db.qsoCount(),qint64(0));
    }
    void incompleteApiReviewIsDisabledInDesktop()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        {
            LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QByteArray body;
            for (int i=0;i<11;++i) body+="<CALL:5>K1ABC<EOR>";
            QVERIFY(db.claimApiIdempotency("eleven",{body,0,"application/json","owner",{},QByteArray("adif"),QByteArray("fixture")}));
        }
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("apipendingprobe"),output),output.constData());
        QVERIFY2(output.contains("PROBE API pending rows=1 row=true contacts=10 call=K1ABC truncated=true canMark=false"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto entry=db.apiIdempotency("eleven");
        QVERIFY(entry); QCOMPARE(entry->status,0); QCOMPARE(db.qsoCount(),qint64(0));
    }

    void truncatedApiContactIsDisabledInDesktop()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        {
            LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
            const QByteArray body="<CALL:33>"+QByteArray(33,'X')+"<EOR>";
            QVERIFY(db.claimApiIdempotency("long",{body,0,"application/json","owner",{},QByteArray("adif"),QByteArray("fixture")}));
        }
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("apipendingprobe"),output),output.constData());
        QVERIFY2(output.contains("contacts=1 call=XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX truncated=true canMark=false"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto entry=db.apiIdempotency("long");
        QVERIFY(entry); QCOMPARE(entry->status,0);
    }

    void extensionKeysUiCreatesAndRevokes()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir, "", true); QByteArray output;
        QTcpServer port; QVERIFY(port.listen(QHostAddress::LocalHost, 0)); const auto apiPort = port.serverPort(); port.close();
        { QSettings settings(iniPath(dir), QSettings::IniFormat); settings.setValue(QStringLiteral("api/port"), apiPort); settings.sync(); }
        QVERIFY2(launch(dir, QStringLiteral("extensionkeysprobe"), output, 5000), output.constData());
        QVERIFY2(output.contains("PROBE extension create=true error=0"), output.constData());
        QVERIFY2(output.contains("PROBE extension revoke=true error=0"), output.constData());
        QVERIFY2(output.contains("PROBE extension access=200,403,401"), output.constData());
        QVERIFY2(!output.contains("TypeError") && !output.contains("ReferenceError"), output.constData());
        QSettings settings(iniPath(dir), QSettings::IniFormat);
        QCOMPARE(QJsonDocument::fromJson(settings.value(QStringLiteral("api/extensionCredentials")).toByteArray()).array().size(),0);
    }
    void initTestCase()
    {
#ifdef Q_OS_WIN
        qputenv("DECODXLOG_TEST_UTF8_LOG","1");
#endif
    }
    void stationNetworkReceivedQsoReview_data()
    {
        QTest::addColumn<bool>("accept"); QTest::addColumn<QString>("kind"); QTest::addColumn<bool>("secure");
        QTest::newRow("reject insert") << false << QStringLiteral("insert") << true; QTest::newRow("accept insert") << true << QStringLiteral("insert") << true;
        QTest::newRow("reject edit") << false << QStringLiteral("edit") << true; QTest::newRow("accept edit") << true << QStringLiteral("edit") << true;
        QTest::newRow("reject delete") << false << QStringLiteral("delete") << true; QTest::newRow("accept delete") << true << QStringLiteral("delete") << true;
        QTest::newRow("reject clear insert") << false << QStringLiteral("insert") << false; QTest::newRow("accept clear insert") << true << QStringLiteral("insert") << false;
    }
    void stationNetworkReceivedQsoReview()
    {
        using namespace decolog::core; QFETCH(bool,accept); QFETCH(QString,kind); QFETCH(bool,secure); QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        QUdpSocket probe; QVERIFY(probe.bind(QHostAddress::LocalHost,0)); const auto port=probe.localPort(); probe.close();
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("net/enabled",false); settings.setValue("net/id","receiver"); settings.setValue("net/group","FIELD"); settings.setValue("net/port",port); settings.setValue("ui/language",accept?"it":"en"); settings.sync(); }
        ContestNetInventoryRow row; QString logIdentity; qint64 localId=0;
        AdifRecord record{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"COMMENT","network review"},{"NAME","Remote"}};
        { LogDatabase source; const auto path=dir.filePath("source.sqlite"); QVERIFY(source.open(path)); const auto inserted=source.insertQso(record,"fixture"); QVERIFY(inserted.id>0);
          if (kind=="delete") QVERIFY(source.softDeleteQso(inserted.id));
          ContestNetInventory inv; QVERIFY(inv.begin(path)); const auto page=inv.next(1); QVERIFY(page.ok && page.rows.size()==1); row=page.rows.first(); logIdentity=inv.logIdentity(); }
        if (kind!="insert") { LogDatabase local; QVERIFY(local.open(dir.filePath("test.sqlite"))); record.set("NAME","Local"); const auto inserted=local.insertQso(record,"fixture"); QVERIFY(inserted.id>0); localId=inserted.id; QVERIFY(local.adoptUuid(localId,row.uuid)); }
        std::atomic_bool stop{false}; std::thread sender([&] {
            QUdpSocket socket; contestqso::Encoder encoder("test-transfer",logIdentity,row,secure?256:512); const auto key=QByteArray::fromHex(QByteArray(64,'a')); qint64 seq=0;
            while (!stop.load()) { for (int i=0;i<encoder.count();++i) {
                auto frame=encoder.frame(i); frame.insert("to","receiver"); QString type=QStringLiteral("qso_chunk_v1");
                if (secure) { const auto sealed=contestsecure::seal(key,"FIELD","sender","receiver",type,frame); if (!sealed.ok) continue; frame=sealed.frame; type=QStringLiteral("qso_secure_v1"); }
                frame.insert("seq",++seq); frame.insert("session","app-test"); const auto packet=ContestNet::pack("FIELD","sender",type,frame); socket.writeDatagram(packet,QHostAddress::LocalHost,port);
            } QThread::msleep(80); }
        });
        QByteArray output; const bool launched=launch(dir,"netreceive"+(secure?QString():QStringLiteral("clear"))+kind+(accept?"accept":"cancel"),output,6500); stop.store(true); sender.join();
        QVERIFY2(launched,output.constData()); QVERIFY2(output.contains("PROBE netreceive ") && output.contains("\"fromNetwork\":true") && output.contains(secure?"\"secure\":true":"\"secure\":false") && output.contains("\"sender\":\"sender\"") && output.contains(logIdentity.toUtf8()) &&
            output.contains(secure?(accept?"chiave condivisa":"shared key"):(accept?"senza autenticazione":"without authentication")) &&
            output.contains(accept?"log corrente del mittente":"sender's current log") && output.contains(kind=="insert"?"\"canInsert\":true":"\"canApply\":true") && output.contains("PROBE netreceive choice true") && !output.contains("TypeError"),output.constData());
        const int expectedCount=kind=="insert"?(accept?1:0):(kind=="delete" && accept?0:1);
        QVERIFY2(output.contains("PROBE netreceive model "+QByteArray::number(expectedCount)),output.constData());
        LogDatabase local; QVERIFY(local.open(dir.filePath("test.sqlite")));
        if (kind=="insert") { QCOMPARE(local.qsoCount(),qint64(accept?1:0)); if (accept) QVERIFY(local.idForUuid(row.uuid)>0); }
        else { QVERIFY(local.meta(localId)); QCOMPARE(local.meta(localId)->deleted,accept && kind=="delete");
            if (kind=="edit") QCOMPARE(local.record(localId)->value("NAME"),accept?QString("Remote"):QString("Local")); }

    }
    void stationNetworkHandoffDialog_data()
    {
        QTest::addColumn<QString>("language"); QTest::addColumn<QByteArray>("warning");
        QTest::newRow("English") << QStringLiteral("en") << QByteArray("not authenticated");
        QTest::newRow("Italian") << QStringLiteral("it") << QByteArray("non sono autenticate");
    }
    void stationNetworkHandoffDialog()
    {
        QFETCH(QString,language); QFETCH(QByteArray,warning);
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QByteArray output;
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language",language); settings.setValue("net/id","receiver"); settings.sync(); }
        { using namespace decolog::core; LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          contesthandoff::Offer offer{"8f3b7450-8e62-4dbd-8671-001122334455","test-event","sender","receiver","K1AAA",14025000,"2026-11-24T12:00:00Z"};
          QVERIFY(contesthandoff::receiveOffer(db,"test-event","receiver","sender",contesthandoff::offerFrame(offer)).ok);
          offer.id="8f3b7450-8e62-4dbd-8671-001122334456"; offer.call="K2BBB"; offer.scheduledUtc=QDateTime::currentDateTimeUtc().addSecs(120).toString(Qt::ISODate);
          QVERIFY(contesthandoff::receiveOffer(db,"test-event","receiver","sender",contesthandoff::offerFrame(offer)).ok);
          QVERIFY(contesthandoff::setIncomingState(db,"test-event","receiver",offer.id,"accepted").ok); }
        QVERIFY2(launch(dir,"nethandoffprobe",output,3500,true),output.constData());
        QVERIFY2(output.contains("PROBE nethandoff") && output.contains("\"visible\":true") && output.contains("\"scope\":\"test-event\"") &&
                 output.contains("\"offers\":2") && output.contains("\"scheduled\":1") && output.contains("\"history\":2") &&
                 output.contains("\"historyVisible\":true") && output.contains("\"historyRows\":2") && output.contains("\"historyInvalid\":true") && output.contains("\"call\":\"K1ABC\"") && output.contains(warning) &&
                 output.contains("\"error\":\"\"") && output.contains("\"before\":\"pending\"") && output.contains("\"after\":\"accepted\"") &&
                 output.contains("\"stateError\":\"\"") && output.contains("\"stale\":true") && output.contains("\"staleEnabled\":false") &&
                 output.contains("\"staleRows\":0") && output.contains("[activity] SKED|warning|") && output.contains("K2BBB") && !output.contains("TypeError"),output.constData());
        { using namespace decolog::core; LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          const auto offers=contesthandoff::incomingOffers(db,"test-event","receiver"); QCOMPARE(offers.size(),2); QCOMPARE(offers.first().state,QString("accepted")); }
        QByteArray reopened; QVERIFY2(launch(dir,"nethandoffprobe",reopened,3500,true),reopened.constData());
        QVERIFY2(reopened.contains("[activity] SKED|warning|") && reopened.contains("K2BBB") && !reopened.contains("TypeError"),reopened.constData());
    }
    void stationNetworkExperimentalQsoDialog_data()
    {
        QTest::addColumn<QString>("language"); QTest::addColumn<QByteArray>("warning"); QTest::addColumn<bool>("secure");
        QTest::newRow("English clear") << QStringLiteral("en") << QByteArray("QSO data is not encrypted") << false;
        QTest::newRow("Italian clear") << QStringLiteral("it") << QByteArray("i dati QSO non sono cifrati") << false;
        QTest::newRow("English protected") << QStringLiteral("en") << QByteArray("Legacy QSO and other network messages remain unencrypted") << true;
        QTest::newRow("Italian protected") << QStringLiteral("it") << QByteArray("gli altri messaggi di rete rimangono non cifrati") << true;
    }
    void stationNetworkExperimentalQsoDialog()
    {
        QFETCH(QString,language); QFETCH(QByteArray,warning); QFETCH(bool,secure); QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language",language); settings.sync(); }
        QByteArray output; QVERIFY2(launch(dir,secure?"netwiresecureprobe":"netwireprobe",output,3500),output.constData());
        QVERIFY2(output.contains("PROBE netwire") && output.contains("\"visible\":true") && output.contains(warning) && output.contains(secure?"\"secure\":true":"\"secure\":false") && output.contains("\"expiryGuard\":true") && !output.contains(QByteArray(64,'a')) && !output.contains("TypeError"),output.constData());
    }
    void stationNetworkComparisonDialogShowsOfflineResult_data()
    {
        QTest::addColumn<QString>("language"); QTest::addColumn<QByteArray>("expectedTitle"); QTest::addColumn<QByteArray>("expectedField");
        QTest::newRow("English") << QStringLiteral("en") << QByteArray("Compare station logs") << QByteArray("NAME: current Local");
        QTest::newRow("Italian") << QStringLiteral("it") << QByteArray("Confronta i log di stazione") << QByteArray("NAME: attuale Local");
    }
    void stationNetworkComparisonDialogShowsOfflineResult()
    {
        using namespace decolog::core; QFETCH(QString,language); QFETCH(QByteArray,expectedTitle); QFETCH(QByteArray,expectedField); QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language",language); settings.sync(); }
        const auto localPath=dir.filePath("test.sqlite"),remotePath=dir.filePath("remote.sqlite"); LogDatabase local,remote; QVERIFY(local.open(localPath)); QVERIFY(remote.open(remotePath));
        const auto add=[](LogDatabase& db,const QString& name) { auto qso=db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"NAME",name}},"fixture"); return qso.id>0 && db.adoptUuid(qso.id,"shared"); };
        QVERIFY(add(local,"Local")); QVERIFY(add(remote,"Remote")); local.close(); remote.close();
        QByteArray output; QVERIFY2(launch(dir,"netcompareprobe:"+remotePath,output,4500),output.constData());
        QVERIFY2(output.contains("PROBE netcompare") && output.contains("\"visible\":true") && output.contains(expectedTitle) && output.contains("\"contentConflict\":1") && output.contains("\"rows\":1") && output.contains("\"firstFields\":1"),output.constData());
        QVERIFY2(output.contains(expectedField),output.constData());
        QVERIFY2(output.contains("PROBE netreview") && output.contains("\"ok\":true") && output.contains("\"fields\":") && !output.contains("TypeError"),output.constData());
    }
    void stationNetworkImportConfirmation_data()
    {
        QTest::addColumn<QString>("language"); QTest::addColumn<bool>("accept");
        QTest::newRow("reject English") << QStringLiteral("en") << false;
        QTest::newRow("accept Italian") << QStringLiteral("it") << true;
    }
    void stationNetworkImportConfirmation()
    {
        using namespace decolog::core; QFETCH(QString,language); QFETCH(bool,accept); QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language",language); settings.sync(); }
        const auto localPath=dir.filePath("test.sqlite"), remotePath=dir.filePath("remote.sqlite"); QString uuid;
        { LogDatabase remote; QVERIFY(remote.open(remotePath)); const auto q=remote.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"NAME","Remote"}},"fixture"); QVERIFY(q.id>0); uuid=remote.meta(q.id)->uuid; }
        QByteArray output; QVERIFY2(launch(dir,(accept?"netimportprobe:":"netimportcancelprobe:")+remotePath,output,4500),output.constData());
        QVERIFY2(output.contains("PROBE netimport true") && !output.contains("TypeError"),output.constData());
        LogDatabase local; QVERIFY(local.open(localPath)); QCOMPARE(local.qsoCount(),qint64(accept?1:0)); if (accept) QVERIFY(local.idForUuid(uuid)>0);
    }
    void stationNetworkReviewsLongFieldBeforeImport()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const auto localPath=dir.filePath("test.sqlite"),remotePath=dir.filePath("remote.sqlite");
        const auto longValue=QString(2047,'x')+QString::fromUtf8("😀")+QStringLiteral("x");
        { LogDatabase remote; QVERIFY(remote.open(remotePath)); const auto q=remote.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"COMMENT",longValue}},"fixture"); QVERIFY(q.id>0); }
        QByteArray output; QVERIFY2(launch(dir,"netlongprobe:"+remotePath,output,4500),output.constData());
        QVERIFY2(output.contains("PROBE netlong true") && output.contains("PROBE netimport true") && !output.contains("TypeError"),output.constData());
        LogDatabase local; QVERIFY(local.open(localPath)); const auto ids=local.latestIds("K1AAA",10); QCOMPARE(ids.size(),1); QCOMPARE(local.record(ids.first())->value("COMMENT"),longValue);
    }
    void stationNetworkApplyConfirmation_data()
    {
        QTest::addColumn<bool>("accept"); QTest::addColumn<bool>("deletion");
        QTest::newRow("reject edit") << false << false; QTest::newRow("accept edit") << true << false;
        QTest::newRow("reject deletion") << false << true; QTest::newRow("accept deletion") << true << true;
    }
    void stationNetworkApplyConfirmation()
    {
        using namespace decolog::core; QFETCH(bool,accept); QFETCH(bool,deletion); QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const auto localPath=dir.filePath("test.sqlite"), remotePath=dir.filePath("remote.sqlite"); qint64 localId=0;
        auto add=[](LogDatabase& db,const QString& name) { const auto q=db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"NAME",name}},"fixture"); return q.id>0 && db.adoptUuid(q.id,"shared")?q.id:qint64(0); };
        { LogDatabase local,remote; QVERIFY(local.open(localPath)); QVERIFY(remote.open(remotePath)); localId=add(local,"Local"); const auto remoteId=add(remote,"Remote"); QVERIFY(localId>0 && remoteId>0); if (deletion) QVERIFY(remote.softDeleteQso(remoteId)); }
        QByteArray output; QVERIFY2(launch(dir,(accept?"netapplyprobe:":"netapplycancelprobe:")+remotePath,output,4500),output.constData());
        QVERIFY2(output.contains("PROBE netapply true") && !output.contains("TypeError"),output.constData());
        LogDatabase local; QVERIFY(local.open(localPath)); QVERIFY(local.meta(localId)); QCOMPARE(local.meta(localId)->deleted,accept && deletion);
        if (!deletion) QCOMPARE(local.record(localId)->value("NAME"),accept?QString("Remote"):QString("Local"));
    }
    void legacySerialReviewInItalian()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("ui/language","it"); s.setValue("net/id","client-a"); s.setValue("net/enabled",false); s.sync(); }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QVERIFY(db.beginContestSerialRequest("event","client-a","req","authority",10).ok); QVERIFY(db.acceptContestSerialGrant("event","client-a","req","authority",10).ok); }
        QByteArray output; QVERIFY2(launch(dir,"seriallegacyreviewprobe",output,4000),output.constData());
        const QByteArray marker="PROBE serial review "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
        const auto result=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
        const auto before=result.value("before").toObject(); QVERIFY(before.value("visible").toBool()); QVERIFY(before.value("shown").toBool());
        QVERIFY(!before.value("available").toBool());
        QVERIFY(before.value("enabled").toBool()); QCOMPARE(before.value("button").toString(),QString::fromUtf8("Associa a questo contest"));
        QVERIFY(before.value("text").toString().contains(QString::fromUtf8("Ambito: event")));
        QVERIFY(result.value("available").toBool());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QVERIFY(!db.contestSerialActivationSession("event","client-a","req").isEmpty());
    }
    void contestSerialEntryUsesSelectedGrant_data()
    {
        QTest::addColumn<QString>("probe");
        QTest::newRow("contest desk") << QStringLiteral("contestserialpanelprobe");
        QTest::newRow("contest window") << QStringLiteral("contestserialwindowprobe");
    }
    void contestSerialEntryUsesSelectedGrant()
    {
        using namespace decolog::core; QFETCH(QString,probe); QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("net/id","client-a"); s.setValue("net/enabled",false); s.sync(); }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QVERIFY(db.beginContestSerialRequest("event","client-a","req","authority",10).ok); QVERIFY(db.acceptContestSerialGrant("event","client-a","req","authority",10).ok); }
        QByteArray output; QVERIFY2(launch(dir,probe,output,4000),output.constData());
        QVERIFY2(output.contains("\"macro\":\"10\"") && output.contains("\"staleRejected\":true") && output.contains("\"error\":\"\""),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto grant=db.contestSerialRequest("event","client-a","req"); QCOMPARE(grant.state,QString("consumed"));
        QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT id,uuid FROM qso WHERE call='K1CONTEST'")); QVERIFY(q.next()); const auto record=db.record(q.value(0).toLongLong()); QVERIFY(record); QCOMPARE(record->value("STX"),QString("10")); QCOMPARE(q.value(1).toString(),grant.useId);
    }
    void sharedSerialWarningAppearsInManualQso_data()
    {
        QTest::addColumn<QString>("language"); QTest::addColumn<QString>("expected");
        QTest::newRow("english") << QString("en") << QString("a local number may be used");
        QTest::newRow("italian") << QString("it") << QString::fromUtf8("può essere usato un numero locale");
    }
    void sharedSerialWarningAppearsInManualQso()
    {
        QFETCH(QString,language); QFETCH(QString,expected);
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("ui/language",language); s.setValue("net/enabled",false); s.sync(); }
        QByteArray output; QVERIFY2(launch(dir,"sharedserialwarningprobe",output,4000),output.constData());
        const auto marker=output.indexOf("PROBE shared warning "); QVERIFY2(marker>=0,output.constData());
        const auto json=QJsonDocument::fromJson(output.mid(marker+21).split('\n').first()).object();
        QVERIFY(!json.value("before").toObject().value("visible").toBool());
        const auto after=json.value("after").toObject(); QVERIFY(after.value("visible").toBool());
        QVERIFY(after.value("text").toString().contains(expected));
        QVERIFY(after.value("width").toDouble()>0); QVERIFY(after.value("height").toDouble()>=after.value("implicitHeight").toDouble());
        QVERIFY(json.value("error").toString().isEmpty());
    }
    void sharedSerialWarningAppearsInActivation_data()
    {
        QTest::addColumn<QString>("language"); QTest::addColumn<QString>("expected");
        QTest::newRow("english") << QString("en") << QString("a local number may be used");
        QTest::newRow("italian") << QString("it") << QString::fromUtf8("può essere usato un numero locale");
    }
    void sharedSerialWarningAppearsInActivation()
    {
        QFETCH(QString,language); QFETCH(QString,expected); QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("ui/language",language); s.setValue("net/enabled",false); s.sync(); }
        QByteArray output; QVERIFY2(launch(dir,"activationserialwarningprobe",output,4000),output.constData());
        const QByteArray marker="PROBE activation serial warning "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
        const auto json=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
        QVERIFY(!json.value("before").toBool()); QVERIFY(json.value("visible").toBool());
        QVERIFY(json.value("text").toString().contains(expected)); QVERIFY(json.value("width").toDouble()>0);
        QVERIFY(json.value("height").toDouble()>=json.value("implicitHeight").toDouble());
    }
    void qsoDetailShowsBandGrantContext()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); qint64 boundId=0,legacyId=0;
        { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("ui/language","it"); s.sync(); }
        {
            LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection());
            const QString state=QStringLiteral("{\"active\":true,\"kind\":\"contest\",\"contestId\":\"CQ-WPX-CW\",\"serialEnabled\":true}");
            q.prepare("INSERT INTO activation_run(uuid,started_at,initial_json,last_json) VALUES('session','2026',?,?)"); q.addBindValue(state); q.addBindValue(state); QVERIFY(q.exec());
            AdifRecord row{{"CALL","K1OLD"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
            legacyId=db.insertQso(row,"fixture",{},true,0,false).id; QVERIFY(legacyId>0);
            const auto scope=LogDatabase::contestSerialBandScope("event","20m"); QVERIFY(db.beginContestSerialRequest(scope,"node","req","authority",1,"session","CQ-WPX-CW","event").ok);
            QVERIFY(db.acceptContestSerialGrant(scope,"node","req","authority",1).ok); row.set("CALL","K1NEW"); row.set("APP_DECOLOG_ACTIVATION_UUID","session");
            boundId=db.insertQsoWithContestSerial(row,"fixture",scope,"node","req","authority",{},true,0,false,0,0,{},"event").id; QVERIFY(boundId>0);
        }
        QByteArray output; QVERIFY2(launch(dir,QString("bandgrantnoticeprobe:%1:%2").arg(boundId).arg(legacyId),output,4000),output.constData());
        const QByteArray marker="PROBE band grant notice "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
        const auto result=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
        const auto bound=result.value("bound").toObject(), legacy=result.value("legacy").toObject();
        QVERIFY(bound.value("visible").toBool()); QVERIFY(!legacy.value("visible").toBool());
        QVERIFY(bound.value("width").toDouble()>0); QVERIFY(bound.value("height").toDouble()>0);
        QVERIFY(bound.value("noticeY").toDouble()>=0); QVERIFY(bound.value("noticeY").toDouble()+bound.value("height").toDouble()<=bound.value("footerY").toDouble());
        QVERIFY(bound.value("footerY").toDouble()+bound.value("footerHeight").toDouble()<=bound.value("viewport").toDouble());
        const QString label=bound.value("text").toString(); QVERIFY(label.contains("Progressivo contest")); QVERIFY(label.contains("20m")); QVERIFY(label.contains("event")); QVERIFY(label.contains("authority"));
    }
    void qsoDetailRepairsMissingBandGrant_data()
    {
        QTest::addColumn<bool>("conflictingFrequency");
        QTest::newRow("valid") << false; QTest::newRow("inconsistent-frequency") << true;
    }
    void qsoDetailRepairsMissingBandGrant()
    {
        QFETCH(bool,conflictingFrequency);
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); qint64 id=0;
        { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("ui/language","it"); s.sync(); }
        {
            LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection());
            const QString state=QStringLiteral("{\"active\":true,\"kind\":\"contest\",\"contestId\":\"CQ-WPX-CW\",\"serialEnabled\":true}");
            q.prepare("INSERT INTO activation_run(uuid,started_at,initial_json,last_json) VALUES('session','2026',?,?)"); q.addBindValue(state); q.addBindValue(state); QVERIFY(q.exec());
            const auto scope=LogDatabase::contestSerialBandScope("event","20m"); QVERIFY(db.beginContestSerialRequest(scope,"node","req","authority",1,"session","CQ-WPX-CW","event").ok);
            QVERIFY(db.acceptContestSerialGrant(scope,"node","req","authority",7).ok);
            AdifRecord row{{"CALL","K1NEW"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"APP_DECOLOG_ACTIVATION_UUID","session"}};
            id=db.insertQsoWithContestSerial(row,"fixture",scope,"node","req","authority",{},true,0,false,0,0,{},"event").id; QVERIFY(id>0);
            QVERIFY(q.exec("DELETE FROM contest_serial_activation"));
            if (conflictingFrequency) { q.prepare("UPDATE qso SET freq=7.1 WHERE id=?"); q.addBindValue(id); QVERIFY(q.exec()); }
        }
        QByteArray output; QVERIFY2(launch(dir,QString("bandserialrepairprobe:%1").arg(id),output,4000),output.constData());
        const QByteArray marker="PROBE band serial repair "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
        const auto result=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
        QVERIFY(result.value("visible").toBool()); QVERIFY(result.value("opened").toBool());
        QCOMPARE(result.value("serial").toInt(),7); QCOMPARE(result.value("band").toString(),QString("20m")); QCOMPARE(result.value("event").toString(),QString("event"));
        QVERIFY(!result.value("rejected").toString().isEmpty());
        if (conflictingFrequency) {
            QVERIFY2(result.value("error").toString().contains(QString::fromUtf8("frequenza")),output.constData());
            QVERIFY(result.value("errorHeight").toDouble()>=result.value("errorImplicitHeight").toDouble());
            QVERIFY(result.value("errorX").toDouble()+result.value("errorWidth").toDouble()<=result.value("viewportWidth").toDouble());
            QVERIFY(result.value("errorY").toDouble()+result.value("errorHeight").toDouble()<=result.value("footerY").toDouble());
        }
        else { QVERIFY2(result.value("error").toString().isEmpty(),output.constData()); QCOMPARE(result.value("grant").toObject().value("serial").toInt(),7); }
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection());
        QVERIFY(q.exec("SELECT count(*) FROM contest_serial_repair")); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),conflictingFrequency?0:1);
    }
    void bandSerialManualQsoRejectsWrongBand()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("net/id","band-client"); s.setValue("net/enabled",false); s.sync(); }
        QByteArray output; QVERIFY2(launch(dir,"bandserialqsoprobe",output,7500),output.constData());
        const QByteArray marker="PROBE band serial qso "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
        const auto json=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
        QVERIFY2(!json.value("wrong").toString().isEmpty(),output.constData()); QVERIFY2(json.value("right").toString().isEmpty(),output.constData());
        QCOMPARE(json.value("event").toString(),QString("event")); QCOMPARE(json.value("serial").toInt(),1);
        for (const auto& key : {"windowGuard","panelGuard"}) {
            const auto guard=json.value(QLatin1String(key)).toObject(); QVERIFY(!guard.value("wrong").toBool()); QVERIFY(guard.value("correct").toBool());
            QVERIFY(guard.value("grantText").toString().contains("20m")); QVERIFY(guard.value("grantText").toString().contains("event"));
            QVERIFY(guard.value("rigMatch").toBool()); QVERIFY(!guard.value("rigMismatch").toBool()); QVERIFY(!guard.value("rigUnknown").toBool()); QVERIFY(guard.value("offline").toBool());
            QVERIFY(!guard.value("secondFocus").toBool());
        }
        QVERIFY(json.value("panelGuard").toObject().value("esmMessage").toString().contains("selected serial grant changed"));
        QVERIFY(json.value("panelGuard").toObject().value("spMessage").toString().contains("selected serial grant changed"));
        QVERIFY(json.value("panelGuard").toObject().value("spCallMessage").toString().contains("selected serial grant changed"));
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection());
        QVERIFY(q.exec("SELECT call FROM qso WHERE call IN ('K1WRONG','K1RIGHT')")); QVERIFY(q.next()); QCOMPARE(q.value(0).toString(),QString("K1RIGHT")); QVERIFY(!q.next());
        QVERIFY(q.exec("SELECT COUNT(*) FROM qso WHERE call='K1ESM'")); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),0);
    }
    void bandEventReviewIsVisible()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("net/id","band-client"); s.setValue("net/enabled",false); s.setValue("ui/language","it"); s.sync(); }
        QByteArray output; QVERIFY2(launch(dir,"bandserialreviewprobe",output,7500),output.constData());
        const QByteArray marker="PROBE band event review "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
        const auto review=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
        QVERIFY(review.value("visible").toBool()); QCOMPARE(review.value("event").toString(),QString("event")); QCOMPARE(review.value("rows").toInt(),1);
        QCOMPARE(review.value("nextOffset").toInt(),50);
        QVERIFY2(review.value("notice").toString().contains("non riutilizzare"),output.constData());
        const QByteArray buttonMarker="PROBE granted retire button "; const auto buttonPos=output.indexOf(buttonMarker); QVERIFY2(buttonPos>=0,output.constData());
        const auto button=QJsonDocument::fromJson(output.mid(buttonPos+buttonMarker.size()).split('\n').first()).object();
        QVERIFY(button.value("row").toBool()); QVERIFY(button.value("visible").toBool());
    }
    void bandPendingRequestCanBeRetiredFromReview()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("net/id","band-client"); s.setValue("net/enabled",false); s.setValue("ui/language","it"); s.sync(); }
        QByteArray output; QVERIFY2(launch(dir,"bandserialretireprobe",output,7500),output.constData());
        const QByteArray marker="PROBE band retirement "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
        const auto result=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
        QVERIFY(result.value("confirmationVisible").toBool()); QCOMPARE(result.value("remaining").toInt(),0);
        QCOMPARE(result.value("retired").toInt(),1);
        QVERIFY2(result.value("result").toString().contains("ritirata"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection());
        QVERIFY(q.exec("SELECT count(*) FROM contest_serial_retired")); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),1);
    }
    void bandGrantedSerialCanBeRetiredFromReview()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("net/id","band-client"); s.setValue("net/enabled",false); s.setValue("ui/language","it"); s.sync(); }
        QByteArray output; QVERIFY2(launch(dir,"bandserialgrantretireprobe",output,7500),output.constData());
        const QByteArray marker="PROBE band retirement "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
        const auto result=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
        QVERIFY(result.value("confirmationVisible").toBool()); QCOMPARE(result.value("retired").toInt(),1); QCOMPARE(result.value("retiredSerial").toInt(),1);
        QVERIFY2(result.value("warning").toString().contains("trasmesso in aria"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection());
        QVERIFY(q.exec("SELECT retired_serial,original_state FROM contest_serial_retired")); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),1); QCOMPARE(q.value(1).toString(),QString("granted"));
    }
    void bandGrantIsShownInNewQsoPanel()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("net/id","band-client"); s.setValue("net/enabled",false); s.sync(); }
        QByteArray output; QVERIFY2(launch(dir,"bandserialnewqsoprobe",output,7500),output.constData());
        const QByteArray marker="PROBE band new qso "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
        const auto grant=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
        QVERIFY(grant.value("visible").toBool()); QCOMPARE(grant.value("selectedBand").toString(),QString("20m"));
        QVERIFY(grant.value("text").toString().contains("20m")); QVERIFY(grant.value("text").toString().contains("event"));
    }
    void bandSerialDialogScrollsAndTranslates()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("ui/language","it"); s.setValue("net/enabled",false); s.sync(); }
        QByteArray output; QVERIFY2(launch(dir,"bandserialdialogprobe",output,4000),output.constData());
        const QByteArray marker="PROBE band serial dialog "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
        const auto json=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
        QVERIFY(!json.value("global").toObject().value("label").toBool()); QVERIFY(json.value("bandVisible").toBool());
        QVERIFY(json.value("viewport").toDouble()>0); QVERIFY(json.value("content").toDouble()>json.value("viewport").toDouble());
        QVERIFY(json.value("scrollY").toDouble()>0);
        QVERIFY(json.value("contentWidth").toDouble()>0); QVERIFY(json.value("italian").toString().contains(QString::fromUtf8("Progressivi CQ WPX")));
    }
    void experimentalSerialGrantIsBoundByManualQso()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("net/id","client-a"); s.setValue("net/enabled",false); s.sync(); }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QVERIFY(db.beginContestSerialRequest("event","client-a","req","authority",10).ok); QVERIFY(db.acceptContestSerialGrant("event","client-a","req","authority",10).ok); }
        QByteArray output; QVERIFY2(launch(dir,"serialqsoprobe",output,3500),output.constData());
        QVERIFY2(output.contains("PROBE serialQso setup= config= result="),output.constData());
        QVERIFY2(output.contains("shown=10 available=true checkedAfter=false"),output.constData());
        QVERIFY2(output.contains("missing=No matching experimental serial grant is available") && output.contains("legacy="),output.constData());
        QVERIFY2(output.contains("stale=The selected serial grant changed"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto grant=db.contestSerialRequest("event","client-a","req");
        QCOMPARE(grant.state,QString("consumed")); QVERIFY(!grant.useId.isEmpty()); QSqlQuery q(db.connection());
        q.prepare("SELECT id,uuid FROM qso WHERE call='K1PROBE'"); QVERIFY(q.exec()); QVERIFY(q.next()); const auto stored=db.record(q.value(0).toLongLong()); QVERIFY(stored); QCOMPARE(stored->value("STX"),QString("10")); QCOMPARE(q.value(1).toString(),grant.useId);
        QVERIFY(q.exec("SELECT COUNT(*) FROM qso WHERE call='K1NOGRANT'")); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),0);
        QVERIFY(q.exec("SELECT id FROM qso WHERE call='K1LEGACY'")); QVERIFY(q.next()); const auto legacy=db.record(q.value(0).toLongLong()); QVERIFY(legacy); QCOMPARE(legacy->value("STX"),QString("11"));
    }
    void qslCostEditorRejectsReplacedCloneAtSamePath()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("test.sqlite"), clone=dir.filePath("clone.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); QSqlQuery q(db.connection()); QVERIFY(q.exec("PRAGMA journal_mode=DELETE")); q.finish();
          const auto qso=db.insertQso({{"CALL","K1PAA"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"},{"CQZ","5"},{"QSL_VIA","M0ABC"}},"fixture"); QVERIFY(qso.id>0);
          QslState card; card.service="card"; card.via="B"; QVERIFY(db.setCardState(qso.id,card)); QString error; QVERIFY(qslplanner::saveRouteCost(db,"M0ABC","B",{"9.99","EUR","estimate","",""},&error));
          q.prepare("VACUUM INTO ?"); q.addBindValue(clone); QVERIFY(q.exec()); }
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software"); env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","14000");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show","qslcostfileprobe","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE cost file ready") && timer.elapsed()<9000) { app.waitForReadyRead(200); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE cost file ready"),output.constData());
        if (!QFile::rename(path,path+".original")) { app.kill(); app.waitForFinished(); QSKIP("Platform does not allow replacing an open SQLite file"); }
        QVERIFY(QFile::rename(clone,path)); timer.restart();
        while (!output.contains("PROBE cost file clear") && timer.elapsed()<7000) { app.waitForReadyRead(200); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE cost file save true") && output.contains("PROBE cost file clear true") && (output.contains("The reviewed log or plan changed") || output.contains("Il log o il piano verificato")),output.constData());
        app.kill(); app.waitForFinished();
        LogDatabase db; QVERIFY(db.open(path)); const auto cost=qslplanner::routeCost(db,"M0ABC","B"); QVERIFY(cost); QCOMPARE(cost->amount,QString("9.99"));
    }
    void qslPlannerRejectsReplacedCloneAtSamePath()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("test.sqlite"), clone=dir.filePath("clone.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); QSqlQuery q(db.connection()); QVERIFY(q.exec("PRAGMA journal_mode=DELETE")); q.finish();
          QVERIFY(db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"},{"CQZ","5"}},"fixture").id>0);
          q.prepare("VACUUM INTO ?"); q.addBindValue(clone); QVERIFY(q.exec()); }
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","14000");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{QStringLiteral("--software-renderer"),QStringLiteral("--settings"),dir.filePath("settings"),
            QStringLiteral("--db"),path,QStringLiteral("--port"),QStringLiteral("0"),QStringLiteral("--show"),QStringLiteral("qslexternalprobe"),QStringLiteral("--grab"),dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE qslExternal ready") && timer.elapsed()<9000) { app.waitForReadyRead(200); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE qslExternal ready"),output.constData());
        if (!QFile::rename(path,path+".original")) { app.kill(); app.waitForFinished(); QSKIP("Platform does not allow replacing an open SQLite file"); }
        QVERIFY(QFile::rename(clone,path));
        timer.restart(); while (!output.contains("PROBE qslExternal error") && timer.elapsed()<7000) { app.waitForReadyRead(200); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE qslExternal stale") && output.contains("Plan is no longer current") && output.contains("Log file changed; reopen it before planning"),output.constData());
        app.kill(); app.waitForFinished();
    }
    void qslPlannerDetectsExternalLogChanges()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          QVERIFY(db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"},{"CQZ","5"}},"fixture").id>0); }
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","14000");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{QStringLiteral("--software-renderer"),QStringLiteral("--settings"),dir.filePath("settings"),
            QStringLiteral("--db"),dir.filePath("test.sqlite"),QStringLiteral("--port"),QStringLiteral("0"),QStringLiteral("--show"),QStringLiteral("qslexternalprobe"),QStringLiteral("--grab"),dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE qslExternal ready") && timer.elapsed()<9000) { app.waitForReadyRead(200); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE qslExternal ready"),output.constData());
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET call='K1CHANGED' WHERE call='K1AAA'")); }
        timer.restart(); while (!output.contains("PROBE qslExternal refreshed") && timer.elapsed()<7000) { app.waitForReadyRead(200); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE qslExternal guard") && output.contains("Plan is no longer current") && output.contains("PROBE qslExternal stale") && output.contains("PROBE qslExternal refreshed") && output.contains("K1CHANGED"),output.constData());
        app.kill(); app.waitForFinished();
    }
    void qslAttachmentReportsInconsistentArchive()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QByteArray image("qsl-image"); const QString path=dir.filePath("card.png");
        const QString exported=dir.filePath("exported.png");
        QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write(image),qint64(image.size())); file.close();
        QFile destination(exported); QVERIFY(destination.open(QIODevice::WriteOnly)); QCOMPARE(destination.write("original"),qint64(8)); destination.close();
        {
            LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
            for (const char* call : {"K1AAA","K1BBB"})
                QVERIFY(db.insertQso(AdifRecord{{"CALL",call},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture",{},true,0,false).id>0);
            QVERIFY(db.addQslAttachment(image,"card.png","image/png",{1})>0);
            QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qsl_attachment SET data=X'00'"));
        }
        for (const char* language : {"en","it"}) {
            { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language",language); settings.sync(); }
            QByteArray batch; QVERIFY2(launch(dir,"qslattachmentbatchprobe:"+path,batch,4000),batch.constData());
            QVERIFY2(batch.contains(QByteArray(language)=="it" ? "PROBE qslBatch error=Un QSO selezionato non è disponibile" : "PROBE qslBatch error=A selected QSO is unavailable"),batch.constData());
            QByteArray saved; QVERIFY2(launch(dir,"qslexportprobe:"+exported,saved,4000),saved.constData());
            QVERIFY2(saved.contains(QByteArray(language)=="it" ? "PROBE qslExport error=La cartolina archiviata è danneggiata" : "PROBE qslExport error=The archived attachment is damaged"),saved.constData());
            QVERIFY(destination.open(QIODevice::ReadOnly)); QCOMPARE(destination.readAll(),QByteArray("original")); destination.close();
            QByteArray output; QVERIFY2(launch(dir,"qslattachmentprobe:"+path,output,4000),output.constData());
            QVERIFY2(output.contains(QByteArray(language)=="it" ? "PROBE qslAttachment error=La cartolina già archiviata non corrisponde" : "PROBE qslAttachment error=The existing attachment does not match"),output.constData());
        }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qslAttachments(2).size(),0);
          QSqlQuery q(db.connection()); q.prepare("UPDATE qsl_attachment SET data=?"); q.addBindValue(image); QVERIFY(q.exec()); }
        QByteArray output; QVERIFY2(launch(dir,"qslattachmentprobe:"+path,output,4000),output.constData());
        QVERIFY2(output.contains("PROBE qslAttachment error=\n"),output.constData());
        QByteArray saved; QVERIFY2(launch(dir,"qslexportprobe:"+exported,saved,4000),saved.constData());
        QVERIFY2(saved.contains("PROBE qslExport error=\n"),saved.constData());
        QVERIFY(destination.open(QIODevice::ReadOnly)); QCOMPARE(destination.readAll(),image); destination.close();
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qslAttachments(2).size(),1);
    }
    void qslExportProtectsLogAndSidecars()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("test.sqlite"); const QByteArray image("qsl-image");
        { LogDatabase db; QVERIFY(db.open(path));
          const auto id=db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id; QVERIFY(id>0);
          QVERIFY(db.addQslAttachment(image,"card.png","image/png",{id})>0); }
        const QString alias=dir.filePath("log-alias.sqlite");
#ifdef Q_OS_UNIX
        QVERIFY(::link(QFile::encodeName(path).constData(),QFile::encodeName(alias).constData())==0);
#endif
        QStringList protectedPaths{path,path+"-wal",path+"-shm",path+"-journal"};
#ifdef Q_OS_UNIX
        protectedPaths << alias;
#endif
        for (const QString& target : protectedPaths) {
            QByteArray output; QVERIFY2(launch(dir,"qslexportprobe:"+target,output,4000),output.constData());
            QVERIFY2(output.contains("PROBE qslExport error=Choose a file other than the log database") || output.contains("PROBE qslExport error=Scegli un file diverso dal database"),output.constData());
        }
        { LogDatabase db; QVERIFY(db.open(path)); QCOMPARE(db.qsoCount(),qint64(1)); QCOMPARE(db.qslAttachmentData(1),image); }
        const QString safe=dir.filePath("export.png"); QByteArray output;
        QVERIFY2(launch(dir,"qslexportprobe:"+safe,output,4000),output.constData());
        QVERIFY2(output.contains("PROBE qslExport error=\n"),output.constData()); QFile file(safe); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(),image);
    }
    void marathonUnknownModeRequiresClassification()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); qint64 profile=0;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile p; p.name="Marathon"; p.stationCallsign="K1XYZ"; profile=db.saveStationProfile(p); QVERIFY(profile>0);
          for (const auto& item : {qMakePair("K1AAA","MYSTERY"),qMakePair("K2BBB","FT8")})
            QVERIFY(db.insertQso(AdifRecord{{"CALL",item.first},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE",item.second},{"DXCC","291"},{"CQZ",item.first==QString("K1AAA")?"5":"3"}},"fixture",{},true,profile,false).id>0); }
        QByteArray output; QVERIFY2(launch(dir,"marathonmodeprobe:"+QString::number(profile),output,4500),output.constData());
        QVERIFY2(output.contains("digital=1 excluded=QSO 1: unrecognised mode classification") && output.contains("mixed=2 warnings=QSO 1: unrecognised mode MYSTERY") && !output.contains("TypeError"),output.constData());
    }
    void marathonPriorReviewRestoresWithFrequencyRecheck()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); qint64 profile=0;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile p; p.name="Marathon"; p.stationCallsign="K1XYZ"; profile=db.saveStationProfile(p); QVERIFY(profile>0);
          for (const auto& item : {qMakePair("K1AAA","5"),qMakePair("K2BBB","3"),qMakePair("K3CCC","5")})
            QVERIFY(db.insertQso(AdifRecord{{"CALL",item.first},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"FREQ","7.074"},{"MODE","CW"},{"DXCC","291"},{"CQZ",item.second}},"fixture",{},true,profile,false).id>0); }
        const QString path=dir.filePath("review.json"); QByteArray output;
        QVERIFY2(launch(dir,"marathonroundtripprobe:"+path+":"+QString::number(profile),output,4500),output.constData());
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); auto base=cqmarathon::select(cqmarathon::loadEntries(db),{2026,"mixed",1,profile}).toJson().object();
          for (const QString& key : {QStringLiteral("selected"),QStringLiteral("zoneCandidates"),QStringLiteral("entityAlternatives"),QStringLiteral("zoneAlternatives")}) {
              QJsonArray rows; for (const auto& value : base.value(key).toArray()) { auto row=value.toObject(); row.remove("frequencyMhz"); row.remove("invalidFrequency"); rows.append(row); } base.insert(key,rows); }
          QJsonArray warnings; for (const auto& w : base.value("warnings").toArray()) if (!w.toString().contains(": recorded frequency ")) warnings.append(w); base.insert("warnings",warnings);
          const auto identity=db.identity().toUtf8(); const auto raw=QByteArray::number(identity.size())+':'+identity+QJsonDocument(base).toJson(QJsonDocument::Compact);
          QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); auto review=QJsonDocument::fromJson(file.readAll()).object(); file.close();
          review.insert("previewSnapshot",QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex()));
          QVERIFY(file.open(QIODevice::WriteOnly|QIODevice::Truncate)); QVERIFY(file.write(QJsonDocument(review).toJson())>0); }
        QVERIFY2(launch(dir,"marathonimportprobe:"+path+":"+QString::number(profile),output,4500),output.constData());
        QVERIFY2(output.contains("error= before=1,1 after=2,3 notice=Restored an older review; recheck current location, propagation and frequency evidence"),output.constData());
    }
    void marathonReviewShowsFrequencyBandConflict()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); qint64 profile=0;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile p; p.name="Marathon"; p.stationCallsign="K1XYZ"; profile=db.saveStationProfile(p); QVERIFY(profile>0);
          QVERIFY(db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"FREQ","7.074"},{"MODE","CW"},{"DXCC","291"},{"CQZ","5"}},"fixture",{},true,profile,false).id>0); }
        QByteArray output; QVERIFY2(launch(dir,"marathonreviewprobe:"+QString::number(profile),output,4500),output.constData());
        QVERIFY2(output.contains("recorded frequency 7.074 MHz outside recorded band 20m") && output.contains("entity=QSO 1") && output.contains("7.074 MHz") && !output.contains("TypeError"),output.constData());
    }
    void marathonOldReviewRestoresOnlyIfPropagationStillEligible()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); qint64 profile=0;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile p; p.name="Marathon"; p.stationCallsign="K1XYZ"; profile=db.saveStationProfile(p); QVERIFY(profile>0);
          for (const auto& item : {qMakePair("K1AAA","5"), qMakePair("K2BBB","3"), qMakePair("K3CCC","5")})
            QVERIFY(db.insertQso(AdifRecord{{"CALL",item.first},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"},{"CQZ",item.second},{"PROP_MODE","EME"}},"fixture",{},true,profile,false).id>0); }
        const QString path=dir.filePath("review.json"); QByteArray output;
        QVERIFY2(launch(dir,"marathonroundtripprobe:"+path+":"+QString::number(profile),output,4500),output.constData());
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); auto base=cqmarathon::select(cqmarathon::loadEntries(db),{2026,"mixed",1,profile}).toJson().object();
          for (const QString& key : {QStringLiteral("selected"),QStringLiteral("zoneCandidates"),QStringLiteral("entityAlternatives"),QStringLiteral("zoneAlternatives")}) {
              QJsonArray rows; for (const auto& value : base.value(key).toArray()) { auto row=value.toObject(); row.remove("propMode"); row.remove("satName"); rows.append(row); } base.insert(key,rows); }
          const auto identity=db.identity().toUtf8(); const auto raw=QByteArray::number(identity.size())+':'+identity+QJsonDocument(base).toJson(QJsonDocument::Compact);
          QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); auto review=QJsonDocument::fromJson(file.readAll()).object(); file.close();
          review.insert("previewSnapshot",QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex()));
          QVERIFY(file.open(QIODevice::WriteOnly|QIODevice::Truncate)); QVERIFY(file.write(QJsonDocument(review).toJson())>0); }
        QVERIFY2(launch(dir,"marathonimportprobe:"+path+":"+QString::number(profile),output,4500),output.constData());
        QVERIFY2(output.contains("error= before=1,1 after=2,3"),output.constData());
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery update(db.connection()); QVERIFY(update.exec("UPDATE qso SET prop_mode='RPT' WHERE call='K3CCC'")); }
        QVERIFY2(launch(dir,"marathonimportprobe:"+path+":"+QString::number(profile),output,4500),output.constData());
        QVERIFY2(output.contains("error=Review file does not match the current log and preview before=1,1 after=1,1"),output.constData());
    }
    void marathonReviewShowsRecordedRelayExclusion()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); qint64 profile=0;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile p; p.name="Marathon"; p.stationCallsign="K1XYZ"; profile=db.saveStationProfile(p); QVERIFY(profile>0);
          QVERIFY(db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","FM"},{"DXCC","291"},{"CQZ","5"},{"PROP_MODE","RPT"}},"fixture",{},true,profile,false).id>0);
          QVERIFY(db.insertQso(AdifRecord{{"CALL","K2BBB"},{"QSO_DATE","20260101"},{"TIME_ON","1201"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"},{"CQZ","3"}},"fixture",{},true,profile,false).id>0); }
        QByteArray output; QVERIFY2(launch(dir,"marathonreviewprobe:"+QString::number(profile),output,4500),output.constData());
        QVERIFY2(output.contains("zone=QSO 2 · K2BBB · CQ zone 3") && output.contains("recorded propagation RPT") && !output.contains("TypeError"),output.constData());
    }
    void marathon2026LocksOneEntityAndKeepsZones()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); qint64 profile=0;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile p; p.name="Marathon"; p.stationCallsign="K1XYZ"; profile=db.saveStationProfile(p); QVERIFY(profile>0);
          for (const auto& item : {qMakePair("K1AAA","5"),qMakePair("K2BBB","3")})
            QVERIFY(db.insertQso(AdifRecord{{"CALL",item.first},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"},{"CQZ",item.second}},"fixture",{},true,profile,false).id>0); }
        QByteArray output; QVERIFY2(launch(dir,"marathonlimitprobe:"+QString::number(profile),output,4500),output.constData());
        QVERIFY2(output.contains("before=2,true after=1,false entities=1 zones=2") && !output.contains("TypeError"),output.constData());
    }
    void marathonSingleBandPreviewAndJson()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); qint64 profile=0;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile p; p.name="Marathon"; p.stationCallsign="K1XYZ"; profile=db.saveStationProfile(p); QVERIFY(profile>0);
          for (const auto& item : {qMakePair("K1AAA","20m"),qMakePair("DL1AAA","40m")})
            QVERIFY(db.insertQso(AdifRecord{{"CALL",item.first},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND",item.second},{"MODE","CW"},{"DXCC","291"},{"CQZ","5"}},"fixture",{},true,profile,false).id>0); }
        const QString path=dir.filePath("review.json"); QByteArray output;
        QVERIFY2(launch(dir,"marathonbandprobe:"+path+":"+QString::number(profile),output,4500),output.constData());
        QVERIFY2(output.contains("band=20m count=1 zones=1 saved= loaded=") && output.contains("band mismatch") && !output.contains("TypeError"),output.constData());
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); const auto json=QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(json.value("band").toString(),QString("20m")); QCOMPARE(json.value("selected").toArray().size(),1);
    }
    void marathonReviewShowsOperatingGridEvidence()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); qint64 profile=0;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile p; p.name="Marathon"; p.stationCallsign="K1XYZ"; profile=db.saveStationProfile(p); QVERIFY(profile>0);
          for (const auto& item : {qMakePair("K1AAA","JM75FV"), qMakePair("K2BBB","JN58TD"),qMakePair("K3CCC","")})
            QVERIFY(db.insertQso(AdifRecord{{"CALL",item.first},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"},{"CQZ","5"},{"MY_GRIDSQUARE",item.second}},"fixture",{},true,profile,false).id>0); }
        QByteArray output; QVERIFY2(launch(dir,"marathonreviewprobe:"+QString::number(profile),output,4500),output.constData());
        QVERIFY2(output.contains("Recorded own grid squares: JM75, JN58 · missing: 1 · invalid: 0") && !output.contains("TypeError"),output.constData());
    }
    void marathonReviewedJsonRoundTripRejectsChangedLog()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); qint64 profile=0;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile p; p.name="Marathon"; p.stationCallsign="K1XYZ"; profile=db.saveStationProfile(p); QVERIFY(profile>0);
          for (const auto& item : {qMakePair("K1AAA","5"), qMakePair("K2BBB","3"), qMakePair("K3CCC","5")})
            QVERIFY(db.insertQso(AdifRecord{{"CALL",item.first},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"},{"CQZ",item.second}},"fixture",{},true,profile,false).id>0); }
        const QString path=dir.filePath("review.json"); QByteArray output;
        QVERIFY2(launch(dir,"marathonroundtripprobe:"+path+":"+QString::number(profile),output,4500),output.constData());
        QVERIFY2(output.contains("saved= before=1,1 loaded= after=2,3") && !output.contains("TypeError"),output.constData());
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); auto base=cqmarathon::select(cqmarathon::loadEntries(db),{2026,"mixed",1,profile}).toJson().object();
          base.remove("locationGrids"); base.remove("locationMissing"); base.remove("locationInvalid");
          for (const QString& key : {QStringLiteral("selected"),QStringLiteral("zoneCandidates"),QStringLiteral("entityAlternatives"),QStringLiteral("zoneAlternatives")}) {
              QJsonArray rows; for (const auto& value : base.value(key).toArray()) { auto row=value.toObject(); row.remove("myGrid"); rows.append(row); } base.insert(key,rows); }
          const auto identity=db.identity().toUtf8(); const auto raw=QByteArray::number(identity.size())+':'+identity+QJsonDocument(base).toJson(QJsonDocument::Compact);
          const auto oldSnapshot=QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex());
          QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); auto review=QJsonDocument::fromJson(file.readAll()).object(); file.close(); review.insert("previewSnapshot",oldSnapshot);
          QVERIFY(file.open(QIODevice::WriteOnly|QIODevice::Truncate)); QVERIFY(file.write(QJsonDocument(review).toJson())>0); }
        QVERIFY2(launch(dir,"marathonimportprobe:"+path+":"+QString::number(profile),output,4500),output.constData());
        QVERIFY2(output.contains("error= before=1,1 after=2,3") && !output.contains("TypeError"),output.constData());
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery update(db.connection()); QVERIFY(update.exec("UPDATE qso SET call='K3CHANGED' WHERE call='K3CCC'")); }
        QVERIFY2(launch(dir,"marathonimportprobe:"+path+":"+QString::number(profile),output,4500),output.constData());
        QVERIFY2(output.contains("error=Review file does not match the current log and preview before=1,1 after=1,1") && !output.contains("TypeError"),output.constData());
    }
    void marathonReviewedJsonExportsIndependentChoices()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); qint64 profile=0;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile p; p.name="Marathon"; p.stationCallsign="K1XYZ"; profile=db.saveStationProfile(p); QVERIFY(profile>0);
          for (const auto& item : {qMakePair("K1AAA","5"), qMakePair("K2BBB","3"), qMakePair("K3CCC","5")})
            QVERIFY(db.insertQso(AdifRecord{{"CALL",item.first},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"},{"CQZ",item.second}},"fixture",{},true,profile,false).id>0); }
        const QString path=dir.filePath("review.json"); QByteArray output;
        QVERIFY2(launch(dir,"marathonexportreviewprobe:"+path+":"+QString::number(profile)+":"+dir.filePath("test.sqlite"),output,4500),output.constData());
        QVERIFY2(output.contains("PROBE marathonReviewedExport success= stale=The preview changed") && output.contains("protected=Choose a file other than the log database oldProtected=false changed=The preview changed") && !output.contains("TypeError"),output.constData());
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); const auto json=QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(json.value("selectionKind").toString(),QString("reviewed"));
        QCOMPARE(json.value("selected").toArray().at(0).toObject().value("qsoId").toInt(),2);
        QCOMPARE(json.value("zoneCandidates").toArray().at(0).toObject().value("qsoId").toInt(),3);
        QCOMPARE(json.value("zoneCandidates").toArray().at(1).toObject().value("qsoId").toInt(),2);
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(3));
    }
    void marathonReplacementsRemainIndependent()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); qint64 profile=0;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile p; p.name="Marathon"; p.stationCallsign="K1XYZ"; profile=db.saveStationProfile(p); QVERIFY(profile>0);
          for (const auto& item : {qMakePair("K1AAA","5"), qMakePair("K2BBB","3"), qMakePair("K3CCC","5")})
            QVERIFY(db.insertQso(AdifRecord{{"CALL",item.first},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"},{"CQZ",item.second}},"fixture",{},true,profile,false).id>0); }
        QByteArray output; QVERIFY2(launch(dir,"marathonalternativeprobe:"+QString::number(profile),output,4500),output.constData());
        QVERIFY2(output.contains("before=1,1 entityChanged=true zoneAfterEntity=1 zoneChanged=true entity=QSO 2") && output.contains("zone=QSO 3") && !output.contains("TypeError"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(3));
    }
    void marathonReviewDisplaysEntityZoneWarning()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); qint64 profile=0;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile p; p.name="Marathon"; p.stationCallsign="K1XYZ"; profile=db.saveStationProfile(p); QVERIFY(profile>0);
          QVERIFY(db.insertQso(AdifRecord{{"CALL","I1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","248"},{"CQZ","5"}},"fixture",{},true,profile,false).id>0); }
        QByteArray output; QVERIFY2(launch(dir,"marathonreviewprobe:"+QString::number(profile),output,4500),output.constData());
        QVERIFY2(output.contains("CQ zone 5 is not listed for entity 248") && output.contains("Marathon entity 248") && !output.contains("TypeError"),output.constData());
    }
    void marathonReviewShowsUnknownPropagation()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); qint64 profile=0;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile p; p.name="Marathon"; p.stationCallsign="K1XYZ"; profile=db.saveStationProfile(p); QVERIFY(profile>0);
          QVERIFY(db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"},{"CQZ","5"},{"PROP_MODE","SATELLITE"}},"fixture",{},true,profile,false).id>0);
          QVERIFY(db.insertQso(AdifRecord{{"CALL","DL1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1201"},{"BAND","20m"},{"MODE","CW"},{"DXCC","230"},{"CQZ","14"},{"PROP_MODE","ES"}},"fixture",{},true,profile,false).id>0); }
        for (const char* language : {"en","it"}) {
            { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language",language); settings.sync(); }
            QByteArray output; QVERIFY2(launch(dir,"marathonreviewprobe:"+QString::number(profile),output,4500),output.constData());
            QVERIFY2(output.contains("PROBE marathonReview open=true") && output.contains("DL1AAA") &&
                     output.contains(QByteArray(language)=="it" ? "QSO 1: propagazione SATELLITE non riconosciuta" : "QSO 1: unrecognised propagation SATELLITE") && !output.contains("TypeError"),output.constData());
        }
        {
            LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(2));
            QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET prop_mode='ES' WHERE call='K1AAA'"));
            QCOMPARE(q.numRowsAffected(),qint64(1));
        }
        QByteArray corrected; QVERIFY2(launch(dir,"marathonreviewprobe:"+QString::number(profile),corrected,4500),corrected.constData());
        QVERIFY2(corrected.contains("PROBE marathonReview open=true zone=QSO 1 · K1AAA") &&
                 !corrected.contains("propagazione SATELLITE non riconosciuta") && !corrected.contains("TypeError"),corrected.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(2));
    }
    void marathonReviewShowsUnknownEntityAndKeepsZone()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); qint64 profile=0;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile p; p.name="Marathon"; p.stationCallsign="K1XYZ"; profile=db.saveStationProfile(p); QVERIFY(profile>0);
          QVERIFY(db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","999"},{"CQZ","5"}},"fixture",{},true,profile,false).id>0); }
        QByteArray output; QVERIFY2(launch(dir,"marathonreviewprobe:"+QString::number(profile),output,4500),output.constData());
        QVERIFY2(output.contains("CQ zone 5 · DXCC 999") && output.contains("entity code 999 not in published list v1.1; zone considered independently") && !output.contains("TypeError"),output.constData());
    }
    void marathonReviewShowsZoneWithoutEntityAndExcludedBand()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); qint64 profile=0;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile p; p.name="Marathon"; p.stationCallsign="K1XYZ"; profile=db.saveStationProfile(p); QVERIFY(profile>0);
          QVERIFY(db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"CQZ","5"}},"fixture",{},true,profile,false).id>0);
          QVERIFY(db.insertQso(AdifRecord{{"CALL","K1BBB"},{"QSO_DATE","20260101"},{"TIME_ON","1201"},{"BAND","2m"},{"MODE","CW"},{"DXCC","291"},{"CQZ","4"}},"fixture",{},true,profile,false).id>0);
          QVERIFY(db.insertQso(AdifRecord{{"CALL","IT9AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1202"},{"BAND","20m"},{"MODE","CW"},{"DXCC","248"},{"REGION","SY"},{"CQZ","15"}},"fixture",{},true,profile,false).id>0); }
        QByteArray output; QVERIFY2(launch(dir,"marathonreviewprobe:"+QString::number(profile),output,4500),output.constData());
        QVERIFY2((output.contains("PROBE marathonReview open=true zone=QSO 1 · K1AAA · CQ zone 5 · DXCC unknown") || output.contains("PROBE marathonReview open=true zone=QSO 1 · K1AAA · CQ zone 5 · DXCC sconosciuto")) && output.contains("outside supported 2026 bands") && output.contains("Marathon entity 904 · DXCC 248 · REGION SY") && !output.contains("TypeError"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(3));
    }
    void marathonReviewAdifRejectsReplacedOpenLog()
    {
#ifndef Q_OS_UNIX
        QSKIP("Replacing a live SQLite file is exercised on Unix");
#else
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","en"); settings.sync(); }
        const QString path=dir.filePath("test.sqlite"), clone=dir.filePath("clone.sqlite"), outputPath=dir.filePath("review.adi"); qint64 profile=0;
        { LogDatabase db; QVERIFY(db.open(path)); StationProfile p; p.name="Marathon"; p.stationCallsign="K1ABC"; profile=db.saveStationProfile(p); QVERIFY(profile>0);
          QVERIFY(db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture",{},true,profile,false).id>0); }
        QVERIFY(QFile::copy(path,clone));
        { LogDatabase replacement; QVERIFY(replacement.open(clone)); QSqlQuery q(replacement.connection()); QVERIFY(q.exec("UPDATE qso SET call='K1BBB'")); }
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","8500");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show",
                  "marathonadifcontextprobe:"+outputPath+":"+QString::number(profile),"--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE marathon context ready") && timer.elapsed()<12000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(100); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE marathon context ready"),output.constData());
        QVERIFY(QFile::rename(path,dir.filePath("old.sqlite"))); QVERIFY(QFile::rename(clone,path));
        QVERIFY(app.waitForFinished(20000)); output+=app.readAll(); QCOMPARE(app.exitStatus(),QProcess::NormalExit); QCOMPARE(app.exitCode(),0);
        QVERIFY2(output.contains("PROBE marathonAdif start=The log file changed or cannot be identified; reopen it before exporting."),output.constData());
        QVERIFY(!QFile::exists(outputPath));
#endif
    }

    void marathonReviewAdifExportsYearAndAlternatives()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); qint64 profile=0;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile a; a.name="Marathon A"; a.stationCallsign="K1ABC"; profile=db.saveStationProfile(a); QVERIFY(profile>0);
          StationProfile b; b.name="Marathon B"; b.stationCallsign="K2ABC"; const auto other=db.saveStationProfile(b); QVERIFY(other>0);
          auto add=[&](const char* call,const char* date,qint64 p) { return db.insertQso(AdifRecord{{"CALL",call},{"QSO_DATE",date},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"},{"CQZ","5"},{"APP_TEST","kept"}},"fixture",{},true,p,false).id; };
          QVERIFY(add("K1AAA","20260101",profile)>0); QVERIFY(add("K1BBB","20260102",profile)>0); QVERIFY(add("K1CCC","20250101",profile)>0); QVERIFY(add("K1DDD","20260101",other)>0); }
        const QString outputPath=dir.filePath("marathon.adi"); QByteArray output;
        QVERIFY2(launch(dir,QStringLiteral("marathonadifprobe:")+outputPath+":"+QString::number(profile),output,5000),output.constData());
        QVERIFY2(output.contains("PROBE marathonAdif success=true count=2 invalid=0 error=") && !output.contains("TypeError"),output.constData());
        QFile file(outputPath); QVERIFY(file.open(QIODevice::ReadOnly)); const auto doc=adif::parse(file.readAll()); QCOMPARE(doc.records.size(),2);
        file.close();
        QCOMPARE(doc.records[0].value("CALL"),QString("K1AAA")); QCOMPARE(doc.records[1].value("CALL"),QString("K1BBB")); QCOMPARE(doc.records[0].value("APP_TEST"),QString("kept"));
        QVERIFY(file.open(QIODevice::WriteOnly|QIODevice::Truncate)); QCOMPARE(file.write("original"),qint64(8)); file.close();
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection()); QVERIFY(q.exec("ALTER TABLE qsl_status RENAME TO qsl_status_unavailable")); }
        QByteArray failed; QVERIFY2(launch(dir,QStringLiteral("marathonadifprobe:")+outputPath+":"+QString::number(profile),failed,5000),failed.constData());
        QVERIFY2(failed.contains("PROBE marathonAdif success=false") && failed.contains("qsl_status"),failed.constData());
        QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(),QByteArray("original")); file.close();
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection()); QVERIFY(q.exec("ALTER TABLE qsl_status_unavailable RENAME TO qsl_status")); }
        QByteArray restored; QVERIFY2(launch(dir,QStringLiteral("marathonadifprobe:")+outputPath+":"+QString::number(profile),restored,5000),restored.constData());
        QVERIFY2(restored.contains("PROBE marathonAdif success=true count=2"),restored.constData());
        QByteArray guarded; QVERIFY2(launch(dir,QStringLiteral("marathonadifprobe:")+dir.filePath("test.sqlite")+":"+QString::number(profile),guarded,4000),guarded.constData());
        QVERIFY2(guarded.contains("PROBE marathonAdif start=Choose a file other than the log database") ||
                 guarded.contains("PROBE marathonAdif start=Scegli un file diverso dal database del log"),guarded.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(4));
    }
    void vuccIntegrityErrorReachesDesktop()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QVERIFY(db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","6m"},{"MODE","CW"},{"GRIDSQUARE","EM11"},{"QSL_RCVD","Y"}},"fixture").id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra=json_object('GRIDSQUARE','EM11','gridsquare','EM12')")); }
        for (const char* language : {"en","it"}) {
            { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language",language); settings.sync(); }
            QByteArray output; QVERIFY2(launch(dir,"vuccintegrityprobe",output,3500),output.constData());
            const QByteArray expected=QByteArray(language)=="it" ? "QSO 1: campi ADIF aggiuntivi ambigui" : "QSO 1: ambiguous ADIF extra fields";
            QVERIFY2(output.contains("PROBE vucc integrity valid=false visible=true") && output.contains(expected),output.constData());
        }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra=json_object('GRIDSQUARE','EM11')")); }
        QByteArray output; QVERIFY2(launch(dir,"vuccintegrityprobe",output,3500),output.constData()); QVERIFY2(output.contains("PROBE vucc integrity valid=true visible=false"),output.constData());
    }

    void vuccLegacyVerifiedCardAppearsInDesktop()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          QVERIFY(db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},
              {"BAND","6m"},{"MODE","CW"},{"GRIDSQUARE","EM11"},{"QSL_RCVD","V"}},"fixture").id>0); }
        QByteArray verified; QVERIFY2(launch(dir,"vuccreviewprobe",verified,4000),verified.constData());
        QVERIFY2(verified.contains("PROBE vuccReview open=true row=EM11") && verified.contains("local confirmation: card"),verified.constData());
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection());
          QVERIFY(q.exec("UPDATE qsl_status SET rcvd='N' WHERE service='card'")); }
        QByteArray unconfirmed; QVERIFY2(launch(dir,"vuccreviewprobe",unconfirmed,4000),unconfirmed.constData());
        QVERIFY2(unconfirmed.contains("PROBE vuccReview open=true row=missing") && !unconfirmed.contains("local confirmation: card"),unconfirmed.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(1));
    }

    void vuccThresholdCanBeAppliedWithoutOverwritingCustomGoal()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QByteArray output;
        QVERIFY2(launch(dir,"vuccthresholdprobe",output,4000),output.constData());
        QVERIFY2(output.contains("PROBE vuccThreshold before=125 minimum=50 label=ARRL initial threshold: 50 grids") &&
                 output.contains("PROBE vuccThreshold applied=50 next=10 field=50") && output.contains("PROBE vuccThreshold unsupported=0 enabled=false") &&
                 output.contains("PROBE vuccThreshold satellite=100 target=50") && !output.contains("TypeError"),output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void vuccReviewShowsDateBoundaryExclusion()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          const QByteArray data="<CALL:5>K1AAA<QSO_DATE:8>19821231<TIME_ON:6>235959<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM10<QSL_RCVD:1>Y<EOR>"
              "<CALL:5>K1BBB<QSO_DATE:8>19830101<TIME_ON:6>000000<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM11<QSL_RCVD:1>Y<EOR>"
              "<CALL:5>K1CCC<QSO_DATE:8>19830102<TIME_ON:6>000000<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM11<QSL_RCVD:1>Y<EOR>"
              "<CALL:5>K1DDD<QSO_DATE:8>19830103<TIME_ON:6>000000<BAND:2>6m<MODE:2>FM<GRIDSQUARE:4>EM12<PROP_MODE:3>RPT<QSL_RCVD:1>Y<EOR>"
              "<CALL:8>K1EEE/AM<QSO_DATE:8>19830103<TIME_ON:6>000000<BAND:2>6m<MODE:2>FM<GRIDSQUARE:4>EM13<QSL_RCVD:1>Y<EOR>";
          QCOMPARE(db.importAdif(data).inserted,5);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET qso_datetime_on='1983-01-01T00:00:00' WHERE call='K1BBB'")); }
        QByteArray output; QVERIFY2(launch(dir,"vuccreviewprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE vuccReview open=true row=EM11") && output.contains("1983-01-01T00:00:00Z") && output.contains("Alternatives (showing 1 of 1): #3") && output.contains("before 1983-01-01 UTC") && !output.contains("TypeError"),output.constData());
        QVERIFY2(output.contains("PROBE vucc stale rejected=true") && output.contains("PROBE vucc chosen=3 count=1") && output.contains("QSO 4: repeater or network-assisted propagation RPT needs review"),output.constData());
        QVERIFY2(output.contains("PROBE vucc grounded listed=true accepted=true stale=true"),output.constData());
        QVERIFY2(output.contains("PROBE vucc ground provenance=true"),output.constData());
        QVERIFY2(output.contains("PROBE vucc ground button=true"),output.constData());
        QVERIFY2(output.contains("PROBE vucc ground identity=K1EEE/AM · QSO 5 ·"),output.constData());
        QVERIFY2(output.contains("PROBE vucc ground revoke valid=true selection=false"),output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(5));
    }
    void vuccManyAeronauticalRowsRemainReachable()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          for (int i=0;i<30;++i) { AdifRecord q{{"CALL",QString("K1%1/AM").arg(i)},{"QSO_DATE","20260101"},
                {"TIME_ON",QString("12%1").arg(i,2,10,QLatin1Char('0'))},{"BAND","6m"},{"MODE","CW"},{"GRIDSQUARE","EM11"},{"QSL_RCVD","Y"}};
              QVERIFY(db.insertQso(q,"fixture",{},true,0,false).id>0); } }
        QByteArray output; QVERIFY2(launch(dir,"vuccairmanyprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE vucc many count=30 scroll=true first=true last=true valid=true retained=true") && !output.contains("TypeError"),output.constData());
        QVERIFY2(output.contains("a terra: confermato dall’operatore"),output.constData());
        QVERIFY2(output.contains("Solo lo stato delle conferme LoTW o cartacee") && output.contains("Verifica del sito operativo:"),output.constData());
        const QString capture=qEnvironmentVariable("DECOLOG_VUCC_AIR_CAPTURE");
        if (!capture.isEmpty()) { const auto files=QDir(dir.path()).entryList({"screen*.png"},QDir::Files); for (const auto& name:files) QVERIFY(QFile::copy(dir.filePath(name),capture+"-"+name)); }
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(30));
    }
    void vuccSavedReviewSurvivesRestartAndRejectsChanges()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("test.sqlite"), review=dir.filePath("vucc-review.json");
        { LogDatabase db; QVERIFY(db.open(path));
          const QByteArray data="<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM11<QSL_RCVD:1>Y<EOR>"
                                "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1201<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM11<QSL_RCVD:1>Y<EOR>"
                                "<CALL:8>K1CCC/AM<QSO_DATE:8>20260101<TIME_ON:4>1202<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM12<QSL_RCVD:1>Y<EOR>";
          QCOMPARE(db.importAdif(data).inserted,3); }
        QByteArray output; QVERIFY2(launch(dir,QString("vuccsaveprobe:%1:%2").arg(QString::fromLatin1(QUrl::toPercentEncoding(review)),QString::fromLatin1(QUrl::toPercentEncoding(path))),output,3500),output.constData());
        QVERIFY2(output.contains("PROBE vucc review save=true stale=true protected=true"),output.constData());
        QFile file(review); QVERIFY(file.open(QIODevice::ReadOnly)); const auto json=QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(json.value("format").toString(),QString("decodxlog-vucc-review-1"));
        QCOMPARE(json.value("choices").toObject().value("EM11").toObject().value("qsoId").toInt(),2); file.close();
        QCOMPARE(json.value("groundedAeronautical").toObject().size(),1);
        QVERIFY2(output.contains("PROBE vucc grounded csv=true"),output.constData());
        QFile csv(review+".csv"); QVERIFY(csv.open(QIODevice::ReadOnly)); QVERIFY(csv.readAll().contains("local_preview_grounded_operator_review_not_arrl_credit"));
        QByteArray reopened; QVERIFY2(launch(dir,QString("vuccloadprobe:%1").arg(review),reopened,3500),reopened.constData());
        QVERIFY2(reopened.contains("PROBE vucc review load=true selected=2 grounded=1"),reopened.constData());
        // A pre-feature review did not contain the optional grounded-review field.
        // Create one using the ordinary preview without any /AM approval.
        const QString legacyReview=dir.filePath("legacy-review.json");
        { LogDatabase db; QVERIFY(db.open(path)); auto contact=*db.record(3); contact.set("CALL","K1CCC"); QCOMPARE(db.updateQso(3,contact).status,InsertResult::Status::Inserted); }
        QByteArray legacySaved; QVERIFY2(launch(dir,QString("vuccsaveprobe:%1:%2").arg(QString::fromLatin1(QUrl::toPercentEncoding(legacyReview)),QString::fromLatin1(QUrl::toPercentEncoding(path))),legacySaved,3500),legacySaved.constData());
        QFile legacy(legacyReview); QVERIFY(legacy.open(QIODevice::ReadOnly)); auto legacyJson=QJsonDocument::fromJson(legacy.readAll()).object(); legacy.close();
        legacyJson.remove("groundedAeronautical"); QVERIFY(legacy.open(QIODevice::WriteOnly|QIODevice::Truncate)); legacy.write(QJsonDocument(legacyJson).toJson()); legacy.close();
        QByteArray legacyLoaded; QVERIFY2(launch(dir,QString("vuccloadprobe:%1").arg(legacyReview),legacyLoaded,3500),legacyLoaded.constData());
        QVERIFY2(legacyLoaded.contains("PROBE vucc review load=true selected=2 grounded=0"),legacyLoaded.constData());
        QByteArray stale; QVERIFY2(launch(dir,QString("vuccloadprobe:%1").arg(review),stale,3500),stale.constData());
        QVERIFY2(stale.contains("PROBE vucc review load=false"),stale.constData());
    }
    void vuccWorkingCsvIsSortedAndGuarded()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          const QByteArray data="<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>FM09<QSL_RCVD:1>Y<EOR>"
                                "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1201<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM11<QSL_RCVD:1>Y<EOR>"
                                "<CALL:5>K1CCC<QSO_DATE:8>20260101<TIME_ON:4>1202<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM11<QSL_RCVD:1>Y<EOR>";
          QCOMPARE(db.importAdif(data).inserted,3); }
        const QString outputPath=dir.filePath("vucc.csv"), dbPath=dir.filePath("test.sqlite"); QByteArray output;
        QVERIFY2(launch(dir,QString("vucccsvprobe:%1:%2").arg(QString::fromLatin1(QUrl::toPercentEncoding(outputPath)),QString::fromLatin1(QUrl::toPercentEncoding(dbPath))),output,4000),output.constData());
        QVERIFY2(output.contains("PROBE vucc csv saved=true stale=true protected=true"),output.constData());
        QFile file(outputPath); QVERIFY(file.open(QIODevice::ReadOnly)); const auto csv=file.readAll();
        QVERIFY(csv.startsWith("grid,callsign,qso_utc,band,evidence,qso_id,review_status\r\n"));
        QVERIFY(csv.contains("\"EM11\",\"K1CCC\"")); QVERIFY(csv.contains("\"FM09\",\"K1AAA\""));
        QVERIFY(csv.indexOf("EM11")<csv.indexOf("FM09"));
        LogDatabase db; QVERIFY(db.open(dbPath)); QCOMPARE(db.qsoCount(),qint64(3));
    }
    void vuccSiteScreenInApplication()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          const QByteArray data="<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM10<MY_GRIDSQUARE:6>JN58AA<MY_LAT:11>N048 00.000<MY_LON:11>E010 00.000<QSL_RCVD:1>Y<EOR>"
                                "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1201<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM11<MY_GRIDSQUARE:6>JN78AA<MY_LAT:11>N048 00.000<MY_LON:11>E014 00.000<QSL_RCVD:1>Y<EOR>";
          QCOMPARE(db.importAdif(data).inserted,2); }
        QByteArray output; QVERIFY2(launch(dir,"vuccreviewprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE vucc sites distant=1 missing=0 anchor=N048 00.000 E010 00.000") && !output.contains("TypeError"),output.constData());
    }
    void vuccReviewPagesAndSelectsLaterAlternative()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          for (int i=1;i<=12;++i) {
              AdifRecord record{{"CALL",QString("K%1AAA").arg(i)},{"QSO_DATE","20260101"},{"TIME_ON","120000"},{"BAND","6m"},{"MODE","CW"},{"GRIDSQUARE","EM11"},{"QSL_RCVD","Y"}};
              QVERIFY(db.insertQso(record,"fixture",{},true,0,false).id>0);
          } }
        QByteArray output; QVERIFY2(launch(dir,"vuccreviewprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE vucc next offset=10") && output.contains("PROBE vucc chosen=12 count=1") && !output.contains("TypeError"),output.constData());
    }
    void vuccReviewShowsInvalidOwnLocator()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          const QByteArray data="<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM10<QSL_RCVD:1>Y<MY_GRIDSQUARE:4>JN52<MY_VUCC_GRIDS:9>JN52,JN54<EOR>"
              "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1201<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM11<QSL_RCVD:1>Y<MY_GRIDSQUARE:4>JN52<MY_VUCC_GRIDS:9>JN52,JN53<EOR>";
          const auto imported=db.importAdif(data); QCOMPARE(imported.inserted,2);
          QString error; QVERIFY2(db.recordLotwGridObservation(imported.insertedIds.last(),"FM18","FM18,FM19",&error),qPrintable(error)); }
        QByteArray output; QVERIFY2(launch(dir,"vuccreviewprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE vuccReview open=true row=EM11") && output.contains("QSO 1: invalid or inconsistent operating locator data") && !output.contains("TypeError"),output.constData());
        QVERIFY2(output.contains("FM18") && output.contains("FM18,FM19") && (output.contains("match unverified") || output.contains("abbinamento non verificato")),output.constData());
        QVERIFY2(output.contains("different grid") || output.contains("locator diverso"),output.constData());
        QVERIFY2(output.contains("gridEvidence=local-qso-unverified") && (output.contains("their presence on the confirmation has not been verified") || output.contains("la loro presenza sulla conferma non è stata verificata")),output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(2));
    }

    void vuccShowsObservationFromMergedQso()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          const decolog::core::AdifRecord r{{"CALL","K1BBB"},{"QSO_DATE","20260101"},{"TIME_ON","1201"},{"BAND","6m"},{"MODE","CW"},{"GRIDSQUARE","EM11"},{"QSL_RCVD","Y"}};
          const auto first=db.insertQso(r,"fixture",{},true,0,false).id, second=db.insertQso(r,"fixture",{},true,0,false).id; QVERIFY(first>0 && second>0);
          QString error; for (int i=0;i<55;++i) QVERIFY(db.recordLotwGridObservation(second,QString("FN%1").arg(i,2,10,QLatin1Char('0')),QStringLiteral(""),&error));
          QCOMPARE(db.mergeQsos(first,{second}).status,decolog::core::InsertResult::Status::Inserted); }
        QByteArray output; QVERIFY2(launch(dir,"vuccreviewprobe",output,4500),output.constData());
        QVERIFY2(output.contains("FN54") && output.contains("PROBE vuccHistoryContext") &&
                 (output.contains("from previously merged QSO 2") || output.contains("dal QSO 2 precedentemente unito")) && !output.contains("TypeError"),output.constData());
        QByteArray historyLine; for (const auto& line:output.split('\n')) if (line.contains("PROBE vuccHistoryContext")) historyLine=line;
        QVERIFY2(historyLine.contains("from previously merged QSO 2") || historyLine.contains("dal QSO 2 precedentemente unito"),output.constData());
    }

    void vuccObservationHistoryPagesInDesktop()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          const auto imported=db.importAdif("<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1201<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM11<QSL_RCVD:1>Y<EOR>");
          QCOMPARE(imported.inserted,1); QString error;
          for (int i=0;i<55;++i) QVERIFY(db.recordLotwGridObservation(imported.insertedIds.first(),QString("FN%1").arg(i,2,10,QLatin1Char('0')),QStringLiteral(""),&error));
          const decolog::core::AdifRecord confirmation{{"CALL","K1BBB"},{"QSO_DATE","20260101"},{"TIME_ON","120200"},{"BAND","6m"},{"MODE","CW"},{"GRIDSQUARE","FN54"},{"STATION_CALLSIGN","IU8LMC"},{"APP_LOTW_RXQSL","2026-01-02 10:00:00"}};
          QCOMPARE(db.applyConfirmation("lotw",confirmation,1800,{}, {},true).status,decolog::core::ConfirmationResult::Status::Confirmed); }
        QByteArray output; QVERIFY2(launch(dir,"vuccreviewprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE vuccHistory first=50 next=true") && output.contains("PROBE vuccHistory second=5 next=false") && !output.contains("TypeError"),output.constData());
        QVERIFY2(output.contains("PROBE vuccHistoryContext") && (output.contains("60 seconds apart") || output.contains("distanza di 60 secondi")) && output.contains("IU8LMC") && output.contains("2026-01-02 10:00:00"),output.constData());
    }

    void vuccSatellitePreviewUsesSeparateCategory()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          const QByteArray data="<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:2>2m<MODE:2>CW<GRIDSQUARE:4>EM10<QSL_RCVD:1>Y<EOR>"
              "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1201<BAND:2>2m<BAND_RX:4>70cm<PROP_MODE:3>SAT<SAT_NAME:5>AO-91<MODE:2>FM<GRIDSQUARE:4>EM11<QSL_RCVD:1>Y<EOR>";
          QCOMPARE(db.importAdif(data).inserted,2); }
        QByteArray output; QVERIFY2(launch(dir,"vuccsatelliteprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE vuccReview open=true row=EM11") && output.contains("satellite AO-91") && output.contains("TX 2m / RX 70cm") && output.contains("propagation scope mismatch") && !output.contains("TypeError"),output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(2));
    }
    void vuccReviewShowsAllowedAndUnsupportedEvidence()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          const QByteArray data="<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM10<EQSL_QSL_RCVD:1>Y<EOR>"
              "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1201<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM11<QSL_RCVD:1>Y<EQSL_QSL_RCVD:1>Y<EOR>";
          QCOMPARE(db.importAdif(data).inserted,2); }
        QByteArray output; QVERIFY2(launch(dir,"vuccreviewprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE vuccReview open=true row=EM11") && output.contains("local confirmation: card") && output.contains("other recorded: eqsl") && output.contains("unsupported confirmation sources: eqsl") && !output.contains("TypeError"),output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(2));
    }
    void lotwCheckpointReviewRequiresExplicitConfirmation()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QString identity,uuid;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto qso=db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0); identity=db.identity(); uuid=db.meta(qso.id)->uuid; }
        QJsonObject checkpoint{{"version",1},{"nonce","synthetic-nonce"},{"logIdentity",identity},{"logPath",dir.filePath("test.sqlite")},{"location","test"},{"sha256",QString(64,'a')},
            {"contacts",QJsonArray{QJsonObject{{"id","1"},{"uuid",uuid},{"revision",1},{"call","K1ABC"},{"date","20261101"},{"time","1200"},{"band","20m"},{"mode","CW"},{"submode",""}}}}};
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("lotwPendingUpload/checkpoint",QJsonDocument(checkpoint).toJson(QJsonDocument::Compact)); settings.sync(); }
        const QString capture=qEnvironmentVariable("DECOLOG_LOTW_UI_CAPTURE");
        if (!capture.isEmpty()) { QByteArray visual; QVERIFY2(launch(dir,"lotwcheckpointview",visual,3000),visual.constData());
            const QString source=dir.filePath("screen-2.png"); QVERIFY2(QFile::copy(source,capture),qPrintable(source)); }
        QByteArray output; QVERIFY2(launch(dir,"lotwcheckpointprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE lotwCheckpoint shown=true count=1 call=true action=true") && output.contains("PROBE lotwCheckpoint confirm=true") && output.contains("PROBE lotwCheckpoint cancelled=true") && output.contains("PROBE lotwCheckpoint cleared=true") && !output.contains("TypeError"),output.constData());
        QSettings verify(iniPath(dir),QSettings::IniFormat); QVERIFY(!verify.contains("lotwPendingUpload/checkpoint")); LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsosToUpload("lotw",0).size(),1);
    }
    void hrdLogCheckpointReviewRequiresExplicitConfirmation()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QString identity,fileIdentity;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QVERIFY(db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0); identity=db.identity(); fileIdentity=QString::fromLatin1(db.openFileIdentity().toBase64()); }
        QJsonObject checkpoint{{"nonce","synthetic-nonce"},{"logIdentity",identity},{"fileIdentity",fileIdentity},{"logPath",dir.filePath("test.sqlite")},
            {"qsoId","1"},{"qsoUuid","fixture"},{"revision",1},{"call","K1ABC"},{"date","20261101"},{"time","1200"},{"band","20m"}};
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("hrdlogPendingUpload/checkpoint",QJsonDocument(checkpoint).toJson(QJsonDocument::Compact)); settings.sync(); }
        QByteArray output; QVERIFY2(launch(dir,"hrdlogcheckpointprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE hrdLogCheckpoint shown=true call=true action=true details=true") && output.contains("PROBE hrdLogCheckpoint confirm=true") &&
                 output.contains("PROBE hrdLogCheckpoint cancelled=true") && output.contains("PROBE hrdLogCheckpoint cleared=true") && !output.contains("TypeError"),output.constData());
        QSettings verify(iniPath(dir),QSettings::IniFormat); QVERIFY(!verify.contains("hrdlogPendingUpload/checkpoint"));
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsosToUpload("hrdlog",0).size(),1);
    }
    void wavelogCheckpointReviewRequiresExplicitConfirmation()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QString identity,fileIdentity;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QVERIFY(db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0); identity=db.identity(); fileIdentity=QString::fromLatin1(db.openFileIdentity().toBase64()); }
        QJsonObject checkpoint{{"nonce","synthetic-nonce"},{"logIdentity",identity},{"fileIdentity",fileIdentity},{"logPath",dir.filePath("test.sqlite")},
            {"qsoId","1"},{"qsoUuid","fixture"},{"revision",1},{"call","K1ABC"},{"date","20261101"},{"time","1200"},{"band","20m"},{"targetLabel","example.test"},{"targetHash","hash"},{"stationId","1"}};
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("wavelogPendingUpload/checkpoint",QJsonDocument(checkpoint).toJson(QJsonDocument::Compact)); settings.sync(); }
        QByteArray output; QVERIFY2(launch(dir,"wavelogcheckpointprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE wavelogCheckpoint shown=true call=true target=true action=true") && output.contains("PROBE wavelogCheckpoint confirm=true") && output.contains("PROBE wavelogCheckpoint cancelled=true") && output.contains("PROBE wavelogCheckpoint cleared=true") && !output.contains("TypeError"),output.constData());
        QSettings verify(iniPath(dir),QSettings::IniFormat); QVERIFY(!verify.contains("wavelogPendingUpload/checkpoint"));
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsosToUpload("wavelog",0).size(),1);
    }
    void crxCheckpointReviewRequiresExplicitConfirmation()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QString identity,fileIdentity;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QVERIFY(db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0); identity=db.identity(); fileIdentity=QString::fromLatin1(db.openFileIdentity().toBase64()); }
        QJsonObject checkpoint{{"nonce","synthetic-nonce"},{"operation","upload"},{"logIdentity",identity},{"fileIdentity",fileIdentity},{"logPath",dir.filePath("test.sqlite")},
            {"qsoId","1"},{"call","K1ABC"},{"date","20261101"},{"time","1200"},{"band","20m"},{"remoteLogId","123"},{"remoteQsoId","457"}};
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("crxPendingUpload/checkpoint",QJsonDocument(checkpoint).toJson(QJsonDocument::Compact)); settings.sync(); }
        QByteArray output; QVERIFY2(launch(dir,"crxcheckpointprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE crxCheckpoint shown=true call=true action=true ids=true") && output.contains("PROBE crxCheckpoint confirm=true") &&
                 output.contains("PROBE crxCheckpoint cancelled=true") && output.contains("PROBE crxCheckpoint cleared=true") && !output.contains("TypeError"),output.constData());
        QSettings verify(iniPath(dir),QSettings::IniFormat); QVERIFY(!verify.contains("crxPendingUpload/checkpoint"));
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsosToUpload("crx",0).size(),1);
    }
    void crxRecoveryWithoutOriginalRequiresExplicitConfirmation()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QVERIFY(db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0); }
        const QJsonObject checkpoint{{"nonce","synthetic-nonce"},{"operation","upload"},{"logIdentity","missing"},{"fileIdentity","missing"},
            {"logPath",dir.filePath("missing.sqlite")},{"qsoId","1"},{"call","K1ABC"}};
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("crxPendingUpload/checkpoint",QJsonDocument(checkpoint).toJson(QJsonDocument::Compact)); settings.sync(); }
        QByteArray output; QVERIFY2(launch(dir,"crxrecoveryprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE crxRecovery historyBefore=false") && output.contains("PROBE crxRecovery confirm=true") && output.contains("PROBE crxRecovery cancelled=true") && output.contains("PROBE crxRecovery cleared=true") && output.contains("PROBE crxRecovery historyAfter=true call=true") && !output.contains("TypeError"),output.constData());
        QSettings verify(iniPath(dir),QSettings::IniFormat); QVERIFY(!verify.contains("crxPendingUpload/checkpoint"));
        QCOMPARE(QJsonDocument::fromJson(verify.value("crxPendingUpload/reviewHistory").toByteArray()).array().size(),1);
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsosToUpload("crx",0).size(),1);
    }

    void importPreviewCanKeepPossibleDuplicates()
    {
        using namespace decolog::core;
        for (bool keep : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
            const QString path=dir.filePath("duplicates.adi"); QFile f(path); QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:6>120000<BAND:3>20m<MODE:2>CW<EOR>"
                    "<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:6>120100<BAND:3>20m<MODE:2>CW<EQSL_QSL_RCVD:1>Y<EOR>"); f.close();
            QByteArray output; QVERIFY2(launch(dir,QString(keep?"importkeepdupprobe:":"importskipdupprobe:")+path,output,6500),output.constData());
            QVERIFY2(output.contains(keep ? "PROBE importduplicates available=true keep=true estimate=1" : "PROBE importduplicates available=true keep=false estimate=1"),output.constData());
            LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(keep?2:1));
            if (keep) { const auto docs=adif::parse(db.exportAdif()).records; QCOMPARE(docs.size(),2); QCOMPARE(docs.last().value("EQSL_QSL_RCVD"),QString("Y")); }
        }
    }

    void adifInvalidLengthReachesDesktopPreview()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("truncated.adi"); QFile f(path); QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW<EOR><COMMENT:999>short"); f.close();
        for (const char* language : {"en","it"}) {
            { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language",language); settings.sync(); }
            QByteArray output; QVERIFY2(launch(dir,"importerrorprobe:"+path,output,4000),output.constData());
            const QByteArray expected=QByteArray(language)=="it" ? "L'ADIF contiene una lunghezza di campo non valida" : "ADIF contains an invalid field length";
            QVERIFY2(output.contains("PROBE importerror open=true ok=false importEnabled=false") && output.contains(expected),output.constData());
        }
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }

    void adifConflictingTagsReachDesktopPreview()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("repeated.adi"); QFile f(path); QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW<COMMENT:3>abc<comment:3>xyz<EOR>"); f.close();
        for (const char* language : {"en","it"}) {
            { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language",language); settings.sync(); }
            QByteArray output; QVERIFY2(launch(dir,"importerrorprobe:"+path,output,4000),output.constData());
            const QByteArray expected=QByteArray(language)=="it" ? "Il record ADIF 1 contiene valori discordanti per il campo ripetuto COMMENT" : "ADIF record 1 has conflicting values for repeated field COMMENT";
            QVERIFY2(output.contains("PROBE importerror open=true ok=false importEnabled=false") && output.contains(expected),output.constData());
        }
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }

    void satelliteCsvImportAndCancelPreserveData()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("satellite.csv"); const QByteArray source=
            "Call,Date,Time,Band,Frequency (MHz),RX Band,RX Frequency (kHz),Mode,PROP_MODE,SAT_NAME,Custom label\n"
            "K1AAA,2026-01-01,12:00,13cm,2400,3cm,10489500,SSB,SAT,QO-100,station A\n";
        QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write(source),qint64(source.size())); file.close();
        QByteArray cancelled; QVERIFY2(launch(dir,"importcancelprobe:"+path,cancelled,7000),cancelled.constData());
        QVERIFY2(cancelled.contains("PROBE importsnapshot ready") && cancelled.contains("\"csvUnmappedRecords\":1"),cancelled.constData());
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0)); }
        QByteArray accepted; QVERIFY2(launch(dir,"importsnapshotprobe:"+path,accepted,7000),accepted.constData());
        QVERIFY2(accepted.contains("PROBE importsnapshot ready") && accepted.contains("\"csvUnmappedRecords\":1"),accepted.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(1));
        const auto r=db.record(db.latestIds("K1AAA",1).first()); QVERIFY(r);
        QCOMPARE(r->value("FREQ").toDouble(),2400.0); QCOMPARE(r->value("FREQ_RX").toDouble(),10489.5);
        QCOMPARE(r->value("PROP_MODE"),QString("SAT")); QCOMPARE(r->value("SAT_NAME"),QString("QO-100"));
        const auto unmapped=QJsonDocument::fromJson(r->value("APP_DECOLOG_CSV_UNMAPPED_V1").toUtf8()).array();
        QCOMPARE(unmapped.size(),1); QCOMPARE(unmapped.first().toObject().value("header").toString(),QString("Custom label"));
        QCOMPARE(unmapped.first().toObject().value("value").toString(),QString("station A"));
        QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(),source);
    }
    void csvMissingCallStopsDesktopPreview()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("missing-call.csv"); QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("Call,Date,Time,Band,Mode\nK1AAA,2026-01-01,12:00,20m,CW\n,2026-01-01,12:01,20m,CW\n"); file.close();
        for (const char* language : {"en","it"}) {
            { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language",language); settings.sync(); }
            QByteArray output; QVERIFY2(launch(dir,"importerrorprobe:"+path,output,4000),output.constData());
            QVERIFY2(output.contains("PROBE importerror open=true ok=false importEnabled=false") &&
                     output.contains(QByteArray(language)=="it" ? "riga 3: nominativo mancante" : "row 3: callsign is missing"),output.constData());
        }
        QVERIFY(file.open(QIODevice::WriteOnly|QIODevice::Truncate)); file.write("Call,Date,Time,Band,Mode\nK1AAA,2026-01-01,12:00,20m,CW\n,,,,\n"); file.close();
        QByteArray output; QVERIFY2(launch(dir,"importerrorprobe:"+path,output,4000),output.constData());
        QVERIFY2(output.contains("PROBE importerror open=true ok=true importEnabled=true"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void adifUnterminatedRecordWarningInPreview()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("source.adi"); QFile file(path);
        const QByteArray record="<CALL:5>K1ABC<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW";
        for (const char* language : {"en", "it"}) for (const bool complete : {false,true}) {
            { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language",language); settings.sync(); }
            QVERIFY(file.open(QIODevice::WriteOnly|QIODevice::Truncate));
            file.write(record+(complete ? QByteArray("<EOR>") : QByteArray())); file.close();
            QByteArray output; QVERIFY2(launch(dir,"importerrorprobe:"+path,output,4000),output.constData());
            QVERIFY2(output.contains("PROBE importerror open=true ok=true importEnabled=true"),output.constData());
            QVERIFY2(output.contains(complete ? "unterminated=false" : "unterminated=true"),output.constData());
            QVERIFY2(output.contains(QByteArray(language)=="it" ? "L'ultimo record ADIF non ha un marcatore di fine" : "The last ADIF record has no end marker"),output.constData());
        }
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }

    void csvUnmappedColumnsAppearInPreview()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("unknown.csv"); QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("Call,Date,Time,Band,Mode,Equipment Label\nK1AAA,2026-01-01,12:00,20m,CW,rig-a\n"); file.close();
        for (const char* language : {"en","it"}) {
            { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language",language); settings.sync(); }
            QByteArray output; QVERIFY2(launch(dir,"importerrorprobe:"+path,output,4000),output.constData());
            QVERIFY2(output.contains("PROBE csv unmapped visible=true") && output.contains("6: Equipment Label") &&
                     output.contains(QByteArray(language)=="it" ? "Le colonne CSV non riconosciute" : "Unrecognized CSV columns"),output.constData());
        }
        QVERIFY(file.open(QIODevice::WriteOnly|QIODevice::Truncate)); file.write("Call,Date,Time,Band,Mode\nK1AAA,2026-01-01,12:00,20m,CW\n"); file.close();
        QByteArray output; QVERIFY2(launch(dir,"importerrorprobe:"+path,output,4000),output.constData());
        QVERIFY2(output.contains("PROBE csv unmapped visible=false"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void n1mmUnmappedColumnsAppearInPreview()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("n1mm.s3db");
        {
            QSqlDatabase db=QSqlDatabase::addDatabase("QSQLITE","preview-n1mm"); db.setDatabaseName(path); QVERIFY(db.open());
            QSqlQuery q(db); QVERIFY(q.exec("CREATE TABLE DXLOG(TS TEXT, Call TEXT, Freq TEXT, Mode TEXT, EquipmentLabel TEXT)"));
            QVERIFY(q.exec("INSERT INTO DXLOG VALUES('2026-01-01 12:00:00','K1AAA','14074','CW','rig-a')"));
            q.finish(); db.close();
        }
        QSqlDatabase::removeDatabase("preview-n1mm");
        for (const char* language : {"en","it"}) {
            { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language",language); settings.sync(); }
            QByteArray output; QVERIFY2(launch(dir,"importerrorprobe:"+path,output,4000),output.constData());
            QVERIFY2(output.contains("PROBE n1mm unmapped visible=true") && output.contains("5: EquipmentLabel") &&
                     output.contains(QByteArray(language)=="it" ? "Le colonne N1MM non riconosciute" : "Unrecognized N1MM columns"),output.constData());
        }
        {
            QSqlDatabase db=QSqlDatabase::addDatabase("QSQLITE","preview-n1mm-clear"); db.setDatabaseName(path); QVERIFY(db.open());
            QSqlQuery q(db); QVERIFY(q.exec("UPDATE DXLOG SET EquipmentLabel=NULL")); q.finish(); db.close();
        }
        QSqlDatabase::removeDatabase("preview-n1mm-clear");
        QByteArray output; QVERIFY2(launch(dir,"importerrorprobe:"+path,output,4000),output.constData());
        QVERIFY2(output.contains("PROBE n1mm unmapped visible=false"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void n1mmInvalidTimestampAppearsInDesktopPreview()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","en"); settings.sync(); }
        const QString path=dir.filePath("n1mm.s3db");
        {
            QSqlDatabase source=QSqlDatabase::addDatabase("QSQLITE","journey-n1mm-time"); source.setDatabaseName(path); QVERIFY(source.open());
            QSqlQuery q(source); QVERIFY(q.exec("CREATE TABLE DXLOG(ID TEXT, TS TEXT, Call TEXT, Freq TEXT, Mode TEXT)"));
            QVERIFY(q.exec("INSERT INTO DXLOG VALUES('1','2026-01-01 12:00:00','K1AAA','14074','CW')"));
            QVERIFY(q.exec("INSERT INTO DXLOG VALUES('2','2026-01-01 99:00:00','K1BBB','14074','CW')")); q.finish(); source.close();
        }
        QSqlDatabase::removeDatabase("journey-n1mm-time");
        QByteArray output; QVERIFY2(launch(dir,"importerrorprobe:"+path,output,4000),output.constData());
        QVERIFY2(output.contains("incomplete UTC: 1") && output.contains("1 rejected"),output.constData());
        {
            QSqlDatabase source=QSqlDatabase::addDatabase("QSQLITE","journey-n1mm-time-fix"); source.setDatabaseName(path); QVERIFY(source.open());
            QSqlQuery q(source); QVERIFY(q.exec("UPDATE DXLOG SET TS='2026-01-01 12:01:00' WHERE ID='2'")); q.finish(); source.close();
        }
        QSqlDatabase::removeDatabase("journey-n1mm-time-fix"); output.clear();
        QVERIFY2(launch(dir,"importerrorprobe:"+path,output,4000),output.constData());
        QVERIFY2(output.contains("incomplete UTC: 0") && output.contains("0 rejected"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void n1mmExchangeSurvivesDesktopImport()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("n1mm.s3db");
        {
            QSqlDatabase source=QSqlDatabase::addDatabase("QSQLITE","journey-n1mm-exchange"); source.setDatabaseName(path); QVERIFY(source.open());
            QSqlQuery q(source); QVERIFY(q.exec("CREATE TABLE DXLOG(ID TEXT, TS TEXT, Call TEXT, Freq TEXT, Mode TEXT, SntNr TEXT, RcvNr TEXT, Exchange1 TEXT)"));
            QVERIFY(q.exec("INSERT INTO DXLOG VALUES('1','2026-01-01 12:00:00','K1AAA','14074','CW','001A','002B','')"));
            QVERIFY(q.exec("INSERT INTO DXLOG VALUES('2','2026-01-01 12:01:00','K1BBB','14074','CW','42','43','MA 43')"));
            q.finish(); source.close();
        }
        QSqlDatabase::removeDatabase("journey-n1mm-exchange");
        QByteArray output; QVERIFY2(launch(dir,"importsnapshotprobe:"+path,output,7000),output.constData());
        QVERIFY2(output.contains("PROBE importsnapshot ready"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(2));
        const auto firstIds=db.latestIds("K1AAA",1), secondIds=db.latestIds("K1BBB",1); QCOMPARE(firstIds.size(),1); QCOMPARE(secondIds.size(),1);
        const auto first=db.record(firstIds.first()); const auto second=db.record(secondIds.first());
        QVERIFY(first && second); QCOMPARE(first->value("STX_STRING"),QString("001A")); QCOMPARE(first->value("SRX_STRING"),QString("002B"));
        QCOMPARE(second->value("STX"),QString("42")); QCOMPARE(second->value("SRX"),QString("43")); QCOMPARE(second->value("SRX_STRING"),QString("MA 43"));
    }
    void csvConflictingMappingsReachDesktopPreview()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("conflicting.csv"); QFile input(path); QVERIFY(input.open(QIODevice::WriteOnly));
        input.write("Call,Call,Date,Time,Band,Mode\nK1AAA,K1BBB,2026-01-01,12:00,20m,CW\n"); input.close();
        for (const char* language : {"en","it"}) {
            { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language",language); settings.sync(); }
            QByteArray output; QVERIFY2(launch(dir,"importerrorprobe:"+path,output,4000),output.constData());
            const QByteArray expected=QByteArray(language)=="it" ? "riga 2: valori discordanti per il campo associato CALL" : "row 2: conflicting values for mapped field CALL";
            QVERIFY2(output.contains("PROBE importerror open=true ok=false importEnabled=false") && output.contains(expected),output.constData());
        }
        QVERIFY(input.open(QIODevice::WriteOnly|QIODevice::Truncate)); input.write("Call,Call,Date,Time,Band,Mode\nK1AAA,k1aaa,2026-01-01,12:00,20m,CW\n"); input.close();
        QByteArray output; QVERIFY2(launch(dir,"importerrorprobe:"+path,output,4000),output.constData());
        QVERIFY2(output.contains("PROBE importerror open=true ok=true importEnabled=true"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }

    void csvTimezoneErrorsReachDesktopImportPreview()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path = dir.filePath("ambiguous.csv"); QFile input(path);
        QVERIFY(input.open(QIODevice::WriteOnly));
        input.write("Call,Date,Time,Band,Mode\nK1AAA,2026-01-01T00:30:00+02:00,12:00,20m,CW\n"); input.close();
        for (const char* language : {"en", "it"}) {
            { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language",language); settings.sync(); }
            QByteArray output; QVERIFY2(launch(dir,"importerrorprobe:"+path,output,4000),output.constData());
            const QByteArray expected = QByteArray(language)=="it" ? "riga 2: data e ora con fuso" : "row 2: offset timestamp conflicts";
            QVERIFY2(output.contains("PROBE importerror open=true ok=false importEnabled=false") && output.contains(expected) && !output.contains("TypeError"),output.constData());
        }
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }

    void csvInvalidEndDateReachesDesktopImportPreview()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("invalid-end.csv"); QFile input(path);
        QVERIFY(input.open(QIODevice::WriteOnly));
        input.write("Call,Date,Time,QSO_DATE_OFF,TIME_OFF,Band,Mode\nK1AAA,2026-01-01,12:00,2026-01-01,12:05,20m,CW\nK1BBB,2026-01-01,23:55,31/02/2026,00:05,20m,CW\n"); input.close();
        for (const char* language : {"en", "it"}) {
            { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language",language); settings.sync(); }
            QByteArray output; QVERIFY2(launch(dir,"importerrorprobe:"+path,output,4000),output.constData());
            const QByteArray expected=QByteArray(language)=="it" ? "riga 3: data di fine non valida" : "row 3: invalid end date";
            QVERIFY2(output.contains("PROBE importerror open=true ok=false importEnabled=false") && output.contains(expected) && !output.contains("TypeError"),output.constData());
        }
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }

    void csvInvalidEndTimeReachesDesktopImportPreview()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("invalid-end-time.csv"); QFile input(path);
        QVERIFY(input.open(QIODevice::WriteOnly));
        input.write("Call,Date,Time,QSO_DATE_OFF,TIME_OFF,Band,Mode\nK1AAA,2026-01-01,12:00,2026-01-01,12:05,20m,CW\nK1BBB,2026-01-01,23:55,2026-01-02,25:99,20m,CW\n"); input.close();
        for (const char* language : {"en", "it"}) {
            { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language",language); settings.sync(); }
            QByteArray output; QVERIFY2(launch(dir,"importerrorprobe:"+path,output,4000),output.constData());
            const QByteArray expected=QByteArray(language)=="it" ? "riga 3: ora di fine non valida" : "row 3: invalid end time";
            QVERIFY2(output.contains("PROBE importerror open=true ok=false importEnabled=false") && output.contains(expected) && !output.contains("TypeError"),output.constData());
        }
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }

    void pendingApiDispatchPagesAreVisibleInDesktop()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QList<qint64> ids;
          for (int i=0;i<11;++i) {
              AdifRecord contact{{"CALL",QString("K1AA%1").arg(QChar('A'+i))},{"QSO_DATE","20261212"},
                                 {"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"}};
              const auto inserted=db.insertQso(contact,"api"); QVERIFY(inserted.id>0); ids << inserted.id;
          }
          const ApiIdempotencyRecord saved{"body",201,"application/json","{}",QStringLiteral("2020-01-01T00:00:00Z")};
          QVERIFY(db.saveApiIdempotency("fixture-key",saved)); QVERIFY(db.stageApiPostCommit("fixture-key","fixture-owner",ids)); }
        QByteArray output; QVERIFY2(launch(dir,"apidispatchpagesprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE dispatch pages first=10 second=1 call=K1AAK canMarkBefore=false canMarkAfter=true error=") && !output.contains("TypeError"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(11));
        QCOMPARE(db.apiPostCommitPendingCount("fixture-key"),11);
        db.close();
        QByteArray confirmed; QVERIFY2(launch(dir,"apidispatchconfirmprobe",confirmed,4500),confirmed.constData());
        QVERIFY2(confirmed.contains("PROBE dispatch cancel rows=1") && confirmed.contains("PROBE dispatch confirm rows=0") && !confirmed.contains("TypeError"),confirmed.constData());
        LogDatabase checked; QVERIFY(checked.open(dir.filePath("test.sqlite"))); QCOMPARE(checked.qsoCount(),qint64(11));
        QCOMPARE(checked.apiPostCommitPendingCount("fixture-key"),0); QVERIFY(checked.apiIdempotency("fixture-key"));
    }

    void manualSharedSerialCollisionThroughController_data()
    {
        QTest::addColumn<bool>("collision"); QTest::newRow("already used") << true; QTest::newRow("unused") << false;
    }
    void contestExchangeReviewOpensOnlyCurrentQso()
    {
        using namespace decolog::core;
        for (const bool changed : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const QString path=dir.filePath("test.sqlite");
            { LogDatabase db; QVERIFY(db.open(path)); Activation session; session.active=true; session.kind=Activation::Kind::Contest; session.contestId="CQ-WW-RTTY";
              session.startedAt=QDateTime::currentDateTimeUtc().addSecs(-60); session.sessionUuid="exchange-open-fixture";
              const QString state=QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(session.toMap())).toJson(QJsonDocument::Compact));
              db.setSetting("activation.session",state); QSqlQuery q(db.connection()); q.prepare("INSERT INTO activation_run(uuid,started_at,initial_json,last_json) VALUES(?,?,?,?)");
              q.addBindValue(session.sessionUuid); q.addBindValue(session.startedAt.toString(Qt::ISODate)); q.addBindValue(state); q.addBindValue(state); QVERIFY(q.exec());
              const auto now=QDateTime::currentDateTimeUtc(); AdifRecord r{{"CALL","K1ABC"},{"QSO_DATE",now.toString("yyyyMMdd")},{"TIME_ON",now.toString("hhmmss")},
                  {"BAND","20m"},{"MODE","RTTY"},{"DXCC","291"},{"CONT","NA"},{"APP_DECOLOG_ACTIVATION_UUID",session.sessionUuid}};
              QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0); }
            QProcess app; auto env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","10000");
            app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show","contestexchangeopenprobe","--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
            while (!output.contains("PROBE exchangeOpen ready=1") && timer.elapsed()<12000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(100); output+=app.readAll(); }
            QVERIFY2(output.contains("PROBE exchangeOpen ready=1"),output.constData());
            if (changed) { LogDatabase db; QVERIFY(db.open(path)); auto r=*db.record(1); r.set("COMMENT","changed elsewhere");
                QCOMPARE(db.updateQso(1,r).status,InsertResult::Status::Inserted); }
            QVERIFY(app.waitForFinished(15000)); output+=app.readAll(); QCOMPARE(app.exitCode(),0);
            QVERIFY2(output.contains(changed ? "PROBE exchangeOpen opened=false stale=true" : "PROBE exchangeOpen opened=true stale=false"),output.constData());
        }
    }

    void contestEligibilityReviewPagesInActualApp()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const QString path=dir.filePath("test.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); Activation session; session.active=true; session.kind=Activation::Kind::Contest; session.contestId="CQ-WW-CW";
          session.startedAt=QDateTime::currentDateTimeUtc().addSecs(-60); session.sessionUuid="eligibility-pages-fixture";
          const QString state=QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(session.toMap())).toJson(QJsonDocument::Compact));
          db.setSetting("activation.session",state); QSqlQuery q(db.connection()); q.prepare("INSERT INTO activation_run(uuid,started_at,initial_json,last_json) VALUES(?,?,?,?)");
          q.addBindValue(session.sessionUuid); q.addBindValue(session.startedAt.toString(Qt::ISODate)); q.addBindValue(state); q.addBindValue(state); QVERIFY(q.exec());
          const auto now=QDateTime::currentDateTimeUtc();
          for (int i=0;i<101;++i) { AdifRecord r{{"CALL",QStringLiteral("K1X%1").arg(i)},{"QSO_DATE",now.toString("yyyyMMdd")},{"TIME_ON",now.toString("hhmmss")},
              {"BAND","20m"},{"MODE","SSB"},{"DXCC","291"},{"CONT","NA"},{"APP_DECOLOG_ACTIVATION_UUID",session.sessionUuid}};
              QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0); } }
        QByteArray output; QVERIFY2(launch(dir,"contesteligibilitypagesprobe",output,7500),output.constData());
        QVERIFY2(output.contains("PROBE eligibilityPages first=100 second=1 total=101 stale=false") && !output.contains("TypeError"),output.constData());
    }
    void contestEligibilityReviewOpensOnlyCurrentQso()
    {
        using namespace decolog::core;
        for (const bool changed : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const QString path=dir.filePath("test.sqlite");
            { LogDatabase db; QVERIFY(db.open(path)); Activation session; session.active=true; session.kind=Activation::Kind::Contest; session.contestId="CQ-WW-CW";
              session.startedAt=QDateTime::currentDateTimeUtc().addSecs(-60); session.sessionUuid="eligibility-open-fixture";
              const QString state=QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(session.toMap())).toJson(QJsonDocument::Compact));
              db.setSetting("activation.session",state); QSqlQuery q(db.connection()); q.prepare("INSERT INTO activation_run(uuid,started_at,initial_json,last_json) VALUES(?,?,?,?)");
              q.addBindValue(session.sessionUuid); q.addBindValue(session.startedAt.toString(Qt::ISODate)); q.addBindValue(state); q.addBindValue(state); QVERIFY(q.exec());
              const auto now=QDateTime::currentDateTimeUtc(); AdifRecord r{{"CALL","K1ABC"},{"QSO_DATE",now.toString("yyyyMMdd")},{"TIME_ON",now.toString("hhmmss")},
                  {"BAND","20m"},{"MODE","SSB"},{"DXCC","291"},{"CONT","NA"},{"APP_DECOLOG_ACTIVATION_UUID",session.sessionUuid}};
              QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0); }
            QProcess app; auto env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","10000");
            app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show","contesteligibilityopenprobe","--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
            while (!output.contains("PROBE eligibilityOpen ready=1") && timer.elapsed()<12000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(100); output+=app.readAll(); }
            QVERIFY2(output.contains("PROBE eligibilityOpen ready=1"),output.constData());
            if (changed) { LogDatabase db; QVERIFY(db.open(path)); auto r=*db.record(1); r.set("COMMENT","changed elsewhere");
                QCOMPARE(db.updateQso(1,r).status,InsertResult::Status::Inserted); }
            QVERIFY(app.waitForFinished(15000)); output+=app.readAll(); QCOMPARE(app.exitCode(),0);
            QVERIFY2(output.contains(changed ? "PROBE eligibilityOpen opened=false stale=true" : "PROBE eligibilityOpen opened=true stale=false"),output.constData());
        }
    }


    void rttyEligibilityReviewOpensOnlyCurrentQso()
    {
        using namespace decolog::core;
        for (const bool changed : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const QString path=dir.filePath("test.sqlite");
            { LogDatabase db; QVERIFY(db.open(path)); Activation session; session.active=true; session.kind=Activation::Kind::Contest; session.contestId="CQ-WW-RTTY";
              session.startedAt=QDateTime::currentDateTimeUtc().addSecs(-60); session.sessionUuid="rtty-eligibility-fixture";
              const QString state=QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(session.toMap())).toJson(QJsonDocument::Compact));
              db.setSetting("activation.session",state); QSqlQuery q(db.connection()); q.prepare("INSERT INTO activation_run(uuid,started_at,initial_json,last_json) VALUES(?,?,?,?)");
              q.addBindValue(session.sessionUuid); q.addBindValue(session.startedAt.toString(Qt::ISODate)); q.addBindValue(state); q.addBindValue(state); QVERIFY(q.exec());
              const auto now=QDateTime::currentDateTimeUtc(); AdifRecord r{{"CALL","K1ABC"},{"QSO_DATE",now.toString("yyyyMMdd")},{"TIME_ON",now.toString("hhmmss")},
                  {"BAND","20m"},{"MODE","CW"},{"DXCC","291"},{"CONT","NA"},{"APP_DECOLOG_ACTIVATION_UUID",session.sessionUuid}};
              QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0); }
            QProcess app; auto env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","10000");
            app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show","contesteligibilityopenprobe","--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
            while (!output.contains("PROBE eligibilityOpen ready=1") && timer.elapsed()<12000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(100); output+=app.readAll(); }
            QVERIFY2(output.contains("PROBE eligibilityOpen ready=1"),output.constData());
            if (changed) { LogDatabase db; QVERIFY(db.open(path)); auto r=*db.record(1); r.set("COMMENT","changed elsewhere");
                QCOMPARE(db.updateQso(1,r).status,InsertResult::Status::Inserted); }
            QVERIFY(app.waitForFinished(15000)); output+=app.readAll(); QCOMPARE(app.exitCode(),0);
            QVERIFY2(output.contains(changed ? "PROBE eligibilityOpen opened=false stale=true" : "PROBE eligibilityOpen opened=true stale=false"),output.constData());
        }
    }



    void ariDuplicateReviewUsesActualDesktopController_data()
    {
        QTest::addColumn<bool>("conflict"); QTest::newRow("matching") << false; QTest::newRow("conflicting") << true;
    }
    void ariDuplicateReviewUsesActualDesktopController()
    {
        using namespace decolog::core; QFETCH(bool,conflict); QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("ui/language","en"); s.sync(); }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); Activation session;
          session.active=true; session.kind=Activation::Kind::Contest; session.contestId="ARI-40-80";
          session.startedAt=QDateTime::currentDateTimeUtc().addSecs(-60); session.sessionUuid="fixture-session";
          const QString state=QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(session.toMap())).toJson(QJsonDocument::Compact));
          db.setSetting("activation.session",state); QSqlQuery q(db.connection());
          q.prepare("INSERT INTO activation_run(uuid,started_at,initial_json,last_json) VALUES(?,?,?,?)");
          q.addBindValue(session.sessionUuid); q.addBindValue(session.startedAt.toString(Qt::ISODate)); q.addBindValue(state); q.addBindValue(state); QVERIFY(q.exec());
          const auto now=QDateTime::currentDateTimeUtc();
          AdifRecord a{{"CALL","IK2ABC"},{"QSO_DATE",now.toString("yyyyMMdd")},{"TIME_ON","1200"},{"BAND","40m"},{"MODE","CW"},
                       {"DXCC","248"},{"SRX_STRING","MI"},{"APP_DECOLOG_ACTIVATION_UUID",session.sessionUuid}};
          AdifRecord b=a; b.set("TIME_ON","1201"); b.set("MODE","CW-R"); b.set("SRX_STRING",conflict?"RM":"MI");
          QVERIFY(db.insertQso(a,"fixture",{},true,0,false).id>0); QVERIFY(db.insertQso(b,"fixture",{},true,0,false).id>0); }
        QByteArray output; QVERIFY2(launch(dir,"contestduplicateprobe",output,5000),output.constData());
        QVERIFY2(output.contains(conflict ? "PROBE duplicateReview count=1 visible=true" : "PROBE duplicateReview count=0 visible=false"),output.constData());
        QVERIFY2(output.contains(conflict ? "PROBE duplicateSubmit score=0" : "PROBE duplicateSubmit score=3"),output.constData());
        if (conflict) {
            QVERIFY2(output.contains("IK2ABC 40m CW #1/#2 (MI/RM)"),output.constData());
            QByteArray opened; QVERIFY2(launch(dir,"contestduplicateopenprobe",opened,5000),opened.constData());
            QVERIFY2(opened.contains("PROBE duplicateOpen first=true") && opened.contains("PROBE duplicateOpen second=true") && !opened.contains("TypeError"),opened.constData());
        }
        if (!conflict) {
            auto env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","8500");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP), {"--software-renderer","--settings",dir.filePath("settings"),"--db",dir.filePath("test.sqlite"),"--port","0","--show","contestexternalprobe","--grab",dir.filePath("external.png")});
            QVERIFY(app.waitForStarted(10000)); QByteArray trace; QElapsedTimer timer; timer.start();
            while (!trace.contains("PROBE contestExternal ready") && timer.elapsed()<10000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(100); trace+=app.readAll(); }
            QVERIFY2(trace.contains("PROBE duplicateReview count=0 visible=false") && trace.contains("PROBE contestExternal ready"),trace.constData());
            { LogDatabase external; QVERIFY(external.open(dir.filePath("test.sqlite"))); auto item=external.record(2); QVERIFY(item); item->set("SRX_STRING","RM"); QVERIFY(external.updateQso(2,*item).status==InsertResult::Status::Inserted); }
            QVERIFY(app.waitForFinished(20000)); trace+=app.readAll();
            QVERIFY2(app.exitStatus()==QProcess::NormalExit && app.exitCode()==0 && trace.contains("PROBE duplicateReview count=1 visible=true") && !trace.contains("TypeError"),trace.constData());
        }
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(2));
    }
    void manualSharedSerialCollisionThroughController()
    {
        using namespace decolog::core; QFETCH(bool,collision); QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("ui/language","en"); s.sync(); }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); Activation session;
          session.active=true; session.kind=Activation::Kind::Contest; session.contestId="TEST"; session.serialEnabled=true;
          session.sharedSerial=true; session.nextSerial=1; session.startedAt=QDateTime::currentDateTimeUtc().addSecs(-60); session.sessionUuid="fixture-session";
          const QString state=QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(session.toMap())).toJson(QJsonDocument::Compact));
          db.setSetting("activation.session",state); QSqlQuery q(db.connection());
          q.prepare("INSERT INTO activation_run(uuid,started_at,initial_json,last_json) VALUES(?,?,?,?)");
          q.addBindValue(session.sessionUuid); q.addBindValue(session.startedAt.toString(Qt::ISODate)); q.addBindValue(state); q.addBindValue(state); QVERIFY(q.exec());
          AdifRecord old{{"CALL","K1AAA"},{"QSO_DATE","20261130"},{"TIME_ON","1159"},{"BAND","20m"},{"MODE","CW"},
                         {"STX",collision?"1":"77"},{"APP_DECOLOG_ACTIVATION_UUID",session.sessionUuid}};
          QVERIFY(db.insertQso(old,"fixture",{},true,0,false).id>0); }
        QByteArray output; QVERIFY2(launch(dir,"manualserialcollisionprobe",output,9000),output.constData());
        QVERIFY2(output.contains(collision ? "PROBE manual serial conflict Contest serial 1 is already used" : "PROBE manual serial conflict \n"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(collision?1:2));
    }
    void exhaustedSharedSerialRejectsManualQso()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QByteArray output;
        QVERIFY2(launch(dir,"apisharedserialmaxprobe",output,4000),output.constData());
        QVERIFY2((output.contains("PROBE serial exhausted start= manual=Contest serial unavailable or exhausted; QSO not saved.") ||
                  output.contains("PROBE serial exhausted start= manual=Progressivo contest non disponibile o esaurito; QSO non salvato.")) && !output.contains("TypeError"),output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }

    void importPreviewCanCancelAndRestart()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const auto path=dir.filePath("source.adi"); QFile input(path);
        QVERIFY(input.open(QIODevice::WriteOnly)); input.write("<CALL:5>K1OLD<QSO_DATE:8>20261101<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW<EOR>\n"); input.close();
        QByteArray output; QVERIFY2(launch(dir,"importcancelbusyprobe:"+path,output,7000),output.constData());
        QVERIFY2(output.contains("PROBE importcancel busy=true cleared=true") && output.count("PROBE importsnapshot ready")==1 && !output.contains("TypeError"),output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(1));
    }
    void importReportsOriginAfterReplacementDuringBatches()
    {
#ifndef Q_OS_UNIX
        QSKIP("Open-file replacement fixture requires Unix rename semantics");
#else
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","en"); settings.sync(); }
        const QString path=dir.filePath("test.sqlite"), clone=dir.filePath("clone.sqlite"), original=dir.filePath("original.sqlite"), source=dir.filePath("source.adi");
        { LogDatabase db; QVERIFY(db.open(path)); QSqlQuery q(db.connection()); q.prepare("VACUUM INTO ?"); q.addBindValue(clone); QVERIFY2(q.exec(),qPrintable(q.lastError().text())); }
        QFile input(source); QVERIFY(input.open(QIODevice::WriteOnly));
        for (int i=0;i<30000;++i) { const QByteArray call=QByteArray("K")+QByteArray::number(i)+"ABC"; input.write("<CALL:"+QByteArray::number(call.size())+">"+call+"<QSO_DATE:8>20261101<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW<EOR>\n"); }
        input.close();
        auto env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software"); env.insert("DECODXLOG_TEST_SILENT","1");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","30000"); QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show","importoriginalertprobe:"+source,"--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE importorigin progress=") && timer.elapsed()<25000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(200); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE importorigin progress="),output.constData()); QVERIFY(QFile::rename(path,original)); QVERIFY(QFile::rename(clone,path));
        QVERIFY(app.waitForFinished(40000)); output+=app.readAll(); QVERIFY2(app.exitStatus()==QProcess::NormalExit && app.exitCode()==0,output.constData());
        QVERIFY2(output.contains("Import finished on a different or replaced log:") && output.contains(path.toUtf8()) && output.contains("QSO saved"),output.constData());
        const auto saved=QRegularExpression(QStringLiteral("(\\d+) QSO saved")).match(QString::fromUtf8(output));
        QVERIFY(saved.hasMatch()); QVERIFY(saved.captured(1).toInt()>0 && saved.captured(1).toInt()<30000);
#endif
    }
    void importPreviewRejectsReplacedLogFile()
    {
#ifndef Q_OS_UNIX
        QSKIP("Open-file replacement fixture requires Unix rename semantics");
#else
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("test.sqlite"), clone=dir.filePath("clone.sqlite"), original=dir.filePath("original.sqlite"), source=dir.filePath("source.adi");
        { LogDatabase db; QVERIFY(db.open(path)); QSqlQuery q(db.connection()); q.prepare("VACUUM INTO ?"); q.addBindValue(clone); QVERIFY2(q.exec(),qPrintable(q.lastError().text())); }
        QFile input(source); QVERIFY(input.open(QIODevice::WriteOnly)); input.write("<CALL:5>K1OLD<QSO_DATE:8>20261101<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW<EOR>\n"); input.close();
        auto env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software"); env.insert("DECODXLOG_TEST_SILENT","1");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","7000"); QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show","importsnapshotprobe:"+source,"--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE importsnapshot ready") && timer.elapsed()<10000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(200); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE importsnapshot ready"),output.constData());
        QVERIFY(QFile::rename(path,original)); QVERIFY(QFile::rename(clone,path));
        QVERIFY(app.waitForFinished(20000)); output+=app.readAll(); QVERIFY2(app.exitStatus()==QProcess::NormalExit && app.exitCode()==0,output.constData());
        LogDatabase db; QVERIFY(db.open(path)); QCOMPARE(db.qsoCount(),qint64(0));
#endif
    }
    void importPreviewRejectsSameConnectionChange()
    {
        using namespace decolog::core;
        for (const bool changed : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const QString path=dir.filePath("source.adi");
            QFile input(path); QVERIFY(input.open(QIODevice::WriteOnly)); input.write("<CALL:5>K1OLD<QSO_DATE:8>20261101<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW<EOR>\n"); input.close();
            QByteArray output; QVERIFY2(launch(dir,(changed?"importsameconnectionprobe:":"importsnapshotprobe:")+path,output,7000),output.constData());
            QVERIFY2(output.contains("PROBE importsnapshot ready"),output.constData());
            if (changed) QVERIFY2(output.contains("PROBE sameconnection settings="),output.constData());
            LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),changed?qint64(0):qint64(1));
        }
    }
    void importPreviewRejectsExternalLogChange()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const auto path=dir.filePath("source.adi"); QFile input(path); QVERIFY(input.open(QIODevice::WriteOnly));
        input.write("<CALL:5>K1OLD<QSO_DATE:8>20261101<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW<EOR>\n"); input.close();
        auto env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","7000"); QProcess app;
        app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",dir.filePath("test.sqlite"),"--port","0","--show","importsnapshotprobe:"+path,"--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE importsnapshot ready") && timer.elapsed()<10000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(200); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE importsnapshot ready"),output.constData());
        { LogDatabase external; QVERIFY(external.open(dir.filePath("test.sqlite")));
          QVERIFY(external.insertQso(AdifRecord{{"CALL","K2EXT"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"external",{},true,0,false).id>0); }
        QVERIFY(app.waitForFinished(20000)); output+=app.readAll(); QVERIFY2(app.exitStatus()==QProcess::NormalExit && app.exitCode()==0,output.constData());
        LogDatabase verify; QVERIFY(verify.open(dir.filePath("test.sqlite"))); QCOMPARE(verify.qsoCount(),qint64(1));
        const auto ids=verify.latestIds({},10); QCOMPARE(ids.size(),1); const auto record=verify.record(ids.first()); QVERIFY(record); QCOMPARE(record->value("CALL"),QString("K2EXT"));
    }
    void importPreviewLongFieldListRemainsScrollable()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const QString path=dir.filePath("many.adi");
        QFile input(path); QVERIFY(input.open(QIODevice::WriteOnly)); QByteArray data="<CALL:5>K1AAA<QSO_DATE:8>20261101<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW";
        for (int i=0;i<150;++i) data += QString("<APP_VENDOR_FIELD_%1:1>X").arg(i,3,10,QLatin1Char('0')).toUtf8();
        data += "<APP_EQSL_QSL_RCVD:1>Y<EOR>\n"; input.write(data); input.close();
        QByteArray output; QVERIFY2(launch(dir,"importlongprobe:"+path,output,4000),output.constData());
        QVERIFY2(output.contains("PROBE importlong scroll=true bottom=true buttons=true last=true") && !output.contains("TypeError"),output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void importPreviewExplainsProgramFieldMappings()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("mapping.adi"); QFile input(path); QVERIFY(input.open(QIODevice::WriteOnly));
        input.write("<CALL:5>K1AAA<QSO_DATE:8>20261101<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW<APP_QRZLOG_STATUS:1>C<APP_QRZLOG_QSLDATE:8>20261102<APP_EQSL_QSL_RCVD:1>Y<EOR>\n"
                    "<CALL:5>K1BBB<QSO_DATE:8>20261101<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW<APP_EQSL_QSL_RCVD:1>Y<EQSL_QSL_RCVD:1>N<EOR>\n"); input.close();
        QByteArray output; QVERIFY2(launch(dir,"importsnapshotprobe:"+path,output,7000),output.constData());
        QVERIFY2(output.contains("\"qslRecords\":2") && output.contains("\"mappedFields\"") && output.contains("APP_QRZLOG_STATUS -> QRZCOM_QSO_DOWNLOAD_STATUS: 1") && output.contains("APP_QRZLOG_QSLDATE -> QRZCOM_QSO_DOWNLOAD_DATE: 1") && output.contains("APP_EQSL_QSL_RCVD -> EQSL_QSL_RCVD: 1"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(2));
        const auto first=db.latestIds("K1AAA",1); const auto second=db.latestIds("K1BBB",1); QCOMPARE(first.size(),1); QCOMPARE(second.size(),1);
        QMap<QString,QslState> firstStates,secondStates; for (const auto& state:db.qslStatus(first.first())) firstStates.insert(state.service,state); for (const auto& state:db.qslStatus(second.first())) secondStates.insert(state.service,state);
        QCOMPARE(firstStates.value("qrz").rcvd,QString("Y")); QCOMPARE(firstStates.value("eqsl").rcvd,QString("Y")); QCOMPARE(secondStates.value("eqsl").rcvd,QString("N"));
    }
    void importPreviewReportsAndPreservesProprietaryFields()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("proprietary.adi"); QFile input(path); QVERIFY(input.open(QIODevice::WriteOnly));
        input.write("<CALL:5>K1ABC<QSO_DATE:8>20261101<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW<APP_VENDOR_NOTE:6>secret<EOR>\n"); input.close();
        QByteArray output; QVERIFY2(launch(dir,"importsnapshotprobe:"+path,output,7000),output.constData());
        QVERIFY2(output.contains("\"extraFields\":[\"APP_VENDOR_NOTE\"]"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto ids=db.latestIds({},10); QCOMPARE(ids.size(),1);
        const auto record=db.record(ids.first()); QVERIFY(record); QCOMPARE(record->value("APP_VENDOR_NOTE"),QString("secret"));
    }
    void importPreviewUsesAllExistingDuplicateKeys()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          for (const QString &time:QStringList{"120000","120200"}) QVERIFY(db.insertQso(AdifRecord{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON",time},{"BAND","20m"},{"MODE","CW"}},"fixture",{},true,0,false).id>0); }
        const QString path=dir.filePath("duplicate.adi"); QFile input(path); QVERIFY(input.open(QIODevice::WriteOnly));
        input.write("<CALL:5>K1ABC<QSO_DATE:8>20261101<TIME_ON:6>120400<BAND:3>20m<MODE:2>CW<EOR>\n"); input.close();
        QByteArray output; QVERIFY2(launch(dir,"importsnapshotprobe:"+path,output,7000),output.constData());
        QVERIFY2(output.contains("\"estimatedDuplicates\":1") && output.contains("\"estimatedInserted\":0") && !output.contains("TypeError"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(2));
    }
    void importUsesReviewedSnapshotWhenSourceChanges_data()
    {
        QTest::addColumn<bool>("removeSource"); QTest::addColumn<bool>("cancel"); QTest::newRow("modified") << false << false; QTest::newRow("removed") << true << false; QTest::newRow("cancelled") << false << true;
    }
    void importUsesReviewedSnapshotWhenSourceChanges()
    {
        QFETCH(bool,removeSource); QFETCH(bool,cancel);
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const QString path=dir.filePath("source.adi");
        QFile input(path); QVERIFY(input.open(QIODevice::WriteOnly)); input.write("<CALL:5>K1OLD<QSO_DATE:8>20261101<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW<EOR>\n"); input.close();
        auto env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","7000");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",dir.filePath("test.sqlite"),"--port","0","--show",(cancel ? "importcancelprobe:" : "importsnapshotprobe:")+path,"--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE importsnapshot ready") && timer.elapsed()<10000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(200); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE importsnapshot ready"),output.constData());
        if (removeSource) QVERIFY(input.remove()); else { QVERIFY(input.open(QIODevice::WriteOnly|QIODevice::Truncate)); input.write("<CALL:5>K1NEW<QSO_DATE:8>20261101<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW<EOR>\n"); input.close(); }
        QVERIFY(app.waitForFinished(20000)); output+=app.readAll(); QVERIFY2(app.exitStatus()==QProcess::NormalExit && app.exitCode()==0,output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(cancel ? 0 : 1)); if (cancel) return;
        const auto ids=db.latestIds({},10); QCOMPARE(ids.size(),1); const auto record=db.record(ids.first()); QVERIFY(record); QCOMPARE(record->value("CALL"),QString("K1OLD"));
    }
    void selectedContestFindingsInActualApp()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QByteArray a="Contest: 2024 CQ WORLD WIDE CW DX CONTEST\nCall: K1ABC\n****** Not In Log ******\n14020 CW 2024-11-23 1201 K1ABC 05 DL1AAA 14\nunknown line\n****** Incorrect Call ******\n7020 CW 2024-11-23 1202 K1ABC 05 DL1BAD 14 incorrect call\n";
        const QByteArray b="Contest: 2025 CQ WORLD WIDE CW DX CONTEST\nCall: K2ABC\n****** Incorrect Call ******\n7020 CW 2025-11-22 1202 K2ABC 05 DL2BAD 14 correct DL2GOOD\n";
        QFile fa(dir.filePath("a.rpt")), fb(dir.filePath("b.rpt")); QVERIFY(fa.open(QIODevice::WriteOnly)); QCOMPARE(fa.write(a),a.size()); fa.close(); QVERIFY(fb.open(QIODevice::WriteOnly)); QCOMPARE(fb.write(b),b.size()); fb.close();
        QByteArray output; QVERIFY2(launch(dir,"contestfindingsprobe:"+dir.path(),output,4500),output.constData());
        QVERIFY2(output.contains("PROBE contestFindings nilA=1 callA=1 callB=1 unknownA=1 error=") && !output.contains("TypeError"),output.constData());
        QByteArray stale; QVERIFY2(launch(dir,"contestfindingsstaleprobe:"+dir.path(),stale,4500),stale.constData());
        QVERIFY2(stale.contains("PROBE contestFindings stale=true") && !stale.contains("TypeError"),stale.constData());
        QVERIFY(fa.open(QIODevice::ReadOnly)); QCOMPARE(fa.readAll(),a); QVERIFY(fb.open(QIODevice::ReadOnly)); QCOMPARE(fb.readAll(),b);
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void contestAudioControlsUseVirtualInputWhenConfigured()
    {
        if (qEnvironmentVariable("DECOLOG_TEST_LOOPBACK") != QLatin1String("BlackHole 2ch")) QSKIP("Set DECOLOG_TEST_LOOPBACK=BlackHole 2ch");
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QByteArray output;
        QVERIFY2(launch(dir,QStringLiteral("contestaudioprobe:")+dir.path(),output,5000),output.constData());
        QVERIFY2(output.contains("PROBE contestAudio started=true dialog=true") && output.contains("PROBE contestAudio stopped=true") &&
                 !output.contains("TypeError"),output.constData());
        const auto recordings=QDir(dir.path()).entryInfoList({"contest-audio-*.wav"},QDir::Files);
        QCOMPARE(recordings.size(),1); QVERIFY(recordings.first().size()>44);
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void contestAudioPlaybackControlsWhenConfigured()
    {
        if (qEnvironmentVariable("DECOLOG_TEST_LOOPBACK") != QLatin1String("BlackHole 2ch")) QSKIP("Set DECOLOG_TEST_LOOPBACK=BlackHole 2ch");
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        decolog::core::ContestAudioFile writer; const auto start=QDateTime::fromString("2026-11-23T12:00:00Z",Qt::ISODate);
        QVERIFY(writer.start(dir.path(),192000,start,48000)); QCOMPARE(writer.append(QByteArray(192000,'a')).written,qint64(192000));
        QString path; QVERIFY(writer.finish(&path)); QByteArray output;
        QVERIFY2(launch(dir,QStringLiteral("contestaudioplayprobe:")+path,output,5000),output.constData());
        QVERIFY2(output.contains("PROBE contestPlayback playing=true qso=K1ABC") && output.contains("PROBE contestPlayback stopped=true") && output.contains("PROBE contestSeek advanced=true rewound=true") &&
                 !output.contains("TypeError"),output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void contestAudioRecoversPartialThroughApp()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        decolog::core::ContestAudioFile writer; QVERIFY(writer.start(dir.path(),64,QDateTime::currentDateTimeUtc()));
        QCOMPARE(writer.append(QByteArray::fromHex("01020304")).written,qint64(4)); const QString partial=writer.partialPath(); writer.abandon();
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("contestaudiorecoverprobe:")+partial,output,4000),output.constData());
        QVERIFY2(output.contains("PROBE contestRecover success=true") && !output.contains("TypeError"),output.constData());
        QVERIFY(!QFile::exists(partial)); QFile wav(partial.left(partial.size()-5)); QVERIFY(wav.open(QIODevice::ReadOnly));
        QCOMPARE(wav.readAll().mid(44),QByteArray::fromHex("01020304"));
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void contestAudioFindsRecordingThroughApp()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        decolog::core::ContestAudioFile writer; const auto start=QDateTime::fromString("2026-11-23T12:00:00Z",Qt::ISODate);
        QVERIFY(writer.start(dir.path(),64000,start)); QCOMPARE(writer.append(QByteArray(64000,'x')).written,qint64(64000));
        QString path; QVERIFY(writer.finish(&path)); QByteArray output;
        QVERIFY2(launch(dir,QStringLiteral("contestaudiofindprobe:")+dir.path(),output,4000),output.constData());
        QVERIFY2(output.contains("PROBE contestFind count=1 selected=true") && !output.contains("TypeError"),output.constData());
        QVERIFY(QFile::exists(path)); decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void contestAudioRemembersFolderAndFindsAfterRestart()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        decolog::core::ContestAudioFile writer; const auto start=QDateTime::fromString("2026-11-23T12:00:00Z",Qt::ISODate);
        QVERIFY(writer.start(dir.path(),64000,start)); QCOMPARE(writer.append(QByteArray(64000,'x')).written,qint64(64000));
        QString path; QVERIFY(writer.finish(&path)); QByteArray first,second;
        QVERIFY2(launch(dir,QStringLiteral("contestaudiofindprobe:")+dir.path(),first,4000),first.constData());
        QVERIFY2(first.contains("PROBE contestFind count=1 selected=true"),first.constData());
        QVERIFY2(launch(dir,QStringLiteral("contestaudiorestoreprobe"),second,4000),second.constData());
        QVERIFY2(second.contains("PROBE contestAudio restored=true") && second.contains("PROBE contestFind count=1 selected=true") && !second.contains("TypeError"),second.constData());
        QVERIFY(QFile::exists(path)); decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void contestAudioRepeatsStaleSearchForNewQso()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        decolog::core::ContestAudioFile writer; const auto start=QDateTime::fromString("2026-11-23T12:00:00Z",Qt::ISODate);
        QVERIFY(writer.start(dir.path(),64000,start)); QCOMPARE(writer.append(QByteArray(64000,'x')).written,qint64(64000));
        QString path; QVERIFY(writer.finish(&path)); QByteArray output;
        QVERIFY2(launch(dir,QStringLiteral("contestaudiostaleprobe:")+dir.path(),output,4000),output.constData());
        QVERIFY2(output.contains("PROBE contestFind count=1 selected=true qso=2026-11-23T12:00:00.500Z") && !output.contains("TypeError"),output.constData());
        QVERIFY(QFile::exists(path));
    }
    void contestAudioDevicesSurviveAppRestartWhenConfigured()
    {
        if (qEnvironmentVariable("DECOLOG_TEST_LOOPBACK") != QLatin1String("BlackHole 2ch")) QSKIP("Set DECOLOG_TEST_LOOPBACK=BlackHole 2ch");
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QByteArray capture,playback,restored;
        QVERIFY2(launch(dir,QStringLiteral("contestaudioprobe:")+dir.path(),capture,4000),capture.constData());
        QVERIFY2(capture.contains("PROBE contestAudio started=true"),capture.constData());
        decolog::core::ContestAudioFile writer; const auto start=QDateTime::fromString("2026-11-23T12:00:00Z",Qt::ISODate);
        QVERIFY(writer.start(dir.path(),64000,start)); QCOMPARE(writer.append(QByteArray(64000,'x')).written,qint64(64000));
        QString path; QVERIFY(writer.finish(&path));
        QVERIFY2(launch(dir,QStringLiteral("contestaudioplayprobe:")+path,playback,4000),playback.constData());
        QVERIFY2(playback.contains("PROBE contestPlayback playing=true"),playback.constData());
        QVERIFY2(launch(dir,QStringLiteral("contestaudiodevicesprobe"),restored,3000),restored.constData());
        QVERIFY2(restored.contains("PROBE contestDevices input=BlackHole 2ch output=BlackHole 2ch") && !restored.contains("TypeError"),restored.constData());
    }
    void contestAudioDiscoversAndRecoversPartialThroughApp()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        decolog::core::ContestAudioFile writer; QVERIFY(writer.start(dir.path(),64,QDateTime::currentDateTimeUtc()));
        QCOMPARE(writer.append(QByteArray::fromHex("01020304")).written,qint64(4)); const QString partial=writer.partialPath(); writer.abandon();
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("contestaudiopartialsprobe:")+dir.path(),output,4000),output.constData());
        QVERIFY2(output.contains("PROBE contestPartials count=1 recovered=true") && !output.contains("TypeError"),output.constData());
        QVERIFY(!QFile::exists(partial)); QFile wav(partial.left(partial.size()-5)); QVERIFY(wav.open(QIODevice::ReadOnly));
        QCOMPARE(wav.readAll().mid(44),QByteArray::fromHex("01020304"));
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void contestGoalsPersistAcrossActualAppRestart()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QByteArray saved,loaded;
        QVERIFY2(launch(dir,"contestsavegoalsprobe",saved,4500),saved.constData());
        QVERIFY2(saved.contains("PROBE savedContestGoals saved=true a=5 b=1") && !saved.contains("TypeError"),saved.constData());
        QVERIFY2(launch(dir,"contestloadgoalsprobe",loaded,4500),loaded.constData());
        QVERIFY2(loaded.contains("PROBE savedContestGoals saved=false a=5 b=1") && !loaded.contains("TypeError"),loaded.constData());
        QByteArray removed,empty;
        QVERIFY2(launch(dir,"contestremovegoalsprobe",removed,4500),removed.constData());
        QVERIFY2(removed.contains("PROBE savedContestGoals saved=false a=0 b=0 removed=true") && !removed.contains("TypeError"),removed.constData());
        QVERIFY2(launch(dir,"contestloadgoalsprobe",empty,4500),empty.constData());
        QVERIFY2(empty.contains("PROBE savedContestGoals saved=false a=0 b=0 removed=false") && !empty.contains("TypeError"),empty.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void contestComparisonShowsTwoPeriodsInActualApp()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const auto log=dir.filePath("test.sqlite");
        { decolog::core::LogDatabase db; QVERIFY(db.open(log));
          for (const auto &date:QStringList{"20241123","20241123","20251122"})
            QVERIFY(db.insertQso(decolog::core::AdifRecord{{"CALL","K1ABC"},{"QSO_DATE",date},{"TIME_ON","120000"},
                {"BAND","20m"},{"MODE","CW"},{"CONTEST_ID","CQ-WW-CW"},{"OPERATOR","K1OP"}},"fixture",{},true,0,false).id>0); }
        QByteArray output; QVERIFY2(launch(dir,"contestcomparisonprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE contestComparison a=2 b=1 rows=5 error=") && output.contains("PROBE contestDay Day 1 · A 2024-11-23 · B 2025-11-22 a=2 b=1") &&
                 output.contains("PROBE contestGoals a=2/5:40:3 b=1/1:100:0") && output.contains("PROBE contestGoals edge=true") && !output.contains("TypeError"),output.constData());
        QByteArray stale; QVERIFY2(launch(dir,"contestcomparisonstaleprobe",stale,4500),stale.constData());
        QVERIFY2(stale.contains("PROBE contestComparison stale=true") && !stale.contains("TypeError"),stale.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(log)); QCOMPARE(db.qsoCount(),qint64(3));
    }
    void contestReportFindsCandidateInActualApp()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const auto log=dir.filePath("test.sqlite");
        { decolog::core::LogDatabase db; QVERIFY(db.open(log));
          QVERIFY(db.insertQso(decolog::core::AdifRecord{{"CALL","DL1ABC"},{"QSO_DATE","20241123"},{"TIME_ON","120145"},
            {"BAND","20m"},{"MODE","CW"},{"STATION_CALLSIGN","K1ABC"}},"fixture",{},true).id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET qso_datetime_on='2024-11-23T13:01:45+01:00'")); }
        const QString path=dir.filePath("report.rpt"); QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("Contest: 2024 CQ WORLD WIDE CW DX CONTEST\nCall: K1ABC\n****** Not In Log ******\n14020 CW 2024-11-23 1201 K1ABC 05 DL1ABC 14\n"); file.close();
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("cqwwopenprobe:")+path,output,5000),output.constData());
        QVERIFY2(output.contains("PROBE lcr candidates 1 ") && output.contains("PROBE lcr opened true") && !output.contains("TypeError"),output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(log)); QCOMPARE(db.qsoCount(),qint64(1));
    }
    void contestReportFindsCorrectedCallInActualApp()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const auto log=dir.filePath("test.sqlite");
        { decolog::core::LogDatabase db; QVERIFY(db.open(log));
          QVERIFY(db.insertQso(decolog::core::AdifRecord{{"CALL","DL1GOOD"},{"QSO_DATE","20241123"},{"TIME_ON","120145"},
            {"BAND","20m"},{"MODE","CW"},{"STATION_CALLSIGN","K1ABC"}},"fixture",{},true).id>0); }
        const QString path=dir.filePath("report.rpt"); QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("Contest: 2024 CQ WORLD WIDE CW DX CONTEST\nCall: K1ABC\n****** Incorrect Call ******\n14020 CW 2024-11-23 1201 K1ABC 05 DL1BAD 14 correct DL1GOOD\n"); file.close();
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("cqwwopenprobe:")+path,output,5000),output.constData());
        QVERIFY2(output.contains("PROBE lcr candidates 1 ") && output.contains("PROBE lcr basis corrected call DL1GOOD") &&
                 output.contains("PROBE lcr opened true") && !output.contains("TypeError"),output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(log)); QCOMPARE(db.qsoCount(),qint64(1));
    }
    void contestReportWidensTimeWindowInActualApp()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const auto log=dir.filePath("test.sqlite");
        { decolog::core::LogDatabase db; QVERIFY(db.open(log));
          QVERIFY(db.insertQso(decolog::core::AdifRecord{{"CALL","DL1ABC"},{"QSO_DATE","20241123"},{"TIME_ON","120059"},
            {"BAND","20m"},{"MODE","CW"}},"fixture",{},true).id>0); }
        const QString path=dir.filePath("report.rpt"); QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("Contest: 2024 CQ WORLD WIDE CW DX CONTEST\nCall: K1ABC\n****** Not In Log ******\n14020 CW 2024-11-23 1201 K1ABC 05 DL1ABC 14\n"); file.close();
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("cqwwwindowprobe:")+path,output,5000),output.constData());
        QVERIFY2(output.contains("PROBE lcr exact 0") && output.contains("PROBE lcr window 1 count 1") &&
                 output.contains("PROBE lcr opened true") && !output.contains("TypeError"),output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(log)); QCOMPARE(db.qsoCount(),qint64(1));
    }
    void contestReportShowsExactMinuteBeforeTruncatedEarlierCandidates()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const auto log=dir.filePath("test.sqlite");
        { decolog::core::LogDatabase db; QVERIFY(db.open(log));
          for (int i=0;i<6;++i) QVERIFY(db.insertQso(decolog::core::AdifRecord{{"CALL","DL1ABC"},{"QSO_DATE","20241123"},
            {"TIME_ON",QString("1200%1").arg(i,2,10,QLatin1Char('0'))},{"BAND","20m"},{"MODE","CW"}},"fixture",{},true,0,false).id>0);
          QVERIFY(db.insertQso(decolog::core::AdifRecord{{"CALL","DL1ABC"},{"QSO_DATE","20241123"},{"TIME_ON","120130"},
            {"BAND","20m"},{"MODE","CW"}},"fixture",{},true,0,false).id>0); }
        const QString path=dir.filePath("report.rpt"); QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("Contest: 2024 CQ WORLD WIDE CW DX CONTEST\nCall: K1ABC\n****** Not In Log ******\n14020 CW 2024-11-23 1201 K1ABC 05 DL1ABC 14\n"); file.close();
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("cqwwwindowprobe:")+path,output,5000),output.constData());
        QVERIFY2(output.contains("PROBE lcr exact 1") && output.contains("PROBE lcr window 1 count 5") &&
                 output.contains("PROBE lcr closest 2024-11-23T12:01:30Z truncated true") && output.contains("PROBE lcr opened true") &&
                 !output.contains("TypeError"),output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(log)); QCOMPARE(db.qsoCount(),qint64(7));
    }
    void contestReportHistoryExportsOriginalBytes()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const auto log=dir.filePath("test.sqlite");
        const QByteArray source="Contest: 2024 CQ WORLD WIDE CW DX CONTEST\r\nCall: K1ABC\r\n****** Not In Log ******\r\nunknown row\r\n";
        { decolog::core::LogDatabase db; QVERIFY(db.open(log)); QString error; QVERIFY2(db.archiveContestReport(source,"source.rpt",&error)>0,qPrintable(error)); }
        const QString outputPath=dir.filePath("exported.rpt"); QByteArray output;
        QVERIFY2(launch(dir,QStringLiteral("cqwwexportprobe:")+outputPath,output,5000),output.constData());
        QVERIFY2(output.contains("PROBE lcr exported true") && !output.contains("TypeError"),output.constData());
        QFile file(outputPath); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(),source);
        decolog::core::LogDatabase db; QVERIFY(db.open(log)); QCOMPARE(db.qsoCount(),qint64(0)); QCOMPARE(db.contestReports().size(),1);
    }
    void contestReportHistoryReopensAfterRestart()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const auto log=dir.filePath("test.sqlite");
        const QByteArray source="Contest: 2024 CQ WORLD WIDE CW DX CONTEST\nCall: K1ABC\n****** Not In Log ******\n"
            "14020 CW 2024-11-23 1201 K1ABC 05 DL1ABC 14\nunknown row\n";
        { decolog::core::LogDatabase db; QVERIFY(db.open(log)); QString error; QVERIFY2(db.archiveContestReport(source,"source.rpt",&error)>0,qPrintable(error)); }
        QByteArray output; QVERIFY2(launch(dir,"cqwwhistoryprobe",output,5000),output.constData());
        QVERIFY2(output.contains("PROBE lcr history 1 ") && output.contains("PROBE lcr reopened 1 1 ") && !output.contains("TypeError"),output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(log)); const auto reports=db.contestReports(); QCOMPARE(reports.size(),1);
        QCOMPARE(db.contestReportBytes(reports.first().id),source); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void contestReportArchiveSavesReviewedCopy()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("report.rpt"); QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray source="Contest: 2024 CQ WORLD WIDE CW DX CONTEST\nCall: K1ABC\n****** Not In Log ******\nunknown row\n";
        QCOMPARE(file.write(source),source.size()); file.close(); QByteArray output;
        QVERIFY2(launch(dir,QStringLiteral("cqwwarchiveprobe:")+path,output,5000),output.constData());
        QVERIFY2(output.contains("PROBE lcr archive true") && !output.contains("TypeError"),output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto reports=db.contestReports();
        QCOMPARE(reports.size(),1); QCOMPARE(db.contestReportBytes(reports.first().id),source); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void contestReportReviewShowsRecognisedAndUnknownLines()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("report.rpt"); QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray source="Contest: 2024 CQ WORLD WIDE CW DX CONTEST\nCall: K1ABC\n"
            "****** Incorrect Call ******\n 14020 CW 2024-11-23 1201 K1ABC 05 DL1BAD 14 correct DL1GOOD\n"
            "unknown row\n****** Summary ******\nother text\n";
        QCOMPARE(file.write(source),source.size()); file.close();
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("cqwwreportprobe:")+path,output,4000),output.constData());
        QVERIFY2(output.contains("PROBE lcr ready 1 1 2 ") && !output.contains("TypeError"),output.constData());
        QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(),source);
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void callQueueDoesNotOverwriteCurrentQso()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        QByteArray output; QVERIFY2(launch(dir,"callqueueprobe",output,3500),output.constData());
        QVERIFY2(output.contains("PROBE callqueue blocked=true current=K1BUSY count=2 duplicate=true"),output.constData());
        QVERIFY2(output.contains("PROBE callqueue loaded=true current=DL1XYZ/P next=K1ABC qsos=0"),output.constData());
    }
    void qsoEditorShowsUnsupportedDerivedProvenance_data()
    {
        QTest::addColumn<bool>("hasTrace"); QTest::newRow("unsupported") << true; QTest::newRow("absent") << false;
    }
    void qsoEditorShowsUnsupportedDerivedProvenance()
    {
        using namespace decolog::core; QFETCH(bool,hasTrace); QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","en"); settings.sync(); }
        const QString trace=QStringLiteral("{\"version\":99,\"fields\":{\"APP_B\":{\"result\":\"10\"}}}");
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); AdifRecord row{{"CALL","K1ABC"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"APP_A","5"},{"APP_B","10"}};
          if (hasTrace) row.set("APP_DECOLOG_DERIVED_V1",trace); QVERIFY(db.insertQso(row,"fixture",{},true).id>0); }
        QByteArray output; QVERIFY2(launch(dir,"derivedunknownprobe",output,3000),output.constData());
        QVERIFY2(output.contains(hasTrace ? "PROBE derived unknown unknown warning=true review=false" : "PROBE derived unknown none warning=false review=false"),output.constData());
        if (hasTrace) QVERIFY2(output.contains("provenance cannot be checked"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto row=db.record(1); QVERIFY(row);
        QCOMPARE(row->value("APP_DECOLOG_DERIVED_V1"),hasTrace ? trace : QString()); QCOMPARE(row->value("APP_B"),QString("10"));
    }
    void qsoEditorWarnsOnMatchingButIncorrectDerivedTrace()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QString traceText;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          const QVariantList defs{QVariantMap{{"name","APP_A"},{"type","number"}},QVariantMap{{"name","APP_B"},{"type","number"},{"formula","{APP_A} * 2"}}};
          QVariantMap values{{"APP_A","5"}}; const auto computed=newqso::computeDerivedValues(defs,values,QLocale::c()); QVERIFY(computed.error.isEmpty());
          values.insert("APP_B",computed.values.value("APP_B")); auto trace=QJsonDocument::fromJson(newqso::makeDerivedTrace(defs,values,computed.values,QLocale::c()).toUtf8()).object();
          auto fields=trace.value("fields").toObject(), field=fields.value("APP_B").toObject(); field.insert("result","11"); fields.insert("APP_B",field); trace.insert("fields",fields);
          traceText=QString::fromUtf8(QJsonDocument(trace).toJson(QJsonDocument::Compact));
          AdifRecord record{{"CALL","K1DER"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},
                            {"APP_A","5"},{"APP_B","11"},{"APP_DECOLOG_DERIVED_V1",traceText}};
          QVERIFY(db.insertQso(record,"fixture",{},true).id>0); }
        QByteArray output; QVERIFY2(launch(dir,"derivedrestoreprobe",output,3000),output.constData());
        QVERIFY2(output.contains("PROBE derived restored stale true APP_B"),output.constData());
        const QString image=dir.filePath("preview.png"); QByteArray preview;
        QVERIFY2(launch(dir,"derivedpreviewprobe:"+image,preview,3000),preview.constData());
        QVERIFY2(preview.contains("PROBE derived visual preview true 1") && !preview.contains("TypeError"),preview.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto record=db.record(1); QVERIFY(record);
        QCOMPARE(record->value("APP_B"),QString("11")); QCOMPARE(record->value("APP_DECOLOG_DERIVED_V1"),traceText);
    }

    void qsoEditorWarnsWhenDerivedInputsChange()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QString originalTrace;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          const QVariantList defs{QVariantMap{{"name","APP_A"},{"type","number"}},QVariantMap{{"name","APP_B"},{"type","number"},{"formula","{APP_A} * 2"}},QVariantMap{{"name","APP_C"},{"type","number"},{"formula","{APP_B} + 1"}}};
          QVariantMap values{{"APP_A","5"}}; const auto computed=newqso::computeDerivedValues(defs,values,QLocale::c()); QVERIFY(computed.error.isEmpty());
          for (auto it=computed.values.cbegin();it!=computed.values.cend();++it) values.insert(it.key(),it.value());
          originalTrace=newqso::makeDerivedTrace(defs,values,computed.values,QLocale::c()); QVERIFY(!originalTrace.isEmpty());
          AdifRecord record{{"CALL","K1DER"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
          for (auto it=values.cbegin();it!=values.cend();++it) record.set(it.key(),it.value().toString()); record.set("APP_DECOLOG_DERIVED_V1",originalTrace);
          QVERIFY(db.insertQso(record,"fixture",{},true).id>0); }
        QByteArray output; QVERIFY2(launch(dir,"derivededitprobe",output,4000),output.constData());
        QVERIFY2(output.contains("PROBE derived before matches") && output.contains("PROBE derived editing stale true APP_B,APP_C") && output.contains("PROBE derived saved stale true"),output.constData());
        QByteArray reopened; QVERIFY2(launch(dir,"derivedrestoreprobe",reopened,3000),reopened.constData());
        QVERIFY2(reopened.contains("PROBE derived restored stale true APP_B,APP_C"),reopened.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto record=db.record(1); QVERIFY(record);
        QCOMPARE(record->value("APP_A"),QString("6")); QCOMPARE(record->value("APP_B"),QString("10")); QCOMPARE(record->value("APP_C"),QString("11"));
        QCOMPARE(record->value("APP_DECOLOG_DERIVED_V1"),originalTrace); QCOMPARE(db.qsoCount(),qint64(1));
        const QString previewImage=dir.filePath("derived-popup.png"); QByteArray previewOutput; QVERIFY2(launch(dir,QStringLiteral("derivedpreviewprobe:")+previewImage,previewOutput,3000),previewOutput.constData());
        QVERIFY2(previewOutput.contains("PROBE derived visual preview true 2") && previewOutput.contains("PROBE derived image true") && !previewOutput.contains("TypeError"),previewOutput.constData());
        const QString imageCopy=qEnvironmentVariable("DECO_DERIVED_PREVIEW_PNG"); if (!imageCopy.isEmpty()) QVERIFY(QFile::copy(previewImage,imageCopy));
        QByteArray recalculated; QVERIFY2(launch(dir,"derivedrecalcprobe",recalculated,4000),recalculated.constData());
        QVERIFY2(recalculated.contains("PROBE derived preview true") && recalculated.contains("db=10") && recalculated.contains("PROBE derived cancelled 10"),recalculated.constData());
        QVERIFY2(recalculated.contains("PROBE derived stale preview The QSO or draft changed; review the calculation again. 10"),recalculated.constData());
        QVERIFY2(recalculated.contains("PROBE derived changed QSO  The QSO or draft changed; review the calculation again. 10"),recalculated.constData());
        QVERIFY2(recalculated.contains("PROBE derived guarded save  The QSO changed; reload and review before saving. db=10"),recalculated.constData());
        QVERIFY2(recalculated.contains("PROBE derived draft 12 13 matches db=10") && recalculated.contains("PROBE derived recalculated matches 12 13"),recalculated.constData());
        const auto after=db.record(1); QVERIFY(after); QCOMPARE(after->value("APP_A"),QString("6")); QCOMPARE(after->value("APP_B"),QString("12")); QCOMPARE(after->value("APP_C"),QString("13"));
        QVERIFY(after->value("APP_DECOLOG_DERIVED_V1")!=originalTrace); QCOMPARE(after->value("COMMENT"),QString("late edit"));
        const auto history=db.history(1); QVERIFY(std::any_of(history.cbegin(),history.cend(),[](const HistoryEntry& h) { return h.record.value("APP_A")=="6" && h.record.value("APP_B")=="10"; }));
    }
    void namedReportsSurviveRestartAndSupportExplicitRemoval()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          for (const QString& call : {QString("K1AAA"),QString("K1BBB")}) QVERIFY(db.insertQso(decolog::core::AdifRecord{{"CALL",call},{"QSO_DATE","20260102"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture",{},true).id>0);
          db.setSetting("activity_report_v1",R"({"year":2024,"band":"40m"})"); }
        QByteArray created; QVERIFY2(launch(dir,"namedreportprobe",created,5000),created.constData());
        QVERIFY2(created.contains("PROBE named saved [\"A band mode\",\"B club\"]"),created.constData());
        QByteArray restored; QVERIFY2(launch(dir,"namedrestoreprobe",restored,5000),restored.constData());
        QVERIFY2(restored.contains("PROBE named restored [\"A band mode\",\"B club\"]") && restored.contains("PROBE named dimensions [\"band\",\"mode\"]"),restored.constData());
        QVERIFY2(restored.contains("PROBE named result") && restored.contains("\"value\":2") && restored.contains("PROBE named after remove [\"A band mode\"]"),restored.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QString error;
        const auto reports=decolog::core::activityreport::listDefinitions(db,&error); QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(reports.size(),1); QCOMPARE(reports.first().name,QString("A band mode"));
        QVERIFY(db.setting("activity_report_v1").contains("2024")); QCOMPARE(db.qsoCount(),qint64(2));
    }
    void customReportGroupsAdifFieldsAndExports()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          for (const QString& call : {QString("K1AAA"),QString("K1AAA"),QString("K1BBB")})
              QVERIFY(db.insertQso(decolog::core::AdifRecord{{"CALL",call},{"QSO_DATE","20260102"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"APP_DISTRICT","North"}},"fixture",{},true,0,false).id>0); }
        const QString file=dir.filePath("custom.csv"); QByteArray output;
        QVERIFY2(launch(dir,QStringLiteral("customreportprobe:")+file,output,5000),output.constData());
        QVERIFY2(output.contains("PROBE activityreport rendered 20m · North · 2"),output.constData());
        QVERIFY2(output.contains("\"aggregate\":\"calls\"") && output.contains("\"dimensions\":[\"band\",\"custom:APP_DISTRICT\"]"),output.constData());
        QFile csv(file); QVERIFY(csv.open(QIODevice::ReadOnly)); QCOMPARE(csv.readAll(),QByteArray("\"band\",\"custom:APP_DISTRICT\",distinct_calls\r\n\"20m\",\"North\",2\r\n"));
        const QString pdfPath=dir.filePath("custom.pdf"); QByteArray pdfOutput; QVERIFY2(launch(dir,QStringLiteral("custompdfprobe:")+pdfPath,pdfOutput,5000),pdfOutput.constData());
        QVERIFY2(pdfOutput.contains("PROBE activityreport pdf success=true"),pdfOutput.constData()); QFile pdf(pdfPath); QVERIFY(pdf.open(QIODevice::ReadOnly)); QCOMPARE(pdf.read(5),QByteArray("%PDF-")); pdf.close();
        const QString pdfCopy=qEnvironmentVariable("DECO_CUSTOM_PDF_COPY"); if (!pdfCopy.isEmpty()) QVERIFY(QFile::copy(pdfPath,pdfCopy));
        QByteArray restored; QVERIFY2(launch(dir,"customrestoreprobe",restored,5000),restored.constData());
        QVERIFY2(restored.contains("PROBE custom restored [\"band\",\"custom:APP_DISTRICT\"]") && restored.contains("PROBE custom restored result") && restored.contains("\"d1\":\"North\"") && restored.contains("\"value\":2"),restored.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(3));
    }
    void activityReportExportsMultipagePdf()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          for (int i=0;i<100;++i) {
              const QString antenna=QString("Antenna %1").arg(i,3,10,QLatin1Char('0')) + (i==0 ? QString("\n")+QString(200,QLatin1Char('X')) : QString());
              QVERIFY(db.insertQso(decolog::core::AdifRecord{{"CALL",QString("K%1AA").arg(i)},{"QSO_DATE","20260102"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"MY_ANTENNA",antenna},{"MY_GRIDSQUARE","JM75"}},"fixture",{},true).id>0);
          } }
        const QString file=dir.filePath("activity.pdf"); QByteArray output;
        QVERIFY2(launch(dir,QStringLiteral("activitypdfprobe:")+file,output,7000),output.constData());
        QVERIFY2(output.contains("PROBE activityreport pdf success=true"),output.constData());
        QVERIFY2(output.contains("PROBE activityreport pdf protected Choose a file other than the log database"),output.constData());
        QFile pdf(file); QVERIFY(pdf.open(QIODevice::ReadOnly)); QVERIFY(pdf.read(5)==QByteArray("%PDF-")); QVERIFY(pdf.size()>1000); pdf.close();
        const QString pdfinfo=QStandardPaths::findExecutable("pdfinfo");
        if (!pdfinfo.isEmpty()) { QProcess p; p.start(pdfinfo,{file}); QVERIFY(p.waitForFinished(10000)); QCOMPARE(p.exitCode(),0);
            const auto match=QRegularExpression("Pages:\\s+(\\d+)").match(QString::fromUtf8(p.readAllStandardOutput())); QVERIFY(match.hasMatch()); QVERIFY(match.captured(1).toInt()>1); }
        const QString pdftotext=QStandardPaths::findExecutable("pdftotext");
        if (!pdftotext.isEmpty()) { QProcess p; p.start(pdftotext,{"-layout",file,"-"}); QVERIFY(p.waitForFinished(10000)); QCOMPARE(p.exitCode(),0);
            const QByteArray text=p.readAllStandardOutput(); QVERIFY(text.contains("Antenna 099")); QVERIFY(text.contains("Snapshot")); QVERIFY(text.contains("Page 1")); }
        const QString copy=qEnvironmentVariable("DECO_REPORT_PDF_COPY"); if (!copy.isEmpty()) QVERIFY(QFile::copy(file,copy));
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(100));
    }
    void activityReportRunsAndExportsRecordedStationData()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          for (const QString& call : {QString("K1AAA"),QString("K1BBB")})
              QVERIFY(db.insertQso(decolog::core::AdifRecord{{"CALL",call},{"QSO_DATE","20260102"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"MY_ANTENNA","Dipole"},{"MY_GRIDSQUARE","JM75"}},"fixture",{},true).id>0);
          QVERIFY(db.insertQso(decolog::core::AdifRecord{{"CALL","K1CCC"},{"QSO_DATE","20250102"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"MY_ANTENNA","Yagi"}},"fixture",{},true).id>0);
          db.setSetting("activity_report_v1",R"({"year":2024,"band":"40m"})"); }
        const QString file=dir.filePath("report.csv"); QByteArray output;
        QVERIFY2(launch(dir,QStringLiteral("activityreportprobe:")+file,output,5000),output.constData());
        QVERIFY2(output.contains("PROBE activityreport result") && output.contains("\"antenna\":\"Dipole\"") && output.contains("\"count\":2") && output.contains("PROBE activityreport export "),output.constData());
        QVERIFY2(output.contains("PROBE activityreport settings {\"band\":\"20m\",\"kind\":\"activity\",\"year\":2026}"),output.constData());
        QVERIFY2(output.contains("PROBE activityreport prior settings {\"band\":\"40m\",\"kind\":\"activity\",\"year\":2024}"),output.constData());
        QVERIFY2(output.contains("PROBE activityreport protected Choose a file other than the log database"),output.constData());
        QVERIFY2(output.contains("PROBE activityreport rendered Dipole · 20m · JM75 · 2"),output.constData());
        QFile csv(file); QVERIFY(csv.open(QIODevice::ReadOnly)); QCOMPARE(csv.readAll(),QByteArray("antenna,band,own_grid,qso_count\r\n\"Dipole\",\"20m\",\"JM75\",2\r\n"));
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(3)); QVERIFY(db.setting("activity_report_v1").contains("2026"));
    }
    void confirmationReportShowsMissingDatesAndExports()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          for (const QString& call : {QString("K1AAA"),QString("K1BBB")})
              QVERIFY(db.insertQso(decolog::core::AdifRecord{{"CALL",call},{"QSO_DATE","20260102"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture",{},true).id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("INSERT INTO qsl_status(qso_id,service,rcvd,rcvd_date) VALUES(1,'card','Y','20260104'),(2,'card','Y',NULL)")); }
        const QString file=dir.filePath("confirmation.csv"); QByteArray output;
        QVERIFY2(launch(dir,QStringLiteral("confirmationreportprobe:")+file,output,5000),output.constData());
        QVERIFY2(output.contains("PROBE activityreport rendered card · 2 · 1 · 1 · 0 · 0 · 2.00"),output.constData());
        QVERIFY2(output.contains("PROBE activityreport settings {\"band\":\"20m\",\"kind\":\"confirmation\",\"year\":2026}"),output.constData());
        QFile csv(file); QVERIFY(csv.open(QIODevice::ReadOnly)); QCOMPARE(csv.readAll(),QByteArray("service,confirmed,dated,missing_date,invalid_date,earlier_date,average_days\r\n\"card\",2,1,1,0,0,2.00\r\n"));
        const QString pdfPath=dir.filePath("confirmation.pdf"); QByteArray pdfOutput; QVERIFY2(launch(dir,QStringLiteral("confirmationpdfprobe:")+pdfPath,pdfOutput,5000),pdfOutput.constData());
        QVERIFY2(pdfOutput.contains("PROBE activityreport pdf success=true"),pdfOutput.constData()); QFile pdf(pdfPath); QVERIFY(pdf.open(QIODevice::ReadOnly)); QCOMPARE(pdf.read(5),QByteArray("%PDF-")); pdf.close();
        const QString pdfCopy=qEnvironmentVariable("DECO_CONFIRM_PDF_COPY"); if (!pdfCopy.isEmpty()) QVERIFY(QFile::copy(pdfPath,pdfCopy));
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(2));
    }
    void clubReportFiltersRecordedStationAndExports()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          for (const QString& call : {QString("K1AAA"),QString("K1BBB")})
              QVERIFY(db.insertQso(decolog::core::AdifRecord{{"CALL",call},{"QSO_DATE","20260102"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"STATION_CALLSIGN","9H1SR"},{"OPERATOR","9H1AA"}},"fixture",{},true).id>0);
          QVERIFY(db.insertQso(decolog::core::AdifRecord{{"CALL","K1CCC"},{"QSO_DATE","20260102"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"STATION_CALLSIGN","9H9ZZ"},{"OPERATOR","9H1AA"}},"fixture",{},true).id>0); }
        const QString file=dir.filePath("club.csv"); QByteArray output;
        QVERIFY2(launch(dir,QStringLiteral("clubreportprobe:")+file,output,5000),output.constData());
        QVERIFY2(output.contains("PROBE activityreport rendered 2026 · 9H1SR · 9H1AA · 2"),output.constData());
        QVERIFY2(output.contains("PROBE activityreport settings {\"band\":\"20m\",\"kind\":\"club\",\"station\":\"9H1SR\",\"year\":2026}"),output.constData());
        QFile csv(file); QVERIFY(csv.open(QIODevice::ReadOnly)); QCOMPARE(csv.readAll(),QByteArray("utc_year,station_callsign,operator,qso_count\r\n\"2026\",\"9H1SR\",\"9H1AA\",2\r\n"));
        const QString pdfPath=dir.filePath("club.pdf"); QByteArray pdfOutput; QVERIFY2(launch(dir,QStringLiteral("clubpdfprobe:")+pdfPath,pdfOutput,5000),pdfOutput.constData());
        QVERIFY2(pdfOutput.contains("PROBE activityreport pdf success=true"),pdfOutput.constData()); QFile pdf(pdfPath); QVERIFY(pdf.open(QIODevice::ReadOnly)); QCOMPARE(pdf.read(5),QByteArray("%PDF-")); pdf.close();
        const QString pdfCopy=qEnvironmentVariable("DECO_CLUB_PDF_COPY"); if (!pdfCopy.isEmpty()) QVERIFY(QFile::copy(pdfPath,pdfCopy));
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(3));
    }
    void fullManualCustomFieldsSaveThroughRealController_data()
    {
        QTest::addColumn<bool>("historical"); QTest::newRow("manual") << false; QTest::newRow("historical") << true;
    }
    void fullManualCustomFieldsSaveThroughRealController()
    {
        QFETCH(bool,historical);
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QVariantList definitions{QVariantMap{{"name","APP_TYPED_POWER"},{"label","Power"},{"type","number"}},
            QVariantMap{{"name","APP_TYPED_NOTE"},{"label","Note"},{"type","text"},{"requiredIf",QVariantMap{{"field","APP_TYPED_POWER"},{"equals","12"}}}},
            QVariantMap{{"name","APP_TYPED_DOUBLE"},{"label","Double"},{"type","number"},{"formula","{APP_TYPED_POWER} * 2"}}};
        const auto checked=newqso::validateCustomFields(definitions); QVERIFY(checked.ok());
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","en"); settings.setValue("ui/newQso/customFields",newqso::encodeCustomFields(checked.fields)); settings.sync(); }
        QByteArray output; QVERIFY2(launch(dir,historical?"historicalcustomprobe":"fullcustomprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE full custom") && output.contains("Custom field settings changed") && output.contains("APP_TYPED_NOTE:") &&
                 output.contains("\"refreshed\":true") && output.contains("\"preserved\":\"12\"") && output.contains("\"saved\":\"\""),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(1));
        const auto record=db.record(1); QVERIFY(record); QCOMPARE(record->value("APP_TYPED_POWER"),QString("12"));
        QCOMPARE(record->value("APP_TYPED_NOTE"),QString("portable")); QCOMPARE(record->value("APP_TYPED_DOUBLE"),QString("24"));
        QVERIFY(!record->value("APP_DECOLOG_DERIVED_V1").isEmpty());
        if (historical) QCOMPARE(record->value("APP_DECOLOG_ENTRY_CONTEXT"),QString("HISTORICAL"));
    }
    void corruptPaperCostCanBeClearedInPlanner_data()
    {
        QTest::addColumn<bool>("wrongType"); QTest::newRow("broken-json") << false; QTest::newRow("numeric-source") << true;
    }
    void corruptPaperCostCanBeClearedInPlanner()
    {
        QFETCH(bool,wrongType);
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("ui/language","en"); s.sync(); }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          const auto id=db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"},{"QSL_VIA","M0ABC"}},"fixture").id; QVERIFY(id>0);
          QslState card; card.service="card"; card.via="B"; QVERIFY(db.setCardState(id,card)); QString error;
          QVERIFY(qslplanner::saveRouteCost(db,"M0ABC","B",{"12.50","EUR","estimate","",""},&error));
          QSqlQuery q(db.connection()); QVERIFY(q.exec(wrongType ? "UPDATE app_setting SET value=json_set(value,'$.source',123) WHERE key LIKE 'qslplanner.paper-cost.%'" : "UPDATE app_setting SET value='broken' WHERE key LIKE 'qslplanner.paper-cost.%'")); }
        QByteArray output; QVERIFY2(launch(dir,"qslcostrepairprobe",output,5000),output.constData());
        QVERIFY2(output.contains("PROBE cost repair row M0ABC") && output.contains("Cost error:") && output.contains("PROBE cost repair cleared true"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QString error;
        QVERIFY(!qslplanner::routeCost(db,"M0ABC","B",&error)); QVERIFY(error.isEmpty()); QCOMPARE(db.qsoCount(),qint64(1));
    }
    void customQslFilterShowsCurrentStatusInDesktop()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QVariantList fields{QVariantMap{{"name","LOTW_QSL_RCVD"},{"label","LoTW received"},{"type","text"}}};
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","en");
          settings.setValue("ui/newQso/customFields",newqso::encodeCustomFields(fields)); settings.sync(); }
        qint64 first=0;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          first=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"LOTW_QSL_RCVD","N"}},"fixture").id; QVERIFY(first>0);
          QVERIFY(db.insertQso({{"CALL","K1BBB"},{"QSO_DATE","20260101"},{"TIME_ON","1201"},{"BAND","20m"},{"MODE","CW"},{"LOTW_QSL_RCVD","N"}},"fixture").id>0); }
        QByteArray before; QVERIFY2(launch(dir,"qslcustomfilterprobe",before,5000),before.constData());
        QVERIFY2(before.contains("LOTW_QSL_RCVD") && before.contains("PROBE custom filter result count=0"),before.constData());
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QslState state; state.service="lotw"; state.rcvd="Y"; QVERIFY(db.setQslState(first,state)); }
        QByteArray after; QVERIFY2(launch(dir,"qslcustomfilterprobe",after,5000),after.constData());
        QVERIFY2(after.contains("PROBE custom filter values=") && after.contains("\"value\":\"Y\"") &&
                 after.contains("PROBE custom filter result count=1 call=K1AAA"),after.constData());
    }

    void customDateFilterUsesUtcInDesktop()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QVariantList fields{QVariantMap{{"name","QSO_DATE"},{"label","QSO date"},{"type","text"}}};
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","en");
          settings.setValue("ui/newQso/customFields",newqso::encodeCustomFields(fields)); settings.sync(); }
        qint64 first=0;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          first=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id; QVERIFY(first>0);
          QVERIFY(db.insertQso({{"CALL","K1BBB"},{"QSO_DATE","20260102"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0); }
        QByteArray before; QVERIFY2(launch(dir,"datecustomfilterprobe",before,5000),before.constData());
        QVERIFY2(before.contains("PROBE custom filter result count=0"),before.constData());
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection());
          q.prepare("UPDATE qso SET qso_datetime_on=? WHERE id=?"); q.addBindValue("2026-03-05T00:30:45+02:00"); q.addBindValue(first); QVERIFY(q.exec()); }
        QByteArray after; QVERIFY2(launch(dir,"datecustomfilterprobe",after,5000),after.constData());
        QVERIFY2(after.contains("PROBE custom filter values=") && after.contains("\"value\":\"20260304\"") &&
                 after.contains("PROBE custom filter result count=1 call=K1AAA"),after.constData());
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(2));
          const auto record=db.record(first); QVERIFY(record); QCOMPARE(record->value("QSO_DATE"),QString("20260304")); }
    }

    void customFieldFilterWorksInDesktop()
    {
        using namespace decolog::core;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        seed(dir, "", true);
        const QVariantList fields{QVariantMap{{"name", "APP_MY_ANTENNA"}, {"label", "Antenna"}, {"type", "text"}}};
        { QSettings settings(iniPath(dir), QSettings::IniFormat); settings.setValue("ui/language", "en");
          settings.setValue("ui/newQso/customFields", newqso::encodeCustomFields(fields)); settings.sync(); }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          QVERIFY(db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},
                                {"BAND","20m"},{"MODE","CW"},{"APP_MY_ANTENNA","Dipole"}}, "fixture").id > 0);
          QVERIFY(db.insertQso({{"CALL","K1BBB"},{"QSO_DATE","20260101"},{"TIME_ON","1201"},
                                {"BAND","20m"},{"MODE","CW"},{"APP_MY_ANTENNA","Yagi"}}, "fixture").id > 0); }
        QByteArray output;
        QVERIFY2(launch(dir, "customfilterprobe", output, 5000), output.constData());
        QVERIFY2(output.contains("PROBE custom filter choice=Antenna") && output.contains("APP_MY_ANTENNA"), output.constData());
        QVERIFY2(output.contains("PROBE custom filter values=") && output.contains("Dipole") && output.contains("Yagi"), output.constData());
        QVERIFY2(output.contains("PROBE custom filter result count=1 call=K1AAA"), output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(), qint64(2));
    }

    void fieldValueFailureIsVisibleInDesktop()
    {
        using namespace decolog::core;
        for (const char* language : {"en", "it"}) {
            for (const bool damaged : {false, true}) {
                QTemporaryDir dir;
                QVERIFY(dir.isValid());
                seed(dir, "", true);
                { QSettings settings(iniPath(dir), QSettings::IniFormat); settings.setValue("ui/language", language); settings.sync(); }
                { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
                  QVERIFY(db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},
                                        {"BAND","20m"},{"MODE","CW"}}, "fixture").id > 0);
                  if (damaged) { QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra='{bad'")); } }
                QByteArray output;
                QVERIFY2(launch(dir, "fieldvaluefailureprobe", output, 4000), output.constData());
                const QByteArray state = damaged ? "PROBE field values failure open=true failed=true values=0"
                                                 : "PROBE field values failure open=true failed=false values=1";
                QVERIFY2(output.contains(state), output.constData());
                if (damaged) {
                    const QByteArray message = QByteArray(language) == "it" ? "Il log è cambiato" : "The log changed";
                    QVERIFY2(output.contains(message), output.constData());
                }
                LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(), qint64(1));
            }
        }
    }

    void customFieldFilterSearchesAllLogsInDesktop()
    {
        using namespace decolog::core;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        seed(dir, "", true);
        const QVariantList fields{QVariantMap{{"name", "APP_MY_ANTENNA"}, {"label", "Antenna"}, {"type", "text"}}};
        { QSettings settings(iniPath(dir), QSettings::IniFormat); settings.setValue("ui/language", "en");
          settings.setValue("ui/newQso/customFields", newqso::encodeCustomFields(fields)); settings.sync(); }
        const QString first = dir.filePath("test.sqlite"), second = dir.filePath("other.sqlite");
        for (const auto& fixture : {qMakePair(first, QStringLiteral("K1AAA")), qMakePair(second, QStringLiteral("K1BBB"))}) {
            LogDatabase db; QVERIFY(db.open(fixture.first));
            QVERIFY(db.insertQso({{"CALL", fixture.second}, {"QSO_DATE","20260101"},{"TIME_ON","1200"},
                                  {"BAND","20m"},{"MODE","CW"},{"APP_MY_ANTENNA","Dipole"}}, "fixture").id > 0);
            QVERIFY(db.insertQso({{"CALL","K1CCC"},{"QSO_DATE","20260101"},{"TIME_ON","1201"},
                                  {"BAND","20m"},{"MODE","CW"},{"APP_MY_ANTENNA","Yagi"}}, "fixture").id > 0);
        }
        QByteArray output;
        QVERIFY2(launch(dir, "crosscustomfilterprobe:" + second, output, 6000), output.constData());
        QVERIFY2(output.contains("PROBE cross custom open=true") && output.contains("\"call\":\"K1AAA\"")
                 && output.contains("\"call\":\"K1BBB\"") && !output.contains("\"call\":\"K1CCC\""), output.constData());
        for (const QString& path : {first, second}) { LogDatabase db; QVERIFY(db.open(path)); QCOMPARE(db.qsoCount(), qint64(2)); }
    }

    void externalCustomDefinitionChangeBlocksStaleDraft()
    {
        using namespace decolog::core;
        for (const bool change : {false, true}) {
            QTemporaryDir dir;
            QVERIFY(dir.isValid());
            seed(dir, "", true);
            QVariantList fields{QVariantMap{{"name", "APP_TYPED_POWER"}, {"label", "Power"}, {"type", "number"}}};
            { QSettings settings(iniPath(dir), QSettings::IniFormat); settings.setValue("ui/language", "en");
              settings.setValue("ui/newQso/customFields", newqso::encodeCustomFields(fields)); settings.sync(); }
            QProcess app;
            QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
            env.insert("QT_QPA_PLATFORM", "offscreen"); env.insert("QT_QUICK_BACKEND", "software");
            env.insert("DECODXLOG_DATA_ROOT", dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS", "7000");
            env.insert("DECODXLOG_TEST_SILENT", "1");
            app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP), {"--software-renderer", "--settings", dir.filePath("settings"),
                "--db", dir.filePath("test.sqlite"), "--port", "0", "--show", "externalcustomprobe",
                "--grab", dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000));
            QByteArray output;
            QElapsedTimer timer; timer.start();
            while (!output.contains("PROBE external custom ready") && timer.elapsed() < 10000 && app.state() != QProcess::NotRunning) {
                app.waitForReadyRead(200); output += app.readAll();
            }
            QVERIFY2(output.contains("PROBE external custom ready"), output.constData());
            if (change) {
                auto revised = fields.first().toMap(); revised["label"] = "Changed externally"; fields[0] = revised;
                QSettings settings(iniPath(dir), QSettings::IniFormat);
                settings.setValue("ui/newQso/customFields", newqso::encodeCustomFields(fields)); settings.sync();
                QCOMPARE(settings.status(), QSettings::NoError);
            }
            QVERIFY(app.waitForFinished(15000)); output += app.readAll();
            QCOMPARE(app.exitCode(), 0);
            QVERIFY2(output.contains("PROBE external custom result"), output.constData());
            if (change) QVERIFY2(output.contains("Custom field settings changed while this draft was open"), output.constData());
            LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
            QCOMPARE(db.qsoCount(), qint64(change ? 0 : 1));
        }
    }

    void customDraftSaveRespectsDefinitionLock()
    {
        using namespace decolog::core;
        for (const bool blocked : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
            QVariantList fields{QVariantMap{{"name","APP_TYPED_POWER"},{"label","Power"},{"type","number"}}};
            { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","en"); settings.setValue("ui/newQso/customFields",newqso::encodeCustomFields(fields)); settings.sync(); }
            QProcess app; auto env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software"); env.insert("DECODXLOG_TEST_SILENT","1");
            env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","7000"); app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",dir.filePath("test.sqlite"),"--port","0","--show","externalcustomprobe","--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
            while (!output.contains("PROBE external custom ready") && timer.elapsed()<10000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(200); output+=app.readAll(); }
            QVERIFY2(output.contains("PROBE external custom ready"),output.constData()); QLockFile lock(iniPath(dir)+".newqso-fields.lock"); if (blocked) QVERIFY(lock.tryLock(0));
            QVERIFY(app.waitForFinished(15000)); output+=app.readAll(); QCOMPARE(app.exitCode(),0);
            if (blocked) QVERIFY2(output.contains("Custom field settings are being edited"),output.constData());
            LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),blocked?qint64(0):qint64(1));
        }
    }
    void customDraftRetriesAfterDefinitionLockReleased()
    {
        using namespace decolog::core;
        for (const bool changed : {false, true}) {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        QVariantList fields{QVariantMap{{"name","APP_TYPED_POWER"},{"label","Power"},{"type","number"}}};
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","en"); settings.setValue("ui/newQso/customFields",newqso::encodeCustomFields(fields)); settings.sync(); }
        QProcess app; auto env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software"); env.insert("DECODXLOG_TEST_SILENT","1");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","9500"); app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",dir.filePath("test.sqlite"),"--port","0","--show","externalcustomretryprobe","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE external custom ready") && timer.elapsed()<10000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(200); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE external custom ready"),output.constData()); QLockFile lock(iniPath(dir)+".newqso-fields.lock"); QVERIFY(lock.tryLock(0));
        timer.restart(); while (!output.contains("PROBE external custom result") && timer.elapsed()<10000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(200); output+=app.readAll(); }
        QVERIFY2(output.contains("Custom field settings are being edited"),output.constData());
        if (changed) {
            auto revised = fields.first().toMap(); revised["label"] = "Changed while locked"; fields[0] = revised;
            QSettings settings(iniPath(dir),QSettings::IniFormat);
            settings.setValue("ui/newQso/customFields",newqso::encodeCustomFields(fields)); settings.sync();
            QCOMPARE(settings.status(),QSettings::NoError);
        }
        lock.unlock();
        QVERIFY(app.waitForFinished(15000)); output+=app.readAll(); QCOMPARE(app.exitCode(),0);
        QVERIFY2(output.contains("PROBE external custom retry") && output.contains("\"call\":\"K1TYP\"") && output.contains("\"APP_TYPED_POWER\":\"12\""),output.constData());
        if (changed) QVERIFY2(output.contains("Custom field settings changed while this draft was open"),output.constData());
        else QVERIFY2(output.contains("\"error\":\"\""),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(changed ? 0 : 1));
        if (!changed) { const auto record=db.record(1); QVERIFY(record); QCOMPARE(record->value("APP_TYPED_POWER"),QString("12")); }
        }
    }
    void compactCustomRefreshSavesThroughRealController()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QVariantList definitions{QVariantMap{{"name","APP_TYPED_POWER"},{"label","Power"},{"type","number"}},
            QVariantMap{{"name","APP_TYPED_NOTE"},{"label","Note"},{"type","text"}},
            QVariantMap{{"name","APP_TYPED_DOUBLE"},{"label","Double"},{"type","number"},{"formula","{APP_TYPED_POWER} * 2"}}};
        const auto checked=newqso::validateCustomFields(definitions); QVERIFY(checked.ok());
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","en");
          settings.setValue("ui/newQso/customFields",newqso::encodeCustomFields(checked.fields)); settings.sync(); }
        QByteArray output; QVERIFY2(launch(dir,"compactcustomprobe",output,4500),output.constData());
        QVERIFY2(output.contains("Custom field settings changed") && output.contains("\"refreshed\":true") &&
                 output.contains("\"APP_TYPED_POWER\":\"12\"") && output.contains("\"saved\":\"\""),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(1));
        const auto record=db.record(1); QVERIFY(record); QCOMPARE(record->value("APP_TYPED_POWER"),QString("12"));
        QCOMPARE(record->value("APP_TYPED_NOTE"),QString("portable")); QCOMPARE(record->value("APP_TYPED_DOUBLE"),QString("24"));
    }
    void typedCustomFieldsValidateBeforeSavingQso()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QByteArray output;
        QVERIFY2(launch(dir,"typedfieldsprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE typed editor number W") && output.contains("\"type\":\"number\"") && output.contains("\"unit\":\"W\""),output.constData());
        QVERIFY2(output.contains("\"invalid\":\"APP_TYPED_POWER:") && output.contains("\"missing\":\"APP_TYPED_NOTE:") && output.contains("\"valid\":\"\""),output.constData());
        QVERIFY2(output.contains("\"supplied\":\"APP_TYPED_DOUBLE:") && output.contains("\"formula\":\"{APP_TYPED_POWER} * 2\""),output.constData());
        QVERIFY2(output.contains("\"conflict\":\"APP_DECOLOG_DERIVED_V1 conflicts"),output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(1));
        const auto record=db.record(1); QVERIFY(record); QCOMPARE(record->value("APP_TYPED_POWER"),QString("12")); QCOMPARE(record->value("APP_TYPED_NOTE"),QString("portable"));
        QCOMPARE(record->value("APP_TYPED_DOUBLE"),QString("24"));
        const auto trace=QJsonDocument::fromJson(record->value("APP_DECOLOG_DERIVED_V1").toUtf8()).object(); QCOMPARE(trace.value("version").toInt(),2);
        QVERIFY(!trace.value("inputLocale").toString().isEmpty()); QCOMPARE(trace.value("fields").toObject().value("APP_TYPED_DOUBLE").toObject().value("expression").toString(),QString("{APP_TYPED_POWER} * 2"));
        QCOMPARE(trace.value("fields").toObject().value("APP_TYPED_DOUBLE").toObject().value("inputs").toObject().value("APP_TYPED_POWER").toString(),QString("12"));
        QVERIFY(db.exportAdif(QList<qint64>{1}).contains("<app_typed_power:2>12"));
        QVERIFY(db.exportAdif(QList<qint64>{1}).contains("<app_typed_double:2>24"));
        decolog::core::LogDatabase roundtrip; QVERIFY(roundtrip.open(":memory:")); QCOMPARE(roundtrip.importAdif(db.exportAdif(QList<qint64>{1})).inserted,1);
        const auto imported=roundtrip.record(1); QVERIFY(imported); QCOMPARE(imported->value("APP_DECOLOG_DERIVED_V1"),record->value("APP_DECOLOG_DERIVED_V1"));
        QSettings settings(iniPath(dir),QSettings::IniFormat); const auto defs=decolog::core::newqso::decodeCustomFields(settings.value("ui/newQso/customFields").toString());
        QVERIFY(std::any_of(defs.cbegin(),defs.cend(),[](const QVariant& v) { const auto d=v.toMap(); return d.value("name")=="APP_TYPED_DOUBLE" && d.value("formula")=="{APP_TYPED_POWER} * 2"; }));
    }
    void duplicateReviewGuard_data()
    {
        QTest::addColumn<bool>("changeQsl"); QTest::newRow("unchanged") << false; QTest::newRow("changed-qsl") << true;
    }
    void duplicateReviewGuard()
    {
        QFETCH(bool,changeQsl); using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("test.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); const AdifRecord r{{"CALL","K1ABC"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
          QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0); QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0); }
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","7000");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show","duplicateguardprobe","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE duplicateguard ready") && timer.elapsed()<15000) { app.waitForReadyRead(100); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE duplicateguard ready"),output.constData());
        if (changeQsl) { LogDatabase db; QVERIFY(db.open(path)); QSqlQuery q(db.connection()); QVERIFY(q.exec("INSERT INTO qsl_status(qso_id,service,rcvd) VALUES(2,'card','Y')")); }
        QVERIFY(app.waitForFinished(20000)); output+=app.readAll(); QCOMPARE(app.exitStatus(),QProcess::NormalExit); QCOMPARE(app.exitCode(),0);
        QVERIFY2(output.contains(changeQsl?"PROBE duplicateguard accepted=false":"PROBE duplicateguard accepted=true"),output.constData());
        LogDatabase check; QVERIFY(check.open(path)); QCOMPARE(check.qsoCount(),qint64(changeQsl?2:1));
    }

    void externalCampaignAppearsWithoutRestart_data()
    {
        QTest::addColumn<bool>("editExisting"); QTest::newRow("created") << false; QTest::newRow("changed-callsign") << true;
    }
    void externalCampaignAppearsWithoutRestart()
    {
        QFETCH(bool,editExisting);
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("test.sqlite");
        QString campaignId;
        { LogDatabase db; QVERIFY(db.open(path)); if (editExisting) { const auto now=QDateTime::currentDateTimeUtc(); dxcampaign::Campaign c;
          c.title="External watch"; c.calls={"3Y0P"}; c.start=now.date().addDays(-1); c.end=now.date().addDays(1);
          c.source="fixture"; c.verifiedAt=now; c.bands={"20m"}; c.modes={"CW"}; c.watched=true;
          QString error; QVERIFY2(dxcampaign::save(db,c,&error),qPrintable(error)); campaignId=c.id; } }
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen");
        env.insert("QT_QUICK_BACKEND","software"); env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data"));
        env.insert("DECODXLOG_GRAB_MS","6500"); env.insert("DECODXLOG_TRACE_ACTIVITY","1");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show","dxexternalwatchprobe","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE dxexternal ready") && timer.elapsed()<15000) { app.waitForReadyRead(100); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE dxexternal ready"),output.constData());
        { LogDatabase db; QVERIFY(db.open(path)); const auto now=QDateTime::currentDateTimeUtc(); dxcampaign::Campaign c;
          if (editExisting) { const auto saved=dxcampaign::load(db,campaignId); QVERIFY(saved); c=*saved; }
          else { c.title="External watch"; c.start=now.date().addDays(-1); c.end=now.date().addDays(1);
            c.source="fixture"; c.verifiedAt=now; c.bands={"20m"}; c.modes={"CW"}; c.watched=true; }
          c.calls={"3Y0J"};
          QString error; QVERIFY2(dxcampaign::save(db,c,&error),qPrintable(error)); }
        QVERIFY(app.waitForFinished(20000)); output+=app.readAll(); QCOMPARE(app.exitStatus(),QProcess::NormalExit); QCOMPARE(app.exitCode(),0);
        QVERIFY2(output.contains("PROBE dxexternal sent") && output.contains("External watch: 3Y0J"),output.constData());
    }

    void externalWriteDiscardsPendingGoalAlertInActualApp_data()
    {
        QTest::addColumn<bool>("satisfiesGoal");
        QTest::newRow("goal-satisfied") << true;
        QTest::newRow("unrelated-write") << false;
    }
    void externalWriteDiscardsPendingGoalAlertInActualApp()
    {
        QFETCH(bool, satisfiesGoal);
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("test.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); const auto now=QDateTime::currentDateTimeUtc();
          dxcampaign::Campaign c; c.title="Race watch"; c.calls={"3Y0J"}; c.start=now.date().addDays(-1); c.end=now.date().addDays(1);
          c.source="synthetic"; c.verifiedAt=now; c.bands={"20m"}; c.modes={"CW"}; c.watched=true; c.watchGoalsOnly=true;
          c.goals={{"20m","CW","worked"}}; QString error; QVERIFY2(dxcampaign::save(db,c,&error),qPrintable(error)); }
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment();
        env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","16000"); env.insert("DECODXLOG_TRACE_ACTIVITY","1");
        env.insert("DECOLOG_TEST_DX_WATCH_TRACE","1");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show","dxgoalraceprobe","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000));
        QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE dxgoalrace queued") && timer.elapsed()<15000) {
            app.waitForReadyRead(100); output += app.readAll();
        }
        QVERIFY2(output.contains("PROBE dxgoalrace queued"), output.constData());
        while (!output.contains("PROBE dxgoalrace worker needed=1") && timer.elapsed()<15000) {
            app.waitForReadyRead(100); output += app.readAll();
        }
        QVERIFY2(output.contains("PROBE dxgoalrace worker needed=1"), output.constData());
        QVERIFY2(!output.contains("PROBE dxgoalrace resumed"), output.constData());
        { LogDatabase writer; QVERIFY(writer.open(path)); const auto now=QDateTime::currentDateTimeUtc();
          const auto qso=writer.insertQso({{"CALL",satisfiesGoal ? "3Y0J" : "K1OTHER"},{"QSO_DATE",now.date().toString("yyyyMMdd")},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture");
          QCOMPARE(qso.status,InsertResult::Status::Inserted); }
        output += app.readAll();
        QVERIFY2(!output.contains("PROBE dxgoalrace resumed"), output.constData());
        QVERIFY(app.waitForFinished(30000)); output+=app.readAll();
        QVERIFY2(output.contains("PROBE dxgoalrace resumed"),output.constData());
        QCOMPARE(app.exitStatus(),QProcess::NormalExit); QCOMPARE(app.exitCode(),0);
        QVERIFY2(output.count("[activity] DXCAMPAIGN|highlight|")== (satisfiesGoal ? 0 : 1),output.constData());
    }

    void reportContextRejectsHardLinkToLog()
    {
#ifndef Q_OS_UNIX
        QSKIP("Hard-link fixture uses POSIX link");
#endif
#ifdef Q_OS_UNIX
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const QString log=dir.filePath("test.sqlite"), csv=dir.filePath("empty.csv"), alias=csv+".alias";
        { decolog::core::LogDatabase db; QVERIFY(db.open(log)); QVERIFY(db.insertQso(decolog::core::AdifRecord{{"CALL","K1ABC"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0); }
        QCOMPARE(::link(QFile::encodeName(log).constData(),QFile::encodeName(alias).constData()),0);
        const auto before=decolog::core::fileidentity::read(log); QVERIFY(!before.isEmpty()); QCOMPARE(decolog::core::fileidentity::read(alias),before);
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("activitymodealiasprobe:")+csv,output,5500),output.constData());
        QVERIFY2(output.contains("PROBE activityreport alias rejected=true csv=true pdf=true"),output.constData());
        QCOMPARE(decolog::core::fileidentity::read(alias),before); QCOMPARE(decolog::core::fileidentity::read(log),before);
#endif
    }

    void reportExportsRejectSymlinkToWal()
    {
#ifndef Q_OS_UNIX
        QSKIP("Symbolic-link fixture uses POSIX symlink");
#endif
#ifdef Q_OS_UNIX
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const QString log=dir.filePath("test.sqlite"), csv=dir.filePath("empty.csv"), alias=csv+".alias";
        { decolog::core::LogDatabase db; QVERIFY(db.open(log)); QVERIFY(db.insertQso(decolog::core::AdifRecord{{"CALL","K1ABC"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0); }
        QCOMPARE(::symlink(QFile::encodeName(log+"-wal").constData(),QFile::encodeName(alias).constData()),0);
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("activitymodealiasprobe:")+csv,output,5500),output.constData());
        QVERIFY2(output.contains("PROBE activityreport alias rejected=true csv=true pdf=true"),output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(log)); QCOMPARE(db.qsoCount(),qint64(1));
#endif
    }

    void emptyCsvReportContextPreservesFilters()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const auto csvPath=dir.filePath("empty.csv");
        { decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          QVERIFY(db.insertQso(decolog::core::AdifRecord{{"CALL","K1ABC"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0); }
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("activitymodeprobe:")+csvPath,output,5500),output.constData());
        QVERIFY2(output.contains("PROBE activityreport context "),output.constData());
        QVERIFY2(output.contains("PROBE activityreport context protected Choose a file other than the log database") || output.contains("PROBE activityreport context protected Scegli un file diverso dal database"),output.constData());
        QFile csv(csvPath); QVERIFY(csv.open(QIODevice::ReadOnly)); const auto data=csv.readAll(); QVERIFY(!data.contains("FT8"));
        QFile context(csvPath+".context.json"); QVERIFY(context.open(QIODevice::ReadOnly)); const auto object=QJsonDocument::fromJson(context.readAll()).object();
        QCOMPARE(object.value("format").toString(),QString("decodxlog-report-context/1")); QCOMPARE(object.value("mode").toString(),QString("FT8"));
        QCOMPARE(object.value("utcYear").toInt(),2026); QCOMPARE(object.value("band").toString(),QString("20m")); QCOMPARE(object.value("rows").toInt(),0);
        QCOMPARE(object.value("csvSha256").toString(),QString::fromLatin1(QCryptographicHash::hash(data,QCryptographicHash::Sha256).toHex()));
        QVERIFY(!object.contains("path") && !object.contains("logIdentity"));
    }

    void reportExportRejectsSameIdentityReplacement()
    {
#ifndef Q_OS_UNIX
        QSKIP("Open-file replacement fixture requires Unix rename semantics");
#else
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString path=dir.filePath("test.sqlite"), clone=dir.filePath("clone.sqlite"), outputBase=dir.filePath("report");
        { LogDatabase db; QVERIFY(db.open(path)); QVERIFY(db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0);
          QSqlQuery q(db.connection()); q.prepare("VACUUM INTO ?"); q.addBindValue(clone); QVERIFY2(q.exec(),qPrintable(q.lastError().text())); }
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","7000");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show",QStringLiteral("activityreplacementprobe:")+outputBase,"--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE report replacement ready error=\n") && timer.elapsed()<15000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(100); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE report replacement ready error=\n"),output.constData());
        QVERIFY(QFile::rename(path,path+".old")); QVERIFY(QFile::rename(clone,path));
        QVERIFY(app.waitForFinished(20000)); output+=app.readAll(); QCOMPARE(app.exitStatus(),QProcess::NormalExit); QCOMPARE(app.exitCode(),0);
        QVERIFY2(output.contains("PROBE report replacement csv=true context=true pdf=true"),output.constData());
        QVERIFY(!QFile::exists(outputBase+".csv")); QVERIFY(!QFile::exists(outputBase+".json")); QVERIFY(!QFile::exists(outputBase+".pdf"));
#endif
    }
    void customReportRestoresUtcDayAndHour()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          for (const auto* call : {"K1AAA","K1BBB"}) QVERIFY(db.insertQso(decolog::core::AdifRecord{{"CALL",call},{"QSO_DATE","20261231"},{"TIME_ON","2300"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET qso_datetime_on=CASE call WHEN 'K1AAA' THEN '2027-01-01T01:10:00+02:00' ELSE '2026-12-31T23:20:00Z' END")); }
        QByteArray output; QVERIFY2(launch(dir,"activityutcprobe",output,5000),output.constData());
        QVERIFY2(output.contains("PROBE UTC grouping restored [\"day\",\"hour\"]"),output.constData());
        QVERIFY2(output.contains("\"d0\":\"2026-12-31\"") && output.contains("\"d1\":\"23\"") && output.contains("\"value\":2"),output.constData());
        QVERIFY2(!output.contains("TypeError"),output.constData());
    }

    void watchedCampaignRecognizesOffsetQsoAtUtcBoundary()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        {
            LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto now=QDateTime::currentDateTimeUtc();
            dxcampaign::Campaign c; c.title="UTC watch"; c.calls={"3Y0J"}; c.start=now.date(); c.end=now.date();
            c.source="fixture"; c.verifiedAt=now; c.bands={"20m","40m","15m"}; c.modes={"CW"}; c.watched=true; c.watchGoalsOnly=true;
            c.goals={{"20m","CW","worked"}}; QString error; QVERIFY2(dxcampaign::save(db,c,&error),qPrintable(error));
            auto r=db.insertQso(AdifRecord{{"CALL","3Y0J"},{"QSO_DATE",now.date().toString("yyyyMMdd")},{"TIME_ON","2230"},{"BAND","20m"},{"MODE","CW"}},"fixture",{},true,0,false); QVERIFY(r.id>0);
            QSqlQuery q(db.connection()); q.prepare("UPDATE qso SET qso_datetime_on=? WHERE id=?"); q.addBindValue(now.date().addDays(1).toString(Qt::ISODate)+"T00:30:00+02:00"); q.addBindValue(r.id); QVERIFY(q.exec());
            QVERIFY(db.insertQso(AdifRecord{{"CALL","K1ZZZ"},{"QSO_DATE",now.date().toString("yyyyMMdd")},{"TIME_ON","1200"},{"BAND","40m"},{"MODE","CW"}},"fixture",{},true,0,false).id>0);
        }
        QByteArray output; QVERIFY2(launch(dir,"dxgoalwatchprobe",output,5500,true),output.constData());
        QVERIFY2(output.contains("PROBE dxgoalwatch done"),output.constData());
        QVERIFY2(output.count("[activity] DXCAMPAIGN|highlight|")==0,output.constData());
    }

    void watchedCampaignCanAlertOnlyForOpenGoals()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto now=QDateTime::currentDateTimeUtc();
          dxcampaign::Campaign c; c.title="Goal watch"; c.calls={"3Y0J","3Y0K"}; c.start=now.date().addDays(-1); c.end=now.date().addDays(1);
          c.source="synthetic"; c.verifiedAt=now; c.bands={"20m","40m","15m"}; c.modes={"CW"}; c.watched=true; c.watchGoalsOnly=true;
          c.goals={{"20m","CW","worked"},{"40m","CW","confirmed"}}; QString error; QVERIFY2(dxcampaign::save(db,c,&error),qPrintable(error));
          for (const char* band : {"20m","40m"}) QVERIFY(db.insertQso(AdifRecord{{"CALL","3Y0J"},{"QSO_DATE",now.date().toString("yyyyMMdd")},{"TIME_ON","1200"},{"BAND",band},{"MODE","CW"}},"import").id>0); }
        QByteArray output; QVERIFY2(launch(dir,"dxgoalwatchprobe",output,5500,true),output.constData());
        QVERIFY2(output.contains("PROBE dxgoalwatch done"),output.constData());
        QCOMPARE(output.count("[activity] DXCAMPAIGN|highlight|"),1);
        const auto activityLines = output.split('\n');
        QByteArray alert;
        for (const auto &line : activityLines)
            if (line.contains("[activity] DXCAMPAIGN|highlight|")) alert = line;
        QVERIFY2(alert.contains("Goal watch: 3Y0J") && alert.contains("40m") && !alert.contains("20m") && !alert.contains("15m") && !alert.contains("3Y0K"), output.constData());
        QByteArray reopened; QVERIFY2(launch(dir,"dxgoalwatchprobe",reopened,5500,true),reopened.constData());
        QCOMPARE(reopened.count("[activity] DXCAMPAIGN|highlight|"),0);
    }
    void damagedCampaignDoesNotSuppressHealthyWatch()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile p; p.name="A"; p.stationCallsign="9H1AA"; p.isDefault=true;
          QCOMPARE(db.saveStationProfile(p),qint64(1)); const auto now=QDateTime::currentDateTimeUtc();
          dxcampaign::Campaign c; c.title="Healthy"; c.calls={"3Y0J"}; c.start=now.date().addDays(-1); c.end=now.date().addDays(1);
          c.source="fixture"; c.verifiedAt=now; c.bands={"20m"}; c.modes={"CW"}; c.watched=true; c.stationProfileId=1;
          QString error; QVERIFY2(dxcampaign::save(db,c,&error),qPrintable(error));
          QSqlQuery q(db.connection()); QVERIFY(q.exec("INSERT INTO app_setting(key,value) VALUES('dx_campaign.broken','not json')")); }
        QByteArray output; QVERIFY2(launch(dir,"dxcampaignwatchprobe",output,5000,true),output.constData());
        QVERIFY2(output.contains("Healthy: 3Y0J") && output.contains("[activity] DXCAMPAIGN|warning|"),output.constData());
        QCOMPARE(output.count("[activity] DXCAMPAIGN|highlight|"),1);
    }
    void watchedCampaignAlertsRespectFiltersProfileAndRestart()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile a; a.name="A"; a.stationCallsign="9H1AA"; a.isDefault=true;
          StationProfile b; b.name="B"; b.stationCallsign="9H1BB"; const qint64 first=db.saveStationProfile(a),second=db.saveStationProfile(b); QCOMPARE(first,qint64(1)); QCOMPARE(second,qint64(2));
          const auto now=QDateTime::currentDateTimeUtc(); dxcampaign::Campaign c; c.title="Tracked"; c.calls={"3Y0J","3Y0K"}; c.start=now.date().addDays(-1); c.end=now.date().addDays(1);
          c.source="synthetic"; c.verifiedAt=now; c.bands={"20m"}; c.modes={"CW"}; c.watched=true; c.stationProfileId=first;
          QString error; QVERIFY2(dxcampaign::save(db,c,&error),qPrintable(error));
          c.id.clear(); c.revision=0; c.title="Other profile"; c.calls={"3Y0P"}; c.stationProfileId=second; QVERIFY(dxcampaign::save(db,c,&error));
          c.id.clear(); c.revision=0; c.title="Not watched"; c.calls={"3Y0J"}; c.watched=false; c.stationProfileId=first; QVERIFY(dxcampaign::save(db,c,&error));
          c.id.clear(); c.revision=0; c.title="Archived"; c.watched=true; c.archived=true; QVERIFY(dxcampaign::save(db,c,&error)); }
        QByteArray output; QVERIFY2(launch(dir,"dxcampaignwatchprobe",output,5000,true),output.constData());
        QCOMPARE(output.count("[activity] DXCAMPAIGN|highlight|"),2);
        QVERIFY2(output.contains("Tracked: 3Y0J") && output.contains("Other profile: 3Y0P"),output.constData());
        QVERIFY2(!output.contains("Not watched:") && !output.contains("Archived:") && !output.contains("Tracked: 3Y0K"),output.constData());
        QByteArray reopened; QVERIFY2(launch(dir,"dxcampaignwatchprobe",reopened,5000,true),reopened.constData());
        QCOMPARE(reopened.count("[activity] DXCAMPAIGN|highlight|"),2);
    }
    void dxCampaignShowsOnlyMatchingFilteredRankedSpots()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); dxcampaign::Campaign c;
          const auto now=QDateTime::currentDateTimeUtc(); c.title="Live fixture"; c.calls={"3Y0J","3Y0K"}; c.start=now.date().addDays(-1); c.end=now.date().addDays(1);
          c.source="synthetic"; c.verifiedAt=now; c.bands={"20m","40m"}; c.modes={"CW"}; c.goals={{"20m","CW","worked"},{"40m","CW","worked"}};
          QVERIFY(db.insertQso(AdifRecord{{"CALL","3Y0J"},{"QSO_DATE",now.date().toString("yyyyMMdd")},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"import").id>0);
          QString error; QVERIFY2(dxcampaign::save(db,c,&error),qPrintable(error)); }
        QByteArray output; QVERIFY2(launch(dir,"dxcampaignspotprobe",output,6000),output.constData());
        QVERIFY2(output.contains("PROBE dxspots matching") && output.contains("\"call\":\"3Y0J\"") && output.contains("\"spotKey\":\"3Y0J|20m|CW\""),output.constData());
        QVERIFY2(output.contains("PROBE dxspots goalorder 3Y0K:true,3Y0J:false"),output.constData());
        QVERIFY2(output.contains("PROBE dxspots rendered 3Y0K") && output.contains("PROBE dxspots filtered []"),output.constData());
        QVERIFY2(!output.contains("\"call\":\"K1XYZ\"") && !output.contains("TypeError"),output.constData());
    }
    void benchmarkDxCampaignMatrixExternalWrites()
    {
        if (!qEnvironmentVariableIsSet("DECOLOG_BENCH_DX_MATRIX")) QSKIP("Opt-in synthetic large-log benchmark");
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const auto path=dir.filePath("test.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); dxcampaign::Campaign c; c.title="Benchmark"; c.calls={"ZZ1AAA"}; c.start=QDate(2026,1,1); c.end=QDate(2026,1,7);
          c.source="fixture"; c.verifiedAt=QDateTime::fromString("2025-12-31T10:00:00Z",Qt::ISODate); c.bands={"20m"}; c.modes={"CW"}; QString error; QVERIFY2(dxcampaign::save(db,c,&error),qPrintable(error));
          QSqlQuery q(db.connection()); QVERIFY2(q.exec("WITH RECURSIVE n(i) AS (SELECT 0 UNION ALL SELECT i+1 FROM n WHERE i<99999) INSERT INTO qso(uuid,call,qso_datetime_on,band,mode,created_at,updated_at) SELECT printf('bench-%d',i),'ZZ1AAA','2026-01-03T12:00:00Z','20m','CW','2026-01-03T12:00:00Z','2026-01-03T12:00:00Z' FROM n"),qPrintable(q.lastError().text())); }
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software"); env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","13000");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show","dxmatrixperfprobe","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE dxmatrixperf ready") && timer.elapsed()<30000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(100); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE dxmatrixperf ready") && output.contains("\"worked\":100000"),output.constData());
        { LogDatabase writer; QVERIFY(writer.open(path)); for(int i=0;i<6;++i) {
            const auto record=writer.insertQso({{"CALL","ZZ1AAA"},{"QSO_DATE","20260103"},{"TIME_ON",QStringLiteral("13%1").arg(i,2,10,QChar('0'))},{"BAND","20m"},{"MODE","CW"}},"fixture",{},false,0,false);
            QVERIFY2(record.status==InsertResult::Status::Inserted,qPrintable(record.message)); QThread::msleep(200);
          } }
        QVERIFY(app.waitForFinished(25000)); output+=app.readAll(); QCOMPARE(app.exitStatus(),QProcess::NormalExit); QCOMPARE(app.exitCode(),0);
        const auto marker=QByteArray("PROBE dxmatrixperf result "); const auto index=output.indexOf(marker); QVERIFY2(index>=0,output.constData());
        const auto json=QJsonDocument::fromJson(output.mid(index+marker.size()).split('\n').first()).object();
        QVERIFY2(!json.value("rows").toArray().isEmpty(),output.constData());
        QVERIFY2(json.value("beats").toInt()>30 && !json.value("busy").toBool() && json.value("error").toString().isEmpty() &&
            json.value("rows").toArray().first().toObject().value("worked").toInt()==100006,output.constData());
        qInfo("DX_MATRIX_BENCH qso=100000 writes=6 beats=%d max_gap_ms=%.0f",json.value("beats").toInt(),json.value("maxGapMs").toDouble());
    }
    void dxCampaignMatrixDiscardsInFlightExternalWrite()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const auto path=dir.filePath("test.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); dxcampaign::Campaign c; c.title="Spring"; c.calls={"ZZ1AAA"};
          c.start=QDate(2026,1,1); c.end=QDate(2026,1,7); c.source="fixture"; c.verifiedAt=QDateTime::fromString("2025-12-31T10:00:00Z",Qt::ISODate);
          c.bands={"20m"}; c.modes={"CW"}; c.goals={{"20m","CW","worked"}}; QString error; QVERIFY2(dxcampaign::save(db,c,&error),qPrintable(error)); }
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","9000"); env.insert("DECOLOG_TEST_DX_MATRIX_TRACE","1");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show","dxmatrixraceprobe","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE dxmatrixrace worker worked=0") && timer.elapsed()<15000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(100); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE dxmatrixrace worker worked=0") && !output.contains("PROBE dxmatrixrace resumed"),output.constData());
        { LogDatabase writer; QVERIFY(writer.open(path)); QVERIFY(writer.insertQso({{"CALL","ZZ1AAA"},{"QSO_DATE","20260103"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0); }
        QVERIFY(app.waitForFinished(20000)); output+=app.readAll(); QCOMPARE(app.exitStatus(),QProcess::NormalExit); QCOMPARE(app.exitCode(),0);
        const auto published=output.mid(output.indexOf("PROBE dxmatrixrace resumed"));
        for (const auto& line:published.split('\n')) if (line.contains("PROBE dxmatrixrace published")) QVERIFY2(!line.contains("\"worked\":0"),output.constData());
        QVERIFY2(published.contains("PROBE dxmatrixrace result") && published.contains("\"worked\":1") && !published.contains("TypeError"),output.constData());
    }
    void dxCampaignMatrixRefreshesOnExternalWrite()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const auto path=dir.filePath("test.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); dxcampaign::Campaign c; c.title="Spring"; c.calls={"ZZ1AAA"};
          c.start=QDate(2026,1,1); c.end=QDate(2026,1,7); c.source="fixture";
          c.verifiedAt=QDateTime::fromString("2025-12-31T10:00:00Z",Qt::ISODate); c.bands={"20m"}; c.modes={"CW"}; c.goals={{"20m","CW","worked"}};
          QString error; QVERIFY2(dxcampaign::save(db,c,&error),qPrintable(error)); }
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software"); env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","8000");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show","dxmatrixexternalprobe","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE dxmatrixexternal ready") && timer.elapsed()<15000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(100); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE dxmatrixexternal ready") && output.contains("\"worked\":0"),output.constData());
        { LogDatabase writer; QVERIFY(writer.open(path)); QVERIFY(writer.insertQso({{"CALL","ZZ1AAA"},{"QSO_DATE","20260103"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0); }
        QVERIFY(app.waitForFinished(20000)); output+=app.readAll(); QCOMPARE(app.exitStatus(),QProcess::NormalExit); QCOMPARE(app.exitCode(),0);
        const auto result=output.mid(output.indexOf("PROBE dxmatrixexternal result"));
        QVERIFY2(result.contains("\"worked\":1") && result.contains("\"needed\":false") && !result.contains("TypeError"),output.constData());
    }
    void dxCampaignMatrixRejectsReplacedLog()
    {
#ifndef Q_OS_UNIX
        QSKIP("This fixture replaces an open file and is currently tested on Unix only");
#else
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","en"); settings.sync(); }
        const auto path=dir.filePath("test.sqlite"), copy=dir.filePath("copy.sqlite"), moved=dir.filePath("original.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); dxcampaign::Campaign c; c.title="Spring"; c.calls={"ZZ1AAA"};
          c.start=QDate(2026,1,1); c.end=QDate(2026,1,7); c.source="fixture";
          c.verifiedAt=QDateTime::fromString("2025-12-31T10:00:00Z",Qt::ISODate); c.bands={"20m"}; c.modes={"CW"}; QString error; QVERIFY2(dxcampaign::save(db,c,&error),qPrintable(error)); }
        QVERIFY(QFile::copy(path,copy));
        { LogDatabase db; QVERIFY(db.open(copy)); QVERIFY(db.insertQso({{"CALL","ZZ1AAA"},{"QSO_DATE","20260103"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0); }
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software"); env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","7000");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show","dxmatrixcontextprobe","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE dxmatrix ready") && timer.elapsed()<15000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(100); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE dxmatrix ready") && output.contains("\"worked\":0"),output.constData());
        QVERIFY(QFile::rename(path,moved)); QVERIFY(QFile::copy(copy,path));
        QVERIFY(app.waitForFinished(20000)); output+=app.readAll(); QCOMPARE(app.exitStatus(),QProcess::NormalExit); QCOMPARE(app.exitCode(),0);
        QVERIFY2(output.contains("PROBE dxmatrix result {\"error\":\"Log changed\",\"rows\":[]}") && !output.contains("TypeError"),output.constData());
#endif
    }
    void dxCampaignDateReviewRejectsReplacedLog()
    {
#ifndef Q_OS_UNIX
        QSKIP("This fixture replaces an open file and is currently tested on Unix only");
#else
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","en"); settings.sync(); }
        const auto path=dir.filePath("test.sqlite"), copy=dir.filePath("copy.sqlite"), moved=dir.filePath("original.sqlite"); QString id;
        { LogDatabase db; QVERIFY(db.open(path)); dxcampaign::Campaign c; c.title="Spring"; c.calls={"ZZ1AAA"};
          c.start=QDate(2026,1,1); c.end=QDate(2026,1,7); c.source="fixture";
          c.verifiedAt=QDateTime::fromString("2025-12-31T10:00:00Z",Qt::ISODate); c.bands={"20m"}; c.modes={"CW"};
          QString error; QVERIFY2(dxcampaign::save(db,c,&error),qPrintable(error)); id=c.id; }
        QVERIFY(QFile::copy(path,copy)); QProcessEnvironment env=QProcessEnvironment::systemEnvironment();
        env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software"); env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","7000");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show","dxdatescontextprobe","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE dxcontext ready") && timer.elapsed()<15000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(100); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE dxcontext ready true"),output.constData());
        QVERIFY(QFile::rename(path,moved)); QVERIFY(QFile::copy(copy,path));
        QVERIFY(app.waitForFinished(20000)); output+=app.readAll(); QCOMPARE(app.exitStatus(),QProcess::NormalExit); QCOMPARE(app.exitCode(),0);
        QVERIFY2(output.contains("PROBE dxcontext result true") && output.contains("The log changed; reopen the campaign review.") && !output.contains("TypeError"),output.constData());
        LogDatabase reopened; QVERIFY(reopened.open(path)); const auto campaign=dxcampaign::load(reopened,id); QVERIFY(campaign); QCOMPARE(campaign->end,QDate(2026,1,7));
#endif
    }
    void dxCampaignDateReviewRejectsReplacedProfile()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QString id; qint64 profile=0;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile p; p.name="Station"; p.stationCallsign="K1AAA"; profile=db.saveStationProfile(p); QVERIFY(profile>0);
          dxcampaign::Campaign c; c.title="Spring"; c.calls={"ZZ1AAA"}; c.start=QDate(2026,1,1); c.end=QDate(2026,1,7); c.source="fixture";
          c.verifiedAt=QDateTime::fromString("2025-12-31T10:00:00Z",Qt::ISODate); c.bands={"20m"}; c.modes={"CW"}; c.stationProfileId=profile;
          QString error; QVERIFY(dxcampaign::save(db,c,&error)); id=c.id; }
        auto env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","6500");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",dir.filePath("test.sqlite"),"--port","0","--show","dxdatescontextprobe","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE dxcontext ready true") && timer.elapsed()<12000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(100); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE dxcontext ready true"),output.constData());
        { LogDatabase external; QVERIFY(external.openExistingReadWrite(dir.filePath("test.sqlite"))); QSqlQuery q(external.connection());
          q.prepare("UPDATE station_profile SET uuid='replacement-profile' WHERE id=?"); q.addBindValue(profile); QVERIFY(q.exec()); QCOMPARE(q.numRowsAffected(),qint64(1)); }
        QVERIFY(app.waitForFinished(15000)); output+=app.readAll(); QCOMPARE(app.exitCode(),0);
        QVERIFY2(output.contains("PROBE dxcontext result true"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto current=dxcampaign::load(db,id); QVERIFY(current);
        QCOMPARE(current->revision,1); QCOMPARE(current->end,QDate(2026,1,7));
    }
    void dxCampaignDateReviewChangesOnlyChosenExpedition()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QString firstId, secondId;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          dxcampaign::Campaign c; c.title="Spring"; c.calls={"ZZ1AAA"}; c.start=QDate(2026,1,1); c.end=QDate(2026,1,7);
          c.source="original source"; c.verifiedAt=QDateTime::fromString("2025-12-31T10:00:00Z",Qt::ISODate); c.bands={"20m"}; c.modes={"CW"}; c.watched=true; c.watchGoalsOnly=true;
          QString error; QVERIFY2(dxcampaign::save(db,c,&error),qPrintable(error)); firstId=c.id;
          c.id.clear(); c.revision=0; c.title="Autumn"; c.start=QDate(2026,10,1); c.end=QDate(2026,10,7); c.watched=false;
          QVERIFY2(dxcampaign::save(db,c,&error),qPrintable(error)); secondId=c.id;
          QVERIFY(db.insertQso(AdifRecord{{"CALL","ZZ1AAA"},{"QSO_DATE","20260108"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"import").id>0); }
        QByteArray output; QVERIFY2(launch(dir,"dxdatesprobe",output,7000),output.constData());
        QVERIFY2(output.contains("PROBE dxdates before") && output.contains("PROBE dxdates comparison") && output.contains("2026-01-07") && output.contains("2026-01-10"),output.constData());
        QVERIFY2(output.contains("PROBE dxdates cancel true") && output.contains("PROBE dxdates stale true") && output.contains("reload before saving"),output.constData());
        QVERIFY2(output.contains("PROBE dxdates after") && output.contains("PROBE dxdates matrix") && output.contains("\"worked\":1"),output.constData());
        QVERIFY2(!output.contains("TypeError"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
        const auto first=dxcampaign::load(db,firstId), second=dxcampaign::load(db,secondId); QVERIFY(first && second);
        QCOMPARE(first->end,QDate(2026,1,10)); QCOMPARE(first->revision,3); QCOMPARE(first->calls,QStringList({"ZZ1AAA"})); QVERIFY(first->watched); QVERIFY(first->watchGoalsOnly);
        QCOMPARE(first->source,QString("https://www.danplanet.com/dxcal.ics")); QCOMPARE(first->verifiedAt.toString(Qt::ISODate),QString("2026-01-09T10:00:00Z"));
        QCOMPARE(second->end,QDate(2026,10,7)); QCOMPARE(second->revision,1); QCOMPARE(second->source,QString("original source")); QCOMPARE(db.qsoCount(),1);
    }
    void dxCampaignHistoryCanBeReviewedAsDraft()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QString id;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); dxcampaign::Campaign c;
          c.title="Original"; c.calls={"ZZ1AAA"}; c.start=QDate(2026,1,1); c.end=QDate(2026,1,7); c.source="fixture";
          c.verifiedAt=QDateTime::fromString("2025-12-31T10:00:00Z",Qt::ISODate); c.bands={"20m"}; c.modes={"CW"}; c.watched=true; c.watchGoalsOnly=true; c.goals={{"20m","CW","confirmed"}};
          QString error; QVERIFY(dxcampaign::save(db,c,&error)); id=c.id; c.title="Current"; c.end=QDate(2026,1,10); c.watched=false; c.watchGoalsOnly=false; c.goals.clear(); QVERIFY(dxcampaign::save(db,c,&error)); }
        QByteArray output; QVERIFY2(launch(dir,"dxcampaignhistorydraftprobe",output,5000),output.constData());
        QVERIFY2(output.contains("PROBE dxhistorydraft cancel=true") && output.contains("PROBE dxhistorydraft loaded=true unchanged=true") && output.contains("PROBE dxhistorydraft stale=true") && output.contains("PROBE dxhistorydraft saved=true"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto current=dxcampaign::load(db,id); QVERIFY(current);
        QCOMPARE(current->revision,4); QCOMPARE(current->basedOnRevision,1); QCOMPARE(current->title,QString("Original")); QCOMPARE(current->end,QDate(2026,1,7)); QVERIFY(current->watched); QVERIFY(current->watchGoalsOnly);
        QCOMPARE(current->goals.size(),1); QCOMPARE(current->goals.first().target,QString("confirmed"));
        QString error; const auto history=dxcampaign::history(db,id,4,10,&error); QCOMPARE(history.size(),3);
        QCOMPARE(history.first().title,QString("Concurrent")); QCOMPARE(history.at(1).title,QString("Current")); QCOMPARE(db.qsoCount(),qint64(0));
    }

    void dxCampaignEditorRejectsRemovedProfile()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QString id; qint64 profile=0;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile p; p.name="Station"; p.stationCallsign="K1AAA"; profile=db.saveStationProfile(p); QVERIFY(profile>0);
          dxcampaign::Campaign c; c.title="Current"; c.calls={"ZZ1AAA"}; c.start=QDate(2026,1,1); c.end=QDate(2026,1,7); c.source="fixture";
          c.verifiedAt=QDateTime::fromString("2025-12-31T10:00:00Z",Qt::ISODate); c.bands={"20m"}; c.modes={"CW"}; c.stationProfileId=profile;
          QString error; QVERIFY(dxcampaign::save(db,c,&error)); id=c.id; }
        QByteArray output; QVERIFY2(launch(dir,"dxcampaignprofileprobe",output,5000),output.constData());
        QVERIFY2(output.contains("PROBE dxcampaignprofile removed=true rejected=true revision=1"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto current=dxcampaign::load(db,id); QVERIFY(current);
        QCOMPARE(current->revision,1); QCOMPARE(current->stationProfileId,profile);
    }
    void dxCampaignHistoryDraftRejectsMissingProfile()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QString id;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile p; p.name="Old station"; p.stationCallsign="K1AAA"; const auto profile=db.saveStationProfile(p); QVERIFY(profile>0); dxcampaign::Campaign c;
          c.title="Original"; c.calls={"ZZ1AAA"}; c.start=QDate(2026,1,1); c.end=QDate(2026,1,7); c.source="fixture";
          c.verifiedAt=QDateTime::fromString("2025-12-31T10:00:00Z",Qt::ISODate); c.bands={"20m"}; c.modes={"CW"}; c.stationProfileId=profile;
          QString error; QVERIFY(dxcampaign::save(db,c,&error)); id=c.id; c.title="Current"; c.stationProfileId=0; QVERIFY(dxcampaign::save(db,c,&error)); QVERIFY(db.deleteStationProfile(profile)); }
        QByteArray output; QVERIFY2(launch(dir,"dxcampaignhistorydraftprobe",output,5000),output.constData());
        QVERIFY2(output.contains("PROBE dxhistorydraft loaded=false unchanged=true") &&
                 (output.contains("The previous station profile is unavailable") || output.contains("Il profilo stazione precedente non")),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto current=dxcampaign::load(db,id); QVERIFY(current);
        QCOMPARE(current->revision,2); QCOMPARE(current->title,QString("Current")); QCOMPARE(current->stationProfileId,qint64(0));
    }

    void dxCampaignHistoryDraftRejectsExternallyRemovedProfile()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QString id; qint64 profile=0;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile p; p.name="Old station"; p.stationCallsign="K1AAA"; profile=db.saveStationProfile(p); QVERIFY(profile>0);
          dxcampaign::Campaign c; c.title="Original"; c.calls={"ZZ1AAA"}; c.start=QDate(2026,1,1); c.end=QDate(2026,1,7); c.source="fixture";
          c.verifiedAt=QDateTime::fromString("2025-12-31T10:00:00Z",Qt::ISODate); c.bands={"20m"}; c.modes={"CW"}; c.stationProfileId=profile;
          QString error; QVERIFY(dxcampaign::save(db,c,&error)); id=c.id; c.title="Current"; c.stationProfileId=0; QVERIFY(dxcampaign::save(db,c,&error)); }
        auto env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","7500");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",dir.filePath("test.sqlite"),"--port","0","--show","dxcampaignhistoryexternalprofileprobe","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE dxhistoryprofile ready id=") && timer.elapsed()<12000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(100); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE dxhistoryprofile ready id="+QByteArray::number(profile)),output.constData());
        { LogDatabase external; QVERIFY(external.openExistingReadWrite(dir.filePath("test.sqlite"))); QSqlQuery q(external.connection());
          q.prepare("UPDATE station_profile SET deleted=1 WHERE id=?"); q.addBindValue(profile); QVERIFY(q.exec()); QCOMPARE(q.numRowsAffected(),qint64(1)); }
        QVERIFY(app.waitForFinished(15000)); output+=app.readAll(); QCOMPARE(app.exitCode(),0);
        QVERIFY2(output.contains("PROBE dxhistoryprofile rejected=true revision=2"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto current=dxcampaign::load(db,id); QVERIFY(current);
        QCOMPARE(current->revision,2); QCOMPARE(current->title,QString("Current")); QCOMPARE(current->stationProfileId,qint64(0));
    }

    void dxCampaignHistoryDraftRejectsProfileRemovedAfterReview()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QString id; qint64 profile=0;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile p; p.name="Old station"; p.stationCallsign="K1AAA"; profile=db.saveStationProfile(p); QVERIFY(profile>0);
          dxcampaign::Campaign c; c.title="Original"; c.calls={"ZZ1AAA"}; c.start=QDate(2026,1,1); c.end=QDate(2026,1,7); c.source="fixture";
          c.verifiedAt=QDateTime::fromString("2025-12-31T10:00:00Z",Qt::ISODate); c.bands={"20m"}; c.modes={"CW"}; c.stationProfileId=profile;
          QString error; QVERIFY(dxcampaign::save(db,c,&error)); id=c.id; c.title="Current"; c.stationProfileId=0; QVERIFY(dxcampaign::save(db,c,&error)); }
        QByteArray output; QVERIFY2(launch(dir,"dxcampaignhistoryprofileprobe",output,5000),output.constData());
        QVERIFY2(output.contains("PROBE dxhistorydraft loaded=true unchanged=true") && output.contains("profileRemoved=true rejected=true revision=2"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto current=dxcampaign::load(db,id); QVERIFY(current);
        QCOMPARE(current->revision,2); QCOMPARE(current->title,QString("Current")); QCOMPARE(current->stationProfileId,qint64(0));
    }

    void dxCampaignHistoryPageNavigation()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); dxcampaign::Campaign c;
          c.title="Pages"; c.calls={"ZZ1AAA"}; c.start=QDate(2026,1,1); c.end=QDate(2026,1,7); c.source="fixture";
          c.verifiedAt=QDateTime::fromString("2025-12-31T10:00:00Z",Qt::ISODate); c.bands={"20m"}; c.modes={"CW"}; QString error;
          QVERIFY(dxcampaign::save(db,c,&error)); for (int i=0;i<55;++i) { c.title=QString("Pages %1").arg(i); QVERIFY2(dxcampaign::save(db,c,&error),qPrintable(error)); } }
        QByteArray output; QVERIFY2(launch(dir,"dxcampaignhistoryprobe",output,5000),output.constData());
        const auto marker=QByteArray("PROBE dxhistory pages "); const int index=output.indexOf(marker); QVERIFY2(index>=0,output.constData());
        const auto page=QJsonDocument::fromJson(output.mid(index+marker.size()).split('\n').first()).object();
        QCOMPARE(page.value("first").toInt(),55); QCOMPARE(page.value("older").toInt(),5); QCOMPARE(page.value("back").toInt(),55); QVERIFY(page.value("error").toString().isEmpty());
    }
    void dxCampaignHistoryIsVisibleAfterRestart()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); dxcampaign::Campaign c;
          c.title="History"; c.calls={"ZZ1AAA"}; c.start=QDate(2026,1,1); c.end=QDate(2026,1,7); c.source="fixture";
          c.verifiedAt=QDateTime::fromString("2025-12-31T10:00:00Z",Qt::ISODate); c.bands={"20m"}; c.modes={"CW"}; QString error;
          QVERIFY2(dxcampaign::save(db,c,&error),qPrintable(error)); c.calls << "ZZ1BBB"; c.end=QDate(2026,1,10); QVERIFY2(dxcampaign::save(db,c,&error),qPrintable(error)); }
        for (const char* language : {"en", "it"}) {
            { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language",language); settings.sync(); }
            QByteArray output; QVERIFY2(launch(dir,"dxcampaignhistoryprobe",output,5000),output.constData());
            QVERIFY2(output.contains("PROBE dxhistory") && output.contains("\"visible\":true") && output.contains("2026-01-07") && output.contains("ZZ1AAA") && !output.contains("\"rendered\":\"\"") && !output.contains("TypeError"),output.constData());
            QVERIFY2(output.contains(QByteArray(language)=="it" ? "Revisione 1" : "Revision 1"),output.constData());
            QVERIFY2(output.contains(QByteArray(language)=="it" ? "Sostituita il (UTC): 20" : "Replaced at (UTC): 20"),output.constData());
        }
    }
    void dxCampaignCalendarCreatesEditablePersistentMatrix()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          const auto a=db.insertQso(AdifRecord{{"CALL","ZZ1AAA"},{"QSO_DATE","20260102"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"import"); QVERIFY(a.id>0);
          const auto b=db.insertQso(AdifRecord{{"CALL","ZZ1BBB"},{"QSO_DATE","20260103"},{"TIME_ON","1200"},{"BAND","40m"},{"MODE","FT8"}},"import"); QVERIFY(b.id>0);
          QslState card; card.service="card"; card.rcvd="Y"; QVERIFY(db.setCardState(b.id,card)); }
        QByteArray output; QVERIFY2(launch(dir,"dxcampaignprobe",output,12000),output.constData());
        QVERIFY2(output.contains("PROBE dxcampaign saved") && output.contains("ZZ1AAA") && output.contains("ZZ1BBB"),output.constData());
        QVERIFY2(output.contains("PROBE dxcampaign matrix") && output.contains("\"confirmed\":1") && output.contains("\"worked\":1"),output.constData());
        QVERIFY2(output.contains("PROBE dxcampaign goal draft") && output.contains("PROBE dxcampaign goal open") && output.contains("\"needed\":true"),output.constData());
        QVERIFY2(output.contains("PROBE dxcampaign archived true") && output.contains("PROBE dxcampaign reopened true"),output.constData());
        QVERIFY2(output.contains("PROBE dxcampaign new confirmation [{\"band\":\"20m\",\"confirmed\":1,\"mode\":\"CW\",\"needed\":false"),output.constData());
        QVERIFY2(!output.contains("TypeError"),output.constData());
        QByteArray restored; QVERIFY2(launch(dir,"dxcampaignrestoreprobe",restored,5000),restored.constData());
        QVERIFY2(restored.contains("PROBE dxcampaign restored matrix") && restored.contains("PROBE dxcampaign rendered 20m · CW · confirmed (1/1)"),restored.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QString error; const auto campaigns=dxcampaign::list(db,&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(campaigns.size(),1); QCOMPARE(campaigns.first().calls.size(),2);
        QCOMPARE(campaigns.first().source,QString("https://www.danplanet.com/dxcal.ics")); QCOMPARE(campaigns.first().revision,4); QVERIFY(!campaigns.first().archived); QVERIFY(campaigns.first().watched); QVERIFY(campaigns.first().watchGoalsOnly);
        QCOMPARE(campaigns.first().goals.size(),1); QCOMPARE(campaigns.first().goals.first().target,QString("confirmed"));
    }
    void roverReadFailurePreventsImplicitLocator()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","en"); settings.sync(); }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); RoverSession rover(&db); QVERIFY(rover.start("Trip","JN71"));
          QSqlQuery q(db.connection()); QVERIFY(q.exec("DROP TABLE rover_position")); }
        QByteArray output; QVERIFY2(launch(dir,"roverreaderrorprobe",output,4000),output.constData());
        QVERIFY2(output.contains("PROBE rover read error=Cannot read rover session:") && output.contains("count=0"),output.constData());
    }
    void qslImportExposesAmbiguousConfirmations()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","en"); settings.sync(); }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          QVERIFY(db.insertQso(AdifRecord{{"CALL","K1ABC"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id==1);
          QVERIFY(db.insertQso(AdifRecord{{"CALL","K1OTHER"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id==2);
          QVERIFY(db.insertQso(AdifRecord{{"CALL","K1ABC"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture",{},true,0,false).id==3);
          QVERIFY(db.softDeleteQso(3));
          db.setSetting("qsl.import_summary",R"({"runs":[{"label":"LoTW","when":"2026-01-01","confirmed":0,"already":0,"notFound":1,"ambiguous":1,"invalid":2,"databaseErrors":3}],"rows":[{"kind":"ambiguous","label":"LoTW","service":"lotw","call":"K1ABC","band":"20m","mode":"CW","utc":"2026-01-01","reason":"Multiple candidates","candidateIds":[1,2]},{"kind":"invalid","label":"LoTW","service":"lotw","call":"K1BAD","reason":"Confirmation has an unrecognized receive frequency; review it before matching"},{"kind":"database_error","label":"LoTW","service":"lotw","call":"K1ERR","reason":"database failure"},{"kind":"notfound","label":"LoTW","service":"lotw","call":"K1SAT","reason":"no QSO with this call within 30 minutes on this band and mode for satellite FO-29"}]})"); }
        QByteArray output; QVERIFY2(launch(dir,"qslimportambiguousprobe",output,4000),output.constData());
        QVERIFY2(output.contains("PROBE qsl import ambiguous count=1 label=ambiguous") && output.contains("1 ambiguous") && output.contains("QSO IDs: 1, 2"),output.constData());
        QVERIFY2(output.contains("PROBE qsl import errors count=2 label=database error") && output.contains("2 invalid") && output.contains("3 database errors") && output.contains("unrecognized receive frequency"),output.constData());
        QVERIFY2(output.contains("PROBE qsl import notfound count=1") && output.contains("satellite FO-29"),output.constData());
        QVERIFY2(output.contains("PROBE qsl candidate valid=true stale=false error=This candidate has changed"),output.constData());
        QCOMPARE(output.count("PROBE qsl candidate opened=true"),4);
        QVERIFY2(output.contains("PROBE qsl candidate control visible=true enabled=true value=1"),output.constData());
        QVERIFY2(output.contains("PROBE qsl identity current=true edited=false replaced=false"),output.constData());
        QVERIFY2(output.contains("PROBE qsl deleted accepted=false"),output.constData());
        QVERIFY2(output.contains("PROBE qsl legacy no band accepted=true"),output.constData());
    }
    void wpxUnlimitedSelectorShowsSerialWarning()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        QByteArray output; QVERIFY2(launch(dir,"wpxunlimitedprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE wpx unlimited index=2 selected=UNLIMITED warning=true"),output.constData());
        QVERIFY2(output.contains("PROBE wpx single unlimited=-1 warning=false"),output.constData());
        QVERIFY2(!output.contains("TypeError") && !output.contains("ReferenceError"),output.constData());
    }
    void wpxSerialReviewShowsDuplicateInDesktop()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","en"); settings.sync(); }
        QByteArray output; QVERIFY2(launch(dir,"wpxserialreviewprobe",output,5000),output.constData());
        QVERIFY2(output.contains("PROBE wpx serial review") && output.contains("No repeated valid sent serials") &&
                 output.contains("Repeated sent serials (band / serial / count): 20m / 1 / 2") &&
                 output.contains("\"saved\":\"\"") && output.contains("\"cleared\":true"),output.constData());
        QVERIFY2(output.contains("PROBE wpx serial regression") && output.contains("20m / 2 / 1 / K1BBB"),output.constData());
        QVERIFY2(output.contains("PROBE wpx serial layout limited=true scrollable=true"),output.constData());
        QVERIFY2(!output.contains("TypeError") && !output.contains("ReferenceError"),output.constData());
    }
    void arrl10ProvisionalExportDesktop()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        QByteArray output; const QString path=dir.filePath("provisional.cbr");
        QVERIFY2(launch(dir,"arrl10exportprobe:"+path,output,5000),output.constData());
        QVERIFY2(output.contains("PROBE arrl10 provisional") && output.contains("\"before\":false") &&
                 output.contains("\"suggestionA\":\"2023-12-09T00:00:00Z\"") && output.contains("\"suggestionB\":\"2026-12-12T00:00:00Z\"") &&
                 output.contains("\"invalidCleared\":true") &&
                 output.contains("\"after\":true") && output.contains("\"error\":\"\"") &&
                 output.contains("\"headerReset\":true") &&
                 output.contains("\"logged\":\"\"") && output.contains("\"saved\":\"\"") &&
                 output.contains("\"edited\":\"\"") && output.contains("\"reset\":true") &&
                 output.contains("\"crossSave\":\"\"") && output.contains("cross-band") &&
                 output.contains("\"correctSave\":\"\"") && output.contains("\"retry\":\"\""),output.constData());
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); const QByteArray data=file.readAll();
        QVERIFY(data.contains("CONTEST: ARRL-10")); QVERIFY(!data.contains("CLAIMED-SCORE:"));
        QVERIFY2(!output.contains("TypeError") && !output.contains("ReferenceError"),output.constData());
    }
    void arrl10CabrilloCompactLayout()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QByteArray output;
        QVERIFY2(launch(dir,"arrl10layoutprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE arrl10 compact layout button=true scroll=true width=true actions=true"),output.constData());
    }
    void arrl10UncertainQsoReviewDesktop()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","en"); settings.sync(); }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          Activation session; session.active=true; session.kind=Activation::Kind::Contest; session.contestId="ARRL-10";
          session.sessionUuid="arrl-review-fixture"; session.startedAt=QDateTime::fromString("2020-12-01T00:00:00Z",Qt::ISODate);
          const QString json=QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(session.toMap())).toJson(QJsonDocument::Compact));
          db.setSetting("activation.session",json);
          QSqlQuery q(db.connection()); q.prepare("INSERT INTO activation_run(uuid,started_at,initial_json,last_json) VALUES(?,?,?,?)");
          q.addBindValue(session.sessionUuid); q.addBindValue("2020-12-01T00:00:00Z"); q.addBindValue(json); q.addBindValue(json); QVERIFY(q.exec());
          AdifRecord a{{"CALL","K1ABC"},{"QSO_DATE","20201212"},{"TIME_ON","120000"},{"BAND","10m"},{"MODE","CW"},
                       {"FREQ","28.025"},{"RST_SENT","599"},{"RST_RCVD","599"},{"STX_STRING","001"},{"SRX_STRING","CT"},
                       {"APP_DECOLOG_ACTIVATION_UUID",session.sessionUuid},{"APP_DECOLOG_ACTIVATION_REVIEW","PERIOD_UNCERTAIN"}};
          QVERIFY(db.insertQso(a,"fixture",{},true,0,false).id>0); }
        QByteArray output; const QString path=dir.filePath("reviewed.cbr");
        QVERIFY2(launch(dir,"arrl10uncertainprobe:"+path,output,5000),output.constData());
        QVERIFY2(output.contains("PROBE arrl10 uncertain") && output.contains("uncertain session assignment") && output.contains("\"visible\":true") && output.contains("\"opened\":true") &&
                 output.contains("\"resolved\":true") && output.contains("\"retry\":\"\""),output.constData());
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); QVERIFY(file.readAll().contains("K1ABC"));
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto reviewed=db.record(1); QVERIFY(reviewed);
        QVERIFY(reviewed->value("APP_DECOLOG_ACTIVATION_REVIEW").isEmpty()); QCOMPARE(reviewed->value("APP_DECOLOG_ACTIVATION_UUID"),QString("arrl-review-fixture"));
    }
    void qslAlternativesDesktopPagesAndInvalidates()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          for (int i=0;i<125;++i) QVERIFY(db.insertQso(AdifRecord{{"CALL",QString("K%1AA").arg(i)},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"}},"import").id>0);
          QslState card; card.service="card"; card.sent="Y"; QVERIFY(db.setCardState(60,card)); }
        QByteArray output; QVERIFY2(launch(dir,"qslpagesprobe",output,7000),output.constData());
        QVERIFY2(output.contains("PROBE qslpages first") && output.contains("\"total\":124") && output.contains("\"offset\":0"),output.constData());
        QVERIFY2(output.contains("PROBE qslpages next") && output.contains("\"offset\":50"),output.constData());
        QVERIFY2(output.contains("\"id\":60,\"pending\":true"),output.constData());
        QVERIFY2(output.contains("PROBE qslpages last") && output.contains("\"offset\":100"),output.constData());
        QVERIFY2(output.contains("PROBE qslpages invalidated true") && output.contains("Plan is no longer current"),output.constData());
        QVERIFY2(!output.contains("TypeError"),output.constData());
    }
    void qslPlannerGoalsFollowStationProfileAcrossRestart()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("qslPlanner/goalsJson",QStringLiteral("[\"wac\"]")); settings.sync(); }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          StationProfile a; a.name="A"; a.stationCallsign="K1AAA";
          StationProfile b; b.name="B"; b.stationCallsign="K1BBB";
          QCOMPARE(db.saveStationProfile(a),qint64(1)); QCOMPARE(db.saveStationProfile(b),qint64(2)); }
        QByteArray output; QVERIFY2(launch(dir,"qslscopesprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE qslscopes") && output.contains("\"first\":[\"dxcc\",\"waz\"]") &&
                 output.contains("\"secondInitial\":[\"wac\"]") && output.contains("\"second\":[\"vucc\"]") &&
                 output.contains("\"back\":[\"dxcc\",\"waz\"]") && output.contains("\"error\":\"\""),output.constData());
        QByteArray reopened; QVERIFY2(launch(dir,"qslscopesprobe:restore",reopened,4500),reopened.constData());
        QVERIFY2(reopened.contains("\"first\":[\"dxcc\",\"waz\"]") &&
                 reopened.contains("\"secondInitial\":[\"vucc\"]") && reopened.contains("\"back\":[\"dxcc\",\"waz\"]"),reopened.constData());
        QSettings settings(iniPath(dir),QSettings::IniFormat);
        QCOMPARE(settings.value("qslPlanner/goalsJson").toString(),QStringLiteral("[\"wac\"]"));
    }

    void qslGoalConflictCanBeReloadedAndRetried()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); StationProfile a; a.name="A"; a.stationCallsign="K1AAA";
          QCOMPARE(db.saveStationProfile(a),qint64(1)); QString error; QVERIFY(qslplanner::saveGoalSelection(db,1,{"dxcc"},&error)); }
        QByteArray output; QVERIFY2(launch(dir,"qslgoalconflictprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE qslgoal conflict") && output.contains("\"otherError\":\"\"") &&
                 output.contains("\"staleSaved\":false") && (output.contains("saved QSL goals changed") || output.contains("Gli obiettivi QSL salvati sono cambiati")) &&
                 output.contains("\"retained\":[\"waz\"]") && output.contains("\"reloaded\":[\"waz\"]") &&
                 output.contains("\"retry\":true") && output.contains("\"finalGoals\":[\"vucc\"]"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QString error;
        QCOMPARE(*qslplanner::loadGoalSelection(db,1,&error),QStringList({"vucc"}));
    }

    void qslGoalConflictFromSeparateConnectionCanBeReloaded()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const QString path=dir.filePath("test.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); StationProfile a; a.name="A"; a.stationCallsign="K1AAA";
          QCOMPARE(db.saveStationProfile(a),qint64(1)); QString error; QVERIFY(qslplanner::saveGoalSelection(db,1,{"dxcc"},&error)); }
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen");
        env.insert("QT_QUICK_BACKEND","software"); env.insert("DECODXLOG_TEST_SILENT","1");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","14000");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,
                  "--port","0","--show","qslgoalexternalprobe","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE qslgoal external ready") && timer.elapsed()<9000) { app.waitForReadyRead(200); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE qslgoal external ready"),output.constData());
        { LogDatabase other; QVERIFY(other.open(path)); QString error; QVERIFY2(qslplanner::saveGoalSelection(other,1,{"waz"},&error),qPrintable(error)); }
        timer.restart(); while (!output.contains("PROBE qslgoal external result") && timer.elapsed()<7000) { app.waitForReadyRead(200); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE qslgoal external result") && output.contains("\"staleSaved\":false") &&
                 (output.contains("saved QSL goals changed") || output.contains("Gli obiettivi QSL salvati sono cambiati")) &&
                 output.contains("\"retained\":[\"waz\"]") && output.contains("\"reloaded\":[\"waz\"]") &&
                 output.contains("\"retry\":true") && output.contains("\"finalGoals\":[\"vucc\"]"),output.constData());
        app.kill(); app.waitForFinished(); LogDatabase db; QVERIFY(db.open(path)); QString error;
        QCOMPARE(*qslplanner::loadGoalSelection(db,1,&error),QStringList({"vucc"}));
    }

    void importGuideOffersSourcesWithoutChangingLog()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QByteArray output;
        QVERIFY2(launch(dir,"importguideprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE importguide") && output.contains("Log4OM") && output.contains("DXKeeper") &&
                 output.contains("Logger32") && output.contains("Ham Radio Deluxe") && output.contains("MacLoggerDX") &&
                 output.contains("N1MM Logger+") && output.contains("ADIF") && output.contains("s3db") &&
                 output.contains("\"backupNotePresent\":true") && output.contains("\"sourceCount\":7"),output.constData());
        const QByteArray marker("PROBE importguide "); const int start=output.indexOf(marker); QVERIFY(start>=0);
        const int end=output.indexOf('\n',start); QVERIFY(end>start);
        const auto info=QJsonDocument::fromJson(output.mid(start+marker.size(),end-start-marker.size())).object();
        QCOMPARE(info.value("generic").toArray().size(),5);
        QCOMPARE(info.value("adif").toArray().size(),2);
        QCOMPARE(info.value("n1mm").toArray().size(),3);
        QVERIFY(info.value("adif").toArray().first().toString().contains("*.adi"));
        QVERIFY(!info.value("adif").toArray().first().toString().contains("*.s3db"));
        QVERIFY(info.value("n1mm").toArray().first().toString().contains("*.s3db"));
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
    }

    void qslPlannerGoalsFollowAwardAccountAcrossRestart()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          StationProfile p; p.name="Station"; p.stationCallsign="K1AAA"; p.awardAccount="account-A"; QCOMPARE(db.saveStationProfile(p),qint64(1));
          StationProfile q; q.name="Second"; q.stationCallsign="K1BBB"; q.awardAccount="account-B"; QCOMPARE(db.saveStationProfile(q),qint64(2));
          StationProfile r; r.name="Third"; r.stationCallsign="K1CCC"; r.awardAccount="account-A"; QCOMPARE(db.saveStationProfile(r),qint64(3));
          StationProfile t; t.name="Case"; t.stationCallsign="K1DDD"; t.awardAccount="account-a"; QCOMPARE(db.saveStationProfile(t),qint64(4));
          QString error; QVERIFY(qslplanner::saveGoalSelection(db,1,{"dxcc"},&error)); }
        QByteArray output; QVERIFY2(launch(dir,"qslaccountsprobe",output,4500),output.constData());
        QVERIFY2(output.contains("\"firstInitial\":[\"dxcc\"]") && output.contains("\"first\":[\"waz\"]") &&
                 output.contains("\"secondInitial\":[\"dxcc\"]") && output.contains("\"second\":[\"vucc\"]") &&
                 output.contains("\"back\":[\"waz\"]") && output.contains("\"error\":\"\"") &&
                 output.contains("\"options\":[\"\",\"account-A\",\"account-B\",\"account-a\"]") &&
                 output.contains("\"field\":\"account-A\"") && output.contains("\"manual\":\"manual-X\""),output.constData());
        QByteArray restored; QVERIFY2(launch(dir,"qslaccountsprobe:restore",restored,4500),restored.constData());
        QVERIFY2(restored.contains("\"firstInitial\":[\"waz\"]") && restored.contains("\"secondInitial\":[\"vucc\"]") &&
                 restored.contains("\"back\":[\"waz\"]"),restored.constData());
    }

    void qslCostEditorRejectsSameConnectionChange()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          const auto qso=db.insertQso({{"CALL","K1PAA"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"},{"CQZ","5"},{"QSL_VIA","M0ABC"}},"fixture"); QVERIFY(qso.id>0);
          QslState card; card.service="card"; card.via="B"; QVERIFY(db.setCardState(qso.id,card)); QString error; QVERIFY(qslplanner::saveRouteCost(db,"M0ABC","B",{"9.99","EUR","estimate","",""},&error)); }
        QByteArray output; QVERIFY2(launch(dir,"qsllocalcostprobe",output,5500),output.constData());
        QVERIFY2(output.contains("PROBE cost local write=true current=true open=true error=") && output.contains("reviewed log or plan changed"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto cost=qslplanner::routeCost(db,"M0ABC","B"); QVERIFY(cost); QCOMPARE(cost->amount,QString("9.99"));
    }

    void qslCostEditorRejectsRebuiltPlan()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          const auto qso=db.insertQso({{"CALL","K1PAA"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"},{"CQZ","5"},{"QSL_VIA","M0ABC"}},"fixture"); QVERIFY(qso.id>0);
          QslState card; card.service="card"; card.via="B"; QVERIFY(db.setCardState(qso.id,card)); QString error; QVERIFY(qslplanner::saveRouteCost(db,"M0ABC","B",{"9.99","EUR","estimate","",""},&error)); }
        QByteArray output; QVERIFY2(launch(dir,"qslstalecostprobe",output,5500),output.constData());
        QVERIFY2(output.contains("PROBE stale cost opened true") && output.contains("PROBE stale cost save true") && output.contains("PROBE stale cost clear true") && (output.contains("The reviewed log or plan changed") || output.contains("Il log o il piano verificato")),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto cost=qslplanner::routeCost(db,"M0ABC","B"); QVERIFY(cost); QCOMPARE(cost->amount,QString("9.99"));
    }
    void customSettingsLockHolder()
    {
        const QString path=qEnvironmentVariable("DECOLOG_TEST_SETTINGS_LOCK_HOLDER");
        if (path.isEmpty()) QSKIP("Only used by the isolated lock-recovery fixture");
        QLockFile lock(path); QVERIFY(lock.tryLock(0));
        qInfo("PROBE lock holder ready"); QTest::qWait(30000);
    }

    void customSettingsRecoverAfterLockOwnerIsKilled()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString json=QStringLiteral(R"([{"name":"APP_EXISTING","label":"Existing"}])");
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/newQso/customFields",json); settings.sync(); }
        QProcess holder; auto env=QProcessEnvironment::systemEnvironment();
        env.insert("DECOLOG_TEST_SETTINGS_LOCK_HOLDER",iniPath(dir)+".newqso-fields.lock");
        holder.setProcessEnvironment(env); holder.setProcessChannelMode(QProcess::MergedChannels);
        holder.start(QCoreApplication::applicationFilePath(),{"customSettingsLockHolder"}); QVERIFY(holder.waitForStarted(10000));
        QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE lock holder ready") && timer.elapsed()<5000) { holder.waitForReadyRead(100); output+=holder.readAll(); }
        QVERIFY2(output.contains("PROBE lock holder ready"),output.constData());
        QByteArray blocked; QVERIFY2(launch(dir,"newqsosettingsstale",blocked,4000),blocked.constData());
        QVERIFY2(blocked.contains("PROBE custom settings rejected=true"),blocked.constData());
        holder.kill(); QVERIFY(holder.waitForFinished(5000));
        QByteArray recovered; QVERIFY2(launch(dir,"newqsosettingsstale",recovered,4000),recovered.constData());
        QVERIFY2(recovered.contains("PROBE custom settings rejected=false"),recovered.constData());
        QSettings settings(iniPath(dir),QSettings::IniFormat); settings.sync();
        const auto fields=decolog::core::newqso::decodeCustomFields(settings.value("ui/newQso/customFields").toString());
        QCOMPARE(fields.size(),1); QCOMPARE(fields.first().toMap().value("name").toString(),QString("APP_EXISTING"));
    }

    void customSettingsTwoInstancesDoNotOverwrite()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","9000");
        QProcess a,b; for (QProcess* p:{&a,&b}) { p->setProcessEnvironment(env); p->setProcessChannelMode(QProcess::MergedChannels); }
        const auto args=[&](const QString& name) { return QStringList{"--software-renderer","--settings",dir.filePath("settings"),"--db",dir.filePath(name+".sqlite"),"--port","0","--show","newqsosettingsstale:APP_"+name.toUpper(),"--grab",dir.filePath(name+".png")}; };
        a.start(QStringLiteral(DECOLOG_APP),args("alpha")); b.start(QStringLiteral(DECOLOG_APP),args("beta"));
        QVERIFY(a.waitForStarted(10000)); QVERIFY(b.waitForStarted(10000)); QByteArray outA,outB; QElapsedTimer timer; timer.start();
        while ((!outA.contains("PROBE custom settings rejected=") || !outB.contains("PROBE custom settings rejected=")) && timer.elapsed()<12000) {
            a.waitForReadyRead(50); b.waitForReadyRead(50); outA+=a.readAll(); outB+=b.readAll();
        }
        QVERIFY2(outA.contains("PROBE custom settings ready=true") && outB.contains("PROBE custom settings ready=true"),qPrintable(QString::fromUtf8(outA+outB)));
        const bool okA=outA.contains("PROBE custom settings rejected=false"), okB=outB.contains("PROBE custom settings rejected=false");
        QVERIFY2(okA!=okB,qPrintable(QString::fromUtf8(outA+outB)));
        a.kill(); b.kill(); a.waitForFinished(); b.waitForFinished();
        QSettings settings(iniPath(dir),QSettings::IniFormat); settings.sync();
        const auto fields=newqso::decodeCustomFields(settings.value("ui/newQso/customFields").toString());
        QCOMPARE(fields.size(),1); QCOMPARE(fields.first().toMap().value("name").toString(),okA ? QString("APP_ALPHA") : QString("APP_BETA"));
    }

    void customSettingsRejectConcurrentLock()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        QLockFile lock(iniPath(dir)+".newqso-fields.lock"); QVERIFY(lock.tryLock(0));
        QByteArray output; QVERIFY2(launch(dir,"newqsosettingsstale",output,4000),output.constData());
        QVERIFY2(output.contains("PROBE custom settings rejected=true") &&
                 (output.contains("The New QSO field settings could not be saved") || output.contains("impostazioni dei campi Nuovo QSO")),output.constData());
        QSettings settings(iniPath(dir),QSettings::IniFormat); QVERIFY(!settings.contains("ui/newQso/customFields"));
    }

    void customSettingsRepairPreservesInvalidOriginal()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString raw=QStringLiteral("[{invalid");
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/newQso/customFields",raw); settings.sync(); }
        QByteArray output; QVERIFY2(launch(dir,"newqsorepairprobe",output,4000),output.constData());
        QVERIFY2(output.contains("PROBE custom repair invalid=true stale=true saved=true valid=true"),output.constData());
        QVERIFY2(output.contains("PROBE custom recovery visible=true count=1 original=true"),output.constData());
        QSettings settings(iniPath(dir),QSettings::IniFormat); settings.sync();
        const auto fields=newqso::decodeCustomFields(settings.value("ui/newQso/customFields").toString());
        QCOMPARE(fields.size(),1); QCOMPARE(fields.first().toMap().value("name").toString(),QString("APP_FIXED"));
        const QString backup="ui/newQso/customFieldsRecovery/"+QString::fromLatin1(QCryptographicHash::hash(raw.toUtf8(),QCryptographicHash::Sha256).toHex());
        QCOMPARE(settings.value(backup).toString(),raw);
        QByteArray reopened; QVERIFY2(launch(dir,"newqsorecoveryprobe",reopened,3500),reopened.constData());
        QVERIFY2(reopened.contains("PROBE custom recovery reopened=true count=1 text=[{invalid"),reopened.constData());
    }

    void customSettingsRecoveryArchivePagesPastOneHundred()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings settings(iniPath(dir),QSettings::IniFormat);
          for (int i=0;i<101;++i) settings.setValue(QString("ui/newQso/customFieldsRecovery/%1").arg(i,3,10,QLatin1Char('0')),QString("original-%1").arg(i));
          settings.sync(); QCOMPARE(settings.status(),QSettings::NoError); }
        QByteArray output; QVERIFY2(launch(dir,"newqsorecoveryprobe",output,3500),output.constData());
        QVERIFY2(output.contains("PROBE custom recovery reopened=true count=100 text=original-0"),output.constData());
        QVERIFY2(output.contains("PROBE custom recovery next offset=100 count=1 first=original-100 more=false"),output.constData());
        QSettings settings(iniPath(dir),QSettings::IniFormat); QCOMPARE(settings.value("ui/newQso/customFieldsRecovery/100").toString(),QString("original-100"));
    }

    void customSettingsRecoveryArchiveShowsTruncation()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString shortText=QStringLiteral("short original"), longText(65537,QLatin1Char('x'));
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/newQso/customFieldsRecovery/a",shortText);
          settings.setValue("ui/newQso/customFieldsRecovery/b",longText); settings.sync(); QCOMPARE(settings.status(),QSettings::NoError); }
        for (const char* language : {"en","it"}) {
            { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language",language); settings.sync(); }
            QByteArray output; QVERIFY2(launch(dir,"newqsorecoveryprobe",output,3500),output.constData());
            QVERIFY2(output.contains("PROBE custom recovery boundary first=14 firstTruncated=false second=65536 secondTruncated=true"),output.constData());
            QVERIFY2(output.contains("PROBE custom recovery part offset=65536 text=x more=false"),output.constData());
            QVERIFY2(output.contains("PROBE custom recovery part back=0 length=65536"),output.constData());
            const QByteArray expected=QByteArray(language)=="it" ? "Archivio di recupero dei campi personalizzati" : "Custom field recovery archive";
            const QByteArray warning=QByteArray(language)=="it" ? "Questo elemento è troncato nella visualizzazione." : "This entry is truncated in the viewer.";
            QVERIFY2(output.contains(expected) && output.contains(warning),output.constData());
        }
        QSettings settings(iniPath(dir),QSettings::IniFormat); settings.sync();
        QCOMPARE(settings.value("ui/newQso/customFieldsRecovery/a").toString(),shortText);
        QCOMPARE(settings.value("ui/newQso/customFieldsRecovery/b").toString(),longText);
    }

    void customSettingsRecoveryDoesNotSplitUnicode()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString longText=QString(65535,QLatin1Char('x'))+QString::fromUtf8("\xF0\x9F\x98\x80")+QStringLiteral("Z");
        QVERIFY(longText.left(65536).back().isHighSurrogate()); // A: naive fixed-width split is invalid.
        QVERIFY(longText.at(65536).isLowSurrogate());
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/newQso/customFieldsRecovery/a","short original");
          settings.setValue("ui/newQso/customFieldsRecovery/b",longText); settings.sync(); QCOMPARE(settings.status(),QSettings::NoError); }
        QByteArray output; QVERIFY2(launch(dir,"newqsorecoveryprobe",output,3500),output.constData());
        QVERIFY2(output.contains("PROBE custom recovery boundary first=14 firstTruncated=false second=65535 secondTruncated=true"),output.constData());
        QVERIFY2(output.contains(QByteArray("PROBE custom recovery part offset=65535 text=")+QByteArray::fromHex("f09f9880")+"Z more=false"),output.constData());
        QVERIFY2(output.contains("PROBE custom recovery part back=0 length=65535"),output.constData());
        QSettings settings(iniPath(dir),QSettings::IniFormat); QCOMPARE(settings.value("ui/newQso/customFieldsRecovery/b").toString(),longText);
    }

    void customSettingsDoNotOverwriteMalformedDefinitions()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        for (const QString raw : {QStringLiteral("[{invalid"), QStringLiteral(R"([{"name":"bad field"}])")}) {
            { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/newQso/customFields",raw); settings.sync(); }
            QByteArray output; QVERIFY2(launch(dir,"newqsosettingsstale",output,4000),output.constData());
            QVERIFY2(output.contains("PROBE custom settings rejected=true"),output.constData());
            QSettings settings(iniPath(dir),QSettings::IniFormat); settings.sync(); QCOMPARE(settings.value("ui/newQso/customFields").toString(),raw);
        }
    }

    void customSettingsRejectExternalChange()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","9000");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",dir.filePath("test.sqlite"),"--port","0","--show","newqsosettingsstale","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE custom settings ready=true") && timer.elapsed()<9000) { app.waitForReadyRead(200); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE custom settings ready=true"),output.constData());
        const QString json=QStringLiteral(R"([{"name":"APP_EXTERNAL","label":"External"}])");
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/newQso/customFields",json); settings.sync(); QCOMPARE(settings.status(),QSettings::NoError); }
        timer.restart(); while (!output.contains("PROBE custom settings rejected=") && timer.elapsed()<7000) { app.waitForReadyRead(200); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE custom settings rejected=true"),output.constData()); app.kill(); app.waitForFinished();
        QSettings settings(iniPath(dir),QSettings::IniFormat); QCOMPARE(settings.value("ui/newQso/customFields").toString(),json);
    }

    void manualRttyContestEntryRecordsExchangeAndTransmitter()
    {
        using namespace decolog::core;
        for (const bool contest : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QByteArray output;
            QVERIFY2(launch(dir,contest ? "rttyentryprobe:contest" : "rttyentryprobe:other",output,4500),output.constData());
            QVERIFY2(output.contains(contest ? "PROBE rtty entry visible=true error=" : "PROBE rtty entry visible=false error="),output.constData());
            LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(1)); const auto record=db.record(1); QVERIFY(record);
            QCOMPARE(record->value("SRX_STRING"),contest ? QString("05 MA") : QString());
            QCOMPARE(record->value("APP_DECOLOG_CONTEST_TX_ID"),contest ? QString("1") : QString());
        }
    }

    void manualWpxEntryRecordsTransmitter()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QByteArray output;
        QVERIFY2(launch(dir,"wpxentryprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE wpx entry transmitter=true location=false error="),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(1)); const auto record=db.record(1); QVERIFY(record);
        QCOMPARE(record->value("APP_DECOLOG_CONTEST_TX_ID"),QString("1")); QCOMPARE(record->value("SRX_STRING"),QString("123"));
    }

    void manualWpxMultiTwoEntryExport()
    {
        using namespace decolog::core;
        for (const bool assigned : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QByteArray output;
            const QString path=dir.filePath("contest.cbr");
            const QString probe=QStringLiteral("wpxentryprobe:%1:%2").arg(assigned ? "assigned" : "missing",path);
            QVERIFY2(launch(dir,probe,output,5000),output.constData());
            QVERIFY2(output.contains(assigned ? "PROBE wpx end-to-end exported=true" : "PROBE wpx end-to-end exported=false"),output.constData());
            if (!assigned) QVERIFY2(output.contains("requires transmitter ID 0 or 1") || output.contains("identificativo trasmettitore 0 o 1"),output.constData());
            QCOMPARE(QFile::exists(path),assigned);
            if (assigned) { QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); const auto bytes=file.readAll();
                const auto line=bytes.mid(bytes.indexOf("QSO: ")).split('\n').first(); QCOMPARE(line.size(),81); QCOMPARE(line.at(80),'1'); }
            LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(1));
            QCOMPARE(db.record(1)->value("APP_DECOLOG_CONTEST_TX_ID"),assigned ? QString("1") : QString());
        }
    }

    void qsoDetailWpxTransmitterAssignment()
    {
        using namespace decolog::core;
        for (const QString contest : {QStringLiteral("CQ-WPX-CW"),QStringLiteral("CQ-WPX-SSB"),QStringLiteral("CQ-WPX-RTTY")}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const QString path=dir.filePath("test.sqlite");
            { LogDatabase db; QVERIFY(db.open(path)); AdifRecord r{{"CALL","K1ABC"},{"QSO_DATE","20261001"},
                {"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"CONTEST_ID",contest},{"SRX_STRING","123"}}; QVERIFY(db.insertQso(r,"fixture").id>0); }
            QByteArray output; QVERIFY2(launch(dir,"qsocontesttxprobe",output,4500),output.constData());
            QVERIFY2(output.contains("PROBE contest transmitter visible=true exchangeVisible=false"),output.constData());
            LogDatabase db; QVERIFY(db.open(path)); const auto record=db.record(1); QVERIFY(record);
            QCOMPARE(record->value("APP_DECOLOG_CONTEST_TX_ID"),QString("1")); QCOMPARE(record->value("SRX_STRING"),QString("123"));
        }
    }

    void fullManualWpxEntryRecordsTransmitter()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QByteArray output;
        const QString path=dir.filePath("contest.cbr");
        QVERIFY2(launch(dir,"fullwpxentryprobe:"+path,output,4500),output.constData());
        QVERIFY2(output.contains("PROBE full wpx transmitter=true location=false error="),output.constData());
        QVERIFY2(output.contains("PROBE full wpx exported=true"),output.constData());
        QFile exported(path); QVERIFY(exported.open(QIODevice::ReadOnly)); const auto bytes=exported.readAll();
        const auto line=bytes.mid(bytes.indexOf("QSO: ")).split('\n').first(); QCOMPARE(line.size(),81); QCOMPARE(line.at(80),'1'); QVERIFY(line.contains("123"));
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(1)); const auto record=db.record(1); QVERIFY(record);
        QCOMPARE(record->value("APP_DECOLOG_CONTEST_TX_ID"),QString("1"));
        QCOMPARE(record->value("SRX_STRING"),QString("123"));
    }

    void manualRttyMultiOperatorEntryExportsOnlyAssignedTransmitter()
    {
        using namespace decolog::core;
        for (const bool assigned : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QByteArray output;
            const QString path=dir.filePath("contest.cbr");
            const QString probe=QStringLiteral("rttyentryprobe:contest:%1:%2").arg(assigned?"assigned":"missing",path);
            QVERIFY2(launch(dir,probe,output,5000),output.constData());
            QVERIFY2(output.contains(assigned?"PROBE rtty end-to-end exported=true":"PROBE rtty end-to-end exported=false"),output.constData());
            QCOMPARE(QFile::exists(path),assigned);
            if (assigned) { QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); const QString text=QString::fromUtf8(file.readAll());
                QVERIFY(text.contains("CATEGORY-OPERATOR: MULTI-OP")); QVERIFY(text.contains(QRegularExpression("15 DX\\s+K1RRT\\s+599\\s+05 MA\\s+1\\n"))); }
            LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(1));
            const auto record=db.record(1); QVERIFY(record); QCOMPARE(record->value("APP_DECOLOG_CONTEST_TX_ID"),assigned?QString("1"):QString());
        }
    }

    void fullRttyContestEntryRecordsExchangeAndTransmitter()
    {
        using namespace decolog::core;
        for (const bool contest : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QByteArray output;
            QVERIFY2(launch(dir,contest ? "fullrttyentryprobe:contest" : "fullrttyentryprobe:other",output,4500),output.constData());
            QVERIFY2(output.contains(contest ? "PROBE full rtty entry visible=true error= reset=true" : "PROBE full rtty entry visible=false error= reset=true"),output.constData());
            LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(1)); const auto record=db.record(1); QVERIFY(record);
            QCOMPARE(record->value("SRX_STRING"),contest ? QString("05 MA") : QString());
            QCOMPARE(record->value("APP_DECOLOG_CONTEST_TX_ID"),contest ? QString("1") : QString());
        }
    }

    void qsoDetailContestTransmitterAssignment()
    {
        using namespace decolog::core;
        for (const bool contest : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const QString path=dir.filePath("test.sqlite");
            { LogDatabase db; QVERIFY(db.open(path)); AdifRecord r{{"CALL","K1ABC"},{"QSO_DATE","20261001"},
                {"TIME_ON","1200"},{"BAND","20m"},{"MODE","RTTY"},{"COMMENT","preserve"}};
              if (contest) r.set("CONTEST_ID","CQ-WW-RTTY"); QVERIFY(db.insertQso(r,"fixture").id>0); }
            QByteArray output; QVERIFY2(launch(dir,"qsocontesttxprobe",output,4500),output.constData());
            QVERIFY2(output.contains(contest ? "PROBE contest transmitter visible=true exchangeVisible=true" : "PROBE contest transmitter visible=false exchangeVisible=false"),output.constData());
            if (contest) { LogDatabase db; QVERIFY(db.open(path)); const auto record=db.record(1); QVERIFY(record);
                QCOMPARE(record->value("APP_DECOLOG_CONTEST_TX_ID"),QString("1")); QCOMPARE(record->value("SRX_STRING"),QString("05 MA")); QCOMPARE(record->value("COMMENT"),QString("preserve")); }
        }
    }

    void qsoDetailContestExchangeClearRemovesFallback()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const QString path=dir.filePath("test.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); AdifRecord r{{"CALL","K1ABC"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},
            {"BAND","20m"},{"MODE","RTTY"},{"CONTEST_ID","CQ-WW-RTTY"},{"SRX","5"},{"SRX_STRING","05 MA"},{"COMMENT","preserve"}};
          QVERIFY(db.insertQso(r,"fixture").id>0); }
        QByteArray output; QVERIFY2(launch(dir,"qsocontestclearprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE contest exchange clear error="),output.constData());
        LogDatabase db; QVERIFY(db.open(path)); const auto record=db.record(1); QVERIFY(record);
        QVERIFY(record->value("SRX").isEmpty()); QVERIFY(record->value("SRX_STRING").isEmpty()); QCOMPARE(record->value("COMMENT"),QString("preserve"));
    }

    void qsoDetailRejectsStaleEditAfterExternalCustomChange()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const QString path=dir.filePath("test.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); QVERIFY(db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261001"},
              {"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"APP_MY_ANTENNA","Dipole"}},"fixture").id>0); }
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","14000");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show","qsocustomstaleprobe","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE custom edit ready=") && timer.elapsed()<9000) { app.waitForReadyRead(200); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE custom edit ready=true"),output.constData());
        { LogDatabase db; QVERIFY(db.open(path)); auto record=*db.record(1); record.set("APP_MY_ANTENNA","Yagi");
          QCOMPARE(db.updateQso(1,record).status,InsertResult::Status::Inserted); }
        timer.restart(); while (!output.contains("PROBE custom edit rejected=") && timer.elapsed()<7000) { app.waitForReadyRead(200); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE custom edit rejected=true"),output.constData()); app.kill(); app.waitForFinished();
        LogDatabase db; QVERIFY(db.open(path)); QCOMPARE(db.record(1)->value("APP_MY_ANTENNA"),QString("Yagi"));
        QVERIFY(db.record(1)->value("COMMENT").isEmpty());
    }

    void qsoDetailRejectsConcurrentEditOfSameQslField()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const QString path=dir.filePath("test.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); QVERIFY(db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261001"},
              {"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0); }
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","14000");
        for (const char* language : {"en","it"}) {
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language",language); settings.sync(); }
        { LogDatabase db; QVERIFY(db.open(path)); QSqlQuery q(db.connection()); QVERIFY(q.exec("DELETE FROM qsl_status WHERE qso_id=1 AND service='eqsl'")); }
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show","qsoqslstaleprobe","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE qsl edit ready=") && timer.elapsed()<9000) { app.waitForReadyRead(200); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE qsl edit ready=true"),output.constData());
        { LogDatabase db; QVERIFY(db.open(path)); QslState state; state.service="eqsl"; state.rcvd="Y"; QVERIFY(db.setQslState(1,state)); }
        timer.restart(); while (!output.contains("PROBE qsl edit rejected=") && timer.elapsed()<7000) { app.waitForReadyRead(200); output+=app.readAll(); }
        const QByteArray expected=QByteArray(language)=="it" ? "Lo stato QSL è cambiato; ricarica e verifica prima di salvare." : "The QSL status changed; reload and review before saving.";
        QVERIFY2(output.contains("PROBE qsl edit rejected=true") && output.contains(expected),output.constData()); app.kill(); app.waitForFinished();
        LogDatabase db; QVERIFY(db.open(path)); QCOMPARE(db.record(1)->value("EQSL_QSL_RCVD"),QString("Y"));
        }
    }

    void qsoDetailRejectsStaleRepairAfterExternalEdit()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const QString path=dir.filePath("test.sqlite"); int revision=0;
        { LogDatabase db; QVERIFY(db.open(path)); QVERIFY(db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra=json_object('QSL_VIA','M0ABC','qsl_via','M0XYZ')")); revision=db.meta(1)->revision; }
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","14000");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show","qsorepairstaleprobe","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE stale repair ready=") && timer.elapsed()<9000) { app.waitForReadyRead(200); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE stale repair ready=true"),output.constData());
        { LogDatabase db; QVERIFY(db.open(path)); QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra=json_set(adif_extra,'$.qsl_via','M0NEW') WHERE id=1")); }
        timer.restart(); while (!output.contains("PROBE stale repair rejected=") && timer.elapsed()<7000) { app.waitForReadyRead(200); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE stale repair rejected=true stillAmbiguous=true"),output.constData()); app.kill(); app.waitForFinished();
        LogDatabase db; QVERIFY(db.open(path)); QCOMPARE(db.meta(1)->revision,revision); QSqlQuery q(db.connection());
        QVERIFY(q.exec("SELECT json_extract(adif_extra,'$.qsl_via'),(SELECT count(*) FROM qso_extra_repair) FROM qso WHERE id=1")); QVERIFY(q.next()); QCOMPARE(q.value(0).toString(),QString("M0NEW")); QCOMPARE(q.value(1).toInt(),0);
    }
    void qsoDetailShowsRepairHistory()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QString raw;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QVERIFY(db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra=json_object('QSL_VIA','M0ABC','qsl_via','M0XYZ')")); QVERIFY(q.exec("SELECT adif_extra FROM qso")); QVERIFY(q.next()); raw=q.value(0).toString(); q.finish();
          const auto meta=db.meta(1); QVERIFY(meta); QCOMPARE(db.resolveAmbiguousExtra(1,meta->uuid,meta->revision,raw,{{"QSL_VIA","QSL_VIA"}}).status,InsertResult::Status::Inserted); }
        QByteArray output; QVERIFY2(launch(dir,"qsorepairhistoryprobe",output,3500),output.constData());
        QVERIFY2(output.contains("PROBE repair history visible=true count=1") && output.contains("M0ABC") && output.contains("M0XYZ"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT original_extra FROM qso_extra_repair")); QVERIFY(q.next()); QCOMPARE(q.value(0).toString(),raw);
    }
    void qsoDetailRequiresAllConflictsReviewed()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QString raw;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QVERIFY(db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra=json_object('CREDIT_GRANTED','DXCC:CARD','credit_granted','','QSL_VIA','M0ABC','qsl_via','M0XYZ')")); QVERIFY(q.exec("SELECT adif_extra FROM qso")); QVERIFY(q.next()); raw=q.value(0).toString(); }
        QByteArray output; QVERIFY2(launch(dir,"qsorepairmultiprobe",output,3500),output.constData());
        QVERIFY2(output.contains("PROBE multiple first=true second=true partial=false complete=true ambiguous=false error="),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT original_extra,resolved_extra FROM qso_extra_repair")); QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(),raw); const auto resolved=QJsonDocument::fromJson(q.value(1).toByteArray()).object();
        QCOMPARE(resolved.size(),2); QVERIFY(resolved.contains("CREDIT_GRANTED")); QVERIFY(resolved.contains("qsl_via"));
    }
    void qsoDetailResolvesAmbiguousExtraAfterReview()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); QString raw;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QVERIFY(db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra=json_object('CREDIT_GRANTED','DXCC:CARD','credit_granted','')")); QVERIFY(q.exec("SELECT adif_extra FROM qso")); QVERIFY(q.next()); raw=q.value(0).toString(); }
        QByteArray output; QVERIFY2(launch(dir,"qsorepairprobe",output,3500),output.constData());
        QVERIFY2(output.contains("PROBE repair before=false withoutConfirm=false ready=true ambiguous=false error="),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection());
        QVERIFY(q.exec("SELECT original_extra,resolved_extra FROM qso_extra_repair")); QVERIFY(q.next()); QCOMPARE(q.value(0).toString(),raw);
        const auto resolved=QJsonDocument::fromJson(q.value(1).toByteArray()).object(); QCOMPARE(resolved.size(),1); QVERIFY(resolved.contains("CREDIT_GRANTED"));
        QString error; QVERIFY(db.recordChecked(1,&error)); QVERIFY(error.isEmpty());
    }
    void qsoDetailWarnsAboutAmbiguousExtraFields()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QVERIFY(db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra=json_object('CREDIT_GRANTED','DXCC:CARD','credit_granted','')")); }
        QByteArray output; QVERIFY2(launch(dir,"qsoambiguousprobe",output,3500),output.constData());
        QVERIFY2(output.contains("PROBE ambiguous warning=true save=false export=false"),output.constData());
        QVERIFY2(output.contains("PROBE repeated extra warning=false repair=true"),output.constData());
        QVERIFY2(output.contains("CREDIT_GRANTED") && output.contains("credit_granted") && output.contains("DXCC:CARD") && !output.contains("rendered=none"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT adif_extra FROM qso WHERE id=1")); QVERIFY(q.next());
        QVERIFY(q.value(0).toString().contains("credit_granted"));
    }
    void qsoDetailExplainsRepeatedExactExtraNames()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const QString raw=QStringLiteral(R"({"QSL_VIA":"A","QSL_VIA":"B","CREDIT_GRANTED":"A","credit_granted":"B"})");
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QVERIFY(db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0);
          QSqlQuery q(db.connection()); q.prepare("UPDATE qso SET adif_extra=?"); q.addBindValue(raw); QVERIFY(q.exec()); }
        QByteArray output; QVERIFY2(launch(dir,"qsoambiguousprobe",output,3500),output.constData());
        QVERIFY2(output.contains("PROBE ambiguous warning=true save=false export=false") && output.contains("PROBE repeated extra warning=true repair=false"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT adif_extra FROM qso")); QVERIFY(q.next()); QCOMPARE(q.value(0).toString(),raw);
    }

    void qsoDetailRejectsMalformedExtra()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QVERIFY(db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra='{broken'")); }
        QByteArray output; QVERIFY2(launch(dir,"qsoambiguousprobe",output,3500),output.constData());
        QVERIFY2(output.contains("PROBE ambiguous warning=true save=false export=false") && output.contains("PROBE repeated extra warning=false repair=false"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT adif_extra FROM qso")); QVERIFY(q.next()); QCOMPARE(q.value(0).toString(),QString("{broken"));
    }

    void qsoDetailNormalFieldsRemainEditable()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QVERIFY(db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0); }
        QByteArray output; QVERIFY2(launch(dir,"qsoambiguousprobe",output,3500),output.constData());
        QVERIFY2(output.contains("PROBE ambiguous warning=false save=true export=true"),output.constData());
        QVERIFY2(output.contains("history=false"),output.constData());
    }
    void qslPlannerRecoversAfterCreditCorrection()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const QString path=dir.filePath("test.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); QVERIFY(db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"}},"fixture").id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra=json_object('CREDIT_GRANTED','DXCC:CARD','credit_granted','')")); }
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","14000");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show","qslplanrecoveryprobe","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE qsl plan error status") && timer.elapsed()<9000) { app.waitForReadyRead(200); output+=app.readAll(); }
        QVERIFY2(output.contains("visible=true candidates=0"),output.constData());
        { LogDatabase db; QVERIFY(db.open(path)); QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra='{}' WHERE call='K1ABC'")); }
        timer.restart(); while (!output.contains("PROBE qsl recovery ") && timer.elapsed()<7000) { app.waitForReadyRead(200); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE qsl recovery ") && output.contains("K1ABC"),output.constData());
        app.kill(); app.waitForFinished();
    }
    void qslPlannerDesktopReportsAmbiguousCreditInItalian()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("ui/language","it"); s.sync(); }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          QVERIFY(db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"}},"fixture").id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra=json_object('CREDIT_GRANTED','DXCC:CARD','credit_granted','')")); }
        QByteArray output; QVERIFY2(launch(dir,"qslplanerrorprobe",output,4500),output.constData());
        QVERIFY2(output.contains("Impossibile leggere i dati dei diplomi durante la pianificazione") && output.contains("campo CREDIT_GRANTED ambiguo o non valido") && output.contains("visible=true candidates=0"),output.constData());
    }
    void qslPlannerDesktopReportsUnreadableConfirmations()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("ui/language","en"); s.sync(); }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection()); QVERIFY(q.exec("DROP TABLE qsl_status")); }
        QByteArray output; QVERIFY2(launch(dir,"qslplanerrorprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE qsl plan error status Cannot read award data while planning:") && output.contains("visible=true candidates=0"),output.constData());
    }
    void qslPlannerDesktopReportsMissingProvenance()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          QVERIFY(db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"},{"QSL_VIA","M0ABC"}},"fixture").id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("DROP TABLE qso_enrichment")); }
        QByteArray output; QVERIFY2(launch(dir,"qslplanerrorprobe",output,4500),output.constData());
        QVERIFY2(output.contains("PROBE qsl plan error status Cannot read QSL route provenance while planning:") && output.contains("visible=true candidates=0"),output.constData());
        QVERIFY2(!output.contains("TypeError"),output.constData());
    }
    void qslPlannerDesktopReportsMalformedCandidate()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","it"); settings.sync(); }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          const auto id=db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"},{"QSL_VIA","M0ABC"}},"fixture").id; QVERIFY(id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra='{\"QSL_VIA\":123}' WHERE id="+QString::number(id))); }
        QByteArray output; QVERIFY2(launch(dir,"qslplanerrorprobe",output,4500),output.constData());
        QVERIFY2(output.contains("Impossibile leggere il QSO 1 durante la pianificazione: Valore non valido nei campi ADIF aggiuntivi") && output.contains("visible=true candidates=0") && !output.contains("TypeError"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(1));
    }
    void wasMixedCreditDoesNotColourBand()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          const auto q=db.insertQso({{"CALL","AH6U"},{"QSO_DATE","20261113"},{"TIME_ON","170215"},{"BAND","20m"},{"MODE","FT8"},{"DXCC","110"},{"STATE","HI"},{"CREDIT_GRANTED","WAS:LOTW"}},"import"); QVERIFY(q.id>0); }
        QByteArray output; QVERIFY2(launch(dir,"wasfacetprobe",output,4000),output.constData());
        const QByteArray marker="PROBE dxcc facet "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
        const auto result=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
        QCOMPARE(result.value("summary").toObject().value("confirmed").toInt(),1);
        const auto items=result.value("items").toArray(); bool found=false;
        for (const auto& entry : items) { const auto item=entry.toObject(); if (item.value("key").toString()!="HI") continue;
            found=true; QVERIFY(item.value("confirmed").toBool()); QVERIFY(item.value("bandsWorked").toArray().contains("20m")); QVERIFY(!item.value("bandsConfirmed").toArray().contains("20m")); }
        QVERIFY(found);
    }
    void realHawaiiWasViewWithStateEvidenceOptIn()
    {
        using namespace decolog::core; const QString source=qEnvironmentVariable("DECODXLOG_WAS_REAL_ADIF");
        if (source.isEmpty()) QSKIP("explicit ADIF source required");
        QFile input(source); QVERIFY(input.open(QIODevice::ReadOnly)); const QByteArray bytes=input.readAll(); input.close();
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); qint64 id=0;
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto imported=db.importAdif(bytes,"fixture"); QCOMPARE(imported.inserted,1); id=imported.insertedIds.first(); }
        const auto inspect=[&](bool confirmed) {
            QByteArray output; QVERIFY2(launch(dir,"wasfacetprobe",output,4000),output.constData());
            const QByteArray marker="PROBE dxcc facet "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
            const auto json=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
            QCOMPARE(json.value("summary").toObject().value("confirmed").toInt(),confirmed ? 1 : 0);
            bool matched=false; for (const auto& value:json.value("items").toArray()) {
                const auto item=value.toObject(); if (item.value("key").toString()!="HI") continue;
                matched=true; QCOMPARE(item.value("bandsConfirmed").toArray().contains("20m"),confirmed);
            }
            if (confirmed) QVERIFY(matched);
        };
        inspect(true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          QVERIFY(db.recordEnrichment({EnrichmentEntry{id,"STATE",{},"HI","callbook","inferred","2026-11-13T17:03:00Z",{},{}}})); }
        inspect(false);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QVERIFY(db.confirmInferredState(id)); }
        inspect(true);
        QVERIFY(input.open(QIODevice::ReadOnly)); QCOMPARE(input.readAll(),bytes);
    }
    void realSatelliteDxccViewOptIn()
    {
        using namespace decolog::core; const QString source=qEnvironmentVariable("DECODXLOG_TEST_SAT_ADIF");
        if (source.isEmpty()) QSKIP("explicit ADIF source required");
        QFile input(source); QVERIFY(input.open(QIODevice::ReadOnly)); const QByteArray bytes=input.readAll(); input.close();
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto imported=db.importAdif(bytes,"fixture"); QCOMPARE(imported.inserted,15); }
        for (const bool satellite : {false,true}) {
            QByteArray output; QVERIFY2(launch(dir,satellite ? "satdxccfacetprobe" : "dxccfacetprobe",output,4500),output.constData());
            const QByteArray marker="PROBE dxcc facet "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
            const auto summary=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object().value("summary").toObject();
            QCOMPARE(summary.value("worked").toInt(),satellite ? 12 : 0); QCOMPARE(summary.value("confirmed").toInt(),satellite ? 4 : 0);
        }
        QVERIFY(input.open(QIODevice::ReadOnly)); QCOMPARE(input.readAll(),bytes);
    }
    void realSatelliteDxccEntityDetailsOptIn()
    {
        using namespace decolog::core; const QString source=qEnvironmentVariable("DECODXLOG_TEST_SAT_ADIF");
        if (source.isEmpty()) QSKIP("explicit ADIF source required");
        QFile input(source); QVERIFY(input.open(QIODevice::ReadOnly)); const QByteArray bytes=input.readAll(); input.close();
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.importAdif(bytes,"fixture").inserted,15);
          QVERIFY(db.insertQso({{"CALL","C8TEST"},{"QSO_DATE","20261120"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","181"}},"fixture").id>0); }
        for (const bool satellite : {false,true}) {
            QByteArray output; QVERIFY2(launch(dir,satellite ? "satdxccentityprobe" : "terrdxccentityprobe",output,4500),output.constData());
            const QByteArray marker="PROBE dxcc evidence "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
            const auto view=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object(); QVERIFY(!view.value("failed").toBool());
            const auto rows=view.value("rows").toArray(); QCOMPARE(rows.size(),satellite ? 2 : 1);
            for (const auto& value:rows) QCOMPARE(value.toObject().value("call").toString(),satellite ? QString("C8K") : QString("C8TEST"));
        }
        QVERIFY(input.open(QIODevice::ReadOnly)); QCOMPARE(input.readAll(),bytes);
    }
    void dxccEntityShowsRecordedEvidence()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("ui/language","en"); s.sync(); }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          const auto a=db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"},{"CREDIT_GRANTED","DXCC:CARD"}},"import"); QVERIFY(a.id>0);
          const auto b=db.insertQso({{"CALL","K1DEF"},{"QSO_DATE","20261001"},{"TIME_ON","1201"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"},{"LOTW_QSL_RCVD","V"}},"import"); QVERIFY(b.id>0); }
        QByteArray output; QVERIFY2(launch(dir,"dxcchevidenceprobe",output,4500),output.constData());
        const QByteArray marker="PROBE dxcc evidence "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
        const auto json=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object(); QVERIFY(!json.value("failed").toBool());
        const auto rows=json.value("rows").toArray(); QCOMPARE(rows.size(),2); bool credit=false, verified=false;
        for (const auto& value : rows) { const auto row=value.toObject(); if (row.value("call")=="K1ABC") credit=row.value("creditGranted")=="DXCC:CARD";
            if (row.value("call")=="K1DEF") verified=row.value("services").toString().contains("lotw (V)"); }
        QVERIFY(credit); QVERIFY(verified); QVERIFY(json.value("creditTexts").toArray().contains("Recorded ADIF credits: DXCC:CARD"));
        const auto formats=json.value("creditFormats").toArray(); QCOMPARE(formats.size(),1); QCOMPARE(formats.first().toInt(),0);
    }
    void dxccEntityReportsUnreadableConfirmations()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          QSqlQuery q(db.connection()); QVERIFY(q.exec("DROP TABLE qsl_status")); }
        QByteArray output; QVERIFY2(launch(dir,"dxcchevidenceprobe",output,4500),output.constData());
        const QByteArray marker="PROBE dxcc evidence "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
        const auto json=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
        QVERIFY(json.value("failed").toBool()); QVERIFY(json.value("rows").toArray().isEmpty());
    }
    void awardsSummaryShowsRepeatedCreditError()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QVERIFY(db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"}},"fixture").id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra='{\"CREDIT_GRANTED\":\"DXCC:CARD\",\"CREDIT_GRANTED\":\"\"}'")); }
        const QByteArray marker="PROBE dxcc facet ";
        for (const char* language : {"en","it"}) {
            { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language",language); settings.sync(); }
            QByteArray output; QVERIFY2(launch(dir,"dxccfacetprobe",output,4500),output.constData());
            const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
            const auto result=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
            QVERIFY(result.value("errorVisible").toBool()); const auto error=result.value("error").toString();
            QVERIFY2(error.contains(QByteArray(language)=="it" ? QStringLiteral("ambiguo o non valido") : QStringLiteral("ambiguous or invalid")),qPrintable(error));
        }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra=json_object('CREDIT_GRANTED','DXCC:CARD')")); }
        QByteArray output; QVERIFY2(launch(dir,"dxccfacetprobe",output,4500),output.constData()); const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
        const auto result=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object(); QVERIFY(!result.value("errorVisible").toBool()); QCOMPARE(result.value("summary").toObject().value("confirmed").toInt(),1);
    }

    void awardsSummaryReportsUnreadableConfirmations()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          QSqlQuery q(db.connection()); QVERIFY(q.exec("DROP TABLE qsl_status")); }
        QByteArray output; QVERIFY2(launch(dir,"dxccfacetprobe",output,4500),output.constData());
        const QByteArray marker="PROBE dxcc facet "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
        const auto json=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
        QVERIFY(!json.value("error").toString().isEmpty());
    }
    void awardsSummaryErrorIsVisibleInItalian()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","it"); settings.sync(); }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          QSqlQuery q(db.connection()); QVERIFY(q.exec("DROP TABLE qsl_status")); }
        QByteArray output; QVERIFY2(launch(dir,"dxccfacetprobe",output,4500),output.constData());
        const QByteArray marker="PROBE dxcc facet "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
        const auto json=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
        QVERIFY(json.value("errorVisible").toBool()); QVERIFY(json.value("errorText").toString().startsWith(QString::fromUtf8("Impossibile calcolare i diplomi:")));
    }
    void awardsSummaryReportsBackgroundOpenFailure()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        qputenv("DECOLOG_TEST_AWARDS_OPEN_FAIL","1"); QByteArray output;
        const bool started=launch(dir,"dxccfacetprobe",output,4500); qunsetenv("DECOLOG_TEST_AWARDS_OPEN_FAIL");
        QVERIFY2(started,output.constData());
        const QByteArray marker="PROBE dxcc facet "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
        const auto json=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
        QVERIFY(json.value("errorVisible").toBool()); QVERIFY(!json.value("error").toString().isEmpty());
    }
    void dxccMixedCreditDoesNotColourBand()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          const auto q=db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"},{"CREDIT_GRANTED","DXCC:CARD"}},"import"); QVERIFY(q.id>0); }
        QByteArray output; QVERIFY2(launch(dir,"dxccfacetprobe",output,4000),output.constData());
        const QByteArray marker="PROBE dxcc facet "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
        const auto result=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
        QCOMPARE(result.value("summary").toObject().value("confirmed").toInt(),1);
        const auto items=result.value("items").toArray(); bool found=false;
        for (const auto& entry : items) { const auto item=entry.toObject(); if (item.value("key").toString()!="291") continue;
            found=true; QVERIFY(item.value("confirmed").toBool()); QVERIFY(item.value("bandsWorked").toArray().contains("20m")); QVERIFY(!item.value("bandsConfirmed").toArray().contains("20m")); }
        QVERIFY(found);
    }
    void qslPlannerRejectsSameConnectionChanges()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QVERIFY(db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"}},"fixture").id>0); }
        QByteArray output; QVERIFY2(launch(dir,"qsllocalchangeprobe",output,8000),output.constData());
        QVERIFY2(output.contains("PROBE qsl local before=true after=false error=") && output.contains("PROBE qsl local stale=true"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(1));
    }
    void qslPlannerDisablesIgnoredPaperQueue()
    {
        using namespace decolog::core;
        for (const int mode : {0,1,2,3,4}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
            { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","en"); settings.sync(); }
            { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
              const auto id=db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"}},"fixture").id; QVERIFY(id>0);
              QslState card; card.service="card"; card.sent=mode==1 ? "I" : (mode>=3 ? "R" : "N"); card.rcvd=(mode==2 || mode==4) ? "R" : "N"; card.via="D"; QVERIFY(db.setCardState(id,card)); }
            QByteArray output; QVERIFY2(launch(dir,"qslignoredcardprobe",output,5000),output.constData());
            const QByteArray marker="PROBE verified card "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
            const auto view=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
            QCOMPARE(view.value("queueEnabled").toBool(),mode==0 || mode>=3);
            QVERIFY2(view.value("priority").toString().contains(mode==1 ? "Review required: no accepted confirmation route is available" : "Priority 1"),output.constData());
        }
    }
    void qslPlannerDesktopShowsIgnoredConfirmation()
    {
        using namespace decolog::core;
        for (const bool ignored : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
            { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("ui/language","en"); s.sync(); }
            { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
              const auto id=db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"}},"fixture").id; QVERIFY(id>0);
              QslState lotw; lotw.service="lotw"; lotw.sent="Y"; lotw.rcvd=ignored ? "I" : "N"; QVERIFY(db.writeQslState(id,lotw,true)); }
            QByteArray output; QVERIFY2(launch(dir,"qslverifiedcardprobe",output,5000),output.constData());
            const QByteArray marker="PROBE verified card "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
            const auto view=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
            QCOMPARE(view.value("ignoredVisible").toBool(),ignored);
            if (ignored) QVERIFY(view.value("ignored").toString().contains("ignored or invalid: lotw"));
        }
    }
    void qslPlannerDesktopShowsIgnoredElectronicSending()
    {
        using namespace decolog::core;
        for (const bool ignored : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
            { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("ui/language","en"); s.sync(); }
            { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
              const auto id=db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"}},"fixture").id; QVERIFY(id>0);
              QslState lotw; lotw.service="lotw"; lotw.sent=ignored ? "I" : "N"; lotw.rcvd="N"; QVERIFY(db.writeQslState(id,lotw,true)); }
            QByteArray output; QVERIFY2(launch(dir,"qslverifiedcardprobe",output,5000),output.constData());
            const QByteArray marker="PROBE verified card "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
            const auto view=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
            QCOMPARE(view.value("ignoredSentVisible").toBool(),ignored);
            if (ignored) QVERIFY(view.value("ignoredSent").toString().contains("ignored or invalid: lotw"));
            bool lotwRoute=false; for (const auto& entry:view.value("plan").toObject().value("unverifiedElectronic").toArray())
                if (entry.toObject().value("service").toString()=="lotw") lotwRoute=true;
            QCOMPARE(lotwRoute,!ignored);
        }
    }
    void qslPlannerDesktopShowsVerifiedCardNotPending()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("ui/language","en"); s.sync(); }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          const auto q=db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"}},"fixture"); QVERIFY(q.id>0);
          QslState card; card.service="card"; card.sent="Y"; card.rcvd="V"; QVERIFY(db.setCardState(q.id,card)); }
        QByteArray output; QVERIFY2(launch(dir,"qslverifiedcardprobe",output,5000),output.constData());
        const QByteArray marker="PROBE verified card "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
        const auto json=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
        const auto candidates=json.value("plan").toObject().value("candidates").toArray(); QCOMPARE(candidates.size(),1);
        const auto candidate=candidates.first().toObject(); QVERIFY(candidate.value("received").toArray().contains("card"));
        QVERIFY(!candidate.value("pending").toArray().contains("card")); QVERIFY(json.value("route").toString().contains("none recorded"));
    }
    void qslPlannerDesktopShowsBenefitsAndInvalidation_data()
    {
        QTest::addColumn<QString>("lotwState"); QTest::newRow("queued") << QStringLiteral("Q"); QTest::newRow("requested") << QStringLiteral("R");
    }
    void qslPlannerNarrowElectronicFilters_data()
    {
        QTest::addColumn<QString>("language"); QTest::newRow("english") << QStringLiteral("en"); QTest::newRow("italian") << QStringLiteral("it");
    }
    void qslPlannerNarrowElectronicFilters()
    {
        using namespace decolog::core; QFETCH(QString,language); QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("ui/language",language); s.sync(); }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          for (int i=0;i<2;++i) {
              const auto id=db.insertQso({{"CALL",i ? "K1BBB" : "K1AAA"},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"}},"fixture").id; QVERIFY(id>0);
              QslState state; state.service="lotw"; state.sent=i ? "N" : "Q"; state.rcvd=i ? "R" : "N"; QVERIFY(db.setQslState(id,state));
          } }
        QByteArray output; QVERIFY2(launch(dir,"qslplannarrowprobe",output,4500),output.constData());
        const QByteArray marker="PROBE qsl narrow "; const auto pos=output.indexOf(marker); QVERIFY2(pos>=0,output.constData());
        const auto geometry=QJsonDocument::fromJson(output.mid(pos+marker.size()).split('\n').first()).object();
        QCOMPARE(geometry.value("windowWidth").toInt(),420); QVERIFY2(geometry.value("fits").toBool(),output.constData()); QCOMPARE(geometry.value("buttons").toInt(),3);
        if (language=="it") { QVERIFY(geometry.value("label").toString().contains("in coda 1")); QVERIFY(geometry.value("buttonTexts").toArray().contains("Richiesti")); }
        else { QVERIFY(geometry.value("label").toString().contains("queued 1")); QVERIFY(geometry.value("buttonTexts").toArray().contains("Requested")); }
    }
    void qslPlannerDesktopShowsBenefitsAndInvalidation()
    {
        using namespace decolog::core;
        QFETCH(QString,lotwState);
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings s(iniPath(dir),QSettings::IniFormat); s.setValue("ui/language","en"); s.sync(); }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          auto insert=[&](const char* call,const char* dxcc) { return db.insertQso(AdifRecord{{"CALL",call},{"QSO_DATE","20261001"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"DXCC",dxcc},{"CQZ","5"},{"QSL_VIA","M0ABC"}},"import").id; };
          const qint64 first=insert("K1PAA","291"); QVERIFY(first>0); const qint64 pending=insert("K1PBB","291"); QVERIFY(pending>0); QVERIFY(insert("K1PCC","110")>0);
          EnrichmentEntry route; route.qsoId=first; route.field="QSL_VIA"; route.value="M0ABC"; route.source="fixture"; route.kind="received"; route.acquiredAt="2020-01-01T00:00:00Z"; QVERIFY(db.recordEnrichment({route}));
          QslState card; card.service="card"; card.via="B"; card.sent=lotwState=="R" ? "R" : "N"; QVERIFY(db.setCardState(first,card)); card.sent="Y"; card.sentDate="20261015"; QVERIFY(db.setCardState(pending,card));
          QslState electronic; electronic.service="lotw"; electronic.sent="Y"; QVERIFY(db.setQslState(pending,electronic));
          electronic.sent=lotwState=="Q" ? "Q" : "N"; electronic.rcvd=lotwState=="R" ? "R" : "N"; QVERIFY(db.setQslState(first,electronic));
          electronic.service="eqsl"; electronic.sent="Q"; electronic.rcvd="N"; QVERIFY(db.setQslState(first,electronic));
          electronic.service="qrz"; electronic.sent="R"; electronic.rcvd="N"; QVERIFY(db.setQslState(first,electronic)); }
        QByteArray output; QVERIFY2(launch(dir,"qslplanprobe",output,15000),output.constData());
        QVERIFY2(output.contains("PROBE qslplan status 3 potential benefits · 3 candidate QSO"),output.constData());
        QVERIFY2(output.contains("PROBE qslplan electronic LOTW: 1 QSO · 2 potential benefits") || output.contains("PROBE qslplan electronic LOTW: 1 QSO · 2 benefici potenziali"),output.constData());
        QVERIFY2(output.contains("PROBE qslplan filtered count=1 id=2") && output.contains("PROBE qslplan all count=3"), output.constData());
        QVERIFY2(output.contains("PROBE qslplan unverified count=2 first=1"),output.constData());
        QVERIFY2(output.contains(lotwState=="Q" ? "queued 1 · requested by you 0" : "queued 0 · requested by you 1"),output.constData());
        QVERIFY2(output.contains(lotwState=="Q" ? "PROBE qslplan queued count=1" : "PROBE qslplan queued count=0"),output.constData());
        QVERIFY2(output.contains(lotwState=="R" ? "PROBE qslplan requested count=1" : "PROBE qslplan requested count=0"),output.constData());
        QVERIFY2(output.contains("Station use of these services is unknown") || output.contains("Non è noto se la stazione utilizzi questi servizi"),output.constData());
        QVERIFY2(output.contains("K1PAA") && output.contains("M0ABC"),output.constData());
        QVERIFY2(output.contains("\"date\":\"2026-10-15\"") && output.contains("\"dateStatus\":\"valid\"") && output.contains("PROBE qslplan pending card: recorded sent 2026-10-15"),output.constData());
        QVERIFY2(output.contains("PROBE qslplan row K1PAA") && output.contains("DXCC 291"),output.constData());
        QVERIFY2(output.contains("PROBE qslplan states") && output.contains("Requested by you"),output.constData());
        QVERIFY2(output.contains("Requested by the contacted station:") && output.contains("qrz"),output.constData());
        if (lotwState=="R") QVERIFY2(output.contains("Requested by the contacted station: card, qrz"),output.constData());
        QVERIFY2(output.contains("Alternative: its benefits are covered by higher-priority candidates") && output.contains("\"priorityRank\":1") && output.contains("\"pendingMarginalCount\":2"),output.constData());
        QVERIFY2(output.contains("sent/unconfirmed alternatives: 2"),output.constData());
        QVERIFY2(output.contains("route evidence older than 180 days; verify") && output.contains("route source: fixture"),output.constData());
        QVERIFY2(output.contains("PROBE qslplan group M0ABC · bureau · QSO: 1, 2 · potential benefits: 2 · cost unknown"),output.constData());
        QVERIFY2(output.contains("PROBE qslplan saved cost") && output.contains("\"amount\":\"12.50\"") && output.contains("\"basis\":\"estimate\""),output.constData());
        QVERIFY2(output.contains("12.50 EUR · operator estimate"),output.constData());
        QVERIFY2(output.contains("PROBE qslplan queue cancelled true"),output.constData());
        QVERIFY2(output.contains("PROBE qslplan enqueue 1 QSO"),output.constData());
        QVERIFY2(output.contains("PROBE qslplan paperqueue queue"),output.constData());
        QVERIFY2(output.contains("PROBE qslplan confirmation") && output.contains("\"uniqueBenefits\":1"),output.constData());
        QVERIFY2(output.contains("PROBE qslplan stale true"),output.constData());
        QVERIFY2(output.contains("PROBE qslplan band result") && output.contains("\"uniqueBenefits\":0"),output.constData());
        QVERIFY2(!output.contains("TypeError"),output.constData());
        QByteArray reopened; QVERIFY2(launch(dir,"qslplanrestoreprobe",reopened,4500),reopened.constData());
        QVERIFY2(reopened.contains("PROBE qslplan restored [\"dxcc\",\"waz\"]"),reopened.constData());
        QVERIFY2(reopened.contains("PROBE qslplan restored result") && reopened.contains("\"uniqueBenefits\":0"),reopened.constData());
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto cost=qslplanner::routeCost(db,"M0ABC","B"); QVERIFY(cost.has_value()); QCOMPARE(cost->amount,QString("12.50")); QCOMPARE(db.qslStatus(1).first().sent,QString("Q")); }
    }
    void recoveredActivationReviewIsExplicitAndGuarded()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          QVERIFY(db.insertQso({{"CALL","K1HBB"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"APP_DECOLOG_ACTIVATION_REVIEW","PERIOD_UNCERTAIN"},{"APP_DECOLOG_ACTIVATION_UUID","source-session"}},"fixture").id>0); }
        QByteArray output; QVERIFY2(launch(dir,"activationreviewprobe",output,4000),output.constData());
        QVERIFY2(output.contains("PROBE activation review shown true") && output.contains("PROBE activation review cancel PERIOD_UNCERTAIN") && output.contains("PROBE activation review stale true") && output.contains("PROBE activation review saved true"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto qso=db.record(1); QVERIFY(qso);
        QVERIFY(qso->value("APP_DECOLOG_ACTIVATION_REVIEW").isEmpty()); QCOMPARE(qso->value("MY_POTA_REF"),QString("IT-0002")); QCOMPARE(qso->value("MY_GRIDSQUARE"),QString("JM76"));
        QCOMPARE(qso->value("COMMENT"),QString("concurrent review edit")); QVERIFY(!qso->value("APP_DECOLOG_ACTIVATION_REVIEWED_AT").isEmpty());
        QVERIFY(qso->value("APP_DECOLOG_ACTIVATION_UUID").isEmpty());
    }
    void recoveredActivationCanBeAssignedToRecordedSession()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          QVERIFY(db.insertQso({{"CALL","K1HBB"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"APP_DECOLOG_ACTIVATION_REVIEW","PERIOD_UNCERTAIN"}},"fixture").id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("INSERT INTO activation_run(uuid,started_at,ended_at,initial_json,last_json) VALUES('tracked-session','2026-11-01T11:00:00Z','2026-11-01T13:00:00Z','{}','{}')"));
          QVERIFY(q.exec("INSERT INTO activation_run_change(session_uuid,changed_at,event,state_json) VALUES('tracked-session','2026-11-01T11:00:00Z','start','{\"reference\":\"IT-0002\",\"myGrid\":\"JM76\"}')")); }
        QByteArray output; QVERIFY2(launch(dir,"activationassignprobe",output,4000),output.constData());
        QVERIFY2(output.contains("PROBE activation assignment sessions 2") && output.contains("PROBE activation history rows 1 reference=IT-0002") && output.contains("PROBE activation assignment saved true"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto qso=db.record(1); QVERIFY(qso);
        QCOMPARE(qso->value("APP_DECOLOG_ACTIVATION_UUID"),QString("tracked-session")); QCOMPARE(qso->value("MY_POTA_REF"),QString("IT-0002")); QVERIFY(qso->value("APP_DECOLOG_ACTIVATION_REVIEW").isEmpty());
    }
    void recoveredActivationAssignmentAcrossSessionPages()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          QVERIFY(db.insertQso({{"CALL","K1HBB"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"APP_DECOLOG_ACTIVATION_REVIEW","PERIOD_UNCERTAIN"}},"fixture").id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.prepare("INSERT INTO activation_run(uuid,started_at,ended_at,initial_json,last_json) VALUES(?, '2026-11-01T11:00:00Z','2026-11-01T13:00:00Z','{}','{}')"));
          for (int i=0;i<105;++i) { q.bindValue(0,QString("session-%1").arg(i,3,10,QLatin1Char('0'))); QVERIFY(q.exec()); } }
        QByteArray output; QVERIFY2(launch(dir,"activationpageprobe",output,4000),output.constData());
        QVERIFY2(output.contains("PROBE activation page first 101 next=true") && output.contains("PROBE activation page second 6 next=false") && output.contains("PROBE activation page retained session-000 page=0") && output.contains("PROBE activation page saved session-000 error="),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); const auto qso=db.record(1); QVERIFY(qso); QCOMPARE(qso->value("APP_DECOLOG_ACTIVATION_UUID"),QString("session-000"));
    }
    void recoveredActivationHistoryNavigatesPages()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          QVERIFY(db.insertQso({{"CALL","K1HBB"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"APP_DECOLOG_ACTIVATION_REVIEW","PERIOD_UNCERTAIN"}},"fixture").id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("INSERT INTO activation_run(uuid,started_at,ended_at,initial_json,last_json) VALUES('tracked-session','2026-11-01T11:00:00Z','2026-11-01T13:00:00Z','{}','{}')"));
          QVERIFY(q.prepare("INSERT INTO activation_run_change(session_uuid,changed_at,event,state_json) VALUES('tracked-session','2026-11-01T12:00:00Z','update',?)"));
          for (int i=0;i<55;++i) { q.bindValue(0,QString("{\"kind\":\"pota\",\"reference\":\"IT-%1\",\"myGrid\":\"JM75\",\"stationProfileId\":2}").arg(i,4,10,QLatin1Char('0'))); QVERIFY(q.exec()); } }
        const auto capture=qEnvironmentVariable("DECOLOG_ACTIVATION_HISTORY_CAPTURE");
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("activationhistorypageprobe")+(capture.isEmpty()?QString():QStringLiteral(":")+capture),output,4000),output.constData());
        QVERIFY2(output.contains("PROBE activation events first 50 next=true") && output.contains("PROBE activation events second 5 next=false") && output.contains("PROBE activation events back 50 first=IT-0000"),output.constData());
        if (!capture.isEmpty()) { QVERIFY2(output.contains("PROBE activation history image true"),output.constData()); QVERIFY(QFileInfo(capture).size()>0); }
    }
    void recoveredRecordsUseTheirJournalPeriod()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir, "", true);
        const QString path=dir.filePath("test.sqlite");
        const QDateTime now=QDateTime::currentDateTimeUtc();
        const QDateTime start=now.addSecs(-2400), change=now.addSecs(-1800), stop=now.addSecs(-1200);
        {
            LogDatabase db; QVERIFY(db.open(path));
            Activation a; a.active=true; a.kind=Activation::Kind::Pota; a.reference="IT-0001"; a.myGrid="JM75"; a.sessionUuid="historical-run"; a.startedAt=start;
            Activation b=a; b.reference="IT-0002"; b.myGrid="JM76";
            const auto json=[](const Activation& s) { return QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(s.toMap())).toJson(QJsonDocument::Compact)); };
            QSqlQuery q(db.connection()); q.prepare("INSERT INTO activation_run(uuid,started_at,ended_at,initial_json,last_json) VALUES(?,?,?,?,?)");
            q.addBindValue(a.sessionUuid); q.addBindValue(start.toString(Qt::ISODateWithMs)); q.addBindValue(stop.toString(Qt::ISODateWithMs)); q.addBindValue(json(a)); q.addBindValue(json(b)); QVERIFY(q.exec());
            const auto event=[&](const QDateTime& at, const QString& kind, const Activation& s) { QSqlQuery e(db.connection()); e.prepare("INSERT INTO activation_run_change(session_uuid,changed_at,event,state_json) VALUES(?,?,?,?)"); e.addBindValue(a.sessionUuid); e.addBindValue(at.toString(Qt::ISODateWithMs)); e.addBindValue(kind); e.addBindValue(json(s)); return e.exec(); };
            QVERIFY(event(start,"start",a)); QVERIFY(event(change,"update",b)); QVERIFY(event(stop,"stop",b));
        }
        const auto record=[](const QString& call,const QDateTime& on,const QDateTime& off) { return AdifRecord{{"CALL",call},{"QSO_DATE",on.toString("yyyyMMdd")},{"TIME_ON",on.toString("HHmmss")},{"QSO_DATE_OFF",off.toString("yyyyMMdd")},{"TIME_OFF",off.toString("HHmmss")},{"BAND","20m"},{"MODE","CW"}}; };
        const QString log=dir.filePath("decodium_log.adi"); QFile f(log); QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("Decodium ADIF\n<EOH>\n");
        f.write(adif::writeRecord(record("K1HAA",change.addSecs(-300),change.addSecs(-270))).toUtf8());
        f.write(adif::writeRecord(record("K1HBB",change.addSecs(-10),change.addSecs(10))).toUtf8());
        f.write(adif::writeRecord(record("K1HCC",change.addSecs(120),change.addSecs(150))).toUtf8()); f.close();
        QSettings decodium(dir.filePath("settings/Decodium/Decodium3.ini"),QSettings::IniFormat); decodium.setValue("Logbooks/ActivePath",log); decodium.sync();
        QByteArray output; QVERIFY2(launch(dir,"",output,26000),output.constData());
        LogDatabase db; QVERIFY(db.open(path)); QSqlQuery q(db.connection());
        QVERIFY(q.exec("SELECT id,call,IFNULL(station_profile_id,0) FROM qso WHERE call IN ('K1HAA','K1HBB','K1HCC') ORDER BY call"));
        QVERIFY(q.next()); QCOMPARE(q.value(1).toString(),QString("K1HAA")); auto first=db.record(q.value(0).toLongLong()); QVERIFY(first.has_value());
        QCOMPARE(first->value("MY_POTA_REF"),QString("IT-0001")); QCOMPARE(first->value("MY_GRIDSQUARE"),QString("JM75")); QCOMPARE(first->value("APP_DECOLOG_ACTIVATION_UUID"),QString("historical-run")); QVERIFY(first->value("STX").isEmpty()); QCOMPARE(q.value(2).toLongLong(),qint64(0));
        QVERIFY(q.next()); QCOMPARE(q.value(1).toString(),QString("K1HBB")); auto middle=db.record(q.value(0).toLongLong()); QVERIFY(middle.has_value());
        QCOMPARE(middle->value("APP_DECOLOG_ACTIVATION_REVIEW"),QString("PERIOD_UNCERTAIN")); QVERIFY(middle->value("APP_DECOLOG_ACTIVATION_UUID").isEmpty()); QVERIFY(middle->value("MY_POTA_REF").isEmpty()); QCOMPARE(q.value(2).toLongLong(),qint64(0));
        QVERIFY(q.next()); QCOMPARE(q.value(1).toString(),QString("K1HCC")); auto last=db.record(q.value(0).toLongLong()); QVERIFY(last.has_value());
        QCOMPARE(last->value("MY_POTA_REF"),QString("IT-0002")); QCOMPARE(last->value("MY_GRIDSQUARE"),QString("JM76")); QVERIFY(last->value("STX").isEmpty()); QVERIFY(!q.next());
    }
    void udpActiveRttyContestPreservesSuppliedExchangeAndTransmitter()
    {
        using namespace decolog::core;
        for (const bool serial : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("test.sqlite");
            { LogDatabase db; QVERIFY(db.open(path)); Activation session; session.active=true; session.kind=Activation::Kind::Contest;
              session.contestId="CQ-WW-RTTY"; session.serialEnabled=serial; session.nextSerial=1;
              session.startedAt=QDateTime::currentDateTimeUtc().addSecs(-60); session.sessionUuid="udp-rtty-fixture";
              const QString state=QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(session.toMap())).toJson(QJsonDocument::Compact));
              db.setSetting("activation.session",state); QSqlQuery q(db.connection());
              q.prepare("INSERT INTO activation_run(uuid,started_at,initial_json,last_json) VALUES(?,?,?,?)");
              q.addBindValue(session.sessionUuid); q.addBindValue(session.startedAt.toString(Qt::ISODate)); q.addBindValue(state); q.addBindValue(state); QVERIFY(q.exec()); }
            quint16 port=0; { QUdpSocket probe; QVERIFY(probe.bind(QHostAddress::LocalHost,0)); port=probe.localPort(); }
            QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
            env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_TRACE_ACTIVITY","1"); env.insert("DECODXLOG_GRAB_MS","7500");
            QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
            app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port",QString::number(port),"--grab",dir.filePath("screen.png")});
            QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
            while (!output.contains("[activity] UDP|info|") && timer.elapsed()<15000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(100); output+=app.readAll(); }
            QVERIFY2(output.contains("[activity] UDP|info|"),output.constData());
            QUdpSocket sender;
            for (const bool assigned : {false,true}) {
                const auto now=QDateTime::currentDateTimeUtc(); AdifRecord r{{"CALL",assigned?"K1TXB":"K1TXA"},{"QSO_DATE",now.toString("yyyyMMdd")},
                    {"TIME_ON",now.toString("HHmmss")},{"BAND","20m"},{"MODE","RTTY"},{"SRX_STRING","05 MA"},{"STX_STRING","15 DX"}};
                if (assigned) r.set("APP_DECOLOG_CONTEST_TX_ID","1");
                const auto data=wsjtx::buildLoggedAdif(assigned?"Decodium":"WSJT-X",(QStringLiteral("<EOH>\n")+adif::writeRecord(r)).toUtf8());
                QCOMPARE(sender.writeDatagram(data,QHostAddress::LocalHost,port),qint64(data.size()));
            }
            QVERIFY(app.waitForFinished(15000)); output+=app.readAll(); QCOMPARE(app.exitCode(),0);
            LogDatabase db; QVERIFY(db.open(path));
            for (const bool assigned : {false,true}) { const auto ids=db.latestIds(assigned?"K1TXB":"K1TXA",1); QCOMPARE(ids.size(),1);
                const auto r=db.record(ids.first()); QVERIFY(r); QCOMPARE(r->value("CONTEST_ID"),QString("CQ-WW-RTTY"));
                QCOMPARE(r->value("SRX_STRING"),QString("05 MA")); QCOMPARE(r->value("STX_STRING"),QString("15 DX"));
                QCOMPARE(r->value("APP_DECOLOG_CONTEST_TX_ID"),assigned?QString("1"):QString()); }
        }
    }

    void udpActivationUsesSessionProfileWithoutOverwritingSourceFields()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path = dir.filePath("test.sqlite");
        {
            LogDatabase db; QVERIFY(db.open(path));
            StationProfile profile; profile.name="UDP fixture"; profile.stationCallsign="9H1AA"; profile.operatorCall="9H1AA"; profile.myGridsquare="JN71DC"; profile.myRig="Fixture rig"; profile.myAntenna="Fixture antenna"; profile.defaultTxPwr=100; profile.isDefault=true;
            const qint64 profileId=db.saveStationProfile(profile); QVERIFY(profileId>0);
            Activation session; session.active=true; session.kind=Activation::Kind::Pota; session.reference="IT-0001";
            session.myGrid="JM75"; session.stationProfileId=profileId; session.startedAt=QDateTime::currentDateTimeUtc().addSecs(-60); session.sessionUuid="udp-session-fixture";
            const QString state=QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(session.toMap())).toJson(QJsonDocument::Compact));
            db.setSetting("activation.session", state); QSqlQuery q(db.connection());
            q.prepare("INSERT INTO activation_run(uuid,started_at,initial_json,last_json) VALUES(?,?,?,?)");
            q.addBindValue(session.sessionUuid); q.addBindValue(session.startedAt.toString(Qt::ISODate)); q.addBindValue(state); q.addBindValue(state); QVERIFY(q.exec());
        }
        quint16 port=0; { QUdpSocket probe; QVERIFY(probe.bind(QHostAddress::LocalHost, 0)); port=probe.localPort(); }
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM", "offscreen");
        env.insert("QT_QUICK_BACKEND", "software"); env.insert("DECODXLOG_DATA_ROOT", dir.filePath("data"));
        env.insert("DECODXLOG_TRACE_ACTIVITY", "1"); env.insert("DECODXLOG_GRAB_MS", "9000");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP), {"--software-renderer", "--settings", dir.filePath("settings"), "--db", path,
                                                "--port", QString::number(port), "--grab", dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("[activity] UDP|info|") && timer.elapsed()<20000) { app.waitForReadyRead(100); output += app.readAll(); }
        QVERIFY2(output.contains("[activity] UDP|info|"), output.constData());
        const auto makeRecord = [](const QString& call, bool explicitFields) {
            const QDateTime now=QDateTime::currentDateTimeUtc();
            AdifRecord record{{"CALL",call},{"QSO_DATE",now.toString("yyyyMMdd")},{"TIME_ON",now.toString("HHmmss")},{"BAND","20m"},{"MODE","CW"}};
            if (explicitFields) { record.set("STATION_CALLSIGN","9H5ZZ"); record.set("OPERATOR","9H5ZZ"); record.set("MY_GRIDSQUARE","JN95"); record.set("TX_PWR", "25"); record.set("MY_RIG", "Sender rig"); }
            return (QStringLiteral("<EOH>\n") + adif::writeRecord(record)).toUtf8();
        };
        QUdpSocket clientA, clientB;
        const QByteArray a=wsjtx::buildLoggedAdif("Decodium-A", makeRecord("K1UAA",false));
        const QByteArray b=wsjtx::buildLoggedAdif("Decodium-B", makeRecord("K1UBB",true));
        AdifRecord conflict = adif::parse(makeRecord("K1UCC", false)).records.first();
        conflict.set("STATION_CALLSIGN", "9H5ZZ");
        const QByteArray c=wsjtx::buildLoggedAdif("Decodium-B", (QStringLiteral("<EOH>\n") + adif::writeRecord(conflict)).toUtf8());
        QCOMPARE(clientA.writeDatagram(a,QHostAddress::LocalHost,port), qint64(a.size()));
        QCOMPARE(clientB.writeDatagram(b,QHostAddress::LocalHost,port), qint64(b.size()));
        QCOMPARE(clientB.writeDatagram(c,QHostAddress::LocalHost,port), qint64(c.size()));
        wsjtx::QsoLogged structured; structured.dxCall="K1UDD"; structured.timeOn=QDateTime::currentDateTimeUtc(); structured.timeOff=structured.timeOn;
        structured.txFrequencyHz=14000000; structured.mode="CW"; structured.myCall="9H1AA"; structured.myGrid="JN80";
        const QByteArray d=wsjtx::buildQsoLogged("Decodium-A", structured);
        QCOMPARE(clientA.writeDatagram(d,QHostAddress::LocalHost,port), qint64(d.size()));
        QVERIFY2(app.waitForFinished(15000), app.errorString().toUtf8().constData()); output += app.readAll();
        QVERIFY2(app.exitStatus()==QProcess::NormalExit && app.exitCode()==0, output.constData());
        QVERIFY2(output.contains("profile is unassigned"), output.constData());
        LogDatabase db; QVERIFY(db.open(path)); QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT id,call,IFNULL(station_profile_id,0) FROM qso WHERE call IN ('K1UAA','K1UBB','K1UCC','K1UDD') ORDER BY call"));
        QVERIFY(q.next()); QCOMPARE(q.value(1).toString(), QString("K1UAA")); const auto first=db.record(q.value(0).toLongLong()); QVERIFY(first.has_value());
        QCOMPARE(first->value("MY_GRIDSQUARE"), QString("JM75")); QCOMPARE(first->value("STATION_CALLSIGN"), QString("9H1AA")); QCOMPARE(first->value("OPERATOR"), QString("9H1AA")); QVERIFY(q.value(2).toLongLong()>0);
        QVERIFY(first->value("TX_PWR").isEmpty()); QVERIFY(first->value("MY_RIG").isEmpty()); QVERIFY(first->value("MY_ANTENNA").isEmpty());
        QVERIFY(q.next()); QCOMPARE(q.value(1).toString(), QString("K1UBB")); const auto second=db.record(q.value(0).toLongLong()); QVERIFY(second.has_value());
        QCOMPARE(second->value("MY_GRIDSQUARE"), QString("JN95")); QCOMPARE(second->value("STATION_CALLSIGN"), QString("9H5ZZ")); QCOMPARE(second->value("OPERATOR"), QString("9H5ZZ")); QCOMPARE(q.value(2).toLongLong(), qint64(0));
        QCOMPARE(second->value("TX_PWR"), QString("25")); QCOMPARE(second->value("MY_RIG"), QString("Sender rig"));
        QVERIFY(q.next()); QCOMPARE(q.value(1).toString(), QString("K1UCC")); const auto third=db.record(q.value(0).toLongLong()); QVERIFY(third.has_value());
        QCOMPARE(third->value("STATION_CALLSIGN"), QString("9H5ZZ")); QVERIFY(third->value("OPERATOR").isEmpty()); QCOMPARE(q.value(2).toLongLong(), qint64(0));
        QVERIFY(q.next()); QCOMPARE(q.value(1).toString(), QString("K1UDD")); const auto fourth=db.record(q.value(0).toLongLong()); QVERIFY(fourth.has_value());
        QCOMPARE(fourth->value("MY_GRIDSQUARE"), QString("JN80")); QCOMPARE(fourth->value("STATION_CALLSIGN"), QString("9H1AA"));
        QCOMPARE(fourth->value("OPERATOR"), QString("9H1AA")); QVERIFY(q.value(2).toLongLong()>0);
        QVERIFY(!q.next());
    }
    void activationSiteOverridesProfileButPreservesExplicitGrid()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); qint64 firstProfile=0, secondProfile=0;
        {
            LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
            StationProfile a; a.name="Fixture A"; a.stationCallsign="9H1AA"; a.operatorCall="9H1AA"; a.myGridsquare="JN71DC"; a.isDefault=true;
            StationProfile b; b.name="Fixture B"; b.stationCallsign="9H2BB"; b.operatorCall="9H2BB"; b.myGridsquare="JN72AA";
            firstProfile=db.saveStationProfile(a); secondProfile=db.saveStationProfile(b); QVERIFY(firstProfile>0); QVERIFY(secondProfile>0);
        }
        QByteArray output; QVERIFY2(launch(dir, QStringLiteral("activationprofileprobe"), output), output.constData());
        QVERIFY2(output.contains("start= update= errors=,,"), output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(), 3);
        QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT id,call,station_profile_id FROM qso WHERE deleted=0 ORDER BY id"));
        const QStringList calls{"K1SAA", "K1SBB", "K1SCC"}, grids{"JM75", "JN70", "JM76"}, operators{"9H1AA", "9H1AA", "9H2BB"};
        QString sessionUuid;
        for (int i=0; i<3; ++i) { QVERIFY(q.next()); QCOMPARE(q.value(1).toString(), calls.at(i));
            QCOMPARE(q.value(2).toLongLong(), i<2 ? firstProfile : secondProfile);
            const auto record = db.record(q.value(0).toLongLong()); QVERIFY(record.has_value());
            QCOMPARE(record->value("MY_GRIDSQUARE"), grids.at(i)); QCOMPARE(record->value("OPERATOR"), operators.at(i));
            QCOMPARE(record->value("MY_POTA_REF"), QString("IT-0001"));
            if (i==0) sessionUuid=record->value("APP_DECOLOG_ACTIVATION_UUID");
            QVERIFY(!sessionUuid.isEmpty()); QCOMPARE(record->value("APP_DECOLOG_ACTIVATION_UUID"), sessionUuid); }
    }
    void potaSnapshotCanBeImportedAndReviewedInDesktop()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QFile fixture(dir.filePath("test.sqlite.pota.csv"));
        QVERIFY(fixture.open(QIODevice::WriteOnly));
        fixture.write("reference,name,active,locationDesc\nUS-0015,Park,1,\"US-DC,US-MD\"\n"); fixture.close();
        {
            LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection());
            QVERIFY(q.exec("INSERT INTO activation_run(uuid,started_at,ended_at,initial_json,last_json) VALUES('pota-fixture','2020-01-01T00:00:00Z','2020-01-01T23:59:00Z','{}','{\"title\":\"POTA fixture\"}')"));
            AdifRecord record{{"CALL", "K1ABC"}, {"QSO_DATE", "20200101"}, {"TIME_ON", "120000"}, {"BAND", "20m"}, {"MODE", "CW"},
                              {"MY_POTA_REF", "US-0015@US-MD"}, {"POTA_REF", "US-0003,US-0004"}, {"APP_DECOLOG_ACTIVATION_UUID", "pota-fixture"}};
            QCOMPARE(db.insertQso(record, "manual", {}, true, 0, false).status, InsertResult::Status::Inserted);
        }
        QByteArray output; QVERIFY2(launch(dir, QStringLiteral("potacatalogueprobe"), output), output.constData());
        QVERIFY2(output.contains("PROBE potaImport success=true status=listedActive location=listed name=Park error="), output.constData());
        QVERIFY2(output.contains("PROBE potaGroup status=listedActive location=listed"), output.constData());
        QVERIFY2(output.contains("active in snapshot"), output.constData());
        QVERIFY2(output.contains("correspondent park needs review: 1 QSO") ||
                 output.contains("parco del corrispondente da verificare: 1 QSO"), output.constData());
        QVERIFY2(output.contains("PROBE potaReview call=K1ABC total=1"), output.constData());
        QVERIFY2(output.contains("reason=multipleReferences") && (output.contains("multiple correspondent parks") || output.contains("più parchi del corrispondente")), output.constData());
        QVERIFY2(output.contains("PROBE potaReview stale=false"), output.constData());
        QVERIFY2(output.contains("PROBE potaReview open QSO 1 visible=true"), output.constData());
        QVERIFY(QFileInfo::exists(dir.filePath("data/pota-catalogue.sqlite")));
    }
    void potaReviewThirdPageInDesktop()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QFile fixture(dir.filePath("test.sqlite.pota.csv"));
        QVERIFY(fixture.open(QIODevice::WriteOnly)); fixture.write("reference,name,active,locationDesc\nUS-0015,Park,1,US-MD\n"); fixture.close();
        {
            LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection());
            QVERIFY(q.exec("INSERT INTO activation_run(uuid,started_at,ended_at,initial_json,last_json) VALUES('pota-fixture','2020-01-01T00:00:00Z','2020-01-01T23:59:00Z','{}','{}')"));
            for (int i=0;i<205;++i) {
                AdifRecord record{{"CALL",QStringLiteral("K%1").arg(i,4,10,QLatin1Char('0'))},{"QSO_DATE","20200101"},
                    {"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"},{"MY_POTA_REF","US-0015"},
                    {"POTA_REF","US-0003,US-0004"},{"APP_DECOLOG_ACTIVATION_UUID","pota-fixture"}};
                QVERIFY(db.insertQso(record,"fixture",{},true,0,false).id>0);
            }
            for (int i=0;i<3;++i) {
                AdifRecord record{{"CALL",QStringLiteral("N%1").arg(i,4,10,QLatin1Char('0'))},{"QSO_DATE","20200101"},
                    {"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"},{"MY_POTA_REF","US-0015"},
                    {"APP_DECOLOG_ACTIVATION_UUID","pota-fixture"},{"APP_DECOLOG_ACTIVATION_REVIEW","PERIOD_UNCERTAIN"}};
                QVERIFY(db.insertQso(record,"fixture",{},true,0,false).id>0);
            }
        }
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("potacatalogueprobe"),output),output.constData());
        QVERIFY2(output.contains("PROBE potaReview call=K0000 total=205"),output.constData());
        QVERIFY2(output.contains("PROBE potaReview third=K0200 page=2"),output.constData());
        QVERIFY2(output.contains("PROBE potaReview back=K0100 page=1 excluded=3"),output.constData());
    }

    void potaReviewRejectsExternalChangeInDesktop()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); QFile fixture(dir.filePath("test.sqlite.pota.csv"));
        QVERIFY(fixture.open(QIODevice::WriteOnly)); fixture.write("reference,name,active,locationDesc\nUS-0015,Park,1,US-MD\n"); fixture.close();
        {
            LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection());
            QVERIFY(q.exec("INSERT INTO activation_run(uuid,started_at,ended_at,initial_json,last_json) VALUES('pota-fixture','2020-01-01T00:00:00Z','2020-01-01T23:59:00Z','{}','{}')"));
            for (int i=0;i<101;++i) {
                AdifRecord record{{"CALL",QStringLiteral("K%1").arg(i,4,10,QLatin1Char('0'))},{"QSO_DATE","20200101"},
                    {"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"},{"MY_POTA_REF","US-0015"},
                    {"POTA_REF","US-0003,US-0004"},{"APP_DECOLOG_ACTIVATION_UUID","pota-fixture"}};
                QVERIFY(db.insertQso(record,"fixture",{},true,0,false).id>0);
            }
            AdifRecord excluded{{"CALL","N0000"},{"QSO_DATE","20200101"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"},
                {"MY_POTA_REF","US-0015"},{"APP_DECOLOG_ACTIVATION_UUID","pota-fixture"},{"APP_DECOLOG_ACTIVATION_REVIEW","PERIOD_UNCERTAIN"}};
            QVERIFY(db.insertQso(excluded,"fixture",{},true,0,false).id>0);
        }
        auto env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","7000");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",dir.filePath("test.sqlite"),"--port","0","--show","potastaleprobe","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE potaReview ready for external change") && timer.elapsed()<10000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(100); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE potaReview ready for external change"),output.constData());
        {
            LogDatabase external; QVERIFY(external.openExistingReadWrite(dir.filePath("test.sqlite"))); QSqlQuery q(external.connection());
            QVERIFY2(q.exec("UPDATE qso SET comment='external change' WHERE call='N0000'"),qPrintable(q.lastError().text()));
            QCOMPARE(q.numRowsAffected(),qint64(1));
        }
        QVERIFY(app.waitForFinished(15000)); output+=app.readAll();
        QVERIFY2(output.contains("PROBE potaReview changed error=") && output.contains("visible=true rows=0"),output.constData());
        QCOMPARE(app.exitCode(),0);
    }

    void sotaOfficialUpdateInDesktopWhenRequested()
    {
        if (qEnvironmentVariable("DECOLOG_SOTA_LIVE_UI") != QLatin1String("1")) QSKIP("Live desktop update not requested");
        QTemporaryDir dir; QVERIFY(dir.isValid()); QByteArray output;
        QVERIFY2(launch(dir, QStringLiteral("sotaupdateprobe"), output, 12000), output.constData());
        QVERIFY2(output.contains("PROBE sotaOnline success=true source=official-https"), output.constData());
        QVERIFY(QFileInfo::exists(dir.filePath("data/sota-catalogue.sqlite")));
    }
    void sotaCatalogueCanBeImportedAndCheckedInDesktop()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); QFile fixture(dir.filePath("test.sqlite.sota.csv"));
        QVERIFY(fixture.open(QIODevice::WriteOnly));
        fixture.write("SOTA Summits List (Date=22/11/2026)\nSummitCode,AssociationName,RegionName,SummitName,AltM,AltFt,GridRef1,GridRef2,Longitude,Latitude,Points,BonusPoints,ValidFrom,ValidTo,ActivationCount,ActivationDate,ActivationCall\nI/LM-001,Italy,Lombardy,Monte Test,100,328,0,0,9,45,2,0,01/01/2020,31/12/2030,0,,\n"); fixture.close();
        {
            using namespace decolog::core;
            LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
            QSqlQuery q(db.connection());
            QVERIFY(q.exec("INSERT INTO activation_run(uuid,started_at,ended_at,initial_json,last_json) VALUES('catalogue-fixture','2026-11-23T00:00:00Z','2026-11-23T23:59:00Z','{}','{\"title\":\"SOTA fixture\"}')"));
            AdifRecord record{{"CALL", "K1ABC"}, {"QSO_DATE", "20261123"}, {"TIME_ON", "120000"}, {"BAND", "20m"}, {"MODE", "CW"},
                              {"MY_SOTA_REF", "I/LM-001"}, {"APP_DECOLOG_ACTIVATION_UUID", "catalogue-fixture"}};
            QCOMPARE(db.insertQso(record, "manual", {}, true, 0, false).status, InsertResult::Status::Inserted);
        }
        QByteArray output; QVERIFY2(launch(dir, QStringLiteral("sotacatalogueprobe"), output), output.constData());
        QVERIFY2(output.contains("PROBE sotaImport success=true status=active name=Monte Test version=2026-11-22 error="), output.constData());
        QVERIFY2(output.contains("PROBE sotaGroup status=active"), output.constData());
        QVERIFY2(output.contains("SOTA list: listed for this day"), output.constData());
        QVERIFY2(output.contains("version=2026-11-22"), output.constData());
        QVERIFY(QFileInfo::exists(dir.filePath("data/sota-catalogue.sqlite")));
    }
    void activationExclusionsAreShownAndPaged()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        {
            using namespace decolog::core;
            LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
            QSqlQuery q(db.connection());
            QVERIFY(q.exec("INSERT INTO activation_run(uuid,started_at,ended_at,initial_json,last_json) VALUES('fixture-session','2026-11-01T00:00:00Z','2026-11-02T00:00:00Z','{}','{\"title\":\"Fixture\"}')"));
            qint64 last = 0;
            for (int i = 0; i < 101; ++i) {
                AdifRecord r{{"CALL", QString("K%1AAA").arg(i)}, {"QSO_DATE", "20261101"}, {"TIME_ON", "120000"},
                             {"BAND", "20m"}, {"MODE", "CW"}, {"APP_DECOLOG_ACTIVATION_UUID", "fixture-session"}};
                const auto inserted = db.insertQso(r, "manual", {}, true, 0, false);
                QCOMPARE(inserted.status, InsertResult::Status::Inserted); last = inserted.id;
            }
            q.prepare("UPDATE qso SET qso_datetime_on='invalid' WHERE id=?"); q.addBindValue(last); QVERIFY(q.exec());
            AdifRecord warning{{"CALL", "K1WARN"}, {"QSO_DATE", "20261101"}, {"TIME_ON", "120100"},
                               {"BAND", "20m"}, {"MODE", "CW"}, {"MY_SOTA_REF", "not-a-summit"},
                               {"APP_DECOLOG_ACTIVATION_UUID", "fixture-session"}};
            QCOMPARE(db.insertQso(warning, "manual", {}, true, 0, false).status, InsertResult::Status::Inserted);
        }
        QByteArray output;
        QVERIFY2(launch(dir, QStringLiteral("exclusionprobe"), output), output.constData());
        QVERIFY2(output.contains("PROBE exclusions total=101 first=K0AAA reason=missingReference"), output.constData());
        QVERIFY2(output.contains("PROBE exclusions next=K100AAA reason=missingDate page=1"), output.constData());
        QVERIFY2(output.contains("PROBE exclusions back=K0AAA page=0"), output.constData());
        QVERIFY2(output.contains("no operator programme reference"), output.constData());
        QVERIFY2(output.contains("missing or invalid UTC date"), output.constData());
        QVERIFY2(output.contains("reference does not match local syntax; verify it"), output.constData());
        QVERIFY2(!output.contains("TypeError: Cannot read property 'length' of undefined"), output.constData());
    }
    void activationPreviewShowsAndExportsSeparateStationCalls()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const QString dbPath=dir.filePath("test.sqlite");
        { LogDatabase db; QVERIFY(db.open(dbPath)); QSqlQuery q(db.connection());
          QVERIFY(q.exec("INSERT INTO activation_run(uuid,started_at,ended_at,initial_json,last_json) VALUES('station-fixture','2026-11-01T00:00:00Z','2026-11-01T23:59:00Z','{}','{\"title\":\"Station fixture\"}')"));
          for (int i=0;i<2;++i) { AdifRecord r{{"CALL",i ? "K1BBB" : "K1AAA"},{"QSO_DATE","20261101"},{"TIME_ON",i ? "120100" : "120000"},
              {"BAND","20m"},{"MODE","CW"},{"STATION_CALLSIGN",i ? "9H1BBB" : "9H1AAA"},{"OPERATOR","9H1OP"},
              {"MY_GRIDSQUARE","JM75"},{"MY_POTA_REF","IT-0001"},{"APP_DECOLOG_ACTIVATION_UUID","station-fixture"}};
              QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0); }
          QVERIFY(q.exec("UPDATE qso SET adif_extra=json_set(json_remove(adif_extra,'$.MY_POTA_REF'),'$.my_pota_ref','IT-0001','$.qso_date','20261102','$.time_on','001000') WHERE call='K1AAA'")); }
        QByteArray output; QVERIFY2(launch(dir,"activationstationsprobe",output,5000),output.constData());
        QVERIFY2(output.contains("PROBE station split success=true groups=2") && output.contains("export=true") && !output.contains("first=-1") && !output.contains("second=-1"),output.constData());
        QFile file(dbPath+".station.adi"); QVERIFY(file.open(QIODevice::ReadOnly)); const auto doc=adif::parse(file.readAll());
        QCOMPARE(doc.records.size(),1); QCOMPARE(doc.records.first().value("STATION_CALLSIGN"),QString("9H1AAA"));
        QCOMPARE(doc.records.first().value("QSO_DATE"),QString("20261102"));
        QCOMPARE(doc.records.first().value("TIME_ON"),QString("001000"));
        QCOMPARE(doc.records.first().value("MY_POTA_REF"),QString("IT-0001"));
        LogDatabase db; QVERIFY(db.open(dbPath)); QCOMPARE(db.qsoCount(),qint64(2));
    }

    void partitionExportStatusShowsSuccessAndFailure()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); QByteArray output;
        QVERIFY2(launch(dir, QStringLiteral("partitionstatusprobe"), output), output.constData());
        QVERIFY2(output.contains("PROBE partition error visible=true text=TEST-EXPORT-ERROR"),output.constData());
        QVERIFY2(output.contains("PROBE partition success visible=true text=Partition file saved."),output.constData());
    }
    void realPartitionExportShowsSuccessAndFailure()
    {
        using namespace decolog::core;
        for (const bool invalid : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const auto path=dir.filePath("test.sqlite");
            { LogDatabase db; QVERIFY(db.open(path)); QSqlQuery q(db.connection());
              QVERIFY(q.exec("INSERT INTO activation_run(uuid,started_at,ended_at,initial_json,last_json) VALUES('status-fixture','2020-01-01T00:00:00Z','2020-01-01T23:59:00Z','{}','{}')"));
              AdifRecord r{{"CALL","K1ABC"},{"QSO_DATE","20200101"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"},
                           {"MY_POTA_REF","IT-0001"},{"APP_DECOLOG_ACTIVATION_UUID","status-fixture"}};
              QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0);
              if (invalid) QVERIFY(q.exec("UPDATE qso SET adif_extra=json_set(adif_extra,'$.CALL','K1;ABC')")); }
            QByteArray output; QVERIFY2(launch(dir,"realpartitionstatusprobe",output,5000),output.constData());
            if (invalid) QVERIFY2(output.contains("PROBE real partition success=false visible=true text=QSO 1 has invalid characters"),output.constData());
            else QVERIFY2(output.contains("PROBE real partition success=true visible=true text=Partition file saved."),output.constData());
            QCOMPARE(QFile::exists(path+".status.adi"),!invalid);
        }
    }
    void potaDuplicateReviewPagesNavigate()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection());
          QVERIFY(q.exec("INSERT INTO activation_run(uuid,started_at,ended_at,initial_json,last_json) VALUES('duplicate-page-fixture','2020-01-01T00:00:00Z','2020-01-01T23:59:00Z','{}','{}')"));
          QVERIFY(q.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i+1 FROM n WHERE i<205) "
                         "INSERT INTO qso(uuid,call,qso_datetime_on,band,mode,created_at,updated_at,adif_extra) "
                         "SELECT printf('page-%d',i),'K1ABC','2020-01-01T12:00:00Z','20m','CW','2020-01-01T12:00:00Z','2020-01-01T12:00:00Z','{\"APP_DECOLOG_ACTIVATION_UUID\":\"duplicate-page-fixture\",\"MY_POTA_REF\":\"IT-0001\"}' FROM n")); }
        QByteArray output; QVERIFY2(launch(dir,"potaduplicatepagesprobe",output,6000),output.constData());
        QVERIFY2(output.contains("PROBE duplicate pages success=true first=1 second=101 page=1"),output.constData());
        QVERIFY2(output.contains("PROBE duplicate back first=1 page=0"),output.constData());
        QVERIFY2(output.contains("PROBE duplicate stale edit= opened=false warning="),output.constData());
        QVERIFY2(output.contains("PROBE duplicate refreshed opened=true"),output.constData());
    }
    void multiProgramActivationKeepsOwnAndCounterpartReferencesDistinct()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QByteArray output;
        QVERIFY2(launch(dir, QStringLiteral("multiprogramprobe"), output), output.constData());
        QVERIFY2(output.contains("PROBE multiInvalid blocked=true"), output.constData());
        QVERIFY2(output.contains("PROBE multiStarted active=true sota=I/LM-001"), output.constData());
        QVERIFY2(output.contains("PROBE multiInvalidUpdate blocked=true sota=I/LM-001"), output.constData());
        QVERIFY2(output.contains("PROBE multiSaved count=2 firstError= secondError="), output.constData());
        QVERIFY2(output.contains("PROBE multiPreview reported=2 groups=6 error="), output.constData());
        QVERIFY2(output.contains("PROBE multiExport started=true"), output.constData());
        QVERIFY2(output.contains("PROBE multiExport step=0 success=true error="), output.constData());
        QVERIFY2(output.contains("PROBE closedRow exists=true"), output.constData());
        QVERIFY2(output.contains("PROBE closedPreview success=true reported=2"), output.constData());
        QVERIFY2(output.contains("PROBE closedExport started=true"), output.constData());
        QVERIFY2(output.contains("PROBE closedExport success=true error="), output.constData());
        QFile closed(dir.filePath("test.sqlite.closed.adi")); QVERIFY(closed.open(QIODevice::ReadOnly));
        QCOMPARE(decolog::core::adif::parse(closed.readAll()).records.size(), 2);
        QFile partition(dir.filePath("test.sqlite.probe.adi")); QVERIFY(partition.open(QIODevice::ReadOnly));
        const auto exported = decolog::core::adif::parse(partition.readAll()).records; QCOMPARE(exported.size(), 2);
        for (const auto& row : exported) { QCOMPARE(row.value("MY_POTA_REF"), QString("IT-0001"));
            QCOMPARE(row.value("MY_SIG"), QString("POTA")); QCOMPARE(row.value("MY_SIG_INFO"), QString("IT-0001")); }
        QVERIFY2(output.contains("PROBE multiExport SOTA started=true"), output.constData());
        QVERIFY2(output.contains("PROBE multiExport step=1 success=true error="), output.constData());
        QVERIFY2(output.contains("PROBE multiExport IOTA started=true"), output.constData());
        QVERIFY2(output.contains("PROBE multiExport step=2 success=true error="), output.constData());
        QFile sota(dir.filePath("test.sqlite.SOTA.adi")); QVERIFY(sota.open(QIODevice::ReadOnly));
        const auto summits = decolog::core::adif::parse(sota.readAll()).records; QCOMPARE(summits.size(), 1);
        QCOMPARE(summits.at(0).value("MY_SOTA_REF"), QString("I/LM-001"));
        QCOMPARE(summits.at(0).value("SOTA_REF"), QString("W2/WE-003"));
        QFile iota(dir.filePath("test.sqlite.IOTA.adi")); QVERIFY(iota.open(QIODevice::ReadOnly));
        const auto islands = decolog::core::adif::parse(iota.readAll()).records; QCOMPARE(islands.size(), 2);
        QCOMPARE(islands.at(0).value("MY_IOTA"), QString("EU-025"));
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(), 2);
        QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT id,call FROM qso WHERE deleted=0 ORDER BY id"));
        QVERIFY(q.next()); QCOMPARE(q.value(1).toString(), QString("K1AAA"));
        const auto one = db.record(q.value(0).toLongLong()); QVERIFY(one.has_value());
        QCOMPARE(one->value("MY_POTA_REF"), QString("IT-0001,IT-0002"));
        QCOMPARE(one->value("MY_SOTA_REF"), QString("I/LM-001"));
        QCOMPARE(one->value("MY_WWFF_REF"), QString("IFF-0123"));
        QCOMPARE(one->value("POTA_REF"), QString("US-1234"));
        QCOMPARE(one->value("SOTA_REF"), QString("W2/WE-003"));
        QCOMPARE(one->value("WWFF_REF"), QString("KFF-4655"));
        QVERIFY(q.next()); QCOMPARE(q.value(1).toString(), QString("K1BBB"));
        const auto two = db.record(q.value(0).toLongLong()); QVERIFY(two.has_value());
        QCOMPARE(two->value("MY_SOTA_REF"), QString("I/LM-002"));
        QCOMPARE(two->value("MY_WWFF_REF"), QString("IFF-0123"));
        QCOMPARE(two->value("MY_SIG"), QString("POTA"));
        QVERIFY(!q.next());
    }
    void historicalEntryRequiresExplicitUtcAndIgnoresCurrentSessions()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        qint64 profileId = 0;
        {
            decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
            decolog::core::StationProfile profile;
            profile.name = "Historical fixture"; profile.stationCallsign = "9H1SR";
            profile.myGridsquare = "JN71DC"; profile.isDefault = true;
            profileId = db.saveStationProfile(profile); QVERIFY(profileId > 0);
        }
        QByteArray output;
        QVERIFY2(launch(dir, QStringLiteral("historicalprobe"), output), output.constData());
        QVERIFY2(output.contains("PROBE historicalBackendMissing blocked=true count=0"), output.constData());
        QVERIFY2(output.contains("PROBE historicalMissingTime count=0 kept=true"), output.constData());
        QVERIFY2(output.contains("PROBE historicalFirst count=1 date=2026-12-31 blankTime=true"), output.constData());
        QVERIFY2(output.contains("PROBE historicalEarlier count=1 blocked=true"), output.constData());
        QVERIFY2(output.contains("PROBE historicalNext count=2 date=2027-01-01"), output.constData());
        QVERIFY2(output.contains("PROBE historicalConfirmed count=3 rover=true activationError="), output.constData());
        QVERIFY2(output.contains("PROBE historicalProfile count=4"), output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
        QCOMPARE(db.qsoCount(), 4);
        QSqlQuery q(db.connection());
        QVERIFY(q.exec("SELECT id,call,qso_datetime_on,station_profile_id FROM qso WHERE deleted=0 ORDER BY id"));
        const QStringList expectedCalls{"K1AAA", "K1BBB", "K1CCC"};
        const QStringList expectedDates{"2026-12-31T23:58:00Z", "2027-01-01T00:05:00Z", "2027-01-01T00:03:00Z"};
        for (int i = 0; i < 3; ++i) {
            QVERIFY(q.next()); QCOMPARE(q.value(1).toString(), expectedCalls.at(i));
            QCOMPARE(q.value(2).toString(), expectedDates.at(i)); QVERIFY(q.value(3).isNull());
            const auto record = db.record(q.value(0).toLongLong()); QVERIFY(record.has_value());
            QCOMPARE(record->value("APP_DECOLOG_ENTRY_CONTEXT"), QString("HISTORICAL"));
            QVERIFY(record->value("MY_GRIDSQUARE").isEmpty());
            QVERIFY(record->value("POTA_REF").isEmpty());
            QVERIFY(record->value("RST_SENT").isEmpty());
            QVERIFY(record->value("RST_RCVD").isEmpty());
        }
        QVERIFY(q.next()); QCOMPARE(q.value(1).toString(), QString("K1DDD"));
        QCOMPARE(q.value(2).toString(), QString("2027-01-01T00:04:00Z")); QCOMPARE(q.value(3).toLongLong(), profileId);
        const auto withProfile = db.record(q.value(0).toLongLong()); QVERIFY(withProfile.has_value());
        QCOMPARE(withProfile->value("MY_GRIDSQUARE"), QString("JN71DC"));
        QCOMPARE(withProfile->value("STATION_CALLSIGN"), QString("9H1SR"));
        QVERIFY(!q.next());
        const QByteArray adif = db.exportAdif();
        const auto exported = decolog::core::adif::parse(adif);
        QCOMPARE(exported.records.size(), 4);
        for (const auto &record : exported.records)
            QCOMPARE(record.value("APP_DECOLOG_ENTRY_CONTEXT"), QString("HISTORICAL"));
        decolog::core::LogDatabase imported; QVERIFY(imported.open(":memory:"));
        QCOMPARE(imported.importAdif(adif).inserted, 4);
        const auto roundtrip = decolog::core::adif::parse(imported.exportAdif());
        QCOMPARE(roundtrip.records.size(), 4);
        for (const auto &record : roundtrip.records)
            QCOMPARE(record.value("APP_DECOLOG_ENTRY_CONTEXT"), QString("HISTORICAL"));
    }
    void qslOcrDuplicateUncertaintyIsVisibleInDesktop()
    {
#ifndef Q_OS_UNIX
        QSKIP("Fixture uses a local POSIX executable");
#else
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        QDir().mkpath(dir.filePath("bin")); QFile script(dir.filePath("bin/tesseract")); QVERIFY(script.open(QIODevice::WriteOnly));
        script.write("#!/bin/sh\nprintf '5\\t1\\t1\\t1\\t1\\t1\\t0\\t0\\t1\\t1\\t99\\tK1ABC\\n5\\t1\\t1\\t1\\t1\\t2\\t0\\t0\\t1\\t1\\t20\\tK1ABC\\n'\n");
        script.close(); QVERIFY(script.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
        const QString fixture=QFINDTESTDATA("fixtures/qsl-ocr-synthetic.png"); QVERIFY(!fixture.isEmpty());
        const QString image=dir.filePath("card.png"); QVERIFY(QFile::copy(fixture,image));
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          QVERIFY(db.insertQso(AdifRecord{{"CALL","K1ABC"},{"QSO_DATE","20260923"},{"TIME_ON","1430"},{"BAND","20m"},{"MODE","CW"}},"fixture",{},true).id>0); }
        QByteArray output; QVERIFY2(launch(dir,"qslocruncertain:"+image,output,4000),output.constData());
        QVERIFY2(output.contains("PROBE qslOcr success=true") && output.contains("PROBE qslOcr uncertain=true label=K1ABC ?"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(1)); QVERIFY(db.qslAttachments(1).isEmpty());
#endif
    }

    void qslOcrSpelledDateRequiresExplicitChoice()
    {
#ifndef Q_OS_UNIX
        QSKIP("Fixture uses a local POSIX executable");
#else
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        QDir().mkpath(dir.filePath("bin")); QFile script(dir.filePath("bin/tesseract"));
        const QString fixture=QFINDTESTDATA("fixtures/qsl-ocr-synthetic.png"); QVERIFY(!fixture.isEmpty());
        const QString image=dir.filePath("card.png"); QVERIFY(QFile::copy(fixture,image));
        for (const bool valid : {true,false}) {
            QVERIFY(script.open(QIODevice::WriteOnly|QIODevice::Truncate));
            QByteArray words="K1ABC "; words+=valid ? "23 SEP 2026" : "31 FEB 2026";
            QByteArray lines; int i=0;
            for (const auto& word:words.split(' ')) lines+="5\\t1\\t1\\t1\\t1\\t"+QByteArray::number(++i)+"\\t0\\t0\\t1\\t1\\t99\\t"+word+"\\n";
            script.write("#!/bin/sh\nprintf '"+lines+"'\n"); script.close();
            QVERIFY(script.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
            QByteArray output; QVERIFY2(launch(dir,"qslocruncertain:"+image,output,4000),output.constData());
            QVERIFY2(output.contains("PROBE qslOcr success=true") && output.contains("selected=0"),output.constData());
            QCOMPARE(output.contains("2026-09-23 ? (23 SEP 2026)"),valid);
        }
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
#endif
    }

    void qslOcrTimeLabelUncertaintyAppearsInDesktop()
    {
#ifndef Q_OS_UNIX
        QSKIP("Fixture uses a local POSIX executable");
#else
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        QDir().mkpath(dir.filePath("bin")); QFile script(dir.filePath("bin/tesseract"));
        const QString fixture=QFINDTESTDATA("fixtures/qsl-ocr-synthetic.png"); QVERIFY(!fixture.isEmpty());
        const QString image=dir.filePath("card.png"); QVERIFY(QFile::copy(fixture,image));
        for (const bool uncertain : {true,false}) {
            QVERIFY(script.open(QIODevice::WriteOnly|QIODevice::Truncate));
            script.write("#!/bin/sh\nprintf '5\\t1\\t1\\t1\\t1\\t1\\t0\\t0\\t1\\t1\\t99\\tK1ABC\\n5\\t1\\t1\\t1\\t1\\t2\\t0\\t0\\t1\\t1\\t"+
                         QByteArray(uncertain ? "30" : "99")+"\\tTIME:\\n5\\t1\\t1\\t1\\t1\\t3\\t0\\t0\\t1\\t1\\t99\\t1430\\n'\n");
            script.close(); QVERIFY(script.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
            QByteArray output; QVERIFY2(launch(dir,"qslocruncertain:"+image,output,4000),output.constData());
            QVERIFY2(output.contains("PROBE qslOcr time choices=") && output.contains("14:30") && output.contains("selected=0"),output.constData());
            QCOMPARE(output.contains("14:30 ?"),uncertain);
        }
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
#endif
    }

    void qslOcrTwelveHourTimeRequiresUtcReview()
    {
#ifndef Q_OS_UNIX
        QSKIP("Fixture uses a local POSIX executable");
#else
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        QDir().mkpath(dir.filePath("bin")); QFile script(dir.filePath("bin/tesseract"));
        const QString fixture=QFINDTESTDATA("fixtures/qsl-ocr-synthetic.png"); QVERIFY(!fixture.isEmpty());
        const QString image=dir.filePath("card.png"); QVERIFY(QFile::copy(fixture,image));
        for (const bool twelveHour : {true,false}) {
            QVERIFY(script.open(QIODevice::WriteOnly|QIODevice::Truncate));
            const QByteArray first=twelveHour ? "02:30" : "14:30", second=twelveHour ? "PM" : "UTC";
            script.write("#!/bin/sh\nprintf '5\\t1\\t1\\t1\\t1\\t1\\t0\\t0\\t1\\t1\\t99\\tK1ABC\\n5\\t1\\t1\\t1\\t1\\t2\\t0\\t0\\t1\\t1\\t99\\t"+first+"\\n5\\t1\\t1\\t1\\t1\\t3\\t0\\t0\\t1\\t1\\t99\\t"+second+"\\n'\n");
            script.close(); QVERIFY(script.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
            QByteArray output; QVERIFY2(launch(dir,"qslocruncertain:"+image,output,4000),output.constData());
            QVERIFY2(output.contains("14:30") && output.contains("selected=0"),output.constData());
            QCOMPARE(output.contains("14:30 ? (02:30 PM)"),twelveHour);
            QCOMPARE(output.contains("PROBE qslOcr time zone warning=true"),twelveHour);
        }
        QVERIFY(script.open(QIODevice::WriteOnly|QIODevice::Truncate));
        script.write("#!/bin/sh\nprintf '5\\t1\\t1\\t1\\t1\\t1\\t0\\t0\\t1\\t1\\t99\\tK1ABC\\n5\\t1\\t1\\t1\\t1\\t2\\t0\\t0\\t1\\t1\\t99\\tLOCAL\\n5\\t1\\t1\\t1\\t1\\t3\\t0\\t0\\t1\\t1\\t99\\tTIME\\n5\\t1\\t1\\t1\\t1\\t4\\t0\\t0\\t1\\t1\\t99\\t1430\\n'\n");
        script.close(); QVERIFY(script.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
        QByteArray localOutput; QVERIFY2(launch(dir,"qslocruncertain:"+image,localOutput,4000),localOutput.constData());
        QVERIFY2(localOutput.contains("14:30 ? (LOCAL TIME 1430)") && localOutput.contains("selected=0") &&
                 localOutput.contains("PROBE qslOcr time zone warning=true"),localOutput.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
#endif
    }

    void qslOcrCompactDateRequiresExplicitChoice()
    {
#ifndef Q_OS_UNIX
        QSKIP("Fixture uses a local POSIX executable");
#else
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        QDir().mkpath(dir.filePath("bin")); QFile script(dir.filePath("bin/tesseract"));
        const QString fixture=QFINDTESTDATA("fixtures/qsl-ocr-synthetic.png"); QVERIFY(!fixture.isEmpty());
        const QString image=dir.filePath("card.png"); QVERIFY(QFile::copy(fixture,image));
        for (const QByteArray date : {QByteArray("20261130"), QByteArray("20260230")}) {
            QVERIFY(script.open(QIODevice::WriteOnly|QIODevice::Truncate));
            script.write("#!/bin/sh\nprintf '5\\t1\\t1\\t1\\t1\\t1\\t0\\t0\\t1\\t1\\t99\\tK1ABC\\n5\\t1\\t1\\t1\\t1\\t2\\t0\\t0\\t1\\t1\\t99\\t"+date+"\\n'\n");
            script.close(); QVERIFY(script.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
            QByteArray output; QVERIFY2(launch(dir,"qslocruncertain:"+image,output,4000),output.constData());
            QVERIFY2(output.contains("PROBE qslOcr success=true"),output.constData());
            QVERIFY2(output.contains("selected=0"),output.constData());
            QCOMPARE(output.contains("2026-11-30 ? (20261130)"),date=="20261130");
        }
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(0));
#endif
    }

    void qslOcrCompactDateFiltersOnlyAfterSelection()
    {
#ifndef Q_OS_UNIX
        QSKIP("Fixture uses a local POSIX executable");
#else
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        QDir().mkpath(dir.filePath("bin")); QFile script(dir.filePath("bin/tesseract"));
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write("#!/bin/sh\nprintf '5\\t1\\t1\\t1\\t1\\t1\\t0\\t0\\t1\\t1\\t99\\tK1ABC\\n5\\t1\\t1\\t1\\t1\\t2\\t0\\t0\\t1\\t1\\t99\\t20260923\\n5\\t1\\t1\\t1\\t1\\t3\\t0\\t0\\t1\\t1\\t99\\t14:30\\n'\n");
        script.close(); QVERIFY(script.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
        const QString fixture=QFINDTESTDATA("fixtures/qsl-ocr-synthetic.png"); QVERIFY(!fixture.isEmpty());
        const QString image=dir.filePath("card.png"); QVERIFY(QFile::copy(fixture,image));
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          for (const char* day : {"20260923","20260924"})
              QVERIFY(db.insertQso(AdifRecord{{"CALL","K1ABC"},{"QSO_DATE",day},{"TIME_ON","1430"},{"BAND","20m"},{"MODE","CW"}},"fixture",{},true,0,false).id>0); }
        QByteArray output; QVERIFY2(launch(dir,"qslocrfiltered:"+image,output,5000),output.constData());
        QVERIFY2(output.contains("PROBE qslFilters 2026-09-23 14:30"),output.constData());
        QVERIFY2(output.contains("PROBE qslFilterResult K1ABC · 2026-09-23 · 14:30 2026-09-23"),output.constData());
        QVERIFY2(output.contains("PROBE qslFilterResult K1ABC · 2026-09-24 · 14:30 2026-09-24"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(2));
        QVERIFY(db.qslAttachments(1).isEmpty()); QVERIFY(db.qslAttachments(2).isEmpty());
#endif
    }

    void qslOcrInvalidConfidenceIsVisibleInDesktop()
    {
#ifndef Q_OS_UNIX
        QSKIP("Fixture uses a local POSIX executable");
#else
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        QDir().mkpath(dir.filePath("bin")); QFile script(dir.filePath("bin/tesseract")); QVERIFY(script.open(QIODevice::WriteOnly));
        script.write("#!/bin/sh\nprintf '5\\t1\\t1\\t1\\t1\\t1\\t0\\t0\\t1\\t1\\t999\\tK1ABC\\n'\n");
        script.close(); QVERIFY(script.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
        const QString fixture=QFINDTESTDATA("fixtures/qsl-ocr-synthetic.png"); QVERIFY(!fixture.isEmpty());
        const QString image=dir.filePath("card.png"); QVERIFY(QFile::copy(fixture,image));
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          QVERIFY(db.insertQso(AdifRecord{{"CALL","K1ABC"},{"QSO_DATE","20260923"},{"TIME_ON","1430"},{"BAND","20m"},{"MODE","CW"}},"fixture",{},true).id>0); }
        QByteArray output; QVERIFY2(launch(dir,"qslocruncertain:"+image,output,4000),output.constData());
        QVERIFY2(output.contains("PROBE qslOcr success=true") && output.contains("PROBE qslOcr uncertain=true label=K1ABC ?"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(1)); QVERIFY(db.qslAttachments(1).isEmpty());
#endif
    }

    void qslOcrDialogReadsImageWithoutChangingQso()
    {
        decolog::core::TesseractOcr engine;
        if (engine.executable().isEmpty()) QSKIP("Tesseract is not installed");
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("card.png");
        const QString fixture = QFINDTESTDATA("fixtures/qsl-ocr-synthetic.png");
        QVERIFY(!fixture.isEmpty());
        QVERIFY(QFile::copy(fixture, path));
        {
            decolog::core::LogDatabase db;
            QVERIFY(db.open(dir.filePath("test.sqlite")));
            decolog::core::AdifRecord record{{"CALL", "K1ABC"}, {"QSO_DATE", "20260923"},
                                             {"TIME_ON", "143000"}, {"BAND", "20m"}, {"MODE", "SSB"}};
            QCOMPARE(db.insertQso(record, "manual", {}, true, 0, false).status, decolog::core::InsertResult::Status::Inserted);
            record.set("CALL", "K1ABO");
            QCOMPARE(db.insertQso(record, "manual", {}, true, 0, false).status, decolog::core::InsertResult::Status::Inserted);
        }
        QByteArray output;
        QVERIFY2(launch(dir, QStringLiteral("qslocrmatches:") + path, output), output.constData());
        QVERIFY2(output.contains("PROBE qslOcr success=true hasCall=true count=2"), output.constData());
        QVERIFY2(output.contains("PROBE qslMatches success=true count=1 first=K1ABC"), output.constData());
        decolog::core::LogDatabase db;
        QVERIFY(db.open(dir.filePath("test.sqlite")));
        QCOMPARE(db.qsoCount(), 2);
        QVERIFY(db.qslAttachments(1).isEmpty());
        QCOMPARE(db.record(1)->value("CALL"), QString("K1ABC"));
    }
    void qslOcrFindsMixedCaseLegacyCallInActualApp()
    {
        decolog::core::TesseractOcr engine; if (engine.executable().isEmpty()) QSKIP("Tesseract is not installed");
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("card.png");
        QVERIFY(QFile::copy(QFINDTESTDATA("fixtures/qsl-ocr-synthetic.png"),path));
        { decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          QVERIFY(db.insertQso(decolog::core::AdifRecord{{"CALL","K1ABC"},{"QSO_DATE","20260923"},{"TIME_ON","143000"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET call='k1Abc' WHERE id=1")); }
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("qslocrmatches:")+path,output,5000),output.constData());
        QVERIFY2(output.contains("PROBE qslOcr success=true hasCall=true"),output.constData());
        QVERIFY2(output.contains("PROBE qslMatches success=true count=1 first=k1Abc"),output.constData());
        QByteArray line; for (const auto& entry:output.split('\n')) if (entry.contains("PROBE qslCandidate")) line=entry;
        QVERIFY2(line.contains("k1Abc") && !line.contains("similar") && !output.contains("TypeError"),output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
        QCOMPARE(db.qsoCount(),qint64(1)); QVERIFY(db.qslAttachments(1).isEmpty());
    }

    void qslOcrSelectedQsosCanBeReviewedAndRemoved()
    {
        decolog::core::TesseractOcr engine; if (engine.executable().isEmpty()) QSKIP("Tesseract is not installed");
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("card.png"); QVERIFY(QFile::copy(QFINDTESTDATA("fixtures/qsl-ocr-synthetic.png"),path));
        { decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          for (const auto* time:{"143000","153000"}) QVERIFY(db.insertQso(decolog::core::AdifRecord{{"CALL","K1ABC"},{"QSO_DATE","20260923"},{"TIME_ON",time},{"BAND","20m"},{"MODE","FT4"}},"fixture",{},true,0,false).id>0); }
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("qslocrselection:")+path,output,5500),output.constData());
        QVERIFY2(output.contains("PROBE qslSelectionReview before=2") && output.contains("after=1") && output.contains("FT4") && !output.contains("TypeError"),output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(2));
        QCOMPARE(db.qslAttachments(1).size()+db.qslAttachments(2).size(),1);
        QVERIFY(db.record(1)->value("QSL_RCVD").isEmpty()); QVERIFY(db.record(2)->value("QSL_RCVD").isEmpty());
    }

    void qslOcrCandidateShowsFt4()
    {
        decolog::core::TesseractOcr engine; if (engine.executable().isEmpty()) QSKIP("Tesseract is not installed");
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("card.png"); QVERIFY(QFile::copy(QFINDTESTDATA("fixtures/qsl-ocr-synthetic.png"),path));
        { decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          QVERIFY(db.insertQso(decolog::core::AdifRecord{{"CALL","K1ABC"},{"QSO_DATE","20260923"},{"TIME_ON","143000"},{"BAND","20m"},{"MODE","FT4"}},"fixture").id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET qso_datetime_on='2026-09-23T15:30:00+01:00'")); }
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("qslocrmatches:")+path,output,5000),output.constData());
        QByteArray line; for (const auto& entry:output.split('\n')) if (entry.contains("PROBE qslCandidate")) line=entry;
        QVERIFY2(line.contains("K1ABC") && line.contains("FT4") && !line.contains("MFSK") && line.contains("2026-09-23T14:30:00Z"),output.constData());
    }

    void qslOcrDialogShowsSimilarCallsOnRequest()
    {
        decolog::core::TesseractOcr engine; if (engine.executable().isEmpty()) QSKIP("Tesseract is not installed");
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("card.png");
        QVERIFY(QFile::copy(QFINDTESTDATA("fixtures/qsl-ocr-synthetic.png"),path));
        { decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          for (const auto* call : {"K1ABC","K1ABO","K1AB","K1XYZ"})
            QVERIFY(db.insertQso(decolog::core::AdifRecord{{"CALL",call},{"QSO_DATE","20260923"},{"TIME_ON","143000"},{"BAND","20m"},{"MODE","SSB"}},"fixture").id>0); }
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("qslocrsimilar:")+path,output,4500),output.constData());
        QVERIFY2(output.contains("PROBE qslMatches success=true count=3"),output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(4)); QVERIFY(db.qslAttachments(1).isEmpty());
    }
    void qslOcrRequiresCallChoiceBeforeSearch()
    {
        decolog::core::TesseractOcr engine; if (engine.executable().isEmpty()) QSKIP("Tesseract is not installed");
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("card.png");
        QVERIFY(QFile::copy(QFINDTESTDATA("fixtures/qsl-ocr-synthetic.png"),path));
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("qslocruncertain:")+path,output,5000),output.constData());
        QVERIFY2(output.contains("PROBE qslOcr call selection=0 searchEnabled=false"),output.constData());
    }
    void qslOcrManualEntryAndRescanReset()
    {
        decolog::core::TesseractOcr engine; if (engine.executable().isEmpty()) QSKIP("Tesseract is not installed");
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("card.png");
        QVERIFY(QFile::copy(QFINDTESTDATA("fixtures/qsl-ocr-synthetic.png"),path));
        { decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          for (const auto* call : {"K1ABC","K1XYZ"}) QVERIFY(db.insertQso(decolog::core::AdifRecord{{"CALL",call},{"QSO_DATE","20260923"},{"TIME_ON","143000"},{"BAND","20m"},{"MODE","SSB"}},"fixture").id>0); }
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("qslocrreset:")+path,output,8000),output.constData());
        QVERIFY2(output.contains("PROBE qslOcr manual enabled=true"),output.constData());
        QVERIFY2(output.contains("PROBE qslOcr manual result=K1XYZ success=true"),output.constData());
        QVERIFY2(output.contains("PROBE qslOcr rescan selection=0 enabled=false"),output.constData());
    }

    void qslOcrDialogShowsNoExactMatch()
    {
        decolog::core::TesseractOcr engine;
        if (engine.executable().isEmpty()) QSKIP("Tesseract is not installed");
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString path = dir.filePath("card.png");
        QVERIFY(QFile::copy(QFINDTESTDATA("fixtures/qsl-ocr-synthetic.png"), path));
        {
            decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
            decolog::core::AdifRecord record{{"CALL", "K1ABO"}, {"QSO_DATE", "20260923"},
                                             {"TIME_ON", "143000"}, {"BAND", "20m"}, {"MODE", "SSB"}};
            QCOMPARE(db.insertQso(record, "manual", {}, true, 0, false).status, decolog::core::InsertResult::Status::Inserted);
        }
        QByteArray output;
        QVERIFY2(launch(dir, QStringLiteral("qslocrmatches:") + path, output), output.constData());
        QVERIFY2(output.contains("PROBE qslMatches success=true count=0 first= noMatchNotice=true"), output.constData());
    }
    void qslOcrDialogFiltersBySelectedUtcDateAndTime()
    {
        decolog::core::TesseractOcr engine; if (engine.executable().isEmpty()) QSKIP("Tesseract is not installed");
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("card.png");
        QVERIFY(QFile::copy(QFINDTESTDATA("fixtures/qsl-ocr-synthetic.png"),path));
        { decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          for (const QString& date : {QString("20260923"),QString("20260924")})
              QCOMPARE(db.insertQso(decolog::core::AdifRecord{{"CALL","K1ABC"},{"QSO_DATE",date},{"TIME_ON","143000"},{"BAND","20m"},{"MODE","SSB"}},"manual",{},true,0,false).status,decolog::core::InsertResult::Status::Inserted); }
        QByteArray output; QVERIFY2(launch(dir,QStringLiteral("qslocrfiltered:")+path,output,5000),output.constData());
        QVERIFY2(output.contains("PROBE qslFilters 2026-09-23 14:30") && output.contains("PROBE qslMatches success=true count=1 first=K1ABC"),output.constData());
        QVERIFY2(output.contains("PROBE qslFilterResult K1ABC · 2026-09-23 · 14:30 2026-09-23") && output.contains("PROBE qslFilterResult K1ABC · 2026-09-24 · 14:30 2026-09-24"),output.constData());
        QVERIFY2(!output.contains("TypeError"),output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(2)); QVERIFY(db.qslAttachments(1).isEmpty());
    }
    void qslOcrExplicitlyAttachesSnapshotToTwoQsos()
    {
        decolog::core::TesseractOcr engine;
        if (engine.executable().isEmpty()) QSKIP("Tesseract is not installed");
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString path = dir.filePath("card.png");
        QVERIFY(QFile::copy(QFINDTESTDATA("fixtures/qsl-ocr-synthetic.png"), path));
        QFile original(path); QVERIFY(original.open(QIODevice::ReadOnly)); const QByteArray bytes = original.readAll(); original.close();
        {
            decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
            for (const QString &time : {"143000", "153000"}) {
                decolog::core::AdifRecord record{{"CALL", "K1ABC"}, {"QSO_DATE", "20260923"},
                                                 {"TIME_ON", time}, {"BAND", "20m"}, {"MODE", "SSB"}};
                QCOMPARE(db.insertQso(record, "manual", {}, true, 0, false).status, decolog::core::InsertResult::Status::Inserted);
            }
            decolog::core::AdifRecord other{{"CALL","K1XYZ"},{"QSO_DATE","20260923"},{"TIME_ON","143000"},{"BAND","20m"},{"MODE","SSB"}};
            QCOMPARE(db.insertQso(other,"manual",{},true,0,false).status,decolog::core::InsertResult::Status::Inserted);
        }
        QByteArray output;
        QVERIFY2(launch(dir, QStringLiteral("qslocrattach:") + path, output), output.constData());
        QVERIFY2(output.contains("PROBE qslMatches success=true count=2 first=K1ABC"), output.constData());
        QVERIFY2(output.contains("PROBE qslAcquire success=true selected=2 newLinks=2"), output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
        QCOMPARE(db.qsoCount(), 3);
        const auto first = db.qslAttachments(1), second = db.qslAttachments(2);
        QCOMPARE(first.size(), 1); QCOMPARE(second.size(), 1);
        QCOMPARE(first.first().id, second.first().id);
        QCOMPARE(db.qslAttachmentData(first.first().id), bytes);
        QVERIFY(db.qslAttachments(3).isEmpty()); QVERIFY(db.qslStatus(3).isEmpty());
        QSqlQuery journal(db.connection()); QVERIFY(journal.exec("SELECT ocr_text FROM qsl_ocr_acquisition"));
        QVERIFY(journal.next()); QVERIFY(journal.value(0).toString().contains("K1ABC")); QVERIFY(!journal.next());
        QVERIFY(db.record(1)->value("QSL_RCVD").isEmpty());
    }
    void qslOcrHistoryUndoPreservesPreviouslyExistingLink()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString path = QFINDTESTDATA("fixtures/qsl-ocr-synthetic.png"); QVERIFY(!path.isEmpty());
        QFile image(path); QVERIFY(image.open(QIODevice::ReadOnly)); const QByteArray bytes = image.readAll();
        const QString hash = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        qint64 attachment = 0;
        {
            decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
            QVariantList selected;
            for (const QString &call : {"K1ABC", "K1DEF"}) {
                decolog::core::AdifRecord record{{"CALL", call}, {"QSO_DATE", "20260923"}, {"TIME_ON", "143000"}, {"BAND", "20m"}, {"MODE", "SSB"}};
                const auto inserted = db.insertQso(record, "manual", {}, true, 0, false);
                QCOMPARE(inserted.status, decolog::core::InsertResult::Status::Inserted);
                QSqlQuery q(db.connection()); q.prepare("SELECT uuid,revision FROM qso WHERE id=?"); q.addBindValue(inserted.id); QVERIFY(q.exec()); QVERIFY(q.next());
                selected << QVariantMap{{"id", inserted.id}, {"uuid", q.value(0)}, {"revision", q.value(1)}};
            }
            attachment = db.addQslAttachment(bytes, "card.png", "image/png", {1}); QVERIFY(attachment > 0);
            std::atomic_bool cancelled{false};
            const auto result = decolog::core::QslOcrAcquisition::execute(db.path(), path, hash, "card.png", "K1ABC K1DEF", selected, &cancelled);
            QVERIFY2(result.value("ok").toBool(), qPrintable(result.value("error").toString()));
            QCOMPARE(result.value("newLinks").toInt(), 1);
        }
        QByteArray output;
        QVERIFY2(launch(dir, QStringLiteral("qslocrundo"), output), output.constData());
        QVERIFY2(output.contains("PROBE qslUndo success=true removed=1"), output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
        QCOMPARE(db.qsoCount(), 2); QCOMPARE(db.qslAttachments(1).size(), 1); QVERIFY(db.qslAttachments(2).isEmpty());
        QCOMPARE(db.qslAttachmentData(attachment), bytes);
        QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT undone_at FROM qsl_ocr_acquisition")); QVERIFY(q.next()); QVERIFY(!q.value(0).isNull());
    }
    void qslOcrChangedOriginAppearsInActivity()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("test.sqlite");
        const QString image=QFINDTESTDATA("fixtures/qsl-ocr-synthetic.png"); QFile f(image); QVERIFY(f.open(QIODevice::ReadOnly)); const auto bytes=f.readAll();
        const QString hash=QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()); QString uuid;
        { LogDatabase db; QVERIFY(db.open(path)); const auto qso=db.insertQso(AdifRecord{{"CALL","K1ABC"},{"QSO_DATE","20260923"},{"TIME_ON","1430"},{"BAND","20m"},{"MODE","CW"}},"fixture",{},true,0,false); QVERIFY(qso.id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT uuid,revision FROM qso")); QVERIFY(q.next()); const QVariantList selected{QVariantMap{{"id",qso.id},{"uuid",q.value(0)},{"revision",q.value(1)}}}; q.finish(); std::atomic_bool cancelled{false};
          QVERIFY(QslOcrAcquisition::execute(path,image,hash,"card.png","ocr",selected,&cancelled).value("ok").toBool()); QVERIFY(q.exec("SELECT uuid FROM qsl_ocr_acquisition WHERE id=1")); QVERIFY(q.next()); uuid=q.value(0).toString(); }
        auto env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software"); env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","6500");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels); app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show","ocralertprobe:"+uuid,"--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start(); while (!output.contains("PROBE ocrAlert started=true") && timer.elapsed()<10000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(100); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE ocrAlert started=true"),output.constData());
        const QString connection="ocr-alert-observer"; { QSqlDatabase observer=QSqlDatabase::addDatabase("QSQLITE",connection); observer.setConnectOptions("QSQLITE_OPEN_READONLY"); observer.setDatabaseName(path); QVERIFY(observer.open()); bool committed=false; timer.restart();
          while (!committed && timer.elapsed()<2500) { QSqlQuery q(observer); QVERIFY(q.exec("SELECT count(*) FROM qsl_ocr_review")); QVERIFY(q.next()); committed=q.value(0).toInt()==1; if (!committed) QTest::qSleep(10); } QVERIFY(committed); observer.close(); }
        QSqlDatabase::removeDatabase(connection); if (!QFile::rename(path,dir.filePath("moved.sqlite"))) { app.kill(); app.waitForFinished(); QSKIP("Platform does not allow replacing an open SQLite file"); }
        QVERIFY(app.waitForFinished(15000)); output+=app.readAll(); QVERIFY2(app.exitCode()==0,output.constData());
        QVERIFY2(output.contains("PROBE ocrAlert done=false category=OCR message=") && output.contains("test.sqlite"),output.constData());
    }
    void qslOcrHistorySavesReviewedTextSeparately()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString image=QFINDTESTDATA("fixtures/qsl-ocr-synthetic.png"); QVERIFY(!image.isEmpty());
        QFile f(image); QVERIFY(f.open(QIODevice::ReadOnly)); const QByteArray bytes=f.readAll();
        const QString hash=QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
        { decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          const auto qso=db.insertQso(decolog::core::AdifRecord{{"CALL","K1ABC"},{"QSO_DATE","20260923"},{"TIME_ON","143000"},{"BAND","20m"},{"MODE","SSB"}},"manual",{},true,0,false); QVERIFY(qso.id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT uuid,revision FROM qso WHERE id=1")); QVERIFY(q.next());
          const QVariantList selected{QVariantMap{{"id",qso.id},{"uuid",q.value(0)},{"revision",q.value(1)}}}; std::atomic_bool cancelled{false};
          QVERIFY(decolog::core::QslOcrAcquisition::execute(db.path(),image,hash,"card.png","Original OCR",selected,&cancelled).value("ok").toBool()); }
        QByteArray output; QVERIFY2(launch(dir,"qslocrreview",output,5000),output.constData());
        QVERIFY2(output.contains("PROBE qslReview saved=true") && output.contains("PROBE qslReview restored Operator corrected K1ABC"),output.constData());
        QByteArray reopened; QVERIFY2(launch(dir,"qslocrreview",reopened,4000),reopened.constData());
        QVERIFY2(reopened.contains("PROBE qslReview restored Operator corrected K1ABC"),reopened.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QSqlQuery q(db.connection());
        QVERIFY(q.exec("SELECT a.ocr_text,r.reviewed_text FROM qsl_ocr_acquisition a JOIN qsl_ocr_review r ON r.acquisition_id=a.id")); QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(),QString("Original OCR")); QCOMPARE(q.value(1).toString(),QString("Operator corrected K1ABC")); QVERIFY(!q.next());
        QCOMPARE(db.qsoCount(),qint64(1)); QVERIFY(db.record(1)->value("QSL_RCVD").isEmpty()); QCOMPARE(db.qslAttachments(1).size(),1);
        QVERIFY(q.exec("SELECT a.id,a.uuid,r.id FROM qsl_ocr_acquisition a JOIN qsl_ocr_review r ON r.acquisition_id=a.id")); QVERIFY(q.next());
        const qint64 acquisitionId=q.value(0).toLongLong(), latest=q.value(2).toLongLong(); const QString uuid=q.value(1).toString(); q.finish();
        std::atomic_bool cancelled{false};
        QVERIFY(decolog::core::QslOcrAcquisition::saveReviewExecute(db.path(),acquisitionId,uuid,latest,"Second operator correction",&cancelled).value("ok").toBool());
        QByteArray revisions; QVERIFY2(launch(dir,"qslocrrevisions",revisions,5000),revisions.constData());
        QVERIFY2(revisions.contains("PROBE qslRevisions Second operator correction | Operator corrected K1ABC"),revisions.constData());
    }
    void roverManualQsoRespectsHistoryAndExplicitOverride()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QByteArray output;
        QVERIFY2(launch(dir, QStringLiteral("roverprobe"), output), output.constData());
        QVERIFY2(output.contains("PROBE roverStarted=true grid=JN71DC"), output.constData());
        QVERIFY2(output.contains("PROBE roverFirst count=1 closed=true"), output.constData());
        QVERIFY2(output.contains("PROBE roverAmbiguous kept=true count=1"), output.constData());
        QVERIFY2(output.contains("PROBE roverOverride closed=true count=2"), output.constData());
        QVERIFY2(output.contains("PROBE roverActivation error= kept=true count=2"), output.constData());
        QVERIFY2(output.contains("PROBE roverActivationOverride closed=true count=3"), output.constData());
        decolog::core::LogDatabase db;
        QVERIFY(db.open(dir.filePath(QStringLiteral("test.sqlite"))));
        QCOMPARE(db.qsoCount(), 3);
        QSqlQuery q(db.connection());
        QVERIFY(q.exec("SELECT id,call FROM qso WHERE deleted=0 ORDER BY id"));
        QVERIFY(q.next()); QCOMPARE(q.value(1).toString(), QStringLiteral("K1AAA")); QCOMPARE(db.record(q.value(0).toLongLong())->value("MY_GRIDSQUARE"), QStringLiteral("JN71DC"));
        QVERIFY(q.next()); QCOMPARE(q.value(1).toString(), QStringLiteral("K1BBB")); QCOMPARE(db.record(q.value(0).toLongLong())->value("MY_GRIDSQUARE"), QStringLiteral("JM67AB"));
        QVERIFY(q.next()); QCOMPARE(q.value(1).toString(), QStringLiteral("K1CCC")); QCOMPARE(db.record(q.value(0).toLongLong())->value("MY_GRIDSQUARE"), QStringLiteral("JM67AB"));
        QVERIFY(!q.next());
        const auto exported = db.exportAdif();
        const auto parsed = decolog::core::adif::parse(exported);
        QCOMPARE(parsed.records.size(), 3);
        QCOMPARE(parsed.records.at(0).value("MY_GRIDSQUARE"), QStringLiteral("JN71DC"));
        QCOMPARE(parsed.records.at(1).value("MY_GRIDSQUARE"), QStringLiteral("JM67AB"));
        QCOMPARE(parsed.records.at(2).value("MY_GRIDSQUARE"), QStringLiteral("JM67AB"));
        decolog::core::LogDatabase imported;
        QVERIFY(imported.open(":memory:"));
        QCOMPARE(imported.importAdif(exported).inserted, 3);
        const auto roundtrip = decolog::core::adif::parse(imported.exportAdif());
        QCOMPARE(roundtrip.records.size(), 3);
        QCOMPARE(roundtrip.records.at(0).value("MY_GRIDSQUARE"), QStringLiteral("JN71DC"));
        QCOMPARE(roundtrip.records.at(1).value("MY_GRIDSQUARE"), QStringLiteral("JM67AB"));
        QCOMPARE(roundtrip.records.at(2).value("MY_GRIDSQUARE"), QStringLiteral("JM67AB"));
        QSqlQuery history(db.connection());
        QVERIFY(history.exec("SELECT COUNT(*) FROM rover_position")); QVERIFY(history.next()); QCOMPARE(history.value(0).toInt(), 2);
    }
    void vuccBoundaryPreviewInApplication()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        {
            decolog::core::LogDatabase db;
            QVERIFY(db.open(dir.filePath(QStringLiteral("test.sqlite"))));
            const QByteArray input = "<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:2>6m<MODE:2>CW"
                                     "<QSL_RCVD:1>Y<GRIDSQUARE:4>EM98<VUCC_GRIDS:19>EM98,FM08,EM97,FM07<EOR>";
            QCOMPARE(db.importAdif(input).inserted, 1);
        }
        QByteArray output;
        QVERIFY2(launch(dir, QStringLiteral("vuccboundary"), output), output.constData());
        const QByteArray marker = "PROBE vuccBoundary ";
        const int start = output.indexOf(marker);
        QVERIFY2(start >= 0, output.constData());
        const int end = output.indexOf('\n', start);
        const auto document = QJsonDocument::fromJson(output.mid(start + marker.size(), end - start - marker.size()));
        QVERIFY(!document.isNull());
        QCOMPARE(document.object().value("eligible").toArray().size(), 4);
        QVERIFY(!document.object().value("officialRulesVerified").toBool());
        decolog::core::LogDatabase db;
        QVERIFY(db.open(dir.filePath(QStringLiteral("test.sqlite"))));
        QCOMPARE(db.qsoCount(), 1);
    }

    void exportTrackerQsoFixture()
    {
        const QString path = qEnvironmentVariable("DECOLOG_TEST_SATELLITE_DB");
        if (path.isEmpty())
            QSKIP("Set DECOLOG_TEST_SATELLITE_DB to verify a saved tracker QSO");
        decolog::core::LogDatabase source;
        QVERIFY(source.open(path));
        const QByteArray exported = source.exportAdif("fixture");
        const auto document = decolog::core::adif::parse(exported);
        QCOMPARE(document.records.size(), 1);
        const auto &qso = document.records.first();
        QCOMPARE(qso.value("CALL"), QStringLiteral("K1AAA"));
        const QString expectedTx=qEnvironmentVariable("DECOLOG_TEST_SATELLITE_TX",QStringLiteral("145.998596"));
        const QString expectedRx=qEnvironmentVariable("DECOLOG_TEST_SATELLITE_RX",QStringLiteral("435.004184"));
        QCOMPARE(qso.value("FREQ"), expectedTx);
        QCOMPARE(qso.value("FREQ_RX"), expectedRx);
        QCOMPARE(qso.value("BAND"), QStringLiteral("2m"));
        QCOMPARE(qso.value("BAND_RX"), QStringLiteral("70cm"));
        QCOMPARE(qso.value("PROP_MODE"), QStringLiteral("SAT"));
        QCOMPARE(qso.value("SAT_NAME"), QStringLiteral("OSCAR-7"));
        QCOMPARE(qso.value("SAT_MODE"), QStringLiteral("V/U"));
        QCOMPARE(qso.value("MODE"), qEnvironmentVariable("DECOLOG_TEST_SATELLITE_MODE"));
        decolog::core::LogDatabase imported;
        QVERIFY(imported.open(":memory:"));
        QCOMPARE(imported.importAdif(exported).inserted, 1);
        const auto roundtrip = decolog::core::adif::parse(imported.exportAdif());
        QCOMPARE(roundtrip.records.size(), 1);
        QCOMPARE(roundtrip.records.first().value("FREQ_RX"), expectedRx);
        QCOMPARE(roundtrip.records.first().value("SAT_NAME"), QStringLiteral("OSCAR-7"));
        QCOMPARE(roundtrip.records.first().value("SAT_MODE"), QStringLiteral("V/U"));
    }

    void satelliteTransmitFrequencyMatchesSelectedBand()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        QByteArray output; QVERIFY2(launch(dir,"satellitebandguard",output,4000),output.constData());
        QVERIFY2(output.contains("PROBE satellite band guard mismatch=true invalid=true good=true bandOnly=true terrestrial=true"),output.constData());
        LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QCOMPARE(db.qsoCount(),qint64(3));
        const auto adif=decolog::core::adif::parse(db.exportAdif()); QCOMPARE(adif.records.size(),3);
        bool found=false; for (const auto& r : adif.records) if (r.value("CALL")=="K1GOOD") {
            found=true; QCOMPARE(r.value("BAND"),QString("2m")); QCOMPARE(r.value("BAND_RX"),QString("70cm"));
            QCOMPARE(r.value("FREQ_RX"),QString("435.250000")); QCOMPARE(r.value("PROP_MODE"),QString("SAT"));
        } QVERIFY(found);
    }

    void manualSatelliteSplitPersistsBothFrequencies()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QByteArray output;
        QVERIFY2(launch(dir, QStringLiteral("satellitesplit"), output), output.constData());
        QVERIFY2(output.contains("PROBE satelliteInvalid kept=true"), output.constData());
        QVERIFY2(output.contains("PROBE satelliteSaved closed=true"), output.constData());
        decolog::core::LogDatabase db;
        QVERIFY(db.open(dir.filePath(QStringLiteral("test.sqlite"))));
        QCOMPARE(db.qsoCount(), 1);
        QSqlQuery q(db.connection());
        QVERIFY(q.exec("SELECT freq,freq_rx,band,band_rx,sat_name,sat_mode,prop_mode FROM qso WHERE deleted=0"));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toDouble(), 145.9);
        QCOMPARE(q.value(1).toDouble(), 435.25);
        QCOMPARE(q.value(2).toString(), QStringLiteral("2m"));
        QCOMPARE(q.value(3).toString(), QStringLiteral("70cm"));
        QCOMPARE(q.value(4).toString(), QStringLiteral("FO-29"));
        QCOMPARE(q.value(5).toString(), QStringLiteral("U/V"));
        QCOMPARE(q.value(6).toString(), QStringLiteral("SAT"));
        const QByteArray adif = db.exportAdif().toLower();
        QVERIFY(adif.contains("<freq_rx:10>435.250000"));
        QVERIFY(adif.contains("<band_rx:4>70cm"));
    }

    void radioNetDraftRejectsChangedSessionUuid()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true); const auto path=dir.filePath("test.sqlite");
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","en"); settings.sync(); }
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","7000"); QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show","radionetstaledraftprobe","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE radioNetStaleDraft ready") && timer.elapsed()<15000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(100); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE radioNetStaleDraft ready true"),output.constData());
        { LogDatabase writer; QVERIFY(writer.open(path)); QSqlQuery q(writer.connection()); QVERIFY(q.exec("UPDATE radio_net_session SET uuid='00000000-0000-4000-8000-000000000001' WHERE id=1")); }
        QVERIFY(app.waitForFinished(20000)); output+=app.readAll(); QCOMPARE(app.exitStatus(),QProcess::NormalExit); QCOMPARE(app.exitCode(),0);
        QVERIFY2(output.contains("PROBE radioNetStaleDraft result") && output.contains("\"visible\":true") &&
                 output.contains("The radio net session or participant no longer matches this QSO.") && !output.contains("TypeError"),output.constData());
        LogDatabase db; QVERIFY(db.open(path)); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void radioNetRejectsReplacedOpenLog()
    {
#ifndef Q_OS_UNIX
        QSKIP("Open file replacement fixture is currently tested on Unix only");
#else
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        const auto path=dir.filePath("test.sqlite"),copy=dir.filePath("copy.sqlite"),moved=dir.filePath("original.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); RadioNet net(&db); QVERIFY(net.start("Session")); }
        QVERIFY(QFile::copy(path,copy)); QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software");
        env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","7000"); QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show","radionetreplacedprobe","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE radionetreplaced ready") && timer.elapsed()<15000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(100); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE radionetreplaced ready true"),output.constData()); QVERIFY(QFile::rename(path,moved)); QVERIFY(QFile::copy(copy,path));
        QVERIFY(app.waitForFinished(20000)); output+=app.readAll(); QCOMPARE(app.exitStatus(),QProcess::NormalExit); QCOMPARE(app.exitCode(),0);
        QVERIFY2(output.contains("\"accepted\":false") && output.contains("\"session\":{}") && output.contains("\"sessions\":0") && output.contains("\"reminderError\":true") && !output.contains("TypeError"),output.constData());
        LogDatabase db; QVERIFY(db.open(path)); QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT COUNT(*) FROM radio_net_member")); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),0);
#endif
    }
    void radioNetReminderReadFailureIsVisible()
    {
        using namespace decolog::core;
        QTemporaryDir dir; QVERIFY(dir.isValid()); seed(dir,"",true);
        { QSettings settings(iniPath(dir),QSettings::IniFormat); settings.setValue("ui/language","en"); settings.sync(); }
        { LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); RadioNet net(&db);
          QVERIFY(net.start("First")); QVERIFY(net.setReminder(60));
          QSqlQuery q(db.connection()); QVERIFY(q.exec("DROP TABLE radio_net_event")); }
        QByteArray output; QVERIFY2(launch(dir,"radioneterrorprobe",output,3500),output.constData());
        QVERIFY2(output.contains("PROBE net reminder error banner=true text=Radio net reminders unavailable") &&
                 output.contains("PROBE net reminder error dialog=true text=Radio net reminders unavailable:"),output.constData());
        QVERIFY2(!output.contains("TypeError"),output.constData());
    }

    void radioNetReminderVisibleWithDialogClosed()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); QByteArray output;
        QVERIFY2(launch(dir, QStringLiteral("radionetbackgroundprobe"), output, 4500), output.constData());
        QVERIFY2(output.contains("PROBE net background due=true dialog=false"), output.constData());
        QVERIFY2(output.contains("PROBE net background opened=true"), output.constData());
        QVERIFY2(output.contains("PROBE net background cleared=true"), output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath(QStringLiteral("test.sqlite"))));
        QCOMPARE(db.qsoCount(), qint64(0));
    }

    void radioNetReminderWhileAnotherSessionIsOpen()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); QByteArray output;
        QVERIFY2(launch(dir, QStringLiteral("radionetotherreminderprobe"), output, 4500), output.constData());
        QVERIFY2(output.contains("PROBE net other due=true"), output.constData());
        QVERIFY2(output.contains("PROBE net other selected=true"), output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath(QStringLiteral("test.sqlite"))));
        QCOMPARE(db.qsoCount(), qint64(0));
    }

    void radioNetReminderForUnselectedSession()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); QByteArray output;
        QVERIFY2(launch(dir, QStringLiteral("radionetmultireminderprobe"), output, 4500), output.constData());
        QVERIFY2(output.contains("PROBE net background due=true dialog=false"), output.constData());
        QVERIFY2(output.contains("PROBE net background opened=true correctSession=true"), output.constData());
        QVERIFY2(output.contains("PROBE net background cleared=true"), output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath(QStringLiteral("test.sqlite"))));
        QCOMPARE(db.qsoCount(), qint64(0));
    }

    void radioNetReminderShowsWhenDue()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QByteArray output;
        QVERIFY2(launch(dir, QStringLiteral("radionet:reminder"), output), output.constData());
        QVERIFY2(output.contains("PROBE reminderScheduled=true"), output.constData());
        QVERIFY2(output.contains("PROBE reminderDue=true"), output.constData());
        decolog::core::LogDatabase db;
        QVERIFY(db.open(dir.filePath(QStringLiteral("test.sqlite"))));
        decolog::core::RadioNet net(&db);
        net.load();
        QVERIFY(net.reminder().value("scheduled").toBool());
        QVERIFY(net.reminder().value("due").toBool());
        QCOMPARE(db.qsoCount(), 0);
    }

    void radioNetNavigatesCompleteHistory()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        {
            decolog::core::LogDatabase db;
            QVERIFY(db.open(dir.filePath(QStringLiteral("test.sqlite"))));
            decolog::core::RadioNet net(&db);
            QVERIFY(net.start("History"));
            QVERIFY(net.checkIn("K1AAA", "Alice", ""));
            const qint64 id = net.members().first().toMap().value("id").toLongLong();
            for (int i = 0; i < 200; ++i)
                QVERIFY(net.setStatus(id, i % 2 ? "present" : "waiting"));
        }
        QByteArray output;
        QVERIFY2(launch(dir, QStringLiteral("radionet:history"), output), output.constData());
        QVERIFY2(output.contains("PROBE historyFirst count=200 older=true"), output.constData());
        QVERIFY2(output.contains("PROBE historyOlder count=2 newer=true older=false"), output.constData());
        QVERIFY2(output.contains("PROBE historyReturn count=200 newer=false"), output.constData());
        decolog::core::LogDatabase db;
        QVERIFY(db.open(dir.filePath(QStringLiteral("test.sqlite"))));
        QCOMPARE(db.qsoCount(), 0);
    }

    void radioNetExplicitSaveAndRepeatQso()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QByteArray output;
        QVERIFY2(launch(dir, QStringLiteral("radionet:save"), output), output.constData());
        QVERIFY2(output.contains("PROBE radioNetInvalid kept=true"), output.constData());
        QVERIFY2(output.contains("PROBE radioNetMismatch kept=true"), output.constData());
        QVERIFY2(output.contains("PROBE radioNetSaved closed=true"), output.constData());
        QVERIFY2(output.contains("PROBE radioNetRepeat closed=true"), output.constData());
        QVERIFY2(output.contains("PROBE radioNetReported count=2"), output.constData());
        QVERIFY2(output.contains("PROBE radioNetClosed kept=true"), output.constData());
        decolog::core::LogDatabase db;
        QVERIFY(db.open(dir.filePath(QStringLiteral("test.sqlite"))));
        QCOMPARE(db.qsoCount(), 2);
        QSqlQuery q(db.connection());
        QSqlQuery session(db.connection());
        QVERIFY(session.exec("SELECT uuid FROM radio_net_session"));
        QVERIFY(session.next());
        const QString sessionUuid = session.value(0).toString();
        QVERIFY(!sessionUuid.isEmpty());
        QVERIFY(q.exec("SELECT call,name,band,mode,id FROM qso WHERE deleted=0 ORDER BY id"));
        for (int i = 0; i < 2; ++i) {
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toString(), QStringLiteral("K1AAA"));
            QCOMPARE(q.value(1).toString(), QStringLiteral("Alice"));
            QCOMPARE(q.value(2).toString(), QStringLiteral("20m"));
            QCOMPARE(q.value(3).toString(), QStringLiteral("CW"));
            const auto record = db.record(q.value(4).toLongLong());
            QVERIFY(record.has_value());
            QCOMPARE(record->value("APP_DECOLOG_RADIO_NET_SESSION"), sessionUuid);
            QCOMPARE(record->value("APP_DECOLOG_RADIO_NET_CALL"), QStringLiteral("K1AAA"));
        }
        QVERIFY(!q.next());
        const auto exported = db.exportAdif();
        const auto originalRecords = decolog::core::adif::parse(exported).records;
        QCOMPARE(originalRecords.size(), 2);
        for (const auto &record : originalRecords) {
            QCOMPARE(record.value("APP_DECOLOG_RADIO_NET_SESSION"), sessionUuid);
            QCOMPARE(record.value("APP_DECOLOG_RADIO_NET_CALL"), QStringLiteral("K1AAA"));
        }
        decolog::core::LogDatabase imported;
        QVERIFY(imported.open(":memory:"));
        QCOMPARE(imported.importAdif(exported).inserted, 1); // identical contacts are deduplicated on import
        const auto records = decolog::core::adif::parse(imported.exportAdif()).records;
        QCOMPARE(records.size(), 1);
        for (const auto &record : records) {
            QCOMPARE(record.value("APP_DECOLOG_RADIO_NET_SESSION"), sessionUuid);
            QCOMPARE(record.value("APP_DECOLOG_RADIO_NET_CALL"), QStringLiteral("K1AAA"));
        }
    }

    void radioNetNavigatesReportedQsoHistory()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        {
            decolog::core::LogDatabase db;
            QVERIFY(db.open(dir.filePath("test.sqlite")));
            decolog::core::RadioNet net(&db);
            QVERIFY(net.start("QSO history"));
            QSqlQuery q(db.connection());
            QVERIFY(q.exec("SELECT uuid FROM radio_net_session"));
            QVERIFY(q.next());
            const QString uuid = q.value(0).toString();
            for (int i = 0; i < 202; ++i) {
                decolog::core::AdifRecord r{{"CALL", "K1AAA"}, {"QSO_DATE", "20260101"}, {"TIME_ON", "120000"},
                                             {"BAND", "20m"}, {"MODE", "CW"}, {"APP_DECOLOG_RADIO_NET_SESSION", uuid}};
                QCOMPARE(db.insertQso(r, "manual", {}, true, 0, false).status, decolog::core::InsertResult::Status::Inserted);
            }
        }
        QByteArray output;
        QVERIFY2(launch(dir, "radionet:qsohistory", output), output.constData());
        QVERIFY2(output.contains("PROBE qsoHistoryFirst count=200 older=true"), output.constData());
        QVERIFY2(output.contains("PROBE qsoHistoryOlder count=2 newer=true older=false"), output.constData());
        QVERIFY2(output.contains("PROBE qsoHistoryReturn count=200 newer=false"), output.constData());
    }

    void radioNetPreparesQsoWithoutSavingOrOverwritingDraft()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QByteArray output;
        QVERIFY2(launch(dir, QStringLiteral("radionet:qso"), output), output.constData());
        QVERIFY2(output.contains("PROBE radioNetQso visible=true call=K1AAA"), output.constData());
        QVERIFY2(output.contains("PROBE radioNetDraft preserved=true notice=true"), output.constData());
        QVERIFY2(output.contains("PROBE radioNetSummary participants=2 present=2 checkIns=2"), output.constData());
        decolog::core::LogDatabase db;
        QVERIFY(db.open(dir.filePath(QStringLiteral("test.sqlite"))));
        QCOMPARE(db.qsoCount(), 0);
        QSqlQuery q(db.connection());
        QVERIFY(q.exec("SELECT COUNT(*) FROM radio_net_member"));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toInt(), 2);
    }

    void radioNetRosterUiAndRestartDoNotCreateQsos()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QByteArray output;
        QVERIFY2(launch(dir, QStringLiteral("radionet:seed"), output), output.constData());
        QVERIFY2(output.contains("PROBE radioNet visible=true members=1 first=K1AAA"), output.constData());
        {
            decolog::core::LogDatabase db;
            QVERIFY(db.open(dir.filePath(QStringLiteral("test.sqlite"))));
            QCOMPARE(db.qsoCount(), 0);
            QSqlQuery q(db.connection());
            QVERIFY(q.exec("SELECT call,name,status FROM radio_net_member"));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toString(), QStringLiteral("K1AAA"));
            QCOMPARE(q.value(1).toString(), QStringLiteral("Alice"));
            QCOMPARE(q.value(2).toString(), QStringLiteral("present"));
        }
        QVERIFY2(launch(dir, QStringLiteral("radionet:resume"), output), output.constData());
        QVERIFY2(output.contains("PROBE radioNet visible=true members=1 first=K1AAA"), output.constData());
    }

    void importUndoShowsProtectedLotwObservation()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        { decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite")));
          const auto imported=db.importAdif("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR><CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>");
          QCOMPARE(imported.inserted,2); QString error; QVERIFY(db.recordLotwGridObservation(imported.insertedIds.last(),"FN42","",&error)); }
        QByteArray output; QVERIFY2(launch(dir,"undoimport",output,5000),output.constData());
        QVERIFY2(output.contains("\"eligible\":1") && output.contains("\"changed\":1") && output.contains("PROBE importUndoView visible=true") &&
                 (output.contains("LoTW grid observation added or linked after import") || output.contains("Osservazione locator LoTW aggiunta o collegata dopo l'importazione")),output.constData());
        decolog::core::LogDatabase db; QVERIFY(db.open(dir.filePath("test.sqlite"))); QVERIFY(db.meta(1)->deleted); QVERIFY(!db.meta(2)->deleted);
    }

    void importUndoRejectsFileReplacedAfterPreview()
    {
#ifndef Q_OS_UNIX
        QSKIP("Open-file replacement fixture requires Unix rename semantics");
#else
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("test.sqlite"), clone=dir.filePath("clone.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); QCOMPARE(db.importAdif("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>").inserted,1);
          QSqlQuery q(db.connection()); q.prepare("VACUUM INTO ?"); q.addBindValue(clone); QVERIFY2(q.exec(),qPrintable(q.lastError().text())); }
        QProcessEnvironment env=QProcessEnvironment::systemEnvironment(); env.insert("QT_QPA_PLATFORM","offscreen"); env.insert("QT_QUICK_BACKEND","software"); env.insert("DECODXLOG_DATA_ROOT",dir.filePath("data")); env.insert("DECODXLOG_GRAB_MS","7000");
        QProcess app; app.setProcessEnvironment(env); app.setProcessChannelMode(QProcess::MergedChannels);
        app.start(QStringLiteral(DECOLOG_APP),{"--software-renderer","--settings",dir.filePath("settings"),"--db",path,"--port","0","--show","undoimport:hold","--grab",dir.filePath("screen.png")});
        QVERIFY(app.waitForStarted(10000)); QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("PROBE importUndo hold\n") && timer.elapsed()<15000 && app.state()!=QProcess::NotRunning) { app.waitForReadyRead(100); output+=app.readAll(); }
        QVERIFY2(output.contains("PROBE importUndo hold\n"),output.constData());
        QVERIFY(QFile::rename(path,path+".old"));
        // The running connection still owns these WAL files. Keep them with
        // the original database instead of attaching them to its replacement.
        for (const QString& suffix : {QStringLiteral("-wal"), QStringLiteral("-shm")}) {
            if (QFile::exists(path+suffix)) QVERIFY(QFile::rename(path+suffix,path+".old"+suffix));
        }
        QVERIFY(QFile::rename(clone,path));
        QVERIFY(app.waitForFinished(20000)); output+=app.readAll(); QCOMPARE(app.exitStatus(),QProcess::NormalExit); QCOMPARE(app.exitCode(),0);
        QVERIFY2(output.contains("PROBE importUndo hold accepted=false"),output.constData());
        LogDatabase copy; QVERIFY2(copy.open(path),qPrintable(copy.lastError())); QCOMPARE(copy.qsoCount(),1); QVERIFY(!copy.meta(1)->deleted);
#endif
    }
    void importUndoDialogAcceptAndRejectAcrossRestart()
    {
        for (const bool accept : {false, true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid());
            qint64 importedId = 0, changedId = 0, independentId = 0;
            {
                decolog::core::LogDatabase db;
                QVERIFY(db.open(dir.filePath(QStringLiteral("test.sqlite"))));
                const auto imported = db.importAdif(
                    "<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>"
                    "<CALL:5>K1CCC<QSO_DATE:8>20260101<TIME_ON:4>0930<BAND:3>20m<MODE:2>CW<EOR>");
                QCOMPARE(imported.inserted, 2);
                importedId = imported.insertedIds.first();
                changedId = imported.insertedIds.last();
                auto changed = db.record(changedId);
                QVERIFY(changed.has_value());
                changed->set(QStringLiteral("COMMENT"), QStringLiteral("review me"));
                QCOMPARE(db.updateQso(changedId, *changed).status, decolog::core::InsertResult::Status::Inserted);
                independentId = db.insertQso({{"CALL", "K1BBB"}, {"QSO_DATE", "20260101"},
                    {"TIME_ON", "1000"}, {"BAND", "20m"}, {"MODE", "CW"}}, "radio").id;
                QVERIFY(independentId > 0);
            }
            QByteArray output;
            QVERIFY2(launch(dir, accept ? QStringLiteral("undoimport") : QStringLiteral("undoimport:cancel"), output), output.constData());
            QVERIFY2(output.contains("PROBE importUndoPreview"), output.constData());
            QVERIFY2(output.contains("\"eligible\":1"), output.constData());
            QVERIFY2(output.contains("\"changed\":1"), output.constData());
            if (accept) {
                QVERIFY2(output.contains("PROBE importUndo "), output.constData());
                QVERIFY2(output.contains("\"changed\":1"), output.constData());
                QVERIFY2(output.contains("\"qsoId\":" + QByteArray::number(changedId)), output.constData());
                QVERIFY2(output.contains("PROBE importUndoView visible=true row=QSO "), output.constData());
                QVERIFY2(output.contains("K1CCC"), output.constData());
            } else {
                QVERIFY(!output.contains("PROBE importUndo "));
            }
            decolog::core::LogDatabase reopened;
            QVERIFY(reopened.open(dir.filePath(QStringLiteral("test.sqlite"))));
            QCOMPARE(reopened.meta(importedId)->deleted, accept);
            QVERIFY(!reopened.meta(changedId)->deleted);
            QVERIFY(!reopened.meta(independentId)->deleted);
        }
    }

    void migratesLegacyLayoutAndPersistsActualHeaderDrag()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        seed(dir, QStringLiteral("call,band"), false);
        QByteArray output;
        QVERIFY2(launch(dir, QStringLiteral("headermove:main:2:0"), output), output.constData());
        QVERIFY2(output.contains("PROBE headermove main 2->0"), output.constData());
        QSettings first(iniPath(dir), QSettings::IniFormat);
        QVERIFY(first.value(QStringLiteral("layout/journeyColumnMigrated")).toBool());
        QCOMPARE(first.value(QStringLiteral("layout/columnLayout")).toString(), QStringLiteral("journey,call,band"));

        QVERIFY2(launch(dir, QStringLiteral("headermove:main:0:2"), output), output.constData());
        QVERIFY2(output.contains("PROBE headermove main 0->2"), output.constData());
        first.sync();
        QCOMPARE(first.value(QStringLiteral("layout/columnLayout")).toString(), QStringLiteral("call,band,journey"));
    }

    void intentionallyHiddenColumnStaysHiddenAfterRestart()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        seed(dir, QStringLiteral("call,band"), true);
        QByteArray output;
        QVERIFY2(launch(dir, QStringLiteral("headermove:main:0:1"), output), output.constData());
        QVERIFY2(output.contains("PROBE headermove main 0->1"), output.constData());
        QSettings after(iniPath(dir), QSettings::IniFormat);
        QCOMPARE(after.value(QStringLiteral("layout/columnLayout")).toString(), QStringLiteral("band,call"));
    }

    void mapButtonUsesCorrectQsoAfterColumnMove()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        seed(dir, QStringLiteral("call,band"), false);
        qint64 older = 0, newer = 0;
        {
            decolog::core::LogDatabase db;
            QVERIFY(db.open(dir.filePath(QStringLiteral("test.sqlite"))));
            older = db.insertQso({{"CALL", "K1AAA"}, {"QSO_DATE", "20261118"}, {"TIME_ON", "1200"},
                                   {"BAND", "20m"}, {"MODE", "FT8"}}, "test").id;
            newer = db.insertQso({{"CALL", "K1BBB"}, {"QSO_DATE", "20261118"}, {"TIME_ON", "1201"},
                                   {"BAND", "20m"}, {"MODE", "FT8"}}, "test").id;
            QVERIFY(older > 0); QVERIFY(newer > 0);
        }
        QByteArray output;
        QVERIFY2(launch(dir, QStringLiteral("headermove:main:2:0"), output), output.constData());
        QSettings after(iniPath(dir), QSettings::IniFormat);
        QCOMPARE(after.value(QStringLiteral("layout/columnLayout")).toString(), QStringLiteral("journey,call,band"));
        QVERIFY2(launch(dir, QStringLiteral("journeyclick:0"), output), output.constData());
        const QByteArray first = "PROBE journeyclick expected=" + QByteArray::number(newer)
                                 + " opened=" + QByteArray::number(newer);
        QVERIFY2(output.contains(first), output.constData());
        QVERIFY2(launch(dir, QStringLiteral("journeyclick:1"), output), output.constData());
        const QByteArray second = "PROBE journeyclick expected=" + QByteArray::number(older)
                                  + " opened=" + QByteArray::number(older);
        QVERIFY2(output.contains(second), output.constData());
    }
};

QTEST_GUILESS_MAIN(TestJourneyColumn)
#include "tst_journeycolumn.moc"
