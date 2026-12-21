# SPDX-License-Identifier: GPL-3.0-or-later
"""Real daemon and CLI regression on isolated buses; no physical or emulated disk."""

import json
import os
from pathlib import Path
import shlex
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import uuid
from runpy import run_path

from daemon_launch import DEVICE_INTERFACE as DEVICE_IFACE
from daemon_launch import JOB_INTERFACE as JOB_IFACE
from daemon_launch import ROOT, SERVICE, launch_daemon

fixture = run_path(str(Path(__file__).with_name("test-durable-problems.py")))
properties, unpack, wait_for, job_paths = (fixture[name] for name in
                                          ("properties", "unpack", "wait_for", "job_paths"))

GUID = "000A27000000F00D"
DEVICE = f"{ROOT}/devices/{GUID}"


def write_json(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value))


def fake_tool(path, program):
    pending = path.with_suffix(".new")
    pending.write_text("#!/bin/bash\nset -eu\n" + program + "\n")
    pending.chmod(0o700)
    pending.replace(path)


def run(executable, cli, root):
    marker = "IPUT-STDERR-MARKER-" + str(uuid.uuid4())
    quote = shlex.quote
    media_tool = shutil.which("ffprobe")
    encode_tool = shutil.which("ffmpeg")
    assert media_tool and encode_tool
    config = Path(os.environ["XDG_CONFIG_HOME"]) / "iput"
    data = Path(os.environ["XDG_DATA_HOME"]) / "iput"
    library, offline, staging = [root / folder for folder in ("library", "offline", "staging")]
    library.mkdir()
    (staging / "Music").mkdir(parents=True)
    track = library / "Library.mp3"
    staged = "Music/Staged.mp3"
    def ffmpeg(*args):
        subprocess.run([encode_tool, "-nostdin", "-v", "error", *map(str, args)],
                       check=True, timeout=25)

    ffmpeg("-f", "lavfi", "-i", "sine=duration=0.3", track)
    shutil.copyfile(track, staging / staged)
    videos = root / "videos"
    videos.mkdir()
    video = videos / "Convert.mkv"
    ffmpeg("-f", "lavfi", "-i", "testsrc2=size=96x64:rate=25:duration=1", "-f", "lavfi",
           "-i", "anullsrc=r=44100:cl=stereo", "-shortest", "-c:v", "libx264", "-c:a", "aac", video)
    bad = library / "Bad.mp3"
    bad.write_bytes(b"invalid media")
    (library / "Legacy.mp3").write_bytes(b"invalid legacy media")
    write_json(staging / ".iput/device.json", dict(guid=GUID, serial="", model=""))
    write_json(config / f"devices/{GUID}.json", dict(name="Marker Test", setupCompleted=True))
    write_json(config / "settings.json", {"conversion": {"renderNode": ""}, "libraryFolders": [
        dict(path=str(folder), kind="music") for folder in (library, offline)] +
        [dict(path=str(videos), kind="music-videos")]})
    state = data / f"devices/{GUID}.json"
    write_json(state, {"StagingPath": str(staging), "ImportSkipped": [
        dict(id="7", title="Legacy track", path="/media/iPod/Music/old.mp3", reason=marker)]})

    with sqlite3.connect(data / "library.db") as sql:
        sql.executescript("""
            CREATE TABLE folders(path TEXT PRIMARY KEY, video_kind INTEGER NOT NULL,
                available INTEGER NOT NULL, volume_root TEXT NOT NULL, scan_policy_key TEXT);
            CREATE TABLE scan_issues(folder TEXT NOT NULL, path TEXT NOT NULL, reason TEXT NOT NULL,
                uncertain INTEGER NOT NULL, walk INTEGER NOT NULL, unsupported INTEGER NOT NULL,
                generation INTEGER NOT NULL);
        """)
        for folder, uncertain in ((library, 1), (offline, 0)):
            sql.execute("INSERT INTO folders VALUES (?,1,1,'','2:old')", (str(folder),))
            sql.execute("INSERT INTO scan_issues VALUES (?,?,?,?,0,?,0)",
                        (str(folder), str(folder / "Legacy.mp3"), marker, uncertain, 1 - uncertain))

    tools = root / "bin"
    tools.mkdir()
    gate = quote(str(root / "release-scan"))
    log = root / "daemon.log"
    probe_failures = root / "probe-failures.log"
    probe_failures.touch()

    def configure_probe(phase, failures):
        cases = "|".join(quote(str(path)) for path in failures)
        fake_tool(tools / "ffprobe", f"""
if [[ ${{1:-}} == -version ]]; then printf '%s\\n' 'fixture-{phase}'; exit 0; fi
file=${{!#}}
if [[ $file == /proc/*/fd/* ]]; then file=$(readlink -f -- "$file"); fi
case "$file" in
  {quote(str(bad))}|{quote(str(library / 'Legacy.mp3'))})
    for ((attempt=0; attempt<450; ++attempt)); do
        if [[ -e {gate} ]]; then break; fi
        sleep .1
    done
    printf '%s\\n' {quote(marker)} >&2; exit 1;;
  {cases}) printf '%s\\n' "$file" >> {quote(str(probe_failures))}
    printf '%s\\n' {quote(marker)} >&2; exit 1;;
esac
exec {quote(media_tool)} "$@"
""")

    def assert_clean(res):
        assert marker not in json.dumps(res, sort_keys=True), res

    def assert_logged(operation, offset):
        delta = log.read_text()[offset:]
        assert any(operation in line and marker in line for line in delta.splitlines()), delta
        print(f"marker guard: {operation} passed", flush=True)

    def library_problems():
        return properties(daemon, ROOT, SERVICE)["LibraryProblems"]

    def device_props():
        return properties(daemon, DEVICE, DEVICE_IFACE)

    def finish(path):
        return wait_for(lambda: properties(daemon, path, JOB_IFACE),
                        lambda p: p["State"] in ("done", "failed", "cancelled"))

    def cli_output(*args):
        out = subprocess.run([cli, *args], text=True, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, timeout=20)
        assert_clean(out.stdout)
        return out

    configure_probe("scan", [root / "unused"])
    os.environ["PATH"] = f"{tools}:{os.environ['PATH']}"
    env = dict(os.environ, QT_FORCE_STDERR_LOGGING="1")
    with log.open("w") as output, launch_daemon([executable], env, output=output) as daemon:
        try:
            before = wait_for(library_problems, lambda rows: len(rows) == 2)
            assert_clean(before)
            assert {r["reason"] for r in before} == {"Could not read this file", "Unsupported audio format"}, before
            legacy = wait_for(device_props, lambda p: p["State"] == "disconnected")
            assert_clean(legacy)
            assert not legacy["Problems"], legacy  # Device state is rechecked on its next attachment.
        finally:
            (root / "release-scan").touch()

        after = wait_for(library_problems, lambda rows: len(rows) == 3)
        assert_clean(after)
        assert [r["reason"] for r in after if Path(r["path"]).parent == offline] == ["Unsupported audio format"], after
        for job in job_paths(daemon):
            assert_clean(finish(job))
        assert_logged("Library scan", 0)
        with sqlite3.connect(data / "library.db") as sql:
            online_rows = sql.execute("SELECT kind, reason FROM scan_issues WHERE folder=?",
                                      (str(library),)).fetchall()
            assert len(online_rows) == 2 and all(k == "unreadable" for k, _ in online_rows), online_rows
            assert_clean(online_rows)
            assert sql.execute("SELECT kind, reason FROM scan_issues WHERE folder=?",
                               (str(offline),)).fetchall() == [("", marker)]
        assert cli_output("status", "--verbose").returncode == 0
        [rows] = daemon.call(ROOT, SERVICE, "ListLibrary", "sa{sv}", "songs", "0")
        [library_id] = [r["id"] for r in unpack(rows) if r["path"] == str(track)]

        cache = Path(os.environ["XDG_CACHE_HOME"]) / "iput/probe-cache.db"
        with sqlite3.connect(f"{cache.as_uri()}?mode=ro", uri=True) as sql:
            assert sql.execute("SELECT 1 FROM probe_generations WHERE path=? AND tool_version=?",
                               (str(track), "fixture-scan")).fetchone(), "Expected a cached successful probe"
        configure_probe("operations", [track, staging / staged])
        for label, source, method, *args in (
            ("Stage", track, "Stage", "as", "1", library_id),
            ("StagePaths", track, "StagePaths", "as", "1", str(track)),
            ("Edit", staging / staged, "EditItem", "sa{sv}", staged, "1", "title", "s", "New title"),
            ("Fix", staging / staged, "CleanUp", "sas", "items", "1", staged),
            ("Save", staging / staged, "SaveToLibrary", "ass", "1", staged, str(library)),
        ):
            offset = len(log.read_text())
            prior_hits = len(probe_failures.read_text())
            [job] = daemon.call(DEVICE, DEVICE_IFACE, method, *args)
            job_result = finish(job)
            assert_clean(job_result)
            assert job_result["State"] == "failed" and "Could not read this file" in job_result["Message"], job_result
            assert str(source) in probe_failures.read_text()[prior_hits:].splitlines(), label
            assert_logged(label + " ", offset)
            assert_clean(device_props()["Problems"])
        print("marker guard: replaced probe bypassed cached success and recorded injected failures", flush=True)

        def staged_rows():
            [result] = daemon.call(DEVICE, DEVICE_IFACE, "ListStaging", "sa{sv}", "songs", "0")
            return unpack(result)

        rows = wait_for(staged_rows,
                        lambda rs: any(r["id"] == staged and r["state"] == "needs-conversion" for r in rs))
        assert_clean(rows)
        [row] = [r for r in rows if r["id"] == staged]
        assert row["state"] == "needs-conversion" and row["reason"] == "Could not read this file", row
        assert_logged("Staging scan", 0)
        assert cli_output("browse", GUID, "songs").returncode == 0
        cli_stage = cli_output("stage", GUID, str(track))
        assert cli_stage.returncode != 0 and "Could not read this file" in cli_stage.stdout, cli_stage.stdout
        print("marker guard: conversion reason, D-Bus rows, job messages, SQLite and CLI passed", flush=True)

        # Video scans might finish after the music folder. Wait for the index entry
        # before making ffmpeg fail only the actual encode (not frame artwork).
        def video_rows():
            [result] = daemon.call(ROOT, SERVICE, "ListLibrary", "sa{sv}", "music-videos", "0")
            return unpack(result)

        wait_for(video_rows, lambda rows: any(r["path"] == str(video) and r["add"] for r in rows))
        fake_tool(tools / "ffmpeg", f"""
for arg in "$@"; do
    if [[ $arg == -progress ]]; then printf '%s\\n' {quote(marker)} >&2; exit 1; fi
done
exec {quote(encode_tool)} "$@"
""")
        offset = len(log.read_text())
        [job] = daemon.call(DEVICE, DEVICE_IFACE, "StagePaths", "as", "1", str(video))
        encoded = finish(job)
        assert_clean(encoded)
        assert encoded["State"] == "failed" and "Could not convert this video" in encoded["Message"], encoded
        assert_logged("encode", offset)

        # The single-skip path repeats the reason in the scan job message.
        # The parser's original issue text includes the spelling of the entry.
        # Neither that text nor its marker belongs in LibraryProblems or the job.
        playlist_folder = root / "playlists"
        playlist_folder.mkdir()
        playlist = playlist_folder / "Streams.m3u"
        playlist.write_text(f"https://example.invalid/{marker}\n")
        [job] = daemon.call(ROOT, SERVICE, "AddLibraryFolder", "ss", str(playlist_folder), "music")
        result = finish(job)
        assert_clean(result)
        assert result["SkippedCount"] == 1 and "Unsupported playlist entry" in result["Message"], result
        [issue] = [row for row in library_problems() if row["path"] == str(playlist)]
        assert_clean(issue)
        assert issue["reason"] == "Unsupported playlist entry", issue
        print("marker guard: single-skip library job and playlist issue passed", flush=True)

        original = track.read_bytes()
        removed = cli_output("library", "remove", "song:" + library_id)
        assert removed.returncode == 0, removed.stdout
        configure_probe("restore-marker", [track])
        offset = len(log.read_text())
        restored = cli_output("library", "restore", str(track))
        assert restored.returncode == 1 and "Could not access the media file" in restored.stdout
        assert track.read_bytes() == original
        for path in job_paths(daemon):
            assert_clean(finish(path))
        assert_logged("Library file action", offset)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="media-marker-") as temp:
        run(*sys.argv[1:], Path(temp))
