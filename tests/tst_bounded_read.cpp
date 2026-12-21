// SPDX-License-Identifier: GPL-3.0-or-later
#include "io/bounded-read.h"
#include "device/device_failure.h"
#include "library/m3u8.h"

#include <QFile>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>

using namespace iput::core;
using namespace Qt::StringLiterals;

namespace {

class UnreadableInput final : public QIODevice {
public:
    bool isSequential() const override { return true; }

protected:
    qint64 readData(char *, qint64) override {
        setErrorString(u"RAW-FILE-MARKER"_s);
        return -1;
    }
    qint64 writeData(const char *, qint64) override { return -1; }
};

class GrowingFile final : public QFile {
public:
    explicit GrowingFile(const QString &path) : QFile(path), m_writer(path) {}
    bool grew = false;

protected:
    qint64 readData(char *out, qint64 count) override {
        const auto bytes = QFile::readData(out, count);
        if (bytes > 0 && !grew)
            grew = m_writer.open(QIODevice::Append) && m_writer.write("x") == 1 && m_writer.flush();
        return bytes;
    }

private:
    QFile m_writer;
};

} // namespace

class BoundedReadTest : public QObject {
    Q_OBJECT

private slots:
    void rawFileErrorIsOnlyLogged() {
        UnreadableInput input;
        input.setObjectName(u"/private/file"_s);
        QVERIFY(input.open(QIODevice::ReadOnly | QIODevice::Unbuffered));
        QTest::ignoreMessage(QtWarningMsg,
                             QRegularExpression(u".*/private/file.*RAW-FILE-MARKER.*"_s));
        const auto error = readBounded(input, 1);
        QCOMPARE(error.error, BoundedReadError::Io);
        QCOMPARE(error.message, deviceFailureKey(DeviceFailure::FileUnavailable));
        QVERIFY(!error.message.contains(u"RAW-FILE-MARKER"));
        QVERIFY(!error.message.contains(input.objectName()));
    }
    void exactLimitAndOneOver_data() {
        using namespace InputBudget;
        QTest::addColumn<qint64>("limit");
        QTest::newRow("playlist") << qint64(playlist);
        QTest::newRow("app-settings") << qint64(appSettings);
        QTest::newRow("device-preferences") << qint64(devicePreferences);
        QTest::newRow("device-state") << qint64(deviceState);
        QTest::newRow("staging-identity") << qint64(stagingIdentity);
        QTest::newRow("sysinfo") << qint64(sysInfo);
        QTest::newRow("sysinfo-extended") << qint64(sysInfoExtended);
        QTest::newRow("cover-art") << qint64(coverArt);
        QTest::newRow("backup-manifest") << qint64(backupManifest);
        QTest::newRow("backup-state") << qint64(backupState);
        QTest::newRow("derivative-record") << qint64(derivativeRecord);
        QTest::newRow("device-rule") << qint64(deviceRule);
    }

    void exactLimitAndOneOver() {
        QFETCH(qint64, limit);
        const QTemporaryDir dir;
        const auto path = dir.filePath(u"input"_s);
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.resize(limit));
        const auto fits = readBounded(path, limit);
        QVERIFY(fits);
        QCOMPARE(fits.bytes.size(), limit);
        QVERIFY(file.resize(limit + 1));
        const auto excess = readBounded(path, limit);
        QCOMPARE(excess.error, BoundedReadError::TooLarge);
        QVERIFY(excess.bytes.isEmpty());
        QVERIFY(excess.message.contains(QString::number(limit)));
    }

    void growthDuringReadIsRejected() {
        const QTemporaryDir dir;
        const auto path = dir.filePath(u"growing"_s);
        QFile writer(path);
        QVERIFY(writer.open(QIODevice::WriteOnly));
        QCOMPARE(writer.write("abcdef"), 6);
        writer.close();
        GrowingFile input(path);
        QVERIFY(input.open(QIODevice::ReadOnly | QIODevice::Unbuffered));
        QCOMPARE(input.size(), 6);
        const auto result = readBounded(input, 6);
        QVERIFY(input.grew);
        QCOMPARE(input.size(), 7);
        QCOMPARE(result.error, BoundedReadError::TooLarge);
        QVERIFY(result.bytes.isEmpty());
    }

    void ioErrorsAreNotOversizeErrors() {
        const QTemporaryDir dir;
        QCOMPARE(readBounded(dir.filePath(u"missing"_s), 1).error, BoundedReadError::Io);
        QCOMPARE(readBounded(dir.path(), 1).error, BoundedReadError::Io);
        QCOMPARE(readBounded(QString(1, u'\0'), 1).error, BoundedReadError::Io);
    }

    void playlistReaderUsesItsOwnBudget() {
        const QTemporaryDir dir;
        const auto path = dir.filePath(u"list.m3u8"_s);
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.resize(InputBudget::playlist + 1));
        QCOMPARE(readPlaylistBytes(path).error, BoundedReadError::TooLarge);
    }
};

QTEST_GUILESS_MAIN(BoundedReadTest)
#include "tst_bounded_read.moc"
