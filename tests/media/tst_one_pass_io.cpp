// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/conversion_cache.h"
#include "io/one-pass-io.h"

#include <QFile>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <csignal>
#include <functional>
#include <memory>
#include <fcntl.h>
#include <optional>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

using namespace iput::core;

namespace {

constexpr qint64 fixtureBytes = 64 * 1024 * 1024;
constexpr qsizetype chunkBytes = 1024 * 1024;

bool writeFixture(const QString &path, qint64 bytes = fixtureBytes) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    const QByteArray chunk(qMin<qint64>(chunkBytes, bytes), 'x');
    for (qint64 offset = 0; offset < bytes; offset += chunk.size()) {
        if (file.write(chunk) != chunk.size())
            return false;
    }
    return file.flush() && ::fdatasync(file.handle()) == 0;
}

std::optional<qsizetype> residentPages(const QFile &file, qint64 offset = 0,
                                       qint64 length = fixtureBytes) {
    const auto page = ::sysconf(_SC_PAGESIZE);
    if (page <= 0)
        return std::nullopt;
    std::vector<unsigned char> pages((length + page - 1) / page);
    void *address = ::mmap(nullptr, length, PROT_NONE, MAP_PRIVATE, file.handle(), offset);
    if (address == MAP_FAILED)
        return std::nullopt;
    const int result = ::mincore(address, length, pages.data());
    ::munmap(address, length);
    if (result != 0)
        return std::nullopt;
    return std::ranges::count_if(pages, [](unsigned char pageInfo) { return pageInfo & 1; });
}

qsizetype pagesIn(qint64 bytes) {
    return qsizetype(bytes / ::sysconf(_SC_PAGESIZE));
}

// Makes writes past a size fail with EFBIG, the way a full disk fails them.
bool limitFileSize(rlim_t bytes) {
    ::signal(SIGXFSZ, SIG_IGN);
    struct rlimit limit{};
    if (::getrlimit(RLIMIT_FSIZE, &limit) != 0)
        return false;
    limit.rlim_cur = qMin(bytes, limit.rlim_max);
    return ::setrlimit(RLIMIT_FSIZE, &limit) == 0;
}

// Checks support independently of the implementation under test: a freshly
// written, synced fixture must be resident, then gone after the cache hint.
const char *cacheHintUnsupported(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return "Cannot open the fixture";
    const auto before = residentPages(file, 0, file.size());
    if (::posix_fadvise(file.handle(), 0, 0, POSIX_FADV_DONTNEED) != 0)
        return "The fixture filesystem rejects POSIX_FADV_DONTNEED";
    const auto advised = residentPages(file, 0, file.size());
    if (!before || !advised || *advised > *before / 20)
        return "The fixture filesystem does not discard clean pages after the cache hint";
    return nullptr;
}

} // namespace

class OnePassIoTest : public QObject {
    Q_OBJECT

private slots:
    void fingerprintDropsCache() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath(QStringLiteral("source"));
        QVERIFY(writeFixture(path));
        QFile plain(path);
        QVERIFY(plain.open(QIODevice::ReadOnly));
        qint64 bytes = 0;
        while (!plain.atEnd()) {
            const auto chunk = plain.read(chunkBytes);
            QVERIFY(!chunk.isEmpty());
            bytes += chunk.size();
        }
        QCOMPARE(bytes, fixtureBytes);
        const auto before = residentPages(plain);
        QVERIFY(before);
        QVERIFY(*before >= fixtureBytes / ::sysconf(_SC_PAGESIZE) * 9 / 10);

