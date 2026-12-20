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

#include <QQmlAbstractUrlInterceptor>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QtTest>
#include <memory>

using namespace Qt::StringLiterals;

namespace {
// Load the app's real QML and assets from the build and source trees, without
// relying on the app executable's embedded resources or entering its main().
class AppFiles : public QQmlAbstractUrlInterceptor {
    QUrl intercept(const QUrl &url, DataType) override {
        const auto path = url.path();
        if (url.scheme() == u"qrc") {
            constexpr QLatin1StringView modulePath("/qt/qml/IPut/App/");
            constexpr QLatin1StringView assetPath("/iput/");
            if (path.startsWith(modulePath))
                return QUrl::fromLocalFile(
                    u"%1/IPut/App/%2"_s.arg(IPUT_QML_BUILD, path.mid(modulePath.size())));
            if (path.startsWith(assetPath))
                return QUrl::fromLocalFile(
                    u"%1/%2"_s.arg(IPUT_APP_SOURCE, path.mid(assetPath.size())));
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
} // namespace

class SyncEjectFocusTest : public QObject {
    Q_OBJECT
private slots:
    void switchesInteractionAndHandsOffFocus() {
        qmlRegisterTypesAndRevisions<
            AccentBridge, AppSession, BrowserModel, BrowserActions, BrowserRow, ChooserBridge,
            ChooserControl, ChoiceCatalog, ColorSelection, DeviceArtwork, DeviceHandle, EditDraft,
            SaveDraft, PreviewPlayer, SetupWizard, iput::preview::VideoSurface>("IPut.App", 1);
        qmlRegisterModule("IPut.App", 1, 0);
        IPut::Client::ServiceConnection connection(QDBusConnection::sessionBus());
        AppSession session(connection);
        DeviceHandle device(session, u"/org/iput/IPut1/devices/000A270021000001"_s, 1);
        PreviewPlayer player;
        BrowserModel folders;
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

        AppFiles files;
        QQmlEngine engine;
        engine.addImportPath(IPUT_QML_BUILD);
        engine.addUrlInterceptor(&files);
        QQuickWindow window;
        window.resize(1000, 680);
        QQmlComponent component(&engine, u"IPut.App"_s, u"DeviceView"_s);
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> view(
            component.createWithInitialProperties({{u"device"_s, QVariant::fromValue(&device)},
                                                   {u"preview"_s, QVariant::fromValue(&player)},
                                                   {u"folders"_s, QVariant::fromValue(&folders)}}));
        auto *page = qobject_cast<QQuickItem *>(view.get());
        QVERIFY2(page, qPrintable(component.errorString()));
        page->setParentItem(window.contentItem());
        page->setSize(window.size());
        window.show();
        window.requestActivate();
        QTRY_VERIFY(window.isActive());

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
};

QTEST_MAIN(SyncEjectFocusTest)
#include "tst_sync_eject_focus.moc"
