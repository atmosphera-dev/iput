// SPDX-License-Identifier: GPL-3.0-or-later
#include "io/one-pass-io.h"

#include "files/media_generation.h"

#include <cerrno>
#include <fcntl.h>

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

bool syncRange(int fd, qint64 offset, qint64 bytes, unsigned int flags) {
    int result;
    do {
        result = ::sync_file_range(fd, offset, bytes, flags);
    } while (result < 0 && errno == EINTR);
    return result == 0;
}

// Queues writeback of freshly written pages without waiting for it.
bool startWriteback(int fd, qint64 offset, qint64 bytes) {
    return bytes == 0 || syncRange(fd, offset, bytes, SYNC_FILE_RANGE_WRITE);
}

// Waits until a range is written back, so the cache hint can drop its now-clean
// pages. This is data writeback only: no journal commit or device cache flush,
// which publishing (QSaveFile::commit, renames) owns where durability matters.
bool settleAndDrop(int fd, qint64 offset, qint64 bytes) {
    if (bytes == 0)
        return true;
    if (!syncRange(fd, offset, bytes,
                   SYNC_FILE_RANGE_WAIT_BEFORE | SYNC_FILE_RANGE_WRITE |
                       SYNC_FILE_RANGE_WAIT_AFTER))
        return false;
    ::posix_fadvise(fd, offset, bytes, POSIX_FADV_DONTNEED);
    return true;
}

// Writeback is pipelined one chunk deep: the chunk just written is queued while
// the previous one is settled and dropped, which bounds the dirty cache to about
// two chunks.
struct CopyCursor {
    qint64 written = 0;
    qint64 settled = 0;
};

bool writeChunk(QFileDevice &output, QByteArrayView chunk, CopyCursor &cursor) {
    for (qsizetype done = 0; done < chunk.size();) {
        const auto n = output.write(chunk.data() + done, chunk.size() - done);
        if (n <= 0)
            return false;
        done += n;
    }
    if (!output.flush() || !startWriteback(output.handle(), cursor.written, chunk.size()) ||
        !settleAndDrop(output.handle(), cursor.settled, cursor.written - cursor.settled))
        return false;
    cursor.settled = cursor.written;
    cursor.written += chunk.size();
    return true;
}

bool copyChunk(QFileDevice &output, QByteArrayView chunk, CopyCursor &cursor,
               const ConsumeChunk &consume) {
    return writeChunk(output, chunk, cursor) && (!consume || consume(chunk));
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
    CopyCursor cursor;
    const auto copy = [&](QByteArrayView chunk) {
        return copyChunk(output, chunk, cursor, consume);
    };
    if (!streamOpenedFile(source.handle(), copy) ||
        !settleAndDrop(output.handle(), cursor.settled, cursor.written - cursor.settled))
        return false;
    // Sweep large cache folios straddling chunk boundaries.
    ::posix_fadvise(output.handle(), 0, 0, POSIX_FADV_DONTNEED);
    return true;
}

bool copyFile(const QString &source, QFileDevice &output, const ConsumeChunk &consume) {
    QFile file(source);
    return openStreamSource(file) && copyFile(file, output, consume);
}

} // namespace iput::core
