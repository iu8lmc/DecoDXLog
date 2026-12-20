#include <QCoreApplication>
#include <QDir>
#include <QTest>
#include <QTranslator>

class TestTranslationCatalogs : public QObject {
    Q_OBJECT
private slots:
    void loadsRuntimeMessages_data()
    {
        QTest::addColumn<QString>("language");
        for (const char* language : {"ca", "da", "de", "en", "es", "fr", "hu", "it",
                                     "ja", "lv", "nl", "ro", "ru", "zh", "zh_TW"})
            QTest::newRow(language) << QString::fromLatin1(language);
    }

    void loadsRuntimeMessages()
    {
        QFETCH(QString, language);
        QTranslator translator;
        const auto path = QDir(QStringLiteral(DECODXLOG_TRANSLATION_DIR))
                              .filePath(QStringLiteral("decodxlog_%1.qm").arg(language));
        QVERIFY2(translator.load(path), qPrintable(path));
        QVERIFY(QCoreApplication::installTranslator(&translator));
        const auto helper = QCoreApplication::translate(
            "ActivationController", "Cannot open a consistent preview of the log.");
        const auto callback = QCoreApplication::translate(
            "decolog::app::CloudController", "Cloud: service passwords were not fully saved; sync again");
        QVERIFY(!helper.isEmpty());
        QVERIFY(!callback.isEmpty());
        if (language != QLatin1String("en")) {
            QVERIFY(helper != QLatin1String("Cannot open a consistent preview of the log."));
            QVERIFY(callback != QLatin1String("Cloud: service passwords were not fully saved; sync again"));
        }
        const auto parameter = QCoreApplication::translate(
            "decolog::core::CredentialTransferJob", "A station profile changed; %1 credentials were imported.");
        QVERIFY(parameter.contains(QLatin1String("%1")));
        for (const int count : {0, 1, 2, 5, 20}) {
            const auto plural = QCoreApplication::translate(
                "AwardsDialog", "%n QSO(s) with the current award filters · click a row to open", nullptr, count);
            QVERIFY(!plural.isEmpty());
            QVERIFY(!plural.contains(QLatin1String("%n")));
        }
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_GUILESS_MAIN(TestTranslationCatalogs)
#include "tst_translationcatalogs.moc"
