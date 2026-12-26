// SPDX-License-Identifier: GPL-3.0-or-later
#include "cadence_fixture.h"
#include "media/process_runner.h"
#include "media/converter.h"
#include "media/frame_art.h"
#include "media/framing.h"
#include "media/probe.h"
#include "media/primary_stream.h"

#include <QFile>
#include <QScopeGuard>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

#include <cerrno>
#include <csignal>
#include <future>

using namespace iput::core;
using namespace Qt::StringLiterals;

namespace {
ProcessRunner shellStub(const QString &script) {
    return ProcessRunner([script](QProcess &child, const QString &, const QStringList &) {
        child.start(u"/usr/bin/bash"_s, {u"-c"_s, script}, QIODevice::ReadOnly);
    });
}

QByteArray wholePackets(const QString &file, bool *ok) {
    QProcess probe;
    probe.start(u"ffprobe"_s, {u"-v"_s, u"error"_s, u"-select_streams"_s, u"0"_s,
                               u"-show_packets"_s, u"-show_entries"_s, u"packet=pts,dts,duration"_s,
                               u"-of"_s, u"compact=p=1:nk=0"_s, file});
    *ok = probe.waitForFinished(120000) && probe.exitStatus() == QProcess::NormalExit &&
          probe.exitCode() == 0;
    return probe.readAllStandardOutput();
}
} // namespace

class ProcessRunnerTest : public QObject {
    Q_OBJECT
private slots:
    void versionCancellationStopsLookupAndMutexWait() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto tool = dir.filePath(u"version-tool"_s);
        const auto started = dir.filePath(u"started"_s);
        const auto release = dir.filePath(u"release"_s);
        QFile exe(tool);
        QVERIFY(exe.open(QIODevice::WriteOnly));
        const auto script = QStringLiteral("#!/usr/bin/bash\n: > '%1'\n"
                                           "while [[ ! -e '%2' ]]; do sleep 0.02; done\n"
                                           "echo version\n")
                                .arg(started, release)
                                .toUtf8();
        QCOMPARE(exe.write(script), script.size());
        exe.close();
        QVERIFY(exe.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        std::atomic_bool cancelRunning{false}, cancelWaiting{false};
        auto running =
            std::async(std::launch::async, [&] { return mediaToolVersion(tool, &cancelRunning); });
        std::future<QString> waiting;
        const auto unblock = qScopeGuard([&] {
            QFile flag(release);
            flag.open(QIODevice::WriteOnly);
        });
        QTRY_VERIFY(QFile::exists(started));
        waiting =
            std::async(std::launch::async, [&] { return mediaToolVersion(tool, &cancelWaiting); });
        cancelWaiting = true;
        const auto ready = [](auto &result) {
            return result.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready;
        };
        QTRY_VERIFY_WITH_TIMEOUT(ready(waiting), 1500);
        QVERIFY(waiting.get().isEmpty());
        QVERIFY(!ready(running));
        cancelRunning = true;
        QTRY_VERIFY_WITH_TIMEOUT(ready(running), 1500);
        QVERIFY(running.get().isEmpty());
    }

    void outputModes() {
        QByteArray seen;
        ProcessRequest request{
            .tool = u"media-stub"_s, .step = u"metadata"_s, .file = u"movie.mp4"_s};
        request.out = ProcessOutput::lines([&](const QByteArray &line) {
            seen += line + '|';
            return ProcessStatus::Ok;
        });
        request.err.limit = 4;
        const auto result = shellStub(u"printf 'a\\nb\\nc'; printf 123456 >&2"_s).run(request);
        QVERIFY(result.ok());
        QCOMPARE(seen, QByteArray("a|b|c|"));
        QVERIFY(result.out.isEmpty());
        QCOMPARE(result.err, QByteArray("3456"));
        request.out = ProcessOutput::collect(3);
        QCOMPARE(shellStub(u"printf abc"_s).run(request).out, QByteArray("abc"));
        request.out = ProcessOutput::collect();
        const auto flood = shellStub(u"exec head -c 17000000 /dev/zero"_s).run(request);
        QCOMPARE(flood.status, ProcessStatus::OutputTooLarge);
        QVERIFY(flood.diagnostic(request).contains(
            u"media-stub metadata for movie.mp4: OutputTooLarge"_s));
    }

    void boundsSingleLineOnBothChannels() {
        int accepted = 0;
        const auto lines = ProcessOutput::lines([&](const QByteArray &) {
            ++accepted;
            return ProcessStatus::Ok;
        });
        ProcessRequest request{.tool = u"media-stub"_s, .out = lines, .err = lines};
        for (const auto &command :
             {u"exec head -c 104857600 /dev/zero"_s, u"exec head -c 104857600 /dev/zero >&2"_s}) {
            const auto result = shellStub(command).run(request);
            QCOMPARE(result.status, ProcessStatus::OutputTooLarge);
            QVERIFY(result.out.isEmpty() && result.err.isEmpty());
        }
        QCOMPARE(accepted, 0);
        const auto exact = u"head -c %1 /dev/zero; printf '\\n'"_s.arg(ProcessOutput::maxLineBytes);
        QVERIFY(shellStub(exact).run(request).ok());
        QCOMPARE(accepted, 1);
    }

