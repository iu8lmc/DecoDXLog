// Attivazioni e contest: campi dell'attivatore sul QSO, numero progressivo,
// nome del file per POTA, e il giro completo di una sessione sul log.
#include "app/ActivationController.h"
#include "core/Activation.h"
#include "core/LogDatabase.h"
#include "core/SotaCatalogue.h"
#include "core/PotaCatalogue.h"
#include "core/Countries.h"

#include <QSqlQuery>
#include <QSqlError>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QElapsedTimer>
#include <QTimer>

#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>
#include <atomic>
#include <thread>
#include <chrono>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

using namespace decolog::core;
using decolog::app::ActivationController;

class TestActivation : public QObject {
    Q_OBJECT

private slots:
    void asynchronousWpxReviewRejectsStaleLog()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx)); act.load();
        QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WPX-CW"}}).isEmpty());
        AdifRecord row{{"CALL","K1AAA"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
            {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","CW"}};
        act.applyTo(row); row.set("STX_STRING","1"); const auto inserted=db.insertQso(row,"fixture",{},true,0,false); QVERIFY(inserted.id>0); act.qsoLogged();
        QSignalSpy finished(&act,&ActivationController::wpxSerialReviewFinished); QVERIFY(act.requestWpxSerialReview()); QVERIFY(act.wpxSerialReviewBusy());
        auto changed=*db.record(inserted.id); changed.set("COMMENT","changed during review"); QCOMPARE(db.updateQso(inserted.id,changed).status,InsertResult::Status::Inserted);
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(!act.wpxSerialReviewBusy()); QVERIFY(!finished.takeFirst().at(0).toMap().value("error").toString().isEmpty());
        QVERIFY(act.requestWpxSerialReview()); QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000);
        const auto result=finished.takeFirst().at(0).toMap(); QVERIFY2(result.value("error").toString().isEmpty(),qPrintable(result.value("error").toString()));
        QCOMPARE(result.value("qsoCount").toInt(),1); QVERIFY(result.value("issues").toList().isEmpty());
        LogDatabase external; QVERIFY(external.openExistingReadWrite(dir.filePath("log.sqlite")));
        QVERIFY(act.requestWpxSerialReview()); changed=*external.record(inserted.id); changed.set("COMMENT","external change");
        QCOMPARE(external.updateQso(inserted.id,changed).status,InsertResult::Status::Inserted);
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(!finished.takeFirst().at(0).toMap().value("error").toString().isEmpty());
        QVERIFY(act.requestWpxSerialReview()); QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000);
        QVERIFY(finished.takeFirst().at(0).toMap().value("error").toString().isEmpty());
    }
    void benchmarkWpxSerialReviewOptIn()
    {
        if (!qEnvironmentVariableIsSet("DECODXLOG_BENCH_WPX_SERIAL_REVIEW")) QSKIP("opt-in synthetic benchmark");
        for (const int total : {1000,20000}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("bench.sqlite")));
            ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx)); act.load();
            QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WPX-CW"}}).isEmpty());
            const QString session=act.state().value("sessionUuid").toString(); QVERIFY(!session.isEmpty());
            QSqlQuery seed(db.connection()); QVERIFY(seed.prepare("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i+1 FROM n WHERE i<?) "
                "INSERT INTO qso(uuid,call,qso_datetime_on,band,mode,created_at,updated_at,adif_extra) "
                "SELECT printf('bench-%d',i),printf('K1%05dXX',i),'2027-01-01T12:00:00Z',CASE WHEN i%2=0 THEN '20m' ELSE '40m' END,'CW',"
                "'2027-01-01T12:00:00Z','2027-01-01T12:00:00Z',json_object('APP_DECOLOG_ACTIVATION_UUID',?,'STX_STRING',CAST((i+1)/2 AS TEXT)) FROM n"));
            seed.addBindValue(total); seed.addBindValue(session); QVERIFY2(seed.exec(),qPrintable(seed.lastError().text()));
            QElapsedTimer timer; timer.start(); const auto review=act.wpxSerialReview(); const auto elapsed=timer.elapsed();
            QVERIFY2(review.value("error").toString().isEmpty(),qPrintable(review.value("error").toString()));
            QCOMPARE(review.value("qsoCount").toInt(),total); QVERIFY(review.value("issues").toList().isEmpty());
            qInfo("WPX_SERIAL_REVIEW_BENCH qso=%d ms=%lld",total,static_cast<long long>(elapsed));
            int ticks=0; qint64 last=0,maxGap=0; QTimer pulse;
            QObject::connect(&pulse,&QTimer::timeout,&act,[&] { const qint64 now=timer.elapsed(); maxGap=qMax(maxGap,now-last); last=now; ++ticks; });
            QSignalSpy finished(&act,&ActivationController::wpxSerialReviewFinished); timer.restart(); pulse.start(10);
            QVERIFY(act.requestWpxSerialReview()); const qint64 startMs=timer.elapsed();
            QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,30000); pulse.stop();
            const auto asynchronous=finished.takeFirst().at(0).toMap(); QVERIFY2(asynchronous.value("error").toString().isEmpty(),qPrintable(asynchronous.value("error").toString()));
            QCOMPARE(asynchronous.value("qsoCount").toInt(),total); QCOMPARE(asynchronous.value("issues").toList(),review.value("issues").toList());
            qInfo("WPX_SERIAL_REVIEW_ASYNC qso=%d start_ms=%lld elapsed_ms=%lld ticks=%d max_gap_ms=%lld",total,static_cast<long long>(startMs),static_cast<long long>(timer.elapsed()),ticks,static_cast<long long>(maxGap));
        }
    }
    void wpxSerialReviewUsesCurrentSessionWithoutChangingQsos()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WPX-CW"}}).isEmpty());
        QVERIFY(!act.wpxSerialReview().value("error").toString().isEmpty());
        QList<qint64> ids;
        for (const QString& band : {QStringLiteral("20m"),QStringLiteral("40m")}) {
            AdifRecord r{{"CALL",band=="20m" ? "K1AAA" : "K1BBB"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND",band},{"MODE","CW"}};
            act.applyTo(r); r.set("STX_STRING","1"); const auto result=db.insertQso(r,"fixture",{},true,0,false); QVERIFY(result.id>0); ids.append(result.id);
        }
        act.qsoLogged(); auto review=act.wpxSerialReview(); QVERIFY(review.value("error").toString().isEmpty()); QVERIFY(review.value("issues").toList().isEmpty());
        auto second=*db.record(ids.last()); second.set("BAND","20m"); QCOMPARE(db.updateQso(ids.last(),second).status,InsertResult::Status::Inserted); act.qsoLogged();
        review=act.wpxSerialReview(); QVERIFY(review.value("error").toString().isEmpty()); const auto issues=review.value("issues").toList(); QCOMPARE(issues.size(),1);
        QCOMPARE(issues.first().toMap().value("band").toString(),QString("20m")); QCOMPARE(issues.first().toMap().value("serial").toInt(),1);
        QCOMPARE(db.record(ids.last())->value("STX_STRING"),QString("1")); QCOMPARE(db.qsoCount(),qint64(2));
    }
    void cabrilloValidationPreservesDestinationAndAllowsRetry()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty());
        AdifRecord q{{"CALL","K1AAA"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                     {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","CW"}};
        act.applyTo(q); const auto id=db.insertQso(q,"fixture",{},true); QVERIFY(id.id>0); act.qsoLogged();
        auto broken=*db.record(id.id); broken.set("FREQ","7.080");
        QCOMPARE(db.updateQso(id.id,broken).status,InsertResult::Status::Inserted); act.qsoLogged();
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("contest.cbr");
        { QFile old(path); QVERIFY(old.open(QIODevice::WriteOnly)); QCOMPARE(old.write("previous file"),qint64(13)); }
        const auto error=act.exportCabrillo(QUrl::fromLocalFile(path),{{"callsign","IK2XYZ"}});
        QVERIFY2(error.contains("K1AAA"),qPrintable(error));
        { QFile old(path); QVERIFY(old.open(QIODevice::ReadOnly)); QCOMPARE(old.readAll(),QByteArray("previous file")); }
        broken.set("FREQ","14.080"); QCOMPARE(db.updateQso(id.id,broken).status,InsertResult::Status::Inserted); act.qsoLogged();
        const auto retried=act.exportCabrillo(QUrl::fromLocalFile(path),{{"callsign","IK2XYZ"}}); QVERIFY2(retried.isEmpty(),qPrintable(retried));
        QFile output(path); QVERIFY(output.open(QIODevice::ReadOnly)); QVERIFY(output.readAll().contains("K1AAA"));
    }
    void cqwwSingleBandScoreExcludesOtherBands()
    {
        auto run=[](const QString& band) {
            LogDatabase db; if (!db.open(":memory:")) return -1;
            ActivationController::Context ctx; ctx.db=&db; ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
            ActivationController act(std::move(ctx)); act.load(); if (!act.start({{"kind","contest"},{"contestId","CQ-WW-CW"},{"band",band}}).isEmpty()) return -2;
            for (const QString& b : {QStringLiteral("20m"),QStringLiteral("40m")}) {
                AdifRecord r{{"CALL",b=="20m" ? "W1AW" : "K1ABC"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                    {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND",b},{"MODE","CW"},
                    {"DXCC","291"},{"CONT","NA"},{"SRX_STRING","05"}};
                act.applyTo(r); if (db.insertQso(r,"fixture",{},true).id<=0) return -3;
            }
            act.qsoLogged(); return act.score().value("points").toInt();
        };
        QCOMPARE(run(""),6); QCOMPARE(run("ALL"),6); QCOMPARE(run("20m"),3);
    }
    void cqwpxSingleBandScoreAndExportRespectCategory()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ctx.locate=[](const QString&) { return ContestStation{291,QStringLiteral("NA"),5,8}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WPX-CW"},{"band","20m"}}).isEmpty());
        for (const QString& band : {QStringLiteral("20m"),QStringLiteral("40m")}) {
            AdifRecord r{{"CALL",band=="20m" ? "W1AW" : "K1ABC"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND",band},{"FREQ",band=="20m" ? "14.025" : "7.025"},
                {"MODE","CW"},{"RST_SENT","599"},{"RST_RCVD","599"},{"DXCC","291"},{"CONT","NA"},{"SRX_STRING","001"}};
            act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true).id>0);
        }
        act.qsoLogged(); QCOMPARE(act.score().value("points").toInt(),3);
        QVERIFY(act.spotValue("K1CCC","40m","CW").value("outsideCategory").toBool());
        const auto path=QUrl::fromLocalFile(dir.filePath("contest.log"));
        QVariantMap header{{"callsign","IK2XYZ"},{"contest","CQ-WPX-CW"},{"automaticScore",true},{"categoryBand","40M"}};
        QVERIFY(!act.exportCabrillo(path,header).isEmpty()); QVERIFY(!QFile::exists(path.toLocalFile()));
        header.insert("categoryBand","20M"); const QString error=act.exportCabrillo(path,header); QVERIFY2(error.isEmpty(),qPrintable(error));
        QFile output(path.toLocalFile()); QVERIFY(output.open(QIODevice::ReadOnly)); const auto data=output.readAll();
        QVERIFY(data.contains("W1AW")); QVERIFY(data.contains("K1ABC"));
    }
    void cqwpxDuplicatesOnlyScoreOncePerBand()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WPX-CW"}}).isEmpty());
        for (const QString& band : {QStringLiteral("20m"),QStringLiteral("20m"),QStringLiteral("40m")}) {
            AdifRecord r{{"CALL","W1AW"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND",band},{"MODE","CW"},
                {"DXCC","291"},{"CONT","NA"},{"SRX_STRING","001"}};
            act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0);
        }
        act.qsoLogged(); QCOMPARE(act.score().value("points").toInt(),9);
        QCOMPARE(db.qsoCount(),qint64(3));
    }
    void cqwpxDuplicateGeographyConflictRequiresReview()
    {
        for (const bool conflict : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite"))); ActivationController::Context ctx; ctx.db=&db;
            ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
            ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WPX-CW"}}).isEmpty());
            for (const int dxcc : {291,conflict ? 230 : 291}) {
                AdifRecord r{{"CALL","W1AW"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                    {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"FREQ","14.025"},{"MODE","CW"},{"RST_SENT","599"},{"RST_RCVD","599"},
                    {"DXCC",QString::number(dxcc)},{"CONT",dxcc==291 ? "NA" : "EU"},{"SRX_STRING","001"}};
                act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0);
            }
            act.qsoLogged(); QCOMPARE(act.score().value("duplicateReview").toInt(),conflict ? 1 : 0);
            if (conflict) { const auto page=act.duplicateReviewPage(0); QVERIFY(page.value("ok").toBool()); QCOMPARE(page.value("total").toInt(),1);
                const auto row=page.value("rows").toList().first().toMap();
                for (const QString prefix : {QStringLiteral("first"),QStringLiteral("other")})
                    QVERIFY(act.isGeographyReviewCurrent({{"id",row.value(prefix+"Id")},{"uuid",row.value(prefix+"Uuid")},{"revision",row.value(prefix+"Revision")}}));
                QSqlQuery update(db.connection()); update.prepare("UPDATE qso SET revision=revision+1 WHERE id=?"); update.addBindValue(row.value("otherId")); QVERIFY(update.exec());
                QVERIFY(!act.isGeographyReviewCurrent({{"id",row.value("otherId")},{"uuid",row.value("otherUuid")},{"revision",row.value("otherRevision")}}));
            }
            const auto path=QUrl::fromLocalFile(dir.filePath("contest.log"));
            const QVariantMap header{{"callsign","IK2XYZ"},{"contest","CQ-WPX-CW"},{"automaticScore",true},{"categoryBand","ALL"}};
            const QString error=act.exportCabrillo(path,header); QVERIFY2(error.isEmpty(),qPrintable(error));
            QFile exported(path.toLocalFile()); QVERIFY(exported.open(QIODevice::ReadOnly));
            QCOMPARE(exported.readAll().contains("CLAIMED-SCORE:"),!conflict);
        }
    }
    void cqwpxMissingOrInvalidSerialRequiresReview()
    {
        for (const QString serial : {QStringLiteral("001"),QStringLiteral("000"),QStringLiteral("BAD"),QString()}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
            ActivationController::Context ctx; ctx.db=&db; ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
            ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WPX-CW"}}).isEmpty());
            AdifRecord r{{"CALL","W1AW"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"FREQ","14.025"},{"MODE","CW"},{"RST_SENT","599"},{"RST_RCVD","599"},
                {"DXCC","291"},{"CONT","NA"},{"SRX_STRING",serial}};
            act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0); act.qsoLogged();
            const bool valid=serial=="001"; QCOMPARE(act.score().value("exchangeReview").toInt(),valid ? 0 : 1);
            const auto path=QUrl::fromLocalFile(dir.filePath("contest.log"));
            const QVariantMap header{{"callsign","IK2XYZ"},{"contest","CQ-WPX-CW"},{"automaticScore",true},{"categoryBand","ALL"}};
            const QString error=act.exportCabrillo(path,header);
            if (!valid) { QVERIFY(!error.isEmpty()); QVERIFY(!QFile::exists(path.toLocalFile())); }
            else { QVERIFY2(error.isEmpty(),qPrintable(error)); QFile exported(path.toLocalFile()); QVERIFY(exported.open(QIODevice::ReadOnly)); QVERIFY(exported.readAll().contains("CLAIMED-SCORE:")); }
        }
    }
    void cqwpxDuplicateInvalidSerialRequiresReview()
    {
        for (const bool invalid : {false,true}) {
            LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
            ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
            ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WPX-CW"}}).isEmpty());
            for (int i=0;i<2;++i) {
                AdifRecord r{{"CALL","W1AW"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                    {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","CW"},
                    {"DXCC","291"},{"CONT","NA"},{"SRX_STRING",invalid && i==1 ? "BAD" : "001"}};
                act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0);
            }
            act.qsoLogged(); QCOMPARE(act.score().value("exchangeReview").toInt(),invalid ? 1 : 0);
        }
    }
    void cqwpxRttySerialRequiresReview()
    {
        for (const QString serial : {QStringLiteral("001"),QStringLiteral("000"),QStringLiteral("BAD"),QString()}) {
            LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
            ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
            ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WPX-RTTY"}}).isEmpty());
            AdifRecord r{{"CALL","W1AW"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","RTTY"},
                {"DXCC","291"},{"CONT","NA"},{"SRX_STRING",serial}};
            act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0); act.qsoLogged();
            QCOMPARE(act.score().value("exchangeReview").toInt(),serial=="001" ? 0 : 1);
        }
    }
    void cqwwRttyDuplicateMissingLocationRequiresReview()
    {
        for (const bool missing : {false,true}) {
            LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
            ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
            ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-RTTY"}}).isEmpty());
            for (int i=0;i<2;++i) {
                AdifRecord r{{"CALL","W1AW"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                    {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","RTTY"},
                    {"DXCC","291"},{"CONT","NA"},{"SRX_STRING",missing && i==1 ? "05" : "05 MA"}};
                act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0);
            }
            act.qsoLogged(); QCOMPARE(act.score().value("points").toInt(),3);
            QCOMPARE(act.score().value("exchangeReview").toInt(),missing ? 1 : 0);
        }
    }
    void cqwwDuplicatesOnlyScoreOncePerBand()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty());
        for (const QString& band : {QStringLiteral("20m"),QStringLiteral("20m"),QStringLiteral("40m")}) {
            AdifRecord r{{"CALL","W1AW"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND",band},{"MODE","CW"},
                {"DXCC","291"},{"CONT","NA"},{"SRX_STRING","05"}};
            act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0);
        }
        act.qsoLogged(); QCOMPARE(act.score().value("points").toInt(),6); QCOMPARE(db.qsoCount(),qint64(3));
    }
    void cqwwDuplicateZoneConflictRequiresReview()
    {
        for (const bool conflict : {false,true}) {
            LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
            ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
            ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty());
            for (const QString zone : {QStringLiteral("05"), conflict ? QStringLiteral("04") : QStringLiteral("5")}) {
                AdifRecord r{{"CALL","W1AW"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                    {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","CW"},
                    {"DXCC","291"},{"CONT","NA"},{"SRX_STRING",zone}};
                act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0);
            }
            act.qsoLogged(); QCOMPARE(act.score().value("points").toInt(),3);
            QCOMPARE(act.score().value("duplicateReview").toInt(),conflict ? 1 : 0);
        }
    }
    void cqwwDuplicateUsesUtcOrderForReview()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty());
        QList<qint64> ids;
        for (const QString zone : {QStringLiteral("05"),QStringLiteral("04")}) {
            AdifRecord r{{"CALL","W1AW"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","CW"},
                {"DXCC","291"},{"CONT","NA"},{"SRX_STRING",zone}};
            act.applyTo(r); const auto id=db.insertQso(r,"fixture",{},true,0,false).id; QVERIFY(id>0); ids << id;
        }
        QSqlQuery q(db.connection());
        QVERIFY(q.exec(QStringLiteral("UPDATE qso SET qso_datetime_on='2024-03-31T01:15:00Z' WHERE id=%1").arg(ids[0])));
        QVERIFY(q.exec(QStringLiteral("UPDATE qso SET qso_datetime_on='2024-03-31T03:00:00+02:00' WHERE id=%1").arg(ids[1])));
        act.qsoLogged(); const auto page=act.duplicateReviewPage(0); QVERIFY(page.value("ok").toBool());
        QCOMPARE(page.value("total").toInt(),1); const auto row=page.value("rows").toList().first().toMap();
        QCOMPARE(row.value("firstId").toLongLong(),ids[1]); QCOMPARE(row.value("otherId").toLongLong(),ids[0]);
        QCOMPARE(act.score().value("points").toInt(),3);
    }
    void cqInvalidTimeRequiresEligibilityReview()
    {
        for (const QString contest : {QStringLiteral("CQ-WW-CW"),QStringLiteral("CQ-WPX-CW")}) {
            LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
            ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
            ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId",contest}}).isEmpty());
            AdifRecord r{{"CALL","W1AW"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","CW"},
                {"DXCC","291"},{"CONT","NA"},{"SRX_STRING","05"}};
            act.applyTo(r); const auto id=db.insertQso(r,"fixture",{},true,0,false).id; QVERIFY(id>0);
            act.qsoLogged(); QCOMPARE(act.score().value("points").toInt(),3);
            QSqlQuery q(db.connection()); QVERIFY(q.exec(QStringLiteral("UPDATE qso SET qso_datetime_on='invalid' WHERE id=%1").arg(id)));
            act.qsoLogged(); QCOMPARE(act.score().value("points").toInt(),0); QCOMPARE(act.score().value("eligibilityReview").toInt(),1);
            const auto page=act.eligibilityReviewPage(0); QVERIFY(page.value("ok").toBool()); QCOMPARE(page.value("total").toInt(),1);
            QVERIFY(page.value("rows").toList().first().toMap().value("invalidTime").toBool());
        }
    }
    void cqInvalidAdifTimeOverrideRequiresReview()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty());
        AdifRecord r{{"CALL","W1AW"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
            {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","CW"},
            {"DXCC","291"},{"CONT","NA"},{"SRX_STRING","05"}};
        act.applyTo(r); const auto id=db.insertQso(r,"fixture",{},true,0,false).id; QVERIFY(id>0);
        act.qsoLogged(); QCOMPARE(act.score().value("points").toInt(),3);
        QSqlQuery q(db.connection()); QVERIFY(q.exec(QStringLiteral("UPDATE qso SET adif_extra=json_set(adif_extra,'$.TIME_ON','bad') WHERE id=%1").arg(id)));
        act.qsoLogged(); QCOMPARE(act.score().value("points").toInt(),0); QCOMPARE(act.score().value("eligibilityReview").toInt(),1);
        QVERIFY(act.eligibilityReviewPage(0).value("rows").toList().first().toMap().value("invalidTime").toBool());
    }
    void cqRepeatedAdifTimeRequiresReview()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty());
        AdifRecord r{{"CALL","W1AW"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
            {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","CW"},
            {"DXCC","291"},{"CONT","NA"},{"SRX_STRING","05"}};
        act.applyTo(r); const auto id=db.insertQso(r,"fixture",{},true,0,false).id; QVERIFY(id>0);
        QSqlQuery q(db.connection()); QVERIFY(q.exec(QStringLiteral("UPDATE qso SET adif_extra=substr(adif_extra,1,length(adif_extra)-1)||',\"TIME_ON\":\"120000\",\"TIME_ON\":\"130000\"}' WHERE id=%1").arg(id)));
        act.qsoLogged(); QCOMPARE(act.score().value("points").toInt(),0); QCOMPARE(act.score().value("eligibilityReview").toInt(),1);
        QVERIFY(q.exec(QStringLiteral("UPDATE qso SET adif_extra=json_remove(adif_extra,'$.TIME_ON') WHERE id=%1").arg(id)));
        act.qsoLogged(); QCOMPARE(act.score().value("points").toInt(),3); QCOMPARE(act.score().value("eligibilityReview").toInt(),0);
    }
    void cqwwRttyDuplicateLocationConflictRequiresReview()
    {
        for (const bool conflict : {false,true}) {
            LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
            ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
            ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-RTTY"}}).isEmpty());
            for (const QString exchange : {QStringLiteral("05 MA"), conflict ? QStringLiteral("05 NY") : QStringLiteral("05 MA")}) {
                AdifRecord r{{"CALL","W1AW"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                    {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","RTTY"},
                    {"DXCC","291"},{"CONT","NA"},{"SRX_STRING",exchange}};
                act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0);
            }
            act.qsoLogged(); QCOMPARE(act.score().value("points").toInt(),3);
            QCOMPARE(act.score().value("duplicateReview").toInt(),conflict ? 1 : 0);
        }
    }
    void cqwwScoreExcludesWrongModeAndContestBand()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty());
        for (const auto& pair : {qMakePair(QStringLiteral("20m"),QStringLiteral("CW")),qMakePair(QStringLiteral("20m"),QStringLiteral("SSB")),qMakePair(QStringLiteral("30m"),QStringLiteral("CW"))}) {
            AdifRecord r{{"CALL",pair.first=="30m" ? "K1CCC" : pair.second=="SSB" ? "K1BBB" : "K1AAA"},
                {"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},{"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},
                {"BAND",pair.first},{"MODE",pair.second},{"DXCC","291"},{"CONT","NA"},{"SRX_STRING","05"}};
            act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true).id>0);
        }
        act.qsoLogged(); QCOMPARE(act.score().value("points").toInt(),3);
        QCOMPARE(act.score().value("eligibilityReview").toInt(),2);
        QCOMPARE(act.score().value("eligibilityReviewRows").toList().size(),2);
    }
    void cqwpxScoreExcludesWrongModeAndContestBand()
    {
        for (const QString contest : {QStringLiteral("CQ-WPX-CW"),QStringLiteral("CQ-WPX-SSB"),QStringLiteral("CQ-WPX-RTTY")}) {
            LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
            ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
            ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId",contest}}).isEmpty());
            const QString mode=contest.endsWith("CW") ? "CW" : contest.endsWith("SSB") ? "SSB" : "RTTY";
            const QString wrong=mode=="CW" ? "SSB" : "CW";
            for (const auto& pair : {qMakePair(QStringLiteral("20m"),mode),qMakePair(QStringLiteral("20m"),wrong),qMakePair(contest.endsWith("RTTY") ? QStringLiteral("160m") : QStringLiteral("30m"),mode)}) {
                AdifRecord r{{"CALL",pair.first=="20m" ? (pair.second==mode ? "K1AAA" : "K1BBB") : "K1CCC"},
                    {"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},{"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},
                    {"BAND",pair.first},{"MODE",pair.second},{"DXCC","291"},{"CONT","NA"},{"SRX_STRING","001"}};
                act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true).id>0);
            }
            act.qsoLogged(); QCOMPARE(act.score().value("points").toInt(),3);
            QCOMPARE(act.score().value("eligibilityReview").toInt(),2);
        }
    }
    void cqwwRttyScoreExcludesWrongModeAndContestBand()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-RTTY"}}).isEmpty());
        for (const auto& pair : {qMakePair(QStringLiteral("20m"),QStringLiteral("RTTY")),qMakePair(QStringLiteral("20m"),QStringLiteral("CW")),qMakePair(QStringLiteral("160m"),QStringLiteral("RTTY"))}) {
            AdifRecord r{{"CALL",pair.first=="160m" ? "K1CCC" : pair.second=="CW" ? "K1BBB" : "K1AAA"},
                {"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},{"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},
                {"BAND",pair.first},{"MODE",pair.second},{"DXCC","291"},{"CONT","NA"},{"SRX_STRING","05 MA"}};
            act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true).id>0);
        }
        act.qsoLogged(); QCOMPARE(act.score().value("points").toInt(),3); QCOMPARE(act.score().value("eligibilityReview").toInt(),2);
    }
    void cqwwRttyRecognisesReverseModeAliases()
    {
        for (const QString& mode : {QStringLiteral("RTTY"),QStringLiteral("RTTY-R"),QStringLiteral("RTTYR")}) {
            LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
            ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
            ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-RTTY"}}).isEmpty());
            AdifRecord r{{"CALL","K1AAA"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE",mode},
                {"DXCC","291"},{"CONT","NA"},{"SRX_STRING","05 MA"}};
            act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true).id>0); act.qsoLogged();
            QCOMPARE(act.score().value("points").toInt(),3); QCOMPARE(act.score().value("eligibilityReview").toInt(),0);
        }
    }
    void cqwwEligibilityReviewPagesRejectStaleSnapshot()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty());
        for (int i=0;i<101;++i) {
            AdifRecord r{{"CALL",QStringLiteral("K1X%1").arg(i)},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","SSB"}};
            act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0);
        }
        act.invalidateScore(); const auto first=act.eligibilityReviewPage(0); QVERIFY(first.value("ok").toBool());
        QCOMPARE(first.value("rows").toList().size(),100); QCOMPARE(first.value("total").toInt(),101); QVERIFY(first.value("hasMore").toBool());
        const auto second=act.eligibilityReviewPage(100,first.value("version").toString()); QVERIFY(second.value("ok").toBool());
        QCOMPARE(second.value("rows").toList().size(),1); QVERIFY(!second.value("hasMore").toBool());
        const auto row=first.value("rows").toList().first().toMap(); QVERIFY(act.isGeographyReviewCurrent(row));
        auto record=db.record(row.value("id").toLongLong()); QVERIFY(record); record->set("MODE","CW");
        QVERIFY(db.updateQso(row.value("id").toLongLong(),*record).status==InsertResult::Status::Inserted);
        QVERIFY(!act.isGeographyReviewCurrent(row)); QVERIFY(!act.eligibilityReviewPage(100,first.value("version").toString()).value("ok").toBool());
    }
    void cqwwAutomaticScoreOmittedForIneligibleQso()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty());
        AdifRecord r{{"CALL","W1AW"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
            {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"FREQ","14.025"},
            {"MODE","CW"},{"DXCC","291"},{"CONT","NA"},{"SRX_STRING","05"}};
        act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true).id>0); act.qsoLogged();
        const auto path=QUrl::fromLocalFile(dir.filePath("contest.log")); QVariantMap header{{"callsign","IK2XYZ"},{"contest","CQ-WW-CW"},{"automaticScore",true}};
        QString error=act.exportCabrillo(path,header); QVERIFY2(error.isEmpty(),qPrintable(error));
        QFile valid(path.toLocalFile()); QVERIFY(valid.open(QIODevice::ReadOnly)); QVERIFY(valid.readAll().contains("CLAIMED-SCORE:")); valid.close();
        r.set("CALL","K1BBB"); r.set("MODE","SSB"); QVERIFY(db.insertQso(r,"fixture",{},true).id>0); act.qsoLogged();
        QCOMPARE(act.score().value("eligibilityReview").toInt(),1);
        error=act.exportCabrillo(path,header); QVERIFY2(error.isEmpty(),qPrintable(error));
        QFile reviewed(path.toLocalFile()); QVERIFY(reviewed.open(QIODevice::ReadOnly)); const auto output=reviewed.readAll();
        QVERIFY(!output.contains("CLAIMED-SCORE:")); QVERIFY(output.contains("W1AW")); QVERIFY(output.contains("K1BBB"));
    }
    void cqwwSingleBandSpotValueRespectsCategory()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ctx.locate=[](const QString&) { return ContestStation{291,QStringLiteral("NA"),5,8}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"},{"band","20m"}}).isEmpty());
        const auto eligible=act.spotValue("W1AW","20m","CW"), outside=act.spotValue("W1AW","40m","CW");
        QCOMPARE(eligible.value("points").toInt(),3); QVERIFY(eligible.value("newMultiplier").toBool());
        QCOMPARE(outside.value("points").toInt(),0); QVERIFY(!outside.value("newMultiplier").toBool());
        QVERIFY(outside.value("outsideCategory").toBool());
    }
    void cqwwSpotValueRespectsContestModeAndBands()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ctx.locate=[](const QString&) { return ContestStation{291,QStringLiteral("NA"),5,8}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty());
        const auto eligible=act.spotValue("W1AW","20m","CW"), wrongMode=act.spotValue("W1AW","20m","SSB"), wrongBand=act.spotValue("W1AW","30m","CW");
        const auto missingMode=act.spotValue("W1AW","20m",QString());
        QCOMPARE(eligible.value("points").toInt(),3); QVERIFY(eligible.value("newMultiplier").toBool());
        QCOMPARE(wrongMode.value("points").toInt(),0); QVERIFY(!wrongMode.value("newMultiplier").toBool()); QVERIFY(wrongMode.value("outsideContest").toBool());
        QCOMPARE(wrongBand.value("points").toInt(),0); QVERIFY(!wrongBand.value("newMultiplier").toBool()); QVERIFY(wrongBand.value("outsideContest").toBool());
        QVERIFY(!missingMode.value("outsideContest").toBool()); QVERIFY(!missingMode.value("pointsKnown").toBool());
    }
    void cqwwRttySpotValueRespectsContestModeAndBands()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ctx.locate=[](const QString&) { return ContestStation{291,QStringLiteral("NA"),5,8}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-RTTY"}}).isEmpty());
        const auto eligible=act.spotValue("W1AW","20m","RTTY"), reverse=act.spotValue("W1AW","20m","RTTYR");
        const auto wrongMode=act.spotValue("W1AW","20m","CW"), wrongBand=act.spotValue("W1AW","160m","RTTY");
        const auto unknown=act.spotValue("W1AW","20m",QString());
        for (const auto& good : {eligible,reverse}) { QCOMPARE(good.value("points").toInt(),3); QVERIFY(good.value("newMultiplier").toBool()); }
        for (const auto& bad : {wrongMode,wrongBand}) { QCOMPARE(bad.value("points").toInt(),0); QVERIFY(!bad.value("newMultiplier").toBool()); QVERIFY(bad.value("outsideContest").toBool()); }
        QVERIFY(!unknown.value("pointsKnown").toBool()); QVERIFY(!unknown.value("outsideContest").toBool());
    }
    void cqwwAutomaticScoreRequiresMatchingBandCategory()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"},{"band","20m"}}).isEmpty());
        AdifRecord r{{"CALL","W1AW"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
            {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"FREQ","14.025"},{"MODE","CW"},
            {"DXCC","291"},{"CONT","NA"},{"SRX_STRING","05"}};
        act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true).id>0);
        r.set("CALL","K1ABC"); r.set("BAND","40m"); r.set("FREQ","7.025");
        QVERIFY(db.insertQso(r,"fixture",{},true).id>0); act.qsoLogged();
        QCOMPARE(act.score().value("points").toInt(),3);
        const auto path=QUrl::fromLocalFile(dir.filePath("contest.log"));
        QVariantMap header{{"callsign","IK2XYZ"},{"contest","CQ-WW-CW"},{"automaticScore",true},{"categoryBand","40M"}};
        QVERIFY(!act.exportCabrillo(path,header).isEmpty()); QVERIFY(!QFile::exists(path.toLocalFile()));
        header.insert("categoryBand","20M"); const QString error=act.exportCabrillo(path,header);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QFile result(path.toLocalFile()); QVERIFY(result.open(QIODevice::ReadOnly));
        const auto output=result.readAll(); QVERIFY(output.contains("CATEGORY-BAND: 20M\n"));
        QVERIFY(output.contains("W1AW")); QVERIFY(output.contains("K1ABC"));
        QVERIFY(output.contains("CLAIMED-SCORE: "+QByteArray::number(act.score().value("score").toLongLong())+"\n"));
    }
    void maritimeSpotDoesNotGuessLocationFromCallsign()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ctx.locate=[](const QString&) { return ContestStation{291,QStringLiteral("NA"),5,8}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty());
        const auto maritime=act.spotValue("W1AW/MM","20m","CW");
        QVERIFY(!maritime.value("pointsKnown").toBool()); QCOMPARE(maritime.value("points").toInt(),0);
        QVERIFY(!maritime.value("newMultiplier").toBool()); QVERIFY(act.multiplierCheck("W1AW/MM","20m").isEmpty());
        const auto ordinary=act.spotValue("W1AW","20m","CW");
        QVERIFY(ordinary.value("pointsKnown").toBool()); QCOMPARE(ordinary.value("points").toInt(),3);
        QVERIFY(ordinary.value("newMultiplier").toBool()); QVERIFY(!act.multiplierCheck("W1AW","20m").isEmpty());
    }
    void cqwwRttyMaritimeExchangeUsesActualExchange()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-RTTY"}}).isEmpty());
        AdifRecord r{{"CALL","W1AW/MM"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                     {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","RTTY"},
                     {"DXCC","291"},{"CONT","NA"},{"SRX_STRING","05 DX"}};
        act.applyTo(r); const auto inserted=db.insertQso(r,"fixture",{},true); QVERIFY(inserted.id>0); act.qsoLogged();
        QCOMPARE(act.score().value("exchangeReview").toInt(),0); QCOMPARE(act.score().value("multipliers").toInt(),1);
        r.set("CALL","W1AW"); QCOMPARE(db.updateQso(inserted.id,r).status,InsertResult::Status::Inserted); act.qsoLogged();
        QCOMPARE(act.score().value("exchangeReview").toInt(),1);
    }
    void maritimeMobileDoesNotInheritCallbookGeography()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ctx.locate=[](const QString&) { return ContestStation{291,QStringLiteral("NA"),5,8}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty());
        AdifRecord r{{"CALL","W1AW/MM"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                     {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","CW"},{"SRX_STRING","05"}};
        act.applyTo(r); const auto inserted=db.insertQso(r,"fixture",{},true); QVERIFY(inserted.id>0); act.qsoLogged();
        QCOMPARE(act.score().value("geographyReview").toInt(),1); QCOMPARE(act.score().value("points").toInt(),0);
        QCOMPARE(act.score().value("multipliers").toInt(),1);
        auto recorded=*db.record(inserted.id); recorded.set("DXCC","291"); recorded.set("CONT","NA");
        QCOMPARE(db.updateQso(inserted.id,recorded).status,InsertResult::Status::Inserted); act.qsoLogged();
        QCOMPARE(act.score().value("geographyReview").toInt(),0); QCOMPARE(act.score().value("points").toInt(),3);
        QCOMPARE(act.score().value("multipliers").toInt(),1);
    }
    void concurrentContestEditAndLegacyBinding()
    {
        for (int attempt=0; attempt<22; ++attempt) {
            const bool controlled=attempt<2, guarded=attempt!=0;
            QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("legacy-race.sqlite");
            LogDatabase db; QVERIFY(db.open(path)); ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
            QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"},{"serialEnabled",true}}).isEmpty());
            const QString session=act.session().sessionUuid;
            QVERIFY(db.beginContestSerialRequest("event","node","old","authority",1).ok);
            const auto review=db.activeContestSerialRequest("event","node"); QVERIFY(review.ok);
            std::atomic<bool> ready{false},go{false}; bool bound=false; QString error;
            std::thread worker([&] {
                LogDatabase other; if (!other.openExistingReadWrite(path)) { ready=true; return; }
                ready=true; while (!go.load()) std::this_thread::yield();
                if (controlled) std::this_thread::sleep_for(std::chrono::milliseconds(100));
                bound=other.bindLegacyContestSerialRequest(review,session,&error,guarded?QStringLiteral("CQ-WW-CW"):QString());
            });
            QElapsedTimer timeout; timeout.start(); while (!ready.load() && timeout.elapsed()<5000) QTest::qWait(1);
            const bool workerReady=ready.load(); go=true;
            auto changed=act.state(); changed.insert("contestId","ARRL-10"); const QString updateError=act.update(changed);
            worker.join(); QVERIFY(workerReady);
            if (controlled) { QVERIFY2(updateError.isEmpty(),qPrintable(updateError)); QCOMPARE(bound,!guarded); }
            else QVERIFY(!(updateError.isEmpty() && bound));
            const QString stored=db.contestSerialActivationSession("event","node","old");
            QCOMPARE(!stored.isEmpty(),bound);
            if (bound) QCOMPARE(stored,session);
            if (guarded && bound) QCOMPARE(act.state().value("contestId").toString(),QString("CQ-WW-CW"));
            if (updateError.isEmpty()) QCOMPARE(act.state().value("contestId").toString(),QString("ARRL-10"));
        }
    }
    void concurrentContestEditAndSerialCreation()
    {
        for (const bool guarded : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("race.sqlite");
            LogDatabase db; QVERIFY(db.open(path)); ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
            QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"},{"serialEnabled",true}}).isEmpty());
            const QString session=act.session().sessionUuid; std::atomic<bool> ready{false},go{false}; ContestSerialRequest result;
            std::thread worker([&] {
                LogDatabase other; if (!other.openExistingReadWrite(path)) { ready=true; return; }
                ready=true; while (!go.load()) std::this_thread::yield();
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                result=other.beginContestSerialRequest("event","node","request","authority",1,session,guarded?QStringLiteral("CQ-WW-CW"):QString());
            });
            QElapsedTimer timeout; timeout.start(); while (!ready.load() && timeout.elapsed()<5000) QTest::qWait(1);
            const bool workerReady=ready.load(); go=true;
            auto changed=act.state(); changed.insert("contestId","ARRL-10"); const QString updateError=act.update(changed);
            worker.join(); QVERIFY(workerReady); QVERIFY2(updateError.isEmpty(),qPrintable(updateError));
            QCOMPARE(result.ok,!guarded);
            const auto stored=db.activeContestSerialRequest("event","node"); QCOMPARE(stored.ok,!guarded);
            QCOMPARE(act.state().value("contestId").toString(),QString("ARRL-10"));
        }
        for (int attempt=0; attempt<20; ++attempt) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("race.sqlite");
            LogDatabase db; QVERIFY(db.open(path)); ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
            QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"},{"serialEnabled",true}}).isEmpty());
            const QString session=act.session().sessionUuid; std::atomic<bool> ready{false},go{false}; ContestSerialRequest result;
            std::thread worker([&] {
                LogDatabase other; if (!other.openExistingReadWrite(path)) { ready=true; return; }
                ready=true; while (!go.load()) std::this_thread::yield();
                result=other.beginContestSerialRequest("event","node","request","authority",1,session,"CQ-WW-CW");
            });
            QElapsedTimer timeout; timeout.start(); while (!ready.load() && timeout.elapsed()<5000) QTest::qWait(1);
            const bool workerReady=ready.load(); go=true;
            auto changed=act.state(); changed.insert("contestId","ARRL-10"); const QString updateError=act.update(changed);
            worker.join(); QVERIFY(workerReady); QVERIFY(!(updateError.isEmpty() && result.ok));
            const auto stored=db.activeContestSerialRequest("event","node"); QCOMPARE(stored.ok,result.ok);
            if (stored.ok) QCOMPARE(act.state().value("contestId").toString(),QString("CQ-WW-CW"));
            if (updateError.isEmpty()) QCOMPARE(act.state().value("contestId").toString(),QString("ARRL-10"));
        }
    }
    void legacyBindingChecksContestWithinTransaction()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("contest.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"},{"serialEnabled",true}}).isEmpty());
        const QString session=act.session().sessionUuid;
        QVERIFY(db.beginContestSerialRequest("event","node","old","authority",1).ok);
        const auto review=db.activeContestSerialRequest("event","node"); QVERIFY(review.ok);
        auto state=act.state(); state.insert("contestId","ARRL-10"); QVERIFY(act.update(state).isEmpty());
        QString error; QVERIFY(!db.bindLegacyContestSerialRequest(review,session,&error,"CQ-WW-CW")); QVERIFY(!error.isEmpty());
        QVERIFY(db.contestSerialActivationSession("event","node","old").isEmpty());
        QVERIFY(db.bindLegacyContestSerialRequest(review,session,&error,"ARRL-10"));
        state=act.state(); state.insert("contestId","CQ-WW-CW"); QVERIFY(!act.update(state).isEmpty());
    }
    void staleContestSerialRequestIsRejectedAfterContestEdit()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("contest.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"},{"serialEnabled",true}}).isEmpty());
        auto state=act.state(); const QString session=state.value("sessionUuid").toString();
        state.insert("contestId","ARRL-10"); QVERIFY(act.update(state).isEmpty());
        const auto stale=db.beginContestSerialRequest("event","node","request","authority",1,session,"CQ-WW-CW");
        QVERIFY(!stale.ok); QVERIFY(!db.activeContestSerialRequest("event","node").ok);
        const auto current=db.beginContestSerialRequest("event","node","request","authority",1,session,"ARRL-10");
        QVERIFY2(current.ok,qPrintable(current.error));
    }
    void activeSerialGrantPreventsContestIdentityChange()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("contest.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"},{"serialEnabled",true}}).isEmpty());
        auto state=act.state(); const QString session=state.value("sessionUuid").toString(); QVERIFY(!session.isEmpty());
        QVERIFY(db.beginContestSerialRequest("event","node","request","authority",1,session).ok);
        auto changed=state; changed.insert("contestId","ARRL-10");
        QVERIFY(!act.update(changed).isEmpty()); QCOMPARE(act.state().value("contestId").toString(),QString("CQ-WW-CW"));
        QVERIFY(db.acceptContestSerialGrant("event","node","request","authority",1).ok);
        QVERIFY(!act.update(changed).isEmpty()); QCOMPARE(act.state().value("contestId").toString(),QString("CQ-WW-CW"));
        auto harmless=state; harmless.insert("tag","revised"); QVERIFY(act.update(harmless).isEmpty());
        QVERIFY(db.consumeContestSerialGrant("event","node","request","used").ok);
        changed=act.state(); changed.insert("contestId","ARRL-10"); QVERIFY(act.update(changed).isEmpty());
    }
    void recoveryTreatsInvalidJournalDatesAsUncertain()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ActivationController act(std::move(ctx)); QSqlQuery q(db.connection());
        QVERIFY(q.exec("INSERT INTO activation_run(uuid,started_at,ended_at,initial_json,last_json) VALUES('broken','not-a-date','also-invalid','{}','{}')"));
        const AdifRecord qso{{"CALL","K1ABC"},{"QSO_DATE","20261023"},{"TIME_ON","100100"},{"TIME_OFF","100200"}};
        QCOMPARE(act.recoveryAssignment(qso).status,ActivationController::RecoveryAssignment::Status::Uncertain);
        QVERIFY(q.exec("UPDATE activation_run SET started_at='2026-10-24T00:30:00+02:00', ended_at='2026-10-24T01:30:00+02:00'"));
        QCOMPARE(act.recoveryAssignment(qso).status,ActivationController::RecoveryAssignment::Status::Uncertain);
        QVERIFY(q.exec("UPDATE activation_run SET started_at='2026-10-25T00:00:00Z', ended_at='2026-10-25T01:00:00Z'"));
        QCOMPARE(act.recoveryAssignment(qso).status,ActivationController::RecoveryAssignment::Status::None);
        QVERIFY(q.exec("UPDATE activation_run SET started_at='2026-11-31T00:00:00Z', ended_at='2026-12-01T01:00:00Z'"));
        QCOMPARE(act.recoveryAssignment(qso).status,ActivationController::RecoveryAssignment::Status::Uncertain);
    }
    void restoredActivationStartPreservesUtcInstant()
    {
        const Activation a=Activation::fromMap({{"startedAt","2026-11-30T00:30:00+02:00"}});
        QVERIFY(a.startedAt.isValid()); QCOMPARE(a.startedAt.toUTC().toString(Qt::ISODate),QString("2026-11-29T22:30:00Z"));
        QCOMPARE(Activation::fromMap(a.toMap()).startedAt.toUTC(),a.startedAt.toUTC());
        const Activation b=Activation::fromMap({{"startedAt","2026-11-29T23:30:00-03:00"}});
        QCOMPARE(b.startedAt.toUTC().toString(Qt::ISODate),QString("2026-11-30T02:30:00Z"));
        const Activation legacy=Activation::fromMap({{"startedAt","2026-11-30T10:00:00"}});
        QCOMPARE(legacy.startedAt.toUTC().toString(Qt::ISODate),QString("2026-11-30T10:00:00Z"));
        const Activation precise=Activation::fromMap({{"startedAt","2026-11-30T00:30:00.987+02:00"}});
        QCOMPARE(Activation::fromMap(precise.toMap()).startedAt.toUTC(),precise.startedAt.toUTC());
        LogDatabase db; QVERIFY(db.open(":memory:"));
        db.setSetting("activation.session",R"({"active":true,"kind":"pota","reference":"IT-0001","startedAt":"2026-11-30T00:30:00+02:00"})");
        ActivationController::Context ctx; ctx.db=&db; ActivationController controller(std::move(ctx)); controller.load();
        QCOMPARE(controller.state().value("startedAt").toString(),QString("2026-11-29T22:30:00Z"));
    }
    void preparingLocalBatchSerialDoesNotConsumeOrAlterLastSerial()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("serial.sqlite")));
        int requested=0; ActivationController::Context ctx; ctx.db=&db; ctx.takeSerial=[&](int) { ++requested; return 500; };
        ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","TEST"},{"serialEnabled",true},{"nextSerial",1}}).isEmpty());
        AdifRecord ordinary; act.applyTo(ordinary); QCOMPARE(ordinary.value("STX"),QString("1"));
        AdifRecord staged; QVERIFY(act.applyLocalBatchSerial(staged,99));
        QCOMPARE(staged.value("STX"),QString("99")); QCOMPARE(act.nextSerial(),1); QCOMPARE(requested,0);
        act.qsoLogged(); QCOMPARE(act.nextSerial(),2); // still reflects the ordinary prepared QSO
        AdifRecord invalid; QVERIFY(!act.applyLocalBatchSerial(invalid,0)); QVERIFY(invalid.value("STX").isEmpty());
        act.stop(); QVERIFY(!act.applyLocalBatchSerial(invalid,1));
        QVERIFY(act.start({{"kind","contest"},{"contestId","TEST"},{"serialEnabled",true},{"sharedSerial",true}}).isEmpty());
        QVERIFY(!act.applyLocalBatchSerial(invalid,1)); QCOMPARE(requested,0);
    }

    void localBatchSerialIsStagedAndAdoptedOnlyAfterCommit()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("serial.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","TEST"},{"serialEnabled",true},{"nextSerial",1}}).isEmpty());
        const QString uuid=act.session().sessionUuid; QVERIFY(!uuid.isEmpty()); QSignalSpy changes(&act,&ActivationController::changed);
        const auto persisted=[&] { return QJsonDocument::fromJson(db.setting("activation.session").toUtf8()).object().value("nextSerial").toInt(); };
        QVERIFY(db.connection().transaction());
        QSqlQuery stale(db.connection()); QVERIFY(stale.exec("UPDATE app_setting SET value=json_set(value,'$.nextSerial',77) WHERE key='activation.session'"));
        QVERIFY(!act.stageLocalBatchSerial(1,3,uuid)); QVERIFY(db.connection().rollback());
        QCOMPARE(persisted(),1); QCOMPARE(act.nextSerial(),1);
        QVERIFY(db.connection().transaction());
        QVERIFY(!act.stageLocalBatchSerial(2,3,uuid)); QVERIFY(!act.stageLocalBatchSerial(1,3,"wrong"));
        QVERIFY(act.stageLocalBatchSerial(1,3,uuid)); QCOMPARE(persisted(),3); QCOMPARE(act.nextSerial(),1); QCOMPARE(changes.size(),0);
        QVERIFY(db.connection().rollback()); QCOMPARE(persisted(),1); QCOMPARE(act.nextSerial(),1);
        QVERIFY(db.connection().transaction()); QVERIFY(act.stageLocalBatchSerial(1,3,uuid)); QVERIFY(db.connection().commit());
        QCOMPARE(persisted(),3); QCOMPARE(act.nextSerial(),1);
        QVERIFY(act.adoptCommittedLocalBatchSerial(1,3,uuid)); QCOMPARE(act.nextSerial(),3); QCOMPARE(changes.size(),1);
        AdifRecord next; act.applyTo(next); QCOMPARE(next.value("STX"),QString("3"));
    }

    void arrl10OperatingReviewUsesDeclaredWindowsAndSnapshot()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","ARRL-10"}}).isEmpty());
        QVERIFY(!act.score().value("valid").toBool());
        QCOMPARE(act.score().value("submitUrl").toString(),QString("https://contest-log-submission.arrl.org/"));
        const auto insert=[&](const char* call,const char* time,bool uncertain) {
            AdifRecord r{{"CALL",call},{"QSO_DATE","20261212"},{"TIME_ON",time},{"BAND","10m"},{"MODE","CW"}};
            act.applyTo(r); if (uncertain) r.set("APP_DECOLOG_ACTIVATION_REVIEW","PERIOD_UNCERTAIN");
            return db.insertQso(r,"fixture",{},true,0,false).id;
        };
        const qint64 in=insert("K1AAA","120000",false), out=insert("K1BBB","150000",false), unsure=insert("K1CCC","123000",true);
        QVERIFY(in>0 && out>0 && unsure>0);
        const auto preview=act.arrl10SessionPeriodPreview("2026-12-12T00:00:00Z");
        QVERIFY(!preview.contains("error"));
        const QString windows="2026-12-12T11:00:00Z / 2026-12-12T13:00:00Z\n2026-12-12T13:29:59Z / 2026-12-12T14:30:00Z";
        QVERIFY(act.arrl10OperatingReview(preview,windows,false).contains("error"));
        const auto review=act.arrl10OperatingReview(preview,windows,true);
        QVERIFY2(!review.contains("error"),qPrintable(review.value("error").toString()));
        QCOMPARE(review.value("shortBreaks").toInt(),1); QCOMPARE(review.value("unknown").toInt(),1);
        const auto uncertainRows=review.value("uncertainRows").toList(); QCOMPARE(uncertainRows.size(),1);
        QCOMPARE(uncertainRows[0].toMap().value("id").toLongLong(),unsure);
        QCOMPARE(uncertainRows[0].toMap().value("reason").toString(),QString("assignment_uncertain"));
        QCOMPARE(review.value("declaredMilliseconds").toLongLong(),qint64(10801000));
        QCOMPARE(review.value("countedMilliseconds").toLongLong(),qint64(12600000));
        const auto conflicts=review.value("conflicts").toList(); QCOMPARE(conflicts.size(),1);
        QCOMPARE(conflicts[0].toMap().value("id").toLongLong(),out);
        QVERIFY(act.arrl10OperatingReview(preview,"2026-12-12T11:00:00 / 2026-12-12T13:00:00Z",true).contains("error"));
        QVERIFY(act.arrl10OperatingReview(preview,"2026-12-12T11:00:00Z / 2026-12-12T13:00:00Z\n2026-12-12T12:00:00Z / 2026-12-12T14:00:00Z",true).contains("error"));
        QCOMPARE(db.bulkEdit({in},QStringLiteral("COMMENT"),QStringLiteral("changed"),false).changed,1);
        QVERIFY(act.arrl10OperatingReview(preview,windows,true).contains("error"));
    }

    void arrl10OperatingReviewChecksWholeContact()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","ARRL-10"}}).isEmpty());
        const auto insert=[&](const char* call,const char* end) {
            AdifRecord r{{"CALL",call},{"QSO_DATE","20261212"},{"TIME_ON","120000"},{"BAND","10m"},{"MODE","CW"}};
            if (*end) { r.set("QSO_DATE_OFF","20261212"); r.set("TIME_OFF",end); }
            act.applyTo(r); return db.insertQso(r,"fixture",{},true,0,false).id;
        };
        const auto good=insert("K1AAA","122000"), crossing=insert("K1BBB","130100"), missing=insert("K1CCC",""), zero=insert("K1DDD","120000");
        QVERIFY(good>0 && crossing>0 && missing>0 && zero>0);
        const auto preview=act.arrl10SessionPeriodPreview("2026-12-12T00:00:00Z");
        const auto review=act.arrl10OperatingReview(preview,"2026-12-12T11:00:00Z / 2026-12-12T12:10:00Z\n2026-12-12T12:10:00Z / 2026-12-12T13:00:00Z",true);
        QVERIFY2(!review.contains("error"),qPrintable(review.value("error").toString()));
        const auto conflicts=review.value("conflicts").toList(); QCOMPARE(conflicts.size(),1);
        QCOMPARE(conflicts[0].toMap().value("id").toLongLong(),crossing);
        QCOMPARE(conflicts[0].toMap().value("reason").toString(),QString("ends_outside"));
        QCOMPARE(review.value("durationUnknown").toInt(),2);
        const auto duration=review.value("durationReviews").toList();
        QCOMPARE(duration[0].toMap().value("id").toLongLong(),missing);
        QCOMPARE(duration[1].toMap().value("id").toLongLong(),zero);
        QCOMPARE(duration[1].toMap().value("reason").toString(),QString("zero_duration"));
    }

    void arrl10OperatingReviewFindsContactCrossingContestStart()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","ARRL-10"}}).isEmpty());
        auto insert=[&](const char* call,const char* off) {
            AdifRecord r{{"CALL",call},{"QSO_DATE","20261211"},{"TIME_ON","235900"},
                {"QSO_DATE_OFF","20261212"},{"TIME_OFF",off},{"BAND","10m"},{"MODE","CW"},
                {"FREQ","28.025"},{"RST_RCVD","599"},{"SRX_STRING","CT"},{"DXCC","291"}};
            act.applyTo(r); return db.insertQso(r,"fixture",{},true,0,false).id;
        };
        const auto crossing=insert("K1AAA","000100"), endsAtStart=insert("K1BBB","000000");
        QVERIFY(crossing>0 && endsAtStart>0);
        const auto preview=act.arrl10SessionPeriodPreview("2026-12-12T00:00:00Z");
        QCOMPARE(preview.value("outside").toInt(),1); QCOMPARE(preview.value("review").toInt(),1);
        QCOMPARE(preview.value("rows").toList().first().toMap().value("status").toString(),QString("period_boundary"));
        const QVariantList reviews{QVariantMap{{"id",crossing},{"confirmed",true},{"origin","US"},{"identity","K1AAA"}}};
        const auto score=act.arrl10ReviewedScore(preview,reviews); QVERIFY2(!score.contains("error"),qPrintable(score.value("error").toString()));
        QCOMPARE(score.value("decisions").toList().first().toMap().value("reason").toString(),QString("crosses_period_start"));
        QCOMPARE(score.value("score").toLongLong(),qint64(0));
        const auto result=act.arrl10OperatingReview(preview,"2026-12-12T00:00:00Z / 2026-12-12T01:00:00Z",true);
        QVERIFY2(!result.contains("error"),qPrintable(result.value("error").toString()));
        const auto conflicts=result.value("conflicts").toList(); QCOMPARE(conflicts.size(),1);
        QCOMPARE(conflicts[0].toMap().value("id").toLongLong(),crossing);
        QCOMPARE(conflicts[0].toMap().value("reason").toString(),QString("crosses_period_start"));
    }

    void arrl10OperatingReviewReadsAdifEndFromDatabase()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","ARRL-10"}}).isEmpty());
        auto insert=[&](const char* call,const char* end) {
            AdifRecord r{{"CALL",call},{"QSO_DATE","20261212"},{"TIME_ON","235500"},
                {"TIME_OFF",end},{"BAND","10m"},{"MODE","CW"}};
            act.applyTo(r); return db.insertQso(r,"fixture",{},true,0,false).id;
        };
        const auto overnight=insert("K1AAA","000100"), invalid=insert("K1BBB","bad");
        QVERIFY(overnight>0 && invalid>0);
        const auto preview=act.arrl10SessionPeriodPreview("2026-12-12T00:00:00Z");
        const auto rows=preview.value("rows").toList(); QCOMPARE(rows.size(),2);
        QCOMPARE(rows[0].toMap().value("timeOffUtc").toString(),QString("2026-12-13T00:01:00Z"));
        QVERIFY(rows[0].toMap().value("endDateInferred").toBool());
        QVERIFY(rows[1].toMap().value("timeOffInvalid").toBool());
        const auto review=act.arrl10OperatingReview(preview,"2026-12-12T23:00:00Z / 2026-12-13T00:00:00Z",true);
        QVERIFY2(!review.contains("error"),qPrintable(review.value("error").toString()));
        QCOMPARE(review.value("conflicts").toList().size(),1);
        QCOMPARE(review.value("conflicts").toList()[0].toMap().value("id").toLongLong(),overnight);
        const auto durations=review.value("durationReviews").toList(); QCOMPARE(durations.size(),1);
        QCOMPARE(durations[0].toMap().value("id").toLongLong(),invalid);
        QCOMPARE(durations[0].toMap().value("reason").toString(),QString("end_invalid"));
    }

    void arrl10FractionalPeriodStartSurvivesSnapshotRoundTrip()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","ARRL-10"}}).isEmpty());
        AdifRecord qso{{"CALL","K1AAA"},{"QSO_DATE","20261212"},{"TIME_ON","000000"},
            {"TIME_OFF","000100"},{"QSO_DATE_OFF","20261212"},{"BAND","10m"},{"MODE","CW"}};
        act.applyTo(qso); QVERIFY(db.insertQso(qso,"fixture",{},true,0,false).id>0);
        const auto preview=act.arrl10SessionPeriodPreview("2026-12-12T00:00:00.500Z");
        QVERIFY2(!preview.contains("error"),qPrintable(preview.value("error").toString()));
        QCOMPARE(preview.value("startUtc").toString(),QString("2026-12-12T00:00:00.500Z"));
        QCOMPARE(preview.value("outside").toInt(),0); QCOMPARE(preview.value("inside").toInt(),0); QCOMPARE(preview.value("review").toInt(),1);
        QCOMPARE(preview.value("rows").toList().first().toMap().value("status").toString(),QString("period_boundary"));
        const auto reviewed=act.arrl10OperatingReview(preview,"2026-12-12T00:00:00.500Z / 2026-12-12T01:00:00Z",true);
        QVERIFY2(!reviewed.contains("error"),qPrintable(reviewed.value("error").toString()));
        QCOMPARE(reviewed.value("conflicts").toList().size(),1);
    }

    void arrl10SessionReviewPreservesAndScoresCwCutNumbers()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","ARRL-10"}}).isEmpty());
        AdifRecord dx{{"CALL","I1ABC"},{"QSO_DATE","20261212"},{"TIME_ON","120000"},{"BAND","10m"},
                      {"MODE","CW"},{"FREQ","28.025"},{"RST_RCVD","5NN"},{"SRX_STRING","ATT"},{"DXCC","248"}};
        AdifRecord bad{{"CALL","W1AW"},{"QSO_DATE","20261212"},{"TIME_ON","120100"},{"BAND","10m"},
                       {"MODE","CW"},{"FREQ","28.025"},{"RST_RCVD","hello"},{"SRX_STRING","CT"},{"DXCC","291"}};
        act.applyTo(dx); act.applyTo(bad);
        const qint64 dxId=db.insertQso(dx,"fixture",{},true,0,false).id;
        const qint64 badId=db.insertQso(bad,"fixture",{},true,0,false).id; QVERIFY(dxId>0 && badId>0);
        const auto preview=act.arrl10SessionPeriodPreview("2026-12-12T00:00:00Z");
        QVERIFY2(!preview.contains("error"),qPrintable(preview.value("error").toString()));
        const QVariantList reviews{QVariantMap{{"id",dxId},{"confirmed",true},{"origin","DX"},{"identity","I1ABC"},{"dxccVerified",true}},
                                   QVariantMap{{"id",badId},{"confirmed",true},{"origin","US"},{"identity","W1AW"}}};
        const auto score=act.arrl10ReviewedScore(preview,reviews);
        QVERIFY2(!score.contains("error"),qPrintable(score.value("error").toString()));
        QCOMPARE(score.value("usable").toInt(),1); QCOMPARE(score.value("review").toInt(),1);
        QCOMPARE(score.value("points").toLongLong(),qint64(4)); QCOMPARE(score.value("score").toLongLong(),qint64(4));
        bool found=false; for (const auto& item:score.value("decisions").toList()) {
            const auto decision=item.toMap(); if (decision.value("id").toLongLong()==badId) {
                found=true; QCOMPARE(decision.value("reason").toString(),QString("signal_report_needs_review"));
            }
        } QVERIFY(found);
        const auto stored=db.record(dxId); QVERIFY(stored); QCOMPARE(stored->value("RST_RCVD"),QString("5NN"));
        QCOMPARE(stored->value("SRX_STRING"),QString("ATT")); QCOMPARE(db.qsoCount(),qint64(2));
    }

    void arrl10SessionReviewFlagsHawaiiDxccConflict()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","ARRL-10"}}).isEmpty());
        QVariantList reviews; QList<qint64> ids;
        for (const auto& test : {qMakePair(QStringLiteral("AH6A"),QStringLiteral("291")),qMakePair(QStringLiteral("AH6B"),QStringLiteral("110"))}) {
            AdifRecord r{{"CALL",test.first},{"QSO_DATE","20261212"},{"TIME_ON","120000"},{"BAND","10m"},
                         {"MODE","CW"},{"FREQ","28.025"},{"RST_RCVD","599"},{"SRX_STRING","HI"},{"DXCC",test.second}};
            act.applyTo(r); const auto id=db.insertQso(r,"fixture",{},true,0,false).id; QVERIFY(id>0); ids<<id;
            reviews<<QVariantMap{{"id",id},{"confirmed",true},{"origin","US"},{"identity",test.first}};
        }
        const auto preview=act.arrl10SessionPeriodPreview("2026-12-12T00:00:00Z");
        const auto result=act.arrl10ReviewedScore(preview,reviews); QVERIFY2(!result.contains("error"),qPrintable(result.value("error").toString()));
        QCOMPARE(result.value("review").toInt(),1); QCOMPARE(result.value("usable").toInt(),1); QCOMPARE(result.value("score").toLongLong(),qint64(4));
        QCOMPARE(result.value("decisions").toList().first().toMap().value("reason").toString(),QString("dxcc_unverified_or_conflicting"));
        QCOMPARE(db.record(ids.first())->value("DXCC"),QString("291")); QCOMPARE(db.record(ids.last())->value("DXCC"),QString("110"));
    }

    void arrl10SessionReviewChecksRecordedEndBoundary()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","ARRL-10"}}).isEmpty());
        QVariantList reviews; QList<qint64> ids;
        for (const auto& test : {qMakePair(QStringLiteral("K1AAA"),QStringLiteral("000000")),
                                qMakePair(QStringLiteral("K1BBB"),QStringLiteral("235959")),
                                qMakePair(QStringLiteral("K1CCC"),QStringLiteral("bad"))}) {
            AdifRecord r{{"CALL",test.first},{"QSO_DATE","20261213"},{"TIME_ON","235800"},{"TIME_OFF",test.second},
                         {"BAND","10m"},{"MODE","CW"},{"FREQ","28.025"},{"RST_RCVD","599"},{"SRX_STRING","CT"},{"DXCC","291"}};
            act.applyTo(r); const auto id=db.insertQso(r,"fixture",{},true,0,false).id; QVERIFY(id>0); ids<<id;
            reviews<<QVariantMap{{"id",id},{"confirmed",true},{"origin","US"},{"identity",test.first}};
        }
        const auto preview=act.arrl10SessionPeriodPreview("2026-12-12T00:00:00Z");
        const auto score=act.arrl10ReviewedScore(preview,reviews); QVERIFY2(!score.contains("error"),qPrintable(score.value("error").toString()));
        QCOMPARE(score.value("review").toInt(),2); QCOMPARE(score.value("usable").toInt(),1); QCOMPARE(score.value("score").toLongLong(),qint64(4));
        const auto decisions=score.value("decisions").toList(); QCOMPARE(decisions.size(),3);
        QCOMPARE(decisions[0].toMap().value("reason").toString(),QString("end_outside_contest_period"));
        QCOMPARE(decisions[2].toMap().value("reason").toString(),QString("end_time_invalid"));
        QCOMPARE(db.record(ids.first())->value("TIME_OFF"),QString("000000")); QCOMPARE(db.record(ids.last())->value("TIME_OFF"),QString("bad"));
    }

    void arrl10ReviewedScoreKeepsConflictingDuplicatesForReview()
    {
        for (const bool reverse : {false,true}) {
            QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
            ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
            QVERIFY(act.start({{"kind","contest"},{"contestId","ARRL-10"}}).isEmpty());
            QVariantList reviews;
            for (const QString& exchange : (reverse ? QStringList{"MA","CT"} : QStringList{"CT","MA"})) {
                AdifRecord r{{"CALL","K1AAA"},{"QSO_DATE","20261212"},{"TIME_ON","120000"},
                    {"BAND","10m"},{"MODE","CW"},{"FREQ","28.025"},{"RST_RCVD","599"},{"SRX_STRING",exchange},{"DXCC","291"}};
                act.applyTo(r); const auto id=db.insertQso(r,"fixture",{},true,0,false).id; QVERIFY(id>0);
                reviews << QVariantMap{{"id",id},{"confirmed",true},{"origin","US"},{"identity","K1AAA"}};
            }
            const auto preview=act.arrl10SessionPeriodPreview("2026-12-12T00:00:00Z");
            const auto score=act.arrl10ReviewedScore(preview,reviews);
            QVERIFY2(!score.contains("error"),qPrintable(score.value("error").toString()));
            QCOMPARE(score.value("usable").toInt(),0); QCOMPARE(score.value("review").toInt(),2);
            QCOMPARE(score.value("score").toLongLong(),qint64(0));
            for (const auto& decision : score.value("decisions").toList())
                QCOMPARE(decision.toMap().value("reason").toString(),QString("duplicate_conflicting_multiplier"));
            auto selected=reviews;
            const qint64 excludedId=selected[1].toMap().value("id").toLongLong();
            selected[1]=QVariantMap{{"id",excludedId},{"confirmed",true},{"action","exclude"}};
            const auto resolved=act.arrl10ReviewedScore(preview,selected);
            QVERIFY2(!resolved.contains("error"),qPrintable(resolved.value("error").toString()));
            QCOMPARE(resolved.value("usable").toInt(),1); QCOMPARE(resolved.value("excluded").toInt(),1);
            QCOMPARE(resolved.value("score").toLongLong(),qint64(4));
            QCOMPARE(resolved.value("decisions").toList()[1].toMap().value("reason").toString(),QString("operator_excluded"));
            QCOMPARE(db.qsoCount(),qint64(2)); QCOMPARE(db.meta(excludedId)->revision,1);
            QCOMPARE(act.arrl10ReviewedScore(preview,reviews).value("review").toInt(),2);
            selected[1]=QVariantMap{{"id",excludedId},{"confirmed",false},{"action","exclude"}};
            QVERIFY(act.arrl10ReviewedScore(preview,selected).contains("error"));
        }
    }

    void arrl10ReviewedScoreUsesCurrentSessionAndExplicitReviews()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","ARRL-10"}}).isEmpty());
        const auto insert=[&](const char* call,const char* date,bool uncertain) {
            AdifRecord r{{"CALL",call},{"QSO_DATE",date},{"TIME_ON","120000"},{"BAND","10m"},
                         {"MODE","CW"},{"FREQ","28.025"},{"RST_RCVD","599"},{"SRX_STRING","CT"},{"DXCC","291"}};
            act.applyTo(r); if (uncertain) r.set("APP_DECOLOG_ACTIVATION_REVIEW","PERIOD_UNCERTAIN");
            return db.insertQso(r,"fixture",{},true,0,false).id;
        };
        const qint64 a=insert("K1AAA","20261212",false), b=insert("K1BBB","20261212",false);
        const qint64 outside=insert("K1CCC","20261214",false), uncertain=insert("K1DDD","20261212",true);
        QVERIFY(a>0 && b>0 && outside>0 && uncertain>0);
        const auto preview=act.arrl10SessionPeriodPreview("2026-12-12T00:00:00Z");
        QVERIFY2(!preview.contains("error"),qPrintable(preview.value("error").toString()));
        const auto evidence=preview.value("rows").toList()[0].toMap();
        QCOMPARE(evidence.value("band").toString(),QString("10m"));
        QCOMPARE(evidence.value("mode").toString(),QString("CW"));
        QCOMPARE(evidence.value("report").toString(),QString("599"));
        QCOMPARE(evidence.value("exchange").toString(),QString("CT"));
        QCOMPARE(evidence.value("dxcc").toInt(),291);
        const auto unreviewed=act.arrl10ReviewedScore(preview,{});
        QVERIFY2(!unreviewed.contains("error"),qPrintable(unreviewed.value("error").toString()));
        QCOMPARE(unreviewed.value("usable").toInt(),0); QCOMPARE(unreviewed.value("score").toLongLong(),qint64(0));
        const auto review=[](qint64 id,const char* identity) { return QVariantMap{{"id",id},{"confirmed",true},{"origin","US"},{"identity",identity}}; };
        const QVariantList reviews{review(a,"K1AAA"),review(b,"K1BBB"),review(outside,"K1CCC")};
        const auto scored=act.arrl10ReviewedScore(preview,reviews);
        QVERIFY2(!scored.contains("error"),qPrintable(scored.value("error").toString()));
        QVERIFY(scored.value("provisional").toBool()); QCOMPARE(scored.value("usable").toInt(),2);
        QCOMPARE(scored.value("excluded").toInt(),1); QCOMPARE(scored.value("review").toInt(),1);
        QCOMPARE(scored.value("points").toLongLong(),qint64(8)); QCOMPARE(scored.value("multipliers").toInt(),1);
        QCOMPARE(scored.value("score").toLongLong(),qint64(8));
        QCOMPARE(act.arrl10ReviewedScoreForMode(preview,reviews,"CW").value("score").toLongLong(),qint64(8));
        QCOMPARE(act.arrl10ReviewedScoreForMode(preview,reviews,"PH").value("score").toLongLong(),qint64(0));
        QVERIFY(act.arrl10ReviewedScoreForMode(preview,reviews,"INVALID").contains("error"));
        const auto noIdentity=act.arrl10ReviewedScore(preview,{review(a,"")});
        QCOMPARE(noIdentity.value("usable").toInt(),0);
        QCOMPARE(noIdentity.value("decisions").toList()[0].toMap().value("reason").toString(),QString("identity_unreviewed"));
        auto dx=review(a,"K1AAA"); dx["origin"]="DX";
        QVERIFY(act.arrl10ReviewedScore(preview,{dx}).contains("error"));
        auto notConfirmed=review(a,"K1AAA"); notConfirmed["confirmed"]=false;
        QVERIFY(act.arrl10ReviewedScore(preview,{notConfirmed}).contains("error"));
        QVERIFY(act.arrl10ReviewedScore(preview,{review(uncertain,"K1DDD")}).contains("error"));
        QVERIFY(act.arrl10ReviewedScore(preview,{review(a,"K1AAA"),review(a,"K1AAA")}).contains("error"));
        auto forged=preview; auto rows=forged.value("rows").toList(); rows.removeLast(); forged["rows"]=rows;
        QVERIFY(act.arrl10ReviewedScore(forged,reviews).contains("error"));
        QCOMPARE(db.bulkEdit({a},QStringLiteral("COMMENT"),QStringLiteral("changed"),false).changed,1);
        QVERIFY(act.arrl10ReviewedScore(preview,reviews).contains("error"));
        QCOMPARE(db.qsoCount(),qint64(4));
    }

    void arrl10ReviewedScoreComparesModeCategories()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","ARRL-10"}}).isEmpty());
        AdifRecord cw{{"CALL","K1AAA"},{"QSO_DATE","20261212"},{"TIME_ON","120000"},{"BAND","10m"},
                      {"MODE","CW"},{"FREQ","28.025"},{"RST_RCVD","599"},{"SRX_STRING","CT"},{"DXCC","291"}};
        act.applyTo(cw); const auto one=db.insertQso(cw,"fixture",{},true,0,false); QVERIFY(one.id>0);
        AdifRecord ph=cw; ph.set("CALL","K1BBB"); ph.set("TIME_ON","120100"); ph.set("MODE","SSB"); ph.set("FREQ","28.350"); ph.set("RST_RCVD","59");
        const auto two=db.insertQso(ph,"fixture",{},true,0,false); QVERIFY(two.id>0);
        const auto preview=act.arrl10SessionPeriodPreview("2026-12-12T00:00:00Z"); QVERIFY(!preview.contains("error"));
        const QVariantList reviews{QVariantMap{{"id",one.id},{"confirmed",true},{"origin","US"},{"identity","K1AAA"}},
                                   QVariantMap{{"id",two.id},{"confirmed",true},{"origin","US"},{"identity","K1BBB"}}};
        const auto mixed=act.arrl10ReviewedScoreForMode(preview,reviews,"MIXED");
        const auto onlyCw=act.arrl10ReviewedScoreForMode(preview,reviews,"CW");
        const auto onlyPhone=act.arrl10ReviewedScoreForMode(preview,reviews,"PH");
        QVERIFY2(!mixed.contains("error"),qPrintable(mixed.value("error").toString()));
        QCOMPARE(mixed.value("score").toLongLong(),qint64(12)); QCOMPARE(onlyCw.value("score").toLongLong(),qint64(4));
        QCOMPARE(onlyPhone.value("score").toLongLong(),qint64(2)); QCOMPARE(db.qsoCount(),qint64(2));
    }

    void arrl10ReviewedScoreReadsPropagationFromStoredQso()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","ARRL-10"}}).isEmpty());
        const auto insert=[&](const char* call,const char* prop,const char* sat,const char* rx) {
            AdifRecord r{{"CALL",call},{"QSO_DATE","20261212"},{"TIME_ON","120000"},{"BAND","10m"},
                         {"MODE","CW"},{"FREQ","28.025"},{"RST_RCVD","599"},{"SRX_STRING","CT"},
                         {"PROP_MODE",prop},{"SAT_NAME",sat},{"BAND_RX",rx}};
            act.applyTo(r); return db.insertQso(r,"fixture",{},true,0,false).id;
        };
        const qint64 direct=insert("K1AAA","","","10m"), relay=insert("K1BBB","RPT","",""),
                     satellite=insert("K1CCC","SAT","AO-7",""), cross=insert("K1DDD","","","2m"),
                     echolink=insert("K1EEE","ECH","",""), internet=insert("K1FFF","INTERNET","",""), unknown=insert("K1GGG","UNKNOWN","","");
        QVERIFY(direct>0 && relay>0 && satellite>0 && cross>0 && echolink>0 && internet>0 && unknown>0);
        AdifRecord rx{{"CALL","K1HHH"},{"QSO_DATE","20261212"},{"TIME_ON","120000"},{"BAND","10m"},
                      {"MODE","CW"},{"FREQ","28.025"},{"FREQ_RX","145.9"},{"RST_RCVD","599"},{"SRX_STRING","CT"}};
        act.applyTo(rx); QVERIFY(db.insertQso(rx,"fixture",{},true,0,false).id>0);
        const auto preview=act.arrl10SessionPeriodPreview("2026-12-12T00:00:00Z");
        QVERIFY(!preview.contains("error"));
        const auto rows=preview.value("rows").toList(); QCOMPARE(rows.size(),8);
        QCOMPARE(rows[2].toMap().value("satelliteName").toString(),QString("AO-7"));
        QCOMPARE(rows[3].toMap().value("receiveBand").toString(),QString("2m"));
        QCOMPARE(rows[7].toMap().value("receiveFrequency").toString(),QString("145.900000"));
        QVariantList reviews;
        for (const auto& item : rows) { const auto row=item.toMap();
            reviews << QVariantMap{{"id",row.value("id")},{"confirmed",true},{"origin","US"},{"identity",row.value("call")}}; }
        const auto score=act.arrl10ReviewedScore(preview,reviews);
        QVERIFY2(!score.contains("error"),qPrintable(score.value("error").toString()));
        QCOMPARE(score.value("usable").toInt(),1); QCOMPARE(score.value("excluded").toInt(),4);
        QCOMPARE(score.value("review").toInt(),3); QCOMPARE(score.value("points").toLongLong(),qint64(4));
        const auto decisions=score.value("decisions").toList();
        QCOMPARE(decisions[1].toMap().value("reason").toString(),QString("relayed_contact"));
        QCOMPARE(decisions[2].toMap().value("reason").toString(),QString("satellite_requires_rule_review"));
        QCOMPARE(decisions[3].toMap().value("reason").toString(),QString("cross_band"));
        QCOMPARE(decisions[4].toMap().value("reason").toString(),QString("relayed_contact"));
        QCOMPARE(decisions[5].toMap().value("reason").toString(),QString("internet_path_requires_review"));
        QCOMPARE(decisions[6].toMap().value("reason").toString(),QString("propagation_requires_review"));
        QCOMPARE(decisions[7].toMap().value("reason").toString(),QString("cross_band"));
        const auto rxId=rows[7].toMap().value("id").toLongLong(); auto modified=db.record(rxId); QVERIFY(modified);
        modified->set("FREQ_RX","28.500000"); QVERIFY(db.updateQso(rxId,*modified).status==InsertResult::Status::Inserted);
        QVERIFY(!act.isArrl10PeriodRowCurrent(rows[7].toMap(),preview));
        QVERIFY(act.arrl10ReviewedScore(preview,reviews).contains("error"));
        const auto refreshed=act.arrl10SessionPeriodPreview("2026-12-12T00:00:00Z"); QVERIFY(!refreshed.contains("error"));
        const auto newRows=refreshed.value("rows").toList(); QCOMPARE(newRows[7].toMap().value("receiveFrequency").toString(),QString("28.500000"));
        const auto newScore=act.arrl10ReviewedScore(refreshed,reviews); QVERIFY2(!newScore.contains("error"),qPrintable(newScore.value("error").toString()));
        QCOMPARE(newScore.value("usable").toInt(),2); QCOMPARE(newScore.value("excluded").toInt(),3);
        {
            LogDatabase peer; QVERIFY(peer.open(dir.filePath("log.sqlite"))); auto peerRecord=peer.record(rxId); QVERIFY(peerRecord);
            peerRecord->set("FREQ_RX","145.900000"); QVERIFY(peer.updateQso(rxId,*peerRecord).status==InsertResult::Status::Inserted);
        }
        QVERIFY(!act.isArrl10PeriodRowCurrent(newRows[7].toMap(),refreshed));
        QVERIFY(act.arrl10ReviewedScore(refreshed,reviews).contains("error"));
        const auto rechecked=act.arrl10SessionPeriodPreview("2026-12-12T00:00:00Z"); QVERIFY(!rechecked.contains("error"));
        const auto finalScore=act.arrl10ReviewedScore(rechecked,reviews); QVERIFY2(!finalScore.contains("error"),qPrintable(finalScore.value("error").toString()));
        QCOMPARE(finalScore.value("usable").toInt(),1); QCOMPARE(finalScore.value("excluded").toInt(),4);
    }

    void arrl10PeriodRejectsFileReplacement()
    {
#ifdef Q_OS_WIN
        QSKIP("Open-file replacement fixture requires Unix rename semantics");
#else
        QTemporaryDir dir; const QString path=dir.filePath("log.sqlite"), copy=dir.filePath("copy.sqlite"), moved=dir.filePath("moved.sqlite");
        LogDatabase db; QVERIFY(db.open(path));
        { QSqlQuery journal(db.connection()); QVERIFY(journal.exec("PRAGMA journal_mode=DELETE")); }
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","ARRL-10"}}).isEmpty());
        AdifRecord r{{"CALL","K1AAA"},{"QSO_DATE","20261212"},{"TIME_ON","120000"},{"BAND","10m"},{"MODE","CW"}};
        act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0);
        const auto preview=act.arrl10SessionPeriodPreview("2026-12-12T00:00:00Z");
        const auto rows=preview.value("rows").toList(); QCOMPARE(rows.size(),1);
        const auto row=rows[0].toMap(); QVERIFY(act.isArrl10PeriodRowCurrent(row,preview));
        QSqlQuery checkpoint(db.connection()); QVERIFY(checkpoint.exec("PRAGMA wal_checkpoint(TRUNCATE)")); checkpoint.finish();
        QVERIFY(QFile::copy(path,copy));
        if (!QFile::rename(path,moved)) QSKIP("Platform does not allow replacing an open SQLite file");
        QVERIFY(QFile::rename(copy,path));
        QVERIFY(!act.isArrl10PeriodRowCurrent(row,preview));
        QVERIFY(!act.arrl10SessionPeriodPreview("2026-12-12T00:00:00Z").value("error").toString().isEmpty());
