// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/picture_area.h"

#include "model/probe_result.h"

namespace iput::core {

enum class FramingPreference { Fill, ShowWholePicture };
enum class Framing { Crop, Pad };

// With a picture area, the choice follows the picture inside the source's baked-in bars.
Framing chooseFraming(const ProbeStream &video, FramingPreference preference,
                      const std::optional<PictureArea> &picture = {});

} // namespace iput::core
