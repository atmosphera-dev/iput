// SPDX-License-Identifier: GPL-3.0-or-later
#include "cli-arguments.h"
#include "choices.h"
#include "item-handles.h"
#include "iput-dbus-contract.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

using namespace IPut::Cli;
using namespace Qt::StringLiterals;

class CliArgumentsTest : public QObject {
    Q_OBJECT

private slots:
    void firstImportPrompt() {
        QVERIFY(firstImportHint(u"guid"_s, {}).isEmpty());
        const QVariantMap choice{{u"title"_s, u"Copy Gift?"_s},
                                 {u"summary"_s, u"10 songs, about 2 min."_s},
                                 {u"backup"_s, u"Then a backup, about 1 min more."_s}};
        const auto hint = firstImportHint(u"guid"_s, choice);
        QVERIFY(hint.contains(u"about 2 min"_s));
        QVERIFY(hint.contains(u"about 1 min"_s));
        QVERIFY(hint.endsWith(u"Run iput prepare guid to start."_s));
        QVERIFY(!hint.contains(u'\n'));
        auto multiline = choice;
        multiline.insert(u"title"_s, u"Copy\nGift?"_s);
        QVERIFY(!firstImportHint(u"guid"_s, multiline).contains(u'\n'));
        for (const auto &answer : {u""_s, u" 1 "_s})
            QCOMPARE(firstImportAnswer(answer), u"start"_s);
        for (const auto &answer : {u"2"_s, u"L"_s})
            QCOMPARE(firstImportAnswer(answer), u"later"_s);
        for (const auto &answer : {u"3"_s, u"E"_s})
            QCOMPARE(firstImportAnswer(answer), u"eject"_s);
        QVERIFY(firstImportAnswer(u"invalid"_s).isEmpty());
    }

    void parseAllCommands();
    void audioFormat();
    void rejectMalformedCommands();
    void parseLibraryVideoKind();
    void tsvFieldEscaping();
    void parseItemHandles();
    void resolveTypedHandles();
    void parseSetupAndChoices();
    void fixMetadataAndEdit();
    void selectDevice();
    void encodePlugActionPatch();
    void syncAndEjectCommands();
    void renderJobProgress();
    void renderJobCompletion();
    void mixedStageResults();
    void renderBackups();
    void debugMemory();
    void waitsForBrowsePublication();
    void folderTargets();
    void playlistCommands();
};

void CliArgumentsTest::audioFormat() {
    for (const auto &value : {u"aac"_s, u"mp3"_s}) {
        const auto parsed = parseArguments({"audio-format", "iPod", value});
        QCOMPARE(parsed.command, Command::AudioFormat);
        QCOMPARE(parsed.device, u"iPod"_s);
        QCOMPARE(parsed.values, QStringList{value});
    }
    for (const QStringList &args : {QStringList{"audio-format"},
                                    {"audio-format", "iPod"},
                                    {"audio-format", "iPod", "flac"},
                                    {"audio-format", "iPod", "AAC"},
                                    {"audio-format", "iPod", "mp3", "extra"}})
        QCOMPARE(parseArguments(args).command, Command::Invalid);
}

void CliArgumentsTest::playlistCommands() {
    QCOMPARE(parseArguments({"playlist", "create", "dev", "Empty"}).command, Command::Playlist);
    QCOMPARE(
        parseArguments({"playlist", "add", "dev", "Mix", "--at", "2", "song:Music/a.mp3"}).values,
        (QStringList{"add", "Mix", "--at", "2", "song:Music/a.mp3"}));
    QCOMPARE(parseArguments({"playlist", "add", "dev", "Mix", "--at", "2"}).command,
             Command::Invalid);
    QCOMPARE(parseArguments({"playlist", "move", "dev", "Mix", "1"}).command, Command::Invalid);
    QString name = "Mix", error;
    QStringList entries{"a", "b", "a"};
    QVERIFY(editPlaylist({"move", "Mix", "1", "3"}, {}, name, entries, error));
    QCOMPARE(entries, (QStringList{"b", "a", "a"}));
    QVERIFY(editPlaylist({"remove", "Mix", "2"}, {}, name, entries, error));
    QCOMPARE(entries, (QStringList{"b", "a"}));
    QVERIFY(editPlaylist({"add", "Mix", "--at", "2"}, {"c", "c"}, name, entries, error));
    QCOMPARE(entries, (QStringList{"b", "c", "c", "a"}));
    QVERIFY(!editPlaylist({"remove", "Mix", "0"}, {}, name, entries, error));
    QVERIFY(!editPlaylist({"move", "Mix", "1", "5"}, {}, name, entries, error));
    QVERIFY(editPlaylist({"rename", "Mix", "New"}, {}, name, entries, error));
    QCOMPARE(name, QString("New"));
    QVERIFY(editPlaylist({"create", "Empty"}, {}, name, entries, error));
    QVERIFY(entries.isEmpty());
    QCOMPARE(name, QString("Empty"));
}

