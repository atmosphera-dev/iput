// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/ffmpeg_fixture.h"
#include "qml-warning-test.h"
#include "preview-window-fixture.h"

#include <QAccessible>
#include <QTemporaryDir>
#include <QWheelEvent>
#include <QtTest>

using namespace Qt::StringLiterals;
using namespace iput::test;

namespace {
void turnWheel(QQuickWindow *window, QPointF point, int delta) {
    QWheelEvent event(point, window->mapToGlobal(point), {}, QPoint(0, delta), Qt::NoButton,
                      Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(window, &event);
}
} // namespace

class VolumePopupTest : public iput::test::QmlWarningTest {
    Q_OBJECT

private:
    void setUpTestCase() override { PreviewWindow::registerTypes(); }

private slots:
    void volumeControls_data() {
        QTest::addColumn<bool>("video");
        QTest::newRow("video") << true;
        QTest::newRow("audio") << false;
    }

    void volumeControls();
};

void VolumePopupTest::volumeControls() {
    QFETCH(bool, video);
    PreviewWindow fixture(R"qml(
            import QtQuick
            import QtQuick.Controls.Basic
            import IPut.App
            ApplicationWindow {
                id: root
                required property PreviewPlayer player
                property alias card: card
                property alias bar: bar
                readonly property size volumeSliderSize: Qt.size(Theme.buttonHeight, Theme.previewVolumeTrackHeight)
                readonly property size volumeMuteSize: Qt.size(Theme.buttonHeight, Theme.buttonHeight)
                width: 1100
                height: 640
                color: Theme.page
                property color captureAccent: "#FF5000"
                palette.highlight: captureAccent
                Rectangle {
                    visible: bar.visible
                    color: Theme.previewBand
                    anchors.fill: bar
                }
                AudioPreviewBar {
                    id: bar
                    visible: false
                    anchors { left: parent.left; right: parent.right; bottom: parent.bottom; margins: 24 }
                    player: root.player
                }
                VideoPreviewDialog {
                    id: card
                    player: root.player
                    actionText: "Edit..."
                    actionGlyph: Theme.assets + "i-pencil.svg"
                }
            }
        )qml");
    auto *window = fixture.window();
    QVERIFY2(window, qPrintable(fixture.component.errorString()));
    const auto accent = qEnvironmentVariable("IPUT_CARD_CAPTURE_ACCENT");
    if (!accent.isEmpty())
        window->setProperty("captureAccent", QColor(accent));
    auto *card = window->property("card").value<QObject *>();
    auto *bar = window->property("bar").value<QQuickItem *>();
    QVERIFY(card && bar);
    window->show();
    window->requestActivate();
    QTRY_VERIFY(window->isActive());

    QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath(video ? u"video.mp4"_s : u"audio.wav"_s);
    QStringList args;
    if (video)
        args = {u"-f"_s, u"lavfi"_s, u"-i"_s, u"smptebars=s=320x180:r=5"_s};
    args += {u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine"_s, u"-t"_s, u"10"_s};
    if (video)
        args += {u"-c:v"_s, u"mpeg4"_s};
    args.append(path);
    QByteArray error;
    QVERIFY2(ffmpeg(args, error), error.constData());
    fixture.player.session().playFrom(u"volume"_s,
                                      {{.id = u"track"_s,
                                        .path = path,
                                        .title = video ? u"Live session"_s : u"Audio session"_s,
                                        .artist = u"The band"_s,
                                        .video = video,
                                        .playable = true}},
                                      0);
    QTRY_VERIFY(fixture.player.playing());
    if (video)
        QTRY_VERIFY(!fixture.player.session().frame().isNull());
    fixture.player.session().pause();
    fixture.player.setVolume(0.5);

    bar->setVisible(!video);
    card->setProperty("active", video);
    if (video)
        QTRY_VERIFY(card->property("opened").toBool());
    QObject *surface = video ? card->property("contentItem").value<QQuickItem *>() : bar;
    auto *trigger = surface->findChild<QQuickItem *>(u"previewVolumeTrigger"_s);
    QVERIFY(trigger && trigger->isVisible() && trigger->isEnabled());
    auto *popup = surface->findChild<QObject *>(u"previewVolumePopup"_s);
    QVERIFY(popup);
    const auto opened = [popup] { return popup->property("opened").toBool(); };
    auto *slider = popup->findChild<QQuickItem *>(u"previewVolumeSlider"_s);
    auto *mute = popup->findChild<QQuickItem *>(u"previewVolumeMute"_s);
    QVERIFY(slider && mute);

    if (video) {
        const auto *viewport = surface->findChild<iput::preview::VideoSurface *>();
        QVERIFY(viewport);
        QTRY_VERIFY(sceneRect(trigger).top() >= sceneRect(viewport).bottom());
    }
    QTest::mouseClick(window, Qt::LeftButton, {}, sceneRect(trigger).center().toPoint());
    QTRY_VERIFY(opened());
    QTRY_VERIFY(slider->hasActiveFocus());
    const auto *popupItem = popup->property("contentItem").value<QQuickItem *>()->parentItem();
    const QRectF rect = sceneRect(popupItem);
    QVERIFY(rect.bottom() < sceneRect(trigger).top());
    QCOMPARE(rect.left() + popup->property("arrowX").toReal(), sceneRect(trigger).center().x());
    const auto sliderSize = window->property("volumeSliderSize").toSizeF();
    const auto muteSize = window->property("volumeMuteSize").toSizeF();
    QCOMPARE_GE(slider->width(), sliderSize.width());
    QCOMPARE_GE(slider->height(), sliderSize.height());
    QCOMPARE_GE(mute->width(), muteSize.width());
    QCOMPARE_GE(mute->height(), muteSize.height());
    auto *accessible = QAccessible::queryAccessibleInterface(slider);
    QVERIFY(accessible);
    QCOMPARE(accessible->role(), QAccessible::Slider);
    QCOMPARE(accessible->text(QAccessible::Name), u"Volume"_s);
    QVERIFY(accessible->valueInterface());
    QCOMPARE(accessible->valueInterface()->currentValue().toDouble(), 0.5);
    auto *knob = slider->property("handle").value<QQuickItem *>();
    auto *track = slider->property("background").value<QQuickItem *>();
    QVERIFY(knob && track && !track->childItems().isEmpty());
    const auto *fill = track->childItems().constFirst();
    QCOMPARE(sceneRect(knob).center(), sceneRect(track).center());
    QCOMPARE(sceneRect(fill).top(), sceneRect(knob).center().y());
    QCOMPARE(sceneRect(fill).bottom(), sceneRect(track).bottom());

    const auto captureDir = qEnvironmentVariable("IPUT_CARD_CAPTURE_DIR");
    if (!captureDir.isEmpty()) {
        const auto path = captureDir + (video ? u"/video-volume.png"_s : u"/audio-volume.png"_s);
        const auto image = window->grabWindow();
        QCOMPARE(image.size(), window->size() * 2);
        QVERIFY(image.save(path));
    }

    QTest::keyClick(window, Qt::Key_Up);
    QTRY_COMPARE(fixture.player.volume(), 0.55);
    QTest::keyClick(window, Qt::Key_Down);
    QTRY_COMPARE(fixture.player.volume(), 0.5);
    turnWheel(window, sceneRect(slider).center(), 120);
    QTRY_COMPARE(fixture.player.volume(), 0.55);
    turnWheel(window, sceneRect(trigger).center(), 120);
    QCOMPARE(fixture.player.volume(), 0.55);

    const auto trackRect = sceneRect(track);
    const QPoint target(qRound(trackRect.center().x()),
                        qRound(trackRect.top() + trackRect.height() * 0.2));
    QTest::mousePress(window, Qt::LeftButton, {}, sceneRect(knob).center().toPoint());
    QTest::mouseMove(window, target);
    QTest::mouseRelease(window, Qt::LeftButton, {}, target);
    QTRY_COMPARE(fixture.player.volume(), 0.8);
    QCOMPARE(sceneRect(fill).top(), sceneRect(knob).center().y());

    QTest::keyClick(window, Qt::Key_Space);
    QVERIFY(!fixture.player.playing());
    QVERIFY(opened());
    QTest::keyClick(window, Qt::Key_Tab);
    QTRY_VERIFY(mute->hasActiveFocus());
    QTest::keyClick(window, Qt::Key_Space);
    QTRY_VERIFY(fixture.player.session().muted());
    QCOMPARE(fixture.player.volume(), 0.8);
    QTest::keyClick(window, Qt::Key_Space);
    QTRY_VERIFY(!fixture.player.session().muted());
    QVERIFY(!fixture.player.playing());

    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!opened());
    QTRY_VERIFY(trigger->hasActiveFocus());
    if (video)
        QVERIFY(card->property("opened").toBool());
    QTest::keyClick(window, Qt::Key_Return);
    QTRY_VERIFY(opened());
    QTest::mouseClick(window, Qt::LeftButton, {}, QPoint(8, 8));
    QTRY_VERIFY(!opened());
    QTRY_VERIFY(trigger->hasActiveFocus());
    QTest::keyClick(window, Qt::Key_Space);
    QTRY_VERIFY(opened());
    fixture.player.stop();
    QTRY_VERIFY(!opened());
}

QTEST_MAIN(VolumePopupTest)
#include "tst_volume_popup.moc"
