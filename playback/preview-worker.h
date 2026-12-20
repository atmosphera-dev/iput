// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "av-buffers.h"
#include "preview-audio.h"

#include <QSize>
#include <QString>

#include <functional>
#include <memory>
#include <optional>
#include <thread>

class QFile;

namespace iput::preview {

using OpenMediaFile = std::function<std::unique_ptr<QFile>(const QString &)>;

// Native-endian RGB32 pixels, with display rotation left to the renderer.
struct PreviewFrame {
    AlignedBytes pixels;
    QSize size;
    int bytesPerLine = 0;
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
    std::optional<AudioFormat> audioFormat;
    QString audioUnavailableReason;
};

class PreviewWorker {
public:
    PreviewWorker(PlaybackRequest request, OpenMediaFile openMedia,
                  const std::shared_ptr<PreviewAudio> &output);
    ~PreviewWorker();
    void request(const PlaybackRequest &request);
    std::optional<PlaybackSnapshot> takeSnapshot();
    bool finished() const;

private:
    friend class WorkerSupervisor;
    struct State;
    void cancel();
    static void run(std::shared_ptr<State> state, OpenMediaFile openMedia,
                    std::weak_ptr<PreviewAudio> output);

    std::shared_ptr<State> m_state;
    std::thread m_thread;
};

} // namespace iput::preview
