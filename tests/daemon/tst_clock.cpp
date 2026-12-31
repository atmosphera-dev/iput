// SPDX-License-Identifier: GPL-3.0-or-later
#include "clock.h"
#include "work.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QtTest>
#include <fcntl.h>
#include <future>
#include <sys/stat.h>
#include <unistd.h>

using namespace Qt::StringLiterals;
using namespace iput::core;
using namespace iput::daemon;

class ClockTest : public QObject {
    Q_OBJECT
    void refreshAfterRestart(const Paths &paths, const IpodClockEvidence &evidence,
                             const QVariantMap &expected) {
        DeviceWork restarted(paths, u"1234567890ABCDEF"_s);
        QVERIFY(restarted.m_state.load().ok());
        restarted.m_clockRead = [evidence](const QString &) { return evidence; };
        WorkResult out;
        restarted.refreshClock(out);
        QCOMPARE(out.properties, expected);
    }

    bool writeClockFile(const QString &root, const QString &name, qint64 seconds) {
        const auto path = QDir(root).filePath(u"iPod_Control/"_s + name);
        if (!QDir().mkpath(QFileInfo(path).path()))
            return false;
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write("invented") != 8 || !file.flush())
            return false;
        return file.setFileTime(QDateTime::fromSecsSinceEpoch(seconds, QTimeZone::UTC),
                                QFileDevice::FileModificationTime);
    }

