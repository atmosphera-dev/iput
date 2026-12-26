# SPDX-License-Identifier: GPL-3.0-or-later
"""Library file mutation contracts on a private bus with the real daemon."""

import json
import os
from pathlib import Path
import subprocess
import sys
import unicodedata
from runpy import run_path

from daemon_launch import DEVICE_INTERFACE as DEVICE_IFACE
from daemon_launch import DBusError, ROOT, SERVICE, checked_output, launch_daemon

fixture = run_path(str(Path(__file__).with_name("test-durable-problems.py")))
finish_job, unpack, wait_for = (fixture[name] for name in ("finish_job", "unpack", "wait_for"))
GUID = "000A27000000F00D"
DEVICE = f"{ROOT}/devices/{GUID}"


def call(daemon, method, *args):
    [result] = daemon.call(ROOT, SERVICE, method, *args)
    return unpack(result)


def songs(daemon):
    return call(daemon, "ListLibrary", "sa{sv}", "songs", "0")


def job(daemon, method, *args, **outcome):
    return finish_job(daemon, call(daemon, method, *args), **outcome)


def make_audio_sample(destination):
    subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i",
                    "sine=duration=0.2", destination], check=True, timeout=30)


def audio_digest(path):
    return subprocess.check_output(["ffmpeg", "-nostdin", "-v", "error", "-i", str(path),
                                    "-map", "0:a:0", "-f", "hash", "-hash", "sha256", "-"],
                                   timeout=30)


def test_exclusions(executable):
    folder = Path.home() / "Library"
    folder.mkdir()
    track = folder / "original.mp3"
    make_audio_sample(track)
    original = track.read_bytes()
    with launch_daemon([executable], os.environ) as daemon:
        job(daemon, "AddLibraryFolder", "ss", str(folder), "music")
        [row] = songs(daemon)
        assert row["canRemove"] and row["path"] == str(track), row
        job(daemon, "RemoveLibraryItems", "as", "1", row["id"])
        assert not songs(daemon)
        assert original == track.read_bytes()
        job(daemon, "RescanLibrary")
        assert not songs(daemon)
    with launch_daemon([executable], os.environ) as daemon:
        assert not songs(daemon)
        job(daemon, "RestoreLibraryItems", "as", "1", str(track))
        [restored] = songs(daemon)
        assert restored["id"] == row["id"] and track.read_bytes() == original


def test_trash(executable):
    track = Path.home() / "Library/original.mp3"
    original = track.read_bytes()
    with launch_daemon([executable], os.environ) as daemon:
        [row] = songs(daemon)
        assert row["canTrash"]
        for item, path in ((row["id"], str(track.with_name("elsewhere.mp3"))),
                           ("different identity", str(track))):
            rejected = job(daemon, "TrashLibraryItemChecked", "ss", item, path, state="failed")
            assert rejected["ErrorCode"] == "FileChanged" and not rejected["UndoToken"], rejected
            assert track.read_bytes() == original and songs(daemon)[0]["id"] == row["id"]
        replacement = b"not the indexed generation"
        track.write_bytes(replacement)
        rejected = job(daemon, "TrashLibraryItemChecked", "ss", row["id"], str(track),
                       state="failed", skipped=1)
        assert not rejected["UndoToken"] and track.read_bytes() == replacement, rejected
        track.write_bytes(original)
        trashed = job(daemon, "TrashLibraryItemChecked", "ss", row["id"], str(track))
        assert trashed["UndoToken"] and not track.exists() and not songs(daemon)
        job(daemon, "UndoLibraryTrash", "s", trashed["UndoToken"])
        assert track.read_bytes() == original
        [row] = songs(daemon)
        again = job(daemon, "TrashLibraryItems", "as", "1", row["id"])["UndoToken"]
        assert again and not track.exists()
    with launch_daemon([executable], os.environ) as daemon:
        track.write_bytes(b"an unrelated file")
        result = job(daemon, "UndoLibraryTrash", "s", again, state="failed", skipped=1)
        assert result["ErrorCode"] == "RestoreConflict" and track.read_bytes() == b"an unrelated file"
        track.unlink()
        job(daemon, "UndoLibraryTrash", "s", again)
        assert track.read_bytes() == original and songs(daemon)[0]["id"] == row["id"]


