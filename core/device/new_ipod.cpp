// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/new_ipod.h"
#include "device/device_identity.h"
#include "device/gpod_database.h"

#include <gpod/itdb.h>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>

namespace iput::core {
namespace {
using namespace Qt::StringLiterals;

struct ChildPath {
    QString path;
    bool unsafe = false;
};

ChildPath caseInsensitiveChild(const QString &parent, const QString &name, bool mountRoot = false) {
    ChildPath result;
    const QFileInfo directory(parent);
    if (!directory.isDir() || (!mountRoot && directory.isSymLink()) || !directory.isReadable())
        return {{}, true};
    for (const auto &entry : QDir(parent).entryInfoList(QDir::AllEntries | QDir::Hidden |
                                                        QDir::System | QDir::NoDotAndDotDot)) {
        if (entry.fileName().compare(name, Qt::CaseInsensitive) != 0)
            continue;
        if (!result.path.isEmpty() || entry.isSymLink())
            result.unsafe = true;
        result.path = entry.filePath();
    }
    return result;
}

bool containsMedia(const QString &path) {
    const QFileInfo directory(path);
    if (!directory.isDir() || directory.isSymLink() || !directory.isReadable())
        return true;
    for (const auto &entry : QDir(path).entryInfoList(QDir::AllEntries | QDir::Hidden |
                                                      QDir::System | QDir::NoDotAndDotDot)) {
        // Any file (including a partial copy or unknown extension) protects the volume.
        if (entry.isSymLink() || !entry.isDir() || containsMedia(entry.filePath()))
            return true;
    }
    return false;
}

bool initializationIdentity(const DeviceFileIdentity &capture) {
    const auto &id = capture.identity;
    return capture.error.isEmpty() && id.hasFireWireGuid() && id.databaseVersion == 3 &&
           id.hasNativeArtwork && !id.usesSqlite &&
           (id.modelNumber == u"MC293"_s || id.modelNumber == u"MC297"_s);
}

bool safeInitializationDirectories(const QString &mount) {
    const auto control = caseInsensitiveChild(mount, u"iPod_Control"_s, true);
    if (control.unsafe)
        return false;
    if (control.path.isEmpty())
        return true;
    for (const auto &name : {u"Artwork"_s, u"Device"_s, u"iTunes"_s, u"Music"_s}) {
        const auto child = caseInsensitiveChild(control.path, name);
        if (child.unsafe || (!child.path.isEmpty() && !QFileInfo(child.path).isDir()))
            return false;
    }
    return true;
}

bool databaseParses(const QString &mount) {
    GError *error = nullptr;
    auto *database = itdb_parse(QFile::encodeName(mount).constData(), &error);
    const bool parsed = database && !error;
    if (database)
        itdb_free(database);
    if (error)
        g_error_free(error);
    return parsed;
}
} // namespace

DeviceDatabaseState classifyDeviceDatabase(const QString &mount) {
    using S = DeviceDatabaseState;
    const auto control = caseInsensitiveChild(mount, u"iPod_Control"_s, true);
    if (control.unsafe)
        return S::DatabaseUnreadable;
    if (control.path.isEmpty())
        return S::New;
    const auto tunes = caseInsensitiveChild(control.path, u"iTunes"_s);
    if (tunes.unsafe)
        return S::DatabaseUnreadable;
    if (!tunes.path.isEmpty()) {
        const auto db = caseInsensitiveChild(tunes.path, u"iTunesDB"_s);
        const auto compressed = caseInsensitiveChild(tunes.path, u"iTunesCDB"_s);
        if (db.unsafe || compressed.unsafe)
            return S::DatabaseUnreadable;
        if (!db.path.isEmpty() || !compressed.path.isEmpty()) {
            return databaseParses(mount) ? S::Ok : S::DatabaseUnreadable;
        }
    }
    const auto music = caseInsensitiveChild(control.path, u"Music"_s);
    return music.unsafe || (!music.path.isEmpty() && containsMedia(music.path)) ? S::DatabaseMissing
                                                                                : S::New;
}

InitializeIpodResult initializeNewIpod(const QString &mount, const QString &expectedGuid,
                                       const QString &name,
                                       const std::function<bool()> &beforeWrite,
                                       const QByteArray &probedIdentity) {
    using F = InitializeIpodFailure;
    const auto initial = classifyDeviceDatabase(mount);
    if (initial != DeviceDatabaseState::New)
        return {F::NotNew, initial};
    if (!safeInitializationDirectories(mount))
        return {F::Layout};
    if (!probedIdentity.isEmpty()) {
        const auto id = parseIdentity(probedIdentity, expectedGuid);
        if (expectedGuid.isEmpty() || !initializationIdentity({probedIdentity, id, {}}))
            return {F::Identity};
        if (!QDir(mount).mkpath(u"iPod_Control/Device"_s) ||
            !writeIdentityFiles(mount, probedIdentity, id).isEmpty())
            return {F::Identity};
    }
    const auto capture = readDeviceFileIdentity(mount, expectedGuid);
    if (expectedGuid.isEmpty() || !initializationIdentity(capture))
        return {F::Identity};
    if (name.trimmed().isEmpty() || name.contains(u'\0') || !name.isValidUtf16())
        return {F::Layout};
    // Identity preparation may repair plain SysInfo, but never extended identity.
    if (!prepareDeviceFileIdentity(mount, expectedGuid).isEmpty())
        return {F::Identity};
    if (beforeWrite && !beforeWrite())
        return {F::Layout};
    const auto current = classifyDeviceDatabase(mount);
    if (current != DeviceDatabaseState::New)
        return {F::NotNew, current};
    if (!safeInitializationDirectories(mount))
        return {F::Layout};
    const auto latest = readDeviceFileIdentity(mount, expectedGuid);
    if (!initializationIdentity(latest) || latest.extended != capture.extended ||
        latest.identity.modelNumber != capture.identity.modelNumber)
        return {F::Identity};
    GError *error = nullptr;
    const auto cleanup = qScopeGuard([&] {
        if (error) {
            qWarning().noquote() << "Initialize iPod:" << error->message;
            g_error_free(error);
        }
    });
    const bool written = itdb_init_ipod(QFile::encodeName(mount).constData(),
                                        latest.identity.modelNumber.toUtf8().constData(),
                                        name.toUtf8().constData(), &error);
    if (!written || error)
        return {F::Write};
    GpodDatabase reread;
    if (classifyDeviceDatabase(mount) != DeviceDatabaseState::Ok || !reread.open(mount).isEmpty() ||
        !reread.tracks().isEmpty())
        return {F::Verify};
    return {F::None, DeviceDatabaseState::Ok};
}

} // namespace iput::core
