// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtGlobal>
#include <algorithm>
#include <utility>

namespace iput::core {

// What is left of a backup. The iPod and the computer's disk have very different speeds, so
// everything that shows a time or a remainder uses these two numbers.
struct BackupWork {
    quint64 deviceBytes = 0; // To read from the iPod.
    quint64 diskBytes = 0;   // To copy or check on the computer's disk.
    bool operator==(const BackupWork &) const = default;
    BackupWork operator+(const BackupWork &other) const {
        return {deviceBytes + other.deviceBytes, diskBytes + other.diskBytes};
    }
    BackupWork operator-(const BackupWork &other) const { // Never below nothing.
        return {deviceBytes - std::min(deviceBytes, other.deviceBytes),
                diskBytes - std::min(diskBytes, other.diskBytes)};
    }
};

// A file is read from the iPod, or copied from a local file; either way the copy is checked.
inline BackupWork backupCopyWork(quint64 bytes, bool fromLocalCopy) {
    return fromLocalCopy ? BackupWork{0, 2 * bytes} : BackupWork{bytes, bytes};
}

// One check of a finished backup reads all of it.
inline BackupWork backupCheckWork(quint64 bytes) {
    return {0, bytes};
}

// A whole new backup, of which `localCopyBytes` don't have to come from the iPod.
inline BackupWork backupWork(quint64 totalBytes, quint64 localCopyBytes) {
    const auto local = std::min(totalBytes, localCopyBytes);
    return backupCopyWork(totalBytes - local, false) + backupCopyWork(local, true) +
           backupCheckWork(totalBytes);
}

// Counts a backup down, file by file. After each file it is exactly right again, whatever the
// file really took.
class BackupCountdown {
public:
    explicit BackupCountdown(const BackupWork &all = {}) : m_left(all), m_after(all) {}
    void beginItem(quint64 bytes, bool fromLocalCopy) {
        m_bytes = bytes;
        m_local = fromLocalCopy;
        m_after = m_left - backupCopyWork(bytes, fromLocalCopy);
    }
    // The local copy can't be used after all, so this file still has to come from the iPod.
    void localCopyRejected() {
        if (std::exchange(m_local, false))
            m_left = m_after + backupCopyWork(m_bytes, false);
    }
    void readDevice(quint64 bytes) {
        m_left.deviceBytes =
            std::max(m_after.deviceBytes, (m_left - BackupWork{bytes, 0}).deviceBytes);
    }
    void usedDisk(quint64 bytes) {
        m_left.diskBytes = std::max(m_after.diskBytes, (m_left - BackupWork{0, bytes}).diskBytes);
    }
    void endItem() { m_left = m_after; }
    const BackupWork &left() const { return m_left; }

private:
    BackupWork m_left, m_after;
    quint64 m_bytes = 0;
    bool m_local = false;
};

} // namespace iput::core
