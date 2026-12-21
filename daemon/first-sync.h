// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/sync_types.h"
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
FirstSyncEstimate estimateFirstSync(quint64 usedBytes, const core::SyncPlan &plan,
                                    const core::StagingSnapshot &staging,
                                    const FirstSyncRates &rates = {},
                                    const ReportFirstSyncEstimate &report = {});

enum class BackupPolicy { Off, Connect, Sync };
enum class FirstSyncDecision { None, BackupFirst, SyncNow };
std::optional<BackupPolicy> parseBackupPolicy(const QString &policy);
BackupPolicy backupPolicy(const QJsonObject &settings);
FirstSyncDecision parseFirstSyncDecision(const QString &choice);
QString firstSyncDecisionKey(FirstSyncDecision decision);
FirstSyncRates loadFirstSyncRates(const QJsonObject &state);
double measuredRate(quint64 amount, std::chrono::nanoseconds elapsed);
uint remainingBackupSeconds(uint seconds, quint64 done, quint64 total);

} // namespace iput::daemon
