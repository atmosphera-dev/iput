// SPDX-License-Identifier: GPL-3.0-or-later
#include "preview-audio.h"
#include "qml-warning-test.h"
#include "preview-worker.h"
#include "worker-supervisor.h"

#include <QCoreApplication>
#include <QFile>
#include <QProcess>
#include <QScopeGuard>
#include <QtTest>

#include <array>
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
        ++enteredCount;
        changed.notify_all();
        changed.wait(lock, [this] { return released; });
        return released;
    }
    bool waitEntered(int count) {
        std::unique_lock lock(mutex);
        return changed.wait_for(lock, std::chrono::seconds(5), [this, count] {
            return enteredCount >= count;
        }) && enteredCount >= count;
    }
    std::mutex mutex;
    std::condition_variable changed;
    bool released = false;
    int enteredCount = 0;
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

class WorkerSupervisorTest : public iput::test::QmlWarningTest {
    Q_OBJECT

private slots:
    void capsDrainingAndJoinsBeforeFinished();
    void blockedWorkerDoesNotStarveHealthy();
    void failureReleasesGateBeforeJoin();
};

void WorkerSupervisorTest::capsDrainingAndJoinsBeforeFinished() {
    const auto gate = std::make_shared<OpenGate>();
    const auto audio = std::make_shared<PreviewAudio>();
    WorkerSupervisor supervisor;
    std::array<std::unique_ptr<PreviewWorker>, 4> workers;
    const auto release = qScopeGuard([&] { gate->release(); });
    workers[0] = blockedWorker(gate, audio, 1);
    workers[1] = blockedWorker(gate, audio, 2);
    workers[2] = blockedWorker(gate, audio, 3);
    workers[3] = blockedWorker(gate, audio, 4);
    QVERIFY(gate->waitEntered(4));
    if (qEnvironmentVariableIsSet("IPUT_WORKER_SUPERVISOR_DELIBERATE_FAILURE")) {
        QFAIL("deliberate failure after gate entry");
    }
    QVERIFY(supervisor.retire(workers[0]));
    QVERIFY(!workers[0]);
    QCOMPARE(supervisor.draining(), size_t(1));
    QVERIFY(supervisor.retire(workers[1]));
    QCOMPARE(supervisor.draining(), size_t(2));
    QVERIFY(!supervisor.retire(workers[2]));
    QVERIFY(workers[2]);
    QCOMPARE(supervisor.draining(), size_t(2));
    QVERIFY(!supervisor.finished());
    gate->release();
    workers[2].reset();
    workers[3].reset();
    QTRY_COMPARE(supervisor.draining(), size_t(0));
    QVERIFY(!supervisor.finished());
    supervisor.stop(audio);
    QTRY_VERIFY(supervisor.finished());
    QCOMPARE(supervisor.draining(), size_t(0));
}

void WorkerSupervisorTest::blockedWorkerDoesNotStarveHealthy() {
    const auto blockedGate = std::make_shared<OpenGate>();
    const auto firstGate = std::make_shared<OpenGate>();
    const auto secondGate = std::make_shared<OpenGate>();
    const auto audio = std::make_shared<PreviewAudio>();
    WorkerSupervisor supervisor;
    std::array<std::unique_ptr<PreviewWorker>, 3> workers;
    const auto releaseBlocked = qScopeGuard([&] { blockedGate->release(); });
    const auto releaseFirst = qScopeGuard([&] { firstGate->release(); });
    const auto releaseSecond = qScopeGuard([&] { secondGate->release(); });
    workers[0] = blockedWorker(blockedGate, audio, 1);
    workers[1] = blockedWorker(firstGate, audio, 2);
    workers[2] = blockedWorker(secondGate, audio, 3);
    QVERIFY(blockedGate->waitEntered(1));
    QVERIFY(firstGate->waitEntered(1));
    QVERIFY(secondGate->waitEntered(1));
    if (qEnvironmentVariableIsSet("IPUT_WORKER_SUPERVISOR_DELIBERATE_FAILURE")) {
        QFAIL("deliberate failure after gate entry");
    }
    QVERIFY(supervisor.retire(workers[0]));
    QCOMPARE(supervisor.draining(), size_t(1));
    QVERIFY(supervisor.retire(workers[1]));
    QCOMPARE(supervisor.draining(), size_t(2));
    firstGate->release();
    QTRY_COMPARE_WITH_TIMEOUT(supervisor.draining(), size_t(1), 5000);
    QVERIFY(supervisor.retire(workers[2]));
    QCOMPARE(supervisor.draining(), size_t(2));
    secondGate->release();
    QTRY_COMPARE_WITH_TIMEOUT(supervisor.draining(), size_t(1), 5000);
    blockedGate->release();
    QTRY_COMPARE(supervisor.draining(), size_t(0));
    supervisor.stop(audio);
    QTRY_VERIFY(supervisor.finished());
}

void WorkerSupervisorTest::failureReleasesGateBeforeJoin() {
    for (const auto &name :
         {u"capsDrainingAndJoinsBeforeFinished"_s, u"blockedWorkerDoesNotStarveHealthy"_s}) {
        QProcess child;
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert(u"IPUT_WORKER_SUPERVISOR_DELIBERATE_FAILURE"_s, u"1"_s);
        child.setProcessEnvironment(env);
        child.start(QCoreApplication::applicationFilePath(), {name});
        if (!child.waitForFinished(30000)) {
            child.kill();
            child.waitForFinished();
            QFAIL(qPrintable(u"%1 hung while cleaning up a failed assertion"_s.arg(name)));
        }
        const QByteArray output = child.readAllStandardOutput() + child.readAllStandardError();
        QVERIFY2(child.exitStatus() == QProcess::NormalExit,
                 qPrintable(u"%1 crashed: %2"_s.arg(name, QString::fromLocal8Bit(output))));
        QVERIFY2(child.exitCode() != 0,
                 qPrintable(u"%1 did not hit the deliberate failure: %2"_s.arg(
                     name, QString::fromLocal8Bit(output))));
        QVERIFY2(output.contains("deliberate failure after gate entry"),
                 qPrintable(u"%1 failed before gate entry: %2"_s.arg(
                     name, QString::fromLocal8Bit(output))));
    }
}

QTEST_MAIN(WorkerSupervisorTest)
#include "tst_worker_supervisor.moc"