def test_trashless_volume(executable, root):
    folder = Path(root)
    track = folder / "no-trash.mp3"
    track.write_bytes((Path.home() / "Library/original.mp3").read_bytes())
    source = track.read_bytes()
    try:
        with launch_daemon([executable], os.environ) as daemon:
            job(daemon, "AddLibraryFolder", "ss", str(folder), "music")
            [row] = [item for item in songs(daemon) if item["path"] == str(track)]
            result = job(daemon, "TrashLibraryItems", "as", "1", row["id"], state="failed", skipped=1)
            assert result["ErrorCode"] == "TrashUnavailable" and not result["UndoToken"], result
            assert track.read_bytes() == source
    finally:
        track.unlink(missing_ok=True)


def write_json(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value))


def syncsafe(size):
    return bytes((size >> offset) & 127 for offset in (21, 14, 7, 0))


def tag_mp3(path, title, artist, album):
    # Write ID3v2.4 entries without FFmpeg's trailing NUL; TagLib strips that
    # NUL when it saves untouched frames, and the preserving writer rejects it.
    frames = b""
    for key, text in ((b"TIT2", title), (b"TPE1", artist), (b"TALB", album)):
        payload = b"\0" + text.encode("latin1")
        frames += key + syncsafe(len(payload)) + b"\0\0" + payload
    path.write_bytes(b"ID3\x04\0\0" + syncsafe(len(frames)) + frames + path.read_bytes())


def make_fix_fixture(destination):
    subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i",
                    "sine=frequency=530:duration=0.2", "-id3v2_version", "0", destination],
                   check=True, timeout=30)
    tag_mp3(destination, "Artist - Sing", "Artist", "Album")


def run_cli(cli, *args, expected=0, stderr=False):
    proc = subprocess.run([cli, *args], capture_output=True, text=True, timeout=30)
    assert proc.returncode == expected, (proc.args, proc.returncode, proc.stdout, proc.stderr)
    return proc.stderr if stderr else proc.stdout


def verify_secondary_accent(daemon, cli, body, wheel):
    for choice, primary, secondary in (("body", body, wheel), ("wheel", wheel, body)):
        run_cli(cli, "accent", GUID, choice)
        actual = tuple(daemon.property(DEVICE, DEVICE_IFACE, key)
                       for key in ("Accent", "AccentColor", "SecondaryAccentColor"))
        assert actual == (choice, primary, secondary), actual
        print(f"secondary accent: {choice}, primary {primary}, secondary {secondary}")


