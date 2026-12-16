// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/framing.h"

#include <QtTest/QtTest>

using namespace iput::core;

class FramingTest : public QObject {
    Q_OBJECT

private slots:
    void cropsOnlyWideFill() {
        ProbeStream video;
        video.width = 1920;
        video.height = 1080;
        QCOMPARE(chooseFraming(video, FramingPreference::Fill), Framing::Crop);
        QCOMPARE(chooseFraming(video, FramingPreference::ShowWholePicture), Framing::Pad);
    }

    void padsNearFourThreeSquarePortraitAndUnknown() {
        ProbeStream video;
        QCOMPARE(chooseFraming(video, FramingPreference::Fill), Framing::Pad);
        video.height = 100;
        for (int width : {138, 133, 105, 100, 50}) {
            video.width = width;
            QCOMPARE(chooseFraming(video, FramingPreference::Fill), Framing::Pad);
        }
        video.width = 139;
        QCOMPARE(chooseFraming(video, FramingPreference::Fill), Framing::Crop);
    }

    void appliesAspectRatioAndRotationBeforeChoosing() {
        ProbeStream video;
        video.width = 720;
        video.height = 576;
        video.sampleAspectRatio = {64, 45};
        for (int angle : {0, 180, -180}) {
            video.rotationDegrees = angle;
            QCOMPARE(chooseFraming(video, FramingPreference::Fill), Framing::Crop);
        }
        for (int angle : {90, 270, -90, 450, 45}) {
            video.rotationDegrees = angle;
            QCOMPARE(chooseFraming(video, FramingPreference::Fill), Framing::Pad);
        }
        video.sampleAspectRatio = {0, 0};
        video.width = 1080;
        video.height = 1920;
        for (int angle : {90, 270}) {
            video.rotationDegrees = angle;
            QCOMPARE(chooseFraming(video, FramingPreference::Fill), Framing::Crop);
        }
    }
};

QTEST_APPLESS_MAIN(FramingTest)

#include "tst_framing.moc"
