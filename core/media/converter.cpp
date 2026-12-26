// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/converter.h"
#include "media/compatibility.h"
#include "media/conversion_cache.h"
#include "media/primary_stream.h"
#include "media/probe.h"

#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>

namespace iput::core {
namespace {

using namespace Qt::StringLiterals;

std::optional<qint64> nonnegative(const QByteArray &text) {
    bool ok;
    const auto value = text.toLongLong(&ok);
    return ok && value >= 0 ? std::optional<qint64>(value) : std::nullopt;
}

bool cancelled(const ConvertOptions &options) {
    return options.cancel && options.cancel->load();
}

constexpr int maxProgressLines = 64;
constexpr qsizetype maxProgressBytes = 64 * 1024;

struct ProgressBlock {
    QByteArray bytes;
    int lines = 0;

    ProcessStatus add(const QByteArray &line, const ConvertOptions &options) {
        if (cancelled(options))
            return ProcessStatus::Cancelled;
        if (++lines > maxProgressLines || line.size() >= maxProgressBytes - bytes.size())
            return ProcessStatus::OutputTooLarge;
        bytes += line + '\n';
        if (line.startsWith("progress=")) {
            if (options.progress) {
                if (const auto value = parseProgressBlock(bytes))
                    options.progress(*value);
            }
            bytes.clear();
            lines = 0;
        }
        return ProcessStatus::Ok;
    }
};

ConvertResult encode(const QStringList &args, const QString &source, VideoEncoder encoder,
                     const ConvertOptions &options) {
    ProgressBlock block;
    const ProcessRequest request{
        .tool = u"ffmpeg"_s,
        .step = u"encode"_s,
        .file = source,
        .args = args,
        .out = ProcessOutput::lines([&](const auto &line) { return block.add(line, options); }),
        .idleMs = 120000};
    auto result = MediaProcess{options.cancel, options.runner}.run(request);
    if (result.ok() && !block.bytes.isEmpty()) {
        result.status = ProcessStatus::OutputTooLarge;
        result.detail = QStringLiteral("Unterminated FFmpeg progress block");
    }
    return {result.ok(), result.status == ProcessStatus::Cancelled, encoder,
            result.ok()
                ? std::nullopt
                : std::optional(processFailure(result, request, MediaFailure::EncodeFailed))};
}

} // namespace

std::optional<EncodeProgress> parseProgressBlock(const QByteArray &block) {
    EncodeProgress result;
    for (const auto &raw : block.split('\n')) {
        const auto line = raw.trimmed();
        const auto equals = line.indexOf('=');
        if (equals < 0)
            continue;
        const auto key = line.left(equals);
        const auto value = line.mid(equals + 1).trimmed();
        if (key == "out_time_us")
            result.outTimeUs = nonnegative(value);
        else if (key == "frame")
            result.frame = nonnegative(value);
        else if (key == "total_size")
            result.outputBytes = nonnegative(value);
        else if (key == "speed" && value != "N/A")
            result.speed = QString::fromLatin1(value);
        else if (key == "progress" && (value == "continue" || value == "end")) {
            result.endOfStream = value == "end";
            return result;
        }
    }
    return std::nullopt;
}

std::optional<double> progressFraction(const EncodeProgress &progress, qint64 durationMs) {
    if (!progress.outTimeUs || durationMs <= 0 || *progress.outTimeUs < 0)
        return std::nullopt;
    return qMin(0.99, double(*progress.outTimeUs) / (double(durationMs) * 1000));
}

QList<VideoEncoder> encoderCandidates(bool vaapiAvailable) {
    return vaapiAvailable ? QList{VideoEncoder::Vaapi, VideoEncoder::Libx264}
                          : QList{VideoEncoder::Libx264};
}

bool probeVaapi(const QString &renderNode, const MediaProcess &media) {
    if (!renderNode.startsWith(u'/') || renderNode.contains(u'\0') ||
        !QFileInfo::exists(renderNode))
        return false;
    return media
        .run({.tool = u"ffmpeg"_s,
              .step = u"VAAPI test"_s,
              .file = renderNode,
              .args = {u"-nostdin"_s,
                       u"-v"_s,
                       u"error"_s,
                       u"-init_hw_device"_s,
                       u"vaapi=va:"_s + renderNode,
                       u"-filter_hw_device"_s,
                       u"va"_s,
                       u"-f"_s,
                       u"lavfi"_s,
                       u"-i"_s,
                       u"color=size=640x480:rate=25"_s,
                       u"-vf"_s,
                       u"format=nv12,hwupload"_s,
                       u"-frames:v"_s,
                       u"1"_s,
                       u"-c:v"_s,
                       u"h264_vaapi"_s,
                       u"-profile:v"_s,
                       u"constrained_baseline"_s,
                       u"-level:v"_s,
                       u"30"_s,
                       u"-coder:v"_s,
                       u"cavlc"_s,
                       u"-bf:v"_s,
                       u"0"_s,
                       u"-rc_mode:v"_s,
                       u"VBR"_s,
                       u"-b:v"_s,
                       u"1200k"_s,
                       u"-maxrate:v"_s,
                       u"1500k"_s,
                       u"-bufsize:v"_s,
                       u"3000k"_s,
                       u"-f"_s,
                       u"null"_s,
                       u"-"_s},
              .idleMs = 5000})
        .ok();
}

bool isClassicVideoDerivative(const ProbeResult &probe) {
    const auto video = selectPrimaryStream(probe, StreamType::Video);
    return probe.container == Container::Mp4 && isIpodReady(probe) && video &&
           video->rotationDegrees % 360 == 0 && video->sampleAspectRatio.numerator > 0 &&
           video->sampleAspectRatio.numerator == video->sampleAspectRatio.denominator &&
           hasClassicMp4Layout(probe.inputPath);
}

QString effectiveEncodeRecipe(const ProbeResult &probe, Framing framing, VideoEncoder encoder,
                              const QString &renderNode, const QString &toolVersion,
                              const std::optional<PictureArea> &picture) {
    auto input = probe;
    input.inputPath = u"/<source>"_s;
    const auto args =
        buildEncodeArgs(input, framing, {encoder, u"/<output>"_s, renderNode, picture});
    return args.isEmpty() || toolVersion.isEmpty() ? QString{}
                                                   : toolVersion + u'\n' + args.join(u'\n');
}

static ConvertResult
runPreparedConversion(const ProbeResult &probe, const QString &destination, const QString &suffix,
                      VideoEncoder encoder, const ConvertOptions &options,
                      const std::function<QStringList(const QString &)> &arguments,
                      const std::function<bool(const ProbeResult &)> &validOutput,
                      const MediaError &invalidInput) {
    if (cancelled(options))
        return {false, true, encoder,
                MediaError{MediaFailure::Cancelled, u"Conversion cancelled"_s}};
    const QFileInfo target(destination);
    if (target.exists() || target.isSymLink())
        return {false, false, encoder,
                MediaError{MediaFailure::Io, u"Destination already exists"_s}};
    QTemporaryDir stage(target.absoluteDir().filePath(u".iput-encode-XXXXXX"_s));
    if (!stage.isValid())
        return {false, false, encoder, MediaError{MediaFailure::Io, stage.errorString()}};
    const auto output = stage.filePath(u"output."_s + suffix);
    auto args = arguments(output);
    if (args.isEmpty())
        return {false, false, encoder, invalidInput};
    const auto input = args.indexOf(u"-i"_s);
    args.insert(input, u"-protocol_whitelist"_s);
    args.insert(input + 1, u"file"_s);
    const auto result = encode(args, probe.inputPath, encoder, options);
    if (!result.ok)
        return result;
    std::optional<MediaError> probeError;
    const auto verified =
        probeMedia(output, probeError, {options.cancel, options.runner}, u"validation"_s);
    if (cancelled(options))
        return {
            false, true, encoder,
            probeError.value_or(MediaError{MediaFailure::Cancelled, u"Conversion cancelled"_s})};
    if (probeError)
        return {false, false, encoder, probeError};
    if (!validOutput(verified))
        return {false, false, encoder,
                MediaError{MediaFailure::OutputInvalid,
                           u"Encoded file failed Classic compatibility checks"_s}};
    QString error;
    if (!renameNewFile(output, target.absoluteFilePath(), &error))
        return {false, false, encoder, MediaError{MediaFailure::Io, error}};
    return result;
}

ConvertResult runConversionWithEncoder(const ProbeResult &probe, Framing framing,
                                       const QString &destination, VideoEncoder encoder,
                                       const ConvertOptions &options) {
    const auto kind = !selectPrimaryStream(probe, StreamType::Video)   ? MediaFailure::NoVideoStream
                      : !selectPrimaryStream(probe, StreamType::Audio) ? MediaFailure::NoAudioStream
                                                                       : MediaFailure::EncodeFailed;
    return runPreparedConversion(probe, destination, u"m4v"_s, encoder, options,
                                 [&](const QString &output) {
                                     return buildEncodeArgs(
                                         probe, framing,
                                         {encoder, output, options.renderNode, options.picture});
                                 },
                                 isClassicVideoDerivative,
                                 {kind, u"Cannot map input audio/video or determine frame rate"_s});
}

bool isClassicAudioDerivative(const ProbeResult &probe, MusicAudioFormat format,
                              qint64 sourceDurationMs) {
    const auto decision = musicAudioFormat(probe);
    return decision.format == format &&
           decision.compatibility.status == CompatibilityStatus::Ready && sourceDurationMs > 0 &&
           qAbs(probe.durationMs - sourceDurationMs) <= 1000;
}

QString effectiveAudioEncodeRecipe(const ProbeResult &probe, MusicAudioFormat format,
                                   const QString &toolVersion) {
    auto input = probe;
    input.inputPath = u"/<source>"_s;
    const auto args = buildAudioEncodeArgs(input, format, u"/<output>"_s);
    return args.isEmpty() || toolVersion.isEmpty() ? QString{}
                                                   : toolVersion + u'\n' + args.join(u'\n');
}

ConvertResult runAudioConversion(const ProbeResult &probe, MusicAudioFormat format,
                                 const QString &destination, const ConvertOptions &options) {
    return runPreparedConversion(
        probe, destination, musicAudioSuffix(format), VideoEncoder::Libx264, options,
        [&](const QString &output) { return buildAudioEncodeArgs(probe, format, output); },
        [&](const ProbeResult &output) {
            return isClassicAudioDerivative(output, format, probe.durationMs);
        },
        {MediaFailure::EncodeFailed, u"Cannot map a convertible FLAC audio stream"_s});
}

ConvertResult runConversion(const ProbeResult &probe, Framing framing, const QString &destination,
                            const ConvertOptions &options) {
    ConvertResult result;
    const bool vaapiAvailable = probeVaapi(options.renderNode, {options.cancel, options.runner});
    for (const auto encoder : encoderCandidates(vaapiAvailable)) {
        result = runConversionWithEncoder(probe, framing, destination, encoder, options);
        if (result.ok || result.cancelled)
            break;
    }
    return result;
}

} // namespace iput::core
