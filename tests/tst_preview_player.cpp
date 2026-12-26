// SPDX-License-Identifier: GPL-3.0-or-later
#include "preview-audio.h"
#include "qml-warning-test.h"
#include "preview-logic.h"
#include "preview-session.h"
#include "video-surface.h"
#include "worker-supervisor.h"
#include "app-session.h"
#include "browser-model.h"
#include "fixture.h"
#include "open-gate.h"
#include "media/ffmpeg_fixture.h"

#include <QDBusMetaType>
#include <QElapsedTimer>
#include <QFile>
#include <QPainter>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>
#include <algorithm>
#include <condition_variable>
#include <dlfcn.h>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <sys/resource.h>
#include <thread>

using namespace Qt::StringLiterals;
using namespace iput::preview;

namespace {
const auto context = u"test/songs"_s;
const auto otherContext = u"test/music-videos"_s;

PreviewEntry entry(const QString &path, const QString &id = u"test-id"_s) {
    return {.id = id, .path = path, .playable = true};
}

struct ReadGate {
    void release() {
        const std::lock_guard lock(mutex);
        released = true;
        changed.notify_all();
    }

    std::mutex mutex;
    std::condition_variable changed;
    std::atomic<bool> armed = false;
    std::atomic<bool> held = false;
    std::atomic<bool> closed = false;
    bool released = false;
};

// sdl2-compat runs on SDL3, native SDL2 never loads it.
bool sdl3Loaded() {
    void *library = dlopen("libSDL3.so.0", RTLD_LAZY | RTLD_NOLOAD);
    if (library)
        dlclose(library);
    return library;
}

class ScopedNprocZero {
public:
    ScopedNprocZero() {
        if (getrlimit(RLIMIT_NPROC, &m_saved) != 0)
            return;
        rlimit zero = m_saved;
        zero.rlim_cur = 0;
        if (setrlimit(RLIMIT_NPROC, &zero) != 0)
            return;
        m_active = true;
    }
    ~ScopedNprocZero() { restore(); }
    void restore() {
        if (!m_active)
            return;
        setrlimit(RLIMIT_NPROC, &m_saved);
        m_active = false;
    }
    bool active() const { return m_active; }

private:
    rlimit m_saved{};
    bool m_active = false;
};

bool nprocBlocksThreadCreation() {
    ScopedNprocZero zero;
    if (!zero.active())
        return false;
    try {
        std::thread thread([] {});
        thread.join();
        return false;
    } catch (...) {
        return true;
    }
}

class GatedOpenFile : public QFile {
public:
    GatedOpenFile(const QString &path, std::shared_ptr<OpenGate> gate)
        : QFile(path), m_gate(std::move(gate)) {}
    bool open(OpenMode mode) override {
        const bool opened = QFile::open(mode);
        m_gate->wait();
        return opened;
    }

private:
    std::shared_ptr<OpenGate> m_gate;
};

class GatedFile : public QFile {
public:
    GatedFile(const QString &path, std::shared_ptr<ReadGate> gate)
        : QFile(path), m_gate(std::move(gate)) {}
    ~GatedFile() override { m_gate->closed = true; }

protected:
    qint64 readData(char *data, qint64 size) override {
        if (m_gate->armed) {
            std::unique_lock lock(m_gate->mutex);
            if (!m_gate->released) {
                m_gate->held = true;
                // Watchdog so a regression in teardown fails instead of hanging the suite.
                m_gate->changed.wait_for(lock, std::chrono::seconds(5),
                                         [this] { return m_gate->released; });
                m_gate->held = false;
            }
        }
        return QFile::readData(data, size);
    }

private:
    std::shared_ptr<ReadGate> m_gate;
};
} // namespace

namespace iput::preview {
struct PreviewAudioTestAccess {
    static std::array<float, 4> render(PreviewAudio &audio) {
        std::array<float, 4> samples{};
        PreviewAudio::callback(&audio, reinterpret_cast<uint8_t *>(samples.data()),
                               sizeof(samples));
        return samples;
    }

    static size_t queued(const PreviewAudio &audio) { return audio.queued(); }
};

struct PreviewSessionTestAccess {
    static size_t queued(const PreviewSession &session) {
        return PreviewAudioTestAccess::queued(*session.m_audio);
    }
    static bool playRequested(const PreviewSession &session) { return session.m_request.play; }
    static bool ended(const PreviewSession &session) { return session.m_ended; }
    static size_t draining(const PreviewSession &session) {
        return session.m_supervisor->draining();
    }
    static void replaceAudio(PreviewSession &session, std::shared_ptr<PreviewAudio> audio) {
        session.m_audio = std::move(audio);
    }
    static void holdWatch(PreviewSession &session, const std::shared_ptr<OpenGate> &gate) {
        session.m_beforeWatchRegistration = [gate] { gate->wait(); };
    }
    // The watch passes this gate after each look at the file, before it reports.
    static void holdLook(PreviewSession &session, const std::shared_ptr<OpenGate> &gate) {
        session.m_afterWatchLook = [gate] { gate->wait(); };
    }
    static std::weak_ptr<std::atomic<bool>> watchCancellation(const PreviewSession &session) {
        return session.m_watchCancelled;
    }
};
} // namespace iput::preview

class PreviewPlayerTest : public iput::test::QmlWarningTest {
    Q_OBJECT

private slots:
    void timeline();
    void prerollRule();
    void metadata();
    void boundaryContainment();
    void audioFeedClampsFrames();
    void decodeAudio();
    void blockedReadCanBeAbandoned();
    void blockedReadDoesNotHoldDestruction();
    void workerCreationFailureClearsPlay();
    void deferredWorkerCreationFailureClearsPlay();
    void pendingLatestRequestStartsWhenDrained();
    void volumeClamp();
    void mutePolicy();
    void volumeScalesPcm();
    void audioFeedRejectsStaleGeneration();
    void sharedAudioThread();
    void audioOpenFailureIsUnavailable();
    void playbackEndedOnlyAtEof();
    void nextPlayable();
    void queueNavigation();
    void queueReplacement();
    void seekCommit();
    void autoplayQueue();
    void eofAfterContextLoss_data();
    void eofAfterContextLoss();
    void browserPreview();
    void replayWithoutDuration();
    void decodeVideo();
    void publishedFrameStaysImmutableDuringDecode();
    void publishedFrameRetainedAtEof();
    void videoEofTransitions_data();
    void videoEofTransitions();
    void corruptVideoErrors();
    void emptyVideoErrors();
    void downscaledAndUnscaledVideo();
    void paddedFrameRows();
    void midStreamReconfigure();
    void audioFirstVideo();
    void missingAudioOutput();
    void missingFile();
    void missingSourceRule();
    void removedBeforeWatch_data();
    void removedBeforeWatch();
    void missingBeforeWatch_data();
    void missingBeforeWatch();
    void restoredBeforeOpen_data();
    void restoredBeforeOpen();
    void heldWatchOutlivesSession();
    void cancelledWatchDoesNotStopReplacement();
    void throwingOpenIsContained();
    void retryFailedPreview();

private:
    bool makeEofFixture(QByteArray &error);
    QTemporaryDir m_eofScratch;
};

void PreviewPlayerTest::timeline() {
    QCOMPARE(formatPreviewTime(-500), u"0:00"_s);
    QCOMPARE(formatPreviewTime(229999), u"3:49"_s);
    QCOMPARE(formatPreviewTime(3600000), u"1:00:00"_s);
    QCOMPARE(clampPreviewSeek(-50, 4000), 0);
    QCOMPARE(clampPreviewSeek(1000, 4000), 1000);
    QCOMPARE(clampPreviewSeek(5000, 4000), 4000);
    QCOMPARE(clampPreviewSeek(5000, 0), 0);
    QCOMPARE(previewFrameDelay(50000, 40000), 10000);
    QCOMPARE(previewFrameDelay(28000, 40000), 0);
}

void PreviewPlayerTest::prerollRule() {
    QCOMPARE(previewPreroll(false, false, 0), PrerollAction::NormalPlayback);
    QCOMPARE(previewPreroll(true, true, 0), PrerollAction::NormalPlayback);
    QCOMPARE(previewPreroll(true, false, 0), PrerollAction::KeepDecoding);
    QCOMPARE(previewPreroll(true, false, 1'999'999), PrerollAction::KeepDecoding);
    QCOMPARE(previewPreroll(true, false, 2'000'000), PrerollAction::StartClockOnAudio);
    QCOMPARE(previewPreroll(true, false, 2'100'000), PrerollAction::StartClockOnAudio);
}

void PreviewPlayerTest::metadata() {
    QCOMPARE(formatPreviewMetaLine(u"Artist"_s, u"1920x1080"_s, 205000, u"34.6 MB"_s),
             u"Artist \u00b7 1920x1080 \u00b7 3:25 \u00b7 34.6 MB"_s);
    QCOMPARE(formatPreviewMetaLine({}, u"640x480"_s, 0, {}), u"640x480"_s);
    QVERIFY(formatPreviewMetaLine({}, {}, 0, {}).isEmpty());
}

void PreviewPlayerTest::boundaryContainment() {
    QVERIFY(containBoundary("test", [] {}));
    QVERIFY(!containBoundary("test", [] { throw std::runtime_error("expected"); }));
    QVERIFY(!containBoundary("test", [] { throw 7; }));
}

void PreviewPlayerTest::audioFeedClampsFrames() {
    if (qEnvironmentVariable("SDL_AUDIODRIVER") == u"no-audio-device"_s)
        QSKIP("The no-device lane has no ring; the dummy lane verifies its bounds.");
    PreviewAudio audio;
    audio.reset(1);
    audio.configure(1, {48000, 2});
    QVERIFY(audio.state(1)->available);
    const std::array<float, 2> input{0.25f, -0.25f};
    QCOMPARE(audio.feed(1, {}, PreviewAudio::capacity + 100), PreviewAudio::capacity);
    QCOMPARE(audio.state(1)->queued, PreviewAudio::capacity);
    QCOMPARE(audio.feed(1, input), size_t(0));
    const std::array<float, 4> silence{};
    QCOMPARE(PreviewAudioTestAccess::render(audio), silence);
    audio.clear(1);
    QCOMPARE(audio.feed(1, input), size_t(1));
    const auto rendered = PreviewAudioTestAccess::render(audio);
    QCOMPARE(rendered[0], 0.25f);
    QCOMPARE(rendered[1], -0.25f);
}

