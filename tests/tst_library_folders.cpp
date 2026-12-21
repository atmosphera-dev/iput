// SPDX-License-Identifier: GPL-3.0-or-later
#include "app-icon.h"
#include "app-session.h"
#include "accent-bridge.h"
#include "browser-model.h"
#include "chooser-bridge.h"
#include "choices.h"
#include "device-artwork.h"
#include "device-handle.h"
#include "fixture.h"
#include "iput-dbus-contract.h"
#include "preview-player.h"
#include "qml-warning-test.h"
#include "settings-bridge.h"

#include <QDBusMetaType>
#include <QDesktopServices>
#include <QDir>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlAbstractUrlInterceptor>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QtQuickTest/quicktest.h>
#include <QScopeGuard>
#include <QtTest>
#include <memory>

using namespace Qt::StringLiterals;
using iput::app::AppIcon;

namespace {
constexpr int railWidth = 76; // Theme.railWidth: Settings sits beside the rail

class AppFiles : public QQmlAbstractUrlInterceptor {
    QUrl intercept(const QUrl &url, DataType) override {
        const auto path = url.path();
        if (url.scheme() == u"qrc") {
            constexpr QLatin1StringView modulePath("/qt/qml/IPut/App/");
            if (path.startsWith(modulePath))
                return QUrl::fromLocalFile(
                    u"%1/IPut/App/%2"_s.arg(IPUT_QML_BUILD, path.mid(modulePath.size())));
        }
        return url;
    }
};

template <typename Predicate> QList<QQuickItem *> items(QQuickItem *root, Predicate matches) {
    QList<QQuickItem *> found;
    if (!root)
        return found;
    if (root->isVisible() && matches(root))
        found.append(root);
    for (auto *child : root->childItems())
        found += items(child, matches);
    return found;
}

QQuickItem *named(QQuickItem *root, const QString &name) {
    const auto found =
        items(root, [&](const QQuickItem *item) { return item->objectName() == name; });
    return found.isEmpty() ? nullptr : found.first();
}

QList<QQuickItem *> folderRows(QQuickItem *root) {
    return items(root, [](const QQuickItem *item) {
        return item->metaObject()->indexOfSignal("removeRequested()") >= 0;
    });
}

QQuickItem *row(QQuickItem *root, const QString &name) {
    for (auto *candidate : folderRows(root)) {
        auto *title = named(candidate, u"folderName"_s);
        if (title && title->property("text").toString() == name)
            return candidate;
    }
    return nullptr;
}

QRectF scene(const QQuickItem *item) {
    return item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
}

void click(QQuickWindow &window, QQuickItem *target) {
    QVERIFY(target && target->isVisible() && target->isEnabled());
    QTRY_VERIFY(!target->size().isEmpty());
    // A delegate can exist before its layout assigns its final hit target.
    QVERIFY(QQuickTest::qWaitForPolish(&window));
    const auto center = scene(target).center().toPoint();
    QVERIFY(QRect(QPoint(), window.size()).contains(center));
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, center);
}

QObject *openMenu(QQuickItem *trigger, const QString &name) {
    auto *menu = trigger ? trigger->findChild<QObject *>(name) : nullptr;
    return menu && menu->property("opened").toBool() ? menu : nullptr;
}

QQuickItem *menuItem(QObject *menu, const QString &label) {
    auto *list = menu ? menu->property("contentItem").value<QQuickItem *>() : nullptr;
    const auto found = items(list, [&](const QQuickItem *item) {
        return item->property("text").toString() == label &&
               item->metaObject()->indexOfSignal("clicked()") >= 0;
    });
    return found.isEmpty() ? nullptr : found.first();
}

bool showsImage(QQuickItem *root, const QString &asset) {
    const QUrl source(u"qrc:/iput/assets/"_s + asset);
    return !items(root, [&](const QQuickItem *item) {
                return item->property("source").toUrl() == source &&
                       item->property("status").toInt() == 1; // Image.Ready
            }).isEmpty();
}

struct SettingsFixture {
    SettingsFixture() : server(QDBusConnection::connectToBus(QDBusConnection::SessionBus, bus)) {
        qDBusRegisterMetaType<Rows>();
        qDBusRegisterMetaType<QList<QDBusObjectPath>>();
        engine.addImportPath(IPUT_QML_BUILD);
        engine.addUrlInterceptor(&files);
    }
    ~SettingsFixture() {
        view.reset();
        server.unregisterService(iput::dbus::Service);
        QDBusConnection::disconnectFromBus(bus);
    }

