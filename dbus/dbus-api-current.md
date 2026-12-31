<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# iPut D-Bus API v1: current surface

This reference includes addenda 1-12. The session bus service is
`io.github.alexindigo.IPut.Service`, distinct from the GUI's `io.github.alexindigo.IPut`.
Its root is `/io/github/alexindigo/IPut/Service`; Device objects are below `devices/<GUID>` (16
uppercase hexadecimal digits), Job objects below `jobs/<n>` (monotonic within
one owner). `/` is the sentinel for an absent object. Bind intents and watched
jobs to the service's unique owner, not just the well-known name or object path.
Signatures below concatenate arguments in wire order; `-` means no arguments.
All properties are read-only. `org.freedesktop.DBus.Properties.PropertiesChanged`
(`sa{sv}as`) contains changed values; bursts are coalesced. Standard Qt D-Bus
Properties, Introspectable and Peer interfaces are not iPut extensions.

## io.github.alexindigo.IPut.Service

| Member | Name | In/type | Out | Meaning |
|---|---|---|---|---|
| Property | `ApiVersion` | `u` | - | 1 |
| Property | `SortOrders` | `as` | - | Orders accepted by the `sort` query key; missing on older services |
| Property | `State` | `s` | - | `idle`, `busy` (at least one nonterminal job) |
| Property | `DiscoveryState` | `s` | - | `ok`, `udisks-unavailable` |
| Property | `DiscoveryText` | `s` | - | Daemon display text; empty when discovery is available |
| Property | `LibrarySummary` | `s` | - | Configured folder count as display text |
| Property | `LibraryProblems` | `aa{sv}` | - | Latest per-item library scan problems; `job` (`s`) is the scan job that skipped the row, when this daemon process ran it |
| Property | `SettingsProblem` | `s` | - | App settings recovery diagnostic; empty when there is none |
| Property | `SettingsRevision` | `s` | - | Opaque app settings revision |
| Property | `AppIconStyle` | `s` | - | Effective app icon set (`plastic`, `neon`, `drawing`) |
| Property | `Devices` | `ao` | - | All known devices, including disconnected devices |
| Property | `Jobs` | `ao` | - | Queued and running jobs only |
| Method | `GetSettings` | `-` | `ss` | settings JSON, revision |
| Method | `GetMemoryReport` | `-` | `a{sv}` | Linux memory snapshot used by `iput debug memory` |
| Method | `UpdateSettings` | `ss` | `s` | expected revision, RFC 7386 object merge patch JSON -> new revision |
| Method | `AddLibraryFolder` | `ss` | `o` | absolute path, `music`, `music-videos` or `all` (`movies` accepted for legacy use) -> scan job |
| Method | `RemoveLibraryFolder` | `s` | `-` | absolute path; removes index entries, not source files |
| Method | `ListLibrary` | `sa{sv}` | `aa{sv}` | view, query -> rows |
| Method | `BrowseLibrary` | `sa{sv}` | `aa{sv}s` | view, query -> rows, daemon summary of returned rows |
| Method | `RescanLibrary` | `-` | `o` | scan job |
| Method | `RemoveLibraryItems` | `as` | `o` | Track IDs, indexed playlist paths or folder paths -> remove-library-items job; hide without deleting |
| Method | `RestoreLibraryItems` | `as` | `o` | Absolute paths -> restore-library-items job; restore excluded matching files |
| Method | `TrashLibraryItems` | `as` | `o` | Track IDs or folder paths -> trash-library-items job; `UndoToken` covers successfully moved files and folders |
| Method | `TrashLibraryItemChecked` | `ss` | `o` | Indexed track ID and exact confirmed path, or a folder path twice -> trash-library-items job. Rejects stale ID/path pairs; otherwise uses the same checked move and undo journal. |
| Method | `UndoLibraryTrash` | `s` | `o` | Persistent undo token -> undo-library-trash job; never overwrites |
| Method | `EditLibraryItem` | `sa{sv}` | `o` | Track ID and patch -> edit-library-item job |
| Method | `FixLibraryMetadata` | `sasa{sv}` | `o` | `items` with track, group or folder IDs, `view` with Browse context, or `all` -> fix-library-metadata job |
| Method | `GetLibraryFixCounts` | `a{sv}` | `a{sv}` | Browse context -> `view` and `all` unsigned counts |
| Signal | `SettingsChanged` | `s` | - | new settings revision |
| Signal | `LibraryChanged` | `-` | - | Invalidate both neutral and target-specific library views |
| Signal | `DeviceAdded` | `o` | - | device path |
| Signal | `DeviceRemoved` | `o` | - | device path |
| Signal | `JobAdded` | `o` | - | job path |

Library work (scan, rescan, adding, removing or changing a folder, an
`UpdateSettings` patch that changes `libraryFolders`, and the library item
jobs) runs one task at a time in request order and is never refused as busy.
Each method returns its job at once, in state `queued` until its turn;
`RemoveLibraryFolder` and a folder-changing `UpdateSettings` reply when they
have run. `UpdateSettings` checks the expected revision when it is called. A rescan
requested while one is queued returns that queued job. Repeated
`AddLibraryFolder` calls for the same folder while one is queued return that
job and apply the last kind. Changing a folder's kind while that folder's own
scan runs cancels the scan (its job ends `cancelled`) and scans again with
the new kind.

