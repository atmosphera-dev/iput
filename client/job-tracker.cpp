// SPDX-License-Identifier: GPL-3.0-or-later
#include "job-tracker.h"

namespace IPut::Client {

bool JobTracker::onRemoved(const QVariantMap &observed) {
    if (m_removed)
        return false;
    if (m_result.state.isEmpty())
        observeProperties(observed);
    if (m_result.state.isEmpty())
        m_result = unknownJobResult();
    m_removed = true;
    return true;
}

bool JobTracker::applyReply(QVariantMap &properties) {
    if (m_removed)
        return false;
    if (!m_result.state.isEmpty()) {
        properties.insert("State", m_result.state);
        properties.insert("ErrorCode", m_result.errorCode);
        properties.insert("Message", m_result.message);
    }
    observeResult(jobResultFromProperties(properties));
    return true;
}

bool JobTracker::observeProperties(const QVariantMap &properties) {
    const auto state = properties.value("State").toString();
    if (m_removed || !isTerminalJobState(state))
        return false;
    // PropertiesChanged omits unchanged fields, including an empty error and
    // message. An observed terminal State is still conclusive after removal.
    observeResult(
        {state, properties.value("ErrorCode").toString(), properties.value("Message").toString(),
         properties.value("SkippedCount").toUInt(), properties.value("UndoToken").toString()});
    return true;
}

void JobTracker::observeResult(const JobResult &result) {
    if (!m_removed && !result.state.isEmpty())
        m_result = result;
}

} // namespace IPut::Client
