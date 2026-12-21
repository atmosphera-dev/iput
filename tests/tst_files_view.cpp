// SPDX-License-Identifier: GPL-3.0-or-later
#include "accent-bridge.h"
#include "app-icon.h"
#include "app-session.h"
#include "browser-model.h"
#include "chooser-bridge.h"
#include "device-artwork.h"
#include "files-view-fixture.h"
#include "iput-dbus-contract.h"
#include "qml-warning-test.h"
#include "settings-bridge.h"
#include "video-surface.h"

#include <QDBusMetaType>
#include <QAccessible>
#include <QDBusVirtualObject>
#include <QGuiApplication>
#include <QQmlAbstractUrlInterceptor>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlProperty>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QStyleHints>
#include <QtTest>
#include <memory>

using namespace Qt::StringLiterals;
using namespace iput::test;

namespace {
class FileManagerProbe : public QDBusVirtualObject {
public:
    QList<QPair<QString, QStringList>> calls;
    QString introspect(const QString &) const override { return {}; }
    bool handleMessage(const QDBusMessage &message, const QDBusConnection &connection) override {
        calls.append({message.member(), qdbus_cast<QStringList>(message.arguments().value(0))});
        return connection.send(message.createReply());
    }
};

class AppFiles : public QQmlAbstractUrlInterceptor {
    QUrl intercept(const QUrl &url, DataType) override {
        constexpr QLatin1StringView module("/qt/qml/IPut/App/");
        if (url.scheme() == u"qrc" && url.path().startsWith(module))
            return QUrl::fromLocalFile(
                u"%1/IPut/App/%2"_s.arg(IPUT_QML_BUILD, url.path().mid(module.size())));
        return url;
    }
};

QList<QQuickItem *> visibleItems(QQuickItem *root, const QString &name) {
    QList<QQuickItem *> found;
    if (!root || !root->isVisible())
        return found;
    if (root->objectName() == name)
        found.append(root);
    for (auto *child : root->childItems())
        found.append(visibleItems(child, name));
    return found;
}

QQuickItem *named(QQuickItem *root, const QString &name) {
    return visibleItems(root, name).value(0);
}

QRectF scene(const QQuickItem *item) {
    return item->mapRectToScene(item->boundingRect());
}

void click(QQuickWindow &window, QQuickItem *item) {
    QVERIFY(item);
    QTRY_VERIFY(item->isVisible() && item->isEnabled());
    const auto center = scene(item).center().toPoint();
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, center,
                      QGuiApplication::styleHints()->mouseDoubleClickInterval() + 1);
}

struct App {
    App() {
        engine.addImportPath(IPUT_QML_BUILD);
        engine.addUrlInterceptor(&files);
    }
    ~App() {
        window.reset();
        bus.unregisterService(iput::dbus::Service);
        QDBusConnection::disconnectFromBus(u"files-view-daemon"_s);
    }
    void show(QSize size) {
        QVERIFY(daemon.start(u"idle"_s));
        daemon.setFilesFixture(filesViewFixture());
        QVERIFY(bus.registerService(iput::dbus::Service));
        QQmlComponent component(&engine, u"IPut.App"_s, u"Main"_s);
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        window.reset(qobject_cast<QQuickWindow *>(component.create()));
        QVERIFY2(window, qPrintable(component.errorString()));
        window->resize(size);
        connection.start();
        QTRY_VERIFY(session.loaded());
        window->setProperty("page", 1);
        model = window->findChild<BrowserModel *>(u"libraryItems"_s);
        QVERIFY(model);
        QTRY_VERIFY(model->loaded());
        QTRY_COMPARE(model->view(), u"files"_s);
        QTRY_COMPARE(model->rowCount(), 7);
        QTRY_COMPARE(visibleItems(window->contentItem(), u"fileSystemName"_s).size(), 7);
        window->requestActivate();
        QTRY_VERIFY(window->isActive());
    }
    void mixed() {
        click(*window, named(row(2), u"fileSystemName"_s));
        QTRY_VERIFY(model->loaded());
        QTRY_COMPARE(model->rowCount(), 2);
        click(*window, named(row(0), u"fileSystemName"_s));
        QTRY_VERIFY(model->loaded());
        QTRY_COMPARE(model->rowCount(), 7);
        QTRY_COMPARE(visibleItems(window->contentItem(), u"fileSystemName"_s).size(), 7);
    }
    QQuickItem *row(int index) {
        auto *item = visibleItems(window->contentItem(), u"fileSystemName"_s).value(index);
        while (item && item->metaObject()->indexOfSignal("showRequested()") < 0)
            item = item->parentItem();
        return item;
    }
    void focus(int index) {
        row(index)->forceActiveFocus(Qt::TabFocusReason);
        QTest::mouseMove(window.get(), QPoint(20, 20));
    }
    void capture(const QString &frame) {
        const auto directory = qEnvironmentVariable("IPUT_FF_CAPTURE_DIR");
        if (directory.isEmpty())
            return;
        QVERIFY(QDir().mkpath(directory));
        QTest::qWait(250);
        const auto image = window->grabWindow();
        QCOMPARE(image.size(), QSize(1280, 800));
        QVERIFY(image.save(QDir(directory).filePath(frame + u".png"_s)));
    }
    QDBusConnection bus =
        QDBusConnection::connectToBus(QDBusConnection::SessionBus, u"files-view-daemon"_s);
    FakeService daemon{bus};
    IPut::Client::ServiceConnection connection{QDBusConnection::sessionBus()};
    AppSession session{connection};
    AppFiles files;
    QQmlEngine engine;
    std::unique_ptr<QQuickWindow> window;
    BrowserModel *model = nullptr;
};
} // namespace

