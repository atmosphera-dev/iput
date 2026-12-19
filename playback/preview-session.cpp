// SPDX-License-Identifier: GPL-3.0-or-later
#include "preview-session.h"

#include <QFileInfo>

#include <algorithm>
#include <cmath>
#include <utility>

namespace iput::preview {

PreviewSession::PreviewSession(QObject *parent) : QObject(parent) {
    m_updates.setInterval(16);
    m_updates.setTimerType(Qt::PreciseTimer);
    connect(&m_updates, &QTimer::timeout, this, &PreviewSession::applySnapshot);
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this](const QString &path) {
        if (path == source() && !m_watcher.files().contains(path))
            stop(); // It disappeared or was replaced; don't keep playing the old inode.
    });
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] {
        // An open decoder can keep an unlinked inode alive. Watch its name too.
        if (!source().isEmpty() && !QFileInfo(source()).isFile())
            stop();
    });
}

PreviewSession::~PreviewSession() = default;

const PreviewEntry *PreviewSession::currentEntry() const {
    return m_index >= 0 ? &m_entries[m_index] : nullptr;
}

QString PreviewSession::currentId() const {
    return currentEntry() ? currentEntry()->id : QString();
}

QString PreviewSession::title() const {
    return currentEntry() ? previewTitle(currentEntry()->title, source()) : QString();
}

QString PreviewSession::subtitle() const {
    return currentEntry() ? currentEntry()->artist : QString();
}

QString PreviewSession::album() const {
    return currentEntry() ? currentEntry()->album : QString();
}

QUrl PreviewSession::artUrl() const {
    return currentEntry() ? currentEntry()->artUrl : QUrl();
}

QString PreviewSession::badgeText() const {
    return currentEntry() ? currentEntry()->badge : QString();
}

QString PreviewSession::metaLine() const {
    const auto *entry = currentEntry();
    if (!entry)
        return {};
    const auto resolution = m_resolution.isEmpty() && isVideo() ? entry->resolution : m_resolution;
    return formatPreviewMetaLine(entry->artist, resolution, m_duration, entry->sizeText);
}

QString PreviewSession::positionText() const {
    return formatPreviewTime(m_position);
}

QString PreviewSession::durationText() const {
    return formatPreviewTime(m_duration);
}

bool PreviewSession::ownsContext(const QString &contextKey) const {
    return !contextKey.isEmpty() && m_contextKey == contextKey;
}

void PreviewSession::contextHidden(const QString &contextKey) {
    if (ownsContext(contextKey))
        stop();
}

void PreviewSession::playFrom(const QString &contextKey, QList<PreviewEntry> entries, int index) {
    if (contextKey.isEmpty() || !playableEntry(entries, index))
        return;
    m_contextKey = contextKey;
    m_entries = std::move(entries);
    startEntry(index);
}

void PreviewSession::updateQueue(const QString &contextKey, QList<PreviewEntry> entries) {
    if (!ownsContext(contextKey) || entries == m_entries)
        return;
    const auto index = retainedPreviewIndex(m_entries, m_index, entries);
    if (index < 0) {
        stop();
        return;
    }
    m_entries = std::move(entries);
    m_index = index;
    emit mediaChanged();
    emit metaLineChanged();
}

bool PreviewSession::canGoNext() const {
    return nextPlayableIndex(m_entries, m_index) >= 0;
}

void PreviewSession::navigateTo(int index) {
    if (index < 0)
        return;
    const auto media = m_request.media + 1;
    startEntry(index);
    if (media == m_request.media)
        emit advanced(m_index);
}

void PreviewSession::next() {
    navigateTo(nextPlayableIndex(m_entries, m_index));
}

void PreviewSession::previous() {
    if (!canGoPrevious())
        return;
    const auto index = previousPlayableIndex(m_entries, m_index);
    if (previousAction(m_position, index >= 0) == PreviousAction::GoPrevious)
        navigateTo(index);
    else if (m_duration > 0 && m_error.isEmpty())
        seek(0);
    else
        startPlayback(m_request.play);
}

void PreviewSession::startEntry(int index) {
    m_index = index;
    m_resolution.clear();
    m_duration = std::max<qint64>(0, currentEntry()->durationMs);
    startPlayback(true);
}

void PreviewSession::startPlayback(bool play) {
    const auto &entry = *currentEntry();
    clearWatches();
    m_watcher.addPaths({entry.path, QFileInfo(entry.path).absolutePath()});
    m_error.clear();
    m_loading = true;
    m_ended = false;
    m_seekedToEnd = false;
    m_scrubTarget.reset();
    m_audioFrames = 0;
    m_request = {m_request.media + 1,     0, entry.path, 0, entry.video, play,
                 m_muted ? 0.0 : m_volume};
    const auto oldPosition = std::exchange(m_position, 0);
    const bool hadFrame = !m_frame.isNull();
    m_frame = {};
    if (!m_worker)
        m_worker = std::make_unique<PreviewWorker>();
    m_worker->request(m_request);
    m_updates.start();
    emit mediaChanged();
    emit durationChanged();
    emit metaLineChanged();
    emit stateChanged();
    notifyPosition(oldPosition);
    if (hadFrame)
        emit frameChanged();
}

void PreviewSession::play() {
    if (source().isEmpty())
        return;
    // Starting from the beginning creates a fresh decoder session; it is not a seek.
    if (m_ended || !m_error.isEmpty()) {
        startPlayback(true);
        return;
    }
    setPlaying(true);
}

void PreviewSession::pause() {
    setPlaying(false);
}

void PreviewSession::togglePlayPause() {
    m_request.play ? pause() : play();
}

void PreviewSession::setPlaying(bool play) {
    if (!source().isEmpty() && m_request.play != play) {
        m_request.play = play;
        m_worker->request(m_request);
        emit stateChanged();
    }
}

