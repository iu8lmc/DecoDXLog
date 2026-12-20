#include "app/RadioProfileModel.h"
#include "core/SettingsTransfer.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QSet>
#include <QLockFile>
#include <QDir>
#include <QStandardPaths>
#include <QUuid>

namespace decolog::app {

namespace {
constexpr auto kProfilesKey = "rig/profiles";
constexpr auto kActiveKey = "rig/activeProfile";
}

RadioProfileModel::RadioProfileModel(QObject* parent)
    : QAbstractListModel(parent)
{
    load();
}

int RadioProfileModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : m_profiles.size();
}

QVariant RadioProfileModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_profiles.size())
        return {};
    const Profile& profile = m_profiles.at(index.row());
    if (role == IdRole)
        return profile.id;
    if (role == NameRole || role == Qt::DisplayRole)
        return profile.name;
    return {};
}

QHash<int, QByteArray> RadioProfileModel::roleNames() const
{
    return {{IdRole, "profileId"}, {NameRole, "name"}};
}

QString RadioProfileModel::activeName() const
{
    return byId(m_activeId).value(QStringLiteral("name")).toString();
}

QVariantMap RadioProfileModel::asMap(const Profile& profile) const
{
    QVariantMap out = profile.values;
    out.insert(QStringLiteral("id"), profile.id);
    out.insert(QStringLiteral("name"), profile.name);
    return out;
}

QVariantMap RadioProfileModel::get(int row) const
{
    return row >= 0 && row < m_profiles.size() ? asMap(m_profiles.at(row)) : QVariantMap{};
}

QVariantMap RadioProfileModel::byId(const QString& id) const
{
    for (const Profile& profile : m_profiles) {
        if (profile.id == id)
            return asMap(profile);
    }
    return {};
}

int RadioProfileModel::rowForId(const QString& id) const
{
    for (qsizetype i = 0; i < m_profiles.size(); ++i) {
        if (m_profiles.at(i).id == id)
            return static_cast<int>(i);
    }
    return -1;
}

void RadioProfileModel::load()
{
    m_profiles.clear();
    const QSettings settings;
    const QByteArray raw = settings.value(QString::fromLatin1(kProfilesKey)).toByteArray();
    const QJsonDocument document = QJsonDocument::fromJson(raw);
    if (!raw.isEmpty() && !document.isArray()) { m_unreadableOriginal=raw; m_recoveryRequired=true; return; }
    if (document.isArray()) {
        QSet<QString> ids;
        for (const QJsonValue& value : document.array()) {
            const QJsonObject object = value.toObject();
            const QString id = object.value(QStringLiteral("id")).toString().trimmed();
            if (!value.isObject() || id.isEmpty() || ids.contains(id)) {
                m_profiles.clear(); m_unreadableOriginal=raw; m_recoveryRequired=true; return;
            }
            ids.insert(id);
            Profile profile;
            profile.id = id;
            profile.name = object.value(QStringLiteral("name")).toString().trimmed();
            if (profile.name.isEmpty())
                profile.name = QStringLiteral("Radio %1").arg(m_profiles.size() + 1);
            for (auto it = object.begin(); it != object.end(); ++it) {
                if (it.key() != QLatin1String("id") && it.key() != QLatin1String("name"))
                    profile.values.insert(it.key(), it.value().toVariant());
            }
            m_profiles.append(profile);
        }
    }
    m_activeId = settings.value(QString::fromLatin1(kActiveKey)).toString().trimmed();
    ensureActive();
}

bool RadioProfileModel::importedRecoveryAvailable() const
{
    if (!m_recoveryRequired || m_recoveryRestartRequired) return false;
    const QSettings settings;
    return core::settingstransfer::validRecoveryRadioProfiles(settings.value(QStringLiteral("rig/importedProfilesPending")).toByteArray());
}

QStringList RadioProfileModel::importedRecoveryNames() const
{
    if (!importedRecoveryAvailable()) return {};
    const auto pending=QSettings().value(QStringLiteral("rig/importedProfilesPending")).toByteArray();
    QStringList names;
    for (const auto& value : QJsonDocument::fromJson(pending).array()) {
        const auto row=value.toObject();
        const auto name=row.value(QStringLiteral("name")).toString().trimmed();
        names.append(name.isEmpty() ? row.value(QStringLiteral("id")).toString() : name);
    }
    return names;
}

