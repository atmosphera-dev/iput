// SPDX-License-Identifier: GPL-3.0-or-later
#include "browser.h"
#include "drafts.h"
#include "iput-dbus-contract.h"
#include "row-actions.h"

#include <QtTest>

using namespace IPut::Client;
using namespace Qt::StringLiterals;
using Surface = BrowseTarget::Surface;

namespace {
struct BrowseFixture {
    struct Call {
        BrowseTarget target;
        QString view;
        BrowseQuery query;
    };
    QList<Call> calls;
    Browser browser{
        [this](const BrowseTarget &target, const QString &view, const BrowseQuery &query) {
            calls.append({target, view, query});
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
    void sortingIsCapabilityGatedAndLeavesFixContextUntouched() {
        BrowseFixture read;
        auto &browser = read.browser;
        browser.setContext(Surface::Library, 1, true, {});
        browser.selectViewChoice(u"songs"_s);
        QVERIFY(!browser.canSort());
        browser.setSort(u"most-played"_s);
        QVERIFY(browser.currentRequest().query.sort.isEmpty());
        browser.setSortOrders({u"name"_s, u"added"_s, u"last-played"_s, u"most-played"_s});
        QVERIFY(browser.canSort());
        QCOMPARE(browser.currentRequest().query.sort, u"most-played"_s);
        QCOMPARE(browser.sortSummary(), u"Sorted by most played"_s);
        QVERIFY(!browser.libraryFixContext().contains(u"sort"_s));
        QTRY_VERIFY(!read.calls.isEmpty());
        const auto oldRequest = read.calls.size();
        read.reply({item(u"one"_s)});
        const auto context = browser.context();
        browser.setSort(u"added"_s);
        QVERIFY(browser.context() > context);
        QTRY_VERIFY(read.calls.size() > oldRequest);
        QVERIFY(browser.rows().isEmpty());
        QCOMPARE(browser.sortSummary(), u"Recently added first"_s);
        browser.setSort(u"last-played"_s);
        QCOMPARE(browser.sortSummary(), u"Sorted by last played"_s);
        browser.selectViewChoice(u"albums"_s);
        QVERIFY(!browser.sortedByArtist());
        browser.setSort(u"name"_s);
        QTRY_COMPARE(read.calls.last().view, u"albums"_s);
        QTRY_COMPARE(read.calls.last().query.sort, u"name"_s);
        read.reply({item(u"album"_s, u"album"_s)});
        QVERIFY(browser.sortedByArtist());
        QCOMPARE(browser.sortSummary(), u"Sorted by artist"_s);
        browser.openGroup(0, u"album"_s);
        QVERIFY(!browser.canSort());
        QVERIFY(browser.currentRequest().query.sort.isEmpty());
        QVERIFY(browser.sortSummary().isEmpty());
        browser.back();
        browser.selectViewChoice(u"playlists"_s);
        QVERIFY(!browser.canSort());
        QVERIFY(browser.currentRequest().query.sort.isEmpty());
        browser.selectViewChoice(u"files"_s);
        QVERIFY(browser.canSort());
        QVERIFY(!browser.libraryFixContext().contains(u"sort"_s));
        browser.setSortOrders({});
        QVERIFY(!browser.canSort());
        QVERIFY(browser.currentRequest().query.sort.isEmpty());
    }

    void filesAreTheDefaultUntilTheUserChoosesAView() {
        BrowseFixture read;
        auto &browser = read.browser;
        browser.setContext(Surface::Library, 1, true, {});
        QTRY_COMPARE(read.calls.size(), 1);
        QCOMPARE(browser.view(), u"files"_s);
        QCOMPARE(browser.currentRequest().query, BrowseQuery{});
        auto root = item(u"/Music/Rock"_s, u"directory"_s);
        read.reply({root});
        browser.openDirectory(0, root.id);
        QTRY_COMPARE(read.calls.size(), 2);
        browser.selectContentType(u"music-videos"_s);
        QTRY_COMPARE(read.calls.size(), 3);
        QCOMPARE(browser.view(), u"files"_s);
        QVERIFY(browser.directoryScope().isEmpty());
        browser.selectViewChoice(u"artists"_s);
        QTRY_COMPARE(read.calls.size(), 4);
        browser.selectContentType(u"music"_s);
        QTRY_COMPARE(read.calls.size(), 5);
        QCOMPARE(browser.view(), u"artists"_s);
        browser.selectViewChoice(u"albums"_s);
        QTRY_COMPARE(read.calls.size(), 6);
        browser.selectContentType(u"music-videos"_s);
        QTRY_COMPARE(read.calls.size(), 7);
        QCOMPARE(browser.view(), u"artists"_s);
        browser.selectContentType(u"music"_s);
        QTRY_COMPARE(read.calls.size(), 8);
        QCOMPARE(browser.view(), u"albums"_s);
    }

    void libraryUndoExpiryPreservesPendingTrash() {
        LibraryUndoRequests requests;
        requests.trashStarted(1, u"A"_s);
        // A completes at t=0, B starts at t=9, then A's notice expires at t=10.
        QVERIFY(requests.complete(1, {.state = u"done"_s, .undoToken = u"token-a"_s}));
        requests.trashStarted(2, u"B"_s);
        requests.dismiss(); // The BrowserModel timer calls this same operation.
        QVERIFY(requests.message().isEmpty());
        QVERIFY(requests.complete(2, {.state = u"done"_s, .undoToken = u"token-b"_s}));
        QCOMPARE(requests.token(), u"token-b"_s);
        QCOMPARE(requests.message(), u"B deleted"_s);
    }

    void unknownFolderKindDoesNotRestrictScope() {
        BrowseFixture library, catalogue;
        auto folder = item(u"/Music"_s, u"folder"_s);
        QVERIFY(folder.folderKind.isEmpty());
        catalogue.browser.selectView(u"folders"_s);
        catalogue.browser.setContext(Surface::Library, 1, true, {});
        QTRY_COMPARE(catalogue.calls.size(), 1);
        catalogue.reply({folder});
        auto &browser = library.browser;
        browser.setContext(Surface::Library, 1, true, {});
        browser.selectViewChoice(u"artists"_s);
        browser.openFolder(0, folder.id, catalogue.browser);
        QCOMPARE(browser.folderScope(), folder.id);
        QVERIFY(browser.folderChoices(&catalogue.browser).last().available);
        browser.selectContentType(u"music-videos"_s, &catalogue.browser);
        QCOMPARE(browser.currentRequest().query.folder, folder.id);
        QVERIFY(browser.folderChoices(&catalogue.browser).last().available);

        catalogue.browser.reload();
        QTRY_COMPARE(catalogue.calls.size(), 2);
        catalogue.reply({});
        browser.selectContentType(u"music"_s, &catalogue.browser);
        QVERIFY(browser.folderScope().isEmpty());
    }

    void libraryUndoKeepsTheRightToken() {
        LibraryUndoRequests requests;
        requests.trashStarted(10, u"Kalashnikov"_s);
        requests.trashStarted(20, u"Failed title"_s);
        QVERIFY(requests.complete(10, {.state = u"done"_s, .undoToken = u"A"_s}));
        QVERIFY(!requests.complete(20, {.state = u"failed"_s}));
        QCOMPARE(requests.token(), u"A"_s);
        QCOMPARE(requests.message(), u"Kalashnikov deleted"_s);
        requests.undoStarted(30);
        QVERIFY(!requests.complete(30, {.state = u"failed"_s}));
        QCOMPARE(requests.token(), u"A"_s);
        requests.undoStarted(40);
        requests.trashStarted(50, u"Ederlezi"_s);
        QVERIFY(requests.complete(50, {.state = u"done"_s, .undoToken = u"B"_s}));
        QVERIFY(!requests.complete(40, {.state = u"done"_s}));
        QCOMPARE(requests.token(), u"B"_s);
        QCOMPARE(requests.message(), u"Ederlezi deleted"_s);
        requests.undoStarted(60);
        QVERIFY(requests.complete(60, {.state = u"done"_s}));
        QVERIFY(requests.token().isEmpty());
        QVERIFY(requests.message().isEmpty());
    }

    void libraryTrashSelectionKeepsExactPathAndRejectsStaleRows() {
        auto row = item(u"song:one"_s);
        row.canTrash = true;
        const auto actions = describeRow(row, true, true, false, false);
        QVERIFY(!LibraryTrashSelection::fromRow(row, actions, 42));
        row.path = u"/Music/03 - <Kalashnikov>&.mp3"_s;
        QVERIFY(
            !LibraryTrashSelection::fromRow(row, describeRow(row, true, false, false, false), 42));
        const auto selection = LibraryTrashSelection::fromRow(row, actions, 42);
        QVERIFY(selection);
        QCOMPARE(selection->path, row.path);
        QVERIFY(selection->matches(row, actions, 42));
        QVERIFY(!selection->matches(row, actions, 43));
        QVERIFY(!selection->matches(row, {}, 42));
        auto other = row;
        other.id = u"song:replacement"_s;
        QVERIFY(!selection->matches(other, actions, 42));
        row.path += u".bak"_s;
        QVERIFY(!selection->matches(row, actions, 42));
    }

    void foldersAndFilesNavigation() {
        BrowseFixture library;
        auto &browser = library.browser;
        browser.setContext(Surface::Library, 1, true, {});
        QTRY_COMPARE(library.calls.size(), 1);
        const auto views = browser.viewChoices();
        QVERIFY(std::any_of(views.cbegin(), views.cend(), [](const Choice &view) {
            return view.key == u"files"_s && view.label == u"Folders & Files"_s &&
                   view.detail == u"folders"_s;
        }));
        browser.selectViewChoice(u"files"_s);
        QTRY_COMPARE(library.calls.size(), 2);
        // The top level lists the library folders; no content type narrows it.
        QCOMPARE(library.calls.last().view, u"files"_s);
        QCOMPARE(library.calls.last().query, BrowseQuery{});
        QCOMPARE(browser.libraryFixContext(), (QVariantMap{{u"view"_s, u"files"_s}}));
        auto rock = item(u"/Music/Russian Rock"_s, u"directory"_s);
        rock.title = u"Russian Rock"_s;
        library.reply({rock, item(u"song-id"_s)});
        browser.openDirectory(1, u"song-id"_s);
        QCOMPARE(library.calls.size(), 2);
        browser.openDirectory(0, rock.id);
        QTRY_COMPARE(library.calls.size(), 3);
        QCOMPARE(library.calls.last().query.path, rock.id);
        QCOMPARE(browser.libraryFixContext(),
                 (QVariantMap{{u"view"_s, u"files"_s}, {u"path"_s, rock.id}}));
        QVERIFY(!browser.inGroup());
        auto decade = item(u"/Music/Russian Rock/1980s"_s, u"directory"_s);
        decade.title = u"1980s"_s;
        library.reply({decade});
        browser.openDirectory(0, decade.id);
        QTRY_COMPARE(library.calls.size(), 4);
        QStringList crumbs;
        for (const auto &location : browser.path())
            crumbs.append(location.title);
        QCOMPARE(crumbs,
                 (QStringList{u"Music"_s, u"Folders & Files"_s, u"Russian Rock"_s, u"1980s"_s}));
        // Switching the content type keeps the folder.
        browser.selectContentType(u"music-videos"_s);
        QTRY_COMPARE(library.calls.size(), 5);
        QCOMPARE(library.calls.last().query.path, decade.id);
        QCOMPARE(browser.path().size(), 4);
        browser.back();
        QTRY_COMPARE(library.calls.size(), 6);
        QCOMPARE(library.calls.last().query.path, rock.id);
        browser.back();
        QTRY_COMPARE(library.calls.size(), 7);
        QVERIFY(library.calls.last().query.path.isEmpty());
        QCOMPARE(browseArguments({Surface::Library, {}}, {.path = rock.id}),
                 (QVariantMap{{u"path"_s, rock.id}}));
    }

    void showsFoldersAndFilesInTheFileManager() {
        BrowseFixture library, catalogue;
        auto &browser = library.browser;
        browser.setContext(Surface::Library, 1, true, {});
        catalogue.browser.selectView(u"folders"_s);
        catalogue.browser.setContext(Surface::Library, 1, true, {});
        QTRY_COMPARE(catalogue.calls.size(), 1);
        auto root = item(u"/Music"_s, u"folder"_s);
        root.folderKind = u"all"_s;
        catalogue.reply({root, item(u"/Offline"_s, u"folder"_s, false)});
        // Outside Folders & Files, library folders resolve as before.
        QCOMPARE(browser.folderToShow(root.id, &catalogue.browser), root.id);
        QVERIFY(browser.folderToShow(u"/Offline"_s, &catalogue.browser).isEmpty());
        QCOMPARE(catalogue.browser.folderToShow(root.id, nullptr), root.id);
        QVERIFY(browser.folderToShow(u"/elsewhere"_s, &catalogue.browser).isEmpty());

        const auto previousReads = library.calls.size();
        browser.selectViewChoice(u"files"_s);
        QTRY_COMPARE(library.calls.size(), previousReads + 1);
        auto rock = item(u"/Music/Rock"_s, u"directory"_s);
        rock.path = rock.id;
        rock.subtitle = u"Empty folder"_s;
        QCOMPARE(rock.count, 0u);
        auto gone = item(u"/Offline/Gone"_s, u"directory"_s, false);
        gone.path = gone.id;
        auto song = item(u"song-id"_s);
        song.path = u"/Music/top.mp3"_s;
        auto missing = item(u"missing-id"_s, u"song"_s, false);
        missing.path = u"/Offline/x.mp3"_s;
        library.reply({rock, gone, song, missing});
        QCOMPARE(browser.folderToShow(rock.id, &catalogue.browser), rock.id);
        QVERIFY(browser.folderToShow(gone.id, &catalogue.browser).isEmpty());
        QCOMPARE(browser.itemToShow(2, song.id), song.path);
        QVERIFY(browser.itemToShow(3, missing.id).isEmpty());
        QVERIFY(browser.itemToShow(0, rock.id).isEmpty());
        QVERIFY(browser.itemToShow(2, rock.id).isEmpty());
        browser.openDirectory(0, rock.id);
        QTRY_COMPARE(library.calls.last().query.path, rock.id);
        // The header's folder is the one being listed.
        QCOMPARE(browser.folderToShow({}, &catalogue.browser), rock.id);
    }

    void fixCapabilityDoesNotDisappearWhenClean() {
        for (const bool library : {false, true}) {
            for (const auto &kind : {u"song"_s, u"music-video"_s, u"directory"_s}) {
                Item row{.id = u"item"_s, .kind = kind, .canCleanUp = true, .canFix = true};
                auto actions = describeRow(row, library, true, true, false);
                QVERIFY(actions.cleanUp.visible);
                QVERIFY(!actions.cleanUp.enabled);
                QCOMPARE(actions.cleanUp.reason, u"Nothing to fix"_s);
                QVERIFY(!rowIntent(RowAction::CleanUp, row, actions));
                row.needsFix = true;
                if (kind == u"directory"_s) {
                    QVERIFY(!describeRow(row, library, true, true, false).cleanUp.enabled);
                    row.needsFixCount = 1;
                }
                actions = describeRow(row, library, true, true, false);
                QVERIFY(actions.cleanUp.visible && actions.cleanUp.enabled);
                QVERIFY(actions.cleanUp.reason.isEmpty());
                QVERIFY(rowIntent(RowAction::CleanUp, row, actions));
                QVERIFY(!describeRow(row, library, false, false, false).cleanUp.enabled);
                row.canFix = row.canCleanUp = false;
                actions = describeRow(row, library, true, true, false);
                QVERIFY(!actions.cleanUp.visible && !actions.cleanUp.enabled);
                QVERIFY(actions.cleanUp.reason.isEmpty());
            }
        }
    }

    void folderRowActionsNameTheFolder() {
        Item folder{.id = u"/Music/Rock"_s,
                    .kind = u"directory"_s,
                    .state = u"none"_s,
                    .canFix = true,
                    .canRemove = true,
                    .canTrash = true,
                    .needsFix = true,
                    .subtitle = u"3 songs, 1 playlist"_s,
                    .path = u"/Music/Rock"_s,
                    .stageIds = {u"/Music/Rock"_s},
                    .memberIds = {u"/Music/Rock"_s},
                    .add = true,
                    .needsFixCount = 1};
        const auto actions = describeRow(folder, true, true, true, false);
        QVERIFY(actions.open && actions.add.enabled && actions.remove.enabled &&
                actions.cleanUp.enabled && actions.trash.enabled);
        QCOMPARE(keyboardAction(actions, false), RowAction::Open);
        for (const auto action :
             {RowAction::Add, RowAction::Remove, RowAction::CleanUp, RowAction::Trash})
            QCOMPARE(rowIntent(action, folder, actions)->ids, QStringList{folder.id});
        const auto selection = LibraryTrashSelection::fromRow(folder, actions, 7);
        QVERIFY(selection && selection->folder);
        QCOMPARE(selection->detail, folder.subtitle);
        folder.sizeText = u"436 MB"_s;
        QCOMPARE(LibraryTrashSelection::fromRow(folder, actions, 7)->detail,
                 folder.subtitle + u" \u00b7 436 MB"_s);
        folder.available = false;
        QVERIFY(!describeRow(folder, true, true, true, false).open);
        folder.available = true;
        folder.stageIds.clear();
        QVERIFY(!describeRow(folder, true, true, true, false).add.visible);
        QVERIFY(!LibraryTrashSelection::fromRow(item(u"x"_s), actions, 7));
        folder.root = true;
        folder.canTrash = false;
        folder.memberIds.clear();
        const auto rootActions = describeRow(folder, true, true, true, false);
        QVERIFY(rootActions.remove.enabled && !rootActions.trash.visible);
        const auto removeRoot = rowIntent(RowAction::Remove, folder, rootActions);
        QVERIFY(removeRoot);
        QCOMPARE(removeRoot->scope, u"folder"_s);
        QCOMPARE(removeRoot->ids, QStringList{folder.id});
        // Staging has no Folders & Files tab.
        QVERIFY(libraryOnlyView(u"files"_s));
        const auto staging = stagingViews();
        QVERIFY(std::none_of(staging.cbegin(), staging.cend(),
                             [](const Choice &view) { return view.key == u"files"_s; }));
    }

    void filesPlaylistOpensMixedMembersAndBackReturnsToDirectory() {
        BrowseFixture read;
        auto &browser = read.browser;
        browser.setContext(Surface::Library, 1, true, {});
        QTRY_COMPARE(read.calls.size(), 1);
        auto directory = item(u"/Music/Rock"_s, u"directory"_s);
        read.reply({directory});
        browser.openDirectory(0, directory.id);
        QTRY_COMPARE(read.calls.size(), 2);
        const auto playlist = item(u"/Music/Rock/set.m3u8"_s, u"playlist"_s);
        read.reply({playlist});
        browser.openGroup(0, playlist.id);
        QTRY_COMPARE(read.calls.size(), 3);
        QVERIFY(browser.filesView() && browser.inGroup());
        QCOMPARE(read.calls.last().view, u"members"_s);
        QCOMPARE(read.calls.last().query,
                 (BrowseQuery{.groupKind = u"playlist"_s, .groupId = playlist.id}));
        QCOMPARE(browser.directoryScope(), directory.id);
        browser.back();
        QTRY_COMPARE(read.calls.size(), 4);
        QCOMPARE(read.calls.last().view, u"files"_s);
        QCOMPARE(read.calls.last().query.path, directory.id);
        QVERIFY(!browser.inGroup());
    }

    void removeLibraryGroupsUsesMemberIds() {
        for (const auto &kind : {u"album"_s, u"artist"_s, u"playlist"_s}) {
            const QStringList members = kind == u"playlist"_s ? QStringList{u"/list.m3u8"_s}
                                                              : QStringList{u"one"_s, u"two"_s};
            const Item group{
                .id = u"test"_s, .kind = kind, .canRemove = true, .memberIds = members};
            const auto intent =
                rowIntent(RowAction::Remove, group, describeRow(group, true, true, false, false));
            QVERIFY(intent);
            QCOMPARE(intent->ids, members);
        }
    }
    void waitsForPublishedBrowse() {
        BrowseFixture read;
        auto &browser = read.browser;
        browser.setContext(Surface::Staging, 1, true, Device);
        browser.selectView(u"songs"_s);
        QTRY_COMPARE(read.calls.size(), 1);
        browser.complete(1, {}, false, browseNotReady(iput::dbus::NotReady));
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
        staging.browser.selectTab(u"music-videos"_s);
        QVERIFY(staging.browser.context() > context);
        QCOMPARE(staging.browser.path().last().id, u"music-videos"_s);
        staging.browser.setContext(Surface::Staging, 1, true, disconnected);
        QCOMPARE(staging.browser.view(), u"music-videos"_s);
        staging.browser.selectTab(u"songs"_s);
        QCOMPARE(staging.browser.view(), u"songs"_s);
        QTRY_COMPARE(staging.calls.size(), 1);
        QCOMPARE(staging.calls.first().view, u"songs"_s);
    }

    void rowsAreCurrentOnlyAfterAReadThatFollowsTheChange() {
        BrowseFixture read;
        auto &browser = read.browser;
        browser.setContext(Surface::Staging, 1, true, Device);
        browser.selectView(u"playlists"_s);
        QTRY_COMPARE(read.calls.size(), 1);
        read.reply({item(u"old"_s, u"playlist"_s)});
        QVERIFY(browser.rowsCurrent());
        QSignalSpy changed(&browser, &Browser::rowsCurrentChanged);

        browser.invalidateLists(u"/device/other"_s);
        browser.invalidateLists({}); // The Library changed, not this iPod.
        QVERIFY(browser.rowsCurrent());
        QTRY_COMPARE(read.calls.size(), 2);

        // This change arrives while the read before it is still running.
        browser.invalidateLists(Device.path);
        QVERIFY(!browser.rowsCurrent());
        QCOMPARE(changed.size(), 1);
        browser.complete(2, {{item(u"old"_s, u"playlist"_s)}, {}}, true);
        QCOMPARE(browser.rows().first().id, u"old"_s);
        QVERIFY(!browser.rowsCurrent());
        QTRY_COMPARE(read.calls.size(), 3);
        browser.complete(3, {}, false, true);
        QVERIFY(!browser.rowsCurrent()); // Not ready: the old rows are kept.
        browser.invalidateLists(Device.path);
        QCOMPARE(changed.size(), 1);
        QTRY_COMPARE(read.calls.size(), 4);
        read.reply({item(u"renamed"_s, u"playlist"_s)});
        QCOMPARE(browser.rows().first().id, u"renamed"_s);
        QVERIFY(browser.rowsCurrent());
        QCOMPARE(changed.size(), 2);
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
        QSignalSpy replacements(&browser, &Browser::rowsReplaced);
        browser.setContext(Surface::Staging, 1, true, Device);
        QTRY_COMPARE(read.calls.size(), 1);
        const auto a = item(u"one"_s);
        const auto b = item(u"two"_s);
        read.reply({a, b}, u"Summary"_s);
        QCOMPARE(replacements, (QList<QVariantList>{{true}}));
        browser.reload();
        QTRY_COMPARE(read.calls.size(), 2);
        read.reply({a, b}, u"New summary"_s);
        QCOMPARE(browser.summary(), u"New summary"_s);
        QCOMPARE(replacements.size(), 1);
        browser.reload();
        QTRY_COMPARE(read.calls.size(), 3);
        read.reply({b, a});
        QCOMPARE(replacements, (QList<QVariantList>{{true}, {false}}));
    }

    void replacementsDistinguishNavigationFromRefresh() {
        BrowseFixture read, folders;
        auto &browser = read.browser;
        auto folder = item(u"/Music"_s, u"folder"_s);
        folder.folderKind = u"all"_s;
        const auto album = item(u"A"_s, u"album"_s);
        folders.browser.selectView(u"folders"_s);
        folders.browser.setContext(Surface::Library, 1, true, {});
        QTRY_COMPARE(folders.calls.size(), 1);
        folders.reply({folder});
        browser.setContext(Surface::Library, 1, true, {});
        QTRY_COMPARE(read.calls.size(), 1);
        read.reply({album});

        QSignalSpy replacements(&browser, &Browser::rowsReplaced);
        const QList<QVariantList> navigation{{true}, {true}}; // Old rows clear, new rows arrive.
        browser.selectViewChoice(u"albums"_s);
        QTRY_COMPARE(read.calls.size(), 2);
        read.reply({album});
        QCOMPARE(replacements, navigation);
        replacements.clear();
        browser.selectFolder(folder.id, &folders.browser);
        QTRY_COMPARE(read.calls.size(), 3);
        read.reply({album});
        QCOMPARE(replacements, navigation);
        replacements.clear();
        browser.openGroup(0, album.id);
        QTRY_COMPARE(read.calls.size(), 4);
        read.reply({item(u"song"_s)});
        QCOMPARE(replacements, navigation);
        replacements.clear();
        browser.selectContentType(u"music-videos"_s, &folders.browser);
        QTRY_COMPARE(read.calls.size(), 5);
        read.reply({item(u"playlist"_s, u"playlist"_s)});
        QCOMPARE(replacements, navigation);
        replacements.clear();
        browser.setContext(Surface::Staging, 1, true, Device);
        QTRY_COMPARE(read.calls.size(), 6);
        read.reply({item(u"video"_s, u"music-video"_s)});
        QCOMPARE(replacements, navigation);
        replacements.clear();
        auto otherDevice = Device;
        ++otherDevice.incarnation;
        browser.setContext(Surface::Staging, 1, true, otherDevice);
        QTRY_COMPARE(read.calls.size(), 7);
        read.reply({item(u"video"_s, u"music-video"_s)});
        QCOMPARE(replacements, navigation);
        replacements.clear();
        browser.invalidateLists(otherDevice.path);
        QTRY_COMPARE(read.calls.size(), 8);
        read.reply({item(u"another video"_s, u"music-video"_s)});
        QCOMPARE(replacements, (QList<QVariantList>{{false}}));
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
        auto online = item(u"/online"_s, u"folder"_s);
        online.folderKind = u"all"_s;
        const auto album = item(u"album-id"_s, u"album"_s);
        folders.reply({offline});
        library.reply({album});
        QVERIFY(allRowsOffline(folders.browser.rows()));
        QVERIFY(!hasAvailableFolder(folders.browser.rows()));
        QVERIFY(!folders.browser.isEmpty());
        QVERIFY(folders.browser.showLibraryBrowser());
        QVERIFY(library.browser.sortedByArtist());
        library.browser.openFolder(0, offline.id, folders.browser);
        QVERIFY(!library.browser.canBack());
        folders.browser.invalidateFolders();
        QTRY_COMPARE(folders.calls.size(), 2);
        folders.reply({offline, online});
        QVERIFY(!allRowsOffline(folders.browser.rows()));
        QVERIFY(hasAvailableFolder(folders.browser.rows()));
        QVERIFY(containsFolder(folders.browser.rows(), offline.id));
        QVERIFY(!containsFolder(library.browser.rows(), album.id));
        auto &browser = library.browser;
        browser.openFolder(0, online.id, folders.browser);
        QVERIFY(!browser.canBack());
        browser.openFolder(1, online.id, folders.browser);
        QCOMPARE(browser.path().size(), 2);
        QCOMPARE(browser.path().last(),
                 (BrowseLocation{u"folder"_s, online.id, online.title, online.folderKind}));
        QVERIFY(library.browser.rows().isEmpty());
        QVERIFY(!library.browser.sortedByArtist());
        QTRY_COMPARE(library.calls.size(), 2);
        QCOMPARE(library.calls.last().view, u"albums"_s);
        QCOMPARE(library.calls.last().query.folder, online.id);
        library.reply({album});
        QVERIFY(browser.sortedByArtist());
        browser.selectContentType(u"music"_s, &folders.browser);
        browser.selectViewChoice(u"albums"_s);
        QTRY_COMPARE(library.calls.size(), 3);
        QCOMPARE(browser.path().size(), 3);
        library.reply({album});
        browser.openGroup(0, u"stale"_s);
        QVERIFY(!browser.inGroup());
        browser.openGroup(0, album.id);
        QVERIFY(browser.inGroup());
        QCOMPARE(browser.groupTitle(), album.title);
        QCOMPARE(browser.path().size(), 4);
        QTRY_COMPARE(library.calls.size(), 4);
        QCOMPARE(library.calls.last().view, u"members"_s);
        const auto group = library.calls.last().query;
        QCOMPARE(group.folder, online.id);
        QCOMPARE(group.groupKind, u"album"_s);
        QCOMPARE(group.groupId, album.id);
        browser.back();
        library.reply({item(u"stale group row"_s)});
        QVERIFY(browser.rows().isEmpty());
        QCOMPARE(browser.path().last().kind, u"view"_s);
        QTRY_COMPARE(library.calls.size(), 5);
        QCOMPARE(library.calls.last().view, u"albums"_s);
        QCOMPARE(library.calls.last().query.groupId, QString());
        QCOMPARE(library.calls.last().query.folder, online.id);
        browser.back();
        QCOMPARE(browser.path().last().kind, u"folder"_s);
        browser.back();
        QCOMPARE(browser.path().last().title, u"Music"_s);
        const auto generation = browser.context();
        browser.back();
        browser.navigateTo(0);
        QCOMPARE(browser.context(), generation);
        QTRY_COMPARE(library.calls.size(), 6);
        QCOMPARE(library.calls.last().view, u"files"_s);
        QCOMPARE(library.calls.last().query, BrowseQuery{});

        folders.browser.reload();
        QTRY_COMPARE(folders.calls.size(), 3);
        folders.reply({});
        QVERIFY(folders.browser.isEmpty());
        QVERIFY(!folders.browser.showLibraryBrowser());
        QVERIFY(!allRowsOffline(folders.browser.rows()));
    }

    void scopesAndContextChanges() {
        BrowseFixture library, folders;
        auto &browser = library.browser;
        const auto album = item(u"shared"_s, u"album"_s);
        const auto music = item(u"Music"_s, u"folder"_s);
        const auto other = item(u"Other"_s, u"folder"_s);
        folders.browser.selectView(u"folders"_s);
        folders.browser.setContext(Surface::Library, 1, true, {});
        QTRY_COMPARE(folders.calls.size(), 1);
        folders.reply({music, other});
        browser.setContext(Surface::Library, 1, true, {});
        browser.selectViewChoice(u"albums"_s);
        browser.openFolder(0, music.id, folders.browser);
        QTRY_COMPARE(library.calls.size(), 1);
        library.reply({album});
        browser.openGroup(0, album.id);
        QCOMPARE(browser.path().size(), 4);
        browser.selectViewChoice(u"albums"_s);
        QCOMPARE(browser.path().size(), 3);
        const auto generation = browser.context();
        browser.selectViewChoice(u"albums"_s);
        browser.selectViewChoice(u"invalid"_s);
        browser.navigateTo(2);
        browser.navigateTo(18);
        QCOMPARE(browser.context(), generation);
        browser.selectViewChoice(u"artists"_s);
        QCOMPARE(browser.folderScope(), music.id);
        QCOMPARE(browser.path().last().id, u"artists"_s);
        browser.openFolder(1, other.id, folders.browser);
        QCOMPARE(browser.path().size(), 3);
        QCOMPARE(browser.folderScope(), other.id);
        QCOMPARE(browser.view(), u"artists"_s);
        const auto scoped = browser.path();
        browser.setContext(Surface::Library, 1, true, Device);
        QCOMPARE(browser.path(), scoped);
        QTRY_COMPARE(library.calls.size(), 2);
        QCOMPARE(library.calls.last().target.device.path(), Device.path);
        QCOMPARE(library.calls.last().query.folder, other.id);
        library.reply({album});
        browser.invalidateFolders();
        QTRY_COMPARE(library.calls.size(), 3);
        QCOMPARE(library.calls.last().query.folder, other.id);
        browser.navigateTo(0);
        library.reply({album});
        QVERIFY(browser.rows().isEmpty());
        QTRY_COMPARE(library.calls.size(), 4);
        QCOMPARE(library.calls.last().view, u"files"_s);
        QCOMPARE(library.calls.last().query, BrowseQuery{});
        browser.openFolder(0, music.id, folders.browser);
        QTRY_COMPARE(library.calls.size(), 5);
        library.reply({});
        QVERIFY(browser.isEmpty());
        QCOMPARE(browser.folderScope(), music.id); // Removed folder never falls back to root.
        QVERIFY(browser.canBack());
        browser.setContext(Surface::Library, 2, true, Device);
        QVERIFY(!browser.canBack());
        browser.setContext(Surface::Staging, 2, true, Device);
        browser.openFolder(0, music.id, folders.browser);
        QVERIFY(!browser.canBack());
        browser.selectTab(u"albums"_s);
        QTRY_COMPARE(library.calls.size(), 6);
        library.reply({album});
        browser.openGroup(0, album.id);
        const auto staging = browser.path();
        auto detached = Device;
        detached.disconnected = true;
        browser.setContext(Surface::Staging, 2, true, detached);
        QCOMPARE(browser.path(), staging);
        QTRY_COMPARE(library.calls.size(), 7);
        QCOMPARE(library.calls.last().query.groupKind, u"album"_s);
        ++detached.incarnation;
        browser.setContext(Surface::Staging, 2, true, detached);
        QVERIFY(!browser.canBack());
        QCOMPARE(browser.view(), u"playlists"_s);
    }

    void projectsWireViewFromSelector() {
        BrowseQuery query;
        query.folder = u"/Music"_s;
        QCOMPARE(browseRequest(u"albums"_s, query).view, u"albums"_s);
        QCOMPARE(browseRequest(u"members"_s, query).query, query);
        query.groupKind = browseGroupKind(u"albums"_s);
        query.groupId = u"album-id"_s;
        QCOMPARE(browseRequest(u"albums"_s, query).view, u"members"_s);
        QCOMPARE(browseRequest(u"albums"_s, query).query, query);
        query = {};
        query.parent = u"legacy"_s;
        QCOMPARE(browseRequest(u"songs"_s, query).view, u"members"_s);
        QCOMPARE(browseGroupKind(u"artists"_s), u"artist"_s);
        QCOMPARE(browseGroupKind(u"playlists"_s), u"playlist"_s);
        QVERIFY(browseGroupKind(u"songs"_s).isEmpty());
    }

    void opensLegacyFolderCatalogue_data() {
        QTest::addColumn<bool>("sameBrowser");
        QTest::newRow("library-items-from-catalogue") << false;
        QTest::newRow("catalogue-itself") << true;
    }

    void opensLegacyFolderCatalogue() {
        QFETCH(bool, sameBrowser);
        BrowseFixture catalogue, library;
        catalogue.browser.selectView(u"folders"_s);
        catalogue.browser.setContext(Surface::Library, 1, true, {});
        library.browser.selectView(u"albums"_s);
        library.browser.setContext(Surface::Library, 1, true, {});
        QTRY_COMPARE(catalogue.calls.size(), 1);
        QTRY_COMPARE(library.calls.size(), 1);
        QCOMPARE(catalogue.calls.last().view, u"folders"_s);
        auto folder = item(u"/Music"_s, u"folder"_s);
        folder.folderKind = u"music"_s;
        catalogue.reply({folder});

        // The dedicated folder catalogue can resolve rows from itself or a peer.
        auto &destination = sameBrowser ? catalogue : library;
        destination.browser.openFolder(0, folder.id, catalogue.browser);
        QTRY_COMPARE(destination.calls.size(), 2);
        QCOMPARE(destination.calls.last().view, u"albums"_s);
        QCOMPARE(destination.calls.last().query.folder, folder.id);
        const auto album = item(u"Album"_s, u"album"_s);
        destination.reply({album});
        QCOMPARE(destination.browser.rows(), QList<Item>{album});
        destination.browser.back();
        QTRY_COMPARE(destination.calls.size(), 3);
        QCOMPARE(destination.calls.last().view, sameBrowser ? u"folders"_s : u"albums"_s);
        QVERIFY(destination.calls.last().query.folder.isEmpty());
    }

    void fileManagerTargetsUseFolderAvailabilityNotContentType() {
        BrowseFixture read, folders;
        auto &browser = read.browser;
        auto musicFolder = item(u"/Music"_s, u"folder"_s);
        musicFolder.folderKind = u"music"_s;
        auto videoFolder = item(u"/Videos"_s, u"folder"_s);
        videoFolder.folderKind = u"music-videos"_s;
        auto offline = item(u"/NAS"_s, u"folder"_s, false);
        offline.folderKind = u"all"_s;
        offline.reason = u"Offline"_s;
        folders.browser.selectView(u"folders"_s);
        folders.browser.setContext(Surface::Library, 1, true, {});
        QTRY_COMPARE(folders.calls.size(), 1);
        folders.reply({musicFolder, videoFolder, offline});
        browser.setContext(Surface::Library, 1, true, {});
        browser.selectViewChoice(u"songs"_s);
        QCOMPARE(browser.folderScopeTitle(), u"All folders"_s);
        QVERIFY(browser.folderToOpen({}, &folders.browser).isEmpty());
        QVERIFY(!browser.folderChoices(&folders.browser).at(2).available);
        const auto targets = browser.folderChoices(&folders.browser, true);
        QCOMPARE(targets.size(), 3);
        QVERIFY(targets.at(1).available);
        QCOMPARE(targets.at(2).icon, u"folder-off"_s);
        QVERIFY(!targets.at(2).available);
        QCOMPARE(browser.folderToOpen(videoFolder.id, &folders.browser), videoFolder.id);
        QVERIFY(browser.folderToOpen(offline.id, &folders.browser).isEmpty());
        QVERIFY(browser.folderToOpen(u"/unknown"_s, &folders.browser).isEmpty());
        QCOMPARE(folders.browser.libraryFolderToOpen(videoFolder.id), videoFolder.id);
        QVERIFY(folders.browser.libraryFolderToOpen(offline.id).isEmpty());
        QVERIFY(folders.browser.libraryFolderToOpen(u"/unknown"_s).isEmpty());
        QVERIFY(browser.libraryFolderToOpen(videoFolder.id).isEmpty());
        browser.selectFolder(musicFolder.id, &folders.browser);
        QCOMPARE(browser.folderScopeTitle(), musicFolder.title);
        QCOMPARE(browser.folderToOpen({}, &folders.browser), musicFolder.id);
        folders.browser.reload();
        QTRY_COMPARE(folders.calls.size(), 2);
        folders.reply({videoFolder, offline});
        QVERIFY(browser.folderToOpen({}, &folders.browser).isEmpty());
    }

    void typeSwitchKeepsExplicitViewsAndOnlyMatchingScope() {
        BrowseFixture read, folders;
        auto &browser = read.browser;
        const auto music = u"music"_s, videos = u"music-videos"_s;
        const auto artists = u"artists"_s;
        auto mixed = item(u"/Mixed"_s, u"folder"_s);
        mixed.folderKind = u"all"_s;
        auto clips = item(u"/Clips"_s, u"folder"_s);
        clips.folderKind = videos;
        auto offline = item(u"/Offline"_s, u"folder"_s, false);
        offline.folderKind = u"all"_s;
        offline.reason = u"Offline"_s;
        folders.browser.selectView(u"folders"_s);
        folders.browser.setContext(Surface::Library, 1, true, {});
        QTRY_COMPARE(folders.calls.size(), 1);
        folders.reply({mixed, clips, offline});
        browser.setContext(Surface::Library, 1, true, {});
        QTRY_COMPARE(read.calls.size(), 1);
        QCOMPARE(browser.path().first().kind, u"contentType"_s);
        QCOMPARE(read.calls.last().view, u"files"_s);
        QCOMPARE(read.calls.last().query, BrowseQuery{});
        const auto choices = browser.folderChoices(&folders.browser);
        QCOMPARE(choices.size(), 4);
        QCOMPARE(choices[0].title, u"All folders"_s);
        QVERIFY(choices[1].available);
        QVERIFY(choices[2].available); // Folders & Files shows every kind.
        QVERIFY(!choices[3].available);
        QCOMPARE(choices[3].reason, offline.reason);
        QCOMPARE(browser.viewChoices().size(), 5);
        browser.selectFolder(mixed.id, &folders.browser);
        browser.selectViewChoice(artists);
        QTRY_COMPARE(read.calls.size(), 2);
        QCOMPARE(read.calls.last().view, artists);
        QCOMPARE(read.calls.last().query, (BrowseQuery{.folder = mixed.id, .contentType = music}));
        const auto artist = item(u"Band"_s, u"artist"_s);
        read.reply({artist});
        browser.openGroup(0, artist.id);
        QTRY_COMPARE(read.calls.size(), 3);
        QCOMPARE(read.calls.last().view, u"members"_s);
        QCOMPARE(read.calls.last().query, (BrowseQuery{.folder = mixed.id,
                                                       .groupKind = u"artist"_s,
                                                       .groupId = artist.id,
                                                       .contentType = music}));
        browser.selectContentType(videos, &folders.browser);
        browser.complete(3, {{artist}, {}}, true);
        QVERIFY(browser.rows().isEmpty());
        QCOMPARE(browser.viewChoices().at(2).key, videos);
        QCOMPARE(browser.viewChoices().size(), 4);
        QTRY_COMPARE(read.calls.size(), 4);
        QCOMPARE(read.calls.last().view, artists);
        QCOMPARE(read.calls.last().query, (BrowseQuery{.folder = mixed.id, .contentType = videos}));
        browser.selectFolder(clips.id, &folders.browser);
        browser.selectViewChoice(videos);
        QTRY_COMPARE(read.calls.size(), 5);
        QCOMPARE(read.calls.last().query, (BrowseQuery{.folder = clips.id, .contentType = videos}));
        QCOMPARE(read.calls.last().view, videos);
        browser.selectContentType(music, &folders.browser);
        QTRY_COMPARE(read.calls.size(), 6);
        QCOMPARE(read.calls.last().query, (BrowseQuery{.contentType = music}));
        QCOMPARE(read.calls.last().view, artists);
        const auto generation = browser.context();
        browser.selectContentType(music, &folders.browser);
        browser.selectContentType(u"missing"_s, &folders.browser);
        browser.selectViewChoice(videos);
        browser.selectFolder(clips.id, &folders.browser);
        browser.selectFolder(offline.id, &folders.browser);
        QCOMPARE(browser.context(), generation);
    }

    void folderAndViewTransitionsBackAndBreadcrumbs() {
        BrowseFixture read, folders;
        auto &browser = read.browser;
        const auto music = u"music"_s, artists = u"artists"_s, files = u"files"_s;
        const auto artist = item(u"Band"_s, u"artist"_s);
        auto first = item(u"/First"_s, u"folder"_s), second = item(u"/Second"_s, u"folder"_s);
        first.folderKind = second.folderKind = u"all"_s;
        folders.browser.selectView(u"folders"_s);
        folders.browser.setContext(Surface::Library, 1, true, {});
        QTRY_COMPARE(folders.calls.size(), 1);
        QCOMPARE(folders.calls.last().query, BrowseQuery{});
        folders.reply({first, second});
        browser.setContext(Surface::Library, 1, true, {});
        browser.selectFolder(first.id, &folders.browser);
        browser.selectViewChoice(artists);
        QTRY_COMPARE(read.calls.size(), 1);
        read.reply({artist});
        browser.openGroup(0, artist.id);
        QTRY_COMPARE(read.calls.size(), 2);
        browser.selectFolder(second.id, &folders.browser);
        QTRY_COMPARE(read.calls.size(), 3);
        const BrowseQuery secondFolder{.folder = second.id, .contentType = music};
        QCOMPARE(read.calls.last().view, artists);
        QCOMPARE(read.calls.last().query, secondFolder);
        read.reply({artist});
        browser.openGroup(0, artist.id);
        QTRY_COMPARE(read.calls.size(), 4);
        browser.selectViewChoice(artists);
        QTRY_COMPARE(read.calls.size(), 5);
        QCOMPARE(read.calls.last().view, artists);
        QCOMPARE(read.calls.last().query, secondFolder);
        read.reply({artist});
        browser.openGroup(0, artist.id);
        QTRY_COMPARE(read.calls.size(), 6);
        browser.back();
        QTRY_COMPARE(read.calls.size(), 7);
        QCOMPARE(read.calls.last().view, artists);
        QCOMPARE(read.calls.last().query, secondFolder);
        browser.back();
        QTRY_COMPARE(read.calls.size(), 8);
        QCOMPARE(read.calls.last().view, files);
        QCOMPARE(read.calls.last().query, (BrowseQuery{.path = second.id}));
        browser.back();
        QTRY_COMPARE(read.calls.size(), 9);
        QCOMPARE(read.calls.last().view, files);
        QCOMPARE(read.calls.last().query, BrowseQuery{});
        QVERIFY(!browser.canBack());

        browser.selectFolder(first.id, &folders.browser);
        browser.selectViewChoice(artists);
        QTRY_COMPARE(read.calls.size(), 10);
        read.reply({artist});
        browser.openGroup(0, artist.id);
        QTRY_COMPARE(read.calls.size(), 11);
        browser.navigateTo(1);
        QTRY_COMPARE(read.calls.size(), 12);
        QCOMPARE(read.calls.last().view, files);
        QCOMPARE(read.calls.last().query, (BrowseQuery{.path = first.id}));
        browser.selectViewChoice(artists);
        browser.selectFolder({}, &folders.browser);
        QTRY_COMPARE(read.calls.size(), 13);
        QCOMPARE(read.calls.last().view, artists);
        QCOMPARE(read.calls.last().query, (BrowseQuery{.contentType = music}));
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
        song.needsFix = true;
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
