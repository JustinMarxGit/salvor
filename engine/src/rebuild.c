/*
 * salvor-engine — Rebuild fragmented files: Matroska (MKV, WebM).
 * The method is in docs/research/rebuild-fragmented-files.md; this file follows its
 * steps: catalogue, runs, joins, rebuild, report.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define _FILE_OFFSET_BITS 64
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L   /* fseeko, ftello */
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "rebuild.h"

/* Larger Clusters aren't taken as Clusters (OBS's are about 1 s or 5 MB). */
#define MAX_CLUSTER (32u << 20)
/* How much is read at a time while cataloguing. */
#define CHUNK (8u << 20)
/* A file's header, up to its first Cluster, is looked for in its first MiB. */
#define HEADER_READ (1u << 20)
/* Timestamps are taken as milliseconds (TimestampScale 1000000, which every common muxer
   writes). A run's next Cluster comes at most RUN_GAP after the one before. The first
   whole Cluster after a cut one comes between TS_BEFORE before and TS_AFTER after it. */
#define RUN_GAP 30000
#define TS_BEFORE 3000
#define TS_AFTER 4000
/* A run joined to nothing, with no header of its own, is listed when it lasts this long. */
#define LONE_PIECE 10000

/* ---- CRC-32, as zlib computes it ---------------------------------------------------------- */

#define POLY 0xEDB88320u
static uint32_t crc_table[8][256];
static uint32_t x2n_table[32];
static int crc_ready = 0;

/* a times b, modulo the CRC polynomial (zlib's multmodp). */
static uint32_t multmodp(uint32_t a, uint32_t b)
{
  uint32_t m = (uint32_t)1 << 31;
  uint32_t p = 0;
  if(a == 0)
    return 0;
  for(;;)
  {
    if(a & m)
    {
      p ^= b;
      if((a & (m - 1)) == 0)
        break;
    }
    m >>= 1;
    b = (b & 1) ? (b >> 1) ^ POLY : b >> 1;
  }
  return p;
}

static void crc_init(void)
{
  unsigned int n;
  unsigned int k;
  uint32_t p;
  for(n = 0; n < 256; n++)
  {
    uint32_t c = n;
    for(k = 0; k < 8; k++)
      c = (c & 1) ? POLY ^ (c >> 1) : c >> 1;
    crc_table[0][n] = c;
  }
  for(n = 0; n < 256; n++)
    for(k = 1; k < 8; k++)
      crc_table[k][n] = (crc_table[k - 1][n] >> 8) ^ crc_table[0][crc_table[k - 1][n] & 0xFF];
  p = (uint32_t)1 << 30;
  x2n_table[0] = p;
  for(n = 1; n < 32; n++)
    x2n_table[n] = p = multmodp(p, p);
  crc_ready = 1;
}

/* x^(n * 2^k), modulo the polynomial. */
static uint32_t x2nmodp(uint64_t n, unsigned int k)
{
  uint32_t p = (uint32_t)1 << 31;
  while(n != 0)
  {
    if(n & 1)
      p = multmodp(x2n_table[k & 31], p);
    n >>= 1;
    k++;
  }
  return p;
}

/* What carries a CRC past len more bytes: combine(a, b, len) is multmodp(shift_op(len), a) ^ b. */
static uint32_t shift_op(const uint64_t len)
{
  if(!crc_ready)
    crc_init();
  return x2nmodp(len, 3);
}

