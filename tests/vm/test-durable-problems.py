# SPDX-License-Identifier: GPL-3.0-or-later
"""Opt-in D-Bus regression against real iputd and a guarded, seeded MOCKIPOD.

Run only through the fixture harness: a private profile and bus, a verified
copy of the original iPod_Control, and restoration/unmount on all exits.
"""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
from contextlib import contextmanager


SERVICE = "org.iput.IPut1"
ROOT = "/org/iput/IPut1"
GUID = "000A270021397D25"
DEVICE = f"{ROOT}/devices/{GUID}"
DEVICE_IFACE = SERVICE + ".Device1"
JOB_IFACE = SERVICE + ".Job1"
REASON = "Cannot identify a readable MP3 or AAC/M4A container"


def command(*args):
    return subprocess.check_output(args, text=True, timeout=10).strip()


def dbus(*args):
    return json.loads(command("busctl", "--user", "--json=short", "--auto-start=no", *args))["data"]


def call(path, interface, method, *args):
    return dbus("call", SERVICE, path, interface, method, *args)


def properties(path, interface):
    return unpack(call(path, "org.freedesktop.DBus.Properties", "GetAll", "s", interface)[0])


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
        try:
            last = get()
        except subprocess.CalledProcessError as error:
            last = error
        else:
            if condition(last):
                return last
        time.sleep(0.1)
    raise AssertionError(f"Expected condition not reached: {last}")


def device():
    return properties(DEVICE, DEVICE_IFACE)


def wait_for_idle():
    return wait_for(device, lambda p: p["State"] == "ready" and p["ActiveJob"] == "/")


def job_paths():
    [objects] = call(ROOT, "org.freedesktop.DBus.ObjectManager", "GetManagedObjects")
    return {path for path, interfaces in objects.items() if JOB_IFACE in interfaces}


def finish_job(path, state="done", skipped=0):
    result = wait_for(lambda: properties(path, JOB_IFACE),
                      lambda p: p["State"] in {"done", "failed", "cancelled"})
    print(f"job {path}: {result['State']} {result['ErrorCode']} {result['SkippedCount']} {result['Message']}", flush=True)
    assert (result["State"], result["SkippedCount"]) == (state, skipped), result
    return result


def refresh():
    before = set(job_paths())
    call(DEVICE, DEVICE_IFACE, "ListStaging", "sa{sv}", "songs", "0")
    jobs = wait_for(lambda: set(job_paths()) - before, bool)
    assert len(jobs) == 1, jobs
    job = jobs.pop()
    assert finish_job(job)["Kind"] == "scan", job


def check(label, rows, recovery):
    p = device()
    print(f"{label}: {json.dumps({'Problems': p['Problems'], 'RecoveryAction': p['RecoveryAction'], 'CanSync': p['CanSync']})}", flush=True)
    assert p["Problems"] == rows, p["Problems"]
    assert p["RecoveryAction"] == recovery and p["CanSync"] and p["HasInitialBackup"], p


@contextmanager
def daemon(executable, log):
    with log.open("w") as output, subprocess.Popen([executable], stdout=output,
                                                      stderr=subprocess.STDOUT) as process:
        try:
            yield process.pid
        finally:
            process.terminate()
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()


def checked_media_paths(music_root, *media_paths):
    music_root = music_root.resolve(strict=True)
    resolved = tuple(path.resolve(strict=True) for path in media_paths)
    assert all(path.is_relative_to(music_root) and path.is_file() for path in resolved)
    return resolved


def run(executable, root):
    assert os.geteuid() != 0 and os.uname().nodename == "arch-iput"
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
        stored = dict(id=track_id, path=path, title=title, artist=artist, reason=REASON)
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

    with daemon(executable, root / "evidence/daemon-first.log") as first_pid:
        p = wait_for_idle()
        check("automatic Prepare", skipped, "retry-prepare")
        staging = Path(p["StagingPath"])
        denied = staging / "Music/New unreadable.mp3"
        shutil.copyfile(root / "repair.mp3", denied)
        denied.chmod(0)
        denied_reason = "Cannot read staging media for fingerprinting"
        unreadable = dict(code="UnreadableStagingItem", count=1, items=["Music/New unreadable.mp3"],
                          path=str(denied), title="New unreadable", reason=denied_reason,
                          detail=f"New unreadable: {denied_reason}")
        try:
            refresh()
            check("staging refresh", [unreadable, *skipped], "retry-prepare")
        finally:
            denied.unlink()
        refresh()
        check("staging refresh computed empty", skipped, "retry-prepare")
        assert state()["ImportSkipped"] == stored, state()

        library = root / "library"
        [scan] = call(ROOT, SERVICE, "AddLibraryFolder", "ss", str(library), "music")
        finish_job(scan)
        [rows] = call(ROOT, SERVICE, "ListLibrary", "sa{sv}", "songs", "0")
        song = next(row["id"] for row in unpack(rows) if row.get("title") == "Durable Stage")
        [stage] = call(DEVICE, DEVICE_IFACE, "Stage", "as", "2", song, "missing-library-item")
        outcome = finish_job(stage, skipped=1)
        assert outcome["Message"] == "Skipped 1: missing-library-item: Item is no longer in the library index", outcome
        check("Stage with job skip", skipped, "retry-prepare")
        [save] = call(DEVICE, DEVICE_IFACE, "SaveToLibrary", "ass", "1", "Music/Missing.mp3", str(library))
        outcome = finish_job(save, "failed", 1)
        assert outcome["ErrorCode"] == "SaveSkipped" and "Missing.mp3" in outcome["Message"], outcome
        check("Save job skip only", skipped, "retry-prepare")
        assert state()["ImportSkipped"] == stored, state()

    with daemon(executable, root / "evidence/daemon-restarted.log") as second_pid:
        assert first_pid != second_pid
        wait_for_idle()
        check("daemon restart", skipped, "retry-prepare")
        assert state()["ImportSkipped"] == stored, state()
        shutil.copyfile(root / "repair.mp3", repair_media)
        [retry] = call(DEVICE, DEVICE_IFACE, "Prepare")
        finish_job(retry, skipped=1)
        check("first Retry clears only the repaired track", [control_row], "retry-prepare")
        assert state()["ImportSkipped"] == [control_skip], state()
        shutil.copyfile(root / "good.mp3", control_media)
        [retry] = call(DEVICE, DEVICE_IFACE, "Prepare")
        finish_job(retry)
        check("successful Retry", [], "")
        assert state()["ImportSkipped"] == [], state()
        [rows] = call(DEVICE, DEVICE_IFACE, "ListStaging", "sa{sv}", "songs", "0")
        staged = {Path(row["id"]).name for row in unpack(rows)}
        assert {"00 Repair Me.mp3", "00 Control MP3.mp3"} <= staged, staged


if __name__ == "__main__":
    run(Path(sys.argv[1]).resolve(strict=True), Path(sys.argv[2]).resolve(strict=True))
