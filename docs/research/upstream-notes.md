# Upstream notes: how TestDisk/PhotoRec are built inside

Research notes from reading cgsecurity/testdisk `master` @ `1656893` (7.3-WIP, 2026-12-06), the
same commit `third_party/testdisk` is pinned to. Paths are under `src/` unless noted. Line numbers
refer to that commit. Items marked *(inferred)* were not confirmed line by line.

The user-facing inventory (every menu, key, prompt, flag, `/cmd` keyword and file format) lives
in `docs/feature-map.yaml`. This file covers internals that the engine has to deal with.

## Project status

- Version string `7.3-WIP` (configure.ac:5). Tags: v7.2 (2024-02-22), v7.1 (2019), v7.0 (2015).
- Effectively one maintainer (3,391 commits; next contributor 7). 37 commits in the last year,
  mostly Frama-C annotations in `file_*.c` (those files churn; our patches should avoid them).
- Open, unanswered GUI-related PRs: #219 "QTestDisk" (Qt front end driving `/cmd` and parsing
  the log), #220 (`/logjson` for TestDisk). Issue #69 "Feature: Library" (2019), #160 (`/json`).
- Autotools only; no CMake, no CI (a stale `.travis.yml`).

## Source groups (src/Makefile.am)

- `smallbase_C` (:39) shared by all programs; `base_C` (:41) and `fs_C` (:44) are UI-free.
- `testdisk_ncurses_C` (:47) mixes UI with core operations: fat_adv, ntfs_adv, ntfs_fix,
  ntfs_udl, ext2_sb, dimage, dirpart, plus addpart, chgarch, chgtype, geometry.
- `photorec_C` (:408): photorec, phcfg, dir, exfatp, ext2p, fatp, ntfsp, ext2grp, file_found,
  pdisksel, poptions, sessionp, dfxml, json_log, partgptro (read-only GPT).
- `photorec_ncurses_C` (:412) holds the UI files **and the carving loops**: psearchn, phbs,
  phbf, fat_unformat, phrecn, ppartseln, pdiskseln, pfree_whole, pblocksize, phcli, phnc, askloc.
- `file_C` (:52-404): 351 `file_*.c` carvers + filegen.c + utfsize.c.
- Programs: `testdisk`, `photorec` (+ suspend_no.c), `qphotorec` (photorec minus ncurses files,
  plus qmainrec/qphotorec/qphbs/qpsearch), `fidentify` (file_C + smallbase_C + fidentify.c).
  Extras not built by default: `photorecf`, `fuzzerfidentify`.

## configure options and optional libraries

| Switch | Library | Enables |
|---|---|---|
| `--without-ncurses` | ncursesw/ncurses/pdcurses/curses | text UI (all programs still build; interactive entry points return 0) |
| `--without-ext2fs` | libext2fs + com_err | ext2/3/4 listing & undelete; PhotoRec ext free-space mode |
| `--without-ntfs3g` / `--without-ntfs` | libntfs-3g (else old libntfs) | NTFS listing, undelete, PhotoRec NTFS free space, Repair MFT decisions |
| `--without-ewf` | libewf (LGPLv3+) | `.E01` images |
| `--without-reiserfs` | libreiserfs + libdal | ReiserFS listing (TestDisk) |
| `--without-jpeg` | libjpeg | stronger JPEG validation |
| `--without-zlib` | zlib | gzip content checks |
| `--without-iconv` | iconv | Unicode filenames |
| `--without-uuid` / `--enable-missing-uuid-ok` | libuuid | new GPT GUIDs |
| `--enable-qt` (default) | Qt6, else Qt5 | qphotorec |

Also `--disable-dfxml`, `--enable-sudo`, `--enable-assert` (asserts on by default), coverage,
gprof. No `config.h.in` is committed; autoheader generates it, so Salvor's CMake writes its own.

## Windows builds upstream

- `compile.sh` cross-compiles (DJGPP, Cygwin, MinGW, Darwin, ARM). MinGW uses ntfsprogs 2.0.0
  (old libntfs) and **no e2fsprogs**; Cygwin adds e2fsprogs 1.42.8.
- Fedora COPR `mingw-testdisk-copr.spec`: libewf, libjpeg-turbo, ntfsprogs, pdcurses, qt5,
  win-iconv, zlib, `--enable-missing-uuid-ok`.
