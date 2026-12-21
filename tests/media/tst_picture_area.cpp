// SPDX-License-Identifier: GPL-3.0-or-later
#include "ffmpeg_fixture.h"
#include "media/converter.h"
#include "media/framing.h"
#include "media/picture_area.h"
#include "media/primary_stream.h"
#include "media/probe.h"
#include "media/probe_cache.h"

#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace iput::core;
using namespace Qt::StringLiterals;

namespace {

constexpr int fixtureSeconds = 12;

bool haveTools() {
    return !QStandardPaths::findExecutable(u"ffmpeg"_s).isEmpty() &&
           !QStandardPaths::findExecutable(u"ffprobe"_s).isEmpty();
}

// A 10 fps fixture with silent audio; graph must end in [v].
bool lavfiVideo(const QString &path, const QString &graph, QByteArray &error) {
    return iput::test::ffmpeg({u"-f"_s,
                               u"lavfi"_s,
                               u"-i"_s,
                               u"anullsrc=r=44100:cl=stereo"_s,
                               u"-filter_complex"_s,
                               graph,
                               u"-map"_s,
                               u"[v]"_s,
                               u"-map"_s,
                               u"0:a"_s,
                               u"-t"_s,
                               QString::number(fixtureSeconds),
                               u"-c:v"_s,
                               u"libx264"_s,
                               u"-preset"_s,
                               u"ultrafast"_s,
                               u"-g"_s,
                               u"10"_s,
                               u"-pix_fmt"_s,
                               u"yuv420p"_s,
                               u"-c:a"_s,
                               u"aac"_s,
                               u"-f"_s,
                               u"mp4"_s,
                               path},
                              error);
}

// enable= expression covering sampled windows, with a margin around each.
QString during(const QList<int> &indexes) {
    const auto samples = pictureSamples(fixtureSeconds * 1000);
    QStringList ranges;
    for (const int index : indexes) {
        const auto &sample = samples.at(index);
        ranges.append(u"between(t,%1,%2)"_s.arg(sample.startSeconds - 0.3, 0, 'f', 2)
                          .arg(sample.startSeconds + sample.lengthSeconds + 0.3, 0, 'f', 2));
    }
    return ranges.join(u'+');
}

std::optional<CropBounds> box(int x1, int y1, int x2, int y2) {
    return CropBounds{x1, y1, x2, y2};
}

QList<std::optional<CropBounds>> everySample(const std::optional<CropBounds> &bounds) {
    return QList<std::optional<CropBounds>>(pictureSampleCount, bounds);
}

} // namespace

namespace QTest {
template <> char *toString(const PictureArea &area) {
    return qstrdup(qPrintable(pictureCropFilter(area)));
}
template <> char *toString(const std::optional<PictureArea> &area) {
    return area ? toString(*area) : qstrdup("no crop");
}
} // namespace QTest

class PictureAreaTest : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;

    std::optional<PictureArea> detect(const QString &name, const QString &graph) {
        QByteArray error;
        const auto path = m_dir.filePath(name);
        if (!lavfiVideo(path, graph, error)) {
            qWarning("fixture failed: %s", error.constData());
            return PictureArea{-1, -1, -1, -1};
        }
        std::optional<MediaError> failure;
        const auto area = detectPictureArea(runProbe(path), {}, &failure);
        if (failure)
            qWarning("detection failed: %s", qPrintable(failure->diagnostic));
        return failure ? PictureArea{-2, -2, -2, -2} : area;
    }

    // Converts like staging does, then measures the iPod copy itself.
    std::optional<PictureArea> convertAndMeasure(const QString &name, FramingPreference preference,
                                                 Framing expected) {
        const auto source = runProbe(m_dir.filePath(name));
        const auto video = selectPrimaryStream(source, StreamType::Video);
        if (!video)
            return PictureArea{-3, -3, -3, -3};
        ConvertOptions options;
        options.renderNode.clear();
        options.picture = detectPictureArea(source, {});
        const auto framing = chooseFraming(*video, preference, options.picture);
        if (framing != expected)
            return PictureArea{-4, -4, -4, -4};
        const auto output = m_dir.filePath(
            name + (preference == FramingPreference::Fill ? u".fill.m4v"_s : u".whole.m4v"_s));
        const auto result = runConversion(source, framing, output, options);
        if (!result.ok) {
            qWarning("conversion failed: %s",
                     qPrintable(result.error ? result.error->diagnostic : QString()));
            return PictureArea{-5, -5, -5, -5};
        }
        const auto converted = runProbe(output);
        const auto out = selectPrimaryStream(converted, StreamType::Video);
        if (!out || out->width != 640 || out->height != 480)
            return PictureArea{-6, -6, -6, -6};
        return detectPictureArea(converted, {});
    }

