#include "core/UsCallZones.h"
#include "core/Maidenhead.h"

#include <QtTest>

using namespace decolog::core;

class UsCallZonesTest : public QObject {
    Q_OBJECT
private slots:
    void resolve_data()
    {
        QTest::addColumn<int>("dxcc");
        QTest::addColumn<QString>("state");
        QTest::addColumn<QString>("grid");
        QTest::addColumn<int>("cq");
        QTest::addColumn<int>("itu");
        QTest::newRow("Cambridge Minnesota") << 291 << QString("MN") << QString("EN35IM") << 4 << 7;
        QTest::newRow("Minnesota with no grid") << 291 << QString(" Minnesota ") << QString() << 4 << 0;
        QTest::newRow("Minnesota grid covers both zones") << 291 << QString("MN") << QString("EN") << 4 << 0;
        QTest::newRow("Minnesota mismatched Maltese grid") << 291 << QString("MN") << QString("JM75FV") << 4 << 0;
        QTest::newRow("Minnesota malformed locator") << 291 << QString("MN") << QString("EN35INVALID") << 4 << 0;
        QTest::newRow("Minnesota east of 90 W") << 291 << QString("us-mn") << maidenhead::fromLatLon(48.0, -89.6) << 4 << 8;
        QTest::newRow("California without grid") << 291 << QString("CA") << QString() << 3 << 6;
        QTest::newRow("New York") << 291 << QString("New York") << QString() << 5 << 8;
        QTest::newRow("North Carolina WAZ") << 291 << QString("NC") << QString() << 5 << 8;
        QTest::newRow("Kentucky WAZ") << 291 << QString("KY") << QString() << 4 << 8;
        QTest::newRow("Arizona west") << 291 << QString("AZ") << maidenhead::fromLatLon(34, -110.01) << 3 << 6;
        QTest::newRow("Arizona east") << 291 << QString("AZ") << maidenhead::fromLatLon(34, -109.99) << 3 << 7;
        QTest::newRow("District of Columbia") << 291 << QString("District of Columbia") << QString() << 5 << 8;
        QTest::newRow("Hawaii different DXCC") << 110 << QString("HI") << QString("BL10TU") << 0 << 0;
        QTest::newRow("Incorrect DXCC") << 248 << QString("MN") << QString("EN35IM") << 0 << 0;
        QTest::newRow("Unknown state") << 291 << QString() << QString("EN35IM") << 0 << 0;
    }

    void resolve()
    {
        QFETCH(int, dxcc); QFETCH(QString, state); QFETCH(QString, grid);
        QFETCH(int, cq); QFETCH(int, itu);
        const auto zones = usCallZones(dxcc, state, grid);
        QCOMPARE(zones.cq, cq);
        QCOMPARE(zones.itu, itu);
    }
};

QTEST_GUILESS_MAIN(UsCallZonesTest)
#include "tst_uscallzones.moc"
