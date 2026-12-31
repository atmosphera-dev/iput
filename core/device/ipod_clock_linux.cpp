// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/ipod_clock_linux.h"

#include <cstdlib>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace iput::clock {

uid_t LinuxSystem::effectiveUid() {
    return ::geteuid();
}

int LinuxSystem::openDevice(const char *path, int flags) {
    return ::open(path, flags);
}

bool LinuxSystem::deviceStat(int fd, struct stat &out) {
    return ::fstat(fd, &out) == 0;
}

bool LinuxSystem::localTime(std::tm &out) {
    // Read the system's timezone, never the calling process's TZ/TZDIR.
    if (::unsetenv("TZ") != 0 || ::unsetenv("TZDIR") != 0)
        return false;
    ::tzset();
    const auto now = std::time(nullptr);
    return now != std::time_t(-1) && ::localtime_r(&now, &out);
}

int LinuxSystem::sendClock(int fd, unsigned long request, sg_io_hdr_t &io) {
    return ::ioctl(fd, request, &io);
}

void LinuxSystem::closeDevice(int fd) {
    ::close(fd);
}

} // namespace iput::clock