void PreviewSession::seek(qint64 milliseconds) {
    if (source().isEmpty() || !m_error.isEmpty() || !m_duration)
        return;
    m_ended = false;
    m_scrubTarget.reset();
    m_request.seekMs = clampPreviewSeek(milliseconds, m_duration);
    m_seekedToEnd = m_request.seekMs == m_duration;
    ++m_request.seek;
    m_worker->request(m_request);
    const auto oldPosition = std::exchange(m_position, m_request.seekMs);
    m_updates.start();
    notifyPosition(oldPosition);
    emit stateChanged();
}

qint64 PreviewSession::scrubPosition(double value) const {
    // Avoid rounding outside the extent (or converting non-finite input).
    if (!std::isfinite(value) || value <= 0)
        return 0;
    return value >= double(m_duration) ? m_duration : qRound64(value);
}

QString PreviewSession::scrubTime(double value) const {
    return formatPreviewTime(scrubPosition(std::floor(value)));
}

void PreviewSession::scrubPressChanged(bool pressed, double value) {
    if (pressed) {
        if (canSeek())
            m_scrubTarget = scrubPosition(value);
    } else if (const auto target = std::exchange(m_scrubTarget, {}); target && canSeek()) {
        seek(*target);
    }
}

void PreviewSession::scrubMoved(bool pressed, double value) {
    if (!canSeek() || !std::isfinite(value))
        return;
    if (!pressed)
        seek(scrubPosition(value));
    else if (m_scrubTarget)
        m_scrubTarget = scrubPosition(value);
}

void PreviewSession::setMuted(bool muted) {
    setGain(muted, !muted && m_volume == 0.0 ? 0.5 : m_volume);
}

void PreviewSession::toggleMuted() {
    setMuted(!silent());
}

void PreviewSession::setVolume(double volume) {
    if (std::isfinite(volume))
        setGain(volume <= 0.0 && m_muted, std::clamp(volume, 0.0, 1.0));
}

void PreviewSession::setGain(bool muted, double volume) {
    if (m_muted == muted && m_volume == volume)
        return;
    m_muted = muted;
    m_volume = volume;
    m_request.gain = m_muted ? 0.0 : m_volume;
    if (m_worker && !source().isEmpty())
        m_worker->request(m_request);
    emit volumeChanged();
}

void PreviewSession::setAutoplay(bool enabled) {
    if (m_autoplay == enabled)
        return;
    m_autoplay = enabled;
    emit autoplayChanged();
}

void PreviewSession::stop() {
    if (source().isEmpty())
        return;
    m_updates.stop();
    clearWatches();
    m_request = {.media = m_request.media + 1};
    m_worker->request(m_request);
    m_contextKey.clear();
    m_entries.clear();
    m_index = -1;
    m_resolution.clear();
    m_error.clear();
    m_loading = false;
    m_ended = false;
    m_scrubTarget.reset();
    m_audioFrames = 0;
    m_duration = 0;
    const auto oldPosition = std::exchange(m_position, 0);
    const bool hadFrame = !m_frame.isNull();
    m_frame = {};
    emit mediaChanged();
    emit durationChanged();
    emit metaLineChanged();
    emit stateChanged();
    notifyPosition(oldPosition);
    if (hadFrame)
        emit frameChanged();
}

void PreviewSession::notifyPosition(qint64 oldPosition) {
    if (m_position == oldPosition)
        return;
    const bool secondChanged = oldPosition / 1000 != m_position / 1000;
    emit positionChanged();
    if (secondChanged)
        emit positionTextChanged();
}

void PreviewSession::clearWatches() {
    const auto paths = m_watcher.files() + m_watcher.directories();
    if (!paths.isEmpty())
        m_watcher.removePaths(paths);
}

void PreviewSession::applySnapshot() {
    const auto snapshot = m_worker->takeSnapshot();
    const auto isCurrent = [this, &snapshot] {
        return snapshot->media == m_request.media && snapshot->seek == m_request.seek;
    };
    if (!snapshot || !isCurrent())
        return;
    const bool announceDuration = snapshot->durationMs && snapshot->durationMs != m_duration;
    const bool announceResolution =
        !snapshot->resolution.isEmpty() && snapshot->resolution != m_resolution;
    if (announceDuration)
        m_duration = snapshot->durationMs;
    if (announceResolution)
        m_resolution = snapshot->resolution;
    const bool loading = !snapshot->ready && snapshot->error.isEmpty();
    const bool naturalEnd = snapshot->ended && !m_ended && m_request.play && !m_seekedToEnd &&
                            snapshot->error.isEmpty();
    const bool announceState =
        loading != m_loading || snapshot->error != m_error || snapshot->ended != m_ended;
    m_loading = loading;
    m_error = snapshot->error;
    m_ended = snapshot->ended;
    if (m_ended || !m_error.isEmpty()) {
        m_request.play = false;
        m_updates.stop();
    }
    m_audioFrames = snapshot->audioFrames;
    const auto oldPosition = std::exchange(m_position, snapshot->positionMs);
    const bool announceFrame = m_frame.pixels.constData() != snapshot->frame.pixels.constData();
    m_frame = snapshot->frame;
    notifyPosition(oldPosition);
    if (announceFrame)
        emit frameChanged();
    if (announceDuration)
        emit durationChanged();
    if (announceDuration || announceResolution)
        emit metaLineChanged();
    if (announceState || announceDuration)
        emit stateChanged();
    if (naturalEnd && isCurrent()) {
        emit playbackEnded();
        // A synchronous observer may stop, seek, switch context or request another item.
        // An EOF from the old request must not advance that new playback.
        if (isCurrent() && m_autoplay)
            next();
    }
}

} // namespace iput::preview
