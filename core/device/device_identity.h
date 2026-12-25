// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QString>

#include <array>

namespace iput::core {

enum class VolumeHealth { NotReported, Ok, WrongFormat, Corrupt };
VolumeHealth parseVolumeHealth(const QByteArray &rawSysInfoExtended);

struct ClassicArtworkFormat {
    int id;
    int side;
};

inline constexpr std::array classicArtworkFormats{
    ClassicArtworkFormat{1055, 128}, ClassicArtworkFormat{1060, 320},
    ClassicArtworkFormat{1061, 55},  ClassicArtworkFormat{1068, 128},
    ClassicArtworkFormat{1069, 142},
};

struct DeviceIdentity {
    QString guid;         // Stable ID; USB GUID if available, otherwise the extended GUID.
    QString fireWireGuid; // Only populated from the extended plist.
    QString serial;
    QString modelNumber;
    int databaseVersion = 0;
    bool hasNativeArtwork = false;
    bool usesSqlite = false;

    bool hasFireWireGuid() const;
};

// usbSerial is a USB serial or the /dev/disk/by-id path; omit for mount-only reads.
DeviceIdentity parseIdentity(const QByteArray &rawSysInfoExtended, const QString &usbSerial = {});

struct DeviceFileIdentity {
    QByteArray extended;
    DeviceIdentity identity;
    QString error;
};

DeviceFileIdentity readDeviceFileIdentity(const QString &mountPoint,
                                          const QString &expectedGuid = {});

// Empty string means success. Call after the small backup, before opening a writable DB.
QString writeIdentityFiles(const QString &mountPoint, const QByteArray &rawSysInfoExtended,
                           const DeviceIdentity &identity);
// Re-read the mount, require the expected GUID, and repair only the plain SysInfo.
QString prepareDeviceFileIdentity(const QString &mountPoint, const QString &expectedGuid);

} // namespace iput::core
