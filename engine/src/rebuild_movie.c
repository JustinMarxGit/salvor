/*
 * salvor-engine — Rebuild fragmented files: camera and phone videos (MP4, MOV, 3GP, AVI).
 *
 * These files keep an index of where every frame of every track lies: an MP4's or MOV's
 * moov box (usually at the end, after the data), an AVI's idx1 chunk (at the end too).
 * The one read of the space (rebuild_files.c) catalogues every file header at a block,
 * every index, and every place a frame could start (a run of H.264 or HEVC units, each
 * with its length before it; a ProRes frame; a JPEG; an AVI chunk header). A video
 * that lies whole is left to PhotoRec. Any other is followed from its header with its
 * own index: each frame must start where the index puts it and check out there (its
 * units' lengths add up to exactly the frame's size; an AVI chunk header names its
 * stream and size). Where a frame doesn't, the file broke since the last one that did,
 * and the piece that carries it on is the one where the next frames check out at their
 * places. The break lies at a block boundary between the two; where it falls exactly
 * is told, when it can be, by what can't be inside a frame (H.264 and HEVC escape any
 * 00 00 00, 00 00 01 or 00 00 02 in their data), else it is a guess within one frame.
 * There are no checksums: every join is likely, never proven. A part that can't be
 * found is left blank, so every frame after it stays where the index says.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define _FILE_OFFSET_BITS 64
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "rebuild_int.h"

#ifdef MOVIE_DEBUG
#define DBG(...) fprintf(stderr, __VA_ARGS__)
#else
#define DBG(...) do { } while(0)
#endif

#define HOLE UINT64_MAX
#define STARTS_MAX (12u << 20)     /* frame starts catalogued */
#define INDEX_MAX (64u << 20)      /* an index (moov, idx1) read whole */
#define HEAD_READ (64u << 10)      /* read of a file's first piece for its layout */
#define ANCHORS_MAX (8u << 20)     /* frames in one file's index */
#define INDEXES_TRIED 64           /* indexes tried for one file */
#define LOOK 16                    /* frames looked up past a break for the piece that carries on */
#define RUN_CHECK 8                /* frames a piece that carries on must check out for */
#define CANDS_MAX 64               /* pieces tried at one break */
#define TESTS_MAX 4096             /* break places tried for one join */
#define WINDOW_MAX (8u << 20)      /* bytes read on each side of a break to place it */
#define ALONE_MAX 2048             /* frames looked up one by one after a lost piece */
#define WHOLE_SAMPLE 64
#define FILE_BUDGET (1ull << 20)   /* frame checks for one file */
#define CACHE_SIZE 8192u

/* kinds of frame start, in the catalogue's len (top two bits) and in an anchor */
enum { S_NAL = 0, S_PRORES = 1, S_JPEG = 2, S_AVI = 3 };
#define LEN_MASK 0x3FFFFFFFu

/* ======================================================================================
   The catalogue.
   ====================================================================================== */

typedef struct
{
  uint64_t at;              /* on the disk: the box's size field, or "idx1" */
  uint64_t size;            /* the whole box or chunk, header included */
} mindex_t;

typedef struct
{
  uint64_t start;
  uint64_t end;
  uint64_t owner;
} mclaim_t;

struct movie_ctx
{
  reader_t disk;
  const rebuild_range_t *ranges;
  unsigned int range_count;
  unsigned int block;
  uint64_t origin;
  unsigned int formats;     /* REBUILD_MP4, REBUILD_AVI */
  uint64_t *heads;          /* MP4 and MOV: ftyp at a block */
  size_t head_count;
  size_t head_room;
  uint64_t *avi_heads;      /* RIFF AVI at a block */
  size_t avi_count;
  size_t avi_room;
  mindex_t *moovs;
  size_t moov_count;
  size_t moov_room;
  mindex_t *idx1s;
  size_t idx1_count;
  size_t idx1_room;
  uint64_t *st_at;          /* frame starts, by place on the disk */
  uint32_t *st_len;         /* kind << 30 | length the start gives (0: none) */
  size_t st_count;
  size_t st_room;
  uint32_t *st_idx;         /* frame starts by their place in a block, then on the disk */
  mclaim_t *claims;
  size_t claim_count;
  size_t claim_room;
  uint64_t scanned_to;
  uint64_t checks;          /* frame checks spent on the file being rebuilt */
  uint64_t wrong_at;        /* the last frame check that failed: the last byte of what
                               read wrong */
  int no_memory;
  int full;                 /* stopped cataloguing frame starts: too many */
  /* reading */
  uint64_t cache_at;
  unsigned int cache_n;
  unsigned char cache[CACHE_SIZE];
  unsigned char *win[2];    /* the two sides of a break */
  unsigned char *mask[2];
  size_t win_room;
  unsigned int *viol[2];    /* escapes broken, per block of the window */
  size_t viol_room;
};

static int grow(void **v, size_t *room, const size_t count, const size_t size)
{
  if(count < *room)
    return 0;
  {
    const size_t more = *room ? *room * 2 : 256;
    void *p = realloc(*v, more * size);
    if(p == NULL)
      return -1;
    *v = p;
    *room = more;
  }
  return 0;
}

