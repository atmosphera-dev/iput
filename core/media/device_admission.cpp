// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/device_admission.h"
#include "media/compatibility.h"

#include <QFileInfo>
#include <glib-object.h>
#include <gpod/itdb.h>
#include <limits>
#include <memory>

namespace iput::core {
bool detail::attachDecodableArtwork(Itdb_Device *device, Itdb_Track *track,
                                    const QByteArray &artwork) {
    if (artwork.isEmpty() ||
        !itdb_track_set_thumbnails_from_data(
            track, reinterpret_cast<const guchar *>(artwork.constData()), artwork.size()))
        return false;
    auto *image = itdb_thumb_to_pixbuf_at_size(device, track->artwork->thumbnail, -1, -1);
    if (!image)
        return false;
    g_object_unref(image);
    return true;
}

namespace {
bool decodableArtwork(const QByteArray &artwork) {
    const std::unique_ptr<Itdb_iTunesDB, decltype(&itdb_free)> db(itdb_new(), itdb_free);
    const std::unique_ptr<Itdb_Track, decltype(&itdb_track_free)> track(itdb_track_new(),
                                                                        itdb_track_free);
    return detail::attachDecodableArtwork(db->device, track.get(), artwork);
}
} // namespace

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
    using namespace Qt::StringLiterals;
    return !artwork.isEmpty() && !decodableArtwork(artwork)
               ? u"Cannot decode cover art: %1"_s.arg(file)
               : QString{};
}

} // namespace iput::core
