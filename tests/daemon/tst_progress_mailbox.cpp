// SPDX-License-Identifier: GPL-3.0-or-later
#include "progress-mailbox.h"

#include <QtTest>
#include <chrono>
#include <semaphore>

using namespace iput::daemon;
using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

class ProgressMailboxTest : public QObject {
    Q_OBJECT

private slots:
    void keepsOnePendingDelivery() {
        QList<uint> delivered;
        ProgressMailbox mailbox([&](const auto &progress) { delivered.append(progress.done); });
        int scheduled = 0;
        for (uint i = 1; i <= 10000; ++i)
            scheduled += mailbox.submit({.done = i});
        QCOMPARE(scheduled, 1);
        QVERIFY(delivered.isEmpty());
        mailbox.deliver();
        mailbox.deliver();
        QCOMPARE(delivered, (QList<uint>{10000}));
        QVERIFY(mailbox.submit({.done = 10001}));
        mailbox.deliver();
        QCOMPARE(delivered, (QList<uint>{10000, 10001}));
    }

    void preservesCopyStateObservationsAndPublication() {
        QList<Progress> delivered;
        ProgressMailbox mailbox([&](const auto &progress) { delivered.append(progress); });
        Progress progress{.total = 2, .observedProperties = {{u"FreeBytes"_s, 54u}}};
        applyCopyProgress(progress, u"first"_s, CopyEvent::Copying, {{u"id"_s, u"first"_s}},
                          u"First"_s);
        QVERIFY(mailbox.submit(progress));
        progress.observedProperties.clear();
        applyCopyProgress(progress, u"first"_s, CopyEvent::Added, {{u"id"_s, u"first"_s}},
                          u"First"_s);
        QVERIFY(!mailbox.submit(progress));
        applyCopyProgress(progress, u"second"_s, CopyEvent::Copying, {{u"id"_s, u"second"_s}},
                          u"Second"_s);
        QVERIFY(!mailbox.submit(progress));
        QVERIFY(!mailbox.submit({.syncPublication = true}));
        mailbox.deliver();
        QCOMPARE(delivered.size(), 1);
        const auto &last = delivered.first();
        QCOMPARE(last.done, 1u);
        QCOMPARE(last.current, u"Second"_s);
        QCOMPARE(last.observedProperties.value(u"FreeBytes"_s).toUInt(), 54u);
        QVERIFY(last.syncPublication);
        QVERIFY(last.copies);
        QCOMPARE(last.copies->copying, u"second"_s);
        QCOMPARE(last.copies->added, (QSet<QString>{u"first"_s}));
        QCOMPARE(last.copies->rows.size(), 2);
        QVERIFY(mailbox.submit({.done = 2}));
        mailbox.deliver();
        QVERIFY(!delivered.last().syncPublication);
        QVERIFY(delivered.last().observedProperties.isEmpty());
        QCOMPARE(delivered.last().copies->rows.size(), 2);
    }

    void workerDeliversLastProgressBeforeTerminal() {
        QObject consumer;
        std::binary_semaphore produced{0};
        QStringList order;
        Worker worker;
        worker.submit(
            &consumer,
            [&](const auto &, const Report &report) {
                for (uint i = 1; i <= 10000; ++i)
                    report({.done = i});
                produced.release();
                return WorkResult{.result = {u"Cancelled"_s, u"terminal"_s}};
            },
            [&](const WorkResult &out) {
                order.append(out.result.code + u":"_s + out.result.message);
            },
            std::make_shared<std::atomic_bool>(false),
            [&](const Progress &progress) {
                order.append(u"progress:"_s + QString::number(progress.done));
            });
        QVERIFY(produced.try_acquire_for(5s));
        QVERIFY(order.isEmpty());
        QTRY_COMPARE(order.size(), 2);
        QCOMPARE(order, (QStringList{u"progress:10000"_s, u"Cancelled:terminal"_s}));
    }
};

QTEST_GUILESS_MAIN(ProgressMailboxTest)
#include "tst_progress_mailbox.moc"
