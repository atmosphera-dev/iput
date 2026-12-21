// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArrayView>
#include <QList>
#include <QMutex>
#include <QString>
#include <functional>
#include <memory>

class QFile;
class QFileDevice;

namespace iput::core {

// Copies queue their writeback instead of waiting for it. Once the queue holds
// more than either limit, the oldest half is settled in one pass.
inline constexpr qsizetype writebackQueueFiles = 64;
inline constexpr qint64 writebackQueueBytes = 32 * 1024 * 1024;

struct WritebackRange {
    std::shared_ptr<const int> fd; // The queue's own duplicate of the written descriptor.
    qint64 offset = 0;
    qint64 length = 0;
};

struct WritebackOps {
    // Starts writeback of a freshly written range without waiting for it.
    std::function<bool(int fd, qint64 offset, qint64 length)> start;
    // One blocking pass: waits until the ranges are written back, then drops their
    // now-clean pages from the cache. It only releases cache; durability stays with
    // the callers' fsync/commit points.
    std::function<void(const QList<WritebackRange> &ranges)> settle;
};

WritebackOps systemWritebackOps();

// Bounds the cache charge of written files without making each copy wait for
// its own writeback. Thread-safe; settling happens outside the lock.
class WritebackQueue {
public:
    explicit WritebackQueue(WritebackOps ops = systemWritebackOps(),
                            qsizetype maxFiles = writebackQueueFiles,
                            qint64 maxBytes = writebackQueueBytes);
    WritebackQueue(const WritebackQueue &) = delete;
    WritebackQueue &operator=(const WritebackQueue &) = delete;
    ~WritebackQueue();

    // The process-wide queue. Jobs flush it when they end, and so do the
    // existing durability points after their fsync/commit.
    static WritebackQueue &shared();

    // Identifies one output so its consecutive ranges share one entry.
    quint64 newFile();
    bool add(quint64 file, int fd, qint64 offset, qint64 length);
    void flush();

    qsizetype files() const;
    qint64 bytes() const;

private:
    struct Entry {
        quint64 file = 0;
        WritebackRange range;
    };
    QList<WritebackRange> takeOldestLocked();

    const WritebackOps m_ops;
    const qsizetype m_maxFiles;
    const qint64 m_maxBytes;
    mutable QMutex m_mutex;
    QList<Entry> m_entries;
    qint64 m_bytes = 0;
    quint64 m_nextFile = 0;
};

// The view is valid only for the call. Return false to stop the stream.
using ConsumeChunk = std::function<bool(QByteArrayView)>;

bool streamFile(const QString &path, const ConsumeChunk &consume);
// Only the requested range is delivered; neither overload moves a file cursor.
bool streamRange(const QString &path, qint64 offset, qint64 length, const ConsumeChunk &consume);
bool streamRange(int fd, qint64 offset, qint64 length, const ConsumeChunk &consume);

// Devices start at offset zero; the output is a new file owned by the caller.
// The caller publishes/commits it only on success. The written ranges go to the
// writeback queue, so publishing never waits for writeback.
bool copyFile(QFile &source, QFileDevice &output, const ConsumeChunk &consume = {},
              WritebackQueue &queue = WritebackQueue::shared());
bool copyFile(const QString &source, QFileDevice &output, const ConsumeChunk &consume = {},
              WritebackQueue &queue = WritebackQueue::shared());

} // namespace iput::core
