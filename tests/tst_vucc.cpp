#include "core/Vucc.h"
#include "core/Maidenhead.h"
#include <QFile>

#include <QJsonObject>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QSqlQuery>
#include <QTest>

using namespace decolog::core::vucc;

class TestVucc : public QObject {
    Q_OBJECT
private slots:
    void rejectsAmbiguousExtraBeforeSelectingGrid()
    {
        using namespace decolog::core; LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto qso=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","6m"},{"MODE","CW"},{"GRIDSQUARE","EM11"},{"QSL_RCVD","Y"}},"fixture"); QVERIFY(qso.id>0);
        QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra=json_object('GRIDSQUARE','EM11','gridsquare','EM12')"));
        QString error; QVERIFY(loadEntries(db,&error).isEmpty()); QVERIFY(error.contains("ambiguous",Qt::CaseInsensitive));
        QVERIFY(q.exec("UPDATE qso SET adif_extra='{\"GRIDSQUARE\":\"EM11\",\"GRIDSQUARE\":\"EM12\"}'"));
        QVERIFY(loadEntries(db,&error).isEmpty()); QVERIFY(error.contains("ambiguous",Qt::CaseInsensitive));
        QVERIFY(q.exec("UPDATE qso SET adif_extra=json_object('GRIDSQUARE','EM11')"));
        const auto entries=loadEntries(db,&error); QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(entries.size(),1);
        QCOMPARE(select(entries,Rules{{}, {}, "6m", 100}).eligible.size(),1);
    }

