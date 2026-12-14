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

/* One piece of a rebuilt file: bytes at offset on the disk. */
typedef struct
{
  uint64_t offset;
  uint64_t length;
} rebuild_piece_t;

/* A file put back together. */
typedef struct
{
  const char *ext;                  /* "mkv", "webm" or "jpg" */
  /* Videos: written first, the file's header, from its own first piece or borrowed
     from a file with the same tracks, made fit for what follows (size unknown, the
     duration it now has, no index pointing at what isn't there). Photos: none. */
  const unsigned char *head;
  size_t head_size;
  const char *header;               /* "own" or "borrowed" */
  const rebuild_piece_t *pieces;    /* then these, in order */
  unsigned int piece_count;
  uint64_t size;                    /* head and pieces */
  unsigned int proven;              /* joins proven by the format's checksum */
  unsigned int likely;              /* joins that rest on block alignment and timing */
  double start;                     /* the first and last moments it has, in seconds */
  double end;
  double duration;                  /* what its own header said it was, or 0 */
  double picture;                   /* photos: how much of the picture it has, 0 to 1 */
  time_t time;                      /* when it was made, from its own header, or 0 */
  uint64_t first_offset;            /* where it starts on the disk: its own header, or its first piece */
} rebuild_file_t;

typedef struct
{
  /* Each file rebuilt; the file and what it points to last only for the call. */
  void (*file)(void *ctx, const rebuild_file_t *file);
  /* phase "rebuild" while the space is read (done and total in bytes), "joining" after. */
  void (*progress)(void *ctx, const char *phase, uint64_t done, uint64_t total);
  /* Non-zero to stop: what was found so far is still joined and listed. */
  int (*stop)(void *ctx);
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

#define REBUILD_MATROSKA 1u
#define REBUILD_JPEG 2u

/* Matroska videos (as rebuild_matroska) and JPEG photos (formats: REBUILD_ flags), with
   one read of the space. A photo whose data breaks off is followed where it does by the
   piece whose first rows meet the rows above them as smoothly as the photo's own rows
   meet each other, and clearly better than any other piece; photos whose data runs on
   to their end are PhotoRec's and aren't listed. progress phases: "rebuild" (the read),
   "joining" (videos, then photos), "photos" (following each photo from its header).
   Photos' pieces are looked for at photo_block (from photo_origin) when it isn't 0: a
   photo is judged a block at a time, and a sector is too little to judge by. */
int rebuild_files(rebuild_read_t read, void *source, uint64_t source_size,
    const rebuild_range_t *ranges, unsigned int range_count, unsigned int block, uint64_t origin,
    unsigned int photo_block, uint64_t photo_origin,
    const char *const *references, unsigned int formats, const rebuild_out_t *out,
    rebuild_stats_t *stats, rebuild_jpeg_stats_t *jpeg_stats);

/* CRC-32 as zlib computes it (crc32(0, ...) starts it), and the CRC of two pieces
   joined, from each one's CRC and the second one's length (zlib's crc32_combine). */
uint32_t rebuild_crc32(uint32_t crc, const void *data, size_t len);
uint32_t rebuild_crc32_combine(uint32_t crc1, uint32_t crc2, uint64_t len2);

#endif
