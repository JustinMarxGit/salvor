/*
 * salvor-engine — Rebuild fragmented files: RAR archives (RAR 4 and RAR 5).
 *
 * A RAR archive is a row of headers, each with its own CRC (RAR 5: a CRC-32; RAR 4: its
 * low 16 bits) and saying how much data follows it: a file's packed data, then the next
 * header. A file's header holds the CRC-32 of what the file unpacks to (for a part of a
 * file that goes on in the next volume, of the part's packed data). The archive is
 * followed from its signature, header by header. Where the next header isn't where the
 * last piece puts it, the piece that carries the archive on is found by that header: one
 * found by its CRC while the space was read, lying as far from a block boundary as it
 * would unbroken. The break lies at one of the blocks of the file's data before it, and
 * it is the one with which the file checks out against its CRC-32: data stored as it is
 * is checked here; packed data is unpacked by libarchive. RAR 5 packs data in blocks
 * whose headers carry a checksum byte and a length, so only the places where those
 * headers line up from the file's start to its end are unpacked. Each join is proven by
 * the CRC-32 of the file it is in. One break is placed in each file's data; an archive
 * that can't be followed to its end is kept up to the last file before the break, with
 * an end-of-archive header after it so that it opens. A header found where the piece
 * before puts it says nothing of the data before it, which other data of the same length
 * can have taken the place of, so before an archive is listed every file it keeps is
 * checked against its CRC-32 too (packed ones in one pass of libarchive), and it ends
 * before the first that fails. Files nothing can check (the last part of one split over
 * volumes, one with only a BLAKE2 hash, an encrypted one) are kept as they lie, and
 * counted.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define _FILE_OFFSET_BITS 64
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef SALVOR_HAVE_LIBARCHIVE
#include <archive.h>
#include <archive_entry.h>
#endif
#ifdef __SSE2__
#include <emmintrin.h>
#endif
#include "rebuild_int.h"

/* A RAR 5 and a RAR 4 end-of-archive header, as WinRAR writes them (and PhotoRec looks
   for them): written after the last file kept when an archive is cut short. */
static const unsigned char END5[8] = { 0x1d, 0x77, 0x56, 0x51, 0x03, 0x05, 0x04, 0x00 };
static const unsigned char END4[7] = { 0xc4, 0x3d, 0x7b, 0x00, 0x40, 0x07, 0x00 };

#ifdef SALVOR_REBUILD_DEBUG
#define DBG(...) fprintf(stderr, __VA_ARGS__)
#else
#define DBG(...) do { } while(0)
#endif

/* Archives found by their signature, and headers found by their CRC anywhere. */
#define RAR_STARTS_MAX (1u << 20)
#define RAR_MARKS_MAX (4u << 20)
/* Headers are read up to this size (a RAR 5 header may be up to 2 MB; real ones are a
   few hundred bytes, and RAR 4's are under 64 KiB). */
#define RAR_HEAD_MAX (64u << 10)
/* Headers that may carry an archive on, tried for one break, the nearest first. */
#define RAR_CANDIDATES 64u
/* Bytes unpacked (or read, for data stored as it is) while the places for one break are
   tried, and for all the archives. */
#define RAR_TRY_BUDGET (512ull << 20)
#define RAR_ALL_BUDGET (16ull << 30)
/* Bytes read or unpacked to check the files of archives that are listed. */
#define RAR_CHECK_BUDGET (64ull << 30)
/* Headers followed in one archive. */
#define RAR_HEADERS_MAX 1000000u
/* What libarchive is given to read at a time. */
#define RAR_FEED (64u << 10)
/* Empty blocks of data passed over in one file before libarchive is taken to be stuck. */
#define RAR_EMPTY_BLOCKS 1024u

enum { K_OTHER = 0, K_MAIN, K_FILE, K_SERVICE, K_END, K_CRYPT };

typedef struct
{
  uint64_t at;
  unsigned char v5;
} rar_at_t;

typedef struct
{
  uint64_t start;
  uint64_t end;
} rar_claim_t;

struct rar_ctx
{
  reader_t disk;
  const rebuild_range_t *ranges;
  unsigned int range_count;
  unsigned int block;
  uint64_t origin;
  uint64_t scanned_to;
  rar_at_t *starts;         /* signatures, on a block */
  size_t start_count;
  size_t start_room;
  rar_at_t *marks;          /* file, service and end headers, anywhere */
  size_t mark_count;
  size_t mark_room;
  rar_claim_t *claims;      /* pieces of archives rebuilt and proven */
  size_t claim_count;
  size_t claim_room;
  uint64_t spent;
  uint64_t checked;         /* RAR_CHECK_BUDGET */
  int full;
  int no_memory;
};

/* What a header says. */
typedef struct
{
  unsigned int size;        /* its own bytes, CRC included */
  int kind;
  uint64_t data;            /* bytes of data after it */
  uint64_t unpacked;
  int has_crc;
  uint32_t crc;
  int stored;               /* its data kept as it is */
  int packed_ok;            /* packed in a way libarchive unpacks */
  int solid;                /* unpacked with the files before it */
  int split_before;         /* goes on from the volume before */
  int split_after;          /* and in the next one */
  int encrypted;
  int dir;
  int unknown_size;
} rar_hdr_t;

