// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/process_runner.h"

#include "model/probe_result.h"

#include <QByteArray>
#include <QList>
#include <QSize>
#include <QStringList>
#include <optional>

namespace iput::core {

// The picture inside black bars baked into the source, in the decoded (auto-rotated) frame.
struct PictureArea {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    bool operator==(const PictureArea &) const = default;
};

// Inclusive non-black bounds that cropdetect saw over one sampled window.
struct CropBounds {
    int x1 = 0;
    int y1 = 0;
    int x2 = -1;
    int y2 = -1;
    bool operator==(const CropBounds &) const = default;
};

struct PictureSample {
    double startSeconds = 0;
    double lengthSeconds = 0;
};

// Rows/columns whose average luma is at or below this fraction of full scale count as black.
// 0.09 (about 23 of 255) is just below cropdetect's default 24, keeps video-range black (16)
// and encoder noise in bars black, and keeps dim but lit content as picture.
inline constexpr double pictureBlackLimit = 0.09;
inline constexpr int pictureSampleCount = 6;

QList<PictureSample> pictureSamples(qint64 durationMs, int count = pictureSampleCount);
QStringList buildCropDetectArgs(const QString &input, int videoIndex, const PictureSample &sample);
std::optional<CropBounds> parseCropDetect(const QByteArray &metadata);
// The union of the samples' boxes, if the samples agree on every edge of it and the bars matter.
std::optional<PictureArea> agreedPictureArea(const QList<std::optional<CropBounds>> &samples,
                                             QSize frame);
QSize displayFrameSize(const ProbeStream &video);
QString pictureCropFilter(const PictureArea &area);

// Samples the source with cropdetect; empty when there are no consistent, significant bars.
// A failed or cancelled run also returns empty and sets error.
std::optional<PictureArea> detectPictureArea(const ProbeResult &probe, const MediaProcess &media,
                                             std::optional<MediaError> *error = nullptr);

} // namespace iput::core
