// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/process_runner.h"

#include <condition_variable>
#include <mutex>

namespace iput::daemon {

class MediaWorkGate {
public:
    using Waiting = std::function<void(bool)>;

    explicit MediaWorkGate(int cores);
    core::ScheduleMediaChild scheduler(Waiting waiting = {});
    core::ProcessResult run(const core::ProcessRequest &request, const core::RunMediaChild &child,
                            const Waiting &waiting = {});

private:
    bool acquire(int &active, int limit, const std::atomic_bool *cancel, const Waiting &waiting);
    void release(int &active);

    const int m_threads, m_probes;
    std::mutex m_mutex;
    std::condition_variable m_changed;
    int m_encoding = 0, m_probing = 0;
};

} // namespace iput::daemon
