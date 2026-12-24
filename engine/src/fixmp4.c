/*
 * salvor-engine — Fix a video file, MP4 and MOV (docs/protocol.md, "fix_video"). A camera
 * or phone writes the frames into an mdat box as it records, and the index of where each
 * one lies (the moov box) only when it stops. A recording cut short by a crash, a flat
 * battery or a full card has the frames and no index, and nothing plays it. This rebuilds
 * the index the way untrunc does: a working video from the same camera or app, recorded
 * with the same settings, says what the tracks are and how their frames are stored; then
 * the mdat is walked frame by frame. H.264 and HEVC frames are runs of units with their
 * length before each, told apart by the units' headers and their slices' first fields
 * checked against the working video's parameter sets; AAC frames end where FAAD2 says a
 * frame ends; PCM sound runs up to the next video frame. The copy keeps the frames where
 * they are and gets a new moov. Its B-frames' order is worked out from each picture's
 * order count. A video whose own moov is whole but whose frames were cut off, or whose
 * moov came first, is walked the same way with its own moov.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifdef HAVE_CONFIG_H
#include <config.h>
#endif
#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "types.h"
#include "common.h"
#include "log.h"
#include "platform.h"
#include "fixvideo_int.h"
#ifdef SALVOR_HAVE_FAAD
#include <neaacdec.h>
#endif

#define FCC(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))
/* A moov read whole: larger ones aren't taken. */
#define MAX_MOOV (256u << 20)
#define MAX_TRACKS 16
/* Units in one video frame, at most. */
#define MAX_UNITS 600
/* Bytes of a unit read to check its header and its slice's first fields. */
#define HEAD_BYTES 48

enum { K_NONE = 0, K_AVC, K_HEVC, K_AAC, K_PCM };

/* What a track's frames are, from a moov, and the frames found for it. */
typedef struct
{
  uint64_t at;
  uint32_t size;
  uint32_t count;               /* PCM frames in it; 1 for others */
  uint32_t lsb;                 /* video: its first slice's picture order count, low bits */
  uint8_t flags;
} msample_t;

#define S_SYNC 1u               /* a key frame */
#define S_RESET 2u              /* its order count starts again (IDR, BLA) */
#define S_PREV 4u               /* order counts after it count from it */
#define S_GAP 8u                /* the first frame after a part passed over */

typedef struct
{
  uint32_t log2_max_poc_lsb;
  uint32_t log2_max_frame_num;
  uint32_t poc_type;
  uint32_t frame_mbs_only;
  uint32_t separate_planes;
  uint64_t mbs;                 /* macroblocks in a picture */
  int ok;
} avc_sps_t;

typedef struct
{
  uint32_t dependent;
  uint32_t output_flag;
  uint32_t extra_bits;
  int ok;
} hevc_pps_t;

typedef struct
{
  int kind;
  uint32_t handler;
  uint32_t format;
  uint32_t timescale;
  /* boxes copied into the new moov, pointing into the moov they came from */
  const unsigned char *tkhd, *mdhd, *hdlr, *mhd, *dhlr, *dinf, *stsd;
  size_t tkhd_len, mdhd_len, hdlr_len, mhd_len, dhlr_len, dinf_len, stsd_len;
  int64_t audio_skip;           /* the working video's edit list's start, for sound (AAC priming) */
  uint32_t delta;               /* the commonest sample duration */
  int varied;                   /* sample durations differ (a phone's variable frame rate) */
  uint32_t const_size;
  uint32_t min_size, max_size;
  uint64_t max_chunk;
  uint32_t spc[8];              /* samples per chunk, commonest first */
  unsigned int spc_n;
  uint64_t min_run;             /* PCM: the fewest bytes a run of sound between other frames has */
  uint64_t samples;
  uint64_t chunk_end;           /* where its last chunk ends */
  uint64_t duration;            /* its mdhd's */
  /* video */
  unsigned int nal_len;
  avc_sps_t avc;
  uint8_t pps_known[32];        /* bit per PPS id */
  uint32_t hevc_lsb_bits;
  uint32_t hevc_separate;
  hevc_pps_t hpps[64];
  uint32_t max_nal;
  /* sound */
  unsigned char asc[64];
  unsigned int asc_len;
  uint32_t bpf;                 /* PCM: bytes per frame */
#ifdef SALVOR_HAVE_FAAD
  NeAACDecHandle aac;
#endif
  int readable;                 /* frames of it can be found */
  /* found */
  msample_t *s;
  size_t n;
  size_t cap;
  uint64_t frames;              /* PCM frames found */
} mtrack_t;

typedef struct
{
  unsigned char *moov;          /* owned */
  size_t moov_len;
  const unsigned char *mvhd;
  size_t mvhd_len;
  uint32_t timescale;
  uint64_t duration;
  mtrack_t t[MAX_TRACKS];
  unsigned int count;
  uint64_t chunk_end;
} model_t;

/* ---- bytes ------------------------------------------------------------------------------ */

static uint32_t rd16(const unsigned char *p)
{
  return (uint32_t)p[0] << 8 | p[1];
}

