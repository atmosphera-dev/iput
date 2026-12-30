// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDBusObjectPath>
#include <QMap>
#include <QStringList>
#include <QVariant>
#include <optional>

namespace IPut::Client {

using DictionaryList = QList<QVariantMap>;
using ObjectProperties = QMap<QString, QVariantMap>;

struct Snapshot {
    QVariantMap root;
    ObjectProperties devices;
    // Also includes recently finished jobs, which are not in root["Jobs"].
    ObjectProperties jobs;
};

struct Item {
    QString id, kind, title, artist, album, albumArtist;
    uint trackNumber = 0, discNumber = 0;
    qulonglong durationMs = 0, sizeBytes = 0;
    uint count = 0;
    QString state;
    double progress = -1;
    QString artwork;
    bool available = true;
    QString reason;
    bool needsInfo = false, canCleanUp = false, canEdit = false;
    bool canFix = false, canRemove = false, canTrash = false, needsFix = false;
    QString needsInfoReason, cleanUpLabel, editLabel, categoryCleanUpLabel;
    QString image, previewPath, videoResolution, sizeText, subtitle;
    QString marker, markerIcon, countText, durationText;
    QString needsInfoLabel, undoToken, undoLabel;
    QString editDialogTitle, unsetTrackLabel, emptyCoverLabel, chooseCoverLabel;
    QString path, displayPath, openLabel, folderKind, kindLabel, detail;
    QStringList stageIds, memberIds;
    bool canPreview = false, video = false, showSize = false, showTrackNumber = false;
    bool add = false, remove = false, save = false, canUndo = false;
    // Folders & Files: a file's name, and a folder's counts of the files below it.
    QString fileName;
    bool root = false;
    uint musicCount = 0, videoCount = 0, playlistCount = 0, needsFixCount = 0;
    uint plays = 0;
    qint64 lastPlayed = 0, added = 0;
    QString playsText, playsDetail;

    bool operator==(const Item &) const = default;
};

struct RowMarker {
    QString text, icon;
};

struct BrowseTarget {
    enum class Surface { Library, Staging };
    Surface surface = Surface::Library;
    // May be empty for Library; required for Staging.
    QDBusObjectPath device;
};

struct BrowseQuery {
    QString parent;
    std::optional<uint> offset, limit;
    QString folder, groupKind, groupId, contentType;
    QString path; // Folders & Files: the folder to list; empty lists the library folders.
    QString sort;
    bool operator==(const BrowseQuery &) const = default;
};

struct BrowseRequest {
    QString view;
    BrowseQuery query;
};

// The selected category stays separate from the on-wire members view.
BrowseRequest browseRequest(const QString &view, const BrowseQuery &query = {});
QString browseGroupKind(const QString &view);

struct BrowseResult {
    QList<Item> rows;
    QString summary;
};

struct JobResult {
    QString state, errorCode, message;
    uint skippedCount = 0;
    QString undoToken = {};
};

struct OperationOutcome {
    QString jobPath, state, errorCode, message;
    uint skippedCount = 0;
    QString undoToken = {};
    // Captured with the operation, not looked up after its job has disappeared.
    QString jobKind, devicePath, deviceName;
    bool effectObserved = false;
};

struct DeviceBattery {
    int percent = -1;
    QString state = QStringLiteral("unknown");
    QString text, detail, icon;
};

struct DeviceLcd {
    QString artwork, icon, text;
    DeviceBattery battery{};
    QString detail = {}; // Tooltip for the LCD content
};

// Converts the wire types used in property maps to QtCore/QML-friendly values.
QVariant unpack(const QVariant &value);
void mergeProperties(QVariantMap &snapshot, const QVariantMap &changed,
                     const QStringList &invalidated);
QList<Item> decodeItems(const QVariantList &rows);
RowMarker presentRowMarker(const Item &row, bool syncing);
BrowseResult decodeBrowseResult(const DictionaryList &rows, const QString &summary);
QVariantMap browseArguments(const BrowseTarget &target, const BrowseQuery &query);
DeviceBattery decodeDeviceBattery(const QVariantMap &properties);
DeviceLcd deviceLcd(const QVariantMap &properties, const QVariantMap &activeJob);
// The LCD for an idle device: charge, charging without a charge, or no battery reading.
DeviceLcd batteryLcd(const DeviceBattery &battery);
// The LCD state is `backup` while a backup job runs on an attached iPod.
bool deviceBackingUp(const QVariantMap &device, const QVariantMap &activeJob);
// The daemon's first-sync choice with its dialog text; empty when no choice is offered.
QVariantMap firstSyncDialog(const QVariantMap &device);
// Sync was answered with the first-sync choice rather than a failure.
bool offersFirstSyncChoice(const OperationOutcome &outcome);
bool offersFirstImportChoice(const OperationOutcome &outcome);
// An offer is shown once per attachment/setup completion, or after explicit Sync.
class FirstImportPrompt {
public:
    void observe(const QVariantMap &device);
    void request();
    void dismiss();
    bool open() const { return m_available && m_requested; }

private:
    bool m_available = false, m_requested = false, m_seenOffer = false;
};
QString restoreHint(const QVariantMap &device);
// The device setting that shows Sync and Eject as one Sync + Eject action.
bool syncEjectLinked(const QVariantMap &device);
// The daemon admits SyncAndEject exactly when it admits Sync.
bool canSyncAndEject(const QVariantMap &device);
bool deviceSyncing(const QVariantMap &device, const QVariantMap &activeJob);
QString problemDisplayReason(const QVariantMap &row);
QVariantMap libraryQuery(QVariantMap query);
QStringList sortedDevicePaths(const ObjectProperties &devices);
bool isTerminalJobState(const QString &state);
JobResult jobResultFromProperties(const QVariantMap &properties);
bool isMissingJobReply(const QString &errorName, bool emptyProperties);
JobResult unknownJobResult();
OperationOutcome jobOutcome(const QString &path, const JobResult &result);
OperationOutcome intentOutcome(const QString &errorName, const QString &message, bool sent);
bool operationEffectObserved(const QString &kind, const QVariantMap &device);
bool recoveryReplyMatches(const QString &sender, const QString &requestedOwner,
                          const QString &currentOwner, quint64 requestedGeneration,
                          quint64 currentGeneration);

} // namespace IPut::Client

Q_DECLARE_METATYPE(IPut::Client::BrowseResult)
Q_DECLARE_METATYPE(IPut::Client::OperationOutcome)