void PreviewPlayerTest::decodeAudio() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath(u"sine.mp3"_s);
    QByteArray error;
    QVERIFY2(
        iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=2.4"_s, path}, error),
        error.constData());
    PreviewSession player;
    auto song = entry(path);
    song.title = u"A Song"_s;
    song.artist = u"Artist"_s;
    player.playFrom(context, {song}, 0);
    QTRY_VERIFY(player.playing());
    QTRY_VERIFY(player.positionMs() > 150);
    QVERIFY(player.decodedAudioFrames() > 0);
    QVERIFY(player.frame().isNull());
    QCOMPARE(player.title(), u"A Song"_s);
    QVERIFY(player.durationMs() >= 2300);
    player.togglePlayPause();
    QVERIFY(!player.playing());
    player.seek(1300);
    QTRY_COMPARE(player.positionMs(), 1300);
    player.setMuted(true);
    QVERIFY(player.muted());
    player.togglePlayPause();
    QTRY_VERIFY(player.positionMs() > 1300);
    QTRY_VERIFY(!player.playing());
    QCOMPARE(player.positionMs(), player.durationMs());
    player.togglePlayPause();
    QTRY_VERIFY(player.playing() && player.positionMs() > 50 && player.positionMs() < 1300);
    QVERIFY(QFile::remove(path));
    QTRY_VERIFY(player.source().isEmpty());
    QVERIFY(!player.playing());
}

void PreviewPlayerTest::blockedReadCanBeAbandoned() {
    if (qEnvironmentVariable("SDL_AUDIODRIVER") != u"dummy"_s)
        QSKIP("The blocked-read handoff checks the SDL output lane.");
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto stalled = scratch.filePath(u"stalled.wav"_s);
    const auto local = scratch.filePath(u"local.wav"_s);
    QByteArray error;
    QVERIFY2(
        iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=12"_s, stalled}, error),
        error.constData());
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=8"_s, local}, error),
             error.constData());

    const auto gate = std::make_shared<ReadGate>();
    const auto open = [stalled, gate](const QString &path) -> std::unique_ptr<QFile> {
        if (path == stalled)
            return std::make_unique<GatedFile>(path, gate);
        return std::make_unique<QFile>(path);
    };
    auto player = std::make_unique<PreviewSession>(nullptr, open);
    const auto release = qScopeGuard([&] { gate->release(); });
    player->playFrom(context, {entry(stalled)}, 0);
    QTRY_VERIFY(player->playing() && player->positionMs() > 150);
    QTRY_VERIFY(PreviewSessionTestAccess::queued(*player) > 0);
    gate->armed = true;
    QTRY_VERIFY(gate->held);

    player->stop();
    QVERIFY(player->source().isEmpty());
    QVERIFY(!player->playing());
    QCOMPARE(PreviewSessionTestAccess::queued(*player), size_t(0));
    player->playFrom(context, {entry(local)}, 0);
    QTRY_VERIFY_WITH_TIMEOUT(player->playing() && player->positionMs() > 150, 2500);
    QTRY_VERIFY(PreviewSessionTestAccess::queued(*player) > 0);
    QVERIFY(gate->held);
    player->stop();
    gate->release();
    QTRY_VERIFY(gate->closed);
    QVERIFY(player->source().isEmpty());
    QCOMPARE(PreviewSessionTestAccess::queued(*player), size_t(0));
}

void PreviewPlayerTest::blockedReadDoesNotHoldDestruction() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath(u"stalled.wav"_s);
    QByteArray error;
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=1"_s, path}, error),
             error.constData());
    const auto gate = std::make_shared<ReadGate>();
    gate->armed = true;
    auto player = std::make_unique<PreviewSession>(nullptr, [gate](const QString &source) {
        return std::make_unique<GatedFile>(source, gate);
    });
    const auto release = qScopeGuard([&] { gate->release(); });
    player->playFrom(context, {entry(path)}, 0);
    QTRY_VERIFY(gate->held);
    player.reset();
    QVERIFY(gate->held);
    gate->release();
    QTRY_VERIFY(gate->closed);
}

void PreviewPlayerTest::workerCreationFailureClearsPlay() {
    if (!nprocBlocksThreadCreation())
        QSKIP("RLIMIT_NPROC=0 does not block thread creation for this account");
    PreviewSession player;
    ScopedNprocZero zero;
    QVERIFY(zero.active());
    player.playFrom(context, {entry(u"/nonexistent/file.wav"_s)}, 0);
    zero.restore();
    QVERIFY(!player.errorText().isEmpty());
    QVERIFY(!player.loading());
    QVERIFY(!player.playing());
    QVERIFY(!PreviewSessionTestAccess::playRequested(player));
}

void PreviewPlayerTest::deferredWorkerCreationFailureClearsPlay() {
    if (!nprocBlocksThreadCreation())
        QSKIP("RLIMIT_NPROC=0 does not block thread creation for this account");
    const auto gate = std::make_shared<OpenGate>();
    const auto releaseGate = qScopeGuard([&] { gate->release(); });
    PreviewSession player(nullptr, [gate](const QString &) -> std::unique_ptr<QFile> {
        gate->wait();
        return std::make_unique<QFile>(u"/nonexistent/media.wav"_s);
    });
    player.playFrom(context, {entry(u"/one.wav"_s, u"one"_s)}, 0);
    QVERIFY(gate->waitEntered(1));
    player.playFrom(context, {entry(u"/two.wav"_s, u"two"_s)}, 0);
    QVERIFY(gate->waitEntered(2));
    player.playFrom(context, {entry(u"/three.wav"_s, u"three"_s)}, 0);
    QCOMPARE(PreviewSessionTestAccess::draining(player), WorkerSupervisor::maxDraining);
    QVERIFY(player.loading());
    QVERIFY(PreviewSessionTestAccess::playRequested(player));

    ScopedNprocZero zero;
    QVERIFY(zero.active());
    gate->release();
    QElapsedTimer elapsed;
    elapsed.start();
    while (PreviewSessionTestAccess::draining(player) > 0 && elapsed.elapsed() < 5000)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    QCOMPARE(PreviewSessionTestAccess::draining(player), size_t(0));
    QTRY_VERIFY_WITH_TIMEOUT(!player.loading(), 5000);
    zero.restore();
    QVERIFY(!player.errorText().isEmpty());
    QVERIFY(!player.playing());
    QVERIFY(!PreviewSessionTestAccess::playRequested(player));
}

void PreviewPlayerTest::pendingLatestRequestStartsWhenDrained() {
    if (qEnvironmentVariable("SDL_AUDIODRIVER") == u"no-audio-device"_s)
        QSKIP("The pending-start handoff uses the SDL output lane.");
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto stalled = scratch.filePath(u"stalled.wav"_s);
    const auto local = scratch.filePath(u"local.wav"_s);
    const auto first = scratch.filePath(u"first.wav"_s);
    const auto latest = scratch.filePath(u"latest.wav"_s);
    QByteArray error;
    for (const auto &path : {stalled, local, first, latest}) {
        QVERIFY2(
            iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s,
                                path == latest ? u"sine=duration=1"_s : u"sine=duration=6"_s, path},
                               error),
            error.constData());
    }
    const auto stalledGate = std::make_shared<ReadGate>();
    const auto localGate = std::make_shared<ReadGate>();
    stalledGate->armed = true;
    localGate->armed = true;
    const auto open = [=](const QString &path) -> std::unique_ptr<QFile> {
        if (path == stalled)
            return std::make_unique<GatedFile>(path, stalledGate);
        if (path == local)
            return std::make_unique<GatedFile>(path, localGate);
        return std::make_unique<QFile>(path);
    };
    const auto release = qScopeGuard([&] {
        stalledGate->release();
        localGate->release();
    });
    PreviewSession player(nullptr, open);
    player.playFrom(context, {entry(stalled, u"s"_s)}, 0);
    QTRY_VERIFY(stalledGate->held);
    player.playFrom(context, {entry(local, u"l"_s)}, 0);
    QTRY_VERIFY(localGate->held);
    player.playFrom(context, {entry(first, u"f"_s)}, 0);
    player.playFrom(context, {entry(latest, u"last"_s)}, 0);
    QCOMPARE(player.source(), latest);
    QVERIFY(player.loading());
    QVERIFY(!player.playing());
    QCoreApplication::processEvents();
    QVERIFY(player.loading());
    stalledGate->release();
    localGate->release();
    QTRY_VERIFY_WITH_TIMEOUT(player.playing() && player.source() == latest, 5000);
    QVERIFY(player.errorText().isEmpty());
    player.stop();
}

void PreviewPlayerTest::volumeClamp() {
    PreviewSession player;
    QSignalSpy changes(&player, &PreviewSession::volumeChanged);
    player.setVolume(-1);
    QCOMPARE(player.volume(), 0.0);
    player.setVolume(2);
    QCOMPARE(player.volume(), 1.0);
    player.setVolume(0.25);
    QCOMPARE(player.volume(), 0.25);
    player.setVolume(std::numeric_limits<double>::quiet_NaN());
    QCOMPARE(player.volume(), 0.25);
    QCOMPARE(changes.count(), 3);
}

void PreviewPlayerTest::mutePolicy() {
    PreviewSession player;
    QSignalSpy changes(&player, &PreviewSession::volumeChanged);
    player.setVolume(0);
    QVERIFY(player.silent());
    QVERIFY(!player.muted());
    player.toggleMuted();
    QCOMPARE(player.volume(), 0.5);
    QVERIFY(!player.silent());
    QCOMPARE(changes.count(), 2);
    player.toggleMuted();
    QVERIFY(player.silent());
    QVERIFY(player.muted());
    QCOMPARE(player.volume(), 0.5);
    player.setVolume(0);
    QVERIFY(player.muted());
    player.setVolume(0.25);
    QVERIFY(!player.muted());
    QVERIFY(!player.silent());
    QCOMPARE(changes.count(), 5);
}

