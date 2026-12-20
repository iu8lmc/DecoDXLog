// DecoDXLog — le regole dei contest: punti, moltiplicatori, scambio.
//
// Ogni numero qui dentro viene dal regolamento, e il commento dice da quale
// punto: un punteggio sbagliato non si vede guardando lo schermo, si vede
// quando arriva la classifica, e allora e' tardi.
#include "core/CallHistory.h"
#include "core/ContestRules.h"
#include "core/Adif.h"
#include "core/SharedSerials.h"

#include <QTest>
#include <QTimeZone>
#include <limits>

using namespace decolog::core;
using namespace decolog::core::contestrules;

namespace {

// Io sono IU8LMC: Italia, Europa, zona CQ 15, zona ITU 28.
ContestStation me()
{
    return ContestStation{248, QStringLiteral("EU"), 15, 28};
}

ContestQso qso(const QString& call, int dxcc, const QString& cont, const QString& band,
               const QString& mode = QStringLiteral("CW"), const QString& exchange = {},
               int cqZone = 0, int ituZone = 0)
{
    ContestQso q;
    q.call = call;
    q.dxcc = dxcc;
    q.continent = cont;
    q.band = band;
    q.mode = mode;
    q.exchange = exchange;
    q.cqZone = cqZone;
    q.ituZone = ituZone;
    return q;
}

} // namespace

class TestContestRules : public QObject {
    Q_OBJECT

private slots:
    void arrl10PublishesReferenceWithoutEnablingScoring()
    {
        const auto rules=forId("ARRL-10"); QVERIFY(!rules.valid);
        QCOMPARE(rules.bands,QStringList{"10m"}); QCOMPARE(rules.submitDays,7);
        QCOMPARE(rules.submitUrl,QString("https://contest-log-submission.arrl.org/"));
        QVERIFY(!rules.source.isEmpty());
        const auto unknown=forId("AL-QSO-PARTY"); QVERIFY(!unknown.valid); QVERIFY(unknown.submitUrl.isEmpty());
    }
    void cqWwMaritimeMobileOnlyMultipliesZone()
    {
        for (const auto& id : {QStringLiteral("CQ-WW-CW"), QStringLiteral("CQ-WW-SSB"), QStringLiteral("CQ-WW-RTTY")}) {
            const auto rules=forId(id);
            const auto ordinary=qso("W1AW",291,"NA","20m","RTTY","05 CT",5);
            auto maritime=ordinary; maritime.call="W1AW/MM";
            const auto normal=multipliers(rules,ordinary,me());
            const auto mobile=multipliers(rules,maritime,me());
            QVERIFY(normal.size()>=2);
            QCOMPARE(mobile,QStringList{QStringLiteral("zona 5|20m")});
            maritime.call="w1aw/mm/p"; QCOMPARE(multipliers(rules,maritime,me()),mobile);
            maritime.call="MM0ABC"; QCOMPARE(multipliers(rules,maritime,me()),normal);
        }
    }
    void conflictingGeographyRequiresReviewInGeographicContests()
    {
        auto contact=qso("K1ABC",291,"EU","20m","CW","8"); contact.geographyConflict=true;
        for (const QString& id : {QStringLiteral("CQ-WW-CW"),QStringLiteral("CQ-WPX-CW"),QStringLiteral("IARU-HF"),QStringLiteral("ARI-DX")}) {
            const auto rules=forId(id); QVERIFY(rules.valid); QVERIFY(!pointsGeographyKnown(rules,contact,me())); QCOMPARE(points(rules,contact,me()),0);
            QVERIFY2(multipliers(rules,contact,me()).isEmpty(),qPrintable(id));
        }
        contact.geographyConflict=false; const auto rules=forId("CQ-WW-CW");
        QVERIFY(pointsGeographyKnown(rules,contact,me())); QCOMPARE(points(rules,contact,me()),1); QVERIFY(!multipliers(rules,contact,me()).isEmpty());
    }
    void iaruUnknownLocationRequiresReview()
    {
        const auto rules = forId(QStringLiteral("IARU-HF"));
        auto unknown = qso("K1ABC", 291, "", "20m", "CW", "8");
        QVERIFY(!pointsGeographyKnown(rules, unknown, me()));
        QCOMPARE(points(rules, unknown, me()), 0);
        auto located = unknown; located.continent = "NA";
        QVERIFY(pointsGeographyKnown(rules, located, me()));
        QCOMPARE(points(rules, located, me()), 5);
        auto sameZone = unknown; sameZone.exchange = "28";
        QVERIFY(pointsGeographyKnown(rules, sameZone, me()));
        QCOMPARE(points(rules, sameZone, me()), 1);
        auto missingZone = located; missingZone.exchange.clear();
        QVERIFY(!pointsGeographyKnown(rules, missingZone, me()));
        QCOMPARE(points(rules, missingZone, me()), 0);
        auto hq = unknown; hq.exchange = "ARRL";
        QVERIFY(pointsGeographyKnown(rules, hq, me()));
        QCOMPARE(points(rules, hq, me()), 1);
    }

    void iaruMalformedExchangeDoesNotCreateHqMultiplier()
    {
        const auto rules = forId(QStringLiteral("IARU-HF"));
        for (const QString text : {QStringLiteral("??"), QStringLiteral("28!"), QStringLiteral("99")}) {
            const auto contact = qso("K1ABC", 291, "NA", "20m", "CW", text, 5, 8);
            QVERIFY(!checkExchange(rules, text).isEmpty());
            QVERIFY(!pointsGeographyKnown(rules, contact, me()));
            QCOMPARE(points(rules, contact, me()), 0);
            QVERIFY(multipliers(rules, contact, me()).isEmpty());
        }
        for (const QString text : {QStringLiteral("ARRL"), QStringLiteral("R1")}) {
            const auto contact = qso("K1ABC", 291, "NA", "20m", "CW", text);
            QVERIFY(checkExchange(rules, text).isEmpty());
            QCOMPARE(points(rules, contact, me()), 1);
            QCOMPARE(multipliers(rules, contact, me()).size(), 1);
        }
    }

    void arrl10UnusualReceivedReportNeedsReview()
    {
        Arrl10Contact contact; contact.call="K1ABC"; contact.contestCallIdentity="K1ABC";
        contact.band="10m"; contact.mode="CW"; contact.frequencyHz=28025000;
        contact.origin=Arrl10Origin::UnitedStates; contact.locationReviewed=true; contact.exchange="CT";
        for (const QString &report : {QString("599"),QString("59"),QString(" 579 "),QString("5NN"),QString("5nn"),QString("5AN")}) {
            contact.signalReport=report; QCOMPARE(arrl10ScoreCandidates({contact}).usable,1);
        }
        for (const QString &report : {QString("hello"),QString("000"),QString("5XN")}) {
            contact.signalReport=report; const auto score=arrl10ScoreCandidates({contact});
            QCOMPARE(score.usable,0); QCOMPARE(score.review,1); QCOMPARE(score.score,qint64(0));
            QCOMPARE(score.decisions.first().reason,QString("signal_report_needs_review"));
            QCOMPARE(contact.signalReport,report);
        }
        contact.mode="SSB"; contact.signalReport="5NN"; contact.frequencyHz=28400000;
        QCOMPARE(arrl10ScoreCandidates({contact}).review,1);
        QCOMPARE(contact.signalReport,QString("5NN"));
    }

    void arrl10ReviewedRegionConflictingWithRecordedDxccRequiresReview()
    {
        Arrl10Contact c; c.call="K1ABC"; c.contestCallIdentity="K1ABC"; c.band="10m"; c.mode="CW";
        c.frequencyHz=28025000; c.signalReport="599"; c.locationReviewed=true;
        struct Case { Arrl10Origin origin; const char* exchange; int matching; int conflicting; };
        for (const Case test : {Case{Arrl10Origin::UnitedStates,"CT",291,50},
                                Case{Arrl10Origin::UnitedStates,"AK",6,248},
                                Case{Arrl10Origin::UnitedStates,"HI",110,1},
                                Case{Arrl10Origin::Canada,"ON",1,291},
                                Case{Arrl10Origin::Mexico,"JAL",50,291}}) {
            c.origin=test.origin; c.exchange=QString::fromLatin1(test.exchange); c.dxcc=test.conflicting;
            auto result=arrl10ScoreCandidates({c}); QCOMPARE(result.review,1); QCOMPARE(result.score,qint64(0));
            QCOMPARE(result.decisions.first().reason,QString("dxcc_unverified_or_conflicting"));
            c.dxcc=test.matching; result=arrl10ScoreCandidates({c}); QCOMPARE(result.usable,1); QCOMPARE(result.score,qint64(4));
            c.dxcc=0; QCOMPARE(arrl10ScoreCandidates({c}).usable,1);
        }
    }

    void arrl10UsStateAndRecordedDxccMustAgree()
    {
        Arrl10Contact c; c.call="K1ABC"; c.contestCallIdentity="K1ABC"; c.band="10m"; c.mode="CW";
        c.frequencyHz=28025000; c.signalReport="599"; c.locationReviewed=true; c.origin=Arrl10Origin::UnitedStates;
        for (const auto& test : {qMakePair(QStringLiteral("AK"),6),qMakePair(QStringLiteral("HI"),110),qMakePair(QStringLiteral("GA"),291)}) {
            c.exchange=test.first;
            for (int dxcc : {6,110,291}) {
                c.dxcc=dxcc; const auto score=arrl10ScoreCandidates({c});
                if (dxcc==test.second) { QCOMPARE(score.usable,1); QCOMPARE(score.score,qint64(4)); }
                else { QCOMPARE(score.review,1); QCOMPARE(score.score,qint64(0)); QCOMPARE(score.decisions.first().reason,QString("dxcc_unverified_or_conflicting")); }
            }
            c.dxcc=0; QCOMPARE(arrl10ScoreCandidates({c}).usable,1);
        }
    }

