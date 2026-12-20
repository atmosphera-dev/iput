// SPDX-License-Identifier: GPL-3.0-or-later
// Deliberate app races that the TSan lane must still report under tsan.supp,
// plus an SDL audio run whose internal thread must stay report-free.
#include <QCoreApplication>
#include <QHash>
#include <QMetaObject>
#include <QString>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>
#include <vector>

extern "C" {
#include <SDL.h>
#include <libavutil/frame.h>
#include <libswscale/swscale.h>
}

namespace {

void raceQHash() {
    QHash<QString, int> hash;
    for (int i = 0; i < 16; ++i)
        hash.insert(QString::fromLatin1("base%1").arg(i), i);
    std::atomic<int> ready{0};
    std::atomic<int> sink{0};
    std::thread writer([&] {
        ready.fetch_add(1);
        while (ready.load() < 2) {
        }
        for (int i = 0; i < 20000; ++i)
            hash.insert(QString::fromLatin1("key%1").arg(i % 64), i);
    });
    std::thread reader([&] {
        ready.fetch_add(1);
        while (ready.load() < 2) {
        }
        for (int i = 0; i < 20000; ++i)
            sink.fetch_add(hash.value(QString::fromLatin1("key%1").arg(i % 64)));
    });
    writer.join();
    reader.join();
    if (sink.load() == 123456789)
        return;
}

void raceSwsScale() {
    constexpr int width = 64;
    constexpr int height = 64;
    const size_t sourceBytes = size_t(width) * height * 3 / 2;
    std::vector<uint8_t> source(sourceBytes, 0);
    std::vector<uint8_t> output(size_t(width) * height * 4, 0);
    SwsContext *sws = sws_getContext(width, height, AV_PIX_FMT_YUV420P, width, height,
                                     AV_PIX_FMT_RGB32, SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!sws)
        return;
    const uint8_t *input[4] = {source.data(), source.data() + width * height,
                               source.data() + width * height + width * height / 4, nullptr};
    int inputStride[4] = {width, width / 2, width / 2, 0};
    uint8_t *destination[4] = {output.data(), nullptr, nullptr, nullptr};
    int outputStride[4] = {width * 4, 0, 0, 0};
    std::atomic<int> ready{0};
    std::atomic<bool> stop{false};
    std::atomic<uint32_t> sink{0};
    std::thread appWriter([&] {
        ready.fetch_add(1);
        while (ready.load() < 2) {
        }
        while (!stop.load(std::memory_order_relaxed)) {
            for (size_t i = 0; i < output.size(); ++i)
                output[i] = uint8_t(i);
        }
    });
    std::thread scaler([&] {
        ready.fetch_add(1);
        while (ready.load() < 2) {
        }
        for (int i = 0; i < 2000; ++i) {
            sws_scale(sws, input, inputStride, 0, height, destination, outputStride);
            // App code reads the scaled buffer it just passed to sws_scale.
            sink.fetch_add(output[0], std::memory_order_relaxed);
        }
        stop.store(true, std::memory_order_release);
    });
    appWriter.join();
    scaler.join();
    sws_freeContext(sws);
    if (sink.load() == 123456789)
        return;
}

void raceQtQueued(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    volatile int shared = 0;
    std::atomic<int> ready{0};
    std::atomic<bool> stop{false};
    std::atomic<int> sink{0};
    std::thread writer([&] {
        ready.fetch_add(1);
        while (ready.load() < 2) {
        }
        shared = shared + 1;
        while (!stop.load(std::memory_order_acquire))
            shared = shared + 1;
    });
    ready.fetch_add(1);
    while (ready.load() < 2) {
    }
    QMetaObject::invokeMethod(
        &app,
        [&] {
            for (int i = 0; i < 20000; ++i)
                sink.fetch_add(shared, std::memory_order_relaxed);
            stop.store(true, std::memory_order_release);
        },
        Qt::QueuedConnection);
    QCoreApplication::processEvents();
    writer.join();
    if (sink.load() == 123456789)
        return;
}

bool sdlAudio() {
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0)
        return false;
    std::atomic<int> callbacks{0};
    SDL_AudioSpec wanted{};
    wanted.freq = 48000;
    wanted.format = AUDIO_F32SYS;
    wanted.channels = 2;
    wanted.samples = 512;
    wanted.callback = [](void *userdata, uint8_t *, int) {
        static_cast<std::atomic<int> *>(userdata)->fetch_add(1, std::memory_order_relaxed);
    };
    wanted.userdata = &callbacks;
    SDL_AudioSpec obtained{};
    const SDL_AudioDeviceID device = SDL_OpenAudioDevice(nullptr, 0, &wanted, &obtained, 0);
    if (!device) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return false;
    }
    SDL_PauseAudioDevice(device, 0);
    for (int i = 0; i < 2000 && callbacks.load() == 0; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    SDL_PauseAudioDevice(device, 1);
    SDL_CloseAudioDevice(device);
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    return callbacks.load() > 0;
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 2)
        return 2;
    const QString mode = QString::fromLatin1(argv[1]);
    if (mode == "qhash")
        raceQHash();
    else if (mode == "sws_scale")
        raceSwsScale();
    else if (mode == "qt_queued")
        raceQtQueued(argc, argv);
    else if (mode == "sdl")
        return sdlAudio() ? 0 : 2;
    else
        return 2;
    return 0;
}
