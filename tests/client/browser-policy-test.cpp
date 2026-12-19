// SPDX-License-Identifier: GPL-3.0-or-later
#include "browser.h"
#include "drafts.h"
#include "row-actions.h"

#include <QtTest>

using namespace IPut::Client;
using namespace Qt::StringLiterals;
using Surface = BrowseTarget::Surface;

namespace {
struct BrowseFixture {
    struct Call {
        BrowseTarget target;
        QString view, parent;
    };
    QList<Call> calls;
    Browser browser{
        [this](const BrowseTarget &target, const QString &view, const BrowseQuery &query) {
            calls.append({target, view, query.parent});
            return quint64(calls.size());
        }};

    void reply(QList<Item> rows, const QString &summary = {}) {
        browser.complete(calls.size(), {std::move(rows), summary}, true);
    }
};

const BrowserDevice Device{u"/device/one"_s, 1, true, false};

Item item(const QString &id, const QString &kind = u"song"_s, bool available = true) {
    Item row;
    row.id = id;
    row.kind = kind;
    row.title = id;
    row.available = available;
    return row;
}
} // namespace

class BrowserPolicyTest final : public QObject {
    Q_OBJECT
private slots:
    void waitsForPublishedBrowse() {
        BrowseFixture read;
        auto &browser = read.browser;
        browser.setContext(Surface::Staging, 1, true, Device);
        browser.selectView(u"songs"_s);
        QTRY_COMPARE(read.calls.size(), 1);
        browser.complete(1, {}, false, browseNotReady(u"org.iput.IPut1.Error.NotReady"_s));
        QCOMPARE(browser.state(), Browser::State::Loading);
        QVERIFY(Browser::readError(browser.state()).isEmpty());
        browser.invalidateLists(u"/device/other"_s);
        QCoreApplication::processEvents();
        QCOMPARE(read.calls.size(), 1);
        browser.invalidateLists(Device.path);
        QTRY_COMPARE(read.calls.size(), 2);
        read.reply({item(u"ready"_s)});
        QCOMPARE(browser.state(), Browser::State::Ready);
        QCOMPARE(browser.rows().front().id, u"ready"_s);
    }

    void targetFallbackAndDefaultTab() {
        QCOMPARE(libraryTarget(u"other"_s, {}, {}), QString());
        QCOMPARE(libraryTarget(u"other"_s, {Device.path}, Device.path), Device.path);
        QCOMPARE(libraryTarget(u"/device/two"_s, {Device.path, u"/device/two"_s}, Device.path),
                 u"/device/two"_s);

        BrowseFixture library;
        library.browser.selectView(u"albums"_s);
        library.browser.setContext(Surface::Library, 1, true, {});
        QVERIFY(library.browser.ready());
        QVERIFY(!library.browser.hasTarget());
        QTRY_COMPARE(library.calls.size(), 1);
        QVERIFY(library.calls.last().target.device.path().isEmpty());
        library.browser.setContext(Surface::Library, 1, true, Device);
        QTRY_COMPARE(library.calls.size(), 2);
        QCOMPARE(library.calls.last().target.device.path(), Device.path);
        QVERIFY(library.browser.hasTarget());

        BrowseFixture staging;
        staging.browser.setContext(Surface::Staging, 1, true, {});
        QVERIFY(!staging.browser.ready());
        auto disconnected = Device;
        disconnected.disconnected = true;
        staging.browser.setContext(Surface::Staging, 1, true, disconnected);
        QCOMPARE(staging.browser.view(), u"playlists"_s);
        staging.browser.setContext(Surface::Staging, 1, true, Device);
        QCOMPARE(staging.browser.view(), u"music-videos"_s);
        const auto context = staging.browser.context();
        staging.browser.selectView(u"music-videos"_s);
        QCOMPARE(staging.browser.context(), context); // Making the default explicit isn't a switch.
        staging.browser.setContext(Surface::Staging, 1, true, disconnected);
        QCOMPARE(staging.browser.view(), u"music-videos"_s);
        staging.browser.selectView(u"songs"_s);
        QCOMPARE(staging.browser.view(), u"songs"_s);
        QTRY_COMPARE(staging.calls.size(), 1);
        QCOMPARE(staging.calls.first().view, u"songs"_s);
    }

