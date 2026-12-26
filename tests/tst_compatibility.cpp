// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/compatibility.h"

#include <QtTest/QtTest>

using namespace iput::core;
using namespace Qt::StringLiterals;

namespace {

ProbeResult mp3Probe() {
    ProbeStream audio;
    audio.index = 0;
    audio.type = StreamType::Audio;
    audio.codec = u"mp3"_s;
    audio.mpegVersion = MpegVersion::V1;
    audio.mpegLayer = 3;
    audio.channels = 2;
    audio.sampleRate = 44100;
    audio.bitRate = 197312; // VBR average need not be a standardized frame bitrate.

    ProbeResult probe;
    probe.container = Container::Mp3;
    probe.sizeBytes = 120000;
    probe.durationMs = 5000;
    probe.streams = {audio};
    return probe;
}

ProbeResult mp4Probe() {
    ProbeStream video;
    video.index = 1;
    video.type = StreamType::Video;
    video.codec = u"h264"_s;
    video.profile = u"Constrained Baseline"_s;
    video.width = 640;
    video.height = 480;
    video.maxFrameRate = {30, 1};
    video.level = 30;
    video.pixelFormat = u"yuv420p"_s;
    video.fieldOrder = FieldOrder::Progressive;
    video.hasBFrames = false;
    video.bitRate = 1200000;
    video.peakBitRate = 1500000;

    ProbeStream audio;
    audio.index = 2;
    audio.type = StreamType::Audio;
    audio.codec = u"aac"_s;
    audio.profile = u"LC"_s;
    audio.channels = 2;
    audio.channelLayout = u"stereo"_s;
    audio.sampleRate = 48000;
    audio.bitRate = 160000;

    ProbeResult probe;
    probe.container = Container::Mp4;
    probe.sizeBytes = 850000;
    probe.durationMs = 5000;
    probe.ordinaryUnencryptedMp4 = true;
    probe.streams = {video, audio};
    return probe;
}

} // namespace

class CompatibilityTest : public QObject {
    Q_OBJECT

private slots:
    void onlyMeasuredUnambiguousFlacMusicConverts() {
        auto flac = mp3Probe();
        flac.inputPath = u"/Music/song.flac"_s;
        flac.container = Container::Other;
        flac.streams[0].codec = u"flac"_s;
        QVERIFY(convertibleMusic(flac));
        QVERIFY(!musicAudioFormat(flac).format);
        QVERIFY(!isIpodReady(flac));
        auto bad = flac;
        bad.durationMs = 0;
        QVERIFY(!convertibleMusic(bad));
        bad = flac;
        bad.sizeBytes = 0;
        QVERIFY(!convertibleMusic(bad));
        bad = flac;
        bad.container = Container::Unknown;
        QVERIFY(!convertibleMusic(bad));
        for (const auto &codec : {u"opus"_s, u"vorbis"_s, u"wmav2"_s, u"aac"_s}) {
            bad = flac;
            bad.streams[0].codec = codec;
            QVERIFY(!convertibleMusic(bad));
        }
        bad = flac;
        bad.inputPath = u"/Music/song.M4P"_s;
        // Container/codec decide conversion; real protected M4P probes as MP4.
        bad.container = Container::Mp4;
        QVERIFY(!convertibleMusic(bad));
        bad = flac;
        bad.streams.append(bad.streams.first());
        bad.streams.last().index = 1;
        QVERIFY(!convertibleMusic(bad));
        bad.streams.first().isDefault = true;
        QVERIFY(convertibleMusic(bad));
        bad.streams.last().isDefault = true;
        QVERIFY(!convertibleMusic(bad));
        bad = flac;
        auto video = mp4Probe().streams.first();
        video.attachedPicture = true;
        bad.streams.append(video);
        QVERIFY(convertibleMusic(bad));
        bad.streams.last().attachedPicture = false;
        QVERIFY(!convertibleMusic(bad));
    }

    void convertibleMusicSuffixIsFlacOnly() {
        QVERIFY(convertibleMusicSuffix(u"flac"_s));
        QVERIFY(convertibleMusicSuffix(u"FLAC"_s));
        for (const auto &suffix :
             {u"mp3"_s, u"m4a"_s, u"m4p"_s, u"ogg"_s, u"opus"_s, u"wma"_s, QString{}})
            QVERIFY(!convertibleMusicSuffix(suffix));
    }

