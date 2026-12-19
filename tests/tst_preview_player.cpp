// SPDX-License-Identifier: GPL-3.0-or-later
#include "media-preview-player.h"
#include "preview-audio.h"
#include "preview-logic.h"
#include "video-surface.h"
#include "media/ffmpeg_fixture.h"

#include <QPainter>
#include <QTemporaryDir>
#include <QtTest>
#include <limits>

using namespace Qt::StringLiterals;
using namespace iput::preview;

namespace iput::preview {
struct PreviewAudioTestAccess {
    static std::array<float, 4> render(PreviewAudio &audio) {
        std::array<float, 4> samples{};
        PreviewAudio::callback(&audio, reinterpret_cast<uint8_t *>(samples.data()),
                               sizeof(samples));
        return samples;
    }
};
} // namespace iput::preview

class PreviewPlayerTest : public QObject {
    Q_OBJECT

private slots:
    void timeline();
    void metadata();
    void decodeAudio();
    void volumeClamp();
    void volumeScalesPcm();
    void playbackEndedOnlyAtEof();
    void nextPlayable();
    void replayWithoutDuration();
    void decodeVideo();
    void missingFile();
    void retryFailedPreview();
};

void PreviewPlayerTest::timeline() {
    QCOMPARE(formatPreviewTime(-500), u"0:00"_s);
    QCOMPARE(formatPreviewTime(229999), u"3:49"_s);
    QCOMPARE(formatPreviewTime(3600000), u"1:00:00"_s);
    QCOMPARE(clampPreviewSeek(-50, 4000), 0);
    QCOMPARE(clampPreviewSeek(1000, 4000), 1000);
    QCOMPARE(clampPreviewSeek(5000, 4000), 4000);
    QCOMPARE(clampPreviewSeek(5000, 0), 0);
    QCOMPARE(previewFrameDelay(50000, 40000), 10000);
    QCOMPARE(previewFrameDelay(28000, 40000), 0);
}

void PreviewPlayerTest::metadata() {
    QCOMPARE(formatPreviewMetaLine(u"Artist"_s, u"1920x1080"_s, 205000, u"34.6 MB"_s),
             u"Artist \u00b7 1920x1080 \u00b7 3:25 \u00b7 34.6 MB"_s);
    QCOMPARE(formatPreviewMetaLine({}, u"640x480"_s, 0, {}), u"640x480"_s);
    QVERIFY(formatPreviewMetaLine({}, {}, 0, {}).isEmpty());
}

void PreviewPlayerTest::decodeAudio() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath(u"sine.mp3"_s);
    QByteArray error;
    QVERIFY2(
        iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=2.4"_s, path}, error),
        error.constData());
    MediaPreviewPlayer player;
    player.open(path, u"A Song"_s, u"Artist"_s, {}, 0, {}, {}, false);
    QTRY_VERIFY(player.playing());
    QTRY_VERIFY(player.positionMs() > 150);
    QVERIFY(player.decodedAudioFrames() > 0);
    QVERIFY(player.frame().isNull());
    QCOMPARE(player.title(), u"A Song"_s);
    QVERIFY(player.durationMs() >= 2300);
    player.togglePlayPause();
    QVERIFY(!player.playing());
    player.seek(1300);
    QTRY_COMPARE(player.positionMs(), 1300);
    player.setMuted(true);
    QVERIFY(player.muted());
    player.togglePlayPause();
    QTRY_VERIFY(player.positionMs() > 1300);
    QTRY_VERIFY(!player.playing());
    QCOMPARE(player.positionMs(), player.durationMs());
    player.togglePlayPause();
    QTRY_VERIFY(player.playing() && player.positionMs() > 50 && player.positionMs() < 1300);
    QVERIFY(QFile::remove(path));
    QTRY_VERIFY(player.source().isEmpty());
    QVERIFY(!player.playing());
}