def test_save(executable, cli):
    library = Path.home() / "Library"
    original = library / "original.mp3"
    staging = Path.home() / "Staging"
    (staging / "Music").mkdir(parents=True)
    write_json(staging / ".iput/device.json", dict(guid=GUID, serial="", model=""))
    body, wheel = "#123456", "#654321"
    write_json(Path(os.environ["XDG_CONFIG_HOME"]) / f"iput/devices/{GUID}.json",
               dict(name="Save Test", setupCompleted=True, bodyColor=body, wheelColor=wheel))
    state = Path(os.environ["XDG_DATA_HOME"]) / f"iput/devices/{GUID}.json"
    write_json(state, dict(StagingPath=str(staging)))
    with launch_daemon([executable], os.environ) as daemon:
        # A new staging folder makes the daemon scan the Library again at start.
        [row] = wait_for(lambda: [item for item in songs(daemon) if item["path"] == str(original)],
                         lambda rows: rows and rows[0]["available"])

        def stage_when_ready():
            try:
                return daemon.call(DEVICE, DEVICE_IFACE, "Stage", "as", "1", row["id"])
            except DBusError as error:
                # Startup staging refresh is briefly busy before ActiveJob is published.
                if "This iPod already has work in progress" not in str(error):
                    raise
                return None

        [path] = wait_for(stage_when_ready, bool)
        finish_job(daemon, path)
        [staged] = json.loads(state.read_text())["LibraryLinks"].values()
        before = {path: path.read_bytes() for path in library.rglob("*.mp3")}
        [path] = daemon.call(DEVICE, DEVICE_IFACE, "SaveToLibrary", "ass", "1",
                             staged["path"], str(library))
        finish_job(daemon, path)
        assert {path: path.read_bytes() for path in library.rglob("*.mp3")} == before
        assert songs(daemon)[0]["id"] == row["id"]
        run_cli(cli, "save", GUID, str(library), "song:" + staged["path"])
        assert {path: path.read_bytes() for path in library.rglob("*.mp3")} == before

        new_item = staging / "Music/Genuine import.mp3"
        subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i",
                        "sine=frequency=700:duration=0.3", "-metadata", "title=Genuine import",
                        new_item], check=True, timeout=30)
        [path] = daemon.call(DEVICE, DEVICE_IFACE, "SaveToLibrary", "ass", "1",
                             "Music/Genuine import.mp3", str(library))
        finish_job(daemon, path)
        assert len(list(library.rglob("*.mp3"))) == len(before) + 1

        cli_import = staging / "Music/Second import.mp3"
        make_fix_fixture(cli_import)
        wait_for(lambda: unpack(daemon.call(DEVICE, DEVICE_IFACE, "ListStaging", "sa{sv}", "songs", "0")[0]),
                 lambda rows: any(row["id"] == "Music/Second import.mp3" for row in rows))
        run_cli(cli, "save", GUID, str(library), "song:Music/Second import.mp3")
        assert len(list(library.rglob("*.mp3"))) == len(before) + 2
        verify_secondary_accent(daemon, cli, body, wheel)


def test_edit_and_fix(executable):
    library = Path.home() / "First"
    library.mkdir()
    second = Path.home() / "Other"
    second.mkdir()
    paths = [library / "first.mp3", second / "second.mp3"]
    for path in paths:
        make_fix_fixture(path)
    with launch_daemon([executable], os.environ) as daemon:
        original_folder = Path.home() / "Library"
        candidate = original_folder / "original.mp3"
        before = candidate.read_bytes()
        [row] = [item for item in songs(daemon) if item["path"] == str(candidate)]
        rejection = job(daemon, "EditLibraryItem", "sa{sv}", row["id"], "1", "title", "s",
                        "Rejected edit", state="failed", skipped=1)
        assert rejection["ErrorCode"] == "MetadataNotPreservable" and candidate.read_bytes() == before
        checked_output(("gdbus", "call", "--session", "--dest", daemon.owner,
                        "--object-path", ROOT, "--method", f"{SERVICE}.RemoveLibraryFolder",
                        str(original_folder)), os.environ)
        wait_for(lambda: songs(daemon), lambda rows: not any(row["path"].startswith(str(original_folder) + "/") for row in rows))
        job(daemon, "AddLibraryFolder", "ss", str(library), "music")
        job(daemon, "AddLibraryFolder", "ss", str(second), "music")
        rows = {row["path"]: row for row in songs(daemon)}
        first = rows[str(paths[0])]
        context = ["3", "view", "s", "songs",
                   "folder", "s", str(library), "contentType", "s", "music"]
        counts = call(daemon, "GetLibraryFixCounts", "a{sv}", *context)
        assert counts["view"] == 1 and counts["all"] >= 2, counts
        result = job(daemon, "FixLibraryMetadata", "sasa{sv}", "view", "0", *context)
        assert result["ItemsDone"] == counts["view"], result
        rows = {row["path"]: row for row in songs(daemon)}
        assert rows[str(paths[0])]["title"] == "Sing"
        assert rows[str(paths[1])]["title"] == "Artist - Sing"
        assert rows[str(paths[0])]["id"] != first["id"]
        count = call(daemon, "GetLibraryFixCounts", "a{sv}", "0")["all"]
        result = job(daemon, "FixLibraryMetadata", "sasa{sv}", "all", "0", "0")
        assert result["ItemsDone"] == count, result
        row = next(row for row in songs(daemon) if row["path"] == str(paths[0]))
        job(daemon, "EditLibraryItem", "sa{sv}", row["id"], "2", "title", "s", "Change title",
            "artist", "as", "2", "One", "Two")
        row = next(row for row in songs(daemon) if row["path"] == str(paths[0]))
        assert row["title"] == "Change title" and row["artists"] == ["One", "Two"]
        assert row["album"] == "Album"


