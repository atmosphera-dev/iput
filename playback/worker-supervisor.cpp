// SPDX-License-Identifier: GPL-3.0-or-later
#include "worker-supervisor.h"
#include "preview-audio.h"
#include "preview-logic.h"
#include "preview-worker.h"

namespace iput::preview {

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
        const size_t tail = (m_head + m_count) % maxDraining;
        m_workers[tail] = std::move(worker);
        ++m_count;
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
        for (size_t i = 0; i < m_count; ++i)
            workers[i] = std::move(m_workers[(m_head + i) % maxDraining]);
        m_head = 0;
        m_count = 0;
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
    for (;;) {
        std::unique_ptr<PreviewWorker> worker;
        {
            std::unique_lock lock(m_mutex);
            m_changed.wait(lock, [this] { return m_count > 0 || m_stopping; });
            if (m_count > 0) {
                worker = std::move(m_workers[m_head]);
                m_head = (m_head + 1) % maxDraining;
                --m_count;
            } else if (m_stopping) {
                break;
            }
        }
        if (worker) {
            worker.reset();
            std::shared_ptr<PreviewAudio> closeNow;
            {
                const std::lock_guard lock(m_mutex);
                --m_draining;
                if (m_stopping && m_count == 0 && !m_done) {
                    m_done = true;
                    closeNow = std::move(m_audio);
                }
            }
            if (closeNow)
                closeNow->shutdown();
        }
    }
    std::shared_ptr<PreviewAudio> closeNow;
    {
        const std::lock_guard lock(m_mutex);
        if (!m_done) {
            m_done = true;
            closeNow = std::move(m_audio);
        }
        m_finished = true;
    }
    if (closeNow)
        closeNow->shutdown();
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
