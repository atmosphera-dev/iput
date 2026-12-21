// SPDX-License-Identifier: GPL-3.0-or-later
#include "ffmpeg_fixture.h"
#include "media/cleanup.h"
#include "media/tag_writer.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using namespace iput::core;
using namespace Qt::StringLiterals;

namespace {
QByteArray fileBytes(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
} // namespace

class CleanupTest : public QObject {
    Q_OBJECT

private slots:
    void transportCharacters() {
        QCOMPARE(
            stripTransportChars(u" \uFF02Deai\uF022\u200B\uFF02\uFF1A\u00A0\u3000日本語\uFEFF "_s),
            u"\"Deai\": 日本語"_s);
        QVERIFY(stripTransportChars(u"\U000F0123\u200D"_s).isEmpty());
    }

    void videoIds() {
        QVERIFY(isYouTubeVideoId(u"3n45pdZUlfg"));
        QVERIFY(isYouTubeVideoId(u"A-BCDEFG_xY"));
        QVERIFY(!isYouTubeVideoId(u"3n45pdZUlfg.mp4"));
        QVERIFY(!isYouTubeVideoId(u"11 chars?!"));
    }

    void filename_data() {
        QTest::addColumn<QString>("file");
        QTest::addColumn<QString>("artist");
        QTest::addColumn<QString>("title");
        QTest::addColumn<int>("track");
        QTest::newRow("numbered-dashes")
            << u"04 - Artist - Title.mp3"_s << u"Artist"_s << u"Title"_s << 4;
        QTest::newRow("numbered-dot")
            << u"12. Artist - Title.mp3"_s << u"Artist"_s << u"Title"_s << 12;
        QTest::newRow("bard-collection")
            << u"Песни нашего века/Татьяна и Сергей Никитины - Александра.mp3"_s
            << u"Татьяна и Сергей Никитины"_s << u"Александра"_s << 0;
        QTest::newRow("dotted-credit")
            << u"Сима Чернышёва. Перевал.mp4"_s << u"Сима Чернышёва"_s << u"Перевал"_s << 0;
        QTest::newRow("numbered-title") << u"07 Title.mp3"_s << QString() << u"Title"_s << 7;
        QTest::newRow("bare-id") << u"UC8Ukl6LM3iUMilJhefhdbrg/3n45pdZUlfg.mp4"_s << QString()
                                 << QString() << 0;
    }

    void filename() {
        QFETCH(QString, file);
        QFETCH(QString, artist);
        QFETCH(QString, title);
        QFETCH(int, track);
        const auto tags = parseMetadataFromFilename(file, MediaKind::MusicVideo);
        QCOMPARE(tags.artist(), artist);
        QCOMPARE(tags.title, title);
        QCOMPARE(tags.trackNumber, track);
        QCOMPARE(tags.kind, MediaKind::MusicVideo);
    }

    void artist() {
        QStringList warnings;
        QCOMPARE(cleanArtist(u"\u00A0DEAI\uF022"_s, {{u"deAi"_s, u"Deai"_s}}, &warnings),
                 u"Deai"_s);
        QVERIFY(warnings.isEmpty());
        for (const auto &name :
             {u"UC8Ukl6LM3iUMilJhefhdbrg"_s, u"@trioSILENZIUM"_s, u"xlabc \U0001F98A"_s,
              u"陸上自衛隊 中部方面隊\u3010公式\u3011"_s, u"КПРФ ТВ"_s, u"Channel TV"_s}) {
            warnings.clear();
            QCOMPARE(cleanArtist(name, {}, &warnings), name);
            QCOMPARE(warnings.size(), 1);
        }
        warnings.clear();
        QCOMPARE(
            cleanArtist(u"@trioSILENZIUM"_s, {{u"@triosilenzium"_s, u"SILENZIUM"_s}}, &warnings),
            u"SILENZIUM"_s);
        QVERIFY(warnings.isEmpty());
    }

