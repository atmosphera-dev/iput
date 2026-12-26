// SPDX-License-Identifier: GPL-3.0-or-later
#include "cli-arguments.h"
#include "browser.h"
#include "choices.h"
#include "content-types.h"
#include "folder-kind-compat.h"
#include "item-handles.h"

#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTextStream>
#include <algorithm>
#include <limits>
#include <utility>

namespace IPut::Cli {
IntentReply retryBrowse(const std::function<IntentReply()> &read,
                        const std::function<bool()> &waitForChange) {
    auto reply = read();
    while (Client::browseNotReady(reply.error) && waitForChange())
        reply = read();
    return reply;
}

int writeBrowseReply(const IntentReply &reply, const QString &view, QTextStream &out,
                     QTextStream &err, bool paths) {
    if (!reply.error.isEmpty()) {
        err << "iput: " << reply.error;
        if (!reply.message.isEmpty())
            err << ": " << reply.message;
        err << '\n';
        return 1;
    }
    const auto write = [&](std::initializer_list<QStringView> fields) {
        for (auto it = fields.begin(); it != fields.end(); ++it) {
            if (it != fields.begin())
                out << '\t';
            out << Client::escapeField(*it);
        }
        out << '\n';
    };
    using namespace Qt::StringLiterals;
    const auto result = reply.result.value<Client::BrowseResult>();
    if (view == u"files") {
        write({u"HANDLE", u"NAME", u"DETAIL", u"STATE"});
        for (const auto &row : result.rows) {
            const bool folder = row.kind == u"directory";
            const auto handle = Client::ItemHandle{row.kind, row.id}.text();
            write({handle, folder ? row.title : row.fileName, folder ? row.subtitle : row.title,
                   row.state});
        }
    } else if (view == u"folders") {
        write({u"ID", u"KIND", u"STATE", u"DETAIL"});
        for (const auto &row : result.rows) {
            const auto state = row.state.isEmpty()
                                   ? (row.available ? u"available"_s : u"unavailable"_s)
                                   : row.state;
            write({row.id, row.folderKind, state, row.detail});
        }
    } else {
        if (paths)
            write({u"HANDLE", u"TITLE", u"ARTIST", u"ALBUM", u"STATE", u"PATH"});
        else
            write({u"HANDLE", u"TITLE", u"ARTIST", u"ALBUM", u"STATE"});
        for (const auto &row : result.rows) {
            const auto handle = Client::ItemHandle{row.kind, row.id}.text();
            const auto &artist = row.artist.isEmpty() ? row.albumArtist : row.artist;
            if (paths)
                write({handle, row.title, artist, row.album, row.state, row.path});
            else
                write({handle, row.title, artist, row.album, row.state});
        }
    }
    return 0;
}

namespace {
Arguments setupArguments(const QString &device, const QStringList &operands) {
    using Action = Client::SetupDraft::Action;
    Arguments result{Command::Setup, device, {}};
    if (operands.isEmpty())
        return result;
    if (operands == QStringList{"next"})
        result.setupAction = Action::Next;
    else if (operands == QStringList{"back"})
        result.setupAction = Action::Back;
    else if (operands == QStringList{"skip"})
        result.setupAction = Action::Skip;
    else if (operands == QStringList{"finish"})
        result.setupAction = Action::Finish;
    else if (operands.size() == 2 && operands.first() == "step") {
        result.setupAction = Action::Tab;
        result.setupStep = Client::setupStepIndex(operands.last());
        if (result.setupStep < 0)
            return {};
    } else {
        return {};
    }
    return result;
}

bool canonicalChoice(Client::ChoiceKind kind, const QString &key) {
    return Client::choiceIndex(kind, key) >= 0;
}

Arguments browseArguments(const QStringList &values) {
    using namespace Qt::StringLiterals;
    if (values.size() < 2 || values.first().startsWith(u"--"_s))
        return {};
    const bool library = values.first() == u"library"_s;
    const auto &view = values[1];
    const bool members = view == u"members"_s;
    if (!members && (!canonicalChoice(Client::ChoiceKind::MediaView, view) ||
                     (!library && Client::libraryOnlyView(view))))
        return {};
    Client::BrowseQuery query;
    bool paths = false;
    for (qsizetype i = 2; i < values.size();) {
        const auto &flag = values[i++];
        if (flag == u"--paths"_s) {
            if (!library || paths)
                return {};
            paths = true;
            continue;
        }
        if (i == values.size())
            return {};
        const auto &id = values[i++];
        if (flag == u"--path"_s && library && view == u"files"_s && query.path.isEmpty() &&
            !id.isEmpty() && !id.startsWith(u"--"_s) && !id.contains(u'\0')) {
            query.path = id; // The caller resolves it against the working directory.
        } else if (flag == u"--in"_s && query.parent.isEmpty() && !members) {
            query.parent = id; // Keep legacy raw IDs, including ones that start with '--'.
        } else if (flag == u"--folder"_s && library && query.folder.isEmpty() &&
                   !id.startsWith(u"--"_s) && !id.contains(u'\0')) {
            query.folder = id;
        } else if (flag == u"--type"_s && library && query.contentType.isEmpty() &&
                   view != u"files"_s) {
            const auto *type = Client::ContentTypeRegistry::find(id);
            if (!type || (!members && !type->views.contains(view)))
                return {};
            query.contentType = id;
        } else if (flag == u"--group"_s && query.groupKind.isEmpty()) {
            const auto decoded = Client::unescapeField(id);
            const auto handle = decoded ? Client::parseItemHandle(*decoded) : std::nullopt;
            if (!handle || Client::browseGroupKind(Client::itemViewForKind(handle->kind)).isEmpty())
                return {};
            query.groupKind = handle->kind;
            query.groupId = handle->id;
        } else {
            return {};
        }
    }
    if (!query.parent.isEmpty() && !query.groupKind.isEmpty())
        return {};
    if (!query.parent.isEmpty() && !query.folder.isEmpty()) {
        query.groupKind = Client::browseGroupKind(view);
        if (query.groupKind.isEmpty())
            return {};
        query.groupId = std::exchange(query.parent, {});
    }
    if (members && query.folder.isEmpty() && query.groupKind.isEmpty() &&
        query.contentType.isEmpty())
        return {};
    Arguments result{Command::Browse, library ? QString() : values.first(), {}};
    result.browse = Client::browseRequest(view, query);
    result.paths = paths;
    return result;
}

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

Arguments editArguments(const QStringList &values, bool library = false) {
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
        const bool list = library && (key == "artist" || key == "albumArtist");
        if (key.isEmpty() || (!list && result.fields.contains(key)) ||
            (library && key == "rememberArtistAlias"))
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
        } else if (list) {
            auto names = result.fields.value(key).toStringList();
            if (result.fields.contains(key) && (value.isEmpty() || names.isEmpty()))
                return {};
            if (!value.isEmpty())
                names.append(value);
            result.fields.insert(key, names);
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

std::optional<QStringList> libraryTrackIds(const QStringList &values) {
    QStringList result;
    for (const auto &value : values) {
        const auto decoded = Client::unescapeField(value);
        const auto handle = decoded ? Client::parseItemHandle(*decoded) : std::nullopt;
        if (!handle || (handle->kind != "song" && handle->kind != "music-video"))
            return std::nullopt;
        result.append(handle->id);
    }
    return result.isEmpty() ? std::nullopt : std::optional(result);
}

// iput library add|fix-metadata|remove|trash --folder <dir>; add also names the iPod.
Arguments libraryFolderArguments(const QStringList &values) {
    const auto &action = values.first();
    const auto operands = values.mid(3);
    if (values.size() < 3 || values[1] != "--folder" || values[2].isEmpty() ||
        values[2].startsWith("--") || values[2].contains(QChar(0)))
        return {};
    Arguments result{.values = {values[2]}, .folderTarget = true};
    if (action == "add") {
        if (operands.size() != 1 || operands.first().isEmpty() || operands.first().startsWith("--"))
            return {};
        result.command = Command::StageLibraryFolder;
        result.device = operands.first();
        return result;
    }
    if (!operands.isEmpty())
        return {};
    if (action == "fix-metadata") {
        result.command = Command::FixLibraryMetadata;
        result.cleanupScope = "items";
    } else if (action == "remove") {
        result.command = Command::RemoveLibraryItems;
    } else if (action == "trash") {
        result.command = Command::TrashLibraryItems;
    } else {
        return {};
    }
    return result;
}

// iput library browse --view <view> [--path <dir>]
Arguments libraryBrowseArguments(const QStringList &values) {
    if (values.size() < 3 || values[1] != "--view")
        return {};
    return browseArguments(QStringList{"library", values[2]} + values.mid(3));
}

Arguments libraryActionArguments(const QStringList &values) {
    const auto operands = values.mid(1);
    if (values.first() == "edit") {
        if (operands.size() < 3)
            return {};
        const auto ids = libraryTrackIds({operands.first()});
        auto result = editArguments(QStringList{"library"} + operands, true);
        if (!ids || result.command == Command::Invalid)
            return {};
        result.device.clear();
        result.values = *ids;
        result.command = Command::EditLibraryItem;
        return result;
    }
    if (values.first() == "fix-metadata") {
        if (operands == QStringList{"--all"})
            return {.command = Command::FixLibraryMetadata, .cleanupScope = "all"};
        if (operands.first() == "--view") {
            const auto args = browseArguments(QStringList{"library"} + operands.mid(1));
            if (args.command != Command::Browse || args.paths)
                return {};
            return {.command = Command::FixLibraryMetadata,
                    .cleanupScope = "view",
                    .browse = args.browse};
        }
        if (auto ids = libraryTrackIds(operands))
            return {
                .command = Command::FixLibraryMetadata, .values = *ids, .cleanupScope = "items"};
        return {};
    }
    if (values.first() == "remove" || values.first() == "trash") {
        const auto ids = libraryTrackIds(operands);
        if (!ids)
            return {};
        return {.command = values.first() == "remove" ? Command::RemoveLibraryItems
                                                      : Command::TrashLibraryItems,
                .values = *ids};
    }
    if (values.first() == "restore" && !operands.contains(QString{}))
        return {.command = Command::RestoreLibraryItems, .values = operands};
    if (values.first() == "undo" && operands.size() == 1 && !operands.first().isEmpty())
        return {.command = Command::UndoLibraryTrash, .values = operands};
    return {};
}
} // namespace

QString libraryDirectoryTarget(const QString &operand, const QString &directory) {
    const auto prefix = QStringLiteral("directory:");
    if (operand.startsWith(prefix) && operand.size() > prefix.size())
        return QDir::cleanPath(operand.mid(prefix.size()));
    return libraryFolderTarget(operand, directory);
}

QString libraryFolderTarget(const QString &operand, const QString &directory) {
    if (const auto handle = Client::parseItemHandle(operand); handle && handle->kind == "folder")
        return handle->id;
    return QDir::cleanPath(QDir(directory).absoluteFilePath(operand));
}

Arguments playlistArguments(const QStringList &values) {
    if (values.size() < 3 || values.contains(QString()))
        return {};
    const auto action = values.first();
    const auto operands = values.mid(2);
    const bool valid = (action == "create") ||
                       ((action == "show" || action == "delete") && operands.size() == 1) ||
                       ((action == "rename" || action == "remove") && operands.size() == 2) ||
                       (action == "move" && operands.size() == 3) ||
                       (action == "add" && operands.size() >= 2 &&
                        (operands[1] != "--at" || operands.size() >= 4));
    if (!valid || values[1].startsWith("--"))
        return {};
    return {Command::Playlist, values[1], QStringList{action} + operands};
}

bool editPlaylist(const QStringList &operands, const QStringList &tracks, QString &name,
                  QStringList &entries, QString &error) {
    const auto action = operands.value(0);
    const auto position = [&](qsizetype operand, qsizetype limit) {
        bool ok = false;
        const auto value = operands.value(operand).toInt(&ok);
        return ok && value >= 1 && value <= limit ? value - 1 : -1;
    };
    if (action == "create") {
        name = operands.value(1);
        entries = tracks;
    } else if (action == "rename") {
        name = operands.value(2);
    } else if (action == "add") {
        const auto at =
            operands.value(2) == "--at" ? position(3, entries.size() + 1) : entries.size();
        if (at < 0) {
            error = "Insertion position must be between 1 and the playlist length plus 1.";
            return false;
        }
        for (qsizetype i = 0; i < tracks.size(); ++i)
            entries.insert(at + i, tracks[i]);
    } else if (action == "remove" || action == "move") {
        const auto from = position(2, entries.size());
        const auto to = action == "move" ? position(3, entries.size()) : from;
        if (from < 0 || to < 0) {
            error = "Position must be between 1 and the playlist length.";
            return false;
        }
        if (action == "remove")
            entries.removeAt(from);
        else
            entries.move(from, to);
    } else {
        error = "Unknown playlist edit.";
        return false;
    }
    return true;
}

Arguments parseArguments(const QStringList &args) {
    if (args.isEmpty())
        return {};
    const auto &verb = args.first();
    const auto values = args.mid(1);
    if (verb == "playlist")
        return playlistArguments(values);
    if (verb == "folders") {
        if (values.size() == 3 && values[0] == "kind" && !values[1].isEmpty() &&
            canonicalChoice(Client::ChoiceKind::Folder, values[2]))
            return {Command::FolderKind, {}, {values[1]}, false, values[2]};
        return {};
    }
    if (verb == "debug")
        return values == QStringList{"memory"} ? Arguments{Command::DebugMemory, {}, {}}
                                               : Arguments{};
    if (verb == "library" && values.size() > 1) {
        const auto &action = values.first();
        if (values[1] == "--folder")
            return libraryFolderArguments(values);
        if (action == "browse")
            return libraryBrowseArguments(values);
        if (action == "edit" || action == "fix-metadata" || action == "restore" ||
            action == "trash" || action == "undo" ||
            (action == "remove" && (values.size() > 2 || values[1].startsWith("song:") ||
                                    values[1].startsWith("music-video:"))))
            return libraryActionArguments(values);
    }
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
    if (verb == "app-icon" && values.size() == 1 &&
        canonicalChoice(Client::ChoiceKind::AppIcon, values.first()))
        return {Command::AppIcon, {}, values};
    if (verb == "library") {
        if (values == QStringList{"list"})
            return {Command::ListLibrary, {}, {}};
        if (values.size() < 2 || values[1].startsWith("--"))
            return {};
        const QStringList folder{values[1]};
        if (values.first() == "add") {
            if (values.size() == 2)
                return {Command::AddLibrary, {}, folder, false, "all"};
            if (values.size() == 4 && (values[2] == "--kind" || values[2] == "--video-kind")) {
                if (values[2] == "--video-kind") {
                    const auto legacy = iput::dbus::folderKindForLegacyVideoKind(values[3]);
                    if (!legacy.isEmpty())
                        return {Command::AddLibrary, {}, folder, false, legacy.toString()};
                }
                if (canonicalChoice(Client::ChoiceKind::Folder, values[3]))
                    return {Command::AddLibrary, {}, folder, false, values[3]};
            }
        } else if (values.first() == "remove" && values.size() == 2) {
            return {Command::RemoveLibrary, {}, folder};
        }
        return {};
    }
    if (verb == "browse")
        return browseArguments(values);
    if (values.size() == 2 && values.first() == "backup-policy" && !verb.startsWith("--") &&
        canonicalChoice(Client::ChoiceKind::BackupPolicy, values.last()))
        return {Command::BackupPolicy, verb, {values.last()}};
    const auto &device = values.first();
    const auto operands = values.mid(1);
    if (!device.startsWith("--")) {
        if (verb == "stage" && !operands.isEmpty())
            return {Command::Stage, device, operands};
        if (verb == "remove" && !operands.isEmpty())
            return {Command::Remove, device, operands};
        if (verb == "save" && operands.size() >= 2)
            return {Command::Save, device, operands};
        if (verb == "sync") {
            Arguments sync{Command::Sync, device, {}};
            for (const auto &option : operands) {
                if (option == "--eject" && sync.command != Command::SyncAndEject)
                    sync.command = Command::SyncAndEject;
                else if ((option == "--backup-first" || option == "--sync-now") &&
                         sync.firstSyncChoice.isEmpty())
                    sync.firstSyncChoice = option.mid(2);
                else
                    return {};
            }
            return sync;
        }
    }
    for (const auto &value : values) {
        if (value.startsWith("--"))
            return {};
    }

    if (verb == "setup")
        return setupArguments(device, operands);
    if (verb == "color" && operands.size() == 2 && Client::appearancePart(operands[0])) {
        static const QRegularExpression hex(QStringLiteral("\\A#[0-9a-fA-F]{6}\\z"));
        if (operands[1] == "default" || hex.match(operands[1]).hasMatch())
            return {Command::Color, device, operands};
    }
    if (operands.isEmpty()) {
        if (verb == "stop")
            return {Command::Stop, device, {}};
        if (verb == "eject")
            return {Command::Eject, device, {}};
        if (verb == "backup")
            return {Command::Backup, device, {}};
        if (verb == "prepare")
            return {Command::Prepare, device, {}};
        if (verb == "backups")
            return {Command::ListBackups, device, {}};
    } else if (operands.size() == 1) {
        if (verb == "undo")
            return {Command::Undo, device, operands};
        if (verb == "rename")
            return {Command::Rename, device, operands};
        if (verb == "accent" && canonicalChoice(Client::ChoiceKind::Accent, operands.first()))
            return {Command::Accent, device, operands};
        if (verb == "framing" && canonicalChoice(Client::ChoiceKind::Framing, operands.first()))
            return {Command::Framing, device, operands};
        if (verb == "audio-format" &&
            canonicalChoice(Client::ChoiceKind::AudioFormat, operands.first()))
            return {Command::AudioFormat, device, operands};
        if (verb == "restore")
            return {Command::Restore, device, operands};
        if (verb == "plug-action" &&
            QStringList{"nothing", "open", "sync-eject"}.contains(operands.first()))
            return {Command::PlugAction, device, operands};
        if (verb == "backup-policy" &&
            canonicalChoice(Client::ChoiceKind::BackupPolicy, operands.first()))
            return {Command::BackupPolicy, device, operands};
        if (verb == "link-eject" && QStringList{"on", "off"}.contains(operands.first()))
            return {Command::LinkEject, device, operands};
    }
    return {};
}

void writeMemoryReport(QTextStream &out, const QVariantMap &report) {
    const auto printValue = [&out](const QVariantMap &fields, const QString &key) {
        if (const auto value = fields.constFind(key); value != fields.cend())
            out << value->toULongLong() << " B";
        else
            out << "unavailable";
        out << '\n';
    };
    for (const auto &key : {"memory.current", "memory.peak"}) {
        out << key << ": ";
        printValue(report, QString::fromLatin1(key));
    }
    for (const auto &key : {"file", "anon", "shmem"}) {
        out << "memory.stat " << key << ": ";
        printValue(report, QString::fromLatin1(key));
    }
    out << "iputd RssAnon: ";
    printValue(report, QStringLiteral("RssAnon"));
    const auto children = report.value("children").toList();
    if (children.isEmpty())
        out << "Children: none\n";
    for (const auto &child : children) {
        const auto row = child.toMap();
        out << "Child " << row.value("pid").toLongLong() << ' '
            << Client::escapeField(row.value("name").toString()) << " VmRSS: ";
        printValue(row, QStringLiteral("VmRSS"));
    }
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

QString firstImportHint(const QString &guid, const QVariantMap &choice) {
    if (choice.isEmpty())
        return {};
    QStringList parts{choice.value("title").toString(), choice.value("summary").toString()};
    if (!choice.value("backup").toString().isEmpty())
        parts.append(choice.value("backup").toString());
    parts.append(QStringLiteral("Run iput prepare %1 to start.").arg(guid));
    return parts.join(u' ').simplified();
}

QString firstImportAnswer(const QString &answer) {
    const auto key = answer.trimmed().toLower();
    if (key.isEmpty() || key == u"1")
        return QStringLiteral("start");
    if (key == u"2" || key == u"l")
        return QStringLiteral("later");
    if (key == u"3" || key == u"e")
        return QStringLiteral("eject");
    return {};
}

QStringList firstSyncPromptLines(const QString &title, const QVariantMap &choice) {
    QStringList lines{title, QStringLiteral("1. ") + choice.value("backupText").toString(),
                      QStringLiteral("2. ") + choice.value("syncText").toString()};
    const auto warning = choice.value("warningText").toString();
    if (!warning.isEmpty())
        lines.append(warning);
    return lines;
}

QString plugActionPatch(const QString &action) {
    return QString::fromUtf8(
        QJsonDocument(QJsonObject{{"plugAction", action}}).toJson(QJsonDocument::Compact));
}

QString syncEjectLinkLine(const QVariantMap &device) {
    return Client::syncEjectLinked(device) ? QStringLiteral("Sync + Eject: linked")
                                           : QStringLiteral("Sync + Eject: not linked");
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

bool stageBatchCanContinue(const Client::JobResult &result) {
    // The daemon reports a Stage job that only skipped items as failed. A separate
    // batch of this invocation can still do useful work.
    return result.state == QStringLiteral("done") ||
           (result.state == QStringLiteral("failed") &&
            result.errorCode == QStringLiteral("StageSkipped") && result.skippedCount > 0);
}

int mixedStageExitCode(const Client::JobResult &items, const Client::JobResult &paths) {
    if (!stageBatchCanContinue(items) || !stageBatchCanContinue(paths) ||
        (items.state != QStringLiteral("done") && paths.state != QStringLiteral("done")))
        return 1;
    return items.skippedCount || paths.skippedCount ? 2 : 0;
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
    for (const auto &row : rows) {
        const auto values = row.toMap();
        const auto text = values.value("text").toString();
        const auto scope = values.value("scope").toString();
        lines.append(scope.isEmpty() ? text : text + QStringLiteral(" [%1]").arg(scope));
    }
    return lines;
}

} // namespace IPut::Cli