    void reloadCoalescesAndKeepsRowsUntilReply() {
        BrowseFixture read;
        auto &browser = read.browser;
        browser.setContext(Surface::Staging, 1, true, Device);
        browser.selectView(u"songs"_s);
        QCOMPARE(browser.state(), Browser::State::Loading);
        QTRY_COMPARE(read.calls.size(), 1);
        auto first = item(u"repeat"_s);
        first.categoryCleanUpLabel = u"Fix Songs"_s;
        auto duplicate = first;
        duplicate.title = u"Second occurrence"_s;
        read.reply({first, duplicate}, u"Summary exactly as sent"_s);
        QCOMPARE(browser.rows().size(), 2);
        QCOMPARE(browser.rows().last().title, duplicate.title);
        QCOMPARE(browser.summary(), u"Summary exactly as sent"_s);
        QCOMPARE(browser.categoryCleanUpLabel(), first.categoryCleanUpLabel);
        browser.invalidateLists(u"/device/other"_s);
        browser.invalidateFolders();
        QCoreApplication::processEvents();
        QCOMPARE(read.calls.size(), 1);

        browser.invalidateLists(Device.path);
        browser.invalidateLists({});
        browser.reload();
        QTRY_COMPARE(read.calls.size(), 2);
        QCOMPARE(browser.rows().size(), 2);
        QCOMPARE(browser.state(), Browser::State::Ready);
        browser.reload();
        QTRY_COMPARE(read.calls.size(), 3);
        browser.complete(2, {}, true);
        QCOMPARE(browser.rows().size(), 2);
        browser.complete(3, {}, false);
        QCOMPARE(browser.state(), Browser::State::Failed);
        QVERIFY(browser.rows().isEmpty());
        QVERIFY(browser.summary().isEmpty());
        browser.reload();
        QTRY_COMPARE(read.calls.size(), 4);
        read.reply({first});
        QCOMPARE(browser.state(), Browser::State::Ready);
        QCOMPARE(browser.rows().size(), 1);
    }

    void rejectsStaleContextEvenAtSamePath() {
        BrowseFixture read;
        auto &browser = read.browser;
        browser.setContext(Surface::Staging, 1, true, Device);
        browser.selectView(u"songs"_s);
        QTRY_COMPARE(read.calls.size(), 1);
        auto detached = Device;
        detached.disconnected = true;
        browser.setContext(Surface::Staging, 1, true, detached);
        browser.setContext(Surface::Staging, 1, true, Device);
        browser.complete(1, {{item(u"stale"_s)}, {}}, true);
        QVERIFY(browser.rows().isEmpty());
        QTRY_COMPARE(read.calls.size(), 2);

        const auto oldContext = browser.context();
        auto returned = Device;
        ++returned.incarnation;
        browser.setContext(Surface::Staging, 1, true, returned);
        QVERIFY(browser.context() != oldContext);
        QTRY_COMPARE(read.calls.size(), 3);
        browser.complete(2, {{item(u"stale"_s)}, {}}, true);
        QVERIFY(browser.rows().isEmpty());
        browser.setContext(Surface::Staging, 2, false, returned);
        browser.complete(3, {{item(u"stale"_s)}, {}}, true);
        QCOMPARE(browser.state(), Browser::State::Idle);
        QVERIFY(browser.rows().isEmpty());
        browser.setContext(Surface::Staging, 2, true, returned);
        QTRY_COMPARE(read.calls.size(), 4);
        read.reply({item(u"fresh"_s)});
        QCOMPARE(browser.rows().first().id, u"fresh"_s);
    }

    void onlyReplacesChangedRows() {
        BrowseFixture read;
        auto &browser = read.browser;
        QSignalSpy replacements(&browser, &Browser::rowsChanged);
        browser.setContext(Surface::Staging, 1, true, Device);
        QTRY_COMPARE(read.calls.size(), 1);
        const auto a = item(u"one"_s);
        const auto b = item(u"two"_s);
        read.reply({a, b}, u"Summary"_s);
        QCOMPARE(replacements.size(), 1);
        browser.reload();
        QTRY_COMPARE(read.calls.size(), 2);
        read.reply({a, b}, u"New summary"_s);
        QCOMPARE(browser.summary(), u"New summary"_s);
        QCOMPARE(replacements.size(), 1);
        browser.reload();
        QTRY_COMPARE(read.calls.size(), 3);
        read.reply({b, a});
        QCOMPARE(replacements.size(), 2);
    }

