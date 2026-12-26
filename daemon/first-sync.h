// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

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
};

struct FirstSyncReadSample {
    quint64 bytes = 0;
    std::chrono::nanoseconds elapsed{};
};

struct FirstSyncEstimate {
    quint64 backupBytes = 0, syncBytes = 0;
    uint backupSeconds = 0, syncSeconds = 0;
    uint removesOrReplaces = 0;
};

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
inline constexpr uint firstImportUsbPasses = 1;
// The backup reads only what the import didn't: the database, artwork and other files.
inline constexpr uint firstImportBackupUsbPasses = 1;
quint64 bytesLeftForBackup(quint64 usedBytes, quint64 copiedBytes);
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
uint remainingBackupSeconds(uint seconds, quint64 done, quint64 total);

} // namespace iput::daemon
