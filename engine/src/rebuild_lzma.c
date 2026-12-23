/*
 * salvor-engine — LZMA and LZMA2 unpacking, for following 7z archives in pieces.
 *
 * Written from the LZMA specification (lzma-specification.txt, Igor Pavlov, public
 * domain). It is plain and keeps everything in lz_state_t, so a state can be copied at
 * any symbol: a break in a 7z archive is tried with one piece after another from the
 * same state.
 *
 * An LZMA2 stream comes in chunks, each with its own range coder and its sizes before
 * and after packing in its header. A chunk whose data is what the encoder wrote ends
 * with the range coder's code at 0 exactly at its last packed byte; a chunk with a
 * wrong piece in it all but never does.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <string.h>
#include "rebuild_lzma.h"

#define TOP (1u << 24)
#define MODEL_BITS 11
#define MODEL_ONE (1u << MODEL_BITS)
#define MOVE_BITS 5

/* Where each kind of probability starts. */
#define P_IS_MATCH 0u       /* 12 states, 16 positions each */
#define P_IS_REP 192u
#define P_IS_REP_G0 204u
#define P_IS_REP_G1 216u
#define P_IS_REP_G2 228u
#define P_IS_REP0_LONG 240u /* 12 states, 16 positions each */
#define P_POS_SLOT 432u     /* 4 length states, 64 each */
#define P_SPEC_POS 688u     /* distances under 128, counted from 1 */
#define P_ALIGN 803u
#define P_LEN 819u          /* choice, choice 2, low (16 x 8), mid (16 x 8), high (256) */
#define P_REP_LEN 1333u
#define P_LITERAL LZ_FIXED

typedef struct
{
  uint32_t range;
  uint32_t code;
  const unsigned char *p;
  const unsigned char *end;
  int bad;                  /* it read past end */
} rc_t;

static inline void rc_norm(rc_t *rc)
{
  if(rc->range < TOP)
  {
    rc->range <<= 8;
    if(rc->p < rc->end)
      rc->code = (rc->code << 8) | *rc->p++;
    else
    {
      rc->bad = 1;
      rc->code <<= 8;
    }
  }
}

static inline unsigned int rc_bit(rc_t *rc, uint16_t *prob)
{
  uint32_t v = *prob;
  const uint32_t bound = (rc->range >> MODEL_BITS) * v;
  unsigned int bit;
  if(rc->code < bound)
  {
    v += (MODEL_ONE - v) >> MOVE_BITS;
    rc->range = bound;
    bit = 0;
  }
  else
  {
    v -= v >> MOVE_BITS;
    rc->code -= bound;
    rc->range -= bound;
    bit = 1;
  }
  *prob = (uint16_t)v;
  rc_norm(rc);
  return bit;
}

static uint32_t rc_direct(rc_t *rc, unsigned int n)
{
  uint32_t res = 0;
  do
  {
    uint32_t t;
    rc->range >>= 1;
    rc->code -= rc->range;
    t = 0u - (rc->code >> 31);
    rc->code += rc->range & t;
    rc_norm(rc);
    res = (res << 1) + (t + 1);
  } while(--n > 0);
  return res;
}

static unsigned int tree(rc_t *rc, uint16_t *p, const unsigned int bits)
{
  unsigned int m = 1;
  unsigned int i;
  for(i = 0; i < bits; i++)
    m = (m << 1) + rc_bit(rc, &p[m]);
  return m - (1u << bits);
}

static unsigned int reverse(rc_t *rc, uint16_t *p, const unsigned int bits)
{
  unsigned int m = 1;
  unsigned int sym = 0;
  unsigned int i;
  for(i = 0; i < bits; i++)
  {
    const unsigned int b = rc_bit(rc, &p[m]);
    m = (m << 1) + b;
    sym |= b << i;
  }
  return sym;
}

