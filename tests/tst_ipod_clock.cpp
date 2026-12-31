// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/ipod_clock.h"
#include "support/play-counts.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>
#include <limits>
#include <sys/stat.h>

using namespace iput::core;
using namespace Qt::StringLiterals;

namespace {
QDateTime instant(const char *value) {
    return QDateTime::fromString(QString::fromLatin1(value), Qt::ISODate);
}

bool timedFile(const QString &root, const QString &name, const QByteArray &bytes, qint64 seconds) {
    const auto path = QDir(root).filePath(name);
    if (!QDir().mkpath(QFileInfo(path).path()))
        return false;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.flush())
        return false;
    return file.setFileTime(QDateTime::fromSecsSinceEpoch(seconds, QTimeZone::UTC),
                            QFileDevice::FileModificationTime);
}

QByteArray countsBytes(const QList<iput::test::RecentPlays> &entries) {
    QTemporaryDir temp;
    if (!QDir(temp.path()).mkpath(u"iPod_Control/iTunes"_s) ||
        !iput::test::writePlayCounts(temp.path(), entries))
        return {};
    QFile file(temp.filePath(u"iPod_Control/iTunes/Play Counts"_s));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}
} // namespace

class IpodClockTest : public QObject {
    Q_OBJECT
private slots:
    void fatCorrections_data() {
        QTest::addColumn<QByteArray>("options");
        QTest::addColumn<int>("west");
        QTest::addColumn<int>("expected");
        QTest::newRow("tz-utc") << QByteArray("rw,tz=UTC") << 480 << 0;
        QTest::newRow("explicit-west") << QByteArray("rw,time_offset=-480") << 0 << -28800;
        QTest::newRow("explicit-east") << QByteArray("time_offset=330,rw") << 480 << 19800;
        QTest::newRow("kernel-west") << QByteArray("rw,uid=1000") << 480 << -28800;
        QTest::newRow("kernel-east") << QByteArray("rw") << -330 << 19800;
        QTest::newRow("kernel-zero") << QByteArray() << 0 << 0;
        QTest::newRow("last-option-wins") << QByteArray("tz=UTC,time_offset=-420") << 0 << -25200;
        QTest::newRow("utc-last") << QByteArray("time_offset=-420,tz=UTC") << 480 << 0;
        QTest::newRow("kernel-bound-positive") << QByteArray("time_offset=1440") << 0 << 86400;
        QTest::newRow("kernel-bound-negative") << QByteArray("time_offset=-1440") << 0 << -86400;
    }

    void fatCorrections() {
        QFETCH(QByteArray, options);
        QFETCH(int, west);
        QFETCH(int, expected);
        QCOMPARE(fatClockCorrection(options, west), std::optional<int>(expected));
    }

    void invalidFatOptions() {
        for (const auto *options :
             {"tz=local", "time_offset=", "time_offset=1441", "time_offset=-1441",
              "time_offset=abc", "time_offset=9999999999999999999999999"})
            QVERIFY(!fatClockCorrection(options, 0));
        QVERIFY(!fatClockCorrection("rw", std::numeric_limits<int>::max()));
    }

    void wallTimesUndoKernelNotCurrentDst() {
        const QTimeZone pacific("America/Los_Angeles");
        QVERIFY(pacific.isValid());
        const auto wall = instant("2000-01-30T00:47:14Z").toSecsSinceEpoch();
        const auto expected = QDateTime(QDate(2000, 1, 30), QTime(0, 47, 14), pacific);
        QCOMPARE(fatClockTime(wall, {0, pacific}), expected); // tz=UTC
        QCOMPARE(fatClockTime(wall + 28800, {-28800, pacific}), expected);
        const auto summerWall = instant("2026-07-04T13:00:00Z").toSecsSinceEpoch();
        const auto summer = fatClockTime(summerWall + 28800, {-28800, pacific});
        QCOMPARE(summer.date(), QDate(2026, 7, 4));
        QCOMPARE(summer.time(), QTime(13, 0));
        QCOMPARE(summer.offsetFromUtc(), -25200);
        QVERIFY(!fatClockTime(std::numeric_limits<qint64>::max(), {1, pacific}).isValid());
        QVERIFY(!fatClockTime(0, {0, QTimeZone("Not/AZone")}).isValid());
    }

