// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/ffmpeg_fixture.h"
#include "qml-warning-test.h"
#include "preview-window-fixture.h"

#include <QTemporaryDir>
#include <QtTest>
#include <array>

using namespace Qt::StringLiterals;
using namespace iput::test;

namespace {
using CardRects = std::array<QRectF, 5>;

CardRects cardRects(QObject *dialog) {
    const auto *header = dialog->property("header").value<QQuickItem *>();
    const auto *content = dialog->property("contentItem").value<QQuickItem *>();
    const auto *video = content->findChild<iput::preview::VideoSurface *>();
    const auto *controls = content->childItems().constLast();
    return {sceneRect(content->parentItem()), sceneRect(header), sceneRect(video),
            sceneRect(controls), sceneRect(header->findChild<QQuickItem *>(u"videoClose"_s))};
}
} // namespace

class VideoCardGeometryTest : public iput::test::QmlWarningTest {
    Q_OBJECT

private:
    void setUpTestCase() override { PreviewWindow::registerTypes(); }

private slots:
    void checkedVideoGlyph();
    void keepsSlotsAcrossMedia();
};

void VideoCardGeometryTest::checkedVideoGlyph() {
    PreviewWindow fixture(R"qml(
        import QtQuick
        import QtQuick.Controls.Basic
        import IPut.App
        ApplicationWindow {
            id: parentWindow
            required property PreviewPlayer player
            property alias card: card
            width: 1280
            height: 800
            color: Theme.page
            palette.highlight: "#79C6EE"
            palette.inactive.highlight: "#79C6EE"
            VideoPreviewDialog { id: card; player: parentWindow.player }
        }
    )qml");
    auto *window = fixture.window();
    QVERIFY2(window, qPrintable(fixture.component.errorString()));
    auto *card = window->property("card").value<QObject *>();
    QVERIFY(card);
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto video = scratch.filePath(u"checked-toggle.mp4"_s);
    QByteArray error;
    QVERIFY2(ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"smptebars=s=320x180:r=5"_s, u"-t"_s, u"5"_s,
                     u"-c:v"_s, u"mpeg4"_s, video},
                    error),
             error.constData());
    fixture.player.setAutoplay(true);
    fixture.player.session().playFrom(u"checked-toggle"_s,
                                      {{.id = u"clip"_s,
                                        .path = video,
                                        .title = u"Live"_s,
                                        .artist = u"Live sessions"_s,
                                        .durationMs = 5000,
                                        .video = true,
                                        .playable = true}},
                                      0);
    window->show();
    card->setProperty("active", true);
    QTRY_VERIFY(card->property("opened").toBool());
    QTRY_VERIFY(!fixture.player.session().frame().isNull());
    fixture.player.session().pause();
    auto *glyph = card->property("contentItem")
                      .value<QQuickItem *>()
                      ->findChild<QQuickItem *>(u"switchGlyph"_s);
    QVERIFY(glyph && glyph->isVisible());
    auto *control = glyph->parentItem()->parentItem();
    QVERIFY(control->property("checked").toBool());
    const AccentBridge colors;
    const auto face = control->property("glyphFace").value<QColor>();
    const auto expected = colors.mark(QColor(121, 198, 238), face);
    QCOMPARE(glyph->property("color").value<QColor>(), expected);
    QVERIFY(colors.contrast(expected, face) >= 3);
    const auto captureDir = qEnvironmentVariable("IPUT_CARD_CAPTURE_DIR");
    if (!captureDir.isEmpty()) {
        QTRY_VERIFY(!window->grabWindow().isNull());
        QCOMPARE(window->size(), QSize(1280, 800));
        QVERIFY(window->grabWindow().save(captureDir + u"/checked-video-glyph.png"_s));
    }
}

