#include "core/LotwReportText.h"
#include <QTest>

using decolog::core::lotwreporttext::format;

class TestLotwReportText : public QObject {
    Q_OBJECT
private slots:
    void noDownloadHasNoReport() { QVERIFY(format({}).isEmpty()); }
    void changesAndConfirmationsAreDistinguishedAB() {
        const QVariantMap run{{"service","lotw"},{"when","2026-12-04T11:33:00Z"},{"confirmed",1},{"already",1}};
        const QVariantMap base{{"service","lotw"},{"qsoId",1},{"call","NI0G"},{"on","2026-12-01T03:33:00Z"},{"mode","FT8"},{"band","80m"}};
        auto detail=base; detail.insert("kind","details_updated"); detail.insert("reason","STATE:  → MO; CQZ: 5 → 4");
        auto confirmed=base; confirmed.insert("kind","new");
        auto own=base; own.insert("qsoId",2); own.insert("call","YT3M"); own.insert("kind","own_location_updated"); own.insert("reason","MY_GRIDSQUARE: JN85 → JN85OO");
        const QVariantMap foreign{{"service","eqsl"},{"kind","new"},{"qsoId",3},{"call","NOTLOTW"}};
        const auto text=format({{"runs",QVariantList{run}}, {"rows",QVariantList{detail,confirmed,own,foreign}}});
        QVERIFY(text.contains("QSO confirmed : NI0G"));
        QVERIFY(text.contains("STATE:  → MO; CQZ: 5 → 4"));
        QVERIFY(text.contains("QSO updated : YT3M"));
        QVERIFY(!text.contains("QSO confirmed : YT3M"));
        QVERIFY(text.contains("MY_GRIDSQUARE: JN85 → JN85OO"));
        QVERIFY(!text.contains("NOTLOTW"));
        QCOMPARE(text.count("NI0G"),1);
    }
    void errorsAndUnmatchedRemainVisible() {
        const QVariantMap run{{"service","lotw"},{"error","download failed"}};
        const QVariantMap row{{"service","lotw"},{"kind","notfound"},{"call","ZZ0TEST"},{"reason","no match"}};
        const auto text=format({{"runs",QVariantList{run}},{"rows",QVariantList{row}}});
        QVERIFY(text.contains("Download error: download failed"));
        QVERIFY(text.contains("notfound: ZZ0TEST"));
    }
};
QTEST_MAIN(TestLotwReportText)
#include "tst_lotwreporttext.moc"
