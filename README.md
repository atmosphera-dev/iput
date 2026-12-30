# iPut
iPut is an iPod sync tool for music and music videos, starting with the iPod Classic 7th generation.
Build inside the project VM; see [DEVELOPMENT.md](DEVELOPMENT.md).
The daemon provides the [D-Bus API](dbus/dbus-api-current.md) on the session
bus as `io.github.alexindigo.IPut.Service`.
Its lists include play counts and can sort by name, date added, last played or most played.

To build only the daemon and command line, configure with `-DIPUT_BUILD_APP=OFF`.
The planned Arch AUR packages for this configuration are `iput-cli` (source
release), `iput-cli-bin` (prebuilt release) and `iput-cli-git` (Git checkout).

In the app, use the Library's content-type icons and breadcrumb menus to
browse. Hover or focus a row to see its path and available actions. Removing a
row leaves the file on disk; deleting it asks for confirmation with the exact
path, moves it to Trash, and offers Undo.

The Music Library accepts MP3, supported AAC-LC M4A, and FLAC songs. FLAC is
converted to AAC when added to an iPod, or MP3 if selected in that iPod's
settings. Existing iPod copies and Library files are never changed by that
setting.

## Command line

Use `iput devices` to find a device GUID, or use its exact name. Quote names,
paths, handles and colors that the shell would otherwise split or interpret.

| # | Command | Result |
|---:|---|---|
| 1 | `iput library list` | Library folders: absolute folder ID, kind, state and detail. |
| 2 | `iput browse library <view> [--type music\|music-videos] [--folder <id>] [--in <id> \| --group <kind:id>] [--paths]` | Library rows, optionally filtered by content type or scoped to an exact folder ID. `--paths` adds a `PATH` column. |
| 3 | `iput browse <device> <view> [--in <id> \| --group <kind:id>]` | Staging rows, including for disconnected devices. |
| 4 | `iput stage <device> <handle-or-absolute-file-path>...` | Add Library media, album/artist groups or whole playlists. Absolute paths select indexed media files. |
| 5 | `iput remove <device> <staging-handle>...` | Remove staging rows and print `undo-token` with the token for that job. |
| 6 | `iput undo <device> <undo-token>` | Undo that removal. |
| 7 | `iput save <device> <library-folder> <staging-handle>...` | Save eligible staged media to the available folder listed by `library list`. |
| 8 | `iput rename <device> <name>` | Set the iPod name. |
| 9 | `iput color <device> body\|wheel <#rrggbb\|default>` | Override a color or restore its device default. |
| 10 | `iput accent <device> body\|wheel` | Set the source of the accent color. |
| 11 | `iput framing <device> fill\|whole` | Set video framing. |
| 12 | `iput app-icon plastic\|neon\|drawing` | Set the app icon style. |
| 13 | `iput setup <device> [next\|back\|skip\|step <key>\|finish]` | Show setup progress and action availability, or take one action. |
| 14 | `iput sync <device> [--eject]` | Sync; with `--eject`, eject after a successful sync (not after a failed or cancelled one). |
| 15 | `iput link-eject <device> on\|off` | Show Sync and Eject as one Sync + Eject action in the app. `iput status --verbose` prints the setting. |
| 16 | `iput stop <device>` | Stop a running sync before it publishes the device database. |
| 17 | `iput library edit <track-handle> --title <title>` | Edit tags in the original; omitted fields stay unchanged. Repeat `--artist` or `--album-artist` for multiple credits. |
| 18 | `iput library fix-metadata <track-handle>...`, `--view <view>`, or `--all` | Fix metadata in the selected tracks, Browse scope, or whole library. `--view` accepts Browse's `--type`, `--folder`, `--in` and `--group` options; `--view files [--path <dir>]` fixes recursively inside that directory, or all Library folders at the top level. |
| 19 | `iput library remove <track-handle>...` | Hide these versions without deleting the files. The legacy single folder path form still removes a folder. |
| 20 | `iput library restore <path>...` | Return hidden files to the Library. |
| 21 | `iput library trash <track-handle>...` | Move files to desktop Trash and print `undo-token`. |
| 22 | `iput library undo <undo-token>` | Restore without overwriting; tokens survive daemon restart. |
| 23 | `iput folders kind <folder\|folder:id> music\|music-videos\|all` | Change a Library folder's kind. It waits for earlier Library work, such as a running scan, then rescans that folder. |
| 24 | `iput library browse --view files [--path <dir>]` (or `iput browse library files [--path <dir>]`) | Folders & Files: the library folders, or the subfolders and then the songs, music videos and playlists in `<dir>`, by name. Columns: handle (`directory:<path>` for folders), name, counts or title, state. |
| 25 | `iput library add --folder <dir> <device>` | Add every song, music video and playlist below `<dir>` to the iPod. |
| 26 | `iput library fix-metadata\|remove\|trash --folder <dir>` | Fix the tracks below `<dir>`, hide its files from the Library, or move the folder itself to desktop Trash (printing `undo-token`; a library folder itself is refused). |
| 27 | `iput audio-format <device> aac\|mp3` | Choose the format for newly added FLAC songs (AAC by default). Existing iPod copies stay unchanged. Also available as "Convert FLAC to" in the iPod's Settings tab. |

