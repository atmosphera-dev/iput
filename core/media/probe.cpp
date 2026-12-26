// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/probe.h"
#include "media/mp4_boxes.h"
#include "media/primary_stream.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <set>
#include <QRegularExpression>
#include <QtEndian>
#include <taglib/mpegfile.h>
#include <taglib/mpegheader.h>
#include <taglib/mpegproperties.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <utility>

namespace iput::core {

std::optional<Mp4Box> readMp4Box(QFile &file, qint64 start, qint64 end) {
    if (end - start < 8 || !file.seek(start))
        return std::nullopt;
    const auto header = file.read(8);
    if (header.size() != 8)
        return std::nullopt;
    quint64 size = qFromBigEndian<quint32>(header.constData());
    qint64 head = 8;
    if (size == 1) {
        const auto extended = file.read(8);
        if (extended.size() != 8)
            return std::nullopt;
        size = qFromBigEndian<quint64>(extended.constData());
        head = 16;
    } else if (size == 0) {
        size = static_cast<quint64>(end - start);
    }
    if (size < quint64(head) || size > quint64(end - start))
        return std::nullopt;
    return Mp4Box{header.mid(4), start + head, start + static_cast<qint64>(size)};
}

namespace {

using namespace Qt::StringLiterals;

QString text(const QJsonObject &object, const char *key) {
    return object.value(QString::fromLatin1(key)).toString();
}

qint64 integer(const QJsonObject &object, const char *key, qint64 fallback = 0) {
    const auto value = object.value(QString::fromLatin1(key));
    bool ok = false;
    const auto n = value.toString().toLongLong(&ok);
    return ok ? n : value.toInteger(fallback);
}

int smallInteger(const QJsonObject &object, const char *key, int fallback = 0) {
    const auto n = integer(object, key, fallback);
    return n >= std::numeric_limits<int>::min() && n <= std::numeric_limits<int>::max()
               ? static_cast<int>(n)
               : fallback;
}

double number(const QJsonObject &object, const char *key) {
    const auto value = object.value(QString::fromLatin1(key));
    return value.isString() ? value.toString().toDouble() : value.toDouble();
}

Ratio ratio(const QString &value, QChar separator) {
    const auto parts = value.split(separator);
    if (parts.size() != 2)
        return {};
    bool numOk, denOk;
    const int num = parts[0].toInt(&numOk);
    const int den = parts[1].toInt(&denOk);
    return numOk && denOk && num > 0 && den > 0 ? Ratio{num, den} : Ratio{};
}

int rotation(const QJsonObject &object) {
    const auto tags = object.value(u"tags"_s).toObject();
    for (const auto &entry : object.value(u"side_data_list"_s).toArray()) {
        const auto side = entry.toObject();
        if (side.contains(u"rotation"_s))
            return smallInteger(side, "rotation");
    }
    return smallInteger(tags, "rotate");
}

ProbeStream parseStream(const QJsonObject &object) {
    ProbeStream stream;
    const auto type = text(object, "codec_type");
    if (type == u"audio"_s)
        stream.type = StreamType::Audio;
    else if (type == u"video"_s)
        stream.type = StreamType::Video;
    stream.index = smallInteger(object, "index", -1);
    stream.codec = text(object, "codec_name");
    stream.profile = text(object, "profile");
    const auto disposition = object.value(u"disposition"_s).toObject();
    stream.isDefault = integer(disposition, "default") == 1;
    stream.attachedPicture = integer(disposition, "attached_pic") == 1;
    stream.bitRate = integer(object, "bit_rate");
    stream.peakBitRate = integer(object, "max_bit_rate");
    stream.width = smallInteger(object, "width");
    stream.height = smallInteger(object, "height");
    stream.level = smallInteger(object, "level");
    stream.pixelFormat = text(object, "pix_fmt");
    stream.rotationDegrees = rotation(object);
    const Ratio sar = ratio(text(object, "sample_aspect_ratio"), u':');
    stream.sampleAspectRatio = sar;
    const auto order = text(object, "field_order");
    if (order == u"progressive"_s)
        stream.fieldOrder = FieldOrder::Progressive;
    else if (order == u"tt"_s || order == u"bb"_s || order == u"tb"_s || order == u"bt"_s)
        stream.fieldOrder = FieldOrder::Interlaced;
    const int bFrames = smallInteger(object, "has_b_frames", -1);
    if (bFrames >= 0)
        stream.hasBFrames = bFrames > 0;
    stream.channels = smallInteger(object, "channels");
    stream.channelLayout = text(object, "channel_layout");
    stream.sampleRate = smallInteger(object, "sample_rate");
    return stream;
}

Container classifyContainer(const QJsonObject &format) {
    const auto formats = text(format, "format_name").split(u',', Qt::SkipEmptyParts);
    if (formats.contains(u"mp3"_s))
        return Container::Mp3;
    if (formats.contains(u"mp4"_s) &&
        text(format.value(u"tags"_s).toObject(), "major_brand").trimmed() != u"qt"_s)
        return Container::Mp4;
    return formats.isEmpty() ? Container::Unknown : Container::Other;
}

qint64 durationMs(const QJsonObject &format, const QJsonArray &objects, const ProbeResult &parsed) {
    double duration = 0;
    for (const auto type : {StreamType::Video, StreamType::Audio}) {
        const auto primary = selectPrimaryStream(parsed, type);
        if (!primary)
            continue;
        for (const auto &entry : objects) {
            const auto obj = entry.toObject();
            if (integer(obj, "index", -1) != primary->index)
                continue;
            double seconds = number(obj, "duration");
            const Ratio base = ratio(text(obj, "time_base"), u'/');
            if (!(seconds > 0) && base.denominator > 0)
                seconds = double(integer(obj, "duration_ts")) * base.numerator / base.denominator;
            if (std::isfinite(seconds))
                duration = qMax(duration, seconds);
            break;
        }
    }
    if (duration <= 0)
        duration = number(format, "duration");
    return duration > 0 && duration < double(std::numeric_limits<qint64>::max()) / 1000
               ? qRound64(duration * 1000)
               : 0;
}

struct Mp4Boxes {
    bool moov = false;
    bool mdat = false;
    bool fastStart = false;
    bool mvhd0 = false;
    bool hasSamples = false;
    bool protectedOrFragmented = false;
};

bool walkBoxes(QFile &file, qint64 start, qint64 end, Mp4Boxes &result,
               const QByteArray &parent = {}) {
    while (start < end) {
        const auto box = readMp4Box(file, start, end);
        if (!box)
            return false;
        const auto &[type, boxPayload, next] = *box;
        auto payload = boxPayload;
        if (parent.isEmpty() && type == "moov") {
            if (result.moov)
                return false;
            result.moov = true;
            result.fastStart = !result.mdat;
        } else if (parent.isEmpty() && type == "mdat") {
            result.mdat = true;
        } else if (parent == "moov" && type == "mvhd") {
            result.mvhd0 = next - payload >= 100 && file.read(1) == QByteArray(1, '\0');
        }
        if (type == "moof" || type == "mvex" || type == "pssh" || type == "encv" ||
            type == "enca" || type == "drms" || type == "drmi")
            result.protectedOrFragmented = true;
        if (parent == "stsd")
            result.hasSamples = true;

        const bool sampleTable = parent == "stbl" && type == "stsd";
        if (sampleTable) {
            if (next - payload < 8)
                return false;
            payload += 8; // FullBox flags and entry count before the sample descriptions.
        }
        if (((parent.isEmpty() && type == "moov") || (parent == "moov" && type == "trak") ||
             (parent == "trak" && type == "mdia") || (parent == "mdia" && type == "minf") ||
             (parent == "minf" && type == "stbl") || sampleTable) &&
            !walkBoxes(file, payload, next, result, type))
            return false;
        start = next;
    }
    return true;
}

std::optional<Mp4Boxes> inspectMp4(const QString &path) {
    QFile file(path);
    Mp4Boxes boxes;
    if (!file.open(QIODevice::ReadOnly) || !walkBoxes(file, 0, file.size(), boxes))
        return std::nullopt;
    return boxes;
}

enum class ProbeOutput { Strict, ContainerMetadata };

std::optional<QByteArray> ffprobe(const MediaProcess &media, const QString &step,
                                  const QString &path, const QStringList &args, int timeout,
                                  ProcessOutput capture, std::optional<MediaError> &error,
                                  ProbeOutput output = ProbeOutput::Strict) {
    const ProcessRequest request{.tool = u"ffprobe"_s,
                                 .step = step,
                                 .file = path,
                                 .args = QStringList{u"-protocol_whitelist"_s, u"file"_s} + args,
                                 .out = std::move(capture),
                                 .idleMs = timeout};
    auto result = media.run(request);
    const auto detail = QString::fromLocal8Bit(result.err).trimmed();
    if (result.ok() &&
        (detail.isEmpty() ||
         (output == ProbeOutput::ContainerMetadata && onlySkippedGeobDiagnostic(detail) &&
          parseProbeJson(result.out).container == Container::Mp3)))
        return std::move(result.out);
    if (result.ok())
        result.status = ProcessStatus::ExitFailure;
    error = processFailure(result, request, MediaFailure::Unreadable);
    return std::nullopt;
}

void readMpegProperties(ProbeResult &parsed, const ProbeStream &primary) {
    const auto nativePath = QFile::encodeName(parsed.inputPath);
    const TagLib::MPEG::File file(nativePath.constData());
    const auto *properties = file.audioProperties();
    if (!file.isValid() || !properties || properties->sampleRate() <= 0)
        return;
    for (auto &stream : parsed.streams) {
        if (stream.index != primary.index)
            continue;
        switch (properties->version()) {
        case TagLib::MPEG::Header::Version1:
            stream.mpegVersion = MpegVersion::V1;
            break;
        case TagLib::MPEG::Header::Version2:
            stream.mpegVersion = MpegVersion::V2;
            break;
        case TagLib::MPEG::Header::Version2_5:
            stream.mpegVersion = MpegVersion::V2_5;
            break;
        default:
            break;
        }
        stream.mpegLayer = properties->layer();
        break;
    }
}

Ratio rateFromPeriod(qint64 ticks, Ratio timeBase) {
    if (ticks <= 0 || timeBase.numerator <= 0 || timeBase.denominator <= 0 ||
        ticks > std::numeric_limits<qint64>::max() / timeBase.numerator)
        return {};
    const qint64 period = ticks * timeBase.numerator;
    // Allow one tick of timestamp quantization around 30 fps, on fine time bases only.
    if (timeBase.numerator * 1000LL <= timeBase.denominator &&
        period * 30.L < timeBase.denominator &&
        (period + static_cast<long double>(timeBase.numerator)) * 30 >= timeBase.denominator)
        return {30, 1};
    const qint64 divisor = std::gcd(qint64(timeBase.denominator), period);
    if (period / divisor > std::numeric_limits<int>::max())
        return {};
    return {static_cast<int>(timeBase.denominator / divisor), static_cast<int>(period / divisor)};
}

qint64 timestampDelta(qint64 previous, qint64 next) {
    if (next <= previous || (previous < 0 && next > std::numeric_limits<qint64>::max() + previous))
        return 0;
    return next - previous;
}

qint64 shortestInterval(const QList<qint64> &timestamps) {
    qint64 shortest = std::numeric_limits<qint64>::max();
    for (qsizetype i = 1; i < timestamps.size(); ++i) {
        const auto delta = timestampDelta(timestamps[i - 1], timestamps[i]);
        if (delta == 0)
            return 0;
        shortest = qMin(shortest, delta);
    }
    return timestamps.size() >= 2 ? shortest : 0;
}

// nullopt means timing fields are absent; zero means present but invalid.
std::optional<qint64> packetPeriod(const QByteArray &packetOutput) {
    QList<qint64> pts, dts, durations;
    qsizetype count = 0;
    for (const auto &line : packetOutput.split('\n')) {
        if (line != "packet" && !line.startsWith("packet|"))
            continue;
        ++count;
        for (const auto &field : line.split('|')) {
            const auto sep = field.indexOf('=');
            const auto key = field.first(qMax<qsizetype>(0, sep));
            auto *values = key == "pts"        ? &pts
                           : key == "dts"      ? &dts
                           : key == "duration" ? &durations
                                               : nullptr;
            if (!values)
                continue;
            const auto value = field.sliced(sep + 1).trimmed();
            if (value == "N/A")
                continue;
            bool ok;
            const auto ticks = value.toLongLong(&ok);
            if (!ok)
                return 0;
            if (values != &durations || ticks > 0)
                values->append(ticks);
        }
    }
    // Presentation order matters for VFR, and can differ from demux order with B-frames.
    if (count >= 2 && pts.size() == count) {
        std::sort(pts.begin(), pts.end());
        return shortestInterval(pts);
    }
    if (count >= 2 && dts.size() == count)
        return shortestInterval(dts);
    if (count >= 2 && durations.size() == count)
        return *std::min_element(durations.cbegin(), durations.cend());
    return std::nullopt;
}

// Store numeric PTS in presentation order rather than collecting stdout. Only nearest
// neighbors can affect the minimum; DTS and decoded-frame timestamps arrive in order.
struct OrderedTiming {
    qsizetype count = 0;
    qint64 last = 0, shortest = std::numeric_limits<qint64>::max();
    void add(qint64 ticks) {
        if (count++)
            shortest = qMin(shortest, timestampDelta(last, ticks));
        last = ticks;
    }
    qint64 period() const { return count < 2 ? 0 : shortest; }
};

constexpr qsizetype maxCadenceRecords = 500000;

struct PacketTiming {
    std::set<qint64> pts;
    qsizetype ptsCount = 0, count = 0, durationCount = 0;
    OrderedTiming dts;
    qint64 duration = std::numeric_limits<qint64>::max();
    bool invalid = false;

