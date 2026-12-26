// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/encode_recipe.h"
#include "media/process_runner.h"

#include <QByteArray>
#include <atomic>
#include <functional>
#include <optional>

namespace iput::core {

QString effectiveEncodeRecipe(const ProbeResult &probe, Framing framing, VideoEncoder encoder,
                              const QString &renderNode, const QString &toolVersion,
                              const std::optional<PictureArea> &picture = {});

struct EncodeProgress {
    std::optional<qint64> outTimeUs;
    std::optional<qint64> frame;
    QString speed;
    bool endOfStream = false; // ffmpeg's marker, not successful publication.
    std::optional<qint64> outputBytes;
};

std::optional<EncodeProgress> parseProgressBlock(const QByteArray &block);
// Fraction in [0, 1); use the conversion result, not the progress stream, to show completion.
std::optional<double> progressFraction(const EncodeProgress &progress, qint64 durationMs);
QList<VideoEncoder> encoderCandidates(bool vaapiAvailable);
bool probeVaapi(const QString &renderNode, const MediaProcess &media = {});

struct ConvertOptions {
    QString renderNode = QStringLiteral("/dev/dri/renderD128"); // Empty disables VAAPI.
    const std::atomic_bool *cancel = nullptr;
    std::function<void(const EncodeProgress &)> progress;
    const ProcessRunner *runner = nullptr;
    std::optional<PictureArea> picture; // From detectPictureArea on this source.
};

struct ConvertResult {
    bool ok = false;
    bool cancelled = false;
    VideoEncoder encoder = VideoEncoder::Libx264;
    std::optional<MediaError> error;
};

// Blocking worker operation. Does not replace an existing destination.
ConvertResult runConversion(const ProbeResult &probe, Framing framing, const QString &destination,
                            const ConvertOptions &options = {});
ConvertResult runConversionWithEncoder(const ProbeResult &probe, Framing framing,
                                       const QString &destination, VideoEncoder encoder,
                                       const ConvertOptions &options = {});
bool isClassicVideoDerivative(const ProbeResult &probe);
bool isClassicAudioDerivative(const ProbeResult &probe, MusicAudioFormat format,
                              qint64 sourceDurationMs);
QString effectiveAudioEncodeRecipe(const ProbeResult &probe, MusicAudioFormat format,
                                   const QString &toolVersion);
ConvertResult runAudioConversion(const ProbeResult &probe, MusicAudioFormat format,
                                 const QString &destination, const ConvertOptions &options = {});

} // namespace iput::core