#endif
    }

    void arrl10SessionPeriodPreviewUsesTrackedSession()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","ARRL-10"}}).isEmpty());
        const auto insert=[&](const char* call,const char* date,const char* time,bool tracked) {
            AdifRecord r{{"CALL",call},{"QSO_DATE",date},{"TIME_ON",time},{"BAND","10m"},{"MODE","CW"}};
            if (tracked) act.applyTo(r);
            return db.insertQso(r,"fixture",{},true,0,false).id;
        };
        const auto before=insert("K1AAA","20261211","235959",true);
        const auto start=insert("K1BBB","20261212","000000",true);
        const auto end=insert("K1CCC","20261214","000000",true);
        const auto other=insert("K1DDD","20261212","120000",false);
        AdifRecord uncertainRecord{{"CALL","K1EEE"},{"QSO_DATE","20261212"},{"TIME_ON","130000"},{"BAND","10m"},{"MODE","CW"}};
        act.applyTo(uncertainRecord); uncertainRecord.set("APP_DECOLOG_ACTIVATION_REVIEW","PERIOD_UNCERTAIN");
        const auto uncertain=db.insertQso(uncertainRecord,"fixture",{},true,0,false).id;
        QVERIFY(before>0 && start>0 && end>0 && other>0 && uncertain>0);
        const auto invalid=act.arrl10SessionPeriodPreview("2026-12-12T00:00:00");
        QVERIFY(!invalid.value("error").toString().isEmpty());
        const auto preview=act.arrl10SessionPeriodPreview("2026-12-12T00:00:00Z");
        QVERIFY2(!preview.contains("error"),qPrintable(preview.value("error").toString()));
        QCOMPARE(preview.value("inside").toInt(),1); QCOMPARE(preview.value("outside").toInt(),2);
        QCOMPARE(preview.value("uncertain").toInt(),1);
        QCOMPARE(preview.value("rows").toList().size(),4);
        const auto rows=preview.value("rows").toList();
        QCOMPARE(rows[0].toMap().value("id").toLongLong(),before);
        QCOMPARE(rows[0].toMap().value("status").toString(),QString("outside"));
        QCOMPARE(rows[1].toMap().value("id").toLongLong(),start);
        QCOMPARE(rows[1].toMap().value("status").toString(),QString("inside"));
        QCOMPARE(rows[2].toMap().value("status").toString(),QString("outside"));
        QCOMPARE(rows[3].toMap().value("id").toLongLong(),uncertain);
        QCOMPARE(rows[3].toMap().value("status").toString(),QString("assignment_uncertain"));
        QVERIFY(!rows[1].toMap().value("uuid").toString().isEmpty());
        QVERIFY(act.isArrl10PeriodRowCurrent(rows[1].toMap(),preview));
        auto wrongRow=rows[1].toMap(); wrongRow["id"]=other;
        QVERIFY(!act.isArrl10PeriodRowCurrent(wrongRow,preview));
        auto wrongLog=preview; wrongLog["logGeneration"]="999999";
        QVERIFY(!act.isArrl10PeriodRowCurrent(rows[1].toMap(),wrongLog));
        {
            LogDatabase external; QVERIFY(external.open(dir.filePath("log.sqlite")));
            QCOMPARE(external.bulkEdit({before},QStringLiteral("COMMENT"),QStringLiteral("external change"),false).changed,1);
            QVERIFY(!act.isArrl10PeriodRowCurrent(rows[1].toMap(),preview));
        }
        const auto rechecked=act.arrl10SessionPeriodPreview("2026-12-12T00:00:00Z");
        QVERIFY(act.isArrl10PeriodRowCurrent(rechecked.value("rows").toList()[1].toMap(),rechecked));
        QCOMPARE(db.bulkEdit({start},QStringLiteral("COMMENT"),QStringLiteral("changed"),false).changed,1);
        QVERIFY(!act.isArrl10PeriodRowCurrent(rechecked.value("rows").toList()[1].toMap(),rechecked));
        QCOMPARE(db.qsoCount(),qint64(5));
        const auto refreshed=act.arrl10SessionPeriodPreview("2026-12-12T00:00:00Z");
        const auto refreshedRow=refreshed.value("rows").toList()[1].toMap();
        QVERIFY(act.isArrl10PeriodRowCurrent(refreshedRow,refreshed));
        db.close(); QVERIFY(db.open(dir.filePath("log.sqlite")));
        QVERIFY(!act.isArrl10PeriodRowCurrent(refreshedRow,refreshed));
    }

    void arrl10AdifAdapterKeepsUnreviewedDataConservative()
    {
        using namespace decolog::core::contestrules;
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","ARRL-10"}}).isEmpty());
        AdifRecord input{{"CALL","W1AW"},{"QSO_DATE","20261212"},{"TIME_ON","120000"},{"BAND","10m"},
                         {"FREQ","28.025"},{"MODE","CW"},{"RST_RCVD","599"},{"SRX_STRING","CT"},{"DXCC","291"}};
        act.applyTo(input); const auto inserted=db.insertQso(input,"fixture",{},true,0,false); QVERIFY(inserted.id>0);
        QString error; const auto stored=db.recordChecked(inserted.id,&error); QVERIFY2(stored.has_value(),qPrintable(error));
        auto c=arrl10ContactFromAdif(*stored); QCOMPARE(c.call,QString("W1AW")); QCOMPARE(c.frequencyHz,qint64(28025000));
        QCOMPARE(c.exchange,QString("CT")); QCOMPARE(c.signalReport,QString("599")); QCOMPARE(c.dxcc,291);
        QVERIFY(!c.locationReviewed && !c.dxccVerified && c.contestCallIdentity.isEmpty());
        QCOMPARE(arrl10EvaluateContact(c).status,Arrl10Status::Review);
        c.origin=Arrl10Origin::UnitedStates; c.locationReviewed=true; c.contestCallIdentity="W1AW";
        QCOMPARE(arrl10EvaluateContact(c).status,Arrl10Status::Usable);
        QSqlQuery q(db.connection()); q.prepare("UPDATE qso SET adif_extra=json_set(adif_extra,'$.FREQ','28.2999999') WHERE id=?"); q.addBindValue(inserted.id); QVERIFY(q.exec());
        const auto overridden=db.recordChecked(inserted.id,&error); QVERIFY2(overridden.has_value(),qPrintable(error));
        auto invalid=arrl10ContactFromAdif(*overridden); QVERIFY(invalid.frequencyInvalid);
        invalid.origin=Arrl10Origin::UnitedStates; invalid.locationReviewed=true;
        const auto decision=arrl10EvaluateContact(invalid); QCOMPARE(decision.status,Arrl10Status::Review); QCOMPARE(decision.reason,QString("invalid_frequency"));
        QVERIFY(!act.editionRules().value("valid").toBool());
    }

    void unknownCqContestDoesNotOfferVerifiedExport()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-VHF"}}).isEmpty());
        QVERIFY(!act.editionRules().value("valid").toBool());
        const auto now=QDateTime::currentDateTimeUtc();
        AdifRecord record{{"CALL","K1ABC"},{"QSO_DATE",now.toString("yyyyMMdd")},{"TIME_ON",now.toString("hhmmss")},{"BAND","20m"},{"MODE","CW"}};
        act.applyTo(record); QVERIFY(db.insertQso(record,"fixture",{},true,0,false).id>0);
        const QString path=dir.filePath("contest.log");
        const auto error=act.exportCabrillo(QUrl::fromLocalFile(path),{{"callsign","K1XYZ"}});
        QVERIFY(!error.isEmpty()); QVERIFY(!QFileInfo::exists(path)); QCOMPARE(db.qsoCount(),qint64(1));
    }
    void partitionPreviewRejectsReplacementBeforePublication()
    {
#ifndef Q_OS_UNIX
        QSKIP("Open-file replacement fixture requires Unix rename semantics");
#else
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("log.sqlite"), clone=dir.filePath("clone.sqlite");
        LogDatabase db; QVERIFY(db.open(path)); ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001"}}).isEmpty()); AdifRecord rec{{"CALL","K1AAA"},{"QSO_DATE","20270101"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"}};
        act.applyTo(rec); QVERIFY(db.insertQso(rec,"fixture",{},true,0,false).id>0);
        QSqlQuery q(db.connection()); QVERIFY(q.exec("PRAGMA wal_checkpoint(TRUNCATE)")); q.finish(); QVERIFY(q.exec("PRAGMA journal_mode=DELETE")); q.finish();
        q.prepare("VACUUM INTO ?"); q.addBindValue(clone); QVERIFY2(q.exec(),qPrintable(q.lastError().text())); q.finish();
        QSignalSpy finished(&act,&ActivationController::previewFinished); QVERIFY(act.startPartitionPreview());
        QVERIFY(QFile::rename(path,path+".old")); QVERIFY(QFile::rename(clone,path));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(!finished.first().first().toBool());
        QVERIFY(!act.previewResult().value("error").toString().isEmpty()); QVERIFY(act.previewResult().value("groups").toList().isEmpty());
