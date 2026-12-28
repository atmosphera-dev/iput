# Changelog

## [0.1.21] - 2026-12-27

- **Fix shows that it's working.** The clicked button is a spinner until its fix is done, also while it waits for an import, sync or backup. The status bar shows the progress of fixes, edits and saves to the Library (`e9bcc53`).
- **The status bar has one text style and a fixed layout.** Titles in other scripts no longer change its height. "Do not unplug" has its own place during a backup too, where a long title could cut it off (`fec9a7c`).
- With two iPods, work on one no longer hides that the other must stay connected (`0708296`).
- Fix, Edit, Remove and Save to library no longer fail when an earlier Fix or Edit renamed the song while they waited (`37d04e8`, `01861cb`).
- "My iPod is ready." no longer gets a count like "x2" (`e9bcc53`).
- When a list reloads, the keyboard focus stays on the button it was on (`490d5cd`, `4f02ad6`).
- `iput status` prints "Do not unplug" on its own line during a backup. `iput devices` no longer prints it (`fec9a7c`).

## [0.1.20] - 2026-12-26

- **Play button in Library > Folders & Files.** Every song and video has one, always visible. It turns into Pause while the file plays (`2e5a071`).
- Songs on the iPod that iPut can't import, like Apple Lossless, are read once instead of at every connection (`70edbc9`, `45f3537`).
- The time shown for a backup now includes the work on this computer's disk (`1a11919`).
- If a song's copy on this computer disappears while it is being imported, iPut imports the song again. Before, the next sync could delete it from the iPod (`5b62a12`).
- If the check or the automatic sync after connecting an iPod can't start, iPut tries it again (`667bc08`).

## [0.1.19] - 2026-12-26

- **A new iPod is ready sooner.** The first import and the first backup together read each song from the iPod once instead of five times (`4cc0e78`, `3833184`, `a2e001c`).
- **FLAC songs can be added to an iPod.** iPut converts them to AAC, or to MP3 if you choose so under "Convert FLAC to" in the iPod's settings or with `iput audio-format`. The files in the Library stay as they are (`bfb10cc`, `a9d3864`).
- When songs from the iPod don't fit on this computer's disk, the import skips and lists them, and goes on with the others (`5c7bcbd`).
- iPut doesn't write to an iPod that reports damaged storage or a format other than FAT32, and says why (`4e6f77a`).
- Edit works right after a playlist was renamed. The editor could open with 0 tracks and an error (`446b5ce`).
- A preview stops when its file is deleted just as it starts (`0e4898b`, `d1d51a8`, `d0bf981`).
- `iput` commands no longer time out at once while the service starts, or report a setting as saved too early (`aa80bb0`).
- Finishing the setup of an iPod no longer shows an error after it was saved (`096c57e`).
- If the computer loses power during an import, the next sync no longer takes the unsaved songs for deleted ones (`5c7bcbd`).

## [0.1.18] - 2026-12-26

- **A new iPod can be set up right away.** iPut no longer copies its music first. After setup it asks before copying the music to this computer, and says about how long that takes (`41f9a22`, `e63d310`).
- When a setting can't be saved, iPut says why (`5950c84`).
- Stop works right after a backup or copy starts (`2e1d066`).
- Some MP3s with a damaged embedded-object tag were refused with FFmpeg 9.1. They work again (`9af06f9`).
- **Edit playlists** in the app or with `iput playlist`: create and rename them, add, remove and reorder tracks, or delete them. It works while the iPod is unplugged; the next Sync applies the changes (`26413b4`, `9a7a64f`).

## [0.1.17] - 2026-12-21

- **Add folder finds new nested songs and videos**, refreshes the current totals, and keeps folder playlists from adding tracks outside that folder (`59d863f`, `81c3299`, `7ab4a2d`).
- Show in folder falls back to the desktop opener when the file-manager service is unavailable, and reports the actual result (`dc78624`, `7ab4a2d`).
- iPod setup keeps its result when the device is replaced or retired. The app and CLI distinguish an unknown result from success, and messages name the operation (`a4fd15e`, `b797549`).
- Completed jobs are retained long enough for clients to read their results, then reclaimed without losing acknowledged results or setup recovery context (`b797549`).

## [0.1.16] - 2026-12-21

- Fix stays visible where it applies, disabled with "Nothing to fix" when no changes are needed. It also removes trailing YouTube IDs from titles (`169a62b`).
- iPod and database errors use plain language instead of raw library messages. An iPod's errors clear when it is ejected or unplugged (`705f644`).

