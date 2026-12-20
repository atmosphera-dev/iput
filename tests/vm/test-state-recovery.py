# SPDX-License-Identifier: GPL-3.0-or-later
"""Opt-in state recovery regression under a guarded, private MOCKIPOD runner."""

import importlib.util
import json
import os
from pathlib import Path
import shutil
import sqlite3
import sys


def run(root, src, build):
    spec = importlib.util.spec_from_file_location("helper", src / "tests/vm/test-durable-problems.py")
    h = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(h)
    assert os.uname().nodename == "arch-iput" and (root / "original-verified").is_file()
    assert os.environ["DBUS_SESSION_BUS_ADDRESS"].startswith("unix:path=" + os.environ["TMPDIR"] + "/")
    mount = Path("/run/media/tester/MOCKIPOD")
    assert h.command("findmnt", "-n", "-o", "SOURCE", "--mountpoint", mount) == "/dev/sda1"
    assert h.command("lsblk", "-dn", "-o", "SERIAL", "/dev/sda") == "MOCKIPOD0001"
    cli, executable = build / "cli/iput", build / "daemon/iputd"
    state_file = Path(os.environ["XDG_DATA_HOME"]) / "iput/devices" / (h.GUID + ".json")
    last_good = state_file.with_suffix(".json.last-good")
    backups = Path(os.environ["XDG_DATA_HOME"]) / "iput/backups" / h.GUID
    journals = {"PendingPublication", "PendingRestore", "Retired"}
    reason = "iPut's records for this iPod were damaged and the iPod does not check out; restore a backup."
    failures = []

    def check(name, condition):
        print(name, "PASS" if condition else "FAIL", flush=True)
        if not condition:
            failures.append(name)

    def state():
        return json.loads(state_file.read_bytes())

    def action(cmd, *args):
        print(h.command(cli, cmd, h.GUID, *args))

    def props(daemon, label, expected, recovery, sync):
        p = h.wait_for(lambda: h.device(daemon),
                       lambda p: p["State"] == expected and p["ActiveJob"] == "/")
        print(label, {k: p[k] for k in ("State", "CanSync", "RecoveryAction", "Problems")})
        assert (p["RecoveryAction"], p["CanSync"]) == (recovery, sync), p
        return p

    def daemon_log(name):
        return h.logged_daemon(executable, root / "evidence" / (name + ".log"))

    sentinel = mount / "iPod_Control/Music/F00/recovery-marker.mp3"
    sentinel.parent.mkdir(exist_ok=True, parents=True)
    sentinel.write_bytes(b"file named by the inherited journal")
    with daemon_log("seed") as daemon:
        p = props(daemon, "Initial Prepare", "ready", "", True)
        initial = state()["InitialBackup"]
        staging = Path(p["StagingPath"])
        (staging / "Music").mkdir(exist_ok=True)
        shutil.copyfile(root / "A.mp3", staging / "Music/Recovery.mp3")
        action("sync")
        before = set(backups.iterdir())
        action("backup")
        [selected] = set(backups.iterdir()) - before
        sidecar = selected / "iput-state.json"
        snapshot = json.loads(sidecar.read_bytes()) if sidecar.is_file() else {}
        expected_last_sync = state()["LastSync"]
        check("requestedFullBackupCapturesSyncRecords",
              snapshot.get("deviceState", {}).get("LastSync") == expected_last_sync
              and bool(snapshot.get("lastSync")))
        readback = h.command(root / "read-ipod", mount)
        print(readback)
        [track] = [row.split("\t") for row in readback.splitlines() if row.startswith("track\t")]
        media = Path(track[3])
        assert media.is_relative_to(mount / "iPod_Control/Music") and media.is_file()
    good = state()
    inherited = {
        "PendingRestore": {"verified": True, "scope": "full", "backup": initial},
        "PendingPublication": {"snapshot": initial.removesuffix("-initial"), "created": {}},
        "Retired": {},
    }
    from hashlib import sha256
    rel = str(sentinel.relative_to(mount))
    snap = inherited["PendingPublication"]["snapshot"]
    inherited["PendingPublication"]["created"][rel] = {
        "path": rel, "sha256": sha256(sentinel.read_bytes()).hexdigest(), "state": "published",
        "partial": f"{rel}.iput-{snap}-0123456789abcdef.partial",
    }

    def damage():
        last_good.write_text(json.dumps(good | inherited))
        state_file.write_bytes(b'{"damaged":')

    # Start without the VM-only device recognition rule so startup runs the
    # disconnected staging Refresh before any Prepare. Restore the rule before
    # the second process starts; the product has no test bypass.
    rule = Path("/etc/iput/devices.d/90-iput-mockipod.conf")
    parked = rule.with_suffix(".conf.state-recovery-test")
    rule_bytes = rule.read_bytes()
    assert not parked.exists()
    damage()
    h.command("sudo", "-n", "mv", rule, parked)
    try:
        with daemon_log("disconnected-refresh") as daemon:
            first_pid = daemon.pid
            p = h.wait_for(lambda: h.device(daemon), lambda p: p["State"] == "disconnected" and p["ActiveJob"] == "/"
                           and state_file.read_bytes().rstrip().endswith(b"}"))
            assert not p["CanSync"] and state()["StateRecovered"] is True
            assert all(state()[key] == inherited[key] for key in journals)
            print("Offline Refresh saved recovered state in iputd", first_pid)
    finally:
        h.command("sudo", "-n", "mv", parked, rule)
    assert rule.read_bytes() == rule_bytes

    with daemon_log("after-restart") as daemon:
        assert first_pid != daemon.pid
        props(daemon, f"Prepare after real restart (iputd {daemon.pid})", "ready", "", True)
        assert not (journals | {"StateRecovered"}) & state().keys()
        assert sentinel.is_file()

    for fault in ("partial", "missing-media"):
        damage()
        if fault == "partial":
            partial = media.with_suffix(media.suffix + ".iput-test.partial")
            partial.write_bytes(b"interrupted")
        else:
            media.unlink()
        with daemon_log(fault) as daemon:
            p = props(daemon, f"Failed Prepare ({fault})", "problem", "restore", False)
            assert any(r.get("detail") == reason for r in p["Problems"])
            assert sentinel.is_file()
            before = set(backups.iterdir())
            action("restore", selected.name)
            if fault == "partial":
                [safety] = set(backups.iterdir()) - before
                safety_state = safety / "iput-state.json"
                check("restoreSafetyBackupCapturesSyncRecords",
                      safety_state.is_file() and
                      json.loads(safety_state.read_bytes()) == snapshot)
            p = props(daemon, f"Fresh Restore ({fault})", "ready", "retry-prepare", False)
            assert not p["HasInitialBackup"] and not p["Problems"]
            assert not (journals | {"StateRecovered"}) & state().keys()
            for path in (sentinel, media, mount / "iPod_Control/iTunes/iTunesDB"):
                assert path.read_bytes() == (selected / path.relative_to(mount)).read_bytes(), path
            if fault == "partial":
                assert not partial.exists()
            [job] = daemon.call(h.DEVICE, h.DEVICE_IFACE, "Prepare")
            h.finish_job(daemon, job)
            props(daemon, f"Prepare after Restore ({fault})", "ready", "", True)

    damage()
    partial = media.with_suffix(media.suffix + ".iput-test.partial")
    partial.write_bytes(b"interrupted")
    with daemon_log("fresh-after-recovery") as daemon:
        props(daemon, "Failed Prepare before fresh Restore", "problem", "restore", False)
        # The safety backup reads the existing records. Hold a competing writer
        # to make only record application (BEGIN IMMEDIATE) fail after verification.
        with sqlite3.connect(staging / ".iput/state.db") as records:
            records.execute("BEGIN IMMEDIATE")
            [job] = daemon.call(h.DEVICE, h.DEVICE_IFACE, "Restore", "s", selected.name)
            outcome = h.finish_job(daemon, job, "failed")
            assert "locked" in outcome["Message"], outcome
        p = props(daemon, "Fresh verified Restore still requires recovery", "problem", "restore", False)
        retained = state()
        assert retained["PendingRestore"] == {"backup": selected.name, "scope": "full", "verified": True}
        check("freshRestoreDropsInheritedJournalsBeforeRecordApplication",
              "StateRecovered" not in retained and not ({"PendingPublication", "Retired"} & retained.keys())
              and not p["CanSync"])
        [job] = daemon.call(h.DEVICE, h.DEVICE_IFACE, "Prepare")
        h.finish_job(daemon, job)
        props(daemon, "Prepare completes the trusted Restore", "ready", "", True)
        check("prepareResumesFreshRestoreRecords", state().get("LastSync") == expected_last_sync
              and "PendingRestore" not in state())

        # The mounted bytes are from selected (A); its verified journal has not
        # applied the saved records yet. The next request is for initial (B).
        pending = state()
        pending["LastSync"] = "1"
        pending["PendingRestore"] = {"backup": selected.name, "scope": "full", "verified": True}
        state_file.write_text(json.dumps(pending))
        before = set(backups.iterdir())
        action("restore", initial)
        database = Path("iPod_Control/iTunes/iTunesDB")
        check("restoreAnotherBackupAfterPendingVerifiedRestore",
              (mount / database).read_bytes() == (backups / initial / database).read_bytes()
              and not media.exists() and "PendingRestore" not in state())
        after = set(backups.iterdir()) - before
        check("pendingRestoreRecordsAppliedBeforeRequestedBackup",
              len(after) == 1 and all(
                  (p / "iput-state.json").is_file() and
                  json.loads((p / "iput-state.json").read_bytes())["deviceState"]["LastSync"] == expected_last_sync
                  for p in after))

    assert not failures, failures


if __name__ == "__main__":
    run(*(Path(arg) for arg in sys.argv[1:]))
