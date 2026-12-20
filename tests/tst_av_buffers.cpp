// SPDX-License-Identifier: GPL-3.0-or-later
#include "av-buffers.h"
#include "qml-warning-test.h"

extern "C" {
#include <libavcodec/avcodec.h>
}

#include <QtTest>

using namespace iput::preview;

class AvBuffersTest : public iput::test::QmlWarningTest {
    Q_OBJECT

private slots:
    void scaledFrameLayout();
    void scaledFrameRejectsInvalidSizes();
    void pcmLayout();
    void publishedBytesAreImmutable();
    void videoSizeValidation();
    void sampleCountValidation();
    void pcmCapacityValidation();
    void producedFramesValidation();
};

void AvBuffersTest::scaledFrameLayout() {
    const QSize size(17, 3);
    const auto frame = allocateScaledFrame(size);
    QVERIFY(!frame.isNull());
    QCOMPARE(frame.size, size);
    QCOMPARE(frame.bytesPerLine, 128);
    QCOMPARE(reinterpret_cast<quintptr>(frame.pixels.constData()) % 64, quintptr(0));
    const size_t visible = size_t(frame.bytesPerLine) * size_t(size.height());
    const size_t tail = size_t(scaledFrameTailChunk) + AV_INPUT_BUFFER_PADDING_SIZE;
    QVERIFY(frame.pixels.size() >= visible + tail);
    for (size_t i = visible; i < visible + tail; ++i)
        QCOMPARE(frame.pixels.constData()[i], char(0));

    const auto wide = allocateScaledFrame(QSize(641, 361));
    QVERIFY(!wide.isNull());
    QCOMPARE(wide.bytesPerLine, 2624);
    QCOMPARE(reinterpret_cast<quintptr>(wide.pixels.constData()) % 64, quintptr(0));
    QVERIFY(wide.pixels.size() >= size_t(wide.bytesPerLine) * 361 + size_t(scaledFrameTailChunk) +
                                      AV_INPUT_BUFFER_PADDING_SIZE);
}

void AvBuffersTest::scaledFrameRejectsInvalidSizes() {
    QVERIFY(allocateScaledFrame({}).isNull());
    QVERIFY(allocateScaledFrame(QSize(0, 10)).isNull());
    QVERIFY(allocateScaledFrame(QSize(-1, 10)).isNull());
    QVERIFY(allocateScaledFrame(QSize(maxVideoDimension + 1, 1)).isNull());
    QVERIFY(allocateScaledFrame(QSize(1, maxVideoDimension + 1)).isNull());
    QVERIFY(allocateScaledFrame(QSize(16384, 16384)).isNull());
    QVERIFY(!allocateScaledFrame(QSize(1, 1)).isNull());
    QVERIFY(!allocateScaledFrame(QSize(maxVideoDimension, 1)).isNull());
}

void AvBuffersTest::pcmLayout() {
    auto pcm = allocatePcm(100, 2);
    QVERIFY(!pcm.samples.isEmpty());
    QCOMPARE(pcm.capacity, 100);
    QCOMPARE(pcm.channels, 2);
    QCOMPARE(reinterpret_cast<quintptr>(pcm.samples.constData()) % 64, quintptr(0));
    const size_t marginStart = size_t(100) * 2 * sizeof(float);
    const size_t minimum =
        size_t(100 + pcmMarginFrames) * 2 * sizeof(float) + AV_INPUT_BUFFER_PADDING_SIZE;
    QVERIFY(pcm.samples.size() >= minimum);
    for (size_t i = marginStart; i < pcm.samples.size(); ++i)
        QCOMPARE(pcm.samples.constData()[i], char(0));
    pcm.data()[0] = 1.5f;
    pcm.data()[1] = -0.5f;
    const auto frames = pcm.frames(1);
    QCOMPARE(frames.size(), size_t(2));
    QCOMPARE(frames[0], 1.5f);
    QCOMPARE(frames[1], -0.5f);
    QVERIFY(pcm.frames(size_t(-1)).empty());
    QVERIFY(pcm.frames(size_t(pcm.capacity) + 1).empty());
    QVERIFY(pcm.frames(0).empty());
    auto sharedPcm = pcm;
    QVERIFY(pcm.data() == nullptr);
    QVERIFY(sharedPcm.data() == nullptr);

    QVERIFY(allocatePcm(0, 2).samples.isEmpty());
    QVERIFY(allocatePcm(-1, 2).samples.isEmpty());
    QVERIFY(allocatePcm(100, 0).samples.isEmpty());
    QVERIFY(allocatePcm(100, maxAudioChannels + 1).samples.isEmpty());
    QVERIFY(allocatePcm(maxAudioSamples + 1, 1).samples.isEmpty());
}

