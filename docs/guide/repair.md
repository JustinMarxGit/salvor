# Repair

The Repair tab (TestDisk's Advanced) checks a partition's boot sector against its backup and puts right what TestDisk can. Every repair is prepared and shown to you first; nothing is written until you press the red Write button in the review.

A **boot sector** is the first sector of a partition: the record the system reads first to open it, which says how the rest is laid out. Many filesystems keep a backup copy of it. When it's damaged the partition won't open, but its files are usually still there.

## Choose a partition

Under **Which partition**, each partition in the drive's table has a button with its name, filesystem, label and size; you can also pick one on the map. **Another partition** takes you back to the list. A partition a search found has to be written to the table first, on the [Partitions](partitions.md) tab. One opened at a sector on [Disk tools](disk-tools.md) can be repaired straight away.

## The boot sector check

Choosing a partition makes TestDisk read it. The **Boot sector** panel (TestDisk's Boot; for HFS, **Volume header**, TestDisk's Superblock) shows each copy as **Good**, **Damaged** or **None kept**, and one plain sentence says what that means:

- Both copies good and the same: nothing needs repairing. If the partition still won't open, the damage is further in; see what the [Files](files.md) tab can read.
- Both good but different: often harmless, but one may be out of date.
- Boot sector good, backup damaged: the partition opens; copying the boot sector over the backup gives it a good spare.
- Boot sector damaged, backup good: putting the backup back is the usual fix.
- Both damaged, or no backup: TestDisk can rebuild the boot sector from what the partition still holds.

When there's a usual fix, it gets its own button, such as **Restore the boot sector from its backup…**. Like every repair button here, it prepares the repair and writes nothing.

Further down, **TestDisk's own view** shows its boot sector screen (already open in Expert mode), and **The sectors, byte by byte** (TestDisk's Dump) shows both copies in hex, with rows where they differ in bold.

If the damaged boot sector was the one that said which filesystem this is, you see "TestDisk can't tell which filesystem this is", and TestDisk offers less until it knows. **Treat it as FAT32** (or NTFS, or exFAT), or **Treat as…**, tells it (TestDisk's Type). Choosing writes nothing; **Read it as it is** undoes it. If TestDisk has no boot sector repair for the filesystem at all, the tab says so and offers **Treat as…** and **Go to Deep scan**.

## Repairs TestDisk offers

TestDisk offers only the repairs that suit the partition's filesystem and state, with the usual fix tagged **Suggested**. On a healthy partition they stay behind a closed **Repairs TestDisk offers** heading, so nothing is repaired by mistake.

- **Restore the boot sector from its backup** (Backup BS): FAT32, NTFS, exFAT and HFS.
- **Copy the boot sector over its backup** (Org. BS): makes the backup a good spare again. Same filesystems.
- **Rebuild the boot sector** (Rebuild BS): TestDisk works out a new boot sector from what the partition holds, such as where its tables are and its cluster size. FAT and NTFS.
- **Repair the FAT** (Repair FAT): the FAT (file allocation table) maps which parts of the partition each file uses. This makes its two copies agree and clears entries that lead nowhere. TestDisk calls it dangerous: copy what you can off first.
- **Repair the MFT** (Repair MFT): the MFT lists every file on NTFS, and NTFS keeps a mirror of its first records. TestDisk copies whichever it can read the files with over the other. When it can read them with both, or with neither, it can't tell which copy is right and changes nothing. In Expert mode you can then choose: **Keep the MFT…** or **Keep the mirror…** prepares that copy and shows the files as they'd read with it, before anything is written.
- **Clear the root folder** (Init Root, Expert mode only, FAT12 and FAT16): empties a root folder full of broken entries so the partition opens again. What was in it is no longer listed.

Press **Prepare…** on one. Only one repair can wait on a drive at a time: write it or discard it before preparing another.

## The prepared repair

Preparing runs as a job you can **Stop**. TestDisk makes the change on a copy of the sectors it touches, not on the drive. The card headed **Prepared: …** then says "Nothing has been written yet." and shows how TestDisk would read the boot sector and its backup **Once written:**, the partition's root folder as Salvor reads it with the repair, **What TestDisk asked** on the way and what Salvor answered, and **TestDisk's messages**. If TestDisk changed nothing, a note says why instead, such as "Nothing needed changing".

**Discard this repair** forgets it. **Review and write…** opens the review.

## Review and write

**Write this repair?** says in plain words what changes, for example "Only the boot sector of sdb1 changes: its backup is copied over it. The files on the partition aren't touched." TestDisk's own view and **The bytes that change** are a click away (already open in Expert mode), with the folder where the backup goes.

Press the red **Write the repair** button to write. Salvor saves the sectors it replaces first. A real drive needs admin access. With read-only mode on, or an EnCase image (E01) open, the card's button is **Review the changes…** and nothing can be written. An E01 also gets a note at the top of the tab with **Make a plain copy…**, which opens [Create image](create-image.md): repair the copy instead.

**The repair is written** then offers **Undo this write…** (also in Activity). Undo asks first, checks nothing else has written there since, and puts the old sectors back, even after Salvor restarts.

## Backup superblocks (ext2, ext3, ext4)

ext filesystems keep copies of their **superblock**, the record of how the filesystem is laid out. **Find the copies** (TestDisk's Superblock) only reads. It says whether the main superblock is good and lists each copy.

**Repair it from a backup with fsck** (open when the main one is damaged) gives two commands to copy: a check with `-n` that changes nothing, then a repair from the first backup with `-p`. Run them on Linux as an administrator, with the partition unmounted; for an image file the note says how to attach it first. fsck writes to the partition outside Salvor, with no review, backup or Undo: make an image first ([Create image](create-image.md)) if what's on it matters.

## The whole drive

Under **The whole drive**, both actions are for MBR tables only:

- **Replace the start-up code** (MBR Code): puts TestDisk's standard start-up code in the drive's first sector, keeping the partition table. For a drive that no longer starts the computer, once its partitions are back.
- **Delete the partition table** (Delete, Expert mode only): empties the table, so every partition disappears from the drive's map; their files stay where they are. For a table so damaged that Partitions should start from nothing. To keep a record first, save each partition's header on Disk tools.

Both are prepared and reviewed like any repair, with Undo. The red button reads **Write start-up code** or **Delete the partition table**.

## Expert settings for Rebuild

In Expert mode ([Settings](settings.md)), a prepared rebuild shows **Settings TestDisk used**: the numbers it built the boot sector from (for FAT, where the FATs start, how many there are, the cluster size and the root folder's place; for NTFS, the cluster size, where the MFT and its mirror start, and an MFT record's size). Each is in a box with TestDisk's own words beside it.

Change one only if you know it's wrong, then press **Rebuild with these settings**; **Review and write…** waits until you do. **Put them back** undoes your typing, and **Use TestDisk's own settings** rebuilds with what TestDisk works out.

**Where TestDisk saw a FAT start** lists the places its checks pointed to. When TestDisk can't find a FAT32 root folder, **Make a new root folder from the … folders TestDisk found** puts one in free space, where it can overwrite deleted files, so recover those first. The folders come back as DIR00001, DIR00002 and so on. If a rebuild built nothing, its settings stay under **Settings TestDisk tried**.
