// SPDX-License-Identifier: GPL-3.0-or-later
#include "planner/planner.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <limits>

using namespace iput::core;
using namespace Qt::StringLiterals;

namespace {

StagingItem readyItem(const QByteArray &fingerprint, quint64 bytes = 10) {
    return {fingerprint, bytes, 1000, true, {}};
}

} // namespace

class PlannerTest : public QObject {
    Q_OBJECT

private slots:
    void emptySnapshotsYieldAnEmptyPlan() {
        const SyncPlan plan = planSync({}, {}, {});
        QVERIFY(plan.adds.isEmpty());
        QVERIFY(plan.updates.isEmpty());
        QVERIFY(plan.removes.isEmpty());
        QVERIFY(plan.imports.isEmpty());
        QVERIFY(plan.problems.isEmpty());
        QVERIFY(plan.unchanged.isEmpty());
    }

    void appliesTheFourThreeWayRulesTogether() {
        const QString added = u"Music/Алиса/Лучшее/01 Песня.mp3"_s;
        const QString changed = u"Music/Changed.mp3"_s;
        const QString deleted = u"Music/Deleted.mp3"_s;
        const QString missing = u"Music/Missing.mp3"_s;
        const QString same = u"Music/Same.mp3"_s;
        const LastSyncRecord lastSync{{deleted, {3, "deleted"}},
                                      {same, {5, "same"}},
                                      {missing, {1, "missing"}},
                                      {changed, {4, "old"}}};
        const StagingSnapshot staging{{added, readyItem("new")},
                                      {same, readyItem("same")},
                                      {missing, readyItem("missing")},
                                      {changed, readyItem("edit")}};
        const DeviceSnapshot device{{{9, {u"/device/only9"_s, "device9"}},
                                     {5, {u"/device/same"_s, "device edited"}},
                                     {4, {u"/device/old"_s, "old"}},
                                     {2, {u"/device/only2"_s, "device2"}},
                                     {3, {u"/device/deleted"_s, "deleted"}}},
                                    30};
        const SyncPlan plan = planSync(lastSync, staging, device);
        const QList<QString> adds{missing, added};
        const QList<quint64> removes{3};
        const QList<quint64> imports{2, 9};
        QCOMPARE(plan.adds, adds);
        QCOMPARE(plan.updates.size(), 1);
        QCOMPARE(plan.updates.value(changed), quint64(4));
        QCOMPARE(plan.removes, removes);
        QCOMPARE(plan.imports, imports);
        QCOMPARE(plan.unchanged.size(), 1);
        QCOMPARE(plan.unchanged.value(same), quint64(5));
        QCOMPARE(plan.problems.size(), 1);
        QCOMPARE(plan.problems.first().kind, SyncProblemKind::MissingDeviceTrack);
        QCOMPARE(plan.problems.first().path, missing);
        QCOMPARE(plan.problems.first().dbid, quint64(1));
    }

    void reconvertedVideoUpdatesItsTrackInsteadOfAddingOne() {
        // A new conversion of the same source replaces the staged file at the same path.
        const QString video = u"Music Videos/Artist/Song.m4v"_s;
        const LastSyncRecord lastSync{{video, {7, "padded conversion"}}};
        const StagingSnapshot staging{{video, readyItem("cropped conversion")}};
        const DeviceSnapshot device{
            {{7, {u"/iPod_Control/Music/F01/ABCD.m4v"_s, "padded conversion"}}}, 100};
        const SyncPlan plan = planSync(lastSync, staging, device);
        QVERIFY(plan.adds.isEmpty());
        QVERIFY(plan.removes.isEmpty());
        QVERIFY(plan.imports.isEmpty());
        QCOMPARE(plan.updates.size(), 1);
        QCOMPARE(plan.updates.value(video), quint64(7));
    }

    void matchesUnrecordedCopiesWithoutDroppingDuplicates() {
        const QString a = u"Music/A.mp3"_s;
        const QString b = u"Music/B.mp3"_s;
        const StagingSnapshot staging{{b, readyItem("same")}, {a, readyItem("same")}};
        const DeviceSnapshot device{{{3, {u"/device/b"_s, "same"}},
                                     {2, {u"/device/a"_s, "same"}},
                                     {4, {u"/device/duplicate"_s, "same"}}},
                                    0};
        const SyncPlan plan = planSync({}, staging, device);
        QCOMPARE(plan.unchanged.value(a), quint64(2));
        QCOMPARE(plan.unchanged.value(b), quint64(3));
        QCOMPARE(plan.imports, QList<quint64>{4});
        QVERIFY(plan.adds.isEmpty());
        QVERIFY(plan.problems.isEmpty());
    }