    void findsActualFatMountAndUnescapesPaths() {
        const QByteArray info =
            "1 0 0:1 / / rw - ext4 /dev/root rw\n"
            "2 1 8:17 / /media/My\\040iPod rw shared:1 - vfat /dev/sdb1 rw,time_offset=-480\n"
            "3 1 8:18 / /media/My\\040iPod/nested rw - vfat /dev/sdc1 rw,tz=UTC\n";
        QCOMPARE(fatClockCorrectionForMount(info, u"/media/My iPod"_s, 0),
                 std::optional<int>(-28800));
        QCOMPARE(fatClockCorrectionForMount(info, u"/media/My iPod/iPod_Control"_s, 0),
                 std::optional<int>(-28800));
        QCOMPARE(fatClockCorrectionForMount(info, u"/media/My iPod/nested"_s, 480),
                 std::optional<int>(0));
        QVERIFY(!fatClockCorrectionForMount(info, u"/media/My iPod-more"_s, 0));
        QVERIFY(!fatClockCorrectionForMount("malformed", u"/media/ipod"_s, 0));
        QVERIFY(!fatClockCorrectionForMount(
            "2 1 8:17 / /media/ipod rw - vfat /dev/sdb1 rw,time_offset=bad\n", u"/media/ipod"_s,
            0));
        QCOMPARE(fatClockCorrectionForMount(
                     "2 1 8:17 / /media/tab\\011line\\012slash\\134 rw - msdos /dev/sdb1 rw\n",
                     u"/media/tab\tline\nslash\\"_s, 480),
                 std::optional<int>(-28800));
        QVERIFY(!fatClockCorrectionForMount("2 1 8:17 / /media/bad\\04 rw - vfat /dev/sdb1 rw\n",
                                            u"/media/bad"_s, 0));
    }

    void onlyNewPlaysOrSkipsContributeDates() {
        const auto played = instant("2000-01-30T02:07:00Z").toSecsSinceEpoch();
        const auto skipped = instant("2000-01-30T00:48:18Z").toSecsSinceEpoch();
        const auto old = instant("2030-01-01T00:00:00Z").toSecsSinceEpoch();
        const auto bytes = countsBytes({{0, 0, quint32(old), quint32(old), 0},
                                        {1, 0, quint32(played), 0, 0},
                                        {0, 1, 0, quint32(skipped), 0}});
        const QTimeZone zone("America/Los_Angeles");
        const auto dates = parseClockPlayCounts(bytes, zone);
        QVERIFY(dates);
        QCOMPARE(dates->size(), 2);
        QCOMPARE(dates->at(0), QDateTime(QDate(2000, 1, 30), QTime(2, 7), zone));
        QCOMPARE(dates->at(1), QDateTime(QDate(2000, 1, 30), QTime(0, 48, 18), zone));
        const auto zero = parseClockPlayCounts(countsBytes({{1, 0, 0, 0, 0}}), zone);
        QVERIFY(zero);
        QVERIFY(zero->isEmpty());
    }

    void malformedPlayCounts() {
        const auto valid = countsBytes({{1, 0, 1000, 0, 0}});
        QVERIFY(!valid.isEmpty());
        for (int field = 0; field < 6; ++field) {
            auto bytes = valid;
            switch (field) {
            case 0:
                bytes.truncate(15);
                break;
            case 1:
                bytes[0] = 'x';
                break;
            case 2:
                qToLittleEndian<quint32>(15, bytes.data() + 4);
                break;
            case 3:
                qToLittleEndian<quint32>(27, bytes.data() + 8);
                break;
            case 4:
                qToLittleEndian<quint32>(0xffffffff, bytes.data() + 12);
                break;
            case 5:
                bytes.chop(1);
                break;
            }
            QVERIFY(!parseClockPlayCounts(bytes, QTimeZone::UTC));
        }
        QVERIFY(!parseClockPlayCounts(valid, QTimeZone("Not/AZone")));
        // Larger records carry unknown trailing fields; never reinterpret them as another row.
        auto extended = valid + QByteArray(4, '\0');
        qToLittleEndian<quint32>(32, extended.data() + 8);
        const auto parsed = parseClockPlayCounts(extended, QTimeZone::UTC);
        QVERIFY(parsed);
        QCOMPARE(parsed->size(), 1);
    }

