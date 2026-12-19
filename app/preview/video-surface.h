// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media-preview-player.h"

#include <QPointer>
#include <QQuickPaintedItem>

namespace iput::preview {

class VideoSurface : public QQuickPaintedItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(iput::preview::MediaPreviewPlayer *player READ player WRITE setPlayer NOTIFY
                   playerChanged FINAL)

public:
    explicit VideoSurface(QQuickItem *parent = nullptr);
    MediaPreviewPlayer *player() const { return m_player; }
    void setPlayer(MediaPreviewPlayer *player);
    void paint(QPainter *painter) override;

signals:
    void playerChanged();

private:
    void refreshFrame();
    QPointer<MediaPreviewPlayer> m_player;
    QImage m_image;
};

} // namespace iput::preview
