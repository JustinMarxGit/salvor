/*
 * salvor-engine — Rebuild ZIP-based files in pieces (docs/research/rebuild-fragmented-files.md):
 * Office documents (docx, xlsx, pptx), OpenDocument, EPUB, JAR, APK and plain ZIP.
 *
 * A ZIP file is a run of entries, each a local header and its data, then a table of
 * contents (the central directory) and its end record. Each entry's data carries the
 * CRC-32 of what it unpacks to, and the table of contents says where every entry starts
 * and what it holds. So a join is made only where it is proven:
 *   - inside an entry's data, when the data then unpacks to exactly its size and CRC-32
 *     (a wrong piece fails that 4 billion times to 1);
 *   - at the start of an entry, or in the table of contents, only when the table of
 *     contents found for this file names that entry there (name, CRC-32, sizes, date).
 * The candidates for the piece that follows a break are few: the next thing in the file
 * (a local header, the table of contents, a data descriptor) has to lie at the same
 * place within a block as it does in the file, since every piece starts on a block. A
 * file whose entries, table of contents and end all lie where they should, one after
 * another, is whole: PhotoRec's own copy is right, and it isn't listed.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define _FILE_OFFSET_BITS 64
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <zlib.h>
#include "rebuild_int.h"
#ifdef ZIP_DEBUG
#include <stdio.h>
#define DBG(...) fprintf(stderr, __VA_ARGS__)
#else
#define DBG(...) do { } while(0)
#endif

#define SIG_LFH 0x04034b50u
#define SIG_CDH 0x02014b50u
#define SIG_EOCD 0x06054b50u
#define SIG_DD 0x08074b50u
#define SIG_EOCD64 0x06064b50u
#define SIG_LOC64 0x07064b50u
#define LFH_SIZE 30u
#define CDH_SIZE 46u
#define EOCD_SIZE 22u
#define EOCD64_SIZE 56u
#define LOC64_SIZE 20u
#define NAME_MAX_LEN 1024u
#define EXTRA_MAX 8192u
#define HEAD_MAX (CDH_SIZE + NAME_MAX_LEN + EXTRA_MAX)
/* Flag bits no writer sets: 7 to 10, 12, 14 and 15. */
#define FLAGS_UNUSED 0xD780u
#define FLAG_ENCRYPTED 0x0001u
#define FLAG_DESCRIPTOR 0x0008u
#define FLAG_CD_ENCRYPTED 0x2000u
#define DEFLATED 8u
#define STORED 0u
/* A table of contents larger than this isn't read (a million entries). */
#define CD_MAX (96u << 20)
/* An entry's unpacking state is kept every so many blocks of its data, at most so many
   times (then every other one goes and the spacing doubles): a try at a break starts
   from the nearest one before it. */
#define CHECK_EVERY 16u
#define CHECKS_MAX 128u
/* Unpacking done while trying pieces: for one file, and for all. A wrong piece fails
   within a few kilobytes as a rule. */
#define TRY_BUDGET (64ull << 20)
#define ALL_BUDGET (2ull << 30)
/* Places a piece could continue from, for one break. */
#define ANCHORS_MAX 4096u
/* A break with no piece found for it at the next thing in the file: blocks nearby are
   tried as the piece that carries on, the nearest first, for so many blocks each way,
   at most so many breaks deep in one entry; from the latest so many blocks before
   where it went wrong. */
#define NEAR_BLOCKS 1024u
#define MIDDLE_DEPTH 2
#define MIDDLE_FROM 8u
/* gzip: blocks tried each way for the next piece (a wrong one costs a read of 512 bytes
   and is turned down within bytes, so further than for ZIP) */
#define GZ_NEAR_BLOCKS 4096u
/* gzip: how much of a piece's packed data must unpack right before it is joined (or to
   the member's end), and how many of the bytes it unpacks to must have been checked as
   XML. With 512-byte blocks, random bytes unpacked by the codes of a drawing's path data
   (digits, commas, spaces) read as its XML for a block or more; and random bytes that
   unpack to "<?" or "<!--" start a processing instruction or comment, which takes
   anything until it ends. A wrong piece taken there makes every break after it look the
   same. 4 KiB of packed data, and as many bytes checked, never has. */
#define GZ_EVIDENCE 4096u
/* and from the latest so many before where a try at one went wrong */
#define DEEPER_FROM 4u
/* States kept along a try, at each block. */
#define ALONG_MAX 256u
/* Tables of contents tried for one file. */
#define CDS_MAX 8u
#define WINDOW (256u << 10)
#define OUT_SIZE (64u << 10)
/* Output is taken a little at a time, so where the XML went wrong is known closely in
   the packed data too. */
#define OUT_STEP 1024u

