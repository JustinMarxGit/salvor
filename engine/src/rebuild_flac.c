/*
 * salvor-engine — Rebuild fragmented files: FLAC sound (rebuild_chain.c follows it).
 *
 * A FLAC file is "fLaC", metadata blocks (STREAMINFO first: the block size, the shortest
 * and longest frame, the rate, the samples in all), then frames. A frame's header carries
 * its number (or its first sample's) and a CRC-8; its subframes are read here only as far
 * as where they end (the Rice-coded residual is walked, not decoded), and a CRC-16 over
 * the whole frame follows. So a frame across a break checks out only when it ends exactly
 * where the next frame's header starts and its CRC-16 matches: a join is proven by both.
 * Where a piece is lost, the file goes on from the next of its frames found, when only one
 * piece has it; players skip the gap.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define _FILE_OFFSET_BITS 64
#include <stdint.h>
#include <string.h>
#include "rebuild_chain.h"

#define LOOK_FRAMES 4             /* frames looked up past a break */
#define SKIP_FRAMES 4096          /* frames looked past after a lost piece */
#define META_MAX (16u << 20)      /* a metadata block (a picture) */
#define PADDING_BACK (1u << 20)   /* padding looked back over from the first frame */

static uint32_t frame_key(const uint64_t number)
{
  uint64_t h = number * 0x9E3779B97F4A7C15ull;
  h ^= h >> 29;
  return (uint32_t)(h >> 32);
}

/* ---- frame headers --------------------------------------------------------------------- */

typedef struct
{
  uint32_t block;           /* samples */
  uint32_t rate;            /* 0: STREAMINFO's */
  unsigned int channels;
  unsigned int assign;      /* 0-7: independent; 8 left/side, 9 right/side, 10 mid/side */
  unsigned int bps;         /* 0: STREAMINFO's */
  unsigned int variable;
  uint64_t number;
  unsigned int len;
  uint32_t params;          /* what every frame of a file has the same */
} fhead_t;

static int frame_head(const unsigned char *p, const size_t n, fhead_t *h)
{
  static const uint32_t rates[12] = { 0, 88200, 176400, 192000, 8000, 16000, 22050, 24000, 32000, 44100, 48000, 96000 };
  static const unsigned int sizes[8] = { 0, 8, 12, 0, 16, 20, 24, 32 };
  unsigned int bs;
  unsigned int rc;
  unsigned int ss;
  unsigned int i = 5;
  unsigned int extra;
  uint64_t v;
  if(n < 6 || p[0] != 0xFF || (p[1] & 0xFE) != 0xF8 || (p[3] & 1))
    return 0;
  h->variable = p[1] & 1;
  bs = p[2] >> 4;
  rc = p[2] & 15;
  h->assign = p[3] >> 4;
  ss = (p[3] >> 1) & 7;
  if(bs == 0 || rc == 15 || h->assign > 10 || ss == 3)
    return 0;
  /* the number, UTF-8 coded */
  if(p[4] < 0x80)
  {
    v = p[4];
    extra = 0;
  }
  else if((p[4] & 0xE0) == 0xC0)
  {
    v = p[4] & 0x1F;
    extra = 1;
  }
  else if((p[4] & 0xF0) == 0xE0)
  {
    v = p[4] & 0x0F;
    extra = 2;
  }
  else if((p[4] & 0xF8) == 0xF0)
  {
    v = p[4] & 0x07;
    extra = 3;
  }
  else if((p[4] & 0xFC) == 0xF8)
  {
    v = p[4] & 0x03;
    extra = 4;
  }
  else if((p[4] & 0xFE) == 0xFC)
  {
    v = p[4] & 0x01;
    extra = 5;
  }
  else if(p[4] == 0xFE && h->variable)
  {
    v = 0;
    extra = 6;
  }
  else
    return 0;
  if(n < i + extra + 3)
    return 0;
  for(; extra > 0; extra--, i++)
  {
    if((p[i] & 0xC0) != 0x80)
      return 0;
    v = v << 6 | (p[i] & 0x3F);
  }
  h->number = v;
  if(bs == 1)
    h->block = 192;
  else if(bs <= 5)
    h->block = 576u << (bs - 2);
  else if(bs == 6)
    h->block = (uint32_t)p[i++] + 1;
  else if(bs == 7)
  {
    h->block = ((uint32_t)p[i] << 8 | p[i + 1]) + 1;
    i += 2;
  }
  else
    h->block = 256u << (bs - 8);
  if(rc < 12)
    h->rate = rates[rc];
  else if(rc == 12)
    h->rate = (uint32_t)p[i++] * 1000;
  else
  {
    h->rate = (uint32_t)p[i] << 8 | p[i + 1];
    if(rc == 14)
      h->rate *= 10;
    i += 2;
  }
  if(i >= n || chain_crc8(p, i) != p[i])
    return 0;
  h->len = i + 1;
  h->channels = h->assign < 8 ? h->assign + 1 : 2;
  h->bps = sizes[ss];
  h->params = (uint32_t)h->variable << 15 | (uint32_t)rc << 8 | (uint32_t)h->channels << 4 | ss;
  return 1;
}

