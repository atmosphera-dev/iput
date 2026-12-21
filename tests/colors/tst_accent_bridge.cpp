// SPDX-License-Identifier: GPL-3.0-or-later
#include "accent-bridge.h"
#include "qml-warning-test.h"
#include "accent-colors.h"

#include <QQmlComponent>
#include <QQmlEngine>
#include <QtTest>
#include <memory>

namespace Colors = IPut::Colors;

class AccentBridgeTest : public iput::test::QmlWarningTest {
    Q_OBJECT

private slots:
    void checkedGlyphUsesContrastMark() {
        const AccentBridge bridge;
        for (const auto &accent : {QColor(121, 198, 238), QColor(247, 249, 251),
                                   QColor(193, 189, 192), QColor(209, 209, 212), QColor(20, 19, 22),
                                   QColor(22, 20, 53), QColor(255, 255, 170), QColor(0, 0, 34)}) {
            for (const auto &face : {QColor(247, 248, 250), QColor(20, 22, 28)}) {
                const auto glyph = bridge.checkedGlyphColor(accent, face);
                QCOMPARE(glyph, bridge.mark(accent, face));
                QVERIFY(bridge.contrast(glyph, face) >= 3);
            }
        }
    }

    void secondaryMarkWorksOnTrackAndHeader() {
        const AccentBridge bridge;
        const QColor track(220, 226, 231);
        const QColor header(232, 236, 239);
        const QColor wheel(247, 249, 251);
        const QColor body(25, 27, 30);
        const auto wheelMark = bridge.sharedMark(wheel, track, header);
        QVERIFY(wheelMark != wheel);
        QVERIFY(bridge.contrast(wheelMark, track) >= 3);
        QVERIFY(bridge.contrast(wheelMark, header) >= 3);
        QCOMPARE(bridge.sharedMark(body, track, header), body);
        const QColor darkTrack(37, 41, 50);
        const QColor darkHeader(13, 14, 18);
        const auto bodyMark = bridge.sharedMark(body, darkTrack, darkHeader);
        QVERIFY(bridge.contrast(bodyMark, darkTrack) >= 3);
        QVERIFY(bridge.contrast(bodyMark, darkHeader) >= 3);
    }

    void invalidColorUsesDefault() {
        const AccentBridge bridge;
        const auto invalid = QVariant::fromValue(QColor());
        const auto sky = Colors::defaultAccent();
        const QColor page(247, 248, 250);
        const QColor rail(42, 59, 74);
        const QColor music(53, 73, 90);
        const QColor free(220, 226, 231);
        const QColor fallback(117, 153, 181);
        QCOMPARE(bridge.resolve(invalid), QColor::fromRgba(sky));
        QCOMPARE(bridge.luminance(invalid), Colors::relativeLuminance(sky));
        QCOMPARE(bridge.contrast(invalid, page), Colors::contrast(sky, page.rgba()));
        QCOMPARE(bridge.contrast(page, invalid), Colors::contrast(page.rgba(), sky));
        QCOMPARE(bridge.ink(invalid), QColor::fromRgba(Colors::ink(sky)));
        QCOMPARE(bridge.line(invalid), QColor::fromRgba(Colors::line(sky)));
        QCOMPARE(bridge.ring(invalid), QColor::fromRgba(Colors::ring(sky)));
        QCOMPARE(bridge.tint(invalid, 0.24), QColor::fromRgba(Colors::tint(sky, 0.24)));
        QCOMPARE(bridge.mark(invalid, page), QColor::fromRgba(Colors::mark(sky, page.rgba())));
        QCOMPARE(bridge.sidebarAccent(invalid, rail),
                 QColor::fromRgba(Colors::sidebarAccent(sky, rail.rgba())));
        QCOMPARE(bridge.storageVideo(invalid, music, free, fallback),
                 QColor::fromRgba(
                     Colors::storageVideo(sky, music.rgba(), free.rgba(), fallback.rgba())));
        QCOMPARE(bridge.swatchEdge(invalid, 0.36), QColor::fromRgba(Colors::swatchEdge(sky, 0.36)));
        const QColor transparent(0, 0, 0, 0);
        QCOMPARE(bridge.resolve(transparent), transparent);
    }

    void emptyQmlStringUsesDefault() {
        qmlRegisterTypesAndRevisions<AccentBridge>("IPut.App", 1);
        qmlRegisterModule("IPut.App", 1, 0);
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import IPut.App
            QtObject {
                property color resolved: AccentColors.resolve("")
                property color invalid: AccentColors.resolve("not-a-color")
                property color valid: AccentColors.resolve("#FF5000")
                property color surface: "#F7F8FA"
                property color mark: AccentColors.mark("", surface)
                property color line: AccentColors.line("")
                property color sidebar: AccentColors.sidebarAccent("", surface)
            }
        )",
                          QUrl());
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> object(component.create());
        QVERIFY2(object, qPrintable(component.errorString()));
        const auto sky = Colors::defaultAccent();
        QCOMPARE(object->property("resolved").value<QColor>(), QColor::fromRgba(sky));
        QCOMPARE(object->property("invalid").value<QColor>(), QColor::fromRgba(sky));
        QCOMPARE(object->property("valid").value<QColor>(), QColor(255, 80, 0));
        QCOMPARE(object->property("line").value<QColor>(), QColor::fromRgba(Colors::line(sky)));
        const auto surface = object->property("surface").value<QColor>().rgba();
        QCOMPARE(object->property("mark").value<QColor>(),
                 QColor::fromRgba(Colors::mark(sky, surface)));
        QCOMPARE(object->property("sidebar").value<QColor>(),
                 QColor::fromRgba(Colors::sidebarAccent(sky, surface)));
    }
};

QTEST_MAIN(AccentBridgeTest)
#include "tst_accent_bridge.moc"
