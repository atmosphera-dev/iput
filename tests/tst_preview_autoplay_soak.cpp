// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/ffmpeg_fixture.h"
#include "qml-warning-test.h"
#include "preview-session.h"

#include <QFile>
#include <QSet>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <memory>

using namespace Qt::StringLiterals;
using namespace iput::preview;

namespace {
const auto context = u"soak/queue"_s;

PreviewEntry entry(const QString &path, const QString &id, bool video) {
    PreviewEntry item;
    item.id = id;
    item.path = path;
    item.video = video;
    item.playable = true;
    return item;
}

bool makeMedia(const QStringList &args) {
    QByteArray error;
    return iput::test::ffmpeg(args, error);
}

QByteArray readFile(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return file.readAll();
}

bool writeFile(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}
} // namespace

class PreviewAutoplaySoakTest : public iput::test::QmlWarningTest {
    Q_OBJECT

private:
    void setUpTestCase() override;

private slots:
    void autoplayAcrossMediaChanges();
    void cancelReloadAndClose();

private:
    QString path(const QString &name) const { return m_scratch->filePath(name); }
    QString generate(const QString &name, const QStringList &args);

    std::unique_ptr<QTemporaryDir> m_scratch;
    QString m_song, m_song2, m_audioChange, m_odd1, m_odd3, m_odd17, m_odd641, m_portrait;
    QString m_rotated, m_videoChange, m_p570;
};

QString PreviewAutoplaySoakTest::generate(const QString &name, const QStringList &args) {
    const auto output = path(name);
    if (!makeMedia(args + QStringList{output}))
        return {};
    return output;
}