/* ---- where a frame ends ---------------------------------------------------------------- */

typedef struct
{
  const unsigned char *p;
  size_t n;                 /* bytes */
  uint64_t pos;             /* bits */
  int short_of;             /* ran past the bytes there are */
} bits_t;

static int skip(bits_t *b, const uint64_t k)
{
  if(b->pos + k > (uint64_t)b->n * 8)
  {
    b->short_of = 1;
    return 0;
  }
  b->pos += k;
  return 1;
}

static int get(bits_t *b, const unsigned int k, uint32_t *v)
{
  uint32_t r = 0;
  unsigned int i;
  if(b->pos + k > (uint64_t)b->n * 8)
  {
    b->short_of = 1;
    return 0;
  }
  for(i = 0; i < k; i++, b->pos++)
    r = r << 1 | ((b->p[b->pos >> 3] >> (7 - (b->pos & 7))) & 1u);
  *v = r;
  return 1;
}

/* zeros up to the next one, the one passed */
static int unary(bits_t *b, uint32_t *v)
{
  uint32_t z = 0;
  for(;;)
  {
    const size_t byte = (size_t)(b->pos >> 3);
    unsigned int bit = (unsigned int)(b->pos & 7);
    unsigned int c;
    if(byte >= b->n)
    {
      b->short_of = 1;
      return 0;
    }
    c = (unsigned int)(b->p[byte] << bit) & 0xFF;
    if(c == 0)
    {
      z += 8 - bit;
      b->pos += 8 - bit;
      if(z > (1u << 20))
        return 0;
      continue;
    }
    while(!(c & 0x80))
    {
      c <<= 1;
      z++;
      b->pos++;
    }
    b->pos++;
    *v = z;
    return 1;
  }
}

static int residual(bits_t *b, const uint32_t block, const unsigned int order)
{
  uint32_t method;
  uint32_t porder;
  uint32_t parts;
  uint32_t p;
  unsigned int pbits;
  uint32_t esc;
  if(!get(b, 2, &method) || method > 1 || !get(b, 4, &porder))
    return 0;
  pbits = method == 0 ? 4 : 5;
  esc = (1u << pbits) - 1;
  parts = 1u << porder;
  if((block >> porder) << porder != block || (block >> porder) < order)
    return 0;
  for(p = 0; p < parts; p++)
  {
    const uint32_t count = (block >> porder) - (p == 0 ? order : 0);
    uint32_t param;
    if(!get(b, pbits, &param))
      return 0;
    if(param == esc)
    {
      uint32_t raw;
      if(!get(b, 5, &raw) || !skip(b, (uint64_t)count * raw))
        return 0;
    }
    else
    {
      uint32_t i;
      for(i = 0; i < count; i++)
      {
        uint32_t q;
        if(!unary(b, &q) || !skip(b, param))
          return 0;
      }
    }
  }
  return 1;
}

static int subframe(bits_t *b, const uint32_t block, unsigned int bps)
{
  uint32_t v;
  uint32_t type;
  uint32_t wasted;
  if(!get(b, 1, &v) || v != 0 || !get(b, 6, &type) || !get(b, 1, &wasted))
    return 0;
  if(wasted)
  {
    uint32_t k;
    if(!unary(b, &k) || k + 1 >= bps)
      return 0;
    bps -= k + 1;
  }
  if(type == 0)
    return skip(b, bps);
  if(type == 1)
    return skip(b, (uint64_t)block * bps);
  if(type >= 8 && type <= 12)
  {
    const unsigned int order = type - 8;
    return order <= block && skip(b, (uint64_t)order * bps) && residual(b, block, order);
  }
  if(type >= 32)
  {
    const unsigned int order = type - 31;
    uint32_t prec;
    if(order > block || !skip(b, (uint64_t)order * bps) || !get(b, 4, &prec) || prec == 15)
      return 0;
    return skip(b, 5 + (uint64_t)order * (prec + 1)) && residual(b, block, order);
  }
  return 0;
}

