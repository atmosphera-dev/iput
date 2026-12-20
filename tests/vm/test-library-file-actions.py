# SPDX-License-Identifier: GPL-3.0-or-later
"""Library file mutation contracts on a private bus with the real daemon."""

import json
import os
from pathlib import Path
import subprocess
import sys
from runpy import run_path

from daemon_launch import ROOT, SERVICE, launch_daemon

fixture = run_path(str(Path(__file__).with_name("test-durable-problems.py")))
finish_job, unpack, wait_for = (fixture[name] for name in ("finish_job", "unpack", "wait_for"))
GUID = "000A27000000F00D"
DEVICE = f"{ROOT}/devices/{GUID}"
DEVICE_IFACE = SERVICE + ".Device1"


def call(daemon, method, *args):
    [result] = daemon.call(ROOT, SERVICE, method, *args)
    return unpack(result)


def songs(daemon):
    return call(daemon, "ListLibrary", "sa{sv}", "songs", "0")


def job(daemon, method, *args, **outcome):
    return finish_job(daemon, call(daemon, method, *args), **outcome)


def test_exclusions(executable):
    folder = Path.home() / "Library"
    folder.mkdir()
    track = folder / "original.mp3"
    subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i",
                    "sine=duration=0.2", track], check=True, timeout=30)
    original = track.read_bytes()
    with launch_daemon([executable], os.environ) as daemon:
        job(daemon, "AddLibraryFolder", "ss", str(folder), "music")
        [row] = songs(daemon)
        assert row["canRemove"] and row["path"] == str(track), row
        job(daemon, "RemoveLibraryItems", "as", "1", row["id"])
        assert not songs(daemon)
        assert original == track.read_bytes()
        job(daemon, "RescanLibrary")
        assert not songs(daemon)
    with launch_daemon([executable], os.environ) as daemon:
        assert not songs(daemon)
        job(daemon, "RestoreLibraryItems", "as", "1", str(track))
        [restored] = songs(daemon)
        assert restored["id"] == row["id"] and track.read_bytes() == original


def test_trash(executable):
    track = Path.home() / "Library/original.mp3"
    original = track.read_bytes()
    with launch_daemon([executable], os.environ) as daemon:
        [row] = songs(daemon)
        assert row["canTrash"]
        trashed = job(daemon, "TrashLibraryItems", "as", "1", row["id"])
        assert trashed["UndoToken"] and not track.exists() and not songs(daemon)
        job(daemon, "UndoLibraryTrash", "s", trashed["UndoToken"])
        assert track.read_bytes() == original
        [row] = songs(daemon)
        again = job(daemon, "TrashLibraryItems", "as", "1", row["id"])["UndoToken"]
        assert again and not track.exists()
    with launch_daemon([executable], os.environ) as daemon:
        track.write_bytes(b"an unrelated file")
        result = job(daemon, "UndoLibraryTrash", "s", again, state="failed", skipped=1)
        assert result["ErrorCode"] == "RestoreConflict" and track.read_bytes() == b"an unrelated file"
        track.unlink()
        job(daemon, "UndoLibraryTrash", "s", again)
        assert track.read_bytes() == original and songs(daemon)[0]["id"] == row["id"]


def test_trashless_volume(executable, root):
    folder = Path(root)
    track = folder / "no-trash.mp3"
    track.write_bytes((Path.home() / "Library/original.mp3").read_bytes())
    source = track.read_bytes()
    try:
        with launch_daemon([executable], os.environ) as daemon:
            job(daemon, "AddLibraryFolder", "ss", str(folder), "music")
            [row] = [item for item in songs(daemon) if item["path"] == str(track)]
            result = job(daemon, "TrashLibraryItems", "as", "1", row["id"], state="failed", skipped=1)
            assert result["ErrorCode"] == "TrashUnavailable" and not result["UndoToken"], result
            assert track.read_bytes() == source
    finally:
        track.unlink(missing_ok=True)


def write_json(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value))


def test_save(executable):
    library = Path.home() / "Library"
    original = library / "original.mp3"
    staging = Path.home() / "Staging"
    (staging / "Music").mkdir(parents=True)
    write_json(staging / ".iput/device.json", dict(guid=GUID, serial="", model=""))
    write_json(Path(os.environ["XDG_CONFIG_HOME"]) / f"iput/devices/{GUID}.json",
               dict(name="Save Test", setupCompleted=True))
    state = Path(os.environ["XDG_DATA_HOME"]) / f"iput/devices/{GUID}.json"
    write_json(state, dict(StagingPath=str(staging)))
    with launch_daemon([executable], os.environ) as daemon:
        [row] = [item for item in songs(daemon) if item["path"] == str(original)]
        wait_for(lambda: daemon.property(DEVICE, DEVICE_IFACE, "ActiveJob"),
                 lambda active: active == "/")
        [path] = daemon.call(DEVICE, DEVICE_IFACE, "Stage", "as", "1", row["id"])
        finish_job(daemon, path)
        [staged] = json.loads(state.read_text())["LibraryLinks"].values()
        before = {path: path.read_bytes() for path in library.rglob("*.mp3")}
        [path] = daemon.call(DEVICE, DEVICE_IFACE, "SaveToLibrary", "ass", "1",
                             staged["path"], str(library))
        finish_job(daemon, path)
        assert {path: path.read_bytes() for path in library.rglob("*.mp3")} == before
        assert songs(daemon)[0]["id"] == row["id"]

        new_item = staging / "Music/Genuine import.mp3"
        subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i",
                        "sine=frequency=700:duration=0.3", "-metadata", "title=Genuine import",
                        new_item], check=True, timeout=30)
        [path] = daemon.call(DEVICE, DEVICE_IFACE, "SaveToLibrary", "ass", "1",
                             "Music/Genuine import.mp3", str(library))
        finish_job(daemon, path)
        assert len(list(library.rglob("*.mp3"))) == len(before) + 1


if __name__ == "__main__":
    test_exclusions(sys.argv[1])
    test_trash(sys.argv[1])
    if root := os.environ.get("IPUT_TEST_TRASHLESS_VOLUME"):
        test_trashless_volume(sys.argv[1], root)
    test_save(sys.argv[1])