#endif
    }
    void partitionExportRejectsSameIdentityReplacement()
    {
#ifndef Q_OS_UNIX
        QSKIP("Open-file replacement fixture requires Unix rename semantics");
#else
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("log.sqlite"), clone=dir.filePath("clone.sqlite"), output=dir.filePath("out.adi");
        LogDatabase db; QVERIFY(db.open(path)); ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001"}}).isEmpty()); AdifRecord rec{{"CALL","K1AAA"},{"QSO_DATE","20270101"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"}};
        act.applyTo(rec); QVERIFY(db.insertQso(rec,"fixture",{},true,0,false).id>0);
        QSqlQuery q(db.connection()); QVERIFY(q.exec("PRAGMA wal_checkpoint(TRUNCATE)")); q.finish(); QVERIFY(q.exec("PRAGMA journal_mode=DELETE")); q.finish();
        QSignalSpy previewed(&act,&ActivationController::previewFinished); QVERIFY(act.startPartitionPreview()); QTRY_COMPARE_WITH_TIMEOUT(previewed.size(),1,5000); QVERIFY(previewed.first().first().toBool());
        const auto groups=act.previewResult().value("groups").toList(); QCOMPARE(groups.size(),1);
        q.prepare("VACUUM INTO ?"); q.addBindValue(clone); QVERIFY2(q.exec(),qPrintable(q.lastError().text())); q.finish();
        QFile sentinel(output); QVERIFY(sentinel.open(QIODevice::WriteOnly)); QCOMPARE(sentinel.write("preserve"),qint64(8)); sentinel.close();
        QVERIFY(QFile::rename(path,path+".old")); QVERIFY(QFile::rename(clone,path));
        QSignalSpy done(&act,&ActivationController::partitionExportFinished); const bool started=act.startPartitionExport(groups.first().toMap(),QUrl::fromLocalFile(output));
        if (started) { QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,5000); QVERIFY(!done.first().first().toBool()); }
        QFile check(output); QVERIFY(check.open(QIODevice::ReadOnly)); QCOMPARE(check.readAll(),QByteArray("preserve"));