Browse views are `playlists`, `artists`, `albums`, `songs` and `music-videos`;
the Library also has `files`. A `<dir>` is a path (relative to the working
directory) or a `directory:` handle.
Browse and Library lists use tab-separated columns with a header row. Every
tab-separated field escapes backslash as `\\`, tab as `\t`, line feed as `\n`,
and carriage return as `\r`. All other characters are unchanged. Browse's
first column is the handle: `song:<id>`, `music-video:<id>`, `album:<id>`,
`artist:<id>` or `playlist:<id>`. Copy it unchanged into `stage`, `remove`,
`save` or `--group` (use shell quoting to preserve backslashes). These decode the
escapes in typed handles; an unknown or trailing escape exits 1 before any job
starts. The ID is everything after the first colon, including any other colons
or slashes. Other inputs use their original text: pass the decoded ID, without
the kind, to `--in` to open a group. Its members keep their original order,
including repeats. Bare file paths are only accepted by `stage`, must be
absolute, and are never decoded. An absolute playlist ID needs its `playlist:`
prefix to stage the playlist rather than look for a media file at that path.

Use `--type music` for songs or `--type music-videos` for music videos. On
shared views such as `artists` and `playlists`, `--type` limits the rows and
group members to that media kind. Without `--type`, the view keeps its previous
media selection, including mixed groups. Use `--folder` with the exact decoded
ID from `iput library list`. With a
folder, `--in` infers the group kind from `albums`, `artists` or `playlists`;
`--group` explicitly selects an `album:`, `artist:` or `playlist:` handle.
Use `members --folder` to list mixed media in that folder, or `members --type`
to list all tracks of one type. Combine them to filter within a folder. Browse is read-only
and holds no history: omit the last selector to go up. Scoping Browse does not
scope a later `stage` command; handles still address whole objects.

```sh
iput browse library albums --folder "$HOME/Music"
iput browse library albums --folder "$HOME/Music" --group 'album:["Band","Bella Ciao"]'
iput browse library albums --folder "$HOME/Music" --in '["Band","Bella Ciao"]'
iput browse library members --folder "$HOME/Music"
iput browse library artists --type music-videos --folder "$HOME/Music"
iput browse "My iPod" playlists --in 'Playlists/My list.m3u8'
```

Setup keys are `meet`, `library` and `plug-in`. `next` advances the first two
steps, `skip` is only for `library`, and `finish` is only for `plug-in`. `step`
can return to an earlier step; a fresh invocation cannot jump ahead of the
saved current step. Completed setup cannot be reopened from the CLI.

Jobs exit `0` on success without skips, `2` on partial success (skip details
on stderr), or `1` on failure, cancellation or an unknown result. For an
unknown result, check `iput status` before retrying.

## Staged playlists

Playlists are local `.m3u8` files in each iPod's staging `Playlists/` folder,
not changes to Library originals. You can edit them while the iPod is offline;
the next Sync applies the ordered list (including repeated tracks) to that iPod.
Empty playlists are supported. External edits cause a stale save to fail rather
than overwrite the file. Unsupported or damaged playlists are not rewritten.

```sh
iput browse "My iPod" songs
iput playlist create "My iPod" "On the road" 'song:Music/Artist/Album/01 First.mp3'
iput playlist add "My iPod" "On the road" --at 1 'music-video:Music Videos/Artist/Video.m4v'
iput playlist show "My iPod" 'playlist:Playlists/On the road.m3u8'
iput playlist move "My iPod" "On the road" 1 2
iput playlist remove "My iPod" "On the road" 2
iput playlist rename "My iPod" "On the road" "Road mix"
iput sync "My iPod"
iput playlist delete "My iPod" "Road mix"
iput undo "My iPod" '<printed-undo-token>'
```

Positions start at 1; a move's destination is its final position. Tracks accept
staged handles, staging-relative paths, or full paths inside this iPod's staging
folder. Playlists accept their handle, path, or exact unambiguous name. Delete
removes only the playlist and prints an Undo token; tracks remain staged and on
the iPod. `create <dev> <name>` without tracks creates an empty playlist.

## License

iPut is licensed under the GNU General Public License, version 3 or (at your option) any later version. See [LICENSE](LICENSE).
