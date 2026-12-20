// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/media_failure.h"

#include <QByteArray>
#include <QStringList>
#include <atomic>
#include <functional>
#include <utility>

class QProcess;

namespace iput::core {

enum class ProcessStatus {
    Ok,
    MissingExecutable,
    StartFailed,
    Cancelled,
    IdleTimeout,
    ExitFailure,
    OutputTooLarge
};

struct ProcessOutput {
    enum class Mode { Tail, Collect, Lines };
    static constexpr qsizetype maxLineBytes = 64 * 1024;
    using OnLine = std::function<ProcessStatus(const QByteArray &)>;
    Mode mode = Mode::Tail;
    qsizetype limit = 64 * 1024;
    OnLine onLine;
    static ProcessOutput collect(qsizetype cap = 16 * 1024 * 1024);
    static ProcessOutput lines(OnLine consumer);
};

struct ProcessRequest {
    QString tool, step, file;
    QStringList args;
    ProcessOutput out, err;
    int idleMs = 30000, startupMs = 30000, graceMs = 3000;
    const std::atomic_bool *cancel = nullptr;
    QByteArray input;
    QString workingDirectory;
};

struct ProcessResult {
    ProcessStatus status = ProcessStatus::Ok;
    int exitCode = -1;
    QByteArray out, err;
    QString detail;
    bool ok() const { return status == ProcessStatus::Ok; }
    QString diagnostic(const ProcessRequest &request) const;
};

MediaError processFailure(const ProcessResult &result, const ProcessRequest &request,
                          MediaFailure exitFailure);

using RunMediaChild = std::function<ProcessResult(const ProcessRequest &)>;
using ScheduleMediaChild =
    std::function<ProcessResult(const ProcessRequest &, const RunMediaChild &)>;

// A worker may supply a scheduler for all media children of one operation,
// including indirect probes and version discovery. Nested scopes restore it.
class MediaChildScope {
public:
    explicit MediaChildScope(ScheduleMediaChild schedule);
    ~MediaChildScope();
    MediaChildScope(const MediaChildScope &) = delete;
    MediaChildScope &operator=(const MediaChildScope &) = delete;

private:
    ScheduleMediaChild m_schedule;
    const ScheduleMediaChild *m_previous;
};

class ProcessRunner {
public:
    using Launcher = std::function<void(QProcess &, const QString &, const QStringList &)>;
    ProcessRunner() = default;
    explicit ProcessRunner(Launcher launch) : m_launch(std::move(launch)) {}
    ProcessResult run(const ProcessRequest &request) const;

private:
    ProcessResult runChild(const ProcessRequest &request) const;
    Launcher m_launch;
};

struct MediaProcess {
    using DiagnosticSink = std::function<void(const QString &item, const MediaError &)>;
    const std::atomic_bool *cancel = nullptr;
    const ProcessRunner *runner = nullptr;
    DiagnosticSink report;
    bool cancelled() const;
    ProcessResult run(ProcessRequest request) const;
    void logFailure(const QString &item, const MediaError &error) const;
};

QString mediaToolVersion(const QString &tool, const std::atomic_bool *cancel = nullptr);

} // namespace iput::core
