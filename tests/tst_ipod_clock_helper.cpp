// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/ipod_clock_helper.h"
#include "device/ipod_clock_linux.h"

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QXmlStreamReader>
#include <QtTest>
#include <fcntl.h>
#include <sys/sysmacros.h>
#include <unistd.h>

using namespace iput::clock;
using namespace Qt::StringLiterals;

namespace {
constexpr auto guid = "000A27000000F00D";

class FakeSystem final : public System {
public:
    uid_t uid = 0;
    int opened = 42, flags = 0, opens = 0, closes = 0, calls = 0, stats = 0;
    QList<int> openFlags;
    QStringList paths;
    bool reopenOk = true, changedIdentity = false, changedNumber = false, changedType = false;
    QString removeOnReopen;
    bool statOk = true, clockOk = true, removed = false;
    mode_t mode = S_IFBLK;
    dev_t number = makedev(8, 16);
    int ioctlResult = 0;
    sg_io_hdr_t reply{};
    QByteArray cdb, payload;
    uid_t effectiveUid() override { return uid; }
    int openDevice(const char *path, int value) override {
        ++opens;
        flags = value;
        openFlags.append(value);
        paths.append(QString::fromLocal8Bit(path));
        if (opens > 1 && !removeOnReopen.isEmpty())
            QFile::remove(removeOnReopen);
        return opened < 0 || (opens > 1 && !reopenOk) ? -1 : opened + opens - 1;
    }
    bool deviceStat(int fd, struct stat &out) override {
        ++stats;
        if (!statOk || (removed && stats > 1) || fd != opened + stats - 1)
            return false;
        out.st_mode = mode;
        out.st_rdev = number;
        out.st_dev = 17;
        out.st_ino = 23;
        if (stats > 1) {
            if (changedIdentity)
                ++out.st_ino;
            if (changedNumber)
                out.st_rdev = makedev(8, 32);
            if (changedType)
                out.st_mode = S_IFCHR;
        }
        return true;
    }
    bool localTime(std::tm &out) override {
        out = {};
        out.tm_year = 126;
        out.tm_yday = 1;
        return clockOk;
    }
    int sendClock(int fd, unsigned long request, sg_io_hdr_t &io) override {
        ++calls;
        if (fd != opened + 1 || request != SG_IO || io.interface_id != 'S' ||
            io.dxfer_direction != SG_DXFER_TO_DEV || io.cmd_len != 10 || io.dxfer_len != 12 ||
            io.timeout != 5000 || !io.sbp || io.mx_sb_len != 32)
            return -1;
        cdb = QByteArray(reinterpret_cast<const char *>(io.cmdp), io.cmd_len);
        payload = QByteArray(static_cast<const char *>(io.dxferp), int(io.dxfer_len));
        io.status = reply.status;
        io.masked_status = reply.masked_status;
        io.msg_status = reply.msg_status;
        io.host_status = reply.host_status;
        io.driver_status = reply.driver_status;
        io.sb_len_wr = reply.sb_len_wr;
        io.info = reply.info;
        io.resid = reply.resid;
        return ioctlResult;
    }
    void closeDevice(int fd) override {
        if (fd == opened || fd == opened + 1)
            ++closes;
    }
};

bool put(const QString &root, const QString &name, const QByteArray &value) {
    const auto path = QDir(root).filePath(name);
    if (!QDir().mkpath(QFileInfo(path).path()))
        return false;
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(value) == value.size();
}

class FakeSysfs {
public:
    QTemporaryDir temp;
    QString root = temp.filePath(u"sys"_s);
    QString usb = root + u"/devices/pci/usb1/1-1"_s;
    QString disk = usb + u"/1-1:1.0/host/target/block/sdb"_s;
    bool create() {
        return QDir().mkpath(disk) && QDir().mkpath(root + u"/dev/block"_s) &&
               QDir().mkpath(root + u"/bus/usb"_s) &&
               QFile::link(disk, root + u"/dev/block/8:16"_s) &&
               QFile::link(root + u"/bus/usb"_s, usb + u"/subsystem"_s) &&
               put(disk, u"dev"_s, "8:16\n") &&
               put(disk, u"uevent"_s, "DEVNAME=sdb\nDEVTYPE=disk\n") &&
               put(usb, u"uevent"_s, "DEVTYPE=usb_device\n") && put(usb, u"idVendor"_s, "05ac\n") &&
               put(usb, u"idProduct"_s, "1261\n") && put(usb, u"serial"_s, QByteArray(guid) + '\n');
    }
    Exit run(FakeSystem &system, const char *node = "/dev/sdb", const char *expected = guid) {
        return setIpodClock(node, expected, system, root.toStdString());
    }
};
} // namespace

