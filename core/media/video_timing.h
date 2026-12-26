// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/process_runner.h"
#include "model/probe_result.h"

#include <QByteArray>

#include <limits>
#include <numeric>
#include <optional>
#include <set>
#include <utility>

// Internal to probing: the cadence of a video from ffprobe's compact output, one line at a time.
namespace iput::core {

inline Ratio rateFromPeriod(qint64 ticks, Ratio timeBase) {
    if (ticks <= 0 || timeBase.numerator <= 0 || timeBase.denominator <= 0 ||
        ticks > std::numeric_limits<qint64>::max() / timeBase.numerator)
        return {};
    const qint64 period = ticks * timeBase.numerator;
    // Allow one tick of timestamp quantization around 30 fps, on fine time bases only.
    if (timeBase.numerator * 1000LL <= timeBase.denominator &&
        period * 30.L < timeBase.denominator &&
        (period + static_cast<long double>(timeBase.numerator)) * 30 >= timeBase.denominator)
        return {30, 1};
    const qint64 divisor = std::gcd(qint64(timeBase.denominator), period);
    if (period / divisor > std::numeric_limits<int>::max())
        return {};
    return {static_cast<int>(timeBase.denominator / divisor), static_cast<int>(period / divisor)};
}

inline qint64 timestampDelta(qint64 previous, qint64 next) {
    if (next <= previous || (previous < 0 && next > std::numeric_limits<qint64>::max() + previous))
        return 0;
    return next - previous;
}

// Store numeric PTS in presentation order rather than collecting stdout. Only nearest
// neighbors can affect the minimum; DTS and decoded-frame timestamps arrive in order.
struct OrderedTiming {
    qsizetype count = 0;
    qint64 last = 0, shortest = std::numeric_limits<qint64>::max();
    void add(qint64 ticks) {
        if (count++)
            shortest = qMin(shortest, timestampDelta(last, ticks));
        last = ticks;
    }
    qint64 period() const { return count < 2 ? 0 : shortest; }
};

inline constexpr qsizetype maxCadenceRecords = 500000;

struct PacketTiming {
    std::set<qint64> pts;
    qsizetype ptsCount = 0, count = 0, durationCount = 0;
    OrderedTiming dts;
    qint64 duration = std::numeric_limits<qint64>::max();
    bool invalid = false;

    ProcessStatus add(const QByteArray &line) {
        if (line != "packet" && !line.startsWith("packet|"))
            return ProcessStatus::Ok;
        if (++count > maxCadenceRecords)
            return ProcessStatus::OutputTooLarge;
        if (invalid)
            return ProcessStatus::Ok;
        bool seenPts = false, seenDts = false, seenDuration = false;
        for (const auto &field : line.split('|')) {
            const auto sep = field.indexOf('=');
            const auto key = field.first(qMax<qsizetype>(0, sep));
            if (key != "pts" && key != "dts" && key != "duration")
                continue;
            auto &seen = key == "pts" ? seenPts : key == "dts" ? seenDts : seenDuration;
            if (std::exchange(seen, true)) {
                invalid = true;
                break;
            }
            const auto value = field.sliced(sep + 1).trimmed();
            if (value == "N/A")
                continue;
            bool ok;
            const auto ticks = value.toLongLong(&ok);
            if (!ok) {
                invalid = true;
                break;
            }
            if (key == "pts") {
                pts.insert(ticks);
                ++ptsCount;
            } else if (key == "dts") {
                dts.add(ticks);
            } else if (ticks > 0) {
                ++durationCount;
                duration = qMin(duration, ticks);
            }
        }
        return ProcessStatus::Ok;
    }
    // nullopt means timing fields are absent; zero means present but invalid.
    std::optional<qint64> period() const {
        if (invalid)
            return 0;
        // Presentation order matters for VFR, and can differ from demux order with B-frames.
        if (count >= 2 && ptsCount == count) {
            if (pts.size() != size_t(count))
                return 0;
            OrderedTiming ordered;
            for (const auto ptsValue : pts)
                ordered.add(ptsValue);
            return ordered.period();
        }
        if (count >= 2 && dts.count == count)
            return dts.period();
        if (count >= 2 && durationCount == count)
            return duration;
        return std::nullopt;
    }
};

struct FrameTiming {
    OrderedTiming timing;
    qsizetype count = 0;
    bool invalid = false;
    ProcessStatus add(const QByteArray &line) {
        if (line != "frame" && !line.startsWith("frame|"))
            return ProcessStatus::Ok;
        if (++count > maxCadenceRecords)
            return ProcessStatus::OutputTooLarge;
        if (line == "frame")
            invalid = true;
        if (invalid || !line.startsWith("frame|"))
            return ProcessStatus::Ok;
        constexpr auto prefix = "frame|best_effort_timestamp=";
        bool ok = false;
        if (line.startsWith(prefix)) {
            const auto ticks = line.mid(sizeof("frame|best_effort_timestamp=") - 1)
                                   .split('|')
                                   .first()
                                   .toLongLong(&ok);
            if (ok)
                timing.add(ticks);
        }
        invalid = !ok;
        return ProcessStatus::Ok;
    }
    qint64 period() const { return invalid ? 0 : timing.period(); }
};

} // namespace iput::core
