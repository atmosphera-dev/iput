# Development

All builds and tests run inside the project VM, never on the host. Run the
commands below from the repository root in the VM's disk-backed workspace.

## Build and test

Arch Linux VM packages:

```text
base-devel cmake ninja qt6-base qt6-declarative qt6-svg qt6-tools libgpod taglib sqlite ffmpeg clang cppcheck
```

M1 uses only QtCore and Qt Test and needs no additional packages. The media
recipe tests check arguments without running `ffmpeg` or `ffprobe`.

The VM needs CMake 3.28 or newer, a C++20 compiler, pkg-config, Qt 6.8 or newer
(Core, DBus, Qml, Quick, Test), libgpod, TagLib 2.0 or newer, and SQLite 3
development files. For local CI, use clang-format (18 recommended) and Qt 6
qmllint.

For Add folder and cover image selection, the app needs a running
`xdg-desktop-portal` with a FileChooser backend.

```sh
mkdir -p build-dev/tmp
export TMPDIR="$PWD/build-dev/tmp"
scripts/build-dev
scripts/run-tests
scripts/run-ci-local
```

`scripts/run-ci-local` builds and runs the tests itself. For a filtered test
run, pass one CTest regular expression to `scripts/run-tests`.
Ordinary test executables use fresh HOME/XDG directories and
private session and system buses with no host service activation. They work
with or without `TMPDIR`; the test runner needs `dbus-run-session` and `dbus-daemon`.

`scripts/affected-tests BUILD_DIR` prints the tests a change can affect, or `ALL`
when in doubt. It needs `strace` and an up-to-date Ninja build. Run the printed
tests with `IPUT_CACHE_TESTS=1` to record what each one reads, and use the same
environment for both commands. Passes are kept in `BUILD_DIR/test-cache`; delete
it to start over. Run every test without the variable before a merge or release.

Give a test that can't be traced without failing the CTest label `untraced`.

The default gate excludes `real-device`. In the project VM with its mounted
mock iPod and the verified `IPUT_MOCK_CONTROL_SNAPSHOT` set, run
`ctest --test-dir build-dev --output-on-failure -L real-device` explicitly.
The eject test unmounts the mock iPod; remount it before repeating the lane.
`scripts/vm/install-test-device` also installs a polkit rule that lets the test
user mount only `MOCKIPOD0001` over SSH, which the remount test needs.
Before running the standalone Python VM harnesses, source
`build-dev/dbus/iput-test-dbus.env` from the CMake build.

### Check a change

```sh
scripts/check WORKTREE        # the files as they are now
scripts/check COMMIT          # one commit
scripts/check --full COMMIT   # before a merge or release
```

This builds iPut with and without the app, runs the tests that the change can
affect, and prints the time of each step. Builds, logs and a copy of the checked
files are in `build-check`, or in `$IPUT_CHECK_DIR`. Install `ccache` to share
compiled files between checkouts and `mold` to link faster. `--full` uses
neither, optimizes fully, and runs every test without kept results. On a shared
machine, limit the CPUs with `taskset`, for example
`taskset -c 0-5 scripts/check WORKTREE`.

### Sanitizer lane

The sanitizer lane runs in the project VM, never on the host. It builds into
its own directory (`build-sanitize-address` or `build-sanitize-thread`) with
`TMPDIR` inside that directory, then runs the full CTest suite with
`halt_on_error=1`:

```sh
scripts/run-sanitizers address
scripts/run-sanitizers thread
```

`address` enables AddressSanitizer with UndefinedBehaviorSanitizer; `thread`
enables ThreadSanitizer. The `IPUT_SANITIZE` CMake cache variable selects the
same flags directly when configuring a separate build directory. The thread
lane loads the reviewed suppressions for uninstrumented Qt, GLib, glycin and
FFmpeg libraries from `scripts/tsan.supp`, and preloads a small
`pthread_clockjoin_np` translation (`scripts/tsan_clockjoin.c`) so TSan sees
Qt 6.9+ QThread joins. Before CTest it runs a lane self-test that deliberately
races a shared `QHash` and a buffer passed to `sws_scale`, proving the
suppressions still report app races. This lane includes
`tst_preview_autoplay_soak`, which drives the preview engine through Autoplay
transitions with generated media. It excludes the `real-device` tests, like
the ordinary gate.

### Daemon and CLI only

The desktop app builds by default. To omit it, use a separate build directory:

```sh
cmake -S . -B build-cli -G Ninja -DIPUT_BUILD_APP=OFF
cmake --build build-cli
ctest --test-dir build-cli --output-on-failure -LE real-device
```

This configuration does not require Qt Qml, Qt Quick, libav development files
or SDL2. Keep `ffmpeg` and `ffprobe` for the daemon's media operations, and
Qt Test if building tests. The install still includes the daemon, CLI and
D-Bus interfaces. The planned AUR variants are `iput-cli`, `iput-cli-bin` and
`iput-cli-git`; the existing `iput` recipe builds the full app.

UI highlights use the inherited `palette.highlight` and `palette.highlightedText`.
Shared accent and contrast math lives in `colors/`.

## Packaging

The desktop application ID is `io.github.alexindigo.IPut`. The daemon's D-Bus
API uses `io.github.alexindigo.IPut.Service`. CMake generates the activation file,
the installed interface XML, and `iputd.service` from the contract in `dbus/`.
Stop iPut and uninstall packages using the previous name before installing this
version; the daemon does not provide an alias for the previous API name.
Full packages take the launcher and the hicolor icons from CMake's install tree.
The neutral icon is Plastic Light; at runtime Plastic is the default style and
the icon follows the desktop color scheme.

In the Arch project VM, install `base-devel` first. Then run this as your
regular user from the repository root in the VM's disk-backed workspace:

```sh
mkdir -p build-arch/tmp build-arch/packages
export TMPDIR="$PWD/build-arch/tmp"
export BUILDDIR="$PWD/build-arch" PKGDEST="$PWD/build-arch/packages"
(cd packaging/arch && makepkg --syncdeps --cleanbuild --check)
```

This builds and tests the current working tree, including uncommitted changes,
without fetching iPut from a remote. The package is written to
`build-arch/packages/`. To rebuild with the same version, add `--force` if
you intend to overwrite the previous package.

## Configured USB devices

The built-in Apple Classic rule is unchanged. To recognize another USB device,
an administrator can add `/etc/iput/devices.d/<name>.conf` with these keys:

```ini
vendor=1234
product=5678
serial=optional-exact-USB-serial
identity=device-files
```

Omit `serial` to match any serial. `identity` defaults to `scsi`. With
`device-files`, the mounted device supplies its own identity; the daemon
requires a GUID in `SysInfoExtended` and does not replace that file. A
separate, matching udev rule is required for automatic service activation.
Restart the daemon after changing drop-ins.

## Pre-commit hook

The hook checks working-tree C++ formatting with clang-format via rootless
Podman. Set `IPUT_CLANG_FORMAT_IMAGE` to an already available local image that
provides `/bin/bash` and `clang-format` on `PATH` (prefer the same clang-format
version as the VM). The hook does not pull the image or run builds or tests.

Install the hook from the repository root with `git config core.hooksPath scripts/hooks`.
