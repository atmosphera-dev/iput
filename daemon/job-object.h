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
    void AcknowledgeResult();
    void enableSyncCancellation() { m_syncStop = SyncStop::Open; }
    bool canStopSync() const { return m_syncStop.load() == SyncStop::Open; }
    bool beginSyncPublication();
    bool requestCancel();
    void start();
    void update(const Progress &progress);
    void setUndoToken(const QString &token);
    void finish(const Result &result);
    bool running() const;
    const std::shared_ptr<std::atomic_bool> cancel = std::make_shared<std::atomic_bool>(false);

signals:
    void cancelRequested();
    void resultAcknowledged();
    void Finished(const QString &state, const QString &errorCode, const QString &message);

private:
    enum class SyncStop { Unrestricted, Open, Cancelled, Publishing };
    std::atomic<SyncStop> m_syncStop = SyncStop::Unrestricted;
    void publishProgressText();
    JobState m_state = JobState::Queued;
    bool m_resultAcknowledged = false;
    QString m_backgroundText;
    BackgroundPhase m_phase = BackgroundPhase::None;
    std::function<void()> m_activity;
};

} // namespace iput::daemon
