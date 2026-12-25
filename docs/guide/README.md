# Salvor user guide

This guide explains Salvor's window, the rules that keep your drive safe, and each of Salvor's tools. If you have just lost files, start with [Guided recovery](guided-recovery.md).

## What Salvor is for

Salvor gets back deleted files, and files from drives and memory cards that were formatted, damaged or are failing. It is built on TestDisk and PhotoRec, Christophe Grenier's long-standing recovery tools, which only have text screens. People who know TestDisk and PhotoRec find their features in the tabs, under their usual names.

## The window

### The title bar

Click Salvor's logo and name, at the top left, to go back to the guided recovery. Next to them is the search box; on the right are **Activity**, **Settings** and **Help**.

### Drives, volumes and images

Outside the guide, the panel on the left lists what Salvor can read. Click one to open it:

- **Drives**: hard drives, SSDs, USB sticks and card readers. One tagged **System** is the drive your computer runs from.
- **Volumes**: on Windows, the drive letters.
- **Images**: disk image files you have opened before. A disk image is a file holding a byte-for-byte copy of a drive. **Open image…** opens another, including EnCase images (`.E01`) on Linux.
- **Refresh drive list** (or F5) looks for drives again.

### A drive's page

At the top are the drive's name, size, connection and device path, and its type of partition table. A partition is a section of a drive with its own file system, such as a drive letter in Windows. The partition table is the list at the start of a drive that says where each partition starts.

Below is the partition map: the drive drawn to scale, one block per partition, with unallocated space (space no partition uses) hatched. Point at a block for its file system, size and sectors. Click it to choose that partition for the tabs.

Then come the tabs:

- [Overview](overview.md): facts, warnings and the partition table (TestDisk's /list).
- [Partitions](partitions.md): find lost partitions and put them back (TestDisk's Analyse).
- [Files](files.md): browse a partition and copy files off (TestDisk's List).
- [Deep scan](deep-scan.md): find files by what is inside them (PhotoRec).
- [Repair](repair.md): boot sectors, the FAT, the MFT and ext superblocks (TestDisk's Advanced).
- [Create image](create-image.md): copy a drive into an image file (TestDisk's Image Creation).
- [Disk tools](disk-tools.md), at the right: how the drive is read, a sector viewer and Identify files (TestDisk's Geometry and Editor, and fidentify).

### The status bar

The bottom line says what Salvor may do right now:

- A running job and how far it has got. Click it to go there.
- **Read-only until you press Write**, with a green light: nothing has been written. With an EnCase image (E01) open, a lock and **Read-only: E01 images can't be written** instead.
- **No changes waiting**, or how many prepared changes are not written yet. Click that to review them. On an EnCase image (E01) they say "To review" with a hollow light, since they can never be written there.
- **Reading drives allowed**, or **Disk images only · Allow Salvor to read drives**.
- **Log**, **Expert on** or **Expert off** (a switch), and the versions of Salvor and TestDisk.

### Activity

**Activity** opens a panel on the right. Long jobs, such as deep scans and partition searches, run there while you look at other drives, each with **Show** (or **Open folder**) and **Stop**. Under **Written to drives**, each write has **Undo…** and **Show backup**. **This session** lists what happened. If you close Salvor while a job runs, it asks first.

### Search (Ctrl K)

The search box finds any tool or setting by its plain name or its TestDisk or PhotoRec name, such as "deleted files" or "paranoid". Press Ctrl K, type, and press Enter. Salvor goes to that tool and marks it; if no drive is open, it asks you to pick one first. Results tagged **Writes** change a drive.

### Settings and Help

**Settings** (Ctrl+,) holds Salvor's defaults: see [Settings](settings.md). **Help** has **User guide** (this guide; F1 opens it at the page for where you are), **Recover files step by step** (the guided recovery), **Fix a video file…**, **Open Salvor's log**, **Report a problem…** (a new issue on Salvor's GitHub page), **Command-line tools** (TestDisk's, PhotoRec's and fidentify's own command lines) and **About Salvor**.

## Safety

- **Salvor only reads a drive until you review a change and press a red Write button.** Searching, browsing, scanning and preparing a repair only read the drive you are recovering from. A change waits in the status bar until you open the review, which lists what will change, and press the red button, such as **Write partition table**. Red is used only for buttons that write to a drive.
- **The sectors it replaces are saved first.** A sector is the smallest piece a drive reads or writes. Before each write, Salvor copies the sectors it will replace into a backups folder on this computer, never on the drive it writes to. **Undo…** in Activity puts them back, after checking that nothing else has written there since. Undo writes to the drive too, so it asks first and has its own red button.
- **Recovered files can't be saved to the drive they come from.** Saving there could overwrite the files you want back. Salvor also refuses a folder in the computer's memory (such as `/tmp` on many Linux systems), and keeps its own log and settings off the drives you are recovering.
- **Read-only mode** (Settings → Safety → **Write nothing to any drive**) stops every write, Undo included. Salvor's engine refuses the write itself, so no button can get past it. You can still search, prepare changes and see exactly what would be written: the Write buttons become **Review the changes…**. The status bar shows **Read-only mode on**; clicking it opens the setting.

## Admin access

Reading a drive needs administrator rights. Salvor's window always runs as you; only its engine, the separate program that reads drives, gets admin rights, and only when you ask.

- Press **Allow Salvor to read drives**, in the panel on the left, in the guide or in the status bar.
- On Linux, polkit asks for your password (through `pkexec`). A copy installed from a package shows its own message: "Salvor needs admin access to read your drives. It changes a drive only when you press Write." Without polkit, start Salvor as root or open an image file.
- On Windows, Windows' own permission prompt asks whether to allow it.
- Disk image files need no admin access.
- Allowing access restarts the engine, so it can't be done while a job is running.

## Pages in this guide

- [Guided recovery](guided-recovery.md)
- [Overview](overview.md)
- [Partitions](partitions.md)
- [Files](files.md)
- [Deep scan](deep-scan.md)
- [Repair](repair.md)
- [Create image](create-image.md)
- [Disk tools](disk-tools.md)
- [Fix a video file](fix-a-video.md)
- [Settings](settings.md)
