// SPDX-License-Identifier: GPL-3.0-or-later
#include "staging/staging_folder.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using namespace iput::core;
using namespace Qt::StringLiterals;

class StagingPlaylistTest : public QObject {
    Q_OBJECT
    static bool put(const QString &root, const QString &path, const QByteArray &bytes) {
        const auto file = QDir(root).filePath(path);
        if (!QDir().mkpath(QFileInfo(file).absolutePath()))
            return false;
        QFile output(file);
        return output.open(QIODevice::WriteOnly) && output.write(bytes) == bytes.size();
    }
    static QByteArray read(const QString &root, const QString &path) {
        QFile input(QDir(root).filePath(path));
        return input.open(QIODevice::ReadOnly) ? input.readAll() : QByteArray{};
    }
private slots:
    void restoredTrackDoesNotConsumeReservedOccurrence_data() {
        QTest::addColumn<bool>("newFirst");
        QTest::newRow("new-before-preserved") << true;
        QTest::newRow("preserved-before-new") << false;
    }
    void restoredTrackDoesNotConsumeReservedOccurrence() {
        QFETCH(bool, newFirst);
        QTemporaryDir root;
        StagingFolder folder(root.path());
        QVERIFY(folder.initialize({u"a"_s, {}, {}}));
        const auto id = u"Playlists/Test.m3u8"_s;
        const auto member = u"Music/one.mp3"_s;
        const QByteArray header("#EXTM3U\r\n"),
            occurrence("#EXTINF:9,Original\r\n../Music/one.mp3\r\n"), added("../Music/one.mp3\r\n"),
            tail("#tail\r\n");
        QVERIFY(put(root.path(), id, header + occurrence + tail));
        const auto doc = folder.getPlaylist(id);
        QVERIFY(doc);
        QCOMPARE(doc->entries, QStringList{u"missing:0"_s});
        QVERIFY(put(root.path(), member, "restored"));
        const auto entries =
            newFirst ? QStringList{member, u"missing:0"_s} : QStringList{u"missing:0"_s, member};
        QString error;
        QVERIFY2(folder.savePlaylist(id, doc->revision, doc->name, entries, &error),
                 qPrintable(error));
        QCOMPARE(read(root.path(), id),
                 header + (newFirst ? added + occurrence : occurrence + added) + tail);
        QCOMPARE(folder.getPlaylist(id)->entries, (QStringList{member, member}));
    }

    void availabilityDoesNotChangeOccurrenceReferences_data() {
        QTest::addColumn<bool>("initiallyAvailable");
        QTest::newRow("returns") << false;
        QTest::newRow("disappears") << true;
    }
    void availabilityDoesNotChangeOccurrenceReferences() {
        QFETCH(bool, initiallyAvailable);
        QTemporaryDir root;
        StagingFolder folder(root.path());
        QVERIFY(folder.initialize({u"a"_s, {}, {}}));
        const auto member = u"Music/one.mp3"_s;
        const auto id = u"Playlists/Original.m3u8"_s;
        const QByteArray raw(
            "#EXTM3U\r\n#EXTINF:5,Keep this hint\r\n../Music/one.mp3\r\n#tail\r\n");
        QVERIFY(put(root.path(), id, raw));
        if (initiallyAvailable)
            QVERIFY(put(root.path(), member, "one"));
        const auto document = folder.getPlaylist(id);
        QVERIFY(document);
        QCOMPARE(document->entries, QStringList{initiallyAvailable ? member : u"missing:0"_s});
        if (initiallyAvailable)
            QVERIFY(QFile::remove(root.filePath(member)));
        else
            QVERIFY(put(root.path(), member, "one"));
        QString error;
        QVERIFY2(
            folder.savePlaylist(id, document->revision, u"Renamed"_s, document->entries, &error),
            qPrintable(error));
        QCOMPARE(read(root.path(), u"Playlists/Renamed.m3u8"_s), raw);
        const auto current = folder.getPlaylist(u"Playlists/Renamed.m3u8"_s);
        QVERIFY(current);
        QVERIFY(
            !folder.savePlaylist(current->id, current->revision, current->name, {u"missing:3"_s}));
        QVERIFY(!folder.savePlaylist(current->id, current->revision, current->name,
                                     {u"missing:0"_s, u"missing:0"_s}));
    }

