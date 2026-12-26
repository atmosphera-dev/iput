// SPDX-License-Identifier: GPL-3.0-or-later
#include "ffmpeg_fixture.h"
#include "media/frame_art.h"
#include "media/probe.h"
#include "media/tag_writer.h"

#include <QFile>
#include <QProcess>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace iput::core;
using namespace Qt::StringLiterals;

namespace {

// Offers the samples one by one, as cover art extraction does.
std::optional<FrameSample> retained(const QList<FrameSample> &samples) {
    std::optional<FrameSample> best;
    for (const auto &sample : samples)
        retainFrame(best, sample);
    return best;
}

} // namespace

class FrameArtTest : public QObject {
    Q_OBJECT

private slots:
    void cancellationDiscardsEarlierSample() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        ProbeResult source{.inputPath = dir.filePath(u"source.mp4"_s), .durationMs = 1000};
        source.streams.append({.index = 0, .type = StreamType::Video});
        const auto sample = u"printf '\\377\\330\\377\\377\\331' > \"$1\"; "
                            u"printf 'lavfi.signalstats.YLOW=10\\nlavfi.signalstats.YAVG=18\\n"
                            u"lavfi.signalstats.YHIGH=20\\n'"_s;
        for (const bool cancelSecond : {false, true}) {
            std::atomic_bool cancel{false};
            int launches = 0;
            bool startedSecond = false;
            const ProcessRunner runner(
                [&](QProcess &child, const QString &tool, const QStringList &args) {
                    QCOMPARE(tool, u"ffmpeg"_s);
                    ++launches;
                    if (launches == 2 && cancelSecond)
                        connect(&child, &QProcess::readyReadStandardOutput, &child, [&] {
                            startedSecond = true;
                            cancel.store(true);
                        });
                    const auto command = launches == 1 ? sample
                                         : launches == 2 && cancelSecond
                                             ? u"echo started; exec /usr/bin/sleep 60"_s
                                             : u"exit 1"_s;
                    child.start(u"/bin/sh"_s, {u"-c"_s, command, u"ffmpeg-fixture"_s, args.last()});
                });
            std::optional<MediaError> error;
            const auto frame = readFrameArt(source, dir.path(), {&cancel, &runner}, error);
            if (cancelSecond) {
                QVERIFY(startedSecond);
                QCOMPARE(launches, 2);
                QVERIFY(!frame);
                QVERIFY(error);
                QCOMPARE(error->kind, MediaFailure::Cancelled);
            } else {
                QVERIFY(frame);
                QVERIFY(!error);
                QCOMPARE(frame->stats.average, 18.0);
            }
        }
    }

    void extractsOnlyTheBestCandidate() {
        const QTemporaryDir dir;
        ProbeResult source{.inputPath = dir.filePath(u"source.mp4"_s), .durationMs = 1000};
        source.streams.append({.index = 0, .type = StreamType::Video});
        int count = 0;
        const ProcessRunner runner([&](QProcess &child, const auto &, const auto &args) {
            ++count;
            const auto average = count == 2 ? u"70"_s : u"18"_s;
            const auto body = u"printf '\\377\\330\\377%s\\377\\331' \"$2\" > \"$1\"; "
                              u"printf 'lavfi.signalstats.YLOW=10\\nlavfi.signalstats.YAVG=%s\\n"
                              u"lavfi.signalstats.YHIGH=100\\n' \"$3\""_s;
            child.start(u"/bin/sh"_s, {u"-c"_s, body, u"fixture"_s, args.last(),
                                       QString::number(count), average});
        });
        std::optional<MediaError> error;
        const auto best = readFrameArt(source, dir.path(), {nullptr, &runner}, error);
        QVERIFY(best && !error);
        QCOMPARE(count, 6);
        QCOMPARE(best->stats.average, 70.0);
        QCOMPARE(best->jpeg.at(3), '2');
    }

    void goodFirstQuarterFrameEndsSampling() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        ProbeResult source{.inputPath = dir.filePath(u"source.mp4"_s), .durationMs = 1000};
        source.streams.append({.index = 0, .type = StreamType::Video});
        int count = 0;
        // Every later sample would rank higher.
        const ProcessRunner runner([&](QProcess &child, const auto &, const auto &args) {
            ++count;
            const auto body = u"printf '\\377\\330\\377\\377\\331' > \"$1\"; "
                              u"printf 'lavfi.signalstats.YLOW=10\\nlavfi.signalstats.YAVG=%s\\n"
                              u"lavfi.signalstats.YHIGH=%s\\n' \"$2\" \"$3\""_s;
            child.start(u"/bin/sh"_s,
                        {u"-c"_s, body, u"fixture"_s, args.last(), count == 1 ? u"25"_s : u"90"_s,
                         count == 1 ? u"30"_s : u"100"_s});
        });
        std::optional<MediaError> error;
        const auto frame = readFrameArt(source, dir.path(), {nullptr, &runner}, error);
        QVERIFY(frame && !error);
        QCOMPARE(count, 1);
        QCOMPARE(frame->stats.average, 25.0);
    }

    void missingFfmpegIsMissingTool() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = qgetenv("PATH");
        const auto restore = qScopeGuard([&] { qputenv("PATH", path); });
        QVERIFY(qputenv("PATH", QFile::encodeName(dir.path())));
        ProbeResult source{.inputPath = dir.filePath(u"source.mp4"_s), .durationMs = 1000};
        source.streams.append({.index = 0, .type = StreamType::Video});
        std::optional<MediaError> error;
        QVERIFY(!readFrameArt(source, dir.path(), {}, error));
        QVERIFY(error);
        QCOMPARE(error->kind, MediaFailure::MissingTool);
    }

    void args() {
        const auto args = buildFrameExtractArgs(u"/source file.mp4"_s, 3, 12.5, u"/work/art.jpg"_s);
        QVERIFY(!args.isEmpty());
        QCOMPARE(args.value(args.indexOf(u"-ss"_s) + 1), u"12.500"_s);
        QCOMPARE(args.value(args.indexOf(u"-i"_s) + 1), u"/source file.mp4"_s);
        QCOMPARE(args.value(args.indexOf(u"-map"_s) + 1), u"0:3"_s);
        const auto filter = args.value(args.indexOf(u"-vf"_s) + 1);
        QVERIFY(filter.contains(u"thumbnail=24,crop"_s));
        QVERIFY(filter.contains(u"signalstats,metadata=mode=print:file=-"_s));
        QVERIFY(buildFrameExtractArgs(u"http://example/file"_s, 0, 0, u"/a.jpg"_s).isEmpty());
        QVERIFY(buildSignalStatsArgs(u"relative.jpg"_s).isEmpty());
        QVERIFY(buildSignalStatsArgs(u"/frame.jpg"_s).contains(u"-vf"_s));
    }

    void parseStats() {
        const auto stats = parseSignalStats("frame:0 pts:0\nlavfi.signalstats.YLOW=10\n"
                                            "lavfi.signalstats.YAVG=25.5\n"
                                            "lavfi.signalstats.YHIGH=30\n");
        QVERIFY(stats);
        QCOMPARE(stats->average, 25.5);
        QCOMPARE(stats->high - stats->low, 20.0);
        QVERIFY(passesFrameThresholds(*stats));
        QVERIFY(!parseSignalStats("lavfi.signalstats.YAVG=99\n"));
        QVERIFY(!parseSignalStats("frame:0\nlavfi.signalstats.YLOW=10\nframe:1\n"
                                  "lavfi.signalstats.YAVG=25\nlavfi.signalstats.YHIGH=30\n"));
    }

    void pick() {
        const QList<FrameSample> samples{{{24, 0, 200}, "dark"},  {{60, 52, 70}, "flat"},
                                         {{25, 10, 30}, "first"}, {{32, 20, 40}, "winner"},
                                         {{32, 19, 39}, "tie"},   {{90, 0, 100}, {}}};
        QVERIFY(!passesFrameThresholds(samples[0].stats));
        QVERIFY(!passesFrameThresholds(samples[1].stats));
        const auto best = retained(samples);
        QVERIFY(best);
        QCOMPARE(best->jpeg, QByteArray("winner"));
        const auto dim = retained(samples.first(2));
        QVERIFY(dim);
        QCOMPARE(dim->jpeg, QByteArray("dark"));
        QVERIFY(!retained({}));
        const auto tied = retained({{{32, 20, 40}, "first"}, {{32, 20, 40}, "second"}});
        QVERIFY(tied);
        QCOMPARE(tied->jpeg, QByteArray("first"));
        QVERIFY(!retained({{{90, 0, 100}, {}}}));
        QVERIFY(!retained({{{90, 100, 0}, "invalid stats"}}));
    }

    void extractFromOriginal() {
        if (QStandardPaths::findExecutable(u"ffmpeg"_s).isEmpty() ||
            QStandardPaths::findExecutable(u"ffprobe"_s).isEmpty())
            QSKIP("ffmpeg and ffprobe are required for frame extraction");
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QByteArray error;
        const auto source = dir.filePath(u"clip.mp4"_s);
        QVERIFY2(iput::test::videoFixture(source, error), error.constData());
        const auto frame = extractFrameArt(runProbe(source), dir.path());
        QVERIFY(frame);
        QCOMPARE(coverFormat(frame->jpeg), CoverFormat::Jpeg);
        QVERIFY(passesFrameThresholds(frame->stats));
    }
};

QTEST_GUILESS_MAIN(FrameArtTest)
#include "tst_frame_art.moc"
