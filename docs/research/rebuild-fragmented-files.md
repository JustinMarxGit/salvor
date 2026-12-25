# Rebuilding fragmented and partly overwritten files

Notes for Salvor's **Rebuild fragmented files** feature (Deep scan tab). Milestone M2b builds
the format-independent part and the first format, Matroska video. Later formats follow in the
order given under "Other formats".

The method comes from a real recovery in December 2026: OBS recordings, deleted from a 10 TB
NTFS hard drive, where Recuva, winfr and DMDE found only the first piece of each file. It was
done with one-off scripts; Salvor makes it a feature and extends it to every format whose
contents can prove which pieces belong together.

## Why ordinary recovery fails on fragmented files

- **Fragmentation.** A large file on a busy drive is split into many pieces (in that case a
  ~200 GB recording was in about 400). The filesystem's record of where the pieces are (the
  NTFS MFT record, the FAT chain, the ext extent tree) is the first thing to be reused after a
  delete. Undelete tools need that record, and carvers start at a file header and copy forward,
  so both get the first piece and then unrelated data.
- **PhotoRec today.** Most of its 353 formats are carved from the header forward. Its Matroska
  carver (`file_mkv.c`) copies the declared Segment size without looking inside. Its MP4/MOV
  carver (`file_mov.c`) walks the atoms and can save the media data on its own when the index
  is lost (`mov/mdat`). Its brute-force mode (`phbf.c`, Paranoid + brute force) can follow a
  file across fewer than ten pieces, for the dozen or so formats whose carver can tell where the
  data stops making sense (JPEG, PNG, ZIP, MOV, RIFF and a few more). It tries the blocks that
  follow one at a time, so it is slow, and it can't join hundreds of pieces.
- **SSDs with TRIM.** The drive erases deleted blocks within seconds or minutes, and reads of
  erased blocks return zeros. In that recovery, all 256 GB of an NVMe drive's free space read
  back as zeros. Nothing can be recovered, so Salvor should say so before a long scan (see
  "TRIM check").
- **Overwritten data is gone.** No method brings back blocks that now hold other data. What
  rebuilding can do is find every piece that survives, prove which ones belong together, and
  say exactly what is missing.

## The format-independent part (M2b)

The same five steps serve every format. Only the step that proves a join is format-specific.

1. **Catalogue.** Read the free space (the filesystem's allocation bitmap tells where it is;
   read the whole partition if the filesystem is gone) in large blocks, carrying a few dozen
   bytes across each block edge. Each format plug-in recognises its own units (a Matroska
   Cluster, an Ogg page, a ZIP entry, a JPEG segment) and records each one's disk offset, length
   and what it can check (CRC, timestamp, sequence number). It also keeps every file header it
   finds. When combined with a normal deep scan this can share its pass over the drive.
2. **Runs.** Units that follow each other on disk the way they would in a file form a run, a
   piece of a file that is still in one place.
3. **Joins.** A run usually ends partway through a unit, because the filesystem put the rest
   of the file somewhere else. A candidate next run must pass:
   - **block alignment**, for every format: filesystems move file data in whole blocks (4 KiB
     on NTFS by default), so the gap between two pieces of one file is a whole number of
     blocks. A wrong pair passes 1 time in 4,096;
   - the format's own **proof**: a checksum over the unit that spans the break, a sequence
     number or timestamp that continues, or a decoder that carries on without error.
   Joins backed by a checksum are shown as **proven**. Joins that rest on structure alone
   (sequence numbers, timestamps, an index, a decoder) are shown as **likely**, never as proven.
4. **Rebuild.** Write the pieces in order, cut at the proven points, under the file's own header
   or one borrowed from a reference file (same app, same camera, same settings). Drop units
   whose checks fail. Pieces that are copies of files that still exist are dropped too: they
   match the reference files unit by unit.
5. **Report.** Per file: what was recovered and what is missing (time ranges for audio and
   video, pages or entries for documents), how many pieces, and how each join was proven.
   Pieces that couldn't be joined to anything are kept and listed, not thrown away.

## Worked example: Matroska (MKV, WebM)

A Matroska file is a header followed by Clusters of about a second of audio and video each.
Recordings made through ffmpeg's Matroska muxer, which OBS uses, start every Cluster with a
CRC-32 element and a timestamp:

| Element | Bytes | Notes |
|---|---|---|
| EBML header | `1A 45 DF A3` | DocType `matroska` or `webm`; then the Segment (`18 53 80 67`) |
| Cluster | `1F 43 B6 75` + size (EBML vint) | OBS: about 1 s or 5 MB, whichever comes first |
| CRC-32 | `BF 84` + 4 bytes | zlib CRC-32 of the rest of the Cluster, stored little-endian |
| Timestamp | `E7` + size + value | the Cluster's time, in the Segment's timescale (usually ms) |
| Cues (index) | `1C 53 BB 6B`, then CuePoint `BB` | at the end of a file; rarely survives |

- **Catalogue.** Every Cluster (offset, size, CRC-32, timestamp), every EBML header with its
  first MiB (Info, Tracks, Duration), every Cues element. That recovery read 826 GB of free
  space in 89 minutes at about 170 MB/s with Python and numpy; C reading sequentially should
  run at the drive's own speed. It found about 221,000 Clusters, 10 headers and no usable index.
- **Runs.** A Cluster continues a run when the next one starts at
  `offset + 4 + vint_length(size) + size` (1,596 runs there).
- **Joins.** Alignment: `(start_B − start_A_last − length_A_last) mod block_size == 0`, where
  `start_A_last` and `length_A_last` are the disk offset and full length of A's last (cut-off)
  Cluster and `start_B` is the disk offset of B's first whole Cluster. Timestamps: B's first
  Cluster is between 3 s before and 4 s after A's last one. Checksum: for each block-aligned
  point where A could have been cut, join the head of A's last Cluster to the tail just before
  B's first Cluster and check the Cluster's CRC-32. `crc32_combine` over precomputed prefix and
  suffix CRCs makes each candidate one pass. A wrong join passes about 1 time in 4 billion.
- **Results there.** 1,158 joins proven by checksum, 330 run ends with no aligned candidate
  (the rest was overwritten), 108 candidates that failed the checksum. Before using it, the
  method was run on a recording that still existed and found all 25 of its real break points to
  the exact byte.
- **Recordings.** Joined runs form chains. A chain whose timestamps start at 0 is the start of a
  recording; a surviving header gives its Duration and Tracks. Chains without a header can
  borrow one.
- **Copies.** Compare candidate Clusters (timestamp, size, CRC-32) with the same timestamps in
  recordings that still exist, and drop matches. That recovery found more than 25 copies, and
  caught a known copy when tested on purpose.
- **Rebuild.** The header is the recording's own, or one borrowed from a recording with
  identical Tracks. Set the Segment size to unknown (`01 FF FF FF FF FF FF FF`) and rewrite
  Duration (a float, in timescale units). Write the runs in order, cut at the proven points,
  skipping leading Clusters whose timestamps overlap the previous piece. Stop after the last
  Cluster whose CRC-32 is valid: a cut-off last Cluster made ffmpeg's demuxer read a bogus
  3.2 GB sample, and the MP4 converted from it wouldn't play. Clusters keep their original
  timestamps, so players skip gaps and surviving parts stay at their original time.
- **Outcome there.** One 2 h 41 min recording complete apart from its last ~5 s, and 84% of
  the part of another recording that was needed.
- **Without CRC-32 elements** (for example mkvmerge's default output): the same steps with
  alignment, timestamps and EBML structure only, so joins are "likely".

## JPEG photos (R2)

A JPEG has no checksum, but two things give a break away.

- **The coded data is strict.** Baseline JPEG only: Huffman codes from the photo's own
  tables, at most 63 coefficients after the DC in a block, DC values a real picture can
  have, a `00` after every `FF`, restart markers in order, and the end marker exactly
  after the last block. Random data, another format, or a cut in the middle of a code
  fails within a few bytes. Another photo's data with the same tables and size (photos
  from one camera) doesn't: it decodes as well as the photo's own.
- **A photo is smooth.** At each block boundary on the disk, the first row of 8×8 pixel
  blocks decoded after it is compared with the row above: the jump between the two
  (sum of |top row − the bottom row of the block above|) against how much the picture
  changes inside those blocks (half the change across their own two edge rows, plus 8).
  That is divided by the same measure over the photo's own last row of blocks, floored at
  0.5 so a clear sky doesn't make every edge look like a break. 1.0 means "meets the way
  its own rows do".

Measured on 180 photos: Kodak's 24 at quality 70, 80, 90 and 95 and with a restart
marker after every block, KDE's 20 avatar photos at 70, 85 and 95, and 6 wallpapers. Each
set was cut into 1 to 8 pieces of whole 4 KiB blocks and written into images in four
layouts: other data between the pieces; pieces touching; packed, every piece against
another photo's piece (a card filled again); and packed with 30% of the pieces
overwritten.

