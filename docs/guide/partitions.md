# Partitions

The Partitions tab (TestDisk's Analyse) finds partitions the drive's table has lost, lets you choose which to keep, and writes the table back. Searching and choosing only read the drive; nothing is written until you press the red **Write partition table** button in the review.

A **partition table** is the list near the start of a drive that says where each partition starts and ends. When it's damaged or wiped, the partitions vanish, but their files are usually still there.

## The table on the drive

When you open the tab, TestDisk reads the table and checks its structure. The list under **Lost partitions** shows what the table holds now. If the structure is wrong, you see "These partitions can't all be in one table". **TestDisk's own view** shows what TestDisk read (already open in Expert mode).

## Quick Search and Deeper Search

Press **Quick Search** (TestDisk's Quick Search). It looks across the drive for the start of every filesystem TestDisk knows. Afterwards the button becomes **Deeper Search** (TestDisk's Deeper Search): slower, it looks in more places and inside the partitions it finds. After that, **Search deeper again** looks in still more places across the drive, and is slow.

A search runs in Activity, so you can look at other drives meanwhile. While it runs, the tab shows its progress and a **Found so far** list, with three buttons:

- **Stop** keeps what's been found so far. Before it stops, TestDisk still looks where the table points.
- **Skip ahead** (key F) moves on to the next place a partition is likely to start.
- **Jump 5% ahead** (key +) passes over 5% of the drive.

Skip and Jump leave the places between unsearched.

If nothing is found, try Deeper Search, or [Deep scan](deep-scan.md), which finds files without partitions. If the drive won't read where TestDisk looked, copy it with [Create image](create-image.md) and search the copy. A search may also warn that **Some partitions end past the end of this drive**, or that **The partitions found suggest another drive layout** (the drive's geometry, an old way of numbering its sectors, can be set on [Disk tools](disk-tools.md)).

## The list

Each row has a status, **#** ("new" when the table doesn't have it), **Filesystem**, **Label**, **Start sector**, **End sector**, **Size**, **Found by** and **Files**. Found partitions have a dashed outline on the map. **Found by** says where each came from: Current table, Quick Search, Deeper Search, Backup boot sector, Saved list or Added by hand. "Overlaps …" warns that it clashes with another partition.

## Keep or Leave out

The status box on each row says what writing the table does with that partition, with TestDisk's name and key beside it:

- **Keep** (Primary · P): a normal partition.
- **Keep, starts the computer** (Bootable · \*).
- **Keep, inside the extended part** (Logical · L).
- **Keep, holds the logical ones** (Extended · E).
- **Leave out** (Deleted · D): not written into the table. Its files stay where they are.

On an MBR drive (the older kind of partition table), logical partitions sit inside one extended partition. A GPT drive (the newer kind, needed on drives over 2 TB) has just Keep and Leave out. Each row offers only what TestDisk allows for it. Found partitions start with TestDisk's suggestion; partitions already in the table keep the status the drive gives them.

To decide, press **Browse** on the row. It opens the [Files](files.md) tab on the partition as the search found it, before anything is written. If your files are there, keep it; if it's empty or the names are garbled, choose Leave out. Copying files off to another drive writes nothing to this one, so it's the safest first step. Browse works for FAT, exFAT, NTFS and ext2/3/4.

TestDisk's keys work on the list: ← → + − or Space step the status, Alt+↓ opens the status menu, T changes the type, P browses, A adds, B saves the list, L loads one, and Enter opens the review.

## Change type and add a partition

**Change type…** (TestDisk's T) sets the **type**: the label the table gives a partition, which tells the system what to expect on it. It changes nothing on the partition itself. Choose a row, pick from TestDisk's list (filter by name, code or GUID) or, on MBR and GPT, type a code, then press **Use this type**. Not available for Humax or None tables.

**Add partition…** (TestDisk's A) is for when you know where a partition was but no search finds it. Give its **First sector** and **Last sector**; on MBR and Sun drives you can use **Cylinder, head, sector** instead. Choose a type where the table uses them, then press **Add partition**. TestDisk looks at what's there and names it.

## Save and load a list

**Save this list…** saves the list as TestDisk's backup.log (TestDisk's Backup), to load later here or in TestDisk. **Load a saved list…** (TestDisk's Load backup) shows each list saved in a file, oldest first; **Add these partitions** adds one, without doubling any already there. backup.log keeps no GPT types, so choose them with Change type… before writing.

## Search options

**Search options**, beside the search button, applies to this drive from its next search. Every drive starts from Settings → Partition search ([Settings](settings.md)).

- **Align partitions** (TestDisk's Align, on by default) lines partitions up the way partitioning tools make them. Turn it off for partitions made by old or unusual tools.
- **Copy the sectors it checks into the log** (TestDisk's Dump, Expert mode only) puts each boot sector and superblock the search checks into Salvor's log in hex, for someone helping you.
- **Run Quick Search instead**, after a Deeper Search.
- **Write this table again…**, when nothing has changed, writes the same table back.
- **Read the table on the drive again** (or **Forget the search and start again**, or **Discard the changes here and start again**) starts afresh.

## Review and write

Changes wait, for each drive, while you look at others; the status bar says "Not written". Salvor writes MBR and GPT tables; for other kinds the tab says "TestDisk doesn't write this kind of table".

The red **Write partition table…** button opens **Write this partition table?**. It says that only the partition table changes and nothing inside your partitions is touched, and lists each change in words. TestDisk's own view and **The bytes that change** are a click away (already open in Expert mode). On an MBR drive with logical partitions, **Extended partition** can be **As small as it can be** or **As large as it can be** (TestDisk's Extd Part).

Press the red **Write partition table** button to write. Salvor first saves the sectors it replaces, in the folder the review names. A real drive (not an image file) needs admin access: the review offers **Allow Salvor to read drives**. If something is using the drive, or it changed since the search, nothing is written and the review says what to do. With read-only mode on (Settings → Safety), or an EnCase image (E01) open, the button is **Review the changes…** and nothing can be written; for an E01 the finished search and the review both offer **Make a plain copy…**, which opens [Create image](create-image.md) to copy the whole image to a plain file you can write to; open the copy and search it again. An E01 also gets no warning about the drive's layout (geometry), since it records none and nothing is written to it.

## After writing

**The partition table is written** names the partitions that are back, with **Browse** and **Undo this write…**. If the system still shows the old partitions, unplug and replug the drive, or restart, before opening them in other programs. A partition found through its backup boot sector needs that boot sector rebuilt: **Open Repair** takes you to [Repair](repair.md).

**Undo this write…** (or **Undo…** in Activity) asks first; the red **Undo the write** then puts back the sectors the write replaced, after checking nothing else has written there since. The partitions it brought back leave the table again; their files aren't touched. Undo works even after Salvor restarts.
