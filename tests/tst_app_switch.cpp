// SPDX-License-Identifier: GPL-3.0-or-later
#include "accent-bridge.h"
#include "qml-warning-test.h"

#include <QQmlAbstractUrlInterceptor>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QtTest>
#include <memory>

using namespace Qt::StringLiterals;

namespace {
class AppFiles : public QQmlAbstractUrlInterceptor {
    QUrl intercept(const QUrl &url, DataType) override {
        if (url.scheme() != u"qrc")
            return url;
        constexpr QLatin1StringView module("/qt/qml/IPut/App/");
        constexpr QLatin1StringView assets("/iput/");
        const auto path = url.path();
        if (path.startsWith(module))
            return QUrl::fromLocalFile(
                u"%1/IPut/App/%2"_s.arg(IPUT_QML_BUILD, path.mid(module.size())));
        if (path.startsWith(assets))
            return QUrl::fromLocalFile(u"%1/%2"_s.arg(IPUT_APP_SOURCE, path.mid(assets.size())));
        return url;
    }
};
} // namespace

class AppSwitchTest : public iput::test::QmlWarningTest {
    Q_OBJECT

private:
    void setUpTestCase() override {
        qmlRegisterTypesAndRevisions<AccentBridge>("IPut.App", 1);
        qmlRegisterModule("IPut.App", 1, 0);
    }

private slots:
    void linkedGlyphFollowsAccentAndDisabledInk() {
        AppFiles files;
        QQmlEngine engine;
        engine.addImportPath(IPUT_QML_BUILD);
        engine.addUrlInterceptor(&files);
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import QtQuick.Controls.Basic
            import IPut.App
            ApplicationWindow {
                width: 320
                height: 140
                palette.highlight: "#FFFFAA"
                palette.inactive.highlight: "#FFFFAA"
                property color expectedMark: AccentColors.mark(palette.highlight, Theme.page)
                property color disabledInk: Theme.disabledInk
                property color idleInk: Theme.linkIdle
                SyncEjectLink { objectName: "link"; linked: true }
            }
        )",
                          QUrl());
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> object(component.create());
        QVERIFY2(object, qPrintable(component.errorString()));
        auto *window = qobject_cast<QQuickWindow *>(object.get());
        QVERIFY(window);
        window->show();
        auto *link = object->findChild<QQuickItem *>(u"link"_s);
        QVERIFY(link);
        QQuickItem *glyph = nullptr;
        for (auto *item : link->findChildren<QQuickItem *>()) {
            if (item->property("source").toUrl().toString().endsWith(u"i-link.svg"))
                glyph = item;
        }
        QVERIFY(glyph);
        QTRY_COMPARE(glyph->property("color").value<QColor>(),
                     object->property("expectedMark").value<QColor>());
        link->setEnabled(false);
        QTRY_COMPARE(glyph->property("color").value<QColor>(),
                     object->property("disabledInk").value<QColor>());
        link->setEnabled(true);
        link->setProperty("linked", false);
        QTRY_COMPARE(glyph->property("color").value<QColor>(),
                     object->property("idleInk").value<QColor>());
    }

    void checkedGlyphColor_data() {
        QTest::addColumn<QString>("type");
        QTest::addColumn<QColor>("accent");
        QTest::addColumn<bool>("dark");
        for (const auto &type : {u"AppSwitch"_s, u"ActionButton"_s}) {
            for (const auto &accent : {u"#79C6EE"_s, u"#F7F9FB"_s, u"#C1BDC0"_s, u"#D1D1D4"_s,
                                       u"#141316"_s, u"#161435"_s, u"#FFFFAA"_s, u"#000022"_s}) {
                for (const bool dark : {false, true})
                    QTest::newRow(
                        qPrintable(type + accent + (dark ? u"-dark-face"_s : u"-light-face"_s)))
                        << type << QColor(accent) << dark;
            }
        }
    }

    void checkedGlyphColor();

    void retainsGlyphGeometry_data() {
        QTest::addColumn<bool>("mirrored");
        QTest::newRow("left-to-right") << false;
        QTest::newRow("right-to-left") << true;
    }

    void retainsGlyphGeometry() {
        QFETCH(bool, mirrored);
        AppFiles files;
        QQmlEngine engine;
        engine.addImportPath(IPUT_QML_BUILD);
        engine.addUrlInterceptor(&files);
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import IPut.App
            AppSwitch {
                required property bool testMirrored
                LayoutMirroring.enabled: testMirrored
                text: "Autoplay"
                glyph: Theme.assets + "i-infinity.svg"
            }
        )",
                          QUrl());
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> object(
            component.createWithInitialProperties({{u"testMirrored"_s, mirrored}}));
        auto *control = qobject_cast<QQuickItem *>(object.get());
        QVERIFY2(control, qPrintable(component.errorString()));
        auto *glyph = control->findChild<QQuickItem *>(u"switchGlyph"_s);
        QVERIFY(glyph);
        QCOMPARE(control->property("mirrored").toBool(), mirrored);

        QQuickWindow window;
        window.resize(320, 140);
        control->setParentItem(window.contentItem());
        control->setPosition({20, 20});
        window.show();
        const auto click = control->mapToScene({control->width() / 2, control->height() / 2});
        const auto size = control->size();
        const auto iconRect = glyph->mapRectToScene(glyph->boundingRect());
        // Qt may align the center to a whole logical pixel in an odd-sized slot.
        QVERIFY(qAbs(iconRect.center().x() - click.x()) <= 0.5);
        QVERIFY(qAbs(iconRect.center().y() - click.y()) <= 0.5);
        QVERIFY(iconRect.width() > 0);

        bool checked = false;
        const auto verifyGeometry = [&] {
            QCOMPARE(control->property("checked").toBool(), checked);
            QCOMPARE(control->size(), size);
            QCOMPARE(glyph->mapRectToScene(glyph->boundingRect()), iconRect);
            QCOMPARE(control->property("tooltip").toString(),
                     checked ? u"Autoplay: On"_s : u"Autoplay: Off"_s);
        };
        verifyGeometry();
        for (int i = 0; i < 5; ++i) {
            QVERIFY(QMetaObject::invokeMethod(control, "toggle"));
            checked = !checked;
            verifyGeometry();
        }
        for (int i = 0; i < 5; ++i) {
            QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, click.toPoint());
            checked = !checked;
            verifyGeometry();
        }
    }
};