    bool start(const QStringList &extraFolders) {
        if (!daemon.start(u"idle"_s) || !server.registerService(iput::dbus::Service))
            return false;
        if (!addFolders(extraFolders))
            return false;
        folders.setLibrary(true);
        folders.selectView(u"folders"_s);
        connection.start();
        return true;
    }

    // Configures folders directly, as the chooser's completion would.
    bool addFolders(const QStringList &extraFolders) {
        QString revision;
        auto settings = QJsonDocument::fromJson(daemon.GetSettings(revision).toUtf8()).object();
        auto configured = settings.value(u"libraryFolders"_s).toArray();
        for (const auto &path : extraFolders)
            configured.append(QJsonObject{{u"path"_s, path}, {u"kind"_s, u"music-videos"_s}});
        const QJsonObject patch{{u"libraryFolders"_s, configured}};
        return !daemon.UpdateSettings(revision, QString::fromUtf8(QJsonDocument(patch).toJson()))
                    .isEmpty();
    }

    void show(int width, int height) {
        window.resize(width, height);
        QQmlComponent component(&engine, u"IPut.App"_s, u"SettingsView"_s);
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        view.reset(
            component.createWithInitialProperties({{u"folders"_s, QVariant::fromValue(&folders)},
                                                   {u"appIcon"_s, QVariant::fromValue(&icon)}}));
        page = qobject_cast<QQuickItem *>(view.get());
        QVERIFY2(page, qPrintable(component.errorString()));
        page->setParentItem(window.contentItem());
        page->setX(railWidth);
        page->setSize(QSizeF(width - railWidth, height));
        QMetaObject::invokeMethod(view.get(), "showLibraryFolders");
        window.show();
        window.requestActivate();
        QTRY_VERIFY(window.isActive());
    }

    const QString bus = u"library-folders-test"_s;
    QDBusConnection server;
    FakeService daemon{server};
    IPut::Client::ServiceConnection connection{QDBusConnection::sessionBus()};
    AppSession session{connection};
    BrowserModel folders;
    AppFiles files;
    QQmlEngine engine;
    QQuickWindow window;
    AppIcon icon;
    std::unique_ptr<QObject> view;
    QQuickItem *page = nullptr;
};
} // namespace

class LibraryFoldersTest : public iput::test::QmlWarningTest {
    Q_OBJECT
    QUrl m_opened;

private slots:
    void captureOpen(const QUrl &url) { m_opened = url; }

private:
    void setUpTestCase() override {
        qmlRegisterTypesAndRevisions<AccentBridge, AppIcon, AppSession, BrowserModel,
                                     BrowserActions, BrowserRow, ChooserBridge, ChooserControl,
                                     ChoiceCatalog, ColorSelection, DeviceArtwork, DeviceHandle,
                                     DeviceListModel, EditDraft, SaveDraft, PreviewPlayer,
                                     SettingsPanel, SetupWizard>("IPut.App", 1);
        qmlRegisterModule("IPut.App", 1, 0);
    }

private slots:
    void catalogueNamesKindGlyphs() {
        ChoiceCatalog catalog;
        const auto choices = catalog.folderChoices(u"music"_s);
        QCOMPARE(choices.size(), 3);
        QCOMPARE(choices.at(2).toMap().value(u"label"_s).toString(), u"Music & Videos"_s);
        QCOMPARE(choices.at(2).toMap().value(u"icon"_s).toString(), u"music-movie"_s);
        const auto legacy = catalog.folderChoices(u"movies"_s);
        QCOMPARE(legacy.size(), 4);
        QCOMPARE(legacy.at(3).toMap().value(u"key"_s).toString(), u"movies"_s);
        QCOMPARE(catalog.folderIndex(u"movies"_s), 3);
    }

