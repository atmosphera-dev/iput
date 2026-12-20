// SPDX-License-Identifier: GPL-3.0-or-later
#include "io/one-pass-io.h"

#include "files/media_generation.h"

#include <cerrno>

namespace iput::core {
namespace {

constexpr qsizetype chunkBytes = 1024 * 1024;

bool openStreamSource(QFile &file) {
    if (file.fileName().contains(u'\0'))
        return false;
    const auto path = QFile::encodeName(file.fileName());
    int fd;
    do {
        fd = ::open(path.constData(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0)
        return false;
    if (file.open(fd, QIODevice::ReadOnly | QIODevice::Unbuffered, QFileDevice::AutoCloseHandle))
        return true;
    ::close(fd);
    return false;
}

bool readChunk(int fd, char *buffer, qint64 offset, qint64 bytes) {
    for (qint64 done = 0; done < bytes;) {
        const auto n = ::pread(fd, buffer + done, bytes - done, offset + done);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return false;
        done += n;
    }
    return true;
}

bool streamOpenedRange(int fd, const FileGeneration &before, qint64 offset, qint64 length,
                       const ConsumeChunk &consume) {
    if (!consume || offset < 0 || length < 0 || offset > before.size ||
        length > before.size - offset)
        return false;
    if (length == 0)
        return true;

    // read() already requests an entire chunk. Disable speculative readahead
    // so the kernel does not keep fetching pages beyond that budget.
    ::posix_fadvise(fd, 0, 0, POSIX_FADV_RANDOM);
    QByteArray buffer(qMin<qint64>(chunkBytes, length), Qt::Uninitialized);
    for (qint64 done = 0; done < length;) {
        const auto bytes = qMin<qint64>(buffer.size(), length - done);
        const bool read = readChunk(fd, buffer.data(), offset + done, bytes);
        ::posix_fadvise(fd, offset + done, bytes, POSIX_FADV_DONTNEED);
        if (!read || !consume(QByteArrayView(buffer.constData(), bytes))) {
            ::posix_fadvise(fd, offset, done + bytes, POSIX_FADV_DONTNEED);
            return false;
        }
        done += bytes;
    }
    // Sweep the tail and any large cache folios straddling chunk boundaries.
    ::posix_fadvise(fd, offset, offset + length == before.size ? 0 : length, POSIX_FADV_DONTNEED);
    return FileGeneration::read({}, fd) == before;
}

bool streamOpenedFile(int fd, const ConsumeChunk &consume) {
    const auto before = fd >= 0 ? FileGeneration::read({}, fd) : std::nullopt;
    return before && streamOpenedRange(fd, *before, 0, before->size, consume);
}

bool writeChunk(QFileDevice &output, QByteArrayView chunk, qint64 offset) {
    for (qsizetype done = 0; done < chunk.size();) {
        const auto n = output.write(chunk.data() + done, chunk.size() - done);
        if (n <= 0)
            return false;
        done += n;
    }
    if (!output.flush())
        return false;
    // fdatasync operates on the descriptor, not a range. Only this chunk has
    // been written since the previous call, so there is no dirty backlog.
    int result;
    do {
        result = ::fdatasync(output.handle());
    } while (result < 0 && errno == EINTR);
    if (result != 0)
        return false;
    ::posix_fadvise(output.handle(), offset, chunk.size(), POSIX_FADV_DONTNEED);
    return true;
}

bool copyChunk(QFileDevice &output, QByteArrayView chunk, qint64 &offset,
               const ConsumeChunk &consume) {
    if (!writeChunk(output, chunk, offset))
        return false;
    offset += chunk.size();
    return !consume || consume(chunk);
}

} // namespace

bool streamFile(const QString &path, const ConsumeChunk &consume) {
    QFile file(path);
    return openStreamSource(file) && streamOpenedFile(file.handle(), consume);
}

bool streamRange(const QString &path, qint64 offset, qint64 length, const ConsumeChunk &consume) {
    QFile file(path);
    return openStreamSource(file) && streamRange(file.handle(), offset, length, consume);
}

bool streamRange(int fd, qint64 offset, qint64 length, const ConsumeChunk &consume) {
    const auto before = fd >= 0 ? FileGeneration::read({}, fd) : std::nullopt;
    return before && streamOpenedRange(fd, *before, offset, length, consume);
}

bool copyFile(QFile &source, QFileDevice &output, const ConsumeChunk &consume) {
    if (!source.isReadable() || source.pos() != 0 || !output.isWritable() || output.pos() != 0 ||
        output.handle() < 0)
        return false;
    qint64 offset = 0;
    const auto copy = [&](QByteArrayView chunk) {
        return copyChunk(output, chunk, offset, consume);
    };
    const bool copied = streamOpenedFile(source.handle(), copy);
    if (copied)
        ::posix_fadvise(output.handle(), 0, 0, POSIX_FADV_DONTNEED);
    return copied;
}

bool copyFile(const QString &source, QFileDevice &output, const ConsumeChunk &consume) {
    QFile file(source);
    return openStreamSource(file) && copyFile(file, output, consume);
}

} // namespace iput::core
