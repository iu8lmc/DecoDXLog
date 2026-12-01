// DecoDXLog — il log Cabrillo: colonne al posto giusto, modi e frequenze come li
// vuole chi riceve il log.
#include "core/Cabrillo.h"

#include <QTest>

using namespace decolog::core;

class TestCabrillo : public QObject {
    Q_OBJECT

private:
    static AdifRecord qso(const QString& call, const QString& band, const QString& freq,
                          const QString& mode, const QString& submode = {},
                          const QString& stx = QStringLiteral("001"),
                          const QString& srx = QStringLiteral("034"))
    {
        AdifRecord r;
        r.set(QStringLiteral("CALL"), call);
        r.set(QStringLiteral("QSO_DATE"), QStringLiteral("20261102"));
        r.set(QStringLiteral("TIME_ON"), QStringLiteral("071122"));
        r.set(QStringLiteral("BAND"), band);
        r.set(QStringLiteral("FREQ"), freq);
        r.set(QStringLiteral("MODE"), mode);
        if (!submode.isEmpty())
            r.set(QStringLiteral("SUBMODE"), submode);
        r.set(QStringLiteral("RST_SENT"), QStringLiteral("599"));
        r.set(QStringLiteral("RST_RCVD"), QStringLiteral("599"));
        r.set(QStringLiteral("STX_STRING"), stx);
        r.set(QStringLiteral("SRX_STRING"), srx);
        return r;
    }

