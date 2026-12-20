// SPDX-License-Identifier: GPL-3.0-or-later
// Deliberate app races that the TSan lane must still report under tsan.supp.
#include <QHash>
#include <QString>

#include <atomic>
#include <cstdint>
#include <thread>
#include <vector>

extern "C" {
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

} // namespace

int main(int argc, char **argv) {
    if (argc != 2)
        return 2;
    const QString mode = QString::fromLatin1(argv[1]);
    if (mode == "qhash")
        raceQHash();
    else if (mode == "sws_scale")
        raceSwsScale();
    else
        return 2;
    return 0;
}
