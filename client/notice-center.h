// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "client-types.h"

#include <QHash>
#include <QObject>
#include <QSet>

namespace IPut::Client {

inline constexpr auto showFilesAction = "show-files";

struct Notice {
    quint64 id;
    QString label, message;
    QString subject;
    uint count = 1;
    // Partial results stay until the user dismisses them.
    bool persistent = false;
    QString action, jobPath, problemCode;
};

struct NoticeSource {
    QString label, subject, jobKind;
};

// Problems category holding the files a job of this kind skipped, or empty.
QString skippedProblemCode(const QString &jobKind);

class NoticeCenter final : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;

    const QList<Notice> &notices() const { return m_notices; }
    void collect(const OperationOutcome &outcome, const NoticeSource &source, const QString &owner);
    void collectSettingsProblem(const QString &text);
    void dismiss(quint64 id);

signals:
    void changed();

private:
    quint64 m_nextId = 0;
    QList<Notice> m_notices;
    QHash<QString, QSet<QString>> m_seenJobs;
    QSet<QString> m_seenSettingsProblems;
};

} // namespace IPut::Client
