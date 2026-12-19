// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "preview-worker.h"

#include <QFileSystemWatcher>
#include <QObject>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

#include <memory>

namespace iput::preview {

class MediaPreviewPlayer : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString source READ source NOTIFY mediaChanged FINAL)
    Q_PROPERTY(QString title READ title NOTIFY mediaChanged FINAL)
    Q_PROPERTY(QString subtitle READ subtitle NOTIFY mediaChanged FINAL)
    Q_PROPERTY(QString metaLine READ metaLine NOTIFY metaLineChanged FINAL)
    Q_PROPERTY(QString badgeText READ badgeText NOTIFY mediaChanged FINAL)
    Q_PROPERTY(bool isVideo READ isVideo NOTIFY mediaChanged FINAL)
    Q_PROPERTY(bool playing READ playing NOTIFY stateChanged FINAL)
    Q_PROPERTY(bool loading READ loading NOTIFY stateChanged FINAL)
    Q_PROPERTY(qint64 positionMs READ positionMs NOTIFY positionChanged FINAL)
    Q_PROPERTY(qint64 durationMs READ durationMs NOTIFY durationChanged FINAL)
    Q_PROPERTY(QString positionText READ positionText NOTIFY positionTextChanged FINAL)
    Q_PROPERTY(QString durationText READ durationText NOTIFY durationChanged FINAL)
    Q_PROPERTY(bool muted READ muted WRITE setMuted NOTIFY volumeChanged FINAL)
    Q_PROPERTY(double volume READ volume WRITE setVolume NOTIFY volumeChanged FINAL)
    Q_PROPERTY(bool autoplay READ autoplay WRITE setAutoplay NOTIFY autoplayChanged FINAL)
    Q_PROPERTY(QString errorText READ errorText NOTIFY stateChanged FINAL)

public:
    explicit MediaPreviewPlayer(QObject *parent = nullptr);
    ~MediaPreviewPlayer() override;

    QString source() const { return m_request.path; }
    QString title() const { return m_title; }
    QString subtitle() const { return m_artist; }
    QString metaLine() const;
    QString badgeText() const { return m_badge; }
    bool isVideo() const { return m_request.video; }
    bool playing() const { return m_request.play && !m_loading; }
    bool loading() const { return m_loading; }
    qint64 positionMs() const { return m_position; }
    qint64 durationMs() const { return m_duration; }
    QString positionText() const;
    QString durationText() const;
    bool muted() const { return m_muted; }
    double volume() const { return m_volume; }
    bool autoplay() const { return m_autoplay; }
    QString errorText() const { return m_error; }
    const QImage &frame() const { return m_image; }
    quint64 decodedAudioFrames() const { return m_audioFrames; }

    Q_INVOKABLE void open(const QString &path, const QString &title, const QString &artist,
                          const QString &resolution, qint64 duration, const QString &size,
                          const QString &badge, bool video);
    Q_INVOKABLE void togglePlayPause();
    Q_INVOKABLE void seek(qint64 milliseconds);
    Q_INVOKABLE void setMuted(bool muted);
    void setVolume(double volume);
    void setAutoplay(bool enabled);
    Q_INVOKABLE int nextPlayableIndex(const QVariantList &playableFlags, int currentIndex) const;
    Q_INVOKABLE void stop();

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
    void frameChanged();

private:
    void startPlayback(QString path, bool video);
    void applySnapshot();
    void clearWatches();
    void setPosition(qint64 position);
    void setFrame(const QImage &frame);
    void updateGain();

    std::unique_ptr<PreviewWorker> m_worker;
    QFileSystemWatcher m_watcher;
    QTimer m_updates;
    PlaybackRequest m_request;
    QString m_title, m_artist, m_resolution, m_size, m_badge, m_error;
    qint64 m_position = 0;
    qint64 m_duration = 0;
    quint64 m_audioFrames = 0;
    bool m_loading = false;
    bool m_muted = false;
    bool m_ended = false;
    bool m_autoplay = false;
    bool m_seekedToEnd = false;
    double m_volume = 1.0;
    QImage m_image;
};

} // namespace iput::preview
