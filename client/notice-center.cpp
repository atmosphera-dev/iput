// SPDX-License-Identifier: GPL-3.0-or-later
#include "notice-center.h"

#include <algorithm>

namespace IPut::Client {
namespace {
QString deviceProblemNoticeMessage() {
    return QStringLiteral("This iPod needs attention. See its device page.");
}

QString unconfirmedOperationMessage(const OperationOutcome &outcome, const NoticeSource &source) {
    const auto kind = outcome.jobKind.isEmpty() ? source.jobKind : outcome.jobKind;
    const auto name =
        outcome.deviceName.isEmpty() ? QStringLiteral("this iPod") : outcome.deviceName;
    const auto effect = kind == "setup"     ? QStringLiteral("set up")
                        : kind == "prepare" ? QStringLiteral("prepared")
                        : kind == "eject"   ? QStringLiteral("ejected")
                                            : QString{};
    if (!effect.isEmpty())
        return QStringLiteral("Couldn't confirm that %1 was %2. Check it and try again.")
            .arg(name, effect);
    const auto operation = source.label.isEmpty() ? QStringLiteral("the operation") : source.label;
    return outcome.deviceName.isEmpty()
               ? QStringLiteral("Couldn't confirm %1. Check it and try again.").arg(operation)
               : QStringLiteral("Couldn't confirm %1 for %2. Check it and try again.")
                     .arg(operation, name);
}

QString noticeMessage(const OperationOutcome &outcome, const NoticeSource &source) {
    if (outcome.state == unknownJobResult().state)
        return outcome.effectObserved ? QString{} : unconfirmedOperationMessage(outcome, source);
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
    if (jobKind == u"backup") // Prepare imports the iPod's tracks.
        return QStringLiteral("ImportSkipped");
    if (jobKind == u"stage")
        return QStringLiteral("StageSkipped");
    if (jobKind == u"save-to-library")
        return QStringLiteral("SaveSkipped");
    if (jobKind == u"sync")
        return QStringLiteral("DeviceAdmissionSkipped");
    return {};
}

QVariantList noticeProblemRows(const Notice &notice, const QVariantList &problems) {
    QVariantList rows;
    if (notice.action != QLatin1String(showFilesAction) || notice.jobPath.isEmpty())
        return rows;
    for (const auto &problem : problems) {
        const auto row = problem.toMap();
        if (row.value(QStringLiteral("job")).toString() == notice.jobPath &&
            row.value(QStringLiteral("code")).toString() == notice.problemCode)
            rows.append(row);
    }
    return rows;
}

bool hasDeviceFailureProblem(const OperationOutcome &outcome, const QVariantList &problems) {
    return outcome.state == QStringLiteral("failed") && !outcome.jobPath.isEmpty() &&
           std::any_of(problems.cbegin(), problems.cend(), [&](const auto &problem) {
               const auto row = problem.toMap();
               return row.value(QStringLiteral("job")).toString() == outcome.jobPath &&
                      row.value(QStringLiteral("code")).toString() == outcome.errorCode;
           });
}

std::optional<quint64> NoticeCenter::collect(const OperationOutcome &outcome,
                                             const NoticeSource &source, const QString &owner) {
    // These failures are presented once from the device state, with attachment lifetime.
    if (outcome.errorCode.endsWith("DeviceDatabaseMissing") ||
        outcome.errorCode.endsWith("DeviceDatabaseUnreadable"))
        return std::nullopt;
    const auto entry = std::find_if(m_notices.begin(), m_notices.end(),
                                    [&](const auto &notice) { return sameSource(notice, source); });
    const bool success = outcome.state == "done" && outcome.skippedCount == 0;
    auto message = noticeMessage(outcome, source);
    if (success && source.announceSuccess)
        message = outcome.message.isEmpty() ? source.label + QStringLiteral(" finished.")
                                            : outcome.message;
    if (outcome.state == "failed" && source.failureHasDeviceProblem)
        message = deviceProblemNoticeMessage();
    if (message.isEmpty()) {
        // A later success of the same operation clears what an earlier attempt left.
        if (success && entry != m_notices.end()) {
            m_notices.erase(entry);
            emit changed();
        }
        return std::nullopt;
    }
    if (!outcome.jobPath.isEmpty()) {
        auto &seen = m_seenJobs[owner];
        if (seen.contains(outcome.jobPath))
            return std::nullopt;
        seen.insert(outcome.jobPath);
    }
    Notice next{++m_nextId, source.label, message, source.subject};
    next.persistent = !success;
    next.skippedCount = outcome.skippedCount;
    next.severity = success                                           ? Notice::Success
                    : outcome.state == "done" && outcome.skippedCount ? Notice::Partial
                                                                      : Notice::Error;
    next.jobPath = outcome.jobPath;
    if (outcome.state == "failed" && source.failureHasDeviceProblem)
        next.action = QStringLiteral("show-device");
    if (outcome.state == "done" && outcome.skippedCount != 0)
        next.problemCode = skippedProblemCode(source.jobKind);
    if (!next.problemCode.isEmpty())
        next.action = QString::fromLatin1(showFilesAction);
    quint64 id = next.id;
    if (entry == m_notices.end()) {
        m_notices.append(next);
    } else if (entry->message == message && entry->persistent == next.persistent &&
               entry->severity == next.severity) {
        // A count says that a problem keeps coming back. Good news twice is just good news.
        if (!success)
            ++entry->count;
        entry->jobPath = next.jobPath;
        id = entry->id;
    } else {
        next.id = id = entry->id;
        *entry = next;
    }
    emit changed();
    return id;
}

void NoticeCenter::dismiss(quint64 id) {
    if (m_notices.removeIf([id](const auto &entry) { return entry.id == id; }) != 0)
        emit changed();
}

void NoticeCenter::clearSubject(const QString &subject) {
    if (!subject.isEmpty() && m_notices.removeIf([&](const auto &entry) {
            return entry.subject == subject && entry.persistent && entry.skippedCount == 0;
        }))
        emit changed();
}

void NoticeCenter::collectSettingsProblem(const QString &text) {
    if (text.isEmpty() || m_seenSettingsProblems.contains(text))
        return;
    m_seenSettingsProblems.insert(text);
    m_notices.append({++m_nextId, {}, text});
    emit changed();
}

QList<quint64> NoticeCenter::observeDeviceStates(const QMap<QString, QVariantMap> &devices) {
    QList<quint64> added = observeClockStates(devices);
    auto remaining = m_deviceNoticeStates.keys();
    for (auto it = devices.cbegin(); it != devices.cend(); ++it) {
        const auto state = it.value().value("State").toString();
        const bool info = state == "new";
        const bool error = state == "database-missing" || state == "database-unreadable";
        const auto key = info || error ? state : QString{};
        remaining.removeAll(it.key());
        if (m_deviceNoticeStates.value(it.key()) == key)
            continue;
        dismiss(m_deviceNoticeIds.take(it.key()));
        m_deviceNoticeStates.insert(it.key(), key);
        if (key.isEmpty())
            continue;
        Notice notice{++m_nextId,
                      {},
                      error ? deviceProblemNoticeMessage()
                            : it.value().value("StatusText").toString(),
                      it.key()};
        notice.persistent = error;
        if (error)
            notice.action = QStringLiteral("show-device");
        notice.severity = info ? Notice::Info : Notice::Error;
        m_deviceNoticeIds.insert(it.key(), notice.id);
        added.append(notice.id);
        m_notices.append(std::move(notice));
        emit changed();
    }
    for (const auto &path : remaining) {
        dismiss(m_deviceNoticeIds.take(path));
        m_deviceNoticeStates.remove(path);
    }
    return added;
}

QList<quint64> NoticeCenter::observeClockStates(const QMap<QString, QVariantMap> &devices) {
    QList<quint64> added;
    QSet<QString> connected;
    for (auto it = devices.cbegin(); it != devices.cend(); ++it) {
        const auto state = it.value().value("State").toString();
        if (state.isEmpty() || state == "disconnected")
            continue;
        connected.insert(it.key());
        const auto clock = it.value().value("ClockState").toString();
        if (clock != "different") {
            dismiss(m_clockNoticeIds.take(it.key()));
            continue;
        }
        if (m_clockNoticed.contains(it.key()))
            continue;
        m_clockNoticed.insert(it.key());
        Notice notice{++m_nextId, QStringLiteral("iPod clock"),
                      it.value().value("Name").toString() +
                          QStringLiteral(" has a different date and time."),
                      it.key()};
        notice.action = QStringLiteral("set-clock");
        notice.severity = Notice::Info;
        m_clockNoticeIds.insert(it.key(), notice.id);
        added.append(notice.id);
        m_notices.append(std::move(notice));
        emit changed();
    }
    for (const auto &path : m_clockNoticed - connected) {
        dismiss(m_clockNoticeIds.take(path));
        m_clockNoticed.remove(path);
    }
    return added;
}

} // namespace IPut::Client
