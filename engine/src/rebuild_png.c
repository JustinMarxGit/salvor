/*
 * salvor-engine — Rebuild fragmented files: PNG pictures (rebuild_chain.c follows them).
 *
 * A PNG is its signature, then chunks: a 4-byte length, a 4-letter type, the data and a
 * CRC-32 over the type and data. IHDR comes first, the picture's packed rows in one or more
 * IDAT chunks in a row, IEND last. Every chunk's CRC-32 is checked, so a join across a
 * chunk is proven. A PNG whose next piece isn't found ends with the chunks it has, and an
 * IEND, so it opens with the rows it has.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define _FILE_OFFSET_BITS 64
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "rebuild_chain.h"

static const unsigned char signature[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };

#define T(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))
#define T_IHDR T('I', 'H', 'D', 'R')
#define T_IDAT T('I', 'D', 'A', 'T')
#define T_IEND T('I', 'E', 'N', 'D')
#define T_TIME T('t', 'I', 'M', 'E')

/* Chunks catalogued: what can follow a cut one. after: may come after the IDATs. */
static const struct
{
  uint32_t type;
  int after;
} known[] = {
  { T_IDAT, 1 }, { T_IEND, 1 }, { T('P', 'L', 'T', 'E'), 0 }, { T('t', 'R', 'N', 'S'), 0 },
  { T('c', 'H', 'R', 'M'), 0 }, { T('g', 'A', 'M', 'A'), 0 }, { T('i', 'C', 'C', 'P'), 0 },
  { T('s', 'B', 'I', 'T'), 0 }, { T('s', 'R', 'G', 'B'), 0 }, { T('c', 'I', 'C', 'P'), 0 },
  { T('m', 'D', 'C', 'V'), 0 }, { T('c', 'L', 'L', 'I'), 0 }, { T('t', 'E', 'X', 't'), 1 },
  { T('z', 'T', 'X', 't'), 1 }, { T('i', 'T', 'X', 't'), 1 }, { T('b', 'K', 'G', 'D'), 0 },
  { T('h', 'I', 'S', 'T'), 0 }, { T('p', 'H', 'Y', 's'), 0 }, { T('s', 'P', 'L', 'T'), 0 },
  { T('e', 'X', 'I', 'f'), 1 }, { T_TIME, 1 }, { T('a', 'c', 'T', 'L'), 0 },
  { T('f', 'c', 'T', 'L'), 1 }, { T('f', 'd', 'A', 'T'), 1 }, { T('o', 'F', 'F', 's'), 0 },
  { T('p', 'C', 'A', 'L'), 0 }, { T('s', 'C', 'A', 'L'), 0 }, { T('s', 'T', 'E', 'R'), 0 },
  { T('i', 'D', 'O', 'T'), 0 }, { T('c', 'a', 'B', 'X'), 1 }, { T('v', 'p', 'A', 'g'), 0 }
};
#define KNOWN (sizeof(known) / sizeof(known[0]))

static int known_index(const uint32_t type)
{
  unsigned int i;
  for(i = 0; i < KNOWN; i++)
    if(known[i].type == type)
      return (int)i;
  return -1;
}

