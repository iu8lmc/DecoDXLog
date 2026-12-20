#include "core/CredentialTransfer.h"
#include "core/CredentialStore.h"
#include "core/SecretVault.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QRegularExpression>
#include <QUuid>

namespace decolog::core::credentialtransfer {
namespace {
constexpr qsizetype kMaxEnvelope = 4 * 1024 * 1024;
constexpr qsizetype kMaxEntries = 1000;
bool fail(QString* error, const QString& message) { if (error) *error=message; return false; }
bool valid(const QList<Entry>& entries, QString* error)
{
    if (entries.size()>kMaxEntries) return fail(error,QStringLiteral("Too many credentials"));
    QSet<QString> services;
    for (const auto& service : CredentialStore::knownServices())
        if (service.id != QLatin1String("cloud")) services.insert(service.id);
    QSet<QString> identities;
    for (const auto& entry : entries) {
        const bool cluster=entry.service==QLatin1String("cluster-node") || entry.service==QLatin1String("cluster-commands");
        const bool legacyClubLog=entry.service==QLatin1String("clublog-legacy-apikey");
        const QString identity=entry.service + QChar(0x1f) + entry.profileUuid + QChar(0x1f) + entry.sourceId;
        const bool unsafeHost=entry.sourceHost.contains(QLatin1Char('@')) || entry.sourceHost.contains(QLatin1Char('/'))
            || entry.sourceHost.contains(QLatin1Char('?')) || entry.sourceHost.contains(QLatin1Char('#'))
            || entry.sourceHost.contains(QLatin1Char('\n')) || entry.sourceHost.contains(QLatin1Char('\r'))
            || entry.sourceHost.contains(QLatin1Char('\t'));
        if ((!services.contains(entry.service) && !cluster && !legacyClubLog) || entry.profileUuid.size()>128 || entry.account.size()>4096
            || entry.secret.isEmpty() || entry.secret.size()>65536 || identities.contains(identity)
            || (legacyClubLog && (!entry.profileUuid.isEmpty() || !entry.account.isEmpty()
                                   || entry.secret.trimmed().startsWith(QLatin1String("cl_"))))
            || (!entry.profileUuid.isEmpty() && !CredentialStore::profileServiceBases().contains(entry.service))
            || (cluster && (!entry.profileUuid.isEmpty() || entry.sourceId.isEmpty() || entry.sourceId.size()>128
                || !QRegularExpression(QStringLiteral("^[A-Za-z0-9._-]+$")).match(entry.sourceId).hasMatch()
                || entry.sourceHost.isEmpty() || entry.sourceHost.size()>512
                || unsafeHost || entry.sourcePort<1 || entry.sourcePort>65535 || entry.sourceLogin.size()>256
                || (entry.sourceType!=QLatin1String("cluster") && entry.sourceType!=QLatin1String("rbn")
                    && !(entry.service==QLatin1String("cluster-commands")
                        && (entry.sourceType==QLatin1String("hamalert") || entry.sourceType==QLatin1String("pota"))))))
            || (!cluster && (!entry.sourceId.isEmpty() || !entry.sourceHost.isEmpty() || entry.sourcePort!=0
                || !entry.sourceLogin.isEmpty() || !entry.sourceType.isEmpty())))
            return fail(error,QStringLiteral("Invalid or duplicated credential entry"));
        identities.insert(identity);
    }
    return true;
}
}

bool seal(const QList<Entry>& entries, const QString& password, QByteArray* envelope, QString* error, int omittedCount)
{
    if (envelope) envelope->clear();
    if (!envelope || !vault::available()) return fail(error,QStringLiteral("Secure credential export is unavailable"));
    if (password.isEmpty()) return fail(error,QStringLiteral("A password is required"));
    if (!valid(entries,error)) return false;
    if (omittedCount<0 || omittedCount>100000) return fail(error,QStringLiteral("Invalid omitted credential count"));
    QJsonArray rows;
    for (const auto& entry : entries) {
        QJsonObject row{{"service",entry.service},{"profileUuid",entry.profileUuid},
                        {"account",entry.account},{"secret",entry.secret}};
        if (entry.service==QLatin1String("cluster-node") || entry.service==QLatin1String("cluster-commands")) {
            row.insert("sourceId",entry.sourceId); row.insert("sourceHost",entry.sourceHost);
            row.insert("sourcePort",entry.sourcePort); row.insert("sourceLogin",entry.sourceLogin);
            row.insert("sourceType",entry.sourceType);
        }
        rows.append(row);
    }
    QJsonObject content{{"version",1},{"credentials",rows}};
    if (omittedCount) content.insert("omittedCount",omittedCount);
    const QByteArray plain=QJsonDocument(content).toJson(QJsonDocument::Compact);
    if (plain.size()>kMaxEnvelope/2) return fail(error,QStringLiteral("Credentials are too large"));
    const QString salt=QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QByteArray key=vault::deriveKey(password,QStringLiteral("settings-transfer:")+salt);
    const QString sealed=vault::seal(key,plain);
    if (sealed.isEmpty()) return fail(error,QStringLiteral("Could not protect credentials"));
    *envelope=QJsonDocument(QJsonObject{{"format","DecoDXLog protected credentials"},{"version",1},
        {"salt",salt},{"sealed",sealed}}).toJson(QJsonDocument::Compact);
    if (error) error->clear(); return true;
}

bool open(const QByteArray& envelope, const QString& password, QList<Entry>* entries, QString* error, int* omittedCount)
{
    if (entries) entries->clear();
    if (omittedCount) *omittedCount=0;
    if (!entries || !vault::available()) return fail(error,QStringLiteral("Secure credential import is unavailable"));
    if (password.isEmpty() || envelope.size()>kMaxEnvelope) return fail(error,QStringLiteral("Invalid protected credentials"));
    QJsonParseError parse; const auto document=QJsonDocument::fromJson(envelope,&parse);
    const auto root=document.object(); const QString salt=root.value("salt").toString();
    const QString sealed=root.value("sealed").toString();
    const auto decoded=QByteArray::fromBase64Encoding(sealed.toLatin1(),QByteArray::AbortOnBase64DecodingErrors);
    if (parse.error!=QJsonParseError::NoError || !document.isObject() || root.size()!=4
        || root.value("format").toString()!=QLatin1String("DecoDXLog protected credentials")
        || root.value("version").toInt(-1)!=1 || QUuid(salt).isNull() || !decoded || decoded.decoded.size()<28)
        return fail(error,QStringLiteral("Invalid protected credentials"));
    const auto key=vault::deriveKey(password,QStringLiteral("settings-transfer:")+salt);
    const auto plain=vault::unseal(key,sealed);
    if (!plain) return fail(error,QStringLiteral("Password incorrect or credential file changed"));
    const auto body=QJsonDocument::fromJson(*plain,&parse); const auto object=body.object();
    const auto omitted=object.value("omittedCount");
    if (parse.error!=QJsonParseError::NoError || !body.isObject()
        || object.size()!=(omitted.isUndefined() ? 2 : 3)
        || object.value("version").toInt(-1)!=1 || !object.value("credentials").isArray())
        return fail(error,QStringLiteral("Invalid credential contents"));
    if (!omitted.isUndefined() && (!omitted.isDouble() || omitted.toDouble()!=omitted.toInt(-1)
        || omitted.toInt()<1 || omitted.toInt()>100000)) return fail(error,QStringLiteral("Invalid omitted credential count"));
    const auto rows=object.value("credentials").toArray();
    if (rows.size()>kMaxEntries) return fail(error,QStringLiteral("Too many credentials"));
    QList<Entry> result;
    for (const auto& value : rows) {
        const auto row=value.toObject();
        const bool cluster=row.value("service").toString()==QLatin1String("cluster-node")
            || row.value("service").toString()==QLatin1String("cluster-commands");
        if (!value.isObject() || row.size()!=(cluster ? 9 : 4) || !row.value("service").isString()
            || !row.value("profileUuid").isString() || !row.value("account").isString() || !row.value("secret").isString())
            return fail(error,QStringLiteral("Invalid credential contents"));
        Entry entry{row.value("service").toString(),row.value("profileUuid").toString(),
                    row.value("account").toString(),row.value("secret").toString()};
        if (cluster) {
            if (!row.value("sourceId").isString() || !row.value("sourceHost").isString()
                || !row.value("sourcePort").isDouble() || row.value("sourcePort").toDouble()!=row.value("sourcePort").toInt(-1)
                || !row.value("sourceLogin").isString() || !row.value("sourceType").isString())
                return fail(error,QStringLiteral("Invalid credential contents"));
            entry.sourceId=row.value("sourceId").toString(); entry.sourceHost=row.value("sourceHost").toString();
            entry.sourcePort=row.value("sourcePort").toInt(); entry.sourceLogin=row.value("sourceLogin").toString();
            entry.sourceType=row.value("sourceType").toString();
        }
        result.append(entry);
    }
    if (!valid(result,error)) return false;
    *entries=result; if (omittedCount) *omittedCount=omitted.toInt(); if (error) error->clear(); return true;
}
}
