# SPDX-License-Identifier: GPL-3.0-or-later
"""Owner-verified daemon lifecycle and waits on an isolated test bus."""

import argparse
import json
import os
import selectors
import subprocess
import sys
from contextlib import contextmanager
from time import monotonic


# Isolated CTest injects these. Standalone VM runs source dbus/iput-test-dbus.env
# from their build directory before invoking the harness.
SERVICE = os.environ["IPUT_TEST_DBUS_SERVICE"]
ROOT = os.environ["IPUT_TEST_DBUS_ROOT"]
DEVICE_INTERFACE = os.environ["IPUT_TEST_DBUS_DEVICE"]
JOB_INTERFACE = os.environ["IPUT_TEST_DBUS_JOB"]
BUS = "org.freedesktop.DBus"
BUS_PATH = "/org/freedesktop/DBus"
TIMEOUT = 45
PROPERTIES = "org.freedesktop.DBus.Properties"
OWNER_CHANGED = f"type=signal,sender={BUS},member=NameOwnerChanged,arg0={SERVICE}"
LIBRARY_CHANGED = f"type=signal,path={ROOT},interface={SERVICE},member=LibraryChanged"


class DBusError(RuntimeError):
    pass


def checked_output(args, env, timeout=10):
    result = subprocess.run(args, env=env, capture_output=True, text=True, timeout=timeout)
    if result.returncode:
        raise DBusError(f"{args}: {result.stderr.strip() or result.stdout.strip()}")
    return result.stdout


def bus_call(env, destination, path, interface, method, *args):
    output = checked_output(("busctl", "--user", "--json=short", "--auto-start=no",
                             "call", destination, path, interface, method, *args), env)
    return json.loads(output)["data"]


def bus_property(env, owner, path, interface, name):
    [value] = bus_call(env, owner, path, PROPERTIES, "Get", "ss", interface, name)
    return value["data"]


def current_owner(env):
    [present] = bus_call(env, BUS, BUS_PATH, BUS, "NameHasOwner", "s", SERVICE)
    if not present:
        return None
    [owner] = bus_call(env, BUS, BUS_PATH, BUS, "GetNameOwner", "s", SERVICE)
    return owner


def next_event(events, deadline, detail):
    ready = events.select(max(0, deadline - monotonic()))
    if not ready:
        raise TimeoutError(detail)
    for key, _ in ready:
        if key.data == "child":
            raise RuntimeError(f"Daemon exited before readiness: {detail}")
        data = os.read(key.fd, 65536)
        if not data:
            raise RuntimeError(f"D-Bus monitor exited: {detail}")
        return data


@contextmanager
def watch_bus(env, *matches):
    # Subscribe before making the first query, so a publication between the query
    # and the wait cannot be lost. The messages only wake the predicate checks.
    matches = tuple(f"--match={match}" for match in matches)
    with subprocess.Popen(("stdbuf", "-oL", "busctl", "--user", "--no-pager", *matches,
                           "monitor"), env=env, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT) as monitor, selectors.DefaultSelector() as events:
        events.register(monitor.stdout, selectors.EVENT_READ)
        try:
            deadline = monotonic() + TIMEOUT
            started = b""
            while b"\n" not in started:
                started += next_event(events, deadline, "D-Bus monitor did not subscribe")
            if not started.startswith(b"Monitoring bus message stream.\n"):
                raise DBusError(started.decode(errors="replace").strip())
            yield events
        finally:
            monitor.terminate()


class LaunchedDaemon:
    def __init__(self, process, env, events):
        self._process = process
        self._env = env
        self._events = events
        self.owner = None

    @property
    def pid(self):
        return self._process.pid

    def call(self, path, interface, method, *args):
        return bus_call(self._env, self.owner, path, interface, method, *args)

    def property(self, path, interface, name):
        return bus_property(self._env, self.owner, path, interface, name)

    def stop(self):
        self._process.terminate()
        try:
            self._process.wait(timeout=TIMEOUT)
        except subprocess.TimeoutExpired:
            self._process.kill()
            self._process.wait()
            raise
        if self.owner is not None:
            deadline = monotonic() + TIMEOUT
            while (owner := current_owner(self._env)) is not None:
                next_event(self._events, deadline, f"{SERVICE} not released (owner: {owner})")


def await_readiness(daemon, env, events, library_view):
    deadline = monotonic() + TIMEOUT
    while True:
        owner = current_owner(env)
        if owner is not None:
            [pid] = bus_call(env, BUS, BUS_PATH, BUS, "GetConnectionUnixProcessID", "s", owner)
            if pid == daemon.pid:
                daemon.owner = owner
                break
        next_event(events, deadline, f"PID {daemon.pid} did not acquire {SERVICE} (owner: {owner})")
    while True:
        try:
            # gdbus retains the remote error name, unlike busctl's error output.
            checked_output(("gdbus", "call", "--session", "--dest", owner, "--object-path", ROOT,
                            "--method", f"{SERVICE}.BrowseLibrary", library_view, "{}"), env)
        except DBusError as error:
            if f"GDBus.Error:{SERVICE}.Error.NotReady:" not in str(error):
                raise
            next_event(events, deadline, str(error))
        else:
            return


@contextmanager
def launch_daemon(args, env, *, output=None, library_view="folders"):
    env = dict(env, LC_ALL="C")  # busctl's subscription acknowledgment is localized.
    with watch_bus(env, OWNER_CHANGED, LIBRARY_CHANGED) as events, subprocess.Popen(
            args, env=env, stdout=output, stderr=subprocess.STDOUT) as process:
        daemon = LaunchedDaemon(process, env, events)
        try:
            pid_fd = os.pidfd_open(process.pid)
            try:
                events.register(pid_fd, selectors.EVENT_READ, "child")
                try:
                    await_readiness(daemon, env, events, library_view)
                finally:
                    events.unregister(pid_fd)
            finally:
                os.close(pid_fd)
            yield daemon
        finally:
            daemon.stop()


def wait_property(env, owner, path, interface, name, expected):
    changes = (f"type=signal,sender={owner},path={path},interface={PROPERTIES},"
               f"member=PropertiesChanged,arg0={interface}")
    with watch_bus(env, OWNER_CHANGED, changes) as events:
        deadline = monotonic() + TIMEOUT
        while (value := bus_property(env, owner, path, interface, name)) != expected:
            next_event(events, deadline,
                       f"{owner} {path} {interface}.{name}: expected {expected!r}, got {value!r}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    launch = commands.add_parser("launch")
    launch.add_argument("library_view")
    launch.add_argument("daemon", nargs=argparse.REMAINDER)
    wait = commands.add_parser("wait-property")
    for arg in ("owner", "path", "interface", "property", "expected"):
        wait.add_argument(arg)
    args = parser.parse_args()
    env = dict(os.environ, LC_ALL="C")
    if args.command == "launch":
        with launch_daemon(args.daemon, env, output=sys.stderr,
                           library_view=args.library_view) as daemon:
            print(daemon.owner, flush=True)
            sys.stdin.readline()  # A stop request or the shell closing its pipe.
    else:
        wait_property(env, args.owner, args.path, args.interface, args.property, args.expected)


if __name__ == "__main__":
    main()
