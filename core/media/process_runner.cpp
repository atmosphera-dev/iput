// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/process_runner.h"
#include "files/media_generation.h"

#include <QDeadlineTimer>
#include <QHash>
#include <QMutex>
#include <QProcess>
#include <QScopeGuard>
#include <QStandardPaths>

using namespace Qt::StringLiterals;

namespace iput::core {
namespace {

int waitSlice(const QDeadlineTimer &deadline) {
    return int(qMin<qint64>(50, deadline.remainingTime()));
}

void reap(QProcess &process, int graceMs) {
    if (process.state() == QProcess::NotRunning)
        return;
    process.terminate();
    if (!process.waitForFinished(graceMs) && process.state() != QProcess::NotRunning) {
        process.kill();
        process.waitForFinished(-1);
    }
}

struct Stream {
    const ProcessOutput &mode;
    QByteArray bytes;

    ProcessStatus consumeLines(QByteArrayView incoming) {
        while (!incoming.isEmpty()) {
            const auto end = incoming.indexOf('\n');
            const auto length = end < 0 ? incoming.size() : end;
            if (length > mode.limit - bytes.size())
                return ProcessStatus::OutputTooLarge;
            bytes.append(incoming.first(length));
            if (end < 0)
                break;
            if (const auto result = mode.onLine(bytes); result != ProcessStatus::Ok)
                return result;
            bytes.clear();
            incoming = incoming.sliced(length + 1);
        }
        return ProcessStatus::Ok;
    }

    ProcessStatus consume(QByteArray incoming) {
        using enum ProcessOutput::Mode;
        if (mode.mode == Tail) {
            if (incoming.size() >= mode.limit)
                bytes = incoming.last(mode.limit);
            else {
                bytes.remove(0, qMax<qsizetype>(0, bytes.size() + incoming.size() - mode.limit));
                bytes += incoming;
            }
        } else if (mode.mode == Collect) {
            if (incoming.size() > mode.limit - bytes.size())
                return ProcessStatus::OutputTooLarge;
            bytes += incoming;
        } else
            return consumeLines(incoming);
        return ProcessStatus::Ok;
    }

    ProcessStatus finish() {
        if (mode.mode != ProcessOutput::Mode::Lines || bytes.isEmpty())
            return ProcessStatus::Ok;
        return mode.onLine(std::exchange(bytes, {}));
    }