class IpodClockHelperTest : public QObject {
    Q_OBJECT
private slots:
    void acceptsOnlyCheckedDiskAndOneCommand() {
        FakeSysfs tree;
        QVERIFY(tree.create());
        FakeSystem system;
        QCOMPARE(tree.run(system), Exit::Success);
        QCOMPARE(system.opens, 2);
        QCOMPARE(system.openFlags,
                 QList<int>({O_PATH | O_NOFOLLOW | O_CLOEXEC, O_RDONLY | O_CLOEXEC | O_NONBLOCK}));
        QCOMPARE(system.paths, QStringList({u"/dev/sdb"_s, u"/proc/self/fd/42"_s}));
        QCOMPARE(system.closes, 2);
        QCOMPARE(system.calls, 1);
        QVERIFY(system.stats >= 2);
        QCOMPARE(system.cdb, QByteArray::fromHex("3b01000c000000000c00"));
        QCOMPARE(system.payload, QByteArray::fromHex("07ea00010000000000000000"));
    }

    void rootAndArguments() {
        FakeSysfs tree;
        QVERIFY(tree.create());
        FakeSystem system;
        system.uid = 1000;
        QCOMPARE(tree.run(system), Exit::NotAllowed);
        QCOMPARE(system.opens, 0);
        system.uid = 0;
        for (const auto *invalid : {"", "relative", "/dev/../sdb"})
            QCOMPARE(tree.run(system, invalid), Exit::NotAllowed);
        for (const auto *invalid : {"", "0000000000000000", "000A27000000F00", "+000A27000000F00D",
                                    "000A27000000F00D\n", "0x000A27000000F00D"})
            QCOMPARE(tree.run(system, "/dev/sdb", invalid), Exit::NotAllowed);
        QCOMPARE(system.opens, 0);
        QCOMPARE(tree.run(system, "/dev/sdb", "000a27000000f00d"), Exit::Success);
    }

    void wrongNodesAndRemovedDisk() {
        FakeSysfs tree;
        QVERIFY(tree.create());
        FakeSystem failed;
        failed.opened = -1;
        QCOMPARE(tree.run(failed), Exit::Failed);
        QCOMPARE(failed.closes, 0);
        for (const auto mode : {S_IFREG, S_IFDIR, S_IFCHR, S_IFIFO, S_IFLNK}) {
            FakeSystem system;
            system.mode = mode;
            QCOMPARE(tree.run(system), Exit::NotThisIpod);
            QCOMPARE(system.calls, 0);
            QCOMPARE(system.closes, 1);
            QCOMPARE(system.openFlags, QList<int>({O_PATH | O_NOFOLLOW | O_CLOEXEC}));
        }
        FakeSystem other;
        other.number = makedev(8, 32);
        QCOMPARE(tree.run(other), Exit::NotThisIpod);
        FakeSystem failedStat;
        failedStat.statOk = false;
        QCOMPARE(tree.run(failedStat), Exit::Failed);
        FakeSystem removed;
        removed.removed = true;
        QCOMPARE(tree.run(removed), Exit::NotThisIpod);
        QCOMPARE(removed.calls, 0);
    }

    void reopenChecksTheSameObject() {
        for (int fault = 0; fault < 5; ++fault) {
            FakeSysfs tree;
            QVERIFY(tree.create());
            FakeSystem system;
            system.reopenOk = fault != 0; // Also covers an unavailable /proc.
            system.changedIdentity = fault == 1;
            system.changedNumber = fault == 2;
            system.changedType = fault == 3;
            if (fault == 4)
                system.removeOnReopen = tree.usb + u"/serial"_s;
            QCOMPARE(tree.run(system), fault == 0 ? Exit::Failed : Exit::NotThisIpod);
            QCOMPARE(system.opens, 2);
            QCOMPARE(system.calls, 0);
            QCOMPARE(system.closes, fault == 0 ? 1 : 2);
        }
    }

    void rejectsWrongSysfs_data() {
        QTest::addColumn<QString>("location");
        QTest::addColumn<QByteArray>("value");
        QTest::newRow("vendor") << u"usb/idVendor"_s << QByteArray("abcd\n");
        QTest::newRow("product") << u"usb/idProduct"_s << QByteArray("1262\n");
        QTest::newRow("mock") << u"usb/idVendor"_s << QByteArray("1d6b\n");
        QTest::newRow("serial") << u"usb/serial"_s << QByteArray("000A27000000F00E\n");
        QTest::newRow("long-serial") << u"usb/serial"_s << QByteArray(512, '0');
        QTest::newRow("empty-serial") << u"usb/serial"_s << QByteArray();
        QTest::newRow("nul-serial") << u"usb/serial"_s << QByteArray("000A27000000F00D\0x", 18);
        QTest::newRow("partition") << u"disk/partition"_s << QByteArray("1\n");
        QTest::newRow("wrong-number") << u"disk/dev"_s << QByteArray("8:17\n");
        QTest::newRow("wrong-disk-type") << u"disk/uevent"_s << QByteArray("DEVTYPE=partition\n");
        QTest::newRow("not-usb-device") << u"usb/uevent"_s << QByteArray("DEVTYPE=usb_interface\n");
    }

