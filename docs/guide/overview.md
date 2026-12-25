# Overview

The Overview tab is the first thing you see when you open a drive or a disk image. It warns you about anything that could get in the way of recovery, and shows the drive's facts and the partitions its table lists. Nothing on this tab writes to the drive.

## At the top of every tab

Above the tabs, Salvor shows the drive's name, its size, how it's connected, its sector size and its path. A **sector** is the smallest piece a drive reads or writes, usually 512 or 4096 bytes.

Beside them is a line such as "Partition table **MBR (Intel)**, detected":

- **detected** means TestDisk found the table.
- **guessed** means TestDisk found no table and assumed a type. Hover over the line for a note. Partition search works either way.
- **your choice** means you chose the type yourself (see below).

If you've changed how the drive is read on the [Disk tools](disk-tools.md) tab, the line also says "read as set in Disk tools".

Under that is the partition map: a bar drawn to scale, one block for each partition. Click a block to choose that partition. The other tabs use the same choice, so a partition picked here is already picked on Files, Deep scan and Repair.

If Salvor can't read the drive at all, you see "Salvor couldn't read this drive" with the reason and a **Try again** button.

## Warnings

Warnings come first, each with what to do about it. The ones you may see:

- **Your computer is running from this drive.** The operating system keeps writing to it, which can overwrite what you want back. Image it first ([Create image](create-image.md)), or start Salvor from a USB stick or a live USB.
- **The drive reports exactly 137 GB.** That is an old size limit (28-bit LBA). If the drive is bigger, the computer or the adapter is cutting it short: connect it another way before recovering.
- **Part of the drive is hidden (HPA/DCO).** The drive reports less space than it has. Files in the hidden area can't be reached until the drive's Host Protected Area or Device Configuration Overlay is removed.
- **A partition is encrypted with BitLocker.** Its contents can only be read once it's unlocked. Unlock it in Windows, then open the unlocked drive letter in Salvor.
- **The drive is write-protected.** Salvor can read and recover from it, but can't repair it. On an SD card, check the lock switch on its side.
- **This SSD erases deleted data (TRIM).** Deleted files are usually erased within minutes, so a deep scan may find little. Lost partitions and files that still exist aren't affected.

An EnCase image (E01) gets a note rather than a warning: **Salvor only reads this EnCase image (E01).** An E01 file is a sealed copy of a drive, made by forensic tools: Salvor reads it but never changes it. You can still look for lost partitions, copy files out and run a deep scan. To repair what's in it, press **Make a plain copy…**: it opens [Create image](create-image.md), which copies it to a plain image file (.img). Then open that copy. The Geometry row says it's assumed, since an E01 doesn't record one: TestDisk reads it with one head per cylinder.

With no warnings, the tab says "Nothing unusual about this drive."

## Drive

The **Drive** section (marked "TestDisk · /list") lists:

- **Model**, **Serial number** and **Firmware**.
- **Size**, in a rounded figure and in exact bytes.
- **Sectors**: how many there are, times the sector size.
- **Connection**: USB, SATA and so on, and "removable" where it is.
- **Geometry**: cylinders (C), heads (H) and sectors per track (S). This is an old way of numbering a drive's sectors that some partition tables still use.
- **Partition table**: its type, and where that came from.
- **Hidden sectors**: HPA, DCO, or "None found".
- **TRIM**: Yes, No or Unknown.
- **Path**: the drive's name on this computer, such as `/dev/sdb` on Linux.

A disk image has no hardware to describe, so for an image only Size, Sectors, Geometry, Partition table and Path appear.

## The partition table type

A **partition** is a section of a drive with its own filesystem; on Windows each one usually gets a drive letter. The **partition table** is the list near the start of the drive that says where each partition starts and ends. There are several kinds, and Salvor reads the drive by the kind it has.

TestDisk works out the type by itself. Change it only if TestDisk got it wrong, or for a drive from a machine whose table it can't find. Press **Change…** beside the partition table line to open **Partition table type**. It lists TestDisk's types, with TestDisk's names in small type where they differ:

- **MBR** (TestDisk's Intel): the usual table on PCs, and on most USB drives and memory cards up to 2 TB.
- **GPT** (EFI GPT): newer PCs and Macs, and every drive over 2 TB.
- **Humax**: drives from Humax TV recorders. TestDisk never finds this one by itself.
- **Apple partition map** (Mac): Macs from before 2006.
- **None**: no table; the whole drive is one filesystem, as on some memory cards and floppy disks.
- **Sun**: drives from Sun Solaris machines.
- **Xbox** (XBox): the first Xbox's drive.

The type TestDisk found is tagged **found**. Pick a type and press the button under the list, such as **Read it as GPT**. If you chose a type before, **Go back to what TestDisk found** (or **Go back to TestDisk's guess**) undoes your choice.

As TestDisk does, Salvor warns: "Don't choose None for a drive with just one partition". One partition still sits in a partition table.

Choosing a type writes nothing to the drive. It only changes how Salvor reads it. Salvor reads the drive again straight away, remembers the choice for this drive, and every tab uses it.

## Partitions in the table

This list shows what the drive's table says now. Its columns are **#**, **Filesystem**, **Label**, **Start sector**, **End sector**, **Size** and **Status**. The status is TestDisk's: Primary; Primary, bootable; Logical; Extended; Extended (nested); or Deleted.

Hover over a row for TestDisk's details about that partition. Click a row to choose the partition, as you would on the map.

If the table lists no partitions, the tab says so. Partitions the table has lost don't appear here: the [Partitions](partitions.md) tab searches for them.

## Copy drive report

**Copy drive report** copies the same facts and partition list that `testdisk /list` prints, ready to paste into a ticket or a forum post. Sizes and places are given in sectors. The report includes the serial number. A short "Drive report copied" message confirms it.