void VideoCardGeometryTest::keepsSlotsAcrossMedia() {
    PreviewWindow fixture(R"qml(
            import QtQuick
            import QtQuick.Controls.Basic
            import IPut.App
            ApplicationWindow {
                required property PreviewPlayer player
                property alias card: card
                width: 1100
                height: 640
                color: Theme.page
                property color captureAccent: "#FF5000"
                palette.highlight: captureAccent
                VideoPreviewDialog { id: card; player: parentWindow.player }
                id: parentWindow
            }
        )qml");
    auto *window = fixture.window();
    QVERIFY2(window, qPrintable(fixture.component.errorString()));
    const auto accent = qEnvironmentVariable("IPUT_CARD_CAPTURE_ACCENT");
    if (!accent.isEmpty())
        window->setProperty("captureAccent", QColor(accent));
    auto *card = window->property("card").value<QObject *>();
    QVERIFY(card);
    window->show();

    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto landscape = scratch.filePath(u"landscape.mp4"_s);
    const auto portrait = scratch.filePath(u"portrait.mp4"_s);
    const auto rotated = scratch.filePath(u"rotated.mp4"_s);
    QByteArray error;
    QVERIFY2(
        ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"smptebars=s=320x180:r=5"_s, u"-f"_s, u"lavfi"_s,
                u"-i"_s, u"sine"_s, u"-t"_s, u"5"_s, u"-c:v"_s, u"mpeg4"_s, landscape},
               error),
        error.constData());
    // A long timeline with just four frames keeps the fixture small.
    QVERIFY2(ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"smptebars=s=180x320:r=1/925"_s, u"-t"_s,
                     u"3700"_s, u"-c:v"_s, u"mpeg4"_s, portrait},
                    error),
             error.constData());
    QVERIFY2(
        ffmpeg({u"-display_rotation"_s, u"90"_s, u"-i"_s, landscape, u"-c"_s, u"copy"_s, rotated},
               error),
        error.constData());

    const auto longName = u"A long name for a music video "_s.repeated(15);
    const auto japanese = u"春の音楽、カタカナとひらがな"_s.repeated(12);
    const auto longDevice = u"Add to very long iPod name "_s.repeated(10);
    struct Case {
        QString title, path, badge, action;
    };
    const Case cases[] = {{u"Live"_s, landscape, {}, u"Edit..."_s},
                          {longName, portrait, u"Missing tags"_s, longDevice},
                          {{}, rotated, {}, {}},
                          {japanese, landscape, u"Needs conversion"_s, u"Edit..."_s}};

    CardRects expected;
    const auto captureDir = qEnvironmentVariable("IPUT_CARD_CAPTURE_DIR");
    int index = 0;
    for (const auto &test : cases) {
        fixture.player.session().playFrom(u"geometry"_s,
                                          {{.id = u"clip"_s,
                                            .path = test.path,
                                            .title = test.title,
                                            .artist = index == 1 ? longName : u"Live sessions"_s,
                                            .durationMs = index == 1 ? 3'700'000 : 5000,
                                            .badge = test.badge,
                                            .video = true,
                                            .playable = true}},
                                          0);
        card->setProperty("actionText", test.action);
        card->setProperty("active", true);
        QTRY_VERIFY(card->property("opened").toBool());
        QTRY_VERIFY(!fixture.player.session().frame().isNull());
        if (index == 1) {
            QCOMPARE(fixture.player.durationText(), u"1:01:40"_s);
            QCOMPARE(fixture.player.session().decodedAudioFrames(), 0);
        }
        fixture.player.session().pause();
        if (index == 0) {
            const auto *meta =
                card->property("header").value<QQuickItem *>()->findChild<QQuickItem *>(
                    u"previewMetaLine"_s);
            QVERIFY(meta && meta->isVisible());
            QTRY_VERIFY(!meta->property("truncated").toBool());
        }
        const auto actual = cardRects(card);
        qInfo() << index << actual[0] << actual[1] << actual[2] << actual[3];
        if (index == 0)
            expected = actual;
        if (!captureDir.isEmpty() && index < 3)
            QVERIFY(window->grabWindow().save(captureDir + u"/video-%1.png"_s.arg(index)));
        QCOMPARE(actual, expected);
        card->setProperty("active", false);
        QTRY_VERIFY(!card->property("visible").toBool());
        fixture.player.stop();
        ++index;
    }
    QCOMPARE(expected[2].size(), QSizeF(640, 360));
    QCOMPARE(expected[4].size(), QSizeF(35, 35));
    QCOMPARE(expected[4].top() - expected[1].top(), 6.0);

    window->resize(1100, 360);
    card->setProperty("active", true);
    QTRY_VERIFY(card->property("opened").toBool());
    QTRY_VERIFY(cardRects(card)[2].width() < expected[2].width());
    const auto smaller = cardRects(card);
    QVERIFY(smaller[2].height() > 0);
    QCOMPARE(smaller[2].width() / smaller[2].height(), 640.0 / 360.0);
    QCOMPARE(smaller[1].height(), expected[1].height());
    QCOMPARE(smaller[3].height(), expected[3].height());
    QCOMPARE(smaller[4].size(), expected[4].size());
    QCOMPARE(smaller[4].top() - smaller[1].top(), 6.0);
}

QTEST_MAIN(VideoCardGeometryTest)
#include "tst_video_card_geometry.moc"
