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
#include "support/file-manager-probe.h"
#include "video-surface.h"

#include <QBuffer>
#include <QDBusMetaType>
#include <QDir>
#include <QFile>
#include <QImageReader>
#include <QMetaProperty>
#include <QQmlAbstractUrlInterceptor>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlProperty>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QStyleHints>
#include <QtTest>
#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <tuple>
#include <utility>

using namespace Qt::StringLiterals;

namespace {
const QColor lcdInk(u"#202B3D"_s);

QByteArray svgBytes(const QUrl &source) {
    return QByteArray::fromBase64(source.toString().section(u',', 1).toLatin1());
}

QImage renderSvg(const QByteArray &svg) {
    QBuffer input;
    input.setData(svg);
    input.open(QIODevice::ReadOnly);
    return QImageReader(&input, "svg").read().convertToFormat(QImage::Format_ARGB32);
}

template <typename Predicate> QRect pixelBounds(const QImage &image, Predicate includes) {
    QRect bounds;
    for (int y = 0; y < image.height(); ++y) {
        const auto *row = reinterpret_cast<const QRgb *>(image.constScanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            if (includes(row[x], x, y))
                bounds |= QRect(x, y, 1, 1);
        }
    }
    return bounds;
}

QVariantMap batteryProperties(int percent) {
    const auto caption = u"%1%"_s.arg(percent);
    return {{u"Guid"_s, u"000A270021000001"_s},
            {u"State"_s, u"ready"_s},
            {u"BatteryPercent"_s, percent},
            {u"BatteryState"_s, u"discharging"_s},
            {u"BatteryText"_s, caption},
            {u"BatteryDetail"_s, u"Battery "_s + caption},
            {u"BatteryIcon"_s, percent == 80 ? u"battery-4"_s : u"battery-1"_s}};
}

QQuickItem *lcdContent(QQuickItem *item) {
    if (item->metaObject()->indexOfProperty("glyph") >= 0 &&
        item->metaObject()->indexOfProperty("charge") >= 0)
        return item;
    for (auto *child : item->childItems()) {
        if (auto *lcd = lcdContent(child))
            return lcd;
    }
    return nullptr;
}

// Load the app's real QML from the build tree. Leave /iput URLs in qrc so the
// views use the same packaged artwork as the executable.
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

QQuickItem *button(QQuickItem *item, const QString &label, bool enabledOnly = false) {
    if (item->property("text").toString() == label &&
        item->metaObject()->indexOfSignal("clicked()") >= 0 && (!enabledOnly || item->isEnabled()))
        return item;
    for (auto *child : item->childItems()) {
        if (auto *found = button(child, label, enabledOnly))
            return found;
    }
    return nullptr;
}

void collectSwatches(QQuickItem *item, QList<QQuickItem *> &swatches) {
    const auto *meta = item->metaObject();
    if (item->isVisible() && meta->indexOfProperty("sample") >= 0 &&
        meta->indexOfProperty("selected") >= 0)
        swatches.append(item);
    for (auto *child : item->childItems())
        collectSwatches(child, swatches);
}

void visibleFlickables(QQuickItem *item, QList<QQuickItem *> &found) {
    if (!item->isVisible())
        return;
    if (item->inherits("QQuickFlickable"))
        found.append(item);
    for (auto *child : item->childItems())
        visibleFlickables(child, found);
}

QQuickItem *imageWithSource(QQuickItem *item, const QUrl &source) {
    if (!item)
        return nullptr;
    if (item->property("source").toUrl() == source &&
        item->metaObject()->indexOfProperty("status") >= 0)
        return item;
    for (auto *child : item->childItems()) {
        if (auto *found = imageWithSource(child, source))
            return found;
    }
    return nullptr;
}

void verifyReadyImage(QQuickItem *image) {
    QVERIFY(image && image->isVisible());
    const auto *meta = image->metaObject();
    const auto status = meta->property(meta->indexOfProperty("status"));
    bool hasReady = false;
    const int ready = status.enumerator().keyToValue("Ready", &hasReady);
    QVERIFY(hasReady);
    QTRY_COMPARE(status.read(image).toInt(), ready);
    QTRY_VERIFY(!image->size().isEmpty());
}

QQuickItem *itemNamed(QQuickItem *item, const QString &name) {
    if (!item)
        return nullptr;
    if (item->objectName() == name)
        return item;
    for (auto *child : item->childItems()) {
        if (auto *found = itemNamed(child, name))
            return found;
    }
    return nullptr;
}

QRectF sceneRect(const QQuickItem *item) {
    return item->mapRectToScene(item->boundingRect());
}

void verifyChoiceLineGlyph(QQuickWindow &window, QQuickItem *root, const QString &name,
                           const QString &glyph) {
    auto *text = itemNamed(root, name);
    QVERIFY(text && text->isVisible());
    auto *image = imageWithSource(text->parentItem(), QUrl(u"qrc:/iput/assets/"_s + glyph));
    QVERIFY2(image, qPrintable(name + u": missing glyph source"_s));
    QVERIFY2(image->isVisible(), qPrintable(name + u": glyph is hidden"_s));
    verifyReadyImage(image);
    QVERIFY(!QTest::currentTestFailed());
    const auto ink = image->property("color").value<QColor>();
    const auto painted = [&] {
        const auto pixels = window.grabWindow()
                                .copy(sceneRect(image).toAlignedRect())
                                .convertToFormat(QImage::Format_ARGB32);
        return pixelBounds(pixels, [&](QRgb pixel, int, int) {
            return qAbs(qRed(pixel) - ink.red()) + qAbs(qGreen(pixel) - ink.green()) +
                       qAbs(qBlue(pixel) - ink.blue()) <
                   30;
        });
    };
    QTRY_VERIFY(!painted().isEmpty());
    QVERIFY(sceneRect(image).right() < sceneRect(text).left());
    if (text->height() <= image->height())
        QVERIFY(qAbs(sceneRect(image).center().y() - sceneRect(text).center().y()) <= 0.5);
    else
        QVERIFY(qAbs(sceneRect(image).top() - sceneRect(text).top()) < 0.5);
}

// An action shows its glyph only. Its name is in the tooltip, which keyboard focus opens
// too, and in the accessible name.
void verifyFocusedIconAction(QQuickItem *action, const QString &name) {
    QVERIFY(action->hasActiveFocus());
    QCOMPARE(action->width(), action->height());
    const auto *face = action->property("contentItem").value<QQuickItem *>();
    QVERIFY(face);
    for (const auto *child : face->findChildren<QQuickItem *>())
        QVERIFY(!child->inherits("QQuickText") || !child->isVisible());
    QVERIFY(!action->property("glyph").toUrl().isEmpty());
    QCOMPARE(QQmlProperty(action, u"Accessible.name"_s, qmlContext(action)).read().toString(),
             name);
    auto *tip = action->findChild<QObject *>(u"appToolTip"_s);
    QVERIFY(tip);
    QTRY_VERIFY(tip->property("visible").toBool());
    QCOMPARE(tip->property("text").toString(), name);
}

// A fake daemon on its own connection, with the app's connection on the session bus.
struct LiveDaemon {
    explicit LiveDaemon(const QString &state) {
        qDBusRegisterMetaType<Rows>();
        qDBusRegisterMetaType<QList<QDBusObjectPath>>();
        started = daemon.start(state) && bus.registerService(iput::dbus::Service);
    }
    ~LiveDaemon() {
        bus.unregisterService(iput::dbus::Service);
        QDBusConnection::disconnectFromBus(name);
    }
    const QString name = u"first-sync-ui-test"_s;
    QDBusConnection bus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, name);
    FakeService daemon{bus};
    bool started = false;
};

FakeDevice *fakeDevice(const FakeService &service, const QString &guid) {
    for (auto *device : service.findChildren<FakeDevice *>())
        if (device->property("Guid") == guid)
            return device;
    return nullptr;
}

void click(QQuickWindow &window, QQuickItem *target) {
    QVERIFY(target->isVisible() && target->isEnabled());
    QTRY_VERIFY(!target->size().isEmpty());
    const auto center = target->mapToScene(target->boundingRect().center()).toPoint();
    QVERIFY(QRect(QPoint(), window.size()).contains(center));
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, center);
}

struct DeviceViewFixture {
    DeviceViewFixture() {
        engine.addImportPath(IPUT_QML_BUILD);
        engine.addUrlInterceptor(&files);
        window.resize(1000, 680);
    }

    IPut::Client::ServiceConnection connection{QDBusConnection::sessionBus()};
    AppSession session{connection};
    DeviceHandle device{session, iput::dbus::Devices + u"000A270021000001"_s, 1};
    PreviewPlayer player;
    BrowserModel folders;
    AppFiles files;
    QQmlEngine engine;
    QQuickWindow window;
    std::unique_ptr<QObject> view;
    QQuickItem *page = nullptr;
    QQuickWindow *appWindow = nullptr;

    void showMain() {
        QQmlComponent component(&engine, u"IPut.App"_s, u"Main"_s);
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        view.reset(component.create());
        appWindow = qobject_cast<QQuickWindow *>(view.get());
        QVERIFY2(appWindow, qPrintable(component.errorString()));
        appWindow->resize(1100, 600);
        appWindow->show();
        appWindow->requestActivate();
        QTRY_VERIFY(appWindow->isActive());
    }

    void show() {
        show(u"DeviceView"_s, {{u"device"_s, QVariant::fromValue(&device)},
                               {u"preview"_s, QVariant::fromValue(&player)},
                               {u"folders"_s, QVariant::fromValue(&folders)}});
    }

    void show(const QString &type, const QVariantMap &properties = {}) {
        QQmlComponent component(&engine, u"IPut.App"_s, type);
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        view.reset(component.createWithInitialProperties(properties));
        page = qobject_cast<QQuickItem *>(view.get());
        QVERIFY2(page, qPrintable(component.errorString()));
        page->setParentItem(window.contentItem());
        page->setSize(window.size());
        window.show();
        window.requestActivate();
        QTRY_VERIFY(window.isActive());
    }
};

// The other iPod of a two-iPod fixture, once the client has read every iPod it lists.
DeviceHandle *otherDevice(DeviceViewFixture &test, const DeviceHandle *device) {
    if (!test.connection.ready())
        return nullptr;
    for (const auto &path : test.session.devices()->paths())
        if (path != device->objectPath())
            return test.session.deviceAt(path);
    return nullptr;
}

} // namespace

class SyncEjectFocusTest : public iput::test::QmlWarningTest {
    Q_OBJECT

private slots:

private:
    void setUpTestCase() override {
        qmlRegisterTypesAndRevisions<AccentBridge, iput::app::AppIcon, AppSession, BrowserModel,
                                     BrowserActions, BrowserRow, ChooserBridge, ChooserControl,
                                     ChoiceCatalog, ColorRowModel, ColorSelection, DeviceArtwork,
                                     DeviceHandle, DeviceListModel, NoticeModel, EditDraft,
                                     SaveDraft, PlaylistDraft, PreviewPlayer, SettingsPanel,
                                     SetupWizard, StatusModel, iput::preview::VideoSurface>(
            "IPut.App", 1);
        qmlRegisterModule("IPut.App", 1, 0);
    }

private slots:
    void choiceLineGlyphs_data() {
        QTest::addColumn<QString>("mode");
        QTest::newRow("import-backup") << u"first-import"_s;
        QTest::newRow("import-off") << u"first-import-off"_s;
        QTest::newRow("first-sync") << u"first-sync"_s;
    }

    void choiceLineGlyphs() {
        QFETCH(QString, mode);
        LiveDaemon live(mode);
        QVERIFY(live.started);
        DeviceViewFixture test;
        test.connection.start();
        DeviceHandle *device = nullptr;
        QTRY_VERIFY((device = test.session.selectedDevice(u"000A270021000001"_s)) &&
                    device->ready() && device->canSync());
        test.showMain();
        QVERIFY(!QTest::currentTestFailed());
        auto &window = *test.appWindow;
        auto *root = window.contentItem();
        const bool importing = mode.startsWith(u"first-import");
        if (!importing)
            device->sync();
        QQuickItem *primary = nullptr;
        QTRY_VERIFY((primary = itemNamed(root, importing ? u"firstImportStart"_s
                                                         : u"firstSyncBackupFirst"_s)) &&
                    primary->isVisible());
        if (importing) {
            verifyChoiceLineGlyph(window, root, u"firstImportSummary"_s, u"i-arrow-down.svg"_s);
            QVERIFY(!QTest::currentTestFailed());
            if (mode == u"first-import")
                verifyChoiceLineGlyph(window, root, u"firstImportBackup"_s, u"i-clock.svg"_s);
        } else {
            verifyChoiceLineGlyph(window, root, u"firstSyncBackupText"_s, u"i-arrow-down.svg"_s);
            QVERIFY(!QTest::currentTestFailed());
            verifyChoiceLineGlyph(window, root, u"firstSyncSyncText"_s, u"i-refresh.svg"_s);
            QVERIFY(!QTest::currentTestFailed());
            verifyChoiceLineGlyph(window, root, u"firstSyncWarning"_s, u"i-alert-triangle.svg"_s);
        }
    }

    void libraryMenusRestoreFocusAndPickRegistryViews() {
        DeviceViewFixture test;
        test.folders.setLibrary(true);
        test.folders.selectView(u"folders"_s);
        test.show(u"LibraryView"_s,
                  {{u"defaultDevice"_s, QVariant::fromValue<DeviceHandle *>(nullptr)},
                   {u"preview"_s, QVariant::fromValue(&test.player)},
                   {u"folders"_s, QVariant::fromValue(&test.folders)}});
        QVERIFY(test.page);
        const auto *items = test.view->findChild<BrowserModel *>(u"libraryItems"_s);
        auto *view = test.view->findChild<QQuickItem *>(u"libraryView"_s);
        auto *scope = test.view->findChild<QQuickItem *>(u"libraryScope"_s);
        auto *videos = button(test.page, u"Music videos"_s);
        auto *back = test.view->findChild<QQuickItem *>(u"libraryBack"_s);
        QVERIFY(items);
        QVERIFY(view);
        QVERIFY(scope);
        QVERIFY(videos);
        QVERIFY(back);
        QVERIFY(!back->isVisible());
        QCOMPARE(items->contentType(), u"music"_s);
        click(test.window, videos);
        QCOMPARE(items->contentType(), u"music-videos"_s);
        auto *popup = test.view->findChild<QObject *>(u"libraryViewMenu"_s);
        QVERIFY(popup);
        view->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(&test.window, Qt::Key_Down);
        QTRY_VERIFY(popup->property("opened").toBool());
        QCOMPARE(items->viewChoices().size(), 4);
        auto *popupList = qvariant_cast<QQuickItem *>(popup->property("contentItem"));
        verifyReadyImage(imageWithSource(popupList, QUrl(u"qrc:/iput/assets/i-movie.svg"_s)));
        const auto menuX = popupList->mapToScene({}).x();
        test.page->setX(24);
        QTRY_COMPARE(popupList->mapToScene({}).x(), menuX + 24);
        test.page->setX(0);
        QTest::keyClick(&test.window, Qt::Key_Escape);
        QTRY_VERIFY(!popup->property("visible").toBool());
        QTRY_VERIFY(view->hasActiveFocus());

        QTest::keyClick(&test.window, Qt::Key_Down);
        QTRY_VERIFY(popup->property("opened").toBool());
        QTest::keyClick(&test.window, Qt::Key_Down);
        QCOMPARE(popup->property("keyboardIndex").toInt(), 0); // Wrap after Folders & Files.
        QTest::keyClick(&test.window, Qt::Key_Down);
        QTest::keyClick(&test.window, Qt::Key_Return);
        QTRY_COMPARE(items->view(), u"artists"_s);
        QTRY_VERIFY(!popup->property("visible").toBool());
        QTRY_VERIFY(view->hasActiveFocus());
        QVERIFY(back->isVisible());
        back->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(&test.window, Qt::Key_Return);
        QTRY_COMPARE(items->view(), u"files"_s);
        QVERIFY(!back->isVisible());

        auto *scopeMenu = test.view->findChild<QObject *>(u"libraryScopeMenu"_s);
        QVERIFY(scopeMenu);
        click(test.window, scope);
        QTRY_VERIFY(scopeMenu->property("opened").toBool());
        QTest::keyClick(&test.window, Qt::Key_Escape);
        QTRY_VERIFY(scope->hasActiveFocus());
    }