    void arrl10CwCutNumberSerialIsInterpretedWithoutChangingSource()
    {
        Arrl10Contact contact; contact.call="I1ABC"; contact.contestCallIdentity="I1ABC";
        contact.band="10m"; contact.mode="CW"; contact.frequencyHz=28025000; contact.signalReport="5NN";
        contact.origin=Arrl10Origin::Dx; contact.locationReviewed=true; contact.dxcc=248; contact.dxccVerified=true;
        for (const QString &serial : {QString("ATT"),QString("aNt"),QString("009"),QString("N")}) {
            contact.exchange=serial; const auto score=arrl10ScoreCandidates({contact});
            QCOMPARE(score.usable,1); QCOMPARE(score.score,qint64(4)); QCOMPARE(contact.exchange,serial);
        }
        for (const QString &serial : {QString("TT"),QString("T"),QString("XYZ"),QString("999999999999999999999999999999")}) {
            contact.exchange=serial; const auto decision=arrl10EvaluateContact(contact);
            QCOMPARE(decision.status,Arrl10Status::Review); QCOMPARE(decision.reason,QString("invalid_serial"));
        }
        contact.mode="SSB"; contact.signalReport="59"; contact.frequencyHz=28400000; contact.exchange="ATT";
        QCOMPARE(arrl10EvaluateContact(contact).reason,QString("invalid_serial"));
    }

    void arrl10DeclaredOperatingTimeChecksBoundaries()
    {
        const QDateTime start(QDate(2026,12,12),QTime(0,0),QTimeZone::UTC);
        const auto interval=[&](qint64 begin,qint64 end) { return Arrl10OperatingInterval{start.addMSecs(begin),start.addMSecs(end)}; };
        const qint64 hour=60*60*1000;
        auto exact=arrl10DeclaredOperatingTime(start,{interval(0,12*hour),interval(12*hour+30*60*1000,36*hour+30*60*1000)});
        QVERIFY(exact.error.isEmpty()); QCOMPARE(exact.operatingMilliseconds,36*hour);
        QCOMPARE(exact.shortBreaks,0); QVERIFY(!exact.overLimit);
        auto shortBreak=arrl10DeclaredOperatingTime(start,{interval(0,hour),interval(hour+30*60*1000-1,2*hour)});
        QVERIFY(shortBreak.error.isEmpty()); QCOMPARE(shortBreak.shortBreaks,1);
        QCOMPARE(shortBreak.countedMilliseconds,2*hour);
        auto limit=arrl10DeclaredOperatingTime(start,{interval(0,18*hour),interval(18*hour+29*60*1000,36*hour+29*60*1000)});
        QCOMPARE(limit.operatingMilliseconds,36*hour); QCOMPARE(limit.countedMilliseconds,36*hour+29*60*1000); QVERIFY(limit.overLimit);
        auto validBreak=arrl10DeclaredOperatingTime(start,{interval(0,18*hour),interval(18*hour+30*60*1000,36*hour+30*60*1000)});
        QCOMPARE(validBreak.countedMilliseconds,36*hour); QVERIFY(!validBreak.overLimit);
        auto longRun=arrl10DeclaredOperatingTime(start,{interval(0,36*hour+1)});
        QVERIFY(longRun.error.isEmpty()); QVERIFY(longRun.overLimit);
        auto adjacent=arrl10DeclaredOperatingTime(start,{interval(hour,2*hour),interval(0,hour)});
        QVERIFY(adjacent.error.isEmpty()); QCOMPARE(adjacent.shortBreaks,0); QCOMPARE(adjacent.operatingMilliseconds,2*hour);
        QCOMPARE(arrl10DeclaredOperatingTime(start,{interval(0,2*hour),interval(hour,3*hour)}).error,QString("overlapping_intervals"));
        QCOMPARE(arrl10DeclaredOperatingTime(start,{interval(-1,hour)}).error,QString("invalid_interval"));
        QCOMPARE(arrl10DeclaredOperatingTime(start,{interval(47*hour,48*hour+1)}).error,QString("invalid_interval"));
        QCOMPARE(arrl10DeclaredOperatingTime(QDateTime(),{}).error,QString("invalid_period"));
        const QDateTime local(QDate(2026,12,12),QTime(0,0),QTimeZone::LocalTime);
        QCOMPARE(arrl10DeclaredOperatingTime(local,{}).error,QString("invalid_period"));
        QCOMPARE(arrl10DeclaredOperatingTime(start,{{local,local.addSecs(3600)}}).error,QString("invalid_interval"));
    }

    void arrl10ConflictingDuplicatesAreOrderIndependent()
    {
        Arrl10Contact a; a.call="K1AAA"; a.contestCallIdentity="K1AAA"; a.band="10m"; a.mode="CW";
        a.frequencyHz=28025000; a.signalReport="599"; a.origin=Arrl10Origin::UnitedStates;
        a.exchange="CT"; a.locationReviewed=true;
        auto b=a; b.exchange="MA";
        const auto first=arrl10ScoreCandidates({a,b});
        const auto reversed=arrl10ScoreCandidates({b,a});
        QCOMPARE(first.usable,0); QCOMPARE(first.review,2); QCOMPARE(first.points,qint64(0));
        QCOMPARE(reversed.usable,0); QCOMPARE(reversed.review,2); QCOMPARE(reversed.score,first.score);
        QCOMPARE(first.decisions[0].reason,QString("duplicate_conflicting_multiplier"));
        QCOMPARE(first.decisions[1].reason,QString("duplicate_conflicting_multiplier"));
        b.excludedByOperator=true;
        const auto selected=arrl10ScoreCandidates({a,b});
        QCOMPARE(selected.usable,1); QCOMPARE(selected.excluded,1); QCOMPARE(selected.points,qint64(4));
        QCOMPARE(selected.decisions[1].reason,QString("operator_excluded"));
        b.excludedByOperator=false;
        b.exchange="CT";
        const auto same=arrl10ScoreCandidates({a,b});
        QCOMPARE(same.usable,1); QCOMPARE(same.duplicates,1); QCOMPARE(same.points,qint64(4));
        b.mode="CW-R"; const auto reverseCw=arrl10ScoreCandidates({a,b});
        QCOMPARE(reverseCw.usable,1); QCOMPARE(reverseCw.duplicates,1); QCOMPARE(reverseCw.points,qint64(4));
        b.exchange="MA"; b.mode="SSB"; b.frequencyHz=28350000;
        const auto differentMode=arrl10ScoreCandidates({a,b});
        QCOMPARE(differentMode.usable,2); QCOMPARE(differentMode.review,0);
        QCOMPARE(differentMode.multiplierCount,2);
        a.mode="PHONE"; a.frequencyHz=28350000; b.exchange="CT";
        const auto samePhone=arrl10ScoreCandidates({a,b});
        QCOMPARE(samePhone.usable,1); QCOMPARE(samePhone.duplicates,1); QCOMPARE(samePhone.points,qint64(2));
    }

    void arrl10RecurringStartMatchesPublishedCalendar()
    {
        const QList<QPair<int,QDate>> dates{{2024,{2024,12,14}},{2025,{2025,12,13}},
            {2026,{2026,12,12}},{2027,{2027,12,11}},{2028,{2028,12,9}},
            {2029,{2029,12,8}},{2030,{2030,12,14}},{2031,{2031,12,13}}};
        for (const auto& [year,date] : dates) {
            const auto start=arrl10SuggestedStart(year);
            QCOMPARE(start.date(),date); QCOMPARE(start.time(),QTime(0,0)); QCOMPARE(start.offsetFromUtc(),0);
        }
        QVERIFY(!arrl10SuggestedStart(1899).isValid());
        QVERIFY(!arrl10SuggestedStart(9999).isValid());
    }

    void arrl10ReviewedPeriodIsAppliedBeforeDuplicates()
    {
        const auto parse=[](const char* date, const char* time) {
            return arrl10ContactFromAdif(AdifRecord{{"CALL","W1AW"},{"BAND","10m"},{"MODE","CW"},
                {"FREQ","28.025"},{"RST_RCVD","599"},{"SRX_STRING","CT"},{"QSO_DATE",date},{"TIME_ON",time}});
        };
        auto before=parse("20261211","235959"), start=parse("20261212","0000");
        auto last=parse("20261213","235959"), end=parse("20261214","000000"), invalid=parse("20260230","1200");
        for (auto* c : {&before,&start,&last,&end,&invalid}) {
            c->origin=Arrl10Origin::UnitedStates; c->locationReviewed=true; c->contestCallIdentity="W1AW";
        }
        last.call="K1ABC"; last.contestCallIdentity="K1ABC";
        QVERIFY(start.timeOnUtc.isValid()); QVERIFY(!invalid.timeOnUtc.isValid());
        const QDateTime period(QDate(2026,12,12),QTime(0,0),QTimeZone::UTC);
        const auto unchecked=arrl10ScoreCandidates({before,start,last,end,invalid});
        QCOMPARE(unchecked.usable,2);
        const auto checked=arrl10ScoreCandidatesForPeriod({before,start,last,end,invalid},period);
        QCOMPARE(checked.usable,2); QCOMPARE(checked.excluded,2); QCOMPARE(checked.review,1);
        QCOMPARE(checked.decisions[0].reason,QString("outside_contest_period"));
        QCOMPARE(checked.decisions[1].status,Arrl10Status::Usable);
        QCOMPARE(checked.decisions[3].reason,QString("outside_contest_period"));
        QCOMPARE(checked.decisions[4].reason,QString("time_unavailable"));
        QCOMPARE(checked.points,qint64(8));
        const auto missingPeriod=arrl10ScoreCandidatesForPeriod({start},QDateTime());
        QCOMPARE(missingPeriod.decisions[0].reason,QString("period_unreviewed"));
        const QDateTime nonUtc=QDateTime::fromString(QStringLiteral("2026-12-12T00:00:00+01:00"),Qt::ISODate);
        QCOMPARE(arrl10ScoreCandidatesForPeriod({start},nonUtc).decisions[0].reason,QString("period_unreviewed"));
        const QDateTime local(QDate(2026,12,12),QTime(0,0),QTimeZone::LocalTime);
        QCOMPARE(arrl10ScoreCandidatesForPeriod({start},local).decisions[0].reason,QString("period_unreviewed"));
        auto ambiguous=start; ambiguous.timeOnUtc=local;
        QCOMPARE(arrl10ScoreCandidatesForPeriod({ambiguous},period).decisions[0].reason,QString("time_unavailable"));
        auto badTime=parse("20261212","246000"); QVERIFY(!badTime.timeOnUtc.isValid());
    }

