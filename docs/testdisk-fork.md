# The TestDisk fork

Salvor builds TestDisk's and PhotoRec's core from a fork,
[JustinMarxGit/testdisk](https://github.com/JustinMarxGit/testdisk), branch `salvor-hooks`,
pinned as the submodule `third_party/testdisk`. The branch is upstream's master plus the
patches below. Each one is written so it can be offered upstream: TestDisk's own programs
behave exactly as before unless a front end turns the new code on.

| Patch | What it adds | Offered upstream |
|---|---|---|
| ui_hooks | Questions, progress, Stop and messages for front ends other than ncurses | Not yet |
| log_set_handler | Every log line to a front end, without a log file or the stderr redirect | Not yet |
| PhotoRec progress | Each PhotoRec pass reports its progress through `ui_progress` | Not yet |
| photorec() result | `photorec()` returns how the recovery ended instead of always 0 | Not yet |
| PhotoRec file handler | A front end hears about each file PhotoRec keeps: its final name, size and blocks | Not yet |
| PhotoRec questions | "Unformat a FAT filesystem?" and "Save leftover data?" through `ui_ask` (`photorec.unformat`, `photorec.leftover`) | Not yet |
| Fix: unformat hang | After a FAT unformat that finds no cluster size, the next pass stepped 0 bytes at a time, forever | Not yet |
| fidentify --json | One JSON object per file, for programs; a broken file keeps the type its start shows | Not yet |
| NTFS undelete | The deleted-file scan and undelete without ncurses, to a folder the caller gives, with progress and Stop | Not yet |
| Fix: NTFS listing stops early | A name whose MFT record can't be opened ended the folder's listing there; it's now skipped | Not yet |
| Fix: FAT times on Windows | FAT and exFAT times were read eight hours off on Windows: the time zone came from a variable that can still hold its default | Not yet |
| Partition search | Quick and Deeper Search, and the table Write makes, without the text interface: Stop, skip and jump through `ui_hooks`, each partition found as a message | Not yet |
| Fix: a partition's line overruns | `aff_part_aux()` could write past its 200-byte line when a partition's names were long | Not yet |
| Fix: Linux GPT partitions unknown | Analyse named no filesystem in a GPT partition of Linux's own types (filesystem data, /home, /srv), so its files couldn't be listed | Not yet |
| Fix: Load backup on Humax | Load backup called a check Humax tables don't have, and crashed | Not yet |
| Repair | Boot sector repairs, Repair FAT, Init Root, Repair MFT and the ext superblock search without the text interface: their questions through `ui_ask`, each boot sector menu's choices through `ui_menu`, progress and Stop | Not yet |
| Fix: dumps print bytes as unsigned | `dump_log()` and `dump2_log()` printed each byte from 0x80 up as eight hex digits | Not yet |
| need_to_stop defined elsewhere | A program that builds in both TestDisk's and PhotoRec's command lines defines their stop flag once | Not yet |
| Rebuild's Expert settings | The numbers a rebuild asks for in Expert mode (FAT and NTFS layout), and its other Expert questions, without the text interface: `ui_number`, and where it found FATs through `ui_message` | Not yet |
| Headers rewritten for libewf | xfs.h, xfs_struct.h, ufs.h and refs.h written again as GPL-2.0-or-later, from public descriptions of the filesystems, so TestDisk can be linked with libewf | Not yet |
| Fix: newer libewf | configure.ac now checks for `libewf_handle_read_buffer_at_offset` and `libewf_handle_write_buffer_at_offset`. ewf.c already used them when they were there, but nothing defined their macros, so with libewf3 (openSUSE Tumbleweed), which no longer has `libewf_handle_read_random`, the build failed | Not yet |

More patches come with the milestones that need them: output paths chosen by the caller,
and fixes found on the way.

## ui_hooks

Built without ncurses, TestDisk drops the questions it asks before a write (the write goes
ahead), shows no progress and can't be stopped. `src/ui_hooks.h` gives each of those places
a call that a front end can answer:

| Call | Without hooks |
|---|---|
| `ui_ask(site, answer_without_ui, format, ...)` | Asks through ncurses when built with it, otherwise returns `answer_without_ui`: the answer the code used to assume |
| `ui_progress(site, done, total)` | Nothing |
| `ui_stop_requested(site)` | 0 |
| `ui_message(site, text)` | Nothing (`display_message` has already logged the text) |
| `ui_partition_found(site, disk, partition)` | Nothing. The search's text line for the same find goes to `ui_message` |
| `ui_menu(site, options)` | Nothing. `options` is the menu's letters, as TestDisk builds them (`"DOBRCL"`…), before it asks which one |
| `ui_number(site, value, min, max, format, ...)` | Asks through ncurses when built with it (`ask_number`), otherwise returns `value`: what TestDisk worked out. A hook's number is used only within `min` to `max` (no limit when they're equal) |