- `win/*.manifest` requests `highestAvailable`.
- MSYS2 packages Qt6, libsodium, zlib, libjpeg-turbo, iconv, ncurses, pdcurses, cjson — but not
  libewf, e2fsprogs or ntfs-3g (checked 2026-12-09).

## How the UI is woven into the core

Patterns:
1. A `char **current_cmd` parameter runs through most operations. When set, the function reads
   `/cmd` tokens (`check_command`, `skip_comma_in_command`, common.c:453-503) and runs
   non-interactively; otherwise it draws ncurses menus.
2. `wmove`/`wprintw`/`check_enter_key_or_s` inside long loops (godmode.c:591-637,
   dimage.c:232-242, ext2_sbn.c:107-118, fat_adv.c:2406-2415).
3. `ask_confirmation()` exists only in ncurses builds (intrfn.h:29-82, intrfn.c:911). Without
   ncurses some writes are simply never confirmed (answer = NO).
4. Messages go to a global screen buffer via `screen_buffer_add` (intrf.c:66-69): fat.c ×31,
   parti386.c ×27, partgpt.c ×19.

| Operation | Entry point | Usable without UI? |
|---|---|---|
| Disk enumeration | `hd_parse` hdaccess.c:270; `file_test_availability` :1723; `file_test_availability_win32` win32.c:250; `new_diskcache` hdcache.c:305 | Yes |
| Table read/write | `arch_fnct_t` common.h:383-404 (`read_part`, `write_part(disk,list,ro,verbose)`, `test_structure`…); dry run = `write_part(..,RO,..)` godmode.c:1459 | Yes (messages go to the screen buffer) |
| Partition search | `search_part` **static** godmode.c:535; only `interface_recovery` exported (godmode.h:36) | No: progress + stop/skip/'+' keys inline (godmode.c:591-637); write confirm :1433-1436 |
| Directory list/copy | `dir_partition_{fat,ntfs,exfat,ext2,reiser}_init` fill `dir_data_t` with `get_dir`/`copy_file`/`close` (dir_common.h:61-74) | Yes — cleanest layer; selective/recursive copy with progress is ncurses-only (dirn.c:59-80, 680); `/cmd` only copies a whole partition (dirpart.c:189-218) |
| FAT/NTFS boot rebuild | `rebuild_FAT_BS` fat_adv.h:34; ntfs_adv.c:257 | No: compute/menu/write interleaved (fat_adv.c:918-1060); `exit(1)` at fat_adv.c:1128, 1246 |
| Repair FAT / Init Root | fat_adv.h:42, 50 | No: writes only after ncurses confirm (fat_adv.c:2274-2276, 2484-2497) |
| Repair MFT | `repair_MFT` ntfs_fix.h:34 | No: writes only after ncurses confirm (ntfs_fix.c:218-233); same for "Use MFT from…" (ntfs_adv.c:494-495, 562-563) |
| NTFS undelete | `ntfs_undelete_part` ntfs_udl.h:34 | Partial: `/cmd` only `allundelete` to cwd (ntfs_udl.c:1600-1638); filters/selection ncurses-only (:1225-1540) |
| FAT/exFAT/ext undelete | `dir_partition` showing deleted entries (fat_dir.c:536, exfat_dir.c:409, ext2_dir.c:385) | Listing yes; picking/copying is in dirn.c |
| ext superblocks | `search_superblock` ext2_sbn.h:35 | Mostly; ncurses progress inline |
| Image creation | `disk_image(disk,part,path)` dimage.c:100 | Mostly; progress/stop ncurses-only (:232-242); "Append?" prompt (:133-136) |
| PhotoRec carving | `photorec_aux` psearchn.c:80; `ph_param`/`ph_options` photorec.h:37-65 | Mostly; cancel via global `need_to_stop` (psearchn.c:357) |

## Hazards when embedding

- **Global state** (one session per process): log.c:54-60 (`log_handle`, `log_levels`,
  `json_log_callback`), json_log.c:49, dfxml.c:71-77, screen buffer intrf.c:66-67 and :148,
  `need_to_stop` (testdisk.c:77, phmain.c:94), `file_check_list` filegen.c:105,
  `array_file_enable[]` file_list.c:1089, photorec.c:73 and :623, next.c:49-50,
  ext2_dir.c:100 `shared_ioch`, ntfs_udl.c:170 `opts`, pdiskseln.c:248, dirn.c:632;
  `io_redir_add_redir` swaps a live disk's function pointers (io_redir.c:74-126).