static unsigned int length(rc_t *rc, uint16_t *p, const unsigned int pos_state)
{
  if(rc_bit(rc, &p[0]) == 0)
    return tree(rc, p + 2 + (pos_state << 3), 3);
  if(rc_bit(rc, &p[1]) == 0)
    return 8 + tree(rc, p + 130 + (pos_state << 3), 3);
  return 16 + tree(rc, p + 258, 8);
}

static uint32_t distance(rc_t *rc, uint16_t *pr, const unsigned int len)
{
  const unsigned int ls = len < 3 ? len : 3;
  const unsigned int slot = tree(rc, pr + P_POS_SLOT + (ls << 6), 6);
  unsigned int nd;
  uint32_t dist;
  if(slot < 4)
    return slot;
  nd = (slot >> 1) - 1;
  dist = (2u | (slot & 1u)) << nd;
  if(slot < 14)
    return dist + reverse(rc, pr + P_SPEC_POS + dist - slot, nd);
  dist += rc_direct(rc, nd - 4) << 4;
  return dist + reverse(rc, pr + P_ALIGN, 4);
}

static inline void put(lz_state_t *s, lz_ring_t *r, const unsigned int b)
{
  r->buf[s->rp] = (unsigned char)b;
  if(++s->rp == r->size)
    s->rp = 0;
  s->out++;
  s->since_reset++;
}

static void reset_state(lz_state_t *s)
{
  const unsigned int n = LZ_FIXED + (0x300u << (s->lc + s->lp));
  unsigned int i;
  for(i = 0; i < n; i++)
    s->probs[i] = MODEL_ONE / 2;
  s->state = 0;
  s->rep[0] = s->rep[1] = s->rep[2] = s->rep[3] = 0;
}

/* One symbol: 0, 1 the end marker, -1 wrong. With marker, only the end marker will do. */
static int symbol(lz_state_t *s, lz_ring_t *r, rc_t *rc, const int marker)
{
  const unsigned int pos_state = (unsigned int)(s->out & ((1u << s->pb) - 1));
  const unsigned int st = s->state;
  uint16_t *pr = s->probs;
  unsigned int len;
  if(rc_bit(rc, &pr[P_IS_MATCH + (st << 4) + pos_state]) == 0)
  {
    const unsigned int prev = s->since_reset > 0 ? lz_byte(s, r, s->out - 1) : 0;
    const unsigned int ls = ((unsigned int)(s->out & ((1u << s->lp) - 1)) << s->lc) + (prev >> (8 - s->lc));
    uint16_t *lp = pr + P_LITERAL + 0x300u * ls;
    unsigned int sym = 1;
    if(marker)
      return -1;
    if(st >= 7)
    {
      unsigned int mb = lz_byte(s, r, s->out - s->rep[0] - 1);
      do
      {
        const unsigned int mbit = (mb >> 7) & 1;
        unsigned int bit;
        mb <<= 1;
        bit = rc_bit(rc, &lp[((1 + mbit) << 8) + sym]);
        sym = (sym << 1) | bit;
        if(mbit != bit)
          break;
      } while(sym < 0x100);
    }
    while(sym < 0x100)
      sym = (sym << 1) | rc_bit(rc, &lp[sym]);
    put(s, r, sym & 0xFF);
    s->state = (uint8_t)(st < 4 ? 0 : st < 10 ? st - 3 : st - 6);
    s->left--;
    return 0;
  }
  if(rc_bit(rc, &pr[P_IS_REP + st]))
  {
    if(marker || s->since_reset == 0)
      return -1;
    if(rc_bit(rc, &pr[P_IS_REP_G0 + st]) == 0)
    {
      if(rc_bit(rc, &pr[P_IS_REP0_LONG + (st << 4) + pos_state]) == 0)
      {
        if(s->rep[0] >= s->since_reset)
          return -1;
        s->state = (uint8_t)(st < 7 ? 9 : 11);
        put(s, r, lz_byte(s, r, s->out - s->rep[0] - 1));
        s->left--;
        return 0;
      }
    }
    else
    {
      uint32_t d;
      if(rc_bit(rc, &pr[P_IS_REP_G1 + st]) == 0)
        d = s->rep[1];
      else
      {
        if(rc_bit(rc, &pr[P_IS_REP_G2 + st]) == 0)
          d = s->rep[2];
        else
        {
          d = s->rep[3];
          s->rep[3] = s->rep[2];
        }
        s->rep[2] = s->rep[1];
      }
      s->rep[1] = s->rep[0];
      s->rep[0] = d;
    }
    len = length(rc, pr + P_REP_LEN, pos_state);
    s->state = (uint8_t)(st < 7 ? 8 : 11);
  }
  else
  {
    uint32_t dist;
    s->rep[3] = s->rep[2];
    s->rep[2] = s->rep[1];
    s->rep[1] = s->rep[0];
    len = length(rc, pr + P_LEN, pos_state);
    s->state = (uint8_t)(st < 7 ? 7 : 10);
    dist = distance(rc, pr, len);
    if(dist == 0xFFFFFFFFu)
      return 1;
    if(marker)
      return -1;
    s->rep[0] = dist;
  }
  len += 2;
  if(s->rep[0] >= s->since_reset || s->rep[0] >= s->dict || len > s->left)
    return -1;
  s->left -= len;
  {
    const uint64_t back = (uint64_t)s->rep[0] + 1;
    unsigned int i;
    for(i = 0; i < len; i++)
      put(s, r, lz_byte(s, r, s->out - back));
  }
  return 0;
}

