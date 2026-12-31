// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/ipod_preferences.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>
#include <sys/stat.h>

using namespace iput::core;
using namespace Qt::StringLiterals;

namespace {
QByteArray preferencesBytes(qsizetype size = 2956, quint16 city = 1, quint8 language = 0) {
    QByteArray bytes(size, '\x5a');
    if (size >= 0xb72) {
        qToLittleEndian(city, bytes.data() + 0xb70);
        bytes[0xaf8] = char(language);
    }
    return bytes;
}

bool writePreferences(const QString &mount, const QByteArray &bytes) {
    if (!QDir(mount).mkpath(u"iPod_Control/Device"_s))
        return false;
    QFile file(QDir(mount).filePath(u"iPod_Control/Device/Preferences"_s));
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
} // namespace

class IpodPreferencesTest : public QObject {
    Q_OBJECT
private slots:
    void supportedSizes_data() {
        QTest::addColumn<int>("size");
        QTest::newRow("classic-nano3") << 2952;
        QTest::newRow("classic-observed") << 2956;
        QTest::newRow("nano4") << 2960;
    }

    void supportedSizes() {
        QFETCH(int, size);
        const auto bytes = preferencesBytes(size, 6);
        const auto before = bytes;
        const auto facts = parseIpodPreferences(bytes);
        QCOMPARE(facts.timeZone, u"Los Angeles"_s);
        QCOMPARE(facts.language, u"English"_s);
        QCOMPARE(bytes, before);
    }

    void rejectsOtherSizes() {
        for (const auto size :
             {0, 1, 0xaf8, 0xb70, 2892, 2924, 2951, 2953, 2955, 2957, 2959, 2961, 64 * 1024}) {
            const auto facts = parseIpodPreferences(preferencesBytes(size));
            QVERIFY2(facts.timeZone.isEmpty(), qPrintable(QString::number(size)));
            QVERIFY2(facts.language.isEmpty(), qPrintable(QString::number(size)));
        }
    }

    void knownCities_data() {
        QTest::addColumn<quint16>("id");
        QTest::addColumn<QString>("name");
        QTest::newRow("california") << quint16(0x01) << u"California"_s;
        QTest::newRow("chicago") << quint16(0x02) << u"Chicago"_s;
        QTest::newRow("los-angeles") << quint16(0x06) << u"Los Angeles"_s;
        QTest::newRow("san-francisco") << quint16(0x09) << u"San Francisco"_s;
        QTest::newRow("san-jose") << quint16(0x18) << u"San Jose"_s;
        QTest::newRow("st-louis") << quint16(0x1a) << u"St. Louis"_s;
        QTest::newRow("knoxville") << quint16(0x24) << u"Knoxville"_s;
        QTest::newRow("new-york") << quint16(0x29) << u"New York"_s;
        QTest::newRow("washington") << quint16(0x30) << u"Washington, DC"_s;
        QTest::newRow("st-johns") << quint16(0x39) << u"St. John's"_s;
        QTest::newRow("rio") << quint16(0x41) << u"Rio de Janeiro"_s;
        QTest::newRow("london") << quint16(0x4f) << u"London"_s;
        QTest::newRow("zurich") << quint16(0x70) << u"Zurich"_s;
        QTest::newRow("kyiv") << quint16(0x7c) << u"Kyiv"_s;
        QTest::newRow("dar-es-salaam") << quint16(0x85) << u"Dar es Salaam"_s;
        QTest::newRow("tashkent") << quint16(0x98) << u"Tashkent"_s;
        QTest::newRow("kuala-lumpur") << quint16(0xa0) << u"Kuala Lumpur"_s;
        QTest::newRow("sydney") << quint16(0xaf) << u"Sydney"_s;
        QTest::newRow("chennai") << quint16(0xb9) << u"Chennai (Madras)"_s;
        QTest::newRow("mumbai") << quint16(0xbc) << u"Mumbai (Bombay)"_s;
        QTest::newRow("tokyo") << quint16(0xc2) << u"Tokyo"_s;
        QTest::newRow("phnom-penh") << quint16(0xcd) << u"Phnom Penh"_s;
    }

    void knownCities() {
        QFETCH(quint16, id);
        QFETCH(QString, name);
        QCOMPARE(parseIpodPreferences(preferencesBytes(2956, id)).timeZone, name);
    }

    void allListedIdsAndNoOthers() {
        for (quint16 id = 1; id <= 0xcd; ++id)
            QVERIFY2(!parseIpodPreferences(preferencesBytes(2956, id)).timeZone.isEmpty(),
                     qPrintable(QString::number(id, 16)));
        for (const quint16 id : {0, 0xce, 0xff, 0x100, 0x106, 0x601, 0xffff}) {
            const auto facts = parseIpodPreferences(preferencesBytes(2956, id));
            QVERIFY(facts.timeZone.isEmpty());
            QCOMPARE(facts.language, u"English"_s);
        }
    }

