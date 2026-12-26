# SPDX-License-Identifier: GPL-3.0-or-later
"""The CLI and Settings choices reach the real daemon and persist after restart."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from daemon_launch import DEVICE_INTERFACE, ROOT, launch_daemon

GUID = "000A27000000F00D"
DEVICE = f"{ROOT}/devices/{GUID}"


def write_json(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value))


def run_client(arguments, expected=0):
    result = subprocess.run(arguments, capture_output=True, text=True, timeout=60)
    assert result.returncode == expected, (arguments, result.returncode, result.stdout, result.stderr)
    print(result.stdout, end="")
    return result


def run(daemon_binary, cli, app, root):
    config = Path(os.environ["XDG_CONFIG_HOME"]) / "iput"
    data = Path(os.environ["XDG_DATA_HOME"]) / "iput"
    stage = root / "staging"
    write_json(config / f"devices/{GUID}.json", {"name": "Audio format test", "setupCompleted": True})
    write_json(data / f"devices/{GUID}.json", {"StagingPath": str(stage)})
    write_json(stage / ".iput/device.json", {"guid": GUID})
    expected = "aac"
    for new in ("mp3", "aac", None):
        with launch_daemon([daemon_binary], os.environ) as daemon:
            assert daemon.property(DEVICE, DEVICE_INTERFACE, "AudioFormat") == expected
            if new is None:
                continue
            run_client([cli, "audio-format", GUID, new])
            assert daemon.property(DEVICE, DEVICE_INTERFACE, "AudioFormat") == new
            for invalid in ("flac", "AAC", ""):
                result = subprocess.run([cli, "audio-format", GUID, invalid],
                                        capture_output=True, text=True, timeout=10)
                assert result.returncode != 0, result
                assert daemon.property(DEVICE, DEVICE_INTERFACE, "AudioFormat") == new
            [settings, _] = daemon.call(DEVICE, DEVICE_INTERFACE, "GetSettings")
            assert json.loads(settings)["audioFormat"] == new
            expected = new
    if app:
        with launch_daemon([daemon_binary], os.environ) as daemon:
            run_client([app, "choiceReachesDaemon"])
            assert daemon.property(DEVICE, DEVICE_INTERFACE, "AudioFormat") == "mp3"
        with launch_daemon([daemon_binary], os.environ) as daemon:
            assert daemon.property(DEVICE, DEVICE_INTERFACE, "AudioFormat") == "mp3"
    print("PASS: client choices publish AudioFormat and survive real daemon restarts")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="iput-audio-clients-") as work:
        run(sys.argv[1], sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else None, Path(work))
