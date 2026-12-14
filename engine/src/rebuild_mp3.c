/*
 * salvor-engine — Rebuild fragmented files: MP3 sound (rebuild_chain.c follows it).
 *
 * An MP3 is frames, each a 4-byte header giving its length, nothing inside them that can
 * be checked. A break shows only where a frame's header should be and isn't. Frames are
 * shorter than a block, so where the file broke is the one block boundary in the frame
 * before, and the piece that carries it on is one whose first frame lies exactly that far
 * into it, with the same kind of frames; the read of the space catalogues every place a
 * run of frames starts. A join is taken only when one piece fits, and only for files whose
 * first frame (Xing, Info or VBRI) says how many frames they have, so their end is known.
 * When that frame also has a LAME tag, its CRC-16 of all the sound proves the whole file.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define _FILE_OFFSET_BITS 64
#include <stdint.h>
#include <string.h>
#include "rebuild_chain.h"

#define XING_FLAG 0x80000000u     /* in a run start's key: its first frame is a Xing frame */
#define CHAINS 4                  /* runs of frames the read follows at once */
#define FRAME_MAX 2881u

/* ---- frame headers --------------------------------------------------------------------- */

typedef struct
{
  unsigned int version;     /* 3 MPEG-1, 2 MPEG-2, 0 MPEG-2.5 */
  unsigned int layer;       /* 1, 2, 3 */
  unsigned int bitrate_index;
  uint32_t rate;
  uint32_t len;
  uint32_t samples;
  uint32_t params;
  unsigned int mono;
  unsigned int crc;
} mhead_t;

static int mp3_head(const unsigned char *p, mhead_t *h)
{
  static const uint16_t rates[3][16] = {
    { 0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448, 0 },
    { 0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 0 },
    { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0 } };
  static const uint16_t rates2[2][16] = {
    { 0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256, 0 },
    { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0 } };
  static const uint32_t srates[4][3] = { { 11025, 12000, 8000 }, { 0, 0, 0 }, { 22050, 24000, 16000 },
    { 44100, 48000, 32000 } };
  unsigned int kbps;
  unsigned int si;
  unsigned int mode;
  if(p[0] != 0xFF || (p[1] & 0xE0) != 0xE0)
    return 0;
  h->version = (p[1] >> 3) & 3;
  h->layer = 4 - ((p[1] >> 1) & 3);
  h->bitrate_index = p[2] >> 4;
  si = (p[2] >> 2) & 3;
  if(h->version == 1 || h->layer == 4 || h->bitrate_index == 0 || h->bitrate_index == 15 || si == 3 || (p[3] & 3) == 2)
    return 0;
  kbps = h->version == 3 ? rates[h->layer - 1][h->bitrate_index] : rates2[h->layer == 1 ? 0 : 1][h->bitrate_index];
  h->rate = srates[h->version][si];
  if(h->layer == 1)
  {
    h->len = (12 * kbps * 1000 / h->rate + ((p[2] >> 1) & 1)) * 4;
    h->samples = 384;
  }
  else if(h->layer == 2 || h->version == 3)
  {
    h->len = 144 * kbps * 1000 / h->rate + ((p[2] >> 1) & 1);
    h->samples = 1152;
  }
  else
  {
    h->len = 72 * kbps * 1000 / h->rate + ((p[2] >> 1) & 1);
    h->samples = 576;
  }
  if(h->len < 24)
    return 0;
  mode = p[3] >> 6;
  h->mono = mode == 3;
  h->crc = !(p[1] & 1);
  /* what every frame of a file has the same: stereo and joint stereo count as one */
  h->params = (uint32_t)(p[1] & 0x1F) << 8 | (uint32_t)si << 6 | (uint32_t)(mode == 3 ? 2 : mode == 2 ? 1 : 0) << 4
    | (p[3] & 0x0F);
  return 1;
}

