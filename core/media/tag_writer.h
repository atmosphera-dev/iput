// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/media_failure.h"
#include "model/probe_result.h"
#include "model/track_tags.h"

#include <QByteArray>
#include <functional>
#include <optional>

namespace iput::core {

enum class CoverFormat { Unknown, Jpeg, Png };
struct ArtworkIntent {
    enum Mode { Preserve, Replace, Remove } mode = Preserve;
    QByteArray bytes;
};

struct ReadTagsResult {
    TrackTags tags;
    QByteArray cover;
    int mp4MediaType = 0;
};

struct TagPatch {
    std::optional<QString> title, album, genre;
    std::optional<QStringList> artists, albumArtists;
    std::optional<int> trackNumber, discNumber;
    ArtworkIntent artwork;
};

Container patchableTagContainer(const QString &path);
// Only publishes a verified copy of the exact generation identified by expectedHash.
// beforePublish is the worker's last cancellation checkpoint.
std::optional<MediaError> patchMediaTags(const QString &path, const QByteArray &expectedHash,
                                         const TagPatch &patch,
                                         const std::function<bool()> &beforePublish = {});

CoverFormat coverFormat(const QByteArray &bytes);
std::optional<ReadTagsResult> readTags(const QString &path,
                                       Container container = Container::Unknown);
// Edits in place. Only call this on a private working copy, never a library original.
bool writeTags(const QString &path, const TrackTags &tags, const QByteArray &cover = {});
// Empty cover explicitly clears existing embedded artwork.
bool writeTagsReplacingCover(const QString &path, const TrackTags &tags, const QByteArray &cover);
bool writeTagsWithArtwork(const QString &path, const TrackTags &tags, const ArtworkIntent &artwork);
std::optional<MediaError> writeMediaTags(const QString &path, const TrackTags &tags,
                                         const ArtworkIntent &artwork);
bool tagsMatch(const TrackTags &actual, const TrackTags &expected);

} // namespace iput::core
