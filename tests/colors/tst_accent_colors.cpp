// SPDX-License-Identifier: GPL-3.0-or-later
#include "accent-colors.h"

#include <QTest>
#include <cmath>

namespace Colors = IPut::Colors;

namespace {
constexpr quint32 sky = 0xff79c6ee;
constexpr quint32 black = 0xff000000;
constexpr quint32 white = 0xffffffff;
constexpr quint32 yellow = 0xffffd400;
constexpr quint32 orange = 0xffff5000;
constexpr quint32 dark = 0xff1e222b;
constexpr quint32 lightPage = 0xfff7f8fa;
constexpr quint32 darkPage = 0xff14161c;
constexpr quint32 deviceSelected = 0xff2a3b4a;

bool oldUseLightInk(quint32 rgb) {
    const auto linear = [](uint channel) {
        const auto s = channel / 255.0;
        return s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
    };
    const auto luminance = [&linear](uint color) {
        return 0.2126 * linear((color >> 16) & 255) + 0.7152 * linear((color >> 8) & 255) +
               0.0722 * linear(color & 255);
    };
    const auto contrast = [](double a, double b) {
        return (qMax(a, b) + 0.05) / (qMin(a, b) + 0.05);
    };
    const auto background = luminance(rgb);
    return contrast(background, 1) > contrast(background, 0);
}

void compareRgb(quint32 actual, quint32 expected, int tolerance) {
    QCOMPARE(actual >> 24, expected >> 24);
    for (auto shift : {16, 8, 0})
        QVERIFY2(std::abs(int((actual >> shift) & 255) - int((expected >> shift) & 255)) <=
                     tolerance,
                 qPrintable(QStringLiteral("%1 vs %2").arg(actual, 8, 16).arg(expected, 8, 16)));
}
} // namespace

class AccentColorsTest : public QObject {
    Q_OBJECT

private slots:
    void defaultAccent() { QCOMPARE(Colors::defaultAccent(), sky); }
    void luminanceAndContrast();
    void oldInkDecision();
    void paintRoles_data();
    void paintRoles();
    void skyShades();
    void markSteps();
    void storageVideo_data();
    void storageVideo();
    void swatchEdges();
};

void AccentColorsTest::luminanceAndContrast() {
    QCOMPARE(Colors::relativeLuminance(black), 0.0);
    QCOMPARE(Colors::relativeLuminance(white), 1.0);
    QCOMPARE(Colors::relativeLuminance(0xffff0000), 0.2126);
    QCOMPARE(Colors::relativeLuminance(0xff00ff00), 0.7152);
    QCOMPARE(Colors::relativeLuminance(0xff0000ff), 0.0722);
    QCOMPARE(Colors::relativeLuminance(0xff010101), 1 / (255.0 * 12.92));
    QCOMPARE(Colors::contrast(black, white), 21.0);
    QCOMPARE(Colors::contrast(white, black), 21.0);
    QCOMPARE(Colors::contrast(sky, sky), 1.0);
}

void AccentColorsTest::oldInkDecision() {
    for (quint32 r = 0; r <= 255; r += 5)
        for (quint32 g = 0; g <= 255; g += 5)
            for (quint32 b = 0; b <= 255; b += 5) {
                const quint32 accent = black | (r << 16) | (g << 8) | b;
                QCOMPARE(Colors::useLightInk(accent), oldUseLightInk(accent));
                QVERIFY(Colors::contrast(Colors::ink(accent), accent) >= 4.5);
            }
}

void AccentColorsTest::paintRoles_data() {
    QTest::addColumn<quint32>("accent");
    QTest::addColumn<quint32>("ink");
    QTest::addColumn<bool>("lightInk");
    QTest::addColumn<quint32>("onLight");
    QTest::addColumn<quint32>("onDark");
    QTest::newRow("sky") << sky << 0xff072636u << false << 0xff558ba7u << sky;
    QTest::newRow("black") << black << white << true << black << 0xff666666u;
    QTest::newRow("white") << white << 0xff1f1f1fu << false << 0xff808080u << white;
    QTest::newRow("yellow") << yellow << 0xff3d3300u << false << 0xff997f00u << yellow;
    QTest::newRow("orange") << orange << 0xff3d1300u << false << orange << orange;
    QTest::newRow("dark") << dark << white << true << dark << 0xff62646bu;
}