void PreviewPlayerTest::volumeScalesPcm() {
    if (qEnvironmentVariable("SDL_AUDIODRIVER") == u"no-audio-device"_s)
        QSKIP("The no-device lane has no PCM output; the dummy lane verifies it.");
    PreviewAudio audio;
    audio.reset(1);
    audio.configure(1, {48000, 2});
    QVERIFY(audio.state(1)->available);
    const std::array<float, 4> input{0.5f, -1.0f, -0.25f, 0.75f};
    for (const auto gain : {1.0f, 0.25f, 0.0f}) {
        // Change the gain after queuing, as the user would during playback.
        QCOMPARE(audio.feed(1, input), size_t(2));
        audio.setGain(1, gain);
        const auto result = PreviewAudioTestAccess::render(audio);
        QCOMPARE(audio.state(1)->queued, size_t(0));
        for (size_t i = 0; i < input.size(); ++i)
            QCOMPARE(result[i], input[i] * gain);
    }
}

void PreviewPlayerTest::audioFeedRejectsStaleGeneration() {
    if (qEnvironmentVariable("SDL_AUDIODRIVER") != u"dummy"_s)
        QSKIP("The dummy lane checks acceptance and rejection on an open audio device.");
    PreviewAudio audio;
    const std::array<float, 2> first{0.5f, 0.25f};
    const std::array<float, 2> second{-0.25f, -0.5f};
    audio.reset(1);
    audio.configure(1, {48000, 2});
    QVERIFY(audio.state(1)->available);
    QCOMPARE(audio.feed(1, first), size_t(1));
    audio.reset(2);
    audio.configure(1, {22050, 1});
    QVERIFY(!audio.state(2));
    audio.configure(2, {48000, 2});
    QVERIFY(audio.state(2)->available);
    QCOMPARE(audio.state(2)->queued, size_t(0));
    QCOMPARE(audio.feed(2, second), size_t(1));
    QCOMPARE(audio.feed(1, first), size_t(0));
    audio.clear(1);
    QCOMPARE(audio.state(2)->queued, size_t(1));
    const std::array<float, 4> expected{second[0], second[1], 0, 0};
    QCOMPARE(PreviewAudioTestAccess::render(audio), expected);
}

void PreviewPlayerTest::sharedAudioThread() {
    if (qEnvironmentVariable("SDL_AUDIODRIVER") != u"dummy"_s)
        QSKIP("The dummy lane plays through an open audio device.");
    // SDL runs one thread per output device: while the first stream is open, its
    // thread also calls back into every later one.
    const auto start = [](PreviewAudio &audio) {
        audio.reset(1);
        audio.configure(1, {48000, 2});
        audio.feed(1, {}, PreviewAudio::capacity);
        audio.play(1, true);
    };
    PreviewAudio first;
    start(first);
    QVERIFY(first.state(1)->available);
    QTRY_COMPARE(first.state(1)->queued, size_t(0));
    {
        PreviewAudio second;
        start(second);
        const auto state = second.state(1);
        if (!state->available) {
            QVERIFY2(!sdl3Loaded(), qPrintable(u"sdl2-compat must open two: "_s + state->error));
            QSKIP(qPrintable(u"Native SDL2's dummy driver opens one device at a time: "_s +
                             state->error));
        }
    }
    for (int i = 0; i < 5; ++i) {
        // Destroyed while playing: the thread goes on for the first stream.
        PreviewAudio later;
        start(later);
        QVERIFY(later.state(1)->available);
        QTRY_COMPARE(later.state(1)->queued, size_t(0));
    }
}

void PreviewPlayerTest::audioOpenFailureIsUnavailable() {
    if (qEnvironmentVariable("SDL_AUDIODRIVER") != u"dummy"_s)
        QSKIP("The injected open failure needs an initialized dummy SDL audio subsystem.");
    const auto audio = std::make_shared<PreviewAudio>(
        [](const char *, int, const SDL_AudioSpec *, SDL_AudioSpec *, int) -> Uint32 {
            SDL_SetError("injected open failure");
            return 0;
        });
    audio->reset(1);
    audio->configure(1, {48000, 2});
    const auto state = audio->state(1);
    QVERIFY(state);
    QVERIFY(!state->available);
    QCOMPARE(state->error, u"injected open failure"_s);
    QCOMPARE(state->period, size_t(0));
    const std::array<float, 2> input{0.25f, -0.25f};
    QCOMPARE(audio->feed(1, input), size_t(0));
    QCOMPARE(PreviewAudioTestAccess::queued(*audio), size_t(0));

    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto song = scratch.filePath(u"open-failure-song.wav"_s);
    const auto movie = scratch.filePath(u"open-failure-movie.mp4"_s);
    QByteArray error;
    QVERIFY2(
        iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.4"_s, song}, error),
        error.constData());
    QVERIFY2(
        iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=2"_s, u"-f"_s, u"lavfi"_s,
                            u"-i"_s, u"testsrc2=s=160x120:r=10:d=2"_s, u"-c:a"_s, u"aac"_s,
                            u"-c:v"_s, u"libx264"_s, u"-preset"_s, u"ultrafast"_s, movie},
                           error),
        error.constData());

    PreviewSession player;
    PreviewSessionTestAccess::replaceAudio(player, audio);
    player.playFrom(context, {entry(song)}, 0);
    QTRY_VERIFY(!player.loading());
    QVERIFY(player.errorText().startsWith(u"No audio output is available: "_s));
    QVERIFY(player.errorText().endsWith(u"injected open failure"_s));
    QVERIFY(!player.audioAvailable());
    QCOMPARE(player.audioUnavailableReason(), u"No audio output is available"_s);
    QVERIFY(!player.playing());
    QCOMPARE(player.positionMs(), 0);

    auto video = entry(movie, u"open-failure-video"_s);
    video.video = true;
    player.playFrom(context, {video}, 0);
    QTRY_VERIFY_WITH_TIMEOUT(
        player.playing() && player.positionMs() > 150 && !player.frame().isNull(), 15000);
    QVERIFY(player.errorText().isEmpty());
    QVERIFY(!player.audioAvailable());
    QCOMPARE(player.audioUnavailableReason(), u"No audio output is available"_s);
    QCOMPARE(PreviewAudioTestAccess::queued(*audio), size_t(0));
    player.stop();
}

void PreviewPlayerTest::playbackEndedOnlyAtEof() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath(u"end.wav"_s);
    QByteArray error;
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=1"_s, path}, error),
             error.constData());
    PreviewSession player;
    QSignalSpy changed(&player, &PreviewSession::autoplayChanged);
    QSignalSpy ended(&player, &PreviewSession::playbackEnded);
    QVERIFY(!player.autoplay());
    player.setAutoplay(true);
    QVERIFY(player.autoplay());
    player.setAutoplay(true);
    player.setAutoplay(false);
    QVERIFY(!player.autoplay());
    QCOMPARE(changed.count(), 2);
    const auto open = [&] { player.playFrom(context, {entry(path)}, 0); };
    open();
    QTRY_VERIFY(player.playing());
    player.stop();
    QCOMPARE(ended.count(), 0);
    open();
    QTRY_VERIFY(player.playing());
    player.seek(player.durationMs());
    QTRY_VERIFY(!player.playing());
    QCOMPARE(ended.count(), 0);
    open();
    QTRY_COMPARE(ended.count(), 1);
    QVERIFY(!player.playing());
    player.stop();
    QCOMPARE(ended.count(), 1);
}

void PreviewPlayerTest::nextPlayable() {
    const auto playable = entry(u"playable.wav"_s);
    const QList<PreviewEntry> entries{playable, {}, {}, playable, playable, {}};
    QCOMPARE(nextPlayableIndex(entries, 0), 3);
    QCOMPARE(nextPlayableIndex(entries, 3), 4);
    QCOMPARE(nextPlayableIndex(entries, 4), -1);
    QCOMPARE(nextPlayableIndex(entries, -1), -1);
    QCOMPARE(nextPlayableIndex(entries, 12), -1);
    QCOMPARE(nextPlayableIndex({}, 0), -1);
    QCOMPARE(previousPlayableIndex(entries, 4), 3);
    QCOMPARE(previousPlayableIndex(entries, 3), 0);
    QCOMPARE(previousPlayableIndex(entries, 0), -1);
    QCOMPARE(previousPlayableIndex(entries, -1), -1);
    QCOMPARE(previousPlayableIndex(entries, 12), -1);
    QCOMPARE(previousAction(3001, true), PreviousAction::Restart);
    QCOMPARE(previousAction(3000, true), PreviousAction::GoPrevious);
    QCOMPARE(previousAction(0, false), PreviousAction::Restart);
}

void PreviewPlayerTest::queueNavigation() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath(u"songs.wav"_s);
    QByteArray error;
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=4"_s, path}, error),
             error.constData());
    auto first = entry(path, u"first"_s);
    auto video = entry(path, u"video"_s);
    video.video = true;
    video.album = u"Album"_s;
    video.artUrl = QUrl::fromLocalFile(scratch.filePath(u"artwork.png"_s));
    const QList<PreviewEntry> entries{first, {}, first, video};
    PreviewSession player;
    QSignalSpy advanced(&player, &PreviewSession::advanced);
    QVERIFY(!player.canGoPrevious());
    player.playFrom(context, entries, 1);
    QVERIFY(player.queueKey().isEmpty());
    player.playFrom(context, entries, 0);
    QVERIFY(player.canGoNext());
    QVERIFY(player.canGoPrevious());
    player.next();
    QCOMPARE(player.currentIndex(), 2); // Same media ID/path, different occurrence.
    QCOMPARE(player.currentId(), first.id);
    QTRY_VERIFY(player.playing());
    player.pause();
    player.seek(3001);
    player.previous();
    QCOMPARE(player.currentIndex(), 2);
    QCOMPARE(player.positionMs(), 0);
    QVERIFY(!player.playing());
    player.seek(3000);
    player.previous();
    QCOMPARE(player.currentIndex(), 0);
    QCOMPARE(player.positionMs(), 0);
    player.previous();
    QCOMPARE(player.currentIndex(), 0);
    player.next();
    player.next();
    QCOMPARE(player.currentId(), video.id);
    QCOMPARE(player.album(), video.album);
    QCOMPARE(player.artUrl(), video.artUrl);
    QVERIFY(player.isVideo());
    QVERIFY(!player.canGoNext());
    player.next();
    QCOMPARE(player.currentIndex(), 3);
    QCOMPARE(advanced, (QList<QVariantList>{{2}, {0}, {2}, {3}}));
}

