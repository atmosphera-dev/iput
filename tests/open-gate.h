// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <chrono>
#include <condition_variable>
#include <mutex>

struct OpenGate {
    explicit OpenGate(std::chrono::seconds timeout = std::chrono::seconds(5)) : timeout(timeout) {}
    void wait() {
        std::unique_lock lock(mutex);
        ++entered;
        changed.notify_all();
        changed.wait_for(lock, timeout, [this] { return released; });
    }
    bool waitEntered(int count) {
        std::unique_lock lock(mutex);
        return changed.wait_for(lock, std::chrono::seconds(5), [this, count] {
            return entered >= count;
        }) && entered >= count;
    }
    void release() {
        const std::lock_guard lock(mutex);
        released = true;
        changed.notify_all();
    }
    std::mutex mutex;
    std::condition_variable changed;
    int entered = 0;
    bool released = false;
    const std::chrono::seconds timeout;
};
