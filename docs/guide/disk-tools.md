# Disk tools

The Disk tools tab, at the right-hand end of the tab row, holds tools for looking at a drive closely: what files really are, single sectors as bytes, a record of how each partition starts, and how Salvor reads the drive. Everything here only reads; nothing on the drive changes.

## Identify files

**Identify files…** (PhotoRec's fidentify) tells what each file really is from what's inside it, the way PhotoRec recognises files: for files with the wrong extension or none, and to see whether recovered files are whole. It only reads, and works on any files on this computer, not just this drive.

In the **Identify files** window, press **Choose files…** or **Choose a folder…**, then **Identify** (it becomes **Stop** while it runs). Three options come first:

- **Check each file is whole** (fidentify's `--check`) reads each one to its end, as PhotoRec does. Slower.
- **Show the date inside each file** (`--time`): when it was taken, made or last saved, as the file itself says.
- **Only these types** limits it to the extensions you type, such as `jpg mov pdf`.

The results list each **File** and **What it is**, with **Whole?** and **Date inside** when you asked for them; a broken file says "Broken: its end is missing". Filter with **All**, **Not recognised** or **Problems**, copy the list with **Copy as text**, and double-click a file to open its folder. Your own signatures from [Deep scan](deep-scan.md) count too.

## Fix a video file

**Fix a video file…** is here too, for an MKV, WebM, MP4 or MOV video that won't play, doesn't show how long it is, or can't be skipped through. Salvor saves a fixed copy. See [Fix a video](fix-a-video.md).

## Sector viewer

The sector viewer (TestDisk's Editor) shows one sector at a time as bytes. A **sector** is the smallest piece a drive reads or writes, usually 512 or 4096 bytes. The viewer shows the drive as it is: changes waiting to be written aren't in it.

Type a **Sector number** and press **Show** (or Enter). In Expert mode you can also give a **Cylinder**, **Head** and **Sector, from 1** and press **Show this place**.

The card says "Sector N of M", with the same place as cylinder, head and sector, and the sector size. Each row gives the offset in hex from the start of the sector, 16 bytes in hex, then the same bytes as text (a dot for anything that doesn't print).

- **Previous** and **Next** show the sectors either side. With the bytes chosen, Page Up and Page Down do the same, and Up, Down, Home and End move through a sector bigger than 512 bytes.
- **Add to the log** (TestDisk's Dump) puts the sector, in hex, into Salvor's log (Log, at the bottom of the window).

## Save each partition's header

**Save header.log…** (TestDisk's /saveheader) asks for a folder, then saves header.log there. For each partition in the drive's table it holds a line saying where the partition is, and its first 256 sectors (128 KiB). It's a record of how the drive starts before anything changes, or for someone helping you. Salvor won't save it in a folder on the drive you're recovering from. **Show in folder** opens the folder afterwards.

## How Salvor reads this drive

TestDisk works out a drive's **geometry** (its cylinders, heads and sectors per track, an old way of numbering sectors that some partition tables still count in) and its sector size. The section starts with what it uses now, such as "Read now: 980 cylinders · 255 heads · 63 sectors per track · 512-byte sectors (as TestDisk works it out)". After you change it, the line ends "(your choice)".

When TestDisk gets these wrong, partitions show in the wrong places. Only then, open **Change how it's read** (TestDisk's Geometry):

- **Cylinders**, **Heads** (1 to 255) and **Sectors per track**. Leave a box empty to keep TestDisk's value. With any change, TestDisk sizes the drive in whole cylinders, which can come to more than it holds; reads past its real end fail.
- **Sector size**: **As found**, or 256, 512, 1024, 1536, 2048, 4096 or 8192 bytes. A wrong sector size puts every partition and file in the wrong place, and Salvor warns you. Choose one only when you know the drive's real sector size, such as 4096 for some drives in USB cases.
- **Don't work out the geometry from the partition table** (TestDisk's /safe): the geometry comes from the system alone, for a table whose numbers are wrong.
- **Read past the system's cache** (TestDisk's /direct, Linux only): every read goes to the drive itself. Slower; for checking what the drive really returns.

**Read the drive this way** opens the drive again with these settings; nothing on it changes. Every tab, Deep scan included, then reads it this way, the line at the top of the page says "read as set in Disk tools", and Salvor remembers it for this drive. **Use TestDisk's settings again** goes back.

## Open a partition at a sector

This section appears in Expert mode, tagged **Expert** (TestDisk's addpart). It's for a partition no table or search shows, when you know the sector it starts at.

Type the **First sector**, and the **Size in sectors** if you know it, then press **Look there**. Salvor looks for a filesystem at that place and shows what it found, or "No filesystem Salvor recognises". **Browse files** opens it on the [Files](files.md) tab; **Open in Repair** opens it on the [Repair](repair.md) tab. If nothing says what it is, both can still open it once you tell them the filesystem with **Treat as…**. Nothing is added to the drive's table.

## Command-line tools

**Help → Command-line tools** explains the command lines of TestDisk, PhotoRec and fidentify, which Salvor includes for scripts and for people who know them. They take the original programs' options, without their text screens: with `/cmd` you give every step at once.

The window warns: "Changes made with these commands skip Salvor's safety steps". TestDisk's commands can write or delete a partition table, or repair a boot sector, with no preview, backup or Undo. To change a drive, use the [Partitions](partitions.md) and [Repair](repair.md) tabs.

**Start command** shows what starts them on your copy of Salvor (for an AppImage, the AppImage followed by `--engine`), with a **Copy** button. Follow it with `testdisk`, `photorec` or `fidentify` and their options. Reading a drive, not just an image file, needs admin rights: on Linux the examples that read one start with `sudo`; on Windows, open Command Prompt as administrator.

The **Examples**, each with its own **Copy** button:

- List each drive and its partitions: `testdisk /list`
- Look for lost partitions and write what's found to testdisk.log, changing nothing: `testdisk /log /cmd DRIVE analyze,search`
- Recover every kind of file PhotoRec knows into FOLDER, which must already exist: `photorec /log /d FOLDER/recup /cmd DRIVE fileopt,everything,enable,search`
- Check that the recovered files are whole: `fidentify --check FOLDER`

Put your own drive or image file in place of DRIVE (a drive is named like `/dev/sdb` on Linux or `\\.\PhysicalDrive1` on Windows), and a folder in place of FOLDER. Logs are written in the folder you run them from. **TestDisk's guide to scripted runs** opens TestDisk's documentation in your browser.