#endif
    }
    void partitionPreviewRejectsSameIdentityReplacement()
    {
#ifndef Q_OS_UNIX
        QSKIP("Open-file replacement fixture requires Unix rename semantics");
#else
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("log.sqlite"), clone=dir.filePath("clone.sqlite");
        LogDatabase db; QVERIFY(db.open(path)); ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001"}}).isEmpty());
        AdifRecord rec{{"CALL","K1AAA"},{"QSO_DATE","20270101"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"}};
        act.applyTo(rec); QVERIFY(db.insertQso(rec,"fixture",{},true,0,false).id>0);
        QSqlQuery q(db.connection()); QVERIFY(q.exec("PRAGMA wal_checkpoint(TRUNCATE)")); q.finish(); QVERIFY(q.exec("PRAGMA journal_mode=DELETE")); q.finish();
        q.prepare("VACUUM INTO ?"); q.addBindValue(clone); QVERIFY2(q.exec(),qPrintable(q.lastError().text())); q.finish();
        { LogDatabase copy; QVERIFY(copy.open(clone)); QCOMPARE(copy.identity(),db.identity()); rec.set("CALL","K1BBB"); QVERIFY(copy.insertQso(rec,"fixture",{},true,0,false).id>0); }
        QVERIFY(QFile::rename(path,path+".old")); QVERIFY(QFile::rename(clone,path));
        QVERIFY2(!act.partitionPreview().value("error").toString().isEmpty(),"synchronous preview accepted a replaced log path");
        QSignalSpy finished(&act,&ActivationController::previewFinished); const bool started=act.startPartitionPreview();
        if (started) { QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(!finished.first().first().toBool()); }
        else QVERIFY(!act.previewResult().value("error").toString().isEmpty());
#endif
    }
    void sessionExportProtectsLogSidecar_data()
    {
        QTest::addColumn<bool>("cabrillo");
        QTest::newRow("ADIF") << false;
        QTest::newRow("Cabrillo") << true;
    }
    void sessionExportProtectsLogSidecar()
    {
        QFETCH(bool, cabrillo);
        QTemporaryDir dir; QVERIFY(dir.isValid());
        LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db = &db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind", "pota"}, {"reference", "IT-0001"}}).isEmpty());
        AdifRecord qso{{"CALL", "K1ABC"}, {"QSO_DATE", "20261124"}, {"TIME_ON", "1200"}, {"BAND", "20m"}, {"MODE", "CW"}};
        act.applyTo(qso); QVERIFY(db.insertQso(qso, "fixture", {}, true, 0, false).id > 0);
        const auto exportTo = [&](const QString& path) {
            return cabrillo ? act.exportCabrillo(QUrl::fromLocalFile(path), {{"contest", "TEST"}, {"callsign", "K1ABC"}})
                            : act.exportAdif(QUrl::fromLocalFile(path));
        };
        const QString normal = dir.filePath("normal.out");
        QVERIFY2(exportTo(normal).isEmpty(), "Ordinary session export failed");
        QVERIFY(QFileInfo(normal).size() > 0);
        QVERIFY(!exportTo(dir.filePath("log.sqlite")).isEmpty());
#ifdef Q_OS_UNIX
        const QString alias = dir.filePath("database-alias");
        QVERIFY(QFile::link(dir.filePath("log.sqlite"), alias));
        QVERIFY(!exportTo(alias).isEmpty());
#endif
        const QString sidecar = dir.filePath("log.sqlite-journal");
        QVERIFY(!QFile::exists(sidecar));
        QVERIFY(!exportTo(sidecar).isEmpty());
        QVERIFY(!QFile::exists(sidecar));
        QCOMPARE(db.qsoCount(), qint64(1));
    }

    void arrl10ExportChecksReviewedPeriod()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","ARRL-10"}}).isEmpty());
        AdifRecord r{{"CALL","K1ABC"},{"QSO_DATE","20201214"},{"TIME_ON","000000"},{"BAND","10m"},{"MODE","CW"},
                     {"FREQ","28.025"},{"RST_SENT","599"},{"RST_RCVD","599"},{"STX_STRING","001"},{"SRX_STRING","CA"}};
        act.applyTo(r); const auto entry=db.insertQso(r,"fixture",{},true,0,false); QVERIFY(entry.id>0);
        const QString path=dir.filePath("contest.cbr");
        QVariantMap header{{"callsign","K1XYZ"},{"contest","ARRL-10"},{"arrl10ProvisionalExport",true},{"arrl10ReviewSnapshot",act.arrl10ExportSnapshot()},
                           {"arrl10ContestStart","2020-12-12T00:00:00Z"}};
        const QString outside=act.exportCabrillo(QUrl::fromLocalFile(path),header);
        QVERIFY2(outside.contains("contest period"),qPrintable(outside)); QVERIFY(!QFile::exists(path));
        header.insert("arrl10ContestStart","2020-12-14T00:00:00Z");
        QVERIFY(act.exportCabrillo(QUrl::fromLocalFile(path),header).isEmpty());
        header.insert("arrl10ContestStart","2020-12-14T00:00:00");
        QVERIFY(!act.exportCabrillo(QUrl::fromLocalFile(path),header).isEmpty());
    }
    void arrl10ExportOnlyUncertainQsoExplainsReview()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","ARRL-10"}}).isEmpty());
        AdifRecord r{{"CALL","K1ABC"},{"QSO_DATE","20201212"},{"TIME_ON","120000"},{"BAND","10m"},{"MODE","CW"},
                     {"FREQ","28.025"},{"RST_SENT","599"},{"RST_RCVD","599"},{"STX_STRING","001"},{"SRX_STRING","CA"}};
        act.applyTo(r); r.set("APP_DECOLOG_ACTIVATION_REVIEW","PERIOD_UNCERTAIN"); const auto inserted=db.insertQso(r,"fixture",{},true,0,false); QVERIFY(inserted.id>0);
        QCOMPARE(act.firstArrl10UncertainQso(),inserted.id);
        const QString path=dir.filePath("contest.cbr");
        const QVariantMap header{{"callsign","K1XYZ"},{"contest","ARRL-10"},{"arrl10ProvisionalExport",true},{"arrl10ReviewSnapshot",act.arrl10ExportSnapshot()}};
        const QString error=act.exportCabrillo(QUrl::fromLocalFile(path),header);
        QVERIFY2(error.contains("session assignment") && error.contains("K1ABC"),qPrintable(error)); QVERIFY(!QFile::exists(path));
        QSqlQuery q(db.connection()); q.prepare("UPDATE qso SET adif_extra=json_remove(adif_extra,'$.APP_DECOLOG_ACTIVATION_REVIEW') WHERE id=?"); q.addBindValue(inserted.id); QVERIFY(q.exec());
        QCOMPARE(act.firstArrl10UncertainQso(),qint64(0));
    }
    void arrl10ExportWithoutVerifiedRuleSheetPreservesExistingFile()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","ARRL-10"}}).isEmpty());
        AdifRecord r{{"CALL","K1ABC"},{"QSO_DATE","20201212"},{"TIME_ON","120000"},{"BAND","10m"},{"MODE","CW"},
                     {"FREQ","28.025"},{"RST_SENT","599"},{"RST_RCVD","599"},{"STX_STRING","001"},{"SRX_STRING","CA"}};
        act.applyTo(r); const auto entry=db.insertQso(r,"fixture",{},true,0,false); QVERIFY(entry.id>0);
        const QString path=dir.filePath("contest.log"); { QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write("original"),qint64(8)); }
        QSqlQuery q(db.connection()); q.prepare("UPDATE qso SET rst_rcvd='' WHERE id=?"); q.addBindValue(entry.id); QVERIFY(q.exec());
        const QVariantMap header{{"callsign","K1XYZ"},{"contest","ARRL-10"},{"categoryMode","CW"}};
        QVERIFY(!act.exportCabrillo(QUrl::fromLocalFile(path),header).isEmpty());
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(),QByteArray("original")); file.close();
        q.prepare("UPDATE qso SET rst_rcvd='599' WHERE id=?"); q.addBindValue(entry.id); QVERIFY(q.exec());
        const QString error=act.exportCabrillo(QUrl::fromLocalFile(path),header); QVERIFY(!error.isEmpty());
        QVERIFY(error.contains("verified rule sheet"));
        QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(),QByteArray("original")); file.close();
        QVariantMap misleading=header; misleading.insert("contest","CQ-WW-CW");
        const QString mismatch=act.exportCabrillo(QUrl::fromLocalFile(path),misleading);
        QVERIFY2(mismatch.contains("differs from the active session"),qPrintable(mismatch));
        QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(),QByteArray("original")); file.close();
        QVariantMap reviewed=header; reviewed.insert("arrl10ProvisionalExport",true); reviewed.insert("arrl10ReviewSnapshot",act.arrl10ExportSnapshot());
        reviewed.insert("arrl10ContestStart","2020-12-12T00:00:00Z");
        const QString provisional=act.exportCabrillo(QUrl::fromLocalFile(path),reviewed);
        QVERIFY2(provisional.isEmpty(),qPrintable(provisional));
        QVERIFY(file.open(QIODevice::ReadOnly)); const QByteArray prior=file.readAll(); QVERIFY(prior.contains("CONTEST: ARRL-10")); file.close();
        AdifRecord uncertain=r; uncertain.set("CALL","K1BBB"); uncertain.set("APP_DECOLOG_ACTIVATION_REVIEW","PERIOD_UNCERTAIN");
        const auto unverified=db.insertQso(uncertain,"fixture",{},true,0,false); QVERIFY(unverified.id>0);
        reviewed.insert("arrl10ReviewSnapshot",act.arrl10ExportSnapshot());
        const QString uncertainError=act.exportCabrillo(QUrl::fromLocalFile(path),reviewed);
        QVERIFY2(uncertainError.contains("session assignment"),qPrintable(uncertainError));
        QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(),prior); file.close();
        q.prepare("UPDATE qso SET adif_extra=json_remove(adif_extra,'$.APP_DECOLOG_ACTIVATION_REVIEW') WHERE id=?"); q.addBindValue(unverified.id); QVERIFY(q.exec());
        reviewed.insert("arrl10ReviewSnapshot",act.arrl10ExportSnapshot());
        QVERIFY(act.exportCabrillo(QUrl::fromLocalFile(path),reviewed).isEmpty());
        LogDatabase other; QVERIFY(other.open(dir.filePath("log.sqlite")));
        QSqlQuery external(other.connection()); external.prepare("UPDATE qso SET comment='external' WHERE id=?"); external.addBindValue(entry.id); QVERIFY(external.exec());
        QVERIFY(!act.exportCabrillo(QUrl::fromLocalFile(path),reviewed).isEmpty());
        reviewed.insert("arrl10ReviewSnapshot",act.arrl10ExportSnapshot());
        QVERIFY(act.exportCabrillo(QUrl::fromLocalFile(path),reviewed).isEmpty());
        reviewed.insert("claimedScore",1); QVERIFY(!act.exportCabrillo(QUrl::fromLocalFile(path),reviewed).isEmpty());
        reviewed.insert("claimedScore",0); reviewed.insert("arrl10ProvisionalExport","true");
        QVERIFY(!act.exportCabrillo(QUrl::fromLocalFile(path),reviewed).isEmpty());
        reviewed.insert("arrl10ProvisionalExport",true);
        reviewed.insert("automaticScore",true);
        QVERIFY(!act.exportCabrillo(QUrl::fromLocalFile(path),reviewed).isEmpty());
    }
    void activeSessionExcludesUnrelatedQsosFromCountsAndExportSelection()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-1234"}}).isEmpty());
        const auto now=QDateTime::currentDateTimeUtc().addSecs(-1);
        auto record=[&](const QString& call) { return AdifRecord{{"CALL",call},{"QSO_DATE",now.toString("yyyyMMdd")},{"TIME_ON",now.toString("hhmmss")},{"BAND","20m"},{"MODE","CW"}}; };
        auto own=record("K1ABC"); act.applyTo(own);
        const auto first=db.insertQso(own,"fixture",{},true); QVERIFY(first.id>0);
        const auto other=db.insertQso(record("K2ABC"),"fixture",{},true); QVERIFY(other.id>0);
        act.refresh();
        QCOMPARE(act.qsoCount(),1); QCOMPARE(act.uniqueCalls(),1);
        QCOMPARE(act.qsoIds(),QVariantList{QVariant::fromValue(first.id)});
        QCOMPARE(act.recentQsos().size(),1);
        QCOMPARE(act.rate().value("last10").toInt(),1);
        QVERIFY(!act.isDuplicate("K2ABC","20m","CW"));
        QVERIFY(act.isDuplicate("K1ABC","20m","CW"));
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto path=dir.filePath("session.adi"); QVERIFY(act.exportAdif(QUrl::fromLocalFile(path)).isEmpty());
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); const auto exported=file.readAll();
        QVERIFY(exported.contains("K1ABC")); QVERIFY(!exported.contains("K2ABC"));
    }
    void activeSessionRateExcludesFutureContacts()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-1234"}}).isEmpty());
        auto add=[&](const QString& call, const QDateTime& when) {
            AdifRecord r{{"CALL",call},{"QSO_DATE",when.toUTC().toString("yyyyMMdd")},{"TIME_ON",when.toUTC().toString("hhmmss")},{"BAND","20m"},{"MODE","CW"}};
            act.applyTo(r); return db.insertQso(r,"fixture",{},true).id;
        };
        const auto now=QDateTime::currentDateTimeUtc();
        QVERIFY(add("K1NOW",now.addSecs(-60))>0); QVERIFY(add("K1FUT",now.addSecs(3600))>0);
        QCOMPARE(act.rate().value("last10").toInt(),1);
        QCOMPARE(act.rate().value("last60").toInt(),1);
    }
    void contestOperatingTimeUsesUnzonedUtcAcrossDst()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WPX-CW"}}).isEmpty());
        const auto now=QDateTime::currentDateTimeUtc().addSecs(2);
        auto add=[&](const QString& call,int seconds) { AdifRecord r{{"CALL",call},{"QSO_DATE",now.toString("yyyyMMdd")},{"TIME_ON",now.addSecs(seconds).toString("hhmmss")},{"BAND","20m"},{"MODE","CW"}}; act.applyTo(r); return db.insertQso(r,"fixture",{},true).id; };
        const auto a=add("K1AAA",0),b=add("K1BBB",60); QVERIFY(a>0 && b>0);
        QSqlQuery q(db.connection());
        QVERIFY(q.exec(QStringLiteral("UPDATE qso SET qso_datetime_on='2024-03-31T02:30:00' WHERE id=%1").arg(a)));
        QVERIFY(q.exec(QStringLiteral("UPDATE qso SET qso_datetime_on='2024-03-31T02:45:00Z' WHERE id=%1").arg(b)));
        act.invalidateScore(); const auto score=act.score();
        QCOMPARE(score.value("onMinutes").toInt(),15); QCOMPARE(score.value("offMinutes").toInt(),0); QCOMPARE(score.value("breaks").toInt(),0);
        // Text order differs from instant order: 03:00+02:00 precedes 01:15Z.
        QVERIFY(q.exec(QStringLiteral("UPDATE qso SET qso_datetime_on='2024-03-31T01:15:00Z' WHERE id=%1").arg(a)));
        QVERIFY(q.exec(QStringLiteral("UPDATE qso SET qso_datetime_on='2024-03-31T03:00:00+02:00' WHERE id=%1").arg(b)));
        act.invalidateScore(); const auto offsets=act.score();
        QCOMPARE(offsets.value("onMinutes").toInt(),15); QCOMPARE(offsets.value("offMinutes").toInt(),0); QCOMPARE(offsets.value("breaks").toInt(),0);
    }
    void ariDuplicateChecksCanonicalModeAliases()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","ARI-40-80"}}).isEmpty());
        const auto now=QDateTime::currentDateTimeUtc().addSecs(2);
        AdifRecord cw{{"CALL","K1AAA"},{"QSO_DATE",now.toString("yyyyMMdd")},{"TIME_ON",now.toString("hhmmss")},{"BAND","40m"},{"MODE","CW"}};
        act.applyTo(cw); QVERIFY(db.insertQso(cw,"fixture",{},true).id>0);
        QVERIFY(act.isDuplicate("K1AAA","40m","CW"));
        QVERIFY(act.isDuplicate("K1AAA","40m","CW-R"));
        QVERIFY(act.isDuplicate("K1AAA","40m","CWR"));
        QVERIFY(!act.isDuplicate("K1AAA","40m","RTTY"));
        QVERIFY(!act.isDuplicate("K1AAA","80m","CW-R"));
        AdifRecord phone{{"CALL","K1BBB"},{"QSO_DATE",now.toString("yyyyMMdd")},{"TIME_ON",now.toString("hhmmss")},{"BAND","40m"},{"MODE","SSB"}};
        act.applyTo(phone); QVERIFY(db.insertQso(phone,"fixture",{},true).id>0);
        QVERIFY(act.isDuplicate("K1BBB","40m","USB"));
        QVERIFY(act.isDuplicate("K1BBB","40m","PHONE"));
        QVERIFY(!act.isDuplicate("K1BBB","40m","CW"));
    }
    void ari4080ScoreDoesNotCountRepeatedSameMode()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","ARI-40-80"}}).isEmpty());
        const auto now=QDateTime::currentDateTimeUtc().addSecs(2);
        auto add=[&](const QString& mode,int seconds) {
            AdifRecord r{{"CALL","IK2ABC"},{"QSO_DATE",now.toString("yyyyMMdd")},{"TIME_ON",now.addSecs(seconds).toString("hhmmss")},{"BAND","40m"},{"MODE",mode},{"DXCC","248"},{"SRX_STRING","MI"}};
            act.applyTo(r); return db.insertQso(r,"fixture",{},true).id;
        };
        QVERIFY(add("CW",0)>0); QVERIFY(add("CW-R",60)>0); QVERIFY(add("SSB",120)>0);
        act.invalidateScore();
        const auto score=act.score();
        QCOMPARE(score.value("points").toInt(),4);
        QCOMPARE(score.value("multipliers").toInt(),2);
        QCOMPARE(score.value("score").toLongLong(),qint64(8));
        QCOMPARE(score.value("duplicateReview").toInt(),0);
        QCOMPARE(db.qsoCount(),qint64(3));
        AdifRecord foreign{{"CALL","DL1ABC"},{"QSO_DATE",now.toString("yyyyMMdd")},{"TIME_ON",now.addSecs(180).toString("hhmmss")},
                           {"BAND","40m"},{"MODE","CW"},{"DXCC","230"},{"SRX_STRING","RM"}};
        act.applyTo(foreign); QVERIFY(db.insertQso(foreign,"fixture",{},true).id>0);
        act.invalidateScore(); const auto reviewed=act.score();
        QCOMPARE(reviewed.value("geographyReview").toInt(),1);
        QCOMPARE(reviewed.value("points").toInt(),4);
        QCOMPARE(reviewed.value("multipliers").toInt(),2);
        QCOMPARE(db.qsoCount(),qint64(4));
    }
    void ari4080DuplicatesUseEarliestUtcInstant()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","ARI-40-80"}}).isEmpty());
        const auto now=QDateTime::currentDateTimeUtc().addSecs(2);
        auto add=[&](const QString& mode,const QString& province,int seconds) {
            AdifRecord r{{"CALL","IK2ABC"},{"QSO_DATE",now.toString("yyyyMMdd")},{"TIME_ON",now.addSecs(seconds).toString("hhmmss")},
                         {"BAND","40m"},{"MODE",mode},{"DXCC","248"},{"SRX_STRING",province}};
            act.applyTo(r); return db.insertQso(r,"fixture",{},true).id;
        };
        const auto later=add("CW","RM",0),earlier=add("CW-R","MI",60); QVERIFY(later>0 && earlier>0); QSqlQuery q(db.connection());
        QVERIFY(q.exec(QStringLiteral("UPDATE qso SET qso_datetime_on='2024-03-31T01:15:00Z' WHERE id=%1").arg(later)));
        QVERIFY(q.exec(QStringLiteral("UPDATE qso SET qso_datetime_on='2024-03-31T03:00:00+02:00' WHERE id=%1").arg(earlier)));
        act.invalidateScore(); QCOMPARE(act.score().value("points").toInt(),3);
        const auto review=act.score(); QCOMPARE(review.value("duplicateReview").toInt(),1);
        const auto rows=review.value("duplicateReviewRows").toList(); QCOMPARE(rows.size(),1);
        QCOMPARE(rows.first().toMap().value("call").toString(),QString("IK2ABC"));
        QCOMPARE(rows.first().toMap().value("firstExchange").toString(),QString("MI"));
        QCOMPARE(rows.first().toMap().value("otherExchange").toString(),QString("RM"));
        const auto page=act.duplicateReviewPage(0); QVERIFY(page.value("ok").toBool()); QCOMPARE(page.value("total").toInt(),1);
        QCOMPARE(page.value("rows").toList().first().toMap().value("firstId").toLongLong(),earlier);
        act.invalidateScore(); QVERIFY(!act.duplicateReviewPage(0,page.value("version").toString()).value("ok").toBool());
        const auto matrix=QJsonDocument::fromVariant(act.multiplierMatrix()).toJson(QJsonDocument::Compact);
        QVERIFY2(matrix.contains("\"value\":\"MI\""),matrix.constData()); QVERIFY2(!matrix.contains("\"value\":\"RM\""),matrix.constData());
    }
    void ari4080DuplicateReviewPagesAllConflicts()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","ARI-40-80"}}).isEmpty());
        const auto now=QDateTime::currentDateTimeUtc();
        for (int i=0;i<101;++i) {
            AdifRecord a{{"CALL",QStringLiteral("I%1ABC").arg(i)},{"QSO_DATE",now.toString("yyyyMMdd")},{"TIME_ON","1200"},
                         {"BAND","40m"},{"MODE","CW"},{"DXCC","248"},{"SRX_STRING","MI"}};
            act.applyTo(a); AdifRecord b=a; b.set("TIME_ON","1201"); b.set("MODE","CW-R"); b.set("SRX_STRING","RM");
            QVERIFY(db.insertQso(a,"fixture",{},true,0,false).id>0); QVERIFY(db.insertQso(b,"fixture",{},true,0,false).id>0);
        }
        act.invalidateScore(); QCOMPARE(act.score().value("duplicateReview").toInt(),101);
        const auto first=act.duplicateReviewPage(0); QVERIFY(first.value("ok").toBool()); QCOMPARE(first.value("rows").toList().size(),100); QVERIFY(first.value("hasMore").toBool());
        const auto second=act.duplicateReviewPage(100,first.value("version").toString()); QVERIFY(second.value("ok").toBool());
        QCOMPARE(second.value("rows").toList().size(),1); QCOMPARE(second.value("total").toInt(),101); QVERIFY(!second.value("hasMore").toBool());
    }
    void contestScoreRefreshesAfterExternalLogEdit()
    {
        QTemporaryDir temp; QVERIFY(temp.isValid()); LogDatabase db,other; const QString path=temp.filePath("log.sqlite"); QVERIFY(db.open(path)); QVERIFY(other.open(path));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx)); QVERIFY(act.start({{"kind","contest"},{"contestId","ARI-40-80"}}).isEmpty());
        const auto now=QDateTime::currentDateTimeUtc();
        AdifRecord a{{"CALL","IK2ABC"},{"QSO_DATE",now.toString("yyyyMMdd")},{"TIME_ON","1200"},{"BAND","40m"},{"MODE","CW"},{"DXCC","248"},{"SRX_STRING","MI"}};
        act.applyTo(a); AdifRecord b=a; b.set("TIME_ON","1201"); b.set("MODE","CW-R");
        QVERIFY(db.insertQso(a,"fixture",{},true,0,false).id>0); const auto second=db.insertQso(b,"fixture",{},true,0,false); QVERIFY(second.id>0);
        act.invalidateScore(); QCOMPARE(act.score().value("duplicateReview").toInt(),0); const auto page=act.duplicateReviewPage(0);
        const QString wrongContest=temp.filePath("wrong-contest.cbr");
        QVERIFY(!act.exportCabrillo(QUrl::fromLocalFile(wrongContest),{{"callsign","IK2XYZ"},{"contest","CQ-WW-CW"},{"automaticScore",true}}).isEmpty());
        QVERIFY(!QFileInfo::exists(wrongContest));
        QVERIFY(db.connection().transaction());
        const QString nestedFile=temp.filePath("nested.cbr");
        QVERIFY(!act.exportCabrillo(QUrl::fromLocalFile(nestedFile),{{"callsign","IK2XYZ"},{"automaticScore",true}}).isEmpty());
        QVERIFY(!QFileInfo::exists(nestedFile)); QVERIFY(db.connection().rollback());
        const QString goodFile=temp.filePath("good.cbr");
        QVERIFY(act.exportCabrillo(QUrl::fromLocalFile(goodFile),{{"callsign","IK2XYZ"},{"claimedScore",999},{"automaticScore",true}}).isEmpty());
        QFile good(goodFile); QVERIFY(good.open(QIODevice::ReadOnly)); QVERIFY(good.readAll().contains("CLAIMED-SCORE: 3"));
        QSignalSpy updates(&act,&ActivationController::changed);
        auto changed=other.record(second.id); QVERIFY(changed); changed->set("SRX_STRING","RM"); QVERIFY(other.updateQso(second.id,*changed).status==InsertResult::Status::Inserted);
        QTRY_VERIFY_WITH_TIMEOUT(updates.count()>0,4000);
        QCOMPARE(act.score().value("duplicateReview").toInt(),1);
        QVERIFY(!act.duplicateReviewPage(0,page.value("version").toString()).value("ok").toBool());
        const QString file=temp.filePath("contest.cbr");
        QVERIFY(act.exportCabrillo(QUrl::fromLocalFile(file),{{"callsign","IK2XYZ"},{"claimedScore",3},{"automaticScore",true}}).isEmpty());
        QFile exported(file); QVERIFY(exported.open(QIODevice::ReadOnly)); QVERIFY(!exported.readAll().contains("CLAIMED-SCORE: 3"));
    }
    void contestScoreRefreshesAfterSameConnectionEdit()
    {
        QTemporaryDir temp; LogDatabase db; QVERIFY(db.open(temp.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","ARI-40-80"}}).isEmpty());
        const auto now=QDateTime::currentDateTimeUtc();
        AdifRecord a{{"CALL","IK2ABC"},{"QSO_DATE",now.toString("yyyyMMdd")},{"TIME_ON","1200"},{"BAND","40m"},{"MODE","CW"},{"DXCC","248"},{"SRX_STRING","MI"}};
        act.applyTo(a); AdifRecord b=a; b.set("TIME_ON","1201");
        QVERIFY(db.insertQso(a,"fixture",{},true,0,false).id>0); const auto second=db.insertQso(b,"fixture",{},true,0,false); QVERIFY(second.id>0);
        QCOMPARE(act.score().value("duplicateReview").toInt(),0); const auto page=act.duplicateReviewPage(0);
        QSignalSpy updates(&act,&ActivationController::changed);
        auto changed=db.record(second.id); QVERIFY(changed); changed->set("SRX_STRING","RM");
        QVERIFY(db.updateQso(second.id,*changed).status==InsertResult::Status::Inserted);
        QTRY_VERIFY_WITH_TIMEOUT(updates.count()>0,4000);
        QCOMPARE(act.score().value("duplicateReview").toInt(),1);
        QVERIFY(!act.duplicateReviewPage(0,page.value("version").toString()).value("ok").toBool());
        changed=db.record(second.id); QVERIFY(changed); changed->set("SRX_STRING","MI");
        QVERIFY(db.updateQso(second.id,*changed).status==InsertResult::Status::Inserted);
        QCOMPARE(act.score().value("duplicateReview").toInt(),0);
    }
    void contestCabrilloRejectsConcurrentWrite()
    {
        for (const bool automatic : {false,true}) {
            QTemporaryDir temp; LogDatabase db, other; const QString path=temp.filePath("log.sqlite"); QVERIFY(db.open(path)); QVERIFY(other.open(path));
            qint64 secondId=0; bool injected=false;
            ActivationController::Context ctx; ctx.db=&db;
            ctx.stationCall=[&] { auto record=other.record(secondId); if (record) { record->set("SRX_STRING","RM"); injected=other.updateQso(secondId,*record).status==InsertResult::Status::Inserted; } return QStringLiteral("IK2XYZ"); };
            ActivationController act(std::move(ctx)); QVERIFY(act.start({{"kind","contest"},{"contestId","ARI-40-80"}}).isEmpty());
            const auto now=QDateTime::currentDateTimeUtc();
            AdifRecord a{{"CALL","IK2ABC"},{"QSO_DATE",now.toString("yyyyMMdd")},{"TIME_ON","1200"},{"BAND","40m"},{"MODE","CW"},{"DXCC","248"},{"SRX_STRING","MI"}};
            act.applyTo(a); AdifRecord b=a; b.set("TIME_ON","1201");
            QVERIFY(db.insertQso(a,"fixture",{},true,0,false).id>0); secondId=db.insertQso(b,"fixture",{},true,0,false).id; QVERIFY(secondId>0);
            act.invalidateScore(); QCOMPARE(act.score().value("duplicateReview").toInt(),0);
            const QString out=temp.filePath("contest.cbr"); QFile old(out); QVERIFY(old.open(QIODevice::WriteOnly)); QCOMPARE(old.write("previous"),qint64(8)); old.close();
            const auto error=act.exportCabrillo(QUrl::fromLocalFile(out),{{"automaticScore",automatic},{"claimedScore",3}});
            QVERIFY(injected); QVERIFY(old.open(QIODevice::ReadOnly)); const QByteArray output=old.readAll();
            QVERIFY(!error.isEmpty()); QCOMPARE(output,QByteArray("previous")); old.close();
            const auto retry=act.exportCabrillo(QUrl::fromLocalFile(out),{{"automaticScore",automatic},{"callsign","IK2XYZ"},{"claimedScore",3}});
            QVERIFY2(retry.isEmpty(),qPrintable(retry)); QVERIFY(old.open(QIODevice::ReadOnly)); const auto retried=old.readAll();
            if (!automatic) QVERIFY(retried.contains("CLAIMED-SCORE: 3"));
            else QVERIFY(!retried.contains("CLAIMED-SCORE: 3"));
        }
    }
    void contestCabrilloRejectsSameConnectionWrite()
    {
        for (const bool automatic : {false,true}) {
            QTemporaryDir temp; LogDatabase db; QVERIFY(db.open(temp.filePath("log.sqlite")));
            bool injected=false; ActivationController::Context ctx; ctx.db=&db;
            ctx.stationCall=[&] { injected=db.setSettingChecked("export-test","changed"); return QStringLiteral("IK2XYZ"); };
            ActivationController act(std::move(ctx)); QVERIFY(act.start({{"kind","contest"},{"contestId","ARI-40-80"}}).isEmpty());
            const auto now=QDateTime::currentDateTimeUtc();
            AdifRecord a{{"CALL","IK2ABC"},{"QSO_DATE",now.toString("yyyyMMdd")},{"TIME_ON","1200"},{"BAND","40m"},{"MODE","CW"},{"DXCC","248"},{"SRX_STRING","MI"}};
            act.applyTo(a); QVERIFY(db.insertQso(a,"fixture",{},true,0,false).id>0);
            const QString out=temp.filePath("contest.cbr"); QFile old(out); QVERIFY(old.open(QIODevice::WriteOnly)); QCOMPARE(old.write("previous"),qint64(8)); old.close();
            const auto error=act.exportCabrillo(QUrl::fromLocalFile(out),{{"automaticScore",automatic},{"claimedScore",3}});
            QVERIFY(injected); QVERIFY(!error.isEmpty()); QVERIFY(old.open(QIODevice::ReadOnly)); QCOMPARE(old.readAll(),QByteArray("previous"));
            QVERIFY(db.setting("export-test").isEmpty());
            QVERIFY(act.exportCabrillo(QUrl::fromLocalFile(out),{{"automaticScore",automatic},{"callsign","IK2XYZ"}}).isEmpty());
        }
    }
    void explicitlyAssignedOlderContactAppearsInTrackedSession()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-1234"}}).isEmpty());
        AdifRecord record{{"CALL","K1OLD"},{"QSO_DATE","20200101"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"}};
        act.applyTo(record); const auto inserted=db.insertQso(record,"fixture",{},true); QVERIFY(inserted.id>0);
        act.refresh(); QCOMPARE(act.qsoCount(),1); QCOMPARE(act.qsoIds().size(),1);
        QCOMPARE(act.qsoIds().first().toLongLong(),inserted.id);
        QCOMPARE(act.partitionPreview().value("reportedCount").toInt(),1);
        QCOMPARE(act.recentQsos().size(),1); QVERIFY(act.isDuplicate("K1OLD","20m","CW"));
        QCOMPARE(act.rate().value("last10").toInt(),0);
    }
    void benchmarkClosedRunHistory()
    {
        if (!qEnvironmentVariableIsSet("DECOLOG_BENCH_ACTIVATION_HISTORY")) QSKIP("Opt-in synthetic benchmark");
        LogDatabase db; QVERIFY(db.open(":memory:")); QVERIFY(db.connection().transaction()); QSqlQuery run(db.connection()),event(db.connection());
        QVERIFY(run.prepare("INSERT INTO activation_run(uuid,started_at,ended_at,initial_json,last_json) VALUES(?,'2026-11-01T11:00:00Z','2026-11-01T13:00:00Z','{}','{}')"));
        QVERIFY(event.prepare("INSERT INTO activation_run_change(session_uuid,changed_at,event,state_json) VALUES(?,'2026-11-01T12:00:00Z','update',?)"));
        for(int i=0;i<100;++i) { const QString uuid=QString("session-%1").arg(i,3,10,QLatin1Char('0')); run.bindValue(0,uuid); QVERIFY(run.exec());
            for(int j=0;j<1000;++j) { event.bindValue(0,uuid); event.bindValue(1,QString("{\"note\":\"%1\"}").arg(j)); QVERIFY(event.exec()); } }
        QVERIFY(db.connection().commit()); ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QElapsedTimer timer; timer.start(); const auto rows=act.closedRuns(); const qint64 listMs=timer.elapsed(); QCOMPARE(rows.size(),100);
        timer.restart(); const auto token=act.sessionReviewToken("session-000"); const qint64 tokenMs=timer.elapsed(); QVERIFY(!token.isEmpty());
        qInfo("ACTIVATION_BENCH list_ms=%lld selected_ms=%lld events=100000",static_cast<long long>(listMs),static_cast<long long>(tokenMs));
    }
    void sessionReviewSnapshotsDistinguishSummaryAndHistory()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db,other; const auto path=dir.filePath("log.sqlite"); QVERIFY(db.open(path)); QVERIFY(other.open(path));
        QSqlQuery q(other.connection()); QVERIFY(q.exec("INSERT INTO activation_run(uuid,started_at,ended_at,initial_json,last_json) VALUES('reviewed','2026-11-01T11:00:00Z','2026-11-01T13:00:00Z','{}','{}')"));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx)); const auto rows=act.closedRuns(); QCOMPARE(rows.size(),1);
        const auto listed=rows.first().toMap().value("reviewSummary").toString(); QVERIFY(!listed.isEmpty()); const auto before=act.sessionReviewTokens("reviewed"); QCOMPARE(before.value("summary").toString(),listed); QVERIFY(!before.value("token").toString().isEmpty());
        QVERIFY(q.exec("INSERT INTO activation_run_change(session_uuid,changed_at,event,state_json) VALUES('reviewed','2026-11-01T12:00:00Z','update','{}')")); const auto history=act.sessionReviewTokens("reviewed");
        QCOMPARE(history.value("summary"),before.value("summary")); QVERIFY(history.value("token")!=before.value("token"));
        QVERIFY(q.exec("UPDATE activation_run SET ended_at='2026-11-01T14:00:00Z' WHERE uuid='reviewed'")); const auto changed=act.sessionReviewTokens("reviewed"); QVERIFY(changed.value("summary")!=listed);
        QVERIFY(q.exec("DELETE FROM activation_run_change WHERE session_uuid='reviewed'")); QVERIFY(q.exec("DELETE FROM activation_run WHERE uuid='reviewed'")); QVERIFY(act.sessionReviewTokens("reviewed").isEmpty());
    }
    void sessionReviewHistoryPagesAndRejectsChanges()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db,other; const auto path=dir.filePath("log.sqlite"); QVERIFY(db.open(path)); QVERIFY(other.open(path));
        QSqlQuery q(other.connection()); QVERIFY(q.exec("INSERT INTO activation_run(uuid,started_at,ended_at,initial_json,last_json) VALUES('reviewed','2026-11-01T11:00:00Z','2026-11-01T13:00:00Z','{}','{}')"));
        QVERIFY(q.prepare("INSERT INTO activation_run_change(session_uuid,changed_at,event,state_json) VALUES('reviewed','2026-11-01T12:00:00Z','update',?)"));
        for (int i=0;i<55;++i) { q.bindValue(0,QString("{\"reference\":\"IT-%1\",\"myGrid\":\"JM75\",\"stationProfileId\":2}").arg(i,4,10,QLatin1Char('0'))); QVERIFY(q.exec()); }
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx)); const auto token=act.sessionReviewToken("reviewed"); QVERIFY(!token.isEmpty());
        const auto first=act.sessionReviewHistory("reviewed",token,0); QVERIFY(first.value("error").toString().isEmpty()); const auto rows=first.value("rows").toList(); QCOMPARE(rows.size(),50); QVERIFY(first.value("hasMore").toBool());
        QCOMPARE(rows.first().toMap().value("reference").toString(),QString("IT-0000")); QCOMPARE(rows.first().toMap().value("grid").toString(),QString("JM75")); QCOMPARE(rows.first().toMap().value("profileId").toLongLong(),qint64(2));
        const auto second=act.sessionReviewHistory("reviewed",token,rows.last().toMap().value("id").toLongLong()); QCOMPARE(second.value("rows").toList().size(),5); QVERIFY(!second.value("hasMore").toBool());
        QVERIFY(q.exec("UPDATE activation_run SET ended_at='2026-11-01T14:00:00Z' WHERE uuid='reviewed'")); const auto stale=act.sessionReviewHistory("reviewed",token,0); QVERIFY(!stale.value("error").toString().isEmpty()); QVERIFY(stale.value("rows").toList().isEmpty());
    }
    void selectedContestFindingsAreReadOnlyAndBoundToLog()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const QByteArray a="Contest: 2024 CQ WORLD WIDE CW DX CONTEST\nCall: K1ABC\n****** Not In Log ******\n14020 CW 2024-11-23 1201 K1ABC 05 DL1AAA 14\nunknown line\n";
        const QByteArray b="Contest: 2025 CQ WORLD WIDE CW DX CONTEST\nCall: K2ABC\n****** Incorrect Call ******\n7020 CW 2025-11-22 1202 K2ABC 05 DL2BAD 14 correct DL2GOOD\n";
        QFile fa(dir.filePath("a.rpt")), fb(dir.filePath("b.rpt")); QVERIFY(fa.open(QIODevice::WriteOnly)); QCOMPARE(fa.write(a),a.size()); fa.close(); QVERIFY(fb.open(QIODevice::WriteOnly)); QCOMPARE(fb.write(b),b.size()); fb.close();
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx)); QSignalSpy done(&act,&ActivationController::contestFindingsFinished);
        auto start=[&] { return act.startContestFindings(QUrl::fromLocalFile(fa.fileName()),QUrl::fromLocalFile(fb.fileName()),"CQ-WW-CW","2024-11-23","2024-11-23","2025-11-22","2025-11-22"); };
        QVERIFY(start()); QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,5000); const auto r=done.last().at(0).toMap();
        QVERIFY2(r.value("error").toString().isEmpty(),qPrintable(r.value("error").toString())); QCOMPARE(r.value("nilA").toInt(),1); QCOMPARE(r.value("callB").toInt(),1); QCOMPARE(r.value("unknownA").toInt(),1); QCOMPARE(db.qsoCount(),qint64(0));
        QVERIFY(fa.open(QIODevice::ReadOnly)); QCOMPARE(fa.readAll(),a); fa.close(); QVERIFY(fb.open(QIODevice::ReadOnly)); QCOMPARE(fb.readAll(),b); fb.close();
        QVERIFY(start()); QVERIFY(db.open(dir.filePath("other.sqlite"))); QTRY_COMPARE_WITH_TIMEOUT(done.size(),2,5000); QVERIFY(!done.last().at(0).toMap().value("error").toString().isEmpty());
    }
    void recentContestQsoIncludesFullUtcForAudioReview()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ActivationController act(std::move(ctx)); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty());
        const auto at=QDateTime::currentDateTimeUtc().addSecs(2);
        AdifRecord contact{{"CALL","K1ABC"},{"QSO_DATE",at.toString("yyyyMMdd")},{"TIME_ON",at.toString("HHmmss")},
            {"BAND","20m"},{"MODE","CW"}}; act.applyTo(contact);
        const auto id=db.insertQso(contact,"fixture",{},true).id; QVERIFY(id>0);
        const auto recent=act.recentQsos(10); QCOMPARE(recent.size(),1);
        const auto row=recent.first().toMap(); QCOMPARE(row.value("id").toLongLong(),id);
        QCOMPARE(QDateTime::fromString(row.value("utc").toString(),Qt::ISODate).toSecsSinceEpoch(),at.toSecsSinceEpoch());
        QVERIFY(row.value("utc").toString().endsWith('Z'));
    }
    void contestGoalsRequireCurrentLoadedLogAndPersist()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx)); QSignalSpy done(&act,&ActivationController::contestGoalsFinished);
        auto request=[&](bool save,int a,int b,int ra,int rb) { return act.requestContestGoals("CQ-WW-CW","2024-11-23","2024-11-23","2025-11-22","2025-11-22",save,a,b,ra,rb); };
        QVERIFY(!request(true,5,1,0,0)); QVERIFY(request(false,0,0,0,0)); QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,5000);
        QVERIFY(done.last().at(0).toMap().value("error").toString().isEmpty());
        QVERIFY(request(true,5,1,0,0)); QTRY_COMPARE_WITH_TIMEOUT(done.size(),2,5000);
        const auto saved=done.last().at(0).toMap(); QVERIFY2(saved.value("error").toString().isEmpty(),qPrintable(saved.value("error").toString()));
        QCOMPARE(saved.value("revisionA").toInt(),1); QVERIFY(!request(true,8,2,0,0));
        QVERIFY(db.open(dir.filePath("other.sqlite"))); QVERIFY(!request(true,8,2,1,1));
        QVERIFY(db.open(dir.filePath("log.sqlite"))); QVERIFY(request(false,0,0,0,0)); QTRY_COMPARE_WITH_TIMEOUT(done.size(),3,5000);
        const auto loaded=done.last().at(0).toMap(); QCOMPARE(loaded.value("targetA").toInt(),5); QCOMPARE(loaded.value("targetB").toInt(),1);
        QVERIFY(act.requestContestGoals("CQ-WW-CW","2024-11-23","2024-11-23","2025-11-22","2025-11-22",false,0,0,1,1,true));
        QTRY_COMPARE_WITH_TIMEOUT(done.size(),4,5000); const auto removed=done.last().at(0).toMap();
        QVERIFY2(removed.value("error").toString().isEmpty(),qPrintable(removed.value("error").toString()));
        QVERIFY(removed.value("removed").toBool()); QCOMPARE(removed.value("revisionA").toInt(),0); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void contestComparisonUsesCurrentLogAndRejectsLogSwitch()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        QVERIFY(db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20241123"},{"TIME_ON","120000"},
            {"BAND","20m"},{"MODE","CW"},{"CONTEST_ID","CQ-WW-CW"}},"fixture",{},true).id>0);
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QSignalSpy done(&act,&ActivationController::contestComparisonFinished);
        QVERIFY(act.startContestComparison("CQ-WW-CW","2024-11-23","2024-11-23","2025-11-22","2025-11-22"));
        QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,5000); auto result=done.first().at(0).toMap();
        QVERIFY2(result.value("error").toString().isEmpty(),qPrintable(result.value("error").toString()));
        QCOMPARE(result.value("totalA").toInt(),1); QCOMPARE(result.value("totalB").toInt(),0);
        QVERIFY(act.startContestComparison("CQ-WW-CW","2024-11-23","2024-11-23","2025-11-22","2025-11-22"));
        QVERIFY(db.open(dir.filePath("other.sqlite"))); QTRY_COMPARE_WITH_TIMEOUT(done.size(),2,5000);
        QVERIFY(!done.last().at(0).toMap().value("error").toString().isEmpty());
    }
    void contestReportCandidateSearchIsReadOnlyAndBoundToLog()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto inserted=db.insertQso(AdifRecord{{"CALL","DL1ABC"},{"QSO_DATE","20241123"},{"TIME_ON","120145"},
          {"BAND","20m"},{"MODE","CW"},{"STATION_CALLSIGN","K1ABC"}},"fixture",{},true); QVERIFY(inserted.id>0);
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QSignalSpy done(&act,&ActivationController::contestReportCandidatesFinished);
        QVariantMap row{{"call","DL1ABC"},{"date","2024-11-23"},{"time","1201"},{"frequency","14020"},{"mode","CW"},{"line",4}};
        QVERIFY(act.startContestReportCandidates(row)); QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,5000);
        const auto result=done.first().at(0).toMap(); QVERIFY2(result.value("error").toString().isEmpty(),qPrintable(result.value("error").toString()));
        const auto matches=result.value("candidates").toList(); QCOMPARE(matches.size(),1); QCOMPARE(matches.first().toMap().value("id").toLongLong(),inserted.id);
        QCOMPARE(matches.first().toMap().value("stationCall").toString(),QString("K1ABC"));
        const auto candidate=matches.first().toMap();
        QVERIFY(act.isContestReportCandidateCurrent(candidate.value("id").toLongLong(),candidate.value("uuid").toString(),candidate.value("revision").toInt()));
        auto changed=*db.record(inserted.id); changed.set("COMMENT","later edit"); QCOMPARE(db.updateQso(inserted.id,changed).status,InsertResult::Status::Inserted);
        QVERIFY(!act.isContestReportCandidateCurrent(candidate.value("id").toLongLong(),candidate.value("uuid").toString(),candidate.value("revision").toInt()));
        QVERIFY(act.startContestReportCandidates(row)); QVERIFY(db.open(dir.filePath("other.sqlite"))); QTRY_COMPARE_WITH_TIMEOUT(done.size(),2,5000);
        QVERIFY(!done.last().at(0).toMap().value("error").toString().isEmpty()); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void contestReportCorrectedCandidateIsMarkedAndGuarded()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto inserted=db.insertQso(AdifRecord{{"CALL","DL1GOOD"},{"QSO_DATE","20241123"},{"TIME_ON","120145"},
          {"BAND","20m"},{"MODE","CW"}},"fixture",{},true); QVERIFY(inserted.id>0);
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QSignalSpy done(&act,&ActivationController::contestReportCandidatesFinished);
        QVariantMap row{{"kind","incorrect_call"},{"call","DL1BAD"},{"correction","DL1GOOD"},
          {"date","2024-11-23"},{"time","1201"},{"frequency","14020"},{"mode","CW"},{"line",4}};
        QVERIFY(act.startContestReportCandidates(row)); QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,5000);
        const auto result=done.first().at(0).toMap(); QVERIFY(result.value("error").toString().isEmpty());
        const auto matches=result.value("candidates").toList(); QCOMPARE(matches.size(),1);
        const auto candidate=matches.first().toMap(); QCOMPARE(candidate.value("matchBasis").toString(),QString("corrected"));
        QCOMPARE(candidate.value("call").toString(),QString("DL1GOOD"));
        QVERIFY(act.isContestReportCandidateCurrent(candidate.value("id").toLongLong(),candidate.value("uuid").toString(),candidate.value("revision").toInt()));
        QCOMPARE(db.qsoCount(),qint64(1));
    }
    void archiveDoesNotRecreateRemovedDatabase()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("active.sqlite"), moved=dir.filePath("moved.sqlite");
        const QString reportPath=dir.filePath("report.rpt"); QFile report(reportPath); QVERIFY(report.open(QIODevice::WriteOnly));
        report.write("Contest: 2024 CQ WORLD WIDE CW DX CONTEST\nCall: K1ABC\n****** Not In Log ******\n"); report.close();
        LogDatabase db; QVERIFY(db.open(path)); { QSqlQuery q(db.connection()); QVERIFY(q.exec("PRAGMA journal_mode=DELETE")); }
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QSignalSpy preview(&act,&ActivationController::contestReportFinished); QSignalSpy saved(&act,&ActivationController::contestReportArchiveFinished);
        QVERIFY(act.startContestReportPreview(QUrl::fromLocalFile(reportPath))); QTRY_COMPARE_WITH_TIMEOUT(preview.size(),1,5000);
        if (!QFile::rename(path,moved)) QSKIP("Platform does not allow replacing an open SQLite file"); QVERIFY(act.archiveContestReportPreview()); QTRY_COMPARE_WITH_TIMEOUT(saved.size(),1,5000);
        QVERIFY(!saved.first().at(0).toBool()); QVERIFY(!QFile::exists(path));
    }
    void archiveRejectsDifferentDatabaseReplacedAtSamePath()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString first=dir.filePath("active.sqlite"), replacement=dir.filePath("replacement.sqlite"), moved=dir.filePath("original.sqlite");
        const QString reportPath=dir.filePath("report.rpt"); QFile report(reportPath); QVERIFY(report.open(QIODevice::WriteOnly));
        report.write("Contest: 2024 CQ WORLD WIDE CW DX CONTEST\nCall: K1ABC\n****** Not In Log ******\n"); report.close();
        { LogDatabase db; QVERIFY(db.open(replacement)); QSqlQuery q(db.connection()); QVERIFY(q.exec("PRAGMA journal_mode=DELETE")); }
        LogDatabase db; QVERIFY(db.open(first)); { QSqlQuery q(db.connection()); QVERIFY(q.exec("PRAGMA journal_mode=DELETE")); }
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QSignalSpy preview(&act,&ActivationController::contestReportFinished); QSignalSpy saved(&act,&ActivationController::contestReportArchiveFinished);
        QVERIFY(act.startContestReportPreview(QUrl::fromLocalFile(reportPath))); QTRY_COMPARE_WITH_TIMEOUT(preview.size(),1,5000);
        if (!QFile::rename(first,moved)) QSKIP("Platform does not allow replacing an open SQLite file"); QVERIFY(QFile::rename(replacement,first));
        QVERIFY(act.archiveContestReportPreview()); QTRY_COMPARE_WITH_TIMEOUT(saved.size(),1,5000);
        QVERIFY(!saved.first().at(0).toBool()); LogDatabase verify; QVERIFY(verify.open(first)); QVERIFY(verify.contestReports().isEmpty());
    }
    void archivedContestReportExportIsExactAndProtectsLog()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("log.sqlite");
        const QByteArray bytes="Contest: 2024 CQ WORLD WIDE CW DX CONTEST\r\nCall: K1ABC\r\n****** Not In Log ******\r\nunknown\r\n";
        LogDatabase db; QVERIFY(db.open(path)); QString error; const qint64 id=db.archiveContestReport(bytes,"file.rpt",&error); QVERIFY(id>0);
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QSignalSpy history(&act,&ActivationController::contestReportHistoryFinished); QSignalSpy exported(&act,&ActivationController::contestReportExportFinished);
        QVERIFY(act.startContestReportHistory()); QTRY_COMPARE_WITH_TIMEOUT(history.size(),1,5000);
        const auto row=history.first().at(0).toMap().value("reports").toList().first().toMap(); const auto sha=row.value("sha256").toString();
        QVERIFY(!act.startContestReportExport(id,sha,QUrl::fromLocalFile(path)));
        QVERIFY(!act.startContestReportExport(id,sha,QUrl::fromLocalFile(path+"-wal")));
        const QString alias=dir.filePath("alias.sqlite");
#ifdef Q_OS_WIN
        const QString aliasNative=QDir::toNativeSeparators(alias), pathNative=QDir::toNativeSeparators(path);
        QVERIFY(CreateHardLinkW(reinterpret_cast<LPCWSTR>(aliasNative.utf16()),reinterpret_cast<LPCWSTR>(pathNative.utf16()),nullptr));
#else
        QVERIFY(QFile::link(path,alias));