    void aeronauticalSuffixRequiresReview()
    {
        QList<Entry> entries;
        for (const QString& call : {QStringLiteral("K1AAA/AM"),QStringLiteral("K1BBB/MM"),QStringLiteral("K1AM")}) {
            Entry e; e.qsoId=entries.size()+1; e.call=call; e.grid=QStringLiteral("EM1%1").arg(e.qsoId);
            e.band="6m"; e.qsoUtc="2026-01-01T12:00:00Z"; e.confirmed=true; e.evidence="lotw"; entries.append(e);
        }
        const auto result=select(entries,Rules{{},{},"6m",100});
        QCOMPARE(result.eligible.size(),2); QVERIFY(result.exclusions.join('\n').contains("aeronautical"));
        QCOMPARE(result.eligible[0].call,QString("K1BBB/MM")); QCOMPARE(result.eligible[1].call,QString("K1AM"));
    }
    void aeronauticalSuffixIsReadFromStoredQso()
    {
        using namespace decolog::core; LogDatabase db; QVERIFY(db.open(":memory:"));
        AdifRecord air{{"CALL","K1AAA/AM"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","6m"},{"MODE","CW"},{"GRIDSQUARE","EM11"},{"QSL_RCVD","Y"}};
        AdifRecord sea=air; sea.set("CALL","K1BBB/MM"); sea.set("GRIDSQUARE","EM12");
        const auto airId=db.insertQso(air,"fixture",{},true,0,false).id; QVERIFY(airId>0);
        const auto seaId=db.insertQso(sea,"fixture",{},true,0,false).id; QVERIFY(seaId>0);
        QString error; const auto entries=loadEntries(db,&error); QVERIFY2(error.isEmpty(),qPrintable(error));
        const auto result=select(entries,Rules{{},{},"6m",100}); QCOMPARE(result.eligible.size(),1);
        QCOMPARE(result.eligible.first().call,QString("K1BBB/MM"));
        QVERIFY(result.exclusions.join('\n').contains(QStringLiteral("QSO %1: aeronautical").arg(airId)));
        QCOMPARE(db.qsoCount(),qint64(2)); QCOMPARE(db.record(airId)->value("CALL"),QString("K1AAA/AM"));
    }
    void groundedAeronauticalReviewRequiresMatchingRevision()
    {
        Entry e{1,"EM11","6m",{},{},true,"lotw"}; e.call="K1AAA/AM"; e.qsoUtc="2026-01-01T12:00:00Z";
        e.qsoUuid="synthetic-uuid"; e.qsoRevision=3;
        const Rules rules{{},{},"6m",100};
        QVERIFY(select({e},rules).eligible.isEmpty());
        const QMap<qint64,QPair<QString,int>> approved{{1,{"synthetic-uuid",3}}};
        QCOMPARE(select({e},rules,{},{},approved).eligible.size(),1);
        e.qsoRevision=4; QVERIFY(select({e},rules,{},{},approved).eligible.isEmpty());
        e.qsoRevision=3; e.qsoUuid="other-uuid"; QVERIFY(select({e},rules,{},{},approved).eligible.isEmpty());
        e.qsoUuid="synthetic-uuid"; e.evidence="eqsl"; QVERIFY(select({e},rules,{},{},approved).eligible.isEmpty());
    }
    void readsEscapedAndMixedCaseAdifKeys()
    {
        using namespace decolog::core; LogDatabase db; QVERIFY(db.open(":memory:"));
        for (const auto* call : {"K1AAA","K1BBB"}) {
            AdifRecord r{{"CALL",call},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","6m"},{"MODE","CW"},{"GRIDSQUARE","EM10"},{"QSL_RCVD","Y"}};
            QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0);
        }
        QSqlQuery q(db.connection()); q.prepare("UPDATE qso SET gridsquare='',adif_extra=? WHERE call=?");
        q.addBindValue(QStringLiteral(R"({"\u0047RIDSQUARE":"EM15","band":"2m"})")); q.addBindValue("K1AAA"); QVERIFY(q.exec());
        q.addBindValue(QStringLiteral(R"({"gridsquare":"EM16","prop_mode":"SAT","sat_name":"AO-91"})")); q.addBindValue("K1BBB"); QVERIFY(q.exec());
        QString error; const auto entries=loadEntries(db,&error); QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(entries.size(),2);
        const auto terrestrial=select(entries,Rules{{},{},"2m",100,"terrestrial"}); QCOMPARE(terrestrial.eligible.size(),1); QCOMPARE(terrestrial.eligible.first().grid,QString("EM15"));
        const auto satellite=select(entries,Rules{{},{},"",100,"satellite"}); QCOMPARE(satellite.eligible.size(),1); QCOMPARE(satellite.eligible.first().grid,QString("EM16"));
        QCOMPARE(db.record(1)->value("GRIDSQUARE"),QString("EM15")); QCOMPARE(db.record(2)->value("PROP_MODE"),QString("SAT"));
    }
    void respectsEffectiveAdifPropagationBandAndDate()
    {
        using namespace decolog::core; LogDatabase db; QVERIFY(db.open(":memory:"));
        for (const auto* call : {"K1AAA","K1BBB","K1CCC","K1DDD"}) {
            AdifRecord r{{"CALL",call},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","6m"},{"MODE","CW"},{"GRIDSQUARE","EM10"},{"QSL_RCVD","Y"}};
            QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0);
        }
        QSqlQuery q(db.connection());
        QVERIFY(q.exec("UPDATE qso SET gridsquare=CASE call WHEN 'K1AAA' THEN 'EM11' WHEN 'K1BBB' THEN 'EM12' WHEN 'K1CCC' THEN 'EM13' ELSE 'EM14' END"));
        QVERIFY(q.exec("UPDATE qso SET adif_extra=json_set(COALESCE(adif_extra,'{}'),'$.PROP_MODE','SAT','$.SAT_NAME','AO-91','$.BAND_RX','70cm') WHERE call='K1AAA'"));
        QVERIFY(q.exec("UPDATE qso SET adif_extra=json_set(COALESCE(adif_extra,'{}'),'$.BAND','2m') WHERE call='K1BBB'"));
        QVERIFY(q.exec("UPDATE qso SET adif_extra=json_set(COALESCE(adif_extra,'{}'),'$.QSO_DATE','19820101') WHERE call='K1CCC'"));
        QVERIFY(q.exec("UPDATE qso SET adif_extra=json_set(COALESCE(adif_extra,'{}'),'$.TIME_ON','invalid') WHERE call='K1DDD'"));
        QString error; const auto entries=loadEntries(db,&error); QVERIFY2(error.isEmpty(),qPrintable(error));
        const auto terrestrial=select(entries,Rules{{},{},"6m",100,"terrestrial"}); QVERIFY(terrestrial.eligible.isEmpty());
        const auto satellite=select(entries,Rules{{},{},"",100,"satellite"}); QCOMPARE(satellite.eligible.size(),1); QCOMPARE(satellite.eligible.first().grid,QString("EM11"));
        QCOMPARE(db.record(1)->value("PROP_MODE"),QString("SAT")); QCOMPARE(db.record(2)->value("BAND"),QString("2m"));
        QCOMPARE(db.record(3)->value("QSO_DATE"),QString("19820101")); QCOMPARE(db.record(4)->value("TIME_ON"),QString("invalid"));
        QVERIFY(q.exec("UPDATE qso SET adif_extra=json_set(adif_extra,'$.BAND',17) WHERE call='K1BBB'"));
        QVERIFY(loadEntries(db,&error).isEmpty()); QVERIFY(error.contains("field type"));
    }
    void usesEffectiveAdifGridWhenExtraOverridesColumn()
    {
        using namespace decolog::core; LogDatabase db; QVERIFY(db.open(":memory:"));
        for (const auto* call : {"K1AAA","K1BBB","K1CCC"}) {
            AdifRecord r{{"CALL",call},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","6m"},{"MODE","CW"},{"GRIDSQUARE","EM10"},{"QSL_RCVD","Y"}};
            QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0);
        }
        QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra=json_set(COALESCE(adif_extra,'{}'),'$.GRIDSQUARE',CASE call WHEN 'K1AAA' THEN 'EM12' WHEN 'K1BBB' THEN 'bad' ELSE 'EM14' END), gridsquare=CASE WHEN call='K1CCC' THEN '' ELSE gridsquare END"));
        QString error; const auto entries=loadEntries(db,&error); QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(entries.size(),3);
        const auto selected=select(entries,Rules{{},{},"6m",100}); QCOMPARE(selected.eligible.size(),2);
        QSet<QString> grids; for (const auto &e : selected.eligible) grids.insert(e.grid);
        QCOMPARE(grids,(QSet<QString>{"EM12","EM14"})); QVERIFY(selected.exclusions.join('\n').contains("invalid or inconsistent grid"));
        QCOMPARE(db.record(1)->value("GRIDSQUARE"),QString("EM12")); QCOMPARE(db.record(3)->value("GRIDSQUARE"),QString("EM14"));
        QVERIFY(q.exec("UPDATE qso SET adif_extra=json_set(adif_extra,'$.GRIDSQUARE',42) WHERE call='K1AAA'"));
        QVERIFY(loadEntries(db,&error).isEmpty()); QVERIFY(!error.isEmpty());
    }
    void comparesStoredObservationsWithoutGrantingCredit()
    {
        Entry e{1,"EM98","6m",{},{},true,"lotw"}; e.qsoUtc="2026-01-01T12:00:00Z";
        e.lotwGridObservations=QJsonArray{QJsonObject{{"grid","EM98AA"},{"vuccGrids",""}},
            QJsonObject{{"grid","FM18"},{"vuccGrids",""}}, QJsonObject{{"grid","EM98"},{"vuccGrids","EM98,FM08"}},
            QJsonObject{{"grid","EM98"},{"vuccGrids","EM98,FM09"}}};
        e.lotwGridObservationCount=4;
        const auto result=select({e},Rules{{},{},"6m",100}); QCOMPARE(result.eligible.size(),1);
        const auto obs=result.toJson().object().value("eligible").toArray().first().toObject().value("lotwGridObservations").toArray();
        QCOMPARE(obs.size(),4); QCOMPARE(obs[0].toObject().value("comparison").toString(),QString("included"));
        QCOMPARE(obs[1].toObject().value("comparison").toString(),QString("different"));
        QCOMPARE(obs[2].toObject().value("comparison").toString(),QString("included"));
        QCOMPARE(obs[3].toObject().value("comparison").toString(),QString("unusable"));
        QVERIFY(!result.officialRulesVerified);
    }
    void terrestrialReceiveFrequencyIdentifiesCrossband()
    {
        using namespace decolog::core;
        LogDatabase db; QVERIFY(db.open(":memory:"));
        for (const auto& pair : {qMakePair(QStringLiteral("K1AAA"),QStringLiteral("50.150")),qMakePair(QStringLiteral("K1BBB"),QStringLiteral("145.900"))}) {
            AdifRecord r{{"CALL",pair.first},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","6m"},{"FREQ","50.150"},
                {"FREQ_RX",pair.second},{"MODE","CW"},{"GRIDSQUARE",pair.first=="K1AAA" ? "EM10" : "EM11"},{"QSL_RCVD","Y"}};
            QVERIFY(db.insertQso(r,"fixture",{},true,0,false).id>0);
        }
        QString error; const auto entries=loadEntries(db,&error); QVERIFY2(error.isEmpty(),qPrintable(error));
        const auto result=select(entries,Rules{{},{},"6m",100}); QCOMPARE(result.eligible.size(),1);
        QCOMPARE(result.eligible.first().grid,QString("EM10")); QVERIFY(result.exclusions.join('\n').contains("crossband"));
        QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra=json_set(COALESCE(adif_extra,'{}'),'$.FREQ_RX','bad') WHERE call='K1AAA'"));
        const auto invalid=loadEntries(db,&error); QVERIFY2(error.isEmpty(),qPrintable(error));
        const auto reviewed=select(invalid,Rules{{},{},"6m",100}); QVERIFY(reviewed.eligible.isEmpty()); QVERIFY(reviewed.exclusions.join('\n').contains("invalid receive frequency"));
        QVERIFY(q.exec("UPDATE qso SET adif_extra=json_set(COALESCE(adif_extra,'{}'),'$.FREQ_RX','75.000') WHERE call='K1AAA'"));
        const auto unknown=select(loadEntries(db,&error),Rules{{},{},"6m",100}); QVERIFY2(error.isEmpty(),qPrintable(error));
        QVERIFY(unknown.eligible.isEmpty()); QVERIFY(unknown.exclusions.join('\n').contains("unrecognized receive frequency"));
    }
    void sameGridAlternativesRequireEligibleEvidenceAndRemainBounded()
    {
        QList<Entry> entries;
        for (int i=1;i<=13;++i) {
            Entry e; e.qsoId=i; e.grid="EM98"; e.band="6m"; e.qsoUtc="2026-01-01T12:00:00Z";
            e.confirmed=true; e.evidence=i==13 ? "eqsl" : (i==2 ? "card" : "lotw"); entries.append(e);
        }
        const auto result=select(entries,Rules{{},{},"6m",100});
        QCOMPARE(result.eligible.size(),1); QCOMPARE(result.eligible.first().qsoId,qint64(1));
        const auto row=result.toJson().object().value("eligible").toArray().first().toObject();
        QCOMPARE(row.value("alternativeCount").toInt(),11); const auto choices=row.value("alternatives").toArray();
        QCOMPARE(choices.size(),10); QCOMPARE(choices.first().toObject().value("qsoId").toInt(),2);
        QCOMPARE(choices.first().toObject().value("evidence").toString(),QString("card"));
        QVERIFY(result.exclusions.join('\n').contains("unsupported confirmation sources"));
        const auto preferred=select(entries,Rules{{},{},"6m",100},{{"EM98",2}});
        QCOMPARE(preferred.eligible.size(),1); QCOMPARE(preferred.eligible.first().qsoId,qint64(2));
        QCOMPARE(preferred.eligible.first().evidence,QString("card"));
        QCOMPARE(preferred.alternativeCounts.value("EM98"),11);
        QCOMPARE(preferred.alternatives.value("EM98").first().qsoId,qint64(1));
        const auto secondPage=select(entries,Rules{{},{},"6m",100},{},{{"EM98",10}});
        QCOMPARE(secondPage.alternativeCounts.value("EM98"),11);
        QCOMPARE(secondPage.alternatives.value("EM98").size(),1);
        QCOMPARE(secondPage.alternatives.value("EM98").first().qsoId,qint64(12));
        const auto lateChoice=select(entries,Rules{{},{},"6m",100},{{"EM98",12}},{{"EM98",10}});
        QCOMPARE(lateChoice.eligible.first().qsoId,qint64(12));
        QCOMPARE(lateChoice.alternatives.value("EM98").first().qsoId,qint64(1));
    }

    void initialThresholdsMatchPublishedCategories()
    {
        QCOMPARE(initialThreshold("terrestrial","6m"),100); QCOMPARE(initialThreshold("terrestrial","2m"),100);
        QCOMPARE(initialThreshold("terrestrial","1.25m"),50); QCOMPARE(initialThreshold("terrestrial","70cm"),50);
        QCOMPARE(initialThreshold("terrestrial","33cm"),25); QCOMPARE(initialThreshold("terrestrial","23cm"),25);
        QCOMPARE(initialThreshold("terrestrial","13cm"),10);
        for (const auto &band:QStringList{"9cm","6cm","3cm","1.25cm","6mm","4mm","2.5mm","2mm","1mm"}) QCOMPARE(initialThreshold("terrestrial",band),5);
        QCOMPARE(initialThreshold("terrestrial","submm"),0); // broad ADIF band does not identify a qualifying laser contact
        QCOMPARE(initialThreshold("satellite",{}),100); QCOMPARE(initialThreshold("terrestrial","4m"),0); QCOMPARE(initialThreshold("invalid","6m"),0);
        const auto preview=select({},Rules{{},{},"70cm",123}); QVERIFY(preview.isValid()); QCOMPARE(preview.rules.target,123);
        QCOMPARE(preview.toJson().object().value("initialThreshold").toInt(),50);
    }
    void appliesVuccDateAndSupportedBandBoundaries()
    {
        decolog::core::LogDatabase db; QVERIFY(db.open(":memory:"));
        const QByteArray data="<CALL:5>K1AAA<QSO_DATE:8>19821231<TIME_ON:6>235959<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM10<QSL_RCVD:1>Y<EOR>"
            "<CALL:5>K1BBB<QSO_DATE:8>19830101<TIME_ON:6>000000<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM11<QSL_RCVD:1>Y<EOR>";
        QCOMPARE(db.importAdif(data).inserted,2); QString error; const auto entries=loadEntries(db,&error); QVERIFY2(error.isEmpty(),qPrintable(error));
        const auto result=select(entries,Rules{{},{},"6m",100}); QCOMPARE(result.eligible.size(),1); QCOMPARE(result.eligible.first().grid,QString("EM11"));
        QVERIFY(result.exclusions.join('\n').contains("1983")); QCOMPARE(result.eligible.first().qsoUtc,QString("1983-01-01T00:00:00Z"));
        QVERIFY(!select(entries,Rules{{},{},"20m",100}).isValid()); QVERIFY(!select(entries,Rules{{},{},"4m",100}).isValid());
        QVERIFY(select({},Rules{{},{},"2m",100}).isValid()); QVERIFY(select({},Rules{{},{},"1.25m",100}).isValid()); QVERIFY(select({},Rules{{},{},"submm",100}).isValid());
        QVERIFY(select({},Rules{{},{},"",100,"satellite"}).isValid());
        auto shifted=entries[1]; shifted.qsoUtc="1983-01-01T00:30:00+01:00"; QVERIFY(select({shifted},Rules{{},{},"6m",100}).eligible.isEmpty());
        shifted.qsoUtc="1982-12-31T23:30:00-01:00"; QCOMPARE(select({shifted},Rules{{},{},"6m",100}).eligible.size(),1);
        shifted.qsoUtc="1983-01-01T00:00:00"; QVERIFY(select({shifted},Rules{{},{},"6m",100}).eligible.isEmpty());
        QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET qso_datetime_on='bad' WHERE call='K1BBB'"));
        const auto malformed=select(loadEntries(db),Rules{{},{},"6m",100}); QVERIFY(malformed.eligible.isEmpty()); QVERIFY(malformed.exclusions.join('\n').contains("UTC timestamp"));
        QVERIFY(q.exec("UPDATE qso SET qso_datetime_on='1983-01-01T00:00:00' WHERE call='K1BBB'"));
        const auto legacy=select(loadEntries(db),Rules{{},{},"6m",100}); QCOMPARE(legacy.eligible.size(),1);
        QCOMPARE(legacy.eligible.first().qsoUtc,QString("1983-01-01T00:00:00Z"));
        QVERIFY(q.exec("SELECT qso_datetime_on FROM qso WHERE call='K1BBB'")); QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(),QString("1983-01-01T00:00:00"));
    }
    void futureContactsRequireDateReview()
    {
        using namespace decolog::core;
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto now = QDateTime::currentDateTimeUtc();
        const auto insert = [&](const QString& call, const QDateTime& when, const QString& grid) {
            return db.insertQso(AdifRecord{{"CALL",call},{"QSO_DATE",when.date().toString("yyyyMMdd")},
                {"TIME_ON",when.time().toString("HHmmss")},{"BAND","6m"},{"MODE","CW"},
                {"GRIDSQUARE",grid},{"QSL_RCVD","Y"}},"fixture",{},true,0,false).id;
        };
        QVERIFY(insert("K1PAST",now.addDays(-1),"EM10") > 0);
        QVERIFY(insert("K1NEXT",now.addDays(1),"EM11") > 0);
        QString error; const auto entries=loadEntries(db,&error); QVERIFY2(error.isEmpty(),qPrintable(error));
        const auto result=select(entries,Rules{{}, {}, "6m", 100});
        QCOMPARE(result.eligible.size(),1); QCOMPARE(result.eligible.first().grid,QString("EM10"));
        QVERIFY(result.exclusions.join('\n').contains("timestamp is in the future"));
        QCOMPARE(db.qsoCount(),qint64(2));
    }

    void operatingSiteDistanceScreenIsConservative()
    {
        QList<Entry> entries; const QStringList own{"JN58AA","JN58AB","JN78AA",QString()};
        for (int i=0;i<own.size();++i) {
            Entry e; e.qsoId=i+1; e.grid=QString("EM1%1").arg(i); e.band="6m"; e.qsoUtc="2026-01-01T12:00:00Z";
            e.confirmed=true; e.evidence="card"; e.myGrid=own[i]; entries.append(e);
        }
        const auto result=select(entries,Rules{{},{},"6m",100,"terrestrial"});
        QCOMPARE(result.eligible.size(),4); QCOMPARE(result.siteAnchorGrid,QString("JN58AA"));
        QCOMPARE(result.siteDistanceLimitKm,200.0); QCOMPARE(result.siteDistantCount,2); QCOMPARE(result.siteMissingCount,1);
        QVERIFY(result.siteDistanceWarnings.first().contains("QSO 3"));
        auto opposite=entries; opposite[0].myGrid="JN58AA"; opposite[1].myGrid="JN48AA"; opposite[2].myGrid="JN68AA";
        const auto pairwise=select(opposite,Rules{{},{},"6m",100}); QCOMPARE(pairwise.siteDistantCount,1);
        QVERIFY(pairwise.siteDistanceWarnings.first().contains("QSO 2") && pairwise.siteDistanceWarnings.first().contains("QSO 3"));
        QCOMPARE(pairwise.siteComparedLocators,3); QVERIFY(!pairwise.siteScreenTruncated);
        auto same=entries; same[2].myGrid="JN58"; QCOMPARE(select(same,Rules{{},{},"6m",100}).siteDistantCount,0);
        QList<Entry> shf{entries[0],entries[1]}; shf[0].band="13cm"; shf[1].band="13cm";
        shf[0].myGrid="JN58AA00"; shf[1].myGrid="JN58BA00";
        const auto high=select(shf,Rules{{},{},"13cm",10}); QCOMPARE(high.siteDistanceLimitKm,0.3); QCOMPARE(high.siteDistantCount,1);
        shf[0].myGrid="JN58"; shf[1].myGrid="JN59"; QCOMPARE(select(shf,Rules{{},{},"13cm",10}).siteDistantCount,0);
    }

    void reportedCoordinatesDistinguishPositionsInsideOneLocator()
    {
        Entry a; a.qsoId=1; a.grid="EM10"; a.band="13cm"; a.qsoUtc="2026-01-01T12:00:00Z";
        a.confirmed=true; a.evidence="card"; a.myGrid="JN58"; a.myLat="N048 00.000"; a.myLon="E010 00.000";
        Entry b=a; b.qsoId=2; b.grid="EM11"; b.myLat="N048 01.000";
        auto result=select({a,b},Rules{{},{},"13cm",10}); QCOMPARE(result.siteDistantCount,1);
        QCOMPARE(result.siteCoordinateProblemCount,0); QCOMPARE(result.siteUniqueLocators,2);
        b.myLat="N048 60.000"; result=select({a,b},Rules{{},{},"13cm",10});
        QCOMPARE(result.siteCoordinateProblemCount,1); QCOMPARE(result.siteDistantCount,0);
        b.myLat="S048 01.000"; result=select({a,b},Rules{{},{},"13cm",10});
        QCOMPARE(result.siteCoordinateProblemCount,1); QCOMPARE(result.siteDistantCount,0);
        b.myLat="N048 01.000"; b.myLon.clear(); result=select({a,b},Rules{{},{},"13cm",10});
        QCOMPARE(result.siteCoordinateProblemCount,1); QCOMPARE(result.siteDistantCount,0);
        b.myGrid.clear(); b.myLon="E010 00.000"; result=select({a,b},Rules{{},{},"13cm",10});
        QCOMPARE(result.siteCoordinateProblemCount,0); QCOMPARE(result.siteDistantCount,1);
    }
    void loadsOwnCoordinatesFromAdifAndPreservesThem()
    {
        using namespace decolog::core; LogDatabase db; QVERIFY(db.open(":memory:"));
        const QByteArray input="<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:4>13cm<MODE:2>CW<GRIDSQUARE:4>EM10<MY_GRIDSQUARE:4>JN58<MY_LAT:11>N048 00.000<MY_LON:11>E010 00.000<QSL_RCVD:1>Y<EOR>";
        QCOMPARE(db.importAdif(input).inserted,1); QString error; const auto entries=loadEntries(db,&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(entries.size(),1);
        QCOMPARE(entries.first().myLat,QString("N048 00.000")); QCOMPARE(entries.first().myLon,QString("E010 00.000"));
        const auto selected=select(entries,Rules{{},{},"13cm",10}); QCOMPARE(selected.siteCoordinateProblemCount,0);
        QCOMPARE(selected.toJson().object().value("eligible").toArray().first().toObject().value("reportedMyLat").toString(),QString("N048 00.000"));
        QCOMPARE(db.record(1)->value("MY_LON"),QString("E010 00.000"));
    }

    void siteBoundsAgreeWithIndependentWgs84Samples()
    {
        const QString path=QFINDTESTDATA("data/vucc_wgs84_distance_cases.json"); QVERIFY(!path.isEmpty());
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly));
        const auto document=QJsonDocument::fromJson(file.readAll()); QVERIFY(document.isArray());
        const auto samples=document.array(); QCOMPARE(samples.size(),288);
        for (const auto& value : samples) {
            const auto sample=value.toObject(); const QString a=sample.value("a").toString(), b=sample.value("b").toString();
            const double limit=sample.value("limitKm").toDouble();
            const bool outside=sample.value("outside").toBool();
            QCOMPARE(sample.value("referenceMetres").toDouble()>limit*1000.0,outside);
            QCOMPARE(decolog::core::maidenhead::fromLatLon(sample.value("lat1").toDouble(),sample.value("lon1").toDouble(),a.size()),a);
            QCOMPARE(decolog::core::maidenhead::fromLatLon(sample.value("lat2").toDouble(),sample.value("lon2").toDouble(),b.size()),b);
            Entry first; first.qsoId=1; first.grid="EM10"; first.myGrid=a; first.band=limit>1 ? "6m" : "13cm";
            first.qsoUtc="2026-01-01T12:00:00Z"; first.confirmed=true; first.evidence="card";
            Entry second=first; second.qsoId=2; second.grid="EM11"; second.myGrid=b;
            const auto selected=select({first,second},Rules{{},{},first.band,100});
            QCOMPARE(selected.eligible.size(),2);
            QVERIFY2((selected.siteDistantCount>0)==outside,qPrintable(QString("unexpected screen: %1 / %2, limit %3 km, outside %4").arg(a,b).arg(limit).arg(outside)));
        }
    }

