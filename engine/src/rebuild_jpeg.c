/*
 * salvor-engine — Rebuild fragmented files: JPEG photos.
 * The method is in docs/research/rebuild-fragmented-files.md ("JPEG").
 *
 * A JPEG has no checksum, but its coded data is strict: Huffman codes from the photo's
 * own tables, 63 coefficients at most in a block, DC values a real picture can have,
 * byte stuffing after every 0xFF, restart markers in order, and the end marker exactly
 * after the last block. And a photo is smooth: the rows of pixels on each side of a
 * block edge meet much as neighbouring rows inside a block do. Where a photo's data
 * breaks off on the disk, the piece that follows it in the file is the one whose first
 * rows meet the rows above them as smoothly as the photo's own rows meet each other,
 * clearly better than any other piece. Joins made this way are "likely", never proven.
 *
 * 1. Catalogue (during the shared pass): photo headers at the start of a block, and
 *    blocks that can be coded data.
 * 2. Each photo is followed from its header for as long as its data runs on. A photo
 *    that reaches its end marker exactly after its last block is whole.
 * 3. Orphans: blocks of coded data that no photo reached.
 * 4. Each photo that broke off is followed again; where it breaks, every orphan piece
 *    is tried as what comes next, and the best is taken when it passes.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define _FILE_OFFSET_BITS 64
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "rebuild_int.h"
#ifdef JPEG_DEBUG
#include <stdio.h>
#define DBG(...) fprintf(stderr, __VA_ARGS__)
#else
#define DBG(...) do { } while(0)
#endif

/* A photo's header, up to its coded data, is looked for in this much. */
#define HEADER_READ (256u << 10)
/* Coded data is read this much at a time, and read on when less than MARGIN is left. */
#define WINDOW (1u << 20)
#define MARGIN (16u << 10)
/* Edge scores, as a multiple of the photo's own rows just above: a block boundary whose
   rows meet worse than SUSPECT may be a break; a join may be no worse than JOIN_MAX,
   and must be clearly better (by MARGIN_RATIO) than any other piece. Measured on 180
   photos (Kodak, KDE's avatars and wallpapers, the same scenes at qualities 70 to 95,
   with and without restart markers) cut into pieces 2,500 times: the true piece scores
   1.0 with 99% under 1.33, and beats the next best by 1.66 times or more in 99%; every
   wrong piece under 1.5 had another within 1.47 times of it. */
#define SUSPECT 2.0
/* A boundary this far off is a break, not the picture: inside photos' own data no
   boundary measured above 2.4 (in 30,000, packed and scattered), while 70% of true
   breaks are above 3 (87% above 2; 5% are no worse than 1.5, and can't be seen). */
#define HARD_BREAK 3.0
#define JOIN_MAX 1.5
#define MARGIN_RATIO 1.5
/* Block edges needed to judge a boundary or a piece. */
#define MIN_EDGES 8
/* A piece is given up early once its rows meet this badly over this many edges: none
   of the pieces given up so in the photos measured (65% of the wrong ones) would have
   ended under 2.25, so none could have been chosen or stood in the way of a choice. */
#define GIVE_UP_EDGES 32
#define GIVE_UP_RATIO 4.0
/* Boundaries looked back over when a photo's data goes wrong: the latest, and among
   them those where the rows met less well than usual stay longest. */
#define BACK 8
/* How much of a piece is decoded to judge it: a first look, then its first block (a
   piece can be a block long, and what follows it is someone else's). */
#define FIRST_LOOK 1024u
#define TRY_BLOCKS 1u
/* Rounds of joining: a piece can become a candidate only once another photo has taken
   the piece in front of it. */
#define ROUNDS 3
/* When a photo finds no piece to follow it among the pieces' starts, every block inside
   them is tried too (where pieces of many photos lie packed together, as on a card filled
   again, most pieces start in the middle of a run of coded data): this many blocks in all,
   read this much at a time. A block in the middle of another photo's data starts in the
   middle of its codes, and nearly always goes wrong within a few bytes. */
#define DEEP_BUDGET (1u << 20)
#define DEEP_WINDOW (1u << 20)
/* The beginnings of orphan pieces kept in memory. */
#define CACHE_MAX (256u << 20)

/* ======================================================================================
   A baseline JPEG decoder that can stop and start at any MCU. It checks the coded data
   strictly and works out the top and bottom two rows of every block, nothing more.
   ====================================================================================== */

#define FAST_BITS 9

typedef struct
{
  uint16_t fast[1 << FAST_BITS];   /* (length << 8) | value, or 0 for a longer code */
  int32_t mincode[17];
  int32_t maxcode[17];             /* -1: no code of this length */
  int32_t valptr[17];
  uint8_t vals[256];
  uint8_t present;
} huff_t;

typedef struct
{
  uint8_t id, h, v, tq, td, ta;
  int dc_max;                      /* the largest quantised DC a real picture can have */
} comp_t;

typedef struct
{
  unsigned int width, height;
  unsigned int ncomp;              /* in the scan */
  comp_t comp[4];
  unsigned int mcux, mcuy, mcus;   /* MCUs across, down, in all */
  unsigned int cols[4];            /* block columns of each component */
  unsigned int coloff[4];          /* where each component's start in the edge array */
  unsigned int edge_cols;
  unsigned int restart;            /* MCUs between restart markers, or 0 */
  uint16_t q[4][64];               /* zigzag order */
  huff_t dc[4], ac[4];
  size_t scan;                     /* where the coded data starts, from the SOI */
} header_t;

typedef struct
{
  uint64_t acc;
  int nbits;
  int dc[4];
  unsigned int mcu;                /* the next MCU */
  unsigned int rst;                /* the next restart marker expected, 0-7 */
} state_t;

/* The bottom two rows of the last block decoded in a block column. */
typedef struct
{
  uint8_t rows[2][8];
} edge_t;

enum { JD_OK = 0, JD_MORE = 1, JD_BAD = 2, JD_DONE = 3 };

typedef struct
{
  const header_t *h;
  const unsigned char *p;          /* the bytes being decoded */
  size_t n;
  size_t pos;                      /* the next byte to load */
  int at_marker;                   /* stopped at a marker at pos */
  state_t s;
  edge_t *edges;                   /* edge_cols of them */
  /* The MCU just decoded, its blocks against the blocks above them (top edges only):
     how far the rows across each edge differ, and how far neighbouring rows inside the
     two blocks do, halved, plus 8 per edge to keep flat areas from dividing by nothing. */
  double num, den;
  unsigned int edges_scored;
} jd_t;

static const uint8_t zigzag[64] = {
  0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5,
  12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
  35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
  58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63 };

static float idct_t[8][8];
static int idct_ready = 0;

static void idct_init(void)
{
  int y, v;
  for(y = 0; y < 8; y++)
    for(v = 0; v < 8; v++)
      idct_t[y][v] = (float)((v == 0 ? sqrt(0.5) : 1.0) / 2.0 * cos((2 * y + 1) * v * 3.14159265358979323846 / 16.0));
  idct_ready = 1;
}

static int huff_build(huff_t *t, const unsigned char *counts, const unsigned char *vals, const unsigned int total)
{
  int32_t code = 0;
  unsigned int k = 0;
  unsigned int l;
  memset(t, 0, sizeof(*t));
  for(l = 1; l <= 16; l++)
  {
    const unsigned int n = counts[l - 1];
    unsigned int i;
    t->mincode[l] = code;
    t->valptr[l] = (int32_t)k;
    for(i = 0; i < n; i++)
    {
      if(code >= (1 << l))
        return -1;
      if(l <= FAST_BITS)
      {
        const unsigned int shift = FAST_BITS - l;
        unsigned int j;
        for(j = 0; j < (1u << shift); j++)
          t->fast[((unsigned int)code << shift) | j] = (uint16_t)((l << 8) | vals[k]);
      }
      code++;
      k++;
    }
    t->maxcode[l] = n > 0 ? code - 1 : -1;
    code <<= 1;
  }
  if(k != total)
    return -1;
  memcpy(t->vals, vals, total);
  t->present = 1;
  return 0;
}

/* From the SOI to the end of the SOS. 0, or -1 for anything but a baseline (or extended
   sequential, Huffman-coded, 8-bit) photo whose every component is in one scan. */
