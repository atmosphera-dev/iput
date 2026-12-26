// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/probe_result.h"

namespace iput::core {

enum class CompatibilityStatus { Ready, NeedsConversion, Unknown };

struct CompatibilityResult {
    CompatibilityStatus status;
    QString reason;
};

enum class MusicAudioFormat { Mp3, AacM4a };

struct MusicAudioDecision {
    std::optional<MusicAudioFormat> format;
    CompatibilityResult compatibility;
};

// MP3 remains recognizable even when it is not ready for the player. MP4 is
// recognized as Music only with a supported audio stream and no moving video.
MusicAudioDecision musicAudioFormat(const ProbeResult &probe);
// iTunes gave its protected songs a suffix of their own.
bool protectedByName(const ProbeResult &probe);
bool convertibleMusic(const ProbeResult &probe);
bool convertibleMusicSuffix(const QString &suffix);
std::optional<MusicAudioFormat> musicAudioFormatForSuffix(const QString &suffix);
QString musicAudioSuffix(MusicAudioFormat format);
CompatibilityResult ipodCompatibility(const ProbeResult &probe);
bool isIpodReady(const ProbeResult &probe);

} // namespace iput::core
