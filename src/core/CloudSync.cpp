#include "core/CloudSync.h"

#include "core/NetworkError.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStringList>
#include <QUrlQuery>
#include <limits>

namespace decolog::core {

namespace {

QUrl endpoint(const QUrl& base, const QString& path)
{
    QUrl url = base;
    QString root = url.path();
    while (root.endsWith(QLatin1Char('/')))
        root.chop(1);
    url.setPath(root + path);
    return url;
}

} // namespace

namespace cloudsync {

bool supportsCampaignPreconditions(const QVariantMap& health)
{
    if (health.value(QStringLiteral("status")).toString()!=QLatin1String("ok") ||
        health.value(QStringLiteral("service")).toString()!=QLatin1String("decolog-cloud")) return false;
    const auto features=health.value(QStringLiteral("features"));
    if (features.metaType().id()!=QMetaType::QVariantList) return false;
    for (const auto& feature : features.toList())
        if (feature.metaType().id()==QMetaType::QString && feature.toString()==QLatin1String("campaign-cas-v1")) return true;
    return false;
}

QString detailOf(const QJsonValue& value)
{
    if (value.isString())
        return value.toString();

    if (value.isArray()) {
        QStringList reasons;
        for (const QJsonValue& item : value.toArray()) {
            const QJsonObject entry = item.toObject();
            const QString message = entry.value(QStringLiteral("msg")).toString();
            if (message.isEmpty())
                continue;
            // L'ultimo pezzo di "loc" e' il campo: ["body", "password"] -> password.
            QString field;
            for (const QJsonValue& part : entry.value(QStringLiteral("loc")).toArray()) {
                const QString name = part.toString();
                if (!name.isEmpty() && name != QLatin1String("body"))
                    field = name;
            }
            reasons << (field.isEmpty() ? message : field + QStringLiteral(": ") + message);
        }
        return reasons.join(QStringLiteral("; "));
    }

    if (value.isObject())
        return value.toObject().value(QStringLiteral("msg")).toString();
    return {};
}

} // namespace cloudsync

CloudSync::CloudSync(QObject* parent)
    : QObject(parent)
    , m_net(new QNetworkAccessManager(this))
{
}

void CloudSync::addHeaders(QNetworkRequest& request) const
{
    network::useHttp11(request);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("DecoDXLog/%1").arg(QCoreApplication::applicationVersion()));
    request.setTransferTimeout(60'000);
    // Il log su cui si lavora, se non e' quello dell'account.
    if (!m_sharedLog.isEmpty())
        request.setRawHeader("X-DecoLog-Log", m_sharedLog.toUtf8());
}

QNetworkReply* CloudSync::send(const QString& path, const QVariantMap& body, bool authenticated)
{
    QNetworkRequest request(endpoint(m_base, path));
    addHeaders(request);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    if (authenticated && !m_token.isEmpty())
        request.setRawHeader("Authorization", "Bearer " + m_token.toUtf8());
    const QByteArray payload = QJsonDocument(QJsonObject::fromVariantMap(body)).toJson(QJsonDocument::Compact);
    return m_net->post(request, payload);
}

QNetworkReply* CloudSync::get(const QString& path, const QVariantMap& query)
{
    QUrl url = endpoint(m_base, path);
    QUrlQuery q;
    for (auto it = query.cbegin(); it != query.cend(); ++it)
        q.addQueryItem(it.key(), it.value().toString());
    url.setQuery(q);

    QNetworkRequest request(url);
    addHeaders(request);
    if (!m_token.isEmpty())
        request.setRawHeader("Authorization", "Bearer " + m_token.toUtf8());
    return m_net->get(request);
}

QNetworkReply* CloudSync::remove(const QString& path)
{
    QNetworkRequest request(endpoint(m_base, path));
    addHeaders(request);
    if (!m_token.isEmpty())
        request.setRawHeader("Authorization", "Bearer " + m_token.toUtf8());
    return m_net->deleteResource(request);
}

void CloudSync::watchTeam(QNetworkReply* reply, const QString& what)
{
    connect(reply, &QNetworkReply::finished, this, [this, reply, what] {
        reply->deleteLater();
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QJsonObject answer = QJsonDocument::fromJson(reply->readAll()).object();
        if (reply->error() != QNetworkReply::NoError || code >= 400) {
            QString message = cloudsync::detailOf(answer.value(QStringLiteral("detail")));
            // Un server che non sa dei log condivisi risponde 404 a tutto /v1/team.
            if (code == 404 && what == QLatin1String("team"))
                message = tr("This Cloud server does not know shared logs yet: it has to be updated.");
            emit teamFailed(what, message.isEmpty() ? network::safeErrorString(reply) : message);
            return;
        }
        emit teamReply(what, answer.toVariantMap());
    });
}

void CloudSync::team()
{
    watchTeam(get(QStringLiteral("/v1/team"), {}), QStringLiteral("team"));
}

void CloudSync::capabilities(const QString& requestId)
{
    watchTeam(get(QStringLiteral("/v1/health"), {}), QStringLiteral("capabilities:")+requestId);
}

void CloudSync::teamInvite(const QString& role, int days)
{
    watchTeam(send(QStringLiteral("/v1/team/invite"),
                   {{QStringLiteral("role"), role}, {QStringLiteral("days"), days}}, true),
              QStringLiteral("invite"));
}

void CloudSync::teamJoin(const QString& code)
{
    watchTeam(send(QStringLiteral("/v1/team/join"), {{QStringLiteral("code"), code.trimmed()}}, true),
              QStringLiteral("join"));
}

void CloudSync::teamRemoveMember(const QString& callsign)
{
    watchTeam(remove(QStringLiteral("/v1/team/members/") + QString::fromLatin1(QUrl::toPercentEncoding(callsign))),
              QStringLiteral("remove"));
}

void CloudSync::teamLeave(const QString& log)
{
    watchTeam(remove(QStringLiteral("/v1/team/memberships/") + QString::fromLatin1(QUrl::toPercentEncoding(log))),
              QStringLiteral("leave"));
}

void CloudSync::watch(QNetworkReply* reply, const QString& what, quint64 statusGeneration)
{
    m_busy = true;
    connect(reply, &QNetworkReply::finished, this, [this, reply, what, statusGeneration] {
        reply->deleteLater();
        if (what == QLatin1String("status") && statusGeneration != m_statusGeneration) return;
        m_busy = false;
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray body = reply->readAll();
        const QJsonObject answer = QJsonDocument::fromJson(body).object();

        if (reply->error() != QNetworkReply::NoError || code >= 400) {
            CloudError error;
            error.operation = what;
            error.ok = false;
            error.unauthorized = code == 401;
            error.forbidden = code == 403;
            // Rete giu', servizio in manutenzione, troppe richieste: si riprova.
            error.retryLater = code == 0 || code == 429 || code >= 500;
            const QString detail = cloudsync::detailOf(answer.value(QStringLiteral("detail")));
            error.message = detail.isEmpty() ? network::safeErrorString(reply) : detail;
            // Un 404 su una richiesta che il programma sa fare vuol dire che il
            // server e' piu' vecchio del programma: "Not Found" non lo direbbe a
            // nessuno, e chi legge pensa che sia rotto il suo DecoDXLog.
            if (code == 404) {
                error.message = tr("This Cloud server does not know this request (%1): it is older than "
                                   "your DecoDXLog and has to be updated.").arg(what);
            }
            emit failed(error);
            return;
        }

        if (what == QLatin1String("auth")) {
            emit loggedIn(answer.value(QStringLiteral("token")).toString(),
                          answer.value(QStringLiteral("callsign")).toString());
            return;
        }
        auto list = [&answer](const char* name) {
            QVariantList out;
            for (const QJsonValue& value : answer.value(QLatin1String(name)).toArray())
                out << value.toObject().toVariantMap();
            return out;
        };
        if (what == QLatin1String("push")) {
            emit pushed(list("results"), list("docResults"),
                        static_cast<qint64>(answer.value(QStringLiteral("cursor")).toDouble()));
            return;
        }
        if (what == QLatin1String("pull")) {
            const auto qsos = answer.value(QStringLiteral("qsos"));
            const auto docs = answer.value(QStringLiteral("docs"));
            const auto cursor = answer.value(QStringLiteral("cursor"));
            const auto more = answer.value(QStringLiteral("more"));
            bool valid = qsos.isArray() && docs.isArray() && cursor.isDouble() && cursor.toInteger(-1) >= 0 && more.isBool();
            for (const auto& value : qsos.toArray()) {
                const auto qso = value.toObject();
                const auto revision = qso.value(QStringLiteral("revision"));
                const auto deleted = qso.value(QStringLiteral("deleted"));
                valid = valid && value.isObject() && qso.value(QStringLiteral("uuid")).isString()
                    && !qso.value(QStringLiteral("uuid")).toString().trimmed().isEmpty()
                    && revision.isDouble() && revision.toInteger(-1) > 0
                    && revision.toInteger(-1) <= std::numeric_limits<int>::max() && deleted.isBool()
                    && (deleted.toBool() || qso.value(QStringLiteral("fields")).isObject());
            }
            for (const auto& value : docs.toArray()) valid = valid && value.isObject();
            if (!valid) {
                CloudError error; error.ok = false; error.operation = what;
                error.message = tr("Invalid Cloud download response");
                emit failed(error);
                return;
            }
            emit pulled(list("qsos"), list("docs"),
                        cursor.toInteger(), more.toBool());
            return;
        }
        if (what == QLatin1String("purge")) {
            emit purged(answer.value(QStringLiteral("deleted")).toObject().toVariantMap());
            return;
        }
        emit statusReady(answer.toVariantMap());
    });
}

void CloudSync::signup(const QString& callsign, const QString& password)
{
    watch(send(QStringLiteral("/v1/auth/signup"),
               {{QStringLiteral("callsign"), callsign},
                {QStringLiteral("password"), password},
                {QStringLiteral("device"), m_device}},
               false),
          QStringLiteral("auth"));
}

void CloudSync::login(const QString& callsign, const QString& password)
{
    watch(send(QStringLiteral("/v1/auth/token"),
               {{QStringLiteral("callsign"), callsign},
                {QStringLiteral("password"), password},
                {QStringLiteral("device"), m_device}},
               false),
          QStringLiteral("auth"));
}

void CloudSync::purge(const QString& confirm)
{
    watch(send(QStringLiteral("/v1/account/purge"), {{QStringLiteral("confirm"), confirm}}, true),
          QStringLiteral("purge"));
}

void CloudSync::reportPresence(const QVariantMap& state)
{
    if (m_token.isEmpty())
        return;
    QVariantMap body = state;
    body.insert(QStringLiteral("device"), m_device);
    // Si manda e si lascia andare: la frequenza di adesso, fra dieci secondi,
    // e' gia' un'altra. Niente watch(), cosi' un errore non finisce nel
    // registro e non tocca lo stato del sync.
    QNetworkReply* reply = send(QStringLiteral("/v1/presence"), body, true);
    connect(reply, &QNetworkReply::finished, reply, &QNetworkReply::deleteLater);
}

void CloudSync::push(const QVariantList& qsos, const QVariantList& docs)
{
    watch(send(QStringLiteral("/v1/sync/push"),
               {{QStringLiteral("device"), m_device},
                {QStringLiteral("qsos"), qsos},
                {QStringLiteral("docs"), docs}}, true),
          QStringLiteral("push"));
}

void CloudSync::pull(qint64 since, int limit)
{
    QVariantMap query{{QStringLiteral("since"), QString::number(since)}};
    if (limit > 0)
        query.insert(QStringLiteral("limit"), QString::number(limit));
    watch(get(QStringLiteral("/v1/sync/pull"), query), QStringLiteral("pull"));
}

void CloudSync::qsoHistory(const QString& uuid, qint64 afterId)
{
    const QString path = QStringLiteral("/v1/sync/history/") + QString::fromLatin1(QUrl::toPercentEncoding(uuid));
    watchTeam(get(path, {{QStringLiteral("afterId"), QString::number(afterId)}, {QStringLiteral("limit"), 50}}),
              QStringLiteral("qsohistory"));
}

void CloudSync::status()
{
    watch(get(QStringLiteral("/v1/sync/status"), {}), QStringLiteral("status"), ++m_statusGeneration);
}

void CloudSync::cancel()
{
    m_busy = false;
}

} // namespace decolog::core