/* Where a Xing, Info or VBRI frame's tag is, in its first bytes; 0: none. */
static unsigned int xing_at(const unsigned char *p, const size_t n, const mhead_t *h)
{
  const unsigned int side = h->version == 3 ? (h->mono ? 17 : 32) : (h->mono ? 9 : 17);
  const unsigned int at = 4 + (h->crc ? 2 : 0) + side;
  if(h->layer != 3)
    return 0;
  if(at + 8 <= n && (memcmp(p + at, "Xing", 4) == 0 || memcmp(p + at, "Info", 4) == 0))
    return at;
  if(36 + 18 <= n && memcmp(p + 36, "VBRI", 4) == 0)
    return 36;
  return 0;
}

/* Layer III's side information, after the header (and its CRC): its size. */
static unsigned int side_size(const mhead_t *h)
{
  return h->version == 3 ? (h->mono ? 17 : 32) : (h->mono ? 9 : 17);
}

/* A Layer III frame's sound data (main data): it starts *back bytes before the frame's
   own, in the stream of the frames' bytes after their side information, and is *bytes
   long. p: the frame's header and side information. */
static void main_data(const unsigned char *p, const mhead_t *h, uint32_t *back, uint32_t *bytes)
{
  const unsigned char *q = p + 4 + (h->crc ? 2 : 0);
  const unsigned int mpeg1 = h->version == 3;
  const unsigned int channels = h->mono ? 1 : 2;
  unsigned int pos;
  unsigned int g;
  unsigned int c;
  uint32_t bits = 0;
  *back = mpeg1 ? (uint32_t)q[0] << 1 | q[1] >> 7 : q[0];
  /* main_data_begin, the private bits and (MPEG-1) scfsi; then for each granule and
     channel, part2_3_length first */
  pos = mpeg1 ? 9 + (h->mono ? 5 : 3) + 4 * channels : 8 + (h->mono ? 1 : 2);
  for(g = 0; g < (mpeg1 ? 2u : 1u); g++)
    for(c = 0; c < channels; c++)
    {
      const uint32_t v = (uint32_t)q[pos >> 3] << 16 | (uint32_t)q[(pos >> 3) + 1] << 8 | q[(pos >> 3) + 2];
      bits += (v >> (12 - (pos & 7))) & 0xFFF;
      pos += mpeg1 ? 59 : 63;
    }
  *bytes = (bits + 7) / 8;
}

/* ---- the read of the space ------------------------------------------------------------ */

typedef struct
{
  unsigned int count;
  uint64_t next[CHAINS];    /* where each run's next frame should start */
  uint32_t params[CHAINS];
  uint64_t seen_to;
} mscan_t;

