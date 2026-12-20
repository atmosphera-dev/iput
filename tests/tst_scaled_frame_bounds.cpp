// SPDX-License-Identifier: GPL-3.0-or-later
#include "av-buffers.h"
#include "qml-warning-test.h"

#include <QCoreApplication>
#include <QProcess>
#include <QProcessEnvironment>
#include <QtTest>

#include <csignal>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libswscale/swscale.h>
}

using namespace Qt::StringLiterals;
using namespace iput::preview;

namespace {

struct GuardedBuffer {
    void *base = MAP_FAILED;
    size_t mapLength = 0;
    uint8_t *data = nullptr;
    size_t size = 0;

    ~GuardedBuffer() { reset(); }

    void reset() {
        if (base != MAP_FAILED) {
            munmap(base, mapLength);
            base = MAP_FAILED;
        }
        mapLength = 0;
        data = nullptr;
        size = 0;
    }

    bool allocate(size_t bytes) {
        reset();
        const long pageSize = sysconf(_SC_PAGESIZE);
        if (pageSize <= 0 || bytes == 0)
            return false;
        const size_t ps = size_t(pageSize);
        const size_t pages = (bytes + ps - 1) / ps;
        const size_t length = (pages + 1) * ps;
        void *mapping =
            mmap(nullptr, length, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (mapping == MAP_FAILED)
            return false;
        if (mprotect(static_cast<char *>(mapping) + pages * ps, ps, PROT_NONE) != 0) {
            munmap(mapping, length);
            return false;
        }
        base = mapping;
        mapLength = length;
        data = static_cast<uint8_t *>(mapping) + pages * ps - bytes;
        size = bytes;
        return true;
    }
};

AVFrame *sourceFrame(AVPixelFormat format, int width, int height) {
    AVFrame *frame = av_frame_alloc();
    if (!frame)
        return nullptr;
    frame->format = format;
    frame->width = width;
    frame->height = height;
    if (av_frame_get_buffer(frame, 32) < 0) {
        av_frame_free(&frame);
        return nullptr;
    }
    for (int i = 0; i < AV_NUM_DATA_POINTERS; ++i) {
        if (frame->buf[i])
            std::memset(frame->buf[i]->data, 0, frame->buf[i]->size);
    }
    return frame;
}

void faultExitHandler(int) {
    _exit(42);
}

void runOldLayoutProbe() {
    struct sigaction action{};
    action.sa_handler = faultExitHandler;
    sigemptyset(&action.sa_mask);
    sigaction(SIGSEGV, &action, nullptr);

    constexpr int width = 570;
    constexpr int height = 360;
    GuardedBuffer guarded;
    if (!guarded.allocate(size_t(width) * 4 * size_t(height)))
        _exit(3);
    AVFrame *source = sourceFrame(AV_PIX_FMT_YUV420P, width, height);
    if (!source)
        _exit(4);
    SwsContext *sws = sws_getContext(width, height, AV_PIX_FMT_YUV420P, width, height,
                                     AV_PIX_FMT_RGB32, SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!sws)
        _exit(5);
    int strides[4] = {width * 4};
    uint8_t *output[4] = {guarded.data};
    const int lines = sws_scale(sws, source->data, source->linesize, 0, height, output, strides);
    sws_freeContext(sws);
    av_frame_free(&source);
    _exit(lines == height ? 0 : 1);
}

} // namespace

class ScaledFrameBoundsTest : public iput::test::QmlWarningTest {
    Q_OBJECT

private slots:
    void everyWidthFitsGuardPage();
    void oldExactLayoutFaults();
    void oldLayoutProbe();
};

void ScaledFrameBoundsTest::everyWidthFitsGuardPage() {
    const AVPixelFormat formats[] = {AV_PIX_FMT_YUV420P, AV_PIX_FMT_YUV422P, AV_PIX_FMT_NV12};
    const int heights[] = {1, 2, 360};
    constexpr int maxWidth = 1300;
    for (const auto format : formats) {
        for (const int height : heights) {
            AVFrame *source = sourceFrame(format, maxWidth, height);
            QVERIFY(source);
            SwsContext *sws = nullptr;
            for (int width = 1; width <= maxWidth; ++width) {
                source->width = width;
                const auto scaled = allocateScaledFrame(QSize(width, height));
                QVERIFY2(
                    !scaled.isNull(),
                    qPrintable(u"allocate failed width=%1 height=%2"_s.arg(width).arg(height)));
                const size_t visible = size_t(scaled.bytesPerLine) * size_t(height);
                QCOMPARE(scaled.bytesPerLine % 64, 0);
                QVERIFY(scaled.pixels.size() >=
                        visible + size_t(scaledFrameTailChunk) + AV_INPUT_BUFFER_PADDING_SIZE);
                GuardedBuffer guarded;
                QVERIFY2(guarded.allocate(scaled.pixels.size()),
                         qPrintable(u"guard mmap failed width=%1"_s.arg(width)));
                QCOMPARE(reinterpret_cast<quintptr>(guarded.data) % 64, quintptr(0));
                sws =
                    sws_getCachedContext(sws, width, height, format, width, height,
                                         AV_PIX_FMT_RGB32, SWS_BILINEAR, nullptr, nullptr, nullptr);
                QVERIFY2(sws, qPrintable(u"sws context failed width=%1"_s.arg(width)));
                int strides[4] = {scaled.bytesPerLine};
                uint8_t *output[4] = {guarded.data};
                const int lines =
                    sws_scale(sws, source->data, source->linesize, 0, height, output, strides);
                QVERIFY2(lines == height,
                         qPrintable(u"sws_scale width=%1 height=%2 format=%3 lines=%4"_s.arg(width)
                                        .arg(height)
                                        .arg(int(format))
                                        .arg(lines)));
            }
            sws_freeContext(sws);
            av_frame_free(&source);
        }
    }
}

void ScaledFrameBoundsTest::oldExactLayoutFaults() {
    QProcess process;
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert(u"IPUT_SCALED_OLD_LAYOUT"_s, u"1"_s);
    process.setProcessEnvironment(environment);
    process.start(QCoreApplication::applicationFilePath(), {u"oldLayoutProbe"_s});
    QVERIFY(process.waitForStarted());
    QVERIFY(process.waitForFinished(30000));
    if (process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0)
        QSKIP("old exact-size layout did not overflow on this FFmpeg/CPU path");
    const bool crashed = process.exitStatus() == QProcess::CrashExit;
    const bool faulted = process.exitStatus() == QProcess::NormalExit && process.exitCode() == 42;
    QVERIFY2(crashed || faulted,
             qPrintable(u"old exact layout probe failed unexpectedly: status=%1 code=%2 stderr=%3"_s
                            .arg(int(process.exitStatus()))
                            .arg(process.exitCode())
                            .arg(QString::fromUtf8(process.readAllStandardError()))));
}

void ScaledFrameBoundsTest::oldLayoutProbe() {
    if (qEnvironmentVariableIsEmpty("IPUT_SCALED_OLD_LAYOUT"))
        QSKIP("Runs only as the old-layout child probe.");
    runOldLayoutProbe();
}

QTEST_MAIN(ScaledFrameBoundsTest)
#include "tst_scaled_frame_bounds.moc"