    void rowsShowFolderAndRouteIntents() {
        SettingsFixture test;
        const auto clips = QDir::home().filePath(u"Videos only"_s);
        QVERIFY(test.start({clips}));
        test.show(1280, 800);
        QTRY_COMPARE(folderRows(test.page).size(), 3);

        // Each row shows name, path, kind and Remove.
        for (const auto &[name, path, kind] :
             {std::tuple{u"Music"_s, u"~/Music"_s, u"Music & Videos"_s},
              std::tuple{u"Videos only"_s, u"~/Videos only"_s, u"Music videos"_s},
              std::tuple{u"Music videos"_s, u"/mnt/NAS/Video/Music videos"_s, u""_s}}) {
            auto *folder = row(test.page, name);
            QVERIFY2(folder, qPrintable(name));
            QCOMPARE(named(folder, u"folderPath"_s)->property("text").toString(), path);
            auto *picker = named(folder, u"folderKind"_s);
            QVERIFY(picker && !picker->property("value").toString().isEmpty());
            if (!kind.isEmpty())
                QCOMPARE(picker->property("value").toString(), kind);
            auto *remove = named(folder, u"folderRemove"_s);
            QVERIFY(remove && remove->isEnabled());
            QCOMPARE(remove->property("text").toString(), u"Remove "_s + path + u" from Library"_s);
            QTRY_VERIFY(showsImage(remove, u"i-circle-minus.svg"_s));
        }

        // The offline row is dimmed, with folder-off in place of Open.
        auto *offline = row(test.page, u"Music videos"_s);
        auto *online = row(test.page, u"Music"_s);
        QVERIFY(!named(offline, u"folderOpen"_s) && named(offline, u"folderOffline"_s));
        QTRY_VERIFY(showsImage(offline, u"i-folder-off.svg"_s));
        const auto ink = [](QQuickItem *folder, const QString &part) {
            return named(folder, part)->property("color").value<QColor>();
        };
        QCOMPARE(ink(offline, u"folderName"_s), ink(offline, u"folderPath"_s));
        QVERIFY(ink(online, u"folderName"_s) != ink(online, u"folderPath"_s));
        QVERIFY(named(online, u"folderOpen"_s) && !named(online, u"folderOffline"_s));
        QTRY_VERIFY(showsImage(online, u"i-folder-open.svg"_s));

        // Open hands the folder to the file manager.
        QDesktopServices::setUrlHandler(u"file"_s, this, "captureOpen");
        const auto restore = qScopeGuard([] { QDesktopServices::unsetUrlHandler(u"file"_s); });
        click(test.window, named(online, u"folderOpen"_s));
        QTRY_COMPARE(m_opened, QUrl::fromLocalFile(QDir::home().filePath(u"Music"_s)));

        // Changing the kind commits through the bridge.
        auto *picker = named(online, u"folderKind"_s);
        click(test.window, picker);
        QObject *menu = nullptr;
        QTRY_VERIFY((menu = openMenu(picker, u"folderKindMenu"_s)));
        QCOMPARE(menu->property("currentIndex").toInt(), 2);
        QVERIFY(menu->property("width").toReal() >= 202);
        click(test.window, menuItem(menu, u"Music"_s));
        QTRY_VERIFY(!menu->property("opened").toBool());
        QTRY_COMPARE(named(row(test.page, u"Music"_s), u"folderKind"_s)
                         ->property("committedKind")
                         .toString(),
                     u"music"_s);

        // Remove commits through the bridge.
        click(test.window, named(row(test.page, u"Videos only"_s), u"folderRemove"_s));
        QTRY_VERIFY(!row(test.page, u"Videos only"_s));
        QCOMPARE(folderRows(test.page).size(), 2);
    }

    void addAsksForKindThenOpensChooser() {
        SettingsFixture test;
        QVERIFY(test.start({}));
        test.show(1280, 800);
        QTRY_COMPARE(folderRows(test.page).size(), 2);
        auto *add = named(test.page, u"settingsAddFolder"_s);
        QVERIFY(add);
        QTRY_VERIFY(add->isEnabled());
        QCOMPARE(add->property("text").toString(), u"Add folder"_s);
        QTRY_VERIFY(showsImage(add, u"i-folder-plus.svg"_s));
        auto *chooser = add->findChild<ChooserControl *>();
        QVERIFY(chooser);
        QSignalSpy busy(test.session.chooser(), &ChooserBridge::busyChanged);

        click(test.window, add);
        QObject *menu = nullptr;
        QTRY_VERIFY((menu = openMenu(add, u"addFolderKindMenu"_s)));
        QCOMPARE(menu->property("currentIndex").toInt(), -1);
        QVERIFY(busy.isEmpty());
        QTRY_VERIFY(menuItem(menu, u"Music"_s) && menuItem(menu, u"Music & Videos"_s));
        click(test.window, menuItem(menu, u"Music videos"_s));
        QTRY_VERIFY(!busy.isEmpty());
        QCOMPARE(chooser->folderKind(), u"music-videos"_s);
    }

