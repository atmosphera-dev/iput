// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QString>
#include <QUrl>

#include <cstdio>
#include <exception>
#include <utility>

namespace iput::preview {

template <typename Function> bool containBoundary(const char *name, Function &&function) noexcept {
    try {
        std::forward<Function>(function)();
        return true;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "iput preview: %s boundary failed: %s\n", name, error.what());
        return false;
    } catch (...) {
        std::fprintf(stderr, "iput preview: %s boundary failed: unknown exception\n", name);
        return false;
    }
}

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
enum class PrerollAction { KeepDecoding, StartClockOnAudio, NormalPlayback };
enum class MissingSourceAction { Wait, Stop, KeepError };

MissingSourceAction missingSourceAction(bool loading, bool failed);
QString formatPreviewTime(qint64 milliseconds);
qint64 clampPreviewSeek(qint64 milliseconds, qint64 duration);
qint64 previewFrameDelay(qint64 frameTime, qint64 clockTime);
PrerollAction previewPreroll(bool hasVideo, bool firstVideoDecoded, qint64 queuedAudioUs);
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
