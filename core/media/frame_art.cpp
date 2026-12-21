// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/frame_art.h"
#include "io/bounded-read.h"
#include "media/primary_stream.h"
#include "media/tag_writer.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <cmath>

namespace iput::core {
namespace {

using namespace Qt::StringLiterals;

const QString statsFilter = u"format=yuv420p,signalstats,metadata=mode=print:file=-"_s;

bool localPath(const QString &path) {
    return path.startsWith(u'/') && !path.contains(u'\0');
}

bool validStats(const SignalStats &stats) {
    return std::isfinite(stats.average) && std::isfinite(stats.low) && std::isfinite(stats.high) &&
           stats.average >= 0 && stats.average <= 255 && stats.low >= 0 && stats.high <= 255 &&
           stats.low <= stats.high;
}

bool betterFrame(const SignalStats &candidate, const SignalStats &current) {
    if (passesFrameThresholds(candidate) != passesFrameThresholds(current))
        return passesFrameThresholds(candidate);
    const auto candidateSpan = candidate.high - candidate.low;
    const auto currentSpan = current.high - current.low;
    if (candidateSpan != currentSpan)
        return candidateSpan > currentSpan;
    return candidate.average > current.average;
}

void retainFrame(std::optional<FrameSample> &best, FrameSample candidate) {
    if (!candidate.jpeg.isEmpty() && validStats(candidate.stats) &&
        (!best || betterFrame(candidate.stats, best->stats)))
        best = std::move(candidate);
}

std::optional<FrameSample> sampleFrame(const ProbeResult &source, const ProbeStream &video,
                                       double fraction, const QString &path, int batch,
                                       const MediaProcess &media, MediaError &error, bool &stop) {
    QFile::remove(path); // Private scratch path; FFmpeg itself never overwrites.
    const auto args = buildFrameExtractArgs(source.inputPath, video.index,
                                            double(source.durationMs) * fraction / 1000, path,
                                            video.sampleAspectRatio.denominator > 0, batch);
    if (args.isEmpty())
        return std::nullopt;
    const ProcessRequest request{.tool = u"ffmpeg"_s,
                                 .step = u"frame art"_s,
                                 .file = source.inputPath,
                                 .args = args,
                                 .out = ProcessOutput::collect()};
    const auto result = media.run(request);
    if (!result.ok()) {
        error = processFailure(result, request, MediaFailure::ArtworkFailed);
        media.logFailure(source.inputPath, error);
        stop = error.kind == MediaFailure::Cancelled || error.kind == MediaFailure::MissingTool;
        return std::nullopt;
    }
    const auto stats = parseSignalStats(result.out);
    if (!stats)
        return std::nullopt;
    auto jpeg = readBounded(path, InputBudget::coverArt);
    if (!jpeg || coverFormat(jpeg.bytes) != CoverFormat::Jpeg)
        return std::nullopt;
    return FrameSample{*stats, std::move(jpeg.bytes)};
}

} // namespace

QStringList buildFrameExtractArgs(const QString &input, int videoIndex, double seekSeconds,
                                  const QString &output, bool knownSar, int batch) {
    if (!localPath(input) || !localPath(output) || input == output || videoIndex < 0 || batch < 1 ||
        !std::isfinite(seekSeconds) || seekSeconds < 0)
        return {};
    QString filter;
    if (knownSar)
        filter = u"scale=w='max(2,trunc(iw*sar/2)*2)':h=ih:reset_sar=1,"_s;
    if (batch > 1)
        filter += u"thumbnail=%1,"_s.arg(batch);
    filter += u"crop=w='trunc(min(iw,ih)/2)*2':h=ow,scale=w='min(400,iw)':h='min(400,ih)',"
              u"setsar=1,"_s +
              statsFilter;
    return {u"-hide_banner"_s,
            u"-nostdin"_s,
            u"-v"_s,
            u"error"_s,
            u"-n"_s,
            u"-ss"_s,
            QString::number(seekSeconds, 'f', 3),
            u"-protocol_whitelist"_s,
            u"file"_s,
            u"-i"_s,
            input,
            u"-map"_s,
            u"0:%1"_s.arg(videoIndex),
            u"-an"_s,
            u"-vf"_s,
            filter,
            u"-frames:v"_s,
            u"1"_s,
            u"-c:v"_s,
            u"mjpeg"_s,
            u"-q:v"_s,
            u"2"_s,
            u"-f"_s,
            u"image2"_s,
            u"-update"_s,
            u"1"_s,
            output};
}

QStringList buildSignalStatsArgs(const QString &imagePath) {
    if (!localPath(imagePath))
        return {};
    return {u"-hide_banner"_s, u"-nostdin"_s, u"-v"_s,   u"error"_s, u"-protocol_whitelist"_s,
            u"file"_s,         u"-i"_s,       imagePath, u"-vf"_s,   statsFilter,
            u"-frames:v"_s,    u"1"_s,        u"-f"_s,   u"null"_s,  u"-"_s};
}

std::optional<SignalStats> parseSignalStats(const QByteArray &text) {
    SignalStats stats;
    int fields = 0;
    for (const auto &raw : text.split('\n')) {
        const auto line = raw.trimmed();
        if (line.startsWith("frame:")) {
            if (fields != 0)
                break;
            continue;
        }
        const auto equals = line.indexOf('=');
        if (equals < 0)
            continue;
        const auto key = line.left(equals);
        bool ok;
        const double value = line.mid(equals + 1).toDouble(&ok);
        if (!ok)
            continue;
        if (key == "lavfi.signalstats.YAVG") {
            stats.average = value;
            fields |= 1;
        } else if (key == "lavfi.signalstats.YLOW") {
            stats.low = value;
            fields |= 2;
        } else if (key == "lavfi.signalstats.YHIGH") {
            stats.high = value;
            fields |= 4;
        }
    }
    return fields == 7 && validStats(stats) ? std::optional<SignalStats>(stats) : std::nullopt;
}

bool passesFrameThresholds(const SignalStats &stats) {
    return validStats(stats) && stats.average >= 25 && stats.high - stats.low >= 20;
}

std::optional<qsizetype> pickBestFrame(const QList<FrameSample> &samples) {
    std::optional<qsizetype> best;
    for (qsizetype i = 0; i < samples.size(); ++i) {
        if (samples[i].jpeg.isEmpty() || !validStats(samples[i].stats))
            continue;
        if (!best || betterFrame(samples[i].stats, samples[*best].stats))
            best = i;
    }
    return best;
}

std::optional<FrameSample> readFrameArt(const ProbeResult &source, const QString &workDir,
                                        const MediaProcess &media,
                                        std::optional<MediaError> &error) {
    error.reset();
    const auto video = selectPrimaryStream(source, StreamType::Video);
    if (!video || source.durationMs <= 0 || !localPath(workDir)) {
        error = MediaError{video ? MediaFailure::ArtworkFailed : MediaFailure::NoVideoStream, {}};
        return std::nullopt;
    }
    QTemporaryDir stage(QDir(workDir).filePath(u".iput-art-XXXXXX"_s));
    if (!stage.isValid()) {
        error = MediaError{MediaFailure::Io, stage.errorString()};
        return std::nullopt;
    }
    const auto jpeg = stage.filePath(u"frame.jpg"_s);
    std::optional<FrameSample> best;
    bool stop = false;
    MediaError failure{MediaFailure::ArtworkFailed, {}};
    for (const double fraction : {0.25, 0.12, 0.35, 0.50, 0.65, 0.80}) {
        auto sample = sampleFrame(source, *video, fraction, jpeg, 24, media, failure, stop);
        if (!sample && !stop)
            sample = sampleFrame(source, *video, fraction, jpeg, 1, media, failure, stop);
        if (stop) {
            error = failure;
            return std::nullopt;
        }
        if (!sample)
            continue;
        if (fraction == 0.25 && passesFrameThresholds(sample->stats))
            return sample;
        retainFrame(best, std::move(*sample));
    }
    if (!best)
        error = failure;
    return best;
}

std::optional<FrameSample> extractFrameArt(const ProbeResult &source, const QString &workDir,
                                           const MediaProcess &media, QString *error,
                                           std::optional<MediaError> *reportedFailure) {
    std::optional<MediaError> failure;
    auto frame = readFrameArt(source, workDir, media, failure);
    if (reportedFailure)
        *reportedFailure = failure;
    if (error && failure)
        *error = userReason(failure->kind, MediaOperation::Artwork);
    return frame;
}

} // namespace iput::core
