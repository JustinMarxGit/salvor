# Changelog

Every notable change is listed here. Versions follow semantic versioning and are tagged `vX.Y.Z`;
tags ending in `-test.N` are test builds.

## Unreleased

## 0.1.0-test.7 (2026-12-28)

- **Licences.** Settings → About → Licences… shows the licence of Salvor and of everything
  that comes with it: Qt and the code inside it, and every library in the AppImage and the
  Windows builds, each with its version and where its source is. The AppImage left out some
  of these before (Qt's, ICU's, libntfs-3g's and e2fsprogs' among them), and the Windows
  builds nearly all.
- **Choose which copy of the MFT to keep** (Repair → Repair the MFT, NTFS). When TestDisk
  can read a partition's files with the MFT and with its mirror but the two differ, or
  with neither, it can't tell which is right. In Expert mode Salvor now offers both, as
  TestDisk does, and shows the files as they'd read with the one you pick before anything
  is written. Before, Expert mode said "Nothing needed changing" there, which was wrong.
- **RAR archives in pieces are put back together too** (Deep scan → Files in pieces), RAR 4
  and RAR 5, including the parts of an archive split into several files. Each file in a
  RAR archive has a checksum (CRC-32): where an archive breaks off, the piece that carries
  it on is the one with which the file across the break, unpacked, matches its checksum,
  so every join is proven. Every file is checked again before the archive is listed, and
  one that can't be followed to its end is cut short before the first file that's missing
  or doesn't match, with an ending added so it still opens. Files with nothing to check
  them against (locked with a password, or the end of a file split over several parts)
  are kept as they were found and counted. Parts of a split archive, which PhotoRec never
  keeps, are listed whole. Salvor unpacks RAR files through libarchive, which the AppImage
  and the Windows builds carry and the distro packages install. The AppImage's is 3.8.12,
  built from libarchive's own source: Ubuntu 22.04's, which the AppImage is built on,
  can't unpack some RAR 4 files.