    void languageIsIndependentAndOneByte() {
        for (const auto language : {1, 2, 0x7f, 0xff}) {
            const auto facts = parseIpodPreferences(preferencesBytes(2956, 6, quint8(language)));
            QCOMPARE(facts.timeZone, u"Los Angeles"_s);
            QVERIFY(facts.language.isEmpty());
        }
        const auto unknown = parseIpodPreferences(preferencesBytes(2956, 0xffff, 0xff));
        QVERIFY(unknown.timeZone.isEmpty());
        QVERIFY(unknown.language.isEmpty());
        // Nonzero adjacent bytes are unknown fields, not part of the language.
        QCOMPARE(parseIpodPreferences(preferencesBytes()).language, u"English"_s);
    }

    void readerIsReadOnly_data() { supportedSizes_data(); }

    void readerIsReadOnly() {
        QFETCH(int, size);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto bytes = preferencesBytes(size, 6);
        QVERIFY(writePreferences(temp.path(), bytes));
        const auto path = temp.filePath(u"iPod_Control/Device/Preferences"_s);
        QFile file(path);
        QVERIFY(file.setPermissions(QFileDevice::ReadOwner));
        const auto modified = QFileInfo(path).lastModified();
        const auto facts = readIpodPreferences(temp.path());
        QVERIFY(facts);
        QCOMPARE(facts->timeZone, u"Los Angeles"_s);
        QCOMPARE(facts->language, u"English"_s);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), bytes);
        QCOMPARE(QFileInfo(path).lastModified(), modified);
        QCOMPARE(file.permissions(), QFileDevice::ReadOwner | QFileDevice::ReadUser);
    }

    void readerOmitsMissingInvalidAndOversizedFiles() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto absent = readIpodPreferences(temp.path());
        QVERIFY(absent);
        QVERIFY(absent->timeZone.isEmpty() && absent->language.isEmpty());
        QVERIFY(QDir(temp.path()).mkpath(u"iPod_Control"_s));
        QVERIFY(readIpodPreferences(temp.path()));
        QVERIFY(QDir(temp.path()).mkpath(u"iPod_Control/Device"_s));
        const auto absentFile = readIpodPreferences(temp.path());
        QVERIFY(absentFile);
        QVERIFY(absentFile->timeZone.isEmpty() && absentFile->language.isEmpty());
        QVERIFY(writePreferences(temp.path(), preferencesBytes(2953)));
        const auto unsupported = readIpodPreferences(temp.path());
        QVERIFY(unsupported);
        QVERIFY(unsupported->timeZone.isEmpty() && unsupported->language.isEmpty());
        QVERIFY(writePreferences(temp.path(), preferencesBytes(64 * 1024)));
        const auto oversized = readIpodPreferences(temp.path());
        QVERIFY(oversized);
        QVERIFY(oversized->timeZone.isEmpty() && oversized->language.isEmpty());
        QVERIFY(writePreferences(temp.path(), preferencesBytes(2956, 0xffff, 0xff)));
        const auto unknown = readIpodPreferences(temp.path());
        QVERIFY(unknown);
        QVERIFY(unknown->timeZone.isEmpty());
        QVERIFY(unknown->language.isEmpty());
        QVERIFY(!readIpodPreferences(u""_s));
        QVERIFY(!readIpodPreferences(u"relative"_s));
        QVERIFY(!readIpodPreferences(temp.path() + QChar(u'\0') + u"tail"));
        QVERIFY(!readIpodPreferences(temp.filePath(u"missing-mount"_s)));
    }

    void readerRejectsLinks_data() {
        QTest::addColumn<QString>("linked");
        QTest::newRow("mount") << u"."_s;
        QTest::newRow("control") << u"iPod_Control"_s;
        QTest::newRow("device") << u"iPod_Control/Device"_s;
        QTest::newRow("preferences") << u"iPod_Control/Device/Preferences"_s;
    }

    void readerRejectsLinks() {
        QFETCH(QString, linked);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto mount = temp.filePath(u"mount"_s);
        QVERIFY(writePreferences(mount, preferencesBytes()));
        const auto original = QDir::cleanPath(QDir(mount).filePath(linked));
        const auto moved = temp.filePath(u"elsewhere"_s);
        QVERIFY(QDir().rename(original, moved));
        QVERIFY(QFile::link(moved, original));
        const auto facts = readIpodPreferences(mount);
        QVERIFY(!facts);
        // A trailing slash must not turn a mount symlink into a followed directory.
        QVERIFY(!readIpodPreferences(mount + u'/'));
    }

    void readerRejectsNonRegularFiles() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto path = temp.filePath(u"iPod_Control/Device/Preferences"_s);
        QVERIFY(QDir().mkpath(path));
        QVERIFY(!readIpodPreferences(temp.path()));
        QVERIFY(QDir().rmdir(path));
        QVERIFY(::mkfifo(QFile::encodeName(path).constData(), 0600) == 0);
        const auto facts = readIpodPreferences(temp.path());
        QVERIFY(!facts);
    }

    void readerReportsPermissionFailure() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QVERIFY(writePreferences(temp.path(), preferencesBytes()));
        const auto path = temp.filePath(u"iPod_Control/Device/Preferences"_s);
        QVERIFY(QFile::setPermissions(path, {}));
        QVERIFY(!readIpodPreferences(temp.path()));
    }
};

QTEST_GUILESS_MAIN(IpodPreferencesTest)
#include "tst_ipod_preferences.moc"
