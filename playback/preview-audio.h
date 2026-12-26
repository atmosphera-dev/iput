// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "av-owners.h"

#include <QString>
#include <QtTypes>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <span>

namespace iput::preview {

struct AudioFormat {
    int rate;
    int channels;
    bool operator==(const AudioFormat &) const = default;
};

struct AudioState {
    bool available;
    size_t queued;
    size_t period;
    QString error;
};

// Session-owned SDL device and bounded interleaved float ring. Only the session
// thread changes the generation or configures the device; decoder calls carry
// their generation. Neither the mutex nor SDL's lock spans any file I/O.
class PreviewAudio {
public:
    static constexpr int rate = 48000;
    static constexpr int channels = 2;
    static constexpr size_t capacity = size_t(rate / 5);

    using OpenDevice =
        std::function<Uint32(const char *, int, const SDL_AudioSpec *, SDL_AudioSpec *, int)>;

    explicit PreviewAudio(OpenDevice openDevice = {});
    ~PreviewAudio();
    PreviewAudio(const PreviewAudio &) = delete;
    PreviewAudio &operator=(const PreviewAudio &) = delete;

    void reset(quint64 media);
    void configure(quint64 media, AudioFormat format);
    void shutdown();
    std::optional<AudioState> state(quint64 media) const;
    void play(quint64 media, bool enabled);
    void clear(quint64 media);
    size_t feed(quint64 media, std::span<const float> pcm, size_t silentFrames = 0);
    void setGain(quint64 media, double gain);

private:
    friend struct PreviewAudioTestAccess;
    static void callback(void *userdata, uint8_t *bytes, int count);
    void render(float *samples, size_t requested);
    struct OpenResult {
        bool available;
        QString error;
    };
    OpenResult open();
    void close();
    void playDevice(bool enabled);
    void clearRing();
    void lockDevice();
    void unlockDevice();
    size_t queued() const { return m_queued.load(std::memory_order_relaxed); }

    mutable std::mutex m_mutex;
    OpenDevice m_openDevice;
    quint64 m_media = 0;
    std::optional<AudioFormat> m_format;
    OpenResult m_openResult{false, {}};
    bool m_configured = false;

    SdlDevice m_device;
    int m_streamLockToken = 0;
    int m_deviceToken = 0;
    bool m_initialized = false;
    bool m_playing = false;
    size_t m_period = 0;
    size_t m_read = 0;
    std::atomic<size_t> m_queued{0};
    std::atomic<float> m_gain{1.0f};
    std::array<float, capacity * size_t(channels)> m_ring{};
};

} // namespace iput::preview
