# SPDX-License-Identifier: GPL-3.0-or-later
"""Opt-in D-Bus regression against real iputd and a guarded, seeded MOCKIPOD.

Run only through the fixture harness: a private profile and bus, a verified
copy of the original iPod_Control, and restoration/unmount on all exits.
"""

import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import time
import uuid
from contextlib import contextmanager
from functools import partial

from daemon_launch import DEVICE_INTERFACE as DEVICE_IFACE
from daemon_launch import JOB_INTERFACE as JOB_IFACE
from daemon_launch import ROOT, SERVICE, launch_daemon


GUID = "000A270021397D25"
DEVICE = f"{ROOT}/devices/{GUID}"
REASON = "Cannot identify a readable MP3 or AAC/M4A container"


def command(*args):
    return subprocess.check_output(args, text=True, timeout=10).strip()


def properties(daemon, path, interface):
    return unpack(daemon.call(path, "org.freedesktop.DBus.Properties", "GetAll", "s", interface)[0])


def unpack(value):
    if isinstance(value, dict):
        if set(value) == {"type", "data"}:
            return unpack(value["data"])
        return {key: unpack(item) for key, item in value.items()}
    if isinstance(value, list):
        return [unpack(item) for item in value]
    return value


def wait_for(get, condition):
    deadline = time.monotonic() + 45
    last = None
    while time.monotonic() < deadline:
        last = get()
        if condition(last):
            return last
        time.sleep(0.1)
    raise AssertionError(f"Expected condition not reached: {last}")


def device(daemon):
    return properties(daemon, DEVICE, DEVICE_IFACE)


def wait_for_idle(daemon):
    return wait_for(partial(device, daemon), lambda p: p["State"] == "ready" and p["ActiveJob"] == "/")


def job_paths(daemon):
    [objects] = daemon.call(ROOT, "org.freedesktop.DBus.ObjectManager", "GetManagedObjects")
    return {path for path, interfaces in objects.items() if JOB_IFACE in interfaces}


def finish_job(daemon, path, state="done", skipped=0):
    result = wait_for(lambda: properties(daemon, path, JOB_IFACE),
                      lambda p: p["State"] in {"done", "failed", "cancelled"})
    print(f"job {path}: {result['State']} {result['ErrorCode']} {result['SkippedCount']} {result['Message']}", flush=True)
    assert (result["State"], result["SkippedCount"]) == (state, skipped), result
    return result


def refresh(daemon):
    before = set(job_paths(daemon))
    daemon.call(DEVICE, DEVICE_IFACE, "ListStaging", "sa{sv}", "songs", "0")
    jobs = wait_for(lambda: set(job_paths(daemon)) - before, bool)
    assert len(jobs) == 1, jobs
    job = jobs.pop()
    assert finish_job(daemon, job)["Kind"] == "scan", job


JOB_SKIP_CODES = ("StageSkipped", "SaveSkipped", "DeviceAdmissionSkipped")


def check(daemon, label, rows, recovery):
    """Compares the other rows without their `job`; returns the job skip rows by code."""
    p = device(daemon)
    print(f"{label}: {json.dumps({'Problems': p['Problems'], 'RecoveryAction': p['RecoveryAction'], 'CanSync': p['CanSync']})}", flush=True)
    others = [{key: value for key, value in row.items() if key != "job"}
              for row in p["Problems"] if row["code"] not in JOB_SKIP_CODES]
    assert others == rows, p["Problems"]
    assert p["RecoveryAction"] == recovery and p["CanSync"] and p["HasInitialBackup"], p
    job_skips = {}
    for row in p["Problems"]:
        if row["code"] in JOB_SKIP_CODES:
            job_skips.setdefault(row["code"], []).append(row)
    return job_skips, p["Problems"]


@contextmanager
def logged_daemon(executable, log):
    env = dict(os.environ, QT_FORCE_STDERR_LOGGING="1")
    with log.open("w") as output, launch_daemon([executable], env, output=output) as daemon:
        yield daemon


def checked_media_paths(music_root, *media_paths):
    music_root = music_root.resolve(strict=True)
    resolved = tuple(path.resolve(strict=True) for path in media_paths)
    assert all(path.is_relative_to(music_root) and path.is_file() for path in resolved)
    return resolved


