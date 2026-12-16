// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/primary_stream.h"

namespace iput::core {

std::optional<ProbeStream> selectPrimaryStream(const ProbeResult &probe, StreamType type) {
    if (type == StreamType::Other)
        return std::nullopt;

    QList<const ProbeStream *> candidates;
    QList<const ProbeStream *> mjpegCandidates;
    for (const ProbeStream &stream : probe.streams) {
        if (stream.type != type || stream.index < 0 || stream.attachedPicture ||
            stream.auxiliaryStill)
            continue;

        if (type == StreamType::Video && stream.codec == QStringLiteral("png"))
            continue;
        if (type == StreamType::Video && stream.codec == QStringLiteral("mjpeg"))
            mjpegCandidates.append(&stream);
        else
            candidates.append(&stream);
    }

    if (candidates.isEmpty())
        candidates = mjpegCandidates;
    if (candidates.size() == 1)
        return *candidates.first();

    const ProbeStream *primary = nullptr;
    for (const ProbeStream *stream : candidates) {
        if (stream->isDefault) {
            if (primary)
                return std::nullopt;
            primary = stream;
        }
    }
    if (primary)
        return *primary;
    return std::nullopt;
}

FrameRateLimit classifyFrameRate(Ratio rate) {
    if (rate.numerator <= 0 || rate.denominator <= 0)
        return FrameRateLimit::Unknown;
    return rate.numerator > 30LL * rate.denominator ? FrameRateLimit::AboveLimit
                                                    : FrameRateLimit::WithinLimit;
}

} // namespace iput::core
