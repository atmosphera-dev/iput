// SPDX-License-Identifier: GPL-3.0-or-later
#include "app-session.h"
#include "accent-bridge.h"
#include "browser-model.h"
#include "chooser-bridge.h"
#include "device-artwork.h"
#include "device-handle.h"
#include "preview-player.h"
#include "settings-bridge.h"
#include "video-surface.h"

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
#include <memory>

using namespace Qt::StringLiterals;

namespace {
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
    DeviceHandle device{session, u"/org/iput/IPut1/devices/000A270021000001"_s, 1};
    PreviewPlayer player;
    BrowserModel folders;
    AppFiles files;
    QQmlEngine engine;
    QQuickWindow window;
    std::unique_ptr<QObject> view;
    QQuickItem *page = nullptr;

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
} // namespace

class SyncEjectFocusTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        qmlRegisterTypesAndRevisions<AccentBridge, AppSession, BrowserModel, BrowserActions,
                                     BrowserRow, ChooserBridge, ChooserControl, ChoiceCatalog,
                                     ColorSelection, DeviceArtwork, DeviceHandle, DeviceListModel,
                                     EditDraft, SaveDraft, PreviewPlayer, SetupWizard,
                                     iput::preview::VideoSurface>("IPut.App", 1);
        qmlRegisterModule("IPut.App", 1, 0);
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
        QQmlComponent component(&fixture.engine, u"IPut.App"_s, u"SourceButton"_s);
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
            if (child->isVisible()) {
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
};

QTEST_MAIN(SyncEjectFocusTest)
#include "tst_sync_eject_focus.moc"
