// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/encode_recipe.h"
#include "media/primary_stream.h"

#include <QtTest/QtTest>

using namespace iput::core;
using namespace Qt::StringLiterals;

namespace {

ProbeResult sourceProbe() {
    ProbeStream video;
    video.index = 4;
    video.type = StreamType::Video;
    video.codec = u"h264"_s;
    video.maxFrameRate = {60000, 1001};
    ProbeStream audio;
    audio.index = 7;
    audio.type = StreamType::Audio;
    audio.codec = u"aac"_s;
    ProbeResult probe;
    probe.inputPath = u"/input/Клип #1.mp4"_s;
    probe.streams = {video, audio};
    return probe;
}

} // namespace

class EncodeRecipeTest : public QObject {
    Q_OBJECT

private slots:
    void audioSampleRatesAndRecipes() {
        for (const int rate : {48000, 96000, 192000})
            QCOMPARE(audioEncodeSampleRate(rate), 48000);
        for (const int rate : {0, -1, 8000, 32000, 44100, 88200, 176400})
            QCOMPARE(audioEncodeSampleRate(rate), 44100);
        auto probe = sourceProbe();
        probe.container = Container::Other;
        probe.sizeBytes = 100000;
        probe.durationMs = 5000;
        probe.streams.removeFirst();
        probe.streams[0].codec = u"flac"_s;
        probe.streams[0].sampleRate = 96000;
        const auto output = u"/job/song.m4a"_s;
        const QStringList common{u"-hide_banner"_s,
                                 u"-nostdin"_s,
                                 u"-nostats"_s,
                                 u"-stats_period"_s,
                                 u"0.5"_s,
                                 u"-progress"_s,
                                 u"pipe:1"_s,
                                 u"-n"_s,
                                 u"-i"_s,
                                 probe.inputPath,
                                 u"-map"_s,
                                 u"0:7"_s,
                                 u"-map_metadata"_s,
                                 u"-1"_s,
                                 u"-map_chapters"_s,
                                 u"-1"_s,
                                 u"-c:a"_s};
        const QStringList aac{
            u"aac"_s,  u"-profile:a"_s, u"aac_low"_s,    u"-b:a"_s, u"256k"_s,
            u"-ar"_s,  u"48000"_s,      u"-ac"_s,        u"2"_s,    u"-movie_timescale"_s,
            u"1000"_s, u"-movflags"_s,  u"+faststart"_s, u"-f"_s,   u"ipod"_s,
            output};
        const QStringList mp3{u"libmp3lame"_s, u"-b:a"_s, u"256k"_s, u"-ar"_s, u"48000"_s,
                              u"-ac"_s,        u"2"_s,    u"-f"_s,   u"mp3"_s, output};
        QCOMPARE(buildAudioEncodeArgs(probe, MusicAudioFormat::AacM4a, output), common + aac);
        QCOMPARE(buildAudioEncodeArgs(probe, MusicAudioFormat::Mp3, output), common + mp3);
        QVERIFY(buildAudioEncodeArgs(probe, MusicAudioFormat::Mp3, probe.inputPath).isEmpty());
        QVERIFY(buildAudioEncodeArgs(probe, MusicAudioFormat::Mp3, u"relative"_s).isEmpty());
        probe.streams[0].codec = u"opus"_s;
        QVERIFY(buildAudioEncodeArgs(probe, MusicAudioFormat::Mp3, output).isEmpty());
    }