    void retainedDatesNeedTheirOwnNewCount_data() {
        QTest::addColumn<bool>("skip");
        QTest::newRow("new-skip-retained-play") << true;
        QTest::newRow("new-play-retained-skip") << false;
    }

    void retainedDatesNeedTheirOwnNewCount() {
        QFETCH(bool, skip);
        const auto now = instant("2026-12-31T12:00:00Z");
        const auto today = quint32(now.toSecsSinceEpoch());
        const auto future = quint32(instant("2030-01-01T12:00:00Z").toSecsSinceEpoch());
        const auto bytes = countsBytes(
            {{skip ? 0u : 1u, skip ? 1u : 0u, skip ? future : today, skip ? today : future, 0}});
        const auto dates = parseClockPlayCounts(bytes, QTimeZone::UTC);
        QVERIFY(dates);
        QCOMPARE(*dates, QList<QDateTime>{now});
        IpodClockEvidence evidence{now.addDays(-1), {}, {}};
        for (const auto &date : *dates)
            evidence.plays.append(date);
        QCOMPARE(judgeIpodClock(evidence, now).state, IpodClockState::Matches);
    }

    void judgement_data() {
        QTest::addColumn<int>("dbOffset");
        QTest::addColumn<int>("seenOffset");
        QTest::addColumn<bool>("plays");
        QTest::addColumn<IpodClockState>("state");
        QTest::newRow("missing-db") << INT_MIN << 0 << true << IpodClockState::Unknown;
        QTest::newRow("future-db") << 86401 << 100000 << true << IpodClockState::Unknown;
        QTest::newRow("future-evidence") << -100 << 86401 << false << IpodClockState::Different;
        QTest::newRow("future-evidence-limit") << -100 << 86400 << true << IpodClockState::Matches;
        QTest::newRow("future-db-limit") << 86400 << 0 << false << IpodClockState::Matches;
        QTest::newRow("lower-limit") << 0 << -86400 << false << IpodClockState::Matches;
        QTest::newRow("before-lower-plays") << 0 << -86401 << true << IpodClockState::Different;
        QTest::newRow("before-lower-no-plays") << 0 << -86401 << false << IpodClockState::Unknown;
        QTest::newRow("same") << 0 << 0 << true << IpodClockState::Matches;
        QTest::newRow("no-evidence") << 0 << INT_MIN << false << IpodClockState::Unknown;
    }

    void judgement() {
        QFETCH(int, dbOffset);
        QFETCH(int, seenOffset);
        QFETCH(bool, plays);
        QFETCH(IpodClockState, state);
        const auto now = instant("2026-12-31T12:00:00Z");
        IpodClockEvidence evidence;
        if (dbOffset != INT_MIN)
            evidence.database = now.addSecs(dbOffset);
        if (seenOffset != INT_MIN)
            (plays ? evidence.plays : evidence.other).append(now.addSecs(seenOffset));
        const auto result = judgeIpodClock(evidence, now);
        QCOMPARE(result.state, state);
        QCOMPARE(result.newest, seenOffset == INT_MIN ? QDateTime{} : now.addSecs(seenOffset));
        QVERIFY(!result.setAt.isValid());
    }

    void oldClockAndNewestAcrossAllSources() {
        const auto now = instant("2026-12-31T12:00:00Z");
        IpodClockEvidence evidence{
            instant("2026-12-10T17:25:38Z"),
            {instant("2000-01-30T02:07:00Z")},
            {instant("2000-01-12T18:08:36Z"), instant("2000-01-30T00:47:14Z")}};
        QCOMPARE(judgeIpodClock(evidence, now).state, IpodClockState::Different);
        evidence.other.append(now.addSecs(-3600));
        QCOMPARE(judgeIpodClock(evidence, now).state, IpodClockState::Matches);
        evidence.plays.append(now.addSecs(86401));
        QCOMPARE(judgeIpodClock(evidence, now).state, IpodClockState::Different);
        QVERIFY(judgeIpodClock(evidence, {}).state == IpodClockState::Unknown);
    }