bool RadioProfileModel::restoreImportedProfiles()
{
    if (!m_recoveryRequired || m_recoveryRestartRequired) return false;
    QSettings settings;
    // Native Windows QSettings uses a registry path, not a filesystem path.
    const auto lockDir=QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (lockDir.isEmpty() || !QDir().mkpath(lockDir)) return false;
    QLockFile lock(QDir(lockDir).filePath(QStringLiteral("radio-profile-recovery.lock")));
    if (!lock.tryLock(0)) return false;
    settings.sync(); if (settings.status()!=QSettings::NoError) return false;
    const auto pending=settings.value(QStringLiteral("rig/importedProfilesPending")).toByteArray();
    const auto original=settings.value(QString::fromLatin1(kProfilesKey)).toByteArray();
    if (original!=m_unreadableOriginal || !core::settingstransfer::validRecoveryRadioProfiles(pending)) return false;
    const auto backupKey=QStringLiteral("rig/profilesRecovery");
    if (settings.contains(backupKey) && settings.value(backupKey).toByteArray()!=original) return false;
    const auto oldId=settings.value(QString::fromLatin1(kActiveKey));
    const bool hadId=settings.contains(QString::fromLatin1(kActiveKey));
    const QStringList safetyKeys{QStringLiteral("rig/enabled"),QStringLiteral("rig/keyerAutoOpen"),
        QStringLiteral("rig/share/enabled"),QStringLiteral("rig/share/lan")};
    // Persist the original and disable automatic device/network access before
    // changing the active profile. Native stores can write keys individually.
    settings.setValue(backupKey,original);
    for (const auto& key : safetyKeys) settings.setValue(key,false);
    settings.sync(); if (settings.status()!=QSettings::NoError) return false;
    const auto first=QJsonDocument::fromJson(pending).array().first().toObject().value(QStringLiteral("id")).toString();
    settings.setValue(QString::fromLatin1(kProfilesKey),pending);
    settings.setValue(QString::fromLatin1(kActiveKey),first);
    settings.remove(QStringLiteral("rig/importedProfilesPending")); settings.sync();
    if (settings.status()!=QSettings::NoError) {
        settings.setValue(QString::fromLatin1(kProfilesKey),original);
        if (hadId) settings.setValue(QString::fromLatin1(kActiveKey),oldId); else settings.remove(QString::fromLatin1(kActiveKey));
        // A native store can partially write. Keep automatic access disabled
        // if restoring the old profile or saving the recovery record failed.
        for (const auto& key : safetyKeys) settings.setValue(key,false);
        settings.setValue(QStringLiteral("rig/importedProfilesPending"),pending); settings.sync(); return false;
    }
    m_recoveryRestartRequired=true; emit profilesChanged();
    return true;
}

void RadioProfileModel::save() const
{
    QJsonArray array;
    for (const Profile& profile : m_profiles) {
        QJsonObject object;
        object.insert(QStringLiteral("id"), profile.id);
        object.insert(QStringLiteral("name"), profile.name);
        for (auto it = profile.values.cbegin(); it != profile.values.cend(); ++it)
            object.insert(it.key(), QJsonValue::fromVariant(it.value()));
        array.append(object);
    }
    QSettings settings;
    settings.setValue(QString::fromLatin1(kProfilesKey), QJsonDocument(array).toJson(QJsonDocument::Compact));
    settings.setValue(QString::fromLatin1(kActiveKey), m_activeId);
}

void RadioProfileModel::ensureActive()
{
    QString chosen;
    if (rowForId(m_activeId) >= 0)
        chosen = m_activeId;
    else if (!m_profiles.isEmpty())
        chosen = m_profiles.constFirst().id;
    const bool changed = chosen != m_activeId;
    m_activeId = chosen;
    if (changed)
        save();
}

QString RadioProfileModel::create(const QString& name, const QVariantMap& values, bool makeActive)
{
    if (m_recoveryRequired) return {};
    Profile profile;
    profile.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    profile.name = name.trimmed().isEmpty() ? QStringLiteral("Radio %1").arg(m_profiles.size() + 1) : name.trimmed();
    profile.values = values;
    profile.values.remove(QStringLiteral("id"));
    profile.values.remove(QStringLiteral("name"));
    const int row = m_profiles.size();
    beginInsertRows({}, row, row);
    m_profiles.append(profile);
    endInsertRows();
    if (makeActive)
        m_activeId = profile.id;
    save();
    emit profilesChanged();
    emit activeChanged();
    return profile.id;
}

bool RadioProfileModel::update(const QString& id, const QVariantMap& values)
{
    if (m_recoveryRequired) return false;
    const int row = rowForId(id);
    if (row < 0)
        return false;
    Profile& profile = m_profiles[row];
    const QString name = values.value(QStringLiteral("name"), profile.name).toString().trimmed();
    profile.name = name.isEmpty() ? profile.name : name;
    profile.values = values;
    profile.values.remove(QStringLiteral("id"));
    profile.values.remove(QStringLiteral("name"));
    emit dataChanged(index(row), index(row), {IdRole, NameRole, Qt::DisplayRole});
    save();
    emit profilesChanged();
    if (id == m_activeId)
        emit activeChanged();
    return true;
}

bool RadioProfileModel::remove(const QString& id)
{
    if (m_recoveryRequired) return false;
    const int row = rowForId(id);
    if (row < 0 || m_profiles.size() <= 1)
        return false;
    beginRemoveRows({}, row, row);
    m_profiles.removeAt(row);
    endRemoveRows();
    if (id == m_activeId)
        m_activeId = m_profiles.constFirst().id;
    save();
    emit profilesChanged();
    emit activeChanged();
    return true;
}

bool RadioProfileModel::setActiveId(const QString& id)
{
    if (m_recoveryRequired) return false;
    if (rowForId(id) < 0 || id == m_activeId)
        return rowForId(id) >= 0;
    m_activeId = id;
    save();
    emit activeChanged();
    return true;
}

} // namespace decolog::app
