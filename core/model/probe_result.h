// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QString>
#include <QtGlobal>
#include <optional>

namespace iput::core {

enum class Container { Unknown, Mp3, Mp4, Other };
enum class StreamType { Other, Video, Audio };
enum class FieldOrder { Unknown, Progressive, Interlaced };
enum class MpegVersion { Unknown, V1, V2, V2_5 };

struct Ratio {
    int numerator = 0;
    int denominator = 0;
    bool operator==(const Ratio &) const = default;
};

struct ProbeStream {
    int index = -1; // Global ffprobe stream index.
    StreamType type = StreamType::Other;
    QString codec;
    QString profile;
    bool isDefault = false;
    bool attachedPicture = false;
    bool auxiliaryStill = false; // For an unflagged still identified by the probe/caller.
    qint64 bitRate = 0;

    int width = 0;
    int height = 0;
    Ratio sampleAspectRatio{1, 1};
    int rotationDegrees = 0;
    Ratio maxFrameRate; // Verified cadence, not a guessed time-base rate or a VFR average.
    int level = 0;
    QString pixelFormat;
    FieldOrder fieldOrder = FieldOrder::Unknown;
    std::optional<bool> hasBFrames;
    qint64 peakBitRate = 0;

    int channels = 0;
    QString channelLayout;
    int sampleRate = 0;
    MpegVersion mpegVersion = MpegVersion::Unknown; // Only set for valid standard MPEG headers.
    int mpegLayer = 0;
    bool operator==(const ProbeStream &) const = default;
};

struct ProbeResult {
    QString inputPath;
    Container container = Container::Unknown;
    qint64 sizeBytes = 0;
    qint64 durationMs = 0;
    std::optional<bool> ordinaryUnencryptedMp4;
    QList<ProbeStream> streams;
    // ffprobe listed every stream and said of each what it is. Without that, a stream that isn't
    // here or isn't marked may still be there. Caches don't keep this.
    bool streamsStated = false;
    bool operator==(const ProbeResult &) const = default;
};

} // namespace iput::core