`GetMemoryReport` returns `memory.current`, `memory.peak`, `file`, `anon`, and
`shmem` from the daemon's cgroup v2 directory, and `RssAnon` from the daemon's
`/proc/self/status`. All sizes are bytes (`t`). The `children` key (`aa{sv}`)
lists the daemon's descendants by `pid` (`x`), with `name` (`s`) and `VmRSS`
(`t`, total resident bytes). Unavailable values are omitted, not zeroed; a
process that exits during sampling may not appear. Values are not sampled
atomically. `shmem` is included in `file`; don't add them together.

App settings JSON includes `appIconStyle`. Omission (or deletion via a `null`
merge-patch value) resolves to `plastic`; other values are rejected. The app
combines this setting with the desktop color scheme; the scheme is not stored in
the daemon's settings.

`artistAliases` is a JSON object mapping raw artist names to canonical names,
matched case-insensitively after removing transport characters. The default
is an empty object. Successful edits can remember a new alias in this object.

App settings `librarySort` and `deviceSort` remember `name` (default), `added`,
`last-played` or `most-played`. Other values are rejected.

Library folder settings use `path` and `kind`. `music` indexes MP3, supported
AAC-LC M4A audio and FLAC, `music-videos` indexes music videos, and `all` indexes both.
FLAC songs are converted when added to staging, never changed in the Library.
The per-device `audioFormat` setting is `aac` (default) or `mp3`; it applies to
subsequent additions, not copies already staged or synced.
All three retain local playlists.
Old `videoKind` settings retain their original meaning: `music-videos` maps to
`all`, and `movies` still indexes music and classifies video as movies. Add returns
after saving the folder and invalidating folder views; it need not wait for
indexed media. The folder can show `Scanning...` while its job is running.

Library metadata view context adds `view` to the normal Browse query. Fix uses
the full Browse scope, not paging, and deduplicates track IDs. Edit accepts
`title`, `album`, `coverPath` (s), `artist`, `albumArtist` (as), `trackNumber`,
and `discNumber` (u). Omitted fields are preserved. Library rows expose
`canEdit`, `canFix`, `canRemove`, `canTrash`, and `needsFix` (b).

`needsFix` means a writable, supported file has a concrete metadata or artwork
patch that Fix can apply. Missing embedded artwork sets `needsInfo` and the
`needsInfoLabel` "Missing cover", even if a fallback thumbnail is displayed.
Fix embeds the resolver's sidecar, or a cached/extracted video frame, through
the preserving MP4 `covr` / ID3 `APIC` writer. Songs never request frames: a
song with no sidecar is not counted for missing-cover alone. View/all Fix
counts and execution use this same patch assessment. Background frame work
can turn a placeholder into an available artwork patch through LibraryChanged.

## io.github.alexindigo.IPut.Device

