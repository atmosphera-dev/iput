// SPDX-License-Identifier: GPL-3.0-or-later
#include "media-preview-player.h"
#include "preview-logic.h"

#include <QFileInfo>

#include <algorithm>
#include <cmath>

namespace iput::preview {

MediaPreviewPlayer::MediaPreviewPlayer(QObject *parent) : QObject(parent) {
    m_updates.setInterval(16);
    m_updates.setTimerType(Qt::PreciseTimer);
    connect(&m_updates, &QTimer::timeout, this, &MediaPreviewPlayer::applySnapshot);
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

MediaPreviewPlayer::~MediaPreviewPlayer() = default;

QString MediaPreviewPlayer::metaLine() const {
    return formatPreviewMetaLine(m_artist, m_resolution, m_duration, m_size);
}

QString MediaPreviewPlayer::positionText() const {
    return formatPreviewTime(m_position);
}

QString MediaPreviewPlayer::durationText() const {
    return formatPreviewTime(m_duration);
}

void MediaPreviewPlayer::open(const QString &path, const QString &title, const QString &artist,
                              const QString &resolution, qint64 duration, const QString &size,
                              const QString &badge, bool video) {
    if (path.isEmpty())
        return;
    const QFileInfo file(path);
    m_title =
        title.trimmed().isEmpty() || title == file.completeBaseName() ? file.fileName() : title;
    m_artist = artist;
    m_resolution = video ? resolution : QString();
    m_size = size;
    m_badge = badge;
    m_duration = std::max<qint64>(0, duration);
    startPlayback(path, video);
}

void MediaPreviewPlayer::startPlayback(QString path, bool video) {
    clearWatches();
    m_watcher.addPaths({path, QFileInfo(path).absolutePath()});
    m_error.clear();
    m_loading = true;
    m_ended = false;
    m_seekedToEnd = false;
    m_audioFrames = 0;
    m_request = {m_request.media + 1, 0, path, 0, video, true, m_muted ? 0.0 : m_volume};
    setPosition(0);
    setFrame({});
    if (!m_worker)
        m_worker = std::make_unique<PreviewWorker>();
    m_worker->request(m_request);
    m_updates.start();
    emit mediaChanged();
    emit durationChanged();
    emit metaLineChanged();
    emit stateChanged();
}

void MediaPreviewPlayer::togglePlayPause() {
    if (source().isEmpty())
        return;
    // Starting from the beginning creates a fresh decoder session; it is not a seek.
    if (m_ended || !m_error.isEmpty()) {
        startPlayback(source(), isVideo());
        return;
    }
    m_request.play = !m_request.play;
    m_worker->request(m_request);
    emit stateChanged();
}

void MediaPreviewPlayer::seek(qint64 milliseconds) {
    if (source().isEmpty() || !m_error.isEmpty() || !m_duration)
        return;
    m_ended = false;
    m_request.seekMs = clampPreviewSeek(milliseconds, m_duration);
    m_seekedToEnd = m_request.seekMs == m_duration;
    ++m_request.seek;
    m_worker->request(m_request);
    setPosition(m_request.seekMs);
    m_updates.start();
    emit stateChanged();
}

void MediaPreviewPlayer::setMuted(bool muted) {
    if (m_muted == muted)
        return;
    m_muted = muted;
    updateGain();
}

void MediaPreviewPlayer::setVolume(double volume) {
    if (!std::isfinite(volume))
        return;
    volume = std::clamp(volume, 0.0, 1.0);
    if (m_volume == volume)
        return;
    m_volume = volume;
    updateGain();
}

void MediaPreviewPlayer::updateGain() {
    m_request.gain = m_muted ? 0.0 : m_volume;
    if (m_worker && !source().isEmpty())
        m_worker->request(m_request);
    emit volumeChanged();
}

void MediaPreviewPlayer::setAutoplay(bool enabled) {
    if (m_autoplay == enabled)
        return;
    m_autoplay = enabled;
    emit autoplayChanged();
}

int MediaPreviewPlayer::nextPlayableIndex(const QVariantList &playableFlags,
                                          int currentIndex) const {
    return iput::preview::nextPlayableIndex(playableFlags, currentIndex);
}

void MediaPreviewPlayer::stop() {
    if (source().isEmpty())
        return;
    m_updates.stop();
    clearWatches();
    m_request = {.media = m_request.media + 1};
    m_worker->request(m_request);
    m_title.clear();
    m_artist.clear();
    m_resolution.clear();
    m_size.clear();
    m_badge.clear();
    m_error.clear();
    m_loading = false;
    m_ended = false;
    m_audioFrames = 0;
    m_duration = 0;
    setPosition(0);
    setFrame({});
    emit mediaChanged();
    emit durationChanged();
    emit metaLineChanged();
    emit stateChanged();
}

void MediaPreviewPlayer::setPosition(qint64 position) {
    if (m_position == position)
        return;
    const bool secondChanged = m_position / 1000 != position / 1000;
    m_position = position;
    emit positionChanged();
    if (secondChanged)
        emit positionTextChanged();
}

void MediaPreviewPlayer::clearWatches() {
    const auto paths = m_watcher.files() + m_watcher.directories();
    if (!paths.isEmpty())
        m_watcher.removePaths(paths);
}

void MediaPreviewPlayer::setFrame(const QImage &frame) {
    if (m_image.cacheKey() != frame.cacheKey()) {
        m_image = frame;
        emit frameChanged();
    }
}

void MediaPreviewPlayer::applySnapshot() {
    const auto snapshot = m_worker->takeSnapshot();
    if (!snapshot || snapshot->media != m_request.media || snapshot->seek != m_request.seek)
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
    setPosition(snapshot->positionMs);
    setFrame(snapshot->image);
    if (announceDuration)
        emit durationChanged();
    if (announceDuration || announceResolution)
        emit metaLineChanged();
    if (announceState)
        emit stateChanged();
    if (naturalEnd && snapshot->media == m_request.media && snapshot->seek == m_request.seek)
        emit playbackEnded();
}

} // namespace iput::preview
