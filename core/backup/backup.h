// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QMap>
#include <QString>
#include <functional>
#include <optional>
#include "backup/backup_work.h"
#include "files/stored_copy.h"
#include "model/sync_types.h"

namespace iput::core {

// Return an error to stop at the next safe boundary. With an anchored mount path,
// the guard checks the public mount point while I/O uses the anchored path.
using BackupGuard = std::function<QString()>;

struct BackupProgress {
    QString phase;
    quint32 itemsDone = 0, itemsTotal = 0;
    quint64 bytesDone = 0, bytesTotal = 0;
    QString currentItem;
    quint64 bytesRead = 0;
    quint64 diskBytes = 0; // Copied or checked on the computer's disk in this phase.
    // Of a new backup, over all its phases; of a check, what is left of it. Unknown before the copy
    // begins.
    std::optional<BackupWork> left;
};
// Counters are per phase: reading the source, copying, or verifying the backup.
using ReportBackup = std::function<void(const BackupProgress &)>;

struct BackupState {
    QJsonObject deviceState;
    LastSyncRecord lastSync;
    QMap<QString, bool> mounts;
};

// Called for each chunk read from the device, with the path relative to the mount.
using CountSourceRead = std::function<void(const QString &relative, quint64 bytes)>;

// Empty string means success. Serialize these operations with sync on the same mount.
QString createSmallBackup(const QString &mountPoint, const QString &dest,
                          const BackupGuard &guard = {},
                          const std::optional<BackupState> &state = std::nullopt,
                          const ReportBackup &progress = {});
// Every file is read from the device at most once: it is hashed while it is copied.
// Media files unchanged since the newest full backup beside dest (same path, size and
// mtime) are reflinked, hardlinked or copied from it with its digest, not read from the
// device. Others are reflinked or copied from the local copy that storedCopy finds, never
// hardlinked: that file can still be edited. A copy whose bytes differ is replaced from the
// device. Database and control files are always read. Each backup stays complete.
QString createInitialBackup(const QString &mountPoint, const QString &dest,
                            const QByteArray &rawSysInfoExtended = {},
                            const BackupGuard &guard = {}, const ReportBackup &progress = {},
                            const std::optional<BackupState> &state = std::nullopt,
                            const CountSourceRead &sourceRead = {},
                            const FindStoredCopy &storedCopy = {});
enum class BackupScope { Full, Database };
std::optional<BackupScope> backupScope(const QString &directory);
QString backupScopeName(BackupScope scope);
QString verifyBackup(const QString &dest, const BackupGuard &guard = {},
                     BackupScope *verifiedScope = nullptr,
                     std::optional<BackupState> *state = nullptr,
                     const ReportBackup &progress = {});
using BackupSizes = QMap<QString, qint64>; // -1 denotes a directory.
QString verifyInitialBackup(const QString &dest, const BackupGuard &guard = {},
                            BackupSizes *sizes = nullptr, const ReportBackup &progress = {});
QString checkInitialBackupSizes(const QString &dest, const BackupSizes &sizes,
                                const BackupGuard &guard = {}, const ReportBackup &progress = {});

// The caller confirms the target device and obtains authorization to replace its data.
// Recovery capture beside iPod_Control is verified but never installed by restore.
// Preflight may cancel. After beginCommit succeeds, only the mount guard can stop writes.
// Device-file identity stays in place; a backup with different identity bytes is rejected.
using RestoreAvailableBytes = std::function<qint64(const QString &)>;
QString restoreBackup(const QString &backup, const QString &mountPoint,
                      const BackupGuard &guard = {}, const BackupGuard &beginCommit = {},
                      const BackupGuard &preflight = {}, bool preserveIdentity = false,
                      std::optional<BackupScope> requiredScope = std::nullopt,
                      std::optional<BackupState> *state = nullptr,
                      const RestoreAvailableBytes &availableBytes = {},
                      const ReportBackup &progress = {});

} // namespace iput::core
