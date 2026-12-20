#include "core/LotwReportText.h"
#include <QHash>
#include <QVariantList>
#include <QStringList>

namespace decolog::core::lotwreporttext {
QString format(const QVariantMap& summary)
{
    QVariantMap run;
    for (const auto& value:summary.value(QStringLiteral("runs")).toList()) {
        const auto candidate=value.toMap();
        if (candidate.value(QStringLiteral("service")).toString()==QLatin1String("lotw")) run=candidate;
    }
    if (run.isEmpty()) return {};
    struct Entry { QString call,on,band,mode; bool confirmed{false}; QStringList changes; };
    QList<Entry> entries;
    QHash<qint64,int> byId;
    QStringList other;
    for (const auto& value:summary.value(QStringLiteral("rows")).toList()) {
        const auto row=value.toMap();
        if (row.value(QStringLiteral("service")).toString()!=QLatin1String("lotw")) continue;
        const QString kind=row.value(QStringLiteral("kind")).toString();
        const auto id=row.value(QStringLiteral("qsoId")).toLongLong();
        if (id>0 && (kind==QLatin1String("new") || kind==QLatin1String("details_updated") || kind==QLatin1String("own_location_updated"))) {
            if (!byId.contains(id)) {
                byId.insert(id,entries.size());
                entries.append({row.value("call").toString(),row.value("on").toString(),row.value("band").toString(),row.value("mode").toString(),false,{}});
            }
            auto& entry=entries[byId.value(id)];
            entry.confirmed |= kind==QLatin1String("new");
            const auto reason=row.value(QStringLiteral("reason")).toString();
            if (!reason.isEmpty() && !entry.changes.contains(reason)) entry.changes.append(reason);
        } else {
            other.append(QStringLiteral("%1: %2 - %3 - %4 - %5 - %6")
                .arg(kind,row.value("call").toString(),row.value("on").toString(),row.value("mode").toString(),
                     row.value("band").toString(),row.value("reason").toString()));
        }
    }
    QStringList lines{QStringLiteral("LoTW download report"),
        QStringLiteral("Download UTC: %1").arg(run.value(QStringLiteral("when")).toString()),
        QStringLiteral("New: %1 | Already marked: %2 | Not matched: %3 | Ambiguous: %4 | Invalid: %5 | Database errors: %6")
            .arg(run.value("confirmed").toInt()).arg(run.value("already").toInt()).arg(run.value("notFound").toInt())
            .arg(run.value("ambiguous").toInt()).arg(run.value("invalid").toInt()).arg(run.value("databaseErrors").toInt())};
    const auto error=run.value(QStringLiteral("error")).toString();
    if (!error.isEmpty()) lines << QStringLiteral("Download error: %1").arg(error);
    lines << QString();
    for (const auto& entry:entries) {
        QString line=QStringLiteral("%1 : %2 - %3 - %4 - %5")
            .arg(entry.confirmed?QStringLiteral("QSO confirmed"):QStringLiteral("QSO updated"),entry.call,entry.on,entry.mode,entry.band);
        if (!entry.changes.isEmpty()) line+=QStringLiteral(" - ")+entry.changes.join(QStringLiteral(" - "));
        lines << line;
    }
    if (!other.isEmpty()) lines << QString() << QStringLiteral("Records requiring review:") << other;
    lines << QString();
    return lines.join(QLatin1Char('\n'));
}
}