void AccentColorsTest::paintRoles() {
    QFETCH(quint32, accent);
    QFETCH(quint32, ink);
    QFETCH(bool, lightInk);
    QFETCH(quint32, onLight);
    QFETCH(quint32, onDark);
    QCOMPARE(Colors::useLightInk(accent), lightInk);
    QCOMPARE(Colors::ink(accent), ink);
    QVERIFY(Colors::contrast(ink, accent) >= 4.5);
    QCOMPARE(Colors::mark(accent, lightPage), onLight);
    QCOMPARE(Colors::mark(accent, darkPage), onDark);
    QVERIFY(Colors::contrast(onLight, lightPage) >= 3.0);
    QVERIFY(Colors::contrast(onDark, darkPage) >= 3.0);
    const auto sidebar = Colors::sidebarAccent(accent, deviceSelected);
    QCOMPARE(sidebar, Colors::mark(accent, deviceSelected));
    QVERIFY(Colors::contrast(sidebar, deviceSelected) >= 3.0);
    QCOMPARE(Colors::tint(accent, 0.24), quint32(0x3d000000 | (accent & 0xffffff)));
    QCOMPARE(Colors::tint(accent, 0.17), quint32(0x2b000000 | (accent & 0xffffff)));
}

void AccentColorsTest::skyShades() {
    compareRgb(Colors::line(sky), 0xff5daed7, 6);
    compareRgb(Colors::ring(sky), 0xff3885aa, 6);
    QCOMPARE(Colors::line(0x0079c6ee) >> 24, 0u);
    QCOMPARE(Colors::ring(0x8079c6ee) >> 24, 0x80u);
    QCOMPARE(Colors::line(black), black);
    QCOMPARE(Colors::ring(black), black);
}

void AccentColorsTest::markSteps() {
    constexpr quint32 gray = 0xff555555;
    QCOMPARE(Colors::mark(gray, gray), 0xffaaaaaau);
    constexpr quint32 lightGray = 0xffbcbcbc;
    QCOMPARE(Colors::mark(lightGray, lightGray), 0xff5e5e5eu);
}

void AccentColorsTest::storageVideo_data() {
    QTest::addColumn<quint32>("accent");
    QTest::addColumn<quint32>("music");
    QTest::addColumn<quint32>("track");
    QTest::addColumn<quint32>("fallback");
    QTest::addColumn<quint32>("expected");
    constexpr quint32 lightTrack = 0xffdce2e7;
    constexpr quint32 darkTrack = 0xff252932;
    constexpr quint32 lightFallback = 0xff7599b5;
    constexpr quint32 darkFallback = 0xff4f637a;
    constexpr quint32 red = 0xffd12b40;
    QTest::newRow("sky/light") << sky << 0xff35495au << lightTrack << lightFallback << sky;
    QTest::newRow("sky/dark") << sky << 0xff8297a9u << darkTrack << darkFallback << darkFallback;
    QTest::newRow("unreadable primary") << white << black << white << sky << sky;
    QTest::newRow("matches Music") << black << black << white << sky << sky;
    QTest::newRow("red/dark Music") << red << 0xff191b1eu << lightTrack << lightFallback << red;
    QTest::newRow("orange/grey Music")
        << orange << 0xff7e7f80u << lightTrack << lightFallback << orange;
    QTest::newRow("fallback only clears Music")
        << sky << 0xff8297a9u << darkTrack << 0xff303640u << sky;
}

void AccentColorsTest::storageVideo() {
    QFETCH(quint32, accent);
    QFETCH(quint32, music);
    QFETCH(quint32, track);
    QFETCH(quint32, fallback);
    QFETCH(quint32, expected);
    QCOMPARE(Colors::storageVideo(accent, music, track, fallback), expected);
}

void AccentColorsTest::swatchEdges() {
    QCOMPARE(Colors::swatchEdge(sky, 0.36), 0xff4d7f98u);
    QCOMPARE(Colors::swatchEdge(black, 0.36), 0xff5c5c5cu);
    QCOMPARE(Colors::swatchEdge(white, 0.36), 0xffa3a3a3u);
    QCOMPARE(Colors::swatchEdge(0x001e222b, 0.36), 0x5c6f7277u);
}

QTEST_APPLESS_MAIN(AccentColorsTest)
#include "tst_accent_colors.moc"