    void browseListRestoresScrollAndCurrentRow() {
        qDBusRegisterMetaType<Rows>();
        qDBusRegisterMetaType<QList<QDBusObjectPath>>();
        const auto busName = u"browse-scroll-test"_s;
        auto bus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, busName);
        FakeService daemon(bus);
        QVERIFY(daemon.start(u"idle"_s));
        QVERIFY(bus.registerService(iput::dbus::Service));
        const auto cleanup = qScopeGuard([&] {
            bus.unregisterService(iput::dbus::Service);
            QDBusConnection::disconnectFromBus(busName);
        });
        auto *staging = daemon.findChild<FakeDevice *>();
        QVERIFY(staging);
        QString summary;
        const auto songs = daemon.BrowseLibrary(u"songs"_s, {{u"limit"_s, 24u}}, summary);
        QStringList ids;
        for (const auto &song : songs)
            ids.append(song.value(u"id"_s).toString());
        QVERIFY(staging->Stage(ids).path() != u"/"_s);

        DeviceViewFixture test;
        test.window.resize(600, 190);
        test.connection.start();
        DeviceHandle *device = nullptr;
        QTRY_VERIFY((device = test.session.selectedDevice(u"000A270021000001"_s)) &&
                    device->ready());
        BrowserModel items;
        items.setDefaultDevice(device);
        const auto destroyView = qScopeGuard([&] { test.view.reset(); });
        test.show(u"ItemList"_s, {{u"items"_s, QVariant::fromValue(&items)},
                                  {u"preview"_s, QVariant::fromValue(&test.player)}});
        QQuickItem *list = nullptr;
        for (auto *item : test.page->findChildren<QQuickItem *>()) {
            if (item->property("browserModel").value<BrowserModel *>() == &items) {
                list = item;
                break;
            }
        }
        QVERIFY(list);
        const auto atTop = [&] { return list->property("atYBeginning").toBool(); };
        const auto currentIndex = [&] { return list->property("currentIndex").toInt(); };
        const auto scrollOffset = [&] {
            return list->property("contentY").toReal() - list->property("originY").toReal();
        };
        const auto visible = [&] {
            auto *current = list->property("currentItem").value<QQuickItem *>();
            return current && list->boundingRect().intersects(
                                  current->mapRectToItem(list, current->boundingRect()));
        };
        QTRY_VERIFY(items.loaded() && items.rowCount() > 5);
        QCOMPARE(items.view(), u"music-videos"_s);
        QVERIFY(list->setProperty("currentIndex", 5));
        QTRY_VERIFY(!atTop() && visible());

        items.selectTab(u"songs"_s);
        QTRY_VERIFY(items.loaded() && items.rowCount() > 12);
        QTRY_COMPARE(currentIndex(), 0);
        QTRY_VERIFY(atTop() && visible());

        const auto &rows = items.browser().rows();
        const auto unsynced = [](const auto &row) { return row.state == u"will-be-added"; };
        const auto picked = std::find_if(rows.cbegin() + 5, rows.cend(), unsynced);
        const auto before = std::find_if(rows.cbegin(), picked, unsynced);
        QVERIFY(picked != rows.cend() && before != picked);
        const auto after = std::find_if(picked + 1, rows.cend(), unsynced);
        QVERIFY(after != rows.cend());
        const auto pickedId = picked->id, beforeId = before->id, afterId = after->id;
        const int pickedIndex = int(picked - rows.cbegin());
        QVERIFY(list->setProperty("currentIndex", pickedIndex));
        auto *current = list->property("currentItem").value<QQuickItem *>();
        QVERIFY(current);
        // Apply an explicit scroll, not the view's in-flight keyboard tracking animation.
        QVERIFY(list->setProperty("contentY", current->y() - 2));
        QTRY_VERIFY(!atTop() && visible());
        const auto offset = scrollOffset();

        int expectedCount = items.rowCount() - 1;
        QVERIFY(staging->Unstage({afterId}).path() != u"/"_s);
        QTRY_COMPARE(items.rowCount(), expectedCount);
        QTRY_VERIFY(qAbs(scrollOffset() - offset) <= 1 && visible());
        QCOMPARE(rows.at(currentIndex()).id, pickedId);

        QVERIFY(staging->Unstage({beforeId}).path() != u"/"_s);
        --expectedCount;
        QTRY_COMPARE(items.rowCount(), expectedCount);
        QTRY_COMPARE(currentIndex(), pickedIndex - 1);
        QCOMPARE(rows.at(currentIndex()).id, pickedId);
        QTRY_VERIFY(!atTop() && visible());

