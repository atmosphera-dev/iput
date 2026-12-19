// SPDX-License-Identifier: GPL-3.0-or-later
#include "cli-arguments.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>
#include <algorithm>
#include <limits>

namespace IPut::Cli {
namespace {
Arguments fixMetadataArguments(const QStringList &values) {
    const auto device = values.first();
    const auto operands = values.mid(1);
    Arguments result{Command::FixMetadata, device, {}};
    if (operands.isEmpty() || operands == QStringList{"--all"}) {
        result.cleanupScope = "all";
    } else if (operands.size() == 2 && operands.first() == "--category" &&
               QStringList{"songs", "music-videos", "artists", "albums"}.contains(
                   operands.last())) {
        result.cleanupScope = "category";
        result.values = {operands.last()};
    } else if (std::none_of(operands.cbegin(), operands.cend(), [](const QString &id) {
                   return id.isEmpty() || id.startsWith("--");
               })) {
        result.cleanupScope = "items";
        result.values = operands;
    } else {
        return {};
    }
    return result;
}

Arguments editArguments(const QStringList &values) {
    if (values.size() < 4 || values[1].isEmpty() || values[1].startsWith("--"))
        return {};
    Arguments result{Command::Edit, values.first(), {values[1]}};
    static const QMap<QString, QString> keys{
        {"--title", "title"},       {"--artist", "artist"},
        {"--album", "album"},       {"--album-artist", "albumArtist"},
        {"--track", "trackNumber"}, {"--disc", "discNumber"},
        {"--cover", "coverPath"},   {"--remember-alias", "rememberArtistAlias"}};
    for (qsizetype i = 2; i < values.size(); ++i) {
        const auto key = keys.value(values[i]);
        if (key.isEmpty() || result.fields.contains(key))
            return {};
        if (key == "rememberArtistAlias") {
            result.fields.insert(key, true);
            continue;
        }
        if (++i == values.size() || values[i].startsWith("--"))
            return {};
        const auto &value = values[i];
        if (key == "trackNumber" || key == "discNumber") {
            bool ok = false;
            const auto number = value.toUInt(&ok);
            if (!ok || number > uint(std::numeric_limits<int>::max()) ||
                !std::all_of(value.cbegin(), value.cend(),
                             [](QChar ch) { return ch >= u'0' && ch <= u'9'; }))
                return {};
            result.fields.insert(key, number);
        } else if (key == "coverPath" && value.isEmpty()) {
            return {};
        } else {
            result.fields.insert(key, value);
        }
    }
    if (result.fields.contains("rememberArtistAlias") &&
        result.fields.value("artist").toString().trimmed().isEmpty())
        return {};
    return result;
}
} // namespace

Arguments parseArguments(const QStringList &args) {
    if (args.isEmpty())
        return {};
    const auto &verb = args.first();
    const auto values = args.mid(1);
    if (!values.isEmpty() && !values.first().isEmpty() && !values.first().startsWith("--")) {
        if (verb == "fix-metadata")
            return fixMetadataArguments(values);
        if (verb == "edit")
            return editArguments(values);
    }
    if (args.contains(QString()))
        return {};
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
                return {Command::AddLibrary, {}, folder, false, "all"};
            if (values.size() == 4 && (values[2] == "--kind" || values[2] == "--video-kind") &&
                (values[3] == "music" || values[3] == "music-videos" || values[3] == "all" ||
                 (values[2] == "--video-kind" && values[3] == "movies")))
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
        if (verb == "prepare")
            return {Command::Prepare, device, {}};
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

int jobExitCode(const Client::JobResult &result) {
    return result.state == QStringLiteral("done") ? (result.skippedCount ? 2 : 0) : 1;
}

QString jobErrorLine(const QString &path, const Client::JobResult &result) {
    if (result.state == Client::unknownJobResult().state || result.state.isEmpty())
        return jobCompletionLine(path, Client::unknownJobResult()) +
               QStringLiteral("; check iput status before retrying");
    if (result.state == QStringLiteral("done"))
        return jobCompletionLine(path, result);
    const auto label = result.errorCode.isEmpty() ? result.state : result.errorCode;
    return path + QLatin1Char(' ') + label +
           (result.message.isEmpty() ? QString{} : QStringLiteral(": ") + result.message);
}

QStringList backupLines(const QVariantList &rows) {
    QStringList lines;
    for (const auto &row : rows)
        lines.append(row.toMap().value("text").toString());
    return lines;
}

} // namespace IPut::Cli
