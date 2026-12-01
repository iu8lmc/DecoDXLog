#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QList>
#include <QSet>
#include <QString>

namespace decolog::core {
// Call only after Qt has validated the complete JSON document. Qt otherwise
// discards repeated object keys, so retain the original spelling here.
inline bool jsonHasRepeatedObjectKey(const QByteArray& data)
{
    QList<char> containers; QList<QSet<QString>> keys;
    for (qsizetype i=0;i<data.size();++i) {
        const char c=data.at(i);
        if (c=='{' || c=='[') { containers.append(c); keys.append(QSet<QString>{}); continue; }
        if (c=='}' || c==']') { containers.removeLast(); keys.removeLast(); continue; }
        if (c!='"') continue;
        const qsizetype start=i;
        while (++i<data.size()) { if (data.at(i)=='\\') { ++i; continue; } if (data.at(i)=='"') break; }
        if (containers.isEmpty() || containers.last()!='{' || i>=data.size()) continue;
        qsizetype next=i+1;
        while (next<data.size() && (data.at(next)==' ' || data.at(next)=='\n' || data.at(next)=='\r' || data.at(next)=='\t')) ++next;
        if (next>=data.size() || data.at(next)!=':') continue;
        const auto key=QJsonDocument::fromJson(QByteArray("[")+data.mid(start,i-start+1)+']').array().first().toString();
        if (keys.last().contains(key)) return true;
        keys.last().insert(key);
    }
    return false;
}
}
