# SPDX-License-Identifier: GPL-3.0-or-later
"""The real daemon publishes, validates and persists each audio format across restarts."""
import json
import os
from pathlib import Path
import sys
import tempfile

from daemon_launch import DEVICE_INTERFACE, ROOT, DBusError, launch_daemon

GUID = "000A27000000F00D"
DEVICE = f"{ROOT}/devices/{GUID}"


def write_json(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value))


def run(executable, root):
    config = Path(os.environ["XDG_CONFIG_HOME"]) / "iput"
    data = Path(os.environ["XDG_DATA_HOME"]) / "iput"
    stage = root / "staging"
    write_json(config / f"devices/{GUID}.json", {"name": "Audio format test", "setupCompleted": True})
    write_json(data / f"devices/{GUID}.json", {"StagingPath": str(stage)})
    write_json(stage / ".iput/device.json", {"guid": GUID})
    expected = "aac"
    previous_owner = None
    for new in ("mp3", "aac", None):
        with launch_daemon([executable], os.environ) as daemon:
            assert daemon.owner != previous_owner
            previous_owner = daemon.owner
            assert daemon.property(DEVICE, DEVICE_INTERFACE, "AudioFormat") == expected
            if new is None:
                continue
            [_, revision] = daemon.call(DEVICE, DEVICE_INTERFACE, "GetSettings")
            try:
                daemon.call(DEVICE, DEVICE_INTERFACE, "UpdateSettings", "ss", revision,
                            '{"audioFormat":"flac"}')
            except DBusError as error:
                assert "Invalid" in str(error), error
            else:
                raise AssertionError("Invalid audio format accepted")
            [_, revision] = daemon.call(DEVICE, DEVICE_INTERFACE, "GetSettings")
            daemon.call(DEVICE, DEVICE_INTERFACE, "UpdateSettings", "ss", revision,
                        json.dumps({"audioFormat": new}))
            assert daemon.property(DEVICE, DEVICE_INTERFACE, "AudioFormat") == new
            [settings, _] = daemon.call(DEVICE, DEVICE_INTERFACE, "GetSettings")
            assert json.loads(settings)["audioFormat"] == new
            expected = new
    print("PASS: default AAC, invalid-value rejection, MP3 and AAC survive daemon restart")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="iput-audio-format-") as work:
        run(sys.argv[1], Path(work))
