// SPDX-License-Identifier: GPL-3.0-or-later
#include "accent-bridge.h"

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

class AppSwitchTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        qmlRegisterTypesAndRevisions<AccentBridge>("IPut.App", 1);
        qmlRegisterModule("IPut.App", 1, 0);
    }

    void retainsKnobGeometry_data() {
        QTest::addColumn<bool>("mirrored");
        QTest::newRow("left-to-right") << false;
        QTest::newRow("right-to-left") << true;
    }

    void retainsKnobGeometry() {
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
            }
        )",
                          QUrl());
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> object(
            component.createWithInitialProperties({{u"testMirrored"_s, mirrored}}));
        auto *control = qobject_cast<QQuickItem *>(object.get());
        QVERIFY2(control, qPrintable(component.errorString()));
        auto *track = control->findChild<QQuickItem *>(u"switchTrack"_s);
        auto *knob = control->findChild<QQuickItem *>(u"switchKnob"_s);
        QVERIFY(track && knob);
        QCOMPARE(control->property("mirrored").toBool(), mirrored);

        QQuickWindow window;
        window.resize(320, 140);
        control->setParentItem(window.contentItem());
        control->setPosition({20, 20});
        window.show();
        QCOMPARE(track->width(), 40.0);
        QCOMPARE(track->height(), 20.0);
        const auto *border = track->property("border").value<QObject *>();
        QVERIFY(border);
        const auto width = border->property("width").toDouble();
        QVERIFY(width > 0);
        const auto inset = knob->property("inset").toDouble();
        const auto click = control->mapToScene({control->width() / 2, control->height() / 2});

        bool checked = false;
        const auto verifyGeometry = [&] {
            QCOMPARE(control->property("checked").toBool(), checked);
            QVERIFY(knob->width() > 0);
            QCOMPARE(knob->width(), knob->height());
            QVERIFY(knob->x() >= 0 && knob->x() + knob->width() <= track->width());
            QCOMPARE(knob->x(),
                     checked != mirrored ? track->width() - knob->width() - inset : inset);
            QCOMPARE(knob->y(), inset);
            QCOMPARE(border->property("width").toDouble(), width);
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