uint32_t rebuild_crc32(uint32_t crc, const void *data, size_t len)
{
  const unsigned char *p = (const unsigned char *)data;
  if(!crc_ready)
    crc_init();
  crc = ~crc;
  while(len >= 8)
  {
    const uint32_t a = crc ^ ((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24);
    crc = crc_table[7][a & 0xFF] ^ crc_table[6][(a >> 8) & 0xFF] ^ crc_table[5][(a >> 16) & 0xFF] ^
      crc_table[4][a >> 24] ^ crc_table[3][p[4]] ^ crc_table[2][p[5]] ^ crc_table[1][p[6]] ^ crc_table[0][p[7]];
    p += 8;
    len -= 8;
  }
  while(len-- > 0)
    crc = crc_table[0][(crc ^ *p++) & 0xFF] ^ (crc >> 8);
  return ~crc;
}

uint32_t rebuild_crc32_combine(uint32_t crc1, uint32_t crc2, uint64_t len2)
{
  return multmodp(shift_op(len2), crc1) ^ crc2;
}

/* ---- EBML ---------------------------------------------------------------------------------- */

/* A size: its value, its length, and whether it is "unknown" (all ones). */
static int ebml_size(const unsigned char *p, const size_t avail, uint64_t *value, unsigned int *len, int *unknown)
{
  unsigned int n = 1;
  unsigned int mask = 0x80;
  unsigned int i;
  uint64_t v;
  int ones;
  if(avail == 0 || p[0] == 0)
    return -1;
  while((p[0] & mask) == 0)
  {
    mask >>= 1;
    n++;
  }
  if(n > avail)
    return -1;
  v = p[0] & (mask - 1);
  ones = (v == (uint64_t)(mask - 1));
  for(i = 1; i < n; i++)
  {
    v = (v << 8) | p[i];
    if(p[i] != 0xFF)
      ones = 0;
  }
  *value = v;
  *len = n;
  if(unknown != NULL)
    *unknown = ones;
  return 0;
}

/* An element ID, marker bits kept, as the specification writes them (0x1A45DFA3). */
static int ebml_id(const unsigned char *p, const size_t avail, uint32_t *id, unsigned int *len)
{
  unsigned int n;
  unsigned int i;
  if(avail == 0)
    return -1;
  if(p[0] & 0x80)
    n = 1;
  else if(p[0] & 0x40)
    n = 2;
  else if(p[0] & 0x20)
    n = 3;
  else if(p[0] & 0x10)
    n = 4;
  else
    return -1;
  if(n > avail)
    return -1;
  *id = 0;
  for(i = 0; i < n; i++)
    *id = (*id << 8) | p[i];
  *len = n;
  return 0;
}

static uint64_t be_uint(const unsigned char *p, const unsigned int n)
{
  uint64_t v = 0;
  unsigned int i;
  for(i = 0; i < n; i++)
    v = (v << 8) | p[i];
  return v;
}

static void put_be(unsigned char *p, uint64_t v, const unsigned int n)
{
  unsigned int i;
  for(i = n; i-- > 0; )
  {
    p[i] = (unsigned char)(v & 0xFF);
    v >>= 8;
  }
}

#define ID_EBML 0x1A45DFA3u
#define ID_DOCTYPE 0x4282u
#define ID_SEGMENT 0x18538067u
#define ID_SEEKHEAD 0x114D9B74u
#define ID_INFO 0x1549A966u
#define ID_TIMESCALE 0x2AD7B1u
#define ID_DURATION 0x4489u
#define ID_DATE 0x4461u
#define ID_TRACKS 0x1654AE6Bu
#define ID_CUES 0x1C53BB6Bu
#define ID_TAGS 0x1254C367u
#define ID_CHAPTERS 0x1043A770u
#define ID_ATTACHMENTS 0x1941A469u
#define ID_CLUSTER 0x1F43B675u
#define ID_TIMESTAMP 0xE7u
#define ID_CRC 0xBFu
#define ID_SIMPLEBLOCK 0xA3u
#define ID_BLOCKGROUP 0xA0u
#define ID_VOID 0xECu

/* ---- reading ------------------------------------------------------------------------------ */

typedef struct
{
  rebuild_read_t read;
  void *source;
  uint64_t size;
} reader_t;

/* n bytes at offset, fewer at the end of the source: the count read, or -1. */
static int read_at(const reader_t *r, void *buffer, const unsigned int n, const uint64_t offset)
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

static unsigned char *room_for(buf_t *b, const size_t n)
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
static uint64_t mod_of(const int64_t x, const uint64_t m)
{
  const int64_t r = x % (int64_t)m;
  return (uint64_t)(r < 0 ? r + (int64_t)m : r);
}

/* ---- the catalogue ---------------------------------------------------------------------------- */

/* A Cluster, where it is on the disk. */
typedef struct
{
  uint64_t off;
  uint32_t len;       /* the whole Cluster: ID, size and contents */
  uint16_t body;      /* where its CRC-32 starts counting, from off (after the CRC element) */
  uint16_t first;     /* where its children start, from off */
  uint32_t crc;
  uint8_t has_crc;
  uint8_t whole;      /* its CRC-32 (or, without one, its structure) checks out where it lies */
  uint8_t end;        /* not a Cluster: the file's index (Cues), which comes after its last one */
  int64_t ts;
  int64_t last;       /* the latest moment in it, when whole */
} unit_t;

/* A file's header: everything before its first Cluster. */
typedef struct
{
  uint64_t first_cluster;
  unsigned char *bytes;
  size_t size;
  int webm;
  double timescale;       /* nanoseconds per timestamp unit */
  double duration;        /* in timestamp units, or -1 */
  size_t duration_at;     /* where the Duration's value is in bytes, or 0 */
  unsigned int duration_len;
  time_t date;
  size_t segment_at;      /* the Segment's ID */
  size_t children_at;     /* the Segment's first child */
  uint64_t tracks;        /* a hash of the Tracks element */
  size_t blank_at[8];     /* SeekHead and Cues: they point at places that aren't there */
  size_t blank_len[8];
  unsigned int blanks;
  int reference;          /* from a reference file */
} header_t;

typedef struct
{
  unit_t *units;
  size_t count;
  size_t room;
  header_t *headers;
  size_t header_count;
  size_t header_room;
  int stopped;
  int no_memory;
} catalogue_t;

static int add_unit(catalogue_t *cat, const unit_t *u)
{
  if(cat->count == cat->room)
  {
    const size_t room = cat->room == 0 ? 4096 : cat->room * 2;
    unit_t *units = realloc(cat->units, room * sizeof(*units));
    if(units == NULL)
    {
      cat->no_memory = 1;
      return -1;
    }
    cat->units = units;
    cat->room = room;
  }
  cat->units[cat->count++] = *u;
  return 0;
}

/* A Cluster's start: 0 when it looks like one (its ID, a known size, then its CRC-32
   and timestamp, or just its timestamp, as ffmpeg and mkvmerge write them). */
static int cluster_head(const unsigned char *p, const size_t avail, unit_t *u)
{
  uint64_t size;
  uint64_t tsize;
  unsigned int vlen;
  unsigned int tlen;
  unsigned int at;
  int unknown;
  memset(u, 0, sizeof(*u));
  if(avail < 8 || p[0] != 0x1F || p[1] != 0x43 || p[2] != 0xB6 || p[3] != 0x75)
    return -1;
  if(ebml_size(p + 4, avail - 4, &size, &vlen, &unknown) < 0 || unknown || size < 4 || size > MAX_CLUSTER)
    return -1;
  at = 4 + vlen;
  u->len = (uint32_t)(at + size);
  u->first = (uint16_t)at;
  if(avail >= at + 6 && p[at] == 0xBF && p[at + 1] == 0x84)
  {
    u->has_crc = 1;
    u->crc = (uint32_t)p[at + 2] | (uint32_t)p[at + 3] << 8 | (uint32_t)p[at + 4] << 16 | (uint32_t)p[at + 5] << 24;
    at += 6;
  }
  u->body = (uint16_t)at;
  if(avail < at + 2 || p[at] != ID_TIMESTAMP)
    return -1;
  if(ebml_size(p + at + 1, avail - at - 1, &tsize, &tlen, NULL) < 0 || tsize < 1 || tsize > 8 ||
      at + 1 + tlen + tsize > avail || at + 1 + tlen + tsize > u->len)
    return -1;
  u->ts = (int64_t)be_uint(p + at + 1 + tlen, (unsigned int)tsize);
  u->last = u->ts;
  return 0;
}

/* A Cluster's bytes from two places: its first h bytes from head, the rest from tail. */
typedef struct
{
  const unsigned char *head;
  size_t h;
  const unsigned char *tail;
  size_t len;
} split_t;

static void split_copy(const split_t *s, size_t at, unsigned char *out, const size_t n)
{
  size_t i;
  for(i = 0; i < n; i++, at++)
    out[i] = at < s->h ? s->head[at] : s->tail[at - s->h];
}

/* Whether the element at "at" is one a Cluster can hold, with a size that fits in it;
   where the next one starts goes in *next. A SimpleBlock must be for track 1 to 63. */
static int child_ok(const split_t *s, const size_t at, size_t *next)
{
  unsigned char b[16];
  const size_t n = s->len - at < sizeof(b) ? s->len - at : sizeof(b);
  uint32_t id;
  uint64_t size;
  unsigned int ilen;
  unsigned int slen;
  int unknown;
  split_copy(s, at, b, n);
  if(ebml_id(b, n, &id, &ilen) < 0 || ebml_size(b + ilen, n - ilen, &size, &slen, &unknown) < 0 || unknown)
    return 0;
  switch(id)
  {
    case ID_TIMESTAMP: case ID_CRC: case ID_VOID: case ID_BLOCKGROUP:
    case 0xA7: case 0xAB: case 0xAF: case 0x5854:
      break;
    case ID_SIMPLEBLOCK:
      if(size < 4 || ilen + slen >= n || b[ilen + slen] < 0x81 || b[ilen + slen] > 0xBF)
        return 0;
      break;
    default:
      return 0;
  }
  if(size > s->len - at - ilen - slen)
    return 0;
  *next = at + ilen + slen + (size_t)size;
  return 1;
}

/* Whether a Cluster's children, from "at", fill it exactly. Used where there is no CRC-32. */
static int children_fit(const split_t *s, size_t at)
{
  while(at < s->len)
    if(!child_ok(s, at, &at))
      return 0;
  return at == s->len;
}

/* How far into a cut Cluster, read from where it starts, it can still be its own: its
   children, parsed from its start, stop making sense soon after the place it was cut. */
static size_t cut_by(const unsigned char *bytes, const size_t avail, const unit_t *u)
{
  const split_t s = { bytes, avail, NULL, avail };
  size_t at = u->first;
  while(at < avail)
  {
    size_t next;
    if(!child_ok(&s, at, &next))
      return at + 12 < avail ? at + 12 : avail;
    at = next;
  }
  return avail;
}

/* The latest moment in a whole Cluster: its timestamp plus its blocks' own offsets. */
static int64_t cluster_end(const unsigned char *p, const unit_t *u)
{
  int64_t latest = u->ts;
  size_t at = u->first;
  while(at < u->len)
  {
    uint32_t id;
    uint64_t size;
    unsigned int ilen;
    unsigned int slen;
    int unknown;
    if(ebml_id(p + at, u->len - at, &id, &ilen) < 0 ||
        ebml_size(p + at + ilen, u->len - at - ilen, &size, &slen, &unknown) < 0 || unknown ||
        size > u->len - at - ilen - slen)
      break;
    if(id == ID_SIMPLEBLOCK && size >= 4)
    {
      const unsigned char *block = p + at + ilen + slen;
      uint64_t track;
      unsigned int tlen;
      if(ebml_size(block, (size_t)size, &track, &tlen, NULL) == 0 && tlen + 2 <= size)
      {
        const int16_t rel = (int16_t)((block[tlen] << 8) | block[tlen + 1]);
        if(u->ts + rel > latest)
          latest = u->ts + rel;
      }
    }
    at += ilen + slen + (size_t)size;
  }
  return latest;
}

static uint64_t fnv1a(const unsigned char *p, size_t n)
{
  uint64_t h = 1469598103934665603ULL;
  while(n-- > 0)
  {
    h ^= *p++;
    h *= 1099511628211ULL;
  }
  return h;
}

/* The Info element's values a rebuilt file needs. */
static int parse_info(const unsigned char *p, size_t c, const size_t cend, header_t *h)
{
  while(c < cend)
  {
    uint32_t cid;
    uint64_t vsize;
    unsigned int cilen;
    unsigned int cslen;
    int unknown;
    const unsigned char *v;
    if(ebml_id(p + c, cend - c, &cid, &cilen) < 0 || ebml_size(p + c + cilen, cend - c - cilen, &vsize, &cslen, &unknown) < 0 ||
        unknown || vsize > cend - c - cilen - cslen)
      return -1;
    v = p + c + cilen + cslen;
    if(cid == ID_TIMESCALE && vsize >= 1 && vsize <= 8)
      h->timescale = (double)be_uint(v, (unsigned int)vsize);
    else if(cid == ID_DURATION && (vsize == 4 || vsize == 8))
    {
      h->duration_at = c + cilen + cslen;
      h->duration_len = (unsigned int)vsize;
      if(vsize == 4)
      {
        const uint32_t bits = (uint32_t)be_uint(v, 4);
        float f;
        memcpy(&f, &bits, 4);
        h->duration = f;
      }
      else
      {
        const uint64_t bits = be_uint(v, 8);
        double d;
        memcpy(&d, &bits, 8);
        h->duration = d;
      }
    }
    else if(cid == ID_DATE && vsize == 8)
    {
      /* Nanoseconds since 2001-01-01, UTC. */
      const int64_t ns = (int64_t)be_uint(v, 8);
      h->date = (time_t)(978307200 + ns / 1000000000);
    }
    c += cilen + cslen + (size_t)vsize;
  }
  return 0;
}

/* A Matroska header at p (avail bytes read from the disk at off): 0 when its Segment's
   children lead to a Cluster within what was read. */
static int parse_header(const unsigned char *p, const size_t avail, const uint64_t off, header_t *h)
{
  uint64_t size;
  uint32_t id;
  unsigned int ilen;
  unsigned int slen;
  size_t at;
  size_t end;
  int unknown;
  int doctype = 0;
  memset(h, 0, sizeof(*h));
  h->timescale = 1000000.0;
  h->duration = -1;
  if(ebml_id(p, avail, &id, &ilen) < 0 || id != ID_EBML ||
      ebml_size(p + ilen, avail - ilen, &size, &slen, &unknown) < 0 || unknown || size > 4096 ||
      ilen + slen + size > avail)
    return -1;
  /* The DocType: matroska or webm. */
  at = ilen + slen;
  end = at + (size_t)size;
  while(at < end)
  {
    uint64_t csize;
    unsigned int cilen;
    unsigned int cslen;
    if(ebml_id(p + at, end - at, &id, &cilen) < 0 || ebml_size(p + at + cilen, end - at - cilen, &csize, &cslen, &unknown) < 0 ||
        unknown || csize > end - at - cilen - cslen)
      return -1;
    if(id == ID_DOCTYPE)
    {
      const char *value = (const char *)p + at + cilen + cslen;
      if(csize == 8 && memcmp(value, "matroska", 8) == 0)
        doctype = 1;
      else if(csize == 4 && memcmp(value, "webm", 4) == 0)
      {
        doctype = 1;
        h->webm = 1;
      }
    }
    at += cilen + cslen + (size_t)csize;
  }
  if(!doctype)
    return -1;
  /* The Segment, then its children up to the first Cluster. */
  if(ebml_id(p + at, avail - at, &id, &ilen) < 0 || id != ID_SEGMENT ||
      ebml_size(p + at + ilen, avail - at - ilen, &size, &slen, &unknown) < 0)
    return -1;
  h->segment_at = at;
  at += ilen + slen;
  h->children_at = at;
  while(at < avail)
  {
    uint64_t csize;
    if(ebml_id(p + at, avail - at, &id, &ilen) < 0)
      return -1;
    if(id == ID_CLUSTER)
    {
      h->first_cluster = off + at;
      h->size = at;
      h->bytes = malloc(at);
      if(h->bytes == NULL)
        return -1;
      memcpy(h->bytes, p, at);
      return 0;
    }
    if(ebml_size(p + at + ilen, avail - at - ilen, &csize, &slen, &unknown) < 0 || unknown ||
        csize > avail - at - ilen - slen)
      return -1;
    if(id == ID_INFO && parse_info(p, at + ilen + slen, at + ilen + slen + (size_t)csize, h) < 0)
      return -1;
    if(id == ID_TRACKS)
      h->tracks = fnv1a(p + at + ilen + slen, (size_t)csize);
    else if((id == ID_SEEKHEAD || id == ID_CUES) && h->blanks < 8)
    {
      h->blank_at[h->blanks] = at;
      h->blank_len[h->blanks] = ilen + slen + (size_t)csize;
      h->blanks++;
    }
    at += ilen + slen + (size_t)csize;
  }
  return -1;
}

static int add_header(catalogue_t *cat, header_t *h)
{
  if(cat->header_count == cat->header_room)
  {
    const size_t room = cat->header_room == 0 ? 16 : cat->header_room * 2;
    header_t *headers = realloc(cat->headers, room * sizeof(*headers));
    if(headers == NULL)
    {
      free(h->bytes);
      cat->no_memory = 1;
      return -1;
    }
    cat->headers = headers;
    cat->header_room = room;
  }
  cat->headers[cat->header_count++] = *h;
  return 0;
}

/* Whether a Cluster is whole where it lies: its CRC-32 matches, or, without one, its
   children fill it exactly. */
static int cluster_ok(const unsigned char *bytes, const unit_t *u)
{
  if(u->has_crc)
    return rebuild_crc32(0, bytes + u->body, u->len - u->body) == u->crc;
  {
    const split_t s = { bytes, u->len, NULL, u->len };
    return children_fit(&s, u->first);
  }
}

/* Reads the ranges and notes every Cluster and header in them. done counts the bytes read
   for progress, out of total. */
static void catalogue_ranges(catalogue_t *cat, const reader_t *r, const rebuild_range_t *ranges, const unsigned int count,
    const rebuild_out_t *out, uint64_t *done, const uint64_t total)
{
  unsigned char *buf = malloc(CHUNK);
  unsigned char *head = malloc(HEADER_READ);
  buf_t spare = { NULL, 0 };
  unsigned int i;
  if(buf == NULL || head == NULL)
  {
    cat->no_memory = 1;
    free(buf);
    free(head);
    return;
  }
  for(i = 0; i < count && !cat->stopped && !cat->no_memory; i++)
  {
    uint64_t pos = ranges[i].start;
    const uint64_t end = ranges[i].end + 1 < r->size ? ranges[i].end + 1 : r->size;
    while(pos + 4 <= end && !cat->no_memory)
    {
      const unsigned int want = end - pos < CHUNK ? (unsigned int)(end - pos) : CHUNK;
      uint64_t next;
      size_t k;
      int got;
      if(out != NULL && out->stop != NULL && out->stop(out->ctx))
      {
        cat->stopped = 1;
        break;
      }
      got = read_at(r, buf, want, pos);
      if(got < 4)
      {
        /* Unreadable: what's there can't be part of anything rebuilt. */
        *done += want;
        pos += want;
        continue;
      }
      /* A signature that starts in the last three bytes is looked at with the next chunk. */
      next = pos + (uint64_t)got >= end ? end : pos + (uint64_t)got - 3;
      for(k = 0; k + 4 <= (size_t)got; )
      {
        const unsigned char *p = buf + k;
        if(p[0] == 0x1F && p[1] == 0x43 && p[2] == 0xB6 && p[3] == 0x75)
        {
          unit_t u;
          unsigned char small[48];
          const unsigned char *at = p;
          size_t avail = (size_t)got - k;
          if(avail < sizeof(small))
          {
            const int n = read_at(r, small, sizeof(small), pos + k);
            at = small;
            avail = n > 0 ? (size_t)n : 0;
          }
          if(cluster_head(at, avail, &u) == 0)
          {
            const unsigned char *bytes = NULL;
            u.off = pos + k;
            if(u.off + u.len <= end)
            {
              if(k + u.len <= (size_t)got)
                bytes = p;
              else
              {
                unsigned char *s = room_for(&spare, u.len);
                if(s != NULL && read_at(r, s, u.len, u.off) == (int)u.len)
                  bytes = s;
              }
            }
            if(bytes != NULL && cluster_ok(bytes, &u))
            {
              u.whole = 1;
              u.last = cluster_end(bytes, &u);
            }
            if(add_unit(cat, &u) < 0)
              break;
            if(u.whole)
            {
              if(k + u.len <= (size_t)got)
              {
                k += u.len;
                continue;
              }
              next = u.off + u.len;
              break;
            }
          }
          k++;
          continue;
        }
        if(p[0] == 0x1C && p[1] == 0x53 && p[2] == 0xBB && p[3] == 0x6B && (size_t)got - k >= 16)
        {
          /* The index at a file's end: a cut last Cluster can be joined to it. */
          uint64_t size;
          unsigned int vlen;
          int unknown;
          if(ebml_size(p + 4, (size_t)got - k - 4, &size, &vlen, &unknown) == 0 && !unknown && p[4 + vlen] == 0xBB)
          {
            unit_t u;
            memset(&u, 0, sizeof(u));
            u.off = pos + k;
            u.end = 1;
            if(add_unit(cat, &u) < 0)
              break;
          }
        }
        if(p[0] == 0x1A && p[1] == 0x45 && p[2] == 0xDF && p[3] == 0xA3)
        {
          header_t h;
          const int n = read_at(r, head, HEADER_READ, pos + k);
          if(n > 0 && parse_header(head, (size_t)n, pos + k, &h) == 0 && add_header(cat, &h) < 0)
            break;
        }
        k++;
      }
      *done += next - pos;
      pos = next;
      if(out != NULL && out->progress != NULL)
        out->progress(out->ctx, "rebuild", *done, total);
    }
  }
  free(buf);
  free(head);
  free(spare.p);
}

static int by_offset(const void *x, const void *y)
{
  const unit_t *a = (const unit_t *)x;
  const unit_t *b = (const unit_t *)y;
  return a->off < b->off ? -1 : a->off > b->off ? 1 : 0;
}

static int by_number(const void *x, const void *y)
{
  const uint64_t a = *(const uint64_t *)x;
  const uint64_t b = *(const uint64_t *)y;
  return a < b ? -1 : a > b ? 1 : 0;
}

/* ---- runs ----------------------------------------------------------------------------------- */

typedef struct
{
  size_t first;      /* its whole Clusters: units[first .. first + count - 1] */
  size_t count;      /* none for a header whose first Cluster was cut */
  long tail;         /* the cut Cluster right after them, or -1 */
  long header;       /* the header whose first Cluster starts it, or -1 */
  long pred;
  long succ;
  int join;          /* how succ was joined: 1 proven, 2 likely */
  uint64_t split;    /* a join across the cut Cluster: how much of it is in this run */
  int terminal;      /* not Clusters but a file's index: the rest of its last Cluster comes before it */
} run_t;

typedef struct
{
  const unit_t *units;
  size_t unit_count;
  run_t *runs;
  size_t count;
} runs_t;

static uint64_t run_start(const runs_t *rs, const run_t *run)
{
  return rs->units[run->first].off;
}

static uint64_t run_end(const runs_t *rs, const run_t *run)
{
  if(run->count == 0)
    return rs->units[run->first].off;
  return rs->units[run->first + run->count - 1].off + rs->units[run->first + run->count - 1].len;
}

static const unit_t *last_whole(const runs_t *rs, const run_t *run)
{
  return &rs->units[run->first + run->count - 1];
}

/* Whole Clusters one after another on the disk, and in time, form runs. A cut Cluster
   right after a run is its tail. Any other cut Cluster is a run of its own with only
   that Cluster (a piece that holds the end of one Cluster and the start of the next),
   and so is a file's index that isn't right after a run. */
static int make_runs(runs_t *rs, const unit_t *units, const size_t count)
{
  size_t room = 0;
  size_t i;
  long current = -1;
  rs->units = units;
  rs->unit_count = count;
  rs->runs = NULL;
  rs->count = 0;
  for(i = 0; i < count; i++)
  {
    const unit_t *u = &units[i];
    run_t *run = current >= 0 ? &rs->runs[current] : NULL;
    const int follows = run != NULL && run->tail < 0 && run->count > 0 && u->off == run_end(rs, run);
    if(u->end)
    {
      /* The index right after a run: the file ended there. */
      if(follows)
        continue;
    }
    else if(!u->whole)
    {
      if(follows)
      {
        run->tail = (long)i;
        continue;
      }
    }
    else if(follows && u->ts >= last_whole(rs, run)->ts && u->ts - last_whole(rs, run)->ts <= RUN_GAP)
    {
      run->count++;
      continue;
    }
    if(rs->count == room)
    {
      run_t *more;
      room = room == 0 ? 1024 : room * 2;
      more = realloc(rs->runs, room * sizeof(*more));
      if(more == NULL)
        return -1;
      rs->runs = more;
    }
    run = &rs->runs[rs->count];
    memset(run, 0, sizeof(*run));
    run->first = i;
    run->count = u->whole ? 1 : 0;
    run->tail = u->whole || u->end ? -1 : (long)i;
    run->terminal = u->end;
    run->header = run->pred = run->succ = -1;
    current = (long)rs->count++;
  }
  return 0;
}

/* ---- joins ---------------------------------------------------------------------------------- */

typedef struct
{
  long a;
  long b;
  int kind;          /* 1 proven, 2 likely */
  uint64_t split;
} join_t;

typedef struct
{
  join_t *joins;
  size_t count;
  size_t room;
} joins_t;

static int add_join(joins_t *j, const long a, const long b, const int kind, const uint64_t split)
{
  if(j->count == j->room)
  {
    const size_t room = j->room == 0 ? 256 : j->room * 2;
    join_t *more = realloc(j->joins, room * sizeof(*more));
    if(more == NULL)
      return -1;
    j->joins = more;
    j->room = room;
  }
  j->joins[j->count].a = a;
  j->joins[j->count].b = b;
  j->joins[j->count].kind = kind;
  j->joins[j->count].split = split;
  j->count++;
  return 0;
}

/* The CRC-32 of the bytes just before a run's first Cluster, for each length the rest of
   a cut Cluster could have there: t0, t0 + block, ... (the rest starts at a block). */
typedef struct
{
  int state;         /* 0 not worked out yet, 1 ready, -1 nothing to compare */
  uint64_t t0;
  size_t n;
  uint32_t *crc;
} suffix_t;

/* A run's first Cluster, by time, for finding what could follow a Cluster. */
typedef struct
{
  int64_t ts;
  size_t run;
} start_t;

/* A cut Cluster at the end of a run, by time. */
typedef struct
{
  int64_t ts;
  uint32_t len;
} cut_t;

static int by_start(const void *x, const void *y)
{
  const start_t *a = (const start_t *)x;
  const start_t *b = (const start_t *)y;
  return a->ts < b->ts ? -1 : a->ts > b->ts ? 1 : 0;
}

static int by_cut(const void *x, const void *y)
{
  const cut_t *a = (const cut_t *)x;
  const cut_t *b = (const cut_t *)y;
  return a->ts < b->ts ? -1 : a->ts > b->ts ? 1 : 0;
}

/* The first item of a sorted array (whose items start with their time) at ts or later. */
static size_t first_from(const void *items, const size_t count, const size_t size, const int64_t ts)
{
  size_t lo = 0;
  size_t hi = count;
  while(lo < hi)
  {
    const size_t mid = (lo + hi) / 2;
    if(*(const int64_t *)(const void *)((const char *)items + mid * size) < ts)
      lo = mid + 1;
    else
      hi = mid;
  }
  return lo;
}

typedef struct
{
  const reader_t *disk;
  runs_t *rs;
  unsigned int block;
  uint64_t origin;
  const cut_t *cuts;
  size_t cut_count;
  uint32_t max_cut;
  suffix_t *suffix;
  buf_t buf;
} joiner_t;

static const suffix_t *suffix_of(joiner_t *j, const size_t b)
{
  suffix_t *s = &j->suffix[b];
  const run_t *run = &j->rs->runs[b];
  const uint64_t at = run_start(j->rs, run);
  const int64_t ts = j->rs->units[run->first].ts;
  const uint64_t r = mod_of((int64_t)at - (int64_t)j->origin, j->block);
  uint64_t tmax = 0;
  uint64_t total;
  uint32_t op;
  uint32_t op_block;
  size_t i;
  unsigned char *bytes;
  if(s->state != 0)
    return s;
  s->state = -1;
  /* As far back as the longest cut Cluster that this run could follow (any, before an index). */
  if(run->terminal)
    tmax = j->max_cut;
  else
    for(i = first_from(j->cuts, j->cut_count, sizeof(*j->cuts), ts - TS_AFTER);
        i < j->cut_count && j->cuts[i].ts <= ts + TS_BEFORE; i++)
      if(j->cuts[i].len > tmax)
        tmax = j->cuts[i].len;
  if(tmax > at)
    tmax = at;
  s->t0 = r == 0 ? j->block : r;
  if(tmax < s->t0)
    return s;
  s->n = (size_t)((tmax - s->t0) / j->block + 1);
  total = s->t0 + (uint64_t)(s->n - 1) * j->block;
  s->crc = malloc(s->n * sizeof(*s->crc));
  bytes = room_for(&j->buf, (size_t)total);
  if(s->crc == NULL || bytes == NULL || read_at(j->disk, bytes, (unsigned int)total, at - total) != (int)total)
  {
    free(s->crc);
    s->crc = NULL;
    return s;
  }
  s->crc[0] = rebuild_crc32(0, bytes + total - s->t0, (size_t)s->t0);
  op = shift_op(s->t0);
  op_block = shift_op(j->block);
  for(i = 1; i < s->n; i++)
  {
    const uint64_t t = s->t0 + (uint64_t)(i - 1) * j->block;
    const uint32_t piece = rebuild_crc32(0, bytes + total - t - j->block, j->block);
    s->crc[i] = multmodp(op, piece) ^ s->crc[i - 1];
    op = multmodp(op, op_block);
  }
  s->state = 1;
  return s;
}

/* Whether a whole Cluster lies in [from, to): then the rest of a cut Cluster isn't there. */
static int holds_whole(const runs_t *rs, const uint64_t from, const uint64_t to)
{
  size_t lo = 0;
  size_t hi = rs->unit_count;
  while(lo < hi)
  {
    const size_t mid = (lo + hi) / 2;
    if(rs->units[mid].off < to)
      lo = mid + 1;
    else
      hi = mid;
  }
  while(lo-- > 0)
  {
    const unit_t *u = &rs->units[lo];
    if(u->whole)
      return u->off + u->len > from;
    if(u->off < from)
      return 0;
  }
  return 0;
}

/* The CRC-proven place a cut Cluster c was cut, when the rest of it lies just before run
   b; 0 when there's none. hs are the places it could have been cut, and shifted the CRC
   of its contents up to each, carried past what would follow it. */
static uint64_t crc_split(joiner_t *j, const size_t b, const unit_t *c, const uint64_t *hs, const uint32_t *shifted,
    const size_t nc)
{
  const suffix_t *s = suffix_of(j, b);
  size_t k;
  if(s->state != 1)
    return 0;
  for(k = 0; k < nc; k++)
  {
    const uint64_t t = c->len - hs[k];
    if(t < s->t0 || (t - s->t0) % j->block != 0 || (t - s->t0) / j->block >= s->n)
      continue;
    if((shifted[k] ^ s->crc[(t - s->t0) / j->block]) == c->crc)
      return hs[k];
  }
  return 0;
}

static int stopping(const rebuild_out_t *out)
{
  return out != NULL && out->stop != NULL && out->stop(out->ctx);
}

/* Each cut Cluster at the end of a run, and each run that ends cleanly on a block
   boundary, against the runs that could follow it. */
static int find_joins(joiner_t *j, joins_t *joins, const rebuild_out_t *out, rebuild_stats_t *stats)
{
  runs_t *rs = j->rs;
  const unit_t *units = rs->units;
  start_t *starts = malloc((rs->count + 1) * sizeof(*starts));
  size_t *terminals = malloc((rs->count + 1) * sizeof(*terminals));
  size_t terminal_count = 0;
  cut_t *cuts = malloc((rs->count + 1) * sizeof(*cuts));
  uint64_t *hs = malloc((MAX_CLUSTER / 512 + 2) * sizeof(*hs));
  uint32_t *shifted = malloc((MAX_CLUSTER / 512 + 2) * sizeof(*shifted));
  buf_t head = { NULL, 0 };
  buf_t tail = { NULL, 0 };
  size_t start_count = 0;
  size_t a;
  int result = 0;
  j->cut_count = 0;
  j->suffix = calloc(rs->count + 1, sizeof(*j->suffix));
  if(starts == NULL || terminals == NULL || cuts == NULL || hs == NULL || shifted == NULL || j->suffix == NULL)
  {
    result = -1;
    goto done;
  }
  for(a = 0; a < rs->count; a++)
  {
    const run_t *run = &rs->runs[a];
    if(!run->terminal && run->header < 0)
    {
      starts[start_count].ts = units[run->first].ts;
      starts[start_count].run = a;
      start_count++;
    }
    if(run->terminal)
      terminals[terminal_count++] = a;
    if(run->tail >= 0)
    {
      cuts[j->cut_count].ts = units[run->tail].ts;
      cuts[j->cut_count].len = units[run->tail].len;
      if(units[run->tail].len > j->max_cut)
        j->max_cut = units[run->tail].len;
      j->cut_count++;
    }
  }
  qsort(starts, start_count, sizeof(*starts), by_start);
  qsort(cuts, j->cut_count, sizeof(*cuts), by_cut);
  j->cuts = cuts;

  for(a = 0; a < rs->count && result == 0; a++)
  {
    const run_t *ra = &rs->runs[a];
    size_t i;
    if((a & 63) == 0)
    {
      if(stopping(out))
      {
        stats->stopped = 1;
        break;
      }
      if(out != NULL && out->progress != NULL)
        out->progress(out->ctx, "joining", a, rs->count);
    }
    if(ra->tail >= 0)
    {
      const unit_t *c = &units[ra->tail];
      unsigned char *bytes = room_for(&head, c->len);
      const int got = bytes != NULL ? read_at(j->disk, bytes, c->len, c->off) : -1;
      size_t limit;
      size_t nc = 0;
      size_t fits = 0;
      long only_b = -1;
      uint64_t only_split = 0;
      uint64_t h;
      int proven = 0;
      if(bytes == NULL)
      {
        result = -1;
        break;
      }
      if(got <= (int)c->body)
        continue;
      /* Where it could have been cut: a block boundary after its timestamp, before the
         point where its own children stop making sense. */
      limit = cut_by(bytes, (size_t)got, c);
      if(limit > c->len - 1)
        limit = c->len - 1;
      for(h = c->body + 1 + mod_of((int64_t)j->origin - (int64_t)(c->off + c->body + 1), j->block); h <= limit; h += j->block)
        hs[nc++] = h;
      if(c->has_crc)
      {
        uint32_t crc = 0;
        uint64_t from = c->body;
        for(i = 0; i < nc; i++)
        {
          crc = rebuild_crc32(crc, bytes + from, (size_t)(hs[i] - from));
          from = hs[i];
          shifted[i] = multmodp(shift_op(c->len - hs[i]), crc);
        }
      }
      for(i = first_from(starts, start_count, sizeof(*starts), c->ts - TS_BEFORE);
          i < start_count && starts[i].ts <= c->ts + TS_AFTER && nc > 0; i++)
      {
        const size_t b = starts[i].run;
        const uint64_t bo = run_start(rs, &rs->runs[b]);
        size_t k;
        if(b == a || mod_of((int64_t)bo - (int64_t)(c->off + c->len), j->block) != 0)
          continue;
        if(c->has_crc)
        {
          const uint64_t split = crc_split(j, b, c, hs, shifted, nc);
          if(split > 0)
          {
            proven = 1;
            if(add_join(joins, (long)a, (long)b, 1, split) < 0)
              result = -1;
          }
        }
        else
        {
          /* No CRC-32: a block boundary where both parts' children fit together, and
             only when just one run has one. */
          const uint64_t tail_len = bo < c->len ? bo : c->len;
          unsigned char *rest = room_for(&tail, (size_t)tail_len);
          if(rest == NULL || read_at(j->disk, rest, (unsigned int)tail_len, bo - tail_len) != (int)tail_len)
            continue;
          /* A cut inside a frame's data fits at every block boundary in it; which one
             was the real cut can't be told without a checksum. The last one is taken:
             at worst, part of one frame is wrong. */
          int fit = 0;
          for(k = 0; k < nc; k++)
          {
            const uint64_t t = c->len - hs[k];
            split_t sp;
            if(t > tail_len)
              continue;
            sp.head = bytes;
            sp.h = (size_t)hs[k];
            sp.tail = rest + (tail_len - t);
            sp.len = c->len;
            if(children_fit(&sp, c->first) && !holds_whole(rs, bo - t, bo))
            {
              fit = 1;
              only_split = hs[k];
            }
          }
          if(fit)
          {
            fits++;
            only_b = (long)b;
          }
        }
      }
      /* Nothing follows it in time: it may have been the file's last Cluster, cut
         before the file's index. */
      for(i = 0; i < terminal_count && c->has_crc && !proven && nc > 0; i++)
      {
        const size_t b = terminals[i];
        uint64_t split;
        if(mod_of((int64_t)run_start(rs, &rs->runs[b]) - (int64_t)(c->off + c->len), j->block) != 0)
          continue;
        split = crc_split(j, b, c, hs, shifted, nc);
        if(split > 0)
        {
          proven = 1;
          if(add_join(joins, (long)a, (long)b, 1, split) < 0)
            result = -1;
        }
      }
      if(!c->has_crc && fits == 1 && add_join(joins, (long)a, only_b, 2, only_split) < 0)
        result = -1;
    }
    else if(ra->count > 0 && mod_of((int64_t)run_end(rs, ra) - (int64_t)j->origin, j->block) == 0)
    {
      /* It ends with a whole Cluster on a block boundary. Unless the file's own end
         follows (its index or tags), its next Cluster starts a block somewhere else,
         a moment later: taken only when exactly one run does. */
      const unit_t *last = last_whole(rs, ra);
      unsigned char id[4];
      size_t found = 0;
      long only_b = -1;
      if(read_at(j->disk, id, 4, run_end(rs, ra)) == 4)
      {
        const uint32_t v = (uint32_t)be_uint(id, 4);
        if(v == ID_CUES || v == ID_TAGS || v == ID_CHAPTERS || v == ID_ATTACHMENTS || v == ID_SEEKHEAD)
          continue;
      }
      for(i = first_from(starts, start_count, sizeof(*starts), last->ts + 1);
          i < start_count && starts[i].ts <= last->last + TS_AFTER; i++)
      {
        const size_t b = starts[i].run;
        if(b == a || mod_of((int64_t)run_start(rs, &rs->runs[b]) - (int64_t)j->origin, j->block) != 0)
          continue;
        found++;
        only_b = (long)b;
      }
      if(found == 1 && add_join(joins, (long)a, only_b, 2, 0) < 0)
        result = -1;
    }
  }
done:
  if(j->suffix != NULL)
    for(a = 0; a < rs->count; a++)
      free(j->suffix[a].crc);
  free(j->suffix);
  j->suffix = NULL;
  free(starts);
  free(terminals);
  free(cuts);
  j->cuts = NULL;
  free(hs);
  free(shifted);
  free(head.p);
  free(tail.p);
  return result;
}

/* ---- rebuilding ------------------------------------------------------------------------------- */

/* A Void element filling exactly n bytes at p. */
static void void_element(unsigned char *p, const size_t n)
{
  unsigned int vlen;
  if(n < 2)
    return;
  vlen = n - 1 >= 9 ? 8 : (unsigned int)(n - 1);
  memset(p, 0, n);
  p[0] = ID_VOID;
  put_be(p + 1, (uint64_t)(n - 1 - vlen), vlen);
  p[1] |= (unsigned char)(0x80 >> (vlen - 1));
}

/* The header made ready for what follows it: the Segment's size unknown, SeekHead and
   Cues blanked, and Duration set to what the file now has. */
static unsigned char *make_head(const header_t *h, const double duration, size_t *size)
{
  const size_t before = h->segment_at + 4;
  const size_t rest = h->size - h->children_at;
  const size_t shift = before + 8;
  unsigned char *out = malloc(shift + rest);
  unsigned int i;
  if(out == NULL)
    return NULL;
  memcpy(out, h->bytes, before);
  out[before] = 0x01;
  memset(out + before + 1, 0xFF, 7);
  memcpy(out + shift, h->bytes + h->children_at, rest);
  for(i = 0; i < h->blanks; i++)
    void_element(out + shift + (h->blank_at[i] - h->children_at), h->blank_len[i]);
  if(h->duration_at > 0 && duration > 0)
  {
    unsigned char *v = out + shift + (h->duration_at - h->children_at);
    if(h->duration_len == 8)
    {
      uint64_t bits;
      memcpy(&bits, &duration, 8);
      put_be(v, bits, 8);
    }
    else
    {
      const float f = (float)duration;
      uint32_t bits;
      memcpy(&bits, &f, 4);
      put_be(v, bits, 4);
    }
  }
  *size = shift + rest;
  return out;
}

/* The latest moment in a Cluster cut in two: its first split bytes where it starts, the
   rest just before b. */
static int64_t joined_end(const reader_t *disk, const unit_t *c, const uint64_t split, const uint64_t b, buf_t *buf)
{
  unsigned char *p = room_for(buf, c->len);
  const uint64_t rest = c->len - split;
  if(p == NULL || read_at(disk, p, (unsigned int)split, c->off) != (int)split ||
      read_at(disk, p + split, (unsigned int)rest, b - rest) != (int)rest)
    return c->ts;
  return cluster_end(p, c);
}

/* A header to lend: a reference file's first, else the tracks most headers found have. */
static long borrowed_header(const catalogue_t *cat)
{
  long best = -1;
  size_t best_count = 0;
  size_t i;
  size_t j;
  for(i = 0; i < cat->header_count; i++)
    if(cat->headers[i].reference)
      return (long)i;
  for(i = 0; i < cat->header_count; i++)
  {
    size_t same = 0;
    for(j = 0; j < cat->header_count; j++)
      if(cat->headers[j].tracks == cat->headers[i].tracks)
        same++;
    if(same > best_count)
    {
      best = (long)i;
      best_count = same;
    }
  }
  return best;
}

/* What marks a Cluster as one a reference file has too. */
static uint64_t unit_key(const unit_t *u)
{
  return ((uint64_t)u->ts << 32) ^ ((uint64_t)u->len << 8) ^ u->crc;
}

static int file_read(void *source, void *buffer, unsigned int n, uint64_t offset)
{
  FILE *f = (FILE *)source;
#ifdef _WIN32
  if(_fseeki64(f, (long long)offset, SEEK_SET) != 0)
#else
  if(fseeko(f, (off_t)offset, SEEK_SET) != 0)
#endif
    return -1;
  return (int)fread(buffer, 1, n, f);
}

/* Reference files: their headers can be lent, and their Clusters mark copies. */
static void read_references(const char *const *references, catalogue_t *cat, uint64_t **keys, size_t *key_count)
{
  catalogue_t refs;
  unsigned int i;
  size_t k;
  memset(&refs, 0, sizeof(refs));
  *keys = NULL;
  *key_count = 0;
  for(i = 0; references != NULL && references[i] != NULL; i++)
  {
    FILE *f = fopen(references[i], "rb");
    reader_t file;
    rebuild_range_t all;
    uint64_t ignored = 0;
    if(f == NULL)
      continue;
#ifdef _WIN32
    _fseeki64(f, 0, SEEK_END);
    file.size = (uint64_t)_ftelli64(f);
#else
    fseeko(f, 0, SEEK_END);
    file.size = (uint64_t)ftello(f);
#endif
    file.read = file_read;
    file.source = f;
    all.start = 0;
    all.end = file.size > 0 ? file.size - 1 : 0;
    catalogue_ranges(&refs, &file, &all, file.size > 0 ? 1 : 0, NULL, &ignored, file.size);
    fclose(f);
  }
  for(k = 0; k < refs.header_count; k++)
  {
    refs.headers[k].reference = 1;
    add_header(cat, &refs.headers[k]);
  }
  free(refs.headers);
  if(refs.count > 0 && (*keys = malloc(refs.count * sizeof(**keys))) != NULL)
  {
    for(k = 0; k < refs.count; k++)
      if(refs.units[k].whole && refs.units[k].has_crc)
        (*keys)[(*key_count)++] = unit_key(&refs.units[k]);
    qsort(*keys, *key_count, sizeof(**keys), by_number);
  }
  free(refs.units);
}

int rebuild_matroska(rebuild_read_t read, void *source, uint64_t source_size,
    const rebuild_range_t *ranges, unsigned int range_count, unsigned int block, uint64_t origin,
    const char *const *references, const rebuild_out_t *out, rebuild_stats_t *stats)
{
  const reader_t disk = { read, source, source_size };
  catalogue_t cat;
  runs_t rs = { NULL, 0, NULL, 0 };
  joins_t joins = { NULL, 0, 0 };
  joiner_t joiner;
  uint64_t *ref_keys = NULL;
  size_t ref_key_count = 0;
  rebuild_piece_t *pieces = NULL;
  buf_t joined = { NULL, 0 };
  uint64_t done = 0;
  uint64_t total = 0;
  unsigned int i;
  size_t a;
  size_t k;
  int result = 0;
  memset(stats, 0, sizeof(*stats));
  memset(&cat, 0, sizeof(cat));
  memset(&joiner, 0, sizeof(joiner));
  if(block == 0)
    block = 512;
  if(!crc_ready)
    crc_init();
  for(i = 0; i < range_count; i++)
    total += ranges[i].end - ranges[i].start + 1;
  read_references(references, &cat, &ref_keys, &ref_key_count);

  /* 1. The catalogue. */
  catalogue_ranges(&cat, &disk, ranges, range_count, out, &done, total);
  stats->stopped = cat.stopped;
  if(cat.no_memory)
  {
    result = -1;
    goto done;
  }
  qsort(cat.units, cat.count, sizeof(*cat.units), by_offset);
  for(k = 0; k < cat.count; k++)
  {
    if(cat.units[k].whole)
      stats->clusters++;
    else if(!cat.units[k].end)
      stats->cut++;
  }

  /* 2. Runs, and the headers that start them. */
  for(k = 0; k < cat.header_count; k++)
    stats->headers += !cat.headers[k].reference;
  if(make_runs(&rs, cat.units, cat.count) < 0)
  {
    result = -1;
    goto done;
  }
  for(a = 0; a < rs.count; a++)
    stats->runs += !rs.runs[a].terminal;
  for(k = 0; k < cat.header_count; k++)
  {
    size_t lo = 0;
    size_t hi = rs.count;
    if(cat.headers[k].reference)
      continue;
    while(lo < hi)
    {
      const size_t mid = (lo + hi) / 2;
      if(run_start(&rs, &rs.runs[mid]) < cat.headers[k].first_cluster)
        lo = mid + 1;
      else
        hi = mid;
    }
    if(lo < rs.count && run_start(&rs, &rs.runs[lo]) == cat.headers[k].first_cluster)
      rs.runs[lo].header = (long)k;
  }

  /* 3. Joins: proven first; each run joins on to one run and from one run, and no
     chain goes round in a circle. */
  joiner.disk = &disk;
  joiner.rs = &rs;
  joiner.block = block;
  joiner.origin = origin;
  if(!stats->stopped && find_joins(&joiner, &joins, out, stats) < 0)
  {
    free(joiner.buf.p);
    result = -1;
    goto done;
  }
  free(joiner.buf.p);
  for(i = 1; i <= 2; i++)
    for(k = 0; k < joins.count; k++)
    {
      const join_t *jn = &joins.joins[k];
      long at;
      if(jn->kind != (int)i || rs.runs[jn->a].succ >= 0 || rs.runs[jn->b].pred >= 0)
        continue;
      for(at = jn->b; at >= 0 && at != jn->a; at = rs.runs[at].succ)
        ;
      if(at == jn->a)
        continue;
      rs.runs[jn->a].succ = jn->b;
      rs.runs[jn->a].join = jn->kind;
      rs.runs[jn->a].split = jn->split;
      rs.runs[jn->b].pred = jn->a;
      if(jn->kind == 1)
        stats->proven++;
      else
        stats->likely++;
    }
  for(a = 0; a < rs.count; a++)
    if(rs.runs[a].succ < 0 && rs.runs[a].tail >= 0)
      stats->unjoined++;

  /* 4 and 5. Each chain of joined runs is a file, and so is a long run joined to
     nothing that has no header of its own (a carver has nothing to start it from). */
  pieces = malloc((rs.count + 1) * sizeof(*pieces));
  if(pieces == NULL)
  {
    result = -1;
    goto done;
  }
  for(a = 0; a < rs.count; a++)
  {
    const run_t *head_run = &rs.runs[a];
    rebuild_file_t file;
    const header_t *h;
    long header;
    long at;
    long prev;
    unsigned int n = 0;
    unsigned int matched = 0;
    unsigned int checked = 0;
    int64_t start_ts;
    int64_t end_ts = 0;
    int64_t latest = INT64_MIN;
    unsigned char *made;
    size_t made_size = 0;
    if(head_run->pred >= 0)
      continue;
    if(head_run->succ < 0)
    {
      if(head_run->count == 0 || head_run->header >= 0)
        continue;
      if(last_whole(&rs, head_run)->last - cat.units[head_run->first].ts < LONE_PIECE)
      {
        stats->short_pieces++;
        continue;
      }
    }
    header = head_run->header >= 0 ? head_run->header : borrowed_header(&cat);
    if(header < 0)
    {
      stats->headerless++;
      continue;
    }
    h = &cat.headers[header];
    memset(&file, 0, sizeof(file));
    start_ts = head_run->count > 0 ? cat.units[head_run->first].ts : cat.units[head_run->tail].ts;
    for(prev = -1, at = (long)a; at >= 0; prev = at, at = rs.runs[at].succ)
    {
      const run_t *run = &rs.runs[at];
      uint64_t from = run_start(&rs, run);
      uint64_t to = run_end(&rs, run);
      size_t u;
      if(prev >= 0)
      {
        const run_t *p = &rs.runs[prev];
        file.proven += p->join == 1;
        file.likely += p->join == 2;
        if(p->tail >= 0)
          /* The rest of the cut Cluster sits just before this run. */
          from -= cat.units[p->tail].len - p->split;
        else
        {
          /* Joined by time alone: leave out Clusters the last piece already has. */
          for(u = run->first; u < run->first + run->count && cat.units[u].ts <= latest; u++)
            ;
          if(u == run->first + run->count)
            continue;
          from = cat.units[u].off;
        }
      }
      if(run->succ >= 0 && run->tail >= 0)
        to = cat.units[run->tail].off + run->split;
      if(to > from)
      {
        pieces[n].offset = from;
        pieces[n].length = to - from;
        file.size += to - from;
        n++;
      }
      if(run->count > 0)
        latest = last_whole(&rs, run)->ts;
      for(u = run->first; u < run->first + run->count; u++)
        if(cat.units[u].has_crc && ref_key_count > 0)
        {
          const uint64_t key = unit_key(&cat.units[u]);
          checked++;
          if(bsearch(&key, ref_keys, ref_key_count, sizeof(*ref_keys), by_number) != NULL)
            matched++;
        }
      if(run->succ < 0)
        end_ts = run->count > 0 ? last_whole(&rs, run)->last
               : prev >= 0 && rs.runs[prev].tail >= 0 ? joined_end(&disk, &cat.units[rs.runs[prev].tail], rs.runs[prev].split, run_start(&rs, run), &joined)
               : start_ts;
    }
    /* Mostly the same Clusters as a reference file: a copy of a file that's still there. */
    if(checked > 0 && (uint64_t)matched * 10 >= (uint64_t)checked * 9)
    {
      stats->copies++;
      continue;
    }
    made = make_head(h, (double)end_ts, &made_size);
    if(made == NULL)
    {
      result = -1;
      break;
    }
    file.ext = h->webm ? "webm" : "mkv";
    file.head = made;
    file.head_size = made_size;
    file.header = head_run->header >= 0 ? "own" : "borrowed";
    file.pieces = pieces;
    file.piece_count = n;
    file.size += made_size;
    file.start = (double)start_ts * h->timescale / 1e9;
    file.end = (double)end_ts * h->timescale / 1e9;
    file.duration = head_run->header >= 0 && h->duration > 0 ? h->duration * h->timescale / 1e9 : 0;
    file.time = head_run->header >= 0 ? h->date : 0;
    file.first_offset = head_run->header >= 0 ? h->first_cluster - h->size : n > 0 ? pieces[0].offset : 0;
    if(file.proven + file.likely == 0)
      stats->pieces++;
    else
      stats->files++;
    if(out != NULL && out->file != NULL)
      out->file(out->ctx, &file);
    free(made);
  }

done:
  free(joined.p);
  free(pieces);
  free(rs.runs);
  free(joins.joins);
  free(ref_keys);
  for(k = 0; k < cat.header_count; k++)
    free(cat.headers[k].bytes);
  free(cat.headers);
  free(cat.units);
  return result;
}