static int parse_header(const unsigned char *p, const size_t n, header_t *h)
{
  size_t i = 2;
  unsigned int have_q = 0;
  unsigned int nf = 0;
  comp_t frame[4];
  memset(h, 0, sizeof(*h));
  if(n < 4 || p[0] != 0xFF || p[1] != 0xD8)
    return -1;
  while(i + 4 <= n)
  {
    unsigned int m;
    size_t len;
    const unsigned char *seg;
    size_t slen;
    if(p[i] != 0xFF)
      return -1;
    while(i < n && p[i] == 0xFF)
      i++;
    if(i + 3 > n)
      return -1;
    m = p[i++];
    if(m == 0x01)
      continue;
    if(m == 0x00 || m == 0xD8 || m == 0xD9 || (m >= 0xD0 && m <= 0xD7))
      return -1;
    len = ((size_t)p[i] << 8) | p[i + 1];
    if(len < 2 || i + len > n)
      return -1;
    seg = p + i + 2;
    slen = len - 2;
    switch(m)
    {
      case 0xDB:
        while(slen > 0)
        {
          const unsigned int pq = seg[0] >> 4;
          const unsigned int tq = seg[0] & 15;
          const size_t size = 1 + 64 * (size_t)(pq + 1);
          unsigned int k;
          if(tq > 3 || pq > 1 || slen < size)
            return -1;
          for(k = 0; k < 64; k++)
          {
            h->q[tq][k] = pq ? (uint16_t)((seg[1 + 2 * k] << 8) | seg[2 + 2 * k]) : seg[1 + k];
            if(h->q[tq][k] == 0)
              return -1;
          }
          have_q |= 1u << tq;
          seg += size;
          slen -= size;
        }
        break;
      case 0xC4:
        while(slen > 0)
        {
          const unsigned int tc = seg[0] >> 4;
          const unsigned int th = seg[0] & 15;
          unsigned int total = 0;
          unsigned int k;
          if(tc > 1 || th > 3 || slen < 17)
            return -1;
          for(k = 0; k < 16; k++)
            total += seg[1 + k];
          if(total > 256 || slen < 17 + (size_t)total)
            return -1;
          if(huff_build(tc ? &h->ac[th] : &h->dc[th], seg + 1, seg + 17, total) < 0)
            return -1;
          seg += 17 + total;
          slen -= 17 + total;
        }
        break;
      case 0xC0:
      case 0xC1:
      {
        unsigned int c;
        if(slen < 6 || seg[0] != 8)
          return -1;
        h->height = ((unsigned int)seg[1] << 8) | seg[2];
        h->width = ((unsigned int)seg[3] << 8) | seg[4];
        nf = seg[5];
        if(h->height == 0 || h->width == 0 || nf < 1 || nf > 4 || slen < 6 + 3 * (size_t)nf)
          return -1;
        for(c = 0; c < nf; c++)
        {
          frame[c].id = seg[6 + 3 * c];
          frame[c].h = seg[7 + 3 * c] >> 4;
          frame[c].v = seg[7 + 3 * c] & 15;
          frame[c].tq = seg[8 + 3 * c];
          if(frame[c].h < 1 || frame[c].h > 4 || frame[c].v < 1 || frame[c].v > 4 || frame[c].tq > 3)
            return -1;
        }
        break;
      }
      case 0xC2: case 0xC3: case 0xC5: case 0xC6: case 0xC7: case 0xC9: case 0xCA: case 0xCB:
      case 0xCD: case 0xCE: case 0xCF:
        return -1;
      case 0xDD:
        if(slen < 2)
          return -1;
        h->restart = ((unsigned int)seg[0] << 8) | seg[1];
        break;
      case 0xDA:
      {
        const unsigned int ns = slen > 0 ? seg[0] : 0;
        unsigned int hmax = 1;
        unsigned int vmax = 1;
        unsigned int blocks = 0;
        unsigned int c;
        if(nf == 0 || ns != nf || slen < 1 + 2 * (size_t)ns + 3)
          return -1;
        for(c = 0; c < ns; c++)
        {
          unsigned int f;
          for(f = 0; f < nf && frame[f].id != seg[1 + 2 * c]; f++)
            ;
          if(f == nf)
            return -1;
          h->comp[c] = frame[f];
          h->comp[c].td = seg[2 + 2 * c] >> 4;
          h->comp[c].ta = seg[2 + 2 * c] & 15;
          if(h->comp[c].td > 3 || h->comp[c].ta > 3 || !h->dc[h->comp[c].td].present
              || !h->ac[h->comp[c].ta].present || !(have_q & (1u << h->comp[c].tq)))
            return -1;
        }
        if(seg[1 + 2 * ns] != 0 || seg[2 + 2 * ns] != 63 || seg[3 + 2 * ns] != 0)
          return -1;
        h->ncomp = ns;
        if(ns == 1)
          h->comp[0].h = h->comp[0].v = 1;
        for(c = 0; c < ns; c++)
        {
          if(h->comp[c].h > hmax)
            hmax = h->comp[c].h;
          if(h->comp[c].v > vmax)
            vmax = h->comp[c].v;
          blocks += h->comp[c].h * h->comp[c].v;
        }
        if(blocks > 10)
          return -1;
        h->mcux = (h->width + 8 * hmax - 1) / (8 * hmax);
        h->mcuy = (h->height + 8 * vmax - 1) / (8 * vmax);
        h->mcus = h->mcux * h->mcuy;
        for(c = 0; c < ns; c++)
        {
          h->cols[c] = h->mcux * h->comp[c].h;
          h->coloff[c] = h->edge_cols;
          h->edge_cols += h->cols[c];
          h->comp[c].dc_max = 1024 / h->q[h->comp[c].tq][0] + 2;
        }
        h->scan = i + len;
        return 0;
      }
      default:
        break;
    }
    i += len;
  }
  return -1;
}

static void fill(jd_t *d)
{
  while(d->s.nbits <= 56 && !d->at_marker && d->pos < d->n)
  {
    const unsigned int c = d->p[d->pos];
    if(c == 0xFF)
    {
      if(d->pos + 1 >= d->n)
        return;
      if(d->p[d->pos + 1] != 0)
      {
        d->at_marker = 1;
        return;
      }
      d->pos += 2;
    }
    else
      d->pos++;
    d->s.acc |= (uint64_t)c << (56 - d->s.nbits);
    d->s.nbits += 8;
  }
}

/* Out of bits: the coded data ran into a marker (bad), or the bytes ran out (more). */
static int short_of_bits(const jd_t *d)
{
  return d->at_marker ? JD_BAD : JD_MORE;
}

static int get_bits(jd_t *d, const unsigned int n, int *v)
{
  if((unsigned int)d->s.nbits < n)
  {
    fill(d);
    if((unsigned int)d->s.nbits < n)
      return short_of_bits(d);
  }
  *v = n == 0 ? 0 : (int)(d->s.acc >> (64 - n));
  d->s.acc = n == 0 ? d->s.acc : d->s.acc << n;
  d->s.nbits -= (int)n;
  return JD_OK;
}

static int get_huff(jd_t *d, const huff_t *t, int *v)
{
  unsigned int e;
  unsigned int code;
  unsigned int l;
  if(d->s.nbits < 16)
    fill(d);
  e = t->fast[d->s.acc >> (64 - FAST_BITS)];
  if(e != 0)
  {
    l = e >> 8;
    if((unsigned int)d->s.nbits < l)
      return short_of_bits(d);
    d->s.acc <<= l;
    d->s.nbits -= (int)l;
    *v = (int)(e & 255);
    return JD_OK;
  }
  code = (unsigned int)(d->s.acc >> 48);
  for(l = FAST_BITS + 1; l <= 16; l++)
  {
    const int32_t c = (int32_t)(code >> (16 - l));
    if(t->maxcode[l] >= 0 && c >= t->mincode[l] && c <= t->maxcode[l])
    {
      if((unsigned int)d->s.nbits < l)
        return short_of_bits(d);
      d->s.acc <<= l;
      d->s.nbits -= (int)l;
      *v = t->vals[t->valptr[l] + c - t->mincode[l]];
      return JD_OK;
    }
  }
  return d->s.nbits < 16 ? short_of_bits(d) : JD_BAD;
}

static int extend(const int v, const unsigned int s)
{
  return s == 0 ? 0 : v < (1 << (s - 1)) ? v - (1 << s) + 1 : v;
}

/* One 8x8 block; its rows 0, 1, 6 and 7 go to out. */
static int decode_block(jd_t *d, const unsigned int c, uint8_t out[4][8])
{
  static const int rows[4] = { 0, 1, 6, 7 };
  const header_t *h = d->h;
  const comp_t *comp = &h->comp[c];
  const uint16_t *q = h->q[comp->tq];
  float coef[64];
  unsigned int k;
  unsigned int i;
  unsigned int vlim = 1;           /* rows (v) and columns (u) up to the last coefficient */
  unsigned int ulim = 1;
  int s;
  int v;
  int r;
  if((r = get_huff(d, &h->dc[comp->td], &s)) != JD_OK)
    return r;
  if(s > 11)
    return JD_BAD;
  if((r = get_bits(d, (unsigned int)s, &v)) != JD_OK)
    return r;
  d->s.dc[c] += extend(v, (unsigned int)s);
  if(d->s.dc[c] > comp->dc_max || d->s.dc[c] < -comp->dc_max)
    return JD_BAD;
  memset(coef, 0, sizeof(coef));
  coef[0] = (float)(d->s.dc[c] * q[0]);
  for(k = 1; k < 64; )
  {
    int rs;
    unsigned int run;
    if((r = get_huff(d, &h->ac[comp->ta], &rs)) != JD_OK)
      return r;
    run = (unsigned int)rs >> 4;
    s = rs & 15;
    if(s == 0)
    {
      if(run == 15)
      {
        k += 16;
        if(k > 63)
          return JD_BAD;
        continue;
      }
      if(run != 0)
        return JD_BAD;
      break;
    }
    if(s > 10)
      return JD_BAD;
    k += run;
    if(k > 63)
      return JD_BAD;
    if((r = get_bits(d, (unsigned int)s, &v)) != JD_OK)
      return r;
    coef[zigzag[k]] = (float)(extend(v, (unsigned int)s) * q[k]);
    if((zigzag[k] >> 3) >= vlim)
      vlim = (zigzag[k] >> 3) + 1u;
    if((zigzag[k] & 7) >= ulim)
      ulim = (zigzag[k] & 7) + 1u;
    k++;
  }
  if(vlim == 1 && ulim == 1)
  {
    /* flat: only the DC */
    const float sum = 128.0f + idct_t[0][0] * idct_t[0][0] * coef[0];
    const uint8_t px = sum < 0 ? 0 : sum > 255 ? 255 : (uint8_t)(sum + 0.5f);
    memset(out, px, 4 * 8);
    return JD_OK;
  }
  /* Only the four rows the edges use, and only over the coefficients there are. */
  for(i = 0; i < 4; i++)
  {
    const int y = rows[i];
    float tmp[8];
    unsigned int u;
    unsigned int x;
    for(u = 0; u < 8; u++)
    {
      float sum = 0;
      unsigned int vv;
      for(vv = 0; vv < vlim; vv++)
        sum += idct_t[y][vv] * coef[vv * 8 + u];
      tmp[u] = sum;
    }
    for(x = 0; x < 8; x++)
    {
      float sum = 128.0f;
      for(u = 0; u < ulim; u++)
        sum += idct_t[x][u] * tmp[u];
      out[i][x] = sum < 0 ? 0 : sum > 255 ? 255 : (uint8_t)(sum + 0.5f);
    }
  }
  return JD_OK;
}

/* A restart marker is due before this MCU: what's left of the bits is the last byte's
   padding. */
static int restart_marker(jd_t *d)
{
  size_t i;
  if(d->s.nbits >= 8)
    return JD_BAD;
  fill(d);
  if(!d->at_marker)
    return d->pos + 1 >= d->n ? JD_MORE : JD_BAD;
  for(i = d->pos; i < d->n && d->p[i] == 0xFF; i++)
    ;
  if(i >= d->n)
    return JD_MORE;
  if(d->p[i] != 0xD0 + d->s.rst)
    return JD_BAD;
  d->pos = i + 1;
  d->at_marker = 0;
  d->s.acc = 0;
  d->s.nbits = 0;
  memset(d->s.dc, 0, sizeof(d->s.dc));
  d->s.rst = (d->s.rst + 1) & 7;
  return JD_OK;
}

/* After the last MCU: the end marker, where the next coded byte would be. Its offset in
   the bytes, or -1 when something else is there; JD_MORE as -2. */
static long end_marker(jd_t *d)
{
  size_t i;
  if(d->s.nbits >= 8)
    return -1;
  fill(d);
  if(!d->at_marker)
    return d->pos + 1 >= d->n ? -2 : -1;
  for(i = d->pos; i < d->n && d->p[i] == 0xFF; i++)
    ;
  if(i >= d->n)
    return -2;
  return d->p[i] == 0xD9 ? (long)i - 1 : -1;
}

/* Decodes one MCU, with the restart marker before it when one is due. JD_MORE: the bytes
   ran out first, and nothing changed. JD_DONE: the last MCU was decoded before. */
