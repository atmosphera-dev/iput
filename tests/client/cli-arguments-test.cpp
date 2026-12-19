// SPDX-License-Identifier: GPL-3.0-or-later
#include "cli-arguments.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

using namespace IPut::Cli;

class CliArgumentsTest : public QObject {
    Q_OBJECT

private slots:
    void parseAllCommands();
    void rejectMalformedCommands();
    void parseLibraryVideoKind();
    void makeStagePathsAbsolute();
    void fixMetadataAndEdit();
    void selectDevice();
    void encodePlugActionPatch();
    void renderJobProgress();
    void renderJobCompletion();
    void renderBackups();
};

void CliArgumentsTest::fixMetadataAndEdit() {
    const auto all = parseArguments({"fix-metadata", "iPod"});
    QCOMPARE(all.command, Command::FixMetadata);
    QCOMPARE(all.cleanupScope, QString("all"));
    QCOMPARE(parseArguments({"fix-metadata", "iPod", "--all"}).cleanupScope, all.cleanupScope);
    const auto category = parseArguments({"fix-metadata", "iPod", "--category", "music-videos"});
    QCOMPARE(category.cleanupScope, QString("category"));
    QCOMPARE(category.values, QStringList{"music-videos"});
    const auto items = parseArguments({"fix-metadata", "iPod", "Music/a.mp3", "Artist"});
    QCOMPARE(items.cleanupScope, QString("items"));
    QCOMPARE(items.values, (QStringList{"Music/a.mp3", "Artist"}));

    const auto edit =
        parseArguments({"edit", "iPod", "Music/a.mp3", "--title", "Title", "--artist", "Artist",
                        "--album", "", "--album-artist", "Album Artist", "--track", "10", "--disc",
                        "2", "--cover", "album.jpg", "--remember-alias"});
    QCOMPARE(edit.command, Command::Edit);
    QCOMPARE(edit.values, QStringList{"Music/a.mp3"});
    QCOMPARE(edit.fields, (QVariantMap{{"title", "Title"},
                                       {"artist", "Artist"},
                                       {"album", ""},
                                       {"albumArtist", "Album Artist"},
                                       {"trackNumber", 10u},
                                       {"discNumber", 2u},
                                       {"coverPath", "album.jpg"},
                                       {"rememberArtistAlias", true}}));
    QCOMPARE(edit.fields.value("trackNumber").metaType().id(), QMetaType::UInt);
    for (const auto &args :
         QList<QStringList>{{"cleanup", "iPod"},
                            {"fix-metadata"},
                            {"fix-metadata", "iPod", "--all", "item"},
                            {"fix-metadata", "iPod", "--category", "playlists"},
                            {"edit", "iPod", "id"},
                            {"edit", "iPod", "id", "--title", "--artist", "X"},
                            {"edit", "iPod", "id", "--track", "-1"},
                            {"edit", "iPod", "id", "--disc", "4294967296"},
                            {"edit", "iPod", "id", "--title", "X", "--remember-alias"}})
        QCOMPARE(parseArguments(args).command, Command::Invalid);
}

void CliArgumentsTest::parseAllCommands() {
    const struct {
        QStringList args;
        Command command;
    } cases[] = {{{"--help"}, Command::Help},
                 {{"-h"}, Command::Help},
                 {{"status"}, Command::Status},
                 {{"status", "--verbose"}, Command::Status},
                 {{"devices"}, Command::Devices},
                 {{"log"}, Command::Log},
                 {{"sync", "My iPod"}, Command::Sync},
                 {{"eject", "AABB"}, Command::Eject},
                 {{"plug-action", "AABB", "nothing"}, Command::PlugAction},
                 {{"plug-action", "AABB", "open"}, Command::PlugAction},
                 {{"plug-action", "AABB", "sync-eject"}, Command::PlugAction},
                 {{"library", "add", "/music folder"}, Command::AddLibrary},
                 {{"library", "remove", "/music folder"}, Command::RemoveLibrary},
                 {{"stage", "AABB", "first.mp3", "/music/second.mp3"}, Command::Stage},
                 {{"backup", "AABB"}, Command::Backup},
                 {{"prepare", "AABB"}, Command::Prepare},
                 {{"backups", "AABB"}, Command::ListBackups},
                 {{"restore", "AABB", "initial"}, Command::Restore}};
    for (const auto &entry : cases)
        QVERIFY2(parseArguments(entry.args).command == entry.command,
                 qPrintable(entry.args.join(' ')));
    QVERIFY(!parseArguments({"status"}).verbose);
    QVERIFY(parseArguments({"status", "--verbose"}).verbose);
    QCOMPARE(parseArguments({"sync", "My iPod"}).device, QStringLiteral("My iPod"));
    QCOMPARE(parseArguments({"library", "add", "/music folder"}).values,
             QStringList{"/music folder"});
    QCOMPARE(parseArguments({"stage", "AABB", "first.mp3", "/music/second.mp3"}).values,
             (QStringList{"first.mp3", "/music/second.mp3"}));
    QCOMPARE(parseArguments({"restore", "AABB", "initial"}).values, QStringList{"initial"});
}

void CliArgumentsTest::rejectMalformedCommands() {
    const QList<QStringList> cases{{},
                                   {"unknown"},
                                   {"status", "--verbose", "extra"},
                                   {"status", "--wat"},
                                   {"devices", "extra"},
                                   {"sync"},
                                   {"prepare"},
                                   {"prepare", "AABB", "extra"},
                                   {"sync", "--verbose"},
                                   {"eject", "AABB", "extra"},
                                   {"library", "add"},
                                   {"library", "unknown", "folder"},
                                   {"stage", "AABB"},
                                   {"restore", "AABB"},
                                   {"plug-action", "AABB", "sync"},
                                   {"backup", ""}};
    for (const auto &entry : cases)
        QVERIFY2(parseArguments(entry).command == Command::Invalid, qPrintable(entry.join(' ')));
}

