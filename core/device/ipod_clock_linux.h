// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "device/ipod_clock_helper.h"

namespace iput::clock {

class LinuxSystem final : public System {
public:
    uid_t effectiveUid() override;
    int openDevice(const char *path, int flags) override;
    bool deviceStat(int fd, struct stat &out) override;
    bool localTime(std::tm &out) override;
    int sendClock(int fd, unsigned long request, sg_io_hdr_t &io) override;
    void closeDevice(int fd) override;
};

} // namespace iput::clock
