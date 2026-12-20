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

QTEST_MAIN(AppSwitchTest)
#include "tst_app_switch.moc"
