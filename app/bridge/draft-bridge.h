// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "drafts.h"

#include <QtQmlIntegration/qqmlintegration.h>

class BrowserModel;

class EditDraft final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Use BrowserModel.editDraft")
    Q_PROPERTY(bool active READ active NOTIFY activeChanged)
    Q_PROPERTY(bool dirty READ dirty NOTIFY changed)
    Q_PROPERTY(QString dialogTitle READ dialogTitle NOTIFY changed)
    Q_PROPERTY(QString title READ title NOTIFY changed)
    Q_PROPERTY(QString artist READ artist NOTIFY changed)
    Q_PROPERTY(QString album READ album NOTIFY changed)
    Q_PROPERTY(bool showSongFields READ showSongFields NOTIFY changed)
    Q_PROPERTY(int trackNumber READ trackNumber NOTIFY changed)
    Q_PROPERTY(int maxTrack READ maxTrack CONSTANT)
    Q_PROPERTY(QString unsetTrackLabel READ unsetTrackLabel NOTIFY changed)
    Q_PROPERTY(QUrl cover READ cover NOTIFY changed)
    Q_PROPERTY(QString coverName READ coverName NOTIFY changed)
    Q_PROPERTY(QString chooseCoverLabel READ chooseCoverLabel NOTIFY changed)

public:
    explicit EditDraft(BrowserModel &model);
    bool active() const { return m_draft.active(); }
    bool dirty() const { return !m_draft.changes().isEmpty(); }
    QString dialogTitle() const { return m_draft.initial().editDialogTitle; }
    QString title() const { return m_draft.title(); }
    QString artist() const { return m_draft.artist(); }
    QString album() const { return m_draft.album(); }
    bool showSongFields() const { return m_draft.initial().showTrackNumber; }
    int trackNumber() const { return m_draft.trackNumber(); }
    int maxTrack() const { return IPut::Client::EditDraft::MaxTrack; }
    QString unsetTrackLabel() const { return m_draft.initial().unsetTrackLabel; }
    QUrl cover() const { return m_draft.cover(); }
    QString coverName() const { return m_draft.coverName(); }
    QString chooseCoverLabel() const { return m_draft.initial().chooseCoverLabel; }
    void begin(int index, const QString &id);
    void revalidate();
    Q_INVOKABLE void setTitle(const QString &title);
    Q_INVOKABLE void setArtist(const QString &artist);
    Q_INVOKABLE void setAlbum(const QString &album);
    Q_INVOKABLE void setTrackNumber(int number);
    void chooseCover(const QString &path);
    Q_INVOKABLE void submit();
    Q_INVOKABLE void cancel();

signals:
    void activeChanged();
    void changed();

private:
    void update(bool wasActive);
    BrowserModel &m_model;
    IPut::Client::EditDraft m_draft;
};

class SaveDraft final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Use BrowserModel.saveDraft")
    Q_PROPERTY(bool active READ active NOTIFY activeChanged)
    Q_PROPERTY(QVariantList destinations READ destinations NOTIFY changed)
    Q_PROPERTY(QString noDestinationText READ noDestinationText NOTIFY changed)

public:
    explicit SaveDraft(BrowserModel &model);
    bool active() const { return m_draft.active(); }
    QVariantList destinations() const;
    QString noDestinationText() const;
    void begin(int index, const QString &id);
    void revalidate();
    Q_INVOKABLE void submit(int index, const QString &id);
    Q_INVOKABLE void cancel();

signals:
    void activeChanged();
    void changed();

private:
    BrowserModel &m_model;
    IPut::Client::SaveDraft m_draft;
};
