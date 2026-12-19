// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <QVariantList>

namespace iput::preview {

QString formatPreviewTime(qint64 milliseconds);
qint64 clampPreviewSeek(qint64 milliseconds, qint64 duration);
qint64 previewFrameDelay(qint64 frameTime, qint64 clockTime);
int nextPlayableIndex(const QVariantList &playableFlags, int currentIndex);
QString formatPreviewMetaLine(const QString &artist, const QString &resolution, qint64 durationMs,
                              const QString &size);

} // namespace iput::preview