def install_probe_marker(root):
    """Fail only for the two deliberately corrupt fixture tracks, including backup copies."""
    marker = "IPUT-STDERR-MARKER-" + str(uuid.uuid4())
    real = shutil.which("ffprobe")
    assert real
    directory = root / "marker-tools"
    directory.mkdir()
    probe = directory / "ffprobe"
    probe.write_text(f"""#!/bin/bash
if cmp -s -- "${{!#}}" {shlex.quote(str(root / 'bad.mp3'))}; then
    while [[ -e {shlex.quote(str(root / 'hold-probe'))} ]]; do sleep .1; done
    printf '%s\\n' {shlex.quote(marker)} >&2
    exit 1
fi
exec {shlex.quote(real)} "$@"
""")
    probe.chmod(0o700)
    os.environ["PATH"] = f"{directory}:{os.environ['PATH']}"
    return marker


@contextmanager
def hold_corrupt_probe(root):
    hold = root / "hold-probe"
    hold.touch()
    try:
        yield lambda: hold.unlink(missing_ok=True)
    finally:
        hold.unlink(missing_ok=True)


def check_classified_skips_before_reprobe(daemon, expected, log, marker):
    rows = device(daemon)["Problems"]
    imports = [row for row in rows if row["code"] == "ImportSkipped"]
    assert imports == expected, imports
    assert marker not in log.read_text(), "The restart check must precede a completed corrupt probe"
    print("classified skips republished before reprobe", flush=True)


