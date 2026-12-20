#include "app/VoiceKeyerController.h"
#include "core/LogDatabase.h"
#include "core/SettingsTransfer.h"
#include <QDir>
#include <QEventLoop>
#include <QProcess>
#include <QElapsedTimer>
#include <QSettings>
#include <QTemporaryDir>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTest>

class TestVoiceKeyerTransfer : public QObject {
    Q_OBJECT
private slots:
    void interruptedImportChild()
    {
        const auto root=qEnvironmentVariable("DECODXLOG_VOICE_TEST_CHILD");
        if (root.isEmpty()) QSKIP("child fixture only");
        QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,root);
        QCoreApplication::setOrganizationName("DecoDXLogVoiceKillTest"); QCoreApplication::setApplicationName("isolated");
        QSettings settings; settings.clear();
        const auto log=QDir(root).filePath("log.sqlite"),source=QDir(root).filePath("source"),target=QDir(root).filePath("target");
        decolog::core::LogDatabase db; QVERIFY(db.open(log)); QVERIFY(QDir().mkpath(source+"/dvk"));
        QFile audio(source+"/dvk/F1.wav"); QVERIFY(audio.open(QIODevice::WriteOnly)); QCOMPARE(audio.write(QByteArray(64,'x')),qint64(64)); audio.close();
        auto json=decolog::core::settingstransfer::exportSettings(settings); QString error;
        QVERIFY2(decolog::core::settingstransfer::attachResources(&json,source,&error),qPrintable(error));
        QVERIFY2(decolog::core::settingstransfer::stageImport(settings,json,log,false,&error),qPrintable(error));
        QVERIFY(QDir().mkpath(target+"/dvk/F1.wav"));
        QVERIFY(!decolog::core::settingstransfer::applyStagedImport(settings,db,log,&error,target));
        QVERIFY(settings.value("dvk/transferReview").toBool());
        qWarning("VOICE_FIXTURE_READY");
        QEventLoop wait; wait.exec();
    }
    void forcedTerminationKeepsReviewAB()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QProcess child; auto env=QProcessEnvironment::systemEnvironment();
        env.insert("DECODXLOG_VOICE_TEST_CHILD",dir.path()); env.insert("DECODXLOG_TEST_SILENT","1"); env.insert("QT_QPA_PLATFORM","offscreen");
        child.setProcessEnvironment(env); child.setProcessChannelMode(QProcess::MergedChannels);
        child.start(QCoreApplication::applicationFilePath(),{"interruptedImportChild"}); QVERIFY(child.waitForStarted(10000));
        QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("VOICE_FIXTURE_READY") && child.state()!=QProcess::NotRunning && timer.elapsed()<10000) {
            child.waitForReadyRead(500); output+=child.readAll();
        }
        QVERIFY2(output.contains("VOICE_FIXTURE_READY"),output.constData());
        child.kill(); QVERIFY(child.waitForFinished(10000));
#ifdef Q_OS_UNIX
        QCOMPARE(child.exitStatus(),QProcess::CrashExit);
#endif
        QCOMPARE(child.state(),QProcess::NotRunning);
        QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("DecoDXLogVoiceKillTest"); QCoreApplication::setApplicationName("isolated");
        QSettings settings; settings.sync(); QVERIFY(settings.value("dvk/transferReview").toBool());
        QVERIFY(settings.contains("settingsTransfer/pending"));
        QStringList messages; decolog::app::VoiceKeyerController::Context context;
        context.activity=[&](const QString&,const QString& text,const QString&) { messages.append(text); };
        decolog::app::VoiceKeyerController controller(context);
        QVERIFY(controller.transferReviewRequired()); controller.play(0); QVERIFY(!messages.isEmpty());
        QString error; QVERIFY2(decolog::core::settingstransfer::cancelStagedImport(settings,&error),qPrintable(error));
        QVERIFY(controller.transferReviewRequired()); QVERIFY(controller.confirmTransferReview().isEmpty());
        QVERIFY(!controller.transferReviewRequired());
    }
    void interruptedImportRequiresReviewAB()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
        QCoreApplication::setOrganizationName("DecoDXLogVoiceTransferTest");
        QCoreApplication::setApplicationName("isolated");
        QSettings settings; settings.clear(); settings.setValue("dvk/transferReview",true); settings.setValue("dvk/transferReviewCanceled",true);
        settings.setValue("settingsTransfer/pending","synthetic"); settings.sync();
        QStringList messages; QList<bool> ptt;
        decolog::app::VoiceKeyerController::Context context;
        context.activity=[&](const QString&,const QString& text,const QString&) { messages.append(text); };
        context.ptt=[&](bool on) { ptt.append(on); };
        decolog::app::VoiceKeyerController controller(context);
        QVERIFY(controller.transferReviewRequired()); controller.play(0);
        QVERIFY(!messages.isEmpty()); QVERIFY(!ptt.contains(true)); QCOMPARE(controller.playing(),-1);
        QVERIFY(!controller.confirmTransferReview().isEmpty()); QVERIFY(controller.transferReviewRequired());
        settings.remove("settingsTransfer/pending"); settings.sync();
#ifdef Q_OS_UNIX
        const QString settingsPath=settings.fileName(), settingsDir=QFileInfo(settingsPath).absolutePath();
        const auto restore=qScopeGuard([&] { QFile::setPermissions(settingsDir,QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner); QFile::setPermissions(settingsPath,QFileDevice::ReadOwner|QFileDevice::WriteOwner); });
        QVERIFY(QFile::setPermissions(settingsPath,QFileDevice::ReadOwner));
        QVERIFY(QFile::setPermissions(settingsDir,QFileDevice::ReadOwner|QFileDevice::ExeOwner));
        QVERIFY(!controller.confirmTransferReview().isEmpty()); QVERIFY(controller.transferReviewRequired());
        QVERIFY(QSettings().value("dvk/transferReviewCanceled").toBool());
        messages.clear(); controller.play(0); QVERIFY(!messages.isEmpty()); QVERIFY(!ptt.contains(true));
        QVERIFY(QFile::setPermissions(settingsDir,QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner));
        QVERIFY(QFile::setPermissions(settingsPath,QFileDevice::ReadOwner|QFileDevice::WriteOwner));
#endif
        QVERIFY(controller.confirmTransferReview().isEmpty()); QVERIFY(!controller.transferReviewRequired());
        messages.clear(); controller.play(0); QVERIFY(messages.isEmpty()); QVERIFY(!ptt.contains(true));
        QSettings check; QVERIFY(!check.value("dvk/transferReview",false).toBool());
        QVERIFY(!check.value("dvk/transferReviewCanceled",false).toBool());
    }
};
QTEST_MAIN(TestVoiceKeyerTransfer)
#include "tst_voicekeyertransfer.moc"