- Inside photos' own data no boundary scored above 2.4 (30,000 boundaries); 341 scored
  above 1.5.
- At true breaks, 70% scored above 3 and 87% above 2. 5% scored 1.5 or less: those
  breaks can't be seen.
- The right next piece scores under 1.33 in 99% of cases, and beats the second best by
  1.66 times or more in 99%. Every wrong piece under 1.5 had another within 1.47 times.

So a boundary above 2.0 is suspect: other pieces are tried there, and where the
boundaries began to look off, and the photo carries on unless one is clearly better. Above
3.0 it is a break for certain, and the photo doesn't carry on past it. A piece is joined
only when it scores 1.5 or less and beats every other by 1.5 times. When the photo's data
goes wrong later, the break is looked for at the latest boundaries and at the ones that
looked off (kept longer for that), with carrying on there as a candidate too; when nothing
follows, the photo is cut at the first boundary that looked off. On a card filled again,
pieces lie against other photos' pieces, so a piece's start is often in the middle of a
run of coded data: when no piece's start fits, every block inside the runs is tried (a
million blocks in all per scan). Photos are followed in rounds, three at most, because a
piece can become a candidate only once another photo has taken the piece in front of it.

**Results** (seeds 11 to 18; no photo was rebuilt with wrong data from its start):

| Layout | Photos in pieces | Rebuilt exactly | In part, right so far | With wrong data at the end |
|---|---|---|---|---|
| Other data between pieces, or pieces touching | 1,628 | 1,558 | 69 | 0 |
| Packed | 933 | 877 | 54 | 0 |
| Packed, 30% of pieces overwritten | 905 | 327 (nothing lost) | 549 | 2 |

About 1.3 s for an image of 112 photos with 96 of them in pieces.

**Limits.**
- Progressive and 12-bit JPEGs aren't followed; they stay as PhotoRec found them.
- When less than a row of the picture is above the break (often the first block after
  the header), a join rests on few edges: 5 of 377 such joins measured were wrong, all
  where the true next piece was overwritten. Those are the two with wrong data above.
- A break that can't be seen (5%) lets the photo run on into another photo's data until
  it goes wrong; it is then cut at the first boundary that looked off, or the last before
  it went wrong.
- Pieces under 2 KiB with no `FF 00` in them aren't catalogued as coded data.
- A photo is judged a block at a time, and a 512-byte sector holds too little of one.
  With no filesystem to give the block size, photos use PhotoRec's own guess (from where
  the files it found start, which can only be too big), up to 4 KiB.

## ZIP-based documents (R3)

Word, Excel and PowerPoint files, OpenDocument files, EPUB books, jars and APKs are ZIP
archives: a local header before each entry's data, then a table of contents (the central
directory) listing every entry's name, CRC-32, sizes and offset, then an end record
saying where the table starts and how long it is. Every entry's data has a CRC-32, so a
join that leaves it checking out is proven.

- **The catalogue.** The same read of the space finds every local header, central
  directory record, end record (with its ZIP64 locator) and data descriptor, wherever it
  lies. A file whose entries, table and end record follow one another is whole, and left
  to PhotoRec; its space is taken so no other file can use it.
- **Following a file.** Each entry from the first is unpacked with zlib to its sizes and
  CRC-32. Where it goes wrong, the break is at a block boundary at or before that point,
  and only a piece something vouches for can follow it: the table of contents (it says
  where the next entry starts and what it is), the sizes and CRC-32 in the entry's own
  local header, or the entry's own data on both sides of the break.
- **The table of contents.** One is the file's when its end record lies at its place in
  a block, its first record is the file's first entry, and its next ones are the entries
  already checked. It may be in one piece or two. With it, an entry that can't be put back
  together is left out, the next one found by its local header, and the document saved
  with a new table listing what it has. Without it, the file is followed to where it
  breaks off, and gets a table made from the local headers.
- **Trying nearby pieces.** When nothing found by a header carries an entry on, the
  blocks around where it broke are tried, nearest first, up to 1,024 blocks each way and
  two more breaks deep. Only where a wrong piece shows quickly. Deflate on random data or another
  file's data runs a median of 2 to 30 KiB before zlib finds an error, and text never
  fails, but office documents are mostly XML: a strict XML lexer on the unpacked text
  (names, attributes, quotes, comments, nesting) turns a wrong piece down a median of 8
  bytes in, 112 at most. Data Deflate can't make smaller
  (photos, already packed files) goes in stored blocks of about 16 KiB, each with a
  5-byte header whose length must match its complement: zlib's `inflateMark` says where
  the next header falls, and a piece that doesn't have one there is passed over without
  unpacking anything.

Measured on documents made with Python's zipfile like their writers make them: Word files
(XML parts and up to three photos), OpenDocument files (a stored `mimetype`, XML, stored
photos), jars (5 to 40 entries, each with its sizes in a data descriptor after it) and
plain ZIPs (text, random data and a large text file). 40 files per image, cut into pieces
of 1 to 32 blocks of 4 KiB, in three layouts.

**Results** (seeds 11 to 18; no file came back with a wrong entry):

| Layout | Files in pieces | Rebuilt exactly | In part, every entry right | Not listed |
|---|---|---|---|---|
| Other data between pieces | 271 | 145 | 110 | 16 |
| Packed, pieces touching other files' pieces | 271 | 151 | 103 | 17 |
| Packed, 30% of pieces overwritten | 271 | 82 (nothing lost) | 147 | 42 |

Half a second at most for an image of 40 files.

**Limits.**
- An entry whose data isn't XML and isn't in stored blocks (Deflate-packed photos in a
  Word file, class files, random data Deflate managed to pack) can be joined only by what
  a header vouches for: across one break into the next entry or the table, not across
  two. With the table of contents, it's left out and the rest of the document kept.
- Entries stored without packing have nothing to check but their CRC-32 at the end, so
  they are joined the same way.
- Encrypted entries and packing other than stored or Deflate aren't followed: such an
  entry is left out with the table of contents, or ends the file without it.
- A file in part is listed only with at least two entries; one that has only its first
  is PhotoRec's.
- Files over 4 GiB in part, or needing ZIP64 in their new table, aren't listed in part.

## PDF (R3)

A PDF is a header (`%PDF-1.x`), numbered objects (`12 0 obj … endobj`: pages, fonts,
pictures, text streams), and at the end a table (the cross-reference, as a plain-text
`xref` table or, since PDF 1.5, a packed stream) giving the byte offset of every object,
then `startxref <offset of the table>` and `%%EOF`. An edited file saved by an editor gets
an *incremental update*: new objects and a new table appended, pointing back to the old one
(`/Prev`). Unlike ZIP, nothing checks every object: packed (Flate) streams end in an
Adler-32 checksum, but the syntax between them, and pictures stored as JPEG, have none.

- **The catalogue.** The same read of the space finds every `%PDF-` header at a block,
  every object header (`N G obj`, found by its `j` and parsed backwards), every `xref`
  keyword and every `startxref N %%EOF` record, wherever they lie.
- **Matching a table to its file.** An end record says where its table is, counted from
  the file's header, and the table says where its objects are. For each header, the end
  records whose table sits at that distance are tried, with the lowest objects in the
  table checked first: they lie in the header's own piece, so each one must start exactly
  where the table says, counted from the header. The table that fits most objects one
  after another wins; one that misses in the same block as the last object it fitted is
  turned down at once, because a file can only break between blocks. The table itself may
  be in another piece: it is found by its own position in a block, and the chain of
  updates (`/Prev`, and `/XRefStm` for hybrid files) is followed the same way.
- **Following a file.** Its objects are taken in the order of their offsets. One whose
  header is at its place, counted from the start of the piece in use, carries straight on.
  One that isn't there means the file broke somewhere inside the object before it, at a
  block boundary. Each piece in the catalogue that has the missing object's header at the
  right place in a block is a candidate. For each, every block boundary in the broken
  object is tried as the break, latest first: the object is read across it by a strict
  lexer (PDF tokens and keywords, nesting, `stream`/`endstream`; Flate streams unpacked to
  their Adler-32; JPEG pictures to their marker structure; hex and ASCII85 to their
  characters), and the join holds only if it reads cleanly up to the next object at its
  place. Reading the old piece is done once, with checkpoints of the lexer's and zlib's
  state every 16 blocks, so trying each break costs only the reading from the nearest
  checkpoint. A break inside a Flate stream whose Adler-32 then checks out is *proven*;
  any other is *likely*. When nothing fits, the object is left blank (spaces): the next
  objects are found by their own headers at their places, so the rest of the file stays
  where the table says and opens.