    void arrl10PeriodReviewChecksRecordedEnd()
    {
        const QDateTime start(QDate(2026,12,12),QTime(0,0),QTimeZone::UTC);
        Arrl10Contact c; c.call="K1ABC"; c.contestCallIdentity="K1ABC"; c.band="10m"; c.mode="CW";
        c.frequencyHz=28025000; c.signalReport="599"; c.locationReviewed=true; c.origin=Arrl10Origin::UnitedStates; c.exchange="CT";
        c.timeOnUtc=start.addSecs(48*3600-120); c.timeOffUtc=start.addSecs(48*3600-1);
        QCOMPARE(arrl10ScoreCandidatesForPeriod({c},start).usable,1);
        c.timeOffUtc=start.addSecs(48*3600);
        auto boundary=arrl10ScoreCandidatesForPeriod({c},start); QCOMPARE(boundary.review,1); QCOMPARE(boundary.score,qint64(0));
        QCOMPARE(boundary.decisions.first().reason,QString("end_outside_contest_period"));
        c.timeOffUtc=start.addSecs(48*3600+60); QCOMPARE(arrl10ScoreCandidatesForPeriod({c},start).review,1);
        c.timeOffUtc=QDateTime(); c.timeOffInvalid=true;
        QCOMPARE(arrl10ScoreCandidatesForPeriod({c},start).decisions.first().reason,QString("end_time_invalid"));
        c.timeOffInvalid=false; QCOMPARE(arrl10ScoreCandidatesForPeriod({c},start).usable,1);
    }

    void arrl10ContactCrossingStartRequiresReview()
    {
        const QDateTime start(QDate(2026,12,12),QTime(0,0),QTimeZone::UTC);
        Arrl10Contact c; c.call="K1ABC"; c.contestCallIdentity="K1ABC"; c.band="10m"; c.mode="CW";
        c.frequencyHz=28025000; c.signalReport="599"; c.locationReviewed=true; c.origin=Arrl10Origin::UnitedStates; c.exchange="CT";
        c.timeOnUtc=start.addSecs(-60); c.timeOffUtc=start.addSecs(60);
        auto score=arrl10ScoreCandidatesForPeriod({c},start); QCOMPARE(score.review,1); QCOMPARE(score.decisions.first().reason,QString("crosses_period_start"));
        c.timeOffUtc=start; score=arrl10ScoreCandidatesForPeriod({c},start); QCOMPARE(score.excluded,1);
        c.timeOffUtc=start.addSecs(-1); score=arrl10ScoreCandidatesForPeriod({c},start); QCOMPARE(score.excluded,1);
        c.timeOnUtc=start; c.timeOffUtc=start.addSecs(60); score=arrl10ScoreCandidatesForPeriod({c},start); QCOMPARE(score.usable,1);
    }

    void arrl10EndTimeUsesAdifDateRules()
    {
        AdifRecord r{{"QSO_DATE","20261212"},{"TIME_ON","235500"},{"TIME_OFF","010000"}};
        auto c=arrl10ContactFromAdif(r); QVERIFY(c.timeOffUtc.isValid()); QVERIFY(c.endDateInferred);
        QCOMPARE(c.timeOffUtc.date(),QDate(2026,12,13));
        r.set("QSO_DATE_OFF","20261212"); c=arrl10ContactFromAdif(r);
        QVERIFY(!c.timeOffUtc.isValid()); QVERIFY(c.timeOffInvalid);
        r.set("QSO_DATE_OFF","20261213"); c=arrl10ContactFromAdif(r);
        QVERIFY(c.timeOffUtc.isValid()); QVERIFY(!c.endDateInferred);
        r.set("TIME_OFF","bad"); c=arrl10ContactFromAdif(r); QVERIFY(c.timeOffInvalid);
        AdifRecord missing{{"QSO_DATE","20261212"},{"TIME_ON","1200"}};
        c=arrl10ContactFromAdif(missing); QVERIFY(!c.timeOffUtc.isValid()); QVERIFY(!c.timeOffInvalid);
    }

