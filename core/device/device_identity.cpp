// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/device_identity.h"
#include "device/device_failure.h"
#include "io/bounded-read.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QXmlStreamReader>

#include <algorithm>
#include <optional>
#include <utility>

namespace iput::core {
namespace {

using namespace Qt::StringLiterals;

QString normalizeGuid(QString value) {
    if (value.startsWith(u"0x"_s, Qt::CaseInsensitive))
        value.remove(0, 2);
    static const QRegularExpression hex(u"\\A[0-9a-fA-F]{16}\\z"_s);
    return hex.match(value).hasMatch() ? value.toUpper() : QString{};
}

QString usbGuid(const QString &usbSerial) {
    static const QRegularExpression byId(
        u"\\A(?:/dev/disk/by-id/)?usb-Apple_iPod_([0-9a-fA-F]{16})(?:-0:0(?:-part[0-9]+)?)?\\z"_s);
    const auto match = byId.match(usbSerial);
    return normalizeGuid(match.hasMatch() ? match.captured(1) : usbSerial);
}

bool readArtworkFormats(QXmlStreamReader &xml) {
    if (xml.name() != u"array") {
        xml.skipCurrentElement();
        return false;
    }
    QSet<int> found;
    bool valid = true;
    while (xml.readNextStartElement()) {
        if (xml.name() != u"dict") {
            xml.skipCurrentElement(); // Includes the malformed stray <key> entries.
            continue;
        }
        QHash<QString, QString> fields;
        while (xml.readNextStartElement()) {
            if (xml.name() != u"key") {
                xml.skipCurrentElement();
                valid = false;
                continue;
            }
            const auto key = xml.readElementText();
            if (!xml.readNextStartElement())
                break;
            const bool wanted = key == u"FormatId"_s || key == u"RenderWidth"_s ||
                                key == u"RenderHeight"_s || key == u"RowBytesAlignment"_s ||
                                key == u"AlignRowBytes"_s || key == u"PixelFormat"_s;
            if (!wanted) {
                xml.skipCurrentElement();
            } else if (key == u"AlignRowBytes"_s) {
                fields.insert(key, xml.name().toString());
                xml.skipCurrentElement();
            } else if (xml.name() == (key == u"PixelFormat"_s ? u"string" : u"integer")) {
                fields.insert(key, xml.readElementText());
            } else {
                xml.skipCurrentElement();
                valid = false;
            }
        }
        const int id = fields.value(u"FormatId"_s).toInt();
        const auto format = std::ranges::find(classicArtworkFormats, id, &ClassicArtworkFormat::id);
        if (format == classicArtworkFormats.end())
            continue;
        const auto pixel = fields.value(u"PixelFormat"_s);
        int alignment = fields.value(u"RowBytesAlignment"_s).toInt();
        if (alignment == 0 && fields.value(u"AlignRowBytes"_s) == u"true"_s)
            alignment = 4;
        if (found.contains(id) || fields.value(u"RenderWidth"_s).toInt() != format->side ||
            fields.value(u"RenderHeight"_s).toInt() != format->side ||
            (pixel != u"4C353635"_s && pixel != u"42353635"_s) || (id == 1061 && alignment != 4))
            valid = false;
        found.insert(id);
    }
    return valid && found.size() == qsizetype(classicArtworkFormats.size());
}

QByteArray unpaddedSysInfo(const QByteArray &raw) {
    // Firmware pads its reply with NULs; preserve the original bytes for storage.
    auto xml = QByteArrayView(raw);
    while (!xml.isEmpty() && xml.back() == '\0')
        xml.chop(1);
    return xml.toByteArray();
}

QHash<QString, QString> identityFields(const QByteArray &raw) {
    // Apple puts stray <key> tags inside arrays. Read only selected scalars in
    // the outer dict, not the plist schema, and never touch the original bytes.
    QXmlStreamReader xml(raw);
    QHash<QString, QString> fields;
    QSet<QString> seen;
    if (!xml.readNextStartElement() || xml.name() != u"plist" || !xml.readNextStartElement() ||
        xml.name() != u"dict")
        return {};

    while (xml.readNextStartElement()) {
        if (xml.name() != u"key")
            return {};
        const QString key = xml.readElementText().trimmed();
        if (!xml.readNextStartElement())
            return {};
        const bool version = key == u"DBVersion"_s;
        const bool albumArt = key == u"AlbumArt"_s || key == u"AlbumArt2"_s;
        const bool booleanScalar = key == u"SQLiteDB"_s || key == u"CorruptDataPartition"_s;
        if (!version && key != u"FireWireGUID"_s && key != u"SerialNumber"_s &&
            key != u"ModelNumStr"_s && key != u"ModelNumber"_s && key != u"VolumeFormat"_s &&
            !albumArt && !booleanScalar) {
            xml.skipCurrentElement();
            continue;
        }
        // Do not choose between duplicate identity keys.
        if (seen.contains(key))
            return {};
        seen.insert(key);
        if (albumArt) {
            fields.insert(key, readArtworkFormats(xml) ? u"yes"_s : u"no"_s);
        } else if (booleanScalar) {
            fields.insert(key, xml.name().toString());
            xml.skipCurrentElement();
        } else if (xml.name() == (version ? u"integer" : u"string")) {
            const QString text = xml.readElementText();
            fields.insert(key, version ? text.trimmed() : text);
        } else {
            xml.skipCurrentElement();
        }
    }
    if (!xml.readNextStartElement() && xml.name() == u"plist") {
        while (!xml.atEnd())
            xml.readNext();
    } else {
        return {};
    }
    return xml.hasError() ? QHash<QString, QString>{} : fields;
}

QString classicModel(QString value, const QString &serial) {
    if (serial.endsWith(u"9ZS", Qt::CaseInsensitive))
        return u"MC293"_s;
    if (serial.endsWith(u"9ZU", Qt::CaseInsensitive))
        return u"MC297"_s;
    value = value.trimmed().toUpper();
    if (value.startsWith(u"XM"_s))
        value.remove(0, 1);
    if (value == u"C293"_s || value == u"C297"_s)
        value.prepend(u'M');
    return value;
}

QString ensureIdentityBytes(const QString &path, const QByteArray &bytes) {
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        return deviceFailure(file.error() == QFileDevice::PermissionsError
                                 ? DeviceFailure::PermissionDenied
                                 : DeviceFailure::WriteFailed,
                             file.errorString(), path);
    return {};
}

std::optional<QByteArray> existingBytes(const QString &path) {
    const QFileInfo info(path);
    if (info.isSymLink() || (info.exists() && !info.isFile()))
        return std::nullopt;
    if (!info.exists())
        return QByteArray{};
    const auto limit = info.fileName() == u"SysInfoExtended"_s ? InputBudget::sysInfoExtended
                                                               : InputBudget::sysInfo;
    auto input = readBounded(path, limit);
    return input ? std::optional{std::move(input.bytes)} : std::nullopt;
}

QString identityDirectory(const QString &mountPoint) {
    const QString control = QDir(mountPoint).filePath(u"iPod_Control"_s);
    const QString device = QDir(control).filePath(u"Device"_s);
    if (!QDir::isAbsolutePath(mountPoint) || mountPoint.contains(u'\0') ||
        !QFileInfo(control).isDir() || QFileInfo(control).isSymLink() ||
        QFileInfo(device).isSymLink())
        return {};
    return device;
}

QString sysInfoValue(const QByteArray &plain, const QByteArray &key) {
    for (const auto &line : plain.split('\n')) {
        const auto i = line.indexOf(':');
        if (i >= 0 && line.left(i).trimmed() == key)
            return QString::fromLatin1(line.mid(i + 1).trimmed());
    }
    return {};
}

QString validateClassicIdentity(const DeviceIdentity &id) {
    static const QRegularExpression serial(u"\\A[0-9a-zA-Z]+\\z"_s);
    if ((id.modelNumber != u"MC293"_s && id.modelNumber != u"MC297"_s) ||
        !serial.match(id.serial).hasMatch() || id.databaseVersion != 3)
        return deviceFailure(DeviceFailure::IdentityUnavailable,
                             u"Incomplete Classic 7G identity (model, serial or DBVersion)"_s);
    return {};
}

QByteArray seedSysInfo(const QByteArray &existing, const DeviceIdentity &identity) {
    const QList<std::pair<QByteArray, QByteArray>> keys{
        {"ModelNumStr", identity.modelNumber.toLatin1()},
        {"FirewireGuid", "0x" + identity.fireWireGuid.toLatin1()},
        {"pszSerialNumber", identity.serial.toLatin1()},
    };
    QList<QByteArray> lines = existing.split('\n');
    if (!lines.isEmpty() && lines.last().isEmpty())
        lines.removeLast();
    bool changed = false;
    for (const auto &[key, value] : keys) {
        bool found = false;
        for (auto &line : lines) {
            const auto colon = line.indexOf(':');
            if (colon < 0 || line.left(colon).trimmed() != key)
                continue;
            found = true;
            const auto old = line.mid(colon + 1).trimmed();
            if (old != value) {
                line = key + ": " + value + (line.endsWith('\r') ? "\r" : "");
                changed = true;
            }
        }
        if (!found) {
            lines.append(key + ": " + value);
            changed = true;
        }
    }
    return changed ? lines.join('\n') + '\n' : existing;
}

} // namespace

bool DeviceIdentity::hasFireWireGuid() const {
    return !fireWireGuid.isEmpty() && normalizeGuid(fireWireGuid) == guid;
}

DeviceIdentity parseIdentity(const QByteArray &rawSysInfoExtended, const QString &usbSerial) {
    const auto fields = identityFields(unpaddedSysInfo(rawSysInfoExtended));
    DeviceIdentity result;
    result.fireWireGuid = normalizeGuid(fields.value(u"FireWireGUID"_s));
    result.guid = usbSerial.isEmpty() ? result.fireWireGuid : usbGuid(usbSerial.trimmed());
    result.serial = fields.value(u"SerialNumber"_s).trimmed();
    result.modelNumber =
        classicModel(fields.value(u"ModelNumStr"_s, fields.value(u"ModelNumber"_s)), result.serial);
    result.databaseVersion = fields.value(u"DBVersion"_s).toInt();
    result.hasNativeArtwork = fields.value(u"AlbumArt"_s, fields.value(u"AlbumArt2"_s)) == u"yes"_s;
    result.usesSqlite = fields.value(u"SQLiteDB"_s) == u"true"_s;
    return result;
}

VolumeHealth parseVolumeHealth(const QByteArray &rawSysInfoExtended) {
    const auto fields = identityFields(unpaddedSysInfo(rawSysInfoExtended));
    if (fields.value(u"CorruptDataPartition"_s) == u"true"_s)
        return VolumeHealth::Corrupt;
    const auto format = fields.value(u"VolumeFormat"_s).trimmed();
    if (format.isEmpty())
        return VolumeHealth::NotReported;
    return format == u"FAT32"_s ? VolumeHealth::Ok : VolumeHealth::WrongFormat;
}

DeviceFileIdentity readDeviceFileIdentity(const QString &mountPoint, const QString &expectedGuid) {
    const QDir device(identityDirectory(mountPoint));
    if (device.path() == u"."_s || !device.exists())
        return {{},
                {},
                deviceFailure(DeviceFailure::MountNotReady,
                              u"Cannot access device identity directory"_s, mountPoint)};
    const auto extended = existingBytes(device.filePath(u"SysInfoExtended"_s));
    const auto plain = existingBytes(device.filePath(u"SysInfo"_s));
    if (!extended || !plain)
        return {{},
                {},
                deviceFailure(DeviceFailure::IdentityUnavailable, u"Cannot read identity files"_s,
                              mountPoint)};
    auto identity = parseIdentity(*extended, expectedGuid);
    if (!identity.hasFireWireGuid() || identity.guid == u"0000000000000000"_s)
        return {*extended,
                {},
                deviceFailure(DeviceFailure::IdentityUnavailable,
                              u"Missing or mismatched FireWire GUID"_s, mountPoint)};
    if (identity.serial.isEmpty()) {
        identity.serial = sysInfoValue(*plain, "pszSerialNumber");
        if (identity.serial.isEmpty())
            identity.serial = sysInfoValue(*plain, "SerialNumber");
    }
    if (identity.modelNumber.isEmpty())
        identity.modelNumber = classicModel(sysInfoValue(*plain, "ModelNumStr"), identity.serial);
    return {*extended, identity, {}};
}

QString prepareDeviceFileIdentity(const QString &mountPoint, const QString &expectedGuid) {
    const auto capture = readDeviceFileIdentity(mountPoint, expectedGuid);
    if (!capture.error.isEmpty())
        return capture.error;
    if (expectedGuid.isEmpty())
        return deviceFailure(DeviceFailure::IdentityUnavailable,
                             u"No expected GUID at write gate"_s, mountPoint);
    if (const auto error = validateClassicIdentity(capture.identity); !error.isEmpty())
        return error;
    const auto path = QDir(identityDirectory(mountPoint)).filePath(u"SysInfo"_s);
    const auto plain = existingBytes(path);
    if (!plain)
        return deviceFailure(DeviceFailure::IdentityUnavailable, u"Cannot read SysInfo"_s, path);
    const auto seeded = seedSysInfo(*plain, capture.identity);
    return seeded == *plain ? QString{} : ensureIdentityBytes(path, seeded);
}

QString writeIdentityFiles(const QString &mountPoint, const QByteArray &rawSysInfoExtended,
                           const DeviceIdentity &identity) {
    // Recheck the supplied bytes against the probed identity before touching the mount.
    const auto parsed = parseIdentity(rawSysInfoExtended, identity.guid);
    if (!identity.hasFireWireGuid() || !parsed.hasFireWireGuid() ||
        parsed.serial != identity.serial || parsed.modelNumber != identity.modelNumber)
        return deviceFailure(DeviceFailure::IdentityUnavailable,
                             u"Missing or mismatched GUID or identity"_s, mountPoint);
    if (const auto error = validateClassicIdentity(parsed); !error.isEmpty())
        return error;

    const QString device = identityDirectory(mountPoint);
    if (device.isEmpty() || !QDir().mkpath(device))
        return deviceFailure(DeviceFailure::MountNotReady, u"Cannot access identity directory"_s,
                             device);
    const QString extendedPath = QDir(device).filePath(u"SysInfoExtended"_s);
    const QString plainPath = QDir(device).filePath(u"SysInfo"_s);
    const auto extended = existingBytes(extendedPath);
    const auto plain = existingBytes(plainPath);
    if (!extended || !plain)
        return deviceFailure(DeviceFailure::IdentityUnavailable, u"Cannot read identity files"_s,
                             device);

    if (*extended != rawSysInfoExtended) {
        const QString error = ensureIdentityBytes(extendedPath, rawSysInfoExtended);
        if (!error.isEmpty())
            return error;
    }
    const auto seeded = seedSysInfo(*plain, parsed);
    return seeded == *plain ? QString{} : ensureIdentityBytes(plainPath, seeded);
}

} // namespace iput::core
