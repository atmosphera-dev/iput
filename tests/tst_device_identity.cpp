// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/device_identity.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using namespace iput::core;

namespace {

using namespace Qt::StringLiterals;
const QString guid = u"000A27000000F00D"_s;

QByteArray plist(const QByteArray &fields) {
    return "<plist version=\"1.0\"><dict>\n" + fields + "\n</dict></plist>\n";
}

QByteArray nativeIdentity() {
    return plist("<key>AlbumArt</key><array><key>1069</key><dict>"
                 "<key>FireWireGUID</key><string>0000000000000000</string></dict></array>"
                 "<!-- <key>FireWireGUID</key><string>0000000000000000</string> -->"
                 "<key>FireWireGUID</key>\n<string>0x000a27000000f00d</string>"
                 "<key>SerialNumber</key><string>FAKE00009ZU</string>"
                 "<key>DBVersion</key><integer>3</integer>");
}

QByteArray readFile(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

bool putFile(const QString &path, const QByteArray &data) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.flush();
}

} // namespace

class DeviceIdentityTest : public QObject {
    Q_OBJECT

private slots:
    void volumeHealth_data();
    void volumeHealth();
    void readsMalformedPlistShape();
    void readsExplicitModel();
    void gateRejectsMissingInvalidOrDifferentGuid();
    void storesOriginalAndRepairsOnlyIdentityKeys();
    void noWritesWithoutExtendedGuid();
    void readsAndPreservesDeviceFiles();
};

void DeviceIdentityTest::volumeHealth_data() {
    QTest::addColumn<QByteArray>("raw");
    QTest::addColumn<VolumeHealth>("expected");
    QTest::newRow("corrupt-fat32") << plist("<key>VolumeFormat</key><string>FAT32</string>"
                                            "<key>CorruptDataPartition</key><true/>")
                                   << VolumeHealth::Corrupt;
    QTest::newRow("corrupt-unknown") << plist("<key>VolumeFormat</key><string>Unknown</string>"
                                              "<key>CorruptDataPartition</key><true/>")
                                     << VolumeHealth::Corrupt;
    QTest::newRow("corrupt-without-format")
        << plist("<key>CorruptDataPartition</key><true/>") << VolumeHealth::Corrupt;
    QTest::newRow("blank") << plist("<key>VolumeFormat</key><string> \n </string>")
                           << VolumeHealth::NotReported;
    QTest::newRow("fat32") << plist("<key>VolumeFormat</key><string> FAT32\n</string>"
                                    "<key>CorruptDataPartition</key><false/>")
                           << VolumeHealth::Ok;
    QTest::newRow("unknown") << plist("<key>VolumeFormat</key><string>Unknown</string>")
                             << VolumeHealth::WrongFormat;
    QTest::newRow("hfs") << plist("<key>VolumeFormat</key><string>HFS+</string>")
                         << VolumeHealth::WrongFormat;
    QTest::newRow("case-sensitive")
        << plist("<key>VolumeFormat</key><string>fat32</string>") << VolumeHealth::WrongFormat;
    QTest::newRow("nested-ignored")
        << plist("<key>Other</key><dict><key>CorruptDataPartition</key><true/>"
                 "<key>VolumeFormat</key><string>HFS+</string></dict>")
        << VolumeHealth::NotReported;
    QTest::newRow("boolean-not-string")
        << plist("<key>CorruptDataPartition</key><string>true</string>"
                 "<key>VolumeFormat</key><string>FAT32</string>")
        << VolumeHealth::Ok;
    QTest::newRow("format-not-string")
        << plist("<key>VolumeFormat</key><integer>32</integer>") << VolumeHealth::NotReported;
    QTest::newRow("padding") << (plist("<key>VolumeFormat</key><string>FAT32</string>") +
                                 QByteArray(4, '\0'))
                             << VolumeHealth::Ok;
    QTest::newRow("empty") << QByteArray{} << VolumeHealth::NotReported;
    QTest::newRow("garbage") << QByteArray("garbage") << VolumeHealth::NotReported;
    QTest::newRow("truncated") << QByteArray("<plist><dict><key>CorruptDataPartition</key><true/>")
                               << VolumeHealth::NotReported;
    QTest::newRow("trailing-garbage")
        << (plist("<key>CorruptDataPartition</key><true/>") + "garbage")
        << VolumeHealth::NotReported;
    QFile fixture(QFINDTESTDATA("fixtures/SysInfoExtended"));
    QVERIFY(fixture.open(QIODevice::ReadOnly));
    QTest::newRow("committed-fixture") << fixture.readAll() << VolumeHealth::NotReported;
}

void DeviceIdentityTest::volumeHealth() {
    QFETCH(QByteArray, raw);
    QFETCH(VolumeHealth, expected);
    const auto original = raw;
    QCOMPARE(parseVolumeHealth(raw), expected);
    QCOMPARE(raw, original);
}

void DeviceIdentityTest::readsMalformedPlistShape() {
    const auto byId = u"/dev/disk/by-id/usb-Apple_iPod_000a27000000f00d-0:0"_s;
    const auto id = parseIdentity(nativeIdentity(), byId);
    QVERIFY(id.hasFireWireGuid());
    QCOMPARE(id.guid, guid);
    QCOMPARE(id.fireWireGuid, guid);
    QCOMPARE(id.serial, u"FAKE00009ZU"_s);
    QCOMPARE(id.modelNumber, u"MC297"_s);
    QCOMPARE(id.databaseVersion, 3);
}

