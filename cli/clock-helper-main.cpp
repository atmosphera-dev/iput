// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/ipod_clock_linux.h"

#include <cstdio>

int main(int argc, char **argv) {
    using namespace iput::clock;
    auto result = Exit::NotAllowed;
    if (argc == 3) {
        LinuxSystem system;
        try {
            result = setIpodClock(argv[1], argv[2], system, "/sys");
        } catch (...) {
            result = Exit::Failed;
        }
    }
    switch (result) {
    case Exit::Success:
        break;
    case Exit::NotAllowed:
        std::fputs("Not allowed to set the iPod clock.\n", stderr);
        break;
    case Exit::NotThisIpod:
        std::fputs("This is not the expected iPod disk.\n", stderr);
        break;
    case Exit::Refused:
        std::fputs("The iPod refused the clock command.\n", stderr);
        break;
    case Exit::Failed:
        std::fputs("Could not set the iPod clock.\n", stderr);
        break;
    }
    return static_cast<int>(result);
}
