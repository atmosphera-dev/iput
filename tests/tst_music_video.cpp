// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/music_video.h"

#include <QtTest/QtTest>

using namespace iput::core;

class MusicVideoTest : public QObject {
    Q_OBJECT

private slots:
    void replacesGroupingAndSortFields() {
        TrackTags tags;
        tags.title = QStringLiteral("Песня");
        tags.artists = {QStringLiteral("Алиса")};
        tags.album = QStringLiteral("Music Videos");
        tags.albumArtists = {QStringLiteral("Various Artists")};
        tags.trackNumber = 7;
        tags.compilation = true;
        tags.sortArtist = tags.sortTitle = tags.sortAlbum = tags.sortAlbumArtist =
            QStringLiteral("X");

        const TrackTags result = applyMusicVideoRules(tags);
        QCOMPARE(result.kind, MediaKind::MusicVideo);
        QVERIFY(!result.compilation);
        QVERIFY(result.album.isEmpty());
        QCOMPARE(result.albumArtists, tags.artists);
        QVERIFY(result.sortArtist.isEmpty());
        QVERIFY(result.sortTitle.isEmpty());
        QVERIFY(result.sortAlbum.isEmpty());
        QVERIFY(result.sortAlbumArtist.isEmpty());
        QCOMPARE(result.artists, tags.artists);
        QCOMPARE(result.title, tags.title);
        QCOMPARE(result.trackNumber, tags.trackNumber);
        QVERIFY(tags.compilation);
    }

    void doesNotInventAnArtist() {
        const TrackTags result = applyMusicVideoRules({});
        QCOMPARE(result.kind, MediaKind::MusicVideo);
        QVERIFY(result.albumArtists.isEmpty());
    }
};

QTEST_APPLESS_MAIN(MusicVideoTest)

#include "tst_music_video.moc"
