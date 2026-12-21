// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/picture_area.h"
#include "media/primary_stream.h"

#include <algorithm>
#include <cmath>

namespace iput::core {
namespace {

using namespace Qt::StringLiterals;

bool localPath(const QString &path) {
    return path.startsWith(u'/') && !path.contains(u'\0');
}

bool insideFrame(const CropBounds &box, QSize frame) {
    return box.x1 >= 0 && box.y1 >= 0 && box.x1 <= box.x2 && box.y1 <= box.y2 &&
           box.x2 < frame.width() && box.y2 < frame.height();
}

// Samples needed out of total: two thirds, rounded up.
qsizetype twoThirds(qsizetype total) {
    return (2 * total + 2) / 3;
}

// Bars thinner than this share of a dimension are noise unless the total cut is large.
constexpr double minimumEdgeShare = 0.02;
constexpr double minimumAreaShare = 0.05;

} // namespace

QList<PictureSample> pictureSamples(qint64 durationMs, int count) {
    if (durationMs <= 0 || count <= 0)
        return {};
    // Skip the first and last 5%: titles, fades and credits.
    const double duration = double(durationMs) / 1000;
    const double first = duration * 0.05;
    const double span = duration * 0.9;
    const double length = std::min(1.0, span / (2.0 * count));
    const double step = count > 1 ? (span - length) / (count - 1) : 0;
    QList<PictureSample> samples;
    for (int i = 0; i < count; ++i)
        samples.append({first + step * i, length});
    return samples;
}

QStringList buildCropDetectArgs(const QString &input, int videoIndex, const PictureSample &sample) {
    if (!localPath(input) || videoIndex < 0 || !std::isfinite(sample.startSeconds) ||
        !std::isfinite(sample.lengthSeconds) || sample.startSeconds < 0 ||
        sample.lengthSeconds <= 0)
        return {};
    // reset=0 accumulates the window into one box; round=2 keeps exact even bounds.
    const auto filter = u"cropdetect=limit=%1:round=2:reset=0,metadata=mode=print:file=-"_s.arg(
        pictureBlackLimit, 0, 'f', 2);
    return {u"-hide_banner"_s,
            u"-nostdin"_s,
            u"-v"_s,
            u"error"_s,
            u"-autorotate"_s,
            u"-ss"_s,
            QString::number(sample.startSeconds, 'f', 3),
            u"-t"_s,
            QString::number(sample.lengthSeconds, 'f', 3),
            u"-protocol_whitelist"_s,
            u"file"_s,
            u"-i"_s,
            input,
            u"-map"_s,
            u"0:%1"_s.arg(videoIndex),
            u"-an"_s,
            u"-sn"_s,
            u"-dn"_s,
            u"-vf"_s,
            filter,
            u"-f"_s,
            u"null"_s,
            u"-"_s};
}

std::optional<CropBounds> parseCropDetect(const QByteArray &metadata) {
    std::optional<CropBounds> last;
    CropBounds current;
    int fields = 0;
    const auto finish = [&] {
        if (fields == 15)
            last = current;
        current = {};
        fields = 0;
    };
    for (const auto &raw : metadata.split('\n')) {
        const auto line = raw.trimmed();
        if (line.startsWith("frame:")) {
            finish();
            continue;
        }
        const auto equals = line.indexOf('=');
        if (equals < 0 || !line.startsWith("lavfi.cropdetect."))
            continue;
        const auto key = line.mid(17, equals - 17);
        bool ok = false;
        const int value = line.mid(equals + 1).toInt(&ok);
        if (!ok)
            continue;
        if (key == "x1") {
            current.x1 = value;
            fields |= 1;
        } else if (key == "x2") {
            current.x2 = value;
            fields |= 2;
        } else if (key == "y1") {
            current.y1 = value;
            fields |= 4;
        } else if (key == "y2") {
            current.y2 = value;
            fields |= 8;
        }
    }
    finish();
    return last;
}

std::optional<PictureArea> agreedPictureArea(const QList<std::optional<CropBounds>> &samples,
                                             QSize frame) {
    if (samples.isEmpty() || frame.width() < 2 || frame.height() < 2)
        return std::nullopt;
    // A window with no box (all black, or nothing decoded) says nothing about the bars.
    QList<CropBounds> seen;
    for (const auto &sample : samples) {
        if (sample && insideFrame(*sample, frame))
            seen.append(*sample);
    }
    if (seen.isEmpty() || seen.size() < twoThirds(samples.size()))
        return std::nullopt;

    // The union: a sample with dark picture at an edge is smaller, never larger, than the
    // picture, so the largest box seen is the picture.
    CropBounds all = seen.first();
    for (const auto &box : seen) {
        all.x1 = std::min(all.x1, box.x1);
        all.y1 = std::min(all.y1, box.y1);
        all.x2 = std::max(all.x2, box.x2);
        all.y2 = std::max(all.y2, box.y2);
    }
    // Agreement: each edge of the union is seen by at least two thirds of the informative
    // samples. Bars that change over the video, or dark content at an edge in most samples,
    // give no crop.
    const int toleranceX = std::max(4, frame.width() / 100);
    const int toleranceY = std::max(4, frame.height() / 100);
    const auto confirmed = [&](auto edge, int target, int tolerance) {
        return std::ranges::count_if(seen, [&](const CropBounds &box) {
                   return std::abs(edge(box) - target) <= tolerance;
               }) >= twoThirds(seen.size());
    };
    if (!confirmed([](const CropBounds &b) { return b.x1; }, all.x1, toleranceX) ||
        !confirmed([](const CropBounds &b) { return b.x2; }, all.x2, toleranceX) ||
        !confirmed([](const CropBounds &b) { return b.y1; }, all.y1, toleranceY) ||
        !confirmed([](const CropBounds &b) { return b.y2; }, all.y2, toleranceY))
        return std::nullopt;

    // Even bounds for 4:2:0 video, rounded inward onto the picture.
    int left = all.x1 + (all.x1 & 1);
    int top = all.y1 + (all.y1 & 1);
    int right = frame.width() - ((all.x2 + 1) & ~1);
    int bottom = frame.height() - ((all.y2 + 1) & ~1);
    const auto cutShare = [&] {
        const double kept =
            double(frame.width() - left - right) * double(frame.height() - top - bottom);
        return 1.0 - kept / (double(frame.width()) * frame.height());
    };
    if (cutShare() < minimumAreaShare) {
        const auto keep = [](int &edge, int size) {
            if (edge < size * minimumEdgeShare)
                edge = 0;
        };
        keep(left, frame.width());
        keep(right, frame.width());
        keep(top, frame.height());
        keep(bottom, frame.height());
    }
    const PictureArea area{left, top, frame.width() - left - right, frame.height() - top - bottom};
    if (area.width == frame.width() && area.height == frame.height())
        return std::nullopt;
    // Less than a third of either dimension left is not a picture inside bars.
    if (area.width < 2 || area.height < 2 || area.width * 3 < frame.width() ||
        area.height * 3 < frame.height())
        return std::nullopt;
    return area;
}

QSize displayFrameSize(const ProbeStream &video) {
    const int rotation = (video.rotationDegrees % 360 + 360) % 360;
    if (video.width <= 0 || video.height <= 0 || rotation % 90 != 0)
        return {};
    return rotation == 90 || rotation == 270 ? QSize(video.height, video.width)
                                             : QSize(video.width, video.height);
}

QString pictureCropFilter(const PictureArea &area) {
    return u"crop=%1:%2:%3:%4"_s.arg(area.width).arg(area.height).arg(area.x).arg(area.y);
}

std::optional<PictureArea> detectPictureArea(const ProbeResult &probe, const MediaProcess &media,
                                             std::optional<MediaError> *error) {
    if (error)
        error->reset();
    const auto video = selectPrimaryStream(probe, StreamType::Video);
    if (!video)
        return std::nullopt;
    const auto frame = displayFrameSize(*video);
    if (frame.isEmpty())
        return std::nullopt;
    QList<std::optional<CropBounds>> boxes;
    for (const auto &sample : pictureSamples(probe.durationMs)) {
        const auto args = buildCropDetectArgs(probe.inputPath, video->index, sample);
        if (args.isEmpty())
            return std::nullopt;
        const ProcessRequest request{.tool = u"ffmpeg"_s,
                                     .step = u"picture area"_s,
                                     .file = probe.inputPath,
                                     .args = args,
                                     .out = ProcessOutput::collect(4 * 1024 * 1024)};
        const auto result = media.run(request);
        if (!result.ok()) {
            const auto failure = processFailure(result, request, MediaFailure::Unreadable);
            media.logFailure(probe.inputPath, failure);
            if (error)
                *error = failure;
            return std::nullopt;
        }
        boxes.append(parseCropDetect(result.out));
    }
    return agreedPictureArea(boxes, frame);
}

} // namespace iput::core