    QByteArray captured() {
        return mode.mode == ProcessOutput::Mode::Lines ? QByteArray{} : std::move(bytes);
    }
};

constexpr qint64 outputChunkBytes = 16 * 1024;

struct DrainResult {
    ProcessStatus status;
    bool read;
};

DrainResult drain(QProcess &process, QProcess::ProcessChannel channel, Stream &stream) {
    process.setReadChannel(channel);
    auto bytes = process.read(outputChunkBytes);
    const bool read = !bytes.isEmpty();
    return {stream.consume(std::move(bytes)), read};
}

QString statusText(ProcessStatus status) {
    switch (status) {
    case ProcessStatus::Ok:
        return {};
    case ProcessStatus::MissingExecutable:
        return u"MissingExecutable"_s;
    case ProcessStatus::StartFailed:
        return u"StartFailed"_s;
    case ProcessStatus::Cancelled:
        return u"Cancelled"_s;
    case ProcessStatus::IdleTimeout:
        return u"IdleTimeout"_s;
    case ProcessStatus::ExitFailure:
        return u"ExitFailure"_s;
    case ProcessStatus::OutputTooLarge:
        return u"OutputTooLarge"_s;
    }
    return {};
}
} // namespace

ProcessOutput ProcessOutput::collect(qsizetype cap) {
    return {Mode::Collect, cap, {}};
}
ProcessOutput ProcessOutput::lines(OnLine consumer) {
    return {Mode::Lines, maxLineBytes, std::move(consumer)};
}

QString ProcessResult::diagnostic(const ProcessRequest &request) const {
    auto message =
        u"%1 %2 for %3: %4"_s.arg(request.tool, request.step, request.file, statusText(status));
    const auto diagnostic = QString::fromLocal8Bit(err).trimmed();
    if (!detail.isEmpty())
        message += u": "_s + detail;
    if (!diagnostic.isEmpty())
        message += u": "_s + diagnostic;
    return message;
}

MediaError processFailure(const ProcessResult &result, const ProcessRequest &request,
                          MediaFailure exitFailure) {
    auto kind = exitFailure;
    switch (result.status) {
    case ProcessStatus::MissingExecutable:
        kind = MediaFailure::MissingTool;
        break;
    case ProcessStatus::StartFailed:
        kind = MediaFailure::Io;
        break;
    case ProcessStatus::Cancelled:
        kind = MediaFailure::Cancelled;
        break;
    case ProcessStatus::IdleTimeout:
        kind = MediaFailure::TimedOut;
        break;
    case ProcessStatus::OutputTooLarge:
        kind = MediaFailure::OutputInvalid;
        break;
    case ProcessStatus::ExitFailure:
    case ProcessStatus::Ok:
        break;
    }
    return {kind, result.diagnostic(request)};
}

namespace {
thread_local const ScheduleMediaChild *mediaScheduler = nullptr;
}

MediaChildScope::MediaChildScope(ScheduleMediaChild schedule)
    : m_schedule(std::move(schedule)), m_previous(mediaScheduler) {
    if (m_schedule)
        mediaScheduler = &m_schedule;
}

MediaChildScope::~MediaChildScope() {
    mediaScheduler = m_previous;
}

ProcessResult ProcessRunner::run(const ProcessRequest &request) const {
    if (!mediaScheduler)
        return runChild(request);
    const auto run = [this](const ProcessRequest &admitted) { return runChild(admitted); };
    return (*mediaScheduler)(request, run);
}

ProcessResult ProcessRunner::runChild(const ProcessRequest &request) const {
    const auto cancelled = [&] { return request.cancel && request.cancel->load(); };
    if (cancelled())
        return {ProcessStatus::Cancelled};
    const auto executable = m_launch ? request.tool : QStandardPaths::findExecutable(request.tool);
    if (executable.isEmpty())
        return {ProcessStatus::MissingExecutable};
    QProcess process;
    process.setWorkingDirectory(request.workingDirectory);
    if (m_launch)
        m_launch(process, executable, request.args);
    else
        process.start(executable, request.args,
                      request.input.isNull() ? QIODevice::ReadOnly : QIODevice::ReadWrite);
    const QDeadlineTimer startup(request.startupMs, Qt::PreciseTimer);
    while (process.state() == QProcess::Starting && !startup.hasExpired() && !cancelled()) {
        if (process.waitForStarted(waitSlice(startup)))
            break;
    }
    if (cancelled() || process.state() == QProcess::Starting) {
        reap(process, request.graceMs);
        return {cancelled() ? ProcessStatus::Cancelled : ProcessStatus::StartFailed,
                -1,
                {},
                {},
                cancelled() ? QString{} : u"startup deadline expired"_s};
    }
    if (process.state() == QProcess::NotRunning && process.error() == QProcess::FailedToStart)
        return {ProcessStatus::StartFailed, -1, {}, {}, process.errorString()};
    if (!request.input.isNull()) {
        if (process.write(request.input) != request.input.size()) {
            reap(process, request.graceMs);
            return {ProcessStatus::ExitFailure, -1, {}, {}, process.errorString()};
        }
        process.closeWriteChannel();
    }

    Stream out{request.out}, err{request.err};
    QDeadlineTimer idle(request.idleMs, Qt::PreciseTimer);
    auto status = ProcessStatus::Ok;
    do {
        const auto stderrChunk = drain(process, QProcess::StandardError, err);
        const auto stdoutChunk = drain(process, QProcess::StandardOutput, out);
        const bool read = stderrChunk.read || stdoutChunk.read;
        if (read)
            idle.setRemainingTime(request.idleMs, Qt::PreciseTimer);
        if (cancelled())
            status = ProcessStatus::Cancelled;
        else if (stdoutChunk.status != ProcessStatus::Ok || stderrChunk.status != ProcessStatus::Ok)
            status =
                stdoutChunk.status != ProcessStatus::Ok ? stdoutChunk.status : stderrChunk.status;
        else if (process.state() != QProcess::NotRunning && idle.hasExpired())
            status = ProcessStatus::IdleTimeout;
        if (status != ProcessStatus::Ok || (!read && process.state() == QProcess::NotRunning))
            break;
        if (!read)
            process.waitForReadyRead(waitSlice(idle));
    } while (true);

    if (status == ProcessStatus::Ok)
        status = out.finish();
    if (status == ProcessStatus::Ok)
        status = err.finish();
    if (status == ProcessStatus::Ok && cancelled())
        status = ProcessStatus::Cancelled;
    if (status == ProcessStatus::Ok &&
        (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0))
        status = ProcessStatus::ExitFailure;
    const int exitCode = process.state() == QProcess::NotRunning ? process.exitCode() : -1;
    reap(process, request.graceMs);
    return {status, exitCode, out.captured(), err.captured(), {}};
}

bool MediaProcess::cancelled() const {
    return cancel && cancel->load();
}
ProcessResult MediaProcess::run(ProcessRequest request) const {
    request.cancel = cancel;
    return runner ? runner->run(request) : ProcessRunner{}.run(request);
}

void MediaProcess::logFailure(const QString &item, const MediaError &error) const {
    if (report && !error.diagnostic.isEmpty())
        report(item, error);
}

QString mediaToolVersion(const QString &tool, const std::atomic_bool *cancel) {
    const auto cancelled = [&] { return cancel && cancel->load(); };
    if (cancelled())
        return {};
    const auto path = QStandardPaths::findExecutable(tool);
    const auto identity = FileGeneration::read(path);
    if (!identity)
        return {};
    struct CachedVersion {
        FileGeneration file;
        QString version;
    };
    static QMutex mutex;
    static QHash<QString, CachedVersion> cache;
    while (!mutex.tryLock(50)) {
        if (cancelled())
            return {};
    }
    const auto unlock = qScopeGuard([&] { mutex.unlock(); });
    if (cancelled())
        return {};
    const auto known = cache.constFind(path);
    if (known != cache.cend() && known->file == *identity)
        return known->version;
    const auto output = ProcessRunner().run({.tool = path,
                                             .step = QStringLiteral("version"),
                                             .args = {QStringLiteral("-version")},
                                             .out = ProcessOutput::collect(),
                                             .cancel = cancel});
    if (!output.ok() || FileGeneration::read(path) != identity)
        return {};
    const auto version = QString::fromUtf8(output.out).trimmed();
    if (!version.isEmpty())
        cache.insert(path, {*identity, version});
    return version;
}

} // namespace iput::core
