/*
 * salvor-engine — Rebuild fragmented files: 7z archives.
 *
 * A 7z archive starts with 32 bytes that say where its header lies, how long it is and
 * its CRC-32. The header, at the end, lists the archive's folders: each one's packed
 * stream, how it was packed and what it unpacks to, with a CRC-32 for each file (7-Zip
 * packs the header too, with its own CRC-32). The header is found by that CRC among the
 * places that look like one a whole number of blocks from the archive's start; then
 * each folder's packed stream is unpacked from where it starts, through the pieces
 * found so far (rebuild_lzma.c).
 *
 * LZMA2, 7-Zip's way of packing since long ago, comes in chunks of at most 64 KiB, each
 * ending exactly where its header says with its range coder finished: data that isn't
 * what the encoder wrote passes a chunk's end all but never, and unpacking it goes wrong
 * within a kilobyte or so as a rule. Where unpacking goes wrong, the break lies at one
 * of the blocks just before, and the piece after it is the one with which unpacking
 * reaches the next chunk's end: the piece the header lies in, then the blocks nearby,
 * the nearest first. A piece that unpacks a long way before going wrong may be right
 * with another break after it, and is tried with one; such guesses are tried farthest
 * ahead first, set back at each join by as far as the wrong pieces tried there went by
 * chance. LZMA (older 7-Zip) has no chunks: a piece is taken once 16 KiB unpack after
 * it. Data LZMA2 keeps as it is (what didn't pack smaller) isn't checked by unpacking:
 * a break in it is placed by the CRC-32s at the end, one per such run of data. The
 * CRC-32 of every file proves it all.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define _FILE_OFFSET_BITS 64
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "rebuild_int.h"
#include "rebuild_lzma.h"

#ifdef SALVOR_REBUILD_DEBUG
#include <stdio.h>
#define DBG(...) fprintf(stderr, __VA_ARGS__)
#else
#define DBG(...) do { } while(0)
#endif

/* Signature headers, and places that look like the start of a header, noted while the
   space is read (32 and 8 bytes each). */
#define SZ_HEADS_MAX (1u << 20)
#define SZ_ENDS_MAX (4u << 20)
/* Headers read up to this size, packed or not. */
#define SZ_HEADER_MAX (16u << 20)
/* Places a header may lie that are tried for one archive. */
#define SZ_ENDS_TRIED 4u
/* A folder that needs more than this kept of what it unpacked to (its dictionary, or
   all of it when that is less) isn't followed. */
#define SZ_DICT_MAX (256u << 20)
/* Unpacking goes at most this far past the latest state checked before a state is
   kept anyway; twice this is kept on top of the dictionary. */
#define SZ_SLACK (8u << 20)
/* LZMA, with no chunks to check by: a state is taken as checked once unpacking has gone
   SZ_MARGIN past it without error, so that a break just before it is still looked for.
   A piece is taken when the state SZ_EVIDENCE into it is checked; unbroken, the stream
   is checked SZ_STEP at a time. */
#define SZ_MARGIN (8u << 10)
#define SZ_EVIDENCE (8u << 10)
#define SZ_STEP (64u << 10)
/* Blocks tried on each side of the end of the piece before a break, and how far before
   where unpacking went wrong the break is looked for (an uncompressed chunk is checked
   only at its end, up to 64 KiB on). */
#define SZ_NEAR 4096u
#define SZ_BACK (68u << 10)
/* A piece that unpacks this far past its join before going wrong may be right, with
   another break after it: the farthest so many at a block are carried on, and so many
   such guesses kept. */
#define SZ_SURVIVE (2u << 10)
#define SZ_SURVIVORS 8u
#define SZ_GUESSES 64u
/* What a guess is set back for each join it makes (see ahead): about as far as the
   luckiest of the thousands of wrong pieces tried at a block unpacks. */
#define SZ_TOLL (12u << 10)
/* Unpacks to settle a folder's joins inside data stored as it is (see settle). */
#define SZ_SETTLE_MAX 64u
/* Packed bytes unpacked while pieces are tried: for one break, and for all. */
#define SZ_TRY_BUDGET (64ull << 20)
#define SZ_ALL_BUDGET (16ull << 30)
/* An unbroken archive this size or larger is taken as whole without unpacking it. */
#define SZ_VERIFY_MAX (1ull << 30)

#define HOLE UINT64_MAX

/* ======================================================================================
   What is noted while the space is read.
   ====================================================================================== */

typedef struct
{
  uint64_t at;              /* on the disk */
  uint64_t next_offset;     /* where its header lies, after these 32 bytes */
  uint64_t next_size;
  uint32_t next_crc;
} sz_head_t;

typedef struct
{
  uint64_t start;
  uint64_t end;
} sz_claim_t;

struct sevenz_ctx
{
  reader_t disk;
  const rebuild_range_t *ranges;
  unsigned int range_count;
  unsigned int block;
  uint64_t origin;
  uint64_t scanned_to;
  sz_head_t *heads;
  size_t head_count;
  size_t head_room;
  uint64_t *ends;           /* where a header may start */
  size_t end_count;
  size_t end_room;
  sz_claim_t *claims;       /* pieces of archives rebuilt and proven */
  size_t claim_count;
  size_t claim_room;
  uint64_t spent;
  int full;
  int no_memory;
};

