// Entita' DXCC dal nominativo, con il cty.csv incluso nelle risorse.
#include "core/Countries.h"

#include <QFile>
#include <QTest>
#include <algorithm>

using namespace decolog::core;

class TestCountries : public QObject {
    Q_OBJECT

    Countries m_countries;

private slots:
    void initTestCase()
    {
        QFile f(":/decolog/cty.csv");
        QVERIFY(f.open(QIODevice::ReadOnly));
        QVERIFY(m_countries.load(f.readAll()));
        QVERIFY(m_countries.entityCount() > 330);
        const auto list = m_countries.entities();
        QCOMPARE(list.size(), m_countries.entityCount());
        QVERIFY(std::is_sorted(list.cbegin(), list.cend(), [](const DxccEntity& a, const DxccEntity& b) { return a.dxcc < b.dxcc; }));
        QVERIFY(m_countries.version().startsWith("VER"));
    }

    void lookup_data()
    {
        QTest::addColumn<QString>("call");
        QTest::addColumn<int>("dxcc");
        QTest::addColumn<QString>("name");
        QTest::addColumn<int>("cq");

        QTest::newRow("italy") << "IU8LMC" << 248 << "Italy" << 15;
        QTest::newRow("sicily is still italy") << "IT9ABC" << 248 << "Italy" << 15;
        QTest::newRow("portable") << "IU8LMC/P" << 248 << "Italy" << 15;
        QTest::newRow("canary prefix first") << "EA8/OH2XX" << 29 << "Canary Islands" << 33;
        QTest::newRow("canary prefix last") << "OH2XX/EA8" << 29 << "Canary Islands" << 33;
        QTest::newRow("usa area digit") << "W1AW/4" << 291 << "United States" << 5;
        QTest::newRow("hawaii") << "KH6ABC" << 110 << "Hawaii" << 31;
        QTest::newRow("croatia") << "9A3XY" << 497 << "Croatia" << 15;
        QTest::newRow("japan") << "JA1ZZZ" << 339 << "Japan" << 25;
        QTest::newRow("asiatic russia zone override") << "UA9ABC" << 15 << "Asiatic Russia" << 17;
        QTest::newRow("germany lowercase") << "dl2abc" << 230 << "Fed. Rep. of Germany" << 14;
    }

    void lookup()
    {
        QFETCH(QString, call);
        QFETCH(int, dxcc);
        QFETCH(QString, name);
        QFETCH(int, cq);
        const auto e = m_countries.lookup(call);
        QVERIFY2(e, qPrintable(call));
        QCOMPARE(e->dxcc, dxcc);
        QCOMPARE(e->name, name);
        QCOMPARE(e->cqZone, cq);
    }

    void noEntity()
    {
        QVERIFY(!m_countries.lookup("DL2ABC/MM"));
        QVERIFY(!m_countries.lookup(""));
        QVERIFY(!m_countries.lookup("/P"));
    }

    void mobileSuffixDoesNotInheritExactException()
    {
        Countries copy=m_countries;
        QCOMPARE(copy.addExceptions("=DL2ABC/MM 230\n=DL2ABC/AM 230\n"),2);
        QVERIFY(!copy.lookup("DL2ABC/MM")); QVERIFY(!copy.lookup("DL2ABC/AM"));
        QVERIFY(copy.lookup("DL2ABC/P"));
    }

    void vp0sgExactExceptionKeepsOtherVp0s()
    {
        const auto expedition=m_countries.lookup("VP0SG"); const auto other=m_countries.lookup("VP0SZZ");
        QVERIFY(expedition); QVERIFY(other); QCOMPARE(expedition->dxcc,235); QCOMPARE(other->dxcc,240);
        Countries fallback=m_countries; QCOMPARE(fallback.addExceptions("=VP0SG 240\n"),1);
        QCOMPARE(fallback.lookup("VP0SG")->dxcc,240); QCOMPARE(fallback.lookup("VP0SZZ")->dxcc,240);
        QCOMPARE(m_countries.dxccForCountryName("South Georgia Islands"),235);
        QCOMPARE(m_countries.dxccForCountryName("South Sandwich Islands"),240);
        QCOMPARE(m_countries.dxccForCountryName("Unknown place"),0);
        QCOMPARE(m_countries.callbookDxccMismatch("VP0SG",240,"South Sandwich Islands"),240);
        QCOMPARE(m_countries.callbookDxccMismatch("VP0SG",0,"South Sandwich Islands"),240);
        QCOMPARE(m_countries.callbookDxccMismatch("VP0SG",235,"South Georgia Islands"),0);
        QCOMPARE(m_countries.callbookDxccMismatch("VP0SG",0,"Unknown place"),0);
    }

