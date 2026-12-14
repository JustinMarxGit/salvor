/*
 * salvor-engine — Rebuild fragmented files: formats made of units that follow one another.
 * The method is in docs/research/rebuild-fragmented-files.md ("PNG, Ogg, FLAC and MP3").
 *
 * A PNG is a run of chunks, an Ogg file of pages, a FLAC file of frames, an MP3 of frames,
 * a transport stream of packets: each unit starts where the one before it ends, says (or
 * shows) how long it is, and most carry a checksum over all of it (a PNG chunk's and an Ogg
 * page's CRC-32, a FLAC frame's CRC-16). A file is followed from its header unit by unit. Where a unit doesn't check out,
 * the file broke inside it or just before it, at a block boundary, and the piece that
 * carries it on is found by the units after it: the catalogue gives every place one of
 * them lies on the disk (by its stream and number, or by its place in a block). A join is
 * taken where the unit across the break checks out with that piece's bytes after it, and
 * is proven when that unit's check is a checksum. Where no piece carries the file on, an
 * Ogg or FLAC file goes on from the next of its units that is found (it plays with a gap);
 * a PNG, an MP3 or a transport stream ends there.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define _FILE_OFFSET_BITS 64
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rebuild_chain.h"

#ifdef CHAIN_DEBUG
#define DBG(...) fprintf(stderr, __VA_ARGS__)
#else
#define DBG(...) do { } while(0)
#endif

#define HOLE CHAIN_HOLE
#define UNITS_MAX (8u << 20)       /* units catalogued, all formats */
#define CACHE_SIZE (64u << 10)
#define READ_PART (16u << 10)      /* a read through the cache, at most */
#define CANDS_MAX 512              /* places tried at one break */
#define TRIES_MAX 8192             /* joins tried at one break */
#define LAND_UNITS 64              /* units walked to reach a later one */
#define FILE_BUDGET (4ull << 30)   /* bytes checked for one file */
#define GET_MAX (16u << 20)        /* a unit read whole, at most */
#define TAIL_SCAN 8192u            /* the end of a chunk is looked at again with this... */
#define TAIL_MORE 8192u            /* ...and this much after it, read for the purpose */

typedef struct
{
  uint64_t at;
  uint32_t key;             /* the format's: what a unit is looked up by, or filtered by */
  uint32_t len;
} cent_t;

typedef struct
{
  cent_t *v;
  size_t count;
  size_t room;
} cunits_t;

typedef struct
{
  uint64_t *v;
  size_t count;
  size_t room;
} cheads_t;

typedef struct
{
  uint64_t start;
  uint64_t end;
  uint64_t owner;
} cclaim_t;

struct chain_ctx
{
  reader_t disk;
  const rebuild_range_t *ranges;
  unsigned int range_count;
  unsigned int block;
  uint64_t origin;
  unsigned int formats;
  uint64_t scanned_to;
  cheads_t heads[F_COUNT];
  cunits_t units[F_COUNT];
  size_t unit_total;
  cclaim_t *claims;
  size_t claim_count;
  size_t claim_room;
  uint64_t scan_state[F_COUNT][CHAIN_SCAN_STATE / 8];
  int no_memory;
  int full;
  uint64_t cache_at;
  unsigned int cache_n;
  unsigned char *cache;
  unsigned char *buf;       /* walk_get */
  size_t buf_room;
  unsigned char *ext;       /* a chunk's end, and what follows it */
};

static const cfmt_t *const formats[F_COUNT] = { &chain_png, &chain_ogg, &chain_flac, &chain_mp3, &chain_ts, &chain_m2ts };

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

unsigned int chain_block(const chain_ctx_t *cc)
{
  return cc->block;
}

uint32_t chain_res(const chain_ctx_t *cc, const uint64_t at)
{
  return (uint32_t)mod_of((int64_t)(at - cc->origin), cc->block);
}

void *chain_scan_state(chain_ctx_t *cc, const unsigned int fmt)
{
  return cc->scan_state[fmt];
}

/* ======================================================================================
   Checksums.
   ====================================================================================== */

static uint32_t ogg_table[256];
static uint16_t crc16_table[256];
static uint16_t arc_table[256];
static uint8_t crc8_table[256];
static int tables_ready;

static void tables_init(void)
{
  unsigned int i;
  for(i = 0; i < 256; i++)
  {
    uint32_t r = (uint32_t)i << 24;
    uint16_t c = (uint16_t)(i << 8);
    uint16_t a = (uint16_t)i;
    uint8_t e = (uint8_t)i;
    unsigned int k;
    for(k = 0; k < 8; k++)
    {
      r = r & 0x80000000u ? (r << 1) ^ 0x04C11DB7u : r << 1;
      c = (uint16_t)(c & 0x8000u ? (unsigned int)(c << 1) ^ 0x8005u : (unsigned int)(c << 1));
      a = (uint16_t)(a & 1u ? (a >> 1) ^ 0xA001u : a >> 1);
      e = (uint8_t)(e & 0x80u ? (unsigned int)(e << 1) ^ 0x07u : (unsigned int)(e << 1));
    }
    ogg_table[i] = r;
    crc16_table[i] = c;
    arc_table[i] = a;
    crc8_table[i] = e;
  }
  tables_ready = 1;
}

uint32_t chain_ogg_crc(uint32_t crc, const unsigned char *p, size_t n)
{
  if(!tables_ready)
    tables_init();
  while(n-- > 0)
    crc = (crc << 8) ^ ogg_table[((crc >> 24) ^ *p++) & 0xFF];
  return crc;
}

uint16_t chain_crc16(uint16_t crc, const unsigned char *p, size_t n)
{
  if(!tables_ready)
    tables_init();
  while(n-- > 0)
    crc = (uint16_t)((crc << 8) ^ crc16_table[((crc >> 8) ^ *p++) & 0xFF]);
  return crc;
}