    void title_data() {
        QTest::addColumn<QString>("raw");
        QTest::addColumn<QString>("artist");
        QTest::addColumn<QString>("clean");
        QTest::newRow("deai") << u"Deai - Голубой Вагон (на японском языке)"_s << u"Deai"_s
                              << u"Голубой Вагон (на японском языке)"_s;
        QTest::newRow("trio") << u"@trioSILENZIUM Мы ждём ПЕРЕМЕН!!!."_s << QString()
                              << u"Мы ждём ПЕРЕМЕН"_s;
        QTest::newRow("clutter")
            << u"\"Performer -- THIS IS THE TITLE (Live)!!!\" [Official Video] (Official Music Video) (4K) [4K] 4K-50FPS HD720p 1080p 720p - on Deezer/iTunes #hashtag"_s
            << u"Performer"_s << u"This is the title (Live)"_s;
        QTest::newRow("qualifiers")
            << u"Deai. TITLE NAME (cover) (Live) (French version) (на японском) (feat. Hannah Miyamoto) (contest edit) (extended mix)"_s
            << u"DEAI"_s
            << u"Title name (cover) (Live) (French version) (на японском) (feat. Hannah Miyamoto) (contest edit) (extended mix)"_s;
        QTest::newRow("short-acronym") << u"ДДТ"_s << QString() << u"ДДТ"_s;
        QTest::newRow("acronym-in-title")
            << u"ZAZ AND ДДТ (Live)"_s << QString() << u"ZAZ and ДДТ (Live)"_s;
        QTest::newRow("clean-curated")
            << u"Три танкиста."_s << u"#МУЗЫКАВМЕСТЕ"_s << u"Три танкиста"_s;
        QTest::newRow("bare-id") << u"3n45pdZUlfg"_s << QString() << QString();
        QTest::newRow("download-id") << u"Song [d9cdLIPERbs]"_s << QString() << u"Song"_s;
        QTest::newRow("non-id-qualifier")
            << u"Song [French version]"_s << QString() << u"Song [French version]"_s;
        QTest::newRow("embedded-id")
            << u"Song [d9cdLIPERbs] live"_s << QString() << u"Song [d9cdLIPERbs] live"_s;
    }

    void title() {
        QFETCH(QString, raw);
        QFETCH(QString, artist);
        QFETCH(QString, clean);
        QCOMPARE(cleanTitle(raw, artist), clean);
        QCOMPARE(cleanTitle(clean, artist), clean);
    }

    void categories() {
        for (auto category : {u"Autos & Vehicles", u"People & Blogs", u"News & Politics",
                              u"Nonprofits & Activism", u" ENTERTAINMENT "})
            QVERIFY(isYouTubeCategoryGenre(category));
        QVERIFY(isYouTubeCategoryGenre(u"music", true));
        QVERIFY(!isYouTubeCategoryGenre(u"Music"));
        QVERIFY(!isYouTubeCategoryGenre(u"Rock", true));
    }

    void downloadedCoverProposal() {
        const auto title = u"All I Want For Christmas is You - Mariah Carey "
                           u"(French_Française Version by Chloé - COVER )"_s;
        for (const auto kind : {MediaKind::Music, MediaKind::MusicVideo}) {
            for (const auto surface : {CleanupSurface::Library, CleanupSurface::Staging}) {
                CleanupInput input;
                input.tags.kind = kind;
                input.tags.title = title + u" [d9cdLIPERbs]"_s;
                input.tags.artists = {u"@uploader"_s};
                input.fileName = input.tags.title + u".mp4"_s;
                const auto proposal = cleanTrackTags(input, surface);
                QCOMPARE(proposal.tags.title, title);
                QVERIFY(proposal.changedFields.contains(u"title"_s));
                // No existing rule infers the performer from a cover credit.
                QCOMPARE(proposal.tags.artists, input.tags.artists);
                QVERIFY(proposal.warnings.contains(u"Artist looks like a channel or uploader"_s));
                QVERIFY(!cleanTrackTags({proposal.tags, input.fileName, {}, {}}, surface)
                             .changedFields.contains(u"title"_s));
                // The same cleanup applies when the title has to come from a filename.
                input.tags.title.clear();
                input.fileName = u"@uploader - "_s + title + u" [d9cdLIPERbs].mp4"_s;
                QCOMPARE(cleanTrackTags(input, surface).tags.title, title);
            }
        }
    }

    void proposal() {
        CleanupInput input;
        input.fileName = u"09 - Performer - Filename title.mp4"_s;
        input.tags.kind = MediaKind::MusicVideo;
        input.tags.artists = {u"@upl0ader"_s};
        input.tags.title = u"@upl0ader - A TITLE (cover)"_s;
        input.tags.album = u"YouTube"_s;
        input.tags.albumArtists = {u"Various Artists"_s};
        input.tags.genre = u"Music"_s;
        input.tags.fromYouTube = true;
        input.tags.compilation = true;
        input.tags.sortArtist = u"Old"_s;
        input.artistAliases.insert(u"@upl0ader"_s, u"Performer"_s);
        const DeterministicCleanup provider;
        const auto proposal = provider.propose(input);
        QCOMPARE(proposal.tags.title, u"A title (cover)"_s);
        QCOMPARE(proposal.tags.artist(), u"Performer"_s);
        QCOMPARE(proposal.tags.albumArtists, proposal.tags.artists);
        QVERIFY(proposal.tags.album.isEmpty());
        QVERIFY(proposal.tags.genre.isEmpty());
        QVERIFY(proposal.tags.sortArtist.isEmpty());
        QVERIFY(!proposal.tags.compilation);
        QCOMPARE(proposal.tags.trackNumber, 9);
        QCOMPARE(proposal.changedFields.size(), 8);
        QVERIFY(proposal.warnings.isEmpty());
        QVERIFY(proposal.needsInfo);
        QCOMPARE(proposal.needsInfoReason, u"Missing cover art"_s);
        const auto bare = cleanTrackTags({{}, u"3n45pdZUlfg.mp4"_s, {}, {}});
        QCOMPARE(bare.needsInfoReason, u"Missing artist and title; Missing cover art"_s);
        input.artistAliases.clear();
        QVERIFY(cleanTrackTags(input).needsInfoReason.startsWith(u"Artist looks like"_s));
    }