    ProcessStatus add(const QByteArray &line) {
        if (line != "packet" && !line.startsWith("packet|"))
            return ProcessStatus::Ok;
        if (++count > maxCadenceRecords)
            return ProcessStatus::OutputTooLarge;
        if (invalid)
            return ProcessStatus::Ok;
        bool seenPts = false, seenDts = false, seenDuration = false;
        for (const auto &field : line.split('|')) {
            const auto sep = field.indexOf('=');
            const auto key = field.first(qMax<qsizetype>(0, sep));
            if (key != "pts" && key != "dts" && key != "duration")
                continue;
            auto &seen = key == "pts" ? seenPts : key == "dts" ? seenDts : seenDuration;
            if (std::exchange(seen, true)) {
                invalid = true;
                break;
            }
            const auto value = field.sliced(sep + 1).trimmed();
            if (value == "N/A")
                continue;
            bool ok;
            const auto ticks = value.toLongLong(&ok);
            if (!ok) {
                invalid = true;
                break;
            }
            if (key == "pts") {
                pts.insert(ticks);
                ++ptsCount;
            } else if (key == "dts") {
                dts.add(ticks);
            } else if (ticks > 0) {
                ++durationCount;
                duration = qMin(duration, ticks);
            }
        }
        return ProcessStatus::Ok;
    }
    std::optional<qint64> period() const {
        if (invalid)
            return 0;
        if (count >= 2 && ptsCount == count) {
            if (pts.size() != size_t(count))
                return 0;
            OrderedTiming ordered;
            for (const auto ptsValue : pts)
                ordered.add(ptsValue);
            return ordered.period();
        }
        if (count >= 2 && dts.count == count)
            return dts.period();
        if (count >= 2 && durationCount == count)
            return duration;
        return std::nullopt;
    }
};

struct FrameTiming {
    OrderedTiming timing;
    qsizetype count = 0;
    bool invalid = false;
    ProcessStatus add(const QByteArray &line) {
        if (line != "frame" && !line.startsWith("frame|"))
            return ProcessStatus::Ok;
        if (++count > maxCadenceRecords)
            return ProcessStatus::OutputTooLarge;
        if (line == "frame")
            invalid = true;
        if (invalid || !line.startsWith("frame|"))
            return ProcessStatus::Ok;
        constexpr auto prefix = "frame|best_effort_timestamp=";
        bool ok = false;
        if (line.startsWith(prefix)) {
            const auto ticks = line.mid(sizeof("frame|best_effort_timestamp=") - 1)
                                   .split('|')
                                   .first()
                                   .toLongLong(&ok);
            if (ok)
                timing.add(ticks);
        }
        invalid = !ok;
        return ProcessStatus::Ok;
    }
    qint64 period() const { return invalid ? 0 : timing.period(); }
};

void readVideoCadence(ProbeResult &parsed, const ProbeStream &primary, const QByteArray &json,
                      const MediaProcess &media, std::optional<MediaError> &error,
                      const QString &purpose) {
    const auto objects = QJsonDocument::fromJson(json).object().value(u"streams"_s).toArray();
    for (const auto &entry : objects) {
        const auto obj = entry.toObject();
        if (integer(obj, "index", -1) != primary.index)
            continue;
        const QStringList selector{u"-v"_s, u"error"_s, u"-select_streams"_s,
                                   QString::number(primary.index)};
        const QStringList input{u"-of"_s, u"compact=p=1:nk=0"_s, u"-i"_s, parsed.inputPath};
        PacketTiming packetTiming;
        const auto packets = ffprobe(
            media, purpose + u"packets"_s, parsed.inputPath,
            selector +
                QStringList{u"-show_packets"_s, u"-show_entries"_s, u"packet=pts,dts,duration"_s} +
                input,
            120000, ProcessOutput::lines([&](const auto &line) { return packetTiming.add(line); }),
            error);
        if (!packets)
            return;
        const auto timeBase = ratio(text(obj, "time_base"), u'/');
        const auto packetPeriod = packetTiming.period();
        Ratio cadence = rateFromPeriod(packetPeriod.value_or(0), timeBase);
        if (cadence.denominator == 0 && !packetPeriod) {
            FrameTiming frameTiming;
            const auto frames = ffprobe(media, purpose + u"frames"_s, parsed.inputPath,
                                        selector +
                                            QStringList{u"-show_frames"_s, u"-show_entries"_s,
                                                        u"frame=best_effort_timestamp"_s} +
                                            input,
                                        120000, ProcessOutput::lines([&](const auto &line) {
                                            return frameTiming.add(line);
                                        }),
                                        error);
            if (frames)
                cadence = rateFromPeriod(frameTiming.period(), timeBase);
        }
        for (auto &stream : parsed.streams)
            if (stream.index == primary.index)
                stream.maxFrameRate = cadence;
        return;
    }
}

} // namespace

ProbeResult parseProbeJson(const QByteArray &json) {
    const auto root = QJsonDocument::fromJson(json).object();
    const auto format = root.value(u"format"_s).toObject();
    const auto objects = root.value(u"streams"_s).toArray();
    ProbeResult result;
    result.inputPath = text(format, "filename");
    result.container = classifyContainer(format);
    result.sizeBytes = qMax<qint64>(0, integer(format, "size"));
    bool hasMovingVideo = false;
    for (const auto &entry : objects) {
        auto stream = parseStream(entry.toObject());
        if (stream.index < 0)
            continue;
        hasMovingVideo |= stream.type == StreamType::Video && !stream.attachedPicture &&
                          stream.codec != u"mjpeg"_s && stream.codec != u"png"_s;
        result.streams.append(stream);
    }
    if (hasMovingVideo && result.container == Container::Mp4) {
        for (auto &stream : result.streams)
            stream.auxiliaryStill = stream.type == StreamType::Video && stream.codec == u"mjpeg"_s;
    }
    result.durationMs = durationMs(format, objects, result);
    return result;
}

Ratio measureFrameRate(const QByteArray &frameTimestamps, Ratio timeBase) {
    if (timeBase.numerator <= 0 || timeBase.denominator <= 0)
        return {};
    std::optional<qint64> previous;
    std::optional<qint64> shortest;
    constexpr auto prefix = "frame|best_effort_timestamp=";
    for (const auto &line : frameTimestamps.split('\n')) {
        if (line == "frame")
            return {};
        if (!line.startsWith("frame|"))
            continue;
        if (!line.startsWith(prefix))
            return {};
        bool ok;
        const auto ts =
            line.mid(sizeof("frame|best_effort_timestamp=") - 1).split('|').first().toLongLong(&ok);
        if (!ok || (previous && ts <= *previous))
            return {};
        if (previous) {
            const auto delta = timestampDelta(*previous, ts);
            if (delta == 0)
                return {};
            shortest = qMin(shortest.value_or(delta), delta);
        }
        previous = ts;
    }
    return rateFromPeriod(shortest.value_or(0), timeBase);
}

Ratio measurePacketFrameRate(const QByteArray &packetOutput, Ratio timeBase) {
    return rateFromPeriod(packetPeriod(packetOutput).value_or(0), timeBase);
}

bool hasClassicMp4Layout(const QString &path) {
    const auto boxes = inspectMp4(path);
    return boxes && boxes->fastStart && boxes->mvhd0 && boxes->mdat && boxes->hasSamples &&
           !boxes->protectedOrFragmented;
}

bool onlySkippedGeobDiagnostic(const QString &detail) {
    // FFmpeg reports the bad BOM and then explicitly confirms the optional object was skipped.
    // Since 9.1 it starts each message with the demuxer's name and address.
    // Do not accept an unpaired BOM, or any other diagnostic in the same output.
    static const QRegularExpression geob(
        u"\\A(?:(?<context>(?:\\[mp3 @ 0x[0-9a-fA-F]+\\] )?)"
        u"Incorrect BOM value: 0x[0-9a-fA-F]{1,4}\\r?\\n"
        u"\\k<context>Error reading frame GEOB, skipped(?:\\r?\\n|\\z))+\\z"_s);
    return geob.match(detail).hasMatch();
}

ProbeResult probeMedia(const QString &path, std::optional<MediaError> &error,
                       const MediaProcess &media, const QString &purpose) {
    error.reset();
    const QFileInfo info(path);
    if (path.contains(u'\0') || !info.isFile()) {
        error = MediaError{MediaFailure::Unreadable, u"Not a regular local media file"_s};
        return {};
    }
    const QString absolutePath = info.absoluteFilePath();
    const auto step = purpose.isEmpty() ? QString{} : purpose + u' ';
    const auto json =
        ffprobe(media, step + u"metadata"_s, absolutePath,
                {u"-v"_s, u"error"_s, u"-of"_s, u"json"_s, u"-show_streams"_s, u"-show_format"_s,
                 u"-i"_s, absolutePath},
                30000, ProcessOutput::collect(), error, ProbeOutput::ContainerMetadata);
    if (!json)
        return {};
    auto result = parseProbeJson(*json);
    result.inputPath = absolutePath;
    result.sizeBytes = info.size();
    if (result.container == Container::Unknown)
        error = MediaError{MediaFailure::UnsupportedContainer,
                           u"No container information from ffprobe"_s};
    if (result.container == Container::Mp3) {
        if (const auto audio = selectPrimaryStream(result, StreamType::Audio))
            readMpegProperties(result, *audio);
    } else {
        if (result.container == Container::Mp4) {
            const auto boxes = inspectMp4(absolutePath);
            if (boxes)
                result.ordinaryUnencryptedMp4 = boxes->moov && boxes->mdat && boxes->hasSamples &&
                                                !boxes->protectedOrFragmented;
        }
        if (const auto video = selectPrimaryStream(result, StreamType::Video))
            readVideoCadence(result, *video, *json, media, error, step);
    }
    return result;
}

ProbeResult runProbe(const QString &path, QString *error, const MediaProcess &media,
                     const QString &purpose) {
    std::optional<MediaError> failure;
    auto result = probeMedia(path, failure, media, purpose);
    if (error)
        *error = failure ? userReason(failure->kind, MediaOperation::Inspect) : QString{};
    return result;
}

} // namespace iput::core
