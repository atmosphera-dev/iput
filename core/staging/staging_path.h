// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/track_tags.h"
#include "media/compatibility.h"

#include <QSet>
#include <QString>

namespace iput::core {

// occupiedPaths contains existing and reserved names relative to the staging root.
QString stagingPathFor(const TrackTags &tags, MediaKind kind,
                       const QSet<QString> &occupiedPaths = {},
                       MusicAudioFormat audioFormat = MusicAudioFormat::Mp3);
QString stagingPlaylistPath(const QString &name, const QSet<QString> &occupiedPaths);
bool isStagingPlaylistPath(const QString &path);

} // namespace iput::core
