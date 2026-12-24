# Files

The Files tab lets you look through a partition's folders the way its filesystem sees them, find deleted files it still remembers, and copy what you need to another drive. It only reads the drive (TestDisk's **List** and **Undelete**).

A partition is a section of a drive with its own filesystem: the system that keeps track of folders, file names and where each file lies. Most memory cards and USB sticks have one partition. Nothing in this tab writes to the drive you are recovering from, and copies always go to a different drive.

## Choose a partition

Under **Which partition**, click the one you want, or pick it on the map at the top. The list can also hold a partition that isn't in the drive's table yet: one the [Partitions](partitions.md) tab found ("found by a search, not in the table yet"), so you can check its files before anything is written, or one opened at a sector on [Disk tools](disk-tools.md). **Other partition** takes you back to the list.

## What it can browse

Salvor browses FAT12, FAT16, FAT32, exFAT, NTFS, ext2, ext3 and ext4. For any other filesystem, or a partition that was formatted, use [Deep scan](deep-scan.md), which finds files by what's inside them. On Windows, the current build browses FAT and exFAT only, and says "This copy of Salvor can't read this filesystem" for the rest.

When a partition can't be read, Salvor says why and offers a way on, such as **Treat as…**, **Go to Deep scan** or **Allow Salvor to read drives** (reading a drive needs your permission).

## Treat as…

A partition's boot sector (its first sector, which says which filesystem it has) can be damaged or name the wrong one. If you know what the partition had, click **Treat as…** beside "Read as …" and choose it; each choice says where it's usually found. **As found** goes back to what the boot sector says.

This is TestDisk's **Type**. Nothing is written to the drive: the choice lasts until you choose again or pick another partition.

## Browsing

Folders come first, then files, with their size and **Modified** date. Double-click a folder to open it. **Up**, or the folder names along the top, take you back.

Click a column heading to sort: **Name** A to Z, **Size** biggest first, **Modified** newest first. To find a name in a long folder, type part of it in **Find a name here** and press Enter, or use **Previous** and **Next**.

## Deleted files

### FAT, exFAT and ext

Tick **Show deleted files**. Deleted entries the filesystem still remembers appear in grey with a **deleted** tag, and copy like any other file.

FAT forgets the first letter of a deleted file's name, so it shows as `_`. The copy keeps the `_`: rename it afterwards. A deleted file's space may since have been used by another file. If a copy won't open, Deep scan may find the file whole.

### NTFS

NTFS takes a deleted file out of its folder, so it doesn't show in the list. Under **Deleted files**, press **Find deleted files**. Salvor reads the partition's file records (the MFT, or Master File Table) for files that were deleted but whose data hasn't been used again. This is TestDisk's NTFS Undelete.

The files found show with the folder each was in. To narrow them, type in **Only names with…** (part of a name, or a pattern such as `*.docx`), or choose a size: **Any size**, **10 KB+**, **1 MB+** or **100 MB+**. **Back to the folders** returns to browsing; **Show the … found** opens the list again.

NTFS can also keep extra streams of data in a file (Alternate Data Streams), such as where a download came from. **Show data streams** lists them. In Expert mode, **System files** (tagged Expert) lists NTFS's own system files too.

## Ticking files

Tick the box beside each file or folder you want. A folder is copied with everything in it. Ticks stay when you move to another folder, and the line under the list counts them.

- The box in the heading row ticks everything shown.
- To tick by name, type in the box marked `Tick by name, e.g. *.jpg` and press **Tick** or **Untick**. `*` stands for any characters and `?` for one, and the whole name must match. Without them, any name containing the text matches. Capitals don't matter. It works on the folder shown.
- **Clear** unticks everything.

## Copying out

Press **Copy … to…**. Salvor asks where:

1. Press **Choose folder…** and pick a folder on a different drive. Salvor shows how much room there is.
2. If a ticked item is inside a folder, **Keep the folders they're in** is offered (on to start with). On, a photo from `DCIM/100CANON` goes into a `DCIM/100CANON` folder inside the one you chose, as on the drive. Off, every file goes straight into the folder you chose. A deleted NTFS file keeps only the name of the folder it was in.
3. Press the **Copy …** button.

Salvor refuses a folder on the drive you are recovering from, one held in the computer's memory rather than on a drive, one that can't be written to, and one without room. A file whose name is taken there gets a number, such as "Holiday (2).jpg": nothing is written over.

Tick **Save here every time, without asking** to skip the question next time. The tab then says where copies go, with **Change** beside it. You can also change this in [Settings](settings.md).

**Stop** ends a copy early. Afterwards, **Open the folder** shows the files. If everything copied, the ticks clear. If not, they stay so you can try again, and Salvor names the first problem, such as "the drive couldn't read all of it (the rest is blank)".

## Keys

The list takes TestDisk's keys: Space ticks, A ticks all, Enter opens a folder, Backspace goes up, `/` jumps to Find, N finds again, C copies the file you're on and Shift+C copies everything ticked.

## A list of every file

**Save file list…** saves every file and folder on the partition, with its size and date, in a CSV file a spreadsheet opens. **Stop** keeps what was listed so far, and **Open it** opens the file when it's saved.
