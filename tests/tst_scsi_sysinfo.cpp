// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/scsi_sysinfo.h"
#include "device/device_failure.h"

#include <QTemporaryFile>
#include <QtTest>

using namespace iput::core;

class ScsiSysInfoTest : public QObject {
    Q_OBJECT

private slots:
    void pageOrderAndTerminator();
    void invalidLists();
    void rawPayload();
    void invalidPayloads();
    void rejectsNonBlockPaths();
};

void ScsiSysInfoTest::pageOrderAndTerminator() {
    const auto pages = parseVpdPageList(QByteArray::fromHex("00c00004c3c20000ffff"));
    QVERIFY(pages);
    QCOMPARE(*pages, (QList<quint8>{0xc3, 0xc2}));
}

void ScsiSysInfoTest::invalidLists() {
    QVERIFY(!parseVpdPageList(QByteArray::fromHex("00c000")));
    QVERIFY(!parseVpdPageList(QByteArray::fromHex("00c10101c2")));
    QVERIFY(!parseVpdPageList(QByteArray::fromHex("00c00101c2")));
    QVERIFY(!parseVpdPageList(QByteArray::fromHex("00c0000100")));
    QVERIFY(!parseVpdPageList(QByteArray::fromHex("00c00002c2c2")));
    QVERIFY(!parseVpdPageList(QByteArray::fromHex("00c00001c1")));
}

void ScsiSysInfoTest::rawPayload() {
    const auto bytes =
        concatenateVpdPayloads({0xc2, 0xc3}, {QByteArray::fromHex("00c200033c00ffaaaa"),
                                              QByteArray::fromHex("00c300023e0a")});
    QVERIFY(bytes);
    QCOMPARE(*bytes, QByteArray::fromHex("3c00ff3e0a"));
}

void ScsiSysInfoTest::invalidPayloads() {
    const auto c2 = QByteArray::fromHex("00c200013c");
    QVERIFY(!concatenateVpdPayloads({0xc2, 0xc3}, {c2}));
    QVERIFY(!concatenateVpdPayloads({0xc2}, {QByteArray::fromHex("00c200023c")}));
    QVERIFY(!concatenateVpdPayloads({0xc3}, {c2}));
    QVERIFY(!concatenateVpdPayloads({0xc2}, {QByteArray::fromHex("00c20000")}));
}

void ScsiSysInfoTest::rejectsNonBlockPaths() {
    QTemporaryFile file;
    QVERIFY(file.open());
    const auto result = readSysInfoExtended(file.fileName());
    QVERIFY(result.bytes.isEmpty());
    QCOMPARE(result.error,
             iput::core::deviceFailureKey(iput::core::DeviceFailure::IdentityUnavailable));
    QVERIFY(!readSysInfoExtended(QStringLiteral("relative")).error.isEmpty());
}

QTEST_GUILESS_MAIN(ScsiSysInfoTest)
#include "tst_scsi_sysinfo.moc"
