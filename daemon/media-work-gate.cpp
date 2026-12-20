// SPDX-License-Identifier: GPL-3.0-or-later
#include "media-work-gate.h"

#include <QFileInfo>
#include <QScopeGuard>
#include <algorithm>
#include <chrono>

namespace iput::daemon {
namespace {

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;
constexpr auto cancellationCheck = 25ms;

bool cancelled(const std::atomic_bool *cancel) {
    return cancel && cancel->load();
}

QStringList cappedArguments(QStringList args, int threads) {
    if (args.size() < 2 || args.contains(u"-version"_s))
        return args;
    const auto value = QString::number(threads);
    args.prepend(value);
    args.prepend(u"-filter_threads"_s);
    args.prepend(value);
    args.prepend(u"-filter_complex_threads"_s);
    const auto input = args.indexOf(u"-i"_s);
    if (input >= 0) {
        args.insert(input, u"-threads"_s);
        args.insert(input + 1, value);
    }
    args.insert(args.size() - 1, u"-threads"_s);
    args.insert(args.size() - 1, value);
    return args;
}

} // namespace

MediaWorkGate::MediaWorkGate(int cores)
    : m_threads(std::max(1, cores)), m_probes(std::min(4, m_threads)) {}

core::ScheduleMediaChild MediaWorkGate::scheduler(Waiting waiting) {
    return [this, waiting = std::move(waiting)](const auto &request, const auto &child) {
        return run(request, child, waiting);
    };
}

bool MediaWorkGate::acquire(int &active, int limit, const std::atomic_bool *cancel,
                            const Waiting &waiting) {
    std::unique_lock lock(m_mutex);
    const bool wait = active >= limit && !cancelled(cancel);
    if (wait && waiting) {
        lock.unlock();
        waiting(true);
        lock.lock();
    }
    while (active >= limit && !cancelled(cancel))
        m_changed.wait_for(lock, cancellationCheck);
    const auto admitted = !cancelled(cancel);
    if (admitted)
        ++active;
    lock.unlock();
    if (wait && waiting)
        waiting(false);
    return admitted;
}

void MediaWorkGate::release(int &active) {
    const std::lock_guard lock(m_mutex);
    --active;
    m_changed.notify_all();
}

core::ProcessResult MediaWorkGate::run(const core::ProcessRequest &request,
                                       const core::RunMediaChild &child, const Waiting &waiting) {
    const auto tool = QFileInfo(request.tool).fileName();
    const bool encoding = tool == u"ffmpeg"_s;
    if (!encoding && tool != u"ffprobe"_s)
        return child(request);
    auto &active = encoding ? m_encoding : m_probing;
    if (!acquire(active, encoding ? 1 : m_probes, request.cancel, waiting))
        return {core::ProcessStatus::Cancelled};
    const auto slot = qScopeGuard([&] { release(active); });
    if (cancelled(request.cancel))
        return {core::ProcessStatus::Cancelled};
    auto admitted = request;
    if (encoding)
        admitted.args = cappedArguments(std::move(admitted.args), m_threads);
    return child(admitted);
}

} // namespace iput::daemon
