# SPDX-License-Identifier: GPL-3.0-or-later
"""Stage separate video conversions on two devices of one private daemon."""

import json
import os
from pathlib import Path
from runpy import run_path
import shlex
import shutil
import subprocess
import sys
import tempfile

from daemon_launch import DEVICE_INTERFACE, JOB_INTERFACE, ROOT, SERVICE, checked_output, launch_daemon

fixture = run_path(str(Path(__file__).with_name("test-durable-problems.py")))
properties, unpack, wait_for = (fixture[name] for name in ("properties", "unpack", "wait_for"))
JOB_IFACE = JOB_INTERFACE
DEVICE_IFACE = DEVICE_INTERFACE


def write_json(path, content):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(content))


def create_device(profile, staging, guid):
    write_json(staging / ".iput/device.json", dict(guid=guid, model="", serial=""))
    (staging / "Music").mkdir()
    write_json(profile[0] / f"devices/{guid}.json", dict(name=staging.name, setupCompleted=True))
    write_json(profile[1] / f"devices/{guid}.json", {"StagingPath": str(staging)})
    return f"{ROOT}/devices/{guid}"


def create_video(ffmpeg, output, frequency):
    subprocess.run([ffmpeg, "-nostdin", "-v", "error", "-f", "lavfi", "-i",
                    "testsrc2=s=96x64:r=25:d=1", "-f", "lavfi", "-i",
                    f"sine=frequency={frequency}:duration=1", "-c:v", "libx264", "-c:a",
                    "aac", str(output)], check=True, timeout=30)


def install_fake_encoder(path, real, first, events, release):
    quote = lambda value: shlex.quote(str(value))
    path.write_text(f"""#!/bin/bash
set -u
for arg in "$@"; do
    if [[ $arg == -progress ]]; then
        side=second
        for value in "$@"; do
            if [[ $value == {quote(first)} ]]; then side=first; fi
            if [[ $value == /proc/*/fd/* && $(readlink -f -- "$value") == {quote(first)} ]]; then side=first; fi
        done
        printf 'start %s\\n' "$side" >> {quote(events)}
        if [[ $side == first ]]; then
            while [[ ! -e {quote(release)} ]]; do sleep .05; done
        fi
        {quote(real)} "$@"
        rc=$?
        printf 'end %s\\n' "$side" >> {quote(events)}
        exit "$rc"
    fi
done
exec {quote(real)} "$@"
""")
    path.chmod(0o700)


def indexed_videos(daemon):
    [rows] = daemon.call(ROOT, SERVICE, "ListLibrary", "sa{sv}", "music-videos", "0")
    return unpack(rows)


def cancel_job(owner, path, env):
    checked_output(("busctl", "--user", "--auto-start=no", "call", owner, path, JOB_IFACE,
                    "Cancel"), env)


def run(program, root):
    profile = [Path(os.environ[key]) / "iput" for key in ("XDG_CONFIG_HOME", "XDG_DATA_HOME")]
    devices = [create_device(profile, root / f"staging-{i}", f"000A27000000F0{i:02d}")
               for i in (1, 2)]
    library = root / "library"
    library.mkdir()
    videos = [library / name for name in ("one.mkv", "two.mkv")]
    real = shutil.which("ffmpeg")
    assert real
    for video, frequency in zip(videos, (440, 880)):
        create_video(real, video, frequency)
    write_json(profile[0] / "settings.json", {"conversion": {"renderNode": ""},
               "libraryFolders": [{"path": str(library), "kind": "music-videos"}]})
    tools = root / "bin"
    tools.mkdir()
    events, release = (root / name for name in ("events", "release"))
    events.touch()
    install_fake_encoder(tools / "ffmpeg", real, videos[0], events, release)
    env = dict(os.environ, PATH=f"{tools}:{os.environ['PATH']}")
    with launch_daemon([program], env) as daemon:
        wait_for(lambda: indexed_videos(daemon), lambda rows: len(rows) == 2)
        for device in devices:
            wait_for(lambda: properties(daemon, device, DEVICE_IFACE),
                     lambda p: p["ActiveJob"] == "/")

        def stage(index):
            [job] = daemon.call(devices[index], DEVICE_IFACE, "StagePaths", "as", "1",
                                str(videos[index]))
            return job

        def finish(job):
            return wait_for(lambda: properties(daemon, job, JOB_IFACE),
                            lambda p: p["State"] in ("done", "failed", "cancelled"))

        first = stage(0)
        try:
            assert wait_for(events.read_text, lambda text: "start first\n" in text) == "start first\n"
            second = stage(1)
            wait_for(lambda: properties(daemon, second, JOB_IFACE),
                     lambda p: p["ProgressText"].startswith("Waiting for media work"))
            cancel_job(daemon.owner, second, env)
            cancelled = finish(second)
            assert cancelled["State"] == "cancelled", cancelled
            assert events.read_text() == "start first\n"
        finally:
            release.touch()
        completed = finish(first)
        assert completed["State"] == "done" and not completed["SkippedCount"], completed
        completed = finish(stage(1))
        assert completed["State"] == "done" and not completed["SkippedCount"], completed
        assert events.read_text().splitlines() == ["start first", "end first", "start second",
                                                  "end second"], events.read_text()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="media-work-gate-") as temp:
        run(sys.argv[1], Path(temp))
