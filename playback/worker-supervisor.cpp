// SPDX-License-Identifier: GPL-3.0-or-later
#include "worker-supervisor.h"
#include "preview-audio.h"
#include "preview-logic.h"
#include "preview-worker.h"

#include <chrono>

namespace iput::preview {
using namespace std::chrono_literals;

std::mutex &WorkerSupervisor::retiredMutex() {
    static auto *mutex = new std::mutex;
    return *mutex;
}

WorkerSupervisor *&WorkerSupervisor::retiredHead() {
    static WorkerSupervisor *head = nullptr;
    return head;
}

void WorkerSupervisor::reapRetiredLocked() {
    WorkerSupervisor **link = &retiredHead();
    while (WorkerSupervisor *current = *link) {
        if (current->finished()) {
            *link = current->retiredNext();
            delete current;
        } else {
            link = current->retiredNextPtr();
        }
    }
}

WorkerSupervisor::WorkerSupervisor() {
    {
        const std::lock_guard lock(retiredMutex());
        reapRetiredLocked();
    }
    m_thread = std::thread([this] { run(); });
}

WorkerSupervisor::~WorkerSupervisor() {
    if (m_thread.joinable()) {
        stop({});
        m_thread.join();
    }
}

bool WorkerSupervisor::retire(std::unique_ptr<PreviewWorker> &worker) {
    if (!worker)
        return true;
    worker->cancel();
    {
        const std::lock_guard lock(m_mutex);
        if (m_stopping || m_draining >= maxDraining)
            return false;
        size_t slot = maxDraining;
        for (size_t i = 0; i < maxDraining; ++i) {
            if (!m_workers[i]) {
                slot = i;
                break;
            }
        }
        if (slot == maxDraining)
            return false;
        m_workers[slot] = std::move(worker);
        ++m_draining;
    }
    m_changed.notify_one();
    return true;
}

size_t WorkerSupervisor::draining() const {
    const std::lock_guard lock(m_mutex);
    return m_draining;
}

bool WorkerSupervisor::finishedLocked() const {
    return !m_thread.joinable() || m_finished;
}

bool WorkerSupervisor::finished() const {
    const std::lock_guard lock(m_mutex);
    return finishedLocked();
}

void WorkerSupervisor::stop(std::shared_ptr<PreviewAudio> audio) {
    std::shared_ptr<PreviewAudio> closeInline;
    {
        const std::lock_guard lock(m_mutex);
        if (!m_stopping) {
            m_stopping = true;
            m_audio = std::move(audio);
        }
        if (!m_thread.joinable()) {
            m_finished = true;
            if (!m_done) {
                m_done = true;
                closeInline = std::move(m_audio);
            }
        }
    }
    m_changed.notify_all();
    if (closeInline)
        closeInline->shutdown();
}

void WorkerSupervisor::run() {
    if (containBoundary("worker supervisor", [this] { drain(); }))
        return;
    std::array<std::unique_ptr<PreviewWorker>, maxDraining> workers;
    std::shared_ptr<PreviewAudio> closeNow;
    {
        const std::lock_guard lock(m_mutex);
        for (size_t i = 0; i < maxDraining; ++i)
            workers[i] = std::move(m_workers[i]);
        m_draining = 0;
        if (!m_done) {
            m_done = true;
            closeNow = std::move(m_audio);
        }
        m_finished = true;
    }
    for (auto &worker : workers)
        worker.reset();
    if (closeNow)
        closeNow->shutdown();
}

void WorkerSupervisor::drain() {
    std::array<std::unique_ptr<PreviewWorker>, maxDraining> joined;
    for (;;) {
        joined = {};
        size_t joinedCount = 0;
        std::shared_ptr<PreviewAudio> closeNow;
        bool done = false;
        {
            std::unique_lock lock(m_mutex);
            const auto takeFinished = [&] {
                for (size_t i = 0; i < maxDraining; ++i) {
                    if (m_workers[i] && m_workers[i]->finished()) {
                        joined[i] = std::move(m_workers[i]);
                        ++joinedCount;
                    }
                }
                m_draining -= joinedCount;
            };
            takeFinished();
            if (joinedCount == 0 && !(m_stopping && m_draining == 0)) {
                m_changed.wait_for(lock, 5ms, [this] {
                    if (m_stopping && m_draining == 0)
                        return true;
                    for (const auto &worker : m_workers)
                        if (worker && worker->finished())
                            return true;
                    return false;
                });
                takeFinished();
            }
            if (joinedCount == 0 && m_stopping && m_draining == 0) {
                if (!m_done) {
                    m_done = true;
                    closeNow = std::move(m_audio);
                }
                m_finished = true;
                done = true;
            }
        }
        for (auto &worker : joined)
            worker.reset();
        if (closeNow)
            closeNow->shutdown();
        if (done)
            return;
    }
}

void WorkerSupervisor::releaseWhenRunning(std::unique_ptr<WorkerSupervisor> &owner) {
    if (!owner)
        return;
    {
        const std::lock_guard lock(retiredMutex());
        reapRetiredLocked();
    }
    if (owner->finished())
        return;
    WorkerSupervisor *raw = owner.release();
    const std::lock_guard lock(retiredMutex());
    raw->m_retiredNext = retiredHead();
    retiredHead() = raw;
}

} // namespace iput::preview
