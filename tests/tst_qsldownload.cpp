// Le conferme di eQSL e di QRZ Logbook: le risposte dei due servizi lette
// bene, i QSO confermati segnati nel log, e lo scarico vero e proprio contro
// server finti (le pagine di QRZ una dopo l'altra, la password mai negli errori).
#include "core/LogDatabase.h"
#include "core/Awards.h"
#include "core/QslDownload.h"
#include "core/Lotw.h"

#include <QSignalSpy>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QUrlQuery>
#include <QTranslator>
#include <QElapsedTimer>

using namespace decolog::core;

namespace {

// La pagina che eQSL risponde quando il file e' pronto: il link e' relativo.
const QByteArray kEqslPage = "<HTML><HEAD><TITLE>eQSL.cc DownloadInBox</TITLE></HEAD><BODY>\n"
                             "<H2>Your ADIF log file has been built</H2>\n"
                             "<LI><A HREF=\"../downloadedfiles/iu8lmc7f3a.adi\">.ADI file</A>\n"
                             "</BODY></HTML>";

const QByteArray kEqslAdif = "eQSL.cc DownloadInBox\n"
                             "<PROGRAMID:21>eQSL.cc DownloadInBox\n<ADIF_Ver:1>1\n<EOH>\n"
                             "<CALL:5>K1ABC<QSO_DATE:8>20260910<TIME_ON:4>1205<BAND:3>20M<MODE:4>MFSK"
                             "<SUBMODE:3>FT4<RST_SENT:3>-05<QSL_SENT:1>Y<QSL_SENT_VIA:1>E"
                             "<GRIDSQUARE:6>FN42AB<EQSL_QSLRDATE:8>20260915<EOR>\n"
                             // Una segnalazione d'ascolto: non e' un QSO.
                             "<CALL:5>K1ABC<QSO_DATE:8>20260910<TIME_ON:4>1205<BAND:3>20M<MODE:3>FT8"
                             "<APP_EQSL_SWL:1>Y<EOR>\n"
                             "<CALL:5>JA1XX<QSO_DATE:8>20260911<TIME_ON:4>0715<BAND:3>40M<MODE:3>FT8<EOR>\n"
                             // Non mandata: non e' una conferma.
                             "<CALL:5>W1AW<QSO_DATE:8>20260911<TIME_ON:4>0800<BAND:3>40M<MODE:3>FT8"
                             "<QSL_SENT:1>N<EOR>\n";

// Un QSO del logbook di QRZ, come lo manda l'API: l'ADIF scritto con &lt; e &gt;.
QByteArray qrzRecord(qint64 logId, const QByteArray& call, const QByteArray& status)
{
    auto field = [](const QByteArray& name, const QByteArray& value) {
        return "&lt;" + name + ":" + QByteArray::number(value.size()) + "&gt;" + value;
    };
    return field("app_qrzlog_logid", QByteArray::number(logId)) + field("call", call) + field("band", "20m")
           + field("mode", "FT8") + field("qso_date", "20260910") + field("time_on", "1203")
           + field("app_qrzlog_status", status) + field("app_qrzlog_qsldate", "20260920")
           + field("gridsquare", "FN42") + "&lt;eor&gt;\n";
}

// Un server HTTP finto: risponde secondo il percorso, e tiene le richieste
// (con il corpo delle POST, che puo' arrivare in un secondo pezzo).
class FakeServer : public QTcpServer {
public:
    struct Request {
        QByteArray method;
        QByteArray path;
        QUrlQuery query;
        QUrlQuery form;
    };
    QList<Request> requests;
    std::function<QByteArray(const Request&)> answer;
    int status{200};

    FakeServer()
    {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket* s = nextPendingConnection()) {
                auto buffer = std::make_shared<QByteArray>();
                connect(s, &QTcpSocket::readyRead, s, [this, s, buffer] {
                    *buffer += s->readAll();
                    const qsizetype end = buffer->indexOf("\r\n\r\n");
                    if (end < 0)
                        return;
                    const QByteArray head = buffer->left(end);
                    qsizetype length = 0;
                    for (const QByteArray& line : head.split('\n')) {
                        if (line.toLower().startsWith("content-length:"))
                            length = line.mid(15).trimmed().toLongLong();
                    }
                    if (buffer->size() < end + 4 + length)
                        return;
                    const QList<QByteArray> first = head.left(head.indexOf("\r\n")).split(' ');
                    const QUrl url(QString::fromLatin1(first.value(1)));
                    Request r{first.value(0), url.path().toLatin1(), QUrlQuery(url),
                              QUrlQuery(QString::fromUtf8(buffer->mid(end + 4, length)))};
                    requests << r;
                    const QByteArray body = answer ? answer(r) : QByteArray();
                    s->write("HTTP/1.1 " + QByteArray::number(status) + (status == 200 ? " OK" : " Error")
                             + "\r\nContent-Type: text/html\r\nConnection: close\r\nContent-Length: "
                             + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                    s->disconnectFromHost();
                });
                connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });
        listen(QHostAddress::LocalHost);
    }
    QUrl url(const char* path) const
    {
        return QUrl(QStringLiteral("http://127.0.0.1:%1%2").arg(serverPort()).arg(QLatin1String(path)));
    }
};

AdifRecord qso(const char* call, const char* band, const char* mode, const char* submode, const char* date,
               const char* time)
{
    return AdifRecord{{"CALL", call}, {"BAND", band}, {"MODE", mode}, {"SUBMODE", submode},
                      {"QSO_DATE", date}, {"TIME_ON", time}};
}

} // namespace

class TestQslDownload : public QObject {
    Q_OBJECT

private slots:
    void realSatelliteConfirmationReceiveFrequencyOptIn()
    {
        const QString path=qEnvironmentVariable("DECODXLOG_QSL_SAT_ADIF");
        if (path.isEmpty()) QSKIP("explicit satellite ADIF source required");
        QFile source(path); QVERIFY(source.open(QIODevice::ReadOnly)); const QByteArray bytes=source.readAll(); source.close();
        const auto records=adif::parse(bytes).records; QVERIFY(!records.isEmpty());
        LogDatabase db; QVERIFY(db.open(":memory:")); const auto imported=db.importAdif(bytes,"fixture"); QVERIFY(imported.inserted>0);
        int checked=0;
        for (auto record:records) {
            if (record.value("PROP_MODE").trimmed().toUpper()!="SAT" || record.value("SAT_NAME").trimmed().isEmpty() ||
                record.value("LOTW_QSL_RCVD").trimmed().toUpper()!="Y") continue;
            auto bad=record; bad.set("FREQ_RX","75");
            QCOMPARE(db.applyConfirmation("lotw",bad).status,ConfirmationResult::Status::Invalid);
            record.remove("FREQ_RX"); record.remove("BAND_RX");
            const auto result=db.applyConfirmation("lotw",record);
            QVERIFY(result.status==ConfirmationResult::Status::AlreadyConfirmed || result.status==ConfirmationResult::Status::Confirmed);
            ++checked;
        }
        QVERIFY(checked>0); qInfo() << "Satellite confirmations checked" << checked;
        QVERIFY(source.open(QIODevice::ReadOnly)); QCOMPARE(source.readAll(),bytes);
    }
    void benchmarkConfirmationReceiveExtraOptIn()
    {
        if (!qEnvironmentVariableIsSet("DECODXLOG_BENCH_QSL_EXTRAS")) QSKIP("opt-in synthetic benchmark");
        for (const bool extras : {false,true}) {
            LogDatabase db; QVERIFY(db.open(":memory:")); QList<AdifRecord> incoming;
            for (int i=0;i<1000;++i) {
                AdifRecord row{{"CALL",QStringLiteral("K%1AA").arg(i)},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
                if (extras) row.set("APP_TEST_NOTE","synthetic");
                QVERIFY(db.insertQso(row,"fixture",{},true,0,false).id>0); incoming.append(row);
            }
            QElapsedTimer timer; timer.start();
            for (const auto& row:incoming) QCOMPARE(db.applyConfirmation("lotw",row).status,ConfirmationResult::Status::Confirmed);
            qInfo() << "QSL synthetic benchmark extras" << extras << "confirmations" << incoming.size() << "ms" << timer.elapsed();
        }
    }
    void lotwPreservesMorePreciseCompatibleLocators()
    {
        for (const bool alreadyConfirmed : {false, true}) {
            LogDatabase db;
            QVERIFY(db.open(":memory:"));
            auto local = qso("TO9W", "20m", "CW", "", "20261210", "170800");
            local.set("GRIDSQUARE", "FK88lc");
            local.set("MY_GRIDSQUARE", "JN66RC");
            if (alreadyConfirmed) local.set("LOTW_QSL_RCVD", "Y");
            const qint64 id = db.insertQso(local, "import").id;
            QVERIFY(id > 0);
            auto received = qso("TO9W", "20m", "CW", "", "20261210", "170800");
            received.set("GRIDSQUARE", "FK88");
            received.set("MY_GRIDSQUARE", "JN66");
            const auto outcome = db.applyConfirmation("lotw", received, 1800, {}, {}, true);
            QCOMPARE(outcome.status, alreadyConfirmed ? ConfirmationResult::Status::AlreadyConfirmed : ConfirmationResult::Status::Confirmed);
            QCOMPARE(db.record(id)->value("GRIDSQUARE").toUpper(), QString("FK88LC"));
            QCOMPARE(db.record(id)->value("MY_GRIDSQUARE").toUpper(), QString("JN66RC"));
            QSqlQuery evidence(db.connection());
            evidence.prepare("SELECT COUNT(*) FROM qso_enrichment WHERE qso_id=? AND source='lotw' AND field IN ('GRIDSQUARE','MY_GRIDSQUARE')");
            evidence.addBindValue(id);
            QVERIFY(evidence.exec()); QVERIFY(evidence.next()); QCOMPARE(evidence.value(0).toInt(), 0);
            QSqlQuery observed(db.connection());
            observed.prepare("SELECT grid FROM lotw_grid_observation WHERE qso_id=?");
            observed.addBindValue(id); QVERIFY(observed.exec()); QVERIFY(observed.next());
            QCOMPARE(observed.value(0).toString().toUpper(), QString("FK88"));
            const int revision = db.meta(id)->revision;
            QCOMPARE(db.applyConfirmation("lotw", received, 1800, {}, {}, true).status, ConfirmationResult::Status::AlreadyConfirmed);
            QCOMPARE(db.meta(id)->revision, revision);
            received.set("GRIDSQUARE", "FK89AB");
            QCOMPARE(db.applyConfirmation("lotw", received, 1800, {}, {}, true).status, ConfirmationResult::Status::AlreadyConfirmed);
            QCOMPARE(db.record(id)->value("GRIDSQUARE").toUpper(), QString("FK89AB"));
        }
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        auto local = qso("TO9W", "20m", "CW", "", "20261210", "170800");
        local.set("GRIDSQUARE", "FK88");
        const qint64 id = db.insertQso(local, "import").id;
        QVERIFY(id > 0);
        auto detailed = qso("TO9W", "20m", "CW", "", "20261210", "170800");
        detailed.set("GRIDSQUARE", "FK88LC");
        QCOMPARE(db.applyConfirmation("lotw", detailed).status, ConfirmationResult::Status::Confirmed);
        QCOMPARE(db.record(id)->value("GRIDSQUARE").toUpper(), QString("FK88LC"));
    }

    void alreadyConfirmedLotwCanFillMissingState()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        auto r = qso("7K2COL", "6m", "FT8", "", "20260722", "092900");
        r.set("DXCC", "339"); r.set("LOTW_QSL_RCVD", "Y");
        const qint64 id = db.insertQso(r, "import").id; QVERIFY(id > 0);
        auto waja = [&db] {
            for (const auto& result : AwardCalculator().compute(db, AwardFilter{}))
                if (result.id == QLatin1String("waja")) return result.confirmed();
            return -1;
        };
        QCOMPARE(waja(), 0);
        auto incoming = qso("7K2COL", "6m", "FT8", "", "20260722", "092900");
        const auto noState = db.applyConfirmation("lotw", incoming);
        QCOMPARE(noState.status, ConfirmationResult::Status::AlreadyConfirmed);
        QVERIFY(!noState.detailsUpdated);
        QVERIFY(db.record(id)->value("STATE").isEmpty());
        incoming.set("STATE", "11");
        const auto enriched = db.applyConfirmation("lotw", incoming);
        QCOMPARE(enriched.status, ConfirmationResult::Status::AlreadyConfirmed);
        QVERIFY(enriched.detailsUpdated);
        QCOMPARE(db.record(id)->value("STATE"), QString("11"));
        QCOMPARE(waja(), 1);
        const auto before = db.meta(id)->revision;
        QCOMPARE(db.applyConfirmation("lotw", incoming).status, ConfirmationResult::Status::AlreadyConfirmed);
        QCOMPARE(db.meta(id)->revision, before);
        incoming.set("STATE", "12");
        incoming.set("MY_GRIDSQUARE", "JN85OO");
        const auto corrected = db.applyConfirmation("lotw", incoming);
        QCOMPARE(corrected.status, ConfirmationResult::Status::AlreadyConfirmed);
        QVERIFY(corrected.detailsUpdated);
        QCOMPARE(db.record(id)->value("STATE"), QString("12"));
        QCOMPARE(db.record(id)->value("MY_GRIDSQUARE"), QString("JN85OO"));
        QVERIFY(db.meta(id)->revision > before);
        const auto correctedRevision = db.meta(id)->revision;
        QCOMPARE(db.applyConfirmation("lotw", incoming).status, ConfirmationResult::Status::AlreadyConfirmed);
        QCOMPARE(db.meta(id)->revision, correctedRevision);
    }