void CliArgumentsTest::debugMemory() {
    QCOMPARE(parseArguments({"debug", "memory"}).command, Command::DebugMemory);
    QCOMPARE(parseArguments({"debug"}).command, Command::Invalid);
    QCOMPARE(parseArguments({"debug", "other"}).command, Command::Invalid);
    QCOMPARE(parseArguments({"debug", "memory", "extra"}).command, Command::Invalid);

    QString text;
    QTextStream out(&text);
    const QVariantList children{
        QVariantMap{{"pid", 123LL}, {"name", "ffmpeg"}, {"VmRSS", 2048ULL}}};
    writeMemoryReport(out, {{"memory.current", 3221225472ULL},
                            {"memory.peak", 4294967296ULL},
                            {"file", 1610612736ULL},
                            {"anon", 1073741824ULL},
                            {"shmem", 0ULL},
                            {"children", children}});
    QCOMPARE(text, QStringLiteral("memory.current: 3221225472 B\n"
                                  "memory.peak: 4294967296 B\n"
                                  "memory.stat file: 1610612736 B\n"
                                  "memory.stat anon: 1073741824 B\n"
                                  "memory.stat shmem: 0 B\n"
                                  "iputd RssAnon: unavailable\n"
                                  "Child 123 ffmpeg VmRSS: 2048 B\n"));
}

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
    } cases[] = {
        {{"--help"}, Command::Help},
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
        {{"folders", "kind", "/music folder", "music-videos"}, Command::FolderKind},
        {{"folders", "kind", "folder:/music", "all"}, Command::FolderKind},
        {{"library", "list"}, Command::ListLibrary},
        {{"browse", "library", "playlists"}, Command::Browse},
        {{"browse", "AABB", "albums", "--in", "[\"x\",\"y\"]"}, Command::Browse},
        {{"stage", "AABB", "song:first", "/music/second.mp3"}, Command::Stage},
        {{"remove", "AABB", "song:Music/foo.mp3", "playlist:Playlists/p.m3u8"}, Command::Remove},
        {{"undo", "AABB", "token"}, Command::Undo},
        {{"save", "AABB", "/music", "song:Music/foo.mp3"}, Command::Save},
        {{"rename", "AABB", "New Name"}, Command::Rename},
        {{"color", "AABB", "body", "#1212aa"}, Command::Color},
        {{"color", "AABB", "wheel", "default"}, Command::Color},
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
    const auto kind = parseArguments({"folders", "kind", "Music", "music"});
    QCOMPARE(kind.values, QStringList{"Music"});
    QCOMPARE(kind.videoKind, QStringLiteral("music"));
    for (const QStringList &invalid :
         {QStringList{"folders", "kind", "/music"}, QStringList{"folders", "kind", "/music", "x"},
          QStringList{"folders", "kind", "", "all"}, QStringList{"folders", "list"},
          QStringList{"folders", "kind", "/music", "all", "extra"}})
        QCOMPARE(parseArguments(invalid).command, Command::Invalid);
    QCOMPARE(libraryFolderTarget("folder:/srv/Music", "/home"), QStringLiteral("/srv/Music"));
    QCOMPARE(libraryFolderTarget("Music/../Songs", "/home/me"), QStringLiteral("/home/me/Songs"));
    QCOMPARE(libraryFolderTarget("/srv/Music/", "/home"), QStringLiteral("/srv/Music"));
    QCOMPARE(parseArguments({"stage", "AABB", "song:first", "/music/second.mp3"}).values,
             (QStringList{"song:first", "/music/second.mp3"}));
    QVERIFY(parseArguments({"browse", "library", "playlists"}).device.isEmpty());
    const auto legacy = parseArguments({"browse", "AABB", "albums", "--in", "--artist"});
    QCOMPARE(legacy.browse.view, QStringLiteral("members"));
    QCOMPARE(legacy.browse.query.parent, QStringLiteral("--artist"));
    const auto scoped = parseArguments(
        {"browse", "library", "albums", "--folder", "/Music Box", "--in", R"(["Band","Record"])"});
    QCOMPARE(scoped.command, Command::Browse);
    QCOMPARE(scoped.browse.view, QStringLiteral("members"));
    QCOMPARE(scoped.browse.query.folder, QStringLiteral("/Music Box"));
    QCOMPARE(scoped.browse.query.groupKind, QStringLiteral("album"));
    QCOMPARE(scoped.browse.query.groupId, QStringLiteral(R"(["Band","Record"])"));
    QVERIFY(scoped.browse.query.parent.isEmpty());
    const auto typed = parseArguments(
        {"browse", "AABB", "playlists", "--group", R"(playlist:Playlists/A:\tB\\C.m3u8)"});
    QCOMPARE(typed.command, Command::Browse);
    QCOMPARE(typed.browse.query.groupId, QStringLiteral("Playlists/A:\tB\\C.m3u8"));
    const auto landing = parseArguments({"browse", "library", "members", "--folder", "/Music"});
    QCOMPARE(landing.command, Command::Browse);
    QCOMPARE(landing.browse.view, QStringLiteral("members"));
    QVERIFY(!parseArguments({"browse", "library", "songs"}).paths);
    QVERIFY(parseArguments({"browse", "library", "songs"}).browse.query.contentType.isEmpty());
    const auto filtered =
        parseArguments({"browse", "library", "artists", "--type", "music-videos", "--folder",
                        "/Mixed", "--group", "artist:Band", "--paths"});
    QCOMPARE(filtered.command, Command::Browse);
    QCOMPARE(filtered.browse.view, QStringLiteral("members"));
    QCOMPARE(filtered.browse.query.contentType, QStringLiteral("music-videos"));
    QCOMPARE(filtered.browse.query.folder, QStringLiteral("/Mixed"));
    QCOMPARE(filtered.browse.query.groupId, QStringLiteral("Band"));
    QVERIFY(filtered.paths);
    const auto typeOnly = parseArguments({"browse", "library", "members", "--type", "music"});
    QCOMPARE(typeOnly.command, Command::Browse);
    QCOMPARE(typeOnly.browse.view, QStringLiteral("members"));
    QCOMPARE(typeOnly.browse.query.contentType, QStringLiteral("music"));
    for (const auto &args : QList<QStringList>{
             {"browse", "device", "artists", "--type", "music"},
             {"browse", "library", "artists", "--type"},
             {"browse", "library", "artists", "--type", "movies"},
             {"browse", "library", "artists", "--type", "music", "--type", "music-videos"},
             {"browse", "library", "albums", "--type", "music-videos"},
             {"browse", "library", "members"}})
        QCOMPARE(parseArguments(args).command, Command::Invalid);
    QVERIFY(parseArguments({"browse", "library", "songs", "--paths"}).paths);
    const auto paths = parseArguments({"browse", "library", "songs", "--in", "id", "--paths"});
    QVERIFY(paths.paths);
    QCOMPARE(paths.browse.query.parent, QStringLiteral("id"));
    const auto scopedPaths = parseArguments({"browse", "library", "members", "--paths", "--folder",
                                             "/Music", "--group", "artist:Band"});
    QCOMPARE(scopedPaths.command, Command::Browse);
    QVERIFY(scopedPaths.paths);
    QCOMPARE(scopedPaths.browse.query.folder, QStringLiteral("/Music"));
    QCOMPARE(scopedPaths.browse.query.groupKind, QStringLiteral("artist"));
    QCOMPARE(scopedPaths.browse.query.groupId, QStringLiteral("Band"));
    const auto rawId =
        parseArguments({"browse", "library", "albums", "--in", "--paths", "--paths"});
    QVERIFY(rawId.paths);
    QCOMPARE(rawId.browse.query.parent, QStringLiteral("--paths"));
    // Malformed operands are reported by the command with exit 1, not usage.
    QCOMPARE(parseArguments({"stage", "AABB", "first.mp3"}).command, Command::Stage);
    QCOMPARE(parseArguments({"remove", "AABB", "--bare"}).command, Command::Remove);
    QCOMPARE(parseArguments({"save", "AABB", "/music", "not-a-handle"}).command, Command::Save);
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
                                   {"library", "list", "extra"},
                                   {"browse", "AABB", "folders"},
                                   {"browse", "AABB", "songs", "--paths"},
                                   {"browse", "library", "songs", "--paths", "--paths"},
                                   {"browse", "library", "albums", "--in"},
                                   {"browse", "library", "albums", "--parent", "abc"},
                                   {"browse", "library", "songs", "--in", ""},
                                   {"remove", "AABB"},
                                   {"undo", "AABB"},
                                   {"undo", "AABB", "token", "extra"},
                                   {"save", "AABB", "/music"},
                                   {"rename", "AABB", ""},
                                   {"color", "AABB", "accent", "#abcdef"},
                                   {"color", "AABB", "body", "#123"},
                                   {"color", "AABB", "body", "#abcdeG"},
                                   {"accent", "AABB", "sky"},
                                   {"framing", "AABB", "crop"},
                                   {"app-icon", "AABB", "neon"},
                                   {"app-icon", "gradient"},
                                   {"setup"},
                                   {"setup", "AABB", "2"},
                                   {"setup", "AABB", "finish", "extra"},
                                   {"setup", "AABB", "step"},
                                   {"setup", "AABB", "step", "plugin"},
                                   {"setup", "AABB", "step", "2"},
                                   {"restore", "AABB"},
                                   {"plug-action", "AABB", "sync"},
                                   {"backup", ""}};
    for (const auto &entry : cases)
        QVERIFY2(parseArguments(entry).command == Command::Invalid, qPrintable(entry.join(' ')));
    const QList<QStringList> malformedScopes{
        {"browse", "AABB", "albums", "--folder", "/Music"},
        {"browse", "library", "members"},
        {"browse", "library", "songs", "--folder", "/Music", "--in", "x"},
        {"browse", "library", "albums", "--group", "album:x", "--in", "y"},
        {"browse", "library", "albums", "--group", "song:x"},
        {"browse", "library", "albums", "--group", "album:"},
        {"browse", "library", "albums", "--group", "album:a\\q"},
        {"browse", "library", "albums", "--folder", "/A", "--folder", "/B"}};
    for (const auto &entry : malformedScopes)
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
    const auto movies = parseArguments({"library", "add", "/music", "--video-kind", "movies"});
    QCOMPARE(movies.command, Command::AddLibrary);
    QCOMPARE(movies.values, QStringList{"/music"});
    QCOMPARE(movies.videoKind, QStringLiteral("movies"));
    const auto mixed = parseArguments({"library", "add", "/music", "--video-kind", "music-videos"});
    QCOMPARE(mixed.command, Command::AddLibrary);
    QCOMPARE(mixed.values, QStringList{"/music"});
    QCOMPARE(mixed.videoKind, QStringLiteral("all"));
    const QList<QStringList> invalid{
        {"library", "add", "/music", "--video-kind"},
        {"library", "add", "/music", "--video-kind", "podcasts"},
        {"library", "add", "/music", "--video-kind", "movies", "--video-kind", "music-videos"},
        {"library", "add", "/music", "--verbose", "movies"},
        {"library", "remove", "/music", "--video-kind", "movies"}};
    for (const auto &args : invalid)
        QVERIFY2(parseArguments(args).command == Command::Invalid, qPrintable(args.join(' ')));
}