static int decode_mcu(jd_t *d)
{
  const header_t *h = d->h;
  const state_t saved = d->s;
  const size_t saved_pos = d->pos;
  const int saved_marker = d->at_marker;
  uint8_t px[4][4][4][4][8];       /* [component][y][x][rows 0, 1, 6, 7][8] */
  const unsigned int mx = d->s.mcu % h->mcux;
  const unsigned int my = d->s.mcu / h->mcux;
  unsigned int c;
  int r = JD_OK;
  if(d->s.mcu >= h->mcus)
    return JD_DONE;
  if(h->restart > 0 && d->s.mcu > 0 && d->s.mcu % h->restart == 0)
    r = restart_marker(d);
  for(c = 0; c < h->ncomp && r == JD_OK; c++)
  {
    unsigned int y;
    unsigned int x;
    for(y = 0; y < h->comp[c].v && r == JD_OK; y++)
      for(x = 0; x < h->comp[c].h && r == JD_OK; x++)
        r = decode_block(d, c, px[c][y][x]);
  }
  if(r != JD_OK)
  {
    if(r == JD_MORE)
    {
      d->s = saved;
      d->pos = saved_pos;
      d->at_marker = saved_marker;
    }
    return r;
  }
  d->num = 0;
  d->den = 0;
  d->edges_scored = 0;
  for(c = 0; c < h->ncomp; c++)
  {
    const unsigned int hc = h->comp[c].h;
    const unsigned int vc = h->comp[c].v;
    unsigned int x;
    for(x = 0; x < hc; x++)
    {
      edge_t *e = &d->edges[h->coloff[c] + mx * hc + x];
      if(my > 0)
      {
        const uint8_t *b0 = px[c][0][x][0];
        const uint8_t *b1 = px[c][0][x][1];
        unsigned int across = 0;
        unsigned int inside = 0;
        unsigned int k;
        for(k = 0; k < 8; k++)
        {
          const int a6 = e->rows[0][k];
          const int a7 = e->rows[1][k];
          across += (unsigned int)abs(b0[k] - a7);
          inside += (unsigned int)(abs(a7 - a6) + abs(b1[k] - b0[k]));
        }
        d->num += across;
        d->den += inside / 2.0 + 8.0;
        d->edges_scored++;
      }
      memcpy(e->rows[0], px[c][vc - 1][x][2], 8);
      memcpy(e->rows[1], px[c][vc - 1][x][3], 8);
    }
  }
  d->s.mcu++;
  return JD_OK;
}

/* ======================================================================================
   The catalogue: photo headers, and blocks that can be coded data.
   ====================================================================================== */

typedef struct
{
  uint64_t start;
  uint64_t end;                    /* exclusive */
} span_t;

typedef struct
{
  span_t *v;
  size_t count;
  size_t room;
  int ended;                       /* the last span ends with a photo's end marker */
} spans_t;

static int add_span(spans_t *s, const uint64_t start, const uint64_t end, const int ends)
{
  /* Spans come in order: one that touches the last is merged with it, unless a photo's
     data ended there (nothing goes on past its end marker: what follows is another
     piece). */
  const int merge = s->count > 0 && s->v[s->count - 1].end >= start && !s->ended;
  s->ended = ends;
  if(merge)
  {
    if(end > s->v[s->count - 1].end)
      s->v[s->count - 1].end = end;
    return 0;
  }
  if(s->count == s->room)
  {
    const size_t room = s->room ? s->room * 2 : 1024;
    span_t *v = realloc(s->v, room * sizeof(*v));
    if(v == NULL)
      return -1;
    s->v = v;
    s->room = room;
  }
  s->v[s->count].start = start;
  s->v[s->count].end = end;
  s->count++;
  return 0;
}

typedef struct
{
  uint64_t header;
  uint64_t claim_end;              /* [header, claim_end) is this photo's for now */
  uint8_t broken;
  uint8_t unsupported;
  uint8_t done;                    /* rebuilt (whole or in part) in a round */
  unsigned int tried;              /* orphan pieces there were when last tried */
} photo_t;

typedef struct
{
  uint64_t start;
  uint64_t end;
  unsigned char *cache;            /* its first bytes, or NULL */
  size_t cached;
} orphan_t;

struct jpeg_ctx
{
  reader_t disk;
  const rebuild_range_t *ranges;
  unsigned int range_count;
  unsigned int block;
  uint64_t origin;
  /* the catalogue */
  uint64_t classified_to;
  unsigned char *blockbuf;
  photo_t *photos;
  size_t photo_count;
  size_t photo_room;
  spans_t data;
  int no_memory;
  /* joining */
  orphan_t *orphans;
  size_t orphan_count;
  size_t orphan_room;
  unsigned int generation;         /* goes up each time an orphan piece starts somewhere new */
  size_t cache_used;
  /* Boundaries where a photo's rows stopped meeting the rows above them, or its data
     went wrong: most likely where one piece ends and another begins, even in the middle
     of a run of coded data. Kept until the orphans are made, then split at as found. */
  uint64_t *hints;
  size_t hint_count;
  size_t hint_room;
  int orphans_made;
  uint64_t deep_left;              /* blocks inside orphans that may still be tried */
};

typedef struct jpeg_ctx jpeg_ctx_t;

/* How varied the bytes are, in bits a byte (8 for random data). */
static double entropy_of(const unsigned char *q, const size_t len)
{
  unsigned int count[256];
  double e = 0;
  size_t i;
  memset(count, 0, sizeof(count));
  for(i = 0; i < len; i++)
    count[q[i]]++;
  for(i = 0; i < 256; i++)
    if(count[i] > 0)
    {
      const double f = (double)count[i] / (double)len;
      e -= f * log2(f);
    }
  return e;
}

/* Coded data with no 0xFF to show it: smooth parts of a picture code to few bits, and 7%
   of 4 KiB blocks in the photos measured have no stuffed byte. Such a block can still be
   told apart by having no 0xFF at all while its bytes are as varied as coded data (6.5
   bits or more measured): random data has a 0xFF every 256 bytes, and text whose bytes
   avoid it is far less varied (base64 at most 6). Small blocks have too few bytes to
   tell. */
#define PLAIN_MIN 2048u
#define PLAIN_ENTROPY 6.2

/* Coded data runs to the block's end, with a byte stuffed after each 0xFF, restart
   markers, or the end marker (what follows that is the next file's or nothing's). Too
   little of it to tell (no stuffed 0xFF before the end, as in text, zeros, or random
   data whose first 0xFF happens to be followed by 0xD9) doesn't count, unless the block
   has the look of coded data that needed no stuffing. 1 for coded data, 2 for coded data
   that ends in this block. */
static int looks_coded(const unsigned char *q, const size_t len)
{
  size_t i = 0;
  unsigned int stuffed = 0;
  while(i < len)
  {
    const unsigned char *f = memchr(q + i, 0xFF, len - i);
    size_t j;
    unsigned int c;
    if(f == NULL)
      break;
    j = (size_t)(f - q);
    if(j + 1 >= len)
      break;
    c = q[j + 1];
    if(c == 0x00)
      stuffed++;
    else if(c == 0xD9)
    {
      if(stuffed > 0)
        return 2;
      return j >= PLAIN_MIN && entropy_of(q, j) >= PLAIN_ENTROPY ? 2 : 0;
    }
    else if(c < 0xD0 || c > 0xD7)
      return 0;
    i = j + 2;
  }
  if(stuffed > 0)
    return 1;
  return len >= PLAIN_MIN && entropy_of(q, len) >= PLAIN_ENTROPY;
}

static void classify(jpeg_ctx_t *jc, const unsigned char *q, const uint64_t off)
{
  if(q[0] == 0xFF && q[1] == 0xD8 && q[2] == 0xFF)
  {
    if(jc->photo_count == jc->photo_room)
    {
      const size_t room = jc->photo_room ? jc->photo_room * 2 : 256;
      photo_t *v = realloc(jc->photos, room * sizeof(*v));
      if(v == NULL)
      {
        jc->no_memory = 1;
        return;
      }
      jc->photos = v;
      jc->photo_room = room;
    }
    memset(&jc->photos[jc->photo_count], 0, sizeof(photo_t));
    jc->photos[jc->photo_count].header = off;
    jc->photo_count++;
    return;
  }
  {
    const int coded = looks_coded(q, jc->block);
    if(coded != 0 && add_span(&jc->data, off, off + jc->block, coded == 2) < 0)
      jc->no_memory = 1;
  }
}

static void jpeg_chunk(void *ctx, const unsigned char *p, const size_t n, const uint64_t offset, const uint64_t range_end)
{
  jpeg_ctx_t *jc = (jpeg_ctx_t *)ctx;
  const uint64_t block = jc->block;
  const uint64_t end = offset + n;
  uint64_t b;
  if(jc->no_memory)
    return;
  b = offset > jc->classified_to ? offset : jc->classified_to;
  /* the first block boundary at or after b */
  b += (block - mod_of((int64_t)b - (int64_t)jc->origin, block)) % block;
  for(; b + block <= end && b + block <= range_end && !jc->no_memory; b += block)
    classify(jc, p + (b - offset), b);
  /* A block cut by the chunk's end is read whole. */
  if(b < end && b + block <= range_end && !jc->no_memory)
  {
    if(read_at(&jc->disk, jc->blockbuf, (unsigned int)block, b) == (int)block)
      classify(jc, jc->blockbuf, b);
    b += block;
  }
  if(b > jc->classified_to)
    jc->classified_to = b;
}

/* ======================================================================================
   Following a photo's data.
   ====================================================================================== */

/* A block boundary passed: the decoder's state at the last MCU before it whose bytes
   all came from before it, and how well the rows after it meet the rows above. */
typedef struct
{
  uint64_t h;                      /* the boundary, on the disk */
  state_t s;
  edge_t *edges;
  unsigned char prefix[8192];      /* the bytes from where the state had read to h */
  size_t prefix_len;
  double base;                     /* the photo's own rows: num / den over the row above */
  double *ring_num;                /* and the row itself, to carry on from after a join */
  double *ring_den;
  unsigned int *ring_cnt;
  double ring_sum_num;
  double ring_sum_den;
  double ring_sum_cnt;
  double num, den;                 /* the rows after h against the rows before */
  unsigned int scored;
  double ratio;                    /* (num / den) / base, once judged; 0 if it couldn't be */
  int judged;
  uint64_t run_from;               /* where the run of boundaries that look off, up to this
                                      one, starts: its own h when the one before looked fine */
  unsigned int piece;              /* the photo's piece it's in (pieces lie anywhere on the
                                      disk: h means something only beside others in it) */
} snap_t;

typedef struct
{
  rebuild_piece_t *v;
  unsigned int count;
  unsigned int room;
} pieces_t;

