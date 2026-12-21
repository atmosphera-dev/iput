// SPDX-License-Identifier: GPL-3.0-or-later
#include "files/rename.h"
#include "device/device_failure.h"

#include <QFile>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace iput::core {
namespace {

bool renameWithFlags(const QString &src, const QString &dst, unsigned flags, QString *error,
                     int *errorNumber) {
    const bool invalid = src.contains(u'\0') || dst.contains(u'\0');
    if (!invalid && ::syscall(SYS_renameat2, AT_FDCWD, QFile::encodeName(src).constData(), AT_FDCWD,
                              QFile::encodeName(dst).constData(), flags) == 0) {
        if (errorNumber)
            *errorNumber = 0;
        return true;
    }
    const int failure = invalid ? EINVAL : errno;
    if (errorNumber)
        *errorNumber = failure;
    if (error)
        *error = deviceFailure(deviceErrnoFailure(failure, DeviceFailure::FileUnavailable),
                               invalid ? QStringLiteral("Invalid file path")
                                       : QString::fromLocal8Bit(std::strerror(failure)),
                               src + QStringLiteral(" -> ") + dst);
    return false;
}

} // namespace

bool renameNewFile(const QString &src, const QString &dst, QString *error, int *errorNumber) {
    return renameWithFlags(src, dst, RENAME_NOREPLACE, error, errorNumber);
}

bool exchangeFiles(const QString &a, const QString &b, QString *error) {
    return renameWithFlags(a, b, RENAME_EXCHANGE, error, nullptr);
}

} // namespace iput::core
