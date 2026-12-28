# Engine protocol

How the Salvor app talks to `salvor-engine`. Protocol version **1**.

The app never runs as root or Administrator. Everything that needs raw disk access
happens in the engine, which the app starts and, when the user asks for drive access,
starts again with elevated rights (pkexec on Linux, UAC on Windows). The two talk
over one channel in JSON Lines: one JSON object per line, UTF-8, ending in `\n`.

## Starting the engine

```
salvor-engine serve [--log FILE]
salvor-engine serve --pipe NAME --gui-pid PID --token TOKEN [--log FILE]   (Windows, elevated)
```

**Linux, and Windows without elevation.** The app starts the engine as a child
process and the protocol runs over its stdin and stdout. The first thing the engine
does is move the protocol to private file descriptors: fd 0 then reads nothing and
fds 1 and 2 go to `--log FILE`, or are discarded. The TestDisk core prints in places,
and none of that may reach the app as a protocol line.

For drive access on Linux the app runs `pkexec <libexecdir>/salvor/salvor-engine serve`.
An AppImage runs `pkexec "$APPIMAGE" --engine serve` instead: root can't read the
user's FUSE mount of the AppImage, so root mounts its own copy, and the AppImage's
`AppRun` starts the engine when its first argument is `--engine`. pkexec exits with
126 when the user declines and 127 when they aren't authorised or no polkit agent is
running; the app explains both and carries on with images only.

