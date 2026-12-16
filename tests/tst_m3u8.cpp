// SPDX-License-Identifier: GPL-3.0-or-later
#include "library/m3u8.h"

#include <QtTest/QtTest>

using namespace iput::core;
using namespace Qt::StringLiterals;

class M3u8Test : public QObject {
    Q_OBJECT

private slots:
    void preservesUtf8PathsSpacingAndDuplicates() {
        const auto utf8 = u"../Music/Алиса/01 Песня.mp3\n/local/Рок #100%.mp3\n"
                          u"../Music/Алиса/01 Песня.mp3\n leading and trailing .mp3 \n"
                          u"link/../Путь\\Песня.mp3"_s.toUtf8();
        const auto result = parseM3u8(utf8, u"/stage/Playlists"_s);
        QVERIFY(result.issues.isEmpty());
        QCOMPARE(result.entries.size(), 5);
        QCOMPARE(result.entries[0].localPath, u"/stage/Playlists/../Music/Алиса/01 Песня.mp3"_s);
        QCOMPARE(result.entries[1].localPath, u"/local/Рок #100%.mp3"_s);
        QCOMPARE(result.entries[2].spelling, result.entries[0].spelling);
        QCOMPARE(result.entries[3].localPath, u"/stage/Playlists/ leading and trailing .mp3 "_s);
        QCOMPARE(result.entries[4].localPath, u"/stage/Playlists/link/../Путь\\Песня.mp3"_s);

        const auto rewritten = writeM3u8(result.entries);
        QVERIFY(rewritten);
        QCOMPARE(*rewritten, QByteArray("#EXTM3U\n") + utf8 + '\n');
    }

    void readsAndWritesExtendedHintsWithCommas() {
        const QByteArray utf8 = QByteArray("\xef\xbb\xbf") +
                                u"#EXTM3U\r\n#EXTINF:123,Алиса, Песня\r\n# ignored\r\nПесня.mp3\r\n"
                                u"#EXTINF:unknown,Fallback\r\nNext.mp3\r\nPlain.mp3\r\n"_s.toUtf8();
        const auto result = parseM3u8(utf8, u"/stage/"_s);
        QVERIFY(result.issues.isEmpty());
        QCOMPARE(result.entries.size(), 3);
        const auto &hint = result.entries[0].hint;
        QVERIFY(hint && hint->seconds);
        QCOMPARE(*hint->seconds, qint64(123));
        QCOMPARE(hint->title, u"Алиса, Песня"_s);
        QCOMPARE(result.entries[0].localPath, u"/stage/Песня.mp3"_s);
        QVERIFY(result.entries[1].hint);
        QVERIFY(!result.entries[1].hint->seconds);
        QVERIFY(!result.entries[2].hint);

        const auto rewritten = writeM3u8(result.entries);
        QVERIFY(rewritten);
        QCOMPARE(*rewritten, u"#EXTM3U\n#EXTINF:123,Алиса, Песня\nПесня.mp3\n"
                             u"#EXTINF:-1,Fallback\nNext.mp3\nPlain.mp3\n"_s.toUtf8());
    }

    void resolvesOnlyLocalUrisAndKeepsGoodEntries() {
        const QByteArray utf8("#EXTM3U\nfile:///audio/A%20%23.mp3\nfile://localhost/audio/B.mp3\n"
                              "file://server/audio/C.mp3\nhttps://example.test/s.mp3\n"
                              "X:\\Music\\Win.mp3\n\\\\server\\music\\Win.mp3\n"
                              "bad\xff\nwith%20percent.mp3\n");
        const auto result = parseM3u8(utf8, u"/stage"_s);
        QCOMPARE(result.entries.size(), 3);
        QCOMPARE(result.entries[0].localPath, u"/audio/A #.mp3"_s);
        QCOMPARE(result.entries[1].localPath, u"/audio/B.mp3"_s);
        QCOMPARE(result.entries[2].localPath, u"/stage/with%20percent.mp3"_s);
        QCOMPARE(result.issues.size(), 5);
        QCOMPARE(result.issues[0].kind, PlaylistIssueKind::UnsupportedPath);
        QCOMPARE(result.issues[0].spelling, u"file://server/audio/C.mp3"_s);
        QCOMPARE(result.issues[3].line, 7);
        QCOMPARE(result.issues[3].kind, PlaylistIssueKind::UnsupportedPath);
        QCOMPARE(result.issues[4].line, 8);
        QCOMPARE(result.issues[4].kind, PlaylistIssueKind::InvalidText);
    }

    void rejectsHlsWithoutReturningPartialEntries() {
        const auto result = parseM3u8("#EXTM3U\nsegment.mp3\n#EXT-X-VERSION:3\n", u"/stage"_s);
        QVERIFY(result.entries.isEmpty());
        QCOMPARE(result.issues.size(), 1);
        QCOMPARE(result.issues.first().kind, PlaylistIssueKind::Hls);
        QCOMPARE(result.issues.first().line, 3);
    }

    void handlesEmptyInputAndUnrepresentableNames() {
        const auto result = parseM3u8({}, u"/stage"_s);
        QVERIFY(result.entries.isEmpty());
        QVERIFY(result.issues.isEmpty());
        const auto invalidBase = parseM3u8("Song.mp3\n", {});
        QCOMPARE(invalidBase.issues.size(), 1);
        QCOMPARE(invalidBase.issues.first().kind, PlaylistIssueKind::InvalidBase);

        const auto empty = writeM3u8({});
        QVERIFY(empty);
        QCOMPARE(*empty, QByteArray("#EXTM3U\n"));
        const auto leadingHash = writeM3u8({{u"#track.mp3"_s, {}, {}}});
        QVERIFY(leadingHash);
        QCOMPARE(*leadingHash, QByteArray("#EXTM3U\n./#track.mp3\n"));
        QVERIFY(!writeM3u8({{u"embedded\nnewline.mp3"_s, {}, {}}}));

        const QByteArray withNul("bad\0.mp3\n", 9);
        const auto invalidText = parseM3u8(withNul, u"/stage"_s);
        QVERIFY(invalidText.entries.isEmpty());
        QCOMPARE(invalidText.issues.size(), 1);
        QCOMPARE(invalidText.issues.first().kind, PlaylistIssueKind::InvalidText);
    }
};

QTEST_APPLESS_MAIN(M3u8Test)

#include "tst_m3u8.moc"
