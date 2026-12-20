// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/process_runner.h"

#include "model/track_tags.h"

#include <QByteArrayView>
#include <QMap>
#include <QStringList>

namespace iput::core {

using ArtistAliases = QMap<QString, QString>;

struct CleanupInput {
    TrackTags tags;
    QString fileName;
    ArtistAliases artistAliases;
    QByteArray cover;
};

enum class InfoIssue { Title, Artist, SuspiciousArtist, Cover };

struct CleanupProposal {
    TrackTags tags;
    QByteArray cover;
    QStringList changedFields;
    QStringList warnings;
    bool needsInfo = false;
    QString needsInfoReason;
    QList<InfoIssue> infoIssues;
};

class CleanupProvider {
public:
    virtual ~CleanupProvider() = default;
    virtual CleanupProposal propose(const CleanupInput &input) const = 0;
};

class DeterministicCleanup final : public CleanupProvider {
public:
    CleanupProposal propose(const CleanupInput &input) const override;
};

QString stripTransportChars(QString text);
bool isYouTubeVideoId(QStringView stem);
TrackTags parseMetadataFromFilename(const QString &fileName, MediaKind kind);
QString cleanArtist(const QString &rawArtist, const ArtistAliases &aliases,
                    QStringList *warnings = nullptr);
QString cleanTitle(const QString &rawTitle, const QString &artist);
bool isYouTubeCategoryGenre(QStringView genre, bool fromYouTube = false);
enum class CleanupSurface { Staging, Library };
CleanupProposal cleanTrackTags(const CleanupInput &input,
                               CleanupSurface surface = CleanupSurface::Staging,
                               std::optional<bool> hasUsableCover = {});
bool isDummyCoverDigest(QByteArrayView sha256);
bool isDummyCoverHash(QByteArrayView bytes);
QByteArray normalizeCoverArt(const QByteArray &bytes, int maxDim, const QString &workDir);
QByteArray normalizeCoverArtWithProcess(const QByteArray &bytes, int maxDim, const QString &workDir,
                                        const MediaProcess &media, const QString &source,
                                        std::optional<MediaError> &error);

} // namespace iput::core
