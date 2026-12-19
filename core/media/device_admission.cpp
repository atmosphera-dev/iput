// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/device_admission.h"
#include "media/compatibility.h"

#include <QFileInfo>
#include <QtEndian>
#include <glib-object.h>
#include <gpod/itdb.h>
#include <limits>
#include <memory>

namespace iput::core {
namespace {
std::optional<CoverDimensions> jpegDimensions(const QByteArray &bytes) {
    const auto *data = reinterpret_cast<const uchar *>(bytes.constData());
    const auto size = bytes.size();
    qsizetype pos = 2; // SOI has already been checked.
    while (pos < size && data[pos++] == 0xff) {
        while (pos < size && data[pos] == 0xff)
            ++pos; // Marker fill bytes.
        if (pos == size)
            break;
        const auto marker = data[pos++];
        if (marker == 0 || marker == 0xd9 || marker == 0xda) // Stuffed byte, EOI, or SOS.
            break;
        if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd8)) // TEM, RSTn, or SOI.
            continue;
        if (size - pos < 2)
            break;
        const auto length = qFromBigEndian<quint16>(data + pos);
        if (length < 2 || length > size - pos)
            break;
        if (marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 &&
            marker != 0xcc) {
            // Frame length includes its own two bytes and three bytes per component.
            if (length < 11 || data[pos + 7] == 0 || length != 8 + 3 * data[pos + 7])
                break;
            const auto height = qFromBigEndian<quint16>(data + pos + 3);
            const auto width = qFromBigEndian<quint16>(data + pos + 5);
            if (width && height)
                return CoverDimensions{width, height};
            break;
        }
        pos += length;
    }
    return std::nullopt;
}
} // namespace

std::optional<CoverDimensions> coverDimensions(const QByteArray &bytes) {
    if (bytes.startsWith("\xff\xd8"))
        return jpegDimensions(bytes);
    // Require the complete first chunk (length, type, 13 data bytes, CRC).
    if (bytes.size() < 33 || !bytes.startsWith("\x89PNG\r\n\x1a\n") ||
        QByteArrayView(bytes).sliced(12, 4) != "IHDR" ||
        qFromBigEndian<quint32>(bytes.constData() + 8) != 13)
        return std::nullopt;
    const auto width = qFromBigEndian<quint32>(bytes.constData() + 16);
    const auto height = qFromBigEndian<quint32>(bytes.constData() + 20);
    if (!width || !height)
        return std::nullopt;
    return CoverDimensions{width, height};
}

QString detail::attachDecodableArtwork(Itdb_Device *device, Itdb_Track *track, const QString &file,
                                       const QByteArray &artwork) {
    using namespace Qt::StringLiterals;
    const auto dimensions = coverDimensions(artwork);
    if (!dimensions)
        return u"Cover art could not be read"_s;
    constexpr quint32 maxSide = 10'000;
    constexpr quint64 maxArea = 40'000'000;
    const auto [width, height] = *dimensions;
    if (width > maxSide || height > maxSide || quint64(width) * height > maxArea)
        return u"Cover art is too large (%1 x %2); the limit is %3 px per side"_s.arg(width)
            .arg(height)
            .arg(maxSide);

    if (!itdb_track_set_thumbnails_from_data(
            track, reinterpret_cast<const guchar *>(artwork.constData()), artwork.size()))
        return u"Cannot decode cover art: %1"_s.arg(file);
    auto *image = itdb_thumb_to_pixbuf_at_size(device, track->artwork->thumbnail, -1, -1);
    if (!image)
        return u"Cannot decode cover art: %1"_s.arg(file);
    g_object_unref(image);
    return {};
}

QString deviceAdmission(const QString &file, const ProbeResult &probe, MediaKind kind,
                        const QByteArray &artwork) {
    using namespace Qt::StringLiterals;
    constexpr auto limit = std::numeric_limits<qint32>::max();
    if (probe.durationMs <= 0 || probe.durationMs > limit)
        return u"Track duration is missing or out of range"_s;
    if (kind != MediaKind::Music && kind != MediaKind::MusicVideo)
        return u"Unsupported media kind"_s;
    if (!file.isEmpty()) {
        const QFileInfo source(file);
        const auto suffix = source.suffix().toLower();
        if (!source.isAbsolute() || !source.isFile() || probe.sizeBytes <= 0 ||
            probe.sizeBytes > limit ||
            (kind == MediaKind::Music && !musicAudioFormatForSuffix(suffix)) ||
            (kind == MediaKind::MusicVideo && suffix != u"m4v"_s && suffix != u"mp4"_s))
            return u"Invalid iPod-ready media file: %1"_s.arg(file);
    }
    return deviceArtworkAdmission(file, artwork);
}

QString deviceArtworkAdmission(const QString &file, const QByteArray &artwork) {
    if (artwork.isEmpty())
        return {};
    const std::unique_ptr<Itdb_iTunesDB, decltype(&itdb_free)> db(itdb_new(), itdb_free);
    const std::unique_ptr<Itdb_Track, decltype(&itdb_track_free)> track(itdb_track_new(),
                                                                        itdb_track_free);
    return detail::attachDecodableArtwork(db->device, track.get(), file, artwork);
}

} // namespace iput::core
