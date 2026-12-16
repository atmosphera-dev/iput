// SPDX-License-Identifier: GPL-3.0-or-later
#include "app-icon.h"

#include <QtTest>

using namespace Qt::StringLiterals;
using namespace iput::app;

class AppIconTest : public QObject {
    Q_OBJECT

private slots:
    void resourcePath();
    void launcherPath();
};

void AppIconTest::resourcePath() {
    QCOMPARE(iconResourcePath(u"plastic"_s, Qt::ColorScheme::Light, 16),
             u":/iput/icons/plastic-light/16.png"_s);
    QCOMPARE(iconResourcePath(u"plastic"_s, Qt::ColorScheme::Dark, 32),
             u":/iput/icons/plastic-dark/32.png"_s);
    QCOMPARE(iconResourcePath(u"neon"_s, Qt::ColorScheme::Dark, 48),
             u":/iput/icons/neon-dark/48.png"_s);
    QCOMPARE(iconResourcePath(u"neon"_s, Qt::ColorScheme::Light, 64),
             u":/iput/icons/neon-light/64.png"_s);
    QCOMPARE(iconResourcePath(u"drawing"_s, Qt::ColorScheme::Unknown, 128),
             u":/iput/icons/drawing-light/128.png"_s);
    QCOMPARE(iconResourcePath(u"drawing"_s, Qt::ColorScheme::Dark, 512),
             u":/iput/icons/drawing-dark/512.png"_s);
    QVERIFY(iconResourcePath(u"../invalid"_s, Qt::ColorScheme::Dark, 64).isEmpty());
    QVERIFY(iconResourcePath(u"plastic"_s, Qt::ColorScheme::Light, 1024).isEmpty());
}

void AppIconTest::launcherPath() {
    QCOMPARE(launcherIconPath(u"/data"_s, u"org.iput.IPut"_s, 512),
             u"/data/icons/hicolor/512x512/apps/org.iput.IPut.png"_s);
}

QTEST_GUILESS_MAIN(AppIconTest)
#include "tst_app_icon.moc"
