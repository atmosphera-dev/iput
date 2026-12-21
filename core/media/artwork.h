// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/process_runner.h"

#include "model/track_tags.h"

#include <QByteArray>
#include <QSet>
#include <QString>

namespace iput::core {

enum class ArtworkKind { None, Embedded, File, VideoFrame };

struct ArtworkSource {
    ArtworkKind kind = ArtworkKind::None;
    QString path; // Sidecar for File; original media for VideoFrame.
};

// The caller supplies known regular sidecars as absolute paths and assesses embedded art.
ArtworkSource resolveArtworkSource(const QString &trackPath, MediaKind kind, bool hasEmbeddedArt,
                                   const QSet<QString> &sidecars = {});
QByteArray readArtworkCover(const QString &trackPath, MediaKind kind, const QByteArray &embedded);
// A non-empty deviceMount identifies sidecars by their reconnect-stable device identity.
QString artworkSidecarGeneration(const QString &trackPath, const QString &deviceMount = {});
QString cacheArtworkThumbnail(const QString &cacheDirectory, const QByteArray &cover,
                              const MediaProcess &media = {}, const QString &source = {});

} // namespace iput::core
