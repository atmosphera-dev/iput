// SPDX-License-Identifier: GPL-3.0-or-later
#include "notice-center.h"

#include <algorithm>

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
                   ? QStringLiteral("%1 files skipped").arg(outcome.skippedCount)
                   : outcome.message;
    return {};
}

bool sameSource(const Notice &notice, const NoticeSource &source) {
    return notice.label == source.label && notice.subject == source.subject;
}
} // namespace

QString skippedProblemCode(const QString &jobKind) {
    if (jobKind == u"scan")
        return QStringLiteral("LibraryScanSkipped");
    if (jobKind == u"prepare" || jobKind == u"backup")
        return QStringLiteral("ImportSkipped");
    return {};
}

void NoticeCenter::collect(const OperationOutcome &outcome, const NoticeSource &source,
                           const QString &owner) {
    const auto entry = std::find_if(m_notices.begin(), m_notices.end(),
                                    [&](const auto &notice) { return sameSource(notice, source); });
    const auto message = noticeMessage(outcome);
    if (message.isEmpty()) {
        // A later success of the same operation clears what an earlier attempt left.
        if (outcome.state == "done" && entry != m_notices.end()) {
            m_notices.erase(entry);
            emit changed();
        }
        return;
    }
    if (!outcome.jobPath.isEmpty()) {
        auto &seen = m_seenJobs[owner];
        if (seen.contains(outcome.jobPath))
            return;
        seen.insert(outcome.jobPath);
    }
    Notice next{++m_nextId, source.label, message, source.subject};
    next.persistent = outcome.state == "done" && outcome.skippedCount != 0;
    next.jobPath = outcome.jobPath;
    next.problemCode = next.persistent ? skippedProblemCode(source.jobKind) : QString();
    if (!next.problemCode.isEmpty())
        next.action = QString::fromLatin1(showFilesAction);
    if (entry == m_notices.end()) {
        m_notices.append(next);
    } else if (entry->message == message) {
        ++entry->count;
        entry->jobPath = next.jobPath;
    } else {
        next.id = entry->id;
        *entry = next;
    }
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