static void mp3_scan(chain_ctx_t *cc, const unsigned char *p, const size_t n, const uint64_t offset, const size_t from,
    const size_t limit)
{
  mscan_t *ms = (mscan_t *)chain_scan_state(cc, F_MP3);
  const unsigned int block = chain_block(cc);
  uint64_t at = offset + from;
  size_t i = from;
  if(offset + from > ms->seen_to)
    ms->count = 0;          /* a gap in the read: the runs followed are lost */
  /* a file's start, at a block: an ID3v2 tag, or a Xing frame */
  if(chain_res(cc, at) != 0)
    at += block - chain_res(cc, at);
  for(; at < offset + limit && at + 64 <= offset + n; at += block)
  {
    const unsigned char *q = p + (at - offset);
    mhead_t h;
    if(memcmp(q, "ID3", 3) == 0 && q[3] >= 2 && q[3] <= 4 && q[4] != 0xFF
        && !((q[6] | q[7] | q[8] | q[9]) & 0x80))
      chain_add_head(cc, at, F_MP3);
    else if(mp3_head(q, &h) && xing_at(q, 64, &h) > 0)
      chain_add_head(cc, at, F_MP3);
  }
  while(i < limit)
  {
    const unsigned char *f;
    size_t k;
    unsigned int c;
    int in_run = 0;
    mhead_t h;
    mhead_t h2;
    /* the runs being followed, up to here */
    uint64_t soonest = UINT64_MAX;
    for(c = 0; c < ms->count; c++)
      if(ms->next[c] < soonest)
        soonest = ms->next[c];
    f = memchr(p + i, 0xFF, limit - i);
    k = f != NULL ? (size_t)(f - p) : limit;
    if(soonest < offset + k && soonest >= offset + i)
      k = (size_t)(soonest - offset);
    if(k >= limit)
      break;
    i = k + 1;
    if(k + 4 > n)
      break;
    for(c = 0; c < ms->count;)
    {
      if(ms->next[c] == offset + k)
      {
        if(mp3_head(p + k, &h) && h.params == ms->params[c])
        {
          ms->next[c] += h.len;
          in_run = 1;
          c++;
          continue;
        }
        ms->next[c] = ms->next[--ms->count];
        ms->params[c] = ms->params[ms->count];
        continue;
      }
      if(ms->next[c] < offset + k)
      {
        /* passed over without a frame: the run ended */
        ms->next[c] = ms->next[--ms->count];
        ms->params[c] = ms->params[ms->count];
        continue;
      }
      c++;
    }
    if(in_run || p[k] != 0xFF || !mp3_head(p + k, &h))
      continue;
    /* a run starts here: a frame, and another just after it */
    if(k + h.len + 4 > n || !mp3_head(p + k + h.len, &h2) || h2.params != h.params)
      continue;
    chain_add_unit(cc, offset + k, F_MP3, h.params | (xing_at(p + k, n - k, &h) > 0 ? XING_FLAG : 0),
        h.len | (uint32_t)h.bitrate_index << 16);
    if(ms->count == CHAINS)
    {
      ms->next[0] = ms->next[--ms->count];
      ms->params[0] = ms->params[ms->count];
    }
    ms->next[ms->count] = offset + k + h.len;
    ms->params[ms->count] = h.params;
    ms->count++;
  }
  ms->seen_to = offset + limit;
}

/* ---- following a file ------------------------------------------------------------------ */

static int mp3_begin(cwalk_t *w, uint64_t *first)
{
  unsigned char h[64];
  mhead_t mh;
  memset(&w->st.mp3, 0, sizeof(w->st.mp3));
  if(!walk_read(w, 0, h, sizeof(h)))
    return 0;
  if(memcmp(h, "ID3", 3) != 0 && !(mp3_head(h, &mh) && xing_at(h, sizeof(h), &mh) > 0))
    return 0;
  *first = 0;
  return 1;
}

static int is_tag_end(cwalk_t *w, const uint64_t x, cunit_t *u)
{
  unsigned char h[32];
  if(walk_read(w, x, h, 3) && memcmp(h, "TAG", 3) == 0)
  {
    u->len = 128;
    u->last = 1;
  }
  else if(walk_read(w, x, h, 32) && memcmp(h, "APETAGEX", 8) == 0 && (chain_le32(h + 20) & 0xA0000000u) == 0xA0000000u)
    u->len = 32 + (uint64_t)chain_le32(h + 12);
  else
    return 0;
  {
    unsigned char b;
    if(!walk_read(w, x + u->len - 1, &b, 1))
    {
      u->status = U_SHORT;
      return 1;
    }
  }
  u->hdr = 3;
  u->sure = u->len;
  u->proof = P_FORM;
  u->status = U_OK;
  return 1;
}