| Member | Name | In/type | Out | Meaning |
|---|---|---|---|---|
| Property | `Guid` | `s` | - | FireWire GUID |
| Property | `Name` | `s` | - | Display name |
| Property | `IpodName` | `s` | - | Last known master playlist name on the iPod; empty when unknown, retained while disconnected |
| Property | `CanRenameIpod` | `b` | - | Same readiness as Sync, but false while any device work runs |
| Property | `ClockState` | `s` | - | `unknown`, `matches`, `different`, or `set`; unknown evidence retains the last reading, including across sync and service restart. Restore clears that reading until the evidence changes. Last known when disconnected. Missing on older services. |
| Property | `ClockText` | `s` | - | Comparison with this computer's time, or an offer to set an unknown clock |
| Property | `ClockSeenText` | `s` | - | `Last seen:` then a newline and the evidence date/time, or the last successful click time alone; empty for unknown |
| Property | `CanSetClock` | `b` | - | Same readiness as rename, false while any work runs |
| Method | `SetClock` | `-` | `o` | Explicit set-clock job through the installed, identity-checking root helper and polkit. No automatic clock changes. Refused rather than queued. |
| Method | `RenameIpod` | `s` | `o` | Trimmed, nonblank name without NUL -> rename-ipod job. Explicitly changes only the master playlist name, never the staging plan or LastSync. Uses the sync backup policy and publication rollback. Missing on older services. |
| Property | `NeedsSetup` | `b` | - | Device onboarding has not been completed |
| Property | `SetupStep` | `u` | - | Persisted zero-based onboarding step (0 through 2) |
| Property | `SetupBlockedReason` | `s` | - | Why Finish is temporarily blocked; empty when available. Missing on older daemons means empty. |
| Property | `FirstImportChoice` | `a{sv}` | - | Pending first-import offer; empty during setup or when no consent is needed |
| Method | `StartFirstImport` | `-` | `o` | Persist consent and start Prepare, followed by connect backup; never sync or eject |
| Property | `SuggestedName` | `s` | - | Custom name, or `My iPod` for an empty or generated name |
| Property | `ModelNumber` | `s` | - | e.g. `MC297` |
| Property | `ModelName` | `s` | - | Model display name |
| Property | `Serial` | `s` | - | Hardware serial |
| Property | `State` | `s` | - | `disconnected`, `connected`, `first-connect`, `new`, `database-missing`, `database-unreadable`, `ready`, `backup`, `syncing`, `ejecting`, `safe-to-unplug`, `problem` |
| Property | `CanSync` | `b` | - | Daemon permits Sync; false until setup is complete |
| Property | `CanStopSync` | `b` | - | A running Sync or SyncAndEject can still be cancelled before publication |
| Property | `RecoveryAction` | `s` | - | Empty, `retry-prepare` (call Prepare), or `restore` (choose a backup and call Restore) |
| Property | `NeedsInfoCount` | `u` | - | Staged media with missing or suspicious information |
| Property | `FixAllLabel` | `s` | - | `Fix All Metadata` with a parenthesized nonzero device-wide count |
| Property | `CanCleanUp` | `b` | - | At least one media item in staging |
| Property | `CanEject` | `b` | - | Daemon permits Eject |
| Property | `CanBackup` | `b` | - | Daemon permits a manual backup; false during a backup or sync |
| Property | `BackupPolicy` | `s` | - | `off`, `connect` (default) or `sync` |
| Property | `StatusText` | `s` | - | Display status including active sync, preparation, backup or staging scan progress |
| Property | `ShortStatusText` | `s` | - | Compact display status, including active background work |
| Property | `UnplugWarning` | `s` | - | Unplug warning, empty if not needed; never part of `StatusText`; only work on a mounted iPod shows it |
| Property | `BatteryPercent` | `i` | - | Charge from 0 to 100, or -1 when unknown or disconnected |
| Property | `BatteryState` | `s` | - | `unknown`, `charging`, `charged`, `discharging`; reported even when the charge is unknown |
| Property | `BatteryText` | `s` | - | Compact display text, e.g. `82%`; empty if charge is unknown |
| Property | `BatteryDetail` | `s` | - | Detail, e.g. `Charging (82%)`, `Charged (100%)`, or `Battery 82%`; `Charging` if charging with unknown charge; otherwise empty if charge is unknown |
| Property | `BatteryIcon` | `s` | - | Tabler icon stem: `battery-charging`, `battery-4` (80+), `battery-3` (55+), `battery-2` (30+), `battery-1` (10+), `battery` (below 10); `battery-charging` if charging with unknown charge; otherwise empty if charge is unknown |
| Property | `PlanSummary` | `s` | - | Short status while syncing; otherwise planned and live changes, including pending track and playlist removals even while disconnected |
| Property | `ConversionProgress` | `d` | - | Batch fraction 0..1, -1 when inactive or unknown |
| Property | `UndoText` | `s` | - | Display text for the latest Trash operation, otherwise empty |
| Property | `UndoToken` | `s` | - | Latest unexpired Trash token, otherwise empty |
| Property | `CapacityText` | `s` | - | Formatted capacity |
| Property | `StorageHeadline` | `s` | - | Formatted free space and capacity; empty if capacity is unknown |
| Property | `FreeText` | `s` | - | Formatted free space |
| Property | `MusicText` | `s` | - | Formatted music size |
| Property | `VideoText` | `s` | - | Formatted video size |
| Property | `AccentColor` | `s` | - | Selected body or wheel color |
| Property | `SecondaryAccentColor` | `s` | - | Wheel color when the accent is the body, otherwise body color |
| Property | `LightAccentText` | `b` | - | Use light rather than dark text on AccentColor |
| Property | `AddText` | `s` | - | Formatted Add action for the device |
| Property | `CapacityBytes` | `t` | - | Last known capacity |
| Property | `FreeBytes` | `t` | - | Last known free space |
| Property | `TrackCount` | `u` | - | Last known number of iPod database tracks |
| Property | `MusicCount` | `u` | - | Last known number of music tracks |
| Property | `VideoCount` | `u` | - | Last known number of music videos |
| Property | `MusicBytes` | `t` | - | Last known music size |
| Property | `VideoBytes` | `t` | - | Last known music video size |
| Property | `BodyColor` | `s` | - | `#RRGGBB` |
| Property | `WheelColor` | `s` | - | `#RRGGBB` |
| Property | `Accent` | `s` | - | `body`, `wheel` |
| Property | `AppearanceLabels` | `a{sv}` | - | Display labels (`s`) for `body`, `wheel`, `accent`, and palette `credit` |
| Property | `PlugAction` | `s` | - | `nothing`, `open`, `sync-eject` |
| Property | `VideoFraming` | `s` | - | `fill`, `whole` |
| Property | `AudioFormat` | `s` | - | `aac` (default), `mp3` |
| Property | `SyncEjectLinked` | `b` | - | Device setting `linkSyncEject`: Sync and Eject are offered as one Sync + Eject action |
| Property | `StagingPath` | `s` | - | Absolute staging folder path, or empty before initialization |
| Property | `PendingAdds` | `u` | - | Planned track adds |
| Property | `PendingUpdates` | `u` | - | Planned track updates |
| Property | `PendingRemoves` | `u` | - | Planned track removes |
| Property | `Problems` | `aa{sv}` | - | Problem dictionaries described below |
| Property | `LastSync` | `x` | - | Unix seconds, 0 means never |
| Property | `LastSyncText` | `s` | - | Daemon-formatted local time or `never` |
| Property | `HasInitialBackup` | `b` | - | Full hash verification for this attachment; failed Sync size/existence gate clears it |
| Property | `FirstSyncChoice` | `a{sv}` | - | Empty unless Sync has requested a choice; map detailed below |
| Property | `SettingsRevision` | `s` | - | Opaque device settings revision |
| Property | `ActiveJob` | `o` | - | Running device job or `/` |
| Method | `ListStaging` | `sa{sv}` | `aa{sv}` | view, query -> cached rows |
| Method | `BrowseStaging` | `sa{sv}` | `aa{sv}s` | view, query -> cached rows, daemon summary of returned rows |
| Method | `CleanUp` | `sas` | `o` | scope, ids -> Fix Metadata job (`cleanup` kind) |
| Method | `EditItem` | `sa{sv}` | `o` | stagingId, fields -> edit job |
| Method | `GetPlaylist` | `s` | `a{sv}` | staged playlist id -> full editable document |
| Method | `SavePlaylist` | `sssas` | `o` | id, revision, name, ordered entries -> staging edit job |
| Method | `Stage` | `as` | `o` | library IDs (media, playlists or folders) -> stage job; use a library group's `stageIds` |
| Method | `StagePaths` | `as` | `o` | absolute indexed media paths -> stage job |
| Method | `Unstage` | `as` | `o` | staging-relative paths -> Trash job; read its UndoToken |
| Method | `UndoUnstage` | `s` | `-` | undo token |
| Method | `SaveToLibrary` | `ass` | `o` | staging-relative media paths, absolute library folder -> save job; reattach verified originals without copying |
| Method | `Sync` | `-` | `o` | sync job; `NeedsFirstSyncChoice` when an unbacked device needs a choice |
| Method | `SyncAndEject` | `-` | `o` | one `sync` job covering sync and eject; admitted like `Sync`; eject runs only if sync succeeds and the job reports any eject failure |
| Method | `StopSync` | `-` | `-` | requests cancellation of the running sync before publication; `Busy` with `No sync can be stopped now` otherwise |
| Method | `ChooseFirstSync` | `s` | `o` | `backup-first` or `sync-now` -> queued sync job |
| Method | `SetBackupPolicy` | `s` | `-` | Updates `backupPolicy`; unsupported values return `InvalidArgument` |
| Method | `Eject` | `-` | `o` | returns an eject job; cancels other device work, including backups and queued syncs, and clears a pending first-sync choice, then ejects once that work settles; `Busy` during a sync or another eject |
| Method | `Backup` | `-` | `o` | Starts a full backup now, independently of automatic policy |
| Method | `Prepare` | `-` | `o` | Retry preparation without starting Sync; resume on a mounted, identity-verified iPod, or run full preparation on an attached iPod in `problem` without verified mounted identity |
| Method | `ListBackups` | `-` | `aa{sv}` | backup dictionaries described below |
| Method | `Restore` | `s` | `o` | backup ID -> restore job |
| Method | `GetSettings` | `-` | `ss` | settings JSON, revision |
| Method | `UpdateSettings` | `ss` | `s` | expected revision, RFC 7386 object merge patch JSON -> new revision |
| Method | `Forget` | `-` | `-` | remove from inventory without removing staging or backups |
| Signal | `StagingChanged` | `-` | - | Invalidate staging views |

