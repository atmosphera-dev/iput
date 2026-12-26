// SPDX-License-Identifier: GPL-3.0-or-later
#include "preview-session.h"
#include "worker-supervisor.h"

#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QThread>

#include <algorithm>
#include <cmath>
#include <utility>

namespace iput::preview {
using namespace Qt::StringLiterals;

// Registration, change checks and watcher teardown can touch a stalled file
// system. This thread owns the watcher and never needs the session to exit.
class PreviewWatch : public QThread {
    Q_OBJECT

public:
    PreviewWatch(QString path, std::shared_ptr<std::atomic<bool>> cancelled,
                 std::shared_ptr<std::atomic<bool>> opened,
                 std::function<void()> beforeRegistration, std::function<void()> afterLook)
        : m_path(std::move(path)), m_cancelled(std::move(cancelled)), m_opened(std::move(opened)),
          m_beforeRegistration(std::move(beforeRegistration)), m_afterLook(std::move(afterLook)) {}

signals:
    void removed();
    // The file was absent after the preview had opened it.
    void missing();
    // Emitted by the session, handled on this thread.
    void lookRequested();

private:
    void run() override {
        // Keep the watch state alive until this thread returns, even if the
        // object is deleted on the main thread from QThread::finished.
        const auto cancelled = m_cancelled;
        const auto path = m_path;
        if (*cancelled)
            return;
        QFileSystemWatcher watcher;
        if (m_beforeRegistration)
            m_beforeRegistration();
        connect(&watcher, &QFileSystemWatcher::fileChanged, &watcher,
                [this, cancelled, path, &watcher] {
                    if (!*cancelled && !watcher.files().contains(path))
                        emit removed();
                });
        connect(&watcher, &QFileSystemWatcher::directoryChanged, &watcher, [this, cancelled, path] {
            if (!*cancelled && !QFileInfo(path).isFile() && !*cancelled)
                emit removed();
        });
        // Only a look that begins after the open can say that the opened file is gone.
        // An absence seen earlier may be over by then, so it is never reported.
        const auto look = [this, cancelled, opened = m_opened, path, &watcher] {
            if (*cancelled)
                return;
            const bool wasOpened = *opened;
            // Paths absent at an earlier look may have appeared since: watch them too.
            watcher.addPaths({path, QFileInfo(path).absolutePath()});
            const bool absent = !*cancelled && !QFileInfo(path).isFile();
            if (m_afterLook)
                m_afterLook();
            if (wasOpened && absent && !*cancelled)
                emit missing();
        };
        connect(this, &PreviewWatch::lookRequested, &watcher, look);
        look();
        QTimer checkCancellation;
        connect(&checkCancellation, &QTimer::timeout, &watcher, [this, cancelled] {
            if (*cancelled)
                quit();
        });
        checkCancellation.start(50);
        if (!*cancelled)
            exec();
    }

    const QString m_path;
    const std::shared_ptr<std::atomic<bool>> m_cancelled;
    const std::shared_ptr<std::atomic<bool>> m_opened;
    const std::function<void()> m_beforeRegistration;
    const std::function<void()> m_afterLook;
};

PreviewSession::PreviewSession(QObject *parent, OpenMediaFile openMedia)
    : QObject(parent), m_openMedia(std::move(openMedia)),
      m_supervisor(std::make_unique<WorkerSupervisor>()) {
    m_updates.setInterval(16);
    m_updates.setTimerType(Qt::PreciseTimer);
    connect(&m_updates, &QTimer::timeout, this, &PreviewSession::applySnapshot);
}

PreviewSession::~PreviewSession() {
    cancelWatch();
    m_pendingStart = false;
    if (m_worker)
        m_supervisor->retire(m_worker);
    m_supervisor->stop(std::move(m_audio));
    if (m_supervisor->draining() > 0)
        WorkerSupervisor::releaseWhenRunning(m_supervisor);
}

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
    cancelWatch();
    if (m_worker)
        m_supervisor->retire(m_worker);
    const PlaybackRequest request{m_request.media + 1,     0, entry.path, 0, entry.video, play,
                                  m_muted ? 0.0 : m_volume};
    const auto oldPosition = std::exchange(m_position, 0);
    const bool hadFrame = !m_frame.isNull();
    m_audio->reset(request.media);
    std::unique_ptr<PreviewWorker> next;
    QString startError;
    bool startFailed = false;
    const bool pending = m_supervisor->draining() >= WorkerSupervisor::maxDraining;
    if (!pending) {
        try {
            next = std::make_unique<PreviewWorker>(request, m_openMedia, m_audio);
        } catch (...) {
            startFailed = true;
        }
        if (startFailed) {
            try {
                startError = u"Could not play this file"_s;
            } catch (...) {
            }
        }
    }
    m_error = std::move(startError);
    m_audioUnavailableReason.clear();
    m_loading = !startFailed;
    m_ended = false;
    m_seekedToEnd = false;
    m_scrubTarget.reset();
    m_audioFrames = 0;
    m_request = request;
    if (startFailed)
        m_request.play = false;
    m_frame = {};
    m_pendingStart = pending;
    m_worker = std::move(next);
    if (startFailed) {
        m_updates.stop();
    } else {
        startWatch();
        m_updates.start();
    }
    emit mediaChanged();
    emit durationChanged();
    emit metaLineChanged();
    emit stateChanged();
    notifyPosition(oldPosition);
    if (hadFrame)
        emit frameChanged();
}