- **Missed whole files.** PhotoRec takes a `%PDF-` header it meets while following a PDF
  for part of that file, so a whole file after a broken one can be missing from its list.
  A header whose table fits every object in one run, ending at its `%%EOF`, is listed.
- **Its date** comes from `/CreationDate` in the file's Info, or the XMP `CreateDate`,
  looked for in its first and last MiB.

How quickly the checks turn a wrong piece down, measured by unpacking random 4 KiB blocks
of other PDFs, photos and text after the start of real Flate streams: zlib finds the
error a median of 1,280 bytes in (90% within 8 KiB), but 13% go on unpacking for more than
16 KiB. The checkpoints let a single break be placed even then: the next object, at its
place, is what finally decides. Two breaks inside one object can't be told apart from
wrong pieces that way, so such objects are left blank.

Measured on a corpus of real PDFs: manuals installed with the system (TeX, LaTeX and
Word-made, with embedded fonts), files from cairo (`rsvg-convert`, with packed
cross-reference streams and object streams, 0 to 2 photos a page), poppler's merges
(`pdfunite`) and incremental updates of each. 10 different files per image, cut into pieces
of 1 to 64 blocks of 4 KiB (or 16 to 256 blocks), with other data between the pieces or
pieces touching, 16 images per row.

**Results** (no file came back with a wrong byte; every byte that isn't blank is the
original's):

| Pieces | Lost | Files in pieces | Rebuilt exactly | Some objects left blank | Not listed |
|---|---|---|---|---|---|
| 4 to 256 KiB | none | 141 | 38 | 100 | 3 |
| 4 to 256 KiB | 10% | 141 | 29 | 101 | 11 |
| 64 KiB to 1 MiB | none | 96 | 32 | 64 | 0 |
| 64 KiB to 1 MiB | 10% | 96 | 26 | 57 | 13 |

The two layouts (other data between pieces, or pieces touching) gave the same results.
In the files with objects left blank, `pdftotext` got all the text back in at least 90%
of them; a median of 5% of their objects were blank (3% with the larger pieces), almost
all of them photos of 400 to 600 KiB, which make up 96 to 99% of the bytes of cairo's
files. Half a second at most for an image of 10 files.

**Limits.**
- An object broken more than once (a large photo, font or page in small pieces) is left
  blank; the rest of the file opens without it. Following a JPEG picture across many breaks
  the way photos are followed is the next step.
- A file whose last piece (with its table) is lost, or whose table is itself cut by a
  break, isn't listed: PhotoRec's own file stays.
- Two identical copies of a file, or a file and its own incremental update, can come back
  as the other copy or version: each output is a real version of the file.
- The date isn't found when the Info is inside a packed object stream (cairo's files).

## MP4, MOV, 3GP and AVI (R4)

Phones, cameras and most editors write MP4 or MOV (one box format; 3GP is its phone
variant): an `ftyp` box, the coded data in one `mdat` box, and an index, the `moov` box,
after the data (the usual) or before it ("fast start", for streaming). The index lists,
for every track, where each sample (a video frame, a stretch of sound) lies and how long
it is. AVI (older cameras, dashcams, Motion JPEG) is RIFF: a header list, the data in a
`movi` list of chunks (`00dc` a video frame, `01wb` sound), and its index (`idx1`) after
that. None of them keeps a checksum.

- **The catalogue.** The same read of the space finds every `ftyp` box at a block whose
  brand is a video one (not HEIC or AVIF pictures), every `RIFF…AVI ` header at a block,
  every `moov` box and `idx1` chunk wherever they lie, and every place a frame can start:
  an H.264 unit, with its 4-byte length, that can begin a frame (a slice starting at its
  first macroblock, an SEI, a parameter set, an access unit delimiter), the same for HEVC,
  a ProRes frame, a JPEG start and an AVI chunk header. Up to 12 million starts are kept,
  by their place in a block.
- **Matching an index to its file.** An MP4 whose `moov` follows the data has it right
  where the `mdat` ends, so a `moov` is tried only at that place in a block, counted from
  the header; each is read, its frames worked out, and the one whose frames check out
  furthest in the header's own piece wins. With fast start the `moov` is in the first
  piece. An AVI's `idx1` is matched the same way at the end of its `movi` list.
- **Checking a frame.** An H.264 or HEVC frame is a run of units, each with its length:
  the lengths must add up exactly to the frame's size in the index, each unit's header
  valid. ProRes and JPEG frames, and AVI chunks (name and size as the index says), by
  their headers.
- **Following a video.** Frames in the order of their offsets. One that checks out where
  it should, in the piece in use, carries on. Where one doesn't, the candidates are the
  pieces in which one of the next 16 frames' starts lies at its place in a block, and the
  header's and index's own pieces. A piece is taken when two frames in a row check out in
  it (one, for frames as large as the pieces, when no other piece fits it); of those, the
  one that picks the video up soonest, so that nothing between is skipped.
- **Placing the break.** Every block boundary between where the old piece was last known
  right and the first frame that checks out in the new one is tried. The bytes on each
  side are read as the frames there should look: H.264 and HEVC data never holds
  `00 00 00`, `00 00 01` or `00 00 02` outside a unit's length (the encoder escapes them),
  Motion JPEG data never holds `FF` followed by anything but `00`, a restart marker or the
  end. The break with the fewest such bytes wins, the latest of a tie. Frames that span it
  are checked across it, and no other file's header may lie inside a piece.
- **When nothing carries on.** The old piece is kept as far as its bytes read right (up
  to the first block that can't be the video's, at most to where its frame stopped
  checking out), and frames are left blank (spaces) until a piece picks the video up
  again. Its last frames are joined to the index's own piece the same way. Only what is
  known to be a video's is claimed: a guess near a break never takes blocks from a file
  rebuilt after it.
- **Its date** comes from the `mvhd` box.

What can't be known: inside a frame, another H.264 or HEVC video's coded data looks just
like this one's, and so do sound (AAC, PCM), MPEG-4 Part 2 video and random data. A break
there is placed by the nearest proof on either side, and the frame across it can come back
with someone else's bytes after the break: a glitch, until the next keyframe. What can be
promised, and is what was measured, is that every frame lying whole in a piece that was
found comes back exactly.

Measured on 7 videos made with ffmpeg (4 s of a 720p test pattern with noise at 30 fps,
and a tone): H.264 with AAC in MP4 (11 MB), H.264 with 4 slices a frame in a fast-start
MP4, HEVC in MOV, H.264 with PCM sound in MOV, a 3GP at 352×288, Motion JPEG with PCM in
AVI (42 MB) and MPEG-4 Part 2 with MP3 in AVI. Each image held all 7 cut into pieces,
with other data between the pieces or pieces touching; 12 images per row.

**Results:**

| Pieces | Between pieces | Pieces lost | Frames right | Frames whole in a piece found, but wrong | Videos not listed |
|---|---|---|---|---|---|
| 64 KiB – 4 MiB | other data | none | 95.0% (7,986 of 8,408) | 0 | 0 |
| 64 KiB – 4 MiB | nothing | none | 94.4% (7,819 of 8,287) | 0 | 0 |
| 64 KiB – 4 MiB | other data | 10% | 89.3% (7,188 of 8,047) | 0 | 4 |
| 64 KiB – 4 MiB | nothing | 10% | 89.0% (7,163 of 8,047) | 0 | 4 |
| 4 – 256 KiB | other data | none | 75.5% (6,710 of 8,886) | 0 | 10 |
| 4 – 256 KiB | other data | 10% | 63.9% (5,293 of 8,285) | 0 | 15 |

Blocks of 4 KiB. The frames not right are those cut by a break placed by a guess (see
above), those in pieces that were lost, and those of videos not listed: AVIs whose `idx1`
was in a lost piece, and, with small pieces, videos whose index was split. An image of 7
videos takes 0.15 to 0.35 s. Built with AddressSanitizer and UBSan, 6 images (pieces from
4 KiB to 4 MiB, 10% lost) gave no errors.

**Limits.**
- The index must lie in one piece. A `moov` or `idx1` split over two pieces, or in a
  piece that was overwritten, leaves the video to PhotoRec. A long phone video's `moov`
  is 1 to 3 MB, so this happens when the pieces are of a similar size.
- Frames larger than the pieces: a piece that holds only the middle of one frame has
  nothing to check, and is left blank.
- A break inside sound, MPEG-4 Part 2 video or other data with no rule of its own is a
  guess (see above).
