// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <optional>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace iput::core {

struct FileGeneration {
    quint64 device, inode;
    qint64 size, mtimeSeconds, mtimeNs, ctimeSeconds, ctimeNs;
    bool operator==(const FileGeneration &) const = default;

    QString key() const {
        return QStringLiteral("%1:%2:%3:%4:%5:%6:%7")
            .arg(device)
            .arg(inode)
            .arg(size)
            .arg(mtimeSeconds)
            .arg(mtimeNs)
            .arg(ctimeSeconds)
            .arg(ctimeNs);
    }

    bool sameMovedObject(const FileGeneration &other) const {
        return device == other.device && inode == other.inode && size == other.size &&
               mtimeSeconds == other.mtimeSeconds && mtimeNs == other.mtimeNs;
    }

    static std::optional<FileGeneration> read(const QString &path, int fd = -1) {
        struct stat st{};
        if (path.contains(u'\0') ||
            (fd >= 0 ? ::fstat(fd, &st) : ::stat(QFile::encodeName(path).constData(), &st)) != 0 ||
            !S_ISREG(st.st_mode))
            return std::nullopt;
        return FileGeneration{quint64(st.st_dev), quint64(st.st_ino), st.st_size,
                              st.st_mtim.tv_sec,  st.st_mtim.tv_nsec, st.st_ctim.tv_sec,
                              st.st_ctim.tv_nsec};
    }
};

// Identity of a file on a mounted device (the iPod's FAT filesystem) that survives a
// reconnect. FAT synthesizes inode numbers per mount, st_dev follows the block device
// node and ctime is not a change time, so only the mount-relative path (case-insensitive,
// as FAT is), size and mtime at FAT's 2 s granularity identify an unchanged file.
// Local and staging files keep the full FileGeneration.
struct MountedFileGeneration {
    QString path; // Relative to the mount, case-folded.
    qint64 size = 0, mtimeSeconds = 0;
    bool operator==(const MountedFileGeneration &) const = default;

    // The persisted generation; the path is persisted beside it.
    QString key() const { return QStringLiteral("fat:%1:%2").arg(size).arg(mtimeSeconds); }

    // Whether a file opened later is still the one this identity was read from.
    bool sameFile(const FileGeneration &now) const {
        return now.size == size && fatSeconds(now.mtimeSeconds) == mtimeSeconds;
    }

    // FAT keeps times in 2 s steps, so a file written again right after it was read can look
    // unchanged. Only a file older than that when it was read is known by its identity.
    bool settledAt(qint64 seconds) const { return mtimeSeconds + 2 < seconds; }

    static qint64 fatSeconds(qint64 seconds) { return seconds - ((seconds % 2) + 2) % 2; }

    static std::optional<MountedFileGeneration> of(const QString &mount, const QString &file,
                                                   const FileGeneration &generation) {
        if (mount.isEmpty() || file.isEmpty())
            return std::nullopt;
        const auto relative = QDir::cleanPath(QDir(mount).relativeFilePath(file));
        if (relative.isEmpty() || relative == u"." || relative == u".." ||
            relative.startsWith(u"../") || QDir::isAbsolutePath(relative))
            return std::nullopt;
        return MountedFileGeneration{relative.toCaseFolded(), generation.size,
                                     fatSeconds(generation.mtimeSeconds)};
    }

    // The file as it is now, without opening it.
    static std::optional<MountedFileGeneration> find(const QString &mount, const QString &file) {
        const auto generation = FileGeneration::read(file);
        return generation ? of(mount, file, *generation) : std::nullopt;
    }
};

class OpenMediaGeneration {
public:
    explicit OpenMediaGeneration(const QString &path, bool noSymlink = false)
        : m_path(path), m_file(path) {
        if (path.contains(u'\0'))
            return;
        if (!noSymlink) {
            if (QFileInfo(path).isFile() && m_file.open(QIODevice::ReadOnly))
                identity = FileGeneration::read(path, m_file.handle());
            return;
        }
        const auto fd = ::open(QFile::encodeName(path).constData(),
                               O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        if (fd >= 0 && m_file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle))
            identity = FileGeneration::read(path, m_file.handle());
        else if (fd >= 0)
            ::close(fd);
    }

    QString descriptorPath() const {
        return QStringLiteral("/proc/%1/fd/%2").arg(::getpid()).arg(m_file.handle());
    }

    int descriptor() const { return m_file.handle(); }

    // The reconnect-stable identity of this opened file on the device mounted at mount.
    std::optional<MountedFileGeneration> deviceIdentity(const QString &mount) const {
        return identity ? MountedFileGeneration::of(mount, m_path, *identity) : std::nullopt;
    }

    bool unchanged() const {
        return identity && FileGeneration::read(m_path, m_file.handle()) == identity &&
               FileGeneration::read(m_path) == identity;
    }

    // Nothing is at the path any more, although the open file can still be read.
    bool gone() const { return !FileGeneration::read(m_path); }

    bool matchesMovedPath(const QString &path) const {
        if (!identity)
            return false;
        const OpenMediaGeneration moved(path, true);
        const auto after = FileGeneration::read(path, m_file.handle());
        return after && identity->sameMovedObject(*after) && moved.identity == after &&
               moved.unchanged();
    }

    std::optional<FileGeneration> identity;

private:
    QString m_path;
    QFile m_file;
};

} // namespace iput::core