UDisks2 unavailability blocks new mounted-device work; offline staging does
not need UDisks2. `safe-to-unplug` is only published after eject completes.
Battery readings come only from a power supply associated with this USB device.
They are read on attachment and every 60 seconds while attached, not cached
across attachments. A valid percentage may be available without a known state.
ListStaging and BrowseStaging do not wait for preparation or staging scans.
The first reply can be empty; fetch again after `StagingChanged`.
Stage, StagePaths, Unstage and SaveToLibrary received during Sync queue in
request order, behind any resulting eject. A cancelled queued job makes no
staging changes. Undo tokens expire when Sync commits the last-sync record.

Device settings JSON includes `setupCompleted` (boolean, false for new devices)
and `setupStep` (integer, clamped to 0 through 2). Older settings without
`setupCompleted` are migrated as complete if the device has a custom name or
its last initial import recorded a verified backup. Finish setup with
`UpdateSettings`; the plug-in action applies on the next attachment.
Completing setup on a new, empty iPod initializes its database before saving this flag.
An iPod with media but no database, or an unreadable database, cannot be initialized by setup.
`linkSyncEject` (boolean, default false) is published as `SyncEjectLinked`;
other value types are rejected. It only changes how clients offer Sync and
Eject; `SyncAndEject` is available whether or not it is set.

`backupPolicy` is a per-device setting. `off` disables automatic full backups
and first-sync offers. `connect` starts a cancellable background backup after
preparation; Eject cancels that backup. `sync` starts each sync with a backup.
A running backup reports the normal backup job phases, with device `State`
set to `backup` for display.

`FirstImportChoice` contains `tracks` and `bytes` (`t`), `importSeconds` and
`backupSeconds` (`u`), and `title`, `summary`, `backup`, `detail`, `startLabel`,
`laterLabel`, `ejectLabel` (`s`). The backup text is empty and backup seconds
are zero unless Backup is On connect. `Sync` returns `NeedsFirstImportChoice`
while this offer is pending. `Prepare` explicitly accepts the offer, like
`StartFirstImport`. Later is client-local; nothing runs and reconnect or Sync
offers again. Consent is durable before any track read, so interrupted imports
resume without asking. An existing staging folder on a setup-completed iPod
counts as prior consent when upgrading.

`NeedsFirstSyncChoice` supplies the prompt title as its error message. Read
`FirstSyncChoice` for `backupBytes` (`t`), `backupSeconds` (`u`), `syncBytes`
(`t`), `syncSeconds` (`u`), `removesOrReplaces` (`u`), `backupText` (`s`),
`syncText` (`s`) and `warningText` (`s`, empty if no tracks are affected).
Call `ChooseFirstSync` from the same connection that requested Sync.
`backup-first` completes a verified full backup before the sync;
`sync-now` cancels a running backup, syncs first and backs up the resulting
device state. A choice is remembered until a verified backup exists.

