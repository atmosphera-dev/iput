// SPDX-License-Identifier: GPL-3.0-or-later
#include "video-surface.h"

#include <QPainter>
#include <QtTest>

#include <atomic>
#include <thread>

using namespace Qt::StringLiterals;
using namespace iput::preview;

namespace iput::preview {
struct VideoSurfaceTestAccess {
    static void publish(VideoSurface &surface, QImage image) {
        surface.publishImage(std::move(image));
    }
};
} // namespace iput::preview

class VideoSurfaceHandoffTest : public QObject {
    Q_OBJECT

private slots:
    void swapsWhileRendering();
};

void VideoSurfaceHandoffTest::swapsWhileRendering() {
    VideoSurface surface;
    surface.setWidth(320);
    surface.setHeight(180);
    std::atomic<bool> stop{false};
    std::atomic<int> painted{0};
    std::thread render([&] {
        QImage canvas(320, 180, QImage::Format_RGB32);
        while (!stop.load(std::memory_order_acquire)) {
            canvas.fill(Qt::black);
            QPainter painter(&canvas);
            surface.paint(&painter);
            painted.fetch_add(1, std::memory_order_release);
        }
    });
    QTRY_VERIFY(painted.load(std::memory_order_acquire) > 0);
    for (int i = 0; i < 1000; ++i) {
        QImage frame(16 + (i % 17), 9 + (i % 7), QImage::Format_RGB32);
        frame.fill(QColor(20 + i % 200, 40 + i % 100, 80 + i % 50));
        VideoSurfaceTestAccess::publish(surface, std::move(frame));
        if (i % 10 == 0)
            std::this_thread::yield();
    }
    stop.store(true, std::memory_order_release);
    render.join();
    QVERIFY(painted.load() > 0);

    QImage canvas(320, 180, QImage::Format_RGB32);
    canvas.fill(Qt::black);
    {
        QPainter painter(&canvas);
        surface.paint(&painter);
    }
    QVERIFY(canvas.pixelColor(160, 90) != QColor(Qt::black));
}

QTEST_MAIN(VideoSurfaceHandoffTest)
#include "tst_video_surface_handoff.moc"