    void rejectsWrongSysfs() {
        QFETCH(QString, location);
        QFETCH(QByteArray, value);
        FakeSysfs tree;
        QVERIFY(tree.create());
        const bool usb = location.startsWith(u"usb/"_s);
        QVERIFY(put(usb ? tree.usb : tree.disk, location.mid(usb ? 4 : 5), value));
        FakeSystem system;
        QCOMPARE(tree.run(system), Exit::NotThisIpod);
        QCOMPARE(system.calls, 0);
        QCOMPARE(system.openFlags, QList<int>({O_PATH | O_NOFOLLOW | O_CLOEXEC}));
    }

    void missingAndLinkedAttributes() {
        for (const auto &name : {u"idVendor"_s, u"idProduct"_s, u"serial"_s, u"subsystem"_s}) {
            FakeSysfs tree;
            QVERIFY(tree.create());
            const auto path = tree.usb + u'/' + name;
            QVERIFY(QFile::remove(path));
            FakeSystem system;
            QCOMPARE(tree.run(system), Exit::NotThisIpod);
            QCOMPARE(system.calls, 0);
            if (name != u"subsystem"_s) {
                QVERIFY(put(tree.root, u"replacement"_s, "05ac\n"));
                QVERIFY(QFile::link(tree.root + u"/replacement"_s, path));
                QCOMPARE(tree.run(system), Exit::NotThisIpod);
            }
        }
        FakeSysfs tree;
        QVERIFY(tree.create());
        QVERIFY(QFile::remove(tree.root + u"/dev/block/8:16"_s));
        QVERIFY(QFile::link(tree.temp.path(), tree.root + u"/dev/block/8:16"_s));
        FakeSystem system;
        QCOMPARE(tree.run(system), Exit::NotThisIpod);
    }

    void noClockNoCommand() {
        FakeSysfs tree;
        QVERIFY(tree.create());
        FakeSystem system;
        system.clockOk = false;
        QCOMPARE(tree.run(system), Exit::Failed);
        QCOMPARE(system.calls, 0);
    }

    void mockIsNeverEnabled() {
        FakeSysfs tree;
        QVERIFY(tree.create());
        QVERIFY(put(tree.usb, u"idVendor"_s, "1d6b\n"));
        QVERIFY(put(tree.usb, u"idProduct"_s, "0104\n"));
        FakeSystem system;
        QCOMPARE(tree.run(system), Exit::NotThisIpod);
        QVERIFY(put(tree.usb, u"serial"_s, "MOCKIPOD0001\n"));
        QCOMPARE(tree.run(system), Exit::NotThisIpod);
        QCOMPARE(system.calls, 0);
        QFile binary(QString::fromLocal8Bit(IPUT_CLOCK_HELPER_BINARY));
        QVERIFY(binary.open(QIODevice::ReadOnly));
        const auto contents = binary.readAll();
        QVERIFY(!contents.contains("MOCKIPOD0001"));
        QVERIFY(!contents.contains("1d6b"));
    }