/* The frame at p: its length (its CRC-16 checked), 0 when it isn't one, or -1 when it runs
   past the bytes there are. */
static int64_t frame_len(const unsigned char *p, const size_t n, const fhead_t *h, const unsigned int bps)
{
  bits_t b;
  unsigned int c;
  size_t end;
  b.p = p;
  b.n = n;
  b.pos = (uint64_t)h->len * 8;
  b.short_of = 0;
  for(c = 0; c < h->channels; c++)
  {
    const int side = (h->assign == 8 && c == 1) || (h->assign == 9 && c == 0) || (h->assign == 10 && c == 1);
    if(!subframe(&b, h->block, bps + (side ? 1 : 0)))
      return b.short_of ? -1 : 0;
  }
  end = (size_t)((b.pos + 7) / 8);
  if(end + 2 > n)
    return -1;
  /* the padding to a byte is zeros */
  if((b.pos & 7) && (p[end - 1] & (0xFFu >> (b.pos & 7))))
    return 0;
  if(chain_crc16(0, p, end) != ((uint16_t)p[end] << 8 | p[end + 1]))
    return 0;
  return (int64_t)end + 2;
}

/* ---- the read of the space ------------------------------------------------------------ */

static void flac_scan(chain_ctx_t *cc, const unsigned char *p, const size_t n, const uint64_t offset, const size_t from,
    const size_t limit)
{
  const unsigned int block = chain_block(cc);
  uint64_t at = offset + from;
  size_t i = from;
  if(chain_res(cc, at) != 0)
    at += block - chain_res(cc, at);
  for(; at < offset + limit && at + 8 <= offset + n; at += block)
  {
    const unsigned char *q = p + (at - offset);
    if(memcmp(q, "fLaC", 4) == 0 && (q[4] & 0x7F) == 0 && q[5] == 0 && q[6] == 0 && q[7] == 34)
      chain_add_head(cc, at, F_FLAC);
  }
  while(i < limit && i + 16 <= n)
  {
    const unsigned char *f = memchr(p + i, 0xFF, limit - i);
    size_t k;
    fhead_t h;
    if(f == NULL)
      break;
    k = (size_t)(f - p);
    i = k + 1;
    if(k + 16 > n || (p[k + 1] & 0xFE) != 0xF8)
      continue;
    if(frame_head(p + k, n - k, &h))
      chain_add_unit(cc, offset + k, F_FLAC, frame_key(h.number), h.params);
  }
}

/* ---- following a file ------------------------------------------------------------------ */

static int flac_begin(cwalk_t *w, uint64_t *first)
{
  flac_state_t *st = &w->st.flac;
  unsigned char h[8 + 34];
  memset(st, 0, sizeof(*st));
  if(!walk_read(w, 0, h, sizeof(h)) || memcmp(h, "fLaC", 4) != 0 || (h[4] & 0x7F) != 0 || h[7] != 34)
    return 0;
  st->min_block = (uint32_t)h[8] << 8 | h[9];
  st->max_block = (uint32_t)h[10] << 8 | h[11];
  st->min_frame = (uint32_t)h[12] << 16 | (uint32_t)h[13] << 8 | h[14];
  st->max_frame = (uint32_t)h[15] << 16 | (uint32_t)h[16] << 8 | h[17];
  st->rate = (uint32_t)h[18] << 12 | (uint32_t)h[19] << 4 | h[20] >> 4;
  st->channels = (uint8_t)(((h[20] >> 1) & 7) + 1);
  st->bps = (uint8_t)((((h[20] & 1) << 4) | h[21] >> 4) + 1);
  st->total = (uint64_t)(h[21] & 15) << 32 | chain_be32(h + 22);
  if(st->min_block < 16 || st->max_block < st->min_block || st->rate == 0 || st->bps < 4)
    return 0;
  st->in_meta = 1;
  *first = 4;
  return 1;
}