    void buildsVaapiRecipeWithIntegerLevelAndCappedRate() {
        const ProbeResult probe = sourceProbe();
        const EncodeOptions encoder{VideoEncoder::Vaapi, u"/job/staged output.m4v"_s,
                                    u"/dev/dri/renderD129"_s};
        const QStringList expected{
            u"-hide_banner"_s,
            u"-nostdin"_s,
            u"-nostats"_s,
            u"-stats_period"_s,
            u"0.5"_s,
            u"-progress"_s,
            u"pipe:1"_s,
            u"-n"_s,
            u"-init_hw_device"_s,
            u"vaapi=va:/dev/dri/renderD129"_s,
            u"-filter_hw_device"_s,
            u"va"_s,
            u"-autorotate"_s,
            u"-i"_s,
            probe.inputPath,
            u"-map"_s,
            u"0:4"_s,
            u"-map"_s,
            u"0:7"_s,
            u"-map_metadata"_s,
            u"-1"_s,
            u"-map_chapters"_s,
            u"-1"_s,
            u"-vf"_s,
            u"scale=640:480:force_original_aspect_ratio=increase:force_divisible_by=2:reset_sar=1,"
            u"crop=640:480:(iw-ow)/2:(ih-oh)/2,format=nv12,hwupload"_s,
            u"-c:v"_s,
            u"h264_vaapi"_s,
            u"-profile:v"_s,
            u"constrained_baseline"_s,
            u"-level:v"_s,
            u"30"_s,
            u"-coder:v"_s,
            u"cavlc"_s,
            u"-bf:v"_s,
            u"0"_s,
            u"-rc_mode:v"_s,
            u"VBR"_s,
            u"-b:v"_s,
            u"1200k"_s,
            u"-maxrate:v"_s,
            u"1500k"_s,
            u"-bufsize:v"_s,
            u"3000k"_s,
            u"-fps_mode:v"_s,
            u"cfr"_s,
            u"-r:v"_s,
            u"30"_s,
            u"-c:a"_s,
            u"aac"_s,
            u"-profile:a"_s,
            u"aac_low"_s,
            u"-b:a"_s,
            u"128k"_s,
            u"-ar:a"_s,
            u"44100"_s,
            u"-ac:a"_s,
            u"2"_s,
            u"-movie_timescale"_s,
            u"1000"_s,
            u"-movflags"_s,
            u"+faststart"_s,
            u"-f"_s,
            u"mp4"_s,
            encoder.outputPath};
        QCOMPARE(buildEncodeArgs(probe, Framing::Crop, encoder), expected);
    }

    void cropsBakedBarsBeforeEitherFramingAndOnlyThenChangesTheRecipe() {
        const ProbeResult probe = sourceProbe();
        const EncodeOptions plain{VideoEncoder::Libx264, u"/job/stage.m4v"_s};
        auto barred = plain;
        barred.picture = PictureArea{0, 60, 640, 360};
        const auto filter = [](const QStringList &args) {
            return args.value(args.indexOf(u"-vf"_s) + 1);
        };
        for (const auto framing : {Framing::Crop, Framing::Pad}) {
            const auto without = buildEncodeArgs(probe, framing, plain);
            const auto with = buildEncodeArgs(probe, framing, barred);
            QVERIFY(filter(without).startsWith(u"scale=640:480:"_s));
            QCOMPARE(filter(with), u"crop=640:360:0:60,"_s + filter(without));
            QCOMPARE(with.size(), without.size());
            for (qsizetype i = 0; i < with.size(); ++i) {
                if (with[i] != filter(with))
                    QCOMPARE(with[i], without[i]);
            }
        }
    }

    void buildsSoftwareRecipeWithoutChangingSupportedRates() {
        ProbeResult probe = sourceProbe();
        const EncodeOptions encoder{VideoEncoder::Libx264, u"/job/stage.m4v"_s};
        const QStringList expected{
            u"-hide_banner"_s,
            u"-nostdin"_s,
            u"-nostats"_s,
            u"-stats_period"_s,
            u"0.5"_s,
            u"-progress"_s,
            u"pipe:1"_s,
            u"-n"_s,
            u"-autorotate"_s,
            u"-i"_s,
            probe.inputPath,
            u"-map"_s,
            u"0:4"_s,
            u"-map"_s,
            u"0:7"_s,
            u"-map_metadata"_s,
            u"-1"_s,
            u"-map_chapters"_s,
            u"-1"_s,
            u"-vf"_s,
            u"scale=640:480:force_original_aspect_ratio=decrease:force_divisible_by=2:reset_sar=1,"
            u"pad=640:480:(ow-iw)/2:(oh-ih)/2:color=black,format=yuv420p"_s,
            u"-c:v"_s,
            u"libx264"_s,
            u"-preset"_s,
            u"medium"_s,
            u"-profile:v"_s,
            u"baseline"_s,
            u"-level:v"_s,
            u"3.0"_s,
            u"-bf:v"_s,
            u"0"_s,
            u"-x264-params"_s,
            u"cabac=0:bframes=0:8x8dct=0:ref=3"_s,
            u"-b:v"_s,
            u"1200k"_s,
            u"-maxrate:v"_s,
            u"1500k"_s,
            u"-bufsize:v"_s,
            u"3000k"_s,
            u"-fps_mode:v"_s,
            u"passthrough"_s,
            u"-c:a"_s,
            u"aac"_s,
            u"-profile:a"_s,
            u"aac_low"_s,
            u"-b:a"_s,
            u"128k"_s,
            u"-ar:a"_s,
            u"44100"_s,
            u"-ac:a"_s,
            u"2"_s,
            u"-movie_timescale"_s,
            u"1000"_s,
            u"-movflags"_s,
            u"+faststart"_s,
            u"-f"_s,
            u"mp4"_s,
            encoder.outputPath};
        const QList<Ratio> rates{{24000, 1001}, {25, 1}, {30000, 1001}, {30, 1}};
        for (const Ratio rate : rates) {
            probe.streams[0].maxFrameRate = rate;
            QCOMPARE(buildEncodeArgs(probe, Framing::Pad, encoder), expected);
        }
    }