    void aacMusicFormats_data() {
        QTest::addColumn<QString>("codec");
        QTest::addColumn<QString>("profile");
        QTest::addColumn<int>("channels");
        QTest::addColumn<int>("rate");
        QTest::addColumn<int>("bitRate");
        QTest::addColumn<bool>("ordinary");
        QTest::addColumn<QString>("suffix");
        QTest::addColumn<bool>("movingVideo");
        QTest::addColumn<bool>("accepted");
        QTest::newRow("mono low rate")
            << u"aac"_s << u"LC"_s << 1 << 8000 << 24000 << true << u"m4a"_s << false << true;
        QTest::newRow("stereo upper limits")
            << u"aac"_s << u"LC"_s << 2 << 48000 << 320000 << true << u"m4a"_s << false << true;
        QTest::newRow("HE-AAC") << u"aac"_s << u"HE-AAC"_s << 2 << 44100 << 128000 << true
                                << u"m4a"_s << false << false;
        QTest::newRow("ALAC") << u"alac"_s << QString() << 2 << 44100 << 128000 << true << u"m4a"_s
                              << false << false;
        QTest::newRow("surround") << u"aac"_s << u"LC"_s << 6 << 44100 << 128000 << true << u"m4a"_s
                                  << false << false;
        QTest::newRow("out-of-range sample rate")
            << u"aac"_s << u"LC"_s << 2 << 96000 << 128000 << true << u"m4a"_s << false << false;
        QTest::newRow("bit rate above limit")
            << u"aac"_s << u"LC"_s << 2 << 44100 << 320001 << true << u"m4a"_s << false << false;
        QTest::newRow("nonordinary MP4")
            << u"aac"_s << u"LC"_s << 2 << 44100 << 128000 << false << u"m4a"_s << false << false;
        QTest::newRow("protected M4P suffix")
            << u"aac"_s << u"LC"_s << 2 << 44100 << 128000 << true << u"M4P"_s << false << false;
        QTest::newRow("ambiguous moving video")
            << u"aac"_s << u"LC"_s << 2 << 44100 << 128000 << true << u"m4a"_s << true << false;
    }

    void aacMusicFormats() {
        QFETCH(QString, codec);
        QFETCH(QString, profile);
        QFETCH(int, channels);
        QFETCH(int, rate);
        QFETCH(int, bitRate);
        QFETCH(bool, ordinary);
        QFETCH(QString, suffix);
        QFETCH(bool, movingVideo);
        QFETCH(bool, accepted);
        auto probe = mp4Probe();
        probe.inputPath = u"track."_s + suffix;
        probe.ordinaryUnencryptedMp4 = ordinary;
        probe.streams[0].attachedPicture = !movingVideo;
        auto &audio = probe.streams[1];
        audio.codec = codec;
        audio.profile = profile;
        audio.channels = channels;
        audio.sampleRate = rate;
        audio.bitRate = bitRate;
        if (movingVideo) {
            auto other = probe.streams[0];
            other.index = 4;
            probe.streams.append(other);
        }
        const auto result = musicAudioFormat(probe);
        QCOMPARE(result.format.has_value(), accepted);
        QCOMPARE(result.compatibility.status,
                 accepted ? CompatibilityStatus::Ready : CompatibilityStatus::NeedsConversion);
        QCOMPARE(result.compatibility.reason.isEmpty(), accepted);
    }

    void acceptsMpegOneAndTwoLayerThreeIncludingVbr() {
        ProbeResult probe = mp3Probe();
        QCOMPARE(ipodCompatibility(probe).status, CompatibilityStatus::Ready);
        QVERIFY(ipodCompatibility(probe).reason.isEmpty());
        QVERIFY(isIpodReady(probe));
        probe.streams[0].mpegVersion = MpegVersion::V2;
        probe.streams[0].sampleRate = 22050;
        probe.streams[0].channels = 1;
        probe.streams[0].bitRate = 67918;
        QVERIFY(isIpodReady(probe));
        ProbeStream cover;
        cover.index = 1;
        cover.type = StreamType::Video;
        cover.attachedPicture = true;
        probe.streams.prepend(cover);
        QVERIFY(isIpodReady(probe));
    }

