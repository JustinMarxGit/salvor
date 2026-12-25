/*
 * salvor-engine — Rebuild fragmented files: what the format plug-ins share.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_REBUILD_INT_H
#define SALVOR_REBUILD_INT_H

#include <stdint.h>
#include <stdlib.h>
#include "rebuild.h"

/* How much is read at a time while the space is catalogued. */
#define REBUILD_CHUNK (8u << 20)

typedef struct
{
  rebuild_read_t read;
  void *source;
  uint64_t size;
} reader_t;

/* n bytes at offset, fewer at the end of the source: the count read, or -1. */
static inline int read_at(const reader_t *r, void *buffer, const unsigned int n, const uint64_t offset)
{
  if(offset >= r->size)
    return 0;
  return r->read(r->source, buffer, offset + n > r->size ? (unsigned int)(r->size - offset) : n, offset);
}

typedef struct
{
  unsigned char *p;
  size_t room;
} buf_t;

static inline unsigned char *room_for(buf_t *b, const size_t n)
{
  if(n > b->room)
  {
    unsigned char *p = realloc(b->p, n);
    if(p == NULL)
      return NULL;
    b->p = p;
    b->room = n;
  }
  return b->p;
}

/* x mod m for a signed x, from 0 to m-1. */
static inline uint64_t mod_of(const int64_t x, const uint64_t m)
{
  const int64_t r = x % (int64_t)m;
  return (uint64_t)(r < 0 ? r + (int64_t)m : r);
}

/* Another format's look at the space while Matroska's catalogue reads it, so it is read
   once for every format. Each chunk as it is read: n bytes at offset, all inside the
   range that ends (exclusive) at range_end. Chunks come in order; they can overlap by
   a few bytes, and can skip what lies inside a Matroska Cluster (never anything else's). */
typedef struct
{
  void (*chunk)(void *ctx, const unsigned char *p, size_t n, uint64_t offset, uint64_t range_end);
  void *ctx;
} rebuild_watch_t;

/* Matroska, with another format watching its pass over the space (watch may be NULL);
   with mkv 0 the space is only read for the watcher. */
int rebuild_matroska_with(rebuild_read_t read, void *source, uint64_t source_size,
    const rebuild_range_t *ranges, unsigned int range_count, unsigned int block, uint64_t origin,
    const char *const *references, int mkv, const rebuild_watch_t *watch,
    const rebuild_out_t *out, rebuild_stats_t *stats);

/* The format plug-ins that watch the one read of the space (rebuild_files.c): each is
   made, sees every chunk, then finishes (lists what it rebuilt) and is freed. */
typedef struct jpeg_ctx jpeg_ctx_t;
jpeg_ctx_t *jpeg_new(const reader_t *disk, const rebuild_range_t *ranges, unsigned int range_count,
    unsigned int block, uint64_t origin);
void jpeg_chunk(void *ctx, const unsigned char *p, size_t n, uint64_t offset, uint64_t range_end);
int jpeg_finish(jpeg_ctx_t *jc, const rebuild_out_t *out, rebuild_jpeg_stats_t *stats);
/* 1 when it ran out of memory while it watched */
int jpeg_no_memory(const jpeg_ctx_t *jc);
void jpeg_free(jpeg_ctx_t *jc);

/* ZIP-based files and gzip files (formats: REBUILD_ZIP, REBUILD_GZIP) */
typedef struct zip_ctx zip_ctx_t;
zip_ctx_t *zip_new(const reader_t *disk, const rebuild_range_t *ranges, unsigned int range_count,
    unsigned int block, uint64_t origin, unsigned int formats);
void zip_chunk(void *ctx, const unsigned char *p, size_t n, uint64_t offset, uint64_t range_end);
int zip_finish(zip_ctx_t *zc, const rebuild_out_t *out, rebuild_zip_stats_t *stats, rebuild_chain_stats_t *archives);
int zip_no_memory(const zip_ctx_t *zc);
void zip_free(zip_ctx_t *zc);