void PreviewAutoplaySoakTest::setUpTestCase() {
    m_scratch = std::make_unique<QTemporaryDir>();
    QVERIFY(m_scratch->isValid());

    m_song = generate(u"song.wav"_s, {u"-f"_s, u"lavfi"_s, u"-i"_s,
                                      u"sine=frequency=440:sample_rate=48000:duration=0.35"_s,
                                      u"-ac"_s, u"2"_s, u"-c:a"_s, u"pcm_s16le"_s});
    QVERIFY2(!m_song.isEmpty(), "song.wav generation failed");
    m_song2 =
        generate(u"song2.mp3"_s, {u"-f"_s, u"lavfi"_s, u"-i"_s,
                                  u"sine=frequency=660:sample_rate=44100:duration=0.35"_s, u"-ac"_s,
                                  u"1"_s, u"-c:a"_s, u"libmp3lame"_s, u"-b:a"_s, u"64k"_s});
    QVERIFY2(!m_song2.isEmpty(), "song2.mp3 generation failed");
    m_p570 = generate(
        u"p570.mp4"_s,
        {u"-f"_s,         u"lavfi"_s,     u"-i"_s,        u"testsrc2=size=570x360:rate=24"_s,
         u"-f"_s,         u"lavfi"_s,     u"-i"_s,        u"sine=frequency=400:sample_rate=44100"_s,
         u"-t"_s,         u"5"_s,         u"-c:v"_s,      u"libx264"_s,
         u"-threads:v"_s, u"2"_s,         u"-pix_fmt"_s,  u"yuv420p"_s,
         u"-preset"_s,    u"ultrafast"_s, u"-c:a"_s,      u"aac"_s,
         u"-ac"_s,        u"2"_s,         u"-movflags"_s, u"+faststart"_s});
    QVERIFY2(!m_p570.isEmpty(), "570x360 generation failed");

    const auto aac1 =
        generate(u"aac1.ts"_s, {u"-f"_s, u"lavfi"_s, u"-i"_s,
                                u"sine=frequency=440:sample_rate=44100:duration=0.35"_s, u"-ac"_s,
                                u"2"_s, u"-c:a"_s, u"aac"_s, u"-f"_s, u"mpegts"_s});
    const auto aac2 =
        generate(u"aac2.ts"_s, {u"-f"_s, u"lavfi"_s, u"-i"_s,
                                u"sine=frequency=880:sample_rate=22050:duration=0.35"_s, u"-ac"_s,
                                u"1"_s, u"-c:a"_s, u"aac"_s, u"-f"_s, u"mpegts"_s});
    QVERIFY2(!aac1.isEmpty() && !aac2.isEmpty(), "audio change generation failed");
    m_audioChange = path(u"audio-change.ts"_s);
    QVERIFY(writeFile(m_audioChange, readFile(aac1) + readFile(aac2)));

    const auto oddVideo = [this](const QString &name, const QString &size) {
        return generate(name, {u"-f"_s, u"lavfi"_s, u"-i"_s, u"testsrc=s=%1:r=10:d=0.3"_s.arg(size),
                               u"-c:v"_s, u"ffv1"_s, u"-pix_fmt"_s, u"yuv444p"_s});
    };
    m_odd1 = oddVideo(u"odd1.mkv"_s, u"1x1"_s);
    m_odd3 = oddVideo(u"odd3.mkv"_s, u"3x3"_s);
    m_odd17 = oddVideo(u"odd17.mkv"_s, u"17x13"_s);
    m_odd641 = oddVideo(u"odd641.mkv"_s, u"641x361"_s);
    m_portrait = oddVideo(u"portrait.mkv"_s, u"90x160"_s);
    QVERIFY2(!m_odd1.isEmpty() && !m_odd3.isEmpty() && !m_odd17.isEmpty() && !m_odd641.isEmpty() &&
                 !m_portrait.isEmpty(),
             "odd dimension generation failed");

    const auto plain =
        generate(u"plain.mp4"_s, {u"-f"_s, u"lavfi"_s, u"-i"_s, u"testsrc=s=64x48:r=10:d=0.3"_s,
                                  u"-c:v"_s, u"libx264"_s, u"-pix_fmt"_s, u"yuv420p"_s});
    QVERIFY2(!plain.isEmpty(), "rotation base generation failed");
    m_rotated = path(u"rotated.mp4"_s);
    QVERIFY(makeMedia(
        {u"-display_rotation:v:0"_s, u"90"_s, u"-i"_s, plain, u"-c"_s, u"copy"_s, m_rotated}));

    const auto first =
        generate(u"change-a.ts"_s,
                 {u"-f"_s, u"lavfi"_s, u"-i"_s, u"testsrc=s=176x144:r=10:d=0.35"_s, u"-c:v"_s,
                  u"mpeg2video"_s, u"-pix_fmt"_s, u"yuv420p"_s, u"-f"_s, u"mpegts"_s});
    const auto second =
        generate(u"change-b.ts"_s,
                 {u"-f"_s, u"lavfi"_s, u"-i"_s, u"testsrc=s=352x288:r=10:d=0.35"_s, u"-c:v"_s,
                  u"mpeg2video"_s, u"-pix_fmt"_s, u"yuv422p"_s, u"-f"_s, u"mpegts"_s});
    QVERIFY2(!first.isEmpty() && !second.isEmpty(), "video change generation failed");
    m_videoChange = path(u"video-change.ts"_s);
    QVERIFY(writeFile(m_videoChange, readFile(first) + readFile(second)));
}