## io.github.alexindigo.IPut.Job

| Member | Name | In/type | Out | Meaning |
|---|---|---|---|---|
| Property | `Kind` | `s` | - | `setup`, `scan`, `stage`, `unstage`, `sync`, `eject`, `backup`, `restore`, `save-to-library`, `cleanup`, `edit` |
| Property | `Device` | `o` | - | device path or `/` |
| Property | `State` | `s` | - | `queued`, `running`, `done`, `failed`, `cancelled` |
| Property | `ErrorCode` | `s` | - | Unqualified result code, empty on success |
| Property | `Message` | `s` | - | Result detail, if any |
| Property | `SkippedCount` | `u` | - | Number of item skips, set on completion |
| Property | `UndoToken` | `s` | - | Successful Unstage token; otherwise empty |
| Property | `Progress` | `d` | - | 0..1; -1 means unknown |
| Property | `ProgressText` | `s` | - | Readable state and progress, including the current background phase |
| Property | `Phase` | `s` | - | Diagnostic background phase name, or empty when none is active |
| Property | `CurrentItem` | `s` | - | Current item title, when available |
| Property | `ItemsDone` | `u` | - | Items completed |
| Property | `ItemsTotal` | `u` | - | Total items; 0 when unknown |
| Property | `BytesDone` | `t` | - | Bytes completed when available |
| Property | `BytesTotal` | `t` | - | Total bytes; 0 when unknown |
| Method | `Cancel` | `-` | `-` | Request cancellation; stops only at safe boundaries |
| Method | `AcknowledgeResult` | `-` | `-` | Client has consumed a terminal result; extends its read window once. Ignored while running. |
| Signal | `Finished` | `sss` | - | terminal state, unqualified error code, message |

Jobs belong to the service, independently of the device object's lifetime.
Terminal jobs remain exported for a 10-minute read window starting at terminal
publication, even without a watching client. The first terminal
`AcknowledgeResult` resets that same retirement deadline to another 10 minutes;
later acknowledgements cannot extend it again. Unattended jobs and jobs read by
older or vanished clients therefore expire too. A retained job does not keep
the daemon alive. If its owner or job
object disappears before the terminal result is observed, the result is unknown.
Clients re-read the device through the current unique owner before presenting
that uncertainty, without activating a replacement daemon. Only a fresh reply
from that owner and connection generation can confirm an observed effect. That
effect is silent; otherwise the notice names the operation and device.
Setup of a new iPod publishes a `setup` job; `UpdateSettings` still replies
with the saved revision when initialization has completed.

Device preparation is a `backup` job; staging refreshes are device `scan`
jobs. During preparation and backup, progress counts describe the current
phase (mount, read source, copy, verify or scan), and can reset between phases.
Library scans are root-level `scan` jobs (`Device` is `/`). Their item counters
refer to candidates in the current folder and can reset at the next folder.

## org.freedesktop.DBus.ObjectManager

At the root. Manages Device and Job objects (not the root itself); retained
terminal jobs remain in this inventory until retired. ObjectManager is the
standard interface and its source XML is not installed; the three iPut XML
interfaces are installed for consumers.

| Member | Name | In/type | Out | Meaning |
|---|---|---|---|---|
| Method | `GetManagedObjects` | `-` | `a{oa{sa{sv}}}` | object path -> interface -> properties |
| Signal | `InterfacesAdded` | `oa{sa{sv}}` | - | object path, interfaces with properties |
| Signal | `InterfacesRemoved` | `oas` | - | object path, removed interfaces |

## View queries and item dictionaries

Views: `playlists`, `artists`, `albums`, `songs`, `music-videos`; library also
supports `folders` and `files`. Query keys: `parent` (`s`, a playlist, artist, album or
library folder ID), `offset` (`u`), `limit` (`u`), and, in the library only,
`device` (`o` Device path or `s` GUID). Unknown query keys and malformed
targets are invalid. A syntactically valid but unknown device returns
`NotFound`. Only BrowseLibrary and BrowseStaging accept `members`; it requires
a selector and returns media rows without a media-kind filter unless
`contentType` is supplied. Legacy `parent` filtering on Browse and List is
unchanged when `contentType` is absent, including playlist order
and duplicate occurrences.

`sort` (`s`) is accepted by ListLibrary, BrowseLibrary, ListStaging and
BrowseStaging in `songs`, `music-videos`, `artists`, `albums`, and Library
`files`. Values are `name`, `added`, `last-played`, `most-played`, also exposed
as `SortOrders`. It is rejected in Playlists, the `folders` view and opened
groups (`members`, typed group selectors or a nonempty `parent`). Without
`sort`, every view keeps its previous order, including the CLI.

`name` uses natural, case-insensitive title order, except Albums retain their
artist order and files use their displayed file names (folders use their titles).
Other orders put highest counts or newest dates first, with ties and missing
values by the same displayed name; missing values come last. Only staging's
`added` order puts songs without a recorded iPod identity first. Updating,
copying or converting a recorded song does not move it ahead of new songs.
Folders always precede files. Sorting happens before `offset` and `limit`.

Browse accepts these additional selectors, with no change to the D-Bus signature:

| Selector | Where | Meaning |
|---|---|---|
| `folder` (`s`) | BrowseLibrary, except `folders` | Exact indexed folder ID, not a path prefix. With `members` alone it selects mixed media. |
| `groupKind` and `groupId` (both `s`) | `members` on either Browse method | `album`, `artist` or `playlist`, and its exact ID. With a folder, only members in that folder are returned. |
| `contentType` (`s`) | BrowseLibrary, except `folders` | `music` selects `song`; `music-videos` selects `music-video`. Filters tracks before building the view or resolving group members. With `members` it can be the sole selector, returning all matching tracks, or it can be combined with a folder and typed group. |

The new keys require nonempty strings; group keys must occur as a pair. Folder
and group selectors cannot be combined with `parent`. None of these selectors
can be used on List methods. Unknown valid IDs
return an empty result. Folder-scoped playlist lists contain only playlists
whose own indexed folder is the scope. A typed playlist group from another
folder returns an empty result, even if it references tracks in the scope.
Counts and members reflect only the intersection with the scoped tracks, in
authored order and including repeats. If a scoped playlist omits indexed
members outside the folder, it does not offer whole-playlist Add. Album and
artist aggregates include only scoped tracks. Paging happens after selection;
Browse's second reply value is the summary of the actual page (empty for an
empty page).

With `contentType`, playlists without matching tracks are omitted and playlist
counts, duration and size include only matching tracks. A filtered playlist
that omits indexed members does not offer whole-playlist Add.

All rows have `id` (`s`) and `kind` (`s`). Library track IDs are derived from
absolute path and content hash; library playlist and folder IDs are absolute
paths. Staging track and playlist IDs are relative paths. Artist IDs are names;
album IDs encode album artist and album as a compact JSON array.

Every list row includes `plays` (`u`), `lastPlayed` and `added` (`x`, Unix
seconds, 0 for unknown), `playsText` and `playsDetail` (`s`). Library plays
sum all iPods; staging plays and added dates are for that iPod. Library added
dates are when the file joined the Library. Groups and folders sum plays and
take the newest last-played and added dates of their songs.
`playsText` is `1 play`, `42 plays`, or empty for none. `playsDetail` is the
last-played day, or the added day prefixed with `Added` for `sort=added`.
English local dates are `Today`, `Yesterday`, `Dec 20`, or `Dec 20, 2025`
outside the current year; added dates outside the current year use month and
year, such as `Added Sep 2025`. Added relative dates are `Added today` and
`Added yesterday`. Future dates count as today. Dates are formatted when read.
An immutable in-memory history snapshot is loaded in a worker on startup and
after saved observations (including failed or cancelled jobs). A failed reload
keeps the last snapshot. Successful reloads invalidate Library and every iPod's
staging views because Library keys are shared; reading a list never reloads
play history.

| View | `kind` | Additional source keys (type) |
|---|---|---|
| songs | `song` | `title`, `artist`, `album`, `albumArtist`, `artwork` (s); `trackNumber`, `discNumber` (u); `durationMs`, `sizeBytes` (t); `available` (b) in library, `reason` (s) in library or for incompatible staging media; `itemsDone`, `itemsTotal` (u) during transfer/conversion when known |
| music-videos | `music-video` | Same as songs |
| members | `song`, `music-video` | The same track keys; mixed media in the selected group's order |
| artists | `artist` | `title` (s), `count` (u), `durationMs`, `sizeBytes` (t), `memberIds` (as); `available` (b) and when available `stageIds` (as) in library |
| albums | `album` | Same as artists, plus `albumArtist` (s) |
| playlists | `playlist` | `title` (s), `count` (u), `durationMs`, `sizeBytes` (t), `memberIds` (as); `available` (b) in library; `pendingAdds`, `skippedCount` (u) in staging |
| folders | `folder` | `title`, `path`, `displayPath`, `openLabel`, `folderKind`, `kindLabel`, `videoKind` (legacy video classification), `reason`, `detail` (s), `available` (b), `count` (u) |

Library songs, music videos and playlists include the indexed absolute `path`
and human-readable `displayPath` (s) even when preview is unavailable. They
also publish `sourceStatus` (s): `available`
for readable regular files, `missing` for confirmed absence under an online root,
`offline` for an inaccessible root or volume, or `unreadable` when access or scan
evidence is uncertain. Unverified rows still report source status but are not actionable.

Rows also publish `state`, `marker`, `markerIcon`, `durationText`, `countText`,
`sizeText`, `subtitle`, `image` (s); `progress` (d, -1 when unknown);
`video`, `add`, `save`, `remove`, `showSize` (b). `showSize` is true when a
size is available and the row is in Library or has no state marker.
`image` is a file URL or empty; `artwork`
is a filesystem path or empty. `canPreview` (b) is true for available local
songs and music videos with a `previewPath` (s), an absolute file path, not a
URL. The path is empty for non-media, offline, missing and pending-removal
rows, and is never a path on a mounted iPod. `videoResolution` (s) contains the
known coded video dimensions (e.g. `1920x1080`), or is empty.
Folder `state` is `incomplete` after a partial walk or empty otherwise. An
incomplete folder is reachable and publishes its `issueCount` (`u`). Targeted library rows
can carry `deviceName` (s); their on-device marker reads `On iPod`. Folder
`displayPath` uses `~` for the home directory; use `path` for filesystem actions.
Addable leaf library rows carry `stageIds` (as).
Use `memberIds` as the argument to `RemoveLibraryItems` for library groups and
to `Unstage` for staging groups. Albums and artists carry their track IDs;
playlists carry only their own path, so removing the playlist leaves its tracks
alone. Fix Metadata instead uses the group's `id` and operates on its tracks.
To browse group members use the group's
`kind` and `id` as `groupKind` and `groupId` (or its `id` as legacy `parent`),
not `memberIds`. Group size and duration sum
member totals; playlist occurrences contribute individually. `skippedCount`
counts unresolved or incompatible staging playlist entries, not pending writes.