    void arrl10AdifAdapterDoesNotGuessOrRound()
    {
        const QList<QPair<QString,qint64>> valid{{"28",28000000},{"28.025",28025000},{"28.299999000",28299999},{"29.699999",29699999}};
        for (const auto& [frequency,hz] : valid) {
            AdifRecord r{{"CALL","w1aw/7"},{"BAND","10m"},{"MODE","CW"},{"FREQ",frequency},{"SRX","4"},{"RST_RCVD","599"}};
            const auto c=arrl10ContactFromAdif(r); QVERIFY(!c.frequencyInvalid); QCOMPARE(c.frequencyHz,hz);
            QCOMPARE(c.call,QString("W1AW/7")); QCOMPARE(c.exchange,QString("4"));
            QVERIFY(c.contestCallIdentity.isEmpty() && !c.locationReviewed && !c.dxccVerified);
        }
        for (const auto& frequency : {QStringLiteral("28.2999999"),QStringLiteral("28,025"),QStringLiteral("nan"),QStringLiteral("1e2"),QStringLiteral("0")}) {
            AdifRecord r{{"FREQ",frequency}}; const auto c=arrl10ContactFromAdif(r); QVERIFY2(c.frequencyInvalid,qPrintable(frequency));
        }
        AdifRecord digital{{"MODE","MFSK"},{"SUBMODE","FT8"}};
        QCOMPARE(arrl10ContactFromAdif(digital).mode,QString("FT8"));
        AdifRecord voice{{"MODE","SSB"},{"SUBMODE","USB"},{"SRX","123"},{"SRX_STRING","CT"}};
        const auto c=arrl10ContactFromAdif(voice); QCOMPARE(c.mode,QString("SSB")); QCOMPARE(c.exchange,QString("CT"));
        QVERIFY(!c.frequencyInvalid && c.frequencyHz==0);
    }
    void arrl10CandidateScoreDeduplicatesReviewedIdentities()
    {
        Arrl10Contact a; a.call="W1AW"; a.contestCallIdentity="W1AW"; a.band="10m"; a.mode="CW"; a.frequencyHz=28025000; a.signalReport="599";
        a.origin=Arrl10Origin::UnitedStates; a.exchange="CT"; a.locationReviewed=true;
        auto portable=a; portable.call="W1AW/7";
        auto phone=a; phone.mode="SSB"; phone.frequencyHz=28350000;
        auto other=phone; other.call="K1ABC"; other.contestCallIdentity="K1ABC"; other.exchange="MA";
        auto missing=other; missing.call="K2ABC"; missing.contestCallIdentity.clear();
        auto bad=other; bad.call="K3ABC"; bad.contestCallIdentity="K3ABC"; bad.band="20m";
        const auto result=arrl10ScoreCandidates({a,portable,phone,other,missing,bad});
        QCOMPARE(result.points,qint64(8)); QCOMPARE(result.multiplierCount,3); QCOMPARE(result.score,qint64(24));
        QCOMPARE(result.usable,3); QCOMPARE(result.duplicates,1); QCOMPARE(result.review,1); QCOMPARE(result.excluded,1);
        QCOMPARE(result.decisions.at(1).status,Arrl10Status::Duplicate);
        QCOMPARE(result.decisions.at(4).status,Arrl10Status::Review);
        const auto start=QDateTime::fromString(QStringLiteral("2026-12-12T00:00:00Z"),Qt::ISODate);
        a.timeOnUtc=start.addSecs(10); phone.timeOnUtc=start.addSecs(20);
        const auto mixed=arrl10ScoreCandidatesForPeriod({a,phone},start,QStringLiteral("MIXED"));
        const auto cw=arrl10ScoreCandidatesForPeriod({a,phone},start,QStringLiteral("CW"));
        const auto ph=arrl10ScoreCandidatesForPeriod({a,phone},start,QStringLiteral("PH"));
        QCOMPARE(mixed.score,qint64(12)); QCOMPARE(cw.score,qint64(4)); QCOMPARE(ph.score,qint64(2));
        QCOMPARE(cw.decisions.at(1).reason,QString("outside_category_mode"));
        QCOMPARE(ph.decisions.at(0).reason,QString("outside_category_mode"));
        QVERIFY(!forId("ARRL-10").valid);
    }
    void arrl10CandidateScoreMatchesPublishedArithmetic()
    {
        const QStringList us=QStringLiteral("AL AK AZ AR CA CO CT DC DE FL GA HI ID IL IN IA KS KY LA ME MD MA MI MN MS MO MT NE NV NH NJ NM NY NC ND OH OK OR PA RI SC SD TN TX UT VT VA WA WV WI WY").split(' ');
        const QStringList ca=QStringLiteral("AB BC LB MB NB NF NS NT NU ON PE QC SK YT").split(' ');
        const QStringList mx=QStringLiteral("AGS BAC BCS").split(' ');
        QList<Arrl10Contact> phoneTypes,cwTypes;
        auto add=[&](QList<Arrl10Contact>& out,Arrl10Origin origin,const QString& exchange,int dxcc,const QString& mode) {
            Arrl10Contact c; c.band="10m"; c.mode=mode; c.frequencyHz=mode=="CW" ? 28025000 : 28350000; c.signalReport=mode=="CW" ? "599" : "59";
            c.origin=origin; c.exchange=exchange; c.dxcc=dxcc; c.dxccVerified=true; c.locationReviewed=true; out << c;
        };
        for (int i=0;i<49;++i) add(phoneTypes,Arrl10Origin::UnitedStates,us[i],0,"SSB");
        for (int i=0;i<10;++i) add(phoneTypes,Arrl10Origin::Canada,ca[i],0,"SSB");
        for (const auto& value : mx) add(phoneTypes,Arrl10Origin::Mexico,value,0,"SSB");
        for (int i=0;i<20;++i) add(phoneTypes,Arrl10Origin::Dx,"1",200+i,"SSB");
        add(phoneTypes,Arrl10Origin::Maritime,"2",0,"SSB");
        for (int i=0;i<30;++i) add(cwTypes,Arrl10Origin::UnitedStates,us[i],0,"CW");
        for (int i=0;i<8;++i) add(cwTypes,Arrl10Origin::Canada,ca[i],0,"CW");
        add(cwTypes,Arrl10Origin::Mexico,mx[0],0,"CW");
        for (int i=0;i<18;++i) add(cwTypes,Arrl10Origin::Dx,"1",200+i,"CW");
        QCOMPARE(phoneTypes.size(),83); QCOMPARE(cwTypes.size(),57);
        QList<Arrl10Contact> contacts;
        for (int i=0;i<1305;++i) { auto c=phoneTypes[i%phoneTypes.size()]; c.call=c.contestCallIdentity=QString("P%1X").arg(i); contacts << c; }
        for (int i=0;i<930;++i) { auto c=cwTypes[i%cwTypes.size()]; c.call=c.contestCallIdentity=QString("C%1X").arg(i); contacts << c; }
        const auto result=arrl10ScoreCandidates(contacts);
        QCOMPARE(result.usable,2235); QCOMPARE(result.review,0); QCOMPARE(result.duplicates,0);
        QCOMPARE(result.points,qint64(6330)); QCOMPARE(result.multiplierCount,140); QCOMPARE(result.score,qint64(886200));
    }
    void arrl10ContactChecksRequiredInputsAndFrequency()
    {
        Arrl10Contact c; c.call="W1AW"; c.band="10m"; c.mode="CW"; c.frequencyHz=28025000; c.signalReport="599";
        c.origin=Arrl10Origin::UnitedStates; c.exchange="CT"; c.locationReviewed=true;
        auto r=arrl10EvaluateContact(c); QCOMPARE(r.status,Arrl10Status::Usable); QCOMPARE(r.points,4); QVERIFY(!r.multiplier.isEmpty());
        c.frequencyHz=28300000; r=arrl10EvaluateContact(c); QCOMPARE(r.status,Arrl10Status::Excluded); QCOMPARE(r.points,0);
        c.frequencyHz=28025000; c.signalReport.clear(); QCOMPARE(arrl10EvaluateContact(c).status,Arrl10Status::Review); c.signalReport="59"; c.frequencyHz=28300000;
        c.mode="SSB"; r=arrl10EvaluateContact(c); QCOMPARE(r.status,Arrl10Status::Usable); QCOMPARE(r.points,2);
        c.frequencyHz=0; QCOMPARE(arrl10EvaluateContact(c).status,Arrl10Status::Review);
        c.frequencyHz=29700000; QCOMPARE(arrl10EvaluateContact(c).status,Arrl10Status::Excluded);
        c.frequencyHz=28300000; c.band="20m"; QCOMPARE(arrl10EvaluateContact(c).status,Arrl10Status::Excluded);
        c.band="10m"; c.mode="FT8"; QCOMPARE(arrl10EvaluateContact(c).status,Arrl10Status::Excluded);
        c.mode="CW"; c.frequencyHz=28025000; c.locationReviewed=false; QCOMPARE(arrl10EvaluateContact(c).status,Arrl10Status::Review);
        c.locationReviewed=true; c.exchange="PR"; QCOMPARE(arrl10EvaluateContact(c).status,Arrl10Status::Review);
        c.origin=Arrl10Origin::Dx; c.exchange="0012"; c.dxcc=248; c.dxccVerified=false; QCOMPARE(arrl10EvaluateContact(c).status,Arrl10Status::Review);
        c.dxccVerified=true; QCOMPARE(arrl10EvaluateContact(c).status,Arrl10Status::Usable);
        c.dxcc=291; QCOMPARE(arrl10EvaluateContact(c).status,Arrl10Status::Review);
        c.dxcc=248; c.exchange="0"; QCOMPARE(arrl10EvaluateContact(c).status,Arrl10Status::Review);
        c.exchange="12A"; QCOMPARE(arrl10EvaluateContact(c).status,Arrl10Status::Usable);
        c.exchange="12X"; QCOMPARE(arrl10EvaluateContact(c).status,Arrl10Status::Review);
        c.origin=Arrl10Origin::Maritime; c.exchange="3"; QCOMPARE(arrl10EvaluateContact(c).status,Arrl10Status::Usable);
        c.exchange="4"; QCOMPARE(arrl10EvaluateContact(c).status,Arrl10Status::Review);
        QVERIFY(!forId("ARRL-10").valid);
    }
    void arrl10PropagationAndCrossBandAreNotAutomaticallyScored()
    {
        AdifRecord r{{"CALL","W1AW"},{"BAND","10m"},{"MODE","CW"},{"FREQ","28.025"},
                     {"RST_RCVD","599"},{"SRX_STRING","CT"}};
        auto evaluate=[&] { auto c=arrl10ContactFromAdif(r); c.origin=Arrl10Origin::UnitedStates;
                             c.locationReviewed=true; return arrl10EvaluateContact(c); };
        QCOMPARE(evaluate().status,Arrl10Status::Usable);
        r.set("PROP_MODE","RPT"); QCOMPARE(evaluate().reason,QString("relayed_contact"));
        r.set("PROP_MODE","ECH"); QCOMPARE(evaluate().reason,QString("relayed_contact"));
        r.set("PROP_MODE","irl"); QCOMPARE(evaluate().reason,QString("relayed_contact"));
        r.set("PROP_MODE","INTERNET"); QCOMPARE(evaluate().reason,QString("internet_path_requires_review"));
        r.set("PROP_MODE","UNKNOWN"); QCOMPARE(evaluate().reason,QString("propagation_requires_review"));
        r.set("PROP_MODE","ES"); QCOMPARE(evaluate().status,Arrl10Status::Usable);
        r.set("PROP_MODE","SAT"); QCOMPARE(evaluate().reason,QString("satellite_requires_rule_review"));
        r.set("PROP_MODE",""); r.set("SAT_NAME","AO-7"); QCOMPARE(evaluate().status,Arrl10Status::Review);
        r.set("SAT_NAME",""); r.set("BAND_RX","2m"); QCOMPARE(evaluate().reason,QString("cross_band"));
        r.set("BAND_RX","10M"); QCOMPARE(evaluate().status,Arrl10Status::Usable);
        r.set("BAND_RX",""); r.set("FREQ_RX","145.900000"); QCOMPARE(evaluate().reason,QString("cross_band"));
        r.set("FREQ_RX","28.500000"); QCOMPARE(evaluate().status,Arrl10Status::Usable);
        r.set("FREQ_RX","invalid"); QCOMPARE(evaluate().reason,QString("invalid_receive_frequency"));
    }
    void arrl10MultiplierFoundationUsesOfficialCategories()
    {
        using Origin=Arrl10Origin;
        QCOMPARE(arrl10Points("CW"),4); QCOMPARE(arrl10Points("SSB"),2);
        QCOMPARE(arrl10Points("CW-R"),4); QCOMPARE(arrl10Points("CWR"),4); QCOMPARE(arrl10Points("PHONE"),2);
        QCOMPARE(arrl10Points("FM"),2); QCOMPARE(arrl10Points("FT8"),0);
        const auto ct=arrl10Multiplier(Origin::UnitedStates,"CT",0,"SSB");
        QVERIFY(!ct.isEmpty()); QCOMPARE(arrl10Multiplier(Origin::UnitedStates,"ct",0,"USB"),ct);
        QVERIFY(arrl10Multiplier(Origin::UnitedStates,"CT",0,"CW")!=ct);
        QVERIFY(!arrl10Multiplier(Origin::UnitedStates,"AK",0,"CW").isEmpty());
        QVERIFY(!arrl10Multiplier(Origin::UnitedStates,"HI",0,"CW").isEmpty());
        QVERIFY(!arrl10Multiplier(Origin::UnitedStates,"DC",0,"CW").isEmpty());
        QVERIFY(arrl10Multiplier(Origin::UnitedStates,"PR",0,"CW").isEmpty());
        QVERIFY(!arrl10Multiplier(Origin::Canada,"LB",0,"CW").isEmpty());
        QVERIFY(!arrl10Multiplier(Origin::Canada,"NT",0,"CW").isEmpty());
        QVERIFY(arrl10Multiplier(Origin::Canada,"NWT",0,"CW").isEmpty());
        QVERIFY(!arrl10Multiplier(Origin::Mexico,"CMX",0,"CW").isEmpty());
        QVERIFY(arrl10Multiplier(Origin::Mexico,"CT",0,"CW").isEmpty());
        QVERIFY(!arrl10Multiplier(Origin::Dx,"",248,"CW").isEmpty());
        QVERIFY(arrl10Multiplier(Origin::Dx,"",0,"CW").isEmpty());
        QVERIFY(!arrl10Multiplier(Origin::Maritime,"2",0,"CW").isEmpty());
        QVERIFY(arrl10Multiplier(Origin::Maritime,"4",0,"CW").isEmpty());
        QVERIFY(arrl10Multiplier(Origin::UnitedStates,"CT",0,"FT8").isEmpty());
        QCOMPARE(1305*arrl10Points("SSB")+930*arrl10Points("CW"),6330);
        QCOMPARE((1305*arrl10Points("SSB")+930*arrl10Points("CW"))*140,886200);
        QVERIFY(!forId("ARRL-10").valid); // the full rule and desktop workflow are not implemented yet
    }
    void aContestWithoutRulesSaysSo()
    {
        // Duecentocinquanta contest hanno un identificativo, dieci hanno le
        // regole: gli altri non devono dare un punteggio inventato.
        const ContestRules unknown = forId(QStringLiteral("AL-QSO-PARTY"));
        QVERIFY(!unknown.valid);
        QCOMPARE(points(unknown, qso("W1AW", 291, "NA", "20m"), me()), 0);
        QVERIFY(multipliers(unknown, qso("W1AW", 291, "NA", "20m"), me()).isEmpty());
        QVERIFY(checkExchange(unknown, QStringLiteral("qualunque cosa")).isEmpty());

        QVERIFY(forId(QStringLiteral("CQ-WW-SSB")).valid);
        QCOMPARE(known().size(), 10);
    }