    void linuxCallsOnlyOnOrdinaryFiles() {
        FakeSysfs tree;
        QVERIFY(put(tree.temp.path(), u"ordinary"_s, "untouched"));
        const auto path = QFile::encodeName(tree.temp.filePath(u"ordinary"_s));
        LinuxSystem system;
        QCOMPARE(system.effectiveUid(), ::geteuid());
        const int fd = system.openDevice(path.constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        QVERIFY(fd >= 0);
        struct stat info{};
        QVERIFY(system.deviceStat(fd, info));
        QVERIFY(S_ISREG(info.st_mode));
        system.closeDevice(fd);
        QVERIFY(QFile::link(QString::fromLocal8Bit(path), tree.temp.filePath(u"link"_s)));
        const auto link = QFile::encodeName(tree.temp.filePath(u"link"_s));
        QCOMPARE(system.openDevice(link.constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC), -1);
        QVERIFY(!system.deviceStat(-1, info));
        sg_io_hdr_t io{};
        QCOMPARE(system.sendClock(-1, SG_IO, io), -1); // Invalid fd, never a real device.
        QVERIFY(qputenv("TZ", "GMT-13"));
        QVERIFY(qputenv("TZDIR", "/not-a-zone-directory"));
        std::tm local{};
        QVERIFY(system.localTime(local));
        QVERIFY(qEnvironmentVariableIsEmpty("TZ"));
        QVERIFY(qEnvironmentVariableIsEmpty("TZDIR"));
        QVERIFY(local.tm_year >= 126);
    }

    void executableRejectsExtraArguments() {
        for (const auto &args :
             {QStringList{}, QStringList{u"/dev/never-opened"_s},
              QStringList{u"/dev/never-opened"_s, QString::fromLatin1(guid), u"extra"_s}}) {
            QProcess process;
            process.start(QString::fromLocal8Bit(IPUT_CLOCK_HELPER_BINARY), args);
            QVERIFY(process.waitForFinished());
            QCOMPARE(process.exitStatus(), QProcess::NormalExit);
            QCOMPARE(process.exitCode(), int(Exit::NotAllowed));
            QVERIFY(process.readAllStandardError().contains("Not allowed"));
        }
        QProcess dependencies;
        dependencies.start(u"ldd"_s, {QString::fromLocal8Bit(IPUT_CLOCK_HELPER_BINARY)});
        QVERIFY(dependencies.waitForFinished());
        QCOMPARE(dependencies.exitCode(), 0);
        const auto linked = dependencies.readAllStandardOutput();
        QVERIFY(!linked.contains("Qt"));
        QVERIFY(!linked.contains("gpod"));
    }

    void policyAllowsOnlyActiveSessionsAndExactHelper() {
        QFile file(QString::fromLocal8Bit(IPUT_CLOCK_HELPER_POLICY));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QXmlStreamReader xml(file.readAll());
        QMap<QString, QString> fields;
        QString action;
        while (!xml.atEnd()) {
            xml.readNext();
            if (!xml.isStartElement())
                continue;
            const auto name = xml.name().toString();
            if (name == u"action"_s)
                action = xml.attributes().value(u"id"_s).toString();
            if (name.startsWith(u"allow_"_s))
                fields[name] = xml.readElementText();
            if (name == u"annotate"_s) {
                QCOMPARE(xml.attributes().value(u"key"_s).toString(),
                         u"org.freedesktop.policykit.exec.path"_s);
                fields[name] = xml.readElementText();
            }
        }
        QVERIFY(!xml.hasError());
        QCOMPARE(action, u"io.github.alexindigo.iput.set-ipod-clock"_s);
        QCOMPARE(fields.value(u"allow_any"_s), u"no"_s);
        QCOMPARE(fields.value(u"allow_inactive"_s), u"no"_s);
        QCOMPARE(fields.value(u"allow_active"_s), u"yes"_s);
        QCOMPARE(fields.value(u"annotate"_s), QString::fromLocal8Bit(IPUT_CLOCK_HELPER_INSTALL));
    }

    void checksEveryScsiResult() {
        FakeSysfs tree;
        QVERIFY(tree.create());
        for (int field = 0; field < 10; ++field) {
            FakeSystem system;
            switch (field) {
            case 0:
                system.ioctlResult = -1;
                break;
            case 1:
                system.reply.status = 2;
                break;
            case 2:
                system.reply.masked_status = 1;
                break;
            case 3:
                system.reply.msg_status = 1;
                break;
            case 4:
                system.reply.host_status = 1;
                break;
            case 5:
                system.reply.driver_status = 1;
                break;
            case 6:
                system.reply.sb_len_wr = 1;
                break;
            case 7:
                system.reply.info = SG_INFO_CHECK;
                break;
            case 8:
                system.reply.resid = 1;
                break;
            case 9:
                system.reply.resid = -1;
                break;
            }
            const auto expected =
                field == 0 || field == 4 || field == 5 || field >= 8 ? Exit::Failed : Exit::Refused;
            QCOMPARE(tree.run(system), expected);
            QCOMPARE(system.calls, 1);
            QCOMPARE(system.closes, 2);
        }
    }

    void senseRefusalBeforeResidual() {
        FakeSysfs tree;
        QVERIFY(tree.create());
        for (const auto residual : {0, 12}) {
            FakeSystem system;
            system.reply.status = 2;
            system.reply.driver_status = 0x08; // Linux DRIVER_SENSE.
            system.reply.sb_len_wr = 18;
            system.reply.resid = residual;
            QCOMPARE(tree.run(system), Exit::Refused);
            QCOMPARE(system.calls, 1);
        }
        for (int fault = 0; fault < 3; ++fault) {
            FakeSystem system;
            system.reply.status = 2;
            system.reply.driver_status = 0x08;
            system.reply.sb_len_wr = 18;
            if (fault == 0)
                system.ioctlResult = -1;
            else if (fault == 1)
                system.reply.host_status = 1;
            else
                system.reply.driver_status |= 1;
            QCOMPARE(tree.run(system), Exit::Failed);
        }
    }
};

QTEST_GUILESS_MAIN(IpodClockHelperTest)
#include "tst_ipod_clock_helper.moc"
