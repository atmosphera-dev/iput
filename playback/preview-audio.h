// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "av-owners.h"

#include <QString>
#include <QtTypes>

#include <array>
#include <atomic>
#include <cstdint>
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
    int queued;
    int period;
    QString error;
};

// Session-owned SDL device and bounded interleaved float ring. Only the session
// thread changes the generation or configures the device; decoder calls carry
// their generation. Neither the mutex nor SDL's lock spans any file I/O.
class PreviewAudio {
public:
    static constexpr int rate = 48000;
    static constexpr int channels = 2;
    static constexpr int capacity = rate / 5;

    PreviewAudio() = default;
    ~PreviewAudio();
    PreviewAudio(const PreviewAudio &) = delete;
    PreviewAudio &operator=(const PreviewAudio &) = delete;

    void reset(quint64 media);
    void configure(quint64 media, AudioFormat format);
    void shutdown();
    std::optional<AudioState> state(quint64 media) const;
    void play(quint64 media, bool enabled);
    void clear(quint64 media);
    int feed(quint64 media, std::span<const float> pcm, int silentFrames = 0);
    void setGain(quint64 media, double gain);

private:
    friend struct PreviewAudioTestAccess;
    static void callback(void *userdata, uint8_t *bytes, int count);
    struct OpenResult {
        bool available;
        QString error;
    };
    OpenResult open();
    void close();
    void playDevice(bool enabled);
    void clearRing();
    int queued() const { return m_queued.load(std::memory_order_relaxed); }

    mutable std::mutex m_mutex;
    quint64 m_media = 0;
    std::optional<AudioFormat> m_format;
    OpenResult m_openResult{false, {}};
    bool m_configured = false;

    SdlDevice m_device;
    bool m_initialized = false;
    bool m_playing = false;
    int m_period = 0;
    int m_read = 0;
    std::atomic<int> m_queued = 0;
    std::atomic<float> m_gain = 1.0f;
    std::array<float, capacity * channels> m_ring{};
};

} // namespace iput::preview