`site` names the place, e.g. `dimage.append`. salvor-engine installs its hooks with
`ui_hooks_set()` (`engine/src/hooks.c`).

Converting a site, from `dimage.c`:

```c
/* before */
#ifdef HAVE_NCURSES
    if(stat_buf.st_size > 0)
      res=ask_confirmation("Append to existing file ? (Y/N)");
#endif

/* after */
    if(stat_buf.st_size > 0)
      res=ui_ask("dimage.append", 1, "Append to existing file ? (Y/N)");
```

Where ncurses draws inline (a progress bar, a key check), the ncurses code stays and the
hook call goes beside it. Without hooks `ui_progress` does nothing, so it needs no `#ifdef`.

**The audit.** [`ui-sites.yaml`](ui-sites.yaml) lists every call into the ncurses
interface in the files salvor-engine builds (`sites`), and every hook call by site name
(`hooks`). `tools/check_feature_map.py` fails when:

- a site is missing from the list, or the list names one the code no longer has;
- a site is marked `hooked` but its function has no matching hook call;
- a site is `waived` without a reason;
- the `hooks` list doesn't match the code, or two hook calls share a site name;
- `display_message` stops handing its text to `ui_message`.

After converting sites, run `python3 -I tools/check_feature_map.py --update-ui-sites`, then
set each remaining site's status by hand.

## PhotoRec progress and result

Built without ncurses, PhotoRec's passes report nothing while they run. Each pass now
calls `ui_progress` once a second, beside its ncurses progress bar, with how far it is
into the partition (bytes from its start) and the partition's size:

| Site | Pass |
|---|---|
| `photorec.blocksize` | Finding the block size (`phbs.c`) |
| `photorec.search` | The main search, and keeping partly recovered files (`psearchn.c`) |
| `photorec.bruteforce` | Brute force for fragmented files (`phbf.c`) |
| `photorec.unformat` | FAT unformat (`fat_unformat.c`) |

salvor-engine reads the rest (files saved, counts per format) from the `ph_param` it
passed in. Stop keeps working the way PhotoRec's signal handler does it: the front end
sets `need_to_stop`, which every pass checks.

`photorec()` used to return 0 whatever happened, and without ncurses the end screen that
says why it ended isn't shown. It now returns the `pstatus_t` its last pass ended with:
`PSTATUS_OK`, `PSTATUS_STOP`, `PSTATUS_ENOSPC` or `PSTATUS_EACCES`.

## PhotoRec file handler

`photorec_set_file_saved_handler(handler)` (`photorec.h`): `file_finish2()` and
`file_finish_bf()` call the handler each time PhotoRec keeps a file, once its name (after
any rename, e.g. `f0008192_notes.zip`), size and blocks (`file_recovery->location`) are
final and before they are freed. NULL, the default, calls nothing. It sits in
`photorec.c`, not `ui_hooks.c`, because QPhotoRec links `photorec.c` without the ncurses
files `ui_hooks.c` needs. salvor-engine draws the sector map and lists the newest files
with it (`engine/src/deepscan.c`).

## PhotoRec questions, and the unformat hang

Two expert choices were only offered through ncurses: trying to unformat a FAT filesystem
before the search, and saving the data no file claimed (`image_remaining.dd`) at the end.
Both now ask through `ui_ask`, and `gen_image()` is built without ncurses. salvor-engine
answers from the request (`unformat`, `leftover`; `hooks_set_answer`), and answers
"leftover" No once a scan is stopped: what it hasn't searched yet isn't leftover.

Trying the first showed an upstream hang: `fat_unformat()` sets the block size to 0 when
it can't find the cluster size, `photorec()` restores the one known before the pass (0
too, unless free space only set one), and the next pass never moves on. It now falls back
to the sector size, as `params_reset_aux()` does.

## fidentify --json

salvor-engine builds upstream's `fidentify.c` as it is, with its `main()` renamed, for
`salvor-engine fidentify`: the same command line, output and `fidentify.log`. Identify
files in the app adds `--json`, which prints one object per file:

```json
{"file": "recup_dir.1/f0002048.png", "extension": "png", "description": "Portable/JPEG/Multiple-Image Network Graphics", "size": 5120, "file_size": 5120, "time": 1765609920}
```

`size` and `file_size` come with `--check` (where the format says the file ends, 0 when
it's broken, and the file's own size); `time` with `--time`. `extension` is null for a
file of no known type, with `"empty": true` for an empty one; a file that can't be opened
gives `"unreadable": true`. Where the text output calls a broken file "unknown", the JSON
keeps the type its start shows. Each line is flushed as it's written, and no
`fidentify.log` is made.

## NTFS undelete

TestDisk finds deleted NTFS files by reading every MFT record that's no longer in use
(`ntfs_udl.c`), but only behind its ncurses menu or `/cmd … allundelete`, which writes
everything to the current folder. Two functions in `ntfs_udl.h` give the same to a front
end, on a `dir_data_t` that `dir_partition_ntfs_init()` opened:

| Call | Does |
|---|---|
| `ntfs_udl_scan(dir_data, dir_list)` | Adds each deleted file with data left to `dir_list`, one entry per data stream, named `parent/name[:stream]`, as TestDisk lists them. Reports `ui_progress("ntfs_udl.scan", record, records)` every 4096 records and stops when `ui_stop_requested("ntfs_udl.scan")` says so |
| `ntfs_udl_undelete(dir_data, inode, dest)` | Writes the record's data streams into `dest`, as `dest/parent/name` and `name:stream`, with the file's date |

Both return -2 when built without ntfs-3g or ntfsprogs. `undelete_file()`'s path buffer
grew from 256 to 4096 bytes, so a long output folder isn't cut short. salvor-engine uses
them for `ntfs_deleted` and for `copy_files` items with `undelete` (`engine/src/files.c`).

## Fix: NTFS listing stops early

When a folder's index names a file whose MFT record can't be opened (the record is no
longer in use, or is damaged), `ntfs_td_list_entry()` returned -1, and `ntfs_readdir()`
stops at the first callback that fails. Every name after that one was left out of the
listing, in TestDisk too, with only "ntfs_readdir failed" in the log. Such a name is now
logged and skipped, and the rest of the folder is listed.

## Fix: FAT times on Windows

FAT and exFAT keep local time, and `set_secwest()` (`common.c`) works out how far this
computer's zone is from UTC to turn it into Unix time. Where `struct tm` has no
`tm_gmtoff`, as with mingw, it read the C library's `timezone` variable, which on Windows
can still hold its default of 28800 (eight hours west) at that point: every FAT time came
out eight hours off from what Windows itself shows. With mingw it now reads UTC's clock
time as local time with `mktime()` and takes the difference, daylight saving included.

## Partition search

TestDisk's Quick and Deeper Search (`search_part()`, `godmode.c`) and the list its Write
makes were reachable only through `interface_recovery()`'s ncurses screens. `godmode.h`
now declares three of its functions for a front end:

| Call | Does |
|---|---|
| `search_part(disk, list_part_org, verbose, dump_ind, fast_mode, current_cmd)` | The search, as before (it was `static`). Built without ncurses, it asks `ui_stop_requested("godmode.search")` at each step: 1 stops, 2 skips to the next place to look first (TestDisk's F), 3 jumps about 5% ahead (TestDisk's +). It reports `ui_progress("godmode.search", position, end)` about once a second, each partition found as `ui_message("godmode.found", line)` and
`ui_partition_found("godmode.found", disk, partition)`, and each one that ends past the end of the disk as `ui_message("godmode.beyond_end", line)` |
| `align_structure(list_part, disk, align)` | Rounds each partition's end up, as after a search (it was `static`) |
| `partitions_to_write(disk, list_part_org, max_ext, verbose, &can_ask_minmax_ext)` | The list `ask_write_partition_table()` writes: partitions not deleted, sorted, with the Intel extended partition made around the logical ones (the smallest, or the largest with `max_ext`), in table order. `can_ask_minmax_ext` says whether the two differ |

`ask_write_partition_table()` now calls `partitions_to_write()` for its list, so TestDisk
itself writes what it wrote before. Built with ncurses, `search_part()` is unchanged.
salvor-engine uses them for `search_partitions` and `stage_partitions`
(`engine/src/partitions.c`).

## Fix: a partition's line overruns

`aff_part_aux()` (`intrf.c`) builds a partition's line in a 200-byte buffer, adding what
each `snprintf()` returns to its position. That is the length it would have written, so
a long line (a long GPT name and label) carried the position past the end, the next
size wrapped round to a huge number, and the label was written past the buffer. The
position now stops at the end of the buffer, and a line that long is cut short.

