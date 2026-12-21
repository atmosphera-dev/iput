// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/conversion_cache.h"
#include "io/one-pass-io.h"

#include <QFile>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <fcntl.h>
#include <optional>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

using namespace iput::core;

namespace {

constexpr qint64 fixtureBytes = 64 * 1024 * 1024;
constexpr qsizetype chunkBytes = 1024 * 1024;

bool writeFixture(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    const QByteArray chunk(chunkBytes, 'x');
    for (qint64 offset = 0; offset < fixtureBytes; offset += chunk.size()) {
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

    void copyDropsDestinationCacheBeforePublishing() {
        const QTemporaryDir dir;
        const auto source = dir.filePath(QStringLiteral("source"));
        const auto target = dir.filePath(QStringLiteral("target"));
        QVERIFY(writeFixture(source));
        QFile support(source);
        QVERIFY(support.open(QIODevice::ReadOnly));
        const auto before = residentPages(support);
        QVERIFY(before);
        QVERIFY(*before >= fixtureBytes / ::sysconf(_SC_PAGESIZE) * 9 / 10);
        if (::posix_fadvise(support.handle(), 0, 0, POSIX_FADV_DONTNEED) != 0)
            QSKIP("The fixture filesystem rejects POSIX_FADV_DONTNEED");
        const auto advised = residentPages(support);
        QVERIFY(advised);
        if (*advised > *before / 20)
            QSKIP("The fixture filesystem does not discard clean pages after the cache hint");

        QSaveFile out(target);
        QVERIFY(out.open(QIODevice::WriteOnly));
        qint64 copiedBytes = 0;
        QVERIFY(copyFile(source, out, [&](QByteArrayView bytes) {
            copiedBytes += bytes.size();
            return true;
        }));
        QCOMPARE(copiedBytes, fixtureBytes);
        QVERIFY(!QFile::exists(target));
        QVERIFY(out.commit());
        QFile result(target);
        QVERIFY(result.open(QIODevice::ReadOnly));
        const auto after = residentPages(result);
        QVERIFY(after);
        QVERIFY2(*after <= *before / 20, qPrintable(QString::number(*after)));
        QCOMPARE(sha256File(target), sha256File(source));
    }

    void copyKeepsDestinationCacheBoundedWhileCopying() {
        const QTemporaryDir dir;
        const auto source = dir.filePath(QStringLiteral("source"));
        QVERIFY(writeFixture(source));
        QFile support(source);
        QVERIFY(support.open(QIODevice::ReadOnly));
        const auto before = residentPages(support);
        QVERIFY(before);
        if (::posix_fadvise(support.handle(), 0, 0, POSIX_FADV_DONTNEED) != 0)
            QSKIP("The fixture filesystem rejects POSIX_FADV_DONTNEED");
        const auto advised = residentPages(support);
        QVERIFY(advised);
        if (*advised > *before / 20)
            QSKIP("The fixture filesystem does not discard clean pages after the cache hint");

        QFile out(dir.filePath(QStringLiteral("target")));
        QVERIFY(out.open(QIODevice::ReadWrite | QIODevice::NewOnly));
        const auto page = ::sysconf(_SC_PAGESIZE);
        qint64 copiedBytes = 0;
        qsizetype mostBehind = 0;
        QVERIFY(copyFile(source, out, [&](QByteArrayView bytes) {
            copiedBytes += bytes.size();
            // Everything but the chunk still in flight has already been dropped.
            if (const auto behind = copiedBytes - chunkBytes; behind > 0) {
                const auto resident = residentPages(out, 0, behind);
                if (!resident)
                    return false;
                mostBehind = std::max(mostBehind, *resident);
            }
            return true;
        }));
        QCOMPARE(copiedBytes, fixtureBytes);
        QVERIFY2(mostBehind <= chunkBytes / page, qPrintable(QString::number(mostBehind)));
        QCOMPARE(sha256File(out.fileName()), sha256File(source));
    }
};

QTEST_GUILESS_MAIN(OnePassIoTest)
#include "tst_one_pass_io.moc"
