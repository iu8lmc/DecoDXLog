// Optional encrypted credential export for a settings transfer. Plaintext must
// remain in memory and must never be written to QSettings or the log database.
#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

namespace decolog::core::credentialtransfer {
struct Entry {
    QString service;
    QString profileUuid; // empty for the general service account
    QString account;
    QString secret;
    QString sourceId{};
    QString sourceHost{};
    int sourcePort{0};
    QString sourceLogin{};
    QString sourceType{};
};

// Cloud session tokens and machine identities are deliberately not transferable.
bool seal(const QList<Entry>& entries, const QString& password, QByteArray* envelope, QString* error, int omittedCount=0);
bool open(const QByteArray& envelope, const QString& password, QList<Entry>* entries, QString* error, int* omittedCount=nullptr);
}
