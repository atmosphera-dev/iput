// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/probe_result.h"

namespace iput::core {

enum class FramingPreference { Fill, ShowWholePicture };
enum class Framing { Crop, Pad };

Framing chooseFraming(const ProbeStream &video, FramingPreference preference);

} // namespace iput::core