    void onlyUnrecordedStagedFilesCanBeCopiesOfAnUnrecordedTrack() {
        auto unreadable = readyItem({}, 0);
        unreadable.uncertain = true;
        auto blocked = readyItem("blocked", 30);
        blocked.conversionReason = u"Not ready"_s;
        const StagingSnapshot staging{{u"Music/Recorded.mp3"_s, readyItem("a", 10)},
                                      {u"Music/New.mp3"_s, readyItem("b", 20)},
                                      {u"Music/Blocked.mp3"_s, blocked},
                                      {u"Music/Unreadable.mp3"_s, unreadable}};
        const LastSyncRecord lastSync{{u"Music/Recorded.mp3"_s, {1, "a"}}};
        QCOMPARE(unrecordedStagingSizes(staging, lastSync), (QSet<qint64>{20, 30}));
        QVERIFY(unrecordedStagingSizes({}, lastSync).isEmpty());
        QCOMPARE(unrecordedStagingSizes(staging, {}), (QSet<qint64>{10, 20, 30}));
    }

    void keepsBlockedStagingItemsAndReportsMissingFiles() {
        const QString conversion = u"Music/A.mp3"_s;
        const QString missing = u"Music/B.mp3"_s;
        const QString zeroDuration = u"Music/C.mp3"_s;
        const QString restore = u"Music/D.mp3"_s;
        const QString deviceOnly = u"/device/no-file"_s;
        StagingSnapshot staging{{conversion, readyItem("a")},
                                {missing, readyItem("b")},
                                {zeroDuration, readyItem("c")},
                                {restore, readyItem("d")}};
        staging[conversion].conversionReason = u"Not MP3"_s;
        staging[missing].filePresent = false;
        staging[zeroDuration].durationMs = 0;
        const LastSyncRecord lastSync{{missing, {2, "b"}}, {restore, {4, "d"}}};
        const DeviceSnapshot device{{{2, {u"/device/b"_s, "b"}},
                                     {4, {u"/device/d"_s, "d", false}},
                                     {5, {deviceOnly, {}, false}}},
                                    10};
        const SyncPlan plan = planSync(lastSync, staging, device);
        QCOMPARE(plan.problems.size(), 5);
        QCOMPARE(plan.problems[0].kind, SyncProblemKind::NeedsConversion);
        QCOMPARE(plan.problems[0].detail, u"Not MP3"_s);
        QCOMPARE(plan.problems[1].kind, SyncProblemKind::MissingStagingFile);
        QCOMPARE(plan.problems[1].path, missing);
        QCOMPARE(plan.problems[2].kind, SyncProblemKind::NeedsConversion);
        QCOMPARE(plan.problems[2].path, zeroDuration);
        QCOMPARE(plan.problems[3].kind, SyncProblemKind::MissingDeviceFile);
        QCOMPARE(plan.problems[3].dbid, quint64(4));
        QCOMPARE(plan.problems[4].kind, SyncProblemKind::MissingDeviceFile);
        QCOMPARE(plan.problems[4].path, deviceOnly);
        QVERIFY(plan.adds.isEmpty());
        QVERIFY(plan.removes.isEmpty());
        QVERIFY(plan.imports.isEmpty());
        QCOMPARE(plan.updates.size(), 1);
        QCOMPARE(plan.updates.value(restore), quint64(4));
    }

    void checksCopySpaceBeforeRemovalAndCannotOverflow() {
        const QString a = u"Music/A.mp3"_s;
        const QString b = u"Music/B.mp3"_s;
        const QString gone = u"Music/Gone.mp3"_s;
        const auto max = std::numeric_limits<quint64>::max();
        const StagingSnapshot staging{{a, readyItem("a", max)}, {b, readyItem("b", 1)}};
        const LastSyncRecord lastSync{{gone, {9, "gone"}}};
        const DeviceSnapshot device{{{9, {u"/device/big-old-file"_s, "gone"}}}, max};
        const SyncPlan plan = planSync(lastSync, staging, device);
        const QList<QString> adds{a, b};
        QCOMPARE(plan.adds, adds);
        QCOMPARE(plan.removes, QList<quint64>{9});
        QCOMPARE(plan.problems.size(), 1);
        QCOMPARE(plan.problems.first().kind, SyncProblemKind::NotEnoughDeviceSpace);
        QVERIFY(planSync(lastSync, {{a, readyItem("a", max)}}, device).problems.isEmpty());
    }

    void vfatFileLimitAffectsCopiesOnly() {
        constexpr quint64 limit = 4294967295ULL;
        QVERIFY(!exceedsDeviceFileLimit(limit, "vfat"));
        QVERIFY(exceedsDeviceFileLimit(limit + 1, "vfat"));
        QVERIFY(!exceedsDeviceFileLimit(limit + 1, "ext4"));
        const auto large = u"Music Videos/large.m4v"_s;
        const auto update = u"Music Videos/update.m4v"_s;
        const auto regular = u"Music/regular.mp3"_s;
        const StagingSnapshot staging{{large, readyItem("large", limit + 1)},
                                      {update, readyItem("updated", limit + 2)},
                                      {regular, readyItem("regular", 10)}};
        const LastSyncRecord record{{update, {7, "old"}}};
        DeviceSnapshot device{{{7, {u"/device/update"_s, "old"}}}, 3 * limit, "vfat"};
        const auto fat = planSync(record, staging, device);
        QCOMPARE(fat.adds, QList<QString>{regular});
        QVERIFY(fat.updates.isEmpty() && fat.removes.isEmpty());
        QCOMPARE(fat.problems.size(), 2);
        QCOMPARE(fat.problems.at(0).kind, SyncProblemKind::FileTooLarge);
        QCOMPARE(fat.problems.at(0).path, large);
        QCOMPARE(fat.problems.at(1).kind, SyncProblemKind::FileTooLarge);
        QCOMPARE(fat.problems.at(1).path, update);
        device.filesystemType = "ext4";
        const auto ext = planSync(record, staging, device);
        QVERIFY(ext.problems.isEmpty());
        QVERIFY(ext.adds.contains(large));
        QCOMPARE(ext.updates.value(update), 7u);
    }

