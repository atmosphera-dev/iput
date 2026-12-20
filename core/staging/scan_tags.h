// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/track_tags.h"

#include <QJsonArray>
#include <QJsonObject>
#include <optional>
#include <type_traits>

namespace iput::core::detail {

template <typename Tags, typename Visit> void scanTagFields(Tags &tags, Visit visit) {
    visit("title", tags.title);
    visit("artists", tags.artists);
    visit("album", tags.album);
    visit("albumArtists", tags.albumArtists);
    visit("track", tags.trackNumber);
    visit("disc", tags.discNumber);
    visit("compilation", tags.compilation);
    visit("sortArtist", tags.sortArtist);
    visit("sortTitle", tags.sortTitle);
    visit("sortAlbum", tags.sortAlbum);
    visit("sortAlbumArtist", tags.sortAlbumArtist);
    visit("kind", tags.kind);
    visit("genre", tags.genre);
    visit("fromYouTube", tags.fromYouTube);
}

inline QJsonObject encodeScanTags(const TrackTags &tags) {
    QJsonObject object;
    scanTagFields(tags, [&](const char *key, const auto &value) {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, QStringList>)
            object.insert(QLatin1StringView(key), QJsonArray::fromStringList(value));
        else if constexpr (std::is_same_v<T, MediaKind>)
            object.insert(QLatin1StringView(key), int(value));
        else
            object.insert(QLatin1StringView(key), value);
    });
    return object;
}

inline std::optional<TrackTags> decodeScanTags(const QJsonObject &object) {
    TrackTags tags;
    scanTagFields(tags, [&](const char *key, auto &field) {
        const auto value = object.value(QLatin1StringView(key));
        using T = std::decay_t<decltype(field)>;
        if constexpr (std::is_same_v<T, QStringList>) {
            for (const auto &entry : value.toArray())
                field.append(entry.toString());
        } else if constexpr (std::is_same_v<T, QString>) {
            field = value.toString();
        } else if constexpr (std::is_same_v<T, bool>) {
            field = value.toBool();
        } else if constexpr (std::is_same_v<T, MediaKind>) {
            field = value.toInt() == int(MediaKind::MusicVideo) ? MediaKind::MusicVideo
                                                                : MediaKind::Music;
        } else {
            field = value.toInt();
        }
    });
    return object == encodeScanTags(tags) ? std::optional(tags) : std::nullopt;
}

} // namespace iput::core::detail