uint16_t chain_crc16_arc(uint16_t crc, const unsigned char *p, size_t n)
{
  if(!tables_ready)
    tables_init();
  while(n-- > 0)
    crc = (uint16_t)((crc >> 8) ^ arc_table[(crc ^ *p++) & 0xFF]);
  return crc;
}

uint8_t chain_crc8(const unsigned char *p, size_t n)
{
  uint8_t crc = 0;
  if(!tables_ready)
    tables_init();
  while(n-- > 0)
    crc = crc8_table[crc ^ *p++];
  return crc;
}

/* ======================================================================================
   The catalogue.
   ====================================================================================== */

void chain_add_head(chain_ctx_t *cc, const uint64_t at, const unsigned int fmt)
{
  cheads_t *h = &cc->heads[fmt];
  if(cc->no_memory)
    return;
  if(h->count > 0 && h->v[h->count - 1] == at)
    return;
  if(grow((void **)&h->v, &h->room, h->count, sizeof(uint64_t)) < 0)
  {
    cc->no_memory = 1;
    return;
  }
  h->v[h->count++] = at;
}

void chain_add_unit(chain_ctx_t *cc, const uint64_t at, const unsigned int fmt, const uint32_t key, const uint32_t len)
{
  cunits_t *u = &cc->units[fmt];
  if(cc->no_memory || cc->full)
    return;
  if(cc->unit_total >= UNITS_MAX)
  {
    cc->full = 1;
    return;
  }
  if(u->count > 0 && u->v[u->count - 1].at == at)
    return;
  if(grow((void **)&u->v, &u->room, u->count, sizeof(cent_t)) < 0)
  {
    cc->no_memory = 1;
    return;
  }
  u->v[u->count].at = at;
  u->v[u->count].key = key;
  u->v[u->count].len = len;
  u->count++;
  cc->unit_total++;
}

void chain_chunk(void *ctx, const unsigned char *p, const size_t n, const uint64_t offset, const uint64_t range_end)
{
  chain_ctx_t *cc = (chain_ctx_t *)ctx;
  const size_t from = offset < cc->scanned_to ? (size_t)(cc->scanned_to - offset) : 0;
  unsigned int f;
  (void)range_end;
  if(cc->no_memory || from >= n)
  {
    if(offset + n > cc->scanned_to)
      cc->scanned_to = offset + n;
    return;
  }
  if(offset + n < range_end && n - from > TAIL_SCAN)
  {
    /* units that start near the chunk's end are looked at with what follows them */
    const size_t limit = n - TAIL_SCAN;
    int got;
    for(f = 0; f < F_COUNT; f++)
      if(cc->formats & formats[f]->flag)
        formats[f]->scan(cc, p, n, offset, from, limit);
    got = read_at(&cc->disk, cc->ext, TAIL_SCAN + TAIL_MORE, offset + limit);
    if(got < (int)TAIL_SCAN)
    {
      for(f = 0; f < F_COUNT; f++)
        if(cc->formats & formats[f]->flag)
          formats[f]->scan(cc, p, n, offset, limit, n);
    }
    else
      for(f = 0; f < F_COUNT; f++)
        if(cc->formats & formats[f]->flag)
          formats[f]->scan(cc, cc->ext, (size_t)got, offset + limit, 0, TAIL_SCAN);
  }
  else
    for(f = 0; f < F_COUNT; f++)
      if(cc->formats & formats[f]->flag)
        formats[f]->scan(cc, p, n, offset, from, n);
  cc->scanned_to = offset + n;
}

static const chain_ctx_t *sort_ctx;
static int sort_keyed;

static int by_u64(const void *a, const void *b)
{
  const uint64_t x = *(const uint64_t *)a;
  const uint64_t y = *(const uint64_t *)b;
  return x < y ? -1 : x > y;
}

static uint32_t sort_key(const cent_t *e)
{
  return sort_keyed ? e->key : chain_res(sort_ctx, e->at);
}

static int by_key(const void *a, const void *b)
{
  const cent_t *x = (const cent_t *)a;
  const cent_t *y = (const cent_t *)b;
  const uint32_t kx = sort_key(x);
  const uint32_t ky = sort_key(y);
  if(kx != ky)
    return kx < ky ? -1 : 1;
  return x->at < y->at ? -1 : x->at > y->at;
}

void chain_lookup(const chain_ctx_t *cc, const unsigned int fmt, const uint32_t which, size_t *lo, size_t *hi)
{
  const cunits_t *u = &cc->units[fmt];
  const int keyed = formats[fmt]->keyed;
  size_t a = 0;
  size_t b = u->count;
  while(a < b)
  {
    const size_t m = (a + b) / 2;
    const uint32_t k = keyed ? u->v[m].key : chain_res(cc, u->v[m].at);
    if(k < which)
      a = m + 1;
    else
      b = m;
  }
  *lo = a;
  b = u->count;
  while(a < b)
  {
    const size_t m = (a + b) / 2;
    const uint32_t k = keyed ? u->v[m].key : chain_res(cc, u->v[m].at);
    if(k <= which)
      a = m + 1;
    else
      b = m;
  }
  *hi = a;
}

void chain_lookup_range(const chain_ctx_t *cc, const unsigned int fmt, const uint32_t from, const uint32_t to, size_t *lo,
    size_t *hi)
{
  const cunits_t *u = &cc->units[fmt];
  size_t a = 0;
  size_t b = u->count;
  while(a < b)
  {
    const size_t m = (a + b) / 2;
    if(u->v[m].key < from)
      a = m + 1;
    else
      b = m;
  }
  *lo = a;
  b = u->count;
  while(a < b)
  {
    const size_t m = (a + b) / 2;
    if(u->v[m].key <= to)
      a = m + 1;
    else
      b = m;
  }
  *hi = a;
}

