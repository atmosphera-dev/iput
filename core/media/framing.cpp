// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/framing.h"

namespace iput::core {

Framing chooseFraming(const ProbeStream &video, FramingPreference preference,
                      const std::optional<PictureArea> &picture) {
    if (picture && preference == FramingPreference::Fill && !displayFrameSize(video).isEmpty()) {
        // The area is measured after rotation, so its sides are already on screen.
        const bool quarterTurn = (video.rotationDegrees % 180 + 180) % 180 == 90;
        ProbeStream area = video;
        area.width = picture->width;
        area.height = picture->height;
        area.rotationDegrees = 0;
        if (quarterTurn)
            area.sampleAspectRatio = {video.sampleAspectRatio.denominator,
                                      video.sampleAspectRatio.numerator};
        return chooseFraming(area, preference);
    }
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
