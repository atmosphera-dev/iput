// SPDX-License-Identifier: GPL-3.0-or-later
#include "staging-watcher.h"

#include <QDir>
#include <QFile>
#include <algorithm>
#include <cerrno>
#include <filesystem>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <utility>

namespace iput::daemon {
using namespace Qt::StringLiterals;
namespace {
bool mediaDirectory(const QString &name) {
    return name == u"Music"_s || name == u"Music Videos"_s;
}
} // namespace

StagingWatcher::~StagingWatcher() {
    close();
}

void StagingWatcher::close() {
    if (m_fd != -1)
        ::close(std::exchange(m_fd, -1));
    m_directories.clear();
}

bool StagingWatcher::addWatch(const QString &relative) {
    const auto path = relative.isEmpty() ? m_root : QDir(m_root).filePath(relative);
    constexpr auto mask = IN_ONLYDIR | IN_DONT_FOLLOW | IN_CREATE | IN_DELETE | IN_MOVE |
                          IN_MODIFY | IN_CLOSE_WRITE | IN_ATTRIB | IN_DELETE_SELF | IN_MOVE_SELF;
    const int wd = inotify_add_watch(m_fd, QFile::encodeName(path).constData(), mask);
    if (wd < 0 || m_directories.contains(wd))
        return false;
    m_directories.insert(wd, relative);
    return true;
}

bool StagingWatcher::arm() {
    namespace fs = std::filesystem;
    if (m_root.isEmpty())
        return false;
    m_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (m_fd < 0 || !addWatch({}))
        return false;
    const QDir root(m_root);
    for (const auto &name : {u"Music"_s, u"Music Videos"_s}) {
        const fs::path native(QFile::encodeName(root.filePath(name)).constData());
        std::error_code error;
        const auto status = fs::symlink_status(native, error);
        if (status.type() == fs::file_type::not_found)
            continue; // Its creation will be visible through the root watch.
        if (error || !addWatch(name))
            return false;
        for (fs::recursive_directory_iterator it(native, error), end; !error && it != end;
             it.increment(error)) {
            if (fs::is_directory(it->symlink_status(error)) &&
                !addWatch(root.relativeFilePath(QFile::decodeName(it->path().c_str()))))
                return false;
        }
        if (error)
            return false;
    }
    return true;
}

std::optional<QSet<QString>> StagingWatcher::drain() const {
    // Snapshot the queued byte count so continuous writes can't starve the scan.
    int remaining = 0;
    if (ioctl(m_fd, FIONREAD, &remaining) < 0)
        return std::nullopt;
    QSet<QString> paths;
    alignas(inotify_event) char buffer[4096];
    while (remaining > 0) {
        const auto count = read(m_fd, buffer, std::min<int>(remaining, sizeof(buffer)));
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            return std::nullopt;
        remaining -= int(count);
        for (const char *p = buffer; p < buffer + count;) {
            const auto &event = *reinterpret_cast<const inotify_event *>(p);
            p += sizeof(inotify_event) + event.len;
            if (event.mask &
                (IN_Q_OVERFLOW | IN_IGNORED | IN_UNMOUNT | IN_DELETE_SELF | IN_MOVE_SELF))
                return std::nullopt;
            const auto dir = m_directories.constFind(event.wd);
            if (dir == m_directories.cend() || !event.len)
                return std::nullopt;
            const auto name = QFile::decodeName(event.name);
            // A topology change can invalidate path mappings or leave a new
            // subtree unwatched. Rebuild and let this scan check everything.
            if (dir->isEmpty() ? mediaDirectory(name) : bool(event.mask & IN_ISDIR))
                return std::nullopt;
            if (!dir->isEmpty())
                paths.insert(*dir + u'/' + name);
        }
    }
    return paths;
}

std::optional<QSet<QString>> StagingWatcher::beginScan(const QString &root) {
    const bool failed = std::exchange(m_scanFailed, false);
    if (m_root == root && m_fd >= 0) {
        if (auto changed = drain())
            return failed ? std::nullopt : std::move(changed);
    }
    close();
    m_root = root;
    if (!arm())
        close();
    return std::nullopt;
}

void StagingWatcher::scanFailed() {
    m_scanFailed = true;
}

} // namespace iput::daemon