- Not yet: fragmented MP4 (`moof` boxes: some action cameras, and OBS's fragmented MP4),
  AVI files over 1 GB (OpenDML: only the first RIFF is followed), and sound-only files
  (M4A).

## PNG, Ogg, FLAC and MP3 (R5)

These four are chains: a file is a run of units, each with its length, one after the
other. A PNG is chunks (`IHDR`, `IDAT`…, `IEND`), each with a CRC-32. An Ogg file is
pages, each with its stream's serial number, its number in the stream and a CRC-32
(several streams, such as Theora video with Vorbis sound, take turns). A FLAC file is
metadata blocks then frames, each frame numbered, its header with a CRC-8 and the whole
frame with a CRC-16. An MP3 is frames, each with a header and nothing to check it
against; LAME writes a first frame (Xing or Info) that says how many frames follow and
keeps a CRC-16 of all the sound (the "music CRC").

- **The catalogue.** The same read of the space finds each file's header at a block (a
  PNG signature, an Ogg page that begins a stream, `fLaC`, an ID3v2 tag or a Xing, Info
  or VBRI frame), and the units that can carry a file on past a break: every PNG chunk
  header of a known kind and every MP3 frame that begins a run of two, by their place in
  a block; every Ogg page and FLAC frame header, by their stream and number.
