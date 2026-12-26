// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/import_rules.h"
#include "media/compatibility.h"
#include "media/media_failure.h"
#include "media/primary_stream.h"
#include "media/probe.h"

namespace iput::core {

static std::optional<QString> refusalReason(const ProbeResult &probe, MediaKind kind) {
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

// Whether the probe really found out why this track is refused. A duration or size of 0, an empty
// name and CompatibilityStatus::Unknown all mean that it didn't.
static bool isCertain(const ProbeResult &probe, MediaKind kind) {
    if (probe.container == Container::Unknown)
        return false;
    if (kind != MediaKind::Music)
        return probe.container != Container::Mp4;
    const auto decision = musicAudioFormat(probe);
    if (decision.format)
        return false; // Only its duration or size is missing.
    const auto audio = selectPrimaryStream(probe, StreamType::Audio);
    if (!audio)
        return probe.streamsStated;
    if (probe.container == Container::Other || protectedByName(probe))
        return true;
    return probe.streamsStated &&
           decision.compatibility.status == CompatibilityStatus::NeedsConversion &&
           (audio->codec != u"aac" || isKnownName(audio->profile));
}

std::optional<ImportRefusal> importRefusal(const ProbeResult &probe, MediaKind kind) {
    const auto reason = refusalReason(probe, kind);
    return reason ? std::optional(ImportRefusal{*reason, isCertain(probe, kind)}) : std::nullopt;
}

} // namespace iput::core
