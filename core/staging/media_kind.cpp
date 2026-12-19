// SPDX-License-Identifier: GPL-3.0-or-later
#include "staging/media_kind.h"

#include <QStringList>

namespace iput::core {

std::optional<MediaKind> mediaKindForStagingPath(const QString &path) {
    const QStringList parts = path.split(u'/');
    if (parts.size() < 2)
        return std::nullopt;
    for (const QString &part : parts) {
        if (part.isEmpty() || part.startsWith(u'.') || part.contains(QChar(u'\0')))
            return std::nullopt;
    }
    // The folder declares the intended kind. Keep unexpected media visible so
    // the content scan can diagnose it instead of treating its path as absent.
    if (parts.first() == QStringLiteral("Music"))
        return MediaKind::Music;
    if (parts.first() == QStringLiteral("Music Videos"))
        return MediaKind::MusicVideo;
    return std::nullopt;
}

} // namespace iput::core
