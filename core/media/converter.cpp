// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/converter.h"
#include "media/compatibility.h"
#include "media/conversion_cache.h"
#include "media/primary_stream.h"
#include "media/probe.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QProcess>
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

void deliverProgress(QByteArray &pending, QByteArray &block,
                     const std::function<void(const EncodeProgress &)> &callback) {
    qsizetype newline;
    while ((newline = pending.indexOf('\n')) >= 0) {
        const QByteArray line = pending.left(newline);
        pending.remove(0, newline + 1);
        block += line + '\n';
        if (!line.startsWith("progress="))
            continue;
        if (callback) {
            if (const auto value = parseProgressBlock(block))
                callback(*value);
        }
        block.clear();
    }
}

ConvertResult encode(const QStringList &args, VideoEncoder encoder, const ConvertOptions &options) {
    QProcess process;
    process.start(u"ffmpeg"_s, args, QIODevice::ReadOnly);
    if (!process.waitForStarted())
        return {false, cancelled(options), encoder, process.errorString()};

    QByteArray pending, block, diagnostics;
    QElapsedTimer stopping;
    do {
        if (cancelled(options) && process.state() != QProcess::NotRunning) {
            if (!stopping.isValid()) {
                stopping.start();
                process.terminate();
            } else if (stopping.hasExpired(3000)) {
                process.kill();
            }
        }
        process.waitForFinished(100);
        pending += process.readAllStandardOutput();
        deliverProgress(pending, block, options.progress);
        diagnostics += process.readAllStandardError();
        diagnostics = diagnostics.right(16384);
    } while (process.state() != QProcess::NotRunning);

    if (cancelled(options) || stopping.isValid())
        return {false, true, encoder, u"Conversion cancelled"_s};
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        return {false, false, encoder,
                diagnostics.isEmpty() ? process.errorString()
                                      : QString::fromLocal8Bit(diagnostics).trimmed()};
    }
    return {true, false, encoder, {}};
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

bool probeVaapi(const QString &renderNode) {
    if (!renderNode.startsWith(u'/') || renderNode.contains(u'\0') ||
        !QFileInfo::exists(renderNode))
        return false;
    QProcess process;
    process.setStandardOutputFile(QProcess::nullDevice());
    process.setStandardErrorFile(QProcess::nullDevice());
    process.start(u"ffmpeg"_s,
                  {u"-nostdin"_s,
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
                  QIODevice::ReadOnly);
    if (process.waitForStarted() && process.waitForFinished(5000))
        return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
    if (process.state() != QProcess::NotRunning) {
        process.kill();
        process.waitForFinished();
    }
    return false;
}

bool isClassicVideoDerivative(const ProbeResult &probe) {
    const auto video = selectPrimaryStream(probe, StreamType::Video);
    return probe.container == Container::Mp4 && isIpodReady(probe) && video &&
           video->rotationDegrees % 360 == 0 && video->sampleAspectRatio.numerator > 0 &&
           video->sampleAspectRatio.numerator == video->sampleAspectRatio.denominator &&
           hasClassicMp4Layout(probe.inputPath);
}

ConvertResult runConversionWithEncoder(const ProbeResult &probe, Framing framing,
                                       const QString &destination, VideoEncoder encoder,
                                       const ConvertOptions &options) {
    if (cancelled(options))
        return {false, true, encoder, u"Conversion cancelled"_s};
    const QFileInfo target(destination);
    if (target.exists() || target.isSymLink())
        return {false, false, encoder, u"Destination already exists"_s};
    QTemporaryDir stage(target.absoluteDir().filePath(u".iput-encode-XXXXXX"_s));
    if (!stage.isValid())
        return {false, false, encoder, stage.errorString()};
    const auto output = stage.filePath(u"output.m4v"_s);
    // M1 already supplies -progress pipe:1 and the no-overwrite option.
    auto args = buildEncodeArgs(probe, framing, {encoder, output, options.renderNode});
    if (args.isEmpty())
        return {false, false, encoder, u"Cannot map input audio/video or determine frame rate"_s};
    const auto input = args.indexOf(u"-i"_s);
    args.insert(input, u"-protocol_whitelist"_s);
    args.insert(input + 1, u"file"_s);
    const auto result = encode(args, encoder, options);
    if (!result.ok)
        return result;
    const auto verified = runProbe(output);
    if (cancelled(options))
        return {false, true, encoder, u"Conversion cancelled"_s};
    if (!isClassicVideoDerivative(verified))
        return {false, false, encoder, u"Encoded file failed Classic compatibility checks"_s};
    QString error;
    if (!renameNewFile(output, target.absoluteFilePath(), &error))
        return {false, false, encoder, error};
    return result;
}

ConvertResult runConversion(const ProbeResult &probe, Framing framing, const QString &destination,
                            const ConvertOptions &options) {
    ConvertResult result;
    const bool vaapiAvailable = !cancelled(options) && probeVaapi(options.renderNode);
    for (const auto encoder : encoderCandidates(vaapiAvailable)) {
        result = runConversionWithEncoder(probe, framing, destination, encoder, options);
        if (result.ok || result.cancelled)
            break;
    }
    return result;
}

} // namespace iput::core