void CliArgumentsTest::parseLibraryVideoKind() {
    const auto implicitKind = parseArguments({"library", "add", "/music"});
    QVERIFY(implicitKind.command == Command::AddLibrary);
    QCOMPARE(implicitKind.videoKind, QStringLiteral("all"));
    for (const auto &kind : {"music", "music-videos", "all"}) {
        const auto explicitKind = parseArguments({"library", "add", "/music", "--kind", kind});
        QCOMPARE(explicitKind.command, Command::AddLibrary);
        QCOMPARE(explicitKind.videoKind, kind);
    }
    for (const auto &kind : QStringList{"music-videos", "movies"}) {
        const auto explicitKind =
            parseArguments({"library", "add", "/music", "--video-kind", kind});
        QVERIFY(explicitKind.command == Command::AddLibrary);
        QCOMPARE(explicitKind.values, QStringList{"/music"});
        QCOMPARE(explicitKind.videoKind, kind);
    }
    const QList<QStringList> invalid{
        {"library", "add", "/music", "--video-kind"},
        {"library", "add", "/music", "--video-kind", "podcasts"},
        {"library", "add", "/music", "--video-kind", "movies", "--video-kind", "music-videos"},
        {"library", "add", "/music", "--verbose", "movies"},
        {"library", "remove", "/music", "--video-kind", "movies"}};
    for (const auto &args : invalid)
        QVERIFY2(parseArguments(args).command == Command::Invalid, qPrintable(args.join(' ')));
}

void CliArgumentsTest::makeStagePathsAbsolute() {
    const QDir directory("/library");
    const QStringList paths{"Some Artist/Track.mp3", "/other/Track.mp3", "first.mp3"};
    QCOMPARE(
        absolutePaths(paths, directory),
        (QStringList{"/library/Some Artist/Track.mp3", "/other/Track.mp3", "/library/first.mp3"}));
    QVERIFY(absolutePaths({}, directory).isEmpty());
}

void CliArgumentsTest::selectDevice() {
    const IPut::Client::ObjectProperties devices{
        {"/a", {{"Name", "Same Name"}, {"Guid", "000000000000AAAA"}}},
        {"/b", {{"Name", "Same Name"}, {"Guid", "000000000000BBBB"}}},
        {"/c", {{"Name", "Unique"}, {"Guid", "000000000000CCCC"}}},
        {"/d", {{"Name", "000000000000CCCC"}, {"Guid", "000000000000DDDD"}}}};
    QVERIFY(resolveDevice(devices, "Same Name").match == DeviceMatch::Ambiguous);
    QVERIFY(resolveDevice(devices, "Missing").match == DeviceMatch::NotFound);
    QCOMPARE(resolveDevice(devices, "000000000000bbbb").path, QStringLiteral("/b"));
    QCOMPARE(resolveDevice(devices, "000000000000CCCC").path, QStringLiteral("/c"));
    QCOMPARE(resolveDevice(devices, "Unique").path, QStringLiteral("/c"));
    QVERIFY(resolveDevice(devices, "unique").match == DeviceMatch::NotFound);
}

void CliArgumentsTest::encodePlugActionPatch() {
    const auto patch = QJsonDocument::fromJson(plugActionPatch("sync-eject").toUtf8()).object();
    QCOMPARE(patch, (QJsonObject{{"plugAction", "sync-eject"}}));
}

void CliArgumentsTest::renderJobProgress() {
    const QVariantMap job{{"ProgressText", "running 75% - Song (3/4 items) (6 B/8 B)"},
                          {"State", "not displayed"}};
    QCOMPARE(jobProgressLine("/jobs/1", job),
             QStringLiteral("/jobs/1 running 75% - Song (3/4 items) (6 B/8 B)"));
    QCOMPARE(jobProgressLine("/jobs/2", {{"ProgressText", "queued"}}),
             QStringLiteral("/jobs/2 queued"));
}

void CliArgumentsTest::renderJobCompletion() {
    QCOMPARE(jobCompletionLine("/jobs/1", IPut::Client::unknownJobResult()),
             QStringLiteral("/jobs/1 finished, result unknown"));
    QCOMPARE(jobCompletionLine("/jobs/1", {"done", {}, "ok"}), QStringLiteral("/jobs/1 done: ok"));
    QVERIFY(jobCompletionLine("/jobs/1", {"failed", "NoSpace", {}}).isEmpty());
    QCOMPARE(jobExitCode({"done", {}, "ok"}), 0);
    QCOMPARE(jobExitCode({"done", {}, "Skipped one", 1u}), 2);
    QCOMPARE(jobExitCode({"failed", "NoSpace", {}}), 1);
    QCOMPARE(jobExitCode({"cancelled", "Cancelled", {}}), 1);
    QCOMPARE(jobExitCode(IPut::Client::unknownJobResult()), 1);
    QVERIFY(
        jobErrorLine("/jobs/1", IPut::Client::unknownJobResult()).contains("check iput status"));
    QVERIFY(jobErrorLine("/jobs/1", {"done", {}, "Skipped one", 1u}).contains("Skipped one"));
}

void CliArgumentsTest::renderBackups() {
    const QVariantMap row{{"text", "daemon backup text"}, {"initial", true}, {"bytes", 20ULL}};
    QCOMPARE(backupLines({row}), QStringList{QStringLiteral("daemon backup text")});
}

QTEST_APPLESS_MAIN(CliArgumentsTest)
#include "cli-arguments-test.moc"
