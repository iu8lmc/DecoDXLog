#include "core/NewQsoFields.h"
#include "core/LogDatabase.h"

#include <QTest>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

using namespace decolog::core;

class TestNewQsoFields : public QObject {
    Q_OBJECT

private slots:
    void standardVisibilityIsNormalized()
    {
        const QStringList defaults = newqso::defaultVisibleFields();
        QVERIFY(defaults.contains(QStringLiteral("SAT_NAME")));
        QVERIFY(defaults.contains(QStringLiteral("SAT_MODE")));
        QVERIFY(!defaults.contains(QStringLiteral("STATE")));
        QVERIFY(!defaults.contains(QStringLiteral("TX_PWR")));

        const QStringList normalized = newqso::normalizeVisibleFields(
            {QStringLiteral("state"), QStringLiteral("SAT_MODE"), QStringLiteral("state"),
             QStringLiteral("NOT_A_PANEL_FIELD")});
        QCOMPARE(normalized, QStringList({QStringLiteral("STATE"), QStringLiteral("SAT_MODE")}));
    }

    void customFieldsAreNormalizedAndSerialized()
    {
        const QVariantList requested{
            QVariantMap{{QStringLiteral("name"), QStringLiteral("rda")},
                        {QStringLiteral("label"), QStringLiteral("Russian district")}},
            QVariantMap{{QStringLiteral("name"), QStringLiteral("APP_MY_REF")},
                        {QStringLiteral("label"), QString()}},
        };
        const auto checked = newqso::validateCustomFields(requested);
        QVERIFY(checked.ok());
        QCOMPARE(checked.fields.at(0).toMap().value(QStringLiteral("name")).toString(), QStringLiteral("RDA"));
        QCOMPARE(checked.fields.at(1).toMap().value(QStringLiteral("label")).toString(),
                 QStringLiteral("APP_MY_REF"));

        const QString json = newqso::encodeCustomFields(requested);
        QVERIFY(!json.isEmpty());
        QCOMPARE(newqso::decodeCustomFields(json), checked.fields);
        QVERIFY(newqso::decodeCustomFields(QStringLiteral("not json")).isEmpty());
    }

    void legacyCustomIotaBecomesOptionalStandardField()
    {
        QVERIFY(!newqso::defaultVisibleFields().contains(QStringLiteral("IOTA")));
        QCOMPARE(newqso::normalizeVisibleFields({QStringLiteral("iota")}), QStringList{"IOTA"});

        const QString oldJson = QStringLiteral(R"([{"name":"IOTA","label":"Island"},{"name":"RDA","label":"District"}])");
        bool migratedIota = false;
        const auto remaining = newqso::decodeCustomFields(oldJson, &migratedIota);
        QVERIFY(migratedIota);
        const QVariantList expected{QVariantMap{{"name", "RDA"}, {"label", "District"}}};
        QCOMPARE(remaining, expected);
        QCOMPARE(newqso::decodeCustomFields(newqso::encodeCustomFields(remaining), &migratedIota), expected);
        QVERIFY(!migratedIota);
    }

    void unsafeAndDuplicateNamesAreRejected()
    {
        auto check = newqso::validateCustomFields(
            {QVariantMap{{QStringLiteral("name"), QStringLiteral("bad field")}}});
        QCOMPARE(check.error, newqso::CustomFieldError::InvalidName);

        check = newqso::validateCustomFields(
            {QVariantMap{{QStringLiteral("name"), QStringLiteral("CALL")}}});
        QCOMPARE(check.error, newqso::CustomFieldError::ProtectedField);

        check = newqso::validateCustomFields(
            {QVariantMap{{QStringLiteral("name"), QStringLiteral("STATE")}}});
        QCOMPARE(check.error, newqso::CustomFieldError::StandardField);

        check = newqso::validateCustomFields(
            {QVariantMap{{QStringLiteral("name"), QStringLiteral("RDA")}},
             QVariantMap{{QStringLiteral("name"), QStringLiteral("rda")}}});
        QCOMPARE(check.error, newqso::CustomFieldError::Duplicate);
    }

