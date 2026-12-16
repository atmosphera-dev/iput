// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/sync_types.h"

namespace iput::core {

// Snapshot keys are staging-relative paths. The record has at most one path per dbid.
// An absent staging key means removed; a retained row with no file is a problem, not a removal.
SyncPlan planSync(const LastSyncRecord &lastSync, const StagingSnapshot &staging,
                  const DeviceSnapshot &device);

} // namespace iput::core
