// SPDX-License-Identifier: GPL-3.0-or-later
#include "cli-arguments.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>

namespace IPut::Cli {

Arguments parseArguments(const QStringList &args) {
    if (args.isEmpty() || args.contains(QString()))
        return {};
    const auto &verb = args.first();
    const auto values = args.mid(1);
    if (values.isEmpty()) {
        if (verb == "--help" || verb == "-h")
            return {Command::Help, {}, {}};
        if (verb == "status")
            return {Command::Status, {}, {}};
        if (verb == "devices")
            return {Command::Devices, {}, {}};
        if (verb == "log")
            return {Command::Log, {}, {}};
        return {};
    }

    if (verb == "status" && values == QStringList{"--verbose"})
        return {Command::Status, {}, {}, true};
    if (verb == "library") {
        if (values.size() < 2 || values[1].startsWith("--"))
            return {};
        const QStringList folder{values[1]};
        if (values.first() == "add") {
            if (values.size() == 2)
                return {Command::AddLibrary, {}, folder, false, "music-videos"};
            if (values.size() == 4 && values[2] == "--video-kind" &&
                (values[3] == "music-videos" || values[3] == "movies"))
                return {Command::AddLibrary, {}, folder, false, values[3]};
        } else if (values.first() == "remove" && values.size() == 2) {
            return {Command::RemoveLibrary, {}, folder};
        }
        return {};
    }
    for (const auto &value : values) {
        if (value.startsWith("--"))
            return {};
    }

    const auto &device = values.first();
    const auto operands = values.mid(1);
    if (operands.isEmpty()) {
        if (verb == "sync")
            return {Command::Sync, device, {}};
        if (verb == "eject")
            return {Command::Eject, device, {}};
        if (verb == "backup")
            return {Command::Backup, device, {}};
        if (verb == "backups")
            return {Command::ListBackups, device, {}};
    } else if (verb == "stage") {
        return {Command::Stage, device, operands};
    } else if (operands.size() == 1) {
        if (verb == "restore")
            return {Command::Restore, device, operands};
        if (verb == "plug-action" &&
            QStringList{"nothing", "open", "sync-eject"}.contains(operands.first()))
            return {Command::PlugAction, device, operands};
    }
    return {};
}

QStringList absolutePaths(const QStringList &paths, const QDir &directory) {
    QStringList result;
    result.reserve(paths.size());
    for (const auto &path : paths)
        result.append(directory.absoluteFilePath(path));
    return result;
}

ResolvedDevice resolveDevice(const Client::ObjectProperties &devices, const QString &selector) {
    if (selector.isEmpty())
        return {DeviceMatch::NotFound, {}};
    QStringList names;
    for (auto it = devices.cbegin(); it != devices.cend(); ++it) {
        if (it->value("Guid").toString().compare(selector, Qt::CaseInsensitive) == 0)
            return {DeviceMatch::Found, it.key()};
        if (it->value("Name").toString() == selector)
            names.append(it.key());
    }
    if (names.size() == 1)
        return {DeviceMatch::Found, names.first()};
    return {names.isEmpty() ? DeviceMatch::NotFound : DeviceMatch::Ambiguous, {}};
}

QString plugActionPatch(const QString &action) {
    return QString::fromUtf8(
        QJsonDocument(QJsonObject{{"plugAction", action}}).toJson(QJsonDocument::Compact));
}

QString jobProgressLine(const QString &path, const QVariantMap &properties) {
    return path + QLatin1Char(' ') + properties.value("ProgressText").toString();
}

QString jobCompletionLine(const QString &path, const Client::JobResult &result) {
    if (result.state == Client::unknownJobResult().state)
        return path + QStringLiteral(" finished, result unknown");
    if (result.state != QStringLiteral("done"))
        return {};
    const auto line = path + QStringLiteral(" done");
    return result.message.isEmpty() ? line : line + QStringLiteral(": ") + result.message;
}

QStringList backupLines(const QVariantList &rows) {
    QStringList lines;
    for (const auto &row : rows)
        lines.append(row.toMap().value("text").toString());
    return lines;
}

} // namespace IPut::Cli