    void headerHoldsTitleTabsAndAdd_data() {
        QTest::addColumn<QSize>("window");
        QTest::newRow("1280x800") << QSize(1280, 800);
        QTest::newRow("1100x600") << QSize(1100, 600);
    }

    void headerHoldsTitleTabsAndAdd() {
        QFETCH(QSize, window);
        SettingsFixture test;
        QVERIFY(test.start({}));
        test.show(window.width(), window.height());
        // Device discovery and the folder read complete independently.
        QTRY_COMPARE(folderRows(test.page).size(), 2);
        QTRY_VERIFY(test.session.devices()->rowCount() > 0);
        const int devices = test.session.devices()->rowCount();
        const auto deviceTabs = [&] {
            return items(test.page, [](const QQuickItem *item) {
                return item->objectName() == u"settingsDeviceTab"_s;
            });
        };
        // One iPod tab per known device, after the folders tab. There is no App tab.
        QTRY_COMPARE(deviceTabs().size(), devices);
        QVERIFY(QQuickTest::qWaitForPolish(&test.window));
        for (auto *tab : deviceTabs()) {
            // Each iPod tab paints that device's miniature.
            auto *miniature = named(tab, u"settingsTabMiniature"_s);
            QVERIFY(miniature && miniature->width() > 0);
            QTRY_VERIFY(!items(miniature, [](const QQuickItem *item) {
                             return item->property("status").toInt() == 1 &&
                                    !item->property("source").toUrl().isEmpty();
                         }).isEmpty());
        }
        auto *foldersTab = named(test.page, u"settingsFoldersTab"_s);
        auto *add = named(test.page, u"settingsAddFolder"_s);
        QVERIFY(foldersTab && add);
        QVERIFY(!named(test.page, u"settingsAppTab"_s));
        QVERIFY(items(test.page, [](const QQuickItem *item) {
                    return item->inherits("QQuickTabButton") &&
                           item->property("text").toString() == u"App"_s;
                }).isEmpty());
        QVERIFY(foldersTab->property("selected").toBool());

        // The app icon choices: one thumbnail per style, named by its tooltip.
        const auto icons = items(test.page, [](const QQuickItem *item) {
            return item->objectName() == u"settingsAppIcon"_s;
        });
        const auto &styles = IPut::Client::choices(IPut::Client::ChoiceKind::AppIcon);
        QCOMPARE(icons.size(), styles.size());
        for (qsizetype i = 0; i < icons.size(); ++i) {
            QCOMPARE(icons.at(i)->property("text").toString(),
                     u"App icon: "_s + styles.at(i).label);
            QCOMPARE(icons.at(i)->property("tooltip").toString(),
                     u"App icon: "_s + styles.at(i).label);
            QCOMPARE(icons.at(i)->height(), 48.0);
            QCOMPARE(icons.at(i)->width(), icons.at(i)->height());
        }
        QVERIFY(items(test.page, [](const QQuickItem *item) {
                    return item->property("text").toString() == u"App icon"_s;
                }).isEmpty());

        // Title, every tab, Add and the app icons share one 72 px row that fits the window.
        auto *header = foldersTab->parentItem();
        while (header && header->height() != 72)
            header = header->parentItem();
        while (header && header->parentItem() && header->parentItem()->height() == 72)
            header = header->parentItem();
        QVERIFY(header);
        const auto band = scene(header);
        QVERIFY(items(test.page, [](const QQuickItem *item) {
                    return item->property("text").toString() == u"Changes save as you make them."_s;
                }).isEmpty());
        auto *tabs = named(test.page, u"settingsTabs"_s);
        QVERIFY(tabs->width() >= tabs->property("contentWidth").toReal());
        const auto oneRow = [&](const QList<QQuickItem *> &controls) {
            for (auto *item : controls) {
                QVERIFY(item->isVisible());
                const auto bounds = scene(item);
                QVERIFY(band.contains(bounds));
                QCOMPARE(bounds.center().y(), band.center().y());
                for (auto *other : controls)
                    QVERIFY(other == item || !bounds.intersects(scene(other)));
            }
            // The icons end the row at the content inset.
            QCOMPARE(scene(icons.last()).right(), band.right() - 44);
            for (qsizetype i = 1; i < icons.size(); ++i)
                QVERIFY(scene(icons.at(i - 1)).right() < scene(icons.at(i)).left());
        };
        oneRow(QList<QQuickItem *>{foldersTab, add} + deviceTabs() + icons);
        QVERIFY(!QTest::currentTestFailed());
        // Add sits left of the icons, a band gap apart.
        QVERIFY(scene(deviceTabs().last()).right() < scene(add).left());
        QCOMPARE(scene(icons.first()).left() - scene(add).right(), 36.0);

        // An iPod tab shows that device's settings; Add stays on Library folders.
        QQuickItem *ready = nullptr;
        for (auto *tab : deviceTabs())
            if (tab->isEnabled())
                ready = tab;
        QVERIFY(ready);
        click(test.window, ready);
        auto *handle = ready->property("sourceDevice").value<DeviceHandle *>();
        QTRY_COMPARE(test.view->property("device").value<DeviceHandle *>(), handle);
        QVERIFY(ready->property("selected").toBool());
        QVERIFY(!foldersTab->property("selected").toBool());
        QTRY_VERIFY(!add->isVisible());
        QVERIFY(!folderRows(test.page).size());
        // The app icons stay in the header on every tab.
        oneRow(QList<QQuickItem *>{foldersTab} + deviceTabs() + icons);
        QVERIFY(!QTest::currentTestFailed());

        // Clicking an icon sets the app icon style; the selected one keeps its ring.
        QTRY_VERIFY(test.session.appSettingsReady());
        const auto picked = icons.size() - 1;
        QVERIFY(test.session.appIconStyle() != styles.at(picked).key);
        click(test.window, icons.at(picked));
        QTRY_COMPARE(test.session.appIconStyle(), styles.at(picked).key);
        for (qsizetype i = 0; i < icons.size(); ++i)
            QTRY_COMPARE(icons.at(i)->property("checked").toBool(), i == picked);

        click(test.window, foldersTab);
        QTRY_VERIFY(foldersTab->property("selected").toBool());
        QTRY_VERIFY(add->isVisible());
        QTRY_COMPARE(folderRows(test.page).size(), 2);
    }