private slots:
    void initTestCase() { QVERIFY(m_dir.isValid()); }

    void samplesSkipTheEdgesOfTheVideo() {
        const auto samples = pictureSamples(100000);
        QCOMPARE(samples.size(), pictureSampleCount);
        QCOMPARE(samples.first().startSeconds, 5.0);
        QCOMPARE(samples.last().startSeconds + samples.last().lengthSeconds, 95.0);
        for (const auto &sample : samples)
            QCOMPARE(sample.lengthSeconds, 1.0);
        QVERIFY(pictureSamples(0).isEmpty());
    }

    void setsTheBlackLimitExplicitly() {
        const auto args = buildCropDetectArgs(u"/music/clip.mp4"_s, 0, {2, 1});
        QVERIFY(args.contains(u"cropdetect=limit=0.09:round=2:reset=0,"
                              u"metadata=mode=print:file=-"_s));
        QVERIFY(buildCropDetectArgs(u"relative.mp4"_s, 0, {2, 1}).isEmpty());
    }

    void parsesTheLastCompleteBox() {
        const QByteArray text = "frame:0 pts:0 pts_time:0\n"
                                "frame:1 pts:1 pts_time:0.1\n"
                                "lavfi.cropdetect.x1=10\nlavfi.cropdetect.x2=600\n"
                                "lavfi.cropdetect.y1=60\nlavfi.cropdetect.y2=419\n"
                                "frame:2 pts:2 pts_time:0.2\n"
                                "lavfi.cropdetect.x1=0\nlavfi.cropdetect.x2=639\n"
                                "lavfi.cropdetect.y1=60\nlavfi.cropdetect.y2=419\n"
                                "lavfi.cropdetect.w=640\n";
        QVERIFY(parseCropDetect(text) == box(0, 60, 639, 419));
        QVERIFY(!parseCropDetect("frame:0 pts:0\n"));
    }

    void agreesOnTheUnionOrGivesNoCrop() {
        const QSize frame(640, 480);
        const auto letterbox = box(0, 60, 639, 419);
        const PictureArea wide{0, 60, 640, 360};
        QCOMPARE(agreedPictureArea(everySample(letterbox), frame), wide);

        // Dark picture at an edge in a minority of samples: still the union, never smaller.
        const auto darkRight = box(0, 60, 450, 419);
        QCOMPARE(agreedPictureArea(
                     {letterbox, darkRight, letterbox, letterbox, darkRight, letterbox}, frame),
                 wide);
        // Fully dark windows carry no information.
        QCOMPARE(
            agreedPictureArea(
                {letterbox, std::nullopt, letterbox, letterbox, std::nullopt, letterbox}, frame),
            wide);

        // Disagreement: bars that change halfway, or a dark edge in most samples.
        const auto thin = box(0, 20, 639, 459);
        QCOMPARE(agreedPictureArea({letterbox, letterbox, letterbox, thin, thin, thin}, frame),
                 std::nullopt);
        QCOMPARE(agreedPictureArea(
                     {darkRight, darkRight, darkRight, darkRight, letterbox, letterbox}, frame),
                 std::nullopt);
        // Too few informative samples.
        QCOMPARE(agreedPictureArea(
                     {letterbox, letterbox, std::nullopt, std::nullopt, std::nullopt, std::nullopt},
                     frame),
                 std::nullopt);
    }

    void ignoresInsignificantBars() {
        const QSize frame(640, 480);
        // 1% slivers: not worth a crop.
        QCOMPARE(agreedPictureArea(everySample(box(6, 4, 633, 475)), frame), std::nullopt);
        // A 2% edge is kept while slivers elsewhere are left alone.
        QCOMPARE(agreedPictureArea(everySample(box(14, 4, 639, 475)), frame),
                 PictureArea({14, 0, 626, 480}));
        // Odd bounds round inward onto the picture.
        QCOMPARE(agreedPictureArea(everySample(box(81, 61, 558, 418)), frame),
                 PictureArea({82, 62, 476, 356}));
        // Almost everything cut is not a picture inside bars.
        QCOMPARE(agreedPictureArea(everySample(box(300, 200, 340, 280)), frame), std::nullopt);
    }

    void cachesOneResultPerSourceContent() {
        const auto db = m_dir.filePath(u"cache/probe-cache.db"_s);
        const QByteArray hash(32, 'a');
        int runs = 0;
        const auto detected = [&] {
            ++runs;
            return PictureDetection{true, PictureArea{0, 60, 640, 360}};
        };
        QCOMPARE(cachedPictureArea(db, hash, u"ffmpeg 9"_s, detected),
                 PictureArea({0, 60, 640, 360}));
        QCOMPARE(cachedPictureArea(db, hash, u"ffmpeg 9"_s, detected),
                 PictureArea({0, 60, 640, 360}));
        QCOMPARE(runs, 1);

        const QByteArray plain(32, 'b');
        const auto none = [&] {
            ++runs;
            return PictureDetection{true, std::nullopt};
        };
        QCOMPARE(cachedPictureArea(db, plain, u"ffmpeg 9"_s, none), std::nullopt);
        QCOMPARE(cachedPictureArea(db, plain, u"ffmpeg 9"_s, none), std::nullopt);
        QCOMPARE(runs, 2);

        const QByteArray failing(32, 'c');
        const auto failed = [&] {
            ++runs;
            return PictureDetection{false, std::nullopt};
        };
        cachedPictureArea(db, failing, u"ffmpeg 9"_s, failed);
        cachedPictureArea(db, failing, u"ffmpeg 9"_s, failed);
        QCOMPARE(runs, 4);
    }

    void cropsBarsOnAllSidesOutOfTheIpodCopy() {
        if (!haveTools())
            QSKIP("ffmpeg and ffprobe are required for the fixtures");
        QCOMPARE(detect(u"boxed.mp4"_s, u"testsrc=size=480x360:rate=10,pad=640:480:80:60:black,"
                                        u"format=yuv420p[v]"_s),
                 PictureArea({80, 60, 480, 360}));
        QCOMPARE(convertAndMeasure(u"boxed.mp4"_s, FramingPreference::Fill, Framing::Pad),
                 std::nullopt);
    }

    void cropsASourceLetterboxForFillAndWhole() {
        if (!haveTools())
            QSKIP("ffmpeg and ffprobe are required for the fixtures");
        QCOMPARE(detect(u"letterbox.mp4"_s, u"testsrc=size=640x360:rate=10,pad=640:480:0:60:black,"
                                            u"format=yuv420p[v]"_s),
                 PictureArea({0, 60, 640, 360}));
        QCOMPARE(convertAndMeasure(u"letterbox.mp4"_s, FramingPreference::Fill, Framing::Crop),
                 std::nullopt);
        // Whole picture: only the pad the aspect ratio needs, same as a 16:9 source.
        QCOMPARE(convertAndMeasure(u"letterbox.mp4"_s, FramingPreference::ShowWholePicture,
                                   Framing::Pad),
                 PictureArea({0, 60, 640, 360}));
    }

    void keepsThePadIputAddsForWholeOnly() {
        if (!haveTools())
            QSKIP("ffmpeg and ffprobe are required for the fixtures");
        QCOMPARE(detect(u"wide.mp4"_s, u"testsrc=size=640x360:rate=10,format=yuv420p[v]"_s),
                 std::nullopt);
        QCOMPARE(
            convertAndMeasure(u"wide.mp4"_s, FramingPreference::ShowWholePicture, Framing::Pad),
            PictureArea({0, 60, 640, 360}));
        QCOMPARE(convertAndMeasure(u"wide.mp4"_s, FramingPreference::Fill, Framing::Crop),
                 std::nullopt);
    }

    void neverCropsAFullFrameFade() {
        if (!haveTools())
            QSKIP("ffmpeg and ffprobe are required for the fixtures");
        QCOMPARE(detect(u"fade.mp4"_s, u"testsrc=size=640x480:rate=10,fade=t=out:st=3:d=8,"
                                       u"format=yuv420p[v]"_s),
                 std::nullopt);
    }

    void givesNoCropWhenSamplesDisagree() {
        if (!haveTools())
            QSKIP("ffmpeg and ffprobe are required for the fixtures");
        // Tall bars in the first half, thin bars in the second.
        QCOMPARE(detect(u"changing.mp4"_s,
                        u"testsrc=size=640x480:rate=10,"
                        u"drawbox=x=0:y=0:w=iw:h=20:color=black:t=fill,"
                        u"drawbox=x=0:y=ih-20:w=iw:h=20:color=black:t=fill,"
                        u"drawbox=x=0:y=0:w=iw:h=60:color=black:t=fill:enable='lt(t,6)',"
                        u"drawbox=x=0:y=ih-60:w=iw:h=60:color=black:t=fill:enable='lt(t,6)',"
                        u"format=yuv420p[v]"_s),
                 std::nullopt);
    }

    // A letterboxed stage video: the right 30% of the picture is a nearly black stage, just
    // above the black limit in most samples and pure black in two; one sample has a light at
    // the picture's right edge. The result is the true picture, never one cut at the stage.
    void keepsADarkStageNextToTheBar() {
        if (!haveTools())
            QSKIP("ffmpeg and ffprobe are required for the fixtures");
        const auto graph =
            u"testsrc=size=448x360:rate=10[lit];"
            u"color=c=0x101010:size=192x360:rate=10,"
            u"drawbox=x=0:y=0:w=iw:h=ih:color=black:t=fill:enable='%1',"
            u"drawbox=x=iw-16:y=150:w=16:h=40:color=white:t=fill:enable='%2'[stage];"
            u"[lit][stage]hstack=inputs=2,pad=640:480:0:60:black,format=yuv420p[v]"_s.arg(
                during({1, 4}), during({0}));
        QCOMPARE(detect(u"stage.mp4"_s, graph), PictureArea({0, 60, 640, 360}));
    }
};

QTEST_GUILESS_MAIN(PictureAreaTest)
#include "tst_picture_area.moc"