static uint32_t rd32(const unsigned char *p)
{
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint64_t rd64(const unsigned char *p)
{
  return (uint64_t)rd32(p) << 32 | rd32(p + 4);
}

static void put32(unsigned char *p, const uint32_t v)
{
  p[0] = (unsigned char)(v >> 24);
  p[1] = (unsigned char)(v >> 16);
  p[2] = (unsigned char)(v >> 8);
  p[3] = (unsigned char)v;
}

static void put64(unsigned char *p, const uint64_t v)
{
  put32(p, (uint32_t)(v >> 32));
  put32(p + 4, (uint32_t)v);
}

/* A box in memory: its type, where its body starts and where it ends. */
typedef struct
{
  uint32_t type;
  size_t body;
  size_t end;
} mbox_t;

static int box_at(const unsigned char *p, const size_t end, const size_t at, mbox_t *b)
{
  uint64_t size;
  size_t head = 8;
  if(at + 8 > end)
    return -1;
  size = rd32(p + at);
  b->type = rd32(p + at + 4);
  if(size == 1)
  {
    if(at + 16 > end)
      return -1;
    size = rd64(p + at + 8);
    head = 16;
  }
  else if(size == 0)
    size = end - at;
  if(size < head || size > end - at)
    return -1;
  b->body = at + head;
  b->end = at + (size_t)size;
  return 0;
}

static int find_box(const unsigned char *p, size_t from, const size_t to, const uint32_t type, mbox_t *b)
{
  while(from < to)
  {
    if(box_at(p, to, from, b) < 0)
      return -1;
    if(b->type == type)
      return 0;
    from = b->end;
  }
  return -1;
}

/* ---- bits of H.264 and HEVC ------------------------------------------------------------ */

typedef struct
{
  unsigned char b[HEAD_BYTES * 8];
  size_t n;
  size_t bit;
  int bad;
} bits_t;

/* The unit's bytes from `from` on, without the 03 its encoder put after each 00 00. */
static void bits_load(bits_t *r, const unsigned char *p, const size_t len)
{
  size_t i;
  unsigned int zeros = 0;
  r->n = 0;
  r->bit = 0;
  r->bad = 0;
  for(i = 0; i < len && r->n < sizeof(r->b); i++)
  {
    if(zeros >= 2 && p[i] == 3)
    {
      zeros = 0;
      continue;
    }
    zeros = p[i] == 0 ? zeros + 1 : 0;
    r->b[r->n++] = p[i];
  }
}

static uint32_t bit1(bits_t *r)
{
  uint32_t v;
  if(r->bit >= r->n * 8)
  {
    r->bad = 1;
    return 0;
  }
  v = r->b[r->bit / 8] >> (7 - r->bit % 8) & 1;
  r->bit++;
  return v;
}

static uint32_t bitsn(bits_t *r, unsigned int n)
{
  uint32_t v = 0;
  while(n-- > 0)
    v = v << 1 | bit1(r);
  return v;
}

static void skip_bits(bits_t *r, const unsigned int n)
{
  r->bit += n;
  if(r->bit > r->n * 8)
    r->bad = 1;
}

static uint32_t ue(bits_t *r)
{
  unsigned int zeros = 0;
  while(bit1(r) == 0)
  {
    if(r->bad || ++zeros > 31)
    {
      r->bad = 1;
      return 0;
    }
  }
  return zeros == 0 ? 0 : ((1u << zeros) - 1 + bitsn(r, zeros));
}

static int32_t se(bits_t *r)
{
  const uint32_t v = ue(r);
  return (v & 1) ? (int32_t)((v + 1) / 2) : -(int32_t)(v / 2);
}

static int avc_high_profile(const uint32_t p)
{
  return p == 100 || p == 110 || p == 122 || p == 244 || p == 44 || p == 83 || p == 86 || p == 118 ||
    p == 128 || p == 138 || p == 139 || p == 134 || p == 135;
}

/* An H.264 SPS (its unit header included): what reading a slice's first fields needs. */
static void avc_sps(avc_sps_t *s, const unsigned char *p, const size_t len)
{
  bits_t *r = malloc(sizeof(bits_t));
  uint32_t profile;
  uint32_t chroma = 1;
  uint32_t w;
  uint32_t h;
  if(r == NULL || len < 4)
  {
    free(r);
    return;
  }
  bits_load(r, p + 1, len - 1);
  profile = bitsn(r, 8);
  skip_bits(r, 16);
  (void)ue(r);
  if(avc_high_profile(profile))
  {
    chroma = ue(r);
    if(chroma == 3)
      s->separate_planes = bit1(r);
    (void)ue(r);
    (void)ue(r);
    skip_bits(r, 1);
    if(bit1(r))
    {
      unsigned int i;
      for(i = 0; i < (chroma != 3 ? 8u : 12u) && !r->bad; i++)
        if(bit1(r))
        {
          const unsigned int size = i < 6 ? 16 : 64;
          int32_t last = 8, next = 8;
          unsigned int j;
          for(j = 0; j < size && !r->bad; j++)
          {
            if(next != 0)
              next = (last + se(r) + 256) % 256;
            last = next == 0 ? last : next;
          }
        }
    }
  }
  s->log2_max_frame_num = ue(r) + 4;
  s->poc_type = ue(r);
  if(s->poc_type == 0)
    s->log2_max_poc_lsb = ue(r) + 4;
  else if(s->poc_type == 1)
  {
    uint32_t n;
    uint32_t i;
    skip_bits(r, 1);
    (void)se(r);
    (void)se(r);
    n = ue(r);
    for(i = 0; i < n && i < 256 && !r->bad; i++)
      (void)se(r);
  }
  (void)ue(r);
  skip_bits(r, 1);
  w = ue(r) + 1;
  h = ue(r) + 1;
  s->frame_mbs_only = bit1(r);
  s->mbs = (uint64_t)w * h * (s->frame_mbs_only ? 1 : 2);
  s->ok = !r->bad && s->log2_max_frame_num <= 16 && s->log2_max_poc_lsb <= 16 && s->poc_type <= 2;
  free(r);
}

static int avc_pps_id(const unsigned char *p, const size_t len, uint32_t *id)
{
  bits_t *r = malloc(sizeof(bits_t));
  int ok;
  if(r == NULL || len < 2)
  {
    free(r);
    return -1;
  }
  bits_load(r, p + 1, len - 1);
  *id = ue(r);
  ok = !r->bad && *id < 256;
  free(r);
  return ok ? 0 : -1;
}

/* An HEVC SPS: the bits of a picture's order count, and whether its colours are coded
   apart. */
static void hevc_sps(mtrack_t *t, const unsigned char *p, const size_t len)
{
  bits_t *r = malloc(sizeof(bits_t));
  uint32_t sub;
  uint32_t i;
  int prof[8], lev[8];
  if(r == NULL || len < 4)
  {
    free(r);
    return;
  }
  bits_load(r, p + 2, len - 2);
  skip_bits(r, 4);
  sub = bitsn(r, 3);
  skip_bits(r, 1);
  skip_bits(r, 8 + 32 + 4 + 44 + 8);
  for(i = 0; i < sub; i++)
  {
    prof[i] = (int)bit1(r);
    lev[i] = (int)bit1(r);
  }
  if(sub > 0)
    for(i = sub; i < 8; i++)
      skip_bits(r, 2);
  for(i = 0; i < sub; i++)
  {
    if(prof[i])
      skip_bits(r, 88);
    if(lev[i])
      skip_bits(r, 8);
  }
  (void)ue(r);
  if(ue(r) == 3)
    t->hevc_separate = bit1(r);
  (void)ue(r);
  (void)ue(r);
  if(bit1(r))
  {
    (void)ue(r);
    (void)ue(r);
    (void)ue(r);
    (void)ue(r);
  }
  (void)ue(r);
  (void)ue(r);
  i = ue(r) + 4;
  if(!r->bad && i <= 16)
    t->hevc_lsb_bits = i;
  free(r);
}

static void hevc_pps(mtrack_t *t, const unsigned char *p, const size_t len)
{
  bits_t *r = malloc(sizeof(bits_t));
  uint32_t id;
  hevc_pps_t pp;
  if(r == NULL || len < 3)
  {
    free(r);
    return;
  }
  bits_load(r, p + 2, len - 2);
  id = ue(r);
  (void)ue(r);
  pp.dependent = bit1(r);
  pp.output_flag = bit1(r);
  pp.extra_bits = bitsn(r, 3);
  pp.ok = 1;
  if(!r->bad && id < 64)
  {
    t->hpps[id] = pp;
    t->pps_known[id / 8] |= (uint8_t)(1u << (id % 8));
  }
  free(r);
}

/* ---- a moov ------------------------------------------------------------------------------ */

static void fourcc_text(const uint32_t f, char out[5])
{
  unsigned int i;
  for(i = 0; i < 4; i++)
  {
    const int c = (int)(f >> (24 - 8 * i) & 0xFF);
    out[i] = isprint(c) ? (char)c : '?';
  }
  out[4] = '\0';
}

static int is_pcm(const uint32_t f)
{
  return f == FCC('s','o','w','t') || f == FCC('t','w','o','s') || f == FCC('l','p','c','m') ||
    f == FCC('r','a','w',' ') || f == FCC('i','n','2','4') || f == FCC('i','n','3','2') ||
    f == FCC('f','l','3','2') || f == FCC('f','l','6','4') || f == FCC('N','O','N','E') ||
    f == FCC('i','p','c','m') || f == FCC('f','p','c','m') || f == FCC('u','l','a','w') ||
    f == FCC('a','l','a','w');
}

/* An esds's descriptor: its tag, and where its body is. */
static int descriptor(const unsigned char *p, const size_t end, size_t *at, unsigned int *tag, size_t *len)
{
  unsigned int i;
  size_t n = 0;
  if(*at >= end)
    return -1;
  *tag = p[(*at)++];
  for(i = 0; i < 4; i++)
  {
    unsigned char c;
    if(*at >= end)
      return -1;
    c = p[(*at)++];
    n = n << 7 | (c & 0x7F);
    if(!(c & 0x80))
      break;
  }
  if(n > end - *at)
    return -1;
  *len = n;
  return 0;
}

/* The AAC configuration in an esds box's body. */
static void esds_config(mtrack_t *t, const unsigned char *p, size_t at, const size_t end)
{
  unsigned int tag;
  size_t len;
  at += 4;
  if(descriptor(p, end, &at, &tag, &len) < 0 || tag != 3 || len < 3)
    return;
  {
    const unsigned int flags = p[at + 2];
    at += 3;
    if(flags & 0x80)
      at += 2;
    if(flags & 0x40)
    {
      if(at >= end)
        return;
      at += 1 + p[at];
    }
    if(flags & 0x20)
      at += 2;
  }
  if(descriptor(p, end, &at, &tag, &len) < 0 || tag != 4 || len < 13)
    return;
  {
    const unsigned int object = p[at];
    if(object != 0x40 && object != 0x66 && object != 0x67 && object != 0x68)
      return;
  }
  at += 13;
  if(descriptor(p, end, &at, &tag, &len) < 0 || tag != 5 || len == 0 || len > sizeof(t->asc))
    return;
  memcpy(t->asc, p + at, len);
  t->asc_len = (unsigned int)len;
  t->kind = K_AAC;
}

/* The first sample description: what the frames are. */
static void sample_entry(mtrack_t *t, const unsigned char *p, const mbox_t *stsd)
{
  mbox_t e;
  mbox_t c;
  if(stsd->body + 8 > stsd->end || box_at(p, stsd->end, stsd->body + 8, &e) < 0)
    return;
  t->format = e.type;
  if(t->handler == FCC('v','i','d','e'))
  {
    const size_t kids = e.body + 78;
    if(kids > e.end)
      return;
    if((e.type == FCC('a','v','c','1') || e.type == FCC('a','v','c','3')) &&
        find_box(p, kids, e.end, FCC('a','v','c','C'), &c) == 0 && c.end - c.body >= 7)
    {
      const unsigned char *a = p + c.body;
      size_t at = 6;
      const size_t n = c.end - c.body;
      unsigned int count = a[5] & 31;
      unsigned int i;
      t->nal_len = (a[4] & 3) + 1u;
      for(i = 0; i < count && at + 2 <= n; i++)
      {
        const size_t len = rd16(a + at);
        if(at + 2 + len > n)
          return;
        if(i == 0)
          avc_sps(&t->avc, a + at + 2, len);
        at += 2 + len;
      }
      if(at >= n)
        return;
      count = a[at++];
      for(i = 0; i < count && at + 2 <= n; i++)
      {
        const size_t len = rd16(a + at);
        uint32_t id;
        if(at + 2 + len > n)
          return;
        if(avc_pps_id(a + at + 2, len, &id) == 0)
          t->pps_known[id / 8] |= (uint8_t)(1u << (id % 8));
        at += 2 + len;
      }
      if(t->avc.ok && t->nal_len >= 1 && t->nal_len != 3)
        t->kind = K_AVC;
    }
    else if((e.type == FCC('h','v','c','1') || e.type == FCC('h','e','v','1')) &&
        find_box(p, kids, e.end, FCC('h','v','c','C'), &c) == 0 && c.end - c.body >= 23)
    {
      const unsigned char *a = p + c.body;
      const size_t n = c.end - c.body;
      size_t at = 23;
      const unsigned int arrays = a[22];
      unsigned int i;
      t->nal_len = (a[21] & 3) + 1u;
      for(i = 0; i < arrays && at + 3 <= n; i++)
      {
        const unsigned int type = a[at] & 63;
        const unsigned int count = rd16(a + at + 1);
        unsigned int j;
        at += 3;
        for(j = 0; j < count && at + 2 <= n; j++)
        {
          const size_t len = rd16(a + at);
          if(at + 2 + len > n)
            return;
          if(type == 33)
            hevc_sps(t, a + at + 2, len);
          else if(type == 34)
            hevc_pps(t, a + at + 2, len);
          at += 2 + len;
        }
      }
      if(t->hevc_lsb_bits > 0 && t->nal_len >= 1 && t->nal_len != 3)
        t->kind = K_HEVC;
    }
  }
  else if(t->handler == FCC('s','o','u','n'))
  {
    size_t kids;
    unsigned int version;
    if(e.body + 28 > e.end)
      return;
    version = rd16(p + e.body + 8);
    kids = e.body + 28 + (version == 1 ? 16 : version == 2 ? 36 : 0);
    if(kids > e.end)
      return;
    if(e.type == FCC('m','p','4','a'))
    {
      if(find_box(p, kids, e.end, FCC('e','s','d','s'), &c) == 0)
        esds_config(t, p, c.body, c.end);
      else if(find_box(p, kids, e.end, FCC('w','a','v','e'), &c) == 0)
      {
        mbox_t d;
        if(find_box(p, c.body, c.end, FCC('e','s','d','s'), &d) == 0)
          esds_config(t, p, d.body, d.end);
      }
    }
    else if(is_pcm(e.type))
    {
      const uint32_t channels = rd16(p + e.body + 16);
      const uint32_t bits = rd16(p + e.body + 18);
      if(version == 1)
        t->bpf = rd32(p + e.body + 28 + 8);
      else if(version == 2)
      {
        const uint32_t bytes = rd32(p + e.body + 28 + 28);
        const uint32_t frames = rd32(p + e.body + 28 + 32);
        t->bpf = frames > 0 ? bytes / frames : 0;
      }
      else
        t->bpf = channels * ((bits + 7) / 8);
      if(e.type == FCC('u','l','a','w') || e.type == FCC('a','l','a','w'))
        t->bpf = channels;
      if(t->bpf > 0 && t->bpf <= 64)
        t->kind = K_PCM;
    }
  }
}

static int by_count_desc(const void *a, const void *b)
{
  const uint64_t *x = (const uint64_t *)a;
  const uint64_t *y = (const uint64_t *)b;
  return x[1] < y[1] ? 1 : (x[1] > y[1] ? -1 : 0);
}

/* What the sample tables say: durations, sizes, chunks. */
static int sample_tables(mtrack_t *t, const unsigned char *p, const mbox_t *stbl)
{
  mbox_t stts, stsz, stsc, stco;
  int big = 0;
  uint32_t n, i;
  uint32_t chunks;
  uint64_t counts[8][2];
  unsigned int ncounts = 0;
  uint64_t sample = 0;
  if(find_box(p, stbl->body, stbl->end, FCC('s','t','t','s'), &stts) < 0 ||
      find_box(p, stbl->body, stbl->end, FCC('s','t','s','c'), &stsc) < 0)
    return -1;
  if(find_box(p, stbl->body, stbl->end, FCC('s','t','s','z'), &stsz) < 0)
    return -1;
  if(find_box(p, stbl->body, stbl->end, FCC('s','t','c','o'), &stco) < 0)
  {
    if(find_box(p, stbl->body, stbl->end, FCC('c','o','6','4'), &stco) < 0)
      return -1;
    big = 1;
  }
  /* durations: the commonest */
  if(stts.end - stts.body < 8)
    return -1;
  n = rd32(p + stts.body + 4);
  if((uint64_t)n * 8 > stts.end - stts.body - 8)
    return -1;
  {
    uint64_t best = 0;
    uint64_t total = 0;
    for(i = 0; i < n; i++)
    {
      const uint32_t c = rd32(p + stts.body + 8 + i * 8);
      const uint32_t d = rd32(p + stts.body + 12 + i * 8);
      total += c;
      if(c > best && d > 0)
      {
        best = c;
        t->delta = d;
      }
    }
    for(i = 0; i < n; i++)
    {
      const uint32_t c = rd32(p + stts.body + 8 + i * 8);
      if(rd32(p + stts.body + 12 + i * 8) != t->delta && c * 20 > total && c > 1)
        t->varied = 1;
    }
  }
  /* sizes */
  if(stsz.end - stsz.body < 12)
    return -1;
  t->const_size = rd32(p + stsz.body + 4);
  t->samples = rd32(p + stsz.body + 8);
  if(t->const_size == 0 && t->samples * 4 > stsz.end - stsz.body - 12)
    return -1;
  t->min_size = UINT32_MAX;
  for(i = 0; i < t->samples; i++)
  {
    const uint32_t s = t->const_size != 0 ? t->const_size : rd32(p + stsz.body + 12 + i * 4);
    if(s < t->min_size)
      t->min_size = s;
    if(s > t->max_size)
      t->max_size = s;
    if(t->const_size != 0)
      break;
  }
  if(t->samples == 0)
    t->min_size = 0;
  /* chunks */
  if(stco.end - stco.body < 8 || stsc.end - stsc.body < 8)
    return -1;
  chunks = rd32(p + stco.body + 4);
  if((uint64_t)chunks * (big ? 8 : 4) > stco.end - stco.body - 8)
    return -1;
  n = rd32(p + stsc.body + 4);
  if((uint64_t)n * 12 > stsc.end - stsc.body - 8)
    return -1;
  for(i = 0; i < n; i++)
  {
    const uint32_t first = rd32(p + stsc.body + 8 + i * 12);
    const uint32_t per = rd32(p + stsc.body + 12 + i * 12);
    const uint32_t next = i + 1 < n ? rd32(p + stsc.body + 8 + (i + 1) * 12) : chunks + 1;
    uint32_t c;
    unsigned int k;
    if(first == 0 || next < first || per == 0)
      return -1;
    for(k = 0; k < ncounts && counts[k][0] != per; k++)
      ;
    if(k < ncounts)
      counts[k][1] += next - first;
    else if(ncounts < 8)
    {
      counts[ncounts][0] = per;
      counts[ncounts][1] = next - first;
      ncounts++;
    }
    for(c = first; c < next && c <= chunks; c++)
    {
      const uint64_t off = big ? rd64(p + stco.body + 8 + (uint64_t)(c - 1) * 8)
                               : rd32(p + stco.body + 8 + (uint64_t)(c - 1) * 4);
      uint64_t bytes = 0;
      uint32_t k2;
      for(k2 = 0; k2 < per && sample < t->samples; k2++, sample++)
        bytes += t->const_size != 0 ? t->const_size : rd32(p + stsz.body + 12 + sample * 4);
      if(t->kind == K_PCM && t->const_size != 0 && t->bpf > 0 && t->const_size != t->bpf)
        bytes = (uint64_t)per * t->bpf;
      if(bytes > t->max_chunk)
        t->max_chunk = bytes;
      if(off + bytes > t->chunk_end)
        t->chunk_end = off + bytes;
    }
  }
  qsort(counts, ncounts, sizeof(counts[0]), by_count_desc);
  for(i = 0; i < ncounts; i++)
    t->spc[i] = (uint32_t)counts[i][0];
  t->spc_n = ncounts;
  /* Sound comes in chunks about this long, the last one apart: a run of sound much
     shorter is something else's (a timecode, a track of data) */
  {
    uint64_t least = 0;
    int repeated = 0;
    for(i = 0; i < ncounts; i++)
      if(counts[i][1] >= 2 && (!repeated || counts[i][0] < least))
      {
        least = counts[i][0];
        repeated = 1;
      }
    for(i = 0; i < ncounts && !repeated; i++)
      if(least == 0 || counts[i][0] < least)
        least = counts[i][0];
    t->min_run = least * t->bpf / 2;
  }
  return 0;
}

static void parse_trak(mtrack_t *t, const unsigned char *p, const mbox_t *trak)
{
  mbox_t b, mdia, minf, stbl, edts;
  if(find_box(p, trak->body, trak->end, FCC('t','k','h','d'), &b) < 0)
    return;
  t->tkhd = p + b.body - 8;
  t->tkhd_len = b.end - b.body + 8;
  if(b.body - 8 + t->tkhd_len != b.end)
    return;
  if(find_box(p, trak->body, trak->end, FCC('e','d','t','s'), &edts) == 0 &&
      find_box(p, edts.body, edts.end, FCC('e','l','s','t'), &b) == 0 && b.end - b.body >= 8)
  {
    const unsigned int version = p[b.body];
    const uint32_t entries = rd32(p + b.body + 4);
    if(entries == 1 && b.end - b.body >= (version == 1 ? 28u : 20u))
      t->audio_skip = version == 1 ? (int64_t)rd64(p + b.body + 16) : (int32_t)rd32(p + b.body + 12);
  }
  if(find_box(p, trak->body, trak->end, FCC('m','d','i','a'), &mdia) < 0)
    return;
  if(find_box(p, mdia.body, mdia.end, FCC('m','d','h','d'), &b) < 0 || b.end - b.body < 24)
    return;
  t->mdhd = p + b.body - 8;
  t->mdhd_len = b.end - b.body + 8;
  if(p[b.body] == 1)
  {
    if(b.end - b.body < 36)
      return;
    t->timescale = rd32(p + b.body + 20);
    t->duration = rd64(p + b.body + 24);
  }
  else
  {
    t->timescale = rd32(p + b.body + 12);
    t->duration = rd32(p + b.body + 16);
  }
  if(find_box(p, mdia.body, mdia.end, FCC('h','d','l','r'), &b) < 0 || b.end - b.body < 12)
    return;
  t->hdlr = p + b.body - 8;
  t->hdlr_len = b.end - b.body + 8;
  t->handler = rd32(p + b.body + 8);
  if(find_box(p, mdia.body, mdia.end, FCC('m','i','n','f'), &minf) < 0)
    return;
  {
    size_t at = minf.body;
    while(at < minf.end && box_at(p, minf.end, at, &b) == 0)
    {
      if(b.type == FCC('v','m','h','d') || b.type == FCC('s','m','h','d') || b.type == FCC('g','m','h','d') ||
          b.type == FCC('n','m','h','d') || b.type == FCC('s','t','h','d') || b.type == FCC('h','m','h','d'))
      {
        t->mhd = p + at;
        t->mhd_len = b.end - at;
      }
      else if(b.type == FCC('h','d','l','r'))
      {
        /* QuickTime's data handler */
        t->dhlr = p + at;
        t->dhlr_len = b.end - at;
      }
      else if(b.type == FCC('d','i','n','f'))
      {
        t->dinf = p + at;
        t->dinf_len = b.end - at;
      }
      at = b.end;
    }
  }
  if(find_box(p, minf.body, minf.end, FCC('s','t','b','l'), &stbl) < 0 ||
      find_box(p, stbl.body, stbl.end, FCC('s','t','s','d'), &b) < 0)
    return;
  t->stsd = p + b.body - 8;
  t->stsd_len = b.end - b.body + 8;
  if(t->timescale == 0 || t->mhd == NULL)
    return;
  sample_entry(t, p, &b);
  if(sample_tables(t, p, &stbl) < 0)
  {
    t->kind = K_NONE;
    t->handler = 0;
    return;
  }
  /* A unit is at most a frame, and a frame at most twice the largest the working video
     has, with room for a still scene's key frame. */
  t->max_nal = t->max_size > (UINT32_MAX - (4u << 20)) / 2 ? UINT32_MAX : t->max_size * 2 + (4u << 20);
}

/* A moov's tracks: 0 when it has at least one track of frames this can find, -2 when
   it's whole but has none, -1 when it can't be read. */
static int parse_moov(model_t *m, unsigned char *moov, const size_t len)
{
  mbox_t b;
  size_t at;
  unsigned int i;
  int usable = 0;
  memset(m, 0, sizeof(*m));
  m->moov = moov;
  m->moov_len = len;
  if(find_box(moov, 8, len, FCC('m','v','h','d'), &b) < 0 || b.end - b.body < 20)
    return -1;
  m->mvhd = moov + b.body - 8;
  m->mvhd_len = b.end - b.body + 8;
  if(moov[b.body] == 1)
  {
    if(b.end - b.body < 32)
      return -1;
    m->timescale = rd32(moov + b.body + 20);
    m->duration = rd64(moov + b.body + 24);
  }
  else
  {
    m->timescale = rd32(moov + b.body + 12);
    m->duration = rd32(moov + b.body + 16);
  }
  if(m->timescale == 0)
    return -1;
  at = 8;
  while(at < len && m->count < MAX_TRACKS && box_at(moov, len, at, &b) == 0)
  {
    if(b.type == FCC('t','r','a','k'))
    {
      mtrack_t *t = &m->t[m->count++];
      parse_trak(t, moov, &b);
      if(t->chunk_end > m->chunk_end)
        m->chunk_end = t->chunk_end;
    }
    at = b.end;
  }
  for(i = 0; i < m->count; i++)
    if(m->t[i].kind != K_NONE)
      usable = 1;
  return usable ? 0 : (m->count > 0 ? -2 : -1);
}

/* The kinds of video and sound a moov has, as their four-letter codes ("mp4v, samr"). */
static void kinds_text(const model_t *m, char *out, const size_t size)
{
  unsigned int i, j;
  size_t used = 0;
  out[0] = '\0';
  for(i = 0; i < m->count; i++)
  {
    char word[5];
    int seen = 0;
    if(m->t[i].handler != FCC('v','i','d','e') && m->t[i].handler != FCC('s','o','u','n'))
      continue;
    for(j = 0; j < i; j++)
      if(m->t[j].format == m->t[i].format)
        seen = 1;
    if(seen)
      continue;
    fourcc_text(m->t[i].format, word);
    used += (size_t)snprintf(out + used, used < size ? size - used : 0, "%s%s", used > 0 ? ", " : "", word);
    if(used >= size)
      break;
  }
  if(out[0] == '\0')
    snprintf(out, size, "no video or sound");
}

static void model_free(model_t *m)
{
  unsigned int i;
  for(i = 0; i < m->count; i++)
  {
    free(m->t[i].s);
#ifdef SALVOR_HAVE_FAAD
    if(m->t[i].aac != NULL)
      NeAACDecClose(m->t[i].aac);
#endif
  }
  free(m->moov);
  memset(m, 0, sizeof(*m));
}

/* ---- a file's boxes ---------------------------------------------------------------------- */

typedef struct
{
  uint64_t ftyp_at, ftyp_len;   /* ftyp_len 0: none */
  uint32_t brand;
  uint64_t moov_at, moov_len;   /* moov_len 0: none, or not whole */
  uint64_t mdat_at;             /* its header */
  uint64_t data;                /* its body */
  uint64_t data_end;            /* its end, or the file's when it says more */
  int has_mdat;
  int moof;                     /* stored in fragments */
} layout_t;

static void layout(src_t *in, layout_t *l)
{
  uint64_t at = 0;
  memset(l, 0, sizeof(*l));
  while(at + 8 <= in->size)
  {
    size_t got;
    const unsigned char *p = fv_peek(in, at, &got);
    uint64_t size;
    uint32_t type;
    unsigned int head = 8;
    unsigned int i;
    if(p == NULL || got < 16)
    {
      if(p == NULL || got < 8)
        break;
    }
    size = rd32(p);
    type = rd32(p + 4);
    for(i = 4; i < 8; i++)
      if(!isprint(p[i]))
        return;
    if(size == 1)
    {
      if(got < 16)
        break;
      size = rd64(p + 8);
      head = 16;
    }
    else if(size == 0)
      size = in->size - at;
    if(size < head)
      break;
    if(type == FCC('f','t','y','p') && l->ftyp_len == 0 && size <= 4096 && at + size <= in->size && got >= 12)
    {
      l->ftyp_at = at;
      l->ftyp_len = size;
      l->brand = rd32(p + 8);
    }
    else if(type == FCC('m','o','o','v') && at + size <= in->size)
    {
      l->moov_at = at;
      l->moov_len = size;
    }
    else if(type == FCC('m','o','o','f'))
      l->moof = 1;
    else if(type == FCC('m','d','a','t') && !l->has_mdat)
    {
      l->has_mdat = 1;
      l->mdat_at = at;
      l->data = at + head;
      l->data_end = at + size <= in->size ? at + size : in->size;
    }
    if(size > in->size - at)
      break;
    at += size;
  }
}

static unsigned char *read_whole(src_t *in, const uint64_t at, const uint64_t len)
{
  unsigned char *out;
  uint64_t done = 0;
  if(len > MAX_MOOV || (out = malloc((size_t)len)) == NULL)
    return NULL;
  while(done < len)
  {
    size_t got;
    const unsigned char *p = fv_peek(in, at + done, &got);
    size_t n;
    if(p == NULL)
    {
      free(out);
      return NULL;
    }
    n = got < len - done ? got : (size_t)(len - done);
    memcpy(out + done, p, n);
    done += n;
  }
  return out;
}

/* ---- finding frames ---------------------------------------------------------------------- */

typedef struct
{
  uint32_t len;                 /* the unit's, without its length */
  unsigned int type;
  int vcl;
  int starts;                   /* can begin a frame */
  int first;                    /* a slice that is its picture's first */
  int sync;
  int reset;
  int prev;
  uint32_t lsb;
} nal_t;

/* The unit at `at`: 1 when it looks like one and fits before `limit`, 2 when it looks
   like one but runs past `limit`, 0 when it doesn't. */
static int read_nal(mtrack_t *t, src_t *in, const uint64_t at, const uint64_t limit, nal_t *u)
{
  unsigned char head[HEAD_BYTES + 8];
  size_t got;
  const unsigned char *p;
  uint64_t len = 0;
  unsigned int i;
  size_t have;
  bits_t r;
  memset(u, 0, sizeof(*u));
  if(at + t->nal_len + 2 > limit)
    return 0;
  p = fv_peek(in, at, &got);
  if(p == NULL || got < t->nal_len + 2)
    return 0;
  for(i = 0; i < t->nal_len; i++)
    len = len << 8 | p[i];
  if(len < 2 || len > t->max_nal)
    return 0;
  have = got - t->nal_len < sizeof(head) ? got - t->nal_len : sizeof(head);
  if(have > len)
    have = (size_t)len;
  memcpy(head, p + t->nal_len, have);
  u->len = (uint32_t)len;
  if(t->kind == K_AVC)
  {
    const unsigned int h = head[0];
    const unsigned int nri = h >> 5 & 3;
    if(h & 0x80)
      return 0;
    u->type = h & 31;
    switch(u->type)
    {
      case 1:
      case 5:
      {
        uint32_t first_mb, slice_type, pps;
        if(u->type == 5 && nri == 0)
          return 0;
        bits_load(&r, head + 1, have - 1);
        first_mb = ue(&r);
        slice_type = ue(&r);
        pps = ue(&r);
        if(r.bad || slice_type > 9 || pps > 255 || !(t->pps_known[pps / 8] >> (pps % 8) & 1))
          return 0;
        if(t->avc.mbs > 0 && first_mb >= t->avc.mbs)
          return 0;
        if(u->type == 5 && slice_type % 5 != 2 && slice_type % 5 != 4)
          return 0;
        u->vcl = 1;
        u->first = first_mb == 0;
        u->starts = u->first;
        u->sync = u->type == 5;
        u->reset = u->type == 5;
        u->prev = nri != 0;
        if(u->first && t->avc.poc_type == 0)
        {
          if(t->avc.separate_planes)
            skip_bits(&r, 2);
          skip_bits(&r, t->avc.log2_max_frame_num);
          if(!t->avc.frame_mbs_only && bit1(&r))
            skip_bits(&r, 1);
          if(u->type == 5)
            (void)ue(&r);
          u->lsb = bitsn(&r, t->avc.log2_max_poc_lsb);
          if(r.bad)
            return 0;
        }
        break;
      }
      case 6:
        if(nri != 0 || len > 65536)
          return 0;
        u->starts = 1;
        break;
      case 7:
      case 8:
        if(nri == 0 || len > 4096)
          return 0;
        u->starts = 1;
        break;
      case 9:
        if(nri != 0 || len > 3)
          return 0;
        u->starts = 1;
        break;
      case 10:
      case 11:
        if(nri != 0 || len > 2)
          return 0;
        break;
      case 12:
        if(nri != 0)
          return 0;
        break;
      default:
        return 0;
    }
  }
  else
  {
    const unsigned int type = head[0] >> 1;
    const unsigned int tid = head[1] & 7;
    if((head[0] & 0x80) || ((head[0] & 1) << 5 | head[1] >> 3) != 0 || tid == 0)
      return 0;
    u->type = type;
    if(type <= 9 || (type >= 16 && type <= 21))
    {
      uint32_t pps;
      bits_load(&r, head + 2, have - 2);
      u->first = (int)bit1(&r);
      if(type >= 16)
        skip_bits(&r, 1);
      pps = ue(&r);
      if(r.bad || pps > 63 || !(t->pps_known[pps / 8] >> (pps % 8) & 1))
        return 0;
      u->vcl = 1;
      u->starts = u->first;
      u->sync = type >= 16 && type <= 21;
      u->reset = type >= 16 && type <= 20;
      /* later pictures count from it: temporal layer 0, not a leading or sub-layer
         non-reference picture */
      u->prev = tid == 1 && !(type >= 6 && type <= 9) && !(type <= 14 && type % 2 == 0);
      if(u->first)
      {
        const hevc_pps_t *pp = &t->hpps[pps];
        uint32_t slice_type;
        skip_bits(&r, pp->extra_bits);
        slice_type = ue(&r);
        if(slice_type > 2)
          return 0;
        if(pp->output_flag)
          skip_bits(&r, 1);
        if(t->hevc_separate)
          skip_bits(&r, 2);
        if(type != 19 && type != 20)
          u->lsb = bitsn(&r, t->hevc_lsb_bits);
        if(r.bad)
          return 0;
      }
    }
    else if(type >= 32 && type <= 34)
    {
      if(len > 4096)
        return 0;
      u->starts = 1;
    }
    else if(type == 35)
    {
      if(len > 3)
        return 0;
      u->starts = 1;
    }
    else if(type == 39)
    {
      if(len > 65536)
        return 0;
      u->starts = 1;
    }
    else if(type == 36 || type == 37 || type == 38 || type == 40)
      ;
    else
      return 0;
  }
  if(at + t->nal_len + len > limit)
    return 2;
  return 1;
}

enum { F_NONE = 0, F_FOUND, F_CUT };

/* A video frame at `at`: its units, from one that can begin a frame to the one before
   the next frame's first, or to where units stop. F_CUT when it runs past `limit`. */
static int video_frame(mtrack_t *t, src_t *in, const uint64_t at, const uint64_t limit, msample_t *s)
{
  uint64_t pos = at;
  nal_t u;
  int r;
  int have_vcl = 0;
  unsigned int units = 0;
  memset(s, 0, sizeof(*s));
  r = read_nal(t, in, pos, limit, &u);
  if(r == 0 || !u.starts)
    return F_NONE;
  if(r == 2)
    return F_CUT;
  for(;;)
  {
    if(u.vcl)
    {
      if(!have_vcl)
      {
        s->lsb = u.lsb;
        s->flags = (uint8_t)((u.sync ? S_SYNC : 0) | (u.reset ? S_RESET : 0) | (u.prev ? S_PREV : 0));
      }
      have_vcl = 1;
    }
    pos += t->nal_len + u.len;
    if(++units > MAX_UNITS)
      return F_NONE;
    if(pos >= limit)
      break;
    r = read_nal(t, in, pos, limit, &u);
    if(r == 0)
      break;
    if(have_vcl && (u.starts || (!u.vcl && u.type != 38 && u.type != 10 && u.type != 11 && u.type != 12 &&
        u.type != 36 && u.type != 37 && u.type != 40)))
      break;
    if(r == 2)
    {
      /* a unit cut off: the frame is whole only if that unit begins the next */
      if(have_vcl && u.starts)
        break;
      return F_CUT;
    }
  }
  if(!have_vcl)
    return F_NONE;
  s->at = at;
  s->size = (uint32_t)(pos - at);
  s->count = 1;
  return F_FOUND;
}

#ifdef SALVOR_HAVE_FAAD
/* An AAC frame at `at`, as FAAD2 reads it: its length, or 0. */
static uint32_t aac_frame(mtrack_t *t, src_t *in, const uint64_t at, const uint64_t limit)
{
  unsigned char buf[8192];
  size_t got;
  const unsigned char *p = fv_peek(in, at, &got);
  NeAACDecFrameInfo info;
  size_t n;
  uint32_t lo, hi;
  if(p == NULL || t->aac == NULL)
    return 0;
  n = got < sizeof(buf) ? got : sizeof(buf);
  if(n > limit - at)
    n = (size_t)(limit - at);
  if(n < 2)
    return 0;
  memcpy(buf, p, n);
  memset(&info, 0, sizeof(info));
  /* each try starts afresh: what an earlier one read doesn't matter */
  NeAACDecPostSeekReset(t->aac, -1);
  (void)NeAACDecDecode(t->aac, &info, buf, (unsigned long)n);
  lo = t->min_size / 2 > 0 ? t->min_size / 2 : 1;
  hi = t->max_size * 2 + 64;
  if(info.error != 0 || info.bytesconsumed < lo || info.bytesconsumed > hi || info.bytesconsumed > n)
    return 0;
  return (uint32_t)info.bytesconsumed;
}
#endif

typedef struct
{
  model_t *m;
  src_t *in;
  int video;                    /* the track whose frames find the way: its index, or -1 */
  uint64_t limit;
  /* the last AAC frame looked at, so a check and then a take decode it once */
  uint64_t aac_at;
  int aac_track;
  uint32_t aac_len;
  /* how long a run of samples of the tracks it can't read can be (a timecode, a phone's
     metadata, sound of a kind it can't read), from the working video's: 0 when every
     track is read. Their samples can be shorter than any of the working video's (sound
     that varies in size), so a run can be as short as a byte. */
  uint64_t gap_most;
} walk_t;

static uint32_t aac_at(walk_t *w, const int ti, const uint64_t at)
{
#ifdef SALVOR_HAVE_FAAD
  if(w->aac_at == at && w->aac_track == ti && w->aac_len != 0)
    return w->aac_len;
  w->aac_at = at;
  w->aac_track = ti;
  w->aac_len = aac_frame(&w->m->t[ti], w->in, at, w->limit);
  return w->aac_len;
#else
  (void)w;
  (void)ti;
  (void)at;
  return 0;
#endif
}

static int video_here(walk_t *w, const uint64_t at, msample_t *s);
static int plausible(walk_t *w, const uint64_t at);

/* Where something readable begins after a run of samples of the tracks it can't read
   that starts at `at`; limit when the data ends first; 0 when nothing does within as long
   as such a run can be. Loosely, a video unit that can begin a frame or an AAC frame (to
   tell that a frame before the run ends there); strictly, a whole video frame or AAC
   frame with something readable after it (to go on from there: a unit that only looks
   like one, inside the run, would lead past the real frame). */
static uint64_t past_unread(walk_t *w, const uint64_t at, const int strict)
{
  uint64_t g;
  for(g = 1; g <= w->gap_most; g++)
  {
    const uint64_t next = at + g;
    unsigned int i;
    nal_t u;
    msample_t s;
    if(next >= w->limit)
      return w->limit;
    if(w->video >= 0 && (strict ? video_here(w, next, &s) == F_FOUND
                                : read_nal(&w->m->t[w->video], w->in, next, w->limit, &u) != 0 && u.starts))
      return next;
    for(i = 0; i < w->m->count; i++)
      if(w->m->t[i].readable && w->m->t[i].kind == K_AAC)
      {
        const uint32_t len = aac_at(w, (int)i, next);
        if(len > 0 && (!strict || plausible(w, next + len)))
          return next;
      }
  }
  return 0;
}

/* Whether something this can read begins at `at` (or the data ends there), or after a run
   of samples of the tracks it can't read. */
static int plausible(walk_t *w, const uint64_t at)
{
  unsigned int i;
  if(at >= w->limit)
    return 1;
  if(w->video >= 0)
  {
    nal_t u;
    if(read_nal(&w->m->t[w->video], w->in, at, w->limit, &u) != 0 && u.starts)
      return 1;
  }
  for(i = 0; i < w->m->count; i++)
  {
    const mtrack_t *t = &w->m->t[i];
    if(t->readable && t->kind == K_AAC && (aac_at(w, (int)i, at) > 0 || w->limit - at <= t->max_size + 64))
      return 1;     /* a frame, or room for no more than one cut off by the end */
    if(t->readable && t->kind == K_PCM)
      return 1;
  }
  return past_unread(w, at, 0) != 0;
}

/* A video frame at `at` that something readable follows. */
static int video_here(walk_t *w, const uint64_t at, msample_t *s)
{
  const int r = video_frame(&w->m->t[w->video], w->in, at, w->limit, s);
  if(r != F_FOUND)
    return r;
  return plausible(w, at + s->size) ? F_FOUND : F_NONE;
}

/* What follows a video frame found among PCM sound, checked harder than plausible():
   another video frame, an AAC frame, or a chunk of sound as long as the working video's
   with a video frame after it (or the end). Sound itself proves nothing. */
static int strong_after(walk_t *w, const uint64_t at)
{
  unsigned int i, k;
  nal_t u;
  if(at >= w->limit)
    return 1;
  if(read_nal(&w->m->t[w->video], w->in, at, w->limit, &u) != 0 && u.starts)
    return 1;
  for(i = 0; i < w->m->count; i++)
  {
    const mtrack_t *t = &w->m->t[i];
    if(!t->readable)
      continue;
    if(t->kind == K_AAC && (aac_at(w, (int)i, at) > 0 || w->limit - at <= t->max_size + 64))
      return 1;
    if(t->kind == K_PCM)
      for(k = 0; k < t->spc_n; k++)
      {
        const uint64_t next = at + (uint64_t)t->spc[k] * t->bpf;
        if(next >= w->limit ||
            (read_nal(&w->m->t[w->video], w->in, next, w->limit, &u) != 0 && u.starts))
          return 1;
      }
  }
  return 0;
}

/* A video frame at `at` with strong_after() after it, or one cut off by the end. */
static int video_then(walk_t *w, const uint64_t at)
{
  msample_t s;
  const int r = video_frame(&w->m->t[w->video], w->in, at, w->limit, &s);
  return r == F_CUT || (r == F_FOUND && strong_after(w, at + s.size));
}

/* PCM sound at `at`: the frames up to where the next video frame begins, or to the end;
   0 when what's here isn't sound. A chunk as long as one of the working video's is
   tried first; then the first video frame from here on ends the sound, which must be
   whole sound frames, and not much shorter than the working video's chunks. */
static uint64_t pcm_run(walk_t *w, const int ti, const uint64_t at)
{
  const mtrack_t *t = &w->m->t[ti];
  const uint64_t room = w->limit - at;
  const uint64_t most = t->max_chunk * 2 + t->bpf * 4096;
  unsigned int k;
  uint64_t len;
  if(w->video < 0)
    return room - room % t->bpf;
  for(k = 0; k < t->spc_n; k++)
  {
    len = (uint64_t)t->spc[k] * t->bpf;
    if(len == 0 || len > room)
      continue;
    if(len == room || video_then(w, at + len))
      return len;
  }
  for(len = 1; len < room && len <= most; len++)
    if(video_then(w, at + len))
      return len % t->bpf == 0 && len >= t->min_run ? len : 0;
  if(room <= most)
    return room - room % t->bpf;
  return 0;
}

static int add_sample(mtrack_t *t, const msample_t *s)
{
  if(t->n == t->cap)
  {
    const size_t cap = t->cap > 0 ? t->cap * 2 : 4096;
    msample_t *bigger;
    if(cap > (size_t)64 << 20 || (bigger = realloc(t->s, cap * sizeof(*bigger))) == NULL)
      return -1;
    t->s = bigger;
    t->cap = cap;
  }
  t->s[t->n++] = *s;
  t->frames += s->count;
  return 0;
}

/* Where the next video frame that checks out begins, from `from` on; limit when none. */
static uint64_t resync(walk_t *w, uint64_t from)
{
  const mtrack_t *v = w->video >= 0 ? &w->m->t[w->video] : NULL;
  while(from < w->limit)
  {
    size_t got;
    const unsigned char *p = fv_peek(w->in, from, &got);
    size_t i;
    if(p == NULL || fv_stopping())
      return w->limit;
    if(got > 1u << 20)
      got = 1u << 20;
    for(i = 0; i + 8 <= got || (i < got && from + i + 8 > w->limit); i++)
    {
      const uint64_t at = from + i;
      msample_t s;
      if(at >= w->limit)
        return w->limit;
      if(v != NULL)
      {
        /* a length that fits: its first byte is 0 for any unit under 16 MiB */
        if(v->nal_len == 4 && (p[i] != 0 || i + 6 > got || (p[i + 1] == 0 && p[i + 2] == 0 && p[i + 3] < 2)))
          continue;
        if(video_here(w, at, &s) == F_FOUND)
          return at;
      }
      else
      {
        unsigned int k;
        for(k = 0; k < w->m->count; k++)
          if(w->m->t[k].readable && w->m->t[k].kind == K_AAC)
          {
            const uint32_t len = aac_at(w, (int)k, at);
            if(len > 0 && aac_at(w, (int)k, at + len) > 0)
              return at;
          }
      }
    }
    from += i;
  }
  return w->limit;
}

/* ---- the new moov ------------------------------------------------------------------------ */

static void put_u32(mem_t *m, const uint32_t v)
{
  unsigned char b[4];
  put32(b, v);
  fv_mem_put(m, b, 4);
}

static void put_u64(mem_t *m, const uint64_t v)
{
  unsigned char b[8];
  put64(b, v);
  fv_mem_put(m, b, 8);
}

static size_t box_open(mem_t *m, const uint32_t type)
{
  const size_t at = m->n;
  put_u32(m, 0);
  put_u32(m, type);
  return at;
}

static void box_close(mem_t *m, const size_t at)
{
  if(!m->failed)
    put32(m->p + at, (uint32_t)(m->n - at));
}

/* A copied full box with its duration set (where `version 0 / 1` put it). */
static void put_with_duration(mem_t *m, const unsigned char *box, const size_t len, const size_t off0,
    const size_t off1, const uint64_t duration)
{
  const size_t at = m->n;
  fv_mem_put(m, box, len);
  if(m->failed)
    return;
  if(box[8] == 1)
  {
    if(off1 + 8 <= len)
      put64(m->p + at + off1, duration);
  }
  else if(off0 + 4 <= len)
    put32(m->p + at + off0, duration > UINT32_MAX ? UINT32_MAX : (uint32_t)duration);
}

typedef struct
{
  uint64_t data_in;             /* the mdat's body in the video */
  uint64_t data_out;            /* and in the copy */
} place_t;

typedef struct
{
  int64_t poc;
  size_t index;
} poc_t;

static int by_poc(const void *a, const void *b)
{
  const poc_t *x = (const poc_t *)a;
  const poc_t *y = (const poc_t *)b;
  if(x->poc != y->poc)
    return x->poc < y->poc ? -1 : 1;
  return x->index < y->index ? -1 : (x->index > y->index ? 1 : 0);
}

static uint64_t gcd64(uint64_t a, uint64_t b)
{
  while(b != 0)
  {
    const uint64_t r = a % b;
    a = b;
    b = r;
  }
  return a;
}

/* The order each video frame is shown in, from its picture order count: offsets from
   its decoding order, in frames; NULL when they're all 0 or can't be told. Order counts
   start again at each IDR or BLA picture, and are taken afresh after a part passed over.
   Within each run frames are shown in order of their count. In the last run, frames cut
   off the end leave a gap where they were, as in the video before it was cut: there a
   frame's place is its count over the counts' step. */
static int32_t *show_order(const mtrack_t *t, int32_t *delay)
{
  int32_t *off;
  poc_t *poc;
  size_t i, seg;
  uint32_t max_lsb;
  int64_t prev_msb = 0;
  uint32_t prev_lsb = 0;
  int any = 0;
  int32_t lowest = 0;
  uint64_t step = 0;
  *delay = 0;
  if(t->n < 2)
    return NULL;
  if(t->kind == K_AVC && (t->avc.poc_type != 0 || t->avc.log2_max_poc_lsb == 0))
    return NULL;
  max_lsb = 1u << (t->kind == K_AVC ? t->avc.log2_max_poc_lsb : t->hevc_lsb_bits);
  if((off = malloc(t->n * sizeof(*off))) == NULL || (poc = malloc(t->n * sizeof(*poc))) == NULL)
  {
    free(off);
    return NULL;
  }
  for(i = 0; i < t->n; i++)
  {
    const msample_t *s = &t->s[i];
    const uint32_t lsb = s->lsb;
    const int fresh = (s->flags & (S_RESET | S_GAP)) || i == 0;
    int64_t msb;
    if(fresh)
      msb = 0;
    else if(lsb < prev_lsb && prev_lsb - lsb >= max_lsb / 2)
      msb = prev_msb + max_lsb;
    else if(lsb > prev_lsb && lsb - prev_lsb > max_lsb / 2)
      msb = prev_msb - max_lsb;
    else
      msb = prev_msb;
    poc[i].poc = msb + lsb;
    poc[i].index = i;
    if((s->flags & S_PREV) || fresh)
    {
      prev_msb = msb;
      prev_lsb = lsb;
    }
  }
  /* the counts' step (2 a frame from most H.264 encoders, 1 from HEVC ones), from the
     whole video: a short last run alone could say more */
  for(i = 1; i < t->n; i++)
    if(!(t->s[i].flags & (S_RESET | S_GAP)))
    {
      const int64_t d = poc[i].poc - poc[i - 1].poc;
      step = gcd64(step, (uint64_t)(d < 0 ? -d : d));
    }
  for(seg = 0; seg < t->n;)
  {
    size_t end = seg + 1;
    size_t k;
    int placed = 0;
    while(end < t->n && !(t->s[end].flags & (S_RESET | S_GAP)))
      end++;
    if(end == t->n)
    {
      /* the last run: each frame's place from its count */
      int64_t low = poc[seg].poc, high = poc[seg].poc;
      for(k = seg + 1; k < end; k++)
      {
        if(poc[k].poc < low)
          low = poc[k].poc;
        if(poc[k].poc > high)
          high = poc[k].poc;
      }
      if(step > 0 && (uint64_t)(high - low) / step < (end - seg) + 64)
      {
        const size_t places = (size_t)((uint64_t)(high - low) / step) + 1;
        unsigned char *taken = calloc(places, 1);
        placed = taken != NULL;
        for(k = seg; k < end && placed; k++)
        {
          const size_t place = (size_t)((uint64_t)(poc[k].poc - low) / step);
          if((uint64_t)(poc[k].poc - low) % step != 0 || taken[place])
            placed = 0;
          taken[place] = 1;
          off[k] = (int32_t)((int64_t)place - (int64_t)(k - seg));
        }
        free(taken);
      }
    }
    if(!placed)
    {
      qsort(poc + seg, end - seg, sizeof(*poc), by_poc);
      for(k = seg; k < end; k++)
        off[poc[k].index] = (int32_t)((int64_t)(k - seg) - (int64_t)(poc[k].index - seg));
    }
    seg = end;
  }
  free(poc);
  for(i = 0; i < t->n; i++)
  {
    if(off[i] != 0)
      any = 1;
    if(off[i] < lowest)
      lowest = off[i];
    if(off[i] > 64 || off[i] < -64)
    {
      free(off);
      return NULL;
    }
  }
  if(!any)
  {
    free(off);
    return NULL;
  }
  *delay = -lowest;
  return off;
}

/* The sample tables for the frames found. */
static void put_stbl(mem_t *m, const mtrack_t *t, const uint32_t delta, const place_t *pl, const int big,
    const int32_t *off, const int32_t delay)
{
  const size_t stbl = box_open(m, FCC('s','t','b','l'));
  size_t at, i;
  uint32_t entries;
  size_t count_at;
  uint64_t syncs = 0;
  fv_mem_put(m, t->stsd, t->stsd_len);
  /* durations */
  at = box_open(m, FCC('s','t','t','s'));
  put_u32(m, 0);
  put_u32(m, 1);
  put_u32(m, (uint32_t)(t->kind == K_PCM ? t->frames : t->n));
  put_u32(m, delta);
  box_close(m, at);
  /* the order frames are shown in */
  if(off != NULL)
  {
    at = box_open(m, FCC('c','t','t','s'));
    put_u32(m, 0);
    count_at = m->n;
    put_u32(m, 0);
    entries = 0;
    for(i = 0; i < t->n;)
    {
      size_t j = i + 1;
      while(j < t->n && off[j] == off[i])
        j++;
      put_u32(m, (uint32_t)(j - i));
      put_u32(m, (uint32_t)(off[i] + delay) * delta);
      entries++;
      i = j;
    }
    if(!m->failed)
      put32(m->p + count_at, entries);
    box_close(m, at);
  }
  /* key frames, when not every frame is one */
  if(t->kind == K_AVC || t->kind == K_HEVC)
  {
    for(i = 0; i < t->n; i++)
      if(t->s[i].flags & S_SYNC)
        syncs++;
    if(syncs < t->n)
    {
      at = box_open(m, FCC('s','t','s','s'));
      put_u32(m, 0);
      put_u32(m, (uint32_t)syncs);
      for(i = 0; i < t->n; i++)
        if(t->s[i].flags & S_SYNC)
          put_u32(m, (uint32_t)(i + 1));
      box_close(m, at);
    }
  }
  /* chunks: frames that follow each other in the file */
  {
    uint64_t chunks = 0;
    uint32_t last_per = 0;
    at = box_open(m, FCC('s','t','s','c'));
    put_u32(m, 0);
    count_at = m->n;
    put_u32(m, 0);
    entries = 0;
    for(i = 0; i < t->n;)
    {
      size_t j = i + 1;
      uint32_t per;
      while(j < t->n && t->s[j].at == t->s[j - 1].at + t->s[j - 1].size)
        j++;
      per = 0;
      {
        size_t k;
        for(k = i; k < j; k++)
          per += t->s[k].count;
      }
      chunks++;
      if(per != last_per)
      {
        put_u32(m, (uint32_t)chunks);
        put_u32(m, per);
        put_u32(m, 1);
        entries++;
        last_per = per;
      }
      i = j;
    }
    if(!m->failed)
      put32(m->p + count_at, entries);
    box_close(m, at);
    /* sizes */
    at = box_open(m, FCC('s','t','s','z'));
    put_u32(m, 0);
    if(t->kind == K_PCM)
    {
      put_u32(m, t->const_size != 0 ? t->const_size : t->bpf);
      put_u32(m, (uint32_t)t->frames);
    }
    else
    {
      put_u32(m, 0);
      put_u32(m, (uint32_t)t->n);
      for(i = 0; i < t->n; i++)
        put_u32(m, t->s[i].size);
    }
    box_close(m, at);
    /* where each chunk is */
    at = box_open(m, big ? FCC('c','o','6','4') : FCC('s','t','c','o'));
    put_u32(m, 0);
    put_u32(m, (uint32_t)chunks);
    for(i = 0; i < t->n;)
    {
      size_t j = i + 1;
      const uint64_t where = pl->data_out + (t->s[i].at - pl->data_in);
      while(j < t->n && t->s[j].at == t->s[j - 1].at + t->s[j - 1].size)
        j++;
      if(big)
        put_u64(m, where);
      else
        put_u32(m, (uint32_t)where);
      i = j;
    }
    box_close(m, at);
  }
  box_close(m, stbl);
}

static uint64_t rescale(const uint64_t v, const uint32_t from, const uint32_t to)
{
  return from == 0 ? 0 : (uint64_t)((long double)v * to / from + 0.5L);
}

/* A track's length in its own time (media), where it starts being shown (an edit list:
   the frames a video's B-frame order holds back, or the sound an AAC encoder primes
   with, as the working video had it), and how long it's shown, in the movie's time. */
static void track_times(const mtrack_t *t, const int is_video, const uint32_t video_delta, const int ordered,
    const int32_t delay, const uint64_t span, const uint32_t movie_ts, uint64_t *media, int64_t *start,
    uint64_t *shown)
{
  const uint32_t delta = is_video ? video_delta : t->delta;
  *media = (uint64_t)(t->kind == K_PCM ? t->frames : t->n) * delta;
  *start = 0;
  if(is_video && ordered)
  {
    /* the frames are shown from the first in showing order, for as many places as they
       take: the start moves, the length doesn't shrink */
    *start = (int64_t)delay * delta;
    *shown = rescale(span * delta, t->timescale, movie_ts);
    return;
  }
  if(!is_video && t->audio_skip > 0 && (uint64_t)t->audio_skip < *media)
    *start = t->audio_skip;
  *shown = rescale(*media - (uint64_t)*start, t->timescale, movie_ts);
}

/* ---- the job ---------------------------------------------------------------------------- */

static const char *kind_word(const mtrack_t *t)
{
  switch(t->handler)
  {
    case FCC('v','i','d','e'): return "video";
    case FCC('s','o','u','n'): return "audio";
    case FCC('s','u','b','t'): case FCC('s','b','t','l'): case FCC('t','e','x','t'): return "subtitles";
    default: return "other";
  }
}

static const char *mp4_ext(const char *file, const uint32_t brand)
{
  static const char *const known[] = { "mp4", "mov", "m4v", "m4a", "3gp", "3g2", NULL };
  const char *dot = strrchr(fv_base_name(file), '.');
  unsigned int i;
  if(dot != NULL && strlen(dot + 1) <= 4)
  {
    char ext[5];
    size_t k;
    for(k = 0; dot[1 + k] != '\0'; k++)
      ext[k] = (char)tolower((unsigned char)dot[1 + k]);
    ext[k] = '\0';
    for(i = 0; known[i] != NULL; i++)
      if(strcmp(ext, known[i]) == 0)
        return known[i];
  }
  if(brand == FCC('q','t',' ',' '))
    return "mov";
  if((brand >> 8) == (FCC('3','g','p',' ') >> 8))
    return "3gp";
  return "mp4";
}

typedef struct
{
  uint64_t from_time;           /* in the video track's timescale: where in the copy */
  uint64_t bytes;
} mskip_t;

void fix_mp4(src_t *in, const char *file, const char *destination, const char *reference, const char *name)
{
  layout_t own;
  layout_t lent_layout;
  model_t m;
  src_t ref;
  int borrowed = 0;
  walk_t w;
  uint64_t pos;
  uint64_t cut_at = 0;
  int cut = 0;
  mskip_t *skips = NULL;
  size_t skip_n = 0, skip_cap = 0;
  uint64_t expected_gap = 0;
  int gap = 0;
  progress_t pr;
  unsigned int i;
  uint64_t data_end = 0;
  mem_t moov;
  mem_t head;
  place_t pl;
  int big = 0;
  char error[512];
  char out_name[NAME_MAX_BYTES + 16];
  char path[4400];
  cJSON *details = NULL;
  cJSON *changes;
  cJSON *tracks;
  cJSON *left_out;
  out_t out;
  int fd;
  int stopped = 0;
  uint64_t total;
  double duration = 0;
  double duration_before = -1;
  uint64_t movie_duration = 0;
  uint32_t video_delta = 0;
  int32_t *video_off = NULL;
  int32_t video_delay = 0;
  uint64_t video_span = 0;
  uint64_t keys = 0;
  unsigned char *ref_ftyp = NULL;
  uint64_t ref_ftyp_len = 0;
  char word[5];

  memset(&m, 0, sizeof(m));
  memset(&ref, 0, sizeof(ref));
  memset(&moov, 0, sizeof(moov));
  memset(&head, 0, sizeof(head));
  memset(&out, 0, sizeof(out));
  memset(&pr, 0, sizeof(pr));

  layout(in, &own);
  if(own.moof && !own.has_mdat)
  {
    fv_finished("failed", "This video is stored in fragments, which play even when a recording was cut short. "
        "If it won't play, try another video player.", NULL);
    return;
  }
  if(!own.has_mdat)
  {
    fv_finished("failed", "No frames are left in this MP4 or MOV video: its mdat box, which holds them, is missing.",
        NULL);
    return;
  }
  /* The video's own moov when it's whole and says what the frames are; else the
     working video's. */
  if(own.moov_len > 0)
  {
    unsigned char *p = read_whole(in, own.moov_at, own.moov_len);
    const int parsed = p != NULL ? parse_moov(&m, p, (size_t)own.moov_len) : -1;
    if(parsed == 0 || parsed == -2)
    {
      /* Whole when every chunk it lists is there, every track of video and sound lists
         some, and they reach the end of the mdat: some cameras write an index as they go,
         which a crash leaves short of the frames after it. */
      uint64_t slack = 65536;
      int listed = 0, empty = 0;
      for(i = 0; i < m.count; i++)
      {
        if(m.t[i].handler == FCC('v','i','d','e') || m.t[i].handler == FCC('s','o','u','n'))
        {
          if(m.t[i].samples > 0)
            listed = 1;
          else
            empty = 1;
        }
        if(m.t[i].max_chunk * 2 + 65536 > slack)
          slack = m.t[i].max_chunk * 2 + 65536;
      }
      duration_before = (double)m.duration / m.timescale;
      if(listed && !empty && m.chunk_end <= in->size && m.chunk_end + slack >= own.data_end)
      {
        cJSON *d = cJSON_CreateObject();
        const char *ext = mp4_ext(file, own.brand);
        cJSON_AddStringToObject(d, "format", ext);
        cJSON_AddNumberToObject(d, "duration", duration_before);
        cJSON_AddNumberToObject(d, "duration_before", duration_before);
        cJSON_AddStringToObject(d, "header", "own");
        {
          cJSON *tr = cJSON_AddArrayToObject(d, "tracks");
          char word4[5];
          for(i = 0; i < m.count; i++)
          {
            const mtrack_t *t = &m.t[i];
            cJSON *o;
            if(t->handler == 0)
              continue;
            o = cJSON_CreateObject();
            cJSON_AddNumberToObject(o, "number", (double)(i + 1));
            cJSON_AddStringToObject(o, "type", kind_word(t));
            fourcc_text(t->format, word4);
            cJSON_AddStringToObject(o, "codec", word4);
            cJSON_AddNumberToObject(o, "blocks", (double)t->samples);
            cJSON_AddItemToArray(tr, o);
          }
        }
        cJSON_AddArrayToObject(d, "left_out");
        cJSON_AddArrayToObject(d, "changes");
        cJSON_AddArrayToObject(d, "skipped");
        cJSON_AddArrayToObject(d, "damaged");
        cJSON_AddBoolToObject(d, "fine", 1);
        log_info("Fix a video: %s plays as it is (its index is whole)\n", file);
        model_free(&m);
        fv_finished("completed", NULL, d);
        return;
      }
      if(parsed == -2)
      {
        char kinds[128];
        cJSON *d = cJSON_CreateObject();
        kinds_text(&m, kinds, sizeof(kinds));
        snprintf(error, sizeof(error), "This video's frames are of a kind Salvor can't find yet (%s). It finds "
            "H.264 and HEVC video, and AAC and PCM sound.", kinds);
        cJSON_AddStringToObject(d, "why", "kind");
        cJSON_AddStringToObject(d, "of", "video");
        cJSON_AddStringToObject(d, "kinds", kinds);
        model_free(&m);
        fv_finished("failed", error, d);
        return;
      }
    }
    else
    {
      if(p != NULL && m.moov != p)
        free(p);
      model_free(&m);
    }
  }
  if(m.moov == NULL)
  {
    unsigned char *p;
    int lent_parsed;
    if(reference == NULL)
    {
      cJSON *d = cJSON_CreateObject();
      cJSON_AddStringToObject(d, "needs", "reference");
      cJSON_AddStringToObject(d, "format", mp4_ext(file, own.brand));
      fv_finished("failed", "This video's index, which MP4 and MOV videos keep at the end, is missing. A working "
          "video made by the same phone, camera or app, with the same settings, lets Salvor rebuild it.", d);
      return;
    }
    if(fv_src_open(&ref, reference) < 0)
    {
      fv_finished("failed", "Salvor couldn't open the working video. The drive it's on may have been unplugged.",
          fv_other_reference("unreadable", mp4_ext(file, own.brand)));
      return;
    }
    layout(&ref, &lent_layout);
    p = lent_layout.moov_len > 0 ? read_whole(&ref, lent_layout.moov_at, lent_layout.moov_len) : NULL;
    lent_parsed = p != NULL ? parse_moov(&m, p, (size_t)lent_layout.moov_len) : -1;
    if(lent_parsed == -2)
    {
      char kinds[128];
      cJSON *d = cJSON_CreateObject();
      kinds_text(&m, kinds, sizeof(kinds));
      snprintf(error, sizeof(error), "The working video's frames are of a kind Salvor can't find yet (%s). It finds "
          "H.264 and HEVC video, and AAC and PCM sound.", kinds);
      /* another from the same camera would be of the same kind: no other working video is asked for */
      cJSON_AddStringToObject(d, "why", "kind");
      cJSON_AddStringToObject(d, "of", "reference");
      cJSON_AddStringToObject(d, "kinds", kinds);
      model_free(&m);
      fv_src_close(&ref);
      fv_finished("failed", error, d);
      return;
    }
    if(lent_parsed < 0)
    {
      const int mp4 = fv_looks_like_mp4(&ref);
      if(p != NULL && m.moov != p)
        free(p);
      model_free(&m);
      fv_src_close(&ref);
      if(!mp4)
        fv_finished("failed", "The working video isn't an MP4 or MOV video. Choose one made by the same phone, "
            "camera or app.", fv_other_reference("other_format", mp4_ext(file, own.brand)));
      else
        fv_finished("failed", "The working video is damaged or cut short too, so it has no index to lend. Choose "
            "one made by the same phone, camera or app that plays all the way through.",
            fv_other_reference("not_whole", mp4_ext(file, own.brand)));
      return;
    }
    if(own.ftyp_len == 0 && lent_layout.ftyp_len > 0)
    {
      ref_ftyp = read_whole(&ref, lent_layout.ftyp_at, lent_layout.ftyp_len);
      ref_ftyp_len = ref_ftyp != NULL ? lent_layout.ftyp_len : 0;
    }
    if(own.brand == 0)
      own.brand = lent_layout.brand;
    fv_src_close(&ref);
    borrowed = 1;
  }

  /* What can be read, and the gaps the rest will leave between frames. */
  w.m = &m;
  w.in = in;
  w.video = -1;
  w.limit = own.data_end;
  w.aac_at = UINT64_MAX;
  w.aac_track = -1;
  w.aac_len = 0;
  w.gap_most = 0;
  for(i = 0; i < m.count; i++)
  {
    mtrack_t *t = &m.t[i];
    if((t->kind == K_AVC || t->kind == K_HEVC) && w.video < 0)
    {
      w.video = (int)i;
      t->readable = 1;
    }
    else if(t->kind == K_PCM)
      t->readable = 1;
#ifdef SALVOR_HAVE_FAAD
    else if(t->kind == K_AAC)
    {
      unsigned long rate = 0;
      unsigned char channels = 0;
      t->aac = NeAACDecOpen();
      if(t->aac != NULL)
      {
        NeAACDecConfigurationPtr c = NeAACDecGetCurrentConfiguration(t->aac);
        c->outputFormat = FAAD_FMT_16BIT;
        c->dontUpSampleImplicitSBR = 1;
        NeAACDecSetConfiguration(t->aac, c);
        if(NeAACDecInit2(t->aac, t->asc, t->asc_len, &rate, &channels) == 0)
          t->readable = 1;
      }
    }
#endif
    if(!t->readable && t->handler != 0 && t->max_chunk * 2 + 65536 > expected_gap)
      expected_gap = t->max_chunk * 2 + 65536;
    /* its chunks sit between the frames of the others: two of each track's longest */
    if(!t->readable && t->handler != 0)
      w.gap_most += t->max_chunk * 2;
  }
  if(w.gap_most > (1u << 20))
    w.gap_most = 1u << 20;

  pr.phase = "checking";
  pr.start = time(NULL);
  pr.total = in->size;
  fv_send_progress(&pr, 1);
  pos = own.data;
  while(pos < w.limit)
  {
    msample_t s;
    int matched = 0;
    if(fv_stopping())
    {
      stopped = 1;
      break;
    }
    pr.done = pos;
    fv_send_progress(&pr, 0);
    if(w.video >= 0)
    {
      const int r = video_here(&w, pos, &s);
      if(r == F_FOUND)
      {
        if(gap)
          s.flags |= S_GAP;
        gap = 0;
        if(add_sample(&m.t[w.video], &s) < 0)
          goto no_memory;
        pos += s.size;
        continue;
      }
      if(r == F_CUT)
      {
        cut = 1;
        cut_at = pos;
        break;
      }
    }
    for(i = 0; i < m.count && !matched; i++)
    {
      mtrack_t *t = &m.t[i];
      if(!t->readable)
        continue;
      if(t->kind == K_AAC)
      {
        const uint32_t len = aac_at(&w, (int)i, pos);
        if(len > 0 && plausible(&w, pos + len))
        {
          memset(&s, 0, sizeof(s));
          s.at = pos;
          s.size = len;
          s.count = 1;
          if(add_sample(t, &s) < 0)
            goto no_memory;
          pos += len;
          matched = 1;
        }
      }
      else if(t->kind == K_PCM)
      {
        const uint64_t len = pcm_run(&w, (int)i, pos);
        if(len > 0)
        {
          uint64_t done = 0;
          while(done < len)
          {
            const uint64_t part = len - done > (64u << 20) ? (64u << 20) - (64u << 20) % t->bpf : len - done;
            memset(&s, 0, sizeof(s));
            s.at = pos + done;
            s.size = (uint32_t)part;
            s.count = (uint32_t)(part / t->bpf);
            if(add_sample(t, &s) < 0)
              goto no_memory;
            done += part;
          }
          pos += len;
          matched = 1;
        }
      }
    }
    if(matched)
      continue;
    {
      /* samples of the tracks it can't read, then what it can: they aren't a gap */
      const uint64_t past = past_unread(&w, pos, 1);
      if(past != 0 && past < w.limit)
      {
        pos = past;
        continue;
      }
    }
    {
      const uint64_t next = resync(&w, pos + 1);
      if(next >= w.limit)
      {
        cut = 1;
        cut_at = pos;
        break;
      }
      if(next - pos > expected_gap)
      {
        if(skip_n == skip_cap)
        {
          const size_t cap = skip_cap > 0 ? skip_cap * 2 : 64;
          mskip_t *bigger = realloc(skips, cap * sizeof(*bigger));
          if(bigger == NULL)
            goto no_memory;
          skips = bigger;
          skip_cap = cap;
        }
        skips[skip_n].from_time = w.video >= 0 ? (uint64_t)m.t[w.video].n * m.t[w.video].delta : 0;
        skips[skip_n].bytes = next - pos;
        skip_n++;
        gap = 1;
      }
      pos = next;
    }
  }
  if(stopped)
  {
    fv_finished("stopped", "Stopped. Nothing was written.", NULL);
    goto done;
  }
  if(in->error)
  {
    fv_finished("failed", "Salvor couldn't read all of the video file. The drive it's on may be failing: copy "
        "the file to another drive and try again.", NULL);
    goto done;
  }
  {
    int any = 0;
    for(i = 0; i < m.count; i++)
      if(m.t[i].n > 0)
      {
        any = 1;
        if(m.t[i].s[m.t[i].n - 1].at + m.t[i].s[m.t[i].n - 1].size > data_end)
          data_end = m.t[i].s[m.t[i].n - 1].at + m.t[i].s[m.t[i].n - 1].size;
      }
    if(!any || (w.video >= 0 && m.t[w.video].n == 0))
    {
      /* A working video recorded another way: the app offers to choose another. */
      cJSON *d = borrowed ? fv_other_reference(NULL, mp4_ext(file, own.brand)) : NULL;
      fv_finished("failed", borrowed ? "None of this video matches the working video. Choose another made by the "
          "same phone, camera or app, with the same settings." : "Salvor found no frames in this video that can be "
          "played.", d);
      goto done;
    }
  }
  if(!cut && data_end < w.limit)
  {
    cut = 1;
    cut_at = data_end;
  }
  if(cut && cut_at < data_end)
    cut_at = data_end;

  /* The sound and the picture of one recording last about as long as each other. With a
     working video's index, sound much shorter than the picture was taken from what isn't
     its sound (PCM where this video has AAC, say): the working video doesn't match. */
  if(w.video >= 0 && borrowed && m.t[w.video].timescale > 0)
  {
    const mtrack_t *v = &m.t[w.video];
    const double picture = (double)v->n * v->delta / v->timescale;
    for(i = 0; i < m.count; i++)
    {
      const mtrack_t *t = &m.t[i];
      const uint64_t frames = t->kind == K_PCM ? t->frames : t->n;
      if(t->readable && (t->kind == K_AAC || t->kind == K_PCM) && t->timescale > 0 && picture >= 2 &&
          (double)frames * t->delta / t->timescale < picture / 2)
      {
        cJSON *d = fv_other_reference(NULL, mp4_ext(file, own.brand));
        fv_finished("failed", "This video's sound doesn't match the working video's. Choose another made by the "
            "same phone, camera or app, with the same settings.", d);
        goto done;
      }
    }
  }

  /* Durations. The frames are timed from the sound when the working video's frame rate
     varies (a phone's), or when, at its rate, the picture would last clearly more or less
     than the sound (a working video recorded at another frame rate, or a phone that
     dropped frames in the dark). */
  if(w.video >= 0)
  {
    mtrack_t *v = &m.t[w.video];
    video_delta = v->delta;
    for(i = 0; i < m.count && v->timescale > 0; i++)
    {
      const mtrack_t *t = &m.t[i];
      const uint64_t frames = t->kind == K_PCM ? t->frames : t->n;
      if(t->readable && (t->kind == K_AAC || t->kind == K_PCM) && t->timescale > 0 && frames > 0 && v->n > 0)
      {
        /* the sound heard: its encoder's priming, which the edit skips, left out */
        const uint64_t heard = (uint64_t)frames * t->delta;
        const double secs = (double)(t->audio_skip > 0 && (uint64_t)t->audio_skip < heard ? heard - (uint64_t)t->audio_skip
                                                                                            : heard) / t->timescale;
        const double picture = (double)v->n * v->delta / v->timescale;
        const double d = secs * v->timescale / v->n;
        const double off = picture > secs ? picture - secs : secs - picture;
        if(secs >= 1 && d > v->delta * 0.8 && d < v->delta * 1.25 &&
            (v->varied || off > (secs * 0.05 > 1 ? secs * 0.05 : 1)))
          video_delta = (uint32_t)(d + 0.5);
        break;
      }
    }
    video_off = show_order(v, &video_delay);
    /* the places the frames take in showing order: one past the last */
    video_span = v->n;
    for(i = 0; video_off != NULL && i < v->n; i++)
      if((int64_t)i + video_off[i] + 1 > (int64_t)video_span)
        video_span = (uint64_t)((int64_t)i + video_off[i] + 1);
    for(i = 0; i < v->n; i++)
      if(v->s[i].flags & S_SYNC)
        keys++;
  }

  /* Where the frames go in the copy: what came before the mdat (an old moov there becomes
     free space), or the working video's ftyp, then a new mdat header. */
  {
    const uint64_t body = data_end - own.data;
    uint64_t before = own.ftyp_len > 0 ? own.mdat_at : ref_ftyp_len;
    const unsigned int mdat_head = body + 8 > UINT32_MAX ? 16 : 8;
    pl.data_in = own.data;
    pl.data_out = before + mdat_head;
    if(pl.data_out + body > UINT32_MAX)
      big = 1;
    if(mdat_head == 16)
    {
      unsigned char b[16];
      put32(b, 1);
      put32(b + 4, FCC('m','d','a','t'));
      put64(b + 8, body + 16);
      fv_mem_put(&head, b, 16);
    }
    else
    {
      unsigned char b[8];
      put32(b, (uint32_t)(body + 8));
      put32(b + 4, FCC('m','d','a','t'));
      fv_mem_put(&head, b, 8);
    }
  }

  /* The moov. */
  {
    const size_t mo = box_open(&moov, FCC('m','o','o','v'));
    for(i = 0; i < m.count; i++)
    {
      uint64_t media, shown;
      int64_t start;
      if(m.t[i].n == 0)
        continue;
      track_times(&m.t[i], (int)i == w.video, video_delta, video_off != NULL, video_delay, video_span, m.timescale, &media,
          &start, &shown);
      if(shown > movie_duration)
        movie_duration = shown;
    }
    put_with_duration(&moov, m.mvhd, m.mvhd_len, 24, 32, movie_duration);
    for(i = 0; i < m.count; i++)
    {
      const mtrack_t *t = &m.t[i];
      const int is_video = (int)i == w.video;
      const uint32_t delta = is_video ? video_delta : t->delta;
      uint64_t media, shown;
      int64_t start;
      size_t trak, mdia, minf;
      if(t->n == 0)
        continue;
      track_times(t, is_video, video_delta, video_off != NULL, video_delay, video_span, m.timescale, &media, &start, &shown);
      trak = box_open(&moov, FCC('t','r','a','k'));
      put_with_duration(&moov, t->tkhd, t->tkhd_len, 28, 36, shown);
      if(start > 0)
      {
        const size_t edts = box_open(&moov, FCC('e','d','t','s'));
        const size_t elst = box_open(&moov, FCC('e','l','s','t'));
        put_u32(&moov, 0);
        put_u32(&moov, 1);
        put_u32(&moov, shown > UINT32_MAX ? UINT32_MAX : (uint32_t)shown);
        put_u32(&moov, (uint32_t)start);
        put_u32(&moov, 0x00010000u);
        box_close(&moov, elst);
        box_close(&moov, edts);
      }
      mdia = box_open(&moov, FCC('m','d','i','a'));
      put_with_duration(&moov, t->mdhd, t->mdhd_len, 24, 32, media);
      fv_mem_put(&moov, t->hdlr, t->hdlr_len);
      minf = box_open(&moov, FCC('m','i','n','f'));
      fv_mem_put(&moov, t->mhd, t->mhd_len);
      if(t->dhlr != NULL)
        fv_mem_put(&moov, t->dhlr, t->dhlr_len);
      if(t->dinf != NULL)
        fv_mem_put(&moov, t->dinf, t->dinf_len);
      else
      {
        static const unsigned char dinf[] = { 0,0,0,36, 'd','i','n','f', 0,0,0,28, 'd','r','e','f', 0,0,0,0,
          0,0,0,1, 0,0,0,12, 'u','r','l',' ', 0,0,0,1 };
        fv_mem_put(&moov, dinf, sizeof(dinf));
      }
      put_stbl(&moov, t, delta, &pl, big, is_video ? video_off : NULL, is_video ? video_delay : 0);
      box_close(&moov, minf);
      box_close(&moov, mdia);
      box_close(&moov, trak);
    }
    box_close(&moov, mo);
  }
  if(moov.failed || head.failed)
    goto no_memory;

  /* What the result says. */
  duration = (double)movie_duration / m.timescale;
  details = cJSON_CreateObject();
  tracks = cJSON_AddArrayToObject(details, "tracks");
  left_out = cJSON_AddArrayToObject(details, "left_out");
  cJSON_AddStringToObject(details, "format", mp4_ext(file, own.brand));
  cJSON_AddNumberToObject(details, "duration", duration);
  if(duration_before >= 0)
    cJSON_AddNumberToObject(details, "duration_before", duration_before);
  else
    cJSON_AddNullToObject(details, "duration_before");
  cJSON_AddStringToObject(details, "header", borrowed ? "borrowed" : "own");
  for(i = 0; i < m.count; i++)
  {
    const mtrack_t *t = &m.t[i];
    cJSON *o;
    if(t->handler == 0)
      continue;
    o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "number", (double)(i + 1));
    cJSON_AddStringToObject(o, "type", kind_word(t));
    fourcc_text(t->format, word);
    cJSON_AddStringToObject(o, "codec", word);
    if(t->n > 0)
    {
      cJSON_AddNumberToObject(o, "blocks", (double)(t->kind == K_PCM ? t->frames : t->n));
      cJSON_AddItemToArray(tracks, o);
    }
    else
    {
      cJSON_AddStringToObject(o, "why", t->kind == K_AAC && !t->readable ? "aac" : "unknown");
      cJSON_AddItemToArray(left_out, o);
    }
  }
  changes = cJSON_AddArrayToObject(details, "changes");
  if(borrowed)
    cJSON_AddItemToArray(changes, cJSON_CreateString("header"));
  if(duration_before < 0 || duration_before - duration > 1 || duration - duration_before > 1)
    cJSON_AddItemToArray(changes, cJSON_CreateString("duration"));
  cJSON_AddItemToArray(changes, cJSON_CreateString("index"));
  if(cut)
    cJSON_AddItemToArray(changes, cJSON_CreateString("cut"));
  if(skip_n > 0)
    cJSON_AddItemToArray(changes, cJSON_CreateString("skipped"));
  if(cut)
  {
    cJSON *c = cJSON_AddObjectToObject(details, "cut");
    cJSON_AddNumberToObject(c, "after", duration);
    cJSON_AddNumberToObject(c, "bytes", (double)(in->size - cut_at));
  }
  {
    cJSON *sk = cJSON_AddArrayToObject(details, "skipped");
    const mtrack_t *v = w.video >= 0 ? &m.t[w.video] : NULL;
    /* how long a skipped part lasted, from how many bytes a second the video has */
    const double rate = v != NULL && v->n > 0 && duration > 0 ? (double)(data_end - own.data) / duration : 0;
    for(i = 0; i < skip_n; i++)
    {
      cJSON *o = cJSON_CreateObject();
      const double from = v != NULL ? (double)skips[i].from_time / v->timescale : 0;
      cJSON_AddNumberToObject(o, "from", from);
      cJSON_AddNumberToObject(o, "to", rate > 0 ? from + skips[i].bytes / rate : from);
      cJSON_AddNumberToObject(o, "bytes", (double)skips[i].bytes);
      cJSON_AddItemToArray(sk, o);
    }
  }
  cJSON_AddArrayToObject(details, "damaged");
  cJSON_AddBoolToObject(details, "fine", 0);

  /* The copy. */
  if(name == NULL)
    fv_default_name(file, mp4_ext(file, own.brand), out_name, sizeof(out_name));
  else
    snprintf(out_name, sizeof(out_name), "%s", name);
  fd = fv_create_unique(destination, out_name, path, sizeof(path));
  if(fd < 0)
  {
    snprintf(error, sizeof(error), "Salvor couldn't make the fixed copy in that folder: %s.", strerror(errno));
    cJSON_Delete(details);
    fv_finished("failed", error, NULL);
    goto done;
  }
  if((out.buf = malloc(OUT_BUFFER)) == NULL)
  {
    close(fd);
    platform_remove_file(path);
    goto no_memory;
  }
  out.fd = fd;
  total = pl.data_out + (data_end - own.data) + moov.n;
  pr.phase = "writing";
  pr.done = 0;
  pr.total = total;
  out.pr = &pr;
  fv_send_progress(&pr, 1);
  if(own.ftyp_len > 0)
  {
    /* everything before the mdat, an old moov there turned into free space */
    if(own.moov_len > 0 && own.moov_at < own.mdat_at)
    {
      unsigned char b[8];
      if(fv_out_copy(&out, in, 0, own.moov_at) < 0)
        stopped = 1;
      if(own.moov_len <= UINT32_MAX)
      {
        put32(b, (uint32_t)own.moov_len);
        put32(b + 4, FCC('f','r','e','e'));
        fv_out_put(&out, b, 8);
        {
          static const unsigned char zeros[4096];
          uint64_t left = own.moov_len - 8;
          while(left > 0 && out.error == 0)
          {
            const size_t n = left < sizeof(zeros) ? (size_t)left : sizeof(zeros);
            fv_out_put(&out, zeros, n);
            left -= n;
          }
        }
      }
      if(!stopped && fv_out_copy(&out, in, own.moov_at + own.moov_len, own.mdat_at - own.moov_at - own.moov_len) < 0)
        stopped = 1;
    }
    else if(fv_out_copy(&out, in, 0, own.mdat_at) < 0)
      stopped = 1;
  }
  else if(ref_ftyp_len > 0)
    fv_out_put(&out, ref_ftyp, (size_t)ref_ftyp_len);
  fv_out_put(&out, head.p, head.n);
  if(!stopped && fv_out_copy(&out, in, own.data, data_end - own.data) < 0)
    stopped = 1;
  if(!stopped)
    fv_out_put(&out, moov.p, moov.n);
  if(!stopped)
    fv_out_flush(&out);
  if(close(fd) != 0 && out.error == 0 && !stopped)
    out.error = errno != 0 ? errno : EIO;
  if(stopped || out.error != 0)
  {
    platform_remove_file(path);
    cJSON_Delete(details);
    if(fv_stopping())
      fv_finished("stopped", "Stopped. The fixed copy wasn't kept.", NULL);
    else if(out.error == ENOSPC)
      fv_finished("failed", "The drive you're saving to is full. The fixed copy wasn't kept.", NULL);
    else if(out.error != 0)
    {
      snprintf(error, sizeof(error), "Salvor couldn't write the fixed copy: %s. It wasn't kept.", strerror(out.error));
      fv_finished("failed", error, NULL);
    }
    else
      fv_finished("failed", "Salvor couldn't read all of the video file. The drive it's on may be failing: copy "
          "the file to another drive and try again.", NULL);
    goto done;
  }
  cJSON_AddStringToObject(details, "path", path);
  cJSON_AddStringToObject(details, "name", fv_base_name(path));
  cJSON_AddNumberToObject(details, "size", (double)total);
  cJSON_AddNumberToObject(details, "index", (double)keys);
  log_info("Fix a video (MP4): %s -> %s, %.1f s, %u key frames, %u passed over%s%s\n", file, path, duration,
      (unsigned int)keys, (unsigned int)skip_n, cut ? ", cut at the end" : "", borrowed ? ", index from a working video" : "");
  fv_finished("completed", NULL, details);
  goto done;

no_memory:
  fv_finished("failed", "Salvor ran out of memory while fixing the video.", NULL);
done:
  free(out.buf);
  free(moov.p);
  free(head.p);
  free(skips);
  free(video_off);
  free(ref_ftyp);
  model_free(&m);
}
