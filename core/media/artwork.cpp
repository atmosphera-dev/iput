// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/artwork.h"

#include <QRegularExpression>

namespace iput::core {

ArtworkSource resolveArtworkSource(const QString &trackPath, MediaKind kind, bool hasEmbeddedArt,
                                   const QSet<QString> &sidecars) {
    if (hasEmbeddedArt)
        return {ArtworkKind::Embedded, {}};

    if (!trackPath.startsWith(u'/') || trackPath.endsWith(u'/') || trackPath.contains(u'\0'))
        return {};

    const QString cover = QStringLiteral("cover.jpg");
    const QString directory = trackPath.left(trackPath.lastIndexOf(u'/'));
    for (const QString &name : {cover, QStringLiteral("folder.jpg"), QStringLiteral("front.jpg")}) {
        const QString path = directory + u'/' + name;
        if (sidecars.contains(path))
            return {ArtworkKind::File, path};
    }

    static const QRegularExpression discFolder(QStringLiteral("\\A(?:CD|Disc) [0-9]+\\z"),
                                               QRegularExpression::CaseInsensitiveOption);
    const qsizetype parentSlash = directory.lastIndexOf(u'/');
    if (parentSlash >= 0 && discFolder.match(directory.mid(parentSlash + 1)).hasMatch()) {
        const QString path = directory.left(parentSlash + 1) + cover;
        if (sidecars.contains(path))
            return {ArtworkKind::File, path};
    }

    if (kind == MediaKind::MusicVideo)
        return {ArtworkKind::VideoFrame, trackPath};
    return {};
}

} // namespace iput::core
