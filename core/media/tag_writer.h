// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/media_failure.h"
#include "model/probe_result.h"
#include "model/track_tags.h"

#include <QByteArray>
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
