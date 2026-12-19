// SPDX-License-Identifier: GPL-3.0-or-later
#include "preview-logic.h"

#include <QStringList>
#include <algorithm>

namespace iput::preview {

int nextPlayableIndex(const QVariantList &playableFlags, int currentIndex) {
    if (currentIndex < 0 || currentIndex >= playableFlags.size())
        return -1;
    for (qsizetype index = qsizetype(currentIndex) + 1; index < playableFlags.size(); ++index)
        if (playableFlags[index].toBool())
            return int(index);
    return -1;
}
using namespace Qt::StringLiterals;

QString formatPreviewTime(qint64 milliseconds) {
    const auto seconds = std::max<qint64>(0, milliseconds) / 1000;
    const auto tail = u"%1:%2"_s.arg(seconds / 60 % 60, seconds >= 3600 ? 2 : 1, 10, u'0')
                          .arg(seconds % 60, 2, 10, u'0');
    return seconds >= 3600 ? QString::number(seconds / 3600) + u':' + tail : tail;
}

qint64 clampPreviewSeek(qint64 milliseconds, qint64 duration) {
    return std::clamp(milliseconds, qint64(0), std::max<qint64>(0, duration));
}

qint64 previewFrameDelay(qint64 frameTime, qint64 clockTime) {
    return std::max<qint64>(0, frameTime - clockTime);
}

QString formatPreviewMetaLine(const QString &artist, const QString &resolution, qint64 durationMs,
                              const QString &size) {
    QStringList parts;
    for (const auto &part :
         {artist.trimmed(), resolution.trimmed(),
          durationMs > 0 ? formatPreviewTime(durationMs) : QString(), size.trimmed()}) {
        if (!part.isEmpty())
            parts.append(part);
    }
    return parts.join(u" \u00b7 "_s);
}

} // namespace iput::preview
