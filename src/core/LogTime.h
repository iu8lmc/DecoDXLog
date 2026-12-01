#pragma once

#include <QDateTime>
#include <QTimeZone>

namespace decolog::core::logtime {
// Applies only to timestamps read from the log: legacy unzoned values are UTC wall time.
inline QDateTime fromStoredQso(const QString& value)
{
    // Interpret legacy wall times as UTC before parsing. Parsing in the local
    // zone first can normalize nonexistent times across a DST transition.
    QString iso=value;
    const QString timePart=iso.mid(10);
    if (!timePart.contains(QLatin1Char('+')) && !timePart.contains(QLatin1Char('-')) &&
        !timePart.endsWith(QLatin1Char('Z'),Qt::CaseInsensitive)) {
        if (iso.size()==10) iso+=QStringLiteral("T00:00:00");
        iso+=QLatin1Char('Z');
    }
    QDateTime time=QDateTime::fromString(iso,Qt::ISODateWithMs);
    if (!time.isValid()) return {};
    return time.toUTC();
}
}