static uint32_t be32(const unsigned char *p)
{
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint64_t be64(const unsigned char *p)
{
  return (uint64_t)be32(p) << 32 | be32(p + 4);
}

static uint32_t le32(const unsigned char *p)
{
  return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}

static uint32_t res_of(const movie_ctx_t *mc, const uint64_t x)
{
  return (uint32_t)mod_of((int64_t)(x - mc->origin), mc->block);
}

/* ---- the space: its ranges, and what files have claimed --------------------------------- */

static const rebuild_range_t *range_of(const movie_ctx_t *mc, const uint64_t off)
{
  unsigned int a = 0;
  unsigned int b = mc->range_count;
  while(a < b)
  {
    const unsigned int m = (a + b) / 2;
    if(mc->ranges[m].end < off)
      a = m + 1;
    else
      b = m;
  }
  return a < mc->range_count && mc->ranges[a].start <= off ? &mc->ranges[a] : NULL;
}

static size_t claim_after(const movie_ctx_t *mc, const uint64_t off)
{
  size_t a = 0;
  size_t b = mc->claim_count;
  while(a < b)
  {
    const size_t m = (a + b) / 2;
    if(mc->claims[m].end <= off)
      a = m + 1;
    else
      b = m;
  }
  return a;
}

/* How many bytes from off a file owned by owner may use. */
static uint64_t usable(const movie_ctx_t *mc, const uint64_t off, const uint64_t owner)
{
  const rebuild_range_t *r = off == HOLE ? NULL : range_of(mc, off);
  uint64_t end;
  size_t k;
  if(r == NULL)
    return 0;
  end = r->end + 1;
  for(k = claim_after(mc, off); k < mc->claim_count && mc->claims[k].start < end; k++)
    if(mc->claims[k].owner != owner)
    {
      if(mc->claims[k].start <= off)
        return 0;
      end = mc->claims[k].start;
      break;
    }
  return end - off;
}

/* How many bytes before off (off itself usable) a file owned by owner may use. */
static uint64_t usable_before(const movie_ctx_t *mc, const uint64_t off, const uint64_t owner)
{
  const rebuild_range_t *r = off == HOLE ? NULL : range_of(mc, off);
  uint64_t start;
  size_t k;
  if(r == NULL)
    return 0;
  start = r->start;
  for(k = claim_after(mc, start); k < mc->claim_count && mc->claims[k].start <= off; k++)
    if(mc->claims[k].owner != owner)
    {
      if(mc->claims[k].end > off)
        return 0;
      start = mc->claims[k].end;
    }
  return off - start;
}

static int is_claimed(const movie_ctx_t *mc, const uint64_t off)
{
  const size_t k = claim_after(mc, off);
  return k < mc->claim_count && mc->claims[k].start <= off;
}

static int claim(movie_ctx_t *mc, const uint64_t start, const uint64_t end, const uint64_t owner)
{
  size_t k;
  if(end <= start)
    return 0;
  if(grow((void **)&mc->claims, &mc->claim_room, mc->claim_count, sizeof(mclaim_t)) < 0)
    return -1;
  k = claim_after(mc, start);
  memmove(&mc->claims[k + 1], &mc->claims[k], (mc->claim_count - k) * sizeof(mclaim_t));
  mc->claims[k].start = start;
  mc->claims[k].end = end;
  mc->claims[k].owner = owner;
  mc->claim_count++;
  return 0;
}

static void unclaim(movie_ctx_t *mc, const uint64_t owner)
{
  size_t i;
  size_t k = 0;
  for(i = 0; i < mc->claim_count; i++)
    if(mc->claims[i].owner != owner)
      mc->claims[k++] = mc->claims[i];
  mc->claim_count = k;
}

/* ---- watching the read of the space ---------------------------------------------------- */

static void seen_start(movie_ctx_t *mc, const uint64_t at, const uint32_t len, const unsigned int kind)
{
  if(mc->full)
    return;
  if(mc->st_count >= STARTS_MAX)
  {
    mc->full = 1;
    return;
  }
  if(mc->st_count >= mc->st_room)
  {
    const size_t more = mc->st_room ? mc->st_room * 2 : 4096;
    uint64_t *a = realloc(mc->st_at, more * sizeof(uint64_t));
    uint32_t *l;
    if(a == NULL)
    {
      mc->no_memory = 1;
      return;
    }
    mc->st_at = a;
    l = realloc(mc->st_len, more * sizeof(uint32_t));
    if(l == NULL)
    {
      mc->no_memory = 1;
      return;
    }
    mc->st_len = l;
    mc->st_room = more;
  }
  mc->st_at[mc->st_count] = at;
  mc->st_len[mc->st_count] = (uint32_t)kind << 30 | (len & LEN_MASK);
  mc->st_count++;
}

/* An H.264 unit that can begin a frame, its length L before it: access unit delimiter,
   SEI, parameter sets, or a slice whose first macroblock is the picture's first. */
static int starts_avc(const unsigned char *q, const uint32_t len)
{
  const unsigned int h = q[4];
  const unsigned int type = h & 31;
  const unsigned int nri = h >> 5 & 3;
  if(h & 0x80)
    return 0;
  switch(type)
  {
    case 1:
      return len >= 2 && (q[5] & 0x80);
    case 5:
      return nri != 0 && len >= 2 && (q[5] & 0x80);
    case 6:
      return nri == 0 && len < 65536;
    case 7:
    case 8:
      return nri != 0 && len < 1024;
    case 9:
      return nri == 0 && len == 2;
    default:
      return 0;
  }
}

/* The same for HEVC: two bytes of header, layer 0. */
static int starts_hevc(const unsigned char *q, const uint32_t len)
{
  const unsigned int h = q[4];
  const unsigned int type = h >> 1;
  if((h & 0x81) != 0 || q[5] < 1 || q[5] > 7)
    return 0;
  if(type <= 9 || (type >= 16 && type <= 21))
    return len >= 3 && (q[6] & 0x80);
  if(type >= 32 && type <= 34)
    return len < 1024;
  if(type == 35)
    return len == 3;
  if(type == 39 || type == 40)
    return len < 65536;
  return 0;
}

static int is_brand_video(const unsigned char *brand)
{
  static const char *const not_video[] = { "heic", "heix", "mif1", "msf1", "avif", "avis", "jp2 ", "crx ",
    "M4A ", "M4B ", "M4P ", "jpx ", "jpm ", "mjp2", NULL };
  unsigned int i;
  for(i = 0; not_video[i] != NULL; i++)
    if(memcmp(brand, not_video[i], 4) == 0)
      return 0;
  for(i = 0; i < 4; i++)
    if(brand[i] < 0x20 || brand[i] > 0x7E)
      return 0;
  return 1;
}

static int is_fourcc_char(const int c)
{
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ';
}

static void add_u64(movie_ctx_t *mc, uint64_t **v, size_t *count, size_t *room, const uint64_t x)
{
  if(grow((void **)v, room, *count, sizeof(uint64_t)) < 0)
    mc->no_memory = 1;
  else
    (*v)[(*count)++] = x;
}

static void add_index(movie_ctx_t *mc, mindex_t **v, size_t *count, size_t *room, const uint64_t at,
    const uint64_t size)
{
  if(grow((void **)v, room, *count, sizeof(mindex_t)) < 0)
    mc->no_memory = 1;
  else
  {
    (*v)[*count].at = at;
    (*v)[*count].size = size;
    (*count)++;
  }
}

void movie_chunk(void *ctx, const unsigned char *p, const size_t n, const uint64_t offset, const uint64_t range_end)
{
  movie_ctx_t *mc = (movie_ctx_t *)ctx;
  const size_t from = offset < mc->scanned_to ? (size_t)(mc->scanned_to - offset) : 0;
  const int mp4 = (mc->formats & REBUILD_MP4) != 0;
  const int avi = (mc->formats & REBUILD_AVI) != 0;
  size_t i;
  uint64_t at;
  (void)range_end;
  if(mc->no_memory || from >= n)
  {
    if(offset + n > mc->scanned_to)
      mc->scanned_to = offset + n;
    return;
  }
  /* a file's header, at a block */
  at = offset + from;
  if(res_of(mc, at) != 0)
    at += mc->block - res_of(mc, at);
  for(; at + 12 <= offset + n && !mc->no_memory; at += mc->block)
  {
    const unsigned char *q = p + (at - offset);
    if(mp4 && memcmp(q + 4, "ftyp", 4) == 0 && be32(q) >= 12 && be32(q) <= 4096 && is_brand_video(q + 8))
      add_u64(mc, &mc->heads, &mc->head_count, &mc->head_room, at);
    else if(avi && memcmp(q, "RIFF", 4) == 0 && memcmp(q + 8, "AVI ", 4) == 0)
      add_u64(mc, &mc->avi_heads, &mc->avi_count, &mc->avi_room, at);
  }
  if(mp4)
  {
    /* H.264 and HEVC units that can begin a frame: a 4-byte length, then the unit's
       header. Runs of zeros are passed over: a length is at least 2. */
    for(i = from; i + 7 <= n && !mc->no_memory;)
    {
      const unsigned char *f = memchr(p + i, 0, n - 6 - i);
      size_t k;
      uint32_t len;
      if(f == NULL)
        break;
      k = (size_t)(f - p);
      if(p[k + 1] > 0x3F)
      {
        i = k + 1;
        continue;
      }
      if(p[k + 1] == 0 && p[k + 2] == 0 && p[k + 3] == 0)
      {
        size_t j = k + 4;
        while(j < n && p[j] == 0)
          j++;
        i = j - 3 > k + 1 ? j - 3 : k + 1;
        continue;
      }
      len = be32(p + k);
      if(starts_avc(p + k, len) || starts_hevc(p + k, len))
        seen_start(mc, offset + k, len, S_NAL);
      i = k + 1;
    }
    /* moov boxes, wherever they lie */
    for(i = from; i + 12 <= n && !mc->no_memory;)
    {
      const unsigned char *f = memchr(p + i, 'm', n - 11 - i);
      size_t k;
      if(f == NULL)
        break;
      k = (size_t)(f - p);
      i = k + 1;
      if(k < 4 || memcmp(f, "moov", 4) != 0)
        continue;
      {
        const uint32_t size = be32(f - 4);
        const uint32_t child = be32(f + 4);
        if(size < 64 || size > INDEX_MAX || child < 8 || child > size - 8 || !is_fourcc_char(f[8])
            || !is_fourcc_char(f[9]) || !is_fourcc_char(f[10]) || !is_fourcc_char(f[11]))
          continue;
        add_index(mc, &mc->moovs, &mc->moov_count, &mc->moov_room, offset + k - 4, size);
      }
    }
    /* JPEG frames (Motion JPEG) */
    for(i = from; i + 4 <= n && !mc->no_memory;)
    {
      const unsigned char *f = memchr(p + i, 0xFF, n - 3 - i);
      size_t k;
      if(f == NULL)
        break;
      k = (size_t)(f - p);
      i = k + 1;
      if(f[1] == 0xD8 && f[2] == 0xFF && ((f[3] >= 0xE0 && f[3] <= 0xEF) || f[3] == 0xDB || f[3] == 0xC0
            || f[3] == 0xC4 || f[3] == 0xDD || f[3] == 0xFE))
        seen_start(mc, offset + k, 0, S_JPEG);
    }
  }
  /* "icpf" (a ProRes frame, after its size) and "idx1" (an AVI's index) */
  for(i = from; i + 8 <= n && !mc->no_memory;)
  {
    const unsigned char *f = memchr(p + i, 'i', n - 7 - i);
    size_t k;
    if(f == NULL)
      break;
    k = (size_t)(f - p);
    i = k + 1;
    if(mp4 && k >= 4 && memcmp(f, "icpf", 4) == 0)
    {
      const uint32_t size = be32(f - 4);
      if(size >= 64 && size <= LEN_MASK)
        seen_start(mc, offset + k - 4, size, S_PRORES);
    }
    else if(avi && memcmp(f, "idx1", 4) == 0)
    {
      const uint32_t size = le32(f + 4);
      if(size >= 16 && size % 16 == 0 && size <= INDEX_MAX)
        add_index(mc, &mc->idx1s, &mc->idx1_count, &mc->idx1_room, offset + k, (uint64_t)size + 8);
    }
  }
  /* AVI chunks: "00dc", "01wb"... and its size */
  if(avi)
    for(i = from; i + 8 <= n && !mc->no_memory;)
    {
      const unsigned char *f = memchr(p + i, '0', n - 7 - i);
      size_t k;
      if(f == NULL)
        break;
      k = (size_t)(f - p);
      i = k + 1;
      if(f[1] < '0' || f[1] > '9')
        continue;
      if((f[2] == 'd' && (f[3] == 'c' || f[3] == 'b')) || (f[2] == 'w' && f[3] == 'b')
          || (f[2] == 't' && f[3] == 'x') || (f[2] == 'p' && f[3] == 'c'))
      {
        const uint32_t size = le32(f + 4);
        if(size <= (64u << 20))
          seen_start(mc, offset + k, size, S_AVI);
      }
    }
  if(offset + n > mc->scanned_to)
    mc->scanned_to = offset + n;
}

static int by_u64(const void *a, const void *b)
{
  const uint64_t x = *(const uint64_t *)a;
  const uint64_t y = *(const uint64_t *)b;
  return x < y ? -1 : x > y;
}

static int by_index(const void *a, const void *b)
{
  const mindex_t *x = (const mindex_t *)a;
  const mindex_t *y = (const mindex_t *)b;
  return x->at < y->at ? -1 : x->at > y->at;
}

static movie_ctx_t *sort_ctx;   /* for qsort's comparators of the frame starts */

static int by_res(const void *a, const void *b)
{
  const uint32_t x = *(const uint32_t *)a;
  const uint32_t y = *(const uint32_t *)b;
  const uint32_t rx = res_of(sort_ctx, sort_ctx->st_at[x]);
  const uint32_t ry = res_of(sort_ctx, sort_ctx->st_at[y]);
  if(rx != ry)
    return rx < ry ? -1 : 1;
  return x < y ? -1 : x > y;
}

typedef struct
{
  uint64_t at;
  uint32_t len;
} mstart_t;

static int by_start(const void *a, const void *b)
{
  const mstart_t *x = (const mstart_t *)a;
  const mstart_t *y = (const mstart_t *)b;
  if(x->at != y->at)
    return x->at < y->at ? -1 : 1;
  return x->len < y->len ? -1 : x->len > y->len;
}

/* Frame starts in disk order without repeats, and by their place in a block. */
static int sort_starts(movie_ctx_t *mc)
{
  mstart_t *v = malloc((mc->st_count + 1) * sizeof(mstart_t));
  size_t i;
  size_t k = 0;
  if(v == NULL)
    return -1;
  for(i = 0; i < mc->st_count; i++)
  {
    v[i].at = mc->st_at[i];
    v[i].len = mc->st_len[i];
  }
  qsort(v, mc->st_count, sizeof(mstart_t), by_start);
  for(i = 0; i < mc->st_count; i++)
    if(k == 0 || v[i].at != v[k - 1].at || v[i].len != v[k - 1].len)
      v[k++] = v[i];
  for(i = 0; i < k; i++)
  {
    mc->st_at[i] = v[i].at;
    mc->st_len[i] = v[i].len;
  }
  free(v);
  mc->st_count = k;
  mc->st_idx = malloc((k + 1) * sizeof(uint32_t));
  if(mc->st_idx == NULL)
    return -1;
  for(i = 0; i < k; i++)
    mc->st_idx[i] = (uint32_t)i;
  sort_ctx = mc;
  qsort(mc->st_idx, k, sizeof(uint32_t), by_res);
  sort_ctx = NULL;
  return 0;
}

/* The first frame start in st_idx whose place in a block is res. */
static size_t starts_at_res(const movie_ctx_t *mc, const uint32_t res)
{
  size_t a = 0;
  size_t b = mc->st_count;
  while(a < b)
  {
    const size_t m = (a + b) / 2;
    if(res_of(mc, mc->st_at[mc->st_idx[m]]) < res)
      a = m + 1;
    else
      b = m;
  }
  return a;
}

/* ======================================================================================
   Reading.
   ====================================================================================== */

/* n bytes (n at most CACHE_SIZE / 2) on the disk at d, through a small cache. */
static int fetch(movie_ctx_t *mc, const uint64_t d, unsigned char *out, const unsigned int n)
{
  if(!(mc->cache_n > 0 && d >= mc->cache_at && d + n <= mc->cache_at + mc->cache_n))
  {
    const uint64_t at = d - d % 4096;
    const int got = read_at(&mc->disk, mc->cache, CACHE_SIZE, at);
    mc->cache_n = 0;
    if(got <= 0)
      return 0;
    mc->cache_at = at;
    mc->cache_n = (unsigned int)got;
    if(d + n > at + (uint64_t)got)
      return 0;
  }
  memcpy(out, mc->cache + (d - mc->cache_at), n);
  return 1;
}

/* Where a file's bytes come from: before k, the piece at b0 (disk b0 + y for file offset y);
   from k on, the piece at b1. HOLE for a piece that isn't there. */
typedef struct
{
  uint64_t b0;
  uint64_t b1;
  uint64_t k;
  uint64_t owner;
} msplit_t;

static msplit_t one_piece(const uint64_t base, const uint64_t owner)
{
  msplit_t sp;
  sp.b0 = base;
  sp.b1 = base;
  sp.k = 0;
  sp.owner = owner;
  return sp;
}

/* n bytes (at most 64) of the file at y, or 0 when they aren't all there. */
static int file_read(movie_ctx_t *mc, const msplit_t *sp, const uint64_t y, unsigned char *out, const unsigned int n)
{
  unsigned int done = 0;
  while(done < n)
  {
    const uint64_t at = y + done;
    const uint64_t base = at < sp->k ? sp->b0 : sp->b1;
    unsigned int len = n - done;
    uint64_t d;
    if(at < sp->k && sp->k - at < len)
      len = (unsigned int)(sp->k - at);
    if(base == HOLE)
      return 0;
    d = base + at;
    if(usable(mc, d, sp->owner) < len || !fetch(mc, d, out + done, len))
      return 0;
    done += len;
  }
  return 1;
}

/* ======================================================================================
   Frames: where the index puts them, and how each is checked.
   ====================================================================================== */

enum { K_AVC = 1, K_HEVC = 2, K_PRORES = 3, K_JPEG = 4, K_AVI = 5 };

/* What a frame's data can't have, to place a break inside it. */
enum { R_NONE = 0, R_NAL = 1, R_JPEG = 2 };

typedef struct
{
  uint64_t x;               /* in the file */
  uint32_t size;
  uint32_t tag;             /* AVI: the chunk's id */
  uint8_t kind;
  uint8_t ls;               /* H.264, HEVC: bytes in a unit's length */
  uint8_t video;
  uint8_t rule;             /* R_NAL, R_JPEG */
} manchor_t;

/* The frame's own bytes: an AVI chunk's after its header. */
static uint64_t frame_from(const manchor_t *a)
{
  return a->kind == K_AVI ? a->x + 8 : a->x;
}

/* Checks the frame at a (read through sp). 1 when it checks out, with *end after the
   last byte looked at; 0 when it doesn't, with *end after what read right and
   mc->wrong_at on the last byte of what didn't. */
static int check_anchor(movie_ctx_t *mc, const manchor_t *a, const msplit_t *sp, uint64_t *end)
{
  unsigned char b[16];
  mc->checks++;
  *end = a->x;
  switch(a->kind)
  {
    case K_AVC:
    case K_HEVC:
    {
      const unsigned int ls = a->ls;
      const unsigned int hl = a->kind == K_AVC ? 1 : 2;
      uint64_t q = 0;
      while(q < a->size)
      {
        uint32_t len = 0;
        unsigned int i;
        int ok;
        mc->wrong_at = a->x + q + ls + hl - 1;
        if(q + ls + hl > a->size || !file_read(mc, sp, a->x + q, b, ls + hl))
          return 0;
        for(i = 0; i < ls; i++)
          len = len << 8 | b[i];
        if(a->kind == K_AVC)
        {
          const unsigned int t = b[ls] & 31;
          ok = !(b[ls] & 0x80) && t != 0 && t <= 23 && len >= 1;
        }
        else
        {
          const unsigned int t = b[ls] >> 1;
          ok = !(b[ls] & 0x81) && b[ls + 1] >= 1 && b[ls + 1] <= 7 && t <= 47 && len >= 2;
        }
        /* a unit reads right when its header does and it ends inside the frame */
        if(!ok || q + ls + (uint64_t)len > a->size)
          return 0;
        *end = a->x + q + ls + hl;
        q += ls + (uint64_t)len;
      }
      return 1;
    }
    case K_PRORES:
      mc->wrong_at = a->x + 7;
      if(a->size < 8 || !file_read(mc, sp, a->x, b, 8) || be32(b) != a->size || memcmp(b + 4, "icpf", 4) != 0)
        return 0;
      *end = a->x + 8;
      return 1;
    case K_JPEG:
      mc->wrong_at = a->x + 3;
      if(a->size < 4 || !file_read(mc, sp, a->x, b, 4) || b[0] != 0xFF || b[1] != 0xD8 || b[2] != 0xFF)
        return 0;
      *end = a->x + 4;
      return 1;
    case K_AVI:
      mc->wrong_at = a->x + 3;
      if(!file_read(mc, sp, a->x, b, 8) || le32(b) != a->tag)
        return 0;
      *end = a->x + 4;
      mc->wrong_at = a->x + 7;
      if(le32(b + 4) != a->size)
        return 0;
      *end = a->x + 8;
      return 1;
  }
  mc->wrong_at = a->x;
  return 0;
}

/* What a file is: its frames, its own layout, and its index's place. */
typedef struct
{
  manchor_t *a;
  size_t count;
  uint64_t data_from;       /* the header's boxes or chunks end here: checked with it */
  uint64_t size;
  uint64_t index_x;         /* the index at the end (moov after mdat, idx1): in the file... */
  uint64_t index_d;         /* ...and on the disk; HOLE when it's in the first piece */
  uint64_t index_size;
  unsigned int frames_total;
  time_t time;
  const char *ext;
  int score;
} msource_t;

static void source_free(msource_t *src)
{
  free(src->a);
  src->a = NULL;
  src->count = 0;
}

static int by_anchor(const void *a, const void *b)
{
  const manchor_t *x = (const manchor_t *)a;
  const manchor_t *y = (const manchor_t *)b;
  return x->x < y->x ? -1 : x->x > y->x;
}

/* ---- MP4 and MOV: the moov box ---------------------------------------------------------- */

typedef struct
{
  const unsigned char *p;
  size_t n;
} span_t;

/* The box at at in s: its type, where its body starts and where it ends. */
static int box_at(const span_t s, const size_t at, uint32_t *type, size_t *body, size_t *end)
{
  uint64_t size;
  size_t hdr = 8;
  if(at + 8 > s.n)
    return 0;
  size = be32(s.p + at);
  *type = be32(s.p + at + 4);
  if(size == 1)
  {
    if(at + 16 > s.n)
      return 0;
    size = be64(s.p + at + 8);
    hdr = 16;
  }
  else if(size == 0)
    size = s.n - at;
  if(size < hdr || size > s.n - at)
    return 0;
  *body = at + hdr;
  *end = at + (size_t)size;
  return 1;
}

#define FOURCC(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

/* The first child of type in the body [from, to) of s. */
static int child(const span_t s, const size_t from, const size_t to, const uint32_t type, span_t *out)
{
  size_t at = from;
  const span_t in = { s.p, to };
  while(at + 8 <= to)
  {
    uint32_t t;
    size_t body;
    size_t end;
    if(!box_at(in, at, &t, &body, &end))
      return 0;
    if(t == type)
    {
      out->p = s.p + body;
      out->n = end - body;
      return 1;
    }
    at = end;
  }
  return 0;
}

static int path(const span_t s, const uint32_t *types, const unsigned int count, span_t *out)
{
  span_t cur = s;
  unsigned int i;
  for(i = 0; i < count; i++)
    if(!child(cur, 0, cur.n, types[i], &cur))
      return 0;
  *out = cur;
  return 1;
}

static int is_prores(const uint32_t c)
{
  return c == FOURCC('a', 'p', 'c', 'h') || c == FOURCC('a', 'p', 'c', 'n') || c == FOURCC('a', 'p', 'c', 's')
    || c == FOURCC('a', 'p', 'c', 'o') || c == FOURCC('a', 'p', '4', 'h') || c == FOURCC('a', 'p', '4', 'x');
}

/* A track's frames, added to v. 0 when it has none that can be checked (sound, metadata),
   -1 out of memory, -2 when the track doesn't make sense. */
static int track_anchors(const span_t trak, manchor_t **v, size_t *count, size_t *room, unsigned int *video_frames)
{
  static const uint32_t p_hdlr[] = { FOURCC('m', 'd', 'i', 'a'), FOURCC('h', 'd', 'l', 'r') };
  static const uint32_t p_stbl[] = { FOURCC('m', 'd', 'i', 'a'), FOURCC('m', 'i', 'n', 'f'), FOURCC('s', 't', 'b', 'l') };
  span_t hdlr;
  span_t stbl;
  span_t stsd;
  span_t stsz;
  span_t stsc;
  span_t stco;
  uint32_t codec;
  unsigned int kind = 0;
  unsigned int ls = 0;
  int co64;
  uint32_t fixed;
  uint32_t samples;
  uint32_t chunks;
  uint32_t entries;
  uint32_t s = 0;
  uint32_t c;
  uint32_t e = 0;
  if(!path(trak, p_hdlr, 2, &hdlr) || hdlr.n < 12 || be32(hdlr.p + 8) != FOURCC('v', 'i', 'd', 'e'))
    return 0;
  if(!path(trak, p_stbl, 3, &stbl) || !child(stbl, 0, stbl.n, FOURCC('s', 't', 's', 'd'), &stsd) || stsd.n < 16)
    return 0;
  codec = be32(stsd.p + 12);
  if(codec == FOURCC('a', 'v', 'c', '1') || codec == FOURCC('a', 'v', 'c', '3')
      || codec == FOURCC('h', 'v', 'c', '1') || codec == FOURCC('h', 'e', 'v', '1'))
  {
    /* the sample entry: 8-byte header, 78 bytes of picture fields, then avcC or hvcC */
    const int avc = codec == FOURCC('a', 'v', 'c', '1') || codec == FOURCC('a', 'v', 'c', '3');
    const size_t entry = 8;
    const size_t entry_end = entry + be32(stsd.p + entry);
    span_t cfg;
    if(entry_end > stsd.n || entry_end < entry + 86)
      return -2;
    if(!child(stsd, entry + 86, entry_end, avc ? FOURCC('a', 'v', 'c', 'C') : FOURCC('h', 'v', 'c', 'C'), &cfg))
      return 0;
    if(avc && cfg.n >= 5)
      ls = (cfg.p[4] & 3) + 1u;
    else if(!avc && cfg.n >= 22)
      ls = (cfg.p[21] & 3) + 1u;
    if(ls == 0 || ls == 3)
      return 0;
    kind = avc ? K_AVC : K_HEVC;
  }
  else if(is_prores(codec))
    kind = K_PRORES;
  else if(codec == FOURCC('j', 'p', 'e', 'g') || codec == FOURCC('m', 'j', 'p', 'a'))
    kind = K_JPEG;
  else
    return 0;
  if(!child(stbl, 0, stbl.n, FOURCC('s', 't', 's', 'z'), &stsz) || stsz.n < 12
      || !child(stbl, 0, stbl.n, FOURCC('s', 't', 's', 'c'), &stsc) || stsc.n < 8)
    return -2;
  co64 = !child(stbl, 0, stbl.n, FOURCC('s', 't', 'c', 'o'), &stco);
  if(co64 && !child(stbl, 0, stbl.n, FOURCC('c', 'o', '6', '4'), &stco))
    return -2;
  if(stco.n < 8)
    return -2;
  fixed = be32(stsz.p + 4);
  samples = be32(stsz.p + 8);
  chunks = be32(stco.p + 4);
  entries = be32(stsc.p + 4);
  if(samples > ANCHORS_MAX || (fixed == 0 && (uint64_t)samples * 4 > stsz.n - 12)
      || (uint64_t)chunks * (co64 ? 8 : 4) > stco.n - 8 || (uint64_t)entries * 12 > stsc.n - 8 || entries == 0)
    return -2;
  for(c = 1; c <= chunks && s < samples; c++)
  {
    uint64_t off = co64 ? be64(stco.p + 8 + (size_t)(c - 1) * 8) : be32(stco.p + 8 + (size_t)(c - 1) * 4);
    uint32_t per;
    uint32_t k;
    while(e + 1 < entries && be32(stsc.p + 8 + (size_t)(e + 1) * 12) <= c)
      e++;
    per = be32(stsc.p + 8 + (size_t)e * 12 + 4);
    if(per == 0 || per > samples)
      return -2;
    for(k = 0; k < per && s < samples; k++, s++)
    {
      const uint32_t size = fixed ? fixed : be32(stsz.p + 12 + (size_t)s * 4);
      if(*count >= ANCHORS_MAX)
        return -2;
      if(grow((void **)v, room, *count, sizeof(manchor_t)) < 0)
        return -1;
      (*v)[*count].x = off;
      (*v)[*count].size = size;
      (*v)[*count].tag = 0;
      (*v)[*count].kind = (uint8_t)kind;
      (*v)[*count].ls = (uint8_t)ls;
      (*v)[*count].video = 1;
      (*v)[*count].rule = kind == K_AVC || kind == K_HEVC ? R_NAL : kind == K_JPEG ? R_JPEG : R_NONE;
      (*count)++;
      off += size;
    }
  }
  if(s != samples)
    return -2;
  *video_frames += samples;
  return 1;
}

static const char *mp4_ext(const unsigned char *brand)
{
  if(memcmp(brand, "isom", 4) == 0 || memcmp(brand, "mp41", 4) == 0 || memcmp(brand, "mp42", 4) == 0
      || memcmp(brand, "mmp4", 4) == 0 || memcmp(brand, "XAVC", 4) == 0)
    return "mp4";
  if(memcmp(brand, "3gp", 3) == 0)
    return "3gp";
  if(memcmp(brand, "3g2", 3) == 0)
    return "3g2";
  return "mov";
}

/* Frames from a moov box (bytes p, n): sorted, each inside [from, to) of the file. */
static int moov_anchors(const unsigned char *p, const size_t n, const uint64_t from, const uint64_t to,
    msource_t *src)
{
  const span_t moov = { p, n };
  size_t at = 0;
  size_t room = 0;
  size_t i;
  span_t mvhd;
  src->a = NULL;
  src->count = 0;
  src->frames_total = 0;
  src->time = 0;
  while(at + 8 <= n)
  {
    uint32_t t;
    size_t body;
    size_t end;
    if(!box_at(moov, at, &t, &body, &end))
      break;
    if(t == FOURCC('t', 'r', 'a', 'k'))
    {
      const span_t trak = { p + body, end - body };
      const int r = track_anchors(trak, &src->a, &src->count, &room, &src->frames_total);
      if(r == -1)
        return -1;
      if(r == -2)
      {
        source_free(src);
        return 0;
      }
    }
    at = end;
  }
  if(src->count == 0)
    return 0;
  qsort(src->a, src->count, sizeof(manchor_t), by_anchor);
  for(i = 0; i < src->count; i++)
    if(src->a[i].x < from || src->a[i].x + src->a[i].size > to
        || (i > 0 && src->a[i - 1].x + src->a[i - 1].size > src->a[i].x))
    {
      source_free(src);
      return 0;
    }
  if(child(moov, 0, n, FOURCC('m', 'v', 'h', 'd'), &mvhd) && mvhd.n >= 12)
  {
    const uint64_t t = mvhd.p[0] == 1 && mvhd.n >= 16 ? be64(mvhd.p + 4) : be32(mvhd.p + 4);
    /* seconds since 1904; 1990 at the earliest, so a camera's unset clock isn't taken */
    if(t > 2082844800ull + 631152000ull && t < 2082844800ull + 4102444800ull)
      src->time = (time_t)(t - 2082844800ull);
  }
  return 1;
}

/* Reads an index of size bytes at d whole, when it lies in one piece of the space. */
static unsigned char *read_index(movie_ctx_t *mc, const uint64_t d, const uint64_t size, const uint64_t owner)
{
  unsigned char *p;
  if(size > INDEX_MAX || usable(mc, d, owner) < size)
    return NULL;
  p = malloc((size_t)size);
  if(p == NULL)
    return NULL;
  if(read_at(&mc->disk, p, (unsigned int)size, d) != (int)size)
  {
    free(p);
    return NULL;
  }
  return p;
}

/* How well frames fit the file's first piece: frames checked one after another from the
   first, twice each, and one more when the next is fine as far as the piece goes. */
static int score_first(movie_ctx_t *mc, const msource_t *src, const uint64_t s)
{
  const msplit_t sp = one_piece(s, s);
  int score = 0;
  size_t i;
  for(i = 0; i < src->count && i < 64; i++)
  {
    uint64_t end;
    if(check_anchor(mc, &src->a[i], &sp, &end))
    {
      score += 2;
      continue;
    }
    /* the frame runs past the first piece's end, its first units fine */
    if(end > src->a[i].x)
      score++;
    break;
  }
  return score;
}

/* The boxes after the moov (free, udta, uuid...): where the file ends. */
static uint64_t after_moov(movie_ctx_t *mc, const uint64_t d, const uint64_t size, const uint64_t owner)
{
  uint64_t at = d + size;
  unsigned int i;
  for(i = 0; i < 8; i++)
  {
    unsigned char b[8];
    uint32_t len;
    if(usable(mc, at, owner) < 8 || !fetch(mc, at, b, 8))
      break;
    len = be32(b);
    if(!is_fourcc_char(b[4]) || !is_fourcc_char(b[5]) || !is_fourcc_char(b[6]) || !is_fourcc_char(b[7])
        || len < 8 || len > (16u << 20) || usable(mc, at, owner) < len)
      break;
    if(memcmp(b + 4, "free", 4) != 0 && memcmp(b + 4, "skip", 4) != 0 && memcmp(b + 4, "udta", 4) != 0
        && memcmp(b + 4, "uuid", 4) != 0 && memcmp(b + 4, "meta", 4) != 0 && memcmp(b + 4, "wide", 4) != 0)
      break;
    at += len;
  }
  return at - d;
}

/* The moov that fits the MP4 or MOV at s best, and its frames. contiguous: only one that
   lies where the file's own boxes put it on the disk, after its first piece. 1, 0 for
   none, -1 out of memory. */
static int mp4_source(movie_ctx_t *mc, const uint64_t s, const int contiguous, msource_t *best)
{
  unsigned char *head = malloc(HEAD_READ);
  const uint64_t room = usable(mc, s, s);
  unsigned int got;
  const char *ext;
  uint64_t x = 0;
  uint64_t moov_x = HOLE;
  uint64_t moov_size = 0;
  uint64_t mdat_data = HOLE;
  uint64_t mdat_end = HOLE;
  int have = 0;
  int result = 0;
  memset(best, 0, sizeof(*best));
  if(head == NULL)
    return -1;
  got = (unsigned int)(room < HEAD_READ ? room : HEAD_READ);
  if(got < 16 || read_at(&mc->disk, head, got, s) != (int)got)
  {
    free(head);
    return 0;
  }
  ext = mp4_ext(head + 8);
  /* the top-level boxes in the first piece */
  while(x + 8 <= got)
  {
    uint64_t size = be32(head + x);
    unsigned int hdr = 8;
    const unsigned char *t = head + x + 4;
    if(!is_fourcc_char(t[0]) || !is_fourcc_char(t[1]) || !is_fourcc_char(t[2]) || !is_fourcc_char(t[3]))
      break;
    if(size == 1)
    {
      if(x + 16 > got)
        break;
      size = be64(head + x + 8);
      hdr = 16;
    }
    if(size < hdr)
      break;
    if(memcmp(t, "moov", 4) == 0)
    {
      moov_x = x;
      moov_size = size;
    }
    if(memcmp(t, "mdat", 4) == 0)
    {
      mdat_data = x + hdr;
      mdat_end = x + size;
      if(moov_x != HOLE)
        break;
    }
    x += size;
  }
  DBG("movie: %llu: moov %llu mdat data %llu end %llu\n", (unsigned long long)s, (unsigned long long)moov_x,
      (unsigned long long)mdat_data, (unsigned long long)mdat_end);
  if(mdat_data == HOLE || mdat_end == HOLE)
  {
    free(head);
    return 0;
  }
  if(moov_x != HOLE)
  {
    /* before the data (fast start): in the first piece */
    unsigned char *moov = read_index(mc, s + moov_x, moov_size, s);
    msource_t src;
    int r;
    if(moov != NULL)
    {
      r = moov_anchors(moov + 8, (size_t)moov_size - 8, mdat_data, mdat_end, &src);
      free(moov);
      if(r < 0)
        result = -1;
      else if(r > 0)
      {
        src.data_from = mdat_data;
        src.size = mdat_end;
        src.index_x = HOLE;
        src.index_d = HOLE;
        src.index_size = 0;
        src.ext = ext;
        src.score = score_first(mc, &src, s);
        *best = src;
        have = 1;
      }
    }
  }
  else
  {
    /* after the data: the moov whose place in a block fits, and whose frames fit the
       first piece */
    const uint32_t want = res_of(mc, s + mdat_end);
    size_t i;
    unsigned int tried = 0;
    for(i = 0; i < mc->moov_count && tried < INDEXES_TRIED && result == 0; i++)
    {
      const mindex_t *m = &mc->moovs[i];
      unsigned char *moov;
      msource_t src;
      int r;
      if(res_of(mc, m->at) != want || (contiguous && m->at != s + mdat_end) || usable(mc, m->at, s) < m->size)
        continue;
      tried++;
      moov = read_index(mc, m->at, m->size, s);
      if(moov == NULL)
        continue;
      r = moov_anchors(moov + 8, (size_t)m->size - 8, mdat_data, mdat_end, &src);
      free(moov);
      DBG("movie: %llu: moov at %llu: %d, %zu frames, score %d\n", (unsigned long long)s, (unsigned long long)m->at,
          r, r > 0 ? src.count : 0, r > 0 ? score_first(mc, &src, s) : -1);
      if(r < 0)
      {
        result = -1;
        break;
      }
      if(r == 0)
        continue;
      src.data_from = mdat_data;
      src.index_x = mdat_end;
      src.index_d = m->at;
      src.index_size = m->size;
      src.size = mdat_end + after_moov(mc, m->at, m->size, s);
      src.ext = ext;
      src.score = score_first(mc, &src, s);
      if(src.score > 0 && (!have || src.score > best->score))
      {
        if(have)
          source_free(best);
        *best = src;
        have = 1;
      }
      else
        source_free(&src);
    }
  }
  free(head);
  if(result < 0)
  {
    if(have)
      source_free(best);
    return -1;
  }
  return have && best->score > 0;
}

/* ---- AVI: the idx1 chunk ------------------------------------------------------------- */

/* The streams in an AVI's header list [from, to) that are Motion JPEG, as bits. */
static uint32_t avi_jpeg_streams(const unsigned char *p, const size_t from, const size_t to)
{
  uint32_t mask = 0;
  unsigned int stream = 0;
  size_t x = from;
  while(x + 12 <= to && stream < 32)
  {
    const uint32_t size = le32(p + x + 4);
    if(memcmp(p + x, "LIST", 4) == 0 && memcmp(p + x + 8, "strl", 4) == 0)
    {
      const size_t end = x + 8 + size < to ? x + 8 + size : to;
      size_t y = x + 12;
      int video = 0;
      while(y + 8 <= end)
      {
        const uint32_t len = le32(p + y + 4);
        if(memcmp(p + y, "strh", 4) == 0 && y + 16 <= end)
          video = memcmp(p + y + 8, "vids", 4) == 0;
        if(memcmp(p + y, "strf", 4) == 0 && video && y + 8 + 20 <= end)
        {
          const unsigned char *c = p + y + 8 + 16;
          if(memcmp(c, "MJPG", 4) == 0 || memcmp(c, "mjpg", 4) == 0 || memcmp(c, "AVRn", 4) == 0
              || memcmp(c, "dmb1", 4) == 0)
            mask |= 1u << stream;
        }
        y += 8 + (size_t)len + (len & 1);
      }
      stream++;
    }
    x += 8 + (size_t)size + (size & 1);
  }
  return mask;
}

static int avi_source(movie_ctx_t *mc, const uint64_t s, const int contiguous, msource_t *best)
{
  unsigned char *head = malloc(HEAD_READ);
  const uint64_t room = usable(mc, s, s);
  unsigned int got;
  uint64_t x = 12;
  uint64_t movi_x = HOLE;
  uint64_t movi_end = HOLE;
  uint64_t riff_end;
  uint32_t jpeg = 0;
  int have = 0;
  int result = 0;
  memset(best, 0, sizeof(*best));
  if(head == NULL)
    return -1;
  got = (unsigned int)(room < HEAD_READ ? room : HEAD_READ);
  if(got < 64 || read_at(&mc->disk, head, got, s) != (int)got)
  {
    free(head);
    return 0;
  }
  riff_end = 8 + (uint64_t)le32(head + 4);
  while(x + 12 <= got)
  {
    const uint32_t size = le32(head + x + 4);
    if(memcmp(head + x, "LIST", 4) == 0 && memcmp(head + x + 8, "hdrl", 4) == 0)
      jpeg = avi_jpeg_streams(head, (size_t)x + 12, x + 8 + size < got ? (size_t)(x + 8 + size) : got);
    if(!is_fourcc_char(head[x]) || !is_fourcc_char(head[x + 1]) || !is_fourcc_char(head[x + 2])
        || !is_fourcc_char(head[x + 3]))
      break;
    if(memcmp(head + x, "LIST", 4) == 0 && memcmp(head + x + 8, "movi", 4) == 0)
    {
      movi_x = x;
      movi_end = x + 8 + size + (size & 1);
      break;
    }
    x += 8 + (uint64_t)size + (size & 1);
  }
  if(movi_x == HOLE || movi_end > riff_end || movi_end < movi_x + 12)
  {
    free(head);
    return 0;
  }
  {
    /* the idx1 right after the movi list, its place in a block fitting */
    const uint32_t want = res_of(mc, s + movi_end);
    size_t i;
    unsigned int tried = 0;
    for(i = 0; i < mc->idx1_count && tried < INDEXES_TRIED && result == 0; i++)
    {
      const mindex_t *m = &mc->idx1s[i];
      unsigned char *idx;
      msource_t src;
      size_t room_a = 0;
      size_t n;
      size_t k;
      int relative = -1;
      int bad = 0;
      if(res_of(mc, m->at) != want || (contiguous && m->at != s + movi_end) || movi_end + m->size > riff_end
          || usable(mc, m->at, s) < m->size)
        continue;
      tried++;
      idx = read_index(mc, m->at, m->size, s);
      if(idx == NULL)
        continue;
      memset(&src, 0, sizeof(src));
      n = (size_t)(m->size - 8) / 16;
      for(k = 0; k < n && !bad; k++)
      {
        const unsigned char *e = idx + 8 + k * 16;
        const uint32_t id = le32(e);
        const uint32_t off = le32(e + 8);
        const uint32_t size = le32(e + 12);
        uint64_t cx;
        if(memcmp(e, "rec ", 4) == 0 || (e[2] == 'i' && e[3] == 'x'))
          continue;
        if(relative < 0)
        {
          /* offsets from the "movi" (most files), or from the file's start */
          unsigned char b[8];
          const msplit_t sp = one_piece(s, s);
          relative = file_read(mc, &sp, movi_x + 8 + off, b, 8) && le32(b) == id && le32(b + 4) == size;
          if(!relative && !(file_read(mc, &sp, off, b, 8) && le32(b) == id && le32(b + 4) == size))
          {
            bad = 1;
            break;
          }
        }
        cx = relative ? movi_x + 8 + (uint64_t)off : off;
        if(cx < movi_x + 12 || cx + 8 + size > movi_end || src.count >= ANCHORS_MAX)
        {
          bad = 1;
          break;
        }
        if(grow((void **)&src.a, &room_a, src.count, sizeof(manchor_t)) < 0)
        {
          result = -1;
          break;
        }
        src.a[src.count].x = cx;
        src.a[src.count].size = size;
        src.a[src.count].tag = id;
        src.a[src.count].kind = K_AVI;
        src.a[src.count].ls = 0;
        src.a[src.count].video = e[2] == 'd';
        src.a[src.count].rule = e[2] == 'd' && e[0] >= '0' && e[0] <= '9' && e[1] >= '0' && e[1] <= '9'
          && (jpeg >> ((e[0] - '0') * 10 + (e[1] - '0')) & 1) ? R_JPEG : R_NONE;
        if(e[2] == 'd')
          src.frames_total++;
        src.count++;
      }
      free(idx);
      DBG("movie: %llu: idx1 %llu: %zu anchors, bad %d relative %d\n", (unsigned long long)s, (unsigned long long)m->at,
          src.count, bad, relative);
      if(result < 0 || bad || src.count == 0)
      {
        source_free(&src);
        continue;
      }
      qsort(src.a, src.count, sizeof(manchor_t), by_anchor);
      for(k = 1; k < src.count && !bad; k++)
        if(src.a[k - 1].x + 8 + src.a[k - 1].size > src.a[k].x)
          bad = 1;
      if(bad)
      {
        source_free(&src);
        continue;
      }
      src.data_from = movi_x + 12;
      src.index_x = movi_end;
      src.index_d = m->at;
      src.index_size = m->size;
      src.size = riff_end;
      src.ext = "avi";
      src.score = score_first(mc, &src, s);
      if(src.score > 0 && (!have || src.score > best->score))
      {
        if(have)
          source_free(best);
        *best = src;
        have = 1;
      }
      else
        source_free(&src);
    }
  }
  free(head);
  if(result < 0)
  {
    if(have)
      source_free(best);
    return -1;
  }
  return have && best->score > 0;
}

/* ======================================================================================
   Following a file: its pieces, joined where its frames check out.
   ====================================================================================== */

typedef struct
{
  uint64_t from;            /* in the file */
  uint64_t at;              /* on the disk, or HOLE */
  uint64_t sure_from;       /* claimed from here in the file... */
  uint64_t sure;            /* ...up to here (HOLE: to its end): around a join or a blank,
                               where one piece ends is a guess, and the other files keep
                               what isn't known to be this one's */
} mseg_t;

typedef struct
{
  mseg_t *v;
  size_t count;
  size_t room;
  unsigned int joins;
  unsigned int blanks;
  unsigned int frames;      /* video frames wholly in the pieces found */
  int complete;
} mmap_t;

static int map_add(mmap_t *m, const uint64_t from, const uint64_t at)
{
  if(m->count > 0 && m->v[m->count - 1].from >= from)
  {
    /* replaces what was there from there on */
    while(m->count > 0 && m->v[m->count - 1].from >= from)
      m->count--;
  }
  if(grow((void **)&m->v, &m->room, m->count, sizeof(mseg_t)) < 0)
    return -1;
  m->v[m->count].from = from;
  m->v[m->count].at = at;
  m->v[m->count].sure_from = from;
  m->v[m->count].sure = HOLE;
  m->count++;
  return 0;
}

static uint64_t up_to_block(const movie_ctx_t *mc, const uint64_t x)
{
  return (x + mc->block - 1) / mc->block * mc->block;
}

static uint64_t down_to_block(const movie_ctx_t *mc, const uint64_t x)
{
  return x / mc->block * mc->block;
}

/* A file header (of any video) on the disk in [from, to): another file starts there. */
static int head_in(const movie_ctx_t *mc, const uint64_t from, const uint64_t to, const uint64_t owner)
{
  const uint64_t *lists[2] = { mc->heads, mc->avi_heads };
  const size_t counts[2] = { mc->head_count, mc->avi_count };
  unsigned int l;
  for(l = 0; l < 2; l++)
  {
    size_t a = 0;
    size_t b = counts[l];
    while(a < b)
    {
      const size_t m = (a + b) / 2;
      if(lists[l][m] < from)
        a = m + 1;
      else
        b = m;
    }
    if(a < counts[l] && lists[l][a] < to && lists[l][a] != owner)
      return 1;
  }
  return 0;
}

static int window_room(movie_ctx_t *mc, const size_t n, const size_t blocks)
{
  unsigned int s;
  if(n > mc->win_room)
  {
    for(s = 0; s < 2; s++)
    {
      unsigned char *w = realloc(mc->win[s], n);
      unsigned char *k;
      if(w == NULL)
        return -1;
      mc->win[s] = w;
      k = realloc(mc->mask[s], n);
      if(k == NULL)
        return -1;
      mc->mask[s] = k;
    }
    mc->win_room = n;
  }
  if(blocks > mc->viol_room)
  {
    for(s = 0; s < 2; s++)
    {
      unsigned int *v = realloc(mc->viol[s], blocks * sizeof(unsigned int));
      if(v == NULL)
        return -1;
      mc->viol[s] = v;
    }
    mc->viol_room = blocks;
  }
  return 0;
}

/* Where a JPEG frame's coded data starts (after its start-of-scan header), read from the
   piece at base; HOLE when its header can't be read. */
static uint64_t jpeg_data_from(movie_ctx_t *mc, const uint64_t base, const uint64_t from, const uint64_t owner)
{
  const msplit_t sp = one_piece(base, owner);
  unsigned char b[4];
  uint64_t y = from + 2;
  unsigned int segs;
  if(base == HOLE || !file_read(mc, &sp, from, b, 2) || b[0] != 0xFF || b[1] != 0xD8)
    return HOLE;
  for(segs = 0; segs < 64; segs++)
  {
    unsigned int len;
    if(!file_read(mc, &sp, y, b, 4) || b[0] != 0xFF)
      return HOLE;
    if(b[1] == 0xFF)
    {
      y++;
      continue;
    }
    if((b[1] >= 0xD0 && b[1] <= 0xD9) || b[1] == 0x01)
    {
      y += 2;
      continue;
    }
    len = (unsigned int)b[2] << 8 | b[3];
    if(len < 2)
      return HOLE;
    if(b[1] == 0xDA)
      return y + 2 + len;
    y += 2 + len;
  }
  return HOLE;
}

/* Reads [lo, lo + n) of the file from the piece at base into side s of the window, and
   counts per block what the frames' data there can't have: in H.264 and HEVC, the
   escapes 00 00 00, 00 00 01 and 00 00 02 (positions where units' lengths fall, read in
   that side, passed over); in JPEG, a 0xFF that isn't followed by 00 or a restart. The
   frame that starts before lo has its header in the old piece, at old. */
static void window_side(movie_ctx_t *mc, const msource_t *src, const unsigned int side, const uint64_t base,
    const uint64_t old, const uint64_t lo, const size_t n, const size_t first, const uint64_t owner)
{
  unsigned char *w = mc->win[side];
  unsigned char *mask = mc->mask[side];
  unsigned int *viol = mc->viol[side];
  const size_t blocks = (size_t)((up_to_block(mc, lo + n) - down_to_block(mc, lo)) / mc->block) + 1;
  const uint64_t b0 = down_to_block(mc, lo);
  size_t got = 0;
  size_t j;
  memset(viol, 0, blocks * sizeof(unsigned int));
  memset(mask, 0, n);
  if(base != HOLE && usable(mc, base + lo, owner) > 0)
  {
    const uint64_t can = usable(mc, base + lo, owner);
    got = (size_t)(can < n ? can : n);
    if(read_at(&mc->disk, w, (unsigned int)got, base + lo) != (int)got)
      got = 0;
  }
  memset(w + got, 0, n - got);
  /* the frames that end in the window or after it; the one before first may reach in */
  for(j = first > 0 ? first - 1 : 0; j < src->count && frame_from(&src->a[j]) < lo + n; j++)
  {
    const manchor_t *a = &src->a[j];
    const uint64_t a_from = frame_from(a);
    const uint64_t a_end = a_from + a->size;
    uint64_t y;
    uint64_t to;
    if(a_end <= lo || a->rule == R_NONE)
      continue;
    to = a_end < lo + got ? a_end : lo + got;
    if(a->rule == R_NAL)
    {
      uint64_t q;
      /* the units' lengths, in the frames that start in the window */
      if(a->x >= lo)
        for(q = a->x; q < a->x + a->size && q + a->ls + 2 <= lo + got;)
        {
          uint32_t len = 0;
          unsigned int i;
          for(i = 0; i < a->ls; i++)
            len = len << 8 | w[q - lo + i];
          memset(mask + (q - lo), 1, a->ls + 2u);
          if(len < 1)
            break;
          q += a->ls + (uint64_t)len;
        }
      for(y = a_from < lo ? lo : a_from; y + 3 <= to; y++)
      {
        const size_t i = (size_t)(y - lo);
        if(w[i] == 0 && w[i + 1] == 0 && w[i + 2] <= 2 && !mask[i] && !mask[i + 1] && !mask[i + 2])
          viol[(y - b0) / mc->block]++;
      }
    }
    else if(a->rule == R_JPEG)
    {
      const uint64_t data = jpeg_data_from(mc, a_from < lo ? old : base, a_from, owner);
      if(data == HOLE)
      {
        /* its header doesn't read in this side: the frame's start can't be this side's */
        if(a_from >= lo && a_from < lo + got)
          viol[(a_from - b0) / mc->block] += 1000;
        continue;
      }
      for(y = data < lo ? lo : data; y + 2 <= to; y++)
      {
        const size_t i = (size_t)(y - lo);
        if(w[i] == 0xFF && w[i + 1] != 0 && !(w[i + 1] >= 0xD0 && w[i + 1] <= 0xD7)
            && !(w[i + 1] == 0xD9 && y + 2 <= a_end) && w[i + 1] != 0xFF)
          viol[(y - b0) / mc->block]++;
      }
    }
  }
  /* bytes that couldn't be read count against that side */
  if(got < n)
  {
    uint64_t y;
    for(y = down_to_block(mc, lo + got); y < lo + n; y += mc->block)
      viol[(y - b0) / mc->block] += 1000;
  }
}

/* A piece that carries the file on after a break. */
typedef struct
{
  uint64_t base;            /* disk = base + file offset */
  uint64_t k;               /* where it starts in the file */
  size_t f;                 /* the first frame checked in it */
  unsigned int run;         /* frames that check out in it one after another */
  unsigned int penalty;
} mjoin_t;

/* Where a frame could lie: the bases from frame starts in the catalogue at its place in a
   block. exact: only those whose own length fits the frame exactly. */
static size_t bases_for(movie_ctx_t *mc, const uint64_t s, const manchor_t *a, const int exact, uint64_t *v,
    size_t count)
{
  const uint32_t res = res_of(mc, s + a->x);
  size_t i;
  for(i = starts_at_res(mc, res); i < mc->st_count && count < CANDS_MAX; i++)
  {
    const size_t e = mc->st_idx[i];
    const uint64_t at = mc->st_at[e];
    const unsigned int kind = mc->st_len[e] >> 30;
    const uint32_t len = mc->st_len[e] & LEN_MASK;
    uint64_t base;
    size_t k;
    int fits;
    if(res_of(mc, at) != res)
      break;
    switch(a->kind)
    {
      case K_AVC:
      case K_HEVC:
        fits = kind == S_NAL && (exact ? len + a->ls == a->size : len + a->ls < a->size);
        break;
      case K_PRORES:
        fits = kind == S_PRORES && len == a->size;
        break;
      case K_JPEG:
        fits = kind == S_JPEG && exact;
        break;
      case K_AVI:
        fits = kind == S_AVI && len == a->size && exact;
        break;
      default:
        fits = 0;
    }
    if(!fits)
      continue;
    base = at - a->x;   /* modulo 2^64: a piece can lie before its place in the file */
    if(base == HOLE)
      continue;
    for(k = 0; k < count && v[k] != base; k++)
      ;
    if(k == count)
      v[count++] = base;
  }
  return count;
}

/* The piece that carries the file on from frame i, which didn't check out in the piece at
   old (HOLE after a lost piece); lo: where the old piece was last known right. 1 with *j
   filled, 0 for none, -1 out of memory. */
static int find_next(movie_ctx_t *mc, const uint64_t s, const msource_t *src, const size_t i, const uint64_t old,
    const uint64_t lo, const uint64_t *known, const unsigned int known_count, const int lookup, mjoin_t *j)
{
  uint64_t cands[CANDS_MAX];
  size_t count = 0;
  size_t c;
  size_t last = i;
  int have = 0;
  mjoin_t one;              /* the soonest piece checked for one frame only... */
  unsigned int ones = 0;    /* ...and how many pieces that frame checks out in */
  unsigned int k;
  memset(&one, 0, sizeof(one));
  for(k = 0; k < known_count; k++)
    if(known[k] != HOLE && known[k] != old && count < CANDS_MAX)
      cands[count++] = known[k];
  if(lookup)
  {
    int exact;
    for(exact = 1; exact >= 0; exact--)
      for(last = i; last < src->count && last < i + LOOK && src->a[last].x <= src->a[i].x + (64u << 20); last++)
        count = bases_for(mc, s, &src->a[last], exact, cands, count);
  }
  for(c = 0; c < count; c++)
  {
    const uint64_t base = cands[c];
    const msplit_t sp = one_piece(base, s);
    mjoin_t cand;
    size_t f;
    uint64_t end;
    if(base == old)
      continue;
    /* the first frame that checks out in it, and how many after it do */
    for(f = i; f < src->count && f < i + LOOK; f++)
      if(check_anchor(mc, &src->a[f], &sp, &end))
        break;
    if(f >= src->count || f >= i + LOOK)
      continue;
    cand.base = base;
    cand.f = f;
    cand.run = 1;
    {
      size_t g;
      for(g = f + 1; g < src->count && cand.run < RUN_CHECK; g++)
      {
        if(!check_anchor(mc, &src->a[g], &sp, &end))
          break;
        cand.run++;
      }
      if(g >= src->count)
        cand.run = RUN_CHECK;   /* to the file's last frame */
    }
    /* where it starts: at a block, after what the old piece was right for, at or before
       the frame that checks out; the frames in between checked across the break */
    {
      const uint64_t xf = src->a[f].x;
      const uint64_t lo_k = up_to_block(mc, lo);
      const uint64_t hi_k = down_to_block(mc, xf);
      const uint64_t old_room = old != HOLE ? usable(mc, old + lo, s) : 0;
      const uint64_t new_room = usable_before(mc, base + xf, s);
      const size_t span = (size_t)(xf - lo);
      const int placing = old != HOLE && span <= WINDOW_MAX && hi_k >= lo_k;
      uint64_t kk;
      unsigned int tests = 0;
      int found = 0;
      if(hi_k < lo_k)
        continue;
      if(placing)
      {
        const size_t blocks = (size_t)((up_to_block(mc, xf) - down_to_block(mc, lo)) / mc->block) + 1;
        if(window_room(mc, span + 1, blocks) < 0)
          return -1;
        window_side(mc, src, 0, old, old, lo, span, i, s);
        window_side(mc, src, 1, base, old, lo, span, i, s);
      }
      cand.penalty = UINT32_MAX;
      cand.k = hi_k;
      for(kk = hi_k; kk >= lo_k && tests < TESTS_MAX; kk -= mc->block, tests++)
      {
        unsigned int pen = 0;
        size_t g;
        int ok = 1;
        if(old != HOLE && kk > lo && old_room < kk - lo)
          ok = 0;
        if(ok && xf - kk > new_room)
          ok = 0;
        if(ok && ((old != HOLE && kk > lo && head_in(mc, old + lo + 1, old + kk, s))
              || head_in(mc, base + kk + (kk == 0 ? 1 : 0), base + xf, s)))
          ok = 0;
        if(ok && old != HOLE)
        {
          const msplit_t both = { old, base, kk, s };
          for(g = i; g < f && ok; g++)
            ok = check_anchor(mc, &src->a[g], &both, &end);
        }
        else if(ok)
        {
          /* after a lost piece: the frames before f lie in what was lost */
          for(g = i; g < f && ok; g++)
            ok = src->a[g].x < kk;
        }
        if(ok && placing)
        {
          const uint64_t b0 = down_to_block(mc, lo);
          uint64_t y;
          for(y = b0; y < kk; y += mc->block)
            pen += mc->viol[0][(y - b0) / mc->block];
          for(y = kk; y < xf; y += mc->block)
            pen += mc->viol[1][(y - b0) / mc->block];
        }
#ifdef MOVIE_DEBUG
        if(getenv("MOVIE_PEN") && getenv("MOVIE_PEN")[0] == '2')
          DBG("  k %llu ok %d pen %u\n", (unsigned long long)kk, ok, pen);
#endif
        if(ok && (!found || pen < cand.penalty))
        {
          cand.penalty = pen;
          cand.k = kk;
          found = 1;
        }
        if(kk < mc->block)
          break;
      }
#ifdef MOVIE_DEBUG
      if(getenv("MOVIE_PEN"))
        DBG("  frame %zu: base %llu f %zu run %u: k %llu..%llu old room %llu new room %llu found %d\n", i,
            (unsigned long long)base, f, cand.run, (unsigned long long)lo_k, (unsigned long long)hi_k,
            (unsigned long long)old_room, (unsigned long long)new_room, found);
#endif
      if(!found)
        continue;
    }
    /* a piece checked for one frame only (big frames, small pieces) must reach the
       file's end or be one of its own; otherwise it's taken only when no other piece
       fits that frame, and none checked for more picks the file up as soon */
    if(cand.run < 2 && cand.f + 1 < src->count)
    {
      for(k = 0; k < known_count && known[k] != base; k++)
        ;
      if(k == known_count)
      {
        if(ones == 0 || cand.f < one.f)
        {
          one = cand;
          ones = 1;
        }
        else if(cand.f == one.f)
          ones++;
        continue;
      }
    }
    /* the piece that picks the file up soonest: a later one would leave out what lies
       between */
    if(!have || cand.f < j->f || (cand.f == j->f && (cand.run > j->run
            || (cand.run == j->run && cand.penalty < j->penalty))))
    {
      *j = cand;
      have = 1;
    }
  }
  if(ones == 1 && (!have || one.f < j->f))
  {
    *j = one;
    have = 1;
  }
  return have;
}

/* The first frame that ends after lo. */
static size_t frame_after(const msource_t *src, const uint64_t lo)
{
  size_t a = 0;
  size_t b = src->count;
  while(a < b)
  {
    const size_t m = (a + b) / 2;
    if(frame_from(&src->a[m]) + src->a[m].size <= lo)
      a = m + 1;
    else
      b = m;
  }
  return a;
}

/* Where the piece at base ends when nothing carries the file on: at a block, after what
   it was last known right for (lo, and frame i's own start as far as it read right, to
   end), and no later than the block of the first byte frame i read wrong (wrong); before
   another file's header, and before the first block whose bytes the frames there can't
   have. 1, or -1 out of memory. */
static int piece_end(movie_ctx_t *mc, const uint64_t s, const msource_t *src, const size_t i, const uint64_t base,
    const uint64_t lo, const uint64_t end, const uint64_t wrong, uint64_t *k)
{
  /* frame i read right as far as end only when something of it did */
  const uint64_t known = end > src->a[i].x && end > lo ? end : lo;
  const uint64_t room = usable(mc, base + lo, s);
  const uint64_t right = up_to_block(mc, known);
  uint64_t hi = down_to_block(mc, wrong);
  uint64_t y;
  *k = lo;
  if(lo + room < hi)
    hi = down_to_block(mc, lo + room);
  /* another file's header: this one's piece ended before it */
  for(y = up_to_block(mc, lo + 1); y < hi; y += mc->block)
    if(head_in(mc, base + y, base + y + 1, s))
    {
      hi = y;
      break;
    }
  if(hi <= right)
  {
    /* what read right goes as far as the piece can */
    *k = right <= lo + room && !head_in(mc, base + lo + 1, base + right, s) ? right
      : known < lo + room ? known : lo + room;
    if(*k < lo)
      *k = lo;
    return 1;
  }
  if(hi - lo <= WINDOW_MAX)
  {
    const size_t span = (size_t)(hi - lo);
    const uint64_t b0 = down_to_block(mc, lo);
    const size_t blocks = (size_t)((up_to_block(mc, hi) - b0) / mc->block) + 1;
    if(window_room(mc, span + 1, blocks) < 0)
      return -1;
    window_side(mc, src, 0, base, base, lo, span, i, s);
    for(y = right; y < hi; y += mc->block)
      if(mc->viol[0][(y - b0) / mc->block] > 0)
      {
        hi = y;
        break;
      }
  }
  *k = hi;
  return 1;
}

static int follow(movie_ctx_t *mc, const uint64_t s, const msource_t *src, mmap_t *m)
{
  const uint64_t tail_base = src->index_d != HOLE ? src->index_d - src->index_x : HOLE;
  uint64_t known[2];
  uint64_t base = s;
  uint64_t lo = src->data_from;
  unsigned int alone = 0;
  size_t i;
  memset(m, 0, sizeof(*m));
  known[0] = s;
  known[1] = tail_base;
  if(map_add(m, 0, s) < 0)
    return -1;
  for(i = 0; i < src->count;)
  {
    uint64_t end = lo;
    uint64_t wrong = lo;
    mjoin_t j;
    int r;
    if(mc->checks > FILE_BUDGET)
      break;
    if(base != HOLE)
    {
      const msplit_t sp = one_piece(base, s);
      if(check_anchor(mc, &src->a[i], &sp, &end))
      {
        lo = end > lo ? end : lo;
        i++;
        continue;
      }
      wrong = mc->wrong_at;
    }
    r = find_next(mc, s, src, i, base, lo, known, 2, base != HOLE || alone < ALONE_MAX, &j);
    if(r < 0)
      return -1;
    if(r > 0)
    {
      DBG("movie: %llu: frame %zu at %llu: on at disk %llu from %llu (frame %zu, %u in a row, penalty %u)\n",
          (unsigned long long)s, i, (unsigned long long)src->a[i].x, (unsigned long long)(j.base + j.k),
          (unsigned long long)j.k, j.f, j.run, j.penalty);
      if(base != HOLE)
      {
        m->joins++;
        m->v[m->count - 1].sure = lo;
      }
      if(map_add(m, j.k, j.base + j.k) < 0)
        return -1;
      m->v[m->count - 1].sure_from = src->a[j.f].x;
      base = j.base;
      i = j.f;
      lo = src->a[i].x;
      alone = 0;
      continue;
    }
    if(base != HOLE)
    {
      /* the old piece as far as its frames read right: what's decoded before a break is
         kept */
      uint64_t k;
      if(piece_end(mc, s, src, i, base, lo, end, wrong, &k) < 0)
        return -1;
      m->v[m->count - 1].sure = lo;
      DBG("movie: %llu: frame %zu at %llu: nothing carries on, blank from %llu\n", (unsigned long long)s, i,
          (unsigned long long)src->a[i].x, (unsigned long long)k);
      if(map_add(m, k, HOLE) < 0)
        return -1;
      base = HOLE;
      lo = k;
      m->blanks++;
    }
    alone++;
    i++;
  }
  /* the end: up to the index, and the index, from the piece that has it. Where the old
     piece gives way to it is placed like a join, by what the last frames' bytes can't
     have; after a blank, the index's piece reaches back as far as its bytes read right. */
  if(tail_base != HOLE && base != tail_base)
  {
    const uint64_t xf = src->index_x;
    const uint64_t lo_k = up_to_block(mc, lo);
    const uint64_t hi_k = down_to_block(mc, xf);
    const uint64_t old_room = base != HOLE ? usable(mc, base + lo, s) : 0;
    const uint64_t new_room = usable_before(mc, tail_base + xf, s);
    const uint64_t b0 = down_to_block(mc, lo);
    const int placing = xf > lo && xf - lo <= WINDOW_MAX && hi_k >= lo_k;
    uint64_t kk;
    uint64_t best = HOLE;
    unsigned int best_pen = UINT32_MAX;
    unsigned int tests = 0;
    if(placing)
    {
      const size_t span = (size_t)(xf - lo);
      const size_t first = frame_after(src, lo);
      const size_t blocks = (size_t)((up_to_block(mc, xf) - b0) / mc->block) + 1;
      if(window_room(mc, span + 1, blocks) < 0)
        return -1;
      if(base != HOLE)
        window_side(mc, src, 0, base, base, lo, span, first, s);
      window_side(mc, src, 1, tail_base, base, lo, span, first, s);
    }
    for(kk = hi_k; hi_k >= lo_k && kk >= lo_k && tests < TESTS_MAX; kk -= mc->block, tests++)
    {
      unsigned int pen = 0;
      int ok = xf - kk <= new_room && !head_in(mc, tail_base + kk + (kk == 0 ? 1 : 0), tail_base + xf, s);
      if(ok && base != HOLE && kk > lo && (old_room < kk - lo || head_in(mc, base + lo + 1, base + kk, s)))
        ok = 0;
      if(ok && placing)
      {
        uint64_t y;
        if(base != HOLE)
          for(y = b0; y < kk; y += mc->block)
            pen += mc->viol[0][(y - b0) / mc->block];
        for(y = kk; y < xf; y += mc->block)
          pen += mc->viol[1][(y - b0) / mc->block];
      }
      if(base == HOLE)
      {
        /* back from the index while the bytes read right */
        if(!ok || pen > 0)
          break;
        best = kk;
      }
      else if(ok && (best == HOLE || pen < best_pen))
      {
        best = kk;
        best_pen = pen;
      }
      if(kk < mc->block)
        break;
    }
    if(best == HOLE)
    {
      /* the index's piece starts after what was found: a blank up to it */
      best = src->index_x;
      if(base != HOLE)
      {
        m->v[m->count - 1].sure = lo;
        if(map_add(m, up_to_block(mc, lo), HOLE) < 0)
          return -1;
        m->blanks++;
      }
    }
    else if(base != HOLE)
    {
      m->joins++;
      m->v[m->count - 1].sure = lo;
    }
    if(map_add(m, best, tail_base + best) < 0)
      return -1;
    m->v[m->count - 1].sure_from = src->index_x;
  }
  else if(base == HOLE && tail_base == HOLE)
    m->complete = 0;
  /* video frames wholly in what was found */
  {
    size_t g;
    size_t seg = 0;
    for(g = 0; g < src->count; g++)
    {
      const manchor_t *a = &src->a[g];
      const uint64_t a_end = a->x + a->size + (a->kind == K_AVI ? 8 : 0);
      size_t t;
      int ok = 1;
      if(!a->video)
        continue;
      while(seg + 1 < m->count && m->v[seg + 1].from <= a->x)
        seg++;
      for(t = seg; t < m->count && m->v[t].from < a_end && ok; t++)
        ok = m->v[t].at != HOLE;
      if(ok)
        m->frames++;
    }
  }
  m->complete = m->blanks == 0 && m->frames == src->frames_total;
  return 0;
}

/* Whole: the index where the file's own layout puts it, and frames spread over the file
   where the index puts them. The file's size, or 0. */
static int64_t whole_at(movie_ctx_t *mc, const uint64_t s, const int avi)
{
  msource_t src;
  const int r = avi ? avi_source(mc, s, 1, &src) : mp4_source(mc, s, 1, &src);
  int64_t len = 0;
  if(r <= 0)
    return r;
  if(usable(mc, s, s) >= src.size && (src.index_d == HOLE || src.index_d == s + src.index_x))
  {
    const msplit_t sp = one_piece(s, s);
    const size_t step = src.count > WHOLE_SAMPLE ? src.count / WHOLE_SAMPLE : 1;
    size_t i;
    uint64_t end;
    int ok = 1;
    for(i = 0; i < src.count && ok; i += step)
      ok = check_anchor(mc, &src.a[i], &sp, &end);
    if(ok)
      ok = check_anchor(mc, &src.a[src.count - 1], &sp, &end);
    if(ok)
      len = (int64_t)src.size;
  }
  source_free(&src);
  return len;
}

static int stopping(const rebuild_out_t *out)
{
  return out != NULL && out->stop != NULL && out->stop(out->ctx);
}

static int list_file(movie_ctx_t *mc, const uint64_t owner, const msource_t *src, const mmap_t *m,
    const rebuild_out_t *out, rebuild_movie_stats_t *stats, const int missed)
{
  rebuild_piece_t *pieces = malloc((m->count + 1) * sizeof(rebuild_piece_t));
  rebuild_file_t file;
  unsigned int count = 0;
  size_t i;
  if(pieces == NULL)
    return -1;
  unclaim(mc, owner);
  for(i = 0; i < m->count; i++)
  {
    const uint64_t end = i + 1 < m->count ? m->v[i + 1].from : src->size;
    const uint64_t sure = m->v[i].sure < end ? m->v[i].sure : end;
    const uint64_t sure_from = m->v[i].sure_from > m->v[i].from ? m->v[i].sure_from : m->v[i].from;
    const uint64_t c0 = m->v[i].at + (sure_from - m->v[i].from);
    if(end <= m->v[i].from)
      continue;
    if(count > 0 && ((pieces[count - 1].offset == HOLE && m->v[i].at == HOLE)
          || (pieces[count - 1].offset != HOLE && m->v[i].at != HOLE
            && pieces[count - 1].offset + pieces[count - 1].length == m->v[i].at)))
    {
      if(m->v[i].at != HOLE && sure > sure_from && claim(mc, c0, m->v[i].at + (sure - m->v[i].from), owner) < 0)
      {
        free(pieces);
        return -1;
      }
      pieces[count - 1].length += end - m->v[i].from;
      continue;
    }
    pieces[count].offset = m->v[i].at;
    pieces[count].length = end - m->v[i].from;
    DBG("movie: %llu: piece from %llu at %llu (to %llu)\n", (unsigned long long)owner, (unsigned long long)m->v[i].from,
        (unsigned long long)m->v[i].at, (unsigned long long)end);
    if(m->v[i].at != HOLE && sure > sure_from && claim(mc, c0, m->v[i].at + (sure - m->v[i].from), owner) < 0)
    {
      free(pieces);
      return -1;
    }
    count++;
  }
  memset(&file, 0, sizeof(file));
  file.ext = src->ext;
  file.header = "own";
  file.pieces = pieces;
  file.piece_count = count;
  file.size = src->size;
  file.proven = 0;
  file.likely = m->joins;
  file.parts = m->frames;
  file.parts_total = src->frames_total;
  file.picture = m->complete ? 1.0 : 0;
  file.first_offset = owner;
  file.time = src->time;
  stats->joins += m->joins;
  if(missed)
    stats->missed++;
  else if(m->complete)
    stats->files++;
  else
    stats->partial++;
  if(out != NULL && out->file != NULL)
    out->file(out->ctx, &file);
  free(pieces);
  return 0;
}

static int rebuild_one(movie_ctx_t *mc, const uint64_t s, const int avi, const rebuild_out_t *out,
    rebuild_movie_stats_t *stats)
{
  msource_t src;
  mmap_t m;
  int r;
  int result = 0;
  mc->checks = 0;
  r = avi ? avi_source(mc, s, 0, &src) : mp4_source(mc, s, 0, &src);
  if(r <= 0)
  {
    DBG("movie: %llu: no index fits\n", (unsigned long long)s);
    return r;
  }
  DBG("movie: %llu: %zu frames, size %llu, index at %llu (disk %llu), score %d\n", (unsigned long long)s, src.count,
      (unsigned long long)src.size, (unsigned long long)src.index_x, (unsigned long long)src.index_d, src.score);
  if(follow(mc, s, &src, &m) < 0)
    result = -1;
  else
  {
    DBG("movie: %llu: %u of %u frames, %u joins, %u blanks%s\n", (unsigned long long)s, m.frames,
        src.frames_total, m.joins, m.blanks, m.complete ? ", complete" : "");
    if(m.frames > 0 && (m.joins > 0 || m.blanks > 0))
      result = list_file(mc, s, &src, &m, out, stats, 0);
    else if(m.complete)
    {
      stats->whole++;
      stats->broken--;
    }
  }
  free(m.v);
  source_free(&src);
  return result;
}

int movie_finish(movie_ctx_t *mc, const rebuild_out_t *out, rebuild_movie_stats_t *stats)
{
  typedef struct
  {
    uint64_t s;
    int avi;
  } mhead_t;
  mhead_t *broken = NULL;
  size_t broken_count = 0;
  size_t broken_room = 0;
  mhead_t *missed = NULL;
  size_t missed_count = 0;
  size_t missed_room = 0;
  size_t i;
  int result = 0;
  unsigned int pass;
  qsort(mc->heads, mc->head_count, sizeof(uint64_t), by_u64);
  qsort(mc->avi_heads, mc->avi_count, sizeof(uint64_t), by_u64);
  qsort(mc->moovs, mc->moov_count, sizeof(mindex_t), by_index);
  qsort(mc->idx1s, mc->idx1_count, sizeof(mindex_t), by_index);
  if(sort_starts(mc) < 0)
    return -1;
  DBG("movie: %zu MP4 headers, %zu AVI headers, %zu moov, %zu idx1, %zu frame starts%s\n", mc->head_count,
      mc->avi_count, mc->moov_count, mc->idx1_count, mc->st_count, mc->full ? " (full)" : "");
  /* 1. Each file from its header: whole, or not. */
  for(pass = 0; pass < 2; pass++)
  {
    const uint64_t *heads = pass == 0 ? mc->heads : mc->avi_heads;
    const size_t count = pass == 0 ? mc->head_count : mc->avi_count;
    for(i = 0; i < count; i++)
    {
      const uint64_t s = heads[i];
      int64_t len;
      if(is_claimed(mc, s))
        continue;
      stats->found++;
      mc->checks = 0;
      len = whole_at(mc, s, pass == 1);
      if(len < 0)
      {
        result = -1;
        goto done;
      }
      if(len > 0)
      {
        stats->whole++;
        if(claim(mc, s, s + (uint64_t)len, s) < 0)
        {
          result = -1;
          goto done;
        }
        if(out != NULL && out->listed != NULL && !out->listed(out->ctx, s))
        {
          if(grow((void **)&missed, &missed_room, missed_count, sizeof(mhead_t)) < 0)
          {
            result = -1;
            goto done;
          }
          missed[missed_count].s = s;
          missed[missed_count].avi = pass == 1;
          missed_count++;
        }
        continue;
      }
      if(claim(mc, s, s + 8, s) < 0 || grow((void **)&broken, &broken_room, broken_count, sizeof(mhead_t)) < 0)
      {
        result = -1;
        goto done;
      }
      broken[broken_count].s = s;
      broken[broken_count].avi = pass == 1;
      broken_count++;
    }
  }
  stats->broken = (unsigned int)broken_count;
  /* 2. Each that isn't whole, put back together. */
  for(i = 0; i < broken_count; i++)
  {
    if(stopping(out))
    {
      stats->stopped = 1;
      break;
    }
    if(rebuild_one(mc, broken[i].s, broken[i].avi, out, stats) < 0)
    {
      result = -1;
      break;
    }
    if(out != NULL && out->progress != NULL)
      out->progress(out->ctx, "movies", i + 1, broken_count);
  }
  /* 3. Whole ones the scan didn't list. */
  for(i = 0; i < missed_count && result == 0 && !stats->stopped; i++)
  {
    msource_t src;
    mmap_t m;
    const uint64_t s = missed[i].s;
    int r;
    unclaim(mc, s);
    r = missed[i].avi ? avi_source(mc, s, 1, &src) : mp4_source(mc, s, 1, &src);
    if(r < 0)
    {
      result = -1;
      break;
    }
    if(r == 0)
      continue;
    memset(&m, 0, sizeof(m));
    if(map_add(&m, 0, s) < 0)
      result = -1;
    else
    {
      m.complete = 1;
      m.frames = src.frames_total;
      result = list_file(mc, s, &src, &m, out, stats, 1);
    }
    free(m.v);
    source_free(&src);
  }
done:
  free(broken);
  free(missed);
  return result;
}

movie_ctx_t *movie_new(const reader_t *disk, const rebuild_range_t *ranges, const unsigned int range_count,
    const unsigned int block, const uint64_t origin, const unsigned int formats)
{
  movie_ctx_t *mc = calloc(1, sizeof(movie_ctx_t));
  if(mc == NULL)
    return NULL;
  mc->disk = *disk;
  mc->ranges = ranges;
  mc->range_count = range_count;
  mc->block = block > 0 ? block : 512;
  mc->origin = origin;
  mc->formats = formats;
  return mc;
}

int movie_no_memory(const movie_ctx_t *mc)
{
  return mc->no_memory;
}

void movie_free(movie_ctx_t *mc)
{
  unsigned int s;
  if(mc == NULL)
    return;
  free(mc->heads);
  free(mc->avi_heads);
  free(mc->moovs);
  free(mc->idx1s);
  free(mc->st_at);
  free(mc->st_len);
  free(mc->st_idx);
  free(mc->claims);
  for(s = 0; s < 2; s++)
  {
    free(mc->win[s]);
    free(mc->mask[s]);
    free(mc->viol[s]);
  }
  free(mc);
}