    void focusFollowsAddAndRemove() {
        SettingsFixture test;
        QVERIFY(test.start({QDir::home().filePath(u"Videos only"_s)}));
        test.show(1280, 800);
        QTRY_COMPARE(folderRows(test.page).size(), 3);
        const auto focused = [&](const QString &folder, const QString &part) {
            auto *found = row(test.page, folder);
            auto *target = found ? named(found, part) : nullptr;
            return target && target->hasActiveFocus();
        };

        // Remove moves focus to the next row's Remove.
        click(test.window, named(row(test.page, u"Music"_s), u"folderRemove"_s));
        QTRY_COMPARE(folderRows(test.page).size(), 2);
        QTRY_VERIFY(focused(u"Music videos"_s, u"folderRemove"_s));

        // After Add, the new row's kind select has focus.
        auto *add = named(test.page, u"settingsAddFolder"_s);
        QTRY_VERIFY(add->isEnabled());
        click(test.window, add);
        QObject *menu = nullptr;
        QTRY_VERIFY((menu = openMenu(add, u"addFolderKindMenu"_s)));
        QQuickItem *music = nullptr;
        QTRY_VERIFY((music = menuItem(menu, u"Music"_s)));
        click(test.window, music);
        QTRY_VERIFY(!menu->property("opened").toBool());
        QVERIFY(test.addFolders({QDir::home().filePath(u"Recordings"_s)}));
        QTRY_VERIFY(row(test.page, u"Recordings"_s));
        QTRY_VERIFY(focused(u"Recordings"_s, u"folderKind"_s));

        // Removing the last row focuses the previous row; removing all focuses Add.
        click(test.window, named(row(test.page, u"Recordings"_s), u"folderRemove"_s));
        QTRY_VERIFY(!row(test.page, u"Recordings"_s));
        QTRY_VERIFY(focused(u"Videos only"_s, u"folderRemove"_s));
        while (!folderRows(test.page).isEmpty()) {
            const auto before = folderRows(test.page).size();
            auto *first = folderRows(test.page).first();
            click(test.window, named(first, u"folderRemove"_s));
            QTRY_COMPARE(folderRows(test.page).size(), before - 1);
            if (before > 1)
                QTRY_VERIFY(
                    named(folderRows(test.page).first(), u"folderRemove"_s)->hasActiveFocus());
        }
        auto *empty = named(test.page, u"folderEmptyAdd"_s);
        QTRY_VERIFY(empty && empty->hasActiveFocus());
    }