    void rejectsUnsupportedMp3HeadersAndRates() {
        ProbeResult probe = mp3Probe();
        probe.streams[0].mpegVersion = MpegVersion::V2_5;
        QCOMPARE(ipodCompatibility(probe).status, CompatibilityStatus::NeedsConversion);
        probe = mp3Probe();
        probe.streams[0].mpegLayer = 2;
        QVERIFY(!isIpodReady(probe));
        probe = mp3Probe();
        probe.streams[0].sampleRate = 22050;
        QVERIFY(!isIpodReady(probe));
        probe = mp3Probe();
        probe.streams[0].mpegVersion = MpegVersion::Unknown;
        QCOMPARE(ipodCompatibility(probe).status, CompatibilityStatus::Unknown);
    }

    void acceptsBaselineMp4AtTheLimitsAndIgnoresCoverStreams() {
        ProbeResult probe = mp4Probe();
        QVERIFY(isIpodReady(probe));
        probe.streams[0].profile = u"Baseline"_s;
        probe.streams[0].level = 21;
        probe.streams[0].maxFrameRate = {30000, 1001};
        ProbeStream cover = probe.streams[0];
        cover.index = 0;
        cover.codec = u"mjpeg"_s;
        cover.attachedPicture = true;
        cover.isDefault = true;
        probe.streams.prepend(cover);
        QVERIFY(isIpodReady(probe));
        probe.streams[0].attachedPicture = false;
        QVERIFY(isIpodReady(probe));
    }

    void rejectsNonbaselineOrOutOfRangeVideo() {
        const ProbeResult ready = mp4Probe();
        ProbeResult probe = ready;
        probe.streams[0].profile = u"Main"_s;
        QVERIFY(!isIpodReady(probe));
        probe = ready;
        probe.streams[0].level = 31;
        QVERIFY(!isIpodReady(probe));
        probe = ready;
        probe.streams[0].width = 641;
        QVERIFY(!isIpodReady(probe));
        probe = ready;
        probe.streams[0].height = 481;
        QVERIFY(!isIpodReady(probe));
        probe = ready;
        probe.streams[0].maxFrameRate = {30001, 1000};
        QVERIFY(!isIpodReady(probe));
        probe = ready;
        probe.streams[0].pixelFormat = u"yuv422p"_s;
        QVERIFY(!isIpodReady(probe));
        probe = ready;
        probe.streams[0].hasBFrames = true;
        QVERIFY(!isIpodReady(probe));
        probe = ready;
        probe.streams[0].fieldOrder = FieldOrder::Interlaced;
        QVERIFY(!isIpodReady(probe));
    }

    void rejectsNonLcOrOutOfRangeAudioAndUnsupportedMp4Layout() {
        const ProbeResult ready = mp4Probe();
        ProbeResult probe = ready;
        probe.streams[1].profile = u"HE-AAC"_s;
        QVERIFY(!isIpodReady(probe));
        probe = ready;
        probe.streams[1].channels = 1;
        QVERIFY(!isIpodReady(probe));
        probe = ready;
        probe.streams[1].sampleRate = 96000;
        QVERIFY(!isIpodReady(probe));
        probe = ready;
        probe.streams[1].bitRate = 160001;
        QVERIFY(!isIpodReady(probe));
        probe = ready;
        probe.ordinaryUnencryptedMp4 = false;
        QCOMPARE(ipodCompatibility(probe).status, CompatibilityStatus::NeedsConversion);
    }

    void doesNotPassMissingEvidence() {
        const ProbeResult ready = mp4Probe();
        QCOMPARE(ipodCompatibility({}).status, CompatibilityStatus::Unknown);
        QVERIFY(!isIpodReady({}));
        ProbeResult probe = ready;
        probe.durationMs = 0;
        QVERIFY(!isIpodReady(probe));
        probe = ready;
        probe.sizeBytes = 0;
        QVERIFY(!isIpodReady(probe));
        probe = ready;
        probe.ordinaryUnencryptedMp4.reset();
        QCOMPARE(ipodCompatibility(probe).status, CompatibilityStatus::Unknown);
        probe = ready;
        probe.streams[0].maxFrameRate = {0, 0};
        QCOMPARE(ipodCompatibility(probe).status, CompatibilityStatus::Unknown);
        probe = ready;
        probe.streams[1].profile.clear();
        QCOMPARE(ipodCompatibility(probe).status, CompatibilityStatus::Unknown);
    }
};

QTEST_APPLESS_MAIN(CompatibilityTest)

#include "tst_compatibility.moc"