def test_cli(executable, cli):
    folder = Path.home() / "CLI"
    folder.mkdir()
    track = folder / "cli.mp3"
    make_fix_fixture(track)
    with launch_daemon([executable], os.environ) as daemon:
        job(daemon, "AddLibraryFolder", "ss", str(folder), "music")

        def row():
            [item] = [item for item in songs(daemon) if item["path"] == str(track)]
            return item

        run_cli(cli, "library", "fix-metadata", "--view", "songs", "--type", "music",
                "--folder", str(folder))
        assert row()["title"] == "Sing"
        run_cli(cli, "library", "edit", "song:" + row()["id"], "--title", "Artist - Edited",
                "--artist", "Artist", "--artist", "Other")
        assert row()["title"] == "Artist - Edited" and row()["artists"] == ["Artist", "Other"]
        run_cli(cli, "library", "fix-metadata", "--all")
        handle = "song:" + row()["id"]
        before = track.read_bytes()
        run_cli(cli, "library", "remove", handle)
        assert track.read_bytes() == before and not any(item["path"] == str(track) for item in songs(daemon))
        job(daemon, "RescanLibrary")
        assert not any(item["path"] == str(track) for item in songs(daemon))
        run_cli(cli, "library", "restore", str(track))
        assert "song:" + row()["id"] == handle
        output = run_cli(cli, "library", "trash", handle)
        [token] = [line.split("\t", 1)[1] for line in output.splitlines() if line.startswith("undo-token\t")]
        assert not track.exists()
    with launch_daemon([executable], os.environ):
        run_cli(cli, "library", "undo", token)
        assert track.read_bytes() == before


def test_folder_contracts(executable, cli):
    folder = Path.home() / "Folder contracts"
    empty = folder / "Empty"
    no_media = folder / "No media"
    nested = folder / "Rock/deep"
    for path in (empty, no_media / "Child", nested, folder / ".hidden/Child"):
        path.mkdir(parents=True)
    (no_media / "notes.txt").write_text("not media")
    (folder / "loop").symlink_to(folder, target_is_directory=True)
    for path in (nested / "one.mp3", nested.parent / "two.mp3", folder / "outside.mp3"):
        make_fix_fixture(path)
    # A playlist inside the scope must not pull the outside track into Fix.
    (nested.parent / "List.m3u8").write_text("../outside.mp3\ndeep/one.mp3\n")
    with launch_daemon([executable], os.environ) as daemon:
        job(daemon, "AddLibraryFolder", "ss", str(folder), "all")
        roots = unpack(daemon.call(ROOT, SERVICE, "BrowseLibrary", "sa{sv}", "files", "0")[0])
        root = next(row for row in roots if row["path"] == str(folder))
        assert root["root"] and root["canRemove"] and not root["canTrash"], root
        wait_for(lambda: call(daemon, "ListLibrary", "sa{sv}", "files", "1", "path", "s", str(folder)),
                 lambda rows: any(row["path"] == str(empty) and row["subtitle"] == "Empty folder"
                                  for row in rows))
        output = run_cli(cli, "library", "browse", "--view", "files", "--path", str(folder))
        for path in (empty, no_media, nested.parent):
            assert f"directory:{path}\t" in output, output
        assert "Empty folder" in output and ".hidden" not in output and "loop" not in output
        output = run_cli(cli, "library", "browse", "--view", "files", "--path", str(no_media))
        assert f"directory:{no_media / 'Child'}\t" in output, output
        context = ["2", "view", "s", "files", "path", "s", str(nested.parent)]
        counts = call(daemon, "GetLibraryFixCounts", "a{sv}", *context)
        top_counts = call(daemon, "GetLibraryFixCounts", "a{sv}", "1", "view", "s", "files")
        assert counts["view"] == 2 and counts["all"] >= 3, counts
        assert top_counts["view"] == top_counts["all"], top_counts
        fixed = job(daemon, "FixLibraryMetadata", "sasa{sv}", "view", "0", *context)
        assert fixed["ItemsDone"] == counts["view"], fixed
        assert call(daemon, "GetLibraryFixCounts", "a{sv}", *context)["view"] == 0
        outside = next(row for row in songs(daemon) if row["path"] == str(folder / "outside.mp3"))
        assert outside["needsFix"], outside
        run_cli(cli, "library", "fix-metadata", "--view", "files", "--path", str(folder))
        assert call(daemon, "GetLibraryFixCounts", "a{sv}", "2", "view", "s", "files",
                    "path", "s", str(folder))["view"] == 0
        output = run_cli(cli, "library", "trash", "--folder", str(empty))
        [token] = [line.split("\t", 1)[1] for line in output.splitlines() if line.startswith("undo-token\t")]
        assert token and not empty.exists(), output
        empty.mkdir()
        refused = job(daemon, "UndoLibraryTrash", "s", token, state="failed", skipped=1)
        assert refused["ErrorCode"] == "RestoreConflict" and empty.is_dir(), refused
        empty.rmdir()
        run_cli(cli, "library", "undo", token)
        assert empty.is_dir() and not list(empty.iterdir())
        run_cli(cli, "library", "trash", "--folder", str(folder), expected=1)
        assert folder.is_dir()
        # Removing a root is the non-destructive RemoveLibraryFolder route, not Trash.
        run_cli(cli, "library", "remove", str(folder))
        roots = unpack(daemon.call(ROOT, SERVICE, "BrowseLibrary", "sa{sv}", "files", "0")[0])
        assert not any(row["path"] == str(folder) for row in roots) and empty.is_dir()


