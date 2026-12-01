// DecoDXLog — il lato log del sync: cosa parte, cosa si scrive quando arriva, e
// chi vince quando due dispositivi hanno scritto sullo stesso QSO.
#include "core/CloudSync.h"
#include "core/CredentialStore.h"
#include "core/DxCampaign.h"
#include "core/SecretVault.h"
#include "core/LogDatabase.h"
#include "app/CloudController.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QSettings>
#include <QProcess>
#include <QEventLoop>
#include <QElapsedTimer>
#include <cstdio>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QRegularExpression>
#include <QSqlQuery>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>

using namespace decolog::core;

namespace {

AdifRecord qso(const QString& call, const QString& time = QStringLiteral("183000"),
               const QString& name = {})
{
    AdifRecord r;
    r.set(QStringLiteral("CALL"), call);
    r.set(QStringLiteral("QSO_DATE"), QStringLiteral("20260918"));
    r.set(QStringLiteral("TIME_ON"), time);
    r.set(QStringLiteral("BAND"), QStringLiteral("20m"));
    r.set(QStringLiteral("MODE"), QStringLiteral("MFSK"));
    r.set(QStringLiteral("SUBMODE"), QStringLiteral("FT2"));
    if (!name.isEmpty())
        r.set(QStringLiteral("NAME"), name);
    return r;
}

// Un server che risponde sempre come gli si dice: serve per provare cosa fa
// DecoDXLog davanti a un Cloud piu' vecchio di lui.
class FakeServer : public QObject {
    Q_OBJECT

public:
    explicit FakeServer(const QByteArray& response)
        : m_response(response)
    {
        m_server.listen(QHostAddress::LocalHost, 0);
        connect(&m_server, &QTcpServer::newConnection, this, [this] {
            QTcpSocket* client = m_server.nextPendingConnection();
            connect(client, &QTcpSocket::readyRead, client, [this, client] {
                m_request += client->readAll();
                client->write(m_response);
                client->disconnectFromHost();
            });
        });
    }

    QUrl url() const { return QUrl(QStringLiteral("http://127.0.0.1:%1").arg(m_server.serverPort())); }
    // Quello che il programma ha mandato: intestazioni e corpo.
    QByteArray request() const { return m_request; }

private:
    QTcpServer m_server;
    QByteArray m_response;
    QByteArray m_request;
};

QByteArray okJson(const QByteArray& body)
{
    return "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
           + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
}

} // namespace

