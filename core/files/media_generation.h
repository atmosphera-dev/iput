// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QFile>
#include <QFileInfo>
#include <optional>
#include <sys/stat.h>
#include <unistd.h>

namespace iput::core {

struct FileGeneration {
    quint64 device, inode;
    qint64 size, mtimeSeconds, mtimeNs, ctimeSeconds, ctimeNs;
    bool operator==(const FileGeneration &) const = default;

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
    explicit OpenMediaGeneration(const QString &path) : m_file(path) {
        if (QFileInfo(path).isFile() && m_file.open(QIODevice::ReadOnly))
            identity = FileGeneration::read(path, m_file.handle());
    }

    QString descriptorPath() const {
        return QStringLiteral("/proc/%1/fd/%2").arg(::getpid()).arg(m_file.handle());
    }

    bool unchanged() const {
        return identity && FileGeneration::read(m_file.fileName(), m_file.handle()) == identity &&
               FileGeneration::read(m_file.fileName()) == identity;
    }

    std::optional<FileGeneration> identity;

private:
    QFile m_file;
};

} // namespace iput::core