void PreviewPlayerTest::queueReplacement() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath(u"songs.wav"_s);
    QByteArray error;
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=3"_s, path}, error),
             error.constData());
    const auto first = entry(path, u"first"_s);
    const auto second = entry(path, u"second"_s);
    PreviewSession player;
    player.playFrom(context, {first, second, first}, 2);
    QTRY_VERIFY(player.playing());
    player.pause();
    player.seek(1200);
    player.updateQueue(otherContext, {});
    player.contextHidden(otherContext);
    QCOMPARE(player.currentIndex(), 2);
    player.updateQueue(context, {first, first, second});
    QCOMPARE(player.currentId(), first.id);
    QCOMPARE(player.currentIndex(), 1);
    QCOMPARE(player.positionMs(), 1200);
    QVERIFY(!player.loading());
    QVERIFY(!player.playing());
    QVERIFY(player.canGoNext());
    player.updateQueue(context, {second, first});
    QCOMPARE(player.currentIndex(), 1);
    QVERIFY(!player.canGoNext());
    player.updateQueue(context, {second});
    QVERIFY(player.queueKey().isEmpty());
    QVERIFY(!player.canGoPrevious());

    player.playFrom(context, {first, second}, 0);
    auto unavailable = first;
    unavailable.playable = false;
    player.updateQueue(context, {unavailable, second});
    QVERIFY(player.source().isEmpty());
    player.playFrom(context, {first, second}, 0);
    auto replaced = first;
    replaced.path = scratch.filePath(u"other.wav"_s);
    player.updateQueue(context, {replaced, second});
    QVERIFY(player.source().isEmpty());
    player.playFrom(otherContext, {second, first}, 0);
    player.contextHidden(context);
    QCOMPARE(player.queueKey(), otherContext);
    player.contextHidden(otherContext);
    QVERIFY(player.source().isEmpty());
}

void PreviewPlayerTest::seekCommit() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath(u"scrub.wav"_s);
    QByteArray error;
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=5"_s, path}, error),
             error.constData());
    PreviewSession player;
    const auto start = [&](const QString &key) {
        player.playFrom(key, {entry(path)}, 0);
        player.pause();
    };
    start(context);
    QTRY_VERIFY(player.canSeek());
    QSignalSpy positions(&player, &PreviewSession::positionChanged);
    player.scrubPressChanged(true, 0);
    player.scrubMoved(true, 2200.3);
    QCOMPARE(player.scrubTime(2200.3), u"0:02"_s);
    QCOMPARE(positions.count(), 0);
    // The binding to playback position can already have put 0 back in the slider on release.
    player.scrubPressChanged(false, 0);
    QCOMPARE(player.positionMs(), 2200);
    QCOMPARE(positions.count(), 1);
    player.scrubMoved(false, 3100.7);
    QCOMPARE(player.positionMs(), 3101);
    QCOMPARE(positions.count(), 2);
    player.scrubPressChanged(true, 3101);
    player.scrubMoved(true, 4300);
    start(otherContext);
    QTRY_VERIFY(player.canSeek());
    player.scrubPressChanged(false, 4300);
    QCOMPARE(player.positionMs(), 0);
}

void PreviewPlayerTest::autoplayQueue() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath(u"autoplay.wav"_s);
    QByteArray error;
    QVERIFY2(
        iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.7"_s, path}, error),
        error.constData());
    const auto first = entry(path, u"first"_s);
    const auto last = entry(path, u"last"_s);
    PreviewSession player;
    QStringList events;
    connect(&player, &PreviewSession::mediaChanged, this, [&] {
        events.append(u"media:%1:%2"_s.arg(player.currentId()).arg(player.currentIndex()));
    });
    connect(&player, &PreviewSession::advanced, this,
            [&](int index) { events.append(u"reveal:%1"_s.arg(index)); });
    connect(&player, &PreviewSession::playbackEnded, this, [&] {
        QVERIFY(!player.playing());
        events.append(u"eof:%1:%2"_s.arg(player.currentId()).arg(player.currentIndex()));
    });
    player.setAutoplay(true);
    player.playFrom(context, {entry(scratch.filePath(u"missing.wav"_s)), last}, 0);
    QTRY_VERIFY(!player.errorText().isEmpty());
    QCOMPARE(events, QStringList{u"media:test-id:0"_s});
    events.clear();
    player.playFrom(context, {first, last}, 0);
    QTRY_VERIFY(player.canSeek());
    player.seek(player.durationMs());
    QTRY_VERIFY(!player.playing());
    QCOMPARE(events, QStringList{u"media:first:0"_s});
    events.clear();
    player.playFrom(context, {first, {}, first, last}, 0);
    QTRY_COMPARE(events, (QStringList{u"media:first:0"_s, u"eof:first:0"_s, u"media:first:2"_s,
                                      u"reveal:2"_s, u"eof:first:2"_s, u"media:last:3"_s,
                                      u"reveal:3"_s, u"eof:last:3"_s}));
    QVERIFY(!player.canGoNext());
    QCOMPARE(player.currentId(), last.id);
    QVERIFY(!player.playing());
}

void PreviewPlayerTest::eofAfterContextLoss_data() {
    QTest::addColumn<bool>("switchOnEof");
    QTest::newRow("hide-on-final-state") << false;
    QTest::newRow("switch-in-eof-observer") << true;
}

void PreviewPlayerTest::eofAfterContextLoss() {
    QFETCH(bool, switchOnEof);
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath(u"short.wav"_s);
    QByteArray error;
    QVERIFY2(
        iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.6"_s, path}, error),
        error.constData());
    const auto first = entry(path, u"first"_s);
    const auto second = entry(path, u"second"_s);
    const auto outside = entry(path, u"outside"_s);
    PreviewSession player;
    QSignalSpy ended(&player, &PreviewSession::playbackEnded);
    QSignalSpy advanced(&player, &PreviewSession::advanced);
    if (switchOnEof) {
        connect(&player, &PreviewSession::playbackEnded, this, [&] {
            player.playFrom(otherContext, {outside, second}, 0);
            player.pause();
        });
    } else {
        connect(&player, &PreviewSession::stateChanged, this, [&] {
            // Stop synchronously during the final snapshot, before it can emit EOF.
            if (player.positionMs() > 0 && !player.playing())
                player.contextHidden(context);
        });
    }
    player.setAutoplay(true);
    player.playFrom(context, {first, second}, 0);
    if (switchOnEof) {
        QTRY_COMPARE(ended.count(), 1);
        QCOMPARE(player.queueKey(), otherContext);
        QCOMPARE(player.currentId(), outside.id);
    } else {
        QTRY_VERIFY(player.source().isEmpty());
        QCOMPARE(ended.count(), 0);
    }
    QCOMPARE(advanced.count(), 0);
}