void PreviewSession::tryStartWorker() {
    if (!m_pendingStart || m_supervisor->draining() >= WorkerSupervisor::maxDraining)
        return;
    m_pendingStart = false;
    try {
        m_worker = std::make_unique<PreviewWorker>(m_request, m_openMedia, m_audio);
    } catch (...) {
        try {
            m_error = u"Could not play this file"_s;
        } catch (...) {
        }
        m_request.play = false;
        m_loading = false;
        m_ended = false;
        m_updates.stop();
        emit stateChanged();
    }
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
        if (m_worker)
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
    if (m_worker)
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
    cancelWatch();
    m_request = {.media = m_request.media + 1};
    m_pendingStart = false;
    if (m_worker)
        m_supervisor->retire(m_worker);
    m_audio->reset(m_request.media);
    m_contextKey.clear();
    m_entries.clear();
    m_index = -1;
    m_resolution.clear();
    m_error.clear();
    m_audioUnavailableReason.clear();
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

void PreviewSession::startWatch() {
    m_watchCancelled = std::make_shared<std::atomic<bool>>(false);
    m_sourceOpened = std::make_shared<std::atomic<bool>>(false);
    auto *watch = new PreviewWatch(source(), m_watchCancelled, m_sourceOpened,
                                   m_beforeWatchRegistration, m_afterWatchLook);
    connect(watch, &QThread::finished, watch, &QObject::deleteLater);
    connect(
        watch, &PreviewWatch::removed, this,
        [this, media = m_request.media] {
            if (media == m_request.media)
                stop();
        },
        Qt::QueuedConnection);
    connect(
        watch, &PreviewWatch::missing, this,
        [this, media = m_request.media] {
            if (media == m_request.media && m_error.isEmpty())
                stop();
        },
        Qt::QueuedConnection);
    m_watch = watch;
    watch->start();
}

// Once per preview, when it is ready: from now on a missing file stops it, and the
// watch looks once for a removal it could not have seen yet.
void PreviewSession::announceOpenedSource() {
    if (!m_watch || !m_sourceOpened ||
        missingSourceAction(m_loading, !m_error.isEmpty()) != MissingSourceAction::Stop ||
        m_sourceOpened->exchange(true))
        return;
    emit m_watch->lookRequested();
}

void PreviewSession::cancelWatch() {
    if (auto cancelled = std::exchange(m_watchCancelled, {}))
        *cancelled = true;
}

void PreviewSession::applySnapshot() {
    tryStartWorker();
    if (!m_worker)
        return;
    const auto snapshot = m_worker->takeSnapshot();
    const auto isCurrent = [this, &snapshot] {
        return snapshot->media == m_request.media && snapshot->seek == m_request.seek;
    };
    if (!snapshot || !isCurrent())
        return;
    if (snapshot->audioFormat)
        m_audio->configure(snapshot->media, *snapshot->audioFormat);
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
    const bool announceState = loading != m_loading || snapshot->error != m_error ||
                               snapshot->ended != m_ended ||
                               snapshot->audioUnavailableReason != m_audioUnavailableReason;
    m_loading = loading;
    m_error = snapshot->error;
    m_audioUnavailableReason = snapshot->audioUnavailableReason;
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
    if (!isCurrent())
        return;
    announceOpenedSource();
    if (naturalEnd && isCurrent()) {
        emit playbackEnded();
        // A synchronous observer may stop, seek, switch context or request another item.
        // An EOF from the old request must not advance that new playback.
        if (isCurrent() && m_autoplay)
            next();
    }
}

} // namespace iput::preview

#include "preview-session.moc"