void CliArgumentsTest::tsvFieldEscaping() {
    using namespace IPut::Client;
    const auto raw = QStringLiteral("artist:/Бjörk:音/\t\n\r\\t\\q");
    const auto escaped = QStringLiteral("artist:/Бjörk:音/\\t\\n\\r\\\\t\\\\q");
    QCOMPARE(escapeField(raw), escaped);
    QCOMPARE(unescapeField(escaped), std::optional(raw));
    QCOMPARE(parseItemHandle(*unescapeField(escaped)), parseItemHandle(raw));
    QCOMPARE(escapeField(u"album:/Бjörk:音"), QStringLiteral("album:/Бjörk:音"));
    QCOMPARE(unescapeField(u""), std::optional(QString{}));
    QVERIFY(!unescapeField(u"artist:wrong\\q"));
    QVERIFY(!unescapeField(u"artist:wrong\\"));
}

void CliArgumentsTest::parseItemHandles() {
    using namespace IPut::Client;
    for (const auto &kind : {"song", "music-video", "album", "artist", "playlist", "folder"}) {
        const ItemHandle handle{kind, "/some/path:other:part"};
        QCOMPARE(parseItemHandle(handle.text()), std::optional(handle));
    }
    QVERIFY(!parseItemHandle("/some/path:other:part"));
    QVERIFY(!parseItemHandle("song:"));
    QVERIFY(!parseItemHandle("id"));
    QVERIFY(!parseItemHandle("unknown:id"));
}

