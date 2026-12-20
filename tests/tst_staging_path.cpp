// SPDX-License-Identifier: GPL-3.0-or-later
#include "staging/staging_path.h"
#include "staging/media_kind.h"

#include <QStringList>
#include <QtTest/QtTest>

using namespace iput::core;

class StagingPathTest : public QObject {
    Q_OBJECT

private slots:
    void preservesNativeAudioSuffix() {
        const auto mp3 = stagingPathFor({}, MediaKind::Music);
        const auto aac = stagingPathFor({}, MediaKind::Music, {mp3}, MusicAudioFormat::AacM4a);
        QCOMPARE(aac, QStringLiteral("Music/_/_/00 _.m4a"));
        QCOMPARE(mediaKindForStagingPath(aac), std::optional{MediaKind::Music});
        QCOMPARE(mediaKindForStagingPath(mp3), std::optional{MediaKind::Music});
        QCOMPARE(musicAudioFormatForSuffix(QStringLiteral("M4A")),
                 std::optional{MusicAudioFormat::AacM4a});
        QVERIFY(!musicAudioFormatForSuffix(QStringLiteral("m4p")));
    }

    void usesKindSpecificLayouts() {
        TrackTags tags;
        tags.artists = {QStringLiteral("Алиса")};
        tags.albumArtists = {QStringLiteral("Разные исполнители")};
        tags.album = QStringLiteral("Лучшее");
        tags.title = QStringLiteral("Песня");
        tags.trackNumber = 7;
        QCOMPARE(stagingPathFor(tags, MediaKind::Music),
                 QStringLiteral("Music/Разные исполнители/Лучшее/07 Песня.mp3"));
        QCOMPARE(stagingPathFor(tags, MediaKind::MusicVideo),
                 QStringLiteral("Music Videos/Алиса/Песня.m4v"));
    }

    void replacesUnsafeNamesAndSuppliesMissingComponents() {
        TrackTags tags;
        tags.artists = {QStringLiteral(" CON. ")};
        tags.album = QStringLiteral("..");
        tags.title = QStringLiteral("A\"*/:<>?\\|\nB. ");
        QCOMPARE(stagingPathFor(tags, MediaKind::Music),
                 QStringLiteral("Music/_CON/_/00 A__________B.mp3"));
        tags.title = QStringLiteral("LPT1.extra");
        QCOMPARE(stagingPathFor(tags, MediaKind::MusicVideo),
                 QStringLiteral("Music Videos/_CON/_LPT1.extra.m4v"));
        QCOMPARE(stagingPathFor({}, MediaKind::Music), QStringLiteral("Music/_/_/00 _.mp3"));
        QCOMPARE(stagingPathFor({}, MediaKind::MusicVideo), QStringLiteral("Music Videos/_/_.m4v"));
    }

    void generatedPathsAreNotHidden() {
        TrackTags tags;
        tags.artists = {QStringLiteral(".Artist")};
        tags.album = QStringLiteral(".Album");
        tags.title = QStringLiteral(".Title");
        QCOMPARE(stagingPathFor(tags, MediaKind::Music),
                 QStringLiteral("Music/_Artist/_Album/00 _Title.mp3"));
        QCOMPARE(stagingPathFor(tags, MediaKind::MusicVideo),
                 QStringLiteral("Music Videos/_Artist/_Title.m4v"));
        QCOMPARE(stagingPlaylistPath(QStringLiteral(".List"), {}),
                 QStringLiteral("Playlists/_List.m3u8"));
    }

    void resolvesCaseAndSanitizationCollisions() {
        TrackTags tags;
        tags.artists = {QStringLiteral("Алиса")};
        tags.title = QStringLiteral("Песня?");
        const QSet<QString> occupied{QStringLiteral("music videos/алиса/песня_.M4V"),
                                     QStringLiteral("Music Videos/Алиса/Песня_ (2).m4v")};
        QCOMPARE(stagingPathFor(tags, MediaKind::MusicVideo, occupied),
                 QStringLiteral("Music Videos/Алиса/Песня_ (3).m4v"));

        tags.title = QStringLiteral("\u0419");
        const QSet<QString> decomposed{QStringLiteral("Music Videos/Алиса/\u0418\u0306.m4v")};
        QCOMPARE(stagingPathFor(tags, MediaKind::MusicVideo, decomposed),
                 QStringLiteral("Music Videos/Алиса/\u0419 (2).m4v"));
    }

    void fitsLongUnicodeComponentsAndCollisionSuffix() {
        TrackTags tags;
        tags.artists = {QStringLiteral("Я").repeated(200)};
        tags.title = tags.artist();
        const QString first = stagingPathFor(tags, MediaKind::MusicVideo);
        const QString next = stagingPathFor(tags, MediaKind::MusicVideo, {first});
        const QStringList parts = next.split(u'/');
        QCOMPARE(parts.size(), 3);
        QCOMPARE(parts.at(1), QStringLiteral("Я").repeated(127));
        QCOMPARE(parts.last(), QStringLiteral("Я").repeated(123) + QStringLiteral(" (2).m4v"));
    }
};

QTEST_APPLESS_MAIN(StagingPathTest)

#include "tst_staging_path.moc"