    void ambiguousCandidateSummaryIsBounded()
    {
        QList<qint64> candidates; for (qint64 id=1; id<=75; ++id) candidates << id;
        const auto details=confirmations::ambiguousCandidateSummary(candidates);
        QCOMPARE(details.value("candidateCount").toInt(),75);
        const auto ids=details.value("candidateIds").toList(); QCOMPARE(ids.size(),50);
        QCOMPARE(ids.first().toLongLong(),qint64(1)); QCOMPARE(ids.last().toLongLong(),qint64(50));
        QCOMPARE(confirmations::ambiguousCandidateSummary({}).value("candidateCount").toInt(),0);
    }
    void ambiguousSummaryCapturesCandidateIdentity()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        AdifRecord a{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","13cm"},{"MODE","CW"},
            {"PROP_MODE","SAT"},{"SAT_NAME","QO-100"},{"BAND_RX","3cm"}};
        const auto first=db.insertQso(a,"fixture",{},true,0,false); QVERIFY(first.id>0);
        auto b=a; b.set("TIME_ON","120100"); b.set("BAND_RX","6cm");
        const auto second=db.insertQso(b,"fixture",{},true,0,false); QVERIFY(second.id>0);
        a.remove("BAND_RX"); const auto match=db.applyConfirmation("lotw",a);
        QCOMPARE(match.status,ConfirmationResult::Status::Ambiguous);
        QVERIFY(!confirmations::ambiguousCandidateSummary(match.candidates).contains("candidateIdentities"));
        const auto saved=confirmations::ambiguousCandidateSummary(db,match.candidates);
        const auto restored=QJsonDocument::fromJson(QJsonDocument(QJsonObject::fromVariantMap(saved)).toJson()).object().toVariantMap();
        const auto identities=restored.value("candidateIdentities").toMap();
        for (const qint64 id : {first.id,second.id}) {
            const auto meta=db.meta(id); QVERIFY(meta.has_value());
            const auto identity=identities.value(QString::number(id)).toMap();
            QCOMPARE(identity.value("uuid").toString(),meta->uuid);
            QCOMPARE(identity.value("revision").toInt(),meta->revision);
        }
        const auto missing=confirmations::ambiguousCandidateSummary(db,{first.id,9999}).value("candidateIdentities").toMap();
        QVERIFY(missing.contains(QString::number(first.id))); QVERIFY(!missing.contains("9999"));
    }
    void cursorRequiresCompleteDatabaseSuccess()
    {
        QVERIFY(confirmations::mayAdvanceCursor(false,0));
        QVERIFY(!confirmations::mayAdvanceCursor(true,0));
        QVERIFY(!confirmations::mayAdvanceCursor(false,1));
        QVERIFY(!confirmations::mayAdvanceCursor(true,3));
        QVERIFY(confirmations::mayAdvanceLotwCursor(false,0,0,0));
        QVERIFY(!confirmations::mayAdvanceLotwCursor(false,0,1,0));
        QVERIFY(!confirmations::mayAdvanceLotwCursor(false,0,0,1));
        QVERIFY(!confirmations::mayAdvanceLotwCursor(false,1,0,0));
        QVERIFY(!confirmations::mayAdvanceLotwCursor(true,0,0,0));
        QCOMPARE(confirmations::lotwCursorAfterSync("2026-09-01 00:00:00","2026-10-01 00:00:00",true,false,0,1,0),QString("1900-01-01"));
        QCOMPARE(confirmations::lotwCursorAfterSync("2026-09-01 00:00:00","2026-10-01 00:00:00",false,false,0,1,0),QString("2026-09-01 00:00:00"));
        QCOMPARE(confirmations::lotwCursorAfterSync("2026-09-01 00:00:00","2026-10-01 00:00:00",true,true,0,1,0),QString("2026-09-01 00:00:00"));
        QCOMPARE(confirmations::lotwCursorAfterSync("2026-09-01 00:00:00","2026-10-01 00:00:00",true,false,0,0,0),QString("2026-10-01 00:00:00"));
        QCOMPARE(confirmations::lotwCursorAfterSync("2026-09-01 00:00:00","2026-10-01 00:00:00",true,false,1,0,0),QString("1900-01-01"));
        QCOMPARE(confirmations::lotwCursorAfterSync("2026-09-01 00:00:00","",true,false,0,0,0),QString("2026-09-01 00:00:00"));
        QCOMPARE(confirmations::lotwCursorAfterSync("","2026-10-01 00:00:00",false,false,0,0,1),QString(""));
    }

    void qslCursorMustNotAdvanceForUnresolvedConfirmation()
    {
        QVERIFY(!confirmations::mayAdvanceCursor(false, 0, 1, 0));
        QVERIFY(!confirmations::mayAdvanceCursor(false, 0, 0, 1));
        QVERIFY(confirmations::mayAdvanceCursor(false, 0, 0, 0));
    }

    void servicePreparationPreservesSatelliteContext()
    {
        for (const QString& service : {QStringLiteral("lotw"),QStringLiteral("eqsl"),QStringLiteral("qrz")}) {
            for (const bool withPropagation : {false,true}) {
                LogDatabase db; QVERIFY(db.open(":memory:"));
                AdifRecord ground{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
                const auto first=db.insertQso(ground,"fixture",{},true,0,false); QVERIFY(first.id>0);
                auto satellite=ground; satellite.set("TIME_ON","120100"); satellite.set("PROP_MODE","SAT"); satellite.set("SAT_NAME","AO-7");
                const auto second=db.insertQso(satellite,"fixture",{},true,0,false); QVERIFY(second.id>0);
                auto record=ground; if (withPropagation) { record.set("PROP_MODE","SAT"); record.set("SAT_NAME","AO-7"); }
                record.set("QSL_RCVD","Y"); record.set("QSL_SENT","Y"); record.set("APP_QRZLOG_STATUS","C");
                QList<AdifRecord> prepared;
                if (service==QLatin1String("lotw")) { const auto report=lotw::parseReport(QByteArray("header\n<eoh>\n")+adif::writeRecord(record).toUtf8()); QVERIFY2(report.ok,qPrintable(report.error)); prepared=report.confirmations; }
                else if (service==QLatin1String("eqsl")) { QString error; prepared=confirmations::eqslConfirmations(adif::writeRecord(record).toUtf8(),&error); QVERIFY2(error.isEmpty(),qPrintable(error)); }
                else prepared=confirmations::qrzConfirmations({record});
                QCOMPARE(prepared.size(),1);
                const auto result=db.applyConfirmation(service,prepared.first());
                QCOMPARE(result.status,withPropagation ? ConfirmationResult::Status::Confirmed : ConfirmationResult::Status::Ambiguous);
                if (withPropagation) QCOMPARE(result.id,second.id); else QVERIFY(db.qslStatus(first.id).isEmpty());
                const int ambiguous=result.status==ConfirmationResult::Status::Ambiguous ? 1 : 0;
                const int invalid=result.status==ConfirmationResult::Status::Invalid ? 1 : 0;
                if (service==QLatin1String("lotw"))
                    QCOMPARE(confirmations::lotwCursorAfterSync("2026-09-01 00:00:00","2026-10-01 00:00:00",false,false,0,ambiguous,invalid),
                             withPropagation ? QString("2026-10-01 00:00:00") : QString("2026-09-01 00:00:00"));
                else QCOMPARE(confirmations::mayAdvanceCursor(false,0,ambiguous,invalid),withPropagation);
            }
        }
    }
    void satelliteConfirmationMatchesSatelliteContact()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        AdifRecord terrestrial{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
        const auto first=db.insertQso(terrestrial,"fixture",{},true,0,false); QVERIFY(first.id>0);
        auto satellite=terrestrial; satellite.set("TIME_ON","120100"); satellite.set("PROP_MODE","SAT"); satellite.set("SAT_NAME","AO-7");
        const auto second=db.insertQso(satellite,"fixture",{},true,0,false); QVERIFY(second.id>0);
        auto incoming=satellite; incoming.set("TIME_ON","120000");
        const auto result=db.applyConfirmation("lotw",incoming);
        QCOMPARE(result.status,ConfirmationResult::Status::Confirmed); QCOMPARE(result.id,second.id);
        QVERIFY(db.qslStatus(first.id).isEmpty());
        incoming.set("SAT_NAME","FO-29"); const auto missing=db.applyConfirmation("lotw",incoming);
        QCOMPARE(missing.status,ConfirmationResult::Status::NotFound); QVERIFY(missing.message.contains("satellite",Qt::CaseInsensitive));
        incoming.remove("SAT_NAME"); QCOMPARE(db.applyConfirmation("lotw",incoming).status,ConfirmationResult::Status::Invalid);
        QVERIFY(db.qslStatus(first.id).isEmpty());
    }
    void confirmationWithoutPropagationDoesNotGuessSatellite()
    {
        for (const bool includeSatellite : {false,true}) {
            LogDatabase db; QVERIFY(db.open(":memory:"));
            AdifRecord terrestrial{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
            const auto first=db.insertQso(terrestrial,"fixture",{},true,0,false); QVERIFY(first.id>0);
            if (includeSatellite) { auto satellite=terrestrial; satellite.set("TIME_ON","120100"); satellite.set("PROP_MODE","SAT"); satellite.set("SAT_NAME","AO-7");
                QVERIFY(db.insertQso(satellite,"fixture",{},true,0,false).id>0); }
            const auto result=db.applyConfirmation("lotw",terrestrial);
            QCOMPARE(result.status,includeSatellite ? ConfirmationResult::Status::Ambiguous : ConfirmationResult::Status::Confirmed);
            if (includeSatellite) {
                QCOMPARE(result.candidates.size(),2); QVERIFY(db.qslStatus(first.id).isEmpty());
                auto explicitTerrestrial=terrestrial; explicitTerrestrial.set("PROP_MODE","TR");
                const auto resolved=db.applyConfirmation("lotw",explicitTerrestrial);
                QCOMPARE(resolved.status,ConfirmationResult::Status::Confirmed); QCOMPARE(resolved.id,first.id);
            }
        }
    }
    void satelliteConfirmationWithIncompleteLocalContextNeedsReview()
    {
        for (const int variant : {0,1,2,3}) {
            LogDatabase db; QVERIFY(db.open(":memory:"));
            AdifRecord contact{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"SAT_NAME","AO-7"}};
            if (variant!=0) contact.set("PROP_MODE","SAT");
            if (variant==1) contact.remove("SAT_NAME");
            if (variant==3) contact.set("PROP_MODE","TR");
            const auto inserted=db.insertQso(contact,"fixture",{},true,0,false); QVERIFY(inserted.id>0);
            auto incoming=contact; incoming.set("PROP_MODE","SAT"); incoming.set("SAT_NAME","AO-7");
            const auto result=db.applyConfirmation("lotw",incoming);
            QCOMPARE(result.status,variant==2 ? ConfirmationResult::Status::Confirmed : ConfirmationResult::Status::Ambiguous);
            if (variant!=2) { QVERIFY(result.candidates.contains(inserted.id)); QVERIFY(db.qslStatus(inserted.id).isEmpty()); }
        }
    }
    void contradictorySatelliteConfirmationNeedsReview()
    {
        for (const bool contradictory : {false,true}) {
            LogDatabase db; QVERIFY(db.open(":memory:"));
            AdifRecord contact{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
            const auto inserted=db.insertQso(contact,"fixture",{},true,0,false); QVERIFY(inserted.id>0);
            auto incoming=contact; incoming.set("PROP_MODE","TR"); if (contradictory) incoming.set("SAT_NAME","AO-7");
            const auto result=db.applyConfirmation("lotw",incoming);
            QCOMPARE(result.status,contradictory ? ConfirmationResult::Status::Invalid : ConfirmationResult::Status::Confirmed);
            if (contradictory) {
                QVERIFY(db.qslStatus(inserted.id).isEmpty()); incoming.remove("PROP_MODE");
                QCOMPARE(db.applyConfirmation("lotw",incoming).status,ConfirmationResult::Status::Invalid);
                QVERIFY(db.qslStatus(inserted.id).isEmpty());
            }
        }
    }
    void contradictoryLocalSatelliteContextNeedsReview()
    {
        for (const bool conflicting : {false,true}) {
            LogDatabase db; QVERIFY(db.open(":memory:"));
            AdifRecord contact{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"},{"PROP_MODE","TR"}};
            if (conflicting) contact.set("SAT_NAME","AO-7");
            const auto inserted=db.insertQso(contact,"fixture",{},true,0,false); QVERIFY(inserted.id>0);
            auto incoming=contact; incoming.remove("SAT_NAME");
            const auto result=db.applyConfirmation("lotw",incoming);
            QCOMPARE(result.status,conflicting ? ConfirmationResult::Status::Ambiguous : ConfirmationResult::Status::Confirmed);
            if (conflicting) { QVERIFY(result.candidates.contains(inserted.id)); QVERIFY(db.qslStatus(inserted.id).isEmpty()); }
        }
    }
    void missingModeReasonCanBeTranslated()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        const AdifRecord incoming{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"}};
        const auto english=db.applyConfirmation("lotw",incoming); QVERIFY(english.message.contains("mode"));
        const char* summary="  %1 records need review because required data is missing or inconsistent";
        const QString englishSummary=QCoreApplication::translate("decolog::app::DecoLogController",summary).arg(2);
        QTranslator translator;
        if (!translator.load(QCoreApplication::applicationDirPath()+QStringLiteral("/decodxlog_it.qm"))) QSKIP("Italian translation not built");
        QVERIFY(QCoreApplication::installTranslator(&translator));
        const auto italian=db.applyConfirmation("lotw",incoming);
        const QString italianSummary=QCoreApplication::translate("decolog::app::DecoLogController",summary).arg(2);
        QCoreApplication::removeTranslator(&translator);
        QVERIFY(italian.message.contains(QStringLiteral("modo"))); QVERIFY(italian.message!=english.message);
        QVERIFY(englishSummary.contains("missing or inconsistent")); QVERIFY(italianSummary.contains("mancanti o incoerenti"));
    }
    void unrecognizedFrequenciesHaveTranslatedReviewReasons()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        AdifRecord incoming{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
        incoming.set("FREQ","75"); const auto englishTx=db.applyConfirmation("lotw",incoming);
        incoming.remove("FREQ"); incoming.set("FREQ_RX","75"); const auto englishRx=db.applyConfirmation("lotw",incoming);
        QCOMPARE(englishTx.status,ConfirmationResult::Status::Invalid); QCOMPARE(englishRx.status,ConfirmationResult::Status::Invalid);
        QVERIFY(englishTx.message.contains("unrecognized frequency")); QVERIFY(englishRx.message.contains("unrecognized receive frequency"));
        QTranslator translator;
        if (!translator.load(QCoreApplication::applicationDirPath()+QStringLiteral("/decodxlog_it.qm"))) QSKIP("Italian translation not built");
        QVERIFY(QCoreApplication::installTranslator(&translator));
        const auto italianRx=db.applyConfirmation("lotw",incoming);
        incoming.remove("FREQ_RX"); incoming.set("FREQ","75"); const auto italianTx=db.applyConfirmation("lotw",incoming);
        QCoreApplication::removeTranslator(&translator);
        QVERIFY(italianTx.message.contains(QStringLiteral("frequenza non riconosciuta")));
        QVERIFY(italianRx.message.contains(QStringLiteral("frequenza di ricezione non riconosciuta")));
        QVERIFY(italianTx.message!=englishTx.message); QVERIFY(italianRx.message!=englishRx.message);
    }
    void confirmationWithoutModeDoesNotConfirmArbitraryContact()
    {
        for (const QString& service : {QStringLiteral("lotw"),QStringLiteral("eqsl"),QStringLiteral("qrz")}) {
            LogDatabase db; QVERIFY(db.open(":memory:"));
            AdifRecord contact{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
            const auto inserted=db.insertQso(contact,"fixture",{},true); QVERIFY(inserted.id>0);
            auto incoming=contact; incoming.remove("MODE");
            QCOMPARE(db.applyConfirmation(service,incoming).status,ConfirmationResult::Status::Invalid);
            QVERIFY(db.qslStatus(inserted.id).isEmpty());
            incoming.set("SUBMODE","SSB"); QCOMPARE(db.applyConfirmation(service,incoming).status,ConfirmationResult::Status::Invalid);
            incoming.remove("SUBMODE");
            incoming.set("MODE","CW"); QCOMPARE(db.applyConfirmation(service,incoming).status,ConfirmationResult::Status::Confirmed);
        }
    }
    void confirmationFrequencyMustAgreeWithBand()
    {
        for (const bool conflicting : {false,true}) {
            LogDatabase db; QVERIFY(db.open(":memory:"));
            AdifRecord contact{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
            const auto inserted=db.insertQso(contact,"fixture",{},true,0,false); QVERIFY(inserted.id>0);
            auto incoming=contact; incoming.set("FREQ",conflicting ? "7.025" : "14.025");
            const auto result=db.applyConfirmation("lotw",incoming);
            QCOMPARE(result.status,conflicting ? ConfirmationResult::Status::Invalid : ConfirmationResult::Status::Confirmed);
            if (conflicting) QVERIFY(db.qslStatus(inserted.id).isEmpty());
        }
    }
    void confirmationUnrecognizedFrequencyRequiresReview()
    {
        for (const QString& frequency : {QStringLiteral("14.025"),QStringLiteral("75.000")}) {
            LogDatabase db; QVERIFY(db.open(":memory:"));
            AdifRecord contact{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
            const auto inserted=db.insertQso(contact,"fixture",{},true,0,false); QVERIFY(inserted.id>0);
            auto incoming=contact; incoming.set("FREQ",frequency);
            const auto result=db.applyConfirmation("lotw",incoming);
            QCOMPARE(result.status,frequency=="14.025" ? ConfirmationResult::Status::Confirmed : ConfirmationResult::Status::Invalid);
            if (frequency=="75.000") QVERIFY(db.qslStatus(inserted.id).isEmpty());
        }
    }
    void confirmationFrequencyHandlesBandEdgesAndSatelliteReceiveBand()
    {
        for (const QString& frequency : {QStringLiteral("14.000"),QStringLiteral("14.350")}) {
            LogDatabase db; QVERIFY(db.open(":memory:"));
            AdifRecord contact{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
            QVERIFY(db.insertQso(contact,"fixture",{},true,0,false).id>0);
            auto incoming=contact; incoming.set("FREQ",frequency);
            QCOMPARE(db.applyConfirmation("lotw",incoming).status,ConfirmationResult::Status::Confirmed);
        }
        LogDatabase db; QVERIFY(db.open(":memory:"));
        AdifRecord satellite{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","13cm"},{"MODE","CW"},
            {"PROP_MODE","SAT"},{"SAT_NAME","QO-100"},{"BAND_RX","3cm"},{"FREQ_RX","10489.5"}};
        const auto inserted=db.insertQso(satellite,"fixture",{},true,0,false); QVERIFY(inserted.id>0);
        auto incoming=satellite; incoming.set("FREQ","2400.2");
        QCOMPARE(db.applyConfirmation("lotw",incoming).status,ConfirmationResult::Status::Confirmed);
    }
    void crossbandConfirmationUsesReceiveBand()
    {
        LogDatabase db; QVERIFY(db.open(":memory:"));
        AdifRecord a{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","13cm"},{"MODE","CW"},
            {"PROP_MODE","SAT"},{"SAT_NAME","QO-100"},{"BAND_RX","3cm"}};
        const auto first=db.insertQso(a,"fixture",{},true,0,false); QVERIFY(first.id>0);
        auto b=a; b.set("TIME_ON","120100"); b.set("BAND_RX","6cm");
        const auto second=db.insertQso(b,"fixture",{},true,0,false); QVERIFY(second.id>0);
        auto incoming=b; incoming.set("TIME_ON","120000");
        const auto result=db.applyConfirmation("lotw",incoming);
        QCOMPARE(result.status,ConfirmationResult::Status::Confirmed); QCOMPARE(result.id,second.id);
        QVERIFY(db.qslStatus(first.id).isEmpty());
    }
    void crossbandMissingReceiveBandRequiresReview()
    {
        for (const bool complete : {false,true}) {
            LogDatabase db; QVERIFY(db.open(":memory:"));
            AdifRecord contact{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","13cm"},{"MODE","CW"},
                {"PROP_MODE","SAT"},{"SAT_NAME","QO-100"}};
            if (complete) contact.set("BAND_RX","3cm");
            const auto inserted=db.insertQso(contact,"fixture",{},true,0,false); QVERIFY(inserted.id>0);
            auto incoming=contact; incoming.set("BAND_RX","3cm");
            const auto result=db.applyConfirmation("lotw",incoming);
            QCOMPARE(result.status,complete ? ConfirmationResult::Status::Confirmed : ConfirmationResult::Status::Ambiguous);
            if (!complete) { QVERIFY(result.candidates.contains(inserted.id)); QVERIFY(db.qslStatus(inserted.id).isEmpty()); }
        }
    }
    void crossbandReceiveFrequencyRequiresCoherentData()
    {
        for (const int variant : {0,1,2,3,4}) {
            LogDatabase db; QVERIFY(db.open(":memory:"));
            AdifRecord contact{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","13cm"},{"MODE","CW"},
                {"PROP_MODE","SAT"},{"SAT_NAME","QO-100"},{"BAND_RX","3cm"}};
            const auto inserted=db.insertQso(contact,"fixture",{},true,0,false); QVERIFY(inserted.id>0);
            auto incoming=contact;
            if (variant==0) incoming.set("FREQ_RX","10489.5");
            if (variant==1) { incoming.remove("BAND_RX"); incoming.set("FREQ_RX","10489.5"); }
            if (variant==2) incoming.set("FREQ_RX","2400.2");
            if (variant==3) incoming.set("FREQ_RX","bad");
            if (variant==4) incoming.set("FREQ_RX","75.000");
            const auto result=db.applyConfirmation("lotw",incoming);
            QCOMPARE(result.status,variant<2 ? ConfirmationResult::Status::Confirmed : ConfirmationResult::Status::Invalid);
            if (variant>=2) QVERIFY(db.qslStatus(inserted.id).isEmpty());
        }
    }
    void crossbandLocalReceiveFrequencyCanResolveBand()
    {
        for (const int variant : {0,1,2}) {
            LogDatabase db; QVERIFY(db.open(":memory:"));
            AdifRecord contact{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","13cm"},{"MODE","CW"},
                {"PROP_MODE","SAT"},{"SAT_NAME","QO-100"},{"FREQ_RX",variant==0 ? "10489.5" : variant==1 ? "2400.2" : "75.0"}};
            if (variant) contact.set("BAND_RX","3cm");
            const auto inserted=db.insertQso(contact,"fixture",{},true,0,false); QVERIFY(inserted.id>0);
            auto incoming=contact; incoming.set("BAND_RX","3cm"); incoming.remove("FREQ_RX");
            const auto result=db.applyConfirmation("lotw",incoming);
            QCOMPARE(result.status,variant ? ConfirmationResult::Status::Ambiguous : ConfirmationResult::Status::Confirmed);
            if (variant) { QVERIFY(result.candidates.contains(inserted.id)); QVERIFY(db.qslStatus(inserted.id).isEmpty()); }
        }
    }
    void crossbandLocalReceiveFrequencyExtraRequiresReviewIfConflicting()
    {
        for (const int variant : {0,1,2,3,4,5,6}) {
            LogDatabase db; QVERIFY(db.open(":memory:"));
            AdifRecord contact{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","13cm"},{"MODE","CW"},
                {"PROP_MODE","SAT"},{"SAT_NAME","QO-100"},{"BAND_RX","3cm"},{"FREQ_RX","10489.5"}};
            const auto inserted=db.insertQso(contact,"fixture",{},true,0,false); QVERIFY(inserted.id>0);
            const QString extra=variant==0 ? "{\"FREQ_RX\":\"10489.5\"}" : variant==1 ? "{\"FREQ_RX\":\"2400.2\"}" :
                variant==2 ? "{\"BAND_RX\":\"13cm\"}" : variant==3 ? "{\"FREQ_RX\":10489.5}" :
                variant==4 ? "{\"FREQ_RX\":\"10489.5\",\"freq_rx\":\"10489.5\"}" : variant==5 ? "{\"FREQ_RX\":" : "[]";
            QSqlQuery q(db.connection()); q.prepare("UPDATE qso SET adif_extra=? WHERE id=?");
            q.addBindValue(extra); q.addBindValue(inserted.id); QVERIFY(q.exec());
            auto incoming=contact; incoming.remove("FREQ_RX");
            const auto result=db.applyConfirmation("lotw",incoming);
            QCOMPARE(result.status,variant==0 ? ConfirmationResult::Status::Confirmed : variant>=5 ? ConfirmationResult::Status::Error : ConfirmationResult::Status::Ambiguous);
            if (variant) QVERIFY(db.qslStatus(inserted.id).isEmpty());
        }
    }
    void crossbandLocalConflictingReceiveDataNeedsReviewEvenIfIncomingBandMissing()
    {
        for (const bool conflicting : {false,true}) {
            LogDatabase db; QVERIFY(db.open(":memory:"));
            AdifRecord contact{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","13cm"},{"MODE","CW"},
                {"PROP_MODE","SAT"},{"SAT_NAME","QO-100"},{"BAND_RX","3cm"},{"FREQ_RX",conflicting ? "2400.2" : "10489.5"}};
            const auto inserted=db.insertQso(contact,"fixture",{},true,0,false); QVERIFY(inserted.id>0);
            auto incoming=contact; incoming.remove("BAND_RX"); incoming.remove("FREQ_RX");
            const auto result=db.applyConfirmation("lotw",incoming);
            QCOMPARE(result.status,conflicting ? ConfirmationResult::Status::Ambiguous : ConfirmationResult::Status::Confirmed);
            if (conflicting) QVERIFY(db.qslStatus(inserted.id).isEmpty());
        }
    }
    void crossbandMissingIncomingBandWithDifferentCandidatesRequiresReview()
    {
        for (const bool different : {false,true}) {
            LogDatabase db; QVERIFY(db.open(":memory:"));
            AdifRecord a{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","13cm"},{"MODE","CW"},
                {"PROP_MODE","SAT"},{"SAT_NAME","QO-100"},{"BAND_RX","3cm"}};
            const auto first=db.insertQso(a,"fixture",{},true,0,false); QVERIFY(first.id>0);
            auto b=a; b.set("TIME_ON","120100"); if (different) b.set("BAND_RX","6cm");
            const auto second=db.insertQso(b,"fixture",{},true,0,false); QVERIFY(second.id>0);
            auto incoming=a; incoming.remove("BAND_RX");
            const auto result=db.applyConfirmation("lotw",incoming);
            QCOMPARE(result.status,different ? ConfirmationResult::Status::Ambiguous : ConfirmationResult::Status::Confirmed);
            if (different) { QVERIFY(result.candidates.contains(first.id)); QVERIFY(result.candidates.contains(second.id)); QVERIFY(db.qslStatus(first.id).isEmpty()); QVERIFY(db.qslStatus(second.id).isEmpty()); }
            else QCOMPARE(result.id,first.id);
        }
    }
    void crossbandMissingIncomingAndCandidateReceiveBandRequiresReview()
    {
        for (const bool multiple : {false,true}) {
            LogDatabase db; QVERIFY(db.open(":memory:"));
            AdifRecord a{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","13cm"},{"MODE","CW"},
                {"PROP_MODE","SAT"},{"SAT_NAME","QO-100"}};
            const auto first=db.insertQso(a,"fixture",{},true,0,false); QVERIFY(first.id>0);
            qint64 secondId=0;
            if (multiple) { auto b=a; b.set("TIME_ON","120100"); b.set("BAND_RX","3cm"); secondId=db.insertQso(b,"fixture",{},true,0,false).id; QVERIFY(secondId>0); }
            const auto result=db.applyConfirmation("lotw",a);
            QCOMPARE(result.status,multiple ? ConfirmationResult::Status::Ambiguous : ConfirmationResult::Status::Confirmed);
            if (multiple) { QVERIFY(result.candidates.contains(first.id)); QVERIFY(result.candidates.contains(secondId)); QVERIFY(db.qslStatus(first.id).isEmpty()); QVERIFY(db.qslStatus(secondId).isEmpty()); }
            else QCOMPARE(result.id,first.id);
        }
    }
    void malformedConfirmationFrequencyRequiresReview()
    {
        for (const QString& frequency : {QString(),QStringLiteral("14.025"),QStringLiteral("bad"),QStringLiteral("nan"),QStringLiteral("-1"),QStringLiteral("0")}) {
            LogDatabase db; QVERIFY(db.open(":memory:"));
            AdifRecord contact{{"CALL","K1ABC"},{"QSO_DATE","20261101"},{"TIME_ON","1200"},{"BAND","20m"},{"MODE","CW"}};
            const auto inserted=db.insertQso(contact,"fixture",{},true,0,false); QVERIFY(inserted.id>0);
            auto incoming=contact; incoming.set("FREQ",frequency);
            const auto result=db.applyConfirmation("lotw",incoming);
            const bool valid=frequency.isEmpty() || frequency==QLatin1String("14.025");
            QCOMPARE(result.status,valid ? ConfirmationResult::Status::Confirmed : ConfirmationResult::Status::Invalid);
            if (!valid) QVERIFY(db.qslStatus(inserted.id).isEmpty());
        }
    }
    void unresolvedServiceConfirmationCanBeRetried()
    {
        const auto eqsl = confirmations::eqslConfirmations(kEqslAdif);
        const auto qrzPage = confirmations::parseQrzFetch("RESULT=OK&COUNT=1&ADIF=" + qrzRecord(101, "K1ABC", "C"));
        QVERIFY(qrzPage.ok);
        const auto qrz = confirmations::qrzConfirmations(qrzPage.records);
        QCOMPARE(eqsl.size(), 2);
        QCOMPARE(qrz.size(), 1);
        for (const QString& service : {QStringLiteral("eqsl"), QStringLiteral("qrz")}) {
            LogDatabase db;
            QVERIFY(db.open(":memory:"));
            const AdifRecord incoming = service == QLatin1String("eqsl") ? eqsl.first() : qrz.first();
            const QTime on = QTime::fromString(incoming.value("TIME_ON"), "HHmm");
            QVERIFY(on.isValid());
            AdifRecord first = incoming;
            first.set("TIME_ON", on.addSecs(-60).toString("HHmmss"));
            AdifRecord second = incoming;
            second.set("TIME_ON", on.addSecs(60).toString("HHmmss"));
            const auto one = db.insertQso(first, "fixture", {}, true, 0, false);
            const auto two = db.insertQso(second, "fixture", {}, true, 0, false);
            QVERIFY(one.id > 0 && two.id > 0);
            const auto ambiguous = db.applyConfirmation(service, incoming);
            QCOMPARE(ambiguous.status, ConfirmationResult::Status::Ambiguous);
            QVERIFY(!confirmations::mayAdvanceCursor(false, 0, 1, 0));
            QVERIFY(db.softDeleteQso(two.id));
            const auto confirmed = db.applyConfirmation(service, incoming);
            QCOMPARE(confirmed.status, ConfirmationResult::Status::Confirmed);
            QVERIFY(confirmations::mayAdvanceCursor(false, 0, 0, 0));
            QCOMPARE(db.applyConfirmation(service, incoming).status, ConfirmationResult::Status::AlreadyConfirmed);
        }
    }

    void changedLogRejectsDownloadedConfirmations()
    {
        for (const QString service : {QStringLiteral("eqsl"),QStringLiteral("qrz")}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); FakeServer server;
            server.answer = [](const FakeServer::Request& r) -> QByteArray {
                if (r.path == "/api") return "RESULT=OK&COUNT=1&ADIF=" + qrzRecord(7,"K1ABC","C");
                return r.path.endsWith(".adi") ? kEqslAdif : kEqslPage;
            };
            LogDatabase db; QVERIFY(db.open(dir.filePath("one.sqlite"))); const auto origin=db.sessionToken(); QVERIFY(origin);
            ConfirmationDownloader downloader; downloader.setEndpoints(server.url("/qslcard/DownloadInBox.cfm"),server.url("/api"));
            QSignalSpy done(&downloader,&ConfirmationDownloader::finished);
            if (service=="eqsl") downloader.downloadEqsl("fixture","fixture"); else downloader.downloadQrz("fixture");
            QVERIFY(done.wait(5000)); const auto report=done.first().first().value<confirmations::Report>(); QVERIFY2(report.ok,qPrintable(report.error));
            QVERIFY(db.matchesSessionToken(*origin)); QVERIFY(db.open(dir.filePath("two.sqlite")));
            const qint64 id=db.insertQso(qso("K1ABC","20m","FT8","","20260910","1203"),"fixture").id; QVERIFY(id>0);
            QVERIFY(!db.matchesSessionToken(*origin));
            QVERIFY(db.connection().transaction());
            QCOMPARE(db.applyConfirmation(service,report.confirmations.first()).status,ConfirmationResult::Status::Confirmed);
            QVERIFY(db.connection().rollback());
            if (db.matchesSessionToken(*origin)) db.applyConfirmation(service,report.confirmations.first());
            const QString field=service=="eqsl" ? QStringLiteral("EQSL_QSL_RCVD") : QStringLiteral("QRZCOM_QSO_UPLOAD_STATUS");
            if (service=="eqsl") QVERIFY(db.record(id)->value(field).isEmpty());
            QSqlQuery q(db.connection()); q.prepare("SELECT COUNT(*) FROM qsl_status WHERE qso_id=? AND service=? AND rcvd='Y'"); q.addBindValue(id); q.addBindValue(service);
            QVERIFY(q.exec()); QVERIFY(q.next()); QCOMPARE(q.value(0).toInt(),0);
        }
    }
    void downloadedAmbiguityIdentitySurvivesLogReopen()
    {
        for (const QString service : {QStringLiteral("eqsl"),QStringLiteral("qrz")}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); FakeServer server;
            server.answer=[](const FakeServer::Request& r) -> QByteArray {
                if (r.path=="/api") return "RESULT=OK&COUNT=1&ADIF=" + qrzRecord(7,"K1ABC","C");
                return r.path.endsWith(".adi") ? kEqslAdif : kEqslPage;
            };
            ConfirmationDownloader downloader; downloader.setEndpoints(server.url("/qslcard/DownloadInBox.cfm"),server.url("/api"));
            QSignalSpy done(&downloader,&ConfirmationDownloader::finished);
            if (service=="eqsl") downloader.downloadEqsl("fixture","fixture"); else downloader.downloadQrz("fixture");
            QVERIFY(done.wait(5000)); const auto report=done.first().first().value<confirmations::Report>(); QVERIFY2(report.ok,qPrintable(report.error));
            const auto incoming=report.confirmations.first(); const auto on=QTime::fromString(incoming.value("TIME_ON"),"HHmm"); QVERIFY(on.isValid());
            const QString path=dir.filePath("temporary.sqlite"); LogDatabase db; QVERIFY(db.open(path));
            auto first=incoming; first.set("TIME_ON",on.addSecs(-60).toString("HHmmss"));
            auto second=incoming; second.set("TIME_ON",on.addSecs(60).toString("HHmmss"));
            const auto a=db.insertQso(first,"fixture",{},true,0,false); const auto b=db.insertQso(second,"fixture",{},true,0,false); QVERIFY(a.id>0 && b.id>0);
            const auto match=db.applyConfirmation(service,incoming); QCOMPARE(match.status,ConfirmationResult::Status::Ambiguous);
            const auto summary=confirmations::ambiguousCandidateSummary(db,match.candidates);
            const auto identity=summary.value("candidateIdentities").toMap().value(QString::number(a.id)).toMap();
            QVERIFY(!identity.value("uuid").toString().isEmpty());
            db.setSetting("fixture.qsl.summary",QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(summary)).toJson(QJsonDocument::Compact)));
            db.close(); QVERIFY(db.open(path));
            const auto saved=QJsonDocument::fromJson(db.setting("fixture.qsl.summary").toUtf8()).object().toVariantMap();
            QCOMPARE(saved.value("candidateIdentities").toMap().value(QString::number(a.id)).toMap().value("uuid").toString(),db.meta(a.id)->uuid);
            QCOMPARE(saved.value("candidateIdentities").toMap().value(QString::number(a.id)).toMap().value("revision").toInt(),db.meta(a.id)->revision);
            QVERIFY(db.softDeleteQso(b.id)); QCOMPARE(db.applyConfirmation(service,incoming).status,ConfirmationResult::Status::Confirmed);
        }
    }
    void missingCredentialsNeverOpenConnection()
    {
        FakeServer server;
        ConfirmationDownloader downloader;
        downloader.setEndpoints(server.url("/eqsl"), server.url("/qrz"));
        QSignalSpy done(&downloader, &ConfirmationDownloader::finished);
        downloader.downloadQrz(QStringLiteral("  "));
        downloader.downloadEqsl(QStringLiteral("K1ABC"), QStringLiteral(" "));
        downloader.downloadEqsl(QStringLiteral(" "), QStringLiteral("secret"));
        QCOMPARE(done.size(), 3);
        QTest::qWait(100);
        QVERIFY(server.requests.isEmpty());
        QVERIFY(!downloader.busy());
    }

    void qrzAutomaticOptInAB()
    {
        FakeServer server;
        server.status = 403;
        ConfirmationDownloader downloader;
        downloader.setEndpoints(server.url("/eqsl"), server.url("/qrz"));
        QSignalSpy done(&downloader, &ConfirmationDownloader::finished);
        const QDateTime now = QDateTime::currentDateTimeUtc();
        const QString fixtureKey = QStringLiteral("ABCD-1234-EF01-5678");
        auto scheduledCheck = [&](bool qrzEnabled) {
            if (confirmations::autoDownloadDue({}, {}, now, 6, qrzEnabled))
                downloader.downloadQrz(fixtureKey);
        };

        scheduledCheck(true); // Previous schedule included QRZ whenever a key was present.
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 5000);
        QCOMPARE(server.requests.size(), 1);
        QCOMPARE(server.requests.first().form.queryItemValue("ACTION"), QStringLiteral("FETCH"));
        const auto report = done.first().first().value<confirmations::Report>();
        QVERIFY(!report.ok);
        QVERIFY(report.error.contains(QStringLiteral("HTTP 403")));
        QVERIFY(!report.error.contains(fixtureKey));

        scheduledCheck(false); // Identical local key, but QRZ not selected for automatic use.
        QTest::qWait(100);
        QCOMPARE(done.size(), 1);
        QCOMPARE(server.requests.size(), 1);
        QVERIFY(confirmations::autoDownloadDue({}, {}, now, 6)); // eQSL keeps its existing schedule.

        server.status = 200;
        server.answer = [](const FakeServer::Request&) { return QByteArray("RESULT=OK&COUNT=0&ADIF="); };
        downloader.downloadQrz(fixtureKey); // Manual FETCH does not depend on the schedule.
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 2, 5000);
        QCOMPARE(server.requests.size(), 2);
        QVERIFY(done.last().first().value<confirmations::Report>().ok);
    }

    void eqslLinkFromThePage()
    {
        const QUrl page("https://www.eqsl.cc/qslcard/DownloadInBox.cfm?UserName=X");
        QString error;
        QCOMPARE(confirmations::eqslFileLink(kEqslPage, page, &error),
                 QUrl("https://www.eqsl.cc/downloadedfiles/iu8lmc7f3a.adi"));

        const QUrl none = confirmations::eqslFileLink(
            "<html><body><b>Error: No such Username/Password found</b></body></html>", page, &error);
        QVERIFY(none.isEmpty());
        QVERIFY2(error.contains("Username/Password"), qPrintable(error));
    }

    void eqslConfirmationsSkipSwl()
    {
        const QList<AdifRecord> list = confirmations::eqslConfirmations(kEqslAdif);
        QCOMPARE(list.size(), 2);
        QCOMPARE(list.at(0).value("CALL"), QString("K1ABC"));
        QCOMPARE(list.at(0).value("QSLRDATE"), QString("20260915"));
        QCOMPARE(list.at(1).value("CALL"), QString("JA1XX"));
        QByteArray repeated = kEqslAdif;
        repeated.replace("<CALL:5>K1ABC", "<CALL:5>K1ABC<CALL:5>K1ABC");
        QString error = QStringLiteral("stale");
        QCOMPARE(confirmations::eqslConfirmations(repeated, &error).size(), 2);
        QVERIFY(error.isEmpty());
    }

    void qrzPage()
    {
        const QByteArray body = "RESULT=OK&COUNT=2&LOGIDS=101,102&ADIF=" + qrzRecord(101, "K1ABC", "C")
                                + qrzRecord(102, "W1AW", "N");
        const confirmations::QrzPage page = confirmations::parseQrzFetch(body);
        QVERIFY2(page.ok, qPrintable(page.error));
        QCOMPARE(page.count, 2);
        QCOMPARE(page.records.size(), 2);
        QCOMPARE(page.lastLogId, 102);
        const QList<AdifRecord> confirmed = confirmations::qrzConfirmations(page.records);
        QCOMPARE(confirmed.size(), 1);
        QCOMPARE(confirmed.at(0).value("CALL"), QString("K1ABC"));
        QCOMPARE(confirmed.at(0).value("QSLRDATE"), QString("20260920"));
    }
    void qrzRejectsConflictingRepeatedFields()
    {
        QByteArray record=qrzRecord(101,"K1ABC","C");
        record.replace("&lt;call:5&gt;K1ABC","&lt;call:5&gt;K1ABC&lt;call:5&gt;K1XYZ");
        const auto bad=confirmations::parseQrzFetch("RESULT=OK&COUNT=1&ADIF="+record);
        QVERIFY(!bad.ok); QVERIFY(bad.records.isEmpty()); QVERIFY(bad.error.contains("CALL"));
        record=qrzRecord(101,"K1ABC","C");
        record.replace("&lt;call:5&gt;K1ABC","&lt;call:5&gt;K1ABC&lt;call:5&gt;K1ABC");
        const auto good=confirmations::parseQrzFetch("RESULT=OK&COUNT=1&ADIF="+record);
        QVERIFY2(good.ok,qPrintable(good.error)); QCOMPARE(good.records.size(),1);
    }

    void qrzRejectsTruncatedResponse()
    {
        const QByteArray complete = qrzRecord(101, "K1ABC", "C");
        const auto truncated = confirmations::parseQrzFetch(
            "RESULT=OK&COUNT=2&ADIF=" + complete + "&lt;call:5&gt;K1");
        QVERIFY(!truncated.ok);
        QVERIFY(truncated.records.isEmpty());
        QVERIFY(!truncated.error.isEmpty());
        const auto missing = confirmations::parseQrzFetch("RESULT=OK&COUNT=1");
        QVERIFY(!missing.ok);
        const auto valid = confirmations::parseQrzFetch("RESULT=OK&COUNT=1&ADIF=" + complete);
        QVERIFY2(valid.ok, qPrintable(valid.error));
        QCOMPARE(valid.records.size(), 1);
    }

    void qrzEmptyAndErrors()
    {
        // Niente da scaricare non e' un errore.
        confirmations::QrzPage page =
            confirmations::parseQrzFetch("RESULT=FAIL&REASON=no log entries found&COUNT=0");
        QVERIFY(page.ok);
        QVERIFY(page.records.isEmpty());

        page = confirmations::parseQrzFetch("RESULT=AUTH&REASON=invalid api key 1234-ABCD&EXTENDED=");
        QVERIFY(!page.ok);
        QVERIFY2(page.error.contains("API key"), qPrintable(page.error));

        page = confirmations::parseQrzFetch("<html>502 Bad Gateway</html>");
        QVERIFY(!page.ok);
    }

    void qrzRejectsInvalidCount()
    {
        for (const QByteArray count : {QByteArray("invalid"), QByteArray("-1"), QByteArray("999999999999999999999")}) {
            const auto page = confirmations::parseQrzFetch("RESULT=OK&COUNT=" + count + "&ADIF=");
            QVERIFY(!page.ok);
            QVERIFY(!page.error.isEmpty());
        }
        const auto empty = confirmations::parseQrzFetch("RESULT=OK&COUNT=0&ADIF=");
        QVERIFY2(empty.ok, qPrintable(empty.error));
        QVERIFY(empty.records.isEmpty());
    }

    void qrzRejectsContradictoryHeaders()
    {
        for (const QByteArray body : {QByteArray("RESULT=OK&COUNT=1&COUNT=0&ADIF="),
                                      QByteArray("RESULT=FAIL&RESULT=OK&COUNT=0&ADIF=")}) {
            const auto page = confirmations::parseQrzFetch(body);
            QVERIFY(!page.ok);
            QVERIFY(!page.error.isEmpty());
        }
        const auto valid = confirmations::parseQrzFetch("RESULT=OK&COUNT=0&COUNT=0&ADIF=");
        QVERIFY2(valid.ok, qPrintable(valid.error));
    }

    void whenToDownload()
    {
        const QDateTime now(QDate(2026, 9, 28), QTime(15, 0), QTimeZone::UTC);
        const QDateTime success = now.addSecs(-5 * 3600);

        // Da quando: un giorno prima dell'ultimo scarico riuscito, o tutto.
        QCOMPARE(confirmations::downloadSince(success, false), success.addDays(-1));
        QVERIFY(!confirmations::downloadSince(success, true).isValid());
        QVERIFY(!confirmations::downloadSince({}, false).isValid());

        // Mai provato: subito. Spento: mai.
        QVERIFY(confirmations::autoDownloadDue({}, {}, now, 12));
        QVERIFY(!confirmations::autoDownloadDue({}, {}, now, 0));
        // Cinque ore fa: con 6 non ancora, con 12 no, con 4 si'.
        QVERIFY(!confirmations::autoDownloadDue(success, {}, now, 6));
        QVERIFY(confirmations::autoDownloadDue(success, {}, now, 4));
        // Un tentativo fallito un'ora fa: si aspetta il giro, anche se
        // l'ultimo riuscito e' di ieri.
        QVERIFY(!confirmations::autoDownloadDue(now.addDays(-1), now.addSecs(-3600), now, 6));
        QVERIFY(confirmations::autoDownloadDue(now.addDays(-1), now.addSecs(-7 * 3600), now, 6));
    }

    void unresolvedConfirmationStatus()
    {
        QVERIFY(!confirmations::syncHasUnresolvedRecords(0,0,0));
        QVERIFY(confirmations::syncHasUnresolvedRecords(1,0,0));
        QVERIFY(confirmations::syncHasUnresolvedRecords(0,1,0));
        QVERIFY(confirmations::syncHasUnresolvedRecords(0,0,1));
        QVERIFY(!confirmations::mayAdvanceCursor(false,0,1,0));
        QVERIFY(!confirmations::mayAdvanceCursor(false,0,0,1));
        QVERIFY(!confirmations::mayAdvanceCursor(true,0,1,0));
    }

    void syncSummaryRetainsEarlierAccountProblems()
    {
        confirmations::SyncAccountIssues issues;
        const QString secondResult=QStringLiteral("eQSL second: 2 new confirmations");
        QCOMPARE(issues.appendToStatus(secondResult),secondResult);
        issues.record(QStringLiteral("eQSL first"));
        QCOMPARE(issues.appendToStatus(secondResult),secondResult+QStringLiteral("; accounts requiring review: eQSL first"));
        issues.record(QStringLiteral("eQSL third"));
        QVERIFY(issues.appendToStatus(secondResult).contains(QStringLiteral("eQSL first, eQSL third")));
        issues.clear(); QVERIFY(issues.empty()); QCOMPARE(issues.appendToStatus(secondResult),secondResult);
    }

    void interruptedFullSyncMustRetryFullHistory()
    {
        const QDateTime previous(QDate(2026, 9, 28), QTime(15, 0), QTimeZone::UTC);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("log.sqlite");
        {
            LogDatabase db;
            QVERIFY(db.open(path));
            db.setSetting("eqsl.last_sync_at", previous.toString(Qt::ISODate));
            db.setSetting("eqsl.retry_full", "1");
        }
        {
            LogDatabase db;
            QVERIFY(db.open(path));
            const auto saved = QDateTime::fromString(db.setting("eqsl.last_sync_at"), Qt::ISODate);
            const bool retryFull = db.setting("eqsl.retry_full") == QLatin1String("1");
            QVERIFY(!confirmations::downloadSince(saved, retryFull).isValid());
            db.setSetting("eqsl.retry_full", "");
            QCOMPARE(confirmations::downloadSince(saved, false), previous.addDays(-1));
        }
    }

    void fullRetryMarkerWriteFailureMustBeVisible()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        QSqlQuery guard(db.connection());
        QVERIFY(guard.exec("CREATE TRIGGER reject_retry BEFORE INSERT ON app_setting "
                           "WHEN NEW.key='eqsl.retry_full' BEGIN SELECT RAISE(FAIL,'blocked'); END"));
        QVERIFY(!db.setSettingChecked("eqsl.retry_full", "1"));
        QVERIFY(db.setting("eqsl.retry_full").isEmpty());
        QVERIFY(guard.exec("DROP TRIGGER reject_retry"));
        QVERIFY(db.setSettingChecked("eqsl.retry_full", "1"));
        QCOMPARE(db.setting("eqsl.retry_full"), QString("1"));
    }

    void cursorAndRetryMarkerChangeTogether()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        db.setSetting("eqsl.last_sync_at", "old");
        db.setSetting("eqsl.retry_full", "1");
        QSqlQuery guard(db.connection());
        QVERIFY(guard.exec("CREATE TRIGGER reject_clear BEFORE INSERT ON app_setting "
                           "WHEN NEW.key='eqsl.retry_full' AND coalesce(NEW.value,'')='' "
                           "BEGIN SELECT RAISE(FAIL,'blocked'); END"));
        QVERIFY(!confirmations::saveSuccessfulSync(db, "eqsl", "new"));
        QCOMPARE(db.setting("eqsl.last_sync_at"), QString("old"));
        QCOMPARE(db.setting("eqsl.retry_full"), QString("1"));
        QVERIFY(guard.exec("DROP TRIGGER reject_clear"));
        QVERIFY(confirmations::saveSuccessfulSync(db, "eqsl", "new"));
        QCOMPARE(db.setting("eqsl.last_sync_at"), QString("new"));
        QVERIFY(db.setting("eqsl.retry_full").isEmpty());
        QVERIFY(db.connection().transaction());
        QVERIFY(confirmations::saveSuccessfulSync(db, "eqsl", "later"));
        QVERIFY(db.connection().rollback());
        QCOMPARE(db.setting("eqsl.last_sync_at"), QString("new"));
    }

    void confirmationsMarkTheLog()
    {
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        const qint64 k1 = db.insertQso(qso("K1ABC", "20m", "MFSK", "FT4", "20260910", "120300"), "import").id;
        QVERIFY(k1 > 0);

        const QList<AdifRecord> eqsl = confirmations::eqslConfirmations(kEqslAdif);
        QCOMPARE(db.applyConfirmation("eqsl", eqsl.at(0)).status, ConfirmationResult::Status::Confirmed);
        QCOMPARE(db.applyConfirmation("eqsl", eqsl.at(1)).status, ConfirmationResult::Status::NotFound);
        auto rec = db.record(k1);
        QCOMPARE(rec->value("EQSL_QSL_RCVD"), QString("Y"));
        QCOMPARE(rec->value("EQSL_QSLRDATE"), QString("20260915"));
        QCOMPARE(rec->value("GRIDSQUARE"), QString("FN42AB"));
        QCOMPARE(db.applyConfirmation("eqsl", eqsl.at(0)).status, ConfirmationResult::Status::AlreadyConfirmed);

        const auto qrz = confirmations::qrzConfirmations(
            confirmations::parseQrzFetch("RESULT=OK&COUNT=1&ADIF=" + qrzRecord(7, "K1ABC", "C")).records);
        QCOMPARE(db.applyConfirmation("qrz", qrz.at(0)).status, ConfirmationResult::Status::Confirmed);
        rec = db.record(k1);
        QCOMPARE(rec->value("QRZCOM_QSO_DOWNLOAD_STATUS"), QString("Y"));
        QCOMPARE(rec->value("QRZCOM_QSO_DOWNLOAD_DATE"), QString("20260920"));
        // La cartolina resta com'era: queste non sono cartoline.
        QVERIFY(rec->value("QSL_RCVD").isEmpty());
    }

    void anAccountConfirmsOnlyItsProfiles()
    {
        // Due profili: IU8LMC (1) e un nominativo speciale (2) con il suo
        // account. La conferma dell'account speciale tocca solo i QSO del 2.
        LogDatabase db;
        QVERIFY(db.open(":memory:"));
        StationProfile home;
        home.name = "Casa";
        home.stationCallsign = "IU8LMC";
        const qint64 p1 = db.saveStationProfile(home);
        StationProfile special;
        special.name = "Speciale";
        special.stationCallsign = "II8XYZ";
        const qint64 p2 = db.saveStationProfile(special);
        QVERIFY(p1 > 0 && p2 > 0);
        const qint64 fromHome = db.insertQso(qso("K1ABC", "20m", "FT8", "", "20260910", "120300"), "import", {}, false, p1).id;

        const auto eqsl = confirmations::eqslConfirmations(kEqslAdif);
        // A general account excludes this profile. A read-only probe identifies
        // the contact without marking it as confirmed in the wrong account.
        QCOMPARE(db.applyConfirmation("eqsl", eqsl.at(0), 1800, {}, {p1}).status, ConfirmationResult::Status::NotFound);
        const auto other = db.applyConfirmation("eqsl", eqsl.at(0), 1800, {p1}, {}, false, true);
        QCOMPARE(other.status, ConfirmationResult::Status::Confirmed);
        QCOMPARE(other.id, fromHome);
        QVERIFY(db.record(fromHome)->value("EQSL_QSL_RCVD") != QLatin1String("Y"));
        QCOMPARE(db.applyConfirmation("qrz", eqsl.at(0), 1800, {}, {p1}).status, ConfirmationResult::Status::NotFound);
        const auto qrzOther = db.applyConfirmation("qrz", eqsl.at(0), 1800, {p1}, {}, false, true);
        QCOMPARE(qrzOther.status, ConfirmationResult::Status::Confirmed);
        QCOMPARE(qrzOther.id, fromHome);
        QVERIFY(db.record(fromHome)->value("QRZCOM_QSO_DOWNLOAD_STATUS") != QLatin1String("Y"));
        // Solo il profilo 2: il QSO di casa non si tocca.
        QCOMPARE(db.applyConfirmation("eqsl", eqsl.at(0), 1800, {p2}).status, ConfirmationResult::Status::NotFound);
        // L'account generale, esclusi i profili con un account loro: si'.
        QCOMPARE(db.applyConfirmation("eqsl", eqsl.at(0), 1800, {}, {p2}).status, ConfirmationResult::Status::Confirmed);
        QCOMPARE(db.record(fromHome)->value("EQSL_QSL_RCVD"), QString("Y"));
    }

    // La cartolina di una eQSL: GeteQSL.cfm dice dove sta l'immagine, la si
    // scarica e la si tiene; chiesta di nuovo, si riprende dalla cartella
    // senza disturbare eQSL. Un errore della pagina si dice, senza password.
    void eqslCardImage()
    {
        QString error;
        QCOMPARE(confirmations::eqslCardImage(
                     "<HTML><BODY><IMG SRC=\"/CFFileServlet/_cf_image/_cfimg123.JPG\" ALT=\"eQSL\"></BODY></HTML>",
                     QUrl("https://www.eqsl.cc/qslcard/GeteQSL.cfm"), &error),
                 QUrl("https://www.eqsl.cc/CFFileServlet/_cf_image/_cfimg123.JPG"));
        // Un <img> senza un file vero dietro ("and") non e' la cartolina: si va
        // a quello dopo, e se non ce n'e' si dice cosa c'era invece di un 404.
        QCOMPARE(confirmations::eqslCardImage(
                     "<HTML><IMG SRC=and><IMG BORDER=0 SRC=\"/CFFileServlet/_cf_image/_cfimg9.PNG\"></HTML>",
                     QUrl("https://www.eqsl.cc/qslcard/GeteQSL.cfm"), &error),
                 QUrl("https://www.eqsl.cc/CFFileServlet/_cf_image/_cfimg9.PNG"));
        QVERIFY(confirmations::eqslCardImage("<HTML><IMG SRC=and></HTML>",
                                             QUrl("https://www.eqsl.cc/qslcard/GeteQSL.cfm"), &error).isEmpty());
        QVERIFY2(error.contains(QLatin1String("and")), qPrintable(error));
        QVERIFY(confirmations::eqslCardImage("<HTML><BODY>Error: I cannot find that log entry</BODY></HTML>",
                                             QUrl("https://www.eqsl.cc/"), &error).isEmpty());
        QCOMPARE(error, QString("Error: I cannot find that log entry"));

        FakeServer server;
        server.answer = [](const FakeServer::Request& r) -> QByteArray {
            if (r.path.endsWith(".JPG"))
                return QByteArray("\xFF\xD8\xFF\xE0 fake jpeg", 14);
            if (r.query.queryItemValue("CallsignFrom") == QLatin1String("JA1XX"))
                return "<HTML>Error: No match on Username/Password for that QSO Date/Time</HTML>";
            return "<HTML><IMG SRC=\"/CFFileServlet/_cf_image/k1abc.JPG\"></HTML>";
        };
        QTemporaryDir dir;
        EqslCardFetcher f;
        f.setEndpoint(server.url("/qslcard/GeteQSL.cfm"));
        f.setCacheDir(dir.path());
        f.setMinimumGapMs(0);
        QSignalSpy ready(&f, &EqslCardFetcher::ready);
        EqslCardFetcher::Request r{"IU8LMC", "segreta", "K1ABC",
                                   QDateTime(QDate(2026, 9, 10), QTime(12, 5), QTimeZone::UTC), "20m", "FT8"};
        f.fetch(r);
        QVERIFY(ready.wait(5000));
        QCOMPARE(ready.at(0).at(0).toString(), EqslCardFetcher::keyOf(r));
        const QString file = ready.at(0).at(1).toString();
        QVERIFY2(QFileInfo::exists(file), qPrintable(ready.at(0).at(2).toString()));
        const QUrlQuery q = server.requests.at(0).query;
        QCOMPARE(q.queryItemValue("Username"), QString("IU8LMC"));
        QCOMPARE(q.queryItemValue("QSOYear"), QString("2026"));
        QCOMPARE(q.queryItemValue("QSOHour"), QString("12"));
        QCOMPARE(q.queryItemValue("QSOMinute"), QString("05"));
        QCOMPARE(q.queryItemValue("QSOBand"), QString("20m"));
        QCOMPARE(q.queryItemValue("QSOMode"), QString("FT8"));

        // Di nuovo: dalla cartella, nessuna richiesta in piu'.
        const int asked = server.requests.size();
        f.fetch(r);
        QVERIFY(ready.wait(5000));
        QCOMPARE(ready.at(1).at(1).toString(), file);
        QCOMPARE(server.requests.size(), asked);

        // Un errore di eQSL si dice, e la password non c'e'.
        r.call = "JA1XX";
        f.fetch(r);
        QVERIFY(ready.wait(5000));
        QVERIFY(ready.at(2).at(1).toString().isEmpty());
        QVERIFY(ready.at(2).at(2).toString().contains(QStringLiteral("No match")));
        QVERIFY(!ready.at(2).at(2).toString().contains(QStringLiteral("segreta")));
    }

    void downloadEqsl()
    {
        FakeServer server;
        server.answer = [](const FakeServer::Request& r) {
            return r.path.endsWith(".adi") ? kEqslAdif : kEqslPage;
        };
        ConfirmationDownloader d;
        d.setEndpoints(server.url("/qslcard/DownloadInBox.cfm"), server.url("/api"));
        QSignalSpy done(&d, &ConfirmationDownloader::finished);
        d.downloadEqsl("IU8LMC", "pw&x=1", QDateTime(QDate(2026, 9, 1), QTime(6, 30), QTimeZone::UTC));
        QVERIFY(d.busy());
        QVERIFY(done.wait(5000));
        QVERIFY(!d.busy());
        const auto report = done.at(0).at(0).value<confirmations::Report>();
        QVERIFY2(report.ok, qPrintable(report.error));
        QCOMPARE(report.service, QString("eqsl"));
        QCOMPARE(report.confirmations.size(), 2);
        QCOMPARE(server.requests.size(), 2);
        const QUrlQuery q = server.requests.at(0).query;
        QCOMPARE(q.queryItemValue("UserName"), QString("IU8LMC"));
        QCOMPARE(q.queryItemValue("Password", QUrl::FullyDecoded), QString("pw&x=1"));
        QCOMPARE(q.queryItemValue("RcvdSince"), QString("202609010630"));
        QCOMPARE(server.requests.at(1).path, QByteArray("/downloadedfiles/iu8lmc7f3a.adi"));
    }

    // Un periodo di QSO, come per LoTW: gli estremi compresi, una data si puo' lasciare vuota.
    void downloadEqslRejectsConflictingFields()
    {
        FakeServer server;
        int conflict = 1;
        server.answer = [&conflict](const FakeServer::Request& r) {
            if (!r.path.endsWith(".adi"))
                return kEqslPage;
            QByteArray response = kEqslAdif;
            if (conflict==1)
                response.replace("<CALL:5>K1ABC", "<CALL:5>K1ABC<CALL:5>K1XYZ");
            else if (conflict==2)
                response.replace("<CALL:5>K1ABC", "<CALL:0><CALL:5>K1ABC");
            return response;
        };
        ConfirmationDownloader d;
        d.setEndpoints(server.url("/qslcard/DownloadInBox.cfm"), server.url("/api"));
        QSignalSpy done(&d, &ConfirmationDownloader::finished);
        d.downloadEqsl("IU8LMC", "fixture");
        QVERIFY(done.wait(5000));
        const auto bad = done.takeFirst().at(0).value<confirmations::Report>();
        QVERIFY(bad.ok);
        QCOMPARE(bad.invalidRecords, 2);
        QCOMPARE(bad.confirmations.size(), 1);
        QCOMPARE(bad.confirmations.first().value("CALL"), QString("JA1XX"));
        QVERIFY(!confirmations::mayAdvanceCursor(false,0,0,bad.invalidRecords));
        conflict = 2;
        d.downloadEqsl("IU8LMC", "fixture"); QVERIFY(done.wait(5000));
        const auto emptyConflict=done.takeFirst().at(0).value<confirmations::Report>();
        QVERIFY(emptyConflict.ok); QCOMPARE(emptyConflict.invalidRecords,2); QCOMPARE(emptyConflict.confirmations.size(),1);
        conflict = 0;
        d.downloadEqsl("IU8LMC", "fixture");
        QVERIFY(done.wait(5000));
        const auto good = done.takeFirst().at(0).value<confirmations::Report>();
        QVERIFY2(good.ok, qPrintable(good.error));
        QCOMPARE(good.confirmations.size(), 2);
    }

    void downloadEqslRejectsTruncatedAdif()
    {
        FakeServer server;
        QByteArray payload = kEqslAdif;
        server.answer = [&payload](const FakeServer::Request& r) {
            return r.path.endsWith(".adi") ? payload : kEqslPage;
        };
        ConfirmationDownloader d;
        d.setEndpoints(server.url("/qslcard/DownloadInBox.cfm"), server.url("/api"));
        QSignalSpy done(&d, &ConfirmationDownloader::finished);
        payload += "<CALL:5>K1";
        d.downloadEqsl("IU8LMC", "fixture");
        QVERIFY(done.wait(5000));
        const auto bad = done.takeFirst().at(0).value<confirmations::Report>();
        QVERIFY(!bad.ok);
        QVERIFY(bad.confirmations.isEmpty());
        QVERIFY(!bad.error.isEmpty());
        for (const QByteArray& suffix : {QByteArray("<CALL:bad>K1ABC<EOR>"),
                                         QByteArray("<CALL:5>K1ABC"), QByteArray("<CALL:5")}) {
            QString error;
            QVERIFY(confirmations::eqslConfirmations(kEqslAdif + suffix, &error).isEmpty());
            QVERIFY(!error.isEmpty());
        }
        payload = kEqslAdif;
        d.downloadEqsl("IU8LMC", "fixture");
        QVERIFY(done.wait(5000));
        const auto good = done.takeFirst().at(0).value<confirmations::Report>();
        QVERIFY2(good.ok, qPrintable(good.error));
        QCOMPARE(good.confirmations.size(), 2);
    }

    void periodFiltersTheQsoDate()
    {
        const QList<AdifRecord> all{qso("A1AA", "20m", "FT8", "", "20260831", "2359"),
                                    qso("B1BB", "20m", "FT8", "", "20260901", "0000"),
                                    qso("C1CC", "20m", "FT8", "", "20260915", "1200"),
                                    qso("D1DD", "20m", "FT8", "", "20260930", "2359"),
                                    qso("E1EE", "20m", "FT8", "", "20261001", "0001"),
                                    qso("F1FF", "20m", "FT8", "", "", "1200")};
        auto calls = [](const QList<AdifRecord>& list) {
            QStringList out;
            for (const AdifRecord& r : list)
                out << r.value("CALL");
            return out;
        };
        const QDate sep1(2026, 9, 1), sep30(2026, 9, 30);
        QCOMPARE(calls(confirmations::inPeriod(all, sep1, sep30)), QStringList({"B1BB", "C1CC", "D1DD"}));
        QCOMPARE(calls(confirmations::inPeriod(all, sep30, QDate())), QStringList({"D1DD", "E1EE"}));
        QCOMPARE(calls(confirmations::inPeriod(all, QDate(), sep1)), QStringList({"A1AA", "B1BB"}));
        // Nessun periodo: tutto, anche la riga senza data.
        QCOMPARE(confirmations::inPeriod(all, QDate(), QDate()).size(), all.size());
    }

    void downloadEqslForAPeriod()
    {
        FakeServer server;
        server.answer = [](const FakeServer::Request& r) {
            return r.path.endsWith(".adi") ? kEqslAdif : kEqslPage;
        };
        ConfirmationDownloader d;
        d.setEndpoints(server.url("/qslcard/DownloadInBox.cfm"), server.url("/api"));
        QSignalSpy done(&d, &ConfirmationDownloader::finished);
        d.downloadEqsl("IU8LMC", "pw", QDateTime(), QDate(2026, 9, 1), QDate(2026, 9, 30));
        QVERIFY(done.wait(5000));
        const auto report = done.at(0).at(0).value<confirmations::Report>();
        QVERIFY2(report.ok, qPrintable(report.error));
        // eQSL filtra per data del QSO (MM/GG/AAAA), non per data di ricezione.
        const QUrlQuery q = server.requests.at(0).query;
        QCOMPARE(q.queryItemValue("LimitDateLo", QUrl::FullyDecoded), QString("09/01/2026"));
        QCOMPARE(q.queryItemValue("LimitDateHi", QUrl::FullyDecoded), QString("09/30/2026"));
        QVERIFY(!q.hasQueryItem("RcvdSince"));
    }

    void downloadQrzForAPeriod()
    {
        // QRZ risponde con tutto; il periodo si tiene qui (le righe di prova sono del 10/09).
        FakeServer server;
        server.answer = [](const FakeServer::Request&) {
            return "RESULT=OK&COUNT=2&ADIF=" + qrzRecord(1001, "K1AAA", "C") + qrzRecord(1002, "K2BBB", "C");
        };
        ConfirmationDownloader d;
        d.setEndpoints(server.url("/qslcard/DownloadInBox.cfm"), server.url("/api"));
        QSignalSpy done(&d, &ConfirmationDownloader::finished);
        d.downloadQrz("ABCD-1234", QDate(), QDate(2026, 9, 1), QDate(2026, 9, 30));
        QVERIFY(done.wait(5000));
        QCOMPARE(done.at(0).at(0).value<confirmations::Report>().confirmations.size(), 2);

        QSignalSpy other(&d, &ConfirmationDownloader::finished);
        d.downloadQrz("ABCD-1234", QDate(), QDate(2026, 10, 1), QDate());
        QVERIFY(other.wait(5000));
        QVERIFY(other.at(0).at(0).value<confirmations::Report>().confirmations.isEmpty());
        // Il periodo non mette MODSINCE: si chiede per intero.
        QVERIFY(!server.requests.at(0).form.queryItemValue("OPTION", QUrl::FullyDecoded).contains("MODSINCE"));
    }

    void rangedDownloadsRetainInvalidDatesForReview()
    {
        const QByteArray invalidEqsl="<CALL:5>K1BAD<QSO_DATE:8>20260231<TIME_ON:4>1200<BAND:3>20M<MODE:3>FT8<EOR>\n";
        const QByteArray outsideEqsl="<CALL:5>K1OUT<QSO_DATE:8>20261001<TIME_ON:4>1200<BAND:3>20M<MODE:3>FT8<EOR>\n";
        QByteArray invalidQrz=qrzRecord(1002,"K1BAD","C"); invalidQrz.replace("20260910","20260231");
        QByteArray outsideQrz=qrzRecord(1003,"K1OUT","C"); outsideQrz.replace("20260910","20261001");
        FakeServer server;
        server.answer=[&](const FakeServer::Request& r) {
            if (r.path.endsWith(".adi")) return kEqslAdif+invalidEqsl+outsideEqsl;
            if (r.path.endsWith("DownloadInBox.cfm")) return kEqslPage;
            return QByteArray("RESULT=OK&COUNT=3&ADIF=")+qrzRecord(1001,"K1AAA","C")+invalidQrz+outsideQrz;
        };
        ConfirmationDownloader d; d.setEndpoints(server.url("/qslcard/DownloadInBox.cfm"),server.url("/api"));
        const QDate from(2026,9,1), to(2026,9,30);
        for (const QString service : {QStringLiteral("eqsl"),QStringLiteral("qrz")}) {
            QSignalSpy done(&d,&ConfirmationDownloader::finished);
            if (service==QLatin1String("eqsl")) d.downloadEqsl("IU8LMC","fixture",{},from,to);
            else d.downloadQrz("fixture",{},from,to);
            QVERIFY(done.wait(5000)); const auto report=done.first().first().value<confirmations::Report>();
            QVERIFY2(report.ok,qPrintable(report.error));
            QStringList calls; LogDatabase db; QVERIFY(db.open(":memory:")); bool invalidFound=false;
            for (const auto& record : report.confirmations) {
                calls << record.value("CALL");
                if (record.value("CALL")==QLatin1String("K1BAD"))
                    invalidFound=db.applyConfirmation(service,record).status==ConfirmationResult::Status::Invalid;
            }
            QVERIFY(calls.contains("K1BAD")); QVERIFY(!calls.contains("K1OUT")); QVERIFY(invalidFound);
            QVERIFY(calls.contains(service==QLatin1String("eqsl") ? QStringLiteral("K1ABC") : QStringLiteral("K1AAA")));
        }
    }

    void eqslNothingNewAndWrongPassword()
    {
        FakeServer server;
        QByteArray page = "<html><body>You have no log entries</body></html>";
        server.answer = [&page](const FakeServer::Request&) { return page; };
        ConfirmationDownloader d;
        d.setEndpoints(server.url("/qslcard/DownloadInBox.cfm"), server.url("/api"));
        QSignalSpy done(&d, &ConfirmationDownloader::finished);
        d.downloadEqsl("IU8LMC", "secretpw");
        QVERIFY(done.wait(5000));
        auto report = done.at(0).at(0).value<confirmations::Report>();
        QVERIFY2(report.ok, qPrintable(report.error));
        QVERIFY(report.confirmations.isEmpty());
        QVERIFY(!server.requests.at(0).query.hasQueryItem("RcvdSince"));

        // Una pagina d'errore che ripete la password: nel messaggio non c'e'.
        page = "<html><body>Error: No such Username/Password found (secretpw)</body></html>";
        d.downloadEqsl("IU8LMC", "secretpw");
        QVERIFY(done.wait(5000));
        report = done.at(1).at(0).value<confirmations::Report>();
        QVERIFY(!report.ok);
        QVERIFY2(!report.error.contains("secretpw"), qPrintable(report.error));

        // Un errore HTTP: l'URL con la password non arriva nel messaggio.
        server.status = 503;
        d.downloadEqsl("IU8LMC", "secretpw");
        QVERIFY(done.wait(5000));
        report = done.at(2).at(0).value<confirmations::Report>();
        QVERIFY(!report.ok);
        QVERIFY(!report.error.isEmpty());
        QVERIFY2(!report.error.contains("secretpw"), qPrintable(report.error));
    }

    void downloadQrzPageByPage()
    {
        // Una pagina piena (250), poi una da tre: due richieste, la seconda
        // dal logid successivo all'ultimo della prima.
        FakeServer server;
        server.answer = [](const FakeServer::Request& r) {
            const QString option = r.form.queryItemValue("OPTION", QUrl::FullyDecoded);
            const bool second = option.contains("AFTERLOGID:");
            const int n = second ? 3 : ConfirmationDownloader::kQrzPage;
            const qint64 start = second ? 1000 + ConfirmationDownloader::kQrzPage : 1000;
            QByteArray body = "RESULT=OK&COUNT=" + QByteArray::number(n) + "&ADIF=";
            for (int i = 0; i < n; ++i)
                body += qrzRecord(start + i, "K" + QByteArray::number(i) + "AA", i % 2 ? "N" : "C");
            return body;
        };
        ConfirmationDownloader d;
        d.setEndpoints(server.url("/qslcard/DownloadInBox.cfm"), server.url("/api"));
        QSignalSpy done(&d, &ConfirmationDownloader::finished);
        d.downloadQrz("ABCD-1234", QDate(2026, 9, 1));
        QVERIFY(done.wait(5000));
        const auto report = done.at(0).at(0).value<confirmations::Report>();
        QVERIFY2(report.ok, qPrintable(report.error));
        QCOMPARE(report.service, QString("qrz"));
        QCOMPARE(server.requests.size(), 2);
        QCOMPARE(server.requests.at(0).method, QByteArray("POST"));
        QCOMPARE(server.requests.at(0).form.queryItemValue("KEY"), QString("ABCD-1234"));
        QCOMPARE(server.requests.at(0).form.queryItemValue("ACTION"), QString("FETCH"));
        const QString first = server.requests.at(0).form.queryItemValue("OPTION", QUrl::FullyDecoded);
        QVERIFY2(first.contains("STATUS:CONFIRMED"), qPrintable(first));
        QVERIFY2(first.contains("MODSINCE:2026-09-01"), qPrintable(first));
        QVERIFY2(!first.contains("AFTERLOGID"), qPrintable(first));
        const QString second = server.requests.at(1).form.queryItemValue("OPTION", QUrl::FullyDecoded);
        QVERIFY2(second.contains(QStringLiteral("AFTERLOGID:%1").arg(1000 + ConfirmationDownloader::kQrzPage)),
                 qPrintable(second));
        // Solo quelle con stato C: meta' della prima pagina, due della seconda.
        QCOMPARE(report.confirmations.size(), ConfirmationDownloader::kQrzPage / 2 + 2);
    }

    void qrzDownloadRejectsNonAdvancingPage()
    {
        FakeServer server;
        bool badIds = true;
        server.answer = [&badIds](const FakeServer::Request& r) {
            const bool second = r.form.queryItemValue("OPTION").contains("AFTERLOGID:");
            const int count = second && !badIds ? 1 : ConfirmationDownloader::kQrzPage;
            QByteArray body = "RESULT=OK&COUNT=" + QByteArray::number(count) + "&ADIF=";
            for (int i = 0; i < count; ++i)
                body += qrzRecord(badIds ? 0 : (second ? 1250 : 1000 + i), "K1ABC", "C");
            return body;
        };
        ConfirmationDownloader d;
        d.setEndpoints(server.url("/qslcard/DownloadInBox.cfm"), server.url("/api"));
        QSignalSpy done(&d, &ConfirmationDownloader::finished);
        d.downloadQrz("fixture");
        QVERIFY(done.wait(5000));
        const auto bad = done.takeFirst().at(0).value<confirmations::Report>();
        QVERIFY(!bad.ok);
        QVERIFY(bad.confirmations.isEmpty());
        QVERIFY(!bad.error.isEmpty());
        badIds = false;
        d.downloadQrz("fixture");
        QVERIFY(done.wait(5000));
        const auto good = done.takeFirst().at(0).value<confirmations::Report>();
        QVERIFY2(good.ok, qPrintable(good.error));
        QCOMPARE(good.confirmations.size(), ConfirmationDownloader::kQrzPage + 1);
    }

    void qrzDownloadRejectsTruncatedSecondPage()
    {
        FakeServer server;
        bool truncate = true;
        server.answer = [&truncate](const FakeServer::Request& r) {
            const bool second = r.form.queryItemValue("OPTION").contains("AFTERLOGID:");
            QByteArray body = "RESULT=OK&COUNT=" + QByteArray::number(second ? 1 : ConfirmationDownloader::kQrzPage)
                              + "&ADIF=";
            const int count = second ? 1 : ConfirmationDownloader::kQrzPage;
            for (int i = 0; i < count; ++i)
                body += qrzRecord(second ? 1250 : 1000 + i, "K1ABC", "C");
            if (second && truncate)
                body += "&lt;call:5&gt;K1";
            return body;
        };
        ConfirmationDownloader d;
        d.setEndpoints(server.url("/qslcard/DownloadInBox.cfm"), server.url("/api"));
        QSignalSpy done(&d, &ConfirmationDownloader::finished);
        d.downloadQrz("fixture");
        QVERIFY(done.wait(5000));
        const auto bad = done.takeFirst().at(0).value<confirmations::Report>();
        QVERIFY(!bad.ok);
        QVERIFY(bad.confirmations.isEmpty());
        truncate = false;
        d.downloadQrz("fixture");
        QVERIFY(done.wait(5000));
        const auto good = done.takeFirst().at(0).value<confirmations::Report>();
        QVERIFY2(good.ok, qPrintable(good.error));
        QCOMPARE(good.confirmations.size(), ConfirmationDownloader::kQrzPage + 1);
    }

    void qrzDownloadRejectsInvalidCountOnSecondPage()
    {
        FakeServer server;
        bool invalid = true;
        server.answer = [&invalid](const FakeServer::Request& r) {
            const bool second = r.form.queryItemValue("OPTION").contains("AFTERLOGID:");
            if (second && invalid)
                return QByteArray("RESULT=OK&COUNT=invalid&ADIF=");
            const int count = second ? 1 : ConfirmationDownloader::kQrzPage;
            QByteArray body = "RESULT=OK&COUNT=" + QByteArray::number(count) + "&ADIF=";
            for (int i = 0; i < count; ++i)
                body += qrzRecord(second ? 1250 : 1000 + i, "K1ABC", "C");
            return body;
        };
        ConfirmationDownloader d;
        d.setEndpoints(server.url("/eqsl"), server.url("/api"));
        QSignalSpy done(&d, &ConfirmationDownloader::finished);
        d.downloadQrz("fixture");
        QVERIFY(done.wait(5000));
        const auto bad = done.takeFirst().at(0).value<confirmations::Report>();
        QVERIFY(!bad.ok);
        QVERIFY(!bad.error.isEmpty());
        QVERIFY(bad.confirmations.isEmpty());
        QCOMPARE(server.requests.size(), 2);
        invalid = false;
        d.downloadQrz("fixture");
        QVERIFY(done.wait(5000));
        const auto good = done.takeFirst().at(0).value<confirmations::Report>();
        QVERIFY2(good.ok, qPrintable(good.error));
        QCOMPARE(good.confirmations.size(), ConfirmationDownloader::kQrzPage + 1);
        QCOMPARE(server.requests.size(), 4);
    }

    void qrzDownloadRejectsShortCompletePageWhenCountIsLarger()
    {
        bool bad=true; FakeServer server;
        server.answer=[&](const FakeServer::Request& r) {
            const bool second=r.form.queryItemValue("OPTION",QUrl::FullyDecoded).contains("AFTERLOGID:");
            const int n=second ? 1 : ConfirmationDownloader::kQrzPage;
            QByteArray body="RESULT=OK&COUNT="+QByteArray::number(second ? (bad ? 2 : 1) : 251)+"&ADIF=";
            for (int i=0;i<n;++i) body+=qrzRecord((second ? 1250 : 1000)+i,"K1ABC","C");
            return body;
        };
        ConfirmationDownloader d; d.setEndpoints(server.url("/eqsl"),server.url("/api"));
        QSignalSpy first(&d,&ConfirmationDownloader::finished); d.downloadQrz("fixture"); QVERIFY(first.wait(5000));
        const auto rejected=first.first().first().value<confirmations::Report>();
        QVERIFY(!rejected.ok); QVERIFY(rejected.confirmations.isEmpty());
        bad=false; QSignalSpy second(&d,&ConfirmationDownloader::finished); d.downloadQrz("fixture"); QVERIFY(second.wait(5000));
        const auto accepted=second.first().first().value<confirmations::Report>();
        QVERIFY2(accepted.ok,qPrintable(accepted.error)); QCOMPARE(accepted.confirmations.size(),ConfirmationDownloader::kQrzPage+1);
    }

    void qrzDownloadRejectsUnsafeIndividualLogIds()
    {
        int scenario=0; FakeServer server;
        server.answer=[&](const FakeServer::Request& r) {
            const bool second=r.form.queryItemValue("OPTION",QUrl::FullyDecoded).contains("AFTERLOGID:");
            const int n=second ? 2 : ConfirmationDownloader::kQrzPage;
            QByteArray body="RESULT=OK&COUNT="+QByteArray::number(second ? 2 : 252)+"&ADIF=";
            for (int i=0;i<n;++i) {
                qint64 id=second ? 1250+i : 1000+i;
                if (!second && scenario==0 && i==1) id=1000;
                if (second && scenario==2 && i==0) id=1000;
                QByteArray record=qrzRecord(id,"K1ABC","C");
                if (!second && scenario==1 && i==1) record.replace("&lt;app_qrzlog_logid:4&gt;1001","");
                body+=record;
            }
            return body;
        };
        ConfirmationDownloader d; d.setEndpoints(server.url("/eqsl"),server.url("/api"));
        for (scenario=0; scenario<4; ++scenario) {
            QSignalSpy done(&d,&ConfirmationDownloader::finished); d.downloadQrz("fixture"); QVERIFY(done.wait(5000));
            const auto report=done.first().first().value<confirmations::Report>();
            if (scenario<3) { QVERIFY(!report.ok); QVERIFY(report.confirmations.isEmpty()); }
            else { QVERIFY2(report.ok,qPrintable(report.error)); QCOMPARE(report.confirmations.size(),252); }
        }
    }

    void qrzDownloadAllowsPaddedIdsButDetectsNumericDuplicates()
    {
        bool duplicate=false; FakeServer server;
        server.answer=[&](const FakeServer::Request&) {
            QByteArray one=qrzRecord(1000,"K1AAA","C");
            one.replace("&lt;app_qrzlog_logid:4&gt;1000","&lt;app_qrzlog_logid:6&gt;001000");
            return QByteArray("RESULT=OK&COUNT=2&ADIF=")+one+qrzRecord(duplicate?1000:1001,"K1BBB","C");
        };
        ConfirmationDownloader d; d.setEndpoints(server.url("/eqsl"),server.url("/api"));
        QSignalSpy good(&d,&ConfirmationDownloader::finished); d.downloadQrz("fixture"); QVERIFY(good.wait(5000));
        const auto accepted=good.first().first().value<confirmations::Report>();
        QVERIFY2(accepted.ok,qPrintable(accepted.error)); QCOMPARE(accepted.confirmations.size(),2);
        duplicate=true; QSignalSpy bad(&d,&ConfirmationDownloader::finished); d.downloadQrz("fixture"); QVERIFY(bad.wait(5000));
        const auto rejected=bad.first().first().value<confirmations::Report>(); QVERIFY(!rejected.ok); QVERIFY(rejected.confirmations.isEmpty());
    }

    void qrzDownloadRejectsConflictingFields()
    {
        FakeServer server;
        bool conflict = true;
        server.answer = [&conflict](const FakeServer::Request&) {
            QByteArray record = qrzRecord(101, "K1ABC", "C");
            if (conflict)
                record.replace("&lt;eor&gt;", "&lt;call:5&gt;K1XYZ&lt;eor&gt;");
            return QByteArray("RESULT=OK&COUNT=1&ADIF=") + record;
        };
        ConfirmationDownloader d;
        d.setEndpoints(server.url("/qslcard/DownloadInBox.cfm"), server.url("/api"));
        QSignalSpy done(&d, &ConfirmationDownloader::finished);
        d.downloadQrz("fixture");
        QVERIFY(done.wait(5000));
        const auto bad = done.takeFirst().at(0).value<confirmations::Report>();
        QVERIFY(!bad.ok);
        QVERIFY(bad.confirmations.isEmpty());
        QVERIFY(bad.error.contains("CALL"));
        conflict = false;
        d.downloadQrz("fixture");
        QVERIFY(done.wait(5000));
        const auto good = done.takeFirst().at(0).value<confirmations::Report>();
        QVERIFY2(good.ok, qPrintable(good.error));
        QCOMPARE(good.confirmations.size(), 1);
    }

    void qrzWrongKey()
    {
        FakeServer server;
        // Come risponde logbook.qrz.com a una chiave sbagliata.
        server.answer = [](const FakeServer::Request&) {
            return QByteArray("STATUS=AUTH&RESULT=AUTH&REASON=invalid api key zzzz9999\n&EXTENDED=");
        };
        ConfirmationDownloader d;
        d.setEndpoints(server.url("/qslcard/DownloadInBox.cfm"), server.url("/api"));
        QSignalSpy done(&d, &ConfirmationDownloader::finished);
        d.downloadQrz("ZZZZ-9999");
        QVERIFY(done.wait(5000));
        const auto report = done.at(0).at(0).value<confirmations::Report>();
        QVERIFY(!report.ok);
        QVERIFY2(report.error.contains("API key"), qPrintable(report.error));
        QVERIFY2(!report.error.contains("ZZZZ-9999"), qPrintable(report.error));
        // QRZ vero la ripete in minuscolo e senza trattini.
        QVERIFY2(!report.error.contains("zzzz9999", Qt::CaseInsensitive), qPrintable(report.error));
        QVERIFY(!server.requests.at(0).form.queryItemValue("OPTION", QUrl::FullyDecoded).contains("MODSINCE"));
    }
};

QTEST_GUILESS_MAIN(TestQslDownload)
#include "tst_qsldownload.moc"
