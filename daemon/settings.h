// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "logic.h"
#include "library/library_index.h"
#include "media/cleanup.h"

#include <QJsonObject>
#include <functional>

namespace iput::daemon {

struct Paths {
    QString config, data, cache, staging;
    static Paths standard();
    QString library() const;
    QString backups(const QString &guid) const;
    QString deviceSettings(const QString &guid) const;
    QString deviceState(const QString &guid) const;
};

class Settings {
public:
    explicit Settings(QString path);
    Result load();
    Result save(const QJsonObject &value);
    Result update(const QString &expected, const QString &patch,
                  const std::function<bool(const QJsonObject &)> &valid,
                  const std::function<QJsonObject(QJsonObject)> &normalize = {});
    Result remove();
    QJsonObject value;
    QString revision;
    QString json() const;

private:
    QString m_path;
};

bool absolutePath(const QString &path);
bool validDeviceSettings(const QJsonObject &object);
QJsonObject normalizedDeviceSetup(QJsonObject object);
QJsonObject migrateDeviceSetup(QJsonObject object, const QString &guid, bool verifiedBackup);
QVariantMap deviceSetupProperties(const QJsonObject &object, const QString &guid);
bool validAppSettings(const QJsonObject &object);
std::optional<core::FolderKind> configuredFolderKind(const QJsonObject &folder);
QString appIconStyle(const QJsonObject &object);
QJsonObject effectiveAppSettings(const QJsonObject &object);
core::ArtistAliases artistAliases(const QJsonObject &settings);
bool setArtistAlias(QJsonObject &settings, const QString &oldArtist, const QString &artist);
Result rememberArtistAlias(Settings &settings, const QString &oldArtist, const QString &artist);

} // namespace iput::daemon