class FilesViewTest : public QmlWarningTest {
    Q_OBJECT
private:
    void setUpTestCase() override {
        qDBusRegisterMetaType<Rows>();
        qDBusRegisterMetaType<QList<QDBusObjectPath>>();
        qmlRegisterTypesAndRevisions<
            AccentBridge, iput::app::AppIcon, AppSession, BrowserModel, BrowserActions, BrowserRow,
            ChooserBridge, ChooserControl, ChoiceCatalog, ColorSelection, DeviceArtwork,
            DeviceHandle, DeviceListModel, EditDraft, NoticeModel, SaveDraft, PlaylistDraft,
            SettingsPanel, PreviewPlayer, SetupWizard, StatusModel, iput::preview::VideoSurface>(
            "IPut.App", 1);
        qmlRegisterModule("IPut.App", 1, 0);
    }
private slots:
    void rowPresentation() {
        IPut::Client::Item item;
        item.kind = u"directory"_s;
        item.title = u"Album"_s;
        item.needsFixCount = 1;
        QCOMPARE(BrowserRow(item, {}).fileSystemMetric(), u"1 needs fixing"_s);
        item.needsFixCount = 3;
        QCOMPARE(BrowserRow(item, {}).fileSystemMetric(), u"3 need fixing"_s);
        QCOMPARE(BrowserRow(item, {}).fileSystemSize(), u"0 B"_s);
        QCOMPARE(BrowserRow(item, {}).fileSystemSubtitle(), u"Empty folder"_s);
        item.count = 4;
        item.subtitle = u"3 songs, 1 playlist"_s;
        QCOMPARE(BrowserRow(item, {}).fileSystemSubtitle(), u"3 songs \u00b7 1 playlist"_s);
        item.available = false;
        QCOMPARE(BrowserRow(item, {}).fileSystemGlyph(), u"folder-off"_s);
        QCOMPARE(BrowserRow(item, {}).fileSystemSubtitle(), u"Offline"_s);
        item.reason = u"Permission denied"_s;
        QCOMPARE(BrowserRow(item, {}).fileSystemSubtitle(), u"Permission denied"_s);
        QVERIFY(BrowserRow(item, {}).fileSystemMetric().isEmpty());
        QVERIFY(BrowserRow(item, {}).fileSystemSize().isEmpty());
        item.available = true;
        item.kind = u"playlist"_s;
        item.count = 16;
        item.fileName = u"set.m3u8"_s;
        QCOMPARE(BrowserRow(item, {}).fileSystemName(), u"set.m3u8"_s);
        QCOMPARE(BrowserRow(item, {}).fileSystemMetric(), u"16 tracks"_s);
        QCOMPARE(BrowserRow(item, {}).fileSystemGlyph(), u"playlist"_s);
        item.kind = u"song"_s;
        QCOMPARE(BrowserRow(item, {}).fileSystemGlyph(), u"music"_s);
        item.video = true;
        QCOMPARE(BrowserRow(item, {}).fileSystemGlyph(), u"movie"_s);
    }
    void cleanFixActionExplainsWhyItIsDisabled() {
        App app;
        app.show({1280, 800});
        QVERIFY(!QTest::currentTestFailed());
        app.focus(5); // An empty folder still supports Fix.
        auto *fix = named(app.row(5), u"fileSystemFix"_s);
        QVERIFY(fix);
        QVERIFY(!fix->isEnabled());
        QCOMPARE(fix->property("tooltip").toString(), u"Nothing to fix"_s);
        auto *accessible = QAccessible::queryAccessibleInterface(fix);
        QVERIFY(accessible);
        QCOMPARE(accessible->text(QAccessible::Description), u"Nothing to fix"_s);
        QTest::mouseMove(app.window.get(), scene(fix).center().toPoint());
        auto *tip = fix->findChild<QObject *>(u"appToolTip"_s);
        QVERIFY(tip);
        QTRY_VERIFY(tip->property("visible").toBool());
        QCOMPARE(tip->property("text").toString(), u"Nothing to fix"_s);
        app.mixed();
        QVERIFY(!QTest::currentTestFailed());
        app.focus(3); // A clean music video follows the same policy.
        fix = named(app.row(3), u"fileSystemFix"_s);
        QVERIFY(fix && !fix->isEnabled());
        QCOMPARE(fix->property("tooltip").toString(), u"Nothing to fix"_s);
        app.focus(4);
        fix = named(app.row(4), u"fileSystemFix"_s);
        QVERIFY(fix && fix->isEnabled());
        accessible = QAccessible::queryAccessibleInterface(fix);
        QVERIFY(accessible);
        QVERIFY(accessible->text(QAccessible::Description).isEmpty());
    }