- **Following a file.** From its header, unit by unit, each checked: a PNG chunk by its
  CRC and by coming where a chunk of its kind can; an Ogg page by its CRC, its stream and
  its number; a FLAC frame by its header's CRC-8, its subframes read through (constant,
  verbatim, fixed and LPC, Rice-coded residuals) to its CRC-16, its number, and its size
  (with a fixed block size, every frame but the last is that size, and the last ends at
  the sample count STREAMINFO gives); FLAC metadata by its form (padding is zeros,
  comments fill their block exactly, seek points in order). An MP3 frame is checked by
  its header (the same version, rate and channels as the file's other frames) and, for
  Layer III, by the bit reservoir: its side information says where its sound data
  starts, counted back into the frames before it, and that must not be inside the last
  frame's data.
- **Where a unit doesn't check out.** The candidates are the units catalogued where the
  next unit could lie: the one due next (an Ogg page or FLAC frame by its number), or one
  that starts at the same place in a block as the next unit would (PNG, MP3). For each,
  every block boundary from where the file was last checked to where the cut unit ends
  is tried as the break, latest first: the units from the last one checked whole must
  check out across the break and land exactly on the one catalogued, and that one must
  be able to follow (a FLAC frame whose checked header says otherwise can't, nor an MP3
  frame whose sound data would start inside the last frame's). A join is proven when the
  unit across it has a CRC (a PNG chunk, an Ogg page, a FLAC frame). Otherwise it needs
  exactly one piece to fit, except for an MP3: LAME packs each frame's sound data right
  after the last one's, unless the reservoir is full, so of two pieces that fit, the one
  whose first frame's data starts exactly there is taken. Each MP3 join is proven at the
  end, when the whole file's sound matches the music CRC. A piece already in the file
  can't be used again.
- **When nothing carries on.** Ogg and FLAC units are numbered, so the file can go on
  from the next unit found, wherever it lies, and plays on past a gap. An Ogg page names
  its stream, so that is kept; after it, the other streams of the file may only go on
  from a page found further on. A FLAC frame names nothing, and a frame of another FLAC
  file with the same settings looks just like one of this file's, so past a gap a FLAC
  file is kept only when it then runs exactly to the end STREAMINFO gives, and past one
  gap only. A PNG ends at its last whole chunk and gets an `IEND`, so it opens with the
  rows it has. An MP3 ends at the earliest block where the break can be, so every byte is
  its own.
- **What else is known.** A PNG's date from its `tIME` chunk, and how much of the
  picture its `IDAT`s unpack to. An Ogg file's first and last moments from its pages'
  granule positions (Theora video makes it `ogv`, Opus sound `opus`); a FLAC or MP3
  file's length from STREAMINFO's sample count or the Xing frame count.

Measured on 13 files: a screenshot PNG (4 MB, 4 KiB `IDAT`s) and three photos saved as
PNG with 4, 8 and 64 KiB `IDAT`s; a Vorbis `ogg` (1.4 MB), an Opus file and a Theora video
with Vorbis sound; FLAC files at 16 and 24 bits with 1,024-sample frames and one with
4,096-sample frames (12 MB); MP3s from LAME at 128 kbps, at 320 kbps and VBR, each with
ID3v2 and ID3v1 tags. Each image held all 13 cut into pieces, with other data between
the pieces (random bytes, and parts of the same 13 files) or pieces touching; 12 images
per row. "Exact" is a file back byte for byte; "wrong" counts bytes in what came back
that aren't the file's own, in its order.

**Results:**

| Pieces | Between pieces | Pieces lost | Files exact | Bytes right | Bytes wrong | Files not listed |
|---|---|---|---|---|---|---|
| 64 KiB – 4 MiB | other data | none | 100 of 100 | 100% | 0 | 0 |
| 64 KiB – 4 MiB | nothing | none | 100 of 100 | 100% | 0 | 0 |
| 64 KiB – 4 MiB | other data | 10% | 78 of 100 | 80.4% | 0 | 8 |
| 64 KiB – 4 MiB | nothing | 10% | 78 of 100 | 81.9% | 0 | 6 |
| 4 – 256 KiB | other data | none | 92 of 156 | 50.6% | 0 | 15 |
| 4 – 256 KiB | nothing | none | 92 of 156 | 51.0% | 0 | 15 |
| 4 – 256 KiB | other data | 10% | 32 of 156 | 14.4% | 0 | 29 |

Blocks of 4 KiB. With pieces lost, the bytes not right are those of the lost pieces,
those of PNGs and MP3s after their first lost piece, and those of files not listed: a
file that breaks off where its first piece ends, with nothing found after it, is left
to PhotoRec, which has that piece already. With small pieces, what isn't right is the
limits below. An image of 13 files (28 MB) takes about 0.25 s. Built with
AddressSanitizer and UBSan, 12 images (pieces from 4 KiB to 4 MiB, 10% lost) gave no
errors.

**Limits.**
- A unit broken in more than one place is followed only to its first break: a PNG with
  one large `IDAT` (some tools write the whole picture as one), or units larger than the
  pieces (64 KiB `IDAT`s, FLAC frames of 4,096 samples at about 14 KB, Theora pages, in
  4 KiB pieces). Following those needs the picture or sound to be decoded across each
  break, as R2 does for JPEG.
- An MP3 at the highest bit rates (320 kbps) has LAME's reservoir always full, so the
  reservoir can't tell two pieces apart; where two fit, the file ends there.
- An MP3 without a frame count (no Xing, Info or VBRI frame) isn't joined: its end can't
  be told from a break.
- A FLAC file is kept past one gap only, and only when it then runs to its end.

## MPEG-TS and M2TS (R6)

TV recorders, set-top boxes, TV cards, some screen recorders (OBS can record `.ts`), and
camcorders (AVCHD writes `.mts`/`.m2ts`, HDV `.m2t`, JVC `.tod`) save MPEG transport
streams: 188-byte packets that each start with `0x47`, or in M2TS 192-byte ones whose
first four bytes give the time the packet arrived (27 MHz). Each packet names its stream
(its PID) and counts that stream's packets from 0 to 15 (its continuity counter); some
carry the recording's clock (PCR), and the first packet of each picture or sound frame
its decode or display time (DTS, PTS). Only the tables (PAT, PMT) have a checksum. The
same engine as R5 follows them, a packet at a time.

- **Its start.** A PAT (or SDT) with its CRC-32 right and its counter at 0, then packets
  of at least three streams, each counted from 0. The PMT says which streams are the
  recording's and, by its registration, what wrote it (HDMV for AVCHD and Blu-ray, SDVS
  for JVC, TSHV for HDV), which names the file.
- **The catalogue.** A recording is far larger than a block and its packets are much
  smaller, so cataloguing every packet would be too many. The read follows runs of
  packets on the grid they make and catalogues the first packet of a block only where a
  run starts, or where the counters show another file's packets begin: a stream's
  counter that doesn't carry on across a block boundary. Each entry has its stream, its
  counter, and its time: the packet's arrival time (M2TS) or the clock of the first
  packet from it on that has one (TS), so a lookup asks only for pieces whose time is
  where the recording is. Within a block, a counter that jumps is damage in the
  recording, not another file.
- **Following a recording.** Each packet is checked by its header, its stream (one the
  PMT lists), its counter (one on from the stream's last, unless the packet has no
  payload) and its times (the clock and each stream's DTS or PTS within the steps the
  recording keeps to). A packet the receiver marked damaged (its transport error bit) is
  taken without checks, as long as another packet follows it; a counter that jumps after
  one is allowed, as the damaged packet may have been that stream's.
- **Where it breaks.** A packet is smaller than a block, so a break shows at the first
  packet after a block boundary, and the piece that carries the recording on has its
  first packet exactly as far into its block. The candidates are the catalogued packets
  at that place in a block, within the time window. For each, the packets from the break
  must check out, and they must show it is this recording's: each stream whose counter
  carries on from where the recording left it is worth 4 bits (1 in 16 by chance; the
  tables count once, as their counters go up together), a time that follows on within
  the usual step 4, and in M2TS the first packet's arrival time 8. A join needs 16 bits,
  a time among them, and no other piece fitting as well; equal candidates are refused.
  The bar is set by recordings from the same app or camera: they share streams and
  settings, so only the counters and the times tell them apart.
- **Its end.** A recording has no end of its own. One whose packets stop inside a block
  runs to its end: what comes after it in that block isn't its. One that stops at a block
  boundary, with nothing found to carry it on, may have been cut short there, and is
  listed as rebuilt in part. A last packet that runs over a block boundary can't be
  checked (only its header is), so the recording ends at that boundary, a packet short.

Measured on 10 recordings made with ffmpeg: four like OBS (H.264 and AAC in `.ts`,
3 Mbit/s, no stuffing, 0.6–20 MB), two like DVB broadcasts (MPEG-2 and MP2 at a constant
6 Mbit/s with null packets, 19–22 MB), three like AVCHD camcorders (H.264 and AC-3 in
`.m2ts` at a constant 8 Mbit/s, 16–20 MB) and one `.m2ts` at a variable rate (8 MB). All
four of the first kind, and all three of the third, have the same streams and clocks
that start at the same time, which is as alike as recordings get. Each image held all
10 cut into pieces, with other data between the pieces (random bytes, and parts of the
same recordings) or pieces touching; 8 images per row unless noted. Only recordings in
more than one piece are counted. "Exact" and "wrong" as for R5.

**Results** (4 KiB blocks):

| Pieces | Between pieces | Pieces lost | Files exact | Bytes right | Bytes wrong | Files not listed |
|---|---|---|---|---|---|---|
| 1 – 4 MiB | other data | none | 38 of 64 | 90.7% | 0 | 0 |
| 1 – 4 MiB | nothing | none | 34 of 64 | 90.2% | 0 | 0 |
| 64 KiB – 4 MiB | other data | none | 46 of 75 | 82.3% | 0 | 0 |
| 64 KiB – 4 MiB | nothing | none | 44 of 75 | 78.9% | 0 | 0 |
| 64 KiB – 4 MiB | other data | 10% | 19 of 75 | 50.5% | 0 | 0 |
| 256 KiB – 1 MiB (4 images) | other data | none | 15 of 38 | 73.0% | 0 | 0 |
| 256 KiB – 1 MiB, one recording of each kind (4 images) | other data | none | 8 of 16 | 94.0% | 0 | 0 |
| 64 – 256 KiB (4 images) | other data | none | 8 of 40 | 19.4% | 0 | 0 |
| 1 – 4 MiB, 40 packets marked damaged in each of 3 | other data | none | 16 of 24 | 100.0% | 0 | 0 |
| 1 – 4 MiB, packets dropped in 6 places in each of 3 | other data | none | 16 of 24 | 78.2% | 0 | 0 |
| 64 KiB – 4 MiB, 512-byte blocks (4 images) | other data | none | 17 of 39 | 71.8% | 0 | 0 |

What isn't right is mostly where two recordings of the same kind both fit a break: the
join is refused, and the recording ends there (with one recording of each kind, 94%
rather than 73%). Recordings marked damaged come back whole but for a last packet that
runs over a block boundary. An image of 10 recordings (140 MB) takes about 0.1 s; 1.6 GB of
recordings (12 copies of the 10) about a second, with about 2,400 packets catalogued.
Built with AddressSanitizer and UBSan, the rows above gave no errors.

**Limits.**
- Two recordings made with the same settings, whose clocks run alongside, can't always
  be told apart right after a break: a join both fit is refused. Copies of one recording
  fit every break equally, so none of them is joined.
- Packets the receiver dropped without marking anything make a counter jump; across a
  block boundary that looks like a break, so the recording ends at the next boundary
  unless a piece carries it on.
- A piece must show enough of the recording to be joined: screen recorders write sound
  in bursts, so a piece under about 256 KiB often holds only pictures and tables, short
  of the evidence a join needs, and the recording ends there.
- With 512-byte blocks there are eight times as many places a piece can start, and less
  in each block to judge by.
- A piece that starts with stuffing (null packets, which every recording has the same)
  shows nothing of whose it is until its first real packet; where another recording's
  stuffing lies just before it, up to a packet's tail can be wrong.

## gzip (R7)

GnuCash saves its books gzipped by default; compressed SVG drawings (`.svgz`), `.xml.gz`
exports, Scribus and Xournal documents and Ableton sets are gzipped XML too; backups are
often `.tar.gz` and old logs `.gz`. A gzip file is one or more members, each a 10-byte
header (with the file's name and date when gzip had them), Deflate data, then the CRC-32
and size of what it unpacks to. PhotoRec knows a gzip file's size only when its first
member ends inside its first block; otherwise it cuts the file where the next file it
finds begins. Each member is followed as R3 follows a ZIP entry.

- **The catalogue.** The same read of the space finds every gzip header at the start of
  a block.
- **Whole files.** Each is first followed without joining anything. A file whose members
  unpack to their CRC-32s and sizes, one after another, is whole; if PhotoRec listed it
  at another size, it is listed again at its own, in place of PhotoRec's.
- **Following a file in pieces.** Only a file that unpacks to XML is followed across a
  break, its text checked as it unpacks with R3's XML lexer. Random bytes unpacked with
  a text file's codes read as text for 2 to 30 KiB before Deflate finds an error, so a
  gzipped log or tar archive can't tell its own next piece from any other. Where the
  data goes wrong, the break is at a block boundary up to 8 blocks before. Blocks
  nearby are tried as the piece that carries it on, nearest first, up to 4,096 blocks
  each way. A block that doesn't look packed is passed over: in 512 bytes Deflate's data
  has at least 159 different byte values (221 typically) and text at most 65, so fewer
  than 128 means it isn't. (Zeros unpacked with a text file's codes are one letter over
  and over, which XML takes for text.)
- **Taking a piece.** A piece is taken when its first 4 KiB of packed data (its first
  block, when blocks are larger) unpack right, with at least 4,096 of the bytes they
  unpack to checked as XML; or when it runs to the member's end with the CRC-32 right.
  Pieces are taken one at a time, and the CRC-32 at the end proves them all, or none. A
  member that unpacks to its end with the CRC-32 wrong is first taken to have broken off
  just before it, and a piece is looked for there; a file where none is taken isn't
  listed (PhotoRec's own listing has its first piece). A CRC-32 and size that run over a break are joined when the bytes before the
  break are their first ones and a piece nearby starts with the rest.
- **When nothing carries on.** Deflate can't start again past a gap: its codes and the
  last 32 KiB it unpacked are gone. So a file whose next piece isn't found ends there, at
  the latest block boundary the break can be at, its joins likely, as long as at least
  one piece was joined; with none, it is PhotoRec's first piece.
- **What else is known.** The file's date from the header's MTIME, and its kind:
  PhotoRec's own name for what's inside (`gnucash` for a GnuCash book, `xoj`, `als`,
  `prproj`…), else `tar.gz` when a tar archive is inside, `xml.gz` for XML and `gz`
  for anything else.

**Why 4 KiB, and checked bytes.** At first a piece was taken when its first block
unpacked right. With 4 KiB blocks no wrong piece ever got through, but with 512-byte
blocks, 7 of 30 layouts of three files came back with other data in them, one with
13.9 MB of it. Random bytes unpacked with the codes of a drawing's path data come out as
digits, commas and spaces, which XML takes for an attribute's value, for a block or more.
Random bytes that unpack to `<?` start a processing instruction, which takes anything
until `?>`; one GnuCash book took 2,001 pieces of random data that way. Once a wrong piece
is taken, every break after it looks the same, so the file runs on through the image.
Asking every piece for 4 KiB of packed data, and as many bytes checked as XML outside
comments, processing instructions, CDATA and declarations, all 90 came back exactly.

A wrong piece can also end the member by chance: random bytes unpack to text for a
kilobyte, then to the code that ends the last Deflate block, with the CRC-32 after them
wrong. That used to mark the whole file as not to be trusted, as it would if a piece
taken before were wrong. Now the other candidates for that break are still tried. The
file is distrusted only when none of them is taken.

The same happens with no candidate at all: the data that lies on from a break, other
data or another file's piece, unpacks to text and ends the member, often within bytes.
That too distrusted the file before any piece was looked for at that break. It showed
up when the tests first ran on Windows, whose Python packs with zlib-ng, so the test
files lay differently on the image. Across 1,440 layouts (the test files packed by zlib
and by zlib-ng at every level from 1 to 9, 40 layouts each, with and without other data
between the pieces), 72 files were left out: 60 of them packed by zlib-ng at level 1,
whose quick Deflate ends that way far more often, and 12 spread over the other levels
of both. Now a member that ends with its CRC-32 wrong is first taken to have broken off
just before, and a piece is looked for there; after that change all 1,440 came back
exactly.

Looking for a piece at every wrong ending must not let a damaged file through. With one
byte changed in each of 600 files, in one of their pieces, none came back whole or with
a join proven, before the change or after it. More were kept up to the damage (205,
from 188), and the scan took longer (85.3 s, from 45.9 s), as a piece is now looked for
at each of those endings.

Measured on 8 files per image, from the test generators: two GnuCash books (0.8–1.6 MB
of XML, 107–216 KB gzipped), two `.xml.gz` reports like a word processor's (0.55–1.2 MB,
126–276 KB), two compressed SVG drawings (0.3–0.9 MB, 124–340 KB), each pair made alike,
and two files that can't be checked: a gzipped server log (170 KB) and a `.tar.gz` backup
(173 KB) holding logs, XML and a photo. Each image held all 8 cut into pieces and
shuffled over 16 MiB of random bytes, with other data between the pieces or pieces
touching; 8 images per row. Only files with XML inside and in more than one piece are
counted, and with pieces lost, only those whose first piece is there. "Exact" and "wrong"
as for R5.

**Results** (4 KiB blocks unless noted):

| Pieces | Between pieces | Pieces lost | Files exact | Bytes right | Bytes wrong | Files not listed |
|---|---|---|---|---|---|---|
| 16 – 256 KiB | other data | none | 41 of 41 | 100% | 0 | 0 |
| 16 – 256 KiB | nothing | none | 41 of 41 | 100% | 0 | 0 |
| 16 – 256 KiB | other data | 10% | 27 of 36 | 85.9% | 0 | 3 |
| 4 – 64 KiB | other data | none | 48 of 48 | 100% | 0 | 0 |
| 4 – 64 KiB | nothing | none | 48 of 48 | 100% | 0 | 0 |
| 4 – 64 KiB | other data | 10% | 17 of 43 | 66.2% | 0 | 4 |
| 4 – 64 KiB, 512-byte blocks | other data | none | 48 of 48 | 100% | 0 | 0 |

The log and the tar.gz were never joined to anything. With pieces lost, the bytes not
right are those of the lost pieces and everything after the first one lost in a file,
and those of files not listed: a file whose second piece is lost is left to PhotoRec,
which has its first. An image of 8 files takes 0.1 to 0.8 s, 1.3 s at most. Built with
AddressSanitizer and UBSan, the gzip tests and 12 images (pieces lost, and 512-byte
blocks) gave no errors.

**Limits.**
- Only gzip files with XML inside are joined. Text (logs, CSV, SQL dumps), tar archives
  and other content can't show a wrong piece as they unpack, so they are left to
  PhotoRec; whole ones it cut at the wrong size are listed at their own.
- Nothing carries a file on past a lost piece (see above): it is kept up to there.
- With blocks under 4 KiB, a piece shorter than 4 KiB is taken only when it ends the
  file: otherwise the check runs on into whatever follows it on the disk, and fails.
- A piece more than 4,096 blocks from where the file broke off (16 MiB with 4 KiB blocks,
  2 MiB with 512-byte blocks) isn't found.
- A file whose own text breaks XML's rules is followed only up to there.

## SQLite (R7)

Browsers keep their history, bookmarks and cookies in SQLite databases; so do chat and
mail apps, photo libraries and catalogues, and countless other apps on phones and
computers. A database is pages of one size (512 bytes to 64 KiB, 4 KiB by default),
page 1 starting with a 100-byte header that gives the page size and, since SQLite
3.7.0, the number of pages. Every other page is named by one page: a table's rows sit
in a tree of pages (B-tree) ordered by row number, each index in a tree ordered by its
keys, a row too long for its page carries on through a chain of overflow pages, and
pages freed by deleted rows go on the free list. Nothing in a database is a checksum.
PhotoRec takes the size from the header, so a database in pieces is listed whole, with
whatever lies after its first piece.

- **The catalogue.** The same read of the space notes every database header on a block,
  every page that looks like a table page by its first and last row numbers, every
  index page by its first and last keys, each block that may be an overflow page by the
  page it names next, and each that may be a free list page.
- **Laying it out.** Each database is laid out from its header, as far as the space it
  lies in goes. Then its pages are walked from the header: the schema on page 1 names
  each tree's first page, and each page names the pages below it and what they must
  hold. A table page must hold rows numbered between the two keys its parent gives it,
  in order; an index page, keys between its parent's (not ordered, as an app's own
  collation can sort them otherwise); an overflow page, the next page of its chain or
  the rest of the row; a free list page, free pages. The first page that isn't what it
  must be ends its piece.
