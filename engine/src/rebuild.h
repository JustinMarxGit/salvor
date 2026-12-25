/*
 * salvor-engine — Rebuild fragmented files (docs/research/rebuild-fragmented-files.md).
 *
 * A file in many pieces whose filesystem record is gone can't be undeleted, and a carver
 * copies its first piece and then whatever follows it on the disk. Formats that check
 * their own contents can do better: every piece of the file that survives is found by
 * the units it is made of, pieces still in one place form runs, and two runs are joined
 * only where the gap between them is a whole number of filesystem blocks and the format's
 * own checks agree. Matroska (MKV, WebM) is the first format: its Clusters carry a CRC-32,
 * so a join across a Cluster that was cut in two is proven.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_REBUILD_H
#define SALVOR_REBUILD_H

#include <stddef.h>
#include <stdint.h>
#include <time.h>

/* One piece of a rebuilt file: bytes at offset on the disk, or with offset REBUILD_BLANK,
   length spaces (a PDF's object that couldn't be found: the rest stay where the file's
   table says they are). */
typedef struct
{
  uint64_t offset;
  uint64_t length;
} rebuild_piece_t;

#define REBUILD_BLANK UINT64_MAX

/* A file put back together. */
typedef struct
{
  const char *ext;                  /* "mkv", "webm", "jpg", "docx", "zip"... */
  /* Videos: written first, the file's header, from its own first piece or borrowed
     from a file with the same tracks, made fit for what follows (size unknown, the
     duration it now has, no index pointing at what isn't there). Photos: none. */
  const unsigned char *head;
  size_t head_size;
  const char *header;               /* "own" or "borrowed" */
  const rebuild_piece_t *pieces;    /* then these, in order (then the tail) */
  unsigned int piece_count;
  uint64_t size;                    /* head, pieces and tail */
  unsigned int proven;              /* joins proven by the format's checksum */
  unsigned int likely;              /* joins that rest on block alignment and timing */
  double start;                     /* the first and last moments it has, in seconds */
  double end;
  double duration;                  /* what its own header said it was, or 0 */
  double picture;                   /* photos, PNG: how much of the picture it has, 0 to 1; sound: 1 to its end */
  time_t time;                      /* when it was made, from its own header, or 0 */
  /* Documents found only in part: written last, a new table of contents (central
     directory) for the entries it has, so it opens in the usual tools. */
  const unsigned char *tail;
  size_t tail_size;
  unsigned int parts;               /* documents: the entries (PDF: objects) it has */
  unsigned int parts_total;         /* and how many the file had, or 0 when that isn't known */
  uint64_t first_offset;            /* where it starts on the disk: its own header, or its first piece */
  unsigned int gaps;                /* Ogg, FLAC: lost pieces passed over (it plays with a gap) */
  unsigned int unchecked;           /* RAR: files it keeps that nothing could check against a CRC-32 */
} rebuild_file_t;

typedef struct
{
  /* Each file rebuilt; the file and what it points to last only for the call. */
  void (*file)(void *ctx, const rebuild_file_t *file);
  /* phase "rebuild" while the space is read (done and total in bytes), "joining" after. */
  void (*progress)(void *ctx, const char *phase, uint64_t done, uint64_t total);
  /* Non-zero to stop: what was found so far is still joined and listed. */
  int (*stop)(void *ctx);
  /* The size of the file the scan has listed of its own that starts at offset (at least
     1), or 0 when it has listed none there; NULL when it lists none. Documents found whole
     that it hasn't are listed too, and gzip files it listed at the wrong size. */
  uint64_t (*listed)(void *ctx, uint64_t offset);
  void *ctx;
} rebuild_out_t;

typedef struct
{
  uint64_t clusters;        /* whole Clusters found */
  uint64_t cut;             /* Clusters cut short where a piece ends */
  unsigned int headers;     /* file headers found */
  unsigned int runs;        /* pieces still in one place */
  unsigned int proven;      /* joins proven by checksum */
  unsigned int likely;      /* joins that rest on alignment and timing */
  unsigned int unjoined;    /* runs that end where nothing could be proven to follow */
  unsigned int files;       /* files rebuilt from joined pieces */
  unsigned int pieces;      /* long pieces joined to nothing, listed on their own */
  unsigned int short_pieces; /* pieces joined to nothing and under 10 seconds, not listed */
  unsigned int headerless;  /* chains with no header of their own and none to borrow */
  unsigned int copies;      /* chains that are copies of a reference file, dropped */
  int stopped;
} rebuild_stats_t;

/* Space to search: byte ranges on the disk, in order, start and end both included (as
   PhotoRec's alloc_data_t has them). */
typedef struct
{
  uint64_t start;
  uint64_t end;
} rebuild_range_t;

/* Reads n bytes at offset into buffer; returns the count read, or -1. */
typedef int (*rebuild_read_t)(void *source, void *buffer, unsigned int n, uint64_t offset);

