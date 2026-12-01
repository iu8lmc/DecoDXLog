#pragma once

#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QRegularExpression>
#include <cmath>
#include "core/JsonAmbiguity.h"

namespace decolog::core {

inline bool clubLogJsonId(const QJsonValue& value, qint64* output)
{
    qint64 id=0; bool ok=false;
    if (value.isString()) {
        const QString text=value.toString();
        static const QRegularExpression digits(QStringLiteral("\\A[0-9]+\\z"));
        if (digits.match(text).hasMatch()) id=text.toLongLong(&ok);
    } else if (value.isDouble()) {
        const double number=value.toDouble();
        if (std::isfinite(number) && number>0 && number<=9007199254740991.0 && std::floor(number)==number) {
            id=static_cast<qint64>(number); ok=true;
        }
    }
    if (!ok || id<=0) return false;
    if (output) *output=id;
    return true;
}

inline QString clubLogResponseMessage(const QJsonObject& body)
{
    const QString message = body.value(QStringLiteral("message")).toString();
    return message.isEmpty() ? body.value(QStringLiteral("error")).toObject()
                                   .value(QStringLiteral("message")).toString()
                             : message;
}

// Parse only states guaranteed by Club Log's upload documentation. Unknown or
// malformed responses never prove that a QSO was accepted.
struct ClubLogBatchEnvelope {
    enum class State { Invalid, Queued, Finished, Rejected, RateLimited };
    State state {State::Invalid};
    QString uploadId;
    QString message;
    QJsonObject body;
};

inline ClubLogBatchEnvelope parseClubLogBatchEnvelope(int httpStatus, const QByteArray& data, bool submission)
{
    ClubLogBatchEnvelope result;
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(data, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject() || jsonHasRepeatedObjectKey(data)) return result;
    result.body = document.object();
    result.message = clubLogResponseMessage(result.body);
    if (httpStatus == 429) { result.state = ClubLogBatchEnvelope::State::RateLimited; return result; }
    if (httpStatus == 401 || httpStatus == 403 || httpStatus == 409 || httpStatus == 422) {
        result.state = ClubLogBatchEnvelope::State::Rejected;
        return result;
    }
    const QString state = result.body.value(QStringLiteral("status")).toString();
    if (submission && httpStatus == 202 && state == QLatin1String("queued")) {
        const QJsonValue value = result.body.value(QStringLiteral("upload_id"));
        qint64 id=0;
        if (clubLogJsonId(value,&id)) {
            result.uploadId=QString::number(id);
            result.state = ClubLogBatchEnvelope::State::Queued;
        }
    } else if (!submission && httpStatus == 200) {
        if (state == QLatin1String("queued")) result.state = ClubLogBatchEnvelope::State::Queued;
        else if (state == QLatin1String("finished")) result.state = ClubLogBatchEnvelope::State::Finished;
    }
    return result;
}
}