    void remembersExplicitSetAndRestoreUntilEvidenceChanges() {
        const auto now = instant("2026-12-31T12:00:00Z");
        IpodClockEvidence evidence{now.addDays(-21), {instant("2000-01-30T02:07:00Z")}, {}};
        const auto set = rememberIpodClockSet(evidence, now);
        QCOMPARE(judgeIpodClock(evidence, now.addDays(1), set).state, IpodClockState::Set);
        QCOMPARE(judgeIpodClock(evidence, now, set).setAt, now);
        const auto restored = rememberIpodClockRestore(evidence);
        QCOMPARE(judgeIpodClock(evidence, now, restored).state, IpodClockState::Unknown);
        evidence.plays[0] = evidence.plays[0].wallTime.addSecs(1);
        QCOMPARE(judgeIpodClock(evidence, now, set).state, IpodClockState::Different);
        QCOMPARE(judgeIpodClock(evidence, now, restored).state, IpodClockState::Different);
        QVERIFY(!judgeIpodClock(evidence, now, set).setAt.isValid());
        QCOMPARE(judgeIpodClock(evidence, now, rememberIpodClockSet(evidence, {})).state,
                 IpodClockState::Different);
        const IpodClockEvidence empty;
        QCOMPARE(judgeIpodClock(empty, now, rememberIpodClockSet(empty, now)).state,
                 IpodClockState::Set);
        QCOMPARE(judgeIpodClock(empty, now, rememberIpodClockRestore(empty)).state,
                 IpodClockState::Unknown);
    }

    void observedReadingsSurviveUnknown_data() {
        QTest::addColumn<IpodClockState>("initial");
        QTest::newRow("matches") << IpodClockState::Matches;
        QTest::newRow("different") << IpodClockState::Different;
        QTest::newRow("set") << IpodClockState::Set;
    }

    void remembersEveryUniqueEvidenceSecond() {
        const auto now = instant("2026-12-31T12:00:00Z");
        const auto old = now.addDays(-10);
        const IpodClockEvidence evidence{now, {now, old, {}, now.addMSecs(123)}, {old, now}};
        const auto set = rememberIpodClockSet(evidence, now);
        QCOMPARE(set.dates, (QList<qint64>{old.toSecsSinceEpoch(), now.toSecsSinceEpoch()}));
        QCOMPARE(rememberIpodClockRestore(evidence).dates, set.dates);
        auto changed = evidence;
        changed.plays = {now.addSecs(1)};
        auto memory = observeIpodClock(changed, now, set);
        QCOMPARE(memory.reading.state, IpodClockState::Matches);
        QCOMPARE(memory.reading.newest, now.addSecs(1));
        QCOMPARE(memory.dates, set.dates);
        changed.plays.clear();
        memory = observeIpodClock(changed, now, memory);
        QCOMPARE(memory.reading.newest, now.addSecs(1));
    }