    void opensGroupsAcrossModelsAndDistinguishesOfflineAndEmpty() {
        BrowseFixture folders, library;
        folders.browser.selectView(u"folders"_s);
        folders.browser.setContext(Surface::Library, 1, true, {});
        library.browser.selectView(u"albums"_s);
        library.browser.setContext(Surface::Library, 1, true, {});
        QTRY_COMPARE(folders.calls.size(), 1);
        QTRY_COMPARE(library.calls.size(), 1);
        const auto offline = item(u"/offline"_s, u"folder"_s, false);
        const auto online = item(u"/online"_s, u"folder"_s);
        const auto album = item(u"album-id"_s, u"album"_s);
        folders.reply({offline});
        library.reply({album});
        QVERIFY(allRowsOffline(folders.browser.rows()));
        QVERIFY(!hasAvailableFolder(folders.browser.rows()));
        QVERIFY(!folders.browser.isEmpty());
        QVERIFY(folders.browser.showLibraryBrowser());
        QVERIFY(library.browser.sortedByArtist());
        library.browser.openGroup(0, offline.id, folders.browser);
        QVERIFY(!library.browser.inGroup());
        folders.browser.invalidateFolders();
        QTRY_COMPARE(folders.calls.size(), 2);
        folders.reply({offline, online});
        QVERIFY(!allRowsOffline(folders.browser.rows()));
        QVERIFY(hasAvailableFolder(folders.browser.rows()));
        QVERIFY(containsFolder(folders.browser.rows(), offline.id));
        QVERIFY(!containsFolder(library.browser.rows(), album.id));
        library.browser.openGroup(0, online.id, folders.browser);
        QVERIFY(!library.browser.inGroup());
        library.browser.openGroup(1, online.id, folders.browser);
        QVERIFY(library.browser.inGroup());
        QCOMPARE(library.browser.groupTitle(), online.title);
        QVERIFY(library.browser.rows().isEmpty());
        QVERIFY(!library.browser.sortedByArtist());
        QTRY_COMPARE(library.calls.size(), 2);
        QCOMPARE(library.calls.last().view, u"members"_s);
        QCOMPARE(library.calls.last().parent, online.id);
        library.browser.back();
        library.reply({item(u"stale group row"_s)});
        QVERIFY(library.browser.rows().isEmpty());
        QTRY_COMPARE(library.calls.size(), 3);
        QCOMPARE(library.calls.last().view, u"albums"_s);
        QCOMPARE(library.calls.last().parent, QString());
        library.reply({album});
        library.browser.openGroup(0, album.id, library.browser);
        QVERIFY(library.browser.inGroup());

        folders.browser.reload();
        QTRY_COMPARE(folders.calls.size(), 3);
        folders.reply({});
        QVERIFY(folders.browser.isEmpty());
        QVERIFY(!folders.browser.showLibraryBrowser());
        QVERIFY(!allRowsOffline(folders.browser.rows()));
    }

    void rowActionOperandsEligibilityAndKeyboard() {
        auto album = item(u"album"_s, u"album"_s);
        album.add = true;
        album.remove = true;
        album.stageIds = {u"source-1"_s, u"source-2"_s};
        album.memberIds = {u"staged-1"_s, u"staged-2"_s};
        const auto library = describeRow(album, true, true, true, false);
        QCOMPARE(keyboardAction(library, true), RowAction::Open);
        QCOMPARE(rowIntent(RowAction::Add, album, library)->ids, album.stageIds);
        QVERIFY(!rowIntent(RowAction::Remove, album, library));
        QVERIFY(!describeRow(album, true, true, false, false).add.visible);
        QCOMPARE(
            rowIntent(RowAction::Remove, album, describeRow(album, false, true, true, false))->ids,
            album.memberIds);
        auto playlist = album;
        playlist.kind = u"playlist"_s;
        playlist.memberIds = {u"/staging/list.m3u8"_s};
        QCOMPARE(
            rowIntent(RowAction::Remove, playlist, describeRow(playlist, false, true, true, false))
                ->ids,
            playlist.memberIds);
        auto folder = playlist;
        folder.kind = u"folder"_s;
        QVERIFY(
            !rowIntent(RowAction::Remove, folder, describeRow(folder, false, true, true, false)));

        auto song = item(u"song"_s);
        song.add = song.canUndo = song.canEdit = song.save = song.remove = song.canCleanUp = true;
        song.stageIds = {u"source"_s};
        song.undoToken = u"row-token"_s;
        song.undoLabel = u"Undo row"_s;
        song.cleanUpLabel = u"Fix Metadata"_s;
        QCOMPARE(keyboardAction(describeRow(song, true, true, true, false), true), RowAction::Add);
        auto actions = describeRow(song, false, true, true, true);
        QCOMPARE(keyboardAction(actions, false), RowAction::Undo);
        QCOMPARE(rowIntent(RowAction::Undo, song, actions)->token, song.undoToken);
        QCOMPARE(rowIntent(RowAction::Undo, song, actions)->label, song.undoLabel);
        QCOMPARE(rowIntent(RowAction::Remove, song, actions)->ids, QStringList{song.id});
        QCOMPARE(rowIntent(RowAction::CleanUp, song, actions)->scope, u"items"_s);
        QCOMPARE(rowIntent(RowAction::CleanUp, song, actions)->label, song.cleanUpLabel);
        song.canUndo = false;
        actions = describeRow(song, false, true, true, true);
        QCOMPARE(keyboardAction(actions, false), RowAction::None);
        QCOMPARE(keyboardAction(actions, true), RowAction::Edit);
        song.canEdit = false;
        actions = describeRow(song, false, true, true, true);
        QCOMPARE(keyboardAction(actions, true), RowAction::Save);
        actions = describeRow(song, false, true, true, false);
        QVERIFY(actions.save.visible);
        QVERIFY(!actions.save.enabled);
        QCOMPARE(keyboardAction(actions, true), RowAction::Remove);
        actions = describeRow(song, false, false, false, true);
        QVERIFY(actions.remove.visible);
        QVERIFY(!actions.remove.enabled);
        QVERIFY(!rowIntent(RowAction::Remove, song, actions));

        QCOMPARE(cleanupIntent(true, u"Fix all"_s)->scope, u"all"_s);
        QCOMPARE(cleanupIntent(true, u"Fix Songs"_s, u"songs"_s)->scope, u"category"_s);
        QCOMPARE(cleanupIntent(true, u"Fix Songs"_s, u"songs"_s)->ids, QStringList{u"songs"_s});
        QVERIFY(!cleanupIntent(true, {}, u"songs"_s));
        QVERIFY(!cleanupIntent(false, u"Fix all"_s));
        QVERIFY(!indexedRow({song}, 0, u"old-id"_s));
        QVERIFY(!indexedRow({song}, 1, song.id));
    }

