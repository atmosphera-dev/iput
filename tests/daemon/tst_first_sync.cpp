// SPDX-License-Identifier: GPL-3.0-or-later
#include "first-sync.h"
#include "presentation.h"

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
        QCOMPARE(estimate.backupSeconds, 30u); // Only what the import didn't read.
        const auto slow = estimateFirstImport(1020, 12'600'000'000, 13'020'000'000, {7'000'000});
        QCOMPARE(slow.importSeconds, 1800u);
        QCOMPARE(slow.backupSeconds, 60u);
        // A backup that follows is always mentioned, whatever the iPod reports as used.
        QCOMPARE(estimateFirstImport(1, 5000, 5000).backupSeconds, 1u);
        QCOMPARE(estimateFirstImport(1, 5000, 0).backupSeconds, 1u);
        QCOMPARE(bytesLeftForBackup(10, 4), 6ULL);
        QCOMPARE(bytesLeftForBackup(4, 10), 0ULL);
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
        QCOMPARE(fields.value("backup").toString(), u"Then a backup. About 1 min more."_s);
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
        QCOMPARE(defaults.backupSeconds, 1043u);
        QCOMPARE(defaults.syncBytes, 600'000'000ULL);
        QCOMPARE(defaults.syncSeconds, 120u);
        QCOMPARE(defaults.removesOrReplaces, 3u);
        const auto measured =
            estimateFirstSync(14'600'000'000, 0, plan, staging, {7'300'000, 20'000'000, 0.5});
        QCOMPARE(measured.backupSeconds, 2000u);
        const auto imported = estimateFirstSync(14'600'000'000, 14'180'000'000, plan, staging);
        QCOMPARE(imported.backupSeconds, 30u);
        QCOMPARE(imported.backupBytes, 14'600'000'000ULL);
        QCOMPARE(measured.syncSeconds, 60u);
        QCOMPARE(remainingBackupSeconds(defaults.backupSeconds, 50, 100), 522u);
        QCOMPARE(measuredRate(600, std::chrono::milliseconds(1500)), 400.0);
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
