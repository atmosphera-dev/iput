// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "work.h"

#include <QElapsedTimer>

namespace iput::daemon {

// Counts reported payload reads, not filesystem metadata or decoder internals.
class ConnectTiming {
public:
    explicit ConnectTiming(const QString &guid);
    ~ConnectTiming();
    void update(const Progress &progress);
    // Forwards every report after logging it; valid while this object lives.
    Report observe(const Report &report);

private:
    void logPhase();

    QString m_guid;
    QElapsedTimer m_connect, m_phaseTimer;
    BackgroundPhase m_phase = BackgroundPhase::None;
    uint m_items = 0, m_phases = 0;
    quint64 m_phaseBytes = 0, m_totalBytes = 0, m_backupBytes = 0;
};

} // namespace iput::daemon
