// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/device_look.h"

#include <QtTest/QtTest>

using namespace iput::core;
using namespace Qt::StringLiterals;

class DeviceLookTest : public QObject {
    Q_OBJECT

private slots:
    void selectsStockColorsByModel() {
        const DeviceLook silver = defaultLook(u"C293", {});
        QCOMPARE(silver.bodyColor, u"#C1BDC0"_s);
        QCOMPARE(silver.wheelColor, u"#D1D1D4"_s);
        const DeviceLook black = defaultLook(u"C297", {});
        QCOMPARE(black.bodyColor, u"#141316"_s);
        QCOMPARE(black.wheelColor, u"#161435"_s);
        QCOMPARE(defaultLook(u"xMC297", {}).bodyColor, black.bodyColor);
        QCOMPARE(defaultLook(u"MC293", {}).bodyColor, silver.bodyColor);
    }

    void usesRecognizedSerialSuffixOrIPutFallback() {
        QCOMPARE(defaultLook({}, u"ABC9ZS").bodyColor, u"#C1BDC0"_s);
        QCOMPARE(defaultLook(u"Unknown", u"abc9zu").bodyColor, u"#141316"_s);
        QCOMPARE(defaultLook(u"C293", u"ABC9ZU").bodyColor, u"#141316"_s);
        const DeviceLook unrecognized = defaultLook({}, {});
        QCOMPARE(unrecognized.bodyColor, u"#79C6EE"_s);
        QCOMPARE(unrecognized.wheelColor, u"#F7F9FB"_s);
    }

    void usesBodyForCenterAndEitherPartForAccent() {
        DeviceLook look = defaultLook(u"C293", {});
        QCOMPARE(look.accent, AccentChoice::Body);
        QCOMPARE(accentColor(look), look.bodyColor);
        look.accent = AccentChoice::Wheel;
        look.bodyColor = u"#79C6EE"_s;
        QCOMPARE(centerButtonColor(look), look.bodyColor);
        QCOMPARE(accentColor(look), look.wheelColor);
    }
};

QTEST_APPLESS_MAIN(DeviceLookTest)

#include "tst_device_look.moc"