    void countsDatabaseAndArtworkRewriteReserve() {
        const QTemporaryDir mount;
        QVERIFY(mount.isValid());
        const QDir dir(mount.path());
        QVERIFY(dir.mkpath(u"iPod_Control/iTunes"_s) && dir.mkpath(u"iPod_Control/Artwork"_s));
        for (const auto &[path, size] :
             {std::pair{u"iTunes/iTunesDB"_s, 5}, std::pair{u"Artwork/ArtworkDB"_s, 3},
              std::pair{u"Artwork/F1060_1.ithmb"_s, 7}, std::pair{u"Artwork/not-a-cache"_s, 12},
              std::pair{u"iTunes/Play Counts"_s, 40}}) {
            QFile file(dir.filePath(u"iPod_Control/"_s + path));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(QByteArray(size, 'x')), size);
        }
        QCOMPARE(databaseRewriteBytes(mount.path()), 15u);
        const StagingSnapshot staging{{u"Music/A.mp3"_s, readyItem("new", 80)}};
        DeviceSnapshot device{{}, 94};
        QVERIFY(planSync({}, staging, device).problems.isEmpty());
        device.rewriteBytes = databaseRewriteBytes(mount.path());
        const auto blocked = planSync({}, staging, device);
        QCOMPARE(blocked.problems.size(), 1);
        QCOMPARE(blocked.problems.first().kind, SyncProblemKind::NotEnoughDeviceSpace);
        QCOMPARE(blocked.problems.first().detail,
                 u"Need 95 bytes including database and artwork; 94 bytes available"_s);
        device.freeBytes = 95;
        QVERIFY(planSync({}, staging, device).problems.isEmpty());
    }

    void doesNotRemoveAnAlreadyAbsentDeviceTrack() {
        const LastSyncRecord lastSync{{u"Music/Gone.mp3"_s, {9, "gone"}}};
        const SyncPlan plan = planSync(lastSync, {}, {});
        QVERIFY(plan.removes.isEmpty());
        QVERIFY(plan.problems.isEmpty());
    }

    void protectsObservedUpdatesAsWellAsMissingTracks() {
        const auto parent = u"Music/Artist"_s;
        const auto missing = parent + u"/Missing.mp3"_s;
        const auto changed = parent + u"/Changed.mp3"_s;
        const auto newTrack = parent + u"/New.mp3"_s;
        const auto sibling = u"Music/Artists/Sibling.mp3"_s;
        const LastSyncRecord record{
            {missing, {1, "missing"}}, {changed, {2, "old"}}, {sibling, {3, "sibling"}}};
        const UncertainStagingRegions regions{{parent, u"Unavailable"_s}};
        QVERIFY(isUncertainStagingPath(parent, regions));
        QVERIFY(isUncertainStagingPath(changed, regions));
        QVERIFY(!isUncertainStagingPath(sibling, regions));
        const StagingSnapshot staging{{changed, readyItem("changed")},
                                      {newTrack, readyItem("new")}};
        const DeviceSnapshot device{{{1, {u"/device/missing"_s, "missing"}},
                                     {2, {u"/device/old"_s, "old"}},
                                     {3, {u"/device/sibling"_s, "sibling"}}},
                                    100};
        const auto plan = planSync(record, staging, device, regions);
        QCOMPARE(confirmedStagingRemovals(record, staging, regions), QSet<quint64>{3});
        QCOMPARE(plan.removes, QList<quint64>{3});
        QCOMPARE(plan.adds, QList<QString>{newTrack});
        QVERIFY(plan.updates.isEmpty());
        QCOMPARE(plan.problems.size(), 1);
        const auto problem = plan.problems.first();
        QCOMPARE(problem.path, parent);
        QCOMPARE(problem.detail, u"Unavailable"_s);
        QCOMPARE(problem.protectedTracks, 2);
    }

    void recognizesPublishedUpdateWithoutCommittedRecord() {
        const auto path = u"Music/Song.mp3"_s;
        const LastSyncRecord record{{path, {9, "old"}}};
        const StagingSnapshot staging{{path, readyItem("new")}};
        DeviceSnapshot device{{{9, {u"/device/media"_s, "new"}}}, 100};
        QCOMPARE(planSync(record, staging, device).unchanged.value(path), 9u);
        device.tracks[9].fingerprint = "old";
        QCOMPARE(planSync(record, staging, device).updates.value(path), 9u);
    }
};

QTEST_APPLESS_MAIN(PlannerTest)

#include "tst_planner.moc"