void PreviewAutoplaySoakTest::autoplayAcrossMediaChanges() {
    const QList<PreviewEntry> entries{
        entry(m_song, u"e0"_s, false),     entry(m_p570, u"e1"_s, true),
        entry(m_odd1, u"e2"_s, true),      entry(m_song2, u"e3"_s, false),
        entry(m_odd3, u"e4"_s, true),      entry(m_audioChange, u"e5"_s, false),
        entry(m_odd17, u"e6"_s, true),     entry(m_videoChange, u"e7"_s, true),
        entry(m_odd641, u"e8"_s, true),    entry(m_rotated, u"e9"_s, true),
        entry(m_portrait, u"e10"_s, true), entry(m_song, u"e11"_s, false),
    };
    PreviewSession player;
    QSet<QPair<int, int>> sizes;
    int videoFrames = 0;
    connect(&player, &PreviewSession::frameChanged, this, [&] {
        if (!player.frame().isNull()) {
            ++videoFrames;
            sizes.insert({player.frame().size.width(), player.frame().size.height()});
        }
    });
    QSignalSpy advanced(&player, &PreviewSession::advanced);
    QSignalSpy ended(&player, &PreviewSession::playbackEnded);
    player.setAutoplay(true);
    player.playFrom(context, entries, 0);
    QTRY_VERIFY_WITH_TIMEOUT(player.currentIndex() == entries.size() - 1 && !player.playing() &&
                                 !player.loading() && ended.count() == entries.size(),
                             90000);
    QVERIFY2(player.errorText().isEmpty(), qPrintable(player.errorText()));
    QCOMPARE(advanced.count(), entries.size() - 1);
    QVERIFY(videoFrames > 0);
    QVERIFY(sizes.contains({570, 360}));
    QVERIFY(sizes.contains({176, 144}));
    QVERIFY(sizes.contains({352, 288}));
    QVERIFY(sizes.contains({641, 361}));
    QVERIFY(player.decodedAudioFrames() > 0);
}

void PreviewAutoplaySoakTest::cancelReloadAndClose() {
    // Cancel a natural advance by stopping in the end-of-playback observer.
    {
        PreviewSession player;
        QSignalSpy advanced(&player, &PreviewSession::advanced);
        connect(&player, &PreviewSession::playbackEnded, &player, &PreviewSession::stop);
        player.setAutoplay(true);
        player.playFrom(context, {entry(m_song, u"a0"_s, false), entry(m_song, u"a1"_s, false)}, 0);
        QTRY_VERIFY_WITH_TIMEOUT(player.source().isEmpty() && !player.playing(), 15000);
        QCOMPARE(advanced.count(), 0);
    }

    // Reload while playing: song to video and back to song, each time replacing the worker.
    {
        PreviewSession player;
        player.playFrom(context, {entry(m_song, u"r0"_s, false)}, 0);
        QTRY_VERIFY_WITH_TIMEOUT(player.playing(), 15000);
        player.playFrom(context, {entry(m_odd17, u"r1"_s, true)}, 0);
        QTRY_VERIFY_WITH_TIMEOUT(!player.frame().isNull(), 15000);
        QVERIFY(player.source() == m_odd17);
        player.playFrom(context, {entry(m_song2, u"r2"_s, false)}, 0);
        QTRY_VERIFY_WITH_TIMEOUT(player.playing() && player.source() == m_song2, 15000);
        QVERIFY(player.frame().isNull());
        QTRY_VERIFY_WITH_TIMEOUT(player.playing() && player.errorText().isEmpty(), 15000);
    }

    // Close while decoding, both immediately and after frames arrive.
    {
        auto immediate = std::make_unique<PreviewSession>();
        immediate->playFrom(context, {entry(m_odd641, u"c0"_s, true)}, 0);
        immediate.reset();

        auto active = std::make_unique<PreviewSession>();
        active->playFrom(context, {entry(m_odd17, u"c1"_s, true)}, 0);
        QTRY_VERIFY_WITH_TIMEOUT(!active->loading() || !active->frame().isNull(), 15000);
        active.reset();
    }

    // Rapid next through 50 transitions; older pending starts must be dropped.
    {
        QList<PreviewEntry> entries;
        for (int i = 0; i < 60; ++i)
            entries.append(i % 2 ? entry(m_odd17, u"n%1"_s.arg(i), true)
                                 : entry(m_song, u"n%1"_s.arg(i), false));
        PreviewSession player;
        player.playFrom(context, entries, 0);
        for (int i = 0; i < 50; ++i) {
            QCoreApplication::processEvents();
            player.next();
        }
        QCOMPARE(player.currentIndex(), 50);
        QCOMPARE(player.source(), entries[50].path);
        QTRY_VERIFY_WITH_TIMEOUT(player.playing() && player.errorText().isEmpty(), 15000);
        player.stop();
        QVERIFY(player.source().isEmpty());
        QCoreApplication::processEvents();
    }
}

QTEST_MAIN(PreviewAutoplaySoakTest)
#include "tst_preview_autoplay_soak.moc"
