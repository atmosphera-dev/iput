// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "preview-player.h"

#include <QImage>
#include <QPointer>
#include <QQuickPaintedItem>

#include <memory>
#include <mutex>

namespace iput::preview {

struct VideoSurfaceTestAccess;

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
    friend struct VideoSurfaceTestAccess;
    void refreshFrame();
    void publishImage(QImage image);
    QPointer<PreviewPlayer> m_player;
    mutable std::mutex m_imageMutex;
    std::shared_ptr<const QImage> m_image;
};

} // namespace iput::preview
