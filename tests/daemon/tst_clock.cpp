// SPDX-License-Identifier: GPL-3.0-or-later
#include "clock.h"
#include "work.h"

#include <QFile>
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
private slots:
    void memoryRoundTrip() {
        const auto now = QDateTime::currentDateTime();
        const IpodClockMemory memory{IpodClockMemory::Origin::Set, now.addDays(-2), now};
        const auto decoded = clockMemory(clockMemoryJson(memory));
        QCOMPARE(decoded.origin, memory.origin);
        QCOMPARE(decoded.newest, memory.newest);
        QCOMPARE(decoded.setAt, memory.setAt);
        QCOMPARE(clockMemory({}).origin, IpodClockMemory::Origin::None);
        const IpodClockMemory restore{IpodClockMemory::Origin::Restore, {}, {}};
        QCOMPARE(clockMemory(clockMemoryJson(restore)).origin, restore.origin);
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