uint64_t chain_unit_at(const chain_ctx_t *cc, const unsigned int fmt, const size_t k, uint32_t *key, uint32_t *len)
{
  const cent_t *e = &cc->units[fmt].v[k];
  if(key != NULL)
    *key = e->key;
  if(len != NULL)
    *len = e->len;
  return e->at;
}

/* ======================================================================================
   The space: its ranges, and what files have claimed.
   ====================================================================================== */

static const rebuild_range_t *range_of(const chain_ctx_t *cc, const uint64_t off)
{
  unsigned int a = 0;
  unsigned int b = cc->range_count;
  while(a < b)
  {
    const unsigned int m = (a + b) / 2;
    if(cc->ranges[m].end < off)
      a = m + 1;
    else
      b = m;
  }
  return a < cc->range_count && cc->ranges[a].start <= off ? &cc->ranges[a] : NULL;
}

static size_t claim_after(const chain_ctx_t *cc, const uint64_t off)
{
  size_t a = 0;
  size_t b = cc->claim_count;
  while(a < b)
  {
    const size_t m = (a + b) / 2;
    if(cc->claims[m].end <= off)
      a = m + 1;
    else
      b = m;
  }
  return a;
}

/* How many bytes from off a file owned by owner may use. */
static uint64_t usable(const chain_ctx_t *cc, const uint64_t off, const uint64_t owner)
{
  const rebuild_range_t *r = off == HOLE ? NULL : range_of(cc, off);
  uint64_t end;
  size_t k;
  if(r == NULL)
    return 0;
  end = r->end + 1;
  for(k = claim_after(cc, off); k < cc->claim_count && cc->claims[k].start < end; k++)
    if(cc->claims[k].owner != owner)
    {
      if(cc->claims[k].start <= off)
        return 0;
      end = cc->claims[k].start;
      break;
    }
  return end - off;
}

int chain_claimed(const chain_ctx_t *cc, const uint64_t at, const uint64_t owner)
{
  return usable(cc, at, owner) == 0;
}

static int is_claimed(const chain_ctx_t *cc, const uint64_t off)
{
  const size_t k = claim_after(cc, off);
  return k < cc->claim_count && cc->claims[k].start <= off;
}

static int claim(chain_ctx_t *cc, const uint64_t start, const uint64_t end, const uint64_t owner)
{
  size_t k;
  if(end <= start)
    return 0;
  if(grow((void **)&cc->claims, &cc->claim_room, cc->claim_count, sizeof(cclaim_t)) < 0)
    return -1;
  k = claim_after(cc, start);
  memmove(&cc->claims[k + 1], &cc->claims[k], (cc->claim_count - k) * sizeof(cclaim_t));
  cc->claims[k].start = start;
  cc->claims[k].end = end;
  cc->claims[k].owner = owner;
  cc->claim_count++;
  return 0;
}

static void unclaim(chain_ctx_t *cc, const uint64_t owner)
{
  size_t i;
  size_t k = 0;
  for(i = 0; i < cc->claim_count; i++)
    if(cc->claims[i].owner != owner)
      cc->claims[k++] = cc->claims[i];
  cc->claim_count = k;
}

/* Another file's header (of any of these formats) on the disk in [from, to). */
static int head_in(const chain_ctx_t *cc, const uint64_t from, const uint64_t to, const uint64_t owner)
{
  unsigned int f;
  for(f = 0; f < F_COUNT; f++)
  {
    const cheads_t *h = &cc->heads[f];
    size_t a = 0;
    size_t b = h->count;
    while(a < b)
    {
      const size_t m = (a + b) / 2;
      if(h->v[m] < from)
        a = m + 1;
      else
        b = m;
    }
    for(; a < h->count && h->v[a] < to; a++)
      if(h->v[a] != owner)
        return 1;
  }
  return 0;
}

/* ======================================================================================
   Reading a file through the pieces it is put together from.
   ====================================================================================== */

static int fetch(chain_ctx_t *cc, const uint64_t d, unsigned char *out, const unsigned int n)
{
  if(!(cc->cache_n > 0 && d >= cc->cache_at && d + n <= cc->cache_at + cc->cache_n))
  {
    const uint64_t at = d - d % 4096;
    const int got = read_at(&cc->disk, cc->cache, CACHE_SIZE, at);
    cc->cache_n = 0;
    if(got <= 0)
      return 0;
    cc->cache_at = at;
    cc->cache_n = (unsigned int)got;
    if(d + n > at + (uint64_t)got)
      return 0;
  }
  memcpy(out, cc->cache + (d - cc->cache_at), n);
  return 1;
}

int chain_read(chain_ctx_t *cc, const uint64_t d, void *out, const size_t n, const uint64_t owner)
{
  unsigned char *o = (unsigned char *)out;
  size_t done = 0;
  if(usable(cc, d, owner) < n)
    return 0;
  while(done < n)
  {
    const unsigned int part = n - done > READ_PART ? READ_PART : (unsigned int)(n - done);
    if(!fetch(cc, d + done, o + done, part))
      return 0;
    done += part;
  }
  return 1;
}

/* The piece file offset y lies in. */
static size_t seg_of(const cwalk_t *w, const uint64_t y)
{
  size_t a = 0;
  size_t b = w->count;
  while(a < b)
  {
    const size_t m = (a + b) / 2;
    if(w->v[m].from <= y)
      a = m + 1;
    else
      b = m;
  }
  return a > 0 ? a - 1 : 0;
}

uint64_t walk_disk(const cwalk_t *w, const uint64_t y)
{
  const size_t k = seg_of(w, y);
  if(w->count == 0 || y < w->v[k].from || w->v[k].at == HOLE)
    return HOLE;
  return w->v[k].at + (y - w->v[k].from);
}

/* From file offset y: where it is on the disk, and how many bytes on from there can be read
   in one go (in its piece, the file's own or no one's). */
