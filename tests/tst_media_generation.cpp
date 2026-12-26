// SPDX-License-Identifier: GPL-3.0-or-later
#include "files/media_generation.h"

#include <QTemporaryDir>
#include <QtTest>

using namespace iput::core;
using namespace Qt::StringLiterals;

class MediaGenerationTest : public QObject {
    Q_OBJECT
private slots:
    // A FAT remount synthesizes new inodes, st_dev follows the block device node and
    // ctime is not a change time: none of them may change the device identity.
    void deviceIdentityIgnoresInodeDeviceAndCtime() {
        const FileGeneration before{0x811, 42, 4096, 1700000000, 0, 1700000000, 0};
        const FileGeneration after{0x821, 9000, 4096, 1700000000, 500000000, 1800000000, 7};
        QVERIFY(!(before == after));
        const auto first = MountedFileGeneration::of(
            u"/run/media/user/IPOD"_s, u"/run/media/user/IPOD/iPod_Control/Music/F00/ABCD.mp3"_s,
            before);
        const auto second = MountedFileGeneration::of(
            u"/run/media/user/IPOD1"_s, u"/run/media/user/IPOD1/IPOD_CONTROL/music/f00/abcd.MP3"_s,
            after);
        QVERIFY(first && second);
        QCOMPARE(*first, *second);
        QCOMPARE(first->key(), second->key());
        QCOMPARE(first->path, u"ipod_control/music/f00/abcd.mp3"_s);
    }

    void deviceIdentityComparesMtimeAtFatGranularity_data() {
        QTest::addColumn<qint64>("size");
        QTest::addColumn<qint64>("mtime");
        QTest::addColumn<bool>("same");
        QTest::newRow("same 2 s slot") << qint64(4096) << qint64(1700000001) << true;
        QTest::newRow("next 2 s slot") << qint64(4096) << qint64(1700000002) << false;
        QTest::newRow("earlier slot") << qint64(4096) << qint64(1699999999) << false;
        QTest::newRow("new size") << qint64(4097) << qint64(1700000000) << false;
    }

    void deviceIdentityComparesMtimeAtFatGranularity() {
        QFETCH(qint64, size);
        QFETCH(qint64, mtime);
        QFETCH(bool, same);
        const auto mount = u"/mnt/ipod"_s, file = u"/mnt/ipod/iPod_Control/iTunes/iTunesDB"_s;
        const auto base = MountedFileGeneration::of(mount, file, {1, 1, 4096, 1700000000, 0, 0, 0});
        const auto other = MountedFileGeneration::of(mount, file, {1, 1, size, mtime, 0, 0, 0});
        QVERIFY(base && other);
        QCOMPARE(base->key() == other->key(), same);
        QCOMPARE(MountedFileGeneration::fatSeconds(-3), qint64(-4));
    }

    void recognizesTheSameDeviceFileWithoutItsPath() {
        const MountedFileGeneration planned{u"a.mp3"_s, 4096, 1700000000};
        QVERIFY(planned.sameFile({9, 9, 4096, 1700000001, 5, 8, 8}));
        QVERIFY(!planned.sameFile({9, 9, 4097, 1700000000, 0, 0, 0}));
        QVERIFY(!planned.sameFile({9, 9, 4096, 1700000002, 0, 0, 0}));
    }

    void onlyOlderFilesAreKnownByTheirIdentity() {
        const MountedFileGeneration file{u"a.mp3"_s, 4096, 1700000000};
        QVERIFY(file.settledAt(1700000003));
        QVERIFY(!file.settledAt(1700000002));
        QVERIFY(!file.settledAt(1600000000)); // Written "in the future" by another clock.
        QVERIFY(!file.settledAt(0));
    }

    void findsTheFileThatIsThereNow() {
        const QTemporaryDir mount;
        QVERIFY(mount.isValid());
        const auto path = mount.filePath(u"a.mp3"_s);
        QVERIFY(!MountedFileGeneration::find(mount.path(), path));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write("music") == 5 && file.flush());
        const auto found = MountedFileGeneration::find(mount.path(), path);
        QVERIFY(found);
        QCOMPARE(found->size, 5);
        QVERIFY(found->sameFile(*FileGeneration::read(path)));
        QVERIFY(file.write("!") == 1 && file.flush());
        QVERIFY(MountedFileGeneration::find(mount.path(), path) != found);
        QVERIFY(!MountedFileGeneration::find(mount.path(), mount.path()));
    }

    void deviceIdentityStaysInsideTheMount() {
        const FileGeneration file{1, 1, 1, 0, 0, 0, 0};
        QVERIFY(!MountedFileGeneration::of(u"/mnt/ipod"_s, u"/mnt/other/a.mp3"_s, file));
        QVERIFY(!MountedFileGeneration::of(u"/mnt/ipod"_s, u"/mnt/ipod"_s, file));
        QVERIFY(!MountedFileGeneration::of({}, u"/mnt/ipod/a.mp3"_s, file));
    }
};

QTEST_GUILESS_MAIN(MediaGenerationTest)
#include "tst_media_generation.moc"