    static cabrillo::Info info()
    {
        cabrillo::Info i;
        i.contest = QStringLiteral("CQ-WW-CW");
        i.callsign = QStringLiteral("IU8LMC");
        i.gridLocator = QStringLiteral("JN70");
        i.operators = QStringLiteral("IU8LMC");
        return i;
    }

private slots:
    void arrl10RejectsWrongBandCategory()
    {
        auto header=info(); header.contest="ARRL-10"; header.categoryMode="CW";
        const auto contact=qso("K1ABC","10m","28.025","CW"); QString error;
        header.categoryBand="20M"; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        header.categoryBand="10M"; QVERIFY2(!cabrillo::write(header,{contact},&error).isEmpty(),qPrintable(error));
        header.categoryBand="ALL"; const auto output=cabrillo::write(header,{contact},&error);
        QVERIFY2(!output.isEmpty(),qPrintable(error)); QVERIFY(output.contains("CATEGORY-BAND: 10M\n"));
    }
    void arrl10MultiOperatorRequiresMixedMode()
    {
        auto header=info(); header.contest="ARRL-10"; header.categoryOperator="MULTI-OP"; header.categoryMode="CW";
        const auto contact=qso("K1ABC","10m","28.025","CW"); QString error;
        QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        header.categoryMode="MIXED"; QVERIFY2(!cabrillo::write(header,{contact},&error).isEmpty(),qPrintable(error));
        header.categoryOperator="SINGLE-OP"; header.categoryMode="CW"; QVERIFY2(!cabrillo::write(header,{contact},&error).isEmpty(),qPrintable(error));
        header.categoryMode="DIGI"; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        header.categoryMode="RTTY"; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        header.categoryMode="SSB"; const auto phone=qso("K1ABC","10m","28.500","SSB"); QVERIFY2(!cabrillo::write(header,{phone},&error).isEmpty(),qPrintable(error));
        header.categoryMode="FM"; const auto fm=qso("K1ABC","10m","29.600","FM"); QVERIFY(cabrillo::write(header,{fm},&error).isEmpty());
        header.categoryMode="SSB"; QVERIFY2(!cabrillo::write(header,{fm},&error).isEmpty(),qPrintable(error));
    }
    void arrl10RequiresRecordedSignalReports()
    {
        auto header=info(); header.contest="ARRL-10"; header.categoryOperator="SINGLE-OP"; header.categoryMode="CW";
        auto contact=qso("K1ABC","10m","28.025","CW"); QString error;
        QVERIFY2(!cabrillo::write(header,{contact},&error).isEmpty(),qPrintable(error));
        contact.set("RST_SENT",""); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("RST_SENT","599"); contact.set("RST_RCVD",""); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("RST_RCVD","5999"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("RST_RCVD","5NN"); QVERIFY2(!cabrillo::write(header,{contact},&error).isEmpty(),qPrintable(error));
    }
    void arrl10MultiOperatorRequiresOperatorList()
    {
        auto header=info(); header.contest="ARRL-10"; header.categoryOperator="MULTI-OP"; header.categoryMode="MIXED";
        auto contact=qso("K1ABC","10m","28.025","CW"); QString error;
        header.operators.clear(); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        header.operators="K1OP K2OP"; const auto output=cabrillo::write(header,{contact},&error);
        QVERIFY2(!output.isEmpty(),qPrintable(error)); QVERIFY(output.contains("OPERATORS: K1OP K2OP"));
        header.categoryOperator="SINGLE-OP"; header.operators.clear(); QVERIFY2(!cabrillo::write(header,{contact},&error).isEmpty(),qPrintable(error));
    }
    void arrl10MultiOperatorPowerAndTransmitter()
    {
        auto header=info(); header.contest="ARRL-10"; header.categoryOperator="MULTI-OP"; header.categoryMode="MIXED";
        auto contact=qso("K1ABC","10m","28.025","CW"); QString error;
        header.categoryPower="LOW"; header.categoryTransmitter="ONE"; QVERIFY2(!cabrillo::write(header,{contact},&error).isEmpty(),qPrintable(error));
        header.categoryPower="QRP"; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        header.categoryPower="HIGH"; header.categoryTransmitter="TWO"; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        header.categoryOperator="MULTI-TWO"; header.categoryTransmitter="ONE"; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        header.categoryOperator="SINGLE-OP"; header.categoryPower="QRP"; QVERIFY2(!cabrillo::write(header,{contact},&error).isEmpty(),qPrintable(error));
    }
    void arrl10RequiresRecordedExchanges()
    {
        auto header=info(); header.contest="ARRL-10"; header.categoryOperator="SINGLE-OP"; header.categoryMode="CW"; header.location="DX";
        auto contact=qso("K1ABC","10m","28.025","CW"); QString error;
        QVERIFY2(!cabrillo::write(header,{contact},&error).isEmpty(),qPrintable(error));
        contact.set("STX_STRING",""); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("STX","001"); QVERIFY2(!cabrillo::write(header,{contact},&error).isEmpty(),qPrintable(error));
        contact.set("SRX_STRING",""); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("SRX","034"); QVERIFY2(!cabrillo::write(header,{contact},&error).isEmpty(),qPrintable(error));
        contact.set("STX_STRING","1234567"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("STX_STRING","123456"); QVERIFY2(!cabrillo::write(header,{contact},&error).isEmpty(),qPrintable(error));
    }
    void arrl10RejectsContradictoryStationCall()
    {
        auto header=info(); header.contest="ARRL-10"; header.categoryOperator="SINGLE-OP"; header.categoryMode="CW";
        auto contact=qso("K1ABC","10m","28.025","CW"); QString error;
        contact.set("STATION_CALLSIGN",header.callsign.toLower());
        QVERIFY2(!cabrillo::write(header,{contact},&error).isEmpty(),qPrintable(error));
        contact.set("STATION_CALLSIGN","K2OTHER"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("STATION_CALLSIGN",""); QVERIFY2(!cabrillo::write(header,{contact},&error).isEmpty(),qPrintable(error));
    }
    void arrl10RequiresContestBandModeAndCwFrequency()
    {
        auto header=info(); header.contest="ARRL-10"; header.categoryOperator="SINGLE-OP"; header.categoryMode="MIXED"; QString error;
        auto contact=qso("K1ABC","10m","28.025","CW"); QVERIFY2(!cabrillo::write(header,{contact},&error).isEmpty(),qPrintable(error));
        contact.set("BAND","20m"); contact.set("FREQ","14.025"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("BAND","10m"); contact.set("FREQ","28.074"); contact.set("MODE","FT8"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("MODE","CW"); contact.set("FREQ","28.300"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("FREQ",""); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("MODE","FM"); contact.set("FREQ","29.600"); QVERIFY2(!cabrillo::write(header,{contact},&error).isEmpty(),qPrintable(error));
        contact.set("FREQ","29.6999"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
    }
    void arrl10RejectsCrossBandAndRelayedContacts()
    {
        auto header=info(); header.contest="ARRL-10"; header.categoryMode="MIXED";
        auto contact=qso("K1ABC","10m","28.025","CW"); QString error;
        QVERIFY2(!cabrillo::write(header,{contact},&error).isEmpty(),qPrintable(error));
        contact.set("BAND_RX","20m"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("BAND_RX","10m"); contact.set("FREQ_RX","14.100"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("FREQ_RX","28.100"); QVERIFY2(!cabrillo::write(header,{contact},&error).isEmpty(),qPrintable(error));
        contact.set("PROP_MODE","RPT"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("PROP_MODE","ES"); QVERIFY2(!cabrillo::write(header,{contact},&error).isEmpty(),qPrintable(error));
        contact.set("SAT_NAME","QO-100"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("SAT_NAME",""); contact.set("FREQ_RX","invalid"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
    }
    void arrl10RetainsOtherPhoneOrCwContacts()
    {
        auto header=info(); header.contest="ARRL-10"; header.categoryOperator="SINGLE-OP"; header.categoryMode="CW";
        auto cw=qso("K1ABC","10m","28.025","CW"); auto phone=qso("K2ABC","10m","29.600","FM"); QString error;
        const auto output=cabrillo::write(header,{cw,phone},&error); QVERIFY2(!output.isEmpty(),qPrintable(error));
        QVERIFY(output.contains("K1ABC")); QVERIFY(output.contains("K2ABC"));
        header.categoryMode="MIXED"; const auto mixed=cabrillo::write(header,{cw,phone},&error);
        QVERIFY2(!mixed.isEmpty(),qPrintable(error)); QVERIFY(mixed.contains("K1ABC")); QVERIFY(mixed.contains("K2ABC"));
    }
    void cqwpxRequiresRecordedSentSerial()
    {
        for (const QString contest : {QStringLiteral("CQ-WPX-CW"),QStringLiteral("CQ-WPX-SSB"),QStringLiteral("CQ-WPX-RTTY")}) {
            auto header=info(); header.contest=contest; header.location="DX";
            auto contact=qso("K1ABC","20m","14.025",contest.endsWith("CW") ? "CW" : contest.endsWith("SSB") ? "SSB" : "RTTY");
            QString error; QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
            contact.set("STX_STRING",""); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
            contact.set("STX_STRING","000"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
            contact.set("STX_STRING","ABC"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
            contact.set("STX_STRING",""); contact.set("STX","42"); QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
        }
    }
    void cqwpxRequiresRecordedReceivedSerial()
    {
        for (const QString contest : {QStringLiteral("CQ-WPX-CW"),QStringLiteral("CQ-WPX-SSB"),QStringLiteral("CQ-WPX-RTTY")}) {
            auto header=info(); header.contest=contest;
            auto contact=qso("K1ABC","20m","14.025",contest.endsWith("CW") ? "CW" : contest.endsWith("SSB") ? "SSB" : "RTTY");
            QString error; QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
            contact.set("SRX_STRING",""); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
            contact.set("SRX_STRING","000"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
            contact.set("SRX_STRING","BAD"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
            contact.set("SRX_STRING",""); contact.set("SRX","42"); QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
        }
    }
    void cqwpxMultiTwoRequiresTransmitterId()
    {
        for (const QString contest : {QStringLiteral("CQ-WPX-CW"),QStringLiteral("CQ-WPX-SSB"),QStringLiteral("CQ-WPX-RTTY")}) {
            for (const bool explicitCategory : {false,true}) {
                auto header=info(); header.contest=contest;
                header.categoryOperator=explicitCategory ? "MULTI-OP" : "MULTI-TWO";
                if (explicitCategory) header.categoryTransmitter="TWO";
                auto contact=qso("K1ABC","20m","14.025",contest.endsWith("CW") ? "CW" : contest.endsWith("SSB") ? "SSB" : "RTTY");
                QString error; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
                contact.set("APP_DECOLOG_CONTEST_TX_ID","2"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
                for (const QString id : {QStringLiteral("0"),QStringLiteral("1")}) {
                    contact.set("APP_DECOLOG_CONTEST_TX_ID",id); const auto output=cabrillo::write(header,{contact},&error); QVERIFY2(!output.isEmpty(),qPrintable(error));
                    const auto line=output.mid(output.indexOf("QSO: ")).split('\n').first(); QCOMPARE(line.size(),81); QCOMPARE(line.at(80),id.toUtf8().at(0));
                }
            }
        }
    }
    void cqwpxMultiTwoExplainsOverlongQsoLine()
    {
        auto header=info(); header.contest="CQ-WPX-CW"; header.categoryOperator="MULTI-TWO";
        auto contact=qso("VERYLONGCALLSIGN123","20m","14.025","CW"); contact.set("APP_DECOLOG_CONTEST_TX_ID","1");
        QString error; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        QVERIFY2(error.contains("column 81"),qPrintable(error));
        contact.set("CALL","K1ABC"); QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
    }
    void cqwpxRequiresRecordedReports()
    {
        for (const QString contest : {QStringLiteral("CQ-WPX-CW"),QStringLiteral("CQ-WPX-SSB"),QStringLiteral("CQ-WPX-RTTY")}) {
            auto header=info(); header.contest=contest;
            auto contact=qso("K1ABC","20m","14.025",contest.endsWith("CW") ? "CW" : contest.endsWith("SSB") ? "SSB" : "RTTY");
            QString error; QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
            contact.set("RST_SENT",""); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
            contact.set("RST_SENT","599"); contact.set("RST_RCVD",""); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        }
    }
    void cqwpxRttyUsesRequiredCategoryMode()
    {
        auto header=info(); header.contest="CQ-WPX-RTTY"; auto contact=qso("K1ABC","20m","14.080","RTTY"); QString error;
        for (const QString mode : {QString(),QStringLiteral("MIXED"),QStringLiteral("DIGITAL"),QStringLiteral("DIGI"),QStringLiteral("RTTY")}) {
            header.categoryMode=mode; const auto output=cabrillo::write(header,{contact},&error);
            QVERIFY2(!output.isEmpty(),qPrintable(error)); QVERIFY(output.contains("CATEGORY-MODE: RTTY\n"));
        }
        header.categoryMode="CW"; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        header.categoryMode="SSB"; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        header.categoryMode="FM"; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
    }
    void cqwpxRttyRejectsWrongModeOrBand()
    {
        auto header=info(); header.contest="CQ-WPX-RTTY"; header.categoryMode="RTTY"; QString error;
        auto good=qso("K1ABC","20m","14.080","RTTY"); QVERIFY(!cabrillo::write(header,{good},&error).isEmpty());
        auto wrongMode=good; wrongMode.set("MODE","CW"); QVERIFY(cabrillo::write(header,{wrongMode},&error).isEmpty());
        auto wrongBand=good; wrongBand.set("BAND","160m"); wrongBand.set("FREQ","1.830"); QVERIFY(cabrillo::write(header,{wrongBand},&error).isEmpty());
        auto otherBand=good; otherBand.set("BAND","40m"); otherBand.set("FREQ","7.080"); QVERIFY(!cabrillo::write(header,{otherBand},&error).isEmpty());
    }
    void cqwpxCwAndSsbRejectWrongModeOrBand()
    {
        for (const QString contest : {QStringLiteral("CQ-WPX-CW"),QStringLiteral("CQ-WPX-SSB")}) {
            auto header=info(); header.contest=contest; QString error;
            const QString mode=contest.endsWith("CW") ? "CW" : "SSB";
            auto good=qso("K1ABC","20m","14.025",mode); QVERIFY(!cabrillo::write(header,{good},&error).isEmpty());
            auto wrongMode=good; wrongMode.set("MODE",mode=="CW" ? "SSB" : "CW"); QVERIFY(cabrillo::write(header,{wrongMode},&error).isEmpty());
            if (mode=="SSB") { wrongMode.set("MODE","AM"); QVERIFY(cabrillo::write(header,{wrongMode},&error).isEmpty()); }
            auto wrongBand=good; wrongBand.set("BAND","30m"); wrongBand.set("FREQ","10.120"); QVERIFY(cabrillo::write(header,{wrongBand},&error).isEmpty());
            auto otherBand=good; otherBand.set("BAND","40m"); otherBand.set("FREQ","7.080"); QVERIFY(!cabrillo::write(header,{otherBand},&error).isEmpty());
        }
    }
    void cqwpxCwAndSsbUseContestCategoryMode()
    {
        for (const QString contest : {QStringLiteral("CQ-WPX-CW"),QStringLiteral("CQ-WPX-SSB")}) {
            auto header=info(); header.contest=contest;
            const QString mode=contest.endsWith("CW") ? "CW" : "SSB";
            auto contact=qso("K1ABC","20m","14.025",mode); QString error;
            for (const QString input : {QString(),QStringLiteral("MIXED"),mode}) {
                header.categoryMode=input; const auto output=cabrillo::write(header,{contact},&error);
                QVERIFY2(!output.isEmpty(),qPrintable(error)); QVERIFY(output.contains("CATEGORY-MODE: "+mode.toUtf8()+"\n"));
            }
            header.categoryMode=mode=="CW" ? "SSB" : "CW"; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
            header.categoryMode="DIGITAL"; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        }
    }
    void cqwpxCategoryBandMatchesContest()
    {
        for (const QString contest : {QStringLiteral("CQ-WPX-CW"),QStringLiteral("CQ-WPX-SSB"),QStringLiteral("CQ-WPX-RTTY")}) {
            auto header=info(); header.contest=contest;
            const QString mode=contest.endsWith("CW") ? "CW" : contest.endsWith("SSB") ? "SSB" : "RTTY";
            auto contact=qso("K1ABC","20m","14.025",mode); QString error;
            for (const QString band : {QStringLiteral("ALL"),QStringLiteral("20M"),QStringLiteral("40M")}) {
                header.categoryBand=band; QVERIFY2(!cabrillo::write(header,{contact},&error).isEmpty(),qPrintable(error));
            }
            header.categoryBand="6M"; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
            header.categoryBand="160M"; QCOMPARE(cabrillo::write(header,{contact},&error).isEmpty(),contest.endsWith("RTTY"));
        }
    }
    void cqwpxExportIsChronological()
    {
        auto header=info(); header.contest="CQ-WPX-CW";
        auto later=qso("K1LATE","20m","14.025","CW"); later.set("QSO_DATE","20260329"); later.set("TIME_ON","000100");
        auto earlier=qso("K1EARLY","20m","14.025","CW"); earlier.set("QSO_DATE","20260328"); earlier.set("TIME_ON","235900");
        QString error; const auto output=cabrillo::write(header,{later,earlier},&error); QVERIFY2(!output.isEmpty(),qPrintable(error));
        QVERIFY(output.indexOf("K1EARLY")<output.indexOf("K1LATE"));
    }
    void cqwpxMultiOperatorRequiresOperators()
    {
        for (const QString contest : {QStringLiteral("CQ-WPX-CW"),QStringLiteral("CQ-WPX-SSB")}) {
            auto header=info(); header.contest=contest; header.categoryOperator="MULTI-ONE"; header.operators.clear();
            auto contact=qso("K1ABC","20m","14.025",contest.endsWith("CW") ? "CW" : "SSB"); QString error;
            QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
            header.operators="K1ABC K1DEF"; QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
            header.categoryOperator="SINGLE-OP"; header.operators.clear(); QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
        }
    }
    void cqwpxMultiOperatorRequiresAllBandCategory()
    {
        for (const QString contest : {QStringLiteral("CQ-WPX-CW"),QStringLiteral("CQ-WPX-SSB"),QStringLiteral("CQ-WPX-RTTY")}) {
            auto header=info(); header.contest=contest; header.operators="K1ABC K1DEF";
            auto contact=qso("K1ABC","20m","14.025",contest.endsWith("CW") ? "CW" : contest.endsWith("SSB") ? "SSB" : "RTTY"); QString error;
            contact.set("APP_DECOLOG_CONTEST_TX_ID","0");
            for (const QString op : {QStringLiteral("MULTI-ONE"),QStringLiteral("MULTI-TWO"),QStringLiteral("MULTI-OP")}) {
                header.categoryOperator=op; header.categoryTransmitter=op=="MULTI-ONE" ? "ONE" : "TWO";
                header.categoryBand="20M"; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty()); QVERIFY(error.contains("all band",Qt::CaseInsensitive));
                header.categoryBand="ALL"; QVERIFY2(!cabrillo::write(header,{contact},&error).isEmpty(),qPrintable(error));
            }
            header.categoryOperator="SINGLE-OP"; header.categoryBand="20M"; QVERIFY2(!cabrillo::write(header,{contact},&error).isEmpty(),qPrintable(error));
        }
    }
    void cqwpxSupportsUnlimitedTransmitterHeader()
    {
        for (const QString contest : {QStringLiteral("CQ-WPX-CW"),QStringLiteral("CQ-WPX-SSB"),QStringLiteral("CQ-WPX-RTTY")}) {
            auto header=info(); header.contest=contest; header.categoryOperator="MULTI-OP"; header.categoryTransmitter="UNLIMITED"; header.categoryBand="ALL"; header.operators="K1ABC K1DEF";
            const auto contact=qso("K1ABC","20m","14.025",contest.endsWith("CW") ? "CW" : contest.endsWith("SSB") ? "SSB" : "RTTY");
            QString error; const auto output=cabrillo::write(header,{contact},&error); QVERIFY2(!output.isEmpty(),qPrintable(error));
            QVERIFY(output.contains("CATEGORY-OPERATOR: MULTI-OP\n")); QVERIFY(output.contains("CATEGORY-TRANSMITTER: UNLIMITED\n"));
            header.categoryOperator="SINGLE-OP"; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        }
    }
    void cqwpxMultiTransmitterKeepsRecordedSerialsForReview()
    {
        for (const QString transmitter : {QStringLiteral("TWO"),QStringLiteral("UNLIMITED")}) {
            auto header=info(); header.contest="CQ-WPX-CW"; header.categoryOperator="MULTI-OP"; header.categoryTransmitter=transmitter; header.operators="K1ABC K1DEF";
            auto a=qso("K1AAA","20m","14.025","CW"), b=qso("K1BBB","40m","7.025","CW");
            a.set("APP_DECOLOG_CONTEST_TX_ID","0"); b.set("APP_DECOLOG_CONTEST_TX_ID","1");
            a.set("STX_STRING","1"); b.set("STX_STRING","001"); QString error;
            const auto across=cabrillo::write(header,{a,b},&error); QVERIFY2(!across.isEmpty(),qPrintable(error));
            b.set("BAND","20m"); b.set("FREQ","14.030");
            const auto same=cabrillo::write(header,{a,b},&error); QVERIFY2(!same.isEmpty(),qPrintable(error));
            QVERIFY(same.contains("K1AAA")); QVERIFY(same.contains("K1BBB")); QVERIFY(same.contains("001"));
        }
    }
    void cqwpxSerialReuseIsGroupedByBand()
    {
        auto a=qso("K1AAA","20m","14.025","CW"), b=qso("K1BBB","40m","7.025","CW");
        a.set("STX_STRING","1"); b.set("STX_STRING","001");
        QVERIFY(cabrillo::wpxSerialReuse({a,b}).isEmpty());
        b.set("BAND","20m"); b.set("FREQ","14.030");
        auto issues=cabrillo::wpxSerialReuse({a,b}); QCOMPARE(issues.size(),1);
        QCOMPARE(issues.first().band,QString("20m")); QCOMPARE(issues.first().serial,1); QCOMPARE(issues.first().count,2);
        b.set("BAND",""); issues=cabrillo::wpxSerialReuse({a,b}); QCOMPARE(issues.size(),1); QCOMPARE(issues.first().band,QString("20m"));
        b.set("STX_STRING","2"); QVERIFY(cabrillo::wpxSerialReuse({a,b}).isEmpty());
    }
    void cqwpxSerialRegressionUsesBandAndUtcTime()
    {
        auto a=qso("K1AAA","20m","14.025","CW"), b=qso("K1BBB","40m","7.025","CW"), c=qso("K1CCC","20m","14.030","CW");
        for (auto* row : {&a,&b,&c}) row->set("QSO_DATE","20260329");
        a.set("TIME_ON","003000"); a.set("STX_STRING","5");
        b.set("TIME_ON","003100"); b.set("STX_STRING","1");
        c.set("TIME_ON","003200"); c.set("STX_STRING","6");
        QVERIFY(cabrillo::wpxSerialRegressions({c,b,a}).isEmpty());
        c.set("STX_STRING","4"); auto issues=cabrillo::wpxSerialRegressions({c,b,a}); QCOMPARE(issues.size(),1);
        QCOMPARE(issues.first().band,QString("20m")); QCOMPARE(issues.first().earlierSerial,5); QCOMPARE(issues.first().laterSerial,4); QCOMPARE(issues.first().laterCall,QString("K1CCC"));
        c.set("TIME_ON","003000"); QVERIFY(cabrillo::wpxSerialRegressions({c,b,a}).isEmpty());
        c.set("TIME_ON","bad"); QVERIFY(cabrillo::wpxSerialRegressions({c,b,a}).isEmpty());
    }
    void cqwpxReportsFitCabrilloColumns()
    {
        auto header=info(); header.contest="CQ-WPX-CW";
        auto contact=qso("K1ABC","20m","14.025","CW"); QString error;
        contact.set("RST_SENT","5NN"); QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("RST_SENT","5999"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("RST_SENT","599"); contact.set("RST_RCVD","+-9"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("RST_RCVD","59"); QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
    }
    void contestSignalReportDoesNotBreakOrTruncateQso()
    {
        auto header=info(); auto contact=qso("DL9ZZT","20m","14.025","CW"); QString error;
        contact.set("RST_SENT","-100"); contact.set("RST_RCVD","+12");
        const auto output=cabrillo::write(header,{contact},&error); QVERIFY(!output.isEmpty()); QVERIFY(output.contains("-100")); QVERIFY(output.contains("+12"));
        contact.set("RST_SENT","5\n99"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("RST_SENT","599"); contact.set("RST_RCVD","5 99"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("RST_RCVD","579"); QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
    }
    void longContestExchangesAreNotTruncated()
    {
        auto header=info(); auto contact=qso("DL9ZZT","20m","14.025","CW",{},"12345678","ABCDEFGH"); QString error;
        const auto output=cabrillo::write(header,{contact},&error);
        QVERIFY2(!output.isEmpty(),qPrintable(error)); QVERIFY(output.contains("12345678")); QVERIFY(output.contains("ABCDEFGH"));
        contact.set("STX_STRING","123\nQSO: BAD"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("STX_STRING","123"); contact.set("SRX_STRING","AB\rCD"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("STX_STRING","123"); contact.set("SRX_STRING","AB"); QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
    }
    void longCallsignsArePreservedInCommonCabrillo()
    {
        auto header=info(); header.callsign="LONGCALLSIGN123";
        auto contact=qso("LONGCONTACT456","20m","14.025","CW"); QString error;
        const auto result=cabrillo::write(header,{contact},&error);
        QVERIFY2(!result.isEmpty(),qPrintable(error)); QVERIFY(result.contains("LONGCALLSIGN123")); QVERIFY(result.contains("LONGCONTACT456"));
        contact.set("CALL","BAD CALL"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("CALL","LONGCONTACT456"); header.callsign="BAD CALL"; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
    }
    void incompleteQsoDoesNotDisappearFromOtherContests()
    {
        auto header=info(); auto good=qso("DL9ZZT","20m","14.025","CW");
        auto incomplete=good; incomplete.set("CALL","DL9BAD"); incomplete.set("QSO_DATE",""); QString error;
        QVERIFY(cabrillo::write(header,{good,incomplete},&error).isEmpty()); QVERIFY(error.contains("DL9BAD"));
        incomplete.set("QSO_DATE","20260230"); QVERIFY(cabrillo::write(header,{good,incomplete},&error).isEmpty());
        incomplete.set("QSO_DATE","20261102"); incomplete.set("TIME_ON","2460"); QVERIFY(cabrillo::write(header,{good,incomplete},&error).isEmpty());
        incomplete.set("TIME_ON","071122");
        incomplete.set("QSO_DATE","20261102"); const auto complete=cabrillo::write(header,{good,incomplete},&error);
        QVERIFY(!complete.isEmpty()); QCOMPARE(complete.count("QSO: "),2);
    }
    void cqWwRttyMaritimeExchangeDoesNotUseCallsignDxcc()
    {
        auto header=info(); header.contest="CQ-WW-RTTY"; header.location="DX"; header.rttySentExchange="15 DX";
        auto contact=qso("W1AW/MM","20m","14.080","RTTY",{},"","05 DX"); contact.set("DXCC","291"); QString error;
        const auto output=cabrillo::write(header,{contact},&error);
        QVERIFY2(!output.isEmpty(),qPrintable(error)); QVERIFY(QString::fromUtf8(output).contains(QRegularExpression("W1AW/MM\\s+599\\s+05 DX")));
        contact.set("CALL","W1AW"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("CALL","W1AW/MM"); contact.set("SRX_STRING","05 XYZ"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("SRX_STRING","05"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
    }
    void cqWwRttyRejectsMalformedReportColumns()
    {
        auto header=info(); header.contest="CQ-WW-RTTY"; header.location="DX"; header.rttySentExchange="15 DX";
        auto contact=qso("DL9ZZT","20m","14.080","RTTY",{},"","14 DX"); contact.set("DXCC","230"); QString error;
        QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("RST_SENT","5999"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("RST_SENT","5 9"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("RST_SENT","599"); contact.set("RST_RCVD","5\n9"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("RST_RCVD","579"); QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("RST_SENT",""); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("RST_SENT","599"); contact.set("RST_RCVD",""); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("RST_RCVD","599"); QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
    }
    void cqWwRttyRejectsMalformedCallColumns()
    {
        auto header=info(); header.contest="CQ-WW-RTTY"; header.location="DX"; header.rttySentExchange="15 DX";
        auto contact=qso("DL9ZZT","20m","14.080","RTTY",{},"","14 DX"); contact.set("DXCC","230"); QString error;
        QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("CALL","DL9 ZZT"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("CALL","DL9\nZZT"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("CALL","DL9ZZT/P"); QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
        header.callsign="LONGCALLSIGN123"; const auto longCall=cabrillo::write(header,{contact},&error); QVERIFY(!longCall.isEmpty()); QVERIFY(longCall.contains("LONGCALLSIGN123"));
        contact.set("CALL","LONGCONTACT456"); const auto longContact=cabrillo::write(header,{contact},&error); QVERIFY(!longContact.isEmpty()); QVERIFY(longContact.contains("LONGCONTACT456"));
        header.callsign="IU8 LMC"; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
    }
    void cqWwRttyUsesRequiredCategoryMode()
    {
        auto header=info(); header.contest="CQ-WW-RTTY"; header.categoryMode="DIGITAL"; header.location="MA";
        QString error; const auto contact=qso("W1AW","20m","14.080","RTTY",{},"05 MA","05 CT");
        const auto output=cabrillo::write(header,{contact},&error);
        QVERIFY2(!output.isEmpty(),qPrintable(error)); QVERIFY(output.contains("CATEGORY-MODE: RTTY\n"));
        header.categoryMode="RTTY"; const auto explicitRtty=cabrillo::write(header,{contact},&error);
        QVERIFY2(!explicitRtty.isEmpty(),qPrintable(error)); QVERIFY(explicitRtty.contains("CATEGORY-MODE: RTTY\n"));
        header.categoryMode="FM"; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        header.categoryMode="DIGITAL";
        header.contest="CQ-WW-CW"; const auto other=cabrillo::write(header,{contact},&error);
        QVERIFY2(!other.isEmpty(),qPrintable(error)); QVERIFY(other.contains("CATEGORY-MODE: DIGI\n"));
    }
    void cqWwRttyRequiresExplicitCompleteExchange()
    {
        auto header=info(); header.contest="CQ-WW-RTTY"; header.location="DX";
        auto contact=qso("W1AW","20m","14.080","RTTY",{},"10 DX","05 MA");
        QString error; const auto valid=cabrillo::write(header,{contact},&error);
        QVERIFY2(!valid.isEmpty(),qPrintable(error));
        QVERIFY(QString::fromUtf8(valid).contains(QRegularExpression("IU8LMC\\s+599\\s+10 DX\\s+W1AW\\s+599\\s+05 MA")));
        contact.set("STX_STRING","10   DX"); contact.set("SRX_STRING","05   PEI");
        const auto spaced=cabrillo::write(header,{contact},&error); QVERIFY(QString::fromUtf8(spaced).contains(QRegularExpression("10 DX\\s+W1AW\\s+599\\s+05 PEI")));
        contact.set("SRX_STRING","05"); error.clear(); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty()); QVERIFY(error.contains("exchange",Qt::CaseInsensitive));
        contact.set("SRX_STRING","05 MA"); contact.set("STX_STRING","10"); error.clear(); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("STX_STRING","10 DX"); contact.set("MODE","CW"); error.clear(); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
    }
    void cqWwRttyUsesReviewedSentExchangeAndKnownDxPlaceholder()
    {
        auto header=info(); header.contest="CQ-WW-RTTY"; header.location="DX"; header.rttySentExchange="15 DX";
        auto contact=qso("DL9ZZT","20m","14.080","RTTY",{},"","14"); contact.set("DXCC","230");
        QString error; const auto out=cabrillo::write(header,{contact},&error);
        QVERIFY2(!out.isEmpty(),qPrintable(error)); QVERIFY(QString::fromUtf8(out).contains(QRegularExpression("15 DX\\s+DL9ZZT\\s+599\\s+14 DX")));
        contact.set("DXCC", "291"); error.clear(); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("DXCC", ""); error.clear(); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("DXCC", "230"); contact.set("STX_STRING","99 DX"); error.clear(); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        header.location="CA"; contact.set("STX_STRING","03 CA"); const auto recorded=cabrillo::write(header,{contact},&error);
        QVERIFY(QString::fromUtf8(recorded).contains(QRegularExpression("03 CA\\s+DL9ZZT")));
    }
    void cqWwRttyRejectsDxHeaderWithUsSentLocation()
    {
        auto header=info(); header.contest="CQ-WW-RTTY"; header.location="DX"; header.rttySentExchange="15 MA";
        auto contact=qso("DL9ZZT","20m","14.080","RTTY",{},"","14 DX"); contact.set("DXCC","230"); QString error;
        QVERIFY(cabrillo::write(header,{contact},&error).isEmpty()); QVERIFY(error.contains("DL9ZZT"));
        header.rttySentExchange="15 DX"; QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
        header.location="AK"; header.rttySentExchange="01 DX"; QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
        header.location="HI"; header.rttySentExchange="31 DX"; QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
        header.location="MA"; header.rttySentExchange="05 MA"; QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
    }
    void cqWwRttyRejectsReceivedLocationConflictingWithDxcc()
    {
        auto header=info(); header.contest="CQ-WW-RTTY"; header.location="DX"; header.rttySentExchange="15 DX";
        auto contact=qso("K1AAA","20m","14.080","RTTY",{},"","05 ON"); contact.set("DXCC","291"); QString error;
        QVERIFY(cabrillo::write(header,{contact},&error).isEmpty()); QVERIFY(error.contains("K1AAA"));
        contact.set("SRX_STRING","05 MA"); QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("DXCC","1"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("SRX_STRING","04 ON"); QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("DXCC","230"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("SRX_STRING","14 DX"); QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
    }
    void cqWwRttyMultiOperatorRequiresTransmitterPerQso()
    {
        auto header=info(); header.contest="CQ-WW-RTTY"; header.location="DX"; header.rttySentExchange="15 DX";
        header.categoryOperator="MULTI-OP"; header.categoryTransmitter="TWO";
        auto contact=qso("W1AW","20m","14.080","RTTY",{},"","05 MA"); contact.set("DXCC","291"); QString error;
        QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("APP_DECOLOG_CONTEST_TX_ID","2"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("APP_DECOLOG_CONTEST_TX_ID","1"); const auto out=cabrillo::write(header,{contact},&error);
        QVERIFY2(!out.isEmpty(),qPrintable(error)); QVERIFY(out.contains("CATEGORY-OPERATOR: MULTI-OP\n"));
        QVERIFY(out.contains("CATEGORY-TRANSMITTER: TWO\n")); QVERIFY(QString::fromUtf8(out).contains(QRegularExpression("05 MA\\s+1\\n")));
        header.categoryOperator="SINGLE-OP"; const auto single=cabrillo::write(header,{contact},&error);
        QVERIFY2(!single.isEmpty(),qPrintable(error)); QVERIFY(!QString::fromUtf8(single).contains(QRegularExpression("05 MA\\s+1\\n")));
    }
    void singleBandEntryRetainsOtherBands()
    {
        auto header=info(); header.contest="CQ-WW-CW"; header.categoryBand="20M"; QString error;
        const auto twenty=qso("DL9ZZT","20m","14.025","CW");
        const auto forty=qso("K1ABC","40m","7.025","CW");
        const auto one=cabrillo::write(header,{twenty},&error); QVERIFY2(!one.isEmpty(),qPrintable(error));
        const auto both=cabrillo::write(header,{twenty,forty},&error); QVERIFY2(!both.isEmpty(),qPrintable(error));
        QVERIFY(both.contains("CATEGORY-BAND: 20M\n")); QVERIFY(both.contains("DL9ZZT")); QVERIFY(both.contains("K1ABC"));
    }
    void cqWwRttyRejectsIncompleteQsoInsteadOfDroppingIt()
    {
        auto header=info(); header.contest="CQ-WW-RTTY"; header.location="DX"; header.rttySentExchange="15 DX";
        auto good=qso("DL9ZZT","20m","14.080","RTTY",{},"","14 DX"); good.set("DXCC","230");
        auto bad=good; bad.set("CALL","DL9BAD"); bad.set("QSO_DATE",""); QString error;
        QVERIFY(cabrillo::write(header,{good,bad},&error).isEmpty()); QVERIFY(error.contains("DL9BAD"));
        bad.set("QSO_DATE","20260230"); QVERIFY(cabrillo::write(header,{good,bad},&error).isEmpty());
        bad.set("QSO_DATE","20261102"); bad.set("TIME_ON","2460"); QVERIFY(cabrillo::write(header,{good,bad},&error).isEmpty());
        bad.set("TIME_ON","0711"); const auto valid=cabrillo::write(header,{good,bad},&error); QVERIFY(!valid.isEmpty()); QCOMPARE(valid.count("QSO: "),2);
    }
    void cqWwRttyRequiresMatchingContestFrequency()
    {
        auto header=info(); header.contest="CQ-WW-RTTY"; header.location="DX"; header.rttySentExchange="15 DX";
        auto contact=qso("DL9ZZT","20m","14.080","RTTY",{},"","14 DX"); contact.set("DXCC","230"); QString error;
        QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("FREQ",""); const auto bandOnly=cabrillo::write(header,{contact},&error);
        QVERIFY2(!bandOnly.isEmpty(),qPrintable(error)); QVERIFY(QString::fromUtf8(bandOnly).contains("QSO: 14000 RY"));
        for (const auto& pair : {qMakePair(QStringLiteral("80m"),QStringLiteral("3500")),qMakePair(QStringLiteral("40m"),QStringLiteral("7000")),
                                 qMakePair(QStringLiteral("15m"),QStringLiteral("21000")),qMakePair(QStringLiteral("10m"),QStringLiteral("28000"))}) {
            contact.set("BAND",pair.first); const auto bandFile=cabrillo::write(header,{contact},&error);
            QVERIFY2(!bandFile.isEmpty(),qPrintable(error)); QVERIFY(QString::fromUtf8(bandFile).contains(QRegularExpression("QSO:\\s+"+pair.second+" RY")));
        }
        contact.set("BAND",""); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("BAND","20m");
        contact.set("FREQ","7.080"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("BAND","40m"); QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
        contact.set("FREQ","1.840"); contact.set("BAND","160m"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
    }
    void claimedScoreCanBeOmittedWithoutDroppingQsos()
    {
        auto header=info(); QString error;
        const QList<AdifRecord> contacts{qso("DL9ZZT","20m","14.074","CW")};
        header.claimedScore=120; const auto withScore=cabrillo::write(header,contacts,&error);
        QVERIFY2(!withScore.isEmpty(),qPrintable(error)); QVERIFY(withScore.contains("CLAIMED-SCORE: 120\n"));
        header.claimedScore=0; const auto withoutScore=cabrillo::write(header,contacts,&error);
        QVERIFY2(!withoutScore.isEmpty(),qPrintable(error)); QVERIFY(!withoutScore.contains("CLAIMED-SCORE:"));
        QCOMPARE(withoutScore.count("QSO: "),1); QVERIFY(withoutScore.contains("DL9ZZT"));
    }

    void modes()
    {
        QCOMPARE(cabrillo::modeCode(QStringLiteral("USB"),QString()),QStringLiteral("PH"));
        QCOMPARE(cabrillo::modeCode(QStringLiteral("LSB"),QString()),QStringLiteral("PH"));
        QCOMPARE(cabrillo::modeCode(QStringLiteral("PHONE"),QString()),QStringLiteral("PH"));
        QCOMPARE(cabrillo::modeCode(QStringLiteral("PH"),QString()),QStringLiteral("PH"));
        QCOMPARE(cabrillo::modeCode(QStringLiteral("CW-R"),QString()),QStringLiteral("CW"));
        QCOMPARE(cabrillo::modeCode(QStringLiteral("RTTY-R"),QString()),QStringLiteral("RY"));
        auto missing=qso("DL9ZZT","20m","14.025",""); QString error;
        QVERIFY(cabrillo::write(info(),{missing},&error).isEmpty()); QVERIFY(error.contains("DL9ZZT"));
        missing.set("MODE","CW"); QVERIFY(!cabrillo::write(info(),{missing},&error).isEmpty());
        QCOMPARE(cabrillo::modeCode(QStringLiteral("CW"), QString()), QStringLiteral("CW"));
        QCOMPARE(cabrillo::modeCode(QStringLiteral("SSB"), QString()), QStringLiteral("PH"));
        QCOMPARE(cabrillo::modeCode(QStringLiteral("FM"), QString()), QStringLiteral("FM"));
        QCOMPARE(cabrillo::modeCode(QStringLiteral("RTTY"), QString()), QStringLiteral("RY"));
        // FT2 e gli altri digitali finiscono tutti in DG.
        QCOMPARE(cabrillo::modeCode(QStringLiteral("MFSK"), QStringLiteral("FT2")), QStringLiteral("DG"));
        QCOMPARE(cabrillo::modeCode(QStringLiteral("MFSK"), QStringLiteral("FT8")), QStringLiteral("DG"));
    }

    void headerCannotInjectAdditionalRecords()
    {
        auto header=info(); auto contact=qso("DL9ZZT","20m","14.025","CW"); QString error;
        header.name="Operator\nEND-OF-LOG:"; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty()); QVERIFY(!error.isEmpty());
        header.name="Operator"; header.address={"First line","Second line"}; QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
        header.address={"First line\nQSO: invalid"}; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        header.address.clear(); header.soapbox={"One\rTwo"}; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        header.soapbox.clear(); header.name=QStringLiteral("Operator")+QChar(0)+QStringLiteral("Name"); QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
        header.name=QStringLiteral("José Operator"); QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
    }
    void frequencies()
    {
        for (const auto& pair : {qMakePair(QStringLiteral("1.25cm"),QStringLiteral("24G")),qMakePair(QStringLiteral("6mm"),QStringLiteral("47G")),
                                 qMakePair(QStringLiteral("4mm"),QStringLiteral("75G")),qMakePair(QStringLiteral("2.5mm"),QStringLiteral("122G")),
                                 qMakePair(QStringLiteral("2mm"),QStringLiteral("134G")),qMakePair(QStringLiteral("1mm"),QStringLiteral("241G"))})
            QCOMPARE(cabrillo::frequencyField(QString(),pair.first),pair.second);
        auto microwave=qso("DL9ZZT","","24048.1","CW"); QString microwaveError;
        const auto microwaveFile=cabrillo::write(info(),{microwave},&microwaveError);
        QVERIFY2(!microwaveFile.isEmpty(),qPrintable(microwaveError)); QVERIFY(microwaveFile.contains("QSO:   24G CW"));
        for (const auto& pair : {qMakePair(QStringLiteral("160m"),QStringLiteral("1800")), qMakePair(QStringLiteral("80m"),QStringLiteral("3500")),
                                 qMakePair(QStringLiteral("40m"),QStringLiteral("7000")), qMakePair(QStringLiteral("20m"),QStringLiteral("14000")),
                                 qMakePair(QStringLiteral("15m"),QStringLiteral("21000")), qMakePair(QStringLiteral("10m"),QStringLiteral("28000"))})
            QCOMPARE(cabrillo::frequencyField(QString(),pair.first),pair.second);
        QCOMPARE(cabrillo::frequencyField(QStringLiteral("bad"),QStringLiteral("20m")),QStringLiteral("0"));
        auto bandOnly=qso("DL9ZZT","20m","","CW"); QString error;
        const auto bandFile=cabrillo::write(info(),{bandOnly},&error);
        QVERIFY2(!bandFile.isEmpty(),qPrintable(error)); QVERIFY(bandFile.contains("QSO: 14000 CW"));
        auto invalid=bandOnly; invalid.set("BAND",""); QVERIFY(cabrillo::write(info(),{invalid},&error).isEmpty());
        invalid.set("BAND","20m"); invalid.set("FREQ","bad"); QVERIFY(cabrillo::write(info(),{invalid},&error).isEmpty());
        invalid.set("BAND","6m"); QVERIFY(cabrillo::write(info(),{invalid},&error).isEmpty());
        invalid.set("FREQ","50.313"); QVERIFY(!cabrillo::write(info(),{invalid},&error).isEmpty());
        invalid.set("BAND","20m"); invalid.set("FREQ","7.080"); QVERIFY(cabrillo::write(info(),{invalid},&error).isEmpty());
        invalid.set("BAND","40m"); QVERIFY(!cabrillo::write(info(),{invalid},&error).isEmpty());
        invalid.set("BAND","6m"); invalid.set("FREQ","144.174"); QVERIFY(cabrillo::write(info(),{invalid},&error).isEmpty());
        invalid.set("BAND","2m"); QVERIFY(!cabrillo::write(info(),{invalid},&error).isEmpty());
        invalid.set("BAND",""); const auto derived=cabrillo::write(info(),{invalid},&error);
        QVERIFY2(!derived.isEmpty(),qPrintable(error)); QVERIFY(derived.contains("QSO:   144 CW"));
        invalid.set("FREQ","1296.1"); const auto uhf=cabrillo::write(info(),{invalid},&error);
        QVERIFY2(!uhf.isEmpty(),qPrintable(error)); QVERIFY(uhf.contains("QSO:  1.2G CW"));
        invalid.set("FREQ","14.074"); QVERIFY(cabrillo::write(info(),{invalid},&error).contains("QSO: 14074 CW"));
        QCOMPARE(cabrillo::frequencyField(QStringLiteral("14.074"), QStringLiteral("20m")),
                 QStringLiteral("14074"));
        QCOMPARE(cabrillo::frequencyField(QStringLiteral("3.573"), QStringLiteral("80m")),
                 QStringLiteral("3573"));
        // Dai 6 metri in su non va la frequenza, va il numero della banda.
        QCOMPARE(cabrillo::frequencyField(QStringLiteral("50.313"), QStringLiteral("6m")),
                 QStringLiteral("50"));
        QCOMPARE(cabrillo::frequencyField(QStringLiteral("144.174"), QStringLiteral("2m")),
                 QStringLiteral("144"));
        QCOMPARE(cabrillo::frequencyField(QString(), QString()), QStringLiteral("0"));
    }

    void qsoLineHasTheRightColumns()
    {
        const QString line = cabrillo::qsoLine(info(), qso(QStringLiteral("DL9ZZT"), QStringLiteral("20m"),
                                                           QStringLiteral("14.074"), QStringLiteral("CW")));
        QVERIFY(line.startsWith(QStringLiteral("QSO: ")));
        // QSO: <5 freq> <2 modo> <10 data> <4 ora> <13 call> <3 rst> <6 scambio> ...
        QCOMPARE(line.mid(5, 5), QStringLiteral("14074"));
        QCOMPARE(line.mid(11, 2), QStringLiteral("CW"));
        QCOMPARE(line.mid(14, 10), QStringLiteral("2026-11-02"));
        QCOMPARE(line.mid(25, 4), QStringLiteral("0711"));
        QCOMPARE(line.mid(30, 13), QStringLiteral("IU8LMC       "));
        QCOMPARE(line.mid(44, 3), QStringLiteral("599"));
        QCOMPARE(line.mid(48, 6), QStringLiteral("001   "));
        QCOMPARE(line.mid(55, 13), QStringLiteral("DL9ZZT       "));
        QCOMPARE(line.mid(69, 3), QStringLiteral("599"));
        QCOMPARE(line.mid(73, 6), QStringLiteral("034   "));
    }

    void qsoWithoutDateIsSkipped()
    {
        AdifRecord broken;
        broken.set(QStringLiteral("CALL"), QStringLiteral("DL9ZZT"));
        QVERIFY(cabrillo::qsoLine(info(), broken).isEmpty());
    }

    void wholeFile()
    {
        QString error;
        const QByteArray out = cabrillo::write(info(),
                                               {qso(QStringLiteral("DL9ZZT"), QStringLiteral("20m"),
                                                    QStringLiteral("14.074"), QStringLiteral("CW")),
                                                qso(QStringLiteral("EA5XYZ"), QStringLiteral("40m"),
                                                    QStringLiteral("7.030"), QStringLiteral("CW"))},
                                               &error);
        QVERIFY2(!out.isEmpty(), qPrintable(error));
        const QString text = QString::fromUtf8(out);
        QVERIFY(text.startsWith(QStringLiteral("START-OF-LOG: 3.0\n")));
        QVERIFY(text.contains(QStringLiteral("CONTEST: CQ-WW-CW\n")));
        QVERIFY(text.contains(QStringLiteral("CALLSIGN: IU8LMC\n")));
        QVERIFY(text.contains(QStringLiteral("CATEGORY-OPERATOR: SINGLE-OP\n")));
        QVERIFY(text.contains(QStringLiteral("CREATED-BY: DecoDXLog")));
        QVERIFY(text.endsWith(QStringLiteral("END-OF-LOG:\n")));
        QCOMPARE(text.count(QStringLiteral("QSO: ")), 2);
    }

    void refusesWithoutContestOrCall()
    {
        cabrillo::Info i = info();
        i.contest.clear();
        QString error;
        QVERIFY(cabrillo::write(i, {}, &error).isEmpty());
        QVERIFY(!error.isEmpty());

        i = info();
        i.callsign.clear();
        error.clear();
        QVERIFY(cabrillo::write(i, {}, &error).isEmpty());
        QVERIFY(!error.isEmpty());
    }

    void vhfCategoryBandsUseCabrilloNames()
    {
        auto header=info(); QString error;
        header.categoryBand="70CM"; const auto contact=qso("DL9ZZT","70cm","432.1","CW");
        const auto output=cabrillo::write(header,{contact},&error);
        QVERIFY2(!output.isEmpty(),qPrintable(error)); QVERIFY(output.contains("CATEGORY-BAND: 432\n"));
        header.categoryBand="4M"; const auto fourMetres=qso("DL9ZZT","4m","70.2","CW");
        QVERIFY(cabrillo::write(header,{fourMetres},&error).contains("CATEGORY-BAND: 4M\n"));
        QVERIFY(!cabrillo::write(header,{contact},&error).isEmpty());
        header.categoryBand="not-a-band"; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
    }
    void standardModeCategoriesArePreserved()
    {
        auto header=info(); QString error; const auto contact=qso("DL9ZZT","2m","144.3","FM");
        header.categoryMode="FM"; const auto fm=cabrillo::write(header,{contact},&error);
        QVERIFY2(!fm.isEmpty(),qPrintable(error)); QVERIFY(fm.contains("CATEGORY-MODE: FM\n"));
        header.categoryMode="RTTY"; const auto rtty=cabrillo::write(header,{contact},&error);
        QVERIFY2(!rtty.isEmpty(),qPrintable(error)); QVERIFY(rtty.contains("CATEGORY-MODE: RTTY\n"));
        header.categoryMode="DIGI"; const auto digi=cabrillo::write(header,{contact},&error);
        QVERIFY2(!digi.isEmpty(),qPrintable(error)); QVERIFY(digi.contains("CATEGORY-MODE: DIGI\n"));
        header.categoryMode="INVALID"; QVERIFY(cabrillo::write(header,{contact},&error).isEmpty());
    }
    void refusesUnsupportedCategoryValues()
    {
        cabrillo::Info i = info();
        i.categoryOperator = QStringLiteral("MAGIC-OP");
        QString error;
        QVERIFY(cabrillo::write(i, {qso(QStringLiteral("DL9ZZT"), QStringLiteral("20m"),
                                       QStringLiteral("14.074"), QStringLiteral("CW"))}, &error).isEmpty());
        QVERIFY(error.contains(QStringLiteral("category"), Qt::CaseInsensitive));

        i = info();
        i.categoryOperator = QStringLiteral("SINGLE-OP");
        i.categoryBand = QStringLiteral("ALL");
        error.clear();
        QVERIFY(!cabrillo::write(i, {qso(QStringLiteral("DL9ZZT"), QStringLiteral("20m"),
                                        QStringLiteral("14.074"), QStringLiteral("CW"))}, &error).isEmpty());
        QVERIFY(error.isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestCabrillo)
#include "tst_cabrillo.moc"