def test_nested_alias_folder_add(executable, cli):
    real = Path.home() / "Alias real"
    linked = Path.home() / "Alias library"
    album = real / "for_athena" / unicodedata.normalize("NFD", "Артист/Альбом й")
    real.mkdir()
    linked.symlink_to(real, target_is_directory=True)
    with launch_daemon([executable], os.environ) as daemon:
        job(daemon, "AddLibraryFolder", "ss", str(linked), "all")
        album /= "長いアルバム名と音楽"
        album.mkdir(parents=True)
        make_audio_sample(album / "One.mp3")
        other = real / "for_athena_other"
        other.mkdir()
        subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i",
                        "sine=frequency=880:duration=0.2", "-metadata", "title=Outside",
                        str(other / "Outside.mp3")], check=True, timeout=30)
        playlist = linked / "for_athena/List.m3u8"
        playlist.write_text("../for_athena_other/Outside.mp3\n" +
                            (album / "One.mp3").relative_to(real / "for_athena").as_posix() + "\n")
        (linked / "for_athena/Interior link").symlink_to(other, target_is_directory=True)
        # No browse or explicit rescan precedes Add. Initial coverage is already complete.
        state = Path(os.environ["XDG_DATA_HOME"]) / f"iput/devices/{GUID}.json"
        before = set(json.loads(state.read_text()).get("LibraryLinks", {}))
        run_cli(cli, "library", "add", "--folder", str(real / "for_athena"), GUID)
        expected = {row["id"] for row in songs(daemon)
                    if row["path"].startswith(str(linked / "for_athena") + "/")}
        after = set(json.loads(state.read_text())["LibraryLinks"])
        assert len(expected) == 1 and after - before == expected | {str(playlist)}, (after, expected)
        # A prior nonempty scan must not prevent a later new file from being discovered.
        subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i",
                        "sine=duration=0.2", "-metadata", "title=Alias Two",
                        str(album / "Two.mp3")], check=True, timeout=30)
        def current_folder():
            rows = call(daemon, "ListLibrary", "sa{sv}", "files", "1", "path", "s", str(linked))
            return next(row for row in rows if row["title"] == "for_athena")
        row = wait_for(current_folder, lambda row: row["count"] == 3)
        assert row["add"] and row["stageIds"], row
        for root in (linked, real):
            output = run_cli(cli, "library", "browse", "--view", "files", "--path", str(root))
            assert "2 songs" in output, output
            rows = call(daemon, "ListLibrary", "sa{sv}", "files", "1", "path", "s", str(root))
            row = next(row for row in rows if row["title"] == "for_athena")
            assert row["count"] == 3 and row["musicCount"] == 2 and row["stageIds"] and row["add"], row
            assert row["sizeBytes"] == sum(path.stat().st_size for path in album.glob("*.mp3")) + playlist.stat().st_size, row
        expected = {row["id"] for row in songs(daemon)
                    if row["path"].startswith(str(linked / "for_athena") + "/")}
        assert len(expected) == 2, expected
        run_cli(cli, "library", "add", "--folder", str(real / "for_athena"), GUID)
        after = set(json.loads(state.read_text())["LibraryLinks"])
        assert after - before == expected | {str(playlist)}, (after - before, expected)
        saved = json.loads(state.read_text())
        links = saved["LibraryLinks"]
        staging = Path(saved["StagingPath"])
        actual_paths = {(staging / links[item]["path"]).resolve() for item in expected}
        assert len(actual_paths) == 2 and all(path.is_file() for path in actual_paths), actual_paths
        for row in songs(daemon):
            if row["id"] in expected:
                assert audio_digest(staging / links[row["id"]]["path"]) == audio_digest(row["path"])
        assert audio_digest(other / "Outside.mp3") not in {audio_digest(path) for path in actual_paths}
        staged_playlist = staging / links[str(playlist)]["path"]
        members = [line for line in staged_playlist.read_text().splitlines()
                   if line and not line.startswith("#")]
        actual_members = {(staged_playlist.parent / member).resolve() for member in members}
        one = next(row for row in songs(daemon) if row["path"].endswith("/One.mp3") and row["id"] in expected)
        assert actual_members == {(staging / links[one["id"]]["path"]).resolve()}, actual_members
        job(daemon, "RescanLibrary")
        assert set(json.loads(state.read_text())["LibraryLinks"]) == after
        print(f"folder freshness: 2 nested tracks, {len(actual_members)} playlist member, outside excluded; stable after rescan")
        empty = linked / "Empty"
        empty.mkdir()
        message = run_cli(cli, "library", "add", "--folder", str(empty), GUID,
                          expected=1, stderr=True)
        assert "No songs or videos found in Empty" in message, message