class TestCloud : public QObject {
    Q_OBJECT

private slots:
    void staleStatusDoesNotCrossAccountOrReplaceNewerResult()
    {
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        QList<QTcpSocket*> pending;
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (auto* socket = server.nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                    const auto bytes = socket->property("request").toByteArray() + socket->readAll();
                    socket->setProperty("request", bytes);
                    if (bytes.contains("\r\n\r\n") && !pending.contains(socket)) pending << socket;
                });
            }
        });
        CloudSync sync; sync.setServer(QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())));
        sync.setToken("token-a"); QSignalSpy received(&sync, &CloudSync::statusReady);
        sync.status(); QTRY_COMPARE_WITH_TIMEOUT(pending.size(), 1, 3000);
        sync.setToken("token-b");
        pending[0]->write(okJson("{\"qsos\":10}")); pending[0]->disconnectFromHost();
        QTest::qWait(200); QCOMPARE(received.size(), 0);
        sync.status(); QTRY_COMPARE_WITH_TIMEOUT(pending.size(), 2, 3000);
        sync.status(); QTRY_COMPARE_WITH_TIMEOUT(pending.size(), 3, 3000);
        pending[2]->write(okJson("{\"qsos\":30}")); pending[2]->disconnectFromHost();
        QTRY_COMPARE_WITH_TIMEOUT(received.size(), 1, 3000);
        pending[1]->write(okJson("{\"qsos\":20}")); pending[1]->disconnectFromHost();
        QTest::qWait(200); QCOMPARE(received.size(), 1);
        QCOMPARE(received.first().first().toMap().value("qsos").toInt(), 30);
        QSignalSpy failures(&sync, &CloudSync::failed);
        sync.status(); QTRY_COMPARE_WITH_TIMEOUT(pending.size(), 4, 3000);
        sync.setSharedLog("K2CLUB");
        pending[3]->write("HTTP/1.1 500 Server Error\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        pending[3]->disconnectFromHost(); QTest::qWait(200); QCOMPARE(failures.size(), 0);
        sync.status(); QTRY_COMPARE_WITH_TIMEOUT(pending.size(), 5, 3000);
        sync.setServer(QUrl("http://127.0.0.1:1"));
        pending[4]->write(okJson("{\"qsos\":40}")); pending[4]->disconnectFromHost();
        QTest::qWait(200); QCOMPARE(received.size(), 1);
    }
    void cloudQsoHistoryIsScopedAndReadOnly()
    {
        for (bool switchLog : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("first.sqlite")));
            const auto id=db.insertQso(qso("K1HIST"),"manual").id; QVERIFY(id>0); const QString uuid=db.meta(id)->uuid;
            const auto before=db.syncRecord(id); QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); bool requested=false;
            connect(&server,&QTcpServer::newConnection,&server,[&] {
                while(auto *client=server.nextPendingConnection()) {
                    connect(client,&QTcpSocket::readyRead,client,[&,client] {
                        const auto request=client->readAll(); if(!request.contains("\r\n\r\n")) return;
                        requested=request.contains("/v1/sync/history/") && request.contains("limit=50") && request.contains("afterId=23");
                        if(switchLog) { db.close(); db.open(dir.filePath("second.sqlite")); }
                        const QJsonObject response{{"uuid",uuid},{"history",QJsonArray{QJsonObject{{"id",24},{"revision",3},{"deleted",true},{"fields",QJsonObject{{"CALL","K1HIST"}}},{"metadata",QJsonObject{{"device","other"}}}}}},{"more",false},{"nextAfterId",24}};
                        client->write(okJson(QJsonDocument(response).toJson(QJsonDocument::Compact))); client->disconnectFromHost();
                    }); connect(client,&QTcpSocket::disconnected,client,&QObject::deleteLater);
                }
            });
            decolog::app::CloudController::Context ctx; ctx.db=&db; decolog::app::CloudController controller(std::move(ctx));
            controller.overrideServer(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())); controller.m_callsign="K1TEST"; controller.m_token="fake"; controller.m_sync.setToken("fake");
            controller.requestQsoCloudHistory(id,23); QTRY_VERIFY_WITH_TIMEOUT(requested && !controller.m_historyBusy,10000);
            const auto result=controller.qsoCloudHistory();
            if(switchLog) { QVERIFY(result.contains("error")); QCOMPARE(db.qsoCount(),qint64(0)); }
            else { QCOMPARE(result.value("uuid").toString(),uuid); QCOMPARE(result.value("history").toList().size(),1); QCOMPARE(db.syncRecord(id),before); }
        }
    }

    void documentAcknowledgementsRequireMatchingSuccessfulResults()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        decolog::app::CloudController::Context ctx; ctx.db=&db; decolog::app::CloudController controller(std::move(ctx));
        controller.m_pushLog=db.sessionToken(); QVERIFY(controller.m_pushLog);
        const QString settingKey=QStringLiteral("setting")+QChar(0)+QStringLiteral("station");
        const QString secretKey=QStringLiteral("secret")+QChar(0)+QStringLiteral("vault");
        const QVariantMap setting{{"kind","setting"},{"key","station"},{"revision",3}};
        const QVariantMap secret{{"kind","secret"},{"key","vault"},{"revision",5}};
        const QVariantMap settingOk{{"kind","setting"},{"key","station"},{"revision",3},{"status","applied"}};
        const QVariantMap secretOk{{"kind","secret"},{"key","vault"},{"revision",5},{"status","conflict"}};
        auto prepare=[&] { controller.m_docSnapshots={{settingKey,setting},{secretKey,secret}}; controller.m_settingsSent="settings-hash"; controller.m_secretsSent="secrets-hash"; };
        for (const QString error : {QStringLiteral("missing"),QStringLiteral("rejected"),QStringLiteral("stale"),QStringLiteral("duplicate"),QStringLiteral("wrong-key"),QStringLiteral("old-revision")}) {
            prepare(); QVariantList response{settingOk}; QVariantMap item=secretOk;
            if (error=="rejected" || error=="stale") item.insert("status",error);
            if (error=="wrong-key") item.insert("key","other");
            if (error=="old-revision") item.insert("revision",4);
            if (error!="missing") response << item;
            if (error=="duplicate") response << item;
            QVERIFY(!controller.applyDocResults(response)); QVERIFY(db.setting("cloud.settingsRevision").isEmpty()); QVERIFY(db.setting("cloud.secretsRevision").isEmpty());
        }
        for (const QString kind : {QStringLiteral("settings"),QStringLiteral("secrets")}) {
            QSqlQuery fault(db.connection());
            QVERIFY(fault.exec(QStringLiteral("CREATE TRIGGER reject_document_revision BEFORE INSERT ON app_setting WHEN NEW.key='cloud.%1Revision' BEGIN SELECT RAISE(ABORT,'simulated'); END").arg(kind)));
            prepare();
            if (kind=="settings") controller.m_docSnapshots.remove(secretKey); else controller.m_docSnapshots.remove(settingKey);
            QVERIFY(!controller.applyDocResults(kind=="settings" ? QVariantList{settingOk} : QVariantList{secretOk}));
            QVERIFY(db.setting(QStringLiteral("cloud.%1Fingerprint").arg(kind)).isEmpty());
            QVERIFY(db.setting(QStringLiteral("cloud.%1Revision").arg(kind)).isEmpty());
            QVERIFY(fault.exec(QStringLiteral("DROP TRIGGER reject_document_revision")));
        }
        prepare(); QVERIFY(controller.applyDocResults({settingOk,secretOk}));
        QCOMPARE(db.setting("cloud.settingsRevision"),QString("3")); QCOMPARE(db.setting("cloud.settingsFingerprint"),QString("settings-hash"));
        QCOMPARE(db.setting("cloud.secretsRevision"),QString("5")); QCOMPARE(db.setting("cloud.secretsFingerprint"),QString("secrets-hash"));
    }

    void remoteDeletionConflictRequiresExplicitGuardedChoice()
    {
        for (int choice : {0,1,2,3,4,5}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
            const auto id=db.insertQso(qso("K1CONFLICT","120000","Local edit"),"manual").id; QVERIFY(id>0); const QString uuid=db.meta(id)->uuid;
            QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int pulls=0;
            connect(&server,&QTcpServer::newConnection,&server,[&] {
                while(auto *client=server.nextPendingConnection()) {
                    connect(client,&QTcpSocket::readyRead,client,[&,client] {
                        QByteArray request=client->property("request").toByteArray()+client->readAll(); client->setProperty("request",request);
                        const int end=request.indexOf("\r\n\r\n"); if(end<0) return;
                        const auto match=QRegularExpression(QStringLiteral("(?i)content-length: ([0-9]+)")).match(QString::fromLatin1(request.left(end)));
                        const int length=match.hasMatch()?match.captured(1).toInt():0; if(request.size()<end+4+length) return;
                        const QByteArray line=request.left(request.indexOf("\r\n")); QJsonObject response;
                        if(line.contains("/v1/auth/token")) response={{"token","fake-token"},{"callsign","K1TEST"}};
                        else if(line.contains("/v1/sync/pull")) { ++pulls; const bool changed=choice==3 && pulls>1;
                            if (choice==5 && pulls==2) response={{"qsos",QJsonArray{QJsonObject{{"uuid",uuid},{"revision",9},{"deleted",true}}}},{"docs",QJsonArray{}},{"cursor",0},{"more",true}};
                            else if (choice==4 && pulls==2) response={{"qsos",QJsonArray{}},{"docs",QJsonArray{}},{"cursor",5},{"more",true}};
                            else response={{"qsos",QJsonArray{QJsonObject{{"uuid",uuid},{"revision",changed?10:9},{"deleted",!changed},{"fields",QJsonObject{}}}}},{"docs",QJsonArray{}},{"cursor",changed?10:9},{"more",false}}; }
                        client->write(okJson(QJsonDocument(response).toJson(QJsonDocument::Compact))); client->disconnectFromHost();
                    }); connect(client,&QTcpSocket::disconnected,client,&QObject::deleteLater);
                }
            });
            decolog::app::CloudController::Context ctx; ctx.db=&db; decolog::app::CloudController controller(std::move(ctx));
            controller.overrideServer(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())); controller.login("K1TEST","password123");
            QTRY_VERIFY_WITH_TIMEOUT(pulls==1 && !controller.busy(),10000);
            QVERIFY(!controller.remoteDeletionConflict().isEmpty()); QCOMPARE(db.qsoCount(),qint64(1)); QVERIFY(db.meta(id)->dirty);
            QVERIFY(db.syncState("K1TEST").value("cursor").toString()!="9");
            if(choice==2) { auto edited=*db.record(id); edited.set("NAME","Later edit"); QCOMPARE(db.updateQso(id,edited).status,InsertResult::Status::Inserted); }
            if(choice==1) {
                QSqlQuery fault(db.connection()); QVERIFY(fault.exec(QStringLiteral("CREATE TRIGGER fail_conflict_delete BEFORE UPDATE OF revision ON qso WHEN NEW.revision=9 BEGIN SELECT RAISE(ABORT,'simulated'); END")));
                controller.resolveRemoteDeletion(false); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),10000); QVERIFY(!db.meta(id)->deleted); QVERIFY(db.meta(id)->dirty); QCOMPARE(db.qsoCount(),qint64(1)); QVERIFY(db.history(id).isEmpty());
                QVERIFY(fault.exec(QStringLiteral("DROP TRIGGER fail_conflict_delete"))); controller.syncNow();
                QTRY_VERIFY_WITH_TIMEOUT(pulls>=3 && !controller.busy(),10000); QVERIFY(!controller.remoteDeletionConflict().isEmpty());
            }
            controller.resolveRemoteDeletion(choice==0 || choice==2 || choice==4); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),10000);
            if(choice==0 || choice==4) { if(choice==4) QCOMPARE(pulls,3); QVERIFY(!db.meta(id)->deleted); QVERIFY(db.meta(id)->dirty); QCOMPARE(db.meta(id)->revision,10); QCOMPARE(db.record(id)->value("NAME"),QString("Local edit")); }
            else if(choice==1) { QVERIFY(db.meta(id)->deleted); QVERIFY(!db.meta(id)->dirty); QCOMPARE(db.meta(id)->revision,9); QCOMPARE(db.qsoCount(),qint64(0)); bool preserved=false; for(const auto& h:db.history(id)) if(h.record.value("NAME")=="Local edit") preserved=true; QVERIFY(preserved); }
            else if(choice==2) { QVERIFY(!db.meta(id)->deleted); QVERIFY(db.meta(id)->dirty); QCOMPARE(db.record(id)->value("NAME"),QString("Later edit")); QVERIFY(controller.status().contains("changed")); }
            else { QVERIFY(!db.meta(id)->deleted); QVERIFY(db.meta(id)->dirty); QCOMPARE(db.record(id)->value("NAME"),QString("Local edit")); QVERIFY(controller.status().contains("remote QSO changed")); if(choice==5) QCOMPARE(pulls,2); }
        }
    }

    void pullRejectsMalformedPages()
    {
        for (const QByteArray &body : {QByteArray("{}"), QByteArray("{\"qsos\":[],\"docs\":[],\"cursor\":0}"),
                QByteArray("{\"qsos\":{},\"docs\":[],\"cursor\":0,\"more\":false}"),
                QByteArray("{\"qsos\":[],\"docs\":[],\"cursor\":-1,\"more\":false}"),
                QByteArray("{\"qsos\":[],\"docs\":[],\"cursor\":1.5,\"more\":false}"),
                QByteArray("{\"qsos\":[42],\"docs\":[],\"cursor\":1,\"more\":false}"),
                QByteArray("{\"qsos\":[{\"uuid\":\"x\",\"deleted\":true}],\"docs\":[],\"cursor\":1,\"more\":false}"),
                QByteArray("{\"qsos\":[{\"uuid\":\"x\",\"revision\":2147483648,\"deleted\":true}],\"docs\":[],\"cursor\":1,\"more\":false}"),
                QByteArray("{\"qsos\":[{\"uuid\":\"x\",\"revision\":1,\"deleted\":false,\"fields\":[]}],\"docs\":[],\"cursor\":1,\"more\":false}"),
                QByteArray("{\"qsos\":[{\"uuid\":\"x\",\"revision\":1,\"deleted\":\"false\",\"fields\":{}}],\"docs\":[],\"cursor\":1,\"more\":false}")}) {
            FakeServer server(okJson(body)); CloudSync sync; sync.setServer(server.url()); sync.setToken("synthetic");
            QSignalSpy received(&sync,&CloudSync::pulled); QSignalSpy failures(&sync,&CloudSync::failed);
            sync.pull(0); QTRY_COMPARE_WITH_TIMEOUT(failures.size(),1,3000); QCOMPARE(received.size(),0);
        }
        FakeServer server(okJson("{\"qsos\":[],\"docs\":[],\"cursor\":0,\"more\":false}"));
        CloudSync sync; sync.setServer(server.url()); sync.setToken("synthetic");
        QSignalSpy received(&sync,&CloudSync::pulled); QSignalSpy failures(&sync,&CloudSync::failed);
        sync.pull(0); QTRY_COMPARE_WITH_TIMEOUT(received.size(),1,3000); QCOMPARE(failures.size(),0);
    }

    void stalledPullPageDoesNotApplyOrAdvance()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int pulls=0;
        connect(&server,&QTcpServer::newConnection,&server,[&] { while (auto *client=server.nextPendingConnection()) {
            connect(client,&QTcpSocket::readyRead,client,[&,client] {
                QByteArray request=client->property("request").toByteArray()+client->readAll(); client->setProperty("request",request);
                const int end=request.indexOf("\r\n\r\n"); if(end<0) return;
                const auto match=QRegularExpression(QStringLiteral("(?i)content-length: ([0-9]+)")).match(QString::fromLatin1(request.left(end)));
                const int length=match.hasMatch()?match.captured(1).toInt():0; if(request.size()<end+4+length) return;
                const QByteArray line=request.left(request.indexOf("\r\n")); QJsonObject response;
                if(line.contains("/v1/auth/token")) response={{"token","fake-token"},{"callsign","K1TEST"}};
                else if(line.contains("/v1/sync/pull")) { ++pulls;
                    const QJsonObject fields{{"CALL","K1PAGE"},{"QSO_DATE","20260918"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"}};
                    response={{"qsos",QJsonArray{QJsonObject{{"uuid","stalled-page"},{"revision",1},{"deleted",false},{"fields",fields}}}},{"docs",QJsonArray{}},{"cursor",0},{"more",pulls==1}};
                } else response={{"results",QJsonArray{}},{"docResults",QJsonArray{}},{"cursor",0}};
                client->write(okJson(QJsonDocument(response).toJson(QJsonDocument::Compact))); client->disconnectFromHost();
            }); connect(client,&QTcpSocket::disconnected,client,&QObject::deleteLater);
        }});
        decolog::app::CloudController::Context ctx; ctx.db=&db; decolog::app::CloudController controller(std::move(ctx));
        controller.overrideServer(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())); controller.login("K1TEST","password123");
        QTRY_VERIFY_WITH_TIMEOUT(pulls>=1 && !controller.busy(),10000);
        QCOMPARE(pulls,1); QCOMPARE(db.qsoCount(),qint64(0));
        QVERIFY(db.syncState("K1TEST").value("cursor").toLongLong()==0);
        QVERIFY(controller.status().contains("download could not be fully saved"));
    }

    void remoteRestoreMakesDeletedQsoVisibleAndPreservesHistory()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto id=db.insertQso(qso("K1REST", "120000", "Local edit"),"manual").id; QVERIFY(id>0);
        const QString uuid=db.meta(id)->uuid; QVERIFY(db.markSynced(id,1));
        QCOMPARE(db.applyRemote({{"uuid",uuid},{"revision",9},{"deleted",true}}),LogDatabase::RemoteResult::Deleted);
        QVERIFY(db.meta(id)->deleted); QCOMPARE(db.qsoCount(),qint64(0)); QVERIFY(!db.history(id).isEmpty());
        const QVariantMap restored{{"uuid",uuid},{"revision",10},{"deleted",false},{"fields",QVariantMap{{"CALL","K1REST"},{"QSO_DATE","20260918"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"},{"NAME","Remote restore"}}}};
        QCOMPARE(db.applyRemote(restored),LogDatabase::RemoteResult::Updated);
        QVERIFY(!db.meta(id)->deleted); QVERIFY(!db.meta(id)->dirty); QCOMPARE(db.qsoCount(),qint64(1)); QCOMPARE(db.record(id)->value("NAME"),QString("Remote restore"));
        bool preserved=false; for(const auto& h:db.history(id)) if(h.record.value("NAME")=="Local edit") preserved=true; QVERIFY(preserved);
        QCOMPARE(db.applyRemote({{"uuid",uuid},{"revision",11},{"deleted",true}}),LogDatabase::RemoteResult::Deleted);
        QCOMPARE(db.applyRemote({{"uuid",uuid},{"revision",12},{"deleted",true}}),LogDatabase::RemoteResult::Deleted);
        QCOMPARE(db.meta(id)->revision,12); QVERIFY(db.meta(id)->deleted);
        const auto history=db.history(id); QVERIFY(!history.isEmpty());
        QSqlQuery fault(db.connection()); QVERIFY(fault.exec(QStringLiteral("CREATE TRIGGER reject_undelete BEFORE UPDATE OF deleted ON qso WHEN NEW.deleted=0 BEGIN SELECT RAISE(ABORT,'simulated'); END")));
        QCOMPARE(db.restoreRevision(id,history.first().id).status,InsertResult::Status::Error); QVERIFY(db.meta(id)->deleted); QCOMPARE(db.meta(id)->revision,12);
        QVERIFY(fault.exec(QStringLiteral("DROP TRIGGER reject_undelete")));
        QCOMPARE(db.restoreRevision(id,history.first().id).status,InsertResult::Status::Inserted);
        QVERIFY(!db.meta(id)->deleted); QVERIFY(db.meta(id)->dirty); QCOMPARE(db.qsoCount(),qint64(1));
    }

    void staleUploadStaysDirtyUntilRemoteCanBeReviewed()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto id=db.insertQso(qso("K1LOCAL", "120000", "Local edit"),"manual").id; QVERIFY(id>0);
        const QString uuid=db.meta(id)->uuid; QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int pushes=0, pulls=0;
        connect(&server,&QTcpServer::newConnection,&server,[&] {
            while (auto *client=server.nextPendingConnection()) {
                connect(client,&QTcpSocket::readyRead,client,[&,client] {
                    QByteArray request=client->property("request").toByteArray()+client->readAll(); client->setProperty("request",request);
                    const int end=request.indexOf("\r\n\r\n"); if(end<0) return;
                    const auto match=QRegularExpression(QStringLiteral("(?i)content-length: ([0-9]+)")).match(QString::fromLatin1(request.left(end)));
                    const int length=match.hasMatch()?match.captured(1).toInt():0; if(request.size()<end+4+length) return;
                    const QByteArray line=request.left(request.indexOf("\r\n")); QJsonObject response;
                    if(line.contains("/v1/auth/token")) response={{"token","fake-token"},{"callsign","K1TEST"}};
                    else if(line.contains("/v1/sync/pull")) {
                        ++pulls; QJsonArray remote;
                        if(pushes>0) remote.append(QJsonObject{{"uuid",uuid},{"revision",9},{"deleted",false},{"fields",QJsonObject{{"CALL","K1LOCAL"},{"QSO_DATE","20260918"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"},{"NAME","Remote edit"}}}});
                        response={{"qsos",remote},{"docs",QJsonArray{}},{"cursor",pushes>0?1:0},{"more",false}};
                    } else if(line.contains("/v1/sync/push")) {
                        ++pushes; const auto payload=QJsonDocument::fromJson(request.mid(end+4,length)).object(); QJsonArray results,docs;
                        for(const auto& item:payload.value("qsos").toArray()) { const auto d=item.toObject(); results.append(QJsonObject{{"uuid",d.value("uuid")},{"revision",9},{"status","stale"}}); }
                        for(const auto& item:payload.value("docs").toArray()) { const auto d=item.toObject(); docs.append(QJsonObject{{"kind",d.value("kind")},{"key",d.value("key")},{"revision",d.value("revision")},{"status","applied"}}); }
                        response={{"results",results},{"docResults",docs},{"cursor",1}};
                    }
                    client->write(okJson(QJsonDocument(response).toJson(QJsonDocument::Compact))); client->disconnectFromHost();
                }); connect(client,&QTcpSocket::disconnected,client,&QObject::deleteLater);
            }
        });
        decolog::app::CloudController::Context ctx; ctx.db=&db; decolog::app::CloudController controller(std::move(ctx));
        controller.overrideServer(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())); controller.login("K1TEST","password123");
        QTRY_VERIFY_WITH_TIMEOUT(pushes==1 && !controller.busy(),10000);
        QVERIFY(db.meta(id)->dirty); QCOMPARE(db.record(id)->value("NAME"),QString("Local edit")); QVERIFY(controller.status().contains("newer remote QSO"));
        controller.syncNow(); QTRY_VERIFY_WITH_TIMEOUT(pulls>=2 && !controller.busy(),10000);
        QCOMPARE(db.record(id)->value("NAME"),QString("Remote edit")); bool found=false;
        for(const auto& h:db.history(id)) if(h.record.value("NAME")=="Local edit") found=true;
        QVERIFY(found); QVERIFY(!db.meta(id)->dirty);
    }

    void pushCursorDoesNotSkipConcurrentRemoteChanges()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        QVERIFY(db.insertQso(qso("K1LOCAL"),"manual").id>0);
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int pulls=0, pushes=0; QList<int> sinceValues;
        connect(&server,&QTcpServer::newConnection,&server,[&] {
            while (auto *client=server.nextPendingConnection()) {
                connect(client,&QTcpSocket::readyRead,client,[&,client] {
                    QByteArray request=client->property("request").toByteArray()+client->readAll(); client->setProperty("request",request);
                    const int end=request.indexOf("\r\n\r\n"); if(end<0) return;
                    const auto match=QRegularExpression(QStringLiteral("(?i)content-length: ([0-9]+)")).match(QString::fromLatin1(request.left(end)));
                    const int length=match.hasMatch()?match.captured(1).toInt():0; if(request.size()<end+4+length) return;
                    const QByteArray line=request.left(request.indexOf("\r\n")); QJsonObject response;
                    if(line.contains("/v1/auth/token")) response={{"token","fake-token"},{"callsign","K1TEST"}};
                    else if(line.contains("/v1/sync/pull")) {
                        ++pulls; const auto sinceMatch=QRegularExpression(QStringLiteral("[?&]since=([0-9]+)")).match(QString::fromLatin1(line));
                        const int since=sinceMatch.hasMatch()?sinceMatch.captured(1).toInt():-1; sinceValues << since;
                        QJsonArray remote;
                        if(pushes>0 && since<1) remote.append(QJsonObject{{"uuid","remote-change"},{"revision",1},{"deleted",false},{"fields",QJsonObject{{"CALL","K2REMOTE"},{"QSO_DATE","20260918"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"}}}});
                        response={{"qsos",remote},{"docs",QJsonArray{}},{"cursor",pushes>0?2:0},{"more",false}};
                    } else if(line.contains("/v1/sync/push")) {
                        ++pushes; const auto payload=QJsonDocument::fromJson(request.mid(end+4,length)).object(); QJsonArray results, docs;
                        for(const auto& item:payload.value("qsos").toArray()) { const auto d=item.toObject(); results.append(QJsonObject{{"uuid",d.value("uuid")},{"revision",d.value("revision")},{"status","applied"}}); }
                        for(const auto& item:payload.value("docs").toArray()) { const auto d=item.toObject(); docs.append(QJsonObject{{"kind",d.value("kind")},{"key",d.value("key")},{"revision",d.value("revision")},{"status","applied"}}); }
                        response={{"results",results},{"docResults",docs},{"cursor",2}};
                    }
                    client->write(okJson(QJsonDocument(response).toJson(QJsonDocument::Compact))); client->disconnectFromHost();
                }); connect(client,&QTcpSocket::disconnected,client,&QObject::deleteLater);
            }
        });
        decolog::app::CloudController::Context ctx; ctx.db=&db; decolog::app::CloudController controller(std::move(ctx));
        controller.overrideServer(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())); controller.login("K1TEST","password123");
        QTRY_VERIFY_WITH_TIMEOUT(pushes>=1 && pulls>=2 && !controller.busy(),10000);
        QCOMPARE(sinceValues.at(1),0); QVERIFY(db.idForUuid("remote-change")>0); QCOMPARE(db.qsoCount(),qint64(2));
        QCOMPARE(db.syncState("K1TEST").value("cursor").toString(),QString("2"));
    }

    void controllerRepushesEditMadeDuringHttpUpload()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto inserted=db.insertQso(qso("K1ABC"),"manual"); QVERIFY(inserted.id>0);
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0));
        int pushes=0; QStringList comments; bool editedOk=false;
        connect(&server,&QTcpServer::newConnection,&server,[&] {
            while (auto *client=server.nextPendingConnection()) {
                connect(client,&QTcpSocket::readyRead,client,[&,client] {
                    QByteArray request=client->property("request").toByteArray()+client->readAll(); client->setProperty("request",request);
                    const int end=request.indexOf("\r\n\r\n"); if (end<0) return;
                    const auto match=QRegularExpression(QStringLiteral("(?i)content-length: ([0-9]+)"))
                        .match(QString::fromLatin1(request.left(end)));
                    const int length=match.hasMatch() ? match.captured(1).toInt() : 0;
                    if (request.size()<end+4+length) return;
                    const QByteArray path=request.left(request.indexOf("\r\n")); QJsonObject response;
                    if (path.contains("/v1/auth/token")) response={{"token","fake-token"},{"callsign","K1TEST"}};
                    else if (path.contains("/v1/sync/pull")) response={{"qsos",QJsonArray{}},{"docs",QJsonArray{}},{"cursor",0},{"more",false}};
                    else if (path.contains("/v1/sync/push")) {
                        const auto payload=QJsonDocument::fromJson(request.mid(end+4,length)).object(); const auto qsos=payload.value("qsos").toArray();
                        QJsonArray results;
                        for (const auto& item:qsos) {
                            const auto sent=item.toObject(); comments << sent.value("fields").toObject().value("COMMENT").toString();
                            if (pushes==0) { auto changed=*db.record(inserted.id); changed.set("COMMENT","late edit"); editedOk=db.updateQso(inserted.id,changed).status==InsertResult::Status::Inserted; }
                            results.append(QJsonObject{{"uuid",sent.value("uuid")},{"status","applied"},{"revision",sent.value("revision")}});
                        }
                        QJsonArray docResults;
                        for (const auto& item:payload.value("docs").toArray()) { const auto d=item.toObject(); docResults.append(QJsonObject{{"kind",d.value("kind")},{"key",d.value("key")},{"revision",d.value("revision")},{"status","applied"}}); }
                        ++pushes; response={{"results",results},{"docResults",docResults},{"cursor",0}};
                    } else response={};
                    client->write(okJson(QJsonDocument(response).toJson(QJsonDocument::Compact))); client->disconnectFromHost();
                });
                connect(client,&QTcpSocket::disconnected,client,&QObject::deleteLater);
            }
        });
        decolog::app::CloudController::Context ctx; ctx.db=&db; decolog::app::CloudController controller(std::move(ctx));
        controller.overrideServer(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
        controller.login("K1TEST","password123"); QTRY_VERIFY_WITH_TIMEOUT(pushes>=2,10000);
        QVERIFY(editedOk); QVERIFY(comments.size()>=2); QCOMPARE(comments.at(0),QString()); QCOMPARE(comments.at(1),QString("late edit"));
        QCOMPARE(db.record(inserted.id)->value("COMMENT"),QString("late edit"));
    }

    void controllerRejectsPullAfterLogOrTargetChanges()
    {
        for (bool changeLog : {true,false}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("first.sqlite")));
            QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); bool switched=false;
            decolog::app::CloudController* controllerPtr=nullptr;
            connect(&server,&QTcpServer::newConnection,&server,[&] {
                while (auto *client=server.nextPendingConnection()) {
                    connect(client,&QTcpSocket::readyRead,client,[&,client] {
                        QByteArray request=client->property("request").toByteArray()+client->readAll(); client->setProperty("request",request);
                        const int end=request.indexOf("\r\n\r\n"); if (end<0) return;
                        const auto match=QRegularExpression(QStringLiteral("(?i)content-length: ([0-9]+)")).match(QString::fromLatin1(request.left(end)));
                        const int length=match.hasMatch() ? match.captured(1).toInt() : 0; if (request.size()<end+4+length) return;
                        const QByteArray line=request.left(request.indexOf("\r\n")); QJsonObject response;
                        if (line.contains("/v1/auth/token")) response={{"token","fake-token"},{"callsign","K1TEST"}};
                        else if (line.contains("/v1/sync/pull")) {
                            if (changeLog) { db.close(); switched=db.open(dir.filePath("second.sqlite")); }
                            else { controllerPtr->setSharedLog("K2CLUB"); switched=true; }
                            const QJsonObject fields{{"CALL","K1REMOTE"},{"QSO_DATE","20260918"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"}};
                            const QJsonObject remote{{"uuid","11111111-1111-1111-1111-111111111111"},{"revision",1},{"deleted",false},{"fields",fields}};
                            response={{"qsos",QJsonArray{remote}},{"docs",QJsonArray{}},{"cursor",42},{"more",false}};
                        }
                        client->write(okJson(QJsonDocument(response).toJson(QJsonDocument::Compact))); client->disconnectFromHost();
                    }); connect(client,&QTcpSocket::disconnected,client,&QObject::deleteLater);
                }
            });
            decolog::app::CloudController::Context ctx; ctx.db=&db; decolog::app::CloudController controller(std::move(ctx)); controllerPtr=&controller;
            controller.overrideServer(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())); controller.login("K1TEST","password123");
            QTRY_VERIFY_WITH_TIMEOUT(switched && !controller.busy(),10000);
            QCOMPARE(db.qsoCount(),qint64(0));
            QVERIFY2(controller.status().contains("changed during download"),qPrintable(controller.status())); QVERIFY(db.syncState(changeLog ? "K1TEST" : "log:K2CLUB").value("cursor").toString()!="42");
        }
    }

    void controllerRetriesFailedPullWithoutAdvancingCursor()
    {
        for (int failure : {0, 1, 2}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
            QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost, 0)); int pulls = 0;
            QSqlQuery query(db.connection());
            if (failure == 2) QVERIFY(query.exec(QStringLiteral("CREATE TRIGGER reject_cursor BEFORE INSERT ON sync_state BEGIN SELECT RAISE(ABORT, 'simulated'); END")));
            connect(&server, &QTcpServer::newConnection, &server, [&] {
                while (auto *client = server.nextPendingConnection()) {
                    connect(client, &QTcpSocket::readyRead, client, [&, client] {
                        QByteArray request=client->property("request").toByteArray()+client->readAll(); client->setProperty("request",request);
                        const int end=request.indexOf("\r\n\r\n"); if (end<0) return;
                        const auto match=QRegularExpression(QStringLiteral("(?i)content-length: ([0-9]+)")).match(QString::fromLatin1(request.left(end)));
                        const int length=match.hasMatch() ? match.captured(1).toInt() : 0; if (request.size()<end+4+length) return;
                        const QByteArray line=request.left(request.indexOf("\r\n")); QJsonObject response;
                        if (line.contains("/v1/auth/token")) response={{"token","fake-token"},{"callsign","K1TEST"}};
                        else if (line.contains("/v1/sync/pull")) {
                            ++pulls;
                            const QJsonObject fields{{"CALL","K1REMOTE"},{"QSO_DATE","20260918"},{"TIME_ON","120000"},{"BAND","20m"},{"MODE","CW"}};
                            const QJsonObject remote{{"uuid","11111111-1111-1111-1111-111111111111"},{"revision",1},{"deleted",false},{"fields",fields}};
                            QJsonArray qsos{remote}, docs;
                            if (pulls==1 && failure==0) qsos.append(QJsonObject{{"uuid",""}});
                            if (pulls==1 && failure==1) docs.append(QJsonObject{{"kind","profile"},{"key",""}});
                            response={{"qsos",qsos},{"docs",docs},{"cursor",42},{"more",false}};
                        } else if (line.contains("/v1/sync/push")) response={{"results",QJsonArray{}},{"docResults",QJsonArray{}},{"cursor",42}};
                        client->write(okJson(QJsonDocument(response).toJson(QJsonDocument::Compact))); client->disconnectFromHost();
                    }); connect(client,&QTcpSocket::disconnected,client,&QObject::deleteLater);
                }
            });
            decolog::app::CloudController::Context ctx; ctx.db=&db; decolog::app::CloudController controller(std::move(ctx));
            controller.overrideServer(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())); controller.login("K1TEST","password123");
            QTRY_VERIFY_WITH_TIMEOUT(pulls==1 && !controller.busy(),10000);
            QVERIFY2(controller.status().contains(failure==0 ? "Invalid Cloud download response" : "could not be fully saved"), qPrintable(controller.status()));
            QVERIFY(db.syncState("K1TEST").value("cursor").toString() != "42"); QCOMPARE(db.qsoCount(),qint64(failure==0 ? 0 : 1));
            if (failure==2) QVERIFY(query.exec(QStringLiteral("DROP TRIGGER reject_cursor")));
            controller.syncNow(); QTRY_VERIFY_WITH_TIMEOUT(pulls>=2 && !controller.busy(),10000);
            QCOMPARE(db.syncState("K1TEST").value("cursor").toString(),QString("42")); QCOMPARE(db.qsoCount(),qint64(1));
        }
    }

    void cloudPasswordsDoNotReplaceExistingWithoutConsent()
    {
        if (!vault::available()) QSKIP("OpenSSL vault unavailable");
        QSettings settings; const QString toggle=QStringLiteral("cloud/syncSecrets"); const bool had=settings.contains(toggle); const QVariant old=settings.value(toggle);
        const auto restore=qScopeGuard([&] { QSettings s; if(had) s.setValue(toggle,old); else s.remove(toggle); s.sync(); });
        settings.setValue(toggle,true); settings.sync();
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        CredentialStore store(QStringLiteral("fixture")); QList<std::function<void(bool)>> writes;
        store.m_writeBackendForTest=[&](const QString&,const QString&,const QString&,std::function<void(bool)> done) { writes.append(std::move(done)); };
        decolog::app::CloudController::Context ctx; ctx.db=&db; ctx.credentials=&store; decolog::app::CloudController controller(std::move(ctx));
        controller.m_callsign="K1TEST"; controller.m_token="test"; controller.m_cycleLog=db.sessionToken(); controller.m_vaultKey=vault::deriveKey("test-password","K1TEST");
        controller.m_secrets.insert("qrz",QVariantMap{{"account","local-account"},{"secret","local-value"}});
        const QJsonObject entries{{"qrz",QJsonObject{{"account","remote-account"},{"secret","remote-value"}}}};
        const QString sealed=vault::seal(controller.m_vaultKey,QJsonDocument(entries).toJson(QJsonDocument::Compact));
        QVariantMap doc{{"revision",11},{"data",QVariantMap{{"sealed",sealed}}}};
        using Result=decolog::app::CloudController::SecretApplyResult;
        QCOMPARE(controller.applyRemoteSecrets(doc),Result::Failed); QVERIFY(writes.isEmpty()); QVERIFY(controller.passwordImportPending());
        QCOMPARE(controller.m_secrets.value("qrz").toMap().value("secret").toString(),QString("local-value"));
        controller.retryPasswordImport(); QVERIFY(!controller.passwordImportPending());
        const QJsonObject replacement{{"qrz",QJsonObject{{"account","other-account"},{"secret","other-value"}}}};
        const QString changedSealed=vault::seal(controller.m_vaultKey,QJsonDocument(replacement).toJson(QJsonDocument::Compact));
        QVariantMap changed=doc; changed.insert("data",QVariantMap{{"sealed",changedSealed}});
        QCOMPARE(controller.applyRemoteSecrets(changed),Result::Failed); QVERIFY(writes.isEmpty()); QVERIFY(controller.passwordImportPending());
        controller.retryPasswordImport();
        QVariantMap later=doc; later.insert("revision",12); QCOMPARE(controller.applyRemoteSecrets(later),Result::Failed); QVERIFY(writes.isEmpty()); QVERIFY(controller.passwordImportPending());
        controller.retryPasswordImport(); QCOMPARE(controller.applyRemoteSecrets(later),Result::Failed); QCOMPARE(writes.size(),1);
        writes.takeFirst()(true); QCOMPARE(db.setting("cloud.secretsRevision"),QString("12")); QVERIFY(!controller.passwordImportPending());
        QCOMPARE(controller.m_secrets.value("qrz").toMap().value("secret").toString(),QString("remote-value"));
    }

    void cloudPasswordCrashRecovery()
    {
        if (!vault::available()) QSKIP("OpenSSL vault unavailable");
        const QString childPath=qEnvironmentVariable("DECOLOG_PASSWORD_CRASH_TEST_PATH");
        if (!childPath.isEmpty()) {
            QSettings::setDefaultFormat(QSettings::IniFormat);
            QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,QFileInfo(childPath).absolutePath());
            QCoreApplication::setOrganizationName("DecoDXLog-crash-fixture"); QCoreApplication::setApplicationName("cloud-test");
            QSettings().setValue("cloud/syncSecrets",true);
            LogDatabase db; QVERIFY(db.open(childPath)); CredentialStore store(QStringLiteral("simulated")); int started=0;
            store.m_writeBackendForTest=[&](const QString&,const QString&,const QString&,std::function<void(bool)>) { ++started; };
            decolog::app::CloudController::Context ctx; ctx.db=&db; ctx.credentials=&store; decolog::app::CloudController controller(std::move(ctx));
            controller.m_cycleLog=db.sessionToken(); controller.m_callsign="K1TEST"; controller.m_token="fixture";
            controller.m_vaultKey=vault::deriveKey("test-password","K1TEST");
            const QJsonObject entries{{"qrz",QJsonObject{{"account","K1TEST"},{"secret","synthetic-value"}}}};
            const auto sealed=vault::seal(controller.m_vaultKey,QJsonDocument(entries).toJson(QJsonDocument::Compact));
            QCOMPARE(controller.applyRemoteSecrets({{"revision",7},{"data",QVariantMap{{"sealed",sealed}}}}),decolog::app::CloudController::SecretApplyResult::Failed);
            QCOMPARE(started,1); std::fputs("CRASH_FIXTURE_READY\n",stdout); std::fflush(stdout);
            QEventLoop loop; loop.exec(); QFAIL("child must be terminated by parent");
        }
        QTemporaryDir dir; QVERIFY(dir.isValid()); const QString path=dir.filePath("crash.sqlite");
        QProcess child; auto env=QProcessEnvironment::systemEnvironment(); env.insert("DECOLOG_PASSWORD_CRASH_TEST_PATH",path); child.setProcessEnvironment(env);
        child.start(QCoreApplication::applicationFilePath(),{QStringLiteral("cloudPasswordCrashRecovery")}); QVERIFY(child.waitForStarted(5000));
        QByteArray output; QElapsedTimer timer; timer.start();
        while (!output.contains("CRASH_FIXTURE_READY") && timer.elapsed()<10000 && child.state()!=QProcess::NotRunning) {
            child.waitForReadyRead(500); output+=child.readAllStandardOutput();
        }
        if (!output.contains("CRASH_FIXTURE_READY")) { child.kill(); child.waitForFinished(5000); QFAIL(qPrintable(QString::fromUtf8(output+child.readAllStandardError()))); }
        child.kill(); QVERIFY(child.waitForFinished(5000)); QCOMPARE(child.exitStatus(),QProcess::CrashExit);
        LogDatabase db; QVERIFY2(db.open(path),qPrintable(db.lastError())); CredentialStore store(QStringLiteral("simulated"));
        decolog::app::CloudController::Context ctx; ctx.db=&db; ctx.credentials=&store; decolog::app::CloudController controller(std::move(ctx)); controller.m_callsign="K1TEST";
        QVERIFY(controller.passwordImportPending()); QVERIFY(db.setting("cloud.secretsRevision").isEmpty());
        QSqlQuery query(db.connection()); QVERIFY(query.exec("SELECT value FROM app_setting WHERE key LIKE 'cloud.passwordImportPending.%'") && query.next());
        QVERIFY(query.value(0).toString().startsWith(QStringLiteral("7:"))); QCOMPARE(query.value(0).toString().size(),66); QVERIFY(!query.value(0).toString().contains("synthetic-value"));
        controller.retryPasswordImport(); QVERIFY(!controller.passwordImportPending());
    }

    void cloudSecretsAwaitAllKeychainResults()
    {
        if (!vault::available()) QSKIP("OpenSSL vault unavailable");
        QSettings settings; const QString settingKey=QStringLiteral("cloud/syncSecrets"); const bool had=settings.contains(settingKey); const QVariant old=settings.value(settingKey);
        const auto restore=qScopeGuard([&] { QSettings s; if(had) s.setValue(settingKey,old); else s.remove(settingKey); s.sync(); });
        settings.setValue(settingKey,true); settings.sync();
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("first.sqlite")));
        CredentialStore store(QStringLiteral("test-only")); QList<std::function<void(bool)>> completions; QStringList services;
        store.m_writeBackendForTest=[&](const QString& service,const QString&,const QString&,std::function<void(bool)> done) { services.append(service); completions.append(std::move(done)); };
        decolog::app::CloudController::Context ctx; ctx.db=&db; ctx.credentials=&store; decolog::app::CloudController controller(std::move(ctx));
        controller.m_cycleLog=db.sessionToken(); controller.m_callsign="K1TEST"; controller.m_token="test-token";
        controller.m_vaultKey=vault::deriveKey("test-password","K1TEST"); QVERIFY(!controller.m_vaultKey.isEmpty());
        const QJsonObject entries{{"qrz",QJsonObject{{"account","K1TEST"},{"secret","test-secret-a"}}},{"lotw",QJsonObject{{"account","K1TEST"},{"secret","test-secret-b"}}}};
        const QString sealed=vault::seal(controller.m_vaultKey,QJsonDocument(entries).toJson(QJsonDocument::Compact)); QVERIFY(!sealed.isEmpty());
        const QVariantMap doc{{"revision",7},{"data",QVariantMap{{"sealed",sealed}}}};
        using Result=decolog::app::CloudController::SecretApplyResult;
        QSqlQuery checkpoint(db.connection());
        QVERIFY(checkpoint.exec(QStringLiteral("CREATE TRIGGER reject_password_checkpoint BEFORE INSERT ON app_setting WHEN NEW.key LIKE 'cloud.passwordImportPending.%' BEGIN SELECT RAISE(ABORT,'simulated'); END")));
        QCOMPARE(controller.applyRemoteSecrets(doc),Result::Failed); QVERIFY(completions.isEmpty());
        QVERIFY(checkpoint.exec(QStringLiteral("DROP TRIGGER reject_password_checkpoint")));
        QCOMPARE(controller.applyRemoteSecrets(doc),Result::Failed); QCOMPARE(completions.size(),2);
        QSignalSpy finished(&store,&CredentialStore::finished); const auto before=store.generation(services.first());
        store.save(services.first(),"local","new-value"); QCOMPARE(completions.size(),2); QCOMPARE(store.generation(services.first()),before);
        QVERIFY(!finished.isEmpty()); QCOMPARE(finished.last().at(1).toBool(),false);
        QVERIFY(db.setting("cloud.secretsRevision").isEmpty()); QVERIFY(controller.m_secrets.isEmpty());
        completions.takeFirst()(true); QVERIFY(db.setting("cloud.secretsRevision").isEmpty());
        completions.takeFirst()(false); QVERIFY(db.setting("cloud.secretsRevision").isEmpty()); QVERIFY(controller.m_secrets.isEmpty());
        QVERIFY(controller.passwordImportPending());
        QCOMPARE(controller.applyRemoteSecrets(doc),Result::Failed); QCOMPARE(completions.size(),0);
        controller.retryPasswordImport(); QVERIFY(!controller.passwordImportPending());
        QCOMPARE(controller.applyRemoteSecrets(doc),Result::Failed); QCOMPARE(completions.size(),2);
        completions.takeFirst()(true); completions.takeFirst()(true);
        QCOMPARE(db.setting("cloud.secretsRevision"),QString("7")); QCOMPARE(controller.m_secrets.size(),2);
        QCOMPARE(controller.applyRemoteSecrets(doc),Result::Skipped);
        QVariantMap newer=doc; newer.insert("revision",8); controller.m_secrets.clear(); services.clear();
        QCOMPARE(controller.applyRemoteSecrets(newer),Result::Failed); QCOMPARE(completions.size(),2);
        const QString firstService=services.first(); completions.takeFirst()(true);
        store.save(firstService,"local","new-value"); QCOMPARE(completions.size(),2);
        completions.takeFirst()(true); QCOMPARE(db.setting("cloud.secretsRevision"),QString("7"));
        completions.takeFirst()(true); QVERIFY(controller.passwordImportPending());
        QCOMPARE(controller.applyRemoteSecrets(newer),Result::Failed); QCOMPARE(completions.size(),0);
        { decolog::app::CloudController::Context nextCtx; nextCtx.db=&db; nextCtx.credentials=&store;
          decolog::app::CloudController restarted(std::move(nextCtx)); restarted.m_callsign="K1TEST";
          QVERIFY(restarted.passwordImportPending()); }
        controller.retryPasswordImport(); QVERIFY(!controller.passwordImportPending());
        newer.insert("revision",9); controller.m_secrets.clear();
        QCOMPARE(controller.applyRemoteSecrets(newer),Result::Failed); QCOMPARE(completions.size(),2);
        db.close(); QVERIFY(db.open(dir.filePath("second.sqlite")));
        completions.takeFirst()(true); completions.takeFirst()(true);
        QVERIFY(db.setting("cloud.secretsRevision").isEmpty());
    }

    void campaignCapabilityRequiresExactServerFeature()
    {
        const QVariantMap valid{{"status","ok"},{"service","decolog-cloud"},{"features",QVariantList{"qso","campaign-cas-v1"}}};
        QVERIFY(cloudsync::supportsCampaignPreconditions(valid));
        auto other=valid; other["features"]=QVariantList{"qso"}; QVERIFY(!cloudsync::supportsCampaignPreconditions(other));
        other=valid; other["features"]="campaign-cas-v1"; QVERIFY(!cloudsync::supportsCampaignPreconditions(other));
        other=valid; other["service"]="other"; QVERIFY(!cloudsync::supportsCampaignPreconditions(other));
        other=valid; other["status"]="error"; QVERIFY(!cloudsync::supportsCampaignPreconditions(other));
        other=valid; other["features"]=QVariantList{"campaign-cas-v10"}; QVERIFY(!cloudsync::supportsCampaignPreconditions(other));
        FakeServer server(okJson("{\"status\":\"ok\",\"service\":\"decolog-cloud\",\"features\":[\"campaign-cas-v1\"]}"));
        CloudSync sync; sync.setServer(server.url()); QSignalSpy replies(&sync,&CloudSync::teamReply);
        sync.capabilities(); QVERIFY(replies.wait(5000)); QCOMPARE(replies.count(),1);
        QCOMPARE(replies.first().at(0).toString(),QString("capabilities:"));
        QVERIFY(cloudsync::supportsCampaignPreconditions(replies.first().at(1).toMap()));
        QVERIFY(server.request().startsWith("GET /v1/health"));
    }
    void campaignSyncAgainstLocalCloudServer()
    {
        const QString url=qEnvironmentVariable("DECOLOG_TEST_CLOUD_URL");
        if (url.isEmpty()) QSKIP("Opt-in local Cloud server integration");
        const QUrl parsed(url); QVERIFY(parsed.host()==QLatin1String("127.0.0.1") && parsed.scheme()==QLatin1String("http"));
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase first,second; QVERIFY(first.open(dir.filePath("first.sqlite"))); QVERIFY(second.open(dir.filePath("second.sqlite")));
        dxcampaign::Campaign c; c.title="Original"; c.calls={"ZZ1AAA"}; c.start=QDate(2026,1,1); c.end=QDate(2026,1,7);
        c.source="fixture"; c.verifiedAt=QDateTime::fromString("2025-12-31T10:00:00Z",Qt::ISODate); c.bands={"20m"}; c.modes={"CW"};
        QString error; QVERIFY(dxcampaign::save(first,c,&error));
        decolog::app::CloudController::Context ctx1; ctx1.db=&first; decolog::app::CloudController a(std::move(ctx1)); a.overrideServer(url); a.signup("K1TEST","password123");
        QTRY_VERIFY_WITH_TIMEOUT(a.linked() && !a.busy(),15000);
        QVERIFY2(dxcampaign::pendingPortableDocuments(first,url+"\nK1TEST",&error).isEmpty(),qPrintable(a.status()));
        decolog::app::CloudController::Context ctx2; ctx2.db=&second; decolog::app::CloudController b(std::move(ctx2)); b.overrideServer(url); b.login("K1TEST","password123");
        QTRY_VERIFY_WITH_TIMEOUT(b.linked() && !b.busy(),15000);
        auto received=dxcampaign::load(second,c.id); QVERIFY2(received,qPrintable(b.status())); QCOMPARE(received->title,c.title);
        c.title="Remote update"; QVERIFY(dxcampaign::save(first,c,&error)); a.syncNow(); QTRY_VERIFY_WITH_TIMEOUT(!a.busy(),15000);
        QVERIFY2(dxcampaign::pendingPortableDocuments(first,url+"\nK1TEST",&error).isEmpty(),qPrintable(a.status()));
        b.syncNow(); QTRY_VERIFY_WITH_TIMEOUT(!b.busy(),15000); received=dxcampaign::load(second,c.id); QVERIFY(received); QCOMPARE(received->title,c.title);
        QCOMPARE(dxcampaign::history(second,c.id,received->revision,10,&error).size(),1);
        c.title="First edit"; QVERIFY(dxcampaign::save(first,c,&error)); auto local=*received; local.title="Second edit"; QVERIFY(dxcampaign::save(second,local,&error));
        a.syncNow(); QTRY_VERIFY_WITH_TIMEOUT(!a.busy(),15000); b.syncNow(); QTRY_VERIFY_WITH_TIMEOUT(!b.busy(),15000);
        QCOMPARE(dxcampaign::load(second,c.id)->title,QString("Second edit")); QVERIFY(b.status().contains("campaign Second edit needs review"));
        const QString cursorBefore=second.syncState("K1TEST").value("cursor").toString();
        QVERIFY(!b.campaignConflict().isEmpty());
        c.title="First edit after review"; QVERIFY(dxcampaign::save(first,c,&error));
        a.syncNow(); QTRY_VERIFY_WITH_TIMEOUT(!a.busy(),15000);
        QVERIFY2(dxcampaign::pendingPortableDocuments(first,url+"\nK1TEST",&error).isEmpty(),qPrintable(a.status()));
        b.resolveCampaignConflict(true); QTRY_VERIFY_WITH_TIMEOUT(!b.busy(),15000);
        QVERIFY2(b.status().contains("campaign changed"),qPrintable(b.status()));
        QCOMPARE(dxcampaign::load(second,c.id)->title,QString("Second edit"));
        QCOMPARE(second.syncState("K1TEST").value("cursor").toString(),cursorBefore);
        b.syncNow(); QTRY_VERIFY_WITH_TIMEOUT(!b.busy(),15000);
        QCOMPARE(b.campaignConflict().value("remoteTitle").toString(),QString("First edit after review"));
        b.resolveCampaignConflict(true); QTRY_VERIFY_WITH_TIMEOUT(!b.busy(),15000);
        QVERIFY2(b.status().contains("campaign decision saved"),qPrintable(b.status()));
        QCOMPARE(dxcampaign::load(second,c.id)->title,QString("Second edit"));
        QCOMPARE(second.syncState("K1TEST").value("cursor").toString(),cursorBefore);
        b.syncNow(); QTRY_VERIFY_WITH_TIMEOUT(!b.busy(),15000);
        QVERIFY2(dxcampaign::pendingPortableDocuments(second,url+"\nK1TEST",&error).isEmpty(),qPrintable(b.status()));
        a.syncNow(); QTRY_VERIFY_WITH_TIMEOUT(!a.busy(),15000);
        QCOMPARE(dxcampaign::load(first,c.id)->title,QString("Second edit"));
        QCOMPARE(dxcampaign::history(first,c.id,100,10,&error).first().title,QString("First edit after review"));
        auto firstEdit=*dxcampaign::load(first,c.id); auto secondEdit=*dxcampaign::load(second,c.id);
        firstEdit.title="Remote choice"; secondEdit.title="Other local edit";
        QVERIFY(dxcampaign::save(first,firstEdit,&error)); QVERIFY(dxcampaign::save(second,secondEdit,&error));
        a.syncNow(); QTRY_VERIFY_WITH_TIMEOUT(!a.busy(),15000);
        b.syncNow(); QTRY_VERIFY_WITH_TIMEOUT(!b.busy(),15000);
        QVERIFY2(!b.campaignConflict().isEmpty(),qPrintable(b.status()));
        auto laterLocal=*dxcampaign::load(second,c.id); laterLocal.title="Edited during review";
        QVERIFY(dxcampaign::save(second,laterLocal,&error));
        const QString localCursor=second.syncState("K1TEST").value("cursor").toString();
        b.resolveCampaignConflict(false);
        QVERIFY2(b.status().contains("campaign changed"),qPrintable(b.status()));
        QCOMPARE(dxcampaign::load(second,c.id)->title,QString("Edited during review"));
        QCOMPARE(second.syncState("K1TEST").value("cursor").toString(),localCursor);
        b.syncNow(); QTRY_VERIFY_WITH_TIMEOUT(!b.busy(),15000);
        QVERIFY2(!b.campaignConflict().isEmpty(),qPrintable(b.status()));
        QCOMPARE(b.campaignConflict().value("localTitle").toString(),QString("Edited during review"));
        b.resolveCampaignConflict(false); QTRY_VERIFY_WITH_TIMEOUT(!b.busy(),15000);
        QVERIFY2(b.status().contains("campaign decision saved"),qPrintable(b.status()));
        QCOMPARE(dxcampaign::load(second,c.id)->title,QString("Remote choice"));
        b.syncNow(); QTRY_VERIFY_WITH_TIMEOUT(!b.busy(),15000);
        QVERIFY2(dxcampaign::pendingPortableDocuments(second,url+"\nK1TEST",&error).isEmpty(),qPrintable(b.status()));
        a.syncNow(); QTRY_VERIFY_WITH_TIMEOUT(!a.busy(),15000);
        QCOMPARE(dxcampaign::load(first,c.id)->title,QString("Remote choice"));
        QCOMPARE(dxcampaign::history(second,c.id,100,10,&error).first().title,QString("Edited during review"));
    }
    void campaignUploadRequiresServerCapability()
    {
        for (int scenario : {0,1,2}) {
            const bool supported=scenario!=0, incomplete=scenario==2;
            QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
            dxcampaign::Campaign c; c.title="Expedition"; c.calls={"ZZ1AAA"}; c.start=QDate(2026,1,1); c.end=QDate(2026,1,7);
            c.source="fixture"; c.verifiedAt=QDateTime::fromString("2025-12-31T10:00:00Z",Qt::ISODate); c.bands={"20m"}; c.modes={"CW"};
            QString error; QVERIFY(dxcampaign::save(db,c,&error));
            if (scenario==1) for (int i=0;i<200;++i) { c.id.clear(); c.revision=0; c.title=QString("Expedition %1").arg(i); QVERIFY(dxcampaign::save(db,c,&error)); }
            int pulls=0, campaignPushes=0; bool leakedBase=false;
            QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0));
            connect(&server,&QTcpServer::newConnection,&server,[&] { while (auto *client=server.nextPendingConnection()) {
                connect(client,&QTcpSocket::readyRead,client,[&,client] {
                    QByteArray request=client->property("request").toByteArray()+client->readAll(); client->setProperty("request",request);
                    const int end=request.indexOf("\r\n\r\n"); if (end<0) return;
                    const auto match=QRegularExpression(QStringLiteral("(?i)content-length: ([0-9]+)")).match(QString::fromLatin1(request.left(end)));
                    const int length=match.hasMatch()?match.captured(1).toInt():0; if (request.size()<end+4+length) return;
                    const QByteArray line=request.left(request.indexOf("\r\n")); QJsonObject response;
                    if (line.contains("/v1/auth/token")) response={{"token","fake-token"},{"callsign","K1TEST"}};
                    else if (line.contains("/v1/health")) response={{"status","ok"},{"service","decolog-cloud"},{"features",supported?QJsonArray{"campaign-cas-v1"}:QJsonArray{"docs"}}};
                    else if (line.contains("/v1/sync/pull")) { ++pulls; response={{"qsos",QJsonArray{}},{"docs",QJsonArray{}},{"cursor",0},{"more",false}}; }
                    else if (line.contains("/v1/sync/push")) {
                        QJsonArray results; for (const auto& v:QJsonDocument::fromJson(request.mid(end+4,length)).object().value("docs").toArray()) {
                            const auto d=v.toObject(); if (d.value("kind")=="campaign") { ++campaignPushes; leakedBase|=d.contains("_localBase"); if (incomplete) continue; }
                            results.append(QJsonObject{{"kind",d.value("kind")},{"key",d.value("key")},{"revision",d.value("revision")},{"status","applied"}});
                        }
                        response={{"results",QJsonArray{}},{"docResults",results},{"cursor",0}};
                    }
                    client->write(okJson(QJsonDocument(response).toJson(QJsonDocument::Compact))); client->disconnectFromHost();
                }); connect(client,&QTcpSocket::disconnected,client,&QObject::deleteLater);
            }});
            decolog::app::CloudController::Context ctx; ctx.db=&db; decolog::app::CloudController controller(std::move(ctx));
            const auto url=QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()); controller.overrideServer(url); controller.login("K1TEST","password123");
            QTRY_VERIFY_WITH_TIMEOUT(pulls>=1 && !controller.busy(),10000);
            QCOMPARE(campaignPushes,scenario==1?201:scenario==2?1:0); QVERIFY(!leakedBase);
            QCOMPARE(dxcampaign::pendingPortableDocuments(db,url+"\nK1TEST",&error).size(),scenario==1?0:1);
            if (incomplete) QVERIFY(controller.status().contains("response incomplete"));
        }
    }
    void cloudReceivesNewCampaignAndStopsOnConflict()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase source,db; QVERIFY(source.open(dir.filePath("source.sqlite"))); QVERIFY(db.open(dir.filePath("log.sqlite")));
        dxcampaign::Campaign campaign; campaign.title="Expedition"; campaign.calls={"ZZ1AAA"}; campaign.start=QDate(2026,1,1); campaign.end=QDate(2026,1,7);
        campaign.source="fixture"; campaign.verifiedAt=QDateTime::fromString("2025-12-31T10:00:00Z",Qt::ISODate); campaign.bands={"20m"}; campaign.modes={"CW"};
        QString error; QVERIFY(dxcampaign::save(source,campaign,&error)); const auto snapshot=dxcampaign::portableSnapshot(source,campaign,&error); QVERIFY(snapshot);
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int pulls=0; bool conflicting=false; bool changedDuringReview=false; bool paginatedReview=false; bool stagnantReview=false;
        connect(&server,&QTcpServer::newConnection,&server,[&] { while (auto *client=server.nextPendingConnection()) {
            connect(client,&QTcpSocket::readyRead,client,[&,client] {
                QByteArray request=client->property("request").toByteArray()+client->readAll(); client->setProperty("request",request);
                const int end=request.indexOf("\r\n\r\n"); if (end<0) return;
                const auto match=QRegularExpression(QStringLiteral("(?i)content-length: ([0-9]+)")).match(QString::fromLatin1(request.left(end)));
                const int length=match.hasMatch()?match.captured(1).toInt():0; if (request.size()<end+4+length) return;
                const QByteArray line=request.left(request.indexOf("\r\n")); QJsonObject response;
                if (line.contains("/v1/auth/token")) response={{"token","fake-token"},{"callsign","K1TEST"}};
                else if (line.contains("/v1/sync/pull")) {
                    ++pulls; auto data=*snapshot; if (conflicting) data.insert("title",changedDuringReview ? "Changed during review" : "Remote conflict");
                    const QJsonObject doc{{"kind","campaign"},{"key",campaign.id},{"revision",campaign.revision},{"data",data}};
                    if (stagnantReview)
                        response={{"qsos",QJsonArray{}},{"docs",QJsonArray{doc}},{"cursor",0},{"more",true}};
                    else if (paginatedReview && line.contains("since=0"))
                        response={{"qsos",QJsonArray{}},{"docs",QJsonArray{}},{"cursor",21},{"more",true}};
                    else
                        response={{"qsos",QJsonArray{}},{"docs",QJsonArray{doc}},{"cursor",42},{"more",false}};
                } else if (line.contains("/v1/sync/push")) {
                    QJsonArray results; for (const auto& v:QJsonDocument::fromJson(request.mid(end+4,length)).object().value("docs").toArray()) {
                        const auto d=v.toObject(); results.append(QJsonObject{{"kind",d.value("kind")},{"key",d.value("key")},{"revision",d.value("revision")},{"status","applied"}});
                    }
                    response={{"results",QJsonArray{}},{"docResults",results},{"cursor",42}};
                }
                client->write(okJson(QJsonDocument(response).toJson(QJsonDocument::Compact))); client->disconnectFromHost();
            }); connect(client,&QTcpSocket::disconnected,client,&QObject::deleteLater);
        }});
        decolog::app::CloudController::Context ctx; ctx.db=&db; decolog::app::CloudController controller(std::move(ctx)); QSignalSpy changed(&controller,&decolog::app::CloudController::campaignsChanged);
        controller.overrideServer(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())); controller.login("K1TEST","password123");
        QTRY_VERIFY_WITH_TIMEOUT(pulls>=1 && !controller.busy(),10000);
        const auto installed=dxcampaign::load(db,campaign.id); QVERIFY(installed); QCOMPARE(installed->title,campaign.title); QVERIFY(changed.count()>0);
        QCOMPARE(db.syncState("K1TEST").value("cursor").toString(),QString("42"));
        QVERIFY(db.setSyncState("K1TEST",{{"cursor","0"}})); conflicting=true; const int previous=pulls; controller.syncNow();
        QTRY_VERIFY_WITH_TIMEOUT(pulls>previous && !controller.busy(),10000);
        QVERIFY(controller.status().contains("campaign Expedition needs review")); QCOMPARE(db.syncState("K1TEST").value("cursor").toString(),QString("0"));
        QCOMPARE(controller.campaignConflict().value("localTitle").toString(),QString("Expedition"));
        QCOMPARE(controller.campaignConflict().value("remoteTitle").toString(),QString("Remote conflict"));
        QVERIFY(controller.campaignConflict().value("localDetails").toString().contains("ZZ1AAA"));
        QVERIFY(controller.campaignConflict().value("remoteDetails").toString().contains("Remote conflict"));
        changedDuringReview=true;
        const int stalePull = pulls;
        controller.resolveCampaignConflict(false);
        QTRY_VERIFY_WITH_TIMEOUT(pulls>stalePull && !controller.busy(),10000);
        QCOMPARE(dxcampaign::load(db,campaign.id)->title,QString("Expedition"));
        QVERIFY(controller.status().contains("changed or could not be saved"));
        QCOMPARE(db.syncState("K1TEST").value("cursor").toString(),QString("0"));
        changedDuringReview=false;
        const int retryPull = pulls;
        controller.syncNow();
        QTRY_VERIFY_WITH_TIMEOUT(pulls>retryPull && !controller.busy(),10000);
        QVERIFY(!controller.campaignConflict().isEmpty());
        stagnantReview=true;
        const int stagnantPull=pulls;
        controller.resolveCampaignConflict(false);
        QTRY_VERIFY_WITH_TIMEOUT(pulls>stagnantPull && !controller.busy(),10000);
        QCOMPARE(pulls,stagnantPull+1);
        QCOMPARE(dxcampaign::load(db,campaign.id)->title,QString("Expedition"));
        QCOMPARE(db.syncState("K1TEST").value("cursor").toString(),QString("0"));
        QVERIFY(controller.status().contains("campaign changed"));
        stagnantReview=false;
        const int refreshPull=pulls;
        controller.syncNow(); QTRY_VERIFY_WITH_TIMEOUT(pulls>refreshPull && !controller.busy(),10000);
        QVERIFY(!controller.campaignConflict().isEmpty());
        const int verificationPull = pulls;
        paginatedReview=true;
        controller.resolveCampaignConflict(false);
        QTRY_VERIFY_WITH_TIMEOUT(pulls>verificationPull && !controller.busy(),10000);
        QCOMPARE(pulls,verificationPull+2);
        QCOMPARE(dxcampaign::load(db,campaign.id)->title,QString("Remote conflict"));
        QCOMPARE(dxcampaign::load(db,campaign.id)->revision,2);
        QVERIFY(controller.campaignConflict().isEmpty());
        QCOMPARE(db.syncState("K1TEST").value("cursor").toString(),QString("0"));
        controller.overrideServer("http://127.0.0.1:1"); QVERIFY(controller.campaignConflict().isEmpty());
        QCOMPARE(dxcampaign::load(db,campaign.id)->title,QString("Remote conflict"));
    }
    void unsupportedCampaignDocumentDoesNotAdvanceCursor()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int pulls=0;
        connect(&server,&QTcpServer::newConnection,&server,[&] {
            while (auto *client=server.nextPendingConnection()) {
                connect(client,&QTcpSocket::readyRead,client,[&,client] {
                    QByteArray request=client->property("request").toByteArray()+client->readAll(); client->setProperty("request",request);
                    const int end=request.indexOf("\r\n\r\n"); if (end<0) return;
                    const auto match=QRegularExpression(QStringLiteral("(?i)content-length: ([0-9]+)")).match(QString::fromLatin1(request.left(end)));
                    const int length=match.hasMatch()?match.captured(1).toInt():0; if (request.size()<end+4+length) return;
                    const QByteArray line=request.left(request.indexOf("\r\n")); QJsonObject response;
                    if (line.contains("/v1/auth/token")) response={{"token","fake-token"},{"callsign","K1TEST"}};
                    else if (line.contains("/v1/sync/pull")) {
                        ++pulls; const QJsonObject campaign{{"kind","campaign"},{"key","example"},{"revision",1},{"data",QJsonObject{{"title",QString::fromUtf8("Exped\xE2\x80\xAEition")}}}};
                        response={{"qsos",QJsonArray{}},{"docs",QJsonArray{campaign}},{"cursor",42},{"more",false}};
                    } else response={{"results",QJsonArray{}},{"docResults",QJsonArray{}},{"cursor",42}};
                    client->write(okJson(QJsonDocument(response).toJson(QJsonDocument::Compact))); client->disconnectFromHost();
                }); connect(client,&QTcpSocket::disconnected,client,&QObject::deleteLater);
            }
        });
        decolog::app::CloudController::Context ctx; ctx.db=&db; decolog::app::CloudController controller(std::move(ctx));
        controller.overrideServer(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())); controller.login("K1TEST","password123");
        QTRY_VERIFY_WITH_TIMEOUT(pulls==1 && !controller.busy(),10000);
        QVERIFY(controller.status().contains("campaign Expedition needs review"));
        QVERIFY(db.syncState("K1TEST").value("cursor").toString()!="42");
    }

    void lockedCloudSecretsDoNotAdvanceUntilDisabled()
    {
        QSettings settings; const QString key=QStringLiteral("cloud/syncSecrets");
        const bool hadValue=settings.contains(key); const QVariant oldValue=settings.value(key);
        const auto restore=qScopeGuard([&] { QSettings s; if (hadValue) s.setValue(key,oldValue); else s.remove(key); s.sync(); });
        settings.setValue(key,true); settings.sync();
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int pulls=0;
        connect(&server,&QTcpServer::newConnection,&server,[&] {
            while (auto *client=server.nextPendingConnection()) {
                connect(client,&QTcpSocket::readyRead,client,[&,client] {
                    QByteArray request=client->property("request").toByteArray()+client->readAll(); client->setProperty("request",request);
                    const int end=request.indexOf("\r\n\r\n"); if (end<0) return;
                    const auto match=QRegularExpression(QStringLiteral("(?i)content-length: ([0-9]+)")).match(QString::fromLatin1(request.left(end)));
                    const int length=match.hasMatch()?match.captured(1).toInt():0; if (request.size()<end+4+length) return;
                    const QByteArray line=request.left(request.indexOf("\r\n")); QJsonObject response;
                    if (line.contains("/v1/auth/token")) response={{"token","fake-token"},{"callsign","K1TEST"}};
                    else if (line.contains("/v1/sync/pull")) {
                        ++pulls; const QJsonObject secret{{"kind","secret"},{"key","vault"},{"revision",4},{"data",QJsonObject{{"sealed","opaque-ciphertext"}}}};
                        response={{"qsos",QJsonArray{}},{"docs",QJsonArray{secret}},{"cursor",42},{"more",false}};
                    } else if (line.contains("/v1/sync/push")) {
                        QJsonArray results; for (const auto& v:QJsonDocument::fromJson(request.mid(end+4,length)).object().value("docs").toArray()) {
                            const auto d=v.toObject(); results.append(QJsonObject{{"kind",d.value("kind")},{"key",d.value("key")},{"revision",d.value("revision")},{"status","applied"}});
                        }
                        response={{"results",QJsonArray{}},{"docResults",results},{"cursor",42}};
                    }
                    client->write(okJson(QJsonDocument(response).toJson(QJsonDocument::Compact))); client->disconnectFromHost();
                }); connect(client,&QTcpSocket::disconnected,client,&QObject::deleteLater);
            }
        });
        decolog::app::CloudController::Context ctx; ctx.db=&db; decolog::app::CloudController controller(std::move(ctx));
        controller.overrideServer(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())); controller.login("K1TEST","password123");
        QTRY_VERIFY_WITH_TIMEOUT(pulls==1 && !controller.busy(),10000);
        QVERIFY(controller.status().contains("could not be fully saved")); QVERIFY(db.syncState("K1TEST").value("cursor").toString()!="42");
        controller.setSyncSecrets(false); controller.syncNow();
        QVERIFY(controller.busy());
        QVERIFY(QMetaObject::invokeMethod(&controller.m_sync, "statusReady", Qt::DirectConnection,
                                         Q_ARG(QVariantMap, QVariantMap{})));
        QVERIFY2(controller.busy(), "A delayed status response must not end an active sync");
        CloudError statusError; statusError.ok=false; statusError.operation=QStringLiteral("status");
        statusError.message=QStringLiteral("delayed status failure");
        controller.m_sync.failed(statusError);
        QVERIFY2(controller.busy(), "A delayed status failure must not end an active sync");
        QTRY_VERIFY_WITH_TIMEOUT(pulls>=2 && !controller.busy(),10000);
        QCOMPARE(db.syncState("K1TEST").value("cursor").toString(),QString("42"));
        controller.setSyncSecrets(true); QCOMPARE(db.syncState("K1TEST").value("cursor").toString(),QString("0"));
        controller.syncNow(); const int expected=pulls+1; QTRY_VERIFY_WITH_TIMEOUT(pulls>=expected && !controller.busy(),10000);
        QVERIFY(controller.status().contains("could not be fully saved"));
    }

    void pendingCloudSettingsSurviveRestartAndStayWithLog()
    {
        for (bool switchLog : {false,true}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("first.sqlite")));
            QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int pulls=0;
            connect(&server,&QTcpServer::newConnection,&server,[&] {
                while (auto *client=server.nextPendingConnection()) {
                    connect(client,&QTcpSocket::readyRead,client,[&,client] {
                        QByteArray request=client->property("request").toByteArray()+client->readAll(); client->setProperty("request",request);
                        const int end=request.indexOf("\r\n\r\n"); if (end<0) return;
                        const auto match=QRegularExpression(QStringLiteral("(?i)content-length: ([0-9]+)")).match(QString::fromLatin1(request.left(end)));
                        const int length=match.hasMatch()?match.captured(1).toInt():0; if (request.size()<end+4+length) return;
                        const QByteArray line=request.left(request.indexOf("\r\n")); QJsonObject response;
                        if (line.contains("/v1/auth/token")) response={{"token","fake-token"},{"callsign","K1TEST"}};
                        else if (line.contains("/v1/sync/pull")) {
                            ++pulls; const QJsonObject settings{{"kind","setting"},{"key","station"},{"revision",9},{"data",QJsonObject{{"ui/cloud_fixture","remote-value"}}}};
                            response={{"qsos",QJsonArray{}},{"docs",QJsonArray{settings}},{"cursor",42},{"more",false}};
                        } else if (line.contains("/v1/sync/push")) {
                            QJsonArray results; for (const auto& v:QJsonDocument::fromJson(request.mid(end+4,length)).object().value("docs").toArray()) {
                                const auto d=v.toObject(); results.append(QJsonObject{{"kind",d.value("kind")},{"key",d.value("key")},{"revision",d.value("revision")},{"status","applied"}});
                            }
                            response={{"results",QJsonArray{}},{"docResults",results},{"cursor",42}};
                        }
                        client->write(okJson(QJsonDocument(response).toJson(QJsonDocument::Compact))); client->disconnectFromHost();
                    }); connect(client,&QTcpSocket::disconnected,client,&QObject::deleteLater);
                }
            });
            auto login=[&](decolog::app::CloudController& controller) {
                controller.overrideServer(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())); controller.login("K1TEST","password123");
            };
            {
                decolog::app::CloudController::Context ctx; ctx.db=&db; decolog::app::CloudController first(std::move(ctx)); login(first);
                QTRY_VERIFY_WITH_TIMEOUT(!first.busy() && !first.pendingSettings().isEmpty(),10000);
                QVERIFY(db.syncState("K1TEST").value("cursor").toString()!="42");
            }
            decolog::app::CloudController::Context ctx; ctx.db=&db; decolog::app::CloudController second(std::move(ctx)); login(second);
            QTRY_VERIFY_WITH_TIMEOUT(pulls>=2 && !second.busy() && !second.pendingSettings().isEmpty(),10000);
            if (switchLog) {
                db.close(); QVERIFY(db.open(dir.filePath("second.sqlite"))); second.discardPendingSettings();
                QVERIFY(second.status().contains("changed")); QVERIFY(db.setting("cloud.settingsRevision").isEmpty());
            } else {
                QSqlQuery query(db.connection());
                QVERIFY(query.exec(QStringLiteral("CREATE TRIGGER reject_settings_decision BEFORE INSERT ON app_setting WHEN NEW.key='cloud.settingsRevision' BEGIN SELECT RAISE(ABORT, 'simulated'); END")));
                second.discardPendingSettings(); QVERIFY(!second.pendingSettings().isEmpty());
                QVERIFY(second.status().contains("could not save")); QVERIFY(db.setting("cloud.settingsRevision").isEmpty());
                QVERIFY(query.exec(QStringLiteral("DROP TRIGGER reject_settings_decision")));
                second.discardPendingSettings(); QCOMPARE(db.setting("cloud.settingsRevision"),QString("9"));
                second.syncNow(); QTRY_VERIFY_WITH_TIMEOUT(pulls>=3 && !second.busy(),10000);
                QCOMPARE(db.syncState("K1TEST").value("cursor").toString(),QString("42"));
            }
        }
    }

    void profileSyncCarriesAwardContextAndPreservesLegacyFields()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase source, target;
        QVERIFY(source.open(dir.filePath("source.sqlite"))); QVERIFY(target.open(dir.filePath("target.sqlite")));
        StationProfile p; p.name="Portable"; p.stationCallsign="K1TEST";
        p.operatorCall="K1OP"; p.myDxcc=291; p.myGridsquare="FN20";
        p.awardAccount="award-1"; p.operatingLocation="site-1"; p.validFrom="2026-01-01"; p.validTo="2026-12-31";
        QVERIFY(source.saveStationProfile(p)>0); const auto sent=source.dirtyProfiles().first();
        const auto data=sent.value("data").toMap(); QCOMPARE(data.value("awardAccount").toString(),p.awardAccount);
        QCOMPARE(data.value("operatingLocation").toString(),p.operatingLocation); QCOMPARE(data.value("validFrom").toString(),p.validFrom); QCOMPARE(data.value("validTo").toString(),p.validTo);
        QCOMPARE(target.applyRemoteProfile(sent),LogDatabase::RemoteResult::Inserted);
        auto received=target.stationProfiles().first(); QCOMPARE(received.awardAccount,p.awardAccount); QCOMPARE(received.operatingLocation,p.operatingLocation);
        QCOMPARE(received.validFrom,p.validFrom); QCOMPARE(received.validTo,p.validTo);
        QVERIFY(received.operatorProfileId>0); QVERIFY(received.operatingLocationId>0); QCOMPARE(received.dxccEntityId,qint64(291));
        QSqlQuery links(target.connection()); QVERIFY(links.exec(QStringLiteral("SELECT callsign FROM operator_profile WHERE id=%1").arg(received.operatorProfileId))); QVERIFY(links.next()); QCOMPARE(links.value(0).toString(),QString("K1OP"));
        QVERIFY(links.exec(QStringLiteral("SELECT location_key FROM operating_location WHERE id=%1").arg(received.operatingLocationId))); QVERIFY(links.next()); QCOMPARE(links.value(0).toString(),QString("site-1"));
        QVariantMap legacy=sent, legacyData=data; legacyData.remove("awardAccount"); legacyData.remove("operatingLocation"); legacyData.remove("validFrom"); legacyData.remove("validTo"); legacyData.insert("name","Legacy edit");
        legacy.insert("data",legacyData); legacy.insert("revision",sent.value("revision").toInt()+1);
        QCOMPARE(target.applyRemoteProfile(legacy),LogDatabase::RemoteResult::Updated);
        received=target.stationProfiles().first(); QCOMPARE(received.name,QString("Legacy edit")); QCOMPARE(received.awardAccount,p.awardAccount);
        QCOMPARE(received.operatingLocation,p.operatingLocation); QCOMPARE(received.validFrom,p.validFrom); QCOMPARE(received.validTo,p.validTo);
        legacyData.insert("validTo",QString()); legacy.insert("data",legacyData); legacy.insert("revision",legacy.value("revision").toInt()+1);
        QCOMPARE(target.applyRemoteProfile(legacy),LogDatabase::RemoteResult::Updated); QVERIFY(target.stationProfiles().first().validTo.isEmpty());
        legacyData.insert("operatorCall","K2OP"); legacyData.insert("operatingLocation","site-2"); legacyData.insert("myDxcc",110);
        legacy.insert("data",legacyData); legacy.insert("revision",legacy.value("revision").toInt()+1);
        QVERIFY(links.exec(QStringLiteral("CREATE TRIGGER reject_normalize BEFORE INSERT ON operating_location WHEN NEW.location_key='site-2' BEGIN SELECT RAISE(ABORT, 'simulated'); END")));
        QCOMPARE(target.applyRemoteProfile(legacy),LogDatabase::RemoteResult::Failed);
        received=target.stationProfiles().first(); QCOMPARE(received.operatorCall,QString("K1OP")); QCOMPARE(received.operatingLocation,QString("site-1")); QCOMPARE(received.dxccEntityId,qint64(291));
        QVERIFY(links.exec(QStringLiteral("DROP TRIGGER reject_normalize"))); QCOMPARE(target.applyRemoteProfile(legacy),LogDatabase::RemoteResult::Updated);
        received=target.stationProfiles().first(); QCOMPARE(received.operatorCall,QString("K2OP")); QCOMPARE(received.operatingLocation,QString("site-2")); QCOMPARE(received.dxccEntityId,qint64(110));
        QVERIFY(links.exec(QStringLiteral("SELECT location_key FROM operating_location WHERE id=%1").arg(received.operatingLocationId))); QVERIFY(links.next()); QCOMPARE(links.value(0).toString(),QString("site-2"));
        QVERIFY(links.exec(QStringLiteral("SELECT callsign FROM operator_profile WHERE id=%1").arg(received.operatorProfileId))); QVERIFY(links.next()); QCOMPARE(links.value(0).toString(),QString("K2OP"));
    }

    void controllerPreservesProfileEditedDuringUpload()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        StationProfile profile; profile.name="Home"; profile.stationCallsign="K1TEST";
        const auto id=db.saveStationProfile(profile); QVERIFY(id>0);
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int profilePushes=0; bool edited=false; QStringList names;
        connect(&server,&QTcpServer::newConnection,&server,[&] {
            while (auto *client=server.nextPendingConnection()) {
                connect(client,&QTcpSocket::readyRead,client,[&,client] {
                    QByteArray request=client->property("request").toByteArray()+client->readAll(); client->setProperty("request",request);
                    const int end=request.indexOf("\r\n\r\n"); if (end<0) return;
                    const auto match=QRegularExpression(QStringLiteral("(?i)content-length: ([0-9]+)")).match(QString::fromLatin1(request.left(end)));
                    const int length=match.hasMatch() ? match.captured(1).toInt() : 0; if (request.size()<end+4+length) return;
                    const QByteArray line=request.left(request.indexOf("\r\n")); QJsonObject response;
                    if (line.contains("/v1/auth/token")) response={{"token","fake-token"},{"callsign","K1TEST"}};
                    else if (line.contains("/v1/sync/pull")) response={{"qsos",QJsonArray{}},{"docs",QJsonArray{}},{"cursor",0},{"more",false}};
                    else if (line.contains("/v1/sync/push")) {
                        QJsonArray results; const auto docs=QJsonDocument::fromJson(request.mid(end+4,length)).object().value("docs").toArray();
                        for (const auto& item:docs) {
                            const auto sent=item.toObject(); const auto kind=sent.value("kind").toString();
                            if (kind=="profile") {
                                ++profilePushes; names << sent.value("data").toObject().value("name").toString();
                                if (profilePushes==1) { auto p=*db.stationProfile(id); p.name="Portable"; edited=db.saveStationProfile(p)>0; }
                            }
                            results.append(QJsonObject{{"kind",kind},{"key",sent.value("key")},{"revision",sent.value("revision")},{"status","applied"}});
                        }
                        response={{"results",QJsonArray{}},{"docResults",results},{"cursor",0}};
                    }
                    client->write(okJson(QJsonDocument(response).toJson(QJsonDocument::Compact))); client->disconnectFromHost();
                }); connect(client,&QTcpSocket::disconnected,client,&QObject::deleteLater);
            }
        });
        decolog::app::CloudController::Context ctx; ctx.db=&db; decolog::app::CloudController controller(std::move(ctx));
        controller.overrideServer(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())); controller.login("K1TEST","password123");
        QTRY_VERIFY_WITH_TIMEOUT(profilePushes>=2 && !controller.busy(),10000);
        QVERIFY(edited); QCOMPARE(names.at(0),QString("Home")); QCOMPARE(names.at(1),QString("Portable"));
        QVERIFY(!db.stationProfile(id)->dirty); QCOMPARE(db.stationProfile(id)->name,QString("Portable"));
    }

    void controllerRejectsInvalidProfileAcknowledgements()
    {
        for (const QString status : {QStringLiteral("rejected"), QStringLiteral("stale"), QStringLiteral("missing")}) {
            QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
            StationProfile profile; profile.name="Home"; profile.stationCallsign="K1TEST"; const auto id=db.saveStationProfile(profile); QVERIFY(id>0);
            QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int pushes=0;
            connect(&server,&QTcpServer::newConnection,&server,[&] {
                while (auto *client=server.nextPendingConnection()) {
                    connect(client,&QTcpSocket::readyRead,client,[&,client] {
                        QByteArray request=client->property("request").toByteArray()+client->readAll(); client->setProperty("request",request);
                        const int end=request.indexOf("\r\n\r\n"); if (end<0) return;
                        const auto match=QRegularExpression(QStringLiteral("(?i)content-length: ([0-9]+)")).match(QString::fromLatin1(request.left(end)));
                        const int length=match.hasMatch()?match.captured(1).toInt():0; if (request.size()<end+4+length) return;
                        const QByteArray line=request.left(request.indexOf("\r\n")); QJsonObject response;
                        if (line.contains("/v1/auth/token")) response={{"token","fake-token"},{"callsign","K1TEST"}};
                        else if (line.contains("/v1/sync/pull")) response={{"qsos",QJsonArray{}},{"docs",QJsonArray{}},{"cursor",0},{"more",false}};
                        else if (line.contains("/v1/sync/push")) {
                            ++pushes; QJsonArray results;
                            for (const auto& item:QJsonDocument::fromJson(request.mid(end+4,length)).object().value("docs").toArray()) {
                                const auto sent=item.toObject(); const auto kind=sent.value("kind").toString();
                                if (kind=="profile" && status=="missing") continue;
                                results.append(QJsonObject{{"kind",kind},{"key",sent.value("key")},{"revision",sent.value("revision")},{"status",kind=="profile"?status:QString("applied")}});
                            }
                            response={{"results",QJsonArray{}},{"docResults",results},{"cursor",0}};
                        }
                        client->write(okJson(QJsonDocument(response).toJson(QJsonDocument::Compact))); client->disconnectFromHost();
                    }); connect(client,&QTcpSocket::disconnected,client,&QObject::deleteLater);
                }
            });
            decolog::app::CloudController::Context ctx; ctx.db=&db; decolog::app::CloudController controller(std::move(ctx));
            controller.overrideServer(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())); controller.login("K1TEST","password123");
            QTRY_VERIFY_WITH_TIMEOUT(pushes==1 && !controller.busy(),10000);
            QVERIFY2(controller.status().contains("incomplete"),qPrintable(controller.status())); QVERIFY(db.stationProfile(id)->dirty);
        }
    }

    void controllerDoesNotAcknowledgeUploadAfterTargetChange()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto inserted=db.insertQso(qso("K1ABC"),"manual"); QVERIFY(inserted.id>0);
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); bool switched=false;
        decolog::app::CloudController* controllerPtr=nullptr;
        connect(&server,&QTcpServer::newConnection,&server,[&] {
            while (auto *client=server.nextPendingConnection()) {
                connect(client,&QTcpSocket::readyRead,client,[&,client] {
                    QByteArray request=client->property("request").toByteArray()+client->readAll(); client->setProperty("request",request);
                    const int end=request.indexOf("\r\n\r\n"); if (end<0) return;
                    const auto match=QRegularExpression(QStringLiteral("(?i)content-length: ([0-9]+)")).match(QString::fromLatin1(request.left(end)));
                    const int length=match.hasMatch() ? match.captured(1).toInt() : 0; if (request.size()<end+4+length) return;
                    const QByteArray line=request.left(request.indexOf("\r\n")); QJsonObject response;
                    if (line.contains("/v1/auth/token")) response={{"token","fake-token"},{"callsign","K1TEST"}};
                    else if (line.contains("/v1/sync/pull")) response={{"qsos",QJsonArray{}},{"docs",QJsonArray{}},{"cursor",0},{"more",false}};
                    else if (line.contains("/v1/sync/push")) {
                        const auto qsos=QJsonDocument::fromJson(request.mid(end+4,length)).object().value("qsos").toArray();
                        QJsonArray results; for (const auto& item:qsos) { const auto sent=item.toObject(); results.append(QJsonObject{{"uuid",sent.value("uuid")},{"status","applied"},{"revision",sent.value("revision")}}); }
                        controllerPtr->setSharedLog("K2CLUB"); switched=true;
                        response={{"results",results},{"docResults",QJsonArray{}},{"cursor",42}};
                    }
                    client->write(okJson(QJsonDocument(response).toJson(QJsonDocument::Compact))); client->disconnectFromHost();
                }); connect(client,&QTcpSocket::disconnected,client,&QObject::deleteLater);
            }
        });
        decolog::app::CloudController::Context ctx; ctx.db=&db; decolog::app::CloudController controller(std::move(ctx)); controllerPtr=&controller;
        controller.overrideServer(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())); controller.login("K1TEST","password123");
        QTRY_VERIFY_WITH_TIMEOUT(switched && !controller.busy(),10000);
        QVERIFY(db.meta(inserted.id)->dirty); QVERIFY(controller.status().contains("changed during upload"));
        QVERIFY(db.syncState("log:K2CLUB").value("cursor").toString()!="42");
    }

    void controllerStopsOnRejectedCloudResult()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto inserted=db.insertQso(qso("K1ABC"),"manual"); QVERIFY(inserted.id>0); const QString uuid=db.meta(inserted.id)->uuid;
        QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost,0)); int pushes=0;
        connect(&server,&QTcpServer::newConnection,&server,[&] {
            while (auto *client=server.nextPendingConnection()) {
                connect(client,&QTcpSocket::readyRead,client,[&,client] {
                    QByteArray request=client->property("request").toByteArray()+client->readAll(); client->setProperty("request",request);
                    const int end=request.indexOf("\r\n\r\n"); if (end<0) return;
                    const auto match=QRegularExpression(QStringLiteral("(?i)content-length: ([0-9]+)")).match(QString::fromLatin1(request.left(end)));
                    const int length=match.hasMatch() ? match.captured(1).toInt() : 0; if (request.size()<end+4+length) return;
                    const QByteArray line=request.left(request.indexOf("\r\n")); QJsonObject response;
                    if (line.contains("/v1/auth/token")) response={{"token","fake-token"},{"callsign","K1TEST"}};
                    else if (line.contains("/v1/sync/pull")) response={{"qsos",QJsonArray{}},{"docs",QJsonArray{}},{"cursor",0},{"more",false}};
                    else if (line.contains("/v1/sync/push")) { ++pushes; response={{"results",QJsonArray{QJsonObject{{"uuid",uuid},{"status","rejected"}}}},{"docResults",QJsonArray{}},{"cursor",0}}; }
                    client->write(okJson(QJsonDocument(response).toJson(QJsonDocument::Compact))); client->disconnectFromHost();
                }); connect(client,&QTcpSocket::disconnected,client,&QObject::deleteLater);
            }
        });
        decolog::app::CloudController::Context ctx; ctx.db=&db; decolog::app::CloudController controller(std::move(ctx));
        controller.overrideServer(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())); controller.login("K1TEST","password123");
        QTRY_VERIFY_WITH_TIMEOUT(pushes==1 && !controller.busy(),10000);
        QVERIFY(controller.status().contains("incomplete")); QVERIFY(db.meta(inserted.id)->dirty); QCOMPARE(db.qsoCount(),qint64(1));
        QTest::qWait(250); QCOMPARE(pushes,1);
    }

    void cloudPushAcknowledgementPreservesLaterEdits()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid()); LogDatabase db; QVERIFY(db.open(dir.filePath("log.sqlite")));
        const auto inserted=db.insertQso(qso("K1ABC"),"manual"); QVERIFY(inserted.id>0);
        const auto token=db.sessionToken(); QVERIFY(token); const auto sent=db.syncRecord(inserted.id);
        const QString uuid=sent.value("uuid").toString(); const int revision=sent.value("revision").toInt();
        auto edited=*db.record(inserted.id); edited.set("COMMENT","Edited while upload was in flight");
        QCOMPARE(db.updateQso(inserted.id,edited).status,InsertResult::Status::Inserted);
        const int changedRevision=db.meta(inserted.id)->revision; QVERIFY(changedRevision>revision);
        QVERIFY(!db.acknowledgeCloudPush(*token,inserted.id,uuid,revision,revision+10,{},sent));
        QVERIFY(db.meta(inserted.id)->dirty); QCOMPARE(db.meta(inserted.id)->revision,changedRevision);
        QCOMPARE(db.record(inserted.id)->value("COMMENT"),QString("Edited while upload was in flight"));
        QVERIFY(!db.acknowledgeCloudPush(*token,inserted.id,uuid,revision,0,"server-other",sent));
        QCOMPARE(db.meta(inserted.id)->uuid,uuid); QVERIFY(db.meta(inserted.id)->dirty);
        const auto current=db.syncRecord(inserted.id);
        QVERIFY(db.acknowledgeCloudPush(*token,inserted.id,uuid,changedRevision,changedRevision+1,{},current));
        QVERIFY(!db.meta(inserted.id)->dirty); QCOMPARE(db.meta(inserted.id)->revision,changedRevision+1);
        const auto other=db.insertQso(qso("K1XYZ"),"manual"); QVERIFY(other.id>0); const auto otherSent=db.syncRecord(other.id);
        const QString otherUuid=otherSent.value("uuid").toString(); const int otherRevision=otherSent.value("revision").toInt();
        QSqlQuery change(db.connection()); change.prepare("UPDATE qso SET comment=? WHERE id=?"); change.addBindValue("External non-revision edit"); change.addBindValue(other.id); QVERIFY(change.exec());
        QVERIFY(!db.acknowledgeCloudPush(*token,other.id,otherUuid,otherRevision,otherRevision+1,{},otherSent));
        QVERIFY(db.meta(other.id)->dirty); QCOMPARE(db.meta(other.id)->revision,otherRevision);
        QCOMPARE(db.record(other.id)->value("COMMENT"),QString("External non-revision edit"));
        const auto third=db.insertQso(qso("K1ZZZ"),"manual"); QVERIFY(third.id>0); const auto sentThird=db.syncRecord(third.id);
        const QString thirdUuid=sentThird.value("uuid").toString(); const int thirdRevision=sentThird.value("revision").toInt();
        QVERIFY(db.acknowledgeCloudPush(*token,third.id,thirdUuid,thirdRevision,0,"server-other",sentThird));
        QCOMPARE(db.meta(third.id)->uuid,QString("server-other")); QVERIFY(!db.meta(third.id)->dirty);
        db.close(); QVERIFY(db.open(dir.filePath("other.sqlite")));
        const auto replacement=db.insertQso(qso("K1NEW"),"manual"); QVERIFY(replacement.id>0);
        QVERIFY(!db.acknowledgeCloudPush(*token,other.id,otherUuid,otherRevision,otherRevision+1,{},otherSent));
        QVERIFY(db.meta(replacement.id)->dirty); QCOMPARE(db.record(replacement.id)->value("CALL"),QString("K1NEW"));
    }

    void newQsosAreQueued()
    {
        LogDatabase db;
        QVERIFY(db.open(QStringLiteral(":memory:")));
        const auto first = db.insertQso(qso(QStringLiteral("DL9ZZT")), QStringLiteral("udp"));
        QCOMPARE(first.status, InsertResult::Status::Inserted);

        const QList<qint64> queue = db.dirtyQsos();
        QCOMPARE(queue.size(), 1);
        QCOMPARE(queue.first(), first.id);

        // Spedito: esce dalla coda, con la revisione che dice il server.
        QVERIFY(db.markSynced(first.id, 3));
        QVERIFY(db.dirtyQsos().isEmpty());
        QCOMPARE(db.meta(first.id)->revision, 3);
    }

    void theRecordCarriesWhatTheServerNeeds()
    {
        LogDatabase db;
        QVERIFY(db.open(QStringLiteral(":memory:")));
        const auto inserted = db.insertQso(qso(QStringLiteral("EA5XYZ")), QStringLiteral("udp"));
        const QVariantMap record = db.syncRecord(inserted.id);

        QVERIFY(!record.value(QStringLiteral("uuid")).toString().isEmpty());
        QCOMPARE(record.value(QStringLiteral("call")).toString(), QStringLiteral("EA5XYZ"));
        QCOMPARE(record.value(QStringLiteral("band")).toString(), QStringLiteral("20m"));
        QCOMPARE(record.value(QStringLiteral("submode")).toString(), QStringLiteral("FT2"));
        QVERIFY(!record.value(QStringLiteral("deleted")).toBool());
        // I campi ADIF viaggiano tutti, senza che il server debba conoscerli.
        const QVariantMap fields = record.value(QStringLiteral("fields")).toMap();
        QCOMPARE(fields.value(QStringLiteral("CALL")).toString(), QStringLiteral("EA5XYZ"));
        QCOMPARE(fields.value(QStringLiteral("SUBMODE")).toString(), QStringLiteral("FT2"));
    }

    void failedRemoteWriteRollsBackAndCanBeRetried()
    {
        LogDatabase db; QVERIFY(db.open(QStringLiteral(":memory:")));
        const QString uuid = QStringLiteral("11111111-1111-1111-1111-111111111111");
        const QVariantMap remote{{"uuid", uuid}, {"revision", 4}, {"fields", QVariantMap{
            {"CALL", "JA1QRP"}, {"QSO_DATE", "20260918"}, {"TIME_ON", "120000"},
            {"BAND", "15m"}, {"MODE", "CW"}}}};
        QSqlQuery query(db.connection());
        QVERIFY(query.exec(QStringLiteral("CREATE TRIGGER reject_remote BEFORE UPDATE OF uuid ON qso "
                                          "BEGIN SELECT RAISE(ABORT, 'simulated failure'); END")));
        QCOMPARE(db.applyRemote(remote), LogDatabase::RemoteResult::Failed);
        QCOMPARE(db.idForUuid(uuid), qint64(0));
        QVERIFY(db.dirtyQsos().isEmpty());
        QVERIFY(query.exec(QStringLiteral("SELECT count(*) FROM qso"))); QVERIFY(query.next());
        QCOMPARE(query.value(0).toInt(), 0);
        QVERIFY(query.exec(QStringLiteral("DROP TRIGGER reject_remote")));
        QVERIFY(db.applyRemote(remote) != LogDatabase::RemoteResult::Failed);
        const auto id = db.idForUuid(uuid); QVERIFY(id > 0); QVERIFY(!db.meta(id)->dirty);
    }

    void whatArrivesFromTheCloudIsNotQueuedAgain()
    {
        LogDatabase db;
        QVERIFY(db.open(QStringLiteral(":memory:")));
        const QVariantMap remote{
            {QStringLiteral("uuid"), QStringLiteral("11111111-1111-1111-1111-111111111111")},
            {QStringLiteral("revision"), 4},
            {QStringLiteral("deleted"), false},
            {QStringLiteral("fields"), QVariantMap{{QStringLiteral("CALL"), QStringLiteral("JA1QRP")},
                                                   {QStringLiteral("QSO_DATE"), QStringLiteral("20260918")},
                                                   {QStringLiteral("TIME_ON"), QStringLiteral("120000")},
                                                   {QStringLiteral("BAND"), QStringLiteral("15m")},
                                                   {QStringLiteral("MODE"), QStringLiteral("CW")}}},
        };
        QVERIFY(db.applyRemote(remote) != LogDatabase::RemoteResult::Failed);

        const qint64 id = db.idForUuid(QStringLiteral("11111111-1111-1111-1111-111111111111"));
        QVERIFY(id > 0);
        const auto meta = db.meta(id);
        QCOMPARE(meta->revision, 4);
        QVERIFY(!meta->dirty);
        QVERIFY(db.dirtyQsos().isEmpty());
    }

    void aLocalChangeIsNotOverwrittenByAnOlderRemote()
    {
        LogDatabase db;
        QVERIFY(db.open(QStringLiteral(":memory:")));
        const auto inserted = db.insertQso(qso(QStringLiteral("W1AW"), QStringLiteral("100000"),
                                               QStringLiteral("Locale")),
                                           QStringLiteral("udp"));
        const QString uuid = db.meta(inserted.id)->uuid;

        // Il server manda la stessa revisione con un altro contenuto: qui c'e'
        // una modifica ancora da spedire, e non si tocca.
        const QVariantMap remote{
            {QStringLiteral("uuid"), uuid},
            {QStringLiteral("revision"), db.meta(inserted.id)->revision},
            {QStringLiteral("fields"), QVariantMap{{QStringLiteral("CALL"), QStringLiteral("W1AW")},
                                                   {QStringLiteral("QSO_DATE"), QStringLiteral("20260918")},
                                                   {QStringLiteral("TIME_ON"), QStringLiteral("100000")},
                                                   {QStringLiteral("BAND"), QStringLiteral("20m")},
                                                   {QStringLiteral("MODE"), QStringLiteral("MFSK")},
                                                   {QStringLiteral("NAME"), QStringLiteral("Remoto")}}},
        };
        QCOMPARE(db.applyRemote(remote), LogDatabase::RemoteResult::Skipped);
        QCOMPARE(db.record(inserted.id)->value(QStringLiteral("NAME")), QStringLiteral("Locale"));
        QCOMPARE(db.dirtyQsos().size(), 1);
    }

    void aNewerRemoteWinsAndTheOldVersionStaysInHistory()
    {
        LogDatabase db;
        QVERIFY(db.open(QStringLiteral(":memory:")));
        const auto inserted = db.insertQso(qso(QStringLiteral("OH2BH"), QStringLiteral("110000"),
                                               QStringLiteral("Locale")),
                                           QStringLiteral("udp"));
        const QString uuid = db.meta(inserted.id)->uuid;
        db.markSynced(inserted.id, 1);

        const QVariantMap remote{
            {QStringLiteral("uuid"), uuid},
            {QStringLiteral("revision"), 7},
            {QStringLiteral("fields"), QVariantMap{{QStringLiteral("CALL"), QStringLiteral("OH2BH")},
                                                   {QStringLiteral("QSO_DATE"), QStringLiteral("20260918")},
                                                   {QStringLiteral("TIME_ON"), QStringLiteral("110000")},
                                                   {QStringLiteral("BAND"), QStringLiteral("20m")},
                                                   {QStringLiteral("MODE"), QStringLiteral("MFSK")},
                                                   {QStringLiteral("NAME"), QStringLiteral("Remoto")}}},
        };
        QCOMPARE(db.applyRemote(remote), LogDatabase::RemoteResult::Updated);
        QCOMPARE(db.record(inserted.id)->value(QStringLiteral("NAME")), QStringLiteral("Remoto"));
        QCOMPARE(db.meta(inserted.id)->revision, 7);
        QVERIFY(!db.meta(inserted.id)->dirty);
        // La versione di prima non e' sparita.
        QVERIFY(!db.history(inserted.id).isEmpty());
    }

    void clockSkewDoesNotOverrideRevisionOrder()
    {
        LogDatabase db;
        QVERIFY(db.open(QStringLiteral(":memory:")));
        const auto inserted = db.insertQso(qso(QStringLiteral("SK1ZZZ")), QStringLiteral("udp"));
        const QString uuid = db.meta(inserted.id)->uuid;
        QVERIFY(db.markSynced(inserted.id, 1));

        // La revisione 2 vince anche se il timestamp remoto e' piu' vecchio.
        QCOMPARE(db.applyRemote(QVariantMap{
                     {QStringLiteral("uuid"), uuid}, {QStringLiteral("revision"), 2},
                     {QStringLiteral("updated_at"), QStringLiteral("2000-01-01T00:00:00Z")},
                     {QStringLiteral("fields"), QVariantMap{{QStringLiteral("CALL"), QStringLiteral("SK1NEW")},
                                                            {QStringLiteral("QSO_DATE"), QStringLiteral("20260918")},
                                                            {QStringLiteral("TIME_ON"), QStringLiteral("120000")},
                                                            {QStringLiteral("BAND"), QStringLiteral("20m")},
                                                            {QStringLiteral("MODE"), QStringLiteral("CW")}}}}),
                 LogDatabase::RemoteResult::Updated);
        QCOMPARE(db.record(inserted.id)->value(QStringLiteral("CALL")), QStringLiteral("SK1NEW"));

        // Un client offline con revisione vecchia non puo' vincere solo perche'
        // il suo orologio e' avanti.
        QCOMPARE(db.applyRemote(QVariantMap{
                     {QStringLiteral("uuid"), uuid}, {QStringLiteral("revision"), 1},
                     {QStringLiteral("updated_at"), QStringLiteral("2099-01-01T00:00:00Z")},
                     {QStringLiteral("fields"), QVariantMap{{QStringLiteral("CALL"), QStringLiteral("SK1OLD")},
                                                            {QStringLiteral("QSO_DATE"), QStringLiteral("20260918")},
                                                            {QStringLiteral("TIME_ON"), QStringLiteral("120000")},
                                                            {QStringLiteral("BAND"), QStringLiteral("20m")},
                                                            {QStringLiteral("MODE"), QStringLiteral("CW")}}}}),
                 LogDatabase::RemoteResult::Skipped);
        QCOMPARE(db.record(inserted.id)->value(QStringLiteral("CALL")), QStringLiteral("SK1NEW"));
        QVERIFY(db.history(inserted.id).size() >= 1);
    }

    void aRemoteDeleteRemovesTheQsoHere()
    {
        LogDatabase db;
        QVERIFY(db.open(QStringLiteral(":memory:")));
        const auto inserted = db.insertQso(qso(QStringLiteral("SP9XYZ")), QStringLiteral("udp"));
        const QString uuid = db.meta(inserted.id)->uuid;
        db.markSynced(inserted.id, 1);

        QCOMPARE(db.applyRemote(QVariantMap{{QStringLiteral("uuid"), uuid},
                                            {QStringLiteral("revision"), 2},
                                            {QStringLiteral("deleted"), true},
                                            {QStringLiteral("fields"), QVariantMap{}}}),
                 LogDatabase::RemoteResult::Deleted);
        QVERIFY(db.meta(inserted.id)->deleted);
        QCOMPARE(db.qsoCount(), 0);
        // Una cancellazione di un QSO che qui non c'e' mai stato non fa niente.
        QCOMPARE(db.applyRemote(QVariantMap{{QStringLiteral("uuid"), QStringLiteral("mai-visto")},
                                            {QStringLiteral("revision"), 1},
                                            {QStringLiteral("deleted"), true},
                                            {QStringLiteral("fields"), QVariantMap{}}}),
                 LogDatabase::RemoteResult::Skipped);
    }

    void anOlderOfflineClientCannotResurrectADeletedQso()
    {
        LogDatabase db;
        QVERIFY(db.open(QStringLiteral(":memory:")));
        const auto inserted = db.insertQso(qso(QStringLiteral("EA4OLD")), QStringLiteral("udp"));
        const QString uuid = db.meta(inserted.id)->uuid;
        db.markSynced(inserted.id, 1);

        QCOMPARE(db.applyRemote(QVariantMap{{QStringLiteral("uuid"), uuid},
                                            {QStringLiteral("revision"), 2},
                                            {QStringLiteral("deleted"), true},
                                            {QStringLiteral("fields"), QVariantMap{}}}),
                 LogDatabase::RemoteResult::Deleted);
        QVERIFY(db.meta(inserted.id)->deleted);

        // Un client rimasto offline arriva con il vecchio contenuto: la
        // revisione piu' bassa non puo' resuscitare il QSO cancellato.
        QCOMPARE(db.applyRemote(QVariantMap{{QStringLiteral("uuid"), uuid},
                                            {QStringLiteral("revision"), 1},
                                            {QStringLiteral("deleted"), false},
                                            {QStringLiteral("fields"), QVariantMap{
                                                {QStringLiteral("CALL"), QStringLiteral("EA4OLD")},
                                                {QStringLiteral("QSO_DATE"), QStringLiteral("20260918")},
                                                {QStringLiteral("TIME_ON"), QStringLiteral("120000")},
                                                {QStringLiteral("BAND"), QStringLiteral("20m")},
                                                {QStringLiteral("MODE"), QStringLiteral("CW")}}}}),
                 LogDatabase::RemoteResult::Skipped);
        QVERIFY(db.meta(inserted.id)->deleted);
        QCOMPARE(db.qsoCount(), 0);
        QVERIFY(!db.history(inserted.id).isEmpty());
    }

    void theSameRevisionComingBackChangesNothing()
    {
        LogDatabase db;
        QVERIFY(db.open(QStringLiteral(":memory:")));
        const auto inserted = db.insertQso(qso(QStringLiteral("F5DEF"), QStringLiteral("090000")),
                                           QStringLiteral("udp"));
        const QString uuid = db.meta(inserted.id)->uuid;
        db.markSynced(inserted.id, 1);
        const int historyBefore = static_cast<int>(db.history(inserted.id).size());

        // Il giro dopo una spinta il server ci rimanda i nostri: stessa
        // revisione, quindi non e' una modifica e non deve diventarlo.
        const QVariantMap mine{
            {QStringLiteral("uuid"), uuid},
            {QStringLiteral("revision"), 1},
            {QStringLiteral("fields"), QVariantMap{{QStringLiteral("CALL"), QStringLiteral("F5DEF")},
                                                   {QStringLiteral("QSO_DATE"), QStringLiteral("20260918")},
                                                   {QStringLiteral("TIME_ON"), QStringLiteral("090000")},
                                                   {QStringLiteral("BAND"), QStringLiteral("20m")},
                                                   {QStringLiteral("MODE"), QStringLiteral("MFSK")}}},
        };
        QCOMPARE(db.applyRemote(mine), LogDatabase::RemoteResult::Skipped);
        QCOMPARE(db.meta(inserted.id)->revision, 1);
        QCOMPARE(static_cast<int>(db.history(inserted.id).size()), historyBefore);
        QVERIFY(db.dirtyQsos().isEmpty());
    }

    void theServerUuidWins()
    {
        LogDatabase db;
        QVERIFY(db.open(QStringLiteral(":memory:")));
        const auto mine = db.insertQso(qso(QStringLiteral("LZ1AB")), QStringLiteral("udp"));

        // Il server dice: quel collegamento da me sta sotto un altro uuid.
        QVERIFY(db.adoptUuid(mine.id, QStringLiteral("22222222-2222-2222-2222-222222222222")));
        QCOMPARE(db.meta(mine.id)->uuid, QStringLiteral("22222222-2222-2222-2222-222222222222"));
        QVERIFY(!db.meta(mine.id)->dirty);
    }

    void theSyncStateIsRemembered()
    {
        LogDatabase db;
        QVERIFY(db.open(QStringLiteral(":memory:")));
        db.setSyncState(QStringLiteral("IU8LMC"), {{QStringLiteral("cursor"), QStringLiteral("42")},
                                                   {QStringLiteral("lastPull"), QStringLiteral("2026-09-18 17:00")}});
        QVariantMap state = db.syncState(QStringLiteral("IU8LMC"));
        QCOMPARE(state.value(QStringLiteral("cursor")).toString(), QStringLiteral("42"));

        // Un aggiornamento parziale non cancella quello che c'era.
        db.setSyncState(QStringLiteral("IU8LMC"), {{QStringLiteral("lastPush"), QStringLiteral("2026-09-18 17:05")}});
        state = db.syncState(QStringLiteral("IU8LMC"));
        QCOMPARE(state.value(QStringLiteral("cursor")).toString(), QStringLiteral("42"));
        QCOMPARE(state.value(QStringLiteral("lastPush")).toString(), QStringLiteral("2026-09-18 17:05"));
    }

    // ── Il motivo di un errore ───────────────────────────────────────────────

    void aSentenceFromTheServerIsShownAsItIs()
    {
        QCOMPARE(cloudsync::detailOf(QJsonValue(QStringLiteral("nominativo o password non validi"))),
                 QStringLiteral("nominativo o password non validi"));
    }

    void aListOfValidationErrorsBecomesWords()
    {
        // E' la forma che FastAPI manda quando la richiesta non passa la
        // validazione: un utente con la password corta si vedeva solo
        // "status code 422".
        const auto body = QJsonDocument::fromJson(R"([
            {"type": "string_too_short", "loc": ["body", "password"],
             "msg": "String should have at least 8 characters"}
        ])").array();

        const QString message = cloudsync::detailOf(QJsonValue(body));
        QVERIFY(message.contains(QStringLiteral("password")));
        QVERIFY(message.contains(QStringLiteral("8 characters")));
    }

    void twoThingsWrongAreSaidBoth()
    {
        const auto body = QJsonDocument::fromJson(R"([
            {"loc": ["body", "callsign"], "msg": "troppo corto"},
            {"loc": ["body", "password"], "msg": "troppo corta"}
        ])").array();

        const QString message = cloudsync::detailOf(QJsonValue(body));
        QVERIFY(message.contains(QStringLiteral("callsign")));
        QVERIFY(message.contains(QStringLiteral("password")));
        QVERIFY(message.contains(QStringLiteral(";")));
    }

    void nothingUsefulIsNotAMessage()
    {
        // Senza motivo si lascia parlare l'errore di rete: meglio quello che
        // una riga vuota.
        QVERIFY(cloudsync::detailOf(QJsonValue()).isEmpty());
        QVERIFY(cloudsync::detailOf(QJsonValue(QJsonArray())).isEmpty());
        QVERIFY(cloudsync::detailOf(QJsonValue(QJsonObject())).isEmpty());
    }

    // Un server che non conosce la richiesta risponde 404, e "Not Found" non
    // spiega niente a chi legge: il messaggio deve dire che e' il server a
    // essere vecchio, non il programma a essere rotto.
    void anOldServerSaysSo()
    {
        FakeServer old("HTTP/1.1 404 Not Found\r\n"
                       "Content-Type: application/json\r\n"
                       "Content-Length: 24\r\n"
                       "Connection: close\r\n\r\n"
                       "{\"detail\":\"Not Found\"}");
        CloudSync sync;
        sync.setServer(old.url());
        sync.setToken(QStringLiteral("un-token"));

        QSignalSpy failures(&sync, &CloudSync::failed);
        sync.purge(QStringLiteral("DELETE"));
        QVERIFY(failures.wait(5000));

        const auto error = failures.first().first().value<CloudError>();
        QVERIFY(!error.ok);
        QVERIFY(!error.unauthorized);
        QVERIFY(!error.retryLater);         // riprovare non serve: manca proprio
        QVERIFY(!error.message.contains(QStringLiteral("Not Found")));
        QVERIFY(error.message.contains(QStringLiteral("purge")));
        QVERIFY(error.message.contains(QStringLiteral("updated")));
    }

    // Un token scaduto e una registrazione che aspetta il via libera non sono
    // la stessa cosa, e il programma non deve trattarle uguale: nel primo caso
    // si rientra, nel secondo rientrare non serve a niente — si aspetta, e il
    // token si tiene.
    void waitingForAYesIsNotAnExpiredToken()
    {
        FakeServer waiting("HTTP/1.1 403 Forbidden\r\n"
                           "Content-Type: application/json\r\n"
                           "Connection: close\r\n\r\n"
                           "{\"detail\":\"registrazione in attesa di approvazione\"}");
        CloudSync sync;
        sync.setServer(waiting.url());
        sync.setToken(QStringLiteral("un-token"));

        QSignalSpy failures(&sync, &CloudSync::failed);
        sync.status();
        QVERIFY(failures.wait(5000));

        const auto error = failures.first().first().value<CloudError>();
        QVERIFY(!error.ok);
        QVERIFY(error.forbidden);
        QVERIFY(!error.unauthorized);       // il token e' buono: non si butta
        QVERIFY(!error.retryLater);
        QVERIFY2(error.message.contains(QStringLiteral("attesa di approvazione")),
                 qPrintable(error.message));
    }

    // Il log di un club: il sync dice al server quale log vuole, e le
    // richieste del log condiviso non toccano lo stato del sync.
    void aSharedLogIsNamedInEveryRequest()
    {
        FakeServer club(okJson("{\"qsos\":[],\"docs\":[],\"cursor\":0,\"more\":false}"));
        CloudSync sync;
        sync.setServer(club.url());
        sync.setToken(QStringLiteral("un-token"));
        sync.setSharedLog(QStringLiteral(" iq8xx "));
        QSignalSpy pulled(&sync, &CloudSync::pulled);
        sync.pull(0);
        QVERIFY(pulled.wait(5000));
        QVERIFY2(club.request().toLower().contains("x-decolog-log: iq8xx"), club.request().constData());

        // Senza, il log dell'account: l'intestazione non c'e'.
        FakeServer own(okJson("{\"qsos\":[],\"docs\":[],\"cursor\":0,\"more\":false}"));
        sync.setServer(own.url());
        sync.setSharedLog({});
        sync.pull(0);
        QVERIFY(pulled.wait(5000));
        QVERIFY(!own.request().toLower().contains("x-decolog-log"));
    }

    void joiningWithACode()
    {
        FakeServer server(okJson("{\"log\":\"IQ8XX\",\"role\":\"operator\"}"));
        CloudSync sync;
        sync.setServer(server.url());
        sync.setToken(QStringLiteral("un-token"));
        QSignalSpy replies(&sync, &CloudSync::teamReply);
        QSignalSpy failures(&sync, &CloudSync::failed);
        sync.teamJoin(QStringLiteral(" K7Q2-9XMP-D4TA "));
        QVERIFY(replies.wait(5000));
        QCOMPARE(replies.first().at(0).toString(), QString("join"));
        QCOMPARE(replies.first().at(1).toMap().value("log").toString(), QString("IQ8XX"));
        QVERIFY(server.request().startsWith("POST /v1/team/join"));
        QVERIFY(server.request().contains("\"code\":\"K7Q2-9XMP-D4TA\""));
        QVERIFY(failures.isEmpty());
        QVERIFY(!sync.busy());              // non e' un giro di sync
    }

    void aServerWithoutTeamsSaysSo()
    {
        FakeServer old("HTTP/1.1 404 Not Found\r\n"
                       "Content-Type: application/json\r\n"
                       "Connection: close\r\n\r\n"
                       "{\"detail\":\"Not Found\"}");
        CloudSync sync;
        sync.setServer(old.url());
        sync.setToken(QStringLiteral("un-token"));
        QSignalSpy failures(&sync, &CloudSync::teamFailed);
        QSignalSpy syncFailures(&sync, &CloudSync::failed);
        sync.team();
        QVERIFY(failures.wait(5000));
        QCOMPARE(failures.first().at(0).toString(), QString("team"));
        QVERIFY(failures.first().at(1).toString().contains("shared logs"));
        QVERIFY(syncFailures.isEmpty());    // il sync non ne sa niente
        // Un codice sbagliato: la frase del server.
        FakeServer wrong("HTTP/1.1 404 Not Found\r\n"
                         "Content-Type: application/json\r\n"
                         "Connection: close\r\n\r\n"
                         "{\"detail\":\"codice d'invito non valido o scaduto\"}");
        sync.setServer(wrong.url());
        sync.teamJoin(QStringLiteral("AAAA-BBBB-CCCC"));
        QVERIFY(failures.wait(5000));
        QVERIFY(failures.last().at(1).toString().contains("non valido"));
    }

    void anExpiredTokenStillAsksToSignInAgain()
    {
        FakeServer gone("HTTP/1.1 401 Unauthorized\r\n"
                        "Content-Type: application/json\r\n"
                        "Connection: close\r\n\r\n"
                        "{\"detail\":\"token scaduto\"}");
        CloudSync sync;
        sync.setServer(gone.url());
        sync.setToken(QStringLiteral("un-token"));

        QSignalSpy failures(&sync, &CloudSync::failed);
        sync.status();
        QVERIFY(failures.wait(5000));

        const auto error = failures.first().first().value<CloudError>();
        QVERIFY(error.unauthorized);
        QVERIFY(!error.forbidden);
    }
};

QTEST_GUILESS_MAIN(TestCloud)
#include "tst_cloud.moc"
