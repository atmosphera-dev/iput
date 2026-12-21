// SPDX-License-Identifier: GPL-3.0-or-later
#include "io/bounded-read.h"
#include "device/device_failure.h"

#include <QFile>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace iput::core {
namespace {

using namespace Qt::StringLiterals;
constexpr qsizetype readChunk = 64 * 1024;

BoundedRead readError(const QString &message, const QString &path = {}) {
    return {{}, BoundedReadError::Io, deviceFailure(DeviceFailure::FileUnavailable, message, path)};
}

BoundedRead tooLarge(qsizetype maxBytes) {
    return {{}, BoundedReadError::TooLarge, u"Input exceeds the %1-byte limit"_s.arg(maxBytes)};
}

} // namespace

BoundedRead readBounded(QIODevice &source, qsizetype maxBytes) {
    if (!source.isReadable() || maxBytes < 0)
        return readError(u"Input is not readable"_s);
    QByteArray result;
    char buffer[readChunk];
    for (;;) {
        const auto available = maxBytes - result.size();
        const auto n = source.read(buffer, available < readChunk ? available + 1 : readChunk);
        if (n < 0)
            return readError(source.errorString(), source.objectName());
        if (n == 0)
            return {std::move(result)};
        if (n > available)
            return tooLarge(maxBytes);
        result.append(buffer, n);
    }
}

BoundedRead readBounded(const QString &path, qsizetype maxBytes) {
    if (path.contains(u'\0'))
        return readError(u"Invalid input path"_s, path);
    const auto native = QFile::encodeName(path);
    int fd;
    do {
        fd = ::open(native.constData(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0)
        return {{},
                BoundedReadError::Io,
                deviceFailure(deviceErrnoFailure(errno, DeviceFailure::FileUnavailable),
                              QString::fromLocal8Bit(std::strerror(errno)), path)};
    QFile file;
    file.setObjectName(path);
    if (!file.open(fd, QIODevice::ReadOnly | QIODevice::Unbuffered, QFileDevice::AutoCloseHandle)) {
        ::close(fd);
        return readError(file.errorString(), path);
    }
    struct stat info{};
    if (::fstat(fd, &info) || !S_ISREG(info.st_mode))
        return readError(u"Not a regular file"_s, path);
    if (maxBytes >= 0 && info.st_size > maxBytes)
        return tooLarge(maxBytes);
    return readBounded(file, maxBytes);
}

} // namespace iput::core
