// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

namespace iput::core {

enum class MediaKind { Music = 1, MusicVideo = 32 };

struct TrackTags {
    QString title;
    QString artist;
    QString album;
    QString albumArtist;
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
};

} // namespace iput::core