#endif
        QVERIFY(!act.startContestReportExport(id,sha,QUrl::fromLocalFile(alias)));
        QVERIFY(!act.startContestReportExport(id,QStringLiteral("wrong"),QUrl::fromLocalFile(dir.filePath("wrong.rpt"))));
        const QString output=dir.filePath("copy.rpt"); QVERIFY(act.startContestReportExport(id,sha,QUrl::fromLocalFile(output)));
        QTRY_COMPARE_WITH_TIMEOUT(exported.size(),1,5000); QVERIFY2(exported.first().at(0).toBool(),qPrintable(exported.first().at(1).toString()));
        QFile copy(output); QVERIFY(copy.open(QIODevice::ReadOnly)); QCOMPARE(copy.readAll(),bytes);
        QCOMPARE(db.contestReportBytes(id),bytes); QCOMPARE(db.qsoCount(),qint64(0));
        QSqlQuery corrupt(db.connection()); corrupt.prepare("UPDATE contest_report_archive SET original=? WHERE id=?");
        corrupt.addBindValue(QByteArray("changed")); corrupt.addBindValue(id); QVERIFY(corrupt.exec());
        const QString guarded=dir.filePath("existing.rpt"); QFile existing(guarded); QVERIFY(existing.open(QIODevice::WriteOnly)); existing.write("keep"); existing.close();
        QVERIFY(act.startContestReportExport(id,sha,QUrl::fromLocalFile(guarded))); QTRY_COMPARE_WITH_TIMEOUT(exported.size(),2,5000);
        QVERIFY(!exported.last().at(0).toBool()); QVERIFY(existing.open(QIODevice::ReadOnly)); QCOMPARE(existing.readAll(),QByteArray("keep"));
    }
    void archivedContestReportHistoryReopensAndChecksIdentity()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString log=dir.filePath("log.sqlite");
        const QByteArray bytes="Contest: 2024 CQ WORLD WIDE CW DX CONTEST\nCall: K1ABC\n****** Not In Log ******\n"
            "14020 CW 2024-11-23 1201 K1ABC 05 DL1ABC 14\nunknown line\n";
        LogDatabase db; QVERIFY(db.open(log)); QString error; const qint64 id=db.archiveContestReport(bytes,"source.rpt",&error); QVERIFY2(id>0,qPrintable(error));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QSignalSpy history(&act,&ActivationController::contestReportHistoryFinished);
        QSignalSpy preview(&act,&ActivationController::contestReportFinished);
        QVERIFY(act.startContestReportHistory()); QTRY_COMPARE_WITH_TIMEOUT(history.size(),1,5000);
        const auto list=history.first().at(0).toMap().value("reports").toList(); QCOMPARE(list.size(),1);
        const auto row=list.first().toMap(); QCOMPARE(row.value("id").toLongLong(),id);
        QVERIFY(!act.startArchivedContestReportPreview(id,QStringLiteral("wrong")));
        QVERIFY(act.startArchivedContestReportPreview(id,row.value("sha256").toString())); QTRY_COMPARE_WITH_TIMEOUT(preview.size(),1,5000);
        const auto result=preview.first().at(0).toMap(); QVERIFY2(result.value("error").toString().isEmpty(),qPrintable(result.value("error").toString()));
        QCOMPARE(result.value("total").toInt(),1); QCOMPARE(result.value("unknownTotal").toInt(),1);
        QCOMPARE(db.contestReportBytes(id),bytes); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void archivedContestReportHistoryPagesWithoutLosingRows()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("paged.sqlite")));
        QVERIFY(db.connection().transaction()); QSqlQuery q(db.connection());
        q.prepare("INSERT INTO contest_report_archive(sha256,filename,contest,own_call,original,imported_at) VALUES(?,?,?,?,?,?)");
        for (int i=1;i<=101;++i) { q.bindValue(0,QString::number(i)); q.bindValue(1,"report.rpt"); q.bindValue(2,"contest"); q.bindValue(3,"K1ABC"); q.bindValue(4,QByteArray("fixture")); q.bindValue(5,"2026-01-01"); QVERIFY(q.exec()); }
        QVERIFY(db.connection().commit()); ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QSignalSpy done(&act,&ActivationController::contestReportHistoryFinished); QVERIFY(act.startContestReportHistory()); QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,5000);
        const auto first=done.last().at(0).toMap(); const auto rows=first.value("reports").toList(); QCOMPARE(rows.size(),100); QVERIFY(first.value("hasMore").toBool());
        const qint64 cursor=rows.last().toMap().value("id").toLongLong(); QVERIFY(act.startContestReportHistory(cursor)); QTRY_COMPARE_WITH_TIMEOUT(done.size(),2,5000);
        const auto second=done.last().at(0).toMap(); QCOMPARE(second.value("reports").toList().size(),1); QVERIFY(!second.value("hasMore").toBool());
        QVERIFY(!act.startArchivedContestReportPreview(rows.first().toMap().value("id").toLongLong(),rows.first().toMap().value("sha256").toString()));
    }
    void archivedContestReportHistoryRejectsLogSwitchAndCorruption()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("first.sqlite");
        const QByteArray bytes="Contest: 2024 CQ WORLD WIDE CW DX CONTEST\nCall: K1ABC\n****** Not In Log ******\n";
        LogDatabase db; QVERIFY(db.open(path)); QString error; const qint64 id=db.archiveContestReport(bytes,"report.rpt",&error); QVERIFY(id>0);
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QSignalSpy history(&act,&ActivationController::contestReportHistoryFinished); QSignalSpy preview(&act,&ActivationController::contestReportFinished);
        QVERIFY(act.startContestReportHistory()); QVERIFY(db.open(dir.filePath("second.sqlite"))); QTRY_COMPARE_WITH_TIMEOUT(history.size(),1,5000);
        QVERIFY(!history.last().at(0).toMap().value("error").toString().isEmpty());
        QVERIFY(db.open(path)); QVERIFY(act.startContestReportHistory()); QTRY_COMPARE_WITH_TIMEOUT(history.size(),2,5000);
        const auto row=history.last().at(0).toMap().value("reports").toList().first().toMap();
        QSqlQuery q(db.connection()); q.prepare("UPDATE contest_report_archive SET original=? WHERE id=?"); q.addBindValue(QByteArray("tampered")); q.addBindValue(id); QVERIFY(q.exec());
        QVERIFY(act.startArchivedContestReportPreview(id,row.value("sha256").toString())); QTRY_COMPARE_WITH_TIMEOUT(preview.size(),1,5000);
        QVERIFY(preview.last().at(0).toMap().value("error").toString().contains("damaged")); QCOMPARE(db.qsoCount(),qint64(0));
    }
    void archiveContestReportUsesReviewedSnapshotAndRejectsLogChange()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString filePath=dir.filePath("report.rpt");
        const QByteArray original="Contest: 2024 CQ WORLD WIDE CW DX CONTEST\nCall: K1ABC\n****** Not In Log ******\nunknown row\n";
        QFile file(filePath); QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write(original),original.size()); file.close();
        LogDatabase db; QVERIFY(db.open(dir.filePath("a.sqlite"))); ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QSignalSpy preview(&act,&ActivationController::contestReportFinished);
        QSignalSpy saved(&act,&ActivationController::contestReportArchiveFinished);
        QVERIFY(act.startContestReportPreview(QUrl::fromLocalFile(filePath))); QTRY_COMPARE_WITH_TIMEOUT(preview.size(),1,5000);
        QVERIFY(file.open(QIODevice::WriteOnly|QIODevice::Truncate)); file.write("changed after preview"); file.close();
        QVERIFY(act.archiveContestReportPreview()); QTRY_COMPARE_WITH_TIMEOUT(saved.size(),1,5000);
        QVERIFY2(saved.first().at(0).toBool(),qPrintable(saved.first().at(1).toString()));
        const auto reports=db.contestReports(); QCOMPARE(reports.size(),1); QCOMPARE(db.contestReportBytes(reports.first().id),original);
        QVERIFY(file.open(QIODevice::WriteOnly|QIODevice::Truncate)); file.write(original); file.close();
        QVERIFY(act.startContestReportPreview(QUrl::fromLocalFile(filePath))); QTRY_COMPARE_WITH_TIMEOUT(preview.size(),2,5000);
        QVERIFY(db.open(dir.filePath("b.sqlite"))); QVERIFY(!act.archiveContestReportPreview()); QVERIFY(db.contestReports().isEmpty());
        QVERIFY(db.open(dir.filePath("a.sqlite"))); QVERIFY(!act.archiveContestReportPreview()); QCOMPARE(db.contestReports().size(),1);
    }
    void cqWwReportPreviewIsReadOnlyAndShowsUnknownRows()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("report.rpt");
        QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray original="Contest: 2024 CQ WORLD WIDE CW DX CONTEST\nCall: K1ABC\n"
            "****** Incorrect Call ******\n 14020 CW 2024-11-23 1201 K1ABC 05 DL1BAD 14 correct DL1GOOD\n"
            "unexpected line\n****** Summary ******\nunchanged\n";
        QCOMPARE(file.write(original),original.size()); file.close();
        LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto qso=db.insertQso(AdifRecord{{"CALL","DL1BAD"},{"QSO_DATE","20241123"},{"TIME_ON","1201"},
              {"BAND","20m"},{"MODE","CW"}},"test",{},true); QVERIFY(qso.id>0);
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QSignalSpy done(&act,&ActivationController::contestReportFinished);
        QVERIFY(act.startContestReportPreview(QUrl::fromLocalFile(path)));
        QTRY_COMPARE_WITH_TIMEOUT(done.count(),1,5000);
        const auto result=done.first().at(0).toMap(); QVERIFY2(result.value("error").toString().isEmpty(),qPrintable(result.value("error").toString()));
        QCOMPARE(result.value("total").toInt(),1); QCOMPARE(result.value("unknownTotal").toInt(),1);
        QCOMPARE(result.value("entries").toList().first().toMap().value("call").toString(),QString("DL1BAD"));
        QCOMPARE(result.value("unknown").toList().first().toMap().value("text").toString(),QString("unexpected line"));
        QCOMPARE(db.qsoCount(),qint64(1)); QCOMPARE(db.record(qso.id)->value("CALL"),QString("DL1BAD"));
        QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(),original);
    }
    void cqWwReportPreviewBoundsRowsWithoutHidingTotals()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); QFile file(dir.filePath("large.rpt")); QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("Contest: 2024 CQ WORLD WIDE CW DX CONTEST\nCall: K1ABC\n****** Not In Log ******\n");
        for (int i=0;i<501;++i) file.write("14020 CW 2024-11-23 1201 K1ABC 05 DL1ABC 14\n");
        for (int i=0;i<201;++i) file.write("unrecognised row\n");
        file.close(); ActivationController::Context ctx; ActivationController act(std::move(ctx));
        QSignalSpy done(&act,&ActivationController::contestReportFinished);
        QVERIFY(act.startContestReportPreview(QUrl::fromLocalFile(file.fileName()))); QTRY_COMPARE_WITH_TIMEOUT(done.count(),1,5000);
        const auto result=done.first().at(0).toMap(); QVERIFY(result.value("error").toString().isEmpty());
        QCOMPARE(result.value("total").toInt(),501); QCOMPARE(result.value("unknownTotal").toInt(),201);
        QCOMPARE(result.value("entries").toList().size(),500); QCOMPARE(result.value("unknown").toList().size(),200);
    }
    void recoveredQsoUsesOnlyUnambiguousJournalPeriod()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ActivationController act(std::move(ctx));
        Activation first=Activation::fromMap({{"active",true},{"kind","pota"},{"reference","IT-0001"},{"myGrid","JM75"},{"sessionUuid","run-1"}});
        Activation second=first; second.reference="IT-0002"; second.myGrid="JM76";
        const auto json=[](const Activation& a) { return QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(a.toMap())).toJson(QJsonDocument::Compact)); };
        QSqlQuery q(db.connection()); q.prepare("INSERT INTO activation_run(uuid,started_at,ended_at,initial_json,last_json) VALUES(?,?,?,?,?)");
        q.addBindValue("run-1"); q.addBindValue("2026-10-23T10:00:00.500Z"); q.addBindValue("2026-10-23T10:10:00.500Z"); q.addBindValue(json(first)); q.addBindValue(json(second)); QVERIFY(q.exec());
        auto event=[&](const QString& at, const QString& type, const Activation& state) {
            QSqlQuery e(db.connection()); e.prepare("INSERT INTO activation_run_change(session_uuid,changed_at,event,state_json) VALUES(?,?,?,?)");
            e.addBindValue("run-1"); e.addBindValue(at); e.addBindValue(type); e.addBindValue(json(state)); return e.exec(); };
        QVERIFY(event("2026-10-23T10:00:00.500Z","start",first));
        QVERIFY(event("2026-10-23T10:05:00.500Z","update",second));
        QVERIFY(event("2026-10-23T10:10:00.500Z","stop",second));
        auto record=[](const char* on, const char* off) { return AdifRecord{{"CALL","K1ABC"},{"QSO_DATE","20261023"},{"TIME_ON",QString::fromLatin1(on)},{"TIME_OFF",QString::fromLatin1(off)}}; };
        auto a=act.recoveryAssignment(record("100100","100200")); QCOMPARE(a.status, ActivationController::RecoveryAssignment::Status::Resolved);
        QCOMPARE(a.session.reference, QString("IT-0001")); QCOMPARE(a.session.myGrid, QString("JM75"));
        auto b=act.recoveryAssignment(record("100600","100700")); QCOMPARE(b.status, ActivationController::RecoveryAssignment::Status::Resolved);
        QCOMPARE(b.session.reference, QString("IT-0002")); QCOMPARE(b.session.myGrid, QString("JM76"));
        QCOMPARE(act.recoveryAssignment(record("100459","100501")).status, ActivationController::RecoveryAssignment::Status::Uncertain);
        QCOMPARE(act.recoveryAssignment(record("1004","1005")).status, ActivationController::RecoveryAssignment::Status::Uncertain);
        QCOMPARE(act.recoveryAssignment(record("bad","1002")).status, ActivationController::RecoveryAssignment::Status::Uncertain);
        QCOMPARE(act.recoveryAssignment(record("1001","")).status, ActivationController::RecoveryAssignment::Status::Uncertain);
        QCOMPARE(act.recoveryAssignment(record("101100","101200")).status, ActivationController::RecoveryAssignment::Status::None);
        QVERIFY(db.connection().transaction());
        QCOMPARE(act.recoveryAssignment(record("100100","100200")).status, ActivationController::RecoveryAssignment::Status::Resolved);
        QVERIFY(db.connection().rollback());
        AdifRecord conflicting=record("100100","100200"); conflicting.set("APP_DECOLOG_ACTIVATION_UUID","other-run");
        QCOMPARE(act.recoveryAssignment(conflicting).status, ActivationController::RecoveryAssignment::Status::Uncertain);
        QVERIFY(q.exec("INSERT INTO activation_run(uuid,started_at,ended_at,initial_json,last_json) VALUES('run-2','2026-10-23T10:01:00.000Z','2026-10-23T10:03:00.000Z','{}','{}')"));
        QCOMPARE(act.recoveryAssignment(record("100130","100200")).status, ActivationController::RecoveryAssignment::Status::Uncertain);
    }
    void activationHasStableSessionIdentity()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        ActivationController::Context ctx; ctx.db = &db;
        ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind", "pota"}, {"reference", "IT-0001"}}).isEmpty());
        QVERIFY(!act.state().value("sessionUuid").toString().isEmpty());
    }
    void trackedLifecycleIsAtomicAndLegacyStaysUntracked()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        ActivationController::Context ctx; ctx.db = &db;
        ActivationController act(std::move(ctx));
        QSqlQuery q(db.connection());
        QVERIFY(q.exec("CREATE TRIGGER reject_run BEFORE INSERT ON activation_run BEGIN SELECT RAISE(ABORT,'rejected'); END"));
        QVERIFY(!act.start({{"kind", "pota"}, {"reference", "IT-0001"}}).isEmpty());
        QVERIFY(!act.active());
        QVERIFY(q.exec("DROP TRIGGER reject_run"));
        QVERIFY(act.start({{"kind", "pota"}, {"reference", "IT-0001"}}).isEmpty());
        const QString id = act.state().value("sessionUuid").toString(); QVERIFY(!id.isEmpty());
        AdifRecord first{{"CALL", "K1ABC"}}; act.session().applyTo(first, 0);
        QCOMPARE(first.value("APP_DECOLOG_ACTIVATION_UUID"), id);
        AdifRecord external{{"APP_DECOLOG_ACTIVATION_UUID", "external"}}; act.session().applyTo(external, 0);
        QCOMPARE(external.value("APP_DECOLOG_ACTIVATION_UUID"), QString("external"));
        auto updated = act.state(); updated["reference"] = "IT-0002"; updated["sessionUuid"] = "forged";
        QVERIFY(q.exec("CREATE TRIGGER reject_change BEFORE INSERT ON activation_run_change BEGIN SELECT RAISE(ABORT,'rejected'); END"));
        QVERIFY(!act.update(updated).isEmpty()); QCOMPARE(act.state().value("reference").toString(), QString("IT-0001"));
        act.stop(); QVERIFY(act.active());
        QVERIFY(q.exec("DROP TRIGGER reject_change"));
        QVERIFY(act.update(updated).isEmpty()); QCOMPARE(act.state().value("sessionUuid").toString(), id);
        act.stop(); QVERIFY(!act.active());
        QVERIFY(q.exec("SELECT ended_at, (SELECT COUNT(*) FROM activation_run_change WHERE session_uuid=activation_run.uuid) FROM activation_run"));
        QVERIFY(q.next()); QVERIFY(!q.value(0).toString().isEmpty()); QCOMPARE(q.value(1).toInt(), 3);
        db.setSetting("activation.session", R"({"active":true,"kind":"pota","reference":"IT-0003","startedAt":"2026-11-23T10:00:00Z"})");
        ActivationController::Context legacyContext; legacyContext.db = &db;
        ActivationController legacy(std::move(legacyContext)); legacy.load(); QVERIFY(legacy.active());
        QVERIFY(legacy.state().value("sessionUuid").toString().isEmpty());
        QVERIFY(!legacy.partitionPreview().value("error").toString().isEmpty());
        AdifRecord old{{"CALL", "K1OLD"},{"QSO_DATE","20261201"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"}}; legacy.session().applyTo(old, 0);
        QVERIFY(old.value("APP_DECOLOG_ACTIVATION_UUID").isEmpty());
        QVERIFY(db.insertQso(old,"fixture",{},true).id>0); legacy.refresh();
        QCOMPARE(legacy.qsoCount(),1); QCOMPARE(legacy.qsoIds().size(),1);
        legacy.stop(); QVERIFY(!legacy.active());
        QVERIFY(q.exec("SELECT COUNT(*) FROM activation_run")); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(), 1);
    }
    void activationExportRejectsAmbiguousExtra()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001"}}).isEmpty());
        AdifRecord rec{{"CALL","K1AAA"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
        act.applyTo(rec); QVERIFY(db.insertQso(rec,"fixture",{},true,0,false).id>0); act.refresh(); QCOMPARE(act.qsoCount(),1);
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("session.adi"); QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly)); file.write("original"); file.close();
        QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra=json_set(adif_extra,'$.QSL_VIA','A','$.qsl_via','B')"));
        const QString error=act.exportAdif(QUrl::fromLocalFile(path)); QVERIFY2(error.contains("ambiguous",Qt::CaseInsensitive),qPrintable(error));
        QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(),QByteArray("original")); file.close();
        QVERIFY(q.exec("UPDATE qso SET adif_extra=json_remove(adif_extra,'$.qsl_via')"));
        QVERIFY(act.exportAdif(QUrl::fromLocalFile(path)).isEmpty()); QVERIFY(file.open(QIODevice::ReadOnly));
        const auto doc=adif::parse(file.readAll()); QCOMPARE(doc.records.size(),1); QCOMPARE(doc.records.first().value("CALL"),QString("K1AAA"));
    }

    void uncertainRecoveredContactIsExcludedUntilReviewed()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001"}}).isEmpty());
        AdifRecord qso{{"CALL","K1AAA"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
        act.session().applyTo(qso,0); qso.set("APP_DECOLOG_ACTIVATION_REVIEW","PERIOD_UNCERTAIN");
        const auto inserted=db.insertQso(qso,"fixture",{},true,0,false); QVERIFY(inserted.id>0);
        act.refresh(); QCOMPARE(act.qsoCount(),0); QVERIFY(act.qsoIds().isEmpty());
        QCOMPARE(act.property("uncertainCount").toInt(),1);
        QVERIFY(act.recentQsos().isEmpty()); QVERIFY(!act.isDuplicate("K1AAA","20m","CW"));
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString output=dir.filePath("session.adi");
        QVERIFY(!act.exportAdif(QUrl::fromLocalFile(output)).isEmpty()); QVERIFY(!QFile::exists(output));
        const auto pending=act.partitionPreview(); QCOMPARE(pending.value("reportedCount").toInt(),1); QVERIFY(pending.value("groups").toList().isEmpty());
        QCOMPARE(pending.value("uncertainPeriod").toInt(),1); const auto excluded=pending.value("excluded").toList(); QCOMPARE(excluded.size(),1); QCOMPARE(excluded.first().toMap().value("reason").toString(),QString("uncertainPeriod"));
        QCOMPARE(excluded.first().toMap().value("uuid").toString(),db.meta(inserted.id)->uuid);
        QCOMPARE(excluded.first().toMap().value("revision").toInt(),db.meta(inserted.id)->revision);
        qso.remove("APP_DECOLOG_ACTIVATION_REVIEW"); QVERIFY(db.updateQso(inserted.id,qso).status==InsertResult::Status::Inserted);
        act.refresh(); QCOMPARE(act.qsoCount(),1); QCOMPARE(act.qsoIds().size(),1);
        QCOMPARE(act.property("uncertainCount").toInt(),0);
        QVERIFY(act.exportAdif(QUrl::fromLocalFile(output)).isEmpty());
        const auto reviewed=act.partitionPreview(); QCOMPARE(reviewed.value("groups").toList().size(),1); QCOMPARE(reviewed.value("uncertainPeriod").toInt(),0);
    }
    void partitionDayUsesActualUtcForOffsetTimestamps()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ActivationController act(std::move(ctx)); QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001"}}).isEmpty());
        AdifRecord rec{{"CALL","K1AAA"},{"QSO_DATE","20270101"},{"TIME_ON","223000"},{"BAND","20m"},{"MODE","CW"}};
        act.applyTo(rec); const auto qso=db.insertQso(rec,"fixture",{},true,0,false); QVERIFY(qso.id>0);
        QSqlQuery q(db.connection()); q.prepare("UPDATE qso SET qso_datetime_on='2027-01-02T00:30:00+02:00' WHERE id=?"); q.addBindValue(qso.id); QVERIFY(q.exec());
        rec.set("CALL","K1BBB"); const auto second=db.insertQso(rec,"fixture",{},true,0,false); QVERIFY(second.id>0);
        q.prepare("UPDATE qso SET qso_datetime_on='2026-12-31T23:30:00-02:00' WHERE id=?"); q.addBindValue(second.id); QVERIFY(q.exec());
        rec.set("CALL","K1CCC"); const auto third=db.insertQso(rec,"fixture",{},true,0,false); QVERIFY(third.id>0);
        q.prepare("UPDATE qso SET qso_datetime_on='2027-01-01T00:30:00' WHERE id=?"); q.addBindValue(third.id); QVERIFY(q.exec());
        const auto preview=act.partitionPreview(); QVERIFY2(preview.value("error").toString().isEmpty(),qPrintable(preview.value("error").toString()));
        const auto groups=preview.value("groups").toList(); QCOMPARE(groups.size(),1);
        QCOMPARE(groups.first().toMap().value("day").toString(),QString("2027-01-01"));
        QCOMPARE(groups.first().toMap().value("count").toInt(),3);
        const auto firstRecord=db.record(qso.id), secondRecord=db.record(second.id), legacyRecord=db.record(third.id);
        QVERIFY(firstRecord && secondRecord && legacyRecord);
        QCOMPARE(firstRecord->value("QSO_DATE"),QString("20270101")); QCOMPARE(firstRecord->value("TIME_ON"),QString("223000"));
        QCOMPARE(secondRecord->value("QSO_DATE"),QString("20270101")); QCOMPARE(secondRecord->value("TIME_ON"),QString("013000"));
        QCOMPARE(legacyRecord->value("QSO_DATE"),QString("20270101")); QCOMPARE(legacyRecord->value("TIME_ON"),QString("003000"));
        const auto exported=adif::parse(db.exportAdif(QList<qint64>{qso.id,second.id,third.id})).records;
        QCOMPARE(exported.size(),3); QMap<QString,QString> times;
        for (const auto& entry:exported) { QCOMPARE(entry.value("QSO_DATE"),QString("20270101")); times.insert(entry.value("CALL"),entry.value("TIME_ON")); }
        QCOMPARE(times.value("K1AAA"),QString("223000")); QCOMPARE(times.value("K1BBB"),QString("013000")); QCOMPARE(times.value("K1CCC"),QString("003000"));
    }

    void partitionPreviewFindsPossiblePotaDuplicatesAcrossGroups()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001"}}).isEmpty());
        AdifRecord a{{"CALL","K1AAA"},{"QSO_DATE","20200101"},{"TIME_ON","120000"},{"BAND","40m"},{"MODE","CW"},{"OPERATOR","K1OP"}};
        act.applyTo(a); const auto one=db.insertQso(a,"fixture",{},true,0,false); QVERIFY(one.id>0);
        AdifRecord b=a; b.set("TIME_ON","130000"); b.set("BAND","20m"); b.set("OPERATOR","K2OP");
        const auto two=db.insertQso(b,"fixture",{},true,0,false); QVERIFY(two.id>0);
        const auto distinct=act.partitionPreview(); QCOMPARE(distinct.value("potaPossibleDuplicateTotal").toInt(),0);
        QSqlQuery q(db.connection()); q.prepare("UPDATE qso SET band='40m' WHERE id=?"); q.addBindValue(two.id); QVERIFY(q.exec());
        const auto review=act.partitionPreview(); QCOMPARE(review.value("groups").toList().size(),2);
        QCOMPARE(review.value("potaPossibleDuplicateTotal").toInt(),2); QCOMPARE(review.value("potaPossibleDuplicateRows").toList().size(),2);
        q.prepare("UPDATE qso SET adif_extra=json_set(adif_extra,'$.POTA_REF','US-1234') WHERE id=?"); q.addBindValue(two.id); QVERIFY(q.exec());
        QCOMPARE(act.partitionPreview().value("potaPossibleDuplicateTotal").toInt(),0);
        q.prepare("UPDATE qso SET adif_extra=json_set(json_remove(adif_extra,'$.POTA_REF'),'$.MY_POTA_REF','IT-0002@IT-25') WHERE id=?"); q.addBindValue(two.id); QVERIFY(q.exec());
        QCOMPARE(act.partitionPreview().value("potaPossibleDuplicateTotal").toInt(),0);
        q.prepare("UPDATE qso SET adif_extra=json_set(adif_extra,'$.MY_POTA_REF','IT-0001@IT-25') WHERE id=?"); q.addBindValue(two.id); QVERIFY(q.exec());
        QCOMPARE(act.partitionPreview().value("potaPossibleDuplicateTotal").toInt(),2);
        q.prepare("UPDATE qso SET mode='FT8',submode='' WHERE id=?"); q.addBindValue(one.id); QVERIFY(q.exec());
        q.prepare("UPDATE qso SET mode='MFSK',submode='FT8' WHERE id=?"); q.addBindValue(two.id); QVERIFY(q.exec());
        QCOMPARE(act.partitionPreview().value("potaPossibleDuplicateTotal").toInt(),2);
        q.prepare("UPDATE qso SET submode='FT4' WHERE id=?"); q.addBindValue(two.id); QVERIFY(q.exec());
        QCOMPARE(act.partitionPreview().value("potaPossibleDuplicateTotal").toInt(),0);
        q.prepare("UPDATE qso SET mode='CW',submode='',adif_extra=json_set(adif_extra,'$.POTA_REF',?) WHERE id=?");
        q.addBindValue("US-0001@US-NY,US-0002@US-NY"); q.addBindValue(one.id); QVERIFY(q.exec());
        q.prepare("UPDATE qso SET mode='CW',submode='',adif_extra=json_set(adif_extra,'$.POTA_REF',?) WHERE id=?");
        q.addBindValue("US-0002"); q.addBindValue(two.id); QVERIFY(q.exec());
        QCOMPARE(act.partitionPreview().value("potaPossibleDuplicateTotal").toInt(),2);
        q.prepare("UPDATE qso SET adif_extra=json_set(adif_extra,'$.POTA_REF','US-0003') WHERE id=?"); q.addBindValue(two.id); QVERIFY(q.exec());
        QCOMPARE(act.partitionPreview().value("potaPossibleDuplicateTotal").toInt(),0);
    }
    void partitionPreviewDoesNotMatchOneQsoAgainstItself()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001"}}).isEmpty());
        AdifRecord a{{"CALL","K1AAA"},{"QSO_DATE","20200101"},{"TIME_ON","120000"},{"BAND","40m"},{"MODE","CW"}};
        act.applyTo(a); const auto one=db.insertQso(a,"fixture",{},true,0,false); QVERIFY(one.id>0);
        QSqlQuery q(db.connection()); q.prepare("UPDATE qso SET adif_extra=json_set(adif_extra,'$.MY_POTA_REF','IT-0001,IT-0001@IT-25') WHERE id=?"); q.addBindValue(one.id); QVERIFY(q.exec());
        QCOMPARE(act.partitionPreview().value("potaPossibleDuplicateTotal").toInt(),0);
        a.set("TIME_ON","130000"); const auto two=db.insertQso(a,"fixture",{},true,0,false); QVERIFY(two.id>0);
        QCOMPARE(act.partitionPreview().value("potaPossibleDuplicateTotal").toInt(),2);
    }
    void partitionPreviewKeepsAllPossiblePotaDuplicateRows()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001"}}).isEmpty());
        const QString session=act.state().value("sessionUuid").toString();
        const QString extra=QString::fromUtf8(QJsonDocument(QJsonObject{{"APP_DECOLOG_ACTIVATION_UUID",session},{"MY_POTA_REF","IT-0001"}}).toJson(QJsonDocument::Compact));
        QSqlQuery q(db.connection()); QVERIFY(q.prepare("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i+1 FROM n WHERE i<205) "
            "INSERT INTO qso(uuid,call,qso_datetime_on,band,mode,created_at,updated_at,adif_extra) "
            "SELECT printf('dupe-%d',i),'K1ABC','2020-01-01T12:00:00Z','20m','CW','2020-01-01T12:00:00Z','2020-01-01T12:00:00Z',? FROM n"));
        q.addBindValue(extra); QVERIFY(q.exec()); const auto preview=act.partitionPreview();
        QCOMPARE(preview.value("potaPossibleDuplicateTotal").toInt(),205);
        QCOMPARE(preview.value("potaPossibleDuplicateRows").toList().size(),205);
    }
    void previewRejectsInvalidEffectiveStartTime()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001"}}).isEmpty());
        for (const char* call : {"K1AAA","K1BBB"}) {
            AdifRecord record{{"CALL",call},{"QSO_DATE","20261231"},{"TIME_ON","235900"},{"BAND","20m"},{"MODE","CW"}};
            act.session().applyTo(record,0); QVERIFY(db.insertQso(record,"fixture",{},true,0,false).id>0);
        }
        QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra=json_set(adif_extra,'$.TIME_ON','bad') WHERE call='K1BBB'"));
        const auto preview=act.partitionPreview(); QVERIFY2(preview.value("error").toString().isEmpty(),qPrintable(preview.value("error").toString()));
        QCOMPARE(preview.value("missingDate").toInt(),1); const auto groups=preview.value("groups").toList(); QCOMPARE(groups.size(),1);
        QCOMPARE(groups.first().toMap().value("count").toInt(),1); QCOMPARE(preview.value("excluded").toList().first().toMap().value("call").toString(),QString("K1BBB"));
        QCOMPARE(db.qsoCount(),qint64(2));
        QVERIFY(q.exec("UPDATE qso SET adif_extra=json_set(json_remove(adif_extra,'$.TIME_ON','$.MY_POTA_REF'),'$.time_on','001000','$.qso_date','20270101','$.my_pota_ref','IT-0001') WHERE call='K1BBB'"));
        const auto corrected=act.partitionPreview(); QCOMPARE(corrected.value("missingDate").toInt(),0);
        const auto correctedGroups=corrected.value("groups").toList(); QCOMPARE(correctedGroups.size(),2);
        QSet<QString> days; for (const auto& item:correctedGroups) days.insert(item.toMap().value("day").toString());
        QCOMPARE(days,(QSet<QString>{"2026-12-31","2027-01-01"}));
    }
    void lowercaseActivationFieldsSurvivePartitionExport()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001"}}).isEmpty());
        AdifRecord record{{"CALL","K1ABC"},{"QSO_DATE","20201231"},{"TIME_ON","235900"},{"BAND","20m"},{"MODE","CW"}};
        act.session().applyTo(record,0); const auto id=db.insertQso(record,"fixture",{},true,0,false).id; QVERIFY(id>0);
        QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra=json_set(json_remove(adif_extra,'$.MY_POTA_REF'),'$.my_pota_ref','IT-0001','$.qso_date','20210101','$.time_on','001000') WHERE id="+QString::number(id)));
        QSignalSpy previewed(&act,&ActivationController::previewFinished); QVERIFY(act.startPartitionPreview());
        QTRY_COMPARE_WITH_TIMEOUT(previewed.size(),1,5000); QVERIFY(previewed.first().first().toBool());
        const auto groups=act.previewResult().value("groups").toList(); QCOMPARE(groups.size(),1);
        QCOMPARE(groups.first().toMap().value("day").toString(),QString("2021-01-01"));
        const QString path=dir.filePath("activation.adi"); QSignalSpy exported(&act,&ActivationController::partitionExportFinished);
        QVERIFY(act.startPartitionExport(groups.first().toMap(),QUrl::fromLocalFile(path))); QTRY_COMPARE_WITH_TIMEOUT(exported.size(),1,5000);
        QVERIFY2(exported.first().first().toBool(),qPrintable(exported.first().at(1).toString()));
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); const auto rows=adif::parse(file.readAll()).records; QCOMPARE(rows.size(),1);
        QCOMPARE(rows.first().value("QSO_DATE"),QString("20210101")); QCOMPARE(rows.first().value("TIME_ON"),QString("001000"));
        QCOMPARE(rows.first().value("MY_POTA_REF"),QString("IT-0001")); QCOMPARE(db.qsoCount(),qint64(1));
    }
    void previewGroupsReportedQsosWithoutAttributingUnrelatedContacts()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        ActivationController::Context ctx; ctx.db = &db;
        ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind", "pota"}, {"reference", "IT-0001,IT-0002"},
                           {"programs", QVariantMap{{"sota", "I/LM-001"}}}}).isEmpty());
        AdifRecord one{{"CALL","K1AAA"},{"QSO_DATE","20261231"},{"TIME_ON","235900"}, {"BAND","20m"},{"MODE","CW"},{"OPERATOR","9H1AA"},{"MY_GRIDSQUARE","JN35"},{"POTA_REF","US-1234"}};
        act.session().applyTo(one, 0); QCOMPARE(db.insertQso(one, "manual", {}, true, 0, false).status, InsertResult::Status::Inserted);
        AdifRecord two{{"CALL","K1BBB"},{"QSO_DATE","20270101"},{"TIME_ON","000100"}, {"BAND","20m"},{"MODE","CW"},{"OPERATOR","9H1BB"},{"MY_GRIDSQUARE","JN36"}};
        act.session().applyTo(two, 0); QCOMPARE(db.insertQso(two, "manual", {}, true, 0, false).status, InsertResult::Status::Inserted);
        AdifRecord unrelated{{"CALL","K1CCC"},{"QSO_DATE","20270101"},{"TIME_ON","000200"},{"BAND","20m"},{"MODE","CW"},{"MY_POTA_REF","IT-0001"}};
        QCOMPARE(db.insertQso(unrelated, "manual", {}, true, 0, false).status, InsertResult::Status::Inserted);
        const QVariantMap preview = act.partitionPreview();
        QCOMPARE(preview.value("error").toString(), QString());
        QCOMPARE(preview.value("reportedCount").toInt(), 2);
        const auto groups = preview.value("groups").toList(); QCOMPARE(groups.size(), 6);
        QSet<QString> observed;
        for (const auto& v : groups) { const auto g = v.toMap(); QCOMPARE(g.value("count").toInt(), 1);
            observed.insert(g.value("program").toString()+"/"+g.value("reference").toString()+"/"+g.value("day").toString()+"/"+g.value("operator").toString()+"/"+g.value("grid").toString()); }
        QVERIFY(observed.contains("POTA/IT-0001/2026-12-31/9H1AA/JN35"));
        QVERIFY(observed.contains("POTA/IT-0002/2026-12-31/9H1AA/JN35"));
        QVERIFY(observed.contains("SOTA/I/LM-001/2027-01-01/9H1BB/JN36"));
        QVERIFY(!observed.contains("POTA/US-1234/2026-12-31/9H1AA/JN35"));
        AdifRecord noRef{{"CALL","K1DDD"},{"QSO_DATE","20270101"},{"TIME_ON","000300"},{"BAND","20m"},{"MODE","CW"},
                          {"APP_DECOLOG_ACTIVATION_UUID",act.state().value("sessionUuid").toString()}};
        QCOMPARE(db.insertQso(noRef, "manual", {}, true, 0, false).status, InsertResult::Status::Inserted);
        const auto again = act.partitionPreview(); QCOMPARE(again.value("missingReference").toInt(), 1);
        QCOMPARE(again.value("reportedCount").toInt(), 3);
        const auto excluded = again.value("excluded").toList(); QCOMPARE(excluded.size(), 1);
        QCOMPARE(excluded.at(0).toMap().value("call").toString(), QString("K1DDD"));
        QCOMPARE(excluded.at(0).toMap().value("reason").toString(), QString("missingReference"));
        AdifRecord damaged{{"CALL","K1EEE"},{"QSO_DATE","20270101"},{"TIME_ON","000400"},{"BAND","20m"},{"MODE","CW"}};
        act.session().applyTo(damaged, 0); const auto inserted = db.insertQso(damaged, "manual", {}, true, 0, false);
        QCOMPARE(inserted.status, InsertResult::Status::Inserted);
        QSqlQuery corrupt(db.connection()); corrupt.prepare("UPDATE qso SET qso_datetime_on='invalid' WHERE id=?");
        corrupt.addBindValue(inserted.id); QVERIFY(corrupt.exec());
        const auto withBadDate = act.partitionPreview(); QCOMPARE(withBadDate.value("missingDate").toInt(), 1);
        const auto badRows = withBadDate.value("excluded").toList(); QCOMPARE(badRows.size(), 2);
        QCOMPARE(badRows.at(1).toMap().value("call").toString(), QString("K1EEE"));
        QCOMPARE(badRows.at(1).toMap().value("reason").toString(), QString("missingDate"));
        QVERIFY(db.connection().transaction());
        QVERIFY(!act.partitionPreview().value("error").toString().isEmpty());
        QVERIFY(db.connection().rollback());
    }
    void previewReportsPotaSnapshotWithoutHistoricalClaims()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString source = dir.filePath("parks.csv"); QFile file(source);
        QVERIFY(file.open(QIODevice::WriteOnly)); file.write("reference,name,active,locationDesc\nUS-0015,Park,1,\"US-DC,US-MD\"\nIT-0001,Old Park,0,IT-25\n"); file.close();
        LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite"))); ActivationController::Context ctx;
        ctx.db = &db; ctx.potaCataloguePath = dir.filePath("pota.sqlite"); ActivationController act(std::move(ctx));
        auto* catalogue = qobject_cast<PotaCatalogue*>(act.potaCatalogue()); QVERIFY(catalogue);
        QSignalSpy imported(catalogue, &PotaCatalogue::finished); QVERIFY(catalogue->importFile(QUrl::fromLocalFile(source)));
        QTRY_COMPARE_WITH_TIMEOUT(imported.size(), 1, 10000); QVERIFY(imported.at(0).at(0).toBool());
        QVERIFY(act.start({{"kind", "pota"}, {"reference", "US-0015@US-MD,US-0015@US-CA,IT-0001,US-9999"}}).isEmpty());
        AdifRecord record{{"CALL", "K1ABC"}, {"QSO_DATE", "20200101"}, {"TIME_ON", "235900"}, {"BAND", "20m"}, {"MODE", "CW"}};
        act.session().applyTo(record, 0); QCOMPARE(db.insertQso(record, "manual", {}, true, 0, false).status, InsertResult::Status::Inserted);
        const auto preview = act.partitionPreview(); const auto groups = preview.value("groups").toList(); QCOMPARE(groups.size(), 4);
        QCOMPARE(preview.value("potaCatalogue").toMap().value("source").toString(), QString("local-file-unverified"));
        QMap<QString, QVariantMap> rows; for (const auto& item : groups) { const auto g = item.toMap(); rows[g.value("reference").toString()] = g; }
        QCOMPARE(rows.value("US-0015@US-MD").value("potaSnapshotStatus").toString(), QString("listedActive"));
        QCOMPARE(rows.value("US-0015@US-MD").value("potaLocationStatus").toString(), QString("listed"));
        QCOMPARE(rows.value("US-0015@US-CA").value("potaLocationStatus").toString(), QString("notListed"));
        QCOMPARE(rows.value("IT-0001").value("potaSnapshotStatus").toString(), QString("listedInactive"));
        QCOMPARE(rows.value("US-9999").value("potaSnapshotStatus").toString(), QString("notFound"));
        QVERIFY(QFile::remove(dir.filePath("pota.sqlite")));
        const auto missing = act.partitionPreview(); QCOMPARE(missing.value("potaCatalogue").toMap().value("status").toString(), QString("unavailable"));
    }
    void previewChecksSotaCatalogueForEachUtcDay()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString source = dir.filePath("summits.csv"); QFile file(source);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("SOTA Summits List (Date=22/11/2026)\nSummitCode,AssociationName,RegionName,SummitName,AltM,AltFt,GridRef1,GridRef2,Longitude,Latitude,Points,BonusPoints,ValidFrom,ValidTo,ActivationCount,ActivationDate,ActivationCall\nI/LM-001,Italy,Lombardy,Monte Test,100,328,0,0,9,45,2,0,01/01/2020,31/12/2026,0,,\n"); file.close();
        LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite"))); ActivationController::Context ctx;
        ctx.db = &db; ctx.sotaCataloguePath = dir.filePath("sota.sqlite"); ActivationController act(std::move(ctx));
        auto* catalogue = qobject_cast<SotaCatalogue*>(act.sotaCatalogue()); QVERIFY(catalogue);
        QSignalSpy imported(catalogue, &SotaCatalogue::finished); QVERIFY(catalogue->importFile(QUrl::fromLocalFile(source)));
        QTRY_COMPARE_WITH_TIMEOUT(imported.size(), 1, 10000); QVERIFY(imported.at(0).at(0).toBool());
        QVERIFY(act.start({{"kind", "sota"}, {"reference", "I/LM-001"}}).isEmpty());
        for (const auto& day : {QString("20261231"), QString("20270101")}) {
            AdifRecord record{{"CALL", "K1ABC"}, {"QSO_DATE", day}, {"TIME_ON", "235900"}, {"BAND", "20m"}, {"MODE", "CW"}};
            act.session().applyTo(record, 0); QCOMPARE(db.insertQso(record, "manual", {}, true, 0, false).status, InsertResult::Status::Inserted);
        }
        AdifRecord unknown{{"CALL", "K1ZZZ"}, {"QSO_DATE", "20261231"}, {"TIME_ON", "235900"}, {"BAND", "20m"}, {"MODE", "CW"}, {"MY_SOTA_REF", "I/LM-999"}};
        act.session().applyTo(unknown, 0); QCOMPARE(db.insertQso(unknown, "manual", {}, true, 0, false).status, InsertResult::Status::Inserted);
        const auto preview = act.partitionPreview(); const auto groups = preview.value("groups").toList(); QCOMPARE(groups.size(), 3);
        QCOMPARE(preview.value("sotaCatalogue").toMap().value("version").toString(), QString("2026-11-22"));
        QMap<QString, QString> status;
        for (const auto& item : groups) { const auto g = item.toMap(); status[g.value("reference").toString()+"/"+g.value("day").toString()] = g.value("catalogueStatus").toString(); }
        QCOMPARE(status.value("I/LM-001/2026-12-31"), QString("active"));
        QCOMPARE(status.value("I/LM-001/2027-01-01"), QString("outsideValidity"));
        QCOMPARE(status.value("I/LM-999/2026-12-31"), QString("notFound"));
        QSignalSpy previewed(&act, &ActivationController::previewFinished); QVERIFY(act.startPartitionPreview());
        QTRY_COMPARE_WITH_TIMEOUT(previewed.size(), 1, 5000); QVERIFY(previewed.at(0).at(0).toBool());
        QCOMPARE(act.previewResult().value("sotaCatalogue").toMap().value("version").toString(), QString("2026-11-22"));
        imported.clear(); QVERIFY(catalogue->importFile(QUrl::fromLocalFile(source)));
        QVERIFY(act.previewResult().isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(imported.size(), 1, 10000); QVERIFY(imported.at(0).at(0).toBool());
        QVERIFY(QFile::remove(dir.filePath("sota.sqlite")));
        const auto missing = act.partitionPreview();
        QCOMPARE(missing.value("sotaCatalogue").toMap().value("status").toString(), QString("unavailable"));
        for (const auto& item : missing.value("groups").toList()) QCOMPARE(item.toMap().value("catalogueStatus").toString(), QString("unavailable"));
    }
    void previewWarnsAboutLocallyUnrecognizedOperatorReference()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db = &db;
        ActivationController act(std::move(ctx)); QVERIFY(act.start({{"kind", "pota"}, {"reference", "IT-0001"}}).isEmpty());
        AdifRecord r{{"CALL","K1ABC"},{"QSO_DATE","20261231"},{"TIME_ON","230000"},{"BAND","20m"},{"MODE","CW"},
                     {"MY_SOTA_REF","not-a-summit"},{"SOTA_REF","W2/WE-003"}};
        act.session().applyTo(r, 0); QCOMPARE(db.insertQso(r, "manual", {}, true, 0, false).status, InsertResult::Status::Inserted);
        bool foundPota = false, foundSota = false;
        for (const auto& value : act.partitionPreview().value("groups").toList()) {
            const auto group = value.toMap();
            if (group.value("program") == "POTA") { foundPota = true; QVERIFY(!group.value("referenceSyntaxWarning").toBool()); }
            if (group.value("program") == "SOTA") { foundSota = true; QVERIFY(group.value("referenceSyntaxWarning").toBool());
                QCOMPARE(group.value("reference").toString(), QString("NOT-A-SUMMIT")); }
        }
        QVERIFY(foundPota); QVERIFY(foundSota); QCOMPARE(db.record(1)->value("SOTA_REF"), QString("W2/WE-003"));
    }
    void previewDistinguishesMissingCallIdentities()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db = &db;
        ActivationController act(std::move(ctx)); QVERIFY(act.start({{"kind", "pota"}, {"reference", "IT-0001"}}).isEmpty());
        const QList<AdifRecord> inputs{
            AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20261231"},{"TIME_ON","230000"},{"BAND","20m"},{"MODE","CW"}},
            AdifRecord{{"CALL","K1BBB"},{"QSO_DATE","20261231"},{"TIME_ON","230100"},{"BAND","20m"},{"MODE","CW"},{"STATION_CALLSIGN","9H1AA"}},
            AdifRecord{{"CALL","K1CCC"},{"QSO_DATE","20261231"},{"TIME_ON","230200"},{"BAND","20m"},{"MODE","CW"},{"STATION_CALLSIGN","9H1AA"},{"OPERATOR","9H1AA"}}};
        for (auto record : inputs) { act.session().applyTo(record, 0); QCOMPARE(db.insertQso(record, "manual", {}, true, 0, false).status, InsertResult::Status::Inserted); }
        const auto groups = act.partitionPreview().value("groups").toList(); QCOMPARE(groups.size(), 3);
        for (const auto& item : groups) {
            const auto group = item.toMap(); QCOMPARE(group.value("count").toInt(), 1);
            QCOMPARE(group.value("missingOperator").toInt(), group.value("operator").toString().isEmpty() ? 1 : 0);
            QCOMPARE(group.value("missingStationCall").toInt(), group.value("stationCall").toString().isEmpty() ? 1 : 0);
            QCOMPARE(group.value("missingCallIdentity").toInt(), group.value("operator").toString().isEmpty() && group.value("stationCall").toString().isEmpty() ? 1 : 0);
        }
    }
    void partitionExportRejectsAmbiguousExtra()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001"}}).isEmpty());
        AdifRecord rec{{"CALL","K1AAA"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
        act.applyTo(rec); QVERIFY(db.insertQso(rec,"fixture",{},true,0,false).id>0);
        QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra=json_set(adif_extra,'$.QSL_VIA','A','$.qsl_via','B')"));
        QSignalSpy previewed(&act,&ActivationController::previewFinished); QVERIFY(act.startPartitionPreview()); QTRY_COMPARE_WITH_TIMEOUT(previewed.size(),1,5000);
        const auto groups=act.previewResult().value("groups").toList(); QCOMPARE(groups.size(),1); const auto group=groups.first().toMap();
        const QString path=dir.filePath("group.adi"); QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly)); file.write("original"); file.close();
        QSignalSpy done(&act,&ActivationController::partitionExportFinished); QVERIFY(act.startPartitionExport(group,QUrl::fromLocalFile(path)));
        QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,5000); QVERIFY(!done.first().first().toBool()); QVERIFY(done.first().at(1).toString().contains("ambiguous",Qt::CaseInsensitive));
        QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(),QByteArray("original")); file.close();
        QVERIFY(q.exec("UPDATE qso SET adif_extra=json_remove(adif_extra,'$.qsl_via')")); previewed.clear(); QVERIFY(act.startPartitionPreview()); QTRY_COMPARE_WITH_TIMEOUT(previewed.size(),1,5000);
        const auto updated=act.previewResult().value("groups").toList(); QCOMPARE(updated.size(),1); done.clear(); QVERIFY(act.startPartitionExport(updated.first().toMap(),QUrl::fromLocalFile(path)));
        QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,5000); QVERIFY2(done.first().first().toBool(),qPrintable(done.first().at(1).toString()));
        QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(adif::parse(file.readAll()).records.size(),1);
    }

    void partitionExportsSeparateStationCallsigns()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001"}}).isEmpty());
        for (int i=0;i<2;++i) {
            AdifRecord r{{"CALL",i ? "K1BBB" : "K1AAA"},{"QSO_DATE","20261101"},{"TIME_ON",i ? "120100" : "120000"},
                         {"BAND","20m"},{"MODE","CW"},{"STATION_CALLSIGN",i ? "9H1BBB" : "9H1AAA"},{"OPERATOR","9H1OP"},{"MY_GRIDSQUARE","JM75"}};
            act.session().applyTo(r,0); QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0);
        }
        QSignalSpy previewed(&act,&ActivationController::previewFinished); QVERIFY(act.startPartitionPreview()); QTRY_COMPARE_WITH_TIMEOUT(previewed.size(),1,5000);
        const auto groups=act.previewResult().value("groups").toList(); QCOMPARE(groups.size(),2);
        for (const auto& item : groups) {
            const auto group=item.toMap(); QCOMPARE(group.value("count").toInt(),1);
            const QString station=group.value("stationCall").toString(); QVERIFY(station=="9H1AAA" || station=="9H1BBB");
            const QString path=dir.filePath(station+".adi"); QSignalSpy done(&act,&ActivationController::partitionExportFinished);
            QVERIFY(act.startPartitionExport(group,QUrl::fromLocalFile(path))); QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,5000);
            QVERIFY2(done.first().first().toBool(),qPrintable(done.first().at(1).toString()));
            QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); const auto doc=adif::parse(file.readAll());
            QCOMPARE(doc.records.size(),1); QCOMPARE(doc.records.first().value("STATION_CALLSIGN"),station);
        }
        QCOMPARE(db.qsoCount(),qint64(2));
    }

    void previewScalesPastFormerLimit()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        LogDatabase db; QVERIFY(db.open(dir.filePath("large.sqlite")));
        ActivationController::Context ctx; ctx.db = &db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind", "pota"}, {"reference", "IT-0001"}}).isEmpty());
        for (int n = 0; n < 1001; ++n) {
            AdifRecord r{{"CALL", QString("K%1AAA").arg(n)}, {"QSO_DATE", "20261231"},
                         {"TIME_ON", "235900"}, {"BAND", "20m"}, {"MODE", "CW"}};
            act.session().applyTo(r, 0);
            QCOMPARE(db.insertQso(r, "manual", {}, true, 0, false).status, InsertResult::Status::Inserted);
        }
        const auto result = act.partitionPreview();
        QVERIFY(result.value("error").toString().isEmpty());
        QCOMPARE(result.value("reportedCount").toInt(), 1001);
        QCOMPARE(result.value("groups").toList().at(0).toMap().value("count").toInt(), 1001);
        QSignalSpy finished(&act, &ActivationController::previewFinished);
        QVERIFY(act.startPartitionPreview());
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 5000);
        QVERIFY(finished.at(0).at(0).toBool());
        QCOMPARE(act.previewResult().value("reportedCount").toInt(), 1001);
        QCOMPARE(act.previewResult().value("groups").toList(), result.value("groups").toList());
    }
    void benchmarkPartitionPreviewWithQslRows()
    {
        if (!qEnvironmentVariableIsSet("DECOLOG_BENCH_ACTIVATION_PARTITIONS")) QSKIP("Opt-in synthetic benchmark");
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("large.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001,IT-0002"}}).isEmpty());
        const QString session=act.state().value("sessionUuid").toString(); QVERIFY(!session.isEmpty());
        const QString json=QString::fromUtf8(QJsonDocument(QJsonObject{{"APP_DECOLOG_ACTIVATION_UUID",session},{"MY_POTA_REF","IT-0001,IT-0002"}}).toJson(QJsonDocument::Compact));
        QSqlQuery seed(db.connection()); const QString calls=qEnvironmentVariableIsSet("DECOLOG_BENCH_UNIQUE_CALLS") ? QStringLiteral("printf('K%dABC',i)") : QStringLiteral("'K1ABC'");
        QVERIFY(seed.prepare(QStringLiteral("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i+1 FROM n WHERE i<20000) "
            "INSERT INTO qso(uuid,call,qso_datetime_on,band,mode,created_at,updated_at,adif_extra) "
            "SELECT printf('bench-%d',i),%1,'2027-01-01T12:00:00Z','20m','CW','2027-01-01T12:00:00Z','2027-01-01T12:00:00Z',? FROM n").arg(calls)));
        seed.addBindValue(json); QVERIFY2(seed.exec(),qPrintable(seed.lastError().text()));
        QVERIFY2(seed.exec("INSERT INTO qsl_status(qso_id,service,sent,rcvd) SELECT id,'lotw','Y','N' FROM qso"),qPrintable(seed.lastError().text()));
        const bool reviews = qEnvironmentVariableIsSet("DECOLOG_BENCH_POTA_REVIEW");
        if (reviews) QVERIFY(seed.exec("UPDATE qso SET pota_ref='US-0001,US-0002'"));
        if (qEnvironmentVariableIsSet("DECOLOG_BENCH_POTA_PAGED")) {
            QElapsedTimer pageTimer; pageTimer.start();
            const bool full=qEnvironmentVariable("DECOLOG_BENCH_POTA_PAGED")==QLatin1String("full");
            const auto page=act.partitionPreviewPage(0,full ? -1 : 100);
            QVERIFY2(page.value("error").toString().isEmpty(),qPrintable(page.value("error").toString()));
            QCOMPARE(page.value("reportedCount").toInt(),20000);
            QCOMPARE(page.value("potaCorrespondentRows").toList().size(),reviews ? (full ? 20000 : 100) : 0);
            QCOMPARE(page.value("potaCorrespondentTotal").toLongLong(),reviews ? qint64(20000) : qint64(0));
            QCOMPARE(page.value("potaCorrespondentHasMore").toBool(),reviews && !full);
            qInfo("ACTIVATION_PAGE_BENCH qso=20000 review=%d full=%d elapsed_ms=%lld",reviews,full,static_cast<long long>(pageTimer.elapsed()));
            return;
        }
        QElapsedTimer timer; timer.start(); int ticks=0; qint64 last=0, maxGap=0;
        QTimer heartbeat; heartbeat.setInterval(10); QObject::connect(&heartbeat,&QTimer::timeout,[&] { const qint64 now=timer.elapsed(); maxGap=qMax(maxGap,now-last); last=now; ++ticks; }); heartbeat.start();
        QSignalSpy done(&act,&ActivationController::previewFinished); QVERIFY(act.startPartitionPreview());
        QVERIFY(done.wait(30000)); heartbeat.stop(); const qint64 elapsed=timer.elapsed(); QVERIFY(ticks>0); QVERIFY2(done.first().first().toBool(),qPrintable(act.previewResult().value("error").toString()));
        const auto result=act.previewResult(); QCOMPARE(result.value("reportedCount").toInt(),20000); QCOMPARE(result.value("groups").toList().size(),2);
        QCOMPARE(result.value("potaCorrespondentRows").toList().size(),reviews ? 20000 : 0);
        for (const auto& group:result.value("groups").toList()) QCOMPARE(group.toMap().value("count").toInt(),20000);
        qInfo("ACTIVATION_PARTITION_BENCH qso=20000 qsl=20000 groups=2 review=%d elapsed_ms=%lld ticks=%d max_gap_ms=%lld",reviews,static_cast<long long>(elapsed),ticks,static_cast<long long>(maxGap));
    }

    void benchmarkPagedActivationExclusions()
    {
        if (!qEnvironmentVariableIsSet("DECOLOG_BENCH_ACTIVATION_EXCLUSIONS")) QSKIP("Opt-in synthetic benchmark");
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("large.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001"}}).isEmpty());
        const QString session=QStringLiteral("fixed-exclusion-benchmark");
        QSqlQuery addSession(db.connection());
        QVERIFY(addSession.exec("INSERT INTO activation_run(uuid,started_at,initial_json,last_json) VALUES('fixed-exclusion-benchmark','2027-01-01T00:00:00Z','{}','{}')"));
        const QString json=QString::fromUtf8(QJsonDocument(QJsonObject{{"APP_DECOLOG_ACTIVATION_UUID",session},{"APP_DECOLOG_ACTIVATION_REVIEW","PERIOD_UNCERTAIN"}}).toJson(QJsonDocument::Compact));
        QSqlQuery seed(db.connection()); QVERIFY(seed.prepare("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i+1 FROM n WHERE i<20000) "
            "INSERT INTO qso(uuid,call,qso_datetime_on,band,mode,created_at,updated_at,adif_extra) "
            "SELECT printf('exclude-%d',i),'K1ABC','2027-01-01T12:00:00Z','20m','CW','2027-01-01T12:00:00Z','2027-01-01T12:00:00Z',? FROM n"));
        seed.addBindValue(json); QVERIFY2(seed.exec(),qPrintable(seed.lastError().text()));
        const bool paged=qEnvironmentVariable("DECOLOG_BENCH_ACTIVATION_EXCLUSIONS")==QLatin1String("paged");
        QSignalSpy finished(&act,&ActivationController::previewFinished); QElapsedTimer timer; timer.start();
        QVERIFY(paged ? act.startPagedRunPartitionPreview(session) : act.startRunPartitionPreview(session));
        QVERIFY(finished.wait(30000)); QVERIFY(finished.first().first().toBool());
        const auto result=act.previewResult(); QCOMPARE(result.value("excludedTotal").toLongLong(),qint64(20000));
        QCOMPARE(result.value("excluded").toList().size(),paged ? 100 : 20000);
        QCOMPARE(result.value("excludedHasMore").toBool(),paged);
        qInfo("ACTIVATION_EXCLUSIONS_BENCH qso=20000 paged=%d elapsed_ms=%lld",paged,static_cast<long long>(timer.elapsed()));
        qInfo().noquote() << "ACTIVATION_EXCLUSIONS_FINGERPRINT" << result.value("excludedFingerprint").toString();
    }

    void asynchronousPreviewCanCompleteCancelAndInvalidate()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db = &db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind", "pota"}, {"reference", "IT-0001"}}).isEmpty());
        AdifRecord r{{"CALL", "K1ABC"}, {"QSO_DATE", "20261231"}, {"TIME_ON", "235900"}, {"BAND", "20m"}, {"MODE", "CW"}};
        act.session().applyTo(r, 0); QCOMPARE(db.insertQso(r, "manual", {}, true, 0, false).status, InsertResult::Status::Inserted);
        QSignalSpy finished(&act, &ActivationController::previewFinished);
        QVERIFY(act.startPartitionPreview()); QVERIFY(act.previewBusy());
        QVERIFY(!act.startPartitionPreview());
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 5000);
        QVERIFY(finished.takeFirst().at(0).toBool());
        QCOMPARE(act.previewResult().value("reportedCount").toInt(), 1);
        QVERIFY(act.startPartitionPreview()); act.cancelPartitionPreview();
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 5000);
        QVERIFY(!finished.takeFirst().at(0).toBool());
        QVERIFY(!act.previewResult().value("error").toString().isEmpty());
        QVERIFY(act.startPartitionPreview()); act.invalidateScore();
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 5000);
        QVERIFY(!finished.takeFirst().at(0).toBool());
        QVERIFY(!act.previewResult().value("error").toString().isEmpty());
        QVERIFY(act.previewResult().value("groups").toList().isEmpty());
    }
    void potaReviewIncludesContactsBeyondFirstTwoPages()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001,IT-0002"}}).isEmpty());
        for (int i=0; i<205; ++i) {
            AdifRecord qso{{"CALL",QStringLiteral("K%1").arg(i,4,10,QLatin1Char('0'))},{"QSO_DATE","20261124"},
                           {"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"POTA_REF","US-0001,US-0002"}};
            act.applyTo(qso); QVERIFY(db.insertQso(qso,"fixture",{},true,0,false).id>0);
        }
        for (int i=0; i<300; ++i) {
            AdifRecord qso{{"CALL",QStringLiteral("N%1").arg(i,4,10,QLatin1Char('0'))},{"QSO_DATE","20261124"},
                           {"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
            act.applyTo(qso); qso.set("APP_DECOLOG_ACTIVATION_REVIEW","PERIOD_UNCERTAIN");
            QVERIFY(db.insertQso(qso,"fixture",{},true,0,false).id>0);
        }
        QSignalSpy finished(&act,&ActivationController::previewFinished); QVERIFY(act.startPartitionPreview());
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(finished.first().first().toBool());
        const auto result=act.previewResult(); const auto rows=result.value("potaCorrespondentRows").toList();
        QCOMPARE(result.value("excluded").toList().size(),300);
        QCOMPARE(result.value("uncertainPeriod").toInt(),300);
        QCOMPARE(rows.size(),205); QCOMPARE(rows.last().toMap().value("call").toString(),QString("K0204"));
        QSet<qint64> ids;
        for (int i=0; i<rows.size(); ++i) {
            const auto row=rows.at(i).toMap();
            const qint64 id=row.value("id").toLongLong();
            QVERIFY(id>0); QVERIFY(!ids.contains(id)); ids.insert(id);
            QCOMPARE(row.value("call").toString(),QStringLiteral("K%1").arg(i,4,10,QLatin1Char('0')));
            QCOMPARE(row.value("reason").toString(),QStringLiteral("multipleReferences"));
            QVERIFY(!row.value("uuid").toString().isEmpty());
        }
        QCOMPARE(ids.size(),205);
        QCOMPARE(result.value("potaCorrespondentOmitted").toInt(),0);
        const auto groups=result.value("groups").toList(); QCOMPARE(groups.size(),2);
        for (const auto& group : groups) QCOMPARE(group.toMap().value("potaCorrespondentReview").toInt(),205);
        QVariantList paged; qint64 cursor=0;
        for (int page=0; page<3; ++page) {
            const auto part=act.partitionPreviewPage(cursor,100);
            QVERIFY2(part.value("error").toString().isEmpty(),qPrintable(part.value("error").toString()));
            QCOMPARE(part.value("groups").toList(),groups);
            QCOMPARE(part.value("potaCorrespondentTotal").toLongLong(),qint64(205));
            const auto pageRows=part.value("potaCorrespondentRows").toList();
            QCOMPARE(pageRows.size(),page<2 ? 100 : 5);
            QCOMPARE(part.value("potaCorrespondentHasMore").toBool(),page<2);
            paged.append(pageRows); cursor=pageRows.last().toMap().value("id").toLongLong();
        }
        QCOMPARE(paged,rows);
        const auto empty=act.partitionPreviewPage(cursor,100);
        QVERIFY(empty.value("potaCorrespondentRows").toList().isEmpty());
        QVERIFY(!empty.value("potaCorrespondentHasMore").toBool());
        QVERIFY(!act.partitionPreviewPage(-1,100).value("error").toString().isEmpty());
        QVERIFY(!act.partitionPreviewPage(0,0).value("error").toString().isEmpty());
        QVERIFY(!act.partitionPreviewPage(0,1001).value("error").toString().isEmpty());
        finished.clear();
        QVERIFY(act.startPagedRunPartitionPreview(act.state().value("sessionUuid").toString()));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000); QVERIFY(finished.first().first().toBool());
        QCOMPARE(act.previewResult().value("potaCorrespondentRows").toList().size(),100);
        QCOMPARE(act.previewResult().value("excluded").toList().size(),100);
        QCOMPARE(act.previewResult().value("excludedTotal").toLongLong(),qint64(300));
        const auto allExcluded=result.value("excluded").toList();
        auto exclusions=act.previewResult().value("excluded").toList();
        QSignalSpy exclusionDone(&act,&ActivationController::excludedPageFinished);
        for (int page=1; page<3; ++page) {
            const auto after=exclusions.last().toMap().value("id").toLongLong();
            QVERIFY(act.requestExcludedPage(after));
            QTRY_COMPARE_WITH_TIMEOUT(exclusionDone.size(),1,30000);
            const auto part=exclusionDone.takeFirst().first().toMap();
            QVERIFY(part.value("error").toString().isEmpty());
            const auto current=part.value("excluded").toList(); QCOMPARE(current.size(),100);
            QCOMPARE(part.value("excludedHasMore").toBool(),page==1);
            exclusions.append(current);
        }
        QCOMPARE(exclusions,allExcluded);
        QSignalSpy pageDone(&act,&ActivationController::potaReviewPageFinished);
        const auto firstPage=act.previewResult().value("potaCorrespondentRows").toList();
        const qint64 firstCursor=firstPage.last().toMap().value("id").toLongLong();
        QVERIFY(act.requestPotaReviewPage(firstCursor));
        QTRY_COMPARE_WITH_TIMEOUT(pageDone.size(),1,30000);
        const auto second=pageDone.takeFirst().first().toMap();
        QVERIFY(second.value("error").toString().isEmpty());
        QCOMPARE(second.value("potaCorrespondentRows").toList(),rows.mid(100,100));
        QVERIFY(second.value("excluded").toList().isEmpty());
        QCOMPARE(second.value("uncertainPeriod").toInt(),300);
        QSqlQuery changedExclusion(db.connection());
        QVERIFY(changedExclusion.exec("UPDATE qso SET comment='changed exclusion' WHERE call='N0000'"));
        QVERIFY(act.requestExcludedPage(exclusions.at(99).toMap().value("id").toLongLong()));
        QTRY_COMPARE_WITH_TIMEOUT(exclusionDone.size(),1,30000);
        const auto staleExclusion=exclusionDone.takeFirst().first().toMap();
        QVERIFY(!staleExclusion.value("error").toString().isEmpty());
        QVERIFY(staleExclusion.value("excluded").toList().isEmpty());
        QVERIFY(act.requestPotaReviewPage(firstCursor));
        QTRY_COMPARE_WITH_TIMEOUT(pageDone.size(),1,30000);
        const auto rejectedExclusion=pageDone.takeFirst().first().toMap();
        QVERIFY(!rejectedExclusion.value("error").toString().isEmpty());
        QVERIFY(rejectedExclusion.value("potaCorrespondentRows").toList().isEmpty());
        QVERIFY(changedExclusion.exec("UPDATE qso SET comment=NULL WHERE call='N0000'"));
        QSqlQuery changed(db.connection());
        QVERIFY(changed.exec("UPDATE qso SET comment='changed after preview' WHERE call='K0200'"));
        const auto stale=act.partitionPreviewPage(cursor,100);
        QVERIFY(stale.value("error").toString().isEmpty());
        QVERIFY(stale.value("groups").toList()!=groups);
        QVERIFY(act.requestPotaReviewPage(firstCursor));
        QTRY_COMPARE_WITH_TIMEOUT(pageDone.size(),1,30000);
        const auto rejected=pageDone.takeFirst().first().toMap();
        QVERIFY(!rejected.value("error").toString().isEmpty());
        QVERIFY(rejected.value("potaCorrespondentRows").toList().isEmpty());
    }

    void potaExportPreservesExplicitAndAmbiguousCorrespondentFields()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001"}}).isEmpty());
        const QList<AdifRecord> inputs{
            {{"CALL","K1AAA"},{"POTA_REF","US-0001@US-CA"}},
            {{"CALL","K1BBB"},{"POTA_REF","US-0002"},{"SIG","WWFF"},{"SIG_INFO","KFF-1234"}},
            {{"CALL","K1CCC"},{"POTA_REF","US-0003,US-0004"}},
            {{"CALL","K1DDD"},{"POTA_REF","bad-reference"}},
            {{"CALL","K1EEE"},{"POTA_REF","US-0005"}},
            {{"CALL","K1FFF"},{"SIG","POTA"}},
            {{"CALL","K1GGG"},{"SIG","POTA"},{"SIG_INFO","BAD"}},
            {{"CALL","K1HHH"},{"SIG","POTA"},{"SIG_INFO","US-0007"}}};
        for (auto record : inputs) {
            record.set("QSO_DATE","20261124"); record.set("TIME_ON","1200"); record.set("BAND","20m"); record.set("MODE","CW");
            act.applyTo(record); QVERIFY(db.insertQso(record,"fixture",{},true,0,false).id>0);
        }
        QSqlQuery override(db.connection());
        QVERIFY(override.exec("UPDATE qso SET adif_extra=json_set(adif_extra,'$.POTA_REF','US-0005,US-0006') WHERE call='K1EEE'"));
        QSignalSpy previewed(&act,&ActivationController::previewFinished); QVERIFY(act.startPartitionPreview());
        QTRY_COMPARE_WITH_TIMEOUT(previewed.size(),1,5000); QVERIFY(previewed.first().first().toBool());
        const auto groups=act.previewResult().value("groups").toList(); QCOMPARE(groups.size(),1);
        QCOMPARE(groups.first().toMap().value("potaCorrespondentReview").toInt(),6);
        const auto reviewRows=act.previewResult().value("potaCorrespondentRows").toList();
        QCOMPARE(reviewRows.size(),6);
        QSet<QString> reviewCalls; QMap<QString,QString> reasons; for (const auto& row : reviewRows) { const auto item=row.toMap(); const auto call=item.value("call").toString(); reviewCalls.insert(call); reasons[call]=item.value("reason").toString(); QVERIFY(!item.value("uuid").toString().isEmpty()); }
        QCOMPARE(reviewCalls, (QSet<QString>{"K1BBB","K1CCC","K1DDD","K1EEE","K1FFF","K1GGG"}));
        QCOMPARE(reasons.value("K1BBB"),QString("conflictingSig")); QCOMPARE(reasons.value("K1CCC"),QString("multipleReferences"));
        QCOMPARE(reasons.value("K1DDD"),QString("invalidReference")); QCOMPARE(reasons.value("K1EEE"),QString("multipleReferences"));
        QCOMPARE(reasons.value("K1FFF"),QString("conflictingSig")); QCOMPARE(reasons.value("K1GGG"),QString("invalidReference"));
        const QString output=dir.filePath("pota.adi"); QSignalSpy done(&act,&ActivationController::partitionExportFinished);
        QVERIFY(act.startPartitionExport(groups.first().toMap(),QUrl::fromLocalFile(output)));
        QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,5000); QVERIFY2(done.first().first().toBool(),qPrintable(done.first().at(1).toString()));
        QFile file(output); QVERIFY(file.open(QIODevice::ReadOnly)); const auto rows=adif::parse(file.readAll()).records;
        QCOMPARE(rows.size(),8); QMap<QString,AdifRecord> byCall; for (const auto& row : rows) byCall.insert(row.value("CALL"),row);
        QCOMPARE(byCall["K1AAA"].value("SIG"),QString("POTA")); QCOMPARE(byCall["K1AAA"].value("SIG_INFO"),QString("US-0001"));
        QCOMPARE(byCall["K1AAA"].value("POTA_REF"),QString("US-0001@US-CA"));
        QCOMPARE(byCall["K1BBB"].value("SIG"),QString("WWFF")); QCOMPARE(byCall["K1BBB"].value("SIG_INFO"),QString("KFF-1234"));
        QVERIFY(byCall["K1CCC"].value("SIG").isEmpty()); QVERIFY(byCall["K1DDD"].value("SIG").isEmpty());
        QCOMPARE(byCall["K1EEE"].value("POTA_REF"),QString("US-0005,US-0006"));
        QVERIFY(byCall["K1EEE"].value("SIG").isEmpty());
        QCOMPARE(byCall["K1FFF"].value("SIG"),QString("POTA")); QVERIFY(byCall["K1FFF"].value("SIG_INFO").isEmpty());
        QCOMPARE(byCall["K1GGG"].value("SIG_INFO"),QString("BAD")); QCOMPARE(byCall["K1HHH"].value("SIG_INFO"),QString("US-0007"));
        QCOMPARE(db.qsoCount(),qint64(8));
    }

    void partitionExportUsesUtcDayForOffsetRecords()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001"}}).isEmpty());
        AdifRecord a{{"CALL","K1AAA"},{"QSO_DATE","20210101"},{"TIME_ON","223000"},{"BAND","20m"},{"MODE","CW"}};
        act.applyTo(a); const auto first=db.insertQso(a,"fixture",{},true,0,false); QVERIFY(first.id>0);
        a.set("CALL","K1BBB"); const auto second=db.insertQso(a,"fixture",{},true,0,false); QVERIFY(second.id>0);
        QSqlQuery update(db.connection()); update.prepare("UPDATE qso SET qso_datetime_on='2021-01-02T00:30:00+02:00' WHERE id=?"); update.addBindValue(second.id); QVERIFY(update.exec());
        QSignalSpy previewed(&act,&ActivationController::previewFinished); QVERIFY(act.startPartitionPreview());
        QTRY_COMPARE_WITH_TIMEOUT(previewed.size(),1,5000); QVERIFY2(previewed.first().first().toBool(),qPrintable(act.previewResult().value("error").toString()));
        const auto groups=act.previewResult().value("groups").toList(); QCOMPARE(groups.size(),1);
        const auto group=groups.first().toMap(); QCOMPARE(group.value("day").toString(),QString("2021-01-01")); QCOMPARE(group.value("count").toInt(),2);
        const QString path=dir.filePath("partition.adi"); QSignalSpy done(&act,&ActivationController::partitionExportFinished);
        QVERIFY(act.startPartitionExport(group,QUrl::fromLocalFile(path))); QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,5000);
        QVERIFY2(done.first().first().toBool(),qPrintable(done.first().at(1).toString()));
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); const auto rows=adif::parse(file.readAll()).records; QCOMPARE(rows.size(),2);
        for (const auto& row : rows) { QCOMPARE(row.value("QSO_DATE"),QString("20210101")); QCOMPARE(row.value("TIME_ON"),QString("223000")); QCOMPARE(row.value("MY_POTA_REF"),QString("IT-0001")); }
        QCOMPARE(db.qsoCount(),qint64(2));
    }

    void partitionExportRejectsUnversionedTimeChange()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001"}}).isEmpty());
        AdifRecord rec{{"CALL","K1AAA"},{"QSO_DATE","20270101"},{"TIME_ON","223000"},{"BAND","20m"},{"MODE","CW"}};
        act.applyTo(rec); const auto qso=db.insertQso(rec,"fixture",{},true,0,false); QVERIFY(qso.id>0);
        QSignalSpy previewed(&act,&ActivationController::previewFinished); QVERIFY(act.startPartitionPreview()); QTRY_COMPARE_WITH_TIMEOUT(previewed.size(),1,5000); QVERIFY(previewed.first().first().toBool());
        const auto group=act.previewResult().value("groups").toList().first().toMap();
        const QString path=dir.filePath("partition.adi"); { QFile f(path); QVERIFY(f.open(QIODevice::WriteOnly)); QCOMPARE(f.write("protected"),qint64(9)); }
        QSqlQuery update(db.connection()); update.prepare("UPDATE qso SET qso_datetime_on='2027-01-01T22:45:00Z' WHERE id=?"); update.addBindValue(qso.id); QVERIFY(update.exec());
        QSignalSpy done(&act,&ActivationController::partitionExportFinished); QVERIFY(act.startPartitionExport(group,QUrl::fromLocalFile(path)));
        QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,5000); QVERIFY(!done.first().first().toBool());
        QFile f(path); QVERIFY(f.open(QIODevice::ReadOnly)); QCOMPARE(f.readAll(),QByteArray("protected"));
    }

    void partitionExportRejectsUnversionedCallAndExtraChanges()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001"}}).isEmpty());
        AdifRecord rec{{"CALL","K1AAA"},{"QSO_DATE","20270101"},{"TIME_ON","223000"},{"BAND","20m"},{"MODE","CW"}};
        act.applyTo(rec); const auto qso=db.insertQso(rec,"fixture",{},true,0,false); QVERIFY(qso.id>0);
        QSignalSpy previewed(&act,&ActivationController::previewFinished), done(&act,&ActivationController::partitionExportFinished);
        const QString path=dir.filePath("partition.adi");
        for (const QString& sql : {QString("UPDATE qso SET call='K1AAB' WHERE id=?"), QString("UPDATE qso SET adif_extra=json_set(adif_extra,'$.APP_TEST','changed') WHERE id=?")}) {
            previewed.clear(); QVERIFY(act.startPartitionPreview()); QTRY_COMPARE_WITH_TIMEOUT(previewed.size(),1,5000); QVERIFY(previewed.first().first().toBool());
            const auto group=act.previewResult().value("groups").toList().first().toMap(); QSqlQuery update(db.connection()); update.prepare(sql); update.addBindValue(qso.id); QVERIFY(update.exec());
            done.clear(); QVERIFY(act.startPartitionExport(group,QUrl::fromLocalFile(path))); QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,5000); QVERIFY(!done.first().first().toBool()); QVERIFY(!QFile::exists(path));
        }
    }

    void partitionPreviewFailsWhenQslStateIsUnreadable()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ActivationController act(std::move(ctx)); QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001"}}).isEmpty());
        AdifRecord rec{{"CALL","K1AAA"},{"QSO_DATE","20270101"},{"TIME_ON","223000"},{"BAND","20m"},{"MODE","CW"}};
        act.applyTo(rec); QVERIFY(db.insertQso(rec,"fixture",{},true,0,false).id>0);
        QSqlQuery q(db.connection()); QVERIFY(q.exec("DROP TABLE qsl_status"));
        const auto preview=act.partitionPreview(); QVERIFY(!preview.value("error").toString().isEmpty()); QVERIFY(preview.value("groups").toList().isEmpty());
    }

    void partitionFingerprintDetectsQslRowChanges()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001"}}).isEmpty());
        AdifRecord rec{{"CALL","K1AAA"},{"QSO_DATE","20270101"},{"TIME_ON","223000"},{"BAND","20m"},{"MODE","CW"}}; act.applyTo(rec);
        const auto qso=db.insertQso(rec,"fixture",{},true,0,false); QVERIFY(qso.id>0);
        QslState st; st.service="lotw"; st.sent="Y"; QVERIFY(db.setQslState(qso.id,st)); st.service="eqsl"; QVERIFY(db.setQslState(qso.id,st));
        QSignalSpy previewed(&act,&ActivationController::previewFinished), done(&act,&ActivationController::partitionExportFinished);
        const QStringList statements={"UPDATE qsl_status SET rcvd='Y' WHERE qso_id=? AND service='eqsl'", "DELETE FROM qsl_status WHERE qso_id=? AND service='lotw'", "INSERT INTO qsl_status(qso_id,service,sent) VALUES(?,'qrz','Y')"};
        for (const auto& sql:statements) {
            previewed.clear(); QVERIFY(act.startPartitionPreview()); QTRY_COMPARE_WITH_TIMEOUT(previewed.size(),1,5000); QVERIFY(previewed.first().first().toBool());
            const auto group=act.previewResult().value("groups").toList().first().toMap(); QSqlQuery q(db.connection()); q.prepare(sql); q.addBindValue(qso.id); QVERIFY(q.exec());
            const QString out=dir.filePath("guard.adi"); done.clear(); QVERIFY(act.startPartitionExport(group,QUrl::fromLocalFile(out))); QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,5000);
            QVERIFY(!done.first().first().toBool()); QVERIFY(!QFile::exists(out));
        }
    }

    void partitionExportRejectsUnversionedDataAndQslChanges()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001"}}).isEmpty());
        AdifRecord rec{{"CALL","K1AAA"},{"QSO_DATE","20270101"},{"TIME_ON","223000"},{"BAND","20m"},{"MODE","CW"}};
        act.applyTo(rec); const auto qso=db.insertQso(rec,"fixture",{},true,0,false); QVERIFY(qso.id>0);
        QSignalSpy previewed(&act,&ActivationController::previewFinished), done(&act,&ActivationController::partitionExportFinished);
        for (int change=0;change<2;++change) {
            previewed.clear(); QVERIFY(act.startPartitionPreview()); QTRY_COMPARE_WITH_TIMEOUT(previewed.size(),1,5000); QVERIFY(previewed.first().first().toBool());
            const auto group=act.previewResult().value("groups").toList().first().toMap();
            if (change==0) { QSqlQuery q(db.connection()); q.prepare("UPDATE qso SET comment='external change' WHERE id=?"); q.addBindValue(qso.id); QVERIFY(q.exec()); }
            else { QslState status; status.service="lotw"; status.sent="Y"; QVERIFY(db.setQslState(qso.id,status)); }
            const QString path=dir.filePath(QString("protected-%1.adi").arg(change)); { QFile f(path); QVERIFY(f.open(QIODevice::WriteOnly)); QCOMPARE(f.write("protected"),qint64(9)); }
            done.clear(); QVERIFY(act.startPartitionExport(group,QUrl::fromLocalFile(path))); QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,5000); QVERIFY(!done.first().first().toBool());
            QFile f(path); QVERIFY(f.open(QIODevice::ReadOnly)); QCOMPARE(f.readAll(),QByteArray("protected"));
        }
    }

    void potaPartitionExportRejectsFutureUtcDate()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001"}}).isEmpty());
        const auto day=QDateTime::currentDateTimeUtc().date();
        AdifRecord r{{"CALL","K1ABC"},{"QSO_DATE",day.toString("yyyyMMdd")},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"}};
        act.applyTo(r); const auto qso=db.insertQso(r,"fixture",{},true,0,false); QVERIFY(qso.id>0);
        QSignalSpy previewed(&act,&ActivationController::previewFinished), done(&act,&ActivationController::partitionExportFinished);
        auto run=[&]() { previewed.clear(); if (!act.startPartitionPreview() || !previewed.wait(5000) || !previewed.first().first().toBool()) return false;
            const auto groups=act.previewResult().value("groups").toList(); if (groups.isEmpty()) return false;
            done.clear(); return act.startPartitionExport(groups.first().toMap(),QUrl::fromLocalFile(dir.filePath("park.adi"))) && done.wait(5000); };
        QVERIFY(run()); QVERIFY(done.first().first().toBool());
        QSqlQuery q(db.connection()); q.prepare("UPDATE qso SET qso_datetime_on=? WHERE id=?");
        q.addBindValue(day.addDays(1).toString("yyyy-MM-dd")+"T12:00:00Z"); q.addBindValue(qso.id); QVERIFY(q.exec());
        QVERIFY(run()); QVERIFY(!done.first().first().toBool());
    }

    void potaPartitionExportRejectsMissingRequiredField()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db=&db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","pota"},{"reference","IT-0001"}}).isEmpty());
        AdifRecord r{{"CALL","K1ABC"},{"QSO_DATE","20201231"},{"TIME_ON","235900"},{"BAND","20m"},{"MODE","CW"}};
        act.applyTo(r); const auto qso=db.insertQso(r,"fixture",{},true,0,false); QVERIFY(qso.id>0);
        QSignalSpy previewed(&act,&ActivationController::previewFinished), done(&act,&ActivationController::partitionExportFinished);
        const QString path=dir.filePath("park.adi");
        auto run=[&]() { previewed.clear(); if (!act.startPartitionPreview()) return false;
            if (!previewed.wait(5000) || !previewed.first().first().toBool()) return false;
            const auto groups=act.previewResult().value("groups").toList(); if (groups.isEmpty()) return false;
            done.clear(); if (!act.startPartitionExport(groups.first().toMap(),QUrl::fromLocalFile(path))) return false;
            return done.wait(5000);
        };
        QVERIFY(run()); QVERIFY(done.first().first().toBool());
        QFile saved(path); QVERIFY(saved.open(QIODevice::ReadOnly)); const auto original=saved.readAll(); saved.close();
        QSqlQuery q(db.connection()); q.prepare("UPDATE qso SET mode='' WHERE id=?"); q.addBindValue(qso.id); QVERIFY(q.exec());
        QVERIFY(run()); QVERIFY(!done.first().first().toBool());
        QVERIFY(saved.open(QIODevice::ReadOnly)); QCOMPARE(saved.readAll(),original);
        saved.close();
        q.prepare("UPDATE qso SET mode='CW', adif_extra=json_set(adif_extra, '$.MODE', '') WHERE id=?");
        q.addBindValue(qso.id); QVERIFY(q.exec());
        QVERIFY(run()); QVERIFY(!done.first().first().toBool());
        QVERIFY(saved.open(QIODevice::ReadOnly)); QCOMPARE(saved.readAll(),original);
        saved.close();
        q.prepare("UPDATE qso SET adif_extra=json_set(adif_extra, '$.SUBMODE', 'FT8') WHERE id=?");
        q.addBindValue(qso.id); QVERIFY(q.exec());
        QVERIFY(run()); QVERIFY(done.first().first().toBool());
        q.prepare("UPDATE qso SET adif_extra=json_set(adif_extra, '$.BAND', '20') WHERE id=?");
        q.addBindValue(qso.id); QVERIFY(q.exec());
        QVERIFY(run()); QVERIFY(!done.first().first().toBool());
        q.prepare("UPDATE qso SET adif_extra=json_set(adif_extra, '$.BAND', '13cm') WHERE id=?");
        q.addBindValue(qso.id); QVERIFY(q.exec());
        QVERIFY(run()); QVERIFY(done.first().first().toBool());
        q.prepare("UPDATE qso SET adif_extra=json_set(adif_extra, '$.CALL', 'K1;ABC') WHERE id=?");
        q.addBindValue(qso.id); QVERIFY(q.exec());
        QVERIFY(run()); QVERIFY(!done.first().first().toBool());
        q.prepare("UPDATE qso SET adif_extra=json_set(adif_extra, '$.CALL', 'PH40EUDXF/P') WHERE id=?");
        q.addBindValue(qso.id); QVERIFY(q.exec());
        QVERIFY(run()); QVERIFY(done.first().first().toBool());
        q.prepare("UPDATE qso SET adif_extra=json_set(adif_extra, '$.OPERATOR', 'PH40EUDXF/P') WHERE id=?");
        q.addBindValue(qso.id); QVERIFY(q.exec());
        QVERIFY(run()); QVERIFY(!done.first().first().toBool());
        q.prepare("UPDATE qso SET adif_extra=json_set(adif_extra, '$.OPERATOR', 'K1OTHER', '$.STATION_CALLSIGN', 'PH40EUDXF/P') WHERE id=?");
        q.addBindValue(qso.id); QVERIFY(q.exec());
        QVERIFY(run()); QVERIFY(!done.first().first().toBool());
        q.prepare("UPDATE qso SET adif_extra=json_set(adif_extra, '$.STATION_CALLSIGN', 'K1STATION') WHERE id=?");
        q.addBindValue(qso.id); QVERIFY(q.exec());
        QVERIFY(run()); QVERIFY(done.first().first().toBool());
    }

    void partitionExportIsIsolatedAndRejectsStalePreview()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        ActivationController::Context ctx; ctx.db = &db; ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind", "pota"}, {"reference", "IT-0001,IT-0002"},
                           {"programs", QVariantMap{{"wwff", "IFF-0123"}, {"sota", "I/LM-001"}, {"iota", "EU-025"}}}}).isEmpty());
        AdifRecord r{{"CALL", "K1ABC"}, {"QSO_DATE", "20201231"}, {"TIME_ON", "235900"},
                     {"BAND", "20m"}, {"MODE", "CW"}, {"POTA_REF", "US-1234"}, {"SOTA_REF", "W2/WE-003"}, {"IOTA", "NA-001"}, {"OPERATOR", "9H1AA"}};
        act.session().applyTo(r, 0); const auto inserted = db.insertQso(r, "manual", {}, true, 0, false);
        QCOMPARE(inserted.status, InsertResult::Status::Inserted);
        AdifRecord next{{"CALL", "K1DEF"}, {"QSO_DATE", "20210101"}, {"TIME_ON", "000100"},
                        {"BAND", "20m"}, {"MODE", "CW"}, {"OPERATOR", "9H1BB"}};
        act.session().applyTo(next, 0);
        QCOMPARE(db.insertQso(next, "manual", {}, true, 0, false).status, InsertResult::Status::Inserted);
        QSignalSpy previewed(&act, &ActivationController::previewFinished);
        QVERIFY(act.startPartitionPreview()); QTRY_COMPARE_WITH_TIMEOUT(previewed.size(), 1, 5000); QVERIFY(previewed.at(0).at(0).toBool());
        QVariantMap chosen, wwff, sota, iota;
        for (const auto& value : act.previewResult().value("groups").toList()) {
            const auto group = value.toMap();
            if (group.value("day") != "2020-12-31") continue;
            if (group.value("program") == "POTA" && group.value("reference") == "IT-0001") chosen = group;
            if (group.value("program") == "WWFF" && group.value("reference") == "IFF-0123") wwff = group;
            if (group.value("program") == "SOTA") sota = group;
            if (group.value("program") == "IOTA") iota = group;
        }
        QVERIFY(!chosen.isEmpty()); QVERIFY(!wwff.isEmpty()); QVERIFY(!sota.isEmpty()); QVERIFY(!iota.isEmpty());
        QCOMPARE(chosen.value("missingStationCall").toInt(), 1);
        QCOMPARE(chosen.value("missingCallIdentity").toInt(), 0);
        QCOMPARE(wwff.value("missingStationCall").toInt(), 1);
        QCOMPARE(wwff.value("missingOperator").toInt(), 0);
        QVERIFY(!act.startPartitionExport(chosen, QUrl::fromLocalFile(dir.filePath("log.sqlite"))));