void CliArgumentsTest::resolveTypedHandles() {
    using namespace IPut::Client;
    const QString collision("/media/Some:Artist.mp3");
    const QList<Item> rows{{.id = collision, .kind = "artist"},
                           {.id = collision, .kind = "playlist"},
                           {.id = "Library:other", .kind = "song"}};
    const auto matches = resolveHandles({{"playlist", collision},
                                         {"artist", collision},
                                         {"song", "Library:other"},
                                         {"album", collision},
                                         {"song", collision},
                                         {"artist", collision}},
                                        rows);
    QCOMPARE(matches,
             (QList<const Item *>{&rows[1], &rows[0], &rows[2], nullptr, nullptr, &rows[0]}));
}

void CliArgumentsTest::parseSetupAndChoices() {
    using namespace IPut::Client;
    using Action = SetupDraft::Action;
    const auto show = parseArguments({"setup", "iPod"});
    QCOMPARE(show.command, Command::Setup);
    QVERIFY(!show.setupAction);
    for (const auto &[key, action] : {std::pair{"next", Action::Next},
                                      {"back", Action::Back},
                                      {"skip", Action::Skip},
                                      {"finish", Action::Finish}}) {
        const auto args = parseArguments({"setup", "iPod", key});
        QCOMPARE(args.command, Command::Setup);
        QCOMPARE(args.setupAction, std::optional(action));
    }
    for (int index = 0; index < 3; ++index) {
        const auto args = parseArguments({"setup", "iPod", "step", setupStepKey(index)});
        QCOMPARE(args.command, Command::Setup);
        QCOMPARE(args.setupAction, std::optional(Action::Tab));
        QCOMPARE(args.setupStep, index);
    }
    for (const auto &view : choices(ChoiceKind::MediaView)) {
        QCOMPARE(parseArguments({"browse", "library", view.key}).command, Command::Browse);
        QCOMPARE(parseArguments({"browse", "iPod", view.key, "--in", "id"}).command,
                 IPut::Client::libraryOnlyView(view.key) ? Command::Invalid : Command::Browse);
    }
    for (const auto &choice : choices(ChoiceKind::Accent))
        QCOMPARE(parseArguments({"accent", "iPod", choice.key}).command, Command::Accent);
    for (const auto &choice : choices(ChoiceKind::Framing))
        QCOMPARE(parseArguments({"framing", "iPod", choice.key}).command, Command::Framing);
    for (const auto &choice : choices(ChoiceKind::AppIcon))
        QCOMPARE(parseArguments({"app-icon", choice.key}).command, Command::AppIcon);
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

void CliArgumentsTest::syncAndEjectCommands() {
    const auto linked = parseArguments({"sync", "My iPod", "--eject"});
    QCOMPARE(linked.command, Command::SyncAndEject);
    QCOMPARE(linked.device, QStringLiteral("My iPod"));
    QVERIFY(linked.values.isEmpty());
    QCOMPARE(parseArguments({"sync", "AABB"}).command, Command::Sync);
    QCOMPARE(parseArguments({"sync", "AABB", "--backup-first"}).firstSyncChoice, "backup-first");
    const auto syncNow = parseArguments({"sync", "AABB", "--sync-now", "--eject"});
    QCOMPARE(syncNow.command, Command::SyncAndEject);
    QCOMPARE(syncNow.firstSyncChoice, "sync-now");
    QCOMPARE(parseArguments({"sync", "AABB", "--sync-now", "--backup-first"}).command,
             Command::Invalid);
    for (const QString policy :
         {QStringLiteral("off"), QStringLiteral("connect"), QStringLiteral("sync")}) {
        const auto backup = parseArguments({"AABB", "backup-policy", policy});
        QCOMPARE(backup.command, Command::BackupPolicy);
        QCOMPARE(backup.device, "AABB");
        QCOMPARE(backup.values, QStringList{policy});
    }
    QCOMPARE(parseArguments({"AABB", "backup-policy", "never"}).command, Command::Invalid);
    QCOMPARE(parseArguments({"stop", "AABB"}).command, Command::Stop);
    QCOMPARE(parseArguments({"stop", "AABB", "extra"}).command, Command::Invalid);
    for (const auto &value : {QStringLiteral("on"), QStringLiteral("off")}) {
        const auto link = parseArguments({"link-eject", "AABB", value});
        QCOMPARE(link.command, Command::LinkEject);
        QCOMPARE(link.device, QStringLiteral("AABB"));
        QCOMPARE(link.values, QStringList{value});
    }
    for (const auto &args : QList<QStringList>{{"sync", "AABB", "--eject", "--eject"},
                                               {"sync", "AABB", "--ejct"},
                                               {"sync", "AABB", "eject"},
                                               {"sync", "--eject"},
                                               {"sync", "--eject", "AABB"},
                                               {"link-eject", "AABB"},
                                               {"link-eject", "AABB", "yes"},
                                               {"link-eject", "AABB", "on", "off"},
                                               {"link-eject", "--on", "AABB"}})
        QVERIFY2(parseArguments(args).command == Command::Invalid, qPrintable(args.join(' ')));
    QCOMPARE(syncEjectLinkLine({{"SyncEjectLinked", true}}),
             QStringLiteral("Sync + Eject: linked"));
    QCOMPARE(syncEjectLinkLine({{"SyncEjectLinked", false}}),
             QStringLiteral("Sync + Eject: not linked"));
    QCOMPARE(syncEjectLinkLine({}), QStringLiteral("Sync + Eject: not linked"));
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

void CliArgumentsTest::mixedStageResults() {
    using IPut::Client::JobResult;
    const JobResult done{"done", {}, {}};
    const JobResult partial{"done", {}, "Some skipped", 1u};
    const JobResult allSkipped{"failed", "StageSkipped", "All skipped", 2u};
    QVERIFY(stageBatchCanContinue(done));
    QVERIFY(stageBatchCanContinue(partial));
    QVERIFY(stageBatchCanContinue(allSkipped));
    QCOMPARE(jobExitCode(allSkipped), 1); // The single-job behavior is unchanged.
    QCOMPARE(mixedStageExitCode(done, done), 0);
    QCOMPARE(mixedStageExitCode(partial, done), 2);
    QCOMPARE(mixedStageExitCode(done, allSkipped), 2);
    QCOMPARE(mixedStageExitCode(allSkipped, done), 2);
    QCOMPARE(mixedStageExitCode(allSkipped, allSkipped), 1);

    const JobResult blocking[]{{"failed", "StageSkipped", {}},
                               {"failed", "NoSpace", {}, 1u},
                               {"cancelled", "Cancelled", {}},
                               IPut::Client::unknownJobResult()};
    for (const auto &result : blocking) {
        QVERIFY(!stageBatchCanContinue(result));
        QCOMPARE(mixedStageExitCode(result, done), 1);
        QCOMPARE(mixedStageExitCode(done, result), 1);
    }
}

void CliArgumentsTest::renderBackups() {
    const QVariantMap row{{"text", "daemon backup text"}, {"initial", true}, {"bytes", 20ULL}};
    QCOMPARE(backupLines({row}), QStringList{QStringLiteral("daemon backup text")});
    auto scoped = row;
    scoped.insert("scope", "full");
    QCOMPARE(backupLines({scoped}), QStringList{QStringLiteral("daemon backup text [full]")});
}

void CliArgumentsTest::waitsForBrowsePublication() {
    const IntentReply loading{{}, iput::dbus::NotReady, "The library is still loading"};
    for (const bool publication : {true, false}) {
        QStringList events;
        const auto reply = retryBrowse(
            [&]() -> IntentReply {
                events.append("browse");
                if (events.size() == 1)
                    return loading;
                IPut::Client::BrowseResult page;
                page.rows.append(IPut::Client::Item{.id = "one", .kind = "song", .title = "Track"});
                return {QVariant::fromValue(page), {}, {}};
            },
            [&] {
                events.append(publication ? "signal" : "timeout");
                return publication;
            });
        QString out, err;
        QTextStream output(&out), errors(&err);
        QCOMPARE(writeBrowseReply(reply, "songs", output, errors), publication ? 0 : 1);
        QCOMPARE(events, publication ? QStringList({"browse", "signal", "browse"})
                                     : QStringList({"browse", "timeout"}));
        if (publication) {
            QVERIFY(out.contains("song:one\tTrack\t"));
            QVERIFY(err.isEmpty());
        } else {
            QVERIFY(out.isEmpty());
            QVERIFY(err.contains(loading.message));
        }
    }
}

void CliArgumentsTest::folderTargets() {
    const struct {
        QStringList args;
        Command command;
    } cases[] = {
        {{"library", "add", "--folder", "Rock", "My iPod"}, Command::StageLibraryFolder},
        {{"library", "fix-metadata", "--folder", "Rock"}, Command::FixLibraryMetadata},
        {{"library", "remove", "--folder", "/music/Rock"}, Command::RemoveLibraryItems},
        {{"library", "trash", "--folder", "directory:/music/Rock"}, Command::TrashLibraryItems},
        {{"library", "browse", "--view", "files"}, Command::Browse},
        {{"library", "browse", "--view", "files", "--path", "Rock"}, Command::Browse},
        {{"library", "browse", "--view", "albums"}, Command::Browse},
        {{"browse", "library", "files", "--path", "/music"}, Command::Browse}};
    for (const auto &entry : cases)
        QVERIFY2(parseArguments(entry.args).command == entry.command,
                 qPrintable(entry.args.join(' ')));
    for (const auto &args :
         {QStringList{"library", "add", "--folder", "Rock"},
          QStringList{"library", "add", "--folder", "Rock", "iPod", "extra"},
          QStringList{"library", "remove", "--folder"},
          QStringList{"library", "remove", "--folder", "--all"},
          QStringList{"library", "trash", "--folder", "Rock", "extra"},
          QStringList{"library", "edit", "--folder", "Rock"},
          QStringList{"library", "browse", "--view", "files", "--path"},
          QStringList{"library", "browse", "--view", "files", "--type", "music"},
          QStringList{"library", "browse", "files"},
          QStringList{"browse", "library", "songs", "--path", "/music"},
          QStringList{"browse", "library", "files", "--path", "/a", "--path", "/b"},
          QStringList{"browse", "iPod", "files"}})
        QVERIFY2(parseArguments(args).command == Command::Invalid, qPrintable(args.join(' ')));

    const auto add = parseArguments({"library", "add", "--folder", "Rock", "My iPod"});
    QCOMPARE(add.device, u"My iPod"_s);
    QCOMPARE(add.values, QStringList{u"Rock"_s});
    QVERIFY(add.folderTarget);
    const auto fix = parseArguments({"library", "fix-metadata", "--folder", "Rock"});
    QCOMPARE(fix.cleanupScope, u"items"_s);
    QVERIFY(fix.folderTarget);
    QVERIFY(!parseArguments({"library", "remove", "song:x"}).folderTarget);
    const auto browse = parseArguments({"library", "browse", "--view", "files", "--path", "Rock"});
    QCOMPARE(browse.browse.view, u"files"_s);
    QCOMPARE(browse.browse.query.path, u"Rock"_s);

    QCOMPARE(libraryDirectoryTarget(u"Rock/../Pop"_s, u"/home/u"_s), u"/home/u/Pop"_s);
    QCOMPARE(libraryDirectoryTarget(u"/music/Rock/"_s, u"/home/u"_s), u"/music/Rock"_s);
    QCOMPARE(libraryDirectoryTarget(u"directory:/music/Rock/"_s, u"/home/u"_s), u"/music/Rock"_s);
    QCOMPARE(libraryDirectoryTarget(u"folder:/music"_s, u"/home/u"_s), u"/music"_s);

    IPut::Client::BrowseResult result;
    result.rows.append({.id = u"/music/Rock"_s,
                        .kind = u"directory"_s,
                        .title = u"Rock"_s,
                        .state = u"none"_s,
                        .subtitle = u"2 songs"_s});
    result.rows.append({.id = u"song-id"_s,
                        .kind = u"song"_s,
                        .title = u"Title"_s,
                        .state = u"none"_s,
                        .fileName = u"01 Title.mp3"_s});
    QString text, errors;
    QTextStream out(&text), err(&errors);
    QCOMPARE(writeBrowseReply({QVariant::fromValue(result), {}, {}}, u"files"_s, out, err), 0);
    out.flush();
    QCOMPARE(text, u"HANDLE\tNAME\tDETAIL\tSTATE\n"
                   "directory:/music/Rock\tRock\t2 songs\tnone\n"
                   "song:song-id\t01 Title.mp3\tTitle\tnone\n"_s);
}

QTEST_APPLESS_MAIN(CliArgumentsTest)
#include "cli-arguments-test.moc"