/* What a frame can be at most, by its samples. */
static uint32_t frame_most(const flac_state_t *st)
{
  if(st->max_frame > 0)
    return st->max_frame;
  return 64 + st->channels * ((st->max_block * (uint32_t)(st->bps + 1) + 7) / 8 + 8);
}

static int meta_unit(cwalk_t *w, const uint64_t x, cunit_t *u)
{
  unsigned char h[4];
  unsigned int type;
  uint32_t len;
  memset(u, 0, sizeof(*u));
  if(!walk_read(w, x, h, 4))
  {
    u->status = U_SHORT;
    return U_SHORT;
  }
  type = h[0] & 0x7F;
  len = (uint32_t)h[1] << 16 | (uint32_t)h[2] << 8 | h[3];
  u->status = U_BAD;
  /* STREAMINFO only first; reserved kinds aren't a file's */
  if((type == 0) != (x == 4) || type > 6 || len > META_MAX || (type == 0 && len != 34))
    return U_BAD;
  u->hdr = 4;
  u->len = 4 + (uint64_t)len;
  u->proof = P_FORM;
  u->sure = u->len;
  if(type == 1)
  {
    /* padding: zeros */
    const unsigned char *p;
    const size_t got = walk_get(w, x + 4, len, &p);
    size_t i;
    if(got < len)
    {
      u->status = U_SHORT;
      return U_SHORT;
    }
    for(i = 0; i < len; i++)
      if(p[i] != 0)
        return U_BAD;
  }
  else if(type == 4)
  {
    /* comments: a vendor string, then "NAME=value" strings, filling the block exactly */
    const unsigned char *p;
    const size_t got = walk_get(w, x + 4, len, &p);
    uint64_t at;
    uint32_t count;
    uint32_t c;
    if(got < len)
    {
      u->status = U_SHORT;
      return U_SHORT;
    }
    if(len < 8)
      return U_BAD;
    at = 4 + (uint64_t)chain_le32(p);
    if(at + 4 > len)
      return U_BAD;
    count = chain_le32(p + at);
    at += 4;
    for(c = 0; c < count; c++)
    {
      uint32_t l;
      if(at + 4 > len)
        return U_BAD;
      l = chain_le32(p + at);
      at += 4;
      if(at + l > len || memchr(p + at, '=', l) == NULL)
        return U_BAD;
      at += l;
    }
    if(at != len)
      return U_BAD;
  }
  else if(type == 3)
  {
    /* seek points, in order */
    const unsigned char *p;
    size_t got;
    uint64_t last = 0;
    uint32_t i;
    if(len % 18 != 0)
      return U_BAD;
    got = walk_get(w, x + 4, len, &p);
    if(got < len)
    {
      u->status = U_SHORT;
      return U_SHORT;
    }
    for(i = 0; i < len; i += 18)
    {
      const uint64_t sample = (uint64_t)chain_be32(p + i) << 32 | chain_be32(p + i + 4);
      if(sample == UINT64_MAX)
        continue;
      if(i > 0 && sample < last)
        return U_BAD;
      last = sample;
    }
  }
  else if(type == 6)
  {
    /* a picture: its fields, then its data, which can't be checked */
    unsigned char f[8];
    uint32_t mime;
    uint32_t desc;
    uint32_t data;
    if(!walk_read(w, x + 4, f, 8))
    {
      u->status = U_SHORT;
      return U_SHORT;
    }
    mime = chain_be32(f + 4);
    if(chain_be32(f) > 20 || mime > 256 || 8 + (uint64_t)mime + 4 > len)
      return U_BAD;
    if(!walk_read(w, x + 4 + 8 + mime, f, 4))
    {
      u->status = U_SHORT;
      return U_SHORT;
    }
    desc = chain_be32(f);
    if(12 + (uint64_t)mime + desc + 20 > len || !walk_read(w, x + 4 + 12 + mime + desc + 16, f, 4))
      return U_BAD;
    data = chain_be32(f);
    if(32 + (uint64_t)mime + desc + data != len)
      return U_BAD;
    u->proof = P_NONE;
    u->sure = 4 + 32 + (uint64_t)mime + desc;
  }
  else if(type == 2 || type == 5)
  {
    u->proof = P_NONE;
    u->sure = 4;
  }
  {
    /* every byte there */
    const unsigned char *p;
    if(type != 1 && type != 3 && type != 4 && walk_get(w, x, (size_t)u->len, &p) < u->len)
    {
      u->status = U_SHORT;
      return U_SHORT;
    }
  }
  u->status = U_OK;
  return U_OK;
}

