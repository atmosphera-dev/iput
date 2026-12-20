// SPDX-License-Identifier: GPL-3.0-or-later
#include "app-icon.h"
#include "iput-dbus-contract.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QTemporaryDir>
#include <QtTest>

using namespace Qt::StringLiterals;
using namespace iput::app;

namespace {
const auto appId = QString::fromLatin1(iput::dbus::App);
}

class AppIconTest : public QObject {
    Q_OBJECT

private slots:
    void resourcePath();
    void packagedResources();
    void launcherPath();
    void variantName();
    void desktopEntry();
    void atomicDesktopUpdate();
    void preservesCustomizedDesktopEntry();
    void migrateLegacyLauncher_data();
    void migrateLegacyLauncher();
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
    QVERIFY(iconResourcePath(u"plastic"_s, Qt::ColorScheme::Light, 96).isEmpty());
}

void AppIconTest::packagedResources() {
    constexpr std::array sizes{16, 24, 32, 48, 64, 128, 256, 512, 1024};
    QCOMPARE(iconSizes, sizes);
    for (const auto &style : {u"plastic"_s, u"neon"_s, u"drawing"_s}) {
        for (const auto scheme : {Qt::ColorScheme::Light, Qt::ColorScheme::Dark}) {
            for (const auto size : sizes) {
                const auto path = iconResourcePath(style, scheme, size);
                const QImage image(path);
                QVERIFY2(!image.isNull(), qPrintable(path));
                QCOMPARE(image.size(), QSize(size, size));
            }
        }
    }
}

void AppIconTest::launcherPath() {
    QCOMPARE(launcherIconPath(u"/data"_s, appId, 512),
             u"/data/icons/hicolor/512x512/apps/io.github.alexindigo.IPut.png"_s);
}

void AppIconTest::variantName() {
    for (const auto &style : {u"plastic"_s, u"neon"_s, u"drawing"_s}) {
        const auto prefix = u"io.github.alexindigo.IPut-"_s + style + u'-';
        QCOMPARE(variantIconName(appId, style, Qt::ColorScheme::Light), prefix + u"light");
        QCOMPARE(variantIconName(appId, style, Qt::ColorScheme::Dark), prefix + u"dark");
        QCOMPARE(variantIconName(appId, style, Qt::ColorScheme::Unknown), prefix + u"light");
    }
    QVERIFY(variantIconName(appId, u"../invalid"_s, Qt::ColorScheme::Light).isEmpty());
}

void AppIconTest::desktopEntry() {
    QCOMPARE(userDesktopEntryPath(u"/data"_s, appId),
             u"/data/applications/io.github.alexindigo.IPut.desktop"_s);
    QFile installed(QString::fromUtf8(IPUT_TEST_DESKTOP_ENTRY));
    QVERIFY(installed.open(QIODevice::ReadOnly));
    const auto contents = installed.readAll();
    QVERIFY(contents.contains("\nIcon=io.github.alexindigo.IPut\n"));
    QVERIFY(contents.contains("\nX-IPut-Managed=true\n"));
    QCOMPARE(renderDesktopEntry(appId, {}), contents);
    auto expected = contents;
    expected.replace("\nIcon=io.github.alexindigo.IPut\n",
                     "\nIcon=io.github.alexindigo.IPut-neon-light\n");
    QCOMPARE(renderDesktopEntry(appId, u"io.github.alexindigo.IPut-neon-light"_s), expected);
}

