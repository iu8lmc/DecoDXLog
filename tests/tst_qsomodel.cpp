// Tabella del log: i filtri (entita', QSL, profilo, etichetta, date) e il loro
// salvataggio come mappa.
#include "app/QsoTableModel.h"
#include "core/LogDatabase.h"

#include <QElapsedTimer>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QSignalSpy>
#include <QTest>
#include <QTimeZone>

using namespace decolog::core;
using decolog::app::QsoTableModel;

namespace {

void fill(LogDatabase& db)
{
    const qint64 profile = db.saveStationProfile(StationProfile{.name = "Casa", .stationCallsign = "IU8LMC"});
    db.insertQso({{"CALL", "K1ABC"}, {"QSO_DATE", "20260910"}, {"TIME_ON", "1203"}, {"BAND", "20m"}, {"MODE", "FT2"},
                  {"DXCC", "291"}, {"LOTW_QSL_RCVD", "Y"}, {"APP_DECOLOG_TAGS", "pota,Field Day"}}, "import", {}, false, profile);
    db.insertQso({{"CALL", "JA1XX"}, {"QSO_DATE", "20260911"}, {"TIME_ON", "0715"}, {"BAND", "40m"}, {"MODE", "FT8"},
                  {"DXCC", "339"}, {"APP_DECOLOG_TAGS", "potato"}}, "import");
    db.insertQso({{"CALL", "EA8ABC"}, {"QSO_DATE", "20260912"}, {"TIME_ON", "2359"}, {"BAND", "15m"}, {"MODE", "FT2"},
                  {"DXCC", "29"}, {"QSL_RCVD", "Y"}}, "import", {}, false, profile);
    db.insertQso({{"CALL", "W6XYZ"}, {"QSO_DATE", "20260913"}, {"TIME_ON", "0000"}, {"BAND", "20m"}, {"MODE", "CW"},
                  {"DXCC", "291"}}, "import");
}

QStringList calls(const QsoTableModel& m)
{
    QStringList out;
    for (int r = 0; r < m.count(); ++r)
        out << m.callAt(r);
    return out;
}

} // namespace

