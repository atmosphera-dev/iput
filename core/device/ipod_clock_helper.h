// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <ctime>
#include <filesystem>
#include <scsi/sg.h>
#include <sys/stat.h>
#include <sys/types.h>

namespace iput::clock {

enum class Exit { Success = 0, NotAllowed = 2, NotThisIpod = 3, Refused = 4, Failed = 5 };

// The production executable supplies Linux syscalls and a fixed /sys root.
// Tests replace the device calls entirely; they never open a disk.
class System {
public:
    virtual ~System() = default;
    virtual uid_t effectiveUid() = 0;
    virtual int openDevice(const char *path, int flags) = 0;
    virtual bool deviceStat(int fd, struct stat &out) = 0;
    virtual bool localTime(std::tm &out) = 0;
    virtual int sendClock(int fd, unsigned long request, sg_io_hdr_t &io) = 0;
    virtual void closeDevice(int fd) = 0;
};

Exit setIpodClock(const char *device, const char *expectedGuid, System &system,
                  const std::filesystem::path &sysfsRoot);

} // namespace iput::clock