- **The piece that carries it on.** Each page missing after a break is looked up by
  what it must hold: a table page by its row numbers among the table pages seen, an
  index page by its keys, an overflow page among the blocks that name the page after
  it (a chain SQLite writes runs page by page), a free list page by how many free pages
  it lists. A page whose rows start just after its lower bound and end at its upper
  bound is tried first. An inner page is looked up by the page its first entry names,
  whose last row is that entry's key. Pieces next to those either side are tried too.
  A place is taken when the pages it puts there check out, the inner ones with the
  pages they name, and when it beats every other place tried.
- **Pages over two blocks.** With pages bigger than a block, a page can be cut by a
  break. A short gap between two pieces is tried at each place the break can fall in it.
- **What isn't found.** A page that can't be found is left blank, and so are the pages
  only it named. Free list pages hold deleted rows nobody reads, so a database is whole
  without them.
- **Consistent.** A database whose pages are all there, each what the page naming it
  says, and whose every index holds the same rows as its table (as many, with the same
  row numbers) is called consistent. Others are listed with their pages left blank,
  flagged: some of their pages may come from another copy of the same database.
- **More than one database.** A consistent database keeps its pieces from the others.
  Those that aren't are laid out again once every consistent one has, so a piece goes to
  the database it fits, not to the first one that needed a page there.

**Copies, and checking row numbers.** Two copies of one database, before and after
rows were added, hold many pages alike, and many pages of one fit the other. With the
row counts alone checked, a copy put together from pieces of both could come out with
every page fitting and its index as long as its table, though three of its index pages
and its last table page were the other copy's: SQLite's own check finds rows missing
from the index. Each index entry ends with its row's number, so each index must now hold
exactly the row numbers of its table (compared as a sum of the numbers, each mixed).
Every copy put together that way is flagged.

**Inner pages.** In a tree three pages deep (1 KiB pages, a few hundred rows), the
inner pages couldn't be found: their bounds are open on one side (from the first row,
or to the last), and the 32 nearest table pages of both databases fit them. And once a
break cut the piece before an inner page, the leaves it named were let go, as nothing
named them any more. Looking up an inner page by the leaf its first entry names, and
letting a page tried after another only end the place tried there, not rule it out,
took 1 KiB pages from 17 of 48 exact to 43.

Measured on 4 KiB blocks, two layouts per database in each row (other data between the
pieces, or none), six seeds each, over 16 MiB of random bytes; each image takes well
under a second. "Every row" means SQLite reads back every row and finds nothing wrong,
with free pages left blank. "Flagged" means not called consistent.

| Databases | Pieces | Exact | Every row | Flagged | Not listed |
|---|---|---|---|---|---|
| One with 12 long rows (142 pages), one with an index (186) | 8 – 24 KiB | 24 of 24 | | 0 | 0 |
| the same | 4 – 12 KiB | 12 of 24 | | 11 | 1 |
| 1 KiB pages, trees three deep (304 and 268 pages) | 8 – 24 KiB | 20 of 24 | | 4 | 0 |
| the same | 4 – 12 KiB | 23 of 24 | | 1 | 0 |
| One with 600 rows deleted (pages on the free list), one with 30 long rows | 8 – 24 KiB | 0 | 12 | 12 | 0 |
| the same | 4 – 12 KiB | 0 | 10 | 14 | 0 |
| Two copies of one database, 100 rows apart | 8 – 24 KiB | 2 | | 22 | 0 |
| the same | 4 – 12 KiB | 0 | | 24 | 0 |
| 8 KiB pages (94), long rows and an index | 8 – 24 KiB | 0 | | 12 | 0 |
| the same | 4 – 12 KiB | 0 | | 9 | 3 |

None was called consistent wrongly. Of the database with 30 long rows, the pieces
holding only the last page of an overflow chain weren't found. The 8 KiB pages lie over
two blocks each, and a piece of an odd number of blocks holds the end of one page and the
start of the next, with no page whole to check it by. In pieces of whole pages (16, 32
or 48 KiB, 8 layouts), 1 came back exactly and the other 7 with one to three pages left
blank and nothing else wrong. Two databases with a piece of one lost (8 layouts): the
other came back exactly every time, and the damaged one with blanks where its piece was
and nothing from the other. Built with AddressSanitizer and UBSan, the database tests
gave no errors.

