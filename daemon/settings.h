// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "logic.h"
#include "model/item_outcome.h"
#include "library/library_index.h"
#include "media/cleanup.h"

#include <QJsonObject>
#include <functional>

namespace iput::daemon {

using ImportSkips = QMap<quint64, core::ItemOutcome>;
ImportSkips loadImportSkips(const QJsonObject &state);
// Why a track wasn't imported. A full disk is named by the staging folder on it.
QString importSkipReason(const QString &kind, const QString &staging);
void storeImportSkips(QJsonObject &state, const ImportSkips &skips);
Rows importSkipRows(const ImportSkips &skips);

struct Paths {
    QString config, data, cache, staging;
    static Paths standard();
    QString library() const;
    QString backups(const QString &guid) const;
    QString deviceSettings(const QString &guid) const;
    QString deviceState(const QString &guid) const;
};

enum class DurableSaveFailure { None, Replace, Flush };
struct DurableSaveResult : Result {
    DurableSaveFailure failure = DurableSaveFailure::None;
};

enum class SettingsFile { DevicePreferences, AppSettings, DeviceState };

class Settings {
public:
    using Flush = std::function<Result(const QString &directory)>;
    explicit Settings(QString path, SettingsFile file = SettingsFile::DevicePreferences,
                      Flush flush = {});
    Result load();
    Result save(const QJsonObject &value);
    DurableSaveResult saveDurable(const QJsonObject &value);
    Result update(const QString &expected, const QString &patch,
                  const std::function<bool(const QJsonObject &)> &valid,
                  const std::function<QJsonObject(QJsonObject)> &normalize = {});
    Result remove();
    QJsonObject value;
    QString revision;
    QString json() const;
    QString problem() const;

private:
    Result replace(const QJsonObject &next, const QByteArray &bytes);
    void updateLastGood(const QByteArray &bytes);
    void finishSave(const QByteArray &bytes);
    QString m_path;
    SettingsFile m_file;
    Flush m_flush;
    QString m_problem, m_damagedRevision, m_damagedPath;
    QString m_unflushedRevision;
    bool m_canReplace = true;
};

bool stateRecovered(const QJsonObject &state);
QString bootIdentity();
bool claimPlugAction(Settings &journal, const QString &boot, quint64 attachment,
                     core::PlugAction action);
// Gives a claim back whose action never started. False when it may still be there.
bool releasePlugAction(Settings &journal, const QString &boot, quint64 attachment,
                       core::PlugAction action);
Rows stateRecoveryRows(const QJsonObject &state);
void clearStateRecovery(QJsonObject &state);
bool absolutePath(const QString &path);
// Settings after a JSON merge patch, or nothing when the patch is not a JSON object patch.
std::optional<QJsonObject> patchedSettings(const QJsonObject &settings, const QString &patch);
// True when the JSON merge patch would change the configured library folders.
bool patchChangesLibraryFolders(const QJsonObject &settings, const QString &patch);
bool validDeviceSettings(const QJsonObject &object);
QJsonObject normalizedDeviceSetup(QJsonObject object);
QJsonObject migrateDeviceSetup(QJsonObject object, const QString &guid, bool verifiedBackup);
QVariantMap deviceSetupProperties(const QJsonObject &object, const QString &guid);
bool syncEjectLinked(const QJsonObject &deviceSettings);
bool validAppSettings(const QJsonObject &object);
std::optional<core::FolderKind> configuredFolderKind(const QJsonObject &folder);
QString appIconStyle(const QJsonObject &object);
QJsonObject effectiveAppSettings(const QJsonObject &object);
core::ArtistAliases artistAliases(const QJsonObject &settings);
bool setArtistAlias(QJsonObject &settings, const QString &oldArtist, const QString &artist);
Result rememberArtistAlias(Settings &settings, const QString &oldArtist, const QString &artist);

} // namespace iput::daemon
