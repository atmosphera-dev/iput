# SPDX-License-Identifier: GPL-3.0-or-later
"""Real daemon + shared client CLI, isolated staging, restart and device isolation."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from daemon_launch import DEVICE_INTERFACE, JOB_INTERFACE, ROOT, checked_output, launch_daemon, wait_property

GUID = "000A27000000F00D"
OTHER = "000A27000000F00E"
DEVICE = f"{ROOT}/devices/{GUID}"


def write_json(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value))


def run(executable, cli, root):
    help_text = checked_output((cli, "--help"), os.environ)
    assert help_text.index("iput edit <dev>") < help_text.index("           [--album ...] [--album-artist ...]") < help_text.index("iput playlist create"), help_text
    config = Path(os.environ["XDG_CONFIG_HOME"]) / "iput"
    data = Path(os.environ["XDG_DATA_HOME"]) / "iput"
    staging = root / "staging"
    for guid, name in ((GUID, "Offline"), (OTHER, "Other")):
        stage = staging if guid == GUID else root / "other"
        write_json(config / f"devices/{guid}.json", {"name": name, "setupCompleted": True})
        write_json(data / f"devices/{guid}.json", {"StagingPath": str(stage)})
        write_json(stage / ".iput/device.json", {"guid": guid})
    song = staging / "Music/First song.mp3"
    song.parent.mkdir()
    checked_output(("ffmpeg", "-v", "error", "-f", "lavfi", "-i",
                    "sine=frequency=440:duration=1", "-metadata", "title=First song", str(song)), os.environ)
    before = song.read_bytes()

    def command(*args, ok=True):
        result = subprocess.run((cli, "playlist", *args), capture_output=True, text=True, timeout=45)
        assert (result.returncode == 0) == ok, (args, result.stdout, result.stderr)
        return result.stdout

    with launch_daemon([executable], os.environ) as daemon:
        command("create", GUID, "Empty 日本語")
        assert (staging / "Playlists/Empty 日本語.m3u8").is_file()
        command("create", GUID, "My mix", "song:Music/First song.mp3", str(song))
        command("add", GUID, "My mix", "--at", "2", "Music/First song.mp3")
        output = command("show", GUID, "My mix")
        assert "1\tMusic/First song.mp3\n2\tMusic/First song.mp3\n3\tMusic/First song.mp3" in output, output
        command("remove", GUID, "My mix", "2")
        command("move", GUID, "My mix", "2", "1")
        command("rename", GUID, "playlist:Playlists/My mix.m3u8", "Новый mix")
        assert not (staging / "Playlists/My mix.m3u8").exists()
        assert (staging / "Playlists/Новый mix.m3u8").read_text().count("../Music/First song.mp3") == 2
        command("show", OTHER, "Новый mix", ok=False)
        command("create", GUID, "Bad", str(root / "other/Music/foreign.mp3"), ok=False)
        command("create", GUID, "Bad handle", "playlist:Music/First song.mp3", ok=False)
        identity = staging / ".iput/device.json"
        original_identity = identity.read_bytes()
        write_json(identity, {"guid": OTHER})
        command("create", GUID, "Wrong device", ok=False)
        assert not (staging / "Playlists/Wrong device.m3u8").exists()
        identity.write_bytes(original_identity)
        [document] = daemon.call(DEVICE, DEVICE_INTERFACE, "GetPlaylist", "s", "Playlists/Новый mix.m3u8")
        revision = document["revision"]["data"]
        path = staging / "Playlists/Новый mix.m3u8"
        path.write_bytes(path.read_bytes() + b"#external change\n")
        [job] = daemon.call(DEVICE, DEVICE_INTERFACE, "SavePlaylist", "sssas",
                            "Playlists/Новый mix.m3u8", revision, "Changed", "0")
        wait_property(os.environ, daemon.owner, job, JOB_INTERFACE, "State", "failed")
        assert "changed" in daemon.property(job, JOB_INTERFACE, "Message").lower()
        assert "Новый mix" in command("show", GUID, "Новый mix")
        assert not (staging / "Playlists/Changed.m3u8").exists()
        database = staging / ".iput/state.db"
        saved_database = staging / ".iput/state.saved.db"
        database.rename(saved_database)
        database.mkdir()
        try:
            committed = command("add", GUID, "Новый mix", "Music/First song.mp3")
            assert "Playlist saved" in committed, committed
            assert path.read_text().count("../Music/First song.mp3") == 3
        finally:
            database.rmdir()
            saved_database.rename(database)
        command("remove", GUID, "Новый mix", "3")
        first_owner = daemon.owner
    with launch_daemon([executable], os.environ) as daemon:
        assert daemon.owner != first_owner
        assert "3\t" not in command("show", GUID, "Новый mix")
        deleted = command("delete", GUID, "Новый mix")
        token = next(line.split("\t", 1)[1] for line in deleted.splitlines() if line.startswith("undo-token\t"))
        assert not path.exists()
        checked_output((cli, "undo", GUID, token), os.environ, timeout=45)
        assert path.exists()
        assert song.read_bytes() == before
    print("PASS: real daemon/client CLI create, empty, duplicates, paths, edit, conflict, restart, delete/undo, device isolation; media unchanged")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="staged-playlists-") as directory:
        run(sys.argv[1], sys.argv[2], Path(directory))
