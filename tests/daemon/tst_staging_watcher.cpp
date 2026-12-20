// SPDX-License-Identifier: GPL-3.0-or-later
#include "staging-watcher.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using namespace iput::daemon;
using namespace Qt::StringLiterals;

class StagingWatcherTest : public QObject {
    Q_OBJECT

private slots:
    void reportsOnlyChangedPaths();
    void reArmsAfterTopologyChange();
    void watchFailureCallsForFullScan();
    void failedScanCallsForFullScan();
    void queueOverflowCallsForFullScan();
};

static bool touch(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::Append) && file.write("x", 1) == 1 && file.flush();
}

void StagingWatcherTest::reportsOnlyChangedPaths() {
    const QTemporaryDir root;
    QVERIFY(root.isValid());
    const QDir dir(root.path());
    QVERIFY(dir.mkpath(u"Music/Artist/Album"_s));
    QVERIFY(dir.mkpath(u"Music Videos/Artist"_s));
    QVERIFY(touch(dir.filePath(u"Music/untouched.mp3"_s)));
    StagingWatcher watcher;
    QVERIFY(!watcher.beginScan(root.path()));
    const auto added = u"Music/Artist/Album/new.mp3"_s;
    const auto video = u"Music Videos/Artist/clip.mp4"_s;
    QVERIFY(touch(dir.filePath(added)));
    QCOMPARE(watcher.beginScan(root.path()).value_or(QSet<QString>{}), QSet<QString>{added});
    QVERIFY(touch(dir.filePath(video)));
    QVERIFY(QFile::remove(dir.filePath(added)));
    const QSet<QString> changed{added, video};
    QCOMPARE(watcher.beginScan(root.path()).value_or(QSet<QString>{}), changed);
    const auto unchanged = watcher.beginScan(root.path());
    QVERIFY(unchanged && unchanged->isEmpty());
}

void StagingWatcherTest::reArmsAfterTopologyChange() {
    const QTemporaryDir root;
    QVERIFY(root.isValid());
    const QDir dir(root.path());
    StagingWatcher watcher;
    QVERIFY(!watcher.beginScan(root.path()));
    QVERIFY(dir.mkpath(u"Music/new"_s));
    const auto path = u"Music/new/track.mp3"_s;
    QVERIFY(touch(dir.filePath(path)));
    QVERIFY(!watcher.beginScan(root.path()));
    QVERIFY(touch(dir.filePath(path)));
    QCOMPARE(watcher.beginScan(root.path()).value_or(QSet<QString>{}), QSet<QString>{path});
}

void StagingWatcherTest::watchFailureCallsForFullScan() {
    const QTemporaryDir root;
    QVERIFY(root.isValid());
    const QDir dir(root.path());
    QVERIFY(touch(dir.filePath(u"Music"_s))); // IN_ONLYDIR rejects this watch.
    StagingWatcher watcher;
    QVERIFY(!watcher.beginScan(root.path()));
    QVERIFY(!watcher.beginScan(root.path()));
    QVERIFY(QFile::remove(dir.filePath(u"Music"_s)));
    QVERIFY(dir.mkdir(u"Music"_s));
    QVERIFY(!watcher.beginScan(root.path()));
    QVERIFY(watcher.beginScan(root.path()).has_value());
}

void StagingWatcherTest::failedScanCallsForFullScan() {
    const QTemporaryDir root;
    QVERIFY(root.isValid());
    StagingWatcher watcher;
    QVERIFY(!watcher.beginScan(root.path()));
    QVERIFY(watcher.beginScan(root.path()).has_value());
    watcher.scanFailed();
    QVERIFY(!watcher.beginScan(root.path()));
    QVERIFY(watcher.beginScan(root.path()).has_value());
}

void StagingWatcherTest::queueOverflowCallsForFullScan() {
    const QTemporaryDir root;
    QVERIFY(root.isValid());
    const QDir dir(root.path());
    QVERIFY(dir.mkdir(u"Music"_s));
    QFile limit(u"/proc/sys/fs/inotify/max_queued_events"_s);
    QVERIFY(limit.open(QIODevice::ReadOnly));
    const int maxEvents = limit.readAll().trimmed().toInt();
    QVERIFY(maxEvents > 0);
    StagingWatcher watcher;
    QVERIFY(!watcher.beginScan(root.path()));
    QVERIFY(watcher.beginScan(root.path()).has_value());
    const auto relative = u"Music/track.mp3"_s;
    const auto path = dir.filePath(relative);
    // Create, write, close and unlink each time: successive events can't coalesce.
    for (int i = 0; i <= maxEvents / 4; ++i) {
        QVERIFY(touch(path));
        QVERIFY(QFile::remove(path));
    }
    QVERIFY(!watcher.beginScan(root.path()));
    QVERIFY(touch(path));
    QCOMPARE(watcher.beginScan(root.path()).value_or(QSet<QString>{}), QSet<QString>{relative});
}

QTEST_GUILESS_MAIN(StagingWatcherTest)
#include "tst_staging_watcher.moc"