typedef struct pdf_ctx pdf_ctx_t;
pdf_ctx_t *pdf_new(const reader_t *disk, const rebuild_range_t *ranges, unsigned int range_count,
    unsigned int block, uint64_t origin);
void pdf_chunk(void *ctx, const unsigned char *p, size_t n, uint64_t offset, uint64_t range_end);
int pdf_finish(pdf_ctx_t *pc, const rebuild_out_t *out, rebuild_pdf_stats_t *stats);
int pdf_no_memory(const pdf_ctx_t *pc);
void pdf_free(pdf_ctx_t *pc);

typedef struct movie_ctx movie_ctx_t;
movie_ctx_t *movie_new(const reader_t *disk, const rebuild_range_t *ranges, unsigned int range_count,
    unsigned int block, uint64_t origin, unsigned int formats);
void movie_chunk(void *ctx, const unsigned char *p, size_t n, uint64_t offset, uint64_t range_end);
int movie_finish(movie_ctx_t *mc, const rebuild_out_t *out, rebuild_movie_stats_t *stats);
int movie_no_memory(const movie_ctx_t *mc);
void movie_free(movie_ctx_t *mc);

/* PNG, Ogg, FLAC, MP3 and transport streams (formats: REBUILD_ flags), followed unit by unit
   (rebuild_chain.c) */
typedef struct chain_ctx chain_ctx_t;
chain_ctx_t *chain_new(const reader_t *disk, const rebuild_range_t *ranges, unsigned int range_count,
    unsigned int block, uint64_t origin, unsigned int formats);
void chain_chunk(void *ctx, const unsigned char *p, size_t n, uint64_t offset, uint64_t range_end);
int chain_finish(chain_ctx_t *cc, const rebuild_out_t *out, rebuild_chain_stats_t *pngs, rebuild_chain_stats_t *sounds,
    rebuild_chain_stats_t *recordings);
int chain_no_memory(const chain_ctx_t *cc);
void chain_free(chain_ctx_t *cc);

/* SQLite databases (rebuild_sqlite.c) */
typedef struct sqlite_ctx sqlite_ctx_t;
sqlite_ctx_t *sqlite_new(const reader_t *disk, const rebuild_range_t *ranges, unsigned int range_count,
    unsigned int block, uint64_t origin);
void sqlite_chunk(void *ctx, const unsigned char *p, size_t n, uint64_t offset, uint64_t range_end);
int sqlite_finish(sqlite_ctx_t *sc, const rebuild_out_t *out, rebuild_chain_stats_t *stats);
int sqlite_no_memory(const sqlite_ctx_t *sc);
void sqlite_free(sqlite_ctx_t *sc);

/* 7z archives (rebuild_7z.c); before: gzip files already counted under "archives" */
typedef struct sevenz_ctx sevenz_ctx_t;
sevenz_ctx_t *sevenz_new(const reader_t *disk, const rebuild_range_t *ranges, unsigned int range_count,
    unsigned int block, uint64_t origin);
void sevenz_chunk(void *ctx, const unsigned char *p, size_t n, uint64_t offset, uint64_t range_end);
int sevenz_finish(sevenz_ctx_t *sc, const rebuild_out_t *out, rebuild_chain_stats_t *stats);
int sevenz_no_memory(const sevenz_ctx_t *sc);
void sevenz_free(sevenz_ctx_t *sc);

/* RAR archives, RAR 4 and RAR 5 (rebuild_rar.c) */
typedef struct rar_ctx rar_ctx_t;
rar_ctx_t *rar_new(const reader_t *disk, const rebuild_range_t *ranges, unsigned int range_count,
    unsigned int block, uint64_t origin);
void rar_chunk(void *ctx, const unsigned char *p, size_t n, uint64_t offset, uint64_t range_end);
int rar_finish(rar_ctx_t *rc, const rebuild_out_t *out, rebuild_chain_stats_t *stats);
int rar_no_memory(const rar_ctx_t *rc);
void rar_free(rar_ctx_t *rc);

#endif
