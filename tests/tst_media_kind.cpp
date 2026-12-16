// SPDX-License-Identifier: GPL-3.0-or-later
#include "staging/media_kind.h"

#include <QtTest/QtTest>

using namespace iput::core;

class MediaKindTest : public QObject {
    Q_OBJECT

private slots:
    void identifiesTypedFolders() {
        const auto music = mediaKindForStagingPath(QStringLiteral("Music/Алиса/Песня.mp3"));
        const auto video = mediaKindForStagingPath(QStringLiteral("Music Videos/Artist/Video.mp4"));
        QVERIFY(music.has_value());
        QVERIFY(video.has_value());
        QCOMPARE(static_cast<int>(*music), 1);
        QCOMPARE(static_cast<int>(*video), 32);
    }

    void rejectsUnknownOrInvalidPaths() {
        for (const QString &path :
             {QString{}, QStringLiteral("Music"), QStringLiteral("Music/"),
              QStringLiteral("Other/Music/Song.mp3"), QStringLiteral("Movies/Video.m4v"),
              QStringLiteral("music/Song.mp3"), QStringLiteral("/Music/Song.mp3"),
              QStringLiteral("Music/.Artist/Song.mp3"),
              QStringLiteral("Music Videos/Artist/.Hidden.m4v"),
              QStringLiteral("Music/../Movies/Video.mp4")})
            QVERIFY(!mediaKindForStagingPath(path));
    }
};

QTEST_APPLESS_MAIN(MediaKindTest)

#include "tst_media_kind.moc"
