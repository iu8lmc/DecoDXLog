// Database: schema, inserimento, duplicati e import/export senza perdite.
#include "core/LogDatabase.h"
#include "core/ContestNetInventory.h"
#include "core/ContestNetReconcile.h"
#include "core/Maidenhead.h"

#include <QCoreApplication>
#include <QDir>
#include <QCryptographicHash>
#include <QDataStream>
#include <QElapsedTimer>
#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QSqlDatabase>
#include <QSqlError>
#include <QUrl>

#include <QSqlQuery>
#include <QJsonObject>
#include <QJsonDocument>
#include <QLockFile>
#include <QSqlDriver>
#include <QLibrary>
#include <cstring>
#include <QTemporaryDir>
#include <QThread>
#include <QTest>
#include <atomic>
#include <thread>
#include <limits>

using namespace decolog::core;

namespace {

// La versione dello schema, che sta in db/schema.sql. Sta qui una volta sola:
// chi aggiunge una colonna cambia il file, l'ultimo passo di migrate() e questo
// numero, e non va a caccia di tre QCOMPARE sparsi.
constexpr int kSchemaVersion = 38;

// Confronto semantico: i numeri come numeri (14.074 == 14.074000), le ore a
// quattro cifre come le stesse ore con i secondi a zero.
QString canonical(const QString& name, const QString& value)
{
    static const QStringList numeric{"FREQ", "FREQ_RX", "TX_PWR", "DXCC", "CQZ", "ITUZ"};
    if (numeric.contains(name)) {
        bool ok = false;
        const double v = value.toDouble(&ok);
        if (ok)
            return QString::number(v, 'f', 6);
    }
    if ((name == "TIME_ON" || name == "TIME_OFF") && value.size() == 4)
        return value + "00";
    if (name == "BAND" || name == "BAND_RX")
        return value.toLower();
    if (name == "CALL" || name == "MODE" || name == "SUBMODE")
        return value.toUpper();
    return value;
}

QMap<QString, QString> fieldMap(const AdifRecord& r)
{
    QMap<QString, QString> m;
    for (const auto& f : r.fields())
        m.insert(f.name, canonical(f.name, f.value));
    return m;
}

} // namespace

