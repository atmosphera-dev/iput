// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QQueue>
#include <utility>

#include "bus-object.h"
#include "work.h"

namespace iput::daemon {

inline constexpr int jobRetentionMs = 10 * 60 * 1000;

template <class Entry, class Start, class Finish, class Busy>
void advanceDeviceQueue(QQueue<Entry> &queue, Start start, Finish finish, Busy busy) {
    while (!busy() && !queue.isEmpty()) {
        auto next = queue.dequeue();
        if (next.object->cancel->load())
            finish(next.object, cancelled());
        else
            start(std::move(next));
    }
}

class JobObject : public BusObject {
    Q_OBJECT
public:
    JobObject(const QDBusConnection &bus, quint64 id, const QString &kind,
              const QDBusObjectPath &device, std::function<void()> activity, QObject *parent);
    void Cancel();
    void start();
    void update(const Progress &progress);
    void setUndoToken(const QString &token);
    void finish(const Result &result);
    bool running() const;
    const std::shared_ptr<std::atomic_bool> cancel = std::make_shared<std::atomic_bool>(false);

signals:
    void Finished(const QString &state, const QString &errorCode, const QString &message);

private:
    void publishProgressText();
    JobState m_state = JobState::Queued;
    QString m_backgroundText;
    std::function<void()> m_activity;
};

template <class Entry> void enqueueEject(QQueue<Entry> &queue, Entry next, JobObject *sync) {
    queue.prepend(std::move(next));
    if (sync)
        sync->cancel->store(true);
}

} // namespace iput::daemon
