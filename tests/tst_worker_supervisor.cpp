// SPDX-License-Identifier: GPL-3.0-or-later
#include "preview-audio.h"
#include "preview-worker.h"
#include "worker-supervisor.h"

#include <QFile>
#include <QtTest>

#include <condition_variable>
#include <mutex>

using namespace Qt::StringLiterals;
using namespace iput::preview;

namespace {
struct OpenGate {
    void release() {
        const std::lock_guard lock(mutex);
        released = true;
        changed.notify_all();
    }
    bool wait() {
        std::unique_lock lock(mutex);
        changed.wait_for(lock, std::chrono::seconds(5), [this] { return released; });
        return released;
    }
    std::mutex mutex;
    std::condition_variable changed;
    bool released = false;
};

std::unique_ptr<PreviewWorker> blockedWorker(const std::shared_ptr<OpenGate> &gate,
                                             const std::shared_ptr<PreviewAudio> &audio,
                                             quint64 media) {
    PlaybackRequest request;
    request.media = media;
    request.path = u"/nonexistent/media.wav"_s;
    OpenMediaFile open = [gate](const QString &) {
        gate->wait();
        return std::make_unique<QFile>(u"/nonexistent/media.wav"_s);
    };
    return std::make_unique<PreviewWorker>(request, std::move(open), audio);
}
} // namespace

class WorkerSupervisorTest : public QObject {
    Q_OBJECT

private slots:
    void capsDrainingAndJoinsBeforeFinished();
};

void WorkerSupervisorTest::capsDrainingAndJoinsBeforeFinished() {
    const auto gate = std::make_shared<OpenGate>();
    const auto audio = std::make_shared<PreviewAudio>();
    WorkerSupervisor supervisor;
    auto first = blockedWorker(gate, audio, 1);
    auto second = blockedWorker(gate, audio, 2);
    auto third = blockedWorker(gate, audio, 3);
    auto fourth = blockedWorker(gate, audio, 4);
    QVERIFY(supervisor.retire(first));
    QVERIFY(!first);
    QCOMPARE(supervisor.draining(), size_t(1));
    QVERIFY(supervisor.retire(second));
    QCOMPARE(supervisor.draining(), size_t(2));
    QVERIFY(!supervisor.retire(third));
    QVERIFY(third);
    QCOMPARE(supervisor.draining(), size_t(2));
    QVERIFY(!supervisor.finished());
    gate->release();
    third.reset();
    fourth.reset();
    QTRY_COMPARE(supervisor.draining(), size_t(0));
    QVERIFY(!supervisor.finished());
    supervisor.stop(audio);
    QTRY_VERIFY(supervisor.finished());
    QCOMPARE(supervisor.draining(), size_t(0));
}

QTEST_MAIN(WorkerSupervisorTest)
#include "tst_worker_supervisor.moc"