class TestQsoModel : public QObject {
    Q_OBJECT

private slots:
    void discardFieldValuesWhenLogReopened()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("log.sqlite");
        LogDatabase db;
        QVERIFY(db.open(path));
        QVERIFY(db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},
                              {"BAND","20m"},{"MODE","CW"},{"APP_MY_ANTENNA","Dipole"}}, "test").id > 0);
        QsoTableModel model(&db);
        QSignalSpy ready(&model, &QsoTableModel::fieldValuesReady);
        QSignalSpy unavailable(&model, &QsoTableModel::fieldValuesUnavailable);
        model.requestFieldValues("custom:APP_MY_ANTENNA");
        db.close();
        QVERIFY(db.open(path));
        QTRY_COMPARE_WITH_TIMEOUT(unavailable.size(), 1, 5000);
        QCOMPARE(ready.size(), 0);
        model.requestFieldValues("custom:APP_MY_ANTENNA");
        QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 5000);
        QCOMPARE(ready.first().at(1).toList().first().toMap().value("value").toString(), QString("Dipole"));
        ready.clear();
        model.requestFieldValues("custom:APP_MY_ANTENNA");
        model.requestFieldValues("cqz");
        QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 5000);
        QCOMPARE(ready.first().at(0).toString(), QString("cqz"));
    }

    void fieldValueQueryErrorsAreNotEmptyResults()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        LogDatabase db;
        QVERIFY(db.open(dir.filePath("log.sqlite")));
        QVERIFY(db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},
                              {"BAND","20m"},{"MODE","CW"}}, "test").id > 0);
        QsoTableModel model(&db);
        QSqlQuery query(db.connection());
        QVERIFY(query.exec("DROP TABLE qsl_status"));
        QSignalSpy ready(&model, &QsoTableModel::fieldValuesReady);
        QSignalSpy unavailable(&model, &QsoTableModel::fieldValuesUnavailable);
        model.requestFieldValues("custom:LOTW_QSL_RCVD");
        QTRY_COMPARE_WITH_TIMEOUT(unavailable.size(), 1, 5000);
        QCOMPARE(ready.size(), 0);
        QVERIFY(query.exec("CREATE TABLE qsl_status(qso_id INTEGER,service TEXT,sent TEXT,rcvd TEXT,sent_date TEXT,rcvd_date TEXT,via TEXT)"));
        model.requestFieldValues("custom:LOTW_QSL_RCVD");
        QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 5000);
        QVERIFY(ready.first().at(1).toList().isEmpty());
    }

    void filtersCustomAdifValues()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        QVERIFY(db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},
                              {"BAND","20m"},{"MODE","CW"},{"APP_MY_ANTENNA","Dipole"}}, "test").id > 0);
        QVERIFY(db.insertQso({{"CALL","K1BBB"},{"QSO_DATE","20260101"},{"TIME_ON","1201"},
                              {"BAND","20m"},{"MODE","CW"},{"APP_MY_ANTENNA","Yagi"}}, "test").id > 0);
        QVERIFY(db.insertQso({{"CALL","K1CCC"},{"QSO_DATE","20260101"},{"TIME_ON","1202"},
                              {"BAND","20m"},{"MODE","CW"}}, "test").id > 0);
        QVERIFY(db.insertQso({{"CALL","K1DDD"},{"QSO_DATE","20260101"},{"TIME_ON","1203"},
                              {"BAND","20m"},{"MODE","CW"}}, "test").id > 0);
        QSqlQuery malformed(db.connection());
        QVERIFY(malformed.exec("UPDATE qso SET adif_extra='{bad' WHERE call='K1CCC'"));
        QVERIFY(malformed.exec("UPDATE qso SET adif_extra='{\"APP_MY_ANTENNA\":42}' WHERE call='K1DDD'"));
        QsoTableModel model(&db);
        QCOMPARE(model.fieldValues("custom:APP_MY_ANTENNA").size(), 2);
        model.setFieldFilter("custom:APP_MY_ANTENNA", "Dipole");
        QCOMPARE(model.count(), 1);
        QCOMPARE(model.callAt(0), QString("K1AAA"));
        const auto saved = model.filterState();
        model.clearFilters();
        QCOMPARE(model.count(), 4);
        model.applyFilterState(saved);
        QCOMPARE(model.count(), 1);
        model.setFieldFilter("custom:APP_MY_ANTENNA' OR 1=1 --", "x");
        QCOMPARE(model.count(), 1);
        QCOMPARE(db.qsoCount(), qint64(4));
    }

    void filtersCustomFieldStoredInQsoColumn()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        QVERIFY(db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},
                              {"BAND","20m"},{"MODE","CW"},{"DXCC","291"}}, "test").id > 0);
        QVERIFY(db.insertQso({{"CALL","JA1BBB"},{"QSO_DATE","20260101"},{"TIME_ON","1201"},
                              {"BAND","20m"},{"MODE","CW"},{"DXCC","339"}}, "test").id > 0);
        QVERIFY(db.insertQso({{"CALL","K1CCC"},{"QSO_DATE","20260101"},{"TIME_ON","1202"},
                              {"BAND","20m"},{"MODE","CW"},{"DXCC","unknown"}}, "test").id > 0);
        QsoTableModel model(&db);
        QCOMPARE(model.fieldValues("custom:DXCC").size(), 3);
        model.setFieldFilter("custom:DXCC", "291");
        QCOMPARE(model.count(), 1);
        QCOMPARE(model.callAt(0), QString("K1AAA"));
        model.setFieldFilter("custom:DXCC", "unknown");
        QCOMPARE(model.count(), 1);
        QCOMPARE(model.callAt(0), QString("K1CCC"));
        QSqlQuery malformed(db.connection());
        QVERIFY(malformed.exec("UPDATE qso SET adif_extra='{\"DXCC\":42}' WHERE call='K1AAA'"));
        QVERIFY(db.record(1)->value("DXCC").isEmpty());
        QsoTableModel fresh(&db);
        fresh.setFieldFilter("custom:DXCC", "291");
        QCOMPARE(fresh.count(), 0);
    }

    void filtersCustomDateAndTimeUsingUtcAndExtraPrecedence()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto first=db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture");
        const auto second=db.insertQso({{"CALL","K1BBB"},{"QSO_DATE","20260102"},{"TIME_ON","1300"},{"BAND","20m"},{"MODE","CW"}},"fixture");
        const auto broken=db.insertQso({{"CALL","K1CCC"},{"QSO_DATE","20260103"},{"TIME_ON","1400"},{"BAND","20m"},{"MODE","CW"}},"fixture");
        QVERIFY(first.id>0 && second.id>0 && broken.id>0); QSqlQuery q(db.connection());
        QVERIFY(q.exec(QStringLiteral("UPDATE qso SET qso_datetime_on='2026-03-05T00:30:45+02:00',qso_datetime_off='2026-03-05T01:15:30+02:00' WHERE id=%1").arg(first.id)));
        QVERIFY(q.exec(QStringLiteral("UPDATE qso SET qso_datetime_off='2026-03-05T01:15:30Z',adif_extra=json_object('TIME_OFF','EXPLICIT') WHERE id=%1").arg(second.id)));
        QVERIFY(q.exec(QStringLiteral("UPDATE qso SET qso_datetime_on='2026-02-30T14:00:00Z' WHERE id=%1").arg(broken.id)));
        QCOMPARE(db.record(first.id)->value("QSO_DATE"),QString("20260304")); QCOMPARE(db.record(first.id)->value("TIME_ON"),QString("223045"));
        QCOMPARE(db.record(first.id)->value("TIME_OFF"),QString("231530")); QCOMPARE(db.record(second.id)->value("TIME_OFF"),QString("EXPLICIT"));
        QVERIFY(db.record(broken.id)->value("QSO_DATE").isEmpty());
        QsoTableModel model(&db);
        model.setFieldFilter("custom:QSO_DATE","20260304"); QCOMPARE(model.count(),1); QCOMPARE(model.callAt(0),QString("K1AAA"));
        model.setFieldFilter("custom:QSO_DATE",""); model.setFieldFilter("custom:TIME_ON","223045"); QCOMPARE(model.count(),1); QCOMPARE(model.callAt(0),QString("K1AAA"));
        model.setFieldFilter("custom:TIME_ON",""); model.setFieldFilter("custom:TIME_OFF","EXPLICIT"); QCOMPARE(model.count(),1); QCOMPARE(model.callAt(0),QString("K1BBB"));
        model.setFieldFilter("custom:TIME_OFF",""); model.setFieldFilter("custom:QSO_DATE","20260230"); QCOMPARE(model.count(),0);
    }

    void customDateTimeFiltersMatchAdifReader()
    {
        const QStringList timestamps = {
            "2026-03-05T00:30:45+02:00", "2026-03-04T23:45:59-05:00",
            "2026-01-01T23:59:59.9999Z", "2026-01-01T12:34:56.123Z",
            "2024-02-29T00:00:00Z", "2026-02-29T00:00:00Z",
            "2026-02-30T14:00:00Z", "2026-01-01T24:00:00Z",
            "2026-01-01T12:34:00", "2026-01-01T12:34Z", "invalid"
        };
        for (const QString &timestamp : timestamps) {
            LogDatabase db; QVERIFY(db.open(":memory:"));
            const auto inserted = db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}}, "fixture");
            QVERIFY(inserted.id > 0);
            QSqlQuery q(db.connection());
            q.prepare("UPDATE qso SET qso_datetime_on=?, qso_datetime_off=? WHERE id=?");
            q.addBindValue(timestamp); q.addBindValue(timestamp); q.addBindValue(inserted.id);
            QVERIFY(q.exec());
            const auto record = db.record(inserted.id); QVERIFY(record);
            QsoTableModel model(&db);
            for (const QString &field : {QStringLiteral("QSO_DATE"), QStringLiteral("TIME_ON"), QStringLiteral("QSO_DATE_OFF"), QStringLiteral("TIME_OFF")}) {
                const QString expected = record->value(field);
                const auto values = model.fieldValues("custom:" + field);
                const QString actual = values.isEmpty() ? QString() : values.first().toMap().value("value").toString();
                QVERIFY2(actual == expected, qPrintable(timestamp + " " + field + ": expected " + expected + ", got " + actual));
            }
        }
    }

    void filtersCustomQslFieldUsingCurrentStatus()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const auto first = db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},
                                         {"BAND","20m"},{"MODE","CW"},{"LOTW_QSL_RCVD","N"}}, "test");
        const auto second = db.insertQso({{"CALL","K1BBB"},{"QSO_DATE","20260101"},{"TIME_ON","1201"},
                                          {"BAND","20m"},{"MODE","CW"},{"LOTW_QSL_RCVD","N"}}, "test");
        QVERIFY(first.id > 0 && second.id > 0);
        QslState status; status.service = "lotw"; status.rcvd = "Y"; status.rcvdDate = "20260103";
        QVERIFY(db.setQslState(first.id, status));
        QCOMPARE(db.record(first.id)->value("LOTW_QSL_RCVD"), QString("Y"));
        QsoTableModel model(&db);
        QCOMPARE(model.fieldValues("custom:LOTW_QSL_RCVD").size(), 2);
        model.setFieldFilter("custom:LOTW_QSL_RCVD", "Y");
        QCOMPARE(model.count(), 1);
        QCOMPARE(model.callAt(0), QString("K1AAA"));
        model.setFieldFilter("custom:LOTW_QSL_RCVD", "N");
        QCOMPARE(model.count(), 1);
        QCOMPARE(model.callAt(0), QString("K1BBB"));
        model.setFieldFilter("custom:LOTW_QSL_RCVD", "");
        model.setFieldFilter("custom:LOTW_QSLRDATE", "20260103");
        QCOMPARE(model.count(), 1);
        QCOMPARE(model.callAt(0), QString("K1AAA"));
        const QList<QPair<QString, QString>> services{{"lotw", "LOTW_QSL_RCVD"}, {"eqsl", "EQSL_QSL_RCVD"},
            {"qrz", "QRZCOM_QSO_DOWNLOAD_STATUS"}, {"card", "QSL_RCVD"},
            {"clublog", "CLUBLOG_QSO_UPLOAD_STATUS"}, {"hrdlog", "HRDLOG_QSO_UPLOAD_STATUS"}};
        for (const auto& service : services) {
            QslState current;
            current.service = service.first;
            current.sent = "Y";
            current.rcvd = "Y";
            current.via = service.first == QLatin1String("card") ? "D" : "";
            QVERIFY(db.setQslState(first.id, current));
            const auto saved = db.record(first.id);
            QVERIFY(saved);
            QCOMPARE(saved->value(service.second), QString("Y"));
            QsoTableModel fresh(&db);
            fresh.setFieldFilter("custom:" + service.second, "Y");
            QCOMPARE(fresh.count(), 1);
            QCOMPARE(fresh.callAt(0), QString("K1AAA"));
        }
        QsoTableModel paper(&db);
        paper.setFieldFilter("custom:QSL_SENT_VIA", "D");
        QCOMPARE(paper.count(), 1);
        QCOMPARE(paper.callAt(0), QString("K1AAA"));
    }
    void hrdlogPendingFilterFindsUnsentContacts()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto sent = db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"HRDLOG_QSO_UPLOAD_STATUS","Y"}},"fixture");
        const auto rejected = db.insertQso({{"CALL","J51A"},{"QSO_DATE","20260102"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"HRDLOG_QSO_UPLOAD_STATUS","N"}},"fixture");
        const auto missing = db.insertQso({{"CALL","K2ABC"},{"QSO_DATE","20260103"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture");
        QVERIFY(sent.id > 0 && rejected.id > 0 && missing.id > 0);
        QsoTableModel model(&db); model.setQslFilter("hrdlog_pending");
        QCOMPARE(model.count(), 2);
        QVERIFY(model.rowForId(rejected.id) >= 0);
        QVERIFY(model.rowForId(missing.id) >= 0);
        QVERIFY(model.rowForId(sent.id) < 0);
        QslState status; status.service = "hrdlog"; status.sent = "Y";
        QVERIFY(db.setQslState(rejected.id, status));
        model.refreshQslUpload({rejected.id});
        QCOMPARE(model.count(), 1);
        QCOMPARE(model.idAt(0), missing.id);
    }
    void callSearchDoesNotMatchAnotherStationsGrid()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto wanted=db.insertQso({{"CALL","J51A"},{"QSO_DATE","20260228"},{"TIME_ON","1100"},{"BAND","20m"},{"MODE","CW"},{"GRIDSQUARE","IK21FQ"}},"fixture");
        const auto other=db.insertQso({{"CALL","ZY0SAT"},{"QSO_DATE","20260301"},{"TIME_ON","2035"},{"BAND","20m"},{"MODE","SSB"},{"GRIDSQUARE","HJ51AM"}},"fixture"); QVERIFY(wanted.id>0 && other.id>0);
        const auto similar=db.insertQso({{"CALL","J51ABC"},{"QSO_DATE","20260301"},{"TIME_ON","2036"},{"BAND","20m"},{"MODE","SSB"}},"fixture"); QVERIFY(similar.id>0);
        QsoTableModel model(&db); model.setFilterText("J51A"); QCOMPARE(model.count(),1); QCOMPARE(model.idAt(0),wanted.id);
        model.setFilterText("HJ51AM"); QCOMPARE(model.count(),1); QCOMPARE(model.idAt(0),other.id);
        model.setFilterText("all:J51A"); QCOMPARE(model.count(),3);
        model.setFilterText("call:J51A"); QCOMPARE(model.count(),2);
        model.setFilterText("call:"); QCOMPARE(model.count(),0);
        model.setFilterText("all:"); QCOMPARE(model.count(),0);
    }
    void largeFileReloadIsAsyncAndInsertInvalidatesPendingSnapshot()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        LogDatabase db; QVERIFY(db.open(dir.filePath("large.sqlite")));
        QByteArray adif;
        for (int i = 0; i < 10000; ++i) {
            const QByteArray call = "K" + QByteArray::number(i) + "ABC";
            adif += "<CALL:" + QByteArray::number(call.size()) + ">" + call
                    + "<QSO_DATE:8>20261117<TIME_ON:6>120000<BAND:3>20m<MODE:2>CW<EOR>\n";
        }
        QCOMPARE(db.importAdif(adif).inserted, 10000);
        // Run reader/writer overlap in the normal WAL mode. Rollback journals
        // intentionally prevent a writer from committing while a reader runs.
        QSqlQuery journal(db.connection());
        QsoTableModel model(&db);
        QCOMPARE(model.count(), 10000);
        QSignalSpy resets(&model, &QAbstractItemModel::modelReset);
        model.reloadAfterQslUpdate();
        QVERIFY(model.busy());
        QCOMPARE(model.count(), 10000);
        const InsertResult inserted = db.insertQso({{"CALL", "K1NEWZZ"}, {"QSO_DATE", "20261118"},
                                                     {"TIME_ON", "1200"}, {"BAND", "20m"}, {"MODE", "CW"}}, "manual");
        QCOMPARE(inserted.status, InsertResult::Status::Inserted);
        model.insertQso(inserted.id);
        QCOMPARE(model.count(), 10001);
        QTRY_VERIFY_WITH_TIMEOUT(!model.busy(), 30000);
        QCOMPARE(model.count(), 10001);
        QCOMPARE(model.idAt(0), inserted.id);
        QCOMPARE(resets.size(), 0);
        model.setFilterText("K1NEWZZ");
        QVERIFY(model.busy());
        QTRY_VERIFY_WITH_TIMEOUT(!model.busy(), 30000);
        QCOMPARE(model.count(), 1);
        QCOMPARE(model.idAt(0), inserted.id);
        model.clearFilters();
        QTRY_VERIFY_WITH_TIMEOUT(!model.busy(), 30000);
        QCOMPARE(model.count(), 10001);
        // A rollback journal lets a second connection hold an exclusive lock
        // for the following timeout and recovery checks.
        QTRY_VERIFY_WITH_TIMEOUT(journal.exec("PRAGMA journal_mode=DELETE"), 10000);
        QVERIFY(journal.next()); QCOMPARE(journal.value(0).toString().toLower(), QStringLiteral("delete"));
        journal.finish();
        LogDatabase blocker; QVERIFY(blocker.open(dir.filePath("large.sqlite")));
        QSqlQuery lock(blocker.connection()); bool lockHeld=false;
        auto acquireLock=[&] { if (!lockHeld) lockHeld=lock.exec("BEGIN EXCLUSIVE"); return lockHeld; };
        QTRY_VERIFY_WITH_TIMEOUT(acquireLock(), 10000);
        QElapsedTimer timer; timer.start();
        model.reloadAfterQslUpdate();
        QVERIFY2(timer.elapsed() < 1000, "reload blocked on the locked SQLite file");
        QVERIFY(model.busy());
        QTest::qWait(200);
        QVERIFY(model.busy());
        QVERIFY(lock.exec("ROLLBACK"));
        lockHeld=false;
        QTRY_VERIFY_WITH_TIMEOUT(!model.busy(), 30000);
        QCOMPARE(model.count(), 10001);
        QTRY_VERIFY_WITH_TIMEOUT(acquireLock(), 10000);
        const qint64 firstId = model.idAt(0);
        model.reloadAfterQslUpdate();
        QVERIFY(model.busy());
        // Hold the lock past SQLite's 3s busy timeout. A failed reload must
        // retain the old rows and clear busy rather than adopting an empty log.
        QTRY_VERIFY_WITH_TIMEOUT(!model.busy(), 20000);
        QCOMPARE(model.count(), 10001);
        QCOMPARE(model.idAt(0), firstId);
        QVERIFY(lock.exec("ROLLBACK"));
        lockHeld=false;
        model.reloadAfterQslUpdate();
        QTRY_VERIFY_WITH_TIMEOUT(!model.busy(), 30000);
        QCOMPARE(model.count(), 10001);
        // Return to the application's normal WAL mode before testing a writer
        // concurrent with a reader; rollback journals serialize the two.
        QTRY_VERIFY_WITH_TIMEOUT(journal.exec("PRAGMA journal_mode=WAL"), 10000);
        QVERIFY(journal.next()); QCOMPARE(journal.value(0).toString().toLower(), QStringLiteral("wal"));
        journal.finish();
        model.setFilterText("K1NEWZZ");
        QVERIFY(model.busy());
        QVERIFY2(db.softDeleteQso(inserted.id), qPrintable(db.lastError()));
        model.removeDeletedIds({inserted.id});
        QTRY_VERIFY_WITH_TIMEOUT(!model.busy(), 30000);
        QCOMPARE(model.rowForId(inserted.id), -1);
        QCOMPARE(model.count(), 0);
        model.clearFilters();
        QTRY_VERIFY_WITH_TIMEOUT(!model.busy(), 30000);
        QCOMPARE(model.count(), 10000);
        QCOMPARE(model.rowForId(inserted.id), -1);
    }
    void deletingRowsPreservesTheTableAndCellAlignment()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); fill(db);
        QsoTableModel model(&db);
        model.setSort("call", true);
        QCOMPARE(model.count(), 4);
        const qint64 first = model.idAt(0), third = model.idAt(2);
        const qint64 survivor = model.idAt(1);
        const QString survivorCall = model.callAt(1);
        QVERIFY(db.softDeleteQso(first)); QVERIFY(db.softDeleteQso(third));
        QSignalSpy reset(&model, &QAbstractItemModel::modelReset);
        QSignalSpy removed(&model, &QAbstractItemModel::rowsRemoved);
        model.removeDeletedIds({first, third});
        QCOMPARE(reset.size(), 0);
        QCOMPARE(removed.size(), 2);
        QCOMPARE(model.count(), 2);
        QCOMPARE(model.totalCount(), 2);
        QCOMPARE(model.idAt(0), survivor);
        QCOMPARE(model.callAt(0), survivorCall);
        QCOMPARE(model.rowForId(first), -1);
        QCOMPARE(model.rowForId(third), -1);
    }
    void deletingAHiddenRowRefreshesAChangedVisibleRow()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); fill(db);
        QsoTableModel model(&db);
        model.setFilterText("K1ABC");
        QCOMPARE(model.count(), 1);
        const qint64 kept = model.idAt(0);
        QCOMPARE(model.valueAt(0, QsoTableModel::Name), QString()); // populate cache
        const qint64 hidden = db.latestIds("JA1XX", 1).first();
        auto record = *db.record(kept);
        record.set("NAME", "Updated by merge");
        QCOMPARE(db.updateQso(kept, record).status, InsertResult::Status::Inserted);
        QVERIFY(db.softDeleteQso(hidden));
        QSignalSpy resets(&model, &QAbstractItemModel::modelReset);
        model.removeDeletedIds({hidden});
        QCOMPARE(resets.size(), 0);
        QCOMPARE(model.count(), 1);
        QCOMPARE(model.valueAt(0, QsoTableModel::Name), QString("Updated by merge"));
    }
    void journeyColumnCanBeReorderedAndDoesNotSort()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const qint64 id = db.insertQso({{"CALL", "K1ABC"}, {"QSO_DATE", "20261118"},
                                       {"TIME_ON", "1200"}, {"BAND", "20m"}, {"MODE", "FT8"}}, "test").id;
        QsoTableModel model(&db);
        QVERIFY(model.columnLayout().contains("journey"));
        int available = 0;
        for (const QVariant& item : model.availableColumns()) {
            const QVariantMap column = item.toMap();
            if (column.value("key") == "journey") {
                ++available;
                QCOMPARE(column.value("title").toString(), QString("QSO map"));
            }
        }
        QCOMPARE(available, 1);
        model.setColumnLayout({"journey", "call", "band"});
        QCOMPARE(model.columnKey(0), QString("journey"));
        QCOMPARE(model.columnTitle(0), QString("QSO map"));
        QCOMPARE(model.columnWidthHint(0), 130);
        QCOMPARE(model.idAt(0), id);
        QCOMPARE(model.data(model.index(0, 0)).toString(), QString());
        QCOMPARE(model.data(model.index(0, 1)).toString(), QString("K1ABC"));
        const QString sort = model.sortKey();
        model.sortBy("journey");
        QCOMPARE(model.sortKey(), sort);
        model.setSort("journey", true);
        QCOMPARE(model.sortKey(), sort);
        model.setColumnLayout({"call", "band"});
        QVERIFY(!model.columnLayout().contains("journey"));
        model.setColumnLayout({"call", "journey", "band"});
        QCOMPARE(model.columnKey(1), QString("journey"));
        QCOMPARE(model.data(model.index(0, 0)).toString(), QString("K1ABC"));
    }
    void qslUpdatesPreserveStableRowsAndReapplySortAndFilters()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const auto add = [&db](const char* call, const char* time) {
            return db.insertQso({{"CALL", call}, {"QSO_DATE", "20261117"},
                                 {"TIME_ON", time}, {"BAND", "20m"}, {"MODE", "CW"}}, "manual").id;
        };
        const qint64 a = add("K1AAA", "1200");
        const qint64 b = add("K1BBB", "1201");
        QVERIFY(a > 0 && b > 0);
        decolog::core::QslState state;
        state.service = "eqsl";
        QVERIFY(db.setQslState(a, state));
        QVERIFY(db.setQslState(b, state));

        QsoTableModel model(&db);
        model.setColumnLayout({"call", "eqsl_qsl_sent"});
        QCOMPARE(model.valueFor(model.rowForId(a), "eqsl_qsl_sent"), QString("N"));
        QSignalSpy resets(&model, &QAbstractItemModel::modelReset);
        QSignalSpy changed(&model, &QAbstractItemModel::dataChanged);

        // A: il vecchio percorso di upload ricostruiva sempre il modello.
        state.sent = "Y";
        QVERIFY(db.setQslState(a, state));
        model.reload();
        QCOMPARE(resets.size(), 1);
        QCOMPARE(model.valueFor(model.rowForId(a), "eqsl_qsl_sent"), QString("Y"));

        // B: stessa lista e celle aggiornate, senza reset del TableView.
        state.sent = "N";
        QVERIFY(db.setQslState(a, state));
        model.reloadAfterQslUpdate();
        QCOMPARE(resets.size(), 1);
        QVERIFY(!changed.isEmpty());
        QCOMPARE(model.valueFor(model.rowForId(a), "eqsl_qsl_sent"), QString("N"));

        // Se un ordinamento dipende dallo stato QSL, il cambio di posizione
        // richiede invece un reset e la lista deve essere riordinata.
        model.setSort("eqsl_qsl_sent", true);
        resets.clear();
        QCOMPARE(model.idAt(0), b);
        state.sent = "Y";
        QVERIFY(db.setQslState(b, state));
        model.reloadAfterQslUpdate();
        QCOMPARE(resets.size(), 1);
        QCOMPARE(model.idAt(1), b);
        QCOMPARE(model.valueFor(model.rowForId(b), "eqsl_qsl_sent"), QString("Y"));

        // I filtri sulle conferme devono includere un QSO appena confermato.
        model.setQslFilter("eqsl");
        QCOMPARE(model.count(), 0);
        resets.clear();
        state.sent = "N";
        state.rcvd = "Y";
        QVERIFY(db.writeQslState(a, state, true));
        model.reloadAfterQslUpdate();
        QCOMPARE(resets.size(), 1);
        QCOMPARE(model.count(), 1);
        QCOMPARE(model.idAt(0), a);
    }

    void uploadStatusRefreshOnLargeLogAB()
    {
        constexpr int contacts = 56387;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        LogDatabase db;
        QVERIFY(db.open(dir.filePath("qsl-refresh.sqlite")));
        QSqlQuery seed(db.connection());
        QVERIFY2(seed.exec(QStringLiteral(
            "WITH RECURSIVE n(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM n WHERE i<%1) "
            "INSERT INTO qso (uuid, call, band, mode, qso_datetime_on, created_at, updated_at, source) "
            "SELECT 'synthetic-'||i, 'K'||i||'ABC', '20m', 'FT8', '2026-11-21T19:00:00Z', "
            "'2026-11-21T19:00:00Z', '2026-11-21T19:00:00Z', 'test' FROM n").arg(contacts)),
            qPrintable(seed.lastError().text()));
        seed.finish();
        QsoTableModel model(&db);
        model.setColumnLayout({"call", "eqsl_qsl_sent", "lotw_qsl_sent"});
        QCOMPARE(model.count(), contacts);
        const int deepRow = contacts / 2;
        const qint64 id = model.idAt(deepRow);
        QSignalSpy resets(&model, &QAbstractItemModel::modelReset);
        QSignalSpy updates(&model, &QAbstractItemModel::dataChanged);
        QslState sent;
        sent.service = "eqsl";
        sent.sent = "N";
        QVERIFY(db.setQslState(id, sent));
        QCOMPARE(model.valueFor(deepRow, "eqsl_qsl_sent"), QString("N"));

        // A models the released callback. B updates the same row at depth.
        QElapsedTimer timing;
        sent.sent = "Y";
        QVERIFY(db.setQslState(id, sent));
        timing.start();
        model.reloadAfterQslUpdate();
        const qint64 oldUs = timing.nsecsElapsed() / 1000;
        QCOMPARE(updates.first().at(0).value<QModelIndex>().row(), 0);
        QCOMPARE(updates.first().at(1).value<QModelIndex>().row(), contacts - 1);
        QCOMPARE(model.valueFor(deepRow, "eqsl_qsl_sent"), QString("Y"));

        updates.clear();
        sent.sent = "N";
        QVERIFY(db.setQslState(id, sent));
        timing.restart();
        model.refreshQslUpload({id});
        const qint64 newUs = timing.nsecsElapsed() / 1000;
        QCOMPARE(resets.size(), 0);
        QCOMPARE(updates.size(), 1);
        QCOMPARE(updates.first().at(0).value<QModelIndex>().row(), deepRow);
        QCOMPARE(updates.first().at(1).value<QModelIndex>().row(), deepRow);
        QCOMPARE(model.valueFor(deepRow, "eqsl_qsl_sent"), QString("N"));
        qInfo() << "QSL table A/B" << contacts << "QSO: all rows" << oldUs
                << "us; one affected row" << newUs << "us";

        // With a sent-state sort the changed row must still move.
        const qint64 other = model.idAt(0);
        QVERIFY(db.setQslState(other, sent));
        model.setSort("eqsl_qsl_sent", true);
        QTRY_COMPARE(model.idAt(0), other);
        sent.sent = "Y";
        QVERIFY(db.setQslState(other, sent));
        model.refreshQslUpload({other});
        QTRY_COMPARE(model.idAt(0), id);
        QCOMPARE(model.valueFor(model.rowForId(other), "eqsl_qsl_sent"), QString("Y"));
    }

    void editedRowsAvoidResetUnlessTheirPositionChanges()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const qint64 a = db.insertQso({{"CALL", "K1AAA"}, {"QSO_DATE", "20261117"},
                                       {"TIME_ON", "1200"}, {"BAND", "20m"}, {"MODE", "CW"}}, "manual").id;
        QVERIFY(a > 0);
        QVERIFY(db.insertQso({{"CALL", "K1ZZZ"}, {"QSO_DATE", "20261117"},
                              {"TIME_ON", "1201"}, {"BAND", "20m"}, {"MODE", "CW"}}, "manual").id > 0);
        QsoTableModel model(&db);
        model.setSort("call", true);
        QSignalSpy resets(&model, &QAbstractItemModel::modelReset);
        auto record = *db.record(a);
        record.set("NAME", "Edited name");
        QCOMPARE(db.updateQso(a, record).status, InsertResult::Status::Inserted);
        model.reloadAfterEdit(a);
        QCOMPARE(resets.size(), 0);
        QCOMPARE(model.valueAt(model.rowForId(a), QsoTableModel::Name), QString("Edited name"));
        record.set("CALL", "K2ZZZ");
        QCOMPARE(db.updateQso(a, record).status, InsertResult::Status::Inserted);
        model.reloadAfterEdit(a);
        QCOMPARE(resets.size(), 1);
        QCOMPARE(model.rowForId(a), 1);
        model.setFilterText("K1");
        QCOMPARE(model.count(), 1);
        record.set("CALL", "K1BBB");
        QCOMPARE(db.updateQso(a, record).status, InsertResult::Status::Inserted);
        model.reloadAfterEdit(a);
        QCOMPARE(model.count(), 2);
        QVERIFY(model.rowForId(a) >= 0);
    }
    void insertedRowsKeepAllExistingValuesAligned()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        auto add = [&db](const char* call, const char* date, const char* time, const char* band,
                         const char* mode, const char* country) {
            return db.insertQso({{"CALL", call}, {"QSO_DATE", date}, {"TIME_ON", time},
                                 {"BAND", band}, {"MODE", mode}, {"COUNTRY", country}}, "manual").id;
        };
        const qint64 older = add("TA2PYZ", "20261027", "2252", "40m", "FT8", "Turkey");
        const qint64 previous = add("ON1DGN", "20261027", "2255", "40m", "FT8", "Belgium");
        QsoTableModel model(&db);
        const QString previousTime = model.valueAt(0, QsoTableModel::Utc);
        const QString olderTime = model.valueAt(1, QsoTableModel::Utc);
        QCOMPARE(model.callAt(0), QString("ON1DGN"));
        QCOMPARE(model.callAt(1), QString("TA2PYZ"));

        QSignalSpy changed(&model, &QAbstractItemModel::dataChanged);
        const qint64 first = add("4X6TT", "20261101", "1456", "20m", "SSB", "Israel");
        model.insertQso(first);
        const qint64 second = add("IT9KVW", "20261101", "1457", "20m", "SSB", "Italy");
        model.insertQso(second);
        QCOMPARE(model.callAt(0), QString("IT9KVW"));
        QCOMPARE(model.callAt(1), QString("4X6TT"));
        QCOMPARE(model.callAt(2), QString("ON1DGN"));
        QCOMPARE(model.callAt(3), QString("TA2PYZ"));
        QCOMPARE(model.rowForId(previous), 2);
        QCOMPARE(model.rowForId(older), 3);
        QCOMPARE(model.valueAt(2, QsoTableModel::Utc), previousTime);
        QCOMPARE(model.valueAt(3, QsoTableModel::Utc), olderTime);
        QCOMPARE(model.valueAt(2, QsoTableModel::Country), QString("Belgium"));
        QCOMPARE(model.valueAt(3, QsoTableModel::Country), QString("Turkey"));
        bool allRolesInvalidated = false;
        for (const auto& signal : changed) {
            const QModelIndex firstIndex = qvariant_cast<QModelIndex>(signal.at(0));
            const QModelIndex lastIndex = qvariant_cast<QModelIndex>(signal.at(1));
            const auto roles = qvariant_cast<QList<int>>(signal.at(2));
            if (firstIndex.row() == 1 && lastIndex.row() == 3 && roles.isEmpty())
                allRolesInvalidated = true;
        }
        QVERIFY(allRolesInvalidated);
    }

    // Le categorie delle righe, come i colori di Decodium 4.
    void rowCategories()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        auto add = [&db](const char* call, const char* date, const char* band, const char* dxcc,
                         const char* grid = "", bool lotw = false) {
            AdifRecord r{{"CALL", call}, {"QSO_DATE", date}, {"TIME_ON", "1200"}, {"BAND", band}, {"MODE", "FT8"},
                         {"DXCC", dxcc}};
            if (*grid)
                r.set("GRIDSQUARE", grid);
            if (lotw)
                r.set("LOTW_QSL_RCVD", "Y");
            return db.insertQso(r, "import").id;
        };
        const qint64 first = add("K1ABC", "20260101", "20m", "291", "FN42");
        const qint64 sameBand = add("W1AW", "20260102", "20m", "291", "FN42");
        const qint64 newBand = add("W1AW", "20260103", "40m", "291", "FN42");
        const qint64 again = add("W1AW", "20260104", "40m", "291", "FN42", true);
        const qint64 repeat = add("W1AW", "20260105", "40m", "291", "FN42");
        QsoTableModel m(&db);
        auto category = [&m](qint64 id) {
            for (int r = 0; r < m.count(); ++r) {
                const QModelIndex i = m.index(r, 0);
                if (m.data(i, QsoTableModel::IdRole).toLongLong() == id)
                    return m.data(i, QsoTableModel::CategoryRole).toString();
            }
            return QString();
        };
        QCOMPARE(category(first), QString("colorNewDxcc"));
        QCOMPARE(category(sameBand), QString("colorNewCall"));
        QCOMPARE(category(newBand), QString("colorNewDxccBand"));
        QCOMPARE(category(again), QString("colorLotwConfirmed"));
        QCOMPARE(category(repeat), QString("colorB4"));

        // Un QSO nuovo in fondo: la sua categoria si conta da sola.
        const qint64 fresh = add("JA1XX", "20260106", "15m", "339", "PM95");
        m.insertQso(fresh);
        QCOMPARE(category(fresh), QString("colorNewDxcc"));
        const qint64 fresh2 = add("JA1YY", "20260107", "15m", "339", "PM96");
        m.insertQso(fresh2);
        QCOMPARE(category(fresh2), QString("colorNewGrid"));

        // Uno scritto dopo con l'ora di prima: si guarda cosa c'era prima di lui.
        const qint64 older = add("VK2AA", "20251231", "20m", "150", "QF56");
        m.insertQso(older);
        QCOMPARE(category(older), QString("colorNewDxcc"));
        const qint64 olderSame = add("W9XYZ", "20260101", "40m", "291", "FN42");
        m.insertQso(olderSame);
        QCOMPARE(category(olderSame), QString("colorNewDxccBand"));
    }

    // Su un log in un file le categorie si contano su un altro filo: la
    // tabella c'e' subito, i colori arrivano poco dopo, anche per un QSO
    // arrivato mentre si contava.
    // Il caso segnalato: "Confermato su LoTW" acceso non colorava niente,
    // perche' quasi ogni QSO e' anche un nominativo nuovo sulla banda, e quella
    // categoria (col colore spento) vinceva. Adesso le spente si saltano; la
    // cartolina e l'eQSL hanno un colore loro, LoTW ha la precedenza.
    void confirmationColoursAreNotHiddenBySwitchedOffOnes()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        auto add = [&db](const char* call, std::initializer_list<std::pair<QString, QString>> qsl) {
            AdifRecord r{{"CALL", call}, {"QSO_DATE", "20260101"}, {"TIME_ON", "1200"}, {"BAND", "20m"},
                         {"MODE", "FT8"}, {"DXCC", "291"}};
            for (const auto& [k, v] : qsl)
                r.set(k, v);
            return db.insertQso(r, "import").id;
        };
        add("K1AAA", {});   // il primo DXCC 291
        const qint64 lotw = add("K1LOT", {{"LOTW_QSL_RCVD", "Y"}});
        const qint64 both = add("K1BTH", {{"LOTW_QSL_RCVD", "Y"}, {"QSL_RCVD", "Y"}});
        const qint64 card = add("K1CRD", {{"QSL_RCVD", "Y"}});
        const qint64 eqsl = add("K1EQS", {{"EQSL_QSL_RCVD", "Y"}});
        const qint64 none = add("K1NON", {});
        QsoTableModel m(&db);
        // Accesi solo i colori delle conferme e il nuovo DXCC, come di serie.
        m.setActiveCategories({"colorNewDxcc", "colorLotwConfirmed", "colorCardConfirmed", "colorEqslConfirmed"});
        auto category = [&m](qint64 id) {
            for (int r = 0; r < m.count(); ++r) {
                const QModelIndex i = m.index(r, 0);
                if (m.data(i, QsoTableModel::IdRole).toLongLong() == id)
                    return m.data(i, QsoTableModel::CategoryRole).toString();
            }
            return QString("?");
        };
        QCOMPARE(category(lotw), QString("colorLotwConfirmed"));
        QCOMPARE(category(both), QString("colorLotwConfirmed"));
        QCOMPARE(category(card), QString("colorCardConfirmed"));
        QCOMPARE(category(eqsl), QString("colorEqslConfirmed"));
        QCOMPARE(category(none), QString());
        // Spento il colore della cartolina, la riga della cartolina resta senza.
        m.setActiveCategories({"colorLotwConfirmed"});
        QCOMPARE(category(card), QString());
        QCOMPARE(category(both), QString("colorLotwConfirmed"));
    }

    void categoriesOfAFileLogArriveLater()
    {
        QTemporaryDir dir;
        LogDatabase db;
        QVERIFY(db.open(dir.filePath("log.sqlite")));
        auto add = [&db](const char* call, const char* date, const char* band, const char* dxcc) {
            return db.insertQso({{"CALL", call}, {"QSO_DATE", date}, {"TIME_ON", "1200"}, {"BAND", band},
                                 {"MODE", "FT8"}, {"DXCC", dxcc}, {"GRIDSQUARE", "FN42"}}, "import").id;
        };
        const qint64 first = add("K1ABC", "20260101", "20m", "291");
        const qint64 sameBand = add("W1AW", "20260102", "20m", "291");
        QsoTableModel m(&db);
        QCOMPARE(m.count(), 2);
        // Un QSO nuovo subito, mentre la conta gira.
        const qint64 fresh = add("JA1XX", "20260106", "15m", "339");
        m.insertQso(fresh);
        auto category = [&m](qint64 id) {
            const int r = m.rowForId(id);
            return r < 0 ? QString() : m.data(m.index(r, 0), QsoTableModel::CategoryRole).toString();
        };
        QTRY_COMPARE(category(first), QString("colorNewDxcc"));
        QCOMPARE(category(sameBand), QString("colorNewCall"));
        QTRY_COMPARE(category(fresh), QString("colorNewDxcc"));
        // E dopo, un QSO nuovo si conta da solo, subito.
        const qint64 next = add("JA1YY", "20260107", "15m", "339");
        m.insertQso(next);
        QCOMPARE(category(next), QString("colorNewCall"));
    }

    // Un clic sull'intestazione: si ordina per quella colonna, e di nuovo al contrario.
    void sortsByColumn()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        fill(db);
        QsoTableModel m(&db);
        QCOMPARE(calls(m), QStringList({"W6XYZ", "EA8ABC", "JA1XX", "K1ABC"}));   // di serie: dal piu' recente
        m.sortBy("call");
        QVERIFY(m.sortAscending());
        QCOMPARE(calls(m), QStringList({"EA8ABC", "JA1XX", "K1ABC", "W6XYZ"}));
        m.sortBy("call");
        QCOMPARE(calls(m), QStringList({"W6XYZ", "K1ABC", "JA1XX", "EA8ABC"}));
        // Le bande nell'ordine delle frequenze, non dell'alfabeto.
        m.sortBy("band");
        QCOMPARE(calls(m), QStringList({"JA1XX", "W6XYZ", "K1ABC", "EA8ABC"}));
        m.sortBy("utc");
        QVERIFY(!m.sortAscending());
        QCOMPARE(calls(m), QStringList({"W6XYZ", "EA8ABC", "JA1XX", "K1ABC"}));
        m.sortBy("utc");
        QCOMPARE(calls(m), QStringList({"K1ABC", "JA1XX", "EA8ABC", "W6XYZ"}));
        // L'ordine resta anche ricaricando (un filtro, un QSO nuovo).
        m.setFilterText("A");
        QCOMPARE(calls(m).first(), QString("K1ABC"));
    }

    void filters()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        fill(db);
        QsoTableModel m(&db);
        QCOMPARE(m.count(), 4);

        m.setDxccFilter(291);
        QCOMPARE(calls(m), QStringList({"W6XYZ", "K1ABC"}));
        m.setDxccFilter(0);

        m.setQslFilter("lotw");
        QCOMPARE(calls(m), QStringList({"K1ABC"}));
        m.setQslFilter("confirmed");
        QCOMPARE(calls(m), QStringList({"EA8ABC", "K1ABC"}));
        m.setQslFilter("unconfirmed");
        QCOMPARE(calls(m), QStringList({"W6XYZ", "JA1XX"}));
        m.setQslFilter("");

        m.setProfileFilter(1);
        QCOMPARE(calls(m), QStringList({"EA8ABC", "K1ABC"}));
        m.setProfileFilter(0);

        // Etichetta intera, maiuscole a parte: "pota" non prende "potato".
        m.setTagFilter("POTA");
        QCOMPARE(calls(m), QStringList({"K1ABC"}));
        m.setTagFilter("field day");
        QCOMPARE(calls(m), QStringList({"K1ABC"}));
        m.setTagFilter("");

        // Gli estremi sono compresi: il 12 fino alle 23:59.
        m.setDateFrom("2026-09-11");
        m.setDateTo("2026-09-12");
        QCOMPARE(calls(m), QStringList({"EA8ABC", "JA1XX"}));
        QVERIFY(m.filtered());

        const QVariantMap saved = m.filterState();
        m.clearFilters();
        QVERIFY(!m.filtered());
        QCOMPARE(m.count(), 4);
        m.applyFilterState(saved);
        QCOMPARE(calls(m), QStringList({"EA8ABC", "JA1XX"}));
        QCOMPARE(m.shownIds().size(), 2);

        QCOMPARE(m.valueAt(m.rowForId(1), QsoTableModel::Tags), QString());   // riga filtrata via
        m.clearFilters();
        QCOMPARE(m.valueAt(m.rowForId(1), QsoTableModel::Tags), QString("pota, Field Day"));
        QCOMPARE(m.tagsInLog().size(), 3);
    }

    // Le colonne che riempie il callbook: citta', nazione, stato, contea,
    // zone e IOTA. Si chiedono per nome, non per numero.
    // La ricerca per campo, come le "Ricerche" di altri log: zona, continente,
    // prefisso WPX, QTH, mese della cartolina; i conti del menu tornano con
    // le righe trovate, e il filtro si salva con gli altri.
    void fieldFilters()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        auto add = [&db](std::initializer_list<std::pair<QString, QString>> fields) {
            AdifRecord r{{"QSO_DATE", "20260901"}, {"TIME_ON", "1200"}, {"BAND", "20m"}, {"MODE", "CW"}};
            for (const auto& [k, v] : fields)
                r.set(k, v);
            return db.insertQso(r, "import").id;
        };
        add({{"CALL", "KL7RA"}, {"CQZ", "1"}, {"CONT", "NA"}, {"QTH", "Anchorage"}, {"QSL_SENT", "Y"},
             {"QSLSDATE", "20260905"}});
        add({{"CALL", "KL7XX/P"}, {"CQZ", "1"}, {"CONT", "NA"}, {"QTH", "Juneau"}, {"LOTW_QSL_RCVD", "Y"}});
        add({{"CALL", "IU8LMC"}, {"CQZ", "15"}, {"CONT", "EU"}, {"QTH", "Napoli"}, {"EQSL_QSL_RCVD", "Y"}});
        add({{"CALL", "IU80ABC"}, {"CQZ", "15"}, {"CONT", "EU"}});
        add({{"CALL", "EA8/IU8LMC"}, {"CQZ", "33"}, {"CONT", "AF"}});
        add({{"CALL", "W1AW"}, {"PFX", "W1"}, {"CQZ", "5"}, {"CONT", "NA"}});
        QsoTableModel m(&db);
        auto sorted = [&m] { QStringList c = calls(m); c.sort(); return c; };
        auto count = [&m](const QString& key, const QString& value) {
            for (const QVariant& v : m.fieldValues(key)) {
                if (v.toMap().value("value").toString() == value)
                    return v.toMap().value("count").toInt();
            }
            return -1;
        };

        // Le zone in ordine di numero, coi loro QSO.
        const QVariantList zones = m.fieldValues("cqz");
        QCOMPARE(zones.size(), 4);
        QCOMPARE(zones.first().toMap().value("value").toString(), QString("1"));
        QCOMPARE(zones.first().toMap().value("count").toInt(), 2);
        m.setFieldFilter("cqz", "1");
        QCOMPARE(sorted(), QStringList({"KL7RA", "KL7XX/P"}));
        // Due campi insieme valgono tutti e due.
        m.setFieldFilter("cont", "NA");
        QCOMPARE(sorted(), QStringList({"KL7RA", "KL7XX/P"}));
        m.setFieldFilter("cqz", "");
        QCOMPARE(sorted(), QStringList({"KL7RA", "KL7XX/P", "W1AW"}));
        m.clearFilters();
        QCOMPARE(m.count(), 6);

        // Il prefisso WPX: quello scritto, o il nominativo fino all'ultima cifra
        // (anche da portatile); IU80ABC non e' IU8.
        QCOMPARE(count("pfx", "KL7"), 2);
        QCOMPARE(count("pfx", "IU8"), 1);
        QCOMPARE(count("pfx", "IU80"), 1);
        QCOMPARE(count("pfx", "W1"), 1);
        m.setFieldFilter("pfx", "KL7");
        QCOMPARE(sorted(), QStringList({"KL7RA", "KL7XX/P"}));
        m.setFieldFilter("pfx", "IU8");
        QCOMPARE(sorted(), QStringList({"IU8LMC"}));
        m.setFieldFilter("pfx", "W1");
        QCOMPARE(sorted(), QStringList({"W1AW"}));

        // Il mese della cartolina, letto come mese.
        m.clearFilters();
        const QVariantList months = m.fieldValues("card_sent");
        QCOMPARE(months.size(), 1);
        QCOMPARE(months.first().toMap().value("value").toString(), QString("202609"));
        QCOMPARE(months.first().toMap().value("label").toString(), QString("09/2026"));
        m.setFieldFilter("card_sent", "202609");
        QCOMPARE(sorted(), QStringList({"KL7RA"}));

        // Salvato come gli altri filtri, e ritrovato.
        const QVariantMap state = m.filterState();
        m.clearFilters();
        QCOMPARE(m.count(), 6);
        m.applyFilterState(state);
        QCOMPARE(sorted(), QStringList({"KL7RA"}));
        QCOMPARE(m.fieldFilters().value("card_sent").toString(), QString("202609"));

        // La ricerca libera guarda anche nel QTH.
        m.clearFilters();
        m.setFilterText("juneau");
        QCOMPARE(sorted(), QStringList({"KL7XX/P"}));

        // Lo stato della conferma, per colorare la riga.
        m.clearFilters();
        auto qsl = [&m](const QString& call) {
            for (int r = 0; r < m.count(); ++r) {
                if (m.callAt(r) == call)
                    return m.data(m.index(r, 0), QsoTableModel::QslStateRole).toInt();
            }
            return -1;
        };
        QCOMPARE(qsl("KL7RA"), int(QsoTableModel::QslCardSent));
        QCOMPARE(qsl("KL7XX/P"), int(QsoTableModel::QslLotwConfirmed));
        QCOMPARE(qsl("IU8LMC"), int(QsoTableModel::QslOtherConfirmed));
        QCOMPARE(qsl("W1AW"), int(QsoTableModel::QslNone));
    }

    // Gli stessi filtri su piu' log insieme, in sola lettura: le righe dei due
    // log mescolate per data, e quanti per log.
    void searchCustomFieldAcrossLogs()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString first = dir.filePath("first.sqlite"), second = dir.filePath("second.sqlite");
        {
            LogDatabase db; QVERIFY(db.open(first));
            QVERIFY(db.insertQso({{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},
                                  {"BAND","20m"},{"MODE","CW"},{"APP_MY_ANTENNA","Dipole"}}, "fixture").id > 0);
            QVERIFY(db.insertQso({{"CALL","K1BBB"},{"QSO_DATE","20260101"},{"TIME_ON","1201"},
                                  {"BAND","20m"},{"MODE","CW"},{"APP_MY_ANTENNA","dipole"}}, "fixture").id > 0);
        }
        {
            LogDatabase db; QVERIFY(db.open(second));
            QVERIFY(db.insertQso({{"CALL","K1CCC"},{"QSO_DATE","20260102"},{"TIME_ON","1200"},
                                  {"BAND","20m"},{"MODE","CW"},{"APP_MY_ANTENNA","Dipole"}}, "fixture").id > 0);
            QVERIFY(db.insertQso({{"CALL","K1DDD"},{"QSO_DATE","20260102"},{"TIME_ON","1201"},
                                  {"BAND","20m"},{"MODE","CW"}}, "fixture").id > 0);
            QSqlQuery malformed(db.connection());
            QVERIFY(malformed.exec("UPDATE qso SET adif_extra='{bad' WHERE call='K1DDD'"));
        }
        LogDatabase db; QVERIFY(db.open(first));
        QsoTableModel model(&db);
        model.setFieldFilter("custom:APP_MY_ANTENNA", "Dipole");
        QVariantList rows, perLog;
        model.searchLogsNow({QVariantMap{{"name","First"},{"path",first}},
                             QVariantMap{{"name","Second"},{"path",second}}}, &rows, &perLog);
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows.at(0).toMap().value("call").toString(), QString("K1CCC"));
        QCOMPARE(rows.at(1).toMap().value("call").toString(), QString("K1AAA"));
        QCOMPARE(perLog.size(), 2);
        for (const auto& entry : perLog) {
            QVERIFY(entry.toMap().value("error").toString().isEmpty());
            QCOMPARE(entry.toMap().value("count").toInt(), 1);
        }
        QCOMPARE(db.qsoCount(), qint64(2));
    }

    void searchAcrossLogsLimitIsAccurate()
    {
        QTemporaryDir dir;
        LogDatabase db;
        const QString path = dir.filePath("log.sqlite");
        QVERIFY(db.open(path));
        QVERIFY(db.connection().transaction());
        for (int i = 0; i < QsoTableModel::kSearchLimit; ++i)
            QVERIFY(db.insertQso({{"CALL", QStringLiteral("K1%1").arg(i)}, {"QSO_DATE", "20260901"},
                                  {"TIME_ON", "1200"}, {"BAND", "20m"}, {"MODE", "CW"}}, "test").id > 0);
        QVERIFY(db.connection().commit());
        QsoTableModel model(&db);
        const QVariantList logs{QVariantMap{{"name", "Log"}, {"path", path}}};
        QVariantList rows, perLog;
        model.searchLogsNow(logs, &rows, &perLog);
        QCOMPARE(rows.size(), QsoTableModel::kSearchLimit);
        QVERIFY(!perLog.at(0).toMap().value("truncated").toBool());
        QVERIFY(db.insertQso({{"CALL", "K1EXTRA"}, {"QSO_DATE", "20260902"}, {"TIME_ON", "1200"},
                              {"BAND", "20m"}, {"MODE", "CW"}}, "test").id > 0);
        rows.clear(); perLog.clear();
        model.searchLogsNow(logs, &rows, &perLog);
        QCOMPARE(rows.size(), QsoTableModel::kSearchLimit);
        QVERIFY(perLog.at(0).toMap().value("truncated").toBool());
        QCOMPARE(rows.first().toMap().value("call").toString(), QString("K1EXTRA"));
    }

    void searchAcrossLogsLatestRequest()
    {
        QTemporaryDir dir;
        LogDatabase db;
        const QString path = dir.filePath("log.sqlite");
        QVERIFY(db.open(path));
        db.insertQso({{"CALL", "K1AAA"}, {"QSO_DATE", "20260901"}, {"TIME_ON", "1200"}, {"BAND", "20m"}, {"MODE", "CW"}, {"DXCC", "291"}}, "import");
        db.insertQso({{"CALL", "JA1AAA"}, {"QSO_DATE", "20260901"}, {"TIME_ON", "1200"}, {"BAND", "20m"}, {"MODE", "CW"}, {"DXCC", "339"}}, "import");
        QsoTableModel model(&db);
        QSignalSpy spy(&model, &QsoTableModel::logsSearched);
        const QVariantList logs{QVariantMap{{"name", "Log"}, {"path", path}}};
        model.setDxccFilter(291);
        model.searchLogs(logs);
        model.setDxccFilter(339);
        model.searchLogs(logs);
        QTRY_VERIFY_WITH_TIMEOUT(!spy.isEmpty(), 10000);
        QTest::qWait(300);
        QCOMPARE(spy.size(), 1);
        const QVariantList rows = spy.at(0).at(0).toList();
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.at(0).toMap().value("call").toString(), QString("JA1AAA"));
    }

    void searchAcrossLogs()
    {
        QTemporaryDir dir;
        const QString a = dir.filePath("casa.sqlite");
        const QString b = dir.filePath("contest.sqlite");
        {
            LogDatabase db;
            QVERIFY(db.open(a));
            db.insertQso({{"CALL", "KL7RA"}, {"QSO_DATE", "20260901"}, {"TIME_ON", "1200"}, {"BAND", "20m"},
                          {"MODE", "CW"}, {"DXCC", "6"}, {"LOTW_QSL_RCVD", "Y"}}, "import");
            db.insertQso({{"CALL", "JA1XX"}, {"QSO_DATE", "20260902"}, {"TIME_ON", "1200"}, {"BAND", "20m"},
                          {"MODE", "FT8"}, {"DXCC", "339"}}, "import");
        }
        {
            LogDatabase db;
            QVERIFY(db.open(b));
            db.insertQso({{"CALL", "KL7XX"}, {"QSO_DATE", "20260905"}, {"TIME_ON", "0800"}, {"BAND", "15m"},
                          {"MODE", "SSB"}, {"DXCC", "6"}}, "import");
        }
        LogDatabase db;
        QVERIFY(db.open(a));
        QsoTableModel m(&db);
        m.setDxccFilter(6);
        QCOMPARE(m.count(), 1);

        QVariantList rows, perLog;
        m.searchLogsNow({QVariantMap{{"name", "Casa"}, {"path", a}}, QVariantMap{{"name", "Contest"}, {"path", b}},
                         QVariantMap{{"name", "Sparito"}, {"path", dir.filePath("manca.sqlite")}}},
                        &rows, &perLog);
        QCOMPARE(rows.size(), 2);
        // Il piu' recente prima, da qualunque log venga.
        QCOMPARE(rows.at(0).toMap().value("call").toString(), QString("KL7XX"));
        QCOMPARE(rows.at(0).toMap().value("log").toString(), QString("Contest"));
        QCOMPARE(rows.at(1).toMap().value("call").toString(), QString("KL7RA"));
        QCOMPARE(rows.at(1).toMap().value("qsl").toInt(), int(QsoTableModel::QslLotwConfirmed));
        QCOMPARE(perLog.size(), 3);
        QCOMPARE(perLog.at(0).toMap().value("count").toInt(), 1);
        QCOMPARE(perLog.at(1).toMap().value("count").toInt(), 1);
        // Un file che non c'e' lo dice, senza fermare gli altri.
        QVERIFY(!perLog.at(2).toMap().value("error").toString().isEmpty());
    }

    void callbookColumns()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        db.insertQso({{"CALL", "W1AW"}, {"QSO_DATE", "20260914"}, {"TIME_ON", "1200"}, {"BAND", "20m"},
                      {"MODE", "CW"}, {"QTH", "Newington"}, {"COUNTRY", "United States"}, {"STATE", "CT"},
                      {"CNTY", "CT,Hartford"}, {"CQZ", "5"}, {"ITUZ", "8"}, {"IOTA", "NA-001"}},
                     "import");
        QsoTableModel m(&db);
        QCOMPARE(m.count(), 1);

        auto column = [&m](const QString& key) {
            for (int c = 0; c < m.columns(); ++c) {
                if (m.columnKey(c) == key)
                    return c;
            }
            return -1;
        };
        QCOMPARE(m.valueAt(0, column("qth")), QString("Newington"));
        QCOMPARE(m.valueAt(0, column("country")), QString("United States"));
        QCOMPARE(m.valueAt(0, column("state")), QString("CT"));
        QCOMPARE(m.valueAt(0, column("county")), QString("CT,Hartford"));
        QCOMPARE(m.valueAt(0, column("cqz")), QString("5"));
        QCOMPARE(m.valueAt(0, column("ituz")), QString("8"));
        QCOMPARE(m.valueAt(0, column("iota")), QString("NA-001"));

        // Le zone a zero sono zone che non ci sono: casella vuota.
        db.insertQso({{"CALL", "IK0ABC"}, {"QSO_DATE", "20260915"}, {"TIME_ON", "1200"}, {"BAND", "40m"},
                      {"MODE", "SSB"}},
                     "import");
        QsoTableModel bare(&db);
        QCOMPARE(bare.valueAt(bare.rowForId(2), column("cqz")), QString());
        QCOMPARE(bare.valueAt(bare.rowForId(2), column("qth")), QString());
    }

    void columnsChosenAndOrdered()
    {
        // Le colonne si scelgono e si mettono nell'ordine che si vuole, anche
        // campi ADIF che il log non ha come colonna (sono nei campi in piu') e
        // campi di altri programmi, per nome.
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        db.insertQso({{"CALL", "M9PAB"}, {"QSO_DATE", "20260923"}, {"TIME_ON", "071917"}, {"TIME_OFF", "072230"},
                      {"BAND", "20m"}, {"MODE", "SSB"}, {"COMMENT", "7267"}, {"QSL_VIA", "BURO"},
                      {"OPERATOR", "IK4IDF"}, {"FREQ_RX", "14.263"}, {"CONT", "EU"}, {"EQSL_QSL_RCVD", "Y"},
                      {"APP_LOGGER32_QSO_NUMBER", "123796"}},
                     "import");
        QsoTableModel m(&db);
        QCOMPARE(m.columnLayout(), QsoTableModel::defaultLayout());

        m.setColumnLayout({"comment", "call", "time_on", "time_off", "qsl_via", "operator", "freq_rx", "cont",
                           "eqsl_qsl_rcvd", "pfx", "x:APP_LOGGER32_QSO_NUMBER", "non_esiste"});
        // Quello che non si conosce non entra; il nominativo resta.
        QCOMPARE(m.columns(), 11);
        QCOMPARE(m.columnKey(0), QString("comment"));
        QCOMPARE(m.valueAt(0, 0), QString("7267"));
        QCOMPARE(m.valueAt(0, 1), QString("M9PAB"));
        QCOMPARE(m.valueAt(0, 2), QString("07:19"));
        QCOMPARE(m.valueAt(0, 3), QString("07:22"));
        QCOMPARE(m.valueAt(0, 4), QString("BURO"));
        QCOMPARE(m.valueAt(0, 5), QString("IK4IDF"));
        QCOMPARE(m.valueAt(0, 6), QString("14.263000"));
        QCOMPARE(m.valueAt(0, 7), QString("EU"));
        QCOMPARE(m.valueAt(0, 8), QString("Y"));
        QCOMPARE(m.valueAt(0, 9), QString("M9"));
        QCOMPARE(m.valueAt(0, 10), QString("123796"));
        QCOMPARE(m.columnTitle(10), QString("APP_LOGGER32_QSO_NUMBER"));
        QCOMPARE(m.data(m.index(0, 1)).toString(), QString("M9PAB"));
        // Per chiave si legge anche quello che non si vede.
        QCOMPARE(m.valueFor(0, "band"), QString("20m"));

        // Senza il nominativo non si resta: torna da solo.
        m.setColumnLayout({"band"});
        QCOMPARE(m.columnLayout(), QStringList({"call", "band"}));
    }

    // Un log grande si legge a pagine: in memoria gli id, i valori quando si
    // guardano. Dodicimila QSO sono sessanta pagine, piu' di quelle tenute:
    // scorrendo tutta la tabella le prime escono e si rileggono.
    void aBigLogIsReadInPages()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        QByteArray adif;
        const QDateTime start(QDate(2020, 1, 1), QTime(0, 0), QTimeZone::UTC);
        for (int i = 0; i < 12000; ++i) {
            const QDateTime on = start.addSecs(i * 60LL);
            const QByteArray call = "DL" + QByteArray::number(i).rightJustified(5, '0');
            adif += "<CALL:" + QByteArray::number(call.size()) + ">" + call + "<QSO_DATE:8>"
                    + on.toString("yyyyMMdd").toLatin1() + "<TIME_ON:4>" + on.toString("HHmm").toLatin1()
                    + "<BAND:3>20m<MODE:3>FT8<EOR>";
        }
        QCOMPARE(db.importAdif(adif).inserted, 12000);

        QsoTableModel m(&db);
        QCOMPARE(m.count(), 12000);
        // Dal piu' recente: l'ultimo nominativo in cima, il primo in fondo.
        QCOMPARE(m.callAt(0), QString("DL11999"));
        QCOMPARE(m.callAt(11999), QString("DL00000"));
        // Tutta la tabella, in ordine, pagina dopo pagina.
        for (int r = 0; r < m.count(); r += 37)
            QCOMPARE(m.callAt(r), QStringLiteral("DL%1").arg(11999 - r, 5, 10, QLatin1Char('0')));
        // E di nuovo in cima, dopo che le prime pagine sono uscite.
        QCOMPARE(m.data(m.index(1, 1)).toString(), QString("DL11998"));

        // L'ordine lo fa SQLite, anche fra una pagina e l'altra.
        m.sortBy("call");
        QCOMPARE(m.callAt(0), QString("DL00000"));
        QCOMPARE(m.callAt(5000), QString("DL05000"));
        m.setSort("utc", false);

        // Un QSO nuovo va in cima ed e' l'unico evidenziato; la riga di prima si
        // trova ancora.
        const InsertResult r = db.insertQso({{"CALL", "ZZ9ZZ"}, {"QSO_DATE", "20260101"}, {"TIME_ON", "1200"},
                                             {"BAND", "20m"}, {"MODE", "FT8"}}, "manual");
        QCOMPARE(r.status, InsertResult::Status::Inserted);
        m.insertQso(r.id);
        QCOMPARE(m.count(), 12001);
        QCOMPARE(m.callAt(0), QString("ZZ9ZZ"));
        QVERIFY(m.data(m.index(0, 0), QsoTableModel::IsNewRole).toBool());
        QVERIFY(!m.data(m.index(1, 0), QsoTableModel::IsNewRole).toBool());
        QCOMPARE(m.callAt(1), QString("DL11999"));
        QCOMPARE(m.rowForId(r.id), 0);
        // Uno scritto a mano con l'ora di prima va al suo posto.
        const InsertResult old = db.insertQso({{"CALL", "OLD1"}, {"QSO_DATE", "20200101"}, {"TIME_ON", "0030"},
                                               {"BAND", "20m"}, {"MODE", "CW"}}, "manual");
        m.insertQso(old.id);
        QCOMPARE(m.callAt(m.rowForId(old.id)), QString("OLD1"));
        QCOMPARE(m.callAt(m.rowForId(old.id) + 1), QString("DL00030"));
        QVERIFY(!m.data(m.index(0, 0), QsoTableModel::IsNewRole).toBool());
        // I filtri anche.
        m.setFilterText("DL0001");
        QCOMPARE(m.count(), 10);
        QCOMPARE(m.callAt(0), QString("DL00019"));
    }
};

QTEST_GUILESS_MAIN(TestQsoModel)
#include "tst_qsomodel.moc"
