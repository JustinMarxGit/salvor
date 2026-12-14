/*
 * salvor-engine — Rebuild fragmented files: Ogg files (Vorbis, Opus, FLAC and Speex sound,
 * Theora video; rebuild_chain.c follows them).
 *
 * An Ogg file is pages: "OggS", the stream's serial number (chosen at random when the file
 * was made), the page's number in its stream, a CRC-32 over the page, and a table of the
 * page's length. Every page is catalogued by its stream and number, so the page that
 * follows a cut one is looked up directly; the cut page's CRC-32 across the join proves
 * it. Where a piece is lost, the file goes on from the next of its pages that is found:
 * players skip the gap.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define _FILE_OFFSET_BITS 64
#include <stdint.h>
#include <string.h>
#include "rebuild_chain.h"

#define PAGE_HEAD 27
#define PAGE_MAX (27 + 255 + 255 * 255)
#define SKIP_PAGES 4096           /* pages looked past after a lost piece */

enum { C_OTHER = 0, C_VORBIS, C_OPUS, C_FLAC, C_SPEEX, C_THEORA, C_SKELETON };

static uint64_t le64(const unsigned char *p)
{
  return (uint64_t)chain_le32(p + 4) << 32 | chain_le32(p);
}

static uint32_t page_key(const uint32_t serial, const uint32_t seq)
{
  uint32_t h = serial * 0x9E3779B1u ^ (seq + 0x7F4A7C15u) * 0x85EBCA77u;
  h ^= h >> 15;
  h *= 0x2C1B3C6Du;
  h ^= h >> 12;
  return h;
}

/* ---- the read of the space ------------------------------------------------------------ */

static void ogg_scan(chain_ctx_t *cc, const unsigned char *p, const size_t n, const uint64_t offset, const size_t from,
    const size_t limit)
{
  size_t i = from;
  while(i < limit && i + PAGE_HEAD <= n)
  {
    const unsigned char *f = memchr(p + i, 'O', limit - i);
    const unsigned char *q;
    size_t k;
    uint32_t len = 0;
    if(f == NULL)
      break;
    k = (size_t)(f - p);
    i = k + 1;
    if(k + PAGE_HEAD > n)
      break;
    q = p + k;
    if(q[1] != 'g' || q[2] != 'g' || q[3] != 'S' || q[4] != 0 || (q[5] & ~7u) != 0)
      continue;
    if(k + PAGE_HEAD + q[26] <= n)
    {
      unsigned int s;
      len = PAGE_HEAD + q[26];
      for(s = 0; s < q[26]; s++)
        len += q[PAGE_HEAD + s];
    }
    chain_add_unit(cc, offset + k, F_OGG, page_key(chain_le32(q + 14), chain_le32(q + 18)), len);
    /* a file's first page, at a block */
    if((q[5] & 2) && chain_le32(q + 18) == 0 && chain_res(cc, offset + k) == 0)
      chain_add_head(cc, offset + k, F_OGG);
  }
}

/* ---- following a file ------------------------------------------------------------------ */

typedef struct
{
  unsigned char h[PAGE_HEAD + 255];
  unsigned int hlen;
  uint64_t len;
  uint32_t serial;
  uint32_t seq;
  unsigned int flags;
  int64_t granule;
} page_t;

/* The page header at x: 1 when it reads as one, 0 not, -1 when its bytes aren't there. */
static int page_at(cwalk_t *w, const uint64_t x, page_t *pg)
{
  unsigned int s;
  if(!walk_read(w, x, pg->h, PAGE_HEAD))
    return -1;
  if(memcmp(pg->h, "OggS", 4) != 0 || pg->h[4] != 0 || (pg->h[5] & ~7u) != 0)
    return 0;
  pg->hlen = PAGE_HEAD + pg->h[26];
  if(!walk_read(w, x + PAGE_HEAD, pg->h + PAGE_HEAD, pg->h[26]))
    return -1;
  pg->len = pg->hlen;
  for(s = 0; s < pg->h[26]; s++)
    pg->len += pg->h[PAGE_HEAD + s];
  pg->flags = pg->h[5];
  pg->granule = (int64_t)le64(pg->h + 6);
  pg->serial = chain_le32(pg->h + 14);
  pg->seq = chain_le32(pg->h + 18);
  return 1;
}

static int stream_of(const ogg_state_t *st, const uint32_t serial)
{
  unsigned int k;
  for(k = 0; k < st->count; k++)
    if(st->serial[k] == serial)
      return (int)k;
  return -1;
}

