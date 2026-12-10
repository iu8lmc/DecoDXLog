#include "core/Lotw.h"

#include "core/NetworkError.h"

#include <QCoreApplication>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrlQuery>

namespace decolog::core {

namespace lotw {

Report parseReport(const QByteArray& data)
{
    Report report;
    if (!data.toLower().contains("<eoh>")) {
        const QByteArray lower = data.left(8192).toLower();
        if (lower.contains("password incorrect") || lower.contains("username/password"))
            report.error = QCoreApplication::translate("Lotw", "LoTW: username or password incorrect");
        else if (lower.contains("<html"))
            report.error = QCoreApplication::translate("Lotw", "LoTW: the server answered with a web page, not with ADIF");
        else
            report.error = QCoreApplication::translate("Lotw", "LoTW: unexpected answer");
        return report;
    }

    const AdifDocument doc = adif::parse(data);
    const bool trailingEof = doc.unterminatedRecord && !doc.records.isEmpty()
        && doc.records.last().fields().size() == 1
        && doc.records.last().contains(QStringLiteral("APP_LOTW_EOF"));
    if (doc.unterminatedTag || (doc.unterminatedRecord && !trailingEof)) {
        report.error = QCoreApplication::translate("Lotw", "LoTW: incomplete report (unterminated record or tag)");
        return report;
    }
    if (doc.invalidFieldLength) {
        report.error = QCoreApplication::translate("Lotw", "LoTW: invalid ADIF field length in report");
        return report;
    }
    if (doc.conflictingRecordFields) {
        report.error = QCoreApplication::translate("Lotw", "LoTW: conflicting repeated field %1 in record %2; review the report")
            .arg(doc.firstConflictingField).arg(doc.firstConflictingRecord);
        return report;
    }
    report.lastQsl = doc.header.value(QStringLiteral("APP_LOTW_LASTQSL")).trimmed();
    bool ok = false;
    const int declared = doc.header.value(QStringLiteral("APP_LOTW_NUMREC")).trimmed().toInt(&ok);
    report.declaredRecords = ok ? declared : -1;
    int records = 0;
    for (const AdifRecord& r : doc.records) {
        // LoTW's deprecated EOF marker is not an ADIF QSO record and may
        // appear after the final EOR without another EOR.
        if (r.fields().size() == 1 && r.contains(QStringLiteral("APP_LOTW_EOF")))
            continue;
        ++records;
    }
    if (ok && (declared < 0 || declared != records)) {
        report.error = QCoreApplication::translate("Lotw", "LoTW: incomplete report (expected %1 records, received %2)")
                           .arg(declared).arg(records);
        return report;
    }
    for (const AdifRecord& r : doc.records) {
        const QString status = r.value(QStringLiteral("QSL_RCVD")).trimmed().toUpper();
        if (status == QLatin1String("Y")) report.confirmations << r;
        else if (status == QLatin1String("N")) report.unconfirmed << r;
    }
    report.ok = true;
    return report;
}

} // namespace lotw

LotwClient::LotwClient(QObject* parent)
    : QObject(parent)
    , m_net(new QNetworkAccessManager(this))
{
}

void LotwClient::download(const QString& user, const QString& password, const QString& since,
                          const QDate& from, const QDate& to, bool includeUnconfirmed)
{
    if (m_reply)
        return;
    if (user.trimmed().isEmpty() || password.trimmed().isEmpty()) {
        lotw::Report report;
        report.error = tr("LoTW: username and password are required");
        emit finished(report);
        return;
    }
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("login"), user);
    q.addQueryItem(QStringLiteral("password"), password);
    q.addQueryItem(QStringLiteral("qso_query"), QStringLiteral("1"));
    q.addQueryItem(QStringLiteral("qso_qsl"), QStringLiteral("yes"));
    q.addQueryItem(QStringLiteral("qso_qsldetail"), QStringLiteral("yes"));
    q.addQueryItem(QStringLiteral("qso_mydetail"), QStringLiteral("yes"));
    q.addQueryItem(QStringLiteral("qso_withown"), QStringLiteral("yes"));
    // Missing qso_qslsince asks LoTW for its server-side last download, not all.
    q.addQueryItem(QStringLiteral("qso_qslsince"), since.trimmed().isEmpty()
                       ? QStringLiteral("1900-01-01") : since.trimmed());
    // Il periodo dei QSO (non delle conferme): qso_startdate e qso_enddate.
    if (from.isValid())
        q.addQueryItem(QStringLiteral("qso_startdate"), from.toString(Qt::ISODate));
    if (to.isValid())
        q.addQueryItem(QStringLiteral("qso_enddate"), to.toString(Qt::ISODate));
    // LoTW vuole le credenziali nella query, solo su HTTPS; l'URL non si scrive
    // da nessuna parte e gli errori lo tolgono (NetworkError.h).
    QUrl url = m_url;
    url.setQuery(q);
    QNetworkRequest request(url);
    network::useHttp11(request);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("DecoDXLog/%1").arg(QCoreApplication::applicationVersion()));
    // Il primo sync di un log grande puo' durare minuti: LoTW prepara il file
    // prima di mandare il primo byte.
    request.setTransferTimeout(300'000);
    QUrlQuery allQuery(q);
    allQuery.removeAllQueryItems(QStringLiteral("qso_qsl"));
    allQuery.removeAllQueryItems(QStringLiteral("qso_qslsince"));
    allQuery.addQueryItem(QStringLiteral("qso_qsl"), QStringLiteral("no"));
    allQuery.addQueryItem(QStringLiteral("qso_qsorxsince"), QStringLiteral("1900-01-01"));
    QUrl allUrl = m_url;
    allUrl.setQuery(allQuery);
    m_reply = m_net->get(request);
    connect(m_reply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64) {
        emit progress(received);
    });
    connect(m_reply, &QNetworkReply::finished, this, [this, includeUnconfirmed, allUrl] {
        QNetworkReply* reply = m_reply;
        m_reply = nullptr;
        reply->deleteLater();
        lotw::Report report;
        if (reply->error() == QNetworkReply::OperationCanceledError) {
            report.error = tr("LoTW: download cancelled");
        } else if (reply->error() != QNetworkReply::NoError) {
            report.error = tr("LoTW: %1").arg(network::safeErrorString(reply));
        } else {
            report = lotw::parseReport(reply->readAll());
        }
        if (report.ok && includeUnconfirmed) {
            QNetworkRequest allRequest(allUrl);
            network::useHttp11(allRequest);
            allRequest.setHeader(QNetworkRequest::UserAgentHeader,
                                 QStringLiteral("DecoDXLog/%1").arg(QCoreApplication::applicationVersion()));
            allRequest.setTransferTimeout(300'000);
            m_reply = m_net->get(allRequest);
            connect(m_reply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64) { emit progress(received); });
            connect(m_reply, &QNetworkReply::finished, this, [this, report] {
                QNetworkReply* allReply = m_reply;
                m_reply = nullptr;
                allReply->deleteLater();
                lotw::Report combined = report;
                if (allReply->error() == QNetworkReply::OperationCanceledError) {
                    combined.ok = false;
                    combined.error = tr("LoTW: download cancelled");
                } else if (allReply->error() != QNetworkReply::NoError) {
                    combined.ok = false;
                    combined.error = tr("LoTW: %1").arg(network::safeErrorString(allReply));
                } else {
                    const auto all = lotw::parseReport(allReply->readAll());
                    if (!all.ok) { combined.ok = false; combined.error = all.error; }
                    else combined.unconfirmed = all.unconfirmed;
                }
                emit finished(combined);
            });
            return;
        }
        emit finished(report);
    });
}

void LotwClient::cancel()
{
    if (m_reply)
        m_reply->abort();
}

} // namespace decolog::core
