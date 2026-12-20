# SPDX-License-Identifier: GPL-3.0-or-later
import json
import os
from pathlib import Path
from runpy import run_path
import select
import sys
import tempfile

from daemon_launch import DBusError, DEVICE_INTERFACE, JOB_INTERFACE, ROOT, checked_output, launch_daemon

fixture = run_path(str(Path(__file__).with_name("test-durable-problems.py")))
properties, wait_for = fixture["properties"], fixture["wait_for"]
GUID = "000A27000000F00D"
DEVICE = f"{ROOT}/devices/{GUID}"


def write_json(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value))


def wait_for_idle_exit(daemon):
    fd = os.pidfd_open(daemon.pid)
    try:
        assert select.select([fd], [], [], 30)[0], "Daemon did not exit on idle"
    finally:
        os.close(fd)


def ready_staging(daemon):
    try:
        rows, _ = daemon.call(DEVICE, DEVICE_INTERFACE, "BrowseStaging", "sa{sv}", "playlists", "0")
        return bool(rows)
    except DBusError as error:
        if "still loading" not in str(error):
            raise
        return False


def run(executable, root):
    config = Path(os.environ["XDG_CONFIG_HOME"]) / "iput"
    data = Path(os.environ["XDG_DATA_HOME"]) / "iput"
    staging = root / "staging"
    write_json(config / f"devices/{GUID}.json", {"name": "Offline", "setupCompleted": True})
    write_json(data / f"devices/{GUID}.json", {"StagingPath": str(staging)})
    write_json(staging / ".iput/device.json", {"guid": GUID})
    playlist = staging / "Playlists/Undo me.m3u8"
    playlist.parent.mkdir()
    original = b"#EXTM3U\n"
    playlist.write_bytes(original)
    env = dict(os.environ)
    with launch_daemon([executable], env) as daemon:
        wait_for(lambda: ready_staging(daemon), bool)
        [job] = daemon.call(DEVICE, DEVICE_INTERFACE, "Unstage", "as", "1",
                            str(playlist.relative_to(staging)))
        result = wait_for(lambda: properties(daemon, job, JOB_INTERFACE),
                          lambda p: p["State"] not in ("queued", "running"))
        token = result["UndoToken"]
        assert result["State"] == "done" and token and not playlist.exists(), result
        first = daemon.owner
        wait_for_idle_exit(daemon)
    with launch_daemon([executable], env) as daemon:
        assert daemon.owner != first
        wait_for(lambda: properties(daemon, DEVICE, DEVICE_INTERFACE),
                 lambda p: p["UndoToken"] == token)
        checked_output(("busctl", "--user", "--auto-start=no", "call", daemon.owner, DEVICE,
                        DEVICE_INTERFACE, "UndoUnstage", "s", token), env)
        assert playlist.read_bytes() == original
        assert not properties(daemon, DEVICE, DEVICE_INTERFACE)["UndoToken"]


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="staging-restart-") as temp:
        run(sys.argv[1], Path(temp))
