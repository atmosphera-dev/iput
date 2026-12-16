// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/probe_result.h"

namespace iput::core {

enum class CompatibilityStatus { Ready, NeedsConversion, Unknown };

struct CompatibilityResult {
    CompatibilityStatus status;
    QString reason;
};

CompatibilityResult ipodCompatibility(const ProbeResult &probe);
bool isIpodReady(const ProbeResult &probe);

} // namespace iput::core