typedef struct
{
  jpeg_ctx_t *jc;
  header_t h;
  jd_t d;
  edge_t *edges;
  /* the window: bytes from the disk, the first `split` of them (just after a join) from
     before the join, the rest from the current piece */
  buf_t win;
  size_t len;
  uint64_t seg0;                   /* disk offset of win[0] */
  size_t split;                    /* win[split..] come from seg1 on */
  uint64_t seg1;
  uint64_t limit;                  /* the current piece's range ends here */
  int source_end;                  /* nothing more can be read */
  /* the photo's own rows: num and den of the last row's MCUs */
  double *ring_num;
  double *ring_den;
  unsigned int *ring_cnt;
  double ring_sum_num;
  double ring_sum_den;
  double ring_sum_cnt;
  /* boundaries */
  snap_t snaps[BACK];
  unsigned int snap_count;         /* how many of snaps hold one, the newest last */
  uint64_t next_h;
  state_t last_s;                  /* the state after the last MCU, and how far it had read */
  uint64_t last_read;
  /* MCU columns before the last MCU wrote over them */
  edge_t undo[10];
  unsigned int undo_count;
  unsigned int undo_at[10];
  pieces_t pieces;
  unsigned int joins;
  uint64_t error_at;               /* where the data went wrong, when it did */
  uint64_t first_suspect;          /* the first boundary judged suspect */
  uint64_t carried_suspect;        /* the first suspect boundary since the last join where
                                      nothing better was found and the data was followed on */
  unsigned int carried_mcu;
  uint64_t carried_hard;           /* the same, when it looked like a break for certain */
} walk_t;

static uint64_t disk_of(const walk_t *w, const size_t i)
{
  return i < w->split ? w->seg0 + i : w->seg1 + (i - w->split);
}

static const rebuild_range_t *range_of(const jpeg_ctx_t *jc, const uint64_t off)
{
  unsigned int lo = 0;
  unsigned int hi = jc->range_count;
  while(lo < hi)
  {
    const unsigned int mid = (lo + hi) / 2;
    if(jc->ranges[mid].end < off)
      lo = mid + 1;
    else
      hi = mid;
  }
  return lo < jc->range_count && jc->ranges[lo].start <= off ? &jc->ranges[lo] : NULL;
}

static uint64_t next_boundary(const walk_t *w, const uint64_t after)
{
  const uint64_t block = w->jc->block;
  return after + block - mod_of((int64_t)after - (int64_t)w->jc->origin, block);
}

/* Fills the window from off on: n bytes of the current piece (up to its range's end). */
static int load(walk_t *w, const unsigned char *prefix, const size_t prefix_len, const uint64_t prefix_at,
    const uint64_t off)
{
  const uint64_t want = w->limit > off ? w->limit - off : 0;
  const unsigned int n = want < WINDOW ? (unsigned int)want : WINDOW;
  unsigned char *p = room_for(&w->win, prefix_len + WINDOW);
  int got;
  if(p == NULL)
    return -1;
  if(prefix_len > 0)
    memcpy(p, prefix, prefix_len);
  got = n > 0 ? read_at(&w->jc->disk, p + prefix_len, n, off) : 0;
  if(got < 0)
    got = 0;
  w->len = prefix_len + (size_t)got;
  w->seg0 = prefix_at;
  w->split = prefix_len;
  w->seg1 = off;
  w->source_end = (unsigned int)got < n || off + (unsigned int)got >= w->limit;
  w->d.p = w->win.p;
  w->d.n = w->len;
  w->d.pos = 0;
  w->d.at_marker = 0;
  return 0;
}

static void walk_free(walk_t *w)
{
  unsigned int i;
  for(i = 0; i < BACK; i++)
  {
    free(w->snaps[i].edges);
    free(w->snaps[i].ring_num);
    free(w->snaps[i].ring_den);
    free(w->snaps[i].ring_cnt);
  }
  free(w->edges);
  free(w->ring_num);
  free(w->ring_den);
  free(w->ring_cnt);
  free(w->win.p);
  free(w->pieces.v);
}

static int add_piece(pieces_t *ps, const uint64_t offset, const uint64_t length)
{
  if(ps->count == ps->room)
  {
    const unsigned int room = ps->room ? ps->room * 2 : 16;
    rebuild_piece_t *v = realloc(ps->v, room * sizeof(*v));
    if(v == NULL)
      return -1;
    ps->v = v;
    ps->room = room;
  }
  ps->v[ps->count].offset = offset;
  ps->v[ps->count].length = length;
  ps->count++;
  return 0;
}

/* Starts following the photo whose SOI is at off. -1: not a photo this can follow. */
static int walk_start(walk_t *w, jpeg_ctx_t *jc, const uint64_t off)
{
  const rebuild_range_t *range = range_of(jc, off);
  unsigned char *head;
  int got;
  unsigned int i;
  memset(w, 0, sizeof(*w));
  w->jc = jc;
  if(range == NULL)
    return -1;
  w->limit = range->end + 1 < jc->disk.size ? range->end + 1 : jc->disk.size;
  head = malloc(HEADER_READ);
  if(head == NULL)
    return -1;
  got = read_at(&jc->disk, head, w->limit - off < HEADER_READ ? (unsigned int)(w->limit - off) : HEADER_READ, off);
  if(got <= 0 || parse_header(head, (size_t)got, &w->h) < 0)
  {
    free(head);
    return -1;
  }
  free(head);
  w->edges = calloc(w->h.edge_cols, sizeof(edge_t));
  w->ring_num = calloc(w->h.mcux, sizeof(double));
  w->ring_den = calloc(w->h.mcux, sizeof(double));
  w->ring_cnt = calloc(w->h.mcux, sizeof(unsigned int));
  if(w->edges == NULL || w->ring_num == NULL || w->ring_den == NULL || w->ring_cnt == NULL)
    return -1;
  for(i = 0; i < BACK; i++)
    if((w->snaps[i].edges = malloc(w->h.edge_cols * sizeof(edge_t))) == NULL
        || (w->snaps[i].ring_num = malloc(w->h.mcux * sizeof(double))) == NULL
        || (w->snaps[i].ring_den = malloc(w->h.mcux * sizeof(double))) == NULL
        || (w->snaps[i].ring_cnt = malloc(w->h.mcux * sizeof(unsigned int))) == NULL)
      return -1;
  w->first_suspect = UINT64_MAX;
  w->carried_suspect = UINT64_MAX;
  w->carried_hard = UINT64_MAX;
  if(add_piece(&w->pieces, off, 0) < 0)
    return -1;
  w->d.h = &w->h;
  w->d.edges = w->edges;
  if(load(w, NULL, 0, 0, off + w->h.scan) < 0)
    return -1;
  w->last_s = w->d.s;
  w->last_read = off + w->h.scan;
  w->next_h = next_boundary(w, off + w->h.scan);
  return 0;
}

/* The ratio of the photo's own rows: num / den over the last row, steadied by what
   photos usually have (0.8 to 1.1 measured) counted as PRIOR_EDGES edges: that matters
   only when the photo has few edges of its own yet, near its top. */
#define DEFAULT_BASE 1.0
#define PRIOR_EDGES 16.0
/* Smooth rows (a clear sky: 0.25) would make any detail below them look like a break. */
#define BASE_FLOOR 0.5
static double base_of(const walk_t *w)
{
  const double per_edge = w->ring_sum_cnt > 0 ? w->ring_sum_den / w->ring_sum_cnt : 24.0;
  const double prior = PRIOR_EDGES * per_edge;
  const double base = (w->ring_sum_num + DEFAULT_BASE * prior) / (w->ring_sum_den + prior);
  return base < BASE_FLOOR ? BASE_FLOOR : base;
}

/* Copies [from, to) of the disk, which the walk has read, into out. */
static size_t bytes_before(const walk_t *w, const uint64_t from, const uint64_t to, unsigned char *out, const size_t room)
{
  const size_t n = to - from;
  if(to <= from || n > room)
    return 0;
  if(from >= w->seg1 && to <= w->seg1 + (w->len - w->split))
  {
    memcpy(out, w->win.p + w->split + (from - w->seg1), n);
    return n;
  }
  return read_at(&w->jc->disk, out, (unsigned int)n, from) == (int)n ? n : 0;
}

enum { WALK_DONE, WALK_SUSPECT, WALK_BAD, WALK_END, WALK_FAIL };

/* The MCU just decoded joins the photo's own rows. */
static void ring_add(walk_t *w)
{
  const unsigned int slot = (w->d.s.mcu - 1) % w->h.mcux;
  w->ring_sum_num += w->d.num - w->ring_num[slot];
  w->ring_sum_den += w->d.den - w->ring_den[slot];
  w->ring_sum_cnt += (double)w->d.edges_scored - w->ring_cnt[slot];
  w->ring_num[slot] = w->d.num;
  w->ring_den[slot] = w->d.den;
  w->ring_cnt[slot] = w->d.edges_scored;
}

static void hint_break(jpeg_ctx_t *jc, uint64_t h);

/* Judges the newest snapshot: its rows have all been seen. */
static void judge_newest(walk_t *w)
{
  snap_t *sn;
  if(w->snap_count == 0)
    return;
  sn = &w->snaps[w->snap_count - 1];
  if(sn->judged)
    return;
  sn->judged = 1;
  if(sn->scored >= MIN_EDGES && sn->base > 0 && sn->den > 0)
    sn->ratio = sn->num / sn->den / sn->base;
  if(sn->ratio > SUSPECT && sn->run_from < w->first_suspect)
    w->first_suspect = sn->run_from;
  if(sn->ratio > SUSPECT)
    hint_break(w->jc, sn->h);
  DBG("  judge h=%llu ratio=%.3f scored=%u base=%.3f mcu=%u\n", (unsigned long long)sn->h, sn->ratio, sn->scored, sn->base, sn->s.mcu);
}

/* A snapshot at boundary h: the state s, which had read the disk up to `read` (<= h);
   the edges as they are, less what the last MCU wrote when undo is set. */
