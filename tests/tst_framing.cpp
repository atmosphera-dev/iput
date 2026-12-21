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

    void followsThePictureInsideBakedBars() {
        ProbeStream video;
        video.width = 640;
        video.height = 480;
        const PictureArea wide{0, 60, 640, 360};
        const PictureArea windowed{80, 60, 480, 360};
        QCOMPARE(chooseFraming(video, FramingPreference::Fill), Framing::Pad);
        QCOMPARE(chooseFraming(video, FramingPreference::Fill, wide), Framing::Crop);
        QCOMPARE(chooseFraming(video, FramingPreference::Fill, windowed), Framing::Pad);
        QCOMPARE(chooseFraming(video, FramingPreference::ShowWholePicture, wide), Framing::Pad);
        QCOMPARE(chooseFraming(video, FramingPreference::Fill, std::nullopt),
                 chooseFraming(video, FramingPreference::Fill));

        // The area is in the rotated frame: a tall coded frame showing a wide picture.
        video.width = 480;
        video.height = 640;
        video.rotationDegrees = 90;
        QCOMPARE(chooseFraming(video, FramingPreference::Fill, wide), Framing::Crop);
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