static uint32_t le32(const unsigned char *p)
{
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t le64(const unsigned char *p)
{
  return (uint64_t)le32(p) | (uint64_t)le32(p + 4) << 32;
}

static uint32_t crc_of(const unsigned char *p, const size_t n)
{
  uLong c = crc32(0L, Z_NULL, 0);
  size_t done = 0;
  while(done < n)
  {
    const size_t k = n - done > (1u << 30) ? (1u << 30) : n - done;
    c = crc32(c, p + done, (uInt)k);
    done += k;
  }
  return (uint32_t)c;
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

static uint32_t res_of(const sevenz_ctx_t *sc, const uint64_t x)
{
  return (uint32_t)mod_of((int64_t)(x - sc->origin), sc->block);
}

static int stopping(const rebuild_out_t *out)
{
  return out != NULL && out->stop != NULL && out->stop(out->ctx);
}

/* ---- reading a header ---------------------------------------------------------------- */

typedef struct
{
  const unsigned char *p;
  size_t n;
  size_t i;
  int bad;
} rd_t;

static unsigned int rd_byte(rd_t *r)
{
  if(r->i >= r->n)
  {
    r->bad = 1;
    return 0;
  }
  return r->p[r->i++];
}

/* A 7z number: the first byte's high bits say how many bytes follow. */
static uint64_t rd_number(rd_t *r)
{
  const unsigned int first = rd_byte(r);
  unsigned int mask = 0x80;
  uint64_t value = 0;
  unsigned int i;
  for(i = 0; i < 8; i++)
  {
    if((first & mask) == 0)
      return value | ((uint64_t)(first & (mask - 1)) << (8 * i));
    value |= (uint64_t)rd_byte(r) << (8 * i);
    mask >>= 1;
  }
  return value;
}

static uint32_t rd_u32(rd_t *r)
{
  uint32_t v = 0;
  unsigned int i;
  for(i = 0; i < 4; i++)
    v |= (uint32_t)rd_byte(r) << (8 * i);
  return v;
}

static void rd_skip(rd_t *r, const uint64_t n)
{
  if(n > r->n - r->i)
  {
    r->bad = 1;
    r->i = r->n;
  }
  else
    r->i += (size_t)n;
}

/* The start of a header, as 7-Zip writes one: packed (its streams' pack info, one
   stream, then its size), or not (the main streams' pack info). */
static int header_like(const unsigned char *q, const size_t avail)
{
  rd_t r;
  unsigned int a;
  r.p = q;
  r.n = avail;
  r.i = 0;
  r.bad = 0;
  a = rd_byte(&r);
  if(a == 0x17)
  {
    if(rd_byte(&r) != 0x06)
      return 0;
    rd_number(&r);
    if(rd_byte(&r) != 0x01)
      return 0;
    return rd_byte(&r) == 0x09 && !r.bad;
  }
  if(a == 0x01)
  {
    if(rd_byte(&r) != 0x04 || rd_byte(&r) != 0x06)
      return 0;
    rd_number(&r);
    if(rd_number(&r) == 0)
      return 0;
    return rd_byte(&r) == 0x09 && !r.bad;
  }
  return 0;
}

/* ---- noting ---------------------------------------------------------------------------- */

static void note_head(sevenz_ctx_t *sc, const unsigned char *q, const uint64_t at)
{
  static const unsigned char magic[6] = { '7', 'z', 0xBC, 0xAF, 0x27, 0x1C };
  sz_head_t h;
  if(memcmp(q, magic, 6) != 0 || q[6] != 0 || crc_of(q + 12, 20) != le32(q + 8))
    return;
  h.at = at;
  h.next_offset = le64(q + 12);
  h.next_size = le64(q + 20);
  h.next_crc = le32(q + 28);
  if(h.next_size == 0 || h.next_size > SZ_HEADER_MAX || h.next_offset > sc->disk.size)
    return;
  if(sc->head_count >= SZ_HEADS_MAX)
  {
    sc->full = 1;
    return;
  }
  if(grow((void **)&sc->heads, &sc->head_room, sc->head_count, sizeof(sz_head_t)) < 0)
  {
    sc->no_memory = 1;
    return;
  }
  sc->heads[sc->head_count++] = h;
}

static void note_end(sevenz_ctx_t *sc, const uint64_t at)
{
  if(sc->end_count > 0 && sc->ends[sc->end_count - 1] == at)
    return;
  if(sc->end_count >= SZ_ENDS_MAX)
  {
    sc->full = 1;
    return;
  }
  if(grow((void **)&sc->ends, &sc->end_room, sc->end_count, sizeof(uint64_t)) < 0)
  {
    sc->no_memory = 1;
    return;
  }
  sc->ends[sc->end_count++] = at;
}

/* A header may start at x (p holds the chunk from offset, n bytes). */
static void maybe_end(sevenz_ctx_t *sc, const unsigned char *p, const size_t n, const uint64_t offset, const uint64_t x,
    const uint64_t range_end)
{
  unsigned char buf[32];
  const unsigned char *q;
  size_t avail;
  if(x < sc->scanned_to || x >= range_end)
    return;
  if(x >= offset && x - offset + sizeof(buf) <= n)
  {
    q = p + (x - offset);
    avail = sizeof(buf);
  }
  else
  {
    const int got = read_at(&sc->disk, buf, sizeof(buf), x);
    if(got <= 0)
      return;
    q = buf;
    avail = (size_t)got;
  }
  if(header_like(q, avail))
    note_end(sc, x);
}

void sevenz_chunk(void *ctx, const unsigned char *p, const size_t n, const uint64_t offset, const uint64_t range_end)
{
  sevenz_ctx_t *sc = (sevenz_ctx_t *)ctx;
  uint64_t at;
  size_t j;
  if(sc->no_memory)
    return;
  /* archives start on a block */
  at = offset < sc->scanned_to ? sc->scanned_to : offset;
  at += mod_of((int64_t)(sc->origin - at), sc->block);
  for(; at < offset + n && at < range_end && !sc->no_memory; at += sc->block)
  {
    const unsigned char *q = p + (at - offset);
    unsigned char buf[32];
    if(q[0] != '7')
      continue;
    if(offset + n - at < 32)
    {
      if(range_end - at < 32 || read_at(&sc->disk, buf, 32, at) != 32)
        continue;
      q = buf;
    }
    note_head(sc, q, at);
  }
  /* a header's start anywhere: its third or second byte is 06 */
  for(j = 0; j < n && !sc->no_memory; j++)
  {
    const unsigned char *s = memchr(p + j, 0x06, n - j);
    uint64_t x;
    unsigned char before[2];
    if(s == NULL)
      break;
    j = (size_t)(s - p);
    x = offset + j;
    if(j >= 2)
    {
      before[0] = p[j - 2];
      before[1] = p[j - 1];
    }
    else if(x >= 2 && read_at(&sc->disk, before, 2, x - 2) == 2)
      ;
    else
      continue;
    if(before[1] == 0x17)
      maybe_end(sc, p, n, offset, x - 1, range_end);
    else if(before[0] == 0x01 && before[1] == 0x04)
      maybe_end(sc, p, n, offset, x - 2, range_end);
  }
  if(offset + n > sc->scanned_to)
    sc->scanned_to = offset + n;
}

/* ---- where an archive may lie --------------------------------------------------------- */

static const rebuild_range_t *range_of(const sevenz_ctx_t *sc, const uint64_t x)
{
  unsigned int a = 0;
  unsigned int b = sc->range_count;
  while(a < b)
  {
    const unsigned int m = a + (b - a) / 2;
    if(sc->ranges[m].end < x)
      a = m + 1;
    else
      b = m;
  }
  return a < sc->range_count && sc->ranges[a].start <= x ? &sc->ranges[a] : NULL;
}

static size_t claim_after(const sevenz_ctx_t *sc, const uint64_t x)
{
  size_t a = 0;
  size_t b = sc->claim_count;
  while(a < b)
  {
    const size_t m = a + (b - a) / 2;
    if(sc->claims[m].end <= x)
      a = m + 1;
    else
      b = m;
  }
  return a;
}

/* How many bytes from d an archive may use: to the end of d's range or another's claim. */
static uint64_t usable_from(const sevenz_ctx_t *sc, const uint64_t d)
{
  const rebuild_range_t *r = range_of(sc, d);
  uint64_t end;
  size_t k;
  if(r == NULL)
    return 0;
  end = r->end + 1;
  k = claim_after(sc, d);
  if(k < sc->claim_count && sc->claims[k].start < end)
  {
    if(sc->claims[k].start <= d)
      return 0;
    end = sc->claims[k].start;
  }
  return end - d;
}

static int claim(sevenz_ctx_t *sc, const uint64_t start, const uint64_t end)
{
  size_t k;
  if(end <= start)
    return 0;
  if(grow((void **)&sc->claims, &sc->claim_room, sc->claim_count, sizeof(sz_claim_t)) < 0)
    return -1;
  k = claim_after(sc, start);
  memmove(&sc->claims[k + 1], &sc->claims[k], (sc->claim_count - k) * sizeof(sz_claim_t));
  sc->claims[k].start = start;
  sc->claims[k].end = end;
  sc->claim_count++;
  return 0;
}

/* ======================================================================================
   An archive's header: its folders, and the files in each.
   ====================================================================================== */

enum { M_COPY = 0, M_LZMA, M_LZMA2, M_OTHER };

typedef struct
{
  int method;
  unsigned char props[5];
  int bcj;                  /* a BCJ (x86) filter on what it unpacks to */
  int supported;
  uint64_t pack_at;         /* its packed stream, in the archive */
  uint64_t pack_size;
  uint64_t coder_size;      /* what LZMA unpacks it to */
  uint64_t size;            /* and what it is in the end */
  int has_crc;
  uint32_t crc;
  unsigned int first_file;  /* its files, among the archive's files with data */
  unsigned int files;
} sz_folder_t;

typedef struct
{
  uint64_t size;
  int has_crc;
  uint32_t crc;
} sz_file_t;

typedef struct
{
  sz_folder_t *folders;
  unsigned int folder_count;
  sz_file_t *files;
  unsigned int file_count;
} sz_layout_t;

static void layout_free(sz_layout_t *l)
{
  free(l->folders);
  free(l->files);
  memset(l, 0, sizeof(*l));
}

#define CODERS_MAX 64u

typedef struct
{
  uint64_t id;
  unsigned int ins;
  unsigned int outs;
  const unsigned char *props;
  unsigned int props_len;
} sz_coder_t;

/* One folder's coders. f->method and the rest say whether it can be followed; *outs its
   out streams (a size for each follows later), *packed its packed streams, *final which
   out stream is what it unpacks to, *main_out which LZMA's. 0, or -1 when it can't be read. */
static int rd_folder(rd_t *r, sz_folder_t *f, unsigned int *outs, unsigned int *packed, unsigned int *final,
    unsigned int *main_out)
{
  sz_coder_t c[CODERS_MAX];
  const uint64_t count = rd_number(r);
  unsigned int ins = 0;
  unsigned int i;
  unsigned int bound_in[CODERS_MAX];
  unsigned int bound_out[CODERS_MAX];
  unsigned int pairs;
  memset(f, 0, sizeof(*f));
  f->method = M_OTHER;
  *outs = 0;
  if(count == 0 || count > CODERS_MAX)
    return -1;
  for(i = 0; i < count; i++)
  {
    const unsigned int flag = rd_byte(r);
    const unsigned int id_len = flag & 0x0F;
    unsigned int k;
    if(flag & 0xC0)
      return -1;
    c[i].id = 0;
    for(k = 0; k < id_len; k++)
      c[i].id = c[i].id << 8 | rd_byte(r);
    if(flag & 0x10)
    {
      const uint64_t a = rd_number(r);
      const uint64_t b = rd_number(r);
      if(a > CODERS_MAX || b > CODERS_MAX)
        return -1;
      c[i].ins = (unsigned int)a;
      c[i].outs = (unsigned int)b;
    }
    else
      c[i].ins = c[i].outs = 1;
    c[i].props = NULL;
    c[i].props_len = 0;
    if(flag & 0x20)
    {
      const uint64_t len = rd_number(r);
      if(len > r->n - r->i)
        return -1;
      c[i].props = r->p + r->i;
      c[i].props_len = (unsigned int)len;
      rd_skip(r, len);
    }
    ins += c[i].ins;
    *outs += c[i].outs;
    if(ins > CODERS_MAX || *outs > CODERS_MAX)
      return -1;
  }
  if(*outs == 0)
    return -1;
  pairs = *outs - 1;
  for(i = 0; i < pairs; i++)
  {
    bound_in[i] = (unsigned int)rd_number(r);
    bound_out[i] = (unsigned int)rd_number(r);
  }
  if(ins < pairs)
    return -1;
  *packed = ins - pairs;
  if(*packed > 1)
    for(i = 0; i < *packed; i++)
      rd_number(r);
  if(r->bad)
    return -1;
  /* the out stream bound to nothing is what the folder unpacks to */
  *final = 0;
  for(i = 0; i < *outs; i++)
  {
    unsigned int k;
    for(k = 0; k < pairs && bound_out[k] != i; k++)
      ;
    if(k == pairs)
    {
      *final = i;
      break;
    }
  }
  *main_out = *final;
  /* followed: LZMA2, LZMA or nothing (copied), with or without a BCJ filter after it */
  {
    int main = -1;
    int bcj = -1;
    unsigned int k;
    for(k = 0; k < count; k++)
    {
      if(c[k].ins != 1 || c[k].outs != 1)
        return 0;
      if(c[k].id == 0x03030103 && c[k].props_len == 0)
        bcj = (int)k;
      else if(main < 0 && (c[k].id == 0x21 || c[k].id == 0x030101 || c[k].id == 0))
        main = (int)k;
      else
        return 0;
    }
    if(main < 0 || count > 2 || (count == 2 && bcj < 0))
      return 0;
    /* with a filter: its in stream is LZMA's out (with 1-in, 1-out coders, a coder's
       streams have its own number) */
    if(bcj >= 0 && !(pairs == 1 && bound_in[0] == (unsigned int)bcj && bound_out[0] == (unsigned int)main))
      return 0;
    *main_out = (unsigned int)main;
    if(c[main].id == 0x21)
    {
      if(c[main].props_len != 1)
        return 0;
      f->method = M_LZMA2;
    }
    else if(c[main].id == 0x030101)
    {
      if(c[main].props_len != 5)
        return 0;
      f->method = M_LZMA;
    }
    else
    {
      if(bcj >= 0)
        return 0;
      f->method = M_COPY;
    }
    if(c[main].props_len > 0)
      memcpy(f->props, c[main].props, c[main].props_len);
    f->bcj = bcj >= 0;
    f->supported = 1;
  }
  return 0;
}

static int rd_digests(rd_t *r, const unsigned int count, int *defined, uint32_t *crc)
{
  const unsigned int all = rd_byte(r);
  unsigned int bits = 0;
  unsigned int mask = 0;
  unsigned int i;
  for(i = 0; i < count && !r->bad; i++)
  {
    if(all)
      defined[i] = 1;
    else
    {
      if(mask == 0)
      {
        bits = rd_byte(r);
        mask = 0x80;
      }
      defined[i] = (bits & mask) != 0;
      mask >>= 1;
    }
  }
  for(i = 0; i < count && !r->bad; i++)
    if(defined[i])
      crc[i] = rd_u32(r);
  return r->bad ? -1 : 0;
}

/* Streams info: where the packed streams lie (after the 32 bytes at the start), the
   folders, and the files in them. 0, or -1 when it can't be read or isn't as 7-Zip
   writes it. */
static int rd_streams(rd_t *r, sz_layout_t *l)
{
  uint64_t pack_pos = 0;
  uint64_t *pack_sizes = NULL;
  unsigned int pack_count = 0;
  unsigned int *outs = NULL;
  unsigned int *packed = NULL;
  unsigned int *final = NULL;
  unsigned int *main_out = NULL;
  unsigned int *counts = NULL;
  int result = -1;
  unsigned int id;
  unsigned int i;
  memset(l, 0, sizeof(*l));
  /* pack info */
  if(rd_byte(r) != 0x06)
    goto done;
  pack_pos = rd_number(r);
  {
    const uint64_t n = rd_number(r);
    if(n == 0 || n > (1u << 20))
      goto done;
    pack_count = (unsigned int)n;
  }
  pack_sizes = calloc(pack_count, sizeof(uint64_t));
  if(pack_sizes == NULL)
    goto done;
  for(;;)
  {
    id = rd_byte(r);
    if(r->bad)
      goto done;
    if(id == 0x00)
      break;
    if(id == 0x09)
      for(i = 0; i < pack_count; i++)
        pack_sizes[i] = rd_number(r);
    else if(id == 0x0A)
    {
      int *def = calloc(pack_count, sizeof(int));
      uint32_t *crc = calloc(pack_count, sizeof(uint32_t));
      const int bad = def == NULL || crc == NULL || rd_digests(r, pack_count, def, crc) < 0;
      free(def);
      free(crc);
      if(bad)
        goto done;
    }
    else
      goto done;
  }
  /* unpack info: the folders */
  if(rd_byte(r) != 0x07 || rd_byte(r) != 0x0B)
    goto done;
  {
    const uint64_t n = rd_number(r);
    if(n == 0 || n > (1u << 20) || rd_byte(r) != 0)
      goto done;
    l->folder_count = (unsigned int)n;
  }
  l->folders = calloc(l->folder_count, sizeof(sz_folder_t));
  outs = calloc(l->folder_count, sizeof(unsigned int));
  packed = calloc(l->folder_count, sizeof(unsigned int));
  final = calloc(l->folder_count, sizeof(unsigned int));
  main_out = calloc(l->folder_count, sizeof(unsigned int));
  counts = calloc(l->folder_count, sizeof(unsigned int));
  if(l->folders == NULL || outs == NULL || packed == NULL || final == NULL || main_out == NULL || counts == NULL)
    goto done;
  {
    /* each folder's packed streams, in order */
    unsigned int next = 0;
    uint64_t at = 32 + pack_pos;
    for(i = 0; i < l->folder_count; i++)
    {
      unsigned int k;
      if(rd_folder(r, &l->folders[i], &outs[i], &packed[i], &final[i], &main_out[i]) < 0)
        goto done;
      if(next + packed[i] > pack_count)
        goto done;
      l->folders[i].pack_at = at;
      l->folders[i].pack_size = 0;
      for(k = 0; k < packed[i]; k++)
        l->folders[i].pack_size += pack_sizes[next + k];
      at += l->folders[i].pack_size;
      next += packed[i];
    }
  }
  if(rd_byte(r) != 0x0C)
    goto done;
  for(i = 0; i < l->folder_count; i++)
  {
    unsigned int k;
    for(k = 0; k < outs[i]; k++)
    {
      const uint64_t s = rd_number(r);
      if(k == final[i])
        l->folders[i].size = s;
      if(k == main_out[i])
        l->folders[i].coder_size = s;
    }
  }
  for(;;)
  {
    id = rd_byte(r);
    if(r->bad)
      goto done;
    if(id == 0x00)
      break;
    if(id == 0x0A)
    {
      int *def = calloc(l->folder_count, sizeof(int));
      uint32_t *crc = calloc(l->folder_count, sizeof(uint32_t));
      if(def == NULL || crc == NULL || rd_digests(r, l->folder_count, def, crc) < 0)
      {
        free(def);
        free(crc);
        goto done;
      }
      for(i = 0; i < l->folder_count; i++)
      {
        l->folders[i].has_crc = def[i];
        l->folders[i].crc = crc[i];
      }
      free(def);
      free(crc);
    }
    else
      goto done;
  }
  /* substreams: the files in each folder (one each, unless it says) */
  for(i = 0; i < l->folder_count; i++)
    counts[i] = 1;
  id = rd_byte(r);
  if(id == 0x08)
  {
    uint64_t total = 0;
    unsigned int need;
    unsigned int k;
    id = rd_byte(r);
    if(id == 0x0D)
    {
      for(i = 0; i < l->folder_count; i++)
      {
        const uint64_t n = rd_number(r);
        if(n > (1u << 20))
          goto done;
        counts[i] = (unsigned int)n;
      }
      id = rd_byte(r);
    }
    for(i = 0; i < l->folder_count; i++)
      total += counts[i];
    if(total > (1u << 22))
      goto done;
    l->file_count = (unsigned int)total;
    l->files = calloc(l->file_count + 1, sizeof(sz_file_t));
    if(l->files == NULL)
      goto done;
    {
      unsigned int f = 0;
      for(i = 0; i < l->folder_count; i++)
      {
        uint64_t sum = 0;
        l->folders[i].first_file = f;
        l->folders[i].files = counts[i];
        for(k = 0; k < counts[i]; k++)
        {
          if(k + 1 < counts[i])
          {
            l->files[f + k].size = id == 0x09 ? rd_number(r) : 0;
            sum += l->files[f + k].size;
          }
          else
            l->files[f + k].size = l->folders[i].size - sum;
        }
        if(counts[i] == 1 && l->folders[i].has_crc)
        {
          l->files[f].has_crc = 1;
          l->files[f].crc = l->folders[i].crc;
        }
        if(sum > l->folders[i].size)
          goto done;
        f += counts[i];
      }
    }
    if(id == 0x09)
      id = rd_byte(r);
    need = 0;
    for(i = 0; i < l->folder_count; i++)
      if(!(counts[i] == 1 && l->folders[i].has_crc))
        need += counts[i];
    while(id != 0x00 && !r->bad)
    {
      if(id == 0x0A)
      {
        int *def = calloc(need + 1, sizeof(int));
        uint32_t *crc = calloc(need + 1, sizeof(uint32_t));
        unsigned int d = 0;
        if(def == NULL || crc == NULL || rd_digests(r, need, def, crc) < 0)
        {
          free(def);
          free(crc);
          goto done;
        }
        for(i = 0; i < l->folder_count; i++)
        {
          if(counts[i] == 1 && l->folders[i].has_crc)
            continue;
          for(k = 0; k < counts[i]; k++, d++)
          {
            l->files[l->folders[i].first_file + k].has_crc = def[d];
            l->files[l->folders[i].first_file + k].crc = crc[d];
          }
        }
        free(def);
        free(crc);
      }
      else
        goto done;
      id = rd_byte(r);
    }
    id = rd_byte(r);
  }
  else
  {
    l->file_count = l->folder_count;
    l->files = calloc(l->file_count + 1, sizeof(sz_file_t));
    if(l->files == NULL)
      goto done;
    for(i = 0; i < l->folder_count; i++)
    {
      l->folders[i].first_file = i;
      l->folders[i].files = 1;
      l->files[i].size = l->folders[i].size;
      l->files[i].has_crc = l->folders[i].has_crc;
      l->files[i].crc = l->folders[i].crc;
    }
  }
  /* the streams info's end */
  if(id != 0x00 || r->bad)
    goto done;
  result = 0;
done:
  free(pack_sizes);
  free(outs);
  free(packed);
  free(final);
  free(main_out);
  free(counts);
  if(result < 0)
    layout_free(l);
  return result;
}

/* An unpacked header: its main streams. 0, 1 with no packed data at all, -1 when it
   can't be read or holds what this doesn't follow (additional streams). */
static int rd_header(const unsigned char *p, const size_t n, sz_layout_t *l)
{
  rd_t r;
  unsigned int id;
  r.p = p;
  r.n = n;
  r.i = 0;
  r.bad = 0;
  memset(l, 0, sizeof(*l));
  if(rd_byte(&r) != 0x01)
    return -1;
  id = rd_byte(&r);
  if(id == 0x02)
  {
    /* archive properties */
    for(;;)
    {
      const unsigned int type = rd_byte(&r);
      if(type == 0 || r.bad)
        break;
      rd_skip(&r, rd_number(&r));
    }
    id = rd_byte(&r);
  }
  if(id == 0x03)
    return -1;
  if(id != 0x04)
    return r.bad ? -1 : 1;
  return rd_streams(&r, l);
}

/* ======================================================================================
   Following an archive: its pieces, and its folders unpacked through them.
   ====================================================================================== */

typedef struct
{
  uint64_t from;            /* in the archive */
  uint64_t at;              /* on the disk, or HOLE */
} sz_join_t;

typedef struct
{
  sz_join_t *v;
  unsigned int count;
  unsigned int room;
} sz_map_t;

static int map_set(sz_map_t *m, const uint64_t from, const uint64_t at)
{
  while(m->count > 0 && m->v[m->count - 1].from >= from)
    m->count--;
  if(m->count == m->room)
  {
    const unsigned int more = m->room ? m->room * 2 : 32;
    sz_join_t *v = realloc(m->v, more * sizeof(sz_join_t));
    if(v == NULL)
      return -1;
    m->v = v;
    m->room = more;
  }
  m->v[m->count].from = from;
  m->v[m->count].at = at;
  m->count++;
  return 0;
}

static int map_copy(sz_map_t *to, const sz_map_t *from)
{
  if(to->room < from->count)
  {
    sz_join_t *v = realloc(to->v, from->room * sizeof(sz_join_t));
    if(v == NULL)
      return -1;
    to->v = v;
    to->room = from->room;
  }
  if(from->count > 0)
    memcpy(to->v, from->v, from->count * sizeof(sz_join_t));
  to->count = from->count;
  return 0;
}

/* Where byte x of the archive lies on the disk (HOLE when not known); *until the first
   byte after it in another piece (UINT64_MAX: none). */
static uint64_t map_disk(const sz_map_t *m, const uint64_t x, uint64_t *until)
{
  unsigned int a = 0;
  unsigned int b = m->count;
  while(a < b)
  {
    const unsigned int k = a + (b - a) / 2;
    if(m->v[k].from <= x)
      a = k + 1;
    else
      b = k;
  }
  if(until != NULL)
    *until = a < m->count ? m->v[a].from : UINT64_MAX;
  if(a == 0 || m->v[a - 1].at == HOLE)
    return HOLE;
  return m->v[a - 1].at + (x - m->v[a - 1].from);
}

/* What a folder unpacked to, taken in as it is checked: through its filter, into its
   CRC-32 and each file's. */
typedef struct
{
  const sz_folder_t *f;
  const sz_file_t *files;   /* the folder's own */
  unsigned int file;
  uint64_t file_left;
  uint32_t file_crc;
  uint32_t crc;
  unsigned int good;        /* files whose CRC-32 checked out */
  unsigned int bad;         /* or didn't */
  uint32_t bcj_mask;
  uint32_t bcj_prev;
  uint32_t bcj_pos;
  unsigned char *buf;
  size_t held;              /* unfiltered bytes at the start of buf */
} sz_take_t;

#define TAKE_BUF (1u << 20)

typedef struct
{
  sevenz_ctx_t *sc;
  sz_map_t map;
  uint64_t size;            /* the archive's */
  uint64_t anchor_x;        /* its header: where it is in the archive */
  uint64_t anchor_at;       /* and on the disk */
  lz_in_t *in;
  lz_ring_t ring;
  size_t ring_room;
  lz_state_t *states;       /* the latest state checked, then three to try pieces with */
  int lzma1;                /* the folder being followed is LZMA, not LZMA2 */
  uint64_t verified_to;     /* in the archive: everything before it checked */
  uint64_t spent;
  uint64_t tries;
  int no_memory;
} sz_walk_t;

#define COMMIT(w) (&(w)->states[0])

/* Reads the archive's bytes at x through the map: as many as its pieces have. */
static int walk_read(void *ctx, const uint64_t x, unsigned char *buf, const size_t n)
{
  sz_walk_t *w = (sz_walk_t *)ctx;
  size_t done = 0;
  while(done < n)
  {
    uint64_t until;
    const uint64_t d = map_disk(&w->map, x + done, &until);
    uint64_t k = n - done;
    uint64_t u;
    if(d == HOLE)
      break;
    if(until != UINT64_MAX && x + done + k > until)
      k = until - (x + done);
    u = usable_from(w->sc, d);
    if(u == 0)
      break;
    if(k > u)
      k = u;
    if(read_at(&w->sc->disk, buf + done, (unsigned int)k, d) != (int)k)
      break;
    done += (size_t)k;
  }
  return (int)done;
}

/* BCJ, x86: calls and jumps back from absolute to relative addresses (as xz and 7-Zip
   undo it). Returns how many of the n bytes are done; the rest wait for more. */
static size_t bcj_x86(sz_take_t *t, unsigned char *p, const size_t n)
{
  static const int allowed[8] = { 1, 1, 1, 0, 1, 0, 0, 0 };
  static const uint32_t bit[8] = { 0, 1, 2, 2, 3, 3, 3, 3 };
  uint32_t mask = t->bcj_mask;
  uint32_t prev = t->bcj_prev;
  const uint32_t now = t->bcj_pos;
  size_t i = 0;
  if(n < 5)
    return 0;
  if(now - prev > 5)
    prev = now - 5;
  while(i <= n - 5)
  {
    unsigned int b = p[i];
    uint32_t off;
    if(b != 0xE8 && b != 0xE9)
    {
      i++;
      continue;
    }
    off = now + (uint32_t)i - prev;
    prev = now + (uint32_t)i;
    if(off > 5)
      mask = 0;
    else
    {
      uint32_t k;
      for(k = 0; k < off; k++)
      {
        mask &= 0x77;
        mask <<= 1;
      }
    }
    b = p[i + 4];
    if((b == 0 || b == 0xFF) && allowed[(mask >> 1) & 7] && (mask >> 1) < 0x10)
    {
      uint32_t src = (uint32_t)b << 24 | (uint32_t)p[i + 3] << 16 | (uint32_t)p[i + 2] << 8 | p[i + 1];
      uint32_t dest;
      for(;;)
      {
        uint32_t k;
        dest = src - (now + (uint32_t)i + 5);
        if(mask == 0)
          break;
        k = bit[mask >> 1];
        b = (unsigned int)(dest >> (24 - k * 8)) & 0xFF;
        if(!(b == 0 || b == 0xFF))
          break;
        src = dest ^ ((1u << (32 - k * 8)) - 1);
      }
      p[i + 4] = (unsigned char)(~(((dest >> 24) & 1) - 1));
      p[i + 3] = (unsigned char)(dest >> 16);
      p[i + 2] = (unsigned char)(dest >> 8);
      p[i + 1] = (unsigned char)dest;
      i += 5;
      mask = 0;
    }
    else
    {
      i++;
      mask |= 1;
      if(b == 0 || b == 0xFF)
        mask |= 0x10;
    }
  }
  t->bcj_mask = mask;
  t->bcj_prev = prev;
  t->bcj_pos = now + (uint32_t)i;
  return i;
}

/* Bytes in their final form: into the folder's CRC-32 and the files'. */
static void feed(sz_take_t *t, const unsigned char *p, size_t n)
{
  if(n > 0)
    t->crc = (uint32_t)crc32(t->crc, p, (uInt)n);
  for(;;)
  {
    size_t k = n;
    /* each file as it ends (an empty one at once) */
    while(t->file < t->f->files && t->file_left == 0)
    {
      if(t->files[t->file].has_crc)
      {
        if(t->file_crc == t->files[t->file].crc)
          t->good++;
        else
          t->bad++;
      }
      t->file++;
      t->file_crc = (uint32_t)crc32(0L, Z_NULL, 0);
      if(t->file < t->f->files)
        t->file_left = t->files[t->file].size;
    }
    if(n == 0 || t->file >= t->f->files)
      break;
    if(k > t->file_left)
      k = (size_t)t->file_left;
    t->file_crc = (uint32_t)crc32(t->file_crc, p, (uInt)k);
    t->file_left -= k;
    p += k;
    n -= k;
  }
}

static void take_start(sz_take_t *t, const sz_folder_t *f, const sz_file_t *files)
{
  unsigned char *buf = t->buf;
  memset(t, 0, sizeof(*t));
  t->buf = buf;
  t->f = f;
  t->files = files;
  t->crc = (uint32_t)crc32(0L, Z_NULL, 0);
  t->file_crc = t->crc;
  t->bcj_prev = (uint32_t)-5;
  t->file_left = f->files > 0 ? files[0].size : 0;
}

/* What was unpacked from out position from to to, from the ring. */
static void take(sz_take_t *t, const lz_state_t *s, const lz_ring_t *ring, uint64_t from, const uint64_t to)
{
  while(from < to)
  {
    size_t n = TAKE_BUF - t->held;
    size_t i;
    if(n > to - from)
      n = (size_t)(to - from);
    for(i = 0; i < n; i++)
      t->buf[t->held + i] = lz_byte(s, ring, from + i);
    from += n;
    t->held += n;
    if(t->f->bcj)
    {
      const size_t done = bcj_x86(t, t->buf, t->held);
      feed(t, t->buf, done);
      memmove(t->buf, t->buf + done, t->held - done);
      t->held -= done;
    }
    else
    {
      feed(t, t->buf, t->held);
      t->held = 0;
    }
  }
}

static void take_end(sz_take_t *t)
{
  feed(t, t->buf, t->held);
  t->held = 0;
}

/* The disk byte the piece before b ends at, plus one: where a piece after a break is
   looked for around. Over a hole, as the latest piece before it lies. */
static uint64_t near_of(const sz_walk_t *w, const uint64_t b)
{
  int k;
  for(k = (int)w->map.count - 1; k >= 0; k--)
    if(w->map.v[k].from < b && w->map.v[k].at != HOLE)
      return w->map.v[k].at + (b - w->map.v[k].from);
  return HOLE;
}

/* Whether disk byte d is already one of the archive's own, before b. */
static int in_map(const sz_walk_t *w, const uint64_t d, const uint64_t b)
{
  unsigned int k;
  for(k = 0; k < w->map.count && w->map.v[k].from < b; k++)
  {
    const uint64_t end = k + 1 < w->map.count && w->map.v[k + 1].from < b ? w->map.v[k + 1].from : b;
    if(w->map.v[k].at != HOLE && d >= w->map.v[k].at && d < w->map.v[k].at + (end - w->map.v[k].from))
      return 1;
  }
  return 0;
}

/* The first byte from x on that can't be read through the map: where a piece found
   runs into another file's claim or the end of the space searched. */
static uint64_t read_end(const sz_walk_t *w, uint64_t x)
{
  for(;;)
  {
    uint64_t until;
    const uint64_t d = map_disk(&w->map, x, &until);
    uint64_t u;
    if(d == HOLE)
      return x;
    u = usable_from(w->sc, d);
    if(until == UINT64_MAX || x + u < until)
      return x + u;
    x = until;
  }
}

/* Where unpacking that ended with r at in went wrong: when it ran out of bytes to read,
   where they ran out (the decoder stops a few bytes before), as wrong data starts there. */
static uint64_t wrong_at(const sz_walk_t *w, const int r, const uint64_t in)
{
  return r == LZ_READ ? read_end(w, in) : in;
}

static int over_budget(const sz_walk_t *w)
{
  return w->spent > SZ_TRY_BUDGET || w->sc->spent > SZ_ALL_BUDGET;
}

/* The state at b: from the latest checked, through the map as it is, to the last
   symbol before b. 1, 0 when the bytes before b don't unpack. */
static int state_at(sz_walk_t *w, const uint64_t b, lz_state_t *s)
{
  lz_copy(s, COMMIT(w));
  if(b < s->in + LZ_SYMBOL_MAX)
    return 1;
  lz_forget(w->in);
  for(;;)
  {
    const int r = lz_run(s, &w->ring, w->in, b - LZ_SYMBOL_MAX, UINT64_MAX);
    if(r == LZ_CHUNK)
      continue;
    return r == LZ_MORE;
  }
}

/* LZMA: unpacks s on to stop, then a copy of it (x) SZ_MARGIN further. 1 when both go
   right (s is then checked), else 0 with *fail where it went wrong. */
static int lzma1_run(sz_walk_t *w, lz_state_t *s, lz_state_t *x, const uint64_t stop, uint64_t *fail)
{
  int r = lz_run(s, &w->ring, w->in, stop, COMMIT(w)->out + SZ_SLACK / 2);
  if(r == LZ_END && s->in == w->in->end)
    return 1;
  if(r != LZ_MORE)
  {
    *fail = wrong_at(w, r, s->in);
    return 0;
  }
  lz_copy(x, s);
  r = lz_run(x, &w->ring, w->in, s->in + SZ_MARGIN, COMMIT(w)->out + SZ_SLACK / 2);
  if(r == LZ_MORE || (r == LZ_END && x->in == w->in->end))
    return 1;
  *fail = wrong_at(w, r, x->in);
  return 0;
}

/* With the piece at disk m from b on, unpacks from at_b (into t): 1 when it checks
   out (to an LZMA2 chunk's end past b, the stream's end, or with LZMA the state
   SZ_EVIDENCE past b checked), the latest state checked then t's; else 0, with the map
   as it was, *fail where it went wrong and *checked how much of it, from b, was LZMA
   data (what was stored as it is in a chunk isn't checked). */
static int try_piece(sz_walk_t *w, const lz_state_t *at_b, lz_state_t *t, const uint64_t b, const uint64_t m,
    uint64_t *fail, uint64_t *checked)
{
  sz_map_t keep;
  int r;
  int ok;
  memset(&keep, 0, sizeof(keep));
  if(map_copy(&keep, &w->map) < 0 || map_set(&w->map, b, m) < 0)
  {
    free(keep.v);
    w->no_memory = 1;
    return -1;
  }
  lz_forget(w->in);
  lz_copy(t, at_b);
  w->tries++;
  if(w->lzma1)
  {
    lz_state_t *x = &w->states[3];
    uint64_t went;
    x->in = 0;
    ok = lzma1_run(w, t, x, b + SZ_EVIDENCE, fail);
    went = x->in > t->in ? x->in : t->in;
    if(went > b)
    {
      w->spent += went - b;
      w->sc->spent += went - b;
    }
  }
  else
  {
    for(;;)
    {
      r = lz_run(t, &w->ring, w->in, UINT64_MAX, COMMIT(w)->out + SZ_SLACK / 2);
      if(r == LZ_CHUNK && t->in <= b)
        continue;
      break;
    }
    if(t->in > b)
    {
      w->spent += t->in - b;
      w->sc->spent += t->in - b;
    }
    ok = r == LZ_CHUNK || r == LZ_MORE || (r == LZ_END && t->in == w->in->end);
    if(!ok)
      *fail = wrong_at(w, r, t->in);
  }
  if(ok)
  {
    free(keep.v);
    lz_copy(COMMIT(w), t);
    return 1;
  }
  {
    const uint64_t stored = t->stored - at_b->stored;
    *checked = *fail > b + stored ? *fail - b - stored : 0;
  }
  map_copy(&w->map, &keep);
  free(keep.v);
  lz_forget(w->in);
  return 0;
}

/* A guess at the pieces after the latest state checked: its joins, where it went
   wrong (f), and the block it tries a piece at next (b, down to lo; the break lies at a
   block from lo to f). */
typedef struct
{
  sz_map_t map;
  uint64_t lo;
  uint64_t f;
  uint64_t b;
  uint64_t first;           /* the block it was tried at first */
  uint64_t reach;           /* the blocks from it to first are as likely as first */
  uint64_t level;           /* how far on it is reckoned to be: first down to reach,
                               then b */
  unsigned int joins;       /* past the latest state checked */
  uint64_t toll;            /* what it is set back for them (see ahead) */
  int open;                 /* blocks left to try at */
} sz_guess_t;

/* How far on a guess's next block lies, less SZ_TOLL for each join it has made: the
   right piece carries unpacking on to the next break, a piece or more, where the
   luckiest wrong ones go a few KiB, so a guess that joined by chance soon falls behind
   one that joined right, and each of a block's guesses is tried before those after
   them. */
static int64_t ahead(const sz_guess_t *g)
{
  return (int64_t)g->level - (int64_t)g->toll;
}

typedef struct
{
  uint64_t m;
  uint64_t fail;
  uint64_t checked;
} sz_survivor_t;

/* Tries the pieces at the block guess g is at (w's map is g's): 1 when one checks out
   (w's map then has it), 0 when none, with those that went farthest before going
   wrong in best (*kept of them), -1 out of memory. */
static int try_block(sz_walk_t *w, const sz_guess_t *g, sz_survivor_t *best, unsigned int *kept)
{
  const unsigned int B = w->sc->block;
  const uint64_t b = g->b;
  lz_state_t *at_b = &w->states[1];
  lz_state_t *t = &w->states[2];
  uint64_t near;
  uint64_t current;
  uint64_t anchored = HOLE;  /* the piece the header lies in, when it was tried */
  unsigned int k;
  *kept = 0;
  if(state_at(w, b, at_b) == 0)
    return 0;
  near = near_of(w, b);
  current = map_disk(&w->map, b, NULL);
  /* the piece the header lies in, then those nearby, the nearest first */
  for(k = 0; k <= 2 * SZ_NEAR; k++)
  {
    uint64_t m;
    uint64_t fail = 0;
    uint64_t checked = 0;
    int r;
    if(k == 0)
    {
      if(b > w->anchor_x || w->anchor_at < w->anchor_x - b)
        continue;
      m = w->anchor_at - (w->anchor_x - b);
      if(usable_from(w->sc, m) <= w->anchor_x - b)
        continue;
      anchored = m;
    }
    else
    {
      const uint64_t step = (uint64_t)((k + 1) / 2) * B;
      if(near == HOLE)
        break;
      if(k % 2 == 1)
        m = near + step;
      else if(near >= step)
        m = near - step;
      else
        continue;
      if(m == anchored)
        continue;
    }
    if(m == current || res_of(w->sc, m) != 0 || usable_from(w->sc, m) == 0 || in_map(w, m, b))
      continue;
    r = try_piece(w, at_b, t, b, m, &fail, &checked);
    if(r != 0)
    {
      if(r > 0)
        DBG("7z: joined %llu -> disk %llu\n", (unsigned long long)b, (unsigned long long)m);
      return r;
    }
    if(fail >= b + B && checked >= SZ_SURVIVE)
    {
      /* those checked farthest are kept */
      unsigned int i = SZ_SURVIVORS;
      if(*kept < SZ_SURVIVORS)
        i = (*kept)++;
      else if(best[SZ_SURVIVORS - 1].checked < checked)
        i = SZ_SURVIVORS - 1;
      if(i < SZ_SURVIVORS)
      {
        best[i].m = m;
        best[i].fail = fail;
        best[i].checked = checked;
        while(i > 0 && best[i - 1].checked < best[i].checked)
        {
          const sz_survivor_t y = best[i - 1];
          best[i - 1] = best[i];
          best[i] = y;
          i--;
        }
      }
    }
    if(over_budget(w))
      return 0;
  }
  return 0;
}

/* The guess tried next: the open one farthest ahead (then the one with fewer joins);
   count when none is open. */
static unsigned int next_guess(const sz_guess_t *guesses, const unsigned int count)
{
  unsigned int g = count;
  unsigned int i;
  for(i = 0; i < count; i++)
    if(guesses[i].open && (g == count || ahead(&guesses[i]) > ahead(&guesses[g])
          || (ahead(&guesses[i]) == ahead(&guesses[g]) && guesses[i].joins < guesses[g].joins)))
      g = i;
  return g;
}

/* Where a new guess this far ahead goes: a free place, or that of a closed guess, or of
   the open one least far ahead if it is less; SZ_GUESSES when it isn't kept. Not in
   place of guess but. */
static unsigned int guess_room(const sz_guess_t *guesses, unsigned int *count, const int64_t far,
    const unsigned int but)
{
  unsigned int worst = SZ_GUESSES;
  unsigned int i;
  if(*count < SZ_GUESSES)
    return (*count)++;
  for(i = 0; i < *count; i++)
  {
    if(i == but)
      continue;
    if(!guesses[i].open)
      return i;
    if(worst == SZ_GUESSES || ahead(&guesses[i]) < ahead(&guesses[worst]))
      worst = i;
  }
  return worst < SZ_GUESSES && ahead(&guesses[worst]) < far ? worst : SZ_GUESSES;
}

/* Unpacking went wrong at f, the bytes before lo all right: the break lies at a block
   from lo to f, and the piece after it is looked for, at the block nearest f first. A
   piece that unpacks a long way before going wrong may be right, with another break
   after it: each such is a guess carried on from where it went wrong, and the guess
   farthest ahead is tried first (see ahead), so that a wrong piece that went far by
   chance soon falls behind the right one. 1 joined (the latest state checked past it,
   w's map with the joins), 0 not (w's map as it was), -1 out of memory. */
static int search(sz_walk_t *w, const uint64_t lo, const uint64_t f)
{
  const unsigned int B = w->sc->block;
  sz_guess_t guesses[SZ_GUESSES];
  unsigned int count = 1;
  sz_map_t keep;
  unsigned int i;
  int result = 0;
  memset(guesses, 0, sizeof(guesses));
  memset(&keep, 0, sizeof(keep));
  w->spent = 0;
  if(map_copy(&keep, &w->map) < 0 || map_copy(&guesses[0].map, &w->map) < 0)
  {
    result = -1;
    goto done;
  }
  guesses[0].lo = lo;
  guesses[0].f = f;
  guesses[0].b = f / B * B;
  guesses[0].first = guesses[0].b;
  guesses[0].reach = guesses[0].b;
  guesses[0].level = guesses[0].b;
  guesses[0].joins = 0;
  guesses[0].toll = 0;
  guesses[0].open = 1;
  for(;;)
  {
    sz_survivor_t best[SZ_SURVIVORS];
    unsigned int kept = 0;
    uint64_t luck;
    uint64_t toll;
    const unsigned int g = next_guess(guesses, count);
    sz_guess_t *at;
    if(g == count || over_budget(w))
      break;
    at = &guesses[g];
    if(at->b < at->lo || at->b == 0 || at->f - at->b > SZ_BACK + B)
    {
      at->open = 0;
      continue;
    }
    if(map_copy(&w->map, &at->map) < 0)
    {
      result = -1;
      goto done;
    }
    result = try_block(w, at, best, &kept);
    if(result != 0)
      goto done;
    DBG("7z: guess %u at %llu (from %llu, wrong at %llu): %u went far%s", g, (unsigned long long)at->b,
        (unsigned long long)at->lo, (unsigned long long)at->f, kept, kept > 0 ? ":" : "\n");
    for(i = 0; i < kept; i++)
      DBG(" %llu@+%llu%s", (unsigned long long)best[i].m, (unsigned long long)(best[i].fail - at->b),
          i + 1 == kept ? "\n" : "");
    /* each that went far, carried on from past its join, set back by as far as wrong
       pieces went here by chance (as far as the least of those kept), and more */
    luck = kept == SZ_SURVIVORS ? best[kept - 1].checked : 0;
    toll = luck + SZ_TOLL / 2 > SZ_TOLL ? luck + SZ_TOLL / 2 : SZ_TOLL;
    for(i = 0; i < kept; i++)
    {
      const unsigned int n = guess_room(guesses, &count,
          (int64_t)(best[i].fail / B * B) - (int64_t)(guesses[g].toll + toll), g);
      sz_guess_t *to;
      if(n == SZ_GUESSES)
        continue;
      to = &guesses[n];
      at = &guesses[g];
      if(map_copy(&to->map, &at->map) < 0 || map_set(&to->map, at->b, best[i].m) < 0)
      {
        result = -1;
        goto done;
      }
      to->lo = at->b + B;
      to->f = best[i].fail;
      to->b = best[i].fail / B * B;
      to->first = to->b;
      to->reach = to->b;
      to->level = to->b;
      to->joins = at->joins + 1;
      to->toll = at->toll + toll;
      to->open = 1;
    }
    at = &guesses[g];
    if(at->b == at->first)
    {
      /* Wrong data unpacks a little way past a break, and as far as wrong pieces do
         here by chance: the blocks that far back, and at least the one before, are as
         likely as the first. */
      const uint64_t back = luck > B ? luck : B;
      at->reach = at->b > back ? at->b - back : 0;
    }
    at->b -= B;
    at->level = at->b >= at->reach ? at->first : at->b;
  }
done:
  if(result <= 0 && map_copy(&w->map, &keep) < 0)
    result = -1;
  for(i = 0; i < SZ_GUESSES; i++)
    free(guesses[i].map.v);
  free(keep.v);
  if(result < 0)
    w->no_memory = 1;
  return result;
}

/* Follows folder f from the start of its packed stream, through the map and on to the
   pieces found: 1 when it unpacked to its end, 0 when not (the map then has a hole from
   where it went wrong), -1 out of memory. The take has its files' CRC-32s. */
static int follow(sz_walk_t *w, const sz_folder_t *f, sz_take_t *tk)
{
  lz_state_t *s = &w->states[1];
  const unsigned int B = w->sc->block;
  uint64_t keep_size;
  uint64_t fail = 0;
  int r;
  int ok;
  if(f->method == M_LZMA2)
    r = lz_init_lzma2(COMMIT(w), f->props[0]);
  else
    r = lz_init_lzma(COMMIT(w), f->props, f->coder_size);
  if(r < 0)
    return 0;
  keep_size = lz_dict_of(COMMIT(w));
  if(keep_size > f->coder_size)
    keep_size = f->coder_size;
  if(keep_size > SZ_DICT_MAX)
    return 0;
  keep_size += 2 * SZ_SLACK;
  if(keep_size > w->ring_room)
  {
    unsigned char *p = realloc(w->ring.buf, (size_t)keep_size);
    if(p == NULL)
    {
      w->no_memory = 1;
      return -1;
    }
    w->ring.buf = p;
    w->ring_room = (size_t)keep_size;
  }
  w->ring.size = (size_t)keep_size;
  w->lzma1 = f->method == M_LZMA;
  COMMIT(w)->in = f->pack_at;
  w->in->end = f->pack_at + f->pack_size;
  lz_forget(w->in);
  /* the folder's start lies in a piece not found yet */
  if(map_disk(&w->map, f->pack_at, NULL) == HOLE)
  {
    r = search(w, w->verified_to, f->pack_at);
    if(r <= 0)
      return r;
    w->verified_to = COMMIT(w)->in;
    take(tk, COMMIT(w), &w->ring, 0, COMMIT(w)->out);
  }
  for(;;)
  {
    if(COMMIT(w)->phase == LZ_DONE)
    {
      take_end(tk);
      return 1;
    }
    lz_copy(s, COMMIT(w));
    lz_forget(w->in);
    if(w->lzma1)
      ok = lzma1_run(w, s, &w->states[2], s->in + SZ_STEP, &fail);
    else
    {
      r = lz_run(s, &w->ring, w->in, UINT64_MAX, COMMIT(w)->out + SZ_SLACK / 2);
      ok = r == LZ_CHUNK || r == LZ_MORE || (r == LZ_END && s->in == w->in->end);
      fail = wrong_at(w, r, s->in);
    }
    if(ok)
    {
      const uint64_t from = COMMIT(w)->out;
      lz_copy(COMMIT(w), s);
      w->verified_to = s->in;
      take(tk, COMMIT(w), &w->ring, from, COMMIT(w)->out);
      continue;
    }
    {
      /* it went wrong here: the break is before */
      const uint64_t from = COMMIT(w)->out;
      DBG("7z: folder at %llu went wrong at %llu (checked to %llu)\n", (unsigned long long)f->pack_at,
          (unsigned long long)fail, (unsigned long long)w->verified_to);
      r = search(w, w->verified_to, fail);
      if(r < 0)
        return -1;
      if(r == 0)
      {
        /* the rest isn't known: from the block it went wrong in */
        const uint64_t hole = (w->verified_to + B - 1) / B * B;
        if(map_set(&w->map, hole < f->pack_at ? f->pack_at : hole, HOLE) < 0)
        {
          w->no_memory = 1;
          return -1;
        }
        return 0;
      }
      w->verified_to = COMMIT(w)->in;
      take(tk, COMMIT(w), &w->ring, from, COMMIT(w)->out);
    }
  }
}

/* Whether all that folder f unpacked to checked out, in tk. */
static int checks_out(const sz_folder_t *f, const sz_take_t *tk)
{
  return (!f->has_crc || tk->crc == f->crc) && tk->bad == 0 && tk->file == f->files;
}

/* Unpacks LZMA2 folder f again through the map as it is, into tk: 1 when it unpacked
   to its end. */
static int unpack_folder(sz_walk_t *w, const sz_folder_t *f, sz_take_t *tk)
{
  lz_state_t *s = COMMIT(w);
  take_start(tk, f, tk->files);
  if(lz_init_lzma2(s, f->props[0]) < 0)
    return 0;
  s->in = f->pack_at;
  w->in->end = f->pack_at + f->pack_size;
  lz_forget(w->in);
  w->spent += f->pack_size;
  w->sc->spent += f->pack_size;
  for(;;)
  {
    const uint64_t from = s->out;
    const int r = lz_run(s, &w->ring, w->in, UINT64_MAX, s->out + SZ_SLACK / 2);
    take(tk, s, &w->ring, from, s->out);
    if(r == LZ_END)
    {
      take_end(tk);
      return s->in == w->in->end;
    }
    if(r != LZ_CHUNK && r != LZ_MORE)
      return 0;
  }
}

/* The data LZMA2 folder f stored as it is, from its chunks' headers: [s, e) in the
   archive. */
typedef struct
{
  uint64_t s;
  uint64_t e;
} sz_span_t;

static int stored_spans(sz_walk_t *w, const sz_folder_t *f, sz_span_t **spans, size_t *count)
{
  const uint64_t end = f->pack_at + f->pack_size;
  size_t room = 0;
  uint64_t x = f->pack_at;
  *spans = NULL;
  *count = 0;
  while(x < end)
  {
    unsigned char h[6];
    const int got = walk_read(w, x, h, sizeof(h));
    const unsigned int c = got > 0 ? h[0] : 0;
    if(c == 0 || got < 3)
      break;
    if(c == 1 || c == 2)
    {
      const uint64_t n = ((uint64_t)h[1] << 8 | h[2]) + 1;
      if(grow((void **)spans, &room, *count + 1, sizeof(**spans)) < 0)
        return -1;
      (*spans)[*count].s = x + 3;
      (*spans)[*count].e = x + 3 + n;
      (*count)++;
      x += 3 + n;
    }
    else if(c >= 0x80 && got >= 5)
      x += (c >= 0xC0 ? 6u : 5u) + (((uint64_t)h[3] << 8 | h[4]) + 1);
    else
      break;
  }
  return 0;
}

/* Whether the disk bytes from d, n of them, are free for the archive: usable and not
   in its map already. */
static int free_for(const sz_walk_t *w, const uint64_t d, const uint64_t n)
{
  const unsigned int B = w->sc->block;
  uint64_t i;
  if(usable_from(w->sc, d) < n)
    return 0;
  for(i = 0; i < n; i += B)
    if(in_map(w, d + i, w->size))
      return 0;
  return 1;
}

/* Folder f unpacked through the map, but not all of it checked out. Unpacking checks
   nothing that LZMA2 stored as it is, so a break inside such data shows only in a
   CRC-32, and the join found for it may be a block or more off: each join there is
   moved a block at a time across the stored data, the folder unpacked again, and the
   place where the most checks out is kept. 1 (tk has the folder as the map now has
   it), -1 out of memory. */
static int settle(sz_walk_t *w, const sz_folder_t *f, sz_take_t *tk)
{
  const unsigned int B = w->sc->block;
  const uint64_t end = f->pack_at + f->pack_size;
  sz_span_t *spans;
  size_t span_count;
  sz_take_t best = *tk;
  unsigned int unpacks = 0;
  unsigned int k;
  if(stored_spans(w, f, &spans, &span_count) < 0)
  {
    free(spans);
    w->no_memory = 1;
    return -1;
  }
  for(k = 1; k < w->map.count && unpacks < SZ_SETTLE_MAX && !checks_out(f, &best); k++)
  {
    const uint64_t b = w->map.v[k].from;
    const uint64_t at = w->map.v[k].at;
    const uint64_t prev_from = w->map.v[k - 1].from;
    const uint64_t prev_at = w->map.v[k - 1].at;
    const uint64_t next_from = k + 1 < w->map.count ? w->map.v[k + 1].from : w->size;
    uint64_t kept_from = b;
    size_t i;
    int side;
    if(b <= f->pack_at || b >= end || at == HOLE || prev_at == HOLE)
      continue;
    for(i = 0; i < span_count && !(spans[i].s <= b && b <= spans[i].e); i++)
      ;
    if(i == span_count)
      continue;
    /* earlier (the piece after the join starts sooner), then later */
    for(side = 0; side < 2 && unpacks < SZ_SETTLE_MAX && !checks_out(f, &best); side++)
    {
      uint64_t to;
      for(to = side == 0 ? b - B : b + B;
          unpacks < SZ_SETTLE_MAX && !checks_out(f, &best)
          && (side == 0 ? to >= spans[i].s && to > prev_from && at >= b - to
              : to <= spans[i].e && to < next_from);
          to = side == 0 ? to - B : to + B)
      {
        sz_take_t now = *tk;
        int r;
        if(side == 0 ? !free_for(w, at - (b - to), b - to)
            : !free_for(w, prev_at + (b - prev_from), to - b))
          break;
        w->map.v[k].from = to;
        w->map.v[k].at = side == 0 ? at - (b - to) : at + (to - b);
        r = unpack_folder(w, f, &now);
        unpacks++;
        if(r > 0 && now.good > best.good)
        {
          best = now;
          kept_from = to;
        }
        w->map.v[k].from = b;
        w->map.v[k].at = at;
      }
    }
    if(kept_from != b)
    {
      DBG("7z: join at %llu moved to %llu, %u files checked\n", (unsigned long long)b,
          (unsigned long long)kept_from, best.good);
      w->map.v[k].from = kept_from;
      w->map.v[k].at = kept_from < b ? at - (b - kept_from) : at + (kept_from - b);
    }
  }
  free(spans);
  *tk = best;
  return 1;
}

/* A folder stored as it is: copied through the map, checked by its CRC-32 only. */
static int follow_copy(sz_walk_t *w, const sz_folder_t *f, sz_take_t *tk)
{
  uint64_t x = f->pack_at;
  const uint64_t end = f->pack_at + f->pack_size;
  if(map_disk(&w->map, x, NULL) == HOLE)
    return 0;
  while(x < end)
  {
    size_t n = TAKE_BUF;
    int got;
    if(n > end - x)
      n = (size_t)(end - x);
    got = walk_read(w, x, tk->buf, n);
    if(got <= 0)
      return 0;
    feed(tk, tk->buf, (size_t)got);
    x += (uint64_t)got;
  }
  w->verified_to = end;
  return 1;
}

/* ======================================================================================
   An archive.
   ====================================================================================== */

/* A folder's packed stream unpacked whole, from memory: the header, when it is packed. */
typedef struct
{
  const unsigned char *p;
  size_t n;
  uint64_t at;
} sz_mem_t;

static int mem_read(void *ctx, const uint64_t x, unsigned char *buf, const size_t n)
{
  const sz_mem_t *m = (const sz_mem_t *)ctx;
  size_t k = n;
  if(x < m->at || x - m->at >= m->n)
    return 0;
  if(k > m->n - (x - m->at))
    k = m->n - (size_t)(x - m->at);
  memcpy(buf, m->p + (x - m->at), k);
  return (int)k;
}

static unsigned char *unpack_whole(const sz_folder_t *f, const unsigned char *packed, lz_state_t *s, lz_in_t *in)
{
  sz_mem_t m;
  lz_ring_t ring;
  unsigned char *out;
  int r;
  if(!f->supported || f->bcj || f->size == 0 || f->size > SZ_HEADER_MAX || f->size != f->coder_size)
    return NULL;
  if(f->method == M_COPY)
  {
    out = malloc((size_t)f->size);
    if(out != NULL && f->pack_size == f->size)
      memcpy(out, packed, (size_t)f->size);
    else
    {
      free(out);
      out = NULL;
    }
    return out;
  }
  if((f->method == M_LZMA2 ? lz_init_lzma2(s, f->props[0]) : lz_init_lzma(s, f->props, f->size)) < 0)
    return NULL;
  out = malloc((size_t)f->size + 1);
  if(out == NULL)
    return NULL;
  m.p = packed;
  m.n = (size_t)f->pack_size;
  m.at = 0;
  in->read = mem_read;
  in->ctx = &m;
  in->end = f->pack_size;
  lz_forget(in);
  ring.buf = out;
  ring.size = (size_t)f->size + 1;
  do
    r = lz_run(s, &ring, in, UINT64_MAX, f->size + 1);
  while(r == LZ_CHUNK);
  if(r != LZ_END || s->out != f->size || (f->has_crc && crc_of(out, (size_t)f->size) != f->crc))
  {
    free(out);
    return NULL;
  }
  return out;
}

/* The archive's header, from the place at, a whole number of blocks from its start:
   the layout, and where the header's own packed stream starts (its pieces' end, as far
   as they are known). 1, 0 when it isn't this archive's or can't be read, -1. */
static int read_header(sevenz_ctx_t *sc, const sz_head_t *h, const uint64_t at, sz_layout_t *l, uint64_t *header_from,
    lz_state_t *s, lz_in_t *in)
{
  const uint64_t x = 32 + h->next_offset;
  unsigned char *raw = malloc((size_t)h->next_size);
  int result = 0;
  memset(l, 0, sizeof(*l));
  if(raw == NULL)
    return -1;
  *header_from = x;
  if(usable_from(sc, at) < h->next_size || read_at(&sc->disk, raw, (unsigned int)h->next_size, at) != (int)h->next_size
      || crc_of(raw, (size_t)h->next_size) != h->next_crc)
  {
    free(raw);
    return 0;
  }
  if(raw[0] == 0x17)
  {
    /* packed: its streams info says where and how */
    sz_layout_t hl;
    rd_t r;
    r.p = raw + 1;
    r.n = (size_t)h->next_size - 1;
    r.i = 0;
    r.bad = 0;
    if(rd_streams(&r, &hl) == 0 && hl.folder_count == 1 && hl.folders[0].pack_at + hl.folders[0].pack_size <= x
        && hl.folders[0].pack_size <= SZ_HEADER_MAX && at >= x - hl.folders[0].pack_at)
    {
      /* in the piece the end header lies in, as a rule just before it */
      const sz_folder_t *f = &hl.folders[0];
      const uint64_t d = at - (x - f->pack_at);
      unsigned char *packed = malloc((size_t)f->pack_size + 1);
      if(packed == NULL)
        result = -1;
      else if(usable_from(sc, d) >= x - f->pack_at
          && read_at(&sc->disk, packed, (unsigned int)f->pack_size, d) == (int)f->pack_size)
      {
        unsigned char *header = unpack_whole(f, packed, s, in);
        if(header != NULL)
        {
          result = rd_header(header, (size_t)f->size, l) == 0 ? 1 : 0;
          *header_from = f->pack_at;
          free(header);
        }
      }
      free(packed);
    }
    layout_free(&hl);
  }
  else
    result = rd_header(raw, (size_t)h->next_size, l) == 0 ? 1 : 0;
  free(raw);
  if(result > 0)
  {
    /* the folders lie between the start and the header */
    unsigned int i;
    for(i = 0; i < l->folder_count; i++)
      if(l->folders[i].pack_at < 32 || l->folders[i].pack_at + l->folders[i].pack_size > *header_from)
        result = 0;
    if(result == 0)
      layout_free(l);
  }
  return result;
}

static int by_u64(const void *a, const void *b)
{
  const uint64_t x = *(const uint64_t *)a;
  const uint64_t y = *(const uint64_t *)b;
  return x < y ? -1 : x > y;
}

/* The places the archive's header may lie: a whole number of blocks from its start,
   with its CRC-32; the one right after the start first, then the nearest. */
static unsigned int header_places(sevenz_ctx_t *sc, const sz_head_t *h, uint64_t *found)
{
  const uint64_t x = 32 + h->next_offset;
  const uint32_t want = (uint32_t)(x % sc->block);
  unsigned char *raw = malloc((size_t)h->next_size);
  uint64_t dist[SZ_ENDS_TRIED];
  unsigned int count = 0;
  size_t i;
  if(raw == NULL)
    return 0;
  for(i = 0; i < sc->end_count; i++)
  {
    const uint64_t e = sc->ends[i];
    const uint64_t d = e == h->at + x ? 0 : (e > h->at ? e - h->at : h->at - e + 1);
    unsigned int k;
    if(res_of(sc, e) != want || usable_from(sc, e) < h->next_size)
      continue;
    if(count == SZ_ENDS_TRIED && d >= dist[count - 1])
      continue;
    if(read_at(&sc->disk, raw, (unsigned int)h->next_size, e) != (int)h->next_size
        || crc_of(raw, (size_t)h->next_size) != h->next_crc)
      continue;
    k = count < SZ_ENDS_TRIED ? count++ : count - 1;
    found[k] = e;
    dist[k] = d;
    while(k > 0 && dist[k - 1] > dist[k])
    {
      const uint64_t a = found[k - 1];
      const uint64_t b = dist[k - 1];
      found[k - 1] = found[k];
      dist[k - 1] = dist[k];
      found[k] = a;
      dist[k] = b;
      k--;
    }
  }
  free(raw);
  return count;
}

/* After the last folder: the header's own packed stream and the header, as they lie at
   the place the header was found. From x (all before it checked), with the map. */
static int place_tail(sz_walk_t *w, const uint64_t x, const uint64_t header_from)
{
  const unsigned int B = w->sc->block;
  const uint64_t tail_disk = w->anchor_at - (w->anchor_x - header_from);
  const uint64_t n = w->size - header_from;
  unsigned char *want = malloc((size_t)n + 1);
  unsigned char *have = malloc((size_t)n + 1);
  uint64_t f = n;
  uint64_t b;
  int result = 0;
  if(want == NULL || have == NULL)
  {
    free(want);
    free(have);
    return -1;
  }
  if(read_at(&w->sc->disk, want, (unsigned int)n, tail_disk) == (int)n)
  {
    const int got = x <= header_from ? walk_read(w, header_from, have, (size_t)n) : 0;
    uint64_t i;
    for(i = 0; i < (uint64_t)(got > 0 ? got : 0) && i < n && have[i] == want[i]; i++)
      ;
    f = header_from + i;
    if(x <= header_from && i == n)
      result = 1;
    else
    {
      /* joined to the piece the header lies in at the latest block that can be */
      b = f / B * B;
      if(b < x)
        b = (x + B - 1) / B * B;
      if(b > header_from)
        b = header_from / B * B;
      if(b <= w->anchor_x && w->anchor_at >= w->anchor_x - b
          && usable_from(w->sc, w->anchor_at - (w->anchor_x - b)) > w->anchor_x - b)
      {
        if(map_set(&w->map, b, w->anchor_at - (w->anchor_x - b)) < 0)
          result = -1;
        else
          result = b >= x ? 1 : 0;
      }
    }
  }
  free(want);
  free(have);
  return result;
}

/* One archive, from its signature header h. */
static int rebuild_archive(sevenz_ctx_t *sc, const sz_head_t *h, const rebuild_out_t *out, rebuild_chain_stats_t *stats)
{
  uint64_t places[SZ_ENDS_TRIED];
  const unsigned int place_count = header_places(sc, h, places);
  const uint64_t x = 32 + h->next_offset;
  sz_walk_t w;
  sz_layout_t l;
  sz_take_t tk;
  uint64_t header_from = x;
  unsigned int p;
  unsigned int i;
  unsigned int good = 0;
  unsigned int total = 0;
  int all = 1;
  int found = 0;
  int result = 0;
  memset(&w, 0, sizeof(w));
  memset(&tk, 0, sizeof(tk));
  memset(&l, 0, sizeof(l));
  w.sc = sc;
  w.size = x + h->next_size;
  w.anchor_x = x;
  w.in = malloc(sizeof(lz_in_t));
  w.states = malloc(4 * sizeof(lz_state_t));
  tk.buf = malloc(TAKE_BUF + 8);
  if(w.in == NULL || w.states == NULL || tk.buf == NULL)
  {
    result = -1;
    goto done;
  }
  for(p = 0; p < place_count && !found; p++)
  {
    const int r = read_header(sc, h, places[p], &l, &header_from, &w.states[1], w.in);
    if(r < 0)
    {
      result = -1;
      goto done;
    }
    if(r > 0)
    {
      found = 1;
      w.anchor_at = places[p];
    }
  }
  if(!found)
  {
    DBG("7z: %llu: no header found (%u places)\n", (unsigned long long)h->at, place_count);
    stats->broken++;
    goto done;
  }
  for(i = 0; i < l.folder_count; i++)
    if(!l.folders[i].supported)
    {
      DBG("7z: %llu: a folder packed in a way not followed\n", (unsigned long long)h->at);
      if(w.anchor_at == h->at + x)
        stats->whole++;
      else
        stats->broken++;
      goto done;
    }
  w.in->read = walk_read;
  w.in->ctx = &w;
  if(map_set(&w.map, 0, h->at) < 0)
  {
    result = -1;
    goto done;
  }
  w.verified_to = 32;
  if(w.anchor_at == h->at + x && w.size >= SZ_VERIFY_MAX)
  {
    /* whole as far as can be told without unpacking it */
    stats->whole++;
    goto done;
  }
  for(i = 0; i < l.folder_count; i++)
  {
    const sz_folder_t *f = &l.folders[i];
    int r;
    if(stopping(out))
    {
      stats->stopped = 1;
      goto done;
    }
    take_start(&tk, f, l.files + f->first_file);
    r = f->method == M_COPY ? follow_copy(&w, f, &tk) : follow(&w, f, &tk);
    if(r > 0 && f->method == M_LZMA2 && !checks_out(f, &tk))
      r = settle(&w, f, &tk);
    if(r < 0 || w.no_memory)
    {
      result = -1;
      goto done;
    }
    if(!(r > 0 && checks_out(f, &tk)))
      all = 0;
    good += tk.good;
    total += f->files;
    DBG("7z: %llu: folder %u of %u %s, %u files of %u checked\n", (unsigned long long)h->at, i + 1, l.folder_count,
        r > 0 ? "unpacked" : "broken", tk.good, f->files);
  }
  {
    const int r = place_tail(&w, l.folder_count > 0 ? w.verified_to : header_from, header_from);
    if(r < 0)
    {
      result = -1;
      goto done;
    }
    if(r == 0)
      all = 0;
  }
  {
    /* the pieces, with blanks where nothing was found */
    rebuild_piece_t *pieces = malloc(((size_t)w.map.count + 1) * sizeof(rebuild_piece_t));
    unsigned int count = 0;
    unsigned int placed = 0;
    if(pieces == NULL)
    {
      result = -1;
      goto done;
    }
    for(i = 0; i < w.map.count; i++)
    {
      const uint64_t from = w.map.v[i].from;
      const uint64_t to = i + 1 < w.map.count ? w.map.v[i + 1].from : w.size;
      if(to <= from)
        continue;
      if(count > 0 && w.map.v[i].at != HOLE && pieces[count - 1].offset != REBUILD_BLANK
          && pieces[count - 1].offset + pieces[count - 1].length == w.map.v[i].at)
      {
        pieces[count - 1].length += to - from;
        continue;
      }
      if(count > 0 && w.map.v[i].at == HOLE && pieces[count - 1].offset == REBUILD_BLANK)
      {
        pieces[count - 1].length += to - from;
        continue;
      }
      pieces[count].offset = w.map.v[i].at == HOLE ? REBUILD_BLANK : w.map.v[i].at;
      pieces[count].length = to - from;
      if(w.map.v[i].at != HOLE)
        placed++;
      count++;
    }
    {
      const int whole = all && placed == 1 && count == 1;
      if(whole)
        stats->whole++;
      else
        stats->broken++;
      if((placed > 1 || (whole && (out->listed == NULL || out->listed(out->ctx, h->at) == 0))) && !stopping(out))
      {
        rebuild_file_t rf;
        memset(&rf, 0, sizeof(rf));
        rf.ext = "7z";
        rf.header = "own";
        rf.pieces = pieces;
        rf.piece_count = count;
        rf.size = w.size;
        if(all)
          rf.proven = placed - 1;
        else
          rf.likely = placed - 1;
        rf.parts = good;
        rf.parts_total = total;
        rf.first_offset = h->at;
        rf.picture = all ? 1.0 : 0.0;
        out->file(out->ctx, &rf);
        if(whole)
          stats->missed++;
        else
        {
          stats->joins += placed - 1;
          if(all)
          {
            stats->proven += placed - 1;
            stats->files++;
          }
          else
            stats->partial++;
        }
        /* an archive proven whole keeps its pieces from the others */
        for(i = 0; i < count && all; i++)
          if(pieces[i].offset != REBUILD_BLANK && claim(sc, pieces[i].offset, pieces[i].offset + pieces[i].length) < 0)
            result = -1;
      }
      DBG("7z: %llu: %u pieces, %u blank, %u of %u files checked%s, %llu tries, %llu bytes tried in all\n",
          (unsigned long long)h->at, placed, count - placed, good, total, all ? ", proven" : "",
          (unsigned long long)w.tries, (unsigned long long)sc->spent);
    }
    free(pieces);
  }
done:
  layout_free(&l);
  free(w.map.v);
  free(w.ring.buf);
  free(w.in);
  free(w.states);
  free(tk.buf);
  return result;
}

/* ---- the plug-in ------------------------------------------------------------------- */

sevenz_ctx_t *sevenz_new(const reader_t *disk, const rebuild_range_t *ranges, const unsigned int range_count,
    const unsigned int block, const uint64_t origin)
{
  sevenz_ctx_t *sc = calloc(1, sizeof(*sc));
  if(sc == NULL)
    return NULL;
  sc->disk = *disk;
  sc->ranges = ranges;
  sc->range_count = range_count;
  sc->block = block;
  sc->origin = origin;
  return sc;
}

static int by_at(const void *a, const void *b)
{
  const sz_head_t *x = (const sz_head_t *)a;
  const sz_head_t *y = (const sz_head_t *)b;
  return x->at < y->at ? -1 : x->at > y->at;
}

int sevenz_finish(sevenz_ctx_t *sc, const rebuild_out_t *out, rebuild_chain_stats_t *stats)
{
  size_t i;
  if(sc->head_count > 0)
    qsort(sc->heads, sc->head_count, sizeof(sz_head_t), by_at);
  if(sc->end_count > 0)
    qsort(sc->ends, sc->end_count, sizeof(uint64_t), by_u64);
  DBG("7z: %zu archives, %zu places a header may start%s\n", sc->head_count, sc->end_count,
      sc->full ? " (more not noted)" : "");
  for(i = 0; i < sc->head_count; i++)
  {
    if(stopping(out))
    {
      stats->stopped = 1;
      return 0;
    }
    if(out->progress != NULL)
      out->progress(out->ctx, "7z", i + 1, sc->head_count);
    stats->found++;
    if(rebuild_archive(sc, &sc->heads[i], out, stats) < 0)
      return -1;
  }
  return 0;
}

int sevenz_no_memory(const sevenz_ctx_t *sc)
{
  return sc->no_memory;
}

void sevenz_free(sevenz_ctx_t *sc)
{
  free(sc->heads);
  free(sc->ends);
  free(sc->claims);
  free(sc);
}