def run(executable, root):
    # Only the project VMs carry the guarded MOCKIPOD emulator.
    assert os.geteuid() != 0 and os.uname().nodename in {"arch-iput", "arch-iput-2"}
    assert os.environ["DBUS_SESSION_BUS_ADDRESS"].startswith("unix:path=" + os.environ["TMPDIR"] + "/")
    assert root.parent == Path("/home/tester/iput") and (root / "original-verified").exists()
    assert command("lsblk", "-dn", "-o", "LABEL", "/dev/sda1") == "MOCKIPOD"
    assert command("lsblk", "-dn", "-o", "SERIAL", "/dev/sda") == "MOCKIPOD0001"
    mount = Path("/run/media/tester/MOCKIPOD")
    assert command("findmnt", "-n", "-o", "SOURCE", "--mountpoint", mount) == "/dev/sda1"
    tracks = [line.split("\t") for line in (root / "evidence/device-rows.log").read_text().splitlines()]
    def import_row(title):
        [(_, track_id, _, path)] = [r for r in tracks if r[:1] == ["track"] and r[2] == title]
        media = Path(path)
        artist = "Fixture Artist"
        name = f"{title} / {artist}"
        stored = dict(id=track_id, path=path, title=title, artist=artist, reason=REASON,
                      kind="music-unreadable")
        row = dict(code="ImportSkipped", count=1, items=[track_id], title=name,
                   path=path, reason=REASON, detail=f"{name}: {REASON}")
        return media, stored, row

    repair_media, repair_skip, repair_row = import_row("Repair Me")
    control_media, control_skip, control_row = import_row("Control MP3")
    repair_media, control_media = checked_media_paths(
        mount / "iPod_Control/Music", repair_media, control_media)
    shutil.copyfile(root / "bad.mp3", control_media)
    stored, skipped = zip(*sorted([(repair_skip, repair_row), (control_skip, control_row)],
                                  key=lambda item: int(item[0]["id"])))
    stored, skipped = list(stored), list(skipped)
    state_path = Path(os.environ["XDG_DATA_HOME"]) / "iput/devices" / f"{GUID}.json"
    state = lambda: json.loads(state_path.read_text())
    marker = install_probe_marker(root)

    first_log = root / "evidence/daemon-first.log"
    with logged_daemon(executable, first_log) as daemon:
        first_pid = daemon.pid
        p = wait_for_idle(daemon)
        _, problems = check(daemon, "automatic Prepare", skipped, "retry-prepare")
        prepare_jobs = {row.get("job") for row in problems if row["code"] == "ImportSkipped"}
        assert len(prepare_jobs) == 1 and next(iter(prepare_jobs)), problems
        for row in skipped:
            assert any("Prepare " + row["items"][0] in line and marker in line
                       for line in first_log.read_text().splitlines()), first_log.read_text()
        assert marker not in state_path.read_text()
        for path in job_paths(daemon):
            assert marker not in json.dumps(properties(daemon, path, JOB_IFACE))
        print("marker guard: Prepare rows, persisted JSON, job messages and daemon log passed", flush=True)
        staging = Path(p["StagingPath"])
        denied = staging / "Music/New unreadable.mp3"
        shutil.copyfile(root / "repair.mp3", denied)
        denied.chmod(0)
        denied_reason = "Cannot read staging media for fingerprinting"
        unreadable = dict(code="UnreadableStagingItem", count=1, items=["Music/New unreadable.mp3"],
                          path=str(denied), title="New unreadable", reason=denied_reason,
                          detail=f"New unreadable: {denied_reason}")
        try:
            refresh(daemon)
            check(daemon, "staging refresh", [unreadable, *skipped], "retry-prepare")
        finally:
            denied.unlink()
        refresh(daemon)
        check(daemon, "staging refresh computed empty", skipped, "retry-prepare")
        assert state()["ImportSkipped"] == stored, state()

        library = root / "library"
        [scan] = daemon.call(ROOT, SERVICE, "AddLibraryFolder", "ss", str(library), "music")
        finish_job(daemon, scan)
        [rows] = daemon.call(ROOT, SERVICE, "ListLibrary", "sa{sv}", "songs", "0")
        song = next(row["id"] for row in unpack(rows) if row.get("title") == "Durable Stage")
        [stage] = daemon.call(DEVICE, DEVICE_IFACE, "Stage", "as", "2", song, "missing-library-item")
        outcome = finish_job(daemon, stage, skipped=1)
        assert outcome["Message"] == "Skipped 1: missing-library-item: Item is no longer in the library index", outcome
        job_skips, _ = check(daemon, "Stage with job skip", skipped, "retry-prepare")
        assert [row["job"] for row in job_skips["StageSkipped"]] == [stage], job_skips
        [save] = daemon.call(DEVICE, DEVICE_IFACE, "SaveToLibrary", "ass", "1", "Music/Missing.mp3", str(library))
        outcome = finish_job(daemon, save, "failed", 1)
        assert outcome["ErrorCode"] == "SaveSkipped" and "Missing.mp3" in outcome["Message"], outcome
        job_skips, _ = check(daemon, "Save job skip only", skipped, "retry-prepare")
        assert [row["job"] for row in job_skips["SaveSkipped"]] == [save], job_skips
        assert [row["job"] for row in job_skips["StageSkipped"]] == [stage], job_skips
        assert state()["ImportSkipped"] == stored, state()

    restarted_log = root / "evidence/daemon-restarted.log"
    with hold_corrupt_probe(root) as resume_probe, logged_daemon(executable, restarted_log) as daemon:
        assert first_pid != daemon.pid
        try:
            check_classified_skips_before_reprobe(daemon, skipped, restarted_log, marker)
        finally:
            resume_probe()
        wait_for_idle(daemon)
        check(daemon, "daemon restart", skipped, "retry-prepare")
        assert state()["ImportSkipped"] == stored, state()
        shutil.copyfile(root / "repair.mp3", repair_media)
        [retry] = daemon.call(DEVICE, DEVICE_IFACE, "Prepare")
        finish_job(daemon, retry, skipped=1)
        check(daemon, "first Retry clears only the repaired track", [control_row], "retry-prepare")
        assert state()["ImportSkipped"] == [control_skip], state()
        shutil.copyfile(root / "good.mp3", control_media)
        [retry] = daemon.call(DEVICE, DEVICE_IFACE, "Prepare")
        finish_job(daemon, retry)
        check(daemon, "successful Retry", [], "")
        assert state()["ImportSkipped"] == [], state()
        [rows] = daemon.call(DEVICE, DEVICE_IFACE, "ListStaging", "sa{sv}", "songs", "0")
        staged = {Path(row["id"]).name for row in unpack(rows)}
        assert {"00 Repair Me.mp3", "00 Control MP3.mp3"} <= staged, staged


if __name__ == "__main__":
    run(Path(sys.argv[1]).resolve(strict=True), Path(sys.argv[2]).resolve(strict=True))
