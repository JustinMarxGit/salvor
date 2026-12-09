# Salvor

Salvor is a free, open-source app for getting data back from damaged, formatted or wiped drives
and memory cards. It runs on Windows and Linux.

It is built on [TestDisk and PhotoRec](https://www.cgsecurity.org/), the long-standing recovery
tools by Christophe Grenier. Those tools are powerful but work from a text-only terminal screen,
with menus to memorise and a few hidden keys. Salvor gives every one of their features a proper
desktop interface, and it writes nothing to your drive until you press a clearly marked
**Write** button.

> **Status: early development.** Nothing here is ready to use yet. If you need to recover data
> today, use [TestDisk or PhotoRec](https://www.cgsecurity.org/wiki/TestDisk_Download) directly.

## What it will do

- **Find lost partitions** and put the partition table back (TestDisk's Quick and Deeper Search).
- **Browse a damaged drive and copy files off it**, including recently deleted files on FAT,
  exFAT, NTFS and ext2/3/4.
- **Deep scan:** recover files by their content when the filesystem is gone (PhotoRec, 350+ file
  types, grouped so you can pick "photos" instead of hunting through extensions). On SSDs it
  first checks whether the drive has already erased deleted data, so you don't wait hours for
  nothing.
- **Rebuild videos** that were split into pieces across the drive, such as long OBS recordings,
  even when the file's own header and the filesystem's record of it are gone. Pieces are joined
  only where the video's own checksums prove they belong together, and Salvor shows which parts
  of each recording came back.
- **Repair:** rebuild FAT and NTFS boot sectors, fix FAT tables and the NTFS MFT, and find ext
  backup superblocks.
- **Create an image** of a failing drive first, then recover from the copy.
- **Disk tools:** geometry, partition table type, a sector viewer, and TestDisk's scripting
  commands.

Salvor starts by asking what happened and takes you to the right tool, or you can go straight to
your drives. Every setting has one place, and a search box (Ctrl K) finds any of them, including
by its TestDisk or PhotoRec name.

## Safety first

- Recovered files can't be saved onto the drive you are recovering from.
- Salvor never writes logs, temporary files or updates to a drive you are recovering. If it's
  the drive your computer runs from, Salvor tells you and suggests imaging it first or running
  from a USB stick, because the operating system keeps writing to that drive.
- Before any change to a drive, the original sectors are saved so the change can be undone.

## Installing

Not yet. When the first version is out it will be available as a Windows installer, a portable
Windows zip, a Linux AppImage, and packages for Arch (AUR), Debian, Ubuntu, Fedora and openSUSE.
Every copy can update itself to the newest release.

To build from source, see [docs/building.md](docs/building.md).

## Credits and licences

- **TestDisk and PhotoRec** © Christophe Grenier, [CGSecurity](https://www.cgsecurity.org/),
  GPL-2.0-or-later. Salvor builds them from a lightly patched copy in `third_party/testdisk`
  ([JustinMarxGit/testdisk](https://github.com/JustinMarxGit/testdisk), branch `salvor-hooks`).
  The patches are offered back upstream.
- **Salvor's app** is GPL-3.0-or-later (see `LICENSE`). **Salvor's engine code** is
  GPL-2.0-or-later (see `LICENSES/GPL-2.0-or-later.txt`), so it can go back upstream too.
- Salvor is an independent project and is not affiliated with CGSecurity.