static uint64_t span(const cwalk_t *w, const uint64_t y, uint64_t *d)
{
  const size_t k = seg_of(w, y);
  uint64_t n;
  if(w->count == 0 || y < w->v[k].from || w->v[k].at == HOLE)
    return 0;
  *d = w->v[k].at + (y - w->v[k].from);
  n = usable(w->cc, *d, w->s);
  if(k + 1 < w->count && w->v[k + 1].from - y < n)
    n = w->v[k + 1].from - y;
  return n;
}

int walk_read(cwalk_t *w, const uint64_t y, void *out, const size_t n)
{
  unsigned char *o = (unsigned char *)out;
  size_t done = 0;
  while(done < n)
  {
    uint64_t d;
    uint64_t len = span(w, y + done, &d);
    if(len == 0)
      return 0;
    if(len > n - done)
      len = n - done;
    if(len > READ_PART)
      len = READ_PART;
    if(!fetch(w->cc, d, o + done, (unsigned int)len))
      return 0;
    done += (size_t)len;
  }
  return 1;
}

int walk_feed(cwalk_t *w, const uint64_t y, const uint64_t n, void (*feed)(void *ctx, const unsigned char *p, size_t n),
    void *ctx)
{
  unsigned char part[READ_PART];
  uint64_t done = 0;
  if(n > w->budget)
    return 0;
  w->budget -= n;
  while(done < n)
  {
    const size_t len = n - done > READ_PART ? READ_PART : (size_t)(n - done);
    if(!walk_read(w, y + done, part, len))
      return 0;
    feed(ctx, part, len);
    done += len;
  }
  return 1;
}

size_t walk_get(cwalk_t *w, const uint64_t y, size_t n, const unsigned char **p)
{
  chain_ctx_t *cc = w->cc;
  size_t done = 0;
  if(n > GET_MAX)
    n = GET_MAX;
  if(n > cc->buf_room)
  {
    unsigned char *b = realloc(cc->buf, n);
    if(b == NULL)
    {
      cc->no_memory = 1;
      *p = cc->buf;
      return 0;
    }
    cc->buf = b;
    cc->buf_room = n;
  }
  while(done < n)
  {
    uint64_t d;
    uint64_t len = span(w, y + done, &d);
    if(len == 0)
      break;
    if(len > n - done)
      len = n - done;
    while(len > 0)
    {
      const unsigned int part = len > READ_PART ? READ_PART : (unsigned int)len;
      if(!fetch(cc, d, cc->buf + done, part))
      {
        *p = cc->buf;
        return done;
      }
      done += part;
      d += part;
      len -= part;
    }
  }
  if(w->budget < done)
    w->budget = 0;
  else
    w->budget -= done;
  *p = cc->buf;
  return done;
}

/* ======================================================================================
   Following a file.
   ====================================================================================== */

static int map_add(cwalk_t *w, const uint64_t from, const uint64_t at)
{
  while(w->count > 0 && w->v[w->count - 1].from >= from)
    w->count--;
  if(grow((void **)&w->v, &w->room, w->count, sizeof(cseg_t)) < 0)
    return -1;
  w->v[w->count].from = from;
  w->v[w->count].at = at;
  w->v[w->count].sure_from = from;
  w->v[w->count].sure = HOLE;
  w->count++;
  return 0;
}

uint32_t walk_res(const cwalk_t *w, const uint64_t y)
{
  const size_t k = seg_of(w, y);
  return chain_res(w->cc, w->v[k].at + (y - w->v[k].from));
}

uint64_t walk_piece_from(const cwalk_t *w, const uint64_t y)
{
  return w->count == 0 ? 0 : w->v[seg_of(w, y)].from;
}

typedef struct
{
  uint64_t b;               /* in the file: where the new piece starts */
  uint64_t c;               /* on the disk */
  uint64_t cand;            /* the unit it was found by, on the disk */
  int proof;
} cjoin_t;

/* The unit catalogued, at y in the file, can be the one due there: 0 when its check shows
   it can't follow the unit before it; else 1, and *link what the check proves of its place
   (nothing when the unit doesn't check out: it may run on into another break). */
static int lands_well(cwalk_t *w, const uint64_t y, int *link)
{
  cunit_t u;
  const int r = w->fmt->unit(w, y, &u);
  *link = r == U_OK ? u.link : P_NONE;
  return u.link != P_NOT;
}

/* With the piece at c carrying the file on from b, the units from w->from check out up to
   the unit catalogued at cand, which lies exactly where one of them starts, and is the one
   due there. *proof: what the check of the unit across b proves (P_FORM when b falls
   between two units); *link: what the check of the one at cand proves of its place. */
static int lands_on(cwalk_t *w, const uint64_t b, const uint64_t cand, int *proof, int *link)
{
  const cstate_t saved = w->st;
  uint64_t y = w->from;
  unsigned int n = 0;
  int ok = 0;
  w->st = w->st_from;
  *proof = P_FORM;
  while(n < LAND_UNITS)
  {
    cunit_t u;
    if(y >= b)
    {
      const uint64_t d = walk_disk(w, y);
      if(d == cand)
      {
        ok = lands_well(w, y, link);
        break;
      }
      if(d > cand)
        break;
    }
    if(w->fmt->unit(w, y, &u) != U_OK || u.len == 0)
      break;
    if(y < b && y + u.len > b)
      *proof = u.proof;
    w->fmt->take(w, y, &u);
    y += u.len;
    n++;
  }
  w->st = saved;
  return ok;
}

/* The disk from c to to holds some of what the file has already, up to b: a piece can't
   be in a file twice. */
static int in_file(const cwalk_t *w, const uint64_t b, const uint64_t c, const uint64_t to)
{
  size_t i;
  for(i = 0; i < w->count; i++)
  {
    const uint64_t end = i + 1 < w->count ? w->v[i + 1].from : b;
    if(w->v[i].at == HOLE || end <= w->v[i].from)
      continue;
    if(c < w->v[i].at + (end - w->v[i].from) && to > w->v[i].at)
      return 1;
  }
  return 0;
}