private slots:
    void memoryRoundTrip() {
        const auto now = QDateTime::currentDateTime();
        const IpodClockMemory memory{IpodClockMemory::Origin::Set,
                                     {now.addDays(-2).toSecsSinceEpoch(), now.toSecsSinceEpoch()},
                                     {IpodClockState::Set, now.addDays(-2), now}};
        const auto decoded = clockMemory(clockMemoryJson(memory));
        QCOMPARE(decoded.origin, memory.origin);
        QCOMPARE(decoded.dates, memory.dates);
        QCOMPARE(decoded.reading.setAt, memory.reading.setAt);
        QCOMPARE(clockMemory({}).origin, IpodClockMemory::Origin::None);
        const IpodClockMemory restore{IpodClockMemory::Origin::Restore, {}, {}};
        QCOMPARE(clockMemory(clockMemoryJson(restore)).origin, restore.origin);
    }
    void memoryDatesAreCanonical() {
        const auto memory = clockMemory({{u"dates"_s, QJsonArray{4, 2, 4, u"bad"_s}}});
        QCOMPARE(memory.dates, (QList<qint64>{2, 4}));
    }
    void rawFileDatesRoundTripAsCanonicalSeconds() {
        const auto encoded =
            clockMemoryJson(clockMemory({{u"fileDates"_s, QJsonArray{4, -2, 4, u"bad"_s}}}));
        QCOMPARE(encoded.value(u"fileDates"_s).toArray(), (QJsonArray{-2, 4}));
    }
    void readingRoundTrip_data() {
        QTest::addColumn<IpodClockState>("state");
        QTest::newRow("unknown") << IpodClockState::Unknown;
        QTest::newRow("matches") << IpodClockState::Matches;
        QTest::newRow("different") << IpodClockState::Different;
        QTest::newRow("set") << IpodClockState::Set;
    }
    void readingRoundTrip() {
        QFETCH(IpodClockState, state);
        const auto now = QDateTime::currentDateTime();
        IpodClockMemory memory{IpodClockMemory::Origin::None, {}, {state, now.addDays(-2), now}};
        const auto decoded = clockMemory(clockMemoryJson(memory));
        QCOMPARE(decoded.reading.state, state);
        QCOMPARE(decoded.reading.newest, memory.reading.newest);
        QCOMPARE(decoded.reading.setAt, now);
        QCOMPARE(clockMemory({}).reading.state, IpodClockState::Unknown);
        QCOMPARE(
            clockMemory({{u"reading"_s, QJsonObject{{u"state"_s, u"bad-state"_s}}}}).reading.state,
            IpodClockState::Unknown);
    }
    void presentation_data() {
        QTest::addColumn<IpodClockState>("state");
        QTest::addColumn<QString>("key");
        QTest::addColumn<QString>("text");
        QTest::newRow("unknown") << IpodClockState::Unknown << u"unknown"_s
                                 << u"Set it to this computer's time?"_s;
        QTest::newRow("matches") << IpodClockState::Matches << u"matches"_s
                                 << u"Matches this computer's time"_s;
        QTest::newRow("different") << IpodClockState::Different << u"different"_s
                                   << u"Different from this computer's time"_s;
        QTest::newRow("set") << IpodClockState::Set << u"set"_s << u"Set to this computer's time"_s;
    }
    void presentation() {
        QFETCH(IpodClockState, state);
        QFETCH(QString, key);
        QFETCH(QString, text);
        const QDateTime now(QDate(2026, 12, 31), QTime(3, 20));
        const QDateTime seen(QDate(2000, 1, 30), QTime(2, 7));
        const auto values = clockProperties({state, seen, now}, now);
        QCOMPARE(values.value(u"ClockState"_s).toString(), key);
        QCOMPARE(values.value(u"ClockText"_s).toString(), text);
        const auto stamp = values.value(u"ClockSeenText"_s).toString();
        if (state == IpodClockState::Set) {
            QCOMPARE(stamp, u"Dec 31, 03:20"_s);
        } else if (state == IpodClockState::Unknown) {
            QVERIFY(stamp.isEmpty());
        } else {
            QCOMPARE(stamp, u"Last seen:\nJan 30, 2000, 02:07"_s);
        }
    }
    void helperResults_data() {
        QTest::addColumn<int>("exitCode");
        QTest::addColumn<QString>("message");
        QTest::newRow("success") << 0 << QString{};
        QTest::newRow("arguments") << 2 << u"not allowed"_s;
        QTest::newRow("identity") << 3 << u"not the expected iPod"_s;
        QTest::newRow("refused") << 4 << u"refused"_s;
        QTest::newRow("failed") << 5 << u"could not set"_s;
        QTest::newRow("dismissed") << 126 << u"cancelled"_s;
        QTest::newRow("authorization") << 127 << u"Authorization"_s;
        QTest::newRow("unexpected") << 9 << u"could not set"_s;
    }
    void helperResults() {
        QFETCH(int, exitCode);
        QFETCH(QString, message);
        QTemporaryDir dir;
        const auto program = dir.filePath(u"fake-pkexec"_s);
        const auto args = dir.filePath(u"arguments"_s);
        QFile file(program);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(("#!/bin/sh\nprintf '%s\\n' \"$@\" > '" + args + "'\nexit " +
                    QString::number(exitCode) + "\n")
                       .toUtf8());
        file.close();
        QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const auto result = runClockHelper(program, u"/dev/test-only"_s, u"1234567890ABCDEF"_s);
        QCOMPARE(result.ok(), exitCode == 0);
        QVERIFY2(result.message.contains(message), qPrintable(result.message));
        QFile recorded(args);
        QVERIFY(recorded.open(QIODevice::ReadOnly));
        const auto lines = recorded.readAll().split('\n');
        QCOMPARE(lines.size(), 5);
        QCOMPARE(lines[0], "--disable-internal-agent");
        QVERIFY(lines[1].endsWith("/iput/iput-set-ipod-clock"));
        QVERIFY(lines[1].startsWith('/'));
        QCOMPARE(lines[2], "/dev/test-only");
        QCOMPARE(lines[3], "1234567890ABCDEF");
    }
    void missingHelper() {
        const auto result = runClockHelper(u"/no-such-iput-pkexec"_s, {}, {});
        QVERIFY(!result.ok());
        QVERIFY(result.message.contains(u"pkexec"_s));
    }
    void onlyNewDatesCountAfterRestart_data() {
        QTest::addColumn<QString>("scenario");
        for (const auto *scenario : {"future-set", "old-set", "updated-counts", "future-restore"})
            QTest::newRow(scenario) << QString::fromLatin1(scenario);
    }

    void unchangedWallDatesSurviveZoneChangeAndRestart_data() {
        QTest::addColumn<QTimeZone>("before");
        QTest::addColumn<QTimeZone>("after");
        QTest::newRow("utc-to-east")
            << QTimeZone(QTimeZone::UTC) << QTimeZone::fromSecondsAheadOfUtc(3600);
        QTest::newRow("utc-to-los-angeles")
            << QTimeZone(QTimeZone::UTC) << QTimeZone("America/Los_Angeles");
        QTest::newRow("utc-to-tokyo") << QTimeZone(QTimeZone::UTC) << QTimeZone("Asia/Tokyo");
        QTest::newRow("summer-time")
            << QTimeZone::fromSecondsAheadOfUtc(-28800) << QTimeZone::fromSecondsAheadOfUtc(-25200);
    }

    void unchangedWallDatesSurviveZoneChangeAndRestart() {
        QFETCH(QTimeZone, before);
        QFETCH(QTimeZone, after);
        QTemporaryDir dir;
        const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s),
                          dir.filePath(u"cache"_s), dir.filePath(u"staging"_s)};
        const auto program = dir.filePath(u"fake-pkexec"_s);
        QFile file(program);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("#!/bin/sh\nexit 0\n");
        file.close();
        QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const auto now = QDateTime::currentDateTime();
        const auto wall = QDateTime(QDate(2000, 1, 30), QTime(2, 7), QTimeZone::UTC);
        const auto initial = fatClockTime(wall.toSecsSinceEpoch(), {0, before});
        const IpodClockEvidence evidence{now.addDays(-1), {initial}, {}};
        const auto read = observeIpodClock(evidence, now);
        QCOMPARE(read.reading.state, IpodClockState::Different);
        const auto saved = clockMemory(clockMemoryJson(read));
        QVariantMap expected;
        {
            DeviceWork work(paths, u"1234567890ABCDEF"_s, {}, {}, {}, program);
            QVERIFY(work.m_state.load().ok());
            work.m_mountCheck = [](const DeviceRequest &) { return Result{}; };
            work.m_identity.guid = work.m_identity.fireWireGuid = u"1234567890ABCDEF"_s;
            work.m_clockRead = [evidence](const QString &) { return evidence; };
            WorkResult out;
            std::atomic_bool cancel{false};
            QVERIFY(work.setClock({Operation::SetClock}, out, cancel).ok());
            expected = out.properties;
            QCOMPARE(expected.value(u"ClockState"_s).toString(), u"set"_s);
        }
        const IpodClockEvidence reconnected{
            evidence.database, {fatClockTime(wall.toSecsSinceEpoch(), {0, after})}, {}};
        refreshAfterRestart(paths, reconnected, expected);
        // Disappearing evidence preserves the written wall time, even after JSON round-trip.
        const auto retained = observeIpodClock({now, {}, {}}, now, saved);
        QCOMPARE(clockProperties(retained.reading, now).value(u"ClockSeenText"_s).toString(),
                 u"Last seen:\nJan 30, 2000, 02:07"_s);
    }

    void onlyNewDatesCountAfterRestart() {
        QFETCH(QString, scenario);
        QTemporaryDir dir;
        const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s),
                          dir.filePath(u"cache"_s), dir.filePath(u"staging"_s)};
        const auto program = dir.filePath(u"fake-pkexec"_s);
        QFile file(program);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("#!/bin/sh\nexit 0\n");
        file.close();
        QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const auto now = QDateTime::currentDateTime();
        const QDateTime future(QDate(2030, 6, 1), QTime(12, 0));
        const QDateTime old(QDate(2000, 1, 1), QTime(12, 0));
        const bool futureClock = scenario.startsWith(u"future");
        IpodClockEvidence evidence{now.addDays(-1),
                                   {futureClock ? future.addDays(1) : old.addDays(1)},
                                   {futureClock ? future : old}};
        QVariantMap initial;
        {
            DeviceWork work(paths, u"1234567890ABCDEF"_s, {}, {}, {}, program);
            QVERIFY(work.m_state.load().ok());
            work.m_mountCheck = [](const DeviceRequest &) { return Result{}; };
            work.m_identity.guid = work.m_identity.fireWireGuid = u"1234567890ABCDEF"_s;
            work.m_clockRead = [&evidence](const QString &) { return evidence; };
            WorkResult out;
            if (scenario == u"future-restore"_s) {
                QVERIFY(work.restoreWithPlays(out, [] { return QString{}; }).isEmpty());
            } else {
                std::atomic_bool cancel{false};
                QVERIFY(work.setClock({Operation::SetClock}, out, cancel).ok());
            }
            initial = out.properties;
            QCOMPARE(initial.value(u"ClockState"_s).toString(),
                     scenario == u"future-restore"_s ? u"unknown"_s : u"set"_s);
        }
        refreshAfterRestart(paths, evidence, initial);
        if (scenario != u"updated-counts"_s) {
            evidence.database = now;
            evidence.plays.clear();
            refreshAfterRestart(paths, evidence, initial);
        }
        const auto newDate = scenario == u"old-set"_s ? old.addDays(2) : now.addSecs(-60);
        // A changed old Play Counts file can retain its old mtime alongside new entry dates.
        evidence.plays.append(newDate);
        const auto state =
            scenario == u"old-set"_s ? IpodClockState::Different : IpodClockState::Matches;
        const auto expected = clockProperties({state, newDate, {}}, now);
        refreshAfterRestart(paths, evidence, expected);
        refreshAfterRestart(paths, evidence, expected);
        evidence.plays.clear();
        refreshAfterRestart(paths, evidence, expected);
        evidence.plays = {newDate.addSecs(1)};
        refreshAfterRestart(paths, evidence, clockProperties({state, newDate.addSecs(1), {}}, now));
    }

    void cachedFileTimesSurviveZoneChangeAndRestart_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<bool>("restore");
        QTest::addColumn<bool>("reread");
        for (const auto *name :
             {"iTunes/Play Counts", "Device/Preferences", "Device/clock", "Device/alarms"}) {
            for (const bool restore : {false, true}) {
                for (const bool reread : {false, true}) {
                    const auto row = QByteArray(name) + (restore ? "-restore" : "-set") +
                                     (reread ? "-reread" : "-cached");
                    QTest::newRow(row.constData())
                        << QString::fromLatin1(name) << restore << reread;
                }
            }
        }
    }

    void cachedFileTimesSurviveZoneChangeAndRestart() {
        QFETCH(QString, name);
        QFETCH(bool, restore);
        QFETCH(bool, reread);
        QTemporaryDir dir;
        const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s),
                          dir.filePath(u"cache"_s), dir.filePath(u"staging"_s)};
        const auto program = dir.filePath(u"fake-pkexec"_s);
        QFile file(program);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("#!/bin/sh\nexit 0\n");
        file.close();
        QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const auto now = QDateTime::currentDateTime();
        const auto raw =
            QDateTime(QDate(2030, 1, 2), QTime(0, 48), QTimeZone::UTC).toSecsSinceEpoch();
        QVERIFY(
            writeClockFile(dir.path(), u"iTunes/iTunesDB"_s, now.addDays(-1).toSecsSinceEpoch()));
        QVERIFY(writeClockFile(dir.path(), name, raw));
        QVariantMap expected;
        {
            DeviceWork work(paths, u"1234567890ABCDEF"_s, {}, {}, {}, program);
            QVERIFY(work.m_state.load().ok());
            work.m_mount = dir.path();
            work.m_mountCheck = [](const DeviceRequest &) { return Result{}; };
            work.m_identity.guid = work.m_identity.fireWireGuid = u"1234567890ABCDEF"_s;
            work.m_clockRead = [](const QString &mount) {
                return readIpodClockEvidence(mount, IpodClockFileTimes{0, QTimeZone::UTC});
            };
            WorkResult out;
            if (restore) {
                QVERIFY(work.restoreWithPlays(out, [] { return QString{}; }).isEmpty());
            } else {
                std::atomic_bool cancel{false};
                QVERIFY(work.setClock({Operation::SetClock}, out, cancel).ok());
            }
            expected = out.properties;
            QCOMPARE(expected.value(u"ClockState"_s).toString(), restore ? u"unknown"_s : u"set"_s);
        }
        const IpodClockFileTimes changed{-28800, QTimeZone("America/Los_Angeles")};
        refreshAfterRestart(paths, readIpodClockEvidence(dir.path(), changed), expected);
        const auto nextRaw = raw + (reread ? 28800 : 0);
        QVERIFY(writeClockFile(dir.path(), name, nextRaw));
        refreshAfterRestart(paths, readIpodClockEvidence(dir.path(), changed), expected);
        QVERIFY(writeClockFile(dir.path(), name, nextRaw + 60));
        const auto written = fatClockTime(nextRaw + 60, changed);
        refreshAfterRestart(paths, readIpodClockEvidence(dir.path(), changed),
                            clockProperties({IpodClockState::Different, written, {}}, now));
    }

    void readingSurvivesSyncAndRestart_data() {
        QTest::addColumn<QString>("scenario");
        for (const auto *scenario : {"matches", "different", "set", "set-contradicted", "restore"})
            QTest::newRow(scenario) << QString::fromLatin1(scenario);
    }
    void readingSurvivesSyncAndRestart() {
        QFETCH(QString, scenario);
        QTemporaryDir dir;
        const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s),
                          dir.filePath(u"cache"_s), dir.filePath(u"staging"_s)};
        const auto program = dir.filePath(u"fake-pkexec"_s);
        QFile file(program);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("#!/bin/sh\nexit 0\n");
        file.close();
        QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const auto now = QDateTime::currentDateTime();
        const QDateTime old(QDate(2000, 1, 30), QTime(2, 7));
        IpodClockEvidence evidence{
            now.addDays(-1), {scenario == u"different"_s ? old : now.addSecs(-60)}, {old}};
        QVariantMap expected;
        {
            DeviceWork work(paths, u"1234567890ABCDEF"_s, {}, {}, {}, program);
            QVERIFY(work.m_state.load().ok());
            work.m_mountCheck = [](const DeviceRequest &) { return Result{}; };
            work.m_identity.guid = work.m_identity.fireWireGuid = u"1234567890ABCDEF"_s;
            work.m_clockRead = [&evidence](const QString &) { return evidence; };
            WorkResult out;
            work.refreshClock(out);
            QCOMPARE(out.properties.value(u"ClockState"_s).toString(),
                     scenario == u"different"_s ? u"different"_s : u"matches"_s);
            if (scenario.startsWith(u"set")) {
                out = {};
                std::atomic_bool cancel{false};
                QVERIFY(work.setClock({Operation::SetClock}, out, cancel).ok());
                QCOMPARE(out.properties.value(u"ClockState"_s).toString(), u"set"_s);
                refreshAfterRestart(paths, evidence, out.properties);
                if (scenario == u"set-contradicted"_s) {
                    evidence.plays = {old.addSecs(60)};
                    out = {};
                    work.refreshClock(out);
                    QCOMPARE(out.properties.value(u"ClockState"_s).toString(), u"different"_s);
                    QCOMPARE(clockMemory(work.m_state.value.value(u"IpodClockMemory"_s).toObject())
                                 .origin,
                             IpodClockMemory::Origin::None);
                }
            } else if (scenario == u"restore"_s) {
                out = {};
                QVERIFY(work.restoreWithPlays(out, [] { return QString{}; }).isEmpty());
                QCOMPARE(out.properties.value(u"ClockState"_s).toString(), u"unknown"_s);
                QVERIFY(out.properties.value(u"ClockSeenText"_s).toString().isEmpty());
            }
            expected = out.properties;
        }
        refreshAfterRestart(paths, evidence, expected);
        // Publication consumes Play Counts and supplies a computer-written database time.
        evidence.database = now;
        evidence.plays.clear();
        refreshAfterRestart(paths, evidence, expected);
        refreshAfterRestart(paths, evidence, expected);
        if (scenario == u"set-contradicted"_s || scenario == u"restore"_s) {
            DeviceWork work(paths, u"1234567890ABCDEF"_s, {}, {}, {}, program);
            QVERIFY(work.m_state.load().ok());
            work.m_mountCheck = [](const DeviceRequest &) { return Result{}; };
            work.m_identity.guid = work.m_identity.fireWireGuid = u"1234567890ABCDEF"_s;
            work.m_clockRead = [evidence](const QString &) { return evidence; };
            WorkResult out;
            if (scenario == u"set-contradicted"_s) {
                std::atomic_bool cancel{false};
                QVERIFY(work.setClock({Operation::SetClock}, out, cancel).ok());
                QCOMPARE(out.properties.value(u"ClockState"_s).toString(), u"set"_s);
            } else {
                evidence.plays = {now};
                work.m_clockRead = [evidence](const QString &) { return evidence; };
                work.refreshClock(out);
                QCOMPARE(out.properties.value(u"ClockState"_s).toString(), u"matches"_s);
            }
            refreshAfterRestart(paths, evidence, out.properties);
        }
    }
    void timeoutKeepsSavedReading() {
        QTemporaryDir dir;
        const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s),
                          dir.filePath(u"cache"_s), dir.filePath(u"staging"_s)};
        const auto fifo = dir.filePath(u"finish"_s);
        QCOMPARE(::mkfifo(QFile::encodeName(fifo).constData(), 0600), 0);
        const auto program = dir.filePath(u"fake-pkexec"_s);
        QFile file(program);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(("#!/bin/sh\nread answer < '" + fifo + "'\n").toUtf8());
        file.close();
        QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        DeviceWork work(paths, u"1234567890ABCDEF"_s, {}, {}, {}, program);
        QVERIFY(work.m_state.load().ok());
        work.m_mountCheck = [](const DeviceRequest &) { return Result{}; };
        work.m_identity.guid = work.m_identity.fireWireGuid = u"1234567890ABCDEF"_s;
        const auto now = QDateTime::currentDateTime();
        const IpodClockEvidence evidence{now.addDays(-1), {now.addYears(-26)}, {}};
        work.m_clockRead = [evidence](const QString &) { return evidence; };
        WorkResult before;
        work.refreshClock(before);
        const auto state = work.m_state.value;
        WorkResult out;
        std::atomic_bool cancel{false};
        const auto result = work.setClock({Operation::SetClock}, out, cancel);
        QVERIFY(!result.ok());
        QCOMPARE(result.message,
                 u"The iPod didn't answer in time. Reconnect it and check its clock."_s);
        QCOMPARE(work.m_state.value, state);
        QVERIFY(!out.properties.contains(u"ClockState"_s));
        refreshAfterRestart(paths, evidence, before.properties);
    }
    void successfulSetReportsSaveFailure_data() {
        QTest::addColumn<bool>("replaceFailure");
        QTest::newRow("replace") << true;
        QTest::newRow("flush") << false;
    }
    void successfulSetReportsSaveFailure() {
        QFETCH(bool, replaceFailure);
        QTemporaryDir dir;
        const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s),
                          dir.filePath(u"cache"_s), dir.filePath(u"staging"_s)};
        const auto program = dir.filePath(u"fake-pkexec"_s);
        QFile file(program);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("#!/bin/sh\nexit 0\n");
        file.close();
        QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        DeviceWork work(
            paths, u"1234567890ABCDEF"_s, {}, {},
            [](const QString &) { return Result{u"Failed"_s, u"flush failed"_s}; }, program);
        QVERIFY(work.m_state.load().ok());
        if (replaceFailure)
            QVERIFY(QDir().mkpath(paths.deviceState(u"1234567890ABCDEF"_s)));
        work.m_mountCheck = [](const DeviceRequest &) { return Result{}; };
        work.m_identity.guid = work.m_identity.fireWireGuid = u"1234567890ABCDEF"_s;
        WorkResult out;
        std::atomic_bool cancel{false};
        const auto result = work.setClock({Operation::SetClock}, out, cancel);
        QCOMPARE(result.code, replaceFailure ? u"DeviceRecordsWriteFailed"_s : u"Failed"_s);
        QCOMPARE(result.message, u"The clock was set, but iPut couldn't save that."_s);
        QVERIFY(!out.properties.contains(u"ClockState"_s));
    }
    void remembersOnlySuccessfulClick() {
        QTemporaryDir dir;
        const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s),
                          dir.filePath(u"cache"_s), dir.filePath(u"staging"_s)};
        const auto program = dir.filePath(u"fake-pkexec"_s);
        QFile file(program);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("#!/bin/sh\nexit 0\n");
        file.close();
        QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        DeviceWork work(paths, u"1234567890ABCDEF"_s, {}, {}, {}, program);
        QVERIFY(work.m_state.load().ok());
        work.m_mountCheck = [](const DeviceRequest &) { return Result{}; };
        work.m_mount = dir.path();
        work.m_identity.guid = work.m_identity.fireWireGuid = u"1234567890ABCDEF"_s;
        const auto now = QDateTime::currentDateTime();
        work.m_clockRead = [now](const QString &) {
            return IpodClockEvidence{now.addDays(-1), {now.addYears(-26)}, {}};
        };
        WorkResult out;
        std::atomic_bool cancel{false};
        DeviceRequest request{Operation::SetClock};
        request.disk.node = u"/dev/test-only"_s;
        QVERIFY(work.setClock(request, out, cancel).ok());
        QCOMPARE(out.properties.value(u"ClockState"_s).toString(), u"set"_s);
        Settings saved(paths.deviceState(u"1234567890ABCDEF"_s), SettingsFile::DeviceState);
        QVERIFY(saved.load().ok());
        QCOMPARE(clockMemory(saved.value.value(u"IpodClockMemory"_s).toObject()).origin,
                 IpodClockMemory::Origin::Set);
        const auto before = saved.value;
        for (const auto code : {2, 3, 4, 5, 126, 127, 9}) {
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(("#!/bin/sh\nexit " + QString::number(code) + "\n").toUtf8());
            file.close();
            out = {};
            QVERIFY(!work.setClock(request, out, cancel).ok());
            QCOMPARE(work.m_state.value, before);
            QVERIFY(!out.properties.contains(u"ClockState"_s));
        }
        work.m_clockProgram = u"/missing-pkexec"_s;
        QVERIFY(!work.setClock(request, out, cancel).ok());
        QCOMPARE(work.m_state.value, before);
        cancel.store(true);
        QVERIFY(!work.setClock(request, out, cancel).ok());
        QCOMPARE(work.m_state.value, before);
    }
    void cancellationWaitsForTheHelperAndRecordsItsSuccessfulEffect() {
        QTemporaryDir dir;
        const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s),
                          dir.filePath(u"cache"_s), dir.filePath(u"staging"_s)};
        const auto fifo = dir.filePath(u"finish"_s);
        const auto started = dir.filePath(u"started"_s);
        QCOMPARE(::mkfifo(QFile::encodeName(fifo).constData(), 0600), 0);
        const auto program = dir.filePath(u"fake-pkexec"_s);
        QFile file(program);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(("#!/bin/sh\ntouch '" + started + "'\nread answer < '" + fifo + "'\nexit 0\n")
                       .toUtf8());
        file.close();
        QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        DeviceWork work(paths, u"1234567890ABCDEF"_s, {}, {}, {}, program);
        QVERIFY(work.m_state.load().ok());
        work.m_mountCheck = [](const DeviceRequest &) { return Result{}; };
        work.m_mount = dir.path();
        work.m_identity.guid = work.m_identity.fireWireGuid = u"1234567890ABCDEF"_s;
        WorkResult out;
        std::atomic_bool cancel{false}, finished{false};
        auto future = std::async(std::launch::async, [&] {
            const auto result = work.setClock({Operation::SetClock}, out, cancel);
            finished.store(true);
            return result;
        });
        auto finish = qScopeGuard([&] {
            const auto fd = ::open(QFile::encodeName(fifo).constData(), O_WRONLY | O_NONBLOCK);
            if (fd >= 0) {
                ::write(fd, "finish\n", 7);
                ::close(fd);
            }
        });
        QTRY_VERIFY(QFileInfo::exists(started));
        cancel.store(true);
        QVERIFY(!finished.load());
        QFile release(fifo);
        QVERIFY(release.open(QIODevice::WriteOnly));
        release.write("finish\n");
        release.close();
        finish.dismiss();
        QVERIFY(future.get().ok());
        QCOMPARE(out.properties.value(u"ClockState"_s).toString(), u"set"_s);
    }
    void restoreRemembersAndPublishesUnknown() {
        QTemporaryDir dir;
        const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s),
                          dir.filePath(u"cache"_s), dir.filePath(u"staging"_s)};
        DeviceWork work(paths, u"1234567890ABCDEF"_s);
        QVERIFY(work.m_state.load().ok());
        const auto now = QDateTime::currentDateTime();
        work.m_clockRead = [now](const QString &) {
            return IpodClockEvidence{now.addDays(-1), {}, {now.addYears(-26)}};
        };
        WorkResult out;
        QVERIFY(work.restoreWithPlays(out, [] { return QString{}; }).isEmpty());
        QCOMPARE(out.properties.value(u"ClockState"_s).toString(), u"unknown"_s);
        QCOMPARE(clockMemory(work.m_state.value.value(u"IpodClockMemory"_s).toObject()).origin,
                 IpodClockMemory::Origin::Restore);
    }
    void failedDurabilityDoesNotPublishSet() {
        QTemporaryDir dir;
        const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s),
                          dir.filePath(u"cache"_s), dir.filePath(u"staging"_s)};
        DeviceWork work(paths, u"1234567890ABCDEF"_s, {}, {},
                        [](const QString &) { return Result{u"Failed"_s, u"flush failed"_s}; });
        QVERIFY(work.m_state.load().ok());
        WorkResult out;
        const auto memory = rememberIpodClockSet({}, QDateTime::currentDateTime());
        QVERIFY(!work.rememberClock({}, memory, out).ok());
        QVERIFY(!out.properties.contains(u"ClockState"_s));
    }
    void restoreFinishesCleanupWhenClockMemoryCannotBeSaved_data() {
        QTest::addColumn<bool>("rollback");
        QTest::newRow("restore") << false;
        QTest::newRow("rollback") << true;
    }
    void restoreFinishesCleanupWhenClockMemoryCannotBeSaved() {
        QFETCH(bool, rollback);
        QTemporaryDir dir;
        const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s),
                          dir.filePath(u"cache"_s), dir.filePath(u"staging"_s)};
        DeviceWork work(paths, u"1234567890ABCDEF"_s, {}, {},
                        [](const QString &) { return Result{u"Failed"_s, u"flush failed"_s}; });
        QVERIFY(work.m_state.load().ok());
        const auto now = QDateTime::currentDateTime();
        work.m_clockRead = [now](const QString &) {
            return IpodClockEvidence{now.addDays(-1), {}, {now.addYears(-26)}};
        };
        QFile createdMedia(dir.filePath(u"unpublished-track"_s));
        QVERIFY(createdMedia.open(QIODevice::WriteOnly));
        createdMedia.close();
        bool restored = false, cleaned = false;
        WorkResult out;
        QTest::ignoreMessage(QtWarningMsg, "iPod clock: flush failed");
        const auto result = work.restoreWithPlays(
            out,
            [&] {
                restored = true;
                return QString{};
            },
            [&] {
                cleaned = restored && createdMedia.remove();
                return cleaned ? QString{} : u"cleanup failed"_s;
            },
            rollback ? PlayObservationMode::Count : PlayObservationMode::RestoreBaseline);
        QVERIFY2(result.isEmpty(), qPrintable(result));
        QVERIFY(restored);
        QVERIFY(cleaned);
        QVERIFY(!QFileInfo::exists(createdMedia.fileName()));
        QVERIFY(!out.properties.contains(u"ClockState"_s));
    }
};

QTEST_GUILESS_MAIN(ClockTest)
#include "tst_clock.moc"
