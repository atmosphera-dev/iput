// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/conversion_cache.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include <cerrno>
#include <sys/stat.h>

using namespace iput::core;
using namespace Qt::StringLiterals;

class ConversionCacheTest : public QObject {
    Q_OBJECT

private slots:
    void rejectsOversizedSidecarBeforePublishingMedia() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto recipe = QString(70000, u'x');
        const QByteArray hash(32, 'h');
        const auto out = dir.filePath(u"destination.m4v"_s);
        const auto build = [](const QString &path, QString *) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write("data", 4) == 4;
        };
        QString error;
        QVERIFY(!copyCachedDerivative(dir.path(), hash, recipe, out, build, nullptr, &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(!QFile::exists(out));
        QVERIFY(!QFile::exists(dir.filePath(cacheKey(hash, recipe) + u".m4v"_s)));
    }

    void sidecarFailureRollsBackUnpublishedMedia() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto recipe = u"recipe"_s;
        const QByteArray hash(32, 'h');
        const auto key = cacheKey(hash, recipe);
        const auto out = dir.filePath(u"destination.m4v"_s);
        const auto build = [&](const QString &path, QString *) {
            QFile file(path);
            return QDir(dir.path()).mkdir(key + u".json"_s) && file.open(QIODevice::WriteOnly) &&
                   file.write("data", 4) == 4;
        };
        QVERIFY(!copyCachedDerivative(dir.path(), hash, recipe, out, build, nullptr, nullptr));
        QVERIFY(!QFile::exists(dir.filePath(key + u".m4v"_s)));
    }

    void cancellationDuringFingerprint_data() {
        QTest::addColumn<bool>("hit");
        QTest::newRow("cache hit") << true;
        QTest::newRow("cache miss") << false;
    }

    void cancellationDuringFingerprint() {
        QFETCH(bool, hit);
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto recipe = u"recipe"_s;
        const QByteArray hash(32, 'h');
        const auto media = dir.filePath(cacheKey(hash, recipe) + u".m4v"_s);
        const auto out = dir.filePath(u"destination.m4v"_s);
        const auto build = [](const QString &path, QString *) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write("data", 4) == 4;
        };
        if (hit) {
            QVERIFY(copyCachedDerivative(dir.path(), hash, recipe, out, build, nullptr, nullptr));
            QVERIFY(QFile::remove(out));
        }
        std::atomic_bool cancelled{false};
        const auto fingerprint = [&](const QString &path) {
            cancelled = true;
            return sha256File(path);
        };
        QString error;
        QVERIFY(!copyCachedDerivative(dir.path(), hash, recipe, out, build, &cancelled, &error,
                                      fingerprint));
        QVERIFY(!QFile::exists(out));
        QCOMPARE(QFile::exists(media), hit);
        QCOMPARE(error, u"Conversion cancelled"_s);
    }

    void key() {
        const auto sha = QCryptographicHash::hash("source", QCryptographicHash::Sha256);
        const auto key = cacheKey(sha, u"recipe"_s);
        QCOMPARE(key.size(), 64);
        QCOMPARE(cacheKey(sha, u"recipe"_s), key);
        QVERIFY(cacheKey(sha, u"recipe2"_s) != key);
        QVERIFY(cacheKey(QByteArray(32, 'x'), u"recipe"_s) != key);
        QVERIFY(cacheKey("short", u"recipe"_s).isEmpty());
    }

    void copy_data() {
        QTest::addColumn<bool>("forceFallback");
        QTest::newRow("attempt-reflink") << false;
        QTest::newRow("buffered-fallback") << true;
    }

    void copy() {
        QFETCH(bool, forceFallback);
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto src = dir.filePath(u"source"_s);
        const auto dst = dir.filePath(u"destination"_s);
        QByteArray payload(1024 * 1024 + 31, 'a');
        payload[1024 * 1024] = '\0';
        QFile file(src);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(payload), payload.size());
        file.close();
        const auto copied = reflinkOrCopy(src, dst, forceFallback);
        QVERIFY(copied != CopyResult::Failed);
        if (forceFallback)
            QCOMPARE(copied, CopyResult::Copied);
        QCOMPARE(sha256File(src), QCryptographicHash::hash(payload, QCryptographicHash::Sha256));
        QCOMPARE(sha256File(dst), sha256File(src));
        QCOMPARE(reflinkOrCopy(src, dst), CopyResult::Failed);
        QVERIFY(!renameNewFile(src, dst));
        QFile edited(dst);
        QVERIFY(edited.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(edited.write("changed"), 7);
        edited.close();
        QVERIFY(sha256File(src) != sha256File(dst));
    }

    void workCopyIsPublishedOnceAndNeverReplaces_data() {
        QTest::addColumn<bool>("otherFilesystem");
        QTest::newRow("same filesystem") << false;
        QTest::newRow("another filesystem") << true;
    }

    void workCopyIsPublishedOnceAndNeverReplaces() {
        QFETCH(bool, otherFilesystem);
        const QTemporaryDir dir;
        const QTemporaryDir work(otherFilesystem ? u"/dev/shm/iput-XXXXXX"_s
                                                 : dir.filePath(u"work-XXXXXX"_s));
        QVERIFY(dir.isValid() && work.isValid());
        struct stat a{}, b{};
        QCOMPARE(::stat(QFile::encodeName(dir.path()).constData(), &a), 0);
        QCOMPARE(::stat(QFile::encodeName(work.path()).constData(), &b), 0);
        QCOMPARE(a.st_dev != b.st_dev, otherFilesystem);
        const auto put = [](const QString &path, const QByteArray &bytes) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
        };
        const auto copy = work.filePath(u"media.mp3"_s), taken = dir.filePath(u"taken.mp3"_s),
                   free = dir.filePath(u"free.mp3"_s);
        QVERIFY(put(copy, "music") && put(taken, "other"));
        const auto hash = sha256File(copy);
        int error = 0;
        QVERIFY(!publishWorkCopy(copy, hash, taken, &error));
        QCOMPARE(error, EEXIST);
        QCOMPARE(QFileInfo(taken).size(), 5);
        QVERIFY(sha256File(taken) != hash);
        // The work copy survives a name conflict, so the next name needs no second read.
        const auto moved = publishWorkCopy(copy, hash, free, &error);
        QVERIFY(moved);
        QVERIFY(moved->sameMovedObject(*FileGeneration::read(free)));
        QCOMPARE(error, 0);
        QCOMPARE(sha256File(free), hash);
        if (otherFilesystem) {
            const auto wrong = dir.filePath(u"wrong.mp3"_s);
            QVERIFY(!publishWorkCopy(copy, QByteArray(32, 'x'), wrong, &error));
            QVERIFY(!QFile::exists(wrong));
        }
        QCOMPARE(QDir(dir.path()).entryList({u".iput-copy-*"_s}, QDir::AllEntries | QDir::Hidden),
                 QStringList{});
    }

    void recognizesAFullDisk() {
        QVERIFY(isDiskFullError(qt_error_string(ENOSPC)));
        QVERIFY(isDiskFullError(qt_error_string(EDQUOT)));
        QVERIFY(!isDiskFullError(qt_error_string(EACCES)));
        QVERIFY(!isDiskFullError({}));
        QCOMPARE(workDirectoryFailure(qt_error_string(ENOSPC)), CopyFailure::NoSpace);
        QCOMPARE(workDirectoryFailure(qt_error_string(EDQUOT)), CopyFailure::NoSpace);
        QCOMPARE(workDirectoryFailure(qt_error_string(EACCES)), CopyFailure::Write);
    }

    void actualReflink() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto src = dir.filePath(u"source"_s);
        const auto dst = dir.filePath(u"destination"_s);
        QFile file(src);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(QByteArray(65536, 'a')), 65536);
        file.close();
        const auto result = reflinkOrCopy(src, dst);
        if (result == CopyResult::Copied)
            QSKIP("The temporary filesystem does not support FICLONE");
        QCOMPARE(result, CopyResult::Reflinked);
        QCOMPARE(sha256File(dst), sha256File(src));
    }
};

QTEST_GUILESS_MAIN(ConversionCacheTest)
#include "tst_conversion_cache.moc"