static void push_snap(walk_t *w, const uint64_t h, const int undo)
{
  const header_t *hd = &w->h;
  snap_t *sn;
  unsigned int i;
  judge_newest(w);
  if(w->snap_count == BACK)
  {
    /* Room for the new one: the oldest goes, but a boundary where the rows met less
       well than usual is kept while there are plainer ones to let go (the break can be
       there, though the photo went wrong only later). Never the newest two. */
    const unsigned int cur = w->pieces.count - 1;
    unsigned int out = 0;
    for(i = 0; i + 2 < BACK; i++)
      if(w->snaps[i].piece != cur)
        break;
    if(i + 2 >= BACK)
      for(i = 0; i + 2 < BACK; i++)
        if(w->snaps[i].ratio <= JOIN_MAX)
          break;
    if(i + 2 < BACK)
      out = i;
    {
      const snap_t gone = w->snaps[out];
      memmove(&w->snaps[out], &w->snaps[out + 1], (BACK - 1 - out) * sizeof(snap_t));
      w->snaps[BACK - 1] = gone;
    }
    w->snap_count--;
  }
  sn = &w->snaps[w->snap_count];
  sn->h = h;
  sn->s = w->last_s;
  memcpy(sn->edges, w->edges, hd->edge_cols * sizeof(edge_t));
  if(undo)
    for(i = 0; i < w->undo_count; i++)
      sn->edges[w->undo_at[i]] = w->undo[i];
  sn->prefix_len = 0;
  if(w->last_read < h)
  {
    sn->prefix_len = bytes_before(w, w->last_read, h, sn->prefix, sizeof(sn->prefix));
    if(sn->prefix_len == 0)
      sn->prefix_len = (size_t)-1;   /* couldn't keep them: can't be joined here */
  }
  /* After a boundary that looks off, its rows may be another photo's: they don't
     get to raise the measure the next boundary is judged by. */
  sn->base = base_of(w);
  sn->run_from = h;
  sn->piece = w->pieces.count - 1;
  if(w->snap_count > 0 && w->snaps[w->snap_count - 1].ratio > JOIN_MAX && w->snaps[w->snap_count - 1].piece == sn->piece)
  {
    const snap_t *prev = &w->snaps[w->snap_count - 1];
    if(prev->base < sn->base)
      sn->base = prev->base;
    sn->run_from = prev->run_from;
  }
  memcpy(sn->ring_num, w->ring_num, hd->mcux * sizeof(double));
  memcpy(sn->ring_den, w->ring_den, hd->mcux * sizeof(double));
  memcpy(sn->ring_cnt, w->ring_cnt, hd->mcux * sizeof(unsigned int));
  sn->ring_sum_num = w->ring_sum_num;
  sn->ring_sum_den = w->ring_sum_den;
  sn->ring_sum_cnt = w->ring_sum_cnt;
  sn->num = sn->den = 0;
  sn->scored = 0;
  sn->ratio = 0;
  sn->judged = 0;
  w->snap_count++;
}

/* Decodes on until something happens. WALK_DONE: the last MCU and the end marker (*end
   is the disk offset just after it). WALK_SUSPECT: the boundary of the newest snapshot
   but one was judged suspect (only when stop_suspect). WALK_BAD: the data went wrong at
   w->error_at. WALK_END: the data ran out at w->error_at (at the end of its range, a
   snapshot there). */
static int walk_on(walk_t *w, const int stop_suspect, uint64_t *end)
{
  const header_t *h = &w->h;
  for(;;)
  {
    unsigned int c;
    int r;
    uint64_t read_to;
    /* Read on before the window runs short. */
    if(w->d.n - w->d.pos < MARGIN && !w->source_end && w->d.pos >= w->split)
    {
      const uint64_t from = disk_of(w, w->d.pos);
      if(load(w, NULL, 0, 0, from) < 0)
        return WALK_FAIL;
    }
    /* Keep what the MCU will write over. */
    w->undo_count = 0;
    if(w->d.s.mcu < h->mcus)
    {
      const unsigned int mx = w->d.s.mcu % h->mcux;
      for(c = 0; c < h->ncomp; c++)
      {
        unsigned int x;
        for(x = 0; x < h->comp[c].h; x++)
        {
          const unsigned int col = h->coloff[c] + mx * h->comp[c].h + x;
          w->undo_at[w->undo_count] = col;
          w->undo[w->undo_count] = w->edges[col];
          w->undo_count++;
        }
      }
    }
    r = decode_mcu(&w->d);
    if(r == JD_MORE)
    {
      /* The data ran out: at the end of the piece's range, that's a boundary too. */
      w->error_at = w->limit;
      if(w->last_read <= w->limit && mod_of((int64_t)w->limit - (int64_t)w->jc->origin, w->jc->block) == 0
          && (w->snap_count == 0 || w->snaps[w->snap_count - 1].h < w->limit))
        push_snap(w, w->limit, 0);
      judge_newest(w);
      return WALK_END;
    }
    if(r == JD_BAD)
    {
      w->error_at = disk_of(w, w->d.pos > 0 ? w->d.pos - 1 : 0);
      DBG("  bad: pos %llu marker %d next_h %llu last_read %llu split %zu\n", (unsigned long long)disk_of(w, w->d.pos),
          w->d.at_marker, (unsigned long long)w->next_h, (unsigned long long)w->last_read, w->split);
      /* The MCU that went wrong may have been the first past a boundary: the break can
         be there. Its state is the one before it; nothing it decoded was kept. */
      if(w->d.pos >= w->split && disk_of(w, w->d.pos) + (w->d.at_marker ? 2 : 0) > w->next_h
          && w->last_read <= w->next_h)
      {
        push_snap(w, w->next_h, 0);
        if(w->error_at < w->next_h)
          w->error_at = w->next_h;
      }
      /* the data after the newest boundary went wrong: another piece likely starts there */
      if(w->snap_count > 0 && w->snaps[w->snap_count - 1].h <= w->error_at)
        hint_break(w->jc, w->snaps[w->snap_count - 1].h);
      judge_newest(w);
      return WALK_BAD;
    }
    if(r == JD_DONE)
    {
      const long at = end_marker(&w->d);
      if(at == -2)
      {
        w->error_at = disk_of(w, w->d.pos);
        judge_newest(w);
        return WALK_END;
      }
      if(at < 0)
      {
        w->error_at = disk_of(w, w->d.pos);
        judge_newest(w);
        return WALK_BAD;
      }
      *end = disk_of(w, (size_t)at) + 2;
      return WALK_DONE;
    }
    /* The MCU just decoded is w->d.s.mcu - 1. */
    read_to = disk_of(w, w->d.pos);
    if(w->d.pos > w->split && read_to > w->next_h)
    {
      /* It read past a boundary: the state before it is the boundary's snapshot. */
      const int was_suspect = w->snap_count > 0 && !w->snaps[w->snap_count - 1].judged;
      push_snap(w, w->next_h, 1);
      w->next_h = next_boundary(w, read_to);
      if(w->next_h == read_to)
        w->next_h += w->jc->block;
      if(stop_suspect && was_suspect && w->snap_count >= 2 && w->snaps[w->snap_count - 2].ratio > SUSPECT)
      {
        /* this MCU counts for the new boundary */
        snap_t *sn = &w->snaps[w->snap_count - 1];
        sn->num += w->d.num;
        sn->den += w->d.den;
        sn->scored += w->d.edges_scored;
        w->last_s = w->d.s;
        w->last_read = read_to;
        ring_add(w);
        return WALK_SUSPECT;
      }
    }
    if(w->snap_count > 0 && w->d.edges_scored > 0)
    {
      snap_t *sn = &w->snaps[w->snap_count - 1];
      if(w->d.s.mcu - 1 < sn->s.mcu + h->mcux)
      {
        sn->num += w->d.num;
        sn->den += w->d.den;
        sn->scored += w->d.edges_scored;
      }
    }
    ring_add(w);
    w->last_s = w->d.s;
    w->last_read = read_to;
  }
}

/* ======================================================================================
   Trying pieces where a photo breaks off.
   ====================================================================================== */

typedef struct
{
  int ok;                          /* decoded without going wrong */
  int complete;                    /* ran to the photo's end marker */
  int given_up;                    /* stopped early: its rows meet far too badly */
  double num, den;
  unsigned int scored;
} trial_t;

/* Decodes from the snapshot on through data: how the rows after the boundary meet the
   rows above it. */
static trial_t try_piece(walk_t *w, const snap_t *sn, const unsigned char *data, const size_t len, buf_t *buf,
    edge_t *work)
{
  const header_t *h = &w->h;
  trial_t t;
  jd_t d;
  unsigned char *p;
  int r;
  memset(&t, 0, sizeof(t));
  p = room_for(buf, sn->prefix_len + len);
  if(p == NULL)
    return t;
  memcpy(p, sn->prefix, sn->prefix_len);
  memcpy(p + sn->prefix_len, data, len);
  memcpy(work, sn->edges, h->edge_cols * sizeof(edge_t));
  memset(&d, 0, sizeof(d));
  d.h = h;
  d.p = p;
  d.n = sn->prefix_len + len;
  d.edges = work;
  d.s = sn->s;
  while((r = decode_mcu(&d)) == JD_OK)
  {
    if(d.s.mcu - 1 < sn->s.mcu + h->mcux)
    {
      t.num += d.num;
      t.den += d.den;
      t.scored += d.edges_scored;
      if(t.scored >= GIVE_UP_EDGES && t.num > GIVE_UP_RATIO * sn->base * t.den)
      {
        t.given_up = 1;
        t.ok = 1;
        return t;
      }
    }
    else
      break;
  }
  if(r == JD_BAD)
    return t;
  if(r == JD_DONE)
  {
    const long at = end_marker(&d);
    if(at == -1)
      return t;
    t.complete = at >= 0;
  }
  t.ok = 1;
  return t;
}

static double trial_score(const trial_t *t)
{
  return t->den > 0 ? t->num / t->den : 0;
}

/* A piece judged: a trial that went right and had enough edges, or reached the end. */
static int judged(const trial_t *t)
{
  return t->ok && (t->scored >= MIN_EDGES || (t->complete && t->scored > 0));
}

/* off is in one of the photo's own pieces: the one being followed runs to h for now. */
static int in_pieces(const walk_t *w, const uint64_t off, const uint64_t h)
{
  unsigned int i;
  for(i = 0; i < w->pieces.count; i++)
  {
    const uint64_t start = w->pieces.v[i].offset;
    const uint64_t end = i + 1 == w->pieces.count ? h : start + w->pieces.v[i].length;
    if(off >= start && off < end)
      return 1;
  }
  return 0;
}

/* How much of an orphan piece's start to look at, and the bytes (cached when there's room). */
static const unsigned char *orphan_bytes(jpeg_ctx_t *jc, orphan_t *o, const size_t want, buf_t *spare, size_t *len)
{
  const uint64_t avail = o->end - o->start;
  const size_t n = avail < want ? (size_t)avail : want;
  unsigned char *p;
  if(o->cache != NULL && o->cached >= n)
  {
    *len = n;
    return o->cache;
  }
  if(jc->cache_used + n <= CACHE_MAX && (p = realloc(o->cache, n)) != NULL)
  {
    jc->cache_used += n - o->cached;
    o->cache = p;
    o->cached = 0;
    if(read_at(&jc->disk, p, (unsigned int)n, o->start) != (int)n)
      return NULL;
    o->cached = n;
    *len = n;
    return p;
  }
  p = room_for(spare, n);
  if(p == NULL || read_at(&jc->disk, p, (unsigned int)n, o->start) != (int)n)
    return NULL;
  *len = n;
  return p;
}