**Windows, elevated.** `ShellExecuteEx` with the `runas` verb can't pass handles to
the elevated process, so the app creates a named pipe (`\\.\pipe\salvor-<random>`,
one instance, open only to the current user) and starts the engine with `--pipe`,
`--gui-pid` (the app's process id) and `--token` (a random one-time value). Before
saying anything, each side checks the other:

- the engine checks that the pipe's server process is `--gui-pid`
  (`GetNamedPipeServerProcessId`);
- the app checks that the client is the process it started
  (`GetNamedPipeClientProcessId` against the handle from `ShellExecuteEx`);
- the engine accepts `hello` only with the token.

## Command lines

The same program also carries TestDisk's, PhotoRec's and fidentify's own command lines.
They don't use the protocol:

```
salvor-engine testdisk [/log] [/list] [/cmd DEVICE COMMANDS] ...
salvor-engine photorec [/log] [/d FOLDER] [/cmd DEVICE COMMANDS] ...
salvor-engine fidentify [--check] [--time] [--json] [+ext] [folder|file] ...
```

Each is upstream's own `main()` (`testdisk.c`, `phmain.c`, `fidentify.c`), built in with
the name changed, so options, output and logs are TestDisk's. No hooks are installed:
they behave as TestDisk and PhotoRec built without ncurses. A question gets the answer
the code assumes without a terminal, so `/cmd DEVICE analyze,search,write` writes
nothing and `analyze,search,noconfirm,write` writes the table. Ctrl+C stops a search, and
PhotoRec keeps its `photorec.ses`. PhotoRec makes `recup_dir.1` and so on inside `/d`'s
folder, which must already exist. Logs go in the current folder.

Changes made this way don't go through Salvor's review, backup or Undo. An AppImage
starts them with `"$APPIMAGE" --engine testdisk ...`; Help → Command-line tools in the
app shows the command for the copy it runs from. Tests: `tests/engine/test_cli.py`.

## Messages

A request from the app:

```json
{"id": 7, "method": "open_source", "params": {"path": "/dev/sdb"}}
```

`id` is any JSON value; the reply carries it back. `params` may be left out when a
method takes none.

A reply is either a result or an error:

```json
{"id": 7, "result": { ... }}
{"id": 7, "error": {"code": "open_failed", "message": "Salvor couldn't open it. ..."}}
```

Error messages are plain sentences meant for the user. `code` is for the app to act on.

| Code | Meaning |
|---|---|
| `bad_request` | The line isn't a JSON object, or has no `method`. `id` is `null` if it couldn't be read. |
| `not_greeted` | A method other than `hello` came before a successful `hello`. |
| `protocol_mismatch` | `hello` named another protocol version. |
| `build_mismatch` | `hello` named another build. The app says "Salvor was updated while it was open. Restart Salvor." and offers Restart Salvor, which starts the program on disk once the window has closed. It doesn't ask for admin rights again until then. |
| `bad_token` | `hello` carried a missing or wrong token (elevated Windows engine). |
| `bad_params` | A required parameter is missing. |
| `open_failed` | `open_source` couldn't open the drive or file. |
| `job_failed` | A job's worker process couldn't be started. |
| `unknown_job` | `job_stop` or `job_control` named a job that isn't running, or one that has sent its `job_finished`. |
| `unknown_method` | The engine doesn't know the method. |

### Events

The engine also sends lines with `"event"` instead of `"id"`: what TestDisk logs or would
show in a window. They start after a successful `hello`, and an event caused by a request
arrives before that request's reply.

```json
{"event": "log", "level": "info", "tool": "testdisk", "text": "Partition table type (auto): Intel"}
{"event": "message", "site": "display_message", "text": "Can't create file!"}
```

- `log`: one complete line of TestDisk's log. `level` is `debug`, `info`, `warning` or
  `error`. The app writes warnings and errors to its log always, the rest only with
  Settings → Logging → **Debug detail**. `"keep": true` (a partition search with
  `dump`) asks the app to keep the line whatever its level.
  `tool` says which program wrote it: `testdisk` (the default), `photorec` (a deep scan,
  saving found files) or `salvor` (Fix a video file). The app adds TestDisk's lines to
  testdisk.log beside its backups, as Settings → Logging says; a deep scan keeps
  PhotoRec's in photorec.log itself.
- `message`: something TestDisk's text interface shows in a window. `site` names the place
  in TestDisk that sent it. The app logs it and shows it in the Activity panel.

Questions reach the app with the jobs that ask them (Partitions and Repair, milestones M4
and M5). Until then the engine answers every question TestDisk would ask with No and logs
a warning, so nothing is ever confirmed on the user's behalf. Long jobs send their own
events, below.

## Jobs

A long job (a deep scan, or saving found files) runs in a worker process of its own:
the engine starts itself again as `salvor-engine job <kind>`, hands the worker the
request's params on its stdin and passes on everything the worker reports. A crash in the TestDisk core then ends that
job, never the engine, and the engine keeps answering requests while jobs run.

- The worker has its own process group (Linux: its own session), so signals meant for
  the app or the engine never reach it, and upstream's own `kill(0, sig)` never reaches
  them.
- On Linux, when the engine runs through pkexec, the worker opens the source as root and
  then switches to the user who asked (`PKEXEC_UID`, with their groups) before it writes
  anything: recovered files belong to the user, and a folder only they can reach works.
- It reads its control lines without C stdio: a thread waiting in stdio holds the
  stream's lock, and the core's `log_flush()` with no log file is `fflush(NULL)`, which
  takes every stream's lock.

The method that starts a job replies `{"job": n}`; the job's events follow the reply,
each with `"job": n`. `log` and `message` events come from the job too. A job ends with
exactly one `job_finished`, even when its process crashes. It comes once the worker
process has exited, so by then the drive and every file the job wrote are closed. The
same holds for a request answered by a worker (such as `list_dir` or `stage_partitions`):
its reply comes after the worker has exited. On Windows an open file can't be deleted and
a volume with a handle open can't be locked, so this matters before the next write.

```json
{"event": "job_progress", "job": 1, "phase": "main", "pass": 1, "done": 1291386880,
 "total": 2147483648, "files": 4, "elapsed": 2, "eta": 1, "types": {"jpg": 3, "png": 1}}
{"event": "job_finished", "job": 1, "result": "completed", "files": 4, "bytes": 17500,
 "types": {"jpg": 3, "png": 1}, "destination": "/home/me/Recovered", "first_folder": 1,
 "last_folder": 1, "elapsed": 2, "session_saved": false}
```

**job_progress** arrives about once a second while a pass runs.

| Field | |
|---|---|
| `phase` | `blocksize` (finding the block size), `main` (the main search), `bruteforce` (Paranoid: brute force for fragmented files), `keep_corrupted` (keeping partly recovered files), `unformat` (FAT unformat), or with `rebuild`: `rebuild` (reading the space again for pieces of videos, photos and documents), `joining` (putting videos together), `photos` (following each photo from its header), `joining` again (putting photos together), `documents` (following each ZIP-based document from its first entry, joining as it goes), `pdfs` (following each PDF with its own table, joining as it goes), `movies` (following each MP4, MOV, 3GP or AVI video with its own index, joining as it goes), `pngs` (following each PNG picture chunk by chunk, joining as it goes), `sounds` (following each Ogg, FLAC and MP3 file page or frame by frame, joining as it goes), `recordings` (following each MPEG-TS or M2TS recording packet by packet, joining as it goes), `archives` (following each gzip file member by member, unpacking as it goes, joining as it goes), `databases` (laying out each SQLite database page by page from its header), `7z` (following each 7z archive folder by folder from its header, unpacking as it goes, joining as it goes) and `rar` (following each RAR archive header by header from its signature, checking each file as it goes, joining as it goes). `rebuild` reads for pieces of pictures, sound, recordings, gzip files, databases, 7z and RAR archives too. |
| `pass` | PhotoRec's pass number: 0 finds the block size, 1 is the main search. |
| `done`, `total` | Bytes into the partition, and its size. In `bruteforce` the position moves back and forth. In `rebuild`, bytes read of the space searched; in `joining`, runs of pieces looked at, of all of them (videos), or photos joined, of those that broke off (photos); in `photos`, photos followed, of all found by their header. |
| `files` | Files saved so far (in `blocksize`: file headers seen, nothing is saved). |
| `elapsed` | Seconds since the scan started. |
| `eta` | Seconds the pass may still take; left out when it can't be told. |
| `types` | Files saved so far by PhotoRec's format extension (`riff` for a WAV or AVI). |
| `map`, `map_types` | With `map_cells`: the sector map, one number per part of the partition: for the type of file with the most bytes saved from that part, its place in `map_types` (extensions as saved, in lower case: `["jpg", "wav"]`; a riff is saved as a .wav or an .avi), `-1` for nothing saved from it (yet), `-2` for a part the scan doesn't search at all (free space only: in use by the filesystem). Sent together, in the first progress and then only when the map has changed. |
| `newest` | The last five files saved, the newest first: `{"file": "recup_dir.1/f0002048.png", "size": 272, "format": 238}`, `file` from the destination and as finally named (PhotoRec renames some, e.g. `f0008192_notes.zip`), `format` an index or `null`. Sent only when it has changed. |
| `saved` | Files saved so far by their extension as saved, like `types` in `job_finished` (`{"png": 9, "wav": 1}`); sent with `newest`. |

**job_finished**

| Field | |
|---|---|
| `result` | `completed`, `stopped`, `no_space` (the destination filled up; in list mode, a file being checked didn't fit), `cannot_write` (a file couldn't be created there) or `failed` (the job couldn't run, or its process ended unexpectedly). |
| `message` | A sentence for the user; with `failed`, `no_space` and `cannot_write`. |
| `files`, `bytes` | What the scan saved, counted in the folders afterwards. In list mode, what this scan listed. |
| `types` | Files saved (or listed) by their actual extension: PhotoRec renames some (a zip that is a docx). |
| `catalogue` | List mode only: `found.jsonl`, the list in the destination. |
| `destination`, `first_folder`, `last_folder` | The files are in `recup_dir.<first>` to `recup_dir.<last>` in the destination. A second scan into the same folder starts at the next free number. In list mode those folders are gone by the end. |
| `elapsed` | Seconds. |
| `session_saved` | The scan left PhotoRec's session (`photorec.ses`) in the destination, to carry on from later (`resume_from`): after Stop, and when the destination filled up. A scan that finished removes it. |
| `leftover` | With `leftover`: `{"file": "image_remaining.dd", "bytes": n}`, the data no recovered file claimed, in the destination. |
| `map`, `map_types`, `newest`, `saved` | As in `job_progress`, final: the map with `map_cells`, `newest` and `saved` always (empty when nothing was saved). |
| `rebuilt` | With `rebuild`, once it has run (not after Stop in PhotoRec's pass): `videos` when the scan looked for MKV, and `photos` when it looked for JPEG. `videos`: `files` (videos put together from joined pieces), `pieces` (runs of Clusters joined to nothing but at least 10 s long, listed on their own; shorter ones aren't), `proven` and `likely` joins, `unjoined` (runs that end where nothing could be proven to follow), `headerless` (videos left out: no header of their own and none to borrow), `copies` (pieces dropped as copies of a reference file), `clusters` and `headers` found. `photos`: `headers` (photos found by their header), `broken` (of those, ones whose data breaks off), `files` (put back together to the end of the picture), `partial` (as far as their pieces were found), `joins`, `unsupported` (progressive or another kind of JPEG coding it can't follow). `documents`, when it looked for ZIP-based files (PhotoRec's `zip`): `found` (files found by their first entry, on a block), `broken` (of those, ones not whole where they start), `files` (put back together to their end), `partial` (with only some of their entries), `joins`, `unsupported` (encrypted, or packed other than stored or Deflate), `missed` (whole files PhotoRec didn't list, listed here). `pdfs`, when it looked for PDFs: `found` (files found by their header, on a block), `broken` (of those, ones not whole), `files` (put back together with every object), `partial` (with the objects that couldn't be found left blank), `joins`, `missed` (whole files PhotoRec didn't list, listed here). `movies`, when it looked for MP4/MOV (PhotoRec's `mov`) or AVI (`riff`): `found` (videos found by their header, on a block), `broken` (of those, ones not whole), `files` (put back together with every frame), `partial` (with the frames that couldn't be found left blank), `joins`, `missed` (whole files PhotoRec didn't list, listed here). `pngs`, when it looked for PNG, and `sounds`, when it looked for Ogg, FLAC or MP3: `found` (files found by their header, on a block), `broken` (of those, ones not whole), `files` (put back together to their end; for sound, with no gaps), `partial` (to where a piece couldn't be found; for Ogg and FLAC, or to the end with gaps), `joins`, `proven` (joins checked by a CRC: each PNG chunk's, each Ogg page's, each FLAC frame's, or, for an MP3, the LAME tag's CRC of all its sound once the whole file is there), `missed` (whole files PhotoRec didn't list, listed here); `sounds` also `gaps` (pieces that couldn't be found, passed over). `recordings`, when it looked for MPEG-TS (PhotoRec's `ts`) or M2TS (`m2ts`): `found` (recordings found by their first packets, a PAT or SDT with every stream's count from 0, on a block), `broken` (of those, ones that pieces carry on), `files` (put back together until their packets stop inside a block), `partial` (stopping at a block boundary where no piece carries them on, so possibly cut short), `joins` (every one likely: packets have no checksum, so `proven` is 0), `missed` (recordings PhotoRec didn't list, listed here). `archives`, when it looked for gzip files (PhotoRec's `gz`): `found` (gzip files found by their first member's header, on a block), `broken` (of those, ones not whole), `files` (put back together to their end, where the CRC-32 proves every join), `partial` (up to where the next piece couldn't be found; their joins aren't proven), `joins`, `proven` (joins inside a member that ended with its CRC-32 right), `missed` (whole gzip files PhotoRec didn't list, or listed at another size, listed here at theirs). `databases`, when it looked for SQLite databases (PhotoRec's `sqlite`): `found` (databases found by their header, on a block, with a page count SQLite keeps up to date), `broken` (of those, ones not whole), `files` (put back together with every page in use, all of them agreeing), `partial` (with pages left blank, or pages that don't all agree), `joins` (every one likely: nothing in a database proves a join, so `proven` is 0), `missed` (whole databases PhotoRec didn't list, listed here). `7z`, when it looked for 7z archives (PhotoRec's `7z`): `found` (archives found by their signature header, on a block), `broken` (of those, ones not whole, or whose header couldn't be found), `files` (put back together with every file in them checking out against its CRC-32), `partial` (with the parts that couldn't be found left blank), `joins`, `proven` (joins in archives where every file checked out), `missed` (whole archives PhotoRec didn't list, listed here). `rar`, when it looked for RAR archives (PhotoRec's `rar`): `found` (archives found by their signature, on a block), `broken` (of those, ones in pieces or cut short), `files` (put back together to their end), `partial` (cut short before the first file that is missing or doesn't check out, with an end header after the files kept), `joins`, `proven` (every join: each is proven by the CRC-32 of the file it falls in), `missed` (whole archives PhotoRec didn't list, such as the parts of a volume set, listed here), `unchecked` (files in the archives listed that nothing could check). Each has `out_of_memory: true` when it couldn't finish. |

The engine stops every running job when it exits (after `shutdown`, or when the app
closes the channel) and waits for each to finish. A worker whose engine has gone stops
as well. Either way a scan saves its session first.

## Methods

### hello

Must come first.

| Param | |
|---|---|
| `protocol` | `1` |
| `build_id` | The app's own build ID. It must equal the engine's exactly: both come from the same CMake configure, as `VERSION+gitsha.UTCtimestamp`. After an update, an old window could otherwise start a new engine. |
| `token` | Only for the elevated Windows engine. |
| `read_only` | Optional: `true` turns read-only mode on from the start (**set_safety**). |

Result:

```json
{
  "protocol": 1,
  "build_id": "0.1.0+e4a85dcca094.20261209201333",
  "version": "0.1.0",
  "core": {"version": "7.3-WIP", "date": "August 2026"},
  "libraries": {"ext2fs": "1.47.4", "ntfs": "libntfs-3g", "ewf": "20140816", "jpeg": "libjpeg-turbo-3.2.1", "zlib": "1.4",
                "archive": "3.8.11"},
  "os": "Linux, kernel 7.3.7-arch1-1 ...",
  "compiler": "GCC 16.2",
  "platform": "linux",
  "admin": false,
  "read_only": false
}
```

`admin` says whether the engine can read drives: root on Linux, an elevated token on
Windows. `read_only` is read-only mode as it now stands. `libraries.ewf` is libewf's
version, or `none` in a build without it (Windows builds, for now), which can't open
EnCase images; the app then leaves `.E01` out of Open image. `libraries.archive` is
libarchive's version, or `none` in a build without it: a RAR archive in pieces is then
followed only through files stored as they are and parts of files split over volumes,
and its packed files are kept unchecked.

### set_safety

Turns read-only mode on or off (Settings → Safety). While it is on, `commit` and `undo`
are refused with `read_only` before anything is opened: the engine holds the switch, not
only the app's buttons. Requests that make changes without writing them
(`stage_partitions`, `add_partition`…) still work, so a person can look at what a write
would do. It lasts as long as the engine: the app sends it with `hello` and again
whenever it changes.

| Param | |
|---|---|
| `read_only` | `true` or `false`. |

Result: `{"read_only": true}`. A value that isn't `true` or `false` is `bad_params` and
changes nothing.

### list_sources

No params. Result: `{"drives": [Source, ...], "volumes": [Source, ...]}`.

`volumes` are Windows drive letters (`\\.\C:`); on Linux it is empty. An engine
without admin rights usually finds no drives.

### open_source

| Param | |
|---|---|
| `path` | A drive (`/dev/sdb`, `\\.\PhysicalDrive1`), a volume (`\\.\D:`) or an image file. |
| `table` | Optional: a table type to read it as instead of the one TestDisk works out (`intel`, `gpt`, `humax`, `mac`, `none`, `sun`, `xbox`; TestDisk's own list). Left out or `null`, TestDisk's. |
| `disk` | Optional: how to read the drive (**Disk options**, below). Left out, as TestDisk works it out. |

Opens the source read-only, works out its partition table type the way TestDisk
does (or uses `table`), reads the table and closes it again. Result:

```json
{
  "source": Source,
  "geometry": {"cylinders": 121601, "heads": 255, "sectors": 63},
  "hidden_sectors": {"hpa": false, "dco": false, "user_max": 0, "native_max": 0, "dco_max": 0},
  "table": {"type": "intel", "name": "Intel", "detected": true, "detected_type": "intel", "chosen": false},
  "partitions": [Partition, ...],
  "warnings": [{"code": "trim", "title": "...", "text": "..."}, ...],
  "report": "Disk /dev/sdb - 1000 GB / 931 GiB - ...\n..."
}
```

- `table.type` is one of `intel` (MBR), `gpt`, `none` (no table: the whole drive is
  one filesystem), `mac`, `sun`, `xbox`, `humax` or `unknown`; `name` is TestDisk's own
  name for it. `detected` is false when TestDisk found no table and assumed one;
  `detected_type` is the type it found (`null` when it found none) and `chosen` says
  the type in use came from `table`. TestDisk never detects `humax`: it can only be
  chosen.
- `report` is what `testdisk /list` prints for the drive, for "Copy drive report".
- Warning codes: `system_disk`, `lba28_limit`, `hidden_sectors`, `bitlocker`,
  `read_only`, `ewf`, `trim`. Titles and texts are written for the user. `ewf` (an
  EnCase image, which Salvor only reads) comes instead of `read_only`.
- An EnCase image is opened by its first file, `.E01`; libewf finds `.E02` and on
  beside it. TestDisk knows one by its signature (`EVF`, segment 1), so the name doesn't
  matter. Without libewf (`libraries.ewf` is `none` in **hello**: Windows builds, for
  now) TestDisk refuses to open one, so the error is `open_failed`.
- `geometry` is the one in use: TestDisk's, or the one `disk` gave.

Errors: `bad_params` (a `table` or `disk` that isn't as below); `open_failed`.

**Disk options.** `table` and `disk` are taken by every request that opens the drive
(all but `commit`, `undo` and `recover_found`), and the app sends the same ones with
each request for that drive, so every tab reads it the same way:

```json
{"geometry": {"cylinders": 1024, "heads": 16, "sectors": 63}, "sector_size": 4096,
 "safe": true, "direct": true}
```

- `geometry`: any of `cylinders` (above 0), `heads` (1 to 255) and `sectors` (sectors a
  track, above 0), each a whole number; those left out stay TestDisk's. They go through
  TestDisk's own geometry command (`change_geometry_cli`), so with any of them, or
  `sector_size`, chosen the drive's size is cylinders × heads × sectors × sector size,
  the cylinders rounded up, as in TestDisk: it can come to more than the drive holds,
  and reads past its real end fail (`read_failed`).
- `sector_size`: 256, 512, 1024, 1536, 2048, 4096 or 8192 bytes, for an image of a
  drive whose sectors aren't 512 bytes (4Kn drives, some USB cases).
- `safe`: TestDisk's `/safe`: no geometry guessed from the partition table (what the
  system reports still counts).
- `direct`: TestDisk's and PhotoRec's `/direct`, reads past the system's cache
  (O_DIRECT, Linux builds only). Where the drive or its filesystem doesn't allow it,
  the open fails with `open_failed`, saying so.

### list_formats

No params. Every file format PhotoRec can recover, in PhotoRec's own order:

```json
{"formats": [{"index": 0, "extension": "1cd", "description": "1C:Enterprise", "default": true}, ...]}
```

`default` says whether PhotoRec searches for it unless told otherwise. Formats are named
by `index` (several share an extension: `fat`, `sit`, `dump`, `drw`); the app finds a
format's categories in `docs/format-categories.yaml` by its extension and description.

### deep_scan

Starts a deep scan (PhotoRec) as a job. It only reads the source.

| Param | |
|---|---|
| `path` | The drive or image, as for `open_source`. |
| `partition` | `{"start": sector, "size": bytes}` of a partition from `open_source`, or `null` for the whole drive. |
| `destination` | An existing folder, never on the drive being scanned. With `save: "everything"` the files go into `recup_dir.N` folders in it, beside `photorec.log`, and `report.xml` (DFXML) goes into the first. With `save: "list"` it is the search folder: see below. |
| `save` | `everything` (default): every file found is saved, PhotoRec's way. `list`: the files found are listed, not kept, and saved later with `recover_found`. |
| `space` | `free` (only space the filesystem doesn't use: FAT, exFAT, NTFS and ext2/3/4) or `whole` (default). |
| `filesystem` | `ext` for ext2/3/4, which skips their indirect blocks, or `other` (default). |
| `paranoid` | `0` keeps files without checking them, `1` checks them (default), `2` also tries brute force on fragmented files. |
| `keep_corrupted` | Also keep files that fail the checks. Default false. |
| `lowmem` | Use less memory, for very large filesystems. Default false. |
| `expert` | PhotoRec's expert mode. Default false. |
| `formats` | Indexes from `list_formats` to search for; left out, PhotoRec's defaults. |
| `map_cells` | How many equal parts the sector map has, up to 4096; 0 or left out sends no map. |
| `resume_from` | Carry on a scan that stopped: the folder holding its `photorec.ses`. Usually the destination; another folder when the first filled up (`no_space`), and then the old notes are removed once the scan ends. In list mode only the search's own folder. Everything else in the request should be as it was the first time. |
| `region` | Expert: `{"start": sector, "size": bytes}`, any stretch of the drive, searched as if it were a partition (PhotoRec's hidden A key). Not with `partition`, nor with `space: "free"`. |
| `blocksize`, `block_offset` | Expert: PhotoRec looks for the start of a file only at the start of a block. A power of two from the drive's sector size to 1048576 bytes, and where blocks start, from 0 to the block size less a sector, in whole sectors. Left out, PhotoRec finds them. |
| `unformat` | Expert: try to unformat a FAT filesystem first (FAT only). Needs `expert`. |
| `ext_group`, `ext_inode` | Expert, ext2/3/4 only: search only one block group, or the group of one inode (by number). Not both. |
| `leftover` | Expert: once the scan has finished, save the data no recovered file claimed as `image_remaining.dd` in the destination. Needs `expert` and `save: "everything"`; not after Stop. |
| `log` | PhotoRec's log beside what it saves (TestDisk's Create/Append/No Log): `append` (default) adds to the log already there, `create` starts it again, `none` keeps none. A scan that carries on (`resume_from`) always adds to its log. |
| `log_name` | The log's file name, `photorec.log` unless given (TestDisk's `/logname`): a name ending in `.log`, without a folder. The log is only ever written into the destination. |
| `table` | The table type chosen for the drive, as for `open_source`, so `partition` is looked for among the same partitions the app listed. Left out, TestDisk's (with `none` when it finds no table). |
| `signatures` | The text of a `photorec.sig`: PhotoRec's "own custom signatures" (format `custom`), one per line, e.g. `rm 0 0x2e524d46` or `txt 0 "-----BEGIN"`. They are used only when `formats` includes `custom` (or is left out). |
| `rebuild` | After PhotoRec's pass, put Matroska videos (MKV, WebM) and JPEG photos that are in pieces back together and list them too (below): whichever of `mkv` and `jpg` are in `formats`. Needs `save: "list"`. Default false. |
| `references` | With `rebuild`: up to 64 paths of working videos from the same app or camera. A video whose own header is gone borrows one from them, and pieces that are copies of them are dropped. |

The engine checks the params before starting anything and answers `bad_params` with a
message when they won't do; what depends on the drive (a region past its end, a block
size smaller than its sectors, a filesystem that isn't ext for `ext_group`) ends the job
at once, `failed`, with a message. Result: `{"job": n}`. PhotoRec's own settings file
(`~/.photorec.cfg`) is never read, nor any `.photorec.sig` in a home folder: as root
they would be root's. Custom signatures come only from `signatures`.

A scan notes which drive it is of in `drive.json` in the destination (below), in both
modes: carrying on is refused, `failed`, when `resume_from`'s note names another drive,
or (without a note) when its session names another device.

**List mode** (`save: "list"`). PhotoRec still writes each file it finds into the
destination, because its checks read the file back. Once PhotoRec has finished with a
file, the engine adds a line about it to `found.jsonl` in the destination and deletes
the file, so a search needs room for one file at a time (the app asks for 1 GB). A
JPEG's own thumbnail, which PhotoRec saves beside it, is kept as `previews/<id>.jpg`.
At the end the `recup_dir.N` folders go, with PhotoRec's report; `photorec.log` stays.
A second search into the same folder adds to the list, numbering on from the last.

The engine notes which drive the list is of in `drive.json` beside it:
`{"size": 64021856256, "model": "SanDisk Ultra", "serial": "4C530001"}` (model and
serial only when the drive reports them). A list-mode search into a folder whose
`drive.json` is another drive's (a different size, model or serial number) ends at
once, `failed`, with a message: the ids would mix two drives' files. `recover_found`
checks the same note, and writes `saved.jsonl` beside the list (below). The app keeps its own
`choices.json` there too: the files chosen and the names given, while nothing is saved
yet.

`found.jsonl` has one JSON object per line, in the order found:

```json
{"id": 1, "name": "f0002048.jpg", "ext": "jpg", "format": 167, "size": 36702,
 "time": 1563088325, "runs": [[1048576, 36702]], "preview": "previews/1.jpg"}
```

| Field | |
|---|---|
| `id` | The file's number in this list, from 1. |
| `name`, `ext` | PhotoRec's name for it (the sector it starts at, e.g. `f0002048.jpg`; renamed for some formats, e.g. `f0008192_notes.zip`) and the extension. |
| `format` | Its format's index in `list_formats`. |
| `size` | Bytes. |
| `time` | The date inside the file (a photo's EXIF date, a document's own), in seconds since 1970 UTC; left out when it has none. |
| `broken` | `true` for a file kept by `keep_corrupted` that failed the checks. |
| `runs` | Where its data lies on the source: `[byte offset, length]` pairs, in order. These are PhotoRec's own record of the blocks it used (its DFXML report prints the same), data blocks only, the last cut at the size. |
| `preview` | The thumbnail, relative to the list; only for JPEGs that have one. |

Lines are written whole and flushed one at a time, so a reader can follow the list
while the search runs: it should read whole lines only.

**Rebuilt videos** (`rebuild: true`). Once PhotoRec's pass is done, the engine reads
the space it searched again and catalogues every Matroska Cluster in it, whole or cut
where a piece of the file ends, and every video header. Clusters that lie one after
another form runs; a run is joined to the one that follows it in the file only when
the blocks line up and the timestamps fit, and the join is *proven* when the Cluster
it cuts in two then passes its own CRC-32, or *likely* when the video has no CRC-32
(the join then rests on alignment and timing, and the one candidate there is). Each
video put together this way is listed like PhotoRec's files, named `r<sector>.mkv` (or
`.webm`) from where it starts, with:

```json
{"id": 12, "name": "r40960.mkv", "ext": "mkv", "format": 197, "size": 52428800,
 "time": 1765584000, "head": "rebuilt/12.head", "runs": [[20971520, 8388608], [41943040, 44040192]],
 "rebuilt": {"header": "own", "pieces": 2, "proven": 1, "likely": 0, "start": 0, "end": 60.0, "duration": 60.0}}
```

| Field | |
|---|---|
| `head` | A new header for the file, relative to the list, written before its runs when it is saved: the video's own header made to fit what follows (no index of the old file, its length unknown to players, the duration set to what was found), or a borrowed one. |
| `runs` | The pieces after the header, in playing order (not disk order). |
| `rebuilt.header` | `own` (its first piece holds it) or `borrowed` (from a reference file, else from another video found with the same tracks). |
| `rebuilt.pieces`, `proven`, `likely` | Pieces, and how each join between them was made. A video with `pieces` 1 and no joins is a run of Clusters on its own at least 10 s long, with no header of its own. |
| `rebuilt.start`, `end` | The first and last moments it holds, in seconds of the original recording. |
| `rebuilt.duration` | What its own header said the recording lasted; left out when it said nothing. |

A video PhotoRec found whole is listed by PhotoRec as usual; a rebuilt one whose
pieces are a reference file's copy isn't listed.

**Rebuilt photos** (`rebuild: true`, with `jpg` in `formats`). A JPEG has no checksum,
but its coded data is strict (Huffman codes from its own tables, stuffing after every
0xFF, restart markers in order, the end marker exactly after the last block) and a photo
is smooth. The same read of the space catalogues photo headers and blocks that look like
coded data. Each photo is followed from its header; one whose data breaks off is
followed again, and where it breaks every piece of coded data no photo has taken is
tried as what comes next: the one whose first rows of pixels meet the rows above them as
smoothly as the photo's own rows meet each other, and clearly better than any other, is
joined. Joins are always *likely*. A photo is listed as far as it could be followed,
named `r<sector>.jpg`:

```json
{"id": 31, "name": "r2304.jpg", "ext": "jpg", "format": 167, "size": 53025, "replaces": 4,
 "time": 1623053350, "runs": [[1179648, 8192], [1454080, 12288], [1126400, 12288]],
 "rebuilt": {"header": "own", "pieces": 3, "proven": 0, "likely": 2, "picture": 1}}
```

| Field | |
|---|---|
| `runs` | Its pieces in order, the first holding its header; the file is just these. |
| `time` | The date it was taken, from its Exif data, when it has one. |
| `rebuilt.picture` | How much of the picture it holds, 0 to 1: 1 when it runs to its end marker; less when a piece is missing (overwritten, or too small to find), from the top down. |
| `replaces` | The id of PhotoRec's file that starts where this one does (its first piece, and whatever followed it when that passed PhotoRec's checks, or was kept by `keep_corrupted`). The app shows the rebuilt one in its place; the found `files` count leaves the replaced one out. |

A photo PhotoRec found whole isn't listed again. One that breaks off where nothing
follows is left as PhotoRec listed it (no `replaces`); when PhotoRec didn't list it, its
first piece is listed on its own (`pieces` 1). Photos' pieces are looked for at the
filesystem's blocks; with no filesystem, at PhotoRec's own guess of the drive's blocks
(from where the files it found start), up to 4 KiB.

**Rebuilt documents** (`rebuild: true`, with `zip` in `formats`): Word, Excel and
PowerPoint files, OpenDocument files, EPUB books, jars, APKs and every other file built
as a ZIP archive. Each entry carries the CRC-32 of its data, so every join is *proven*.
The same read of the space catalogues every local header, central directory record, end
record and data descriptor, wherever they lie. A file whose entries, table of contents
and end record lie one after another is whole, and left to PhotoRec. Any other is
followed from its first entry: each entry is unpacked to its CRC-32, and where it
breaks off, the piece that carries it on must be vouched for (by the table of contents,
by the sizes and CRC-32 in its local header, or by the entry's own data on both sides).
With the table of contents found (an end record at its place in a block, its first
records matching the entries checked), an entry that can't be put back together is left
out and the next found by its local header. XML entries turn a wrong piece down within
bytes, and Deflate's stored blocks (photos and other data it can't make smaller) at
their next header, so for those the blocks nearby are tried too. A document is listed
when it runs to its end, or with at least two entries, named `r<sector>.<ext>` with the
extension PhotoRec would give it. A whole file PhotoRec didn't list is listed too, once
every entry checks out (`pieces` 1, its `entries` all of `entries_total`): PhotoRec
takes a ZIP header it meets while following a ZIP file for part of that file, so a
broken file can take the whole ones after it down with it.

```json
{"id": 40, "name": "r2048.docx", "ext": "docx", "format": 351, "size": 61234, "replaces": 7,
 "tail": "rebuilt/40.tail", "runs": [[1048576, 16384], [1720320, 24576]],
 "rebuilt": {"header": "own", "pieces": 2, "proven": 1, "likely": 0, "entries": 7, "entries_total": 8}}
```

| Field | |
|---|---|
| `runs` | Its pieces in order, the first holding its first entry. An entry left out isn't in them. |
| `tail` | A new table of contents and end record, relative to the list, written after its runs when it is saved, when it isn't whole: listing the entries it has, where they now are. |
| `rebuilt.entries` | The entries it holds, each checked against its CRC-32. |
| `rebuilt.entries_total` | The entries the file had, from its table of contents; left out when that wasn't found, and it holds its first `entries` up to where it broke off. |
| `replaces` | As for photos. |

**Rebuilt PDFs** (`rebuild: true`, with `pdf` in `formats`). A PDF ends with a table
(cross-reference) that gives the byte offset of every object in it, and the same read of
the space catalogues every `%PDF-` header at a block, every object header, every table
and every `startxref` record. A table is matched to a header by its objects: the first
ones it lists must start where it says, counted from the header, in the header's own
piece. A file whose objects all lie where its table says, one after another, is whole
and left to PhotoRec. Any other is followed from its header, object by object in the
order of their offsets: an object that starts where the table says carries straight on.
Where one doesn't, the file broke inside the object before it, and the piece that carries
it on is the one where the object reads right across the break and the next object
starts at its place: its PDF syntax (only keywords PDF has), packed (Flate) streams
unpacked to their Adler-32 checksum, JPEG pictures to their marker structure, hex and
ASCII85 data to their characters. A join where the break falls inside packed data is
*proven* (the checksum vouches for it), any other *likely*. An object that can't be
found (overwritten, or broken more than once, which a large picture or font in small
pieces often is) is left blank, written as spaces, so every other object stays where the
table says and the file still opens. Tables updated in place (an edited file: each update
adds a table pointing back to the one before) are followed through every update. A PDF is
listed named `r<sector>.pdf`. A whole file PhotoRec didn't list is listed too
(`pieces` 1, all its objects).

```json
{"id": 41, "name": "r4096.pdf", "ext": "pdf", "format": 230, "size": 182044, "replaces": 9,
 "runs": [[2097152, 65536], [-1, 4210], [3145728, 112298]],
 "rebuilt": {"header": "own", "pieces": 2, "proven": 1, "likely": 0, "objects": 41, "objects_total": 42, "blank": 4210}}
```

| Field | |
|---|---|
| `runs` | Its pieces in order, the first holding its header. `[-1, length]` is a blank: that many spaces where an object that couldn't be found was. |
| `rebuilt.pieces` | Pieces read from the drive; blanks aren't counted. |
| `rebuilt.objects`, `rebuilt.objects_total` | The objects it holds, and the objects its table lists. |
| `rebuilt.blank` | Bytes left blank, when there are any. |
| `time` | The date in the file: its `/CreationDate`, or its XMP `CreateDate`. |
| `replaces` | As for photos. |

**Rebuilt MP4, MOV, 3GP and AVI videos** (`rebuild: true`, with `mov` or `riff` in
`formats`). These videos keep an index: an MP4 or MOV its `moov` box (where every frame
of every track is, and how long), an AVI its `idx1` chunk (where every chunk of the
`movi` list is). The same read of the space catalogues every `ftyp` box and `RIFF…AVI `
header at a block, every `moov` and `idx1`, and every place a frame can start: an H.264
or HEVC unit that can begin a frame, a ProRes frame, a JPEG frame, an AVI chunk header.
An index is matched to a header by where it must lie (an MP4's `moov` right after its
`mdat`, an AVI's `idx1` right after its `movi` list, at the same place in a block) and
by its first frames checking out in the header's own piece; an MP4 with its `moov`
before the data (fast start) has it in its first piece. A video whose frames all lie
where its index says, one after another, is whole and left to PhotoRec. Any other is
followed from its header, frame by frame: H.264 and HEVC frames by the lengths of their
units, which must add up to the frame's size, ProRes and JPEG frames by their headers,
AVI chunks by their headers. Where a frame doesn't check out, the piece that carries the
video on is the one in which the next frames do, two or more in a row (one, for very
large frames, when no other piece fits it), found by where their starts lie in a block.
The break is placed at the block between the two pieces where the bytes on each side
read as that video's frames should: H.264 and HEVC data never holds `00 00 00`,
`00 00 01` or `00 00 02` outside a unit's length, and JPEG data never holds `FF`
followed by anything but `00`, a restart marker or the end. Sound, and frames of other
codecs, have no such rule, so a break inside them is a guess. Every join is *likely*:
these formats keep no checksums, and the frame across a join may glitch. Frames that
can't be found are left blank (spaces). The last frames are joined to the index's own
piece. A video is listed named `r<sector>.<ext>`, `ext` from its brand as PhotoRec
names them (`mp4`, `mov`, `3gp`, `3g2`) or `avi`, with the date its `mvhd` box gives.
A whole file PhotoRec didn't list is listed too (`pieces` 1, all its frames). Not yet:
an index split over two pieces, a fragmented MP4 (`moof`), an AVI past its first RIFF
(OpenDML), or a video without its index.

```json
{"id": 52, "name": "r8192.mp4", "ext": "mp4", "format": 180, "size": 10955922, "time": 1680674828,
 "replaces": 11, "runs": [[4194304, 1060864], [-1, 786432], [9437184, 9108626]],
 "rebuilt": {"header": "own", "pieces": 2, "proven": 0, "likely": 1, "frames": 117, "frames_total": 120, "blank": 786432}}
```

| Field | |
|---|---|
| `runs` | Its pieces in order, the first holding its header. `[-1, length]` is a blank: that many spaces where frames that couldn't be found were. |
| `rebuilt.frames` | Video frames that lie whole in its pieces. |
| `rebuilt.frames_total` | The video frames its index lists. |
| `rebuilt.blank` | Bytes left blank. |
| `replaces` | As for photos. |

**Rebuilt PNG pictures and Ogg, FLAC and MP3 files** (`rebuild: true`, with `png`, `ogg`,
`flac` or `mp3` in `formats`). Each is a chain of units: PNG chunks, Ogg pages, FLAC
metadata blocks then frames, MP3 frames (after an ID3v2 tag). The same read of the space
catalogues each file's header at a block (a PNG signature, an Ogg page that starts a
stream, `fLaC`, an ID3v2 tag or a Xing/Info/VBRI frame) and the units that can follow a
break: every PNG chunk header of a known kind, every Ogg page by its stream and number,
every FLAC frame header by its number, and every MP3 frame that starts a run of two.
A file whose units run on to its end where it starts is whole and left to PhotoRec. Any
other is followed from its header, unit by unit, each checked: a PNG chunk by its CRC-32,
an Ogg page by its CRC-32, its stream and its number, a FLAC frame by its header's CRC-8,
its subframes read through to its CRC-16 and its number, a FLAC metadata block by its
form (padding is zeros, comments fill the block exactly, seek points in order); an MP3
frame by its header, the same as the file's others, and (Layer III) by its sound data
starting where the last frame's ends (the bit reservoir), as LAME writes them. Where a
unit doesn't check out, the piece that carries the file on is the one whose units, from
the last one checked whole, check out across the break and land exactly on the unit
catalogued in it, with that unit the one due there; the break is the latest block where
they do. A join is proven when the unit across it is checked by a CRC (or, for an MP3,
when the whole file's sound matches its LAME tag's CRC-16), likely otherwise; a likely
join is taken only when one piece fits (for an MP3, or the one whose first frame alone
follows on). Ogg and FLAC units are numbered, so past a piece that can't be found the
file goes on from the next unit whole (a gap: it plays on). A PNG or MP3 ends where its
pieces run out: a PNG gets an `IEND` chunk, so it opens with the rows it has; an MP3
ends at the earliest place the break can be, so every byte is the file's own. An Ogg
file is named `ogv` when it holds Theora video, `opus` when its sound is Opus, else
`ogg`. Not yet: a PNG chunk broken in more than one place (one large `IDAT`, or pieces
smaller than its chunks) is followed only to its first break; an MP3 without a frame
count (no Xing or VBRI frame) isn't joined.

```json
{"id": 61, "name": "r16384.flac", "ext": "flac", "format": 120, "size": 767281,
 "replaces": 14, "runs": [[8388608, 8192], [4227072, 20480], [5455872, 738609]],
 "rebuilt": {"header": "own", "pieces": 3, "proven": 2, "likely": 0, "start": 0, "end": 6, "duration": 6, "to_end": true}}
```

| Field | |
|---|---|
| `rebuilt.picture` | PNG: how much of the picture its chunks unpack to, 0 to 1. Its `time` is its `tIME` chunk's. |
| `rebuilt.start`, `rebuilt.end` | Sound: the first and last moments it holds, in seconds. |
| `rebuilt.duration` | FLAC, MP3: how long its own header says it is (FLAC's STREAMINFO, an MP3's Xing frame count). |
| `rebuilt.to_end` | Sound: it runs to its end. |
| `rebuilt.gaps` | Ogg, FLAC: pieces that couldn't be found, passed over (it plays on after a gap there). |
| `replaces` | As for photos. |

**Rebuilt recordings** (`rebuild: true`, with `ts` or `m2ts` in `formats`): MPEG
transport streams, as TV recorders, set-top boxes, screen recorders and camcorders
(AVCHD, HDV) write them, in 188-byte packets (`ts`) or 192-byte ones with an arrival
time before each (`m2ts`). Followed by the same engine as pictures and sound, a packet
at a time. A recording starts with a PAT (or SDT) whose CRC-32 is right, then packets of
at least three streams each counted from 0. The read of the space follows runs of
packets and catalogues the first packet of each block where a run starts, or where the
streams' counters show another file's packets begin, by its stream, its counter and its
time: its arrival time (`m2ts`) or the clock (PCR) of the first packet from it on that
has one (`ts`). A packet is checked by its header, its stream (one the PMT lists), its
counter (each stream's goes up by one) and its times; a packet the receiver marked
damaged, or a counter that jumps inside a block, is damage in the recording, not a
break. Where the packets stop checking out, the piece that carries the recording on is
the one whose first packet lies just that far into its block, whose packets go on
counting several of the recording's streams from where it left off, and whose times
follow on within the steps the recording keeps to. Packets have no checksum, so every
join is likely, and one is taken only when no other piece fits as well. A recording has
no end of its own: one whose packets stop inside a block runs to its end; one that stops
at a block boundary, with nothing found to carry it on, may have been cut short there,
and ends at that boundary, so every byte is its own. A 192-byte recording is named
`m2ts` (`tod` when its PMT says JVC's SDVS), a 188-byte one `ts` (`m2t` when it says
HDV's TSHV). Not yet: two recordings made with the same settings, whose times run
alongside, can't always be told apart right after a break; copies of one recording
make every join ambiguous, so they aren't joined; packets the receiver dropped without
a trace end the recording at the next block boundary; small pieces (under about 64 KiB
at high bit rates) or 512-byte blocks carry less to go on, so fewer joins are found.

```json
{"id": 72, "name": "r2432.m2ts", "ext": "m2ts", "format": 182, "size": 1234368,
 "replaces": 9, "runs": [[1245184, 65536], [2301952, 32768], [1486848, 1136064]],
 "rebuilt": {"header": "own", "pieces": 3, "proven": 0, "likely": 2, "start": 0, "end": 5.96, "to_end": true}}
```

| Field | |
|---|---|
| `rebuilt.start`, `rebuilt.end` | Recordings: from 0 to the time its clock (PCR) covers, in seconds. |
| `rebuilt.to_end` | Recordings: its packets stop inside a block (not cut off at a block boundary). |
| `replaces` | As for photos. |

**Rebuilt gzip files** (`rebuild: true`, with `gz` in `formats`): files packed with
gzip, one or more members each ending with the CRC-32 and size of what it unpacks to.
Each file found by its first member's header on a block is unpacked as it goes. Where
the packed data stops making sense, or the unpacked content stops checking out, the
piece that carries it on is searched for near it: a candidate is taken, one piece at a
time, when its first 4 KiB (its first block, when blocks are larger) unpack into the
content carrying on correctly, with at least 4 KiB of what they unpack to checked as
XML, or when it runs to the member's end with the CRC-32 right. Only XML content
(GnuCash books, compressed SVG pictures, `.xml.gz` and the like) is checked this way:
random data unpacked with a text file's code tables still reads as text until its block
ends, 2 to 30 KiB later, so text, tar archives and other content can't prove a join and
are left to PhotoRec. The CRC-32 at the end of the member proves every join in it, or
none. A member that unpacks to its end with the CRC-32 wrong is first taken to have
broken off just before (what lies on from a break can unpack to an end within bytes),
and a piece is searched for there; a file where none is taken isn't trusted at all, and
nor is one where a piece runs to the end with it wrong after at least 512 packed bytes
and no other piece is taken for that break. A file whose next piece couldn't be found is kept up to the
break, `to_end: false`, with its joins likely. A CRC-32 and size split over a break are
joined too. Pieces are looked for up to 4096 blocks either side of the break. Whole
gzip files PhotoRec listed at another size (it knows a gzip file's size only when the
first member ends inside its first block) are listed again at theirs. A file is named
`tar.gz` when it holds a tar archive, `xml.gz` when it holds XML, else `gz`, or the
name PhotoRec gave what it found inside (`gnucash`, `als`, `bam`…).

```json
{"id": 5, "name": "r2904.xml.gz", "ext": "xml.gz", "format": 144, "size": 136677, "time": 1723198272,
 "replaces": 2, "runs": [[1486848, 24576], [1355776, 24576], [1093632, 24576], [1253376, 8192],
 [1646592, 24576], [1544192, 16384], [1208320, 8192], [1183744, 5605]],
 "rebuilt": {"header": "own", "pieces": 8, "proven": 7, "likely": 0, "to_end": true}}
```

| Field | |
|---|---|
| `ext` | Can have two parts (`tar.gz`, `xml.gz`): the name ends with it. |
| `rebuilt.to_end` | gzip files: it unpacks to its end and its CRC-32 is right. |
| `time` | The first member's own time (gzip's MTIME), when it has one. |
| `replaces` | As for photos. |

**Rebuilt SQLite databases** (`rebuild: true`, with `sqlite` in `formats`): databases
written by SQLite 3.7.0 or later, whose header keeps the number of pages up to date.
Each database found by its header on a block is laid out from there, page by page. Each
page is checked against what the page that names it says it must be: a table page holds
rows numbered between two of its parent's keys, an index page keys between its
parent's, an overflow page the rest of a long row, a free list page a list of free
pages. A piece runs on until a page in it isn't what it must be. The piece that carries
the database on is then looked up by what the missing page must hold, among the table
and index pages, overflow pages and free list pages seen while the space was read, or
found next to the pieces either side. Pages that can't be found are left blank, and so
are pages only they named. Pages on the free list hold deleted rows nobody reads, so
they needn't be found, and aren't counted. A database is `consistent` when every page
in use is there, each is what the page naming it says, and every index holds the same
rows as its table (as many, with the same row numbers), as SQLite's own check has it.
Databases that aren't are laid out again once every consistent one has kept its pieces,
so a piece goes to the database it fits best. Joins are always likely.

```json
{"id": 2, "name": "r2816.sqlite", "ext": "sqlite", "format": 291, "size": 274432, "replaces": 1,
 "runs": [[1441792, 16384], [1236992, 24576], [1277952, 16384], [-1, 32768], [1122304, 24576],
 [1306624, 24576], [1163264, 16384], [1064960, 16384], [1376256, 16384], [1347584, 16384],
 [1085440, 16384], [-1, 12288], [1200128, 28672], [1462272, 12288]],
 "rebuilt": {"header": "own", "pieces": 12, "proven": 0, "likely": 11, "pages": 224,
 "pages_total": 268, "blank": 45056, "consistent": false}}
```

| Field | |
|---|---|
| `runs` | `[-1, n]`: n bytes left blank (saved as spaces). |
| `rebuilt.pages`, `rebuilt.pages_total` | Pages in use that are there, and all pages in use (the free list's aren't counted). |
| `rebuilt.blank` | Bytes left blank, when any. |
| `rebuilt.consistent` | Every page in use is there, each where the page naming it says, and every index holds its table's rows. Otherwise some pages may come from another copy of the same database. |
| `replaces` | As for photos. |

**Rebuilt 7z archives** (`rebuild: true`, with `7z` in `formats`): archives packed by
7-Zip (or anything that writes 7z) with LZMA or LZMA2, with or without the x86 filter
(BCJ). An archive's first 32 bytes say where its header lies, how long it is and its
CRC-32; the header is looked for by that CRC-32 among the places a whole number of
blocks from the archive's start, and says where each folder's packed stream lies and
what it unpacks to, with a CRC-32 for each file. Each folder is unpacked from its start,
through the pieces found so far. Where unpacking goes wrong, the break lies at one of
the blocks just before, and the piece after it is the one with which LZMA2 reaches the
exact end of its next chunk (chunks are at most 64 KiB): wrong data almost never does.
With LZMA, which has no chunks, the piece is the one that unpacks 16 KiB without error.
A piece that unpacks a long way before going wrong may be right with another break after
it, and is tried with one; pieces are looked for up to 4096 blocks either side of the
break. Data LZMA2 keeps as it is (what didn't pack smaller) isn't checked by unpacking:
when a file's CRC-32 is wrong, a join in such data is moved a block at a time until it
is right. The CRC-32 of every file proves every join, or none. A folder whose next piece
couldn't be found is left blank from the block where it went wrong; the folders after it
start where the header says. Not followed: encrypted archives, PPMd, BZip2, Deflate,
BCJ2, dictionaries over 256 MiB, and archives whose header lies in another piece than
its end. Breaks closer together than an LZMA2 chunk, more than one break in data kept as
it is, or a photo in an archive found with 512-byte blocks (wrong pieces unpack nearly
as far as the right one there) can leave part of an archive blank.

```json
{"id": 2, "name": "r2168.7z", "ext": "7z", "format": 4, "size": 248271, "replaces": 1,
 "runs": [[1110016, 12288], [1216512, 12288], [1327104, 8192], [1171456, 16384], [1077248, 8192],
 [1232896, 8192], [-1, 69632], [1368064, 12288], [1089536, 16384], [1265664, 16384],
 [1126400, 16384], [1056768, 8192], [1146880, 16384], [1433600, 12288], [1462272, 8192],
 [1343488, 6607]],
 "rebuilt": {"header": "own", "pieces": 15, "proven": 0, "likely": 14, "to_end": false,
 "entries": 2, "entries_total": 4, "blank": 69632}}
```

| Field | |
|---|---|
| `runs` | `[-1, n]`: n bytes left blank (saved as spaces). |
| `rebuilt.entries`, `rebuilt.entries_total` | Files in the archive that check out against their CRC-32, and all files in it. |
| `rebuilt.to_end` | 7z archives: every folder unpacks to its end and every file in it checks out. |
| `rebuilt.blank` | Bytes left blank, when any. |
| `replaces` | As for photos. |

**Rebuilt RAR archives** (`rebuild: true`, with `rar` in `formats`): RAR 4 and RAR 5
archives, the parts of a volume set (an archive split into several files) included. An
archive is a row of headers, each with its own CRC (RAR 5: a CRC-32; RAR 4: its low 16
bits) and saying how much data follows it; a file's header holds the CRC-32 of what the
file unpacks to. While the space is read, every file, service and end header is noted
wherever it lies, by its layout and its CRC. Each archive is followed from its
signature, header by header. Where the next header isn't where the last piece puts it,
the piece that carries the archive on starts with a header noted earlier, lying as far
from a block boundary as that header would unbroken (the 64 nearest are tried). The
break lies at one of the blocks of the file's data before that header: the one with
which the file checks out. Data stored as it is is checked against its CRC-32; packed
data is unpacked by libarchive to its CRC-32 and size (RAR 5: only where the packed
data's own block headers line up from the file's start to its end). The part of a file
that goes on in the next volume carries the CRC-32 of its own data and is checked by it.
So each join is proven by the CRC-32 of the file it falls in. Before an archive is
listed, every file it keeps is checked again, since a header found where the piece
before puts it says nothing of the data before it; the archive ends before the first
file that doesn't check out or whose next piece couldn't be found, with an end header
after it (`tail`) so that it opens. A file whose data lies whole before such a break
(which then falls in the next header) is kept when it checks out. Files nothing can check are kept as they lie and
counted in `unchecked`: the last part of a file split over volumes (its CRC-32 is the
whole file's), a file with only a BLAKE2 hash, an encrypted file, a file packed by RAR
1.5 or with RAR 7's larger dictionaries (libarchive doesn't unpack those), and in a
build without libarchive every packed file. Not followed: archives whose headers are
encrypted, a second break in one file's data, and a break inside a header (the archive
ends before that header). Places for
one break are tried until 512 MiB has been unpacked (16 GiB for all archives); files
are checked until 64 GiB has been unpacked over all archives, and an archive is cut
short before a file past that. PhotoRec keeps a RAR archive only up to the usual end
header, so never a part of a volume set but the last: a whole archive it didn't list is
listed here at its real size.

```json
{"id": 2, "name": "r2357.rar", "ext": "rar", "format": 261, "size": 319148,
 "runs": [[1206784, 42496], [1291776, 87552], [1054208, 76288], [1250304, 39424], [1132032, 73388]],
 "rebuilt": {"header": "own", "pieces": 5, "proven": 4, "likely": 0, "to_end": true,
 "entries": 5, "entries_total": 5, "unchecked": 0}}
{"id": 3, "name": "r2698.rar", "ext": "rar", "format": 261, "size": 484, "tail": "rebuilt/3.tail",
 "replaces": 1, "runs": [[1381376, 476]],
 "rebuilt": {"header": "own", "pieces": 1, "proven": 0, "likely": 0, "to_end": false,
 "entries": 1, "unchecked": 0}}
```

| Field | |
|---|---|
| `rebuilt.to_end` | The archive runs to its own end header. |
| `rebuilt.entries` | The files it keeps (not folders). |
| `rebuilt.entries_total` | With `to_end` only: all its files. A RAR archive says nowhere how many it holds, so one cut short has none. |
| `rebuilt.unchecked` | Of the files it keeps, those nothing could check against a CRC-32. |
| `tail` | When it is cut short: the end header written after its runs when it is saved. |
| `replaces` | As for photos: here, PhotoRec's file for the same archive, at the size PhotoRec gave it. |

### trim_check

Reads 64 samples, spread evenly, of the space a partition's filesystem doesn't use (FAT,
exFAT, NTFS, ext2/3/4): where deleted files were. Free space that is blank (all zeros,
or all ones) everywhere has nothing to find: an SSD or memory card that erases deleted
data (TRIM) returns that. It reads 256 KiB at most and only reads.

| Param | |
|---|---|
| `path` | The drive or image. |
| `partition` | `{"start": sector, "size": bytes}` from `open_source`. |
| `table` | As for `deep_scan`. |

```json
{"free_known": true, "free": 31744000, "samples": 64, "blank": 64, "unreadable": 0}
```

`free_known` is `false`, alone, when PhotoRec can't read the filesystem's free space
(another filesystem, or none). Errors: `bad_params`, `open_failed`.

### recover_found

Saves files a list-mode search found, as a job: reads each one from the source at its
runs and writes it under the name asked for. It only reads the source.

| Param | |
|---|---|
| `path` | The drive or image the files were found on. |
| `catalogue` | The search's `found.jsonl`. |
| `destination` | An existing folder, never on the source. |
| `files` | `[{"id": n, "name": "Holiday.jpg"}, ...]`: the ids from the list, each at most once, and the names to save them under. A file without `name` keeps the one it was found with. |
| `copy` | Optional, `true` for a copy to look at rather than a save: it isn't noted in `saved.jsonl`. |

The source must be the drive the list was made from: when the list's `drive.json`
gives a size, model or serial number the source doesn't have, the job ends at once,
`failed`, with "This isn't the drive these files were found on…", and nothing is read.
A drive found at another path (`/dev/sdc` today, `/dev/sdb` when it was searched) is
still the same drive. Lists made before `drive.json` existed aren't checked.

Names are checked before anything starts, by rules that work on Linux and Windows: not
empty, at most 240 bytes (room for " (2)"), not `.` or `..`, no `/ \ : * ? " < > |`
or control characters, not ending in a dot or a space, and not a name Windows keeps
for devices (`CON`, `PRN`, `AUX`, `NUL`, `COM1`–`COM9`, `LPT1`–`LPT9`, with or
without an extension). The app's rename field uses the same rules.

- A rebuilt video (with `head` in the list) is written as its header, then its runs.
  A rebuilt document in part, or a RAR archive cut short (with `tail`), is written as its
  runs, then its tail.
  A blank run (`[-1, length]`, in a PDF or an MP4, MOV or AVI video) is written as that
  many spaces.
- Nothing is written over: a name that's taken becomes `Holiday (2).jpg`, `(3)`, ...
- Files are saved in the order they lie on the source, which a spinning drive reads
  fastest, and get their `time` as their modification time.
- What the source can't read is written as zeros, and the file is reported `damaged`.
  Files are read 1 MiB at a time. A chunk the drive can't read whole is read again
  4 KiB at a time (or a sector, if that's bigger), so a bad sector costs only that
  piece. After 16 bad pieces in a row, counted across the file's chunks, pieces
  aren't read any more: each next chunk is tried once, whole, and the first that
  reads starts the count again. A long dead patch then costs one failed read per MiB
  rather than 256, though each can still take the drive seconds.
- Each file saved is noted in `saved.jsonl` beside the list as it's done, one line
  each, flushed: `{"id": 1, "name": "Holiday.jpg", "folder": "/media/me/Backup"}`,
  with `"damaged": true` when it has gaps. Not for `copy: true`.
- On Linux through pkexec, the list is read and the files written as the user who asked,
  as with `deep_scan`.
- A file that isn't saved whole (stopped, or no room) is removed.

Progress, about once a second:

```json
{"event": "job_progress", "job": 2, "phase": "saving", "done": 4194304, "total": 9437184,
 "files": 3, "count": 8, "elapsed": 1, "eta": 1}
```

`done` and `total` are bytes; `files` how many are done, of `count`.

**job_finished**: `result` is `completed`, `stopped`, `no_space` (the destination
filled up: what was saved stays, the rest isn't tried) or `failed` (the source or the
list couldn't be read), with `message` for the last two.

```json
{"event": "job_finished", "job": 2, "result": "completed", "files": 2, "bytes": 51510,
 "destination": "/media/me/Backup", "saved": [{"id": 1, "name": "Holiday.jpg"},
 {"id": 3, "name": "f0006144.wav", "damaged": true}], "failed": [{"id": 9, "message": "It isn't in the list of found files."}]}
```

`saved` has each file's name as saved, from the destination; `failed` each file that
wasn't, with why.

### list_dir

Lists one folder of a partition's filesystem, read by TestDisk's own code for it: FAT12,
FAT16, FAT32, exFAT, NTFS and ext2/3/4 (TestDisk's List). ReiserFS isn't browsed. Runs
in a worker process, like a job, so a damaged filesystem that crashes the core ends
only that request; the reply comes when the folder has been read. It only reads.

| Param | |
|---|---|
| `path` | The drive or image. |
| `partition` | `{"start": sector, "size": bytes}` from `open_source`, or a partition from `search_partitions` or `check_partitions` with its `td`: one that was found but isn't in the table yet (TestDisk's P on a search's results). |
| `table` | As for `deep_scan`. |
| `inode` | Optional: the folder, by the `inode` its entry had. Left out, the root. |
| `deleted` | Optional, `true` to list deleted files and folders too, where the filesystem keeps them (FAT, exFAT, ext2/3/4: `can_show.deleted`). |
| `streams` | Optional, `true` to list NTFS's alternate data streams (`can_show.streams`). |
| `system` | Optional, `true` to list NTFS's own files (`$MFT`, `$Bitmap`…): Expert mode. |
| `treat_as` | Optional: read the partition as this filesystem whatever its boot sector says (TestDisk's Type, "not saved on disk"): `fat12`, `fat16`, `fat32`, `exfat`, `ntfs`, `ext2`, `ext3` or `ext4`, as `open_source` names them in `fs`. Nothing is written. |
| `changes` | Optional: the drive's pending changes (**Changes**). The drive is read as if they were written, so a partition in a pending table can be browsed. |

```json
{"root": 0, "inode": 0, "can_show": {"deleted": true, "streams": false},
 "entries": [{"name": "DCIM", "inode": 2, "kind": "folder", "size": 0, "time": 1720942242, "mode": 16877},
             {"name": "_LDPIC.JPG", "inode": 11, "kind": "file", "size": 4089, "time": 1720942242,
              "mode": 33261, "deleted": true}]}
```

`kind` is `folder`, `file`, `link` or `other`; `time` the modification time (Unix
seconds; FAT keeps local time, which is read as this computer's time zone) and left out
when the filesystem has none; `mode` the Unix mode TestDisk gives; `stream` is
`true` for an alternate data stream (its `name` is `file:stream`). `.` and `..` are
left out. `root` is the root folder's inode (0 on FAT12/16). A deleted FAT entry's first letter is gone, and TestDisk shows `_`.

Errors: `bad_params`; `open_failed` (the drive or image can't be opened);
`no_partition` (no partition at that start and size: open the source again);
`unsupported` (a filesystem Salvor doesn't browse, or none: the message points to
Deep scan); `not_built` (this build hasn't the library for it, e.g. ext on Windows);
`damaged` (the filesystem or the folder can't be read, or isn't the one `treat_as`
chose); `drive_changed` and `read_failed` (the pending changes, as for `check_partitions`);
`worker_failed` (the worker ended without answering).

### copy_files

Copies files and folders out of a partition, as a job (TestDisk's copy, `c` and `C`).
It only reads the source.

| Param | |
|---|---|
| `path`, `partition`, `table`, `treat_as`, `changes` | As for `list_dir`. |
| `deleted`, `streams`, `system` | As for `list_dir`: what a folder's copy takes in. |
| `destination` | An existing folder. |
| `keep_folders` | Optional, default `true`: each item goes under its path from the partition's root (`/DCIM/100CANON/IMG_0001.JPG` → `DCIM/100CANON/IMG_0001.JPG` in the destination). `false` puts each item straight in the destination. |
| `items` | `[{"inode": n, "name": "...", "path": "/DCIM/100CANON", "kind": "file" or "folder", "size": n, "time": t, "mode": m, "deleted": true}]`: entries from `list_dir`, with their `path` from the root (starting with `/`). `size`, `time`, `mode` and `deleted` are optional. A file from `ntfs_deleted` has `"undelete": true`: TestDisk's NTFS undelete recovers it, with each named data stream beside it as `name_stream`. |

- A folder is copied with everything in it. A folder that leads back to one it's
  inside is skipped, and folders more than 64 deep are reported `too_deep`.
- Nothing is written over: a name that's taken becomes `notes (2).txt`, `(3)`, …;
  a folder that's already there is used.
- Names are made safe for Linux and Windows on any filesystem: `< > : " / \ | ? *`
  and control characters become `_`, no name ends in a dot or a space, Windows' device
  names (`CON`, `NUL`, `COM1`…) get a `_` in front, and long names are cut at a whole
  character (240 bytes).
- Each file gets its modification time. A file is written in a hidden
  `.salvor-copying-<n>` folder in the destination and moved into place when done, so a
  half-written file never has the real name; the folder is removed at the end.
- On Linux through pkexec, files are written as the user who asked.

Progress, about once a second; the job counts what it will copy first:

```json
{"event": "job_progress", "job": 3, "phase": "copying", "files": 2, "bytes": 12392,
 "files_done": 1, "bytes_done": 5000, "current": "/DCIM/100CANON/IMG_0001.JPG"}
```

**job_finished**: `result` is `completed`, `stopped`, `no_space` (the destination
filled up), `cannot_write` (a file or folder couldn't be created there) or `failed`
(the source couldn't be read), with `message` for the last three.

```json
{"event": "job_finished", "job": 3, "result": "completed", "copied": 2, "partial": 0,
 "failures": 0, "files": 2, "bytes": 12392, "destination": "/home/me/Recovered", "failed": []}
```

`partial` counts files copied with parts the drive couldn't read (kept, and in
`failed`). `failed` lists at most 100: `{"path": "/DCIM/x.jpg", "reason": r}`, `r`
one of `partly_read`, `unreadable` (a folder that couldn't be read, or a deleted NTFS
file with nothing left to recover), `too_deep`, `not_built`, `no_space` and
`cannot_write`.

### ntfs_deleted

Finds an NTFS partition's deleted files, as a job (TestDisk's Undelete on NTFS,
`ntfs_udl.c`): every MFT record no longer in use whose file still has data that no other
file has taken. Only reads.

| Param | |
|---|---|
| `path`, `partition`, `table`, `treat_as`, `changes` | As for `list_dir`. |

Progress: `{"event": "job_progress", "job": 4, "phase": "scanning", "done": 4096, "total": 65536}`,
in MFT records.

**job_finished**: `result` is `completed`, `stopped` (with what was found so far) or
`failed` (not NTFS, or its records can't be read; with `message`).

```json
{"event": "job_finished", "job": 4, "result": "completed", "count": 1,
 "entries": [{"inode": 64, "name": "Old notes.txt", "folder": "Documents", "kind": "file",
              "size": 204, "time": 1720942242, "streams": 1}]}
```

`folder` is the name of the folder the file was in, when the record still says (not its
whole path); `streams` counts named data streams, when there are any. `size` is the
file's main data. To recover entries, give them to `copy_files` with `"undelete": true`.

### save_file_list

Writes a list of every file and folder on a partition to a CSV file, as a job (TestDisk's
`/cmd … list,recursive,fullpathname`). Only reads the source.

| Param | |
|---|---|
| `path`, `partition`, `table`, `treat_as`, `changes` | As for `list_dir`. |
| `deleted`, `streams`, `system` | As for `list_dir`: what the list takes in. |
| `file` | The CSV file to write, in a folder that exists. A file there already is replaced. |

The file is UTF-8 with a byte order mark, so spreadsheet programs read it right: a header
line `Path,Size,Modified,Kind,Deleted`, then one line per entry, e.g.
`"/DCIM/IMG_0001.JPG",5000,2024-07-14 09:30:42,file,`. The modified time is in this
computer's time zone; `Kind` is as for `list_dir`, or `stream`; `Deleted` is `yes` or empty.
Folders have no size.

Progress: `{"event": "job_progress", "job": 5, "phase": "listing", "files": 120, "folders": 9, "current": "/DCIM"}`.

**job_finished**: `result` is `completed`, `stopped` (the list so far is kept),
`no_space`, `cannot_write` or `failed`, with `files`, `folders`, `unreadable` (folders
that couldn't be read) and `file`.

### commit

Writes changes to a drive or image: the only request that writes to one. Everything
else opens drives read-only, and requests that change a drive (from M4 on) return their
changes instead (**Changes**, below); the app keeps them, shows them in Review changes,
and sends them here once the person presses Write. Runs in a worker process, like
`list_dir`; the reply comes when it is done. In order, and each step only if every one
before it worked:

1. The drive is opened to write, and only if nothing else is using it. Linux opens a
   drive exclusively (`O_EXCL`, with no second try without it), which fails while any
   of its partitions is mounted or held by swap, RAID, LVM or an encrypted volume, and
   locks an image file (`flock`). Windows opens an image with no sharing. For a drive
   (`\\.\PhysicalDriveN`) it first locks and dismounts every volume on it
   (`FSCTL_LOCK_VOLUME`, `FSCTL_DISMOUNT_VOLUME`), which fails while a file on one is
   open; for a volume (`\\.\E:`), that volume. They stay locked until the commit ends,
   then mount again. The drive Windows runs from is refused: it can't be locked.
2. Each change's place is read: it must hold the change's `old` bytes, or already its
   `new` ones (a write that stopped part-way, sent again: those are skipped). Anything
   else and nothing is written.
3. The old bytes are saved in the backup file, which must not exist yet, and synced to
   its disk. On Linux through pkexec this step runs as the user who asked
   (`PKEXEC_UID`), in a process of its own: the file is theirs and a folder only they
   can reach works, while the rest of the commit keeps admin rights for step 5.
4. The new bytes are written and synced, the system's copy of those blocks is dropped,
   and each change is read back from the drive and compared.
5. Windows reads the drive's partition table again (`IOCTL_DISK_UPDATE_PROPERTIES`)
   while its volumes are still locked. Linux asks the kernel to read the partition
   table again (`BLKRRPART`), and asks
   again for a second while it answers that the drive is busy (udev often still has a
   partition open just then). If it stays busy and `layout` was sent, the engine
   compares the partitions the kernel knows (`/sys/dev/block/MAJ:MIN`) with `layout`
   and changes them one at a time (`BLKPG`, as `partx -u` does): deletes, then size
   changes, then additions. A partition in use can't be deleted or moved, so it keeps
   its old place; the others take their new ones. An extended partition is added as the
   small stub Linux makes for one (1 KiB, or one sector where sectors are larger).

| Param | |
|---|---|
| `path` | The drive or image. |
| `changes` | The changes to write (**Changes**): at most 5 MiB of new bytes at once. |
| `backup` | The backup file to make, a full path; it must not exist. The app chooses it, on another drive (a folder on the drive being written can't be used anyway: its partition would be mounted, and step 1 refuses). |
| `drive` | Optional: an object kept as it is in the backup file (the app puts the drive's model, serial and size there, to find the drive again for Undo). |
| `size` | Optional: the drive's size in bytes when the changes were made; refused if it has changed. |
| `layout` | Optional: the partition table after the write as Linux numbers it, as `stage_partitions` gives it: `[{"number", "start", "size", "extended"}]`, in bytes. Used in step 5. |
| `layout_before` | Optional: the same before the write. Kept in the backup file for Undo. |

A layout has at most 256 entries; each `number` is 1 to 256 and appears once, `start`
and `size` are whole numbers of bytes (`size` above 0) within the drive, and
`extended`, if given, is true or false. Anything else is `bad_params`.

```json
{"written": 1024, "changes": 2, "already": 0, "backup": "/home/me/Salvor backups/sdb 2026-12-23 210405.json",
 "reread": "done"}
```

`written` is the bytes written, `changes` how many changes there were, `already` how many
the drive held already. `reread` is `done`, `not_needed` (an image, or a partition rather
than a whole drive), `partly` or `failed`. With `partly` and `failed` comes
`reread_message`: the write is complete, but the system keeps the old place of some
partitions (`partly`, the message names them) or all of them (`failed`) until it
restarts or the drive is plugged in again. When the engine knows which partitions kept
their old place, `reread_kept` lists them: `[{"number": 1, "name": "sdb1"}]`, the number
as in `layout` and the name the system gives the partition.

**The backup file** is one line of JSON:

```json
{"salvor_backup": 1, "made": "2026-12-23T21:04:05Z", "device": "/dev/sdb", "size": 64021856256,
 "drive": {"model": "SanDisk Ultra", "serial": "4C530001"}, "changes": [{"offset": 0, "old": "…", "new": "…"}],
 "layout_before": [{"number": 1, "start": 1048576, "size": 63999999488}]}
```

`made` is UTC; `changes` holds every change sent, `old` as the drive held it;
`layout_before` is there when the commit was sent one. Undo sends them back.

Errors, and nothing is written for any but the last three: `read_only` (read-only mode
is on, **set_safety**); `bad_params` (changes that
aren't valid, overlap, lie past the end of the drive, or are more than 5 MiB);
`in_use` (the message names what, on Windows the drive letter); `system_disk` (Windows
runs from that drive); `open_failed` (can't be opened to write: not found, read-only,
no admin access, or not a drive or image); `ewf_image` (an EnCase image: its file
holds compressed chunks, not the drive's sectors, so Salvor never writes to one);
`drive_changed` (a place holds
neither the old nor the new bytes, or the size differs: make the changes again);
`read_failed`; `backup_failed`. Then `write_failed` (stopped part-way, or the drive
didn't confirm it), `verify_failed` (it doesn't read back as written) and
`worker_failed`: some changes may have reached the drive, and the message names the
backup that Undo can use.

### undo

Puts back what a commit wrote, from its backup file: the app reads the file and sends
its `changes`. The same steps as `commit`, the other way (each place must hold the
written bytes, or the old ones already), without a backup of its own: the one it comes
from holds both.

| Param | |
|---|---|
| `path` | The drive or image. |
| `changes` | The backup file's `changes`, as they are. |
| `size` | Optional: the backup's `size`; refused if the drive's differs (another drive). |
| `layout` | Optional: the backup's `layout_before`, used as `commit` uses its `layout`. |

The reply is as for `commit`, without `backup`. Errors as for `commit`; `drive_changed`
means something has written there since, and undoing would overwrite it.

### check_partitions

TestDisk's Analyse: reads the partition table on the drive and checks it, or checks a
list the app has changed. Runs in a worker process, like `list_dir`, and only reads.

| Param | |
|---|---|
| `path` | The drive or image. |
| `table` | As for `open_source`. |
| `partitions` | Optional: a list `search_partitions` or an earlier check gave, with statuses or types changed (at most 1024). Left out, the table on the drive. |
| `changes` | Optional: the drive's pending changes (**Changes**): the drive is read as if they were written. |
| `headers` | Optional, not with `partitions`: a folder for TestDisk's `header.log` (`/saveheader`). For each partition in the table, a 512-byte line saying where it is, then its first 256 sectors, are added to the end of the file, written as the user. |

```json
{"partitions": [Partition, ...], "valid": true, "can_write": true,
 "messages": ["Partition sector doesn't have the endmark 0xAA55"]}
```

With `headers`, also `"headers": "<folder>/header.log"`.

- `partitions` each carry `statuses` and `td` (**Partition**, below).
- `valid` is TestDisk's structure check: true when the list can be one table (no two
  partitions overlap, no more than four primary ones in an MBR, logical ones inside
  one extended partition, …). TestDisk writes only a valid list.
- `can_write` is false for a table type TestDisk doesn't write (it writes Intel and GPT),
  and `cannot_write` then says why and what to do instead, for the user.
- `messages`, only when reading the table on the drive: what TestDisk's Analyse shows
  about it, one line each (an MBR that's gone says "Partition sector doesn't have the
  endmark 0xAA55").
- The table on the drive is listed without the extended partitions that hold logical
  ones, as a search lists it: TestDisk makes them again when it writes. `open_source`
  lists them.

Errors: `bad_params` (a partition's `td` isn't as a search or check gave it, its `status`
is `extended`, `extended_in_extended` or `unknown`, or it lies outside the drive and
isn't deleted); `open_failed`; `drive_changed` (the drive no longer holds
a pending change's `old` bytes: make the changes again); `read_failed` (the drive can't be
read where a pending change is); `cannot_write` (`header.log` can't be written in the
`headers` folder); `worker_failed`.

### search_partitions

TestDisk's Quick Search and Deeper Search, as a job: looks across the drive for the
start of every filesystem TestDisk knows, trying the places the current table points
at first. Only reads.

| Param | |
|---|---|
| `path`, `table`, `changes` | As for `check_partitions`. |
| `depth` | Optional: `0` Quick Search (the default), which steps over each partition it finds. `1` Deeper Search: looks inside them too, at more places, and for NTFS partitions from their backup boot sector. `2`: Deeper Search a second time, looking at more places on every track (TestDisk's Deeper Search after a Deeper Search). |
| `align` | Optional, default `true`: round each partition's end up to a cylinder boundary, or to 1 MiB for one that starts on one, as TestDisk's Align option does. |
| `dump` | Optional, default `false`: TestDisk's Dump. Each boot sector and superblock the search tests is written to the log in hex, and the search's log lines carry `"keep": true`. It changes nothing that is found. |

**job_progress** about once a second: `phase` (`quick` or `deeper`), `done` and `total`
(bytes into the drive, and its size), `elapsed` (seconds), `found` (TestDisk's line
for each partition found since the last `job_progress`, as its search screen shows them)
and `found_parts` (the same finds as partitions, without `td`, each with `in_table`: true
when the table the search started from lists one at that place and size). A partition
is often found more than once, at its boot sector and at its backup.

**job_finished**: `result` (`completed`, `stopped` or `failed`), `depth`, `elapsed`,
`partitions` (what was found, with the statuses TestDisk proposes for them, each with
`statuses` and `td`), `valid`, `can_write` and `cannot_write` (as for
`check_partitions`), `found` and `found_parts` (every find, as in `job_progress`) and `beyond_end` (the
lines of partitions that end past the end of the drive, left out of `partitions`: the
drive seems smaller than it was, as after copying it to a smaller one, or with a hidden
area). `geometry` is there when the partitions found suggest another number of heads
than the drive reports (Intel and Sun tables, whose entries count in cylinders):
`{"heads": 16, "suggested_heads": 255}`. With `failed`, `code` (`open_failed`,
`drive_changed`, `read_failed` or `bad_params`) and `message`.

After Stop the search still tries the places the table points at, and `partitions`
holds what it found. Stop it with `job_stop`; `job_control` skips ahead.

### stage_partitions

TestDisk's Write, on the staging disk: makes the partition table for a list and returns
the changes. Nothing reaches the drive: the app shows them in Review changes and sends
them to `commit`. Runs in a worker process, like `list_dir`.

| Param | |
|---|---|
| `path`, `table`, `changes` | As for `check_partitions`. `table` is the kind of table written. |
| `partitions` | The list to write, as a search or check gave it, statuses changed. Those whose status is `deleted` aren't written. |
| `max_extended` | Optional, Intel only: `true` for the largest extended partition that fits around the logical ones, `false` (the default) for the smallest (TestDisk's Extd Part). |

```json
{"changes": [{"offset": 0, "old": "…", "new": "…"}], "bytes": 512,
 "table": [Partition, ...],
 "lines": [" 1 * FAT16 <32M               0  32 33     2  42 40      32768 [CARD]"],
 "extended": {"can_choose": false, "max": false},
 "layout": [{"number": 1, "start": 16384, "size": 16777216}], "layout_before": []}
```

- `changes` are every change to the drive with this table written, the pending changes
  sent with the request included: they replace them.
- `bytes` is how many bytes they hold.
- `table` is the partitions as written, in table order, with the extended partition
  TestDisk adds for logical ones. `lines` are TestDisk's own lines for them.
- `extended.can_choose` is true when the smallest and largest extended partitions
  differ, so `max_extended` changes what is written; `max` is what was used.
- `layout` is the table after the write as Linux numbers its partitions (`sdb1`,
  `sdb5`…): MBR entries 1 to 4, logical partitions from 5 in chain order, GPT entries by
  their place in the table. Starts and sizes are in bytes; the extended partition has
  `"extended": true`. `layout_before` is the same for the table on the drive now (the
  pending changes included), `[]` if it has none. The app sends both to `commit`.

Errors: `bad_params`; `unsupported` (a Mac, Sun, Xbox, Humax or None table: the message says
why, and what to do instead); `no_type` (a GPT partition to write has no type GUID, as
one loaded from a backup has: TestDisk would leave it out of the table, so the app asks
for its type first); `invalid_structure` (the list can't be one table: some
partitions overlap, or there are too many primary ones); `write_failed` (TestDisk
couldn't make the table, or it would be more than 5 MiB); `open_failed`,
`drive_changed`, `read_failed` and `worker_failed` as for `check_partitions`.

### partition_types

The types a partition can be given in a kind of table, for TestDisk's Change type. Reads
nothing.

| Param | |
|---|---|
| `table` | As for `open_source`. |

```json
{"codes": [{"code": 6, "name": "FAT16 >32M"}, ...], "any_code": true,
 "filesystems": [{"code": 11, "name": "FAT16"}, ...]}
```

- `codes`: the table's own type codes TestDisk has a name for. Numbers for Intel, Mac,
  Sun and Xbox tables; type GUIDs (`"EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"`, as GUIDs
  are usually written) for GPT; none for Humax. Intel leaves out 0 and the extended
  types, which TestDisk sets itself.
- `any_code`: other codes may be typed in too (Intel: any byte TestDisk takes; GPT: any
  type GUID but all zeros).
- `filesystems`: the filesystems TestDisk can take a partition for, by `fs_code`, for
  `set_fs`.

Errors: `bad_params` (no `table`, or one TestDisk doesn't know).

### add_partition

TestDisk's Add partition: a partition the user knows is there, by its first and last
sector. TestDisk checks what is there and names it. Runs in a worker process and only
reads.

| Param | |
|---|---|
| `path`, `table`, `changes` | As for `check_partitions`. |
| `start`, `end` | Its first and last sector. |
| `type` | Its type: a number or a GPT type GUID, as `partition_types` lists them. Needed in every table with types (all but None and Humax). |
| `fs` | Optional: the filesystem to take it for (`set_fs`), when what TestDisk finds there isn't it. |
| `partitions` | Optional: the list to add it to, as for `check_partitions`. |

```json
{"partitions": [Partition, ...], "added": 0, "valid": true, "can_write": true}
```

- `partitions` is the list with it added, in TestDisk's order; `added` is its index.
- Its status is TestDisk's for one added by hand: logical where it can be one, else
  bootable, else primary, while the list stays valid; deleted when it can't be any of
  them (it overlaps one already listed). GPT partitions are primary.
- `valid`, `can_write` and `cannot_write` as for `check_partitions`.

Errors: `bad_params` (no `start` or `end`, the first sector of the drive, an end before
the start or past the end of the drive, no `type`, a type TestDisk doesn't take there,
or a None table, which has nothing to add to); `already_listed` (the list has it, same
place, size and type); `open_failed`, `drive_changed`, `read_failed` and
`worker_failed` as for `check_partitions`.

### save_partitions

TestDisk's Save backup: adds the list to a backup file, as TestDisk's `backup.log`, which
TestDisk can load too. Each save is added after the others. Runs in a worker process;
the file is written as the user (Linux: `PKEXEC_UID`), never on the drive.

| Param | |
|---|---|
| `path`, `table`, `changes` | As for `check_partitions`. |
| `file` | The backup file to add to. |
| `partitions` | The list to save. |

```json
{"file": "/home/me/backup.log", "partitions": 2}
```

The file holds TestDisk's lines: a `#` line with the time and the drive's description,
then one line per partition: its number, first sector, sectors, type code and status
(`P`, `*`, `L` or `D`). GPT type GUIDs and partition names aren't kept, as in TestDisk.
Sector numbers are written in full (TestDisk on Windows writes at most 32 bits).

Errors: `bad_params` (no `file` or `partitions`); `write_failed` (the file can't be
written: the message says why); `open_failed`, `drive_changed`, `read_failed` and
`worker_failed` as for `check_partitions`.

### load_partitions

TestDisk's Load backup: the saves in a backup file, then one of them added to the list.
Runs in a worker process and only reads.

| Param | |
|---|---|
| `path`, `table`, `changes` | As for `check_partitions`. |
| `file` | The backup file, as `save_partitions` or TestDisk wrote it. |
| `choose` | Optional: the save to load, from 0 in the file's order. Left out, every save is listed. |
| `partitions` | Optional, with `choose`: the list to add it to. |

Without `choose`:

```json
{"backups": [{"made": "2026-12-23T14:05:00Z", "description": "Disk /dev/sdb - 64 GB …",
              "partitions": [Partition, ...]}, ...]}
```

With `choose`, as `check_partitions` replies: the list with that save's partitions added
(TestDisk's merge: one the list has already isn't added twice), `valid` and `can_write`.

- Each partition is checked as it is now, as TestDisk's Load backup does: `fs` and
  `label` say what is there. A GPT partition comes back without a type (`type_code`
  all zeros) and so `unknown`: give it its type (`set_type`) before writing.
- The whole file is read, up to 1 MiB (TestDisk reads its first 5 KiB, so later saves
  were lost). Reading stops at a line that isn't TestDisk's, as in TestDisk.

Errors: `bad_params` (no `file`, `choose` isn't a save in the file); `read_failed` (the
file can't be read, or is over 1 MiB); `open_failed`, `drive_changed`, `read_failed`
and `worker_failed` as for `check_partitions`.

### check_boot

TestDisk's boot sector screen for one partition (Advanced → Boot): the state of the
boot sector and its backup, TestDisk's own text, and what it offers to do. Only reads.
Runs in a worker process, like `list_dir`.

| Param | |
|---|---|
| `path`, `table`, `changes` | As for `check_partitions`. The pending changes are seen, so a partition can be checked again after a staged repair. |
| `partition` | `{"start": sector, "size": bytes}` for a partition in the drive's table (from `open_source`), or a partition as `check_partitions` or a search gave it, with its `td`. |
| `treat_as` | Optional: TestDisk's Type, as for `list_dir`. The filesystem the partition holds, for when TestDisk can't tell because the boot sector that says is the damaged one (`fs_known` is false): it then offers less, e.g. no Backup BS on FAT32. Nothing is written. |
| `expert` | Optional, default `false`: TestDisk's Expert mode, which adds Init Root to FAT12/16. |

```json
{"kind": "fat32", "boot": "bad", "backup": "ok", "identical": false, "fs_known": true,
 "actions": ["dump", "copy_from_backup", "rebuild", "list"], "options": "DBRL",
 "lines": ["Boot sector", "Bad", "", "Backup boot sector", "OK", "",
           "First sectors (boot code and partition information) are not identical.", "…"],
 "sectors": [{"name": "boot", "offset": 1048576, "bytes": "…"},
             {"name": "backup", "offset": 1051648, "bytes": "…"}]}
```

- `kind` is the screen TestDisk gives the partition: `fat32`, `fat12_16`, `ntfs`,
  `exfat`, `hfs` (HFS or HFS+ volume header), `ext` (a Linux partition: TestDisk offers
  its superblock search there, see `ext_superblocks`), or `null` when it has none. For
  `ext` and `null` the other fields are left out.
- `boot` and `backup` are `ok` or `bad`, as TestDisk reads them; `backup` is `null`
  where the filesystem keeps no backup (FAT12/16).
- `identical` is true when TestDisk says the two copies are identical, false when it says
  they aren't, `null` when it says neither.
- `fs_known` is false when TestDisk doesn't know which filesystem the partition holds:
  `kind` then comes from the partition's type in the table, and TestDisk offers less until
  `treat_as` says (its screen warns "valid FAT backup bootsector but not a FAT32 one").
- `actions` are what TestDisk offers for the partition now, by Salvor's names: `dump`,
  `copy_to_backup` (TestDisk's Org. BS: the boot sector over its backup),
  `copy_from_backup` (Backup BS), `rebuild` (Rebuild BS), `repair_fat`, `init_root`,
  `repair_mft`, `list`. `options` is TestDisk's own menu letters for them.
- `lines` is TestDisk's screen, as it shows it.
- `sectors` are the bytes of each copy (base64), with their offsets on the drive: 3
  sectors for FAT32 (the backup 6 sectors in), 512 bytes for FAT12/16 and NTFS (the
  backup in the last sector), the 12-sector boot region for exFAT (the backup right
  after it), and the 512-byte volume header for HFS (1 KiB in; the backup 1 KiB from the
  end). `bytes` is `null` for a copy that couldn't be read.

Errors: `bad_params`; `no_partition` (no partition in the table starts there with that
size: open the drive again); `open_failed`, `drive_changed`, `read_failed` and
`worker_failed` as for `check_partitions`.

### stage_repair

A repair from the boot sector screen, or one of TestDisk's disk-wide writes, on the
staging disk, as a job. Nothing reaches the drive: the changes come back for Review
changes and `commit`, like `stage_partitions`.

| Param | |
|---|---|
| `path`, `table`, `changes`, `partition`, `treat_as`, `expert` | As for `check_boot`. `partition` isn't needed for `mbr_code` and `delete_table`. `expert` doesn't apply to `rebuild`: `numbers` turns its Expert mode on. |
| `action` | `copy_to_backup`, `copy_from_backup`, `rebuild`, `repair_fat`, `init_root`, `repair_mft`: as in `check_boot`'s `actions`, and only when it offers them. `mbr_code`: TestDisk's MBR Code, standard boot code written around an MBR (Intel) table. `delete_table`: TestDisk's Delete, the partition table cleared. |
| `answers` | Optional: TestDisk's questions answered by their site, e.g. `{"fat_repair.remove_invalid": false}`. Questions not named are answered yes: nothing is written before Review changes. The exception is a real choice rather than a confirmation: `fat.new_root_cluster` and `fat.new_root_cluster.write` (Rebuild in Expert mode: a new FAT32 root folder made from the first-level folders found), and `ntfs_fix.choose_mirror` and `ntfs_fix.choose_mft` (`repair_mft` with `expert`, when TestDisk can't tell which copy of the MFT is right: keep the mirror, or keep the MFT) are answered no unless named. The sites are in [testdisk-fork.md](testdisk-fork.md#repair). |
| `numbers` | Optional, `rebuild` only: runs it in TestDisk's Expert mode, where it asks for the numbers it builds the boot sector from. An object of site to whole number (0 or more), e.g. `{"fat.cluster_size": 8}`; `{}` asks for none and uses TestDisk's own. A number is used only when it is within the limits TestDisk sets for that question, else TestDisk's own is. The sites: `fat.fat1`, `fat.fat2` (where the first and second FAT start, in sectors from the partition's start), `fat.fats` (how many FATs, 1 or 2), `fat.cluster_size` (sectors per cluster), `fat.root_cluster` (FAT32: the root folder's first cluster), `ntfs_adv.sectors_per_cluster`, `ntfs_adv.mft_lcn`, `ntfs_adv.mftmirr_lcn` (the cluster the MFT and its mirror start at), `ntfs_adv.mft_record_size` (bytes). |

**job_progress** about once a second while a repair searches: `phase` (the search's
site, e.g. `fat.find_type`, `ntfs_adv.search_mft`), `done` and `total` (bytes into the
partition, and its size), `elapsed` (seconds).

**job_finished**: `result` (`completed`, `stopped` or `failed`). With `completed`:

```json
{"result": "completed", "changed": true,
 "changes": [{"offset": 1048576, "old": "…", "new": "…"}], "bytes": 1024,
 "after": {"kind": "fat32", "boot": "ok", "backup": "ok", "identical": true, "…": "…"},
 "asked": [{"site": "fat32.copy_from_backup", "question": "Copy backup FAT32 boot sector over boot sector, confirm ? (Y/N)", "answer": true}],
 "messages": []}
```

A rebuild with `numbers` also has:

```json
{"numbers": [{"site": "fat.fat1", "question": "FAT1 location (Number of reserved sector)",
              "found": 32, "used": 32, "min": 0, "max": 1088},
             {"site": "fat.cluster_size", "question": "cluster size", "found": 1, "used": 8, "min": 0, "max": 128},
             {"site": "fat.root_cluster", "question": "root cluster", "found": 0, "used": 0, "min": 2, "max": 129023}],
 "fat_locations": [{"fat": 32, "sector": 32, "score": 1}, {"fat": 32, "sector": 1041, "score": 1}]}
```

- `changes` are every change to the drive with the repair staged, the pending changes
  sent with the request included: they replace them. `bytes` is how many bytes they
  hold. `changed` is false when the repair changed nothing (both copies already the
  same, nothing to fix).
- `after` is `check_boot`'s answer for the partition with the repair staged (not for
  `mbr_code`, `delete_table` and `ext`).
- `asked` is each question TestDisk asked, in order, with the answer it got.
- `messages` are the messages TestDisk showed. A rebuild that couldn't be done
  (`changed` false) says why here, such as "Can't get cluster size".
- `numbers` (with `numbers` in the request) is each number TestDisk asked for, in the
  order it asked: `question` in its words, `found` (what it worked out; 0 when it
  couldn't, such as a root folder it didn't find), `used` (the request's number when it
  could be used, else `found`), and `min` and `max` when TestDisk limits it. Some are
  asked only once the ones before are set: `fat.fat2` only with `fat.fat1` above 0,
  `fat.fats` only with `fat.fat2` past `fat.fat1`.
- `fat_locations` (FAT, with `numbers`) is TestDisk's list of places a FAT may start,
  as its Expert screen shows it: the FAT type (12, 16 or 32), the sector from the
  partition's start, and how many of its checks pointed there. Left out when it found
  none.

With `stopped`, `message`: nothing was staged. With `failed`, `code` and `message`:
`not_offered` (TestDisk doesn't offer the action for this partition now, or the table
type has no such write), `write_failed` (TestDisk couldn't make the new boot code or
clear the table), `too_large` (the changes are over 5 MiB), `bad_params`, `no_partition`,
and the open errors of `check_partitions`. Stop it with `job_stop`.

### ext_superblocks

TestDisk's Superblock, for a Linux partition: finds the ext2/3/4 superblock and its
backups (up to 10) and gives the command that repairs the filesystem from a backup.
Only reads. Runs in a worker process, like `list_dir`.

| Param | |
|---|---|
| `path`, `table`, `changes`, `partition`, `treat_as` | As for `check_boot`. |

```json
{"superblocks": [{"superblock": 0, "blocksize": 1024, "offset": 0, "label": "home"},
                 {"superblock": 8193, "blocksize": 1024, "offset": 8389632, "label": "home"}],
 "fsck": "fsck.ext4",
 "lines": ["  Linux                    0  32 33     8  73  1     131072 [home]",
           "superblock 0, blocksize=1024 [home]", "superblock 8193, blocksize=1024 [home]", "",
           "To repair the filesystem using alternate superblock, run",
           "fsck.ext4 -p -b superblock -B blocksize device"]}
```

`superblock` is in blocks, as `fsck -b` takes it; `offset` is `superblock` × `blocksize`,
in bytes from the start of the partition. The main superblock is listed, as `superblock`
0, only while it reads as ext2/3/4: when it's damaged, only the backups are. `fsck` is
`null` and the lists empty when none was found. `lines` is TestDisk's screen, with its
advice.

Errors: `not_offered` (not a Linux partition), `bad_params`, `no_partition`, and the open
errors of `check_partitions`.

### create_image

TestDisk's Image Creation, as a job: a partition, or the whole drive, copied byte for
byte to an image file that Salvor, TestDisk or PhotoRec can open in place of the drive.
Only reads the drive. The file is written as the user (on Linux, after dropping from
root, as Deep scan's files are).

| Param | |
|---|---|
| `path`, `table` | As for `check_partitions`. |
| `partition` | Optional: `{start, size}` for one in the table, or a partition as `check_partitions` or a search gave it. Left out: the whole drive (TestDisk's way is table type None). |
| `destination` | The image file. |
| `resume` | Optional, default false: carry on a file stopped part way, from its end (TestDisk's "Append to existing file"). |

`changes` isn't taken: an image is of what the drive holds.

TestDisk reads 1 MiB at a time. Where a read fails it skips 10 MiB, then, from the next
read that works, fills the skipped part in backwards as far as it reads; what can't be
read stays zeros in the image, so everything after it is still at its place.

**job_progress** about once a second: `phase` (`dimage.copy`), `done` and `total` (bytes
into the partition or drive, and its size), `read_errors` (reads that failed so far),
`elapsed` (seconds).

**job_finished**: `result` (`completed`, `stopped` or `failed`), `bytes` (the file's
size now), `total`, `carried_on_from` (the file's size before, when carried on),
`read_errors`, `elapsed`, `messages` (TestDisk's, e.g. "Image created successfully but
read errors have occured."). A stopped image is carried on with `resume`.

```json
{"event": "job_finished", "job": 1, "result": "completed", "bytes": 50331648,
 "total": 50331648, "carried_on_from": 0, "read_errors": 0, "elapsed": 0,
 "messages": ["Image created successfully."]}
```

Errors (`failed` with `code`): `bad_params` (also a destination that's a folder),
`no_partition`, `open_failed`; `exists` (a file is there and `resume` isn't set, or it's
as large as the image would be); `not_this_image` (carrying on a file whose first bytes
aren't the partition's); `same_file` (the destination is the source image);
`cannot_write`; `no_space` (the destination's drive filled up: what was copied is kept).
The app checks that the destination isn't on the drive being imaged (safety rule 3).

### read_sectors

TestDisk's hidden Editor (E on its disk menu): sectors as bytes. Only reads; answered
directly, not in a worker.

| Param | |
|---|---|
| `path`, `table`, `disk`, `changes` | As for `check_partitions`. With `changes`, the sectors as they'd be once written. |
| `lba` | The first sector's number, from 0. |
| `chs` | Instead of `lba`: `{"cylinder", "head", "sector"}` in the drive's geometry, the sector from 1. |
| `count` | Optional, default 1: how many sectors, 1 to 64. |
| `log` | Optional, default false: also put them in Salvor's log in hex, as TestDisk's Dump does. |

```json
{"lba": 2048, "count": 1, "sector_size": 512, "sectors": 131072, "real_sectors": 131072,
 "chs": {"cylinder": 0, "head": 32, "sector": 33}, "data": "<base64>"}
```

`sectors` is the drive's size in sectors as TestDisk counts it, `real_sectors` what it
really holds (fewer when a chosen geometry or sector size rounds the drive up to whole
cylinders), and `chs` the first sector's place. `count` is cut short at TestDisk's end
of the drive.

Errors: `bad_params`; `out_of_range` (past the drive's end, or a place outside its
geometry); `open_failed`; `drive_changed` and `read_failed` as for `check_partitions`
(`read_failed` also for a sector the drive doesn't return).

### look_at_offset

TestDisk's `addpart` (`/cmd` only upstream): a partition at a chosen sector, its
filesystem found with the tests TestDisk uses on a drive with no table
(`read_part_none`). Runs in a worker and only reads; nothing is added to the table.

| Param | |
|---|---|
| `path`, `table`, `disk`, `changes` | As for `check_partitions`. |
| `start` | The partition's first sector. |
| `size` | Optional: its size in bytes. Left out, the filesystem's own size, or to the drive's end when none is found. |

```json
{"found": true, "partition": Partition}
```

`partition` carries `td` and the status `deleted`, as a search's finds do, so
`list_dir`, `check_boot`, `stage_repair` and the rest take it. When `found` is false,
its filesystem is `unknown` and it covers the place as given (TestDisk's Type, or
`treat_as`, can still read it).

Errors: `bad_params` (also a partition that doesn't start and end on the drive);
`open_failed`; `drive_changed`, `read_failed` and `worker_failed` as for
`check_partitions`.

### fix_video

Fix a video file, as a job: a copy of an MKV, WebM, MP4 or MOV video that won't play,
doesn't say how long it is, or can't be skipped through, made so that it can. For a
recording cut short by a crash, a flat battery or a full card, a browser's recording
(MediaRecorder leaves out sizes, the length and the index), or a video Salvor recovered.
The video is only read; the copy is written beside it or in the chosen folder, as the
user. No drive is opened and no admin rights are needed.

| Param | |
|---|---|
| `file` | The video. |
| `destination` | The folder for the copy. |
| `reference` | Optional: a working video from the same camera or app, with the same settings. An MKV or WebM one lends its start (EBML header, Info and Tracks) to a video whose own start is missing or damaged; an MP4 or MOV one lends its moov, which says what the tracks are and how their frames are stored, to a video whose own moov is missing. |
| `name` | Optional: the copy's name. Default `<name> (fixed).<ext>`, the extension the video's own (mkv, webm, mka, mk3d; mp4, mov, m4v, m4a, 3gp, 3g2) or else from its DocType or ftyp brand. An existing file is never written over: `(2)` is added. |

Refused at once (`bad_params`) when the video or the working video isn't there, the folder
doesn't exist, or the name can't be a file's name.

**MKV and WebM.** The engine reads the video's start, then walks its Clusters. Each is
checked: its CRC-32 when it has one, its children's structure, its blocks' track numbers
against Tracks, and its timestamp against the one before. Whole Clusters are copied as
they are. One cut off by the end of the file keeps its whole blocks; one broken part-way
keeps the blocks before the break; one of unknown size gets its size. Where the bytes
aren't a Cluster, the engine looks ahead for the next one it can trust and jumps over the
gap. A Cluster whose CRC-32 is wrong but whose structure holds is kept, and reported,
since most of it plays. The copy gets a SeekHead, Info with the length (the end of the
last frame of the longest track), the Tracks, the video's own Chapters, Attachments and
Tags, the Clusters with their sizes, and an index (Cues) on the first video track's
keyframes (or the first sound track's frames) at most a second apart.

**MP4 and MOV.** A camera or phone writes the frames into the mdat box as it records, and
the moov, the index of where each frame is, when it stops; a recording cut short has
frames and no moov. The engine takes the tracks from the video's own moov when it has a
whole one (a "faststart" file whose moov comes first, or a camera that writes its index
as it goes), or else from `reference`'s, and walks the mdat frame by frame:

- H.264 (`avc1`, and `avc3` when its avcC holds the parameter sets) and HEVC (`hvc1`, and
  `hev1` likewise): runs of units, each with its length before it, told apart by the
  units' headers and their slices' first fields, checked against the parameter sets in the
  moov.
- AAC (`mp4a`): a frame ends where FAAD2 says it does. A build made without FAAD2
  (`-DSALVOR_WITH_FAAD=OFF`) leaves AAC sound out and lists it in `left_out`.
- PCM (`sowt`, `twos`, `lpcm`, `in24` and the like): sound runs, in whole sound frames, up
  to the next video frame, about as long as the working video's chunks.

Samples of tracks it can't read (a timecode, a phone's metadata, sound of another kind)
are stepped over: after them, within twice their longest chunk in the moov, comes a video
frame or an AAC frame. Where nothing fits, it looks ahead for the next video frame (or AAC
frame, for sound alone) and jumps over the gap; gaps no bigger than the chunks of tracks
it can't read are those tracks' and aren't reported. The frames are timed from the moov,
or from the sound when the moov's frame rate varies (a phone's) or, at its rate, the
picture would last more than 5% and a second longer or shorter than the sound (a working
video recorded at another frame rate). The copy keeps
everything before the mdat (an old moov there becomes free space, so every frame stays
where it was), the mdat up to the last whole frame, and a new moov: each track's
durations, sizes, chunks (`stco`, or `co64` past 4 GiB), key frames (`stss`) and, for
B-frames, the order frames are shown in (`ctts` and an edit list), worked out from each
picture's order count. A video whose own moov is whole and lists every frame to the end
of the mdat is `fine`. With a working video's moov, sound that lasts less than half as
long as the picture wasn't this video's sound (PCM where it has AAC, say): the working
video doesn't match.

**job_progress** about once a second: `phase` (`checking`, then `writing`), `done` and
`total` (bytes of the video read, then of the copy written), `elapsed`.

**job_finished**, `completed`:

| Key | |
|---|---|
| `fine` | true when the video already says how long it is, has an index and its own start, and nothing in it was cut, damaged or jumped over: then no copy is made, and `path`, `name`, `size` and `index` are left out. |
| `format` | The copy's extension: the video's own (`mkv`, `webm`, `mka`, `mk3d`, `mp4`, `mov`, `m4v`, `m4a`, `3gp`, `3g2`), or else from its DocType (`webm`, `mkv`) or ftyp brand (`mov` for QuickTime's, `3gp`, else `mp4`). |
| `duration`, `duration_before` | Seconds: the copy's length, and what the video said (null when it said nothing). |
| `header` | `own` or `borrowed` (from `reference`). |
| `clusters` | MKV and WebM: Clusters kept. |
| `tracks` | `[{number, type, codec, blocks}]`, `type` being `video`, `audio`, `subtitles` or `other`; in an MP4, `codec` is the sample entry's four letters and `blocks` its samples (for PCM, sound frames). |
| `left_out` | MP4 and MOV: tracks not in the copy, `[{number, type, codec, why}]`, `why` being `aac` (built without FAAD2) or `unknown` (frames it can't find). |
| `changes` | What the copy changed: `header`, `duration`, `index`, `sizes`, `cut`, `skipped`, `damaged`. |
| `cut` | When the video ends part-way through: `{after, bytes}`, the second the copy ends at and the bytes left out. |
| `skipped` | Gaps jumped over: `[{from, to, bytes}]`, `from` null for the start of a video whose start was missing. In an MP4, `to` is reckoned from the video's bytes a second. |
| `damaged` | MKV and WebM: seconds where a Cluster's CRC-32 was wrong but it was kept. |
| `path`, `name`, `size`, `index` | The copy, its size and its index points (in an MP4, its key frames). |

A 20-second H.264 and AAC recording cut off at 55%, whose header still said 20 seconds:

```json
{"event": "job_finished", "job": 1, "result": "completed", "format": "mkv",
 "duration": 11.033, "duration_before": 20.021, "header": "own", "clusters": 6,
 "tracks": [{"number": 1, "type": "video", "codec": "V_MPEG4/ISO/AVC", "blocks": 331},
            {"number": 2, "type": "audio", "codec": "A_AAC", "blocks": 516}],
 "changes": ["duration", "index", "sizes", "cut"], "cut": {"after": 11.033, "bytes": 441},
 "skipped": [], "damaged": [], "fine": false,
 "path": "/home/me/Videos/cut (fixed).mkv", "name": "cut (fixed).mkv",
 "size": 528549, "index": 6}
```

An 8-second H.264 and AAC phone recording with no moov, cut off at 60%, fixed with a
working video from the same phone (first without one):

```json
{"event": "job_finished", "job": 1, "result": "failed", "needs": "reference", "format": "mp4",
 "message": "This video's index, which MP4 and MOV videos keep at the end, is missing. A working video made by the same phone, camera or app, with the same settings, lets Salvor rebuild it."}
{"event": "job_finished", "job": 2, "result": "completed", "format": "mp4",
 "duration": 4.766666666666667, "duration_before": null, "header": "borrowed",
 "tracks": [{"number": 1, "type": "video", "codec": "avc1", "blocks": 144},
            {"number": 2, "type": "audio", "codec": "mp4a", "blocks": 222}],
 "left_out": [], "changes": ["header", "duration", "index", "cut"],
 "cut": {"after": 4.766666666666667, "bytes": 114}, "skipped": [], "damaged": [],
 "fine": false, "path": "/home/me/Videos/Holiday (fixed).mp4", "name": "Holiday (fixed).mp4",
 "size": 136868, "index": 3}
```

`failed` comes with a `message`: an empty file; a file with no MKV, WebM, MP4 or MOV in
it; an MKV whose start is missing or damaged, or an MP4 or MOV with no moov, and no
`reference` (with `needs`: `reference`, and `format`); a working video that can't be
used, with `needs`: `other_reference`, `format` when the video's is known, and `why`:
`unreadable` (it can't be opened), `not_whole` (it has no whole start or moov itself),
`other_format` (an MP4 for an MKV, or the other way round), or no `why` when it was
recorded another way (its tracks match nothing in the video, or its sound isn't the
video's); an MP4 or MOV, or its working video, whose frames are of a kind it can't find
yet (`why`: `kind`, `of`: `video` or `reference`, `kinds` naming them, such as `mp4v`: no
`needs`, as a working video from the same camera would be the same kind); an MP4 or MOV
with no mdat; nothing playable left; a read error (the drive may be failing); a full
destination drive (the part-made copy is removed). `stopped`: nothing is kept.

### job_stop

| Param | |
|---|---|
| `job` | The job's number. |

Asks the job to stop and replies `{}` at once; the job then ends with `job_finished`. A
deep scan finishes the block it is on and saves its session. Saving found files stops
before its next MiB, and removes the file it was writing. `unknown_job` when no such
job is running.

### job_control

| Param | |
|---|---|
| `job` | A `search_partitions` job's number. |
| `action` | `skip`: on to the next place the table or a partition found points at (TestDisk's F while it searches). `jump`: about 5% of the drive further on (TestDisk's +). |

Replies `{}` at once. Other jobs ignore it. `bad_params` for another `action`,
`unknown_job` when no such job is running.

### shutdown

No params. The engine replies `{}`, stops any running jobs, waits for them and exits.
Closing the channel does the same.

## Objects

**Source**

| Field | |
|---|---|
| `path` | As passed to `open_source`. |
| `description` | TestDisk's one-line description. |
| `model`, `serial`, `firmware` | Strings, or `null` when the drive doesn't say. |
| `size` | Bytes. |
| `sector_size` | Bytes per sector. |
| `bus` | `sata`, `nvme`, `usb`, `sd`, `scsi`, `sas`, `virtio`, `raid`, `loop`, `nbd`, `image`, or empty when unknown. |
| `removable`, `rotational`, `trim`, `read_only` | `true`, `false` or `null` (unknown). |
| `system` | The computer is running from this drive. |
| `image` | The source is a file. |
| `volume` | A Windows drive letter rather than a whole drive (`open_source` only). |
| `ewf` | An EnCase image (E01), read through libewf; `read_only` is then `true` (`open_source` only). |
| `table` | As in `open_source` (`list_sources` only). |

**Partition**

| Field | |
|---|---|
| `index` | Number in the table (1 for sdb1); 0 for entries without one. |
| `status` | `primary`, `bootable`, `logical`, `extended`, `extended_in_extended`, `deleted` or `unknown`. |
| `start`, `end` | First and last sector. |
| `size` | Bytes. |
| `fs` | A stable key for the filesystem (`ntfs`, `fat32`, `ext4`, ...) or `unknown`. The app colours partitions by it. |
| `fs_name` | TestDisk's name for the filesystem, for display. |
| `label` | The filesystem's label, or `null`. |
| `name` | The GPT partition name, or `null`. |
| `type` | The partition type as the table records it, or `null`. |
| `info` | TestDisk's extra detail, or `null`. |
| `bitlocker` | The partition starts with a BitLocker header. |

From `check_partitions`, `search_partitions` and `stage_partitions`, also:

| Field | |
|---|---|
| `backup_boot_sector` | Found through its backup boot sector: its own needs rebuilding once the table is written (Repair). |
| `type_code` | The table's own code for its type: a number, a GPT type GUID (as `partition_types` lists them; all zeros for none), or `null` in a table without types. |
| `fs_code` | The filesystem TestDisk takes it for, by code (`partition_types`' `filesystems`). |
| `statuses` | The statuses it can be given in this table, its own first: the ones TestDisk's arrow keys go through. Not in `stage_partitions`' `table`. |
| `td` | TestDisk's own record of the partition. The app keeps it as it is and sends it back with the partition (`partitions`, or `partition` to browse it); only `status` is the app's to change, and the type through the fields below. |

A partition sent back in `partitions` may also carry:

| Field | |
|---|---|
| `set_type` | TestDisk's Change type: a new `type_code`, as `partition_types` lists them. The table's own type field changes; what TestDisk takes the partition for doesn't, except that one it couldn't name is checked again under its new type. |
| `set_fs` | A new `fs_code`: the filesystem TestDisk takes it for, and so how the partition is read when browsed. |

The list is for the request's `table`: a partition read in another kind of table takes
this table's types (one read as Intel and written as GPT needs a GPT `set_type`).

**Changes**

A list of changes to a drive, by offset, none overlapping. Each holds the bytes there
now and the bytes to write, both in base64 (RFC 4648, with padding) and the same length:

```json
[{"offset": 0, "old": "6wOQTVNET1M1LjA…", "new": "6wOQTVNET1M1LjA…"}]
```

Requests that change a drive run TestDisk's own code over a staging disk: it writes
there as to any drive, reads see what it wrote, and nothing reaches the drive. What it
wrote comes back as changes, whole sectors at a time and only sectors whose bytes
differ. The app keeps them for that drive as pending changes and sends them back with
any request that must see them; the engine first checks the drive still holds each
change's `old` bytes, and refuses with `drive_changed` when it doesn't.

## Compatibility

The protocol version goes up when a message changes in a way an older app can't read.
Because the app and the engine must come from the same build, the version mostly
protects against mismatched copies on the same machine; adding a field doesn't
change it.