void PreviewPlayerTest::volumeClamp() {
    MediaPreviewPlayer player;
    QSignalSpy changes(&player, &MediaPreviewPlayer::volumeChanged);
    player.setVolume(-1);
    QCOMPARE(player.volume(), 0.0);
    player.setVolume(2);
    QCOMPARE(player.volume(), 1.0);
    player.setVolume(0.25);
    QCOMPARE(player.volume(), 0.25);
    player.setVolume(std::numeric_limits<double>::quiet_NaN());
    QCOMPARE(player.volume(), 0.25);
    QCOMPARE(changes.count(), 3);
}

void PreviewPlayerTest::volumeScalesPcm() {
    if (qEnvironmentVariable("SDL_AUDIODRIVER") == u"no-audio-device"_s)
        QSKIP("The no-device lane has no PCM output; the dummy lane verifies it.");
    PreviewAudio audio;
    QVERIFY(audio.open());
    const std::array<float, 4> input{0.5f, -1.0f, -0.25f, 0.75f};
    for (const auto gain : {1.0f, 0.25f, 0.0f}) {
        // Change the gain after queuing, as the user would during playback.
        QCOMPARE(audio.queue(input), 2);
        audio.setGain(gain);
        const auto result = PreviewAudioTestAccess::render(audio);
        QCOMPARE(audio.queued(), 0);
        for (size_t i = 0; i < input.size(); ++i)
            QCOMPARE(result[i], input[i] * gain);
    }
}

void PreviewPlayerTest::playbackEndedOnlyAtEof() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath(u"end.wav"_s);
    QByteArray error;
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=1"_s, path}, error),
             error.constData());
    MediaPreviewPlayer player;
    QSignalSpy changed(&player, &MediaPreviewPlayer::autoplayChanged);
    QSignalSpy ended(&player, &MediaPreviewPlayer::playbackEnded);
    QVERIFY(!player.autoplay());
    player.setAutoplay(true);
    QVERIFY(player.autoplay());
    player.setAutoplay(true);
    player.setAutoplay(false);
    QVERIFY(!player.autoplay());
    QCOMPARE(changed.count(), 2);
    const auto open = [&] { player.open(path, {}, {}, {}, 0, {}, {}, false); };
    open();
    QTRY_VERIFY(player.playing());
    player.stop();
    QCOMPARE(ended.count(), 0);
    open();
    QTRY_VERIFY(player.playing());
    player.seek(player.durationMs());
    QTRY_VERIFY(!player.playing());
    QCOMPARE(ended.count(), 0);
    open();
    QTRY_COMPARE(ended.count(), 1);
    QVERIFY(!player.playing());
    player.stop();
    QCOMPARE(ended.count(), 1);
}

void PreviewPlayerTest::nextPlayable() {
    const QVariantList flags{true, false, false, true, true, false};
    QCOMPARE(nextPlayableIndex(flags, 0), 3);
    QCOMPARE(nextPlayableIndex(flags, 3), 4);
    QCOMPARE(nextPlayableIndex(flags, 4), -1);
    QCOMPARE(nextPlayableIndex(flags, -1), -1);
    QCOMPARE(nextPlayableIndex(flags, 12), -1);
    QCOMPARE(nextPlayableIndex({}, 0), -1);
}

void PreviewPlayerTest::replayWithoutDuration() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath(u"streaming.flac"_s);
    QProcess encoder;
    // Pipe output leaves the FLAC STREAMINFO sample count unset.
    encoder.setStandardOutputFile(path);
    encoder.start(u"ffmpeg"_s, {u"-nostdin"_s, u"-v"_s, u"error"_s, u"-f"_s, u"lavfi"_s, u"-i"_s,
                                u"sine=duration=0.7"_s, u"-f"_s, u"flac"_s, u"pipe:1"_s});
    QVERIFY(encoder.waitForFinished());
    QCOMPARE(encoder.exitStatus(), QProcess::NormalExit);
    QCOMPARE(encoder.exitCode(), 0);

    MediaPreviewPlayer player;
    player.open(path, {}, {}, {}, 0, {}, {}, false);
    QTRY_VERIFY(player.playing() && player.decodedAudioFrames() > 0);
    QTRY_VERIFY(!player.playing());
    QCOMPARE(player.durationMs(), 0);
    QVERIFY(player.errorText().isEmpty());
    QVERIFY(player.positionMs() >= 600);
    player.togglePlayPause();
    QTRY_VERIFY_WITH_TIMEOUT(
        player.playing() && player.positionMs() > 0 && player.positionMs() < 600, 2000);
}