    void browser_data() {
        QTest::addColumn<QSize>("size");
        QTest::newRow("1280x800") << QSize(1280, 800);
        QTest::newRow("1100x600") << QSize(1100, 600);
    }
    void browser() {
        QFETCH(QSize, size);
        App app;
        app.show(size);
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(app.model->breadcrumbScopeTitle(), u"All folders"_s);
        QTRY_COMPARE(app.model->libraryFixViewCount(), 17u);
        QTRY_COMPARE(app.model->libraryFixAllCount(), 17u);
        QVERIFY(app.model->canFixLibraryView() && app.model->canFixLibraryAll());
        QVERIFY(!named(app.window->contentItem(), u"libraryOpenFolder"_s));
        app.focus(2);
        QVERIFY(named(app.row(2), u"fileSystemRemove"_s));
        QVERIFY(!named(app.row(2), u"fileSystemTrash"_s));
        app.focus(5);
        QVERIFY(!named(app.row(5), u"fileSystemAdd"_s));
        QVERIFY(named(app.row(5), u"fileSystemRemove"_s));
        QVERIFY(!named(app.row(5), u"fileSystemTrash"_s));
        QCOMPARE(visibleItems(app.window->contentItem(), u"libraryType-music"_s).size(), 1);
        QCOMPARE(visibleItems(app.window->contentItem(), u"libraryType-music-videos"_s).size(), 1);
        app.model->selectContentType(u"music-videos"_s);
        QTRY_VERIFY(app.model->loaded());
        QCOMPARE(app.model->view(), u"files"_s);
        app.mixed();
        QVERIFY(!QTest::currentTestFailed());
        QTRY_COMPARE(app.model->libraryFixViewCount(), 5u);
        QTRY_COMPARE(app.model->libraryFixAllCount(), 17u);
        app.focus(2);
        QVERIFY(!named(app.row(2), u"fileSystemAdd"_s));
        QVERIFY(named(app.row(2), u"fileSystemShow"_s));
        QVERIFY(named(app.row(2), u"fileSystemTrash"_s));
        QVERIFY(!named(app.row(2), u"fileSystemRemove"_s));
        click(*app.window, named(app.row(2), u"fileSystemName"_s));
        QTRY_VERIFY(app.model->loaded() && app.model->empty());
        QVERIFY(named(app.window->contentItem(), u"filesEmptyState"_s));
        click(*app.window, named(app.window->contentItem(), u"libraryBack"_s));
        QTRY_VERIFY(app.model->loaded() && app.model->rowCount() == 7);
        QCOMPARE(app.model->breadcrumbTrail().size(), 2);
        QCOMPARE(app.model->breadcrumbTrail().last().toMap().value(u"title"_s).toString(),
                 u"1980s"_s);
        FileManagerProbe fileManager;
        QVERIFY(app.bus.registerService(u"org.freedesktop.FileManager1"_s));
        QVERIFY(app.bus.registerVirtualObject(u"/org/freedesktop/FileManager1"_s, &fileManager));
        const auto removeFileManager = qScopeGuard([&] {
            app.bus.unregisterObject(u"/org/freedesktop/FileManager1"_s);
            app.bus.unregisterService(u"org.freedesktop.FileManager1"_s);
        });
        app.focus(0);
        auto *folderPath = named(app.row(0), u"fileSystemFolderPath"_s);
        QTRY_VERIFY(folderPath);
        const auto absoluteFolderPath = FilesDecade + u"/Аквариум"_s;
        QCOMPARE(folderPath->property("text").toString(), u"Russian Rock/1980s/Аквариум"_s);
        QCOMPARE(folderPath->property("absolutePath").toString(), absoluteFolderPath);
        QCOMPARE(folderPath->property("elide").toInt(), 2); // Text.ElideMiddle
        QCOMPARE(
            QQmlProperty::read(folderPath, u"Accessible.name"_s, qmlContext(folderPath)).toString(),
            absoluteFolderPath);
        bool fullPathTooltip = false;
        for (auto *child : folderPath->findChildren<QObject *>())
            if (child->inherits("QQuickToolTip") &&
                child->property("text").toString() == absoluteFolderPath)
                fullPathTooltip = true;
        QVERIFY(fullPathTooltip);
        QTRY_VERIFY(folderPath->width() > 0);
        if (folderPath->implicitWidth() <= folderPath->width())
            QVERIFY(!folderPath->property("truncated").toBool());
        const auto folderTrailing =
            named(app.row(0), u"fileSystemMetric"_s)->mapToScene(QPointF()).x();
        QTRY_VERIFY(qAbs(folderPath->mapToScene(QPointF()).x() + folderPath->width() -
                         folderTrailing) <= 1);
        click(*app.window, named(app.row(0), u"fileSystemShow"_s));
        QTRY_COMPARE(fileManager.calls.size(), 1);
        QCOMPARE(fileManager.calls.last().first, u"ShowFolders"_s);
        QCOMPARE(
            fileManager.calls.last().second,
            QStringList{
                QUrl::fromLocalFile(FilesDecade + u"/Аквариум"_s).toString(QUrl::FullyEncoded)});
        app.focus(4);
        click(*app.window, named(app.row(4), u"fileSystemShow"_s));
        QTRY_COMPARE(fileManager.calls.size(), 2);
        QCOMPARE(fileManager.calls.last().first, u"ShowItems"_s);
        auto *path = named(app.row(4), u"libraryRowPath"_s);
        QTRY_VERIFY(path);
        QCOMPARE(path->property("text").toString(),
                 u"Russian Rock/1980s/10 - Город золотой.flac"_s);
        QCOMPARE(path->property("absolutePath").toString(),
                 FilesDecade + u"/10 - Город золотой.flac"_s);
        const auto metric = scene(named(app.row(4), u"fileSystemMetric"_s));
        const auto actions = scene(named(app.row(4), u"fileSystemShow"_s));
        QVERIFY(metric.right() <= actions.left());
        QVERIFY(scene(named(app.row(4), u"fileSystemSize"_s)).right() <= size.width());
        app.focus(0);
        click(*app.window, named(app.row(0), u"fileSystemFix"_s));
        QTRY_COMPARE(app.daemon.libraryItemRequests.size(), 1);
        QCOMPARE(app.daemon.libraryItemRequests.last().first, u"fix-library-metadata"_s);
        QCOMPARE(app.daemon.libraryItemRequests.last().second,
                 QStringList{FilesDecade + u"/Аквариум"_s});
        click(*app.window, named(app.row(0), u"fileSystemRemove"_s));
        QTRY_COMPARE(app.daemon.libraryItemRequests.size(), 2);
        click(*app.window, named(app.row(0), u"fileSystemTrash"_s));
        QTRY_VERIFY(app.model->trashFolder());
        QTRY_VERIFY(named(app.window->contentItem(), u"libraryTrashWarning"_s));
        QCOMPARE(app.model->trashPath(), FilesDecade + u"/Аквариум"_s);
        QVERIFY(app.model->trashDetail().contains(u"18 songs"_s));
        click(*app.window, named(app.window->contentItem(), u"libraryTrashConfirm"_s));
        QTRY_VERIFY(app.model->trashPath().isEmpty());
        QTRY_COMPARE(app.daemon.libraryItemRequests.size(), 3);
        QTRY_VERIFY(!app.model->undoMessage().isEmpty());
        app.model->undo();
        QTRY_COMPARE(app.daemon.libraryItemRequests.size(), 4);
        QTRY_VERIFY(app.model->undoMessage().isEmpty());
        const auto fixesBefore = app.daemon.libraryFixRequests.size();
        click(*app.window, named(app.window->contentItem(), u"libraryFixView"_s));
        QTRY_COMPARE(app.daemon.libraryFixRequests.size(), fixesBefore + 1);
        QCOMPARE(app.daemon.libraryFixRequests.last().value(u"scope"_s).toString(), u"view"_s);
        QCOMPARE(app.daemon.libraryFixRequests.last()
                     .value(u"context"_s)
                     .toMap()
                     .value(u"path"_s)
                     .toString(),
                 FilesDecade);
        click(*app.window, named(app.window->contentItem(), u"libraryFixAll"_s));
        QTRY_COMPARE(app.daemon.libraryFixRequests.size(), fixesBefore + 2);
        QCOMPARE(app.daemon.libraryFixRequests.last().value(u"scope"_s).toString(), u"all"_s);
        click(*app.window, named(app.row(0), u"fileSystemAdd"_s));
        FakeDevice *target = nullptr;
        for (auto *device : app.daemon.findChildren<FakeDevice *>())
            if (device->path().path() == app.model->device()->objectPath())
                target = device;
        QVERIFY(target);
        QTRY_VERIFY(!target->stageRequests.isEmpty());
        QCOMPARE(target->stageRequests.last(), QStringList{FilesDecade + u"/Аквариум"_s});
        app.model->back();
        QTRY_VERIFY(app.model->loaded());
        QTRY_COMPARE(app.model->rowCount(), 2);
        // Returning to a location restores its row selection and keyboard focus.
        QQuickItem *list = app.row(0);
        while (list && !list->inherits("QQuickListView"))
            list = list->parentItem();
        QVERIFY(list);
        QCOMPARE(list->property("currentIndex").toInt(), 0);
        app.model->navigateTo(1);
        QTRY_VERIFY(app.model->loaded());
        QTRY_COMPARE(app.model->rowCount(), 7);
        QVERIFY(app.model->breadcrumbTrail().isEmpty());
    }
    void captures() {
        if (qEnvironmentVariableIsEmpty("IPUT_FF_CAPTURE_DIR"))
            return;
        const auto scheme = QGuiApplication::styleHints()->colorScheme();
        const auto restore =
            qScopeGuard([scheme] { QGuiApplication::styleHints()->setColorScheme(scheme); });
        QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Light);
        App app;
        app.show({1280, 800});
        QVERIFY(!QTest::currentTestFailed());
        app.mixed();
        app.window->contentItem()->forceActiveFocus(Qt::OtherFocusReason);
        QTest::mouseMove(app.window.get(), QPoint(20, 20));
        app.capture(u"frame-3-mixed-files"_s);
        app.focus(4);
        QTest::mouseMove(app.window.get(),
                         scene(named(app.row(0), u"fileSystemName"_s)).center().toPoint());
        app.capture(u"frame-4-row-actions"_s);
    }
};

QTEST_MAIN(FilesViewTest)
#include "tst_files_view.moc"