        QVERIFY(staging->Unstage({pickedId}).path() != u"/"_s);
        --expectedCount;
        QTRY_COMPARE(items.rowCount(), expectedCount);
        QTRY_COMPARE(currentIndex(), 0);
        QTRY_VERIFY(atTop() && visible());
    }

    void libraryRowRevealsActionsWithoutMovingMeasures() {
        DeviceViewFixture test;
        const IPut::Client::Item row{.id = u"song:fixture"_s,
                                     .title = u"Kalashnikov"_s,
                                     .canEdit = true,
                                     .canFix = true,
                                     .canRemove = true,
                                     .canTrash = true,
                                     .needsFix = true,
                                     .subtitle = u"Goran Bregovic"_s,
                                     .path = u"/Music/03 - Kalashnikov.mp3"_s,
                                     .stageIds = {u"song:fixture"_s},
                                     .add = true};
        const auto actions = IPut::Client::describeRow(row, true, true, true, false);
        test.show(u"ItemRow"_s, {{u"entry"_s, QVariant::fromValue(BrowserRow(row, {}))},
                                 {u"actions"_s, QVariant::fromValue(BrowserActions(actions))},
                                 {u"highlighted"_s, false},
                                 {u"library"_s, true},
                                 {u"addText"_s, u"Add to iPod"_s}});
        QVERIFY(test.page);
        auto *duration = test.view->findChild<QQuickItem *>(u"rowDuration"_s);
        auto *size = test.view->findChild<QQuickItem *>(u"libraryRowSize"_s);
        auto *path = test.view->findChild<QQuickItem *>(u"libraryRowPath"_s);
        auto *edit = button(test.page, u"Edit"_s);
        QVERIFY(duration && size && path && edit);
        test.page->setHeight(test.page->implicitHeight());
        QQuickItem neutral(test.window.contentItem());
        neutral.forceActiveFocus(Qt::TabFocusReason);
        QTest::mouseMove(&test.window, {400, 410});
        QTRY_VERIFY(!edit->isVisible());
        QVERIFY(!path->isVisible());
        const auto durationX = duration->x();
        const auto sizeX = size->x();
        test.page->forceActiveFocus(Qt::TabFocusReason);
        QTRY_VERIFY(edit->isVisible());
        QTRY_VERIFY(path->isVisible());
        QCOMPARE(path->property("text").toString(), row.path);
        QCOMPARE(duration->x(), durationX);
        QCOMPARE(size->x(), sizeX);
        QVERIFY(button(test.page, u"Fix metadata"_s)->isVisible());
        QVERIFY(button(test.page, u"Remove from library"_s)->isVisible());

        const auto sceneBounds = [](QQuickItem *control) {
            return control->mapRectToScene(control->boundingRect());
        };
        auto *lane = edit->parentItem()->parentItem();
        const auto laneBounds = sceneBounds(lane);
        const auto *theme = test.engine.singletonInstance<QObject *>(u"IPut.App"_s, u"Theme"_s);
        QVERIFY(theme);
        QCOMPARE(laneBounds.width(), theme->property("libraryRowActionsWidth").toReal());
        auto *add = button(test.page, u"Add to iPod"_s);
        QVERIFY(add && add->isVisible());
        QVERIFY(sceneBounds(duration).right() <= laneBounds.left());
        QVERIFY(laneBounds.right() <= sceneBounds(add->parentItem()).left());
        qreal edge = laneBounds.left();
        for (const auto &name :
             {u"Edit"_s, u"Fix metadata"_s, u"Remove from library"_s, u"Delete from disk"_s}) {
            auto *action = button(test.page, name);
            QVERIFY(action && action->isVisible());
            const auto *meta = action->metaObject();
            const auto display = meta->property(meta->indexOfProperty("display"));
            QCOMPARE(display.read(action).toInt(), display.enumerator().keyToValue("IconOnly"));
            const auto bounds = sceneBounds(action);
            QVERIFY(bounds.left() >= edge);
            QVERIFY(bounds.right() <= laneBounds.right());
            edge = bounds.right();
        }
        QVERIFY(edge < sceneBounds(size).left());
    }

    void rowSubtitleUsesTheWholeTextColumn_data() {
        QTest::addColumn<QString>("surface");
        QTest::addColumn<int>("windowWidth");
        QTest::addColumn<QString>("subtitle");
        // 1 elides, 0 fits, -1 depends on the font: compared with the measured space.
        QTest::addColumn<int>("truncated");
        const auto artist = u"Машина времени"_s;
        const auto band = u"Андрей Макаревич и группа «Машина времени»"_s;
        const auto credits = u"Андрей Макаревич, Евгений Маргулис, Александр Кутиков, Валерий "
                             u"Ефремов, Пётр Подгородецкий и группа «Машина времени»"_s;
        for (const auto &surface :
             {u"device"_s, u"staging"_s, u"library"_s, u"library-revealed"_s}) {
            for (const int width : {1280, 1100}) {
                const auto label = u"%1-%2-"_s.arg(surface).arg(width);
                QTest::addRow("%s", qPrintable(label + u"artist"_s))
                    << surface << width << artist << 0;
                QTest::addRow("%s", qPrintable(label + u"band"_s))
                    << surface << width << band << -1;
                QTest::addRow("%s", qPrintable(label + u"credits"_s))
                    << surface << width << credits << 1;
            }
        }
    }

    void rowSubtitleUsesTheWholeTextColumn() {
        QFETCH(QString, surface);
        QFETCH(int, windowWidth);
        QFETCH(QString, subtitle);
        QFETCH(int, truncated);
        DeviceViewFixture test;
        test.window.resize(windowWidth, windowWidth == 1280 ? 800 : 600);
        const bool library = surface.startsWith(u"library"_s);
        IPut::Client::Item row{.id = u"song:povorot"_s,
                               .title = u"Поворот"_s,
                               .state = surface == u"staging"_s ? u"will-be-added"_s
                                        : library               ? u"on-device"_s
                                                                : u"none"_s,
                               .sizeText = u"9.4 MB"_s,
                               .subtitle = subtitle,
                               .durationText = u"4:05"_s,
                               .path = u"/home/user/Music/Машина времени/Поворот.mp3"_s};
        row.showSize = surface != u"staging"_s;
        const IPut::Client::RowMarker marker =
            surface == u"staging"_s ? IPut::Client::RowMarker{u"Will be added"_s, u"plus"_s}
            : library               ? IPut::Client::RowMarker{u"On iPod"_s, u"check"_s}
                                    : IPut::Client::RowMarker{};
        test.show(u"ItemRow"_s, {{u"entry"_s, QVariant::fromValue(BrowserRow(row, marker))},
                                 {u"actions"_s, QVariant::fromValue(BrowserActions{})},
                                 {u"highlighted"_s, surface == u"library-revealed"_s},
                                 {u"library"_s, library}});
        QVERIFY(test.page);
        const auto *theme = test.engine.singletonInstance<QObject *>(u"IPut.App"_s, u"Theme"_s);
        QVERIFY(theme);
        const auto rowWidth = windowWidth - theme->property("railWidth").toInt() -
                              2 * theme->property("listInset").toInt();
        test.page->setSize(QSizeF(rowWidth, test.page->implicitHeight()));
        QQuickItem neutral(test.window.contentItem());
        if (surface != u"library-revealed"_s) {
            neutral.forceActiveFocus(Qt::TabFocusReason);
            // Two distinct moves: QTest drops a move to the position it already reports.
            QTest::mouseMove(&test.window, {1, test.window.height() - 1});
            QTest::mouseMove(&test.window, {rowWidth / 2, test.window.height() - 10});
        }
        auto *text = test.view->findChild<QQuickItem *>(u"rowSubtitle"_s);
        auto *path = test.view->findChild<QQuickItem *>(u"libraryRowPath"_s);
        QVERIFY(text && path);
        QCOMPARE(text->property("text").toString(), subtitle);
        QTRY_COMPARE(path->isVisible(), surface == u"library-revealed"_s);
        const auto bounds = [](QQuickItem *item) {
            return item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
        };
        auto *column = text->parentItem()->parentItem();
        auto *lane = column->parentItem();
        const auto siblings = lane->childItems();
        const auto trailing =
            std::find_if(siblings.begin() + siblings.indexOf(column) + 1, siblings.end(),
                         [](QQuickItem *item) { return item->isVisible() && item->width() > 0; });
        QVERIFY(trailing != siblings.end());
        const auto trailingLeft = bounds(*trailing).left();
        const auto space =
            bounds(column).width() - (path->isVisible()
                                          ? theme->property("gap").toReal() +
                                                theme->property("libraryRowPathMinimum").toReal()
                                          : 0);
        const bool elides = std::ceil(text->implicitWidth()) > space;
        if (truncated >= 0)
            QCOMPARE(elides, truncated == 1);
        QTRY_COMPARE(text->property("truncated").toBool(), elides);
        QVERIFY(bounds(column).right() <= trailingLeft);
        QVERIFY(bounds(text).right() <= trailingLeft);
        if (path->isVisible()) {
            QVERIFY(path->width() >= theme->property("libraryRowPathMinimum").toReal());
            QVERIFY(bounds(text).right() <= bounds(path).left());
            QVERIFY(bounds(path).right() <= trailingLeft);
        } else if (elides) {
            // Elided text runs up to the trailing columns, with only the row's gap between.
            QCOMPARE(bounds(text).right(), bounds(column).right());
            QCOMPARE(trailingLeft - bounds(column).right(), theme->property("rowGap").toReal());
        } else {
            QVERIFY(text->width() >= text->implicitWidth());
        }
    }

    void naturalWidthTextIsNotElided_data() {
        QTest::addColumn<int>("windowWidth");
        QTest::newRow("1280") << 1280;
        QTest::newRow("1100") << 1100;
    }

    void naturalWidthTextIsNotElided() {
        QFETCH(int, windowWidth);
        const auto pageWidth = [&](DeviceViewFixture &test) {
            const auto *theme = test.engine.singletonInstance<QObject *>(u"IPut.App"_s, u"Theme"_s);
            return windowWidth - theme->property("railWidth").toInt();
        };
        const auto byText = [](QQuickItem *root, const QString &text) {
            std::function<QQuickItem *(QQuickItem *)> find = [&](QQuickItem *item) {
                if (item->property("text").toString() == text)
                    return item;
                for (auto *child : item->childItems())
                    if (auto *found = find(child))
                        return found;
                return static_cast<QQuickItem *>(nullptr);
            };
            return find(root);
        };
        // Realistic labels with different fractional natural widths.
        for (const auto &label : {u"Missing"_s, u"Offline"_s}) {
            DeviceViewFixture test;
            test.window.resize(windowWidth, windowWidth == 1280 ? 800 : 600);
            const IPut::Client::Item row{.id = u"song:missing"_s,
                                         .title = u"Поворот"_s,
                                         .state = u"missing"_s,
                                         .subtitle = u"Машина времени"_s,
                                         .durationText = u"5:02"_s};
            test.show(u"ItemRow"_s,
                      {{u"entry"_s, QVariant::fromValue(BrowserRow(
                                        row, IPut::Client::RowMarker{label, u"folder-off"_s}))},
                       {u"actions"_s, QVariant::fromValue(BrowserActions{})},
                       {u"highlighted"_s, false}});
            QVERIFY(test.page);
            const auto *theme = test.engine.singletonInstance<QObject *>(u"IPut.App"_s, u"Theme"_s);
            test.page->setSize(QSizeF(pageWidth(test) - 2 * theme->property("listInset").toInt(),
                                      test.page->implicitHeight()));
            auto *status = test.view->findChild<QQuickItem *>(u"rowStatusText"_s);
            QVERIFY(status);
            QTRY_VERIFY(status->isVisible());
            QTRY_VERIFY2(!status->property("truncated").toBool(), qPrintable(label));
        }
        const std::pair<QString, QString> summaries[] = {
            {u"7 music videos by 4 artists"_s, u"3 will be added, 1 is converting"_s},
            {u"1,204 songs by 312 artists"_s, u"12 will be removed"_s},
            {u"58 albums by 17 artists"_s, u"2 will be updated"_s},
            {u"9 playlists"_s, u"1 will be added"_s},
        };
        for (const auto &[left, right] : summaries) {
            DeviceViewFixture test;
            test.window.resize(windowWidth, windowWidth == 1280 ? 800 : 600);
            test.show(u"ListFooterBar"_s, {{u"summary"_s, left}, {u"summaryRight"_s, right}});
            QVERIFY(test.page);
            test.page->setSize(QSizeF(pageWidth(test), test.page->implicitHeight()));
            for (const auto &text : {left, right}) {
                auto *summary = byText(test.page, text);
                QVERIFY2(summary, qPrintable(text));
                QTRY_VERIFY2(!summary->property("truncated").toBool(), qPrintable(text));
            }
        }
    }

    void libraryLongSubtitleLeavesRoomForPathAtMinimumWidth() {
        DeviceViewFixture test;
        const IPut::Client::Item row{.id = u"song:fixture"_s,
                                     .title = u"Long credit"_s,
                                     .subtitle = QString(250, u'W'),
                                     .path =
                                         u"/Music/a long path that should keep its own lane.mp3"_s};
        test.show(u"ItemRow"_s, {{u"entry"_s, QVariant::fromValue(BrowserRow(row, {}))},
                                 {u"actions"_s, QVariant::fromValue(BrowserActions{})},
                                 {u"highlighted"_s, true},
                                 {u"library"_s, true}});
        QVERIFY(test.page);
        const auto *theme = test.engine.singletonInstance<QObject *>(u"IPut.App"_s, u"Theme"_s);
        QVERIFY(theme);
        const auto rowWidth = theme->property("minimumWidth").toInt() -
                              theme->property("railWidth").toInt() -
                              2 * theme->property("listInset").toInt();
        test.page->setSize(QSizeF(rowWidth, test.page->implicitHeight()));
        auto *path = test.view->findChild<QQuickItem *>(u"libraryRowPath"_s);
        QVERIFY(path && path->parentItem());
        QQuickItem *subtitle = nullptr;
        for (auto *child : path->parentItem()->childItems())
            if (child->property("text").toString() == row.subtitle)
                subtitle = child;
        QVERIFY(subtitle);
        QTRY_VERIFY(path->isVisible() && path->width() >= 96);
        QVERIFY(subtitle->property("truncated").toBool());
        QVERIFY(subtitle->mapRectToScene(subtitle->boundingRect()).right() <=
                path->mapRectToScene(path->boundingRect()).left());
    }

    void libraryFolderMenusTraceCatalogChoicesToTheirIntents() {
        DeviceViewFixture test;
        qDBusRegisterMetaType<Rows>();
        qDBusRegisterMetaType<QList<QDBusObjectPath>>();
        const auto server = QDBusConnection::connectToBus(QDBusConnection::SessionBus,
                                                          u"library-folder-menu-test"_s);
        FakeService daemon(server);
        QVERIFY(daemon.start(u"idle"_s));
        auto bus = server;
        QVERIFY(bus.registerService(iput::dbus::Service));
        const auto cleanup = qScopeGuard([&] {
            bus.unregisterService(iput::dbus::Service);
            QDBusConnection::disconnectFromBus(u"library-folder-menu-test"_s);
        });
        test.folders.setLibrary(true);
        test.folders.selectView(u"folders"_s);
        test.connection.start();
        QTRY_VERIFY(test.folders.loaded());
        const auto clips = QDir::home().filePath(u"Videos only"_s);
        const auto job = daemon.AddLibraryFolder(clips, u"music-videos"_s);
        QVERIFY(job.path() != u"/"_s);
        test.show(u"LibraryView"_s,
                  {{u"defaultDevice"_s, QVariant::fromValue<DeviceHandle *>(nullptr)},
                   {u"preview"_s, QVariant::fromValue(&test.player)},
                   {u"folders"_s, QVariant::fromValue(&test.folders)}});
        QVERIFY(test.page);
        auto *items = test.view->findChild<BrowserModel *>(u"libraryItems"_s);
        auto *scope = test.view->findChild<QQuickItem *>(u"libraryScope"_s);
        QVERIFY(!test.view->findChild<QQuickItem *>(u"libraryOpenFolder"_s));
        QVERIFY(items && scope);
        items->selectViewChoice(u"songs"_s);
        QTRY_VERIFY(items->canOpenInFileManager());
        const auto openChoices = [items, &clips] {
            const auto choices = items->openFolderChoices();
            return std::any_of(choices.begin(), choices.end(), [&](const auto &value) {
                const auto choice = value.toMap();
                return choice.value(u"id"_s) == clips && choice.value(u"enabled"_s).toBool();
            });
        };
        QTRY_VERIFY(openChoices());

        const auto menuButton = [&](QStringView menu, const QString &label) -> QQuickItem * {
            auto *popup = test.view->findChild<QObject *>(menu.toString());
            if (!popup || !popup->property("opened").toBool())
                return nullptr;
            auto *list = popup->property("contentItem").value<QQuickItem *>();
            return list ? button(list, label) : nullptr;
        };
        const auto musicLabel = u"~/Music"_s;
        const auto clipsLabel = u"~/Videos only"_s;
        const auto nasLabel = u"/mnt/NAS/Video/Music videos"_s;
        click(test.window, scope);
        QTRY_VERIFY(menuButton(u"libraryScopeMenu", musicLabel));
        auto *offline = menuButton(u"libraryScopeMenu", nasLabel);
        auto *wrongType = menuButton(u"libraryScopeMenu", clipsLabel);
        QVERIFY(offline && !offline->isEnabled());
        verifyReadyImage(imageWithSource(offline, QUrl(u"qrc:/iput/assets/i-folder-off.svg"_s)));
        QVERIFY(wrongType && !wrongType->isEnabled());
        click(test.window, menuButton(u"libraryScopeMenu", musicLabel));
        QTRY_COMPARE(items->folderScope(), QDir::home().filePath(u"Music"_s));
        items->selectFolder({});
        QTRY_VERIFY(items->folderScope().isEmpty());

        iput::test::FileManagerProbe manager;
        QVERIFY(manager.start());
        // The removed header menu's external-open intent now belongs to rows.
        // FileManagerReveal's protocol fallback has its own service tests.
        items->showFolder(clips);
        QTRY_COMPARE(manager.opened, QUrl::fromLocalFile(clips));
        QCOMPARE(items->contentType(), u"music"_s);
        QVERIFY(items->folderScope().isEmpty());
    }

    void cropsMatchDonorGeometry_data() {
        QTest::addColumn<QString>("donorName");
        QTest::addColumn<bool>("transformed");
        QTest::newRow("battery") << u"battery"_s << false;
        QTest::newRow("sync") << u"sync"_s << false;
        QTest::newRow("nested-battery") << u"battery"_s << true;
    }

    void cropsMatchDonorGeometry() {
        QFETCH(QString, donorName);
        QFETCH(bool, transformed);
        QFile source(u":/iput/assets/ipod_top_screen_%1.svg"_s.arg(donorName));
        QVERIFY(source.open(QIODevice::ReadOnly));
        auto donor = source.readAll();
        const bool battery = donorName == u"battery";
        const QRect crop = battery ? QRect(721, 495, 606, 286) : QRect(761, 541, 526, 526);
        const auto layer = u"screen-"_s + donorName;
        DeviceArtwork artwork;
        QByteArray svg;
        if (transformed) {
            donor.replace("<g id=\"ipod\">", "<g id=\"ipod\" transform=\"translate(-13 19)\">");
            donor.replace("<g id=\"screen-group\">",
                          "<g id=\"screen-group\" transform=\"translate(205 230) scale(.8 .64)\">");
            donor.replace("<g id=\"screen-battery\">",
                          "<g transform=\"rotate(9 1024 638)\">"
                          "<g id=\"screen-battery\" transform=\"translate(3 -4)\">");
            donor.replace("<!-- Editable percentage label -->", "</g>");
            svg = DeviceArtworkSvg::draw(donor, {}, {}, layer, u"721 495 606 286"_s);
        } else {
            svg = svgBytes(battery ? artwork.battery(58, lcdInk) : artwork.syncArrows(lcdInk));
        }

        // The donor glyph groups contain no nested groups. Render against the same
        // donor with only that group removed: the chassis and caption cancel out.
        auto withoutGlyph = donor;
        const auto begin = donor.indexOf("<g id=\"" + layer.toUtf8() + '"');
        QVERIFY(begin >= 0);
        const auto end = donor.indexOf("</g>", begin);
        QVERIFY(end > begin);
        withoutGlyph.remove(begin, end + 4 - begin);

        const auto full = renderSvg(donor);
        const auto background = renderSvg(withoutGlyph);
        const auto cropped = renderSvg(svg);
        QCOMPARE(full.size(), QSize(2048, 2048));
        QCOMPARE(background.size(), full.size());
        QCOMPARE(cropped.size(), crop.size());
        const auto expected = pixelBounds(full, [&](QRgb pixel, int x, int y) {
            return qBlue(background.pixel(x, y)) - qBlue(pixel) >= 64;
        });
        const auto actual = pixelBounds(cropped, [](QRgb pixel, int, int) {
                                return qAlpha(pixel) >= 128;
                            }).translated(crop.topLeft());
        QVERIFY(!expected.isEmpty() && !actual.isEmpty());
        const auto matches = [](QPoint a, QPoint b) {
            return qAbs(a.x() - b.x()) <= 1 && qAbs(a.y() - b.y()) <= 1;
        };
        if (!matches(actual.topLeft(), expected.topLeft()) ||
            !matches(actual.bottomRight(), expected.bottomRight()))
            QCOMPARE(actual, expected);
    }

    void liveBatteryUpdatesHeader() {
        DeviceViewFixture fixture;
        int changes = 0;
        int percent = 80;
        connect(&fixture.device, &DeviceHandle::changed, this, [&] {
            ++changes;
            QCOMPARE(fixture.device.lcdIcon(), u"battery"_s);
            QCOMPARE(fixture.device.lcdCharge(), percent);
            QCOMPARE(fixture.device.lcdText(), u"%1%"_s.arg(percent));
            QCOMPARE(fixture.device.batteryDetail(), u"Battery %1%"_s.arg(percent));
        });
        fixture.device.update(batteryProperties(percent), {});
        QCOMPARE(changes, 1);
        QVERIFY(fixture.device.ready());
        QCOMPARE(fixture.device.connectionState(), u"ready"_s);
        fixture.window.resize(200, 200);
        fixture.show(u"DeviceHeaderArt"_s, {{u"device"_s, QVariant::fromValue(&fixture.device)},
                                            {u"connector"_s, QColor(Qt::black)}});
        QVERIFY(!QTest::currentTestFailed());
        auto *lcd = lcdContent(fixture.page);
        QVERIFY(lcd);
        const auto checkHeader = [&] {
            QTRY_COMPARE(lcd->property("charge").toInt(), percent);
            QCOMPARE(lcd->property("caption").toString(), u"%1%"_s.arg(percent));
            QCOMPARE(fixture.page->property("batteryDetail").toString(),
                     u"Battery %1%"_s.arg(percent));
            verifyReadyImage(imageWithSource(lcd, DeviceArtwork().battery(percent, lcdInk)));
        };
        checkHeader();
        QVERIFY(!QTest::currentTestFailed());
        const auto oldSource = DeviceArtwork().battery(percent, lcdInk);
        percent = 20;
        fixture.device.update(batteryProperties(percent), {});
        QCOMPARE(changes, 2);
        checkHeader();
        QVERIFY(!imageWithSource(lcd, oldSource));
    }

    // The artwork is rasterized at its painted size, so its rim keeps antialiased
    // partial-alpha pixels; a 2048 px raster scaled down to 200 px loses most of them.
    void headerArtEdgesAreAntialiased() {
        const auto softEdges = [](const QImage &image) {
            const auto argb = image.convertToFormat(QImage::Format_ARGB32);
            int count = 0;
            for (int y = 0; y < argb.height(); ++y) {
                const auto *row = reinterpret_cast<const QRgb *>(argb.constScanLine(y));
                for (int x = 0; x < argb.width(); ++x)
                    count += qAlpha(row[x]) > 0 && qAlpha(row[x]) < 255;
            }
            return count;
        };
        const QColor connector(Qt::black);
        const auto frame =
            DeviceArtwork().frame(u"lit"_s, QColor(u"#79C6EE"_s), QColor(u"#F7F9FB"_s), connector);
        DeviceViewFixture fixture;
        fixture.device.update(batteryProperties(80), {});
        fixture.window.resize(200, 200);
        fixture.window.setColor(Qt::transparent);
        fixture.show(u"DeviceHeaderArt"_s, {{u"device"_s, QVariant::fromValue(&fixture.device)},
                                            {u"connector"_s, connector}});
        QVERIFY(!QTest::currentTestFailed());
        verifyReadyImage(imageWithSource(fixture.page, frame));
        QVERIFY(!QTest::currentTestFailed());
        auto *lcd = lcdContent(fixture.page);
        QVERIFY(lcd);
        lcd->setVisible(false);
        const auto sized = softEdges(fixture.window.grabWindow());

        QQmlComponent planted(&fixture.engine);
        planted.setData("import QtQuick\nImage { anchors.fill: parent; smooth: true; "
                        "fillMode: Image.PreserveAspectFit }",
                        QUrl(u"qrc:/planted-unsized-image.qml"_s));
        std::unique_ptr<QObject> unsized(
            planted.createWithInitialProperties({{u"source"_s, frame}}));
        auto *image = qobject_cast<QQuickItem *>(unsized.get());
        QVERIFY2(image, qPrintable(planted.errorString()));
        fixture.page->setVisible(false);
        image->setParentItem(fixture.window.contentItem());
        verifyReadyImage(image);
        QVERIFY(!QTest::currentTestFailed());
        const auto aliased = softEdges(fixture.window.grabWindow());
        qInfo("partial-alpha pixels at DPR %g: sized %d, unsized %d",
              fixture.window.effectiveDevicePixelRatio(), sized, aliased);
        QVERIFY2(sized > 2 * aliased, qPrintable(u"%1 vs %2"_s.arg(sized).arg(aliased)));
    }

    void unknownBatteryNeverDrawsBatteryOutline_data() {
        QTest::addColumn<QVariantMap>("battery");
        QTest::addColumn<QString>("glyph");
        QTest::addColumn<QString>("detail");
        QTest::newRow("nothing-known")
            << QVariantMap{{u"BatteryPercent"_s, -1}, {u"BatteryState"_s, u"unknown"_s}}
            << u"plug-connected"_s << u"Battery level isn't available over USB"_s;
        QTest::newRow("charging-unknown-level")
            << QVariantMap{{u"BatteryPercent"_s, -1},
                           {u"BatteryState"_s, u"charging"_s},
                           {u"BatteryDetail"_s, u"Charging"_s},
                           {u"BatteryIcon"_s, u"battery-charging"_s}}
            << u"battery-charging"_s << u"Charging"_s;
    }

    void unknownBatteryNeverDrawsBatteryOutline() {
        QFETCH(QVariantMap, battery);
        QFETCH(QString, glyph);
        QFETCH(QString, detail);
        DeviceViewFixture fixture;
        battery.insert(u"Guid"_s, u"000A270021000001"_s);
        battery.insert(u"State"_s, u"ready"_s);
        fixture.device.update(battery, {});
        fixture.window.resize(200, 200);
        fixture.show(u"DeviceHeaderArt"_s, {{u"device"_s, QVariant::fromValue(&fixture.device)},
                                            {u"connector"_s, QColor(Qt::black)}});
        QVERIFY(!QTest::currentTestFailed());
        auto *lcd = lcdContent(fixture.page);
        QVERIFY(lcd);
        QCOMPARE(lcd->property("glyph").toString(), glyph);
        QVERIFY(lcd->property("caption").toString().isEmpty());
        QCOMPARE(fixture.page->property("batteryDetail").toString(), detail);
        const std::function<QQuickItem *(QQuickItem *, const std::function<bool(QUrl)> &)> find =
            [&](QQuickItem *item, const std::function<bool(QUrl)> &matches) -> QQuickItem * {
            if (item->isVisible() && item->metaObject()->indexOfProperty("source") >= 0 &&
                matches(item->property("source").toUrl()))
                return item;
            for (auto *child : item->childItems()) {
                if (auto *found = find(child, matches))
                    return found;
            }
            return nullptr;
        };
        auto *icon = find(lcd, [&](const QUrl &source) {
            return source.toString().endsWith(u"i-%1.svg"_s.arg(glyph));
        });
        QVERIFY(icon);
        QTRY_VERIFY(!icon->size().isEmpty());
        // The supplied battery outline must not be drawn for an unknown level.
        QVERIFY(!find(fixture.page, [](const QUrl &source) {
            return source.scheme() == u"data" && svgBytes(source).contains("battery-body");
        }));
    }

    void centersLcdInFrameViewport_data() {
        QTest::addColumn<QSize>("headerSize");
        QTest::addColumn<QPointF>("origin");
        QTest::newRow("square") << QSize(200, 200) << QPointF(36.82, 28.03);
        QTest::newRow("landscape") << QSize(320, 200) << QPointF(96.82, 28.03);
        QTest::newRow("portrait") << QSize(200, 320) << QPointF(36.82, 88.03);
    }

    void centersLcdInFrameViewport() {
        QFETCH(QSize, headerSize);
        QFETCH(QPointF, origin);
        DeviceViewFixture fixture;
        fixture.device.update(batteryProperties(80), {});
        fixture.window.resize(headerSize);
        const QColor connector(Qt::black);
        fixture.show(u"DeviceHeaderArt"_s, {{u"device"_s, QVariant::fromValue(&fixture.device)},
                                            {u"connector"_s, connector}});
        QVERIFY(!QTest::currentTestFailed());
        auto *header = fixture.page;
        auto *lcd = lcdContent(header);
        QVERIFY(lcd);
        QCOMPARE(QSizeF(header->implicitWidth(), header->implicitHeight()), QSizeF(200, 200));
        // Match the real loaded frame without depending on the viewport's object tree.
        const auto frame =
            DeviceArtwork().frame(u"lit"_s, QColor(u"#79C6EE"_s), QColor(u"#F7F9FB"_s), connector);
        verifyReadyImage(imageWithSource(header, frame));
        QVERIFY(!QTest::currentTestFailed());
        const auto rect = lcd->mapRectToItem(header, lcd->boundingRect());
        const auto expected = QRectF(origin, QSizeF(126.37, 99.61));
        if (qAbs(rect.x() - expected.x()) > 0.5 || qAbs(rect.y() - expected.y()) > 0.5 ||
            qAbs(rect.width() - expected.width()) > 0.5 ||
            qAbs(rect.height() - expected.height()) > 0.5)
            QCOMPARE(rect, expected);
    }

    void syncRotationDoesNotLeakIntoBattery() {
        DeviceViewFixture fixture;
        fixture.window.resize(260, 204);
        fixture.window.setColor(Qt::white);
        fixture.show(u"LcdContent"_s, {{u"glyph"_s, u"battery"_s},
                                       {u"caption"_s, u"80%"_s},
                                       {u"charge"_s, 80},
                                       {u"reducedMotion"_s, true}});
        QVERIFY(!QTest::currentTestFailed());
        auto *lcd = fixture.page;
        const auto battery = DeviceArtwork().battery(80, lcdInk);
        const auto arrows = DeviceArtwork().syncArrows(lcdInk);
        const auto scene = [&] { return fixture.window.grabWindow(); };
        verifyReadyImage(imageWithSource(lcd, battery));
        QVERIFY(!QTest::currentTestFailed());
        const auto idle = scene();
        QVERIFY(!idle.isNull());

        QVERIFY(lcd->setProperty("glyph", u"sync"_s));
        QVERIFY(lcd->setProperty("caption", u"2 of 7"_s));
        auto *sync = imageWithSource(lcd, arrows);
        verifyReadyImage(sync);
        QVERIFY(!QTest::currentTestFailed());
        const auto upright = scene();
        QVERIFY(!upright.isNull() && upright != idle);
        QCOMPARE(upright.size(), fixture.window.size());
        auto *slot = sync->parentItem();
        const auto glyphRect = slot->mapRectToScene(slot->boundingRect()).toAlignedRect();
        QVERIFY(!glyphRect.isEmpty() && upright.rect().contains(glyphRect));
        const int captionTop = glyphRect.bottom() + 3;
        const QRect captionRect(0, captionTop, upright.width(), upright.height() - captionTop);
        const auto hasRotated = [&] {
            const auto frame = scene();
            if (frame.size() != upright.size())
                return false;
            int different = 0;
            for (int y = glyphRect.top(); y <= glyphRect.bottom(); ++y) {
                for (int x = glyphRect.left(); x <= glyphRect.right(); ++x)
                    different += frame.pixel(x, y) != upright.pixel(x, y);
            }
            return different > 200 && frame.copy(captionRect) == upright.copy(captionRect);
        };
        QVERIFY(lcd->setProperty("reducedMotion", false));
        QTRY_VERIFY(hasRotated());
        QVERIFY(lcd->setProperty("glyph", u"battery"_s));
        QVERIFY(lcd->setProperty("caption", u"80%"_s));
        verifyReadyImage(imageWithSource(lcd, battery));
        QTRY_COMPARE(scene(), idle);

        QVERIFY(lcd->setProperty("glyph", u"sync"_s));
        QVERIFY(lcd->setProperty("caption", u"2 of 7"_s));
        verifyReadyImage(imageWithSource(lcd, arrows));
        QTRY_VERIFY(hasRotated());
        QVERIFY(lcd->setProperty("reducedMotion", true));
        QTRY_COMPARE(scene(), upright);
    }

    void dialogActionsUsePackagedGlyphsAndRouteClicks() {
        DeviceViewFixture fixture;
        fixture.show(u"DialogActions"_s, {{u"acceptText"_s, u"Save"_s}});
        QVERIFY(!QTest::currentTestFailed());
        auto *save = button(fixture.page, u"Save"_s);
        auto *cancel = button(fixture.page, u"Cancel"_s);
        QVERIFY(save && cancel);

        const auto checkGlyph = [](QQuickItem *action, const QUrl &source) {
            QCOMPARE(action->property("glyph").toUrl(), source);
            auto *content = action->property("contentItem").value<QQuickItem *>();
            verifyReadyImage(imageWithSource(content, source));
        };
        checkGlyph(save, QUrl(u"qrc:/iput/assets/i-check.svg"_s));
        checkGlyph(cancel, QUrl(u"qrc:/iput/assets/i-close.svg"_s));
        QVERIFY(!QTest::currentTestFailed());

        QSignalSpy accepted(fixture.page, SIGNAL(accepted()));
        QSignalSpy rejected(fixture.page, SIGNAL(rejected()));
        QVERIFY(accepted.isValid() && rejected.isValid());
        click(fixture.window, save);
        QCOMPARE(accepted.size(), 1);
        QVERIFY(rejected.isEmpty());
        click(fixture.window, cancel);
        QCOMPARE(accepted.size(), 1);
        QCOMPARE(rejected.size(), 1);
    }

    void sidebarWordmarkPicksLibrary() {
        DeviceViewFixture fixture;
        fixture.window.resize(76, 680);
        fixture.show(u"Sidebar"_s, {{u"devices"_s, QVariant::fromValue(fixture.session.devices())},
                                    {u"selectedDevice"_s, QVariant::fromValue(&fixture.device)},
                                    {u"page"_s, 0},
                                    {u"folderCount"_s, u"0 folders"_s}});
        QVERIFY(!QTest::currentTestFailed());
        const auto *meta = fixture.page->metaObject();
        QCOMPARE(meta->indexOfProperty("appIconSource"), -1);
        QCOMPARE(meta->indexOfSignal("homePicked()"), -1);
        QSignalSpy picked(fixture.page, SIGNAL(libraryPicked()));
        QVERIFY(picked.isValid());

        auto *wordmark = imageWithSource(fixture.page, QUrl(u"qrc:/iput/assets/wordmark.png"_s));
        verifyReadyImage(wordmark);
        QVERIFY(!QTest::currentTestFailed());
        click(fixture.window, wordmark);
        QCOMPARE(picked.size(), 1);
    }

    void browserTabsUsePackagedGlyphsAndKeepBrowseIds() {
        DeviceViewFixture fixture;
        fixture.show(u"BrowserTabs"_s);
        QVERIFY(!QTest::currentTestFailed());
        QSignalSpy picked(fixture.page, SIGNAL(picked(QString)));
        QVERIFY(picked.isValid());
        const struct {
            QString label;
            QString icon;
            QString id;
        } tabs[] = {{u"Playlists"_s, u"i-playlist.svg"_s, u"playlists"_s},
                    {u"Artists"_s, u"i-user.svg"_s, u"artists"_s},
                    {u"Albums"_s, u"i-disc.svg"_s, u"albums"_s},
                    {u"Songs"_s, u"i-music.svg"_s, u"songs"_s},
                    {u"Music Videos"_s, u"i-movie.svg"_s, u"music-videos"_s}};
        for (const auto &entry : tabs) {
            auto *tab = button(fixture.page, entry.label);
            QVERIFY2(tab, qPrintable(entry.label));
            const QUrl source(u"qrc:/iput/assets/"_s + entry.icon);
            auto *content = tab->property("contentItem").value<QQuickItem *>();
            verifyReadyImage(imageWithSource(content, source));
            QVERIFY(!QTest::currentTestFailed());
            click(fixture.window, tab);
            QCOMPARE(picked.size(), 1);
            QCOMPARE(picked.takeFirst().constFirst().toString(), entry.id);
        }
    }

    void centersRailArtworkInDeviceTarget() {
        DeviceViewFixture fixture;
        // The rail delegate's bindings: the name and the connection state as detail.
        QQmlComponent component(&fixture.engine);
        component.setData("import IPut.App\nSourceButton { text: device?.sidebarName ?? \"\"; "
                          "detail: device?.railConnectionLabel ?? \"\" }",
                          QUrl(u"qrc:/rail-source-button.qml"_s));
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> source(component.createWithInitialProperties(
            {{u"device"_s, QVariant::fromValue(&fixture.device)}, {u"width"_s, 76}}));
        auto *tile = qobject_cast<QQuickItem *>(source.get());
        QVERIFY2(tile, qPrintable(component.errorString()));
        tile->setParentItem(fixture.window.contentItem());
        auto *lane = tile->property("contentItem").value<QQuickItem *>();
        QVERIFY(lane);
        QQuickItem *artwork = nullptr;
        for (auto *child : lane->childItems()) {
            if (child->isVisible() && child->property("preserveAssetMargins").toBool()) {
                QVERIFY(!artwork);
                artwork = child;
            }
        }
        QVERIFY(artwork);
        QCOMPARE(tile->size(), QSizeF(76, 82));
        QCOMPARE(lane->size(), tile->size());
        QCOMPARE(artwork->size(), QSizeF(68, 68));
        QCOMPARE(artwork->mapToItem(tile, QPointF(34, 34)), QPointF(38, 41));
        QCOMPARE(artwork->childItems().constFirst()->size(), artwork->size());
        QVERIFY(!imageWithSource(lane, QUrl(u"qrc:/iput/assets/i-device-tablet.svg"_s)));
        QCOMPARE(fixture.device.railConnectionLabel(), u"Disconnected"_s);
        QCOMPARE(artwork->opacity(), 0.45);
        QVERIFY(tile->property("sourceDescription").toString().endsWith(u" - Disconnected"_s));
        auto connected = batteryProperties(80);
        connected.insert(u"Name"_s, u"Blue iPod"_s);
        fixture.device.update(connected, {});
        QCOMPARE(fixture.device.railConnectionLabel(), u"Connected"_s);
        QCOMPARE(artwork->opacity(), 1);
        QCOMPARE(tile->property("sourceDescription").toString(), u"Blue iPod - Connected"_s);
        QObject *tip = nullptr;
        for (auto *child : tile->findChildren<QObject *>()) {
            if (QByteArray(child->metaObject()->className()).startsWith("AppToolTip"))
                tip = child;
        }
        QVERIFY(tip);
        QCOMPARE(tip->property("text").toString(), tile->property("sourceDescription").toString());
    }

    void artworkPaintsCenterButtonInBodyColor() {
        const DeviceArtwork artwork;
        const QColor body(u"#79C6EE"_s), wheel(u"#D1D1D4"_s), screen(u"#E3EBF1"_s);
        struct Drawing {
            QUrl source;
            QPoint button, wheel;
        };
        const QList<Drawing> drawings{
            {artwork.miniature(body, wheel, screen), {1024, 1318}, {1024, 1500}},
            {artwork.frame(u"lit"_s, body, wheel, Qt::black), {1024, 2000}, {1024, 1700}},
            {artwork.frame(u"off"_s, body, wheel, Qt::black), {1024, 2000}, {1024, 1700}},
            {artwork.frame(u"unplugged"_s, body, wheel, Qt::black), {1024, 48}, {1024, 348}}};
        for (const auto &drawing : drawings) {
            const auto image = renderSvg(svgBytes(drawing.source));
            QCOMPARE(image.size(), QSize(2048, 2048));
            QCOMPARE(image.pixelColor(drawing.button), body);
            QCOMPARE(image.pixelColor(drawing.wheel), wheel);
        }
    }

    void settingsPreviewDrawsUserArtWithAccentMenu() {
        DeviceViewFixture fixture;
        fixture.window.resize(1280, 800);
        const QColor body(u"#79C6EE"_s), wheel(u"#F7F9FB"_s), accent(u"#E0457B"_s);
        const QColor screen(u"#E3EBF1"_s);
        fixture.show(u"DevicePreviewColumn"_s, {{u"bodyColor"_s, body},
                                                {u"wheelColor"_s, wheel},
                                                {u"accentColor"_s, accent},
                                                {u"accentInk"_s, QColor(Qt::white)}});
        QVERIFY(!QTest::currentTestFailed());
        auto *art = imageWithSource(fixture.page, DeviceArtwork().miniature(body, wheel, screen));
        verifyReadyImage(art);
        QVERIFY(!QTest::currentTestFailed());
        QList<QQuickItem *> rows;
        const std::function<void(QQuickItem *)> collect = [&](QQuickItem *item) {
            if (item->property("highlighted").isValid())
                rows.append(item);
            for (auto *child : item->childItems())
                collect(child);
        };
        collect(fixture.page);
        QCOMPARE(rows.size(), 4);
        int highlighted = 0;
        for (auto *row : rows) {
            if (row->property("highlighted").toBool()) {
                ++highlighted;
                QCOMPARE(row->property("color").value<QColor>(), accent);
            }
            // The menu sits on the artwork's screen.
            QVERIFY(art->mapRectToScene(art->boundingRect())
                        .contains(row->mapRectToScene(row->boundingRect())));
        }
        QCOMPARE(highlighted, 1);
        const QColor black(u"#26272B"_s);
        QVERIFY(fixture.page->setProperty("bodyColor", black));
        verifyReadyImage(
            imageWithSource(fixture.page, DeviceArtwork().miniature(black, wheel, screen)));
    }

    void accentPickerPadsContentEvenly() {
        DeviceViewFixture fixture;
        fixture.show(u"AccentPicker"_s, {{u"device"_s, QVariant::fromValue(&fixture.device)},
                                         {u"bodyColor"_s, QColor(u"#79C6EE"_s)},
                                         {u"wheelColor"_s, QColor(u"#F7F9FB"_s)}});
        QVERIFY(!QTest::currentTestFailed());
        for (const auto &label : {u"Device"_s, u"Click wheel"_s}) {
            auto *option = button(fixture.page, label);
            QVERIFY2(option, qPrintable(label));
            QTRY_VERIFY(!option->size().isEmpty());
            auto *content = option->property("contentItem").value<QQuickItem *>();
            QVERIFY(content);
            QRectF parts;
            for (auto *part : content->childItems()) {
                if (part->isVisible())
                    parts |= part->mapRectToScene(part->boundingRect());
            }
            QVERIFY(!parts.isEmpty());
            const auto face = option->mapRectToScene(option->boundingRect());
            const auto left = parts.left() - face.left();
            const auto right = face.right() - parts.right();
            QVERIFY2(left > 0 && qAbs(left - right) <= 0.5,
                     qPrintable(u"%1: left %2, right %3"_s.arg(label).arg(left).arg(right)));
        }
    }

    void paletteColorSelectsPaletteButtonWithoutWidening_data() {
        QTest::addColumn<QSize>("windowSize");
        QTest::newRow("default") << QSize(1280, 800);
        QTest::newRow("minimum") << QSize(1100, 600);
    }

    void paletteColorSelectsPaletteButtonWithoutWidening() {
        QFETCH(QSize, windowSize);
        iput::app::AppIcon icon; // Outlives the view that reads it.
        DeviceViewFixture fixture;
        fixture.window.resize(windowSize);
        const QColor orange(u"#DA6C10"_s);
        IPut::Client::Snapshot snapshot;
        snapshot.devices[iput::dbus::Devices + u"000A270021000009"_s] = {
            {u"Guid"_s, u"000A270021000009"_s},
            {u"Name"_s, u"Blue iPod"_s},
            {u"WheelColor"_s, orange.name()}};
        fixture.session.devices()->update(snapshot, false);
        fixture.show(u"SettingsView"_s, {{u"folders"_s, QVariant::fromValue(&fixture.folders)},
                                         {u"appIcon"_s, QVariant::fromValue(&icon)}});
        QVERIFY(!QTest::currentTestFailed());

        auto *palette = button(fixture.page, u"Orange (from palette)"_s);
        QVERIFY(palette);
        QVERIFY(palette->property("selected").toBool());
        QCOMPARE(palette->property("surface").value<QColor>(), orange);
        QList<QQuickItem *> swatches;
        collectSwatches(fixture.page, swatches);
        QCOMPARE(swatches.size(), 12); // Two rows of default plus five featured colors.
        for (auto *swatch : std::as_const(swatches))
            QVERIFY(swatch->property("sample").value<QColor>() != orange);
        QVERIFY(QRectF(QPointF(), windowSize)
                    .contains(palette->mapRectToScene(palette->boundingRect())));
        QList<QQuickItem *> flickables;
        visibleFlickables(fixture.page, flickables);
        QVERIFY(!flickables.isEmpty());
        for (auto *flickable : std::as_const(flickables))
            QVERIFY2(flickable->property("contentWidth").toReal() <= flickable->width(),
                     "Settings must not scroll horizontally");
    }

    // A choice option's name is what you choose: every option paints its catalog label,
    // whole and inside the option.
    void choiceOptionsShowCatalogLabels_data() {
        QTest::addColumn<QSize>("windowSize");
        QTest::newRow("default") << QSize(1280, 800);
        QTest::newRow("minimum") << QSize(1100, 600);
    }

    void choiceOptionsShowCatalogLabels() {
        using IPut::Client::ChoiceKind;
        QFETCH(QSize, windowSize);
        const auto verifyLabels = [](QQuickItem *root, ChoiceKind kind) {
            for (const auto &choice : IPut::Client::choices(kind)) {
                auto *option = button(root, choice.label);
                QVERIFY2(option, qPrintable(choice.label));
                QTRY_VERIFY(!option->size().isEmpty());
                const auto face = option->mapRectToScene(option->boundingRect());
                QList<QQuickItem *> labels;
                const std::function<void(QQuickItem *)> collect = [&](QQuickItem *item) {
                    if (!item->isVisible())
                        return;
                    if (item->inherits("QQuickText") &&
                        item->property("text").toString() == choice.label)
                        labels.append(item);
                    for (auto *child : item->childItems())
                        collect(child);
                };
                collect(option);
                QVERIFY2(labels.size() == 1, qPrintable(choice.label));
                auto *label = labels.first();
                QVERIFY2(label->width() > 0 && label->height() > 0, qPrintable(choice.label));
                QVERIFY2(!label->property("truncated").toBool(), qPrintable(choice.label));
                const auto shown = label->mapRectToScene(label->boundingRect());
                QVERIFY2(face.adjusted(-0.5, -0.5, 0.5, 0.5).contains(shown),
                         qPrintable(choice.label));
            }
        };

        iput::app::AppIcon icon; // Outlives the view that reads it.
        DeviceViewFixture fixture;
        fixture.window.resize(windowSize);
        IPut::Client::Snapshot snapshot;
        snapshot.devices[iput::dbus::Devices + u"000A270021000009"_s] = {
            {u"Guid"_s, u"000A270021000009"_s}, {u"Name"_s, u"Blue iPod"_s}};
        fixture.session.devices()->update(snapshot, false);
        fixture.show(u"SettingsView"_s, {{u"folders"_s, QVariant::fromValue(&fixture.folders)},
                                         {u"appIcon"_s, QVariant::fromValue(&icon)}});
        QVERIFY(!QTest::currentTestFailed());
        for (auto kind : {ChoiceKind::PlugAction, ChoiceKind::BackupPolicy, ChoiceKind::Accent,
                          ChoiceKind::Framing, ChoiceKind::AudioFormat}) {
            verifyLabels(fixture.page, kind);
            QVERIFY(!QTest::currentTestFailed());
        }

        // The setup wizard's Plug-in step shows each option with its detail.
        fixture.show(u"PlugActionPicker"_s, {{u"value"_s, u"open"_s}, {u"detailed"_s, true}});
        QVERIFY(!QTest::currentTestFailed());
        fixture.page->setSize(
            QSizeF(fixture.page->implicitWidth(), fixture.page->implicitHeight()));
        verifyLabels(fixture.page, ChoiceKind::PlugAction);
    }

    void framingCardsStaySquare() {
        DeviceViewFixture fixture;
        fixture.show(u"VideoFramingCards"_s, {{u"value"_s, u"fill"_s}});
        QVERIFY(!QTest::currentTestFailed());
        // Settings and the wizard lay the cards out at their own size.
        fixture.page->setSize(
            QSizeF(fixture.page->implicitWidth(), fixture.page->implicitHeight()));
        for (const auto &label : {u"Fill the screen"_s, u"Show the whole picture"_s}) {
            auto *card = button(fixture.page, label);
            QVERIFY2(card, qPrintable(label));
            QTRY_VERIFY(!card->size().isEmpty());
            QCOMPARE(card->width(), card->height());
            QCOMPARE(card->property("leftPadding").toReal(), card->property("topPadding").toReal());
            QCOMPARE(card->property("rightPadding").toReal(),
                     card->property("leftPadding").toReal());
        }
    }

    void storageUsesEffectiveMusicColor() {
        auto *hints = QGuiApplication::styleHints();
        hints->setColorScheme(Qt::ColorScheme::Light);
        const auto restoreScheme = qScopeGuard([hints] { hints->unsetColorScheme(); });
        DeviceViewFixture fixture;
        fixture.show();
        QVERIFY(!QTest::currentTestFailed());

        const auto update = [&](const QString &primary, const QString &secondary) {
            QVERIFY(QQmlProperty::write(fixture.page, u"palette.highlight"_s, QColor(primary)));
            fixture.device.update(
                {{u"Guid"_s, u"000A270021000001"_s}, {u"SecondaryAccentColor"_s, secondary}}, {});
        };
        update(u"#ff5000"_s, u"#f7f9fb"_s);
        QCOMPARE(fixture.page->property("secondaryMark").value<QColor>(), QColor(u"#7e7f80"_s));
        QCOMPARE(fixture.page->property("videoSwatch").value<QColor>(), QColor(u"#ff5000"_s));
        update(u"#d12b40"_s, u"#191b1e"_s);
        QCOMPARE(fixture.page->property("secondaryMark").value<QColor>(), QColor(u"#191b1e"_s));
        QCOMPARE(fixture.page->property("videoSwatch").value<QColor>(), QColor(u"#d12b40"_s));
    }

    void unavailableSyncKeepsDimAccent() {
        DeviceViewFixture fixture;
        const auto update = [&](bool linked, bool syncing) {
            fixture.device.update({{u"Guid"_s, u"000A270021000001"_s},
                                   {u"State"_s, syncing ? u"syncing"_s : u"ready"_s},
                                   {u"SyncEjectLinked"_s, linked},
                                   {u"CanSync"_s, false},
                                   {u"CanEject"_s, false},
                                   {u"CanStopSync"_s, syncing}},
                                  {{u"Kind"_s, u"sync"_s}, {u"State"_s, u"running"_s}});
        };
        update(false, false);
        fixture.show();
        QVERIFY(!QTest::currentTestFailed());
        auto *sync = button(fixture.page, u"Sync"_s);
        auto *eject = button(fixture.page, u"Eject"_s);
        auto *combined = button(fixture.page, u"Sync and eject"_s);
        QVERIFY(sync && eject && combined);
        const auto checkFace = [](QQuickItem *face, qreal opacity, bool usesNormalColors) {
            auto *background = face->property("background").value<QQuickItem *>();
            auto *content = face->property("contentItem").value<QQuickItem *>();
            QVERIFY(background && content);
            QCOMPARE(background->opacity(), opacity);
            QCOMPARE(content->opacity(), opacity);
            if (usesNormalColors) {
                QCOMPARE(background->property("color"), face->property("surface"));
                if (!face->isEnabled())
                    QCOMPARE(QQmlProperty::read(background, u"border.color"_s),
                             face->property("edge"));
                QCOMPARE(face->property("displayInk"), face->property("foreground"));
            } else {
                QVERIFY(background->property("color") != face->property("surface"));
                QVERIFY(face->property("displayInk") != face->property("foreground"));
            }
        };
        QVERIFY(sync->isVisible() && !sync->isEnabled());
        QVERIFY(eject->isVisible() && !eject->isEnabled());
        checkFace(sync, 0.38, true);
        checkFace(eject, 1.0, false);

        update(true, false);
        QVERIFY(!combined->isEnabled());
        QTRY_COMPARE(combined->opacity(), 1.0);
        checkFace(combined, 0.38, true);

        update(true, true);
        auto *stop = button(fixture.page, u"Stop sync"_s, true);
        QVERIFY(stop);
        QTRY_COMPARE(stop->opacity(), 1.0);
        checkFace(stop, 1.0, true);
    }

    void switchesInteractionAndHandsOffFocus() {
        DeviceViewFixture fixture;
        auto &device = fixture.device;
        auto &window = fixture.window;
        const auto update = [&](bool linked, bool canSync = true, bool canEject = true,
                                bool syncing = false, bool canStop = false) {
            device.update({{u"Guid"_s, u"000A270021000001"_s},
                           {u"State"_s, syncing ? u"syncing"_s : u"ready"_s},
                           {u"SyncEjectLinked"_s, linked},
                           {u"CanSync"_s, canSync},
                           {u"CanStopSync"_s, canStop},
                           {u"CanEject"_s, canEject}},
                          {{u"Kind"_s, u"sync"_s}, {u"State"_s, u"running"_s}});
        };
        update(false);

        fixture.show();
        QVERIFY(!QTest::currentTestFailed());
        auto *page = fixture.page;

        auto *sync = button(page, u"Sync"_s);
        auto *eject = button(page, u"Eject"_s);
        auto *combined = button(page, u"Sync and eject"_s);
        auto *toggle = button(page, u"Link Sync and Eject"_s);
        const auto *bracket = page->findChild<QQuickItem *>(u"syncEjectLink"_s);
        QVERIFY(sync && eject && combined && toggle && bracket);
        QVERIFY(sync->isEnabled() && eject->isEnabled());
        sync->forceActiveFocus(Qt::TabFocusReason);
        QCOMPARE(window.activeFocusItem(), sync);
        update(true);
        QVERIFY(sync->isVisible()); // It has just started fading out.
        QVERIFY(!sync->isEnabled() && !eject->isEnabled());
        QVERIFY(combined->isEnabled());
        QTRY_VERIFY(combined->hasActiveFocus() || toggle->hasActiveFocus());
        QTRY_VERIFY(combined->isVisible());
        QVERIFY(bracket->isVisible() && toggle->isVisible());

        combined->forceActiveFocus(Qt::TabFocusReason);
        QCOMPARE(window.activeFocusItem(), combined);
        update(false);
        QVERIFY(combined->isVisible());
        QVERIFY(!combined->isEnabled());
        QVERIFY(sync->isEnabled() && eject->isEnabled());
        QTRY_VERIFY(sync->hasActiveFocus() || toggle->hasActiveFocus());
        QTRY_VERIFY(sync->isVisible());

        sync->forceActiveFocus(Qt::TabFocusReason);
        update(true, false);
        QVERIFY(!combined->isEnabled());
        QTRY_VERIFY(toggle->hasActiveFocus());
        update(false, false, true);
        QVERIFY(!sync->isEnabled());
        QVERIFY(eject->isEnabled());
        QVERIFY(toggle->hasActiveFocus()); // Unrelated focus is not stolen.

        update(false, false, false, true, true);
        auto *stopSquare = button(page, u"Stop sync"_s, true);
        QVERIFY(stopSquare);
        QTRY_VERIFY(stopSquare->isVisible());
        QVERIFY(!sync->isEnabled() && !eject->isEnabled());
        QVERIFY(eject->isVisible() && bracket->isVisible() && toggle->isVisible());
        QCOMPARE(stopSquare->mapRectToScene(stopSquare->boundingRect()),
                 sync->mapRectToScene(sync->boundingRect()));
        stopSquare->forceActiveFocus(Qt::TabFocusReason);
        update(true, false, false, true, true);
        QVERIFY(!stopSquare->isEnabled());
        auto *stopWide = button(page, u"Stop sync"_s, true);
        QVERIFY(stopWide && stopWide != stopSquare);
        QTRY_VERIFY(toggle->hasActiveFocus() || stopWide->hasActiveFocus());
        QTRY_VERIFY(stopWide->isVisible());
        QTRY_VERIFY(!combined->isVisible() && !eject->isVisible());
        QVERIFY(!bracket->isVisible() && !toggle->isVisible());
        QCOMPARE(stopWide->mapRectToScene(stopWide->boundingRect()),
                 combined->mapRectToScene(combined->boundingRect()));
        QVERIFY(!button(page, u"Eject"_s, true));
        update(true, false, false, true, false);
        QVERIFY(!button(page, u"Stop sync"_s, true));
        QVERIFY(stopWide->isVisible());
        QVERIFY(!bracket->isVisible());
        update(true);
        QTRY_VERIFY(bracket->isVisible() && combined->isVisible() && !stopWide->isVisible());
    }

    void linkKeepsFocusUntilLinkedSyncSnapshot() {
        DeviceViewFixture fixture;
        auto snapshot = batteryProperties(80);
        snapshot.insert(u"CanSync"_s, true);
        snapshot.insert(u"CanEject"_s, true);
        fixture.device.update(snapshot, {});
        fixture.show();
        QVERIFY(!QTest::currentTestFailed());
        auto *toggle = button(fixture.page, u"Link Sync and Eject"_s);
        auto *combined = button(fixture.page, u"Sync and eject"_s);
        auto *bracket = fixture.page->findChild<QQuickItem *>(u"syncEjectLink"_s);
        QVERIFY(toggle && combined && bracket);
        toggle->forceActiveFocus(Qt::TabFocusReason);
        QCOMPARE(fixture.window.activeFocusItem(), toggle);

        snapshot.insert(u"State"_s, u"syncing"_s);
        snapshot.insert(u"CanSync"_s, false);
        snapshot.insert(u"CanEject"_s, false);
        snapshot.insert(u"CanStopSync"_s, true);
        fixture.device.update(snapshot, {});
        auto *squareStop = button(fixture.page, u"Stop sync"_s, true);
        QVERIFY(squareStop);
        QTRY_VERIFY(squareStop->isVisible());
        QVERIFY(bracket->isVisible() && toggle->isVisible() && toggle->isEnabled());
        QCOMPARE(fixture.window.activeFocusItem(), toggle);

        QSignalSpy activated(bracket, SIGNAL(activated()));
        QVERIFY(activated.isValid());
        QTest::keyClick(&fixture.window, Qt::Key_Return);
        QCOMPARE(activated.size(), 1);
        QVERIFY(!fixture.device.syncEjectLinked());
        QVERIFY(toggle->isVisible());
        QCOMPARE(fixture.window.activeFocusItem(), toggle);

        // The daemon snapshot, not activation itself, makes the link disappear.
        snapshot.insert(u"SyncEjectLinked"_s, true);
        fixture.device.update(snapshot, {});
        auto *wideStop = button(fixture.page, u"Stop sync"_s, true);
        QVERIFY(wideStop && wideStop != squareStop);
        QTRY_VERIFY(!bracket->isVisible() && !toggle->isVisible());
        QTRY_COMPARE(wideStop->opacity(), 1.0);
        QVERIFY(wideStop->isVisible() && wideStop->isEnabled());
        QCOMPARE(wideStop->mapRectToScene(wideStop->boundingRect()),
                 combined->mapRectToScene(combined->boundingRect()));
        QTRY_COMPARE(fixture.window.activeFocusItem(), wideStop);
    }

    void linkedSyncSnapshotHandsOffOnlyLinkFocus_data() {
        QTest::addColumn<bool>("canStop");
        QTest::addColumn<bool>("focusLink");
        QTest::newRow("stoppable") << true << true;
        QTest::newRow("non-stoppable") << false << true;
        QTest::newRow("unrelated-stoppable") << true << false;
        QTest::newRow("unrelated-non-stoppable") << false << false;
    }

    void linkedSyncSnapshotHandsOffOnlyLinkFocus() {
        QFETCH(bool, canStop);
        QFETCH(bool, focusLink);
        DeviceViewFixture fixture;
        auto snapshot = batteryProperties(80);
        snapshot.insert(u"SyncEjectLinked"_s, true);
        snapshot.insert(u"CanSync"_s, true);
        snapshot.insert(u"StatusText"_s, u"Ready to sync"_s);
        fixture.device.update(snapshot, {});
        fixture.show();
        QVERIFY(!QTest::currentTestFailed());
        auto *toggle = button(fixture.page, u"Unlink"_s);
        auto *combined = button(fixture.page, u"Sync and eject"_s);
        auto *tab = button(fixture.page, u"Songs"_s);
        QVERIFY(toggle && combined && tab);
        auto *start = focusLink ? toggle : tab;
        QVERIFY(start->isVisible() && start->isEnabled());
        start->forceActiveFocus(Qt::TabFocusReason);
        QCOMPARE(fixture.window.activeFocusItem(), start);

        snapshot.insert(u"State"_s, u"syncing"_s);
        snapshot.insert(u"CanSync"_s, false);
        snapshot.insert(u"CanStopSync"_s, canStop);
        snapshot.insert(u"StatusText"_s, u"Syncing"_s);
        fixture.device.update(snapshot, {{u"Kind"_s, u"sync"_s}, {u"State"_s, u"running"_s}});
        QTRY_VERIFY(!toggle->isVisible());
        QTRY_VERIFY(!combined->isVisible());

        if (!focusLink) {
            QCOMPARE(fixture.window.activeFocusItem(), tab);
        } else if (canStop) {
            auto *stop = button(fixture.page, u"Stop sync"_s, true);
            QVERIFY(stop && stop->isVisible());
            QCOMPARE(stop->mapRectToScene(stop->boundingRect()),
                     combined->mapRectToScene(combined->boundingRect()));
            QTRY_COMPARE(fixture.window.activeFocusItem(), stop);
        } else {
            QVERIFY(!button(fixture.page, u"Stop sync"_s, true));
            const auto atStatusArt = [&] {
                const auto *item = fixture.window.activeFocusItem();
                return item && item->isVisible() && item->isEnabled() && item->activeFocusOnTab() &&
                       item->property("statusText").toString() == u"Syncing"_s;
            };
            QTRY_VERIFY(atStatusArt());
        }
    }

    void backupSitsLeftOfSyncAndBecomesStop() {
        DeviceViewFixture fixture;
        const auto update = [&](const QString &state, bool canBackup, const QVariantMap &job) {
            fixture.device.update(
                {{u"Guid"_s, u"000A270021000001"_s},
                 {u"State"_s, state},
                 {u"CanSync"_s, state == u"ready"_s && job.isEmpty()},
                 {u"CanEject"_s, state == u"ready"_s},
                 {u"CanStopSync"_s, state == u"syncing"_s},
                 {u"CanBackup"_s, canBackup},
                 {u"ActiveJob"_s,
                  job.isEmpty() ? u"/"_s : QString::fromLatin1(iput::dbus::Jobs) + u"1"_s}},
                job);
        };
        update(u"ready"_s, true, {});
        fixture.show();
        QVERIFY(!QTest::currentTestFailed());
        auto *page = fixture.page;
        auto *backup = button(page, u"Backup"_s);
        auto *sync = button(page, u"Sync"_s);
        auto *eject = button(page, u"Eject"_s);
        auto *bracket = page->findChild<QQuickItem *>(u"syncEjectLink"_s);
        QVERIFY(backup && sync && eject && bracket);
        QVERIFY(backup->isVisible() && backup->isEnabled());
        QCOMPARE(backup->property("glyph").toUrl(), QUrl(u"qrc:/iput/assets/i-arrow-down.svg"_s));
        QCOMPARE(backup->property("tooltip").toString(), u"Backup"_s);
        QTRY_VERIFY(!sceneRect(backup).isEmpty());
        QVERIFY(sceneRect(backup).right() < sceneRect(sync).left());
        QVERIFY(sceneRect(sync).right() < sceneRect(eject).left());
        QVERIFY(sceneRect(backup).right() < sceneRect(bracket).left());
        for (auto *parent = backup->parentItem(); parent; parent = parent->parentItem())
            QVERIFY(parent != bracket->parentItem());

        update(u"ready"_s, false, {{u"Kind"_s, u"backup"_s}, {u"State"_s, u"running"_s}});
        auto *stop = button(page, u"Stop backup"_s, true);
        QVERIFY(stop && stop->isVisible());
        QCOMPARE(stop->property("glyph").toUrl(), QUrl(u"qrc:/iput/assets/i-player-stop.svg"_s));
        QVERIFY(!backup->isVisible());
        QCOMPARE(sceneRect(stop), sceneRect(backup));
        QVERIFY(sync->isVisible() && !sync->isEnabled());
        auto *lcd = lcdContent(page);
        QVERIFY(lcd);
        QCOMPARE(lcd->property("glyph").toString(), u"backup"_s);
        verifyReadyImage(imageWithSource(lcd, DeviceArtwork().backupArrow(lcdInk)));
        QVERIFY(!QTest::currentTestFailed());

        update(u"syncing"_s, false, {{u"Kind"_s, u"sync"_s}, {u"State"_s, u"running"_s}});
        QVERIFY(backup->isVisible() && !backup->isEnabled());
        QVERIFY(!button(page, u"Stop backup"_s, true));
    }

    void backupArrowPointsDown() {
        const auto down = renderSvg(svgBytes(DeviceArtwork().backupArrow(lcdInk)));
        QFile donor(u":/iput/assets/ipod_top_screen_arrow.svg"_s);
        QVERIFY(donor.open(QIODevice::ReadOnly));
        DeviceArtworkSvg::Attributes colors;
        colors[u"screen-arrow"_s][u"fill"_s] = lcdInk.name();
        const auto up = renderSvg(DeviceArtworkSvg::draw(donor.readAll(), colors, {},
                                                         u"screen-arrow"_s, u"770 489 508 616"_s));
        QVERIFY(!down.isNull() && down.size() == up.size());
        // The arrow is left-right symmetric, so a vertical flip is the 180-degree turn.
        int mismatched = 0;
        for (int y = 0; y < down.height(); ++y) {
            for (int x = 0; x < down.width(); ++x)
                mismatched += qAbs(qAlpha(down.pixel(x, y)) -
                                   qAlpha(up.pixel(x, down.height() - 1 - y))) > 64;
        }
        QVERIFY2(mismatched < down.width() * down.height() / 200,
                 qPrintable(QString::number(mismatched)));
        const auto inked = [](QRgb pixel, int, int) { return qAlpha(pixel) > 128; };
        const auto bounds = pixelBounds(down, inked);
        const auto rowInk = [&](int y) {
            return pixelBounds(down, [&](QRgb pixel, int,
                                         int row) { return row == y && qAlpha(pixel) > 128; })
                .width();
        };
        // The shaft is at the top and the tip at the bottom.
        QVERIFY(rowInk(bounds.top()) > 2 * rowInk(bounds.bottom()));
    }

    void firstSyncDialogOffersBackupFirst() {
        LiveDaemon live(u"first-sync"_s);
        QVERIFY(live.started);
        DeviceViewFixture test;
        test.connection.start();
        DeviceHandle *device = nullptr;
        QTRY_VERIFY((device = test.session.selectedDevice(u"000A270021000001"_s)) &&
                    device->ready() && device->canSync());
        const auto destroyView = qScopeGuard([&] { test.view.reset(); });
        test.show(u"DeviceView"_s, {{u"device"_s, QVariant::fromValue(device)},
                                    {u"preview"_s, QVariant::fromValue(&test.player)},
                                    {u"folders"_s, QVariant::fromValue(&test.folders)}});
        QVERIFY(!QTest::currentTestFailed());
        auto *sync = button(test.page, u"Sync"_s, true);
        QVERIFY(sync);
        click(test.window, sync);
        QTRY_VERIFY(device->firstSyncOpen());
        QVERIFY(!device->syncing());
        auto *overlay = test.window.contentItem();
        QQuickItem *backupFirst = nullptr;
        QTRY_VERIFY((backupFirst = itemNamed(overlay, u"firstSyncBackupFirst"_s)) &&
                    backupFirst->isVisible());
        QTRY_COMPARE(test.window.activeFocusItem(), backupFirst);
        QCOMPARE(backupFirst->property("text").toString(), u"Back up first"_s);
        QCOMPARE(itemNamed(overlay, u"firstSyncNow"_s)->property("text").toString(), u"Sync now"_s);
        const auto line = [&](const QString &name) {
            auto *item = itemNamed(overlay, name);
            return item && item->isVisible() ? item->property("text").toString() : QString();
        };
        QCOMPARE(line(u"firstSyncBackupText"_s),
                 u"Back up first (about 17 min), then sync (about 2 min)."_s);
        QCOMPARE(line(u"firstSyncSyncText"_s),
                 u"Sync now (about 2 min), then back up in the background (about 17 min)."_s);
        QVERIFY(line(u"firstSyncWarning"_s).contains(u"3 tracks"_s));

        QTest::keyClick(&test.window, Qt::Key_Return);
        QTRY_VERIFY(device->backingUp());
        QTRY_VERIFY(!device->firstSyncOpen());
        QTRY_VERIFY(!backupFirst->isVisible());
        auto *dialog = test.view->findChild<QObject *>(u"firstSyncDialog"_s);
        QVERIFY(dialog);
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QQuickItem *stop = nullptr;
        QTRY_VERIFY((stop = button(test.page, u"Stop backup"_s, true)) && stop->isVisible());
        QCOMPARE(lcdContent(test.page)->property("glyph").toString(), u"backup"_s);
        JobObject *activeBackup = nullptr;
        for (auto *job : live.daemon.findChildren<JobObject *>()) {
            if (job->property("Kind") == u"backup"_s && job->property("State") == u"running"_s)
                activeBackup = job;
        }
        QVERIFY(activeBackup);
        QSignalSpy cancelled(activeBackup, &JobObject::cancelRequested);
        QSignalSpy clicked(stop, SIGNAL(clicked()));
        click(test.window, stop);
        QTRY_COMPARE(clicked.size(), 1);
        QTRY_COMPARE(cancelled.size(), 1);
        QTRY_VERIFY(!device->backingUp());
        QTRY_VERIFY(button(test.page, u"Backup"_s, true));
        QVERIFY(!device->syncing());
    }

    void firstImportDialogLifetime() {
        LiveDaemon live(u"first-import"_s);
        QVERIFY(live.started);
        DeviceViewFixture test;
        test.connection.start();
        DeviceHandle *device = nullptr;
        QTRY_VERIFY((device = test.session.selectedDevice(u"000A270021000001"_s)) &&
                    device->firstImportOpen());
        test.showMain();
        QVERIFY(!QTest::currentTestFailed());
        auto &window = *test.appWindow;
        auto *overlay = window.contentItem();
        QQuickItem *start = nullptr;
        QTRY_VERIFY((start = itemNamed(overlay, u"firstImportStart"_s)) && start->isVisible());
        auto *later = itemNamed(overlay, u"firstImportLater"_s);
        auto *eject = itemNamed(overlay, u"firstImportEject"_s);
        QVERIFY(later && eject);
        QTRY_COMPARE(window.activeFocusItem(), start);
        QTest::keyClick(&window, Qt::Key_Backtab);
        QTRY_COMPARE(window.activeFocusItem(), later);
        verifyFocusedIconAction(later, u"Later"_s);
        QVERIFY(!QTest::currentTestFailed());
        QTest::keyClick(&window, Qt::Key_Backtab);
        QTRY_COMPARE(window.activeFocusItem(), eject);
        verifyFocusedIconAction(eject, u"Eject iPod"_s);
        QVERIFY(!QTest::currentTestFailed());
        QTest::keyClick(&window, Qt::Key_Tab);
        QTRY_COMPARE(window.activeFocusItem(), later);
        QTest::keyClick(&window, Qt::Key_Tab);
        QTRY_COMPARE(window.activeFocusItem(), start);
        verifyFocusedIconAction(start, u"Start now"_s);
        QVERIFY(!QTest::currentTestFailed());
        QTest::keyClick(&window, Qt::Key_Escape);
        QTRY_VERIFY(!device->firstImportOpen());
        QTRY_VERIFY(!start->isVisible());
        QVERIFY(test.connection.snapshot().jobs.isEmpty());
        device->setBackupPolicy(u"off"_s);
        QTRY_VERIFY(device->firstImportDialog().value("backup").toString().isEmpty());
        QVERIFY(!device->firstImportOpen());
        device->sync();
        QTRY_VERIFY(device->firstImportOpen() && start->isVisible());
        click(window, later);
        QTRY_VERIFY(!device->firstImportOpen());
        QVERIFY(test.connection.snapshot().jobs.isEmpty());

        // Reconnect while the Library page is visible: the question is window-level.
        window.setProperty("page", 1);
        auto *fake = fakeDevice(live.daemon, device->guid());
        QVERIFY(fake);
        fake->setNoticeState(u"disconnected"_s, u"Not connected"_s);
        QTRY_COMPARE(device->connectionState(), u"disconnected"_s);
        fake->setNoticeState(u"ready"_s, u"Ready"_s);
        QTRY_VERIFY(device->firstImportOpen() && start->isVisible());
        QCOMPARE(window.property("page").toInt(), 1);
        click(window, eject);
        QTRY_COMPARE(device->connectionState(), u"safe-to-unplug"_s);
        QVERIFY(!device->firstImportOpen());
        for (const auto &job : test.connection.snapshot().jobs) {
            QCOMPARE(job.value("Kind").toString(), u"eject"_s);
        }
    }

    void firstSyncDialogCancelAndSyncNow() {
        LiveDaemon live(u"first-sync"_s);
        QVERIFY(live.started);
        DeviceViewFixture test;
        test.connection.start();
        DeviceHandle *device = nullptr;
        QTRY_VERIFY((device = test.session.selectedDevice(u"000A270021000001"_s)) &&
                    device->ready() && device->canSync());
        test.show(u"DeviceView"_s, {{u"device"_s, QVariant::fromValue(device)},
                                    {u"preview"_s, QVariant::fromValue(&test.player)},
                                    {u"folders"_s, QVariant::fromValue(&test.folders)}});
        QVERIFY(!QTest::currentTestFailed());
        device->sync();
        QQuickItem *cancel = nullptr;
        QTRY_VERIFY((cancel = button(test.window.contentItem(), u"Cancel"_s, true)) &&
                    cancel->isVisible());
        click(test.window, cancel);
        QTRY_VERIFY(!device->firstSyncOpen());
        QVERIFY(test.connection.snapshot().jobs.isEmpty());
        device->sync();
        QQuickItem *syncNow = nullptr;
        QTRY_VERIFY((syncNow = itemNamed(test.window.contentItem(), u"firstSyncNow"_s)) &&
                    syncNow->isVisible());
        click(test.window, syncNow);
        QTRY_VERIFY(!device->firstSyncOpen());
        const auto syncRequested = [&] {
            for (const auto &job : test.connection.snapshot().jobs)
                if (job.value("Kind") == u"sync"_s)
                    return true;
            return false;
        };
        QTRY_VERIFY(syncRequested());
    }

    void firstImportDialogStarts_data() {
        QTest::addColumn<QString>("mode");
        QTest::addColumn<bool>("backup");
        QTest::newRow("backup") << u"first-import"_s << true;
        QTest::newRow("no-backup") << u"first-import-off"_s << false;
        QTest::newRow("long-name") << u"first-import-long"_s << true;
        QTest::newRow("long-name-no-backup") << u"first-import-long-off"_s << false;
    }

    void firstImportDialogStarts() {
        QFETCH(QString, mode);
        QFETCH(bool, backup);
        LiveDaemon live(mode);
        QVERIFY(live.started);
        DeviceViewFixture test;
        test.connection.start();
        DeviceHandle *device = nullptr;
        QTRY_VERIFY((device = test.session.selectedDevice(u"000A270021000001"_s)) &&
                    device->firstImportOpen());
        auto *fake = fakeDevice(live.daemon, device->guid());
        QVERIFY(fake);
        fake->holdFirstImport(true);
        test.showMain();
        QVERIFY(!QTest::currentTestFailed());
        auto &window = *test.appWindow;
        auto *overlay = window.contentItem();
        QQuickItem *start = nullptr;
        QTRY_VERIFY((start = itemNamed(overlay, u"firstImportStart"_s)) && start->isVisible());
        QTRY_COMPARE(window.activeFocusItem(), start);
        auto *summary = itemNamed(overlay, u"firstImportSummary"_s);
        auto *backupLine = itemNamed(overlay, u"firstImportBackup"_s);
        QVERIFY(summary && backupLine);
        QCOMPARE(summary->property("text").toString(),
                 u"1,020 songs and videos (12.6 GB). About 15 min."_s);
        QCOMPARE(backupLine->isVisible(), backup);
        if (backup)
            QCOMPARE(backupLine->property("text").toString(),
                     u"Then a backup. About 9 min more."_s);
        QTest::keyClick(&window, Qt::Key_Return);
        QTRY_VERIFY(!device->firstImportOpen());
        auto *progress = itemNamed(overlay, u"backgroundProgressText"_s);
        QVERIFY(progress);
        QTRY_VERIFY(progress->isVisible() &&
                    progress->property("text").toString().contains(u"Importing"_s));
        QVERIFY(device->canEject());
        auto *eject = button(overlay, u"Eject"_s, true);
        QVERIFY(eject && eject->isVisible());
        fake->holdFirstImport(false);
        if (backup) {
            QTRY_VERIFY(device->backingUp());
            QTRY_VERIFY(device->showBackgroundProgress());
            QTRY_VERIFY(progress->isVisible() &&
                        progress->property("text").toString().contains(u"Backing up"_s));
            QVERIFY(device->canEject());
            device->stopBackup();
            QTRY_VERIFY(!device->backingUp());
        } else {
            QTRY_VERIFY(device->canSync() && !device->showBackgroundProgress());
        }
        bool imported = false;
        for (const auto &job : test.connection.snapshot().jobs) {
            const auto kind = job.value("Kind").toString();
            imported |= kind == u"prepare";
            QVERIFY(kind != u"sync" && kind != u"eject");
        }
        QVERIFY(imported);
    }

    void firstImportNeverCoversWizard() {
        LiveDaemon live(u"first-import"_s);
        QVERIFY(live.started);
        DeviceViewFixture test;
        test.connection.start();
        DeviceHandle *device = nullptr;
        QTRY_VERIFY((device = test.session.selectedDevice(u"000A270021000001"_s)) &&
                    device->firstImportOpen());
        DeviceHandle *other = nullptr;
        QTRY_VERIFY((other = otherDevice(test, device)));
        auto values = test.connection.snapshot().devices.value(device->objectPath());
        values.insert("NeedsSetup", true);
        device->update(values, {});
        auto otherValues = test.connection.snapshot().devices.value(other->objectPath());
        otherValues.insert("State", "ready");
        otherValues.insert("NeedsSetup", false);
        otherValues.insert("FirstImportChoice", values.value("FirstImportChoice"));
        other->update(otherValues, {});
        test.showMain();
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY(!device->firstImportOpen());
        QCOMPARE(test.session.firstImportDevice(), other);
        auto *dialog = test.view->findChild<QObject *>(u"firstImportDialog"_s);
        QVERIFY(dialog);
        QVERIFY(!dialog->property("visible").toBool());
        values.insert("NeedsSetup", false);
        device->update(values, {});
        QTRY_VERIFY(dialog->property("visible").toBool());
        QVERIFY(test.connection.snapshot().jobs.isEmpty());
        other->dismissFirstImport();
        device->retire();
        QTRY_VERIFY(!dialog->property("visible").toBool());
        device->chooseFirstImport(u"start"_s);
        QVERIFY(test.connection.snapshot().jobs.isEmpty());
    }

    void firstImportWindowCloseMeansLater() {
        const bool quitOnClose = QGuiApplication::quitOnLastWindowClosed();
        QGuiApplication::setQuitOnLastWindowClosed(false);
        const auto restoreQuit =
            qScopeGuard([quitOnClose] { QGuiApplication::setQuitOnLastWindowClosed(quitOnClose); });
        LiveDaemon live(u"first-import"_s);
        QVERIFY(live.started);
        DeviceViewFixture test;
        test.connection.start();
        DeviceHandle *device = nullptr;
        QTRY_VERIFY((device = test.session.selectedDevice(u"000A270021000001"_s)) &&
                    device->firstImportOpen());
        test.showMain();
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY(test.appWindow->close());
        QTRY_VERIFY(!device->firstImportOpen());
        QVERIFY(test.connection.snapshot().jobs.isEmpty());
    }

    void firstImportQueuesOtherDevices() {
        LiveDaemon live(u"first-import"_s);
        QVERIFY(live.started);
        DeviceViewFixture test;
        test.connection.start();
        DeviceHandle *first = nullptr;
        QTRY_VERIFY((first = test.session.selectedDevice(u"000A270021000001"_s)) &&
                    first->firstImportOpen());
        DeviceHandle *second = nullptr;
        QTRY_VERIFY((second = otherDevice(test, first)));
        auto values = test.connection.snapshot().devices.value(second->objectPath());
        auto choice = first->firstImportDialog();
        choice.insert("title", u"Copy the music from the other iPod to this computer?"_s);
        values.insert("State", "ready");
        values.insert("NeedsSetup", false);
        values.insert("FirstImportChoice", choice);
        second->update(values, {});
        test.showMain();
        QVERIFY(!QTest::currentTestFailed());
        auto *root = test.appWindow->contentItem();
        auto *dialog = test.view->findChild<QObject *>(u"firstImportDialog"_s);
        QVERIFY(dialog);
        QQuickItem *later = nullptr;
        QTRY_VERIFY((later = itemNamed(root, u"firstImportLater"_s)) && later->isVisible());
        click(*test.appWindow, later);
        QTRY_COMPARE(dialog->property("title").toString(), choice.value("title").toString());
        QTRY_VERIFY(dialog->property("visible").toBool());
        QVERIFY(!first->firstImportOpen());
        QVERIFY(second->firstImportOpen());
        QTRY_COMPARE(test.appWindow->activeFocusItem(), itemNamed(root, u"firstImportStart"_s));
        click(*test.appWindow, later);
        QTRY_VERIFY(!second->firstImportOpen());
        QVERIFY(test.connection.snapshot().jobs.isEmpty());
    }

    void backupPolicyChoiceCallsSetBackupPolicy() {
        LiveDaemon live(u"idle"_s);
        QVERIFY(live.started);
        DeviceViewFixture test;
        test.connection.start();
        DeviceHandle *device = nullptr;
        QTRY_VERIFY((device = test.session.selectedDevice(u"000A270021000001"_s)) &&
                    device->settingsReady());
        QCOMPARE(device->backupPolicy(), u"connect"_s);
        const auto destroyView = qScopeGuard([&] { test.view.reset(); });
        test.show(u"BackupPolicyPicker"_s, {{u"device"_s, QVariant::fromValue(device)}});
        QVERIFY(!QTest::currentTestFailed());
        auto *off = button(test.page, u"Off"_s);
        auto *connect = button(test.page, u"On connect"_s);
        auto *beforeSync = button(test.page, u"Before sync"_s);
        QVERIFY(off && connect && beforeSync);
        QVERIFY(connect->property("checked").toBool());
        click(test.window, beforeSync);
        QTRY_COMPARE(device->backupPolicy(), u"sync"_s);
        auto *staging = live.daemon.findChild<FakeDevice *>();
        QVERIFY(staging);
        QCOMPARE(staging->property("BackupPolicy").toString(), u"sync"_s);
        QTRY_VERIFY(beforeSync->property("checked").toBool());
        QVERIFY(!connect->property("checked").toBool());
        click(test.window, off);
        QTRY_COMPARE(staging->property("BackupPolicy").toString(), u"off"_s);
    }

    void keepsHeaderTitleAndProgressAdjacent() {
        constexpr int normalWidth = 1400;
        constexpr int narrowWidth = 1024;
        const auto shortName = u"Orange iPod"_s;
        const auto longName = u"Orange iPod with a deliberately long device name"_s;
        DeviceViewFixture fixture;
        const auto resize = [&](int width) {
            fixture.window.resize(width, 680);
            fixture.page->setSize(fixture.window.size());
        };
        const auto update = [&](const QString &name, bool running) {
            fixture.device.update({{u"Guid"_s, u"000A270021000001"_s},
                                   {u"Name"_s, name},
                                   {u"State"_s, running ? u"syncing"_s : u"ready"_s},
                                   {u"CanSync"_s, !running},
                                   {u"CanStopSync"_s, running}},
                                  running ? QVariantMap{{u"Kind"_s, u"sync"_s},
                                                        {u"State"_s, u"running"_s},
                                                        {u"Progress"_s, 0.5}}
                                          : QVariantMap{});
        };
        update(shortName, false);
        fixture.show();
        QVERIFY(!QTest::currentTestFailed());
        const auto *title = fixture.page->findChild<QQuickItem *>(u"deviceHeaderTitle"_s);
        const auto *progress = fixture.page->findChild<QQuickItem *>(u"deviceHeaderProgress"_s);
        QVERIFY(title && progress);
        const auto truncated = [&] { return title->property("truncated").toBool(); };
        const auto textFits = [&] {
            return title->width() >= title->implicitWidth() && !truncated();
        };
        const auto *sync = button(fixture.page, u"Sync"_s);
        QVERIFY(sync);
        const auto slot = [](const QQuickItem *item) {
            return item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
        };
        const auto gap = [&] { return slot(progress).left() - slot(title).right(); };
        const auto checkRunningGeometry = [&] {
            QTRY_VERIFY(progress->isVisible());
            QTRY_COMPARE(progress->width(), 160.0);
            QTRY_COMPARE(gap(), title->parentItem()->property("spacing").toReal());
            QVERIFY(qAbs(slot(title).center().y() - slot(progress).center().y()) <= 0.5);
            QVERIFY(title->mapRectToScene(title->boundingRect()).right() <= slot(progress).left());
            QVERIFY(slot(progress).right() <= slot(sync).left());
        };

        for (const int width : {normalWidth, narrowWidth}) {
            resize(width);
            update(shortName, false);
            QTRY_VERIFY(!progress->isVisible());
            QCOMPARE(title->property("text").toString(), shortName);
            QTRY_VERIFY(textFits());
            update(shortName, true);
            QTRY_VERIFY(progress->isVisible());
            QTRY_VERIFY(textFits());
            checkRunningGeometry();
            QVERIFY(!QTest::currentTestFailed());
        }

        update(longName, true);
        QCOMPARE(title->property("text").toString(), longName);
        QTRY_VERIFY(truncated());
        checkRunningGeometry();
        QVERIFY(!QTest::currentTestFailed());
        resize(normalWidth);
        QTRY_VERIFY(textFits());
        checkRunningGeometry();
    }

    // A Fix that waits for a backup shows it: its button is busy from the click until it is done.
    void fixButtonIsBusyUntilTheFixIsDone() {
        LiveDaemon live(u"backup"_s);
        QVERIFY(live.started);
        DeviceViewFixture test;
        test.connection.start();
        DeviceHandle *device = nullptr;
        QTRY_VERIFY((device = test.session.selectedDevice(u"000A270021000001"_s)) &&
                    device->ready() && device->backingUp());
        test.show(u"DeviceView"_s, {{u"device"_s, QVariant::fromValue(device)},
                                    {u"preview"_s, QVariant::fromValue(&test.player)},
                                    {u"folders"_s, QVariant::fromValue(&test.folders)}});
        QVERIFY(!QTest::currentTestFailed());
        QQuickItem *fixAll = nullptr;
        QTRY_VERIFY((fixAll = itemNamed(test.window.contentItem(), u"stagingFixAll"_s)) &&
                    fixAll->isVisible() && fixAll->isEnabled());
        auto *fixView = itemNamed(test.window.contentItem(), u"stagingFixView"_s);
        auto *glyph = itemNamed(fixAll, u"actionGlyph"_s);
        QVERIFY(fixView && glyph);
        const auto idle = glyph->property("source");
        const auto label = fixAll->property("text").toString();
        const auto fixes = [&] {
            int count = 0;
            for (const auto &job : test.connection.snapshot().jobs)
                count += job.value("Kind") == u"cleanup"_s;
            return count;
        };
        QVERIFY(!fixAll->property("busy").toBool());
        fixAll->forceActiveFocus();
        QSignalSpy busy(fixAll, SIGNAL(busyChanged()));
        click(test.window, fixAll);
        QCOMPARE(busy.size(), 1); // At once, before the service has answered.
        QVERIFY(fixAll->property("busy").toBool());
        QVERIFY(!fixView->property("busy").toBool());
        QCOMPARE(fixAll->property("text").toString(), u"Fixing metadata..."_s);
        QVERIFY(glyph->property("source") != idle);
        QTRY_COMPARE(fixes(), 1);
        click(test.window, fixAll); // Asks for nothing more.
        // The spinner turns on screen; its angle is only known to the render thread.
        const auto spinner = [&] {
            return test.window.grabWindow().copy(sceneRect(glyph).toAlignedRect());
        };
        const auto *theme = test.engine.singletonInstance<QObject *>(u"IPut.App"_s, u"Theme"_s);
        QVERIFY(theme);
        const auto frame = spinner();
        if (!theme->property("reducedMotion").toBool())
            QTRY_VERIFY(spinner() != frame);
        QCOMPARE(fixes(), 1);
        QVERIFY(device->backingUp()); // The fix still waits.
        QVERIFY(fixAll->property("busy").toBool());
        QCOMPARE(test.window.activeFocusItem(), fixAll);

        device->stopBackup();
        QTRY_COMPARE(busy.size(), 2);
        QVERIFY(!fixAll->property("busy").toBool());
        QCOMPARE(glyph->property("source"), idle);
        QTRY_COMPARE(glyph->rotation(), 0);
        QVERIFY(fixAll->property("text").toString() != u"Fixing metadata..."_s);
        QVERIFY(!label.isEmpty());
    }

    // The status bar shows a library fix like a library scan.
    void statusBarShowsLibraryFix() {
        LiveDaemon live(u"idle"_s);
        QVERIFY(live.started);
        DeviceViewFixture test;
        test.connection.start();
        auto *status = test.session.status();
        QTRY_VERIFY(test.session.ready());
        QTRY_VERIFY(!status->running());
        auto *job = live.daemon.startJob(u"fix-library-metadata"_s, iput::daemon::noObject());
        QVERIFY(job);
        job->start();
        job->update({.current = u"Song"_s,
                     .done = 3,
                     .total = 12,
                     .phase = iput::daemon::BackgroundPhase::FixMetadata});
        QTRY_COMPARE(status->text(), u"Fixing metadata (3 of 12): Song"_s);
        QVERIFY(status->running());
        QCOMPARE(status->fraction(), 0.25);
        live.daemon.finishJob(job, {});
        QTRY_VERIFY(!status->running());
    }

    // The status bar's layout is its own: no title, hint or unknown fraction moves or restyles it.
    void statusBarLayoutIgnoresItsContent() {
        DeviceViewFixture fixture;
        auto *status = fixture.session.status();
        status->setPageDevice(&fixture.device);
        const auto update = [&](const QString &text, bool warning, bool backupInSetup,
                                double fraction) {
            fixture.device.update({{u"Guid"_s, u"000A270021000001"_s},
                                   {u"Name"_s, u"Orange iPod"_s},
                                   {u"State"_s, u"syncing"_s},
                                   {u"NeedsSetup"_s, backupInSetup},
                                   {u"StatusText"_s, text},
                                   {u"UnplugWarning"_s, warning ? u"Do not unplug"_s : QString()}},
                                  {{u"Kind"_s, backupInSetup ? u"backup"_s : u"sync"_s},
                                   {u"State"_s, u"running"_s},
                                   {u"Progress"_s, fraction}});
            emit fixture.session.changed();
        };
        const auto shortText = u"Checking iPod tracks..."_s;
        update(shortText, true, false, 0.3);
        fixture.show(u"BackgroundProgressStrip"_s, {{u"status"_s, QVariant::fromValue(status)}});
        QVERIFY(!QTest::currentTestFailed());
        fixture.page->resetHeight(); // Its own height, not the test window's.
        const auto *theme = fixture.engine.singletonInstance<QObject *>(u"IPut.App"_s, u"Theme"_s);
        QVERIFY(theme);
        const auto barHeight = theme->property("statusBarHeight").toReal();
        const auto progressWidth = theme->property("progressWidth").toReal();
        const auto inset = theme->property("statusBarInset").toReal();
        const auto *text = fixture.page->findChild<QQuickItem *>(u"backgroundProgressText"_s);
        const auto *lane = fixture.page->findChild<QQuickItem *>(u"backgroundProgressLane"_s);
        const auto *bar = fixture.page->findChild<QQuickItem *>(u"backgroundProgressBar"_s);
        const auto *warning = fixture.page->findChild<QQuickItem *>(u"backgroundUnplugWarning"_s);
        const auto *backup = fixture.page->findChild<QQuickItem *>(u"backgroundBackupHint"_s);
        QVERIFY(text && lane && bar && warning && backup);
        const auto slot = [](const QQuickItem *item) {
            return item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
        };
        const auto label = [](const QQuickItem *item) -> const QQuickItem * {
            for (const auto *child : item->childItems())
                if (child->property("text").isValid() && child->property("text") != QString())
                    return child;
            return nullptr;
        };
        const auto baseline = [](const QQuickItem *item) {
            return item->mapToScene(QPointF(0, item->baselineOffset())).y();
        };
        QVERIFY(label(text));
        const auto font = label(text)->property("font");
        const auto color = label(text)->property("color");
        const auto line = baseline(label(text));
        QVERIFY(!font.value<QFont>().bold());

        const auto longText =
            u"Checking iPod tracks: A deliberately long song title that goes on and on and on, "
            "far past the width of any window, to prove the bar holds still (100 of 335) "
            "(714 MB of 14.5 GB)..."_s;
        const auto brokenText = u"Importing device tracks: First line\nSecond line"_s;
        const QStringList texts = {
            shortText,
            longText,
            brokenText,
            u"Importing device tracks (77 of 341): Концерт к 45-летию фильма «Офицеры»"_s,
            u"Importing device tracks (78 of 341): 健二の真っ黒な歌 한국어 노래"_s,
            u"Importing device tracks (79 of 341): \U0001F3B8 ภาษาไทย हिन्दी العربية"_s};
        for (const auto &[width, height] : {std::pair{theme->property("windowWidth").toInt(),
                                                      theme->property("windowHeight").toInt()},
                                            {theme->property("minimumWidth").toInt(),
                                             theme->property("minimumHeight").toInt()}}) {
            fixture.window.resize(width, height);
            fixture.page->setWidth(width);
            for (const auto &value : texts) {
                for (const auto &[warned, backupInSetup, fraction] : {std::tuple{true, false, 0.3},
                                                                      {false, false, 0.3},
                                                                      {true, true, 0.3},
                                                                      {true, false, -1.0}}) {
                    update(value, warned, backupInSetup, fraction);
                    QTRY_COMPARE(text->property("text").toString(), value);
                    QTRY_COMPARE(warning->isVisible(), warned);
                    QTRY_COMPARE(backup->isVisible(), backupInSetup);
                    QTRY_COMPARE(bar->isVisible(), fraction >= 0);
                    QTRY_COMPARE(slot(lane).right(), width - inset);
                    QTRY_COMPARE(slot(lane).width(), progressWidth);
                    QTRY_COMPARE(slot(text).left(), inset);
                    QCOMPARE(slot(bar), QRectF(slot(lane).left(), slot(bar).top(), progressWidth,
                                               theme->property("progressHeight").toReal()));
                    QCOMPARE(fixture.page->height(), barHeight);
                    QCOMPARE(fixture.page->implicitHeight(), barHeight);
                    auto right = slot(lane).left();
                    for (const auto *item : {backup, warning, text}) {
                        if (!item->isVisible())
                            continue;
                        const auto *shown = label(item);
                        QVERIFY(shown);
                        QCOMPARE(shown->property("font"), font);
                        QCOMPARE(shown->property("color"), color);
                        QTRY_COMPARE(baseline(shown), line);
                        QTRY_VERIFY2(slot(item).right() < right, qPrintable(value));
                        if (item != text)
                            QCOMPARE(item->width(), std::ceil(item->implicitWidth()));
                        right = slot(item).left();
                    }
                    // A cut text carries the full text in its tooltip.
                    QCOMPARE(text->property("truncated").toBool(),
                             value == longText || value == brokenText);
                    const auto children = text->childItems();
                    const auto tip =
                        std::find_if(children.cbegin(), children.cend(), [](auto *item) {
                            return QByteArray(item->metaObject()->className())
                                .startsWith("AppToolTip");
                        });
                    QVERIFY(tip != children.cend());
                    QCOMPARE((*tip)->property("text").toString(), value);
                }
            }
        }
    }
};

QTEST_MAIN(SyncEjectFocusTest)
#include "tst_sync_eject_focus.moc"
