/*
 * salvor-engine — Rebuild fragmented files: SQLite databases.
 *
 * A database is pages of one size (512 bytes to 64 KiB), numbered from 1. Its header,
 * the first 100 bytes of page 1, gives the page size and how many pages there are. Its
 * tables and indexes are B-trees: the schema, which starts on page 1, names each one's
 * first (root) page, an inner page names its children, and a table's pages hold its rows
 * by number (rowid), each child holding only rows numbered above the cell before it and
 * up to its own cell's key. So once a page is in place, what each page it names must be
 * is known: a table page whose rows lie between two numbers, an index page, an overflow
 * page that carries a long row on, a page of the free list.
 *
 * The space is read once. Every database header and every page that looks like a table
 * page is noted, the page by its first and last row numbers. Each database is then laid
 * out from its header: the piece it starts in runs on until a page isn't what its parent
 * says it must be. The piece that carries it on is looked for by the rows the pages after
 * the break must hold, among the table pages noted, and next to the piece before (for
 * pages no row number points to, such as an index's). It is taken where its pages are
 * what the database says they must be, more of them than anywhere else. A piece that
 * can't be found is left blank, and the database comes back in part. Joins rest on pages
 * agreeing with their parents and on block alignment, not on a checksum: likely.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define _FILE_OFFSET_BITS 64
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "rebuild_int.h"

#ifdef SALVOR_REBUILD_DEBUG
#include <stdio.h>
#define DBG(...) fprintf(stderr, __VA_ARGS__)
#else
#define DBG(...) do { } while(0)
#endif

/* Databases rebuilt up to this size: one is held whole in memory while it is laid out. */
#define SQ_MAX_SIZE (256ull << 20)
/* Table pages noted while the space is read (24 bytes each), and blocks that may be
   overflow pages (16 bytes each). */
#define SQ_PAGES_MAX (4u << 20)
#define SQ_NEXTS_MAX (4u << 20)
/* An overflow page names the next one of its chain: page numbers up to this are noted. */
#define SQ_NEXT_MAX (1u << 22)
/* Pages after a break whose rows are looked up. */
#define SQ_LOOKAHEAD 64
/* Places tried for one looked-up page, the nearest first; for a root page, whose rows
   could be any, more. */
#define SQ_PER_PAGE 32
#define SQ_PER_ROOT 512
/* Blocks either side of the end of the piece before that are tried too. */
#define SQ_NEAR 64
/* How much of a piece is read to try it. */
#define SQ_TRY_BYTES (4u << 20)
/* Places tried for one database (and as many again for each block of it), and pages
   checked while it is laid out. */
#define SQ_TRIES 20000u
#define SQ_TRIES_PER_UNIT 64u
#define SQ_WORK (1ull << 26)

/* What a page must be. */
enum { K_NONE = 0, K_TABLE, K_INDEX, K_ANY, K_OVERFLOW, K_TRUNK, K_FREE, K_PTRMAP };
/* How a page checked out (weak: an overflow page, of which only the next page's number
   could be checked, and it isn't the page after it). */
enum { S_UNSEEN = 0, S_OK, S_WEAK, S_BAD };

typedef struct
{
  uint64_t at;
  uint32_t page_size;
  uint32_t pages;
} sq_head_t;

/* A page that looks like a table page, by its first and last row numbers (or an index
   page, by its first and last keys); an inner page's first cell names its child, the page
   whose last row is the cell's key. */
typedef struct
{
  uint64_t at;
  int64_t first;
  int64_t last;
  uint32_t child;           /* 0 on a leaf */
} sq_page_t;

/* A block that may be an overflow page: its first four bytes, the page after it in its
   chain. */
typedef struct
{
  uint64_t at;
  uint32_t next;
} sq_next_t;

/* Space taken by a database already rebuilt: [start, end). */
typedef struct
{
  uint64_t start;
  uint64_t end;
} sq_claim_t;

/* A table or index the schema names: its root page, its name and its table's (as
   numbers), and (counted while the database is walked) its rows. */
typedef struct
{
  uint32_t root;
  int index;
  int partial;
  uint64_t name;
  uint64_t table;
} sq_tree_t;

/* A piece of the database being laid out: len units from unit, on the disk at disk. */
typedef struct
{
  uint64_t disk;
  uint32_t unit;
  uint32_t len;
} sq_run_t;

struct sqlite_ctx
{
  reader_t disk;
  const rebuild_range_t *ranges;
  unsigned int range_count;
  unsigned int block;
  uint64_t origin;
  uint64_t scanned_to;
  sq_head_t *heads;
  size_t head_count;
  size_t head_room;
  sq_page_t *pages;
  size_t page_count;
  size_t page_room;
  sq_page_t *ipages;        /* pages that look like index pages, by their first and last keys */
  size_t ipage_count;
  size_t ipage_room;
  sq_next_t *nexts;
  size_t next_count;
  size_t next_room;
  sq_next_t *trunks;        /* blocks that may be free-list trunk pages, by how many they list */
  size_t trunk_count;
  size_t trunk_room;
  sq_claim_t *claims;
  size_t claim_count;
  size_t claim_room;
  unsigned char *buf;       /* 64 KiB: a page cut by a chunk's end, read whole */
  int full;                 /* more table pages than SQ_PAGES_MAX: the rest weren't noted */
  int nexts_full;           /* the same for blocks that may be overflow pages */
  int no_memory;
};

/* One database while it is laid out. Its bytes are counted in units of a block; page k
   is bytes (k-1)*P to k*P. */
typedef struct
{
  sqlite_ctx_t *sc;
  uint64_t head;
  uint32_t P;               /* page size */
  uint32_t usable;          /* of each page, without the bytes reserved at its end */
  uint32_t N;               /* pages */
  uint64_t size;
  uint32_t B;               /* block */
  uint32_t units;
  uint64_t *pos;            /* each unit's place on the disk + 1; 0 while it has none */
  unsigned char *img;       /* the database as laid out so far */
  sq_run_t *runs;           /* its pieces, by place on the disk */
  size_t run_count;
  size_t run_room;
  /* what each page must be, from its parent */
  uint8_t *kind;
  uint8_t *state;
  uint8_t *tolerated;       /* wrong, but in a block with pages that are right: kept */
  uint8_t *strength;        /* how a page checked out (check_page's answer) */
  uint32_t *root;           /* the root of its tree (1: the schema) */
  int64_t *lo;              /* a table page: its rows numbered above lo, up to hi */
  int64_t *hi;
  uint32_t *more;           /* an overflow page: the bytes of the row still to come */
  uint32_t *stack;          /* pages to walk: a heap, the lowest-numbered first */
  size_t stack_count;
  sq_tree_t *trees;         /* the schema's tables and indexes */
  size_t tree_count;
  size_t tree_room;
  uint64_t *cells;          /* by root page: the rows its tree holds, as walked */
  uint64_t *rowids;         /* and a sum over their row numbers, each mixed */
  uint8_t *unread;          /* an index some of whose row numbers lie on overflow pages */
  sq_run_t *rejected;       /* units taken back where a page in them was wrong (len unused) */
  size_t rejected_count;
  size_t rejected_room;
  uint32_t *tried;          /* a gap at this unit was last looked into with this many pages known, */
  uint32_t *tried_end;      /* up to this unit, */
  uint64_t *tried_after;    /* laid out here (its pos) */
  uint32_t known;           /* pages whose kind is known */
  uint32_t bad;             /* the first page that isn't what it must be, or 0 */
  unsigned char *page;      /* one page, put together from its units */
  unsigned char *page2;     /* and one it names */
  unsigned char *try_buf;   /* units read to try a place */
  uint32_t try_units;
  uint32_t break_at;         /* while a place is tried: the first unit a page tried before it says can't follow on */
  struct sq_take *found;    /* places to try for one page */
  uint64_t work;
  unsigned int tries;
  unsigned int max_tries;
  int no_memory;
} sq_db_t;

static unsigned int be16(const unsigned char *p)
{
  return (unsigned int)p[0] << 8 | p[1];
}

