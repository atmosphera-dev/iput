// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QString>
#include <QUrl>

namespace iput::preview {

struct PreviewEntry {
    QString id, path, title, artist, album;
    QUrl artUrl;
    qint64 durationMs = 0;
    QString resolution, sizeText, badge;
    bool video = false;
    bool playable = false;
    bool operator==(const PreviewEntry &) const = default;
};

enum class PreviousAction { Restart, GoPrevious };

QString formatPreviewTime(qint64 milliseconds);
qint64 clampPreviewSeek(qint64 milliseconds, qint64 duration);
qint64 previewFrameDelay(qint64 frameTime, qint64 clockTime);
bool playableEntry(const QList<PreviewEntry> &entries, int index);
int nextPlayableIndex(const QList<PreviewEntry> &entries, int currentIndex);
int previousPlayableIndex(const QList<PreviewEntry> &entries, int currentIndex);
PreviousAction previousAction(qint64 positionMs, bool hasPrevious);
int retainedPreviewIndex(const QList<PreviewEntry> &oldEntries, int currentIndex,
                         const QList<PreviewEntry> &newEntries);
QString previewTitle(const QString &title, const QString &path);
QString formatPreviewMetaLine(const QString &artist, const QString &resolution, qint64 durationMs,
                              const QString &size);

} // namespace iput::preview