- **Process exits:** `MALLOC` exits on out-of-memory (common.c:96-101); `exit(1)` at
  fat_adv.c:1128, 1246 and photorec.c:1140-1142; 27 `assert()`s, on by default; `atexit` in
  msdos.c:83.
- **Signals:** testdisk.c:76-100, 248-263 and phmain.c:101-125, 212-222 install handlers that call
  non-signal-safe functions and `kill(0,sig)` the **whole process group** on a second signal.
  TestDisk never checks `need_to_stop`.
- **Terminal:** ncurses builds call `start_ncurses` even in `/cmd` mode (testdisk.c:390-396,
  phmain.c:388), need ≥24 lines, and wait on `getchar()` on failure.
- **Logging:** `log_open` does `dup2(fileno(log),2)`, taking over stderr (log.c:81-103). Levels
  are a bit mask (`log_set_levels`, log.c:63-68). The only callback hook in the code base is
  `log_set_json_handler` (log.c:70-74), active only while a log file is open.
- **Memory:** disk objects are wrapper chains (raw/Windows/EWF → cache → redirection),
  freed with `disk->clean()`; `delete_list_disk` (fnctdsk.c:262-282); `part_free_list` vs
  `part_free_list_only` (fnctdsk.h:120-146, 196); `delete_list_file` (dir.h:54).
- **Threads:** none. QPhotoRec runs scans on the GUI thread with `processEvents()`.

## Progress and cancel today

- TestDisk search: ncurses "Analyse cylinder… %" only; no hook.
- PhotoRec: once per second updates the screen and `json_log_progress`; saves the session every
  5 minutes (psearchn.c:121, 346-370). `/logjson <file>` (phmain.c:270-274, 449-454) writes JSON
  Lines: `progress` (pass, current/total sectors, files found, elapsed, ETA, per-extension
  counts; json_log.c:228-277), `completion` (:279-318), `log` (:365-401), plus session_start,
  cli_params, disk_info, partition_info, session_resume.
- Image creation and file copy: ncurses counters only; `dir_whole_partition_copy` logs a summary.
- No progress or cancel callback API exists anywhere.

## Platform disk access

- **Linux enumeration** (hdaccess.c:327-446): fixed probes of legacy devices and
  `/dev/mmcblk0-9`, then globs `/dev/sd[a-z]`, `/dev/sd[a-z][a-z]`, `/dev/mapper/*`, `/dev/md*`,
  `/dev/sr?`, `/dev/dm-*`, `/dev/vd[a-z]`, `/dev/xvd?`, `/dev/loop[0-9]*`,
  `/dev/nvme[0-9]n[0-9]`. Misses nvme10+, namespaces 10+, mmcblk10+, nbd, zram *(inferred)*.
  Model/serial/firmware from sysfs, SCSI INQUIRY and `HDIO_GET_IDENTITY` (:1081-1200).
- **Linux open** (:1744-1807): RW exclusive → RW → RO exclusive → RO; `BLKROGET` forces RO;
  `/direct` adds `O_DIRECT`. TestDisk opens RW (testdisk.c:236); PhotoRec/QPhotoRec open RO
  (phmain.c:176, qphotorec.cpp:97). `BLKRRPART` after writes is commented out (:1394-1402), hence
  "reboot to apply".
- **Sector size and size:** `BLKSSZGET`, `BLKGETSIZE64`; Windows `GetDiskFreeSpaceA`, then
  `IOCTL_DISK_GET_DRIVE_GEOMETRY(_EX)`, then probe reads (hdaccess.c:554-667, win32.c:69-91,
  408-425); else binary search by reading.
- **Windows** (hdaccess.c:221-306, win32.c:256-283): probes `\\.\PhysicalDrive0-63` then
  `\\.\C:`–`\\.\Z:`, dropping volumes that duplicate a disk (unless `/all`). Opens with
  `CreateFile` read+write and shared access; **no read-only retry** (so unelevated sees no
  disks) and **no volume lock, dismount or `IOCTL_DISK_UPDATE_PROPERTIES`** anywhere — raw
  writes inside a mounted volume may fail *(inferred)*.
- **Images:** raw (any regular file; sector size fixed at 512, hdaccess.c:1928; geometry guessed
  from the MBR, :1660-1706), DOSEMU (:1712-1721), EWF via "EVF" signature or `disk.E*` names
  (ewf.c:104-300). No VHD/VHDX/VMDK/qcow2 readers.