static int ogg_begin(cwalk_t *w, uint64_t *first)
{
  page_t pg;
  memset(&w->st.ogg, 0, sizeof(w->st.ogg));
  w->st.ogg.first = -1;
  w->st.ogg.last = -1;
  if(page_at(w, 0, &pg) <= 0 || !(pg.flags & 2) || pg.seq != 0)
    return 0;
  *first = 0;
  return 1;
}

static void feed_crc(void *ctx, const unsigned char *p, const size_t n)
{
  uint32_t *crc = (uint32_t *)ctx;
  *crc = chain_ogg_crc(*crc, p, n);
}

static int ogg_unit(cwalk_t *w, const uint64_t x, cunit_t *u)
{
  const ogg_state_t *st = &w->st.ogg;
  page_t pg;
  uint32_t crc;
  int k;
  int r;
  unsigned int e;
  memset(u, 0, sizeof(*u));
  u->proof = P_SUM;
  r = page_at(w, x, &pg);
  if(r < 0)
  {
    u->status = U_SHORT;
    return U_SHORT;
  }
  u->status = U_BAD;
  if(r == 0)
    return U_BAD;
  /* a page of this file, the one that comes here (or, after a gap, a later one) */
  k = stream_of(st, pg.serial);
  if(k < 0)
  {
    if(!(pg.flags & 2) || pg.seq != 0 || st->heads_done || st->count >= OGG_STREAMS)
      return U_BAD;
  }
  else if(st->eos[k] || (w->jumped || st->loose[k] ? pg.seq < st->seq[k] : pg.seq != st->seq[k]))
    return U_BAD;
  u->hdr = pg.hlen;
  u->len = pg.len;
  pg.h[22] = pg.h[23] = pg.h[24] = pg.h[25] = 0;
  crc = chain_ogg_crc(0, pg.h, pg.hlen);
  if(!walk_feed(w, x + pg.hlen, pg.len - pg.hlen, feed_crc, &crc))
  {
    u->status = U_SHORT;
    return U_SHORT;
  }
  {
    unsigned char c[4];
    if(!walk_read(w, x + 22, c, 4) || crc != chain_le32(c))
      return U_BAD;
  }
  u->status = U_OK;
  u->sure = u->len;
  /* the file's last page: every stream has ended */
  if(pg.flags & 4)
  {
    u->last = 1;
    for(e = 0; e < st->count; e++)
      if(!st->eos[e] && (k < 0 || e != (unsigned int)k))
        u->last = 0;
  }
  return U_OK;
}

static void ogg_take(cwalk_t *w, const uint64_t x, const cunit_t *u)
{
  ogg_state_t *st = &w->st.ogg;
  page_t pg;
  int k;
  (void)u;
  if(page_at(w, x, &pg) <= 0)
    return;
  k = stream_of(st, pg.serial);
  if(k < 0)
  {
    unsigned char b[64];
    unsigned int codec = C_OTHER;
    uint32_t rate = 0;
    memset(b, 0, sizeof(b));
    if(st->count >= OGG_STREAMS)
      return;
    if(walk_read(w, x + pg.hlen, b, pg.len - pg.hlen < sizeof(b) ? (size_t)(pg.len - pg.hlen) : sizeof(b)))
    {
      if(memcmp(b, "\x01vorbis", 7) == 0)
      {
        codec = C_VORBIS;
        rate = chain_le32(b + 12);
      }
      else if(memcmp(b, "OpusHead", 8) == 0)
      {
        codec = C_OPUS;
        rate = 48000;
      }
      else if(memcmp(b, "\x7f" "FLAC", 5) == 0)
      {
        codec = C_FLAC;
        rate = (uint32_t)b[27] << 12 | (uint32_t)b[28] << 4 | b[29] >> 4;
      }
      else if(memcmp(b, "Speex   ", 8) == 0)
      {
        codec = C_SPEEX;
        rate = chain_le32(b + 36);
      }
      else if(memcmp(b, "\x80theora", 7) == 0)
        codec = C_THEORA;
      else if(memcmp(b, "fishead", 8) == 0)
        codec = C_SKELETON;
    }
    k = (int)st->count++;
    st->serial[k] = pg.serial;
    st->codec[k] = (uint8_t)codec;
    st->rate[k] = rate;
    /* the stream whose time is shown: the first with sound */
    if(k == 0 || (codec != C_THEORA && codec != C_SKELETON && codec != C_OTHER
          && (st->codec[st->main] == C_THEORA || st->codec[st->main] == C_SKELETON || st->codec[st->main] == C_OTHER)))
      st->main = (unsigned int)k;
  }
  else if(!(pg.flags & 2))
    st->heads_done = 1;
  if(w->jumped)
  {
    /* past a gap: the other streams lost pages there too, as far as can be known */
    unsigned int e;
    for(e = 0; e < st->count; e++)
      st->loose[e] = 1;
  }
  st->loose[k] = 0;
  st->seq[k] = pg.seq + 1;
  if(pg.flags & 4)
    st->eos[k] = 1;
  if((unsigned int)k == st->main && pg.granule >= 0)
  {
    if(st->first < 0 && !(pg.flags & 2))
      st->first = pg.granule;
    st->last = pg.granule;
  }
}