static int letters(const uint32_t type)
{
  unsigned int i;
  for(i = 0; i < 4; i++)
  {
    const unsigned int c = (type >> (24 - 8 * i)) & 0xFF;
    if(!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')))
      return 0;
  }
  return 1;
}

/* ---- the read of the space ------------------------------------------------------------ */

static uint8_t first_letter[256];
static int first_ready;

static void png_scan(chain_ctx_t *cc, const unsigned char *p, const size_t n, const uint64_t offset, const size_t from,
    const size_t limit)
{
  const unsigned int block = chain_block(cc);
  uint64_t at;
  size_t i;
  if(!first_ready)
  {
    unsigned int k;
    for(k = 0; k < KNOWN; k++)
      first_letter[known[k].type >> 24] = 1;
    first_ready = 1;
  }
  /* a picture's start, at a block */
  at = offset + from;
  if(chain_res(cc, at) != 0)
    at += block - chain_res(cc, at);
  for(; at < offset + limit && at + 16 <= offset + n; at += block)
  {
    const unsigned char *q = p + (at - offset);
    if(memcmp(q, signature, 8) == 0 && chain_be32(q + 8) == 13 && chain_be32(q + 12) == T_IHDR)
      chain_add_head(cc, at, F_PNG);
  }
  /* chunks of the kinds that come after the picture's first ones */
  for(i = from; i < limit && i + 8 <= n; i++)
  {
    uint32_t type;
    uint32_t len;
    int k;
    if(!first_letter[p[i + 4]])
      continue;
    type = chain_be32(p + i + 4);
    k = known_index(type);
    if(k < 0)
      continue;
    len = chain_be32(p + i);
    if(len > 0x7FFFFFFFu || (type == T_IEND && len != 0) || (type == T_IDAT && len == 0))
      continue;
    chain_add_unit(cc, offset + i, F_PNG, (uint32_t)k, len);
  }
}

/* ---- following a picture --------------------------------------------------------------- */

static void feed_crc(void *ctx, const unsigned char *p, const size_t n)
{
  uint32_t *crc = (uint32_t *)ctx;
  *crc = rebuild_crc32(*crc, p, n);
}

static int png_begin(cwalk_t *w, uint64_t *first)
{
  unsigned char h[16];
  memset(&w->st.png, 0, sizeof(w->st.png));
  if(!walk_read(w, 0, h, 16) || memcmp(h, signature, 8) != 0 || chain_be32(h + 12) != T_IHDR)
    return 0;
  *first = 8;
  return 1;
}

static int png_unit(cwalk_t *w, const uint64_t x, cunit_t *u)
{
  const png_state_t *st = &w->st.png;
  unsigned char h[8];
  unsigned char c[4];
  uint32_t len;
  uint32_t type;
  uint32_t crc = 0;
  memset(u, 0, sizeof(*u));
  u->proof = P_SUM;
  if(!walk_read(w, x, h, 8))
  {
    u->status = U_SHORT;
    return U_SHORT;
  }
  len = chain_be32(h);
  type = chain_be32(h + 4);
  u->status = U_BAD;
  if(len > 0x7FFFFFFFu || !letters(type))
    return U_BAD;
  /* a chunk this picture can't have here: another one's */
  if(!st->seen_ihdr ? type != T_IHDR : (type == T_IHDR || st->ended))
    return U_BAD;
  if(type == T_IDAT && st->after_idat)
    return U_BAD;
  u->hdr = 8;
  u->len = 12 + (uint64_t)len;
  if(!walk_feed(w, x + 4, 4 + (uint64_t)len, feed_crc, &crc) || !walk_read(w, x + 8 + len, c, 4))
  {
    u->status = U_SHORT;
    return U_SHORT;
  }
  if(crc != chain_be32(c))
    return U_BAD;
  u->status = U_OK;
  u->sure = u->len;
  u->last = type == T_IEND;
  return U_OK;
}

/* days since 1970-01-01 of a date (proleptic Gregorian) */
static int64_t days_from(const int64_t y0, const unsigned int m, const unsigned int d)
{
  const int64_t y = y0 - (m <= 2);
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const int64_t yoe = y - era * 400;
  const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

static void png_take(cwalk_t *w, const uint64_t x, const cunit_t *u)
{
  png_state_t *st = &w->st.png;
  unsigned char h[8 + 13];
  uint32_t type;
  if(!walk_read(w, x, h, 8))
    return;
  type = chain_be32(h + 4);
  if(type == T_IHDR)
  {
    if(walk_read(w, x, h, sizeof(h)))
    {
      st->width = chain_be32(h + 8);
      st->height = chain_be32(h + 12);
      st->depth = h[16];
      st->colour = h[17];
      st->interlace = h[19];
    }
    st->seen_ihdr = 1;
  }
  else if(type == T_IDAT)
  {
    if(!st->seen_idat)
      st->idat_len = (uint32_t)(u->len - 12);
    st->seen_idat = 1;
    st->idat_bytes += u->len - 12;
  }
  else if(type == T_IEND)
    st->ended = 1;
  else
  {
    if(st->seen_idat)
      st->after_idat = 1;
    if(type == T_TIME && u->len == 12 + 7 && walk_read(w, x + 8, h, 7))
    {
      const unsigned int year = (unsigned int)h[0] << 8 | h[1];
      if(year >= 1970 && year < 2200 && h[2] >= 1 && h[2] <= 12 && h[3] >= 1 && h[3] <= 31 && h[4] < 24
          && h[5] < 60 && h[6] < 61)
        st->time = days_from(year, h[2], h[3]) * 86400 + h[4] * 3600 + h[5] * 60 + h[6];
    }
  }
}

/* Can a chunk of this kind (an index in known[]) come here? */
static int fits(const png_state_t *st, const unsigned int k, const int after_idat)
{
  if(k >= KNOWN || st->ended)
    return 0;
  if(after_idat)
    return known[k].after && !(known[k].type == T_IDAT && st->after_idat);
  return known[k].type != T_IEND || st->seen_idat;
}

static size_t png_next(cwalk_t *w, const uint64_t x, const uint64_t len, ccand_t *v, const size_t max, const int skipping)
{
  const chain_ctx_t *cc = w->cc;
  const png_state_t *st = &w->st.png;
  size_t n = 0;
  unsigned int pass;
  if(skipping)
    return 0;
  for(pass = 0; pass < 2; pass++)
  {
    /* 0: the chunk after the cut one; 1: the cut one itself, starting a piece */
    uint32_t cut_type = 0;
    unsigned char h[8];
    size_t lo;
    size_t hi;
    size_t k;
    int after;
    if(pass == 0)
    {
      if(len == 0 || !walk_read(w, x, h, 8))
        continue;
      cut_type = chain_be32(h + 4);
      chain_lookup(cc, F_PNG, walk_res(w, x + len), &lo, &hi);
      after = st->seen_idat || cut_type == T_IDAT;
    }
    else
    {
      if(walk_res(w, x) != 0)
        continue;
      chain_lookup(cc, F_PNG, 0, &lo, &hi);
      after = st->seen_idat;
    }
    for(k = lo; k < hi && n < max; k++)
    {
      uint32_t key;
      uint32_t ulen;
      const uint64_t at = chain_unit_at(cc, F_PNG, k, &key, &ulen);
      if(!fits(st, key, after))
        continue;
      /* the IDATs before the last are all one length */
      if(known[key].type == T_IDAT && st->idat_len > 0 && ulen > st->idat_len)
        continue;
      if(chain_claimed(cc, at, w->s))
        continue;
      v[n].at = at;
      v[n].after_cut = pass == 0;
      v[n].lo = pass == 0 ? len : 0;
      v[n].hi = v[n].lo;
      n++;
    }
  }
  return n;
}

static int png_complete(const cwalk_t *w)
{
  return w->st.png.ended;
}

static const char *png_ext(const cwalk_t *w)
{
  (void)w;
  return "png";
}

static size_t png_tail(const cwalk_t *w, unsigned char *out)
{
  static const unsigned char iend[12] = { 0, 0, 0, 0, 'I', 'E', 'N', 'D', 0xAE, 0x42, 0x60, 0x82 };
  (void)w;
  memcpy(out, iend, sizeof(iend));
  return sizeof(iend);
}

/* How much of the picture its IDATs unpack to. */
typedef struct
{
  z_stream z;
  int live;
  int done;
  uint64_t out;
  unsigned char buf[16384];
} unpack_t;

static void feed_unpack(void *ctx, const unsigned char *p, const size_t n)
{
  unpack_t *u = (unpack_t *)ctx;
  if(!u->live || u->done)
    return;
  u->z.next_in = (unsigned char *)p;
  u->z.avail_in = (uInt)n;
  while(u->z.avail_in > 0 && !u->done)
  {
    int r;
    u->z.next_out = u->buf;
    u->z.avail_out = sizeof(u->buf);
    r = inflate(&u->z, Z_NO_FLUSH);
    u->out += sizeof(u->buf) - u->z.avail_out;
    if(r == Z_STREAM_END)
      u->done = 2;
    else if(r != Z_OK && r != Z_BUF_ERROR)
      u->done = 1;
    else if(r == Z_BUF_ERROR && u->z.avail_out > 0)
      break;
  }
}

static uint64_t raw_bytes(const png_state_t *st)
{
  static const unsigned int channels[7] = { 1, 0, 3, 1, 2, 0, 4 };
  static const unsigned int start_x[7] = { 0, 4, 0, 2, 0, 1, 0 };
  static const unsigned int start_y[7] = { 0, 0, 4, 0, 2, 0, 1 };
  static const unsigned int step_x[7] = { 8, 8, 4, 4, 2, 2, 1 };
  static const unsigned int step_y[7] = { 8, 8, 8, 4, 4, 2, 2 };
  const unsigned int bits = st->colour < 7 ? channels[st->colour] * st->depth : 0;
  uint64_t total = 0;
  unsigned int p;
  if(bits == 0)
    return 0;
  if(!st->interlace)
    return (uint64_t)st->height * (1 + ((uint64_t)st->width * bits + 7) / 8);
  for(p = 0; p < 7; p++)
  {
    const uint64_t pw = st->width > start_x[p] ? (st->width - start_x[p] + step_x[p] - 1) / step_x[p] : 0;
    const uint64_t ph = st->height > start_y[p] ? (st->height - start_y[p] + step_y[p] - 1) / step_y[p] : 0;
    if(pw > 0 && ph > 0)
      total += ph * (1 + (pw * bits + 7) / 8);
  }
  return total;
}

static void png_describe(cwalk_t *w, const uint64_t end, const int complete, rebuild_file_t *f)
{
  const png_state_t *st = &w->st.png;
  const uint64_t raw = raw_bytes(st);
  unpack_t *u = calloc(1, sizeof(unpack_t));
  uint64_t x = 8;
  f->time = (time_t)st->time;
  if(u == NULL || raw == 0)
  {
    free(u);
    return;
  }
  if(inflateInit(&u->z) == Z_OK)
  {
    u->live = 1;
    while(x + 12 <= end && !u->done)
    {
      unsigned char h[8];
      uint32_t len;
      if(!walk_read(w, x, h, 8))
        break;
      len = chain_be32(h);
      if(chain_be32(h + 4) == T_IDAT && !walk_feed(w, x + 8, len, feed_unpack, u))
        break;
      x += 12 + (uint64_t)len;
    }
    inflateEnd(&u->z);
  }
  f->picture = complete && u->done == 2 ? 1.0 : (double)(u->out < raw ? u->out : raw) / (double)raw;
  free(u);
}

const cfmt_t chain_png = {
  "png", REBUILD_PNG, 0, 0, 12, 1u << 20,
  png_scan, png_begin, png_unit, png_take, png_next, png_complete, png_ext, png_tail, png_describe, P_NONE, 0,
  NULL
};