static uint16_t le16(const unsigned char *p)
{
  return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t le32(const unsigned char *p)
{
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t le64(const unsigned char *p)
{
  return (uint64_t)le32(p) | (uint64_t)le32(p + 4) << 32;
}

static void put16(unsigned char *p, const unsigned int v)
{
  p[0] = (unsigned char)v;
  p[1] = (unsigned char)(v >> 8);
}

static void put32(unsigned char *p, const uint32_t v)
{
  put16(p, v & 0xFFFF);
  put16(p + 2, v >> 16);
}

static uint32_t fnv(const unsigned char *p, const size_t n)
{
  uint32_t h = 2166136261u;
  size_t i;
  for(i = 0; i < n; i++)
    h = (h ^ p[i]) * 16777619u;
  return h;
}

/* ======================================================================================
   The catalogue: every local header, central record, end record and data descriptor in
   the space, found by its signature wherever it lies.
   ====================================================================================== */

typedef struct
{
  uint64_t at;              /* where its signature is on the disk */
  uint64_t csize;           /* packed size; a local header with a data descriptor has 0 */
  uint64_t usize;
  uint64_t local;           /* central record: where its entry's local header is in the file */
  uint32_t crc;
  uint32_t name_hash;
  uint32_t when;            /* DOS time, and date in the high half */
  uint16_t method;
  uint16_t flags;
  uint16_t need;            /* version needed to extract */
  uint16_t name_len;
  uint16_t extra_len;
  uint16_t comment_len;     /* central record */
  uint8_t zip64;            /* has a ZIP64 field: a data descriptor's sizes are 8 bytes */
} zrec_t;

typedef struct
{
  zrec_t *v;
  size_t count;
  size_t room;
  uint32_t *by_res;         /* indices, by where in a block they lie, then by place */
} zrecs_t;

typedef struct
{
  uint64_t at;              /* the end record's signature on the disk */
  uint64_t entries;
  uint64_t cd_size;
  uint64_t cd_offset;       /* in the file */
  uint64_t logical;         /* where the end record is in the file */
  uint16_t comment_len;
  uint8_t zip64;
} zend_t;

typedef struct
{
  uint64_t at;
  uint32_t crc;
  uint32_t w[4];            /* sizes: 4 bytes each, or 8 */
} zdesc_t;

typedef struct
{
  uint64_t start;
  uint64_t end;             /* exclusive */
  uint64_t owner;           /* the disk offset of the file it belongs to */
} zclaim_t;

struct zip_ctx
{
  reader_t disk;
  const rebuild_range_t *ranges;
  unsigned int range_count;
  unsigned int block;
  uint64_t origin;
  uint64_t scanned_to;
  unsigned char *hbuf;
  zrecs_t lfh;
  zrecs_t cdh;
  zend_t *ends;
  size_t end_count;
  size_t end_room;
  zdesc_t *descs;
  size_t desc_count;
  size_t desc_room;
  zclaim_t *claims;         /* by start, apart */
  size_t claim_count;
  size_t claim_room;
  uint64_t budget;          /* unpacking left for tries, for all files */
  int no_memory;
  unsigned int formats;     /* REBUILD_ZIP, REBUILD_GZIP */
  uint64_t *gz;             /* gzip headers, by place */
  size_t gz_count;
  size_t gz_room;
};

static int grow(void **v, size_t *room, const size_t count, const size_t size)
{
  if(count < *room)
    return 0;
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

/* Where x (on the disk) lies within a block. */
static uint32_t res_of(const zip_ctx_t *zc, const uint64_t x)
{
  return (uint32_t)mod_of((int64_t)(x - zc->origin), zc->block);
}

static int dos_ok(const uint16_t t, const uint16_t d)
{
  if(t == 0 && d == 0)
    return 1;
  return (t & 31) <= 29 && ((t >> 5) & 63) <= 59 && (t >> 11) <= 23
    && (d & 31) >= 1 && ((d >> 5) & 15) >= 1 && ((d >> 5) & 15) <= 12;
}

static int method_known(const unsigned int m)
{
  return m <= 20 || (m >= 93 && m <= 99);
}

static int name_ok(const unsigned char *p, const size_t n)
{
  size_t i;
  for(i = 0; i < n; i++)
    if(p[i] < 0x20)
      return 0;
  return 1;
}

/* The ZIP64 field (id 1) in extra: the values whose own field is all ones, in order.
   1 when there is one, 0 when not, -1 when it is too short for them. */
static int zip64_extra(const unsigned char *x, const size_t len, uint64_t *usize, uint64_t *csize, uint64_t *local)
{
  size_t i = 0;
  while(i + 4 <= len)
  {
    const unsigned int id = le16(x + i);
    const size_t sz = le16(x + i + 2);
    if(i + 4 + sz > len)
      return 0;
    if(id == 1)
    {
      size_t o = i + 4;
      const size_t e = i + 4 + sz;
      if(usize != NULL && *usize == 0xFFFFFFFFu)
      {
        if(o + 8 > e)
          return -1;
        *usize = le64(x + o);
        o += 8;
      }
      if(csize != NULL && *csize == 0xFFFFFFFFu)
      {
        if(o + 8 > e)
          return -1;
        *csize = le64(x + o);
        o += 8;
      }
      if(local != NULL && *local == 0xFFFFFFFFu)
      {
        if(o + 8 > e)
          return -1;
        *local = le64(x + o);
      }
      return 1;
    }
    i += 4 + sz;
  }
  return 0;
}

/* A local header at q (avail bytes there): its length with name and extra, or 0. */
static size_t parse_lfh(const unsigned char *q, const size_t avail, zrec_t *r)
{
  unsigned int nlen;
  unsigned int xlen;
  uint16_t t;
  uint16_t d;
  int z;
  if(avail < LFH_SIZE || le32(q) != SIG_LFH)
    return 0;
  memset(r, 0, sizeof(*r));
  r->need = le16(q + 4);
  r->flags = le16(q + 6);
  r->method = le16(q + 8);
  t = le16(q + 10);
  d = le16(q + 12);
  r->crc = le32(q + 14);
  r->csize = le32(q + 18);
  r->usize = le32(q + 22);
  nlen = le16(q + 26);
  xlen = le16(q + 28);
  if((r->need & 0xFF) > 63 || (r->need >> 8) > 30 || (r->flags & FLAGS_UNUSED) != 0 || !method_known(r->method)
      || !dos_ok(t, d) || nlen == 0 || nlen > NAME_MAX_LEN || xlen > EXTRA_MAX || avail < LFH_SIZE + nlen + xlen
      || !name_ok(q + LFH_SIZE, nlen))
    return 0;
  z = zip64_extra(q + LFH_SIZE + nlen, xlen, &r->usize, &r->csize, NULL);
  if(z < 0 || ((r->csize == 0xFFFFFFFFu || r->usize == 0xFFFFFFFFu) && z == 0))
    return 0;
  r->zip64 = z > 0;
  if(r->method == STORED && !(r->flags & (FLAG_DESCRIPTOR | FLAG_ENCRYPTED)) && r->csize != r->usize)
    return 0;
  r->when = t | (uint32_t)d << 16;
  r->name_hash = fnv(q + LFH_SIZE, nlen);
  r->name_len = (uint16_t)nlen;
  r->extra_len = (uint16_t)xlen;
  return LFH_SIZE + nlen + xlen;
}

/* A central record at q: its whole length, or 0. Needs its name and extra in avail. */
static size_t parse_cdh(const unsigned char *q, const size_t avail, zrec_t *r)
{
  unsigned int made;
  unsigned int nlen;
  unsigned int xlen;
  unsigned int clen;
  unsigned int disk;
  uint16_t t;
  uint16_t d;
  if(avail < CDH_SIZE || le32(q) != SIG_CDH)
    return 0;
  memset(r, 0, sizeof(*r));
  made = le16(q + 4);
  r->need = le16(q + 6);
  r->flags = le16(q + 8);
  r->method = le16(q + 10);
  t = le16(q + 12);
  d = le16(q + 14);
  r->crc = le32(q + 16);
  r->csize = le32(q + 20);
  r->usize = le32(q + 24);
  nlen = le16(q + 28);
  xlen = le16(q + 30);
  clen = le16(q + 32);
  disk = le16(q + 34);
  r->local = le32(q + 42);
  if((made & 0xFF) > 63 || (made >> 8) > 30 || (r->need & 0xFF) > 63 || (r->need >> 8) > 30
      || (r->flags & FLAGS_UNUSED) != 0 || !method_known(r->method) || !dos_ok(t, d) || nlen == 0
      || nlen > NAME_MAX_LEN || xlen > EXTRA_MAX || (disk != 0 && disk != 0xFFFF)
      || avail < CDH_SIZE + nlen + xlen || !name_ok(q + CDH_SIZE, nlen))
    return 0;
  if(zip64_extra(q + CDH_SIZE + nlen, xlen, &r->usize, &r->csize, &r->local) < 0)
    return 0;
  if(r->csize == 0xFFFFFFFFu || r->usize == 0xFFFFFFFFu || r->local == 0xFFFFFFFFu)
  {
    /* all ones with no ZIP64 field for it: really that value */
  }
  r->zip64 = r->csize >= 0xFFFFFFFFu || r->usize >= 0xFFFFFFFFu;
  if(r->method == STORED && !(r->flags & FLAG_ENCRYPTED) && r->csize != r->usize)
    return 0;
  r->when = t | (uint32_t)d << 16;
  r->name_hash = fnv(q + CDH_SIZE, nlen);
  r->name_len = (uint16_t)nlen;
  r->extra_len = (uint16_t)xlen;
  r->comment_len = (uint16_t)clen;
  return CDH_SIZE + nlen + xlen + clen;
}

/* An end record at disk offset at (q holds avail bytes from it). */
static int parse_eocd(zip_ctx_t *zc, const unsigned char *q, const size_t avail, const uint64_t at, zend_t *e)
{
  unsigned int disk;
  unsigned int cd_disk;
  uint64_t on_disk;
  if(avail < EOCD_SIZE || le32(q) != SIG_EOCD)
    return 0;
  memset(e, 0, sizeof(*e));
  e->at = at;
  disk = le16(q + 4);
  cd_disk = le16(q + 6);
  on_disk = le16(q + 8);
  e->entries = le16(q + 10);
  e->cd_size = le32(q + 12);
  e->cd_offset = le32(q + 16);
  e->comment_len = le16(q + 20);
  if(e->entries == 0xFFFF || e->cd_size == 0xFFFFFFFFu || e->cd_offset == 0xFFFFFFFFu || disk == 0xFFFF)
  {
    /* ZIP64: its own end record and the locator of it lie just before */
    unsigned char b[EOCD64_SIZE + LOC64_SIZE];
    if(at < sizeof(b) || read_at(&zc->disk, b, sizeof(b), at - sizeof(b)) != (int)sizeof(b)
        || le32(b) != SIG_EOCD64 || le32(b + EOCD64_SIZE) != SIG_LOC64 || le64(b + 4) != EOCD64_SIZE - 12
        || le32(b + 16) != 0 || le32(b + 20) != 0 || le64(b + 24) != le64(b + 32))
      return 0;
    e->entries = le64(b + 32);
    e->cd_size = le64(b + 40);
    e->cd_offset = le64(b + 48);
    if(le64(b + EOCD64_SIZE + 8) != e->cd_offset + e->cd_size)
      return 0;
    e->logical = e->cd_offset + e->cd_size + EOCD64_SIZE + LOC64_SIZE;
    e->zip64 = 1;
  }
  else
  {
    if(disk != 0 || cd_disk != 0 || on_disk != e->entries)
      return 0;
    e->logical = e->cd_offset + e->cd_size;
  }
  if(e->entries == 0 || e->cd_size < e->entries * CDH_SIZE || e->cd_size > CD_MAX)
    return 0;
  /* Every piece starts on a block, so the record lies where it does within a block in
     the file too. */
  return res_of(zc, at) == e->logical % zc->block;
}

static void add_record(zip_ctx_t *zc, const unsigned char *q, const size_t avail, const uint64_t at)
{
  const unsigned int kind = le16(q + 2);
  if(kind == 0x0403)
  {
    zrec_t r;
    if(parse_lfh(q, avail, &r) == 0)
      return;
    r.at = at;
    if(grow((void **)&zc->lfh.v, &zc->lfh.room, zc->lfh.count, sizeof(zrec_t)) < 0)
    {
      zc->no_memory = 1;
      return;
    }
    zc->lfh.v[zc->lfh.count++] = r;
  }
  else if(kind == 0x0201)
  {
    zrec_t r;
    if(parse_cdh(q, avail, &r) == 0)
      return;
    r.at = at;
    if(grow((void **)&zc->cdh.v, &zc->cdh.room, zc->cdh.count, sizeof(zrec_t)) < 0)
    {
      zc->no_memory = 1;
      return;
    }
    zc->cdh.v[zc->cdh.count++] = r;
  }
  else if(kind == 0x0605)
  {
    zend_t e;
    if(!parse_eocd(zc, q, avail, at, &e))
      return;
    if(grow((void **)&zc->ends, &zc->end_room, zc->end_count, sizeof(zend_t)) < 0)
    {
      zc->no_memory = 1;
      return;
    }
    zc->ends[zc->end_count++] = e;
  }
  else if(kind == 0x0807 && avail >= 16)
  {
    zdesc_t d;
    d.at = at;
    d.crc = le32(q + 4);
    d.w[0] = le32(q + 8);
    d.w[1] = le32(q + 12);
    d.w[2] = avail >= 24 ? le32(q + 16) : 0;
    d.w[3] = avail >= 24 ? le32(q + 20) : 0;
    if(grow((void **)&zc->descs, &zc->desc_room, zc->desc_count, sizeof(zdesc_t)) < 0)
    {
      zc->no_memory = 1;
      return;
    }
    zc->descs[zc->desc_count++] = d;
  }
}

static int gz_magic(const unsigned char *q, const size_t avail);

/* gzip headers in the chunk, wherever they lie: a file's first member starts on a block,
   the members after it anywhere. */
static void gz_chunk(zip_ctx_t *zc, const unsigned char *p, const size_t n, const uint64_t offset,
    const uint64_t range_end, size_t i)
{
  while(i < n && !zc->no_memory)
  {
    const unsigned char *f = memchr(p + i, 0x1F, n - i);
    unsigned char h[10];
    const unsigned char *q;
    uint64_t at;
    if(f == NULL)
      break;
    i = (size_t)(f - p);
    at = offset + i;
    if(at + 10 > range_end)
      break;
    q = f;
    if(i + 10 > n)
    {
      if(read_at(&zc->disk, h, 10, at) != 10)
      {
        i++;
        continue;
      }
      q = h;
    }
    if(gz_magic(q, 10))
    {
      if(grow((void **)&zc->gz, &zc->gz_room, zc->gz_count, sizeof(uint64_t)) < 0)
      {
        zc->no_memory = 1;
        return;
      }
      zc->gz[zc->gz_count++] = at;
    }
    i++;
  }
}

void zip_chunk(void *ctx, const unsigned char *p, const size_t n, const uint64_t offset, const uint64_t range_end)
{
  zip_ctx_t *zc = (zip_ctx_t *)ctx;
  size_t i = offset < zc->scanned_to ? (size_t)(zc->scanned_to - offset) : 0;
  if(zc->no_memory)
    return;
  if(zc->formats & REBUILD_GZIP)
    gz_chunk(zc, p, n, offset, range_end, i);
  if(!(zc->formats & REBUILD_ZIP))
    i = n;
  while(i < n && !zc->no_memory)
  {
    const unsigned char *f = memchr(p + i, 'P', n - i);
    const unsigned char *q;
    uint64_t at;
    size_t avail;
    unsigned int kind;
    if(f == NULL)
      break;
    i = (size_t)(f - p);
    at = offset + i;
    if(at + 4 > range_end)
      break;
    avail = n - i;
    if(at + avail > range_end)
      avail = (size_t)(range_end - at);
    q = f;
    if(i + 4 <= n && (f[1] != 'K' || (le16(f + 2) != 0x0403 && le16(f + 2) != 0x0201 && le16(f + 2) != 0x0605
        && le16(f + 2) != 0x0807)))
    {
      i++;
      continue;
    }
    if(avail < HEAD_MAX && at + avail < range_end)
    {
      /* a record cut by the chunk's end is read whole */
      const size_t want = range_end - at < HEAD_MAX ? (size_t)(range_end - at) : HEAD_MAX;
      const int got = read_at(&zc->disk, zc->hbuf, (unsigned int)want, at);
      if(got < 4)
      {
        i++;
        continue;
      }
      q = zc->hbuf;
      avail = (size_t)got;
    }
    kind = q[1] == 'K' ? le16(q + 2) : 0;
    if(kind == 0x0403 || kind == 0x0201 || kind == 0x0605 || kind == 0x0807)
      add_record(zc, q, avail, at);
    i++;
  }
  if(offset + n > zc->scanned_to)
    zc->scanned_to = offset + n;
}

static int by_at(const void *a, const void *b)
{
  const zrec_t *x = (const zrec_t *)a;
  const zrec_t *y = (const zrec_t *)b;
  return x->at < y->at ? -1 : x->at > y->at;
}

typedef struct
{
  uint64_t at;
  uint32_t res;
  uint32_t index;
} zkey_t;

static int by_res(const void *a, const void *b)
{
  const zkey_t *x = (const zkey_t *)a;
  const zkey_t *y = (const zkey_t *)b;
  if(x->res != y->res)
    return x->res < y->res ? -1 : 1;
  return x->at < y->at ? -1 : x->at > y->at;
}

static int index_records(zip_ctx_t *zc, zrecs_t *rs)
{
  size_t i;
  zkey_t *keys;
  if(rs->count == 0)
    return 0;
  qsort(rs->v, rs->count, sizeof(zrec_t), by_at);
  /* the same record seen twice where chunks overlap */
  {
    size_t k = 0;
    for(i = 0; i < rs->count; i++)
      if(k == 0 || rs->v[k - 1].at != rs->v[i].at)
        rs->v[k++] = rs->v[i];
    rs->count = k;
  }
  rs->by_res = malloc(rs->count * sizeof(uint32_t));
  keys = malloc(rs->count * sizeof(zkey_t));
  if(rs->by_res == NULL || keys == NULL)
  {
    free(keys);
    return -1;
  }
  for(i = 0; i < rs->count; i++)
  {
    keys[i].at = rs->v[i].at;
    keys[i].res = res_of(zc, rs->v[i].at);
    keys[i].index = (uint32_t)i;
  }
  qsort(keys, rs->count, sizeof(zkey_t), by_res);
  for(i = 0; i < rs->count; i++)
    rs->by_res[i] = keys[i].index;
  free(keys);
  return 0;
}

/* The records at r within a block: by_res[*lo] to by_res[*hi - 1]. */
static void at_res(const zip_ctx_t *zc, const zrecs_t *rs, const uint32_t r, size_t *lo, size_t *hi)
{
  size_t a = 0;
  size_t b = rs->count;
  while(a < b)
  {
    const size_t m = (a + b) / 2;
    if(res_of(zc, rs->v[rs->by_res[m]].at) < r)
      a = m + 1;
    else
      b = m;
  }
  *lo = a;
  b = rs->count;
  while(a < b)
  {
    const size_t m = (a + b) / 2;
    if(res_of(zc, rs->v[rs->by_res[m]].at) <= r)
      a = m + 1;
    else
      b = m;
  }
  *hi = a;
}

static const zrec_t *record_at(const zrecs_t *rs, const uint64_t at)
{
  size_t a = 0;
  size_t b = rs->count;
  while(a < b)
  {
    const size_t m = (a + b) / 2;
    if(rs->v[m].at < at)
      a = m + 1;
    else
      b = m;
  }
  return a < rs->count && rs->v[a].at == at ? &rs->v[a] : NULL;
}

/* ======================================================================================
   The space: its ranges, and what files have claimed.
   ====================================================================================== */

static const rebuild_range_t *range_of(const zip_ctx_t *zc, const uint64_t off)
{
  unsigned int a = 0;
  unsigned int b = zc->range_count;
  while(a < b)
  {
    const unsigned int m = (a + b) / 2;
    if(zc->ranges[m].end < off)
      a = m + 1;
    else
      b = m;
  }
  return a < zc->range_count && zc->ranges[a].start <= off ? &zc->ranges[a] : NULL;
}

/* The first claim that ends after off. */
static size_t claim_after(const zip_ctx_t *zc, const uint64_t off)
{
  size_t a = 0;
  size_t b = zc->claim_count;
  while(a < b)
  {
    const size_t m = (a + b) / 2;
    if(zc->claims[m].end <= off)
      a = m + 1;
    else
      b = m;
  }
  return a;
}

/* How many bytes from off a file owned by owner may use: to the end of off's range, or
   to another file's claim. */
static uint64_t usable(const zip_ctx_t *zc, const uint64_t off, const uint64_t owner)
{
  const rebuild_range_t *r = range_of(zc, off);
  uint64_t end;
  size_t k;
  if(r == NULL)
    return 0;
  end = r->end + 1;
  for(k = claim_after(zc, off); k < zc->claim_count && zc->claims[k].start < end; k++)
    if(zc->claims[k].owner != owner)
    {
      if(zc->claims[k].start <= off)
        return 0;
      end = zc->claims[k].start;
      break;
    }
  return end - off;
}

/* How many bytes before off (off itself usable) a file owned by owner may use. */
static uint64_t usable_before(const zip_ctx_t *zc, const uint64_t off, const uint64_t owner)
{
  const rebuild_range_t *r = range_of(zc, off);
  uint64_t start;
  size_t k;
  if(r == NULL)
    return 0;
  start = r->start;
  k = claim_after(zc, start);
  for(; k < zc->claim_count && zc->claims[k].start <= off; k++)
    if(zc->claims[k].owner != owner)
    {
      if(zc->claims[k].end > off)
        return 0;
      start = zc->claims[k].end;
    }
  return off - start;
}

static int is_claimed(const zip_ctx_t *zc, const uint64_t off)
{
  const size_t k = claim_after(zc, off);
  return k < zc->claim_count && zc->claims[k].start <= off;
}

/* Claims start to end for owner; what owner claimed before goes. */
static int claim(zip_ctx_t *zc, const uint64_t start, const uint64_t end, const uint64_t owner)
{
  size_t k;
  if(end <= start)
    return 0;
  if(grow((void **)&zc->claims, &zc->claim_room, zc->claim_count, sizeof(zclaim_t)) < 0)
    return -1;
  k = claim_after(zc, start);
  memmove(&zc->claims[k + 1], &zc->claims[k], (zc->claim_count - k) * sizeof(zclaim_t));
  zc->claims[k].start = start;
  zc->claims[k].end = end;
  zc->claims[k].owner = owner;
  zc->claim_count++;
  return 0;
}

static void unclaim(zip_ctx_t *zc, const uint64_t owner)
{
  size_t i;
  size_t k = 0;
  for(i = 0; i < zc->claim_count; i++)
    if(zc->claims[i].owner != owner)
      zc->claims[k++] = zc->claims[i];
  zc->claim_count = k;
}

/* ======================================================================================
   A file as followed: its pieces so far, the last one open-ended.
   ====================================================================================== */

typedef struct
{
  rebuild_piece_t *v;       /* closed pieces */
  unsigned int count;
  unsigned int room;
  uint64_t open_from;       /* where in the file the open piece starts */
  uint64_t open_at;         /* and where it is on the disk (HOLE: an entry left out) */
  unsigned int joins;
  unsigned int holes;
} zmap_t;

/* A piece of the file that is left out of what is saved: an entry whose data couldn't
   be put back together. */
#define HOLE UINT64_MAX

static int map_join(zmap_t *m, const uint64_t from, const uint64_t at)
{
  if(from < m->open_from)
    return -1;
  if(from > m->open_from)
  {
    if(m->count == m->room)
    {
      const unsigned int more = m->room ? m->room * 2 : 8;
      rebuild_piece_t *v = realloc(m->v, more * sizeof(*v));
      if(v == NULL)
        return -1;
      m->v = v;
      m->room = more;
    }
    m->v[m->count].offset = m->open_at;
    m->v[m->count].length = from - m->open_from;
    m->count++;
  }
  m->open_from = from;
  m->open_at = at;
  m->joins++;
  return 0;
}

/* Leaves the file out from from on, until the next join. */
static int map_hole(zmap_t *m, const uint64_t from)
{
  if(map_join(m, from, HOLE) < 0)
    return -1;
  m->joins--;
  m->holes++;
  return 0;
}

/* How much is left out before x in the file. */
static uint64_t holes_before(const zmap_t *m, const uint64_t x)
{
  uint64_t from = 0;
  uint64_t left_out = 0;
  unsigned int i;
  for(i = 0; i < m->count && from < x; i++)
  {
    if(m->v[i].offset == HOLE)
      left_out += m->v[i].length;
    from += m->v[i].length;
  }
  return left_out;
}

static int map_copy(zmap_t *to, const zmap_t *from)
{
  if(to->room < from->count)
  {
    rebuild_piece_t *v = realloc(to->v, (from->room ? from->room : 1) * sizeof(*v));
    if(v == NULL)
      return -1;
    to->v = v;
    to->room = from->room ? from->room : 1;
  }
  if(from->count > 0)
    memcpy(to->v, from->v, from->count * sizeof(*to->v));
  to->count = from->count;
  to->open_from = from->open_from;
  to->open_at = from->open_at;
  to->joins = from->joins;
  to->holes = from->holes;
  return 0;
}

/* Where x (in the file) is on the disk, and how many bytes on from it lie together. */
static uint64_t map_disk(const zmap_t *m, const uint64_t x, uint64_t *together)
{
  uint64_t from = 0;
  unsigned int i;
  if(x >= m->open_from)
  {
    *together = m->open_at == HOLE ? 0 : UINT64_MAX;
    return m->open_at == HOLE ? 0 : m->open_at + (x - m->open_from);
  }
  for(i = 0; i < m->count; i++)
  {
    if(x < from + m->v[i].length)
    {
      if(m->v[i].offset == HOLE)
        break;
      *together = from + m->v[i].length - x;
      return m->v[i].offset + (x - from);
    }
    from += m->v[i].length;
  }
  *together = 0;
  return 0;
}

typedef struct
{
  zip_ctx_t *zc;
  uint64_t owner;           /* the file's start on the disk */
  zmap_t map;
  unsigned char *win;
  uint64_t win_from;        /* in the file */
  size_t win_len;
  unsigned char *obuf;
  uint64_t spent;           /* unpacking spent on tries */
} zwalk_t;

/* Bytes at x in the file: a pointer to at least 1 and at most n of them, their count in
   *got; 0 when x can't be read (outside the space, or another file's). */
static const unsigned char *walk_get(zwalk_t *w, const uint64_t x, const size_t n, size_t *got)
{
  if(x >= w->win_from && x < w->win_from + w->win_len)
  {
    const size_t have = (size_t)(w->win_from + w->win_len - x);
    *got = have < n ? have : n;
    return w->win + (x - w->win_from);
  }
  /* fill the window from x */
  w->win_from = x;
  w->win_len = 0;
  while(w->win_len < WINDOW)
  {
    uint64_t together;
    const uint64_t at = map_disk(&w->map, x + w->win_len, &together);
    uint64_t take = WINDOW - w->win_len;
    uint64_t room;
    int r;
    if(together == 0)
      break;
    if(take > together)
      take = together;
    room = usable(w->zc, at, w->owner);
    if(take > room)
      take = room;
    if(take == 0)
      break;
    r = read_at(&w->zc->disk, w->win + w->win_len, (unsigned int)take, at);
    if(r <= 0)
      break;
    w->win_len += (size_t)r;
    if((uint64_t)r < take)
      break;
  }
  if(w->win_len == 0)
  {
    *got = 0;
    return NULL;
  }
  *got = w->win_len < n ? w->win_len : n;
  return w->win;
}

/* Exactly n bytes at x into buf: 1, or 0 when they can't all be read. */
static int walk_read(zwalk_t *w, const uint64_t x, unsigned char *buf, const size_t n)
{
  size_t done = 0;
  while(done < n)
  {
    size_t got;
    const unsigned char *p = walk_get(w, x + done, n - done, &got);
    if(p == NULL)
      return 0;
    memcpy(buf + done, p, got);
    done += got;
  }
  return 1;
}

static void walk_changed(zwalk_t *w)
{
  w->win_len = 0;
}

/* ======================================================================================
   XML: most entries of Office, OpenDocument and EPUB files are XML text, and a wrong
   piece unpacks to text that breaks its rules within a hundred bytes or so (measured:
   600 breaks, 8 bytes in at the median, 112 at most), where the packed data itself goes
   wrong only kilobytes later. So a wrong piece is turned down fast, and where the data
   stopped being the file's is known closely. The rules checked are only those every XML
   file keeps: no control characters; after "<" a name, "/", "?" or "!"; inside a tag,
   names, "=", quoted values without "<", and space between them; "&" starts a reference
   ended by ";". Comments, CDATA, processing instructions and declarations are skipped.
   ====================================================================================== */

enum { X_UNDECIDED, X_OFF, X_TEXT, X_ENT, X_LT, X_ENDTAG, X_ENDWS, X_NAME, X_EMPTY, X_INTAG, X_ATTR, X_ATTRSP,
  X_EQ, X_VAL, X_AFTVAL, X_PI, X_PIQ, X_BANG, X_COMMENT, X_CDATA, X_DECL, X_BAD };

typedef struct
{
  uint8_t mode;
  uint8_t back;             /* where a reference returns to */
  uint8_t quote;
  uint8_t n;                /* a count the mode keeps */
  uint8_t depth;            /* [ ] in a declaration */
  uint8_t seen;             /* bytes seen while undecided */
  unsigned char first[4];
  uint64_t checked;         /* bytes the rules were checked on (not in comments, CDATA,
                               processing instructions or declarations, which take
                               anything) */
} zxml_t;

static int name_start(const unsigned int c)
{
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == ':' || c >= 0x80;
}

static int name_char(const unsigned int c)
{
  return name_start(c) || (c >= '0' && c <= '9') || c == '-' || c == '.';
}

static int space(const unsigned int c)
{
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* Feeds n bytes of an entry's output: the offset of the first byte that breaks the
   rules, or n when none does. Whether the entry is XML is decided by its first bytes:
   "<" then "?", "!" or a name, after a UTF-8 byte order mark if any. */
static size_t xml_feed(zxml_t *x, const unsigned char *p, const size_t n)
{
  size_t i;
  for(i = 0; i < n; i++)
  {
    const unsigned int c = p[i];
    if(x->mode == X_OFF)
      return n;
    if(x->mode == X_UNDECIDED)
    {
      x->first[x->seen < 4 ? x->seen : 3] = (unsigned char)c;
      x->seen++;
      if(x->seen == 1 && c == 0xEF)
        continue;
      if(x->first[0] == 0xEF)
      {
        /* EF BB BF, then the document */
        if((x->seen == 2 && c != 0xBB) || (x->seen == 3 && c != 0xBF) || (x->seen == 4 && c != '<'))
          x->mode = X_OFF;
        else if(x->seen == 4)
          x->mode = X_LT;
        continue;
      }
      if(x->seen == 1)
      {
        if(c == '<')
          continue;
        x->mode = X_OFF;
        return n;
      }
      /* the byte after "<" */
      if(c == '?' || c == '!' || name_start(c))
        x->mode = X_LT;
      else
      {
        x->mode = X_OFF;
        return n;
      }
    }
    if(x->mode >= X_TEXT && x->mode <= X_AFTVAL)
      x->checked++;
    if(c < 0x20 && !space(c))
      return i;
    switch(x->mode)
    {
      case X_TEXT:
        if(c == '<')
          x->mode = X_LT;
        else if(c == '&')
        {
          x->back = X_TEXT;
          x->mode = X_ENT;
          x->n = 0;
        }
        break;
      case X_ENT:
        if(c == ';')
        {
          if(x->n == 0)
            return i;
          x->mode = x->back;
        }
        else if(name_char(c) || c == '#')
        {
          if(++x->n > 40)
            return i;
        }
        else
          return i;
        break;
      case X_LT:
        if(c == '/')
        {
          x->mode = X_ENDTAG;
          x->n = 0;
        }
        else if(c == '?')
          x->mode = X_PI;
        else if(c == '!')
        {
          x->mode = X_BANG;
          x->n = 0;
        }
        else if(name_start(c))
          x->mode = X_NAME;
        else
          return i;
        break;
      case X_ENDTAG:
        if(x->n == 0 ? name_start(c) : name_char(c))
          x->n = 1;
        else if(x->n > 0 && space(c))
          x->mode = X_ENDWS;
        else if(x->n > 0 && c == '>')
          x->mode = X_TEXT;
        else
          return i;
        break;
      case X_ENDWS:
        if(c == '>')
          x->mode = X_TEXT;
        else if(!space(c))
          return i;
        break;
      case X_NAME:
        if(space(c))
          x->mode = X_INTAG;
        else if(c == '>')
          x->mode = X_TEXT;
        else if(c == '/')
          x->mode = X_EMPTY;
        else if(!name_char(c))
          return i;
        break;
      case X_EMPTY:
        if(c != '>')
          return i;
        x->mode = X_TEXT;
        break;
      case X_INTAG:
        if(c == '>')
          x->mode = X_TEXT;
        else if(c == '/')
          x->mode = X_EMPTY;
        else if(name_start(c))
          x->mode = X_ATTR;
        else if(!space(c))
          return i;
        break;
      case X_ATTR:
        if(c == '=')
          x->mode = X_EQ;
        else if(space(c))
          x->mode = X_ATTRSP;
        else if(!name_char(c))
          return i;
        break;
      case X_ATTRSP:
        if(c == '=')
          x->mode = X_EQ;
        else if(!space(c))
          return i;
        break;
      case X_EQ:
        if(c == '"' || c == '\'')
        {
          x->quote = (uint8_t)c;
          x->mode = X_VAL;
        }
        else if(!space(c))
          return i;
        break;
      case X_VAL:
        if(c == x->quote)
          x->mode = X_AFTVAL;
        else if(c == '<')
          return i;
        else if(c == '&')
        {
          x->back = X_VAL;
          x->mode = X_ENT;
          x->n = 0;
        }
        break;
      case X_AFTVAL:
        if(space(c))
          x->mode = X_INTAG;
        else if(c == '>')
          x->mode = X_TEXT;
        else if(c == '/')
          x->mode = X_EMPTY;
        else
          return i;
        break;
      case X_PI:
        if(c == '?')
          x->mode = X_PIQ;
        break;
      case X_PIQ:
        if(c == '>')
          x->mode = X_TEXT;
        else if(c != '?')
          x->mode = X_PI;
        break;
      case X_BANG:
        /* "<!--" a comment, "<![CDATA[" CDATA, "<!" and a letter a declaration */
        if(x->n == 0 && c == '-')
          x->n = 1;
        else if(x->n == 1)
        {
          if(c != '-')
            return i;
          x->mode = X_COMMENT;
          x->n = 0;
        }
        else if(x->n == 0 && c == '[')
          x->n = 10;
        else if(x->n >= 10)
        {
          static const char cdata[] = "CDATA[";
          if(c != (unsigned char)cdata[x->n - 10])
            return i;
          if(++x->n == 16)
          {
            x->mode = X_CDATA;
            x->n = 0;
          }
        }
        else if(x->n == 0 && ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')))
        {
          x->mode = X_DECL;
          x->depth = 0;
        }
        else
          return i;
        break;
      case X_COMMENT:
        if(c == '-')
        {
          if(x->n < 2)
            x->n++;
        }
        else if(c == '>' && x->n >= 2)
          x->mode = X_TEXT;
        else
          x->n = 0;
        break;
      case X_CDATA:
        if(c == ']')
        {
          if(x->n < 2)
            x->n++;
        }
        else if(c == '>' && x->n >= 2)
          x->mode = X_TEXT;
        else
          x->n = 0;
        break;
      case X_DECL:
        if(c == '[')
          x->depth++;
        else if(c == ']' && x->depth > 0)
          x->depth--;
        else if(c == '>' && x->depth == 0)
          x->mode = X_TEXT;
        break;
      default:
        return i;
    }
  }
  return n;
}

/* What a gzip file unpacks to, when it isn't XML: plain text (logs, SQL dumps, CSV), or a
   tar archive (.tar.gz), whose headers carry a checksum and whose members are padded with
   zeros to 512 bytes. Either turns a wrong piece down within a few bytes, as XML does. */
/* What a gzip file unpacks to, for its name: a tar archive (its first header right), XML
   or something else. Only XML is checked as it unpacks (see gz_join): random bytes
   unpacked by codes made for text read as text, so plain text can't turn a wrong piece
   down until the Deflate block ends, 2 to 30 KiB on. */
enum { GZ_UNDECIDED, GZ_OTHER, GZ_TAR, GZ_XML };
#define TAR_BLOCK 512u

typedef struct
{
  uint8_t kind;
  uint16_t have;            /* the first bytes, while undecided */
  unsigned char buf[TAR_BLOCK];
} zgz_t;

/* An octal field of a tar header: digits, after spaces, ended by a space or NUL. */
static int tar_octal(const unsigned char *p, const unsigned int n, uint64_t *v)
{
  unsigned int i = 0;
  unsigned int digits = 0;
  *v = 0;
  while(i < n && p[i] == ' ')
    i++;
  for(; i < n && p[i] >= '0' && p[i] <= '7'; i++, digits++)
    *v = *v << 3 | (uint64_t)(p[i] - '0');
  if(digits == 0)
    return 0;
  for(; i < n; i++)
    if(p[i] != ' ' && p[i] != 0)
      return 0;
  return 1;
}

/* A tar header block ("ustar" at 257, POSIX's or GNU's) whose checksum is right. */
static int tar_header(const unsigned char *h)
{
  uint64_t want;
  unsigned int sum = 0;
  int ssum = 0;
  unsigned int i;
  if(memcmp(h + 257, "ustar", 5) != 0)
    return 0;
  for(i = 0; i < TAR_BLOCK; i++)
  {
    const unsigned int c = i >= 148 && i < 156 ? ' ' : h[i];
    sum += c;
    ssum += (signed char)c;
  }
  return tar_octal(h + 148, 8, &want) && (want == sum || (int64_t)want == ssum);
}

/* The first bytes a gzip file unpacks to: a tar archive or not. */
static void gz_feed(zgz_t *g, const unsigned char *p, const size_t n)
{
  const size_t k = n < (size_t)(TAR_BLOCK - g->have) ? n : TAR_BLOCK - g->have;
  memcpy(g->buf + g->have, p, k);
  g->have = (uint16_t)(g->have + k);
  if(g->have == TAR_BLOCK)
    g->kind = tar_header(g->buf) ? GZ_TAR : GZ_OTHER;
}

/* ======================================================================================
   Checking an entry: its local header, then its data unpacked to its size and CRC-32.
   ====================================================================================== */

typedef struct
{
  uint64_t at;              /* where in the file this state is */
  z_stream z;
  int live;                 /* z holds inflate's state */
  int ended;                /* the packed data has ended (at its end) */
  uint32_t crc;
  uint64_t out;
  zxml_t xml;
  zgz_t gz;                 /* gzip: whether it unpacks to a tar archive */
  uint64_t xml_bad;         /* where in the file what it unpacks to first broke the rules, or 0 */
} zstate_t;

typedef struct
{
  uint64_t start;           /* the local header, in the file */
  uint64_t data;            /* the data */
  zrec_t h;                 /* the local header as read */
  const zrec_t *cd;         /* the entry's central record, when the table of contents is known */
  int known;                /* its packed size, size and CRC-32 are known before its data ends */
  uint64_t csize;
  uint64_t usize;
  uint32_t crc;
  int desc;                 /* a data descriptor follows its data */
  int big;                  /* with 8-byte sizes */
  uint64_t end;             /* where it ends, once checked */
  uint64_t fail;            /* where it went wrong */
  int unsupported;
  int strict;               /* a try: stop where its XML breaks the rules */
  unsigned int index;       /* its record in the table of contents */
  int gzip;                 /* a gzip file's member: a gzip header, its data, then its CRC-32 and size */
  int checked;              /* where it went wrong, what it unpacks to was being checked */
  uint8_t kind;             /* gzip: what it unpacked to (GZ_) */
  uint32_t mtime;           /* gzip: when its header says it was made */
  int tar_name;             /* gzip: its header names a .tar */
} zentry_t;

enum { STEP_MORE, STEP_END, STEP_BAD, STEP_NOMEM };

static void state_free(zstate_t *s)
{
  if(s->live)
    inflateEnd(&s->z);
  s->live = 0;
}

static int state_copy(zstate_t *to, zstate_t *from)
{
  *to = *from;
  to->live = 0;
  memset(&to->z, 0, sizeof(to->z));
  if(from->live)
  {
    if(inflateCopy(&to->z, &from->z) != Z_OK)
      return -1;
    to->live = 1;
  }
  return 0;
}

static int state_start(zstate_t *s, const zentry_t *e)
{
  memset(s, 0, sizeof(*s));
  s->at = e->data;
  if(e->h.method == DEFLATED)
  {
    if(inflateInit2(&s->z, -MAX_WBITS) != Z_OK)
      return -1;
    s->live = 1;
  }
  return 0;
}

/* A gzip header: ID1 ID2, Deflate, flags with none of the unused ones set, the time,
   the packing level used, and the system it was made on. */
static int gz_magic(const unsigned char *q, const size_t avail)
{
  return avail >= 10 && q[0] == 0x1F && q[1] == 0x8B && q[2] == 8 && (q[3] & 0xE0) == 0
    && (q[8] == 0 || q[8] == 2 || q[8] == 4) && (q[9] <= 13 || q[9] == 255);
}

/* The rest of a gzip header's optional field at *x: n bytes (or up to and with a NUL when
   n is 0, at most 64 KiB), added to *crc; the name's last bytes in tail. 0 when it can't
   be read. */
static int gz_field(zwalk_t *w, uint64_t *x, size_t n, uint32_t *crc, char *tail, const size_t tail_size)
{
  const int to_nul = n == 0;
  size_t done = 0;
  if(to_nul)
    n = 1u << 16;
  while(done < n)
  {
    size_t got;
    const unsigned char *p = walk_get(w, *x, n - done, &got);
    size_t k = got;
    if(p == NULL)
      return 0;
    if(to_nul)
    {
      const unsigned char *z = memchr(p, 0, got);
      if(z != NULL)
        k = (size_t)(z - p) + 1;
      if(tail != NULL)
      {
        size_t i;
        /* its last tail_size - 1 bytes */
        for(i = 0; i < k && p[i] != 0; i++)
        {
          size_t t = strlen(tail);
          if(t + 1 == tail_size)
          {
            memmove(tail, tail + 1, t);
            t--;
          }
          tail[t] = (char)p[i];
          tail[t + 1] = 0;
        }
      }
    }
    *crc = (uint32_t)crc32(*crc, p, (uInt)k);
    *x += k;
    done += k;
    if(to_nul && p[k - 1] == 0)
      return 1;
  }
  return !to_nul;
}

/* The gzip header of a member at e->start. 1, 0 when it isn't one. */
static int gz_head(zwalk_t *w, zentry_t *e)
{
  unsigned char b[10];
  uint64_t x = e->start + 10;
  uint32_t crc;
  char name[8];
  e->fail = e->start;
  e->unsupported = 0;
  if(!walk_read(w, e->start, b, 10) || !gz_magic(b, 10))
    return 0;
  crc = (uint32_t)crc32(0, b, 10);
  memset(name, 0, sizeof(name));
  if(b[3] & 4)
  {
    unsigned char l[2];
    if(!walk_read(w, x, l, 2))
      return 0;
    crc = (uint32_t)crc32(crc, l, 2);
    x += 2;
    if(le16(l) > 0 && !gz_field(w, &x, le16(l), &crc, NULL, 0))
      return 0;
  }
  if((b[3] & 8) && !gz_field(w, &x, 0, &crc, name, sizeof(name)))
    return 0;
  if((b[3] & 16) && !gz_field(w, &x, 0, &crc, NULL, 0))
    return 0;
  if(b[3] & 2)
  {
    unsigned char h[2];
    if(!walk_read(w, x, h, 2) || le16(h) != (crc & 0xFFFF))
      return 0;
    x += 2;
  }
  memset(&e->h, 0, sizeof(e->h));
  e->h.method = DEFLATED;
  e->mtime = le32(b + 4);
  e->tar_name = strlen(name) >= 4 && strcasecmp(name + strlen(name) - 4, ".tar") == 0;
  e->data = x;
  e->desc = 1;
  e->known = 0;
  e->big = 0;
  e->fail = x;
  return 1;
}

/* The local header at e->start, read and checked against what is known of the entry. 1,
   0 when it isn't right (e->fail set), -1 when it is one this can't check. */
static int entry_head(zwalk_t *w, zentry_t *e)
{
  unsigned char buf[HEAD_MAX];
  size_t len;
  size_t have = 0;
  if(e->gzip)
    return gz_head(w, e);
  while(have < sizeof(buf))
  {
    size_t got;
    const unsigned char *p = walk_get(w, e->start + have, sizeof(buf) - have, &got);
    if(p == NULL)
      break;
    memcpy(buf + have, p, got);
    have += got;
  }
  len = parse_lfh(buf, have, &e->h);
  e->fail = e->start + (have < LFH_SIZE ? have : LFH_SIZE);
  e->unsupported = 0;
  if(len == 0)
  {
    if(have >= LFH_SIZE && le32(buf) == SIG_LFH)
      e->fail = e->start + LFH_SIZE + le16(buf + 26) + le16(buf + 28);
    return 0;
  }
  e->fail = e->start + len;
  if(e->cd != NULL)
  {
    const zrec_t *c = e->cd;
    if(c->name_hash != e->h.name_hash || c->method != e->h.method || c->when != e->h.when
        || ((e->h.flags ^ c->flags) & ~(FLAG_DESCRIPTOR | 0x0006u)) != 0
        || (!(e->h.flags & FLAG_DESCRIPTOR) && (c->crc != e->h.crc || c->csize != e->h.csize || c->usize != e->h.usize)))
      return 0;
  }
  if((e->h.flags & (FLAG_ENCRYPTED | FLAG_CD_ENCRYPTED)) != 0 || (e->h.method != STORED && e->h.method != DEFLATED))
  {
    e->unsupported = 1;
    return -1;
  }
  e->data = e->start + len;
  e->desc = (e->h.flags & FLAG_DESCRIPTOR) != 0;
  e->big = e->h.zip64;
  if(e->cd != NULL)
  {
    e->known = 1;
    e->csize = e->cd->csize;
    e->usize = e->cd->usize;
    e->crc = e->cd->crc;
    if(e->cd->zip64)
      e->big = 1;
  }
  else if(!e->desc)
  {
    e->known = 1;
    e->csize = e->h.csize;
    e->usize = e->h.usize;
    e->crc = e->h.crc;
  }
  else
    e->known = 0;
  if(e->h.method == STORED && !e->known)
  {
    /* stored, with its size only after it: can't be followed */
    e->unsupported = 1;
    return -1;
  }
  return 1;
}

/* What a gzip file unpacked to, as far as s. */
static uint8_t gz_kind(const zstate_t *s)
{
  return s->gz.kind == GZ_TAR ? GZ_TAR : s->xml.mode > X_OFF ? GZ_XML : GZ_OTHER;
}

/* The data has ended at x: its size, CRC-32 and data descriptor checked. */
static int data_ended(zwalk_t *w, zentry_t *e, const zstate_t *s, const uint64_t x)
{
  const uint64_t csize = x - e->data;
  e->fail = x;
  if(e->gzip)
  {
    unsigned char t[8];
    if(!walk_read(w, x, t, 8) || le32(t) != s->crc || le32(t + 4) != (uint32_t)s->out)
      return STEP_BAD;
    e->end = x + 8;
    e->csize = csize;
    e->usize = s->out;
    e->crc = s->crc;
    e->kind = gz_kind(s);
    return STEP_END;
  }
  if(e->known && (csize != e->csize || s->out != e->usize || s->crc != e->crc))
    return STEP_BAD;
  if(!e->desc)
  {
    e->end = x;
    e->csize = csize;
    e->usize = s->out;
    e->crc = s->crc;
    return STEP_END;
  }
  {
    unsigned char d[24];
    unsigned int at = 0;
    const unsigned int sizes = e->big ? 16 : 8;
    uint64_t dc;
    uint64_t du;
    if(!walk_read(w, x, d, 4 + 4 + sizes))
    {
      /* without its signature it is 4 bytes shorter */
      if(!walk_read(w, x, d, 4 + sizes))
        return STEP_BAD;
    }
    else if(le32(d) == SIG_DD && le32(d + 4) == s->crc)
      at = 4;
    if(le32(d + at) != s->crc)
      return STEP_BAD;
    dc = e->big ? le64(d + at + 4) : le32(d + at + 4);
    du = e->big ? le64(d + at + 12) : le32(d + at + 8);
    if(dc != csize || du != s->out)
      return STEP_BAD;
    e->end = x + at + 4 + sizes;
    e->csize = csize;
    e->usize = s->out;
    e->crc = s->crc;
    return STEP_END;
  }
}

/* Whether what the entry unpacks to is checked at s (it is XML), so that a wrong piece
   shows within a few bytes. */
static int content_checked(const zstate_t *s)
{
  return s->xml.mode > X_OFF;
}

/* Whether what it unpacks to is looked at: XML, or may be once its first bytes decide,
   and a gzip file's first bytes. */
static int content_checking(const zentry_t *e, const zstate_t *s)
{
  return s->xml.mode != X_OFF || (e->gzip && s->gz.kind == GZ_UNDECIDED);
}

/* Feeds what the entry unpacked to its checks: the offset of the first byte that breaks
   the XML's rules, or n. */
static size_t content_feed(const zentry_t *e, zstate_t *s, const unsigned char *p, const size_t n)
{
  if(e->gzip && s->gz.kind == GZ_UNDECIDED)
    gz_feed(&s->gz, p, n);
  return xml_feed(&s->xml, p, n);
}


/* Unpacks the entry's data from s on, up to to in the file (or its end). */
static int step(zwalk_t *w, zentry_t *e, zstate_t *s, const uint64_t to)
{
  while(s->at < to)
  {
    uint64_t limit = to;
    size_t got;
    const unsigned char *p;
    if(e->known && limit > e->data + e->csize)
      limit = e->data + e->csize;
    if(s->at >= limit)
    {
      /* at the end of its packed size */
      if(e->h.method == STORED)
        return data_ended(w, e, s, s->at);
      e->fail = s->at;
      return STEP_BAD;
    }
    p = walk_get(w, s->at, (size_t)(limit - s->at < OUT_SIZE ? limit - s->at : OUT_SIZE), &got);
    if(p == NULL)
    {
      e->fail = s->at;
      return STEP_BAD;
    }
    if(e->h.method == STORED)
    {
      const size_t ok = s->xml_bad == 0 ? xml_feed(&s->xml, p, got) : got;
      if(ok < got)
      {
        s->xml_bad = s->at + ok;
        if(e->strict)
        {
          e->fail = s->xml_bad;
          return STEP_BAD;
        }
      }
      s->crc = (uint32_t)crc32(s->crc, p, (uInt)got);
      s->out += got;
      s->at += got;
      if(e->known && s->at == e->data + e->csize)
        return data_ended(w, e, s, s->at);
      continue;
    }
    s->z.next_in = (Bytef *)p;
    s->z.avail_in = (uInt)got;
    for(;;)
    {
      int r;
      size_t made;
      s->z.next_out = w->obuf;
      s->z.avail_out = content_checking(e, s) && s->xml_bad == 0 ? OUT_STEP : OUT_SIZE;
      {
        const uInt room = s->z.avail_out;
        r = inflate(&s->z, Z_NO_FLUSH);
        made = room - s->z.avail_out;
      }
      if(made > 0)
      {
        if(s->xml_bad == 0 && content_feed(e, s, w->obuf, made) < made)
        {
          s->xml_bad = s->at + (got - s->z.avail_in);
          if(e->strict)
          {
            e->fail = s->xml_bad;
            return STEP_BAD;
          }
        }
        s->crc = (uint32_t)crc32(s->crc, w->obuf, (uInt)made);
        s->out += made;
      }
      if(r == Z_STREAM_END)
      {
        const uint64_t x = s->at + (got - s->z.avail_in);
        s->at = x;
        s->ended = 1;
        return data_ended(w, e, s, x);
      }
      if(r == Z_MEM_ERROR)
        return STEP_NOMEM;
      if(r == Z_BUF_ERROR && s->z.avail_in == 0)
        break;
      if(r != Z_OK || (e->known && s->out > e->usize))
      {
        e->fail = s->at + (got - s->z.avail_in);
        return STEP_BAD;
      }
      if(s->z.avail_out != 0 && s->z.avail_in == 0)
        break;
    }
    s->at += got;
  }
  return STEP_MORE;
}

/* Where an entry that didn't check out went wrong: where its XML first broke the rules,
   when that was before. */
static void went_wrong(zentry_t *e, const zstate_t *s)
{
  if(s->xml_bad > 0 && s->xml_bad < e->fail)
    e->fail = s->xml_bad;
  e->checked = content_checked(s);
  e->kind = gz_kind(s);
}

/* Kept states of an entry's unpacking, at blocks in the file. */
typedef struct
{
  zstate_t v[CHECKS_MAX];
  unsigned int count;
  unsigned int every;       /* blocks apart */
} zchecks_t;

static void checks_free(zchecks_t *c)
{
  unsigned int i;
  for(i = 0; i < c->count; i++)
    state_free(&c->v[i]);
  c->count = 0;
}

static int checks_add(zchecks_t *c, zstate_t *s)
{
  if(c->count == CHECKS_MAX)
  {
    unsigned int i;
    unsigned int k = 0;
    for(i = 0; i < c->count; i++)
      if(i % 2 == 0)
        c->v[k++] = c->v[i];
      else
        state_free(&c->v[i]);
    c->count = k;
    c->every *= 2;
  }
  if(state_copy(&c->v[c->count], s) < 0)
    return -1;
  c->count++;
  return 0;
}

/* The next block boundary in the file after x. */
static uint64_t next_boundary(const zwalk_t *w, const uint64_t x)
{
  return (x / w->zc->block + 1) * w->zc->block;
}

/* Unpacks the entry from s to its end, keeping states at blocks in checks (if given). */
static int run(zwalk_t *w, zentry_t *e, zstate_t *s, zchecks_t *checks)
{
  for(;;)
  {
    const uint64_t b = next_boundary(w, s->at);
    const int r = step(w, e, s, b);
    if(r != STEP_MORE)
      return r;
    if(checks != NULL && (b / w->zc->block) % checks->every == 0 && checks_add(checks, s) < 0)
      return STEP_NOMEM;
  }
}

/* Checks the entry at e->start from its local header to its end. */
static int check_entry(zwalk_t *w, zentry_t *e, zchecks_t *checks)
{
  zstate_t s;
  int r = entry_head(w, e);
  if(r <= 0)
    return STEP_BAD;
  if(state_start(&s, e) < 0)
    return STEP_NOMEM;
  if(checks != NULL && checks_add(checks, &s) < 0)
  {
    state_free(&s);
    return STEP_NOMEM;
  }
  r = run(w, e, &s, checks);
  if(r == STEP_BAD)
    went_wrong(e, &s);
  state_free(&s);
  return r;
}

/* ======================================================================================
   A break: which piece carries on.
   ====================================================================================== */

typedef struct
{
  uint64_t x;               /* in the file */
  uint64_t at;              /* on the disk */
  uint64_t room;            /* usable bytes before at */
} zanchor_t;

typedef struct
{
  zanchor_t v[ANCHORS_MAX];
  unsigned int count;
} zanchors_t;

static void add_anchor(zwalk_t *w, zanchors_t *a, const uint64_t x, const uint64_t at)
{
  unsigned int i;
  if(a->count == ANCHORS_MAX || res_of(w->zc, at) != x % w->zc->block)
    return;
  for(i = 0; i < a->count; i++)
    if(a->v[i].x == x && a->v[i].at == at)
      return;
  /* not where the file already is */
  {
    uint64_t together;
    if(map_disk(&w->map, x, &together) == at)
      return;
  }
  a->v[a->count].x = x;
  a->v[a->count].at = at;
  a->v[a->count].room = usable_before(w->zc, at, w->owner);
  a->count++;
}

/* Local headers (or central records with which) at x's place in a block. */
static void anchors_from(zwalk_t *w, zanchors_t *a, const zrecs_t *rs, const uint64_t x, const zrec_t *which,
    const int central_first)
{
  size_t lo;
  size_t hi;
  size_t k;
  at_res(w->zc, rs, (uint32_t)(x % w->zc->block), &lo, &hi);
  for(k = lo; k < hi; k++)
  {
    const zrec_t *r = &rs->v[rs->by_res[k]];
    if(which != NULL && (r->name_hash != which->name_hash || r->when != which->when || r->method != which->method))
      continue;
    if(central_first && r->local != 0)
      continue;
    if(is_claimed(w->zc, r->at) && usable(w->zc, r->at, w->owner) == 0)
      continue;
    add_anchor(w, a, x, r->at);
  }
}

/* Data descriptors that could end the entry's data: each gives the packed size, and so
   where in the file it lies. */
static void anchors_from_descriptors(zwalk_t *w, zanchors_t *a, const zentry_t *e)
{
  const zip_ctx_t *zc = w->zc;
  size_t i;
  for(i = 0; i < zc->desc_count; i++)
  {
    const zdesc_t *d = &zc->descs[i];
    const uint64_t csize = e->big ? ((uint64_t)d->w[1] << 32 | d->w[0]) : d->w[0];
    if(e->known && (csize != e->csize || d->crc != e->crc))
      continue;
    add_anchor(w, a, e->data + csize, d->at);
  }
}

/* The state of the entry's unpacking at b in the file, from the nearest kept one before
   it, along the file as it is now. */
static int state_at(zwalk_t *w, zentry_t *e, zchecks_t *checks, const uint64_t b, zstate_t *s)
{
  int k;
  int r;
  for(k = (int)checks->count - 1; k >= 0; k--)
    if(checks->v[k].at <= b)
      break;
  if(k < 0 || state_copy(s, &checks->v[k]) < 0)
    return -1;
  r = step(w, e, s, b);
  if(r != STEP_MORE || s->at != b)
  {
    state_free(s);
    return r == STEP_NOMEM ? -1 : 0;
  }
  return 1;
}

/* Tries the piece at at for the file from b on: 1 when the entry then checks out (the
   join is kept), 0 when not, -1 out of memory. */
static int try_join(zwalk_t *w, zentry_t *e, const zstate_t *at_b, const uint64_t b, const uint64_t at)
{
  zmap_t keep;
  zentry_t t = *e;
  int r;
  t.strict = 1;
  memset(&keep, 0, sizeof(keep));
  if(map_copy(&keep, &w->map) < 0 || map_join(&w->map, b, at) < 0)
  {
    free(keep.v);
    return -1;
  }
  walk_changed(w);
  if(at_b == NULL)
    r = check_entry(w, &t, NULL);
  else
  {
    zstate_t s;
    if(state_copy(&s, (zstate_t *)at_b) < 0)
      r = STEP_NOMEM;
    else
    {
      r = run(w, &t, &s, NULL);
      w->spent += s.at > b ? s.at - b : 0;
      state_free(&s);
    }
  }
  if(r == STEP_END)
  {
    free(keep.v);
    t.strict = 0;
    *e = t;
    DBG("zip: joined %llu -> disk %llu\n", (unsigned long long)b, (unsigned long long)at);
    return 1;
  }
  map_copy(&w->map, &keep);
  free(keep.v);
  walk_changed(w);
  return r == STEP_NOMEM ? -1 : 0;
}

static int middle(zwalk_t *w, zentry_t *e, zstate_t *at_b, uint64_t b, const zanchors_t *a, unsigned int depth);

/* In a stored block of packed data (what deflate does with data it can't make smaller,
   like photos and random bytes): the bytes left of it, after which the next block's
   header is. 0 when not. */
static uint64_t stored_left(zstate_t *s)
{
  long m;
  if(!s->live)
    return 0;
  m = inflateMark(&s->z);
  if(m >= 0 || (m >> 16) != -1)
    return 0;
  return (uint64_t)(m & 0xFFFF);
}

/* After e failed at e->fail: the break lies at a block in the file at or before it, and
   the piece after it at one of the anchors. A join counts only where something before
   the break vouches for what is after it: the table of contents, the entry's CRC-32 and
   sizes in its local header, or the entry's own data on both sides. 1 joined, 0 not,
   -1 out of memory. */
static int find_join(zwalk_t *w, zentry_t *e, zchecks_t *checks, const zanchors_t *a, const int cd_known)
{
  const unsigned int block = w->zc->block;
  const uint64_t hi = e->fail / block * block;
  uint64_t lo = (e->start + block - 1) / block * block;
  uint64_t b;
  if(lo == 0)
    lo = block;
  for(b = hi; b >= lo && b > 0 && a->count > 0; b -= block)
  {
    zstate_t s;
    const zstate_t *from = NULL;
    unsigned int i;
    int have = 0;
    /* what vouches for the piece after b */
    if(!cd_known && !(b > e->data && e->data > 0) && !(e->known && !e->desc && b >= e->start + 26))
      continue;
    if(w->spent > TRY_BUDGET || w->zc->budget < w->spent)
      return 0;
    if(e->data > 0 && b > e->data)
    {
      const int r = state_at(w, e, checks, b, &s);
      if(r < 0)
        return -1;
      if(r == 0)
        continue;
      from = &s;
      have = 1;
    }
    for(i = 0; i < a->count; i++)
    {
      const zanchor_t *an = &a->v[i];
      int r;
      if(an->x < b || an->x - b > an->room)
        continue;
      r = try_join(w, e, from, b, an->at - (an->x - b));
      if(r != 0)
      {
        if(have)
          state_free(&s);
        return r;
      }
    }
    if(have)
      state_free(&s);
  }
  /* no anchor carries it on by itself: pieces nearby, then the anchors */
  for(b = hi; b >= lo && b > 0 && hi - b < MIDDLE_FROM * block; b -= block)
  {
    zstate_t s;
    int r;
    if(!(e->data > 0 && b > e->data))
      break;
    if(w->spent > TRY_BUDGET || w->zc->budget < w->spent)
      return 0;
    r = state_at(w, e, checks, b, &s);
    if(r < 0)
      return -1;
    if(r == 0)
      continue;
    /* only XML (or for gzip, text and tar), and stored blocks' headers, turn a wrong
       piece down fast enough to try many */
    r = content_checked(&s) || stored_left(&s) > 0 ? middle(w, e, &s, b, a, MIDDLE_DEPTH) : 0;
    state_free(&s);
    if(r != 0)
      return r;
  }
  return 0;
}

/* States at each block along a try. */
typedef struct
{
  zstate_t v[ALONG_MAX];
  unsigned int count;
} zalong_t;

static void along_free(zalong_t *a)
{
  unsigned int i;
  for(i = 0; i < a->count; i++)
    state_free(&a->v[i]);
  a->count = 0;
}

/* Whether at on the disk is already one of the file's pieces. */
static int in_map(const zwalk_t *w, const uint64_t at, const uint64_t upto)
{
  unsigned int i;
  for(i = 0; i < w->map.count; i++)
    if(w->map.v[i].offset != HOLE && at >= w->map.v[i].offset && at < w->map.v[i].offset + w->map.v[i].length)
      return 1;
  return at >= w->map.open_at && at < w->map.open_at + (upto - w->map.open_from);
}

/* Unpacks from s (at b, the file joined to a new piece there) to the entry's end,
   keeping the state at each block; then, if it went wrong, the piece after each block
   before that is looked for: at the anchors, and (deeper) nearby. */
static int along(zwalk_t *w, zentry_t *e, zstate_t *s, const uint64_t b, const zanchors_t *a, const unsigned int depth)
{
  const unsigned int block = w->zc->block;
  zalong_t *al = malloc(sizeof(zalong_t));
  zentry_t t = *e;
  int r;
  t.strict = 1;
  int result = 0;
  uint64_t b2;
  if(al == NULL)
    return -1;
  al->count = 0;
  for(;;)
  {
    const uint64_t next = next_boundary(w, s->at);
    const uint64_t before = s->at;
    r = step(w, &t, s, next);
    w->spent += s->at - before;
    if(r != STEP_MORE)
      break;
    if(al->count == ALONG_MAX || state_copy(&al->v[al->count], s) < 0)
    {
      r = al->count == ALONG_MAX ? STEP_BAD : STEP_NOMEM;
      t.fail = s->at;
      break;
    }
    al->count++;
  }
  if(r == STEP_NOMEM)
    result = -1;
  else if(r == STEP_END)
  {
    t.strict = 0;
    *e = t;
    result = 1;
  }
  else
  {
    /* the piece ends at a block after b and no later than where it went wrong */
    for(b2 = t.fail / block * block; result == 0 && b2 > b; b2 -= block)
    {
      const unsigned int k = (unsigned int)((b2 - b) / block) - 1;
      unsigned int i;
      if(k >= al->count)
        continue;
      for(i = 0; i < a->count && result == 0; i++)
      {
        const zanchor_t *an = &a->v[i];
        if(an->x < b2 || an->x - b2 > an->room)
          continue;
        result = try_join(w, e, &al->v[k], b2, an->at - (an->x - b2));
      }
      if(result == 0 && depth > 1 && t.fail / block * block - b2 < DEEPER_FROM * block)
        result = middle(w, e, &al->v[k], b2, a, depth - 1);
      if(w->spent > TRY_BUDGET || w->zc->budget < w->spent)
        break;
    }
  }
  along_free(al);
  free(al);
  return result;
}

/* The entry broke off at b (its state there at_b) and no anchor carries it on: the
   blocks nearby are tried as the next piece, the nearest first. Only for packed data,
   which goes wrong soon after a wrong piece; the entry's CRC-32 proves the pieces kept.
   1 joined to the end of the entry, 0 not, -1 out of memory. */
static int middle(zwalk_t *w, zentry_t *e, zstate_t *at_b, const uint64_t b, const zanchors_t *a, const unsigned int depth)
{
  const unsigned int block = w->zc->block;
  uint64_t together;
  const uint64_t near = map_disk(&w->map, b - 1, &together) + 1;
  /* without XML to check, the next stored block's header must be where it belongs */
  const uint64_t stored = content_checked(at_b) ? 0 : stored_left(at_b);
  unsigned int k;
  if(e->h.method != DEFLATED || (!content_checked(at_b) && stored == 0))
    return 0;
  for(k = 1; k <= NEAR_BLOCKS; k++)
  {
    int side;
    for(side = 0; side < 2; side++)
    {
      const uint64_t step_by = (uint64_t)k * block;
      uint64_t m;
      zmap_t keep;
      zstate_t s;
      int r;
      if(side == 0)
        m = near + step_by - block;
      else if(near >= step_by + 0)
        m = near - step_by;
      else
        continue;
      if(w->spent > TRY_BUDGET || w->zc->budget < w->spent)
        return 0;
      if(res_of(w->zc, m) != 0 || m == near || usable(w->zc, m, w->owner) < block || in_map(w, m, b))
        continue;
      if(stored > 0)
      {
        unsigned char h[5];
        if(usable(w->zc, m, w->owner) < stored + 5 || read_at(&w->zc->disk, h, 5, m + stored) != 5
            || (h[0] & 6) != 0 || (h[1] | h[2] << 8) != ((h[3] | h[4] << 8) ^ 0xFFFF))
          continue;
      }
      memset(&keep, 0, sizeof(keep));
      if(map_copy(&keep, &w->map) < 0 || map_join(&w->map, b, m) < 0 || state_copy(&s, at_b) < 0)
      {
        free(keep.v);
        return -1;
      }
      walk_changed(w);
      r = along(w, e, &s, b, a, depth);
      state_free(&s);
      if(r != 0)
      {
        free(keep.v);
        if(r > 0)
          DBG("zip: joined %llu -> disk %llu (nearby)\n", (unsigned long long)b, (unsigned long long)m);
        return r;
      }
      map_copy(&w->map, &keep);
      free(keep.v);
      walk_changed(w);
    }
  }
  return 0;
}

/* ======================================================================================
   The table of contents.
   ====================================================================================== */

typedef struct
{
  zrec_t *rec;              /* each entry's central record, in order */
  unsigned char *raw;       /* the records' bytes */
  size_t *raw_at;
  unsigned int count;
  uint64_t offset;          /* in the file */
  uint64_t size;
  uint64_t end;             /* the file's end, in the file */
  rebuild_piece_t pieces[2]; /* where the table of contents, and what follows it, lies */
  unsigned int piece_count;
  int broken;               /* in two pieces */
} zcd_t;

static void cd_free(zcd_t *cd)
{
  free(cd->rec);
  free(cd->raw);
  free(cd->raw_at);
  memset(cd, 0, sizeof(*cd));
}

/* Parses the records in raw: 1 when they are exactly count records filling size. */
static int cd_parse(zcd_t *cd, const uint64_t count)
{
  size_t at = 0;
  unsigned int i;
  if(count > cd->size / CDH_SIZE)
    return 0;
  cd->rec = malloc((size_t)count * sizeof(zrec_t));
  cd->raw_at = malloc((size_t)count * sizeof(size_t));
  if(cd->rec == NULL || cd->raw_at == NULL)
    return -1;
  for(i = 0; i < count; i++)
  {
    const size_t len = parse_cdh(cd->raw + at, (size_t)(cd->size - at), &cd->rec[i]);
    if(len == 0 || at + len > cd->size)
      return 0;
    cd->rec[i].at = 0;
    cd->raw_at[i] = at;
    at += len;
    /* entries come in the order they lie, before the table of contents */
    if(cd->rec[i].local >= cd->offset || (i > 0 && cd->rec[i].local <= cd->rec[i - 1].local))
      return 0;
  }
  cd->count = (unsigned int)count;
  return at == cd->size;
}

/* Reads the table of contents of end record e from the disk, from the piece at first
   (the part before b in the file) and the piece that ends with e (from b on); with b at
   the table's end, in one piece. 1 when it reads right, 0 when not, -1 out of memory. */
static int cd_read(zip_ctx_t *zc, const zend_t *e, const uint64_t first, const uint64_t b, zcd_t *cd)
{
  const uint64_t tail_at = e->at - (e->logical - b);   /* where b is on the disk */
  const uint64_t head_len = b - e->cd_offset;
  int r;
  memset(cd, 0, sizeof(*cd));
  cd->offset = e->cd_offset;
  cd->size = e->cd_size;
  cd->end = e->logical + EOCD_SIZE + e->comment_len;
  cd->raw = malloc((size_t)e->cd_size);
  if(cd->raw == NULL)
    return -1;
  if(head_len > e->cd_size)
    return 0;
  if(head_len > 0 && read_at(&zc->disk, cd->raw, (unsigned int)head_len, first) != (int)head_len)
    return 0;
  if(e->cd_size > head_len
      && read_at(&zc->disk, cd->raw + head_len, (unsigned int)(e->cd_size - head_len), tail_at) != (int)(e->cd_size - head_len))
    return 0;
  r = cd_parse(cd, e->entries);
  if(r <= 0)
    return r;
  cd->piece_count = 0;
  if(head_len > 0)
  {
    cd->pieces[cd->piece_count].offset = first;
    cd->pieces[cd->piece_count].length = head_len;
    cd->piece_count++;
  }
  cd->pieces[cd->piece_count].offset = tail_at;
  cd->pieces[cd->piece_count].length = cd->end - b;
  cd->piece_count++;
  cd->broken = head_len > 0 && b < e->logical;
  return 1;
}

/* Whether the table's first record is the entry whose local header is first. */
static int first_matches(const zrec_t *c, const zrec_t *first)
{
  return c->local == 0 && c->name_hash == first->name_hash && c->method == first->method && c->when == first->when
    && ((first->flags & FLAG_DESCRIPTOR) != 0 || (c->crc == first->crc && c->csize == first->csize));
}

/* The tables of contents that could be the file's: an end record at its place in a
   block, whose table's first record is the file's first entry and whose next ones are
   the entries already checked. In one piece ending at the end record, or in two: the
   first from a central record found at its place in a block. */
static int find_cds(zip_ctx_t *zc, const uint64_t owner, const zrec_t *first, const zentry_t *checked,
    const unsigned int checked_count, zcd_t *cds, unsigned int *count)
{
  size_t i;
  *count = 0;
  for(i = 0; i < zc->end_count && *count < CDS_MAX; i++)
  {
    const zend_t *e = &zc->ends[i];
    const uint64_t together = e->logical - e->cd_offset;
    zcd_t cd;
    int r = 0;
    unsigned int k;
    memset(&cd, 0, sizeof(cd));
    if(e->entries < checked_count || e->at < together || usable(zc, e->at, owner) == 0)
      continue;
    /* in one piece, ending with the end record */
    if(usable_before(zc, e->at, owner) >= together)
    {
      r = cd_read(zc, e, 0, e->cd_offset, &cd);
      if(r < 0)
      {
        cd_free(&cd);
        return -1;
      }
      if(r > 0 && !first_matches(&cd.rec[0], first))
        r = 0;
      if(r == 0)
        cd_free(&cd);
    }
    if(r == 0)
    {
      /* in two pieces: the first from its first record, where that lies in a block */
      size_t lo;
      size_t hi;
      size_t j;
      at_res(zc, &zc->cdh, (uint32_t)(e->cd_offset % zc->block), &lo, &hi);
      for(j = lo; j < hi && r == 0; j++)
      {
        const zrec_t *c = &zc->cdh.v[zc->cdh.by_res[j]];
        uint64_t b;
        if(!first_matches(c, first) || usable(zc, c->at, owner) == 0)
          continue;
        for(b = (e->cd_offset / zc->block + 1) * zc->block; b < e->logical && r == 0; b += zc->block)
        {
          if(e->logical - b > usable_before(zc, e->at, owner) || b - e->cd_offset > usable(zc, c->at, owner))
            continue;
          r = cd_read(zc, e, c->at, b, &cd);
          if(r < 0)
          {
            cd_free(&cd);
            return -1;
          }
          if(r > 0 && !first_matches(&cd.rec[0], first))
            r = 0;
          if(r == 0)
            cd_free(&cd);
        }
      }
      if(r == 0)
        continue;
    }
    /* the entries checked from the file's start are the table's first ones */
    for(k = 0; k < checked_count; k++)
    {
      const zrec_t *c = &cd.rec[k];
      if(c->local != checked[k].start || c->name_hash != checked[k].h.name_hash || c->crc != checked[k].crc
          || c->csize != checked[k].csize || c->usize != checked[k].usize)
        break;
    }
    if(k < checked_count)
    {
      cd_free(&cd);
      continue;
    }
    cds[(*count)++] = cd;
  }
  return 0;
}

/* ======================================================================================
   Following a file.
   ====================================================================================== */

typedef struct
{
  const char *ext;
  int msoffice;
  const char *ms_ext;
  int sh3d;
} znaming_t;

static const char *by_mimetype(const unsigned char *m, const size_t len)
{
  static const struct { const char *mime; const char *ext; } types[] = {
    { "image/openraster", "ora" },
    { "application/vnd.sun.xml.calc", "sxc" },
    { "application/vnd.sun.xml.draw", "sxd" },
    { "application/vnd.sun.xml.writer", "sxw" },
    { "application/vnd.sun.xml.impress", "sxi" },
    { "application/vnd.oasis.opendocument.text", "odt" },
    { "application/vnd.adobe.indesign-idml-package", "indd" },
    { "application/vnd.oasis.opendocument.graphics", "odg" },
    { "application/vnd.adobe.sparkler.project+dcxucf", "xd" },
    { "application/vnd.oasis.opendocument.spreadsheet", "ods" },
    { "application/vnd.oasis.opendocument.presentation", "odp" },
  };
  size_t i;
  if((len == 20 || len == 22) && memcmp(m, "application/epub+zip", 20) == 0)
    return "epub";
  if(len >= 19 && memcmp(m, "application/x-krita", 19) == 0)
    return "kra";
  for(i = 0; i < sizeof(types) / sizeof(types[0]); i++)
    if(len == strlen(types[i].mime) && memcmp(m, types[i].mime, len) == 0)
      return types[i].ext;
  return "sxw";
}

/* PhotoRec's way of telling what a ZIP-based file is, from its entries' names
   (file_zip.c), so a rebuilt file has the extension PhotoRec would give it. */
static void name_seen(znaming_t *nm, const char *name, const size_t len, const unsigned int index,
    const unsigned char *mime, const size_t mime_len)
{
  if(nm->ext != NULL)
    return;
  if(index == 0)
  {
    nm->msoffice = 0;
    nm->sh3d = 0;
    nm->ms_ext = NULL;
  }
  if(len == 19 && memcmp(name, "[Content_Types].xml", 19) == 0)
    nm->msoffice = 1;
  else if(index == 0)
  {
    if(len == 8 && memcmp(name, "mimetype", 8) == 0 && mime != NULL)
      nm->ext = by_mimetype(mime, mime_len);
    else if(len == 7 && memcmp(name, "doc.kml", 7) == 0)
      nm->ext = "kmz";
    else if(len == 4 && memcmp(name, "Home", 4) == 0)
      nm->sh3d = 1;
    else if(len == 9 && memcmp(name, "local.rdf", 9) == 0)
      nm->ext = "celtx";
    else if(len == 12 && memcmp(name, "Document.xml", 12) == 0)
      nm->ext = "FCStd";
    else if(len == 12 && memcmp(name, "project.json", 12) == 0)
      nm->ext = "sb3";
    else if(len == 13 && memcmp(name, "document.json", 13) == 0)
      nm->ext = "sketch";
    else if(len > 16 && memcmp(name, "atlases/atlas_ID", 16) == 0)
      nm->ext = "bbdoc";
  }
  else if(index == 1 && nm->sh3d && len == 1 && name[0] == '0')
    nm->ext = "sh3d";
  if(len >= 5 && memcmp(name, "word/", 5) == 0)
    nm->ms_ext = "docx";
  else if(len >= 3 && memcmp(name, "xl/", 3) == 0)
    nm->ms_ext = "xlsx";
  else if(len >= 4 && memcmp(name, "ppt/", 4) == 0)
    nm->ms_ext = "pptx";
  else if(len >= 6 && memcmp(name, "visio/", 6) == 0)
    nm->ms_ext = "vsdx";
  if(nm->msoffice && nm->ms_ext != NULL)
    nm->ext = nm->ms_ext;
  if(nm->ext != NULL)
    return;
  if(len == 23 && memcmp(name, "QuickLook/Thumbnail.jpg", 23) == 0)
    nm->ext = "pages";
  else if(len == 20 && strncasecmp(name, "META-INF/MANIFEST.MF", 20) == 0)
    nm->ext = "jar";
  else if(len == 15 && strncasecmp(name, "chrome.manifest", 15) == 0)
    nm->ext = "xpi";
  else if(len == 15 && memcmp(name, "imsmanifest.xml", 15) == 0)
    nm->ext = "notebook";
  else if(len == 18 && memcmp(name, "Index/Document.iwa", 18) == 0)
    nm->ext = "numbers";
  else if(len == 19 && memcmp(name, "AndroidManifest.xml", 19) == 0)
    nm->ext = "apk";
  else if(len == 21 && memcmp(name, "mathcad/worksheet.xml", 21) == 0)
    nm->ext = "mctx";
  else if(len == 30 && memcmp(name, "xsd/MindManagerApplication.xsd", 30) == 0)
    nm->ext = "mmap";
}

/* What became of following a file. */
typedef struct
{
  zmap_t map;
  zentry_t *entries;        /* those checked, in order (gzip: its members) */
  unsigned int count;
  unsigned int room;
  int complete;             /* to its end: table of contents and all */
  uint64_t end;             /* where its checked part ends, in the file */
  uint64_t whole_to;        /* gzip: where its last whole member ends */
  uint8_t kind;             /* gzip: what it unpacks to (GZ_) */
  unsigned int total;       /* entries the file has, when known */
  const zcd_t *cd;          /* its table of contents, when known */
  int unsupported;
  znaming_t naming;
} zresult_t;

static void result_free(zresult_t *r)
{
  free(r->map.v);
  free(r->entries);
  memset(r, 0, sizeof(*r));
}

static int add_entry(zresult_t *res, const zentry_t *e)
{
  if(res->count == res->room)
  {
    const unsigned int more = res->room ? res->room * 2 : 16;
    zentry_t *v = realloc(res->entries, more * sizeof(*v));
    if(v == NULL)
      return -1;
    res->entries = v;
    res->room = more;
  }
  res->entries[res->count++] = *e;
  return 0;
}

static void entry_named(zwalk_t *w, zresult_t *res, const zentry_t *e)
{
  char name[NAME_MAX_LEN];
  unsigned char mime[128];
  size_t mime_len = 0;
  if(res->naming.ext != NULL || !walk_read(w, e->start + LFH_SIZE, (unsigned char *)name, e->h.name_len))
    return;
  if(res->count == 0 && e->h.name_len == 8 && memcmp(name, "mimetype", 8) == 0 && e->h.method == STORED)
  {
    mime_len = e->csize < sizeof(mime) ? (size_t)e->csize : sizeof(mime);
    if(!walk_read(w, e->data, mime, mime_len))
      mime_len = 0;
  }
  name_seen(&res->naming, name, e->h.name_len, res->count, mime_len > 0 ? mime : NULL, mime_len);
}

/* Checks the entry at x in the file (index ci in the table of contents cd, if known), to
   its CRC-32; with search, joining pieces where it breaks off. STEP_END when it checks
   out, STEP_BAD when not, STEP_NOMEM. */
static int entry_at(zwalk_t *w, const zcd_t *cd, const unsigned int ci, const uint64_t x, zchecks_t *checks,
    zanchors_t *a, const int search, zentry_t *e)
{
  zip_ctx_t *zc = w->zc;
  int r;
  memset(e, 0, sizeof(*e));
  e->start = x;
  e->index = ci;
  e->cd = cd != NULL ? &cd->rec[ci] : NULL;
  checks_free(checks);
  checks->every = CHECK_EVERY;
  r = check_entry(w, e, checks);
  if(r == STEP_END || r == STEP_NOMEM || e->unsupported || !search)
    return r;
  /* where the file could carry on */
  a->count = 0;
  if(cd != NULL)
  {
    const uint64_t next = ci + 1 < cd->count ? cd->rec[ci + 1].local : cd->offset;
    if(x % zc->block == 0)
      anchors_from(w, a, &zc->lfh, x, e->cd, 0);
    if(ci + 1 < cd->count)
      anchors_from(w, a, &zc->lfh, next, &cd->rec[ci + 1], 0);
    else if(res_of(zc, cd->pieces[0].offset) == next % zc->block)
      add_anchor(w, a, next, cd->pieces[0].offset);
  }
  else if(e->data > 0)
  {
    if(e->known && !e->desc)
    {
      const uint64_t next = e->data + e->csize;
      anchors_from(w, a, &zc->lfh, next, NULL, 0);
      anchors_from(w, a, &zc->cdh, next, NULL, 1);
    }
    if(e->desc)
      anchors_from_descriptors(w, a, e);
  }
  if(e->data == 0 && cd == NULL)
    return r;
  r = find_join(w, e, checks, a, cd != NULL);
  if(r < 0)
    return STEP_NOMEM;
  return r > 0 ? STEP_END : STEP_BAD;
}

/* After an entry left out: the next one in the table of contents that can be found by
   its local header and checks out, with pieces joined where it breaks off. 1 found (in
   e), 0 none, -1 out of memory. */
static int find_entry(zwalk_t *w, const zcd_t *cd, const unsigned int from, zchecks_t *checks, zanchors_t *a,
    zanchors_t *starts, zentry_t *e)
{
  unsigned int k;
  for(k = from; k < cd->count; k++)
  {
    const uint64_t x = cd->rec[k].local;
    unsigned int i;
    starts->count = 0;
    anchors_from(w, starts, &w->zc->lfh, x, &cd->rec[k], 0);
    for(i = 0; i < starts->count; i++)
    {
      zmap_t keep;
      int r;
      if(w->spent > TRY_BUDGET || w->zc->budget < w->spent)
        return 0;
      memset(&keep, 0, sizeof(keep));
      if(map_copy(&keep, &w->map) < 0 || map_join(&w->map, x, starts->v[i].at) < 0)
      {
        free(keep.v);
        return -1;
      }
      w->map.joins--;
      walk_changed(w);
      r = entry_at(w, cd, k, x, checks, a, 1, e);
      if(r == STEP_END)
      {
        free(keep.v);
        return 1;
      }
      map_copy(&w->map, &keep);
      free(keep.v);
      walk_changed(w);
      if(r == STEP_NOMEM)
        return -1;
    }
  }
  return 0;
}

/* Follows the file at owner from its start, with its table of contents cd (or none):
   entries one after another, each checked to its CRC-32, joining pieces where an entry
   breaks off (with search; without, only what lies together from the start). With the
   table of contents an entry that can't be put back together is left out, and the next
   one found by its local header. Stops at the end of the file (complete when nothing was
   left out), or where nothing is found to carry on with. 0, or -1 out of memory. */
static int follow(zip_ctx_t *zc, const uint64_t owner, const zcd_t *cd, const int search, zresult_t *res)
{
  zwalk_t w;
  zchecks_t *checks = malloc(sizeof(zchecks_t));
  zanchors_t *a = malloc(sizeof(zanchors_t));
  zanchors_t *starts = malloc(sizeof(zanchors_t));
  uint64_t x = 0;
  unsigned int ci = 0;
  int result = 0;
  memset(res, 0, sizeof(*res));
  memset(&w, 0, sizeof(w));
  w.zc = zc;
  w.owner = owner;
  w.map.open_at = owner;
  w.win = malloc(WINDOW);
  w.obuf = malloc(OUT_SIZE);
  res->cd = cd;
  res->total = cd != NULL ? cd->count : 0;
  if(checks != NULL)
    checks->count = 0;
  if(checks == NULL || a == NULL || starts == NULL || w.win == NULL || w.obuf == NULL)
  {
    result = -1;
    goto done;
  }
  for(;;)
  {
    zentry_t e;
    int r;
    if(cd != NULL && ci == cd->count)
    {
      /* the table of contents follows the last entry */
      uint64_t together;
      unsigned int i;
      if(x != cd->offset || w.map.holes > 0)
        break;
      if(map_disk(&w.map, x, &together) != cd->pieces[0].offset)
      {
        /* a break just before it: only on a block */
        if(x % zc->block != 0 || res_of(zc, cd->pieces[0].offset) != 0 || map_join(&w.map, x, cd->pieces[0].offset) < 0)
          break;
      }
      for(i = 1; i < cd->piece_count; i++)
        if(map_join(&w.map, x + cd->pieces[0].length, cd->pieces[i].offset) < 0)
        {
          result = -1;
          goto done;
        }
      res->complete = 1;
      x = cd->end;
      break;
    }
    if(cd == NULL)
    {
      /* a table of contents where the next entry would be: the end, if it lists every
         entry checked */
      unsigned char sig[4];
      if(walk_read(&w, x, sig, 4) && le32(sig) == SIG_CDH && res->count > 0)
        break;
    }
    else if(cd->rec[ci].local != x)
      break;
    r = entry_at(&w, cd, ci, x, checks, a, search, &e);
    if(r == STEP_NOMEM)
    {
      result = -1;
      goto done;
    }
    if(r != STEP_END)
    {
      res->unsupported |= e.unsupported;
      if(cd == NULL || !search)
        break;
      /* left out: the next entry that can be found carries the file on */
      if(map_hole(&w.map, x) < 0)
      {
        result = -1;
        goto done;
      }
      r = find_entry(&w, cd, ci + 1, checks, a, starts, &e);
      if(r < 0)
      {
        result = -1;
        goto done;
      }
      if(r == 0)
        break;
      ci = e.index;
    }
    entry_named(&w, res, &e);
    if(add_entry(res, &e) < 0)
    {
      result = -1;
      goto done;
    }
    x = e.end;
    ci++;
  }
  if(!res->complete && cd == NULL && res->count > 0)
  {
    /* No table of contents was known: one that follows the entries, in one piece, lists
       them all, with its end record right after it. */
    unsigned char head[CDH_SIZE];
    if(walk_read(&w, x, head, 4) && le32(head) == SIG_CDH)
    {
      uint64_t together;
      const uint64_t at = map_disk(&w.map, x, &together);
      size_t i;
      for(i = 0; i < zc->end_count; i++)
      {
        const zend_t *en = &zc->ends[i];
        zcd_t one;
        unsigned int k;
        int rr;
        if(en->cd_offset != x || en->entries != res->count || en->at != at + en->cd_size + (en->zip64 ? EOCD64_SIZE + LOC64_SIZE : 0))
          continue;
        rr = cd_read(zc, en, 0, en->cd_offset, &one);
        if(rr < 0)
        {
          result = -1;
          goto done;
        }
        for(k = 0; rr > 0 && k < one.count; k++)
          if(one.rec[k].local != res->entries[k].start || one.rec[k].crc != res->entries[k].crc
              || one.rec[k].name_hash != res->entries[k].h.name_hash)
            break;
        if(rr > 0 && k == one.count)
        {
          res->complete = 1;
          res->total = one.count;
          x = one.end;
        }
        cd_free(&one);
        if(res->complete)
          break;
      }
    }
  }
  res->end = x;
  map_copy(&res->map, &w.map);
  zc->budget = zc->budget > w.spent ? zc->budget - w.spent : 0;
  DBG("zip: follow %llu %s: %u of %u entries%s, %u left out, to %llu, %llu MB tried\n",
      (unsigned long long)owner, cd != NULL ? "with its table" : "alone", res->count, res->total,
      res->complete ? " complete" : "", w.map.holes, (unsigned long long)x, (unsigned long long)(w.spent >> 20));
done:
  if(checks != NULL)
    checks_free(checks);
  free(checks);
  free(a);
  free(starts);
  free(w.map.v);
  free(w.win);
  free(w.obuf);
  return result;
}

/* When the file was last changed: its newest entry's DOS date and time, as local time
   (PhotoRec's way), leaving out 1 January 1980, which some writers put on every entry.
   0 when none has one. */
static time_t newest_entry(const zresult_t *res)
{
  time_t newest = 0;
  unsigned int i;
  for(i = 0; i < res->count; i++)
  {
    const uint32_t w = res->entries[i].h.when;
    const unsigned int date = w >> 16;
    const unsigned int t = w & 0xFFFF;
    struct tm tm;
    time_t at;
    if(date <= 33 || ((date >> 5) & 0xF) == 0 || ((date >> 5) & 0xF) > 12 || (date & 0x1F) == 0)
      continue;
    memset(&tm, 0, sizeof(tm));
    tm.tm_year = (int)(date >> 9) + 80;
    tm.tm_mon = (int)((date >> 5) & 0xF) - 1;
    tm.tm_mday = (int)(date & 0x1F);
    tm.tm_hour = (int)(t >> 11);
    tm.tm_min = (int)((t >> 5) & 0x3F);
    tm.tm_sec = (int)(t & 0x1F) * 2;
    tm.tm_isdst = -1;
    at = mktime(&tm);
    if(at != (time_t)-1 && at > newest)
      newest = at;
  }
  return newest;
}

/* The pieces of a followed file, to its end. */
static rebuild_piece_t *pieces_of(const zresult_t *res, unsigned int *count)
{
  rebuild_piece_t *v = malloc((res->map.count + 1) * sizeof(*v));
  if(v == NULL)
    return NULL;
  unsigned int i;
  *count = 0;
  for(i = 0; i < res->map.count; i++)
    if(res->map.v[i].offset != HOLE)
      v[(*count)++] = res->map.v[i];
  if(res->end > res->map.open_from && res->map.open_at != HOLE)
  {
    v[*count].offset = res->map.open_at;
    v[*count].length = res->end - res->map.open_from;
    (*count)++;
  }
  return v;
}

/* A new table of contents for the entries a file found in part has: their own records
   when its table of contents is known (each pointing where its entry now is, with those
   left out gone), else made from their local headers. NULL when it would need ZIP64. */
static unsigned char *new_cd(zip_ctx_t *zc, const zresult_t *res, const rebuild_piece_t *pieces,
    const unsigned int piece_count, size_t *size)
{
  size_t room = EOCD_SIZE;
  size_t at = 0;
  unsigned char *t;
  unsigned int i;
  const uint64_t saved = res->end - holes_before(&res->map, res->end);
  if(saved >= 0xFFFFFFFFu || res->count >= 0xFFFF)
    return NULL;
  for(i = 0; i < res->count; i++)
  {
    const zentry_t *e = &res->entries[i];
    if(e->csize >= 0xFFFFFFFFu || e->usize >= 0xFFFFFFFFu)
      return NULL;
    if(res->cd != NULL)
    {
      const unsigned int k = e->index;
      const size_t next = k + 1 < res->cd->count ? res->cd->raw_at[k + 1] : (size_t)res->cd->size;
      if(res->cd->rec[k].zip64)
        return NULL;
      room += next - res->cd->raw_at[k];
    }
    else
      room += CDH_SIZE + e->h.name_len;
  }
  t = malloc(room);
  if(t == NULL)
    return NULL;
  for(i = 0; i < res->count; i++)
  {
    const zentry_t *e = &res->entries[i];
    if(res->cd != NULL)
    {
      const unsigned int k = e->index;
      const size_t next = k + 1 < res->cd->count ? res->cd->raw_at[k + 1] : (size_t)res->cd->size;
      memcpy(t + at, res->cd->raw + res->cd->raw_at[k], next - res->cd->raw_at[k]);
      put32(t + at + 42, (uint32_t)(e->start - holes_before(&res->map, e->start)));
      at += next - res->cd->raw_at[k];
      continue;
    }
    /* the name, from the local header on the disk */
    {
      uint64_t from = 0;
      uint64_t name_at = 0;
      unsigned int k;
      const uint64_t x = e->start + LFH_SIZE;
      for(k = 0; k < piece_count; k++)
      {
        if(x >= from && x + e->h.name_len <= from + pieces[k].length)
        {
          name_at = pieces[k].offset + (x - from);
          break;
        }
        from += pieces[k].length;
      }
      if(k == piece_count || read_at(&zc->disk, t + at + CDH_SIZE, e->h.name_len, name_at) != (int)e->h.name_len)
      {
        free(t);
        return NULL;
      }
    }
    put32(t + at, SIG_CDH);
    put16(t + at + 4, e->h.need);
    put16(t + at + 6, e->h.need);
    put16(t + at + 8, e->h.flags);
    put16(t + at + 10, e->h.method);
    put32(t + at + 12, e->h.when);
    put32(t + at + 16, e->crc);
    put32(t + at + 20, (uint32_t)e->csize);
    put32(t + at + 24, (uint32_t)e->usize);
    put16(t + at + 28, e->h.name_len);
    memset(t + at + 30, 0, 12);
    put32(t + at + 42, (uint32_t)e->start);
    at += CDH_SIZE + e->h.name_len;
  }
  put32(t + at, SIG_EOCD);
  memset(t + at + 4, 0, 4);
  put16(t + at + 8, res->count);
  put16(t + at + 10, res->count);
  put32(t + at + 12, (uint32_t)at);
  put32(t + at + 16, (uint32_t)saved);
  put16(t + at + 20, 0);
  *size = at + EOCD_SIZE;
  return t;
}

/* ======================================================================================
   Whole files, by their records alone.
   ====================================================================================== */

/* Whether the file at s lies whole: each local header where the one before it ends, then
   a table of contents listing them, then its end record. Its length when whole, else 0
   (and *upto: where the entries held together to). */
static uint64_t whole_at(zip_ctx_t *zc, const uint64_t s, uint64_t *upto, uint64_t **starts, size_t *room)
{
  uint64_t x = s;
  size_t n = 0;
  *upto = s;
  for(;;)
  {
    const zrec_t *l = record_at(&zc->lfh, x);
    if(l != NULL)
    {
      const uint64_t data = x + LFH_SIZE + l->name_len + l->extra_len;
      uint64_t next = 0;
      if(grow((void **)starts, room, n, sizeof(uint64_t)) < 0)
        return 0;
      (*starts)[n++] = x;
      if(!(l->flags & FLAG_DESCRIPTOR))
        next = data + l->csize;
      else
      {
        /* the first data descriptor after the data that gives its own place */
        size_t a = 0;
        size_t b = zc->desc_count;
        while(a < b)
        {
          const size_t m = (a + b) / 2;
          if(zc->descs[m].at < data)
            a = m + 1;
          else
            b = m;
        }
        for(b = 0; a < zc->desc_count && b < 64; a++, b++)
        {
          const zdesc_t *d = &zc->descs[a];
          const uint64_t cs = l->zip64 ? ((uint64_t)d->w[1] << 32 | d->w[0]) : d->w[0];
          if(data + cs == d->at)
          {
            next = d->at + (l->zip64 ? 24 : 16);
            break;
          }
        }
        if(next == 0)
          return 0;
      }
      *upto = x;
      x = next;
      continue;
    }
    if(record_at(&zc->cdh, x) != NULL && n > 0)
    {
      /* the table of contents: a record for each entry, in order */
      const uint64_t cd = x;
      size_t k;
      size_t i;
      *upto = x;
      for(k = 0; k < n; k++)
      {
        const zrec_t *c = record_at(&zc->cdh, x);
        if(c == NULL || c->local != (*starts)[k] - s)
          return 0;
        x += CDH_SIZE + c->name_len + c->extra_len + c->comment_len;
      }
      for(i = 0; i < zc->end_count; i++)
      {
        const zend_t *e = &zc->ends[i];
        if(e->at == x + (e->zip64 ? EOCD64_SIZE + LOC64_SIZE : 0) && e->entries == n && e->cd_offset == cd - s
            && e->cd_size == x - cd)
          return e->at + EOCD_SIZE + e->comment_len - s;
      }
      return 0;
    }
    return 0;
  }
}

/* ======================================================================================
   Putting it together.
   ====================================================================================== */

/* ======================================================================================
   gzip files: one member, or several one after another, each a gzip header, Deflate data,
   then the CRC-32 and size of what it unpacks to. Each member is followed as a ZIP entry
   is, and its CRC-32 proves every join in it.
   ====================================================================================== */

static int stopping(const rebuild_out_t *out);

/* Whether the 512 bytes at at look like packed data: Deflate's have nearly every byte
   value (159 different ones at the fewest, 221 typically), text 65 at most, zeros one.
   Zeros unpacked by a text file's codes are one letter over and over, which XML takes
   for text, so pieces that don't look packed are passed over. */
static int packed_looking(const zip_ctx_t *zc, const uint64_t at)
{
  unsigned char b[512];
  unsigned char seen[256];
  unsigned int n = 0;
  unsigned int i;
  if(read_at(&zc->disk, b, sizeof(b), at) != (int)sizeof(b))
    return 0;
  memset(seen, 0, sizeof(seen));
  for(i = 0; i < sizeof(b); i++)
    if(!seen[b[i]])
    {
      seen[b[i]] = 1;
      n++;
    }
  return n >= 128;
}

/* The k-th block tried each way from near (side 0 on, 1 back), nearest first; 0 when there
   is none that way. */
static int gz_candidate(const zip_ctx_t *zc, const uint64_t near, const unsigned int k, const int side, uint64_t *m)
{
  const uint64_t step_by = (uint64_t)k * zc->block;
  if(side == 0)
    *m = near + step_by - zc->block;
  else if(near >= step_by)
    *m = near - step_by;
  else
    return 0;
  return 1;
}

/* Drops the kept states past x (they were made along pieces no longer the file's). */
static void checks_cut(zchecks_t *c, const uint64_t x)
{
  while(c->count > 0 && c->v[c->count - 1].at > x)
    state_free(&c->v[--c->count]);
}

/* A gzip member that unpacks to XML broke off at e->fail at the latest: the piece that
   carries it on is looked for nearby (up to GZ_NEAR_BLOCKS each way, nearest first) and taken
   when the XML goes on right through that piece's first GZ_EVIDENCE bytes (its first block,
   when blocks are larger), at least GZ_EVIDENCE of the bytes they unpack to checked, or to
   the member's end. A wrong piece mostly breaks the XML's rules within bytes, but not
   always within a small block (see GZ_EVIDENCE). Unlike a ZIP entry's, a gzip member is
   long and broken many times, so its pieces are taken one at a time; its CRC-32 at its
   end proves them all, or none. A piece that unpacks right for 512 bytes or more to the
   member's end with the CRC-32 there wrong says a piece taken before is wrong, or a byte
   in one; or it is wrong itself (random bytes can unpack to text, then to the code that
   ends the last Deflate block, within a kilobyte). So the others are still tried, and
   only when none is taken can none of the member be trusted. s gets the state the member
   goes on from (at its end when it ended there). 1 joined, 0 not, 2 not when such a piece
   was found, -1 out of memory. */
static int gz_join(zwalk_t *w, zentry_t *e, zchecks_t *checks, zstate_t *s)
{
  zip_ctx_t *zc = w->zc;
  const unsigned int block = zc->block;
  const uint64_t hi = e->fail / block * block;
  const uint64_t spent = w->spent;
  const uint64_t span = block >= GZ_EVIDENCE ? block : (GZ_EVIDENCE + block - 1) / block * block;
  int wrong_end = 0;
  uint64_t b;
  for(b = hi; b > e->data && b > w->map.open_from && hi - b < MIDDLE_FROM * block; b -= block)
  {
    zstate_t at_b;
    uint64_t together;
    uint64_t near;
    unsigned int k;
    int r = state_at(w, e, checks, b, &at_b);
    if(r < 0)
      return -1;
    if(r == 0)
      continue;
    if(!content_checked(&at_b))
    {
      state_free(&at_b);
      return wrong_end ? 2 : 0;
    }
    near = map_disk(&w->map, b - 1, &together) + 1;
    for(k = 1; k <= GZ_NEAR_BLOCKS; k++)
    {
      int side;
      for(side = 0; side < 2; side++)
      {
        zmap_t keep;
        zentry_t t;
        uint64_t m;
        if(!gz_candidate(zc, near, k, side, &m))
          continue;
        if(w->spent - spent > TRY_BUDGET || zc->budget < w->spent)
        {
          state_free(&at_b);
          return wrong_end ? 2 : 0;
        }
        if(res_of(zc, m) != 0 || m == near || usable(zc, m, w->owner) < block || in_map(w, m, b)
            || !packed_looking(zc, m))
          continue;
        memset(&keep, 0, sizeof(keep));
        if(map_copy(&keep, &w->map) < 0 || map_join(&w->map, b, m) < 0 || state_copy(s, &at_b) < 0)
        {
          free(keep.v);
          state_free(&at_b);
          return -1;
        }
        walk_changed(w);
        t = *e;
        t.strict = 1;
        r = step(w, &t, s, b + span);
        w->spent += s->at > b ? s->at - b : 0;
        if(r == STEP_END || (r == STEP_MORE && s->xml.checked - at_b.xml.checked >= GZ_EVIDENCE))
        {
          DBG("gz: joined %llu -> disk %llu\n", (unsigned long long)b, (unsigned long long)m);
          t.strict = e->strict;
          *e = t;
          free(keep.v);
          state_free(&at_b);
          checks_cut(checks, b);
          return 1;
        }
        {
          /* (a wrong piece can reach the end of the last block within a few bytes, too
             few for the XML to show it: one that ends that soon is only passed over) */
          const int crc_wrong = r == STEP_BAD && s->ended && s->xml_bad == 0 && s->at >= b + 512;
          state_free(s);
          map_copy(&w->map, &keep);
          free(keep.v);
          walk_changed(w);
          if(r == STEP_NOMEM)
          {
            state_free(&at_b);
            return -1;
          }
          if(crc_wrong)
            wrong_end = 1;
        }
      }
    }
    state_free(&at_b);
  }
  return wrong_end ? 2 : 0;
}

/* The member's data ended at x with what it unpacked to (s): its CRC-32 and size after it
   run over a break into the next piece. The bytes before the break must be the first of
   them, and the piece that carries the rest on starts with the rest: 8 bytes in all match
   what they must be. 1 found (the join made, e ended), 0 not, -1 out of memory. */
static int gz_trailer(zwalk_t *w, zentry_t *e, const zstate_t *s, const uint64_t x)
{
  zip_ctx_t *zc = w->zc;
  const uint64_t bt = (x + zc->block - 1) / zc->block * zc->block;
  const unsigned int before = (unsigned int)(bt - x);
  unsigned char want[8];
  unsigned char got[8];
  uint64_t together;
  uint64_t near;
  unsigned int k;
  if(bt >= x + 8 || bt <= w->map.open_from)
    return 0;
  want[0] = (unsigned char)s->crc;
  want[1] = (unsigned char)(s->crc >> 8);
  want[2] = (unsigned char)(s->crc >> 16);
  want[3] = (unsigned char)(s->crc >> 24);
  want[4] = (unsigned char)s->out;
  want[5] = (unsigned char)(s->out >> 8);
  want[6] = (unsigned char)(s->out >> 16);
  want[7] = (unsigned char)(s->out >> 24);
  if(before > 0 && (!walk_read(w, x, got, before) || memcmp(got, want, before) != 0))
    return 0;
  near = map_disk(&w->map, bt - 1, &together) + 1;
  for(k = 1; k <= GZ_NEAR_BLOCKS; k++)
  {
    int side;
    for(side = 0; side < 2; side++)
    {
      uint64_t m;
      if(!gz_candidate(zc, near, k, side, &m) || res_of(zc, m) != 0 || m == near
          || usable(zc, m, w->owner) < 8 - before || in_map(w, m, bt)
          || read_at(&zc->disk, got, 8 - before, m) != (int)(8 - before) || memcmp(got, want + before, 8 - before) != 0)
        continue;
      if(map_join(&w->map, bt, m) < 0)
        return -1;
      walk_changed(w);
      DBG("gz: trailer joined %llu -> disk %llu\n", (unsigned long long)bt, (unsigned long long)m);
      e->end = x + 8;
      e->csize = x - e->data;
      e->usize = s->out;
      e->crc = s->crc;
      e->kind = gz_kind(s);
      return 1;
    }
  }
  return 0;
}

/* Checks the gzip member at e->start from its header to its CRC-32 and size; with search,
   joining a piece where it breaks off, as often as it does (and stopping where its XML
   breaks the rules, not unpacking the wrong piece on). */
static int gz_member(zwalk_t *w, zentry_t *e, zchecks_t *checks, const int search)
{
  zstate_t s;
  uint64_t last = 0;
  int r = entry_head(w, e);
  if(r <= 0)
    return STEP_BAD;
  e->strict = search;
  if(state_start(&s, e) < 0)
    return STEP_NOMEM;
  if(checks_add(checks, &s) < 0)
  {
    state_free(&s);
    return STEP_NOMEM;
  }
  for(;;)
  {
    r = run(w, e, &s, checks);
    if(r != STEP_BAD)
      break;
    went_wrong(e, &s);
    if(s.ended && s.xml_bad == 0)
    {
      /* unpacked to its end, its CRC-32 and size not there: they may run into the next
         piece. Or the member broke off just before, and what lies on from the break (other
         data, or another file) unpacked to text, then to the code that ends the last
         Deflate block, as random bytes do within a kilobyte: the piece that carries it on
         is looked for there, as where it breaks off. If neither, a piece in it is wrong, or
         a byte, and nothing says which, so none of it counts as checked. */
      int t = search ? gz_trailer(w, e, &s, s.at) : 0;
      state_free(&s);
      if(t != 0)
        return t < 0 ? STEP_NOMEM : STEP_END;
      if(!search || !e->checked || e->fail <= last)
      {
        e->checked = 0;
        return STEP_BAD;
      }
      last = e->fail;
      t = gz_join(w, e, checks, &s);
      if(t != 1)
      {
        e->checked = 0;
        return t < 0 ? STEP_NOMEM : STEP_BAD;
      }
      if(s.ended)
      {
        state_free(&s);
        return STEP_END;
      }
      continue;
    }
    /* each time further on */
    if(!search || !e->checked || e->fail <= last)
      break;
    last = e->fail;
    state_free(&s);
    r = gz_join(w, e, checks, &s);
    if(r == 2)
      e->checked = 0;
    if(r != 1)
      return r < 0 ? STEP_NOMEM : STEP_BAD;
    if(s.ended)
    {
      state_free(&s);
      return STEP_END;
    }
  }
  state_free(&s);
  return r;
}

/* Follows the gzip file at owner, member by member (with search, joining pieces where one
   breaks off): res->complete when its last member ends with its CRC-32 and size right and
   no member follows. A member that breaks off and isn't carried on ends it there: when
   what it unpacks to was being checked, the file is kept up to where the break can be at
   the latest (res->end), else up to its last whole member. 0, or -1 out of memory. */
static int gz_follow(zip_ctx_t *zc, const uint64_t owner, const int search, zresult_t *res)
{
  zwalk_t w;
  zchecks_t *checks = malloc(sizeof(zchecks_t));
  uint64_t x = 0;
  int result = 0;
  memset(res, 0, sizeof(*res));
  memset(&w, 0, sizeof(w));
  w.zc = zc;
  w.owner = owner;
  w.map.open_at = owner;
  w.win = malloc(WINDOW);
  w.obuf = malloc(OUT_SIZE);
  if(checks != NULL)
    checks->count = 0;
  if(checks == NULL || w.win == NULL || w.obuf == NULL)
  {
    result = -1;
    goto done;
  }
  for(;;)
  {
    zentry_t e;
    unsigned char h[10];
    int r;
    memset(&e, 0, sizeof(e));
    e.start = x;
    e.gzip = 1;
    checks_free(checks);
    checks->every = CHECK_EVERY;
    r = gz_member(&w, &e, checks, search);
    if(r == STEP_NOMEM)
    {
      result = -1;
      goto done;
    }
    if(r != STEP_END)
    {
      /* a member's part that was checked, to the latest block the break can be at */
      const uint64_t b = e.fail / zc->block * zc->block;
      res->kind = e.kind;
      if(e.checked && e.data > 0 && b > e.data)
        res->end = b;
      break;
    }
    if(add_entry(res, &e) < 0)
    {
      result = -1;
      goto done;
    }
    res->kind = e.kind;
    x = e.end;
    if(!walk_read(&w, x, h, 10) || !gz_magic(h, 10))
    {
      res->complete = 1;
      break;
    }
  }
  res->whole_to = x;
  if(res->end < x)
    res->end = x;
  map_copy(&res->map, &w.map);
  zc->budget = zc->budget > w.spent ? zc->budget - w.spent : 0;
  DBG("gz: follow %llu: %u members%s, to %llu (whole to %llu), %u joins, %llu MB tried\n", (unsigned long long)owner,
      res->count, res->complete ? " complete" : "", (unsigned long long)res->end, (unsigned long long)res->whole_to,
      res->map.joins, (unsigned long long)(w.spent >> 20));
done:
  if(checks != NULL)
    checks_free(checks);
  free(checks);
  free(w.map.v);
  free(w.win);
  free(w.obuf);
  return result;
}

static int gz_list(zip_ctx_t *zc, const uint64_t owner, const zresult_t *res, const rebuild_out_t *out,
    rebuild_chain_stats_t *stats, const int missed)
{
  rebuild_file_t file;
  unsigned int count;
  rebuild_piece_t *pieces = pieces_of(res, &count);
  uint64_t size = 0;
  uint64_t from = 0;
  unsigned int proven = 0;
  unsigned int i;
  if(pieces == NULL)
    return -1;
  unclaim(zc, owner);
  for(i = 0; i < count; i++)
  {
    /* a join inside a member that ended with its CRC-32 right is proven by it */
    if(i > 0 && from <= res->whole_to)
      proven++;
    from += pieces[i].length;
    size += pieces[i].length;
    if(claim(zc, pieces[i].offset, pieces[i].offset + pieces[i].length, owner) < 0)
    {
      free(pieces);
      return -1;
    }
  }
  memset(&file, 0, sizeof(file));
  file.ext = res->kind == GZ_TAR || (res->count > 0 && res->entries[0].tar_name) ? "tar.gz"
    : res->kind == GZ_XML ? "xml.gz" : "gz";
  file.header = "own";
  file.pieces = pieces;
  file.piece_count = count;
  file.size = size;
  file.proven = proven;
  file.likely = res->map.joins - proven;
  file.picture = res->complete ? 1.0 : 0;
  file.first_offset = owner;
  file.time = res->count > 0 ? (time_t)res->entries[0].mtime : 0;
  stats->joins += res->map.joins;
  stats->proven += proven;
  if(missed)
    stats->missed++;
  else if(res->complete)
    stats->files++;
  else
    stats->partial++;
  if(out != NULL && out->file != NULL)
    out->file(out->ctx, &file);
  free(pieces);
  return 0;
}

/* Each gzip file found by its first member's header, on a block: whole ones taken (and
   listed when the scan didn't, or listed it at another size), the others put back
   together. */
static int gz_finish(zip_ctx_t *zc, const rebuild_out_t *out, rebuild_chain_stats_t *stats)
{
  uint64_t *broken = NULL;
  size_t broken_count = 0;
  size_t broken_room = 0;
  uint64_t *missed = NULL;
  size_t missed_count = 0;
  size_t missed_room = 0;
  size_t i;
  int result = 0;
  DBG("gz: %zu headers\n", zc->gz_count);
  /* 1. whole, or not */
  for(i = 0; i < zc->gz_count; i++)
  {
    const uint64_t s = zc->gz[i];
    zresult_t res;
    if(res_of(zc, s) != 0 || is_claimed(zc, s))
      continue;
    if(stopping(out))
    {
      stats->stopped = 1;
      goto done;
    }
    if(gz_follow(zc, s, 0, &res) < 0)
    {
      result = -1;
      goto done;
    }
    stats->found++;
    if(res.complete)
    {
      /* PhotoRec knows a gzip file's size only when its first member ends in its first
         block: a larger one runs on to the next file it finds, and is listed again here at
         its own size */
      const int relist = out != NULL && out->listed != NULL && out->listed(out->ctx, s) != res.end;
      stats->whole++;
      if(claim(zc, s, s + res.end, s) < 0
          || (relist && grow((void **)&missed, &missed_room, missed_count, sizeof(uint64_t)) < 0))
      {
        result_free(&res);
        result = -1;
        goto done;
      }
      if(relist)
        missed[missed_count++] = s;
    }
    else if(claim(zc, s, s + (res.end > 0 ? res.end : 1), s) < 0
        || grow((void **)&broken, &broken_room, broken_count, sizeof(uint64_t)) < 0)
    {
      result_free(&res);
      result = -1;
      goto done;
    }
    else
      broken[broken_count++] = s;
    result_free(&res);
  }
  stats->broken = (unsigned int)broken_count;
  /* 2. each that isn't whole, put back together */
  for(i = 0; i < broken_count; i++)
  {
    zresult_t res;
    if(stopping(out))
    {
      stats->stopped = 1;
      break;
    }
    if(gz_follow(zc, broken[i], 1, &res) < 0)
    {
      result = -1;
      break;
    }
    if(res.complete && res.map.joins == 0)
    {
      stats->whole++;
      stats->broken--;
    }
    else if(res.map.joins > 0 && (res.complete || res.end > 0))
      result = gz_list(zc, broken[i], &res, out, stats, 0);
    result_free(&res);
    if(result < 0)
      break;
    if(out != NULL && out->progress != NULL)
      out->progress(out->ctx, "archives", i + 1, broken_count);
  }
  /* 3. whole ones the scan didn't list */
  for(i = 0; i < missed_count && result == 0 && !stats->stopped; i++)
  {
    zresult_t res;
    if(gz_follow(zc, missed[i], 0, &res) < 0)
    {
      result = -1;
      break;
    }
    if(res.complete)
      result = gz_list(zc, missed[i], &res, out, stats, 1);
    result_free(&res);
  }
done:
  free(broken);
  free(missed);
  return result;
}

zip_ctx_t *zip_new(const reader_t *disk, const rebuild_range_t *ranges, const unsigned int range_count,
    const unsigned int block, const uint64_t origin, const unsigned int formats)
{
  zip_ctx_t *zc = calloc(1, sizeof(*zc));
  if(zc == NULL)
    return NULL;
  zc->formats = formats;
  zc->disk = *disk;
  zc->ranges = ranges;
  zc->range_count = range_count;
  zc->block = block;
  zc->origin = origin;
  zc->budget = ALL_BUDGET;
  zc->hbuf = malloc(HEAD_MAX);
  if(zc->hbuf == NULL)
  {
    free(zc);
    return NULL;
  }
  return zc;
}

void zip_free(zip_ctx_t *zc)
{
  free(zc->lfh.v);
  free(zc->lfh.by_res);
  free(zc->cdh.v);
  free(zc->cdh.by_res);
  free(zc->ends);
  free(zc->descs);
  free(zc->claims);
  free(zc->hbuf);
  free(zc->gz);
  free(zc);
}

int zip_no_memory(const zip_ctx_t *zc)
{
  return zc->no_memory;
}

static int stopping(const rebuild_out_t *out)
{
  return out != NULL && out->stop != NULL && out->stop(out->ctx);
}

static int by_desc_at(const void *a, const void *b)
{
  const zdesc_t *x = (const zdesc_t *)a;
  const zdesc_t *y = (const zdesc_t *)b;
  return x->at < y->at ? -1 : x->at > y->at;
}

/* Lists a followed file: the better of the tries, rebuilt or in part. */
static int list_file(zip_ctx_t *zc, const uint64_t owner, const zresult_t *res, const rebuild_out_t *out,
    rebuild_zip_stats_t *stats, const int missed)
{
  rebuild_file_t file;
  unsigned int count;
  rebuild_piece_t *pieces = pieces_of(res, &count);
  unsigned char *tail = NULL;
  size_t tail_size = 0;
  uint64_t size = 0;
  unsigned int i;
  if(pieces == NULL)
    return -1;
  unclaim(zc, owner);
  if(!res->complete)
  {
    tail = new_cd(zc, res, pieces, count, &tail_size);
    if(tail == NULL)
    {
      free(pieces);
      return 0;
    }
  }
  for(i = 0; i < count; i++)
  {
    size += pieces[i].length;
    if(claim(zc, pieces[i].offset, pieces[i].offset + pieces[i].length, owner) < 0)
    {
      free(pieces);
      free(tail);
      return -1;
    }
  }
  memset(&file, 0, sizeof(file));
  file.ext = res->naming.ext != NULL ? res->naming.ext : res->naming.ms_ext != NULL && res->naming.msoffice ? res->naming.ms_ext : "zip";
  file.header = "own";
  file.pieces = pieces;
  file.piece_count = count;
  file.tail = tail;
  file.tail_size = tail_size;
  file.size = size + tail_size;
  file.proven = res->map.joins;
  file.parts = res->count;
  file.parts_total = res->total;
  file.picture = res->complete ? 1.0 : 0;
  file.first_offset = owner;
  file.time = newest_entry(res);
  stats->joins += res->map.joins;
  if(missed)
    stats->missed++;
  else if(res->complete)
    stats->files++;
  else
    stats->partial++;
  if(out != NULL && out->file != NULL)
    out->file(out->ctx, &file);
  free(pieces);
  free(tail);
  return 0;
}

/* Rebuilds the file that starts at s: with each table of contents that could be its own,
   and with none; the first that reaches the end, or the one that got furthest. */
static int rebuild_one(zip_ctx_t *zc, const uint64_t s, const rebuild_out_t *out, rebuild_zip_stats_t *stats)
{
  zresult_t plain;
  zresult_t best;
  zcd_t cds[CDS_MAX];
  unsigned int cd_count = 0;
  unsigned int i;
  int result = 0;
  memset(&best, 0, sizeof(best));
  /* first without a table of contents: the entries that check out from the start */
  if(follow(zc, s, NULL, 0, &plain) < 0)
    return -1;
  if(plain.count > 0 && find_cds(zc, s, &plain.entries[0].h, plain.entries, plain.count, cds, &cd_count) < 0)
  {
    result_free(&plain);
    return -1;
  }
  if(plain.count == 0)
  {
    /* not even the first entry checks out: only a table of contents can say what it is */
    const zrec_t *first = record_at(&zc->lfh, s);
    if(first != NULL && find_cds(zc, s, first, NULL, 0, cds, &cd_count) < 0)
    {
      result_free(&plain);
      return -1;
    }
  }
  DBG("zip: %llu: %u entries check out from the start, %u tables of contents\n", (unsigned long long)s, plain.count,
      cd_count);
  best = plain;
  /* then with each table of contents, or without one when none is found, putting the
     pieces back together */
  for(i = 0; i < (cd_count > 0 ? cd_count : 1) && !best.complete; i++)
  {
    zresult_t r;
    if(follow(zc, s, cd_count > 0 ? &cds[i] : NULL, 1, &r) < 0)
    {
      result = -1;
      break;
    }
    if(r.complete || r.count > best.count)
    {
      result_free(&best);
      best = r;
    }
    else
      result_free(&r);
  }
  if(result == 0)
  {
    if(best.unsupported)
      stats->unsupported++;
    if(best.complete && best.map.joins == 0)
    {
      /* whole after all (data descriptors the records alone couldn't follow) */
      stats->whole++;
      stats->broken--;
    }
    else if(best.complete || best.count >= 2)
      result = list_file(zc, s, &best, out, stats, 0);
  }
  result_free(&best);
  for(i = 0; i < cd_count; i++)
    cd_free(&cds[i]);
  return result;
}

static int zip_files_finish(zip_ctx_t *zc, const rebuild_out_t *out, rebuild_zip_stats_t *stats)
{
  uint64_t *broken = NULL;
  size_t broken_count = 0;
  size_t broken_room = 0;
  uint64_t *missed = NULL;
  size_t missed_count = 0;
  size_t missed_room = 0;
  uint64_t *starts = NULL;
  size_t starts_room = 0;
  size_t i;
  int result = 0;
  if(index_records(zc, &zc->lfh) < 0 || index_records(zc, &zc->cdh) < 0)
    return -1;
  if(zc->desc_count > 0)
    qsort(zc->descs, zc->desc_count, sizeof(zdesc_t), by_desc_at);
  DBG("zip: %zu local headers, %zu central records, %zu end records, %zu descriptors\n", zc->lfh.count,
      zc->cdh.count, zc->end_count, zc->desc_count);
  /* 1. Each file from its first entry, on a block: whole, or not. */
  for(i = 0; i < zc->lfh.count; i++)
  {
    const uint64_t s = zc->lfh.v[i].at;
    uint64_t upto;
    uint64_t len;
    if(res_of(zc, s) != 0 || is_claimed(zc, s))
      continue;
    stats->starts++;
    len = whole_at(zc, s, &upto, &starts, &starts_room);
    if(len > 0)
    {
      stats->whole++;
      if(claim(zc, s, s + len, s) < 0)
      {
        result = -1;
        goto done;
      }
      if(out != NULL && out->listed != NULL && !out->listed(out->ctx, s))
      {
        if(grow((void **)&missed, &missed_room, missed_count, sizeof(uint64_t)) < 0)
        {
          result = -1;
          goto done;
        }
        missed[missed_count++] = s;
      }
      continue;
    }
    /* what held together from its start is its own */
    if(claim(zc, s, upto > s ? upto : s + 1, s) < 0
        || grow((void **)&broken, &broken_room, broken_count, sizeof(uint64_t)) < 0)
    {
      result = -1;
      goto done;
    }
    broken[broken_count++] = s;
  }
  stats->broken = (unsigned int)broken_count;
  /* 2. Each that isn't whole, put back together. */
  for(i = 0; i < broken_count; i++)
  {
    if(stopping(out))
    {
      stats->stopped = 1;
      break;
    }
    if(rebuild_one(zc, broken[i], out, stats) < 0)
    {
      result = -1;
      break;
    }
    if(out != NULL && out->progress != NULL)
      out->progress(out->ctx, "documents", i + 1, broken_count);
  }
  /* 3. Whole ones the scan didn't list: PhotoRec takes a ZIP header found while it
     follows a ZIP file for part of that file, so a broken file can take the whole ones
     after it down with it. Each is checked to its CRC-32s before it is listed. */
  for(i = 0; i < missed_count && result == 0 && !stats->stopped; i++)
  {
    zresult_t res;
    if(stopping(out))
    {
      stats->stopped = 1;
      break;
    }
    if(follow(zc, missed[i], NULL, 0, &res) < 0)
    {
      result = -1;
      break;
    }
    if(res.complete && res.map.joins == 0)
      result = list_file(zc, missed[i], &res, out, stats, 1);
    result_free(&res);
  }
done:
  free(broken);
  free(missed);
  free(starts);
  return result;
}

int zip_finish(zip_ctx_t *zc, const rebuild_out_t *out, rebuild_zip_stats_t *stats, rebuild_chain_stats_t *archives)
{
  if((zc->formats & REBUILD_ZIP) && zip_files_finish(zc, out, stats) < 0)
    return -1;
  if(!(zc->formats & REBUILD_GZIP))
    return 0;
  if(stats->stopped)
  {
    archives->stopped = 1;
    return 0;
  }
  return gz_finish(zc, out, archives);
}
