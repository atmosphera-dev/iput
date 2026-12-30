// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "device/device_failure.h"

#include "model/item_outcome.h"
#include "media/process_runner.h"
#include "logic.h"
#include "device/new_ipod.h"

#include <QStringList>
#include <QVariantMap>
#include <QJsonArray>
#include <QDateTime>

namespace iput::core {
enum class InfoIssue;
struct BatteryReading;
} // namespace iput::core

namespace iput::daemon {
Rows presentPlayRows(Rows rows, const QString &sort, const QDateTime &now);
QString deviceReason(core::DeviceFailure failure);
QString deviceReasonText(const QString &text);
Result deviceFailureResult(const QString &error, core::DeviceFailure fallback,
                           const QString &path = {});

core::MediaProcess::DiagnosticSink mediaDiagnostics(const QString &operation,
                                                    const QString &itemId = {});
Rows outcomeRows(const core::ItemOutcomes &outcomes, const QString &code);
Rows uncertainStagingRows(const QList<core::SyncProblem> &problems);
enum class OutcomeDetailDestination { Problems, Message };
QString skippedFilesText(qsizetype count);
Result outcomeResult(const core::ItemOutcomes &outcomes, const QString &code, qsizetype successful,
                     OutcomeDetailDestination details, const QString &summary = {});

QString lastSyncText(qint64 seconds);
QString backupText(const QString &id, qint64 created, bool initial, quint64 bytes);
bool isDefaultDeviceName(const QString &name, const QString &guid);
QString suggestedDeviceName(const QString &name, const QString &guid);
QString discoveryState(bool available);
QString discoveryText(bool available);
QString databaseStateKey(core::DeviceDatabaseState state);
QString databaseStateText(core::DeviceDatabaseState state);
Result databaseStateResult(core::DeviceDatabaseState state);
Result initializeIpodResult(const core::InitializeIpodResult &result);

QString formatSize(qulonglong bytes);
QString formatDuration(qulonglong milliseconds);
QString formatFirstSyncTime(quint64 seconds);
struct FirstSyncEstimate;
QVariantMap presentFirstSync(const FirstSyncEstimate &estimate);
QString firstSyncTitle(const QString &name);
struct FirstImportEstimate;
QVariantMap presentFirstImport(const FirstImportEstimate &estimate, const QString &name,
                               bool backupOnConnect);
QString deviceLcdState(const QString &state, bool backingUp);
QString storageHeadline(qulonglong free, qulonglong capacity);
QString batteryText(const core::BatteryReading &reading);
QString batteryDetail(const core::BatteryReading &reading);
QString batteryIconName(const core::BatteryReading &reading);
QVariantMap batteryProperties(const core::BatteryReading &reading);
QString needsInfoLabel(const QList<core::InfoIssue> &issues);
QString stagingTitle(const QString &title, const QString &path);
QString folderDisplayPath(const QString &path);
QVariantMap appearanceLabels();
struct Progress;
QString formatBackgroundProgress(const Progress &progress, bool shortForm = false);
// A job's text stands alone, so it carries the warning that a device publishes as UnplugWarning.
QString formatJobProgress(const Progress &progress);
// Only work on a mounted iPod can be harmed by unplugging it.
QString unplugWarning(const QString &runningJobKind, bool onMountedIpod);
QString deviceStatus(const QString &state, uint done, uint total, bool shortForm = false,
                     const QString &background = {});
QString planSummary(uint adds, uint updates, uint removes, uint converting, uint added,
                    uint copying, bool disconnected, double conversionProgress = -1.0);
QString accentColor(const QString &body, const QString &wheel, const QString &choice);
QString secondaryAccentColor(const QString &body, const QString &wheel, const QString &choice);
bool useLightAccentText(const QString &accent);
enum class RowSurface { Library, Staging };
QVariantMap presentRow(const QVariantMap &row, RowSurface surface = RowSurface::Staging);
QList<QVariantMap> presentRows(const QList<QVariantMap> &rows, RowSurface surface,
                               const QJsonArray &folders = {});
QString itemSummary(const QString &view, const QList<QVariantMap> &rows);
QString categoryCleanUpLabel(const QString &view, uint count);
QString fixAllLabel(uint count);
uint needsInfoCount(const QList<QVariantMap> &rows);
QList<QVariantMap> presentStagingRows(const QList<QVariantMap> &rows, const QString &view);
QString librarySummary(qsizetype folders);
// A Folders & Files folder row's counts by type, e.g. "12 songs, 1 playlist".
QString directoryCountText(uint songs, uint videos, uint playlists);
QString addText(const QString &device);
QString progressText(const QVariantMap &job);
QString undoText(const QString &title, const QString &device);

} // namespace iput::daemon