## [0.1.15] - 2026-12-21

- **New iPods are recognized and set up**: plugging in an empty iPod no longer shows an error; finishing setup prepares its database for syncing (`7104912`).
- Messages appear as one floating notice instead of bars across the top (`e6d70cc`).
- Videos without covers show artwork from a matching image next to the file or a frame from the video. Fix can embed that artwork in the file (`f06a75a`).

## [0.1.14] - 2026-12-20

- Folders & Files is the default Library view: browse a folder tree with every supported file type, act on whole folders, and use Show in folder to open the location in your desktop's file manager (`65fecee`, `9f3d45b`).
- Reconnecting an iPod reuses cached scans, fingerprints, and artwork for unchanged files (`ddde3d4`).
- Previews finish normally after seeking near the end instead of reporting a playback error (`ed20024`).
- Settings choices show their names, and app icon choices appear in the Settings header (`1a36e10`, `ef2f6f8`).
- Checked toggles use the iPod's accent, and the background progress bar keeps a stable width (`e771d0f`, `8590b0a`).

## [0.1.13] - 2026-12-20

- The iPod picker name, the header title during sync, and row titles and subtitles no longer get cut off (`bc1b559`).
- Library paths are shown relative to their folder. Hover over a path to see it in full (`bc1b559`).
- The setup wizard's color step shows color names again (`bc1b559`).
- The desktop packages now depend on Liberation Sans, the font the app uses (`bc1b559`).
- A no-truncation test covers every screen (`bc1b559`).

## [0.1.12] - 2026-12-20

Version 0.1.12 was published on GitHub only.

Versions 0.1.10 and 0.1.11 were tags only; this release includes their changes.

### D-Bus upgrade

- The daemon now uses `io.github.alexindigo.IPut.Service`, with `io.github.alexindigo.IPut.Device` and `io.github.alexindigo.IPut.Job` interfaces and paths under `/io/github/alexindigo/IPut/Service`. Update scripts that use `org.iput.IPut1` or its old paths. Uninstall the old package first, or restart `iputd.service` after upgrading (`f62cf91`).

### Library

- The list returns to the top when you switch views, folders, or groups, and keeps your row on refresh (`432e9ae`).
- Library actions and folder changes queue instead of being refused while busy. Notices show skipped files for that operation, and success notices dismiss themselves. Change a folder's type with `iput folders kind` (`eb56a8d`).
- Manage Library folders in a dedicated screen under Settings, alongside the App and iPod tabs. Add, remove, and change folder types without leaving the screen (`653c9e0`).

### iPod and desktop

- iPut reuses unchanged scan results and watches Staging for changes between scans, reducing repeat work on reconnect (`679e521`, `f6422ea`).
- The first-sync dialog lets you choose whether to back up first. Set an automatic backup policy for each iPod or start a backup from the device screen. Full backups reuse verified, unchanged media when possible (`095aee6`, `930c275`, `65a1814`).
- iPut crops black bars baked into music videos before applying the chosen framing. Staged videos are automatically converted again when the conversion recipe changes (`234edca`).
- Eject cancels read-only work. Device notices show only files skipped by that job (`a91e3cc`, `5169efe`).
- iPut renders SVGs at their displayed size, uses one iPod drawing throughout, and gives buttons even padding (`266fd11`).
- The color row shows and selects the current color, menus fit their widest item, and row subtitles use the full text column (`5811da5`, `4b113ad`, `f254192`).
- An unknown battery level shows a plug instead of an empty battery. Tooltips wait until the pointer rests (`9ea2f8a`, `fad0071`).

### Daemon and CLI

- The daemon drops cached pages after one-pass file reads, runs one video conversion at a time, and limits job progress updates, tool output, and reads of settings and playlists (`2260cd7`).
- File copies batch disk writeback instead of waiting after each chunk (`31062fb`, `85f4ddf`).
- The daemon exits safely when idle without interrupting accepted work. Staging Undo survives a daemon restart, and automatic plug actions do not repeat just because it restarted (`df2f37e`).
- Run `iput debug memory` to inspect the daemon's and its child processes' memory use (`165d2c1`).

### Tests

- Tests fail on any QML warning, cover the media-work limit under the new D-Bus names, and more reliably exercise preview code under sanitizers (`bcc6bbc`, `22e57f2`, `46a940f`).

## [0.1.9] - 2026-12-20

### Desktop

