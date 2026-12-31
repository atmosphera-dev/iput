// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/ipod_clock_helper.h"
#include "device/ipod_clock_command.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <fcntl.h>
#include <optional>
#include <string>
#include <string_view>
#include <sys/sysmacros.h>
#include <unistd.h>

namespace iput::clock {
namespace {
namespace fs = std::filesystem;

std::optional<std::string> normalizedGuid(std::string_view value) {
    if (value.size() != 16)
        return std::nullopt;
    std::string result;
    bool nonzero = false;
    for (const unsigned char c : value) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
            return std::nullopt;
        result += static_cast<char>(std::toupper(c));
        nonzero = nonzero || c != '0';
    }
    return nonzero ? std::optional{result} : std::nullopt;
}

std::optional<std::string> attribute(const fs::path &path) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return std::nullopt;
    struct stat info{};
    std::array<char, 4097> bytes{};
    const auto count = ::fstat(fd, &info) == 0 && S_ISREG(info.st_mode)
                           ? ::read(fd, bytes.data(), bytes.size())
                           : -1;
    ::close(fd);
    if (count <= 0 || count >= static_cast<ssize_t>(bytes.size()))
        return std::nullopt;
    std::string value(bytes.data(), static_cast<std::size_t>(count));
    if (value.back() == '\n')
        value.pop_back();
    return value.find('\0') == std::string::npos ? std::optional{value} : std::nullopt;
}

bool existsOrError(const fs::path &path) {
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    return (error && error != std::errc::no_such_file_or_directory) || fs::exists(status);
}

bool hasType(const fs::path &path, std::string_view type) {
    const auto event = attribute(path / "uevent");
    if (!event)
        return false;
    const auto line = "DEVTYPE=" + std::string(type);
    return *event == line || event->starts_with(line + '\n') || event->ends_with('\n' + line) ||
           event->find('\n' + line + '\n') != std::string::npos;
}

bool allowedUsb(const fs::path &usb, const fs::path &root, const std::string &guid) {
    const auto vendor = attribute(usb / "idVendor");
    const auto product = attribute(usb / "idProduct");
    const auto serial = attribute(usb / "serial");
    std::error_code error;
    const auto subsystem = fs::canonical(usb / "subsystem", error);
    return !error && subsystem == root / "bus/usb" && hasType(usb, "usb_device") &&
           vendor == "05ac" && product == "1261" && serial && normalizedGuid(*serial) == guid;
}

bool checkedDisk(dev_t number, const fs::path &root, const std::string &guid) {
    const auto device = std::to_string(major(number)) + ':' + std::to_string(minor(number));
    std::error_code error;
    auto path = fs::canonical(root / "dev/block" / device, error);
    const auto devices = root / "devices";
    const auto relative = path.lexically_relative(devices);
    if (error || relative.empty() || relative.is_absolute() || *relative.begin() == ".." ||
        existsOrError(path / "partition") || attribute(path / "dev") != device ||
        !hasType(path, "disk"))
        return false;
    while (path != devices && path != root && !path.empty()) {
        // Stop at the nearest USB identity, even if it is incomplete or not Apple.
        if (existsOrError(path / "idVendor") || existsOrError(path / "idProduct"))
            return allowedUsb(path, root, guid);
        path = path.parent_path();
    }
    return false;
}

Exit sendCommand(int fd, const core::IpodClockCommand &command, System &system) {
    auto cdb = command.cdb;
    auto payload = command.payload;
    std::array<unsigned char, 32> sense{};
    sg_io_hdr_t io{};
    io.interface_id = 'S';
    io.dxfer_direction = SG_DXFER_TO_DEV;
    io.cmd_len = cdb.size();
    io.cmdp = cdb.data();
    io.mx_sb_len = sense.size();
    io.sbp = sense.data();
    io.dxfer_len = payload.size();
    io.dxferp = payload.data();
    io.timeout = 5000;
    constexpr unsigned short driverSense = 0x08; // Linux DRIVER_SENSE.
    if (system.sendClock(fd, SG_IO, io) < 0 || io.host_status || (io.driver_status & ~driverSense))
        return Exit::Failed;
    if (io.status || io.masked_status || io.msg_status || io.sb_len_wr ||
        (io.info & SG_INFO_OK_MASK) != SG_INFO_OK || (io.driver_status & driverSense))
        return Exit::Refused;
    if (io.resid)
        return Exit::Failed;
    return Exit::Success;
}

class DeviceFd {
public:
    DeviceFd(System &system, int fd) : m_system(system), m_fd(fd) {}
    ~DeviceFd() { m_system.closeDevice(m_fd); }
    DeviceFd(const DeviceFd &) = delete;
    DeviceFd &operator=(const DeviceFd &) = delete;

private:
    System &m_system;
    int m_fd;
};
} // namespace

Exit setIpodClock(const char *device, const char *expectedGuid, System &system,
                  const std::filesystem::path &sysfsRoot) {
    if (system.effectiveUid() != 0 || !device || !expectedGuid)
        return Exit::NotAllowed;
    const fs::path node(device);
    const auto guid = normalizedGuid(expectedGuid);
    if (!guid || !node.is_absolute() || node.lexically_normal() != node || node.filename().empty())
        return Exit::NotAllowed;
    // O_PATH inspects the node without invoking a device driver's open handler.
    const int pathFd = system.openDevice(device, O_PATH | O_NOFOLLOW | O_CLOEXEC);
    if (pathFd < 0)
        return Exit::Failed;
    const DeviceFd pathOwner(system, pathFd);
    struct stat info{};
    if (!system.deviceStat(pathFd, info))
        return Exit::Failed;
    if (!S_ISBLK(info.st_mode) || !checkedDisk(info.st_rdev, sysfsRoot, *guid))
        return Exit::NotThisIpod;
    // Reopen this checked object, not the caller's potentially replaced path.
    const auto checkedPath = "/proc/self/fd/" + std::to_string(pathFd);
    const int fd = system.openDevice(checkedPath.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0)
        return Exit::Failed;
    const DeviceFd owner(system, fd);
    std::tm local{};
    if (!system.localTime(local))
        return Exit::Failed;
    const auto command = core::ipodClockCommand(local);
    if (!command)
        return Exit::Failed;
    struct stat current{};
    if (!system.deviceStat(fd, current) || !S_ISBLK(current.st_mode) ||
        current.st_rdev != info.st_rdev || current.st_dev != info.st_dev ||
        current.st_ino != info.st_ino || !checkedDisk(current.st_rdev, sysfsRoot, *guid))
        return Exit::NotThisIpod;
    return sendCommand(fd, *command, system);
}

} // namespace iput::clock
