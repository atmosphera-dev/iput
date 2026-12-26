// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/encode_recipe.h"
#include "media/primary_stream.h"

namespace iput::core {

int audioEncodeSampleRate(int sourceRate) {
    return sourceRate > 0 && sourceRate % 48000 == 0 ? 48000 : 44100;
}

QStringList buildAudioEncodeArgs(const ProbeResult &probe, MusicAudioFormat format,
                                 const QString &output) {
    using namespace Qt::StringLiterals;
    if (!convertibleMusic(probe) || !probe.inputPath.startsWith(u'/') || !output.startsWith(u'/') ||
        probe.inputPath.contains(u'\0') || output.contains(u'\0') || probe.inputPath == output)
        return {};
    const auto audio = selectPrimaryStream(probe, StreamType::Audio);
    QStringList args{u"-hide_banner"_s,
                     u"-nostdin"_s,
                     u"-nostats"_s,
                     u"-stats_period"_s,
                     u"0.5"_s,
                     u"-progress"_s,
                     u"pipe:1"_s,
                     u"-n"_s,
                     u"-i"_s,
                     probe.inputPath,
                     u"-map"_s,
                     u"0:%1"_s.arg(audio->index),
                     u"-map_metadata"_s,
                     u"-1"_s,
                     u"-map_chapters"_s,
                     u"-1"_s,
                     u"-c:a"_s};
    if (format == MusicAudioFormat::AacM4a)
        args += {u"aac"_s, u"-profile:a"_s, u"aac_low"_s};
    else
        args += {u"libmp3lame"_s};
    args +=
        {u"-b:a"_s, u"256k"_s, u"-ar"_s, QString::number(audioEncodeSampleRate(audio->sampleRate)),
         u"-ac"_s,  u"2"_s};
    if (format == MusicAudioFormat::AacM4a)
        args +=
            {u"-movie_timescale"_s, u"1000"_s, u"-movflags"_s, u"+faststart"_s, u"-f"_s, u"ipod"_s};
    else
        args += {u"-f"_s, u"mp3"_s};
    return args + QStringList{output};
}

QStringList buildEncodeArgs(const ProbeResult &probe, Framing framing,
                            const EncodeOptions &encoder) {
    using namespace Qt::StringLiterals;

    if (!probe.inputPath.startsWith(u'/') || !encoder.outputPath.startsWith(u'/') ||
        probe.inputPath.contains(u'\0') || encoder.outputPath.contains(u'\0') ||
        probe.inputPath == encoder.outputPath)
        return {};

    const auto video = selectPrimaryStream(probe, StreamType::Video);
    const auto audio = selectPrimaryStream(probe, StreamType::Audio);
    if (!video || !audio || video->index == audio->index)
        return {};
    const FrameRateLimit rate = classifyFrameRate(video->maxFrameRate);
    if (rate == FrameRateLimit::Unknown)
        return {};

    const bool vaapi = encoder.backend == VideoEncoder::Vaapi;
    // Without a picture area the filter, and so the recipe id, is unchanged.
    QString filter = encoder.picture ? pictureCropFilter(*encoder.picture) + u',' : QString();
    filter += framing == Framing::Crop ? u"scale=640:480:force_original_aspect_ratio="
                                         u"increase:force_divisible_by=2:reset_sar=1,"
                                         u"crop=640:480:(iw-ow)/2:(ih-oh)/2"_s
                                       : u"scale=640:480:force_original_aspect_ratio="
                                         u"decrease:force_divisible_by=2:reset_sar=1,"
                                         u"pad=640:480:(ow-iw)/2:(oh-ih)/2:color=black"_s;
    filter += vaapi ? u",format=nv12,hwupload"_s : u",format=yuv420p"_s;

    QStringList args{u"-hide_banner"_s, u"-nostdin"_s,  u"-nostats"_s, u"-stats_period"_s,
                     u"0.5"_s,          u"-progress"_s, u"pipe:1"_s,   u"-n"_s};
    if (vaapi) {
        if (!encoder.renderNode.startsWith(u'/') || encoder.renderNode.contains(u'\0'))
            return {};
        args += {u"-init_hw_device"_s, u"vaapi=va:"_s + encoder.renderNode, u"-filter_hw_device"_s,
                 u"va"_s};
    }
    args += {u"-autorotate"_s,
             u"-i"_s,
             probe.inputPath,
             u"-map"_s,
             u"0:%1"_s.arg(video->index),
             u"-map"_s,
             u"0:%1"_s.arg(audio->index),
             u"-map_metadata"_s,
             u"-1"_s,
             u"-map_chapters"_s,
             u"-1"_s,
             u"-vf"_s,
             filter};
    if (vaapi) {
        args += {u"-c:v"_s,     u"h264_vaapi"_s, u"-profile:v"_s, u"constrained_baseline"_s,
                 u"-level:v"_s, u"30"_s,         u"-coder:v"_s,   u"cavlc"_s,
                 u"-bf:v"_s,    u"0"_s,          u"-rc_mode:v"_s, u"VBR"_s};
    } else {
        args += {u"-c:v"_s,     u"libx264"_s,      u"-preset"_s,
                 u"medium"_s,   u"-profile:v"_s,   u"baseline"_s,
                 u"-level:v"_s, u"3.0"_s,          u"-bf:v"_s,
                 u"0"_s,        u"-x264-params"_s, u"cabac=0:bframes=0:8x8dct=0:ref=3"_s};
    }
    args += {u"-b:v"_s, u"1200k"_s, u"-maxrate:v"_s, u"1500k"_s, u"-bufsize:v"_s, u"3000k"_s};
    if (rate == FrameRateLimit::AboveLimit)
        args += {u"-fps_mode:v"_s, u"cfr"_s, u"-r:v"_s, u"30"_s};
    else
        args += {u"-fps_mode:v"_s, u"passthrough"_s};
    args += {u"-c:a"_s,
             u"aac"_s,
             u"-profile:a"_s,
             u"aac_low"_s,
             u"-b:a"_s,
             u"128k"_s,
             u"-ar:a"_s,
             u"44100"_s,
             u"-ac:a"_s,
             u"2"_s,
             u"-movie_timescale"_s,
             u"1000"_s,
             u"-movflags"_s,
             u"+faststart"_s,
             u"-f"_s,
             u"mp4"_s,
             encoder.outputPath};
    return args;
}

} // namespace iput::core