    void rememberedDatesAreWallClockSeconds_data() {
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

    void rememberedDatesAreWallClockSeconds() {
        QFETCH(QTimeZone, before);
        QFETCH(QTimeZone, after);
        const auto now = instant("2026-12-31T12:00:00Z");
        const auto old = instant("2000-01-30T02:07:00Z").toSecsSinceEpoch();
        const auto older = old - 2 * 86400;
        QTemporaryDir dir;
        QVERIFY(timedFile(dir.path(), u"iPod_Control/iTunes/iTunesDB"_s, "invented",
                          now.addDays(-1).toSecsSinceEpoch()));
        QVERIFY(timedFile(dir.path(), u"iPod_Control/iTunes/Play Counts"_s,
                          countsBytes({{1, 0, quint32(old), 0, 0}}), old));
        QVERIFY(timedFile(dir.path(), u"iPod_Control/Device/Preferences"_s, "invented", older));
        const auto initial = readIpodClockEvidence(dir.path(), IpodClockFileTimes{0, before});
        const auto set = rememberIpodClockSet(initial, now);
        QCOMPARE(set.dates, (QList<qint64>{older, old}));
        const auto restore = rememberIpodClockRestore(initial);
        QCOMPARE(restore.dates, set.dates);
        const auto reconnected = readIpodClockEvidence(dir.path(), IpodClockFileTimes{0, after});
        const auto observed = observeIpodClock(reconnected, now, set);
        QCOMPARE(observed.reading.state, IpodClockState::Set);
        QCOMPARE(observed.reading.setAt, now);
        QCOMPARE(observed.dates, set.dates);
        QCOMPARE(observeIpodClock(reconnected, now, restore).reading.state,
                 IpodClockState::Unknown);
    }

    void observedReadingsSurviveUnknown() {
        QFETCH(IpodClockState, initial);
        const auto now = instant("2026-12-31T12:00:00Z");
        const auto old = instant("2000-01-30T02:07:00Z");
        IpodClockEvidence evidence{
            now.addDays(-1), {initial == IpodClockState::Matches ? now : old}, {old}};
        auto memory = initial == IpodClockState::Set ? rememberIpodClockSet(evidence, now)
                                                     : observeIpodClock(evidence, now);
        const auto saved = memory.reading;
        QCOMPARE(saved.state, initial);
        QCOMPARE(saved.newest, evidence.plays[0].wallTime);
        QCOMPARE(saved.setAt, initial == IpodClockState::Set ? now : QDateTime{});
        evidence.plays.clear();
        evidence.database = now;
        memory = observeIpodClock(evidence, now, memory);
        QCOMPARE(memory.reading.state, saved.state);
        QCOMPARE(memory.reading.newest, saved.newest);
        QCOMPARE(memory.reading.setAt, saved.setAt);
        memory = observeIpodClock({}, now, memory);
        QCOMPARE(memory.reading.state, saved.state);
        QCOMPARE(memory.reading.newest, saved.newest);
        QCOMPARE(memory.reading.setAt, saved.setAt);
        evidence.plays = {old.addSecs(60)};
        memory = observeIpodClock(evidence, now, memory);
        QCOMPARE(memory.origin, IpodClockMemory::Origin::None);
        QCOMPARE(memory.reading.state, IpodClockState::Different);
        QCOMPARE(memory.reading.newest, old.addSecs(60));
        QVERIFY(!memory.reading.setAt.isValid());
        evidence.plays.clear();
        memory = observeIpodClock(evidence, now, memory);
        QCOMPARE(memory.reading.state, IpodClockState::Different);
        QCOMPARE(memory.reading.newest, old.addSecs(60));
        const auto clicked = rememberIpodClockSet(evidence, now.addSecs(60));
        QCOMPARE(clicked.reading.state, IpodClockState::Set);
        QCOMPARE(clicked.reading.setAt, now.addSecs(60));
    }

    void rememberedFileTimesSurviveKernelZoneChange_data() {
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

    void rememberedFileTimesSurviveKernelZoneChange() {
        QFETCH(QString, name);
        QFETCH(bool, restore);
        QFETCH(bool, reread);
        QTemporaryDir dir;
        const auto now = instant("2026-12-31T12:00:00Z");
        const auto raw = instant("2030-01-02T00:48:00Z").toSecsSinceEpoch();
        const auto file = u"iPod_Control/"_s + name;
        QVERIFY(timedFile(dir.path(), u"iPod_Control/iTunes/iTunesDB"_s, "invented",
                          now.addDays(-1).toSecsSinceEpoch()));
        QVERIFY(timedFile(dir.path(), file, "invented", raw));
        const auto before =
            readIpodClockEvidence(dir.path(), IpodClockFileTimes{0, QTimeZone::UTC});
        const auto memory =
            restore ? rememberIpodClockRestore(before) : rememberIpodClockSet(before, now);
        QCOMPARE(memory.fileDates, QList<qint64>{raw});
        const IpodClockFileTimes changed{-28800, QTimeZone("America/Los_Angeles")};
        // Cached inodes retain stat's old seconds; reconnecting applies the new kernel zone.
        const auto nextRaw = raw + (reread ? 28800 : 0);
        QVERIFY(timedFile(dir.path(), file, "invented", nextRaw));
        const auto after = readIpodClockEvidence(dir.path(), changed);
        const auto observed = observeIpodClock(after, now, memory);
        QCOMPARE(observed.reading.state, restore ? IpodClockState::Unknown : IpodClockState::Set);
        QCOMPARE(observed.fileDates, memory.fileDates);
        QVERIFY(timedFile(dir.path(), file, "new evidence", nextRaw + 60));
        const auto fresh = readIpodClockEvidence(dir.path(), changed);
        QCOMPARE(observeIpodClock(fresh, now, observed).reading.state, IpodClockState::Different);
    }

    void entryDatesCannotMatchRawFileSeconds() {
        QTemporaryDir dir;
        const auto now = instant("2026-12-31T12:00:00Z");
        const auto wall = instant("2030-01-02T00:48:00Z").toSecsSinceEpoch();
        const auto raw = wall + 28800;
        const IpodClockFileTimes context{-28800, QTimeZone("America/Los_Angeles")};
        const auto file = u"iPod_Control/iTunes/Play Counts"_s;
        QVERIFY(timedFile(dir.path(), u"iPod_Control/iTunes/iTunesDB"_s, "invented",
                          now.addDays(-1).toSecsSinceEpoch()));
        QVERIFY(timedFile(dir.path(), file, countsBytes({}), raw));
        const auto memory = rememberIpodClockSet(readIpodClockEvidence(dir.path(), context), now);
        QVERIFY(timedFile(dir.path(), file, countsBytes({{1, 0, quint32(raw), 0, 0}}), raw));
        const auto reading =
            judgeIpodClock(readIpodClockEvidence(dir.path(), context), now, memory);
        QCOMPARE(reading.state, IpodClockState::Different);
        QCOMPARE(reading.newest.date(), QDate(2030, 1, 2));
        QCOMPARE(reading.newest.time(), QTime(8, 48));
    }

    void restoreClearsTheSavedReading() {
        const auto now = instant("2026-12-31T12:00:00Z");
        IpodClockEvidence evidence{now.addDays(-1), {now}, {}};
        auto memory = observeIpodClock(evidence, now);
        QCOMPARE(memory.reading.state, IpodClockState::Matches);
        memory = rememberIpodClockRestore(evidence);
        QCOMPARE(memory.reading.state, IpodClockState::Unknown);
        QVERIFY(!memory.reading.newest.isValid());
        memory = observeIpodClock(evidence, now, memory);
        QCOMPARE(memory.reading.state, IpodClockState::Unknown);
        evidence.plays[0] = now.addSecs(1);
        memory = observeIpodClock(evidence, now, memory);
        QCOMPARE(memory.reading.state, IpodClockState::Matches);
        QCOMPARE(memory.origin, IpodClockMemory::Origin::None);
    }

    void readerUsesOnlyRegularFilesAndDoesNotWrite() {
        QTemporaryDir temp;
        const auto db = instant("2026-12-10T17:25:38Z").toSecsSinceEpoch();
        const auto old = instant("2000-01-30T00:47:14Z").toSecsSinceEpoch();
        const auto played = instant("2000-01-30T02:07:00Z").toSecsSinceEpoch();
        const auto bytes = countsBytes({{1, 0, quint32(played), 0, 0}});
        QVERIFY(timedFile(temp.path(), u"iPod_Control/iTunes/iTunesDB"_s, "invented", db));
        QVERIFY(timedFile(temp.path(), u"iPod_Control/iTunes/Play Counts"_s, bytes, old));
        for (const auto *name : {"Preferences", "clock", "alarms"})
            QVERIFY(timedFile(temp.path(), u"iPod_Control/Device/"_s + QString::fromLatin1(name),
                              "invented", old));
        const IpodClockFileTimes context{0, QTimeZone::UTC};
        const auto evidence = readIpodClockEvidence(temp.path(), context);
        QCOMPARE(evidence.database, QDateTime::fromSecsSinceEpoch(db, QTimeZone::UTC));
        QCOMPARE(evidence.plays.size(), 2);
        QCOMPARE(evidence.other.size(), 3);
        QCOMPARE(judgeIpodClock(evidence, instant("2026-12-31T12:00:00Z")).state,
                 IpodClockState::Different);
        QFile file(temp.filePath(u"iPod_Control/iTunes/Play Counts"_s));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), bytes);
        QCOMPARE(file.fileTime(QFileDevice::FileModificationTime).toSecsSinceEpoch(), old);
        file.close();
        QVERIFY(file.remove());
        QVERIFY(QFile::link(temp.filePath(u"iPod_Control/Device/clock"_s), file.fileName()));
        const auto linked = readIpodClockEvidence(temp.path(), context);
        QVERIFY(linked.plays.isEmpty());
        QCOMPARE(linked.other.size(), 3);
        QVERIFY(readIpodClockEvidence(u"relative"_s, context).plays.isEmpty());
        const auto mountLink = temp.filePath(u"mount-link"_s);
        QVERIFY(QFile::link(temp.path(), mountLink));
        QVERIFY(!readIpodClockEvidence(mountLink, context).database.isValid());
    }

