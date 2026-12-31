// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/ipod_clock_command.h"

#include <QtTest>

using namespace iput::core;

class IpodClockCommandTest : public QObject {
    Q_OBJECT
private slots:
    void exactBytes_data() {
        QTest::addColumn<int>("year");
        QTest::addColumn<int>("day");
        QTest::addColumn<int>("offset");
        QTest::addColumn<int>("summer");
        QTest::addColumn<QByteArray>("hex");
        QTest::newRow("winter-west")
            << 2026 << 0 << -28800 << 0 << QByteArray("07ea0000e003040500000000");
        QTest::newRow("summer-west")
            << 2026 << 180 << -25200 << 1 << QByteArray("07ea00b4e403040501000000");
        QTest::newRow("half-hour-east")
            << 2026 << 1 << 19800 << 0 << QByteArray("07ea00011603040500000000");
        QTest::newRow("quarter-hour-east")
            << 2026 << 1 << 20700 << 0 << QByteArray("07ea00011703040500000000");
        QTest::newRow("leap-last-day")
            << 2024 << 365 << 0 << 0 << QByteArray("07e8016d0003040500000000");
    }

    void exactBytes() {
        QFETCH(int, year);
        QFETCH(int, day);
        QFETCH(int, offset);
        QFETCH(int, summer);
        QFETCH(QByteArray, hex);
        std::tm local{};
        local.tm_year = year - 1900;
        local.tm_yday = day;
        local.tm_hour = 3;
        local.tm_min = 4;
        local.tm_sec = 5;
        local.tm_gmtoff = offset;
        local.tm_isdst = summer;
        const auto command = ipodClockCommand(local);
        QVERIFY(command);
        QCOMPARE(QByteArray(reinterpret_cast<const char *>(command->payload.data()), 12),
                 QByteArray::fromHex(hex));
        QCOMPARE(QByteArray(reinterpret_cast<const char *>(command->cdb.data()), 10),
                 QByteArray::fromHex("3b01000c000000000c00"));
    }

    void invalidLocalTime() {
        std::tm valid{};
        valid.tm_year = 126;
        QVERIFY(ipodClockCommand(valid));
        for (int field = 0; field < 9; ++field) {
            auto value = valid;
            switch (field) {
            case 0:
                value.tm_year = -1900;
                break;
            case 1:
                value.tm_year = 65536 - 1900;
                break;
            case 2:
                value.tm_yday = -1;
                break;
            case 3:
                value.tm_yday = 365;
                break; // Not a leap year.
            case 4:
                value.tm_hour = 24;
                break;
            case 5:
                value.tm_min = 60;
                break;
            case 6:
                value.tm_sec = 61;
                break;
            case 7:
                value.tm_gmtoff = 901;
                break;
            case 8:
                value.tm_isdst = -1;
                break;
            }
            QVERIFY(!ipodClockCommand(value));
        }
        valid.tm_gmtoff = 128 * 900;
        QVERIFY(!ipodClockCommand(valid));
        valid.tm_gmtoff = -129 * 900;
        QVERIFY(!ipodClockCommand(valid));
        valid.tm_gmtoff = 0;
        valid.tm_hour = -1;
        QVERIFY(!ipodClockCommand(valid));
        valid.tm_hour = 0;
        valid.tm_min = -1;
        QVERIFY(!ipodClockCommand(valid));
        valid.tm_min = 0;
        valid.tm_sec = -1;
        QVERIFY(!ipodClockCommand(valid));
    }
};

QTEST_GUILESS_MAIN(IpodClockCommandTest)
#include "tst_ipod_clock_command.moc"
