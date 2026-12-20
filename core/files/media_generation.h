// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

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

    bool unchanged() const {
        return identity && FileGeneration::read(m_path, m_file.handle()) == identity &&
               FileGeneration::read(m_path) == identity;
    }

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
