// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "preview-session.h"

#include <QtQml/qqmlregistration.h>

// QML accessors and intents only; the session is the single playback owner.
class PreviewPlayer : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString title READ title NOTIFY mediaChanged FINAL)
    Q_PROPERTY(QString subtitle READ subtitle NOTIFY mediaChanged FINAL)
    Q_PROPERTY(QUrl artUrl READ artUrl NOTIFY mediaChanged FINAL)
    Q_PROPERTY(QString metaLine READ metaLine NOTIFY metaLineChanged FINAL)
    Q_PROPERTY(QString badgeText READ badgeText NOTIFY mediaChanged FINAL)
    Q_PROPERTY(bool playing READ playing NOTIFY stateChanged FINAL)
    Q_PROPERTY(bool loading READ loading NOTIFY stateChanged FINAL)
    Q_PROPERTY(bool canTogglePlayback READ canTogglePlayback NOTIFY stateChanged FINAL)
    Q_PROPERTY(bool canSeek READ canSeek NOTIFY stateChanged FINAL)
    Q_PROPERTY(qint64 positionMs READ positionMs NOTIFY positionChanged FINAL)
    Q_PROPERTY(qint64 durationMs READ durationMs NOTIFY durationChanged FINAL)
    Q_PROPERTY(QString positionText READ positionText NOTIFY positionTextChanged FINAL)
    Q_PROPERTY(QString durationText READ durationText NOTIFY durationChanged FINAL)
    Q_PROPERTY(bool silent READ silent NOTIFY volumeChanged FINAL)
    Q_PROPERTY(double volume READ volume WRITE setVolume NOTIFY volumeChanged FINAL)
    Q_PROPERTY(bool autoplay READ autoplay WRITE setAutoplay NOTIFY autoplayChanged FINAL)
    Q_PROPERTY(QString errorText READ errorText NOTIFY stateChanged FINAL)
    Q_PROPERTY(bool audioAvailable READ audioAvailable NOTIFY stateChanged FINAL)
    Q_PROPERTY(QString audioUnavailableReason READ audioUnavailableReason NOTIFY stateChanged FINAL)

public:
    explicit PreviewPlayer(QObject *parent = nullptr);
    iput::preview::PreviewSession &session() { return m_session; }

    QString title() const { return m_session.title(); }
    QString subtitle() const { return m_session.subtitle(); }
    QUrl artUrl() const { return m_session.artUrl(); }
    QString metaLine() const { return m_session.metaLine(); }
    QString badgeText() const { return m_session.badgeText(); }
    bool playing() const { return m_session.playing(); }
    bool loading() const { return m_session.loading(); }
    bool canTogglePlayback() const { return m_session.canTogglePlayback(); }
    bool canSeek() const { return m_session.canSeek(); }
    qint64 positionMs() const { return m_session.positionMs(); }
    qint64 durationMs() const { return m_session.durationMs(); }
    QString positionText() const { return m_session.positionText(); }
    QString durationText() const { return m_session.durationText(); }
    bool silent() const { return m_session.silent(); }
    double volume() const { return m_session.volume(); }
    void setVolume(double volume) { m_session.setVolume(volume); }
    bool autoplay() const { return m_session.autoplay(); }
    void setAutoplay(bool autoplay) { m_session.setAutoplay(autoplay); }
    QString errorText() const { return m_session.errorText(); }
    bool audioAvailable() const { return m_session.audioAvailable(); }
    QString audioUnavailableReason() const { return m_session.audioUnavailableReason(); }

    Q_INVOKABLE void togglePlayPause() { m_session.togglePlayPause(); }
    Q_INVOKABLE void stop() { m_session.stop(); }
    Q_INVOKABLE void toggleMuted() { m_session.toggleMuted(); }
    Q_INVOKABLE void scrubPressChanged(bool pressed, double value) {
        m_session.scrubPressChanged(pressed, value);
    }
    Q_INVOKABLE void scrubMoved(bool pressed, double value) {
        m_session.scrubMoved(pressed, value);
    }
    Q_INVOKABLE QString scrubTime(double value) const { return m_session.scrubTime(value); }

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

private:
    iput::preview::PreviewSession m_session;
};
