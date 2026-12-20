// SPDX-License-Identifier: GPL-3.0-or-later
#include "ffmpeg_fixture.h"
#include "media/converter.h"
#include "media/probe.h"

#include <QFileInfo>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace iput::core;
using namespace Qt::StringLiterals;

class ConverterTest : public QObject {
    Q_OBJECT

private slots:
    void progress() {
        const auto sample = parseProgressBlock("frame= 17\r\nout_time_us=500000\r\nspeed=1.2x\r\n"
                                               "progress=continue\r\n");
        QVERIFY(sample);
        QCOMPARE(sample->frame.value_or(-1), 17);
        QCOMPARE(sample->outTimeUs.value_or(-1), 500000);
        QCOMPARE(sample->speed, u"1.2x"_s);
        QVERIFY(!sample->endOfStream);
        QCOMPARE(progressFraction(*sample, 1000).value_or(-1), 0.5);
        QCOMPARE(progressFraction(*sample, 1).value_or(-1), 0.99);
        QVERIFY(!progressFraction(*sample, 0));
        const auto end = parseProgressBlock("out_time_ms=41\nout_time_us=N/A\nprogress=end\n");
        QVERIFY(end && end->endOfStream);
        QVERIFY(!end->outTimeUs);
        QVERIFY(!parseProgressBlock("out_time_us=20\n"));
    }

    void fallback() {
        const QList<VideoEncoder> withVaapi{VideoEncoder::Vaapi, VideoEncoder::Libx264};
        const QList<VideoEncoder> withoutVaapi{VideoEncoder::Libx264};
        QCOMPARE(encoderCandidates(true), withVaapi);
        QCOMPARE(encoderCandidates(false), withoutVaapi);
        QVERIFY(!probeVaapi(u"not-a-local-node"_s));
    }

    void cancelledBeforeStart() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        std::atomic_bool cancel{true};
        ConvertOptions options;
        options.cancel = &cancel;
        const auto path = dir.filePath(u"output.m4v"_s);
        const auto result = runConversion({}, Framing::Pad, path, options);
        QVERIFY(result.cancelled && !result.ok);
        QVERIFY(!QFileInfo::exists(path));
    }

    void publishesValidatedOutput() {
        if (QStandardPaths::findExecutable(u"ffmpeg"_s).isEmpty() ||
            QStandardPaths::findExecutable(u"ffprobe"_s).isEmpty())
            QSKIP("ffmpeg and ffprobe are required for the conversion fixture");
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QByteArray error;
        const auto input = dir.filePath(u"original.mp4"_s);
        const auto dest = dir.filePath(u"copy.m4v"_s);
        QVERIFY2(iput::test::videoFixture(input, error), error.constData());
        const auto probe = runProbe(input);
        ConvertOptions options;
        options.renderNode.clear();
        int updates = 0;
        options.progress = [&updates](const EncodeProgress &) { ++updates; };
        const auto result = runConversion(probe, Framing::Pad, dest, options);
        QVERIFY2(result.ok, qPrintable(result.error ? result.error->diagnostic : QString{}));
        QVERIFY(updates > 0);
        QVERIFY(QFileInfo(dest).size() > 0);
        std::optional<MediaError> validationError;
        const auto published = probeMedia(dest, validationError, {}, u"validation"_s);
        QVERIFY2(!validationError,
                 qPrintable(validationError ? validationError->diagnostic : QString{}));
        QCOMPARE(published.inputPath, dest);
        QVERIFY(isClassicVideoDerivative(published));
        QVERIFY(!runConversion(probe, Framing::Pad, dest, options).ok);

        std::atomic_bool cancel{false};
        options.cancel = &cancel;
        options.progress = [&cancel](const EncodeProgress &) { cancel.store(true); };
        const auto cancelled = dir.filePath(u"cancelled.m4v"_s);
        const auto stopped = runConversion(probe, Framing::Pad, cancelled, options);
        QVERIFY(stopped.cancelled && !stopped.ok);
        QVERIFY(!QFileInfo::exists(cancelled));
    }
};

QTEST_GUILESS_MAIN(ConverterTest)
#include "tst_converter.moc"
