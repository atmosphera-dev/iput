// SPDX-License-Identifier: GPL-3.0-or-later
#include "app-icon.h"

#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>

using namespace Qt::StringLiterals;
using namespace iput::app;

class AppIconTest : public QObject {
    Q_OBJECT

private slots:
    void resourcePath();
    void launcherPath();
    void variantName();
    void desktopEntry();
    void atomicDesktopUpdate();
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

void AppIconTest::variantName() {
    for (const auto &style : {u"plastic"_s, u"neon"_s, u"drawing"_s}) {
        const auto prefix = u"org.iput.IPut-"_s + style + u'-';
        QCOMPARE(variantIconName(u"org.iput.IPut"_s, style, Qt::ColorScheme::Light),
                 prefix + u"light");
        QCOMPARE(variantIconName(u"org.iput.IPut"_s, style, Qt::ColorScheme::Dark),
                 prefix + u"dark");
        QCOMPARE(variantIconName(u"org.iput.IPut"_s, style, Qt::ColorScheme::Unknown),
                 prefix + u"light");
    }
    QVERIFY(variantIconName(u"org.iput.IPut"_s, u"../invalid"_s, Qt::ColorScheme::Light).isEmpty());
}

void AppIconTest::desktopEntry() {
    const auto appId = u"org.iput.IPut"_s;
    QCOMPARE(userDesktopEntryPath(u"/data"_s, appId),
             u"/data/applications/org.iput.IPut.desktop"_s);
    QFile installed(QString::fromUtf8(IPUT_TEST_DESKTOP_ENTRY));
    QVERIFY(installed.open(QIODevice::ReadOnly));
    const auto contents = installed.readAll();
    QVERIFY(contents.contains("\nIcon=org.iput.IPut\n"));
    QCOMPARE(renderDesktopEntry(appId, {}), contents);
    auto expected = contents;
    expected.replace("\nIcon=org.iput.IPut\n", "\nIcon=org.iput.IPut-neon-light\n");
    QCOMPARE(renderDesktopEntry(appId, u"org.iput.IPut-neon-light"_s), expected);
}

void AppIconTest::atomicDesktopUpdate() {
    QTemporaryDir data;
    QVERIFY(data.isValid());
    const auto appId = u"org.iput.IPut"_s;
    const auto first = u"org.iput.IPut-plastic-light"_s;
    const auto second = u"org.iput.IPut-neon-dark"_s;
    const auto path = userDesktopEntryPath(data.path(), appId);
    QCOMPARE(updateUserDesktopEntry(data.path(), appId, first), IconFileUpdate::Updated);
    QFile oldReader(path);
    QVERIFY(oldReader.open(QIODevice::ReadOnly));
    QCOMPARE(updateUserDesktopEntry(data.path(), appId, second), IconFileUpdate::Updated);
    // An already-open reader sees the whole old entry, not an in-place edit.
    QCOMPARE(oldReader.readAll(), renderDesktopEntry(appId, first));
    QFile newReader(path);
    QVERIFY(newReader.open(QIODevice::ReadOnly));
    QCOMPARE(newReader.readAll(), renderDesktopEntry(appId, second));
    const auto timestamp = QDateTime::fromSecsSinceEpoch(1234567890, QTimeZone::UTC);
    QVERIFY(newReader.setFileTime(timestamp, QFileDevice::FileModificationTime));
    newReader.close();
    QCOMPARE(QFileInfo(path).lastModified(), timestamp);
    QCOMPARE(updateUserDesktopEntry(data.path(), appId, second), IconFileUpdate::Unchanged);
    QCOMPARE(QFileInfo(path).lastModified(), timestamp);
}

QTEST_GUILESS_MAIN(AppIconTest)
#include "tst_app_icon.moc"