/* Finds Matroska files in pieces in the ranges and rebuilds those it can join. Each run
   of whole Clusters joined to nothing, without a header of its own and at least 10 s
   long, is listed too (with joins 0): no carver has anything to start it from. block is
   the filesystem's block (cluster) size and origin where blocks are counted from (the
   partition's start). references: paths of working files from the same app or camera,
   NULL-terminated or NULL: their headers can be borrowed, and runs that are copies of
   them are dropped. 0, or -1 when it ran out of memory. */
int rebuild_matroska(rebuild_read_t read, void *source, uint64_t source_size,
    const rebuild_range_t *ranges, unsigned int range_count, unsigned int block, uint64_t origin,
    const char *const *references, const rebuild_out_t *out, rebuild_stats_t *stats);

/* What came of JPEG photos. */
typedef struct
{
  unsigned int headers;     /* photos found by their header */
  unsigned int whole;       /* whose data runs on unbroken to their end */
  unsigned int unsupported; /* progressive, or another kind this can't follow */
  unsigned int broken;      /* whose data breaks off before their end */
  unsigned int files;       /* of those, put back together to the end of the picture */
  unsigned int partial;     /* put back together as far as their pieces were found */
  unsigned int joins;       /* joins made, all likely */
  unsigned int orphans;     /* pieces of coded data no photo reached by itself */
  int stopped;
  int out_of_memory;
} rebuild_jpeg_stats_t;

/* What came of ZIP-based files: Office documents (docx, xlsx, pptx), OpenDocument,
   EPUB, JAR, APK and plain ZIP. */
typedef struct
{
  unsigned int starts;      /* files found by their first entry */
  unsigned int whole;       /* whose entries, table of contents and end lie unbroken */
  unsigned int broken;      /* in pieces, or cut short */
  unsigned int unsupported; /* whose entries are encrypted or packed in a way this can't check */
  unsigned int files;       /* of those, put back together to their end */
  unsigned int partial;     /* put back together as far as their pieces were found */
  unsigned int joins;       /* joins made, each proven by an entry's CRC-32 or the table of contents */
  unsigned int missed;      /* whole ones the scan hadn't listed, listed here */
  int stopped;
  int out_of_memory;
} rebuild_zip_stats_t;

/* What came of PDF documents. */
typedef struct
{
  unsigned int found;       /* files found by their header */
  unsigned int whole;       /* whose objects lie where their table says, unbroken */
  unsigned int broken;      /* in pieces, or cut short */
  unsigned int files;       /* of those, put back together with every object */
  unsigned int partial;     /* put back together with the objects found, the rest left blank */
  unsigned int joins;       /* joins made, each where an object reads right across it */
  unsigned int missed;      /* whole ones the scan hadn't listed, listed here */
  int stopped;
  int out_of_memory;
} rebuild_pdf_stats_t;

/* What came of camera and phone videos: MP4, MOV, 3GP and AVI. */
typedef struct
{
  unsigned int found;       /* files found by their header */
  unsigned int whole;       /* whose frames lie where their index says, unbroken */
  unsigned int broken;      /* in pieces, or cut short */
  unsigned int files;       /* of those, put back together with every frame */
  unsigned int partial;     /* put back together with the frames found, the rest left blank */
  unsigned int joins;       /* joins made, each where the next frames check out at their places */
  unsigned int missed;      /* whole ones the scan hadn't listed, listed here */
  int stopped;
  int out_of_memory;
} rebuild_movie_stats_t;

/* What came of PNG pictures (pngs), of Ogg, FLAC and MP3 files (sounds), and of MPEG
   transport streams: TV and camcorder recordings, .ts, .m2ts, .mts (recordings). */
typedef struct
{
  unsigned int found;       /* files found by their header */
  unsigned int whole;       /* whose units follow one another unbroken to their end (a
                               recording: until they stop, with nothing to carry them on) */
  unsigned int broken;      /* in pieces, or cut short */
  unsigned int files;       /* of those, put back together to their end */
  unsigned int partial;     /* put back together as far as their pieces were found, or with gaps */
  unsigned int joins;       /* joins made */
  unsigned int proven;      /* of those, proven by a checksum across the break */
  unsigned int gaps;        /* lost pieces passed over (Ogg, FLAC: they play with a gap) */
  unsigned int missed;      /* whole ones the scan hadn't listed, listed here */
  unsigned int unchecked;   /* RAR: files in those listed that nothing could check */
  int stopped;
  int out_of_memory;
} rebuild_chain_stats_t;

#define REBUILD_MATROSKA 1u
#define REBUILD_JPEG 2u
#define REBUILD_ZIP 4u
#define REBUILD_PDF 8u
#define REBUILD_MP4 16u
#define REBUILD_AVI 32u
#define REBUILD_PNG 64u
#define REBUILD_OGG 128u
#define REBUILD_FLAC 256u
#define REBUILD_MP3 512u
#define REBUILD_TS 1024u          /* transport streams of 188-byte packets (.ts, .m2t) */
#define REBUILD_M2TS 2048u        /* and of 192-byte ones (.m2ts, .mts, .tod) */
#define REBUILD_GZIP 4096u
#define REBUILD_SQLITE 8192u
#define REBUILD_7Z 16384u
#define REBUILD_RAR 32768u