/* The packed stream from at: *avail bytes (up to limit), at least as many as need, or
   all there are before limit; fewer only when they can't be read. */
static const unsigned char *bytes_at(lz_in_t *in, const uint64_t at, const size_t need, const uint64_t limit,
    size_t *avail)
{
  const size_t want = at >= limit ? 0 : (limit - at < need ? (size_t)(limit - at) : need);
  if(want > 0 && !(at >= in->buf_at && at + want <= in->buf_at + in->buf_len))
  {
    const size_t most = in->next < need ? need : in->next > LZ_INBUF ? LZ_INBUF : in->next;
    const size_t n = limit - at < most ? (size_t)(limit - at) : most;
    const int got = in->read(in->ctx, at, in->buf, n);
    in->next = most * 2;
    in->buf_at = at;
    in->buf_len = got > 0 ? (size_t)got : 0;
  }
  if(at < in->buf_at || at >= in->buf_at + in->buf_len)
  {
    *avail = 0;
    return in->buf;
  }
  {
    const uint64_t have = in->buf_at + in->buf_len;
    const uint64_t e = have < limit ? have : limit;
    *avail = e > at ? (size_t)(e - at) : 0;
  }
  return in->buf + (at - in->buf_at);
}

static uint64_t limit_of(const lz_state_t *s, const lz_in_t *in)
{
  return s->lzma2 ? s->chunk_end : in->end;
}

