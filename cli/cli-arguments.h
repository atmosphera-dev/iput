// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "client-types.h"
#include "setup.h"

#include <functional>

class QTextStream;

namespace IPut::Cli {

enum class Command {
    Invalid,
    Help,
    Status,
    Devices,
    Log,
    DebugMemory,
    Sync,
    SyncAndEject,
    Stop,
    Eject,
    PlugAction,
    LinkEject,
    AddLibrary,
    RemoveLibrary,
    FolderKind,
    EditLibraryItem,
    FixLibraryMetadata,
    RemoveLibraryItems,
    RestoreLibraryItems,
    TrashLibraryItems,
    StageLibraryFolder,
    UndoLibraryTrash,
    Stage,
    FixMetadata,
    Edit,
    Playlist,
    Backup,
    BackupPolicy,
    Prepare,
    ListBackups,
    Restore,
    ListLibrary,
    Browse,
    Remove,
    Undo,
    Save,
    Rename,
    Color,
    Accent,
    Framing,
    AudioFormat,
    AppIcon,
    Setup
};

struct Arguments {
    Command command = Command::Invalid;
    QString device;
    QStringList values;
    bool verbose = false;
    QString videoKind = {};
    QString cleanupScope = {};
    QVariantMap fields = {};
    std::optional<Client::SetupDraft::Action> setupAction = {};
    int setupStep = -1;
    Client::BrowseRequest browse = {};
    bool paths = false;
    QString firstSyncChoice = {};
    // values.first() names a folder (a path or a directory: handle) for a Library folder action.
    bool folderTarget = false;
};

enum class DeviceMatch { Found, NotFound, Ambiguous };

struct ResolvedDevice {
    DeviceMatch match;
    QString path;
};

Arguments parseArguments(const QStringList &args);
Arguments playlistArguments(const QStringList &values);
bool editPlaylist(const QStringList &operands, const QStringList &tracks, QString &name,
                  QStringList &entries, QString &error);
// A Library folder named by its path (relative to `directory`) or by its `folder:` handle.
QString libraryFolderTarget(const QString &operand, const QString &directory);
// A folder named by its path (relative to `directory`), its `directory:` handle from the
// Folders & Files view, or a `folder:` handle.
QString libraryDirectoryTarget(const QString &operand, const QString &directory);
void writeMemoryReport(QTextStream &out, const QVariantMap &report);
ResolvedDevice resolveDevice(const Client::ObjectProperties &devices, const QString &selector);
QString plugActionPatch(const QString &action);
QString syncEjectLinkLine(const QVariantMap &device);
QString jobProgressLine(const QString &path, const QVariantMap &properties);
QString jobCompletionLine(const QString &path, const Client::JobResult &result);
int jobExitCode(const Client::JobResult &result);
bool stageBatchCanContinue(const Client::JobResult &result);
int mixedStageExitCode(const Client::JobResult &items, const Client::JobResult &paths);
QString jobErrorLine(const QString &path, const Client::JobResult &result);
QStringList backupLines(const QVariantList &rows);
QStringList firstSyncPromptLines(const QString &title, const QVariantMap &choice);
QString firstImportHint(const QString &guid, const QVariantMap &choice);
QString firstImportAnswer(const QString &answer);

struct IntentReply {
    QVariant result;
    QString error, message;
};
IntentReply retryBrowse(const std::function<IntentReply()> &read,
                        const std::function<bool()> &waitForChange);
int writeBrowseReply(const IntentReply &reply, const QString &view, QTextStream &out,
                     QTextStream &err, bool paths = false);

} // namespace IPut::Cli
