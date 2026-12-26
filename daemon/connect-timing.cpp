// SPDX-License-Identifier: GPL-3.0-or-later
#include "connect-timing.h"

#include <QDebug>

namespace iput::daemon {
using namespace Qt::StringLiterals;

ConnectTiming::ConnectTiming(const QString &guid) : m_guid(guid) {
    m_connect.start();
    update({.phase = BackgroundPhase::Mount});
}

ConnectTiming::~ConnectTiming() {
    logPhase();
    qInfo().noquote()
        << u"Connect summary device=%1 phases=%2 bytes_read=%3 backup_bytes_read=%4 duration_ms=%5"_s
               .arg(m_guid)
               .arg(m_phases)
               .arg(m_totalBytes)
               .arg(m_backupBytes)
               .arg(m_connect.elapsed());
}

void ConnectTiming::update(const Progress &progress) {
    if (progress.phase == BackgroundPhase::None || progress.phase == BackgroundPhase::WaitingMedia)
        return;
    if (m_phase != progress.phase) {
        logPhase();
        m_phase = progress.phase;
        m_items = 0;
        m_phaseBytes = 0;
        m_phaseTimer.start();
    }
    m_items = qMax(m_items, progress.done);
    m_phaseBytes = qMax(m_phaseBytes, progress.bytesRead);
}

Report ConnectTiming::observe(const Report &report) {
    return [this, report](const Progress &progress) {
        update(progress);
        if (report)
            report(progress);
    };
}

void ConnectTiming::logPhase() {
    if (m_phase == BackgroundPhase::None)
        return;
    ++m_phases;
    if (m_phase == BackgroundPhase::VerifyBackup)
        m_backupBytes += m_phaseBytes;
    else
        m_totalBytes += m_phaseBytes;
    qInfo().noquote() << u"Connect phase device=%1 phase=%2 items=%3 bytes_read=%4 duration_ms=%5"_s
                             .arg(m_guid, backgroundPhaseKey(m_phase))
                             .arg(m_items)
                             .arg(m_phaseBytes)
                             .arg(m_phaseTimer.elapsed());
}

} // namespace iput::daemon
