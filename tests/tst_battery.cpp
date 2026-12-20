// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/battery.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using namespace iput::core;
using namespace Qt::StringLiterals;

namespace {
bool writeAttribute(const QString &path, QByteArrayView value) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) &&
           file.write(value.data(), value.size()) == value.size();
}
} // namespace

class BatteryTest : public QObject {
    Q_OBJECT
private slots:
    void parseValues() {
        QCOMPARE(parsePowerSupplyValues(" 82\n", "Charging\n"),
                 (BatteryReading{82, BatteryState::Charging}));
        QCOMPARE(parsePowerSupplyValues("100", "Full"),
                 (BatteryReading{100, BatteryState::Charged}));
        QCOMPARE(parsePowerSupplyValues("0", "Discharging"),
                 (BatteryReading{0, BatteryState::Discharging}));
        for (const auto *status : {"Unknown", "Not charging", "", "Unexpected"})
            QCOMPARE(parsePowerSupplyValues("41", status),
                     (BatteryReading{41, BatteryState::Unknown}));
        for (const auto *capacity : {"", "-1", "101", "25%", "80.5", "4294967296", "7 2"}) {
            QCOMPARE(parsePowerSupplyValues(capacity, "Charging"),
                     (BatteryReading{-1, BatteryState::Charging}));
            QCOMPARE(parsePowerSupplyValues(capacity, ""), BatteryReading{});
        }
    }

    void readAttributes() {
        const QTemporaryDir root;
        QVERIFY(root.isValid());
        QCOMPARE(readSysfsBattery({}), BatteryReading{});
        QCOMPARE(readSysfsBattery(root.path()), BatteryReading{});
        // apple_mfi_fastcharge exposes only charge_type and scope.
        QVERIFY(writeAttribute(root.filePath(u"charge_type"_s), "Trickle\n"));
        QCOMPARE(readSysfsBattery(root.path()), BatteryReading{});
        QVERIFY(writeAttribute(root.filePath(u"capacity"_s), "82\n"));
        QCOMPARE(readSysfsBattery(root.path()), (BatteryReading{82, BatteryState::Unknown}));
        QVERIFY(writeAttribute(root.filePath(u"status"_s), "Charging\n"));
        QCOMPARE(readSysfsBattery(root.path()), (BatteryReading{82, BatteryState::Charging}));
        QVERIFY(writeAttribute(root.filePath(u"present"_s), "0\n"));
        QCOMPARE(readSysfsBattery(root.path()), BatteryReading{});

        const QTemporaryDir statusOnly;
        QVERIFY(statusOnly.isValid());
        QVERIFY(writeAttribute(statusOnly.filePath(u"status"_s), "Charging\n"));
        QCOMPARE(readSysfsBattery(statusOnly.path()), (BatteryReading{-1, BatteryState::Charging}));
    }

    void resolveOnlyMatchingSupply() {
        const QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto usb = root.filePath(u"devices/usb1/1-2"_s);
        const auto supply = usb + u"/1-2:1.1/hid/power_supply/ipod"_s;
        const auto neighbor = root.filePath(u"devices/usb1/1-20/power_supply/headphones"_s);
        const auto host = root.filePath(u"devices/platform/battery/BAT0"_s);
        const auto mains = usb + u"/power_supply/AC"_s;
        const auto power = root.filePath(u"class/power_supply"_s);
        QVERIFY(QDir().mkpath(power));
        for (const auto &path : {supply, host, neighbor, mains}) {
            QVERIFY(QDir().mkpath(path));
            QVERIFY(writeAttribute(path + u"/type"_s, path == mains ? "USB\n" : "Battery\n"));
        }
        QVERIFY(QFile::link(host, power + u"/BAT0"_s));
        QVERIFY(QFile::link(neighbor, power + u"/headphones"_s));
        QVERIFY(QFile::link(mains, power + u"/AC"_s));
        QVERIFY(findDevicePowerSupply(usb, power).isEmpty());
        QVERIFY(QFile::link(supply, power + u"/ipod"_s));
        QCOMPARE(findDevicePowerSupply(usb, power), supply);
        QVERIFY(findDevicePowerSupply({}, power).isEmpty());
        QVERIFY(findDevicePowerSupply(usb + u"-missing"_s, power).isEmpty());
        QVERIFY(findDevicePowerSupply(usb, power + u"-missing"_s).isEmpty());
        const auto other = usb + u"/power_supply/another-battery"_s;
        QVERIFY(QDir().mkpath(other));
        QVERIFY(writeAttribute(other + u"/type"_s, "Battery\n"));
        QVERIFY(QFile::link(other, power + u"/another-battery"_s));
        QVERIFY(findDevicePowerSupply(usb, power).isEmpty());
    }
};

QTEST_GUILESS_MAIN(BatteryTest)
#include "tst_battery.moc"
