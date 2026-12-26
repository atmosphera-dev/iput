// SPDX-License-Identifier: GPL-3.0-or-later
#include "connect-timing.h"
#include "job-object.h"
#include "presentation.h"

#include <QMetaEnum>
#include <QtTest>
#include <chrono>
#include <semaphore>

using namespace iput::daemon;
using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

class BackgroundProgressTest : public QObject {
    Q_OBJECT

private slots:
    void timingLogsPayloadOncePerPhase() {
        const auto line = [](const QString &text) {
            QTest::ignoreMessage(QtInfoMsg, QRegularExpression(text + u" duration_ms=[0-9]+$"_s));
        };
        line(u"Connect phase device=test phase=Mount items=0 bytes_read=0"_s);
        line(u"Connect phase device=test phase=ScanStaging items=2 bytes_read=256"_s);
        line(u"Connect phase device=test phase=CheckDevice items=3 bytes_read=0"_s);
        line(u"Connect summary device=test phases=3 bytes_read=256 backup_bytes_read=0"_s);
        ConnectTiming timing(u"test"_s);
        timing.update({.phase = BackgroundPhase::ScanStaging, .bytesRead = 128});
        timing.update({.done = 2, .phase = BackgroundPhase::ScanStaging, .bytesRead = 256});
        timing.update({.done = 3, .phase = BackgroundPhase::CheckDevice});
    }

    void timingForwardsWhatItLogs() {
        const auto line = [](const QString &text) {
            QTest::ignoreMessage(QtInfoMsg, QRegularExpression(text + u" duration_ms=[0-9]+$"_s));
        };
        line(u"Connect phase device=test phase=Mount items=0 bytes_read=0"_s);
        line(u"Connect phase device=test phase=CopyBackup items=4 bytes_read=64"_s);
        line(u"Connect summary device=test phases=2 bytes_read=64 backup_bytes_read=0"_s);
        QList<Progress> seen;
        {
            ConnectTiming timing(u"test"_s);
            const auto report = timing.observe([&](const Progress &p) { seen.append(p); });
            report({.done = 4, .phase = BackgroundPhase::CopyBackup, .bytesRead = 64});
            timing.observe({})({.phase = BackgroundPhase::CopyBackup, .bytesRead = 32});
        }
        QCOMPARE(seen.size(), 1);
        QCOMPARE(seen.first().bytesRead, 64ULL);
    }

    void everyPhaseHasADistinctLabel() {
        const auto phases = QMetaEnum::fromType<BackgroundPhase>();
        QSet<QString> full, shortLabels;
        for (int i = 0; i < phases.keyCount(); ++i) {
            const auto phase = BackgroundPhase(phases.value(i));
            if (phase == BackgroundPhase::None)
                continue;
            const Progress progress{.phase = phase, .folderName = u"Music"_s};
            const auto label = formatBackgroundProgress(progress);
            const auto shortLabel = formatBackgroundProgress(progress, true);
            QVERIFY2(!label.trimmed().isEmpty() && !full.contains(label), phases.key(i));
            QVERIFY2(!shortLabel.trimmed().isEmpty() && !shortLabels.contains(shortLabel),
                     phases.key(i));
            full.insert(label);
            shortLabels.insert(shortLabel);
        }
    }

    void longOperationsPublishInOrder_data() {
        using enum BackgroundPhase;
        QTest::addColumn<QString>("kind");
        QTest::addColumn<QList<BackgroundPhase>>("phases");
        QTest::newRow("prepare") << u"prepare"_s
                                 << QList{Mount,       ReadDevice,  ScanStaging,
                                          CheckDevice, PreparePlan, EstimateFirstSync};
        QTest::newRow("backup") << u"backup"_s
                                << QList{ListBackupFiles,   InspectBackupSource, FindBackupBase,
                                         CompareBackupBase, CopyBackup,          ListBackupFiles,
                                         VerifyBackup,      PublishBackup};
        QTest::newRow("sync") << u"sync"_s
                              << QList{PrepareSync,  CopyDevice,  EditDevice,   PublishDevice,
                                       VerifyDevice, CleanDevice, VerifyDevice, RecordSync};
        QTest::newRow("library") << u"scan"_s
                                 << QList{ListLibraryFiles, ScanLibrary, IndexLibrary,
                                          UpdateLibrary};
        QTest::newRow("stage with conversion")
            << u"stage"_s
            << QList{ScanStaging, StageMedia, ConvertMedia, StageMedia, UpdateStaging};
    }

    void longOperationsPublishInOrder() {
        QFETCH(QString, kind);
        QFETCH(QList<BackgroundPhase>, phases);
        JobObject job(QDBusConnection(u"progress-test"_s), 1, kind, noObject(), [] {}, nullptr);
        job.start();
        std::binary_semaphore produced{0};
        Worker worker;
        QStringList keys, labels;
        QList<uint> totals;
        bool finished = false;
        worker.submit(
            &job,
            [&produced, phases](const auto &, const Report &report) {
                uint item = 0;
                for (const auto phase : phases) {
                    // A fake fast phase completes before the daemon event loop drains updates.
                    report({.done = ++item, .total = item, .phase = phase});
                }
                produced.release();
                return WorkResult{};
            },
            [&](const WorkResult &out) {
                job.finish(out.result);
                finished = true;
            },
            job.cancel,
            [&](const Progress &progress) {
                job.update(progress);
                keys.append(job.property("Phase").toString());
                labels.append(job.property("ProgressText").toString());
                totals.append(job.property("ItemsTotal").toUInt());
            });
        QVERIFY(produced.try_acquire_for(5s));
        QTRY_VERIFY(finished);
        QStringList expected;
        for (const auto phase : phases)
            expected.append(backgroundPhaseKey(phase));
        QCOMPARE(keys, expected);
        for (qsizetype i = 0; i < labels.size(); ++i) {
            QVERIFY(!labels[i].isEmpty());
            if (i)
                QVERIFY(labels[i] != labels[i - 1]);
            QCOMPARE(totals[i], uint(i + 1));
        }
        QCOMPARE(job.property("State").toString(), u"done"_s);
        QVERIFY(job.property("Phase").toString().isEmpty());
    }
};

QTEST_GUILESS_MAIN(BackgroundProgressTest)
#include "tst_background_progress.moc"
