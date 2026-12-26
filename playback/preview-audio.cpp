// SPDX-License-Identifier: GPL-3.0-or-later
#include "preview-audio.h"
#include "av-owners.h"
#include "preview-logic.h"

#include <algorithm>
#include <cstddef>
#include <utility>

#if defined(__SANITIZE_THREAD__)
#define IPUT_THREAD_SANITIZER 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define IPUT_THREAD_SANITIZER 1
#endif
#endif

#if defined(IPUT_THREAD_SANITIZER)
#include <sanitizer/tsan_interface.h>
#endif

namespace iput::preview {
namespace {

// SDL's audio stream lock lives in uninstrumented libSDL3 (through sdl2-compat), so
// ThreadSanitizer cannot see that the SDL callback and SDL_LockAudioDevice exclude
// each other. Model that lock for TSan without hiding app races outside it.
//
// The device token models SDL's other promise: callbacks run only between opening and
// closing the device. Creating SDL's thread doesn't show that order, because SDL runs
// one thread per output device and a new stream may join a thread that is already
// running. Only what happened before the open, or in callbacks before the close, is
// ordered. Everything in between still needs the lock.
#if defined(IPUT_THREAD_SANITIZER)
void streamLockCreate(void *token) {
    __tsan_mutex_create(token, 0);
}
void streamLockDestroy(void *token) {
    __tsan_mutex_destroy(token, 0);
}
void streamLockAcquire(void *token) {
    __tsan_mutex_pre_lock(token, 0);
    __tsan_mutex_post_lock(token, 0, 0);
}
void streamLockRelease(void *token) {
    __tsan_mutex_pre_unlock(token, 0);
    __tsan_mutex_post_unlock(token, 0);
}
void deviceOpening(void *token) {
    __tsan_release(token);
}
void deviceClosed(void *token) {
    __tsan_acquire(token);
}
void callbackBegins(void *token) {
    __tsan_acquire(token);
}
void callbackEnds(void *token) {
    __tsan_release(token);
}
#else
void streamLockCreate(void *) {}
void streamLockDestroy(void *) {}
void streamLockAcquire(void *) {}
void streamLockRelease(void *) {}
void deviceOpening(void *) {}
void deviceClosed(void *) {}
void callbackBegins(void *) {}
void callbackEnds(void *) {}
#endif

#undef IPUT_THREAD_SANITIZER

class StreamLockGuard {
public:
    explicit StreamLockGuard(void *token) : m_token(token) { streamLockAcquire(m_token); }
    ~StreamLockGuard() { streamLockRelease(m_token); }
    StreamLockGuard(const StreamLockGuard &) = delete;
    StreamLockGuard &operator=(const StreamLockGuard &) = delete;

private:
    void *m_token;
};

class CallbackGuard {
public:
    explicit CallbackGuard(void *token) : m_token(token) { callbackBegins(m_token); }
    ~CallbackGuard() { callbackEnds(m_token); }
    CallbackGuard(const CallbackGuard &) = delete;
    CallbackGuard &operator=(const CallbackGuard &) = delete;

private:
    void *m_token;
};

} // namespace

PreviewAudio::PreviewAudio(OpenDevice openDevice) : m_openDevice(std::move(openDevice)) {
    streamLockCreate(&m_streamLockToken);
}

PreviewAudio::~PreviewAudio() {
    close();
    streamLockDestroy(&m_streamLockToken);
}

void PreviewAudio::close() {
    m_device.reset();
    deviceClosed(&m_deviceToken);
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
    deviceOpening(&m_deviceToken);
    const Uint32 device = m_openDevice ? m_openDevice(nullptr, 0, &wanted, &obtained, 0)
                                       : SDL_OpenAudioDevice(nullptr, 0, &wanted, &obtained, 0);
    m_device = makeSdlDevice(device);
    m_period = size_t(obtained.samples);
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

void PreviewAudio::lockDevice() {
    SDL_LockAudioDevice(sdlDeviceId(m_device));
    streamLockAcquire(&m_streamLockToken);
}

void PreviewAudio::unlockDevice() {
    streamLockRelease(&m_streamLockToken);
    SDL_UnlockAudioDevice(sdlDeviceId(m_device));
}

void PreviewAudio::clearRing() {
    if (!m_device)
        return;
    lockDevice();
    m_read = 0;
    m_queued.store(0, std::memory_order_relaxed);
    unlockDevice();
}

size_t PreviewAudio::feed(quint64 media, std::span<const float> pcm, size_t silentFrames) {
    const std::scoped_lock lock(m_mutex);
    if (media != m_media || !m_configured || !m_device)
        return 0;
    lockDevice();
    const size_t queuedFrames = std::min(queued(), capacity);
    const size_t requested = silentFrames ? silentFrames : pcm.size() / size_t(channels);
    const size_t count = std::min(capacity - queuedFrames, requested);
    size_t write = (m_read + queuedFrames) % capacity;
    for (size_t i = 0; i < count; ++i) {
        for (int channel = 0; channel < channels; ++channel)
            m_ring[write * size_t(channels) + size_t(channel)] =
                silentFrames ? 0.0f : pcm[i * size_t(channels) + size_t(channel)];
        write = (write + 1) % capacity;
    }
    m_queued.store(queuedFrames + count, std::memory_order_relaxed);
    unlockDevice();
    return count;
}

void PreviewAudio::setGain(quint64 media, double gain) {
    const std::scoped_lock lock(m_mutex);
    if (media == m_media && m_configured)
        m_gain.store(float(gain), std::memory_order_relaxed);
}

void PreviewAudio::callback(void *userdata, uint8_t *bytes, int count) {
    if (!userdata || !bytes || count <= 0)
        return;
    auto &self = *static_cast<PreviewAudio *>(userdata);
    const CallbackGuard duringCallback(&self.m_deviceToken);
    const StreamLockGuard streamLock(&self.m_streamLockToken);
    auto *samples = reinterpret_cast<float *>(bytes);
    const size_t requested = size_t(count) / (sizeof(float) * size_t(channels));
    if (!containBoundary("audio callback", [&] { self.render(samples, requested); }))
        std::fill_n(samples, requested * size_t(channels), 0.0f);
}

void PreviewAudio::render(float *samples, size_t requested) {
    const size_t queuedFrames = queued();
    const size_t available = std::min(requested, queuedFrames);
    const float gain = m_gain.load(std::memory_order_relaxed);
    for (size_t i = 0; i < available; ++i) {
        for (int channel = 0; channel < channels; ++channel)
            samples[i * size_t(channels) + size_t(channel)] =
                m_ring[m_read * size_t(channels) + size_t(channel)] * gain;
        m_read = (m_read + 1) % capacity;
    }
    std::fill(samples + available * size_t(channels), samples + requested * size_t(channels), 0.0f);
    m_queued.store(queuedFrames - available, std::memory_order_relaxed);
}

} // namespace iput::preview