    void setSurvivesSyncAndYieldsToNewEvidence_data() {
        QTest::addColumn<QString>("newPlays");
        QTest::addColumn<IpodClockState>("expected");
        QTest::newRow("sync-without-plays") << QString{} << IpodClockState::Set;
        QTest::newRow("sync-then-plays-today")
            << u"2026-12-31T12:00:00Z"_s << IpodClockState::Matches;
        QTest::newRow("sync-then-plays-january-2000")
            << u"2000-01-30T02:08:00Z"_s << IpodClockState::Different;
    }

    void setSurvivesSyncAndYieldsToNewEvidence() {
        QFETCH(QString, newPlays);
        QFETCH(IpodClockState, expected);
        QTemporaryDir temp;
        const auto now = instant("2026-12-31T12:00:00Z");
        const auto original = instant("2000-01-30T02:07:00Z").toSecsSinceEpoch();
        const auto countsName = u"iPod_Control/iTunes/Play Counts"_s;
        const auto databaseName = u"iPod_Control/iTunes/iTunesDB"_s;
        const IpodClockFileTimes context{0, QTimeZone::UTC};
        QVERIFY(
            timedFile(temp.path(), databaseName, "invented", now.addDays(-21).toSecsSinceEpoch()));
        QVERIFY(timedFile(temp.path(), countsName, countsBytes({{1, 0, quint32(original), 0, 0}}),
                          original));
        QVERIFY(timedFile(temp.path(), u"iPod_Control/Device/clock"_s, "invented",
                          instant("2000-01-12T18:08:20Z").toSecsSinceEpoch()));
        const auto before = readIpodClockEvidence(temp.path(), context);
        const auto clicked = rememberIpodClockSet(before, now);
        const auto restored = rememberIpodClockRestore(before);
        QCOMPARE(judgeIpodClock(before, now, clicked).state, IpodClockState::Set);

        // Publishing a sync folds/removes Play Counts and updates the computer's database time.
        QVERIFY(QFile::remove(temp.filePath(countsName)));
        QVERIFY(timedFile(temp.path(), databaseName, "invented sync", now.toSecsSinceEpoch()));
        const auto synced = readIpodClockEvidence(temp.path(), context);
        QVERIFY(synced.plays.isEmpty());
        QCOMPARE(judgeIpodClock(synced, now).state, IpodClockState::Unknown);
        QCOMPARE(judgeIpodClock(synced, now, clicked).state, IpodClockState::Set);
        QCOMPARE(judgeIpodClock(synced, now, clicked).setAt, now);
        QCOMPARE(judgeIpodClock(synced, now, restored).state, IpodClockState::Unknown);
        if (!newPlays.isEmpty()) {
            const auto stamp = QDateTime::fromString(newPlays, Qt::ISODate).toSecsSinceEpoch();
            QVERIFY(timedFile(temp.path(), countsName, countsBytes({{1, 0, quint32(stamp), 0, 0}}),
                              stamp));
        }
        const auto after =
            judgeIpodClock(readIpodClockEvidence(temp.path(), context), now, clicked);
        QCOMPARE(after.state, expected);
        QCOMPARE(after.setAt, expected == IpodClockState::Set ? now : QDateTime{});
    }