    void zoneSources()
    {
        const auto exact = m_countries.lookup("VE2IDX");
        QVERIFY(exact); QCOMPARE(exact->dxcc, 1); QCOMPARE(exact->cqZone, 2);
        QCOMPARE(exact->cqZoneSource, QStringLiteral("exact"));
        const auto prefix = m_countries.lookup("VE2ZZZZ");
        QVERIFY(prefix); QCOMPARE(prefix->dxcc, 1); QCOMPARE(prefix->cqZone, 5);
        QCOMPARE(prefix->cqZoneSource, QStringLiteral("entity"));
        QCOMPARE(prefix->ituZone, 4); QCOMPARE(prefix->ituZoneSource, QStringLiteral("prefix"));
        const auto china = m_countries.lookup("BA0ABC");
        QVERIFY(china); QCOMPARE(china->cqZone, 23); QCOMPARE(china->ituZone, 42);
        QCOMPARE(china->cqZoneSource, QStringLiteral("prefix"));
        QCOMPARE(china->ituZoneSource, QStringLiteral("prefix"));
    }

    void datComparisonAndInvalidInput()
    {
        Countries csv;
        QVERIFY(csv.load("K,United States,291,NA,5,8,37,-91,-5,AA K =VER20260225;\n"));
        Countries dat;
        QString error;
        const QByteArray source = "United States: 05: 08: NA: 37: 91: 5: K:\n AA,K,=AA0BY(3)[6],=VER20260225;\n";
        QVERIFY2(dat.loadDat(source, csv, &error), qPrintable(error));
        QCOMPARE(dat.version(), QStringLiteral("VER20260225"));
        QCOMPARE(csv.lookup("AA0BY")->cqZone, 5);
        QCOMPARE(dat.lookup("AA0BY")->dxcc, 291);
        QCOMPARE(dat.lookup("AA0BY")->cqZone, 3);
        QCOMPARE(dat.lookup("AA0BY")->ituZone, 6);
        QCOMPARE(dat.lookup("AA0BY")->cqZoneSource, QStringLiteral("exact"));
        QVERIFY(!dat.loadDat("Bad: 5: 8: NA: 37: 91: 5: XYZ: XYZ,=VER20260225;", csv, &error));
        QVERIFY(error.contains(QStringLiteral("mapping")));
        QCOMPARE(dat.lookup("AA0BY")->cqZone, 3); // invalid input must not replace the current data
        QVERIFY(!dat.loadDat("United States: 05: 08: NA: 37: 91: 5: K: AA", csv, &error));
    }

    void realDatCsvComparisonWhenSupplied()
    {
        const QString csvPath = qEnvironmentVariable("DECOLOG_TEST_CTY_CSV");
        const QString datPath = qEnvironmentVariable("DECOLOG_TEST_CTY_DAT");
        if (csvPath.isEmpty() || datPath.isEmpty()) return;
        QFile csvFile(csvPath), datFile(datPath);
        QVERIFY(csvFile.open(QIODevice::ReadOnly)); QVERIFY(datFile.open(QIODevice::ReadOnly));
        Countries csv, dat; QString error;
        QVERIFY(csv.load(csvFile.readAll()));
        QVERIFY2(dat.loadDat(datFile.readAll(), csv, &error), qPrintable(error));
        QCOMPARE(csv.version(), dat.version());
        QCOMPARE(csv.lookup("AA0BY")->cqZone, 5);
        QCOMPARE(dat.lookup("AA0BY")->cqZone, 3);
        QCOMPARE(dat.lookup("AA0BY")->ituZone, 6);
        QCOMPARE(csv.lookup("VE2CSI")->cqZone, dat.lookup("VE2CSI")->cqZone);
        QCOMPARE(csv.lookup("AH0AB")->dxcc, 291);
        QVERIFY(dat.lookup("AH0AB")->dxcc != csv.lookup("AH0AB")->dxcc);
    }

    void longitudeIsEastPositive()
    {
        const auto jp = m_countries.lookup("JA1ZZZ");
        QVERIFY(jp->lon > 100);
        const auto us = m_countries.lookup("W1AW");
        QVERIFY(us->lon < -60);
    }

    // Le eccezioni dell'utente vincono sul cty.csv, sia per nominativo esatto
    // sia per prefisso; le righe sbagliate si saltano senza rompere le altre.
    void exceptionsWin()
    {
        Countries copy = m_countries;
        QCOMPARE(copy.lookup("E51MWA")->name, QString("South Cook Islands"));
        const int applied = copy.addExceptions(
            "# commento\n"
            "=E51MWA 191\n"
            "XX9ZZ 999999\n"       // DXCC sconosciuto: saltata
            "bogus\n"              // una sola colonna: saltata
            "=E51WL 230 extra\n"   // troppe colonne: saltata
            "ZZ1 248  # prefisso\n");
        QCOMPARE(applied, 2);
        const auto north = copy.lookup("E51MWA");
        QVERIFY(north);
        QCOMPARE(north->dxcc, 191);
        QCOMPARE(north->name, QString("North Cook Islands"));
        QCOMPARE(copy.lookup("ZZ1ABC")->dxcc, 248);
        QCOMPARE(copy.lookup("E51XYZ")->dxcc, 234); // il resto del prefisso resta com'era
        QCOMPARE(m_countries.lookup("E51MWA")->dxcc, 234); // l'originale non cambia
    }
};

QTEST_GUILESS_MAIN(TestCountries)
#include "tst_countries.moc"
