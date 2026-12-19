// SPDX-License-Identifier: GPL-3.0-or-later
#include "notice-center.h"

namespace IPut::Client {
namespace {
QString noticeMessage(const OperationOutcome &outcome) {
    if (outcome.state == unknownJobResult().state)
        return QStringLiteral("Finished, result unknown.");
    if (outcome.state == "failed")
        return outcome.message.isEmpty() ? QStringLiteral("Could not make that change. Try again.")
                                         : outcome.message;
    if (outcome.state == "done" && outcome.skippedCount != 0)
        return outcome.message.isEmpty()
                   ? QStringLiteral("Skipped %1 items.").arg(outcome.skippedCount)
                   : outcome.message;
    return {};
}
} // namespace

void NoticeCenter::collect(const OperationOutcome &outcome, const QString &label,
                           const QString &owner) {
    const auto message = noticeMessage(outcome);
    if (message.isEmpty())
        return;
    if (!outcome.jobPath.isEmpty()) {
        auto &seen = m_seenJobs[owner];
        if (seen.contains(outcome.jobPath))
            return;
        seen.insert(outcome.jobPath);
    }
    m_notices.append({++m_nextId, label, message});
    emit changed();
}

void NoticeCenter::dismiss(quint64 id) {
    if (m_notices.removeIf([id](const auto &entry) { return entry.id == id; }) != 0)
        emit changed();
}

void NoticeCenter::collectSettingsProblem(const QString &text) {
    if (text.isEmpty() || m_seenSettingsProblems.contains(text))
        return;
    m_seenSettingsProblems.insert(text);
    m_notices.append({++m_nextId, {}, text});
    emit changed();
}

} // namespace IPut::Client
