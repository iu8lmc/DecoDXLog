#pragma once

#include "core/CredentialTransfer.h"
#include <QObject>
#include <QPointer>
#include <QUrl>
#include <functional>

namespace decolog::core {
class CredentialStore;
class LogDatabase;

// Interactive, explicitly requested transfer. The password and unsealed data
// stay in memory; successful imports write through the system credential store.
class CredentialTransferJob : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(bool available READ available CONSTANT)
public:
    CredentialTransferJob(CredentialStore* store, LogDatabase* db, QObject* parent=nullptr);
    bool busy() const { return m_busy; }
    QString message() const { return m_message; }
    bool available() const;
    void setImportPreflight(std::function<bool()> callback) { m_importPreflight=std::move(callback); }
    void setServicePreflight(std::function<bool(const QString&)> callback) { m_servicePreflight=std::move(callback); }
    void setClusterCommandsImporter(std::function<bool(const QVariantMap&,const QString&)> callback) { m_clusterCommandsImporter=std::move(callback); }
    void setLegacyClubLogKeyLoaded(std::function<bool(const QString&)> callback) { m_legacyClubLogKeyLoaded=std::move(callback); }
    Q_INVOKABLE void exportFile(const QUrl& file, const QString& password);
    Q_INVOKABLE void exportAvailableFile(const QUrl& file, const QString& password);
    Q_INVOKABLE void importFile(const QUrl& file, const QString& password);
signals:
    void changed();
    void finished(bool ok, const QString& message);
private:
    struct Task {
        QString service; QString target; QString profileUuid; QString account; quint64 generation{0};
        QString sourceId{}; QString sourceHost{}; int sourcePort{0}; QString sourceLogin{}; QString sourceType{};
        QString commandSnapshot{};
    };
    bool currentLogMatches() const;
    bool profileMatches(const Task& task) const;
    bool exportTaskMatches(const Task& task) const;
    QByteArray exportInventory() const;
    bool destinationSafe(const QString& path) const;
    void nextRead();
    void startExport(const QUrl& file, const QString& password, bool allowIncomplete);
    void nextWrite();
    void finish(bool ok, const QString& message);
    CredentialStore* m_store;
    LogDatabase* m_db;
    bool m_busy{false};
    QString m_message, m_path, m_logPath, m_logIdentity, m_password;
    quint64 m_logGeneration{0};
    quint64 m_sequence{0};
    QList<Task> m_tasks;
    QList<credentialtransfer::Entry> m_entries;
    qsizetype m_index{0};
    int m_skipped{0}, m_written{0};
    int m_exportOmitted{0};
    int m_importOmitted{0};
    QByteArray m_exportInventory;
    std::function<bool()> m_importPreflight;
    std::function<bool(const QString&)> m_servicePreflight;
    std::function<bool(const QVariantMap&,const QString&)> m_clusterCommandsImporter;
    std::function<bool(const QString&)> m_legacyClubLogKeyLoaded;
};
}
