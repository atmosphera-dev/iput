// SPDX-License-Identifier: GPL-3.0-or-later
#include "cli-arguments.h"
#include "browser.h"
#include "iput-dbus-contract.h"
#include "item-handles.h"
#include "row-actions.h"
#include "service-connection.h"
#include "settings-writer.h"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QProcess>
#include <QTextStream>
#include <QTimer>
#include <algorithm>
#include <cstdio>
#include <initializer_list>
#include <unistd.h>

namespace {
using namespace IPut::Cli;
using namespace IPut::Client;
using namespace Qt::StringLiterals;

void writeTsvRow(QTextStream &out, std::initializer_list<QStringView> fields) {
    for (auto it = fields.begin(); it != fields.end(); ++it) {
        if (it != fields.begin())
            out << '\t';
        out << escapeField(*it);
    }
    out << '\n';
}

void printUsage(FILE *stream) {
    QTextStream(stream)
        << "usage: iput status [--verbose] | devices | log\n"
        << "       iput debug memory\n"
        << "       iput sync <dev> [--eject] [--backup-first | --sync-now]\n"
        << "       iput stop <dev> | eject <dev>\n"
        << "       iput plug-action <dev> nothing|open|sync-eject\n"
        << "       iput link-eject <dev> on|off\n"
        << "       iput library add <folder> [--kind music|music-videos|all]\n"
        << "       iput library remove <folder>\n"
        << "       iput folders kind <folder|folder:id> music|music-videos|all\n"
        << "       iput library list\n"
        << "       iput library edit <kind:id> [--title ...] [--artist ...] [--album ...]\n"
        << "           [--album-artist ...] [--track N] [--disc N] [--cover <path>]\n"
        << "       iput library fix-metadata <kind:id>... | --all\n"
        << "       iput library fix-metadata --view <view> [--type <type>] [--folder <id>]\n"
        << "           [--in <id> | --group <kind:id>]\n"
        << "       iput library remove <kind:id>... | restore <path>...\n"
        << "       iput library trash <kind:id>... | undo <undo-token>\n"
        << "       iput library add --folder <dir> <dev>\n"
        << "       iput library fix-metadata|remove|trash --folder <dir>\n"
        << "       iput library browse --view <view> [--path <dir>]\n"
        << "       iput browse library <view> [--type music|music-videos] [--folder <id>] "
           "[--in <id> | --group <kind:id>] "
           "[--paths]\n"
        << "       iput browse library files [--path <dir>]\n"
        << "       iput browse <dev> <view> [--in <id> | --group <kind:id>]\n"
        << "       iput stage <dev> <kind:id|absolute-file-path>...\n"
        << "       iput remove <dev> <kind:id>... | undo <dev> <undo-token>\n"
        << "       iput save <dev> <library-folder> <kind:id>...\n"
        << "       iput rename <dev> <name> | color <dev> body|wheel <#rrggbb|default>\n"
        << "       iput accent <dev> body|wheel | framing <dev> fill|whole\n"
        << "       iput audio-format <dev> aac|mp3\n"
        << "       iput app-icon plastic|neon|drawing\n"
        << "       iput setup <dev> [next|back|skip|finish|step <meet|library|plug-in>]\n"
        << "       iput fix-metadata <dev> [--all | --category <cat> | <staging-ids...>]\n"
        << "       iput edit <dev> <staging-id> [--title ...] [--artist ...]\n"
        << "           [--album ...] [--album-artist ...] [--track N] [--disc N]\n"
        << "           [--cover <path>] [--remember-alias]\n"
        << "       iput playlist create <dev> <name> [<track>...]\n"
        << "       iput playlist show|delete <dev> <playlist>\n"
        << "       iput playlist add <dev> <playlist> [--at N] <track>...\n"
        << "       iput playlist remove <dev> <playlist> <N>\n"
        << "       iput playlist move <dev> <playlist> <from> <to>\n"
        << "       iput playlist rename <dev> <playlist> <new-name>\n"
        << "       iput backup <dev> | backups <dev> | restore <dev> <backup-id>\n"
        << "       iput <dev> backup-policy off|connect|sync\n"
        << "       iput prepare <dev>\n"
        << "<dev> is a GUID or an exact device name.\n"
        << R"(TSV fields escape backslash as \\, tab as \t, line feed as \n, and carriage return as \r.)"
        << '\n'
        << "Copy handles as printed into stage, remove, save or --group; these decode the "
           "escapes.\n"
        << "Bare absolute stage paths are not decoded. Other input fields use their original "
           "text.\n"
        << "--folder is Library-only. Use members with --folder for mixed media.\n"
        << "--type is Library-only and filters to songs or music videos. Without it, "
           "the view keeps its usual media selection.\n"
        << "With --folder, --in infers the group kind from albums, artists or playlists.\n"
        << "Browse scopes do not limit later stage commands; handles address whole objects.\n"
        << "Daemon session bus service: " << iput::dbus::Service << '\n';
}

int failure(const QString &error, const QString &message = {}) {
    QTextStream out(stderr);
    out << "iput: " << error;
    if (!message.isEmpty())
        out << ": " << message;
    out << '\n';
    return 1;
}

int showLog() {
    const auto result =
        QProcess::execute("journalctl", {"--user", "--unit=iputd.service", "--no-pager"});
    if (result == -2)
        return failure("Could not start journalctl");
    if (result < 0)
        return failure("journalctl did not exit normally");
    return result;
}

QString waitForSnapshot(ServiceConnection &service) {
    QEventLoop loop;
    QTimer deadline;
    deadline.setSingleShot(true);
    QObject::connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(&service, &ServiceConnection::changed, &loop, [&] {
        if (service.ready() || !service.errorName().isEmpty())
            loop.quit();
    });
    service.start();
    if (!service.ready() && service.errorName().isEmpty()) {
        deadline.start(40000);
        loop.exec();
    }
    if (service.ready())
        return {};
    const auto error = service.errorName();
    return error.isEmpty() ? QString("Timed out waiting for the iPut snapshot") : error;
}

IntentReply await(ServiceConnection &service, quint64 id, QTimer *timeout = nullptr) {
    QEventLoop loop;
    IntentReply reply;
    QObject::connect(&service, &ServiceConnection::intentFinished, &loop,
                     [&](quint64 finished, const QVariant &result, const QString &error,
                         const QString &message) {
                         if (finished == id) {
                             reply = {result, error, message};
                             loop.quit();
                         }
                     });
    if (timeout)
        QObject::connect(timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    loop.exec();
    return reply;
}

QString promptFirstImport(const QString &guid, const QVariantMap &choice) {
    QTextStream out(stderr);
    if (!isatty(fileno(stdin)) || !isatty(fileno(stderr))) {
        out << firstImportHint(guid, choice) << Qt::endl;
        return {};
    }
    for (const auto &key : {"title", "summary", "backup", "detail"}) {
        const auto line = choice.value(key).toString();
        if (!line.isEmpty())
            out << line << Qt::endl;
    }
    QTextStream in(stdin);
    for (;;) {
        out << "Choose [1=Start now (default), 2=Later, 3=Eject iPod]: " << Qt::flush;
        const auto line = in.readLine();
        if (line.isNull())
            return u"later"_s;
        const auto answer = firstImportAnswer(line);
        if (!answer.isEmpty())
            return answer;
    }
}

QString promptFirstSync(const QString &title, const QVariantMap &choice) {
    const bool interactive = isatty(fileno(stdin)) && isatty(fileno(stderr));
    QTextStream out(stderr);
    for (const auto &line : firstSyncPromptLines(title, choice))
        out << line << '\n';
    if (!interactive) {
        out << "First sync requires --backup-first or --sync-now." << Qt::endl;
        return {};
    }
    QTextStream in(stdin);
    while (true) {
        out << "Choose [1 (default), 2, c=Cancel]: " << Qt::flush;
        const auto line = in.readLine();
        if (line.isNull() || line.trimmed().toLower() == u"c")
            return {};
        const auto answer = line.trimmed();
        if (answer.isEmpty() || answer == u"1")
            return u"backup-first"_s;
        if (answer == u"2")
            return u"sync-now"_s;
    }
}

int waitForJob(ServiceConnection &service, const QString &owner, const QString &path) {
    QEventLoop loop;
    QTextStream out(stdout);
    QString lastLine;
    int exitCode = 1;
    bool finished = false;
    const auto complete = [&](const JobResult &result) {
        if (finished)
            return;
        finished = true;
        loop.quit();
        exitCode = jobExitCode(result);
        if (exitCode == 0)
            out << jobCompletionLine(path, result) << Qt::endl;
        else
            QTextStream(stderr) << jobErrorLine(path, result) << Qt::endl;
    };
    const auto update = [&] {
        if (finished)
            return;
        const auto result = service.jobResult(path, owner);
        if (!result.state.isEmpty()) {
            complete(result);
            return;
        }
        if (service.owner() != owner || owner.isEmpty()) {
            complete(unknownJobResult());
            return;
        }
        const auto job = service.snapshot().jobs.value(path);
        if (job.isEmpty() || isTerminalJobState(job.value("State").toString()))
            return;
        const auto line = jobProgressLine(path, job);
        if (line != lastLine) {
            lastLine = line;
            out << line << Qt::endl;
        }
    };
    QObject::connect(&service, &ServiceConnection::changed, &loop, update);
    QObject::connect(&service, &ServiceConnection::jobFinished, &loop, [&](const QString &job) {
        if (job == path)
            update();
    });
    QObject::connect(&service, &ServiceConnection::jobReadFailed, &loop,
                     [&](const QString &job, const QString &error, const QString &message) {
                         if (job == path && service.owner() == owner)
                             complete({"failed", error, message});
                     });
    update();
    if (!finished)
        loop.exec();
    return exitCode;
}

template <typename Start>
JobResult followJob(ServiceConnection &service, Start start, bool printUndo = false) {
    QEventLoop loop;
    quint64 id = 0;
    QString path, lastLine;
    const auto owner = service.owner();
    OperationOutcome outcome;
    QTextStream out(stdout);
    QObject::connect(
        &service, &ServiceConnection::intentFinished, &loop,
        [&](quint64 finished, const QVariant &reply, const QString &error, const QString &) {
            if (finished == id && error.isEmpty())
                path = reply.toString();
        });
    QObject::connect(&service, &ServiceConnection::operationFinished, &loop,
                     [&](quint64 finished, const OperationOutcome &result, const QString &) {
                         if (finished == id) {
                             outcome = result;
                             loop.quit();
                         }
                     });
    QObject::connect(&service, &ServiceConnection::jobReadFailed, &loop,
                     [&](const QString &job, const QString &error, const QString &message) {
                         if (job == path && owner == service.owner()) {
                             outcome = {path, unknownJobResult().state, error, message};
                             loop.quit();
                         }
                     });
    QObject::connect(&service, &ServiceConnection::changed, &loop, [&] {
        if (path.isEmpty() || service.owner() != owner || !outcome.state.isEmpty())
            return;
        const auto job = service.snapshot().jobs.value(path);
        if (job.isEmpty() || isTerminalJobState(job.value("State").toString()))
            return;
        const auto line = jobProgressLine(path, job);
        if (line != lastLine) {
            lastLine = line;
            out << line << Qt::endl;
        }
    });
    id = start();
    loop.exec();
    const JobResult result{outcome.state, outcome.errorCode, outcome.message, outcome.skippedCount,
                           outcome.undoToken};
    if (outcome.jobPath.isEmpty()) {
        if (outcome.state == unknownJobResult().state)
            failure(u"Job result unknown; check iput status before retrying"_s);
        else
            failure(outcome.errorCode, outcome.message);
        return result;
    }
    if (jobExitCode(result) == 0)
        out << jobCompletionLine(path, result) << '\n';
    else
        QTextStream(stderr) << jobErrorLine(path, result) << '\n';
    if (printUndo && !outcome.undoToken.isEmpty())
        writeTsvRow(out, {u"undo-token", outcome.undoToken});
    return result;
}

IntentReply browse(ServiceConnection &service, const QString &device,
                   const BrowseRequest &request) {
    const BrowseTarget target =
        device.isEmpty() ? BrowseTarget{}
                         : BrowseTarget{BrowseTarget::Surface::Staging, QDBusObjectPath(device)};
    QEventLoop changed;
    QTimer deadline;
    deadline.setSingleShot(true);
    deadline.setTimerType(Qt::PreciseTimer);
    quint64 revision = 0, seen = 0;
    bool waiting = false;
    IntentReply notReady;
    const auto invalidated = [&] {
        ++revision;
        changed.quit();
    };
    if (device.isEmpty())
        QObject::connect(&service, &ServiceConnection::libraryChanged, &changed, invalidated);
    else
        QObject::connect(&service, &ServiceConnection::stagingChanged, &changed,
                         [&](const QString &name) {
                             if (name == device)
                                 invalidated();
                         });
    QObject::connect(&deadline, &QTimer::timeout, &changed, &QEventLoop::quit);
    return retryBrowse(
        [&] {
            seen = revision;
            auto reply = await(service, service.browse(target, request.view, request.query),
                               waiting ? &deadline : nullptr);
            if (waiting && !deadline.isActive())
                return notReady;
            if (browseNotReady(reply.error))
                notReady = reply;
            return reply;
        },
        [&] {
            if (!waiting) {
                waiting = true;
                deadline.start(30000);
            }
            if (deadline.isActive() && revision == seen)
                changed.exec();
            return deadline.isActive() && revision != seen;
        });
}

int printBrowse(ServiceConnection &service, const QString &device, const BrowseRequest &request,
                bool paths = false) {
    const auto reply = browse(service, device, request);
    QTextStream out(stdout), err(stderr);
    return writeBrowseReply(reply, request.view, out, err, paths);
}

int unsupportedOperand(const QString &operand) {
    QTextStream(stderr) << "Use <kind>:<id> from iput browse, or an absolute file path: " << operand
                        << '\n';
    return 1;
}

std::optional<QString> stagingOperand(const QString &operand, const QString &root, bool playlist) {
    if (const auto decoded = unescapeField(operand)) {
        if (const auto handle = parseItemHandle(*decoded)) {
            const auto expected = playlist                             ? u"playlist"_s
                                  : handle->id.startsWith(u"Music/"_s) ? u"song"_s
                                                                       : u"music-video"_s;
            return handle->kind == expected ? std::optional(handle->id) : std::nullopt;
        }
    } else if (operand.startsWith(u"song:"_s) || operand.startsWith(u"music-video:"_s) ||
               operand.startsWith(u"playlist:"_s)) {
        return std::nullopt;
    }
    return operand.startsWith(u'/') ? QDir(root).relativeFilePath(operand) : operand;
}

int playlistCommand(const Arguments &args, ServiceConnection &service, const QString &device) {
    const auto action = args.values.first();
    const auto root = service.snapshot().devices.value(device).value("StagingPath").toString();
    const auto owner = service.owner();
    QString id, revision, name;
    QStringList entries;
    if (action != "create") {
        const auto operand = stagingOperand(args.values.value(1), root, true);
        if (!operand)
            return failure(u"Use a valid playlist handle from this iPod."_s);
        const auto reply = browse(service, device, browseRequest(u"playlists"_s));
        if (!reply.error.isEmpty())
            return failure(reply.error, reply.message);
        QStringList matches;
        const auto rows = reply.result.value<BrowseResult>().rows;
        for (const auto &row : rows) {
            if (row.id == *operand)
                matches = {row.id};
        }
        if (matches.isEmpty()) {
            for (const auto &row : rows) {
                if (row.title == args.values.value(1))
                    matches.append(row.id);
            }
        }
        if (matches.size() != 1)
            return failure(u"Playlist not found or name is ambiguous; use its playlist handle."_s);
        id = matches.first();
        if (action == "delete")
            return jobExitCode(
                followJob(service, [&] { return service.unstage(device, {id}); }, true));
        const auto document = await(service, service.getPlaylist(device, id));
        if (!document.error.isEmpty())
            return failure(document.error, document.message);
        const auto map = document.result.toMap();
        revision = map.value("revision").toString();
        name = map.value("name").toString();
        entries = map.value("entries").toStringList();
        if (action == "show") {
            QTextStream out(stdout);
            writeTsvRow(out, {u"playlist", id, name, revision});
            out << "POSITION\tENTRY\n";
            for (qsizetype i = 0; i < entries.size(); ++i)
                writeTsvRow(out, {QString::number(i + 1), entries[i]});
            return 0;
        }
    }
    QStringList tracks;
    const auto firstTrack = action == "create" ? 2 : args.values.value(2) == "--at" ? 4 : 2;
    if (action == "create" || action == "add") {
        for (const auto &operand : args.values.mid(firstTrack)) {
            const auto track = stagingOperand(operand, root, false);
            if (!track)
                return failure(
                    u"Use matching staged song or music-video handles from this iPod."_s);
            tracks.append(*track);
        }
    }
    QString error;
    if (!editPlaylist(args.values, tracks, name, entries, error))
        return failure(error);
    if (service.owner() != owner)
        return failure(u"The service restarted. Reload before saving this playlist."_s);
    return jobExitCode(followJob(
        service, [&] { return service.savePlaylist(device, id, revision, name, entries); }));
}

int organize(const Arguments &args, ServiceConnection &service, const QString &device) {
    const bool stage = args.command == Command::Stage;
    const bool save = args.command == Command::Save;
    QList<ItemHandle> handles;
    QStringList absoluteFiles, views;
    for (const auto &operand : (save ? args.values.mid(1) : args.values)) {
        if (stage && operand.startsWith(u'/') && !operand.contains(u'\0')) {
            absoluteFiles.append(operand);
            continue;
        }
        const auto decoded = unescapeField(operand);
        if (!decoded)
            return failure(u"Invalid escape in item handle"_s, operand);
        if (const auto handle = parseItemHandle(*decoded)) {
            handles.append(*handle);
            const auto view = itemViewForKind(handle->kind);
            if (handle->kind != u"folder" && !views.contains(view))
                views.append(view);
        } else {
            return unsupportedOperand(operand);
        }
    }

    const auto owner = service.owner();
    QList<Item> rows;
    for (const auto &view : views) {
        const auto reply = browse(service, stage ? QString{} : device, browseRequest(view));
        if (!reply.error.isEmpty())
            return failure(reply.error, reply.message);
        rows.append(reply.result.value<BrowseResult>().rows);
    }
    QString destination;
    bool destinationAvailable = false;
    if (save) {
        destination = QDir::cleanPath(QDir::current().absoluteFilePath(args.values.first()));
        const auto reply = browse(service, {}, browseRequest(u"folders"_s));
        if (!reply.error.isEmpty())
            return failure(reply.error, reply.message);
        const auto folders = reply.result.value<BrowseResult>();
        destinationAvailable =
            hasAvailableFolder(folders.rows) &&
            std::any_of(folders.rows.cbegin(), folders.rows.cend(),
                        [&](const Item &row) { return row.id == destination && row.available; });
        if (!destinationAvailable)
            return failure(u"Library folder is not available"_s, destination);
    }
    QStringList ids;
    const auto matches = resolveHandles(handles, rows);
    for (qsizetype i = 0; i < handles.size(); ++i) {
        const auto *row = matches[i];
        if (stage) {
            if (!row || (opensGroup(*row) && row->kind != u"playlist" && row->stageIds.isEmpty())) {
                // Not a wire media ID or a playlist path, so it can only be a named skip.
                ids.append(handles[i].text());
            } else if (opensGroup(*row) && row->kind != u"playlist") {
                ids.append(row->stageIds);
            } else {
                ids.append(row->id);
            }
        } else {
            if (!row)
                return failure(u"Staging item not found"_s, handles[i].text());
            const auto actions = describeRow(*row, false, true, true, destinationAvailable);
            if (save && !opensGroup(*row) && actions.save.enabled)
                ids.append(row->id);
            else if (!save) {
                const auto intent = rowIntent(RowAction::Remove, *row, actions);
                if (!intent)
                    return failure(u"Cannot remove this staging item"_s, handles[i].text());
                ids.append(intent->ids);
            } else {
                return failure(u"Cannot save this staging item to the Library"_s,
                               handles[i].text());
            }
        }
    }
    if (service.owner() != owner)
        return failure(u"The iPut service owner changed"_s);
    if (save)
        return jobExitCode(
            followJob(service, [&] { return service.saveToLibrary(device, ids, destination); }));
    if (!stage)
        return jobExitCode(followJob(service, [&] { return service.unstage(device, ids); }, true));

    const auto stagePaths = [&] {
        return followJob(service, [&] { return service.stagePaths(device, absoluteFiles); });
    };
    if (ids.isEmpty())
        return jobExitCode(stagePaths());

    const auto items = followJob(service, [&] { return service.stage(device, ids); });
    if (absoluteFiles.isEmpty() || !stageBatchCanContinue(items))
        return jobExitCode(items);
    if (service.owner() != owner)
        return failure(u"The iPut service owner changed"_s);
    return mixedStageExitCode(items, stagePaths());
}

int applySettings(SettingsWriter &writer, const QJsonObject &patch) {
    if (!writer.ready())
        return failure(u"Settings are not available."_s);
    if (patch.isEmpty())
        return 0;
    QEventLoop loop;
    QObject::connect(&writer, &SettingsWriter::changed, &loop, [&] {
        if (!writer.pending())
            loop.quit();
    });
    writer.enqueue(patch);
    if (writer.pending())
        loop.exec();
    return writer.error().isEmpty() ? 0 : failure(writer.error());
}

SettingsContext settingsContext(const QVariantMap &device, const QString &path,
                                const SettingsWriter &writer) {
    // Like DeviceHandle, require a current snapshot with a GUID and a ready writer.
    return {1, 1, path, !device.value("Guid").toString().isEmpty() && writer.ready()};
}

int setupCommand(const Arguments &args, ServiceConnection &service, const QString &path) {
    SettingsWriter writer(service, path);
    const auto owner = service.owner();
    auto device = service.snapshot().devices.value(path);
    const auto complete = [&] {
        if (args.setupAction)
            return failure(u"Setup is already complete."_s);
        QTextStream out(stdout);
        writeTsvRow(out, {u"STATUS"});
        writeTsvRow(out, {u"complete"});
        return 0;
    };
    if (!device.value("NeedsSetup").toBool())
        return complete();

    using Action = SetupDraft::Action;
    SetupState state;
    state.progress.observe(device.value("SetupStep").toInt());
    if (state.progress.step() == 2 && (!args.setupAction || args.setupAction == Action::Finish) &&
        writer.ready()) {
        const auto folders = browse(service, {}, browseRequest(u"folders"_s));
        state.foldersLoaded = folders.error.isEmpty();
        state.hasFolders = !folders.result.value<BrowseResult>().rows.isEmpty();
        if (!state.foldersLoaded)
            state.folderError = Browser::readError(Browser::State::Failed);
        if (service.owner() != owner || !service.snapshot().devices.contains(path))
            return failure(u"The iPod is not available."_s);
        device = service.snapshot().devices.value(path);
        if (!device.value("NeedsSetup").toBool())
            return complete();
        state.progress = {};
        state.progress.observe(device.value("SetupStep").toInt());
    }
    state.context = settingsContext(device, path, writer);
    state.suggestedName = device.value("SuggestedName", device.value("Name")).toString();
    state.plugAction = device.value("PlugAction").toString();
    state.setupBlockedReason = device.value("SetupBlockedReason").toString();
    SetupDraft draft;
    draft.update(state);
    if (args.setupAction) {
        const auto reason = draft.blockedReason(*args.setupAction, args.setupStep);
        if (!reason.isEmpty())
            return failure(reason);
        const auto result =
            applySettings(writer, draft.navigate(*args.setupAction, args.setupStep));
        if (!result && *args.setupAction == Action::Finish) {
            const auto current = service.snapshot().devices.value(path);
            const auto hint = firstImportHint(current.value("Guid").toString(),
                                              current.value("FirstImportChoice").toMap());
            if (!hint.isEmpty())
                QTextStream(stdout) << hint << Qt::endl;
        }
        return result;
    }
    QTextStream out(stdout);
    writeTsvRow(out, {u"STEP", u"ACTION", u"ENABLED", u"REASON"});
    const auto key = setupStepKey(draft.step());
    const auto print = [&](const QString &label, Action action, int index = -1) {
        const auto reason = draft.blockedReason(action, index);
        writeTsvRow(out, {key, label, reason.isEmpty() ? u"yes" : u"no", reason});
    };
    print(u"next"_s, Action::Next);
    print(u"back"_s, Action::Back);
    print(u"skip"_s, Action::Skip);
    for (int i = 0; !setupStepKey(i).isEmpty(); ++i)
        print(u"step "_s + setupStepKey(i), Action::Tab, i);
    print(u"finish"_s, Action::Finish);
    return 0;
}

void printDevices(QTextStream &out, const Snapshot &snapshot, bool verbose, bool status) {
    const auto &devices = snapshot.devices;
    for (const auto &path : sortedDevicePaths(devices)) {
        const auto row = devices.value(path);
        const auto job = snapshot.jobs.value(row.value("ActiveJob").toString());
        auto text = row.value("StatusText").toString();
        if (status && text.isEmpty())
            text = job.value("ProgressText").toString();
        writeTsvRow(out, {row.value("Guid").toString(), row.value("Name").toString(), text});
        if (status) {
            const auto hint = firstImportHint(row.value("Guid").toString(),
                                              row.value("FirstImportChoice").toMap());
            if (!hint.isEmpty())
                out << hint << '\n';
        }
        if (const auto warning = row.value("UnplugWarning").toString();
            status && !warning.isEmpty())
            out << "  " << warning << '\n';
        if (!verbose)
            continue;
        out << "  " << row.value("ModelName").toString() << " ("
            << row.value("ModelNumber").toString() << ")\n"
            << "  Free: " << row.value("FreeText").toString() << '/'
            << row.value("CapacityText").toString()
            << "; music: " << row.value("MusicText").toString()
            << "; video: " << row.value("VideoText").toString() << '\n'
            << "  Staging: " << row.value("StagingPath").toString() << '\n'
            << "  Plan: " << row.value("PlanSummary").toString() << '\n'
            << "  Plug action: " << row.value("PlugAction").toString() << '\n'
            << "  Backup policy: " << row.value("BackupPolicy").toString() << '\n'
            << "  " << syncEjectLinkLine(row) << '\n'
            << "  Last sync: " << row.value("LastSyncText").toString() << '\n';
        if (deviceSyncing(row, job))
            out << (row.value("CanStopSync").toBool() ? "  Sync: stoppable\n"
                                                      : "  Sync: finishing\n");
        if (const auto battery = decodeDeviceBattery(row); !battery.detail.isEmpty())
            out << "  Battery: " << battery.detail << '\n';
        for (const auto &problem : row.value("Problems").toList()) {
            const auto detail = problem.toMap();
            out << "  Problem: " << detail.value("code").toString() << " ("
                << detail.value("count").toUInt() << ") " << detail.value("detail").toString()
                << '\n';
        }
    }
}

int runCommand(const Arguments &original, ServiceConnection &service) {
    // Folder operands are paths relative to the working directory, or directory: handles.
    auto args = original;
    if (args.folderTarget)
        args.values = {libraryDirectoryTarget(args.values.first(), QDir::currentPath())};
    if (!args.browse.query.path.isEmpty())
        args.browse.query.path =
            libraryDirectoryTarget(args.browse.query.path, QDir::currentPath());
    const auto &snapshot = service.snapshot();
    const auto owner = service.owner();
    QString path;
    if (!args.device.isEmpty()) {
        const auto device = resolveDevice(snapshot.devices, args.device);
        if (device.match == DeviceMatch::Ambiguous)
            return failure("Device name is ambiguous; specify a GUID", args.device);
        if (device.match == DeviceMatch::NotFound)
            return failure("Device not found", args.device);
        path = device.path;
    }

    quint64 id = 0;
    bool returnsJob = false;
    switch (args.command) {
    case Command::DebugMemory: {
        const auto reply = await(service, service.getMemoryReport());
        if (!reply.error.isEmpty())
            return failure(reply.error, reply.message);
        QTextStream out(stdout);
        writeMemoryReport(out, reply.result.toMap());
        return 0;
    }
    case Command::Status:
    case Command::Devices: {
        QTextStream out(stdout);
        if (args.command == Command::Status) {
            out << "iPut: " << snapshot.root.value("State").toString() << '\n'
                << "Library: " << snapshot.root.value("LibrarySummary").toString() << '\n';
            if (const auto problem = snapshot.root.value("SettingsProblem").toString();
                !problem.isEmpty())
                out << problem << '\n';
        }
        const auto discovery = snapshot.root.value("DiscoveryText").toString();
        if (!discovery.isEmpty())
            out << discovery << '\n';
        printDevices(out, snapshot, args.verbose, args.command == Command::Status);
        if (args.verbose)
            out << "API version: " << snapshot.root.value("ApiVersion").toUInt() << '\n';
        if (args.command == Command::Status) {
            for (const auto &path : snapshot.root.value("Jobs").toStringList()) {
                const auto job = snapshot.jobs.value(path);
                if (job.isEmpty())
                    continue;
                if (args.verbose) {
                    out << jobProgressLine(path, job) << '\n';
                    out << "  Phase: " << job.value("Phase").toString()
                        << "; items: " << job.value("ItemsDone").toUInt() << '/'
                        << job.value("ItemsTotal").toUInt()
                        << "; bytes: " << job.value("BytesDone").toULongLong() << '/'
                        << job.value("BytesTotal").toULongLong()
                        << "; item: " << job.value("CurrentItem").toString() << '\n';
                } else if (!snapshot.devices.contains(job.value("Device").toString())) {
                    out << job.value("ProgressText").toString() << '\n';
                }
            }
        }
        return 0;
    }
    case Command::PlugAction: {
        const auto settings = await(service, service.getDeviceSettings(path));
        if (!settings.error.isEmpty())
            return failure(settings.error, settings.message);
        if (service.owner() != owner)
            return failure("The iPut service owner changed");
        const auto revision = settings.result.toMap().value("revision").toString();
        id = service.updateDeviceSettings(path, revision,
                                          IPut::Cli::plugActionPatch(args.values.first()));
        break;
    }
    case Command::Sync:
    case Command::SyncAndEject: {
        auto reply = await(service, args.command == Command::Sync ? service.sync(path)
                                                                  : service.syncAndEject(path));
        if (reply.error == iput::dbus::NeedsFirstImportChoice) {
            const auto offer = await(service, service.readFirstImportChoice(path));
            if (!offer.error.isEmpty())
                return failure(offer.error, offer.message);
            const auto decision =
                promptFirstImport(service.snapshot().devices.value(path).value("Guid").toString(),
                                  offer.result.toMap());
            if (decision.isEmpty())
                return 1;
            if (decision == u"later")
                return 0;
            if (service.owner() != owner)
                return failure("The iPut service owner changed");
            reply = await(service, decision == u"eject" ? service.eject(path)
                                                        : service.startFirstImport(path));
            if (!reply.error.isEmpty())
                return failure(reply.error, reply.message);
            return waitForJob(service, owner, reply.result.toString());
        }
        if (reply.error == iput::dbus::NeedsFirstSyncChoice) {
            auto choice = args.firstSyncChoice;
            if (choice.isEmpty()) {
                const auto offer = await(service, service.readFirstSyncChoice(path));
                if (!offer.error.isEmpty())
                    return failure(offer.error, offer.message);
                choice = promptFirstSync(reply.message, offer.result.toMap());
            }
            if (choice.isEmpty())
                return 1;
            if (service.owner() != owner)
                return failure("The iPut service owner changed");
            reply = await(service, service.chooseFirstSync(path, choice));
        }
        if (!reply.error.isEmpty())
            return failure(reply.error, reply.message);
        return waitForJob(service, owner, reply.result.toString());
    }
    case Command::Stop:
        id = service.stopSync(path);
        break;
    case Command::Eject:
        returnsJob = true;
        id = service.eject(path);
        break;
    case Command::AddLibrary:
        returnsJob = true;
        id = service.addLibraryFolder(QDir::current().absoluteFilePath(args.values.first()),
                                      args.videoKind);
        break;
    case Command::RemoveLibrary:
        id = service.removeLibraryFolder(QDir::current().absoluteFilePath(args.values.first()));
        break;
    case Command::FolderKind: {
        const auto folder = libraryFolderTarget(args.values.first(), QDir::currentPath());
        const auto reply = browse(service, {}, browseRequest(u"folders"_s));
        if (!reply.error.isEmpty())
            return failure(reply.error, reply.message);
        const auto rows = reply.result.value<BrowseResult>().rows;
        if (std::none_of(rows.cbegin(), rows.cend(),
                         [&](const Item &row) { return row.id == folder; }))
            return failure(u"Not a library folder"_s, folder);
        // The change waits for earlier Library work, such as a running scan.
        return jobExitCode(
            followJob(service, [&] { return service.addLibraryFolder(folder, args.videoKind); }));
    }
    case Command::EditLibraryItem: {
        auto fields = args.fields;
        if (fields.contains(u"coverPath"_s)) {
            fields.insert(u"coverPath"_s, QDir::current().absoluteFilePath(
                                              fields.value(u"coverPath"_s).toString()));
        }
        return jobExitCode(followJob(
            service, [&] { return service.editLibraryItem(args.values.first(), fields); }));
    }
    case Command::FixLibraryMetadata: {
        QVariantMap context;
        if (args.cleanupScope == u"view"_s) {
            context = browseArguments({BrowseTarget::Surface::Library, {}}, args.browse.query);
            context.insert(u"view"_s, args.browse.view);
        }
        return jobExitCode(followJob(service, [&] {
            return service.fixLibraryMetadata(args.cleanupScope, args.values, context);
        }));
    }
    case Command::RemoveLibraryItems:
        return jobExitCode(
            followJob(service, [&] { return service.removeLibraryItems(args.values); }));
    case Command::RestoreLibraryItems: {
        QStringList paths;
        for (const auto &value : args.values)
            paths.append(QDir::current().absoluteFilePath(value));
        return jobExitCode(followJob(service, [&] { return service.restoreLibraryItems(paths); }));
    }
    case Command::TrashLibraryItems:
        return jobExitCode(
            followJob(service, [&] { return service.trashLibraryItems(args.values); }, true));
    case Command::StageLibraryFolder:
        return jobExitCode(followJob(service, [&] { return service.stage(path, args.values); }));
    case Command::UndoLibraryTrash:
        return jobExitCode(
            followJob(service, [&] { return service.undoLibraryTrash(args.values.first()); }));
    case Command::ListLibrary:
        return printBrowse(service, {}, browseRequest(u"folders"_s));
    case Command::Browse:
        return printBrowse(service, path, args.browse, args.paths);
    case Command::Stage:
    case Command::Remove:
    case Command::Save:
        return organize(args, service, path);
    case Command::Undo:
        id = service.undoUnstage(path, args.values.first());
        break;
    case Command::Rename:
    case Command::Color:
    case Command::Accent:
    case Command::Framing:
    case Command::AudioFormat:
    case Command::LinkEject:
    case Command::AppIcon: {
        SettingsWriter writer(service, path);
        const auto &value = args.values.first();
        if (args.command == Command::AppIcon)
            return applySettings(writer, appIconPatch(value));
        const auto device = snapshot.devices.value(path);
        const auto context = settingsContext(device, path, writer);
        if (!context.valid())
            return failure(u"The iPod is not available."_s);
        if (args.command == Command::Rename) {
            RenameDraft rename;
            rename.edit(context, value);
            return applySettings(writer, rename.commit(context, device.value("Name").toString()));
        }
        if (args.command == Command::LinkEject)
            return applySettings(writer, syncEjectLinkPatch(value == u"on"));
        if (args.command == Command::AudioFormat)
            return applySettings(writer, audioFormatPatch(value));
        if (args.command == Command::Color) {
            const auto part = *appearancePart(value);
            const auto color = args.values.last();
            return applySettings(writer, color == u"default" ? resetColorPatch(part)
                                                             : colorPatch(part, color));
        }
        return applySettings(writer, args.command == Command::Accent ? accentPatch(value)
                                                                     : framingPatch(value));
    }
    case Command::Setup:
        return setupCommand(args, service, path);
    case Command::FixMetadata:
        returnsJob = true;
        id = service.cleanUp(path, args.cleanupScope, args.values);
        break;
    case Command::Edit: {
        returnsJob = true;
        auto fields = args.fields;
        if (fields.contains("coverPath"))
            fields["coverPath"] =
                QDir::current().absoluteFilePath(fields.value("coverPath").toString());
        id = service.editItem(path, args.values.first(), fields);
        break;
    }
    case Command::Playlist:
        return playlistCommand(args, service, path);
    case Command::Backup:
        returnsJob = true;
        id = service.backup(path);
        break;
    case Command::BackupPolicy:
        id = service.setBackupPolicy(path, args.values.first());
        break;
    case Command::Prepare:
        returnsJob = true;
        id = service.prepare(path);
        break;
    case Command::ListBackups: {
        const auto reply = await(service, service.listBackups(path));
        if (!reply.error.isEmpty())
            return failure(reply.error, reply.message);
        QTextStream out(stdout);
        for (const auto &line : backupLines(reply.result.toList()))
            out << line << '\n';
        return 0;
    }
    case Command::Restore:
        returnsJob = true;
        id = service.restore(path, args.values.first());
        break;
    default:
        return 2;
    }
    const auto reply = await(service, id);
    if (!reply.error.isEmpty())
        return failure(reply.error, reply.message);
    if (returnsJob)
        return waitForJob(service, owner, reply.result.toString());
    return 0;
}

} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const auto args = parseArguments(app.arguments().mid(1));
    if (args.command == Command::Invalid || args.command == Command::Help) {
        printUsage(args.command == Command::Help ? stdout : stderr);
        return args.command == Command::Help ? 0 : 2;
    }
    if (args.command == Command::Log)
        return showLog();

    ServiceConnection service;
    const auto error = waitForSnapshot(service);
    return error.isEmpty() ? runCommand(args, service) : failure(error);
}
