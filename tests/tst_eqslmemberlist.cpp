#include "core/EqslMemberList.h"

#include <QDateTime>
#include <QFile>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>

using namespace decolog::core;

namespace {

const QByteArray header = "# Callsign,GridSquare,AG,Last_Upload_Date\r\n";
const QByteArray downloaded = header + "9H1SR,JM75fv,Y,20261124\r\n"
                                      "9A3NM/P,,N,\r\nZZZZZZ\r\n\r\n";
const QByteArray cached = header + "K1OLD,FN31,N,\r\nZZZZZZ\r\n";

class CsvServer : public QTcpServer {
public:
    QByteArray payload;
    int requests = 0;

    CsvServer()
    {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (auto* socket = nextPendingConnection()) {
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
                    if (!socket->peek(socket->bytesAvailable()).contains("\r\n\r\n"))
                        return;
                    socket->readAll();
                    ++requests;
                    socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/csv\r\nConnection: close\r\nContent-Length: "
                                  + QByteArray::number(payload.size()) + "\r\n\r\n" + payload);
                    socket->disconnectFromHost();
                });
            }
        });
    }

    QUrl url() const
    {
        return QUrl(QStringLiteral("http://127.0.0.1:%1/members.csv").arg(serverPort()));
    }
};

bool writeCache(const QString& path, const QByteArray& bytes, const QDateTime& modified)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size()
        && file.flush() && file.setFileTime(modified, QFileDevice::FileModificationTime);
}

} // namespace

class TestEqslMemberList : public QObject {
    Q_OBJECT

private slots:
    void successfulRefreshReplacesStaleList()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString path = directory.filePath("members.csv");
        QVERIFY(writeCache(path, cached, QDateTime::currentDateTimeUtc().addDays(-7)));
        CsvServer server;
        server.payload = downloaded;
        QVERIFY(server.listen(QHostAddress::LocalHost));

        EqslMemberList members;
        QSignalSpy refreshed(&members, &EqslMemberList::refreshFinished);
        members.start(path, server.url());
        QTRY_COMPARE(refreshed.count(), 1);
        QVERIFY(refreshed.first().first().toBool());
        QCOMPARE(server.requests, 1);
        QVERIFY(members.contains(" 9h1sr "));
        QVERIFY(members.contains("9a3nm/p"));  // Non-AG registrations count as members too.
        QVERIFY(!members.contains("9A3NM"));
        QVERIFY(!members.contains("9H1SR/P"));
        QVERIFY(!members.contains("K1OLD"));
        QVERIFY(!members.contains("ZZZZZZ"));

        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), downloaded);
        file.close();

        EqslMemberList reopened;
        QSignalSpy loaded(&reopened, &EqslMemberList::changed);
        reopened.start(path, server.url());
        QTRY_VERIFY(!loaded.isEmpty());
        QVERIFY(reopened.contains("9H1SR"));
        QCOMPARE(server.requests, 1);
    }

    void firstLaunchDownloadsList()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString path = directory.filePath("members.csv");
        CsvServer server;
        server.payload = downloaded;
        QVERIFY(server.listen(QHostAddress::LocalHost));

        EqslMemberList members;
        QSignalSpy refreshed(&members, &EqslMemberList::refreshFinished);
        QVERIFY(!members.contains("9H1SR"));
        members.start(path, server.url());
        QTRY_COMPARE(refreshed.count(), 1);
        QVERIFY(refreshed.first().first().toBool());
        QVERIFY(members.contains("9H1SR"));
        QVERIFY(!members.contains("K1OLD"));
        QVERIFY(QFile::exists(path));
    }

    void badDownloadRetainsStaleList_data()
    {
        QTest::addColumn<QByteArray>("response");
        QTest::newRow("truncated after complete record")
            << QByteArray(header + "9H1SR,JM75fv,Y,20261124\r\n");
        QTest::newRow("html instead of csv")
            << QByteArray("<html><body>Service unavailable</body></html>");
    }

    void badDownloadRetainsStaleList()
    {
        QFETCH(QByteArray, response);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString path = directory.filePath("members.csv");
        QVERIFY(writeCache(path, cached, QDateTime::currentDateTimeUtc().addDays(-7)));
        CsvServer server;
        server.payload = response;
        QVERIFY(server.listen(QHostAddress::LocalHost));

        EqslMemberList members;
        QSignalSpy refreshed(&members, &EqslMemberList::refreshFinished);
        members.start(path, server.url());
        QTRY_COMPARE(refreshed.count(), 1);
        QVERIFY(!refreshed.first().first().toBool());
        QVERIFY(members.contains("K1OLD"));
        QVERIFY(!members.contains("9H1SR"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), cached);
    }
};

QTEST_GUILESS_MAIN(TestEqslMemberList)
#include "tst_eqslmemberlist.moc"
