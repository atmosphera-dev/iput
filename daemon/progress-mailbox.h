// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "work.h"
#include <mutex>

namespace iput::daemon {

class ProgressMailbox {
public:
    explicit ProgressMailbox(Report deliver) : m_deliver(std::move(deliver)) {}
    bool submit(const Progress &progress);
    void deliver();

private:
    Report m_deliver;
    std::mutex m_mutex;
    QList<Progress> m_transitions;
    Progress m_latest;
    bool m_pending = false;
};

void postLatestProgress(QObject *context, const std::shared_ptr<ProgressMailbox> &mailbox,
                        const Progress &progress);

} // namespace iput::daemon