/* An LZMA2 chunk's header. */
static int chunk_header(lz_state_t *s, lz_in_t *in)
{
  size_t avail;
  const unsigned char *p = bytes_at(in, s->in, 6, in->end, &avail);
  unsigned int c;
  unsigned int hsize;
  if(avail == 0)
    return s->in >= in->end ? LZ_BAD : LZ_READ;
  c = p[0];
  if(c == 0)
  {
    s->in++;
    s->phase = LZ_DONE;
    return LZ_END;
  }
  if(c >= 3 && c < 0x80)
    return LZ_BAD;
  hsize = c < 0x80 ? 3 : (c >= 0xC0 ? 6 : 5);
  if(avail < hsize)
    return s->in + avail >= in->end ? LZ_BAD : LZ_READ;
  if(c == 1 || c >= 0xE0)
  {
    s->since_reset = 0;
    s->need_dict = 0;
    s->need_props = 1;
  }
  else if(s->need_dict)
    return LZ_BAD;
  if(c < 0x80)
  {
    s->left = ((unsigned int)p[1] << 8 | p[2]) + 1u;
    s->in += 3;
    s->chunk_end = s->in + s->left;
    if(s->chunk_end >= in->end)
      return LZ_BAD;
    s->phase = LZ_STORED;
    return LZ_MORE;
  }
  if(c >= 0xC0)
  {
    unsigned int d = p[5];
    unsigned int lc;
    unsigned int lp;
    if(d >= 9 * 5 * 5)
      return LZ_BAD;
    lc = d % 9;
    d /= 9;
    lp = d % 5;
    if(lc + lp > 4)
      return LZ_BAD;
    s->lc = (uint8_t)lc;
    s->lp = (uint8_t)lp;
    s->pb = (uint8_t)(d / 5);
    s->need_props = 0;
  }
  else if(s->need_props)
    return LZ_BAD;
  if(c >= 0xA0)
    reset_state(s);
  s->left = ((uint64_t)(c & 0x1F) << 16 | (unsigned int)p[1] << 8 | p[2]) + 1;
  s->in += hsize;
  s->chunk_end = s->in + ((unsigned int)p[3] << 8 | p[4]) + 1;
  if(s->chunk_end >= in->end)
    return LZ_BAD;
  s->phase = LZ_START;
  return LZ_MORE;
}

/* The range coder's first five bytes. */
static int rc_start(lz_state_t *s, lz_in_t *in)
{
  const uint64_t limit = limit_of(s, in);
  size_t avail;
  const unsigned char *p = bytes_at(in, s->in, 5, limit, &avail);
  if(avail < 5)
    return s->in + avail >= limit ? LZ_BAD : LZ_READ;
  if(p[0] != 0)
    return LZ_BAD;
  s->code = (uint32_t)p[1] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 8 | p[4];
  s->range = 0xFFFFFFFFu;
  if(s->code == s->range)
    return LZ_BAD;
  s->in += 5;
  s->phase = LZ_PACKED;
  return LZ_MORE;
}

/* An uncompressed chunk's bytes. */
static int stored(lz_state_t *s, lz_ring_t *r, lz_in_t *in, const uint64_t stop_in, const uint64_t stop_out)
{
  while(s->left > 0)
  {
    size_t avail;
    const unsigned char *p;
    uint64_t n = s->left;
    size_t i;
    if(s->in >= stop_in || s->out >= stop_out)
      return LZ_MORE;
    if(n > stop_in - s->in)
      n = stop_in - s->in;
    if(n > stop_out - s->out)
      n = stop_out - s->out;
    p = bytes_at(in, s->in, (size_t)(n < LZ_INBUF ? n : LZ_INBUF), s->chunk_end, &avail);
    if(avail == 0)
      return LZ_READ;
    if(n > avail)
      n = avail;
    for(i = 0; i < n; i++)
      put(s, r, p[i]);
    s->in += n;
    s->stored += n;
    s->left -= n;
  }
  s->phase = LZ_HEADER;
  return LZ_MORE;
}

