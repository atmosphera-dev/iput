// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/ipod_clock_command.h"

namespace iput::core {

std::optional<IpodClockCommand> ipodClockCommand(const std::tm &local) {
    const auto year = static_cast<long long>(local.tm_year) + 1900;
    const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    if (year < 1 || year > 65535 || local.tm_yday < 0 || local.tm_yday >= (leap ? 366 : 365) ||
        local.tm_hour < 0 || local.tm_hour > 23 || local.tm_min < 0 || local.tm_min > 59 ||
        local.tm_sec < 0 || local.tm_sec > 60 || local.tm_isdst < 0 || local.tm_gmtoff % 900 != 0 ||
        local.tm_gmtoff / 900 < -128 || local.tm_gmtoff / 900 > 127)
        return std::nullopt;

    IpodClockCommand command{{0x3b, 1, 0, 0x0c, 0, 0, 0, 0, 12, 0}, {}};
    command.payload = {static_cast<std::uint8_t>(year >> 8),
                       static_cast<std::uint8_t>(year),
                       static_cast<std::uint8_t>(local.tm_yday >> 8),
                       static_cast<std::uint8_t>(local.tm_yday),
                       static_cast<std::uint8_t>(local.tm_gmtoff / 900),
                       static_cast<std::uint8_t>(local.tm_hour),
                       static_cast<std::uint8_t>(local.tm_min),
                       static_cast<std::uint8_t>(local.tm_sec),
                       static_cast<std::uint8_t>(local.tm_isdst > 0),
                       0,
                       0,
                       0};
    return command;
}

} // namespace iput::core