static int mp3_unit(cwalk_t *w, const uint64_t x, cunit_t *u)
{
  const mp3_state_t *st = &w->st.mp3;
  unsigned char h[4];
  mhead_t mh;
  memset(u, 0, sizeof(*u));
  u->proof = P_NONE;
  if(x == 0 && !st->tagged && walk_read(w, 0, h, 3) && memcmp(h, "ID3", 3) == 0)
  {
    unsigned char t[10];
    if(!walk_read(w, 0, t, 10))
    {
      u->status = U_SHORT;
      return U_SHORT;
    }
    u->hdr = 10;
    u->len = 10 + ((uint64_t)t[6] << 21 | (uint64_t)t[7] << 14 | (uint64_t)t[8] << 7 | t[9]) + ((t[5] & 0x10) ? 10 : 0);
    u->sure = 10;
    if(!walk_read(w, u->len - 1, t, 1))
    {
      u->status = U_SHORT;
      return U_SHORT;
    }
    u->status = U_OK;
    return U_OK;
  }
  /* after the last frame: tags, or the end */
  if(st->frames_total > 0 && st->frames >= st->frames_total)
  {
    if(is_tag_end(w, x, u))
      return u->status;
    u->status = U_BAD;
    u->last = 1;
    return U_BAD;
  }
  if(!walk_read(w, x, h, 4))
  {
    u->status = U_SHORT;
    return U_SHORT;
  }
  if(st->params != 0 && st->frames_total == 0 && is_tag_end(w, x, u))
    return u->status;
  u->status = U_BAD;
  if(!mp3_head(h, &mh) || (st->params != 0 && mh.params != st->params))
    return U_BAD;
  u->hdr = 4;
  u->len = mh.len;
  u->sure = 4;
  {
    unsigned char b;
    if(!walk_read(w, x + mh.len - 1, &b, 1))
    {
      u->status = U_SHORT;
      return U_SHORT;
    }
  }
  if(mh.layer == 3)
  {
    /* its sound data lies in its own bytes and those of the frames before it, after the
       last frame's: LAME packs one right after the other, unless the reservoir is full */
    unsigned char f[4 + 2 + 32];
    const unsigned int head = 4 + (mh.crc ? 2 : 0) + side_size(&mh);
    uint32_t back;
    uint32_t bytes;
    if(head > mh.len || !walk_read(w, x, f, head))
      return U_BAD;
    main_data(f, &mh, &back, &bytes);
    if(bytes > back + (mh.len - head))
      return U_BAD;
    /* (only the header is sure: side information cut by a break can pass this check) */
    if(st->has_end)
    {
      const int64_t start = st->stream - (int64_t)back;
      u->link = start < st->data_end ? P_NOT : start == st->data_end ? P_FORM : P_NONE;
    }
  }
  u->status = U_OK;
  return U_OK;
}

static void mp3_take(cwalk_t *w, const uint64_t x, const cunit_t *u)
{
  mp3_state_t *st = &w->st.mp3;
  unsigned char h[192];
  mhead_t mh;
  if(x == 0 && u->hdr == 10)
  {
    st->tagged = 1;
    return;
  }
  if(u->hdr == 3)
  {
    if(u->last)
      st->ended = 1;
    return;
  }
  if(!walk_read(w, x, h, 4) || !mp3_head(h, &mh))
    return;
  if(st->params == 0)
  {
    /* the first frame: a Xing frame says how many follow */
    const size_t n = u->len < sizeof(h) ? (size_t)u->len : sizeof(h);
    unsigned int at;
    st->params = mh.params;
    st->rate = mh.rate;
    st->samples = mh.samples;
    if(walk_read(w, x, h, n) && (at = xing_at(h, n, &mh)) > 0)
    {
      if(memcmp(h + at, "VBRI", 4) == 0)
        st->frames_total = chain_be32(h + at + 14);
      else
      {
        const uint32_t flags = chain_be32(h + at + 4);
        unsigned int lame = at + 8;
        if(flags & 1)
        {
          st->frames_total = chain_be32(h + at + 8);
          lame += 4;
        }
        if(flags & 2)
          lame += 4;
        if(flags & 4)
          lame += 100;
        if(flags & 8)
          lame += 4;
        if(lame + 36 <= n && (memcmp(h + lame, "LAME", 4) == 0 || memcmp(h + lame, "Lavc", 4) == 0
              || memcmp(h + lame, "Lavf", 4) == 0 || memcmp(h + lame, "L3.9", 4) == 0))
        {
          st->lame = 1;
          st->music_crc = (uint16_t)(h[lame + 32] << 8 | h[lame + 33]);
        }
      }
      st->first_frame = x + u->len;
      return;
    }
    st->first_frame = x;
  }
  if(mh.layer == 3)
  {
    const unsigned int head = 4 + (mh.crc ? 2 : 0) + side_size(&mh);
    uint32_t back;
    uint32_t bytes;
    if(head <= mh.len && walk_read(w, x, h, head))
    {
      main_data(h, &mh, &back, &bytes);
      st->data_end = st->stream - (int64_t)back + bytes;
      st->stream += mh.len - head;
      st->has_end = 1;
    }
  }
  if(st->frames == 0)
  {
    st->bitrate = mh.bitrate_index;
    st->cbr = 1;
  }
  else if(mh.bitrate_index != st->bitrate)
    st->cbr = 0;
  st->frames++;
}