void PreviewPlayerTest::browserPreview() {
    if (!qEnvironmentVariableIsSet("IPUT_PREVIEW_TEST_BUS"))
        QSKIP("This test needs the private CTest bus.");
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto audio = scratch.filePath(u"sample.wav"_s);
    const auto video = scratch.filePath(u"sample.mp4"_s);
    QByteArray error;
    QVERIFY2(
        iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.6"_s, audio}, error),
        error.constData());
    QVERIFY2(iput::test::videoFixture(video, error), error.constData());

    qDBusRegisterMetaType<Rows>();
    qDBusRegisterMetaType<QList<QDBusObjectPath>>();
    const auto busName = u"preview-fixture"_s;
    auto bus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, busName);
    const auto cleanup = qScopeGuard([&] {
        bus.unregisterService(iput::dbus::Service);
        QDBusConnection::disconnectFromBus(busName);
    });
    FakeService daemon(bus);
    QVERIFY(daemon.setPreviewFiles(audio, video));
    QVERIFY(daemon.start(u"idle"_s));
    QVERIFY(bus.registerService(iput::dbus::Service));
    IPut::Client::ServiceConnection connection;
    AppSession app(connection);
    connection.start();
    DeviceHandle *device = nullptr;
    QTRY_VERIFY((device = app.selectedDevice(u"000A270021000001"_s)) && device->ready());
    PreviewPlayer adapter;
    auto &player = adapter.session();
    BrowserModel playlist, songs;
    playlist.setDefaultDevice(device);
    playlist.setLibrary(true);
    playlist.setPreview(&adapter);
    playlist.setPreviewVisible(true);
    playlist.selectView(u"playlists"_s);
    QTRY_VERIFY(playlist.loaded() && playlist.hasRows());
    const auto &playlists = playlist.browser().rows();
    auto group = std::find_if(playlists.cbegin(), playlists.cend(),
                              [](const auto &item) { return item.title == u"for Athena"_s; });
    QVERIFY(group != playlists.cend());
    playlist.act(BrowserModel::Open, int(group - playlists.cbegin()), group->id);
    QTRY_VERIFY(playlist.loaded() && playlist.inGroup());
    QCOMPARE(playlist.path().size(), 3);
    QCOMPARE(playlist.path().at(1).toMap().value(u"id"_s).toString(), u"playlists"_s);
    QCOMPARE(playlist.path().last().toMap().value(u"kind"_s).toString(), u"playlist"_s);
    QCOMPARE(playlist.pathTitle(), u"for Athena"_s);
    QVERIFY(playlist.canBack());
    QVERIFY(playlist.folderScope().isEmpty());
    const auto rows = playlist.browser().rows();
    QCOMPARE(rows.size(), 4);
    QVERIFY(rows[0].canPreview);
    QVERIFY(!rows[1].canPreview);
    QCOMPARE(rows[2].id, rows[0].id);
    QVERIFY(rows[3].canPreview && rows[3].video);

    QSignalSpy reveals(&playlist, &BrowserModel::revealPreview);
    player.setAutoplay(true);
    playlist.requestPreview(0, rows[3].id); // Stale delegate action must not start another row.
    QVERIFY(player.source().isEmpty());
    playlist.requestPreview(0, rows[0].id);
    QVERIFY(playlist.audioPreviewActive());
    QTRY_COMPARE(reveals.size(), 2);
    QCOMPARE(reveals, (QList<QVariantList>{{2}, {3}}));
    QVERIFY(playlist.videoPreviewActive());
    QVERIFY(!playlist.audioPreviewActive());
    QCOMPARE(playlist.previewBadgeDetails(), rows[3].needsInfoReason);
    QCOMPARE(playlist.previewActionText(), rows[3].add ? device->addText() : QString());
    const auto oldKey = player.queueKey();

    // Switch ownership to a different list playing the exact same file; hiding the old
    // list and closing its former video modal must not interrupt the new owner's audio.
    songs.setDefaultDevice(device);
    songs.setPreview(&adapter);
    songs.setPreviewVisible(true);
    songs.selectView(u"songs"_s);
    QTRY_VERIFY(songs.loaded() && songs.hasRows());
    const auto &tracks = songs.browser().rows();
    const auto song = std::find_if(tracks.cbegin(), tracks.cend(),
                                   [](const auto &item) { return item.canPreview; });
    QVERIFY(song != tracks.cend());
    const auto songIndex = int(song - tracks.cbegin());
    const auto songId = song->id;
    player.setAutoplay(false);
    playlist.requestPreview(0, rows[0].id);
    QCOMPARE(player.source(), audio);
    songs.requestPreview(songIndex, songId);
    QCOMPARE(player.source(), audio);
    QVERIFY(player.queueKey() != oldKey);
    QVERIFY(!playlist.videoPreviewActive());
    playlist.setPreviewVisible(false);
    playlist.closeVideoPreview();
    QVERIFY(!playlist.toggleAudioPreview());
    QVERIFY(songs.audioPreviewActive());
    songs.setPreviewVisible(false);
    QVERIFY(player.queueKey().isEmpty());
    songs.requestPreview(songIndex, songId);
    QVERIFY(player.queueKey().isEmpty());

    // A real browse refresh after Remove invalidates the active row without unlinking its file.
    songs.setPreviewVisible(true);
    songs.requestPreview(songIndex, songId);
    QVERIFY(songs.audioPreviewActive());
    songs.act(BrowserModel::Remove, songIndex, songId);
    QTRY_VERIFY(player.source().isEmpty());
    QVERIFY(QFile::exists(audio));

    songs.selectView(u"music-videos"_s);
    QTRY_VERIFY(songs.loaded() && songs.hasRows());
    const auto &updated = songs.browser().rows();
    const auto clip = std::find_if(updated.cbegin(), updated.cend(),
                                   [](const auto &item) { return item.video && item.canPreview; });
    QVERIFY(clip != updated.cend());
    const auto clipIndex = int(clip - updated.cbegin());
    const auto clipId = clip->id;
    songs.requestPreview(clipIndex, clipId);
    QVERIFY(songs.videoPreviewActive());
    songs.closeVideoPreview();
    QVERIFY(player.source().isEmpty());
    songs.requestPreview(clipIndex, clipId);
    QVERIFY(!songs.previewActionText().isEmpty());
    bool stopBeforeEdit = false;
    connect(&player, &PreviewSession::mediaChanged, &songs, [&] {
        if (player.source().isEmpty())
            stopBeforeEdit = !songs.editDraft()->active();
    });
    songs.activatePreviewAction();
    QVERIFY(stopBeforeEdit);
    QVERIFY(songs.editDraft()->active());
    QVERIFY(player.source().isEmpty());
}

void PreviewPlayerTest::replayWithoutDuration() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath(u"streaming.flac"_s);
    QProcess encoder;
    // Pipe output leaves the FLAC STREAMINFO sample count unset.
    encoder.setStandardOutputFile(path);
    encoder.start(u"ffmpeg"_s, {u"-nostdin"_s, u"-v"_s, u"error"_s, u"-f"_s, u"lavfi"_s, u"-i"_s,
                                u"sine=duration=0.7"_s, u"-f"_s, u"flac"_s, u"pipe:1"_s});
    QVERIFY(encoder.waitForFinished());
    QCOMPARE(encoder.exitStatus(), QProcess::NormalExit);
    QCOMPARE(encoder.exitCode(), 0);

    PreviewSession player;
    player.playFrom(context, {entry(path)}, 0);
    QTRY_VERIFY(player.playing() && player.decodedAudioFrames() > 0);
    QTRY_VERIFY(!player.playing());
    QCOMPARE(player.durationMs(), 0);
    QVERIFY(player.errorText().isEmpty());
    QVERIFY(player.positionMs() >= 600);
    player.togglePlayPause();
    QTRY_VERIFY_WITH_TIMEOUT(
        player.playing() && player.positionMs() > 0 && player.positionMs() < 600, 2000);
}

void PreviewPlayerTest::decodeVideo() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath(u"untitled.mp4"_s);
    QByteArray error;
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"testsrc2=s=160x120:r=24:d=3"_s,
                                 u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=3"_s, u"-c:v"_s,
                                 u"libx264"_s, u"-c:a"_s, u"aac"_s, path},
                                error),
             error.constData());
    PreviewPlayer adapter;
    auto &player = adapter.session();
    VideoSurface surface;
    surface.setWidth(320);
    surface.setHeight(180);
    surface.setPlayer(&adapter);
    auto video = entry(path);
    video.title = u"untitled"_s;
    video.sizeText = u"85 KB"_s;
    video.badge = u"Missing title"_s;
    video.video = true;
    player.playFrom(context, {video}, 0);
    QTRY_VERIFY(player.playing());
    QTRY_VERIFY(!player.frame().isNull());
    QCOMPARE(player.title(), u"untitled.mp4"_s);
    QCOMPARE(player.badgeText(), u"Missing title"_s);
    QCOMPARE(player.metaLine(), u"160x120 \u00b7 0:03 \u00b7 85 KB"_s);
    QCOMPARE(player.frame().size, QSize(160, 120));
    QVERIFY(player.frame().bytesPerLine >= 160 * 4);
    QCOMPARE(player.frame().bytesPerLine % 64, 0);
    const auto firstFrame = player.frame().pixels;
    QTRY_VERIFY(player.positionMs() > 150 && player.frame().pixels != firstFrame);
    QImage image(320, 180, QImage::Format_RGB32);
    image.fill(Qt::black);
    {
        QPainter painter(&image);
        surface.paint(&painter);
    }
    QCOMPARE(image.pixelColor(15, 90), QColor(Qt::black));
    QCOMPARE(image.pixelColor(305, 90), QColor(Qt::black));
    QVERIFY(image.pixelColor(160, 75) != QColor(Qt::black));
    player.togglePlayPause();
    QVERIFY(!player.playing());
    const auto beforeSeek = player.frame().pixels;
    player.seek(1800);
    QTRY_VERIFY(player.frame().pixels != beforeSeek);
    QCOMPARE(player.positionMs(), 1800);
    QVERIFY(!player.playing());
    QVERIFY(player.errorText().isEmpty());
    player.stop();
    QVERIFY(player.source().isEmpty());
    QVERIFY(player.frame().isNull());
}

void PreviewPlayerTest::midStreamReconfigure() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto append = [&](const QString &output, const QStringList &paths) {
        QFile destination(output);
        if (!destination.open(QIODevice::WriteOnly))
            return false;
        for (const auto &path : paths) {
            QFile source(path);
            if (!source.open(QIODevice::ReadOnly) || destination.write(source.readAll()) < 0)
                return false;
        }
        return true;
    };

    const auto firstVideo = scratch.filePath(u"change-a.ts"_s);
    const auto secondVideo = scratch.filePath(u"change-b.ts"_s);
    const auto videoChange = scratch.filePath(u"video-change.ts"_s);
    QByteArray error;
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"testsrc=s=176x144:r=10:d=0.35"_s,
                                 u"-c:v"_s, u"mpeg2video"_s, u"-pix_fmt"_s, u"yuv420p"_s, u"-f"_s,
                                 u"mpegts"_s, firstVideo},
                                error),
             error.constData());
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"testsrc=s=352x288:r=10:d=0.35"_s,
                                 u"-c:v"_s, u"mpeg2video"_s, u"-pix_fmt"_s, u"yuv422p"_s, u"-f"_s,
                                 u"mpegts"_s, secondVideo},
                                error),
             error.constData());
    QVERIFY(append(videoChange, {firstVideo, secondVideo}));

    PreviewSession player;
    bool sawSmall = false, sawLarge = false;
    connect(&player, &PreviewSession::frameChanged, this, [&] {
        if (player.frame().size == QSize(176, 144))
            sawSmall = true;
        if (player.frame().size == QSize(352, 288))
            sawLarge = true;
    });
    auto movie = entry(videoChange);
    movie.video = true;
    player.playFrom(context, {movie}, 0);
    QTRY_VERIFY_WITH_TIMEOUT(player.playing(), 15000);
    QTRY_VERIFY_WITH_TIMEOUT(sawSmall && sawLarge, 15000);
    QTRY_VERIFY_WITH_TIMEOUT(!player.playing(), 15000);
    QVERIFY2(player.errorText().isEmpty(), qPrintable(player.errorText()));

    if (qEnvironmentVariable("SDL_AUDIODRIVER") != u"dummy"_s)
        return;
    const auto firstAudio = scratch.filePath(u"audio-a.ts"_s);
    const auto secondAudio = scratch.filePath(u"audio-b.ts"_s);
    const auto audioChange = scratch.filePath(u"audio-change.ts"_s);
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s,
                                 u"sine=frequency=440:sample_rate=44100:duration=0.35"_s, u"-ac"_s,
                                 u"2"_s, u"-c:a"_s, u"aac"_s, u"-f"_s, u"mpegts"_s, firstAudio},
                                error),
             error.constData());
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s,
                                 u"sine=frequency=880:sample_rate=22050:duration=1.0"_s, u"-ac"_s,
                                 u"1"_s, u"-c:a"_s, u"aac"_s, u"-f"_s, u"mpegts"_s, secondAudio},
                                error),
             error.constData());
    QVERIFY(append(audioChange, {firstAudio, secondAudio}));

    const auto decodedFrames = [&](const QString &path) -> quint64 {
        PreviewSession player;
        player.playFrom(context, {entry(path)}, 0);
        if (!QTest::qWaitFor([&] { return player.playing(); }, 15000))
            return 0;
        if (!QTest::qWaitFor([&] { return !player.playing(); }, 15000))
            return 0;
        if (!player.errorText().isEmpty())
            return 0;
        return player.decodedAudioFrames();
    };
    const auto firstFrames = decodedFrames(firstAudio);
    const auto secondFrames = decodedFrames(secondAudio);
    // Each count is a decoded AAC AVFrame (1024 samples), not a PCM sample frame:
    // the segments hold 15435 and 22050 PCM sample frames respectively.
    QVERIFY(firstFrames > 0 && firstFrames < 100);
    QVERIFY(secondFrames > 0 && secondFrames < 100);

    PreviewSession audioPlayer;
    audioPlayer.playFrom(context, {entry(audioChange)}, 0);
    QTRY_VERIFY_WITH_TIMEOUT(audioPlayer.playing(), 15000);
    QTRY_VERIFY_WITH_TIMEOUT(audioPlayer.decodedAudioFrames() > 0, 15000);
    QTRY_VERIFY_WITH_TIMEOUT(!audioPlayer.playing(), 15000);
    QVERIFY2(audioPlayer.errorText().isEmpty(), qPrintable(audioPlayer.errorText()));
    // The count proves the second segment was decoded: the first segment alone
    // cannot reach it.
    QVERIFY(audioPlayer.decodedAudioFrames() > firstFrames);
    QVERIFY(audioPlayer.decodedAudioFrames() >= firstFrames + secondFrames - 1);
}