    void lifecycle() {
        QTemporaryDir root;
        StagingFolder folder(root.path());
        QVERIFY(folder.initialize({u"device-a"_s, {}, {}}));
        QVERIFY(put(root.path(), u"Music/one.mp3"_s, "one"));
        QVERIFY(put(root.path(), u"Music Videos/two.m4v"_s, "two"));
        QString error;
        const QStringList mixed{u"Music/one.mp3"_s, u"Music Videos/two.m4v"_s, u"Music/one.mp3"_s};
        const auto created = folder.savePlaylist({}, {}, u"Mix 日本語"_s, mixed, &error);
        QVERIFY2(created, qPrintable(error));
        auto doc = folder.getPlaylist(*created, &error);
        QVERIFY2(doc, qPrintable(error));
        QCOMPARE(doc->entries, mixed);
        const StagingFolder restarted(root.path());
        QCOMPARE(restarted.getPlaylist(*created)->revision, doc->revision);
        const auto renamed = folder.savePlaylist(doc->id, doc->revision, u"Новый mix"_s,
                                                 {mixed[1], mixed[0], mixed[0]}, &error);
        QVERIFY2(renamed, qPrintable(error));
        QVERIFY(!QFileInfo::exists(QDir(root.path()).filePath(*created)));
        doc = restarted.getPlaylist(*renamed);
        QCOMPARE(doc->entries, (QStringList{mixed[1], mixed[0], mixed[0]}));
        QVERIFY(folder.savePlaylist(doc->id, doc->revision, doc->name, {}, &error));
        QVERIFY(folder.getPlaylist(*renamed)->entries.isEmpty());
        const auto token = folder.unstage(*renamed, &error);
        QVERIFY2(token, qPrintable(error));
        QVERIFY(!folder.getPlaylist(*renamed));
        QVERIFY(folder.undoUnstage(*token, &error));
        QVERIFY(folder.getPlaylist(*renamed)->entries.isEmpty());
        QCOMPARE(read(root.path(), mixed[0]), QByteArray("one"));
        QCOMPARE(read(root.path(), mixed[1]), QByteArray("two"));
    }

    void losslessOccurrences() {
        QTemporaryDir root;
        StagingFolder folder(root.path());
        QVERIFY(folder.initialize({u"a"_s, {}, {}}));
        QVERIFY(put(root.path(), u"Music/one.mp3"_s, "one"));
        const auto id = u"Playlists/nested/Test.m3u8"_s;
        const QByteArray header("\xef\xbb\xbf#EXTM3U\r\n#custom header\r\n");
        const QByteArray first("#EXTINF:1,First\r\n../../Music/one.mp3\r\n");
        const QByteArray missing(
            "#unknown occurrence\r\n#EXTINF:9,Missing\r\n../../Music/gone.mp3\r\n");
        const QByteArray repeat("#EXTINF:2,Repeated\r\n../../Music/one.mp3\r\n");
        const QByteArray tail("#custom tail\r\n");
        QVERIFY(put(root.path(), id, header + first + missing + repeat + tail));
        const auto doc = folder.getPlaylist(id);
        QVERIFY(doc);
        QCOMPARE(doc->entries,
                 (QStringList{u"Music/one.mp3"_s, u"missing:1"_s, u"Music/one.mp3"_s}));
        QString error;
        QVERIFY2(folder.savePlaylist(id, doc->revision, u"Test"_s,
                                     {u"missing:1"_s, u"Music/one.mp3"_s, u"Music/one.mp3"_s},
                                     &error),
                 qPrintable(error));
        QCOMPARE(read(root.path(), id), header + missing + first + repeat + tail);
        auto now = folder.getPlaylist(id);
        QVERIFY(folder.savePlaylist(id, now->revision, u"Renamed"_s, now->entries));
        QCOMPARE(read(root.path(), u"Playlists/nested/Renamed.m3u8"_s),
                 header + missing + first + repeat + tail);
    }

