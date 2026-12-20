// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/music_video.h"

namespace iput::core {

TrackTags applyMusicVideoRules(TrackTags tags) {
    tags.kind = MediaKind::MusicVideo;
    tags.compilation = false;
    tags.album.clear();
    tags.albumArtists = tags.artists;
    tags.sortArtist.clear();
    tags.sortTitle.clear();
    tags.sortAlbum.clear();
    tags.sortAlbumArtist.clear();
    return tags;
}

} // namespace iput::core
