// Classification for a settings transfer. Never reuse Cloud's exclusions as
// a credential policy: some legacy values predate the system keychain.
#pragma once

#include <QString>
#include <QByteArray>
#include <QVariantMap>
#include <QList>
#include <QStringList>

class QSettings;
namespace decolog::core { struct StationProfile; class LogDatabase; }

namespace decolog::core::settingstransfer {
enum class Classification { Portable, Device, Sensitive, Unknown };
Classification classify(const QString& key);
bool validRecoveryRadioProfiles(const QByteArray& data);
QVariant encodeValue(const QVariant& value);
QVariant decodeValue(const QVariant& value);

// Settings are grouped by portability. Device values are recorded for review
// but are not applied by the portable import. Secrets and unknown keys do not
// enter the document.
QByteArray exportSettings(QSettings& settings);
QByteArray exportSettings(QSettings& settings, const QList<StationProfile>& profiles,
                          const QString& activeProfileUuid);
bool readProfiles(const QByteArray& json, QList<StationProfile>* profiles,
                  QString* activeProfileUuid, QString* error);
struct ProfileImportResult {
    int added{0};
    int existing{0};
    QStringList kept;
    QString error;
};
// Existing UUIDs are preserved, including their QSO relationships. An error
// reports the number already added so a retry can safely resume.
ProfileImportResult importProfiles(LogDatabase& db, const QList<StationProfile>& profiles);
bool readSettings(const QByteArray& json, QVariantMap* portable, QString* error);
bool writeSettingsFile(const QString& path, const QByteArray& json, QString* error);
bool readSettingsFile(const QString& path, QByteArray* json, QString* error);
// Reject destinations that identify any log recorded in the local library,
// including SQLite sidecars and filesystem aliases.
bool protectedKnownLogDestination(QSettings& settings, const QString& destination);
bool attachResources(QByteArray* json, const QString& resourceRoot, QString* error,
                     const QString& localResourceRoot = {});
bool attachReportSettings(QByteArray* json, LogDatabase& db, QString* error);
bool readResources(const QByteArray& json, QVariantMap* resources, QString* error);
bool validateTransferMetadata(const QByteArray& json, QString* error);
// Translate references by QSO UUID, never by the database-local row number.
// Both operations are all-or-nothing and reject deleted or missing contacts.
bool exportQsoReferences(const LogDatabase& db, const QList<qint64>& ids, QStringList* uuids, QString* error);
bool resolveQsoReferences(const LogDatabase& db, const QStringList& uuids, QList<qint64>* ids, QString* error);
// Suggestions only: callers must obtain explicit operator confirmation before
// associating a candidate with a claim. Never change a QSO UUID here.
struct QsoReferenceIdentity {
    QString call, date, time, band, mode, submode, stationCall;
};
bool qsoReferenceIdentity(const LogDatabase& db, qint64 id, QsoReferenceIdentity* identity, QString* error);
bool suggestQsoReferenceCandidates(const LogDatabase& db, const QsoReferenceIdentity& identity,
                                   QList<qint64>* ids, QString* error);
bool previewAwardClaims(const QByteArray& json, const LogDatabase& db, QVariantMap* result, QString* error);
struct ResourceImportResult { int added{0}; int identical{0}; QStringList kept; QString error; QVariantMap createdVoiceIdentities; };
ResourceImportResult importResources(const QVariantMap& resources, const QString& resourceRoot,
                                    const QString& localResourceRoot = {});
void rollbackCreatedVoiceResources(const QVariantMap& resources, const QString& resourceRoot,
                                   const QVariantMap& createdVoiceIdentities);
// Device settings are a separate, opt-in selection and are never applied by
// importSettings. Radio profiles are included for explicit review.
bool readDeviceSettings(const QByteArray& json, QVariantMap* device, QString* error);
int importSettings(QSettings& settings, const QVariantMap& portable, QStringList* kept = nullptr);
// Device settings are only applied on explicit selection; machine identity
// and station row IDs are never copied. CAT auto-connect remains disabled.
int importDeviceSettings(QSettings& settings, const QVariantMap& device, bool selected, QStringList* kept = nullptr);
// Staging defers settings changes until the previous process has closed.
bool stageImport(QSettings& settings, const QByteArray& json, const QString& logPath,
                 bool includeDevice, QString* error, const QVariantMap& approvedQsoMatches = {});
bool stagedLogMatches(QSettings& settings, const QString& logPath);
bool recoverPendingProfileSelections(QSettings& settings, QString* error);
bool clearVoiceReviewAfterImport(QSettings& settings, QString* error);
bool cancelStagedImport(QSettings& settings, QString* error);
bool applyStagedImport(QSettings& settings, LogDatabase& db, const QString& logPath, QString* error,
                       const QString& resourceRoot = {}, QStringList* keptResources = nullptr,
                       const QString& localResourceRoot = {});
}