    void unknownCqVariantsDoNotInheritScoring()
    {
        for (const QString& id : {QStringLiteral("CQ-WW-VHF"),QStringLiteral("CQ-WW-RTTY-OTHER"),
                                  QStringLiteral("CQ-WPX-DIGITAL"),QStringLiteral("CQ-WPX-CW-OTHER"),QStringLiteral("CQ-WW-")}) {
            const auto rules=forId(id);
            QVERIFY2(!rules.valid,qPrintable(id));
            QCOMPARE(points(rules,qso("W1AW",291,"NA","20m"),me()),0);
            QVERIFY(multipliers(rules,qso("W1AW",291,"NA","20m"),me()).isEmpty());
            auto forged=rules; forged.valid=true;
            QCOMPARE(points(forged,qso("W1AW",291,"NA","20m"),me()),0);
            QVERIFY(multipliers(forged,qso("W1AW",291,"NA","20m"),me()).isEmpty());
        }
        for (const auto& id : known()) QVERIFY2(forId(id).valid,qPrintable(id));
        QVERIFY(forId(" cq-ww-cw ").valid); QVERIFY(forId("cq-wpx-rtty").valid);
    }

    void cqWorldWideCountsTheZoneAndTheCountry()
    {
        const ContestRules r = forId(QStringLiteral("CQ-WW-CW"));
        QCOMPARE(r.exchange, ContestRules::Exchange::CqZone);

        // Regolamento VII: stesso paese 0 punti, ma conta per il moltiplicatore.
        QCOMPARE(points(r, qso("IK0ABC", 248, "EU", "20m", "CW", "15", 15), me()), 0);
        // Stesso continente, paese diverso: 1 punto.
        QCOMPARE(points(r, qso("DL9ZZT", 230, "EU", "20m", "CW", "14", 14), me()), 1);
        // Continente diverso: 3 punti.
        QCOMPARE(points(r, qso("W1AW", 291, "NA", "20m", "CW", "5", 5), me()), 3);

        // I moltiplicatori sono due, e contano per banda.
        const QStringList mults = multipliers(r, qso("W1AW", 291, "NA", "20m", "CW", "5", 5), me());
        QCOMPARE(mults.size(), 2);
        QVERIFY(mults.at(0).contains(QStringLiteral("zona 5")));
        QVERIFY(mults.at(0).endsWith(QStringLiteral("|20m")));
        QVERIFY(mults.at(1).contains(QStringLiteral("paese 291")));
        // La stessa zona su un'altra banda e' un altro moltiplicatore.
        const QStringList other = multipliers(r, qso("W2XX", 291, "NA", "40m", "CW", "5", 5), me());
        QVERIFY(other.at(0) != mults.at(0));
        // Conta la zona mandata, non quella che il cty.csv da' al prefisso.
        QVERIFY(multipliers(r, qso("W6ABC", 291, "NA", "20m", "CW", "3", 5), me())
                    .contains(QStringLiteral("zona 3|20m")));
        // Senza scambio (uno spot) si usa quella del cty.csv.
        QVERIFY(multipliers(r, qso("W6ABC", 291, "NA", "20m", "CW", "", 5), me())
                    .contains(QStringLiteral("zona 5|20m")));
        // E il proprio paese fa moltiplicatore anche se il QSO vale zero punti.
        QCOMPARE(multipliers(r, qso("IK0ABC", 248, "EU", "20m", "CW", "15", 15), me()).size(), 2);
    }

    void inNorthAmericaTheSameContinentIsWorthTwo()
    {
        // Regolamento VII: fra due stazioni del Nord America un QSO dentro il
        // continente vale 2 punti invece di 1.
        const ContestRules r = forId(QStringLiteral("CQ-WW-SSB"));
        const ContestStation american{291, QStringLiteral("NA"), 5, 8};
        QCOMPARE(points(r, qso("VE3ABC", 1, "NA", "20m", "SSB", "5", 5), american), 2);
        // Ma per un europeo il QSO dentro l'Europa resta 1 punto.
        QCOMPARE(points(r, qso("DL9ZZT", 230, "EU", "20m", "SSB", "14", 14), me()), 1);
    }

    void wpxPaysDoubleOnTheLowBands()
    {
        const ContestRules r = forId(QStringLiteral("CQ-WPX-CW"));
        QCOMPARE(r.exchange, ContestRules::Exchange::Serial);

        // Regolamento VI: continente diverso 3 punti sulle bande alte, 6 sulle
        // basse; stesso continente 1 e 2; il proprio paese 1 su tutte.
        QCOMPARE(points(r, qso("W1AW", 291, "NA", "20m", "CW", "001"), me()), 3);
        QCOMPARE(points(r, qso("W1AW", 291, "NA", "40m", "CW", "001"), me()), 6);
        QCOMPARE(points(r, qso("DL9ZZT", 230, "EU", "20m", "CW", "001"), me()), 1);
        QCOMPARE(points(r, qso("DL9ZZT", 230, "EU", "80m", "CW", "001"), me()), 2);
        QCOMPARE(points(r, qso("IK0ABC", 248, "EU", "20m", "CW", "001"), me()), 1);
        QCOMPARE(points(r, qso("IK0ABC", 248, "EU", "160m", "CW", "001"), me()), 1);

        // Il moltiplicatore e' il prefisso, e si conta una volta sola: la stessa
        // stazione su un'altra banda non ne porta un altro.
        const QStringList first = multipliers(r, qso("DL9ZZT", 230, "EU", "20m"), me());
        const QStringList again = multipliers(r, qso("DL9ZZT", 230, "EU", "40m"), me());
        QCOMPARE(first.size(), 1);
        QCOMPARE(first, again);
        QVERIFY(first.first().contains(QStringLiteral("DL9")));
        QCOMPARE(multipliers(r, qso("N8BJQ/E", 291, "NA", "20m"), me()),
                 multipliers(r, qso("N8BJQ", 291, "NA", "20m"), me()));
        QVERIFY(multipliers(r, qso("LY1000/N8BJQ", 146, "EU", "20m"), me()).first().contains("LY1000"));
    }

    void cqPointsRequireKnownGeography()
    {
        for (const QString& id : {QStringLiteral("CQ-WW-CW"), QStringLiteral("CQ-WPX-CW"),
                                  QStringLiteral("CQ-WW-RTTY"), QStringLiteral("CQ-WPX-RTTY")}) {
            const auto rules = forId(id);
            QCOMPARE(points(rules, qso("K1ABC", 0, "", "20m"), me()), 0);
            QVERIFY(!pointsGeographyKnown(rules, qso("K1ABC", 0, "", "20m"), me()));
            QVERIFY(pointsGeographyKnown(rules, qso("K1ABC", 291, "NA", "20m"), me()));
            QCOMPARE(points(rules, qso("K1ABC", 291, "NA", "20m"), me()), 3);
            QVERIFY(!pointsGeographyKnown(rules, qso("K1ABC", 291, "XX", "20m"), me()));
        }
        const auto wpx = forId("CQ-WPX-CW");
        QCOMPARE(points(wpx, qso("DL9ZZT", 230, " eu ", "20m"), me()), 1);
    }