    void undoDismissesOnlyTheCurrentBannerToken() {
        UndoBanner undo;
        QVERIFY(!undo.intent(true, true, u"banner-token"_s));
        QVERIFY(!undo.intent(false, false, u"banner-token"_s));
        QCOMPARE(undo.intent(false, true, u"banner-token"_s)->token, u"banner-token"_s);
        undo.dismiss(false, u"banner-token"_s);
        QVERIFY(!undo.intent(false, true, u"banner-token"_s));
        QVERIFY(undo.intent(false, true, u"new-token"_s));
        undo.reset();
        QVERIFY(undo.intent(false, true, u"banner-token"_s));
    }

    void editDraftDiffAndStaleCover() {
        BrowseFixture read;
        auto &browser = read.browser;
        browser.setContext(Surface::Staging, 1, true, Device);
        QTRY_COMPARE(read.calls.size(), 1);
        auto song = item(u"song"_s);
        song.canEdit = song.showTrackNumber = true;
        song.trackNumber = 5;
        song.image = u"file:///art/current.jpg"_s;
        song.artist = u"Artist"_s;
        song.album = u"Album"_s;
        song.editDialogTitle = u"Edit song"_s;
        auto video = item(u"video"_s, u"music-video"_s);
        video.canEdit = true;
        read.reply({song, video});
        EditDraft edit;
        QVERIFY(!edit.begin(browser, 1, song.id));
        QVERIFY(edit.cover().isEmpty());
        QVERIFY(edit.coverName().isEmpty());
        QVERIFY(edit.begin(browser, 0, song.id));
        QVERIFY(edit.changes().isEmpty());
        edit.chooseCover(u"/art/current.jpg"_s);
        QVERIFY(edit.changes().isEmpty());
        edit.chooseCover(u"/covers/Live #1.png"_s);
        QCOMPARE(edit.coverName(), u"Live #1.png"_s);
        QCOMPARE(edit.cover().toLocalFile(), u"/covers/Live #1.png"_s);
        edit.setTitle(u"New title"_s);
        edit.setTrackNumber(0);
        const QVariantMap expected{{u"title"_s, u"New title"_s},
                                   {u"trackNumber"_s, uint(0)},
                                   {u"coverPath"_s, u"/covers/Live #1.png"_s}};
        QCOMPARE(edit.changes(), expected);
        browser.reload();
        QTRY_COMPARE(read.calls.size(), 2);
        read.reply({video, song});
        const auto submitted = edit.submit(browser);
        QVERIFY(submitted);
        QCOMPARE(submitted->id, song.id);
        QCOMPARE(submitted->fields, expected);
        QCOMPARE(submitted->label, song.editDialogTitle);

        QVERIFY(edit.begin(browser, 1, song.id));
        edit.setTrackNumber(qint64(EditDraft::MaxTrack) + 1);
        QCOMPARE(edit.changes().value(u"trackNumber"_s).toUInt(), uint(EditDraft::MaxTrack));
        edit.setTrackNumber(5);
        QVERIFY(edit.changes().isEmpty());
        edit.setAlbum(u"New album"_s);
        QCOMPARE(edit.changes().value(u"album"_s).toString(), u"New album"_s);
        QVERIFY(edit.begin(browser, 0, video.id));
        edit.setAlbum(u"Not a song"_s);
        edit.setTrackNumber(8);
        edit.setArtist(u"New artist"_s);
        QCOMPARE(edit.changes().keys(), QStringList{u"artist"_s});
        browser.selectView(u"songs"_s);
        QVERIFY(!edit.validate(browser));
        edit.chooseCover(u"/art/late.jpg"_s);
        QVERIFY(!edit.submit(browser));
    }