- The details beside a rebuilt file said the wrong things for PNG pictures, sound files,
  recordings, gzip files, SQLite databases and 7z archives (a gzip file was "a piece of a
  video on its own"). Each now says how it was put together and what it covers.

- **EnCase images (E01) on Linux.** Open image… takes an `.E01` file, the kind forensic
  tools make, with its `.E02`, `.E03` and on beside it: search it for lost partitions,
  list and copy its files, run a deep scan, or copy it to a plain image. Salvor only reads
  an EnCase image, so repairs go into a plain copy. It reads them through libewf, which
  the AppImage carries and the distro packages install. Windows copies can't open them yet.
  TestDisk's XFS, UFS and ReFS headers had a licence libewf can't be combined with, so
  Salvor's copy of TestDisk has them rewritten from public descriptions of those
  filesystems.
- **Install another version.** Settings → Updates → Another version lists the releases
  on GitHub for your kind of copy, with what's new in each: install a test build without
  changing channel, or go back to one that worked better (Salvor asks first). **Install
  from a file…** uses a release you downloaded yourself, for a computer without internet.
  Every file is checked against its signature, which must name that version and that
  file, before it's used. Only the AppImage can go back: Windows copies always start the
  newest version they have, so they link to the older version's release page instead.
- **TestDisk's own log.** `testdisk.log` is kept beside Salvor's backups, with what
  TestDisk does on the Partitions, Repair, Create image and Disk tools tabs, in its own
  words. Settings → Logging opens it, and its Add to / Start new / No logs choice now
  covers both TestDisk's and PhotoRec's logs.
- **Deep scan defaults.** Settings → Deep scan → Checks keeps the checks every deep scan
  starts with (Check files, Check and rebuild fragments, or Don't check), Keep partly
  recovered files, and Use less memory (Expert).
- Settings scrolls to keep the control you tab to in view.
- **A user guide.** Help → User guide, or F1, opens a plain-English page for the tab
  you're on, the guided recovery, Fix a video file or Settings. Each page says what the
  tab is for, what every button does and what is safe to try, with TestDisk's and
  PhotoRec's names for people who know them. The same pages are in `docs/guide` on GitHub.
- **Ready for translations.** Settings → General → Language picks the language Salvor's
  window speaks: the system's, or one there's a translation for, and the change shows at
  once. There are no translations yet; how to add one is in `docs/translating.md`. Every
  message with a number now changes with it in each language's own way, as a language
  with three plural forms needs. Two messages that said "2 part(s)" (the guide's drive
  strip, for screen readers) and "3 signature(s)" (Deep scan's own signatures) now say
  "2 parts" and "3 signatures".
- **Fix a video file** (MKV, WebM, MP4 and MOV). For a video that won't play, doesn't show how long
  it is, or can't be skipped through: a recording cut short by a crash, a flat battery or
  a full card, a recording made in a browser, or a video Salvor recovered. Help → "Fix a
  video file…" (also in Deep scan → Files in pieces and in Disk tools, or search "fix
  video") picks the video and saves a fixed copy beside it, or in a folder you choose,
  never on the drive you're recovering from; the video itself isn't changed. The copy
  gets its length, an index so players can skip through it, and the sizes a browser's
  recording leaves out. A recording cut off part-way ends with its last whole frames;
  damaged parts are jumped over; a few damaged frames that still mostly play are kept and
  listed. When the start of the video is gone, a working video made by the same app or
  camera, with the same settings, can lend its own. Salvor says what it changed,
  including any parts it had to leave out, and offers to play the copy; a video with
  nothing wrong is left alone. No scan and no admin access needed. An MP4 or MOV video
  (what phones and most cameras record) that was cut short has lost its index, which is
  written when recording stops; Salvor asks for a working video made by the same phone,
  camera or app, with the same settings, and rebuilds the index from it, finding each
  frame of H.264 or HEVC video and AAC or PCM sound. Tracks it can't read, such as a
  timecode, a phone's metadata or sound of a kind it can't read, are left out and named,
  and a copy without its sound says so. A working video recorded another way is told
  apart, and Salvor asks for another; one recorded at another frame rate is timed from
  the video's own sound. A video whose index came first in the file, or was written as it
  recorded, is fixed from its own.
- **Rebuild's Expert settings.** In Expert mode, a rebuilt boot sector shows the numbers
  TestDisk built it from: for FAT, where the two FATs start, how many there are, the
  cluster size and the root folder's cluster; for NTFS, the cluster size, where the MFT
  and its mirror start, and an MFT record's size. Each is in a box with TestDisk's own
  term beside it, and "Rebuild with these settings" prepares the rebuild again with
  what you change (a value outside TestDisk's limits, or a FAT cluster size that isn't
  1, 2, 4… 128 sectors, is refused before it starts). Salvor also lists where TestDisk
  saw a FAT start. When TestDisk can't find a FAT32 root folder, it can make a new one
  from the folders it found; their names were in the lost root, so they come back as
  DIR00001, DIR00002 and so on. A rebuild TestDisk couldn't make now says what TestDisk
  said (such as "Can't get cluster size") instead of "Nothing needed changing", and keeps
  the settings to try others.
- **Command-line tools.** TestDisk's, PhotoRec's and fidentify's own command lines are
  built into the engine, for scripts and for people who know them: `salvor-engine
  testdisk /list`, `testdisk /cmd …`, `photorec /d … /cmd …`, `fidentify …`. They work as
  the original programs do without their text screens. Help → Command-line tools shows
  the command that starts them on your copy (an AppImage takes `--engine`), with
  examples to copy, and warns that changes made there don't get Salvor's review, backup
  or Undo.
- **Disk tools tab.** How Salvor reads a drive can be set by hand when TestDisk gets it
  wrong: its geometry (cylinders, heads and sectors per track), its sector size (for an
  image of a 4096-byte-sector drive, say), TestDisk's /safe (no geometry guessed from
  the partition table) and, on Linux, /direct (reads past the system's cache). Every
  tab, Deep scan included, then reads the drive that way, the drive's header says so,
  and Salvor remembers it for that drive until "Use TestDisk's settings again". The
  sector viewer (TestDisk's hidden Editor) shows any sector as bytes, chosen by number
  (or, in Expert mode, by cylinder, head and sector), with Previous and Next (or Page
  Up and Page Down), and can add it to the log. "Open a partition at a sector" (Expert, TestDisk's
  addpart) looks for a filesystem where you say and opens it in Files or Repair
  without touching the drive's table. "Save each partition's header" keeps TestDisk's
  header.log in a folder on another drive. Nothing in the tab changes the drive.
- **Delete the partition table** (TestDisk's Delete), in Expert mode, in Repair → The
  whole drive beside the start-up code: prepared, reviewed and written like every
  repair, with Undo. Review lists the partitions that disappear from the drive's map.
- **The guide leads to Partitions, Repair and Create image.** Once the drive is chosen,
  the drive step asks how to get the files back when another tab usually does better
  than copying them out without their names, and recommends it: Partitions to look for a
  lost partition (it only reads; the partition goes back on the drive's map only if you
  press Write), Repair when Salvor has checked the partition's boot sector and found it
  damaged in a way Repair can fix (from its backup, or by rebuilding it), and Create
  image for a failing drive, so it is read only once. When the check finds nothing
  Repair can fix, the drive step says what it found. Its button leaves the guide for
  that tab with the drive and partition already chosen, the right control marked and
  focused, and says what to press there and how to come back. The other answer still
  runs the guide's own search.
- **Create image tab** (TestDisk's Image Creation). Copy a drive, or one partition, byte
  for byte into an image file, then open the image and recover from it, so a failing
  drive is read only once. The copy runs in the background with its progress, speed,
  time left and read errors, and keeps going while other tabs and drives are open. Parts
  that don't read are skipped and left blank in the image (TestDisk skips 10 MiB, then
  reads back from the far side), so everything else keeps its place. Stop keeps what's
  copied, and Carry on finishes it later, even after Salvor restarts: Salvor remembers
  which file it began for which drive, and carries on only into that file, or one you
  choose, after checking that the file starts as the drive does. A new image always
  gets a name no file has. Salvor won't save the image on the drive being copied, warns
  when there's less room than the image needs, and refuses a FAT32 drive for an image
  over 4 GB. The finished image opens in one click.
- **Repair tab** (TestDisk's Advanced). Choose a partition and Salvor shows whether its
  boot sector and the backup the filesystem keeps of it are good, damaged or the same,
  in plain words, with the repairs TestDisk offers for it: restore the boot sector from
  its backup, copy it over the backup, rebuild it, repair the FAT, clear a FAT12/16 root
  folder (Expert) and repair the NTFS MFT from its mirror. The usual fix leads; on a
  healthy partition the repairs stay closed. Each repair is prepared on a copy of the
  sectors first, with how the boot sector reads afterwards, the partition's files read
  through it, and the questions TestDisk asked on the way; nothing reaches the drive
  until Review changes and Write, and Undo puts the old sectors back. When the damaged
  boot sector hides which filesystem it is, "Treat it as FAT32" (TestDisk's Type) tells
  TestDisk, which then offers the backup. Also: both copies byte by byte with the
  differing rows marked, TestDisk's own screen, ext2/3/4 backup superblocks with the
  main one's state and the exact `fsck` commands (a read-only check first), and the
  drive's start-up code (MBR Code). After a partition table is written, a partition
  found through its backup boot sector links straight to the Repair tab.
- **Videos in pieces are put back together** (Deep scan → Videos in pieces). A large
  MKV or WebM recording (OBS, ffmpeg, most screen recorders) deleted from a busy drive
  is usually scattered in many pieces, and PhotoRec and undelete tools recover only the
  first. After the scan, Salvor reads the space again, finds every piece, and joins two
  pieces only where the blocks line up, the timestamps follow on, and the video's own
  checksum (CRC-32) proves the join. Videos saved without checksums are joined on their
  structure and timing, and marked "likely". Rebuilt videos are listed with the other
  files found, with how many pieces they came from, how each join was made, and the part
  of the recording they cover. Pieces at least 10 seconds long that join nothing are
  listed too.
- **Photos in pieces are put back together too** (Deep scan → Files in pieces). A JPEG
  deleted from a full card or drive is often in several pieces, and PhotoRec keeps only
  what follows its start. Salvor follows each photo past the break: it decodes the
  picture, notices where the rows stop meeting smoothly or the data stops making sense,
  and tries every piece found on the drive there, joining one only when its first rows
  meet the picture above clearly better than any other. A photo whose rest was
  overwritten is kept up to the break, with how much of the picture it covers. Rebuilt
  photos replace PhotoRec's copies in the list. Photos have no checksum, so the list
  says to look at them before relying on them.
- **Documents in pieces are put back together too** (Deep scan → Files in pieces). Word,
  Excel and PowerPoint files, OpenDocument files, EPUB books and other files built as ZIP
  archives keep a checksum (CRC-32) for every part inside them, so Salvor joins their
  pieces only where that checksum proves it. A document whose part can't be found (a
  picture that was overwritten, say) comes back without it, with a new table of
  contents, and opens with everything else. The list says how many of its parts it has.
- **PDFs in pieces are put back together too** (Deep scan → Files in pieces). A PDF ends
  with a table saying where each of its parts starts, so Salvor puts every piece where
  that table says, and joins two pieces only where the part that crosses the break reads
  as a PDF should (packed parts unpack right to their checksum). A part that can't be
  found, usually a large picture that broke more than once, is left blank, so the rest
  still opens with all its text. Whole PDFs that PhotoRec missed are listed too.
- **MP4, MOV, 3GP and AVI videos in pieces are put back together too** (Deep scan →
  Files in pieces). Phones, cameras and dashcams record these, and each keeps an index
  of where every frame is. Salvor puts each piece where that index says, checking the
  frames one by one, and joins two pieces where the next frames check out and the bytes
  on each side read as video should. These formats keep no checksums, so the frame
  across a join may glitch for a moment; frames that can't be found are left blank, so
  the rest still plays. Whole videos PhotoRec missed are listed too.
- **PNG pictures and Ogg, FLAC and MP3 sound in pieces are put back together too**
  (Deep scan → Files in pieces). Each is a chain of parts that follow one another: PNG
  chunks, Ogg pages, FLAC and MP3 frames. Salvor follows each file part by part, and
  where it breaks off, joins the piece whose next part is the one due there and checks
  out. PNG, Ogg and FLAC keep a checksum on every part, so their joins are proven; an
  MP3's are checked by how its frames' sound data follows on, then proven once the whole
  file matches the checksum LAME keeps of it. An Ogg or FLAC file missing a piece plays
  on past a short gap; a PNG missing one opens with the rows it has. Whole files
  PhotoRec missed are listed too.
- **TV and camcorder recordings in pieces are put back together too** (Deep scan →
  Files in pieces). Set-top boxes, TV cards, some screen recorders and AVCHD or HDV
  camcorders save MPEG transport streams (.ts, .m2ts, .mts): long runs of small packets,
  each saying which stream it belongs to and counting that stream's packets. Where a
  recording breaks off, Salvor joins the piece whose packets go on counting several of
  its streams from where it left off, with the recording's clock following on, and only
  when no other piece fits as well. Recordings keep no checksums, so the list says to
  watch them through before relying on them. A recording that stops where the next
  piece couldn't be found is kept up to there.
- **Compressed files in pieces are put back together too** (Deep scan → Files in
  pieces). GnuCash books, compressed SVG drawings, .xml.gz exports and other gzip files
  with XML inside are unpacked as Salvor follows them. Where one breaks off, Salvor joins
  the piece whose data unpacks into the XML carrying on correctly, and the checksum
  (CRC-32) at the file's end then proves every join, or the file isn't listed. One whose
  next piece couldn't be found is kept up to there. Logs, tar backups and other gzip
  files can't be checked that way, so PhotoRec keeps their first piece; whole ones it
  cut at the wrong size are listed at their real size.
- **SQLite databases in pieces are put back together too** (Deep scan → Files in
  pieces). Browsers keep their history, bookmarks and cookies in these, and so do chat
  and mail apps, photo libraries and many other apps. Each page of a database says
  which pages come below it and what they must hold, so Salvor follows a database page
  by page from its start, and where one breaks off it puts there the piece whose pages
  hold exactly what the database expects. A page that can't be found is left blank. A
  database is called consistent only when every page is back and each index lists the
  same rows as its table; others are flagged, as some of their pages may come from
  another copy of the same database. PhotoRec lists a database in pieces as one whole
  file, so Salvor's rebuilt copy takes its place in the list.
- **7z archives in pieces are put back together too** (Deep scan → Files in pieces).
  7-Zip packs its data in chunks of at most 64 KiB, and data from the wrong place almost
  never unpacks to the exact end of one. So Salvor unpacks each archive from its start,
  and where it goes wrong, puts there the piece with which it unpacks right to the next
  chunk's end. Every file in a 7z archive has a checksum (CRC-32), so an archive whose
  files all check out is proven right. A part that can't be found is left blank, and the
  list says how many of the archive's files check out: 7-Zip can still take those out.
  Archives packed the usual way (LZMA or LZMA2) are followed; encrypted ones aren't.
- **Compressed files show what's inside.** A gzip file is listed by what it holds
  (Compressed XML file, Compressed tar archive, GnuCash accounts…), and names with two
  extensions, such as books.xml.gz, keep both when you rename or save them.
- **Working videos as references.** Give Salvor videos from the same app or camera that
  still play: a rebuilt video whose own header is gone borrows theirs, and pieces that
  are just copies of them are left out.
- **Files tab: browse a partition and copy files out** (TestDisk's List). Pick a FAT,
  exFAT, NTFS or ext2/3/4 partition and move through its folders as its filesystem has
  them, with sizes and dates. Tick files and folders in as many folders as you like, by
  hand, all at once, or by name (`*.jpg`), and copy them to another drive: their folders
  are kept unless you say otherwise, nothing is written over, and the copy can be
  stopped. Find a name in a long folder, order by name, size or date, and use TestDisk's
  keys (Space, a, /, n, c, C). On Windows, FAT and exFAT for now.
- **Deleted files in the Files tab.** On FAT, exFAT and ext, Show deleted files lists
  what the filesystem still remembers, and copies it like any other file. On NTFS, Find
  deleted files reads the partition's file records (the MFT) for files that were deleted
  but whose data is still there, with a name filter and a minimum size, and brings them
  back with TestDisk's NTFS undelete. NTFS's data streams can be shown too, and in Expert
  mode its own system files.
- **Treat as…** (Files): read a partition as FAT, exFAT, NTFS or ext whatever its boot
  sector says, when that's wrong or gone (TestDisk's Type). Nothing is written.
- **Save file list…** (Files): every file and folder on a partition, with its size, date
  and whether it was deleted, in a CSV file a spreadsheet opens.
- **Fix: FAT and exFAT times on Windows** were eight hours off in the engine (TestDisk
  read the time zone from a variable Windows hadn't set yet).
- **Fix: an NTFS folder listed only up to a broken entry.** A name in a folder whose
  file record can't be opened ended TestDisk's listing of that folder there; the rest of
  the folder is now listed.
- **Carry on a stopped scan.** When a deep scan stops (you pressed Stop, the folder
  filled up, or Salvor closed), PhotoRec notes where it was, and the Deep scan tab now
  offers to carry on from there with the same settings, right away or the next time you
  open that drive. A scan that saves every file can carry on in another folder when the
  first one is full. Forget it drops the offer.
- **Blank free space is spotted before a scan.** Choosing a partition reads 64 small
  samples of its free space, where deleted files would be. When every one is empty, the
  tab says a free-space scan will most likely find nothing; on a drive that erases
  deleted files (TRIM, most SSDs), it says they're most likely gone and to look for other
  copies first.
- **Your usual file types.** Keep a choice of file types as your usual one, and every new
  scan starts with it. The choice can be read from and saved as PhotoRec's photorec.cfg.
- **Your own signatures.** For a file type PhotoRec doesn't know, give the bytes it starts
  with (PhotoRec's photorec.sig): one line each, checked as you type, with import and
  export. They're looked for in every scan.
- **Expert choices** (Settings → Expert mode): scan only part of a drive, from one sector
  to another; set the block size and where blocks start, when PhotoRec's own guess is
  wrong; try to unformat a FAT partition first; scan one ext2/3/4 block group, or the
  group of one inode; and keep the data no file claimed (image_remaining.dd).
- **Identify files** (Disk tools, or Check the recovered files after a scan that saves
  every file): PhotoRec's fidentify tells what each file really is from what's inside it,
  whatever its name says. It can check each file is whole, show the date inside it, and
  keep to some types; your own signatures count too. It runs without admin access and
  works on any files on the computer. The engine also runs fidentify from the command
  line: `salvor-engine fidentify`.
- **Change the partition table type** (Overview → Partition table → Change…). When
  TestDisk gets a drive's table type wrong, or can't find it (a Humax TV recorder's
  drive), choose it from TestDisk's own list: MBR, GPT, Humax, Apple, None, Sun or Xbox.
  It only changes how Salvor reads the drive; nothing is written. Salvor remembers the
  choice for that drive, every tab uses it, and like TestDisk it warns against None for a
  drive with one partition.
- **Partitions tab: find lost partitions and put them back** (TestDisk's Analyse). The
  tab shows the drive's partition table and checks it. Quick Search looks for partitions
  the table no longer lists, and Deeper Search looks across the whole drive. Both run in
  Activity while you look at other drives, list what they find as they go (its name,
  size and where on the drive it starts, with TestDisk's own lines a click away), and
  can be stopped, skipped ahead or jumped 5% ahead. Found partitions are drawn dashed
  on the map, and Browse opens one in the Files tab before anything is written, so you
  can tell which is right. Each row says in plain words what writing does to it: Keep,
  Keep (starts the computer), Keep (inside the extended part) or Leave out, with
  TestDisk's Primary, Bootable, Logical and Deleted beside them; a GPT drive has just
  Keep and Leave out. Partitions already in the table keep the status the drive gives
  them; only found ones get TestDisk's suggestion. You can also change a type, add a
  partition by hand, and save or load TestDisk's partition list (backup.log).
  TestDisk's keys work on the list: ← → + − and Space change the status, T the type, P
  browses, A adds, B saves the list, L loads one, and Enter goes to the review. Changes
  wait in the status bar until you press the red Write partition table…. The review
  says first that only the partition table changes and nothing inside the partitions is
  touched, lists the changes in words, and keeps TestDisk's view and the bytes before
  and after behind a click (open in Expert mode). Salvor saves the sectors it replaces
  first. After a write the tab says which partitions are back and offers Browse and
  Undo; Undo, there or in Activity, puts the old sectors back after checking the drive
  still holds what was written, and still works after Salvor restarts. MBR and GPT
  tables can be written. Screen readers hear a search's result, a problem and the
  outcome of a write as they appear.
- **Read-only mode** (Settings → Safety): while it's on, Salvor writes nothing to any
  drive, Undo included. Salvor's engine refuses the write itself, so no button can get
  past it. Searching, making changes and reviewing exactly what would be written still
  work: the red Write button becomes Review the changes…, which shows every byte that
  would change and writes nothing. The status bar says the mode is on, and clicking it
  opens Settings → Safety. That page also shows where backups of replaced sectors are
  kept, with a button to open the folder.
- **Partition search options are remembered** (Settings → Partition search): TestDisk's
  Align and Dump. Every drive starts from them, and Partitions → Search options changes
  them for one drive. Dump (Expert) writes each boot sector and superblock a search
  checks to Salvor's log in hex, for someone helping you; TestDisk printed bytes from
  0x80 up wrongly there ("ffffffeb" for eb), which is fixed.
- **The new partitions show up without a restart more often** (Linux). After writing a
  partition table, Salvor asks the system to read it again, as before, and now asks
  again for a second if the drive is busy. If something still has one of its partitions
  open, Salvor tells the system about the others one at a time, as `partx` does, so
  only the partition in use keeps its old place until the drive is plugged in again.
  The Partitions tab and Activity name it, as the system does (sdb1). Undo does the
  same for the table it puts back.
- **Writing a partition table on Windows** first locks every volume Windows has open
  on that drive and takes it offline, so nothing else can write to it meanwhile, then
  tells Windows to read the new table. If a program has a file open on one of them, the
  write stops before anything changes and names the drive letter to close. Salvor
  won't write to the drive Windows itself runs from: image it, or start the computer
  from a USB stick.
- **Narrow windows:** the Partitions and Files tabs fit a 960-pixel-wide window. Rows
  of buttons wrap, and the partition list scrolls sideways only when it must. The status
  bar shortens its longer lines instead of cutting them off.
- **PhotoRec's log, your way** (Settings → Logging): each scan adds to the log beside
  its files, starts a new one, or keeps none (TestDisk's Append, Create and No Log), and
  the log can have a name of your own. It's only ever written beside what the scan
  saves, never to the drive being recovered.
- A drive with no partition table showed on the map as "#255" (on a real drive,
  "sdb255"); it's now shown by its filesystem and label.
- Fixed in Salvor's copy of PhotoRec: a FAT unformat could hang for ever while working
  out the block size.
- **Ready for Linux distro packages.** An installed Salvor now comes with its entry for
  software centres such as GNOME Software and KDE Discover, a man page (`man salvor`), and
  its own admin prompt ("Salvor needs admin access to read your drives") in place of
  polkit's generic one. The AppImage is unchanged: it can't install a prompt of its own.
  Releases now also carry the full source, TestDisk included (`salvor-<version>.tar.gz`,
  signed like the other files), which packages build from: GitHub's own source download
  leaves TestDisk out.

## 0.1.0-test.6 (2026-12-13)

- **Search first, then choose.** A search no longer copies every file it finds: it makes
  a list, and nothing is copied off the drive until you say so. The list shows each file
  with its photo thumbnail, kind, size and the date inside it; sort it by name, size or
  date, show one kind, or find a name. Tick the files you want, rename any of them (double-
  click the name, or F2), and save them, as often as you like. Show it and Open a copy let
  you look at a file first. Salvor asks where to save each time, offering the folder you
  used last, unless you tick "Save here every time"; Settings → Deep scan changes that
  back. A name that's taken gets " (2)": nothing is written over. Saved files keep the
  date inside them.
- A search needs room for one file at a time, not for everything it finds. Its list is
  kept in Salvor's own folder (or a place you choose, when that is on the drive being
  searched), so the files can still be saved after Salvor restarts: the Deep scan tab
  offers a drive's latest search, with the files you ticked, the names you gave and
  what you've already saved. A drive is known by its serial number, size and model, so
  its search is found again when it comes back as another device (/dev/sdc instead of
  /dev/sdb), and another drive given its old name never is: Salvor won't read files
  from a drive other than the one that was searched. A drive's older searches are
  removed once a new search of it has found something, and any search after 14 days.
  Files can't be saved into one of Salvor's search folders, which it removes later.
- When the drive can't read part of a file being saved, Salvor reads that part again a
  little at a time, so a bad sector costs only that piece; what still can't be read is
  left as zeros, and the file is marked "Saved, with gaps". Across a long unreadable
  stretch it stops retrying piece by piece and tries once per megabyte.
- The guided recovery has five steps: the "Where to save" step before the search is
  gone, because files are now saved from the list at the end.
- The Deep scan tab can still save every file as it's found, PhotoRec's way.
- **The folder picker is readable.** On Linux the AppImage now opens the desktop's own
  folder picker (KDE's, GNOME's, or the GTK one on Hyprland). Where a desktop has
  none, Qt's own picker is shown in Salvor's colours, light or dark; before, it mixed
  the desktop's colours with Salvor's, and some of its text was white on white.
- The Linux AppImage is built with Qt 6.11.3, the current long-term version, instead of
  6.8.3. Its fallback folder picker had a white bar at the top in dark mode, with the
  folder names in white. It still runs on the same Linux versions.
- Windows still says "Unknown publisher" for Salvor's installer and for Salvor itself,
  because Salvor isn't code-signed yet. On "Windows protected your PC", choose **More
  info**, then **Run anyway**; when it asks whether to let the app make changes, choose
  **Yes**.

## 0.1.0-test.5 (2026-12-12)

- **Guided recovery** replaces the one-question start page. It takes someone who knows
  nothing about data recovery through getting their files back, one step at a time: what
  happened, which drive (and which part of it), what kind of files, where to save them,
  the search, and the files found. Each step says what it's for in plain words. Salvor
  picks the settings from the answers, runs the search, shows the time left and what it
  has found by kind, and at the end explains what's in the folder and offers a wider
  search if the first found too little. **Skip the guide** is on every step and opens the
  full interface with the choices made so far. The guide is also under Help; Settings →
  General (or a box on its first step) opens Salvor straight to the drive list instead.
  For now every situation leads to a Deep scan, and the guide says what later versions
  add for lost partitions, damaged drives and failing ones.
- Deep scan counts what it finds by the extension each file is saved with, while it runs
  and at the end, so the two agree: a sound file found by PhotoRec's "riff" check counted
  as video during the scan and as audio after it.
- Salvor won't save recovered files in a folder that is in the computer's memory (tmpfs,
  such as `/tmp` on many Linux systems): everything there is lost at the next restart,
  and a large scan can fill the memory.
- Screenshot runs, a development aid, no longer change your settings. One of them left
  its scratch folder, in `/tmp`, as the folder for recovered files.
- Deep scan draws a **sector map** while it runs and after: the drive or partition in 480
  squares, each coloured by the kind of file found there (photos, video, documents or
  other kinds), with what has been read, what is being read and, with free space only,
  the parts in use that aren't searched. Point at a square for what it holds. Beside it,
  the newest files PhotoRec has saved.

## 0.1.0-test.4 (2026-12-12)

- **Deep scan** (PhotoRec) works, the first tab beyond Overview. Choose a partition or
  the whole drive, free space only or all of it, the file types (353, in 16 categories,
  with a filter), the checks (Paranoid, brute force for fragmented files, keeping partly
  recovered files) and a folder on another drive. The scan shows each pass, how far it
  has got, the time left and what it has found so far by type, and keeps running while
  you look at other drives; the status bar shows it too. Stop keeps what it found. At the
  end: files, size, the folders they're in, and Open folder.
- A scan runs in a process of its own: if PhotoRec crashes, Salvor and its engine carry
  on and say the scan failed. Recovered files belong to you, not root, when Salvor has
  admin access.
- Salvor won't save recovered files on the drive being scanned, and it asks before
  closing while a scan runs. Updates wait until a scan has finished, and Grant admin
  access waits too (it restarts the engine).
- Windows: image files over 2 GiB open. The engine was built with 32-bit file offsets
  there, so a larger image failed to open, or to read past 2 GiB.
- Settings are remembered after a restart. The theme, what Salvor opens on and Expert mode
  were saved in a group that Qt reads back under another name, so every start went back to
  the defaults. What earlier copies saved is read too.
- Everything you can click shows the pointing-hand cursor.
- Enter presses the button, check box or switch you've moved to with Tab, as Space does.
- Expert mode changes what you see: the tabs that aren't built yet list their expert-only
  items only while it's on, and say how many are hidden.
- On the Releases channel, which has nothing released yet, Check now says so, instead of
  "Couldn't reach the update server".

## 0.1.0-test.3 (2026-12-11)

- Grant admin access works from the AppImage. After the password was accepted, the AppImage
  started a second copy of the engine that looked for its libraries on the computer rather
  than inside the AppImage; on Arch one of them (libntfs-3g) wasn't there, so the engine
  never started. The AppImage now holds one engine, and every build starts it, the way
  Grant admin access does, on a clean Arch image.
- When the engine can't start, Salvor says why. What the engine (or pkexec) writes to its
  error output now goes to the log, and its first line into the message, instead of the
  same "no polkit authentication agent" text for every failure.
- Refresh drive list (and F5) says what it found. Without admin access the list stays
  empty, so Refresh looked as if it did nothing; a short message now gives the number of
  drives, or says that drives appear once Salvor has admin access.
- Linux menus list Salvor once: its desktop file named two main categories (System and
  Utility), which some menus show as two entries. It now says System and Filesystem.
- Releases: a channel's feed never goes back to an older version. If two releases wait for
  approval and the newer one is approved first, the older one stops before publishing.

## 0.1.0-test.2 (2026-12-11)

- A second test build, for trying the updater: a copy on 0.1.0-test.1 offers this
  version, downloads and checks it, and restarts into it. Nothing else changed.

## 0.1.0-test.1 (2026-12-11)

- Project set up: repository, licences, and the TestDisk fork as a submodule
  (`third_party/testdisk`, branch `salvor-hooks`).
- Engine build: CMake compiles the whole TestDisk/PhotoRec core without its text interface and
  links it into one program, `salvor-engine` (for now it only reports versions and lists
  drives). The source list is read from TestDisk's own `Makefile.am`, and the generated
  `config.h` is checked against the one TestDisk's autotools build makes
  (`tools/check_config_parity.py`, `tools/build_stock_testdisk.sh`).
- Feature map: every TestDisk, PhotoRec and fidentify menu entry, scripting keyword and
  command-line option now has a place in Salvor (`docs/feature-map.yaml`), every PhotoRec file
  format has a category (`docs/format-categories.yaml`), and every point where the core would
  talk to a terminal is listed for a hook (`docs/ui-sites.yaml`). `tools/check_feature_map.py`
  fails when TestDisk adds something Salvor hasn't placed.
- The app's first window (milestone M1, first part):
  - the guided start, "What happened to your data?", which leads to the right tool;
  - drives, Windows drive letters and image files on the left, with **Grant admin access**:
    the window always runs as you, and only the engine gets admin rights (polkit on Linux, UAC
    on Windows);
  - a drive's page: the partition map drawn to scale, and the Overview tab with warnings
    (hidden sectors, BitLocker, the 137 GB limit, SSD TRIM, write protection, the system
    drive), the drive's facts, the partition table and **Copy drive report**;
  - the other tabs list everything they will hold, with the milestone that brings it;
  - search (Ctrl K) over every feature and setting, also by TestDisk and PhotoRec names;
  - Settings (theme, start screen, Expert mode, logging, About), the Activity panel and Help;
  - light and dark themes; `salvor card.img` opens an image from the command line.
- The engine speaks JSON Lines to the app (`docs/protocol.md`) and refuses a window from
  another build. Its tests build small MBR, GPT, BitLocker and no-table images and check that
  nothing is ever written to them.
- CI builds and tests the engine and the app on every push: Arch Linux, Ubuntu 22.04 with Qt
  6.8 (the base of the Linux AppImage) and Windows (MSYS2). It also runs the feature-map check,
  checks the search index, and compares `config.h` with TestDisk's own build.
- Test builds: a Linux AppImage and a portable Windows folder, from the Test build workflow.
- TestDisk's log lines and messages reach the app as events and go into Salvor's log
  (warnings and errors always, the rest with Debug detail); messages also appear in
  Activity. The engine answers every question TestDisk would ask with No until the app can
  show them, so nothing is confirmed on the user's behalf.
- TestDisk fork: `ui_hooks` (questions, progress, Stop and messages for other front ends)
  and `log_set_handler` (every log line without a log file); see `docs/testdisk-fork.md`.
  `docs/ui-sites.yaml` now also lists the hook calls, and the check fails when a site marked
  hooked has no hook.
- Updates, first part (`docs/updates.md`): once a day Salvor reads a signed feed for its
  channel (Releases or Test builds) and shows a strip under the title bar when a newer version
  is out. It downloads only when asked, checks the file against the size and SHA-256 in the
  signed feed, and never saves it onto a drive being recovered. An AppImage then replaces
  itself; if the new version doesn't report that it started properly, the old one is put
  back. Settings → Updates shows the state, the channel and the daily check. Feeds are
  checked against the keys in `packaging/update-keys.txt`: the main key (ID
  `19BFDCAFCF7D54EF`) and an offline backup (`0D55FAF064F1D6BB`).
- Updates, Windows: a Windows copy is now a launcher, `salvor.exe`, with the app in an
  `app-<version>\` folder beside it, so an update adds the new version's folder while the old
  one runs, and shortcuts and pinned icons keep working. A portable copy unpacks the new
  version's zip itself; an installed copy runs the new installer (Windows asks for
  permission). Either way the old version stays until the new one reports that it started
  properly, and the launcher skips a version that didn't.
- Releases: pushing a version tag (`vX.Y.Z`, or `vX.Y.Z-test.N` for a test build) builds the
  AppImage, the portable Windows zip and a Windows installer (Inno Setup), tries each one,
  waits for approval, signs every file, checks each signature against the listed keys,
  publishes the release and updates the signed feed (`docs/releasing.md`). The Test build
  workflow makes the same three files.