    void cqWorldWideRttyHasItsOwnRules()
    {
        // Il CQ WW RTTY non e' il CQ WW in un altro modo: punti, moltiplicatori,
        // bande, scadenza e portale sono suoi (cqwwrtty.com/rules).
        const ContestRules r = forId(QStringLiteral("CQ-WW-RTTY"));
        QCOMPARE(r.exchange, ContestRules::Exchange::CqZoneQth);
        QCOMPARE(r.submitUrl, QStringLiteral("https://www.cqwwrtty.com/logcheck/"));
        QCOMPARE(r.submitHours, 48);
        QVERIFY(!r.bands.contains(QStringLiteral("160m")));

        // Stesso paese 1 punto, stesso continente 2, continente diverso 3.
        QCOMPARE(points(r, qso("IK0ABC", 248, "EU", "20m", "RTTY", "15", 15), me()), 1);
        QCOMPARE(points(r, qso("DL9ZZT", 230, "EU", "20m", "RTTY", "14", 14), me()), 2);
        QCOMPARE(points(r, qso("W1AW", 291, "NA", "20m", "RTTY", "05 CT", 5), me()), 3);
        // Niente eccezione per il Nord America: fra due americani 2, non 4.
        const ContestStation american{291, QStringLiteral("NA"), 5, 8};
        QCOMPARE(points(r, qso("VE3ABC", 1, "NA", "20m", "RTTY", "04 ON", 4), american), 2);
        // I 160 metri non sono una banda della gara.
        QCOMPARE(points(r, qso("W1AW", 291, "NA", "160m", "RTTY", "05 CT", 5), me()), 0);
        QVERIFY(multipliers(r, qso("W1AW", 291, "NA", "160m", "RTTY", "05 CT", 5), me()).isEmpty());

        // Tre moltiplicatori: zona, paese e il QTH delle stazioni W/VE.
        const QStringList usa = multipliers(r, qso("W1AW", 291, "NA", "20m", "RTTY", "05 CT"), me());
        QCOMPARE(usa.size(), 3);
        QVERIFY(usa.at(0).startsWith(QStringLiteral("zona 5|")));
        QVERIFY(usa.contains(QStringLiteral("qth CT|20m")));
        // Le aree canadesi, anche scritte come nel log (NL per NF, NT per NWT).
        QVERIFY(multipliers(r, qso("VO1AA", 1, "NA", "20m", "RTTY", "05 NL"), me())
                    .contains(QStringLiteral("qth NF|20m")));
        QVERIFY(multipliers(r, qso("VE8AA", 1, "NA", "20m", "RTTY", "01 NT"), me())
                    .contains(QStringLiteral("qth NWT|20m")));
        // Senza QTH nello scambio vale lo STATE del log.
        ContestQso fromState = qso("K6XX", 291, "NA", "40m", "RTTY", "03", 3);
        fromState.state = QStringLiteral("CA");
        QVERIFY(multipliers(r, fromState, me()).contains(QStringLiteral("qth CA|40m")));
        // Alaska e Hawaii contano solo come paese; gli altri paesi non hanno QTH.
        QCOMPARE(multipliers(r, qso("KL7AA", 6, "NA", "20m", "RTTY", "01 AK"), me()).size(), 2);
        QCOMPARE(multipliers(r, qso("DL9ZZT", 230, "EU", "20m", "RTTY", "14"), me()).size(), 2);
        // Una sigla canadese da una stazione USA non e' un QTH.
        QCOMPARE(multipliers(r, qso("W1AW", 291, "NA", "20m", "RTTY", "05 ON"), me()).size(), 2);
        QCOMPARE(wveQths().size(), 49 + 14);

        // Lo scambio: la zona, e per W/VE anche il QTH.
        QVERIFY(checkExchange(r, QStringLiteral("15")).isEmpty());
        QVERIFY(checkExchange(r, QStringLiteral("14 DX")).isEmpty());
        QVERIFY(checkExchange(r, QStringLiteral("05 MA")).isEmpty());
        QVERIFY(checkExchange(r, QStringLiteral("04 PEI")).isEmpty());
        QVERIFY(!checkExchange(r, QStringLiteral("05 XX")).isEmpty());
        QVERIFY(!checkExchange(r, QStringLiteral("55 MA")).isEmpty());
        QCOMPARE(exchangeZone(QStringLiteral("05 MA")), 5);
        QCOMPARE(exchangeZone(QStringLiteral("MA")), 0);
    }

    void cqWpxRttyDoublesEvenInTheOwnCountry()
    {
        // cqwpxrtty.com/rules: 1, 2 e 3 punti su 20, 15 e 10 metri, il doppio
        // su 40 e 80. Niente 160, niente eccezione per il Nord America.
        const ContestRules r = forId(QStringLiteral("CQ-WPX-RTTY"));
        QCOMPARE(r.submitUrl, QStringLiteral("https://www.cqwpxrtty.com/logcheck/"));
        QCOMPARE(r.submitHours, 48);
        QCOMPARE(points(r, qso("IK0ABC", 248, "EU", "20m", "RTTY", "001"), me()), 1);
        QCOMPARE(points(r, qso("IK0ABC", 248, "EU", "40m", "RTTY", "001"), me()), 2);
        QCOMPARE(points(r, qso("DL9ZZT", 230, "EU", "15m", "RTTY", "001"), me()), 2);
        QCOMPARE(points(r, qso("DL9ZZT", 230, "EU", "80m", "RTTY", "001"), me()), 4);
        QCOMPARE(points(r, qso("W1AW", 291, "NA", "10m", "RTTY", "001"), me()), 3);
        QCOMPARE(points(r, qso("W1AW", 291, "NA", "40m", "RTTY", "001"), me()), 6);
        const ContestStation american{291, QStringLiteral("NA"), 5, 8};
        QCOMPARE(points(r, qso("VE3ABC", 1, "NA", "20m", "RTTY", "001"), american), 2);
        QCOMPARE(points(r, qso("W1AW", 291, "NA", "160m", "RTTY", "001"), me()), 0);
    }
    void cqWpxRttyAndCwScoreGeographyDifferently()
    {
        const auto rtty=forId("CQ-WPX-RTTY"), cw=forId("CQ-WPX-CW");
        for (const QString& band : {QStringLiteral("20m"),QStringLiteral("40m")}) {
            const bool low=band=="40m";
            const auto own=qso("IK0ABC",248,"EU",band,"CW","001");
            const auto europe=qso("DL9ZZT",230,"EU",band,"CW","001");
            const auto other=qso("W1AW",291,"NA",band,"CW","001");
            QCOMPARE(points(rtty,own,me()),low ? 2 : 1); QCOMPARE(points(cw,own,me()),1);
            QCOMPARE(points(rtty,europe,me()),low ? 4 : 2); QCOMPARE(points(cw,europe,me()),low ? 2 : 1);
            QCOMPARE(points(rtty,other,me()),low ? 6 : 3); QCOMPARE(points(cw,other,me()),low ? 6 : 3);
        }
    }

    void allCqContestsWantTheLogWithin48Hours()
    {
        for (const char* id : {"CQ-WW-CW", "CQ-WW-SSB", "CQ-WW-RTTY", "CQ-WPX-CW", "CQ-WPX-SSB", "CQ-WPX-RTTY"})
            QCOMPARE(forId(QLatin1String(id)).submitHours, 48);
        QCOMPARE(forId(QStringLiteral("CQ-WW-CW")).submitUrl, QStringLiteral("https://www.cqww.com/logcheck/"));
        // I WARC non sono bande da contest.
        QCOMPARE(points(forId(QStringLiteral("CQ-WW-CW")), qso("W1AW", 291, "NA", "30m", "CW", "5", 5), me()), 0);
        QCOMPARE(points(forId(QStringLiteral("CQ-WW-CW")), qso("W1AW", 291, "NA", "160m", "CW", "5", 5), me()), 3);
    }

    void iaruCountsZonesAndHeadquarters()
    {
        const ContestRules r = forId(QStringLiteral("IARU-HF"));
        QCOMPARE(r.exchange, ContestRules::Exchange::ItuZone);

        // Regolamento 5.1: la propria zona 1 punto, una HQ 1 punto, stessa zona
        // altro continente 1, stesso continente altra zona 3, tutto diverso 5.
        QCOMPARE(points(r, qso("IK0ABC", 248, "EU", "20m", "CW", "28", 0, 28), me()), 1);
        QCOMPARE(points(r, qso("DA0HQ", 230, "EU", "20m", "CW", "DARC"), me()), 1);
        QCOMPARE(points(r, qso("DL9ZZT", 230, "EU", "20m", "CW", "28", 0, 28), me()), 1);
        QCOMPARE(points(r, qso("SM3ABC", 284, "EU", "20m", "CW", "18", 0, 18), me()), 3);
        QCOMPARE(points(r, qso("W1AW", 291, "NA", "20m", "CW", "8", 0, 8), me()), 5);

        // 5.2: le zone e le HQ sono moltiplicatori per banda, e una HQ non porta
        // anche la zona.
        const QStringList hq = multipliers(r, qso("DA0HQ", 230, "EU", "20m", "CW", "DARC"), me());
        QCOMPARE(hq.size(), 1);
        QVERIFY(hq.first().startsWith(QStringLiteral("hq DARC")));
        const QStringList zone = multipliers(r, qso("W1AW", 291, "NA", "20m", "CW", "8", 0, 8), me());
        QCOMPARE(zone.size(), 1);
        QVERIFY(zone.first().startsWith(QStringLiteral("zona 8")));
    }

    void ariDxPaysTenForAnItalianStation()
    {
        const ContestRules r = forId(QStringLiteral("ARI-DX"));
        // Una stazione italiana vale 10 punti, anche per un italiano.
        QCOMPARE(points(r, qso("IK0ABC", 248, "EU", "20m", "SSB", "RM"), me()), 10);
        // Anche la Sardegna, che e' un'altra entita' DXCC ma lo stesso paese.
        QCOMPARE(points(r, qso("IS0ABC", 225, "EU", "20m", "SSB", "CA"), me()), 10);
        QCOMPARE(points(r, qso("DL9ZZT", 230, "EU", "20m", "SSB", "001"), me()), 1);
        QCOMPARE(points(r, qso("W1AW", 291, "NA", "20m", "SSB", "001"), me()), 3);

        // I moltiplicatori: le province delle italiane, i paesi delle altre.
        const QStringList province = multipliers(r, qso("IK0ABC", 248, "EU", "20m", "SSB", "RM"), me());
        QCOMPARE(province.size(), 1);
        QVERIFY(province.first().startsWith(QStringLiteral("prov RM")));
        const QStringList country = multipliers(r, qso("W1AW", 291, "NA", "20m", "SSB", "001"), me());
        QCOMPARE(country.size(), 1);
        QVERIFY(country.first().startsWith(QStringLiteral("paese 291")));
        // L'Italia non e' un moltiplicatore-paese: se la provincia non si capisce
        // non si conta niente.
        QVERIFY(multipliers(r, qso("IK0ABC", 248, "EU", "20m", "SSB", "boh"), me()).isEmpty());
    }