/* Tries the piece at c carrying the file on from b. exact: the unit at x lies whole across
   the break with its own length (len), or is itself at the piece's start (len 0). */
static int try_at(cwalk_t *w, const uint64_t x, const uint64_t b, const uint64_t c, const uint64_t cand,
    const int exact, const uint64_t len, int *proof, int *link)
{
  const size_t count = w->count;
  const cseg_t last = w->v[count - 1];
  int ok = 0;
  *link = P_NONE;
  if(b <= last.from || chain_res(w->cc, c) != 0 || usable(w->cc, c, w->s) == 0 || in_file(w, b, c, cand + 1))
    return 0;
  if(map_add(w, b, c) < 0)
    return -1;
  if(exact && (len > 0 || b == x))
  {
    cunit_t u;
    const cstate_t saved = w->st;
    ok = w->fmt->unit(w, x, &u) == U_OK && (len == 0 || u.len == len);
    *proof = len > 0 ? u.proof : P_FORM;
    if(ok && len == 0)
    {
      *link = u.link;
      ok = u.link != P_NOT;
    }
    else if(ok)
    {
      /* and the unit after it, the one catalogued */
      w->fmt->take(w, x, &u);
      ok = lands_well(w, x + len, link);
    }
    w->st = saved;
  }
  else
    ok = lands_on(w, b, cand, proof, link);
  w->count = count;
  w->v[count - 1] = last;
  return ok && *link >= w->fmt->need_link;
}

/* The first block boundary at or after x in the piece x is in, as a file offset. */
static uint64_t boundary_from(const cwalk_t *w, const uint64_t x)
{
  const uint32_t r = walk_res(w, x);
  return r == 0 ? x : x + (w->cc->block - r);
}

/* Where the file broke, from w->known on (the unit at x didn't check out): the piece that
   carries it on, found by the units from x on. 1 with *j; 0 when there is none, or when a
   check that proves nothing has more than one (of those, the one whose first unit alone
   is shown to follow on is taken); -1 out of memory. */
static int find_join(cwalk_t *w, const uint64_t x, const cunit_t *cut, cjoin_t *j)
{
  chain_ctx_t *cc = w->cc;
  const cfmt_t *fmt = w->fmt;
  const unsigned int block = cc->block;
  const uint64_t len = cut->hdr > 0 && cut->len > cut->hdr ? cut->len : 0;
  ccand_t *v;
  uint64_t d;
  uint64_t room;
  uint64_t b_lo;
  uint64_t b_hi;
  size_t n;
  size_t i;
  unsigned int tries = 0;
  int found = 0;
  int found_link = P_NONE;
  int alike = 0;
  uint64_t found_c = HOLE;
  room = span(w, w->known, &d);
  b_lo = boundary_from(w, w->known);
  b_hi = x + (len > 0 ? len - 1 : fmt->max_unit);
  if(b_hi > w->known + room)
    b_hi = w->known + room;
  if(b_hi < b_lo)
    return 0;
  memset(j, 0, sizeof(*j));
  v = malloc(CANDS_MAX * sizeof(ccand_t));
  if(v == NULL)
    return -1;
  n = fmt->next(w, x, len, v, CANDS_MAX, 0);
  for(i = 0; i < n && tries < TRIES_MAX; i++)
  {
    const ccand_t *cand = &v[i];
    uint64_t b = b_lo + (b_hi - b_lo) / block * block;
    int ok = 0;
    int proof = P_NONE;
    int link = P_NONE;
    uint64_t jb = 0;
    uint64_t jc = 0;
    if(usable(cc, cand->at, w->s) == 0)
      continue;
    /* latest break first: of breaks that all check out, the one that keeps the most of the
       piece known to be the file's */
    for(;; b -= block)
    {
      uint64_t lo = cand->lo;
      uint64_t hi = cand->hi;
      int exact = 0;
      if(cand->after_cut)
      {
        if(len > 0 && b >= x + cut->hdr)
        {
          lo = hi = len;
          exact = 1;
        }
        else
        {
          lo = fmt->min_unit;
          hi = fmt->max_unit;
        }
      }
      else if(lo == 0 && hi == 0)
        exact = b <= x;
      if(!(lo == 0 && hi == 0 && b > x) && x + hi >= b)
      {
        /* the unit catalogued lies x + lo - b to x + hi - b into the new piece */
        const uint64_t near = x + lo > b ? x + lo - b : 0;
        const uint64_t far = x + hi - b;
        if(cand->at >= near)
        {
          uint64_t c = cand->at - near;
          c -= chain_res(cc, c);
          for(; tries < TRIES_MAX; c -= block)
          {
            const int r = try_at(w, x, b, c, cand->at, exact && lo == hi, lo, &proof, &link);
            if(r < 0)
            {
              free(v);
              return -1;
            }
            tries++;
            if(r > 0)
            {
              ok = 1;
              jb = b;
              jc = c;
              break;
            }
            if(c < block || cand->at - (c - block) > far)
              break;
          }
        }
      }
      if(ok || b < b_lo + block || tries >= TRIES_MAX)
        break;
    }
    if(ok && ((jb > w->known && head_in(cc, walk_disk(w, w->known), walk_disk(w, jb - 1) + 1, w->s))
          || head_in(cc, jc, cand->at + 1, w->s)))
      ok = 0;
    if(!ok || (found && found_c == jc))
      continue;
    if(found && proof != P_SUM && link <= found_link)
    {
      /* two pieces carry it on: a check that can't tell them apart */
      if(link == found_link)
      {
        DBG("chain: %llu: at %llu two pieces fit (%llu, %llu)\n", (unsigned long long)w->s,
            (unsigned long long)x, (unsigned long long)found_c, (unsigned long long)jc);
        alike = 1;
      }
      continue;
    }
    if(found && link > found_link)
      DBG("chain: %llu: at %llu of two pieces, %llu follows on (not %llu)\n", (unsigned long long)w->s,
          (unsigned long long)x, (unsigned long long)jc, (unsigned long long)found_c);
    found = 1;
    found_c = jc;
    found_link = link;
    alike = 0;
    j->b = jb;
    j->c = jc;
    j->cand = cand->at;
    j->proof = proof;
    if(proof == P_SUM)
      break;
  }
  free(v);
  return found && !alike;
}