        QVERIFY(!sha256File(path).isEmpty());
        const auto after = residentPages(plain);
        QVERIFY(after);
        // Check support independently of the implementation under test.
        if (::posix_fadvise(plain.handle(), 0, 0, POSIX_FADV_DONTNEED) != 0)
            QSKIP("The fixture filesystem rejects POSIX_FADV_DONTNEED");
        const auto advised = residentPages(plain);
        QVERIFY(advised);
        if (*advised > *before / 20)
            QSKIP("The fixture filesystem does not discard clean pages after the cache hint");
        QVERIFY2(*after <= *before / 20, qPrintable(QString::number(*after)));
    }

    void streamReportsChunksAndStopsOnRequest() {
        const QTemporaryDir dir;
        const auto path = dir.filePath(QStringLiteral("source"));
        QFile file(path);
        const QByteArray expected(chunkBytes + 31, 'z');
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(expected), expected.size());
        file.close();

        QList<qsizetype> sizes;
        QByteArray actual;
        QVERIFY(streamFile(path, [&](QByteArrayView bytes) {
            sizes.append(bytes.size());
            actual.append(bytes);
            return true;
        }));
        QCOMPARE(actual, expected);
        QCOMPARE(sizes, (QList<qsizetype>{chunkBytes, 31}));

        qsizetype stoppedBytes = 0;
        QVERIFY(!streamFile(path, [&](QByteArrayView bytes) {
            stoppedBytes += bytes.size();
            return false;
        }));
        QCOMPARE(stoppedBytes, chunkBytes);
    }

    void streamRejectsNonRegularOrChangedInput() {
        const QTemporaryDir dir;
        const auto missing = dir.filePath(QStringLiteral("missing"));
        const auto fifo = dir.filePath(QStringLiteral("fifo"));
        QCOMPARE(::mkfifo(QFile::encodeName(fifo).constData(), 0600), 0);
        const auto consume = [](QByteArrayView) { return true; };
        QVERIFY(!streamFile(missing, consume));
        QVERIFY(!streamFile(fifo, consume));
        QVERIFY(!streamFile(dir.path(), consume));

        const auto path = dir.filePath(QStringLiteral("growing"));
        QFile writer(path);
        QVERIFY(writer.open(QIODevice::WriteOnly));
        QCOMPARE(writer.write("old"), 3);
        QVERIFY(writer.flush());
        QByteArray delivered;
        QVERIFY(!streamFile(path, [&](QByteArrayView bytes) {
            delivered.append(bytes);
            return writer.write("new") == 3 && writer.flush();
        }));
        QCOMPARE(delivered, QByteArray("old"));
        QCOMPARE(writer.size(), 6);
    }

    void rangePreservesCursorAndDeliversExactBytes() {
        const QTemporaryDir dir;
        const auto path = dir.filePath(QStringLiteral("source"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadWrite));
        QCOMPARE(file.write("prefixpayloadsuffix"), 19);
        QVERIFY(file.flush());
        QVERIFY(file.seek(1));
        QByteArray actual;
        const auto take = [&](QByteArrayView bytes) {
            actual.append(bytes);
            return true;
        };
        QVERIFY(streamRange(file.handle(), 6, 7, take));
        QCOMPARE(file.pos(), 1);
        QCOMPARE(file.read(1), QByteArray("r"));
        QCOMPARE(actual, QByteArray("payload"));
        QVERIFY(streamRange(path, 19, 0, take));
        QVERIFY(!streamRange(path, -1, 1, take));
        QVERIFY(!streamRange(path, 19, 1, take));
        QVERIFY(!streamRange(path, 0, -1, take));
        QCOMPARE(actual, QByteArray("payload"));
    }

    void rangeDropsOnlyCoveredCache() {
        constexpr qint64 begin = 8 * chunkBytes;
        constexpr qint64 length = 48 * chunkBytes;
        const QTemporaryDir dir;
        const auto path = dir.filePath(QStringLiteral("source"));
        QVERIFY(writeFixture(path));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto before = residentPages(file, begin, length);
        QVERIFY(before);
        QVERIFY(*before >= length / ::sysconf(_SC_PAGESIZE) * 9 / 10);
        qint64 total = 0;
        QVERIFY(streamRange(path, begin + 1, length - 2, [&](QByteArrayView bytes) {
            total += bytes.size();
            return true;
        }));
        QCOMPARE(total, length - 2);
        const auto after = residentPages(file, begin, length);
        const auto outside = residentPages(file, 0, begin);
        QVERIFY(after && outside);
        if (::posix_fadvise(file.handle(), begin, length, POSIX_FADV_DONTNEED) != 0)
            QSKIP("The fixture filesystem rejects POSIX_FADV_DONTNEED");
        const auto advised = residentPages(file, begin, length);
        QVERIFY(advised);
        if (*advised > *before / 20)
            QSKIP("The fixture filesystem does not discard clean pages after the cache hint");
        QVERIFY2(*after <= *before / 20, qPrintable(QString::number(*after)));
        QVERIFY(*outside >= begin / ::sysconf(_SC_PAGESIZE) * 9 / 10);
    }

    void copyHashesTheBytesItCopies() {
        const QTemporaryDir dir;
        const auto source = dir.filePath(QStringLiteral("source"));
        const auto target = dir.filePath(QStringLiteral("target"));
        constexpr qint64 bytes = 2 * chunkBytes + 7;
        QVERIFY(writeFixture(source, 2 * chunkBytes));
        QFile tail(source);
        QVERIFY(tail.open(QIODevice::Append));
        QCOMPARE(tail.write("the end"), 7);
        tail.close();
        qint64 read = 0;
        const auto count = [&](QByteArrayView chunk) {
            read += chunk.size();
            return true;
        };
        const auto copied = copyAndHash(OpenMediaGeneration(source, true), target, count);
        QCOMPARE(copied.failure, CopyFailure::None);
        QCOMPARE(read, bytes);
        QCOMPARE(copied.sha256, sha256File(source));
        QCOMPARE(sha256File(target), copied.sha256);
        // An existing file is never replaced.
        QVERIFY(writeFixture(source, chunkBytes));
        QCOMPARE(copyAndHash(OpenMediaGeneration(source, true), target).failure,
                 CopyFailure::Write);
        QCOMPARE(sha256File(target), copied.sha256);
    }

    void copyReportsWhyItFailed() {
        const QTemporaryDir dir;
        const auto source = dir.filePath(QStringLiteral("source"));
        const auto target = [&](const char *name) {
            return dir.filePath(QString::fromLatin1(name));
        };
        QCOMPARE(copyAndHash(OpenMediaGeneration(source, true), target("missing")).failure,
                 CopyFailure::Read);
        QVERIFY(!QFile::exists(target("missing")));
        QVERIFY(writeFixture(source, 3 * chunkBytes));

        const auto change = [&](const std::function<bool()> &apply) {
            return [&, apply, done = false](QByteArrayView) mutable {
                return std::exchange(done, true) || apply();
            };
        };
        QFile writer(source);
        QVERIFY(writer.open(QIODevice::Append));
        const auto grown =
            copyAndHash(OpenMediaGeneration(source, true), target("grown"),
                        change([&] { return writer.write("more") == 4 && writer.flush(); }));
        QCOMPARE(grown.failure, CopyFailure::Changed);
        QVERIFY(grown.sha256.isEmpty());

        const auto removed = copyAndHash(OpenMediaGeneration(source, true), target("removed"),
                                         change([&] { return QFile::remove(source); }));
        QCOMPARE(removed.failure, CopyFailure::Read); // Gone, not changed.

        QVERIFY(writeFixture(source, 3 * chunkBytes));
        const auto stopped = copyAndHash(OpenMediaGeneration(source, true), target("stopped"),
                                         [](QByteArrayView) { return false; });
        QCOMPARE(stopped.failure, CopyFailure::Cancelled);
        QVERIFY(stopped.sha256.isEmpty());

        QCOMPARE(copyAndHash(OpenMediaGeneration(source, true), target("no-folder/file")).failure,
                 CopyFailure::Write);
        // A full disk is the target's failure, never a reason to blame the iPod.
        QVERIFY(limitFileSize(chunkBytes));
        const auto full = copyAndHash(OpenMediaGeneration(source, true), target("full"));
        QVERIFY(limitFileSize(RLIM_INFINITY));
        QCOMPARE(full.failure, CopyFailure::Write);
    }

    void copyToAFullDiskSaysSo() {
        const QTemporaryDir dir;
        const auto source = dir.filePath(QStringLiteral("source"));
        QVERIFY(writeFixture(source, 2 * chunkBytes));
        QFile full(QStringLiteral("/dev/full")); // The kernel's own ENOSPC.
        QVERIFY(full.open(QIODevice::WriteOnly));
        const auto copied = copyAndHashInto(OpenMediaGeneration(source, true), full);
        QCOMPARE(copied.failure, CopyFailure::NoSpace);
        QVERIFY(copied.sha256.isEmpty());
    }

    void copyDropsDestinationCacheWhenQueueFlushes() {
        const QTemporaryDir dir;
        const auto source = dir.filePath(QStringLiteral("source"));
        const auto target = dir.filePath(QStringLiteral("target"));
        QVERIFY(writeFixture(source));
        if (const auto reason = cacheHintUnsupported(source))
            QSKIP(reason);

        WritebackQueue queue;
        QSaveFile out(target);
        QVERIFY(out.open(QIODevice::WriteOnly));
        qint64 copiedBytes = 0;
        QVERIFY(copyFile(
            source, out,
            [&](QByteArrayView bytes) {
                copiedBytes += bytes.size();
                return true;
            },
            queue));
        QCOMPARE(copiedBytes, fixtureBytes);
        QVERIFY(!QFile::exists(target));
        QVERIFY(out.commit());
        // Publishing left the tail queued; the flush at the job's end drops it.
        QVERIFY(queue.bytes() > 0 && queue.bytes() <= writebackQueueBytes);
        queue.flush();
        QCOMPARE(queue.files(), 0);
        QFile result(target);
        QVERIFY(result.open(QIODevice::ReadOnly));
        const auto after = residentPages(result);
        QVERIFY(after);
        QVERIFY2(*after <= pagesIn(fixtureBytes) / 20, qPrintable(QString::number(*after)));
        QCOMPARE(sha256File(target), sha256File(source));
    }

    void copyKeepsDestinationCacheBoundedWhileCopying() {
        const QTemporaryDir dir;
        const auto source = dir.filePath(QStringLiteral("source"));
        QVERIFY(writeFixture(source));
        if (const auto reason = cacheHintUnsupported(source))
            QSKIP(reason);

        WritebackQueue queue;
        QFile out(dir.filePath(QStringLiteral("target")));
        QVERIFY(out.open(QIODevice::ReadWrite | QIODevice::NewOnly));
        qint64 copiedBytes = 0;
        qsizetype mostResident = 0;
        QVERIFY(copyFile(
            source, out,
            [&](QByteArrayView bytes) {
                copiedBytes += bytes.size();
                const auto resident = residentPages(out, 0, copiedBytes);
                if (!resident)
                    return false;
                mostResident = std::max(mostResident, *resident);
                return true;
            },
            queue));
        QCOMPARE(copiedBytes, fixtureBytes);
        QVERIFY2(mostResident <= pagesIn(writebackQueueBytes),
                 qPrintable(QString::number(mostResident)));
        // Consecutive ranges of one output stay one entry.
        QCOMPARE(queue.files(), 1);
        queue.flush();
        QCOMPARE(sha256File(out.fileName()), sha256File(source));
    }

    void copyKeepsCacheBoundedAcrossManySmallFiles() {
        constexpr qint64 smallBytes = 256 * 1024;
        constexpr int count = int(2 * writebackQueueBytes / smallBytes);
        static_assert(count > writebackQueueFiles);
        const QTemporaryDir dir;
        const auto source = dir.filePath(QStringLiteral("source"));
        QVERIFY(writeFixture(source, smallBytes));
        if (const auto reason = cacheHintUnsupported(source))
            QSKIP(reason);

        WritebackQueue queue;
        std::vector<std::unique_ptr<QFile>> outputs;
        qsizetype mostResident = 0;
        for (int i = 0; i < count; ++i) {
            auto &out = outputs.emplace_back(
                std::make_unique<QFile>(dir.filePath(QStringLiteral("out-%1").arg(i))));
            QVERIFY(out->open(QIODevice::ReadWrite | QIODevice::NewOnly));
            QVERIFY(copyFile(source, *out, {}, queue));
            qsizetype resident = 0;
            for (const auto &written : outputs) {
                const auto pages = residentPages(*written, 0, smallBytes);
                QVERIFY(pages);
                resident += *pages;
            }
            mostResident = std::max(mostResident, resident);
        }
        QVERIFY2(mostResident <= pagesIn(writebackQueueBytes),
                 qPrintable(QString::number(mostResident)));
        queue.flush();
        qsizetype left = 0;
        for (const auto &written : outputs)
            left += *residentPages(*written, 0, smallBytes);
        QVERIFY2(left <= pagesIn(count * smallBytes) / 20, qPrintable(QString::number(left)));
    }

    void smallFileCopiesSettleOncePerBatch() {
        constexpr int count = 1000;
        const QTemporaryDir dir;
        const auto source = dir.filePath(QStringLiteral("source"));
        QFile input(source);
        QVERIFY(input.open(QIODevice::WriteOnly));
        QCOMPARE(input.write("media"), 5);
        input.close();

        const auto system = systemWritebackOps();
        int started = 0;
        QList<qsizetype> settles;
        qint64 settledBytes = 0;
        WritebackQueue queue({[&](int fd, qint64 offset, qint64 length) {
                                  ++started;
                                  return system.start(fd, offset, length);
                              },
                              [&](const QList<WritebackRange> &ranges) {
                                  settles.append(ranges.size());
                                  for (const auto &range : ranges)
                                      settledBytes += range.length;
                                  system.settle(ranges);
                              }});
        for (int i = 0; i < count; ++i) {
            QFile out(dir.filePath(QStringLiteral("out-%1").arg(i)));
            QVERIFY(out.open(QIODevice::WriteOnly | QIODevice::NewOnly));
            QVERIFY(copyFile(source, out, {}, queue));
            QVERIFY(queue.files() <= writebackQueueFiles);
        }
        QCOMPARE(started, count);
        // No copy waited for its own writeback: every wait settled the oldest half.
        QVERIFY(!settles.isEmpty());
        for (const auto files : std::as_const(settles))
            QVERIFY2(files > writebackQueueFiles / 2, qPrintable(QString::number(files)));
        QVERIFY(settles.size() <= count / (writebackQueueFiles / 2));
        queue.flush();
        QCOMPARE(queue.files(), 0);
        QCOMPARE(queue.bytes(), 0);
        QCOMPARE(settledBytes, qint64(count) * 5);
    }
};

QTEST_GUILESS_MAIN(OnePassIoTest)
#include "tst_one_pass_io.moc"
