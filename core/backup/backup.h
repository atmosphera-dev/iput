// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QMap>
#include <QString>
#include <functional>
#include <optional>

namespace iput::core {

// Return an error to stop at the next safe boundary. With an anchored mount path,
// the guard checks the public mount point while I/O uses the anchored path.
using BackupGuard = std::function<QString()>;

struct BackupProgress {
    QString phase;
    quint32 itemsDone = 0, itemsTotal = 0;
    quint64 bytesDone = 0, bytesTotal = 0;
    QString currentItem;
};
// Counters are per phase: reading the source, copying, or verifying the backup.
using ReportBackup = std::function<void(const BackupProgress &)>;

// Empty string means success. Serialize these operations with sync on the same mount.
QString createSmallBackup(const QString &mountPoint, const QString &dest,
                          const BackupGuard &guard = {});
QString createInitialBackup(const QString &mountPoint, const QString &dest,
                            const QByteArray &rawSysInfoExtended = {},
                            const BackupGuard &guard = {}, const ReportBackup &progress = {});
enum class BackupScope { Full, Database };
std::optional<BackupScope> backupScope(const QString &directory);
QString backupScopeName(BackupScope scope);
QString verifyBackup(const QString &dest, const BackupGuard &guard = {},
                     BackupScope *verifiedScope = nullptr);
bool restoreSpaceSufficient(quint64 needed, quint64 available, quint64 replaced);
using BackupSizes = QMap<QString, qint64>; // -1 denotes a directory.
QString verifyInitialBackup(const QString &dest, const BackupGuard &guard = {},
                            BackupSizes *sizes = nullptr, const ReportBackup &progress = {});
QString checkInitialBackupSizes(const QString &dest, const BackupSizes &sizes,
                                const BackupGuard &guard = {});

// The caller confirms the target device and obtains authorization to replace its data.
// Recovery capture beside iPod_Control is verified but never installed by restore.
// Preflight may cancel. After beginCommit succeeds, only the mount guard can stop writes.
// Device-file identity stays in place; a backup with different identity bytes is rejected.
QString restoreBackup(const QString &backup, const QString &mountPoint,
                      const BackupGuard &guard = {}, const BackupGuard &beginCommit = {},
                      const BackupGuard &preflight = {}, bool preserveIdentity = false,
                      std::optional<BackupScope> requiredScope = std::nullopt);

} // namespace iput::core