    void arbitraryAdifFieldSurvivesDatabaseAndExport()
    {
        LogDatabase db;
        QVERIFY(db.open(QStringLiteral(":memory:")));
        AdifRecord record{{"CALL", "4O4A"}, {"QSO_DATE", "20261022"}, {"TIME_ON", "120000"},
                          {"BAND", "20m"}, {"MODE", "CW"}, {"RDA", "MO-01"}};
        const InsertResult inserted = db.insertQso(record, QStringLiteral("manual"), {}, true);
        QCOMPARE(inserted.status, InsertResult::Status::Inserted);

        const auto stored = db.record(inserted.id);
        QVERIFY(stored);
        QCOMPARE(stored->value(QStringLiteral("RDA")), QStringLiteral("MO-01"));
        QVERIFY(db.exportAdif(QList<qint64>{inserted.id}).contains("<rda:5>MO-01"));
    }

    void customFieldsSurviveEditExportAndImport()
    {
        LogDatabase source; QVERIFY(source.open(":memory:"));
        const QString value=QString::fromUtf8("Antenna José <north> & south");
        AdifRecord input{{"CALL","K1ABC"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},
                         {"BAND","20m"},{"MODE","CW"},{"APP_MY_ANTENNA",value}};
        const auto id=source.insertQso(input,"manual",{},true).id; QVERIFY(id>0);
        auto edited=*source.record(id); edited.set("COMMENT","Edited");
        QCOMPARE(source.updateQso(id,edited).status,InsertResult::Status::Inserted);
        QCOMPARE(source.record(id)->value("APP_MY_ANTENNA"),value);
        const auto exported=source.exportAdif(QList<qint64>{id});
        LogDatabase target; QVERIFY(target.open(":memory:"));
        const auto imported=target.importAdif(exported); QCOMPARE(imported.inserted,1);
        QCOMPARE(target.record(1)->value("APP_MY_ANTENNA"),value);
        QCOMPARE(target.record(1)->value("COMMENT"),QString("Edited"));
        edited=*source.record(id); edited.set("APP_MY_ANTENNA", "");
        QCOMPARE(source.updateQso(id,edited).status,InsertResult::Status::Inserted);
        QVERIFY(source.record(id)->value("APP_MY_ANTENNA").isEmpty());
        QCOMPARE(target.record(1)->value("APP_MY_ANTENNA"),value);
        LogDatabase cleared; QVERIFY(cleared.open(":memory:"));
        QCOMPARE(cleared.importAdif(source.exportAdif(QList<qint64>{id})).inserted,1);
        QVERIFY(cleared.record(1)->value("APP_MY_ANTENNA").isEmpty());
        QCOMPARE(cleared.record(1)->value("COMMENT"),QString("Edited"));
    }