    void databaseTimeIsNotWallClock_data() {
        QTest::addColumn<int>("correction");
        QTest::newRow("tz-utc") << 0;
        QTest::newRow("kernel-or-mount-west") << -28800;
        QTest::newRow("mount-east") << 19800;
    }

    void databaseTimeIsNotWallClock() {
        QFETCH(int, correction);
        QTemporaryDir temp;
        const auto stamp = instant("2026-07-04T20:25:38Z").toSecsSinceEpoch();
        const IpodClockFileTimes context{correction, QTimeZone("America/Los_Angeles")};
        QVERIFY(timedFile(temp.path(), u"iPod_Control/iTunes/iTunesDB"_s, "invented", stamp));
        QVERIFY(timedFile(temp.path(), u"iPod_Control/Device/clock"_s, "invented", stamp));
        QVERIFY(
            timedFile(temp.path(), u"iPod_Control/iTunes/Play Counts"_s, countsBytes({}), stamp));
        const auto evidence = readIpodClockEvidence(temp.path(), context);
        QCOMPARE(evidence.database.toSecsSinceEpoch(), stamp);
        QCOMPARE(evidence.other.size(), 1);
        QCOMPARE(evidence.other.first().wallTime, fatClockTime(stamp, context));
        QCOMPARE(evidence.plays.size(), 1);
        QCOMPARE(evidence.plays.first().wallTime, fatClockTime(stamp, context));
    }

