// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <condition_variable>
#include <cstddef>
#include <memory>
#include <mutex>
#include <thread>

namespace iput::preview {

class PreviewAudio;
class PreviewWorker;

// Joins cancelled preview workers on one supervisor thread, never on the GUI
// thread. At most maxDraining cancelled workers may be in flight at once; the
// session only starts a new worker below that cap.
class WorkerSupervisor {
public:
    static constexpr size_t maxDraining = 2;

    WorkerSupervisor();
    ~WorkerSupervisor();
    WorkerSupervisor(const WorkerSupervisor &) = delete;
    WorkerSupervisor &operator=(const WorkerSupervisor &) = delete;

    // Takes ownership of worker, cancels it and queues it for joining. Returns
    // false without taking the worker when the cap is reached or stopping.
    bool retire(std::unique_ptr<PreviewWorker> &worker);
    size_t draining() const;

    // Stops accepting work, joins every retired worker, then closes audio from
    // the supervisor thread.
    void stop(std::shared_ptr<PreviewAudio> audio);

    // True when no supervisor thread is running or the thread has finished.
    bool finished() const;

    // Moves ownership to the process-wide reaper when the supervisor thread is
    // still draining blocked workers; otherwise keeps ownership with the caller.
    static void releaseWhenRunning(std::unique_ptr<WorkerSupervisor> &owner);

private:
    void run();
    void drain();
    bool finishedLocked() const;
    static std::mutex &retiredMutex();
    static WorkerSupervisor *&retiredHead();
    static void reapRetiredLocked();
    WorkerSupervisor *retiredNext() const { return m_retiredNext; }
    WorkerSupervisor **retiredNextPtr() { return &m_retiredNext; }
    friend class WorkerSupervisorTestAccess;

    mutable std::mutex m_mutex;
    std::condition_variable m_changed;
    std::array<std::unique_ptr<PreviewWorker>, maxDraining> m_workers;
    size_t m_head = 0;
    size_t m_count = 0;
    size_t m_draining = 0;
    bool m_stopping = false;
    bool m_done = false;
    bool m_finished = false;
    std::shared_ptr<PreviewAudio> m_audio;
    std::thread m_thread;
    WorkerSupervisor *m_retiredNext = nullptr;
};

} // namespace iput::preview