static uint32_t be32(const unsigned char *p)
{
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* SQLite's variable-length integer at p, not reading at or past end: its length, or 0. */
static unsigned int varint(const unsigned char *p, const unsigned char *end, uint64_t *v)
{
  uint64_t x = 0;
  unsigned int i;
  for(i = 0; i < 8; i++)
  {
    if(p + i >= end)
      return 0;
    x = x << 7 | (p[i] & 0x7f);
    if(!(p[i] & 0x80))
    {
      *v = x;
      return i + 1;
    }
  }
  if(p + 8 >= end)
    return 0;
  *v = x << 8 | p[8];
  return 9;
}

/* The bytes a column of a record takes, from its serial type; -1 for the two reserved ones. */
static int64_t serial_size(const uint64_t t)
{
  static const unsigned char fixed[12] = { 0, 1, 2, 3, 4, 6, 8, 8, 0, 0, 0, 0 };
  if(t == 10 || t == 11)
    return -1;
  if(t < 12)
    return fixed[t];
  return (int64_t)((t - 12) / 2);
}

/* A key that orders the first column of the record at r (not read at or past end) as
   SQLite orders values by default: nulls, then numbers by value, then text, then blobs,
   both by their bytes (the first seven: values that differ only further on get the same
   key). Its kind is in the top bits, so it is never negative. 0 when there's no record. */
static int record_key(const unsigned char *r, const unsigned char *end, int64_t *key)
{
  uint64_t hs;
  uint64_t t;
  const unsigned char *body;
  const unsigned int l = varint(r, end, &hs);
  unsigned int i;
  if(l == 0 || hs <= l || hs > (uint64_t)(end - r) || varint(r + l, r + hs, &t) == 0 || t == 10 || t == 11)
    return 0;
  body = r + hs;
  if(t == 0)
  {
    *key = 0;
    return 1;
  }
  if(t <= 9)
  {
    static const unsigned char sizes[8] = { 0, 1, 2, 3, 4, 6, 8, 8 };
    uint64_t bits = 0;
    double d;
    if(body + sizes[t < 8 ? t : 0] > end)
      return 0;
    for(i = 0; i < (t < 8 ? sizes[t] : 0u); i++)
      bits = bits << 8 | body[i];
    if(t == 7)
    {
      memcpy(&d, &bits, sizeof(d));
      if(d != d)
        return 0;
    }
    else if(t >= 8)
      d = t == 9 ? 1.0 : 0.0;
    else
    {
      const unsigned int shift = 64 - 8 * sizes[t];
      d = (double)((int64_t)(bits << shift) >> shift);
    }
    memcpy(&bits, &d, sizeof(bits));
    bits = bits >> 63 ? ~bits : bits | 1ull << 63;
    *key = (int64_t)(1ull << 60 | bits >> 4);
    return 1;
  }
  {
    const uint64_t n = (t - 12) / 2;
    uint64_t k = (t & 1 ? 2ull : 3ull) << 60;
    for(i = 0; i < 7 && i < n && body + i < end; i++)
      k |= (uint64_t)body[i] << (52 - 8 * i);
    *key = (int64_t)k;
    return 1;
  }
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

static uint32_t res_of(const sqlite_ctx_t *sc, const uint64_t x)
{
  return (uint32_t)mod_of((int64_t)(x - sc->origin), sc->block);
}

static int stopping(const rebuild_out_t *out)
{
  return out != NULL && out->stop != NULL && out->stop(out->ctx);
}

/* ---- noting headers and table pages while the space is read ------------------------ */

/* A database header at h (100 bytes): its page size and page count, 1 when it is one
   whose page count can be trusted (SQLite 3.7.0 and later keep it with the change
   counter beside it). */
static int head_ok(const unsigned char *h, uint32_t *page_size, uint32_t *pages)
{
  unsigned int ps;
  unsigned int i;
  if(memcmp(h, "SQLite format 3", 16) != 0)
    return 0;
  ps = be16(h + 16);
  if(ps == 1)
    ps = 65536;
  if(ps < 512 || (ps & (ps - 1)) != 0)
    return 0;
  if((h[18] != 1 && h[18] != 2) || (h[19] != 1 && h[19] != 2) || ps - h[20] < 480)
    return 0;
  if(h[21] != 64 || h[22] != 32 || h[23] != 32 || be32(h + 44) > 4 || be32(h + 56) > 3)
    return 0;
  for(i = 72; i < 92; i++)
    if(h[i] != 0)
      return 0;
  if(be32(h + 28) == 0 || be32(h + 24) != be32(h + 92))
    return 0;
  *page_size = ps;
  *pages = be32(h + 28);
  return 1;
}

/* The first and last row numbers on what looks like a table page at q (avail bytes of
   it, up to 64 KiB): 1 when it is one, 0 when not, 2 when more of it is needed. Its size
   isn't known here, so its cells may lie anywhere in 64 KiB. */
static int table_keys(const unsigned char *q, const size_t avail, int64_t *first, int64_t *last, uint32_t *child)
{
  const unsigned int t = q[0];
  const unsigned int hl = t == 5 ? 12 : 8;
  unsigned int n;
  unsigned int content;
  unsigned int free_at;
  unsigned int i;
  uint64_t key[2];
  if(t != 5 && t != 13)
    return 0;
  *child = 0;
  if(avail < hl)
    return 2;
  n = be16(q + 3);
  content = be16(q + 5);
  if(content == 0)
    content = 65536;
  free_at = be16(q + 1);
  if(n == 0 || q[7] > 60 || hl + 2 * n > content || (free_at != 0 && free_at < content))
    return 0;
  if(t == 5 && be32(q + 8) < 2)
    return 0;
  if(hl + 2 * n > avail)
    return 2;
  for(i = 0; i < n; i++)
    if(be16(q + hl + 2 * i) < content)
      return 0;
  for(i = 0; i < 2; i++)
  {
    const unsigned int off = be16(q + hl + 2 * (i == 0 ? 0 : n - 1));
    const unsigned char *c = q + off;
    const unsigned char *end = q + avail;
    uint64_t v;
    unsigned int l;
    if((size_t)off + 4 + 9 + 9 > avail)
      return avail < 65536 ? 2 : 0;
    if(t == 5)
    {
      if(be32(c) < 2)
        return 0;
      if(i == 0)
        *child = be32(c);
      c += 4;
    }
    else
    {
      l = varint(c, end, &v);
      if(l == 0)
        return 0;
      c += l;
    }
    if(varint(c, end, &key[i]) == 0)
      return 0;
  }
  *first = (int64_t)key[0];
  *last = (int64_t)key[1];
  if(n > 1 ? *first >= *last : *first != *last)
    return 0;
  return 1;
}

/* The keys of the first and last records on what looks like an index page at q (avail
   bytes of it): 1 when it is one, 0 when not, 2 when more of it is needed. */
static int index_keys(const unsigned char *q, const size_t avail, int64_t *first, int64_t *last, uint32_t *child)
{
  const unsigned int t = q[0];
  const unsigned int hl = t == 2 ? 12 : 8;
  unsigned int n;
  unsigned int content;
  unsigned int free_at;
  unsigned int i;
  int64_t key[2];
  if(t != 2 && t != 10)
    return 0;
  *child = 0;
  if(avail < hl)
    return 2;
  n = be16(q + 3);
  content = be16(q + 5);
  if(content == 0)
    content = 65536;
  free_at = be16(q + 1);
  if(n == 0 || q[7] > 60 || hl + 2 * n > content || (free_at != 0 && free_at < content))
    return 0;
  if(t == 2 && be32(q + 8) < 2)
    return 0;
  if(hl + 2 * n > avail)
    return 2;
  for(i = 0; i < n; i++)
    if(be16(q + hl + 2 * i) < content)
      return 0;
  for(i = 0; i < 2; i++)
  {
    const unsigned int off = be16(q + hl + 2 * (i == 0 ? 0 : n - 1));
    const unsigned char *c = q + off;
    uint64_t payload;
    unsigned int l;
    if((size_t)off + 4 + 9 + 32 > avail)
      return avail < 65536 ? 2 : 0;
    if(t == 2)
    {
      if(be32(c) < 2)
        return 0;
      if(i == 0)
        *child = be32(c);
      c += 4;
    }
    l = varint(c, q + avail, &payload);
    if(l == 0 || payload == 0 || !record_key(c + l, q + avail, &key[i]))
      return 0;
  }
  if(key[0] > key[1])
    return 0;
  *first = key[0];
  *last = key[1];
  return 1;
}

static void note_head(sqlite_ctx_t *sc, const unsigned char *h, const uint64_t at)
{
  uint32_t ps;
  uint32_t pages;
  if(!head_ok(h, &ps, &pages))
    return;
  if(grow((void **)&sc->heads, &sc->head_room, sc->head_count, sizeof(sq_head_t)) < 0)
  {
    sc->no_memory = 1;
    return;
  }
  sc->heads[sc->head_count].at = at;
  sc->heads[sc->head_count].page_size = ps;
  sc->heads[sc->head_count].pages = pages;
  sc->head_count++;
  DBG("sqlite: header at %llu, %u pages of %u\n", (unsigned long long)at, pages, ps);
}

static void note_page(sqlite_ctx_t *sc, const int index, const int64_t first, const int64_t last, const uint32_t child,
    const uint64_t at)
{
  sq_page_t **pages = index ? &sc->ipages : &sc->pages;
  size_t *count = index ? &sc->ipage_count : &sc->page_count;
  size_t *room = index ? &sc->ipage_room : &sc->page_room;
  if(*count >= SQ_PAGES_MAX)
  {
    sc->full = 1;
    return;
  }
  if(grow((void **)pages, room, *count, sizeof(sq_page_t)) < 0)
  {
    sc->no_memory = 1;
    return;
  }
  (*pages)[*count].at = at;
  (*pages)[*count].first = first;
  (*pages)[*count].last = last;
  (*pages)[*count].child = child;
  (*count)++;
}

static void note_next(sqlite_ctx_t *sc, const int trunk, const uint32_t next, const uint64_t at)
{
  sq_next_t **v = trunk ? &sc->trunks : &sc->nexts;
  size_t *count = trunk ? &sc->trunk_count : &sc->next_count;
  size_t *room = trunk ? &sc->trunk_room : &sc->next_room;
  if(*count >= SQ_NEXTS_MAX)
  {
    sc->nexts_full = 1;
    return;
  }
  if(grow((void **)v, room, *count, sizeof(sq_next_t)) < 0)
  {
    sc->no_memory = 1;
    return;
  }
  (*v)[*count].at = at;
  (*v)[*count].next = next;
  (*count)++;
}

/* Whether the block at q (avail bytes of it) looks like a free-list trunk page: the next
   trunk's number (or 0), how many free pages it lists, then their numbers. That many,
   or 0. */
static uint32_t trunk_leaves(const unsigned char *q, const size_t avail)
{
  const uint32_t n = be32(q + 4);
  uint32_t i;
  if(avail < 16 || be32(q) >= SQ_NEXT_MAX || n < 2 || n > 16382 || 8 + (size_t)4 * n > avail)
    return 0;
  for(i = 0; i < n; i++)
  {
    const uint32_t leaf = be32(q + 8 + 4 * i);
    if(leaf < 2 || leaf >= SQ_NEXT_MAX)
      return 0;
  }
  return n;
}

void sqlite_chunk(void *ctx, const unsigned char *p, const size_t n, const uint64_t offset, const uint64_t range_end)
{
  sqlite_ctx_t *sc = (sqlite_ctx_t *)ctx;
  uint64_t at;
  if(sc->no_memory)
    return;
  /* pages start every 512 bytes from where blocks are counted */
  at = offset < sc->scanned_to ? sc->scanned_to : offset;
  at += mod_of((int64_t)(sc->origin - at), 512);
  for(; at < offset + n && at < range_end && !sc->no_memory; at += 512)
  {
    const unsigned char *q = p + (at - offset);
    size_t avail = (size_t)(offset + n - at);
    int64_t first;
    int64_t last;
    uint32_t child = 0;
    if(at + avail > range_end)
      avail = (size_t)(range_end - at);
    if(q[0] == 0 && avail >= 4 && res_of(sc, at) == 0)
    {
      /* an overflow page starts with the number of the next one in its chain, a trunk
         page of the free list with the next trunk's and a count */
      const uint32_t next = be32(q);
      const uint32_t leaves = trunk_leaves(q, avail);
      if(leaves > 0)
        note_next(sc, 1, leaves, at);
      else if(next >= 3 && next < SQ_NEXT_MAX)
        note_next(sc, 0, next, at);
    }
    else if(q[0] == 'S' && res_of(sc, at) == 0)
    {
      if(avail < 100)
      {
        if(range_end - at < 100 || read_at(&sc->disk, sc->buf, 100, at) != 100)
          continue;
        q = sc->buf;
      }
      note_head(sc, q, at);
    }
    else if(q[0] == 5 || q[0] == 13 || q[0] == 2 || q[0] == 10)
    {
      const int index = q[0] == 2 || q[0] == 10;
      int r = index ? index_keys(q, avail, &first, &last, &child) : table_keys(q, avail, &first, &last, &child);
      if(r == 2)
      {
        /* cut by the chunk's end: read whole */
        const size_t want = range_end - at < 65536 ? (size_t)(range_end - at) : 65536;
        const int got = read_at(&sc->disk, sc->buf, (unsigned int)want, at);
        if(got <= 0)
          r = 0;
        else
          r = index ? index_keys(sc->buf, (size_t)got, &first, &last, &child)
            : table_keys(sc->buf, (size_t)got, &first, &last, &child);
        if(r == 2)
          r = 0;
      }
      if(r == 1)
        note_page(sc, index, first, last, child, at);
    }
  }
  if(offset + n > sc->scanned_to)
    sc->scanned_to = offset + n;
}

/* ---- where a database may lie ------------------------------------------------------ */

static const rebuild_range_t *range_of(const sqlite_ctx_t *sc, const uint64_t x)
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

static int claimed(const sqlite_ctx_t *sc, const uint64_t start, const uint64_t end)
{
  size_t a = 0;
  size_t b = sc->claim_count;
  while(a < b)
  {
    const size_t m = a + (b - a) / 2;
    if(sc->claims[m].end <= start)
      a = m + 1;
    else
      b = m;
  }
  return a < sc->claim_count && sc->claims[a].start < end;
}

static int claim(sqlite_ctx_t *sc, const uint64_t start, const uint64_t end)
{
  size_t a = 0;
  size_t b = sc->claim_count;
  if(grow((void **)&sc->claims, &sc->claim_room, sc->claim_count, sizeof(sq_claim_t)) < 0)
    return -1;
  while(a < b)
  {
    const size_t m = a + (b - a) / 2;
    if(sc->claims[m].start < start)
      a = m + 1;
    else
      b = m;
  }
  memmove(&sc->claims[a + 1], &sc->claims[a], (sc->claim_count - a) * sizeof(sq_claim_t));
  sc->claims[a].start = start;
  sc->claims[a].end = end;
  sc->claim_count++;
  return 0;
}

/* The piece of this database that holds disk byte x, or NULL. */
static sq_run_t *run_at_disk(const sq_db_t *db, const uint64_t x)
{
  size_t a = 0;
  size_t b = db->run_count;
  while(a < b)
  {
    const size_t m = a + (b - a) / 2;
    if(db->runs[m].disk + (uint64_t)db->runs[m].len * db->B <= x)
      a = m + 1;
    else
      b = m;
  }
  return a < db->run_count && db->runs[a].disk <= x ? &db->runs[a] : NULL;
}

/* Whether the block at d (on the disk) can hold a unit of this database: inside the
   space searched, and not taken by it or by another database. */
static int usable_unit(const sq_db_t *db, const uint64_t d)
{
  const rebuild_range_t *r;
  if(d < db->sc->origin || res_of(db->sc, d) != 0)
    return 0;
  r = range_of(db->sc, d);
  if(r == NULL || r->end + 1 < d + db->B)
    return 0;
  return !claimed(db->sc, d, d + db->B) && run_at_disk(db, d) == NULL;
}

/* The unit after u that is laid out already, or units. */
static uint32_t next_placed(const sq_db_t *db, uint32_t u)
{
  while(u < db->units && db->pos[u] == 0)
    u++;
  return u;
}

static uint32_t unit_bytes(const sq_db_t *db, const uint32_t u)
{
  return u + 1 < db->units ? db->B : (uint32_t)(db->size - (uint64_t)u * db->B);
}

static uint32_t first_unit(const sq_db_t *db, const uint32_t k)
{
  return (uint32_t)((uint64_t)(k - 1) * db->P / db->B);
}

static uint32_t last_unit(const sq_db_t *db, const uint32_t k)
{
  return (uint32_t)(((uint64_t)k * db->P - 1) / db->B);
}

/* Places units [u, u+n) at disk d (on), their bytes read into the image. A piece that
   carries on another without a break, either way, joins it. */
static int place(sq_db_t *db, const uint32_t u, const uint64_t d, const uint32_t n)
{
  uint32_t i;
  size_t a = 0;
  size_t b = db->run_count;
  sq_run_t *prev;
  for(i = 0; i < n; i++)
  {
    const uint32_t bytes = unit_bytes(db, u + i);
    const uint64_t at = d + (uint64_t)i * db->B;
    db->pos[u + i] = at + 1;
    if(read_at(&db->sc->disk, db->img + (uint64_t)(u + i) * db->B, bytes, at) != (int)bytes)
      memset(db->img + (uint64_t)(u + i) * db->B, 0, bytes);
  }
  while(a < b)
  {
    const size_t m = a + (b - a) / 2;
    if(db->runs[m].disk < d)
      a = m + 1;
    else
      b = m;
  }
  /* runs[a] is the first piece after it on the disk */
  prev = a > 0 ? &db->runs[a - 1] : NULL;
  if(prev != NULL && prev->unit + prev->len == u && prev->disk + (uint64_t)prev->len * db->B == d)
  {
    prev->len += n;
    if(a < db->run_count && db->runs[a].unit == u + n && db->runs[a].disk == d + (uint64_t)n * db->B)
    {
      prev->len += db->runs[a].len;
      memmove(&db->runs[a], &db->runs[a + 1], (db->run_count - a - 1) * sizeof(sq_run_t));
      db->run_count--;
    }
    return 0;
  }
  if(a < db->run_count && db->runs[a].unit == u + n && db->runs[a].disk == d + (uint64_t)n * db->B)
  {
    db->runs[a].unit = u;
    db->runs[a].disk = d;
    db->runs[a].len += n;
    return 0;
  }
  if(grow((void **)&db->runs, &db->run_room, db->run_count, sizeof(sq_run_t)) < 0)
    return -1;
  memmove(&db->runs[a + 1], &db->runs[a], (db->run_count - a) * sizeof(sq_run_t));
  db->runs[a].disk = d;
  db->runs[a].unit = u;
  db->runs[a].len = n;
  db->run_count++;
  return 0;
}

/* Takes the piece holding unit c back from c to its end: c, where it was, is wrong. */
static void cut(sq_db_t *db, const uint32_t c)
{
  sq_run_t *r = run_at_disk(db, db->pos[c] - 1);
  uint32_t u;
  if(r == NULL)
    return;
  if(grow((void **)&db->rejected, &db->rejected_room, db->rejected_count, sizeof(sq_run_t)) < 0)
    db->no_memory = 1;
  else
  {
    db->rejected[db->rejected_count].unit = c;
    db->rejected[db->rejected_count].disk = db->pos[c] - 1;
    db->rejected[db->rejected_count].len = 0;
    db->rejected_count++;
  }
  for(u = c; u < r->unit + r->len; u++)
    db->pos[u] = 0;
  r->len = c - r->unit;
  if(r->len == 0)
  {
    const size_t i = (size_t)(r - db->runs);
    memmove(&db->runs[i], &db->runs[i + 1], (db->run_count - i - 1) * sizeof(sq_run_t));
    db->run_count--;
  }
}

/* ---- checking a page against what it must be --------------------------------------- */

/* How much of a row's payload of size n lies on its page (SQLite's rule), for a table's
   leaf (table) or an index's page. */
static uint32_t local_size(const sq_db_t *db, const uint64_t n, const int table)
{
  const uint64_t u = db->usable;
  const uint64_t x = table ? u - 35 : (u - 12) * 64 / 255 - 23;
  const uint64_t m = (u - 12) * 32 / 255 - 23;
  uint64_t k;
  if(n <= x)
    return (uint32_t)n;
  k = m + (n - m) % (u - 4);
  return (uint32_t)(k <= x ? k : m);
}

/* Puts page k on the pages to walk. */
static void push(sq_db_t *db, const uint32_t k)
{
  size_t i = db->stack_count++;
  while(i > 0 && db->stack[(i - 1) / 2] > k)
  {
    db->stack[i] = db->stack[(i - 1) / 2];
    i = (i - 1) / 2;
  }
  db->stack[i] = k;
}

/* Takes the lowest-numbered page off the pages to walk. */
static uint32_t pop(sq_db_t *db)
{
  const uint32_t top = db->stack[0];
  const uint32_t last = db->stack[--db->stack_count];
  size_t i = 0;
  for(;;)
  {
    size_t c = 2 * i + 1;
    if(c >= db->stack_count)
      break;
    if(c + 1 < db->stack_count && db->stack[c + 1] < db->stack[c])
      c++;
    if(db->stack[c] >= last)
      break;
    db->stack[i] = db->stack[c];
    i = c;
  }
  if(db->stack_count > 0)
    db->stack[i] = last;
  return top;
}

/* Notes what page k must be. -1 when it can't be: not a page of this database, or
   already named by another page. */
static int expect(sq_db_t *db, const uint32_t k, const unsigned int kind, const uint32_t root, const int64_t lo,
    const int64_t hi, const uint32_t more)
{
  if(k < 2 || k > db->N || db->kind[k] != K_NONE)
    return -1;
  db->kind[k] = (uint8_t)kind;
  db->root[k] = root;
  db->lo[k] = lo;
  db->hi[k] = hi;
  db->more[k] = more;
  db->known++;
  push(db, k);
  return 0;
}

/* A schema row: a table or an index, whose root page is then known. */
/* A name from the schema, as a number to match it by. */
static uint64_t name_hash(const unsigned char *t, const uint64_t n)
{
  uint64_t h = 1469598103934665603ull;
  uint64_t i;
  for(i = 0; i < n; i++)
  {
    const unsigned char c = t[i] >= 'A' && t[i] <= 'Z' ? (unsigned char)(t[i] + 32) : t[i];
    h = (h ^ c) * 1099511628211ull;
  }
  return h;
}

/* Whether the text t (n bytes) holds word w, case aside. */
static int holds(const unsigned char *t, const uint64_t n, const char *w)
{
  const size_t wl = strlen(w);
  uint64_t i;
  size_t j;
  for(i = 0; i + wl <= n; i++)
  {
    for(j = 0; j < wl; j++)
    {
      const unsigned char c = t[i + j] >= 'a' && t[i + j] <= 'z' ? (unsigned char)(t[i + j] - 32) : t[i + j];
      if(c != (unsigned char)w[j])
        break;
    }
    if(j == wl)
      return 1;
  }
  return 0;
}

/* A schema row: a table or an index, whose root page is then known. */
static void schema_row(sq_db_t *db, const unsigned char *r, const uint32_t local)
{
  const unsigned char *end = r + local;
  uint64_t hs;
  uint64_t types[5];
  uint64_t at[5];
  unsigned int l = varint(r, end, &hs);
  unsigned int i;
  int64_t root = 0;
  const unsigned char *h;
  int index;
  if(l == 0 || hs > local)
    return;
  h = r + l;
  for(i = 0; i < 5; i++)
  {
    l = varint(h, r + hs, &types[i]);
    if(l == 0)
      return;
    h += l;
  }
  at[0] = hs;
  for(i = 0; i < 4; i++)
  {
    const int64_t sz = serial_size(types[i]);
    if(sz < 0)
      return;
    at[i + 1] = at[i] + (uint64_t)sz;
  }
  if(types[3] >= 1 && types[3] <= 6)
  {
    const unsigned int sizes[7] = { 0, 1, 2, 3, 4, 6, 8 };
    const unsigned int n = sizes[types[3]];
    uint64_t v = 0;
    if(at[3] + n > local)
      return;
    for(i = 0; i < n; i++)
      v = v << 8 | r[at[3] + i];
    root = (int64_t)(v << (64 - 8 * n)) >> (64 - 8 * n);
  }
  else if(types[3] == 9)
    root = 1;
  else
    return;
  if(root < 2 || root > (int64_t)db->N || types[0] != 13 + 2 * 5 || at[0] + 5 > local)
    return;
  /* "index": an index's tree; "table": a table's (WITHOUT ROWID, an index-like one) */
  if(memcmp(r + at[0], "index", 5) == 0)
    index = 1;
  else if(memcmp(r + at[0], "table", 5) == 0)
    index = 0;
  else
    return;
  if(grow((void **)&db->trees, &db->tree_room, db->tree_count, sizeof(sq_tree_t)) == 0
      && types[1] >= 13 && (types[1] & 1) && types[2] >= 13 && (types[2] & 1)
      && at[1] + serial_size(types[1]) <= local && at[2] + serial_size(types[2]) <= local)
  {
    sq_tree_t *t = &db->trees[db->tree_count++];
    const uint64_t sql = types[4] >= 13 && (types[4] & 1) ? (uint64_t)serial_size(types[4]) : 0;
    const uint64_t sql_here = at[4] + sql <= local ? sql : (at[4] < local ? local - at[4] : 0);
    t->root = (uint32_t)root;
    t->index = index;
    t->name = name_hash(r + at[1], (uint64_t)serial_size(types[1]));
    t->table = name_hash(r + at[2], (uint64_t)serial_size(types[2]));
    /* a partial index holds only some of its table's rows */
    t->partial = index && holds(r + at[4], sql_here, " WHERE ");
  }
  expect(db, (uint32_t)root, index ? K_INDEX : K_ANY, (uint32_t)root, INT64_MIN, INT64_MAX, 0);
}

/* Whether a record's header (at r, local bytes of a payload of size n) adds up to n. */
static int record_ok(const unsigned char *r, const uint32_t local, const uint64_t n)
{
  uint64_t hs;
  uint64_t total;
  const unsigned char *h;
  unsigned int l = varint(r, r + local, &hs);
  if(l == 0 || hs < l || hs > n)
    return 0;
  if(hs > local)
    return 1;
  total = hs;
  for(h = r + l; h < r + hs;)
  {
    uint64_t t;
    int64_t s;
    l = varint(h, r + hs, &t);
    if(l == 0)
      return 0;
    s = serial_size(t);
    if(s < 0)
      return 0;
    total += (uint64_t)s;
    h += l;
  }
  return total == n;
}

/* The key of cell i's record on an index page (one already checked), 0 if none. */
static int index_cell_key(const sq_db_t *db, const unsigned char *p, const unsigned int off0, const unsigned int hl,
    const unsigned int i, const int interior, int64_t *key)
{
  const unsigned char *q = p + be16(p + off0 + hl + 2 * i) + (interior ? 4 : 0);
  const unsigned char *end = p + db->usable;
  uint64_t payload = 0;
  const unsigned int l = varint(q, end, &payload);
  uint32_t local;
  if(l == 0)
    return 0;
  local = local_size(db, payload, 0);
  if(q + l + local > end)
    return 0;
  return record_key(q + l, q + l + local, key);
}

/* The first row number on a table leaf (one already checked). */
static int64_t first_key(const unsigned char *p)
{
  const unsigned char *q = p + be16(p + 8);
  uint64_t v = 0;
  q += varint(q, q + 9, &v);
  varint(q, q + 9, &v);
  return (int64_t)v;
}

/* Whether page k can be named by a page being checked: one of this database that no
   other page names. */
static int free_page(const sq_db_t *db, const uint32_t k, const uint32_t self)
{
  return k >= 2 && k <= db->N && k != self && db->kind[k] == K_NONE;
}

/* Page k (its bytes p) against what it must be: -1 wrong, 0 nothing to check, 1 it is
   what it must be, 2 so are its row numbers, 3 its last row is the one its parent names,
   4 and its first follows on from the page before. walk: note what the pages it names must be;
   else they must be pages nothing names yet. */
static int check_page(sq_db_t *db, const uint32_t k, const unsigned char *p, const int walk)
{
  const uint32_t usable = db->usable;
  const unsigned int off0 = k == 1 ? 100 : 0;
  const unsigned int kind = db->kind[k];
  unsigned int t;
  unsigned int hl;
  unsigned int n;
  unsigned int content;
  unsigned int fb;
  unsigned int prev;
  unsigned int count;
  unsigned int i;
  int interior;
  int table;
  int64_t last;
  if(kind == K_OVERFLOW)
  {
    const uint32_t next = be32(p);
    if(db->more[k] > usable - 4)
    {
      if(next < 2 || next > db->N || next == k || (!walk && !free_page(db, next, k)))
        return -1;
      if(walk && expect(db, next, K_OVERFLOW, db->root[k], 0, 0, db->more[k] - (usable - 4)) < 0)
        return -1;
      /* a chain that runs on page by page, as SQLite lays out a new one */
      return next == k + 1 ? 2 : 1;
    }
    if(next != 0)
      return -1;
    /* the last page of a chain: the rest of a row, not zeros; SQLite keeps so much of a
       row on its page that its overflow pages come out full, and a new last page that
       doesn't is zeros after the row's end */
    {
      const uint32_t end = 4 + db->more[k];
      uint32_t j;
      int some = 0;
      for(j = 4; j < end && !some; j++)
        some = p[j] != 0;
      if(!some)
        return 1;
      for(j = end; j < usable; j++)
        if(p[j] != 0)
          return 1;
      return 2;
    }
  }
  if(kind == K_TRUNK)
  {
    const uint32_t next = be32(p);
    const uint32_t leaves = be32(p + 4);
    if(leaves > usable / 4 - 2 || (next != 0 && (next < 2 || next > db->N || next == k)))
      return -1;
    if(!walk && next != 0 && !free_page(db, next, k))
      return -1;
    for(i = 0; i < leaves; i++)
    {
      const uint32_t leaf = be32(p + 8 + 4 * i);
      if(leaf < 2 || leaf > db->N || leaf == k || (!walk && !free_page(db, leaf, k)))
        return -1;
    }
    if(walk)
    {
      for(i = 0; i < leaves; i++)
        if(expect(db, be32(p + 8 + 4 * i), K_FREE, 0, 0, 0, 0) < 0)
          return -1;
      if(next != 0 && expect(db, next, K_TRUNK, 0, 0, 0, 0) < 0)
        return -1;
    }
    return leaves >= 2 ? 2 : 1;
  }
  if(kind == K_PTRMAP)
  {
    /* what each page after it is (a root, free, overflow, in a tree) and the page that
       names it */
    const uint32_t per = usable / 5;
    for(i = 0; i < per && k + 1 + i <= db->N; i++)
    {
      const unsigned int what = p[5 * i];
      const uint32_t parent = be32(p + 5 * i + 1);
      if(what < 1 || what > 5 || parent > db->N || ((what == 1 || what == 2) != (parent == 0)))
        return -1;
    }
    return 2;
  }
  if(kind != K_TABLE && kind != K_INDEX && kind != K_ANY)
    return 0;
  t = p[off0];
  if(t != 2 && t != 5 && t != 10 && t != 13)
    return -1;
  interior = t == 2 || t == 5;
  table = t == 5 || t == 13;
  if((kind == K_TABLE && !table) || (kind == K_INDEX && table))
    return -1;
  hl = interior ? 12 : 8;
  n = be16(p + off0 + 3);
  content = be16(p + off0 + 5);
  if(content == 0)
    content = 65536;
  if(off0 + hl + 2 * n > content || content > usable || p[off0 + 7] > 60)
    return -1;
  /* the free blocks inside the cells' area, in order */
  for(fb = be16(p + off0 + 1), prev = 0, count = 0; fb != 0; fb = be16(p + fb))
  {
    if(fb < content || fb <= prev || fb + 4 > usable || be16(p + fb + 2) < 4 || fb + be16(p + fb + 2) > usable
        || ++count > usable / 4)
      return -1;
    prev = fb;
  }
  if(interior)
  {
    const uint32_t right = be32(p + off0 + 8);
    if(right < 2 || right > db->N || right == k || (!walk && !free_page(db, right, k)))
      return -1;
  }
  last = db->lo[k];
  for(i = 0; i < n; i++)
  {
    const unsigned int c = be16(p + off0 + hl + 2 * i);
    const unsigned char *q = p + c;
    const unsigned char *end = p + usable;
    uint64_t v;
    unsigned int l;
    if(c < content || c >= usable)
      return -1;
    if(interior)
    {
      uint32_t child;
      if(q + 4 > end)
        return -1;
      child = be32(q);
      if(child < 2 || child > db->N || child == k || (!walk && !free_page(db, child, k)))
        return -1;
      q += 4;
    }
    if(t == 5)
    {
      l = varint(q, end, &v);
      if(l == 0 || (table && ((int64_t)v <= last || (int64_t)v > db->hi[k])))
        return -1;
      last = (int64_t)v;
      continue;
    }
    l = varint(q, end, &v);
    if(l == 0 || v > 0x7fffffff)
      return -1;
    q += l;
    {
      const uint64_t payload = v;
      const uint32_t local = local_size(db, payload, t == 13);
      if(t == 13)
      {
        l = varint(q, end, &v);
        if(l == 0 || (int64_t)v <= last || (int64_t)v > db->hi[k])
          return -1;
        last = (int64_t)v;
        q += l;
      }
      if(q + local > end || !record_ok(q, local, payload))
        return -1;
      if(local < payload)
      {
        uint32_t next;
        if(q + local + 4 > end)
          return -1;
        next = be32(q + local);
        if(next < 2 || next > db->N || next == k || (!walk && !free_page(db, next, k)))
          return -1;
      }
    }
  }
  if(walk)
  {
    /* what it names */
    const unsigned int kid = table ? K_TABLE : K_INDEX;
    int64_t below = db->lo[k];
    if(kind == K_ANY)
      db->kind[k] = (uint8_t)kid;
    for(i = 0; i < n; i++)
    {
      const unsigned char *q = p + be16(p + off0 + hl + 2 * i);
      const unsigned char *end = p + usable;
      uint64_t v = 0;
      uint64_t payload = 0;
      uint32_t local;
      uint32_t child = 0;
      if(interior)
      {
        child = be32(q);
        q += 4;
        if(t == 5)
        {
          varint(q, end, &v);
          if(expect(db, child, kid, db->root[k], below, (int64_t)v, 0) < 0)
            return -1;
          below = (int64_t)v;
          continue;
        }
      }
      q += varint(q, end, &payload);
      if(t == 13)
        q += varint(q, end, &v);
      local = local_size(db, payload, t == 13);
      if(t == 2)
      {
        /* an index's inner page: the child before a record holds keys up to it */
        int64_t key;
        if(!record_key(q, q + local, &key))
          key = INT64_MAX;
        if(expect(db, child, kid, db->root[k], below, key, 0) < 0)
          return -1;
        below = key == INT64_MAX ? INT64_MIN : key;
      }
      if(local < payload && expect(db, be32(q + local), K_OVERFLOW, db->root[k], 0, 0,
            (uint32_t)(payload - local)) < 0)
        return -1;
      if(t == 13 && db->root[k] == 1)
        schema_row(db, q, local);
    }
    if(interior && expect(db, be32(p + off0 + 8), kid, db->root[k], below, db->hi[k], 0) < 0)
      return -1;
  }
  if(n == 0)
    return 1;
  if(db->lo[k] == INT64_MIN && db->hi[k] == INT64_MAX)
  {
    /* a tree's root: an inner one names the pages below it; a table's leaf holds every
       row, so they start at the first (a leaf from further on is no table's root) */
    if(interior)
      return 2;
    return table && k != 1 && first_key(p) != 1 ? 0 : 1;
  }
  if(!table)
  {
    /* an index page whose keys lie between its parent's: more likely the page wanted (a
       collation other than SQLite's own may order them otherwise, so it isn't wrong if not) */
    int64_t first;
    int64_t final;
    const int s0 = index_cell_key(db, p, off0, hl, 0, interior, &first);
    const int s1 = index_cell_key(db, p, off0, hl, n - 1, interior, &final);
    return s0 && s1 && first >= db->lo[k] && final <= db->hi[k] ? 2 : 1;
  }
  /* a leaf's last row is the number its parent holds for it, and the rows run on from
     the page before, unless rows were taken out: more likely the page wanted */
  if(t == 13)
    return 2 + (last == db->hi[k]) + (db->lo[k] != INT64_MIN && first_key(p) == db->lo[k] + 1);
  return 2;
}

/* The last unit of page k that checking it says something about: an overflow page's
   first, as only its first bytes, the next page's number, can be checked (unless it ends
   its chain: then it is all checked); else its last. */
static uint32_t checked_unit(const sq_db_t *db, const uint32_t k, const int overflow, const uint32_t more)
{
  return overflow && more > db->usable - 4 ? first_unit(db, k) : last_unit(db, k);
}

/* Page k's bytes, from the units laid out (or, from b on, those being tried, at try): NULL
   when one of them isn't there. */
static const unsigned char *page_into(sq_db_t *db, const uint32_t k, const uint32_t b, const uint32_t try_n,
    unsigned char *buf)
{
  const uint64_t from = (uint64_t)(k - 1) * db->P;
  const uint64_t to = from + db->P;
  const uint32_t u0 = first_unit(db, k);
  const uint32_t u1 = last_unit(db, k);
  uint32_t u;
  if(try_n == 0 && u0 == u1)
    return db->pos[u0] != 0 ? db->img + from : NULL;
  for(u = u0; u <= u1; u++)
  {
    const uint64_t ufrom = (uint64_t)u * db->B;
    const uint64_t a = from > ufrom ? from : ufrom;
    const uint64_t e = to < ufrom + db->B ? to : ufrom + db->B;
    const unsigned char *src;
    if(try_n > 0 && u >= b && u < b + try_n)
      src = db->try_buf + (uint64_t)(u - b) * db->B;
    else if(db->pos[u] != 0)
      src = db->img + ufrom;
    else
      return NULL;
    memcpy(buf + (a - from), src + (a - ufrom), (size_t)(e - a));
  }
  return buf;
}

static const unsigned char *page_bytes(sq_db_t *db, const uint32_t k, const uint32_t b, const uint32_t try_n)
{
  return page_into(db, k, b, try_n, db->page);
}

/* A row number mixed, so that sums of them tell different sets apart. */
static uint64_t mixed(const uint64_t v)
{
  uint64_t z = v + 0x9e3779b97f4a7c15ULL;
  z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
  z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
  return z ^ (z >> 31);
}

/* The last column of the record at r (local bytes of payload here), as an integer: an
   index's row number. 0 when it isn't one, or lies further on than here. */
static int record_last_int(const unsigned char *r, const uint32_t local, const uint64_t payload, uint64_t *v)
{
  uint64_t h;
  uint64_t at;
  uint64_t last = 0;
  int64_t size;
  const unsigned char *t;
  unsigned int l = varint(r, r + local, &h);
  unsigned int columns = 0;
  unsigned int i;
  if(l == 0 || h > local || h > payload)
    return 0;
  at = h;
  for(t = r + l; t < r + h; t += l)
  {
    uint64_t type;
    l = varint(t, r + h, &type);
    if(l == 0)
      return 0;
    if(columns++ > 0)
    {
      size = serial_size(last);
      if(size < 0)
        return 0;
      at += (uint64_t)size;
    }
    last = type;
  }
  if(columns == 0 || last < 1 || last > 9 || last == 7)
    return 0;
  size = serial_size(last);
  if(at + (uint64_t)size > local || at + (uint64_t)size > payload)
    return 0;
  *v = last == 8 ? 0 : last == 9 ? 1 : 0;
  for(i = 0; i < (unsigned int)size; i++)
    *v = (*v << 8) | r[at + i];
  /* sign-extended, as SQLite stores them */
  if(size > 0 && size < 8 && (r[at] & 0x80))
    *v |= ~0ULL << (8 * size);
  return 1;
}

/* The rows on page k (its header at q, the page at p), counted to its tree, with their
   row numbers: a table leaf's keys, an index's last column. */
static void count_rows(sq_db_t *db, const uint32_t k, const unsigned char *q, const unsigned char *p)
{
  const uint32_t root = db->root[k];
  const unsigned int t = q[0];
  const unsigned int n = be16(q + 3);
  const unsigned int hl = t == 2 || t == 5 ? 12 : 8;
  const unsigned char *end = p + db->usable;
  unsigned int i;
  db->cells[root] += n;
  for(i = 0; i < n; i++)
  {
    const unsigned char *c = p + be16(q + hl + 2 * i);
    uint64_t payload;
    uint64_t v;
    unsigned int l;
    if(t == 2)
      c += 4;
    l = varint(c, end, &payload);
    if(l == 0)
    {
      db->unread[root] = 1;
      continue;
    }
    c += l;
    if(t == 13)
    {
      if(varint(c, end, &v) == 0)
        db->unread[root] = 1;
      else
        db->rowids[root] += mixed(v);
      continue;
    }
    {
      const uint32_t local = local_size(db, payload, 0);
      if(c + local > end || !record_last_int(c, local, payload, &v))
        db->unread[root] = 1;
      else
        db->rowids[root] += mixed(v);
    }
  }
}

/* What every page laid out must be, from the schema and the header down; the first one
   that isn't, in db->bad. */
static void walk(sq_db_t *db)
{
  const uint32_t trunk = be32(db->img + 32);
  memset(db->kind, 0, (size_t)db->N + 1);
  memset(db->state, 0, (size_t)db->N + 1);
  memset(db->cells, 0, ((size_t)db->N + 1) * sizeof(uint64_t));
  memset(db->rowids, 0, ((size_t)db->N + 1) * sizeof(uint64_t));
  memset(db->unread, 0, (size_t)db->N + 1);
  db->tree_count = 0;
  db->known = 1;
  db->bad = 0;
  db->stack_count = 0;
  db->kind[1] = K_TABLE;
  db->root[1] = 1;
  db->lo[1] = INT64_MIN;
  db->hi[1] = INT64_MAX;
  push(db, 1);
  if(trunk != 0)
    expect(db, trunk, K_TRUNK, 0, 0, 0, 0);
  /* a database that gives its space back as it shrinks (auto-vacuum) keeps a map of what
     points at each page, on pages at fixed places from page 2 on */
  if(be32(db->img + 52) != 0)
  {
    uint32_t m;
    for(m = 2; m <= db->N; m += db->usable / 5 + 1)
      expect(db, m, K_PTRMAP, 0, 0, 0, 0);
  }
  while(db->stack_count > 0)
  {
    /* the lowest first: when two pages name the same one, the later of them (further
       from the header, as a piece laid out on from it goes) is taken as wrong */
    const uint32_t k = pop(db);
    const unsigned char *p = page_bytes(db, k, 0, 0);
    int r;
    if(p == NULL)
      continue;
    db->work++;
    r = check_page(db, k, p, 1);
    db->strength[k] = (uint8_t)(r > 0 ? r : 0);
    if(r < 0)
    {
      db->state[k] = S_BAD;
      if(!db->tolerated[k] && (db->bad == 0 || k < db->bad))
        db->bad = k;
    }
    else
    {
      const unsigned int off0 = k == 1 ? 100 : 0;
      db->state[k] = db->kind[k] == K_OVERFLOW && r < 2 ? S_WEAK : S_OK;
      /* rows: a table's on its leaves, an index's on every page */
      if((db->kind[k] == K_TABLE && p[off0] == 13) || db->kind[k] == K_INDEX)
        count_rows(db, k, p + off0, p);
    }
  }
}

/* Whether every index holds as many rows as its table, and the same row numbers (unless
   it holds only some, a partial index), as SQLite's own check has it: when not, pages of
   another copy of the database may have been taken. */
static int rows_agree(const sq_db_t *db)
{
  size_t i;
  size_t j;
  for(i = 0; i < db->tree_count; i++)
  {
    const sq_tree_t *x = &db->trees[i];
    if(!x->index || x->partial)
      continue;
    for(j = 0; j < db->tree_count; j++)
    {
      const sq_tree_t *t = &db->trees[j];
      if(t->index || t->name != x->table)
        continue;
      if(db->cells[t->root] != db->cells[x->root])
      {
        DBG("sqlite: %llu: index at page %u holds %llu rows, its table at page %u %llu\n",
            (unsigned long long)db->head, x->root, (unsigned long long)db->cells[x->root], t->root,
            (unsigned long long)db->cells[t->root]);
        return 0;
      }
      /* an index of a table with row numbers holds each row's number, as SQLite's own
         check finds */
      if(db->kind[t->root] == K_TABLE && !db->unread[t->root] && !db->unread[x->root]
          && db->rowids[t->root] != db->rowids[x->root])
      {
        DBG("sqlite: %llu: index at page %u doesn't hold the rows of its table at page %u\n",
            (unsigned long long)db->head, x->root, t->root);
        return 0;
      }
    }
  }
  return 1;
}

/* ---- looking for the piece that carries a database on ------------------------------- */

/* How a place to try was found. */
enum
{
  M_LOOKUP,     /* by what a page must hold: kept as far as its pages check */
  M_NEAR,       /* near the piece before: the same */
  M_BEFORE,     /* on from the piece before, without a break */
  M_AFTER,      /* up to the piece after, without a break */
  M_BETWEEN     /* both: the piece before runs on into the piece after */
};

/* What trying a place showed: how many units hold (up to the first page that's wrong or
   the first block it can't have), which of them hold pages that check, and its score. */
typedef struct
{
  uint32_t len;
  uint32_t first_ok;        /* units; first_ok > last_ok when none */
  uint32_t last_ok;
  int score;
} sq_seen_t;

typedef struct sq_take
{
  uint32_t from;            /* the units it lays out */
  uint32_t to;              /* (to, exclusive) */
  uint64_t d;               /* where from is on the disk */
  int score;
  int mode;
  int rank;                 /* a looked-up page: how many of its first and last rows are the
                               ones its parent's bounds name */
  uint64_t distance;
} sq_take_t;

/* Inner page k (at p), taken to hold keys from lo up to hi: the pages it names that are
   laid out (or among the n units tried from b) and that nothing names yet must hold what
   it says they do. -1 when one doesn't, else 2 for each that does. */
static int check_children(sq_db_t *db, const uint32_t k, const unsigned char *p, const uint32_t b, const uint32_t n,
    const int64_t lo, const int64_t hi)
{
  const unsigned int off0 = k == 1 ? 100 : 0;
  const unsigned int t = p[off0];
  const unsigned int cells = be16(p + off0 + 3);
  unsigned int i;
  int64_t below = lo;
  int score = 0;
  if(t != 2 && t != 5)
    return 0;
  for(i = 0; i <= cells; i++)
  {
    uint32_t child;
    int64_t key = hi;
    const unsigned char *c;
    if(i < cells)
    {
      const unsigned char *q = p + be16(p + off0 + 12 + 2 * i);
      uint64_t v;
      child = be32(q);
      if(t == 5)
        key = varint(q + 4, p + db->usable, &v) != 0 ? (int64_t)v : INT64_MAX;
      else if(!index_cell_key(db, p, off0, 12, i, 1, &key))
        key = INT64_MAX;
    }
    else
      child = be32(p + off0 + 8);
    if(child >= 2 && child <= db->N && child != k && db->kind[child] == K_NONE
        && (c = page_into(db, child, b, n, db->page2)) != NULL)
    {
      const uint32_t cu0 = first_unit(db, child);
      const uint32_t cu1 = last_unit(db, child);
      int r;
      db->kind[child] = t == 5 ? K_TABLE : K_INDEX;
      db->lo[child] = below;
      db->hi[child] = key;
      r = check_page(db, child, c, 0);
      db->kind[child] = K_NONE;
      if(r < 0)
      {
        /* one laid out, or in the same block, says this page is wrong; one tried after it,
           that the place tried breaks off before it */
        if(n == 0 || cu1 < b || cu0 >= b + n || (cu0 >= first_unit(db, k) && cu1 <= last_unit(db, k)))
          return -1;
        if(cu0 > last_unit(db, k) && cu0 < db->break_at)
          db->break_at = cu0;
      }
      else
        score += r > 0 ? 2 : 0;
    }
    below = key == INT64_MAX ? INT64_MIN : key;
  }
  return score;
}

/* Page k (at p) while a place is tried (the n units from b): -1 wrong, else how well it
   checks out. One nothing names yet may be anything, but if it is an inner page, the
   pages it names must hold what it says; so must an inner page's that something names.
   That they do says nothing of where the first lies (any page of the database names its
   own), so only a page something names scores by them. */
static int try_page(sq_db_t *db, const uint32_t k, const unsigned char *p, const uint32_t b, const uint32_t n)
{
  int r;
  int c;
  if(db->kind[k] == K_NONE)
  {
    db->kind[k] = K_ANY;
    db->lo[k] = INT64_MIN;
    db->hi[k] = INT64_MAX;
    r = check_page(db, k, p, 0);
    db->kind[k] = K_NONE;
    if(r < 0)
      return 0;
    return check_children(db, k, p, b, n, INT64_MIN, INT64_MAX) < 0 ? -1 : 0;
  }
  r = check_page(db, k, p, 0);
  if(r <= 0 || (db->kind[k] != K_TABLE && db->kind[k] != K_INDEX && db->kind[k] != K_ANY))
    return r;
  c = check_children(db, k, p, b, n, db->lo[k], db->hi[k]);
  return c < 0 ? -1 : r + c;
}

/* Page k, which nothing names yet, as the overflow page after the one before it in a
   chain, with more bytes of the row still to come. */
static int check_chained(sq_db_t *db, const uint32_t k, const unsigned char *p, const uint32_t more)
{
  int r;
  db->kind[k] = K_OVERFLOW;
  db->more[k] = more;
  r = check_page(db, k, p, 0);
  db->kind[k] = K_NONE;
  return r;
}

/* Tries the units from b laid out at disk d (and on), up to unit limit. */
static void try_at(sq_db_t *db, const uint32_t b, const uint64_t d, uint32_t limit, sq_seen_t *s)
{
  uint32_t n = 0;
  uint32_t have = 0;
  uint32_t k = (uint32_t)((uint64_t)b * db->B / db->P) + 1;
  uint32_t chain = 0;       /* an overflow page named by one tried before it, */
  uint32_t chain_more = 0;  /* and the bytes still to come from it */
  memset(s, 0, sizeof(*s));
  s->first_ok = UINT32_MAX;
  db->break_at = UINT32_MAX;
  if(limit > b + db->try_units)
    limit = b + db->try_units;
  while(b + n < limit && db->pos[b + n] == 0 && usable_unit(db, d + (uint64_t)n * db->B))
    n++;
  if(n == 0)
    return;
  db->tries++;
  while(have < n)
  {
    /* read a little first: most places are wrong within a page or two */
    uint32_t want = have == 0 ? 16 : have * 2;
    if(want < have + db->P / db->B + 1)
      want = have + db->P / db->B + 1;
    if(want > n)
      want = n;
    if(read_at(&db->sc->disk, db->try_buf + (uint64_t)have * db->B, (want - have) * db->B,
          d + (uint64_t)have * db->B) != (int)((want - have) * db->B))
    {
      n = have;
      break;
    }
    have = want;
    for(; k <= db->N; k++)
    {
      const uint32_t fu = first_unit(db, k);
      const uint32_t lu = last_unit(db, k);
      const unsigned char *p;
      const int chained = k == chain && db->kind[k] == K_NONE;
      int r;
      if(fu >= b + have || (lu >= b + have && have < n))
        break;
      if(lu < b || db->tolerated[k])
        continue;
      p = page_bytes(db, k, b, have);
      if(p == NULL)
        continue;
      db->work++;
      if(chained)
        r = check_chained(db, k, p, chain_more);
      else
        r = try_page(db, k, p, b, have);
      if(r < 0)
      {
        n = fu > b ? fu - b : 0;
        have = n;
        break;
      }
      if(db->break_at < b + n)
      {
        /* a page here names one further on that isn't what it says: the place breaks off
           before that */
        n = db->break_at - b;
        if(have > n)
          have = n;
      }
      if(r > 0)
      {
        const int overflow = chained || db->kind[k] == K_OVERFLOW;
        const uint32_t cu = checked_unit(db, k, overflow, chained ? chain_more : db->more[k]);
        const uint32_t a = fu > b ? fu : b;
        const uint32_t e = cu < b + have - 1 ? cu : b + have - 1;
        s->score += r;
        /* a weak overflow page can lie inside a piece, but doesn't say where one ends */
        if(a < s->first_ok && (r >= 2 || !overflow))
          s->first_ok = a;
        if(e > s->last_ok && (r >= 2 || !overflow))
          s->last_ok = e;
        /* an overflow page: the one it names, if it comes later here, must carry the row on */
        if(chained || db->kind[k] == K_OVERFLOW)
        {
          const uint32_t more = chained ? chain_more : db->more[k];
          const uint32_t next = be32(p);
          if(more > db->usable - 4 && next > k && next <= db->N && db->kind[next] == K_NONE)
          {
            chain = next;
            chain_more = more - (db->usable - 4);
          }
        }
      }
    }
  }
  s->len = n;
  if(s->first_ok != UINT32_MAX && s->last_ok >= b + n)
    s->last_ok = b + n - 1;
  if(s->first_ok >= b + n)
  {
    s->first_ok = UINT32_MAX;
    s->last_ok = 0;
  }
}

/* Tries the units before g1 laid out on the disk just before it (g1 is at dg1), back to
   g0 at most: s->len units hold, up to g1, going back to the first page that's wrong. */
static void try_back(sq_db_t *db, const uint32_t g0, const uint32_t g1, const uint64_t dg1, sq_seen_t *s)
{
  const uint32_t lo = g1 - g0 > db->try_units ? g1 - db->try_units : g0;
  uint32_t b = g1;
  uint32_t k;
  memset(s, 0, sizeof(*s));
  s->first_ok = UINT32_MAX;
  db->break_at = UINT32_MAX;
  while(b > lo && dg1 >= (uint64_t)(g1 - b + 1) * db->B && usable_unit(db, dg1 - (uint64_t)(g1 - b + 1) * db->B))
    b--;
  if(b == g1)
    return;
  db->tries++;
  if(read_at(&db->sc->disk, db->try_buf, (g1 - b) * db->B, dg1 - (uint64_t)(g1 - b) * db->B) != (int)((g1 - b) * db->B))
    return;
  s->len = g1 - b;
  /* the last page with bytes in the gap, then back */
  k = (uint32_t)(((uint64_t)g1 * db->B - 1) / db->P) + 1;
  if(k > db->N)
    k = db->N;
  for(; k >= 1 && first_unit(db, k) >= b; k--)
  {
    const unsigned char *p;
    int r;
    if(db->tolerated[k])
      continue;
    p = page_bytes(db, k, b, g1 - b);
    if(p == NULL)
      continue;
    db->work++;
    r = try_page(db, k, p, b, g1 - b);
    if(r < 0)
    {
      const uint32_t e = last_unit(db, k) + 1;
      s->len = e < g1 ? g1 - e : 0;
      break;
    }
    if(r > 0 && checked_unit(db, k, db->kind[k] == K_OVERFLOW, db->more[k]) >= b
        && (r >= 2 || db->kind[k] != K_OVERFLOW))
    {
      const uint32_t a = first_unit(db, k);
      const uint32_t e = last_unit(db, k) < g1 - 1 ? last_unit(db, k) : g1 - 1;
      s->score += r;
      if(a < s->first_ok)
        s->first_ok = a;
      if(e > s->last_ok)
        s->last_ok = e;
    }
  }
  if(s->first_ok != UINT32_MAX && s->first_ok < g1 - s->len)
    s->first_ok = g1 - s->len;
  if(s->len == 0 || s->first_ok >= g1)
  {
    s->first_ok = UINT32_MAX;
    s->last_ok = 0;
  }
}

/* Better: more pages that agree; then laid out without a break; then sooner; then nearer. */
static int better(const sq_take_t *a, const sq_take_t *b)
{
  if(a->score != b->score)
    return a->score > b->score;
  if((a->mode >= M_BEFORE) != (b->mode >= M_BEFORE))
    return a->mode >= M_BEFORE;
  if(a->from != b->from)
    return a->from < b->from;
  return a->distance < b->distance;
}

/* Keeps t short of a unit that was taken back from where t would put it again. */
static void clip_rejected(const sq_db_t *db, sq_take_t *t)
{
  size_t i;
  for(i = 0; i < db->rejected_count; i++)
  {
    const sq_run_t *r = &db->rejected[i];
    if(r->unit >= t->from && r->unit < t->to && r->disk == t->d + (uint64_t)(r->unit - t->from) * db->B)
      t->to = r->unit;
  }
}

/* Tries unit b at disk d for the gap [g0, g1), found the way mode says; a lookup's must
   take unit need. Keeps it in best if it beats it. */
static void consider(sq_db_t *db, uint32_t b, uint64_t d, const uint32_t g0, const uint32_t g1, const uint32_t need,
    const int mode, const uint64_t near, sq_take_t *best)
{
  unsigned int round;
  for(round = 0; round < 4 && db->tries < db->max_tries; round++)
  {
    sq_seen_t s;
    sq_take_t t;
    try_at(db, b, d, g1, &s);
    t.score = s.score;
    t.mode = mode;
    t.from = 0;
    t.to = 0;
    switch(mode)
    {
      case M_BETWEEN:
        if(b == g0 && b + s.len == g1)
        {
          t.from = g0;
          t.to = g1;
        }
        break;
      case M_BEFORE:
        if(b == g0 && s.first_ok != UINT32_MAX)
        {
          t.from = g0;
          t.to = s.last_ok + 1;
        }
        break;
      case M_NEAR:
        /* a guess: more than one page's worth of pages that check */
        if(s.first_ok != UINT32_MAX && s.score >= 4)
        {
          t.from = s.first_ok;
          t.to = s.last_ok + 1;
        }
        break;
      default:
        if(s.first_ok != UINT32_MAX && s.first_ok <= need && s.last_ok >= need && s.score >= 2)
        {
          t.from = s.first_ok;
          t.to = s.last_ok + 1;
        }
        break;
    }
    if(t.to > t.from)
    {
      t.d = d + (uint64_t)(t.from - b) * db->B;
      t.distance = t.d > near ? t.d - near : near - t.d;
      clip_rejected(db, &t);
      if(t.to > t.from && (best->to == best->from || better(&t, best)))
        *best = t;
      return;
    }
    /* a page that's wrong before what's wanted: try again after it */
    if(b + s.len >= g1 || (mode == M_LOOKUP && b + s.len > need) || mode != M_LOOKUP)
      return;
    {
      const uint32_t k = (uint32_t)((uint64_t)(b + s.len) * db->B / db->P) + 1;
      const uint32_t nb = last_unit(db, k) + 1;
      if(nb <= b || nb >= g1 || (mode == M_LOOKUP && nb > need))
        return;
      d += (uint64_t)(nb - b) * db->B;
      b = nb;
    }
  }
}

/* The units up to g1 (at dg1 on the disk) that carry on back from it without a break. */
static void consider_after(sq_db_t *db, const uint32_t g0, const uint32_t g1, const uint64_t dg1, const uint64_t near,
    sq_take_t *best)
{
  sq_seen_t s;
  sq_take_t t;
  try_back(db, g0, g1, dg1, &s);
  if(s.first_ok == UINT32_MAX)
    return;
  t.from = s.first_ok;
  t.to = g1;
  t.d = dg1 - (uint64_t)(g1 - t.from) * db->B;
  t.score = s.score;
  t.mode = M_AFTER;
  t.distance = t.d > near ? t.d - near : near - t.d;
  clip_rejected(db, &t);
  if(t.to > t.from && (best->to == best->from || better(&t, best)))
    *best = t;
}

/* Whether place a is the likelier to try: its rows the ones the bounds name, then nearer. */
static int likelier(const sq_take_t *a, const sq_take_t *b)
{
  if(a->rank != b->rank)
    return a->rank > b->rank;
  return a->distance < b->distance;
}

/* Keeps t among the count places in found (up to cap of them), the likeliest. */
static void keep_nearest(sq_take_t *found, unsigned int *count, const unsigned int cap, const sq_take_t *t)
{
  unsigned int worst = 0;
  unsigned int i;
  if(*count < cap)
  {
    found[(*count)++] = *t;
    return;
  }
  for(i = 1; i < *count; i++)
    if(likelier(&found[worst], &found[i]))
      worst = i;
  if(likelier(t, &found[worst]))
    found[worst] = *t;
}

static int by_first(const void *a, const void *b)
{
  const sq_page_t *x = (const sq_page_t *)a;
  const sq_page_t *y = (const sq_page_t *)b;
  if(x->first != y->first)
    return x->first < y->first ? -1 : 1;
  return x->at < y->at ? -1 : x->at > y->at;
}

/* Whether page k is a table or index page whose rows or keys are bounded: one to look
   up by them. */
static int bounded(const sq_db_t *db, const uint32_t k)
{
  return (db->kind[k] == K_TABLE || db->kind[k] == K_ANY || db->kind[k] == K_INDEX)
    && (db->lo[k] != INT64_MIN || db->hi[k] != INT64_MAX);
}

/* How likely the inner table page e is page k: 2 when the page its first cell names is
   laid out, named by nothing else, and a leaf whose rows run from just past k's lower
   bound up to that cell's key, as SQLite's own child would; 0 when nothing says. */
static int inner_rank(sq_db_t *db, const uint32_t k, const sq_page_t *e)
{
  const uint32_t c = e->child;
  const unsigned char *p;
  int64_t first;
  int64_t last;
  uint32_t grandchild;
  if(c < 2 || c > db->N || c == k || db->kind[c] != K_NONE || (p = page_into(db, c, 0, 0, db->page2)) == NULL)
    return 0;
  if(p[0] != 13 || table_keys(p, db->usable, &first, &last, &grandchild) != 1)
    return 0;
  return last == e->first && (db->lo[k] == INT64_MIN ? first >= 1 : first == db->lo[k] + 1) ? 2 : 0;
}

/* The places page k (not laid out) may be, in db->found, for the gap from g0: a table
   page where pages that hold its rows are, an overflow page where blocks name the page
   after it (most chains run on page by page). -1 when it isn't one to look up. */
static int candidates(sq_db_t *db, const uint32_t k, const uint32_t g0, const uint64_t near)
{
  sqlite_ctx_t *sc = db->sc;
  const uint32_t u = first_unit(db, k);
  const uint64_t o = (uint64_t)(k - 1) * db->P - (uint64_t)u * db->B;
  unsigned int count = 0;
  unsigned int scanned = 0;
  unsigned int cap;
  size_t a = 0;
  size_t z;
  uint64_t at;
  int rank;
  for(;;)
  {
    sq_take_t t;
    uint64_t du;
    /* the next place */
    if(db->kind[k] == K_TABLE || db->kind[k] == K_ANY || db->kind[k] == K_INDEX)
    {
      /* a table's rows lie above lo, an index's keys from lo on */
      const int index = db->kind[k] == K_INDEX;
      const sq_page_t *pages = index ? sc->ipages : sc->pages;
      const size_t count_of = index ? sc->ipage_count : sc->page_count;
      const sq_page_t *e;
      if(scanned == 0)
      {
        z = count_of;
        if(bounded(db, k))
          while(a < z)
          {
            const size_t m = a + (z - a) / 2;
            if(index ? pages[m].first < db->lo[k] : pages[m].first <= db->lo[k])
              a = m + 1;
            else
              z = m;
          }
      }
      else
        a++;
      cap = bounded(db, k) ? SQ_PER_PAGE : SQ_PER_ROOT;
      if(a >= count_of || pages[a].first > db->hi[k] || ++scanned > 100000)
        break;
      e = &pages[a];
      if(e->last > db->hi[k])
        continue;
      at = e->at;
      rank = index ? 0 : e->child != 0 ? inner_rank(db, k, e)
        : (db->lo[k] != INT64_MIN && e->first == db->lo[k] + 1) + (db->hi[k] != INT64_MAX && e->last == db->hi[k]);
    }
    else if(db->kind[k] == K_TRUNK)
    {
      /* as many free pages listed as the header counts, less the trunk, or fewer */
      const uint32_t free_pages = be32(db->img + 36);
      if(scanned == 0)
        a = 0;
      else
        a++;
      cap = SQ_PER_PAGE;
      if(a >= sc->trunk_count || sc->trunks[a].next >= free_pages || ++scanned > 100000)
        break;
      at = sc->trunks[a].at;
      rank = sc->trunks[a].next + 1 == free_pages;
    }
    else if(db->kind[k] == K_OVERFLOW && db->more[k] > db->usable - 4)
    {
      if(scanned == 0)
      {
        z = sc->next_count;
        while(a < z)
        {
          const size_t m = a + (z - a) / 2;
          if(sc->nexts[m].next <= k)
            a = m + 1;
          else
            z = m;
        }
      }
      else
        a++;
      cap = SQ_PER_PAGE;
      if(a >= sc->next_count || sc->nexts[a].next != k + 1 || ++scanned > 100000)
        break;
      at = sc->nexts[a].at;
      rank = 0;
    }
    else
      return -1;
    if(at < o)
      continue;
    du = at - o;
    if(res_of(sc, du) != 0 || !usable_unit(db, du))
      continue;
    if(u >= g0)
    {
      t.from = u;
      t.d = du;
    }
    else
    {
      /* a page that starts in the piece before */
      t.from = g0;
      t.d = du + (uint64_t)(g0 - u) * db->B;
    }
    t.distance = t.d > near ? t.d - near : near - t.d;
    t.rank = rank;
    keep_nearest(db->found, &count, cap, &t);
  }
  return (int)count;
}

/* A page cut by a break, its pages bigger than a block: the units of a short gap between
   two pieces, [g0, m) carrying on from the piece before (at before) and [m, g1) leading up
   to the piece after (g1 at dg1). The m whose pages check, and best, 0 if none. */
static uint32_t split_at(sq_db_t *db, const uint32_t g0, const uint32_t g1, const uint64_t before, const uint64_t dg1,
    int *score)
{
  uint32_t found = 0;
  uint32_t m;
  *score = 0;
  for(m = g0 + 1; m < g1 && db->tries < db->max_tries; m++)
  {
    const uint64_t dm = dg1 - (uint64_t)(g1 - m) * db->B;
    uint32_t u;
    uint32_t k;
    int sum = 0;
    for(u = g0; u < g1; u++)
      if(!usable_unit(db, u < m ? before + (uint64_t)(u - g0) * db->B : dm + (uint64_t)(u - m) * db->B))
        break;
    if(u < g1)
      continue;
    db->tries++;
    if(read_at(&db->sc->disk, db->try_buf, (m - g0) * db->B, before) != (int)((m - g0) * db->B)
        || read_at(&db->sc->disk, db->try_buf + (uint64_t)(m - g0) * db->B, (g1 - m) * db->B, dm)
        != (int)((g1 - m) * db->B))
      continue;
    for(k = (uint32_t)((uint64_t)g0 * db->B / db->P) + 1; k <= db->N && first_unit(db, k) < g1; k++)
    {
      const unsigned char *p = page_bytes(db, k, g0, g1 - g0);
      int r;
      if(p == NULL || db->tolerated[k])
        continue;
      db->work++;
      r = try_page(db, k, p, g0, g1 - g0);
      if(r < 0)
      {
        sum = -1;
        break;
      }
      sum += r;
    }
    if(sum >= 2 && sum > *score)
    {
      *score = sum;
      found = m;
    }
  }
  return found;
}

/* Looks for what carries the database on at unit g0 (not laid out), up to the next unit
   that is: lays out the best found, 1 if it did. */
static int fill(sq_db_t *db, const uint32_t g0)
{
  const uint32_t g1 = next_placed(db, g0);
  const uint64_t before = g0 > 0 && db->pos[g0 - 1] != 0 ? db->pos[g0 - 1] - 1 + db->B : 0;
  const uint64_t dg1 = g1 < db->units ? db->pos[g1] - 1 : 0;
  const uint64_t after = g1 < db->units && dg1 >= (uint64_t)(g1 - g0) * db->B ? dg1 - (uint64_t)(g1 - g0) * db->B : 0;
  const uint64_t near = before != 0 ? before : after;
  const uint32_t k0 = (uint32_t)((uint64_t)g0 * db->B / db->P) + 1;
  sq_take_t best;
  uint32_t k;
  unsigned int looked = 0;
  memset(&best, 0, sizeof(best));
  /* on from the piece before, and up to the piece after */
  if(before != 0 && before == after)
    consider(db, g0, before, g0, g1, g0, M_BETWEEN, near, &best);
  if(before != 0)
    consider(db, g0, before, g0, g1, g0, M_BEFORE, near, &best);
  if(g1 < db->units)
    consider_after(db, g0, g1, dg1, near, &best);
  /* the pages whose rows, or the page after them, say where they may be */
  for(k = k0; k <= db->N && looked < SQ_LOOKAHEAD && db->tries < db->max_tries; k++)
  {
    const uint32_t u = first_unit(db, k);
    int count;
    int i;
    if(u >= g1)
      break;
    if(page_bytes(db, k, 0, 0) != NULL)
      continue;
    count = candidates(db, k, g0, near);
    if(count < 0)
      continue;
    DBG("sqlite: %llu: gap %u-%u, page %u (kind %u, %lld-%lld): %d places\n", (unsigned long long)db->head, g0, g1 - 1,
        k, db->kind[k], (long long)db->lo[k], (long long)db->hi[k], count);
    looked++;
    for(i = 0; i < count && db->tries < db->max_tries; i++)
      consider(db, db->found[i].from, db->found[i].d, g0, g1, db->found[i].from, M_LOOKUP, near, &best);
  }
  /* near the piece before (or after), when what starts the gap can't be looked up by its rows */
  if(near != 0 && !bounded(db, k0))
  {
    int j;
    for(j = -SQ_NEAR; j <= SQ_NEAR && db->tries < db->max_tries; j++)
    {
      const int64_t d = (int64_t)near + (int64_t)j * db->B;
      if(j == 0 || d < 0)
        continue;
      consider(db, g0, (uint64_t)d, g0, g1, g0, M_NEAR, near, &best);
    }
  }
  /* a page cut in two between the piece before and the piece after */
  if(before != 0 && g1 < db->units && db->P > db->B && g1 - g0 <= 2 * (db->P / db->B))
  {
    int score;
    const uint32_t m = split_at(db, g0, g1, before, dg1, &score);
    if(m != 0 && score > best.score)
    {
      DBG("sqlite: %llu: units %u-%u on from the piece before, %u-%u up to the piece after (score %d)\n",
          (unsigned long long)db->head, g0, m - 1, m, g1 - 1, score);
      if(place(db, g0, before, m - g0) < 0 || place(db, m, dg1 - (uint64_t)(g1 - m) * db->B, g1 - m) < 0)
      {
        db->no_memory = 1;
        return 0;
      }
      return 1;
    }
  }
  if(best.to == best.from)
    return 0;
  DBG("sqlite: %llu: units %u-%u at disk %llu (score %d, mode %d)\n", (unsigned long long)db->head, best.from,
      best.to - 1, (unsigned long long)best.d, best.score, best.mode);
  if(place(db, best.from, best.d, best.to - best.from) < 0)
  {
    db->no_memory = 1;
    return 0;
  }
  return 1;
}

/* Whether unit u holds part of a page that checked out. */
static int unit_ok(const sq_db_t *db, const uint32_t u)
{
  const uint32_t k0 = (uint32_t)((uint64_t)u * db->B / db->P) + 1;
  const uint32_t k1 = (uint32_t)(((uint64_t)(u + 1) * db->B - 1) / db->P) + 1;
  uint32_t k;
  for(k = k0; k <= k1 && k <= db->N; k++)
    if(db->state[k] == S_OK && db->kind[k] != K_FREE && db->kind[k] != K_NONE
        && u <= checked_unit(db, k, db->kind[k] == K_OVERFLOW, db->more[k]))
      return 1;
  return 0;
}

/* Takes back the end of each piece past its last unit whose pages checked out: what
   nothing could check yet, laid out after a break, is as likely other data. 1 if it did. */
static int trim(sq_db_t *db)
{
  size_t i;
  int trimmed = 0;
  for(i = 0; i < db->run_count; i++)
  {
    sq_run_t *r = &db->runs[i];
    uint32_t e = r->unit + r->len;
    while(e > r->unit && !unit_ok(db, e - 1))
      e--;
    if(e == r->unit + r->len)
      continue;
    if(e == r->unit && r->unit == 0)
      continue;
    {
      uint32_t u;
      for(u = e; u < r->unit + r->len; u++)
        db->pos[u] = 0;
    }
    trimmed = 1;
    r->len = e - r->unit;
    if(r->len == 0)
    {
      memmove(&db->runs[i], &db->runs[i + 1], (db->run_count - i - 1) * sizeof(sq_run_t));
      db->run_count--;
      i--;
    }
  }
  return trimmed;
}

/* ---- one database ------------------------------------------------------------------ */

static void db_free(sq_db_t *db)
{
  free(db->pos);
  free(db->img);
  free(db->runs);
  free(db->kind);
  free(db->state);
  free(db->tolerated);
  free(db->strength);
  free(db->root);
  free(db->lo);
  free(db->hi);
  free(db->more);
  free(db->stack);
  free(db->rejected);
  free(db->trees);
  free(db->cells);
  free(db->rowids);
  free(db->unread);
  free(db->tried);
  free(db->tried_end);
  free(db->tried_after);
  free(db->page);
  free(db->page2);
  free(db->try_buf);
  free(db->found);
}

/* Notes that the gap at unit g is looked into as it is now. */
static void note_tried(sq_db_t *db, const uint32_t g)
{
  const uint32_t e = next_placed(db, g);
  db->tried[g] = db->known;
  db->tried_end[g] = e;
  db->tried_after[g] = e < db->units ? db->pos[e] : 0;
}

/* Whether page k is wrong in a block that surely is this database's (pages smaller than
   a block): the header's, or one with a page before it whose rows are just the ones its
   parent names. No break can lie inside a block, so it is kept as it is. */
static int keep_wrong(const sq_db_t *db, const uint32_t k)
{
  uint32_t j;
  if(db->P >= db->B)
    return 0;
  if(first_unit(db, k) == 0)
    return 1;
  for(j = k - 1; j >= 1 && first_unit(db, j) == first_unit(db, k); j--)
    if(db->state[j] == S_OK && db->strength[j] >= 3)
      return 1;
  return 0;
}

/* Lays out the database whose header is h, and lists it if it was put back together
   from pieces (or found whole where the scan listed nothing). Before the last round, one
   whose pages don't all agree is left for it (2): by then the databases whose pages do
   have kept their pieces from it. */
static int rebuild_db(sqlite_ctx_t *sc, const sq_head_t *h, const rebuild_out_t *out, rebuild_chain_stats_t *stats,
    const int last_round)
{
  sq_db_t db;
  const rebuild_range_t *r = range_of(sc, h->at);
  unsigned int passes = 0;
  int whole;
  int result = 0;
  memset(&db, 0, sizeof(db));
  db.sc = sc;
  db.head = h->at;
  db.P = h->page_size;
  db.N = h->pages;
  db.size = (uint64_t)db.P * db.N;
  db.B = sc->block;
  if(r == NULL || db.size > SQ_MAX_SIZE || claimed(sc, h->at, h->at + 1))
    return 0;
  db.units = (uint32_t)((db.size + db.B - 1) / db.B);
  db.max_tries = SQ_TRIES + SQ_TRIES_PER_UNIT * db.units;
  db.try_units = SQ_TRY_BYTES / db.B;
  if(db.try_units < db.P / db.B + 2)
    db.try_units = db.P / db.B + 2;
  db.pos = calloc(db.units, sizeof(uint64_t));
  db.img = malloc((size_t)db.units * db.B);
  db.kind = calloc((size_t)db.N + 1, 1);
  db.state = calloc((size_t)db.N + 1, 1);
  db.tolerated = calloc((size_t)db.N + 1, 1);
  db.strength = calloc((size_t)db.N + 1, 1);
  db.root = calloc((size_t)db.N + 1, sizeof(uint32_t));
  db.lo = calloc((size_t)db.N + 1, sizeof(int64_t));
  db.hi = calloc((size_t)db.N + 1, sizeof(int64_t));
  db.more = calloc((size_t)db.N + 1, sizeof(uint32_t));
  db.stack = malloc(((size_t)db.N + 1) * sizeof(uint32_t));
  db.cells = calloc((size_t)db.N + 1, sizeof(uint64_t));
  db.rowids = calloc((size_t)db.N + 1, sizeof(uint64_t));
  db.unread = calloc((size_t)db.N + 1, 1);
  db.tried = calloc(db.units, sizeof(uint32_t));
  db.tried_end = calloc(db.units, sizeof(uint32_t));
  db.tried_after = calloc(db.units, sizeof(uint64_t));
  db.page = malloc(db.P);
  db.page2 = malloc(db.P);
  db.try_buf = malloc((size_t)db.try_units * db.B);
  db.found = malloc(SQ_PER_ROOT * sizeof(sq_take_t));
  if(db.pos == NULL || db.img == NULL || db.kind == NULL || db.state == NULL || db.tolerated == NULL || db.strength == NULL
      || db.root == NULL || db.lo == NULL || db.hi == NULL || db.more == NULL || db.stack == NULL || db.cells == NULL
      || db.tried == NULL || db.tried_end == NULL || db.tried_after == NULL || db.page == NULL || db.page2 == NULL || db.try_buf == NULL || db.found == NULL
      || db.rowids == NULL || db.unread == NULL)
  {
    db_free(&db);
    return -1;
  }
  /* the piece it starts in: as far as the space it lies in goes */
  {
    const uint64_t room = r->end + 1 - h->at;
    uint32_t n = (uint32_t)(room / db.B < db.units ? room / db.B : db.units);
    uint32_t i;
    for(i = 0; i < n && !claimed(sc, h->at + (uint64_t)i * db.B, h->at + (uint64_t)(i + 1) * db.B); i++)
      ;
    n = i;
    if((uint64_t)n * db.B < db.P)
    {
      stats->broken++;
      db_free(&db);
      return 0;
    }
    if(place(&db, 0, h->at, n) < 0)
    {
      db_free(&db);
      return -1;
    }
  }
  db.usable = db.P - db.img[20];
  /* lay it out: cut each piece where a page in it is wrong, and look for what follows */
  for(;;)
  {
    uint32_t g;
    if(db.no_memory || db.work > SQ_WORK || ++passes > 100000 || stopping(out))
      break;
    walk(&db);
    if(db.bad == 1)
    {
      DBG("sqlite: %llu: page 1 isn't what it must be\n", (unsigned long long)db.head);
      break;
    }
    if(db.bad != 0)
    {
      const uint32_t c = first_unit(&db, db.bad);
      if(keep_wrong(&db, db.bad) || db.pos[c] == 0)
      {
        DBG("sqlite: %llu: page %u wrong, kept\n", (unsigned long long)db.head, db.bad);
        db.tolerated[db.bad] = 1;
        continue;
      }
      DBG("sqlite: %llu: page %u wrong, cut at unit %u\n", (unsigned long long)db.head, db.bad, c);
      cut(&db, c);
      walk(&db);
      note_tried(&db, c);
      fill(&db, c);
      continue;
    }
    /* what nothing checks at the end of a piece is let go */
    if(!(db.run_count == 1 && db.runs[0].len == db.units) && trim(&db))
      continue;
    /* each gap, again when more pages are known or when what bounds it has changed */
    for(g = 0; g < db.units; g++)
    {
      uint32_t e;
      if(db.pos[g] != 0)
        continue;
      e = next_placed(&db, g);
      if((db.tried[g] < db.known || db.tried_end[g] != e || db.tried_after[g] != (e < db.units ? db.pos[e] : 0))
          && db.tries < db.max_tries)
      {
        note_tried(&db, g);
        if(fill(&db, g))
          break;
      }
      g = e;
    }
    if(g >= db.units)
      break;
  }
  if(db.no_memory)
  {
    db_free(&db);
    return -1;
  }
  walk(&db);
  {
    /* the pieces, in the database's order, with blanks for what wasn't found */
    rebuild_piece_t *pieces = malloc(((size_t)db.units + 1) * sizeof(rebuild_piece_t));
    unsigned int count = 0;
    unsigned int placed = 0;
    uint32_t pages = 0;
    uint32_t used = 0;
    uint32_t u = 0;
    int sound;
    uint32_t k;
    if(pieces == NULL)
    {
      db_free(&db);
      return -1;
    }
    while(u < db.units)
    {
      uint32_t e = u + 1;
      uint64_t len = unit_bytes(&db, u);
      if(db.pos[u] != 0)
      {
        while(e < db.units && db.pos[e] == db.pos[e - 1] + db.B)
          len += unit_bytes(&db, e++);
        pieces[count].offset = db.pos[u] - 1;
        placed++;
      }
      else
      {
        while(e < db.units && db.pos[e] == 0)
          len += unit_bytes(&db, e++);
        pieces[count].offset = REBUILD_BLANK;
      }
      pieces[count].length = len;
      count++;
      u = e;
    }
    /* the pages that hold something: not those on the free list, whose rows were deleted */
    for(k = 1; k <= db.N; k++)
      if(db.kind[k] != K_FREE)
      {
        used++;
        if(page_bytes(&db, k, 0, 0) != NULL)
          pages++;
      }
    /* every page accounted for, each what its parent says, and the indexes agree with
       their tables: else something taken may not be this database's */
    sound = db.bad == 0 && db.known == db.N && rows_agree(&db);
    if(!sound && !last_round)
    {
      free(pieces);
      db_free(&db);
      return 2;
    }
    whole = count == 1 && placed == 1 && sound;
    if(whole)
      stats->whole++;
    else
      stats->broken++;
    if((placed > 1 || (whole && (out->listed == NULL || out->listed(out->ctx, h->at) == 0))) && !stopping(out))
    {
      rebuild_file_t f;
      unsigned int i;
      memset(&f, 0, sizeof(f));
      f.ext = "sqlite";
      f.header = "own";
      f.pieces = pieces;
      f.piece_count = count;
      f.size = db.size;
      f.likely = placed - 1;
      f.parts = pages;
      f.parts_total = used;
      f.first_offset = h->at;
      f.picture = pages == used && sound ? 1.0 : 0.0;
      out->file(out->ctx, &f);
      if(whole)
        stats->missed++;
      else
      {
        stats->joins += placed - 1;
        if(pages == used && sound)
          stats->files++;
        else
          stats->partial++;
      }
      /* a database whose pages all agree keeps its pieces from the others; one that may
         hold another's pieces leaves them to the one they belong to */
      for(i = 0; i < count && sound; i++)
        if(pieces[i].offset != REBUILD_BLANK && claim(sc, pieces[i].offset, pieces[i].offset + pieces[i].length) < 0)
          result = -1;
    }
    DBG("sqlite: %llu: %u pieces, %u blank, %u of %u pages in use (%u in all, %u accounted for)%s, %u tries, %u passes\n",
        (unsigned long long)h->at, placed, count - placed, pages, used, db.N, db.known, sound ? "" : ", unsound",
        db.tries, passes);
    free(pieces);
  }
  db_free(&db);
  return result;
}

/* ---- the plug-in ------------------------------------------------------------------- */

sqlite_ctx_t *sqlite_new(const reader_t *disk, const rebuild_range_t *ranges, const unsigned int range_count,
    const unsigned int block, const uint64_t origin)
{
  sqlite_ctx_t *sc = calloc(1, sizeof(*sc));
  if(sc == NULL)
    return NULL;
  sc->disk = *disk;
  sc->ranges = ranges;
  sc->range_count = range_count;
  sc->block = block;
  sc->origin = origin;
  sc->buf = malloc(65536);
  if(sc->buf == NULL)
  {
    free(sc);
    return NULL;
  }
  return sc;
}

static int by_next(const void *a, const void *b)
{
  const sq_next_t *x = (const sq_next_t *)a;
  const sq_next_t *y = (const sq_next_t *)b;
  if(x->next != y->next)
    return x->next < y->next ? -1 : 1;
  return x->at < y->at ? -1 : x->at > y->at;
}

static int by_at(const void *a, const void *b)
{
  const sq_head_t *x = (const sq_head_t *)a;
  const sq_head_t *y = (const sq_head_t *)b;
  return x->at < y->at ? -1 : x->at > y->at;
}

int sqlite_finish(sqlite_ctx_t *sc, const rebuild_out_t *out, rebuild_chain_stats_t *stats)
{
  size_t i;
  if(sc->page_count > 0)
    qsort(sc->pages, sc->page_count, sizeof(sq_page_t), by_first);
  if(sc->ipage_count > 0)
    qsort(sc->ipages, sc->ipage_count, sizeof(sq_page_t), by_first);
  if(sc->next_count > 0)
    qsort(sc->nexts, sc->next_count, sizeof(sq_next_t), by_next);
  if(sc->trunk_count > 0)
    qsort(sc->trunks, sc->trunk_count, sizeof(sq_next_t), by_next);
  if(sc->head_count > 0)
    qsort(sc->heads, sc->head_count, sizeof(sq_head_t), by_at);
  DBG("sqlite: %zu index pages\n", sc->ipage_count);
  DBG("sqlite: %zu headers, %zu table pages%s, %zu blocks that may be overflow pages%s\n", sc->head_count,
      sc->page_count, sc->full ? " (more not noted)" : "", sc->next_count, sc->nexts_full ? " (more not noted)" : "");
  {
    /* those whose pages all agree first, then the others */
    unsigned char *later = calloc(sc->head_count + 1, 1);
    size_t left = 0;
    size_t done = 0;
    int round;
    if(later == NULL)
      return -1;
    for(round = 0; round < 2; round++)
      for(i = 0; i < sc->head_count; i++)
      {
        int r;
        if(round == 1 && !later[i])
          continue;
        if(stopping(out))
        {
          stats->stopped = 1;
          free(later);
          return 0;
        }
        if(out->progress != NULL)
          out->progress(out->ctx, "databases", ++done, sc->head_count + left);
        if(round == 0)
          stats->found++;
        r = rebuild_db(sc, &sc->heads[i], out, stats, round == 1);
        if(r < 0)
        {
          free(later);
          return -1;
        }
        if(r == 2)
        {
          later[i] = 1;
          left++;
        }
      }
    free(later);
  }
  return 0;
}

int sqlite_no_memory(const sqlite_ctx_t *sc)
{
  return sc->no_memory;
}

void sqlite_free(sqlite_ctx_t *sc)
{
  free(sc->heads);
  free(sc->pages);
  free(sc->ipages);
  free(sc->nexts);
  free(sc->trunks);
  free(sc->claims);
  free(sc->buf);
  free(sc);
}