void PreviewPlayerTest::publishedFrameStaysImmutableDuringDecode() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath(u"changing-frames.mkv"_s);
    QByteArray error;
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"testsrc2=s=160x120:r=10:d=0.8"_s,
                                 u"-c:v"_s, u"ffv1"_s, path},
                                error),
             error.constData());
    PreviewSession player;
    auto video = entry(path);
    video.video = true;
    player.playFrom(context, {video}, 0);
    QTRY_VERIFY_WITH_TIMEOUT(!player.frame().isNull(), 15000);
    PreviewFrame first = player.frame();
    QVERIFY(!first.pixels.isEmpty());
    const AlignedBytes rendererRetained = first.pixels;
    const QByteArray bytes(first.pixels.constData(), int(first.pixels.size()));
    QVERIFY(first.pixels.data() == nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(!player.frame().isNull() &&
                                 player.frame().pixels.constData() != first.pixels.constData(),
                             15000);
    QCOMPARE(QByteArray(first.pixels.constData(), int(first.pixels.size())), bytes);
    QCOMPARE(rendererRetained.constData(), first.pixels.constData());
    QCOMPARE(rendererRetained.size(), first.pixels.size());
    QVERIFY(first.pixels.data() == nullptr);
    QVERIFY(player.errorText().isEmpty());
    player.stop();
}

void PreviewPlayerTest::publishedFrameRetainedAtEof() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath(u"short-frames.mkv"_s);
    QByteArray error;
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"testsrc2=s=160x120:r=10:d=0.2"_s,
                                 u"-c:v"_s, u"ffv1"_s, path},
                                error),
             error.constData());
    PreviewSession player;
    auto video = entry(path);
    video.video = true;
    QSignalSpy ended(&player, &PreviewSession::playbackEnded);
    player.playFrom(context, {video}, 0);
    QTRY_COMPARE_WITH_TIMEOUT(ended.count(), 1, 15000);
    QVERIFY(!player.playing());
    QVERIFY2(player.errorText().isEmpty(), qPrintable(player.errorText()));
    QVERIFY(!player.frame().isNull());
    QCOMPARE(player.frame().size, QSize(160, 120));
    QVERIFY(!player.frame().pixels.isEmpty());
}

bool PreviewPlayerTest::makeEofFixture(QByteArray &error) {
    const auto path = m_eofScratch.filePath(u"eof.mp4"_s);
    if (QFile::exists(path))
        return true;
    // The audio outlasts the last video frame, as it can in real MP4 files.
    return m_eofScratch.isValid() &&
           iput::test::ffmpeg(
               {u"-f"_s,      u"lavfi"_s,     u"-i"_s,         u"testsrc2=s=1920x1080:r=10:d=9.6"_s,
                u"-f"_s,      u"lavfi"_s,     u"-i"_s,         u"sine=duration=10"_s,
                u"-c:v"_s,    u"libx264"_s,   u"-threads:v"_s, u"2"_s,
                u"-preset"_s, u"ultrafast"_s, u"-g"_s,         u"20"_s,
                u"-bf"_s,     u"2"_s,         u"-pix_fmt"_s,   u"yuv420p"_s,
                u"-c:a"_s,    u"aac"_s,       u"-movflags"_s,  u"+faststart"_s,
                path},
               error);
}

void PreviewPlayerTest::videoEofTransitions_data() {
    QTest::addColumn<QString>("transition");
    for (const auto *name : {"natural", "exact-end", "paused-exact-end", "last-gop", "video-tail",
                             "replay", "infinity", "autoplay", "seek-after-drain"})
        QTest::newRow(name) << QString::fromLatin1(name);
}

void PreviewPlayerTest::videoEofTransitions() {
    QFETCH(QString, transition);
    QByteArray error;
    QVERIFY2(makeEofFixture(error), error.constData());
    auto first = entry(m_eofScratch.filePath(u"eof.mp4"_s), u"first"_s);
    first.video = true;
    auto second = first;
    second.id = u"second"_s;
    second.durationMs = 10000;
    PreviewSession player;
    QSignalSpy ended(&player, &PreviewSession::playbackEnded);
    QSignalSpy advanced(&player, &PreviewSession::advanced);
    QStringList errors;
    connect(&player, &PreviewSession::stateChanged, this, [&] {
        if (!player.errorText().isEmpty())
            errors.append(player.errorText());
    });
    // The Infinity control is Autoplay, not a separate repeat mode.
    const bool autoplay = transition == u"autoplay";
    connect(&player, &PreviewSession::advanced, this,
            [&](int) { player.seek(player.durationMs() - 1000); });
    player.setAutoplay(autoplay || transition == u"infinity");
    player.playFrom(context,
                    autoplay ? QList<PreviewEntry>{first, second} : QList<PreviewEntry>{first}, 0);
    QTRY_VERIFY_WITH_TIMEOUT(!player.frame().isNull() || !player.errorText().isEmpty(), 15000);
    QVERIFY2(player.errorText().isEmpty(), qPrintable(player.errorText()));
    const auto retained = player.frame().pixels;
    const bool seekToEnd = transition.endsWith(u"exact-end"_s);
    if (transition == u"paused-exact-end")
        player.pause();
    if (transition != u"natural") {
        player.seek(seekToEnd                     ? player.durationMs()
                    : transition == u"video-tail" ? player.durationMs() - 100
                                                  : player.durationMs() - 1000);
    }
    QTRY_VERIFY_WITH_TIMEOUT(PreviewSessionTestAccess::ended(player) || !errors.isEmpty(), 15000);
    QVERIFY2(errors.isEmpty(), qPrintable(errors.join(u", "_s)));
    QVERIFY(!player.loading());
    QVERIFY(!player.playing());
    QCOMPARE(player.positionMs(), player.durationMs());
    QVERIFY(!player.frame().isNull());
    if (transition == u"video-tail")
        QCOMPARE(player.frame().pixels.constData(), retained.constData());
    QCOMPARE(ended.count(), seekToEnd ? 0 : autoplay ? 2 : 1);
    QCOMPARE(advanced.count(), autoplay ? 1 : 0);
    QCOMPARE(player.currentId(), autoplay ? second.id : first.id);

    if (transition == u"replay" || seekToEnd || transition == u"video-tail") {
        player.play();
        QTRY_VERIFY_WITH_TIMEOUT(
            player.playing() && player.positionMs() > 0 && player.positionMs() < 1000, 15000);
        QVERIFY(player.errorText().isEmpty());
        QVERIFY(!player.frame().isNull());
    } else if (transition == u"seek-after-drain") {
        player.seek(player.durationMs() - 1000);
        player.play();
        QTRY_VERIFY_WITH_TIMEOUT(player.playing(), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(ended.count(), 2, 15000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(u", "_s)));
    }
    player.stop();
}

void PreviewPlayerTest::corruptVideoErrors() {
    QByteArray error;
    QVERIFY2(makeEofFixture(error), error.constData());
    QFile original(m_eofScratch.filePath(u"eof.mp4"_s));
    QVERIFY(original.open(QIODevice::ReadOnly));
    auto bytes = original.readAll();
    const auto payload = bytes.indexOf("mdat");
    QVERIFY(payload > 0);
    // Keep the container and codec headers readable, but corrupt every media packet.
    std::fill(bytes.begin() + payload + 4, bytes.end(), '\0');
    const auto path = m_eofScratch.filePath(u"corrupt.mp4"_s);
    QFile damaged(path);
    QVERIFY(damaged.open(QIODevice::WriteOnly));
    QCOMPARE(damaged.write(bytes), bytes.size());
    damaged.close();
    auto video = entry(path);
    video.video = true;
    PreviewSession player;
    QSignalSpy ended(&player, &PreviewSession::playbackEnded);
    QTest::ignoreMessage(QtWarningMsg,
                         QRegularExpression(u"^iput preview: avcodec_(send_packet|receive_frame)"
                                            "\\((video|audio)\\) failed: "
                                            "Invalid data found when processing input "
                                            "\\(-1094995529\\)$"_s));
    player.playFrom(context, {video}, 0);
    QTRY_VERIFY_WITH_TIMEOUT(!player.errorText().isEmpty(), 15000);
    QCOMPARE(player.errorText(), u"Could not decode this file"_s);
    QVERIFY(!player.playing());
    QCOMPARE(ended.count(), 0);
}

