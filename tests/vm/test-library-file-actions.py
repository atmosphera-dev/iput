# SPDX-License-Identifier: GPL-3.0-or-later
"""Library file mutation contracts on a private bus with the real daemon."""

import os
from pathlib import Path
import subprocess
import sys
from runpy import run_path

from daemon_launch import ROOT, SERVICE, launch_daemon

fixture = run_path(str(Path(__file__).with_name("test-durable-problems.py")))
finish_job, unpack = (fixture[name] for name in ("finish_job", "unpack"))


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


if __name__ == "__main__":
    test_exclusions(sys.argv[1])
