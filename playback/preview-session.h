// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "preview-logic.h"
#include "preview-worker.h"

#include <QObject>
#include <QPointer>
#include <QTimer>

#include <functional>
#include <memory>

namespace iput::preview {

class PreviewWatch;
class WorkerSupervisor;

class PreviewSession : public QObject {
    Q_OBJECT

public:
    explicit PreviewSession(QObject *parent = nullptr, OpenMediaFile openMedia = {});
    ~PreviewSession() override;

    const QString &queueKey() const { return m_contextKey; }
    QString currentId() const;
    int currentIndex() const { return m_index; }
    bool ownsContext(const QString &contextKey) const;
    bool canGoNext() const;
    bool canGoPrevious() const { return m_index >= 0; }
    QString source() const { return m_request.path; }
    QString title() const;
    QString subtitle() const;
    QString album() const;
    QUrl artUrl() const;
    QString metaLine() const;
    QString badgeText() const;
    bool isVideo() const { return m_request.video; }
    bool playing() const { return m_request.play && !m_loading; }
    bool loading() const { return m_loading; }
    bool canTogglePlayback() const { return m_index >= 0 && !m_loading && m_error.isEmpty(); }
    bool canSeek() const { return canTogglePlayback() && m_duration > 0; }
    qint64 positionMs() const { return m_position; }
    qint64 durationMs() const { return m_duration; }
    QString positionText() const;
    QString durationText() const;
    bool muted() const { return m_muted; }
    bool silent() const { return m_muted || m_volume == 0.0; }
    double volume() const { return m_volume; }
    bool autoplay() const { return m_autoplay; }
    QString errorText() const { return m_error; }
    bool audioAvailable() const { return m_audioUnavailableReason.isEmpty(); }
    QString audioUnavailableReason() const { return m_audioUnavailableReason; }
    const PreviewFrame &frame() const { return m_frame; }
    // Decoded audio AVFrames received for the current entry, not PCM sample frames.
    quint64 decodedAudioFrames() const { return m_audioFrames; }

    void playFrom(const QString &contextKey, QList<PreviewEntry> entries, int index);
    void updateQueue(const QString &contextKey, QList<PreviewEntry> entries);
    void contextHidden(const QString &contextKey);
    void next();
    void previous();
    void play();
    void pause();
    void togglePlayPause();
    void seek(qint64 milliseconds);
    void scrubPressChanged(bool pressed, double value);
    void scrubMoved(bool pressed, double value);
    QString scrubTime(double value) const;
    void setMuted(bool muted);
    void toggleMuted();
    void setVolume(double volume);
    void setAutoplay(bool enabled);
    void stop();

signals:
    void mediaChanged();
    void metaLineChanged();
    void stateChanged();
    void positionChanged();
    void positionTextChanged();
    void durationChanged();
    void volumeChanged();
    void autoplayChanged();
    void playbackEnded();
    void advanced(int index);
    void frameChanged();

private:
    friend struct PreviewSessionTestAccess;
    const PreviewEntry *currentEntry() const;
    void startEntry(int index);
    void navigateTo(int index);
    void startPlayback(bool play);
    void tryStartWorker();
    void setPlaying(bool play);
    void applySnapshot();
    void startWatch();
    void cancelWatch();
    void announceOpenedSource();
    void notifyPosition(qint64 oldPosition);
    qint64 scrubPosition(double value) const;
    void setGain(bool muted, double volume);

    QString m_contextKey;
    QList<PreviewEntry> m_entries;
    int m_index = -1;
    OpenMediaFile m_openMedia;
    std::shared_ptr<PreviewAudio> m_audio = std::make_shared<PreviewAudio>();
    std::unique_ptr<WorkerSupervisor> m_supervisor;
    std::unique_ptr<PreviewWorker> m_worker;
    bool m_pendingStart = false;
    QPointer<PreviewWatch> m_watch;
    std::shared_ptr<std::atomic<bool>> m_watchCancelled;
    std::shared_ptr<std::atomic<bool>> m_sourceOpened;
    std::function<void()> m_beforeWatchRegistration;
    std::function<void()> m_afterWatchLook;
    QTimer m_updates;
    PlaybackRequest m_request;
    QString m_resolution, m_error, m_audioUnavailableReason;
    qint64 m_position = 0;
    qint64 m_duration = 0;
    std::optional<qint64> m_scrubTarget;
    quint64 m_audioFrames = 0;
    bool m_loading = false;
    bool m_muted = false;
    bool m_ended = false;
    bool m_autoplay = false;
    bool m_seekedToEnd = false;
    double m_volume = 1.0;
    PreviewFrame m_frame;
};

} // namespace iput::preview
