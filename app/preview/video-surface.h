// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "preview-player.h"

#include <QImage>
#include <QPointer>
#include <QQuickPaintedItem>

namespace iput::preview {

class VideoSurface : public QQuickPaintedItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(PreviewPlayer *player READ player WRITE setPlayer NOTIFY playerChanged FINAL)

public:
    explicit VideoSurface(QQuickItem *parent = nullptr);
    PreviewPlayer *player() const { return m_player; }
    void setPlayer(PreviewPlayer *player);
    void paint(QPainter *painter) override;

signals:
    void playerChanged();

private:
    void refreshFrame();
    QPointer<PreviewPlayer> m_player;
    QImage m_image;
};

} // namespace iput::preview