void AppSwitchTest::checkedGlyphColor() {
    QFETCH(QString, type);
    QFETCH(QColor, accent);
    QFETCH(bool, dark);
    AppFiles files;
    QQmlEngine engine;
    engine.addImportPath(IPUT_QML_BUILD);
    engine.addUrlInterceptor(&files);
    QQmlComponent component(&engine);
    const auto qml = QString::fromUtf8(R"qml(
        import QtQuick
        import QtQuick.Controls.Basic
        import IPut.App
        %1 {
            checkable: true
            text: "Autoplay"
            glyph: Theme.assets + "i-infinity.svg"
            property color testAccent
            property bool testDark
            surface: testDark ? "#191C23" : %4
            palette.highlight: testAccent
            palette.inactive.highlight: testAccent
            property color testInk: Theme.ink
            property color testDisabledInk: Theme.disabledInk
            property color testUnderlay: %2
            property color testOverlay: background.children[0].color
            property color testFace: Qt.tint(Qt.tint(testUnderlay, background.color),
                background.children[0].visible
                    ? Qt.rgba(testOverlay.r, testOverlay.g, testOverlay.b, background.children[0].opacity)
                    : Theme.clear)
            %3
        }
    )qml");
    component.setData(
        qml.arg(type, type == u"AppSwitch" ? u"surface"_s : u"Theme.page"_s,
                type == u"ActionButton" ? u"display: AbstractButton.TextBesideIcon"_s : QString(),
                type == u"AppSwitch" ? u"Theme.previewBand"_s : u"Theme.field"_s)
            .toUtf8(),
        QUrl());
    QVERIFY2(component.isReady(), qPrintable(component.errorString()));
    std::unique_ptr<QObject> object(
        component.createWithInitialProperties({{u"testAccent"_s, accent}, {u"testDark"_s, dark}}));
    auto *control = qobject_cast<QQuickItem *>(object.get());
    QVERIFY2(control, qPrintable(component.errorString()));
    QQuickItem *glyph = nullptr;
    QQuickItem *label = nullptr;
    for (auto *item : control->findChildren<QQuickItem *>()) {
        if (item->property("source").toUrl().toString().endsWith(u"i-infinity.svg"))
            glyph = item;
        if (item->property("text").toString() == u"Autoplay" &&
            item->metaObject()->indexOfProperty("color") >= 0)
            label = item;
    }
    QVERIFY(glyph);
    if (type == u"ActionButton")
        QVERIFY(label);
    QQuickWindow window;
    window.resize(320, 140);
    control->setParentItem(window.contentItem());
    window.show();
    const AccentBridge colors;
    for (const bool checked : {false, true}) {
        control->setProperty("checked", checked);
        for (const bool enabled : {true, false}) {
            control->setEnabled(enabled);
            const auto ink =
                control->property(enabled ? "testInk" : "testDisabledInk").value<QColor>();
            for (const bool down : {false, true}) {
                control->setProperty("down", down);
                const auto face = control->property("testFace").value<QColor>();
                const auto expected = enabled && checked ? colors.mark(accent, face) : ink;
                QCOMPARE(glyph->property("color").value<QColor>(), expected);
                if (label)
                    QCOMPARE(label->property("color").value<QColor>(), ink);
                if (enabled && checked)
                    QVERIFY(colors.contrast(expected, face) >= 3);
            }
            control->setProperty("down", false);
        }
        control->setEnabled(true);
    }
    if (type == u"ActionButton") {
        control->setProperty("dimAccentWhenDisabled", true);
        control->setEnabled(false);
        QCOMPARE(glyph->property("color").value<QColor>(),
                 control->property("testDisabledInk").value<QColor>());
        control->setEnabled(true);
        control->setProperty("checkable", false);
        control->setProperty("checked", true);
        QCOMPARE(glyph->property("color").value<QColor>(),
                 control->property("testInk").value<QColor>());
        control->setEnabled(false);
        QCOMPARE(glyph->property("color").value<QColor>(),
                 control->property("testInk").value<QColor>());
    }
}

QTEST_MAIN(AppSwitchTest)
#include "tst_app_switch.moc"