    void reportsTypedCadenceOverflow_data() {
        QTest::addColumn<bool>("frames");
        QTest::newRow("packets") << false;
        QTest::newRow("frames") << true;
    }

    void reportsTypedCadenceOverflow() {
        QFETCH(bool, frames);
        const QTemporaryDir dir;
        QFile input(dir.filePath(u"source.mkv"_s));
        QVERIFY(input.open(QIODevice::WriteOnly));
        input.close();
        const QString metadata =
            uR"({"format":{"format_name":"matroska","duration":"3"},"streams":[{"index":0,"codec_type":"video","codec_name":"h264","width":320,"height":240,"time_base":"1/1000"}]})"_s;
        const ProcessRunner runner([&](QProcess &child, const QString &, const QStringList &args) {
            QString script;
            if (args.contains(u"-show_packets"_s))
                script =
                    frames ? u"printf 'packet\\npacket\\n'"_s
                           : uR"(exec awk 'BEGIN {for(i=0;i<500001;i++) print "packet|pts="i}')"_s;
            else if (args.contains(u"-show_frames"_s))
                script =
                    uR"(exec awk 'BEGIN {for(i=0;i<500001;i++) print "frame|best_effort_timestamp="i}')"_s;
            else
                script = u"printf '%s' \"$1\""_s;
            child.start(u"/usr/bin/bash"_s, {u"-c"_s, script, u"fixture"_s, metadata});
        });
        std::optional<MediaError> error;
        probeMedia(input.fileName(), error, {nullptr, &runner});
        QVERIFY(error);
        QCOMPARE(error->kind, MediaFailure::OutputInvalid);
        QVERIFY(error->diagnostic.contains(frames ? u"frames"_s : u"packets"_s));
        QVERIFY(error->diagnostic.contains(u"OutputTooLarge"_s));
    }

    void diagnostics() {
        const ProcessRequest request{.tool = u"missing-iput-test-executable"_s,
                                     .step = u"metadata"_s,
                                     .file = u"corrupt.mp3"_s,
                                     .idleMs = 100};
        QCOMPARE(ProcessRunner{}.run(request).status, ProcessStatus::MissingExecutable);
        const ProcessRunner cannotStart([](QProcess &child, const QString &, const QStringList &) {
            child.start(u"/not/an/iput/test/executable"_s, {});
        });
        QCOMPARE(cannotStart.run(request).status, ProcessStatus::StartFailed);
        QCOMPARE(shellStub(u"exec sleep 60"_s).run(request).status, ProcessStatus::IdleTimeout);
        const auto failed = shellStub(u"printf 'Invalid data' >&2; exit 7"_s).run(request);
        QCOMPARE(failed.status, ProcessStatus::ExitFailure);
        QCOMPARE(failed.exitCode, 7);
        QVERIFY(failed.diagnostic(request).contains(
            u"metadata for corrupt.mp3: ExitFailure: Invalid data"_s));
    }

    void cancelsAndReaps() {
        std::atomic_bool cancel{false};
        qint64 pid = 0;
        const ProcessRunner runner([&](QProcess &child, const QString &, const QStringList &) {
            connect(&child, &QProcess::readyReadStandardOutput, &child, [&] {
                pid = child.processId();
                cancel.store(true);
            });
            child.start(u"/usr/bin/bash"_s,
                        {u"-c"_s, u"trap '' TERM; printf 'ready\\n'; exec sleep 60"_s});
        });
        const auto result = runner.run({.tool = u"media-stub"_s, .graceMs = 0, .cancel = &cancel});
        QCOMPARE(result.status, ProcessStatus::Cancelled);
        QVERIFY(pid > 0);
        errno = 0;
        QCOMPARE(::kill(pid_t(pid), 0), -1);
        QCOMPARE(errno, ESRCH);
    }

    void cadenceParity_data() {
        QTest::addColumn<bool>("large");
        QTest::newRow("mixed-50fps") << false;
        QTest::newRow("over-16-MiB") << true;
    }

    void cancelsEachMediaPhase_data() {
        QTest::addColumn<QString>("phase");
        for (const auto *name : {"metadata", "packets", "frames", "art", "encode", "validation"})
            QTest::newRow(name) << QString::fromLatin1(name);
    }

