// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/process_runner.h"
#include "model/probe_result.h"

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
// One resolver for browsing and writing: embedded, sidecar, then video frame.
QByteArray readArtworkCover(const QString &trackPath, MediaKind kind, const QByteArray &embedded,
                            const MediaProcess &media = {}, const QString &cacheDirectory = {},
                            const ProbeResult *probe = nullptr, bool defer = true,
                            std::optional<MediaError> *error = nullptr);

// Worker-local, like MediaChildScope. Publish placeholder rows before completing
// these owned tasks, then notify through the worker's normal change callback.
class ArtworkLookupScope {
public:
    ArtworkLookupScope();
    ~ArtworkLookupScope();
    ArtworkLookupScope(const ArtworkLookupScope &) = delete;
    ArtworkLookupScope &operator=(const ArtworkLookupScope &) = delete;
    bool complete();
    bool hasPending() const { return !m_tasks.isEmpty(); }
    void enqueue(const QString &key, std::function<bool()> task);

private:
    ArtworkLookupScope *m_previous;
    QSet<QString> m_keys;
    QList<std::function<bool()>> m_tasks;
};
// A non-empty deviceMount identifies sidecars by their reconnect-stable device identity.
QString artworkSidecarGeneration(const QString &trackPath, const QString &deviceMount = {});
QString sourceArtworkGeneration(const QString &trackPath);
QString cacheArtworkThumbnail(const QString &cacheDirectory, const QByteArray &cover,
                              const MediaProcess &media = {}, const QString &source = {});

} // namespace iput::core