static uint16_t le16(const unsigned char *p)
{
  return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t le32(const unsigned char *p)
{
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int grow(void **v, size_t *room, const size_t count, const size_t size)
{
  if(count >= *room)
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

static uint32_t res_of(const rar_ctx_t *rc, const uint64_t x)
{
  return (uint32_t)mod_of((int64_t)(x - rc->origin), rc->block);
}

static const rebuild_range_t *range_of(const rar_ctx_t *rc, uint64_t x);

static int stopping(const rebuild_out_t *out)
{
  return out != NULL && out->stop != NULL && out->stop(out->ctx);
}

/* ======================================================================================
   Headers.
   ====================================================================================== */

static const unsigned char SIG4[7] = { 'R', 'a', 'r', '!', 0x1a, 0x07, 0x00 };
static const unsigned char SIG5[8] = { 'R', 'a', 'r', '!', 0x1a, 0x07, 0x01, 0x00 };

/* A RAR 5 number: 7 bits a byte, low first, the top bit set on all but the last. */
static int vint(const unsigned char *p, const size_t n, size_t *i, uint64_t *v)
{
  uint64_t x = 0;
  unsigned int shift = 0;
  while(*i < n && shift < 64)
  {
    const unsigned char c = p[(*i)++];
    x |= (uint64_t)(c & 0x7f) << shift;
    shift += 7;
    if(!(c & 0x80))
    {
      *v = x;
      return 1;
    }
  }
  return 0;
}

/* How long the RAR 5 header at p says it is, from its size field alone: 0 when that
   can't be a header's. */
static unsigned int rar5_length(const unsigned char *p, const size_t n)
{
  size_t i = 4;
  uint64_t size;
  if(n < 5 || !vint(p, n < 7 ? n : 7, &i, &size) || size < 2 || size > RAR_HEAD_MAX)
    return 0;
  return (unsigned int)(i + size);
}

/* What the RAR 5 header at p (total bytes, its CRC not checked) says: 0 when its layout
   is wrong. A file's or service's name ends where its extra area starts, in every
   archive tried; that and the small numbers around it rule out nearly every place that
   isn't a header before its CRC is worked out. */
static int rar5_fields(const unsigned char *p, const unsigned int total, rar_hdr_t *h)
{
  uint64_t size;
  uint64_t type;
  uint64_t flags;
  uint64_t extra = 0;
  uint64_t data = 0;
  size_t i = 4;
  memset(h, 0, sizeof(*h));
  if(!vint(p, total, &i, &size) || !vint(p, total, &i, &type) || !vint(p, total, &i, &flags) || flags >= 0x80)
    return 0;
  if((flags & 1) && !vint(p, total, &i, &extra))
    return 0;
  if((flags & 2) && !vint(p, total, &i, &data))
    return 0;
  if(extra > total - i)
    return 0;
  h->size = total;
  h->data = data;
  h->split_before = (flags & 0x08) != 0;
  h->split_after = (flags & 0x10) != 0;
  switch(type)
  {
    case 1:
      h->kind = K_MAIN;
      return 1;
    case 2:
    case 3:
    {
      uint64_t file_flags;
      uint64_t unpacked;
      uint64_t attributes;
      uint64_t info;
      uint64_t host;
      uint64_t name;
      const size_t extra_at = total - (size_t)extra;
      if(!vint(p, extra_at, &i, &file_flags) || file_flags >= 0x10 || !vint(p, extra_at, &i, &unpacked)
          || !vint(p, extra_at, &i, &attributes))
        return 0;
      if(file_flags & 2)
        i += 4;
      if(file_flags & 4)
      {
        if(i + 4 > extra_at)
          return 0;
        h->has_crc = 1;
        h->crc = le32(p + i);
        i += 4;
      }
      if(!vint(p, extra_at, &i, &info) || !vint(p, extra_at, &i, &host) || !vint(p, extra_at, &i, &name))
        return 0;
      /* RAR 5.0's and RAR 7's ways of packing, methods 0 to 5; Windows or Unix */
      if((info & 0x3f) > 1 || ((info >> 7) & 7) > 5 || host > 1 || name == 0 || i + name != extra_at)
        return 0;
      h->kind = type == 2 ? K_FILE : K_SERVICE;
      h->unpacked = unpacked;
      h->dir = (file_flags & 1) != 0;
      h->unknown_size = (file_flags & 8) != 0;
      h->stored = ((info >> 7) & 7) == 0;
      h->solid = ((info >> 6) & 1) != 0;
      /* RAR 7's larger dictionaries aren't unpacked by every libarchive */
      h->packed_ok = (info & 0x3f) == 0;
      /* records in the extra area: an encryption record means it can't be read */
      i = extra_at;
      while(i < total)
      {
        uint64_t record;
        uint64_t record_type;
        size_t at;
        if(!vint(p, total, &i, &record) || record > total - i)
          break;
        at = i;
        if(vint(p, at + (size_t)record, &at, &record_type) && record_type == 1)
          h->encrypted = 1;
        i += (size_t)record;
      }
      return 1;
    }
    case 4:
      h->kind = K_CRYPT;
      return 1;
    case 5:
    {
      uint64_t end_flags;
      if(!vint(p, total - (size_t)extra, &i, &end_flags) || end_flags > 1 || data != 0)
        return 0;
      h->kind = K_END;
      return 1;
    }
    default:
      h->kind = K_OTHER;
      return 1;
  }
}

/* The RAR 5 header at p (n bytes there): its length, or 0 when its layout or CRC-32 is
   wrong. */
static unsigned int rar5_header(const unsigned char *p, const size_t n, rar_hdr_t *h)
{
  const unsigned int total = rar5_length(p, n);
  if(total == 0 || total > n || !rar5_fields(p, total, h) || rebuild_crc32(0, p + 4, total - 4) != le32(p))
    return 0;
  return total;
}

/* What the RAR 4 header at p (size bytes, its CRC not checked) says: 0 when its layout
   is wrong. */
static int rar4_fields(const unsigned char *p, const unsigned int size, rar_hdr_t *h)
{
  const unsigned int type = p[2];
  const unsigned int flags = le16(p + 3);
  memset(h, 0, sizeof(*h));
  h->size = size;
  switch(type)
  {
    case 0x73:
      if(size < 13)
        return 0;
      h->kind = K_MAIN;
      /* headers encrypted with a password */
      h->encrypted = (flags & 0x80) != 0;
      return 1;
    case 0x74:
    case 0x7a:
    {
      unsigned int name_at = 32;
      unsigned int name;
      unsigned int method;
      unsigned int version;
      /* a file's header always says how much data follows it */
      if(!(flags & 0x8000) || size < 32)
        return 0;
      h->data = le32(p + 7);
      h->unpacked = le32(p + 11);
      if(flags & 0x100)
      {
        if(size < 40)
          return 0;
        h->data |= (uint64_t)le32(p + 32) << 32;
        h->unpacked |= (uint64_t)le32(p + 36) << 32;
        name_at = 40;
      }
      name = le16(p + 26);
      version = p[24];
      method = p[25];
      /* after the name: a salt and extended times (a service's own data can be longer) */
      if(name == 0 || name_at + name > size || (type == 0x74 && size - (name_at + name) > 64))
        return 0;
      if(p[15] > 5 || method < 0x30 || method > 0x35 || version < 13 || version > 50)
        return 0;
      h->kind = type == 0x74 ? K_FILE : K_SERVICE;
      h->has_crc = 1;
      h->crc = le32(p + 16);
      h->stored = method == 0x30;
      /* RAR 2.0 to 3.x's packing, which libarchive unpacks (not RAR 1.5's) */
      h->packed_ok = version >= 20 && version <= 36;
      h->split_before = (flags & 0x01) != 0;
      h->split_after = (flags & 0x02) != 0;
      h->encrypted = (flags & 0x04) != 0;
      h->solid = (flags & 0x10) != 0;
      h->dir = type == 0x74 && (flags & 0xe0) == 0xe0;
      return 1;
    }
    case 0x7b:
      if(size > 32 || (flags & 0x8000))
        return 0;
      h->kind = K_END;
      return 1;
    default:
      if(type < 0x72 || type > 0x7b)
        return 0;
      if(flags & 0x8000)
      {
        if(size < 11)
          return 0;
        h->data = le32(p + 7);
      }
      h->kind = K_OTHER;
      return 1;
  }
}

/* The RAR 4 header at p (n bytes there): its length, or 0 when its layout or CRC is
   wrong. */
static unsigned int rar4_header(const unsigned char *p, const size_t n, rar_hdr_t *h)
{
  unsigned int size;
  if(n < 7)
    return 0;
  size = le16(p + 5);
  if(size < 7 || size > n || !rar4_fields(p, size, h) || (rebuild_crc32(0, p + 2, size - 2) & 0xffff) != le16(p))
    return 0;
  return size;
}

static unsigned int any_header(const int v5, const unsigned char *p, const size_t n, rar_hdr_t *h)
{
  return v5 ? rar5_header(p, n, h) : rar4_header(p, n, h);
}

/* ======================================================================================
   What is noted while the space is read.
   ====================================================================================== */

static void note(rar_ctx_t *rc, rar_at_t **v, size_t *count, size_t *room, const size_t most, const uint64_t at,
    const int v5)
{
  if(*count >= most)
  {
    rc->full = 1;
    return;
  }
  if(grow((void **)v, room, *count, sizeof(rar_at_t)) < 0)
  {
    rc->no_memory = 1;
    return;
  }
  (*v)[*count].at = at;
  (*v)[*count].v5 = (unsigned char)v5;
  (*count)++;
}

/* A file, service or end header that may start at x (q, with avail bytes there): its
   layout checked, then its CRC, read from the disk when it runs past what is there. */
static void maybe_mark(rar_ctx_t *rc, const unsigned char *q, const size_t avail, const uint64_t x,
    const uint64_t range_end, const int v5)
{
  rar_hdr_t h;
  const unsigned int length = v5 ? rar5_length(q, avail) : avail >= 7 ? le16(q + 5) : 0;
  if(length < 7 || x + length > range_end)
    return;
  if(length > avail)
  {
    unsigned char small[512];
    unsigned char *buf;
    int ok;
    /* a RAR 4 header's fields are in its first 40 bytes: looked at before reading the
       rest from the disk */
    if(!v5 && avail >= 40 && !rar4_fields(q, length, &h))
      return;
    buf = length <= sizeof(small) ? small : malloc(length);
    if(buf == NULL)
    {
      rc->no_memory = 1;
      return;
    }
    ok = read_at(&rc->disk, buf, length, x) == (int)length && any_header(v5, buf, length, &h) != 0;
    if(buf != small)
      free(buf);
    if(!ok)
      return;
  }
  else if(any_header(v5, q, avail, &h) == 0)
    return;
  if(h.kind == K_FILE || h.kind == K_SERVICE || h.kind == K_END)
    note(rc, &rc->marks, &rc->mark_count, &rc->mark_room, RAR_MARKS_MAX, x, v5);
}

/* Whether the byte at w[j] (x on the disk; wn bytes in w) is the type of a header that
   may start a few bytes before it. RAR 4: the type (file 74, service 7a, end 7b) is the
   third byte, after the CRC. RAR 5: the type (file 2, service 3, end 5) follows the CRC
   and the size, one or two bytes, and the header's flags follow it. */
static void try_type(rar_ctx_t *rc, const unsigned char *w, const size_t wn, const size_t j, const uint64_t x,
    const uint64_t range_end)
{
  const unsigned char c = w[j];
  if(c == 0x74 || c == 0x7a || c == 0x7b)
  {
    /* a file or service header always has its long-block flag */
    if(j >= 2 && j + 2 < wn && (c == 0x7b || (w[j + 2] & 0x80)))
      maybe_mark(rc, w + j - 2, wn - (j - 2), x - 2, range_end, 0);
  }
  else if(c == 2 || c == 3 || c == 5)
  {
    if(j + 1 >= wn || w[j + 1] >= 0x80)
      return;
    /* one byte of size before the type */
    if(j >= 5 && w[j - 1] >= 2 && w[j - 1] < 0x80)
      maybe_mark(rc, w + j - 5, wn - (j - 5), x - 5, range_end, 1);
    /* two */
    if(j >= 6 && w[j - 2] >= 0x80 && w[j - 1] > 0 && w[j - 1] < 0x80)
      maybe_mark(rc, w + j - 6, wn - (j - 6), x - 6, range_end, 1);
  }
}

/* The same for a type byte at x near a chunk's start or end, where the header around
   it isn't all in the chunk: read from the disk. */
static void try_type_at(rar_ctx_t *rc, const uint64_t x, const uint64_t range_end)
{
  unsigned char w[6 + 64];
  const uint64_t from = x >= 6 ? x - 6 : 0;
  const rebuild_range_t *r = range_of(rc, x);
  int got;
  if(r == NULL || from < r->start)
    return;
  got = read_at(&rc->disk, w, sizeof(w), from);
  if(got <= (int)(x - from))
    return;
  try_type(rc, w, (size_t)got, (size_t)(x - from), x, range_end);
}

#ifdef __SSE2__
/* Which of the 16 bytes at p may be a header's type with the bytes around it as
   try_type wants them, a bit for each (p[-1] to p[19] are read). Nothing try_type would
   take is left out; most of the space has no bit at all, so it is passed over 16 bytes
   at a time. RAR 4 file or service: 74 or 7a, the long-block flag two bytes on. RAR 4
   end: 7b, no long-block flag, a size under 256 (its high byte four bytes on). RAR 5:
   2, 3 or 5, a flags byte under 80 after it, and before it a size byte from 1 to 7f
   (the size's only byte, or the second of two). */
static unsigned int type_bytes16(const unsigned char *p)
{
  const __m128i zero = _mm_setzero_si128();
  const __m128i v = _mm_loadu_si128((const __m128i *)p);
  const __m128i before = _mm_loadu_si128((const __m128i *)(p - 1));
  const __m128i after = _mm_loadu_si128((const __m128i *)(p + 1));
  const __m128i long_block = _mm_cmplt_epi8(_mm_loadu_si128((const __m128i *)(p + 2)), zero);
  const __m128i size_high = _mm_loadu_si128((const __m128i *)(p + 4));
  const __m128i file4 = _mm_and_si128(long_block,
      _mm_or_si128(_mm_cmpeq_epi8(v, _mm_set1_epi8(0x74)), _mm_cmpeq_epi8(v, _mm_set1_epi8(0x7a))));
  const __m128i end4 = _mm_andnot_si128(long_block,
      _mm_and_si128(_mm_cmpeq_epi8(v, _mm_set1_epi8(0x7b)), _mm_cmpeq_epi8(size_high, zero)));
  const __m128i type5 = _mm_or_si128(_mm_or_si128(_mm_cmpeq_epi8(v, _mm_set1_epi8(2)),
      _mm_cmpeq_epi8(v, _mm_set1_epi8(3))), _mm_cmpeq_epi8(v, _mm_set1_epi8(5)));
  const __m128i head5 = _mm_andnot_si128(_mm_cmplt_epi8(after, zero), _mm_and_si128(type5, _mm_cmpgt_epi8(before, zero)));
  return (unsigned int)_mm_movemask_epi8(_mm_or_si128(_mm_or_si128(file4, end4), head5));
}
#endif

void rar_chunk(void *ctx, const unsigned char *p, const size_t n, const uint64_t offset, const uint64_t range_end)
{
  rar_ctx_t *rc = (rar_ctx_t *)ctx;
  uint64_t at;
  size_t j;
  const size_t from = offset < rc->scanned_to ? (size_t)(rc->scanned_to - offset < n ? rc->scanned_to - offset : n) : 0;
  const size_t inner_from = from > 6 ? from : 6;
  const size_t inner_to = n > 3 ? n - 3 : 0;
  if(rc->no_memory)
    return;
  /* archives start on a block */
  at = offset + from;
  at += mod_of((int64_t)(rc->origin - at), rc->block);
  for(; at < offset + n && at < range_end && !rc->no_memory; at += rc->block)
  {
    const unsigned char *q = p + (at - offset);
    unsigned char buf[8];
    if(q[0] != 'R')
      continue;
    if(offset + n - at < 8)
    {
      if(range_end - at < 8 || read_at(&rc->disk, buf, 8, at) != 8)
        continue;
      q = buf;
    }
    if(memcmp(q, SIG5, 8) == 0)
      note(rc, &rc->starts, &rc->start_count, &rc->start_room, RAR_STARTS_MAX, at, 1);
    else if(memcmp(q, SIG4, 7) == 0)
      note(rc, &rc->starts, &rc->start_count, &rc->start_room, RAR_STARTS_MAX, at, 0);
  }
  /* headers anywhere: inside the chunk from what it holds, at its edges from the disk */
  for(j = from; j < n && j < inner_from && !rc->no_memory; j++)
    if(p[j] == 0x74 || p[j] == 0x7a || p[j] == 0x7b || p[j] == 2 || p[j] == 3 || p[j] == 5)
      try_type_at(rc, offset + j, range_end);
  j = inner_from;
#ifdef __SSE2__
  for(; j + 16 <= inner_to && j + 20 <= n && !rc->no_memory; j += 16)
  {
    unsigned int m = type_bytes16(p + j);
    while(m != 0 && !rc->no_memory)
    {
      const size_t k = j + (size_t)__builtin_ctz(m);
      m &= m - 1;
      try_type(rc, p, n, k, offset + k, range_end);
    }
  }
#endif
  for(; j < inner_to && !rc->no_memory; j++)
  {
    const unsigned char c = p[j];
    if(c == 0x74 || c == 0x7a || c == 0x7b || c == 2 || c == 3 || c == 5)
      try_type(rc, p, n, j, offset + j, range_end);
  }
  for(j = inner_to > inner_from ? inner_to : inner_from; j < n && !rc->no_memory; j++)
    if(p[j] == 0x74 || p[j] == 0x7a || p[j] == 0x7b || p[j] == 2 || p[j] == 3 || p[j] == 5)
      try_type_at(rc, offset + j, range_end);
  if(offset + n > rc->scanned_to)
    rc->scanned_to = offset + n;
}

/* ---- where an archive may lie --------------------------------------------------------- */

static const rebuild_range_t *range_of(const rar_ctx_t *rc, const uint64_t x)
{
  unsigned int a = 0;
  unsigned int b = rc->range_count;
  while(a < b)
  {
    const unsigned int m = a + (b - a) / 2;
    if(rc->ranges[m].end < x)
      a = m + 1;
    else
      b = m;
  }
  return a < rc->range_count && rc->ranges[a].start <= x ? &rc->ranges[a] : NULL;
}

static size_t claim_after(const rar_ctx_t *rc, const uint64_t x)
{
  size_t a = 0;
  size_t b = rc->claim_count;
  while(a < b)
  {
    const size_t m = a + (b - a) / 2;
    if(rc->claims[m].end <= x)
      a = m + 1;
    else
      b = m;
  }
  return a;
}

/* How many bytes from d an archive may use: to the end of d's range or another's claim. */
static uint64_t usable_from(const rar_ctx_t *rc, const uint64_t d)
{
  const rebuild_range_t *r = range_of(rc, d);
  uint64_t end;
  size_t k;
  if(r == NULL)
    return 0;
  end = r->end + 1;
  k = claim_after(rc, d);
  if(k < rc->claim_count && rc->claims[k].start < end)
  {
    if(rc->claims[k].start <= d)
      return 0;
    end = rc->claims[k].start;
  }
  return end - d;
}

static int claim(rar_ctx_t *rc, const uint64_t start, const uint64_t end)
{
  size_t k;
  if(end <= start)
    return 0;
  if(grow((void **)&rc->claims, &rc->claim_room, rc->claim_count, sizeof(rar_claim_t)) < 0)
    return -1;
  k = claim_after(rc, start);
  memmove(&rc->claims[k + 1], &rc->claims[k], (rc->claim_count - k) * sizeof(rar_claim_t));
  rc->claims[k].start = start;
  rc->claims[k].end = end;
  rc->claim_count++;
  return 0;
}

/* ======================================================================================
   An archive, piece by piece.
   ====================================================================================== */

/* Where each part of the archive lies: from (in the archive) at (on the disk), up to the
   next one's from. */
typedef struct
{
  uint64_t from;
  uint64_t at;
} rar_seg_t;

/* A file met on the way, and whether its data checked out against its CRC-32 (at a
   break, or before the archive is listed). */
typedef struct
{
  uint64_t x;
  rar_hdr_t h;
  int checked;
} rar_file_t;

typedef struct
{
  rar_ctx_t *rc;
  int v5;
  uint64_t start;           /* on the disk */
  rar_seg_t *segs;
  unsigned int seg_count;
  unsigned int seg_room;
  uint64_t first_file;      /* where its first file's header lies, in the archive */
  uint64_t spent;           /* bytes unpacked or read while trying places, this break */
  unsigned char *buf;       /* RAR_HEAD_MAX */
  rar_file_t *files;
  unsigned int file_count;
  unsigned int file_room;
} rar_walk_t;

/* A place for a break being tried: the archive's pieces so far, then from b on at c. */
typedef struct
{
  const rar_walk_t *w;
  uint64_t b;
  uint64_t c;
} rar_view_t;

static uint64_t view_disk(const rar_view_t *v, const uint64_t x, uint64_t *until)
{
  const rar_walk_t *w = v->w;
  unsigned int a = 0;
  unsigned int z = w->seg_count;
  if(x >= v->b)
  {
    *until = UINT64_MAX;
    return v->c + (x - v->b);
  }
  while(a + 1 < z)
  {
    const unsigned int m = a + (z - a) / 2;
    if(w->segs[m].from <= x)
      a = m;
    else
      z = m;
  }
  *until = a + 1 < w->seg_count ? w->segs[a + 1].from : v->b;
  if(*until > v->b)
    *until = v->b;
  return w->segs[a].at + (x - w->segs[a].from);
}

/* n bytes of the archive at x, as the view lays it out: the count read. */
static size_t view_read(const rar_view_t *v, uint64_t x, unsigned char *out, size_t n)
{
  size_t got = 0;
  while(got < n)
  {
    uint64_t until;
    const uint64_t d = view_disk(v, x, &until);
    size_t k = n - got;
    int r;
    if(until - x < k)
      k = (size_t)(until - x);
    if(k > (1u << 30))
      k = 1u << 30;
    r = read_at(&v->w->rc->disk, out + got, (unsigned int)k, d);
    if(r <= 0)
      break;
    got += (size_t)r;
    x += (uint64_t)r;
    if((size_t)r < k)
      break;
  }
  return got;
}

/* The header at x, as the view lays it out: its length, or 0. */
static unsigned int header_at(rar_walk_t *w, const rar_view_t *v, const uint64_t x, rar_hdr_t *h)
{
  size_t got = view_read(v, x, w->buf, 64);
  unsigned int length;
  if(got < 7)
    return 0;
  length = w->v5 ? rar5_length(w->buf, got) : le16(w->buf + 5);
  if(length < 7 || length > RAR_HEAD_MAX)
    return 0;
  if(length > got)
  {
    got = view_read(v, x, w->buf, length);
    if(got < length)
      return 0;
  }
  return any_header(w->v5, w->buf, got, h);
}

static int add_file(rar_walk_t *w, const uint64_t x, const rar_hdr_t *h, const int checked)
{
  if(w->file_count >= w->file_room)
  {
    const unsigned int more = w->file_room ? w->file_room * 2 : 64;
    rar_file_t *f = realloc(w->files, more * sizeof(rar_file_t));
    if(f == NULL)
      return -1;
    w->files = f;
    w->file_room = more;
  }
  w->files[w->file_count].x = x;
  w->files[w->file_count].h = *h;
  w->files[w->file_count].checked = checked;
  w->file_count++;
  return 0;
}

static int add_seg(rar_walk_t *w, const uint64_t from, const uint64_t at)
{
  if(w->seg_count >= w->seg_room)
  {
    const unsigned int more = w->seg_room ? w->seg_room * 2 : 16;
    rar_seg_t *s = realloc(w->segs, more * sizeof(rar_seg_t));
    if(s == NULL)
      return -1;
    w->segs = s;
    w->seg_room = more;
  }
  w->segs[w->seg_count].from = from;
  w->segs[w->seg_count].at = at;
  w->seg_count++;
  return 0;
}

/* ---- libarchive, reading the archive as a view lays it out ------------------------------ */

#ifdef SALVOR_HAVE_LIBARCHIVE

typedef struct
{
  const rar_view_t *v;
  uint64_t pos;
  uint64_t end;             /* nothing is read from the view past this */
  const unsigned char *tail; /* then these bytes: an end header after an archive cut short */
  size_t tail_size;
  unsigned char *buf;
} rar_feed_t;

static la_ssize_t feed_read(struct archive *a, void *ctx, const void **out)
{
  rar_feed_t *f = (rar_feed_t *)ctx;
  size_t n = RAR_FEED;
  (void)a;
  if(f->pos >= f->end)
  {
    /* libarchive reads a little past a file's packed data: without an end header there,
       the last file of an archive cut short doesn't unpack */
    if(f->pos - f->end >= f->tail_size)
      return 0;
    *out = f->tail + (f->pos - f->end);
    n = f->tail_size - (size_t)(f->pos - f->end);
    f->pos += n;
    return (la_ssize_t)n;
  }
  if(f->end - f->pos < n)
    n = (size_t)(f->end - f->pos);
  n = view_read(f->v, f->pos, f->buf, n);
  f->pos += n;
  *out = f->buf;
  return (la_ssize_t)n;
}

static la_int64_t feed_skip(struct archive *a, void *ctx, la_int64_t n)
{
  rar_feed_t *f = (rar_feed_t *)ctx;
  const uint64_t total = f->end + f->tail_size;
  (void)a;
  if(n < 0)
    return 0;
  if((uint64_t)n > total - f->pos)
    n = (la_int64_t)(total - f->pos);
  f->pos += (uint64_t)n;
  return n;
}

static la_int64_t feed_seek(struct archive *a, void *ctx, la_int64_t offset, int whence)
{
  rar_feed_t *f = (rar_feed_t *)ctx;
  const uint64_t total = f->end + f->tail_size;
  int64_t to = offset;
  (void)a;
  if(whence == SEEK_CUR)
    to += (int64_t)f->pos;
  else if(whence == SEEK_END)
    to += (int64_t)total;
  if(to < 0)
    return ARCHIVE_FATAL;
  f->pos = (uint64_t)to > total ? total : (uint64_t)to;
  return (la_int64_t)f->pos;
}

/* Whether the file whose header is at x (h) unpacks to its CRC-32, through libarchive,
   with the archive laid out as v. 1 yes, 0 no, -1 out of memory. */
static int unpacks(rar_walk_t *w, const rar_view_t *v, const uint64_t x, const rar_hdr_t *h, const uint64_t end)
{
  struct archive *a = archive_read_new();
  struct archive_entry *e;
  rar_feed_t f;
  la_int64_t prev = -1;
  int result = 0;
  int first = 1;
  if(a == NULL)
    return -1;
  f.v = v;
  f.pos = 0;
  f.end = end;
  f.tail = NULL;
  f.tail_size = 0;
  f.buf = malloc(RAR_FEED);
  if(f.buf == NULL)
  {
    archive_read_free(a);
    return -1;
  }
  if(w->v5)
    archive_read_support_format_rar5(a);
  else
    archive_read_support_format_rar(a);
  archive_read_set_read_callback(a, feed_read);
  archive_read_set_skip_callback(a, feed_skip);
  archive_read_set_seek_callback(a, feed_seek);
  archive_read_set_callback_data(a, &f);
  if(archive_read_open1(a) != ARCHIVE_OK)
    goto done;
  for(;;)
  {
    int r = archive_read_next_header(a, &e);
    la_int64_t at;
    if(r != ARCHIVE_OK && r != ARCHIVE_WARN)
      break;
    /* (libarchive gives the first entry's place as 0) */
    at = archive_read_header_position(a);
    /* a header that isn't past the last one: libarchive stuck on a broken one */
    if(at <= prev)
      break;
    prev = at;
    if((uint64_t)at == x || (first && at == 0 && x == w->first_file))
    {
      uint32_t crc = 0;
      uint64_t size = 0;
      unsigned int empty = 0;
      for(;;)
      {
        const void *block;
        size_t length;
        la_int64_t offset;
        r = archive_read_data_block(a, &block, &length, &offset);
        if(r == ARCHIVE_EOF)
          break;
        if(r != ARCHIVE_OK && r != ARCHIVE_WARN)
        {
          size = UINT64_MAX;
          break;
        }
        /* libarchive's RAR 5 reader starts with an empty block, whose offset older
           versions (3.6) leave unset */
        if(length == 0)
        {
          if(++empty > RAR_EMPTY_BLOCKS)
          {
            size = UINT64_MAX;
            break;
          }
          continue;
        }
        /* a sparse gap would be zeros; RAR has none */
        if((uint64_t)offset != size)
        {
          size = UINT64_MAX;
          break;
        }
        crc = rebuild_crc32(crc, block, length);
        size += length;
        w->spent += length;
        w->rc->spent += length;
        if(w->spent > RAR_TRY_BUDGET || w->rc->spent > RAR_ALL_BUDGET)
        {
          size = UINT64_MAX;
          break;
        }
      }
      result = size != UINT64_MAX && crc == h->crc && (h->unknown_size || size == h->unpacked);
      break;
    }
    first = 0;
    /* directories have nothing to skip, and libarchive refuses to */
    if(archive_entry_filetype(e) != AE_IFDIR && archive_read_data_skip(a) != ARCHIVE_OK)
      break;
    if(w->spent > RAR_TRY_BUDGET || w->rc->spent > RAR_ALL_BUDGET)
      break;
  }
done:
  archive_read_free(a);
  free(f.buf);
  return result;
}

/* One pass of libarchive over the archive as its pieces lay it out, to end (cut: an
   archive cut short there, given the end header it is saved with): each of the first
   limit files marked in need unpacked and checked against its CRC-32 (a link is
   libarchive's to read, not checked). The first that fails, or that libarchive couldn't
   reach, or limit; file_count + 1 when out of memory. */
static unsigned int unpack_files(rar_walk_t *w, const uint64_t end, const int cut, unsigned char *need,
    const unsigned int limit)
{
  struct archive *a = archive_read_new();
  struct archive_entry *e;
  rar_view_t v;
  rar_feed_t f;
  la_int64_t prev = -1;
  unsigned int k = 0;
  unsigned int last = 0;
  unsigned int bad = limit;
  int any = 0;
  int first = 1;
  unsigned int i;
  for(i = 0; i < limit; i++)
    if(need[i])
    {
      last = i;
      any = 1;
    }
  if(!any)
  {
    archive_read_free(a);
    return limit;
  }
  if(a == NULL)
    return w->file_count + 1;
  v.w = w;
  v.b = UINT64_MAX;
  v.c = 0;
  f.v = &v;
  f.pos = 0;
  f.end = end;
  f.tail = !cut ? NULL : w->v5 ? END5 : END4;
  f.tail_size = !cut ? 0 : w->v5 ? sizeof(END5) : sizeof(END4);
  f.buf = malloc(RAR_FEED);
  if(f.buf == NULL)
  {
    archive_read_free(a);
    return w->file_count + 1;
  }
  if(w->v5)
    archive_read_support_format_rar5(a);
  else
    archive_read_support_format_rar(a);
  archive_read_set_read_callback(a, feed_read);
  archive_read_set_skip_callback(a, feed_skip);
  archive_read_set_seek_callback(a, feed_seek);
  archive_read_set_callback_data(a, &f);
  if(archive_read_open1(a) == ARCHIVE_OK)
    while(k <= last)
    {
      la_int64_t at;
      int r = archive_read_next_header(a, &e);
      if(r != ARCHIVE_OK && r != ARCHIVE_WARN)
        break;
      /* (libarchive gives the first entry's place as 0) */
      at = archive_read_header_position(a);
      /* a header that isn't past the last one: libarchive stuck on a broken one */
      if(at <= prev)
        break;
      prev = at;
      if(first && at == 0)
        at = (la_int64_t)w->files[0].x;
      first = 0;
      while(k <= last && w->files[k].x < (uint64_t)at)
        k++;
      if(k > last)
        break;
      if(w->files[k].x == (uint64_t)at && need[k] && archive_entry_filetype(e) == AE_IFREG
          && archive_entry_hardlink(e) == NULL)
      {
        uint32_t crc = 0;
        uint64_t size = 0;
        unsigned int empty = 0;
        int ok = 1;
        for(;;)
        {
          const void *block;
          size_t length;
          la_int64_t offset;
          r = archive_read_data_block(a, &block, &length, &offset);
          if(r == ARCHIVE_EOF)
            break;
          /* an empty block's offset can be unset (see unpacks) */
          if((r == ARCHIVE_OK || r == ARCHIVE_WARN) && length == 0 && ++empty <= RAR_EMPTY_BLOCKS)
            continue;
          if((r != ARCHIVE_OK && r != ARCHIVE_WARN) || length == 0 || (uint64_t)offset != size
              || w->rc->checked + length > RAR_CHECK_BUDGET)
          {
            ok = 0;
            break;
          }
          crc = rebuild_crc32(crc, block, length);
          size += length;
          w->rc->checked += length;
        }
        if(!ok || crc != w->files[k].h.crc || (!w->files[k].h.unknown_size && size != w->files[k].h.unpacked))
        {
          bad = k;
          break;
        }
        need[k] = 0;
        w->files[k].checked = 1;
        k++;
        continue;
      }
      if(w->files[k].x == (uint64_t)at)
        need[k] = 0;
      if(archive_entry_filetype(e) != AE_IFDIR && archive_read_data_skip(a) != ARCHIVE_OK)
        break;
    }
  archive_read_free(a);
  free(f.buf);
  /* a file libarchive never reached */
  for(i = 0; i < bad; i++)
    if(need[i])
      return i;
  return bad;
}
#else
static unsigned int unpack_files(rar_walk_t *w, const uint64_t end, const int cut, unsigned char *need,
    const unsigned int limit)
{
  /* built without libarchive: packed files are kept as they lie */
  (void)w;
  (void)end;
  (void)cut;
  (void)need;
  return limit;
}

static int unpacks(rar_walk_t *w, const rar_view_t *v, const uint64_t x, const rar_hdr_t *h, const uint64_t end)
{
  /* built without libarchive: packed data can't be checked */
  (void)w;
  (void)v;
  (void)x;
  (void)h;
  (void)end;
  return 0;
}
#endif

const char *rebuild_rar_library(void)
{
#ifdef SALVOR_HAVE_LIBARCHIVE
  static char version[32];
  const int n = archive_version_number();
  snprintf(version, sizeof(version), "%d.%d.%d", n / 1000000, n / 1000 % 1000, n % 1000);
  return version;
#else
  return "none";
#endif
}

/* ---- the place of a break ---------------------------------------------------------------- */

/* RAR 5's packed data, from d to e as v lays it out: whether its blocks' headers line up,
   each checking out, the last one marked so and ending at e. */
static int blocks_line_up(const rar_view_t *v, uint64_t d, const uint64_t e)
{
  unsigned int count = 0;
  while(d < e && count < 1000000)
  {
    unsigned char q[5];
    unsigned int bytes;
    unsigned int check;
    uint64_t size = 0;
    unsigned int k;
    if(e - d < 3 || view_read(v, d, q, e - d < 5 ? (size_t)(e - d) : 5) < 3)
      return 0;
    bytes = ((q[0] >> 3) & 3) + 1;
    if(bytes > 3 || e - d < 2 + bytes)
      return 0;
    check = 0x5a ^ q[0];
    for(k = 0; k < bytes; k++)
    {
      check ^= q[2 + k];
      size |= (uint64_t)q[2 + k] << (8 * k);
    }
    if((check & 0xff) != q[1])
      return 0;
    d += 2 + bytes + size;
    if(q[0] & 0x40)
      return d == e;
    count++;
  }
  return 0;
}

/* Whether the data of the file whose header is at x (h, data from d to e) checks out, laid
   out as v. 1 yes, 0 no, -1 out of memory. */
static int checks_out(rar_walk_t *w, const rar_view_t *v, const uint64_t x, const rar_hdr_t *h,
    const uint64_t d, const uint64_t e)
{
  if(!h->has_crc || h->encrypted)
    return 0;
  /* a part going on in the next volume: the CRC of its packed data; data kept as it is:
     the CRC of the file (a last part's is of the whole file, in every volume) */
  if(h->split_after || (h->stored && !h->split_before))
  {
    uint32_t crc = 0;
    uint64_t at = d;
    while(at < e)
    {
      size_t n = e - at < RAR_HEAD_MAX ? (size_t)(e - at) : RAR_HEAD_MAX;
      if(view_read(v, at, w->buf, n) != n)
        return 0;
      crc = rebuild_crc32(crc, w->buf, n);
      at += n;
      w->spent += n;
      w->rc->spent += n;
      if(w->spent > RAR_TRY_BUDGET || w->rc->spent > RAR_ALL_BUDGET)
        return 0;
    }
    return crc == h->crc;
  }
  if(h->split_before || !h->packed_ok || h->dir)
    return 0;
  if(w->v5 && !blocks_line_up(v, d, e))
    return 0;
  return unpacks(w, v, x, h, e + 64);
}

/* The files of an archive about to be listed (size bytes, as its pieces lay it out),
   each checked against its CRC-32 unless that was done at a break: a header found where
   the piece before puts it says nothing of the data before it, which another file can
   have taken the place of. Data stored as it is, and volumes' parts, are checked here;
   packed files are unpacked by libarchive, in one pass. A file nothing can check (the
   last part of one split over volumes, one with only a BLAKE2 hash, an encrypted one, a
   packed one without libarchive) is kept as it lies. cut: the archive is cut short at
   size. The first file that fails, or file_count; file_count + 1 when out of memory. */
static unsigned int check_files(rar_walk_t *w, const uint64_t size, const int cut)
{
  rar_view_t v;
  unsigned char *need = calloc(w->file_count + 1, 1);
  unsigned int bad = w->file_count;
  unsigned int i;
  if(need == NULL)
    return w->file_count + 1;
  v.w = w;
  v.b = UINT64_MAX;
  v.c = 0;
  for(i = 0; i < w->file_count && bad == w->file_count; i++)
  {
    const rar_file_t *f = &w->files[i];
    const rar_hdr_t *h = &f->h;
    const uint64_t d = f->x + h->size;
    if(f->checked || h->dir || !h->has_crc || h->encrypted)
      continue;
    if(h->split_after || (h->stored && !h->split_before))
    {
      uint32_t crc = 0;
      uint64_t at = d;
      while(at < d + h->data)
      {
        const size_t n = d + h->data - at < RAR_HEAD_MAX ? (size_t)(d + h->data - at) : RAR_HEAD_MAX;
        if(view_read(&v, at, w->buf, n) != n || w->rc->checked + n > RAR_CHECK_BUDGET)
          break;
        crc = rebuild_crc32(crc, w->buf, n);
        w->rc->checked += n;
        at += n;
      }
      if(at < d + h->data || crc != h->crc)
        bad = i;
      else
        w->files[i].checked = 1;
    }
    else if(!h->split_before && h->packed_ok)
      need[i] = 1;
  }
  i = unpack_files(w, size, cut, need, bad);
  free(need);
  return i;
}

/* Whether check_files checks this file against its CRC-32, rather than keeping it as it
   lies. */
static int can_check(const rar_hdr_t *h)
{
  if(h->kind != K_FILE || h->dir || !h->has_crc || h->encrypted)
    return 0;
  if(h->split_after || (h->stored && !h->split_before))
    return 1;
#ifdef SALVOR_HAVE_LIBARCHIVE
  return !h->split_before && h->packed_ok;
#else
  return 0;
#endif
}

typedef struct
{
  uint64_t at;
  uint64_t distance;
} rar_cand_t;

static int by_distance(const void *a, const void *b)
{
  const rar_cand_t *x = (const rar_cand_t *)a;
  const rar_cand_t *y = (const rar_cand_t *)b;
  return x->distance < y->distance ? -1 : x->distance > y->distance;
}

/* The file whose header is at x (h) breaks off before its data ends at e, where the next
   header should be: the piece that carries the archive on, found by that header, and
   the place of the break, found by the file's CRC-32. 1 placed (a part added), 0 not,
   -1 out of memory. */
static int place_break(rar_walk_t *w, const uint64_t x, const rar_hdr_t *h)
{
  rar_ctx_t *rc = w->rc;
  const rar_seg_t *last = &w->segs[w->seg_count - 1];
  const uint64_t x0 = last->from;
  const uint64_t c0 = last->at;
  const uint64_t d = x + h->size;
  const uint64_t e = d + h->data;
  const uint64_t room = usable_from(rc, c0);
  const uint64_t want = c0 + (e - x0);
  const uint32_t res = res_of(rc, want);
  rar_cand_t cand[RAR_CANDIDATES];
  unsigned int count = 0;
  uint64_t b_first;
  uint64_t b_last;
  size_t i;
  unsigned int k;
  w->spent = 0;
  /* the break lies in the data, past the header read from this piece, on a block */
  if(h->data == 0 || x0 + room <= d)
    return 0;
  b_first = d + mod_of((int64_t)(rc->origin - (c0 + (d - x0))), rc->block);
  b_last = x0 + room < e ? x0 + room : e - 1;
  if(b_first > b_last)
    return 0;
  /* headers that may be the next one: as far from a block as it would be unbroken */
  for(i = 0; i < rc->mark_count; i++)
  {
    const rar_at_t *m = &rc->marks[i];
    uint64_t distance;
    if(m->v5 != w->v5 || m->at == want || res_of(rc, m->at) != res)
      continue;
    /* its piece starts at a block at least as far before it as the data left */
    if(m->at < e - b_last)
      continue;
    distance = m->at > want ? m->at - want : want - m->at;
    if(count < RAR_CANDIDATES)
    {
      cand[count].at = m->at;
      cand[count].distance = distance;
      count++;
    }
    else
    {
      /* (not "far": Windows' headers make that a macro) */
      unsigned int worst = 0;
      for(k = 1; k < count; k++)
        if(cand[k].distance > cand[worst].distance)
          worst = k;
      if(distance < cand[worst].distance)
      {
        cand[worst].at = m->at;
        cand[worst].distance = distance;
      }
    }
  }
  qsort(cand, count, sizeof(rar_cand_t), by_distance);
  for(k = 0; k < count; k++)
  {
    const uint64_t at = cand[k].at;
    uint64_t b;
    for(b = b_last - mod_of((int64_t)(b_last - b_first), rc->block); b >= b_first && b <= b_last; b -= rc->block)
    {
      const uint64_t c = at - (e - b);
      rar_view_t v;
      rar_hdr_t next;
      int r;
      /* the piece from c holds the rest of the data and the next header, in free space,
         clear of the piece before */
      if(usable_from(rc, c) < (e - b) + 7)
        continue;
      if(c < c0 + (b - x0) && at + 7 > c0)
        continue;
      v.w = w;
      v.b = b;
      v.c = c;
      if(header_at(w, &v, e, &next) == 0)
        continue;
      r = checks_out(w, &v, x, h, d, e);
      if(r < 0)
        return -1;
      if(r > 0)
      {
        DBG("rar: %llu: break at %llu, carried on at %llu (header at %llu)\n", (unsigned long long)w->start,
            (unsigned long long)b, (unsigned long long)c, (unsigned long long)at);
        return add_seg(w, b, c) < 0 ? -1 : 1;
      }
      if(w->spent > RAR_TRY_BUDGET || rc->spent > RAR_ALL_BUDGET)
        return 0;
      if(b < rc->block)
        break;
    }
  }
  return 0;
}

/* ---- an archive -------------------------------------------------------------------------- */

static int rebuild_archive(rar_ctx_t *rc, const rar_at_t *s, const rebuild_out_t *out, rebuild_chain_stats_t *stats)
{
  rar_walk_t w;
  rar_hdr_t h;
  rar_view_t v;
  uint64_t x;
  uint64_t size = 0;
  unsigned int headers = 0;
  unsigned int files = 0;
  unsigned int joins = 0;
  int to_end = 0;
  int result = 0;
  memset(&w, 0, sizeof(w));
  w.rc = rc;
  w.v5 = s->v5;
  w.start = s->at;
  w.buf = malloc(RAR_HEAD_MAX);
  if(w.buf == NULL || add_seg(&w, 0, s->at) < 0)
  {
    result = -1;
    goto done;
  }
  v.w = &w;
  v.b = UINT64_MAX;
  v.c = 0;
  x = w.v5 ? 8 : 7;
  if(header_at(&w, &v, x, &h) == 0 || h.kind != K_MAIN || h.encrypted)
  {
    DBG("rar: %llu: no main header, or headers encrypted\n", (unsigned long long)s->at);
    stats->broken++;
    goto done;
  }
  x += h.size + h.data;
  for(;;)
  {
    uint64_t e;
    rar_hdr_t next;
    if(stopping(out))
    {
      stats->stopped = 1;
      goto done;
    }
    if(++headers > RAR_HEADERS_MAX || header_at(&w, &v, x, &h) == 0 || h.kind == K_CRYPT)
      break;
    if(h.kind == K_END)
    {
      to_end = 1;
      size = x + h.size;
      break;
    }
    if(h.kind == K_FILE && w.first_file == 0)
      w.first_file = x;
    e = x + h.size + h.data;
    /* unbroken: the next header where this piece puts it (the data before it is
       checked if the archive is listed) */
    if(usable_from(rc, w.segs[w.seg_count - 1].at) >= e - w.segs[w.seg_count - 1].from + 7
        && header_at(&w, &v, e, &next) != 0)
    {
      if(h.kind == K_FILE && add_file(&w, x, &h, 0) < 0)
      {
        result = -1;
        goto done;
      }
      x = e;
      continue;
    }
    {
      const int r = place_break(&w, x, &h);
      if(r < 0)
      {
        result = -1;
        goto done;
      }
      if(r == 0)
      {
        /* nothing carries it on, but the break may lie past this file's data, in the
           next header: a file that lies whole in this piece and can be checked is kept,
           the archive cut short after it (check_files drops it if the break is in its
           data) */
        const rar_seg_t *last = &w.segs[w.seg_count - 1];
        if(can_check(&h) && usable_from(rc, last->at) >= e - last->from)
        {
          if(add_file(&w, x, &h, 0) < 0)
          {
            result = -1;
            goto done;
          }
          x = e;
        }
        break;
      }
    }
    if(h.kind == K_FILE && add_file(&w, x, &h, 1) < 0)
    {
      result = -1;
      goto done;
    }
    x = e;
  }
  if(!to_end)
    size = x;
  {
    const uint64_t listed = out->listed != NULL ? out->listed(out->ctx, s->at) : 0;
    unsigned int kept = w.file_count;
    unsigned int unchecked = 0;
    int whole;
    int list;
    unsigned int i;
    /* PhotoRec keeps a RAR file up to the last end header it finds of the kind it looks
       for: a whole archive it hasn't listed at its size (a volume's end header differs) is
       listed here, and so is one cut short before a break that was never joined (what
       PhotoRec has there runs on past the break, if it has kept anything) */
#define RAR_LISTED() (joins > 0 || (whole && listed != size) || (!to_end && files > 0 && listed != size))
    for(i = 1; i < w.seg_count; i++)
      if(w.segs[i].from < size)
        joins++;
    for(i = 0; i < w.file_count; i++)
      if(!w.files[i].h.dir)
        files++;
    whole = to_end && joins == 0;
    list = RAR_LISTED() && !stopping(out);
    if(list)
    {
      /* every file it keeps checked, the archive ending before the first that fails */
      kept = check_files(&w, size, !to_end);
      if(kept > w.file_count)
      {
        result = -1;
        goto done;
      }
      if(kept < w.file_count)
      {
        DBG("rar: %llu: the file at %llu doesn't check out\n", (unsigned long long)s->at,
            (unsigned long long)w.files[kept].x);
        size = w.files[kept].x;
        to_end = 0;
        joins = 0;
        files = 0;
        for(i = 1; i < w.seg_count; i++)
          if(w.segs[i].from < size)
            joins++;
        for(i = 0; i < kept; i++)
          if(!w.files[i].h.dir)
            files++;
        whole = 0;
        list = RAR_LISTED();
      }
    }
#undef RAR_LISTED
    for(i = 0; i < kept && i < w.file_count; i++)
      if(!w.files[i].h.dir && !w.files[i].checked)
        unchecked++;
    if(to_end && joins == 0)
      stats->whole++;
    else
      stats->broken++;
    DBG("rar: %llu: %u pieces, %u files (%u unchecked)%s, %llu bytes tried in all\n", (unsigned long long)s->at,
        w.seg_count, files, unchecked, to_end ? ", to its end" : ", cut short", (unsigned long long)rc->spent);
    if(list)
    {
      rebuild_piece_t *pieces = malloc(w.seg_count * sizeof(rebuild_piece_t));
      rebuild_file_t rf;
      unsigned int i;
      unsigned int count = 0;
      if(pieces == NULL)
      {
        result = -1;
        goto done;
      }
      for(i = 0; i < w.seg_count; i++)
      {
        const uint64_t to = i + 1 < w.seg_count && w.segs[i + 1].from < size ? w.segs[i + 1].from : size;
        if(to <= w.segs[i].from)
          continue;
        if(count > 0 && pieces[count - 1].offset + pieces[count - 1].length == w.segs[i].at)
          pieces[count - 1].length += to - w.segs[i].from;
        else
        {
          pieces[count].offset = w.segs[i].at;
          pieces[count].length = to - w.segs[i].from;
          count++;
        }
      }
      memset(&rf, 0, sizeof(rf));
      rf.ext = "rar";
      rf.header = "own";
      rf.pieces = pieces;
      rf.piece_count = count;
      if(!to_end)
      {
        rf.tail = w.v5 ? END5 : END4;
        rf.tail_size = w.v5 ? sizeof(END5) : sizeof(END4);
      }
      rf.size = size + rf.tail_size;
      rf.proven = joins;
      rf.parts = files;
      rf.parts_total = to_end ? files : 0;
      rf.unchecked = unchecked;
      rf.first_offset = s->at;
      rf.picture = to_end ? 1.0 : 0.0;
      out->file(out->ctx, &rf);
      stats->unchecked += unchecked;
      if(whole)
        stats->missed++;
      else
      {
        stats->joins += joins;
        stats->proven += joins;
        if(to_end)
          stats->files++;
        else
          stats->partial++;
      }
      /* an archive rebuilt keeps its pieces from the others */
      for(i = 0; i < count; i++)
        if(claim(rc, pieces[i].offset, pieces[i].offset + pieces[i].length) < 0)
          result = -1;
      free(pieces);
    }
  }
done:
  free(w.segs);
  free(w.files);
  free(w.buf);
  return result;
}

/* ---- the plug-in ------------------------------------------------------------------- */

static int by_place(const void *a, const void *b)
{
  const rar_at_t *x = (const rar_at_t *)a;
  const rar_at_t *y = (const rar_at_t *)b;
  return x->at < y->at ? -1 : x->at > y->at;
}

rar_ctx_t *rar_new(const reader_t *disk, const rebuild_range_t *ranges, const unsigned int range_count,
    const unsigned int block, const uint64_t origin)
{
  rar_ctx_t *rc = calloc(1, sizeof(*rc));
  if(rc == NULL)
    return NULL;
  rc->disk = *disk;
  rc->ranges = ranges;
  rc->range_count = range_count;
  rc->block = block;
  rc->origin = origin;
  return rc;
}

int rar_finish(rar_ctx_t *rc, const rebuild_out_t *out, rebuild_chain_stats_t *stats)
{
  size_t i;
  size_t k = 0;
  /* noted as they were found, which isn't quite in order where two formats' headers lie
     a few bytes apart */
  qsort(rc->marks, rc->mark_count, sizeof(rar_at_t), by_place);
  for(i = 0; i < rc->mark_count; i++)
    if(k == 0 || rc->marks[k - 1].at != rc->marks[i].at)
      rc->marks[k++] = rc->marks[i];
  rc->mark_count = k;
  DBG("rar: %zu archives, %zu headers%s\n", rc->start_count, rc->mark_count, rc->full ? " (more not noted)" : "");
  for(i = 0; i < rc->start_count; i++)
  {
    if(stopping(out))
    {
      stats->stopped = 1;
      return 0;
    }
    if(out->progress != NULL)
      out->progress(out->ctx, "rar", i + 1, rc->start_count);
    stats->found++;
    if(rebuild_archive(rc, &rc->starts[i], out, stats) < 0)
      return -1;
  }
  return 0;
}

int rar_no_memory(const rar_ctx_t *rc)
{
  return rc->no_memory;
}

void rar_free(rar_ctx_t *rc)
{
  free(rc->starts);
  free(rc->marks);
  free(rc->claims);
  free(rc);
}
