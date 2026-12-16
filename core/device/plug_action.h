// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace iput::core {

enum class PlugAction { OpenIPut, DoNothing, SyncAndEject };
enum class PlugBehavior { StayMounted, OpenIPut, SyncThenEject };

// Called after mount/read/plan. The caller only ejects after successful sync.
PlugBehavior decidePlugBehavior(PlugAction action, bool hasGraphicalSession, bool hasProblems,
                                bool firstConnect = false);

} // namespace iput::core