void AppIconTest::atomicDesktopUpdate() {
    QTemporaryDir data;
    QVERIFY(data.isValid());
    const auto first = u"io.github.alexindigo.IPut-plastic-light"_s;
    const auto second = u"io.github.alexindigo.IPut-neon-dark"_s;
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

void AppIconTest::preservesCustomizedDesktopEntry() {
    QTemporaryDir data;
    QVERIFY(data.isValid());
    const auto path = userDesktopEntryPath(data.path(), appId);
    QVERIFY(QDir(data.path()).mkpath(u"applications"_s));
    const QByteArray original = "# user's launcher\r\n[Desktop Entry]\r\nName=Custom iPut\r\n"
                                "Name[fr]=Ma musique\r\nIcon=old-icon\r\nNoDisplay=true\r\n"
                                "Actions=Play;\r\n\r\n[Desktop Action Play]\r\nIcon=action-icon\r\n"
                                "X-IPut-Managed=true\r\nExec=custom-play";
    QFile entry(path);
    QVERIFY(entry.open(QIODevice::WriteOnly));
    QCOMPARE(entry.write(original), original.size());
    entry.close();
    const auto icon = u"io.github.alexindigo.IPut-neon-dark"_s;
    QCOMPARE(updateUserDesktopEntry(data.path(), appId, icon), IconFileUpdate::Updated);
    QVERIFY(entry.open(QIODevice::ReadOnly));
    auto expected = original;
    expected.replace("\r\nIcon=old-icon\r\n", "\r\nIcon=io.github.alexindigo.IPut-neon-dark\r\n");
    QCOMPARE(entry.readAll(), expected);
    entry.close();
    QCOMPARE(updateUserDesktopEntry(data.path(), appId, icon), IconFileUpdate::Unchanged);
}

void AppIconTest::migrateLegacyLauncher_data() {
    QTest::addColumn<QByteArray>("desktop");
    QTest::addColumn<bool>("managed");
    QTest::addColumn<QString>("preservedIcon");
    QTest::newRow("managed") << QByteArray("[Desktop Entry]\r\nIcon=org.iput.IPut\r\n"
                                           "X-IPut-Managed=true\r\n")
                             << true << QString{};
    QTest::newRow("unmanaged") << QByteArray("[Desktop Entry]\nName=Custom iPut\n"
                                             "[Desktop Action Custom]\nX-IPut-Managed=true\n")
                               << false << QString{};
    QTest::newRow("unmanaged-base-icon")
        << QByteArray("[Desktop Entry]\nIcon=org.iput.IPut\n") << false << u"org.iput.IPut"_s;
    QTest::newRow("unmanaged-variant-icon")
        << QByteArray("[Desktop Entry]\r\nIcon=org.iput.IPut-plastic-light\r\n") << false
        << u"org.iput.IPut-plastic-light"_s;
    QTest::newRow("unmanaged-absolute-icon")
        << QByteArray("[Desktop Entry]\nIcon=@DATA_HOME@/icons/hicolor/64x64/apps/"
                      "org.iput.IPut-plastic-light.png\n")
        << false << u"64x64/apps/org.iput.IPut-plastic-light.png"_s;
}

void AppIconTest::migrateLegacyLauncher() {
    QFETCH(QByteArray, desktop);
    QFETCH(bool, managed);
    QFETCH(QString, preservedIcon);
    QTemporaryDir data;
    QVERIFY(data.isValid());
    desktop.replace("@DATA_HOME@", data.path().toUtf8());
    const auto write = [](const QString &path, const QByteArray &content) {
        QFile file(path);
        return QDir().mkpath(QFileInfo(file).absolutePath()) && file.open(QIODevice::WriteOnly) &&
               file.write(content) == content.size();
    };
    const auto oldId = u"org.iput.IPut"_s;
    const auto oldEntry = userDesktopEntryPath(data.path(), oldId);
    const auto newEntry = userDesktopEntryPath(data.path(), appId);
    const auto oldIcon = launcherIconPath(data.path(), oldId, 16);
    const auto oldVariantName = oldId + u"-plastic-light"_s;
    const auto oldSmallVariant = launcherIconPath(data.path(), oldVariantName, 16);
    const auto oldVariant = launcherIconPath(data.path(), oldVariantName, 64);
    const auto newIcon = launcherIconPath(data.path(), appId, 16);
    const auto otherIcon = launcherIconPath(data.path(), u"other.app"_s, 16);
    QVERIFY(write(oldEntry, desktop));
    QVERIFY(write(newEntry, renderDesktopEntry(appId, {})));
    for (const auto &icon : {oldIcon, oldSmallVariant, oldVariant, newIcon, otherIcon})
        QVERIFY(write(icon, "png"));

    iput::app::migrateLegacyLauncher(data.path());
    QCOMPARE(QFileInfo::exists(oldEntry), !managed);
    if (!managed) {
        QFile entry(oldEntry);
        QVERIFY(entry.open(QIODevice::ReadOnly));
        QCOMPARE(entry.readAll(), desktop);
    }
    QCOMPARE(QFileInfo::exists(oldIcon), preservedIcon == oldId);
    QCOMPARE(QFileInfo::exists(oldSmallVariant), preservedIcon == oldVariantName);
    QCOMPARE(QFileInfo::exists(oldVariant),
             preservedIcon == oldVariantName ||
                 preservedIcon == u"64x64/apps/org.iput.IPut-plastic-light.png"_s);
    QVERIFY(QFileInfo::exists(newEntry));
    QVERIFY(QFileInfo::exists(newIcon));
    QVERIFY(QFileInfo::exists(otherIcon));
}

QTEST_GUILESS_MAIN(AppIconTest)
#include "tst_app_icon.moc"