    void siteScreenReportsComparisonCap()
    {
        QList<Entry> entries;
        for (int i=0;i<501;++i) {
            const QString grid=QString("A%1%2%3").arg(QChar('A'+i/100)).arg((i/10)%10).arg(i%10);
            Entry e; e.qsoId=i+1; e.grid=grid; e.myGrid=grid; e.band="6m"; e.qsoUtc="2026-01-01T12:00:00Z";
            e.confirmed=true; e.evidence="card"; entries.append(e);
        }
        const auto result=select(entries,Rules{{},{},"6m",100}); QCOMPARE(result.eligible.size(),501);
        QCOMPARE(result.siteUniqueLocators,501); QCOMPARE(result.siteComparedLocators,500); QVERIFY(result.siteScreenTruncated);
        QVERIFY(result.siteDistanceWarnings.size()<=10);
    }

    void assistedPropagationRequiresReview()
    {
        QList<Entry> entries;
        const QStringList propagation{"RPT","ECH","IRL","INTERNET","LOS","SAT"};
        for (int i=0;i<propagation.size();++i) {
            Entry e; e.qsoId=i+1; e.grid=QString("EM1%1").arg(i); e.band="6m"; e.qsoUtc="2026-01-01T12:00:00Z";
            e.confirmed=true; e.evidence="card"; e.propMode=propagation[i];
            if (e.propMode=="SAT") e.satName="AO-91";
            entries.append(e);
        }
        const auto terrestrial=select(entries,Rules{{},{},"6m",100,"terrestrial"});
        QCOMPARE(terrestrial.eligible.size(),1); QCOMPARE(terrestrial.eligible.first().qsoId,qint64(5));
        QCOMPARE(terrestrial.exclusions.filter("needs review").size(),4);
        const auto satellite=select(entries,Rules{{},{},"",100,"satellite"});
        QCOMPARE(satellite.eligible.size(),1); QCOMPARE(satellite.eligible.first().qsoId,qint64(6));
    }

