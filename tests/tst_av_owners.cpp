// SPDX-License-Identifier: GPL-3.0-or-later
#include "av-owners.h"
#include "qml-warning-test.h"

#include <QtTest>

using namespace iput::preview;

class AvOwnersTest : public iput::test::QmlWarningTest {
    Q_OBJECT

private slots:
    void freesNativeObjects();
    void sdlDeviceHandle();
};

void AvOwnersTest::freesNativeObjects() {
    auto frame = FramePtr(av_frame_alloc());
    QVERIFY(frame);
    frame.reset();
    QVERIFY(!frame);

    auto packet = PacketPtr(av_packet_alloc());
    QVERIFY(packet);
    packet.reset();
    QVERIFY(!packet);

    auto format = FormatContext(avformat_alloc_context());
    QVERIFY(format);
    format.reset();
    QVERIFY(!format);

    auto codec = CodecContext(avcodec_alloc_context3(avcodec_find_decoder(AV_CODEC_ID_PCM_S16LE)));
    QVERIFY(codec);
    codec.reset();
    QVERIFY(!codec);

    auto layout = makeChannelLayout();
    QVERIFY(layout);
    av_channel_layout_default(layout.get(), 2);
    QCOMPARE(layout->nb_channels, 2);
    layout.reset();
    QVERIFY(!layout);

    auto io = makeIOContext(1024, nullptr, [](void *, uint8_t *, int) { return 0; }, nullptr);
    QVERIFY(io);
    io.reset();
    QVERIFY(!io);
}

void AvOwnersTest::sdlDeviceHandle() {
    QCOMPARE(sdlDeviceId(SdlDevice{}), Uint32(0));
    QVERIFY(!makeSdlDevice(0));
    auto valid = makeSdlDevice(7);
    QVERIFY(valid);
    QCOMPARE(sdlDeviceId(valid), Uint32(7));
}

QTEST_MAIN(AvOwnersTest)
#include "tst_av_owners.moc"
