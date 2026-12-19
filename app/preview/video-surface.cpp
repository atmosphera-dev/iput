// SPDX-License-Identifier: GPL-3.0-or-later
#include "video-surface.h"

#include <QPainter>

namespace iput::preview {

VideoSurface::VideoSurface(QQuickItem *parent) : QQuickPaintedItem(parent) {
    setFillColor(Qt::black);
    setOpaquePainting(true);
}

void VideoSurface::setPlayer(MediaPreviewPlayer *player) {
    if (m_player == player)
        return;
    if (m_player)
        disconnect(m_player, nullptr, this, nullptr);
    m_player = player;
    if (player) {
        connect(player, &MediaPreviewPlayer::frameChanged, this, &VideoSurface::refreshFrame);
        connect(player, &QObject::destroyed, this, [this] {
            refreshFrame();
            emit playerChanged();
        });
    }
    refreshFrame();
    emit playerChanged();
}

void VideoSurface::refreshFrame() {
    m_image = m_player ? m_player->frame() : QImage();
    update();
}

void VideoSurface::paint(QPainter *painter) {
    if (m_image.isNull())
        return;
    const auto fitted = QSizeF(m_image.size()).scaled(width(), height(), Qt::KeepAspectRatio);
    QRectF target(QPointF{}, fitted);
    target.moveCenter(boundingRect().center());
    painter->setRenderHint(QPainter::SmoothPixmapTransform);
    painter->drawImage(target, m_image);
}

} // namespace iput::preview