def test_group_actions(executable):
    with launch_daemon([executable], os.environ) as daemon:
        for view in ("albums", "artists", "playlists"):
            folder = Path.home() / ("Group-" + view)
            folder.mkdir()
            track = folder / "member.mp3"
            make_fix_fixture(track)
            playlist = folder / "List.m3u8"
            playlist.write_text("member.mp3\n")
            job(daemon, "AddLibraryFolder", "ss", str(folder), "music")
            groups = lambda: unpack(daemon.call(ROOT, SERVICE, "BrowseLibrary", "sa{sv}",
                                                view, "1", "folder", "s", str(folder))[0])
            [group] = groups()
            assert group["needsFix"] and group["canRemove"], group
            fixed = job(daemon, "FixLibraryMetadata", "sasa{sv}", "items", "1", group["id"], "0")
            assert fixed["ItemsDone"] >= 1, fixed
            [member] = [item for item in songs(daemon) if item["path"] == str(track)]
            assert member["title"] == "Sing"
            [updated] = groups()
            expected = str(playlist) if view == "playlists" else member["id"]
            assert updated["memberIds"] == [expected], updated
            job(daemon, "RemoveLibraryItems", "as", "1", expected)
            assert not groups()
            assert track.is_file() and playlist.is_file()
            if view == "playlists":
                assert any(item["path"] == str(track) for item in songs(daemon))
                job(daemon, "RestoreLibraryItems", "as", "1", expected)
                assert groups()


if __name__ == "__main__":
    test_exclusions(sys.argv[1])
    test_trash(sys.argv[1])
    if root := os.environ.get("IPUT_TEST_TRASHLESS_VOLUME"):
        test_trashless_volume(sys.argv[1], root)
    test_save(*sys.argv[1:])
    test_edit_and_fix(sys.argv[1])
    test_cli(*sys.argv[1:])
    test_folder_contracts(*sys.argv[1:])
    test_nested_alias_folder_add(*sys.argv[1:])
    test_group_actions(sys.argv[1])