void AvBuffersTest::publishedBytesAreImmutable() {
    auto scaled = allocateScaledFrame(QSize(17, 3));
    QVERIFY(!scaled.isNull());
    QVERIFY(scaled.pixels.data() != nullptr);
    scaled.pixels.data()[0] = 0x5a;
    auto retainedByRenderer = scaled.pixels;
    QVERIFY(scaled.pixels.data() == nullptr);
    auto retainedCopy = retainedByRenderer;
    QVERIFY(retainedCopy.data() == nullptr);
    QCOMPARE(retainedByRenderer.constData()[0], char(0x5a));
    retainedCopy = AlignedBytes{};
    QVERIFY(scaled.pixels.data() == nullptr);
    retainedByRenderer = AlignedBytes{};
    QVERIFY(scaled.pixels.data() != nullptr);
    QCOMPARE(scaled.pixels.constData()[0], char(0x5a));
}

void AvBuffersTest::videoSizeValidation() {
    AVFrame frame{};
    frame.width = 17;
    frame.height = 13;
    auto size = validatedVideoSize(&frame);
    QVERIFY(size);
    QCOMPARE(size->width, 17);
    QCOMPARE(size->height, 13);

    frame.width = maxVideoDimension;
    frame.height = 1;
    QVERIFY(validatedVideoSize(&frame));

    frame.width = 0;
    QVERIFY(!validatedVideoSize(&frame));
    frame.width = -1;
    QVERIFY(!validatedVideoSize(&frame));
    frame.width = maxVideoDimension + 1;
    frame.height = 1;
    QVERIFY(!validatedVideoSize(&frame));
    frame.width = 1;
    frame.height = maxVideoDimension + 1;
    QVERIFY(!validatedVideoSize(&frame));
    frame.width = 16384;
    frame.height = 16384;
    QVERIFY(!validatedVideoSize(&frame));
    QVERIFY(!validatedVideoSize(nullptr));
}

void AvBuffersTest::sampleCountValidation() {
    AVFrame frame{};
    frame.nb_samples = 1024;
    frame.sample_rate = 48000;
    frame.ch_layout.nb_channels = 2;
    auto sample = validatedSampleCount(&frame);
    QVERIFY(sample);
    QCOMPARE(sample->samples, 1024);
    QCOMPARE(sample->rate, 48000);
    QCOMPARE(sample->channels, 2);

    frame.nb_samples = maxAudioSamples;
    frame.sample_rate = maxAudioRate;
    frame.ch_layout.nb_channels = maxAudioChannels;
    QVERIFY(validatedSampleCount(&frame));

    frame.nb_samples = 0;
    QVERIFY(!validatedSampleCount(&frame));
    frame.nb_samples = maxAudioSamples + 1;
    QVERIFY(!validatedSampleCount(&frame));
    frame.nb_samples = 1;
    frame.sample_rate = 0;
    QVERIFY(!validatedSampleCount(&frame));
    frame.sample_rate = maxAudioRate + 1;
    QVERIFY(!validatedSampleCount(&frame));
    frame.sample_rate = 48000;
    frame.ch_layout.nb_channels = 0;
    QVERIFY(!validatedSampleCount(&frame));
    frame.ch_layout.nb_channels = maxAudioChannels + 1;
    QVERIFY(!validatedSampleCount(&frame));
    QVERIFY(!validatedSampleCount(nullptr));
}

void AvBuffersTest::pcmCapacityValidation() {
    QCOMPARE(validatedPcmCapacity(1), std::optional<int>(1));
    QCOMPARE(validatedPcmCapacity(maxAudioSamples), std::optional<int>(maxAudioSamples));
    QVERIFY(!validatedPcmCapacity(0));
    QVERIFY(!validatedPcmCapacity(-1));
    QVERIFY(!validatedPcmCapacity(maxAudioSamples + 1));
}

void AvBuffersTest::producedFramesValidation() {
    QCOMPARE(validatedProducedFrames(0, 100), std::optional<size_t>(0));
    QCOMPARE(validatedProducedFrames(100, 100), std::optional<size_t>(100));
    QVERIFY(!validatedProducedFrames(-1, 100));
    QVERIFY(!validatedProducedFrames(101, 100));
    QVERIFY(!validatedProducedFrames(1, 0));
}

QTEST_MAIN(AvBuffersTest)
#include "tst_av_buffers.moc"