static int flac_unit(cwalk_t *w, const uint64_t x, cunit_t *u)
{
  const flac_state_t *st = &w->st.flac;
  const unsigned char *p;
  size_t got;
  fhead_t h;
  int64_t len;
  if(st->in_meta)
    return meta_unit(w, x, u);
  memset(u, 0, sizeof(*u));
  u->proof = P_SUM;
  got = walk_get(w, x, frame_most(st) + 16, &p);
  if(got < 16)
  {
    u->status = U_SHORT;
    return U_SHORT;
  }
  u->status = U_BAD;
  if(!frame_head(p, got, &h))
    return U_BAD;
  /* a frame header (its CRC-8 checks out) that says it isn't this file's frame due here */
  u->link = P_NOT;
  if(h.block > st->max_block || h.channels != st->channels || (h.bps != 0 && h.bps != st->bps)
      || (h.rate != 0 && h.rate != st->rate))
    return U_BAD;
  /* the frame that comes here (or, after a gap, a later one), as the file's others */
  if(st->params != 0 && h.params != st->params)
    return U_BAD;
  if(st->total > 0)
  {
    /* within the file's samples; with a fixed block size, every frame that size but the
       last, which ends exactly at the end */
    const uint64_t first = h.variable ? h.number : h.number * st->max_block;
    if(first + h.block > st->total || (!h.variable && h.block != st->max_block && first + h.block != st->total))
      return U_BAD;
  }
  if(w->jumped ? h.number < st->number : h.number != st->number)
    return U_BAD;
  u->link = P_NONE;
  u->hdr = h.len;
  len = frame_len(p, got, &h, st->bps);
  if(len < 0)
  {
    u->status = U_SHORT;
    return U_SHORT;
  }
  if(len == 0)
    return U_BAD;
  u->status = U_OK;
  u->len = (uint64_t)len;
  u->sure = u->len;
  return U_OK;
}

static void flac_take(cwalk_t *w, const uint64_t x, const cunit_t *u)
{
  flac_state_t *st = &w->st.flac;
  unsigned char h[16];
  fhead_t fh;
  (void)u;
  if(st->in_meta)
  {
    if(walk_read(w, x, h, 1) && (h[0] & 0x80))
      st->in_meta = 0;
    return;
  }
  if(!walk_read(w, x, h, sizeof(h)) || !frame_head(h, sizeof(h), &fh))
    return;
  if(st->params == 0)
  {
    st->params = fh.params;
    st->variable = (uint8_t)fh.variable;
  }
  if(w->jumped || st->samples == 0)
    st->start = fh.variable ? fh.number : fh.number * st->max_block;
  st->number = fh.variable ? fh.number + fh.block : fh.number + 1;
  st->samples += fh.block;
}

static size_t add_frames(const cwalk_t *w, const uint64_t number, const uint64_t lo, const uint64_t hi, ccand_t *v,
    size_t n, const size_t max)
{
  const chain_ctx_t *cc = w->cc;
  const flac_state_t *st = &w->st.flac;
  size_t a;
  size_t b;
  size_t k;
  chain_lookup(cc, F_FLAC, frame_key(number), &a, &b);
  for(k = a; k < b && n < max; k++)
  {
    uint32_t params;
    const uint64_t at = chain_unit_at(cc, F_FLAC, k, NULL, &params);
    if((st->params != 0 && params != st->params) || chain_claimed(cc, at, w->s))
      continue;
    v[n].at = at;
    v[n].lo = lo;
    v[n].hi = hi;
    v[n].after_cut = 0;
    n++;
  }
  return n;
}

/* The first frame at at: where the padding block before it starts, if one does. */
static uint64_t padding_before(cwalk_t *w, const uint64_t at)
{
  unsigned char b[4096];
  unsigned char h[4];
  uint64_t zeros = 0;
  uint64_t d = at;
  while(zeros < PADDING_BACK && d > 4)
  {
    const unsigned int part = d - 4 >= sizeof(b) ? (unsigned int)sizeof(b) : (unsigned int)(d - 4);
    unsigned int i;
    if(!chain_read(w->cc, d - part, b, part, w->s))
      return CHAIN_HOLE;
    for(i = part; i > 0 && b[i - 1] == 0; i--)
      zeros++;
    d -= part - i;
    if(i > 0)
      break;
  }
  if(zeros == 0 || d < 4 || !chain_read(w->cc, d - 4, h, 4, w->s) || h[0] != 0x81
      || ((uint64_t)h[1] << 16 | (uint64_t)h[2] << 8 | h[3]) != zeros)
    return CHAIN_HOLE;
  return d - 4;
}

