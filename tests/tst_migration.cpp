// Venire da un altro programma: un foglio di calcolo, il database di N1MM
// Logger+, le conferme di QRZ scritte nei campi suoi. E poi mettere in ordine
// quello che e' arrivato: un campo cambiato su molti QSO, i doppioni uniti.
#include "core/LogDatabase.h"
#include "core/LogMigration.h"

#include <QFile>
#include <QStringConverter>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <algorithm>

using namespace decolog::core;

class TestMigration : public QObject
{
    Q_OBJECT

private slots:
    void realAdifDuplicateAuditOptIn()
    {
        const QString source=qEnvironmentVariable("DECODXLOG_MIGRATION_ADIF_FIXTURE"); if (source.isEmpty()) QSKIP("explicit ADIF source required");
        QFile input(source); QVERIFY(input.open(QIODevice::ReadOnly)); const auto records=adif::parse(input.readAll()).records; QVERIFY(!records.isEmpty());
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("audit.sqlite"))); QVERIFY(db.connection().transaction());
        QHash<qint64,qsizetype> original; int duplicates=0, identical=0, distinct=0; qint64 maxSeconds=0;
        const auto mapFields=[](const AdifRecord& r) { QMap<QString,QString> out; for (const auto& f:r.fields()) out.insert(f.name,f.value); return out; };
        const auto instant=[](const AdifRecord& r) { const QString date=r.value("QSO_DATE"),time=r.value("TIME_ON").leftJustified(6,'0'); return QDateTime(QDate::fromString(date,"yyyyMMdd"),QTime::fromString(time,"HHmmss"),QTimeZone::utc()); };
        for (qsizetype i=0;i<records.size();++i) {
            AdifRecord mapped=records.at(i); migration::mapProgramFields(mapped);
            const auto result=db.insertQso(mapped,"migration-test",{},false,0);
            if (result.status==InsertResult::Status::Inserted) original.insert(result.id,i);
            else if (result.status==InsertResult::Status::Duplicate) {
                ++duplicates; QVERIFY(original.contains(result.id)); const auto& previous=records.at(original.value(result.id));
                if (mapFields(previous)==mapFields(records.at(i))) ++identical; else ++distinct;
                const auto a=instant(previous),b=instant(records.at(i)); QVERIFY(a.isValid() && b.isValid()); maxSeconds=qMax(maxSeconds,qAbs(a.secsTo(b)));
                const auto left=mapFields(previous),right=mapFields(records.at(i)); QSet<QString> fields;
                for (auto it=left.cbegin();it!=left.cend();++it) if (right.value(it.key())!=it.value() || !right.contains(it.key())) fields.insert(it.key());
                for (auto it=right.cbegin();it!=right.cend();++it) if (left.value(it.key())!=it.value() || !left.contains(it.key())) fields.insert(it.key());
                auto names=fields.values(); names.sort(); qInfo() << "Duplicate field differences" << names << "time difference seconds" << qAbs(a.secsTo(b));
            } else QFAIL("unexpected invalid record in isolated duplicate audit");
        }
        QVERIFY(db.connection().commit()); QCOMPARE(identical+distinct,duplicates);
        const QByteArray expected=qgetenv("DECODXLOG_MIGRATION_EXPECT_DUPLICATES");
        if (!expected.isEmpty()) { bool ok=false; const int count=expected.toInt(&ok); QVERIFY(ok); QCOMPARE(duplicates,count); }
        qInfo() << "Real ADIF duplicate audit: duplicates" << duplicates << "identical full field maps" << identical << "different field maps" << distinct << "maximum time difference seconds" << maxSeconds;
    }

    void csvUtf8ReplacementCharacterDoesNotCorruptText()
    {
        QString error;
        const QByteArray utf8 = QString::fromUtf8("Call,Name,Comment\nK1ABC,Jos\xC3\xA9,\xEF\xBF\xBD\n").toUtf8();
        const auto rows = migration::readCsv(utf8, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().value("NAME"), QString::fromUtf8("Jos\xC3\xA9"));
        QCOMPARE(rows.first().value("COMMENT"), QString(QChar::ReplacementCharacter));
        const QByteArray latin1 = QByteArray("Call,Name\nK1ABC,Jos") + char(0xe9) + '\n';
        const auto legacy = migration::readCsv(latin1, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(legacy.first().value("NAME"), QString::fromUtf8("Jos\xC3\xA9"));
    }

    void csvUtf8BomRejectsInvalidBytes()
    {
        QString error;
        const QByteArray malformed = QByteArray("\xef\xbb\xbfName,Call,Comment\nJos\xc3\xa9,K1ABC,") + char(0xff) + '\n';
        QVERIFY(migration::readCsv(malformed, &error).isEmpty());
        QVERIFY(!error.isEmpty());
        error.clear();
        const QByteArray valid = QByteArray("\xef\xbb\xbfName,Call\nJos\xc3\xa9,K1ABC\n");
        const auto rows = migration::readCsv(valid, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().value("NAME"), QString::fromUtf8("Jos\xc3\xa9"));
    }

    void csvUtf16WithBom()
    {
        const QString content = QString::fromUtf8("Call\tName\tComment\nK1ABC\tJos\xc3\xa9\tQSL \xf0\x9f\x8c\x8d\n");
        for (const auto encoding : {QStringConverter::Utf16LE, QStringConverter::Utf16BE}) {
            QStringEncoder encoder(encoding);
            const QByteArray bom = encoding == QStringConverter::Utf16LE ? QByteArray::fromHex("fffe") : QByteArray::fromHex("feff");
            const QByteArray bytes = bom + encoder(content);
            QString error;
            const auto records = migration::readCsv(bytes, &error);
            QVERIFY2(error.isEmpty(), qPrintable(error));
            QCOMPARE(records.size(), 1);
            QCOMPARE(records.first().value("CALL"), QString("K1ABC"));
            QCOMPARE(records.first().value("NAME"), QString::fromUtf8("Jos\xc3\xa9"));
            QCOMPARE(records.first().value("COMMENT"), QString::fromUtf8("QSL \xf0\x9f\x8c\x8d"));
            QVERIFY(migration::readCsv(bytes.left(bytes.size() - 1), &error).isEmpty());
            QVERIFY(!error.isEmpty());
            const QByteArray unmatched = bytes + (encoding == QStringConverter::Utf16LE
                                                    ? QByteArray::fromHex("00d8") : QByteArray::fromHex("d800"));
            QVERIFY(migration::readCsv(unmatched, &error).isEmpty());
            QVERIFY(!error.isEmpty());
        }
        QString error;
        QVERIFY(migration::readCsv(QByteArray::fromHex("fffe000043000000"), &error).isEmpty());
        QVERIFY(error.contains("UTF-32"));
    }

    void utf16CsvPreviewAndImportRoundTrip()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("source.csv");
        const QString content = QString::fromUtf8("Call\tDate\tTime\tBand\tMode\tName\tComment\nK1ABC\t2026-09-10\t12:05\t20m\tCW\tJos\xc3\xa9\tQSL \xf0\x9f\x8c\x8d\n");
        QStringEncoder encoder(QStringConverter::Utf16LE);
        const QByteArray source = QByteArray::fromHex("fffe") + encoder(content);
        QFile input(path);
        QVERIFY(input.open(QIODevice::WriteOnly));
        QCOMPARE(input.write(source), qint64(source.size()));
        input.close();
        QString error, kind;
        const QByteArray converted = migration::asAdif(path, &error, &kind);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(kind, QString("csv"));
        QVERIFY(!converted.isEmpty());
        LogDatabase db;
        QVERIFY(db.open(dir.filePath("log.sqlite")));
        ImportResult preview;
        QVERIFY2(migration::estimateImport(db, converted, &preview, &error), qPrintable(error));
        QCOMPARE(preview.inserted, 1);
        QCOMPARE(db.qsoCount(), qint64(0));
        const auto imported = db.importAdif(converted, "migration-test");
        QCOMPARE(imported.inserted, 1);
        QCOMPARE(imported.invalid, 0);
        const auto record = db.record(imported.insertedIds.first());
        QVERIFY(record);
        QCOMPARE(record->value("NAME"), QString::fromUtf8("Jos\xc3\xa9"));
        QCOMPARE(record->value("COMMENT"), QString::fromUtf8("QSL \xf0\x9f\x8c\x8d"));
        QVERIFY(input.open(QIODevice::ReadOnly));
        QCOMPARE(input.readAll(), source);
        input.close();
        const QString badPath = dir.filePath("truncated.csv");
        QFile bad(badPath);
        const QByteArray truncated = source.left(source.size() - 1);
        QVERIFY(bad.open(QIODevice::WriteOnly));
        QCOMPARE(bad.write(truncated), qint64(truncated.size()));
        bad.close();
        error.clear();
        QVERIFY(migration::asAdif(badPath, &error, &kind).isEmpty());
        QVERIFY(!error.isEmpty());
        QCOMPARE(db.qsoCount(), qint64(1));
        QVERIFY(bad.open(QIODevice::ReadOnly));
        QCOMPARE(bad.readAll(), truncated);
    }

    void realAdifRoundTripOptIn()
    {
        const QString source=qEnvironmentVariable("DECODXLOG_MIGRATION_ADIF_FIXTURE");
        if (source.isEmpty()) QSKIP("set an explicitly supplied ADIF source path");
        QFile input(source); QVERIFY(input.open(QIODevice::ReadOnly)); const QByteArray bytes=input.readAll(); QVERIFY(!bytes.isEmpty());
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("isolated.sqlite")));
        const bool keep=qEnvironmentVariableIsSet("DECODXLOG_MIGRATION_KEEP_DUPLICATES");
        const auto imported=db.importAdif(bytes,"migration-test",0,{},1000,{},keep); QVERIFY(!imported.cancelled); QVERIFY(imported.inserted>0);
        QCOMPARE(db.qsoCount(),qint64(imported.inserted));
        if (keep && qEnvironmentVariableIsSet("DECODXLOG_MIGRATION_AUDIT_SOURCE")) {
            const auto originals=adif::parse(bytes).records; QCOMPARE(originals.size(),imported.insertedIds.size());
            QMap<QString,int> mismatches, normalized;
            const auto canonicalFrequency=[](const QString& input) {
                static const QRegularExpression decimal(QStringLiteral("^([0-9]+)(?:\\.([0-9]+))?$"));
                const auto match=decimal.match(input.trimmed()); if (!match.hasMatch()) return QString();
                QString whole=match.captured(1),fraction=match.captured(2);
                while (whole.size()>1 && whole.startsWith(QLatin1Char('0'))) whole.remove(0,1);
                while (fraction.endsWith(QLatin1Char('0'))) fraction.chop(1);
                return fraction.isEmpty() ? whole : whole+QLatin1Char('.')+fraction;
            };
            for (qsizetype i=0;i<originals.size();++i) {
                QString auditError; const auto saved=db.recordChecked(imported.insertedIds.at(i),&auditError); QVERIFY2(saved,qPrintable(auditError));
                for (const auto& field:originals.at(i).fields()) if (saved->value(field.name)!=field.value) {
                    const QString left=canonicalFrequency(field.value),right=canonicalFrequency(saved->value(field.name));
                    if ((field.name==QLatin1String("FREQ") || field.name==QLatin1String("FREQ_RX")) && !left.isEmpty() && left==right)
                        ++normalized[field.name];
                    else ++mismatches[field.name];
                }
            }
            qInfo() << "Frequency formatting normalized without numeric change" << normalized;
            qInfo() << "Source-to-import differing field counts" << mismatches;
            QVERIFY2(mismatches.isEmpty(),"At least one source field differs after import");
        }
        QString error; const QByteArray exported=db.exportAdifChecked({},true,"fixture",&error); QVERIFY2(error.isEmpty(),qPrintable(error));
        const auto records=adif::parse(exported).records; QCOMPARE(records.size(),qsizetype(imported.inserted));
        QSqlQuery q(db.connection()); QVERIFY(q.exec("SELECT id FROM qso WHERE deleted=0 ORDER BY qso_datetime_on,id"));
        for (qsizetype i=0;i<records.size();++i) {
            QVERIFY(q.next()); if (!qEnvironmentVariableIsSet("DECODXLOG_MIGRATION_AUDIT_SOURCE") && i%1000!=0 && i+1!=records.size()) continue;
            const auto original=db.recordChecked(q.value(0).toLongLong(),&error); QVERIFY2(original,qPrintable(error));
            for (const auto& field : original->fields()) QCOMPARE(records.at(i).value(field.name),field.value);
        }
        qInfo() << "Real ADIF isolated round trip: keep duplicates" << keep << "read" << imported.read << "inserted" << imported.inserted
                << "duplicates" << imported.duplicates << "invalid" << imported.invalid << "exported" << records.size();
        QFile unchanged(source); QVERIFY(unchanged.open(QIODevice::ReadOnly)); QCOMPARE(unchanged.readAll(),bytes);
    }

    void bulkPaperConfirmationPreservesOtherQsos()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto first=db.insertQso({{"CALL","J51A"},{"QSO_DATE","20260228"},{"TIME_ON","1100"},{"BAND","20m"},{"MODE","CW"}},"fixture");
        const auto second=db.insertQso({{"CALL","J51A"},{"QSO_DATE","20260228"},{"TIME_ON","1101"},{"BAND","40m"},{"MODE","CW"}},"fixture");
        const auto other=db.insertQso({{"CALL","ZY0SAT"},{"QSO_DATE","20260301"},{"TIME_ON","2035"},{"BAND","20m"},{"MODE","SSB"},{"GRIDSQUARE","HJ51AM"}},"fixture"); QVERIFY(first.id>0 && second.id>0 && other.id>0);
        QslState state; state.service="card"; state.rcvd="N"; state.sent="Y"; state.via="D"; QVERIFY(db.setCardState(first.id,state));
        const auto result=db.bulkEdit({first.id,second.id},"QSL_RCVD","Y",true); QCOMPARE(result.changed,2); QCOMPARE(result.failed,0);
        QCOMPARE(db.record(first.id)->value("QSL_RCVD"),QString("Y")); QCOMPARE(db.record(second.id)->value("QSL_RCVD"),QString("Y"));
        QCOMPARE(db.record(first.id)->value("QSLRDATE"),QDateTime::currentDateTimeUtc().date().toString("yyyyMMdd"));
        QCOMPARE(db.qslStatus(first.id).first().sent,QString("Y")); QCOMPARE(db.qslStatus(first.id).first().via,QString("D")); QVERIFY(db.record(other.id)->value("QSL_RCVD").isEmpty());
        for (const QString& field : {QStringLiteral("LOTW_QSL_RCVD"),QStringLiteral("EQSL_QSL_RCVD")}) {
            const auto similar=db.bulkEdit({first.id,second.id},field,"Y",true); QCOMPARE(similar.changed,2); QCOMPARE(similar.failed,0);
            QCOMPARE(db.record(first.id)->value(field),QString("Y")); QCOMPARE(db.record(second.id)->value(field),QString("Y"));
            const auto repeated=db.bulkEdit({first.id,second.id},field,"Y",true); QCOMPARE(repeated.changed,0); QCOMPARE(repeated.unchanged,2);
        }
    }
    void cancellingPreviewLeavesSourceUntouched()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        for (int i=0;i<300;++i) QVERIFY(db.insertQso(AdifRecord{{"CALL",QString("K%1AAA").arg(i)},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}},"fixture",{},true,0,false).id>0);
        const QByteArray incoming="<CALL:5>K1NEW<QSO_DATE:8>20261101<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW<EOR>";
        ImportResult result; QString error; int checks=0;
        QVERIFY(!migration::estimateImport(db,incoming,&result,&error,[&] { return ++checks>130; }));
        QVERIFY(error.contains("cancel",Qt::CaseInsensitive)); QVERIFY(checks>130); QCOMPARE(db.qsoCount(),qint64(300));
        QVERIFY2(migration::estimateImport(db,incoming,&result,&error),qPrintable(error)); QCOMPARE(result.inserted,1); QCOMPARE(db.qsoCount(),qint64(300));
        LogDatabase empty; QVERIFY(empty.open(":memory:")); AdifDocument document;
        for (int i=0;i<300;++i) document.records.append(AdifRecord{{"CALL",QString("W%1XYZ").arg(i)},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}});
        checks=0; const QByteArray large=adif::writeDocument(document);
        QVERIFY(!migration::estimateImport(empty,large,&result,&error,[&] { return ++checks>40; }));
        QVERIFY(result.cancelled); QCOMPARE(empty.qsoCount(),qint64(0));
        QVERIFY2(migration::estimateImport(empty,large,&result,&error),qPrintable(error)); QCOMPARE(result.inserted,300); QCOMPARE(empty.qsoCount(),qint64(0));
        checks=0; const auto interrupted=empty.importAdif(large,"fixture",0,{},50,[&] { return ++checks>80; });
        QVERIFY(interrupted.cancelled); QCOMPARE(interrupted.inserted,50); QCOMPARE(empty.qsoCount(),qint64(50));
    }
    void estimatePreservesExistingDuplicatesForTimeWindow()
    {
        LogDatabase db; QVERIFY(db.open(":memory:")); db.setDedupWindows(60,60);
        auto add=[&](const char* time) { return db.insertQso(AdifRecord{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON",time},{"BAND","20m"},{"MODE","CW"}},"fixture",{},true,0,false).id; };
        QVERIFY(add("120000")>0); QVERIFY(add("120100")>0);
        const QByteArray incoming="<CALL:5>K1ABC<QSO_DATE:8>20261101<TIME_ON:6>120200<BAND:3>20m<MODE:2>CW<EOR>";
        LogDatabase oldProbe; QVERIFY(oldProbe.open(":memory:")); oldProbe.setDedupWindows(60,60);
        QCOMPARE(oldProbe.importAdif(db.exportAdif(),"preview").inserted,1);
        QCOMPARE(oldProbe.importAdif(incoming,"preview").inserted,1); // old preview gave the wrong answer
        QString error; ImportResult estimate; QVERIFY2(migration::estimateImport(db,incoming,&estimate,&error),qPrintable(error));
        QCOMPARE(estimate.inserted,0); QCOMPARE(estimate.duplicates,1); QCOMPARE(db.qsoCount(),qint64(2));
        const auto actual=db.importAdif(incoming,"fixture"); QCOMPARE(actual.inserted,estimate.inserted); QCOMPARE(actual.duplicates,estimate.duplicates);
        const QByteArray batch="<CALL:5>K2ABC<QSO_DATE:8>20261102<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW<EOR>"
            "<CALL:5>K2ABC<QSO_DATE:8>20261102<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW<EOR>"
            "<CALL:5>K3ABC<QSO_DATE:8>20261302<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW<EOR>";
        QVERIFY2(migration::estimateImport(db,batch,&estimate,&error),qPrintable(error)); QCOMPARE(db.qsoCount(),qint64(2));
        const auto batchActual=db.importAdif(batch,"fixture"); QCOMPARE(estimate.inserted,batchActual.inserted); QCOMPARE(estimate.duplicates,batchActual.duplicates); QCOMPARE(estimate.invalid,batchActual.invalid);
        QCOMPARE(estimate.inserted,1); QCOMPARE(estimate.duplicates,1); QCOMPARE(estimate.invalid,1);
    }
    void anonymizedVendorMatrixPreservesSemanticAndExtraFields()
    {
        const QString path = QFINDTESTDATA("fixtures/migration_matrix.json");
        QVERIFY2(!path.isEmpty(), "migration fixture matrix is missing");
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject matrix = QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(matrix.value(QStringLiteral("format")).toString(), QStringLiteral("decodxlog-migration-matrix-1"));
        QVERIFY(!matrix.value(QStringLiteral("realVendorExportsVerified")).toBool());
        QCOMPARE(matrix.value(QStringLiteral("sourceEvidence")).toString(), QStringLiteral("synthetic-anonymized-fixture"));
        QCOMPARE(matrix.value(QStringLiteral("verificationScope")).toString(), QStringLiteral("parser-preservation-only"));
        const QJsonArray cases = matrix.value(QStringLiteral("cases")).toArray();
        QCOMPARE(cases.size(), 3);
        for (const QJsonValue& value : cases) {
            const QJsonObject item = value.toObject();
            QVERIFY(!item.value(QStringLiteral("source")).toString().isEmpty());
            QCOMPARE(item.value(QStringLiteral("evidence")).toString(), QStringLiteral("synthetic-anonymized-fixture"));
            QVERIFY(!item.value(QStringLiteral("version")).toString().isEmpty());
            QVERIFY(item.value(QStringLiteral("mustPreserve")).isArray());
            const QString format = item.value(QStringLiteral("format")).toString();
            QList<AdifRecord> records;
            if (format == QLatin1String("ADIF"))
                records = adif::parse(item.value(QStringLiteral("input")).toString().toUtf8()).records;
            else if (format == QLatin1String("CSV")) {
                QString error;
                records = migration::readCsv(item.value(QStringLiteral("input")).toString().toUtf8(), &error);
                QVERIFY2(error.isEmpty(), qPrintable(error));
            } else {
                QFAIL("unsupported matrix parser format");
            }
            QCOMPARE(records.size(), 1);
            const AdifRecord& record = records.first();
            for (const QJsonValue& field : item.value(QStringLiteral("mustPreserve")).toArray())
                QVERIFY2(record.contains(field.toString()), qPrintable(field.toString()));
            QVERIFY(!record.value(QStringLiteral("CALL")).isEmpty());
            QVERIFY(!record.value(QStringLiteral("QSO_DATE")).isEmpty());
            QVERIFY(!record.value(QStringLiteral("TIME_ON")).isEmpty());
        }
    }

    void importRejectsTruncatedAdifWithoutPartialWrites()
    {
        const QByteArray prefix="<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW";
        LogDatabase db; QVERIFY(db.open(":memory:"));
        for (const QByteArray& bad : {prefix+"<EOR><COMMENT:999>short",prefix+"<EOR><COMMENT:x>text<EOR>",prefix+"<EOR><COMMENT:3"}) {
            const auto result=db.importAdif(bad,"import",0,{},100,{},true);
            QCOMPARE(result.inserted,0); QVERIFY(!result.errors.isEmpty()); QCOMPARE(db.qsoCount(),qint64(0));
        }
        const auto valid=db.importAdif(prefix,"import"); QCOMPARE(valid.inserted,1); // No final EOR remains supported.
        const QByteArray utf8=prefix+QStringLiteral("<NAME:4>éé").toUtf8();
        QVERIFY(!adif::parse(utf8).invalidFieldLength);
    }

    void importRejectsConflictingRepeatedAdifFields()
    {
        const QByteArray prefix="<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:4>1200<BAND:3>20m<MODE:2>CW";
        const QByteArray good=prefix+"<COMMENT:3>abc<comment:3>abc<EOR>";
        const QByteArray bad=prefix+"<COMMENT:3>abc<comment:3>xyz<EOR>";
        const QByteArray emptyAfter=prefix+"<COMMENT:3>abc<comment:0><EOR>";
        const QByteArray emptyBefore=prefix+"<COMMENT:0><comment:3>abc<EOR>";
        QVERIFY(adif::parse(emptyAfter).conflictingRecordFields); QVERIFY(adif::parse(emptyBefore).conflictingRecordFields);
        QVERIFY(!adif::parse(prefix+"<COMMENT:0><comment:0><EOR>").conflictingRecordFields);
        QVERIFY(!adif::parse(good).conflictingRecordFields); QVERIFY(adif::parse(bad).conflictingRecordFields);
        const auto location=adif::parse(good+bad); QCOMPARE(location.firstConflictingRecord,2); QCOMPARE(location.firstConflictingField,QString("COMMENT"));
        QVERIFY(!adif::parse(prefix+"<COMMENT:3>abc<EOR>"+prefix+"<COMMENT:3>xyz<EOR>").conflictingRecordFields);
        LogDatabase db; QVERIFY(db.open(":memory:")); const auto denied=db.importAdif(bad,"import",0,{},100,{},true);
        QCOMPARE(denied.inserted,0); QCOMPARE(denied.invalid,1); QVERIFY(!denied.errors.isEmpty()); QCOMPARE(db.qsoCount(),qint64(0));
        for (const auto& ambiguous : {emptyAfter,emptyBefore}) { const auto result=db.importAdif(ambiguous,"import"); QCOMPARE(result.inserted,0); QVERIFY(!result.errors.isEmpty()); QCOMPARE(db.qsoCount(),qint64(0)); }
        const auto accepted=db.importAdif(good,"import"); QCOMPARE(accepted.inserted,1); QCOMPARE(db.record(accepted.insertedIds.first())->value("COMMENT"),QString("abc"));
    }

    void importCanExplicitlyKeepPossibleDuplicates()
    {
        const QByteArray adif="<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:6>120000<BAND:3>20m<MODE:2>CW<EOR>"
                              "<CALL:5>K1AAA<QSO_DATE:8>20260101<TIME_ON:6>120100<BAND:3>20m<MODE:2>CW<EQSL_QSL_RCVD:1>Y<EOR>";
        LogDatabase skip; QVERIFY(skip.open(":memory:")); const auto usual=skip.importAdif(adif,"import",0,{},100);
        QCOMPARE(usual.inserted,1); QCOMPARE(usual.duplicates,1); QCOMPARE(skip.qsoCount(),qint64(1));
        LogDatabase keep; QVERIFY(keep.open(":memory:")); const auto chosen=keep.importAdif(adif,"import",0,{},100,{},true);
        QCOMPARE(chosen.inserted,2); QCOMPARE(chosen.duplicates,0); QCOMPARE(keep.qsoCount(),qint64(2));
        const auto out=adif::parse(keep.exportAdif()).records; QCOMPARE(out.size(),2); QCOMPARE(out.last().value("EQSL_QSL_RCVD"),QString("Y"));
        const auto undone=keep.undoLatestImport(); QCOMPARE(undone.deleted,2); QCOMPARE(keep.qsoCount(),qint64(0));
    }

    void csvMultilineQuotedValuesAndMalformedRecords()
    {
        QString error;
        const QByteArray csv="Call,Date,Time,Band,Mode,Notes,\"unused; header\"\n"
                             "K1AAA,2026-01-01,12:00,20m,CW,\"first line\nsecond \"\"quoted\"\" line\",x\n"
                             "K1BBB,2026-01-02,12:00,20m,CW,plain,x\n";
        const auto records=migration::readCsv(csv,&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(records.size(),2);
        QCOMPARE(records[0].value("NOTES"),QString("first line\nsecond \"quoted\" line"));
        QCOMPARE(records[1].value("CALL"),QString("K1BBB"));
        AdifDocument converted; converted.records=records; LogDatabase db; QVERIFY(db.open(":memory:"));
        QCOMPARE(db.importAdif(adif::writeDocument(converted),"fixture").inserted,2);
        QCOMPARE(db.record(db.latestIds("K1AAA",1).first())->value("NOTES"),QString("first line\nsecond \"quoted\" line"));
        const QByteArray unfinished="Call,Date,Band,Mode,Notes\nK1AAA,2026-01-01,20m,CW,\"unfinished\ntext";
        QVERIFY(migration::readCsv(unfinished,&error).isEmpty()); QVERIFY(error.contains("row 2")); QVERIFY(error.contains("unclosed"));
        const QByteArray extra="Call,Date,Band,Mode,Notes\nK1AAA,2026-01-01,20m,CW,\"first\nline\",unexpected\n";
        QVERIFY(migration::readCsv(extra,&error).isEmpty()); QVERIFY(error.contains("row 2")); QVERIFY(error.contains("extra CSV"));
        const QByteArray badQuotes="Call,Date,Band,Mode,Notes\nK1AAA,2026-01-01,20m,CW,\"good\"bad\n";
        QVERIFY(migration::readCsv(badQuotes,&error).isEmpty()); QVERIFY(error.contains("row 2")); QVERIFY(error.contains("quoting"));
    }
    void csvExplicitFrequencyUnitsAreHonoured()
    {
        QString error; const QByteArray csv="Call,Date,Time,Band,Frequency (kHz),RX Band,RX Frequency (Hz),Mode\n"
            "K1AAA,2026-01-01,12:00,2m,144000,70cm,435000000,CW\n"
            "K1BBB,2026-01-01,12:01,630m,472.5,2m,145500000,CW\n";
        const auto rows=migration::readCsv(csv,&error); QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(rows.size(),2);
        QCOMPARE(rows[0].value("FREQ"),QString("144.000000")); QCOMPARE(rows[0].value("FREQ_RX"),QString("435.000000"));
        QCOMPARE(rows[1].value("FREQ"),QString("0.472500")); QCOMPARE(rows[1].value("FREQ_RX"),QString("145.500000"));
        const auto mhz=migration::readCsv("Call,Date,Band,Frequency (MHz),Mode\nK1AAA,2026-01-01,2mm,144000,CW\n",&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(mhz.first().value("FREQ"),QString("144000.000000"));
        QVERIFY(migration::readCsv("Call,Date,Band,Frequency (MHz),Mode\nK1AAA,2026-01-01,2m,144000,CW\n",&error).isEmpty());
        QVERIFY(error.contains("stated band"));
    }
    void csvSatelliteTxRxFrequenciesRemainSeparate()
    {
        QString error; const QByteArray csv="Call,Date,Time,Band,Frequency,RX Band,RX Frequency,Mode,PROP_MODE,SAT_NAME\n"
            "K1AAA,2026-01-01,12:00,13cm,2400,3cm,10489500,SSB,SAT,QO-100\n"
            "K1BBB,2026-01-01,12:01,2m,144000,70cm,435000,CW,SAT,FO-29\n";
        const auto rows=migration::readCsv(csv,&error); QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(rows.size(),2);
        QCOMPARE(rows[0].value("FREQ"),QString("2400.000000")); QCOMPARE(rows[0].value("FREQ_RX"),QString("10489.500000"));
        QCOMPARE(rows[0].value("BAND_RX"),QString("3cm")); QCOMPARE(rows[0].value("SAT_NAME"),QString("QO-100"));
        QCOMPARE(rows[1].value("FREQ"),QString("144.000000")); QCOMPARE(rows[1].value("FREQ_RX"),QString("435.000000"));
        AdifDocument converted; converted.records=rows; LogDatabase db; QVERIFY(db.open(":memory:"));
        QCOMPARE(db.importAdif(adif::writeDocument(converted),"fixture").inserted,2);
        const auto stored=db.record(db.latestIds("K1AAA",1).first()); QVERIFY(stored);
        QCOMPARE(stored->value("FREQ").toDouble(),2400.0); QCOMPARE(stored->value("FREQ_RX").toDouble(),10489.5);
        QCOMPARE(stored->value("PROP_MODE"),QString("SAT"));
        const QByteArray mismatch="Call,Date,Time,Band,Frequency,RX Band,RX Frequency,Mode\nK1AAA,2026-01-01,12:00,13cm,2400,2m,10489500,CW\n";
        QVERIFY(migration::readCsv(mismatch,&error).isEmpty()); QVERIFY(error.contains("stated band"));
    }
    void csvFrequencyUnitsRespectSatelliteAndMicrowaveBands()
    {
        QString error;
        const auto rows=migration::readCsv("Call,Date,Time,Frequency,Band,Mode\nK1AAA,2026-01-01,12:00,2400,13cm,CW\nK1BBB,2026-01-01,12:00,14074,20m,CW\nK1CCC,2026-01-01,12:00,144000,2m,CW\nK1DDD,2026-01-01,12:00,144000,2mm,CW\n",&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(rows.size(),4);
        QCOMPARE(rows[0].value("FREQ"),QString("2400.000000")); QCOMPARE(rows[1].value("FREQ"),QString("14.074000"));
        QCOMPARE(rows[2].value("FREQ"),QString("144.000000")); QCOMPARE(rows[3].value("FREQ"),QString("144000.000000"));
        QVERIFY(migration::readCsv("Call,Date,Frequency,Mode\nK1AAA,2026-01-01,144000,CW\n",&error).isEmpty()); QVERIFY(error.contains("ambiguous"));
        QVERIFY(migration::readCsv("Call,Date,Frequency,Band,Mode\nK1AAA,2026-01-01,2400,20m,CW\n",&error).isEmpty()); QVERIFY(error.contains("stated band"));
        for (const QByteArray& row : {QByteArray("K1AAA,bad,12:00,14.074,20m,CW"),QByteArray("K1AAA,2026-01-01,bad,14.074,20m,CW"),QByteArray("K1AAA,2026-01-01,12:00,bad,20m,CW")}) {
            QVERIFY(migration::readCsv(QByteArray("Call,Date,Time,Frequency,Band,Mode\n")+row+"\n",&error).isEmpty()); QVERIFY(error.contains("row 2"));
        }
        QVERIFY(migration::readCsv("Call,Date,Band,Mode\nK1AAA,2026-01-01 99:00,20m,CW\n",&error).isEmpty()); QVERIFY(error.contains("invalid start time"));
        for (const QByteArray& header : {QByteArray("Call,Date,Time,Band,Mode\nK1AAA,2026-01-01 12:00,13:00,20m,CW\n"),
                                         QByteArray("Call,Time,Date,Band,Mode\nK1AAA,13:00,2026-01-01 12:00,20m,CW\n")}) {
            QVERIFY(migration::readCsv(header,&error).isEmpty()); QVERIFY(error.contains("TIME_ON"));
        }
    }
    void csvUnspecifiedUnitChecksLowFrequencyAgainstBand()
    {
        const QByteArray header="Call,Date,Band,Frequency,RX Band,RX Frequency,Mode\n";
        QString error;
        const auto valid=migration::readCsv(header+"K1AAA,2026-01-01,20m,14.074,70cm,435,CW\n",&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(valid.size(),1);
        for (const QByteArray& row : {QByteArray("K1AAA,2026-01-01,20m,7.074,70cm,435,CW\n"),QByteArray("K1AAA,2026-01-01,20m,14.074,70cm,145.5,CW\n")}) {
            QVERIFY(migration::readCsv(header+row,&error).isEmpty()); QVERIFY(error.contains("stated band"));
        }
    }
    void csvUnspecifiedLowFrequencyCanUseStatedBandToInferKilohertz()
    {
        QString error;
        const auto rows=migration::readCsv("Call,Date,Band,Frequency,RX Band,RX Frequency,Mode\nK1AAA,2026-01-01,630m,472.5,160m,1900,CW\n",&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(rows.size(),1);
        QCOMPARE(rows.first().value("FREQ"),QString("0.472500"));
        QCOMPARE(rows.first().value("FREQ_RX"),QString("1.900000"));
    }
    void csvSatelliteMigrationSupportsConfirmationMatching()
    {
        QString error;
        const auto rows=migration::readCsv("Call,Date,Time,Band,Frequency,RX Band,RX Frequency,Mode,PROP_MODE,SAT_NAME\nK1AAA,2026-01-01,12:00,13cm,2400,3cm,10489500,SSB,SAT,QO-100\n",&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(rows.size(),1);
        AdifDocument document; document.records=rows;
        LogDatabase db; QVERIFY(db.open(":memory:")); QCOMPARE(db.importAdif(adif::writeDocument(document),"fixture").inserted,1);
        const auto ids=db.latestIds("K1AAA",1); QCOMPARE(ids.size(),1);
        auto confirmation=rows.first(); confirmation.set("FREQ_RX","2400.2");
        QCOMPARE(db.applyConfirmation("lotw",confirmation).status,ConfirmationResult::Status::Invalid);
        QVERIFY(db.qslStatus(ids.first()).isEmpty());
        confirmation.set("FREQ_RX","10489.5");
        QCOMPARE(db.applyConfirmation("lotw",confirmation).status,ConfirmationResult::Status::Confirmed);
    }
    void csvDuplicateMappedFieldsDoNotOverwriteConflicts()
    {
        QString error;
        const auto accepted=migration::readCsv("Call,Call,Date,Time,Band,Mode\nK1AAA,k1aaa,2026-01-01,12:00,20m,CW\n",&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(accepted.size(),1); QCOMPARE(accepted.first().value("CALL"),QString("K1AAA"));
        const auto rejected=migration::readCsv("Call,Call,Date,Time,Band,Mode\nK1AAA,K1BBB,2026-01-01,12:00,20m,CW\n",&error);
        QVERIFY(rejected.isEmpty()); QVERIFY2(error.contains("CALL") && error.contains("row 2"),qPrintable(error));
        const auto fallback=migration::readCsv("Call,Call,Date,Time,Band,Mode\n,K1AAA,2026-01-01,12:00,20m,CW\n",&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(fallback.size(),1); QCOMPARE(fallback.first().value("CALL"),QString("K1AAA"));
    }

    void aSpreadsheetInItalian()
    {
        // Punto e virgola, virgola decimale, kHz, la data all'italiana.
        const QByteArray csv = "\xEF\xBB\xBFNominativo;Data;Ora;Frequenza;Modo;RST inviato;RST ricevuto;Nome;Locatore\n"
                               "iu8lmc;28/09/2026;12:03;14074,5;ft8;-10;-05;Marco;jn70\n"
                               "\n"
                               "K1ABC;29/09/2026;0915;7,074;FT8;;;\"Rossi, Mario\";\n";
        QString error;
        const QList<AdifRecord> r = migration::readCsv(csv, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(r.size(), 2);
        QCOMPARE(r.at(0).value("CALL"), QString("IU8LMC"));
        QCOMPARE(r.at(0).value("QSO_DATE"), QString("20260928"));
        QCOMPARE(r.at(0).value("TIME_ON"), QString("120300"));
        QCOMPARE(r.at(0).value("FREQ").toDouble(), 14.0745);
        QCOMPARE(r.at(0).value("BAND"), QString("20m"));
        QCOMPARE(r.at(0).value("MODE"), QString("FT8"));
        QCOMPARE(r.at(0).value("RST_SENT"), QString("-10"));
        QCOMPARE(r.at(0).value("RST_RCVD"), QString("-05"));
        QCOMPARE(r.at(0).value("GRIDSQUARE"), QString("JN70"));
        // I MHz restano MHz, e le virgolette tengono insieme nome e cognome.
        QCOMPARE(r.at(1).value("FREQ").toDouble(), 7.074);
        QCOMPARE(r.at(1).value("BAND"), QString("40m"));
        QCOMPARE(r.at(1).value("TIME_ON"), QString("091500"));
        QCOMPARE(r.at(1).value("NAME"), QString("Rossi, Mario"));
        QVERIFY(r.at(1).value("RST_SENT").isEmpty());
    }

    void csvStartTimeDoesNotIgnoreTrailingCharacters()
    {
        QString error;
        const auto valid=migration::readCsv("Call,Date,Time\nK1AAA,2026-01-01,12:34:56\n",&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(valid.size(),1); QCOMPARE(valid.first().value("TIME_ON"),QString("123456"));
        error.clear(); const auto millis=migration::readCsv("Call,Date,Time\nK1AAA,2026-01-01,12:34:56.123\n",&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(millis.size(),1); QCOMPARE(millis.first().value("TIME_ON"),QString("123456"));
        error.clear(); QVERIFY(migration::readCsv("Call,Date,Time\nK1AAA,2026-01-01,12:34:56junk\n",&error).isEmpty());
        QVERIFY(!error.isEmpty());
        error.clear(); const auto combined=migration::readCsv("Call,Date\nK1AAA,2026-01-01T12:34:56\n",&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(combined.size(),1);
        error.clear(); QVERIFY(migration::readCsv("Call,Date\nK1AAA,2026-01-01garbageT12:34:56\n",&error).isEmpty());
        QVERIFY(!error.isEmpty());
        error.clear(); QVERIFY(migration::readCsv("Call,Date\nK1AAA,2026-01-01 garbageT12:34:56\n",&error).isEmpty());
        QVERIFY(!error.isEmpty());
        error.clear(); QVERIFY(migration::readCsv("Call,Date,Time\nK1AAA,2026-01-01,garbageT12:34:56\n",&error).isEmpty());
        QVERIFY(!error.isEmpty());
        error.clear(); const auto fullTime=migration::readCsv("Call,Date,Time\nK1AAA,2026-01-01,2026-01-01T12:34:56\n",&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(fullTime.size(),1);
        error.clear(); const auto onlyTime=migration::readCsv("Call,Time,Band,Mode\nK1AAA,2026-01-01T12:34:56,20m,CW\n",&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(onlyTime.size(),1);
        QCOMPARE(onlyTime.first().value("QSO_DATE"),QString("20260101")); QCOMPARE(onlyTime.first().value("TIME_ON"),QString("123456"));
        AdifDocument doc; doc.records=onlyTime; LogDatabase isolated; QVERIFY(isolated.open(":memory:"));
        QCOMPARE(isolated.importAdif(adif::writeDocument(doc)).inserted,1);
        error.clear(); QVERIFY(migration::readCsv("Call,Date,Time\nK1AAA,2026-01-01,2026-01-02T12:34:56\n",&error).isEmpty());
        QVERIFY(!error.isEmpty());
    }
    void csvExplicitOffsetsConvertToUtcAndAmbiguityFailsClosed()
    {
        const QByteArray csv="Call,Date,Band,Mode\n"
            "K1AAA,2026-01-01T00:30:00+02:00,20m,CW\n"
            "K1BBB,2026-01-01T23:30:00-05:00,20m,CW\n"
            "K1CCC,2026-01-01T12:34:56Z,20m,CW\n"
            "K1DDD,2026-01-01 12:34:56,20m,CW\n";
        QString error; const auto records=migration::readCsv(csv,&error); QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(records.size(),4);
        QCOMPARE(records[0].value("QSO_DATE"),QString("20251231")); QCOMPARE(records[0].value("TIME_ON"),QString("223000"));
        QCOMPARE(records[1].value("QSO_DATE"),QString("20260102")); QCOMPARE(records[1].value("TIME_ON"),QString("043000"));
        QCOMPARE(records[2].value("TIME_ON"),QString("123456")); QCOMPARE(records[3].value("TIME_ON"),QString("123456"));
        for (const QByteArray& input : {
             QByteArray("Call,Date,Time\nK1AAA,2026-01-01T00:30:00+02:00,12:00\n"),
             QByteArray("Call,Time,Date\nK1AAA,12:00,2026-01-01T00:30:00+02:00\n"),
             QByteArray("Call,Date\nK1AAA,2026-01-01T00:30:00+02:xx\n"),
             QByteArray("Call,Date\nK1AAA,2026-01-01T00:30:00+xx\n"),
             QByteArray("Call,Date,Time\nK1AAA,2026-01-01,00:30:00+xx\n"),
             QByteArray("Call,Date,Time\nK1AAA,2026-01-01,00:30:00+02:xx\n"),
             QByteArray("Call,QSO_DATE,TIME_OFF\nK1AAA,20260101,00:30:00-05:00\n"),
             QByteArray("Call,Date,TIME_OFF\nK1AAA,2026-01-01T00:30:00+02:00,01:00:00\n"),
             QByteArray("Call,Date,QSO_DATE_OFF\nK1AAA,2026-01-01T00:30:00+02:00,20260101\n"),
             QByteArray("Call,Date,APP_DECOLOG_CSV_ORIGINAL_DATETIME\nK1AAA,2026-01-01T00:30:00+02:00,other\n")}) {
            error.clear(); QVERIFY(migration::readCsv(input,&error).isEmpty()); QVERIFY2(!error.isEmpty(),input.constData());
        }
        LogDatabase db; QVERIFY(db.open(":memory:"));
        AdifDocument document; document.records=records; const auto imported=db.importAdif(adif::writeDocument(document));
        QCOMPARE(imported.inserted,4); const auto roundtrip=adif::parse(db.exportAdif()); QCOMPARE(roundtrip.records.size(),4);
        bool found=false; for (const auto& row : roundtrip.records) if (row.value("CALL")=="K1AAA") {
            found=true; QCOMPARE(row.value("APP_DECOLOG_CSV_ORIGINAL_DATETIME"),QString("2026-01-01T00:30:00+02:00")); QCOMPARE(row.value("QSO_DATE"),QString("20251231")); QCOMPARE(row.value("TIME_ON"),QString("223000"));
        } QVERIFY(found);
    }

    void csvCombinedTimeColumnWithOffset()
    {
        QString error; const auto rows=migration::readCsv("Call,Time,Band,Mode\nK1AAA,2026-01-01T00:30:00+02:00,20m,CW\nK1BBB,2026-01-01T23:30:00-05:00,20m,CW\nK1CCC,2026-01-01T12:34:56Z,20m,CW\n",&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(rows.size(),3);
        QCOMPARE(rows[0].value("QSO_DATE"),QString("20251231")); QCOMPARE(rows[0].value("TIME_ON"),QString("223000"));
        QCOMPARE(rows[0].value("APP_DECOLOG_CSV_ORIGINAL_DATETIME"),QString("2026-01-01T00:30:00+02:00"));
        QCOMPARE(rows[1].value("QSO_DATE"),QString("20260102")); QCOMPARE(rows[1].value("TIME_ON"),QString("043000"));
        QCOMPARE(rows[2].value("QSO_DATE"),QString("20260101")); QCOMPARE(rows[2].value("TIME_ON"),QString("123456"));
        error.clear(); const auto matching=migration::readCsv("Call,Date,Time\nK1AAA,2026-01-01,2026-01-01T00:30:00+02:00\n",&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(matching.size(),1); QCOMPARE(matching[0].value("QSO_DATE"),QString("20251231"));
        error.clear(); QVERIFY(migration::readCsv("Call,Date,Time\nK1AAA,2026-01-02,2026-01-01T00:30:00+02:00\n",&error).isEmpty()); QVERIFY(!error.isEmpty());
        error.clear(); QVERIFY(migration::readCsv("Call,Time\nK1AAA,2026-01-01T00:30:00+02:xx\n",&error).isEmpty()); QVERIFY(!error.isEmpty());
    }
    void csvSeparateDateAndOffsetTime()
    {
        QString error;
        const auto rows = migration::readCsv("Call,Date,Time,Band,Mode\nK1AAA,01/01/2026,00:30:00+02:00,20m,CW\nK1BBB,2026-01-01,23:30:00-05:00,20m,CW\n", &error);
        QVERIFY2(error.isEmpty(), qPrintable(error)); QCOMPARE(rows.size(), 2);
        QCOMPARE(rows[0].value("QSO_DATE"), QString("20251231")); QCOMPARE(rows[0].value("TIME_ON"), QString("223000"));
        QCOMPARE(rows[0].value("APP_DECOLOG_CSV_ORIGINAL_DATETIME"), QString("01/01/2026 00:30:00+02:00"));
        QCOMPARE(rows[1].value("QSO_DATE"), QString("20260102")); QCOMPARE(rows[1].value("TIME_ON"), QString("043000"));
        QVERIFY(migration::readCsv("Call,Date,Time,TIME_OFF\nK1AAA,2026-01-01,00:30:00+02:00,01:00\n", &error).isEmpty());
        QVERIFY(!error.isEmpty());
    }

    void csvExplicitOffsetStartAndEnd()
    {
        QString error;
        const auto rows = migration::readCsv("Call,Date,QSO_DATE_OFF,TIME_OFF,Band,Mode\nK1AAA,2026-01-01T00:30:00+02:00,2026-01-01,01:15:00+02:00,20m,CW\n", &error);
        QVERIFY2(error.isEmpty(), qPrintable(error)); QCOMPARE(rows.size(), 1);
        QCOMPARE(rows[0].value("QSO_DATE"), QString("20251231")); QCOMPARE(rows[0].value("TIME_ON"), QString("223000"));
        QCOMPARE(rows[0].value("QSO_DATE_OFF"), QString("20251231")); QCOMPARE(rows[0].value("TIME_OFF"), QString("231500"));
        LogDatabase db; QVERIFY(db.open(":memory:")); AdifDocument doc; doc.records=rows;
        QCOMPARE(db.importAdif(adif::writeDocument(doc)).inserted, 1);
        const auto exported=adif::parse(db.exportAdif()); QCOMPARE(exported.records.size(),1);
        QCOMPARE(exported.records[0].value("QSO_DATE_OFF"), QString("20251231"));
        QCOMPARE(exported.records[0].value("TIME_OFF"), QString("231500"));
        QCOMPARE(exported.records[0].value("APP_DECOLOG_CSV_ORIGINAL_DATETIME_OFF"), QString("2026-01-01 01:15:00+02:00"));
        QVERIFY(migration::readCsv("Call,Date,QSO_DATE_OFF,TIME_OFF\nK1AAA,2026-01-01T00:30:00+02:00,2026-01-01,00:15:00+02:00\n", &error).isEmpty());
        QVERIFY(!error.isEmpty());
    }

    void csvExplicitUtcStartAndEnd()
    {
        QString error;
        const auto rows = migration::readCsv("Call,Date,Time,QSO_DATE_OFF,TIME_OFF,Band,Mode\nK1AAA,2026-01-01,22:30:00z,2026-01-02,00:15:00Z,20m,CW\n", &error);
        QVERIFY2(error.isEmpty(), qPrintable(error)); QCOMPARE(rows.size(), 1);
        QCOMPARE(rows[0].value("QSO_DATE"), QString("20260101")); QCOMPARE(rows[0].value("TIME_ON"), QString("223000"));
        QCOMPARE(rows[0].value("QSO_DATE_OFF"), QString("20260102")); QCOMPARE(rows[0].value("TIME_OFF"), QString("001500"));
        QCOMPARE(rows[0].value("APP_DECOLOG_CSV_ORIGINAL_DATETIME"), QString("2026-01-01 22:30:00z"));
        LogDatabase db; QVERIFY(db.open(":memory:")); AdifDocument doc; doc.records=rows;
        QCOMPARE(db.importAdif(adif::writeDocument(doc)).inserted, 1);
        const auto exported=adif::parse(db.exportAdif()); QCOMPARE(exported.records.size(), 1);
        QCOMPARE(exported.records[0].value("QSO_DATE_OFF"), QString("20260102"));
        QCOMPARE(exported.records[0].value("TIME_OFF"), QString("001500"));
    }

    void csvUnzonedEndDateUsesAdifFormat()
    {
        QString error;
        const auto rows = migration::readCsv("Call,Date,Time,QSO_DATE_OFF,TIME_OFF,Band,Mode\nK1AAA,2026-01-01,23:55,02/01/2026,00:05,20m,CW\n", &error);
        QVERIFY2(error.isEmpty(), qPrintable(error)); QCOMPARE(rows.size(), 1);
        QCOMPARE(rows[0].value("QSO_DATE_OFF"), QString("20260102"));
        QCOMPARE(rows[0].value("TIME_OFF"), QString("000500"));
        LogDatabase db; QVERIFY(db.open(":memory:")); AdifDocument doc; doc.records=rows;
        QCOMPARE(db.importAdif(adif::writeDocument(doc)).inserted, 1);
        const auto exported=adif::parse(db.exportAdif()); QCOMPARE(exported.records.size(), 1);
        QCOMPARE(exported.records[0].value("QSO_DATE_OFF"), QString("20260102"));
        QCOMPARE(exported.records[0].value("TIME_OFF"), QString("000500"));
    }

    void csvInvalidUnzonedEndDateFailsWithoutPartialResults()
    {
        for (const QByteArray& endDate : {QByteArray("31/02/2026"), QByteArray("2026-01-02garbage")}) {
            QString error;
            const QByteArray csv="Call,Date,Time,QSO_DATE_OFF,TIME_OFF,Band,Mode\n"
                "K1AAA,2026-01-01,12:00,2026-01-01,12:05,20m,CW\n"
                "K1BBB,2026-01-01,23:55," + endDate + ",00:05,20m,CW\n";
            QVERIFY(migration::readCsv(csv, &error).isEmpty());
            QVERIFY2(error.contains("row 3") && error.contains("end date"), qPrintable(error));
        }
    }

    void csvInvalidUnzonedEndTimeFailsWithoutPartialResults()
    {
        for (const QByteArray& endTime : {QByteArray("25:99"), QByteArray("12:00:00garbage")}) {
            QString error;
            const QByteArray csv="Call,Date,Time,QSO_DATE_OFF,TIME_OFF,Band,Mode\n"
                "K1AAA,2026-01-01,12:00,2026-01-01,12:05,20m,CW\n"
                "K1BBB,2026-01-01,23:55,2026-01-02," + endTime + ",20m,CW\n";
            QVERIFY(migration::readCsv(csv, &error).isEmpty());
            QVERIFY2(error.contains("row 3") && error.contains("end time"), qPrintable(error));
        }
    }

    void csvCombinedUnzonedEndTimePreservesItsDate()
    {
        QString error;
        const auto rows=migration::readCsv("Call,Date,Time,TIME_OFF,Band,Mode\nK1AAA,2026-01-01,23:55,2026-01-02T00:05:00,20m,CW\n",&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(rows.size(),1);
        QCOMPARE(rows[0].value("QSO_DATE_OFF"),QString("20260102"));
        QCOMPARE(rows[0].value("TIME_OFF"),QString("000500"));
        LogDatabase db; QVERIFY(db.open(":memory:")); AdifDocument doc; doc.records=rows;
        QCOMPARE(db.importAdif(adif::writeDocument(doc)).inserted,1);
        const auto exported=adif::parse(db.exportAdif()); QCOMPARE(exported.records.size(),1);
        QCOMPARE(exported.records[0].value("QSO_DATE_OFF"),QString("20260102"));
        QCOMPARE(exported.records[0].value("TIME_OFF"),QString("000500"));
        const auto conflict=migration::readCsv("Call,Date,Time,QSO_DATE_OFF,TIME_OFF,Band,Mode\nK1AAA,2026-01-01,23:55,2026-01-03,2026-01-02T00:05:00,20m,CW\n",&error);
        QVERIFY(conflict.isEmpty()); QVERIFY2(error.contains("row 2") && error.contains("end date"),qPrintable(error));
        const auto reordered=migration::readCsv("Call,Date,Time,TIME_OFF,QSO_DATE_OFF,Band,Mode\nK1AAA,2026-01-01,23:55,2026-01-02T00:05:00,2026-01-02,20m,CW\n",&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(reordered.size(),1); QCOMPARE(reordered[0].value("QSO_DATE_OFF"),QString("20260102"));
    }

    void csvUnzonedExplicitEndBeforeStartFailsClosed()
    {
        QString error;
        const QByteArray csv="Call,Date,Time,QSO_DATE_OFF,TIME_OFF,Band,Mode\n"
            "K1AAA,2026-01-01,12:00,2026-01-01,12:05,20m,CW\n"
            "K1BBB,2026-01-02,00:05,2026-01-01,23:55,20m,CW\n";
        QVERIFY(migration::readCsv(csv,&error).isEmpty());
        QVERIFY2(error.contains("row 3") && error.contains("precedes start"),qPrintable(error));
        const auto overnight=migration::readCsv("Call,Date,Time,TIME_OFF,Band,Mode\nK1CCC,2026-01-01,23:55,00:05,20m,CW\n",&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(overnight.size(),1);
    }

    void aSpreadsheetInEnglishWithAdifNames()
    {
        // Data e ora nella stessa colonna, un campo col nome ADIF, un campo
        // che non si conosce viene conservato con intestazione e posizione.
        const QByteArray csv = "Call,Date,Band,Mode,MY_GRIDSQUARE,Whatever\n"
                               "W1AW,2026-09-28 18:45:10,20M,CW,JN70FU,xyz\n";
        const QList<AdifRecord> r = migration::readCsv(csv);
        QCOMPARE(r.size(), 1);
        QCOMPARE(r.at(0).value("QSO_DATE"), QString("20260928"));
        QCOMPARE(r.at(0).value("TIME_ON"), QString("184510"));
        QCOMPARE(r.at(0).value("BAND"), QString("20M"));
        QCOMPARE(r.at(0).value("MY_GRIDSQUARE"), QString("JN70FU"));
        QVERIFY(r.at(0).value("WHATEVER").isEmpty());
        const auto preserved=QJsonDocument::fromJson(r.at(0).value("APP_DECOLOG_CSV_UNMAPPED_V1").toUtf8()).array();
        QCOMPARE(preserved.size(),1); QCOMPARE(preserved[0].toObject().value("header").toString(),QString("Whatever"));
        QCOMPARE(preserved[0].toObject().value("value").toString(),QString("xyz"));
        QCOMPARE(preserved[0].toObject().value("column").toInt(),6);

        // Senza una colonna del nominativo non si importa niente, e si dice perche'.
        QString error;
        QVERIFY(migration::readCsv("Date,Band\n2026-09-28,20m\n", &error).isEmpty());
        QVERIFY(!error.isEmpty());
    }
    void csvMissingCallDoesNotDisappearSilently()
    {
        QString error; const QByteArray header="Call,Date,Time,Band,Mode,Notes\n";
        const QByteArray complete="K1AAA,2026-01-01,12:00,20m,CW,valid\n";
        const auto valid=migration::readCsv(header+complete+",,,,,\n",&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(valid.size(),1);
        QVERIFY(migration::readCsv(header+complete+",2026-01-01,12:01,20m,CW,missing call\n",&error).isEmpty());
        QVERIFY(error.contains("row 3")); QVERIFY(error.contains("callsign is missing"));
        QVERIFY(migration::readCsv(header+",,,,,note only\n",&error).isEmpty()); QVERIFY(error.contains("row 2"));
    }
    void csvUnmappedDataRoundTripsWithoutOverwritingSourceField()
    {
        QString error; const QByteArray csv="Call,Date,Time,Band,Mode,Odd,Odd\nK1AAA,2026-01-01,12:00,20m,CW,one,two\n";
        const auto records=migration::readCsv(csv,&error); QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(records.size(),1);
        const QString original=records.first().value("APP_DECOLOG_CSV_UNMAPPED_V1");
        const auto data=QJsonDocument::fromJson(original.toUtf8()).array(); QCOMPARE(data.size(),2);
        QCOMPARE(data[0].toObject().value("value").toString(),QString("one")); QCOMPARE(data[1].toObject().value("value").toString(),QString("two"));
        AdifDocument converted; converted.records=records; LogDatabase db; QVERIFY(db.open(":memory:"));
        QCOMPARE(db.importAdif(adif::writeDocument(converted),"fixture").inserted,1);
        QCOMPARE(db.record(db.latestIds("K1AAA",1).first())->value("APP_DECOLOG_CSV_UNMAPPED_V1"),original);
        const auto exported=adif::parse(db.exportAdif({db.latestIds("K1AAA",1).first()})); QCOMPARE(exported.records.size(),1);
        QCOMPARE(exported.records.first().value("APP_DECOLOG_CSV_UNMAPPED_V1"),original);
        const QByteArray conflict="Call,Date,Time,Band,Mode,Odd,APP_DECOLOG_CSV_UNMAPPED_V1\nK1AAA,2026-01-01,12:00,20m,CW,one,existing\n";
        QVERIFY(migration::readCsv(conflict,&error).isEmpty()); QVERIFY(error.contains("conflicts"));
    }

    void csvUnmappedWhitespaceSurvivesRoundTrip()
    {
        QString error;
        const QByteArray csv="Call,Date,Time,Band,Mode,Odd,Blank,Last\r\n K1AAA ,2026-01-01,12:00,20m,CW,\"  two, words  \",   ,tail  \r\n";
        const auto records=migration::readCsv(csv,&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(records.size(),1);
        QCOMPARE(records.first().value("CALL"),QString("K1AAA"));
        const auto extra=QJsonDocument::fromJson(records.first().value("APP_DECOLOG_CSV_UNMAPPED_V1").toUtf8()).array();
        QCOMPARE(extra.size(),3);
        QCOMPARE(extra[0].toObject().value("value").toString(),QString("  two, words  "));
        QCOMPARE(extra[1].toObject().value("value").toString(),QString("   "));
        QCOMPARE(extra[2].toObject().value("value").toString(),QString("tail  "));
        AdifDocument doc; doc.records=records; LogDatabase db; QVERIFY(db.open(":memory:"));
        QCOMPARE(db.importAdif(adif::writeDocument(doc),"fixture").inserted,1);
        const auto exported=adif::parse(db.exportAdif({db.latestIds("K1AAA",1).first()}));
        QCOMPARE(exported.records.first().value("APP_DECOLOG_CSV_UNMAPPED_V1"),records.first().value("APP_DECOLOG_CSV_UNMAPPED_V1"));
    }

    void csvUnheadedWhitespaceIsNotSilentlyLost()
    {
        QString error;
        const QByteArray header="Call,Date,Time,Band,Mode\r\n";
        const QByteArray row="K1AAA,2026-01-01,12:00,20m,CW";
        const auto ordinary=migration::readCsv(header+row+"\r\n",&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(ordinary.size(),1);
        const auto emptyExtra=migration::readCsv(header+row+",\r\n",&error);
        QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(emptyExtra.size(),1);
        QVERIFY(migration::readCsv(header+row+",   \r\n",&error).isEmpty());
        QVERIFY(error.contains("extra CSV values have no column header"));
        QVERIFY(migration::readCsv(header+row+",\"  \"\r\n",&error).isEmpty());
        QVERIFY(error.contains("extra CSV values have no column header"));
    }

    void n1mmUnknownColumnsPreservedAndBadRowsReported()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("n1mm.db");
        {
            QSqlDatabase db=QSqlDatabase::addDatabase("QSQLITE","n1mm-extra-fixture"); db.setDatabaseName(path); QVERIFY(db.open());
            QSqlQuery q(db); QVERIFY(q.exec("CREATE TABLE DXLOG(ID TEXT, TS TEXT, Call TEXT, Freq TEXT, Mode TEXT, SntNr TEXT, CustomLabel TEXT, RawData BLOB)"));
            QVERIFY(q.exec("INSERT INTO DXLOG VALUES('id1','2026-01-01 12:00:00','K1AAA','14074','LSB','001A','value-a',X'00FF')"));
            QVERIFY(q.exec("INSERT INTO DXLOG VALUES('id2','2026-01-01 12:01:00','K1BBB','7074','CW','42','value-b',X'01')"));
            q.finish(); db.close();
        }
        QSqlDatabase::removeDatabase("n1mm-extra-fixture");
        QString error; auto rows=migration::readN1mmDatabase(path,&error); QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(rows.size(),2);
        const auto extra=QJsonDocument::fromJson(rows.first().value("APP_DECOLOG_N1MM_UNMAPPED_V1").toUtf8()).array();
        QCOMPARE(extra.size(),2); QCOMPARE(extra[0].toObject().value("name").toString(),QString("CustomLabel"));
        QCOMPARE(extra[0].toObject().value("value").toString(),QString("value-a"));
        QCOMPARE(QByteArray::fromBase64(extra[1].toObject().value("value").toString().toLatin1()),QByteArray::fromHex("00ff"));
        QCOMPARE(rows.first().value("MODE"),QString("SSB")); QCOMPARE(rows.first().value("SUBMODE"),QString("LSB"));
        QVERIFY(rows.first().value("STX").isEmpty()); QCOMPARE(rows.last().value("STX"),QString("42"));
        QCOMPARE(rows.first().value("STX_STRING"),QString("001A")); QCOMPARE(rows.last().value("STX_STRING"),QString("42"));
        const QString original=rows.first().value("APP_DECOLOG_N1MM_SOURCE_V1");
        const auto source=QJsonDocument::fromJson(original.toUtf8()).array();
        bool foundSerial=false, foundMode=false;
        for (const auto& item : source) {
            const auto field=item.toObject();
            if (field.value("name").toString()==QStringLiteral("SntNr")) foundSerial=field.value("value").toString()==QStringLiteral("001A");
            if (field.value("name").toString()==QStringLiteral("Mode")) foundMode=field.value("value").toString()==QStringLiteral("LSB");
        }
        QVERIFY(foundSerial); QVERIFY(foundMode);
        AdifDocument converted; converted.records=rows; LogDatabase imported; QVERIFY(imported.open(":memory:"));
        QCOMPARE(imported.importAdif(adif::writeDocument(converted),"fixture").inserted,2);
        QCOMPARE(imported.record(imported.latestIds("K1AAA",1).first())->value("APP_DECOLOG_N1MM_UNMAPPED_V1"),rows.first().value("APP_DECOLOG_N1MM_UNMAPPED_V1"));
        QCOMPARE(imported.record(imported.latestIds("K1AAA",1).first())->value("APP_DECOLOG_N1MM_SOURCE_V1"),original);
        QCOMPARE(imported.record(imported.latestIds("K1AAA",1).first())->value("STX_STRING"),QString("001A"));
        {
            QSqlDatabase db=QSqlDatabase::addDatabase("QSQLITE","n1mm-edit-fixture"); db.setDatabaseName(path); QVERIFY(db.open());
            QSqlQuery q(db); QVERIFY(q.exec("UPDATE DXLOG SET Call='' WHERE ID='id2'")); q.finish(); db.close();
        }
        QSqlDatabase::removeDatabase("n1mm-edit-fixture");
        QVERIFY(migration::readN1mmDatabase(path,&error).isEmpty()); QVERIFY(error.contains("id2") && error.contains("callsign"));
        {
            QSqlDatabase db=QSqlDatabase::addDatabase("QSQLITE","n1mm-edit-fixture2"); db.setDatabaseName(path); QVERIFY(db.open());
            QSqlQuery q(db); QVERIFY(q.exec("UPDATE DXLOG SET Call='K1BBB', Freq='bad' WHERE ID='id2'")); q.finish(); db.close();
        }
        QSqlDatabase::removeDatabase("n1mm-edit-fixture2");
        QVERIFY(migration::readN1mmDatabase(path,&error).isEmpty()); QVERIFY(error.contains("id2") && error.contains("frequency"));
    }
    void n1mmMissingTimestampColumnIsReported()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("missing-ts.db");
        { QSqlDatabase db=QSqlDatabase::addDatabase("QSQLITE","n1mm-missing-ts"); db.setDatabaseName(path); QVERIFY(db.open());
          QSqlQuery q(db); QVERIFY(q.exec("CREATE TABLE DXLOG(ID TEXT, Call TEXT, Freq TEXT, Mode TEXT)"));
          QVERIFY(q.exec("INSERT INTO DXLOG VALUES('1','K1ABC','14025','CW')")); q.finish(); db.close(); }
        QSqlDatabase::removeDatabase("n1mm-missing-ts");
        QString error; QVERIFY(migration::readN1mmDatabase(path,&error).isEmpty());
        QVERIFY2(error.contains("TS"),qPrintable(error));
        QVERIFY(!error.contains("no DXLOG table"));
    }
    void n1mmReceivedExchangeFallback()
    {
        QTemporaryDir dir; const QString path=dir.filePath("received.db");
        {
            QSqlDatabase db=QSqlDatabase::addDatabase("QSQLITE","n1mm-received-fixture"); db.setDatabaseName(path); QVERIFY(db.open());
            QSqlQuery q(db); QVERIFY(q.exec("CREATE TABLE DXLOG(ID TEXT, TS TEXT, Call TEXT, RcvNr TEXT, Exchange1 TEXT, Freq TEXT, Mode TEXT)"));
            QVERIFY(q.exec("INSERT INTO DXLOG VALUES('1','2026-01-01 12:00:00','K1AAA','001A','','14074','CW')"));
            QVERIFY(q.exec("INSERT INTO DXLOG VALUES('2','2026-01-01 12:01:00','K1BBB','0042','MA 42','14074','CW')"));
            QVERIFY(q.exec("INSERT INTO DXLOG VALUES('3','2026-01-01 12:02:00','K1CCC','0','','14074','CW')")); q.finish(); db.close();
        }
        QSqlDatabase::removeDatabase("n1mm-received-fixture");
        QString error; const auto rows=migration::readN1mmDatabase(path,&error); QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(rows.size(),3);
        QCOMPARE(rows[0].value("SRX_STRING"),QString("001A")); QVERIFY(rows[0].value("SRX").isEmpty());
        QCOMPARE(rows[1].value("SRX_STRING"),QString("MA 42")); QCOMPARE(rows[1].value("SRX"),QString("0042"));
        QVERIFY(rows[2].value("SRX_STRING").isEmpty()); QVERIFY(rows[2].value("SRX").isEmpty());
        AdifDocument doc; doc.records=rows; LogDatabase db; QVERIFY(db.open(":memory:")); QCOMPARE(db.importAdif(adif::writeDocument(doc),"fixture").inserted,3);
        QCOMPARE(db.record(db.latestIds("K1AAA",1).first())->value("SRX_STRING"),QString("001A"));
    }
    void n1mmColumnCaseVariants()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        for (const bool upper : {false,true}) {
            const QString path=dir.filePath(upper?"upper.db":"mixed.db");
            {
                QSqlDatabase db=QSqlDatabase::addDatabase("QSQLITE","n1mm-case-fixture"); db.setDatabaseName(path); QVERIFY(db.open());
                QSqlQuery q(db); QVERIFY(q.exec(upper?"CREATE TABLE DXLOG(ID TEXT, TS TEXT, CALL TEXT, FREQ TEXT, MODE TEXT)":"CREATE TABLE DXLOG(ID TEXT, TS TEXT, Call TEXT, Freq TEXT, Mode TEXT)"));
                QVERIFY(q.exec("INSERT INTO DXLOG VALUES('id1','2026-01-01 12:00:00','K1AAA','14074','CW')")); q.finish(); db.close();
            }
            QSqlDatabase::removeDatabase("n1mm-case-fixture");
            QString error; const auto rows=migration::readN1mmDatabase(path,&error);
            QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(rows.size(),1);
            QCOMPARE(rows.first().value("CALL"),QString("K1AAA")); QCOMPARE(rows.first().value("BAND"),QString("20m"));
        }
    }
    void n1mmTimestampFormatsAndInvalidTime()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("times.s3db");
        {
            QSqlDatabase db=QSqlDatabase::addDatabase("QSQLITE","n1mm-times"); db.setDatabaseName(path); QVERIFY(db.open());
            QSqlQuery q(db); QVERIFY(q.exec("CREATE TABLE DXLOG(ID TEXT, TS TEXT, Call TEXT, Freq TEXT, Mode TEXT)"));
            QVERIFY(q.exec("INSERT INTO DXLOG VALUES('a','2026-01-01 12:34:56','K1AAA','14074','CW')"));
            QVERIFY(q.exec("INSERT INTO DXLOG VALUES('b','2026-01-01 12:34:56.250','K1BBB','14074','CW')"));
            QVERIFY(q.exec("INSERT INTO DXLOG VALUES('c','2026-01-01T00:30:00+02:00','K1CCC','14074','CW')"));
            QVERIFY(q.exec("INSERT INTO DXLOG VALUES('d','2026-01-01 99:00:00','K1DDD','14074','CW')"));
            QVERIFY(q.exec("INSERT INTO DXLOG VALUES('e','2026-01-01','K1EEE','14074','CW')"));
            QVERIFY(q.exec("INSERT INTO DXLOG VALUES('f','2026-01-01T00:30:00+0200','K1FFF','14074','CW')"));
            QVERIFY(q.exec("INSERT INTO DXLOG VALUES('g','2026-03-29 02:30:00','K1GGG','14074','CW')"));
            q.finish(); db.close();
        }
        QSqlDatabase::removeDatabase("n1mm-times");
        QString error; const auto rows=migration::readN1mmDatabase(path,&error); QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(rows.size(),7);
        QMap<QString,AdifRecord> byCall; for (const auto& row : rows) byCall.insert(row.value("CALL"),row);
        QCOMPARE(byCall["K1AAA"].value("TIME_ON"),QString("123456"));
        QCOMPARE(byCall["K1BBB"].value("TIME_ON"),QString("123456"));
        QCOMPARE(byCall["K1CCC"].value("QSO_DATE"),QString("20251231"));
        QCOMPARE(byCall["K1CCC"].value("TIME_ON"),QString("223000"));
        QVERIFY(byCall["K1DDD"].value("TIME_ON").isEmpty());
        QVERIFY(byCall["K1EEE"].value("TIME_ON").isEmpty());
        QCOMPARE(byCall["K1FFF"].value("QSO_DATE"),QString("20251231"));
        QCOMPARE(byCall["K1FFF"].value("TIME_ON"),QString("223000"));
        QCOMPARE(byCall["K1GGG"].value("TIME_ON"),QString("023000"));
        QVERIFY(byCall["K1BBB"].value("APP_DECOLOG_N1MM_SOURCE_V1").contains("12:34:56.250"));
    }
    void anN1mmDatabase()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("contest.s3db");
        {
            QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", "make-n1mm");
            db.setDatabaseName(path);
            QVERIFY(db.open());
            QSqlQuery q(db);
            QVERIFY(q.exec("CREATE TABLE DXLOG (ID TEXT, TS TEXT, Call TEXT, Freq REAL, Mode TEXT, Snt TEXT, "
                           "Rcv TEXT, SntNr INTEGER, RcvNr INTEGER, Exchange1 TEXT, Sect TEXT, Zn INTEGER, "
                           "Name TEXT, Comment TEXT, GridSquare TEXT, Operator TEXT, ContestName TEXT, "
                           "StationPrefix TEXT)"));
            QVERIFY(q.exec("INSERT INTO DXLOG VALUES ('a1b2', '2026-10-24 00:01:02', 'k9zzz', 14025.5, 'CW', "
                           "'599', '599', 1, 0, '', '', 4, '', '', '', 'iu8lmc', 'CQ-WW-CW', 'IU8LMC')"));
            QVERIFY(q.exec("INSERT INTO DXLOG VALUES ('c3d4', '2026-10-24 00:03:00', 'DL1AA', 7150, 'LSB', "
                           "'59', '59', 2, 15, 'DARC', '', 14, 'Hans', 'bello', 'jo62', 'IU8LMC', 'CQ-WW-CW', "
                           "'IU8LMC')"));
            db.close();
        }
        QSqlDatabase::removeDatabase("make-n1mm");

        QString error, kind;
        const QByteArray adif = migration::asAdif(path, &error, &kind);
        QVERIFY2(!adif.isEmpty(), qPrintable(error));
        QCOMPARE(kind, QString("n1mm"));
        const AdifDocument doc = adif::parse(adif);
        QCOMPARE(doc.records.size(), 2);
        const AdifRecord first = doc.records.at(0);
        QCOMPARE(first.value("CALL"), QString("K9ZZZ"));
        QCOMPARE(first.value("QSO_DATE"), QString("20261024"));
        QCOMPARE(first.value("TIME_ON"), QString("000102"));
        QCOMPARE(first.value("FREQ").toDouble(), 14.0255);
        QCOMPARE(first.value("BAND"), QString("20m"));
        QCOMPARE(first.value("STX"), QString("1"));
        QVERIFY(first.value("SRX").isEmpty());          // lo 0 di N1MM non e' un numero
        QCOMPARE(first.value("CQZ"), QString("4"));
        QCOMPARE(first.value("CONTEST_ID"), QString("CQ-WW-CW"));
        QCOMPARE(first.value("APP_N1MM_ID"), QString("a1b2"));
        QVERIFY(first.value("NAME").isEmpty());
        const AdifRecord second = doc.records.at(1);
        QCOMPARE(second.value("MODE"), QString("SSB"));
        QCOMPARE(second.value("SUBMODE"), QString("LSB"));
        QCOMPARE(second.value("SRX"), QString("15"));
        QCOMPARE(second.value("SRX_STRING"), QString("DARC"));
        QCOMPARE(second.value("GRIDSQUARE"), QString("JO62"));

        // Un database che non e' di N1MM.
        const QString other = dir.filePath("other.db");
        {
            QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", "make-other");
            db.setDatabaseName(other);
            QVERIFY(db.open());
            QSqlQuery(db).exec("CREATE TABLE t (x INTEGER)");
            db.close();
        }
        QSqlDatabase::removeDatabase("make-other");
        error.clear();
        QVERIFY(migration::asAdif(other, &error).isEmpty());
        QVERIFY(error.contains("N1MM"));
    }

    void anAdifFileStaysAsItIs()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("log.adi");
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        const QByteArray data = "<CALL:4>W1AW <QSO_DATE:8>20260928 <TIME_ON:4>1200 <BAND:3>20m <MODE:2>CW <EOR>\n";
        f.write(data);
        f.close();
        QString kind;
        QCOMPARE(migration::asAdif(path, nullptr, &kind), data);
        QCOMPARE(kind, QString("adif"));
        QString error;
        QVERIFY(migration::asAdif(dir.filePath("missing.csv"), &error).isEmpty());
        QVERIFY(!error.isEmpty());
    }

    void qrzConfirmationsSurviveTheImport()
    {
        AdifRecord r{{"CALL", "W1AW"}, {"APP_QRZLOG_STATUS", "C"}, {"APP_QRZLOG_QSLDATE", "20260101"}};
        migration::mapProgramFields(r);
        QCOMPARE(r.value("QRZCOM_QSO_DOWNLOAD_STATUS"), QString("Y"));
        QCOMPARE(r.value("QRZCOM_QSO_DOWNLOAD_DATE"), QString("20260101"));
        // Non confermato: niente.
        AdifRecord n{{"CALL", "W1AW"}, {"APP_QRZLOG_STATUS", "N"}};
        migration::mapProgramFields(n);
        QVERIFY(n.value("QRZCOM_QSO_DOWNLOAD_STATUS").isEmpty());

        // E importando l'ADIF del logbook di QRZ la conferma arriva nel log.
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const ImportResult result = db.importAdif(
            "<CALL:4>W1AW <QSO_DATE:8>20251231 <TIME_ON:4>1200 <BAND:3>20m <MODE:2>CW "
            "<APP_QRZLOG_STATUS:1>C <APP_QRZLOG_QSLDATE:8>20260101 <EOR>\n");
        QCOMPARE(result.inserted, 1);
        const QList<qint64> ids = db.latestIds("W1AW", 1);
        QCOMPARE(ids.size(), 1);
        bool found = false;
        for (const QslState& s : db.qslStatus(ids.first())) {
            if (s.service == QLatin1String("qrz")) {
                QCOMPARE(s.rcvd, QString("Y"));
                QCOMPARE(s.rcvdDate, QString("20260101"));
                found = true;
            }
        }
        QVERIFY(found);
    }

    void oneFieldOnManyQso()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        QList<qint64> ids;
        for (const char* t : {"1200", "1300", "1400"}) {
            AdifRecord r{{"CALL", "W1AW"}, {"QSO_DATE", "20260928"}, {"TIME_ON", t}, {"BAND", "20m"}, {"MODE", "CW"}};
            if (QByteArray(t) == "1400")
                r.set("MY_GRIDSQUARE", "JN71AA");
            const InsertResult res = db.insertQso(r, "import");
            QCOMPARE(res.status, InsertResult::Status::Inserted);
            ids << res.id;
        }
        // Solo dove manca: il terzo ha gia' il suo locatore.
        BulkEditResult b = db.bulkEdit(ids, "MY_GRIDSQUARE", "JN70FU", true);
        QCOMPARE(b.changed, 2);
        QCOMPARE(b.unchanged, 1);
        QCOMPARE(b.changedIds, QList<qint64>({ids.at(0), ids.at(1)}));
        QCOMPARE(db.record(ids.at(0))->value("MY_GRIDSQUARE"), QString("JN70FU"));
        QCOMPARE(db.record(ids.at(2))->value("MY_GRIDSQUARE"), QString("JN71AA"));
        // Il valore di prima resta nello storico.
        QCOMPARE(db.history(ids.at(0)).size(), 1);
        QCOMPARE(db.meta(ids.at(0))->revision, 2);

        // Su tutti: anche il terzo. Una seconda volta non cambia niente.
        b = db.bulkEdit(ids, "MY_GRIDSQUARE", "JN70FU", false);
        QCOMPARE(b.changed, 1);
        QCOMPARE(db.bulkEdit(ids, "MY_GRIDSQUARE", "JN70FU", false).changed, 0);

        // Le QSL spedite: la data di oggi.
        b = db.bulkEdit(ids, "QSL_SENT", "Y", true);
        QCOMPARE(b.changed, 3);
        const QString today = QDateTime::currentDateTimeUtc().date().toString("yyyyMMdd");
        QCOMPARE(db.record(ids.at(1))->value("QSLSDATE"), today);
        // Un valore vuoto svuota il campo.
        QCOMPARE(db.bulkEdit({ids.at(0)}, "MY_GRIDSQUARE", "", false).changed, 1);
        QVERIFY(db.record(ids.at(0))->value("MY_GRIDSQUARE").isEmpty());
        // Un valore sbagliato non passa, e si dice su quale QSO.
        b = db.bulkEdit({ids.at(1)}, "MODE", "", false);
        QCOMPARE(b.failed, 1);
        QVERIFY(b.errors.first().startsWith("W1AW"));
        // Il profilo di stazione.
        StationProfile home;
        home.name = "Casa";
        home.stationCallsign = "IU8LMC";
        const qint64 profile = db.saveStationProfile(home);
        QVERIFY(profile > 0);
        b = db.bulkEdit(ids, "@profile", QString::number(profile), false);
        QVERIFY2(b.errors.isEmpty(), qPrintable(b.errors.join("; ")));
        QCOMPARE(b.changed, 3);
        QCOMPARE(db.meta(ids.at(2))->stationProfileId, profile);
        QCOMPARE(db.bulkEdit(ids, "@profile", "0", true).changed, 0);
    }

    void bulkEditQueuesRemoteChangesAndOnlyPendingServices()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const qint64 id = db.insertQso({{"CALL", "W1AW"}, {"QSO_DATE", "20261118"}, {"TIME_ON", "1200"},
                                       {"BAND", "20m"}, {"MODE", "CW"}}, "test").id;
        QVERIFY(id > 0);
        for (const QString& service : {QStringLiteral("eqsl"), QStringLiteral("clublog"), QStringLiteral("crx")}) {
            QslState state; state.service = service; state.sent = "Y";
            if (service == QLatin1String("crx")) state.remoteId = "42";
            QVERIFY(db.setQslState(id, state));
        }
        const QStringList automatic{"eqsl", "clublog", "crx"};
        const auto edited = db.bulkEdit({id}, "COMMENT", "test", false, {}, automatic);
        QCOMPARE(edited.changed, 1);
        QCOMPARE(edited.pendingServices, QStringList{"crx"});
        QCOMPARE(db.qsosToUpload("eqsl"), QList<qint64>{});
        QCOMPARE(db.qsosToUpload("clublog"), QList<qint64>{});
        QCOMPARE(db.qsosToUpload("crx"), QList<qint64>{id});
        QCOMPARE(db.history(id).size(), 1);
        const auto unset = db.bulkEdit({id}, "EQSL_QSL_SENT", "N", false, {}, automatic);
        QCOMPARE(unset.changed, 1);
        QVERIFY(unset.pendingServices.contains("eqsl"));
        QVERIFY(unset.pendingServices.contains("crx"));
        QVERIFY(!unset.pendingServices.contains("clublog"));
    }

    void bulkEditReleasesLocksDuringUnchangedRuns()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString path = dir.filePath("bulk.sqlite");
        LogDatabase db; QVERIFY(db.open(path));
        QList<qint64> ids;
        for (int i = 0; i < 401; ++i) {
            AdifRecord r{{"CALL", QStringLiteral("K%1ABC").arg(i)}, {"QSO_DATE", "20261118"},
                         {"TIME_ON", "1200"}, {"BAND", "20m"}, {"MODE", "CW"}};
            if (i > 0) r.set("COMMENT", "already set");
            const auto inserted = db.insertQso(r, "test");
            QVERIFY(inserted.id > 0); ids << inserted.id;
        }
        LogDatabase other; QVERIFY(other.open(path));
        int firstProgress = 0;
        bool otherWriterSucceeded = false;
        const auto result = db.bulkEdit(ids, "COMMENT", "new", true, [&](int done, int) {
            if (firstProgress) return;
            firstProgress = done;
            QSqlQuery q(other.connection());
            otherWriterSucceeded = q.exec(QStringLiteral("UPDATE qso SET dirty = 1 WHERE id = %1").arg(ids.last()));
        });
        QVERIFY(firstProgress > 0 && firstProgress <= 200);
        QVERIFY(otherWriterSucceeded);
        QCOMPARE(result.changed, 1);
        QCOMPARE(result.unchanged, 400);
        QCOMPARE(result.failed, 0);
    }

    void bulkEditRollsBackFailedRemoteQueuePerQso()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const qint64 a = db.insertQso({{"CALL", "K1AAA"}, {"QSO_DATE", "20261118"}, {"TIME_ON", "1200"},
                                       {"BAND", "20m"}, {"MODE", "CW"}}, "test").id;
        const qint64 b = db.insertQso({{"CALL", "K1BBB"}, {"QSO_DATE", "20261118"}, {"TIME_ON", "1201"},
                                       {"BAND", "20m"}, {"MODE", "CW"}}, "test").id;
        QslState state; state.service = "crx"; state.sent = "Y"; state.remoteId = "42";
        QVERIFY(db.setQslState(a, state));
        QSqlQuery trigger(db.connection());
        QVERIFY(trigger.exec(QStringLiteral("CREATE TRIGGER reject_remote BEFORE UPDATE OF sent ON qsl_status "
                                             "WHEN NEW.qso_id = %1 BEGIN SELECT RAISE(ABORT, 'fixture failure'); END").arg(a)));
        const auto result = db.bulkEdit({a, b}, "COMMENT", "test", false, {}, {"crx"});
        QCOMPARE(result.changed, 1);
        QCOMPARE(result.changedIds, QList<qint64>{b});
        QCOMPARE(result.failed, 1);
        QVERIFY(db.record(a)->value("COMMENT").isEmpty());
        QCOMPARE(db.meta(a)->revision, 1);
        QCOMPARE(db.history(a).size(), 0);
        QCOMPARE(db.qslStatus(a).first().sent, QStringLiteral("Y"));
        QCOMPARE(db.record(b)->value("COMMENT"), QStringLiteral("test"));
    }

    void bulkEditStopsWhenTriggerRollsBackTheTransaction()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        QList<qint64> ids;
        for (int i = 0; i < 3; ++i) {
            const auto inserted = db.insertQso({{"CALL", QStringLiteral("K%1ABC").arg(i)},
                {"QSO_DATE", "20261118"}, {"TIME_ON", "1200"}, {"BAND", "20m"}, {"MODE", "CW"}}, "test");
            QVERIFY(inserted.id > 0); ids << inserted.id;
            QslState state; state.service = "crx"; state.sent = "Y"; state.remoteId = "42";
            QVERIFY(db.setQslState(inserted.id, state));
        }
        QSqlQuery trigger(db.connection());
        QVERIFY(trigger.exec(QStringLiteral("CREATE TRIGGER abort_bulk_transaction BEFORE UPDATE OF sent ON qsl_status "
            "WHEN NEW.qso_id = %1 BEGIN SELECT RAISE(ROLLBACK, 'fixture rollback'); END").arg(ids.at(1))));
        const auto result = db.bulkEdit(ids, "COMMENT", "test", false, {}, {"crx"});
        QCOMPARE(result.changed, 0);
        QCOMPARE(result.failed, 3);
        QCOMPARE(result.unchanged, 0);
        QVERIFY(result.changedIds.isEmpty());
        QVERIFY(result.pendingServices.isEmpty());
        QVERIFY(!result.errors.isEmpty());
        for (const qint64 id : ids) {
            QVERIFY(db.record(id)->value("COMMENT").isEmpty());
            QCOMPARE(db.meta(id)->revision, 1);
            QCOMPARE(db.history(id).size(), 0);
            QCOMPARE(db.qslStatus(id).first().sent, QStringLiteral("Y"));
        }
        QVERIFY(db.qsosToUpload("crx").isEmpty());
    }

    void duplicatesAreFoundAndMerged()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        // Il log non li scarta gia' all'ingresso: finestra di un secondo.
        db.setDedupWindows(1, 1);
        auto add = [&db](const char* band, const char* mode, const char* sub, const char* time,
                         const QList<AdifField>& more = {}) {
            AdifRecord r{{"CALL", "W1AW"}, {"QSO_DATE", "20260928"}, {"TIME_ON", time}, {"BAND", band}, {"MODE", mode}};
            if (*sub)
                r.set("SUBMODE", sub);
            for (const AdifField& f : more)
                r.set(f.name, f.value);
            return db.insertQso(r, "import").id;
        };
        const qint64 a = add("20m", "FT8", "", "120000", {{"GRIDSQUARE", "FN31"}});
        const qint64 b = add("20m", "MFSK", "FT4", "120300",
                             {{"NAME", "HIRAM"}, {"LOTW_QSL_RCVD", "Y"}, {"LOTW_QSLRDATE", "20261001"},
                              {"APP_DECOLOG_TAGS", "pota"}, {"GRIDSQUARE", "FN42"}});
        add("20m", "CW", "", "120400");         // un altro genere di modo
        add("40m", "FT8", "", "120100");        // un'altra banda
        add("20m", "FT8", "", "140000");        // troppo lontano
        QVERIFY(a > 0 && b > 0);

        QCOMPARE(db.duplicateGroups(60).size(), 0);          // entro un minuto: niente
        const QList<QList<qint64>> groups = db.duplicateGroups(300);
        QCOMPARE(groups.size(), 1);
        QCOMPARE(groups.first(), QList<qint64>({a, b}));

        // Il riferimento remoto di b (il QSO che CRX ha gia') passa ad a.
        QslState crx;
        crx.service = "crx";
        crx.sent = "Y";
        crx.remoteId = "R1";
        QVERIFY(db.setQslState(b, crx));

        const InsertResult m = db.mergeQsos(a, {b});
        QCOMPARE(m.status, InsertResult::Status::Inserted);
        const AdifRecord kept = *db.record(a);
        QCOMPARE(kept.value("GRIDSQUARE"), QString("FN31"));    // il suo resta
        QCOMPARE(kept.value("NAME"), QString("HIRAM"));         // il resto arriva
        QCOMPARE(kept.value("LOTW_QSL_RCVD"), QString("Y"));
        QCOMPARE(kept.value("LOTW_QSLRDATE"), QString("20261001"));
        QCOMPARE(kept.value("APP_DECOLOG_TAGS"), QString("pota"));
        QVERIFY(db.meta(b)->deleted);
        const QList<HistoryEntry> history = db.history(a);
        QVERIFY(std::any_of(history.cbegin(), history.cend(), [](const HistoryEntry& h) { return h.reason == "merge"; }));
        QString remoteA, remoteB, sentB;
        for (const QslState& s : db.qslStatus(a))
            if (s.service == "crx")
                remoteA = s.remoteId;
        for (const QslState& s : db.qslStatus(b))
            if (s.service == "crx") {
                remoteB = s.remoteId;
                sentB = s.sent;
            }
        QCOMPARE(remoteA, QString("R1"));
        QVERIFY(remoteB.isEmpty());
        QVERIFY(sentB != "D");        // CRX non deve cancellare l'unica copia

        QCOMPARE(db.duplicateGroups(300).size(), 0);
        // Chi e' stato unito non torna da un recupero.
        QVERIFY(db.knowsQso(AdifRecord{{"CALL", "W1AW"}, {"QSO_DATE", "20260928"}, {"TIME_ON", "120300"},
                                       {"BAND", "20m"}, {"MODE", "MFSK"}, {"SUBMODE", "FT4"}}));
        // Unire un QSO gia' cancellato non fa niente.
        QVERIFY(db.mergeQsos(a, {b}).status != InsertResult::Status::Inserted);
    }
};

QTEST_GUILESS_MAIN(TestMigration)
#include "tst_migration.moc"