Staging rows include `needsInfo`, `canCleanUp`, `canEdit`, `canUndo` (b) and
`needsInfoLabel`, `needsInfoReason`, `cleanUpLabel`, `editLabel`, `categoryCleanUpLabel` (s).
`needsInfoLabel` is the compact badge and `needsInfoReason` the detailed diagnosis.
Untitled media use the original filename stem for `title` without clearing the diagnosis.
Each returned staging row also carries `needsInfoCount` (u), the number of
distinct flagged media represented on the returned page, after view filtering and paging.
Empty pages have no flagged media. Device's `NeedsInfoCount` remains device-wide.
Only staged media can be edited. `cleanUpLabel` is `Fix Metadata` when the
action is available, including for groups with staged members. The
`categoryCleanUpLabel` values are `Fix Songs Metadata`,
`Fix Music Videos Metadata`, `Fix Albums Metadata`, and `Fix Artists Metadata`;
each with the count in parentheses. It is empty when zero or in other views.
Editable rows include `editDialogTitle`, `unsetTrackLabel`, `emptyCoverLabel`,
`chooseCoverLabel` (s) and `showTrackNumber` (b, true for songs).
Recoverable pending-removal rows include `undoToken` and `undoLabel` (s).
The token restores the entire associated Unstage operation, not just one row.

The CLI command `iput fix-metadata` calls `CleanUp`. The method accepts `all`
with no IDs, `category` with exactly one of `songs`,
`music-videos`, `albums`, or `artists`, and `items` with one or more staged
track or group IDs. Group members shared by multiple IDs are processed once.
`GetPlaylist` returns `{id:s, name:s, revision:s, entries:as}` from the serialized
device worker, independently of Browse's media filter. Entries are ordered,
staging-relative media IDs and may repeat. Unresolved local occurrences are
opaque `missing:<zero-based-source-index>` tokens; the daemon does not access
foreign files. Tokens may be kept, moved or removed but not manufactured.
Unsupported, damaged and HLS documents are refused without rewriting them.

Preserved occurrences are matched against the source document independently of
current media availability. A retained missing token remains valid if its media
returns, and a retained media ID remains valid if that original occurrence becomes
unavailable. A token must address an actual source occurrence and cannot be reused
to invent additional missing entries. Newly added media still must resolve safely.

`SavePlaylist` with empty id and revision creates `Playlists/<name>.m3u8` in
this device's staging area. Otherwise revision must match the current bytes.
The name and entries publish together; stale edits and normalized filename
collisions fail without overwriting another file. Existing nested playlists
stay in their current directory. BOM, comments, line endings, occurrence
EXTINF and unresolved local lines survive reorder and rename. Only newly
added entries must resolve to regular staged media inside this device.
Writes use the normal per-device job/busy and cancellation boundary; after
publication cancellation cannot undo a committed edit. No Library original
or physical device is edited. The next Sync applies the list, preserving
member order and repeats. Playlist deletion uses `Unstage([id])` and the
existing `UndoUnstage` token, never the playlist's media members.

The shared client exposes `getPlaylist(devicePath, id)` (document delivered
by `intentFinished`) and `savePlaylist(devicePath, id, revision, name, entries)`
(tracked job and terminal `operationFinished`). Both use generated proxies
and the standard daemon-owner change handling.

`EditItem` accepts `title`, `artist`, `album`, `albumArtist`, `coverPath` (s),
`trackNumber` and `discNumber` (u), and `rememberArtistAlias` (b). Omitted
fields are unchanged except for music-video album grouping rules. `coverPath`
is an absolute local JPEG or PNG path. A number of zero clears that number.
Both jobs run serially on the device worker and only modify staged copies.

| Context | State strings |
|---|---|
| Neutral library | `none`, `offline` |
| Targeted library | `none`, `on-device`, `will-be-added`, `converting`, `offline` |
| Staging tracks | `none`, `will-be-added`, `will-be-updated`, `will-be-removed`, `converting`, `needs-conversion`, `not-in-library`, `copying`, `added` |
| Staging groups | `none`, `copying`, `added`, `will-be-added`; playlists can also be `will-be-updated` or `will-be-removed` |

`missing` has a presentation mapping but no current row producer. Copying and
added rows are transient, not a claim of database publication. For staging
groups: any copying wins, otherwise all added wins, otherwise any pending add
wins; otherwise the base group/playlist state is used.

### Folders & Files

The library `files` view browses the real directory tree of the library folders,
merged with indexed file aggregates. Its only selector is `path` (`s`, a clean absolute path); without it
the rows are the library folders. With it, the rows are the subfolders of
`path` (including empty or media-less directories), then the indexed songs, music videos and
playlists directly in it; each group is in natural, case-insensitive name order.
Filesystem discovery streams one level per request, skips hidden directories,
and never follows directory symlinks below a configured root. A configured root
itself may be a symlink. Offline roots retain their indexed directory rows.
A path outside every library folder returns no rows. The view ignores content
types and rejects `folder`, `contentType`, `parent` and group selectors.
Its Fix context is `view=files` with the optional `path`: `view` counts and fixes
the needs-fix tracks recursively below that path, or every library folder at
the top level. `all` always covers the whole Library. Counts and jobs share
the same selection, independent of paging or playlist references elsewhere.

