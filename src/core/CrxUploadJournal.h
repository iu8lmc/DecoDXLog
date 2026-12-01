#pragma once

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDateTime>
#include <QLockFile>
#include <QSettings>

namespace decolog::core {
// Non-secret, single-flight recovery record. A pending record is never
// replaced; acknowledgement requires the nonce from the reviewed snapshot.
class CrxUploadJournal {
public:
    explicit CrxUploadJournal(QSettings& settings) : m_settings(settings) {}
    bool pending() const { return m_settings.contains(key()); }
    QJsonObject info() const { return QJsonDocument::fromJson(m_settings.value(key()).toByteArray()).object(); }
    bool begin(const QJsonObject& entry) {
        if (m_settings.fileName().isEmpty() || !QDir().mkpath(QFileInfo(m_settings.fileName()).absolutePath())) return false;
        QLockFile lock(m_settings.fileName()+QStringLiteral(".crx-submit.lock"));
        if (!lock.tryLock(0)) return false;
        m_settings.sync();
        const QString operation=entry.value(QStringLiteral("operation")).toString();
        if (m_settings.status()!=QSettings::NoError || pending() || entry.value(QStringLiteral("nonce")).toString().isEmpty() ||
            entry.value(QStringLiteral("logIdentity")).toString().isEmpty() || entry.value(QStringLiteral("logPath")).toString().isEmpty() ||
            entry.value(QStringLiteral("qsoId")).toString().toLongLong()<=0 || entry.value(QStringLiteral("call")).toString().isEmpty() ||
            (operation!=QLatin1String("upload") && operation!=QLatin1String("delete"))) return false;
        m_settings.setValue(key(),QJsonDocument(entry).toJson(QJsonDocument::Compact));
        m_settings.sync();
        return m_settings.status()==QSettings::NoError;
    }
    bool clear(const QString& nonce) {
        QLockFile lock(m_settings.fileName()+QStringLiteral(".crx-submit.lock"));
        if (!lock.tryLock(0)) return false;
        m_settings.sync();
        if (m_settings.status()!=QSettings::NoError || nonce.isEmpty() || !pending() || info().value(QStringLiteral("nonce")).toString()!=nonce) return false;
        m_settings.remove(key()); m_settings.sync();
        return m_settings.status()==QSettings::NoError;
    }
    bool archiveAfterReview(const QString& nonce) {
        QLockFile lock(m_settings.fileName()+QStringLiteral(".crx-submit.lock"));
        if (!lock.tryLock(0)) return false;
        m_settings.sync();
        QJsonObject entry=info();
        if (m_settings.status()!=QSettings::NoError || nonce.isEmpty() || !pending() || entry.value(QStringLiteral("nonce")).toString()!=nonce) return false;
        const QString historyKey=QStringLiteral("crxPendingUpload/reviewHistory");
        const QByteArray raw=m_settings.value(historyKey).toByteArray();
        QJsonArray history;
        if (!raw.isEmpty()) {
            QJsonParseError error; const QJsonDocument existing=QJsonDocument::fromJson(raw,&error);
            if (error.error!=QJsonParseError::NoError || !existing.isArray()) return false;
            history=existing.array();
        }
        entry.insert(QStringLiteral("reviewedAtUtc"),QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
        entry.insert(QStringLiteral("reviewOutcome"),QStringLiteral("operator_reviewed_original_unavailable"));
        history.append(entry); while (history.size()>100) history.removeFirst();
        // First persist the review record, then clear the checkpoint. A failure
        // between writes leaves a checkpoint requiring review again.
        m_settings.setValue(historyKey,QJsonDocument(history).toJson(QJsonDocument::Compact)); m_settings.sync();
        if (m_settings.status()!=QSettings::NoError) return false;
        m_settings.remove(key()); m_settings.sync();
        return m_settings.status()==QSettings::NoError;
    }
private:
    static QString key() { return QStringLiteral("crxPendingUpload/checkpoint"); }
    QSettings& m_settings;
};
}