void PreviewPlayerTest::emptyVideoErrors() {
    // A valid IVF header identifies VP8, but there are no packets or frames.
    const auto path = m_eofScratch.filePath(u"empty.ivf"_s);
    QFile empty(path);
    QVERIFY(empty.open(QIODevice::WriteOnly));
    const auto header =
        QByteArray::fromHex("444b49460000200056503830a00078000a000000010000000000000000000000");
    QCOMPARE(empty.write(header), header.size());
    empty.close();
    auto video = entry(path);
    video.video = true;
    PreviewSession player;
    QTest::ignoreMessage(QtWarningMsg, "iput preview: EOF without a decoded frame failed: "
                                       "Invalid data found when processing input (-1094995529)");
    player.playFrom(context, {video}, 0);
    QTRY_COMPARE_WITH_TIMEOUT(player.errorText(), u"Could not decode this file"_s, 15000);
    QVERIFY(!player.playing());
}

void PreviewPlayerTest::downscaledAndUnscaledVideo() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    struct Case {
        QSize source;
        QSize output;
    };
    for (const auto &item :
         {Case{QSize(1920, 1080), QSize(1280, 720)}, Case{QSize(1280, 720), QSize(1280, 720)}}) {
        const auto path = scratch.filePath(
            u"video-%1x%2.mp4"_s.arg(item.source.width()).arg(item.source.height()));
        QByteArray error;
        QVERIFY2(iput::test::ffmpeg({u"-f"_s,
                                     u"lavfi"_s,
                                     u"-i"_s,
                                     u"testsrc2=size=%1x%2:rate=10:d=0.6"_s.arg(item.source.width())
                                         .arg(item.source.height()),
                                     u"-f"_s,
                                     u"lavfi"_s,
                                     u"-i"_s,
                                     u"sine=frequency=440:sample_rate=44100:duration=0.6"_s,
                                     u"-c:v"_s,
                                     u"libx264"_s,
                                     u"-threads:v"_s,
                                     u"2"_s,
                                     u"-pix_fmt"_s,
                                     u"yuv420p"_s,
                                     u"-preset"_s,
                                     u"ultrafast"_s,
                                     u"-c:a"_s,
                                     u"aac"_s,
                                     u"-ac"_s,
                                     u"2"_s,
                                     u"-movflags"_s,
                                     u"+faststart"_s,
                                     path},
                                    error),
                 error.constData());
        PreviewSession player;
        auto video = entry(path);
        video.video = true;
        player.playFrom(context, {video}, 0);
        QTRY_VERIFY_WITH_TIMEOUT(!player.loading(), 15000);
        QVERIFY2(player.errorText().isEmpty(), qPrintable(player.errorText()));
        QTRY_VERIFY_WITH_TIMEOUT(!player.frame().isNull(), 15000);
        QCOMPARE(player.frame().size, item.output);
        player.stop();
    }
}

void PreviewPlayerTest::paddedFrameRows() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    for (const auto &size : {QSize(17, 13), QSize(641, 361), QSize(641, 480)}) {
        const auto path =
            scratch.filePath(u"padded-%1x%2.mkv"_s.arg(size.width()).arg(size.height()));
        QByteArray error;
        QVERIFY2(iput::test::ffmpeg(
                     {u"-f"_s, u"lavfi"_s, u"-i"_s,
                      u"testsrc=s=%1x%2:r=10:d=0.4"_s.arg(size.width()).arg(size.height()),
                      u"-c:v"_s, u"ffv1"_s, u"-pix_fmt"_s, u"yuv444p"_s, path},
                     error),
                 error.constData());
        PreviewPlayer adapter;
        auto &player = adapter.session();
        VideoSurface surface;
        surface.setWidth(size.width());
        surface.setHeight(size.height());
        surface.setPlayer(&adapter);
        auto video = entry(path);
        video.video = true;
        player.playFrom(context, {video}, 0);
        QTRY_VERIFY_WITH_TIMEOUT(!player.loading(), 15000);
        QVERIFY2(player.errorText().isEmpty(), qPrintable(player.errorText()));
        QTRY_VERIFY_WITH_TIMEOUT(!player.frame().isNull(), 15000);
        const auto &frame = player.frame();
        QCOMPARE(frame.size, size);
        QVERIFY(frame.bytesPerLine >= size.width() * 4);
        QCOMPARE(frame.bytesPerLine % 64, 0);
        QVERIFY(frame.bytesPerLine > size.width() * 4);
        QImage reference(reinterpret_cast<const uchar *>(frame.pixels.constData()), size.width(),
                         size.height(), frame.bytesPerLine, QImage::Format_RGB32);
        QVERIFY(reference.pixelColor(0, 0) != reference.pixelColor(0, size.height() - 1) ||
                reference.pixelColor(0, 0) != reference.pixelColor(size.width() - 1, 0));
        QImage canvas(size, QImage::Format_RGB32);
        canvas.fill(Qt::black);
        {
            QPainter painter(&canvas);
            surface.paint(&painter);
        }
        for (int y = 0; y < size.height(); ++y) {
            for (int x = 0; x < size.width(); ++x) {
                if (canvas.pixel(x, y) != reference.pixel(x, y))
                    QFAIL(qPrintable(
                        u"row mismatch at %1,%2 for width %3"_s.arg(x).arg(y).arg(size.width())));
            }
        }
        player.stop();
    }
}

void PreviewPlayerTest::audioFirstVideo() {
    if (qEnvironmentVariable("SDL_AUDIODRIVER") != u"dummy"_s)
        QSKIP("This preroll case needs a real audio queue (SDL dummy output).");
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath(u"audio-first.mp4"_s);
    QByteArray error;
    QVERIFY2(iput::test::ffmpeg({u"-f"_s,
                                 u"lavfi"_s,
                                 u"-i"_s,
                                 u"sine=duration=8"_s,
                                 u"-itsoffset"_s,
                                 u"5"_s,
                                 u"-f"_s,
                                 u"lavfi"_s,
                                 u"-i"_s,
                                 u"testsrc2=s=160x120:r=10:d=3"_s,
                                 u"-map"_s,
                                 u"0:a"_s,
                                 u"-map"_s,
                                 u"1:v"_s,
                                 u"-c:a"_s,
                                 u"aac"_s,
                                 u"-c:v"_s,
                                 u"libx264"_s,
                                 u"-bf"_s,
                                 u"0"_s,
                                 path},
                                error),
             error.constData());
    PreviewPlayer adapter;
    auto &player = adapter.session();
    VideoSurface surface;
    surface.setWidth(160);
    surface.setHeight(120);
    surface.setPlayer(&adapter);
    auto video = entry(path);
    video.video = true;
    player.playFrom(context, {video}, 0);
    QTRY_VERIFY(player.playing() && !player.loading() && player.positionMs() > 150);
    QVERIFY(player.frame().isNull());
    QTRY_VERIFY_WITH_TIMEOUT(!player.frame().isNull(), 7000);
    QImage image(160, 120, QImage::Format_RGB32);
    image.fill(Qt::black);
    {
        QPainter painter(&image);
        surface.paint(&painter);
    }
    QVERIFY(image.pixelColor(80, 50) != QColor(Qt::black));
    player.pause();
    player.seek(1200); // Seek back across the gap with no video packets.
    QCOMPARE(player.positionMs(), 1200);
    QVERIFY(!player.playing());
    player.play();
    QTRY_VERIFY(player.playing() && player.positionMs() > 1350);
    QVERIFY(player.errorText().isEmpty());
}

void PreviewPlayerTest::missingAudioOutput() {
    if (qEnvironmentVariable("SDL_AUDIODRIVER") != u"no-audio-device"_s)
        QSKIP("This case forces SDL initialization to fail in a separate process.");
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto song = scratch.filePath(u"song.wav"_s);
    const auto movie = scratch.filePath(u"movie.mp4"_s);
    QByteArray error;
    QVERIFY2(
        iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.4"_s, song}, error),
        error.constData());
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=3"_s, u"-f"_s,
                                 u"lavfi"_s, u"-i"_s, u"testsrc2=s=160x120:r=10:d=3"_s, u"-c:a"_s,
                                 u"aac"_s, u"-c:v"_s, u"libx264"_s, movie},
                                error),
             error.constData());
    PreviewSession player;
    QSignalSpy ended(&player, &PreviewSession::playbackEnded);
    QSignalSpy advanced(&player, &PreviewSession::advanced);
    auto video = entry(movie, u"video"_s);
    video.video = true;
    player.setAutoplay(true);
    player.playFrom(context, {entry(song), video}, 0);
    QTRY_VERIFY(!player.loading());
    const auto errorPrefix = u"No audio output is available: "_s;
    QVERIFY(player.errorText().startsWith(errorPrefix));
    QVERIFY(player.errorText().size() > errorPrefix.size());
    QVERIFY(!player.audioAvailable());
    QCOMPARE(player.audioUnavailableReason(), u"No audio output is available"_s);
    QVERIFY(!player.playing());
    QTest::qWait(500); // Observe beyond the short song's natural end.
    QCOMPARE(player.positionMs(), 0);
    QCOMPARE(player.currentIndex(), 0);
    QCOMPARE(ended.size(), 0);
    QCOMPARE(advanced.size(), 0);
    player.playFrom(context, {video}, 0);
    QTRY_VERIFY(player.playing() && player.positionMs() > 150 && !player.frame().isNull());
    QVERIFY(player.errorText().isEmpty());
    QVERIFY(!player.audioAvailable());
    QCOMPARE(player.audioUnavailableReason(), u"No audio output is available"_s);
}

