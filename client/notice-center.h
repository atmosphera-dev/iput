// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "client-types.h"

#include <QHash>
#include <QObject>
#include <QSet>

namespace IPut::Client {

struct Notice {
    quint64 id;
    QString label, message;
};

class NoticeCenter final : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;

    const QList<Notice> &notices() const { return m_notices; }
    void collect(const OperationOutcome &outcome, const QString &label, const QString &owner);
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