    void separatesTerrestrialAndSatelliteCandidates()
    {
        decolog::core::LogDatabase db; QVERIFY(db.open(":memory:"));
        const QByteArray data="<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:2>2m<MODE:2>CW<GRIDSQUARE:4>EM10<QSL_RCVD:1>Y<EOR>"
            "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1201<BAND:2>2m<BAND_RX:4>70cm<PROP_MODE:3>SAT<SAT_NAME:5>AO-91<MODE:2>FM<GRIDSQUARE:4>EM11<QSL_RCVD:1>Y<EOR>"
            "<CALL:5>K1CCC<QSO_DATE:8>20260101<TIME_ON:4>1202<BAND:4>70cm<BAND_RX:2>2m<PROP_MODE:3>SAT<SAT_NAME:5>AO-92<MODE:2>FM<GRIDSQUARE:4>EM12<QSL_RCVD:1>Y<EOR>"
            "<CALL:5>K1DDD<QSO_DATE:8>20260101<TIME_ON:4>1203<BAND:2>2m<SAT_NAME:5>AO-91<MODE:2>FM<GRIDSQUARE:4>EM13<QSL_RCVD:1>Y<EOR>"
            "<CALL:5>K1EEE<QSO_DATE:8>20260101<TIME_ON:4>1204<BAND:2>2m<BAND_RX:4>70cm<MODE:2>FM<GRIDSQUARE:4>EM14<QSL_RCVD:1>Y<EOR>";
        QCOMPARE(db.importAdif(data).inserted,5); QString error; const auto entries=loadEntries(db,&error); QVERIFY2(error.isEmpty(),qPrintable(error));
        const auto terrestrial=select(entries,Rules{{},{},"2m",100,"terrestrial"}); QCOMPARE(terrestrial.eligible.size(),1);
        QCOMPARE(terrestrial.eligible.first().grid,QString("EM10")); QCOMPARE(terrestrial.eligible.first().classification,QString("terrestrial-unreported"));
        const auto satellite=select(entries,Rules{{},{},"",100,"satellite"}); QCOMPARE(satellite.eligible.size(),2);
        QCOMPARE(satellite.eligible[0].grid,QString("EM11")); QCOMPARE(satellite.eligible[1].grid,QString("EM12"));
        QCOMPARE(satellite.eligible[0].satName,QString("AO-91")); QVERIFY(satellite.exclusions.join('\n').contains("inconsistent satellite"));
        QVERIFY(terrestrial.exclusions.join('\n').contains("crossband")); QVERIFY(!satellite.officialRulesVerified);
        QVERIFY(!select(entries,Rules{{},{},"2m",100,"invalid"}).isValid()); QCOMPARE(db.qsoCount(),qint64(5));
    }
    void excludesUnsupportedElectronicConfirmationSources()
    {
        decolog::core::LogDatabase db; QVERIFY(db.open(":memory:"));
        const QByteArray data="<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM10<EQSL_QSL_RCVD:1>Y<EOR>"
            "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1201<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM11<QSL_RCVD:1>Y<EOR>"
            "<CALL:5>K1CCC<QSO_DATE:8>20260101<TIME_ON:4>1202<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM12<LOTW_QSL_RCVD:1>Y<EOR>"
            "<CALL:5>K1DDD<QSO_DATE:8>20260101<TIME_ON:4>1203<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM13<QSL_RCVD:1>Y<EQSL_QSL_RCVD:1>Y<EOR>";
        QCOMPARE(db.importAdif(data).inserted,4); QString error; const auto entries=loadEntries(db,&error); QVERIFY2(error.isEmpty(),qPrintable(error));
        const auto result=select(entries,Rules{{},{},"6m",100}); QCOMPARE(result.eligible.size(),3); QVERIFY(result.exclusions.join('\n').contains("unsupported"));
        QCOMPARE(result.eligible[0].grid,QString("EM11")); QCOMPARE(result.eligible[0].evidence,QString("card"));
        QCOMPARE(result.eligible[1].grid,QString("EM12")); QCOMPARE(result.eligible[1].evidence,QString("lotw"));
        QCOMPARE(result.eligible[2].grid,QString("EM13")); QCOMPARE(result.eligible[2].evidence,QString("card")); QCOMPARE(result.eligible[2].otherEvidence,QString("eqsl"));
        Entry fake{99,"EM14","6m",{},{},true,"lotw-fake,eqsl"}; fake.qsoUtc="2026-01-01T12:00:00Z"; QVERIFY(select({fake},Rules{{},{},"6m",100}).eligible.isEmpty());
        Entry mixed{100,"EM15","6m",{},{},true,"LoTW, EQSL"}; mixed.qsoUtc="2026-01-01T12:00:00Z"; const auto selected=select({mixed},Rules{{},{},"6m",100});
        QCOMPARE(selected.eligible.size(),1); QCOMPARE(selected.eligible.first().evidence,QString("lotw")); QCOMPARE(selected.eligible.first().otherEvidence,QString("eqsl"));
        QVERIFY(!result.officialRulesVerified); QCOMPARE(db.qsoCount(),qint64(4));
    }
    void legacyVerifiedCardIsConfirmationNotVuccCredit()
    {
        using namespace decolog::core; LogDatabase db; QVERIFY(db.open(":memory:"));
        const QByteArray data="<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM10<QSL_RCVD:1>V<EOR>"
            "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1201<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM11<QSL_RCVD:1>N<EOR>";
        QCOMPARE(db.importAdif(data).inserted,2);
        QString error; const auto entries=loadEntries(db,&error); QVERIFY2(error.isEmpty(),qPrintable(error));
        const auto result=select(entries,Rules{{},{},"6m",100});
        QCOMPARE(result.eligible.size(),1); QCOMPARE(result.eligible.first().grid,QString("EM10"));
        QCOMPARE(result.eligible.first().evidence,QString("card")); QVERIFY(!result.officialRulesVerified);
        QCOMPARE(db.record(1)->value("QSL_RCVD"),QString("V")); QCOMPARE(db.qsoCount(),qint64(2));
        QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qsl_status SET rcvd=' v ' WHERE qso_id=1 AND service='card'"));
        const auto legacy=loadEntries(db,&error); QVERIFY2(error.isEmpty(),qPrintable(error));
        const auto normalized=select(legacy,Rules{{},{},"6m",100});
        QCOMPARE(normalized.eligible.size(),1); QCOMPARE(normalized.eligible.first().evidence,QString("card"));
        QVERIFY(q.exec("UPDATE qsl_status SET service=' CARD ',rcvd=' v ' WHERE qso_id=1 AND service='card'"));
        QslState second; second.service="card"; second.rcvd="N"; QVERIFY(db.setCardState(2,second));
        QVERIFY(q.exec("UPDATE qsl_status SET service=' LoTW ',rcvd=' y ' WHERE qso_id=2 AND service='card'"));
        const auto mixed=select(loadEntries(db,&error),Rules{{},{},"6m",100}); QVERIFY2(error.isEmpty(),qPrintable(error));
        QCOMPARE(mixed.eligible.size(),2);
        QCOMPARE(mixed.eligible.at(0).evidence,QString("card")); QCOMPARE(mixed.eligible.at(1).evidence,QString("lotw"));
        QVERIFY(q.exec("SELECT service,rcvd FROM qsl_status WHERE qso_id=1")); QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(),QString(" CARD ")); QCOMPARE(q.value(1).toString(),QString(" v "));
    }

    void boundaryQsoLoadsAndCreditsEachAdjacentGrid()
    {
        decolog::core::LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const QByteArray input = "<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:2>6m<MODE:2>CW"
                                 "<QSL_RCVD:1>Y<GRIDSQUARE:4>EM98<VUCC_GRIDS:19>EM98,FM08,EM97,FM07<EOR>";
        QCOMPARE(db.importAdif(input).inserted, 1);
        QString error;
        const auto entries = loadEntries(db, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        const auto result = select(entries, Rules{{}, {}, "6m", 100});
        QCOMPARE(result.eligible.size(), 4);
        QStringList grids;
        for (const auto &entry : result.eligible) grids << entry.grid;
        QCOMPARE(grids, QStringList({"EM98", "FM08", "EM97", "FM07"}));
        QCOMPARE(decolog::core::adif::parse(db.exportAdif()).records.first().value("VUCC_GRIDS"),
                 QStringLiteral("EM98,FM08,EM97,FM07"));
    }

    void gridBoundariesRejectInvalidOrInconsistentLists()
    {
        auto make = [](qint64 id, const QString &primary, const QString &list) {
            Entry e{id, primary, "6m", {}, {}, true, "lotw"};
            e.qsoUtc="2026-01-01T12:00:00Z";
            e.grids = list;
            return e;
        };
        const Rules rules{{}, {}, "6m", 100};
        const auto check = [&](const QString &primary, const QString &list, int expected) {
            const auto result = select({make(1, primary, list)}, rules);
            QCOMPARE(result.eligible.size(), expected);
        };
        check("EM98", "EM98,FM08", 2);
        check("EM98", "EM98,FM07", 0); // diagonal only
        check("EM98", "EM98,EM98", 0);
        check("EM98", "EM98,FM08,EM97", 0);
        check("EM98", "EM98,FM08,EM97,FM09", 0);
        check("AA00", "EM98,FM08", 0);
        check("EM98", "EM98,FM08ZZ", 0);
        check("EM98", "EM98,FM08AA", 2); // adjacent mixed precisions
        check("EM98", "EM98,FM08BA", 0); // fine subsquare does not touch boundary
        check("EM98", "EM98,FM08AX,EM99XA,FM09AA", 4); // four mixed-precision corners
        check("", "IO83UG,IO83UF", 1); // two adjacent subsquares, one GRID4
        check("IO83UA", "IO83UG,IO83UF", 0);
        check("", "RJ90,AJ00", 2); // adjacent across the antimeridian
        check("JN52GZ", "", 0); // valid first four characters, invalid subsquare
    }

    void boundaryAcrossAntimeridianIsIndependentOfOrder()
    {
        Entry entry{1,"","6m",{},{},true,"lotw"}; entry.qsoUtc="2026-01-01T12:00:00Z";
        const Rules rules{{},{},"6m",100};
        QStringList grids{"RJ90","RJ91","AJ00","AJ01"};
        std::sort(grids.begin(),grids.end());
        do {
            entry.grids=grids.join(',');
            const auto result=select({entry},rules);
            QCOMPARE(result.eligible.size(),4);
        } while (std::next_permutation(grids.begin(),grids.end()));
        entry.grids="RJ90,RJ91,AJ00,AJ02";
        QVERIFY(select({entry},rules).eligible.isEmpty());
    }

    void rejectsInvalidOwnLocatorClaims()
    {
        Entry entry{1,"EM98","6m",{},{},true,"lotw"}; entry.qsoUtc="2026-01-01T12:00:00Z";
        const Rules rules{{},{},"6m",100};
        entry.myGrid="JN52"; entry.myGrids="JN52,JN53"; QCOMPARE(select({entry},rules).eligible.size(),1);
        entry.myGrids="JN52,JN54"; const auto disjoint=select({entry},rules); QVERIFY(disjoint.eligible.isEmpty()); QVERIFY(disjoint.exclusions.join('\n').contains("operating locator"));
        entry.myGrids="JN53,JN54"; QVERIFY(select({entry},rules).eligible.isEmpty());
        entry.myGrids.clear(); entry.myGrid="BAD"; QVERIFY(select({entry},rules).eligible.isEmpty());
        entry.myGrid.clear(); QCOMPARE(select({entry},rules).eligible.size(),1);
        decolog::core::LogDatabase db; QVERIFY(db.open(":memory:"));
        QCOMPARE(db.importAdif("<CALL:5>K1ABC<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:2>6m<MODE:2>CW<GRIDSQUARE:4>EM98<QSL_RCVD:1>Y<MY_GRIDSQUARE:4>JN52<MY_VUCC_GRIDS:9>JN52,JN54<EOR>").inserted,1);
        const auto imported=select(loadEntries(db),rules); QVERIFY(imported.eligible.isEmpty());
        QVERIFY(imported.exclusions.join('\n').contains("operating locator"));
        QCOMPARE(decolog::core::adif::parse(db.exportAdif()).records.first().value("MY_VUCC_GRIDS"),QString("JN52,JN54"));
    }

    void preservesOwnBoundaryLocatorThroughImportExport()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString path = temp.filePath("log.sqlite");
        const QByteArray input = "<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:2>6m<MODE:2>CW"
                                 "<QSL_RCVD:1>Y<VUCC_GRIDS:9>EM98,FM08<MY_GRIDSQUARE:4>JN52<MY_VUCC_GRIDS:9>JN52,JN53<EOR>";
        {
            decolog::core::LogDatabase writer;
            QVERIFY(writer.open(path));
            QCOMPARE(writer.importAdif(input).inserted, 1);
        }
        decolog::core::LogDatabase db;
        QVERIFY(db.open(path));
        QString error;
        const auto entries = loadEntries(db, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries.first().myGrids, QStringLiteral("JN52,JN53"));
        QCOMPARE(entries.first().myGrid, QStringLiteral("JN52"));
        QVERIFY(db.recordLotwGridObservation(entries.first().qsoId,"FM18","FM18,FM19",&error));
        const auto withObservation=select(loadEntries(db),Rules{{},{},"6m",100}).toJson().object().value("eligible").toArray().first().toObject();
        const auto observations=withObservation.value("lotwGridObservations").toArray(); QCOMPARE(observations.size(),1);
        QCOMPARE(observations.first().toObject().value("grid").toString(),QString("FM18"));
        QCOMPARE(observations.first().toObject().value("vuccGrids").toString(),QString("FM18,FM19"));
        QCOMPARE(withObservation.value("grid4").toString(),QString("EM98"));
        for (const auto &grid : {QString("FM20"),QString("FM21"),QString("FM22")}) QVERIFY(db.recordLotwGridObservation(entries.first().qsoId,grid,QStringLiteral(""),&error));
        const auto bounded=select(loadEntries(db),Rules{{},{},"6m",100}).toJson().object().value("eligible").toArray().first().toObject();
        QCOMPARE(bounded.value("lotwGridObservationCount").toInt(),4); QCOMPARE(bounded.value("lotwGridObservations").toArray().size(),3);
        QCOMPARE(bounded.value("lotwGridObservations").toArray().first().toObject().value("grid").toString(),QString("FM22"));
        const auto preview = select(entries, Rules{{}, {}, "6m", 100});
        QCOMPARE(preview.eligible.size(), 2);
        const auto exported = preview.toJson().object().value("eligible").toArray().first().toObject();
        QCOMPARE(exported.value("gridEvidence").toString(),QStringLiteral("local-qso-unverified"));
        QCOMPARE(exported.value("reportedMyVuccGrids").toString(), QStringLiteral("JN52,JN53"));
        QCOMPARE(exported.value("reportedMyGrid").toString(), QStringLiteral("JN52"));
        const auto record = decolog::core::adif::parse(db.exportAdif()).records.first();
        QCOMPARE(record.value("MY_VUCC_GRIDS"), QStringLiteral("JN52,JN53"));
        QCOMPARE(record.value("VUCC_GRIDS"), QStringLiteral("EM98,FM08"));
    }

    void malformedStoredGridMetadataDoesNotSilentlyCreditPrimary()
    {
        decolog::core::LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const QByteArray input = "<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:2>6m<MODE:2>CW"
                                 "<QSL_RCVD:1>Y<GRIDSQUARE:4>EM98<EOR>";
        QCOMPARE(db.importAdif(input).inserted, 1);
        QSqlQuery q(db.connection());
        QVERIFY(q.exec("UPDATE qso SET adif_extra='{\"VUCC_GRIDS\":7}'"));
        QString error;
        QVERIFY(loadEntries(db, &error).isEmpty());
        QVERIFY(error.contains("invalid VUCC grid field type"));
    }

    void acceptsConfirmedEvidencePerBandAccountAndSite()
    {
        QList<Entry> entries{
            {1, QStringLiteral("JN52GW"), QStringLiteral("6m"), QStringLiteral("home"), QStringLiteral("JM67"), true, QStringLiteral("lotw")},
            {2, QStringLiteral("JO52GX"), QStringLiteral("6m"), QStringLiteral("home"), QStringLiteral("JM67"), true, QStringLiteral("card")},
            {3, QStringLiteral("JN52GW"), QStringLiteral("6m"), QStringLiteral("home"), QStringLiteral("JM67"), true, QStringLiteral("lotw")},
            {4, QStringLiteral("JP52GX"), QStringLiteral("6m"), QStringLiteral("home"), QStringLiteral("JM68"), true, QStringLiteral("lotw")},
            {5, QStringLiteral("JN52GX"), QStringLiteral("6m"), QStringLiteral("home"), QStringLiteral("JM67"), false, {}},
        };
        for (auto& entry : entries) entry.qsoUtc="2026-01-01T12:00:00Z";
        const Result result = select(entries, Rules{QStringLiteral("home"), QStringLiteral("JM67"), QStringLiteral("6m"), 100});
        QCOMPARE(result.eligible.size(), 2);
        QCOMPARE(result.eligible.at(0).grid, QStringLiteral("JN52"));
        QVERIFY(result.exclusions.join('\n').contains(QStringLiteral("already selected")));
        QVERIFY(result.exclusions.join('\n').contains(QStringLiteral("evidence")));
        QVERIFY(result.exclusions.join('\n').contains(QStringLiteral("site mismatch")));
        QCOMPARE(result.toJson().object().value(QStringLiteral("format")).toString(), QStringLiteral("decodxlog-vucc-1"));
    }

    void rejectsInvalidGridAndRules()
    {
        QVERIFY(validGrid4(QStringLiteral("JN52")));
        QVERIFY(!validGrid4(QStringLiteral("ZZ99")));
        const Result result = select({}, Rules{QStringLiteral("home"), {}, {}, 100});
        QVERIFY(result.eligible.isEmpty());
        QVERIFY(result.exclusions.first().contains(QStringLiteral("band is required")));
    }
};

QTEST_MAIN(TestVucc)
#include "tst_vucc.moc"