**Limits.**
- No join is proven: nothing in a database is a checksum. A consistent database is
  very likely right, not certainly. Check it in the app that uses it.
- A piece holding only the end of one page and the start of the next (pages bigger than
  a block) isn't found, nor is a piece holding only the last page of an overflow chain:
  nothing names where it lies.
- Copies of one database are flagged, not told apart.
- Rows deleted before the loss stay deleted: free list pages aren't looked for.
- Changes still in the write-ahead log beside the database (`-wal`) aren't in it.
- Databases from SQLite before 3.7.0 (no page count kept in the header), encrypted ones
  (no header to find) and ones over 256 MiB aren't rebuilt.

## 7z (R7)

7-Zip's own format, and the archive most people make with it. An archive starts with 32
bytes: a signature, then where its header lies, how long it is and the header's CRC-32.
The header, at the end (7-Zip packs it too, with LZMA and a CRC-32 of its own), lists the
archive's folders: where each one's packed stream lies, how it was packed (LZMA2 by
default, LZMA in older versions, often with the x86 filter BCJ for programs) and what it
unpacks to, with a CRC-32 for every file. A solid archive is one folder for all its
files; otherwise each file is its own.

- **The catalogue.** The same read of the space notes every signature header on a block,
  and every place that could be the start of a header.
- **The header.** It is looked for by its CRC-32 among those places that lie a whole
  number of blocks from the archive's start, the one right after it first. Its own
  packed stream is taken to lie just before it in the same piece.
- **Following a folder.** Each folder is unpacked from the start of its packed stream,
  through the pieces found so far, by a decoder written for this (`rebuild_lzma.c`)
  whose whole state can be copied, so a piece is tried from the state at the break, not
  from the start. LZMA2 comes in chunks of at most 64 KiB packed, each ending exactly
  where its header says with the range coder finished: data from the wrong place almost
  never passes that. Measured with text packed with 1 and 16 MiB dictionaries, even
  9.5 MB into a stream: about 95% of wrong data goes wrong within 1 KiB, 1 in 500 runs
  past 4 KiB, and none of about 7,700 tries passed a chunk's end. In a photo, wrong data
  runs 2 to 4 KiB, and the luckiest of the thousands tried at a break 10 to 16 KiB.
- **Taking a piece.** Where unpacking goes wrong, the break lies at a block a little
  before. The piece after it is the one with which unpacking reaches the next chunk's
  exact end (or the stream's end, where the archive ends): the piece the header lies in
  first, then blocks nearby, nearest first, up to 4,096 blocks each way. With LZMA,
  which has no chunks, a piece is taken once 16 KiB unpack after it without error, and
  what unpacked counts as checked only once 8 KiB more have, so a break just past it is
  still caught.
- **Two breaks in one chunk.** A piece that unpacks at least a block past the break
  (2 KiB of it checked) before going wrong may be right, with another break after it. The 8 that went
  farthest at a block are kept as guesses, each carried on from where it went wrong.
  Guesses are tried farthest ahead first, each set back at every join by as far as the
  wrong pieces tried at that block went by chance (the 8th farthest), plus 6 KiB, and
  12 KiB at least. So the right piece, which carries unpacking on to the next break,
  soon gets ahead of a wrong one that went far by luck. The blocks before the one where
  unpacking went wrong, as far back as wrong data ran there, count as soon as that one.
  Each break may try 64 MiB of packed data, each scan 16 GiB.
- **Data kept as it is.** LZMA2 keeps data that doesn't pack smaller as it is (a zip, a
  video or an already packed photo inside the archive). Unpacking checks nothing in it,
  so a break inside it shows only at the next chunk, and the piece taken there may be
  joined a block or more off. When a folder unpacks but a file's CRC-32 is wrong, each
  join inside such data is moved a block at a time across it and the folder unpacked
  again (64 times at most); the place where the most files check out is kept.
- **When nothing carries on.** A folder whose next piece can't be found is left blank
  from the block where it went wrong, and the folders after it are followed from where
  the header says they start. The archive is listed with how many of its files check
  out, which 7-Zip can still take out. Every join is proven when every file checks out,
  else likely.

**How it was tested.** Archives written by the tests' own 7z writer (read back with
`bsdtar`), packed with Python's LZMA: a solid one with a packed header (an XML report, a
log, an SVG drawing and a photo, 750 KB); the same with a folder for each file and its
header as it is; a program (synthetic x86 code with calls) and a README packed with BCJ
and LZMA2; text packed with LZMA, solid and not; and a 3 MB folder with a 16 MiB
dictionary. Cut into pieces of a whole number of blocks and shuffled over 16 MiB of
random data, with other data between pieces or none; 4 seeds each. "Exact" as for R5;
"wrong" is an archive listed as whole, or with a proven join, that isn't byte for byte
right.

**Results** (4 KiB blocks unless noted):

| Archives | Pieces | Exact | Wrong | Time per image |
|---|---|---|---|---|
| mixed (LZMA2, BCJ, a photo inside) | 16 – 64 KiB | 24 of 24 | 0 | 0.6 – 1.0 s |
| LZMA, text | 16 – 64 KiB | 16 of 16 | 0 | 0.1 s |
| 3 MB, 16 MiB dictionary | 16 – 128 KiB | 8 of 8 | 0 | 1.2 – 1.3 s |
| mixed | 8 – 24 KiB | 18 of 24 | 0 | 7 s |
| LZMA, text | 8 – 24 KiB | 12 of 16 | 0 | 4.4 s |
| mixed, 512-byte blocks | 8 – 64 KiB | 13 of 24 | 0 | 9 s |
| mixed, 512-byte blocks | 4 – 32 KiB | 6 of 24 | 0 | 11 s |

The others came back in part, saying how many of their files check out. With pieces
under a chunk, two breaks fall in one chunk, and among the thousands of pieces tried
there some unpack as far as the right one before going wrong, so only the CRC-32s at the
end could tell them apart. In a photo, wrong data unpacks so far that with 512-byte
blocks the break could lie at any of about 25 blocks, and the 64 MiB allowed runs out
first. Built with AddressSanitizer and UBSan, the 7z tests and five more layouts (small
pieces, 512-byte blocks, a lost piece, LZMA, the 3 MB archive) gave no reports from the
rebuild.

**Limits.**
- Breaks closer together than an LZMA2 chunk (64 KiB packed) are found only when each
  piece unpacks clearly farther than any wrong one.
- More than one break in a run of data kept as it is can't be placed: the CRC-32s
  settle one join at a time.
- LZMA (no chunks) with a photo or other data that hardly packs: wrong data unpacks 12
  to 15 KiB without error there, so the 16 KiB check can't tell.
- The header's own packed stream must lie in the piece the header ends in.
- Not followed: encrypted archives, PPMd, BZip2, Deflate and BCJ2 folders, dictionaries
  over 256 MiB. A folder stored as it is (Copy) is rebuilt only when it is whole.
- A piece more than 4,096 blocks from the break isn't found.

## RAR (R7)

