// SPDX-License-Identifier: GPL-3.0-or-later
#include "preview-audio.h"
#include "av-owners.h"

#include <algorithm>

namespace iput::preview {

PreviewAudio::~PreviewAudio() {
    close();
}

void PreviewAudio::close() {
    m_device.reset();
    if (m_initialized) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        m_initialized = false;
    }
    m_period = 0;
    m_playing = false;
}

void PreviewAudio::reset(quint64 media) {
    const std::scoped_lock lock(m_mutex);
    m_media = media;
    m_configured = false;
    playDevice(false);
    clearRing();
}

void PreviewAudio::configure(quint64 media, AudioFormat format) {
    const std::scoped_lock lock(m_mutex);
    if (media != m_media || m_configured)
        return;
    // The source format is the device reuse key. Libav still normalizes PCM to
    // the float stereo ring, including source layouts SDL cannot play directly.
    if (m_format != format) {
        close();
        m_openResult = open();
        m_format = format;
    }
    m_configured = true;
}

void PreviewAudio::shutdown() {
    const std::scoped_lock lock(m_mutex);
    m_configured = false;
    close();
}

std::optional<AudioState> PreviewAudio::state(quint64 media) const {
    const std::scoped_lock lock(m_mutex);
    if (media != m_media || !m_configured)
        return {};
    return AudioState{m_openResult.available, queued(), m_period, m_openResult.error};
}

PreviewAudio::OpenResult PreviewAudio::open() {
    // SDL is an audio backend, not the owner of the application's event loop.
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    m_initialized = SDL_InitSubSystem(SDL_INIT_AUDIO) == 0;
    if (!m_initialized)
        return {false, QString::fromUtf8(SDL_GetError())};
    SDL_AudioSpec wanted{};
    wanted.freq = rate;
    wanted.format = AUDIO_F32SYS;
    wanted.channels = channels;
    wanted.samples = 512;
    wanted.callback = callback;
    wanted.userdata = this;
    SDL_AudioSpec obtained{};
    m_device = makeSdlDevice(SDL_OpenAudioDevice(nullptr, 0, &wanted, &obtained, 0));
    m_period = obtained.samples;
    if (!m_device)
        return {false, QString::fromUtf8(SDL_GetError())};
    return {true, {}};
}

void PreviewAudio::play(quint64 media, bool enabled) {
    const std::scoped_lock lock(m_mutex);
    if (media == m_media && m_configured)
        playDevice(enabled);
}

void PreviewAudio::playDevice(bool enabled) {
    if (m_device && m_playing != enabled) {
        SDL_PauseAudioDevice(sdlDeviceId(m_device), enabled ? 0 : 1);
        m_playing = enabled;
    }
}

void PreviewAudio::clear(quint64 media) {
    const std::scoped_lock lock(m_mutex);
    if (media == m_media && m_configured)
        clearRing();
}

void PreviewAudio::clearRing() {
    if (!m_device)
        return;
    SDL_LockAudioDevice(sdlDeviceId(m_device));
    m_read = 0;
    m_queued.store(0, std::memory_order_relaxed);
    SDL_UnlockAudioDevice(sdlDeviceId(m_device));
}

int PreviewAudio::feed(quint64 media, std::span<const float> pcm, int silentFrames) {
    const std::scoped_lock lock(m_mutex);
    if (media != m_media || !m_configured || !m_device)
        return 0;
    SDL_LockAudioDevice(sdlDeviceId(m_device));
    const auto queuedFrames = queued();
    const int count =
        std::min(capacity - queuedFrames, silentFrames ? silentFrames : int(pcm.size() / channels));
    int write = (m_read + queuedFrames) % capacity;
    for (int i = 0; i < count; ++i) {
        for (int channel = 0; channel < channels; ++channel)
            m_ring[write * channels + channel] = silentFrames ? 0 : pcm[i * channels + channel];
        write = (write + 1) % capacity;
    }
    m_queued.store(queuedFrames + count, std::memory_order_relaxed);
    SDL_UnlockAudioDevice(sdlDeviceId(m_device));
    return count;
}

void PreviewAudio::setGain(quint64 media, double gain) {
    const std::scoped_lock lock(m_mutex);
    if (media == m_media && m_configured)
        m_gain.store(float(gain), std::memory_order_relaxed);
}

void PreviewAudio::callback(void *userdata, uint8_t *bytes, int count) {
    auto &self = *static_cast<PreviewAudio *>(userdata);
    auto *samples = reinterpret_cast<float *>(bytes);
    const int requested = count / (int(sizeof(float)) * channels);
    const int queuedFrames = self.queued();
    const int available = std::min(requested, queuedFrames);
    const float gain = self.m_gain.load(std::memory_order_relaxed);
    for (int i = 0; i < available; ++i) {
        for (int channel = 0; channel < channels; ++channel)
            samples[i * channels + channel] = self.m_ring[self.m_read * channels + channel] * gain;
        self.m_read = (self.m_read + 1) % capacity;
    }
    std::fill(samples + available * channels, samples + requested * channels, 0.0f);
    self.m_queued.store(queuedFrames - available, std::memory_order_relaxed);
}

} // namespace iput::preview
