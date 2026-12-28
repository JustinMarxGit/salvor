# Salvor

Salvor is a free, open-source app for getting data back from damaged, formatted or wiped drives
and memory cards. It runs on Windows and Linux.

It is built on [TestDisk and PhotoRec](https://www.cgsecurity.org/), the long-standing recovery
tools by Christophe Grenier. Those tools are powerful but work from a text-only terminal screen,
with menus to memorise and a few hidden keys. Salvor gives every one of their features a proper
desktop interface, and it writes nothing to your drive until you press a clearly marked
**Write** button.

> **Status: early development.** The test builds open drives and disk images, show their
> partitions and any warnings, and run PhotoRec's deep scan: it lists the files it finds, and
> you choose, rename and save the ones you want. A guide takes people new to data recovery
> through it step by step. The other recovery tools arrive over the next test builds; until
> then, use [TestDisk](https://www.cgsecurity.org/wiki/TestDisk_Download) directly for those.

## What it will do

- **Find lost partitions** and put the partition table back (TestDisk's Quick and Deeper Search).
- **Browse a damaged drive and copy files off it**, including recently deleted files on FAT,
  exFAT, NTFS and ext2/3/4.
- **Deep scan:** recover files by their content when the filesystem is gone (PhotoRec, 350+ file
  types, grouped so you can pick "photos" instead of hunting through extensions). It lists what
  it finds first, with photo thumbnails and the dates inside the files, so you choose the files
  you want, rename them, and save them where you like; nothing is copied until you do. On SSDs it
  first checks whether the drive has already erased deleted data, so you don't wait hours for
  nothing.
- **Rebuild fragmented files.** Large files, such as long video recordings, are often stored in
  hundreds of pieces across the drive. Once the drive's record of where those pieces are has
  been reused, other tools get back only the first piece. Salvor finds the pieces and joins them
  where the file's own checksums or structure show they belong together, then shows what came
  back and what is missing. It does this for MKV and WebM video (such as OBS recordings), JPEG
  photos, Office and OpenDocument files, PDFs, MP4, MOV and AVI video, PNG pictures, Ogg, FLAC
  and MP3 sound, TV and camcorder recordings, gzip files, SQLite databases, and 7z and RAR
  archives.
- **Repair:** rebuild FAT and NTFS boot sectors, fix FAT tables and the NTFS MFT, and find ext
  backup superblocks.
- **Create an image** of a failing drive first, then recover from the copy.
- **Disk tools:** geometry, partition table type, a sector viewer, and opening a partition the
  table doesn't list.
- **Command-line tools:** TestDisk's, PhotoRec's and fidentify's own command lines, for scripts
  (`salvor-engine testdisk /cmd …`). Help → Command-line tools shows how to start them. Changes
  made there don't get Salvor's review, backup or Undo.

Salvor starts by asking what happened and takes you to the right tool, or you can go straight to
your drives. Every setting has one place, and a search box (Ctrl K) finds any of them, including
by its TestDisk or PhotoRec name.

The [user guide](docs/guide/README.md) explains each tab in plain English. It's also built in:
Help → User guide, or F1, opens it at the page for where you are.

## Safety first

- Recovered files can't be saved onto the drive you are recovering from.
- Salvor never writes logs, temporary files or updates to a drive you are recovering. If it's
  the drive your computer runs from, Salvor tells you and suggests imaging it first or running
  from a USB stick, because the operating system keeps writing to that drive.
- Before any change to a drive, the original sectors are saved so the change can be undone.

## Installing

There is no finished version yet. Test builds are on the
[Releases](https://github.com/JustinMarxGit/salvor/releases) page: a Windows installer, a
portable Windows zip and a Linux AppImage. Every copy can update itself to the newest release.
Windows says "Unknown publisher" for them, because Salvor isn't code-signed yet. On "Windows
protected your PC", choose **More info**, then **Run anyway**; when it asks whether to let the
app make changes, choose **Yes**.

When the first version is out, there will also be packages for Arch (AUR), Debian, Ubuntu,
Fedora and openSUSE.

To build from source, see [docs/building.md](docs/building.md).

## Credits and licences

- **TestDisk and PhotoRec** © Christophe Grenier, [CGSecurity](https://www.cgsecurity.org/),
  GPL-2.0-or-later. Salvor builds them from a lightly patched copy in `third_party/testdisk`
  ([JustinMarxGit/testdisk](https://github.com/JustinMarxGit/testdisk), branch `salvor-hooks`).
  The patches are written to be offered back upstream: see
  [docs/testdisk-fork.md](docs/testdisk-fork.md).
- **Salvor's app** is GPL-3.0-or-later (see `LICENSE`). **Salvor's engine code** is
  GPL-2.0-or-later (see `LICENSES/GPL-2.0-or-later.txt`), so it can go back upstream too.
- **FAAD2** © M. Bakker, Nero AG and others, GPL-2.0-or-later: the engine uses it to read
  AAC sound when it fixes an MP4 or MOV video. The builds Salvor publishes include it.
- **libarchive** © Tim Kientzle and others, BSD-2-Clause: the engine unpacks RAR files
  through it when it puts a RAR archive found in pieces back together. The builds Salvor
  publishes include it. The RAR archives the tests use come from libarchive's own test
  suite ([tests/engine/rar/README.md](tests/engine/rar/README.md)).
- **libewf** © Joachim Metz, LGPL-3.0-or-later: the engine reads EnCase (E01) images
  through it, on Linux. The AppImage includes it as a library of its own. TestDisk's XFS,
  UFS and ReFS headers were GPL-2.0-only, which can't be combined with it, so the fork
  has them rewritten as GPL-2.0-or-later from public descriptions of those filesystems
  ([docs/testdisk-fork.md](docs/testdisk-fork.md#headers-rewritten-for-libewf)).
- **Everything else the downloads carry** (Qt, ICU, libntfs-3g, e2fsprogs and more) is listed
  with its licence and where its source is in Settings → About → Licences. The files are in
  `usr/share/licenses/salvor` in the AppImage and `licences` in the Windows version folder,
  gathered by `tools/collect_licences.py` when the downloads are built.
- Salvor is an independent project and is not affiliated with CGSecurity.