void PreviewPlayerTest::missingFile() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    PreviewSession player;
    auto video = entry(scratch.filePath(u"missing.mp4"_s));
    video.video = true;
    player.playFrom(context, {video}, 0);
    QTRY_VERIFY(!player.loading());
    QVERIFY(!player.errorText().isEmpty());
    QVERIFY(!player.playing());
}

void PreviewPlayerTest::missingSourceRule() {
    QCOMPARE(missingSourceAction(false, false), MissingSourceAction::Stop);
    QCOMPARE(missingSourceAction(true, false), MissingSourceAction::Wait);
    QCOMPARE(missingSourceAction(false, true), MissingSourceAction::KeepError);
    QCOMPARE(missingSourceAction(true, true), MissingSourceAction::KeepError);
}

void PreviewPlayerTest::removedBeforeWatch_data() {
    QTest::addColumn<bool>("loading");
    QTest::newRow("playing") << false;
    QTest::newRow("loading") << true;
}

void PreviewPlayerTest::removedBeforeWatch() {
    QFETCH(bool, loading);
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath(u"removed.wav"_s);
    const auto replacement = scratch.filePath(u"replacement.wav"_s);
    QByteArray error;
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=2"_s, path}, error),
             error.constData());
    QVERIFY(QFile::copy(path, replacement));
    const auto watchGate = std::make_shared<OpenGate>();
    const auto openGate = std::make_shared<OpenGate>(std::chrono::seconds(30));
    const auto release = qScopeGuard([&] {
        watchGate->release();
        openGate->release();
    });
    PreviewSession player(nullptr,
                          [openGate, loading](const QString &source) -> std::unique_ptr<QFile> {
                              if (loading)
                                  return std::make_unique<GatedOpenFile>(source, openGate);
                              return std::make_unique<QFile>(source);
                          });
    PreviewSessionTestAccess::holdWatch(player, watchGate);
    const auto looks = std::make_shared<OpenGate>();
    looks->release();
    PreviewSessionTestAccess::holdLook(player, looks);
    QStringList events;
    int stops = 0;
    const auto recordStateTransition = [&] {
        const auto state = player.source().isEmpty() ? u"stopped"_s
                           : player.loading()        ? u"loading"_s
                                                     : u"ready"_s;
        if (state == u"stopped"_s)
            ++stops;
        if (events.isEmpty() || events.last() != state)
            events.append(state);
    };
    connect(&player, &PreviewSession::stateChanged, &player, recordStateTransition);
    player.playFrom(context, {entry(path)}, 0);
    QVERIFY(watchGate->waitEntered(1));
    if (loading) {
        QVERIFY(openGate->waitEntered(1));
        QVERIFY(player.loading());
    } else {
        QTRY_VERIFY(player.playing());
    }
    QVERIFY(QFile::remove(path));
    watchGate->release();
    bool lookedWhileLoading = false;
    if (loading) {
        lookedWhileLoading = looks->waitEntered(1);
        QCOMPARE(player.source(), path);
        QVERIFY(player.loading());
        QCOMPARE(events, QStringList{u"loading"_s});
        openGate->release();
    }
    QTRY_VERIFY(player.source().isEmpty());
    QVERIFY(!player.playing());
    if (loading)
        QVERIFY(lookedWhileLoading);
    qInfo() << "removedBeforeWatch state transitions:" << events;
    QCOMPARE(events, (QStringList{u"loading"_s, u"ready"_s, u"stopped"_s}));
    QCOMPARE(stops, 1);
    // A missing path belongs only to its old playback request.
    player.playFrom(context, {entry(replacement)}, 0);
    QTRY_VERIFY(player.playing());
    player.stop();
}

void PreviewPlayerTest::missingBeforeWatch_data() {
    QTest::addColumn<bool>("loading");
    QTest::newRow("error-before-watch") << false;
    QTest::newRow("watch-before-error") << true;
}

void PreviewPlayerTest::missingBeforeWatch() {
    QFETCH(bool, loading);
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath(u"never-existed.wav"_s);
    const auto watchGate = std::make_shared<OpenGate>();
    const auto openGate = std::make_shared<OpenGate>();
    const auto release = qScopeGuard([&] {
        watchGate->release();
        openGate->release();
    });
    PreviewSession player(nullptr, [openGate, loading](const QString &source) {
        if (loading)
            openGate->wait();
        return std::make_unique<QFile>(source);
    });
    PreviewSessionTestAccess::holdWatch(player, watchGate);
    const auto looks = std::make_shared<OpenGate>();
    looks->release();
    PreviewSessionTestAccess::holdLook(player, looks);
    player.playFrom(context, {entry(path)}, 0);
    QVERIFY(watchGate->waitEntered(1));
    if (loading)
        QVERIFY(openGate->waitEntered(1));
    else
        QTRY_VERIFY(!player.errorText().isEmpty());
    watchGate->release();
    QVERIFY(looks->waitEntered(1));
    if (loading) {
        QVERIFY(player.loading());
        QCOMPARE(player.source(), path);
        openGate->release();
    }
    QTRY_VERIFY(!player.loading());
    QVERIFY(!player.errorText().isEmpty());
    QCOMPARE(player.source(), path);
    QVERIFY(!player.playing());
}

void PreviewPlayerTest::restoredBeforeOpen_data() {
    QTest::addColumn<bool>("directoryMissing");
    QTest::newRow("file") << false;
    QTest::newRow("file-and-directory") << true;
}

void PreviewPlayerTest::restoredBeforeOpen() {
    QFETCH(bool, directoryMissing);
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto original = scratch.filePath(u"original.wav"_s);
    QByteArray error;
    QVERIFY2(
        iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=30"_s, original}, error),
        error.constData());
    const auto directory = scratch.filePath(u"music"_s);
    if (!directoryMissing)
        QVERIFY(QDir().mkpath(directory));
    const auto path = directory + u"/restored.wav"_s;
    const auto openGate = std::make_shared<OpenGate>(std::chrono::seconds(30));
    const auto release = qScopeGuard([&] { openGate->release(); });
    PreviewSession player(nullptr, [openGate](const QString &source) {
        openGate->wait();
        return std::make_unique<QFile>(source);
    });
    const auto looks = std::make_shared<OpenGate>();
    looks->release();
    PreviewSessionTestAccess::holdLook(player, looks);
    player.playFrom(context, {entry(path)}, 0);
    QVERIFY(openGate->waitEntered(1));
    QVERIFY(looks->waitEntered(1));
    QVERIFY(player.loading());

    // The worker opens the restored file, so the absence seen earlier is outdated.
    // One rename: the directory never changes while the file is still absent.
    QVERIFY(QDir().mkpath(directory));
    QVERIFY(QFile::rename(original, path));
    openGate->release();
    QTRY_VERIFY(!player.loading());
    QCOMPARE(player.source(), path);
    QVERIFY(player.errorText().isEmpty());
    QTRY_VERIFY(player.positionMs() > 0);
    QVERIFY(player.playing());

    // A removal after the open still stops it.
    QVERIFY(QFile::remove(path));
    QTRY_VERIFY(player.source().isEmpty());
    QVERIFY(!player.playing());
}

void PreviewPlayerTest::heldWatchOutlivesSession() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto gate = std::make_shared<OpenGate>();
    const auto release = qScopeGuard([&] { gate->release(); });
    auto player = std::make_unique<PreviewSession>();
    PreviewSessionTestAccess::holdWatch(*player, gate);
    player->playFrom(context, {entry(scratch.filePath(u"missing.wav"_s))}, 0);
    QVERIFY(gate->waitEntered(1));
    const auto cancellation = PreviewSessionTestAccess::watchCancellation(*player);
    player.reset();
    QVERIFY(!cancellation.expired());
    gate->release();
    QTRY_VERIFY(cancellation.expired());
}

void PreviewPlayerTest::cancelledWatchDoesNotStopReplacement() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath(u"replacement.wav"_s);
    QByteArray error;
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=2"_s, path}, error),
             error.constData());
    const auto gate = std::make_shared<OpenGate>();
    const auto release = qScopeGuard([&] { gate->release(); });
    PreviewSession player;
    PreviewSessionTestAccess::holdWatch(player, gate);
    player.playFrom(context, {entry(scratch.filePath(u"missing.wav"_s))}, 0);
    QVERIFY(gate->waitEntered(1));
    const auto cancellation = PreviewSessionTestAccess::watchCancellation(player);
    player.playFrom(otherContext, {entry(path)}, 0);
    QVERIFY(gate->waitEntered(2));
    QTRY_VERIFY(player.playing());
    gate->release();
    QTRY_VERIFY(cancellation.expired());
    // The old watch and its queued callbacks cannot invalidate the new request.
    QTRY_VERIFY(player.positionMs() > 0);
    QCOMPARE(player.source(), path);
    player.stop();
}

void PreviewPlayerTest::throwingOpenIsContained() {
    PreviewSession player(nullptr, [](const QString &) -> std::unique_ptr<QFile> {
        throw std::runtime_error("opener failed");
    });
    player.playFrom(context, {entry(u"/nonexistent/file.wav"_s)}, 0);
    QTRY_VERIFY_WITH_TIMEOUT(!player.loading(), 5000);
    QVERIFY(!player.errorText().isEmpty());
    QVERIFY(!player.playing());
}

void PreviewPlayerTest::retryFailedPreview() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath(u"sine.wav"_s);
    PreviewSession player;
    auto song = entry(path);
    song.title = u"A Song"_s;
    song.artist = u"Artist"_s;
    player.playFrom(context, {song}, 0);
    QTRY_VERIFY(!player.loading());
    QVERIFY(!player.errorText().isEmpty());

    QByteArray error;
    QVERIFY2(
        iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=2.4"_s, path}, error),
        error.constData());
    QCOMPARE(player.source(), path);
    player.togglePlayPause();
    QTRY_VERIFY(player.playing() && player.decodedAudioFrames() > 0);
    QVERIFY(player.errorText().isEmpty());
    QCOMPARE(player.title(), u"A Song"_s);
    QCOMPARE(player.subtitle(), u"Artist"_s);
}

QTEST_MAIN(PreviewPlayerTest)
#include "tst_preview_player.moc"
