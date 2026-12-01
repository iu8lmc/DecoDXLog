#pragma once

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSettings>

namespace decolog::core {

// Non-secret checkpoint for one request. The caller must separately hold an
// in-flight lock until the request finishes or recovery review begins.
class HrdLogUploadJournal {
public:
    enum class Kind { HrdLog, Wavelog };
    struct Entry {
        QString nonce, logIdentity, logPath, fileIdentity, qsoUuid, call;
        qint64 qsoId{0};
        int revision{0};
        QString date, time, band;
        QString targetHash, stationId, targetLabel;
    };
    explicit HrdLogUploadJournal(QSettings& settings, Kind kind=Kind::HrdLog) : m_settings(settings), m_kind(kind) {}
    bool pending() const { return m_settings.contains(key()); }
    QJsonObject info() const { return QJsonDocument::fromJson(m_settings.value(key()).toByteArray()).object(); }
    bool begin(const Entry& entry) {
        if (m_settings.fileName().isEmpty() || !QDir().mkpath(QFileInfo(m_settings.fileName()).absolutePath())) return false;
        QLockFile lock(m_settings.fileName()+lockSuffix());
        if (!lock.tryLock(0)) return false;
        m_settings.sync();
        if (m_settings.status()!=QSettings::NoError || pending() || entry.nonce.isEmpty() || entry.logIdentity.isEmpty()
            || entry.logPath.isEmpty() || entry.fileIdentity.isEmpty() || entry.qsoUuid.isEmpty()
            || entry.call.isEmpty() || entry.qsoId<=0 || entry.revision<=0
            || (m_kind==Kind::Wavelog && (entry.targetHash.isEmpty() || entry.stationId.isEmpty() || entry.targetLabel.isEmpty()))) return false;
        const QJsonObject object{{QStringLiteral("nonce"),entry.nonce},{QStringLiteral("logIdentity"),entry.logIdentity},
            {QStringLiteral("logPath"),entry.logPath},{QStringLiteral("fileIdentity"),entry.fileIdentity},
            {QStringLiteral("qsoUuid"),entry.qsoUuid},{QStringLiteral("call"),entry.call},
            {QStringLiteral("qsoId"),QString::number(entry.qsoId)},{QStringLiteral("revision"),entry.revision},
            {QStringLiteral("date"),entry.date},{QStringLiteral("time"),entry.time},{QStringLiteral("band"),entry.band},
            {QStringLiteral("targetHash"),entry.targetHash},{QStringLiteral("stationId"),entry.stationId},{QStringLiteral("targetLabel"),entry.targetLabel}};
        m_settings.setValue(key(),QJsonDocument(object).toJson(QJsonDocument::Compact));
        m_settings.sync(); return m_settings.status()==QSettings::NoError;
    }
    bool clear(const QString& nonce) {
        QLockFile lock(m_settings.fileName()+lockSuffix());
        if (!lock.tryLock(0)) return false;
        m_settings.sync();
        if (m_settings.status()!=QSettings::NoError || nonce.isEmpty() || !pending() || info().value(QStringLiteral("nonce")).toString()!=nonce) return false;
        m_settings.remove(key()); m_settings.sync(); return m_settings.status()==QSettings::NoError;
    }
private:
    QString key() const { return m_kind==Kind::HrdLog ? QStringLiteral("hrdlogPendingUpload/checkpoint") : QStringLiteral("wavelogPendingUpload/checkpoint"); }
    QString lockSuffix() const { return m_kind==Kind::HrdLog ? QStringLiteral(".hrdlog-submit.lock") : QStringLiteral(".wavelog-submit.lock"); }
    QSettings& m_settings;
    Kind m_kind;
};
}
