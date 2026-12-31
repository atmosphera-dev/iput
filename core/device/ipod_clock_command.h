// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <ctime>
#include <optional>

namespace iput::core {

struct IpodClockCommand {
    std::array<std::uint8_t, 10> cdb;
    std::array<std::uint8_t, 12> payload;
};

std::optional<IpodClockCommand> ipodClockCommand(const std::tm &local);

} // namespace iput::core
