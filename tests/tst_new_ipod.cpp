// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/new_ipod.h"
#include "device/device_identity.h"
#include "device/gpod_database.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using namespace Qt::StringLiterals;
using namespace iput::core;

namespace {
const auto guid = u"000A27000000F00D"_s;
bool put(const QString &path, const QByteArray &bytes) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
        return false;
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
} // namespace

class NewIpodTest : public QObject {
    Q_OBJECT
private slots:
    void classification_data() {
        QTest::addColumn<QString>("file");
        QTest::addColumn<DeviceDatabaseState>("expected");
        QTest::newRow("empty") << QString{} << DeviceDatabaseState::New;
        QTest::newRow("media") << u"iPod_Control/Music/F00/track.mp3"_s
                               << DeviceDatabaseState::DatabaseMissing;
        QTest::newRow("lowercase-media")
            << u"ipod_control/music/f00/track.MP3"_s << DeviceDatabaseState::DatabaseMissing;
        QTest::newRow("database") << u"iPod_Control/iTunes/iTunesDB"_s
                                  << DeviceDatabaseState::DatabaseUnreadable;
        QTest::newRow("mixed-database")
            << u"IPOD_CONTROL/ITUNES/itunesdb"_s << DeviceDatabaseState::DatabaseUnreadable;
        QTest::newRow("compressed")
            << u"iPod_Control/iTunes/iTunesCDB"_s << DeviceDatabaseState::DatabaseUnreadable;
        QTest::newRow("mixed-compressed")
            << u"ipod_control/itunes/ItUnEsCdB"_s << DeviceDatabaseState::DatabaseUnreadable;
    }
    void classification() {
        QFETCH(QString, file);
        QFETCH(DeviceDatabaseState, expected);
        const QTemporaryDir tree;
        QVERIFY(tree.isValid());
        if (!file.isEmpty())
            QVERIFY(put(tree.filePath(file), "not a database"));
        QCOMPARE(classifyDeviceDatabase(tree.path()), expected);
    }
    void initializesAndRereads() {
        const QTemporaryDir tree;
        QVERIFY(tree.isValid());
        QVERIFY(QDir(tree.path()).mkpath(u"iPod_Control/Device"_s));
        QFile fixture(QFINDTESTDATA("fixtures/SysInfoExtended"));
        QVERIFY(fixture.open(QIODevice::ReadOnly));
        const auto raw = fixture.readAll();
        QCOMPARE(writeIdentityFiles(tree.path(), raw, parseIdentity(raw, guid)), QString{});
        const auto result = initializeNewIpod(tree.path(), guid, u"My new iPod"_s);
        QCOMPARE(result.failure, InitializeIpodFailure::None);
        QCOMPARE(classifyDeviceDatabase(tree.path()), DeviceDatabaseState::Ok);
        GpodDatabase database;
        QCOMPARE(database.open(tree.path()), QString{});
        QVERIFY(database.tracks().isEmpty());
        QVERIFY(database.playlists().first().master);
        QCOMPARE(database.playlists().first().name, u"My new iPod"_s);
    }
    void refusesDatabaseAppearingAtWrite() {
        const QTemporaryDir tree;
        QVERIFY(tree.isValid());
        QVERIFY(QDir(tree.path()).mkpath(u"iPod_Control/Device"_s));
        QFile fixture(QFINDTESTDATA("fixtures/SysInfoExtended"));
        QVERIFY(fixture.open(QIODevice::ReadOnly));
        const auto raw = fixture.readAll();
        QCOMPARE(writeIdentityFiles(tree.path(), raw, parseIdentity(raw, guid)), QString{});
        const auto db = tree.filePath(u"iPod_Control/iTunes/ITUNESDB"_s);
        const auto result = initializeNewIpod(tree.path(), guid, u"My iPod"_s,
                                              [&] { return put(db, "must not replace"); });
        QCOMPARE(result.failure, InitializeIpodFailure::NotNew);
        QFile existing(db);
        QVERIFY(existing.open(QIODevice::ReadOnly));
        QCOMPARE(existing.readAll(), QByteArray("must not replace"));
    }
    void refusesMediaWithoutDatabase() {
        const QTemporaryDir tree;
        QVERIFY(put(tree.filePath(u"iPod_Control/Music/F00/track.mp3"_s), "media"));
        const auto result = initializeNewIpod(tree.path(), guid, u"My iPod"_s);
        QCOMPARE(result.failure, InitializeIpodFailure::NotNew);
        QCOMPARE(result.state, DeviceDatabaseState::DatabaseMissing);
        QVERIFY(!QFileInfo::exists(tree.filePath(u"iPod_Control/iTunes"_s)));
    }
    void refusesMissingExtendedGuid() {
        const QTemporaryDir tree;
        QVERIFY(put(tree.filePath(u"iPod_Control/Device/SysInfo"_s), "ModelNumStr: MC297\n"));
        QCOMPARE(initializeNewIpod(tree.path(), guid, u"My iPod"_s).failure,
                 InitializeIpodFailure::Identity);
        QCOMPARE(classifyDeviceDatabase(tree.path()), DeviceDatabaseState::New);
    }
    void emptyMusicDirectoriesAreNew() {
        const QTemporaryDir tree;
        QVERIFY(QDir(tree.path()).mkpath(u"ipod_control/music/F00"_s));
        QCOMPARE(classifyDeviceDatabase(tree.path()), DeviceDatabaseState::New);
    }
    void initializesBlankVolumeFromProbe() {
        const QTemporaryDir tree;
        QFile fixture(QFINDTESTDATA("fixtures/SysInfoExtended"));
        QVERIFY(fixture.open(QIODevice::ReadOnly));
        QCOMPARE(initializeNewIpod(tree.path(), guid, u"My iPod"_s, {}, fixture.readAll()).failure,
                 InitializeIpodFailure::None);
        QCOMPARE(classifyDeviceDatabase(tree.path()), DeviceDatabaseState::Ok);
    }
    void refusesUnsafeArtworkDirectory() {
        const QTemporaryDir tree, elsewhere;
        QVERIFY(QDir(tree.path()).mkpath(u"iPod_Control"_s));
        QVERIFY(QFile::link(elsewhere.path(), tree.filePath(u"iPod_Control/Artwork"_s)));
        QCOMPARE(initializeNewIpod(tree.path(), guid, u"My iPod"_s).failure,
                 InitializeIpodFailure::Layout);
        QVERIFY(
            QDir(elsewhere.path()).entryList(QDir::NoDotAndDotDot | QDir::AllEntries).isEmpty());
    }
};
QTEST_GUILESS_MAIN(NewIpodTest)
#include "tst_new_ipod.moc"
