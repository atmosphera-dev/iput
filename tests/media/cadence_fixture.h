// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/video_timing.h"

namespace iput::test {

// Feeds ffprobe output line by line to the timing that probing uses.
template <typename Timing> bool feedLines(Timing &timing, const QByteArray &output) {
    for (const auto &line : output.split('\n')) {
        if (timing.add(line) != core::ProcessStatus::Ok)
            return false;
    }
    return true;
}

inline core::Ratio packetRate(const QByteArray &output, core::Ratio timeBase) {
    core::PacketTiming timing;
    return feedLines(timing, output) ? core::rateFromPeriod(timing.period().value_or(0), timeBase)
                                     : core::Ratio{};
}

inline core::Ratio frameRate(const QByteArray &output, core::Ratio timeBase) {
    core::FrameTiming timing;
    return feedLines(timing, output) ? core::rateFromPeriod(timing.period(), timeBase)
                                     : core::Ratio{};
}

} // namespace iput::test
