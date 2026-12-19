// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QSize>
#include <QString>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>

namespace iput::preview {

// Native-endian RGB32 pixels, with display rotation left to the renderer.
struct PreviewFrame {
    QByteArray pixels;
    QSize size;
    int rotation = 0;
    bool isNull() const { return pixels.isEmpty(); }
};

struct PlaybackRequest {
    quint64 media = 0;
    quint64 seek = 0;
    QString path;
    qint64 seekMs = 0;
    bool video = false;
    bool play = false;
    double gain = 1.0;
};

struct PlaybackSnapshot {
    quint64 media = 0;
    quint64 seek = 0;
    QString error;
    QString resolution;
    qint64 positionMs = 0;
    qint64 durationMs = 0;
    quint64 audioFrames = 0;
    bool ready = false;
    bool ended = false;
    PreviewFrame frame;
};

class PreviewWorker {
public:
    PreviewWorker();
    ~PreviewWorker();
    void request(const PlaybackRequest &request);
    std::optional<PlaybackSnapshot> takeSnapshot();

private:
    void run();
    void publish(PlaybackSnapshot snapshot);

    std::mutex m_mutex;
    std::condition_variable m_changed;
    bool m_shutdown = false;
    quint64 m_revision = 0;
    PlaybackRequest m_request;
    std::optional<PlaybackSnapshot> m_snapshot;
    std::atomic<quint64> m_media = 0;
    std::thread m_thread;
};

} // namespace iput::preview
