// SPDX-License-Identifier: GPL-3.0-or-later
#include "video-surface.h"

#include <QPainter>
#include <QTransform>

#include <utility>

namespace iput::preview {

VideoSurface::VideoSurface(QQuickItem *parent) : QQuickPaintedItem(parent) {
    setFillColor(Qt::black);
    setOpaquePainting(true);
}

void VideoSurface::setPlayer(PreviewPlayer *player) {
    if (m_player == player)
        return;
    if (m_player) {
        disconnect(m_player, nullptr, this, nullptr);
        disconnect(&m_player->session(), nullptr, this, nullptr);
    }
    m_player = player;
    if (player) {
        connect(&player->session(), &PreviewSession::frameChanged, this,
                &VideoSurface::refreshFrame);
        connect(player, &QObject::destroyed, this, [this] {
            refreshFrame();
            emit playerChanged();
        });
    }
    refreshFrame();
    emit playerChanged();
}

void VideoSurface::refreshFrame() {
    if (!m_player || m_player->session().frame().isNull()) {
        m_image = {};
    } else {
        const auto &frame = m_player->session().frame();
        // Retain the decoded pixels without copying them into the UI. QImage releases the
        // shared aligned buffer when the renderer drops its last reference.
        auto *pixels = new AlignedBytes(frame.pixels);
        QImage image(
            reinterpret_cast<const uchar *>(pixels->constData()), frame.size.width(),
            frame.size.height(), frame.bytesPerLine, QImage::Format_RGB32,
            [](void *data) { delete static_cast<AlignedBytes *>(data); }, pixels);
        m_image = frame.rotation ? image.transformed(QTransform().rotate(frame.rotation))
                                 : std::move(image);
    }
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