    void theAriSectionsContestPaysByBand()
    {
        const ContestRules r = forId(QStringLiteral("ARI-SEZIONI"));
        QCOMPARE(r.exchange, ContestRules::Exchange::AriSection);

        // Punto 7: 1 punto sui 40, 2 su 80 e 20, 3 su 160 e 15, 4 sui 10.
        QCOMPARE(points(r, qso("IK2ABC", 248, "EU", "40m", "SSB", "L01"), me()), 1);
        QCOMPARE(points(r, qso("IK2ABC", 248, "EU", "80m", "SSB", "L01"), me()), 2);
        QCOMPARE(points(r, qso("IK2ABC", 248, "EU", "20m", "SSB", "L01"), me()), 2);
        QCOMPARE(points(r, qso("IK2ABC", 248, "EU", "160m", "SSB", "L01"), me()), 3);
        QCOMPARE(points(r, qso("IK2ABC", 248, "EU", "15m", "SSB", "L01"), me()), 3);
        QCOMPARE(points(r, qso("IK2ABC", 248, "EU", "10m", "SSB", "L01"), me()), 4);
        // Una banda che il contest non usa non porta punti.
        QCOMPARE(points(r, qso("IK2ABC", 248, "EU", "30m", "SSB", "L01"), me()), 0);

        // Punto 8: il codice ASC conta fino a tre volte per banda, una per modo.
        const QStringList ssb = multipliers(r, qso("IK2ABC", 248, "EU", "20m", "SSB", "L01"), me());
        const QStringList cw = multipliers(r, qso("IK2DEF", 248, "EU", "20m", "CW", "L01"), me());
        const QStringList rtty = multipliers(r, qso("IK2GHI", 248, "EU", "20m", "RTTY", "L01"), me());
        QCOMPARE(ssb.size(), 1);
        QVERIFY(ssb != cw && cw != rtty && ssb != rtty);
        // Lo stesso codice nello stesso modo e sulla stessa banda e' lo stesso.
        QCOMPARE(multipliers(r, qso("IK2XYZ", 248, "EU", "20m", "SSB", "L 01"), me()), ssb);
    }

    void the4080PaysByMode()
    {
        const ContestRules r = forId(QStringLiteral("ARI-40-80"));
        // CW 3 punti, RTTY 2, SSB 1.
        QCOMPARE(points(r, qso("IK2ABC", 248, "EU", "40m", "CW", "MI"), me()), 3);
        QCOMPARE(points(r, qso("IK2ABC", 248, "EU", "40m", "RTTY", "MI"), me()), 2);
        QCOMPARE(points(r, qso("IK2ABC", 248, "EU", "80m", "SSB", "MI"), me()), 1);
        // I moltiplicatori sono le province, per banda e per modo.
        const QStringList a = multipliers(r, qso("IK2ABC", 248, "EU", "40m", "CW", "MI"), me());
        const QStringList b = multipliers(r, qso("IK2DEF", 248, "EU", "40m", "SSB", "MI"), me());
        QCOMPARE(a.size(), 1);
        QVERIFY(a != b);
    }

    void ariModeAliasesUseTheSamePointsAndMultipliers()
    {
        const auto fortyEighty=forId(QStringLiteral("ARI-40-80"));
        const auto sections=forId(QStringLiteral("ARI-SEZIONI"));
        for (const QString &alias : {QStringLiteral("CW-R"), QStringLiteral("CWR"), QStringLiteral(" cw-r ")}) {
            QCOMPARE(points(fortyEighty,qso("IK2ABC",248,"EU","40m",alias,"MI"),me()),3);
            QCOMPARE(multipliers(fortyEighty,qso("IK2ABC",248,"EU","40m",alias,"MI"),me()),
                     multipliers(fortyEighty,qso("IK2ABC",248,"EU","40m","CW","MI"),me()));
            QCOMPARE(multipliers(sections,qso("IK2ABC",248,"EU","20m",alias,"L01"),me()),
                     multipliers(sections,qso("IK2ABC",248,"EU","20m","CW","L01"),me()));
        }
        for (const QString &alias : {QStringLiteral("USB"),QStringLiteral("LSB"),QStringLiteral("PH"),QStringLiteral("PHONE")}) {
            QCOMPARE(points(fortyEighty,qso("IK2ABC",248,"EU","40m",alias,"MI"),me()),1);
            QCOMPARE(multipliers(fortyEighty,qso("IK2ABC",248,"EU","40m",alias,"MI"),me()),
                     multipliers(fortyEighty,qso("IK2ABC",248,"EU","40m","SSB","MI"),me()));
        }
    }

    void ari4080RejectsModesOutsideTheRuleSheet()
    {
        const auto rules=forId(QStringLiteral("ARI-40-80"));
        for (const QString &mode : {QStringLiteral("FT8"),QStringLiteral("FT4"),QStringLiteral("AM"),QStringLiteral("FM"),QStringLiteral(""),QStringLiteral("UNKNOWN")}) {
            const auto contact=qso("IK2ABC",248,"EU","40m",mode,"MI");
            QCOMPARE(points(rules,contact,me()),0);
            QVERIFY(multipliers(rules,contact,me()).isEmpty());
        }
        const auto reverse=qso("IK2ABC",248,"EU","40m","RTTY-R","MI");
        QCOMPARE(points(rules,reverse,me()),2);
        QCOMPARE(multipliers(rules,reverse,me()),multipliers(rules,qso("IK2ABC",248,"EU","40m","RTTY","MI"),me()));
    }

    void ari4080RequiresProvinceExchange()
    {
        const auto rules=forId(QStringLiteral("ARI-40-80"));
        QVERIFY(checkExchange(rules,"MI").isEmpty());
        QVERIFY(!checkExchange(rules,"123").isEmpty());
        QVERIFY(!checkExchange(rules,"").isEmpty());
        for (const QString &exchange : {QStringLiteral(""),QStringLiteral("123"),QStringLiteral("ZZ")}) {
            const auto contact=qso("IK2ABC",248,"EU","40m","CW",exchange);
            QCOMPARE(points(rules,contact,me()),0);
            QVERIFY(multipliers(rules,contact,me()).isEmpty());
        }
        QCOMPARE(points(rules,qso("IK2ABC",248,"EU","40m","CW","MI"),me()),3);
        QVERIFY(checkExchange(forId(QStringLiteral("ARI-DX")),"123").isEmpty());
    }

    void ari4080RequiresItalianEntityForPreliminaryScore()
    {
        const auto rules=forId(QStringLiteral("ARI-40-80"));
        const auto italy=qso("IK2ABC",248,"EU","40m","CW","MI");
        const auto sardinia=qso("IS0ABC",225,"EU","40m","CW","CA");
        const auto foreign=qso("DL1ABC",230,"EU","40m","CW","MI");
        const auto unknown=qso("K1ABC",0,"","40m","CW","MI");
        QCOMPARE(points(rules,italy,me()),3); QCOMPARE(points(rules,sardinia,me()),3);
        for (const auto &contact : {foreign,unknown}) {
            QVERIFY(!pointsGeographyKnown(rules,contact,me()));
            QCOMPARE(points(rules,contact,me()),0);
            QVERIFY(multipliers(rules,contact,me()).isEmpty());
        }
    }

    void theExchangeIsCheckedBeforeItGoesInTheLog()
    {
        // Una zona CQ sta fra 1 e 40: "55" e' un errore di battitura, e dirlo
        // adesso costa meno che ritrovarlo nel log a gara finita.
        const ContestRules ww = forId(QStringLiteral("CQ-WW-SSB"));
        QVERIFY(checkExchange(ww, QStringLiteral("15")).isEmpty());
        QVERIFY(!checkExchange(ww, QStringLiteral("55")).isEmpty());
        QVERIFY(!checkExchange(ww, QStringLiteral("EU")).isEmpty());
        QVERIFY(!checkExchange(ww, QString()).isEmpty());

        const ContestRules wpx = forId(QStringLiteral("CQ-WPX-CW"));
        QVERIFY(checkExchange(wpx, QStringLiteral("001")).isEmpty());
        QVERIFY(!checkExchange(wpx, QStringLiteral("RM")).isEmpty());

        // Nello IARU una sigla di societa' va bene quanto una zona.
        const ContestRules iaru = forId(QStringLiteral("IARU-HF"));
        QVERIFY(checkExchange(iaru, QStringLiteral("28")).isEmpty());
        QVERIFY(checkExchange(iaru, QStringLiteral("ARRL")).isEmpty());
        QVERIFY(!checkExchange(iaru, QStringLiteral("99")).isEmpty());

        // Nell'ARI DX la provincia o il progressivo.
        const ContestRules ari = forId(QStringLiteral("ARI-DX"));
        QVERIFY(checkExchange(ari, QStringLiteral("NA")).isEmpty());
        QVERIFY(checkExchange(ari, QStringLiteral("027")).isEmpty());
        QVERIFY(!checkExchange(ari, QStringLiteral("ZZ")).isEmpty());

        // Il codice ASC e' una lettera e due cifre.
        const ContestRules sez = forId(QStringLiteral("ARI-SEZIONI"));
        QVERIFY(checkExchange(sez, QStringLiteral("L01")).isEmpty());
        QVERIFY(checkExchange(sez, QStringLiteral("r 01")).isEmpty());
        QVERIFY(!checkExchange(sez, QStringLiteral("L1")).isEmpty());
        QVERIFY(!checkExchange(sez, QStringLiteral("123")).isEmpty());
    }