    void geometryKeepsLongFoldersWhole_data() {
        QTest::addColumn<QSize>("window");
        QTest::addColumn<bool>("whole");
        QTest::newRow("1280x800") << QSize(1280, 800) << true;
        QTest::newRow("1100x600") << QSize(1100, 600) << false;
    }

    void geometryKeepsLongFoldersWhole() {
        QFETCH(QSize, window);
        QFETCH(bool, whole);
        SettingsFixture test;
        QVERIFY(test.start(
            {QDir::home().filePath(u"Videos/Live Sessions/NPR Music/Tiny Desk Concerts"_s),
             u"/mnt/Media/Concert Archive/Live Recordings/Montreux Jazz Festival"_s}));
        test.show(window.width(), window.height());
        QTRY_COMPARE(folderRows(test.page).size(), 4);
        QVERIFY(QQuickTest::qWaitForPolish(&test.window));
        const auto rows = folderRows(test.page);
        const auto page = scene(test.page);
        qreal kindRight = -1, pathLeft = -1, previousBottom = -1;
        for (auto *folder : rows) {
            const auto bounds = scene(folder);
            if (previousBottom >= 0)
                QCOMPARE(bounds.top(), previousBottom); // rows stack without gaps
            previousBottom = bounds.bottom();
            QVERIFY(bounds.left() >= page.left() && bounds.right() <= page.right());
            QCOMPARE(bounds.height(), 65.0);
            auto *name = named(folder, u"folderName"_s);
            auto *path = named(folder, u"folderPath"_s);
            QVERIFY(name && path);
            QCOMPARE(name->width(), 195.0);
            QVERIFY(!name->property("truncated").toBool());
            if (whole)
                QVERIFY2(!path->property("truncated").toBool(),
                         qPrintable(path->property("text").toString()));
            // Name and path share a baseline and the path column starts 16 px after the name.
            QCOMPARE(scene(name).top() + name->baselineOffset(),
                     scene(path).top() + path->baselineOffset());
            QCOMPARE(scene(path).left() - scene(name).right(), 16.0);
            if (pathLeft >= 0)
                QCOMPARE(scene(path).left(), pathLeft);
            pathLeft = scene(path).left();
            auto *kind = named(folder, u"folderKind"_s);
            auto *remove = named(folder, u"folderRemove"_s);
            QCOMPARE(kind->width(), kind->implicitWidth());
            QVERIFY(scene(kind).left() >= scene(path).right());
            QVERIFY(scene(kind).right() <= scene(remove).left());
            QCOMPARE(remove->width(), 36.0);
            QCOMPARE(scene(remove).right(), bounds.right());
            if (kindRight >= 0)
                QCOMPARE(scene(kind).right(), kindRight); // chevrons stay aligned
            kindRight = scene(kind).right();
        }

        // The kind menu fits in the window and never elides.
        auto *picker = named(rows.last(), u"folderKind"_s);
        click(test.window, picker);
        QObject *menu = nullptr;
        QTRY_VERIFY((menu = openMenu(picker, u"folderKindMenu"_s)));
        auto *list = menu->property("contentItem").value<QQuickItem *>();
        QTRY_VERIFY(list && list->height() > 0);
        QVERIFY(QQuickTest::qWaitForPolish(&test.window));
        const auto menuBounds = scene(list);
        QVERIFY(menuBounds.left() >= 0 && menuBounds.right() <= window.width());
        QVERIFY(menuBounds.top() >= 0 && menuBounds.bottom() <= window.height());
        const auto labels = items(list, [](const QQuickItem *item) {
            return item->metaObject()->indexOfProperty("truncated") >= 0;
        });
        QCOMPARE(labels.size(), 3);
        for (auto *label : labels)
            QVERIFY2(!label->property("truncated").toBool(),
                     qPrintable(label->property("text").toString()));
    }
};

QTEST_MAIN(LibraryFoldersTest)
#include "tst_library_folders.moc"
