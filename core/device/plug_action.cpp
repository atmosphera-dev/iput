// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/plug_action.h"

namespace iput::core {

PlugBehavior decidePlugBehavior(PlugAction action, bool hasGraphicalSession, bool hasProblems,
                                bool firstConnect) {
    if (action == PlugAction::OpenIPut && hasGraphicalSession)
        return PlugBehavior::OpenIPut;
    if (action == PlugAction::SyncAndEject && !hasProblems && !firstConnect)
        return PlugBehavior::SyncThenEject;
    return PlugBehavior::StayMounted;
}

} // namespace iput::core
