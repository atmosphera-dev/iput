// SPDX-License-Identifier: GPL-3.0-or-later
#include "media-work-gate.h"
#include "presentation.h"
#include "work.h"

#include <QProcess>
#include <QtTest>
#include <chrono>
#include <future>
#include <semaphore>

using namespace iput::core;
using namespace iput::daemon;
using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace {

ProcessRequest encode(const std::atomic_bool *cancel = nullptr) {
    return {.tool = u"ffmpeg"_s, .args = {u"-i"_s, u"input"_s, u"out"_s}, .cancel = cancel};
}

class FirstEncode {
public:
    ProcessResult run(const ProcessRequest &) {
        started.release();
        finish.acquire();
        return {};
    }

    std::binary_semaphore started{0}, finish{0};
};

} // namespace

class MediaWorkGateTest : public QObject {
    Q_OBJECT

private slots:
    void twoWorkerRolesSerializeEncoding() {
        MediaWorkGate gate(3);
        FirstEncode first;
        std::atomic_bool firstEnded = false, secondSawEnd = false;
        const auto firstJob = [&] {
            const MediaChildScope scope(gate.scheduler());
            const ProcessRunner runner([&](QProcess &process, const auto &, const auto &) {
                first.run(encode());
                firstEnded = true;
                process.start(u"/usr/bin/true"_s, QStringList{});
            });
            return runner.run(encode());
        };
        std::binary_semaphore waiting{0};
        const auto secondJob = [&] {
            const MediaChildScope scope(gate.scheduler([&](bool value) {
                if (value)
                    waiting.release();
            }));
            const ProcessRunner runner([&](QProcess &process, const auto &, const auto &) {
                secondSawEnd = firstEnded.load();
                process.start(u"/usr/bin/true"_s, QStringList{});
            });
            return runner.run(encode());
        };
        auto a = std::async(std::launch::async, firstJob);
        const bool firstStarted = first.started.try_acquire_for(5s);
        auto b = std::async(std::launch::async, secondJob);
        const bool secondWaited = waiting.try_acquire_for(5s);
        first.finish.release();
        QVERIFY(a.get().ok());
        QVERIFY(b.get().ok());
        QVERIFY(firstStarted && secondWaited && secondSawEnd);
    }

    void waitingIsCancellableBeforeLaunch() {
        MediaWorkGate gate(3);
        FirstEncode first;
        std::atomic_bool cancel = false;
        int launched = 0;
        std::binary_semaphore waiting{0};
        auto a = std::async(std::launch::async, [&] {
            return gate.run(encode(), [&](const auto &request) { return first.run(request); });
        });
        const bool firstStarted = first.started.try_acquire_for(5s);
        auto b = std::async(std::launch::async, [&] {
            return gate.run(
                encode(&cancel),
                [&](const auto &) {
                    ++launched;
                    return ProcessResult{};
                },
                [&](bool value) {
                    if (value)
                        waiting.release();
                });
        });
        const bool secondWaited = waiting.try_acquire_for(5s);
        cancel = true;
        const bool cancelledBeforeRelease = b.wait_for(5s) == std::future_status::ready;
        first.finish.release();
        QVERIFY(a.get().ok());
        QCOMPARE(b.get().status, ProcessStatus::Cancelled);
        QVERIFY(firstStarted && secondWaited && cancelledBeforeRelease);
        QCOMPARE(launched, 0);
    }

    void probeCapacityAndEncoderThreads_data() {
        QTest::addColumn<int>("cores");
        QTest::addColumn<int>("capacity");
        QTest::newRow("two cores") << 2 << 2;
        QTest::newRow("eight cores") << 8 << 4;
    }

    void probeCapacityAndEncoderThreads() {
        QFETCH(int, cores);
        QFETCH(int, capacity);
        MediaWorkGate gate(cores);
        std::counting_semaphore<> starts(0), finish(0);
        QList<ProcessStatus> outcomes;
        std::vector<std::future<ProcessResult>> probes;
        const ProcessRequest probe{.tool = u"ffprobe"_s};
        for (int i = 0; i < capacity; ++i) {
            probes.emplace_back(std::async(std::launch::async, [&] {
                return gate.run(probe, [&](const auto &) {
                    starts.release();
                    finish.acquire();
                    return ProcessResult{};
                });
            }));
        }
        bool full = true;
        for (int i = 0; i < capacity; ++i)
            full = starts.try_acquire_for(5s) && full;
        std::binary_semaphore waiting{0};
        auto extra = std::async(std::launch::async, [&] {
            return gate.run(
                probe, [](const auto &) { return ProcessResult{}; },
                [&](bool wait) {
                    if (wait)
                        waiting.release();
                });
        });
        const bool probeWaited = waiting.try_acquire_for(5s);
        QStringList args;
        const auto encoded = gate.run(encode(), [&](const auto &request) {
            args = request.args;
            return ProcessResult{};
        });
        finish.release(capacity);
        for (auto &job : probes)
            outcomes.append(job.get().status);
        QVERIFY(extra.get().ok());
        QVERIFY(full && probeWaited && encoded.ok());
        QCOMPARE(outcomes, QList<ProcessStatus>(capacity, ProcessStatus::Ok));
        const auto threadLimit = QString::number(cores);
        QCOMPARE(args.mid(args.indexOf(u"-i"_s) - 2, 2), (QStringList{u"-threads"_s, threadLimit}));
        QCOMPARE(args.last(3), (QStringList{u"-threads"_s, threadLimit, u"out"_s}));
        QCOMPARE(formatBackgroundProgress({.phase = BackgroundPhase::WaitingMedia}, true),
                 u"Waiting for media work"_s);
    }
};

QTEST_GUILESS_MAIN(MediaWorkGateTest)
#include "tst_media_work_gate.moc"