    void cancelsEachMediaPhase() {
        QFETCH(QString, phase);
        const QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto file = temp.filePath(u"source.mp4"_s);
        QFile fixture(file);
        QVERIFY(fixture.open(QIODevice::WriteOnly));
        fixture.close();
        const QByteArray metadata =
            R"({"format":{"format_name":"mov,mp4","duration":"3"},"streams":[{"index":0,"codec_type":"video","codec_name":"h264","width":320,"height":240,"time_base":"1/1000"},{"index":1,"codec_type":"audio","codec_name":"aac"}]})";
        std::atomic_bool cancel{false};
        qint64 pid = 0;
        QStringList steps;
        const ProcessRunner script(
            [&](QProcess &child, const QString &tool, const QStringList &args) {
                QString step = u"metadata"_s;
                if (tool == u"ffmpeg"_s)
                    step = phase == u"art"_s ? phase : u"encode"_s;
                else if (args.contains(u"-show_packets"_s))
                    step = u"packets"_s;
                else if (args.contains(u"-show_frames"_s))
                    step = u"frames"_s;
                else if (phase == u"validation"_s)
                    step = phase;
                steps.append(step);
                const auto start = [&](const QString &body, const QString &data = {}) {
                    child.start(u"/usr/bin/bash"_s, {u"-c"_s, body, u"mock"_s, data},
                                QIODevice::ReadOnly);
                };
                if (step == phase) {
                    connect(&child, &QProcess::readyReadStandardOutput, &child, [&] {
                        pid = child.processId();
                        cancel.store(true);
                    });
                    start(u"printf 'started\\n'; exec sleep 60"_s);
                } else if (step == u"encode"_s) {
                    start(u"printf fixture > \"$1\""_s, args.last());
                } else if (step == u"metadata"_s) {
                    start(u"printf '%s' \"$1\""_s, QString::fromLatin1(metadata));
                } else {
                    start(u"printf 'packet\\npacket\\n'"_s);
                }
            });
        auto input = parseProbeJson(metadata);
        input.inputPath = file;
        input.durationMs = 3000;
        input.streams[0].maxFrameRate = {25, 1};
        QString error;
        if (phase == u"art"_s) {
            QVERIFY(!extractFrameArt(input, temp.path(), {&cancel, &script}, &error));
        } else if (phase == u"encode"_s || phase == u"validation"_s) {
            const auto output = temp.filePath(u"out.m4v"_s);
            const auto result = runConversionWithEncoder(
                input, chooseFraming(input.streams[0], FramingPreference::Fill), output,
                VideoEncoder::Libx264, {.renderNode = {}, .cancel = &cancel, .runner = &script});
            QVERIFY2(result.cancelled,
                     qPrintable(result.error ? result.error->diagnostic : QString{}));
            QVERIFY(!QFile::exists(output));
        } else {
            runProbe(file, &error, {&cancel, &script});
        }
        QVERIFY2(cancel.load(), qPrintable(error));
        QVERIFY(!steps.isEmpty());
        QCOMPARE(steps.last(), phase);
        QVERIFY(pid > 0);
        errno = 0;
        QCOMPARE(::kill(pid_t(pid), 0), -1);
        QCOMPARE(errno, ESRCH);
        QCOMPARE(
            QDir(temp.path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot),
            QStringList{u"source.mp4"_s});
    }

    void cadenceParity() {
        QFETCH(bool, large);
        const QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto path = temp.filePath(u"cadence.mp4"_s);
        // Report work while generating the fixture, so slow encoding is not mistaken for idling.
        QStringList args{u"-nostdin"_s, u"-v"_s, u"error"_s, u"-progress"_s,
                         u"pipe:1"_s,   u"-f"_s, u"lavfi"_s};
        if (large)
            args += {u"-i"_s, u"color=s=16x16:r=1000"_s, u"-frames:v"_s, u"420000"_s};
        else
            args += {u"-i"_s,
                     u"color=s=64x64:r=50:d=2"_s,
                     u"-f"_s,
                     u"lavfi"_s,
                     u"-i"_s,
                     u"color=s=64x64:r=25:d=120"_s,
                     u"-filter_complex"_s,
                     u"[0:v][1:v]concat=n=2:v=1:a=0"_s,
                     u"-fps_mode"_s,
                     u"vfr"_s};
        args +=
            {u"-c:v"_s,    u"libx264"_s, u"-preset"_s, u"ultrafast"_s, u"-video_track_timescale"_s,
             u"1000000"_s, path};
        const ProcessRequest generate{
            .tool = u"ffmpeg"_s, .file = path, .args = args, .idleMs = 120000};
        const auto made = ProcessRunner{}.run(generate);
        QVERIFY2(made.ok(), qPrintable(made.diagnostic(generate)));
        bool ok;
        const auto packets = wholePackets(path, &ok);
        QVERIFY(ok);
        QVERIFY(packets.size() > (large ? 16 * 1024 * 1024 : 64 * 1024));
        const auto expected = iput::test::packetRate(packets, {1, 1000000});
        QCOMPARE(expected.numerator, large ? 1000 : 50);
        QCOMPARE(expected.denominator, 1);
        QString error;
        const auto video = selectPrimaryStream(runProbe(path, &error), StreamType::Video);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QVERIFY(video);
        QCOMPARE(video->maxFrameRate.numerator, expected.numerator);
        QCOMPARE(video->maxFrameRate.denominator, expected.denominator);
        qInfo() << "packet bytes" << packets.size() << "maximum fps" << expected.numerator;
    }
};

QTEST_GUILESS_MAIN(ProcessRunnerTest)
#include "tst_process_runner.moc"
