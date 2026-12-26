// SPDX-License-Identifier: GPL-3.0-or-later
#include "first-sync.h"
#include "presentation.h"
#include "work.h"

#include <QtTest>
#include <limits>

using namespace iput::daemon;
using namespace iput::core;
using namespace Qt::StringLiterals;

class FirstSyncTest : public QObject {
    Q_OBJECT
private slots:
    void firstImportRules() {
        using A = FirstImportAction;
        QCOMPARE(firstImportAction(false, false, false, 10), A::Setup);
        QCOMPARE(firstImportAction(false, true, true, 10), A::Setup);
        QCOMPARE(firstImportAction(true, false, false, 10), A::Ask);
        QCOMPARE(firstImportAction(true, true, false, 10), A::Continue);
        QCOMPARE(firstImportAction(true, false, true, 10), A::Continue);
        QCOMPARE(firstImportAction(true, true, true, 10), A::Continue);
        QCOMPARE(firstImportAction(true, false, false, 0), A::Continue);
        QVERIFY(!firstImportStarted({}, false, false));
        QVERIFY(!firstImportStarted({}, false, true));
        QVERIFY(firstImportStarted({}, true, true));
        QVERIFY(!firstImportStarted({}, true, false));
        QVERIFY(firstImportStarted({{u"FirstImportStarted"_s, true}}, false, false));
        QVERIFY(!firstImportStarted({{u"FirstImportStarted"_s, false}}, true, true));
    }

    void confirmsImportConsentEveryTime() {
        const QTemporaryDir temp;
        const auto path = temp.filePath(u"device.json"_s);
        bool failFlush = true;
        int flushes = 0;
        const auto flush = [&](const QString &) -> Result {
            ++flushes;
            return failFlush ? Result{u"Failed"_s, u"Injected flush failure"_s} : Result{};
        };
        Settings first(path, SettingsFile::DeviceState, flush);
        first.value = {{u"Serial"_s, u"kept"_s}};
        QCOMPARE(confirmFirstImport(first).message, u"Injected flush failure"_s);
        Settings later(path, SettingsFile::DeviceState, flush);
        QVERIFY(later.load().ok());
        QVERIFY(firstImportStarted(later.value, true, false)); // Set, but never confirmed.
        QVERIFY(!confirmFirstImport(later).ok());
        QCOMPARE(flushes, 2);
        failFlush = false;
        QVERIFY(confirmFirstImport(later).ok());
        QCOMPARE(flushes, 3);
        QCOMPARE(later.value.value(u"Serial"_s).toString(), u"kept"_s);
    }

