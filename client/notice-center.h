// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "client-types.h"

#include <QHash>
#include <QObject>
#include <QSet>

namespace IPut::Client {

inline constexpr auto showFilesAction = "show-files";
// How long a success notice shows before it dismisses itself.
inline constexpr int successNoticeMs = 5000;

struct Notice {
    quint64 id;
    QString label, message;
    QString subject;
    uint count = 1;
    // Errors and partial results stay until dismissed; successes dismiss themselves.
    bool persistent = true;
    QString action, jobPath, problemCode;
    enum Severity { Info = -1, Success, Partial, Error };
    Severity severity = Error;
    uint skippedCount = 0;
};

struct NoticeSource {
    QString label, subject, jobKind;
    // Show a success briefly; otherwise a success only clears the entry it supersedes.
    bool announceSuccess = false;
    bool failureHasDeviceProblem = false;
};

// Problems category whose rows record the job of this kind that skipped them, or empty.
QString skippedProblemCode(const QString &jobKind);

// The Problems rows that the notice's job skipped; empty without a "show files" action.
QVariantList noticeProblemRows(const Notice &notice, const QVariantList &problems);
bool hasDeviceFailureProblem(const OperationOutcome &outcome, const QVariantList &problems);

class NoticeCenter final : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;

    const QList<Notice> &notices() const { return m_notices; }
    // Returns the id of the entry this outcome added or updated.
    std::optional<quint64> collect(const OperationOutcome &outcome, const NoticeSource &source,
                                   const QString &owner);
    void collectSettingsProblem(const QString &text);
    // Device-state notices last only for the current attachment/state, not job history.
    QList<quint64> observeDeviceStates(const QMap<QString, QVariantMap> &devices);
    void dismiss(quint64 id);
    void clearSubject(const QString &subject);

signals:
    void changed();

private:
    quint64 m_nextId = 0;
    QList<Notice> m_notices;
    QHash<QString, QSet<QString>> m_seenJobs;
    QSet<QString> m_seenSettingsProblems;
    QMap<QString, QString> m_deviceNoticeStates;
    QMap<QString, quint64> m_deviceNoticeIds;
    QList<quint64> observeClockStates(const QMap<QString, QVariantMap> &devices);
    QSet<QString> m_clockNoticed;
    QMap<QString, quint64> m_clockNoticeIds;
};

} // namespace IPut::Client