static size_t add_one(ccand_t *v, size_t n, const size_t max, const uint64_t at, const uint64_t lo, const uint64_t hi,
    const int after_cut)
{
  if(n >= max)
    return n;
  v[n].at = at;
  v[n].lo = lo;
  v[n].hi = hi;
  v[n].after_cut = after_cut;
  return n + 1;
}

static size_t flac_next(cwalk_t *w, const uint64_t x, const uint64_t len, ccand_t *v, const size_t max, const int skipping)
{
  const flac_state_t *st = &w->st.flac;
  const uint64_t most = frame_most(st);
  const uint64_t least = st->min_frame > 0 ? st->min_frame : 16;
  size_t n = 0;
  unsigned int d;
  if(st->in_meta)
  {
    /* a metadata block cut: found by the first frame, and the padding that usually ends
       the metadata just before it */
    size_t a;
    size_t b;
    size_t k;
    if(skipping)
      return 0;
    chain_lookup(w->cc, F_FLAC, frame_key(0), &a, &b);
    for(k = a; k < b && n < max; k++)
    {
      uint32_t params;
      const uint64_t at = chain_unit_at(w->cc, F_FLAC, k, NULL, &params);
      uint64_t pad;
      if(chain_claimed(w->cc, at, w->s))
        continue;
      pad = padding_before(w, at);
      if(pad != CHAIN_HOLE)
      {
        n = add_one(v, n, max, pad, 0, 0, 0);
        if(len > 0)
          n = add_one(v, n, max, pad, len, len, 1);
      }
      if(len > 0)
        n = add_one(v, n, max, at, len, len, 1);
    }
    return n;
  }
  if(skipping)
  {
    /* the next frame found, when only one piece has it */
    if(st->variable)
      return 0;
    for(d = 1; d < SKIP_FRAMES && n == 0; d++)
      n = add_frames(w, st->number + d, 0, 0, v, 0, max);
    return n == 1 ? 1 : 0;
  }
  if(!st->variable)
  {
    /* the frames after the cut one; its length isn't known until it is read across */
    for(d = 1; d <= LOOK_FRAMES; d++)
      n = add_frames(w, st->number + d, d * least, d * most, v, n, max);
  }
  else
  {
    /* numbered by their first sample: the next one's is known from the cut frame's own
       header */
    unsigned char h[16];
    fhead_t fh;
    if(walk_read(w, x, h, sizeof(h)) && frame_head(h, sizeof(h), &fh) && fh.number == st->number)
      n = add_frames(w, st->number + fh.block, least, most, v, n, max);
  }
  /* the cut frame itself, at the start of a piece */
  if(walk_res(w, x) == 0)
    n = add_frames(w, st->number, 0, 0, v, n, max);
  return n;
}

static int flac_complete(const cwalk_t *w)
{
  const flac_state_t *st = &w->st.flac;
  if(st->in_meta || st->total == 0 || st->params == 0)
    return 0;
  return (st->variable ? st->number : st->number * st->max_block) >= st->total;
}

static const char *flac_ext(const cwalk_t *w)
{
  (void)w;
  return "flac";
}

static void flac_describe(cwalk_t *w, const uint64_t end, const int complete, rebuild_file_t *f)
{
  const flac_state_t *st = &w->st.flac;
  const uint64_t next = st->variable ? st->number : st->number * st->max_block;
  (void)end;
  (void)complete;
  if(st->rate == 0)
    return;
  f->start = 0;
  f->end = (double)(st->total > 0 && next > st->total ? st->total : next) / st->rate;
  f->duration = (double)st->total / st->rate;
  if(!st->variable && st->total > 0)
    f->parts_total = (unsigned int)((st->total + st->max_block - 1) / st->max_block);
}

const cfmt_t chain_flac = {
  "flac", REBUILD_FLAC, 1, SKIP_TO_END, 16, 1u << 20,
  flac_scan, flac_begin, flac_unit, flac_take, flac_next, flac_complete, flac_ext, NULL, flac_describe, P_NONE, 0,
  NULL
};
