// SPDX-License-Identifier: GPL-3.0-or-later
#include "accent-bridge.h"
#include "app-icon.h"
#include "app-session.h"
#include "browser-model.h"
#include "chooser-bridge.h"
#include "device-artwork.h"
#include "device-handle.h"
#include "fixture.h"
#include "iput-dbus-contract.h"
#include "preview-player.h"
#include "qml-warning-test.h"
#include "settings-bridge.h"
#include "video-surface.h"

#include <QDBusMetaType>
#include <QDir>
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

namespace {
class AppFiles : public QQmlAbstractUrlInterceptor {
    QUrl intercept(const QUrl &url, DataType) override {
        constexpr QLatin1StringView prefix("/qt/qml/IPut/App/");
        if (url.scheme() == u"qrc" && url.path().startsWith(prefix))
            return QUrl::fromLocalFile(
                u"%1/IPut/App/%2"_s.arg(IPUT_QML_BUILD, url.path().mid(prefix.size())));
        return url;
    }
};

QQuickItem *choice(QQuickItem *root, const QString &label) {
    if (root->isVisible() && root->property("text").toString() == label &&
        root->metaObject()->indexOfSignal("clicked()") >= 0)
        return root;
    for (auto *child : root->childItems())
        if (auto *found = choice(child, label))
            return found;
    return nullptr;
}

struct SettingsApp {
    SettingsApp() {
        engine.addImportPath(IPUT_QML_BUILD);
        engine.addUrlInterceptor(&files);
    }
    void load(const QSize &size, const QString &guid) {
        QQmlComponent component(&engine, u"IPut.App"_s, u"Main"_s);
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        window.reset(qobject_cast<QQuickWindow *>(component.create()));
        QVERIFY2(window, qPrintable(component.errorString()));
        window->resize(size);
        connection.start();
        QTRY_VERIFY(session.loaded());
        QTRY_VERIFY((device = session.selectedDevice(guid)) && device->settingsReady());
        window->setProperty("page", 2);
        auto *panel = window->findChild<SettingsPanel *>();
        QVERIFY(panel);
        panel->selectDevice(device);
        window->requestActivate();
        QTRY_VERIFY(window->isActive());
        QVERIFY(QQuickTest::qWaitForPolish(window.get()));
    }
    void pick(const QString &label, bool keyboard = false) {
        auto *option = choice(window->contentItem(), label);
        QVERIFY2(option, qPrintable(label));
        QVERIFY(QQuickTest::qWaitForPolish(window.get()));
        const auto rect = option->mapRectToScene(option->boundingRect());
        QVERIFY(QRectF(QPointF(), window->size()).contains(rect));
        QVERIFY(option->isEnabled());
        option->forceActiveFocus(Qt::TabFocusReason);
        QVERIFY(option->hasActiveFocus());
        if (keyboard)
            QTest::keyClick(window.get(), Qt::Key_Return);
        else
            QTest::mouseClick(window.get(), Qt::LeftButton, Qt::NoModifier,
                              rect.center().toPoint());
    }
    void scrollToSettingsEnd() {
        auto *framing = choice(window->contentItem(), u"Fill the screen"_s);
        QVERIFY(framing);
        auto *scroll = framing->parentItem();
        while (scroll && !scroll->inherits("QQuickFlickable"))
            scroll = scroll->parentItem();
        QVERIFY(scroll);
        scroll->setProperty(
            "contentY", qMax(0.0, scroll->property("contentHeight").toDouble() - scroll->height()));
        QVERIFY(QQuickTest::qWaitForPolish(window.get()));
    }
    void capture(const QString &name) {
        const auto directory = qEnvironmentVariable("IPUT_SETTINGS_CAPTURE_DIR");
        if (directory.isEmpty())
            return;
        QVERIFY(QQuickTest::qWaitForPolish(window.get()));
        auto previous = window->grabWindow();
        QTRY_VERIFY(([&] {
            auto current = window->grabWindow();
            const bool stable = !current.isNull() && current == previous;
            previous = current;
            return stable;
        })());
        QCOMPARE(previous.size(), window->size());
        QVERIFY(QDir().mkpath(directory));
        QVERIFY(previous.save(QDir(directory).filePath(name + u".png"_s)));
    }
    IPut::Client::ServiceConnection connection{QDBusConnection::sessionBus()};
    AppSession session{connection};
    AppFiles files;
    QQmlEngine engine;
    std::unique_ptr<QQuickWindow> window;
    DeviceHandle *device = nullptr;
};
} // namespace

class AudioFormatSettingsTest : public iput::test::QmlWarningTest {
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
    void choiceReachesDaemon() {
        SettingsApp app;
        app.load(QSize(1280, 800), u"000A27000000F00D"_s);
        QVERIFY(!QTest::currentTestFailed());
        app.pick(u"MP3"_s);
        QVERIFY(!QTest::currentTestFailed());
        QTRY_COMPARE(app.device->property("audioFormat").toString(), u"mp3"_s);
        auto *mp3 = choice(app.window->contentItem(), u"MP3"_s);
        auto *aac = choice(app.window->contentItem(), u"AAC"_s);
        QVERIFY(mp3 && aac);
        QTRY_VERIFY(mp3->property("checked").toBool());
        QVERIFY(!aac->property("checked").toBool());
        app.pick(u"AAC"_s, true);
        QTRY_COMPARE(app.device->property("audioFormat").toString(), u"aac"_s);
        app.pick(u"MP3"_s, true);
        QTRY_COMPARE(app.device->property("audioFormat").toString(), u"mp3"_s);
        QTRY_VERIFY(!app.device->hasPendingSettings());
        QVERIFY(QMetaObject::invokeMethod(app.device, "setAudioFormat", Q_ARG(QString, u"flac"_s)));
        QVERIFY(!app.device->hasPendingSettings());
        QCOMPARE(app.device->property("audioFormat").toString(), u"mp3"_s);
    }

    void settingsCaptures_data() {
        QTest::addColumn<QSize>("size");
        QTest::newRow("1280x800") << QSize(1280, 800);
        QTest::newRow("1100x600") << QSize(1100, 600);
    }

    void settingsCaptures() {
        QFETCH(QSize, size);
        const auto name = u"audio-format-capture"_s;
        auto bus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, name);
        FakeService daemon(bus);
        QVERIFY(daemon.start(u"idle"_s));
        QVERIFY(bus.registerService(iput::dbus::Service));
        const auto cleanup = qScopeGuard([&] {
            bus.unregisterService(iput::dbus::Service);
            QDBusConnection::disconnectFromBus(name);
        });
        SettingsApp app;
        app.load(size, u"000A270021000001"_s);
        QVERIFY(!QTest::currentTestFailed());
        app.scrollToSettingsEnd();
        QVERIFY(!QTest::currentTestFailed());
        const auto prefix = u"%1x%2-"_s.arg(size.width()).arg(size.height());
        if (qEnvironmentVariableIsSet("IPUT_SETTINGS_BASELINE")) {
            app.capture(prefix + u"baseline"_s);
            return;
        }
        QTRY_COMPARE(app.device->property("audioFormat").toString(), u"aac"_s);
        app.capture(prefix + u"aac"_s);
        app.pick(u"MP3"_s);
        QVERIFY(!QTest::currentTestFailed());
        QTRY_COMPARE(app.device->property("audioFormat").toString(), u"mp3"_s);
        app.capture(prefix + u"mp3"_s);
    }
};

QTEST_MAIN(AudioFormatSettingsTest)
#include "tst_audio_format_settings.moc"
