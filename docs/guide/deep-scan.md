# Deep scan

A deep scan finds files by what's inside them, even after a format or when the filesystem is damaged. It uses PhotoRec, and it only reads the drive.

## What a deep scan does

A filesystem keeps a list of file names and where each file lies. When that list is lost, a deep scan reads the drive sector by sector (a sector is the smallest piece a drive stores, usually 512 bytes) and spots each file's start from its contents, such as the first bytes of a JPEG photo. Experts call this file carving.

Files come back without their names or folders: each is named after the sector it started at. A scan can take hours, and keeps running while you look at other drives or tabs.

## What to scan

Under **What to scan**, choose a partition, or **Whole drive** to read every sector of the drive, including any space outside the partitions. For a FAT, exFAT, NTFS or ext2/3/4 partition, also choose how much of it to read under **Space** (PhotoRec calls these Free and Whole):

- **Free space only**: only the space the filesystem marks as unused, which is where deleted files are. It's faster. Files that were never deleted are left out, because you can still copy them the usual way.
- **Whole partition**: every sector, used or not. For a partition that was formatted or whose filesystem is damaged.

Salvor sets **Filesystem** from the partition for you: **ext2 / ext3 / ext4** for a Linux partition of that kind, **Any other** for the rest (PhotoRec's ext2/ext3 mode).

### The free space is blank

When you pick a FAT, exFAT, NTFS or ext partition, Salvor reads 64 small samples of its free space. If every one is empty, it warns "The free space here is blank". The drive may have erased its deleted files, as SSDs and memory cards often do (TRIM), so a free-space scan will most likely find nothing. Look for other copies first: backups, cloud storage, phones or email. The whole partition can still hold files that weren't deleted.

## File types

Under **File types**, PhotoRec's formats are grouped in plain categories, such as Photos & camera RAW, Video and Documents & e-books. Tick a whole category, open it to tick single types, or find one with **Find a type, e.g. “mkv” or “canon”**. **All**, **None** and **PhotoRec's usual** are quick choices. **Keep this as your usual** saves your choice for every new scan. **Read photorec.cfg…** and **Save as photorec.cfg…** swap choices with PhotoRec's own settings file.

### Your own signatures

For a file type PhotoRec doesn't know, press **Add…** under **Your own signatures**. Write one per line, as in PhotoRec's `photorec.sig`: the extension, where the signature starts in the file (in bytes, usually 0), then the signature's bytes, as text in quotes or hex, such as `sav 0 "SAVEGAME" 0x0001`. Lines with mistakes are marked and must be fixed before a scan starts.

## Checks

- **Check files** (PhotoRec's **Paranoid**): each file is checked as it's found, and clearly broken ones are left out.
- **Check, and try joining pieces (slow)** (**brute force**): also tries to put fragmented files, mostly photos, back together a block at a time. Much slower.
- **Don't check**: every file is kept, broken or not.

**Keep partly recovered files** (PhotoRec's Keep corrupted files) keeps files that fail the checks too. Their names start with the letter b, such as `b0123456.jpg`, so you can tell them apart.

### Expert choices

In Expert mode (Settings, or the switch in the status bar), **Use less memory** (**Low memory**) joins the checks, and an **Expert** section appears. Left as they are, PhotoRec decides.

- **Scan only part of the drive**: with **Whole drive** chosen, give a first and last sector.
- **Block size**: PhotoRec looks for files only at the start of a block. Give the size, such as 4096, when its own guess went wrong.
- **Try to unformat FAT first** (FAT partitions): looks for the folders of a quick-formatted partition first, to bring files back whole and in their folders.
- **ext2/3/4**: **Every block group**, **One block group** or **An inode's group**, to scan just where a file lived.
- **Keep what no file claimed** (needs **Save every file**): saves the data no file took as `image_remaining.dd`.

## What happens to the files

- **List them, then choose** (the default): Salvor lists what it finds, and nothing is copied off the drive until you choose. While it searches it keeps the list on another drive with at least 1 GB free (**Choose a place…** if its usual place won't do).
- **Save every file**: PhotoRec's way. Every file goes into a folder you choose first, under **Save recovered files to**, in `recup_dir.1`, `recup_dir.2` and so on, 500 files to a folder.

Either way, the folder can't be on the drive being scanned. Press **Start deep scan**.

## While it runs

The passes show in order: **Block size** (PhotoRec learns the block size and saves nothing), **Main pass**, then **Brute force**, **Partly recovered** and **Files in pieces** if you chose them. Below are the percentage, **Elapsed**, **Time left**, **Files found** and a count of each type.

The **Sector map** splits the partition or drive into squares, each coloured by the kind of file found most there: **Photos**, **Video**, **Documents** or **Other kinds**. Point at a square to see what it held.

With **List them, then choose**, the list fills in as it goes. You can save files already, though the scan slows down while they're read.

### Stop and carry on

**Stop scan** finishes the block PhotoRec is on and notes where it stopped. The files found so far are kept. **Carry on** goes on from there with the same settings, now or the next time you open the drive; **Forget it** drops the offer. If a **Save every file** folder filled up, **Carry on in another folder…** continues somewhere with more room.

## Choosing and saving found files

Each found file shows a thumbnail (for photos), its name, **What it is**, **Size** and **Date inside**: the date the file itself records, such as when a photo was taken. You can show one kind, such as **Photos**, use **Find by name**, or **Sort** the list.

- To choose a file, tick its box (or press Space).
- To rename it, double-click its name or press F2. The extension stays, and a renamed file is ticked for you.
- To look first, click it. **Show it** shows a picture beside the list, and **Open a copy** opens the file in its usual app. Both read it into Salvor's search folder, not your own folders.
- To save, press **Save … files…**, then **Choose folder…** and pick a folder on a different drive. **Save here every time, without asking** skips the question next time (see [Settings](settings.md)).

Nothing is written over: a taken name gets a number, such as "Holiday (2).jpg". Saved files show **Saved**, or **Saved, with gaps** where the drive couldn't read part of one (that part is blank). The list is kept: next time, "This drive was searched on …" offers **Show the files**.

## Files rebuilt from pieces

A file deleted from a busy drive, or from a card that was filled again, is often in pieces, and other tools get back only the first. Under **Files in pieces**, tick **Rebuild videos, photos, documents and sound found in pieces** (it needs **List them, then choose**). After PhotoRec finishes, Salvor reads the same space again and joins pieces of the types you chose. The search takes about twice as long.

A join is **proven** when the file's own checksums (numbers stored in it to check its contents) show the pieces belong together. That is so for MKV and WebM videos that carry checksums; Word, Excel, PowerPoint, OpenDocument and other ZIP-based documents; PNG pictures; Ogg and FLAC sound; the packed parts of PDFs; gzip files with XML inside; 7z archives packed the usual way (LZMA or LZMA2, not encrypted); and RAR archives, including the parts of one split into several files.

A RAR archive is checked file by file, and one that can't be followed to its end is cut short before the first file that's missing or doesn't match its checksum, so it still opens with the files before it. A few files have nothing to check them against, such as one locked with a password, or the end of a file split over several parts of an archive. They're kept as they were found, and the list says how many each archive has. For an archive in doubt, its details say what to do next.

Other joins are **likely**, resting on the file's structure:

- JPEG photos: the next piece is the one whose rows meet the picture above most smoothly;
- other parts of PDFs: the part across the break reads as a PDF should;
- MP4, MOV and AVI videos: frames placed where the video's own index says, so a frame across a join may glitch;
- MP3s: frames that follow on, checked against the file's own checksum once whole;
- TV and camcorder recordings (TS, M2TS): packet counts and times that carry on;
- SQLite databases: pages that fit, so check each in its app;
- MKV videos without checksums: structure and timing.

Parts that can't be found are left blank, so the rest still opens or plays. In the list, each rebuilt file says how it was made, such as "Rebuilt from 12 pieces", in amber when it may not be right or isn't all there.

**Add working videos…** takes MKV or WebM videos from the same app or camera, which can lend their header to a video whose own is gone. For a video that still won't play, see [Fix a video file](fix-a-video.md).

## Checking recovered files

After a **Save every file** scan, **Check the recovered files…** opens Identify files (fidentify) on the folder, to tell what each file really is. See [Disk tools](disk-tools.md).
