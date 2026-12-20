// SPDX-License-Identifier: GPL-3.0-or-later
#include "memory-report.h"

#include <QFile>
#include <QtTest>

namespace iput::daemon {

class MemoryReportTest : public QObject {
    Q_OBJECT

private slots:
    void memoryStat();
    void processStatus();
    void unavailableValues();
};

void MemoryReportTest::memoryStat() {
    QFile fixture(QFINDTESTDATA("../fixtures/memory-report/memory.stat"));
    QVERIFY(fixture.open(QIODevice::ReadOnly));
    const auto fields = parseMemoryStat(fixture.readAll());
    const QVariantMap expected{{"anon", 4294967296ULL}, {"file", 1587204096ULL}, {"shmem", 0ULL}};
    QCOMPARE(fields, expected);
}

void MemoryReportTest::processStatus() {
    QFile fixture(QFINDTESTDATA("../fixtures/memory-report/process.status"));
    QVERIFY(fixture.open(QIODevice::ReadOnly));
    const auto fields = parseProcessStatus(fixture.readAll());
    const QVariantMap expected{{"name", QStringLiteral("ffmpeg worker")},
                               {"PPid", 4633ULL},
                               {"VmRSS", 193536ULL * 1024},
                               {"RssAnon", 65536ULL * 1024}};
    QCOMPARE(fields, expected);
}

void MemoryReportTest::unavailableValues() {
    QVERIFY(parseMemoryStat("file -1\nanon 18446744073709551616\nshmem 1 extra\n").isEmpty());
    QVERIFY(
        parseProcessStatus("RssAnon: 42 MB\nVmRSS: 18014398509481984 kB\nPPid: -1\n").isEmpty());
    QVERIFY(parseMemoryStat({}).isEmpty());
    QVERIFY(parseProcessStatus({}).isEmpty());
}

} // namespace iput::daemon

QTEST_APPLESS_MAIN(iput::daemon::MemoryReportTest)
#include "tst_memory_report.moc"