    void derivedTraceSurvivesAdifMigrationAndDetectsChange()
    {
        const QVariantList defs{QVariantMap{{"name","APP_A"},{"type","number"}},QVariantMap{{"name","APP_B"},{"type","number"},{"formula","{APP_A} * 2"}}};
        const auto checked=newqso::validateCustomFields(defs); QVERIFY(checked.ok()); QVariantMap values{{"APP_A","5"}};
        const auto computed=newqso::computeDerivedValues(checked.fields,values,QLocale::c()); QVERIFY(computed.error.isEmpty());
        for (auto it=computed.values.cbegin();it!=computed.values.cend();++it) values.insert(it.key(),it.value());
        values.insert("APP_DECOLOG_DERIVED_V1",newqso::makeDerivedTrace(checked.fields,values,computed.values,QLocale::c()));
        LogDatabase source,target; QVERIFY(source.open(":memory:")); QVERIFY(target.open(":memory:"));
        AdifRecord input{{"CALL","K1ABC"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
        for (auto it=values.cbegin();it!=values.cend();++it) input.set(it.key(),it.value().toString());
        const auto id=source.insertQso(input,"fixture",{},true).id; QVERIFY(id>0);
        QCOMPARE(target.importAdif(source.exportAdif(QList<qint64>{id})).inserted,1);
        auto stored=target.record(1); QVERIFY(stored); QVariantMap restored;
        for (const auto& key : {"APP_A","APP_B","APP_DECOLOG_DERIVED_V1"}) restored.insert(key,stored->value(key));
        QCOMPARE(restored.value("APP_DECOLOG_DERIVED_V1"),values.value("APP_DECOLOG_DERIVED_V1"));
        QCOMPARE(newqso::inspectDerivedTrace(restored).value("state").toString(),QString("matches"));
        stored->set("APP_A","6"); QCOMPARE(target.updateQso(1,*stored).status,InsertResult::Status::Inserted);
        restored["APP_A"]=target.record(1)->value("APP_A");
        QCOMPARE(newqso::inspectDerivedTrace(restored).value("state").toString(),QString("stale"));
        QCOMPARE(source.record(id)->value("APP_A"),QString("5"));
    }
    void importedUnsupportedDerivedTraceIsPreservedButNotRecalculated()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const QString unknown=QStringLiteral("{\"version\":99,\"fields\":{\"APP_B\":{\"result\":\"10\"}}}");
        AdifRecord input{{"CALL","K1ABC"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},
                         {"APP_A","5"},{"APP_B","10"},{"APP_DECOLOG_DERIVED_V1",unknown}};
        LogDatabase source; QVERIFY(source.open(":memory:")); const auto id=source.insertQso(input,"fixture",{},true).id; QVERIFY(id>0);
        QCOMPARE(db.importAdif(source.exportAdif(QList<qint64>{id})).inserted,1);
        const auto row=db.record(1); QVERIFY(row); QCOMPARE(row->value("APP_DECOLOG_DERIVED_V1"),unknown); QCOMPARE(row->value("APP_B"),QString("10"));
        QVariantMap values{{"APP_A",row->value("APP_A")},{"APP_B",row->value("APP_B")},{"APP_DECOLOG_DERIVED_V1",row->value("APP_DECOLOG_DERIVED_V1")}};
        QCOMPARE(newqso::inspectDerivedTrace(values).value("state").toString(),QString("unknown"));
        QVERIFY(newqso::previewDerivedRecalculation(values).contains("error"));
        values.remove("APP_DECOLOG_DERIVED_V1"); QCOMPARE(newqso::inspectDerivedTrace(values).value("state").toString(),QString("none"));
        QCOMPARE(db.record(1)->value("APP_DECOLOG_DERIVED_V1"),unknown); QCOMPARE(db.record(1)->value("APP_B"),QString("10"));
    }
    void customFieldEditRejectsStaleRevisionAcrossConnections()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase first, second;
        const QString path=dir.filePath("shared.sqlite"); QVERIFY(first.open(path));
        const auto id=first.insertQso({{"CALL","K1ABC"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},
            {"BAND","20m"},{"MODE","CW"},{"APP_MY_ANTENNA","Dipole"}},"fixture",{},true).id;
        QVERIFY(id>0); QVERIFY(second.open(path));
        auto stale=*first.record(id); const auto old=*first.meta(id);
        auto fresh=*second.record(id); const auto current=*second.meta(id);
        fresh.set("APP_MY_ANTENNA","Yagi");
        QCOMPARE(second.updateQsoGuarded(id,fresh,-1,current.uuid,current.revision,{"APP_MY_ANTENNA"}).status,InsertResult::Status::Inserted);
        stale.set("COMMENT","stale edit");
        const auto rejected=first.updateQsoGuarded(id,stale,-1,old.uuid,old.revision,{"COMMENT"});
        QVERIFY(rejected.status!=InsertResult::Status::Inserted);
        QCOMPARE(first.record(id)->value("APP_MY_ANTENNA"),QString("Yagi"));
        QVERIFY(first.record(id)->value("COMMENT").isEmpty());
        fresh=*first.record(id); const auto revised=*first.meta(id); fresh.set("COMMENT","reviewed edit");
        QCOMPARE(first.updateQsoGuarded(id,fresh,-1,revised.uuid,revised.revision,{"COMMENT"}).status,InsertResult::Status::Inserted);
        QCOMPARE(second.record(id)->value("APP_MY_ANTENNA"),QString("Yagi"));
        QCOMPARE(second.record(id)->value("COMMENT"),QString("reviewed edit"));
    }
    void typedDefinitionsAndValuesKeepOriginalAdifText()
    {
        const QVariantList fields{QVariantMap{{"name","APP_TEST_NUMBER"},{"label","Power"},{"type","number"},{"unit","W"}},
                                  QVariantMap{{"name","APP_TEST_DATE"},{"type","date"}},
                                  QVariantMap{{"name","APP_TEST_BOOL"},{"type","boolean"}},
                                  QVariantMap{{"name","APP_TEST_LIST"},{"type","list"},{"choices",QStringList{"A","B"}}}};
        const auto result=newqso::validateCustomFields(fields); QVERIFY(result.ok());
        QCOMPARE(newqso::decodeCustomFields(newqso::encodeCustomFields(fields)),result.fields);
        QVERIFY(newqso::validateCustomValue(result.fields[0].toMap(),"12,5",QLocale(QLocale::Italian)).isEmpty());
        QVERIFY(!newqso::validateCustomValue(result.fields[0].toMap(),"12x",QLocale::c()).isEmpty());
        QVERIFY(!newqso::validateCustomValue(result.fields[1].toMap(),"2026-02-30",QLocale::c()).isEmpty());
        QVERIFY(newqso::validateCustomValue(result.fields[1].toMap(),"2026-02-28",QLocale::c()).isEmpty());
        QVERIFY(newqso::validateCustomValue(result.fields[2].toMap(),"Y",QLocale::c()).isEmpty());
        QVERIFY(!newqso::validateCustomValue(result.fields[2].toMap(),"maybe",QLocale::c()).isEmpty());
        QVERIFY(newqso::validateCustomValue(result.fields[3].toMap(),"A",QLocale::c()).isEmpty());
        QVERIFY(!newqso::validateCustomValue(result.fields[3].toMap(),"C",QLocale::c()).isEmpty());
        QVERIFY(newqso::validateCustomValue(result.fields[1].toMap(),"",QLocale::c()).isEmpty());
        QVERIFY(!newqso::validateCustomFields({QVariantMap{{"name","APP_TEST"},{"type","script"}}}).ok());
        QVERIFY(!newqso::validateCustomFields({QVariantMap{{"name","APP_TEST"},{"type","list"},{"choices",QStringList{"A","A"}}}}).ok());
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const auto qso=db.insertQso(AdifRecord{{"CALL","K1NUM"},{"QSO_DATE","20260101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"APP_TEST_NUMBER","12,5"}},"manual",{},true);
        QVERIFY(qso.id>0); const QString adif=db.exportAdif(QList<qint64>{qso.id}); QVERIFY(adif.contains("<app_test_number:4>12,5"));
        LogDatabase imported; QVERIFY(imported.open(":memory:")); QCOMPARE(imported.importAdif(adif.toUtf8()).inserted,1);
        QVERIFY(imported.record(1)); QCOMPARE(imported.record(1)->value("APP_TEST_NUMBER"),QString("12,5"));
    }
    void conditionalRequirementsAreValidatedForMissingFields()
    {
        QVariantList defs{QVariantMap{{"name","APP_OPERATOR"},{"type","list"},{"choices",QStringList{"SOLO","TEAM"}}},
                          QVariantMap{{"name","APP_TEAM"},{"requiredIf",QVariantMap{{"field","app_operator"},{"equals","TEAM"}}}}};
        const auto checked=newqso::validateCustomFields(defs); QVERIFY(checked.ok());
        QCOMPARE(newqso::decodeCustomFields(newqso::encodeCustomFields(defs)),checked.fields);
        QVERIFY(newqso::validateCustomValues(checked.fields,{{"APP_OPERATOR","SOLO"}},QLocale::c()).isEmpty());
        QVERIFY(!newqso::validateCustomValues(checked.fields,{{"APP_OPERATOR","TEAM"}},QLocale::c()).isEmpty());
        QVERIFY(newqso::validateCustomValues(checked.fields,{{"app_operator","TEAM"},{"APP_TEAM","Club"}},QLocale::c()).isEmpty());
        QVERIFY(newqso::validateCustomValues(checked.fields,{},QLocale::c()).isEmpty());
        defs[1]=QVariantMap{{"name","APP_TEAM"},{"requiredIf",QVariantMap{{"field","APP_UNKNOWN"},{"equals","TEAM"}}}};
        QVERIFY(!newqso::validateCustomFields(defs).ok());
        defs[1]=QVariantMap{{"name","APP_TEAM"},{"requiredIf",QVariantMap{{"field","APP_TEAM"},{"equals","X"}}}};
        QVERIFY(!newqso::validateCustomFields(defs).ok());
    }
    void derivedNumericFieldsAreDeterministicAndRejectCycles()
    {
        QVariantList defs{QVariantMap{{"name","APP_A"},{"type","number"}},QVariantMap{{"name","APP_B"},{"type","number"}},
            QVariantMap{{"name","APP_TOTAL"},{"type","number"},{"formula","({APP_A} + {APP_B}) * 2"}},
            QVariantMap{{"name","APP_RESULT"},{"type","number"},{"formula","{APP_TOTAL} / 4"}}};
        const auto checked=newqso::validateCustomFields(defs); QVERIFY(checked.ok());
        QCOMPARE(newqso::decodeCustomFields(newqso::encodeCustomFields(defs)),checked.fields);
        const auto result=newqso::computeDerivedValues(checked.fields,{{"APP_A","1,5"},{"APP_B","2,5"}},QLocale(QLocale::Italian));
        QVERIFY2(result.error.isEmpty(),qPrintable(result.error)); QCOMPARE(result.values.value("APP_TOTAL").toString(),QString("8")); QCOMPARE(result.values.value("APP_RESULT").toString(),QString("2"));
        const auto missing=newqso::computeDerivedValues(checked.fields,{{"APP_A","1"}},QLocale::c()); QVERIFY(missing.error.isEmpty()); QVERIFY(!missing.values.contains("APP_TOTAL"));
        QVERIFY(!newqso::computeDerivedValues(checked.fields,{{"APP_A","1"},{"APP_B","2"},{"APP_TOTAL","999"}},QLocale::c()).error.isEmpty());
        defs[2]=QVariantMap{{"name","APP_TOTAL"},{"type","number"},{"formula","{APP_RESULT}+1"}}; QVERIFY(!newqso::validateCustomFields(defs).ok());
        defs[2]=QVariantMap{{"name","APP_TOTAL"},{"type","number"},{"formula","system(1)"}}; QVERIFY(!newqso::validateCustomFields(defs).ok());
        defs[2]=QVariantMap{{"name","APP_TOTAL"},{"type","number"},{"formula","{APP_A}/0"}}; const auto divide=newqso::validateCustomFields(defs); QVERIFY(divide.ok());
        QVERIFY(!newqso::computeDerivedValues(divide.fields,{{"APP_A","1"}},QLocale::c()).error.isEmpty());
        const QVariantList fractions{QVariantMap{{"name","APP_A"},{"type","number"}},QVariantMap{{"name","APP_OUT"},{"type","number"},{"formula","-({APP_A} + 1.5) / 4"}}};
        const auto fractionDefs=newqso::validateCustomFields(fractions); QVERIFY(fractionDefs.ok());
        const auto fraction=newqso::computeDerivedValues(fractionDefs.fields,{{"APP_A","1,5"}},QLocale(QLocale::Italian)); QVERIFY(fraction.error.isEmpty()); QCOMPARE(fraction.values.value("APP_OUT").toString(),QString("-0.75"));
        QVariantMap combined{{"APP_A","1,5"}}; combined.insert("APP_OUT",fraction.values.value("APP_OUT")); QVERIFY(newqso::validateCustomValues(fractionDefs.fields,combined,QLocale(QLocale::Italian)).isEmpty());
        const QVariantList unknown{QVariantMap{{"name","APP_OUT"},{"type","number"},{"formula","{CALL}+1"}}}; QVERIFY(!newqso::validateCustomFields(unknown).ok());
        const QVariantList tooDeep{QVariantMap{{"name","APP_OUT"},{"type","number"},{"formula",QString(40,'(')+"1"+QString(40,')')}}}; QVERIFY(!newqso::validateCustomFields(tooDeep).ok());
        const QVariantList required{QVariantMap{{"name","APP_A"},{"type","number"}},QVariantMap{{"name","APP_SWITCH"},{"type","text"}},
            QVariantMap{{"name","APP_OUT"},{"type","number"},{"formula","{APP_A}*2"},{"requiredIf",QVariantMap{{"field","APP_SWITCH"},{"equals","Y"}}}}};
        const auto requiredDefs=newqso::validateCustomFields(required); QVERIFY(requiredDefs.ok());
        const auto noInput=newqso::computeDerivedValues(requiredDefs.fields,{{"APP_SWITCH","Y"}},QLocale::c()); QVERIFY(noInput.error.isEmpty()); QVERIFY(noInput.values.isEmpty());
        QVERIFY(!newqso::validateCustomValues(requiredDefs.fields,{{"APP_SWITCH","Y"}},QLocale::c()).isEmpty());
    }
    void derivedProvenanceDetectsChangedInputsAndTransitiveResults()
    {
        const QVariantList defs{QVariantMap{{"name","APP_A"},{"type","number"}},
            QVariantMap{{"name","APP_B"},{"type","number"},{"formula","{APP_A} * 2"}},
            QVariantMap{{"name","APP_C"},{"type","number"},{"formula","{APP_B} + 1"}}};
        const auto checked=newqso::validateCustomFields(defs); QVERIFY(checked.ok()); QVariantMap values{{"APP_A","5"}};
        const auto computed=newqso::computeDerivedValues(checked.fields,values,QLocale::c()); QVERIFY(computed.error.isEmpty());
        for (auto it=computed.values.cbegin();it!=computed.values.cend();++it) values.insert(it.key(),it.value());
        values.insert("APP_DECOLOG_DERIVED_V1",newqso::makeDerivedTrace(checked.fields,values,computed.values,QLocale::c()));
        auto status=newqso::inspectDerivedTrace(values); QCOMPARE(status.value("state").toString(),QString("matches"));
        values.insert("APP_UNRELATED","hello"); QCOMPARE(newqso::inspectDerivedTrace(values).value("state").toString(),QString("matches"));
        values.insert("APP_A","6"); status=newqso::inspectDerivedTrace(values); QCOMPARE(status.value("state").toString(),QString("stale"));
        const auto affected=status.value("affected").toStringList(); QVERIFY(affected.contains("APP_B") && affected.contains("APP_C"));
        values.insert("APP_A","5"); values.insert("APP_B","999"); QCOMPARE(newqso::inspectDerivedTrace(values).value("state").toString(),QString("stale"));
        auto trace=QJsonDocument::fromJson(values.value("APP_DECOLOG_DERIVED_V1").toString().toUtf8()).object();
        auto fields=trace.value("fields").toObject(), entry=fields.value("APP_B").toObject(); entry.insert("inputs",QJsonObject{}); fields.insert("APP_B",entry); trace.insert("fields",fields);
        values.insert("APP_DECOLOG_DERIVED_V1",QString::fromUtf8(QJsonDocument(trace).toJson(QJsonDocument::Compact))); QCOMPARE(newqso::inspectDerivedTrace(values).value("state").toString(),QString("unknown"));
        entry.insert("expression","{APP_B}"); entry.insert("inputs",QJsonObject{{"APP_B","10"}}); fields.insert("APP_B",entry); trace.insert("fields",fields);
        values.insert("APP_DECOLOG_DERIVED_V1",QString::fromUtf8(QJsonDocument(trace).toJson(QJsonDocument::Compact))); QCOMPARE(newqso::inspectDerivedTrace(values).value("state").toString(),QString("unknown"));
        values.insert("APP_DECOLOG_DERIVED_V1",R"({"version":1,"fields":{}})"); QCOMPARE(newqso::inspectDerivedTrace(values).value("state").toString(),QString("unknown"));
        values.insert("APP_DECOLOG_DERIVED_V1","not json"); QCOMPARE(newqso::inspectDerivedTrace(values).value("state").toString(),QString("unknown"));
        values.remove("APP_DECOLOG_DERIVED_V1"); QCOMPARE(newqso::inspectDerivedTrace(values).value("state").toString(),QString("none"));
    }
    void forgedMatchingTraceDoesNotHideIncorrectResult()
    {
        const QVariantList defs{QVariantMap{{"name","APP_A"},{"type","number"}},
            QVariantMap{{"name","APP_B"},{"type","number"},{"formula","{APP_A} * 2"}}};
        QVariantMap values{{"APP_A","5"}}; const auto computed=newqso::computeDerivedValues(defs,values,QLocale::c());
        QVERIFY(computed.error.isEmpty()); values.insert("APP_B",computed.values.value("APP_B"));
        auto trace=QJsonDocument::fromJson(newqso::makeDerivedTrace(defs,values,computed.values,QLocale::c()).toUtf8()).object();
        auto fields=trace.value("fields").toObject(); auto field=fields.value("APP_B").toObject();
        field.insert("result","11"); fields.insert("APP_B",field); trace.insert("fields",fields);
        values.insert("APP_B","11"); values.insert("APP_DECOLOG_DERIVED_V1",QString::fromUtf8(QJsonDocument(trace).toJson(QJsonDocument::Compact)));
        const auto status=newqso::inspectDerivedTrace(values); QCOMPARE(status.value("state").toString(),QString("stale"));
        QCOMPARE(status.value("affected").toStringList(),QStringList{"APP_B"});
        const auto preview=newqso::previewDerivedRecalculation(values); QVERIFY(preview.value("error").toString().isEmpty());
        QCOMPARE(preview.value("values").toMap().value("APP_B").toString(),QString("10"));
        QCOMPARE(values.value("APP_B").toString(),QString("11"));
    }

    void explicitDerivedRecalculationUsesRecordedFormulaAndLocale()
    {
        const QVariantList defs{QVariantMap{{"name","APP_A"},{"type","number"}},QVariantMap{{"name","APP_B"},{"type","number"},{"formula","{APP_A} * 2"}},
                                QVariantMap{{"name","APP_C"},{"type","number"},{"formula","{APP_B} + 1"}}};
        QVariantMap values{{"APP_A","1,5"}}; const QLocale italian(QLocale::Italian,QLocale::Italy);
        const auto computed=newqso::computeDerivedValues(defs,values,italian); QVERIFY(computed.error.isEmpty());
        for (auto it=computed.values.cbegin();it!=computed.values.cend();++it) values.insert(it.key(),it.value());
        values.insert("APP_DECOLOG_DERIVED_V1",newqso::makeDerivedTrace(defs,values,computed.values,italian));
        values.insert("APP_A","2,5"); const auto preview=newqso::previewDerivedRecalculation(values);
        QVERIFY2(preview.value("error").toString().isEmpty(),qPrintable(preview.value("error").toString()));
        const auto updates=preview.value("values").toMap(); QCOMPARE(updates.value("APP_B").toString(),QString("5")); QCOMPARE(updates.value("APP_C").toString(),QString("6"));
        QCOMPARE(values.value("APP_B").toString(),QString("3")); QCOMPARE(preview.value("inputLocale").toString(),italian.name());
        for (auto it=updates.cbegin();it!=updates.cend();++it) values.insert(it.key(),it.value()); values.insert("APP_DECOLOG_DERIVED_V1",preview.value("trace"));
        QCOMPARE(newqso::inspectDerivedTrace(values).value("state").toString(),QString("matches"));
        values.remove("APP_A"); QVERIFY(!newqso::previewDerivedRecalculation(values).value("error").toString().isEmpty());
        values.insert("APP_DECOLOG_DERIVED_V1",R"({"version":1,"fields":{}})"); QVERIFY(!newqso::previewDerivedRecalculation(values).value("error").toString().isEmpty());
        const QVariantList division{QVariantMap{{"name","APP_A"},{"type","number"}},QVariantMap{{"name","APP_D"},{"type","number"}},
                                    QVariantMap{{"name","APP_Q"},{"type","number"},{"formula","{APP_A}/{APP_D}"}}};
        QVariantMap divideValues{{"APP_A","4"},{"APP_D","2"}}; const auto initial=newqso::computeDerivedValues(division,divideValues,QLocale::c()); QVERIFY(initial.error.isEmpty());
        for (auto it=initial.values.cbegin();it!=initial.values.cend();++it) divideValues.insert(it.key(),it.value());
        divideValues.insert("APP_DECOLOG_DERIVED_V1",newqso::makeDerivedTrace(division,divideValues,initial.values,QLocale::c()));
        divideValues.insert("APP_D","0"); QVERIFY(newqso::previewDerivedRecalculation(divideValues).value("error").toString().contains("Division by zero"));
        auto invalidLocale=QJsonDocument::fromJson(divideValues.value("APP_DECOLOG_DERIVED_V1").toString().toUtf8()).object(); invalidLocale.insert("inputLocale","zz_ZZ");
        divideValues.insert("APP_DECOLOG_DERIVED_V1",QString::fromUtf8(QJsonDocument(invalidLocale).toJson(QJsonDocument::Compact)));
        QVERIFY(newqso::previewDerivedRecalculation(divideValues).value("error").toString().contains("locale"));
    }
};

QTEST_GUILESS_MAIN(TestNewQsoFields)
#include "tst_newqsofields.moc"
