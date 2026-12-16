// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/framing.h"

namespace iput::core {

Framing chooseFraming(const ProbeStream &video, FramingPreference preference) {
    if (preference != FramingPreference::Fill || video.width <= 0 || video.height <= 0)
        return Framing::Pad;

    const int rotation = (video.rotationDegrees % 360 + 360) % 360;
    if (rotation % 90 != 0)
        return Framing::Pad;

    const Ratio sar = video.sampleAspectRatio;
    const bool knownSar = sar.numerator > 0 && sar.denominator > 0;
    const double width = double(video.width) * (knownSar ? sar.numerator : 1);
    const double height = double(video.height) * (knownSar ? sar.denominator : 1);
    if (rotation == 90 || rotation == 270)
        return height / width > 1.38 ? Framing::Crop : Framing::Pad;
    return width / height > 1.38 ? Framing::Crop : Framing::Pad;
}

} // namespace iput::core