    void dummyCoverHashes() {
        // The reference publishes truncated digests rather than redistributable cover assets.
        for (const auto hex : {"20d9c367d364be26", "9b2351a1cf77d82a"}) {
            const auto prefix = QByteArray::fromHex(hex);
            QVERIFY(isDummyCoverDigest(prefix + QByteArray(24, '\0')));
            QVERIFY(!isDummyCoverDigest(prefix));
            QVERIFY(!isDummyCoverHash(prefix));
        }
        QVERIFY(!isDummyCoverDigest(QByteArray(32, '\0')));
        QVERIFY(!isDummyCoverHash({}));
    }

    void normalizeCover() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto original = dir.filePath(u"widescreen.png"_s);
        QByteArray error;
        QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"color=red:s=640x360"_s,
                                     u"-vf"_s, u"drawbox=x=140:y=0:w=360:h=360:color=blue:t=fill"_s,
                                     u"-frames:v"_s, u"1"_s, u"-threads:v"_s, u"1"_s, u"-update"_s,
                                     u"1"_s, original},
                                    error),
                 error.constData());
        const auto bytes = fileBytes(original);
        const auto jpeg = normalizeCoverArt(bytes, 300, dir.path());
        QCOMPARE(coverFormat(jpeg), CoverFormat::Jpeg);
        QCOMPARE(normalizeCoverArt(jpeg, 300, dir.path()), jpeg);
        QVERIFY(normalizeCoverArt(bytes, 0, dir.path()).isEmpty());
        QVERIFY(normalizeCoverArt("not an image", 300, dir.path()).isEmpty());

        const auto output = dir.filePath(u"square.jpg"_s);
        QFile file(output);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(jpeg), jpeg.size());
        file.close();
        const auto rgb = dir.filePath(u"square.rgb"_s);
        QVERIFY2(
            iput::test::ffmpeg(
                {u"-i"_s, output, u"-pix_fmt"_s, u"rgb24"_s, u"-f"_s, u"rawvideo"_s, rgb}, error),
            error.constData());
        const auto pixels = fileBytes(rgb);
        QCOMPARE(pixels.size(), 300 * 300 * 3);
        for (qsizetype i = 0; i < pixels.size(); i += 3) {
            QVERIFY(static_cast<unsigned char>(pixels[i]) < 15);
            QVERIFY(static_cast<unsigned char>(pixels[i + 2]) > 225);
        }
    }

    void stripsGeob() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto audio = dir.filePath(u"untagged.mp3"_s);
        QByteArray error;
        QVERIFY2(
            iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=frequency=1000:duration=0.2"_s,
                                u"-id3v2_version"_s, u"0"_s, audio},
                               error),
            error.constData());
        // ID3v2.3 GEOB with a malformed UTF-16 BOM, as in the radio compilation.
        const auto geobPayload = QByteArray::fromHex("01") + QByteArray("binary\0", 7) +
                                 QByteArray::fromHex("660000000000") + "embedded object";
        const auto frame = "GEOB" + QByteArray(3, '\0') + char(geobPayload.size()) +
                           QByteArray(2, '\0') + geobPayload;
        const auto bytes =
            QByteArray("ID3\x03\0\0\0\0\0", 9) + char(frame.size()) + frame + fileBytes(audio);
        const auto path = dir.filePath(u"radio.mp3"_s);
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(bytes), bytes.size());
        file.close();
        QVERIFY(fileBytes(path).contains("GEOB"));
        TrackTags tags;
        tags.title = u"Radio performance"_s;
        tags.genre = u"Rock"_s;
        QVERIFY(writeTags(path, tags));
        QVERIFY(!fileBytes(path).contains("GEOB"));
        const auto read = readTags(path);
        QVERIFY(read && tagsMatch(read->tags, tags));
    }
};

QTEST_GUILESS_MAIN(CleanupTest)
#include "tst_cleanup.moc"