void DeviceIdentityTest::readsExplicitModel() {
    const auto id = parseIdentity(plist("<key>ModelNumber</key><string>xMC293</string>"));
    QCOMPARE(id.modelNumber, u"MC293"_s);
    QVERIFY(!id.hasFireWireGuid());
}

void DeviceIdentityTest::gateRejectsMissingInvalidOrDifferentGuid() {
    const auto usbOnly = parseIdentity({}, guid);
    QCOMPARE(usbOnly.guid, guid);
    QVERIFY(!usbOnly.hasFireWireGuid());
    QVERIFY(!parseIdentity(nativeIdentity(), u"000A27000000F00E"_s).hasFireWireGuid());
    QVERIFY(!parseIdentity(plist("<key>FireWireGUID</key><string>+000A27000000F00</string>"))
                 .hasFireWireGuid());
    QVERIFY(!parseIdentity(plist("<key>FireWireGUID</key><string>000A27000000F00D</string>"
                                 "<key>FireWireGUID</key><string>000A27000000F00E</string>"))
                 .hasFireWireGuid());
}

void DeviceIdentityTest::storesOriginalAndRepairsOnlyIdentityKeys() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir root(temp.path());
    QVERIFY(root.mkpath(u"iPod_Control/Device"_s));
    const auto plain = root.filePath(u"iPod_Control/Device/SysInfo"_s);
    const auto extended = root.filePath(u"iPod_Control/Device/SysInfoExtended"_s);
    QVERIFY(putFile(plain, "Keep: odd spacing \r\nModelNumStr: outdated\r\n"));
    const auto raw = nativeIdentity() + QByteArray(1, '\0');
    const auto identity = parseIdentity(raw, guid);
    QCOMPARE(writeIdentityFiles(temp.path(), raw, identity), QString{});
    QCOMPARE(readFile(extended), raw);
    QCOMPARE(readFile(plain), QByteArray("Keep: odd spacing \r\nModelNumStr: MC297\r\n"
                                         "FirewireGuid: 0x000A27000000F00D\n"
                                         "pszSerialNumber: FAKE00009ZU\n"));
    const QByteArray sameValues("ModelNumStr:   MC297\nFirewireGuid: 0x000A27000000F00D\n"
                                "pszSerialNumber: FAKE00009ZU");
    QVERIFY(putFile(plain, sameValues));
    QCOMPARE(writeIdentityFiles(temp.path(), raw, identity), QString{});
    QCOMPARE(readFile(plain), sameValues);
}

void DeviceIdentityTest::noWritesWithoutExtendedGuid() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir root(temp.path());
    QVERIFY(root.mkdir(u"iPod_Control"_s));
    const auto raw = plist("<key>SerialNumber</key><string>FAKE00009ZU</string>");
    QVERIFY(!writeIdentityFiles(temp.path(), raw, parseIdentity(raw, guid)).isEmpty());
    QVERIFY(!root.exists(u"iPod_Control/Device"_s));
}

void DeviceIdentityTest::readsAndPreservesDeviceFiles() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir root(temp.path());
    QVERIFY(root.mkpath(u"iPod_Control/Device"_s));
    const auto plain = root.filePath(u"iPod_Control/Device/SysInfo"_s);
    const auto extended = root.filePath(u"iPod_Control/Device/SysInfoExtended"_s);
    const QByteArray original("ModelNumStr: xMC297\nSerialNumber: SERIAL9ZU\n"
                              "FirewireGuid: 000A27000000F00D\nKeep: extra\n");
    QVERIFY(putFile(plain, original));
    QVERIFY(!readDeviceFileIdentity(temp.path()).error.isEmpty());
    const auto xml = plist("<key>DBVersion</key><integer>3</integer>"
                           "<key>CorruptDataPartition</key><true/>"
                           "<key>VolumeFormat</key><string>HFS+</string>"
                           "<key>FireWireGUID</key><string>000A27000000F00D</string>");
    QVERIFY(putFile(extended, xml));
    const auto capture = readDeviceFileIdentity(temp.path());
    QCOMPARE(capture.error, QString{});
    QCOMPARE(capture.identity.guid, guid);
    QCOMPARE(capture.identity.serial, u"SERIAL9ZU"_s);
    QCOMPARE(capture.identity.modelNumber, u"MC297"_s);
    QCOMPARE(capture.extended, xml);
    QCOMPARE(readFile(plain), original);
    QVERIFY(!prepareDeviceFileIdentity(temp.path(), u"000A27000000F00E"_s).isEmpty());
    QCOMPARE(readFile(plain), original);
    QCOMPARE(prepareDeviceFileIdentity(temp.path(), guid), QString{});
    QCOMPARE(readFile(extended), xml);
    QVERIFY(readFile(plain).contains("pszSerialNumber: SERIAL9ZU\n"));
    QVERIFY(readFile(plain).contains("Keep: extra\n"));
    const auto bad = plist("<key>SerialNumber</key><string>FAKE00009ZU</string>");
    QVERIFY(putFile(extended, bad));
    const auto previouslySeeded = readFile(plain);
    QVERIFY(!prepareDeviceFileIdentity(temp.path(), guid).isEmpty());
    QCOMPARE(readFile(plain), previouslySeeded);
    QCOMPARE(readFile(extended), bad);
}

QTEST_GUILESS_MAIN(DeviceIdentityTest)
#include "tst_device_identity.moc"