/* Where the photo breaks off at sn->h: the orphan piece that best continues it, or
   none. With contiguous, what follows on the disk is a candidate too, and wins unless
   another piece is clearly better. Returns the chosen offset in *chosen, h itself for
   carrying on, or UINT64_MAX for none. */
typedef struct
{
  double best, second;
  uint64_t best_at;
  int have_best, have_second;
} ranking_t;

static void rank(ranking_t *r, const double score, const uint64_t at)
{
  if(!r->have_best || score < r->best)
  {
    if(r->have_best)
    {
      r->second = r->best;
      r->have_second = 1;
    }
    r->best = score;
    r->best_at = at;
    r->have_best = 1;
  }
  else if(!r->have_second || score < r->second)
  {
    r->second = score;
    r->have_second = 1;
  }
}

/* With deep, every block inside the orphans is a candidate too, as far as the budget
   goes. */
static int try_inside(walk_t *w, const snap_t *sn, ranking_t *r, buf_t *buf, buf_t *spare, edge_t *work)
{
  jpeg_ctx_t *jc = w->jc;
  const size_t want = (size_t)TRY_BLOCKS * jc->block;
  size_t i;
  for(i = 0; i < jc->orphan_count && jc->deep_left > 0; i++)
  {
    const orphan_t *o = &jc->orphans[i];
    uint64_t from;
    for(from = o->start + jc->block; from < o->end && jc->deep_left > 0; from += DEEP_WINDOW)
    {
      const uint64_t to = o->end - from < (uint64_t)DEEP_WINDOW + want ? o->end : from + DEEP_WINDOW + want;
      const size_t n = (size_t)(to - from);
      unsigned char *p = room_for(spare, n);
      size_t off;
      if(p == NULL)
        return -1;
      if(read_at(&jc->disk, p, (unsigned int)n, from) != (int)n)
        continue;
      for(off = 0; off < DEEP_WINDOW && off < n && jc->deep_left > 0; off += jc->block)
      {
        const uint64_t at = from + off;
        trial_t t;
        if(at == sn->h || in_pieces(w, at, sn->h))
          continue;
        jc->deep_left--;
        t = try_piece(w, sn, p + off, n - off < want ? n - off : want, buf, work);
        if(judged(&t))
          rank(r, trial_score(&t), at);
      }
    }
  }
  return 0;
}

static int find_next(walk_t *w, const snap_t *sn, const int contiguous, const int deep, uint64_t *chosen)
{
  jpeg_ctx_t *jc = w->jc;
  const size_t want = (size_t)TRY_BLOCKS * jc->block;
  buf_t buf = { NULL, 0 };
  buf_t spare = { NULL, 0 };
  edge_t *work;
  ranking_t r;
  size_t i;
  memset(&r, 0, sizeof(r));
  r.best_at = UINT64_MAX;
  *chosen = UINT64_MAX;
  if(sn->prefix_len == (size_t)-1 || sn->base <= 0)
  {
    DBG("find_next h=%llu: no prefix (%zu) or base %.3f\n", (unsigned long long)sn->h, sn->prefix_len, sn->base);
    return 0;
  }
  work = malloc(w->h.edge_cols * sizeof(edge_t));
  if(work == NULL)
    return -1;
  if(contiguous)
  {
    const rebuild_range_t *range = range_of(jc, sn->h);
    unsigned char *p = room_for(&spare, want);
    const uint64_t lim = range == NULL ? sn->h : (range->end + 1 < jc->disk.size ? range->end + 1 : jc->disk.size);
    const size_t n = lim > sn->h ? (lim - sn->h < want ? (size_t)(lim - sn->h) : want) : 0;
    if(p != NULL && n > 0 && read_at(&jc->disk, p, (unsigned int)n, sn->h) == (int)n)
    {
      const trial_t t = try_piece(w, sn, p, n, &buf, work);
      if(judged(&t))
        rank(&r, trial_score(&t), sn->h);
    }
  }
  for(i = 0; i < jc->orphan_count; i++)
  {
    orphan_t *o = &jc->orphans[i];
    const unsigned char *bytes;
    size_t len;
    trial_t t;
    if(o->start == sn->h || o->start >= o->end || in_pieces(w, o->start, sn->h))
      continue;
    /* a first look drops most pieces that aren't this photo's coded data */
    bytes = orphan_bytes(jc, o, FIRST_LOOK < want ? FIRST_LOOK : want, &spare, &len);
    if(bytes == NULL)
      continue;
    t = try_piece(w, sn, bytes, len, &buf, work);
    if(!t.ok)
      continue;
    if(!t.complete && !t.given_up)
    {
      bytes = orphan_bytes(jc, o, want, &spare, &len);
      if(bytes == NULL)
        continue;
      t = try_piece(w, sn, bytes, len, &buf, work);
    }
    if(judged(&t))
      rank(&r, trial_score(&t), o->start);
  }
  if(deep && try_inside(w, sn, &r, &buf, &spare, work) < 0)
  {
    free(work);
    free(buf.p);
    free(spare.p);
    return -1;
  }
  free(work);
  free(buf.p);
  free(spare.p);
  DBG("find_next h=%llu contiguous=%d deep=%d prefix=%zu base=%.3f best=%.3f at %llu second=%.3f (have %d %d) orphans %zu mcu %u/%u\n",
      (unsigned long long)sn->h, contiguous, deep, sn->prefix_len, sn->base, r.have_best ? r.best / sn->base : -1.0,
      (unsigned long long)r.best_at, r.have_second ? r.second / sn->base : -1.0, r.have_best, r.have_second,
      jc->orphan_count, sn->s.mcu, w->h.mcux);
  if(!r.have_best)
    return 0;
  if(contiguous && r.best_at == sn->h)
  {
    *chosen = sn->h;
    return 0;
  }
  if(r.best / sn->base <= JOIN_MAX && (!r.have_second || r.second >= MARGIN_RATIO * r.best))
    *chosen = r.best_at;
  return 0;
}

/* Carries on from the snapshot with the piece at b. */
static int join_at(walk_t *w, const unsigned int k, const uint64_t b)
{
  snap_t *sn = &w->snaps[k];
  const rebuild_range_t *range = range_of(w->jc, b);
  rebuild_piece_t *last = &w->pieces.v[w->pieces.count - 1];
  /* only where the piece being followed can break off */
  if(sn->piece != w->pieces.count - 1 || sn->h < last->offset)
    return -1;
  last->length = sn->h - last->offset;
  if(add_piece(&w->pieces, b, 0) < 0 || range == NULL)
    return -1;
  w->joins++;
  w->limit = range->end + 1 < w->jc->disk.size ? range->end + 1 : w->jc->disk.size;
  w->d.s = sn->s;
  memcpy(w->edges, sn->edges, w->h.edge_cols * sizeof(edge_t));
  memcpy(w->ring_num, sn->ring_num, w->h.mcux * sizeof(double));
  memcpy(w->ring_den, sn->ring_den, w->h.mcux * sizeof(double));
  memcpy(w->ring_cnt, sn->ring_cnt, w->h.mcux * sizeof(unsigned int));
  w->ring_sum_num = sn->ring_sum_num;
  w->ring_sum_den = sn->ring_sum_den;
  w->ring_sum_cnt = sn->ring_sum_cnt;
  if(load(w, sn->prefix, sn->prefix_len, sn->h - sn->prefix_len, b) < 0)
    return -1;
  w->last_s = sn->s;
  w->last_read = b;
  w->next_h = b + w->jc->block;
  /* Boundaries from k on are gone: the join decided them. */
  w->snap_count = k;
  w->first_suspect = UINT64_MAX;
  w->carried_suspect = UINT64_MAX;
  w->carried_hard = UINT64_MAX;
  return 0;
}

/* ======================================================================================
   Orphan pieces.
   ====================================================================================== */

static int add_orphan(jpeg_ctx_t *jc, const size_t at, const uint64_t start, const uint64_t end)
{
  if(jc->orphan_count == jc->orphan_room)
  {
    const size_t room = jc->orphan_room ? jc->orphan_room * 2 : 1024;
    orphan_t *v = realloc(jc->orphans, room * sizeof(*v));
    if(v == NULL)
      return -1;
    jc->orphans = v;
    jc->orphan_room = room;
  }
  memmove(&jc->orphans[at + 1], &jc->orphans[at], (jc->orphan_count - at) * sizeof(orphan_t));
  memset(&jc->orphans[at], 0, sizeof(orphan_t));
  jc->orphans[at].start = start;
  jc->orphans[at].end = end;
  jc->orphan_count++;
  jc->generation++;
  return 0;
}

/* Another piece likely starts at h: an orphan that runs on through it becomes two. */
static int split_at(jpeg_ctx_t *jc, const uint64_t h)
{
  size_t i;
  for(i = 0; i < jc->orphan_count; i++)
  {
    orphan_t *o = &jc->orphans[i];
    if(o->start < h && h < o->end)
    {
      const uint64_t tail = o->end;
      o->end = h;
      if(o->cached > h - o->start)
        o->cached = (size_t)(h - o->start);
      return add_orphan(jc, i + 1, h, tail);
    }
  }
  return 0;
}

static void hint_break(jpeg_ctx_t *jc, const uint64_t h)
{
  if(jc->orphans_made)
  {
    if(split_at(jc, h) < 0)
      jc->no_memory = 1;
    return;
  }
  if(jc->hint_count == jc->hint_room)
  {
    const size_t room = jc->hint_room ? jc->hint_room * 2 : 256;
    uint64_t *v = realloc(jc->hints, room * sizeof(*v));
    if(v == NULL)
      return;
    jc->hints = v;
    jc->hint_room = room;
  }
  jc->hints[jc->hint_count++] = h;
}

static void drop_cache(jpeg_ctx_t *jc, orphan_t *o)
{
  jc->cache_used -= o->cached;
  free(o->cache);
  o->cache = NULL;
  o->cached = 0;
}

/* [start, end) is a photo's now: what was an orphan piece there isn't any more, and
   what follows it in the same run of coded data starts a piece of its own. */
static int claim(jpeg_ctx_t *jc, uint64_t start, uint64_t end)
{
  size_t i;
  const uint64_t block = jc->block;
  start -= mod_of((int64_t)start - (int64_t)jc->origin, block);
  end += (block - mod_of((int64_t)end - (int64_t)jc->origin, block)) % block;
  for(i = 0; i < jc->orphan_count; i++)
  {
    orphan_t *o = &jc->orphans[i];
    if(o->end <= start || o->start >= end || o->start >= o->end)
      continue;
    if(o->start < start)
    {
      /* keeps its start (and its cache); the tail beyond the claim is new */
      const uint64_t tail = o->end;
      o->end = start;
      if(o->cached > start - o->start)
        o->cached = (size_t)(start - o->start);
      if(tail > end && add_orphan(jc, i + 1, end, tail) < 0)
        return -1;
      continue;
    }
    drop_cache(jc, o);
    if(o->end > end)
    {
      o->start = end;
      jc->generation++;
    }
    else
      o->start = o->end;
  }
  return 0;
}

