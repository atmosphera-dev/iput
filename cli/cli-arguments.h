// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "client-types.h"

#include <QDir>

namespace IPut::Cli {

enum class Command {
    Invalid,
    Help,
    Status,
    Devices,
    Log,
    Sync,
    Eject,
    PlugAction,
    AddLibrary,
    RemoveLibrary,
    Stage,
    FixMetadata,
    Edit,
    Backup,
    Prepare,
    ListBackups,
    Restore
};

struct Arguments {
    Command command = Command::Invalid;
    QString device;
    QStringList values;
    bool verbose = false;
    QString videoKind = {};
    QString cleanupScope = {};
    QVariantMap fields = {};
};

enum class DeviceMatch { Found, NotFound, Ambiguous };

struct ResolvedDevice {
    DeviceMatch match;
    QString path;
};

Arguments parseArguments(const QStringList &args);
QStringList absolutePaths(const QStringList &paths, const QDir &directory);
ResolvedDevice resolveDevice(const Client::ObjectProperties &devices, const QString &selector);
QString plugActionPatch(const QString &action);
QString jobProgressLine(const QString &path, const QVariantMap &properties);
QString jobCompletionLine(const QString &path, const Client::JobResult &result);
int jobExitCode(const Client::JobResult &result);
QString jobErrorLine(const QString &path, const Client::JobResult &result);
QStringList backupLines(const QVariantList &rows);

} // namespace IPut::Cli
