// SPDX-License-Identifier: GPL-3.0-or-later
#include "preview-logic.h"

#include <QFileInfo>
#include <QStringList>
#include <algorithm>

namespace iput::preview {
MissingSourceAction missingSourceAction(bool loading, bool failed) {
    if (failed)
        return MissingSourceAction::KeepError;
    return loading ? MissingSourceAction::Wait : MissingSourceAction::Stop;
}

PrerollAction previewPreroll(bool hasVideo, bool firstVideoDecoded, qint64 queuedAudioUs) {
    constexpr qint64 prerollWindowUs = 2'000'000;
    if (!hasVideo || firstVideoDecoded)
        return PrerollAction::NormalPlayback;
    return queuedAudioUs >= prerollWindowUs ? PrerollAction::StartClockOnAudio
                                            : PrerollAction::KeepDecoding;
}

using namespace Qt::StringLiterals;

bool playableEntry(const QList<PreviewEntry> &entries, int index) {
    return index >= 0 && index < entries.size() && entries[index].playable &&
           !entries[index].path.isEmpty();
}

int nextPlayableIndex(const QList<PreviewEntry> &entries, int currentIndex) {
    if (currentIndex < 0 || currentIndex >= entries.size())
        return -1;
    for (int index = currentIndex + 1; index < entries.size(); ++index)
        if (playableEntry(entries, index))
            return index;
    return -1;
}

int previousPlayableIndex(const QList<PreviewEntry> &entries, int currentIndex) {
    if (currentIndex < 0 || currentIndex >= entries.size())
        return -1;
    for (int index = currentIndex - 1; index >= 0; --index)
        if (playableEntry(entries, index))
            return index;
    return -1;
}

PreviousAction previousAction(qint64 positionMs, bool hasPrevious) {
    return positionMs > 3000 || !hasPrevious ? PreviousAction::Restart : PreviousAction::GoPrevious;
}

int retainedPreviewIndex(const QList<PreviewEntry> &oldEntries, int currentIndex,
                         const QList<PreviewEntry> &newEntries) {
    if (!playableEntry(oldEntries, currentIndex))
        return -1;
    const auto &current = oldEntries[currentIndex];
    // A playlist can repeat a media ID. Keep the occurrence when possible, not the old row number.
    const auto matches = [&current](const PreviewEntry &entry) {
        return entry.id == current.id && entry.path == current.path;
    };
    auto occurrence =
        std::count_if(oldEntries.cbegin(), oldEntries.cbegin() + currentIndex, matches);
    int lastMatch = -1;
    for (int index = 0; index < newEntries.size(); ++index) {
        if (matches(newEntries[index])) {
            if (!occurrence--)
                return playableEntry(newEntries, index) ? index : -1;
            if (playableEntry(newEntries, index))
                lastMatch = index;
        }
    }
    return lastMatch;
}

QString previewTitle(const QString &title, const QString &path) {
    const QFileInfo file(path);
    return title.trimmed().isEmpty() || title == file.completeBaseName() ? file.fileName() : title;
}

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