typedef struct
{
  rebuild_stats_t videos;
  rebuild_jpeg_stats_t photos;
  rebuild_zip_stats_t documents;
  rebuild_pdf_stats_t pdfs;
  rebuild_movie_stats_t movies;
  rebuild_chain_stats_t pngs;
  rebuild_chain_stats_t sounds;
  rebuild_chain_stats_t recordings;
  rebuild_chain_stats_t archives;    /* gzip */
  rebuild_chain_stats_t databases;   /* SQLite */
  rebuild_chain_stats_t sevenz;      /* 7z */
  rebuild_chain_stats_t rars;        /* RAR */
} rebuild_results_t;

/* Matroska videos (as rebuild_matroska), JPEG photos and ZIP-based files (formats:
   REBUILD_ flags), with one read of the space.
   A photo whose data breaks off is followed where it does by the piece whose first rows
   meet the rows above them as smoothly as the photo's own rows meet each other, and
   clearly better than any other piece; photos whose data runs on to their end are
   PhotoRec's and aren't listed.
   A ZIP-based file in pieces is joined only where an entry's data then checks out
   against its CRC-32, or the file's table of contents (central directory) says which
   entry comes next; one found only in part gets a new table of contents for the entries
   it has. Files whose entries lie unbroken are PhotoRec's and aren't listed.
   A PDF in pieces is followed with its own table (cross-reference): each object where
   the table puts it, two pieces joined only where an object reads right across the
   break (its syntax, packed streams to their Adler-32, JPEG pictures to their coding);
   an object that can't be found is left blank, so the rest stay where the table says.
   A transport stream (a TV or camcorder recording) in pieces is joined only where the
   new piece's packets go on counting each of its streams from where the file left off
   and its times follow on, and no other piece does. It has no end of its own: one whose
   packets stop inside a block is whole; one that stops at a block boundary, with nothing
   found to carry it on, can have been cut short there and counts as rebuilt in part.
   progress phases: "rebuild" (the read), "joining" (videos, then photos), "photos"
   (following each photo from its header), "documents" (each ZIP-based file), "pdfs"
   (each PDF), "movies" (MP4, MOV, AVI), "pngs", "sounds" (Ogg, FLAC, MP3),
   "recordings" (transport streams), "archives" (gzip), "databases" (SQLite), "7z" and
   "rar".
   A 7z archive in pieces is followed from its start with the header at its end, found
   by its CRC-32: each folder unpacked through the pieces found, the piece after a break
   the one with which the unpacking checks out to the end of the next LZMA2 chunk past
   it, and the CRC-32 of every file proving it all. Archives packed in other ways
   (PPMd, BZip2, BCJ2, encrypted) aren't followed.
   A RAR archive (RAR 4 or RAR 5) in pieces is followed header by header from its
   signature. Where the next header isn't where the last piece puts it, the piece that
   carries it on is found by that header (found by its CRC while the space was read, as
   far from a block boundary as it would be unbroken), and the break is the block of the
   file's data before it with which the file checks out against its CRC-32: data kept as
   it is is checked here, packed data is unpacked by libarchive. One break is placed in
   each file's data; an archive that can't be followed to its end is kept up to the last
   file before the break, with an end-of-archive header after it. Encrypted archives,
   and files with only a BLAKE2 hash, aren't followed past a break.
   An SQLite database in pieces is laid out from its header page by page: a piece runs
   on until a page in it isn't what the page that names it says it must be (a table
   page holding rows numbered between two cells' keys, an index page, an overflow page
   carrying a long row on), and the piece that carries it on is the one whose pages are
   that, found by the rows they must hold among the table pages seen, or next to the
   piece before. Joins are likely; a piece that can't be found is left blank.
   Photos' and documents' pieces are looked for at piece_block (from piece_origin) when
   it isn't 0: a photo is judged a block at a time, and a sector is too little to judge
   by; a document's pieces are found faster at the drive's real blocks. */
int rebuild_files(rebuild_read_t read, void *source, uint64_t source_size,
    const rebuild_range_t *ranges, unsigned int range_count, unsigned int block, uint64_t origin,
    unsigned int piece_block, uint64_t piece_origin,
    const char *const *references, unsigned int formats, const rebuild_out_t *out,
    rebuild_results_t *results);

/* CRC-32 as zlib computes it (crc32(0, ...) starts it), and the CRC of two pieces
   joined, from each one's CRC and the second one's length (zlib's crc32_combine). */
uint32_t rebuild_crc32(uint32_t crc, const void *data, size_t len);
uint32_t rebuild_crc32_combine(uint32_t crc1, uint32_t crc2, uint64_t len2);

/* The version of libarchive, which unpacks RAR files ("3.8.11"), or "none" in a build without it: then a
   RAR archive's packed files can't be checked across a break. */
const char *rebuild_rar_library(void);

#endif