    void firstImportEstimates() {
        const auto estimate = estimateFirstImport(1020, 12'600'000'000, 13'020'000'000);
        QCOMPARE(estimate.importSeconds, 900u);
        // 0.42 GB from the iPod, and 51.66 GB of work on a disk that is taken for a slow one.
        QCOMPARE(estimate.backupSeconds, 547u);
        const auto slow = estimateFirstImport(1020, 12'600'000'000, 13'020'000'000, {7'000'000});
        QCOMPARE(slow.importSeconds, 1800u);
        QCOMPARE(slow.backupSeconds, 577u);
        const auto fast = estimateFirstImport(1020, 12'600'000'000, 13'020'000'000,
                                              {.diskBytesPerSecond = 1'000'000'000});
        QCOMPARE(fast.importSeconds, 900u);
        QCOMPARE(fast.backupSeconds, 82u);
        // A backup that follows is always mentioned, whatever the iPod reports as used.
        QCOMPARE(estimateFirstImport(1, 5000, 5000).backupSeconds, 1u);
        QCOMPARE(estimateFirstImport(1, 5000, 0).backupSeconds, 1u);
        // Copied and checked, then checked twice as a whole.
        QCOMPARE(firstBackupWork(10, 4), (BackupWork{6, 6 + 2 * 4 + 10 + 10}));
        QCOMPARE(firstBackupWork(4, 10), (BackupWork{0, 2 * 4 + 4 + 4}));
        for (const auto policy : {BackupPolicy::Off, BackupPolicy::Sync})
            QCOMPARE(
                estimateFirstImport(1020, 12'600'000'000, 13'020'000'000, {}, policy).backupSeconds,
                0u);
        QCOMPARE(estimateFirstImport(0, 1000, 2000).importSeconds, 0u);
        QCOMPARE(estimateFirstImport(0, 1000, 2000).backupSeconds, 0u);
        QVERIFY(presentFirstImport({}, u"Empty iPod"_s, true).isEmpty());
        QCOMPARE(estimateFirstImport(1, std::numeric_limits<quint64>::max(), 0).importSeconds,
                 std::numeric_limits<uint>::max());
        QCOMPARE(estimateFirstImport(1, 140, 140, {-1}).importSeconds, 1u);
        const auto fields = presentFirstImport(estimate, u"Gift iPod"_s, true);
        QCOMPARE(fields.value("tracks").toULongLong(), 1020ULL);
        QCOMPARE(fields.value("bytes").toULongLong(), 12'600'000'000ULL);
        QCOMPARE(fields.value("summary").toString(),
                 u"1,020 songs and videos (12.6 GB). About 15 min."_s);
        QCOMPARE(fields.value("backup").toString(), u"Then a backup. About 9 min more."_s);
        const auto one = presentFirstImport(estimateFirstImport(1, 14'000'000, 15'000'000),
                                            u"Gift iPod"_s, true);
        QCOMPARE(one.value("summary").toString(), u"1 song or video (14 MB). Less than 1 min."_s);
        QCOMPARE(one.value("backup").toString(), u"Then a backup. Less than 1 min more."_s);
        const auto off = presentFirstImport(estimate, u"Gift iPod"_s, false);
        QVERIFY(off.value("backup").toString().isEmpty());
        QCOMPARE(off.value("backupSeconds").toUInt(), 0u);
    }

    void estimatesDefaultsAndMeasuredRates() {
        const SyncPlan plan{.adds = {u"new"_s},
                            .updates = {{u"updated"_s, 1}},
                            .removes = {2, 3},
                            .problems = {{SyncProblemKind::NeedsConversion, u"convert"_s}}};
        const StagingSnapshot staging{{u"new"_s, {.sizeBytes = 500'000'000}},
                                      {u"updated"_s, {.sizeBytes = 100'000'000}},
                                      {u"convert"_s, {.durationMs = 60'000}}};
        QStringList items;
        const auto defaults = estimateFirstSync(14'600'000'000, 0, plan, staging, {},
                                                [&](uint done, uint total, const QString &item) {
                                                    QCOMPARE(total, 3u);
                                                    QCOMPARE(done, uint(items.size()));
                                                    if (!item.isEmpty())
                                                        items.append(item);
                                                });
        QCOMPARE(items, (QStringList{u"new"_s, u"updated"_s, u"convert"_s}));
        QCOMPARE(defaults.backupBytes, 14'600'000'000ULL);
        QCOMPARE(defaults.backupSeconds, 1481u);
        QCOMPARE(defaults.syncBytes, 600'000'000ULL);
        QCOMPARE(defaults.syncSeconds, 120u);
        QCOMPARE(defaults.removesOrReplaces, 3u);
        const auto measured =
            estimateFirstSync(14'600'000'000, 0, plan, staging, {7'300'000, 20'000'000, 0.5});
        QCOMPARE(measured.backupSeconds, 2438u);
        const auto imported = estimateFirstSync(14'600'000'000, 14'180'000'000, plan, staging);
        QCOMPARE(imported.backupSeconds, 610u);
        QCOMPARE(imported.backupBytes, 14'600'000'000ULL);
        QCOMPARE(measured.syncSeconds, 60u);
        QCOMPARE(measuredRate(600, std::chrono::milliseconds(1500)), 400.0);
        // Half of the iPod's bytes are read, or only disk work is left.
        QCOMPARE(backupSeconds({7'300'000'000, 0}, defaults.rates), 522u);
        QCOMPARE(backupSeconds({0, 1'000'000'000}, defaults.rates), 10u);
        QCOMPARE(backupSeconds({0, 1'000'000'000}, {.diskBytesPerSecond = 50'000'000}), 20u);
        QCOMPARE(backupSeconds({}, {}), 0u);
        QCOMPARE(loadFirstSyncRates({{u"DiskBytesPerSecond"_s, 5e8}}).diskBytesPerSecond, 5e8);
    }

    void measuresTheDiskAlone() {
        using namespace std::chrono_literals;
        constexpr quint64 mb = 1'000'000;
        const auto at = [](const QString &phase, quint64 disk, quint64 device) {
            return BackupProgress{.phase = phase, .diskBytes = disk, .left = BackupWork{device, 0}};
        };
        DiskRateMeter meter;
        meter.observe(at(u"copy"_s, 0, 900), 0s);
        meter.observe(at(u"copy"_s, 20 * mb, 900), 1s);
        QCOMPARE(meter.bytesPerSecond(), 0.0); // Too little to tell.
        meter.observe(at(u"copy"_s, 60 * mb, 900), 2s);
        QCOMPARE(meter.bytesPerSecond(), 30.0 * mb);
        meter.observe(at(u"copy"_s, 61 * mb, 100), 100s); // Mostly waiting for the iPod.
        meter.observe(at(u"copy"_s, 61 * mb, 100), 200s); // Or for something else.
        meter.observe({.phase = u"list"_s}, 300s);
        meter.observe(at(u"verify"_s, 5 * mb, 0), 400s); // A new phase counts from here.
        QCOMPARE(meter.bytesPerSecond(), 30.0 * mb);
        meter.observe(at(u"verify"_s, 65 * mb, 0), 401s);
        QCOMPARE(meter.bytesPerSecond(), 40.0 * mb);
    }

    // A first backup is checked once more when it is finished; that is part of what is left.
    void backupJobKnowsWhatIsLeft() {
        using namespace std::chrono_literals;
        const auto left = [](const Progress &p) { return p.backupLeft.value_or(BackupWork{9, 9}); };
        BackupJobMonitor monitor;
        monitor.expectFinalCheck(true);
        QVERIFY(!monitor.progress({.phase = u"inspect-source"_s}, 0s).backupLeft);
        QCOMPARE(left(monitor.progress(
                     {.phase = u"copy"_s, .bytesTotal = 100, .left = BackupWork{60, 200}}, 1s)),
                 (BackupWork{60, 300}));
        QCOMPARE(left(monitor.progress(
                     {.phase = u"verify"_s, .bytesTotal = 100, .left = BackupWork{0, 40}}, 2s)),
                 (BackupWork{0, 140}));
        QCOMPARE(left(monitor.progress({.phase = u"publish"_s, .left = BackupWork{}}, 3s)),
                 (BackupWork{0, 100}));
        monitor.expectFinalCheck(false);
        QCOMPARE(left(monitor.progress(
                     {.phase = u"verify"_s, .bytesTotal = 100, .left = BackupWork{0, 30}}, 4s)),
                 (BackupWork{0, 30}));
    }
    void presentsExactWireShape() {
        QCOMPARE(formatFirstSyncTime(120), u"about 2 min"_s);
        QCOMPARE(formatFirstSyncTime(1043), u"about 17 min"_s);
        QCOMPARE(formatFirstSyncTime(4200), u"about 1 h 10 min"_s);
        QCOMPARE(formatFirstSyncTime(0), u"less than 1 min"_s);
        const auto fields =
            presentFirstSync({.backupSeconds = 1043, .syncSeconds = 120, .removesOrReplaces = 3});
        QCOMPARE(fields.size(), 8);
        QCOMPARE(fields.value("backupBytes").metaType(), QMetaType::fromType<quint64>());
        QCOMPARE(fields.value("syncBytes").metaType(), QMetaType::fromType<quint64>());
        for (auto key : {"backupSeconds", "syncSeconds", "removesOrReplaces"})
            QCOMPARE(fields.value(key).metaType(), QMetaType::fromType<uint>());
        QCOMPARE(fields.value("backupText").toString(),
                 u"Back up first (about 17 min), then sync (about 2 min)."_s);
        QVERIFY(fields.value("syncText").toString().contains(u"about 2 min"));
        QVERIFY(fields.value("warningText").toString().contains(u"3 tracks"));
        QVERIFY(presentFirstSync({}).value("warningText").toString().isEmpty());
        QCOMPARE(firstSyncTitle(u"Blue iPod"_s), u"First sync on Blue iPod"_s);
        QCOMPARE(deviceLcdState(u"ready"_s, true), u"backup"_s);
        QCOMPARE(deviceLcdState(u"ready"_s, false), u"ready"_s);
    }
    void policyAndDecisionKeys() {
        QCOMPARE(backupPolicy({}), BackupPolicy::Connect);
        QCOMPARE(backupPolicy({{u"backupPolicy"_s, u"off"_s}}), BackupPolicy::Off);
        QCOMPARE(backupPolicy({{u"backupPolicy"_s, u"sync"_s}}), BackupPolicy::Sync);
        QVERIFY(!parseBackupPolicy(u"bad"_s).has_value());
        for (auto decision : {FirstSyncDecision::BackupFirst, FirstSyncDecision::SyncNow})
            QCOMPARE(parseFirstSyncDecision(firstSyncDecisionKey(decision)), decision);
        QCOMPARE(parseFirstSyncDecision(u"bad"_s), FirstSyncDecision::None);
    }
};

QTEST_GUILESS_MAIN(FirstSyncTest)
#include "tst_first_sync.moc"
