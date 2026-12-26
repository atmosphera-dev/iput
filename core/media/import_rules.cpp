// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/import_rules.h"
#include "media/compatibility.h"
#include "media/media_failure.h"
#include "media/primary_stream.h"

namespace iput::core {

std::optional<QString> importRefusal(const ProbeResult &probe, MediaKind kind) {
    if (kind == MediaKind::Music && !musicAudioFormat(probe).format) {
        if (probe.container == Container::Unknown)
            return importFailureKey(MediaFailure::UnsupportedContainer, true);
        if (!selectPrimaryStream(probe, StreamType::Audio))
            return mediaFailureKey(MediaFailure::NoAudioStream);
        return mediaFailureKey(probe.container != Container::Mp3 &&
                                       probe.container != Container::Mp4
                                   ? MediaFailure::UnsupportedContainer
                                   : MediaFailure::UnsupportedCodec);
    }
    if (probe.durationMs <= 0 || probe.sizeBytes <= 0 ||
        (kind == MediaKind::MusicVideo && probe.container != Container::Mp4))
        return mediaFailureKey(MediaFailure::Unreadable);
    return std::nullopt;
}

} // namespace iput::core