typedef struct
{
  uint64_t end;             /* the file's bytes: up to the end of its last unit */
  uint64_t known;           /* of those, checked (a unit's check can cover only its start) */
  unsigned int units;
  unsigned int joins;
  unsigned int proven;
  unsigned int gaps;
  int complete;
} cresult_t;

static int stopping(const rebuild_out_t *out)
{
  return out != NULL && out->stop != NULL && out->stop(out->ctx);
}

/* Follows the file whose header is at s, joining pieces when joins is set. 1 when it is
   one this can follow, 0 when not, -1 out of memory. */
static int follow(chain_ctx_t *cc, const cfmt_t *fmt, const uint64_t s, const int joins, cwalk_t *w, cresult_t *res)
{
  uint64_t x = 0;
  unsigned int units_from = 0;
  /* SKIP_TO_END: the file as it was at the gap, back to which it goes unless it then
     runs to its end */
  int gap_open = 0;
  size_t gap_count = 0;
  cseg_t gap_last;
  cresult_t gap_res;
  uint64_t gap_known = 0;
  cstate_t gap_st;
  uint64_t broke_at = HOLE;   /* the last unit tried showed a break before it */
  memset(res, 0, sizeof(*res));
  memset(w, 0, sizeof(*w));
  w->cc = cc;
  w->fmt = fmt;
  w->s = s;
  w->budget = FILE_BUDGET;
  if(map_add(w, 0, s) < 0)
    return -1;
  if(!fmt->begin(w, &x))
    return 0;
  w->from = x;
  w->known = x;
  w->st_from = w->st;
  for(;;)
  {
    cunit_t u;
    int r;
    if(fmt->complete(w))
    {
      res->complete = 1;
      break;
    }
    if(cc->no_memory || w->budget == 0)
      break;
    broke_at = HOLE;
    r = fmt->unit(w, x, &u);
    if(r == U_OK && u.len > 0)
    {
      const cstate_t before = w->st;
      fmt->take(w, x, &u);
      w->jumped = 0;
      /* what came before it is confirmed; it is, as far as its check goes */
      w->from = x;
      w->st_from = before;
      w->known = x + (u.sure < u.len ? u.sure : u.len);
      units_from = res->units;
      x += u.len;
      res->units++;
      res->end = x;
      if(u.sure >= u.len)
      {
        w->from = x;
        w->st_from = w->st;
        units_from = res->units;
      }
      if(u.last)
      {
        res->complete = 1;
        break;
      }
      continue;
    }
    /* the format knows the file ends here */
    if(u.last)
    {
      res->complete = 1;
      break;
    }
    if(u.broke > 0)
      broke_at = u.broke;
    if(!joins)
      break;
    {
      cjoin_t j;
      const int found = find_join(w, x, &u, &j);
      if(found < 0)
        return -1;
      if(found > 0)
      {
        const size_t old = w->count - 1;
        DBG("chain: %llu: at %llu joined from %llu to %llu (found by %llu)%s\n", (unsigned long long)s,
            (unsigned long long)x, (unsigned long long)j.b, (unsigned long long)j.c, (unsigned long long)j.cand,
            j.proof == P_SUM ? ", proven" : "");
        if(j.proof == P_NONE)
          w->v[old].sure = w->known;
        if(map_add(w, j.b, j.c) < 0)
          return -1;
        if(j.proof == P_NONE)
          w->v[w->count - 1].sure_from = j.b + (j.cand - j.c);
        res->joins++;
        if(j.proof == P_SUM)
          res->proven++;
        /* walked again from the last unit not checked all through */
        x = w->from;
        w->st = w->st_from;
        res->units = units_from;
        res->end = x;
        continue;
      }
    }
    if(fmt->skips == SKIP_NONE || w->from != x || (fmt->skips == SKIP_TO_END && gap_open))
      break;
    if(fmt->skips == SKIP_TO_END)
    {
      gap_count = w->count;
      gap_last = w->v[w->count - 1];
      gap_res = *res;
      gap_known = w->known;
      gap_st = w->st;
    }
    {
      ccand_t v[64];
      const size_t n = fmt->next(w, x, 0, v, 64, 1);
      size_t i;
      for(i = 0; i < n; i++)
      {
        const size_t count = w->count;
        const cseg_t last = w->v[count - 1];
        if(usable(cc, v[i].at, s) == 0 || x <= last.from || in_file(w, x, v[i].at, v[i].at + 1))
          continue;
        if(map_add(w, x, v[i].at) < 0)
          return -1;
        w->jumped = 1;
        r = fmt->unit(w, x, &u);
        if(r == U_OK || u.hdr > 0)
          break;
        w->jumped = 0;
        w->count = count;
        w->v[count - 1] = last;
      }
      if(i == n)
        break;
      DBG("chain: %llu: at %llu nothing carries on; goes on from %llu\n", (unsigned long long)s,
          (unsigned long long)x, (unsigned long long)v[i].at);
      w->v[w->count - 2].sure = x;
      res->gaps++;
      gap_open = fmt->skips == SKIP_TO_END;
    }
  }
  if(gap_open && !res->complete)
  {
    /* what came after the gap can't be shown to be this file's */
    w->count = gap_count;
    w->v[gap_count - 1] = gap_last;
    *res = gap_res;
    w->known = gap_known;
    w->st = gap_st;
  }
  /* cut short: its last unit can run on past the break, into what isn't the file's; it
     ends where the break can first be */
  if(!res->complete && w->known < res->end)
  {
    const uint64_t b = boundary_from(w, w->known);
    if(b < res->end)
      res->end = b;
  }
  /* or where the break can first have been, before units that only chanced to check out */
  if(!res->complete && broke_at != HOLE && broke_at < res->end)
  {
    DBG("chain: %llu: ends at %llu, where it can have broken\n", (unsigned long long)s, (unsigned long long)broke_at);
    res->end = broke_at;
    if(w->known > broke_at)
      w->known = broke_at;
  }
  /* pieces past the last unit taken aren't the file's */
  while(w->count > 1 && w->v[w->count - 1].from >= res->end)
    w->count--;
  res->known = res->complete || w->known > res->end ? res->end : w->known;
  return 1;
}

