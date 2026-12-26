// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "backup/backup.h"
#include "model/sync_types.h"
#include "settings.h"
#include <QJsonObject>
#include <chrono>
#include <functional>

namespace iput::daemon {

struct FirstSyncRates {
    double readBytesPerSecond = 0;
    double writeBytesPerSecond = 0;
    double encodeSecondsPerMediaSecond = 0;
    double diskBytesPerSecond = 0;
};
// Assumed until they are measured. The disk is taken for a slow one.
inline constexpr double defaultReadBytesPerSecond = 14'000'000;
inline constexpr double defaultDiskBytesPerSecond = 100'000'000;

struct FirstSyncReadSample {
    quint64 bytes = 0;
    std::chrono::nanoseconds elapsed{};
};

struct FirstSyncEstimate {
    quint64 backupBytes = 0, syncBytes = 0;
    uint backupSeconds = 0, syncSeconds = 0;
    uint removesOrReplaces = 0;
    FirstSyncRates rates = {}; // To work out what is left once the backup runs.
};

struct Progress;
using ReportFirstSyncEstimate = std::function<void(uint, uint, const QString &)>;
// `copiedBytes` of the used bytes have a local copy that a backup can use.
FirstSyncEstimate estimateFirstSync(quint64 usedBytes, quint64 copiedBytes,
                                    const core::SyncPlan &plan,
                                    const core::StagingSnapshot &staging,
                                    const FirstSyncRates &rates = {},
                                    const ReportFirstSyncEstimate &report = {});

enum class BackupPolicy { Off, Connect, Sync };
enum class FirstImportAction { Setup, Ask, Continue };
FirstImportAction firstImportAction(bool setupCompleted, bool started, bool imported,
                                    quint64 tracks);
bool firstImportStarted(const QJsonObject &state, bool setupCompleted, bool hasStaging);
// Saves the user's consent before any import work. A marker that is already set may come from
// a write whose flush failed, so it is saved again.
Result confirmFirstImport(Settings &state);
// The first backup, which is checked once more before anything relies on it. `copiedBytes` have a
// local copy, so only the database, artwork and other files are read from the iPod.
core::BackupWork firstBackupWork(quint64 usedBytes, quint64 copiedBytes);
uint backupSeconds(const core::BackupWork &work, const FirstSyncRates &rates);
struct FirstImportEstimate {
    quint64 tracks = 0, bytes = 0;
    uint importSeconds = 0, backupSeconds = 0;
};
FirstImportEstimate estimateFirstImport(quint64 tracks, quint64 bytes, quint64 usedBytes,
                                        const FirstSyncRates &rates = {},
                                        BackupPolicy policy = BackupPolicy::Connect);
enum class FirstSyncDecision { None, BackupFirst, SyncNow };
std::optional<BackupPolicy> parseBackupPolicy(const QString &policy);
BackupPolicy backupPolicy(const QJsonObject &settings);
FirstSyncDecision parseFirstSyncDecision(const QString &choice);
QString firstSyncDecisionKey(FirstSyncDecision decision);
FirstSyncRates loadFirstSyncRates(const QJsonObject &state);
double measuredRate(quint64 amount, std::chrono::nanoseconds elapsed);

// Measures the computer's disk while a backup works on nothing else.
class DiskRateMeter {
public:
    void observe(const core::BackupProgress &progress, std::chrono::nanoseconds now);
    double bytesPerSecond() const; // 0 until enough was seen.

private:
    QString m_phase;
    quint64 m_deviceLeft = 0, m_diskBytes = 0;
    std::chrono::nanoseconds m_time{};
    FirstSyncReadSample m_seen;
};

// Turns the reports of a backup into the job's progress, with the time left in mind.
class BackupJobMonitor {
public:
    // The backup being made gets one more check when it is finished, as a first backup does.
    void expectFinalCheck(bool expected) { m_finalCheck = expected; }
    Progress progress(const core::BackupProgress &backup, std::chrono::nanoseconds now);
    double diskBytesPerSecond() const { return m_disk.bytesPerSecond(); }

private:
    DiskRateMeter m_disk;
    bool m_finalCheck = false;
    quint64 m_backupBytes = 0;
};

} // namespace iput::daemon
