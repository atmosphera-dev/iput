// SPDX-License-Identifier: GPL-3.0-or-later
#include "playlist-draft.h"

#include <QtTest>

using namespace Qt::StringLiterals;

namespace {
QVariant browseRows(const QVariantList &rows = {}) {
    return QVariant::fromValue(IPut::Client::BrowseResult{IPut::Client::decodeItems(rows), {}});
}

struct Draft {
    Draft()
        : draft({[this](const QString &device, const QString &view) {
                     calls.append(device + u':' + view);
                     return ++request;
                 },
                 [this](const QString &device, const QString &id) {
                     calls.append(device + u':' + id);
                     return ++request;
                 },
                 [this](const QString &device, const QString &id, const QString &revision,
                        const QString &name, const QStringList &entries) {
                     saved = {{u"device"_s, device},
                              {u"id"_s, id},
                              {u"revision"_s, revision},
                              {u"name"_s, name},
                              {u"entries"_s, entries}};
                     return ++request;
                 }}) {}
    void begin(const QString &id = u"Playlists/Drive.m3u8"_s, const QString &add = {}) {
        const auto first = request + 1;
        draft.begin(u"/device/one"_s, 4, u"Athena"_s, u"/staging/Athena"_s, id, add);
        draft.completeRead(first,
                           browseRows(QVariantList{QVariantMap{{u"id"_s, u"Music/a.mp3"_s},
                                                               {u"kind"_s, u"song"_s},
                                                               {u"title"_s, u"Дорога домой"_s},
                                                               {u"artist"_s, u"Маяк"_s},
                                                               {u"path"_s, u"Music/a.mp3"_s}},
                                                   QVariantMap{{u"id"_s, u"Music/b.mp3"_s},
                                                               {u"kind"_s, u"song"_s},
                                                               {u"title"_s, u"夜の散歩"_s},
                                                               {u"artist"_s, u"青空"_s},
                                                               {u"path"_s, u"Music/b.mp3"_s}}}),
                           {}, {});
        draft.completeRead(first + 1, browseRows(), {}, {});
        if (!id.isEmpty() && add.isEmpty())
            document(first + 2);
    }
    void document(quint64 id) {
        draft.completeRead(id,
                           QVariantMap{{u"id"_s, u"Playlists/Drive.m3u8"_s},
                                       {u"revision"_s, u"r1"_s},
                                       {u"name"_s, u"Drive"_s},
                                       {u"entries"_s, QStringList{u"Music/a.mp3"_s, u"missing:1"_s,
                                                                  u"Music/a.mp3"_s}}},
                           {}, {});
    }
    quint64 request = 0;
    QStringList calls;
    QVariantMap saved;
    PlaylistDraft draft;
};
} // namespace