static size_t mp3_next(cwalk_t *w, const uint64_t x, const uint64_t len, ccand_t *v, const size_t max, const int skipping)
{
  const chain_ctx_t *cc = w->cc;
  const mp3_state_t *st = &w->st.mp3;
  size_t lo;
  size_t hi;
  size_t k;
  size_t n = 0;
  unsigned int pass;
  /* only a file whose end is known is joined: else its end looks like a break */
  if(skipping || (st->params != 0 && st->frames_total == 0))
    return 0;
  if(st->frames_total > 0 && st->frames >= st->frames_total)
    return 0;
  /* the frame due at x, the first of a run, that far into its block; and when the frame at
     x is this file's but cut short, the one after it */
  for(pass = 0; pass < 2; pass++)
  {
    const uint64_t y = pass == 0 ? x : x + len;
    if(pass == 1 && (len == 0 || st->params == 0))
      break;
    chain_lookup(cc, F_MP3, walk_res(w, y), &lo, &hi);
    for(k = lo; k < hi && n < max; k++)
    {
      uint32_t key;
      uint32_t info;
      const uint64_t at = chain_unit_at(cc, F_MP3, k, &key, &info);
      if(st->params == 0)
      {
        /* after the tag: the file's Xing frame */
        if(!(key & XING_FLAG))
          continue;
      }
      else if((key & XING_FLAG) || key != st->params || (st->cbr && st->frames > 8 && (info >> 16) != st->bitrate))
        continue;
      if(chain_claimed(cc, at, w->s))
        continue;
      v[n].at = at;
      v[n].lo = pass == 0 ? 0 : len;
      v[n].hi = v[n].lo;
      v[n].after_cut = pass;
      n++;
    }
  }
  return n;
}

static int mp3_complete(const cwalk_t *w)
{
  return w->st.mp3.ended;
}

static const char *mp3_ext(const cwalk_t *w)
{
  (void)w;
  return "mp3";
}

static void feed_arc(void *ctx, const unsigned char *p, const size_t n)
{
  uint16_t *crc = (uint16_t *)ctx;
  *crc = chain_crc16_arc(*crc, p, n);
}

static void mp3_describe(cwalk_t *w, const uint64_t end, const int complete, rebuild_file_t *f)
{
  const mp3_state_t *st = &w->st.mp3;
  if(st->rate == 0)
    return;
  f->start = 0;
  f->end = (double)st->frames * st->samples / st->rate;
  f->duration = (double)st->frames_total * st->samples / st->rate;
  f->parts_total = (unsigned int)st->frames_total;
  /* the LAME tag's CRC-16 of all the sound, from after the Xing frame to the last frame */
  if(complete && st->lame && st->first_frame > 0 && f->likely > 0)
  {
    uint64_t audio_end = end;
    unsigned char t[32];
    uint16_t crc = 0;
    if(end >= 128 && walk_read(w, end - 128, t, 3) && memcmp(t, "TAG", 3) == 0)
      audio_end -= 128;
    if(audio_end > st->first_frame && walk_feed(w, st->first_frame, audio_end - st->first_frame, feed_arc, &crc)
        && crc == st->music_crc)
    {
      f->proven += f->likely;
      f->likely = 0;
    }
  }
}

const cfmt_t chain_mp3 = {
  "mp3", REBUILD_MP3, 0, 0, 24, FRAME_MAX,
  mp3_scan, mp3_begin, mp3_unit, mp3_take, mp3_next, mp3_complete, mp3_ext, NULL, mp3_describe, P_NONE, 0, NULL
};