    void validationAndConflict() {
        QTemporaryDir root, foreign;
        StagingFolder folder(root.path());
        QVERIFY(folder.initialize({u"a"_s, {}, {}}));
        QVERIFY(put(root.path(), u"Music/one.mp3"_s, "one"));
        for (const auto &name : {u""_s, u".hidden"_s, u"../escape"_s, u"a/b"_s, u"a\nb"_s,
                                 u"a\rb"_s, u"CON"_s, u"trailing."_s, u" space "_s})
            QVERIFY(!folder.savePlaylist({}, {}, name, {}));
        QVERIFY(!folder.savePlaylist({}, {}, u"Missing"_s, {u"Music/no.mp3"_s}));
        QVERIFY(!folder.savePlaylist({}, {}, u"Foreign"_s, {foreign.filePath(u"one.mp3"_s)}));
        QVERIFY(!folder.savePlaylist({}, {}, u"Traversal"_s, {u"Music/../one.mp3"_s}));
        QVERIFY(QFile::link(foreign.path(), root.filePath(u"Music/link"_s)));
        QVERIFY(!folder.savePlaylist({}, {}, u"Link"_s, {u"Music/link/one.mp3"_s}));
        const auto id = folder.savePlaylist({}, {}, u"Original"_s, {u"Music/one.mp3"_s});
        QVERIFY(id);
        const auto doc = folder.getPlaylist(*id);
        QVERIFY(doc);
        QVERIFY(folder.savePlaylist({}, {}, u"Collision"_s, {}));
        QVERIFY(!folder.savePlaylist(*id, doc->revision, u"collision"_s, {}));
        QCOMPARE(folder.getPlaylist(*id)->entries, doc->entries);
        QVERIFY(!folder.savePlaylist(*id, doc->revision, u"Original"_s, {}, nullptr,
                                     [] { return false; }));
        QCOMPARE(folder.getPlaylist(*id)->entries, doc->entries);
        const auto collision =
            folder.savePlaylist(*id, doc->revision, u"During commit"_s, {}, nullptr, [&] {
                return put(root.path(), u"Playlists/During commit.m3u8"_s, "#other playlist\n");
            });
        QVERIFY(!collision);
        QCOMPARE(folder.getPlaylist(*id)->entries, doc->entries);
        QCOMPARE(read(root.path(), u"Playlists/During commit.m3u8"_s),
                 QByteArray("#other playlist\n"));
        QVERIFY(!folder.savePlaylist(*id, doc->revision, u"Original"_s, {}, nullptr, [&] {
            return put(root.path(), *id, "#external at commit\n");
        }));
        QCOMPARE(read(root.path(), *id), QByteArray("#external at commit\n"));
        QVERIFY(put(root.path(), *id, "#EXTM3U\n#external\n"));
        QVERIFY(!folder.savePlaylist(*id, doc->revision, u"Original"_s, {}));
        QCOMPARE(read(root.path(), *id), QByteArray("#EXTM3U\n#external\n"));
        for (const auto &bytes :
             {QByteArray("#EXTM3U\n#EXT-X-VERSION:3\n"),
              QByteArray("#EXTM3U\nhttps://example.org/track\n"), QByteArray("#EXTM3U\n\xff\n")}) {
            QVERIFY(put(root.path(), *id, bytes));
            QVERIFY(!folder.getPlaylist(*id));
            QCOMPARE(read(root.path(), *id), bytes);
        }
        QVERIFY(put(root.path(), *id, "/outside/never/read.mp3\n"));
        QCOMPARE(folder.getPlaylist(*id)->entries, QStringList{u"missing:0"_s});
    }

    void publicationGuards() {
        QTemporaryDir root, foreign;
        StagingFolder folder(root.path());
        QVERIFY(folder.initialize({u"device-a"_s, {}, {}}));
        QVERIFY(put(foreign.path(), u"untouched.m3u8"_s, "#foreign\n"));
        QVERIFY(QDir(root.path()).mkdir(u"Playlists"_s));
        QVERIFY(QFile::link(foreign.filePath(u"untouched.m3u8"_s),
                            root.filePath(u"Playlists/linked.m3u8"_s)));
        QVERIFY(!folder.getPlaylist(u"Playlists/linked.m3u8"_s));
        QVERIFY(!folder.savePlaylist({}, {}, u"linked"_s, {}));
        QCOMPARE(read(foreign.path(), u"untouched.m3u8"_s), QByteArray("#foreign\n"));
        QVERIFY(!folder.savePlaylist({}, {}, u"No commit"_s, {}, nullptr, [&] {
            return put(root.path(), u".iput/device.json"_s, "{\"guid\":\"device-b\"}");
        }));
        QVERIFY(!QFileInfo::exists(root.filePath(u"Playlists/No commit.m3u8"_s)));
        QVERIFY(put(root.path(), u".iput/device.json"_s, "{\"guid\":\"device-a\"}"));
        QVERIFY(!folder.savePlaylist({}, {}, u"No redirect"_s, {}, nullptr, [&] {
            return QDir(root.path()).rename(u"Playlists"_s, u"Kept"_s) &&
                   QFile::link(foreign.path(), root.filePath(u"Playlists"_s));
        }));
        QVERIFY(!QFileInfo::exists(foreign.filePath(u"No redirect.m3u8"_s)));
        QCOMPARE(read(foreign.path(), u"untouched.m3u8"_s), QByteArray("#foreign\n"));
        QVERIFY(QDir(root.filePath(u"Kept"_s))
                    .entryList({u".iput-playlist-*"_s}, QDir::Files | QDir::Hidden)
                    .isEmpty());
    }
};

QTEST_GUILESS_MAIN(StagingPlaylistTest)
#include "tst_staging_playlist.moc"