/* LZMA data, a symbol at a time. */
static int packed(lz_state_t *s, lz_ring_t *r, lz_in_t *in, const uint64_t stop_in, const uint64_t stop_out)
{
  const uint64_t limit = limit_of(s, in);
  for(;;)
  {
    size_t avail;
    const unsigned char *p = bytes_at(in, s->in, LZ_SYMBOL_MAX, limit, &avail);
    const uint64_t base = s->in;
    const int to_limit = base + avail == limit;
    rc_t rc;
    int result = -1;
    if(!to_limit && avail < LZ_SYMBOL_MAX)
      return LZ_READ;
    rc.range = s->range;
    rc.code = s->code;
    rc.p = p;
    rc.end = p + avail;
    rc.bad = 0;
    for(;;)
    {
      int k;
      if(s->left == 0)
      {
        if(s->lzma2)
        {
          /* the chunk ends here, its code at 0 */
          result = rc.code == 0 && rc.p == rc.end && to_limit ? LZ_CHUNK : LZ_BAD;
          break;
        }
        if(rc.code == 0)
        {
          result = LZ_END;
          break;
        }
      }
      if(base + (uint64_t)(rc.p - p) >= stop_in || s->out >= stop_out)
      {
        result = LZ_MORE;
        break;
      }
      if(!to_limit && rc.end - rc.p < (ptrdiff_t)LZ_SYMBOL_MAX)
        break;
      k = symbol(s, r, &rc, s->left == 0);
      if(rc.bad || k < 0 || (k == 1 && s->lzma2))
      {
        result = LZ_BAD;
        break;
      }
      if(k == 1)
      {
        result = rc.code == 0 ? LZ_END : LZ_BAD;
        break;
      }
    }
    s->range = rc.range;
    s->code = rc.code;
    s->in = base + (uint64_t)(rc.p - p);
    if(result == LZ_CHUNK)
      s->phase = LZ_HEADER;
    else if(result == LZ_END)
      s->phase = LZ_DONE;
    if(result >= 0)
      return result;
  }
}

int lz_run(lz_state_t *s, lz_ring_t *ring, lz_in_t *in, const uint64_t stop_in, const uint64_t stop_out)
{
  for(;;)
  {
    int r;
    if(s->phase == LZ_DONE)
      return LZ_END;
    if(s->in >= stop_in || s->out >= stop_out)
      return LZ_MORE;
    switch(s->phase)
    {
      case LZ_HEADER:
        r = chunk_header(s, in);
        break;
      case LZ_START:
        r = rc_start(s, in);
        break;
      case LZ_STORED:
        r = stored(s, ring, in, stop_in, stop_out);
        break;
      default:
        r = packed(s, ring, in, stop_in, stop_out);
        break;
    }
    if(r != LZ_MORE || (s->phase != LZ_HEADER && s->phase != LZ_START && s->phase != LZ_STORED && s->phase != LZ_PACKED))
      return r;
    if(r == LZ_MORE && (s->in >= stop_in || s->out >= stop_out))
      return LZ_MORE;
  }
}

static void common_init(lz_state_t *s)
{
  memset(s, 0, offsetof(lz_state_t, probs));
}

int lz_init_lzma(lz_state_t *s, const unsigned char props[5], const uint64_t size)
{
  unsigned int d = props[0];
  common_init(s);
  if(d >= 9 * 5 * 5)
    return -1;
  s->lc = (uint8_t)(d % 9);
  d /= 9;
  s->lp = (uint8_t)(d % 5);
  s->pb = (uint8_t)(d / 5);
  if(s->lc + s->lp > 4)
    return -1;
  s->dict = (uint32_t)props[1] | (uint32_t)props[2] << 8 | (uint32_t)props[3] << 16 | (uint32_t)props[4] << 24;
  if(s->dict < 4096)
    s->dict = 4096;
  s->left = size;
  s->phase = LZ_START;
  reset_state(s);
  return 0;
}

int lz_init_lzma2(lz_state_t *s, const unsigned int prop)
{
  common_init(s);
  if(prop > 40)
    return -1;
  s->dict = prop == 40 ? 0xFFFFFFFFu : (2u | (prop & 1u)) << (prop / 2 + 11);
  s->lzma2 = 1;
  s->phase = LZ_HEADER;
  s->need_dict = 1;
  s->need_props = 1;
  return 0;
}

uint32_t lz_dict_of(const lz_state_t *s)
{
  return s->dict;
}

void lz_copy(lz_state_t *to, const lz_state_t *from)
{
  memcpy(to, from, offsetof(lz_state_t, probs) + (LZ_FIXED + (0x300u << (from->lc + from->lp))) * sizeof(uint16_t));
}
