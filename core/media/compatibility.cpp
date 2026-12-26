// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/compatibility.h"
#include "media/primary_stream.h"

#include <QFileInfo>

#include <algorithm>
#include <array>

namespace iput::core {
namespace {

using enum CompatibilityStatus;
using namespace Qt::StringLiterals;

CompatibilityResult mp3Compatibility(const ProbeStream &audio) {
    if (audio.codec.isEmpty() || audio.mpegVersion == MpegVersion::Unknown ||
        audio.mpegLayer <= 0 || audio.channels <= 0 || audio.sampleRate <= 0 || audio.bitRate <= 0)
        return {Unknown, u"Incomplete MP3 stream information"_s};

    const bool mpeg1 = audio.mpegVersion == MpegVersion::V1;
    const bool mpeg2 = audio.mpegVersion == MpegVersion::V2;
    if (audio.codec != u"mp3"_s || audio.mpegLayer != 3 || (!mpeg1 && !mpeg2))
        return {NeedsConversion, u"Expected MPEG-1 or MPEG-2 Layer III audio"_s};

    const int rate = audio.sampleRate;
    const bool knownRate = mpeg1 ? rate == 32000 || rate == 44100 || rate == 48000
                                 : rate == 16000 || rate == 22050 || rate == 24000;
    if (audio.channels > 2 || !knownRate || audio.bitRate < 8000 || audio.bitRate > 320000)
        return {NeedsConversion, u"MP3 channels, sample rate or average bitrate out of range"_s};
    return {Ready, {}};
}

CompatibilityResult m4aAudioCompatibility(const ProbeStream &audio) {
    if (audio.codec != u"aac"_s)
        return {NeedsConversion, u"Expected AAC-LC audio; found %1"_s.arg(audio.codec)};
    if (audio.profile.isEmpty() || audio.channels <= 0 || audio.sampleRate <= 0 ||
        audio.bitRate <= 0)
        return {Unknown, u"Incomplete M4A audio stream information"_s};
    if (audio.profile != u"LC"_s)
        return {NeedsConversion, u"Expected AAC-LC audio; found AAC %1"_s.arg(audio.profile)};
    constexpr std::array rates{8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000};
    if (audio.channels > 2 || !std::ranges::binary_search(rates, audio.sampleRate) ||
        audio.bitRate > 320000)
        return {NeedsConversion,
                u"Expected mono or stereo AAC-LC up to 48 kHz and 320 kb/s; found %1 channels, "
                "%2 Hz and %3 b/s"_s.arg(audio.channels)
                    .arg(audio.sampleRate)
                    .arg(audio.bitRate)};
    return {Ready, {}};
}

bool hasMovingVideo(const ProbeResult &probe) {
    return std::ranges::any_of(probe.streams, [](const auto &stream) {
        return stream.type == StreamType::Video && !stream.attachedPicture &&
               !stream.auxiliaryStill && stream.codec != u"png"_s;
    });
}

CompatibilityResult mp4LayoutCompatibility(const ProbeResult &probe) {
    if (!probe.ordinaryUnencryptedMp4.has_value())
        return {Unknown, u"MP4 layout or encryption is unverified"_s};
    if (!*probe.ordinaryUnencryptedMp4)
        return {NeedsConversion, u"Expected an ordinary, unencrypted MP4"_s};
    return {Ready, {}};
}

CompatibilityResult mp4Compatibility(const ProbeStream &video, const ProbeStream &audio) {
    const FrameRateLimit rate = classifyFrameRate(video.maxFrameRate);
    if (video.codec.isEmpty() || video.profile.isEmpty() || video.level <= 0 || video.width <= 0 ||
        video.height <= 0 || video.pixelFormat.isEmpty() || !video.hasBFrames.has_value() ||
        rate == FrameRateLimit::Unknown)
        return {Unknown, u"Incomplete video stream information"_s};

    if (video.codec != u"h264"_s ||
        (video.profile != u"Baseline"_s && video.profile != u"Constrained Baseline"_s) ||
        video.level > 30 || video.width > 640 || video.height > 480 ||
        video.pixelFormat != u"yuv420p"_s || video.fieldOrder == FieldOrder::Interlaced ||
        *video.hasBFrames || rate == FrameRateLimit::AboveLimit || video.bitRate > 2500000 ||
        video.peakBitRate > 2500000)
        return {NeedsConversion, u"Video exceeds the Classic's H.264 Baseline limits"_s};

    if (audio.codec.isEmpty() || audio.profile.isEmpty() || audio.channels <= 0 ||
        audio.sampleRate <= 0 || audio.bitRate <= 0)
        return {Unknown, u"Incomplete MP4 audio stream information"_s};

    constexpr std::array aacRates{7350,  8000,  11025, 12000, 16000,
                                  22050, 24000, 32000, 44100, 48000};
    if (audio.codec != u"aac"_s || audio.profile != u"LC"_s || audio.channels != 2 ||
        (!audio.channelLayout.isEmpty() && audio.channelLayout != u"stereo"_s) ||
        !std::ranges::binary_search(aacRates, audio.sampleRate) || audio.bitRate > 160000)
        return {NeedsConversion, u"Expected stereo AAC-LC up to 48 kHz and 160 kb/s"_s};
    return {Ready, {}};
}

} // namespace

QString musicAudioSuffix(MusicAudioFormat format) {
    return format == MusicAudioFormat::Mp3 ? u"mp3"_s : u"m4a"_s;
}

std::optional<MusicAudioFormat> musicAudioFormatForSuffix(const QString &suffix) {
    for (const auto format : {MusicAudioFormat::Mp3, MusicAudioFormat::AacM4a}) {
        if (suffix.compare(musicAudioSuffix(format), Qt::CaseInsensitive) == 0)
            return format;
    }
    return {};
}

bool protectedByName(const ProbeResult &probe) {
    return QFileInfo(probe.inputPath).suffix().compare(u"m4p"_s, Qt::CaseInsensitive) == 0;
}

MusicAudioDecision musicAudioFormat(const ProbeResult &probe) {
    if (protectedByName(probe))
        return {{}, {NeedsConversion, u"Protected M4P audio is not supported"_s}};
    if (probe.container == Container::Unknown)
        return {{}, {Unknown, u"Cannot identify a readable MP3 or AAC/M4A container"_s}};
    if (probe.container != Container::Mp3 && probe.container != Container::Mp4)
        return {{}, {NeedsConversion, u"Music requires MP3 or AAC-LC in M4A"_s}};
    if (probe.container == Container::Mp4 && hasMovingVideo(probe))
        return {{}, {NeedsConversion, u"Music requires audio-only MP4; found moving video"_s}};
    if (probe.container == Container::Mp4) {
        const auto layout = mp4LayoutCompatibility(probe);
        if (layout.status != Ready)
            return {{}, layout};
    }
    const auto audio = selectPrimaryStream(probe, StreamType::Audio);
    if (!audio)
        return {{}, {Unknown, u"No unambiguous primary audio stream"_s}};
    const auto measured = probe.sizeBytes > 0 && probe.durationMs > 0;
    if (probe.container == Container::Mp3)
        return {MusicAudioFormat::Mp3,
                measured ? mp3Compatibility(*audio)
                         : CompatibilityResult{Unknown, u"Missing MP3 duration or file size"_s}};
    const auto result = measured
                            ? m4aAudioCompatibility(*audio)
                            : CompatibilityResult{Unknown, u"Missing M4A duration or file size"_s};
    return {result.status == Ready ? std::optional{MusicAudioFormat::AacM4a} : std::nullopt,
            result};
}

bool convertibleMusic(const ProbeResult &probe) {
    const auto audio = selectPrimaryStream(probe, StreamType::Audio);
    return probe.container == Container::Other && probe.durationMs > 0 && probe.sizeBytes > 0 &&
           audio && audio->codec == u"flac"_s && !hasMovingVideo(probe);
}

bool convertibleMusicSuffix(const QString &suffix) {
    return suffix.compare(u"flac"_s, Qt::CaseInsensitive) == 0;
}

CompatibilityResult ipodCompatibility(const ProbeResult &probe) {
    if (probe.sizeBytes <= 0 || probe.durationMs <= 0 || probe.container == Container::Unknown)
        return {Unknown, u"Missing container, duration or file size"_s};
    if (probe.container != Container::Mp3 && probe.container != Container::Mp4)
        return {NeedsConversion, u"Expected an MP3 or MP4 container"_s};

    if (probe.container == Container::Mp3 || !hasMovingVideo(probe))
        return musicAudioFormat(probe).compatibility;

    const auto layout = mp4LayoutCompatibility(probe);
    if (layout.status != Ready)
        return layout;
    const auto audio = selectPrimaryStream(probe, StreamType::Audio);
    if (!audio)
        return {Unknown, u"No unambiguous primary audio stream"_s};
    const auto video = selectPrimaryStream(probe, StreamType::Video);
    if (!video || video->index == audio->index)
        return {Unknown, u"No unambiguous primary video stream"_s};
    return mp4Compatibility(*video, *audio);
}

bool isIpodReady(const ProbeResult &probe) {
    return ipodCompatibility(probe).status == CompatibilityStatus::Ready;
}

} // namespace iput::core
