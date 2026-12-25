# Create image

The Create image tab copies a drive, or one partition, byte for byte into an image file. You then recover from the copy, so a failing drive is read only once (TestDisk's **Image Creation**).

## Why make an image first

An image is an exact copy of every sector of a drive, saved as one file. Salvor opens it in the drive's place, and you can use Files, Deep scan and Partitions on it just as on the drive.

A failing drive can get worse each time it's read. It may be very slow, freeze the computer, or fail part-way through copies. A deep scan reads every sector, and you may want to run more than one. Copy the drive once, while it still reads, then put it away and work from the copy. If a drive clicks or grinds, turn it off: a data recovery lab has the best chance.

Making an image only reads the drive.

## Choose what to copy

Under **What to copy**:

- **Whole drive** copies everything on it, including space no partition uses. This is usually best: the Partitions tab can then search the copy for lost partitions too.
- A partition copies just that one. Each row shows its filesystem, label and size. You can also pick it on the map at the top.

The image takes the full size of what you copy, however much is on it. A 64 GB card makes an image of about 64 GB.

## Choose where it goes

Under **Where to save it**, Salvor offers a file in the folder recovered files are saved to (or your home folder), named after what you're copying and the date, ending in `.img`. A new image always gets a name no file has. Press **Choose file…** to pick another place or name.

Below it, Salvor shows the drive, how much is free there and how much the image needs. It won't start when the folder:

- is on the drive being copied;
- is held in the computer's memory rather than on a drive, or can't be written to;
- is on a drive formatted FAT32 and the image is over 4 GB. FAT32 can't hold a file that large: save it on a drive formatted NTFS, exFAT or ext4.

If there's less room than the image needs, Salvor warns you. If that drive fills up, it stops and keeps what's copied.

Press **Create the image**.

## While it copies

The tab shows the percentage, how much is copied, the **Speed**, the **Time left** and the number of **Read errors**. It keeps going while you look at other tabs and drives.

### Read errors

Some parts of a failing drive won't read. Salvor goes past them and leaves those parts blank in the image, so everything else stays in its place. TestDisk skips 10 MiB past a place that fails, then reads back towards it from the far side. Files that were over those parts may be damaged.

When it's done with errors, the tab says "The image is made, with parts the drive couldn't read" and how many reads failed.

## Stop and carry on

**Stop** keeps what's copied so far. The tab then says "Stopped at …" with how much is done, and **Carry on** finishes the image later, into the same file. This works even after Salvor has been closed: it remembers which file it began for which drive and which part of it.

Before it carries on, Salvor checks that the file starts as the drive does. If it doesn't, it says "That file isn't an image of …" and asks you to choose another file for a new image.

If the drive you're saving to fills up, the tab says "The drive you're saving to is full". Free some space on it and press **Carry on**. Or move the part-made file to a bigger drive, then press **Make a different image…**, **Choose file…** and pick the moved file. Salvor says a part-made file is already there, and the button reads **Carry on**.

Salvor never writes over a file. A file that's already the full size has nothing left to add, so choose another name for a new image.

## Recover from the image

When the image is made, press **Open the image**. It opens in the drive's place, and you recover from it as you would from the drive. **Show in folder** shows the file, and **Make a different image…** starts another.

To open an image later, use **Open image…** in the list of drives on the left. It takes image files such as `.img`, `.dd`, `.raw`, `.bin`, `.iso`, `.dsk` and `.001`. On Linux it also takes EnCase images (`.E01`), the kind forensic tools make: choose the `.E01` file, and Salvor finds the `.E02`, `.E03` and so on beside it. Salvor only reads an EnCase image; to repair what's in one, copy it to a plain image here first. Windows copies of Salvor can't open EnCase images yet.

Recovering from an image doesn't need administrator rights, as Salvor isn't reading a drive. Then:

- use [Files](files.md) to browse and copy files, if the filesystem still reads;
- use [Deep scan](deep-scan.md) to find files by what's inside them;
- use [Partitions](partitions.md) to look for lost partitions, if you imaged the whole drive.

The [guided recovery](guided-recovery.md) also offers Create image when you say the drive is failing.
