#include "core/CqMarathon.h"

#include <QJsonObject>
#include <QJsonArray>
#include <QSqlQuery>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

using namespace decolog::core::cqmarathon;

class TestCqMarathon : public QObject {
    Q_OBJECT
private slots:
    void annualBandAndSpecificModeCountsAB()
    {
        const QDateTime inYear(QDate(2026,6,1),QTime(12,0),QTimeZone::UTC);
        Entry ft8{1,"K1AAA",291,5,"20m","MFSK",QDateTime(QDate(2026,1,1),QTime(0,0),QTimeZone::UTC)}; ft8.submode="FT8";
        Entry ft4{2,"DL1AAA",230,14,"20m","FT4",QDateTime(QDate(2026,12,31),QTime(23,59),QTimeZone::UTC)};
        Entry cw{3,"JA1AAA",339,25,"40m","CW",inYear};
        Entry previous{4,"VK1AAA",150,30,"20m","FT8",QDateTime(QDate(2025,12,31),QTime(23,59),QTimeZone::UTC)};
        const QList<Entry> entries{ft8,ft4,cw,previous};
        const auto mixed=select(entries,{2026,"mixed",1,0,""});
        QVERIFY(mixed.isValid()); QCOMPARE(mixed.selected.size(),3); QCOMPARE(mixed.zoneCandidates.size(),3);
        const auto band=select(entries,{2026,"mixed",1,0,"20m"});
        QCOMPARE(band.selected.size(),2); QCOMPARE(band.zoneCandidates.size(),2);
        const auto specific=select(entries,{2026,"mode:ft8",1,0,"20m"});
        QVERIFY(specific.isValid()); QCOMPARE(specific.selected.size(),1); QCOMPARE(specific.zoneCandidates.size(),1);
        QCOMPARE(specific.selected.first().qsoId,qint64(1));
        QCOMPARE(specific.toJson().object().value("selected").toArray().first().toObject().value("submode").toString(),QString("FT8"));
        QCOMPARE(select(entries,{2026,"mode:ft4",1,0,"20m"}).selected.first().qsoId,qint64(2));
        QVERIFY(!select(entries,{2026,"mode:bogus",1,0,""}).isValid());
    }
    void specificModeReadsStoredAdifSubmodeAB()
    {
        using namespace decolog::core; LogDatabase db; QVERIFY(db.open(":memory:"));
        AdifRecord q{{"CALL","K1AAA"},{"QSO_DATE","20260301"},{"TIME_ON","120000"},{"BAND","20m"},
                     {"MODE","MFSK"},{"SUBMODE","FT8"},{"DXCC","291"},{"CQZ","5"}};
        QVERIFY(db.insertQso(q,"fixture",{},true,0,false).id>0);
        QString error; const auto entries=loadEntries(db,&error); QVERIFY2(error.isEmpty(),qPrintable(error));
        QCOMPARE(entries.first().submode,QString("FT8"));
        QCOMPARE(select(entries,{2026,"mode:ft8",1,0,"20m"}).selected.size(),1);
        QCOMPARE(select(entries,{2026,"mode:ft4",1,0,"20m"}).selected.size(),0);
        QSqlQuery query(db.connection()); QVERIFY(query.exec("UPDATE qso SET adif_extra=json_object('submode','FT4')"));
        const auto overridden=loadEntries(db,&error); QVERIFY2(error.isEmpty(),qPrintable(error));
        QCOMPARE(overridden.first().submode,QString("FT4"));
        QCOMPARE(select(overridden,{2026,"mode:ft8",1,0,"20m"}).selected.size(),0);
        QCOMPARE(select(overridden,{2026,"mode:ft4",1,0,"20m"}).selected.size(),1);
    }
    void reviewExportFailsIfQslStatesCannotBeRead()
    {
        using namespace decolog::core; LogDatabase db; QVERIFY(db.open(":memory:"));
        StationProfile p; p.name="A"; p.stationCallsign="K1ABC"; const auto profile=db.saveStationProfile(p); QVERIFY(profile>0);
        AdifRecord qso{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
        const auto id=db.insertQso(qso,"fixture",{},true,profile,false).id; QVERIFY(id>0);
        QslState state; state.service="lotw"; state.rcvd="Y"; QVERIFY(db.setQslState(id,state));
        const auto good=reviewAdif(db,2026,profile); QVERIFY2(good.error.isEmpty(),qPrintable(good.error));
        QCOMPARE(adif::parse(good.bytes).records.first().value("LOTW_QSL_RCVD"),QString("Y"));
        QSqlQuery query(db.connection()); QVERIFY(query.exec("ALTER TABLE qsl_status RENAME TO qsl_status_unavailable"));
        const auto failed=reviewAdif(db,2026,profile); QVERIFY(!failed.error.isEmpty()); QVERIFY(failed.bytes.isEmpty());
        QVERIFY(query.exec("ALTER TABLE qsl_status_unavailable RENAME TO qsl_status"));
        const auto recovered=reviewAdif(db,2026,profile); QVERIFY2(recovered.error.isEmpty(),qPrintable(recovered.error));
        QCOMPARE(adif::parse(recovered.bytes).records.first().value("LOTW_QSL_RCVD"),QString("Y"));
    }
    void effectiveAdifFieldsDriveSelection()
    {
        using namespace decolog::core; LogDatabase db; QVERIFY(db.open(":memory:"));
        AdifRecord q{{"CALL","K1AAA"},{"QSO_DATE","20260301"},{"TIME_ON","120000"},{"BAND","20m"},
                     {"MODE","CW"},{"DXCC","291"},{"CQZ","5"},{"FREQ","14.1"}};
        const auto id=db.insertQso(q,"fixture",{},true,0,false).id; QVERIFY(id>0);
        QSqlQuery sql(db.connection()); QVERIFY(sql.exec("UPDATE qso SET adif_extra=json_object('call','DL1AAA','band','40m','mode','SSB','dxcc','230','cqz','14','freq','7.1','qso_date','20260402','time_on','130100')"));
        QString error; const auto entries=loadEntries(db,&error); QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(entries.size(),1);
        const auto& e=entries.first(); QCOMPARE(e.call,QString("DL1AAA")); QCOMPARE(e.band,QString("40m")); QCOMPARE(e.mode,QString("SSB"));
        QCOMPARE(e.dxcc,230); QCOMPARE(e.cqZone,14); QVERIFY(e.frequencyMhz); QCOMPARE(*e.frequencyMhz,7.1);
        QCOMPARE(e.timestamp.toUTC().toString(Qt::ISODate),QString("2026-04-02T13:01:00Z"));
        const auto result=select(entries,{2026,"phone",1}); QCOMPARE(result.selected.size(),1); QCOMPARE(result.zoneCandidates.first().cqZone,14);
        QCOMPARE(db.record(id)->value("CALL"),QString("DL1AAA"));
        QVERIFY(sql.exec("UPDATE qso SET adif_extra=json_object('band',7)"));
        QVERIFY(loadEntries(db,&error).isEmpty()); QVERIFY(error.contains("field type"));
    }
    void reviewAdifUsesEffectiveUtcYear()
    {
        using namespace decolog::core; LogDatabase db; QVERIFY(db.open(":memory:"));
        StationProfile p; p.name="A"; p.stationCallsign="K1ABC"; const auto profile=db.saveStationProfile(p); QVERIFY(profile>0);
        for (const QString& call : {QStringLiteral("K1AAA"),QStringLiteral("K1BBB")}) {
            AdifRecord q{{"CALL",call},{"QSO_DATE","20260101"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"}};
            QVERIFY(db.insertQso(q,"fixture",{},true,profile,false).id>0);
        }
        QSqlQuery sql(db.connection()); QVERIFY(sql.exec("UPDATE qso SET adif_extra=json_object('qso_date','20251231','time_on','235959','qso_date_off','20260101','time_off','000100') WHERE call='K1AAA'"));
        const auto report=reviewAdif(db,2025,profile); QVERIFY2(report.error.isEmpty(),qPrintable(report.error)); QCOMPARE(report.count,1);
        const auto parsed=adif::parse(report.bytes); QCOMPARE(parsed.records.size(),1); QCOMPARE(parsed.records.first().value("CALL"),QString("K1AAA"));
        QCOMPARE(parsed.records.first().value("QSO_DATE"),QString("20251231")); QCOMPARE(parsed.records.first().value("TIME_ON"),QString("235959"));
        QCOMPARE(parsed.records.first().value("QSO_DATE_OFF"),QString("20260101")); QCOMPARE(parsed.records.first().value("TIME_OFF"),QString("000100"));
        const auto current=reviewAdif(db,2026,profile); QVERIFY2(current.error.isEmpty(),qPrintable(current.error)); QCOMPARE(current.count,1);
        QCOMPARE(adif::parse(current.bytes).records.first().value("CALL"),QString("K1BBB"));
        QVERIFY(sql.exec("UPDATE qso SET adif_extra=json_object('qso_date','20251231','time_on','235500','time_off','0100') WHERE call='K1AAA'"));
        const auto overnight=reviewAdif(db,2025,profile); QVERIFY2(overnight.error.isEmpty(),qPrintable(overnight.error));
        const auto overnightQso=adif::parse(overnight.bytes).records.first();
        QCOMPARE(overnightQso.value("QSO_DATE_OFF"),QString("20260101")); QCOMPARE(overnightQso.value("TIME_OFF"),QString("010000"));
        QVERIFY(sql.exec("UPDATE qso SET adif_extra=json_object('qso_date','20251231','time_on','120000','time_off','1210') WHERE call='K1AAA'"));
        const auto sameDay=reviewAdif(db,2025,profile); QVERIFY2(sameDay.error.isEmpty(),qPrintable(sameDay.error));
        QCOMPARE(adif::parse(sameDay.bytes).records.first().value("QSO_DATE_OFF"),QString("20251231"));
        QVERIFY(sql.exec("UPDATE qso SET adif_extra=json_object('qso_date','20251231','time_on','120000','qso_date_off','20251230','time_off','1300') WHERE call='K1AAA'"));
        QVERIFY(reviewAdif(db,2025,profile).error.contains("ends before"));
        QVERIFY(sql.exec("UPDATE qso SET adif_extra=json_object('qso_date','20251231','time_on','235959','time_off',42) WHERE call='K1AAA'"));
        QVERIFY(!reviewAdif(db,2025,profile).error.isEmpty());
        QVERIFY(sql.exec("UPDATE qso SET adif_extra=json_object('QSO_DATE','20251231','qso_date','20260101','TIME_ON','120000') WHERE call='K1AAA'"));
        const auto ambiguous=reviewAdif(db,2025,profile); QVERIFY(!ambiguous.error.isEmpty()); QVERIFY(ambiguous.bytes.isEmpty());
        const auto ambiguousCurrent=reviewAdif(db,2026,profile); QVERIFY(ambiguousCurrent.error.contains("ambiguous")); QVERIFY(ambiguousCurrent.bytes.isEmpty());
        QString error; QVERIFY(loadEntries(db,&error).isEmpty()); QVERIFY(error.contains("ambiguous"));
        QVERIFY(sql.exec("UPDATE qso SET adif_extra='{\"QSO_DATE\":\"20251231\",\"QSO_DATE\":\"20260101\"}' WHERE call='K1AAA'"));
        const auto repeated=reviewAdif(db,2026,profile); QVERIFY(repeated.error.contains("ambiguous")); QVERIFY(repeated.bytes.isEmpty());
        QVERIFY(loadEntries(db,&error).isEmpty()); QVERIFY(error.contains("ambiguous"));
        QVERIFY(sql.exec("UPDATE qso SET adif_extra=json_object('QSO_DATE','20251231') WHERE call='K1AAA'"));
        QVERIFY2(reviewAdif(db,2025,profile).error.isEmpty(),"single field should remain usable");
        QVERIFY2(!loadEntries(db,&error).isEmpty(),qPrintable(error));
    }
    void unknownModeIsNotAssumedDigitalIn2026()
    {
        const QDateTime when(QDate(2026,3,1),QTime(12,0),QTimeZone::UTC);
        const QList<Entry> entries{{1,"K1AAA",291,5,"20m","MYSTERY",when}, {2,"K2BBB",291,3,"20m","FT8",when},
                                   {3,"K3CCC",291,4,"20m","",when}};
        const auto digital=select(entries,{2026,"digital",1});
        QCOMPARE(digital.zoneCandidates.size(),1); QCOMPARE(digital.zoneCandidates.first().qsoId,qint64(2));
        QVERIFY(digital.exclusions.join('\n').contains("unrecognised mode classification"));
        const auto mixed=select(entries,{2026,"mixed",1}); QCOMPARE(mixed.zoneCandidates.size(),2);
        QVERIFY(mixed.warnings.join('\n').contains("unrecognised mode"));
        QVERIFY(mixed.exclusions.join('\n').contains("missing recorded mode"));
    }
    void propagationEvidenceIsEditionScoped()
    {
        const QDateTime when(QDate(2026,3,1),QTime(12,0),QTimeZone::UTC);
        Entry repeater{1,"K1AAA",291,5,"20m","FM",when}; repeater.propMode="rpt";
        Entry direct{2,"K2BBB",291,3,"20m","DIGITALVOICE",when}; direct.propMode="LOS";
        const auto filtered=select({repeater,direct},{2026,"mixed",1});
        QCOMPARE(filtered.zoneCandidates.size(),1); QCOMPARE(filtered.zoneCandidates.first().qsoId,qint64(2));
        QCOMPARE(filtered.toJson().object().value("selected").toArray().first().toObject().value("propMode").toString(),QString("LOS"));
        repeater.timestamp=QDateTime(QDate(2025,3,1),QTime(12,0),QTimeZone::UTC);
        QCOMPARE(select({repeater},{2025,"mixed",1}).selected.size(),1);
    }
    void unknownPropagationNeedsReview()
    {
        const QDateTime when(QDate(2026,3,1),QTime(12,0),QTimeZone::UTC);
        Entry unknown{1,"K1AAA",291,5,"20m","CW",when}; unknown.propMode="satellite";
        Entry known{2,"DL1AAA",230,14,"20m","CW",when}; known.propMode="es";
        Entry unspecified{3,"JA1AAA",339,25,"20m","CW",when};
        const auto result=select({unknown,known,unspecified},{2026,"mixed",1});
        QCOMPARE(result.selected.size(),2); QCOMPARE(result.zoneCandidates.size(),2);
        QVERIFY(result.exclusions.join('\n').contains("unrecognised propagation"));
        unknown.propMode="SAT";
        const auto satellite=select({unknown},{2026,"mixed",1});
        QVERIFY(satellite.selected.isEmpty()); QVERIFY(satellite.exclusions.join('\n').contains("relay or assisted"));
    }
    void recordedSatelliteNameRequiresPropagationReview()
    {
        const QDateTime when(QDate(2026,3,1),QTime(12,0),QTimeZone::UTC);
        Entry satellite{1,"K1AAA",291,5,"20m","FT8",when}; satellite.satName="QO-100";
        Entry inconsistent{2,"DL1AAA",230,14,"20m","CW",when}; inconsistent.satName="AO-91"; inconsistent.propMode="LOS";
        Entry direct{3,"JA1AAA",339,25,"20m","CW",when};
        const auto result=select({satellite,inconsistent,direct},{2026,"mixed",1});
        QCOMPARE(result.selected.size(),1); QCOMPARE(result.selected.first().qsoId,qint64(3));
        QCOMPARE(result.zoneCandidates.size(),1); QCOMPARE(result.zoneCandidates.first().qsoId,qint64(3));
        QVERIFY(result.exclusions.join('\n').contains("satellite metadata"));
        satellite.satName.clear(); QCOMPARE(select({satellite},{2026,"mixed",1}).selected.size(),1);
        satellite.satName="QO-100"; satellite.timestamp=QDateTime(QDate(2025,3,1),QTime(12,0),QTimeZone::UTC);
        QCOMPARE(select({satellite},{2025,"mixed",1}).selected.size(),1);
        using namespace decolog::core; LogDatabase db; QVERIFY(db.open(":memory:"));
        AdifRecord q{{"CALL","K1AAA"},{"QSO_DATE","20260301"},{"TIME_ON","120000"},{"BAND","20m"},
                     {"MODE","FT8"},{"DXCC","291"},{"CQZ","5"},{"SAT_NAME","QO-100"}};
        const auto id=db.insertQso(q,"fixture",{},true,0,false).id; QVERIFY(id>0);
        QString error; const auto loaded=loadEntries(db,&error); QVERIFY2(error.isEmpty(),qPrintable(error));
        const auto dbResult=select(loaded,{2026,"mixed",1}); QVERIFY(dbResult.selected.isEmpty());
        QVERIFY(dbResult.zoneCandidates.isEmpty()); QCOMPARE(db.record(id)->value("SAT_NAME"),QString("QO-100"));
        QSqlQuery change(db.connection());
        QVERIFY(change.exec("UPDATE qso SET sat_name='',prop_mode='',adif_extra=json_set(COALESCE(adif_extra,'{}'),'$.sat_name','QO-100')"));
        const auto effective=loadEntries(db,&error); QVERIFY2(error.isEmpty(),qPrintable(error));
        QCOMPARE(effective.first().satName,QString("QO-100")); QVERIFY(select(effective,{2026,"mixed",1}).selected.isEmpty());
        QCOMPARE(db.record(id)->value("SAT_NAME"),QString("QO-100"));
        QVERIFY(change.exec("UPDATE qso SET adif_extra=json_set(adif_extra,'$.sat_name',42)"));
        QVERIFY(loadEntries(db,&error).isEmpty()); QVERIFY(error.contains("field type"));
    }
    void edition2026RequiresOneCandidatePerEntity()
    {
        const QDateTime when(QDate(2026,3,1),QTime(12,0),QTimeZone::UTC);
        const QList<Entry> entries{{1,"K1AAA",291,5,"20m","CW",when},{2,"K2BBB",291,3,"40m","CW",when}};
        const auto invalid=select(entries,{2026,"mixed",2}); QString error;
        QVERIFY(!invalid.isValid(&error)); QVERIFY(error.contains("2026")); QVERIFY(invalid.selected.isEmpty());
        const auto valid=select(entries,{2026,"mixed",1}); QCOMPARE(valid.selected.size(),1); QCOMPARE(valid.zoneCandidates.size(),2);
        QList<Entry> prior=entries; for (auto& e:prior) e.timestamp=QDateTime(QDate(2025,3,1),QTime(12,0),QTimeZone::UTC);
        QCOMPARE(select(prior,{2025,"mixed",2}).selected.size(),2);
    }
    void singleBandAndModeAreIndependent()
    {
        const QDateTime when(QDate(2026,3,1),QTime(12,0),QTimeZone::UTC);
        const QList<Entry> entries{{1,"K1AAA",291,5,"20m","CW",when}, {2,"DL1AAA",230,14,"40m","CW",when},
                                   {3,"JA1AAA",339,25,"20m","SSB",when}};
        Rules rules{2026,"cw",1}; rules.band="20m";
        auto single=select(entries,rules); QCOMPARE(single.selected.size(),1); QCOMPARE(single.zoneCandidates.size(),1);
        QVERIFY(single.exclusions.join('\n').contains("band mismatch"));
        QCOMPARE(single.toJson().object().value("band").toString(),QString("20m"));
        auto reviewed=single; QString error; QVERIFY(applyReviewChoices(reviewed,{1},{1},&error));
        auto file=reviewed.toJson().object(); file.insert("previewSnapshot","test");
        QVERIFY(restoreReviewChoices(single,file,"test",&error));
        auto different=select(entries,{2026,"cw",1}); QVERIFY(!restoreReviewChoices(different,file,"test",&error));
        rules.band.clear(); QCOMPARE(select(entries,rules).selected.size(),2);
        rules.category="mixed"; rules.band="20M"; QCOMPARE(select(entries,rules).selected.size(),2);
        rules.band="2m"; QVERIFY(!select(entries,rules).isValid());
    }
    void reviewedJsonRoundTripRequiresMatchingSnapshot()
    {
        const QDateTime when(QDate(2026,3,1),QTime(12,0),QTimeZone::UTC);
        const QList<Entry> entries{{1,"K1AAA",291,5,"20m","CW",when,7}, {2,"K2BBB",291,3,"20m","CW",when,7},
                                   {3,"K3CCC",291,5,"40m","CW",when,7}};
        auto original=select(entries,{2026,"mixed",1,7}); QString error;
        QVERIFY(applyReviewChoices(original,{2},{3,2},&error));
        auto file=original.toJson().object(); file.insert("previewSnapshot","snapshot-A");
        auto restored=select(entries,{2026,"mixed",1,7});
        QVERIFY(restoreReviewChoices(restored,file,"snapshot-A",&error));
        QCOMPARE(restored.selected.first().qsoId,qint64(2)); QCOMPARE(restored.zoneCandidates.first().qsoId,qint64(3));
        const auto before=restored.toJson().toJson();
        QVERIFY(!restoreReviewChoices(restored,file,"other-log",&error)); QCOMPARE(restored.toJson().toJson(),before);
        file.remove("previewSnapshot"); QVERIFY(!restoreReviewChoices(restored,file,"snapshot-A",&error));
        file.insert("previewSnapshot","snapshot-A"); file.insert("stationProfileId",8);
        QVERIFY(!restoreReviewChoices(restored,file,"snapshot-A",&error));
        file.insert("stationProfileId",7);
        auto invalid=file.value("selected").toArray(); auto row=invalid.at(0).toObject(); row.insert("qsoId",1.5); invalid[0]=row;
        file.insert("selected",invalid); QVERIFY(!restoreReviewChoices(restored,file,"snapshot-A",&error));
        QCOMPARE(restored.toJson().toJson(),before);
    }
    void reviewedChoicesAreValidatedAndExported()
    {
        const QDateTime when(QDate(2026,3,1),QTime(12,0),QTimeZone::UTC);
        const QList<Entry> entries{{1,"K1AAA",291,5,"20m","CW",when}, {2,"K2BBB",291,3,"20m","CW",when},
                                   {3,"K3CCC",291,5,"40m","CW",when}, {4,"DL1AAA",230,14,"20m","CW",when}};
        auto result=select(entries,{2026,"mixed",1}); QString error;
        QVERIFY(applyReviewChoices(result,{2,4},{3,2,4},&error));
        QCOMPARE(result.selected.at(0).qsoId,qint64(2)); QCOMPARE(result.zoneCandidates.at(0).qsoId,qint64(3));
        QCOMPARE(result.toJson().object().value("selected").toArray().at(0).toObject().value("qsoId").toInt(),2);
        const auto before=result.toJson().toJson();
        QVERIFY(!applyReviewChoices(result,{2,2},{3,2,4},&error)); QCOMPARE(result.toJson().toJson(),before);
        QVERIFY(!applyReviewChoices(result,{3,4},{2,2,4},&error)); QCOMPARE(result.toJson().toJson(),before);
        QVERIFY(!applyReviewChoices(result,{3},{3,2,4},&error)); QCOMPARE(result.toJson().toJson(),before);
        QVERIFY(!applyReviewChoices(result,{3,999},{3,2,4},&error)); QCOMPARE(result.toJson().toJson(),before);
    }
    void replacementAlternativesPreserveIndependentEntityAndZoneScopes()
    {
        const QDateTime when(QDate(2026,3,1),QTime(12,0),QTimeZone::UTC);
        const QList<Entry> entries{{1,"K1AAA",291,5,"20m","CW",when},
                                   {2,"K2BBB",291,3,"20m","CW",when},
                                   {3,"K3CCC",291,5,"40m","CW",when},
                                   {4,"K4DDD",291,5,"2m","CW",when}};
        const auto result=select(entries,{2026,"mixed",1});
        QCOMPARE(result.selected.size(),1); QCOMPARE(result.zoneCandidates.size(),2);
        QCOMPARE(result.entityAlternatives.size(),3); QCOMPARE(result.zoneAlternatives.size(),3);
        QCOMPARE(result.entityAlternatives.at(2).qsoId,qint64(3));
        QCOMPARE(result.zoneAlternatives.at(1).cqZone,3);
    }
    void discordantEntityAndZoneAreVisibleForReview()
    {
        const QDateTime when(QDate(2026,3,1),QTime(12,0),QTimeZone::UTC);
        const QList<Entry> entries{{1,"I1AAA",248,5,"20m","CW",when},
                                   {2,"K1BBB",291,3,"20m","CW",when},
                                   {3,"K1CCC",999,2,"20m","CW",when},
                                   {4,"K1DDD",0,4,"20m","CW",when}};
        const auto result=select(entries,{2026,"mixed",1});
        QCOMPARE(result.selected.size(),2); QCOMPARE(result.zoneCandidates.size(),4);
        const auto messages=result.warnings.join('\n');
        QVERIFY(messages.contains("QSO 1: CQ zone 5 is not listed for entity 248"));
        QVERIFY(!messages.contains("QSO 2: CQ zone"));
        QVERIFY(!messages.contains("QSO 3: CQ zone"));
        QVERIFY(!messages.contains("QSO 4: CQ zone"));
        QCOMPARE(result.toJson().object().value("warnings").toArray().size(),1);
        Entry african{5,"IG9AAA",248,33,"20m","CW",when}; african.region="AI";
        QVERIFY(select({african},{2026,"mixed",1}).warnings.isEmpty());
        african.cqZone=15; QVERIFY(select({african},{2026,"mixed",1}).warnings.join('\n').contains("entity 903"));
        african.timestamp=QDateTime(QDate(2025,3,1),QTime(12,0),QTimeZone::UTC);
        QVERIFY(select({african},{2025,"mixed",1}).warnings.isEmpty());
    }
    void unknownEntityDoesNotSuppressZoneCandidate()
    {
        const QDateTime when(QDate(2026,3,1),QTime(12,0),QTimeZone::UTC);
        const QList<Entry> records{{1,"K1AAA",999,5,"20m","CW",when},
                                   {2,"K1BBB",291,3,"20m","CW",when}};
        const auto result=select(records,{2026,"mixed",1});
        QCOMPARE(result.selected.size(),1); QCOMPARE(result.selected.first().qsoId,qint64(2));
        QCOMPARE(result.zoneCandidates.size(),2);
        QVERIFY(result.exclusions.join('\n').contains("entity code 999 not in published list"));
        QVERIFY(result.toJson().object().value("entityListVersion").toString().contains("2023"));
        Entry deleted=records.first(); deleted.dxcc=2;
        QVERIFY(select({deleted},{2026,"mixed",1}).selected.isEmpty());
        Entry special=records.first(); special.dxcc=906;
        QCOMPARE(select({special},{2026,"mixed",1}).selected.first().entityCode,906);
        Entry historic=records.first(); historic.timestamp=QDateTime(QDate(2025,3,1),QTime(12,0),QTimeZone::UTC);
        QCOMPARE(select({historic},{2025,"mixed",1}).selected.size(),1);
    }
    void specialEntitiesRequireMatchingRecordedRegionAndDxcc()
    {
        const QDateTime when(QDate(2026,3,1),QTime(12,0),QTimeZone::UTC);
        struct Case { int dxcc; const char* region; int code; };
        for (const auto &c : {Case{206,"IV",901}, {279,"SI",902}, {248,"AI",903},
                              {248,"SY",904}, {259,"BI",905}, {390,"ET",906}}) {
            Entry e{1,"TEST",c.dxcc,15,"20m","CW",when}; e.region=QString::fromLatin1(c.region).toLower();
            const auto result=select({e},{2026,"mixed",1}); QCOMPARE(result.selected.size(),1);
            QCOMPARE(result.selected.first().entityCode,c.code); QCOMPARE(result.selected.first().dxcc,c.dxcc);
            e.dxcc=291; QCOMPARE(select({e},{2026,"mixed",1}).selected.first().entityCode,291);
            e.dxcc=c.dxcc; e.timestamp=QDateTime(QDate(2025,3,1),QTime(12,0),QTimeZone::UTC);
            QCOMPARE(select({e},{2025,"mixed",1}).selected.first().entityCode,c.dxcc);
        }
    }
    void edition2026FiltersBandAndMobileDesignators()
    {
        const QDateTime when(QDate(2026,3,1),QTime(12,0),QTimeZone::UTC);
        const QList<Entry> entries{{1,"K1AAA",291,5,"20m","CW",when}, {2,"K1BBB",291,4,"2m","CW",when},
            {3,"K1CCC/AM",291,3,"20m","CW",when}, {4,"K1DDD/MM",291,2,"20m","CW",when},
            {5,"K1AM",291,1,"6m","CW",when}, {6,"K1EEE",291,6,"60m","CW",when}};
        const auto r=select(entries,{2026,"mixed",1}); QCOMPARE(r.zoneCandidates.size(),3);
        QCOMPARE(r.zoneCandidates[0].qsoId,qint64(1)); QCOMPARE(r.zoneCandidates[1].qsoId,qint64(5)); QCOMPARE(r.zoneCandidates[2].qsoId,qint64(6));
        QVERIFY(r.exclusions.join('\n').contains("2026 bands")); QVERIFY(r.exclusions.join('\n').contains("aeronautical")); QVERIFY(r.exclusions.join('\n').contains("maritime"));
        QVERIFY(!r.toJson().object().value("officialRulesVerified").toBool());
        Entry historic=entries[1]; historic.timestamp=QDateTime(QDate(2025,3,1),QTime(12,0),QTimeZone::UTC);
        QCOMPARE(select({historic},{2025,"mixed",1}).selected.size(),1); // do not apply unverified edition rules
    }
    void reviewAdifRejectsSameIdentityDifferentFile()
    {
        using namespace decolog::core; QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("original.sqlite"), clone=dir.filePath("clone.sqlite"); qint64 profile=0;
        { LogDatabase db; QVERIFY(db.open(path)); StationProfile p; p.name="A"; p.stationCallsign="K1ABC"; profile=db.saveStationProfile(p); QVERIFY(profile>0);
          QVERIFY(db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture",{},true,profile,false).id>0); }
        QVERIFY(QFile::copy(path,clone));
        LogDatabase original; QVERIFY(original.open(path)); const auto originalIdentity=original.identity(); const auto originalFile=original.openFileIdentity(); QVERIFY(!originalFile.isEmpty());
        LogDatabase replacement; QVERIFY(replacement.open(clone)); QCOMPARE(replacement.identity(),originalIdentity); QVERIFY(replacement.openFileIdentity()!=originalFile);
        QSqlQuery q(replacement.connection()); QVERIFY(q.exec("UPDATE qso SET call='K1BBB'"));
        const auto right=reviewAdif(original,2026,profile,originalIdentity,originalFile); QVERIFY2(right.error.isEmpty(),qPrintable(right.error));
        const auto wrong=reviewAdif(replacement,2026,profile,originalIdentity,originalFile);
        QVERIFY2(!wrong.error.isEmpty(),"a cloned identity must not authorize a different physical log");
        QVERIFY(wrong.bytes.isEmpty()); QCOMPARE(adif::parse(right.bytes).records.first().value("CALL"),QString("K1AAA"));
#ifdef Q_OS_UNIX
        q.finish(); replacement.close();
        QVERIFY(QFile::rename(path,dir.filePath("old.sqlite"))); QVERIFY(QFile::rename(clone,path));
        const auto stale=reviewAdif(original,2026,profile,originalIdentity,originalFile);
        QVERIFY(!stale.error.isEmpty()); QVERIFY(stale.bytes.isEmpty());
        LogDatabase newFile; QVERIFY(newFile.openReadOnly(path)); QCOMPARE(newFile.identity(),originalIdentity);
        const auto changed=reviewAdif(newFile,2026,profile,originalIdentity,originalFile);
        QVERIFY(!changed.error.isEmpty()); QVERIFY(changed.bytes.isEmpty());
#endif
    }

    void reviewAdifIncludesAllAlternativesAndPreservesFields()
    {
        using namespace decolog::core; LogDatabase db; QVERIFY(db.open(":memory:")); StationProfile p; p.name="A"; p.stationCallsign="K1ABC";
        const auto profile=db.saveStationProfile(p); QVERIFY(profile>0); StationProfile p2; p2.name="B"; p2.stationCallsign="K2ABC"; const auto other=db.saveStationProfile(p2); QVERIFY(other>0);
        auto add=[&](const char* call,const char* date,int dxcc,int zone,qint64 station) {
            return db.insertQso(AdifRecord{{"CALL",call},{"QSO_DATE",date},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},
                {"DXCC",QString::number(dxcc)},{"CQZ",QString::number(zone)},{"APP_TEST","kept"}},"fixture",{},true,station,false).id; };
        QVERIFY(add("K1AAA","20260101",291,5,profile)>0); QVERIFY(add("K1BBB","20260102",291,5,profile)>0);
        QVERIFY(add("K1CCC","20260103",0,3,profile)>0); QVERIFY(add("K1DDD","20250101",291,5,profile)>0); QVERIFY(add("K1EEE","20260101",291,5,other)>0); QVERIFY(add("K1BAD","20260101",291,5,profile)>0);
        QSqlQuery shift(db.connection()); QVERIFY(shift.exec("UPDATE qso SET qso_datetime_on='2027-01-01T00:30:00+01:00',qso_datetime_off='2027-01-01T00:35:00+01:00' WHERE call='K1AAA'"));
        QVERIFY(shift.exec("UPDATE qso SET qso_datetime_on='invalid' WHERE call='K1BAD'"));
        QVERIFY(shift.exec("UPDATE qso SET qso_datetime_on='2026-01-02T12:00:00',qso_datetime_off='2026-01-02T12:05:00' WHERE call='K1BBB'"));
        QString loadError; const auto loaded=loadEntries(db,&loadError); QVERIFY2(loadError.isEmpty(),qPrintable(loadError));
        bool foundLegacy=false; for (const auto& entry:loaded) if (entry.call=="K1BBB") { foundLegacy=true; QVERIFY(entry.timestamp.isValid()); QCOMPARE(entry.timestamp.timeSpec(),Qt::UTC); }
        QVERIFY(foundLegacy);
        const auto report=reviewAdif(db,2026,profile); QVERIFY2(report.error.isEmpty(),qPrintable(report.error)); QCOMPARE(report.count,3); QCOMPARE(report.invalidTimestamp,1);
        const QString sample=qEnvironmentVariable("DECOLOG_MARATHON_SAMPLE");
        if (!sample.isEmpty()) { QFile file(sample); QVERIFY(file.open(QIODevice::WriteOnly|QIODevice::Truncate)); QCOMPARE(file.write(report.bytes),qint64(report.bytes.size())); }
        const auto parsed=adif::parse(report.bytes); QCOMPARE(parsed.records.size(),3);
        QSet<QString> calls; for (const auto &r:parsed.records) { calls.insert(r.value("CALL")); QCOMPARE(r.value("APP_TEST"),QString("kept"));
            if (r.value("CALL")=="K1BBB") { QCOMPARE(r.value("QSO_DATE"),QString("20260102")); QCOMPARE(r.value("TIME_ON"),QString("120000")); QCOMPARE(r.value("TIME_OFF"),QString("120500")); } }
        QVERIFY(shift.exec("SELECT qso_datetime_on FROM qso WHERE call='K1BBB'")); QVERIFY(shift.next()); QCOMPARE(shift.value(0).toString(),QString("2026-01-02T12:00:00")); shift.finish();
        QCOMPARE(parsed.records[0].value("QSO_DATE"),QString("20261231")); QCOMPARE(parsed.records[0].value("TIME_ON"),QString("233000")); QCOMPARE(parsed.records[0].value("TIME_OFF"),QString("233500"));
        QVERIFY(calls.contains("K1AAA") && calls.contains("K1BBB") && calls.contains("K1CCC")); QCOMPARE(db.qsoCount(),qint64(6));
        QVERIFY(!reviewAdif(db,2026,0).error.isEmpty());
        QVERIFY(!reviewAdif(db,2026,profile,"wrong-identity").error.isEmpty()); QVERIFY(reviewAdif(db,2026,profile,db.identity()).error.isEmpty());
        QVERIFY(shift.exec("UPDATE qso SET mode='' WHERE call='K1BBB'")); QVERIFY(!reviewAdif(db,2026,profile).error.isEmpty());
    }
    void zoneDoesNotRequireRecordedDxcc()
    {
        const QDateTime when(QDate(2026,3,1),QTime(12,0),QTimeZone::UTC);
        const QList<Entry> entries{{1,"K1AAA",0,5,"20m","CW",when}, {2,"K2BBB",291,5,"20m","CW",when},
            {3,"K3CCC",0,0,"20m","CW",when}};
        const auto result=select(entries,{2026,"mixed",1}); QCOMPARE(result.zoneCandidates.size(),1); QCOMPARE(result.zoneCandidates.first().qsoId,qint64(1));
        QCOMPARE(result.selected.size(),1); QCOMPARE(result.selected.first().qsoId,qint64(2));
        QVERIFY(result.exclusions.join('\n').contains("no recorded entity or new valid zone"));
    }
    void modeCategoriesDistinguishPhoneCwAndDigital()
    {
        const QDateTime when(QDate(2026, 3, 1), QTime(12, 0), QTimeZone::UTC);
        const QList<Entry> entries{
            {1, QStringLiteral("K1AAA"), 291, 5, QStringLiteral("20m"), QStringLiteral("AM"), when},
            {2, QStringLiteral("DL1AAA"), 230, 14, QStringLiteral("20m"), QStringLiteral("USB"), when},
            {3, QStringLiteral("JA1AAA"), 339, 25, QStringLiteral("20m"), QStringLiteral("FT8"), when},
            {4, QStringLiteral("F1AAA"), 227, 14, QStringLiteral("20m"), QStringLiteral("CW-R"), when},
            {5, QStringLiteral("I1AAA"), 248, 15, QStringLiteral("20m"), QString(), when}
        };
        const auto phone = select(entries, {2026, QStringLiteral("phone"), 1});
        const auto digital = select(entries, {2026, QStringLiteral("digital"), 1});
        const auto cw = select(entries, {2026, QStringLiteral("cw"), 1});
        QCOMPARE(phone.selected.size(), 2);
        QCOMPARE(phone.selected.at(0).qsoId, qint64(1));
        QCOMPARE(phone.selected.at(1).qsoId, qint64(2));
        QCOMPARE(digital.selected.size(), 1);
        QCOMPARE(digital.selected.first().qsoId, qint64(3));
        QCOMPARE(cw.selected.size(), 1);
        QCOMPARE(cw.selected.first().qsoId, qint64(4));
    }

    void selectsZonesIndependentlyOfEntity()
    {
        const QDateTime when(QDate(2026, 3, 1), QTime(12, 0), QTimeZone::UTC);
        const QList<Entry> entries{
            {1, QStringLiteral("K1AAA"), 291, 5, QStringLiteral("20m"), QStringLiteral("CW"), when},
            {2, QStringLiteral("K6BBB"), 291, 3, QStringLiteral("20m"), QStringLiteral("CW"), when},
            {3, QStringLiteral("K7CCC"), 291, 3, QStringLiteral("20m"), QStringLiteral("CW"), when},
            {4, QStringLiteral("DL1ABC"), 230, 0, QStringLiteral("20m"), QStringLiteral("CW"), when},
            {5, QStringLiteral("JA1ABC"), 339, 41, QStringLiteral("20m"), QStringLiteral("CW"), when}
        };
        const auto json = select(entries, {2026, QStringLiteral("mixed"), 1}).toJson().object();
        const auto zones = json.value(QStringLiteral("zoneCandidates")).toArray();
        QCOMPARE(zones.size(), 2);
        QCOMPARE(zones.at(0).toObject().value(QStringLiteral("qsoId")).toInt(), 1);
        QCOMPARE(zones.at(1).toObject().value(QStringLiteral("qsoId")).toInt(), 2);
        QCOMPARE(zones.at(1).toObject().value(QStringLiteral("cqZone")).toInt(), 3);
        QCOMPARE(json.value(QStringLiteral("selected")).toArray().size(), 3);
        QVERIFY(!json.value(QStringLiteral("officialRulesVerified")).toBool(true));
    }

    void editionUsesUtcAcrossYearBoundary()
    {
        const auto local = QDateTime::fromString(QStringLiteral("2027-01-01T00:30:00+01:00"), Qt::ISODate);
        const auto utc = local.toUTC();
        Entry a{1, QStringLiteral("K1AAA"), 291, 5, QStringLiteral("20m"), QStringLiteral("CW"), local};
        Entry b = a;
        b.timestamp = utc;
        const Rules rules{2026, QStringLiteral("mixed"), 1};
        QCOMPARE(select({a}, rules).selected.size(), 1);
        QCOMPARE(select({b}, rules).selected.size(), 1);
        QCOMPARE(select({a}, rules).toJson().object().value(QStringLiteral("selected")),
                 select({b}, rules).toJson().object().value(QStringLiteral("selected")));
        a.timestamp = QDateTime::fromString(QStringLiteral("2026-12-31T23:30:00-01:00"), Qt::ISODate);
        b.timestamp = a.timestamp.toUTC();
        QVERIFY(select({a}, rules).selected.isEmpty());
        QVERIFY(select({b}, rules).selected.isEmpty());
        a.timestamp=QDateTime::fromString(QStringLiteral("2026-01-01T12:00:00"),Qt::ISODate);
        const auto unknown=select({a},rules); QVERIFY(unknown.selected.isEmpty()); QVERIFY(unknown.exclusions.join('\n').contains("UTC timestamp"));
    }

    void selectsDeterministicallyByEditionCategoryAndEntity()
    {
        const QDateTime t1(QDate(2026, 1, 2), QTime(10, 0), QTimeZone::UTC);
        const QDateTime t2(QDate(2026, 1, 2), QTime(11, 0), QTimeZone::UTC);
        QList<Entry> entries{
            {2, QStringLiteral("K1AAA"), 291, 5, QStringLiteral("20m"), QStringLiteral("CW"), t2},
            {1, QStringLiteral("K2BBB"), 291, 5, QStringLiteral("20m"), QStringLiteral("CW"), t1},
            {3, QStringLiteral("DL1ABC"), 230, 14, QStringLiteral("20m"), QStringLiteral("SSB"), t1},
            {4, QStringLiteral("JA1XYZ"), 339, 25, QStringLiteral("20m"), QStringLiteral("CW"), QDateTime(QDate(2026, 1, 3), QTime(9, 0), QTimeZone::UTC)},
        };
        Rules rules{2026, QStringLiteral("cw"), 1};
        const Result result = select(entries, rules);
        QCOMPARE(result.selected.size(), 2);
        QCOMPARE(result.selected.at(0).qsoId, qint64(1));
        QCOMPARE(result.selected.at(1).qsoId, qint64(4));
        QVERIFY(result.exclusions.join('\n').contains(QStringLiteral("entity limit")));
        QVERIFY(result.exclusions.join('\n').contains(QStringLiteral("category mismatch")));
        rules.stationProfileId = 7;
        Entry selected = entries.at(0);
        selected.stationProfileId = 7;
        Entry other = selected;
        other.qsoId = 10;
        other.stationProfileId = 8;
        const auto scoped = select({selected, other}, rules);
        QCOMPARE(scoped.selected.size(), 1);
        QVERIFY(scoped.exclusions.join('\n').contains(QStringLiteral("station profile")));
        const QJsonObject exported = result.toJson().object();
        QCOMPARE(exported.value(QStringLiteral("format")).toString(), QStringLiteral("decodxlog-cq-marathon-1"));
        QCOMPARE(exported.value(QStringLiteral("edition")).toInt(), 2026);
    }

    void invalidRulesAreRejectedExplicitly()
    {
        Rules bad{2026, QStringLiteral("unknown"), 1};
        const Result result = select({}, bad);
        QVERIFY(result.selected.isEmpty());
        QVERIFY(result.exclusions.first().contains(QStringLiteral("unsupported")));
    }
};

QTEST_MAIN(TestCqMarathon)
#include "tst_cqmarathon.moc"