    void saveDraftRechecksDestinationAndOwner() {
        BrowseFixture read;
        auto &browser = read.browser;
        browser.setContext(Surface::Staging, 1, true, Device);
        QTRY_COMPARE(read.calls.size(), 1);
        auto song = item(u"staged-song"_s);
        song.save = true;
        read.reply({song});
        auto first = item(u"/first"_s, u"folder"_s);
        first.folderKind = u"music"_s;
        auto second = item(u"/second"_s, u"folder"_s);
        second.folderKind = u"all"_s;
        SaveDraft save;
        QVERIFY(!save.begin(browser, 1, song.id));
        QVERIFY(save.begin(browser, 0, song.id));
        first.available = false;
        QVERIFY(!save.submit(browser, {first, second}, 0, first.id));
        QVERIFY(!save.submit(browser, {second, first}, 1, second.id));
        const auto submitted = save.submit(browser, {second, first}, 0, second.id);
        QVERIFY(submitted);
        QCOMPARE(submitted->id, song.id);
        QCOMPARE(submitted->folder, second.id);

        QVERIFY(save.begin(browser, 0, song.id));
        QVERIFY(save.validate(browser));
        QVERIFY(save.destinations(browser, {first}).isEmpty());
        browser.reload();
        QTRY_COMPARE(read.calls.size(), 2);
        song.save = false;
        read.reply({song});
        QVERIFY(!save.validate(browser));
        browser.reload();
        QTRY_COMPARE(read.calls.size(), 3);
        song.save = true;
        read.reply({song});
        QVERIFY(save.begin(browser, 0, song.id));
        browser.setContext(Surface::Staging, 2, true, Device);
        QTRY_COMPARE(read.calls.size(), 4);
        read.reply({song});
        QVERIFY(!save.submit(browser, {second}, 0, second.id));
    }

    void saveDraftListsOnlyEligibleDestinations() {
        BrowseFixture read;
        auto &browser = read.browser;
        browser.setContext(Surface::Staging, 1, true, Device);
        QTRY_COMPARE(read.calls.size(), 1);
        auto song = item(u"song"_s);
        song.save = true;
        auto video = song;
        video.id = u"video"_s;
        video.video = true;
        read.reply({song, video});
        const auto folder = [](const QString &kind, bool available = true) {
            auto row = item(u"/"_s + kind, u"folder"_s);
            row.folderKind = kind;
            row.available = available;
            return row;
        };
        const auto music = folder(u"music"_s), videos = folder(u"music-videos"_s);
        const auto all = folder(u"all"_s), movies = folder(u"movies"_s);
        const auto offline = folder(u"all"_s, false);
        const QList<Item> folders{music, movies, videos, offline, all};
        SaveDraft save;
        QVERIFY(save.begin(browser, 0, song.id));
        QCOMPARE(save.destinations(browser, folders), (QList<Item>{music, all}));
        QVERIFY(save.destinations(browser, {videos, offline}).isEmpty());
        QCOMPARE(save.noDestinationText(browser),
                 u"No Library folder accepts this song. Add one in Settings."_s);
        QVERIFY(save.begin(browser, 1, video.id));
        QCOMPARE(save.destinations(browser, folders), (QList<Item>{videos, all}));
        QVERIFY(save.destinations(browser, {music, movies, offline}).isEmpty());
        QCOMPARE(save.noDestinationText(browser),
                 u"No Library folder accepts this music video. Add one in Settings."_s);
        QVERIFY(!save.submit(browser, folders, 0, music.id));
        const auto submission = save.submit(browser, folders, 0, videos.id);
        QVERIFY(submission);
        QCOMPARE(submission->folder, videos.id);
    }
};

QTEST_GUILESS_MAIN(BrowserPolicyTest)
#include "browser-policy-test.moc"