static size_t add_pages(const cwalk_t *w, const uint32_t serial, const uint32_t seq, const uint64_t lo, const uint64_t hi,
    const int after_cut, ccand_t *v, size_t n, const size_t max)
{
  const chain_ctx_t *cc = w->cc;
  size_t a;
  size_t b;
  size_t k;
  chain_lookup(cc, F_OGG, page_key(serial, seq), &a, &b);
  for(k = a; k < b && n < max; k++)
  {
    const uint64_t at = chain_unit_at(cc, F_OGG, k, NULL, NULL);
    if(chain_claimed(cc, at, w->s))
      continue;
    v[n].at = at;
    v[n].lo = lo;
    v[n].hi = hi;
    v[n].after_cut = after_cut;
    n++;
  }
  return n;
}

static size_t ogg_next(cwalk_t *w, const uint64_t x, const uint64_t len, ccand_t *v, const size_t max, const int skipping)
{
  const ogg_state_t *st = &w->st.ogg;
  size_t n = 0;
  unsigned int k;
  if(skipping)
  {
    /* the first page found of a stream that hasn't ended, as soon after the gap as can be */
    unsigned int d;
    if(!st->heads_done)
      return 0;
    for(d = 1; d < SKIP_PAGES && n == 0; d++)
      for(k = 0; k < st->count; k++)
        if(!st->eos[k] && !st->loose[k])
          n = add_pages(w, st->serial[k], st->seq[k] + d, 0, 0, 0, v, n, max);
    return n;
  }
  if(len > 0)
  {
    /* the cut page is this file's: the page after it is the next of one of its streams */
    page_t pg;
    if(page_at(w, x, &pg) > 0)
    {
      const int cut = stream_of(st, pg.serial);
      for(k = 0; k < st->count; k++)
        if(!st->eos[k] && !st->loose[k] && !(cut >= 0 && (unsigned int)cut == k && (pg.flags & 4)))
          n = add_pages(w, st->serial[k], st->seq[k] + (cut >= 0 && (unsigned int)cut == k), len, len, 1, v, n, max);
    }
  }
  else
  {
    /* the cut page's own header isn't all there: the next pages, a page's length or so on */
    for(k = 0; k < st->count; k++)
      if(!st->eos[k] && !st->loose[k])
      {
        n = add_pages(w, st->serial[k], st->seq[k] + 1, PAGE_HEAD, 2 * PAGE_MAX, 0, v, n, max);
        n = add_pages(w, st->serial[k], st->seq[k], 0, PAGE_MAX, 0, v, n, max);
      }
  }
  /* the page at x itself, at the start of a piece */
  if(walk_res(w, x) == 0)
    for(k = 0; k < st->count; k++)
      if(!st->eos[k] && !st->loose[k])
        n = add_pages(w, st->serial[k], st->seq[k], 0, 0, 0, v, n, max);
  return n;
}

static int ogg_complete(const cwalk_t *w)
{
  const ogg_state_t *st = &w->st.ogg;
  unsigned int k;
  if(st->count == 0)
    return 0;
  for(k = 0; k < st->count; k++)
    if(!st->eos[k])
      return 0;
  return 1;
}

static const char *ogg_ext(const cwalk_t *w)
{
  const ogg_state_t *st = &w->st.ogg;
  unsigned int k;
  for(k = 0; k < st->count; k++)
    if(st->codec[k] == C_THEORA)
      return "ogv";
  if(st->count > 0 && st->codec[st->main] == C_OPUS)
    return "opus";
  return "ogg";
}

static void ogg_describe(cwalk_t *w, const uint64_t end, const int complete, rebuild_file_t *f)
{
  const ogg_state_t *st = &w->st.ogg;
  (void)end;
  (void)complete;
  if(st->count == 0 || st->rate[st->main] == 0 || st->last < 0 || st->codec[st->main] == C_THEORA)
    return;
  f->start = st->first > 0 ? (double)st->first / st->rate[st->main] : 0;
  f->end = (double)st->last / st->rate[st->main];
}

const cfmt_t chain_ogg = {
  "ogg", REBUILD_OGG, 1, SKIP_KEYED, PAGE_HEAD, PAGE_MAX,
  ogg_scan, ogg_begin, ogg_unit, ogg_take, ogg_next, ogg_complete, ogg_ext, NULL, ogg_describe, P_NONE, 0, NULL
};
