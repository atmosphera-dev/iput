// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/ffmpeg_fixture.h"
#include "qml-warning-test.h"
#include "preview-session.h"

#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace Qt::StringLiterals;
using namespace iput::preview;

namespace {
const auto context = u"570/autoplay"_s;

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
} // namespace

class Preview570AutoplayTest : public iput::test::QmlWarningTest {
    Q_OBJECT

private slots:
    void autoplaysFromSongInto570Video();
};

void Preview570AutoplayTest::autoplaysFromSongInto570Video() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto song = scratch.filePath(u"song.wav"_s);
    const auto video = scratch.filePath(u"P570.mp4"_s);
    const auto tail = scratch.filePath(u"tail.wav"_s);
    QVERIFY2(makeMedia({u"-f"_s, u"lavfi"_s, u"-i"_s,
                        u"sine=frequency=440:sample_rate=44100:duration=0.4"_s, u"-ac"_s, u"2"_s,
                        u"-c:a"_s, u"pcm_s16le"_s, song}),
             "song generation failed");
    QVERIFY2(makeMedia({u"-f"_s,
                        u"lavfi"_s,
                        u"-i"_s,
                        u"testsrc2=size=570x360:rate=24"_s,
                        u"-f"_s,
                        u"lavfi"_s,
                        u"-i"_s,
                        u"sine=frequency=400:sample_rate=44100"_s,
                        u"-t"_s,
                        u"5"_s,
                        u"-c:v"_s,
                        u"libx264"_s,
                        u"-threads:v"_s,
                        u"2"_s,
                        u"-pix_fmt"_s,
                        u"yuv420p"_s,
                        u"-preset"_s,
                        u"ultrafast"_s,
                        u"-c:a"_s,
                        u"aac"_s,
                        u"-ac"_s,
                        u"2"_s,
                        u"-movflags"_s,
                        u"+faststart"_s,
                        video}),
             "570x360 fixture generation failed");
    QVERIFY2(makeMedia({u"-f"_s, u"lavfi"_s, u"-i"_s,
                        u"sine=frequency=660:sample_rate=44100:duration=1.5"_s, u"-ac"_s, u"2"_s,
                        u"-c:a"_s, u"pcm_s16le"_s, tail}),
             "tail song generation failed");

    PreviewSession player;
    QSignalSpy advanced(&player, &PreviewSession::advanced);
    bool saw570 = false;
    connect(&player, &PreviewSession::frameChanged, this, [&] {
        if (player.frame().size == QSize(570, 360))
            saw570 = true;
    });
    player.setAutoplay(true);
    player.playFrom(context,
                    {entry(song, u"song"_s, false), entry(video, u"p570"_s, true),
                     entry(tail, u"tail"_s, false)},
                    0);
    QTRY_COMPARE_WITH_TIMEOUT(advanced.count(), 2, 90000);
    QTRY_VERIFY_WITH_TIMEOUT(
        player.currentIndex() == 2 && player.playing() && player.errorText().isEmpty(), 10000);
    QVERIFY(saw570);
    player.stop();
    QVERIFY(player.source().isEmpty());
}

QTEST_MAIN(Preview570AutoplayTest)
#include "tst_preview_570_autoplay.moc"