class PlaylistDraftTest : public QObject {
    Q_OBJECT
private slots:
    void notReadyWaitsForStagingAndCoalescesRefreshes() {
        Draft f;
        f.draft.begin(u"/device/one"_s, 4, u"Athena"_s, u"/staging/Athena"_s);
        f.draft.completeRead(1, {}, u"io.github.alexindigo.IPut.Error.NotReady"_s,
                             u"The iPod folder is still loading"_s);
        f.draft.completeRead(2, browseRows(), {}, {});
        QVERIFY(!f.draft.loading());
        QVERIFY(f.draft.canRetry());
        QVERIFY(f.draft.error().contains(u"Retry"_s));
        QVERIFY(!f.draft.editable());
        QCOMPARE(f.draft.emptyCandidateText(), u"Staged tracks are not loaded."_s);
        f.draft.refreshStaging(u"/device/other"_s);
        QCOMPARE(f.request, quint64(2));
        f.draft.refreshStaging(u"/device/one"_s);
        QCOMPARE(f.request, quint64(4));
        f.draft.refreshStaging(u"/device/one"_s); // One more invalidation while reads run.
        QCOMPARE(f.request, quint64(4));
        f.draft.completeRead(3, browseRows(), {}, {});
        f.draft.completeRead(4, browseRows(), {}, {});
        QCOMPARE(f.request, quint64(6));
        f.draft.completeRead(5, browseRows(), {}, {});
        f.draft.completeRead(6, browseRows(), {}, {});
        QVERIFY(!f.draft.loading());
        QCOMPARE(f.draft.emptyCandidateText(), u"No staged tracks on this iPod."_s);
        QVERIFY(!f.draft.emptyOrderText().contains(u"from the right"_s));
        f.draft.setSearch(u"not present"_s);
        QCOMPARE(f.draft.emptyCandidateText(), u"No staged tracks on this iPod."_s);
    }
    void unavailableInventoryHasExplicitRecoveryWithoutAReadLoop() {
        Draft f;
        f.begin();
        f.draft.setName(u"Keep my draft"_s);
        const auto entries = f.draft.entryIds();
        f.draft.refreshStaging(u"/device/one"_s);
        f.draft.completeRead(4, {}, u"io.github.alexindigo.IPut.Error.NotReady"_s, {});
        f.draft.completeRead(5, browseRows(), {}, {});
        QVERIFY(!f.draft.loading());
        QVERIFY(f.draft.canRetry());
        QVERIFY(f.draft.error().contains(u"Retry"_s));
        QCOMPARE(f.request, quint64(5));
        f.draft.retry();
        QCOMPARE(f.request, quint64(7));
        QVERIFY(f.draft.loading() && !f.draft.canRetry());
        f.draft.retry(); // An explicit second click cannot duplicate active reads.
        QCOMPARE(f.request, quint64(7));
        f.draft.completeRead(6, {}, u"io.github.alexindigo.IPut.Error.NotReady"_s, {});
        f.draft.completeRead(7, {}, u"io.github.alexindigo.IPut.Error.NotReady"_s, {});
        QVERIFY(!f.draft.loading() && f.draft.canRetry());
        QCOMPARE(f.request, quint64(7)); // Completing NotReady never schedules another read.
        QCOMPARE(f.draft.name(), u"Keep my draft"_s);
        QCOMPARE(f.draft.entryIds(), entries);
        f.draft.refreshStaging(u"/device/other"_s);
        QCOMPARE(f.request, quint64(7));
        f.draft.refreshStaging(u"/device/one"_s); // A real readiness event still resumes.
        QCOMPARE(f.request, quint64(9));
        f.draft.completeRead(8,
                             browseRows({QVariantMap{{u"id"_s, u"Music/a.mp3"_s},
                                                     {u"kind"_s, u"song"_s},
                                                     {u"title"_s, u"Available again"_s}}}),
                             {}, {});
        f.draft.completeRead(9, browseRows(), {}, {});
        QVERIFY(!f.draft.loading() && !f.draft.canRetry());
        QVERIFY(f.draft.error().isEmpty() && f.draft.editable());
        QCOMPARE(f.draft.candidates().size(), 1);
        QCOMPARE(f.draft.name(), u"Keep my draft"_s);
        QCOMPARE(f.draft.entryIds(), entries);
    }
    void unavailableInventoryRetryCannotCrossAGeneration() {
        Draft f;
        f.begin();
        f.draft.setName(u"Retained after restart"_s);
        const auto entries = f.draft.entryIds();
        f.draft.refreshStaging(u"/device/one"_s);
        f.draft.completeRead(4, {}, u"io.github.alexindigo.IPut.Error.NotReady"_s, {});
        f.draft.completeRead(5, browseRows(), {}, {});
        QVERIFY(f.draft.canRetry());
        f.draft.revalidate(u"/device/one"_s, 5, true, false);
        QVERIFY(!f.draft.canRetry());
        f.draft.retry();
        f.draft.refreshStaging(u"/device/one"_s);
        QCOMPARE(f.request, quint64(5));
        f.draft.completeRead(4, browseRows(), {}, {});
        QVERIFY(!f.draft.canSave() && !f.draft.editable());
        QCOMPARE(f.draft.name(), u"Retained after restart"_s);
        QCOMPARE(f.draft.entryIds(), entries);
    }
    void candidateRefreshReplacesInventoryButNeverTheDocument() {
        Draft f;
        f.begin();
        const auto entries = f.draft.entryIds();
        f.draft.setName(u"My unsaved name"_s);
        f.draft.toggleCandidate(u"Music/a.mp3"_s);
        f.draft.refreshStaging(u"/device/one"_s);
        f.draft.completeRead(4,
                             browseRows({QVariantMap{{u"id"_s, u"Music/a.mp3"_s},
                                                     {u"kind"_s, u"song"_s},
                                                     {u"title"_s, u"New title"_s}}}),
                             {}, {});
        f.draft.completeRead(5, browseRows(), {}, {});
        QCOMPARE(f.draft.candidates().size(), 1);
        QCOMPARE(f.draft.selectedCount(), 1);
        QCOMPARE(f.draft.name(), u"My unsaved name"_s);
        QCOMPARE(f.draft.entryIds(), entries);
        QVERIFY(f.draft.dirty());
        f.draft.setSearch(u"not present"_s);
        QCOMPARE(f.draft.emptyCandidateText(), u"No matching tracks."_s);
        f.draft.refreshStaging(u"/device/one"_s);
        f.draft.completeRead(6, browseRows(), {}, {});
        f.draft.completeRead(7, browseRows(), {}, {});
        QCOMPARE(f.draft.selectedCount(), 0);
        QCOMPARE(f.draft.entryIds(), entries);
        QCOMPARE(f.draft.entries().first().toMap().value(u"available"_s), false);
    }
    void inventoryFailureCanRetryWithoutDiscardingEdits() {
        Draft f;
        f.begin();
        const auto entries = f.draft.entryIds();
        f.draft.setName(u"Keep these edits"_s);
        f.draft.refreshStaging(u"/device/one"_s);
        f.draft.completeRead(4, {}, u"Failed"_s, u"Tracks are temporarily unreadable."_s);
        f.draft.completeRead(5, browseRows(), {}, {});
        QVERIFY(f.draft.canRetry());
        f.draft.retry();
        f.draft.completeRead(6, browseRows(), {}, {});
        f.draft.completeRead(7, browseRows(), {}, {});
        QVERIFY(f.draft.error().isEmpty());
        QCOMPARE(f.draft.name(), u"Keep these edits"_s);
        QCOMPARE(f.draft.entryIds(), entries);
        QVERIFY(f.draft.dirty());
    }
    void orderedOccurrencesAndUnavailableEntries() {
        Draft f;
        f.begin();
        QVERIFY(f.draft.active() && !f.draft.loading() && !f.draft.dirty());
        QCOMPARE(f.draft.entries().size(), 3);
        QCOMPARE(f.draft.entries().at(1).toMap().value(u"available"_s), false);
        f.draft.removeEntry(2);
        f.draft.moveEntry(1, 0);
        QCOMPARE(f.draft.entryIds(), (QStringList{u"missing:1"_s, u"Music/a.mp3"_s}));
        f.draft.moveEntry(-1, 0);
        f.draft.removeEntry(10);
        QCOMPARE(f.draft.entries().size(), 2);
        QVERIFY(f.draft.dirty());
    }
    void searchSelectionAndRepeats() {
        Draft f;
        f.begin();
        QSignalSpy entries(&f.draft, &PlaylistDraft::entriesChanged);
        f.draft.setSearch(u"青空"_s);
        QCOMPARE(f.draft.candidates().size(), 1);
        f.draft.toggleCandidate(u"Music/b.mp3"_s);
        f.draft.setSearch(u"Music/a"_s);
        QCOMPARE(f.draft.candidates().size(), 1);
        f.draft.toggleCandidate(u"Music/a.mp3"_s);
        QCOMPARE(f.draft.selectedCount(), 2);
        QCOMPARE(entries.size(),
                 0); // Searching/selecting never resets the independently scrolled order.
        f.draft.addSelected();
        QCOMPARE(entries.size(), 1);
        QCOMPARE(f.draft.entryIds().last(), u"Music/b.mp3"_s);
        QCOMPARE(f.draft.entryIds().count(u"Music/a.mp3"_s), 3);
        QCOMPARE(f.draft.selectedCount(), 0);
        f.draft.toggleCandidate(u"missing:1"_s);
        QCOMPARE(f.draft.selectedCount(), 0);
        f.draft.setSearch(u"ДОРОГА"_s);
        QCOMPARE(f.draft.candidates().size(), 1);
        f.draft.toggleCandidate(u"Music/a.mp3"_s);
        f.draft.toggleCandidate(u"Music/a.mp3"_s);
        QCOMPARE(f.draft.selectedCount(), 0);
    }
    void saveIsExplicitAndRetainsConflict() {
        Draft f;
        f.begin();
        QVERIFY(!f.draft.canSave());
        f.draft.setName(u"On the way home"_s);
        QVERIFY(f.draft.destination().endsWith(u"/Playlists/On the way home.m3u8"_s));
        QVERIFY(f.saved.isEmpty());
        f.draft.save();
        QVERIFY(f.draft.saving() && !f.draft.editable());
        QCOMPARE(f.saved.value(u"device"_s), u"/device/one"_s);
        QCOMPARE(f.saved.value(u"revision"_s), u"r1"_s);
        f.draft.requestDismiss();
        QVERIFY(f.draft.active());
        f.draft.completeSave(4, {.state = u"failed"_s, .message = u"The file changed."_s});
        QVERIFY(f.draft.active() && f.draft.dirty());
        QCOMPARE(f.draft.error(), u"The file changed."_s);
        f.draft.save();
        f.draft.completeSave(5, {.state = u"done"_s});
        QVERIFY(!f.draft.active());
    }
    void emptyCreationAndBusyState() {
        Draft f;
        f.begin({});
        QVERIFY(!f.draft.canSave());
        f.draft.setName(u"Empty list"_s);
        QVERIFY(f.draft.canSave());
        f.draft.revalidate(u"/device/one"_s, 4, true, true);
        QVERIFY(!f.draft.canSave());
        f.draft.setName(u"Ignored"_s);
        QCOMPARE(f.draft.name(), u"Empty list"_s);
        f.draft.revalidate(u"/device/one"_s, 4, true, false);
        f.draft.save();
        QCOMPARE(f.saved.value(u"entries"_s).toStringList(), QStringList{});
        QCOMPARE(f.saved.value(u"id"_s).toString(), QString{});
    }
    void addToExistingUsesWholeDocument() {
        Draft f;
        f.begin({}, u"Music/b.mp3"_s);
        QVERIFY(f.draft.picking());
        f.draft.completeRead(
            3,
            browseRows(QVariantList{QVariantMap{{u"id"_s, u"Playlists/Drive.m3u8"_s},
                                                {u"title"_s, u"Drive"_s},
                                                {u"kind"_s, u"playlist"_s}}}),
            {}, {});
        f.draft.choosePlaylist(u"foreign"_s);
        QVERIFY(f.draft.picking());
        f.draft.choosePlaylist(u"Playlists/Drive.m3u8"_s);
        QVERIFY(f.draft.loading());
        f.document(4);
        QCOMPARE(f.draft.entryIds(), (QStringList{u"Music/a.mp3"_s, u"missing:1"_s,
                                                  u"Music/a.mp3"_s, u"Music/b.mp3"_s}));
        QVERIFY(f.draft.canSave());
    }
    void addToNewAndGuardClose() {
        Draft f;
        f.begin({}, u"Music/b.mp3"_s);
        f.draft.completeRead(3, browseRows(), {}, {});
        f.draft.choosePlaylist({});
        QCOMPARE(f.draft.entryIds(), QStringList{u"Music/b.mp3"_s});
        QSignalSpy close(&f.draft, &PlaylistDraft::closeApproved);
        QVERIFY(!f.draft.requestClose());
        QVERIFY(f.draft.confirmDiscard());
        f.draft.keepEditing();
        QVERIFY(!f.draft.confirmDiscard());
        QCOMPARE(f.draft.entries().size(), 1);
        f.draft.requestClose();
        f.draft.discard();
        QCOMPARE(close.size(), 1);
        QVERIFY(f.draft.requestClose());
    }
    void staleResultsNeverRetarget() {
        Draft f;
        f.begin();
        f.draft.setName(u"Keep me"_s);
        f.draft.revalidate(u"/device/two"_s, 4, true, false);
        f.draft.completeRead(3, QVariantMap{}, {}, {});
        f.draft.save();
        QVERIFY(f.saved.isEmpty());
        QVERIFY(f.draft.active() && f.draft.dirty() && !f.draft.canSave());
        QCOMPARE(f.draft.name(), u"Keep me"_s);
        QVERIFY(!f.draft.error().isEmpty());
        f.draft.begin(u"/device/two"_s, 5, u"Other"_s, u"/other"_s);
        QCOMPARE(f.draft.name(), u"Keep me"_s);
        f.draft.discard();
        f.begin();
        QVERIFY(f.draft.editable());
        f.draft.revalidate(u"/device/one"_s, 5, true, false);
        QVERIFY(!f.draft.editable());
    }
    void unreadPlaylistNeverLooksEmptyOrSaves() {
        Draft f;
        f.draft.begin(u"/device/one"_s, 4, u"Athena"_s, u"/staging/Athena"_s,
                      u"Playlists/Drive.m3u8"_s);
        const auto unread = [&f] {
            f.draft.setName(u"Overwrite"_s);
            f.draft.save();
            return f.saved.isEmpty() && !f.draft.canSave() &&
                   f.draft.orderTitle() == u"Playlist"_s &&
                   f.draft.emptyOrderText() == u"Playlist contents are not loaded."_s;
        };
        QVERIFY(unread());
        f.draft.completeRead(1, browseRows(), {}, {});
        f.draft.completeRead(2, browseRows(), {}, {});
        QVERIFY(f.draft.loading() && unread());
        f.draft.completeRead(3, {}, u"NotFound"_s, u"The playlist is gone."_s);
        QVERIFY(!f.draft.loading() && unread());
        f.draft.retry();
        f.draft.completeRead(4, browseRows(), {}, {});
        f.draft.completeRead(5, browseRows(), {}, {});
        f.document(6);
        QCOMPARE(f.draft.orderTitle(), u"Playlist   3 tracks"_s);
        f.draft.discard();
        f.begin({});
        QCOMPARE(f.draft.orderTitle(), u"Playlist   0 tracks"_s);
    }
    void readErrorCanRetryWithoutDroppingDraft() {
        Draft f;
        f.draft.begin(u"/device/one"_s, 4, u"Athena"_s, u"/staging/Athena"_s,
                      u"Playlists/Drive.m3u8"_s);
        f.draft.completeRead(1, browseRows(), {}, {});
        f.draft.completeRead(2, browseRows(), {}, {});
        f.draft.completeRead(3, {}, u"Failed"_s, u"Could not read playlist."_s);
        QCOMPARE(f.draft.error(), u"Could not read playlist."_s);
        QVERIFY(f.draft.active() && !f.draft.canSave());
        f.draft.retry();
        QVERIFY(f.draft.loading());
        f.draft.completeRead(4, browseRows(), {}, {});
        f.draft.completeRead(5, browseRows(), {}, {});
        f.document(6);
        QCOMPARE(f.draft.entries().size(), 3);
        QVERIFY(f.draft.error().isEmpty());
        f.draft.requestDismiss();
        QVERIFY(!f.draft.active());
    }
    void transportErrorsAreNotShownAndUnknownSaveCannotBeRepeated() {
        Draft f;
        f.begin();
        f.draft.setName(u"New name"_s);
        f.draft.save();
        f.draft.completeSave(4, {.state = u"failed"_s,
                                 .errorCode = u"org.freedesktop.DBus.Error.ServiceUnknown"_s,
                                 .message = u"raw private bus diagnostic"_s});
        QVERIFY(!f.draft.error().contains(u"raw private"_s));
        f.draft.save();
        const auto entries = f.draft.entryIds();
        f.draft.completeSave(5, {.state = u"finished-unknown"_s});
        QVERIFY(f.draft.error().contains(u"unknown"_s));
        QVERIFY(f.draft.active() && !f.draft.canSave());
        QCOMPARE(f.draft.entryIds(), entries);
        f.draft.save();
        QCOMPARE(f.request, quint64(5));
    }
};
QTEST_GUILESS_MAIN(PlaylistDraftTest)
#include "tst_playlist_draft.moc"
