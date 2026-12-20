// SPDX-License-Identifier: GPL-3.0-or-later
#include "progress-mailbox.h"

#include <QMetaObject>
#include <utility>

namespace iput::daemon {

bool ProgressMailbox::submit(const Progress &progress) {
    if (!m_deliver)
        return false;
    const std::lock_guard lock(m_mutex);
    if (m_pending && !progress.syncPublication && m_latest.phase != progress.phase)
        m_transitions.append(m_latest);
    const bool publication = m_latest.syncPublication || progress.syncPublication;
    auto observed = std::move(m_latest.observedProperties);
    auto copies = std::move(m_latest.copies);
    for (auto it = progress.observedProperties.cbegin(); it != progress.observedProperties.cend();
         ++it)
        observed.insert(it.key(), it.value());
    // The publication marker carries no counters. Preserve the last snapshot.
    if (!progress.syncPublication)
        m_latest = progress;
    m_latest.observedProperties = std::move(observed);
    m_latest.syncPublication = publication;
    m_latest.copies = progress.copies ? progress.copies : std::move(copies);
    return !std::exchange(m_pending, true);
}

void ProgressMailbox::deliver() {
    QList<Progress> transitions;
    Progress latest;
    {
        const std::lock_guard lock(m_mutex);
        if (!std::exchange(m_pending, false))
            return;
        transitions.swap(m_transitions);
        latest = m_latest;
        m_latest.syncPublication = false;
        m_latest.observedProperties.clear();
    }
    for (const auto &progress : transitions)
        m_deliver(progress);
    m_deliver(latest);
}

void postLatestProgress(QObject *context, const std::shared_ptr<ProgressMailbox> &mailbox,
                        const Progress &progress) {
    if (mailbox->submit(progress))
        QMetaObject::invokeMethod(context, [mailbox] { mailbox->deliver(); }, Qt::QueuedConnection);
}

} // namespace iput::daemon
