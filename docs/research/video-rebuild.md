# Rebuilding fragmented and partly overwritten videos

Notes for Salvor's **Rebuild videos** feature (Deep scan tab, milestone M2b). The method comes
from a real recovery in December 2026: OBS recordings, deleted from a 10 TB NTFS hard drive,
where Recuva, winfr and DMDE found only the first piece of each file. It was done with one-off
scripts; Salvor makes it a feature.

## Why ordinary recovery fails on large recordings

- **Fragmentation.** A long recording on a busy drive is split into many pieces (in that case
  a ~200 GB recording was in about 400). The filesystem's record of where the pieces are (the
  NTFS MFT record, the FAT chain, the ext extent tree) is the first thing to be reused after a
  delete. Undelete tools need that record, and carvers start at a file header and copy forward,
  so both get the first piece and then unrelated data.
- **PhotoRec today.** Its Matroska carver (`file_mkv.c`) starts at the EBML header and copies the
  declared Segment size without looking inside, so a fragmented MKV comes out as its first piece
  plus whatever followed it on disk. Its MP4/MOV carver (`file_mov.c`) walks the atoms and can
  save the media data on its own when the index is lost (`mov/mdat`), but it doesn't join
  fragments either.
- **SSDs with TRIM.** The drive erases deleted blocks within seconds or minutes, and reads of
  erased blocks return zeros. In that recovery, all 256 GB of an NVMe drive's free space read
  back as zeros. Nothing can be recovered, so Salvor should say so before a long scan (see
  "TRIM check").

## Matroska (MKV, WebM): joins proven by checksum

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

### 1. Catalogue

Read the free space (the filesystem's allocation bitmap tells where it is; read the whole
partition if the filesystem is gone) in large blocks, carrying a few dozen bytes across each
block edge so nothing straddling one is missed. Record:

- every Cluster: disk offset, size, CRC-32, timestamp, and a short fingerprint;
- every EBML header with DocType `matroska`/`webm`, with its first MiB (Info, Tracks, Duration);
- every Cues element.

That recovery read 826 GB of free space in 89 minutes at about 170 MB/s with Python and numpy;
C reading sequentially should run at the drive's own speed. It found about 221,000 Clusters,
10 headers and no usable index.

### 2. Runs

Clusters are contiguous when the next one starts at `offset + 4 + vint_length(size) + size`.
Grouping them gives runs: pieces of a file that are still in one place (1,596 runs there).

### 3. Joins

A run usually ends partway through a Cluster, because the filesystem put the rest of the file
somewhere else. Run B continues run A only if all three tests pass:

- **Block alignment.** Filesystems move file data in whole blocks (4 KiB on NTFS by default),
  so the gap between two pieces of one file is a whole number of blocks:
  `(start_B − start_A_last − length_A_last) mod block_size == 0`, where `start_A_last` and
  `length_A_last` are the disk offset and full length of A's last (cut-off) Cluster and
  `start_B` is the disk offset of B's first whole Cluster. A wrong pair passes 1 time in 4,096.
- **Timestamps.** B's first Cluster is between 3 s before and 4 s after A's last one.
- **Checksum.** For each block-aligned point where A could have been cut, join the head of
  A's last Cluster to the tail just before B's first Cluster and check the Cluster's CRC-32.
  `crc32_combine` over precomputed prefix and suffix CRCs makes each candidate one pass instead
  of a recompute per cut point. A wrong join passes about 1 time in 4 billion.

In that recovery: 1,158 joins proven by checksum, 330 run ends with no aligned candidate (the
rest was overwritten), 108 candidates that failed the checksum. Before using it, the method was
run on a recording that still existed, and it found all 25 of its real break points to the
exact byte.

### 4. Recordings

Joined runs form chains. A chain whose timestamps run from 0 is the start of a recording; a
surviving header gives the recording's Duration and Tracks, which tells which chains belong
together. Chains that start later than 0 and have no header can still be rebuilt with a
borrowed header (step 6).

### 5. Copies of files that still exist

Copies and earlier versions of recordings that still exist on the drive look like valid
pieces. Compare each candidate's Clusters (timestamp, size, CRC-32) with the same timestamps
in the recordings the user marks as still present, and drop matches. That recovery found more
than 25 such copies, and caught a known copy when tested on purpose.

### 6. Rebuild

- **Header:** the recording's own, or one borrowed from a recording with identical Tracks
  (same app, same settings). Set the Segment size to unknown (`01 FF FF FF FF FF FF FF`) and
  rewrite Duration (a float, in timescale units) to the recording's length.
- **Body:** the runs in order, cut at the exact points the checksum test proved. Skip leading
  Clusters whose timestamps overlap the previous piece. Drop any Cluster whose CRC-32 fails.
- **End:** stop after the last Cluster whose CRC-32 is valid. A cut-off last Cluster made
  ffmpeg's demuxer read a bogus 3.2 GB sample, and the MP4 converted from it wouldn't play.
- **Gaps:** the Clusters keep their original timestamps, so players skip gaps and every
  surviving part stays at its original time.

### 7. Report

Per recording: recovered time ranges, missing ranges, number of pieces, and whether every join
was proven by checksum. That case ended with one 2 h 41 min recording complete apart from its
last ~5 s, and 84% of the part of another recording that was needed.

## Not in the first version

- **Matroska without CRC-32 elements** (for example mkvmerge's default output): the same
  chaining with alignment, timestamps and EBML structure only. Joins can't be proven, so they
  must be shown as "likely", never as proven.
- **MP4/MOV** (phones, cameras, drones): rebuild a lost index (`moov`) from the media data
  using a reference video from the same device, the way `untrunc` does. This also makes
  PhotoRec's `mov/mdat` pieces playable. Joining MP4 fragments has no checksum to lean on and
  needs codec-level checks: research first.
- **MPEG-TS/M2TS** (camcorders, TV recorders): 188- and 192-byte packets carry a continuity
  counter per stream and PCR timestamps, which can prove joins much like the CRC-32 does.

## TRIM check

Before a deep scan, sample a few thousand free blocks. If they all read back as zeros and the
drive reports TRIM support (Linux: `/sys/block/<dev>/queue/discard_max_bytes` above 0; Windows:
`IOCTL_STORAGE_QUERY_PROPERTY` with `StorageDeviceTrimProperty`), tell the user that deleted
files on this drive have most likely been erased already. Then point them to other copies:
backups, cloud sync, a NAS, or an editor's cache files. In that recovery, a video editor's
audio cache survived on the SSD after the video itself was gone.

## Tests

- Make MKVs with ffmpeg (CRC-32 on), write them into a test image in shuffled, block-aligned
  pieces with some pieces overwritten, then delete them. Every unbroken chain must be
  rebuilt with byte-identical Clusters, every missing range must be reported, and the output
  must decode (ffprobe, plus frames pulled at set times).
- No wrong joins across a large corpus of unrelated recordings on one image.
- The copy check must drop deliberate copies of recordings that still exist.