## Fix: Linux GPT partitions unknown

`check_part_gpt()` (`partgpt.c`) looked for Linux filesystems only in partitions of
Microsoft's basic data type, as older Linux tools made them. Linux installers now give
their filesystems Linux's own types: "Linux filesystem data" (`0FC63DAF-…`), and /home
and /srv. Analyse found no filesystem in those, so it showed ext4 and the others as
unknown, and their files couldn't be listed. They now get the same Linux check
(`check_linux()`: ext2/3/4, XFS, btrfs, JFS, ReiserFS, F2FS, LUKS and others).

## Fix: Load backup on Humax

`interface_load()` (`tload.c`) checks each partition of the chosen backup with
`arch->check_part`, which Humax tables don't have: Load backup on a Humax drive called a
null pointer. It now checks only where the table type has a check. (salvor-engine's
own `load_partitions` doesn't use `interface_load()`, which needs ncurses to choose.)

## Repair

Built without ncurses, the boot sector screens skip several writes and do others without
asking: FAT32's copies between the boot sector and its backup were inside
`#ifdef HAVE_NCURSES`, so they never happened, while NTFS's copies went ahead without a
question. Each of those questions is now a `ui_ask`, and the ones that were skipped are
asked (default No, as before, so a front end without hooks still skips them):

| Site | Question |
|---|---|
| `fat32.copy_to_backup`, `fat32.copy_from_backup` | Copy the FAT32 boot sector over its backup, or the backup over it (`fat32.c`) |
| `ntfs.copy_to_backup`, `ntfs.copy_from_backup` | The same for NTFS (`tntfs.c`); `noconfirm` still skips it |
| `exfat.copy_to_backup`, `exfat.copy_from_backup` | The same for exFAT's boot region (`texfat.c`) |
| `hfs.copy_to_backup`, `hfs.copy_from_backup` | The same for an HFS/HFS+ volume header (`thfs.c`) |
| `fat.rebuild.write`, `ntfs_adv.write` | Write the rebuilt boot sector (`fat_adv.c`, `ntfs_adv.c`); `noconfirm` skips it |
| `fat_repair.copy_fat`, `fat_repair.remove_invalid`, `fat_repair.remove_invalid_2` and the same three under `fat_repair.end.` | Repair FAT's fixes, before and after it rebuilds the tables (`fat_adv.c`) |
| `fat.init_root` | Clear a FAT12/16 root folder that holds broken entries (`fat_adv.c`) |
| `ntfs_fix.mirror_from_mft`, `ntfs_fix.mft_from_mirror` | Repair MFT: copy the MFT over its mirror, or the mirror over the MFT (`ntfs_fix.c`) |
| `ntfs_fix.choose_mirror`, `ntfs_fix.choose_mft` | Repair MFT in Expert mode, when both copies read or neither does: keep the mirror, or keep the MFT. The ncurses menu's two choices; no by default |

Each boot sector screen (`fat32.boot`, `fat1x.boot`, `ntfs.boot`, `exfat.boot`,
`hfs.boot`) calls `ui_menu(site, options)` with the letters it offers, after it has
checked both copies: D Dump, O copy the boot sector to the backup, B copy the backup to
the boot sector, R Rebuild, C Repair FAT, I Init Root, M Repair MFT, L List. A front end
learns what TestDisk would offer without copying its rules. The searches that take a
while (`fat.find_type`, `fat.find_cluster_size`, `fat.find_root_cluster`,
`ntfs_adv.search_mft`, `ext2.search_superblock`) report `ui_progress` and stop when
`ui_stop_requested` says so.

salvor-engine runs these screens on a staging disk, driven by their `/cmd` words, and
answers each question yes: nothing reaches the drive before the app's Review changes
(`engine/src/repair.c`). A rebuild's Expert mode is below.

## Rebuild's Expert settings

In Expert mode, Rebuild BS asks for the numbers it builds the boot sector from, each
with the value it worked out, and shows where it found FATs. All of it was inside
`#ifdef HAVE_NCURSES`: built without ncurses, Expert mode changed nothing. Each number is
now a `ui_number` and each question a `ui_ask`, and the code they feed (choosing among
the FATs found, making a new FAT32 root folder) builds without ncurses:

| Site | Asks for (file) |
|---|---|
| `fat.fat1`, `fat.fat2` | Where the first and second FAT start, in sectors (`fat_adv.c`). FAT2 is asked only with FAT1 above 0 |
| `fat.fats` | How many FATs, 1 or 2; asked only when FAT2 comes after FAT1 |
| `fat.cluster_size` | Sectors per cluster, 0 to 128; anything but a power of two fails as before ("Can't get cluster size") |
| `fat.root_cluster` | FAT32: the root folder's first cluster, 2 to the last cluster |
| `ntfs_adv.sectors_per_cluster`, `ntfs_adv.mft_lcn`, `ntfs_adv.mftmirr_lcn`, `ntfs_adv.mft_record_size` | NTFS: the cluster size, where the MFT and its mirror start, and an MFT record's size (`ntfs_adv.c`) |

| Site | Question |
|---|---|
| `fat.new_root_cluster`, `fat.new_root_cluster.write` | FAT32, when the root folder can't be found: make a new one in the first free cluster holding the first-level folders found, and write it. Default No |
| `ntfs_adv.use_mft`, `ntfs_adv.use_mft_search` | Use the MFT found at a place, or look on. Default No |

`select_fat_info()` hands the list of places a FAT may start, a line each as
` FAT sector score`, to `ui_message("fat.locations", …)`, as its Expert screen shows it.

salvor-engine sets these only when the request has `numbers` ([protocol](protocol.md#stage_repair)).
It answers each number with the request's own when it's within the limits, else
TestDisk's; it answers `fat.new_root_cluster` no unless the request says yes, and the
Use MFT questions yes, so the first MFT found is used, as without Expert mode (a
different one is set through `ntfs_adv.mft_lcn`).

## Fix: dumps print bytes as unsigned

`dump_log()` and `dump2_log()` (`log.c`) read the buffer through a plain `char`, which is
signed on x86, so each byte from 0x80 up was printed sign-extended: a FAT boot sector's
first row came out as `0000 ffffffeb3cffffff904d` instead of `0000 eb3c904d`. They read
it as `unsigned char` now. Salvor's sector viewer adds TestDisk's dump to the log.

## need_to_stop defined elsewhere

`testdisk.c` and `phmain.c` each define `need_to_stop`, the flag their Ctrl+C handler
sets and the core checks. salvor-engine builds both in, with `main` renamed, for
`salvor-engine testdisk` and `salvor-engine photorec`, and defines the flag itself.
Built with `NEED_TO_STOP_DEFINED_ELSEWHERE`, each file declares it `extern` instead.
Without the macro nothing changes.

## log_set_handler

`log_open()` points stderr at TestDisk's log file. salvor-engine instead calls
`log_set_handler()`: it receives every log line even with no log file open, and sends them
to the app as `log` events ([protocol](protocol.md#events)).

## Headers rewritten for libewf

Four of TestDisk's headers were GPL-2.0-only: `xfs.h`, `xfs_struct.h` (also used by the
carvers and fidentify), `ufs.h` and `refs.h`. GPL-2.0-only code can't be combined with
LGPL-3.0-or-later code, and libewf, which reads EnCase (E01) images, is LGPL-3.0-or-later.
So the fork has them written again, as GPL-2.0-or-later, without the old text. Each header
has a provenance note saying where its layout came from:

| Header | Layout from |
|---|---|
| `xfs_struct.h`, `xfs.h` | "XFS Algorithms & Data Structures", 3rd edition, the superblock section (Silicon Graphics, CC BY-SA 3.0) |
| `ufs.h` | FreeBSD's `sys/ufs/ffs/fs.h` (BSD-3-Clause): `struct fs`, 1376 bytes, with `fs_magic` at 0x55c |
| `refs.h` | libfsrefs' description of the ReFS volume header (Joachim Metz) |

The structures keep the names TestDisk's code uses, so no `.c` file changed. Every field
TestDisk reads was checked to sit at the same offset as before, by compiling both
versions; the old UFS structure was one byte longer than FreeBSD's, which nothing used.
Each header checks its structure's size when it is compiled (XFS 264 bytes, UFS 1376,
ReFS 0x48). Salvor's tests read superblocks laid out by hand from FreeBSD's and
libfsrefs' descriptions, and XFS made by `mkfs.xfs` (`tests/engine/test_partitions.py`).

## Keeping up with upstream

```sh
cd third_party/testdisk
git fetch https://github.com/cgsecurity/testdisk.git master
git rebase FETCH_HEAD
cd ../..
python3 -I tools/check_feature_map.py
```

Then build and test as usual, push the branch to the fork, and commit the new submodule
commit in Salvor.