Folder rows have `kind` `directory`, `id` and `path` (the absolute folder path),
`title` (its name), `root` (b, a library folder), `count`, `musicCount`,
`videoCount`, `playlistCount` and `needsFixCount` (u) for all files below it,
`sizeBytes` and `durationMs` (t) of its tracks, `countText` (s, the total, e.g.
`4 items`), `subtitle` (s, by type, e.g. `3 songs, 1 playlist`, or `Empty folder`), `needsFix`,
`canFix`, `canRemove`, `canTrash` (b), and the usual
`state` (`offline`, `converting`, `on-device`, `will-be-added` or `none`). File
rows are the songs, music-videos and playlists rows of the other views plus
`fileName` (s). An offline library folder stays browsable; its rows are
unavailable.

A folder's ID is its path. `memberIds` and, when something inside can be
added, `stageIds` hold just that ID; Stage, RemoveLibraryItems and Fix (`items`)
apply to the indexed files below it (Stage and Remove include its playlists;
Fix covers only its tracks, not tracks its playlists name elsewhere). Their
item counts are the files. TrashLibraryItems moves the folder itself, with every
file in it, to the desktop Trash as one undo journal entry; its indexed files
leave the Library. Available non-root directories have `canTrash` true even
when empty. A library folder itself (including a nested configured root) has
`canTrash` false and is refused. Its `canRemove` is true even when empty; the
client routes that row action to `RemoveLibraryFolder`, not `RemoveLibraryItems`.
UndoLibraryTrash renames the folder back only if nothing is at its path (else
`RestoreConflict`, keeping the token) and returns its files to the Library.

## Backup rows, problems and errors

Backup keys: `id` (s), `created` (x, Unix seconds), `initial` (b), `bytes` (t),
`text` (s, formatted for display), `scope` (s, `full` or `database`). Initial IDs end with `-initial`. Full hashes
are verified at connection preparation. Each Sync checks presence and size
of all entries from that verified manifest; same-size content damage is only
detected by full hash verification. If verification fails, the next Sync
requests a first-sync choice unless automatic backups are off.
Restore reinstates iPut's sync records from the backup when present; older
backups without those records clear the current records instead.

Problem keys: `code` (s), `count` (u), `items` (as, staging IDs where applicable),
`detail` (s). Planner codes: `MissingStagingFile`, `MissingDeviceTrack`,
`MissingDeviceFile`, `NeedsConversion`, `NotEnoughDeviceSpace` and
`DeviceIdentityMissing`. Plan problems last until the next plan. Prepare, Sync,
and Restore failures last until that operation runs again or a Restore succeeds.

`UncertainStagingPath`, `UnreadableStagingItem` and `PlaylistEntrySkipped` last
until the next staging scan. `UncertainStagingPath` is non-blocking and sets
`RecoveryAction` to `retry-prepare`. Each row has the staging-relative region
prefix in `path` and `items`, the explanation in `reason` and `detail`, and the
number of recorded tracks protected by the region in `count`. Protected tracks
are not updates or removals: they do not count toward `PendingRemoves` or
`PlanSummary`, and their staging rows show `added`. A playlist with an uncertain member keeps its name,
membership and order except for tracks ordinarily removed in that sync.
`ImportSkipped` rows are updated by Prepare, survive daemon restart, and
clear as the corresponding tracks are imported. The skip codes and the library's
`LibraryScanSkipped` report one item per row and include `title`, `path`, and
`reason` (s). `reason` is the bare reason; `detail` includes the title when present.
`items` identifies the affected item (device DBID, item ID, or path).
Independent work can succeed despite skips. Skipped imports do not authorize
removals. Unreadable staging media and playlists retain their existing device
associations; unreadable playlist members preserve the existing playlist order.
Stage, Save and Sync skips are reported by the job: `Message` includes the
name, reason and available path for each skipped item, and `SkippedCount`
reports their count. They also appear in the device's `Problems` as
`StageSkipped`, `SaveSkipped` and `DeviceAdmissionSkipped` rows until that
operation runs again. Skip rows (these, `ImportSkipped` and
`LibraryScanSkipped`) carry `job` (s), the job that skipped the item, when this
daemon process ran it.

Named errors use prefix `io.github.alexindigo.IPut.Service.Error.` plus `Conflict`, `NotFound`, `NotReady`,
`NotConnected`, `Busy`, `InvalidArgument`, `NoSpace`, `NeedsInitialBackup`, `NeedsFirstSyncChoice`, `NeedsFirstImportChoice`,
`DeviceIdentityMissing`, `VerifyFailed`, or `Failed`. Job cancellation uses
the unqualified result code `Cancelled`. Standard D-Bus transport/object
errors are independent of iPut errors.

The build-tree fake uses this same wire surface. Except for retrying the backup
preview, its unsimulated StagePaths, Backup, ListBackups, Restore, Forget,
RestoreLibraryItems, EditLibraryItem and non-`items` FixLibraryMetadata calls
return `Error.Failed` with message `not simulated`. Its other library item jobs
finish `done` with the number of files they name in `Message` (a folder counts
the files inside) and change no rows. It operates on in-memory fixtures. Optional
`--preview-audio` and `--preview-video` arguments expose real files for preview;
the fake does not edit or delete these files.
