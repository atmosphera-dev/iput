// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/probe_result.h"

#include <optional>

namespace iput::core {

// A sole candidate or a unique default; nullopt if missing or ambiguous.
std::optional<ProbeStream> selectPrimaryStream(const ProbeResult &probe, StreamType type);

enum class FrameRateLimit { Unknown, WithinLimit, AboveLimit };
FrameRateLimit classifyFrameRate(Ratio rate);

} // namespace iput::core