static int list_file(chain_ctx_t *cc, cwalk_t *w, const cresult_t *res, const rebuild_out_t *out,
    rebuild_chain_stats_t *stats, const int missed)
{
  rebuild_piece_t *pieces = malloc((w->count + 1) * sizeof(rebuild_piece_t));
  unsigned char tail[64];
  rebuild_file_t file;
  unsigned int count = 0;
  size_t i;
  if(pieces == NULL)
    return -1;
  unclaim(cc, w->s);
  for(i = 0; i < w->count; i++)
  {
    const uint64_t end = i + 1 < w->count ? w->v[i + 1].from : res->end;
    const uint64_t most = i + 1 < w->count ? end : res->known;
    const uint64_t sure = w->v[i].sure < most ? w->v[i].sure : most;
    const uint64_t sure_from = w->v[i].sure_from > w->v[i].from ? w->v[i].sure_from : w->v[i].from;
    if(end <= w->v[i].from)
      continue;
    if(sure > sure_from && claim(cc, w->v[i].at + (sure_from - w->v[i].from), w->v[i].at + (sure - w->v[i].from), w->s) < 0)
    {
      free(pieces);
      return -1;
    }
    if(count > 0 && pieces[count - 1].offset + pieces[count - 1].length == w->v[i].at)
    {
      pieces[count - 1].length += end - w->v[i].from;
      continue;
    }
    pieces[count].offset = w->v[i].at;
    pieces[count].length = end - w->v[i].from;
    count++;
  }
  memset(&file, 0, sizeof(file));
  file.ext = w->fmt->ext(w);
  file.header = "own";
  file.pieces = pieces;
  file.piece_count = count;
  file.size = res->end;
  if(!res->complete && w->fmt->tail != NULL)
  {
    file.tail_size = w->fmt->tail(w, tail);
    file.tail = tail;
    file.size += file.tail_size;
  }
  file.proven = res->proven;
  file.likely = res->joins - res->proven;
  file.parts = res->units;
  file.first_offset = w->s;
  file.gaps = res->gaps;
  file.picture = res->complete ? 1.0 : 0;
  if(w->fmt->describe != NULL)
    w->fmt->describe(w, res->end, res->complete, &file);
  stats->joins += res->joins;
  stats->proven += file.proven;
  stats->gaps += res->gaps;
  if(missed)
    stats->missed++;
  else if(res->complete && res->gaps == 0)
    stats->files++;
  else
    stats->partial++;
  if(out != NULL && out->file != NULL)
    out->file(out->ctx, &file);
  free(pieces);
  return 0;
}

/* ======================================================================================
   Each file.
   ====================================================================================== */

/* *joined: set when it was put together from pieces (and listed); else it is left as it
   reads from its header (an open-ended one listed when the scan hasn't listed it). */
static int rebuild_one(chain_ctx_t *cc, const cfmt_t *fmt, const uint64_t s, const rebuild_out_t *out,
    rebuild_chain_stats_t *stats, int *joined)
{
  cwalk_t w;
  cresult_t res;
  int r;
  int result = 0;
  *joined = 0;
  unclaim(cc, s);
  r = follow(cc, fmt, s, 1, &w, &res);
  if(r < 0)
    result = -1;
  else if(r > 0)
  {
    DBG("chain: %s %llu: %u units, %u joins (%u proven), %u gaps, %llu bytes%s\n", fmt->name,
        (unsigned long long)s, res.units, res.joins, res.proven, res.gaps, (unsigned long long)res.end,
        res.complete ? ", complete" : "");
    /* A file with no end of its own (a recording) is whole when it stops inside a block:
       what comes after it there isn't the file's. One that stops at a block boundary can
       have been cut short there. */
    if(fmt->open_end)
      res.complete = res.units > 0 && walk_res(&w, res.end) != 0;
    if(res.units > 0 && (res.joins > 0 || res.gaps > 0))
    {
      *joined = 1;
      result = list_file(cc, &w, &res, out, stats, 0);
    }
    else if(fmt->open_end && res.units > 0 && out != NULL && out->listed != NULL && !out->listed(out->ctx, s))
      result = list_file(cc, &w, &res, out, stats, 1);
    else if(claim(cc, s, s + (res.known > 0 ? res.known : 1), s) < 0)
      result = -1;
  }
  free(w.v);
  return result;
}