## PhotoRec internals

- Status enum (photorec.h:31): FIND_OFFSET, UNFORMAT, EXT2_ON, EXT2_ON_BF, EXT2_OFF, EXT2_OFF_BF,
  EXT2_ON_SAVE_EVERYTHING, EXT2_OFF_SAVE_EVERYTHING, QUIT. `status_inc` (photorec.c:998-1042):
  UNFORMAT → FIND_OFFSET → EXT2_ON/OFF → BF if paranoid > 1, or SAVE_EVERYTHING if paranoid == 1
  and keep_corrupted → QUIT. Run result `pstatus_t`: OK, STOP, EACCES, ENOSPC.
- Live data in `struct ph_param` (photorec.h:48-65): pass, status, offset, partition, file_nbr,
  file_stats[], real_start_time, recup_dir, dir_num. ETA = remaining × elapsed / done.
- `file_hint_t` (filegen.h:51-59): extension, description, max_filesize, recover,
  enable_by_default, register_header_check. `array_file_enable[]` (file_list.c:1089-2149):
  353 entries, 340 on by default; 6 with `recover=0`; duplicate extensions fat, sit, dump, drw.
  No category field.
- `photorec.cfg`: `ext,enable|disable` lines; `%USERPROFILE%\photorec.cfg` or
  `$HOME/.photorec.cfg` (phcfg.c:46-244). `photorec.sig` custom signatures: `ext offset sig`
  (file_sig.c:113-124, 262-330).
- `photorec.ses` (cwd; sessionp.c): `#<time>`, then the job in `/cmd` grammar, then `start-end`
  sector ranges, 40 KiB zero padding; saved per pass, on stop and every 5 minutes; deleted on
  completion; destination not stored.
- Output: `recup_dir.N`, 500 files per folder (photorec.h:25), `f%07lu.<ext>` named by start
  sector (`b` prefix in SAVE_EVERYTHING passes), timestamps from file metadata, `report.xml`
  DFXML in the first folder (dfxml.c:80-349).
- QPhotoRec copies the scan loops into C++ (qpsearch.cpp:71, qphbs.cpp), runs them on the GUI
  thread, and lacks: every Options field, table-type override, geometry, HPA/DCO warning, manual
  partitions, FAT unformat and brute force (FIXME no-ops), block-size chooser,
  image_remaining.dd, session resume, photorec.cfg, report.xml, JSON log, `/cmd`, E01 in the
  file dialog, ETA.

## Licensing

- COPYING is GPL v2; file headers say "version 2… or any later version".
- Four headers carry SGI-style **GPL-2.0-only** text: `xfs.h`, `xfs_struct.h`, `ufs.h`,
  `refs.h` (compiled via xfs.c, ufs.c, refs.c). Salvor replaces them with clean rewrites before
  the first public binary (they conflict with GPLv3 and LGPLv3+ libewf).
- No licence header: apfs_common.h, qphotorec.h, suspend_no.c.

## Prior art

- **QPhotoRec** (upstream): links the core, copies the loops; partial feature set.
- **PR #219 QTestDisk:** runs `testdisk /logname … /debug /cmd <dev> analyze[,search][,noconfirm,write]`
  and parses the log.
- **Open Data Recovery** (Rust/GTK4, GPL-3.0): wraps stock binaries with a UDisks2 file
  descriptor (`/proc/self/fd/3`); read-only partition discovery + NTFS `allundelete` only.
- Electron fork keykei2010-lang/testdisk and Python photorec wrappers: partial.
- Avoid the "TestDisk-PhotoRec-GUI-Wrapper" GitHub org (SEO spam).

## Upstream quirks found

- Loading a backup on a Humax disk likely calls a NULL check function (tload.c:219,
  parthumax.c:135) *(inferred)*.
- `/cmd` HFS tokens `originalhfsp`/`backuphfsp` compare only 11/9 characters (thfs.c:84, 89).
- "Expert only" labels without an expert check: Repair FAT (fat32.c:95, fat1x.c:89) and the
  hidden Advanced `a` key.
- The MBR-order dialog (godmode.c:996+) is unreachable (`ask_part_order` hard-coded to 0).
- The old "search for partitions created under Vista?" question is gone; 1 MiB alignment is
  always probed (godmode.c:393, 653-657).
- PhotoRec's JSON `completion` says "completed" even after a stop (phrecn.c:493).