#ifdef Q_OS_UNIX
        const QString alias = dir.filePath("log-directory-alias");
        QVERIFY(QFile::link(dir.path(), alias));
        const QString journalAlias = alias + QStringLiteral("/log.sqlite-journal");
        QVERIFY(!QFile::exists(journalAlias));
        QVERIFY(!act.startPartitionExport(chosen, QUrl::fromLocalFile(journalAlias)));
#endif
        const QString path = dir.filePath("park.adi"); QSignalSpy exported(&act, &ActivationController::partitionExportFinished);
        QVERIFY(act.startPartitionExport(chosen, QUrl::fromLocalFile(path)));
        QTRY_COMPARE_WITH_TIMEOUT(exported.size(), 1, 5000); QVERIFY2(exported.at(0).at(0).toBool(), qPrintable(exported.at(0).at(1).toString()));
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); const auto data = file.readAll(); file.close();
        const auto records = adif::parse(data).records; QCOMPARE(records.size(), 1);
        QCOMPARE(records.at(0).value("MY_POTA_REF"), QString("IT-0001"));
        QCOMPARE(records.at(0).value("MY_SIG"), QString("POTA"));
        QCOMPARE(records.at(0).value("MY_SIG_INFO"), QString("IT-0001"));
        QCOMPARE(records.at(0).value("POTA_REF"), QString("US-1234"));
        QCOMPARE(records.at(0).value("SIG"), QString("POTA"));
        QCOMPARE(records.at(0).value("SIG_INFO"), QString("US-1234"));
        QVERIFY(db.record(inserted.id)->value("SIG").isEmpty());
        QCOMPARE(db.record(inserted.id)->value("MY_POTA_REF"), QString("IT-0001,IT-0002"));
        exported.clear(); const QString wwffPath = dir.filePath("wwff.adi");
        QVERIFY(act.startPartitionExport(wwff, QUrl::fromLocalFile(wwffPath)));
        QTRY_COMPARE_WITH_TIMEOUT(exported.size(), 1, 5000); QVERIFY2(exported.at(0).at(0).toBool(), qPrintable(exported.at(0).at(1).toString()));
        QFile wwffFile(wwffPath); QVERIFY(wwffFile.open(QIODevice::ReadOnly)); const auto wwffRecords = adif::parse(wwffFile.readAll()).records;
        QCOMPARE(wwffRecords.size(), 1); QCOMPARE(wwffRecords.at(0).value("MY_SIG"), QString("WWFF"));
        QCOMPARE(wwffRecords.at(0).value("MY_SIG_INFO"), QString("IFF-0123"));
        QCOMPARE(wwffRecords.at(0).value("POTA_REF"), QString("US-1234"));
        for (const auto& group : {sota, iota}) {
            exported.clear(); const QString out = dir.filePath(group.value("program").toString() + ".adi");
            QVERIFY(act.startPartitionExport(group, QUrl::fromLocalFile(out)));
            QTRY_COMPARE_WITH_TIMEOUT(exported.size(), 1, 5000); QVERIFY2(exported.at(0).at(0).toBool(), qPrintable(exported.at(0).at(1).toString()));
            QFile output(out); QVERIFY(output.open(QIODevice::ReadOnly)); const auto selected = adif::parse(output.readAll()).records;
            QCOMPARE(selected.size(), 1); QCOMPARE(selected.at(0).value("MY_SOTA_REF"), QString("I/LM-001"));
            QCOMPARE(selected.at(0).value("SOTA_REF"), QString("W2/WE-003"));
            QCOMPARE(selected.at(0).value("MY_IOTA"), QString("EU-025")); QCOMPARE(selected.at(0).value("IOTA"), QString("NA-001"));
            QCOMPARE(selected.at(0).value("MY_SIG"), QString("POTA"));
        }
        r.set("APP_DECOLOG_ACTIVATION_REVIEW", "PERIOD_UNCERTAIN"); QCOMPARE(db.updateQso(inserted.id, r).status, InsertResult::Status::Inserted);
        exported.clear(); QVERIFY(act.startPartitionExport(chosen, QUrl::fromLocalFile(path)));
        QTRY_COMPARE_WITH_TIMEOUT(exported.size(), 1, 5000); QVERIFY(!exported.at(0).at(0).toBool());
        QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), data); file.close();
        r.remove("APP_DECOLOG_ACTIVATION_REVIEW"); r.set("COMMENT", "changed after preview"); QCOMPARE(db.updateQso(inserted.id, r).status, InsertResult::Status::Inserted);
        exported.clear(); QVERIFY(act.startPartitionExport(chosen, QUrl::fromLocalFile(path)));
        QTRY_COMPARE_WITH_TIMEOUT(exported.size(), 1, 5000); QVERIFY(!exported.at(0).at(0).toBool());
        QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), data); file.close();
        const QString sessionId = act.state().value("sessionUuid").toString();
        act.stop(); QVERIFY(!act.active());
        const auto runs = act.closedRuns(0); QCOMPARE(runs.size(), 1);
        QCOMPARE(runs.at(0).toMap().value("uuid").toString(), sessionId);
        previewed.clear(); QVERIFY(act.startRunPartitionPreview(sessionId));
        QTRY_COMPARE_WITH_TIMEOUT(previewed.size(), 1, 5000); QVERIFY(previewed.at(0).at(0).toBool());
        QVariantMap closedGroup;
        for (const auto& item : act.previewResult().value("groups").toList()) {
            const auto g = item.toMap();
            if (g.value("program") == "POTA" && g.value("reference") == "IT-0001" && g.value("day") == "2020-12-31") closedGroup = g;
        }
        QVERIFY(!closedGroup.isEmpty()); exported.clear();
        QVERIFY(act.startPartitionExport(closedGroup, QUrl::fromLocalFile(path)));
        QTRY_COMPARE_WITH_TIMEOUT(exported.size(), 1, 5000); QVERIFY(exported.at(0).at(0).toBool());
        LogDatabase reopened; QVERIFY(reopened.open(dir.filePath("log.sqlite")));
        ActivationController::Context reopenContext; reopenContext.db = &reopened;
        ActivationController restored(std::move(reopenContext)); restored.load(); QVERIFY(!restored.active());
        QCOMPARE(restored.closedRuns(0).at(0).toMap().value("uuid").toString(), sessionId);
        QSignalSpy reopenedPreview(&restored, &ActivationController::previewFinished);
        QVERIFY(restored.startRunPartitionPreview(sessionId));
        QTRY_COMPARE_WITH_TIMEOUT(reopenedPreview.size(), 1, 5000); QVERIFY(reopenedPreview.at(0).at(0).toBool());
        QCOMPARE(restored.previewResult().value("reportedCount").toInt(), 2);
    }
    void closedSessionListingIsPaged()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); QSqlQuery q(db.connection());
        QVERIFY(q.exec("WITH RECURSIVE n(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM n WHERE x<102) INSERT INTO activation_run(uuid,started_at,ended_at,initial_json,last_json) SELECT printf('run-%d',x),'2026-01-01','2026-01-02','{}','{\"title\":\"Test\"}' FROM n"));
        ActivationController::Context ctx; ctx.db = &db; ActivationController act(std::move(ctx));
        const auto first = act.closedRuns(0); QCOMPARE(first.size(), 101);
        QCOMPARE(first.at(0).toMap().value("uuid").toString(), QString("run-102"));
        const auto second = act.closedRuns(first.at(99).toMap().value("rowid").toLongLong());
        QCOMPARE(second.size(), 2); QCOMPARE(second.at(1).toMap().value("uuid").toString(), QString("run-1"));
    }
    void simultaneousProgramReferencesStayIndependent()
    {
        const QVariantMap programs{{"sota", "I/LM-001"}, {"wwff", "IFF-0123"}};
        Activation a = Activation::fromMap({{"active", true}, {"kind", "pota"},
                                             {"reference", "IT-0001,IT-0002"}, {"programs", programs}});
        AdifRecord r{{"CALL", "K1ABC"}, {"POTA_REF", "US-1234"}, {"SOTA_REF", "W2/WE-003"}};
        a.applyTo(r, 0);
        QCOMPARE(r.value("MY_POTA_REF"), QString("IT-0001,IT-0002"));
        QCOMPARE(r.value("MY_SOTA_REF"), QString("I/LM-001"));
        QCOMPARE(r.value("MY_WWFF_REF"), QString("IFF-0123"));
        QCOMPARE(r.value("POTA_REF"), QString("US-1234"));
        QCOMPARE(r.value("SOTA_REF"), QString("W2/WE-003"));
        QCOMPARE(r.value("MY_SIG"), QString("POTA"));
        QCOMPARE(Activation::fromMap(a.toMap()).toMap().value("programs").toMap(), programs);
        AdifRecord already{{"CALL", "K1ABC"}, {"MY_SOTA_REF", "G/LD-003"}, {"WWFF_REF", "KFF-4655"}};
        a.applyTo(already, 0);
        QCOMPARE(already.value("MY_SOTA_REF"), QString("G/LD-003"));
        QCOMPARE(already.value("WWFF_REF"), QString("KFF-4655"));
    }
    void additionalProgramSyntaxIsChecked()
    {
        QVariantMap normalized;
        QString error;
        QVERIFY(Activation::normalizePrograms({{"pota", " it-0001, it-0002@it-25 "}, {"sota", " i/lm-001 "},
                                               {"wwff", " iff-0123 "}, {"iota", " eu-025 "}}, &normalized, &error));
        QCOMPARE(normalized.value("pota").toString(), QString("IT-0001,IT-0002@IT-25"));
        QCOMPARE(normalized.value("sota").toString(), QString("I/LM-001"));
        QCOMPARE(normalized.value("wwff").toString(), QString("IFF-0123"));
        QCOMPARE(normalized.value("iota").toString(), QString("EU-025"));
        QVERIFY(!Activation::normalizePrograms({{"pota", "IT-0001,it-0001"}}, &normalized, &error));
        QVERIFY(!Activation::normalizePrograms({{"pota", "IT-0001,"}}, &normalized, &error));
        QVERIFY(!Activation::normalizePrograms({{"sota", "I/LM-001,I/LM-002"}}, &normalized, &error));
        QVERIFY(!Activation::normalizePrograms({{"wwff", "IFF-123"}}, &normalized, &error));
        QVERIFY(!Activation::normalizePrograms({{"iota", "EU-000"}}, &normalized, &error));
        QVERIFY(!Activation::normalizePrograms({{"unknown", "X-0001"}}, &normalized, &error));
        QVERIFY(!Activation::normalizePrograms({{"sota", 123}}, &normalized, &error));
    }
    void multiProgramSessionPersistsAndOnlyAffectsFutureQsos()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString path = dir.filePath("log.sqlite");
        qint64 firstId = 0, secondId = 0;
        {
            LogDatabase db; QVERIFY(db.open(path));
            ActivationController::Context ctx; ctx.db = &db;
            ActivationController act(std::move(ctx)); act.load();
            QVERIFY(!act.start({{"kind", "pota"}, {"reference", "IT-0001,IT-0002"},
                                {"programs", QVariantMap{{"sota", "I/LM-001,I/LM-002"}}}}).isEmpty());
            QVERIFY(!act.active());
            QVERIFY(!act.start({{"kind", "pota"}, {"reference", "IT-0001"},
                                {"programs", QVariantMap{{"pota", "IT-0002"}}}}).isEmpty());
            QVERIFY(act.start({{"kind", "pota"}, {"reference", "IT-0001,IT-0002"},
                               {"programs", QVariantMap{{"sota", "i/lm-001"}, {"wwff", "iff-0123"}}}}).isEmpty());
            AdifRecord first{{"CALL", "K1ABC"}, {"QSO_DATE", "20261123"}, {"TIME_ON", "100000"}, {"BAND", "20m"}, {"MODE", "CW"}, {"SOTA_REF", "G/LD-003"}};
            act.session().applyTo(first, 0);
            const auto one = db.insertQso(first, "manual", {}, true, 0, false); QCOMPARE(one.status, InsertResult::Status::Inserted); firstId = one.id;
            QVariantMap changed = act.state();
            changed["programs"] = QVariantMap{{"sota", "I/LM-002"}, {"wwff", "IFF-0123"}};
            QVERIFY(act.update(changed).isEmpty());
            AdifRecord second{{"CALL", "K1DEF"}, {"QSO_DATE", "20261123"}, {"TIME_ON", "101000"}, {"BAND", "20m"}, {"MODE", "CW"}};
            act.session().applyTo(second, 0);
            const auto two = db.insertQso(second, "manual", {}, true, 0, false); QCOMPARE(two.status, InsertResult::Status::Inserted); secondId = two.id;
            changed["programs"] = QVariantMap{{"sota", "invalid"}};
            QVERIFY(!act.update(changed).isEmpty());
            QCOMPARE(act.state().value("programs").toMap().value("sota").toString(), QString("I/LM-002"));
            QVariantMap legacyUpdate = act.state(); legacyUpdate.remove("programs");
            QVERIFY(act.update(legacyUpdate).isEmpty());
            QCOMPARE(act.state().value("programs").toMap().value("sota").toString(), QString("I/LM-002"));
            QCOMPARE(db.record(firstId)->value("APP_DECOLOG_ACTIVATION_UUID"), act.state().value("sessionUuid").toString());
            QCOMPARE(db.record(secondId)->value("APP_DECOLOG_ACTIVATION_UUID"), act.state().value("sessionUuid").toString());
            QCOMPARE(db.record(firstId)->value("MY_SOTA_REF"), QString("I/LM-001"));
            QCOMPARE(db.record(firstId)->value("SOTA_REF"), QString("G/LD-003"));
            QCOMPARE(db.record(secondId)->value("MY_SOTA_REF"), QString("I/LM-002"));
        }
        {
            LogDatabase db; QVERIFY(db.open(path));
            ActivationController::Context ctx; ctx.db = &db;
            ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.active());
            QCOMPARE(act.state().value("programs").toMap().value("sota").toString(), QString("I/LM-002"));
            QCOMPARE(db.record(firstId)->value("MY_SOTA_REF"), QString("I/LM-001"));
            QCOMPARE(db.record(secondId)->value("MY_WWFF_REF"), QString("IFF-0123"));
            const QByteArray exported = db.exportAdif();
            LogDatabase imported; QVERIFY(imported.open(":memory:")); QCOMPARE(imported.importAdif(exported).inserted, 2);
            const auto records = adif::parse(imported.exportAdif()).records; QCOMPARE(records.size(), 2);
            QCOMPARE(records.at(0).value("APP_DECOLOG_ACTIVATION_UUID"), act.state().value("sessionUuid").toString());
            QCOMPARE(records.at(0).value("MY_POTA_REF"), QString("IT-0001,IT-0002"));
            QCOMPARE(records.at(0).value("MY_SOTA_REF"), QString("I/LM-001"));
            QCOMPARE(records.at(0).value("MY_WWFF_REF"), QString("IFF-0123"));
            QCOMPARE(records.at(0).value("SOTA_REF"), QString("G/LD-003"));
        }
    }
    void potaFieldsAndFileName()
    {
        Activation a;
        a.active = true;
        a.kind = Activation::Kind::Pota;
        a.reference = "IT-1234";
        a.myGrid = "JN71DC";
        a.tag = "pota";
        QCOMPARE(a.requiredQsos(), 10);

        AdifRecord r{{"CALL", "K1ABC"}, {"BAND", "20m"}, {"MODE", "FT8"}};
        a.applyTo(r, 0);
        // I campi dell'attivatore, non quelli del cacciatore.
        QCOMPARE(r.value("MY_SIG"), QString("POTA"));
        QCOMPARE(r.value("MY_SIG_INFO"), QString("IT-1234"));
        QCOMPARE(r.value("MY_POTA_REF"), QString("IT-1234"));
        QVERIFY(r.value("POTA_REF").isEmpty());
        QCOMPARE(r.value("MY_GRIDSQUARE"), QString("JN71DC"));
        QCOMPARE(r.value("APP_DECOLOG_TAGS"), QString("pota"));
        QCOMPARE(a.exportFileName("IU8LMC/P", QDate(2026, 9, 17)), QString("IU8LMC_P@IT-1234-20260917.adi"));

        // Un campo che il QSO ha gia' non si tocca.
        AdifRecord mine{{"CALL", "K1ABC"}, {"MY_GRIDSQUARE", "JN70AA"}, {"APP_DECOLOG_TAGS", "pota,test"}};
        a.applyTo(mine, 0);
        QCOMPARE(mine.value("MY_GRIDSQUARE"), QString("JN70AA"));
        QCOMPARE(mine.value("APP_DECOLOG_TAGS"), QString("pota,test"));
    }

    void contestSerial()
    {
        Activation a;
        a.active = true;
        a.kind = Activation::Kind::Contest;
        a.contestId = "CQ-WW-SSB";
        a.serialEnabled = true;
        AdifRecord r{{"CALL", "K1ABC"}};
        a.applyTo(r, 7);
        QCOMPARE(r.value("CONTEST_ID"), QString("CQ-WW-SSB"));
        QCOMPARE(r.value("STX"), QString("7"));
        QCOMPARE(r.value("APP_DECOLOG_TAGS"), QString("cq-ww-ssb"));
        QCOMPARE(a.exportFileName("IU8LMC", QDate(2026, 9, 17)), QString("IU8LMC-CQ-WW-SSB-20260917.adi"));

        const Activation back = Activation::fromMap(a.toMap());
        QCOMPARE(back.contestId, a.contestId);
        QVERIFY(back.serialEnabled);
        // Le regole dell'edizione, la rete e il call history restano nella sessione.
        a.sharedSerial = true;
        a.rules = {{"submitHours", 72}};
        a.callHistory = "C:/x/cqww.txt";
        const Activation again = Activation::fromMap(a.toMap());
        QVERIFY(again.sharedSerial);
        QCOMPARE(again.rules.value("submitHours").toInt(), 72);
        QCOMPARE(again.callHistory, QString("C:/x/cqww.txt"));
    }

    void multipleActivationReferencesArePreserved()
    {
        Activation a;
        a.active = true;
        a.kind = Activation::Kind::Pota;
        a.reference = QStringLiteral("IT-0001,IT-0002");
        a.myGrid = QStringLiteral("JN70");

        AdifRecord r{{"CALL", "K1ABC"}};
        a.applyTo(r, 0);
        QCOMPARE(r.value("MY_SIG_INFO"), QStringLiteral("IT-0001,IT-0002"));
        QCOMPARE(r.value("MY_POTA_REF"), QStringLiteral("IT-0001,IT-0002"));

        const Activation restored = Activation::fromMap(a.toMap());
        QCOMPARE(restored.reference, a.reference);
    }

    void multipleActivationReferencesSurviveAdifExport()
    {
        LogDatabase db;
        QVERIFY(db.open(QStringLiteral(":memory:")));

        Activation a;
        a.active = true;
        a.kind = Activation::Kind::Pota;
        a.reference = QStringLiteral("IT-0001,IT-0002");
        a.myGrid = QStringLiteral("JN70");

        AdifRecord first{{"CALL", "K1ABC"}, {"QSO_DATE", "20261015"}, {"TIME_ON", "101500"},
                         {"BAND", "20m"}, {"MODE", "SSB"}};
        AdifRecord second{{"CALL", "W1AW"}, {"QSO_DATE", "20261015"}, {"TIME_ON", "101600"},
                          {"BAND", "40m"}, {"MODE", "CW"}};
        a.applyTo(first, 0);
        a.applyTo(second, 0);
        const auto one = db.insertQso(first, QStringLiteral("manual"), {}, true);
        const auto two = db.insertQso(second, QStringLiteral("manual"), {}, true);
        QCOMPARE(one.status, InsertResult::Status::Inserted);
        QCOMPARE(two.status, InsertResult::Status::Inserted);

        const AdifDocument exported = adif::parse(db.exportAdif(QList<qint64>{one.id, two.id}));
        QCOMPARE(exported.records.size(), 2);
        for (const AdifRecord& record : exported.records) {
            QCOMPARE(record.value(QStringLiteral("MY_SIG_INFO")), QStringLiteral("IT-0001,IT-0002"));
            QCOMPARE(record.value(QStringLiteral("MY_POTA_REF")), QStringLiteral("IT-0001,IT-0002"));
            QCOMPARE(record.value(QStringLiteral("MY_GRIDSQUARE")), QStringLiteral("JN70"));
        }
    }

    void unavailableSharedSerialDoesNotDecorateQso()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ctx.takeSerial=[](int) { return 0; };
        ActivationController act(std::move(ctx));
        QVERIFY(act.start({{"kind","contest"},{"contestId","TEST"},{"serialEnabled",true},{"sharedSerial",true}}).isEmpty());
        AdifRecord record{{"CALL","K1ABC"},{"QSO_DATE","20261212"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"}};
        QVERIFY(!act.applyTo(record)); QVERIFY(record.value("STX").isEmpty()); QCOMPARE(db.qsoCount(),qint64(0));
    }

    void callHistoryAndSharedSerials()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        QTemporaryDir dir;
        const QString file = dir.filePath("cqww.txt");
        QFile f(file);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("!!Order!!,Call,Name,CQZone\nK9ZZZ,BOB,4\n");
        f.close();

        ActivationController::Context ctx;
        ctx.db = &db;
        ctx.stationCall = [] { return QStringLiteral("IU8LMC"); };
        ctx.stationGrid = [] { return QStringLiteral("JN70"); };
        ctx.activeProfileId = [] { return qint64(0); };
        ctx.locate = [](const QString&) { return decolog::core::ContestStation{291, QStringLiteral("NA"), 5, 8}; };
        // La rete che distribuisce i numeri: da' il 100.
        int asked = 0;
        ctx.takeSerial = [&asked](int) { ++asked; return 100; };
        bool shared = false;
        ctx.shareSerials = [&shared](bool on) { shared = on; };
        ActivationController act(std::move(ctx));
        act.load();

        QVERIFY(act.start({{"kind", "contest"}, {"contestId", "CQ-WW-CW"}, {"serialEnabled", true},
                           {"sharedSerial", true}}).isEmpty());
        QVERIFY(shared);
        // Senza call history: la zona dal paese.
        QCOMPARE(act.suggestExchange("K9ZZZ").value("from").toString(), QString("cty"));
        QVERIFY(act.loadCallHistory(QUrl::fromLocalFile(file)).isEmpty());
        QCOMPARE(act.state().value("callHistoryCount").toInt(), 1);
        // Con: la zona che ha mandato l'anno scorso.
        const QVariantMap s = act.suggestExchange("K9ZZZ");
        QCOMPARE(s.value("value").toString(), QString("4"));
        QCOMPARE(s.value("from").toString(), QString("history"));

        // Il numero lo da' la rete, e il contatore riparte da li'.
        AdifRecord r{{"CALL", "K9ZZZ"}, {"QSO_DATE", "20261024"}, {"TIME_ON", "1200"}, {"BAND", "20m"}, {"MODE", "CW"}};
        act.applyTo(r);
        QCOMPARE(r.value("STX"), QString("100"));
        QCOMPARE(asked, 1);
        act.qsoLogged();
        QCOMPARE(act.nextSerial(), 101);

        // Le regole di questa edizione.
        QCOMPARE(act.editionRules().value("bands").toStringList().size(), 6);
        QVariantMap state = act.state();
        state["rules"] = QVariantMap{{"bands", QStringList{"40m", "20m"}}};
        act.update(state);
        QCOMPARE(act.editionRules().value("bands").toStringList(), QStringList({"40m", "20m"}));
        QVERIFY(act.editionRules().value("changed").toBool());
        // Il call history resta dopo un cambio della sessione.
        QCOMPARE(act.state().value("callHistoryCount").toInt(), 1);
        act.stop();
        QVERIFY(!shared);
    }

    void theScoreReadsTheExchangeAndFollowsTheLog()
    {
        // Il punteggio adesso si calcola una volta e si tiene in memoria: la
        // prova guarda che lo scambio ricevuto arrivi al conto (sta fra i campi
        // ADIF in piu', non in una colonna) e che un QSO corretto fuori dalla
        // sessione faccia rifare il conto invece di lasciarlo vecchio.
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        ActivationController::Context ctx;
        ctx.db = &db;
        ctx.stationCall = [] { return QStringLiteral("IU8LMC"); };
        ctx.stationGrid = [] { return QStringLiteral("JN70"); };
        ctx.activeProfileId = [] { return qint64(0); };
        ctx.station = [] { return decolog::core::ContestStation{248, QStringLiteral("EU"), 15, 28}; };
        ActivationController act(std::move(ctx));
        act.load();
        QVERIFY(act.start({{"kind", "contest"}, {"contestId", "IARU-HF"}}).isEmpty());

        auto log = [&db, &act](const char* call, int dxcc, const char* cont, int ituz, const char* srx) {
            AdifRecord r{{"CALL", call}, {"QSO_DATE", QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                         {"TIME_ON", QDateTime::currentDateTimeUtc().toString("hhmmss")},
                         {"BAND", "20m"}, {"MODE", "CW"}, {"DXCC", QString::number(dxcc)},
                         {"CONT", cont}, {"ITUZ", QString::number(ituz)},
                         {"SRX", srx}, {"SRX_STRING", srx}};
            act.applyTo(r);
            const auto res = db.insertQso(r, "manual", {}, true);
            if (res.status == InsertResult::Status::Inserted)
                act.qsoLogged();
            return res;
        };

        // Una stazione HQ: si riconosce solo dallo scambio, "DARC" al posto
        // della zona. Se lo scambio non arrivasse al conto, varrebbe 3 punti
        // (stesso continente, altra zona) invece di 1, e porterebbe una zona
        // invece del moltiplicatore HQ.
        const auto hq = log("DA0HQ", 230, "EU", 28, "DARC");
        QCOMPARE(hq.status, InsertResult::Status::Inserted);
        QVariantMap score = act.score();
        QCOMPARE(score.value("points").toInt(), 1);
        QCOMPARE(score.value("multipliers").toInt(), 1);

        // Un americano: 5 punti e una zona nuova.
        QCOMPARE(log("W1AW", 291, "NA", 8, "8").status, InsertResult::Status::Inserted);
        score = act.score();
        QCOMPARE(score.value("points").toInt(), 6);
        QCOMPARE(score.value("multipliers").toInt(), 2);
        QCOMPARE(score.value("score").toInt(), 12);

        // Il QSO della HQ viene cancellato da un'altra parte del programma (la
        // tabella del log): la sessione non ne sa niente finche' non le si
        // dice che il log e' cambiato. Da li' il conto dev'essere quello nuovo.
        QSqlQuery q(db.connection());
        QVERIFY(q.exec(QStringLiteral("UPDATE qso SET deleted = 1 WHERE id = %1").arg(hq.id)));
        act.invalidateScore();
        score = act.score();
        QCOMPARE(score.value("points").toInt(), 5);
        QCOMPARE(score.value("multipliers").toInt(), 1);
    }

    void theExchangeIsSuggestedWhileTypingTheCall()
    {
        // Si scrive il nominativo e lo scambio si riempie da solo: la zona dal
        // paese, o quello che la stazione ha mandato l'ultima volta. Il
        // progressivo non si puo' sapere, e non si inventa.
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        // Un QSO di un anno fa con I2XYZ, nel 40/80: mando' MI.
        QVERIFY(db.insertQso({{"CALL", "I2XYZ"}, {"QSO_DATE", "20250105"}, {"TIME_ON", "0800"},
                              {"BAND", "40m"}, {"MODE", "SSB"}, {"DXCC", "248"},
                              {"CONTEST_ID", "ARI-40-80"}, {"SRX_STRING", "MI"}}, "import").status
                == InsertResult::Status::Inserted);
        // Uno con I8ABC, fuori dai contest, con la provincia nel campo STATE.
        QVERIFY(db.insertQso({{"CALL", "I8ABC"}, {"QSO_DATE", "20250301"}, {"TIME_ON", "0900"},
                              {"BAND", "20m"}, {"MODE", "FT8"}, {"DXCC", "248"}, {"STATE", "NA"}},
                             "import").status == InsertResult::Status::Inserted);
        // Una HQ nella IARU dell'anno scorso: mando' la sigla della societa'.
        QVERIFY(db.insertQso({{"CALL", "DA0HQ"}, {"QSO_DATE", "20250712"}, {"TIME_ON", "1300"},
                              {"BAND", "20m"}, {"MODE", "CW"}, {"DXCC", "230"}, {"ITUZ", "28"},
                              {"CONTEST_ID", "IARU-HF"}, {"SRX_STRING", "DARC"}}, "import").status
                == InsertResult::Status::Inserted);

        // W3RT nel CQ WW RTTY: zona e stato. W6XX fuori dai contest, con lo STATE.
        QVERIFY(db.insertQso({{"CALL", "W3RT"}, {"QSO_DATE", "20250927"}, {"TIME_ON", "1000"},
                              {"BAND", "20m"}, {"MODE", "RTTY"}, {"DXCC", "291"},
                              {"CONTEST_ID", "CQ-WW-RTTY"}, {"SRX_STRING", "05 PA"}}, "import").status
                == InsertResult::Status::Inserted);
        QVERIFY(db.insertQso({{"CALL", "W6XX"}, {"QSO_DATE", "20250401"}, {"TIME_ON", "1000"},
                              {"BAND", "20m"}, {"MODE", "FT8"}, {"DXCC", "291"}, {"STATE", "CA"}},
                             "import").status == InsertResult::Status::Inserted);

        ActivationController::Context ctx;
        ctx.db = &db;
        ctx.stationCall = [] { return QStringLiteral("IU8LMC"); };
        ctx.stationGrid = [] { return QStringLiteral("JN70"); };
        ctx.activeProfileId = [] { return qint64(0); };
        ctx.station = [] { return decolog::core::ContestStation{248, QStringLiteral("EU"), 15, 28}; };
        ctx.locate = [](const QString& call) {
            if (call.startsWith(QStringLiteral("W")))
                return decolog::core::ContestStation{291, QStringLiteral("NA"), 5, 8};
            if (call.startsWith(QStringLiteral("I")))
                return decolog::core::ContestStation{248, QStringLiteral("EU"), 15, 28};
            if (call.startsWith(QStringLiteral("D")))
                return decolog::core::ContestStation{230, QStringLiteral("EU"), 14, 28};
            return decolog::core::ContestStation{};
        };
        ActivationController act(std::move(ctx));
        act.load();

        // CQ WW RTTY: la zona e, per gli americani, lo stato: dalla gara
        // dell'anno scorso o dallo STATE del log. Un europeo solo la zona.
        QVERIFY(act.start({{"kind", "contest"}, {"contestId", "CQ-WW-RTTY"}}).isEmpty());
        QCOMPARE(act.suggestExchange(QStringLiteral("W3RT")).value("value").toString(), QString("5 PA"));
        QCOMPARE(act.suggestExchange(QStringLiteral("W6XX")).value("value").toString(), QString("5 CA"));
        QCOMPARE(act.suggestExchange(QStringLiteral("DL9ZZT")).value("value").toString(), QString("14"));
        act.stop();
        // E lo "05 PA" del RTTY vale zona 5 anche per il CQ WW in CW.
        QVERIFY(act.start({{"kind", "contest"}, {"contestId", "CQ-WW-CW"}}).isEmpty());
        QCOMPARE(act.suggestExchange(QStringLiteral("W3RT")).value("value").toString(), QString("5"));
        act.stop();

        // CQ WW: la zona CQ dal paese.
        QVERIFY(act.start({{"kind", "contest"}, {"contestId", "CQ-WW-CW"}}).isEmpty());
        QVariantMap s = act.suggestExchange(QStringLiteral("W1AW"));
        QCOMPARE(s.value("value").toString(), QString("5"));
        QCOMPARE(s.value("from").toString(), QString("cty"));
        act.stop();

        // IARU: la HQ ha mandato DARC, e DARC si suggerisce; un americano la
        // sua zona ITU.
        QVERIFY(act.start({{"kind", "contest"}, {"contestId", "IARU-HF"}}).isEmpty());
        s = act.suggestExchange(QStringLiteral("DA0HQ"));
        QCOMPARE(s.value("value").toString(), QString("DARC"));
        QCOMPARE(s.value("from").toString(), QString("log"));
        QCOMPARE(act.suggestExchange(QStringLiteral("W1AW")).value("value").toString(), QString("8"));
        act.stop();

        // 40/80: la provincia di un QSO di gara, o quella del campo STATE.
        QVERIFY(act.start({{"kind", "contest"}, {"contestId", "ARI-40-80"}}).isEmpty());
        s = act.suggestExchange(QStringLiteral("I2XYZ"));
        QCOMPARE(s.value("value").toString(), QString("MI"));
        QCOMPARE(s.value("from").toString(), QString("log"));
        QCOMPARE(act.suggestExchange(QStringLiteral("I8ABC")).value("value").toString(), QString("NA"));
        // Un italiano mai lavorato: non si sa, e non si indovina.
        QVERIFY(act.suggestExchange(QStringLiteral("I1NEW")).value("value").toString().isEmpty());
        act.stop();

        // WPX: il progressivo non si puo' sapere prima.
        QVERIFY(act.start({{"kind", "contest"}, {"contestId", "CQ-WPX-CW"}}).isEmpty());
        QVERIFY(act.suggestExchange(QStringLiteral("W1AW")).value("value").toString().isEmpty());
        act.stop();
    }

    void contestFlagsContactsWithUnknownGeography()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        ActivationController::Context ctx;
        ctx.db = &db;
        ctx.station = [] { return decolog::core::ContestStation{248, QStringLiteral("EU"), 15, 28}; };
        bool known = false;
        ctx.locate = [&known](const QString&) {
            return known ? decolog::core::ContestStation{291, QStringLiteral("NA"), 5, 8}
                         : decolog::core::ContestStation{};
        };
        ActivationController act(std::move(ctx));
        act.load();
        QVERIFY(act.start({{"kind", "contest"}, {"contestId", "CQ-WW-CW"}}).isEmpty());
        AdifRecord record{{"CALL", "K1ABC"}, {"QSO_DATE", QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                          {"TIME_ON", QDateTime::currentDateTimeUtc().toString("hhmmss")},
                          {"BAND", "20m"}, {"MODE", "CW"}};
        act.applyTo(record);
        const auto inserted = db.insertQso(record, "fixture", {}, true);
        QVERIFY(inserted.id > 0);
        act.qsoLogged();
        const auto score = act.score();
        QCOMPARE(score.value("geographyReview").toInt(), 1);
        QCOMPARE(score.value("points").toInt(), 0);
        const auto spot = act.spotValue("K2ABC", "20m", "CW");
        QVERIFY(!spot.value("pointsKnown").toBool());
        QCOMPARE(spot.value("points").toInt(), 0);
        known = true;
        const auto locatedSpot = act.spotValue("K2ABC", "20m", "CW");
        QVERIFY(locatedSpot.value("pointsKnown").toBool());
        QCOMPARE(locatedSpot.value("points").toInt(), 3);
        act.qsoLogged();
        const auto corrected = act.score();
        QCOMPARE(corrected.value("geographyReview").toInt(), 0);
        QCOMPARE(corrected.value("points").toInt(), 3);
    }

    void iaruSessionFlagsMissingGeography()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        ActivationController::Context ctx; ctx.db = &db;
        ctx.station = [] { return decolog::core::ContestStation{248, QStringLiteral("EU"), 15, 28}; };
        bool known = false;
        ctx.locate = [&known](const QString&) {
            return known ? decolog::core::ContestStation{291, QStringLiteral("NA"), 5, 8}
                         : decolog::core::ContestStation{};
        };
        ActivationController act(std::move(ctx)); act.load();
        QVERIFY(act.start({{"kind", "contest"}, {"contestId", "IARU-HF"}}).isEmpty());
        AdifRecord record{{"CALL", "K1ABC"}, {"QSO_DATE", QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                          {"TIME_ON", QDateTime::currentDateTimeUtc().toString("hhmmss")},
                          {"BAND", "20m"}, {"MODE", "CW"}, {"SRX_STRING", "8"}};
        act.applyTo(record); QVERIFY(db.insertQso(record, "fixture", {}, true).id > 0);
        act.qsoLogged();
        QCOMPARE(act.score().value("geographyReview").toInt(), 1);
        QCOMPARE(act.score().value("points").toInt(), 0);
        known = true; act.qsoLogged();
        QCOMPARE(act.score().value("geographyReview").toInt(), 0);
        QCOMPARE(act.score().value("points").toInt(), 5);
    }

    void iaruSessionRejectsMalformedExchange()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        ActivationController::Context ctx; ctx.db = &db;
        ctx.station = [] { return decolog::core::ContestStation{248, QStringLiteral("EU"), 15, 28}; };
        ctx.locate = [](const QString&) { return decolog::core::ContestStation{291, QStringLiteral("NA"), 5, 8}; };
        ActivationController act(std::move(ctx)); act.load();
        QVERIFY(act.start({{"kind", "contest"}, {"contestId", "IARU-HF"}}).isEmpty());
        AdifRecord bad{{"CALL", "K1ABC"}, {"QSO_DATE", QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                       {"TIME_ON", QDateTime::currentDateTimeUtc().toString("hhmmss")},
                       {"BAND", "20m"}, {"MODE", "CW"}, {"SRX_STRING", "??"}};
        act.applyTo(bad); QVERIFY(db.insertQso(bad, "fixture", {}, true).id > 0);
        act.qsoLogged();
        QCOMPARE(act.score().value("geographyReview").toInt(), 1);
        QCOMPARE(act.score().value("points").toInt(), 0);
        QCOMPARE(act.score().value("multipliers").toInt(), 0);
        AdifRecord good = bad; good.set("CALL", "K2ABC"); good.set("SRX_STRING", "8");
        QVERIFY(db.insertQso(good, "fixture", {}, true).id > 0);
        act.qsoLogged();
        QCOMPARE(act.score().value("geographyReview").toInt(), 1);
        QCOMPARE(act.score().value("points").toInt(), 5);
        QCOMPARE(act.score().value("multipliers").toInt(), 1);
    }

    void contestDoesNotMixConflictingGeographicSources()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        ActivationController::Context ctx;
        ctx.db = &db;
        ctx.station = [] { return decolog::core::ContestStation{248, QStringLiteral("EU"), 15, 28}; };
        bool matching = false;
        ctx.locate = [&matching](const QString&) {
            return matching ? decolog::core::ContestStation{291, QStringLiteral("NA"), 5, 8}
                            : decolog::core::ContestStation{339, QStringLiteral("AS"), 25, 45};
        };
        ActivationController act(std::move(ctx));
        act.load();
        QVERIFY(act.start({{"kind", "contest"}, {"contestId", "CQ-WW-CW"}}).isEmpty());
        AdifRecord record{{"CALL", "K1ABC"}, {"QSO_DATE", QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                          {"TIME_ON", QDateTime::currentDateTimeUtc().toString("hhmmss")},
                          {"BAND", "20m"}, {"MODE", "CW"}, {"DXCC", "291"}};
        act.applyTo(record);
        QVERIFY(db.insertQso(record, "fixture", {}, true).id > 0);
        act.qsoLogged();
        QCOMPARE(act.score().value("geographyReview").toInt(), 1);
        QCOMPARE(act.score().value("points").toInt(), 0);
        matching = true;
        act.qsoLogged();
        QCOMPARE(act.score().value("geographyReview").toInt(), 0);
        QCOMPARE(act.score().value("points").toInt(), 3);
        AdifRecord other{{"CALL", "K2ABC"}, {"QSO_DATE", QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                         {"TIME_ON", QDateTime::currentDateTimeUtc().toString("hhmmss")},
                         {"BAND", "20m"}, {"MODE", "CW"}, {"CONT", "EU"}};
        act.applyTo(other);
        QVERIFY(db.insertQso(other, "fixture", {}, true).id > 0);
        act.qsoLogged();
        QCOMPARE(act.score().value("geographyReview").toInt(), 1);
        QCOMPARE(act.score().value("points").toInt(), 3);
    }

    void cqwwMissingExchangeDoesNotInventScoredZone()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ctx.locate=[](const QString&) { return ContestStation{291,QStringLiteral("NA"),5,8}; };
        ActivationController act(std::move(ctx)); act.load();
        QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty());
        AdifRecord r{{"CALL","K1AAA"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                     {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","CW"},
                     {"DXCC","291"},{"CONT","NA"},{"CQZ","5"}};
        act.applyTo(r); const auto result=db.insertQso(r,"fixture",{},true); QVERIFY(result.id>0); act.qsoLogged();
        QTemporaryDir output; QVERIFY(output.isValid()); const QString path=output.filePath("cqww.cbr");
        QCOMPARE(act.score().value("exchangeReview").toInt(),1);
        QCOMPARE(act.score().value("multipliers").toInt(),1);
        QVERIFY(act.exportCabrillo(QUrl::fromLocalFile(path),{{"callsign","IK2XYZ"},{"automaticScore",true}}).isEmpty());
        { QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); QVERIFY(!file.readAll().contains("CLAIMED-SCORE:")); }
        r.set("SRX_STRING","99"); QCOMPARE(db.updateQso(result.id,r).status,InsertResult::Status::Inserted); act.qsoLogged();
        QCOMPARE(act.score().value("exchangeReview").toInt(),1); QCOMPARE(act.score().value("multipliers").toInt(),1);
        r.set("SRX_STRING","3"); QCOMPARE(db.updateQso(result.id,r).status,InsertResult::Status::Inserted); act.qsoLogged();
        QCOMPARE(act.score().value("exchangeReview").toInt(),0);
        QCOMPARE(act.score().value("multipliers").toInt(),2);
        QVERIFY(act.exportCabrillo(QUrl::fromLocalFile(path),{{"callsign","IK2XYZ"},{"automaticScore",true}}).isEmpty());
        { QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); QVERIFY(file.readAll().contains("CLAIMED-SCORE: 6")); }
    }

    void cqwwRttyRequiresReceivedWveLocation()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ctx.locate=[](const QString&) { return ContestStation{291,QStringLiteral("NA"),5,8}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-RTTY"}}).isEmpty());
        AdifRecord r{{"CALL","K1AAA"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                     {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","RTTY"},
                     {"DXCC","291"},{"CONT","NA"},{"CQZ","5"},{"STATE","MA"},{"SRX_STRING","05"}};
        act.applyTo(r); const auto result=db.insertQso(r,"fixture",{},true); QVERIFY(result.id>0); act.qsoLogged();
        QCOMPARE(act.score().value("exchangeReview").toInt(),1); QCOMPARE(act.score().value("multipliers").toInt(),2);
        r.set("SRX_STRING","05 ON"); QCOMPARE(db.updateQso(result.id,r).status,InsertResult::Status::Inserted); act.qsoLogged();
        QCOMPARE(act.score().value("exchangeReview").toInt(),1); QCOMPARE(act.score().value("multipliers").toInt(),2);
        r.set("SRX_STRING","05 MA"); QCOMPARE(db.updateQso(result.id,r).status,InsertResult::Status::Inserted); act.qsoLogged();
        QCOMPARE(act.score().value("exchangeReview").toInt(),0); QCOMPARE(act.score().value("multipliers").toInt(),3);
    }

    void cqwwRttyExportUsesReviewedStationExchange()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ctx.locate=[](const QString&) { return ContestStation{230,QStringLiteral("EU"),14,28}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-RTTY"}}).isEmpty());
        AdifRecord r{{"CALL","DL9ZZT"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                     {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","RTTY"},
                     {"DXCC","230"},{"CONT","EU"},{"CQZ","14"},{"FREQ","14.080"},{"SRX_STRING","14"},
                     {"RST_SENT","599"},{"RST_RCVD","599"}};
        act.applyTo(r); const auto inserted=db.insertQso(r,"fixture",{},true); QVERIFY(inserted.id>0); act.qsoLogged();
        const auto before=db.record(inserted.id); QVERIFY(before); const QString originalSent=before->value("STX_STRING");
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto url=QUrl::fromLocalFile(dir.filePath("rtty.cbr"));
        QVariantMap info{{"callsign","IK2XYZ"},{"location","DX"},{"automaticScore",true}};
        QVERIFY(!act.exportCabrillo(url,info).isEmpty());
        info.insert("rttySentExchange","15 DX"); QVERIFY(act.exportCabrillo(url,info).isEmpty());
        QFile file(url.toLocalFile()); QVERIFY(file.open(QIODevice::ReadOnly)); const auto exported=file.readAll();
        QVERIFY(exported.contains("CATEGORY-MODE: RTTY")); QVERIFY(QString::fromUtf8(exported).contains(QRegularExpression("15 DX\\s+DL9ZZT\\s+599\\s+14 DX")));
        const auto stored=db.record(inserted.id); QVERIFY(stored); QCOMPARE(stored->value("STX_STRING"),originalSent); QCOMPARE(stored->value("SRX_STRING"),QString("14"));
        info.insert("categoryOperator","MULTI-OP"); info.insert("categoryTransmitter","TWO");
        QVERIFY(!act.exportCabrillo(url,info).isEmpty());
        auto updated=*stored; updated.set("APP_DECOLOG_CONTEST_TX_ID","1");
        QCOMPARE(db.updateQso(inserted.id,updated).status,InsertResult::Status::Inserted); act.qsoLogged();
        QVERIFY(act.exportCabrillo(url,info).isEmpty()); file.close(); QVERIFY(file.open(QIODevice::ReadOnly));
        const auto multi=file.readAll(); QVERIFY(multi.contains("CATEGORY-OPERATOR: MULTI-OP")); QVERIFY(QString::fromUtf8(multi).contains(QRegularExpression("14 DX\\s+1\\n")));
    }

    void cqwwRttyDxPlaceholderMatchesExportReview()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ctx.locate=[](const QString&) { return ContestStation{230,QStringLiteral("EU"),14,28}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-RTTY"}}).isEmpty());
        AdifRecord r{{"CALL","DL9ZZT"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                     {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","RTTY"},
                     {"DXCC","230"},{"CONT","EU"},{"CQZ","14"},{"SRX_STRING","14 DX"}};
        act.applyTo(r); const auto inserted=db.insertQso(r,"fixture",{},true); QVERIFY(inserted.id>0); act.qsoLogged();
        QCOMPARE(act.score().value("exchangeReview").toInt(),0); QCOMPARE(act.score().value("multipliers").toInt(),2);
        r.set("SRX_STRING","14 MA"); QCOMPARE(db.updateQso(inserted.id,r).status,InsertResult::Status::Inserted); act.qsoLogged();
        QCOMPARE(act.score().value("exchangeReview").toInt(),1);
    }

    void contestExchangeReviewPagesAndRejectsChangedScore()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ctx.locate=[](const QString&) { return ContestStation{291,QStringLiteral("NA"),5,8}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty());
        for (int i=0;i<101;++i) {
            AdifRecord r{{"CALL",QStringLiteral("K1X%1").arg(i)},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                         {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","CW"},{"DXCC","291"},{"CONT","NA"}};
            act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0);
        }
        act.qsoLogged(); QCOMPARE(act.score().value("exchangeReview").toInt(),101);
        const auto first=act.exchangeReviewPage(0); QVERIFY(first.value("ok").toBool()); QCOMPARE(first.value("rows").toList().size(),100); QVERIFY(first.value("hasMore").toBool());
        const auto second=act.exchangeReviewPage(100,first.value("version").toString()); QVERIFY(second.value("ok").toBool()); QCOMPARE(second.value("rows").toList().size(),1);
        QVERIFY(act.isGeographyReviewCurrent(second.value("rows").toList().first().toMap()));
        act.qsoLogged(); QVERIFY(!act.exchangeReviewPage(100,first.value("version").toString()).value("ok").toBool());
    }

    void contestFlagsRecordedContinentConflictingWithSameDxccLookup()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ctx.locate=[](const QString&) { return ContestStation{291,QStringLiteral("NA"),5,8}; };
        ActivationController act(std::move(ctx)); act.load();
        QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty());
        for (const auto& test : {qMakePair(QStringLiteral("K1AAA"),QStringLiteral("EU")),qMakePair(QStringLiteral("K1BBB"),QStringLiteral("NA"))}) {
            AdifRecord r{{"CALL",test.first},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                         {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","CW"},
                         {"DXCC","291"},{"CONT",test.second}};
            act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true).id>0);
        }
        act.qsoLogged(); const auto score=act.score();
        QCOMPARE(score.value("geographyReview").toInt(),1); QCOMPARE(score.value("points").toInt(),3);
        const auto stored=db.record(db.latestIds("K1AAA",1).first()); QVERIFY(stored); QCOMPARE(stored->value("CONT"),QString("EU"));
        const auto rows=score.value("geographyReviewRows").toList(); QCOMPARE(rows.size(),1);
        const auto row=rows.first().toMap(); QCOMPARE(row.value("call").toString(),QString("K1AAA"));
        QCOMPARE(row.value("recordedContinent").toString(),QString("EU"));
        QCOMPARE(row.value("lookupContinent").toString(),QString("NA"));
        QVERIFY(row.value("conflict").toBool()); QVERIFY(act.isGeographyReviewCurrent(row));
        QSqlQuery changed(db.connection()); QVERIFY(changed.exec("UPDATE qso SET revision=revision+1 WHERE id="+row.value("id").toString()));
        QVERIFY(!act.isGeographyReviewCurrent(row));
    }

    void contestConflictDoesNotInflateMultiplierOrScore()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ctx.locate=[](const QString& call) { return call==QLatin1String("K1AAA") ? ContestStation{291,QStringLiteral("NA"),5,8} : ContestStation{339,QStringLiteral("AS"),25,45}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty());
        for (const auto& test : {qMakePair(QStringLiteral("K1AAA"),QStringLiteral("291")),qMakePair(QStringLiteral("JA1AAA"),QStringLiteral("339"))}) {
            AdifRecord r{{"CALL",test.first},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                         {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","CW"},
                         {"DXCC",test.second},{"CONT",test.first==QLatin1String("K1AAA") ? QStringLiteral("EU") : QStringLiteral("AS")}};
            act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true).id>0);
        }
        act.qsoLogged(); const auto score=act.score();
        QCOMPARE(score.value("geographyReview").toInt(),1); QCOMPARE(score.value("points").toInt(),3);
        QCOMPARE(score.value("multipliers").toInt(),1); QCOMPARE(score.value("score").toLongLong(),qint64(3));
    }

    void contestGeographyAcceptanceIsGuardedAndBoundToReviewedData()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); QString lookup=QStringLiteral("NA");
        int notifications=0; qint64 notifiedId=0; bool storedAtNotification=false;
        ActivationController::Context ctx; ctx.db=&db;
        ctx.contestGeographySaved=[&](qint64 id) { ++notifications; notifiedId=id; const auto saved=db.record(id);
            storedAtNotification=saved && !saved->value("APP_DECOLOG_CONTEST_GEOGRAPHY_REVIEW").isEmpty(); };
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ctx.locate=[&](const QString&) { return ContestStation{291,lookup,5,8}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty());
        AdifRecord r{{"CALL","K1AAA"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                     {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","CW"},
                     {"DXCC","291"},{"CONT","EU"}};
        act.applyTo(r); const auto inserted=db.insertQso(r,"fixture",{},true); QVERIFY(inserted.id>0); act.qsoLogged();
        const auto initialMeta=db.meta(inserted.id); QVERIFY(initialMeta); QVERIFY(db.markSynced(inserted.id,initialMeta->revision));
        QCOMPARE(db.dirtyCount(),0);
        QCOMPARE(act.score().value("points").toInt(),0);
        auto page=act.geographyReviewPage(0); auto row=page.value("rows").toList().first().toMap();
        QVERIFY(!act.acceptContestGeography(row,QStringLiteral("wrong")).isEmpty());
        lookup=QStringLiteral("AS"); QVERIFY(!act.acceptContestGeography(row,page.value("version").toString()).isEmpty());
        QCOMPARE(notifications,0); QCOMPARE(db.dirtyCount(),0);
        lookup=QStringLiteral("NA"); QVERIFY(act.acceptContestGeography(row,page.value("version").toString()).isEmpty());
        QCOMPARE(notifications,1); QCOMPARE(notifiedId,inserted.id); QVERIFY(storedAtNotification); QCOMPARE(db.dirtyCount(),1);
        QCOMPARE(act.score().value("geographyReview").toInt(),0); QCOMPARE(act.score().value("points").toInt(),1);
        QVERIFY(!act.acceptContestGeography(row,page.value("version").toString()).isEmpty());
        lookup=QStringLiteral("AS"); act.qsoLogged(); QCOMPARE(act.score().value("geographyReview").toInt(),1);
        QCOMPARE(act.score().value("points").toInt(),0);
        lookup=QStringLiteral("NA"); act.qsoLogged(); QCOMPARE(act.score().value("geographyReview").toInt(),0);
        auto edited=db.record(inserted.id); QVERIFY(edited); edited->set(QStringLiteral("CALL"),QStringLiteral("K1BBB"));
        QCOMPARE(db.updateQso(inserted.id,*edited).status,InsertResult::Status::Inserted);
        act.qsoLogged(); QCOMPARE(act.score().value("geographyReview").toInt(),1);
        auto updatedPage=act.geographyReviewPage(0); auto updatedRow=updatedPage.value("rows").toList().first().toMap();
        QSqlQuery bump(db.connection()); QVERIFY(bump.exec(QStringLiteral("UPDATE qso SET revision=revision+1 WHERE id=%1").arg(inserted.id)));
        QVERIFY(!act.acceptContestGeography(updatedRow,updatedPage.value("version").toString()).isEmpty());
        QCOMPARE(notifications,1);
    }

    void contestGeographyAcceptanceSurvivesReopenButNotDifferentSession()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("contest.sqlite");
        qint64 id=0; QString firstSession;
        const auto configure=[](LogDatabase* db) {
            ActivationController::Context ctx; ctx.db=db;
            ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
            ctx.locate=[](const QString&) { return ContestStation{291,QStringLiteral("NA"),5,8}; };
            return ctx;
        };
        {
            LogDatabase db; QVERIFY(db.open(path)); ActivationController act(configure(&db)); act.load();
            QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty()); firstSession=act.session().sessionUuid;
            AdifRecord r{{"CALL","K1AAA"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                         {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","CW"},
                         {"DXCC","291"},{"CONT","EU"}};
            act.applyTo(r); id=db.insertQso(r,"fixture",{},true).id; QVERIFY(id>0); act.qsoLogged();
            QCOMPARE(act.score().value("points").toInt(),0);
            const auto page=act.geographyReviewPage(0); QVERIFY(act.acceptContestGeography(page.value("rows").toList().first().toMap(),page.value("version").toString()).isEmpty());
            QCOMPARE(act.score().value("points").toInt(),1);
        }
        {
            LogDatabase db; QVERIFY(db.open(path)); ActivationController act(configure(&db)); act.load();
            QCOMPARE(act.session().sessionUuid,firstSession); QCOMPARE(act.score().value("points").toInt(),1);
            auto state=act.state(); state.insert("contestId","CQ-WPX-CW"); QVERIFY(act.update(state).isEmpty());
            QCOMPARE(act.score().value("geographyReview").toInt(),1);
            state=act.state(); state.insert("contestId","CQ-WW-CW"); QVERIFY(act.update(state).isEmpty());
            QCOMPARE(act.score().value("points").toInt(),1);
            auto record=db.record(id); QVERIFY(record);
            const auto encoded=adif::writeDocument({{}, {*record}}); const auto decoded=adif::parse(encoded);
            QCOMPARE(decoded.records.size(),1);
            QCOMPARE(decoded.records.first().value("APP_DECOLOG_CONTEST_GEOGRAPHY_REVIEW"),record->value("APP_DECOLOG_CONTEST_GEOGRAPHY_REVIEW"));
            act.stop(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty());
            QVERIFY(act.session().sessionUuid!=firstSession);
            record->set("APP_DECOLOG_ACTIVATION_UUID",act.session().sessionUuid);
            QCOMPARE(db.updateQso(id,*record).status,InsertResult::Status::Inserted); act.qsoLogged();
            QCOMPARE(act.score().value("points").toInt(),0); QCOMPARE(act.score().value("geographyReview").toInt(),1);
        }
    }

    void contestGeographySourceRefreshInvalidatesScoreAndMultiplierViews()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); QString lookup=QStringLiteral("NA");
        ActivationController::Context ctx; ctx.db=&db;
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ctx.locate=[&](const QString&) { return ContestStation{291,lookup,5,8}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty());
        AdifRecord r{{"CALL","K1AAA"},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                     {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","CW"},
                     {"DXCC","291"},{"CONT","EU"},{"CQZ","5"},{"SRX_STRING","5"}};
        act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true).id>0); act.qsoLogged();
        const auto page=act.geographyReviewPage(0); QVERIFY(act.acceptContestGeography(page.value("rows").toList().first().toMap(),page.value("version").toString()).isEmpty());
        QCOMPARE(act.score().value("points").toInt(),1);
        QVERIFY(!act.spotValue("K1BBB","20m","CW").value("newMultiplier").toBool());
        lookup=QStringLiteral("AS");
        // A cached calculation remains unchanged until the country source signals replacement.
        QCOMPARE(act.score().value("points").toInt(),1);
        QSignalSpy changed(&act,&ActivationController::changed); act.geographySourceChanged(); QCOMPARE(changed.count(),1);
        QCOMPARE(act.score().value("points").toInt(),0); QCOMPARE(act.score().value("geographyReview").toInt(),1);
        QVERIFY(act.spotValue("K1BBB","20m","CW").value("newMultiplier").toBool());
        QVERIFY(!act.geographyReviewPage(0,page.value("version").toString()).value("ok").toBool());
    }

    void contestScoreLooksUpEachCallOncePerRecalculation()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        int lookups=0; bool changed=false;
        ctx.locate=[&](const QString&) { ++lookups; return ContestStation{291,changed ? QStringLiteral("AS") : QStringLiteral("NA"),5,8}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty());
        for (const auto& test : {qMakePair(QStringLiteral("K1AAA"),QStringLiteral("NA")),qMakePair(QStringLiteral("K1AAA"),QStringLiteral("EU")),qMakePair(QStringLiteral("K1BBB"),QStringLiteral("NA"))}) {
            AdifRecord r{{"CALL",test.first},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                         {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","CW"},
                         {"DXCC","291"},{"CONT",test.second}};
            act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0);
        }
        act.qsoLogged(); lookups=0; const auto first=act.score();
        QCOMPARE(lookups,2); QCOMPARE(first.value("geographyReview").toInt(),1); QCOMPARE(first.value("points").toInt(),6);
        changed=true; act.qsoLogged(); lookups=0; const auto second=act.score();
        QCOMPARE(lookups,2); QCOMPARE(second.value("geographyReview").toInt(),3); QCOMPARE(second.value("points").toInt(),0);
    }

    void contestGeographyReviewPagesAndRejectsChangedScore()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
        ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
        ctx.locate=[](const QString&) { return ContestStation{291,QStringLiteral("NA"),5,8}; };
        ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty());
        for (int i=0;i<101;++i) {
            AdifRecord r{{"CALL",QStringLiteral("K1AAA")},{"QSO_DATE",QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                         {"TIME_ON",QDateTime::currentDateTimeUtc().toString("hhmmss")},{"BAND","20m"},{"MODE","CW"},
                         {"DXCC","291"},{"CONT","EU"}};
            act.applyTo(r); QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0);
        }
        act.qsoLogged(); const auto first=act.geographyReviewPage(0); QVERIFY(first.value("ok").toBool());
        QCOMPARE(first.value("total").toInt(),101); QCOMPARE(first.value("rows").toList().size(),100); QVERIFY(first.value("hasMore").toBool());
        const QString version=first.value("version").toString(); const auto last=act.geographyReviewPage(100,version);
        QVERIFY(last.value("ok").toBool()); QCOMPARE(last.value("rows").toList().size(),1); QVERIFY(!last.value("hasMore").toBool());
        QVERIFY(act.isGeographyReviewCurrent(last.value("rows").toList().first().toMap()));
        QVERIFY(!act.geographyReviewPage(-1).value("ok").toBool()); QVERIFY(!act.geographyReviewPage(102).value("ok").toBool());
        act.qsoLogged(); QVERIFY(!act.geographyReviewPage(100,version).value("ok").toBool());
        const auto refreshed=act.geographyReviewPage(0); QVERIFY(refreshed.value("ok").toBool()); QVERIFY(refreshed.value("version").toString()!=version);
    }

    void benchmarkContestScoreRepeatedAndUniqueCalls()
    {
        if (!qEnvironmentVariableIsSet("DECOLOG_BENCH_CONTEST_SCORE")) QSKIP("Opt-in synthetic benchmark");
        QFile csv(QFINDTESTDATA("../resources/cty/cty.csv")); QVERIFY(csv.open(QIODevice::ReadOnly));
        Countries countries; QVERIFY(countries.load(csv.readAll()));
        for (const int distinct : {100,20000}) {
            LogDatabase db; QVERIFY(db.open(":memory:")); ActivationController::Context ctx; ctx.db=&db;
            ctx.station=[] { return ContestStation{248,QStringLiteral("EU"),15,28}; };
            int lookups=0; ctx.locate=[&](const QString& call) {
                ++lookups; const auto country=countries.lookup(call);
                return country ? ContestStation{country->dxcc,country->continent,country->cqZone,country->ituZone} : ContestStation{};
            };
            ActivationController act(std::move(ctx)); act.load(); QVERIFY(act.start({{"kind","contest"},{"contestId","CQ-WW-CW"}}).isEmpty());
            const QString session=act.state().value("sessionUuid").toString(); QVERIFY(!session.isEmpty());
            const QString extra=QString::fromUtf8(QJsonDocument(QJsonObject{{"APP_DECOLOG_ACTIVATION_UUID",session}}).toJson(QJsonDocument::Compact));
            QSqlQuery seed(db.connection()); QVERIFY(seed.prepare("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i+1 FROM n WHERE i<20000) "
                "INSERT INTO qso(uuid,call,qso_datetime_on,band,mode,dxcc,cont,created_at,updated_at,adif_extra) "
                "SELECT printf('bench-%d',i),printf('K1%05dXX',i % ?),'2027-01-01T12:00:00Z','20m','CW',291,'NA',"
                "'2027-01-01T12:00:00Z','2027-01-01T12:00:00Z',? FROM n"));
            seed.addBindValue(distinct); seed.addBindValue(extra); QVERIFY2(seed.exec(),qPrintable(seed.lastError().text()));
            act.qsoLogged(); lookups=0; QElapsedTimer timer; timer.start(); const auto score=act.score(); const qint64 elapsed=timer.elapsed();
            QCOMPARE(lookups,distinct); QCOMPARE(score.value("points").toInt(),distinct*3); QCOMPARE(score.value("geographyReview").toInt(),0);
            qInfo("CONTEST_SCORE_BENCH qso=20000 distinct=%d lookups=%d elapsed_ms=%lld",distinct,lookups,static_cast<long long>(elapsed));
        }
    }

    void theContestKnowsWhatEachSpotIsWorth()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        ActivationController::Context ctx;
        ctx.db = &db;
        ctx.stationCall = [] { return QStringLiteral("IU8LMC"); };
        ctx.stationGrid = [] { return QStringLiteral("JN70"); };
        ctx.activeProfileId = [] { return qint64(0); };
        // Io sono in Italia: Europa, zona CQ 15.
        ctx.station = [] { return decolog::core::ContestStation{248, QStringLiteral("EU"), 15, 28}; };
        // Un cty.csv in miniatura: quel tanto che basta alla prova.
        ctx.locate = [](const QString& call) {
            if (call.startsWith(QStringLiteral("W")))
                return decolog::core::ContestStation{291, QStringLiteral("NA"), 5, 8};
            if (call.startsWith(QStringLiteral("JA")))
                return decolog::core::ContestStation{339, QStringLiteral("AS"), 25, 45};
            if (call.startsWith(QStringLiteral("DL")))
                return decolog::core::ContestStation{230, QStringLiteral("EU"), 14, 28};
            return decolog::core::ContestStation{};
        };
        ActivationController act(std::move(ctx));
        act.load();
        QVERIFY(act.start({{"kind", "contest"}, {"contestId", "CQ-WW-CW"},
                           {"serialEnabled", true}}).isEmpty());

        // Prima di lavorare qualcuno, ogni spot porta due moltiplicatori nuovi.
        const QVariantMap before = act.spotValue(QStringLiteral("W1AW"), QStringLiteral("20m"),
                                                 QStringLiteral("CW"));
        QCOMPARE(before.value("points").toInt(), 3);
        QCOMPARE(before.value("newMultiplier").toBool(), true);
        QCOMPARE(before.value("duplicate").toBool(), false);

        auto log = [&db, &act](const char* call, const char* band, const char* mode,
                               int dxcc, const char* cont, int cqz) {
            AdifRecord r{{"CALL", call}, {"QSO_DATE", QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                         {"TIME_ON", QDateTime::currentDateTimeUtc().toString("hhmmss")},
                         {"BAND", band}, {"MODE", mode}, {"DXCC", QString::number(dxcc)},
                         {"CONT", cont}, {"CQZ", QString::number(cqz)}, {"SRX_STRING", QString::number(cqz)}};
            act.applyTo(r);
            const auto res = db.insertQso(r, "manual", {}, true);
            if (res.status == InsertResult::Status::Inserted)
                act.qsoLogged();
            return res;
        };
        QCOMPARE(log("W1AW", "20m", "CW", 291, "NA", 5).status, InsertResult::Status::Inserted);

        // Adesso il punteggio c'e': 3 punti, zona 5 e paese 291 sui 20 metri.
        const QVariantMap score = act.score();
        QCOMPARE(score.value("valid").toBool(), true);
        QCOMPARE(score.value("points").toInt(), 3);
        QCOMPARE(score.value("multipliers").toInt(), 2);
        QCOMPARE(score.value("score").toInt(), 6);

        // Un altro americano sulla stessa banda non porta piu' niente: stessa
        // zona, stesso paese. E' quello che il cluster deve smettere di segnare.
        const QVariantMap again = act.spotValue(QStringLiteral("W2XX"), QStringLiteral("20m"),
                                                QStringLiteral("CW"));
        QCOMPARE(again.value("points").toInt(), 3);
        QCOMPARE(again.value("newMultiplier").toBool(), false);
        // Ma sui 40 metri sono moltiplicatori nuovi: nel CQ WW si contano per
        // banda, ed e' per questo che si cambia banda.
        const QVariantMap lower = act.spotValue(QStringLiteral("W2XX"), QStringLiteral("40m"),
                                                QStringLiteral("CW"));
        QCOMPARE(lower.value("newMultiplier").toBool(), true);
        // Lo stesso nominativo gia' lavorato su quella banda e' un duplicato.
        const QVariantMap dupe = act.spotValue(QStringLiteral("W1AW"), QStringLiteral("20m"),
                                               QStringLiteral("CW"));
        QCOMPARE(dupe.value("duplicate").toBool(), true);

        // Il giapponese porta zona e paese nuovi, e vale 3 punti.
        const QVariantMap japan = act.spotValue(QStringLiteral("JA1ABC"), QStringLiteral("20m"),
                                                QStringLiteral("CW"));
        QCOMPARE(japan.value("points").toInt(), 3);
        QCOMPARE(japan.value("newMultiplier").toBool(), true);

        // Il tedesco e' nel mio continente: 1 punto.
        const QVariantMap german = act.spotValue(QStringLiteral("DL9ZZT"), QStringLiteral("20m"),
                                                 QStringLiteral("CW"));
        QCOMPARE(german.value("points").toInt(), 1);

        // E il contest e' in CW: la finestra della telegrafia serve.
        QVERIFY(act.isCwContest());
    }

    void aContestWithoutRulesHasNoScoreAndSaysIt()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        ActivationController::Context ctx;
        ctx.db = &db;
        ctx.stationCall = [] { return QStringLiteral("IU8LMC"); };
        ctx.stationGrid = [] { return QStringLiteral("JN70"); };
        ctx.activeProfileId = [] { return qint64(0); };
        ActivationController act(std::move(ctx));
        act.load();
        QVERIFY(act.start({{"kind", "contest"}, {"contestId", "AL-QSO-PARTY"}}).isEmpty());

        const QVariantMap score = act.score();
        QCOMPARE(score.value("valid").toBool(), false);
        QCOMPARE(score.value("score").toInt(), 0);
        // E nessuno spot risulta moltiplicatore: meglio niente che un numero
        // inventato.
        QCOMPARE(act.spotValue(QStringLiteral("W1AW"), QStringLiteral("20m"),
                               QStringLiteral("SSB")).value("newMultiplier").toBool(), false);
        // Un contest in SSB non apre la finestra della telegrafia.
        QVERIFY(!act.isCwContest());
    }

    void activationReferencesRejectEmptyAndDuplicateItems()
    {
        LogDatabase db;
        QVERIFY(db.open(QStringLiteral(":memory:")));
        ActivationController::Context ctx;
        ctx.db = &db;
        ctx.stationGrid = [] { return QStringLiteral("JN70"); };
        ctx.activeProfileId = [] { return qint64(0); };
        ActivationController act(std::move(ctx));
        act.load();

        QVERIFY(act.start({{"kind", "pota"}, {"reference", "IT-0001,,IT-0002"}})
                    .contains(QStringLiteral("empty"), Qt::CaseInsensitive));
        QVERIFY(act.start({{"kind", "pota"}, {"reference", "IT-0001, it-0001"}})
                    .contains(QStringLiteral("duplicate"), Qt::CaseInsensitive));
        QVERIFY(act.start({{"kind", "pota"}, {"reference", " it-0001, IT-0002 "}}).isEmpty());
        QCOMPARE(act.state().value(QStringLiteral("reference")).toString(),
                 QStringLiteral("IT-0001,IT-0002"));
        act.update({{"kind", "pota"}, {"reference", "IT-0001,,IT-0002"}});
        QCOMPARE(act.state().value(QStringLiteral("reference")).toString(),
                 QStringLiteral("IT-0001,IT-0002"));
    }

    void sessionOnTheLog()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        QStringList notes;
        ActivationController::Context ctx;
        ctx.db = &db;
        ctx.stationCall = [] { return QStringLiteral("IU8LMC/P"); };
        ctx.stationGrid = [] { return QStringLiteral("JN71DC"); };
        ctx.activeProfileId = [] { return qint64(0); };
        ctx.activity = [&notes](const QString&, const QString& text, const QString&) { notes << text; };
        ActivationController act(std::move(ctx));
        act.load();
        QVERIFY(!act.active());

        // Senza referenza non parte.
        QVERIFY(!act.start({{"kind", "pota"}}).isEmpty());
        QVERIFY(act.start({{"kind", "pota"}, {"reference", "it-1234"}, {"serialEnabled", true}}).isEmpty());
        QVERIFY(act.active());
        QCOMPARE(act.requiredQsos(), 10);
        QCOMPARE(act.nextSerial(), 1);
        QCOMPARE(act.suggestedFileName().left(18), QString("IU8LMC_P@IT-1234-2"));

        auto log = [&db, &act](const char* call, const char* band, const char* mode) {
            AdifRecord r{{"CALL", call}, {"QSO_DATE", QDateTime::currentDateTimeUtc().toString("yyyyMMdd")},
                         {"TIME_ON", QDateTime::currentDateTimeUtc().toString("hhmmss")},
                         {"BAND", band}, {"MODE", mode}};
            act.applyTo(r);
            const auto res = db.insertQso(r, "manual", {}, true);
            if (res.status == InsertResult::Status::Inserted)
                act.qsoLogged();
            return res;
        };

        QCOMPARE(log("K1ABC", "20m", "FT8").status, InsertResult::Status::Inserted);
        QCOMPARE(act.qsoCount(), 1);
        QCOMPARE(act.nextSerial(), 2);
        QCOMPARE(log("JA1XX", "20m", "FT8").status, InsertResult::Status::Inserted);
        QCOMPARE(act.qsoCount(), 2);
        QCOMPARE(act.uniqueCalls(), 2);

        // Dentro l'attivazione K1ABC su 20m FT8 e' un duplicato, su 40m no.
        QVERIFY(act.isDuplicate("k1abc", "20M", "FT8"));
        QVERIFY(!act.isDuplicate("K1ABC", "40m", "FT8"));
        QVERIFY(!act.isDuplicate("K1ABC", "20m", "CW"));

        // Il primo QSO ha la referenza e il numero.
        const auto first = db.record(db.qsosToUpload("lotw").first());
        QVERIFY(first);
        QCOMPARE(first->value("MY_SIG_INFO"), QString("IT-1234"));
        QCOMPARE(first->value("STX"), QString("1"));
        QCOMPARE(first->value("APP_DECOLOG_TAGS"), QString("pota"));

        QCOMPARE(act.qsoIds().size(), 2);
        QCOMPARE(act.perBand().size(), 1);

        // La sessione sopravvive alla chiusura del programma.
        ActivationController again(ActivationController::Context{&db, ctx.stationCall, ctx.stationGrid,
                                                                 ctx.activeProfileId, {}, {}});
        again.load();
        QVERIFY(again.active());
        QCOMPARE(again.session().reference, QString("IT-1234"));
        QCOMPARE(again.qsoCount(), 2);
        QCOMPARE(again.nextSerial(), 3);

        act.stop();
        QVERIFY(!act.active());
        QVERIFY(!act.isDuplicate("K1ABC", "20m", "FT8"));
        QVERIFY(notes.last().contains("2"));
    }
};

QTEST_GUILESS_MAIN(TestActivation)
#include "tst_activation.moc"