    void readerMtimeCountsWithoutDeltasAndIgnoresMalformedDates() {
        QTemporaryDir temp;
        const auto stamp = instant("2000-01-30T02:07:00Z").toSecsSinceEpoch();
        const auto name = u"iPod_Control/iTunes/Play Counts"_s;
        QVERIFY(timedFile(temp.path(), name, countsBytes({{0, 0, 1700000000, 0, 0}}), stamp));
        const IpodClockFileTimes context{0, QTimeZone::UTC};
        QCOMPARE(readIpodClockEvidence(temp.path(), context).plays.size(), 1);
        QVERIFY(timedFile(temp.path(), name, "bad header", stamp));
        QCOMPARE(readIpodClockEvidence(temp.path(), context).plays.size(), 1);
        QFile large(temp.filePath(name));
        QVERIFY(large.open(QIODevice::WriteOnly));
        QVERIFY(large.resize(32 * 1024 * 1024 + 1));
        large.close();
        QCOMPARE(readIpodClockEvidence(temp.path(), context).plays.size(), 1);
        const auto fifo = QFile::encodeName(temp.filePath(u"iPod_Control/Device/alarms"_s));
        QVERIFY(QDir(temp.path()).mkpath(u"iPod_Control/Device"_s));
        QCOMPARE(::mkfifo(fifo.constData(), 0600), 0);
        QVERIFY(readIpodClockEvidence(temp.path(), context).other.isEmpty());
    }

    void readerRefusesLinkedDirectories() {
        for (const auto &relative :
             {u"iPod_Control"_s, u"iPod_Control/iTunes"_s, u"iPod_Control/Device"_s}) {
            QTemporaryDir temp;
            const auto time = instant("2026-12-10T12:00:00Z").toSecsSinceEpoch();
            QVERIFY(timedFile(temp.path(), u"iPod_Control/iTunes/iTunesDB"_s, "invented", time));
            QVERIFY(timedFile(temp.path(), u"iPod_Control/Device/clock"_s, "invented", time));
            const auto directory = temp.filePath(relative);
            QVERIFY(QDir().rename(directory, directory + u"-real"_s));
            QVERIFY(QFile::link(directory + u"-real"_s, directory));
            const auto evidence =
                readIpodClockEvidence(temp.path(), IpodClockFileTimes{0, QTimeZone::UTC});
            QCOMPARE(evidence.database.isValid(), relative == u"iPod_Control/Device"_s);
            QCOMPARE(evidence.other.size(), relative == u"iPod_Control/iTunes"_s ? 1 : 0);
        }
    }

    void defaultReaderDiscoversNonFatWorkspace() {
        QTemporaryDir temp;
        // The assigned test workspace is disk-backed ext4/overlay, not an iPod mount.
        QVERIFY(timedFile(temp.path(), u"iPod_Control/iTunes/iTunesDB"_s, "invented", 1700000000));
        QVERIFY(!readIpodClockEvidence(temp.path()).database.isValid());
    }
};

QTEST_GUILESS_MAIN(IpodClockTest)
#include "tst_ipod_clock.moc"
