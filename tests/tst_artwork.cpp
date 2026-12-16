// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/artwork.h"

#include <QtTest/QtTest>

using namespace iput::core;
using namespace Qt::StringLiterals;

class ArtworkTest : public QObject {
    Q_OBJECT

private slots:
    void prefersEmbeddedThenLocalSidecarsInOrder() {
        const QString track = u"/album/CD 1/Песня.m4v"_s;
        const QString cover = u"/album/CD 1/cover.jpg"_s;
        const QString folder = u"/album/CD 1/folder.jpg"_s;
        const QString front = u"/album/CD 1/front.jpg"_s;
        const QString parentCover = u"/album/cover.jpg"_s;
        QSet<QString> sidecars{cover, folder, front, parentCover};

        const auto embedded = resolveArtworkSource(track, MediaKind::MusicVideo, true, sidecars);
        QCOMPARE(embedded.kind, ArtworkKind::Embedded);
        const auto local = resolveArtworkSource(track, MediaKind::MusicVideo, false, sidecars);
        QCOMPARE(local.kind, ArtworkKind::File);
        QCOMPARE(local.path, cover);
        sidecars.remove(cover);
        QCOMPARE(resolveArtworkSource(track, MediaKind::MusicVideo, false, sidecars).path, folder);
        sidecars.remove(folder);
        QCOMPARE(resolveArtworkSource(track, MediaKind::MusicVideo, false, sidecars).path, front);
        sidecars.remove(front);
        QCOMPARE(resolveArtworkSource(track, MediaKind::MusicVideo, false, sidecars).path,
                 parentCover);
    }

    void checksOnlyTheAlbumParentOfDiscFolders() {
        const QString cover = u"/album/cover.jpg"_s;
        for (const QString &disc : {u"CD 1"_s, u"Disc 12"_s, u"disc 2"_s}) {
            const QString track = u"/album/"_s + disc + u"/Song.mp3"_s;
            QCOMPARE(resolveArtworkSource(track, MediaKind::Music, false, {cover}).path, cover);
        }
        const QString otherTrack = u"/album/Disc One/Song.mp3"_s;
        QCOMPARE(resolveArtworkSource(otherTrack, MediaKind::Music, false, {cover}).kind,
                 ArtworkKind::None);
        const QString track = u"/album/CD 1/Song.mp3"_s;
        const QSet<QString> nonCandidates{u"/album/folder.jpg"_s, u"/cover.jpg"_s};
        QCOMPARE(resolveArtworkSource(track, MediaKind::Music, false, nonCandidates).kind,
                 ArtworkKind::None);
    }

    void requestsAnOriginalFrameOnlyForVideoWithoutArt() {
        const QString track = u"/album/Original.m4v"_s;
        const QSet<QString> posters{u"/album/Original-poster.jpg"_s};
        const auto frame = resolveArtworkSource(track, MediaKind::MusicVideo, false, posters);
        QCOMPARE(frame.kind, ArtworkKind::VideoFrame);
        QCOMPARE(frame.path, track);
        QCOMPARE(resolveArtworkSource(track, MediaKind::Music, false).kind, ArtworkKind::None);
        QCOMPARE(resolveArtworkSource({}, MediaKind::MusicVideo, false).kind, ArtworkKind::None);
    }
};

QTEST_APPLESS_MAIN(ArtworkTest)

#include "tst_artwork.moc"
