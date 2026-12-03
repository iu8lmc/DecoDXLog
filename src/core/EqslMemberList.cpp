#include "EqslMemberList.h"

#include "NetworkError.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSaveFile>
#include <QStandardPaths>

#include <memory>

namespace decolog::core {
namespace {

constexpr int hourMs = 60 * 60 * 1000;
constexpr int dayMs = 24 * hourMs;
constexpr qsizetype maxBytes = 32 * 1024 * 1024;
constexpr char sourceUrl[] = "https://www.eqsl.cc/DownloadedFiles/eQSLMemberList.csv";

QSet<QByteArray> parseMembers(QByteArrayView bytes)
{
    QSet<QByteArray> members;
    bool header = false, end = false;
    while (!bytes.empty()) {
        const auto newline = bytes.indexOf('\n');
        const auto line = (newline < 0 ? bytes : bytes.first(newline)).trimmed();
        bytes = newline < 0 ? QByteArrayView{} : bytes.sliced(newline + 1);
        if (line.empty())
            continue;
        if (!header) {
            if (line != "# Callsign,GridSquare,AG,Last_Upload_Date")
                return {};
            header = true;
            continue;
        }
        if (end)
            return {};
        if (line == "ZZZZZZ") {
            end = true;
            continue;
        }
        const auto first = line.indexOf(',');
        const auto second = line.indexOf(',', first + 1);
        const auto third = line.indexOf(',', second + 1);
        if (first < 1 || second <= first || third <= second || line.indexOf(',', third + 1) >= 0)
            continue;
        // The flag describes authenticity. Both Y and N refer to registered members.
        const auto ag = line.sliced(second + 1, third - second - 1);
        const auto call = line.first(first).trimmed();
        if ((ag == "Y" || ag == "N") && !call.empty())
            members.insert(call.toByteArray().toUpper());
    }
    return end ? members : QSet<QByteArray>{};
}

void saveCache(const QString& path, const QByteArray& data)
{
    if (QDir().mkpath(QFileInfo(path).absolutePath())) {
        QSaveFile cache(path);
        if (cache.open(QIODevice::WriteOnly) && cache.write(data) == data.size())
            cache.commit();
    }
}

} // namespace

EqslMemberList::EqslMemberList(QObject* parent) : QObject(parent)
{
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &EqslMemberList::refresh);
}

EqslMemberList::~EqslMemberList()
{
    // Queued deliveries to this object are discarded on destruction. Wait until
    // workers have finished scheduling them before releasing the receiver.
    m_worker.waitForDone();
}

bool EqslMemberList::contains(const QString& callsign) const
{
    return m_members.contains(callsign.trimmed().toUpper().toLatin1());
}

void EqslMemberList::start(const QString& cacheFile, const QUrl& source)
{
    if (!m_cacheFile.isEmpty())
        return;
    m_cacheFile = cacheFile;
    if (m_cacheFile.isEmpty()) {
        const QString root = qEnvironmentVariable("DECODXLOG_DATA_ROOT");
        const QString dir = root.isEmpty()
            ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
            : QDir(root).filePath(QStringLiteral("Decodium/DecoDXLog"));
        m_cacheFile = QDir(dir).filePath(QStringLiteral("eqsl-members.csv"));
    }
    m_source = source.isEmpty() ? QUrl(QString::fromLatin1(sourceUrl)) : source;
    m_worker.start([this, path = m_cacheFile] {
        QFile file(path);
        QSet<QByteArray> members;
        QDateTime modified;
        if (file.open(QIODevice::ReadOnly) && file.size() <= maxBytes) {
            const auto bytes = file.read(maxBytes + 1);
            if (bytes.size() <= maxBytes && file.error() == QFile::NoError) {
                members = parseMembers(bytes);
                modified = QFileInfo(file).lastModified();
            }
        }
        QMetaObject::invokeMethod(this, [this, members = std::move(members), modified]() mutable {
            const auto ageMs = modified.msecsTo(QDateTime::currentDateTime());
            if (!members.isEmpty()) {
                m_members = std::move(members);
                emit changed();
                if (ageMs >= 0 && ageMs < dayMs) {
                    m_timer.start(dayMs - int(ageMs));
                    return;
                }
            }
            refresh();
        }, Qt::QueuedConnection);
    });
}

void EqslMemberList::refresh()
{
    if (!m_network)
        m_network = new QNetworkAccessManager(this);
    QNetworkRequest request(m_source);
    network::useHttp11(request);
    request.setTransferTimeout(120'000);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("DecoDXLog/")
                      + QCoreApplication::applicationVersion());
    auto* reply = m_network->get(request);
    reply->setReadBufferSize(256 * 1024);
    auto buffer = std::make_shared<QByteArray>();
    auto readAvailable = [reply, buffer] {
        if (reply->bytesAvailable() > maxBytes - buffer->size()) {
            if (reply->isRunning())
                reply->abort();
            return false;
        }
        buffer->append(reply->readAll());
        return true;
    };
    connect(reply, &QNetworkReply::readyRead, this, readAvailable);
    connect(reply, &QNetworkReply::finished, this, [this, reply, buffer, readAvailable] {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError ||
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200 ||
            !readAvailable()) {
            finishRefresh(false);
            return;
        }
        m_worker.start([this, bytes = std::move(*buffer), path = m_cacheFile] {
            auto members = parseMembers(bytes);
            if (!members.isEmpty())
                saveCache(path, bytes);
            QMetaObject::invokeMethod(this, [this, members = std::move(members)]() mutable {
                const bool valid = !members.isEmpty();
                if (valid) {
                    m_members = std::move(members);
                    emit changed();
                }
                finishRefresh(valid);
            }, Qt::QueuedConnection);
        });
    });
}

void EqslMemberList::finishRefresh(bool accepted)
{
    m_timer.start(accepted ? dayMs : hourMs);
    emit refreshFinished(accepted);
}

} // namespace decolog::core