void PreviewPlayerTest::decodeVideo() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath(u"untitled.mp4"_s);
    QByteArray error;
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"testsrc2=s=160x120:r=24:d=3"_s,
                                 u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=3"_s, u"-c:v"_s,
                                 u"libx264"_s, u"-c:a"_s, u"aac"_s, path},
                                error),
             error.constData());
    MediaPreviewPlayer player;
    VideoSurface surface;
    surface.setWidth(320);
    surface.setHeight(180);
    surface.setPlayer(&player);
    player.open(path, u"untitled"_s, {}, {}, 0, u"85 KB"_s, u"Missing title"_s, true);
    QTRY_VERIFY(player.playing());
    QTRY_VERIFY(!player.frame().isNull());
    QCOMPARE(player.title(), u"untitled.mp4"_s);
    QCOMPARE(player.badgeText(), u"Missing title"_s);
    QCOMPARE(player.metaLine(), u"160x120 \u00b7 0:03 \u00b7 85 KB"_s);
    QCOMPARE(player.frame().size(), QSize(160, 120));
    const auto firstFrame = player.frame();
    QTRY_VERIFY(player.positionMs() > 150 && player.frame() != firstFrame);
    QImage image(320, 180, QImage::Format_RGB32);
    image.fill(Qt::black);
    {
        QPainter painter(&image);
        surface.paint(&painter);
    }
    QCOMPARE(image.pixelColor(15, 90), QColor(Qt::black));
    QCOMPARE(image.pixelColor(305, 90), QColor(Qt::black));
    QVERIFY(image.pixelColor(160, 75) != QColor(Qt::black));
    player.togglePlayPause();
    QVERIFY(!player.playing());
    const auto beforeSeek = player.frame();
    player.seek(1800);
    QTRY_VERIFY(player.frame() != beforeSeek);
    QCOMPARE(player.positionMs(), 1800);
    QVERIFY(!player.playing());
    QVERIFY(player.errorText().isEmpty());
    player.stop();
    QVERIFY(player.source().isEmpty());
    QVERIFY(player.frame().isNull());
}

void PreviewPlayerTest::missingFile() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    MediaPreviewPlayer player;
    player.open(scratch.filePath(u"missing.mp4"_s), {}, {}, {}, 0, {}, {}, true);
    QTRY_VERIFY(!player.loading());
    QVERIFY(!player.errorText().isEmpty());
    QVERIFY(!player.playing());
}

void PreviewPlayerTest::retryFailedPreview() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath(u"sine.wav"_s);
    MediaPreviewPlayer player;
    player.open(path, u"A Song"_s, u"Artist"_s, {}, 0, {}, {}, false);
    QTRY_VERIFY(!player.loading());
    QVERIFY(!player.errorText().isEmpty());

    QByteArray error;
    QVERIFY2(
        iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=2.4"_s, path}, error),
        error.constData());
    QCOMPARE(player.source(), path);
    player.togglePlayPause();
    QTRY_VERIFY(player.playing() && player.decodedAudioFrames() > 0);
    QVERIFY(player.errorText().isEmpty());
    QCOMPARE(player.title(), u"A Song"_s);
    QCOMPARE(player.subtitle(), u"Artist"_s);
}

QTEST_MAIN(PreviewPlayerTest)
#include "tst_preview_player.moc"
