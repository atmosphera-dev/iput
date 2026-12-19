// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <span>

namespace iput::preview {

// A bounded interleaved float ring. All ring accesses outside SDL's callback
// are under the device lock; codec work and GUI code never take that lock.
class PreviewAudio {
public:
    static constexpr int rate = 48000;
    static constexpr int channels = 2;
    static constexpr int capacity = rate / 5;

    PreviewAudio() = default;
    ~PreviewAudio();
    PreviewAudio(const PreviewAudio &) = delete;
    PreviewAudio &operator=(const PreviewAudio &) = delete;

    bool open();
    bool valid() const { return m_device != 0; }
    void play(bool enabled);
    void clear();
    int queue(std::span<const float> pcm, int silentFrames = 0);
    void setGain(double gain) { m_gain.store(float(gain), std::memory_order_relaxed); }
    int queued() const { return m_queued.load(std::memory_order_relaxed); }
    int period() const { return m_period; }

private:
    friend struct PreviewAudioTestAccess;
    static void callback(void *userdata, uint8_t *bytes, int count);

    uint32_t m_device = 0;
    bool m_initialized = false;
    bool m_playing = false;
    int m_period = 0;
    int m_read = 0;
    std::atomic<int> m_queued = 0;
    std::atomic<float> m_gain = 1.0f;
    std::array<float, capacity * channels> m_ring{};
};

} // namespace iput::preview
