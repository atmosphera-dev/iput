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

// Why an import can't use a track with this probe, as a key for importFailureReason().
// Depends on nothing but its arguments, so the same file gets the same answer.
std::optional<QString> importRefusal(const ProbeResult &probe, MediaKind kind);

} // namespace iput::core
