// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/sync_types.h"

#include <QSet>

namespace iput::core {

bool exceedsDeviceFileLimit(quint64 size, const QByteArray &filesystemType);
quint64 databaseRewriteBytes(const QString &mount);

// Snapshot keys are staging-relative paths. The record has at most one path per dbid.
// Only absence from an observed region is a removal.
bool isUncertainStagingPath(const QString &path, const UncertainStagingRegions &regions);
QSet<quint64> confirmedStagingRemovals(const LastSyncRecord &lastSync,
                                       const StagingSnapshot &staging,
                                       const UncertainStagingRegions &regions);
QList<SyncProblem> uncertainStagingProblems(const LastSyncRecord &lastSync,
                                            const UncertainStagingRegions &regions);
// Sizes of the staged files without a record. An unrecorded iPod track can only be a copy of one
// of them if it has one of these sizes; no other track has to be read to rule that out.
QSet<qint64> unrecordedStagingSizes(const StagingSnapshot &staging, const LastSyncRecord &lastSync);
SyncPlan planSync(const LastSyncRecord &lastSync, const StagingSnapshot &staging,
                  const DeviceSnapshot &device, const UncertainStagingRegions &regions = {});

} // namespace iput::core