WinRAR's format, in its two versions: RAR 4 (WinRAR 2.9 to 4) and RAR 5 (WinRAR 5 on). An
archive is a row of headers, each with its own CRC (RAR 5: a CRC-32 of the header; RAR 4:
the low 16 bits of one) and saying how much data follows it, then that data: a file's
packed data, then the next header, to an end header. A file's header holds the CRC-32 of
what the file unpacks to. An archive split into several files (a volume set:
`.part01.rar`, `.part02.rar`…) has the same layout in each part, and a file that goes on
into the next part is split there: each part of it but the last carries the CRC-32 of its
own packed data, the last part the whole file's. Only WinRAR's paid `rar` makes RAR files,
and Salvor never runs it: libarchive (BSD-2-Clause) unpacks them (RAR 2.0 to 3.x packing,
and RAR 5's), and its own test suite's archives are the test files.

PhotoRec carves a RAR archive from its signature back from the last usual end header in
what it read, and keeps nothing without one. So it never keeps a part of a volume set but
the last (theirs end differently), and an archive in pieces comes back with whatever lay
after its first piece.

- **The catalogue.** The same read of the space notes every signature on a block, and
  every file, service and end header wherever it lies. A header's layout is checked
  first (small numbers, and in RAR 5 the name ending exactly where the extra area
  starts), then its CRC, so random data costs little: candidate type bytes, with the
  bytes beside them as a header has them, are picked out 16 at a time with SSE2 where
  the processor has it.
- **Following an archive.** From its signature, header by header: while the next header
  checks out where the last piece puts it, the archive runs on unbroken.
- **Placing a break.** Where it doesn't, the piece that carries the archive on starts
  with a header from the catalogue that lies as far from a block boundary as the next
  header would unbroken; the 64 nearest are tried. The break lies at one of the blocks of
  the file's data before that header, tried from the last back: the one with which the
  file checks out. Data stored as it is is checked against its CRC-32; packed data is
  unpacked by libarchive to its CRC-32 and size. In RAR 5, packed data comes in blocks
  whose headers carry a checksum byte and a length, so only the places where those line
  up from the file's start to its end are unpacked. The part of a split file that goes on
  into the next part is checked by its own CRC-32. So each join is proven by the CRC-32
  of the file it falls in. One break is placed in each file's data, at most 512 MiB
  unpacked to place it and 16 GiB for all the archives of a scan.
- **Checking before listing.** A header found where the piece before puts it says
  nothing of the data before it: a lost piece's place can hold other data of the same
  length. So before an archive is listed, every file it keeps is checked against its
  CRC-32 (packed ones in one pass of libarchive, up to 64 GiB a scan), and the archive
  ends before the first that fails, with an end header written after it so it opens.
- **Cut short.** Where no piece carries an archive on, it ends before the file the break
  is in. A file whose data lies whole before the break (the break falling in the next
  header, or the piece after it left out) is kept when it checks out. libarchive reads a
  few bytes past a file's packed data before it says the file unpacks, so that check
  runs with the end header after the file, as the archive is saved.
- **Files nothing can check.** The last part of a split file, a file with only a BLAKE2
  hash (RAR 5 can keep that instead of a CRC-32), an encrypted file, and files packed by
  RAR 1.5 or with RAR 7's larger dictionaries, which libarchive doesn't unpack, are kept
  as they lie and counted (`unchecked`); the window says how many, and marks the archive.
- **Whole archives PhotoRec missed** (parts of a volume set, mostly) are listed at their
  real size.

**How it was tested.** 21 archives from libarchive's test suite (RAR 5: packed, solid,
many stored files, an ARM program, a Windows one, BLAKE2, encrypted, three parts of a
volume set; RAR 4: normal and best packing, LZSS blocks, a filter, encrypted, parts of two
volume sets), and RAR 5 and RAR 4 archives of stored files written byte by byte by the
tests (an XML report, a log, a photo, an empty file and a program; read back by `bsdtar`).
Cut into pieces of a whole number of blocks (512 bytes or 4 KiB) and shuffled over 16 MiB
of random data, with other data between pieces or none. Two sweeps, each image holding
four of libarchive's archives (not the encrypted or BLAKE2 ones) and one written here:

- **One break in each file:** a block boundary in the data of every file that can be
  checked, or every other one; 200 images.
- **Anywhere:** 1 to 6 block boundaries anywhere in each archive, and in one archive in
  five a piece left out; 400 images.

"Exact" is an archive listed to its end, byte for byte the original; "cut short" one
whose files kept are byte for byte the archive's start; "wrong" one that is neither. The
time is the whole scan of one 16 MiB image, PhotoRec's pass included.

| Sweep | Archives | Exact | Cut short | Whole, not rebuilt | Not listed | Wrong | Time per image |
|---|---|---|---|---|---|---|---|
| one break in each file | 811 | 806 (95 with a file nothing could check) | 0 | 5 | 0 | 0 | 0.07 s |
| anywhere | 1,753 | 387 (18 with a file nothing could check) | 380 (50) | 2 | 983 | 1 | 0.06 s |

The archives not listed broke in their first file, so nothing before the break could be
proven: twice in its data (706 of the 983), in a piece of its data that was left out
(195), or in a file nothing can check (82). The one wrong was an archive whose only differing bytes were in
the last part of a split file, which nothing can check: it said so (`unchecked: 1`), and
the window marks it. With every file checked, nothing came back wrong.

On a 2 GiB image read from memory, a list scan for RAR alone with rebuilding took 1.7 s
on random data (7z's: 0.9 s) and 1.1 s on text (0.8 s); picking out candidates a byte at
a time, as a build without SSE2 does, took 3.3 s on random data. Both lists of archives
were the same on 120 layouts. Built with AddressSanitizer and UBSan, the RAR tests and
121 layouts of both sweeps gave no reports.

**Limits.**
- One break in each file's data: a second one ends the archive before that file, and a
  break inside a header ends it before that header.
- Archives whose headers are encrypted aren't followed. Encrypted files, BLAKE2-only
  files, the last part of a split file, and RAR 1.5 or RAR 7 large-dictionary packing
  can't be checked, so a break in one isn't followed either.
- The piece that carries an archive on must begin with a header lying as far from a block
  boundary as the archive's own would: the 64 nearest such headers are tried.

## Other formats: what proves a join

| Formats | What proves a join | Joins shown as |
|---|---|---|
| JPEG | the picture keeps decoding across the break and its rows line up there (no sudden jump in colour); restart markers (`RST0`–`RST7`) continue in order when the camera writes them | likely |
| ZIP-based: docx, xlsx, pptx, odt, epub, jar, apk, zip | each entry's Deflate stream must keep decoding across the break, and the entry's CRC-32 must match once it ends; the central directory, if found, gives every entry's offset | proven, per entry |
| PDF | the cross-reference table gives each object's byte offset, and `N 0 obj` must be found exactly there; the object across the break must read right (syntax, Flate to its Adler-32, JPEG structure) | proven inside Flate streams, otherwise likely |
| MP4, MOV, 3GP | the index (`moov`), when it survives, gives every sample's offset and size; H.264/H.265 frames carry length fields that must add up to each sample's size | likely |
| AVI | RIFF chunk IDs and sizes; the `idx1` index at the end gives offsets | likely |
| PNG | CRC-32 on every chunk | proven |
| Ogg (Vorbis, Opus, Theora) | CRC-32 and a sequence number on every page | proven |
| FLAC | CRC-8 on every frame header, CRC-16 on every frame, frame numbers | proven |
| MP3 | frame headers that chain by their lengths, and the bit reservoir (each frame's sound data starts where the last one's ends); LAME's CRC-16 of all the sound, once the whole file is there | likely, proven once the whole file matches |
| MPEG-TS, M2TS | a 4-bit continuity counter per stream in every packet, and PCR timestamps | likely |
| SQLite | every page must be what the page naming it says (rows numbered between its parent's keys, an index's keys, the rest of a long row); each index must hold its table's row numbers | likely |
| gzip | what it unpacks to must keep reading as XML across the break, for 4 KiB of packed data; the CRC-32 at the member's end must match (other content isn't joined) | proven, once the whole file checks out; likely in a file that breaks off |
| 7z | LZMA2 must unpack to the exact end of its next chunk (LZMA: 16 KiB without error); the CRC-32 of every file must match | proven, once every file checks out; likely in an archive that doesn't |
| RAR | the next header, with its own CRC, a whole number of blocks on; the CRC-32 of the file across the break, unpacked by libarchive | proven, per file |
| everything else | no internal check (WAV and other raw audio, text, many proprietary formats) | not rebuilt: PhotoRec recovers each file's first piece, and Save leftover data (Expert) keeps the rest for manual work |

Order after M2b, most-lost first, each shipped with its own tests alongside M3–M6 so v1.0 has
all of them:

1. **R2** JPEG photos (PhotoRec's brute force tries a few pieces by trial; Salvor adds the
   catalogue, block alignment and the check that rows line up at each break): above.
2. **R3** documents: ZIP-based Office and OpenDocument files, and PDF (both above).
3. **R4** camera video: MP4, MOV, 3GP and AVI (above; rebuilding a lost index from a
   reference video comes with M2b's Fix a video file).
4. **R5** PNG, Ogg, FLAC and MP3 (above).
5. **R6** MPEG-TS and M2TS (above).
6. **R7** gzip, SQLite, 7z and RAR (above).

## TRIM check (M2)

Before a deep scan, sample a few thousand free blocks. If they all read back as zeros and the
drive reports TRIM support (Linux: `/sys/block/<dev>/queue/discard_max_bytes` above 0; Windows:
`IOCTL_STORAGE_QUERY_PROPERTY` with `StorageDeviceTrimProperty`), tell the user that deleted
files on this drive have most likely been erased already. Then point them to other copies:
backups, cloud sync, a NAS, or an editor's cache files. In that recovery, a video editor's
audio cache survived on the SSD after the video itself was gone.

## Tests

For each format: make files with the usual tools, write them into a test image in shuffled,
block-aligned pieces with some pieces overwritten, then delete them. Then:

- every unbroken chain is rebuilt byte for byte, and every missing part is reported;
- the output opens in the format's usual tools (ffprobe and frames at set times for video,
  `unzip -t` and LibreOffice for documents, image decoders for photos);
- no wrong joins across a large corpus of unrelated files on one image;
- deliberate copies of files that still exist are dropped;
- joins shown as "proven" always are: a test corrupts one byte across a break and expects the
  join to be refused.
