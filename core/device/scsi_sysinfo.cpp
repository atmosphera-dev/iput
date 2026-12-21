// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/scsi_sysinfo.h"
#include "device/device_failure.h"

#include <QFile>
#include <QSet>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <scsi/sg.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace iput::core {
namespace {

using namespace Qt::StringLiterals;
constexpr quint8 pageListCode = 0xc0;

std::optional<QByteArrayView> vpdPayload(QByteArrayView reply, quint8 page) {
    if (reply.size() < 4 || quint8(reply[1]) != page)
        return std::nullopt;
    const int count = (quint8(reply[2]) << 8) | quint8(reply[3]);
    if (count == 0 || count > reply.size() - 4)
        return std::nullopt;
    return reply.sliced(4, count);
}

SysInfoReadResult inquireVpd(int fd, quint8 page) {
    // Allocation length matches libgpod's ipod-scsi helper.
    unsigned char cdb[]{0x12, 0x01, page, 0, 252, 0};
    unsigned char sense[32]{};
    QByteArray bytes(252, '\0');
    sg_io_hdr_t io{};
    io.interface_id = 'S';
    io.dxfer_direction = SG_DXFER_FROM_DEV;
    io.cmd_len = sizeof(cdb);
    io.mx_sb_len = sizeof(sense);
    io.dxfer_len = 252;
    io.dxferp = bytes.data();
    io.cmdp = cdb;
    io.sbp = sense;
    io.timeout = 5000;

    if (::ioctl(fd, SG_IO, &io) < 0)
        return {{},
                u"INQUIRY page 0x%1: %2"_s.arg(page, 2, 16, u'0')
                    .arg(QString::fromLocal8Bit(std::strerror(errno)))};
    if (io.status || io.host_status || io.driver_status || io.sb_len_wr ||
        (io.info & SG_INFO_OK_MASK) != SG_INFO_OK || io.resid < 0 || io.resid > bytes.size()) {
        const QByteArray senseBytes(reinterpret_cast<const char *>(sense), io.sb_len_wr);
        return {{},
                u"INQUIRY page 0x%1 failed (status %2/%3/%4, sense %5, residual %6)"_s
                    .arg(page, 2, 16, u'0')
                    .arg(io.status)
                    .arg(io.host_status)
                    .arg(io.driver_status)
                    .arg(QString::fromLatin1(senseBytes.toHex()))
                    .arg(io.resid)};
    }
    bytes.chop(io.resid);
    return {bytes, {}};
}

SysInfoReadResult readVpdPages(int fd) {
    const auto list = inquireVpd(fd, pageListCode);
    if (!list.error.isEmpty())
        return list;
    const auto pages = parseVpdPageList(list.bytes);
    if (!pages)
        return {{}, u"Invalid SysInfoExtended VPD page list (0xc0)"_s};

    QList<QByteArray> replies;
    for (quint8 page : *pages) {
        const auto reply = inquireVpd(fd, page);
        if (!reply.error.isEmpty())
            return reply;
        replies.append(reply.bytes);
    }
    const auto raw = concatenateVpdPayloads(*pages, replies);
    if (!raw)
        return {{}, u"Invalid or truncated SysInfoExtended VPD payload"_s};
    return {*raw, {}};
}

} // namespace

std::optional<QList<quint8>> parseVpdPageList(QByteArrayView reply) {
    const auto payload = vpdPayload(reply, pageListCode);
    if (!payload)
        return std::nullopt;
    QList<quint8> pages;
    QSet<quint8> seen;
    for (char code : *payload) {
        const auto page = quint8(code);
        if (page == 0) // The libgpod helper stops at the first zero entry.
            break;
        if (page < 0xc2 || seen.contains(page))
            return std::nullopt;
        seen.insert(page);
        pages.append(page);
    }
    if (pages.isEmpty())
        return std::nullopt;
    return pages;
}

std::optional<QByteArray> concatenateVpdPayloads(const QList<quint8> &pages,
                                                 const QList<QByteArray> &replies) {
    if (pages.isEmpty() || pages.size() != replies.size())
        return std::nullopt;
    QByteArray raw;
    for (qsizetype i = 0; i < pages.size(); ++i) {
        const auto payload = vpdPayload(replies.at(i), pages.at(i));
        if (!payload)
            return std::nullopt;
        raw.append(payload->data(), payload->size());
    }
    return raw;
}

SysInfoReadResult readSysInfoExtended(const QString &blockDevice) {
    if (!blockDevice.startsWith(u'/') || blockDevice.contains(u'\0'))
        return {{}, u"Expected an absolute block device path"_s};
    const int fd =
        ::open(QFile::encodeName(blockDevice).constData(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0)
        return {{},
                deviceFailure(deviceErrnoFailure(errno, DeviceFailure::IdentityUnavailable),
                              QString::fromLocal8Bit(std::strerror(errno)), blockDevice)};
    struct stat node{};
    const auto result = ::fstat(fd, &node) == 0 && S_ISBLK(node.st_mode)
                            ? readVpdPages(fd)
                            : SysInfoReadResult{{}, u"Not a block device: %1"_s.arg(blockDevice)};
    ::close(fd);
    if (!result.error.isEmpty())
        return {{}, deviceFailure(DeviceFailure::IdentityUnavailable, result.error, blockDevice)};
    return result;
}

} // namespace iput::core