    void selectsExplicitPrimaryStreamsAndIgnoresStills() {
        ProbeResult probe = sourceProbe();
        ProbeStream cover = probe.streams[0];
        cover.index = 0;
        cover.attachedPicture = true;
        cover.isDefault = true;
        ProbeStream still = probe.streams[0];
        still.index = 1;
        still.codec = u"mjpeg"_s;
        still.isDefault = true;
        ProbeStream extraAudio = probe.streams[1];
        extraAudio.index = 3;
        probe.streams[1].isDefault = true;
        const EncodeOptions encoder{VideoEncoder::Libx264, u"/job/stage.m4v"_s};
        const auto expected = buildEncodeArgs(probe, Framing::Pad, encoder);
        QVERIFY(!expected.isEmpty());
        probe.streams.prepend(extraAudio);
        probe.streams.prepend(still);
        probe.streams.prepend(cover);

        const auto video = selectPrimaryStream(probe, StreamType::Video);
        const auto audio = selectPrimaryStream(probe, StreamType::Audio);
        QVERIFY(video && audio);
        QCOMPARE(video->index, 4);
        QCOMPARE(audio->index, 7);
        QCOMPARE(buildEncodeArgs(probe, Framing::Pad, encoder), expected);

        probe.streams.removeAt(3);
        const auto mjpeg = selectPrimaryStream(probe, StreamType::Video);
        QVERIFY(mjpeg);
        QCOMPARE(mjpeg->index, 1);
        probe.streams[1].auxiliaryStill = true;
        QVERIFY(!selectPrimaryStream(probe, StreamType::Video));
    }

    void rejectsUnverifiedCadenceOrMissingOrAmbiguousMappings() {
        const EncodeOptions encoder{VideoEncoder::Libx264, u"/job/stage.m4v"_s};
        QVERIFY(buildEncodeArgs({}, Framing::Pad, encoder).isEmpty());
        QVERIFY(buildEncodeArgs(sourceProbe(), Framing::Pad, {}).isEmpty());
        ProbeResult probe = sourceProbe();
        probe.streams[0].maxFrameRate = {};
        QVERIFY(buildEncodeArgs(probe, Framing::Pad, encoder).isEmpty());
        probe.streams[0].maxFrameRate = {30, 1};
        ProbeStream alternate = probe.streams[1];
        alternate.index = 9;
        probe.streams.append(alternate);
        QVERIFY(!selectPrimaryStream(probe, StreamType::Audio));
        QVERIFY(buildEncodeArgs(probe, Framing::Pad, encoder).isEmpty());
        probe.streams[1].isDefault = probe.streams[2].isDefault = true;
        QVERIFY(!selectPrimaryStream(probe, StreamType::Audio));
        probe.streams.removeLast();
        probe.streams[0].attachedPicture = true;
        QVERIFY(buildEncodeArgs(probe, Framing::Pad, encoder).isEmpty());
    }

    void comparesCadenceAsARational() {
        QCOMPARE(classifyFrameRate({0, 0}), FrameRateLimit::Unknown);
        QCOMPARE(classifyFrameRate({30, 1}), FrameRateLimit::WithinLimit);
        QCOMPARE(classifyFrameRate({30001, 1000}), FrameRateLimit::AboveLimit);
    }
};

QTEST_APPLESS_MAIN(EncodeRecipeTest)

#include "tst_encode_recipe.moc"
