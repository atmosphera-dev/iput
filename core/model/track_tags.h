// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QStringList>

namespace iput::core {

enum class MediaKind { Music = 1, MusicVideo = 32 };

inline QString joinCredits(const QStringList &credits) {
    return credits.join(QStringLiteral(", "));
}

inline QStringList singleCredit(const QString &credit) {
    return credit.isEmpty() ? QStringList{} : QStringList{credit};
}

struct TrackTags {
    QString title;
    QStringList artists;
    QString album;
    QStringList albumArtists;
    int trackNumber = 0;
    int discNumber = 0;
    bool compilation = false;
    QString sortArtist;
    QString sortTitle;
    QString sortAlbum;
    QString sortAlbumArtist;
    MediaKind kind = MediaKind::Music;
    QString genre;
    bool fromYouTube = false;

    bool operator==(const TrackTags &) const = default;

    QString artist() const { return joinCredits(artists); }
    QString albumArtist() const { return joinCredits(albumArtists); }
};

} // namespace iput::core