typedef struct
{
  rebuild_piece_t *pieces;
  unsigned int piece_count;
  unsigned int joins;
  int complete;
  unsigned int mcus;               /* of the picture, decoded */
  unsigned int total;
  unsigned int row;                /* MCUs in a row of it */
} result_t;

/* A photo's pieces from an earlier round are orphans again while it is followed anew,
   so it can take them again (its first piece only beyond what was its from the start). */
static int release(jpeg_ctx_t *jc, const photo_t *ph, const rebuild_piece_t *pieces, const unsigned int count)
{
  const uint64_t block = jc->block;
  unsigned int k;
  for(k = 0; k < count; k++)
  {
    uint64_t start = pieces[k].offset;
    uint64_t end = pieces[k].offset + pieces[k].length;
    if(k == 0)
      start = ph->claim_end;
    start -= mod_of((int64_t)start - (int64_t)jc->origin, block);
    end += (block - mod_of((int64_t)end - (int64_t)jc->origin, block)) % block;
    if(end > start && add_orphan(jc, jc->orphan_count, start, end) < 0)
      return -1;
  }
  return 0;
}

static int claim_all(jpeg_ctx_t *jc, const rebuild_piece_t *pieces, const unsigned int count)
{
  unsigned int k;
  for(k = 0; k < count; k++)
    if(pieces[k].length > 0 && claim(jc, pieces[k].offset, pieces[k].offset + pieces[k].length) < 0)
      return -1;
  return 0;
}

static int same_pieces(const result_t *a, const result_t *b)
{
  unsigned int k;
  if(a->piece_count != b->piece_count)
    return 0;
  for(k = 0; k < a->piece_count; k++)
    if(a->pieces[k].offset != b->pieces[k].offset || a->pieces[k].length != b->pieces[k].length)
      return 0;
  return 1;
}

/* Orphans: coded data no photo has taken. */
static int make_orphans(jpeg_ctx_t *jc)
{
  size_t i;
  size_t p = 0;
  /* claims end at the end of their last block */
  for(i = 0; i < jc->photo_count; i++)
  {
    uint64_t *e = &jc->photos[i].claim_end;
    *e += (jc->block - mod_of((int64_t)*e - (int64_t)jc->origin, jc->block)) % jc->block;
    if(i + 1 < jc->photo_count && *e > jc->photos[i + 1].header)
      *e = jc->photos[i + 1].header;
  }
  /* photos in header order; their claims don't overlap one another */
  for(i = 0; i < jc->data.count; i++)
  {
    uint64_t at = jc->data.v[i].start;
    const uint64_t end = jc->data.v[i].end;
    while(p < jc->photo_count && jc->photos[p].claim_end <= at)
      p++;
    while(at < end)
    {
      size_t q = p;
      uint64_t stop = end;
      /* the next claim that starts before end */
      while(q < jc->photo_count && jc->photos[q].header < end && jc->photos[q].claim_end <= at)
        q++;
      if(q < jc->photo_count && jc->photos[q].header < end)
      {
        if(jc->photos[q].header <= at)
        {
          at = jc->photos[q].claim_end;
          continue;
        }
        stop = jc->photos[q].header;
      }
      if(add_orphan(jc, jc->orphan_count, at, stop) < 0)
        return -1;
      at = stop;
    }
  }
  /* and where the photos' first walks saw pieces begin */
  for(i = 0; i < jc->hint_count; i++)
    if(split_at(jc, jc->hints[i]) < 0)
      return -1;
  jc->orphans_made = 1;
  return 0;
}

/* ======================================================================================
   Photos, start to end.
   ====================================================================================== */

static int stopping(const rebuild_out_t *out)
{
  return out != NULL && out->stop != NULL && out->stop(out->ctx);
}

/* 2. Each photo from its header, as far as its data runs on. */
static void follow_photo(jpeg_ctx_t *jc, photo_t *ph, rebuild_jpeg_stats_t *stats)
{
  walk_t w;
  uint64_t end = 0;
  uint64_t first_suspect = UINT64_MAX;
  int r;
  if(walk_start(&w, jc, ph->header) < 0)
  {
    ph->unsupported = 1;
    ph->claim_end = ph->header + jc->block;
    stats->unsupported++;
    walk_free(&w);
    return;
  }
  DBG("follow %llu\n", (unsigned long long)ph->header);
  r = walk_on(&w, 0, &end);
  first_suspect = w.first_suspect;
  if(r == WALK_DONE)
  {
    ph->claim_end = end;
    stats->whole++;
  }
  else
  {
    /* What came before the first sign of trouble is this photo's for now. */
    uint64_t to = w.error_at;
    unsigned int i;
    for(i = w.snap_count; i > 0; i--)
      if(w.snaps[i - 1].h <= w.error_at)
      {
        to = w.snaps[i - 1].h;
        break;
      }
    if(first_suspect < to)
      to = first_suspect;
    if(to < ph->header + jc->block)
      to = ph->header + jc->block;
    ph->claim_end = to;
    ph->broken = 1;
    stats->broken++;
  }
  walk_free(&w);
}


/* 4. A photo that broke off, followed again and joined where it breaks. 0 with what
   came of it, -1 when it couldn't be followed (memory). */
static int rebuild_photo(jpeg_ctx_t *jc, photo_t *ph, const rebuild_out_t *out, result_t *res)
{
  walk_t w;
  uint64_t end = 0;
  int r;
  memset(res, 0, sizeof(*res));
  if(walk_start(&w, jc, ph->header) < 0)
  {
    walk_free(&w);
    return -1;
  }
  for(;;)
  {
    if(stopping(out))
    {
      r = WALK_END;
      break;
    }
    r = walk_on(&w, 1, &end);
    DBG("photo %llu: walk %d error_at %llu snaps %u mcu %u/%u\n", (unsigned long long)ph->header, r,
        (unsigned long long)w.error_at, w.snap_count, w.d.s.mcu, w.h.mcus);
    if(r == WALK_DONE || r == WALK_FAIL)
      break;
    if(r == WALK_SUSPECT)
    {
      /* The boundary before the newest snapshot rows meet badly: is another piece
         better? There, or where the boundaries before it began to look off. */
      const unsigned int k = w.snap_count - 2;
      const unsigned int cur = w.pieces.count - 1;
      unsigned int tries[2];
      unsigned int n = 0;
      unsigned int i;
      int joined = 0;
      /* a boundary before the last join was decided by it */
      if(w.snaps[k].piece != cur)
        continue;
      if(w.snaps[k].ratio >= HARD_BREAK)
      {
        /* What follows is another photo's: the same as when the data goes wrong there.
           (It can even run on to that photo's end marker, when the two are alike.) */
        w.error_at = w.snaps[k].h;
        r = WALK_BAD;
      }
      else
      {
        for(i = 0; i < k; i++)
          if(w.snaps[i].piece == cur && w.snaps[i].h == w.snaps[k].run_from)
            tries[n++] = i;
        tries[n++] = k;
        for(i = 0; i < n && !joined; i++)
        {
          uint64_t b;
          if(find_next(&w, &w.snaps[tries[i]], 1, 0, &b) < 0)
          {
            r = WALK_FAIL;
            break;
          }
          if(b != UINT64_MAX && b != w.snaps[tries[i]].h)
          {
            if(join_at(&w, tries[i], b) < 0)
            {
              r = WALK_FAIL;
              break;
            }
            joined = 1;
          }
        }
        if(r == WALK_FAIL)
          break;
        if(!joined && w.carried_suspect == UINT64_MAX)
        {
          /* carried on; if the photo goes wrong later, it went wrong here */
          w.carried_suspect = w.snaps[tries[0]].h;
          w.carried_mcu = w.snaps[tries[0]].s.mcu;
        }
        continue;
      }
    }
    /* WALK_BAD or WALK_END (or a boundary that broke for certain): the break is at a
       boundary before the error. The newest first, then the most suspect. Past a
       boundary that broke for certain, the data was another photo's (one with the same
       tables and size decodes as well as its own): the break is there or before it. */
    {
      const unsigned int cur = w.pieces.count - 1;
      unsigned int order[BACK];
      unsigned int n = 0;
      unsigned int i;
      uint64_t newest = UINT64_MAX;
      int joined = 0;
      /* A boundary judged only as the walk stopped (the next one came first) counts as if
         the walk had stopped at it. */
      for(i = 0; i < w.snap_count; i++)
      {
        const snap_t *sn = &w.snaps[i];
        unsigned int j;
        unsigned int from = i;
        if(sn->piece != cur || sn->h > w.error_at || sn->ratio <= SUSPECT)
          continue;
        for(j = 0; j < i; j++)
          if(w.snaps[j].piece == cur && w.snaps[j].h == sn->run_from)
            from = j;
        if(w.carried_suspect == UINT64_MAX)
        {
          w.carried_suspect = w.snaps[from].h;
          w.carried_mcu = w.snaps[from].s.mcu;
        }
        if(sn->ratio >= HARD_BREAK && sn->h < w.carried_hard)
          w.carried_hard = sn->h;
      }
      for(i = w.snap_count; i > 0; i--)
        if(w.snaps[i - 1].piece == cur && w.snaps[i - 1].h <= w.error_at)
        {
          if(newest == UINT64_MAX)
            newest = w.snaps[i - 1].h;
          if(w.snaps[i - 1].h <= w.carried_hard)
            order[n++] = i - 1;
        }
      if(n > 2)
      {
        /* after the newest, by how suspect they are */
        unsigned int a, b2;
        for(a = 1; a < n; a++)
          for(b2 = a + 1; b2 < n; b2++)
            if(w.snaps[order[b2]].ratio > w.snaps[order[a]].ratio)
            {
              const unsigned int t = order[a];
              order[a] = order[b2];
              order[b2] = t;
            }
      }
      /* Pieces' starts at each, then inside the pieces (as far as the budget goes): where
         the rows met notably worse than usual, if anywhere, and at the newest. */
      for(i = 0; i < n + 2 && !joined; i++)
      {
        const int deep = i >= n;
        unsigned int k;
        const snap_t *sn;
        int contiguous;
        uint64_t b;
        if(!deep)
          k = order[i];
        else if(jc->deep_left == 0 || n == 0)
          break;
        else if(i == n)
        {
          if(n < 2 || w.snaps[order[1]].ratio <= JOIN_MAX)
            continue;
          k = order[1];
        }
        else
          k = order[0];
        sn = &w.snaps[k];
        /* Past an older boundary the data decoded a whole block without going wrong:
           carrying on there is a candidate too, as good as its rows met. Past the newest
           one (where it went wrong) or one that broke for certain, it isn't. */
        contiguous = sn->h < newest && sn->ratio < HARD_BREAK;
        if(find_next(&w, sn, contiguous, deep, &b) < 0)
        {
          r = WALK_FAIL;
          break;
        }
        if(b != UINT64_MAX && b != sn->h)
        {
          if(join_at(&w, k, b) < 0)
          {
            r = WALK_FAIL;
            break;
          }
          joined = 1;
        }
      }
      if(r == WALK_FAIL)
        break;
      if(joined)
        continue;
      /* No piece follows: the photo ends at the newest boundary before the error. */
      break;
    }
  }
  {
    rebuild_piece_t *last = &w.pieces.v[w.pieces.count - 1];
    if(r == WALK_DONE)
    {
      last->length = end - last->offset;
      res->complete = 1;
      res->mcus = w.h.mcus;
    }
    else
    {
      uint64_t to = 0;
      unsigned int mcus = 0;
      unsigned int i;
      for(i = w.snap_count; i > 0; i--)
        if(w.snaps[i - 1].piece == w.pieces.count - 1 && w.snaps[i - 1].h <= w.error_at && w.snaps[i - 1].h > last->offset)
        {
          to = w.snaps[i - 1].h;
          mcus = w.snaps[i - 1].s.mcu;
          break;
        }
      if(to == 0)
      {
        /* nothing judged in this piece: keep up to the last boundary passed */
        to = w.error_at - mod_of((int64_t)w.error_at - (int64_t)jc->origin, jc->block);
        if(to <= last->offset)
          to = last->offset;
        mcus = w.last_s.mcu;
      }
      if(w.carried_suspect > last->offset && w.carried_suspect < to)
      {
        to = w.carried_suspect;
        mcus = w.carried_mcu;
      }
      /* Nothing followed, and the piece went wrong: if its rows met less well than
         usual somewhere, it may have gone wrong there (on the disk, another photo with
         the same tables and size decodes as well as its own data). Only what came
         before is surely this photo's. */
      for(i = 0; i < w.snap_count; i++)
      {
        const snap_t *sn = &w.snaps[i];
        if(sn->piece == w.pieces.count - 1 && sn->h > last->offset && sn->h < to && sn->ratio > JOIN_MAX)
        {
          unsigned int j;
          unsigned int from = i;
          for(j = 0; j < i; j++)
            if(w.snaps[j].piece == sn->piece && w.snaps[j].h == sn->run_from && w.snaps[j].h > last->offset)
              from = j;
          to = w.snaps[from].h;
          mcus = w.snaps[from].s.mcu;
          break;
        }
      }
      last->length = to - last->offset;
      if(last->length == 0 && w.pieces.count > 1)
        w.pieces.count--;
      res->mcus = mcus;
    }
  }
  res->total = w.h.mcus;
  res->row = w.h.mcux;
  res->joins = w.joins;
  res->piece_count = w.pieces.count;
  res->pieces = w.pieces.v;
  w.pieces.v = NULL;
  walk_free(&w);
  return 0;
}