    void theEditionChangesTheRules()
    {
        // Il WPX: 36 ore su 48 da singolo, pause di almeno un'ora.
        const ContestRules wpx = forId(QStringLiteral("CQ-WPX-CW"));
        QCOMPARE(wpx.maxOperatingHours, 36);
        QCOMPARE(wpx.minOffMinutes, 60);
        QCOMPARE(forId(QStringLiteral("CQ-WPX-RTTY")).maxOperatingHours, 30);
        QCOMPARE(forId(QStringLiteral("CQ-WW-CW")).maxOperatingHours, 0);
        // Quest'anno: senza i 160 metri e il log entro tre giorni.
        const ContestRules changed = withOverrides(forId(QStringLiteral("CQ-WW-CW")),
                                                   {{"bands", QStringList{"80M", " 40m", "20m", "15m", "10m"}},
                                                    {"submitHours", 72}, {"maxOperatingHours", 30}});
        QCOMPARE(changed.bands, QStringList({"80m", "40m", "20m", "15m", "10m"}));
        QCOMPARE(changed.submitHours, 72);
        QCOMPARE(changed.maxOperatingHours, 30);
        QCOMPARE(changed.exchange, ContestRules::Exchange::CqZone);   // il resto com'era
        // Una gara senza scheda resta senza scheda.
        QVERIFY(!withOverrides(forId(QStringLiteral("NOPE")), {{"submitHours", 5}}).valid);
    }

    void anEditionCannotEnableUnsupportedBands()
    {
        const ContestRules base = forId(QStringLiteral("CQ-WW-CW"));
        const ContestRules invalid = withOverrides(base, {
            {"bands", QStringList{"20m", "30m"}}
        });
        QVERIFY(!invalid.valid);
        QCOMPARE(points(invalid, qso("W1AW", 291, "NA", "20m", "CW", "5", 5), me()), 0);

        const ContestRules valid = withOverrides(base, {
            {"bands", QStringList{"20M", "40m"}}
        });
        QVERIFY(valid.valid);
        QCOMPARE(valid.bands, QStringList({"20m", "40m"}));
    }

    void theTimeOnTheAir()
    {
        const ContestRules wpx = forId(QStringLiteral("CQ-WPX-SSB"));
        const QDateTime t0(QDate(2026, 3, 28), QTime(0, 0), QTimeZone::UTC);
        // Tre ore di fila (un QSO ogni 10 minuti), una pausa di 50 minuti (non
        // conta: sotto l'ora), un'ora, una pausa di due ore (conta), un'altra ora.
        QList<QDateTime> times;
        QDateTime at = t0;
        auto run = [&](int minutes) {
            for (int m = 0; m <= minutes; m += 10)
                times << at.addSecs(m * 60);
            at = times.last();
        };
        run(180);
        at = at.addSecs(50 * 60);
        run(60);
        at = at.addSecs(120 * 60);
        run(60);
        const OperatingTime t = operatingTime(wpx, times);
        QCOMPARE(t.breaks, 1);
        QCOMPARE(t.offMinutes, 120);
        QCOMPARE(t.onMinutes, 180 + 50 + 60 + 60);
        QCOMPARE(t.maxMinutes, 36 * 60);
        QVERIFY(!t.over());
        // Con un limite di quattro ore si e' fuori.
        ContestRules tight = wpx;
        tight.maxOperatingHours = 4;
        QVERIFY(operatingTime(tight, times).over());
        QCOMPARE(operatingTime(wpx, {t0}).onMinutes, 0);
    }

    void callHistoryFiles()
    {
        CallHistory h;
        QVERIFY(h.loadText(QStringLiteral(
            "# CQ WW call history, esempio\n"
            "!!Order!!,Call,Name,Loc1,CQZone,ITUZone,Exch1,State,\n"
            "W1AW,HIRAM,FN31,5,8,,CT,\n"
            "iu8lmc,MARCO,JN71,15,28,NA,,\n"
            "# a meta' file cambia l'ordine\n"
            "!!Order!!,Call,Exch1\n"
            "DA0HQ,DARC\n")));
        QCOMPARE(h.size(), 3);
        QCOMPARE(h.find(QStringLiteral("w1aw")).value(QStringLiteral("NAME")), QString("HIRAM"));
        QCOMPARE(h.value(QStringLiteral("IU8LMC"), {QStringLiteral("CQZONE")}), QString("15"));
        QCOMPARE(h.value(QStringLiteral("IU8LMC"), {QStringLiteral("STATE"), QStringLiteral("EXCH1")}), QString("NA"));
        QCOMPARE(h.value(QStringLiteral("DA0HQ"), {QStringLiteral("EXCH1")}), QString("DARC"));
        QVERIFY(h.find(QStringLiteral("K1ZZ")).isEmpty());
        // Senza !!Order!! non si capisce niente.
        CallHistory none;
        QVERIFY(!none.loadText(QStringLiteral("W1AW,HIRAM\n")));
    }

    void oneSerialForTheWholeNetwork()
    {
        // Il distributore: il PC con l'identita' piu' piccola fra i presenti.
        QVERIFY(SharedSerials::isServer(QStringLiteral("a1"), {QStringLiteral("b2"), QStringLiteral("c3")}));
        QVERIFY(!SharedSerials::isServer(QStringLiteral("b2"), {QStringLiteral("a1")}));
        QVERIFY(SharedSerials::isServer(QStringLiteral("b2"), {}));

        SharedSerials server;
        SharedSerials runner;
        // Il distributore da' 1 al secondo PC, poi usa 2 per se'.
        runner.reserve(server.serve());
        QCOMPARE(server.take(1, true, true), 2);
        // Il secondo PC usa quello che ha avuto, anche se il suo contatore dice 1.
        QCOMPARE(runner.take(1, false, true), 1);
        // Un QSO della rete con il 7: il prossimo del distributore e' 8.
        server.note(7);
        QCOMPARE(server.serve(), 8);
        // Senza numero in tasca e senza rete: il piu' alto visto piu' uno.
        runner.note(8);
        QVERIFY(!runner.hasReserved());
        QCOMPARE(runner.take(3, false, false), 9);
        QCOMPARE(runner.highest(), 9);
    }

    void serverRecordsActualIssuedNumberWhenLocalCounterIsAhead()
    {
        SharedSerials server;
        QCOMPARE(server.take(100, true, true), 100);
        QCOMPARE(server.highest(), 100);
        QCOMPARE(server.serve(), 101);
        QVERIFY(server.noteRemote(100));
    }

    void splitNetworkReportsSerialCollision()
    {
        SharedSerials first;
        SharedSerials second;
        QCOMPARE(first.take(1, false, false), 1);
        QCOMPARE(second.take(1, false, false), 1);
        QVERIFY(first.noteRemote(1));
        QVERIFY(first.collisionDetected());
        QVERIFY(!second.noteRemote(2));
        QVERIFY(!second.collisionDetected());
    }

    void sharedSerialExhaustionDoesNotWrap()
    {
        const int max=std::numeric_limits<int>::max();
        SharedSerials allocator; allocator.note(max-1);
        QCOMPARE(allocator.serve(),0); QCOMPARE(allocator.highest(),max-1);
        QCOMPARE(allocator.take(1,false,false),0);
        SharedSerials invalid; QCOMPARE(invalid.take(max,true,true),0); QCOMPARE(invalid.highest(),0);
        SharedSerials last; last.reserve(max-1); QCOMPARE(last.take(1,false,true),max-1); QCOMPARE(last.take(1,false,true),0);
    }

    void invalidSharedGrantDoesNotDiscardReservation()
    {
        SharedSerials client; client.reserve(78); QVERIFY(client.hasReserved());
        client.reserve(0); client.reserve(-1); client.reserve(std::numeric_limits<int>::max());
        QVERIFY(client.hasReserved()); QCOMPARE(client.highest(),78); QCOMPARE(client.take(1,false,true),78);
        QCOMPARE(client.take(1,false,true),79);
    }

    void repeatedUsedSharedGrantCannotBeReused()
    {
        SharedSerials client; client.reserve(78); QCOMPARE(client.take(1,false,true),78);
        client.reserve(78); QVERIFY(!client.hasReserved());
        QCOMPARE(client.take(1,false,true),79);
        SharedSerials external; external.reserve(77); external.markUsed(77);
        QVERIFY(!external.hasReserved()); external.reserve(77); QVERIFY(!external.hasReserved());
        QCOMPARE(external.take(1,false,true),78);
    }

    void laterSharedGrantDoesNotReplaceUnusedReservation()
    {
        SharedSerials client; client.reserve(78); client.reserve(79);
        QCOMPARE(client.take(1,false,true),78);
        QCOMPARE(client.take(1,false,true),80);
    }

    void restoredSerialWatermarkRejectsOldGrants()
    {
        SharedSerials allocator; QVERIFY(allocator.restorePersistedHighWater(78));
        QCOMPARE(allocator.highest(),78); allocator.reserve(78); QVERIFY(!allocator.hasReserved());
        QCOMPARE(allocator.take(1,true,true),79);
        allocator.reserve(80); QVERIFY(allocator.hasReserved());
        QVERIFY(allocator.restorePersistedHighWater(80)); QVERIFY(!allocator.hasReserved());
        QVERIFY(!allocator.restorePersistedHighWater(-1)); QCOMPARE(allocator.highest(),80);
        QVERIFY(allocator.restorePersistedHighWater(20)); QCOMPARE(allocator.highest(),80);
        QCOMPARE(allocator.take(1,false,false),81);
    }
};

QTEST_GUILESS_MAIN(TestContestRules)
#include "tst_contestrules.moc"