static int finish_format(chain_ctx_t *cc, const unsigned int f, const rebuild_out_t *out, rebuild_chain_stats_t *stats,
    const char *phase)
{
  const cfmt_t *fmt = formats[f];
  cheads_t *h = &cc->heads[f];
  uint64_t *broken = NULL;
  size_t broken_count = 0;
  uint64_t *missed = NULL;
  size_t missed_count = 0;
  size_t i;
  int result = 0;
  if(h->count > 0)
  {
    broken = malloc(h->count * sizeof(uint64_t));
    missed = malloc(h->count * sizeof(uint64_t));
    if(broken == NULL || missed == NULL)
    {
      free(broken);
      free(missed);
      return -1;
    }
  }
  /* 1. Each file from its header: whole, or not. */
  for(i = 0; i < h->count; i++)
  {
    const uint64_t s = h->v[i];
    cwalk_t w;
    cresult_t res;
    int r;
    if(is_claimed(cc, s))
      continue;
    r = follow(cc, fmt, s, 0, &w, &res);
    free(w.v);
    if(r < 0)
    {
      result = -1;
      goto done;
    }
    if(r == 0)
      continue;
    stats->found++;
    if(res.complete)
    {
      stats->whole++;
      if(claim(cc, s, s + res.end, s) < 0)
      {
        result = -1;
        goto done;
      }
      if(out != NULL && out->listed != NULL && !out->listed(out->ctx, s))
        missed[missed_count++] = s;
      continue;
    }
    /* what reads right from its header is surely its own */
    if(claim(cc, s, s + (res.known > 0 ? res.known : 1), s) < 0)
    {
      result = -1;
      goto done;
    }
    broken[broken_count++] = s;
  }
  /* (an open-ended file is broken only if pieces carry it on) */
  if(!fmt->open_end)
    stats->broken += (unsigned int)broken_count;
  /* 2. Each that isn't whole, put back together. */
  for(i = 0; i < broken_count; i++)
  {
    int joined;
    if(stopping(out))
    {
      stats->stopped = 1;
      break;
    }
    if(usable(cc, broken[i], broken[i]) == 0)
    {
      /* a file put together before this one has it: not a file's start after all */
      stats->found--;
      if(!fmt->open_end)
        stats->broken--;
      continue;
    }
    if(rebuild_one(cc, fmt, broken[i], out, stats, &joined) < 0)
    {
      result = -1;
      break;
    }
    if(fmt->open_end)
    {
      if(joined)
        stats->broken++;
      else
        stats->whole++;
    }
    if(out != NULL && out->progress != NULL)
      out->progress(out->ctx, phase, i + 1, broken_count);
  }
  /* 3. Whole ones the scan didn't list. */
  for(i = 0; i < missed_count && result == 0 && !stats->stopped; i++)
  {
    cwalk_t w;
    cresult_t res;
    int r;
    unclaim(cc, missed[i]);
    r = follow(cc, fmt, missed[i], 0, &w, &res);
    if(r < 0)
      result = -1;
    else if(r > 0 && res.complete)
      result = list_file(cc, &w, &res, out, stats, 1);
    free(w.v);
  }
done:
  free(broken);
  free(missed);
  return result;
}

int chain_finish(chain_ctx_t *cc, const rebuild_out_t *out, rebuild_chain_stats_t *pngs, rebuild_chain_stats_t *sounds,
    rebuild_chain_stats_t *recordings)
{
  unsigned int f;
  int result = 0;
  sort_ctx = cc;
  for(f = 0; f < F_COUNT; f++)
  {
    if((cc->formats & formats[f]->flag) && formats[f]->scan_end != NULL)
      formats[f]->scan_end(cc);
    /* (a format with nothing catalogued has no list at all) */
    if(cc->heads[f].count > 1)
      qsort(cc->heads[f].v, cc->heads[f].count, sizeof(uint64_t), by_u64);
    sort_keyed = formats[f]->keyed;
    if(cc->units[f].count > 1)
      qsort(cc->units[f].v, cc->units[f].count, sizeof(cent_t), by_key);
    DBG("chain: %s: %zu headers, %zu units%s\n", formats[f]->name, cc->heads[f].count, cc->units[f].count,
        cc->full ? " (full)" : "");
#ifdef CHAIN_DEBUG
    if(getenv("CHAIN_UNITS") != NULL && strcmp(getenv("CHAIN_UNITS"), formats[f]->name) == 0)
    {
      size_t k;
      for(k = 0; k < cc->units[f].count; k++)
        DBG("chain:   unit at %llu (res %u) key %08x len %u\n", (unsigned long long)cc->units[f].v[k].at,
            chain_res(cc, cc->units[f].v[k].at), cc->units[f].v[k].key, cc->units[f].v[k].len);
    }
#endif
  }
  for(f = 0; f < F_COUNT && result == 0; f++)
  {
    rebuild_chain_stats_t *stats = f == F_PNG ? pngs : f == F_TS || f == F_M2TS ? recordings : sounds;
    if(!(cc->formats & formats[f]->flag))
      continue;
    if(stats->stopped)
      break;
    result = finish_format(cc, f, out, stats, f == F_PNG ? "pngs" : f == F_TS || f == F_M2TS ? "recordings" : "sounds");
    if(stats->stopped)
    {
      pngs->stopped = 1;
      sounds->stopped = 1;
      recordings->stopped = 1;
    }
  }
  return result;
}

chain_ctx_t *chain_new(const reader_t *disk, const rebuild_range_t *ranges, const unsigned int range_count,
    const unsigned int block, const uint64_t origin, const unsigned int formats_wanted)
{
  chain_ctx_t *cc = calloc(1, sizeof(chain_ctx_t));
  if(cc == NULL)
    return NULL;
  cc->cache = malloc(CACHE_SIZE);
  cc->ext = malloc(TAIL_SCAN + TAIL_MORE);
  if(cc->cache == NULL || cc->ext == NULL)
  {
    free(cc->cache);
    free(cc->ext);
    free(cc);
    return NULL;
  }
  cc->disk = *disk;
  cc->ranges = ranges;
  cc->range_count = range_count;
  cc->block = block > 0 ? block : 512;
  cc->origin = origin;
  cc->formats = formats_wanted;
  return cc;
}

int chain_no_memory(const chain_ctx_t *cc)
{
  return cc->no_memory;
}

void chain_free(chain_ctx_t *cc)
{
  unsigned int f;
  if(cc == NULL)
    return;
  for(f = 0; f < F_COUNT; f++)
  {
    free(cc->heads[f].v);
    free(cc->units[f].v);
  }
  free(cc->claims);
  free(cc->cache);
  free(cc->ext);
  free(cc->buf);
  free(cc);
}