class TestDatabase : public QObject {
    Q_OBJECT

private slots:
    void extensionEventJournalIsAtomicAndClassifiesQsoChanges()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("events.sqlite")));
        QSqlQuery q(db.connection()); QVERIFY2(q.exec("SELECT COUNT(*) FROM extension_qso_event"), qPrintable(q.lastError().text()));
        QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),0);
        const auto inserted = db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture");
        QVERIFY(inserted.id>0);
        const QString id=QString::number(inserted.id);
        QVERIFY(q.exec("SELECT kind FROM extension_qso_event ORDER BY sequence")); QVERIFY(q.next()); QCOMPARE(q.value(0).toString(),QString("added"));
        QVERIFY(db.connection().transaction());
        QVERIFY(q.exec("UPDATE qso SET revision=revision+1 WHERE id="+id));
        QVERIFY(db.connection().rollback());
        QVERIFY(q.exec("SELECT COUNT(*) FROM extension_qso_event")); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),1);
        QVERIFY(q.exec("UPDATE qso SET revision=revision+1 WHERE id="+id));
        QVERIFY(q.exec("INSERT INTO qsl_status(qso_id,service,rcvd) VALUES("+id+",'lotw','N')"));
        QVERIFY(q.exec("UPDATE qsl_status SET rcvd='Y' WHERE qso_id="+id+" AND service='lotw'"));
        QVERIFY(q.exec("UPDATE qsl_status SET rcvd='Y' WHERE qso_id="+id+" AND service='lotw'"));
        QVERIFY(q.exec("UPDATE qso SET deleted=1,revision=revision+1 WHERE id="+id));
        QVERIFY(q.exec("SELECT kind,service FROM extension_qso_event ORDER BY sequence"));
        QStringList kinds, services; while(q.next()) { kinds << q.value(0).toString(); services << q.value(1).toString(); }
        QCOMPARE(kinds,QStringList({"added","updated","confirmed","deleted"}));
        QCOMPARE(services.at(2),QString("lotw"));
    }

    void extensionEventPagesAreReplayableAndLogBound()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("events.sqlite")));
        const QString identity=db.identity(); QVERIFY(!identity.isEmpty());
        for (const auto& call : {QStringLiteral("K1AAA"),QStringLiteral("K1BBB"),QStringLiteral("K1CCC")})
            QVERIFY(db.insertQso(AdifRecord{{"CALL",call},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0);
        const auto page=db.extensionEventsAfter(identity,0,2); QVERIFY(page.ok); QVERIFY(page.hasMore); QCOMPARE(page.events.size(),2);
        QCOMPARE(page.events.at(0).kind,QString("added")); QVERIFY(page.events.at(0).sequence<page.events.at(1).sequence);
        const auto repeat=db.extensionEventsAfter(identity,0,2); QVERIFY(repeat.ok); QCOMPARE(repeat.events.at(0).sequence,page.events.at(0).sequence); QCOMPARE(repeat.events.at(1).qsoUuid,page.events.at(1).qsoUuid);
        const auto next=db.extensionEventsAfter(identity,page.events.last().sequence,2); QVERIFY(next.ok); QVERIFY(!next.hasMore); QCOMPARE(next.events.size(),1);
        QVERIFY(!db.extensionEventsAfter(QStringLiteral("wrong-log"),0,2).ok);
        QVERIFY(!db.extensionEventsAfter(identity,-1,2).ok); QVERIFY(!db.extensionEventsAfter(identity,0,0).ok); QVERIFY(!db.extensionEventsAfter(identity,0,501).ok);
    }

    void extensionEventRetentionReportsGapsAndFutureCursors()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("retention.sqlite")));
        const QString identity=db.identity(); QSqlQuery q(db.connection());
        QVERIFY(q.exec("INSERT INTO extension_qso_event(sequence,qso_uuid,revision,kind,recorded_at) VALUES(1,'old',1,'added','2026-01-01T00:00:00Z')"));
        QVERIFY(q.exec("INSERT INTO extension_qso_event(sequence,qso_uuid,revision,kind,recorded_at) VALUES(100002,'new',1,'added','2026-01-01T00:00:00Z')"));
        const auto gap=db.extensionEventsAfter(identity,0,10); QVERIFY(!gap.ok); QVERIFY(gap.gap); QCOMPARE(gap.prunedThrough,qint64(1));
        const auto page=db.extensionEventsAfter(identity,1,10); QVERIFY(page.ok); QCOMPARE(page.events.size(),1); QCOMPARE(page.events.first().sequence,qint64(100002));
        const auto ahead=db.extensionEventsAfter(identity,100003,10); QVERIFY(!ahead.ok); QVERIFY(ahead.cursorAhead); QCOMPARE(ahead.highWatermark,qint64(100002));
        QVERIFY(db.connection().transaction());
        QVERIFY(q.exec("INSERT INTO extension_qso_event(sequence,qso_uuid,revision,kind,recorded_at) VALUES(200003,'rollback',1,'added','2026-01-01T00:00:00Z')"));
        QVERIFY(db.connection().rollback());
        const auto again=db.extensionEventsAfter(identity,1,10); QVERIFY(again.ok); QCOMPARE(again.events.first().sequence,qint64(100002));
    }

    void extensionEventRetentionBoundsRealHistory()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("bounded.sqlite"))); QSqlQuery q(db.connection());
        QVERIFY(db.connection().transaction());
        QVERIFY2(q.exec("WITH RECURSIVE n(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM n WHERE i<100005) INSERT INTO extension_qso_event(qso_uuid,revision,kind,recorded_at) SELECT 'fixture',1,'added','2026-01-01T00:00:00Z' FROM n"),qPrintable(q.lastError().text()));
        QVERIFY(db.connection().commit());
        QVERIFY(q.exec("SELECT COUNT(*),MIN(sequence),MAX(sequence) FROM extension_qso_event")); QVERIFY(q.next());
        QCOMPARE(q.value(0).toInt(),100000); QCOMPARE(q.value(1).toLongLong(),qint64(6)); QCOMPARE(q.value(2).toLongLong(),qint64(100005));
        const auto gap=db.extensionEventsAfter(db.identity(),0,1); QVERIFY(gap.gap); QCOMPARE(gap.prunedThrough,qint64(5));
        const auto first=db.extensionEventsAfter(db.identity(),5,1); QVERIFY(first.ok); QCOMPARE(first.events.first().sequence,qint64(6));
    }

    void extensionEventRetentionMigrationPreservesCursorBoundary()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("schema35.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); QSqlQuery q(db.connection());
          QVERIFY(q.exec("DROP TRIGGER extension_qso_event_retention")); QVERIFY(q.exec("DROP TABLE extension_qso_event_state"));
          QVERIFY(q.exec("DELETE FROM schema_version WHERE version>=36"));
          QVERIFY(q.exec("INSERT INTO extension_qso_event(sequence,qso_uuid,revision,kind,recorded_at) VALUES(1,'old',1,'added','2026-01-01T00:00:00Z')"));
          QVERIFY(q.exec("INSERT INTO extension_qso_event(sequence,qso_uuid,revision,kind,recorded_at) VALUES(100002,'new',1,'added','2026-01-01T00:00:00Z')")); }
        { LogDatabase db; QVERIFY(db.open(path)); QCOMPARE(db.schemaVersion(),kSchemaVersion);
          const auto gap=db.extensionEventsAfter(db.identity(),0,2); QVERIFY(gap.gap); QCOMPARE(gap.prunedThrough,qint64(1)); QCOMPARE(gap.highWatermark,qint64(100002));
          const auto page=db.extensionEventsAfter(db.identity(),1,2); QVERIFY(page.ok); QCOMPARE(page.events.size(),1); QCOMPARE(page.events.first().qsoUuid,QStringLiteral("new")); }
    }

    void extensionEventInsertBenchmark()
    {
        if (!qEnvironmentVariableIsSet("DECOLOG_BENCH_EXTENSION_EVENTS")) QSKIP("opt-in synthetic event benchmark");
        QTemporaryDir dir; QVERIFY(dir.isValid());
        for (int enabled=0; enabled<2; ++enabled) {
            LogDatabase db; const QString path=dir.filePath(QString::number(enabled)+".sqlite"); QVERIFY(db.open(path)); QSqlQuery q(db.connection());
            if (!enabled) QVERIFY(q.exec("DROP TRIGGER extension_qso_insert"));
            QVERIFY(db.connection().transaction());
            QVERIFY(q.prepare("INSERT INTO qso(uuid,call,qso_datetime_on,band,mode,created_at,updated_at) VALUES(?,?,'2026-01-01T12:00:00Z','20m','CW','2026-01-01T12:00:00Z','2026-01-01T12:00:00Z')"));
            QElapsedTimer timer; timer.start();
            for (int i=0;i<10000;++i) { q.bindValue(0,QStringLiteral("event-%1").arg(i)); q.bindValue(1,QStringLiteral("K%1AAA").arg(i)); QVERIFY2(q.exec(),qPrintable(q.lastError().text())); }
            QVERIFY(db.connection().commit()); const auto elapsed=timer.elapsed();
            QVERIFY(q.exec("SELECT COUNT(*) FROM extension_qso_event")); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),enabled ? 10000 : 0);
            QCOMPARE(db.qsoCount(),qint64(10000));
            qInfo().noquote() << "EVENT_BENCH enabled=" << enabled << "count=10000 insert_commit_ms=" << elapsed;
        }
    }

    void extensionEventMigrationPreservesExistingQsos()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("legacy.sqlite");
        { LogDatabase db; QVERIFY(db.open(path));
          QVERIFY(db.insertQso(AdifRecord{{"CALL","K1OLD"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0);
          QSqlQuery q(db.connection());
          for (const QString& name : {QStringLiteral("extension_qso_insert"),QStringLiteral("extension_qso_update"),QStringLiteral("extension_qso_delete"),QStringLiteral("extension_qsl_insert"),QStringLiteral("extension_qsl_update")})
              QVERIFY2(q.exec("DROP TRIGGER " + name),qPrintable(q.lastError().text()));
          QVERIFY(q.exec("DROP TABLE extension_qso_event")); QVERIFY(q.exec("DROP TABLE extension_qso_event_state")); QVERIFY(q.exec("DELETE FROM schema_version WHERE version>=35")); }
        { LogDatabase db; QVERIFY(db.open(path)); QCOMPARE(db.schemaVersion(),kSchemaVersion); QCOMPARE(db.qsoCount(),qint64(1));
          QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT COUNT(*) FROM extension_qso_event")); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),0); }
    }

    void logSessionTokenRejectsReopenAndReplacement()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("first.sqlite");
        const QString other=dir.filePath("other.sqlite"); { LogDatabase second; QVERIFY(second.open(other)); }
        LogDatabase db; QVERIFY(db.open(path)); const auto token=db.sessionToken(); QVERIFY(token.has_value()); QVERIFY(db.matchesSessionToken(*token));
        QVERIFY(db.open(path)); QVERIFY(!db.matchesSessionToken(*token)); const auto reopened=db.sessionToken(); QVERIFY(reopened.has_value());
        if (!QFile::rename(path,dir.filePath("original.sqlite")))
            QSKIP("Platform does not allow replacing an open SQLite file");
        QVERIFY(QFile::rename(other,path));
        QVERIFY(!db.matchesSessionToken(*reopened)); QVERIFY(!db.sessionToken().has_value());
    }
    void contestNetReconcileReportsDifferencesWithoutOverwriting()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString leftPath=dir.filePath("left.sqlite"), rightPath=dir.filePath("right.sqlite");
        LogDatabase left,right; QVERIFY(left.open(leftPath)); QVERIFY(right.open(rightPath));
        auto add=[](LogDatabase& db,const QString& uuid,const QString& call,const QString& name) {
            AdifRecord record{{"CALL",call},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"NAME",name}};
            const auto r=db.insertQso(record,"fixture",{},false,0,false); if (r.id>0 && db.adoptUuid(r.id,uuid)) return r.id; return qint64(0);
        };
        const auto leftB=add(left,"b","K1BBB","Local"), leftA=add(left,"a","K1AAA","Same"), leftC=add(left,"c","K1CCC","Same"), leftD=add(left,"d","K1DDD","Local only"), leftF=add(left,"f","K1FFF","Same");
        const auto rightF=add(right,"f","K1FFF","Same"), rightC=add(right,"c","K1CCC","Same"), rightB=add(right,"b","K1BBB","Remote"), rightE=add(right,"e","K1EEE","Remote only"), rightA=add(right,"a","K1AAA","Same");
        QVERIFY(leftA>0 && leftB>0 && leftC>0 && leftD>0 && leftF>0 && rightA>0 && rightB>0 && rightC>0 && rightE>0 && rightF>0);
        QVERIFY(left.softDeleteQso(leftC)); QVERIFY(right.markSynced(rightF,4));
        ContestNetReconcile comparison; QVERIFY2(comparison.begin(leftPath,rightPath),qPrintable(comparison.error()));
        QVERIFY(!comparison.next(0).ok); QVERIFY(!comparison.next(501).ok);
        const auto leftWatermark=comparison.localWatermark(), rightWatermark=comparison.remoteWatermark();
        auto changed=*left.record(leftA); changed.set("NAME","After snapshot"); QVERIFY(left.updateQso(leftA,changed).status==InsertResult::Status::Inserted);
        QMap<QString,ContestNetDifference::Kind> found; QStringList order; bool more=true;
        while (more) { const auto page=comparison.next(2); QVERIFY2(page.ok,qPrintable(page.error)); QVERIFY(page.rows.size()<=2);
            for (const auto& row:page.rows) { order << row.uuid; found.insert(row.uuid,row.kind); } more=page.hasMore; }
        QCOMPARE(order,QStringList({"a","b","c","d","e","f"}));
        QCOMPARE(found.value("a"),ContestNetDifference::Kind::MatchingFingerprint); QCOMPARE(found.value("b"),ContestNetDifference::Kind::ContentConflict);
        QCOMPARE(found.value("c"),ContestNetDifference::Kind::DeletionConflict); QCOMPARE(found.value("d"),ContestNetDifference::Kind::LocalOnly);
        QCOMPARE(found.value("e"),ContestNetDifference::Kind::RemoteOnly); QCOMPARE(found.value("f"),ContestNetDifference::Kind::RevisionDifference);
        QVERIFY(!left.contestNetChangesAfter(leftWatermark,10).changes.isEmpty()); QVERIFY(right.contestNetChangesAfter(rightWatermark,10).changes.isEmpty());
        QCOMPARE(left.record(leftB)->value("NAME"),QString("Local")); QCOMPARE(right.record(rightB)->value("NAME"),QString("Remote"));
        comparison.close(); QVERIFY(!comparison.next(1).ok);
    }
    void contestNetReconcileUsesSqliteBinaryUuidOrder()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto l=dir.filePath("l.sqlite"),r=dir.filePath("r.sqlite"); LogDatabase left,right; QVERIFY(left.open(l)); QVERIFY(right.open(r));
        const QString bmp=QString::fromUtf8("\xEE\x80\x80"), supplementary=QString::fromUtf8("\xF0\x90\x80\x80");
        auto add=[](LogDatabase& db,const QString& uuid,const QString& call) { const auto qso=db.insertQso(AdifRecord{{"CALL",call},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture",{},false,0,false); return qso.id>0 && db.adoptUuid(qso.id,uuid); };
        QVERIFY(add(left,supplementary,"K1AAA")); QVERIFY(add(left,bmp,"K1BBB")); QVERIFY(add(right,bmp,"K1BBB")); QVERIFY(add(right,supplementary,"K1AAA"));
        ContestNetReconcile comparison; QVERIFY(comparison.begin(l,r)); const auto one=comparison.next(1),two=comparison.next(1);
        QVERIFY(one.ok && two.ok); QCOMPARE(one.rows.size(),1); QCOMPARE(two.rows.size(),1); QCOMPARE(one.rows.first().uuid,bmp); QCOMPARE(two.rows.first().uuid,supplementary);
        QCOMPARE(one.rows.first().kind,ContestNetDifference::Kind::MatchingFingerprint); QCOMPARE(two.rows.first().kind,ContestNetDifference::Kind::MatchingFingerprint); QVERIFY(!two.hasMore);
    }
    void contestNetReconcileRejectsReplacementWhileRowsBuffered()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("left.sqlite"), clone=dir.filePath("clone.sqlite"), remote=dir.filePath("right.sqlite");
        LogDatabase left,right; QVERIFY(left.open(path)); QVERIFY(right.open(remote));
        for (const auto& call : {QStringLiteral("K1AAA"),QStringLiteral("K1BBB")}) QVERIFY(left.insertQso(AdifRecord{{"CALL",call},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture",{},false,0,false).id>0);
        QSqlQuery q(left.connection()); q.prepare("VACUUM INTO ?"); q.addBindValue(clone); QVERIFY2(q.exec(),qPrintable(q.lastError().text())); q.finish();
        ContestNetReconcile comparison; QVERIFY(comparison.begin(path,remote)); const auto first=comparison.next(1); QVERIFY(first.ok); QVERIFY(first.hasMore);
        if (!QFile::rename(path,path+".original")) QSKIP("Platform does not allow replacing an open SQLite file");
        QVERIFY(QFile::rename(clone,path)); const auto second=comparison.next(1); QVERIFY(!second.ok); QVERIFY(second.rows.isEmpty()); QVERIFY(second.error.contains("changed"));
    }
    void contestNetReconcileRejectsOversizedSourceWithoutPartialResults()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto l=dir.filePath("l.sqlite"), r=dir.filePath("r.sqlite"); LogDatabase left,right; QVERIFY(left.open(l)); QVERIFY(right.open(r));
        QVERIFY(left.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"COMMENT",QString(1024,'x')}},"fixture").id>0);
        ContestNetReconcile comparison; QVERIFY(comparison.begin(l,r,100)); const auto page=comparison.next(10);
        QVERIFY(!page.ok); QVERIFY(page.rows.isEmpty()); QVERIFY(page.error.contains("budget")); QVERIFY(!comparison.next(10).ok);
        QCOMPARE(left.qsoCount(),1); QCOMPARE(right.qsoCount(),0);
    }
    void contestNetReconcileBoundsFieldPreviewsWithoutSplittingUnicode()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto l=dir.filePath("left.sqlite"),r=dir.filePath("right.sqlite"); LogDatabase left,right; QVERIFY(left.open(l)); QVERIFY(right.open(r));
        AdifRecord a{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}}, b=a;
        const QString longValue=QString(255,'x')+QString::fromUtf8("😀tail");
        for (int i=0;i<40;++i) a.set(QString("APP_TEST_%1").arg(i,2,10,QChar('0')),longValue);
        a.set(QString("APP_A")+QString(300,'Z'),longValue);
        const auto qa=left.insertQso(a,"fixture"),qb=right.insertQso(b,"fixture"); QVERIFY(qa.id>0 && qb.id>0); QVERIFY(left.adoptUuid(qa.id,"same")); QVERIFY(right.adoptUuid(qb.id,"same"));
        ContestNetReconcile comparison; QVERIFY(comparison.begin(l,r)); const auto page=comparison.next(10); QVERIFY(page.ok); QCOMPARE(page.rows.size(),1);
        const auto row=page.rows.first(); QCOMPARE(row.kind,ContestNetDifference::Kind::ContentConflict); QCOMPARE(row.fields.size(),32); QCOMPARE(row.fieldsOmitted,9); QVERIFY(row.fields.first().nameTruncated); QCOMPARE(row.fields.first().name.size(),256);
        for (const auto& field:row.fields) { QVERIFY(field.localPresent); QVERIFY(!field.remotePresent); QVERIFY(field.localTruncated); QVERIFY(!field.remoteTruncated); QCOMPARE(field.localValue.size(),255); QVERIFY(!field.localValue.at(field.localValue.size()-1).isHighSurrogate()); }
        QCOMPARE(left.record(qa.id)->value("APP_TEST_00"),longValue);
    }
    void contestNetReconcileThousandRowTiming()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("source.sqlite"), copy=dir.filePath("copy.sqlite"); LogDatabase db; QVERIFY(db.open(path));
        QSqlQuery q(db.connection()); QVERIFY(q.exec("BEGIN IMMEDIATE"));
        for (int i=0;i<1000;++i) {
            AdifRecord row{{"CALL",QString("K%1TEST").arg(i)},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
            QVERIFY(db.insertQso(row,"fixture",{},true,0,false).status==InsertResult::Status::Inserted);
        }
        QVERIFY(q.exec("COMMIT")); q.prepare("VACUUM INTO ?"); q.addBindValue(copy); QVERIFY2(q.exec(),qPrintable(q.lastError().text())); q.finish();
        ContestNetReconcile comparison; QElapsedTimer timer; timer.start(); QVERIFY(comparison.begin(path,copy)); int count=0; bool more=true;
        while (more) { const auto page=comparison.next(100); QVERIFY2(page.ok,qPrintable(page.error)); for (const auto& row:page.rows) { QCOMPARE(row.kind,ContestNetDifference::Kind::MatchingFingerprint); ++count; } more=page.hasMore; }
        const auto elapsed=timer.elapsed(); QCOMPARE(count,1000); comparison.close();
        { LogDatabase other; QVERIFY(other.open(copy)); QSqlQuery changed(other.connection()); QVERIFY(changed.exec("UPDATE qso SET name='Changed'")); }
        timer.restart(); QVERIFY(comparison.begin(path,copy)); count=0; more=true;
        while (more) { const auto page=comparison.next(100); QVERIFY2(page.ok,qPrintable(page.error)); for (const auto& row:page.rows) { QCOMPARE(row.kind,ContestNetDifference::Kind::ContentConflict); QVERIFY(!row.fields.isEmpty()); ++count; } more=page.hasMore; }
        const auto conflictMs=timer.elapsed(); QCOMPARE(count,1000); qInfo("Compare 1000 synthetic QSO: matching=%lld ms content conflicts=%lld ms",elapsed,conflictMs);
    }
    void contestNetInventoryReturnsBoundedRoundTripPayloads()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("payload.sqlite"); LogDatabase db; QVERIFY(db.open(path));
        auto make=[](const QString& call,const QString& comment) { return AdifRecord{{"CALL",call},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"COMMENT",comment}}; };
        const auto a=db.insertQso(make("K1AAA",QString::fromUtf8("Città 😀 <tag>")),"fixture"), b=db.insertQso(make("K1BBB",QString(400,'x')),"fixture"); QVERIFY(a.id>0 && b.id>0);
        QslState qsl; qsl.service="lotw"; qsl.sent="Y"; QVERIFY(db.setQslState(a.id,qsl));
        const auto firstRecord=*db.record(a.id), secondRecord=*db.record(b.id);
        const auto aBytes=adif::writeRecord(firstRecord).toUtf8(), bBytes=adif::writeRecord(secondRecord).toUtf8();
        ContestNetInventory inventory; QVERIFY(inventory.begin(path)); QVERIFY(!inventory.next(20,0).ok); QVERIFY(!inventory.next(20,16*1024*1024+1).ok); QVERIFY(!inventory.next(20,1).ok);
        qsl.sent="N"; QVERIFY(db.setQslState(a.id,qsl));
        const auto first=inventory.next(20,aBytes.size()+bBytes.size()-1); QVERIFY2(first.ok,qPrintable(first.error)); QCOMPARE(first.rows.size(),1); QVERIFY(first.hasMore);
        QCOMPARE(first.rows.first().id,a.id); QCOMPARE(first.rows.first().adifPayload,aBytes);
        const auto parsed=adif::parse(first.rows.first().adifPayload); QCOMPARE(parsed.records.size(),1); QCOMPARE(parsed.records.first().value("COMMENT"),QString::fromUtf8("Città 😀 <tag>"));
        QCOMPARE(ContestNetInventory::fingerprint(parsed.records.first()),first.rows.first().contentHash);
        QCOMPARE(parsed.records.first().value("LOTW_QSL_SENT"),QString("Y"));
        const auto second=inventory.next(20,1024*1024); QVERIFY(second.ok); QCOMPARE(second.rows.size(),1); QVERIFY(!second.hasMore); QCOMPARE(second.rows.first().id,b.id); QCOMPARE(second.rows.first().adifPayload,bBytes);
    }
    void contestNetInventoryFindsOneRecordInPinnedSnapshot()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("lookup.sqlite"); LogDatabase db; QVERIFY(db.open(path));
        AdifRecord record{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"COMMENT",QString(900,'x')}};
        const auto a=db.insertQso(record,"fixture"); QVERIFY(a.id>0); record.set("CALL","K1BBB"); const auto b=db.insertQso(record,"fixture"); QVERIFY(b.id>0);
        const auto uuid=db.meta(b.id)->uuid; ContestNetInventory inventory; QVERIFY(inventory.begin(path));
        const auto first=inventory.next(1); QVERIFY(first.ok); QCOMPARE(first.rows.first().id,a.id);
        record.set("COMMENT","changed"); QVERIFY(db.updateQso(b.id,record).status==InsertResult::Status::Inserted);
        QVERIFY(!inventory.findUuid(uuid,1).ok); const auto found=inventory.findUuid(uuid,2048); QVERIFY2(found.ok,qPrintable(found.error)); QCOMPARE(found.rows.size(),1); QCOMPARE(found.rows.first().id,b.id);
        QCOMPARE(adif::parse(found.rows.first().adifPayload).records.first().value("COMMENT"),QString(900,'x'));
        const auto absent=inventory.findUuid("absent"); QVERIFY(absent.ok); QVERIFY(absent.rows.isEmpty());
        const auto second=inventory.next(1); QVERIFY(second.ok); QCOMPARE(second.rows.size(),1); QCOMPARE(second.rows.first().id,b.id);
        inventory.close(); QVERIFY(!inventory.findUuid(uuid).ok);
    }
    void contestNetInventoryRejectsNonRoundTrippablePayload()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("invalid-payload.sqlite"); LogDatabase db; QVERIFY(db.open(path));
        auto valid=AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
        QVERIFY(db.insertQso(valid,"fixture").id>0); valid.set("CALL","K1BBB"); valid.set("APP_BAD:NAME","opaque"); QVERIFY(db.insertQso(valid,"fixture").id>0);
        ContestNetInventory inventory; QVERIFY(inventory.begin(path)); const auto page=inventory.next(10); QVERIFY(!page.ok); QVERIFY(page.rows.isEmpty()); QVERIFY(page.error.contains("round-tripped"));
        QVERIFY(!inventory.next(10).ok);
    }
    void contestNetInventoryFingerprintBatchCost()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("fingerprint-bench.sqlite"); LogDatabase db; QVERIFY(db.open(path));
        QSqlQuery q(db.connection()); QVERIFY(q.exec("BEGIN IMMEDIATE"));
        for (int i=0;i<1000;++i) {
            AdifRecord record{{"CALL",QString("K%1TEST").arg(i)},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
            QVERIFY(db.insertQso(record,"fixture",{},true,0,false).status==InsertResult::Status::Inserted);
        }
        QVERIFY(q.exec("COMMIT")); QElapsedTimer timer; timer.start(); QVERIFY(q.exec("SELECT id,uuid,revision,deleted FROM qso ORDER BY id")); int baselineCount=0; while(q.next()) ++baselineCount; const auto baselineMs=timer.elapsed(); q.finish();
        ContestNetInventory inventory; timer.restart(); QVERIFY(inventory.begin(path)); int count=0; bool more=true;
        while (more) { const auto page=inventory.next(500); QVERIFY2(page.ok,qPrintable(page.error)); for (const auto& row:page.rows) { QCOMPARE(row.contentHash.size(),32); ++count; } more=page.hasMore; }
        const auto hashedMs=timer.elapsed(); QCOMPARE(baselineCount,1000); QCOMPARE(count,1000);
        qInfo("Inventory A/B 1000 synthetic QSO: metadata SQL=%lld ms snapshot with ADIF round-trip and SHA-256=%lld ms",baselineMs,hashedMs);
    }
    void contestNetInventoryFingerprintsContentNotFieldOrder()
    {
        const AdifRecord first{{"CALL","K1AAA"},{"COMMENT",QString::fromUtf8("Città ✨")},{"MODE","CW"}};
        const AdifRecord reordered{{"MODE","CW"},{"COMMENT",QString::fromUtf8("Città ✨")},{"CALL","K1AAA"}};
        auto changed=reordered; changed.set("COMMENT",QString::fromUtf8("Città diversa"));
        QCOMPARE(ContestNetInventory::fingerprint(first),ContestNetInventory::fingerprint(reordered));
        QCOMPARE(ContestNetInventory::fingerprint(first).toHex(),QByteArray("2a0d25b65dd247db2ab9297896c4c4127683249fd837fdcf406eb6feba6f4c64"));
        QVERIFY(ContestNetInventory::fingerprint(first)!=ContestNetInventory::fingerprint(changed)); QCOMPARE(ContestNetInventory::fingerprint(first).size(),32);
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("hash.sqlite"); LogDatabase db; QVERIFY(db.open(path));
        const auto result=db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"NAME","Alice"}},"fixture"); QVERIFY(result.id>0);
        ContestNetInventory firstSnapshot; QVERIFY(firstSnapshot.begin(path)); const auto firstPage=firstSnapshot.next(10); QVERIFY(firstPage.ok); QCOMPARE(firstPage.rows.size(),1);
        QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET name='Bob' WHERE id="+QString::number(result.id)));
        ContestNetInventory secondSnapshot; QVERIFY(secondSnapshot.begin(path)); const auto secondPage=secondSnapshot.next(10); QVERIFY(secondPage.ok); QCOMPARE(secondPage.rows.size(),1);
        QCOMPARE(firstPage.rows.first().uuid,secondPage.rows.first().uuid); QCOMPARE(firstPage.rows.first().revision,secondPage.rows.first().revision);
        QVERIFY(firstPage.rows.first().contentHash!=secondPage.rows.first().contentHash);
        QslState qsl; qsl.service="lotw"; qsl.sent="Y"; QVERIFY(db.setQslState(result.id,qsl));
        ContestNetInventory thirdSnapshot; QVERIFY(thirdSnapshot.begin(path)); const auto thirdPage=thirdSnapshot.next(10); QVERIFY(thirdPage.ok); QCOMPARE(thirdPage.rows.size(),1);
        QCOMPARE(secondPage.rows.first().revision,thirdPage.rows.first().revision); QVERIFY(secondPage.rows.first().contentHash!=thirdPage.rows.first().contentHash);
        QVERIFY(thirdSnapshot.journalWatermark()>secondSnapshot.journalWatermark());
        const auto qslChanges=db.contestNetChangesAfter(secondSnapshot.journalWatermark(),10); QVERIFY(qslChanges.ok); QCOMPARE(qslChanges.changes.size(),1);
        QCOMPARE(qslChanges.changes.first().qsoUuid,thirdPage.rows.first().uuid); QCOMPARE(qslChanges.changes.first().revision,thirdPage.rows.first().revision);
    }
    void contestNetJournalTracksQslChangesAndRollback()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("qsl.sqlite")));
        const auto qso=db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        auto first=db.contestNetChangesAfter(0,10); QVERIFY(first.ok); QCOMPARE(first.changes.size(),1); const auto watermark=first.changes.last().sequence;
        QSqlQuery q(db.connection()); QVERIFY(q.exec("BEGIN IMMEDIATE")); QslState state; state.service="lotw"; state.sent="Y"; QVERIFY(db.setQslState(qso.id,state)); QVERIFY(q.exec("ROLLBACK"));
        QVERIFY(db.contestNetChangesAfter(watermark,10).changes.isEmpty()); QVERIFY(db.setQslState(qso.id,state));
        auto inserted=db.contestNetChangesAfter(watermark,10); QVERIFY(inserted.ok); QCOMPARE(inserted.changes.size(),1); QCOMPARE(inserted.changes.first().qsoUuid,db.meta(qso.id)->uuid); QCOMPARE(inserted.changes.first().revision,1);
        auto cursor=inserted.changes.last().sequence;
        QVERIFY(q.exec("UPDATE qsl_status SET remote_id='local-id',last_error='diagnostic' WHERE service='lotw'")); QVERIFY(db.contestNetChangesAfter(cursor,10).changes.isEmpty());
        QVERIFY(q.exec("UPDATE qsl_status SET sent=sent WHERE service='lotw'")); QVERIFY(db.contestNetChangesAfter(cursor,10).changes.isEmpty());
        QVERIFY(q.exec("UPDATE qsl_status SET sent_date='20260102' WHERE service='lotw'")); auto changed=db.contestNetChangesAfter(cursor,10); QCOMPARE(changed.changes.size(),1); cursor=changed.changes.last().sequence;
        QVERIFY(q.exec("DELETE FROM qsl_status WHERE service='lotw'")); const auto removed=db.contestNetChangesAfter(cursor,10); QVERIFY(removed.ok); QCOMPARE(removed.changes.size(),1); QCOMPARE(removed.changes.first().qsoUuid,db.meta(qso.id)->uuid);
        const auto second=db.insertQso(AdifRecord{{"CALL","K1BBB"},{"QSO_DATE","20260101"},{"TIME_ON","1201"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(second.id>0); QVERIFY(db.setQslState(qso.id,state));
        const auto beforeMove=db.contestNetChangesAfter(0,20); QVERIFY(beforeMove.ok); cursor=beforeMove.changes.last().sequence;
        QVERIFY(q.exec("UPDATE qsl_status SET qso_id="+QString::number(second.id)+" WHERE qso_id="+QString::number(qso.id)));
        const auto moved=db.contestNetChangesAfter(cursor,10); QVERIFY(moved.ok); QCOMPARE(moved.changes.size(),2);
        const QSet<QString> affected{moved.changes.at(0).qsoUuid,moved.changes.at(1).qsoUuid};
        QCOMPARE(affected,QSet<QString>({db.meta(qso.id)->uuid,db.meta(second.id)->uuid}));
    }
    void contestNetQslJournalMigratesFrom28()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("legacy.sqlite"); qint64 qsoId=0; qint64 watermark=0;
        { LogDatabase db; QVERIFY(db.open(path)); const auto qso=db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0); qsoId=qso.id;
          QslState state; state.service="lotw"; state.sent="Y"; QVERIFY(db.setQslState(qsoId,state)); const auto before=db.contestNetChangesAfter(0,10); QVERIFY(before.ok); watermark=before.changes.last().sequence;
          QSqlQuery q(db.connection()); QVERIFY(q.exec("DROP TRIGGER contest_net_qsl_insert")); QVERIFY(q.exec("DROP TRIGGER contest_net_qsl_update")); QVERIFY(q.exec("DROP TRIGGER contest_net_qsl_delete")); QVERIFY(q.exec("DELETE FROM schema_version WHERE version>=29")); }
        { LogDatabase db; QVERIFY(db.open(path)); QCOMPARE(db.schemaVersion(),kSchemaVersion); QCOMPARE(db.qsoCount(),1); QVERIFY(db.contestNetChangesAfter(watermark,10).changes.isEmpty());
          QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qsl_status SET sent='N' WHERE qso_id="+QString::number(qsoId))); const auto after=db.contestNetChangesAfter(watermark,10); QVERIFY(after.ok); QCOMPARE(after.changes.size(),1); QCOMPARE(after.changes.first().qsoUuid,db.meta(qsoId)->uuid); }
    }
    void contestNetInventoryRejectsIncompleteQslJournalSchema()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("schema28.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); QSqlQuery q(db.connection()); QVERIFY(q.exec("DROP TRIGGER contest_net_qsl_insert")); QVERIFY(q.exec("DROP TRIGGER contest_net_qsl_update")); QVERIFY(q.exec("DROP TRIGGER contest_net_qsl_delete")); QVERIFY(q.exec("DELETE FROM schema_version WHERE version>=29")); }
        ContestNetInventory inventory; QVERIFY(!inventory.begin(path)); QVERIFY(inventory.error().contains("migration"));
        LogDatabase read; QVERIFY(read.openReadOnly(path)); QCOMPARE(read.schemaVersion(),28);
    }
    void contestNetInventoryRejectsUnreadableQslData()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("broken.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); QVERIFY(db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("PRAGMA foreign_keys=OFF")); QVERIFY(q.exec("DROP TABLE qsl_status")); }
        ContestNetInventory inventory; QVERIFY(inventory.begin(path)); const auto page=inventory.next(10); QVERIFY(!page.ok); QVERIFY(page.rows.isEmpty()); QVERIFY(!page.error.isEmpty());
    }
    void contestNetInventoryRejectsMalformedAdifExtra()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("bad-extra.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); const auto qso=db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra='{bad json' WHERE id="+QString::number(qso.id))); }
        ContestNetInventory inventory; QVERIFY(inventory.begin(path)); const auto page=inventory.next(10); QVERIFY(!page.ok); QVERIFY(page.rows.isEmpty()); QVERIFY(page.error.contains("ADIF"));
        { LogDatabase db; QVERIFY(db.open(path)); QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET adif_extra='{\"APP_VALUE\":42}'")); }
        QVERIFY(inventory.begin(path)); const auto nonString=inventory.next(10); QVERIFY(!nonString.ok); QVERIFY(nonString.rows.isEmpty()); QVERIFY(nonString.error.contains("ADIF"));
    }
    void contestNetInventoryPinsSnapshotAndJournalCursor()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("inventory.sqlite");
        LogDatabase writer; QVERIFY(writer.open(path));
        auto make=[&](const QString& call) { return AdifRecord{{"CALL",call},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}}; };
        const auto a=writer.insertQso(make("K1AAA"),"fixture"), b=writer.insertQso(make("K1BBB"),"fixture"), c=writer.insertQso(make("K1CCC"),"fixture"); QVERIFY(a.id>0 && b.id>0 && c.id>0); QVERIFY(writer.softDeleteQso(c.id));
        const auto bUuid=writer.meta(b.id)->uuid; const auto bHash=ContestNetInventory::fingerprint(*writer.record(b.id)); ContestNetInventory inventory; QVERIFY2(inventory.begin(path),qPrintable(inventory.error()));
        const auto watermark=inventory.journalWatermark(); QVERIFY(watermark>0); QCOMPARE(inventory.logIdentity(),writer.identity());
        QVERIFY(!inventory.fileIdentity().isEmpty()); QVERIFY(!inventory.next(0).ok); QVERIFY(!inventory.next(501).ok);
        auto first=inventory.next(1); QVERIFY(first.ok); QCOMPARE(first.rows.size(),1); QVERIFY(first.hasMore); QCOMPARE(first.rows.first().id,a.id);
        auto bEdited=*writer.record(b.id); bEdited.set("NAME","after snapshot"); QVERIFY(writer.updateQso(b.id,bEdited).status==InsertResult::Status::Inserted);
        QVERIFY(writer.softDeleteQso(a.id)); const auto d=writer.insertQso(make("K1DDD"),"fixture"); QVERIFY(d.id>0);
        QVERIFY(writer.adoptUuid(b.id,"cloud-adopted-uuid"));
        auto second=inventory.next(10); QVERIFY(second.ok); QCOMPARE(second.rows.size(),2); QVERIFY(!second.hasMore);
        QCOMPARE(second.rows.at(0).id,b.id); QCOMPARE(second.rows.at(0).uuid,bUuid); QCOMPARE(second.rows.at(0).revision,1); QVERIFY(!second.rows.at(0).deleted);
        QCOMPARE(second.rows.at(0).contentHash,bHash); QVERIFY(second.rows.at(0).contentHash!=ContestNetInventory::fingerprint(*writer.record(b.id)));
        QCOMPARE(second.rows.at(1).id,c.id); QVERIFY(second.rows.at(1).deleted);
        const auto later=writer.contestNetChangesAfter(watermark,10); QVERIFY(later.ok); QCOMPARE(later.changes.size(),4);
        QCOMPARE(later.changes.last().previousQsoUuid,bUuid); QCOMPARE(later.changes.last().qsoUuid,QString("cloud-adopted-uuid"));
        inventory.close(); QVERIFY(!inventory.next(10).ok);
    }
    void contestNetInventoryRejectsReplacedLogFile()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("inventory.sqlite"), clone=dir.filePath("clone.sqlite");
        LogDatabase db; QVERIFY(db.open(path)); QVERIFY(db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0);
        QSqlQuery q(db.connection()); q.prepare("VACUUM INTO ?"); q.addBindValue(clone); QVERIFY2(q.exec(),qPrintable(q.lastError().text())); q.finish();
        ContestNetInventory inventory; QVERIFY2(inventory.begin(path),qPrintable(inventory.error()));
        if (!QFile::rename(path,path+".original")) QSKIP("Platform does not allow replacing an open SQLite file");
        QVERIFY(QFile::rename(clone,path)); const auto page=inventory.next(10); QVERIFY(!page.ok); QVERIFY(page.rows.isEmpty()); QVERIFY(page.error.contains("changed"));
    }
    void contestNetInventoryIncludesExtremeRowId()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("ids.sqlite"); LogDatabase db; QVERIFY(db.open(path));
        QVERIFY(db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0);
        QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET id=-9223372036854775808"));
        ContestNetInventory inventory; QVERIFY(inventory.begin(path)); const auto page=inventory.next(1); QVERIFY(page.ok); QCOMPARE(page.rows.size(),1);
        QCOMPARE(page.rows.first().id,std::numeric_limits<qint64>::min()); QVERIFY(!page.hasMore);
    }
    void contestNetInventoryRejectsOldOrMissingLogs()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto missing=dir.filePath("missing.sqlite"); ContestNetInventory inventory;
        QVERIFY(!inventory.begin(missing)); QVERIFY(!QFileInfo::exists(missing));
        const auto path=dir.filePath("old.sqlite"); { LogDatabase db; QVERIFY(db.open(path)); QSqlQuery q(db.connection()); QVERIFY(q.exec("DROP TRIGGER contest_net_qso_insert")); QVERIFY(q.exec("DROP TRIGGER contest_net_qso_revision")); QVERIFY(q.exec("DROP TABLE contest_net_change")); QVERIFY(q.exec("DELETE FROM schema_version WHERE version>=28")); }
        QVERIFY(!inventory.begin(path)); LogDatabase read; QVERIFY(read.openReadOnly(path)); QCOMPARE(read.schemaVersion(),27);
    }
    void contestNetJournalBatchCostComparison()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); QList<qint64> durations;
        for (bool enabled : {false,true}) {
            LogDatabase db; QVERIFY(db.open(dir.filePath(enabled?"journal.sqlite":"baseline.sqlite")));
            QSqlQuery q(db.connection()); if (!enabled) { QVERIFY(q.exec("DROP TRIGGER contest_net_qso_insert")); QVERIFY(q.exec("DROP TRIGGER contest_net_qso_revision")); }
            QVERIFY(q.exec("BEGIN IMMEDIATE")); QElapsedTimer timer; timer.start();
            for (int i=0;i<1000;++i) {
                AdifRecord record{{"CALL",QString("K%1TEST").arg(i)},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
                QVERIFY(db.insertQso(record,"fixture",{},true,0,false).status==InsertResult::Status::Inserted);
            }
            QVERIFY(q.exec("COMMIT")); durations.append(timer.elapsed());
            QVERIFY(q.exec("SELECT COUNT(*) FROM contest_net_change")); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),enabled?1000:0);
        }
        qInfo("Journal A/B 1000 synthetic QSO in one transaction: disabled=%lld ms enabled=%lld ms",durations.at(0),durations.at(1));
    }
    void contestNetJournalTracksCommittedQsoRevisions()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("journal.sqlite");
        LogDatabase db; QVERIFY(db.open(path)); AdifRecord qso{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
        auto empty=db.contestNetChangesAfter(0,10); QVERIFY(empty.ok); QVERIFY(empty.changes.isEmpty());
        QVERIFY(!db.contestNetChangesAfter(-1,10).ok); QVERIFY(!db.contestNetChangesAfter(0,0).ok); QVERIFY(!db.contestNetChangesAfter(0,501).ok);
        QSqlQuery transaction(db.connection()); QVERIFY(transaction.exec("BEGIN IMMEDIATE"));
        const auto rolled=db.insertQso(qso,"manual"); QVERIFY(rolled.id>0); QVERIFY(transaction.exec("ROLLBACK"));
        empty=db.contestNetChangesAfter(0,10); QVERIFY(empty.ok); QVERIFY(empty.changes.isEmpty());
        const auto inserted=db.insertQso(qso,"manual"); QVERIFY(inserted.id>0); const auto uuid=db.meta(inserted.id)->uuid;
        QVERIFY(transaction.exec("BEGIN IMMEDIATE")); auto undone=*db.record(inserted.id); undone.set("NAME","Rolled back");
        QCOMPARE(db.updateQso(inserted.id,undone).status,InsertResult::Status::Inserted); QVERIFY(transaction.exec("ROLLBACK"));
        QCOMPARE(db.meta(inserted.id)->revision,1); QCOMPARE(db.contestNetChangesAfter(0,10).changes.size(),1);
        QVERIFY(db.markSynced(inserted.id,0)); QCOMPARE(db.contestNetChangesAfter(0,10).changes.size(),1);
        auto edited=*db.record(inserted.id); edited.set("NAME","First edit"); QCOMPARE(db.updateQso(inserted.id,edited).status,InsertResult::Status::Inserted);
        QVERIFY(db.softDeleteQso(inserted.id));
        auto first=db.contestNetChangesAfter(0,2); QVERIFY(first.ok); QCOMPARE(first.changes.size(),2); QVERIFY(first.hasMore);
        QCOMPARE(first.changes.at(0).qsoUuid,uuid); QCOMPARE(first.changes.at(0).revision,1); QVERIFY(!first.changes.at(0).deleted);
        QCOMPARE(first.changes.at(1).qsoUuid,uuid); QCOMPARE(first.changes.at(1).revision,2); QVERIFY(!first.changes.at(1).deleted);
        const auto last=db.contestNetChangesAfter(first.changes.last().sequence,2); QVERIFY(last.ok); QCOMPARE(last.changes.size(),1); QVERIFY(!last.hasMore);
        QCOMPARE(last.changes.first().revision,3); QVERIFY(last.changes.first().deleted); QVERIFY(last.changes.first().sequence>first.changes.last().sequence);
        db.close(); QVERIFY(db.open(path)); const auto reopened=db.contestNetChangesAfter(0,10); QVERIFY(reopened.ok); QCOMPARE(reopened.changes.size(),3);
    }
    void contestNetJournalMigrationDoesNotInventHistory()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("migration.sqlite"); qint64 id=0;
        { LogDatabase db; QVERIFY(db.open(path)); const auto inserted=db.insertQso(AdifRecord{{"CALL","K1OLD"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(inserted.id>0); id=inserted.id;
          QSqlQuery q(db.connection()); QVERIFY(q.exec("DROP TRIGGER contest_net_qso_insert")); QVERIFY(q.exec("DROP TRIGGER contest_net_qso_revision")); QVERIFY(q.exec("DROP TABLE contest_net_change")); QVERIFY(q.exec("DELETE FROM schema_version WHERE version>=28")); }
        { LogDatabase db; QVERIFY(db.open(path)); QCOMPARE(db.qsoCount(),qint64(1)); const auto before=db.contestNetChangesAfter(0,10); QVERIFY(before.ok); QVERIFY(before.changes.isEmpty());
          auto record=*db.record(id); record.set("NAME","Updated after migration"); QVERIFY(db.updateQso(id,record).status==InsertResult::Status::Inserted);
          const auto after=db.contestNetChangesAfter(0,10); QVERIFY(after.ok); QCOMPARE(after.changes.size(),1); QCOMPARE(after.changes.first().revision,2); }
    }
    void contestNetJournalRecordsCloudUuidAdoption()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto qso=db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"manual"); QVERIFY(qso.id>0);
        const auto oldUuid=db.meta(qso.id)->uuid; QVERIFY(db.adoptUuid(qso.id,"server-uuid"));
        const auto page=db.contestNetChangesAfter(0,10); QVERIFY(page.ok); QCOMPARE(page.changes.size(),2);
        QCOMPARE(page.changes.last().previousQsoUuid,oldUuid); QCOMPARE(page.changes.last().qsoUuid,QString("server-uuid"));
        QCOMPARE(page.changes.last().revision,1); QVERIFY(!page.changes.last().deleted);
    }
    void contestSerialCannotBeBoundToTwoConcurrentQsos()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("contest.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); QVERIFY(db.beginContestSerialRequest("event","node","req","authority",1).ok); QVERIFY(db.acceptContestSerialGrant("event","node","req","authority",1).ok); }
        std::atomic<int> ready{0}; std::atomic<bool> start{false}; InsertResult first,second;
        auto insert=[&](const QString& call,InsertResult& result) {
            LogDatabase db; if (!db.openExistingReadWrite(path)) return; ++ready;
            while (!start.load()) std::this_thread::yield();
            AdifRecord qso{{"CALL",call},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
            result=db.insertQsoWithContestSerial(qso,"manual","event","node","req","authority");
        };
        std::thread a(insert,QStringLiteral("K1AAA"),std::ref(first)),b(insert,QStringLiteral("K1BBB"),std::ref(second));
        QElapsedTimer timer; timer.start(); while (ready.load()<2 && timer.elapsed()<10000) QTest::qWait(5);
        start=true; a.join(); b.join(); QCOMPARE(ready.load(),2);
        QCOMPARE(int(first.status==InsertResult::Status::Inserted)+int(second.status==InsertResult::Status::Inserted),1);
        LogDatabase db; QVERIFY(db.open(path)); QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT COUNT(*) FROM qso")); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),1);
        QCOMPARE(db.contestSerialRequest("event","node","req").state,QString("consumed"));
    }
    void contestSerialAndQsoCommitTogether()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("contest.sqlite");
        LogDatabase db; QVERIFY(db.open(path));
        AdifRecord qso{{"CALL","K1ABC"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
        QVERIFY(db.beginContestSerialRequest("event","node","req-1","authority",10).ok);
        QVERIFY(db.insertQsoWithContestSerial(qso,"manual","event","node","req-1","authority").status != InsertResult::Status::Inserted);
        QVERIFY(db.acceptContestSerialGrant("event","node","req-1","authority",10).ok);
        QSqlQuery trigger(db.connection()); QVERIFY(trigger.exec("CREATE TRIGGER fail_serial_use BEFORE UPDATE ON contest_serial_request WHEN NEW.state='consumed' BEGIN SELECT RAISE(ABORT,'injected'); END"));
        QVERIFY(db.insertQsoWithContestSerial(qso,"manual","event","node","req-1","authority").status != InsertResult::Status::Inserted);
        QSqlQuery count(db.connection()); QVERIFY(count.exec("SELECT COUNT(*) FROM qso")); QVERIFY(count.next()); QCOMPARE(count.value(0).toInt(),0); count.finish();
        QCOMPARE(db.contestSerialRequest("event","node","req-1").state,QString("granted")); QVERIFY(trigger.exec("DROP TRIGGER fail_serial_use"));
        auto conflict=qso; conflict.set("STX","12"); QVERIFY(db.insertQsoWithContestSerial(conflict,"manual","event","node","req-1","authority").status != InsertResult::Status::Inserted);
        auto exchangeConflict=qso; exchangeConflict.set("STX_STRING","12");
        QVERIFY(db.insertQsoWithContestSerial(exchangeConflict,"manual","event","node","req-1","authority").status != InsertResult::Status::Inserted);
        QCOMPARE(db.contestSerialRequest("event","node","req-1").state,QString("granted"));
        const auto inserted=db.insertQsoWithContestSerial(qso,"manual","event","node","req-1","authority"); QCOMPARE(inserted.status,InsertResult::Status::Inserted);
        const auto record=db.record(inserted.id); QVERIFY(record); QCOMPARE(record->value("STX"),QString("10"));
        const auto meta=db.meta(inserted.id); QVERIFY(meta); auto used=db.contestSerialRequest("event","node","req-1"); QCOMPARE(used.state,QString("consumed")); QCOMPARE(used.useId,meta->uuid);
        QVERIFY(db.insertQsoWithContestSerial(qso,"manual","event","node","req-1","authority").status != InsertResult::Status::Inserted);
        db.close(); QVERIFY(db.open(path)); used=db.contestSerialRequest("event","node","req-1"); QCOMPARE(used.state,QString("consumed")); QCOMPARE(used.useId,meta->uuid);
        QSqlQuery after(db.connection()); QVERIFY(after.exec("SELECT COUNT(*) FROM qso")); QVERIFY(after.next()); QCOMPARE(after.value(0).toInt(),1);
    }
    void contestSerialRequesterSurvivesLostReplyAndRestart()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto authorityPath=dir.filePath("authority.sqlite"), clientPath=dir.filePath("client.sqlite");
        { LogDatabase authority,client; QVERIFY(authority.open(authorityPath)); QVERIFY(client.open(clientPath));
          const auto pending=client.beginContestSerialRequest("contest","node-a","request-1","server-a",10);
          QVERIFY2(pending.ok,qPrintable(pending.error)); QCOMPARE(pending.state,QString("pending"));
          const auto assigned=authority.reserveContestSerial("contest","node-a","request-1",10); QVERIFY2(assigned.ok,qPrintable(assigned.error)); QCOMPARE(assigned.serial,10);
          QVERIFY(!client.beginContestSerialRequest("contest","node-a","request-2","server-a",10).ok);
          QVERIFY(!client.acceptContestSerialGrant("contest","node-a","request-1","wrong-server",10).ok); }
        { LogDatabase authority,client; QVERIFY(authority.open(authorityPath)); QVERIFY(client.open(clientPath));
          const auto active=client.activeContestSerialRequest("contest","node-a"); QVERIFY(active.ok); QCOMPARE(active.requestId,QString("request-1")); QCOMPARE(active.authority,QString("server-a"));
          const auto retry=client.beginContestSerialRequest("contest","node-a","request-1","server-a",10); QVERIFY(retry.ok); QVERIFY(retry.replayed); QCOMPARE(retry.state,QString("pending"));
          const auto response=authority.reserveContestSerial("contest","node-a","request-1",10); QVERIFY(response.ok); QVERIFY(response.replayed);
          const auto grant=client.acceptContestSerialGrant("contest","node-a","request-1","server-a",response.serial); QVERIFY2(grant.ok,qPrintable(grant.error)); QCOMPARE(grant.state,QString("granted"));
          QVERIFY(client.acceptContestSerialGrant("contest","node-a","request-1","server-a",10).replayed);
          QVERIFY(!client.acceptContestSerialGrant("contest","node-a","request-1","server-a",11).ok);
          const auto used=client.consumeContestSerialGrant("contest","node-a","request-1","qso-intent-a"); QVERIFY2(used.ok,qPrintable(used.error)); QCOMPARE(used.serial,10);
          QVERIFY(client.consumeContestSerialGrant("contest","node-a","request-1","qso-intent-a").replayed);
          QVERIFY(!client.consumeContestSerialGrant("contest","node-a","request-1","qso-intent-b").ok);
          QVERIFY(client.beginContestSerialRequest("contest","node-a","request-2","server-a",1).ok);
          QVERIFY(!client.acceptContestSerialGrant("contest","node-a","request-2","server-a",10).ok);
          QCOMPARE(client.activeContestSerialRequest("contest","node-a").state,QString("pending"));
          QVERIFY(!client.beginContestSerialRequest("contest","node-a","request-2","other-server",1).ok); }
        { LogDatabase client; QVERIFY(client.open(clientPath)); const auto resumed=client.activeContestSerialRequest("contest","node-a");
          QVERIFY(resumed.ok); QCOMPARE(resumed.requestId,QString("request-2"));
          QVERIFY(client.consumeContestSerialGrant("contest","node-a","request-1","qso-intent-a").replayed); }
    }
    void contestSerialThreeRequestersHandleReorderedAndDuplicateGrants()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase authority,a,b,c;
        QVERIFY(authority.open(dir.filePath("authority.sqlite"))); QVERIFY(a.open(dir.filePath("a.sqlite")));
        QVERIFY(b.open(dir.filePath("b.sqlite"))); QVERIFY(c.open(dir.filePath("c.sqlite")));
        QVERIFY(a.beginContestSerialRequest("event","a","req","authority",1).ok);
        QVERIFY(b.beginContestSerialRequest("event","b","req","authority",1).ok);
        QVERIFY(c.beginContestSerialRequest("event","c","req","authority",1).ok);
        const auto ra=authority.reserveContestSerial("event","a","req",1), rb=authority.reserveContestSerial("event","b","req",1), rc=authority.reserveContestSerial("event","c","req",1);
        QVERIFY(ra.ok && rb.ok && rc.ok); QCOMPARE(ra.serial,1); QCOMPARE(rb.serial,2); QCOMPARE(rc.serial,3);
        QVERIFY(c.acceptContestSerialGrant("event","c","req","authority",rc.serial).ok);
        QVERIFY(b.acceptContestSerialGrant("event","b","req","authority",rb.serial).ok);
        QVERIFY(b.acceptContestSerialGrant("event","b","req","authority",rb.serial).replayed);
        QVERIFY(!a.acceptContestSerialGrant("event","a","req","other",ra.serial).ok);
        QCOMPARE(a.activeContestSerialRequest("event","a").state,QString("pending"));
        a.close(); QVERIFY(a.open(dir.filePath("a.sqlite"))); QCOMPARE(a.activeContestSerialRequest("event","a").state,QString("pending"));
        const auto recovered=authority.reserveContestSerial("event","a","req",1); QVERIFY(recovered.replayed); QCOMPARE(recovered.serial,ra.serial);
        QVERIFY(a.acceptContestSerialGrant("event","a","req","authority",recovered.serial).ok);
        QVERIFY(a.consumeContestSerialGrant("event","a","req","a-qso").ok);
        QVERIFY(b.consumeContestSerialGrant("event","b","req","b-qso").ok);
        QVERIFY(c.consumeContestSerialGrant("event","c","req","c-qso").ok);
    }
    void contestSerialRequestMigrationAndFailedGrantAreAtomic()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("migration.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); QVERIFY(db.reserveContestSerial("event","node","old",1).ok);
          QVERIFY(db.insertQso(AdifRecord{{"CALL","K1OLD"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("DROP TABLE contest_serial_request")); QVERIFY(q.exec("DELETE FROM schema_version WHERE version>=27")); }
        { LogDatabase db; QVERIFY(db.open(path)); QCOMPARE(db.schemaVersion(),kSchemaVersion); QCOMPARE(db.qsoCount(),qint64(1));
          QVERIFY(db.reserveContestSerial("event","node","old",1).replayed);
          QVERIFY(db.beginContestSerialRequest("event","node","req","authority",1).ok);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("CREATE TRIGGER reject_grant BEFORE UPDATE ON contest_serial_request BEGIN SELECT RAISE(ABORT,'injected'); END"));
          QVERIFY(!db.acceptContestSerialGrant("event","node","req","authority",1).ok); QCOMPARE(db.activeContestSerialRequest("event","node").state,QString("pending"));
          QVERIFY(q.exec("DROP TRIGGER reject_grant")); QVERIFY(db.acceptContestSerialGrant("event","node","req","authority",1).ok); }
    }
    void contestSerialRequesterSerializesConcurrentAttempts()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("request-race.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); }
        std::atomic<int> ready{0}; std::atomic<bool> go{false}; ContestSerialRequest a,b;
        auto start=[&](const QString& id,ContestSerialRequest& result) {
            LogDatabase db; if (!db.open(path)) { result.error=db.lastError(); ++ready; return; }
            ++ready; while (!go.load()) std::this_thread::yield();
            result=db.beginContestSerialRequest("event","node",id,"authority",1);
        };
        std::thread one(start,QStringLiteral("first"),std::ref(a)), two(start,QStringLiteral("second"),std::ref(b));
        while (ready.load()<2) std::this_thread::yield(); go=true; one.join(); two.join();
        QVERIFY(a.ok!=b.ok); LogDatabase db; QVERIFY(db.open(path));
        const auto active=db.activeContestSerialRequest("event","node"); QVERIFY(active.ok);
        QCOMPARE(active.requestId,a.ok?QString("first"):QString("second"));
        QVERIFY(!db.consumeContestSerialGrant("event","node",active.requestId,"intent").ok);
    }
    void openFileIdentityTracksReplacementAndReopen()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("log.sqlite"), clone=dir.filePath("clone.sqlite");
        LogDatabase db; QVERIFY(db.open(path)); QVERIFY(db.fileIdentityMatchesOpen()); const auto original=db.openFileIdentity(); QVERIFY(!original.isEmpty());
        QSqlQuery q(db.connection()); QVERIFY(q.exec("PRAGMA journal_mode=DELETE")); q.finish(); q.prepare("VACUUM INTO ?"); q.addBindValue(clone); QVERIFY(q.exec());
        if (!QFile::rename(path,path+".original")) QSKIP("Platform does not allow replacing an open SQLite file");
        QVERIFY(QFile::rename(clone,path)); QVERIFY(!db.fileIdentityMatchesOpen());
        db.close(); QVERIFY(!db.fileIdentityMatchesOpen()); QVERIFY(db.open(path)); QVERIFY(db.fileIdentityMatchesOpen()); QVERIFY(db.openFileIdentity()!=original);
        db.close(); QVERIFY(db.openReadOnly(path)); QVERIFY(db.fileIdentityMatchesOpen()); db.close(); QVERIFY(db.openExistingReadWrite(path)); QVERIFY(db.fileIdentityMatchesOpen());
        db.close(); QVERIFY(db.open(":memory:")); QVERIFY(db.fileIdentityMatchesOpen());
    }
    void dataVersionDetectsOtherConnectionCommits()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase one,two; QVERIFY(one.open(dir.filePath("log.sqlite"))); QVERIFY(two.open(dir.filePath("log.sqlite")));
        const auto before=one.dataVersion(); QVERIFY(before>=0); one.setSetting("fixture.own","one"); QCOMPARE(one.dataVersion(),before);
        two.setSetting("fixture.other","two"); QVERIFY(one.dataVersion()!=before); QCOMPARE(one.setting("fixture.other"),QString("two"));
        two.close(); QCOMPARE(two.dataVersion(),qint64(-1));
    }
    void guardedContestArchiveRejectsOtherLogAndDoesNotCreateMissingFile()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString a=dir.filePath("a # space.sqlite"), b=dir.filePath("b.sqlite"), missing=dir.filePath("missing.sqlite");
        const QByteArray report="Contest: 2024 CQ WORLD WIDE CW DX CONTEST\nCall: K1ABC\n****** Not In Log ******\n";
        LogDatabase one,two,worker; QVERIFY(one.open(a)); QVERIFY(two.open(b));
        const QString identity=one.identity(); QVERIFY(!identity.isEmpty()); QVERIFY(identity!=two.identity());
        QVERIFY(!worker.openExistingReadWrite(missing)); QVERIFY(!QFile::exists(missing));
        QVERIFY(worker.openExistingReadWrite(b)); QString error;
        QCOMPARE(worker.archiveContestReport(report,"file.rpt",&error,identity),qint64(0)); QVERIFY(!error.isEmpty()); QVERIFY(two.contestReports().isEmpty());
        QVERIFY(worker.openExistingReadWrite(a)); QVERIFY2(worker.archiveContestReport(report,"file.rpt",&error,identity)>0,qPrintable(error));
        QCOMPARE(one.contestReports().size(),1); QCOMPARE(one.qsoCount(),qint64(0));
    }
    void contestReportArchivePersistsExactBytesAndDeduplicates()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("archive.sqlite");
        const QByteArray data="Contest: 2024 CQ WORLD WIDE CW DX CONTEST\r\nCall: K1ABC\r\n****** Not In Log ******\r\nunknown line\r\n";
        qint64 id=0;
        { LogDatabase db; QVERIFY(db.open(path)); QString error;
          id=db.archiveContestReport(data,"report.rpt",&error); QVERIFY2(id>0,qPrintable(error));
          QCOMPARE(db.archiveContestReport(data,"other.rpt",&error),id);
          QCOMPARE(db.qsoCount(),qint64(0)); }
        { LogDatabase db; QVERIFY(db.open(path)); const auto reports=db.contestReports(20);
          QCOMPARE(reports.size(),1); QCOMPARE(reports.first().id,id);
          QCOMPARE(db.contestReportBytes(id),data); QCOMPARE(reports.first().ownCall,QString("K1ABC"));
          QString error; QCOMPARE(db.archiveContestReport("bad input","bad.txt",&error),qint64(0)); QVERIFY(!error.isEmpty()); }
    }
    void contestSerialReservationsSurviveRestartAndRetry()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("serials.sqlite");
        {
            LogDatabase db, second; QVERIFY(db.open(path)); QVERIFY(second.open(path));
            const auto first=db.reserveContestSerial("contest-2026", "node-a", "request-1", 100);
            QVERIFY2(first.ok,qPrintable(first.error)); QCOMPARE(first.serial,100); QVERIFY(!first.replayed);
            const auto replay=second.reserveContestSerial("contest-2026", "node-a", "request-1", 100);
            QVERIFY2(replay.ok,qPrintable(replay.error)); QCOMPARE(replay.serial,100); QVERIFY(replay.replayed);
            const auto changed=second.reserveContestSerial("contest-2026", "node-a", "request-1", 101);
            QVERIFY(!changed.ok);
            const auto next=second.reserveContestSerial("contest-2026", "node-b", "request-2", 1);
            QVERIFY2(next.ok,qPrintable(next.error)); QCOMPARE(next.serial,101);
            QVERIFY(!db.reserveContestSerial("", "node-a", "request-3", 1).ok);
        }
        {
            LogDatabase db; QVERIFY(db.open(path));
            const auto replay=db.reserveContestSerial("contest-2026", "node-a", "request-1", 100);
            QVERIFY2(replay.ok,qPrintable(replay.error)); QCOMPARE(replay.serial,100); QVERIFY(replay.replayed);
            const auto next=db.reserveContestSerial("contest-2026", "node-a", "request-3", 1);
            QVERIFY2(next.ok,qPrintable(next.error)); QCOMPARE(next.serial,102);
            const auto separate=db.reserveContestSerial("other-contest", "node-a", "request-1", 1);
            QVERIFY2(separate.ok,qPrintable(separate.error)); QCOMPARE(separate.serial,1);
            const auto last=db.reserveContestSerial("exhausted", "node", "last", std::numeric_limits<int>::max());
            QVERIFY(last.ok); QCOMPARE(last.serial,std::numeric_limits<int>::max());
            QVERIFY(!db.reserveContestSerial("exhausted", "node", "next", 1).ok);
            QCOMPARE(db.qsoCount(),qint64(0));
        }
    }
    void contestSerialReservationsSerializeConcurrentConnections()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("concurrent.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); }
        std::atomic<int> ready{0}; std::atomic<bool> go{false};
        ContestSerialReservation a, b;
        auto reserve=[&](const QString& node, ContestSerialReservation& result) {
            LogDatabase db;
            if (!db.open(path)) { result.error=db.lastError(); ++ready; return; }
            ++ready; while (!go.load()) std::this_thread::yield();
            result=db.reserveContestSerial("contest",node,"request",1);
        };
        std::thread one(reserve,QStringLiteral("one"),std::ref(a));
        std::thread two(reserve,QStringLiteral("two"),std::ref(b));
        while (ready.load()<2) std::this_thread::yield(); go=true;
        one.join(); two.join();
        QVERIFY2(a.ok,qPrintable(a.error)); QVERIFY2(b.ok,qPrintable(b.error));
        QCOMPARE(qMin(a.serial,b.serial),1); QCOMPARE(qMax(a.serial,b.serial),2);
    }
    void contestSerialReservationFailureRollsBackAndSchema23Migrates()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("older.sqlite");
        {
            LogDatabase db; QVERIFY(db.open(path));
            const auto qso=db.insertQso(AdifRecord{{"CALL","K1OLD"},{"QSO_DATE","20260101"},
                {"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture",{},true); QVERIFY(qso.id>0);
            QSqlQuery q(db.connection()); QVERIFY(q.exec("DROP TABLE contest_serial_reservation"));
            QVERIFY(q.exec("DELETE FROM schema_version WHERE version>=24"));
        }
        {
            LogDatabase db; QVERIFY(db.open(path)); QCOMPARE(db.schemaVersion(),kSchemaVersion); QCOMPARE(db.qsoCount(),qint64(1));
            QSqlQuery q(db.connection());
            QVERIFY(q.exec("CREATE TRIGGER reject_serial BEFORE INSERT ON contest_serial_reservation BEGIN SELECT RAISE(ABORT,'injected'); END"));
            const auto failed=db.reserveContestSerial("contest", "node", "request", 1); QVERIFY(!failed.ok); QVERIFY(failed.error.contains("injected"));
            QVERIFY(q.exec("SELECT COUNT(*) FROM contest_serial_reservation")); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),0);
            QVERIFY(q.exec("DROP TRIGGER reject_serial"));
            const auto retry=db.reserveContestSerial("contest", "node", "request", 1); QVERIFY2(retry.ok,qPrintable(retry.error)); QCOMPARE(retry.serial,1);
        }
    }
    void schema25IdentityMigrationKeepsArchivedReports()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("old.sqlite");
        const QByteArray data="Contest: 2024 CQ WORLD WIDE CW DX CONTEST\nCall: K1ABC\n****** Not In Log ******\n";
        qint64 id=0;
        { LogDatabase db; QVERIFY(db.open(path)); QString error; id=db.archiveContestReport(data,"file.rpt",&error); QVERIFY2(id>0,qPrintable(error));
          QSqlQuery q(db.connection()); QVERIFY(q.exec("DROP TABLE log_identity")); QVERIFY(q.exec("DELETE FROM schema_version WHERE version>=26")); }
        { LogDatabase db; QVERIFY(db.open(path)); QCOMPARE(db.schemaVersion(),kSchemaVersion); QVERIFY(!db.identity().isEmpty());
          QCOMPARE(db.contestReportBytes(id),data); QCOMPARE(db.qsoCount(),qint64(0)); const auto identity=db.identity();
          db.close(); QVERIFY(db.open(path)); QCOMPARE(db.identity(),identity); }
    }
    void contestReportArchiveMigrationAndFailureAreSafe()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("old.sqlite");
        const QByteArray data="Contest: 2024 CQ WORLD WIDE CW DX CONTEST\nCall: K1ABC\n****** Not In Log ******\n";
        { LogDatabase db; QVERIFY(db.open(path)); QVERIFY(db.insertQso(AdifRecord{{"CALL","K1ABC"},{"QSO_DATE","20260101"},
             {"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"test",{},true).id>0);
          QSqlQuery q(db.connection()); QVERIFY(q.exec("DROP TABLE contest_report_archive")); QVERIFY(q.exec("DELETE FROM schema_version WHERE version>=25")); }
        { LogDatabase db; QVERIFY(db.open(path)); QCOMPARE(db.schemaVersion(),kSchemaVersion); QCOMPARE(db.qsoCount(),qint64(1));
          QSqlQuery q(db.connection()); QVERIFY(q.exec("CREATE TRIGGER reject_report BEFORE INSERT ON contest_report_archive BEGIN SELECT RAISE(ABORT,'injected'); END"));
          QString error; QCOMPARE(db.archiveContestReport(data,"file.rpt",&error),qint64(0)); QVERIFY(error.contains("injected")); QVERIFY(db.contestReports().isEmpty());
          QVERIFY(q.exec("DROP TRIGGER reject_report")); QVERIFY2(db.archiveContestReport(data,"file.rpt",&error)>0,qPrintable(error)); QCOMPARE(db.qsoCount(),qint64(1)); }
    }
    void guardedEditRejectsStaleRevisionAndMergesConcurrentQsl()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        LogDatabase editor, other;
        QVERIFY(editor.open(dir.filePath("guard.sqlite")));
        QVERIFY(other.open(dir.filePath("guard.sqlite")));
        AdifRecord original{{"CALL","K1ABC"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},
                            {"BAND","20m"},{"MODE","CW"},{"COMMENT","original"}};
        const auto inserted=editor.insertQso(original,"fixture",{},true); QVERIFY(inserted.id>0);
        const auto initial=editor.meta(inserted.id); QVERIFY(initial);
        auto external=*other.record(inserted.id); external.set("COMMENT","external");
        QCOMPARE(other.updateQso(inserted.id,external).status,InsertResult::Status::Inserted);
        auto stale=original; stale.set("COMMENT","stale");
        const auto rejected=editor.updateQsoGuarded(inserted.id,stale,-1,initial->uuid,initial->revision,{});
        QCOMPARE(rejected.status,InsertResult::Status::Error);
        QCOMPARE(editor.record(inserted.id)->value("COMMENT"),QString("external"));
        QCOMPARE(editor.history(inserted.id).size(),1);
        const auto fresh=editor.meta(inserted.id); QVERIFY(fresh);
        auto draft=*editor.record(inserted.id); draft.set("COMMENT","reviewed");
        QslState eqsl; eqsl.service="eqsl"; eqsl.sent="Y"; eqsl.sentDate="20260102";
        QVERIFY(other.setQslState(inserted.id,eqsl));
        QCOMPARE(other.meta(inserted.id)->revision,fresh->revision);
        QCOMPARE(editor.updateQsoGuarded(inserted.id,draft,-1,fresh->uuid,fresh->revision,{}).status,InsertResult::Status::Inserted);
        const auto saved=editor.record(inserted.id); QVERIFY(saved);
        QCOMPARE(saved->value("COMMENT"),QString("reviewed"));
        QCOMPARE(saved->value("EQSL_QSL_SENT"),QString("Y"));
        QCOMPARE(saved->value("EQSL_QSLSDATE"),QString("20260102"));
        const auto next=editor.meta(inserted.id); QVERIFY(next);
        auto explicitEdit=*saved; explicitEdit.set("EQSL_QSL_SENT","N");
        QCOMPARE(editor.updateQsoGuarded(inserted.id,explicitEdit,-1,next->uuid,next->revision,{"EQSL_QSL_SENT"}).status,InsertResult::Status::Inserted);
        QCOMPARE(editor.record(inserted.id)->value("EQSL_QSL_SENT"),QString("N"));
    }
    void guardedQsoSessionAssignmentRequiresTrackedRun()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto inserted=db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture",{},true); QVERIFY(inserted.id>0);
        const auto meta=db.meta(inserted.id); QVERIFY(meta); auto draft=*db.record(inserted.id); draft.set("APP_DECOLOG_ACTIVATION_UUID","missing-session");
        const auto rejected=db.updateQsoGuarded(inserted.id,draft,-1,meta->uuid,meta->revision,{"APP_DECOLOG_ACTIVATION_UUID"});
        QCOMPARE(rejected.status,InsertResult::Status::Error); QVERIFY(db.record(inserted.id)->value("APP_DECOLOG_ACTIVATION_UUID").isEmpty());
        QSqlQuery q(db.connection()); QVERIFY(q.exec("INSERT INTO activation_run(uuid,started_at,initial_json,last_json) VALUES('tracked-session','2026-11-01T00:00:00Z','{}','{}')"));
        draft.set("APP_DECOLOG_ACTIVATION_UUID","tracked-session"); QCOMPARE(db.updateQsoGuarded(inserted.id,draft,-1,meta->uuid,meta->revision,{"APP_DECOLOG_ACTIVATION_UUID"}).status,InsertResult::Status::Inserted);
        QCOMPARE(db.record(inserted.id)->value("APP_DECOLOG_ACTIVATION_UUID"),QString("tracked-session"));
    }
    void guardedActivationAssignmentRejectsDeletedSession()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase editor, other; const auto path=dir.filePath("log.sqlite"); QVERIFY(editor.open(path)); QVERIFY(other.open(path));
        const auto inserted=editor.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture",{},true); QVERIFY(inserted.id>0);
        QSqlQuery q(other.connection()); QVERIFY(q.exec("INSERT INTO activation_run(uuid,started_at,initial_json,last_json) VALUES('disappearing','2026-11-01T00:00:00Z','{}','{}')"));
        auto draft=*editor.record(inserted.id); const auto before=editor.meta(inserted.id); QVERIFY(before); draft.set("APP_DECOLOG_ACTIVATION_UUID","disappearing");
        QVERIFY(q.exec("DELETE FROM activation_run WHERE uuid='disappearing'"));
        QCOMPARE(editor.updateQsoGuarded(inserted.id,draft,-1,before->uuid,before->revision,{"APP_DECOLOG_ACTIVATION_UUID"}).status,InsertResult::Status::Error);
        QVERIFY(editor.record(inserted.id)->value("APP_DECOLOG_ACTIVATION_UUID").isEmpty()); QCOMPARE(editor.meta(inserted.id)->revision,before->revision);
    }
    void guardedActivationAssignmentRejectsChangedHistory()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase editor,other; const auto path=dir.filePath("log.sqlite"); QVERIFY(editor.open(path)); QVERIFY(other.open(path));
        const auto inserted=editor.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture",{},true); QVERIFY(inserted.id>0);
        QSqlQuery q(other.connection()); QVERIFY(q.exec("INSERT INTO activation_run(uuid,started_at,ended_at,initial_json,last_json) VALUES('reviewed','2026-11-01T11:00:00Z','2026-11-01T13:00:00Z','{}','{}')"));
        const auto token=editor.activationRunToken("reviewed"); QVERIFY(!token.isEmpty()); auto draft=*editor.record(inserted.id); const auto before=editor.meta(inserted.id); QVERIFY(before); draft.set("APP_DECOLOG_ACTIVATION_UUID","reviewed");
        QVERIFY(q.exec("INSERT INTO activation_run_change(session_uuid,changed_at,event,state_json) VALUES('reviewed','2026-11-01T12:00:00Z','update','{}')"));
        QVERIFY(editor.activationRunToken("reviewed")!=token);
        QCOMPARE(editor.updateQsoGuarded(inserted.id,draft,-1,before->uuid,before->revision,{"APP_DECOLOG_ACTIVATION_UUID"},token).status,InsertResult::Status::Error);
        QVERIFY(editor.record(inserted.id)->value("APP_DECOLOG_ACTIVATION_UUID").isEmpty()); QCOMPARE(editor.meta(inserted.id)->revision,before->revision);
        const auto fresh=editor.activationRunToken("reviewed"); QVERIFY(q.exec("UPDATE activation_run SET ended_at='2026-11-01T14:00:00Z' WHERE uuid='reviewed'"));
        QCOMPARE(editor.updateQsoGuarded(inserted.id,draft,-1,before->uuid,before->revision,{"APP_DECOLOG_ACTIVATION_UUID"},fresh).status,InsertResult::Status::Error);
        QCOMPARE(editor.updateQsoGuarded(inserted.id,draft,-1,before->uuid,before->revision,{"APP_DECOLOG_ACTIVATION_UUID"},editor.activationRunToken("reviewed")).status,InsertResult::Status::Inserted);
    }
    void ocrAcquisitionJournalExistsWithoutCreatingQsos()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        QSqlQuery q(db.connection());
        QVERIFY2(q.exec("SELECT COUNT(*) FROM qsl_ocr_acquisition"), qPrintable(q.lastError().text()));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toInt(), 0);
        QCOMPARE(db.qsoCount(), 0);
    }
    void schema18UpgradePreservesQslAttachments()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString path = dir.filePath("legacy.sqlite");
        qint64 id = 0, attachment = 0;
        {
            LogDatabase db; QVERIFY(db.open(path));
            AdifRecord r{{"CALL", "K1ABC"}, {"QSO_DATE", "20260923"}, {"TIME_ON", "143000"}, {"BAND", "20m"}, {"MODE", "CW"}};
            const auto inserted = db.insertQso(r, "manual", {}, true, 0, false);
            QCOMPARE(inserted.status, InsertResult::Status::Inserted); id = inserted.id;
            attachment = db.addQslAttachment("image bytes", "card.png", "image/png", {id}); QVERIFY(attachment > 0);
            QSqlQuery q(db.connection());
            QVERIFY(q.exec("DROP TABLE qsl_ocr_acquisition_qso"));
            QVERIFY(q.exec("DROP TABLE qsl_ocr_acquisition"));
            QVERIFY(q.exec("DELETE FROM schema_version WHERE version>=19"));
        }
        {
            LogDatabase db; QVERIFY2(db.open(path), qPrintable(db.lastError()));
            QCOMPARE(db.schemaVersion(), kSchemaVersion);
            QCOMPARE(db.qsoCount(), 1);
            QCOMPARE(db.qslAttachments(id).size(), 1);
            QCOMPARE(db.qslAttachmentData(attachment), QByteArray("image bytes"));
        }
    }
    void schema19UpgradeKeepsLegacyOcrAcquisition()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path = dir.filePath("legacy19.sqlite");
        qint64 qsoId = 0, attachment = 0;
        {
            LogDatabase db; QVERIFY(db.open(path));
            AdifRecord r{{"CALL", "K1ABC"}, {"QSO_DATE", "20260923"}, {"TIME_ON", "143000"}, {"BAND", "20m"}, {"MODE", "CW"}};
            const auto ins = db.insertQso(r, "manual", {}, true, 0, false); QCOMPARE(ins.status, InsertResult::Status::Inserted); qsoId = ins.id;
            attachment = db.addQslAttachment("image bytes", "card.png", "image/png", {qsoId}); QVERIFY(attachment > 0);
            QSqlQuery q(db.connection());
            QVERIFY(q.exec("INSERT INTO qsl_ocr_acquisition(uuid,attachment_id,sha256,source_name,ocr_text,created_at) "
                           "SELECT 'legacy',id,sha256,'card.png','ocr','2026-09-23T14:30:00Z' FROM qsl_attachment"));
            QVERIFY(q.exec("INSERT INTO qsl_ocr_acquisition_qso(acquisition_id,qso_id,qso_uuid,qso_revision,newly_linked) "
                           "SELECT 1,id,uuid,revision,1 FROM qso"));
            QVERIFY(q.exec("ALTER TABLE qsl_attachment_qso DROP COLUMN link_token"));
            QVERIFY(q.exec("ALTER TABLE qsl_attachment_qso DROP COLUMN link_revision"));
            QVERIFY(q.exec("ALTER TABLE qsl_ocr_acquisition_qso DROP COLUMN link_token"));
            QVERIFY(q.exec("ALTER TABLE qsl_ocr_acquisition_qso DROP COLUMN link_revision"));
            QVERIFY(q.exec("ALTER TABLE qsl_ocr_acquisition DROP COLUMN undone_at"));
            QVERIFY(q.exec("DELETE FROM schema_version WHERE version>=20"));
        }
        {
            LogDatabase db; QVERIFY2(db.open(path), qPrintable(db.lastError()));
            QCOMPARE(db.schemaVersion(), kSchemaVersion); QCOMPARE(db.qslAttachments(qsoId).size(), 1);
            QCOMPARE(db.qslAttachmentData(attachment), QByteArray("image bytes"));
            QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT link_token,link_revision FROM qsl_ocr_acquisition_qso"));
            QVERIFY(q.next()); QVERIFY(q.value(0).isNull()); QVERIFY(q.value(1).isNull());
        }
    }
    void radioNetIndexMigratesMalformedExtras()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("old.sqlite");
        {
            LogDatabase db;
            QVERIFY(db.open(path));
            AdifRecord r{{"CALL", "K1AAA"}, {"QSO_DATE", "20260101"}, {"TIME_ON", "120000"},
                         {"BAND", "20m"}, {"MODE", "CW"}};
            QCOMPARE(db.insertQso(r, "manual", {}, true, 0, false).status, InsertResult::Status::Inserted);
            QSqlQuery q(db.connection());
            QVERIFY(q.exec("DROP INDEX idx_qso_reported_radio_net"));
            QVERIFY(q.exec("DELETE FROM schema_version WHERE version>=18"));
            QVERIFY(q.exec("UPDATE qso SET adif_extra='malformed'"));
        }
        {
            LogDatabase db;
            QVERIFY2(db.open(path), qPrintable(db.lastError()));
            QCOMPARE(db.schemaVersion(), kSchemaVersion);
            QCOMPARE(db.qsoCount(), 1);
            QSqlQuery q(db.connection());
            QVERIFY(q.exec("SELECT call,adif_extra FROM qso"));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toString(), QString("K1AAA"));
            QCOMPARE(q.value(1).toString(), QString("malformed"));
        }
    }
    void ocrReviewSchemaMigratesWithoutChangingExistingAcquisition()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("schema22.sqlite");
        {
            LogDatabase db; QVERIFY(db.open(path)); QSqlQuery q(db.connection());
            QVERIFY(q.exec("INSERT INTO qsl_attachment(sha256,filename,mime,size,data,created_at) VALUES('sha','a.png','image/png',1,X'01','2026-01-01')"));
            QVERIFY(q.exec("INSERT INTO qsl_ocr_acquisition(uuid,attachment_id,sha256,source_name,ocr_text,created_at) VALUES('fixture',1,'sha','a.png','original text','2026-01-01')"));
            QVERIFY(q.exec("DROP TABLE qsl_ocr_review")); QVERIFY(q.exec("DELETE FROM schema_version WHERE version>=23"));
        }
        {
            LogDatabase db; QVERIFY2(db.open(path),qPrintable(db.lastError())); QCOMPARE(db.schemaVersion(),kSchemaVersion);
            QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT ocr_text FROM qsl_ocr_acquisition WHERE uuid='fixture'")); QVERIFY(q.next()); QCOMPARE(q.value(0).toString(),QString("original text"));
            QVERIFY(q.exec("SELECT COUNT(*) FROM qsl_ocr_review")); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),0);
        }
    }
    void roverHistorySchemaDoesNotCreateQsos()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        QSqlQuery q(db.connection());
        QVERIFY2(q.exec("INSERT INTO rover_session(uuid,title,started_at) VALUES('fixture','Rover','2026-01-01T12:00Z')"), qPrintable(q.lastError().text()));
        QCOMPARE(db.qsoCount(), 0);
    }
    void radioNetSessionStorageDoesNotCreateQsos()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        QSqlQuery q(db.connection());
        QVERIFY2(q.exec("INSERT INTO radio_net_session(uuid,title,started_at) VALUES('fixture','Test net','2026-01-01T12:00:00Z')"), qPrintable(q.lastError().text()));
        QCOMPARE(db.qsoCount(), 0);
    }

    void schema15UpgradePreservesImportJournalAndQsos()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("v15.sqlite"));
        qint64 id = 0;
        {
            LogDatabase db;
            QVERIFY(db.open(path));
            const auto imported = db.importAdif("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>");
            QCOMPARE(imported.inserted, 1);
            id = imported.insertedIds.first();
            QSqlQuery q(db.connection());
            QVERIFY(q.exec("DROP TABLE radio_net_event"));
            QVERIFY(q.exec("DROP TABLE radio_net_member"));
            QVERIFY(q.exec("DROP TABLE radio_net_session"));
            QVERIFY(q.exec("DELETE FROM schema_version WHERE version >= 16"));
            QVERIFY(q.exec("INSERT INTO schema_version(version) VALUES (15)"));
        }
        {
            LogDatabase db;
            QVERIFY2(db.open(path), qPrintable(db.lastError()));
            QCOMPARE(db.schemaVersion(), kSchemaVersion);
            QVERIFY(db.record(id).has_value());
            const auto undo = db.undoLatestImport();
            QCOMPARE(undo.deleted, 1);
            QCOMPARE(undo.changed, 0);
        }
    }

    void fingerprintCompatibilityFixture()
    {
        const QString path = qEnvironmentVariable("DECODXLOG_FINGERPRINT_FIXTURE");
        const QString mode = qEnvironmentVariable("DECODXLOG_FINGERPRINT_MODE");
        if (path.isEmpty() || mode.isEmpty()) QSKIP("explicit compatibility fixture only");
        LogDatabase db;
        QVERIFY2(db.open(path), qPrintable(db.lastError()));
        if (mode == QStringLiteral("create")) {
            const auto imported = db.importAdif(
                "<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<LOTW_QSL_RCVD:1>Y<EOR>"
                "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<USERDEF1:3>abc<EOR>");
            QCOMPARE(imported.inserted, 2);
        } else {
            QCOMPARE(mode, QStringLiteral("verify"));
            const auto undone = db.undoLatestImport();
            QCOMPARE(undone.deleted, 2);
            QCOMPARE(undone.changed, 0);
            QCOMPARE(undone.failed, 0);
            QCOMPARE(db.qsoCount(), 0);
        }
    }

    void importedQsoJournalSurvivesRestartAndExcludesIndependentQsos()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("journal.sqlite"));
        qint64 importedId = 0;
        qint64 independentId = 0;
        {
            LogDatabase db;
            QVERIFY(db.open(path));
            const auto result = db.importAdif("<CALL:5>K1IMP<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>");
            QCOMPARE(result.inserted, 1);
            importedId = result.insertedIds.first();
            independentId = db.insertQso({{"CALL", "K1NEW"}, {"QSO_DATE", "20260101"}, {"TIME_ON", "1100"},
                                          {"BAND", "20m"}, {"MODE", "CW"}}, "radio").id;
            QVERIFY(independentId > 0);
        }
        {
            LogDatabase db;
            QVERIFY(db.open(path));
            QSqlQuery q(db.connection());
            QVERIFY2(q.exec("SELECT qso_id, qso_uuid, imported_revision, baseline_hash FROM import_qso"), qPrintable(q.lastError().text()));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toLongLong(), importedId);
            QCOMPARE(q.value(1).toString(), db.meta(importedId)->uuid);
            QCOMPARE(q.value(2).toInt(), db.meta(importedId)->revision);
            QVERIFY(!q.value(3).toString().isEmpty());
            QVERIFY(!q.next());
            QVERIFY(db.record(independentId).has_value());
        }
    }

    void failedJournalWriteRollsBackImportedQso()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        QSqlQuery q(db.connection());
        QVERIFY(q.exec("CREATE TRIGGER fail_journal BEFORE INSERT ON import_qso BEGIN SELECT RAISE(ABORT, 'journal failure'); END"));
        const auto result = db.importAdif("<CALL:5>K1IMP<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>");
        QCOMPARE(result.inserted, 0);
        QCOMPARE(result.invalid, 1);
        QVERIFY(result.insertedIds.isEmpty());
        QVERIFY(!result.errors.isEmpty());
        QCOMPARE(db.qsoCount(), 0);
        QVERIFY(q.exec("SELECT COUNT(*) FROM import_batch"));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toInt(), 0);
    }

    void undoImportAfterRestartProtectsChangedAndIndependentQsos()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("undo.sqlite"));
        QList<qint64> ids;
        qint64 independent = 0;
        {
            LogDatabase db;
            QVERIFY(db.open(path));
            const auto result = db.importAdif(
                "<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>"
                "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>"
                "<CALL:5>K1CCC<QSO_DATE:8>20260101<TIME_ON:4>1100<BAND:3>20m<MODE:2>CW<EOR>");
            QCOMPARE(result.inserted, 3);
            ids = result.insertedIds;
            auto edited = db.record(ids.at(1));
            QVERIFY(edited.has_value());
            edited->set(QStringLiteral("COMMENT"), QStringLiteral("edited after import"));
            QCOMPARE(db.updateQso(ids.at(1), *edited).status, InsertResult::Status::Inserted);
            QslState qsl; qsl.service = QStringLiteral("lotw"); qsl.sent = QStringLiteral("Y");
            QVERIFY(db.setQslState(ids.at(2), qsl));
            independent = db.insertQso({{"CALL", "K1NEW"}, {"QSO_DATE", "20260101"}, {"TIME_ON", "1200"},
                                        {"BAND", "20m"}, {"MODE", "CW"}}, "radio").id;
            QVERIFY(independent > 0);
        }
        {
            LogDatabase db;
            QVERIFY(db.open(path));
            const auto result = db.undoLatestImport();
            QCOMPARE(result.deleted, 1);
            QCOMPARE(result.changed, 2);
            QCOMPARE(result.failed, 0);
            QCOMPARE(result.issues.size(), 2);
            QCOMPARE(result.issues.at(0).qsoId, ids.at(1));
            QCOMPARE(result.issues.at(0).call, QStringLiteral("K1BBB"));
            QCOMPARE(result.issues.at(0).reason, QStringLiteral("revision"));
            QCOMPARE(result.issues.at(1).qsoId, ids.at(2));
            QCOMPARE(result.issues.at(1).reason, QStringLiteral("changed"));
            QVERIFY(db.meta(ids.at(0))->deleted);
            QVERIFY(!db.meta(ids.at(1))->deleted);
            QVERIFY(!db.meta(ids.at(2))->deleted);
            QVERIFY(!db.meta(independent)->deleted);
            QVERIFY(!db.history(ids.at(0)).isEmpty());
            const auto repeated = db.undoLatestImport();
            QCOMPARE(repeated.deleted, 0);
            QCOMPARE(repeated.alreadyDeleted, 1);
            QCOMPARE(repeated.changed, 2);
        }
    }

    void undoImportProtectsLaterLotwObservations()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto prior=db.insertQso({{"CALL","K1OLD"},{"QSO_DATE","20260101"},{"TIME_ON","0800"},{"BAND","20m"},{"MODE","CW"}},"fixture").id; QVERIFY(prior>0);
        QString error; QVERIFY(db.recordLotwGridObservation(prior,"FN42","",&error));
        const auto imported=db.importAdif("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR><CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR><CALL:5>K1CCC<QSO_DATE:8>20260101<TIME_ON:4>1100<BAND:3>20m<MODE:2>CW<EOR>");
        QCOMPARE(imported.inserted,3); const auto ids=imported.insertedIds;
        QVERIFY(db.recordLotwGridObservation(ids[0],"FN43","",&error));
        QSqlQuery q(db.connection()); q.prepare("INSERT INTO lotw_grid_observation_link(qso_id,observation_id,linked_at) SELECT ?,id,'fixture' FROM lotw_grid_observation WHERE qso_id=?"); q.addBindValue(ids[1]); q.addBindValue(prior); QVERIFY(q.exec());
        const auto preview=db.undoLatestImport({},true); QCOMPARE(preview.changed,2); QCOMPARE(preview.eligible,1);
        QCOMPARE(preview.issues[0].reason,QString("lotw_observation")); QCOMPARE(preview.issues[1].reason,QString("lotw_observation"));
        const auto result=db.undoLatestImport(); QCOMPARE(result.changed,2); QCOMPARE(result.deleted,1);
        QVERIFY(!db.meta(ids[0])->deleted); QVERIFY(!db.meta(ids[1])->deleted); QVERIFY(db.meta(ids[2])->deleted);
        LogDatabase broken; QVERIFY(broken.open(":memory:")); const auto single=broken.importAdif("<CALL:5>K1DDD<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW<EOR>"); QCOMPARE(single.inserted,1);
        QSqlQuery fault(broken.connection()); QVERIFY(fault.exec("DROP TABLE lotw_grid_observation_link"));
        const auto failed=broken.undoLatestImport(); QCOMPARE(failed.failed,1); QCOMPARE(failed.deleted,0); QVERIFY(!failed.errors.isEmpty()); QVERIFY(!broken.meta(single.insertedIds.first())->deleted);
    }

    void undoImportKeepsFailedItemsAvailableForRetry()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const auto imported = db.importAdif(
            "<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>"
            "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>");
        QCOMPARE(imported.inserted, 2);
        const qint64 first = imported.insertedIds.at(0), second = imported.insertedIds.at(1);
        QSqlQuery q(db.connection());
        QVERIFY(q.exec(QStringLiteral("CREATE TRIGGER fail_undo BEFORE UPDATE OF deleted ON qso WHEN OLD.id=%1 BEGIN SELECT RAISE(ABORT,'blocked'); END").arg(second)));
        const auto partial = db.undoLatestImport();
        QCOMPARE(partial.deleted, 1);
        QCOMPARE(partial.failed, 1);
        QCOMPARE(partial.issues.size(), 1);
        QCOMPARE(partial.issues.first().qsoId, second);
        QCOMPARE(partial.issues.first().reason, QStringLiteral("failed"));
        QVERIFY(db.meta(first)->deleted);
        QVERIFY(!db.meta(second)->deleted);
        QVERIFY(db.history(second).isEmpty());
        QVERIFY(q.exec("DROP TRIGGER fail_undo"));
        const auto retry = db.undoLatestImport();
        QCOMPARE(retry.deleted, 1);
        QCOMPARE(retry.alreadyDeleted, 1);
        QVERIFY(db.meta(second)->deleted);
    }

    void undoImportDoesNotDeleteLegacyEntriesWithoutBaseline()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const auto imported = db.importAdif("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>");
        QCOMPARE(imported.inserted, 1);
        QSqlQuery q(db.connection());
        QVERIFY(q.exec("UPDATE import_qso SET baseline_hash = NULL"));
        const auto result = db.undoLatestImport();
        QCOMPARE(result.deleted, 0);
        QCOMPARE(result.changed, 1);
        QCOMPARE(result.issues.size(), 1);
        QCOMPARE(result.issues.first().reason, QStringLiteral("no_baseline"));
        QVERIFY(!db.meta(imported.insertedIds.first())->deleted);
    }

    void undoImportBoundsReviewRowsWithoutHidingTotals()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        QByteArray adif;
        for (int i = 0; i < 205; ++i) {
            const QByteArray call = QByteArray("K") + QByteArray::number(i) + "ZZ";
            adif += "<CALL:" + QByteArray::number(call.size()) + ">" + call
                  + "<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>";
        }
        const auto imported = db.importAdif(adif);
        QCOMPARE(imported.inserted, 205);
        QSqlQuery q(db.connection());
        QVERIFY(q.exec("UPDATE import_qso SET baseline_hash = NULL"));
        const auto result = db.undoLatestImport();
        QCOMPARE(result.changed, 205);
        QCOMPARE(result.issues.size(), 200);
        QCOMPARE(result.issuesOmitted, 5);
        QCOMPARE(result.deleted, 0);
        QCOMPARE(db.qsoCount(), 205);
    }

    void upgradeSchema12PreservesLegacyJournalForReview()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("v12.sqlite"));
        qint64 importedId = 0;
        {
            LogDatabase db;
            QVERIFY(db.open(path));
            const auto imported = db.importAdif("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>");
            QCOMPARE(imported.inserted, 1);
            importedId = imported.insertedIds.first();
            QSqlQuery q(db.connection());
            QVERIFY(q.exec("CREATE TABLE old_import_qso (batch_id INTEGER NOT NULL REFERENCES import_batch(id), qso_id INTEGER NOT NULL, qso_uuid TEXT NOT NULL, imported_revision INTEGER NOT NULL, PRIMARY KEY (batch_id, qso_uuid))"));
            QVERIFY(q.exec("INSERT INTO old_import_qso SELECT batch_id,qso_id,qso_uuid,imported_revision FROM import_qso"));
            QVERIFY(q.exec("DROP TABLE import_qso"));
            QVERIFY(q.exec("ALTER TABLE old_import_qso RENAME TO import_qso"));
            QVERIFY(q.exec("DELETE FROM schema_version WHERE version >= 13"));
            QVERIFY(q.exec("INSERT INTO schema_version(version) VALUES (12)"));
        }
        {
            LogDatabase db;
            QVERIFY2(db.open(path), qPrintable(db.lastError()));
            QCOMPARE(db.schemaVersion(), kSchemaVersion);
            const auto result = db.undoLatestImport();
            QCOMPARE(result.changed, 1);
            QCOMPARE(result.deleted, 0);
            QVERIFY(!db.meta(importedId)->deleted);
        }
    }

    void undoImportCannotUseJournalFromAnotherLog()
    {
        LogDatabase first, second;
        QVERIFY(first.open(":memory:"));
        QVERIFY(second.open(":memory:"));
        const auto imported = first.importAdif("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>");
        QCOMPARE(imported.inserted, 1);
        const auto independent = second.insertQso({{"CALL", "K1BBB"}, {"QSO_DATE", "20260101"},
            {"TIME_ON", "1000"}, {"BAND", "20m"}, {"MODE", "CW"}}, "radio");
        QCOMPARE(independent.id, imported.insertedIds.first());
        const auto result = second.undoLatestImport();
        QCOMPARE(result.deleted, 0);
        QCOMPARE(result.batchId, qint64(0));
        QVERIFY(!second.meta(independent.id)->deleted);
    }

    void cancelUndoKeepsUnprocessedItemsForRetry()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const auto imported = db.importAdif(
            "<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>"
            "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>");
        QCOMPARE(imported.inserted, 2);
        QList<int> observed;
        const auto interrupted = db.undoLatestImport([&observed](int done, int total) {
            if (total >= 0) observed << done;
            return done < 1;
        });
        QVERIFY(interrupted.cancelled);
        QCOMPARE(interrupted.deleted, 1);
        QCOMPARE(observed, (QList<int>{0, 1}));
        QVERIFY(db.meta(imported.insertedIds.first())->deleted);
        QVERIFY(!db.meta(imported.insertedIds.last())->deleted);
        const auto retry = db.undoLatestImport();
        QCOMPARE(retry.alreadyDeleted, 1);
        QCOMPARE(retry.deleted, 1);
    }

    void undoCanCancelBeforeLoadingJournalRows()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        QCOMPARE(db.importAdif("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>").inserted, 1);
        int observedTotal = -99;
        const auto result = db.undoLatestImport([&observedTotal](int, int total) {
            observedTotal = total;
            return false;
        }, true);
        QCOMPARE(observedTotal, -1);
        QVERIFY(result.cancelled);
        QCOMPARE(result.deleted, 0);
        QCOMPARE(db.qsoCount(), 1);
    }

    void pagedUndoCanStopAndResumeAcrossPageBoundary()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        QByteArray adif;
        for (int i = 0; i < 260; ++i) {
            const QByteArray call = QByteArray("K") + QByteArray::number(i) + "ZZ";
            adif += "<CALL:" + QByteArray::number(call.size()) + ">" + call
                  + "<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>";
        }
        const auto imported = db.importAdif(adif);
        QCOMPARE(imported.inserted, 260);
        const auto preview = db.undoLatestImport({}, true);
        QCOMPARE(preview.eligible, 260);
        QCOMPARE(db.qsoCount(), 260);
        const auto stopped = db.undoLatestImport([](int done, int) { return done < 129; }, false,
                                                  preview.batchId, preview.batchUuid, preview.journalRevision);
        QVERIFY(stopped.cancelled);
        QCOMPARE(stopped.deleted, 129);
        QCOMPARE(db.qsoCount(), 131);
        const auto resumed = db.undoLatestImport({}, false, preview.batchId, preview.batchUuid, preview.journalRevision);
        QCOMPARE(resumed.alreadyDeleted, 129);
        QCOMPARE(resumed.deleted, 131);
        QCOMPARE(db.qsoCount(), 0);
    }

    void previewRejectsJournalMembershipChangeDuringScan()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const auto imported = db.importAdif(
            "<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>"
            "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>");
        QCOMPARE(imported.inserted, 2);
        const auto independent = db.insertQso({{"CALL", "K1CCC"}, {"QSO_DATE", "20260101"},
            {"TIME_ON", "1100"}, {"BAND", "20m"}, {"MODE", "CW"}}, "radio");
        QVERIFY(independent.id > 0);
        bool changed = false;
        const auto preview = db.undoLatestImport([&](int done, int total) {
            if (!changed && total >= 0 && done == 1) {
                QSqlQuery q(db.connection());
                q.prepare("INSERT INTO import_qso(batch_id,qso_id,qso_uuid,imported_revision,baseline_hash) "
                          "SELECT MAX(id),?,?,1,'injected' FROM import_batch");
                q.addBindValue(independent.id);
                q.addBindValue(db.meta(independent.id)->uuid);
                changed = q.exec();
            }
            return true;
        }, true);
        QVERIFY(changed);
        QVERIFY(!preview.errors.isEmpty());
        QCOMPARE(preview.deleted, 0);
        QCOMPARE(db.qsoCount(), 3);
    }

    void undoRejectsJournalChangeAfterPreviewAndDuringProcessing()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const auto imported = db.importAdif(
            "<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>"
            "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>");
        QCOMPARE(imported.inserted, 2);
        const auto preview = db.undoLatestImport({}, true);
        QVERIFY(preview.journalRevision >= 0);
        QSqlQuery q(db.connection());
        QVERIFY(q.exec("UPDATE import_qso SET baseline_hash=baseline_hash WHERE qso_id=(SELECT MIN(qso_id) FROM import_qso)"));
        const auto stale = db.undoLatestImport({}, false, preview.batchId, preview.batchUuid, preview.journalRevision);
        QCOMPARE(stale.deleted, 0);
        QVERIFY(!stale.errors.isEmpty());
        QCOMPARE(db.qsoCount(), 2);

        const auto fresh = db.undoLatestImport({}, true);
        bool changed = false;
        const auto partial = db.undoLatestImport([&](int done, int total) {
            if (!changed && total >= 0 && done == 1) {
                QSqlQuery update(db.connection());
                changed = update.exec("UPDATE import_qso SET baseline_hash=baseline_hash WHERE qso_id=(SELECT MAX(qso_id) FROM import_qso)");
            }
            return true;
        }, false, fresh.batchId, fresh.batchUuid, fresh.journalRevision);
        QVERIFY(changed);
        QCOMPARE(partial.deleted, 1);
        QVERIFY(!partial.errors.isEmpty());
        QCOMPARE(db.qsoCount(), 1);
    }

    void previewDetectsJournalChangeFromSecondConnection()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("two-connections.sqlite"));
        LogDatabase first, second;
        QVERIFY(first.open(path));
        QVERIFY(second.open(path));
        QCOMPARE(first.importAdif(
            "<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>"
            "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>").inserted, 2);
        bool updated = false;
        const auto preview = first.undoLatestImport([&](int done, int total) {
            if (!updated && total >= 0 && done == 1) {
                QSqlQuery q(second.connection());
                updated = q.exec("UPDATE import_qso SET baseline_hash=baseline_hash WHERE qso_id=(SELECT MAX(qso_id) FROM import_qso)");
            }
            return true;
        }, true);
        QVERIFY(updated);
        QVERIFY(!preview.errors.isEmpty());
        QCOMPARE(preview.deleted, 0);
        QCOMPARE(first.qsoCount(), 2);
    }

    void undoPreservesContactsAddedDuringProcessing()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("live-undo.sqlite"));
        qint64 liveFirst = 0, liveSecond = 0;
        {
            LogDatabase undoDb, liveDb;
            QVERIFY(undoDb.open(path));
            QVERIFY(liveDb.open(path));
            QByteArray adif;
            for (int i = 0; i < 130; ++i) {
                const QByteArray time = QTime(9, 0).addSecs(i * 60).toString(QStringLiteral("hhmm")).toLatin1();
                const QByteArray call = QStringLiteral("K%1").arg(i, 4, 10, QLatin1Char('0')).toLatin1();
                adif += "<CALL:5>" + call + "<QSO_DATE:8>20260101<TIME_ON:4>" + time
                    + "<BAND:3>20m<MODE:2>CW<EOR>";
            }
            const auto imported = undoDb.importAdif(adif);
            QCOMPARE(imported.inserted, 130);
            const auto preview = undoDb.undoLatestImport({}, true);
            QCOMPARE(preview.eligible, 130);
            QCOMPARE(undoDb.qsoCount(), 130);
            const auto result = undoDb.undoLatestImport([&](int done, int total) {
                if (total == 130 && (done == 1 || done == 128)) {
                    const QString call = done == 1 ? QStringLiteral("K1LIVE") : QStringLiteral("K2LIVE");
                    const auto inserted = liveDb.insertQso(AdifRecord{{"CALL", call}, {"QSO_DATE", "20260102"},
                        {"TIME_ON", "1200"}, {"BAND", "20m"}, {"MODE", "CW"}}, "radio");
                    if (done == 1) liveFirst = inserted.id; else liveSecond = inserted.id;
                }
                return true;
            }, false, preview.batchId, preview.batchUuid, preview.journalRevision);
            QVERIFY(liveFirst > 0);
            QVERIFY(liveSecond > 0);
            QVERIFY2(result.errors.isEmpty(), qPrintable(result.errors.join(QStringLiteral("; "))));
            QCOMPARE(result.deleted, 130);
            QCOMPARE(result.failed, 0);
            QCOMPARE(undoDb.qsoCount(), 2);
            for (qint64 id : imported.insertedIds) QVERIFY(undoDb.meta(id)->deleted);
            QVERIFY(!undoDb.meta(liveFirst)->deleted);
            QVERIFY(!undoDb.meta(liveSecond)->deleted);
        }
        LogDatabase reopened;
        QVERIFY(reopened.open(path));
        QCOMPARE(reopened.qsoCount(), 2);
        QCOMPARE(reopened.record(liveFirst)->value(QStringLiteral("CALL")), QStringLiteral("K1LIVE"));
        QCOMPARE(reopened.record(liveSecond)->value(QStringLiteral("CALL")), QStringLiteral("K2LIVE"));
    }

    void journalRevisionTracksAndRollsBackMembershipChanges()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const auto imported = db.importAdif("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>");
        QCOMPARE(imported.inserted, 1);
        QSqlQuery q(db.connection());
        const auto revision = [&q]() -> qint64 {
            if (!q.exec("SELECT journal_revision FROM import_batch ORDER BY id DESC LIMIT 1") || !q.next()) return -1;
            const qint64 value = q.value(0).toLongLong();
            q.finish();
            return value;
        };
        const qint64 initial = revision();
        QVERIFY(initial >= 1);
        QSqlDatabase sql = db.connection();
        QVERIFY(sql.transaction());
        QVERIFY(q.exec("UPDATE import_qso SET baseline_hash=baseline_hash"));
        QCOMPARE(revision(), initial + 1);
        QVERIFY(sql.rollback());
        QCOMPARE(revision(), initial);
        QVERIFY(q.exec("UPDATE import_qso SET baseline_hash=baseline_hash"));
        QCOMPARE(revision(), initial + 1);
        QVERIFY(q.exec("DELETE FROM import_qso"));
        QCOMPARE(revision(), initial + 2);
    }

    void schema13UpgradeAddsJournalPagingIndex()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("v13.sqlite"));
        {
            LogDatabase db;
            QVERIFY(db.open(path));
            QCOMPARE(db.importAdif("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>").inserted, 1);
            QSqlQuery q(db.connection());
            QVERIFY(q.exec("DROP INDEX idx_import_qso_page"));
            QVERIFY(q.exec("DELETE FROM schema_version WHERE version >= 14"));
            QVERIFY(q.exec("INSERT INTO schema_version(version) VALUES (13)"));
        }
        {
            LogDatabase db;
            QVERIFY2(db.open(path), qPrintable(db.lastError()));
            QCOMPARE(db.schemaVersion(), kSchemaVersion);
            QSqlQuery q(db.connection());
            QVERIFY(q.exec("SELECT COUNT(*) FROM sqlite_master WHERE type='index' AND name='idx_import_qso_page'"));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toInt(), 1);
            QVERIFY(q.exec("EXPLAIN QUERY PLAN SELECT qso_id,qso_uuid,imported_revision,baseline_hash FROM import_qso "
                           "WHERE batch_id=1 AND (qso_id>0 OR (qso_id=0 AND qso_uuid>'')) AND qso_id<=999 "
                           "ORDER BY qso_id,qso_uuid LIMIT 128"));
            QString plan;
            while (q.next()) plan += q.value(3).toString();
            QVERIFY2(plan.contains(QStringLiteral("idx_import_qso_page")), qPrintable(plan));
            const auto undo = db.undoLatestImport();
            QCOMPARE(undo.deleted, 1);
            QCOMPARE(undo.changed, 0);
        }
    }

    void undoPreviewDoesNotChangeDataAndRechecksAfterConfirmation()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const auto imported = db.importAdif(
            "<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>"
            "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>");
        QCOMPARE(imported.inserted, 2);
        const auto preview = db.undoLatestImport({}, true);
        QVERIFY(preview.batchId > 0);
        QVERIFY(!preview.batchUuid.isEmpty());
        QCOMPARE(preview.eligible, 2);
        QCOMPARE(preview.deleted, 0);
        QCOMPARE(db.qsoCount(), 2);
        const auto cancelledPreview = db.undoLatestImport([](int done, int) { return done < 1; }, true);
        QVERIFY(cancelledPreview.cancelled);
        QCOMPARE(cancelledPreview.eligible, 1);
        QCOMPARE(cancelledPreview.deleted, 0);
        QCOMPARE(db.qsoCount(), 2);
        auto edited = db.record(imported.insertedIds.last());
        QVERIFY(edited.has_value());
        edited->set(QStringLiteral("COMMENT"), QStringLiteral("changed after preview"));
        QCOMPARE(db.updateQso(imported.insertedIds.last(), *edited).status, InsertResult::Status::Inserted);
        const auto result = db.undoLatestImport({}, false, preview.batchId, preview.batchUuid, preview.journalRevision);
        QCOMPARE(result.deleted, 1);
        QCOMPARE(result.changed, 1);
        QVERIFY(!db.meta(imported.insertedIds.last())->deleted);
    }

    void benchmarkGuardedImportUndoPreview()
    {
        if (!qEnvironmentVariableIsSet("DECOLOG_BENCH_IMPORT_UNDO_GUARD")) QSKIP("Opt-in synthetic timing comparison");
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("benchmark.sqlite"))); QByteArray adif;
        for (int i=0;i<2000;++i) { const QByteArray call="K"+QByteArray::number(i)+"AAA";
            adif += "<CALL:"+QByteArray::number(call.size())+">"+call+"<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>"; }
        QCOMPARE(db.importAdif(adif).inserted,2000);
        for (int i=0;i<3;++i) for (int guarded=0;guarded<2;++guarded) {
            QElapsedTimer timer; timer.start(); const auto result=db.undoLatestImport({},true,0,{},-1,guarded?db.identity():QString(),guarded?db.openFileIdentity():QByteArray());
            const auto elapsed=timer.elapsed(); QVERIFY2(result.errors.isEmpty(),qPrintable(result.errors.join("; "))); QCOMPARE(result.eligible,2000); QCOMPARE(db.qsoCount(),2000);
            qInfo() << "UNDO_GUARD_BENCH guarded=" << guarded << "sample=" << i << "eligible=" << result.eligible << "elapsed_ms=" << elapsed;
        }
    }
    void importUndoStopsWhenFileChangesBetweenItems()
    {
#ifndef Q_OS_UNIX
        QSKIP("Open-file replacement fixture requires Unix rename semantics");
#else
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("original.sqlite"), clonePath=dir.filePath("clone.sqlite");
        LogDatabase db; QVERIFY(db.open(path));
        QCOMPARE(db.importAdif("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>"
                               "<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>").inserted,2);
        const auto preview=db.undoLatestImport({},true); QCOMPARE(preview.eligible,2); const auto identity=db.identity(); const auto fileIdentity=db.openFileIdentity();
        QSqlQuery q(db.connection()); q.prepare("VACUUM INTO ?"); q.addBindValue(clonePath); QVERIFY2(q.exec(),qPrintable(q.lastError().text()));
        bool replaced=false;
        const auto result=db.undoLatestImport([&](int done,int total) {
            if (done==1 && total==2 && !replaced) { replaced=QFile::rename(path,path+".old") && QFile::rename(clonePath,path); }
            return true;
        },false,preview.batchId,preview.batchUuid,preview.journalRevision,identity,fileIdentity);
        QVERIFY(replaced); QCOMPARE(result.deleted,1); QVERIFY(!result.errors.isEmpty());
#endif
    }
    void importUndoRejectsSameIdentityClone()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("original.sqlite"), clonePath=dir.filePath("clone.sqlite");
        LogDatabase original; QVERIFY(original.open(path));
        QCOMPARE(original.importAdif("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>").inserted,1);
        const auto preview=original.undoLatestImport({},true); QCOMPARE(preview.eligible,1);
        QSqlQuery q(original.connection()); q.prepare("VACUUM INTO ?"); q.addBindValue(clonePath); QVERIFY2(q.exec(),qPrintable(q.lastError().text()));
        LogDatabase clone; QVERIFY(clone.open(clonePath)); QCOMPARE(clone.identity(),original.identity()); QVERIFY(clone.openFileIdentity()!=original.openFileIdentity());
        const auto result=clone.undoLatestImport({},false,preview.batchId,preview.batchUuid,preview.journalRevision,original.identity(),original.openFileIdentity());
        QCOMPARE(result.deleted,0); QVERIFY(!result.errors.isEmpty()); QCOMPARE(clone.qsoCount(),1); QCOMPARE(original.qsoCount(),1);
        const auto ok=original.undoLatestImport({},false,preview.batchId,preview.batchUuid,preview.journalRevision,original.identity(),original.openFileIdentity());
        QCOMPARE(ok.deleted,1); QVERIFY(ok.errors.isEmpty()); QCOMPARE(clone.qsoCount(),1);
    }
    void undoRejectsDifferentLatestBatchAfterPreview()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const auto first = db.importAdif("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>");
        QCOMPARE(first.inserted, 1);
        const auto preview = db.undoLatestImport({}, true);
        const auto second = db.importAdif("<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>");
        QCOMPARE(second.inserted, 1);
        const auto result = db.undoLatestImport({}, false, preview.batchId, preview.batchUuid, preview.journalRevision);
        QCOMPARE(result.deleted, 0);
        QVERIFY(!result.errors.isEmpty());
        QCOMPARE(db.qsoCount(), 2);
    }

    void undoRejectsDifferentBatchUuidEvenWhenLocalIdsMatch()
    {
        LogDatabase first, second;
        QVERIFY(first.open(":memory:"));
        QVERIFY(second.open(":memory:"));
        QCOMPARE(first.importAdif("<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>").inserted, 1);
        QCOMPARE(second.importAdif("<CALL:5>K1BBB<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>").inserted, 1);
        const auto firstPreview = first.undoLatestImport({}, true);
        const auto secondPreview = second.undoLatestImport({}, true);
        QCOMPARE(firstPreview.batchId, secondPreview.batchId);
        QVERIFY(firstPreview.batchUuid != secondPreview.batchUuid);
        const auto wrong = second.undoLatestImport({}, false, firstPreview.batchId, firstPreview.batchUuid,
                                                    firstPreview.journalRevision);
        QCOMPARE(wrong.deleted, 0);
        QVERIFY(!wrong.errors.isEmpty());
        QCOMPARE(second.qsoCount(), 1);
    }

    void upgradeFromSchema11PreservesExistingQso()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("v11.sqlite"));
        qint64 id = 0;
        QString uuid;
        {
            LogDatabase db;
            QVERIFY(db.open(path));
            id = db.insertQso({{"CALL", "K1OLD"}, {"QSO_DATE", "20260101"}, {"TIME_ON", "1000"},
                               {"BAND", "20m"}, {"MODE", "CW"}}, "radio").id;
            QVERIFY(id > 0);
            uuid = db.meta(id)->uuid;
            QSqlQuery q(db.connection());
            QVERIFY(q.exec("DROP TABLE import_qso"));
            QVERIFY(q.exec("DROP TABLE import_batch"));
            QVERIFY(q.exec("DELETE FROM schema_version WHERE version >= 12"));
            QVERIFY(q.exec("INSERT INTO schema_version (version) VALUES (11)"));
        }
        {
            LogDatabase db;
            QVERIFY2(db.open(path), qPrintable(db.lastError()));
            QCOMPARE(db.schemaVersion(), kSchemaVersion);
            QCOMPARE(db.qsoCount(), 1);
            QCOMPARE(db.meta(id)->uuid, uuid);
            QSqlQuery q(db.connection());
            QVERIFY2(q.exec("SELECT COUNT(*) FROM import_qso"), qPrintable(q.lastError().text()));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toInt(), 0);
        }
    }

    void failedImportCommitDoesNotReportRolledBackQsos()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("import.sqlite"));
        LogDatabase db;
        QVERIFY(db.open(path));
        const auto existing = db.insertQso({{"CALL", "K1OLD"}, {"QSO_DATE", "20260101"},
                                            {"TIME_ON", "0900"}, {"BAND", "20m"}, {"MODE", "CW"}}, "test");
        QVERIFY(existing.id > 0);
        QSqlQuery q(db.connection());
        QVERIFY(q.exec("CREATE TABLE test_parent (id INTEGER PRIMARY KEY)"));
        QVERIFY(q.exec("CREATE TABLE test_child (parent_id INTEGER REFERENCES test_parent(id) DEFERRABLE INITIALLY DEFERRED)"));
        QVERIFY(q.exec("CREATE TRIGGER fail_import_commit AFTER INSERT ON qso BEGIN INSERT INTO test_child VALUES (999); END"));
        const auto result = db.importAdif("<CALL:5>K1NEW<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>");
        QCOMPARE(result.inserted, 0);
        QVERIFY(result.insertedIds.isEmpty());
        QVERIFY(!result.errors.isEmpty());
        QCOMPARE(db.qsoCount(), 1);
        QVERIFY(q.exec("SELECT COUNT(*) FROM import_qso"));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toInt(), 0);
        QVERIFY(db.record(existing.id).has_value());
        QVERIFY(q.exec("DROP TRIGGER fail_import_commit"));
        const auto retry = db.importAdif("<CALL:5>K1NEW<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>");
        QCOMPARE(retry.inserted, 1);
        QCOMPARE(db.qsoCount(), 2);
        q = QSqlQuery();
        db.close();
        QVERIFY(db.open(path));
        QCOMPARE(db.qsoCount(), 2);
        QVERIFY(db.record(existing.id).has_value());
    }

    void failedLaterImportBatchPreservesOnlyCommittedIds()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        QSqlQuery q(db.connection());
        QVERIFY(q.exec("CREATE TABLE test_parent (id INTEGER PRIMARY KEY)"));
        QVERIFY(q.exec("CREATE TABLE test_child (parent_id INTEGER REFERENCES test_parent(id) DEFERRABLE INITIALLY DEFERRED)"));
        QVERIFY(q.exec("CREATE TRIGGER fail_later_commit AFTER INSERT ON qso WHEN NEW.call = 'K1BAD' BEGIN INSERT INTO test_child VALUES (999); END"));
        QList<int> progress;
        qint64 independentId = 0;
        const auto result = db.importAdif(
            "<CALL:6>K1GOOD<QSO_DATE:8>20260101<TIME_ON:4>0900<BAND:3>20m<MODE:2>CW<EOR>"
            "<CALL:5>K1BAD<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>",
            "import", 0, [&progress, &db, &independentId](int done, int) {
                progress << done;
                if (done == 1)
                    independentId = db.insertQso({{"CALL", "K1LIVE"}, {"QSO_DATE", "20260101"},
                                                  {"TIME_ON", "0950"}, {"BAND", "20m"}, {"MODE", "CW"}}, "radio").id;
            }, 1);
        QCOMPARE(result.inserted, 1);
        QCOMPARE(result.insertedIds.size(), 1);
        QVERIFY(independentId > 0);
        QCOMPARE(db.qsoCount(), 2);
        QVERIFY(db.record(independentId).has_value());
        QCOMPARE(db.record(result.insertedIds.first())->value("CALL"), QString("K1GOOD"));
        QCOMPARE(progress, QList<int>{1});
        QVERIFY(!result.errors.isEmpty());
        QVERIFY(q.exec("SELECT COUNT(*), MIN(qso_id) FROM import_qso"));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toInt(), 1);
        QCOMPARE(q.value(1).toLongLong(), result.insertedIds.first());
    }

    void importRefusesAnAlreadyActiveTransaction()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        QSqlDatabase sql = db.connection();
        QVERIFY(sql.transaction());
        const auto result = db.importAdif("<CALL:5>K1NEW<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<EOR>");
        QCOMPARE(result.inserted, 0);
        QVERIFY(result.insertedIds.isEmpty());
        QVERIFY(!result.errors.isEmpty());
        QCOMPARE(db.qsoCount(), 0);
        QVERIFY(sql.rollback());
    }

    void failedQslWriteDoesNotLeaveUnreportedImportedQso()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        QSqlQuery q(db.connection());
        QVERIFY(q.exec("CREATE TRIGGER fail_qsl_import BEFORE INSERT ON qsl_status BEGIN SELECT RAISE(ABORT, 'injected QSL failure'); END"));
        const auto result = db.importAdif("<CALL:5>K1NEW<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW<LOTW_QSL_RCVD:1>Y<EOR>");
        QCOMPARE(result.inserted, 0);
        QCOMPARE(result.invalid, 1);
        QVERIFY(!result.errors.isEmpty());
        QCOMPARE(db.qsoCount(), 0);
    }

    void batchedTagAndDeletePreserveHistoryAndRemoteQueue()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        QList<qint64> ids;
        for (int i = 0; i < 205; ++i) {
            const auto result = db.insertQso({{"CALL", QStringLiteral("K%1ABC").arg(i)},
                {"QSO_DATE", "20261118"}, {"TIME_ON", "1200"}, {"BAND", "20m"}, {"MODE", "FT8"}}, "test");
            QVERIFY(result.id > 0);
            ids << result.id;
        }
        QList<int> progress;
        const auto tagged = db.setTagBatch(ids, "Field Day", true, [&](int done, int total) {
            QCOMPARE(total, 205);
            progress << done;
        });
        QCOMPARE(tagged.changed, 205);
        QCOMPARE(tagged.failed, 0);
        QCOMPARE(tagged.changedIds, ids);
        QVERIFY(progress.size() >= 3);
        QCOMPARE(progress.last(), 205);
        for (int i = 1; i < progress.size(); ++i) QVERIFY(progress.at(i) > progress.at(i - 1));
        QCOMPARE(db.record(ids.first())->value("APP_DECOLOG_TAGS"), QString("Field Day"));
        QCOMPARE(db.history(ids.first()).size(), 1);
        const auto unchanged = db.setTagBatch(ids, "field day", true);
        QCOMPARE(unchanged.changed, 0);
        QCOMPARE(unchanged.unchanged, 205);

        QslState crx; crx.service = "crx"; crx.sent = "Y"; crx.remoteId = "7:123";
        QVERIFY(db.setQslState(ids.first(), crx));
        const auto deleted = db.softDeleteBatch({ids.first(), ids.last()});
        QCOMPARE(deleted.changed, 2);
        QCOMPARE(deleted.failed, 0);
        QCOMPARE(deleted.changedIds, (QList<qint64>{ids.first(), ids.last()}));
        QCOMPARE(deleted.pendingServices, QStringList({"crx"}));
        QVERIFY(db.meta(ids.first())->deleted);
        QCOMPARE(db.history(ids.first()).size(), 2);
        QCOMPARE(db.qslStatus(ids.first()).first().sent, QString("D"));
        QVERIFY(!db.meta(ids.at(1))->deleted);
    }

    void batchedMutationsRollbackIndividualFailures()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        auto add = [&db](const char* call) {
            return db.insertQso({{"CALL", call}, {"QSO_DATE", "20261118"}, {"TIME_ON", "1200"},
                                  {"BAND", "20m"}, {"MODE", "FT8"}}, "test").id;
        };
        const qint64 bad = add("K1BAD");
        const qint64 good = add("K1GOOD");
        QVERIFY(bad > 0 && good > 0);
        QslState crx; crx.service = "crx"; crx.sent = "Y"; crx.remoteId = "7:123";
        QVERIFY(db.setQslState(bad, crx));
        QVERIFY(db.setQslState(good, crx));
        QSqlQuery query(db.connection());
        QVERIFY2(query.exec(QStringLiteral("CREATE TRIGGER fail_delete BEFORE UPDATE OF sent ON qsl_status "
                            "WHEN OLD.qso_id = %1 BEGIN SELECT RAISE(ABORT, 'injected delete failure'); END").arg(bad)),
                 qPrintable(query.lastError().text()));
        auto deleted = db.softDeleteBatch({bad, good});
        QCOMPARE(deleted.changed, 1);
        QCOMPARE(deleted.failed, 1);
        QCOMPARE(deleted.changedIds, QList<qint64>{good});
        QCOMPARE(deleted.pendingServices, QStringList{"crx"});
        QVERIFY(!db.meta(bad)->deleted);
        QCOMPARE(db.meta(bad)->revision, 1);
        QVERIFY(db.history(bad).isEmpty());
        QCOMPARE(db.qslStatus(bad).first().sent, QString("Y"));
        QVERIFY(db.meta(good)->deleted);
        QVERIFY(query.exec(QStringLiteral("DROP TRIGGER fail_delete")));
        QVERIFY2(query.exec(QStringLiteral("CREATE TRIGGER fail_tag BEFORE INSERT ON qsl_status "
                            "WHEN NEW.qso_id = %1 BEGIN SELECT RAISE(ABORT, 'injected tag failure'); END").arg(bad)),
                 qPrintable(query.lastError().text()));
        const auto tagged = db.setTagBatch({bad}, "test", true);
        QCOMPARE(tagged.changed, 0);
        QCOMPARE(tagged.failed, 1);
        QVERIFY(tagged.changedIds.isEmpty());
        QVERIFY(db.record(bad)->value("APP_DECOLOG_TAGS").isEmpty());
        QCOMPARE(db.meta(bad)->revision, 1);
        QVERIFY(db.history(bad).isEmpty());
        QCOMPARE(db.qslStatus(bad).first().sent, QString("Y"));

        // A SQLite ROLLBACK trigger invalidates the entire current chunk.
        // No ID from that chunk may be reported as committed.
        QVERIFY(query.exec(QStringLiteral("DROP TRIGGER fail_tag")));
        const qint64 first = add("K1FIRST");
        const qint64 second = add("K1SECOND");
        QVERIFY2(query.exec(QStringLiteral("CREATE TRIGGER rollback_chunk BEFORE UPDATE ON qso "
                            "WHEN NEW.id = %1 BEGIN SELECT RAISE(ROLLBACK, 'rollback chunk'); END").arg(second)),
                 qPrintable(query.lastError().text()));
        const auto rolledBack = db.softDeleteBatch({first, second});
        QCOMPARE(rolledBack.changed, 0);
        QCOMPARE(rolledBack.failed, 2);
        QVERIFY(rolledBack.changedIds.isEmpty());
        QVERIFY(rolledBack.pendingServices.isEmpty());
        QVERIFY(!db.meta(first)->deleted);
        QCOMPARE(db.meta(first)->revision, 1);
        QVERIFY(db.history(first).isEmpty());
    }

    void batchedMergePreservesHistoryAndRollsBackFailedGroups()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        auto add = [&db](const char* call, const char* time) {
            return db.insertQso({{"CALL", call}, {"QSO_DATE", "20261118"}, {"TIME_ON", time},
                                  {"BAND", "20m"}, {"MODE", "FT8"}}, "test", {}, false, -1, false).id;
        };
        const qint64 keep = add("K1AAA", "1200"), other = add("K1AAA", "1201");
        const qint64 badKeep = add("K1BBB", "1300"), badOther = add("K1BBB", "1301");
        QVERIFY(keep > 0 && other > 0 && badKeep > 0 && badOther > 0);
        QslState eqsl; eqsl.service = "eqsl"; eqsl.sent = "Y"; QVERIFY(db.setQslState(keep, eqsl));
        QslState crx; crx.service = "crx"; crx.sent = "Y"; crx.remoteId = "7:123";
        QVERIFY(db.setQslState(other, crx));
        QVERIFY(db.setQslState(badOther, crx));
        QSqlQuery query(db.connection());
        QVERIFY2(query.exec(QStringLiteral("CREATE TRIGGER fail_merge BEFORE UPDATE OF deleted ON qso "
                            "WHEN NEW.id = %1 BEGIN SELECT RAISE(ABORT, 'injected merge failure'); END").arg(badOther)),
                 qPrintable(query.lastError().text()));
        const auto result = db.mergeBatch({{keep, {other}}, {badKeep, {badOther}}}, {"eqsl", "crx"});
        QCOMPARE(result.keptIds, QList<qint64>{keep});
        QCOMPARE(result.removedIds, QList<qint64>{other});
        QCOMPARE(result.failed, 1);
        QCOMPARE(result.pendingServices, QStringList{"crx"});
        QVERIFY(db.meta(other)->deleted);
        QVERIFY(!db.meta(badOther)->deleted);
        QCOMPARE(db.meta(badKeep)->revision, 1);
        QVERIFY(db.history(badKeep).isEmpty());
        QVERIFY(db.history(badOther).isEmpty());
        bool foundCrx = false;
        for (const QslState& state : db.qslStatus(keep)) {
            if (state.service == QLatin1String("crx")) {
                foundCrx = true;
                QCOMPARE(state.remoteId, QString("7:123"));
                QCOMPARE(state.sent, QString("R"));
            }
        }
        QVERIFY(foundCrx);
        QCOMPARE(db.qslStatus(badOther).first().remoteId, QString("7:123"));

        QVERIFY(query.exec(QStringLiteral("DROP TRIGGER fail_merge")));
        const qint64 queueKeep = add("K1QUE", "1600"), queueOther = add("K1QUE", "1601");
        QVERIFY(db.setQslState(queueKeep, crx));
        QVERIFY2(query.exec(QStringLiteral("CREATE TRIGGER fail_queue BEFORE UPDATE OF sent ON qsl_status "
                            "WHEN NEW.qso_id = %1 AND NEW.sent = 'R' "
                            "BEGIN SELECT RAISE(ABORT, 'queue failure'); END").arg(queueKeep)),
                 qPrintable(query.lastError().text()));
        const auto queueFailed = db.mergeBatch({{queueKeep, {queueOther}}}, {"crx"});
        QCOMPARE(queueFailed.failed, 1);
        QVERIFY(queueFailed.keptIds.isEmpty() && queueFailed.removedIds.isEmpty());
        QVERIFY(queueFailed.errors.join(" ").contains("queue failure"));
        QVERIFY(!db.meta(queueOther)->deleted);
        QVERIFY(db.history(queueKeep).isEmpty());
        QCOMPARE(db.qslStatus(queueKeep).first().sent, QString("Y"));
        QVERIFY(query.exec(QStringLiteral("DROP TRIGGER fail_queue")));
        const qint64 k1 = add("K1CCC", "1400"), o1 = add("K1CCC", "1401");
        const qint64 k2 = add("K1DDD", "1500"), o2 = add("K1DDD", "1501");
        QVERIFY2(query.exec(QStringLiteral("CREATE TRIGGER rollback_merge BEFORE UPDATE OF deleted ON qso "
                            "WHEN NEW.id = %1 BEGIN SELECT RAISE(ROLLBACK, 'rollback merge'); END").arg(o2)),
                 qPrintable(query.lastError().text()));
        const auto undone = db.mergeBatch({{k1, {o1}}, {k2, {o2}}}, {"eqsl", "crx"});
        QVERIFY(undone.keptIds.isEmpty());
        QVERIFY(undone.removedIds.isEmpty());
        QVERIFY(undone.pendingServices.isEmpty());
        QCOMPARE(undone.failed, 2);
        QVERIFY(!db.meta(o1)->deleted && !db.meta(o2)->deleted);
        QCOMPARE(db.meta(k1)->revision, 1);
        QVERIFY(db.history(k1).isEmpty());
    }

    void batchedDeleteDoesNotPublishFailedCommit()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto id = db.insertQso({{"CALL", "K1AAA"}, {"QSO_DATE", "20261118"}, {"TIME_ON", "1200"},
                                      {"BAND", "20m"}, {"MODE", "FT8"}}, "test").id;
        QVERIFY(id > 0);
        QslState crx; crx.service = "crx"; crx.sent = "Y"; crx.remoteId = "7:123";
        QVERIFY(db.setQslState(id, crx));
        QSqlQuery query(db.connection());
        QVERIFY(query.exec("CREATE TABLE fake_parent(id INTEGER PRIMARY KEY)"));
        QVERIFY(query.exec("CREATE TABLE fake_child(parent INTEGER REFERENCES fake_parent(id) DEFERRABLE INITIALLY DEFERRED)"));
        QVERIFY2(query.exec(QStringLiteral("CREATE TRIGGER fail_commit AFTER UPDATE OF deleted ON qso "
                            "WHEN NEW.id = %1 BEGIN INSERT INTO fake_child VALUES(999); END").arg(id)),
                 qPrintable(query.lastError().text()));
        const auto result = db.softDeleteBatch({id});
        QCOMPARE(result.changed, 0);
        QCOMPARE(result.failed, 1);
        QVERIFY(result.changedIds.isEmpty());
        QVERIFY(result.pendingServices.isEmpty());
        QVERIFY(!db.meta(id)->deleted);
        QCOMPARE(db.meta(id)->revision, 1);
        QVERIFY(db.history(id).isEmpty());
        QCOMPARE(db.qslStatus(id).first().sent, QString("Y"));
    }

    void repairDamagedFieldsIsBatchedAndKeepsHistory()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        auto add = [&db](const char* call, const QString& name) {
            return db.insertQso({{"CALL", call}, {"QSO_DATE", "20261118"}, {"TIME_ON", "1200"},
                                  {"BAND", "20m"}, {"MODE", "FT8"}, {"NAME", name}}, "test").id;
        };
        const auto fixed = add("K1FIX", "Broken<NAME");
        const auto emptied = add("K1EMPTY", QString(QChar(0xfffd)));
        const auto unchanged = add("K1UNCH", "Good<NO!");
        const auto failed = add("K1FAIL", "Damaged<QTH");
        QslState eqsl; eqsl.service = "eqsl"; eqsl.sent = "Y";
        QVERIFY(db.setQslState(fixed, eqsl));
        QVERIFY(db.setQslState(failed, eqsl));
        QSqlQuery q(db.connection());
        QVERIFY2(q.exec(QStringLiteral("CREATE TRIGGER fail_repair BEFORE INSERT ON qsl_status "
                         "WHEN NEW.qso_id = %1 BEGIN SELECT RAISE(ABORT, 'repair failure'); END").arg(failed)),
                 qPrintable(q.lastError().text()));
        int progress = 0;
        const auto result = db.repairDamagedFields([&](int done, int total) { progress = done; QCOMPARE(total, 4); });
        QCOMPARE(result.changes.changed, 2);
        QCOMPARE(result.changes.unchanged, 1);
        QCOMPARE(result.changes.failed, 1);
        QCOMPARE(result.emptiedIds, QList<qint64>{emptied});
        QCOMPARE(progress, 4);
        QCOMPARE(db.record(fixed)->value("NAME"), QString("Broken"));
        QVERIFY(db.record(emptied)->value("NAME").isEmpty());
        QCOMPARE(db.record(unchanged)->value("NAME"), QString("Good<NO!"));
        QCOMPARE(db.record(failed)->value("NAME"), QString("Damaged<QTH"));
        QCOMPARE(db.history(fixed).size(), 1);
        QVERIFY(db.history(failed).isEmpty());
        QCOMPARE(db.meta(failed)->revision, 1);
        QCOMPARE(db.qslStatus(failed).first().sent, QString("Y"));
    }

    void genericRecordBatchProtectsHistoryAndQslOnError()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        QList<qint64> ids;
        for (int i = 0; i < 205; ++i) {
            const auto result = db.insertQso({{"CALL", QStringLiteral("K%1XYZ").arg(i)},
                {"QSO_DATE", "20261118"}, {"TIME_ON", "1200"}, {"BAND", "20m"}, {"MODE", "FT8"}}, "test");
            QVERIFY(result.id > 0);
            ids << result.id;
        }
        QslState eqsl; eqsl.service = "eqsl"; eqsl.sent = "Y";
        QVERIFY(db.setQslState(ids.first(), eqsl));
        QVERIFY(db.setQslState(ids.last(), eqsl));
        QSqlQuery q(db.connection());
        QVERIFY2(q.exec(QStringLiteral("CREATE TRIGGER fail_dxcc BEFORE INSERT ON qsl_status "
                         "WHEN NEW.qso_id = %1 BEGIN SELECT RAISE(ABORT, 'dxcc failure'); END").arg(ids.last())),
                 qPrintable(q.lastError().text()));
        int progress = 0;
        const auto result = db.updateRecordsBatch(ids, "dxcc-test", [skip = ids.at(1)](qint64 id, AdifRecord& record) {
            if (id == skip) return false;
            record.set("DXCC", "291");
            record.set("COUNTRY", "United States");
            return true;
        }, [&](int done, int total) { progress = done; QCOMPARE(total, 205); });
        QCOMPARE(result.changed, 203);
        QCOMPARE(result.unchanged, 1);
        QCOMPARE(result.failed, 1);
        QCOMPARE(progress, 205);
        QCOMPARE(db.record(ids.first())->value("DXCC"), QString("291"));
        QCOMPARE(db.qslStatus(ids.first()).first().sent, QString("Y"));
        QCOMPARE(db.history(ids.first()).size(), 1);
        QVERIFY(db.record(ids.at(1))->value("DXCC").isEmpty());
        QVERIFY(db.record(ids.last())->value("DXCC").isEmpty());
        QCOMPARE(db.qslStatus(ids.last()).first().sent, QString("Y"));
        QVERIFY(db.history(ids.last()).isEmpty());
    }

    void schemaIsApplied()
    {
        LogDatabase db;
        QVERIFY2(db.open(":memory:"), qPrintable(db.lastError()));
        QCOMPARE(db.schemaVersion(), kSchemaVersion);
        QCOMPARE(db.qsoCount(), 0);
    }

    void apiIdempotencySurvivesReopenAndRejectsBodyChanges()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("api.sqlite"));
        const ApiIdempotencyRecord stored{"body-a", 201, "application/json", "{\"ok\":true}",
                                          QDateTime::currentDateTimeUtc().toString(Qt::ISODate)};
        {
            LogDatabase db;
            QVERIFY(db.open(path));
            QVERIFY(db.saveApiIdempotency(QStringLiteral("retry-1"), stored));
            const auto found = db.apiIdempotency(QStringLiteral("retry-1"));
            QVERIFY(found);
            QCOMPARE(found->requestBody, stored.requestBody);
            QCOMPARE(found->responseBody, stored.responseBody);
        }
        {
            LogDatabase reopened;
            QVERIFY(reopened.open(path));
            const auto found = reopened.apiIdempotency(QStringLiteral("retry-1"));
            QVERIFY(found);
            QCOMPARE(found->status, 201);
            QCOMPARE(found->contentType, QByteArray("application/json"));
            QVERIFY(!reopened.apiIdempotency(QStringLiteral("missing")));
            QVERIFY(found->requestBody != QByteArray("body-b"));
        }
    }

    void lotwGridObservationMigrationPreservesExistingLog()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("legacy.sqlite");
        {
            LogDatabase db; QVERIFY(db.open(path));
            QVERIFY(db.insertQso(AdifRecord{{"CALL","K1ABC"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id>0);
            QSqlQuery q(db.connection()); QVERIFY(q.exec("DROP TABLE lotw_grid_match_context")); QVERIFY(q.exec("DROP TABLE lotw_grid_observation")); QVERIFY(q.exec("DELETE FROM schema_version WHERE version>=31"));
        }
        LogDatabase db; QVERIFY2(db.open(path),qPrintable(db.lastError())); QCOMPARE(db.schemaVersion(),kSchemaVersion); QCOMPARE(db.qsoCount(),qint64(1));
        QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT COUNT(*) FROM lotw_grid_observation")); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),0);
    }

    void lotwContextMigrationPreservesObservations()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("schema31.sqlite");
        {
            LogDatabase db; QVERIFY(db.open(path));
            const auto id=db.insertQso(AdifRecord{{"CALL","K1ABC"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id;
            QVERIFY(id>0); QString error; QVERIFY(db.recordLotwGridObservation(id,"FN42","",&error));
            QSqlQuery q(db.connection()); QVERIFY(q.exec("DROP TABLE lotw_grid_match_context")); QVERIFY(q.exec("DELETE FROM schema_version WHERE version>=32"));
        }
        LogDatabase db; QVERIFY2(db.open(path),qPrintable(db.lastError())); QCOMPARE(db.schemaVersion(),kSchemaVersion);
        QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT grid FROM lotw_grid_observation")); QVERIFY(q.next()); QCOMPARE(q.value(0).toString(),QString("FN42"));
        QVERIFY(q.exec("SELECT COUNT(*) FROM lotw_grid_match_context")); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),0);
    }

    void lotwContextHistoryIndexMigration()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("schema32.sqlite");
        {
            LogDatabase db; QVERIFY(db.open(path)); QSqlQuery q(db.connection());
            QVERIFY(q.exec("DROP INDEX idx_lotw_grid_match_latest"));
            QVERIFY(q.exec("DELETE FROM schema_version WHERE version>=33"));
        }
        LogDatabase db; QVERIFY2(db.open(path),qPrintable(db.lastError())); QCOMPARE(db.schemaVersion(),kSchemaVersion);
        QSqlQuery q(db.connection()); QVERIFY(q.exec("EXPLAIN QUERY PLAN SELECT distance_seconds FROM lotw_grid_match_context WHERE observation_id=1 ORDER BY id DESC LIMIT 1"));
        QStringList plan; while (q.next()) plan << q.value(3).toString();
        QVERIFY2(plan.join(' ').contains("idx_lotw_grid_match_latest"),qPrintable(plan.join(' ')));
        QVERIFY(!plan.join(' ').contains("TEMP B-TREE"));
    }

    void lotwObservationLinkMigrationPreservesData()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("schema33.sqlite");
        { LogDatabase db; QVERIFY(db.open(path)); const auto id=db.insertQso(AdifRecord{{"CALL","K1ABC"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture").id;
          QVERIFY(id>0); QString error; QVERIFY(db.recordLotwGridObservation(id,"FN42","",&error)); QSqlQuery q(db.connection());
          QVERIFY(q.exec("DROP TABLE lotw_grid_observation_link")); QVERIFY(q.exec("DELETE FROM schema_version WHERE version>=34")); }
        LogDatabase db; QVERIFY2(db.open(path),qPrintable(db.lastError())); QCOMPARE(db.schemaVersion(),kSchemaVersion);
        QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT grid FROM lotw_grid_observation")); QVERIFY(q.next()); QCOMPARE(q.value(0).toString(),QString("FN42"));
        QVERIFY(q.exec("SELECT COUNT(*) FROM lotw_grid_observation_link")); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),0);
    }

    void apiIdempotencyMigrationPreservesLegacyAndRequestContext()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("api-context.sqlite"));
        {
            LogDatabase db; QVERIFY(db.open(path));
            QVERIFY(db.saveApiIdempotency(QStringLiteral("legacy"), {"body", 201, "application/json", "{}", {}}));
            QSqlQuery q(db.connection());
            QVERIFY(q.exec(QStringLiteral("ALTER TABLE api_idempotency DROP COLUMN request_format")));
            QVERIFY(q.exec(QStringLiteral("ALTER TABLE api_idempotency DROP COLUMN request_app")));
            QVERIFY(q.exec(QStringLiteral("DELETE FROM schema_version WHERE version>=30")));
        }
        {
            LogDatabase db; QVERIFY2(db.open(path), qPrintable(db.lastError()));
            QCOMPARE(db.schemaVersion(), kSchemaVersion);
            const auto legacy = db.apiIdempotency(QStringLiteral("legacy"));
            QVERIFY(legacy); QVERIFY(!legacy->requestFormat); QVERIFY(!legacy->requestApp);
            const ApiIdempotencyRecord modern{"body", 201, "application/json", "{}", {}, QByteArray("adif"), QByteArray("tester")};
            QVERIFY(db.saveApiIdempotency(QStringLiteral("modern"), modern));
            auto changed = modern; changed.requestApp = QByteArray("other");
            QVERIFY(!db.saveApiIdempotency(QStringLiteral("modern"), changed));
        }
        {
            LogDatabase db; QVERIFY(db.open(path));
            const auto modern = db.apiIdempotency(QStringLiteral("modern"));
            QVERIFY(modern); QVERIFY(modern->requestFormat); QVERIFY(modern->requestApp);
            QCOMPARE(*modern->requestFormat, QByteArray("adif"));
            QCOMPARE(*modern->requestApp, QByteArray("tester"));
        }
    }

    void expiredApiIdempotencyEntryIsRemovedOnLookup()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const ApiIdempotencyRecord expired{"body", 201, "application/json", "{}",
                                          QStringLiteral("2020-01-01T00:00:00Z")};
        QVERIFY(db.saveApiIdempotency(QStringLiteral("expired"), expired));
        QVERIFY(!db.apiIdempotency(QStringLiteral("expired")));
        QSqlQuery q(db.connection());
        QVERIFY(q.exec(QStringLiteral("SELECT COUNT(*) FROM api_idempotency WHERE key = 'expired'")));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toInt(), 0);
    }

    void apiIdempotencyKeepsTheFirstWriter()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const ApiIdempotencyRecord first{"body-a", 201, "application/json", "{\"id\":1}", {}};
        const ApiIdempotencyRecord second{"body-b", 201, "application/json", "{\"id\":2}", {}};
        QVERIFY(db.saveApiIdempotency(QStringLiteral("race"), first));
        QVERIFY(!db.saveApiIdempotency(QStringLiteral("race"), second));
        const auto stored = db.apiIdempotency(QStringLiteral("race"));
        QVERIFY(stored);
        QCOMPARE(stored->requestBody, QByteArray("body-a"));
        QCOMPARE(stored->responseBody, QByteArray("{\"id\":1}"));
    }

    void apiIdempotencyReservationSurvivesRestartAndHasOneOwner()
    {
        QTemporaryDir dir; const QString path=dir.filePath("reservation.sqlite");
        const ApiIdempotencyRecord pending{"body",0,"application/json","owner-a", "2020-01-01T00:00:00Z",QByteArray("adif"),QByteArray("test")};
        { LogDatabase db, other; QVERIFY(db.open(path)); QVERIFY(other.open(path)); QVERIFY(db.claimApiIdempotency("key",pending));
          QVERIFY(!other.claimApiIdempotency("key",pending)); }
        LogDatabase db; QVERIFY(db.open(path)); const auto found=db.apiIdempotency("key");
        QVERIFY(found); QCOMPARE(found->status,0); QCOMPARE(found->responseBody,QByteArray("owner-a"));
        const ApiIdempotencyRecord final{"body",201,"application/json","{\"ok\":true}",{},QByteArray("adif"),QByteArray("test")};
        QVERIFY(!db.finishApiIdempotency("key","owner-b",final));
        QVERIFY(db.finishApiIdempotency("key","owner-a",final));
        QVERIFY(!db.finishApiIdempotency("key","owner-a",final));
        QCOMPARE(db.apiIdempotency("key")->status,201);
    }

    void apiJournalAndQsoCanShareAnOuterTransaction()
    {
        QTemporaryDir dir; const QString path=dir.filePath("atomic.sqlite");
        LogDatabase db, observer; QVERIFY(db.open(path)); QVERIFY(observer.open(path));
        const ApiIdempotencyRecord pending{"body",0,"application/json","owner",{},QByteArray("adif"),QByteArray("test")};
        const ApiIdempotencyRecord final{"body",201,"application/json","{\"ok\":true}",{},QByteArray("adif"),QByteArray("test")};
        const AdifRecord contact{{"CALL","K1ABC"},{"QSO_DATE","20261212"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"}};
        const auto count=[&](const QString& table) {
            QSqlQuery q(observer.connection()); if (!q.exec("SELECT COUNT(*) FROM "+table) || !q.next()) return -1;
            return q.value(0).toInt();
        };
        QVERIFY(db.connection().transaction());
        QVERIFY(db.claimApiIdempotency("atomic",pending));
        QVERIFY(db.insertQso(contact,"api").id>0);
        QCOMPARE(count("qso"),0); QCOMPARE(count("api_idempotency"),0);
        QVERIFY(!db.finishApiIdempotency("atomic","wrong-owner",final));
        QVERIFY(db.connection().rollback());
        QCOMPARE(count("qso"),0); QCOMPARE(count("api_idempotency"),0);
        QVERIFY(db.connection().transaction());
        QVERIFY(db.claimApiIdempotency("atomic",pending));
        QVERIFY(db.insertQso(contact,"api").id>0);
        QVERIFY(db.finishApiIdempotency("atomic","owner",final));
        QCOMPARE(count("qso"),0); QCOMPARE(count("api_idempotency"),0);
        QVERIFY(db.connection().commit());
        QCOMPARE(count("qso"),1); QCOMPARE(count("api_idempotency"),1);
        QCOMPARE(observer.apiIdempotency("atomic")->status,201);
    }

    void pendingApiDispatchesArePagedAndDoNotExposeKeys()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const AdifRecord contact{{"CALL","K1ABC"},{"QSO_DATE","20261212"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"}};
        const auto inserted=db.insertQso(contact,"api"); QVERIFY(inserted.id>0);
        for (int i=0;i<51;++i)
            QVERIFY(db.stageApiPostCommit(QStringLiteral("secret-%1").arg(i),"owner",{inserted.id}));
        const auto first=db.pendingApiDispatches(); QVERIFY(first.value("error").toString().isEmpty());
        const auto rows=first.value("rows").toList(); QCOMPARE(rows.size(),50); QVERIFY(first.value("hasMore").toBool());
        const auto row=rows.first().toMap(); QCOMPARE(row.value("contactCount").toInt(),1);
        QCOMPARE(row.value("contacts").toList().first().toMap().value("id").toString(),QString::number(inserted.id));
        const auto current=row.value("contacts").toList().first().toMap();
        QCOMPARE(current.value("call").toString(),QString("K1ABC")); QCOMPARE(current.value("state").toString(),QString("current"));
        QSqlQuery change(db.connection()); QVERIFY(change.exec(QStringLiteral("UPDATE qso SET call='K1NEW',revision=revision+1 WHERE id=%1").arg(inserted.id)));
        auto updated=db.pendingApiDispatches().value("rows").toList().first().toMap().value("contacts").toList().first().toMap();
        QCOMPARE(updated.value("call").toString(),QString("K1NEW")); QCOMPARE(updated.value("state").toString(),QString("changed"));
        QVERIFY(change.exec(QStringLiteral("UPDATE qso SET deleted=1 WHERE id=%1").arg(inserted.id)));
        updated=db.pendingApiDispatches().value("rows").toList().first().toMap().value("contacts").toList().first().toMap();
        QCOMPARE(updated.value("state").toString(),QString("deleted"));
        QVERIFY(change.exec(QStringLiteral("UPDATE qso SET uuid='replacement' WHERE id=%1").arg(inserted.id)));
        updated=db.pendingApiDispatches().value("rows").toList().first().toMap().value("contacts").toList().first().toMap();
        QCOMPARE(updated.value("state").toString(),QString("missing")); QVERIFY(!updated.contains("call"));
        QVERIFY(!QString::fromUtf8(QJsonDocument::fromVariant(first).toJson()).contains("secret-"));
        const auto next=db.pendingApiDispatches(first.value("nextCursor").toString());
        QCOMPARE(next.value("rows").toList().size(),1); QVERIFY(!next.value("hasMore").toBool());
        QVERIFY(!db.pendingApiDispatches("-1").value("error").toString().isEmpty());
        QSqlQuery q(db.connection()); QVERIFY(q.exec(QStringLiteral("UPDATE api_postcommit_pending SET qso_json='invalid' WHERE rowid=1")));
        QVERIFY(!db.pendingApiDispatches().value("error").toString().isEmpty());
    }

    void pendingApiDispatchReviewChecksLockAndPreservesReplay()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("review.sqlite")));
        const AdifRecord contact{{"CALL","K1ABC"},{"QSO_DATE","20261212"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"}};
        const auto inserted=db.insertQso(contact,"api"); QVERIFY(inserted.id>0);
        const ApiIdempotencyRecord saved{"body",201,"application/json","{}",QStringLiteral("2020-01-01T00:00:00Z")};
        QVERIFY(db.saveApiIdempotency("secret",saved)); QVERIFY(db.stageApiPostCommit("secret","owner",{inserted.id}));
        const auto row=db.pendingApiDispatches().value("rows").toList().first().toMap();
        const QString id=row.value("rowId").toString(), token=row.value("reviewToken").toString();
        QVERIFY(!token.isEmpty()); QString error;
        QLockFile lock(db.apiIdempotencyLockPath("secret")); QVERIFY(lock.tryLock(0));
        QVERIFY(!db.acknowledgeApiDispatch(id,token,&error)); QCOMPARE(db.apiPostCommitPendingCount("secret"),1);
        lock.unlock(); QVERIFY(!db.acknowledgeApiDispatch(id,QString(64,'0'),&error));
        QCOMPARE(db.apiPostCommitPendingCount("secret"),1); QVERIFY(db.apiIdempotency("secret"));
        QVERIFY(db.acknowledgeApiDispatch(id,token,&error)); QCOMPARE(db.apiPostCommitPendingCount("secret"),0);
        const auto retained=db.apiIdempotency("secret"); QVERIFY(retained); QCOMPARE(retained->status,201);
        QVERIFY(retained->createdAt>QStringLiteral("2020-01-01T00:00:00Z"));
        QVERIFY(!db.acknowledgeApiDispatch(id,token,&error)); QCOMPARE(db.qsoCount(),qint64(1));
    }

    void unresolvedApiReviewDoesNotExposeKeysOrBodies()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const QByteArray body="<CALL:5>K1ABC<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW<EOR>";
        QVERIFY(db.claimApiIdempotency("private-key",{body,0,"application/json","private-owner",{},QByteArray("adif"),QByteArray("test-app")}));
        const auto result=db.unresolvedApiRequests(); QVERIFY(result.value("error").toString().isEmpty());
        const auto rows=result.value("rows").toList(); QCOMPARE(rows.size(),1);
        const auto row=rows.first().toMap(); QCOMPARE(row.value("source").toString(),QString("test-app"));
        QCOMPARE(row.value("contacts").toList().first().toMap().value("call").toString(),QString("K1ABC"));
        const auto json=QJsonDocument::fromVariant(result).toJson();
        QVERIFY(!json.contains("private-key")); QVERIFY(!json.contains("private-owner")); QVERIFY(!json.contains(body));
        const QByteArray wrapped=QJsonDocument(QJsonObject{{"adif",QString::fromUtf8(body)}}).toJson();
        QVERIFY(db.claimApiIdempotency("json-key",{wrapped,0,"application/json","owner",{},QByteArray("json"),QByteArray("client")}));
        const QByteArray large(65537,'x');
        QVERIFY(db.claimApiIdempotency("large-key",{large,0,"application/json","owner",{},QByteArray("adif"),QByteArray("client")}));
        const auto extra=db.unresolvedApiRequests().value("rows").toList(); QCOMPARE(extra.size(),3);
        bool sawJson=false, sawLarge=false;
        for (const auto& item:extra) { const auto entry=item.toMap();
            if (entry.value("truncated").toBool()) { sawLarge=true; QVERIFY(entry.value("contacts").toList().isEmpty()); }
            else if (entry.value("source").toString()=="client") { sawJson=true; QCOMPARE(entry.value("contacts").toList().first().toMap().value("call").toString(),QString("K1ABC")); }
        }
        QVERIFY(sawJson && sawLarge);
        QSqlQuery q(db.connection()); QVERIFY(q.exec("ALTER TABLE api_idempotency RENAME TO api_idempotency_missing"));
        QVERIFY(!db.unresolvedApiRequests().value("error").toString().isEmpty());
    }

    void unresolvedApiReviewSupportsStablePagination()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const ApiIdempotencyRecord pending{"<CALL:5>K1ABC<EOR>",0,"application/json","owner",{},QByteArray("adif"),QByteArray("test")};
        for (int i=0;i<55;++i) QVERIFY(db.claimApiIdempotency(QString("key-%1").arg(i,2,10,QLatin1Char('0')),pending));
        const auto first=db.unresolvedApiRequests(); QCOMPARE(first.value("rows").toList().size(),50);
        QVERIFY(first.value("hasMore").toBool()); QVERIFY(!first.value("nextCursor").toString().isEmpty());
        const auto second=db.unresolvedApiRequests(first.value("nextCursor").toString());
        QCOMPARE(second.value("rows").toList().size(),5); QVERIFY(!second.value("hasMore").toBool());
        const auto firstRow=first.value("rows").toList().first().toMap().value("fingerprint").toString();
        const auto secondRow=second.value("rows").toList().first().toMap().value("fingerprint").toString();
        QVERIFY(!firstRow.isEmpty() && firstRow!=secondRow);
        QCOMPARE(db.unresolvedApiRequests().value("rows").toList().first().toMap().value("fingerprint").toString(),firstRow);
        QVERIFY(!db.unresolvedApiRequests("-1").value("error").toString().isEmpty());
        QVERIFY(!db.unresolvedApiRequests("not-a-cursor").value("error").toString().isEmpty());
    }

    void incompleteApiReviewCannotBeMarkedReviewed()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("api.sqlite")));
        QByteArray body;
        for (int i=0;i<11;++i) body+="<CALL:5>K1ABC<EOR>";
        QVERIFY(db.claimApiIdempotency("eleven",{body,0,"application/json","owner",{},QByteArray("adif"),QByteArray("test")}));
        const auto row=db.unresolvedApiRequests().value("rows").toList().first().toMap();
        QVERIFY(row.value("truncated").toBool());
        QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT key,created_at,request_app,request_format,request_body,response_body FROM api_idempotency WHERE key='eleven'")); QVERIFY(q.next());
        QByteArray tokenBytes; QDataStream stream(&tokenBytes,QIODevice::WriteOnly);
        stream << q.value(0).toString() << q.value(1).toString() << q.value(2).toByteArray()
               << q.value(3).toByteArray() << q.value(4).toByteArray() << q.value(5).toByteArray();
        const QString oldToken=QString::fromLatin1(QCryptographicHash::hash(tokenBytes,QCryptographicHash::Sha256).toHex());
        QString error; QVERIFY(!db.markApiRequestReviewed(row.value("rowId").toString(),oldToken,&error));
        QVERIFY(row.value("reviewToken").toString().isEmpty());
        QVERIFY(!error.isEmpty()); QCOMPARE(db.apiIdempotency("eleven")->status,0);
        QVERIFY(db.claimApiIdempotency("incomplete",{"<CALL:5>K1ABC<EOR><CALL:5>K2",0,"application/json","owner",{},QByteArray("adif"),QByteArray("test")}));
        const auto entries=db.unresolvedApiRequests().value("rows").toList(); QCOMPARE(entries.size(),2);
        const auto malformed=entries.last().toMap();
        QVERIFY(malformed.value("truncated").toBool()); QVERIFY(malformed.value("reviewToken").toString().isEmpty());
        QCOMPARE(db.apiIdempotency("incomplete")->status,0);
        const QByteArray ten=body.left(body.size()-QByteArray("<CALL:5>K1ABC<EOR>").size());
        QVERIFY(db.claimApiIdempotency("ten",{ten,0,"application/json","owner",{},QByteArray("adif"),QByteArray("test")}));
        const auto valid=db.unresolvedApiRequests().value("rows").toList().last().toMap();
        QVERIFY(!valid.value("truncated").toBool()); QCOMPARE(valid.value("contacts").toList().size(),10);
        QVERIFY(!valid.value("reviewToken").toString().isEmpty());
        QVERIFY2(db.markApiRequestReviewed(valid.value("rowId").toString(),valid.value("reviewToken").toString(),&error),qPrintable(error));
        QCOMPARE(db.apiIdempotency("ten")->status,-1);
    }

    void apiReviewRejectsTruncatedContactFields()
    {
        QTemporaryDir dir; LogDatabase db; QVERIFY(db.open(dir.filePath("api.sqlite")));
        const QList<QPair<QByteArray,int>> fields{{"CALL",32},{"QSO_DATE",16},{"TIME_ON",16},{"BAND",16},{"MODE",32}};
        int index=0;
        for (const auto& [field,limit] : fields) {
            const QByteArray value(limit+1,'X');
            const QByteArray body="<"+field+":"+QByteArray::number(value.size())+">"+value+"<EOR>";
            const QString key=QStringLiteral("long-%1").arg(index++);
            QVERIFY(db.claimApiIdempotency(key,{body,0,"application/json","owner",{},QByteArray("adif"),QByteArray("test")}));
            const auto row=db.unresolvedApiRequests().value("rows").toList().last().toMap();
            QSqlQuery q(db.connection()); q.prepare("SELECT key,created_at,request_app,request_format,request_body,response_body FROM api_idempotency WHERE key=?"); q.addBindValue(key); QVERIFY(q.exec()); QVERIFY(q.next());
            QByteArray bytes; QDataStream stream(&bytes,QIODevice::WriteOnly);
            stream << q.value(0).toString() << q.value(1).toString() << q.value(2).toByteArray() << q.value(3).toByteArray() << q.value(4).toByteArray() << q.value(5).toByteArray();
            const QString token=QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
            QString error; QVERIFY(!db.markApiRequestReviewed(row.value("rowId").toString(),token,&error));
            QVERIFY(row.value("truncated").toBool()); QVERIFY(row.value("reviewToken").toString().isEmpty());
            QCOMPARE(db.apiIdempotency(key)->status,0);
        }
        const QByteArray atLimit="<CALL:32>"+QByteArray(32,'X')+"<EOR>";
        QVERIFY(db.claimApiIdempotency("at-limit",{atLimit,0,"application/json","owner",{},QByteArray("adif"),QByteArray("test")}));
        const auto complete=db.unresolvedApiRequests().value("rows").toList().last().toMap();
        QVERIFY(!complete.value("truncated").toBool()); QVERIFY(!complete.value("reviewToken").toString().isEmpty());
        QString error; QVERIFY2(db.markApiRequestReviewed(complete.value("rowId").toString(),complete.value("reviewToken").toString(),&error),qPrintable(error));
    }

    void reviewedApiReservationRequiresUnchangedUnlockedRecord()
    {
        QTemporaryDir dir; LogDatabase db,other; const auto path=dir.filePath("api.sqlite"); QVERIFY(db.open(path)); QVERIFY(other.open(path));
        const QByteArray body="<CALL:5>K1ABC<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW<EOR>";
        QVERIFY(db.claimApiIdempotency("key",{body,0,"application/json","owner",{},QByteArray("adif"),QByteArray("test")}));
        const auto row=db.unresolvedApiRequests().value("rows").toList().first().toMap();
        const QString id=row.value("rowId").toString(), token=row.value("reviewToken").toString();
        QVERIFY(!id.isEmpty() && !token.isEmpty());
        QLockFile flight(db.apiIdempotencyLockPath("key")); QVERIFY(flight.tryLock(0)); QString error;
        QVERIFY(!db.markApiRequestReviewed(id,token,&error)); QVERIFY(!error.isEmpty()); flight.unlock();
        QSqlQuery q(other.connection()); QVERIFY(q.exec("UPDATE api_idempotency SET request_app='other' WHERE key='key'"));
        QVERIFY(!db.markApiRequestReviewed(id,token,&error));
        const auto current=db.unresolvedApiRequests().value("rows").toList().first().toMap();
        QVERIFY(db.markApiRequestReviewed(id,current.value("reviewToken").toString(),&error));
        QCOMPARE(db.qsoCount(),qint64(0)); QVERIFY(db.unresolvedApiRequests().value("rows").toList().isEmpty());
        const auto saved=db.apiIdempotency("key"); QVERIFY(saved); QCOMPARE(saved->status,-1);
        QVERIFY(!saved->requestBody.contains(body));
        QVERIFY(LogDatabase::reviewedApiRequestMatches(saved->requestBody,body));
        QVERIFY(!LogDatabase::reviewedApiRequestMatches(saved->requestBody,body+"changed"));
        QVERIFY(LogDatabase::reviewedApiRequestMatches(body,body)); // old reviewed records
        QVERIFY(!db.markApiRequestReviewed(id,current.value("reviewToken").toString(),&error));
        QVERIFY(q.exec("UPDATE api_idempotency SET created_at='2020-01-01T00:00:00Z' WHERE key='key'"));
        const auto retained=db.apiIdempotency("key"); QVERIFY(retained); QCOMPARE(retained->status,-1);
    }

    void trackerSnapshotIsArchivedWhenLocalSatelliteFrequencyChanges()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const QString field="APP_DECOLOG_TRACKER_SNAPSHOT_UTC", stamp="2026-11-24T10:00:00.000Z";
        AdifRecord qso{{"CALL","K1SAT"},{"QSO_DATE","20261124"},{"TIME_ON","100000"},{"BAND","2m"},{"MODE","CW"},
                       {"FREQ","145.998596"},{"FREQ_RX","435.004184"},{"PROP_MODE","SAT"},{"SAT_NAME","FO-29"},{field,stamp}};
        const auto added=db.insertQso(qso,"fixture",{},true); QVERIFY(added.id>0);
        auto current=*db.record(added.id); current.set("COMMENT","corrected");
        QVERIFY(db.updateQso(added.id,current).status==InsertResult::Status::Inserted);
        QCOMPARE(db.record(added.id)->value(field),stamp);
        current=*db.record(added.id); current.set("FREQ_RX","435.005000");
        QVERIFY(db.updateQso(added.id,current).status==InsertResult::Status::Inserted);
        QVERIFY(db.record(added.id)->value(field).isEmpty());
        const auto history=db.history(added.id); QVERIFY(!history.isEmpty());
        QCOMPARE(history.first().record.value(field),stamp);
        current=*db.record(added.id); current.set(field,stamp); current.set("FREQ_RX","435.004184");
        QVERIFY(db.updateQso(added.id,current,-1,"cloud").status==InsertResult::Status::Inserted);
        QSqlQuery trigger(db.connection()); QVERIFY(trigger.exec("CREATE TRIGGER reject_sat_edit BEFORE UPDATE ON qso BEGIN SELECT RAISE(FAIL,'fault'); END"));
        current=*db.record(added.id); current.set("FREQ","145.999000"); const auto oldHistory=db.history(added.id).size();
        QVERIFY(db.updateQso(added.id,current).status==InsertResult::Status::Error);
        QCOMPARE(db.record(added.id)->value(field),stamp); QCOMPARE(db.history(added.id).size(),oldHistory);
        QVERIFY(trigger.exec("DROP TRIGGER reject_sat_edit"));
        current=*db.record(added.id); current.set("SAT_NAME","AO-91");
        QVERIFY(db.updateQso(added.id,current,-1,"bulk").status==InsertResult::Status::Inserted);
        QVERIFY(db.record(added.id)->value(field).isEmpty());
    }

    void nestedQsoInsertFailureRollsBackOnlyItsOwnWrites()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        QSqlQuery q(db.connection());
        QVERIFY(q.exec(QStringLiteral("CREATE TRIGGER fail_qsl BEFORE INSERT ON qsl_status BEGIN SELECT RAISE(FAIL, 'injected qsl failure'); END")));
        QVERIFY(q.exec(QStringLiteral("BEGIN IMMEDIATE")));
        const AdifRecord failing{{"CALL", "K1ERR"}, {"QSO_DATE", "20260101"}, {"TIME_ON", "1200"},
                                 {"BAND", "20m"}, {"MODE", "CW"}, {"LOTW_QSL_SENT", "Y"}};
        const auto result = db.insertQso(failing, "test");
        QCOMPARE(result.status, InsertResult::Status::Error);
        QCOMPARE(db.qsoCount(), qint64(0));
        QVERIFY(q.exec(QStringLiteral("DROP TRIGGER fail_qsl")));
        const auto good = db.insertQso(failing, "test");
        QCOMPARE(good.status, InsertResult::Status::Inserted);
        QVERIFY(q.exec(QStringLiteral("COMMIT")));
        QCOMPARE(db.qsoCount(), qint64(1));
        QVERIFY(db.record(good.id));
        QCOMPARE(db.record(good.id)->value("LOTW_QSL_SENT"), QStringLiteral("Y"));
    }

    void nestedQsoUpdateFailureRestoresRecordQslAndHistory()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const AdifRecord original{{"CALL", "K1OLD"}, {"QSO_DATE", "20260101"}, {"TIME_ON", "1200"},
                                  {"BAND", "20m"}, {"MODE", "CW"}, {"NAME", "Before"}, {"LOTW_QSL_SENT", "Y"}};
        const auto inserted = db.insertQso(original, "test");
        QCOMPARE(inserted.status, InsertResult::Status::Inserted);
        const auto revision = db.meta(inserted.id)->revision;
        QSqlQuery q(db.connection());
        QVERIFY(q.exec(QStringLiteral("CREATE TRIGGER fail_qsl_edit BEFORE INSERT ON qsl_status BEGIN SELECT RAISE(FAIL, 'injected qsl failure'); END")));
        QVERIFY(q.exec(QStringLiteral("BEGIN IMMEDIATE")));
        auto changed = original; changed.set("NAME", "After");
        const auto failure = db.updateQso(inserted.id, changed);
        QCOMPARE(failure.status, InsertResult::Status::Error);
        QCOMPARE(db.record(inserted.id)->value("NAME"), QStringLiteral("Before"));
        QCOMPARE(db.record(inserted.id)->value("LOTW_QSL_SENT"), QStringLiteral("Y"));
        QCOMPARE(db.meta(inserted.id)->revision, revision);
        QVERIFY(q.exec(QStringLiteral("SELECT COUNT(*) FROM qso_history"))); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(), 0); q.finish();
        QVERIFY(q.exec(QStringLiteral("DROP TRIGGER fail_qsl_edit")));
        QCOMPARE(db.updateQso(inserted.id, changed).status, InsertResult::Status::Inserted);
        QVERIFY(q.exec(QStringLiteral("COMMIT")));
        QCOMPARE(db.record(inserted.id)->value("NAME"), QStringLiteral("After"));
        QCOMPARE(db.record(inserted.id)->value("LOTW_QSL_SENT"), QStringLiteral("Y"));
    }

    void nestedDeleteFailureRestoresQsoHistoryAndServiceState()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto inserted = db.insertQso({{"CALL", "K1DEL"}, {"QSO_DATE", "20260101"}, {"TIME_ON", "1200"},
                                            {"BAND", "20m"}, {"MODE", "CW"}}, "test");
        QCOMPARE(inserted.status, InsertResult::Status::Inserted);
        QslState state; state.service = "crx"; state.sent = "Y"; state.remoteId = "remote-1";
        QVERIFY(db.setQslState(inserted.id, state));
        const auto revision = db.meta(inserted.id)->revision;
        QSqlQuery q(db.connection());
        QVERIFY(q.exec(QStringLiteral("CREATE TRIGGER fail_remote_delete BEFORE UPDATE ON qsl_status BEGIN SELECT RAISE(FAIL, 'injected failure'); END")));
        QVERIFY(q.exec(QStringLiteral("BEGIN IMMEDIATE")));
        QVERIFY(!db.softDeleteQso(inserted.id));
        QVERIFY(!db.meta(inserted.id)->deleted);
        QCOMPARE(db.meta(inserted.id)->revision, revision);
        QCOMPARE(db.qsoCount(), qint64(1));
        QVERIFY(q.exec(QStringLiteral("SELECT sent, remote_id FROM qsl_status WHERE qso_id=%1 AND service='crx'").arg(inserted.id))); QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(), QStringLiteral("Y")); QCOMPARE(q.value(1).toString(), QStringLiteral("remote-1")); q.finish();
        QVERIFY(q.exec(QStringLiteral("SELECT COUNT(*) FROM qso_history"))); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(), 0); q.finish();
        QVERIFY(q.exec(QStringLiteral("DROP TRIGGER fail_remote_delete")));
        QVERIFY(db.softDeleteQso(inserted.id));
        QVERIFY(q.exec(QStringLiteral("COMMIT")));
        QVERIFY(db.meta(inserted.id)->deleted);
        QVERIFY(q.exec(QStringLiteral("SELECT sent FROM qsl_status WHERE qso_id=%1 AND service='crx'").arg(inserted.id))); QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(), QStringLiteral("D"));
    }

    void bulkWriteReservationReturnsBusyAndRecovers()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("bulk-busy.sqlite"); LogDatabase db; QVERIFY(db.open(path));
        const auto qso=db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        LogDatabase other; QVERIFY(other.openExistingReadWrite(path)); QSqlQuery holder(other.connection()); QVERIFY(holder.exec("BEGIN IMMEDIATE"));
        QSqlQuery local(db.connection()); QVERIFY(local.exec("PRAGMA busy_timeout=0"));
        const auto busy=db.bulkEdit({qso.id},QStringLiteral("COMMENT"),QStringLiteral("UPDATED"),false);
        QCOMPARE(busy.changed,0); QCOMPARE(busy.failed,1); QVERIFY(!busy.errors.isEmpty());
        QVERIFY(holder.exec("ROLLBACK"));
        QCOMPARE(db.record(qso.id)->value("COMMENT"),QString());
        const auto retry=db.bulkEdit({qso.id},QStringLiteral("COMMENT"),QStringLiteral("UPDATED"),false);
        QCOMPARE(retry.changed,1); QCOMPARE(retry.failed,0); QCOMPARE(db.record(qso.id)->value("COMMENT"),QStringLiteral("UPDATED"));
    }

    void bulkWriteReservationPreventsSnapshotUpgradeRace()
    {
#ifndef Q_OS_MACOS
        QSKIP("Native authorizer fixture requires the verified system SQLite driver on macOS");
#endif
        if (!qEnvironmentVariableIsSet("DECOLOG_TEST_SYSTEM_SQLITE_AUTHORIZER")) QSKIP("Explicit opt-in required for verified system SQLite driver");
        QLibrary sqlite(QStringLiteral("sqlite3")); using Authorizer=int (*)(void*,int,const char*,const char*,const char*,const char*); using SetAuthorizer=int (*)(void*,Authorizer,void*);
        const auto setAuthorizer=reinterpret_cast<SetAuthorizer>(sqlite.resolve("sqlite3_set_authorizer")); if (!setAuthorizer) QSKIP("SQLite native authorizer unavailable");
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("bulk-race.sqlite"); LogDatabase db; QVERIFY(db.open(path));
        QSqlQuery wal(db.connection()); QVERIFY(wal.exec("PRAGMA journal_mode=WAL")); QVERIFY(wal.next()); QCOMPARE(wal.value(0).toString().toLower(),QString("wal")); wal.finish();
        const auto qso=db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QVariant handle=db.connection().driver()->handle(); if (QByteArray(handle.typeName())!="sqlite3*" || !handle.data()) QSKIP("SQLite native handle unavailable");
        void* native=*static_cast<void**>(handle.data()); QVERIFY(native);
        struct Gate { std::atomic_bool ready{false},entered{false},done{false},wrote{false},timedOut{false}; } gate;
        const auto hook=+[](void* opaque,int action,const char* table,const char*,const char*,const char*) {
            auto* g=static_cast<Gate*>(opaque); if (action==18 && table && std::strcmp(table,"qso_history")==0 && !g->entered.exchange(true)) {
                QElapsedTimer timer; timer.start(); while (!g->done.load() && timer.elapsed()<5000) QThread::msleep(1); if (!g->done.load()) g->timedOut=true;
            } return 0;
        };
        std::thread writer([&] { LogDatabase other; if (other.openExistingReadWrite(path)) { QSqlQuery q(other.connection()); q.exec("PRAGMA busy_timeout=0"); gate.ready=true;
            QElapsedTimer timer; timer.start(); while (!gate.entered.load() && timer.elapsed()<5000) QThread::msleep(1);
            if (gate.entered.load()) gate.wrote=q.exec("INSERT INTO app_setting(key,value) VALUES('bulk.race','1')"); } gate.done=true; });
        QElapsedTimer ready; ready.start(); while (!gate.ready.load() && !gate.done.load() && ready.elapsed()<5000) QThread::msleep(1);
        if (!gate.ready.load()) { gate.done=true; writer.join(); QFAIL("Competing connection did not open"); }
        const int installed=setAuthorizer(native,hook,&gate); if (installed!=0) { gate.done=true; writer.join(); QFAIL("Cannot install SQLite authorizer"); }
        const auto result=db.bulkEdit({qso.id},QStringLiteral("COMMENT"),QStringLiteral("UPDATED"),false);
        setAuthorizer(native,nullptr,nullptr); writer.join();
        QVERIFY(gate.entered.load()); QVERIFY(gate.done.load()); QVERIFY(!gate.timedOut.load());
        QVERIFY2(!gate.wrote.load(),"competing writer committed during the batch read snapshot");
        QCOMPARE(result.changed,1); QCOMPARE(result.failed,0); QCOMPARE(db.record(qso.id)->value("COMMENT"),QStringLiteral("UPDATED"));
    }

    void tagBatchReservationReturnsBusyAndRecovers()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("tag-busy.sqlite"); LogDatabase db; QVERIFY(db.open(path));
        const auto qso=db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        LogDatabase other; QVERIFY(other.openExistingReadWrite(path)); QSqlQuery holder(other.connection()); QVERIFY(holder.exec("BEGIN IMMEDIATE"));
        QSqlQuery local(db.connection()); QVERIFY(local.exec("PRAGMA busy_timeout=0"));
        const auto busy=db.setTagBatch({qso.id},QStringLiteral("checked"),true);
        QCOMPARE(busy.changed,0); QCOMPARE(busy.failed,1); QVERIFY(!busy.errors.isEmpty());
        QVERIFY(holder.exec("ROLLBACK")); QCOMPARE(db.record(qso.id)->value("APP_DECOLOG_TAGS"),QString());
        const auto retry=db.setTagBatch({qso.id},QStringLiteral("checked"),true);
        QCOMPARE(retry.changed,1); QCOMPARE(retry.failed,0); QCOMPARE(db.record(qso.id)->value("APP_DECOLOG_TAGS"),QStringLiteral("checked"));
    }

    void tagBatchReservationPreventsSnapshotUpgradeRace()
    {
#ifndef Q_OS_MACOS
        QSKIP("Native authorizer fixture requires the verified system SQLite driver on macOS");
#endif
        if (!qEnvironmentVariableIsSet("DECOLOG_TEST_SYSTEM_SQLITE_AUTHORIZER")) QSKIP("Explicit opt-in required for verified system SQLite driver");
        QLibrary sqlite(QStringLiteral("sqlite3")); using Authorizer=int (*)(void*,int,const char*,const char*,const char*,const char*); using SetAuthorizer=int (*)(void*,Authorizer,void*);
        const auto setAuthorizer=reinterpret_cast<SetAuthorizer>(sqlite.resolve("sqlite3_set_authorizer")); if (!setAuthorizer) QSKIP("SQLite native authorizer unavailable");
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("tag-race.sqlite"); LogDatabase db; QVERIFY(db.open(path));
        QSqlQuery wal(db.connection()); QVERIFY(wal.exec("PRAGMA journal_mode=WAL")); QVERIFY(wal.next()); QCOMPARE(wal.value(0).toString().toLower(),QString("wal")); wal.finish();
        const auto qso=db.insertQso(AdifRecord{{"CALL","K1AAA"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture"); QVERIFY(qso.id>0);
        QVariant handle=db.connection().driver()->handle(); if (QByteArray(handle.typeName())!="sqlite3*" || !handle.data()) QSKIP("SQLite native handle unavailable");
        void* native=*static_cast<void**>(handle.data()); QVERIFY(native);
        struct Gate { std::atomic_bool ready{false},entered{false},done{false},wrote{false},timedOut{false}; } gate;
        const auto hook=+[](void* opaque,int action,const char* table,const char*,const char*,const char*) {
            auto* g=static_cast<Gate*>(opaque); if (action==18 && table && std::strcmp(table,"qso_history")==0 && !g->entered.exchange(true)) {
                QElapsedTimer timer; timer.start(); while (!g->done.load() && timer.elapsed()<5000) QThread::msleep(1); if (!g->done.load()) g->timedOut=true;
            } return 0;
        };
        std::thread writer([&] { LogDatabase other; if (other.openExistingReadWrite(path)) { QSqlQuery q(other.connection()); q.exec("PRAGMA busy_timeout=0"); gate.ready=true;
            QElapsedTimer timer; timer.start(); while (!gate.entered.load() && timer.elapsed()<5000) QThread::msleep(1);
            if (gate.entered.load()) gate.wrote=q.exec("INSERT INTO app_setting(key,value) VALUES('bulk.race','1')"); } gate.done=true; });
        QElapsedTimer ready; ready.start(); while (!gate.ready.load() && !gate.done.load() && ready.elapsed()<5000) QThread::msleep(1);
        if (!gate.ready.load()) { gate.done=true; writer.join(); QFAIL("Competing connection did not open"); }
        const int installed=setAuthorizer(native,hook,&gate); if (installed!=0) { gate.done=true; writer.join(); QFAIL("Cannot install SQLite authorizer"); }
        const auto result=db.setTagBatch({qso.id},QStringLiteral("checked"),true);
        setAuthorizer(native,nullptr,nullptr); writer.join();
        QVERIFY(gate.entered.load()); QVERIFY(gate.done.load()); QVERIFY(!gate.timedOut.load());
        QVERIFY2(!gate.wrote.load(),"competing writer committed during the batch read snapshot");
        QCOMPARE(result.changed,1); QCOMPARE(result.failed,0); QCOMPARE(db.record(qso.id)->value("APP_DECOLOG_TAGS"),QStringLiteral("checked"));
    }

    void failedQslStateReadDoesNotEraseExistingRemoteState()
    {
#ifndef Q_OS_MACOS
        QSKIP("Native authorizer fixture requires the verified system SQLite driver on macOS");
#endif
        if (!qEnvironmentVariableIsSet("DECOLOG_TEST_SYSTEM_SQLITE_AUTHORIZER"))
            QSKIP("Opt in only when the Qt SQLite driver uses the same system SQLite library");
        LogDatabase db; QVERIFY(db.open(":memory:"));
        AdifRecord original{{"CALL", "K1READ"}, {"QSO_DATE", "20260101"}, {"TIME_ON", "1200"},
                            {"BAND", "20m"}, {"MODE", "CW"}, {"NAME", "Before"}};
        const auto inserted = db.insertQso(original, "test");
        QCOMPARE(inserted.status, InsertResult::Status::Inserted);
        QslState state; state.service = "crx"; state.sent = "Y"; state.remoteId = "remote-1";
        QVERIFY(db.setQslState(inserted.id, state));
        QLibrary sqlite(QStringLiteral("sqlite3"));
        using Authorizer = int (*)(void *, int, const char *, const char *, const char *, const char *);
        using SetAuthorizer = int (*)(void *, Authorizer, void *);
        const auto setAuthorizer = reinterpret_cast<SetAuthorizer>(sqlite.resolve("sqlite3_set_authorizer"));
        QVariant handle = db.connection().driver()->handle();
        if (!setAuthorizer || QByteArray(handle.typeName()) != "sqlite3*" || !handle.data())
            QSKIP("SQLite native authorizer is unavailable");
        void *nativeDb = *static_cast<void **>(handle.data());
        QVERIFY(nativeDb);
        const auto denyLastError = +[](void *, int action, const char *table, const char *column, const char *, const char *) {
            return action == 20 && table && column && std::strcmp(table, "qsl_status") == 0 &&
                   std::strcmp(column, "last_error") == 0 ? 1 : 0;
        };
        QCOMPARE(setAuthorizer(nativeDb, denyLastError, nullptr), 0);
        original.set("NAME", "After");
        const auto outcome = db.updateQso(inserted.id, original);
        QCOMPARE(setAuthorizer(nativeDb, nullptr, nullptr), 0);
        QCOMPARE(outcome.status, InsertResult::Status::Error);
        QCOMPARE(db.record(inserted.id)->value("NAME"), QStringLiteral("Before"));
        QSqlQuery q(db.connection());
        QVERIFY(q.exec(QStringLiteral("SELECT sent,remote_id FROM qsl_status WHERE qso_id=%1 AND service='crx'").arg(inserted.id))); QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(), QStringLiteral("Y")); QCOMPARE(q.value(1).toString(), QStringLiteral("remote-1"));
    }

    void deleteRefusesIncompleteHistorySnapshotOnQslReadFailure()
    {
#ifndef Q_OS_MACOS
        QSKIP("Native authorizer fixture requires the verified system SQLite driver on macOS");
#endif
        if (!qEnvironmentVariableIsSet("DECOLOG_TEST_SYSTEM_SQLITE_AUTHORIZER"))
            QSKIP("Opt in only when the Qt SQLite driver uses the same system SQLite library");
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto inserted = db.insertQso({{"CALL", "K1HIS"}, {"QSO_DATE", "20260101"}, {"TIME_ON", "1200"},
                                            {"BAND", "20m"}, {"MODE", "CW"}, {"LOTW_QSL_SENT", "Y"}}, "test");
        QCOMPARE(inserted.status, InsertResult::Status::Inserted);
        QLibrary sqlite(QStringLiteral("sqlite3"));
        using Authorizer = int (*)(void *, int, const char *, const char *, const char *, const char *);
        using SetAuthorizer = int (*)(void *, Authorizer, void *);
        const auto setAuthorizer = reinterpret_cast<SetAuthorizer>(sqlite.resolve("sqlite3_set_authorizer"));
        QVariant handle = db.connection().driver()->handle();
        if (!setAuthorizer || QByteArray(handle.typeName()) != "sqlite3*" || !handle.data())
            QSKIP("SQLite native authorizer is unavailable");
        void *nativeDb = *static_cast<void **>(handle.data()); QVERIFY(nativeDb);
        const auto denyQsl = +[](void *, int action, const char *table, const char *column, const char *, const char *) {
            return action == 20 && table && column && std::strcmp(table, "qsl_status") == 0 &&
                   std::strcmp(column, "last_error") == 0 ? 1 : 0;
        };
        QCOMPARE(setAuthorizer(nativeDb, denyQsl, nullptr), 0);
        const bool deleted = db.softDeleteQso(inserted.id);
        QCOMPARE(setAuthorizer(nativeDb, nullptr, nullptr), 0);
        QVERIFY(!deleted);
        QVERIFY(!db.meta(inserted.id)->deleted);
        QVERIFY(db.history(inserted.id).isEmpty());
        QCOMPARE(db.record(inserted.id)->value("LOTW_QSL_SENT"), QStringLiteral("Y"));
        QVERIFY(db.softDeleteQso(inserted.id));
        QCOMPARE(db.history(inserted.id).size(), 1);
        QCOMPARE(db.history(inserted.id).first().record.value("LOTW_QSL_SENT"), QStringLiteral("Y"));
    }

    void insertAndReadBack()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        AdifRecord r{{"CALL", "dl1ab"}, {"QSO_DATE", "20260917"}, {"TIME_ON", "101500"},
                     {"FREQ", "14.084"}, {"MODE", "FT2"}, {"RST_SENT", "-10"},
                     {"STATION_CALLSIGN", "IU8LMC"}, {"APP_DECODIUM_DT", "0.2"}};
        const InsertResult res = db.insertQso(r, "udp_decodium", "Decodium FT2 1.0.637");
        QCOMPARE(res.status, InsertResult::Status::Inserted);

        QSqlQuery q(db.connection());
        QVERIFY(q.exec("SELECT call, band, mode, submode, freq, qso_datetime_on, uuid, revision, dirty, adif_extra FROM qso"));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(), QString("DL1AB"));
        QCOMPARE(q.value(1).toString(), QString("20m"));     // ricavata dalla frequenza
        QCOMPARE(q.value(2).toString(), QString("MFSK"));
        QCOMPARE(q.value(3).toString(), QString("FT2"));
        QCOMPARE(q.value(4).toDouble(), 14.084);
        QCOMPARE(q.value(5).toString(), QString("2026-09-17T10:15:00Z"));
        QCOMPARE(q.value(6).toString().size(), 36);
        QCOMPARE(q.value(7).toInt(), 1);
        QCOMPARE(q.value(8).toInt(), 1);
        QVERIFY(q.value(9).toString().contains("APP_DECODIUM_DT"));

        const auto back = db.record(res.id);
        QVERIFY(back);
        QCOMPARE(back->value("STATION_CALLSIGN"), QString("IU8LMC"));
        QCOMPARE(back->value("SUBMODE"), QString("FT2"));
    }

    void localWriteDoesNotWaitForUnavailableService()
    {
        // Contratto architetturale DXL-032: un servizio esterno lento o
        // irraggiungibile non deve diventare una dipendenza del salvataggio
        // locale. La richiesta e' volutamente solo avviata; non si attende
        // alcuna risposta per poter scrivere il QSO.
        QNetworkAccessManager services;
        QNetworkReply* reply = services.get(
            QNetworkRequest(QUrl(QStringLiteral("http://192.0.2.1:9/decolog-service-timeout"))));

        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        AdifRecord r{{"CALL", "K1TEST"}, {"QSO_DATE", "20260917"}, {"TIME_ON", "101500"},
                     {"BAND", "20m"}, {"MODE", "CW"}};
        QElapsedTimer timer;
        timer.start();
        const InsertResult result = db.insertQso(r, "manual");
        QVERIFY2(timer.elapsed() < 500, "il salvataggio locale attende un servizio esterno");
        QCOMPARE(result.status, InsertResult::Status::Inserted);
        QCOMPARE(db.qsoCount(), 1);
        reply->abort();
        reply->deleteLater();
    }

    void offlineQsosSurviveCloseAndReopen()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("offline.sqlite"));
        qint64 id = 0;
        {
            LogDatabase db;
            QVERIFY2(db.open(path), qPrintable(db.lastError()));
            const auto result = db.insertQso(
                {{"CALL", "K1OFF"}, {"QSO_DATE", "20261015"}, {"TIME_ON", "120000"},
                 {"BAND", "20m"}, {"MODE", "CW"}, {"QSL_RCVD", "Y"}},
                QStringLiteral("manual"));
            QCOMPARE(result.status, InsertResult::Status::Inserted);
            id = result.id;
            QCOMPARE(db.dirtyQsos(), QList<qint64>{id});
            db.close();
        }
        {
            LogDatabase reopened;
            QVERIFY2(reopened.open(path), qPrintable(reopened.lastError()));
            QCOMPARE(reopened.qsoCount(), 1);
            const auto record = reopened.record(id);
            QVERIFY(record);
            QCOMPARE(record->value(QStringLiteral("CALL")), QStringLiteral("K1OFF"));
            QCOMPARE(record->value(QStringLiteral("QSL_RCVD")), QStringLiteral("Y"));
            QCOMPARE(reopened.dirtyQsos(), QList<qint64>{id});
        }
    }

    void rejectsIncompleteRecords()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const InsertResult res = db.insertQso({{"CALL", "K1AB"}, {"MODE", "CW"}}, "import");
        QCOMPARE(res.status, InsertResult::Status::Invalid);
        QVERIFY(res.message.contains("QSO_DATE"));
        QCOMPARE(db.qsoCount(), 0);
    }

    void duplicateWindow()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        AdifRecord r{{"CALL", "K1AB"}, {"QSO_DATE", "20260917"}, {"TIME_ON", "101500"},
                     {"BAND", "40m"}, {"MODE", "MFSK"}, {"SUBMODE", "FT2"}};
        QCOMPARE(db.insertQso(r, "udp_decodium").status, InsertResult::Status::Inserted);

        r.set("TIME_ON", "101640");  // +100 s: stesso QSO
        QCOMPARE(db.insertQso(r, "udp_decodium").status, InsertResult::Status::Duplicate);

        r.set("TIME_ON", "102000");  // +5 min: un altro QSO da Decodium...
        QCOMPARE(db.insertQso(r, "udp_decodium").status, InsertResult::Status::Inserted);

        r.set("TIME_ON", "102800");  // ...ma a mano la finestra e' ±10 min
        QCOMPARE(db.insertQso(r, "manual", {}, true).status, InsertResult::Status::Duplicate);

        r.set("SUBMODE", "FT4");     // altro sottomodo: non e' un doppione
        QCOMPARE(db.insertQso(r, "udp_decodium").status, InsertResult::Status::Inserted);

        // Senza sottomodo (FT8, CW, SSB) il doppione si trova lo stesso.
        AdifRecord ft8{{"CALL", "W1AW"}, {"QSO_DATE", "20260917"}, {"TIME_ON", "110000"},
                       {"BAND", "20m"}, {"MODE", "FT8"}};
        QCOMPARE(db.insertQso(ft8, "udp_wsjtx").status, InsertResult::Status::Inserted);
        ft8.set("TIME_ON", "110030");
        QCOMPARE(db.insertQso(ft8, "udp_wsjtx").status, InsertResult::Status::Duplicate);
        AdifRecord cw{{"CALL", "W1AW"}, {"QSO_DATE", "20260917"}, {"TIME_ON", "111500"},
                      {"BAND", "20m"}, {"MODE", "CW"}};
        QCOMPARE(db.insertQso(cw, "manual", {}, true).status, InsertResult::Status::Inserted);
        QCOMPARE(db.insertQso(cw, "manual", {}, true).status, InsertResult::Status::Duplicate);
        QCOMPARE(db.qsoCount(), 5);
    }

    void duplicateWindowUsesUtcInstants()
    {
        auto run=[](const QString& stored) {
            LogDatabase db; if (!db.open(":memory:")) return InsertResult::Status::Error;
            AdifRecord r{{"CALL","K1ABC"},{"QSO_DATE","20260910"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"}};
            if (db.insertQso(r,"fixture").status!=InsertResult::Status::Inserted) return InsertResult::Status::Error;
            QSqlQuery q(db.connection()); q.prepare("UPDATE qso SET qso_datetime_on=?"); q.addBindValue(stored);
            if (!q.exec()) return InsertResult::Status::Error;
            return db.insertQso(r,"fixture").status;
        };
        QCOMPARE(run("2026-09-10T13:00:00+01:00"),InsertResult::Status::Duplicate);
        QCOMPARE(run("2026-09-10T12:00:00+01:00"),InsertResult::Status::Inserted);
        QCOMPARE(run("2026-09-10T12:00:00"),InsertResult::Status::Duplicate);
    }

    void duplicateGroupsUseUtcOrdering()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        for (int i=0;i<3;++i) QVERIFY(db.insertQso(AdifRecord{{"CALL","K1ABC"},{"QSO_DATE","20260910"},{"TIME_ON",QString("12000%1").arg(i)},{"BAND","20m"},{"MODE","CW"}},"fixture",{},true,0,false).id>0);
        QSqlQuery q(db.connection()); QVERIFY(q.exec("UPDATE qso SET qso_datetime_on=CASE id WHEN 1 THEN '2026-09-10T13:00:00+01:00' WHEN 2 THEN '2026-09-10T12:00:20' ELSE '2026-09-10T12:00:10+01:00' END"));
        const auto groups=db.duplicateGroups(60); QCOMPARE(groups.size(),1);
        QCOMPARE(groups.first(),QList<qint64>({1,2}));
        QVERIFY(q.exec("UPDATE qso SET qso_datetime_on='2026-02-30T12:00:00Z' WHERE id IN (1,2)"));
        QVERIFY(db.duplicateGroups(60).isEmpty());
        QVERIFY(q.exec("UPDATE qso SET qso_datetime_on=CASE id WHEN 1 THEN '2026-09-10T12:00:00.000Z' WHEN 2 THEN '2026-09-10T12:01:00.900Z' ELSE '2026-09-10T15:00:00Z' END"));
        QVERIFY(db.duplicateGroups(60).isEmpty());
    }

    void duplicateSearchReportsDatabaseFailure()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); QString error;
        QVERIFY(db.duplicateGroups(60,5000,&error).isEmpty()); QVERIFY(error.isEmpty());
        QSqlQuery q(db.connection()); QVERIFY(q.exec("DROP TABLE qso"));
        QVERIFY(db.duplicateGroups(60,5000,&error).isEmpty()); QVERIFY(!error.isEmpty());
    }

    void reviewedMergeRejectsChangedQsl()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        AdifRecord r{{"CALL","K1ABC"},{"QSO_DATE","20260910"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"}};
        const auto one=db.insertQso(r,"fixture",{},true,0,false).id, two=db.insertQso(r,"fixture",{},true,0,false).id;
        QVERIFY(one>0 && two>0); MergeGroup group{one,{two}};
        group.expectedFingerprints.insert(one,db.mergeReviewFingerprint(one)); group.expectedFingerprints.insert(two,db.mergeReviewFingerprint(two));
        QVERIFY(!group.expectedFingerprints.value(one).isEmpty() && !group.expectedFingerprints.value(two).isEmpty());
        QSqlQuery q(db.connection()); q.prepare("INSERT INTO qsl_status(qso_id,service,rcvd) VALUES(?,'card','Y')"); q.addBindValue(two); QVERIFY(q.exec());
        const auto rejected=db.mergeBatch({group}); QCOMPARE(rejected.failed,1); QVERIFY(rejected.keptIds.isEmpty()); QCOMPARE(db.qsoCount(),qint64(2));
        group.expectedFingerprints[two]=db.mergeReviewFingerprint(two);
        const auto accepted=db.mergeBatch({group}); QCOMPARE(accepted.failed,0); QCOMPARE(accepted.keptIds.size(),1); QCOMPARE(db.qsoCount(),qint64(1));
    }

    void reviewedMergeRejectsReplacedFile()
    {
#ifndef Q_OS_UNIX
        QSKIP("Fixture replaces an open SQLite file on POSIX");
#endif
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.filePath("original.sqlite");
        LogDatabase db; QVERIFY(db.open(path)); AdifRecord r{{"CALL","K1ABC"},{"QSO_DATE","20260910"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"}};
        const auto one=db.insertQso(r,"fixture",{},true,0,false).id, two=db.insertQso(r,"fixture",{},true,0,false).id; QVERIFY(one>0 && two>0);
        MergeGroup group{one,{two}}; group.expectedFingerprints.insert(one,db.mergeReviewFingerprint(one)); group.expectedFingerprints.insert(two,db.mergeReviewFingerprint(two));
        QSqlQuery checkpoint(db.connection()); QVERIFY(checkpoint.exec("PRAGMA wal_checkpoint(TRUNCATE)")); checkpoint.finish();
        QVERIFY(QFile::rename(path,dir.filePath("moved.sqlite"))); QFile replacement(path); QVERIFY(replacement.open(QIODevice::WriteOnly)); replacement.close();
        const auto result=db.mergeBatch({group}); QCOMPARE(result.failed,1); QVERIFY(result.keptIds.isEmpty()); db.close();
        LogDatabase original; QVERIFY(original.open(dir.filePath("moved.sqlite"))); QCOMPARE(original.qsoCount(),qint64(2));
    }

    void duplicateGroupsSynthetic100k()
    {
        if (!qEnvironmentVariableIsSet("DECOLOG_BENCH_DUPLICATES")) QSKIP("Synthetic 100k benchmark is opt-in");
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("bench.sqlite")));
        QSqlQuery q(db.connection()); QVERIFY2(q.exec("WITH RECURSIVE n(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM n WHERE i<100000) "
            "INSERT INTO qso(uuid,call,qso_datetime_on,band,mode,created_at,updated_at) "
            "SELECT printf('bench-%d',i),printf('K%05d',(i-1)/2),'2026-01-01T12:00:00Z','20m','CW','2026-01-01','2026-01-01' FROM n"),qPrintable(q.lastError().text()));
        QElapsedTimer timer; timer.start(); const auto canonical=db.duplicateGroups(60,0); const auto canonicalMs=timer.elapsed();
        QCOMPARE(canonical.size(),50000);
        QVERIFY(q.exec("UPDATE qso SET qso_datetime_on='2026-01-01T13:00:00+01:00' WHERE id%2=0"));
        timer.restart(); const auto mixed=db.duplicateGroups(60,0); const auto mixedMs=timer.elapsed();
        QCOMPARE(mixed.size(),canonical.size()); QCOMPARE(mixed,canonical);
        qInfo("DUPLICATES_100K canonical_ms=%lld mixed_offset_ms=%lld groups=%lld",static_cast<long long>(canonicalMs),static_cast<long long>(mixedMs),static_cast<long long>(mixed.size()));
    }

    void importExportIsLossless()
    {
        const QByteArray original =
            "Exported by some logger\n<ADIF_VER:5>3.1.4<PROGRAMID:4>Test<EOH>\n"
            "<CALL:5>JA1XY<QSO_DATE:8>20240301<TIME_ON:4>0712<QSO_DATE_OFF:8>20240301<TIME_OFF:6>071400"
            "<BAND:3>20M<FREQ:6>14.074<MODE:3>FT8<RST_SENT:3>-08<RST_RCVD:3>-15<GRIDSQUARE:6>PM95vq"
            "<NAME:5>Taro <COUNTRY:5>Japan<DXCC:3>339<CQZ:2>25<ITUZ:2>45<CONT:2>AS<TX_PWR:3>100"
            "<LOTW_QSL_SENT:1>Y<QSL_VIA:6>bureau<MY_SOTA_REF:9>I/CM-123 <USERDEF1:3>abc<EOR>\n"
            "<CALL:4>W1AW<QSO_DATE:8>20240302<TIME_ON:6>180000<FREQ:5>7.030<MODE:2>CW"
            "<RST_SENT:3>599<RST_RCVD:3>579<DXCC:3>bad<COMMENT:13>nice ;) <qso><NOTES:18>line one\r\nline two<EOR>\n";

        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const ImportResult ir = db.importAdif(original);
        QCOMPARE(ir.inserted, 2);
        QCOMPARE(ir.invalid, 0);

        const AdifDocument before = adif::parse(original);
        const AdifDocument after = adif::parse(db.exportAdif("test"));
        QCOMPARE(after.records.size(), before.records.size());

        for (int i = 0; i < before.records.size(); ++i) {
            QMap<QString, QString> expected = fieldMap(before.records.at(i));
            QMap<QString, QString> actual = fieldMap(after.records.at(i));
            // La banda mancante viene ricavata: e' un'aggiunta, non una perdita.
            if (!expected.contains("BAND"))
                actual.remove("BAND");
            QCOMPARE(actual, expected);
        }
    }

    void qslStatusRoundTrip()
    {
        const QByteArray original =
            "<CALL:4>K1AB<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:3>FT8"
            "<LOTW_QSL_SENT:1>Y<LOTW_QSLSDATE:8>20260102<LOTW_QSL_RCVD:1>N"
            "<EQSL_QSL_RCVD:1>Y<CLUBLOG_QSO_UPLOAD_STATUS:1>M<QSL_SENT:1>Q<EOR>";
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        QCOMPARE(db.importAdif(original).inserted, 1);

        QSqlQuery q(db.connection());
        QVERIFY(q.exec("SELECT service, sent, sent_date, rcvd FROM qsl_status ORDER BY service"));
        QStringList rows;
        while (q.next())
            rows << q.value(0).toString() + ":" + q.value(1).toString() + q.value(2).toString() + q.value(3).toString();
        QCOMPARE(rows, QStringList({"card:QN", "clublog:MN", "eqsl:NY", "lotw:Y20260102N"}));

        const AdifDocument after = adif::parse(db.exportAdif());
        QCOMPARE(fieldMap(after.records.first()), fieldMap(adif::parse(original).records.first()));
    }

    void aDateBefore1930IsNotADate()
    {
        // Il 30/12/1899 e' lo zero delle date di Excel: chi lo scrive nell'ADIF
        // ha perso la data vera. L'ADIF vuole date dal 1930: il QSO si rifiuta
        // e si dice perche', invece di entrare nel log con una data finta.
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const ImportResult r = db.importAdif(
            "<CALL:6>SP5SMY<QSO_DATE:8>18991230<TIME_ON:4>0840<BAND:3>20m<MODE:3>FT8<EOR>"
            "<CALL:5>F4FSY<QSO_DATE:8>19300101<TIME_ON:4>0841<BAND:3>40m<MODE:3>FT8<EOR>");
        QCOMPARE(r.inserted, 1);
        QCOMPARE(r.invalid, 1);
        QVERIFY(r.errors.first().contains("18991230"));
        QVERIFY(LogDatabase::isoFromAdif("18991230", "0840").isEmpty());
        QCOMPARE(LogDatabase::isoFromAdif("19300101", "0841"), QString("1930-01-01T08:41:00Z"));
    }

    void importReportCoversRecordsQslUtcAndPreservedFields()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const ImportResult r = db.importAdif(
            "<CALL:4>K1AA<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:3>FT8"
            "<LOTW_QSL_RCVD:1>Y<USERDEF1:3>abc<EOR>"
            "<CALL:4>K1AB<BAND:3>40m<MODE:3>CW<EOR>");
        QCOMPARE(r.read, 2);
        QCOMPARE(r.inserted, 1);
        QCOMPARE(r.invalid, 1);
        QCOMPARE(r.qslRecords, 1);
        QCOMPARE(r.missingUtc, 1);
        QVERIFY(r.preservedExtraFields.contains(QStringLiteral("USERDEF1")));
        QCOMPARE(r.insertedIds.size(), 1);
        QVERIFY(db.meta(r.insertedIds.first()).has_value());
        QVERIFY(db.softDeleteQso(r.insertedIds.first()));
        QCOMPARE(db.qsoCount(), 0);
    }

    void enrichmentKeepsFieldProvenanceAndValidity()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const auto inserted = db.insertQso({{"CALL", "K1AA"}, {"QSO_DATE", "20260101"},
                                            {"TIME_ON", "1000"}, {"BAND", "20m"}, {"MODE", "FT8"}}, "udp");
        QVERIFY(inserted.id > 0);
        EnrichmentEntry entry{inserted.id, "NAME", "", "Alice", "callbook", "inferred",
                              "2026-10-15T12:00:00.000Z", "20260101", ""};
        QVERIFY2(db.recordEnrichment({entry}), qPrintable(db.lastError()));
        const auto rows = db.enrichments(inserted.id);
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().source, QStringLiteral("callbook"));
        QCOMPARE(rows.first().kind, QStringLiteral("inferred"));
        QCOMPARE(rows.first().validFrom, QStringLiteral("20260101"));
        QVERIFY(db.undoEnrichment(inserted.id, QStringLiteral("NAME")));
        QVERIFY(db.record(inserted.id)->value(QStringLiteral("NAME")).isEmpty());
        QVERIFY(db.enrichments(inserted.id).isEmpty());
        QVERIFY(!db.history(inserted.id).isEmpty());
    }

    void aBigImportGoesInBlocks()
    {
        // A blocchi: dopo ogni blocco si sa a che punto si e', e un doppione
        // dentro lo stesso file si riconosce anche fra un blocco e l'altro.
        const QByteArray adif =
            "<CALL:4>K1AA<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:3>FT8<EOR>"
            "<CALL:4>K1AB<QSO_DATE:8>20260101<TIME_ON:4>1001<BAND:3>20m<MODE:3>FT8<EOR>"
            "<CALL:4>K1AC<QSO_DATE:8>20260101<TIME_ON:4>1002<BAND:3>20m<MODE:3>FT8<EOR>"
            "<CALL:4>K1AA<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:3>FT8<EOR>"
            "<CALL:4>K1AD<QSO_DATE:8>20260101<TIME_ON:4>1003<BAND:3>20m<MODE:3>FT8<EOR>";
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        QList<QPair<int, int>> steps;
        const ImportResult r = db.importAdif(adif, "import", 0,
                                             [&steps](int done, int total) { steps << qMakePair(done, total); }, 2);
        QCOMPARE(r.inserted, 4);
        QCOMPARE(r.duplicates, 1);
        QCOMPARE(steps, (QList<QPair<int, int>>{{2, 5}, {4, 5}, {5, 5}}));
        QCOMPARE(db.qsoCount(), 4);
    }

    void aSelectionExportsLikeTheWholeLog()
    {
        // L'esportazione di una selezione va a blocchi di cinquecento: con 1203
        // QSO ci sono tre blocchi, e ogni QSO deve uscire uguale a come esce
        // dall'esportazione di tutto il log, nell'ordine chiesto.
        QByteArray adif;
        for (int i = 0; i < 1203; ++i) {
            const QByteArray call = "K" + QByteArray::number(i % 10) + "A" + QByteArray::number(i);
            adif += "<CALL:" + QByteArray::number(call.size()) + ">" + call
                    + "<QSO_DATE:8>" + QDate(2026, 1, 1).addDays(i % 300).toString("yyyyMMdd").toLatin1()
                    + "<TIME_ON:4>" + QByteArray::number(i % 24).rightJustified(2, '0') + "00"
                    + "<BAND:3>20m<MODE:3>FT8"
                    + (i % 3 == 0 ? QByteArray("<LOTW_QSL_RCVD:1>Y") : QByteArray())
                    + (i % 7 == 0 ? QByteArray("<QSL_SENT:1>Y<QSL_SENT_VIA:1>B") : QByteArray()) + "<EOR>\n";
        }
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        QCOMPARE(db.importAdif(adif).inserted, 1203);

        const AdifDocument all = adif::parse(db.exportAdif());
        QCOMPARE(all.records.size(), 1203);
        QList<qint64> ids;
        QSqlQuery q(db.connection());
        QVERIFY(q.exec("SELECT id FROM qso WHERE deleted = 0 ORDER BY qso_datetime_on, id"));
        while (q.next())
            ids << q.value(0).toLongLong();
        const AdifDocument chosen = adif::parse(db.exportAdif(ids));
        QCOMPARE(chosen.records.size(), 1203);
        for (int i = 0; i < 1203; ++i)
            QCOMPARE(fieldMap(chosen.records.at(i)), fieldMap(all.records.at(i)));
        // All'incontrario, e l'ordine resta quello chiesto.
        std::reverse(ids.begin(), ids.end());
        const AdifDocument reversed = adif::parse(db.exportAdif(ids));
        QCOMPARE(fieldMap(reversed.records.first()), fieldMap(all.records.last()));
        QCOMPARE(fieldMap(reversed.records.last()), fieldMap(all.records.first()));
        // Un QSO come record() lo restituisce da solo.
        QCOMPARE(fieldMap(*db.record(ids.last())), fieldMap(all.records.first()));
    }

    // «Dal … al …» per esportare: estremi compresi, il giorno di «al» intero (anche
    // le 23:59), un estremo vuoto aperto, i cancellati fuori, e nell'ordine di tempo.
    void aPeriodTakesWholeDaysAndSkipsTheDeleted()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const auto qso = [](const char* call, const char* date, const char* time) {
            return QByteArray("<CALL:") + QByteArray::number(int(qstrlen(call))) + ">" + call + "<QSO_DATE:8>" + date
                   + "<TIME_ON:4>" + time + "<BAND:3>20m<MODE:3>FT8<EOR>";
        };
        // Fuori ordine di proposito: l'ordine dell'export e' quello del tempo.
        QByteArray adif = qso("K4DD", "20260430", "2359") + qso("K1AA", "20260331", "2359")
                          + qso("K3CC", "20260415", "1200") + qso("K5EE", "20260501", "0000")
                          + qso("K2BB", "20260401", "0000") + qso("K6FF", "20260410", "0900");
        QCOMPARE(db.importAdif(adif).inserted, 6);
        QList<qint64> all = db.qsoIdsBetween({}, {});
        QCOMPARE(all.size(), 6);
        // Il QSO delle 09:00 del 10 aprile viene cancellato: non conta in nessun periodo.
        for (qint64 id : all) {
            if (db.record(id)->value("CALL") == QLatin1String("K6FF"))
                QVERIFY(db.softDeleteQso(id));
        }
        const auto calls = [&](const QString& from, const QString& to) {
            QStringList out;
            const AdifDocument doc = adif::parse(db.exportAdif(db.qsoIdsBetween(from, to)));
            for (const AdifRecord& r : doc.records)
                out << r.value("CALL");
            return out;
        };

        QCOMPARE(db.qsoCountBetween({}, {}), 5);
        // Aprile intero: dal primo (00:00) all'ultimo giorno (23:59), non un minuto fuori.
        QCOMPARE(calls("2026-04-01", "2026-04-30"), (QStringList{"K2BB", "K3CC", "K4DD"}));
        QCOMPARE(db.qsoCountBetween("2026-04-01", "2026-04-30"), 3);
        // Un giorno solo: dal 30 al 30.
        QCOMPARE(calls("2026-04-30", "2026-04-30"), (QStringList{"K4DD"}));
        // Estremi aperti.
        QCOMPARE(calls("2026-04-15", {}), (QStringList{"K3CC", "K4DD", "K5EE"}));
        QCOMPARE(calls({}, "2026-04-01"), (QStringList{"K1AA", "K2BB"}));
        // Un periodo senza QSO non esporta niente (e non tutto il log).
        QCOMPARE(db.qsoCountBetween("2027-01-01", "2027-12-31"), 0);
        QVERIFY(db.qsoIdsBetween("2027-01-01", "2027-12-31").isEmpty());
        // Al contrario non c'e' niente: lo dice chi chiede, qui il risultato e' vuoto.
        QVERIFY(db.qsoIdsBetween("2026-04-30", "2026-04-01").isEmpty());
    }

    // Il nominativo di un QSO e' stato corretto: i servizi che avevano il QSO sbagliato, senza
    // conferma, tornano «da mandare»; i confermati e le cartoline restano come sono.
    void correctingTheCallSendsTheQsoAgain()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        QCOMPARE(db.importAdif("<CALL:5>K1ABD<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:3>FT8<EOR>").inserted, 1);
        const qint64 id = db.qsosToUpload("lotw").first();
        const auto state = [&](const char* service, const char* sent, const char* rcvd = "N", const char* remote = "") {
            QslState st;
            st.service = service;
            st.sent = sent;
            st.rcvd = rcvd;
            st.remoteId = remote;
            QVERIFY(db.setQslState(id, st));
        };
        state("lotw", "Y");                       // mandato, senza conferma
        state("qrz", "Y", "N", "4711");           // mandato, con il suo id
        state("clublog", "Y");
        state("eqsl", "Y", "Y");                  // confermato: il nominativo era giusto
        state("hrdlog", "N");                     // non ancora mandato: non c'e' niente da rimandare
        QslState card;
        card.service = "card";
        card.sent = "Y";
        card.via = "B";
        QVERIFY(db.setQslState(id, card));
        // La conferma di LoTW non c'e': la correzione la rimanda.
        QCOMPARE(db.markSentForResend(id), (QStringList{"clublog", "lotw", "qrz"}));
        const auto sentOf = [&](const QString& service) {
            for (const QslState& s : db.qslStatus(id)) {
                if (s.service == service)
                    return s.sent;
            }
            return QString();
        };
        QCOMPARE(sentOf("lotw"), QString("R"));
        QCOMPARE(sentOf("qrz"), QString("R"));
        QCOMPARE(sentOf("clublog"), QString("R"));
        QCOMPARE(sentOf("eqsl"), QString("Y"));
        QCOMPARE(sentOf("hrdlog"), QString("N"));
        QCOMPARE(sentOf("card"), QString("Y"));
        // Tornano fra i da-mandare, anche da dietro la data limite: QRZ ha gia' un suo id.
        QCOMPARE(db.qsosToUpload("lotw"), QList<qint64>{id});
        QCOMPARE(db.qsosToUpload("qrz", 0, QDate(2026, 6, 1)), QList<qint64>{id});
        // Una seconda correzione non trova piu' niente da rimandare.
        QVERIFY(db.markSentForResend(id).isEmpty());
        // E un QSO senza stati non da' errori.
        QVERIFY(db.markSentForResend(id + 99).isEmpty());
    }

    // Lo stesso QSO a mano si puo' riscrivere: con il controllo spento entra, con il controllo
    // acceso (Decodium, UDP) e' un doppione come sempre.
    void activationCanLogTheSameContactAgain()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        AdifRecord r{{"CALL", "IK0XYZ"}, {"QSO_DATE", "20260101"}, {"TIME_ON", "1000"}, {"BAND", "20m"}, {"MODE", "SSB"}};
        QCOMPARE(db.insertQso(r, "manual", "test", true).status, InsertResult::Status::Inserted);
        QCOMPARE(db.insertQso(r, "manual", "test", true).status, InsertResult::Status::Duplicate);
        QCOMPARE(db.insertQso(r, "manual", "test", true, 0, false).status, InsertResult::Status::Inserted);
        QCOMPARE(db.qsoCount(), 2);
    }

    void markedSentClearsOnlyThatServiceError()
    {
        const QList<QPair<QString, QString>> services{
            {"qrz", "QRZCOM_QSO_UPLOAD_STATUS"}, {"lotw", "LOTW_QSL_SENT"},
            {"clublog", "CLUBLOG_QSO_UPLOAD_STATUS"}, {"hrdlog", "HRDLOG_QSO_UPLOAD_STATUS"},
            {"eqsl", "EQSL_QSL_SENT"}, {"card", "QSL_SENT"}
        };
        for (const auto& service : services) {
            LogDatabase db;
            QVERIFY(db.open(":memory:"));
            const auto result = db.insertQso({{"CALL", "UN0GY"}, {"QSO_DATE", "20261121"},
                                               {"TIME_ON", "1200"}, {"BAND", "20m"}, {"MODE", "FT8"}}, "manual");
            QVERIFY(result.id > 0);
            QslState rejected;
            rejected.service = service.first;
            rejected.sent = "N";
            rejected.rcvd = "Y";
            rejected.rcvdDate = "20261120";
            rejected.remoteId = "12345";
            rejected.lastError = "example rejected";
            QVERIFY(db.writeQslState(result.id, rejected, true));
            auto errorCount = [&] {
                for (const auto& row : db.qslSummary())
                    if (row.value("service").toString() == service.first)
                        return row.value("errors").toInt();
                return -1;
            };
            QCOMPARE(errorCount(), 1);
            auto record = *db.record(result.id);
            record.set("COMMENT", "Unrelated edit");
            QCOMPARE(db.updateQso(result.id, record).status, InsertResult::Status::Inserted);
            QCOMPARE(errorCount(), 1);
            record = *db.record(result.id);
            record.set(service.second, "Y");
            QCOMPARE(db.updateQso(result.id, record).status, InsertResult::Status::Inserted);
            QCOMPARE(errorCount(), 0);
            const auto states = db.qslStatus(result.id);
            QCOMPARE(states.size(), 1);
            QCOMPARE(states.first().sent, QString("Y"));
            QCOMPARE(states.first().remoteId, QString("12345"));
            if (service.first == "lotw" || service.first == "qrz" || service.first == "eqsl" || service.first == "card") {
                QCOMPARE(states.first().rcvd, QString("Y"));
                QCOMPARE(states.first().rcvdDate, QString("20261120"));
            }
        }
    }

    void editPreservesNonAdifServiceStates()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        AdifRecord record{{"CALL", "K1ABC"}, {"QSO_DATE", "20260101"}, {"TIME_ON", "1000"},
                          {"BAND", "20m"}, {"MODE", "FT8"}};
        const auto inserted = db.insertQso(record, "manual", "test", true);
        QCOMPARE(inserted.status, InsertResult::Status::Inserted);
        const qint64 id = inserted.id;
        QslState crx;
        crx.service = "crx"; crx.sent = "Y"; crx.sentDate = "20260102";
        crx.rcvd = "Y"; crx.rcvdDate = "20260103"; crx.remoteId = "1:101";
        crx.lastError = "old error"; crx.via = "E";
        QVERIFY(db.setQslState(id, crx));
        QslState wavelog;
        wavelog.service = "wavelog"; wavelog.sent = "Y"; wavelog.sentDate = "20260104";
        QVERIFY(db.setQslState(id, wavelog));
        QslState eqsl;
        eqsl.service = "eqsl"; eqsl.sent = "Y";
        QVERIFY(db.setQslState(id, eqsl));

        auto edited = db.record(id);
        QVERIFY(edited);
        edited->set("COMMENT", "edited");
        QCOMPARE(db.updateQso(id, *edited).status, InsertResult::Status::Inserted);
        QHash<QString, QslState> states;
        for (const auto& state : db.qslStatus(id)) states.insert(state.service, state);
        QVERIFY(states.contains("crx"));
        QCOMPARE(states.value("crx").sent, crx.sent);
        QCOMPARE(states.value("crx").sentDate, crx.sentDate);
        QCOMPARE(states.value("crx").rcvd, crx.rcvd);
        QCOMPARE(states.value("crx").rcvdDate, crx.rcvdDate);
        QCOMPARE(states.value("crx").remoteId, crx.remoteId);
        QCOMPARE(states.value("crx").lastError, crx.lastError);
        QCOMPARE(states.value("crx").via, crx.via);
        QVERIFY(states.contains("wavelog"));
        QCOMPARE(states.value("wavelog").sent, wavelog.sent);
        QCOMPARE(states.value("wavelog").sentDate, wavelog.sentDate);
        QCOMPARE(states.value("eqsl").sent, QString("Y"));
        QVERIFY(db.qsosToUpload("wavelog").isEmpty());
        QVERIFY(db.qsosToUpload("eqsl").isEmpty());
        db.queueRemoteEdit(id);
        QCOMPARE(db.qsosToUpload("crx"), QList<qint64>{id});
        for (const auto& state : db.qslStatus(id)) {
            if (state.service == QLatin1String("crx")) {
                QCOMPARE(state.sent, QString("R"));
                QCOMPARE(state.remoteId, crx.remoteId);
            }
        }

        edited = db.record(id);
        QVERIFY(edited);
        edited->set("EQSL_QSL_SENT", "N");
        QCOMPARE(db.updateQso(id, *edited).status, InsertResult::Status::Inserted);
        QCOMPARE(db.qsosToUpload("eqsl"), QList<qint64>{id});
    }

    void crxFollowsEditsAndDeletions()
    {
        // CRX corregge e cancella: un QSO gia' li' e poi corretto torna in
        // coda, uno cancellato qui resta da togliere anche li'.
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        QCOMPARE(db.importAdif("<CALL:4>K1AB<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:3>FT8<EOR>"
                               "<CALL:4>K2CD<QSO_DATE:8>20260101<TIME_ON:4>1100<BAND:3>20m<MODE:3>FT8<EOR>")
                     .inserted, 2);
        const QList<qint64> ids = db.qsosToUpload("crx");
        QCOMPARE(ids.size(), 2);
        for (const qint64 id : ids) {
            QslState st;
            st.service = "crx";
            st.sent = "Y";
            st.remoteId = QString("1:%1").arg(100 + id);
            QVERIFY(db.setQslState(id, st));
        }
        QCOMPARE(db.uploadPendingCount("crx"), 0);

        db.queueRemoteEdit(ids.at(0));
        QCOMPARE(db.qsosToUpload("crx"), QList<qint64>{ids.at(0)});
        // Anche se e' piu' vecchio del "da quel giorno": CRX ce l'ha gia'.
        QCOMPARE(db.qsosToUpload("crx", 0, QDate(2026, 6, 1)), QList<qint64>{ids.at(0)});

        QVERIFY(db.softDeleteQso(ids.at(1)));
        const auto gone = db.remoteDeletions("crx");
        QCOMPARE(gone.size(), 1);
        QCOMPARE(gone.first().first, ids.at(1));
        QCOMPARE(gone.first().second, QString("1:%1").arg(100 + ids.at(1)));
        QCOMPARE(db.uploadPendingCount("crx"), 2);

        QVERIFY(db.forgetRemote(ids.at(1), "crx"));
        QVERIFY(db.remoteDeletions("crx").isEmpty());
        QCOMPARE(db.uploadPendingCount("crx"), 1);
        // Gli altri servizi non si toccano: LoTW non sa correggere.
        QslState lotw;
        lotw.service = "lotw";
        lotw.sent = "Y";
        lotw.remoteId = "x";
        QVERIFY(db.setQslState(ids.at(0), lotw));
        db.queueRemoteEdit(ids.at(0));
        QVERIFY(db.qsosToUpload("lotw").isEmpty());
    }

    void editKeepsHistoryAndRestores()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const auto ins = db.insertQso({{"CALL", "9A3XY"}, {"QSO_DATE", "20260916"}, {"TIME_ON", "145215"},
                                       {"BAND", "20m"}, {"MODE", "FT2"}, {"NAME", "Ivan"}}, "udp_decodium");
        QCOMPARE(ins.status, InsertResult::Status::Inserted);

        AdifRecord edited = *db.record(ins.id);
        edited.set("NAME", "Ivan Horvat");
        edited.set("LOTW_QSL_SENT", "Y");
        QCOMPARE(db.updateQso(ins.id, edited).status, InsertResult::Status::Inserted);

        const auto m = db.meta(ins.id);
        QCOMPARE(m->revision, 2);
        QVERIFY(m->dirty);
        QCOMPARE(db.record(ins.id)->value("NAME"), QString("Ivan Horvat"));
        QCOMPARE(db.qslStatus(ins.id).size(), 1);

        const auto hist = db.history(ins.id);
        QCOMPARE(hist.size(), 1);
        QCOMPARE(hist.first().revision, 1);
        QCOMPARE(hist.first().record.value("NAME"), QString("Ivan"));

        QCOMPARE(db.restoreRevision(ins.id, hist.first().id).status, InsertResult::Status::Inserted);
        QCOMPARE(db.record(ins.id)->value("NAME"), QString("Ivan"));
        QCOMPARE(db.qslStatus(ins.id).size(), 0);
        QCOMPARE(db.meta(ins.id)->revision, 3);
        QCOMPARE(db.history(ins.id).size(), 2);

        // Dentro una transazione aperta da chi chiama (import, correzioni in blocco).
        QVERIFY(db.connection().transaction());
        AdifRecord again = *db.record(ins.id);
        again.set("DXCC", "497");
        QCOMPARE(db.updateQso(ins.id, again).status, InsertResult::Status::Inserted);
        QVERIFY(db.connection().commit());
        QCOMPARE(db.record(ins.id)->value("DXCC"), QString("497"));
        QCOMPARE(db.meta(ins.id)->revision, 4);

        QVERIFY(db.softDeleteQso(ins.id));
        QCOMPARE(db.qsoCount(), 0);
        QVERIFY(db.meta(ins.id)->deleted);
        QCOMPARE(db.history(ins.id).first().reason, QString("delete"));
        QCOMPARE(db.idsWithoutDxcc().size(), 0);
    }

    void stationProfiles()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        StationProfile home;
        home.name = "Home JN71DC";
        home.stationCallsign = "iu8lmc";
        home.myGridsquare = "JN71DC";
        home.isDefault = true;
        const qint64 homeId = db.saveStationProfile(home);
        QVERIFY(homeId > 0);

        StationProfile portable = home;
        portable.name = "Portable /P";
        portable.stationCallsign = "IU8LMC/P";
        const qint64 portableId = db.saveStationProfile(portable);
        QVERIFY(portableId > 0);

        // Il secondo predefinito toglie il titolo al primo.
        auto profiles = db.stationProfiles();
        QCOMPARE(profiles.size(), 2);
        QCOMPARE(db.stationProfile(homeId)->isDefault, false);
        QCOMPARE(db.stationProfile(portableId)->isDefault, true);
        QCOMPARE(db.stationProfile(homeId)->stationCallsign, QString("IU8LMC"));
        QCOMPARE(db.profileForCallsign("iu8lmc/p"), portableId);

        db.insertQso({{"CALL", "K1AB"}, {"QSO_DATE", "20260101"}, {"TIME_ON", "1000"}, {"BAND", "20m"}, {"MODE", "SSB"}},
                     "manual", {}, true, homeId);
        QCOMPARE(db.stationProfile(homeId)->qsoCount, 1);

        QVERIFY(db.deleteStationProfile(homeId));
        QCOMPARE(db.stationProfiles(false).size(), 1);
        QCOMPARE(db.stationProfile(homeId)->qsoCount, 1);
    }

    void routesSimultaneousOperatorQsosToSeparateProfiles()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));

        StationProfile gbc;
        gbc.name = QStringLiteral("YL3GBC");
        gbc.stationCallsign = QStringLiteral("YL3GBC");
        gbc.operatorCall = QStringLiteral("YL3GBC");
        const qint64 gbcId = db.saveStationProfile(gbc);
        QVERIFY(gbcId > 0);

        StationProfile aug;
        aug.name = QStringLiteral("YL3AUG");
        aug.stationCallsign = QStringLiteral("YL3AUG");
        aug.operatorCall = QStringLiteral("YL3AUG");
        const qint64 augId = db.saveStationProfile(aug);
        QVERIFY(augId > 0);

        // A/B: due identita' esterne contemporanee, due profili diversi.
        QCOMPARE(db.profileForIdentity(QStringLiteral("YL3GBC"), QString()), gbcId);
        QCOMPARE(db.profileForIdentity(QStringLiteral("YL3AUG"), QString()), augId);
        QCOMPARE(db.profileForIdentity(QString(), QStringLiteral("YL3AUG")), augId);

        const auto a = db.insertQso({{"CALL", "K1GBC"}, {"QSO_DATE", "20261026"},
                                     {"TIME_ON", "100000"}, {"BAND", "20m"}, {"MODE", "CW"},
                                     {"STATION_CALLSIGN", "YL3GBC"}},
                                    QStringLiteral("udp_decodium"), QStringLiteral("Decodium"), false, gbcId);
        const auto b = db.insertQso({{"CALL", "K1AUG"}, {"QSO_DATE", "20261026"},
                                     {"TIME_ON", "100100"}, {"BAND", "20m"}, {"MODE", "CW"},
                                     {"STATION_CALLSIGN", "YL3AUG"}},
                                    QStringLiteral("udp_decodium"), QStringLiteral("Decodium"), false, augId);
        QCOMPARE(a.status, InsertResult::Status::Inserted);
        QCOMPARE(b.status, InsertResult::Status::Inserted);
        QCOMPARE(db.meta(a.id)->stationProfileId, gbcId);
        QCOMPARE(db.meta(b.id)->stationProfileId, augId);
        QCOMPARE(db.stationProfile(gbcId)->qsoCount, 1);
        QCOMPARE(db.stationProfile(augId)->qsoCount, 1);
    }

    void refusesAmbiguousOperatorRouting()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        StationProfile home;
        home.name = QStringLiteral("Home");
        home.stationCallsign = QStringLiteral("YL3GBC");
        home.operatorCall = QStringLiteral("YL3GBC");
        const qint64 homeId = db.saveStationProfile(home);
        QVERIFY(homeId > 0);
        StationProfile portable = home;
        portable.id = 0;
        portable.uuid.clear();
        portable.name = QStringLiteral("Portable");
        portable.stationCallsign = QStringLiteral("YL3GBC/P");
        QVERIFY(db.saveStationProfile(portable) > 0);

        // Con il solo OPERATOR non si conosce il luogo: mai scegliere in modo
        // arbitrario un profilo, mentre il nominativo completo resta risolvibile.
        QCOMPARE(db.profileForIdentity(QString(), QStringLiteral("YL3GBC")), qint64(0));
        QCOMPARE(db.profileForIdentity(QStringLiteral("YL3GBC/P"), QStringLiteral("YL3GBC")),
                 db.profileForCallsign(QStringLiteral("YL3GBC/P")));
    }

    void awardStatsAndBackup()
    {
        LogDatabase db;
        const QString dir = QDir::temp().filePath("decolog-test-" + QString::number(QCoreApplication::applicationPid()));
        QDir().mkpath(dir);
        QVERIFY(db.open(dir + "/log.sqlite"));
        const auto a = db.insertQso({{"CALL", "9A3XY"}, {"QSO_DATE", "20260916"}, {"TIME_ON", "1452"}, {"BAND", "20m"},
                                     {"MODE", "FT2"}, {"DXCC", "497"}, {"GRIDSQUARE", "JN75WS"}, {"LOTW_QSL_RCVD", "Y"}}, "udp_decodium");
        const auto b = db.insertQso({{"CALL", "9A1AA"}, {"QSO_DATE", "20260916"}, {"TIME_ON", "1500"}, {"BAND", "40m"},
                                     {"MODE", "FT2"}, {"DXCC", "497"}, {"GRIDSQUARE", "JN85"}}, "udp_decodium");
        db.insertQso({{"CALL", "W1AW"}, {"QSO_DATE", "20260916"}, {"TIME_ON", "1510"}, {"BAND", "20m"},
                      {"MODE", "FT8"}, {"DXCC", "291"}, {"GRIDSQUARE", "FN31"}}, "udp_decodium");
        db.insertQso({{"CALL", "EA8XX"}, {"QSO_DATE", "20260916"}, {"TIME_ON", "1520"}, {"BAND", "20m"},
                      {"MODE", "SSB"}, {"SUBMODE", "USB"}}, "manual");

        const Ft2Award award = db.ft2Award();
        QCOMPARE(award.qsos, 2);
        QCOMPARE(award.dxccWorked, 1);
        QCOMPARE(award.dxccConfirmed, 1);
        QCOMPARE(award.gridsWorked, 2);
        QCOMPARE(award.gridsConfirmed, 1);
        QVERIFY(db.isFirstFt2Dxcc(a.id));    // 14:52, prima di b
        QVERIFY(!db.isFirstFt2Dxcc(b.id));   // 15:00, stesso DXCC gia' lavorato

        const auto byBand = db.countByBand();
        QCOMPARE(byBand.size(), 2);
        QCOMPARE(byBand.first().key, QString("40m"));
        QCOMPARE(db.countByMode().first().key, QString("FT2"));
        QStringList modes;
        for (const auto& row : db.countByMode())
            modes << row.key;
        QVERIFY(modes.contains("SSB"));    // SSB/USB si legge SSB
        QVERIFY(!modes.contains("USB"));

        const QString copy = dir + "/backup.sqlite";
        QVERIFY2(db.backupTo(copy), qPrintable(db.lastError()));
        LogDatabase restored;
        QVERIFY(restored.open(copy));
        QCOMPARE(restored.qsoCount(), 4);
        restored.close();
        db.close();
        QDir(dir).removeRecursively();
    }

    void everythingGoesBackInTheCloudQueue()
    {
        LogDatabase db;
        QVERIFY(db.open(QStringLiteral(":memory:")));
        const qint64 a = db.insertQso({{"CALL", "K1ABC"}, {"QSO_DATE", "20260101"}, {"TIME_ON", "1200"},
                                       {"BAND", "20m"}, {"MODE", "FT8"}}, "import").id;
        QVERIFY(a > 0);
        // Appena scritto e' da mandare; quando il Cloud l'ha preso, non piu'.
        QVERIFY(db.markSynced(a, 1));
        QCOMPARE(db.dirtyQsos().size(), 0);

        // Svuotato il Cloud, lassu' non c'e' piu' niente: tutto torna in coda.
        QCOMPARE(db.markAllDirty(), 1);
        QCOMPARE(db.dirtyQsos().size(), 1);
    }

    void maidenheadMath()
    {
        const auto jn71 = maidenhead::toLatLon("JN71DC");
        const auto jn75 = maidenhead::toLatLon("jn75ws");
        QVERIFY(jn71 && jn75);
        QVERIFY(qAbs(jn71->lat - 41.1042) < 0.01);
        QVERIFY(qAbs(jn71->lon - 14.2917) < 0.01);
        const double km = maidenhead::distanceKm(*jn71, *jn75);
        QVERIFY2(km > 520 && km < 550, qPrintable(QString::number(km)));
        const double az = maidenhead::azimuthDeg(*jn71, *jn75);
        QVERIFY2(az > 0 && az < 30, qPrintable(QString::number(az)));
        QVERIFY(!maidenhead::toLatLon("ZZ00"));
        QVERIFY(!maidenhead::toLatLon("JN7"));

        // E la strada all'indietro: dalla posizione al locatore, e ritorno.
        QCOMPARE(maidenhead::fromLatLon(41.1042, 14.2917), QStringLiteral("JN71DC"));
        QCOMPARE(maidenhead::fromLatLon(41.1042, 14.2917, 4), QStringLiteral("JN71"));
        QCOMPARE(maidenhead::fromLatLon(51.05, 13.74), QStringLiteral("JO61UB"));
        QCOMPARE(maidenhead::fromLatLon(0.0, 0.0, 4), QStringLiteral("JJ00"));
        const auto back = maidenhead::toLatLon(maidenhead::fromLatLon(-33.87, 151.21));
        QVERIFY(back);
        QVERIFY(qAbs(back->lat + 33.87) < 0.03 && qAbs(back->lon - 151.21) < 0.06);
        // Una posizione che non sta nel mondo non fa un locatore.
        QVERIFY(maidenhead::fromLatLon(95.0, 0.0).isEmpty());
        QVERIFY(maidenhead::fromLatLon(0.0, -200.0).isEmpty());
    }

    void migrationRepairsHistoricalProfileLinksAtomically()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("legacy.sqlite"); qint64 profileId=0, qsoId=0; int revision=0;
        {
            LogDatabase db; QVERIFY(db.open(path)); StationProfile p; p.name="Home"; p.stationCallsign="K1TEST";
            p.operatorCall="K1OP"; p.operatingLocation="site-1"; p.myDxcc=291; p.myGridsquare="FN20";
            profileId=db.saveStationProfile(p); QVERIFY(profileId>0); revision=db.stationProfile(profileId)->revision;
            qsoId=db.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"manual").id; QVERIFY(qsoId>0);
            QSqlQuery q(db.connection()); QVERIFY(q.exec(QStringLiteral("UPDATE station_profile SET operator='K2OP', operating_location='site-2', my_dxcc=110 WHERE id=%1").arg(profileId)));
            QVERIFY(q.exec("DELETE FROM schema_version WHERE version >= 38"));
            QVERIFY(q.exec("CREATE TRIGGER reject_repair BEFORE INSERT ON operating_location WHEN NEW.location_key='site-2' BEGIN SELECT RAISE(ABORT,'simulated'); END"));
        }
        { LogDatabase failed; QVERIFY(!failed.open(path)); }
        {
            const QString connectionName=QStringLiteral("profile-repair-inspect");
            { QSqlDatabase raw=QSqlDatabase::addDatabase("QSQLITE",connectionName); raw.setDatabaseName(path); QVERIFY(raw.open()); QSqlQuery q(raw);
              QVERIFY(q.exec("SELECT max(version) FROM schema_version") && q.next()); QCOMPARE(q.value(0).toInt(),37);
              QVERIFY(q.exec("SELECT COUNT(*) FROM operator_profile WHERE callsign='K2OP'") && q.next()); QCOMPARE(q.value(0).toInt(),0);
              QVERIFY(q.exec("DROP TRIGGER reject_repair")); raw.close(); }
            QSqlDatabase::removeDatabase(connectionName);
        }
        {
            LogDatabase db; QVERIFY2(db.open(path),qPrintable(db.lastError())); QCOMPARE(db.schemaVersion(),kSchemaVersion);
            const auto p=db.stationProfile(profileId); QVERIFY(p); QCOMPARE(p->revision,revision); QCOMPARE(p->operatorCall,QString("K2OP"));
            QCOMPARE(p->operatingLocation,QString("site-2")); QCOMPARE(p->dxccEntityId,qint64(110)); QVERIFY(p->operatorProfileId>0); QVERIFY(p->operatingLocationId>0);
            QSqlQuery q(db.connection()); QVERIFY(q.exec(QStringLiteral("SELECT callsign FROM operator_profile WHERE id=%1").arg(p->operatorProfileId)) && q.next()); QCOMPARE(q.value(0).toString(),QString("K2OP"));
            QVERIFY(q.exec(QStringLiteral("SELECT location_key FROM operating_location WHERE id=%1").arg(p->operatingLocationId)) && q.next()); QCOMPARE(q.value(0).toString(),QString("site-2"));
            QVERIFY(db.record(qsoId)); QCOMPARE(db.record(qsoId)->value("CALL"),QString("K1ABC")); QCOMPARE(db.qsoCount(),qint64(1));
        }
        { LogDatabase reopened; QVERIFY(reopened.open(path)); QCOMPARE(reopened.schemaVersion(),kSchemaVersion); QCOMPARE(reopened.qsoCount(),qint64(1)); }
    }

    void migrationFromV1()
    {
        const QString path = QDir::temp().filePath("decolog-v1-test.sqlite");
        QFile::remove(path);
        {
            QSqlDatabase raw = QSqlDatabase::addDatabase("QSQLITE", "v1");
            raw.setDatabaseName(path);
            QVERIFY(raw.open());
            QSqlQuery q(raw);
            QVERIFY(q.exec("CREATE TABLE schema_version (version INTEGER NOT NULL, applied_at TEXT)"));
            QVERIFY(q.exec("INSERT INTO schema_version (version) VALUES (1)"));
            QVERIFY(q.exec("CREATE TABLE qso (id INTEGER PRIMARY KEY, call TEXT NOT NULL, notes TEXT)"));
            // La v1 aveva gia' gli stati QSL, senza la colonna della via.
            QVERIFY(q.exec("CREATE TABLE qsl_status (qso_id INTEGER NOT NULL, service TEXT NOT NULL, "
                           "sent TEXT NOT NULL DEFAULT 'N', sent_date TEXT, rcvd TEXT NOT NULL DEFAULT 'N', "
                           "rcvd_date TEXT, remote_id TEXT, last_error TEXT, PRIMARY KEY (qso_id, service))"));
            raw.close();
        }
        QSqlDatabase::removeDatabase("v1");
        {
            LogDatabase db;
            QVERIFY2(db.open(path), qPrintable(db.lastError()));
            QCOMPARE(db.schemaVersion(), kSchemaVersion);
            QSqlQuery q(db.connection());
            QVERIFY(q.exec("SELECT COUNT(*) FROM pragma_table_info('qso') WHERE name = 'tags'") && q.next());
            QCOMPARE(q.value(0).toInt(), 1);
            QVERIFY(q.exec("SELECT COUNT(*) FROM pragma_table_info('qsl_status') WHERE name = 'via'") && q.next());
            QCOMPARE(q.value(0).toInt(), 1);
            QVERIFY(q.exec("SELECT COUNT(*) FROM pragma_table_info('qso') WHERE name = 'sat_mode'") && q.next());
            QCOMPARE(q.value(0).toInt(), 1);
            // L'ultimo passo, quello del riferimento di un programma (il DCI dei
            // castelli): un log vecchio deve arrivare fino a qui, non fermarsi a
            // meta' strada.
            QVERIFY(q.exec("SELECT COUNT(*) FROM pragma_table_info('qso') WHERE name = 'sig_info'") && q.next());
            QCOMPARE(q.value(0).toInt(), 1);
            db.close();
        }
        {
            // Un log con il sottomodo prende anche il suo indice (v6).
            LogDatabase fresh;
            QVERIFY(fresh.open(":memory:"));
            QSqlQuery q(fresh.connection());
            QVERIFY(q.exec("SELECT COUNT(*) FROM sqlite_master WHERE type = 'index' AND name = 'idx_qso_submode'")
                    && q.next());
            QCOMPARE(q.value(0).toInt(), 1);
        }
        {
            LogDatabase db;
            // Una seconda apertura non rifa la migrazione.
            QVERIFY(db.open(path));
            QCOMPARE(db.schemaVersion(), kSchemaVersion);
        }
        QFile::remove(path);
    }

    void tags()
    {
        QCOMPARE(LogDatabase::splitTags(" pota , Field  Day,POTA,,portable"), QStringList({"pota", "Field Day", "portable"}));

        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const qint64 a = db.insertQso({{"CALL", "K1AB"}, {"QSO_DATE", "20260101"}, {"TIME_ON", "1000"}, {"BAND", "20m"},
                                       {"MODE", "FT8"}, {"APP_DECOLOG_TAGS", "pota, pota ,portable"}}, "import").id;
        const qint64 b = db.insertQso({{"CALL", "K2AB"}, {"QSO_DATE", "20260102"}, {"TIME_ON", "1000"}, {"BAND", "20m"},
                                       {"MODE", "FT8"}}, "import").id;
        QCOMPARE(db.record(a)->value("APP_DECOLOG_TAGS"), QString("pota,portable"));

        QCOMPARE(db.setTag({a, b}, "Field Day", true), 2);
        QCOMPARE(db.setTag({a, b}, "field day", true), 0);   // gia' presente, maiuscole a parte
        QCOMPARE(db.record(b)->value("APP_DECOLOG_TAGS"), QString("Field Day"));
        QCOMPARE(db.history(b).first().reason, QString("tag"));

        QCOMPARE(db.setTag({a}, "POTA", false), 1);
        QCOMPARE(db.record(a)->value("APP_DECOLOG_TAGS"), QString("portable,Field Day"));

        const auto counts = db.tagCounts();
        QCOMPARE(counts.size(), 2);
        QCOMPARE(counts.at(0).key, QString("Field Day"));
        QCOMPARE(counts.at(0).count, 2);

        // Le etichette tornano nell'export ADIF. Il tipo si scrive per esteso:
        // con le sole graffe un compilatore puo' vederci anche la versione che
        // prende una stringa, e su Linux si ferma li'.
        QVERIFY(db.exportAdif(QList<qint64>{a}).contains("<app_decolog_tags:18>portable,Field Day"));
    }

    void workedBefore()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        db.insertQso({{"CALL", "K1AB"}, {"QSO_DATE", "20260101"}, {"TIME_ON", "1000"}, {"BAND", "20m"}, {"MODE", "FT8"}, {"NAME", "Bob"}}, "import");
        db.insertQso({{"CALL", "K1AB"}, {"QSO_DATE", "20260201"}, {"TIME_ON", "1000"}, {"BAND", "40m"}, {"MODE", "MFSK"}, {"SUBMODE", "FT2"}}, "import");
        const WorkedBefore wb = db.workedBefore("k1ab");
        QCOMPARE(wb.count, 2);
        QCOMPARE(wb.bands, QStringList({"40m", "20m"}));
        QCOMPARE(wb.lastMode, QString("FT2"));
        QCOMPARE(wb.name, QString("Bob"));
        QCOMPARE(db.workedBefore("N0NE").count, 0);
    }

    // La griglia banda x modo: una casella per banda e gruppo di modo, con le
    // conferme messe insieme da servizi diversi dello stesso QSO.
    void bandModeSlots()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        // Due digitali diversi sulla stessa banda: una casella sola.
        QCOMPARE(db.importAdif("<CALL:6>JA1ZZZ<QSO_DATE:8>20260101<TIME_ON:4>1000<BAND:3>20m<MODE:3>FT8"
                               "<DXCC:3>339<LOTW_QSL_RCVD:1>Y<EOR>"
                               "<CALL:6>JA1ZZZ<QSO_DATE:8>20260102<TIME_ON:4>1000<BAND:3>20m<MODE:4>RTTY"
                               "<DXCC:3>339<EQSL_QSL_RCVD:1>Y<EOR>"
                               // Stessa banda, ma in CW: casella a parte.
                               "<CALL:6>JA1ZZZ<QSO_DATE:8>20260103<TIME_ON:4>1000<BAND:3>20m<MODE:2>CW"
                               "<DXCC:3>339<EOR>"
                               // La fonia, e un'altra stazione della stessa entita'.
                               "<CALL:6>JA1ZZZ<QSO_DATE:8>20260104<TIME_ON:4>1000<BAND:3>40m<MODE:3>SSB"
                               "<DXCC:3>339<EOR>"
                               "<CALL:6>JA3ABC<QSO_DATE:8>20260105<TIME_ON:4>1000<BAND:3>15m<MODE:3>SSB"
                               "<DXCC:3>339<EOR>").inserted, 5);

        auto describe = [](const QList<LogDatabase::BandModeSlot>& list) {
            QStringList out;
            for (const auto& s : list) {
                QString marks;
                if (s.lotw) marks += "L";
                if (s.eqsl) marks += "e";
                if (s.card) marks += "K";
                out << s.band + "/" + s.group + "/" + QString::number(s.count) + (marks.isEmpty() ? "" : "/" + marks);
            }
            out.sort();
            return out;
        };

        QCOMPARE(describe(db.bandModeSlotsForCall("ja1zzz")),
                 QStringList({"20m/CW/1", "20m/DATA/2/Le", "40m/PHONE/1"}));
        // L'entita' aggiunge quello che hanno fatto le altre stazioni.
        QCOMPARE(describe(db.bandModeSlotsForDxcc(339)),
                 QStringList({"15m/PHONE/1", "20m/CW/1", "20m/DATA/2/Le", "40m/PHONE/1"}));
        QVERIFY(db.bandModeSlotsForCall("N0NE").isEmpty());
        QVERIFY(db.bandModeSlotsForDxcc(0).isEmpty());
        bool ok = false;
        auto rows = db.qsosForBandModeSlot("ja1zzz", 0, "20m", "DATA", &ok);
        QVERIFY(ok);
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows.at(0).toMap().value("mode").toString(), QString("RTTY"));
        QVERIFY(rows.at(0).toMap().value("confirmed").toBool());
        QVERIFY(rows.at(1).toMap().value("services").toString().contains("lotw"));
        rows = db.qsosForBandModeSlot({}, 339, "15m", "PHONE", &ok);
        QVERIFY(ok);
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.at(0).toMap().value("call").toString(), QString("JA3ABC"));
        QVERIFY(!rows.at(0).toMap().value("confirmed").toBool());
        QCOMPARE(db.qsosForBandModeSlot({}, 339, "20m", "CW", &ok).size(), 1);
        QVERIFY(ok);
        QVERIFY(db.qsosForBandModeSlot({}, 339, "20m", "invalid", &ok).isEmpty());
        QVERIFY(!ok);
    }
};

QTEST_GUILESS_MAIN(TestDatabase)
#include "tst_database.moc"