/* ======================================================================================
   The whole of it.
   ====================================================================================== */

static jpeg_ctx_t *jpeg_new(const reader_t *disk, const rebuild_range_t *ranges, const unsigned int range_count,
    const unsigned int block, const uint64_t origin)
{
  jpeg_ctx_t *jc = calloc(1, sizeof(*jc));
  if(jc == NULL)
    return NULL;
  jc->disk = *disk;
  jc->deep_left = DEEP_BUDGET;
  jc->ranges = ranges;
  jc->range_count = range_count;
  jc->block = block;
  jc->origin = origin;
  jc->blockbuf = malloc(block);
  if(jc->blockbuf == NULL)
  {
    free(jc);
    return NULL;
  }
  if(!idct_ready)
    idct_init();
  return jc;
}

static void jpeg_free(jpeg_ctx_t *jc)
{
  size_t i;
  for(i = 0; i < jc->orphan_count; i++)
    free(jc->orphans[i].cache);
  free(jc->orphans);
  free(jc->hints);
  free(jc->photos);
  free(jc->data.v);
  free(jc->blockbuf);
  free(jc);
}

static int jpeg_finish(jpeg_ctx_t *jc, const rebuild_out_t *out, rebuild_jpeg_stats_t *stats)
{
  result_t *results;
  unsigned int round;
  size_t i;
  size_t broken = 0;
  int result = 0;
  stats->headers = (unsigned int)jc->photo_count;
  results = calloc(jc->photo_count + 1, sizeof(*results));
  if(results == NULL)
    return -1;

  /* 2. Each photo from its header. */
  for(i = 0; i < jc->photo_count; i++)
  {
    if(stopping(out))
    {
      stats->stopped = 1;
      break;
    }
    follow_photo(jc, &jc->photos[i], stats);
    /* a photo's claim stops where the next photo starts */
    if(i > 0 && jc->photos[i - 1].claim_end > jc->photos[i].header)
      jc->photos[i - 1].claim_end = jc->photos[i].header;
    if(out != NULL && out->progress != NULL)
      out->progress(out->ctx, "photos", i + 1, jc->photo_count);
  }
  if(stats->stopped)
    goto done;

  /* 3. Orphans: coded data no photo reached. */
  if(make_orphans(jc) < 0)
  {
    result = -1;
    goto done;
  }
  stats->orphans = (unsigned int)jc->orphan_count;
  for(i = 0; i < jc->photo_count; i++)
    broken += jc->photos[i].broken;

#ifdef JPEG_DEBUG
  for(i = 0; i < jc->orphan_count; i++)
    DBG("orphan %llu-%llu\n", (unsigned long long)jc->orphans[i].start, (unsigned long long)jc->orphans[i].end);
  for(i = 0; i < jc->photo_count; i++)
    DBG("photo %llu claim to %llu broken %d\n", (unsigned long long)jc->photos[i].header, (unsigned long long)jc->photos[i].claim_end, jc->photos[i].broken);
  for(i = 0; i < jc->data.count; i++)
    DBG("data %llu-%llu\n", (unsigned long long)jc->data.v[i].start, (unsigned long long)jc->data.v[i].end);
#endif
  /* 4. Joining, in rounds: a piece another photo uncovers can be what an earlier photo
     needed. */
  for(round = 0; round < ROUNDS && !stats->stopped; round++)
  {
    size_t done_count = 0;
    int any = 0;
    for(i = 0; i < jc->photo_count; i++)
    {
      photo_t *ph = &jc->photos[i];
      result_t res;
      unsigned int generation;
      if(!ph->broken || (ph->done && (results[i].complete || ph->tried == jc->generation)))
        continue;
      if(stopping(out))
      {
        stats->stopped = 1;
        break;
      }
      generation = jc->generation;
      if(ph->done && release(jc, ph, results[i].pieces, results[i].piece_count) < 0)
      {
        result = -1;
        goto done;
      }
      if(rebuild_photo(jc, ph, out, &res) < 0)
      {
        result = -1;
        goto done;
      }
      /* a later round keeps the better of the two */
      if(ph->done && (same_pieces(&res, &results[i]) || (!res.complete && res.mcus <= results[i].mcus)))
      {
        free(res.pieces);
        if(claim_all(jc, results[i].pieces, results[i].piece_count) < 0)
        {
          result = -1;
          goto done;
        }
        /* nothing changed for the other photos */
        jc->generation = generation;
        ph->tried = generation;
        continue;
      }
      free(results[i].pieces);
      results[i] = res;
      ph->done = 1;
      any = 1;
      if(claim_all(jc, res.pieces, res.piece_count) < 0)
      {
        result = -1;
        goto done;
      }
      ph->tried = jc->generation;
      done_count++;
      if(out != NULL && out->progress != NULL)
        out->progress(out->ctx, "joining", done_count, broken);
    }
    if(!any)
      break;
  }

  /* 5. What came of each photo that broke off. */
  for(i = 0; i < jc->photo_count; i++)
  {
    const result_t *res = &results[i];
    rebuild_file_t file;
    uint64_t size = 0;
    unsigned int k;
    if(!jc->photos[i].done || res->piece_count == 0)
      continue;
    for(k = 0; k < res->piece_count; k++)
      size += res->pieces[k].length;
    /* less than a row of the picture isn't worth listing */
    if(!res->complete && res->mcus < res->row)
      continue;
    memset(&file, 0, sizeof(file));
    file.ext = "jpg";
    file.header = "own";
    file.pieces = res->pieces;
    file.piece_count = res->piece_count;
    file.size = size;
    file.likely = res->joins;
    file.picture = res->complete ? 1.0 : res->total > 0 ? (double)res->mcus / res->total : 0;
    file.first_offset = jc->photos[i].header;
    stats->joins += res->joins;
    if(res->complete)
      stats->files++;
    else
      stats->partial++;
    if(out != NULL && out->file != NULL)
      out->file(out->ctx, &file);
  }

done:
  for(i = 0; i < jc->photo_count; i++)
    free(results[i].pieces);
  free(results);
  return result;
}

int rebuild_files(rebuild_read_t read, void *source, uint64_t source_size,
    const rebuild_range_t *ranges, unsigned int range_count, unsigned int block, uint64_t origin,
    const unsigned int photo_block, const uint64_t photo_origin,
    const char *const *references, const unsigned int formats, const rebuild_out_t *out,
    rebuild_stats_t *stats, rebuild_jpeg_stats_t *jpeg_stats)
{
  const reader_t disk = { read, source, source_size };
  jpeg_ctx_t *jc = NULL;
  rebuild_watch_t watch;
  int result;
  memset(jpeg_stats, 0, sizeof(*jpeg_stats));
  if(block == 0)
    block = 512;
  if(formats & REBUILD_JPEG)
  {
    jc = photo_block > 0 ? jpeg_new(&disk, ranges, range_count, photo_block, photo_origin)
                         : jpeg_new(&disk, ranges, range_count, block, origin);
    if(jc == NULL)
      jpeg_stats->out_of_memory = 1;
  }
  watch.chunk = jpeg_chunk;
  watch.ctx = jc;
  result = rebuild_matroska_with(read, source, source_size, ranges, range_count, block, origin, references,
      (formats & REBUILD_MATROSKA) != 0, jc != NULL ? &watch : NULL, out, stats);
  if(jc != NULL)
  {
    if(jc->no_memory)
      jpeg_stats->out_of_memory = 1;
    else if(stats->stopped)
      jpeg_stats->stopped = 1;
    else if(jpeg_finish(jc, out, jpeg_stats) < 0)
      jpeg_stats->out_of_memory = 1;
    jpeg_free(jc);
  }
  return result;
}