- Browse with a redesigned header, breadcrumbs, and icon controls. The device header shows iPod artwork and status on its LCD, and Music uses the device's secondary accent (`d296c1a`, `123caf6`, `874e313`).
- Choose from six icons and see the launcher icon change live. Plastic is the default. The app ID is now `io.github.alexindigo.IPut`; iPut removes the old managed `org.iput.IPut` launcher and stale icons, but keeps a hand-edited launcher and its icon (`49fb31a`, `fd8bd6f`, `e47fce9`).

### Library

- Edit and fix tags, remove and restore tracks in the Library, or move files to Trash and undo it. The CLI offers the same actions (`805d61d`, `6be62f4`).
- Save reconnects an existing original instead of adding a duplicate (`affbd57`).

### Browsing

- Browse Music and Music videos separately in the Library, or filter a CLI view with `iput browse library <view> --type music|music-videos` (`2b9eb73`, `99c3615`).

### Fixed

- Autoplay no longer crashes when video frames need extra padding. Preview workers and frame handoffs are safer when changing or stopping playback (`1973454`, `a37db73`, `8c26f8e`, `8c0f461`).
- If a watched job is removed, the app and CLI report that the result is unknown instead of waiting indefinitely (`86ed7de`).
- Media failures show a clear reason in the app and CLI; raw tool output stays in the logs (`2d85f40`, `f7adb1b`).

### Tests

- Daemon tests wait for the daemon they started. Sanitizer runs cover repeated autoplay and video frame handoffs (`d4091dc`, `d386c1e`, `eaa0efe`, `eb56f1b`).

## [0.1.8] - 2026-12-19

### Desktop

- Highlights follow the current iPod's accent, and the Autoplay switch works again (`b541d4a`, `4b1a860`).
- The video card keeps a fixed size, and volume opens in a vertical popup (`04467f9`, `2f420f0`).
- The full Arch packages include CJK fonts so Japanese text displays instead of boxes.

### Browsing and Library

- Back goes up one level at a time, and switching tabs keeps the current folder. The CLI adds `browse --folder`, `--group`, and `--paths` (`3b1eeb1`, `a1316bd`, `e24e31b`, `31a5a7f`).
- Upgrades repair duplicate and stale Library rows. Missing, offline, and unreadable files are marked, and multiple artist and album artist values are preserved (`f6286d1`, `2f6fc51`, `c1154c1`).

### Tests

- Daemon and client tests are isolated from the host system. Package checks exclude tests that need a mock iPod (`fbb9c73`, `002836e`, `602de23`).

## [0.1.7] - 2026-12-19

Version 0.1.6 was published on GitHub, but its source build failed tests with `TMPDIR` unset in a normal AUR build tree, so it was not published to the AUR.

### Fixed

- Tests no longer fail in deep build directories when `TMPDIR` is unset.

## [0.1.6] - 2026-12-19

Version 0.1.5 was tagged, but its source build failed tests on systems with iPut already installed, so it was not published to the AUR.

### Fixed

- Tests no longer start the installed iPut daemon or require `TMPDIR` to be set, so `makepkg` works when upgrading.

## [0.1.5] - 2026-12-19

### Feature

- Build the CLI and daemon without the desktop app with `-DIPUT_BUILD_APP=OFF`, or install one of the new `iput-cli` packages on Arch (`c07d236`).

## [0.1.4] - 2026-12-19

iPut adds AAC-LC M4A support, a linked Sync + Eject button, broader CLI controls, and Retry for iPod preparation. Sync explains why tracks were skipped, protects tracks in unreadable parts of a scan, rolls back interrupted writes, and refuses unsafe restores. Browsing and previews stay responsive, the Library honors folder kinds, and Save shows only available, compatible destinations. Arch installs no longer need `qt6-dbusqml`.

### Fix

Unreadable files no longer look like removals, and independent tracks can continue when an item fails. Sync and restore protect the iPod database and iPut's records, while recovery stays available even when Sync is blocked. Previews stay responsive when reads stall and report when audio output is unavailable.

