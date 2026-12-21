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

// Waits until the ranges are written back, so the cache hint can drop their
// now-clean pages. Their writeback started when they were written, so one pass
// blocks about as long as the slowest range. This is data writeback only: no
// journal commit or device cache flush. A failure here only keeps pages cached;
// write errors still reach the callers' fsync/commit points.
void settleAndDrop(const QList<WritebackRange> &ranges) {
    for (const auto &range : ranges) {
        syncRange(*range.fd, range.offset, range.length,
                  SYNC_FILE_RANGE_WAIT_BEFORE | SYNC_FILE_RANGE_WRITE | SYNC_FILE_RANGE_WAIT_AFTER);
        ::posix_fadvise(*range.fd, range.offset, range.length, POSIX_FADV_DONTNEED);
    }
}

std::shared_ptr<const int> duplicateDescriptor(int fd) {
    const int copy = ::fcntl(fd, F_DUPFD_CLOEXEC, 0);
    if (copy < 0)
        return {};
    return std::shared_ptr<const int>(new int(copy), [](const int *owned) {
        ::close(*owned);
        delete owned;
    });
}

bool writeChunk(QFileDevice &output, QByteArrayView chunk) {
    for (qsizetype done = 0; done < chunk.size();) {
        const auto n = output.write(chunk.data() + done, chunk.size() - done);
        if (n <= 0)
            return false;
        done += n;
    }
    return output.flush();
}

bool copyChunk(QFileDevice &output, QByteArrayView chunk, WritebackQueue &queue, quint64 file,
               qint64 &offset, const ConsumeChunk &consume) {
    if (!writeChunk(output, chunk) || !queue.add(file, output.handle(), offset, chunk.size()))
        return false;
    offset += chunk.size();
    return !consume || consume(chunk);
}

} // namespace

WritebackOps systemWritebackOps() {
    return {startWriteback, settleAndDrop};
}

WritebackQueue::WritebackQueue(WritebackOps ops, qsizetype maxFiles, qint64 maxBytes)
    : m_ops(std::move(ops)), m_maxFiles(maxFiles), m_maxBytes(maxBytes) {}

WritebackQueue::~WritebackQueue() {
    flush();
}

WritebackQueue &WritebackQueue::shared() {
    static WritebackQueue queue;
    return queue;
}

quint64 WritebackQueue::newFile() {
    const QMutexLocker lock(&m_mutex);
    return ++m_nextFile;
}

bool WritebackQueue::add(quint64 file, int fd, qint64 offset, qint64 length) {
    if (length <= 0)
        return length == 0;
    if (!m_ops.start(fd, offset, length))
        return false;
    QList<WritebackRange> batch;
    {
        const QMutexLocker lock(&m_mutex);
        auto *last = m_entries.isEmpty() ? nullptr : &m_entries.last();
        if (last && last->file == file && last->range.offset + last->range.length == offset) {
            last->range.length += length;
        } else {
            auto copy = duplicateDescriptor(fd);
            if (!copy)
                return false;
            m_entries.append({file, {std::move(copy), offset, length}});
        }
        m_bytes += length;
        batch = takeOldestLocked();
    }
    if (!batch.isEmpty())
        m_ops.settle(batch);
    return true;
}

// Over either limit, the oldest entries are taken until both are back to half,
// splitting the last one when only bytes are over.
QList<WritebackRange> WritebackQueue::takeOldestLocked() {
    QList<WritebackRange> batch;
    if (m_entries.size() <= m_maxFiles && m_bytes <= m_maxBytes)
        return batch;
    while (!m_entries.isEmpty() &&
           (m_entries.size() > m_maxFiles / 2 || m_bytes > m_maxBytes / 2)) {
        auto &oldest = m_entries.first().range;
        const auto excess = m_bytes - m_maxBytes / 2;
        if (m_entries.size() <= m_maxFiles / 2 && oldest.length > excess) {
            batch.append({oldest.fd, oldest.offset, excess});
            oldest.offset += excess;
            oldest.length -= excess;
            m_bytes -= excess;
            break;
        }
        batch.append(oldest);
        m_bytes -= oldest.length;
        m_entries.removeFirst();
    }
    return batch;
}

void WritebackQueue::flush() {
    QList<WritebackRange> batch;
    {
        const QMutexLocker lock(&m_mutex);
        batch.reserve(m_entries.size());
        for (const auto &entry : std::as_const(m_entries))
            batch.append(entry.range);
        m_entries.clear();
        m_bytes = 0;
    }
    if (!batch.isEmpty())
        m_ops.settle(batch);
}

qsizetype WritebackQueue::files() const {
    const QMutexLocker lock(&m_mutex);
    return m_entries.size();
}

qint64 WritebackQueue::bytes() const {
    const QMutexLocker lock(&m_mutex);
    return m_bytes;
}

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

bool copyFile(QFile &source, QFileDevice &output, const ConsumeChunk &consume,
              WritebackQueue &queue) {
    if (!source.isReadable() || source.pos() != 0 || !output.isWritable() || output.pos() != 0 ||
        output.handle() < 0)
        return false;
    const auto file = queue.newFile();
    qint64 offset = 0;
    const auto copy = [&](QByteArrayView chunk) {
        return copyChunk(output, chunk, queue, file, offset, consume);
    };
    return streamOpenedFile(source.handle(), copy);
}

bool copyFile(const QString &source, QFileDevice &output, const ConsumeChunk &consume,
              WritebackQueue &queue) {
    QFile file(source);
    return openStreamSource(file) && copyFile(file, output, consume, queue);
}

} // namespace iput::core
