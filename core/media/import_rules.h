// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/probe_result.h"
#include "model/track_tags.h"

#include <QString>
#include <optional>

namespace iput::core {

// The version of importRefusal() and of the probe parsing behind it. Refusals remembered under
// another version are forgotten. tst_import_rules fails when the rules change but this doesn't.
inline constexpr int importRulesVersion = 1;

struct ImportRefusal {
    QString reason; // A key for importFailureReason().
    // Every fact behind it was established. If not, another look at the same file may find it
    // usable.
    bool certain = false;
};

// Why an import can't use a track with this probe. Depends on nothing but its arguments.
std::optional<ImportRefusal> importRefusal(const ProbeResult &probe, MediaKind kind);

} // namespace iput::core
