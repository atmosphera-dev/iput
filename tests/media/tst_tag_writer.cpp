// SPDX-License-Identifier: GPL-3.0-or-later
#include "ffmpeg_fixture.h"
#include "media/music_video.h"
#include "media/artwork.h"
#include "media/probe.h"
#include "media/tag_writer.h"

#include <QFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace iput::core;
using namespace Qt::StringLiterals;

namespace {

bool imageFixture(const QString &path, QByteArray &error) {
    return iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"color=red:s=32x32"_s, u"-frames:v"_s,
                               u"1"_s, u"-threads:v"_s, u"1"_s, u"-update"_s, u"1"_s, path},
                              error);
}

QByteArray fileBytes(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

} // namespace

class TagWriterTest : public QObject {
    Q_OBJECT

private slots:
    void rejectsUnknownCover() {
        QCOMPARE(coverFormat("not an image"), CoverFormat::Unknown);
        QCOMPARE(coverFormat(QByteArray::fromHex("ffd8ff")), CoverFormat::Unknown);
        QVERIFY(!writeTags(QString(), {}));
        QVERIFY(!readTags(QString()));
    }

    void roundTripMp3() {
        if (QStandardPaths::findExecutable(u"ffmpeg"_s).isEmpty())
            QSKIP("ffmpeg is required to generate the MP3 and JPEG fixtures");
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath(u"song.mp3"_s);
        const auto image = dir.filePath(u"cover.jpg"_s);
        QByteArray error;
        QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s,
                                     u"sine=frequency=1000:sample_rate=22050:duration=1"_s,
                                     u"-c:a"_s, u"libmp3lame"_s, u"-q:a"_s, u"4"_s, path},
                                    error),
                 error.constData());
        QVERIFY2(imageFixture(image, error), error.constData());
        const auto cover = fileBytes(image);
        QCOMPARE(coverFormat(cover), CoverFormat::Jpeg);
        TrackTags tags;
        tags.title = u"Caf\u00e9"_s;
        tags.album = u"Album"_s;
        tags.artist = u"Artist"_s;
        tags.albumArtist = u"Various Artists"_s;
        tags.compilation = true;
        tags.trackNumber = 9;
        tags.discNumber = 2;
        QVERIFY(writeTags(path, tags, cover));
        QVERIFY(fileBytes(path).startsWith(QByteArray("ID3\x03", 4)));
        const auto read = readTags(path);
        QVERIFY(read && tagsMatch(read->tags, tags));
        QCOMPARE(read->cover, cover);
        QCOMPARE(read->tags.discNumber, 2);
        tags.title = u"New title"_s;
        QVERIFY(writeTags(path, tags));
        const auto edited = readTags(path);
        QVERIFY(edited && tagsMatch(edited->tags, tags));
        QCOMPARE(edited->cover, cover);
        if (!QStandardPaths::findExecutable(u"ffprobe"_s).isEmpty()) {
            const auto probed = runProbe(path);
            QCOMPARE(probed.container, Container::Mp3);
            QVERIFY(probed.durationMs > 0);
            QCOMPARE(probed.streams[0].mpegVersion, MpegVersion::V2);
            QCOMPARE(probed.streams[0].mpegLayer, 3);
        }
    }

    void roundTripMp4() {
        if (QStandardPaths::findExecutable(u"ffmpeg"_s).isEmpty())
            QSKIP("ffmpeg is required to generate the MP4 and PNG fixtures");
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath(u"clip.m4v"_s);
        const auto image = dir.filePath(u"cover.png"_s);
        QByteArray error;
        QVERIFY2(iput::test::videoFixture(path, error), error.constData());
        QVERIFY2(imageFixture(image, error), error.constData());
        const auto cover = fileBytes(image);
        QCOMPARE(coverFormat(cover), CoverFormat::Png);
        TrackTags tags;
        tags.kind = MediaKind::MusicVideo;
        tags.title = u"Title"_s;
        tags.artist = u"Performer"_s;
        tags.album = u"Not for music videos"_s;
        tags.albumArtist = u"Various Artists"_s;
        tags.compilation = true;
        tags.sortArtist = u"Remove this"_s;
        tags.trackNumber = 3;
        tags.discNumber = 4;
        QVERIFY(writeTags(path, tags, cover));
        const auto read = readTags(path);
        QVERIFY(read && tagsMatch(read->tags, applyMusicVideoRules(tags)));
        QCOMPARE(read->mp4MediaType, 6);
        QCOMPARE(read->cover, cover);
        QCOMPARE(read->tags.discNumber, 4);
        QVERIFY(hasClassicMp4Layout(path));
        QVERIFY2(iput::test::ffmpeg(
                     {u"-i"_s, path, u"-map"_s, u"0:v:0"_s, u"-f"_s, u"null"_s, u"-"_s}, error),
                 error.constData());
    }

    void artworkThumbnail() {
        if (QStandardPaths::findExecutable(u"ffmpeg"_s).isEmpty())
            QSKIP("ffmpeg is required to render cover thumbnails");
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto sidecar = dir.filePath(u"cover.jpg"_s);
        const auto cache = dir.filePath(u"artwork"_s);
        const auto media = dir.filePath(u"song.mp3"_s);
        QFile placeholder(media);
        QVERIFY(placeholder.open(QIODevice::WriteOnly));
        placeholder.close();
        QByteArray error;
        QVERIFY2(imageFixture(sidecar, error), error.constData());
        const auto jpeg = fileBytes(sidecar);
        QCOMPARE(readArtworkCover(media, MediaKind::Music, {}), jpeg);
        const auto embedded = QByteArray::fromHex("ffd8ff1122ffd9");
        QCOMPARE(readArtworkCover(media, MediaKind::Music, embedded), embedded);
        const auto first = cacheArtworkThumbnail(cache, jpeg);
        QVERIFY(first.startsWith(cache + u'/'));
        QVERIFY(first.endsWith(u".png"_s));
        QCOMPARE(coverFormat(fileBytes(first)), CoverFormat::Png);
        QCOMPARE(cacheArtworkThumbnail(cache, jpeg), first);
        QVERIFY(cacheArtworkThumbnail(cache, {}).isEmpty());
    }
};

QTEST_GUILESS_MAIN(TagWriterTest)
#include "tst_tag_writer.moc"
