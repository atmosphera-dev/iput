# Changelog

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
