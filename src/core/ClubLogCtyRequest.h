#pragma once

#include <QNetworkRequest>
#include <QUrlQuery>
#include <functional>
#include <utility>

namespace decolog::core {
inline bool clubLogCtyNeedsStoredLegacyKey(const QString& credential, const QString& legacyKey, bool stored)
{
    return stored && legacyKey.trimmed().isEmpty() && !credential.trimmed().startsWith(QLatin1String("cl_"));
}
using ClubLogCtyKeyCallback = std::function<void(const QString&, const QString&)>;
using ClubLogCtyKeyReader = std::function<void(ClubLogCtyKeyCallback)>;
inline void resolveClubLogCtyKey(const QString& credential, const QString& legacyKey, bool stored,
                                 const ClubLogCtyKeyReader& readKey, ClubLogCtyKeyCallback done)
{
    if (!clubLogCtyNeedsStoredLegacyKey(credential,legacyKey,stored)) { done(legacyKey,{}); return; }
    readKey(std::move(done));
}
inline QNetworkRequest clubLogCtyRequest(const QString& credential, const QString& legacyKey)
{
    const QString token = credential.trimmed();
    if (token.startsWith(QLatin1String("cl_"))) {
        QNetworkRequest request{QUrl(QStringLiteral("https://clublog.org/api/v1/reference/cty"))};
        request.setRawHeader("Authorization", QByteArray("Bearer ") + token.toUtf8());
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        return request;
    }
    if (legacyKey.trimmed().isEmpty()) return QNetworkRequest();
    QUrl url(QStringLiteral("https://cdn.clublog.org/cty.php"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("api"), legacyKey.trimmed());
    url.setQuery(query);
    return QNetworkRequest(url);
}
}
