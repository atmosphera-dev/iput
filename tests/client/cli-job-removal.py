# SPDX-License-Identifier: GPL-3.0-or-later
"""Drive both GetAll/removal orderings through real CLI stdout and D-Bus."""

import os
from pathlib import Path
import selectors
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "vm"))
from daemon_launch import ROOT, launch_daemon


def check_removal(cli, fake, order):
    guid = "000A270021000001"
    job = f"{ROOT}/jobs/1"
    with launch_daemon([fake, "--job-removal-order", order], os.environ) as daemon:
        args = [cli, "stage", guid, "song:test"]
        with subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as client:
            try:
                if order == "after":
                    # The progress line acknowledges the running GetAll was applied
                    # before we let the fake remove the job. A timeout is only a ceiling.
                    with selectors.DefaultSelector() as events:
                        events.register(client.stdout, selectors.EVENT_READ)
                        assert events.select(5), "CLI did not observe the running job"
                    line = client.stdout.readline().decode().rstrip("\n")
                    assert line == f"{job} Waiting for removal", line
                    print(line, flush=True)
                    assert daemon.call(job, os.environ["IPUT_TEST_DBUS_JOB_REMOVAL"], "Remove") == [True]
                out, err = client.communicate(timeout=5)
            finally:
                if client.poll() is None:
                    client.kill()
            print(f"exit={client.returncode}, stdout={out!r}, stderr={err!r}")
            assert client.returncode == 1
            if order == "finished":
                assert b"Cancelled" in err and b"Finished before removal" in err
            else:
                assert err.decode().splitlines() == [
                    f"{job} finished, result unknown; check iput status before retrying"
                ]
            assert not out, "CLI applied progress after removal"


if __name__ == "__main__":
    check_removal(*sys.argv[1:])
