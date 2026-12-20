// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QHash>
#include <QSet>
#include <QString>
#include <optional>

namespace iput::daemon {

// Owned by the device worker. inotify queues changes even while the worker is idle.
class StagingWatcher {
public:
    StagingWatcher() = default;
    ~StagingWatcher();
    StagingWatcher(const StagingWatcher &) = delete;
    StagingWatcher &operator=(const StagingWatcher &) = delete;

    // Call before scanning. nullopt means check every identity; otherwise the
    // paths are relative to root. This is only a hint: still check for identity
    // mismatches (e.g. writes through outside links or a filesystem mounted over a watch).
    std::optional<QSet<QString>> beginScan(const QString &root);
    void scanFailed();

private:
    void close();
    bool arm();
    bool addWatch(const QString &relative);
    std::optional<QSet<QString>> drain() const;

    QString m_root;
    int m_fd = -1;
    QHash<int, QString> m_directories;
    bool m_scanFailed = false;
};

} // namespace iput::daemon