- Wait for the startup refresh job to finish before testing Save during a Library scan (`fb79d6d`)
- Add upgrade tests for settings, device state, and Library data from 0.1.0 through 0.1.3 (`0dd56ad`)
- Report missing preview audio output and let videos continue silently (`d1faa51`)
- Create the desktop data directory before moving tracks to Trash, including on accounts without `~/.local/share` (`d7b4813`)
- Preroll audio for video previews whose first frame arrives late (`2ff97c9`)
- Keep stalled preview reads from blocking track changes, Stop, or app exit (`1e29dc4`)
- Release daemon holds when a device probe completes or the device is forgotten (`59e3fe5`)
- Preserve legacy folder kinds in settings and the CLI, and filter cached Library tracks by the current folder kind (PR #2, `6ba2e04`)
- Bound cover image decoding and check QML template substitutions (`69910e4`)
- Preserve job results across daemon restarts and chooser path semantics (`1135ca6`)
- Isolate staging folder failures and release failed filename reservations (`30b21be`)
- Check restore space and tighten typed-folder handling (`90e63a9`)
- Keep uncertain Library items and playlists without overwriting newer entries (`6da3b2b`)
- Preserve artwork on tag edits and apply consistent iPod compatibility checks (`60fc8fe`)
- Invalidate stale media cache entries and repair damaged ones (`4cd3968`)
- Reconcile the Library on startup and exclude iPut's own iPod folders (`e016d0a`)
- Recover damaged settings and device state from last-good copies (`49ba4d8`)
- Restore iPut's sync records with the device database (`e361da6`)
- Check FAT32 file limits and allow space for database rewrites (`e4be953`)
- Refuse restores that would leave broken track references or partial state (`4cd926f`)
- Record sync writes so interrupted syncs can roll back (`42a0d14`)
- Protect tracks and playlists in unreadable staging areas (`e774c1e`)
- Show a separate reason on each track's problem row (`65e8863`)
- Keep preparation, sync, and import problems visible across unrelated jobs (`dcae2f2`)
- Keep recovery available when an iPod cannot sync (`4cf1ab4`)
- Report skipped items by name and continue independent work (`f5b6d09`)

### Feature

The app handles more music formats and makes progress and recovery easier to find. Welcome opens Library folder settings directly, and Save lists only folders that can accept the selected track. The CLI now covers more of the same everyday tasks as the app.

- Filter Save destinations, open Library folder settings from Welcome, and preserve custom launcher edits when changing icons (`242576e`)
- Add CLI commands for browsing, staging, removing, undoing, saving, settings, and setup (`1619a2b`)
- Share a playback queue across preview views (`8205748`)
- Show device problems and offer Retry for preparation (`9bed145`)
- Show when it is unsafe to unplug during preparation or sync (`5f2158a`)
- Browse, tag, and sync supported AAC-LC M4A tracks without converting them (`b040af5`)
- Align wizard, settings, and list layouts (`6352dd6`)
- Unify background progress, page footers, and notices (`4b16bf1`)
- Add volume and autoplay controls and theme the app's selectors (`cbf2135`)
- Choose music, music videos, or both when adding a Library folder (`8df3311`)
- Link Sync and Eject into one Sync + Eject action; while syncing, Sync becomes Stop and Eject is unavailable; `iput link-eject`, `iput sync --eject` and `iput stop` (`f8a1317`, `020eaa3`, `734ce36`, `55aa66c`)

### Performance

Browsing no longer waits behind background work. Batch imports report progress, and more jobs can stop at safe cancellation points.

- Honor cancellation during staging refresh, trash, and Library updates (`287b49c`)
- Make media probing, artwork extraction, and encoding cancellable (`470d24f`)
- Allocate staging destinations once per batch and report import progress (`68c12cf`)
- Serve browse requests from snapshots off the D-Bus thread (`eedddba`)

### Refactor

Shared client code keeps browsing, settings, and row actions consistent. The same rules can now be reused without depending on the app's layout.

- Share setup, settings, and choices between clients (`9279a90`)
- Share browser actions and edit and save drafts (`7088dad`)
- Centralize typed browse results, job notices, and revisioned settings (`6407bcf`)

### Packaging

Arch installs no longer need `qt6-dbusqml`. The desktop portal is optional and only needed for the app's folder and cover-image pickers.

- Drop `qt6-dbusqml` and list file chooser portals as optional (`b071fad`)

## [0.1.3] - 2026-12-18

### Feature

Added client-side in-app audio pre-listen and music-video preview with zero new Arch package dependencies. Playable local Library and Staging rows now show a thumbnail play/pause overlay badge; songs play in a slim docked `AudioPreviewBar` above the bottom bar, and videos open in a centered 640x360 `VideoPreviewDialog` showing the title or filename, resolution, duration, file size, diagnostic badge, playback controls, and quick `Edit...` or `Add to <iPod>` actions. Playback decodes local files directly inside `iput-app` using `ffmpeg`'s `libav*` libraries and SDL2 audio (with a graceful silent wall-clock fallback in headless environments), keeping `iputd` headless and leaving mounted USB iPod storage untouched.

- Expose `previewPath`, `canPreview`, and `videoResolution` on playable local Library and Staging rows (`bb63b2c`)
- Add `libav*`-based embedded audio and video preview engine with unit and real-decode tests (`48756f4`)
- Add Direction A audio preview strip, centered video preview overlay, and Tabler playback icons (`378df67`)

### Fix

Resolved edge cases caught during PR #1 review when restarting ended previews without a known duration or retrying failed previews.

- Restart ended or failed media previews cleanly (`3400eca`)

## [0.1.2] - 2026-12-18

### Feature

Added a dedicated null state for when no iPods are known yet and a non-blocking 3-step onboarding wizard when a new iPod connects (naming and color customization with live preview, Library folder setup and video framing, and plug-in behavior with summary), while initial safety backup runs in the background. Narrowed the left sidebar into a 76 px icon rail with hover tooltips and device status dots, and added a consistent top-right window Close button across all screens.

- Persist per-device setup state (`NeedsSetup`, `SetupStep`, `SuggestedName`) in `iputd` (`3ab46e0`)
- Add null state view and 3-step new-iPod onboarding wizard (`ebe9490`)
- Narrow the left sidebar to a 76 px icon rail and add a top-right window Close button (`62afb90`)

### Fix

Resolved desktop integration and layout issues observed on Ark: replaced Qt Quick's built-in fallback file dialogs with direct `xdg-desktop-portal` `FileChooser` D-Bus calls, installed named app-icon variants with live user desktop-entry updates and `org.atmosphera.IconResolver.IconChanged` broadcasts so docks and launchers refresh immediately, moved the background backup/scan progress strip out of the header to the bottom above the footer, added an inline folder-add action to empty Library views, constrained wide device picker labels, framed the folder video-kind selector, enforced consistent padding on empty states and text panels, and removed the spurious `"No iPods yet."` label while a connected device is still scanning.

- Enforce consistent panel and empty-state padding and stop showing `"No iPods yet."` while a connected device is scanning (`057d350`)
- Add inline `Add folder...` action to empty Library views and bound `DevicePicker` width (`cbca6a1`)
- Use `xdg-desktop-portal` `FileChooser` for folder and cover-image selection (`70157e0`)
- Install named app-icon variants, update the user `.desktop` entry, and broadcast `IconChanged` on icon updates (`b763d14`)
- Move background progress strip to the bottom above the footer and frame the video-kind selector (`5ad6639`)

## [0.1.1] - 2026-12-17

### Fix

Fixed the real-hardware cold-connect stall where `iput-app` waited behind staging scans, initial backup, and full-frame video decoding before opening. `PlugAction::OpenIPut` now launches the GUI immediately on connect, `BrowseStaging` returns cached snapshots without blocking while background work runs, video cadence inspection uses non-decoding container packet timestamps backed by a persistent `(path, size, mtimeMs)` SQLite probe cache, and backup/verification/scan jobs report live byte and item progress directly in the app header and sidebar.

- Use container packet timestamps and a persistent SQLite probe cache (`ce996fc`)
- Report live byte and item progress during initial backup, verification, and staging scan (`5f877fc`)
- Launch GUI immediately on iPod connect, return non-blocking `BrowseStaging` snapshots, and publish background progress (`78205df`)
- Display live background progress strip in `DeviceView` for backup and preparation (`e39038e`)

### Feature

Unified all UI icons on Tabler Icons (with MIT license attribution), tightened the device header into a 104 px full-bleed layout with side-by-side icon-only `Sync`/`Eject` buttons and right-aligned free-space summary, switched row actions to square icon buttons with tooltips, replaced the `"On this iPod"` tab heading with a checkbox icon and vertical divider, and added end-to-end device battery charge reporting (`core` sysfs reader, D-Bus properties, CLI, and header indicator).

- Switch all UI chrome, status, and missing-cover icons to Tabler Icons (`9e45e72`)
- Use square Tabler icon buttons with tooltips for staging row actions (`866101b`)
- Move free-space headline under the storage bar on the right and replace `"On this iPod"` with a checkbox icon and vertical divider (`ec023c7`)
- Make `Sync` and `Eject` side-by-side square icon buttons (`271ad38`)
- Adopt the 104 px compact full-bleed device header with swappable 1x/2x artwork (`f6cbe34`)
- Add device battery charge sysfs reader, D-Bus properties, and presentation (`fc02e81`)
- Show compact device battery charge indicator beside the device name in the header (`23d6d8e`)

## [0.1.0] - 2026-12-16

### Feature

Built the initial iPod Classic (7th generation) synchronization stack from scratch: a lean `iputd` systemd user service on the session D-Bus (with UDisks2 hotplug, `ObjectManager`, and idle exit), a shared C++20 core library behind a `DeviceDatabase` interface using `libgpod`, a TagLib/FFmpeg media pipeline with hardware-accelerated VAAPI (and `libx264` fallback) video conversion and brightness-scored video-frame artwork extraction, a thin `iput` CLI, and a QML desktop app talking directly to the daemon over `dbusqml`. Added a deterministic metadata and artwork cleanup pipeline (`Fix Metadata` across the whole stage, per category, or per item) alongside an in-place item editor, selectable light/dark app icon sets, custom device and click-wheel colors, a compact device header with status tooltip on the iPod drawing, an extensible sticky list footer bar, and local Arch Linux packaging.

- Add project scaffold, CMake build, format/lint scripts, and test harness (`d039e5a`)
- Add core sync planner, media compatibility rules, framing, encode recipes, staging paths, device look, plug actions, and M3U8 parsing (`336ab8d`)
- Add device layer: read-only SCSI `SysInfoExtended`, identity checks, `libgpod` database wrapper, verification, and SHA-256 backup/restore (`18e3937`)
- Add media probe, FFmpeg converter, reflink conversion cache, TagLib writer, video-frame artwork extraction, SQLite library index, and staging folder (`226978f`)
- Add `iputd` D-Bus service, UDisks2 watcher, serial device workers, udev rule, and systemd user unit (`de49645`)
- Add `libiput-client` and `iput` CLI (`e17cdac`)
- Add Qt 6 QML desktop app on `dbusqml` and `fake-iputd` test fixture (`ae69a83`)
- Add Arch Linux `PKGBUILD` (`6a34dc7`)
- Add configurable device drop-ins (`/etc/iput/devices.d/`) and on-device identity support (`4c650e1`)
- Add VM test device setup for emulator integration testing (`de468dd`)
- Add selectable light/dark app icon sets (Plastic, Neon, Drawing) (`723bdfb`)
- Add deterministic metadata and artwork cleanup pipeline with dummy-cover rejection, 1:1 square cover cropping, and malformed `GEOB` removal (`3a77200`)
- Apply cleanup automatically on staging and add on-demand staged cleanup and in-place editing (`a647500`)
- Expose `CleanUp`, `EditItem`, and `artistAliases` over D-Bus and CLI (`462aa84`)
- Add cleanup actions, `Needs info` diagnostics, and in-place item editor in the QML app (`631f883`)
- Add specific diagnostic badges, free-space storage headline, and row polish text (`6bc2b42`)
- Add compact device header with iPod status tooltip and extensible sticky `ListFooterBar` (`e549840`)
- Apply UI polish across item rows, edit dialogs, library folders, settings, and missing-cover placeholders (`ef68bf5`)

### Fix

Resolved hotplug owner resolution, media probe tolerance for malformed MP3 `GEOB` tags, album cover retention, row alignment and truncation, sidebar contrast for dark-body iPods, per-tab diagnostic counts, removal summaries, edit-dialog and settings layout issues, and tab-icon separation.

- Bind UDisks snapshots to the resolved unique D-Bus owner (`694a4d3`)
- Refine mock review layouts and fixtures (`8f1bc95`)
- Show file sizes on marked library rows (`264f344`)
- Accept valid MP3 probes when FFmpeg skips malformed `GEOB` frames (`a56cfd8`)
- Retain cover artwork in grouped album rows (`215ff6e`)
- Improve sidebar status contrast for dark-body devices (`a815671`)
- Rename cleanup action to `Fix Metadata`, remove alias checkbox from Edit dialog, and align empty-subtitle rows and trailing size slots (`f29f55d`)
- Report per-tab `Needs info` counts and include pending removals in plan summaries (`0df8e4d`)
- Fix sidebar dark-accent contrast, miniature iPod outline, rounded storage bar clipping, iPod drawing antialiasing/aspect ratio, and disabled button contrast (`3619d9e`)
- Fix list separator ownership, badge placement, missing-cover framing, shared trailing column alignment, library picker alignment, status icons, and toast close button centering (`02fedeb`)
- Fix edit dialog title band, track stepper frame, cover thumbnail preview, primary Save styling, scrim, and settings color-grid/card/icon alignment (`8c842d3`)
- Separate filled cover placeholders from monochrome tab icons (`3ed5f33`)
