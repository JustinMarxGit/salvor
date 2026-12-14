/*
 * salvor-engine — Rebuild fragmented files: PDF documents.
 *
 * A PDF's cross-reference table says where in the file each object starts, and each
 * object starts "12 0 obj". The one read of the space (rebuild_files.c) catalogues every
 * file header, object header, cross-reference section and end ("startxref ... %%EOF").
 * A PDF that lies whole is left to PhotoRec. Any other is followed from its header with
 * its own table: each object where the table puts it, found by its header wherever it
 * lies on the disk, and two pieces are joined only where the object that spans the
 * break reads right across it: PDF's syntax, packed streams unpacking to their
 * checksum (Adler-32), JPEG pictures keeping to their coding's rules. An object that
 * can't be placed is left blank, so the table still points at every other one, and a
 * PDF reader opens what is there.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define _FILE_OFFSET_BITS 64
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zlib.h>
#include "rebuild_int.h"

#ifdef PDF_DEBUG
#define DBG(...) fprintf(stderr, __VA_ARGS__)
#else
#define DBG(...) do { } while(0)
#endif

#define HOLE UINT64_MAX
#define CTX 64u                   /* bytes looked at around a keyword */
#define TAIL_MAX (64u << 20)      /* from a cross-reference section to its file's end */
#define FILE_BUDGET (512ull << 20) /* bytes read and checked for one file */
#define ALL_BUDGET (8ull << 30)   /* and for all of them */
#define SOURCES_MAX 8             /* tables tried for one file */
#define SECTIONS_MAX 32           /* cross-reference sections in one table's chain */
#define CANDS_MAX 32              /* places tried for one object */
#define CHECKS_MAX 256            /* reading states kept along a span */
#define TESTS_MAX 4096            /* breaks tried for one join */
#define WHOLE_SAMPLE 64
#define READ_SIZE (64u << 10)
#define OBJECTS_MAX (8u << 20)    /* object headers catalogued */
#define ENTRIES_MAX (4u << 20)    /* entries in one file's table */
#define SCORE_MAX 16
#define ZOUT 16384u

/* ======================================================================================
   The catalogue.
   ====================================================================================== */

typedef struct
{
  uint64_t at;              /* the first digit of "12 0 obj" on the disk */
  uint32_t num;
  uint32_t gen;
} pobj_t;

typedef struct
{
  uint32_t num;
  uint32_t gen;
  uint32_t res;
  uint32_t index;           /* in objs, which are in disk order */
} pkey_t;

#define LOW_MAX 16

/* An entry in a cross-reference section: where an object starts in the file. */
typedef struct
{
  uint64_t x;
  uint32_t num;
  uint32_t gen;
  uint32_t age;             /* 0 for the newest section */
} pent_t;

typedef struct
{
  uint64_t at;              /* "startxref" */
  uint64_t xref;            /* the offset it gives */
  uint64_t end;             /* after "%%EOF" and its end of line */
  /* worked out when first needed */
  int ready;
  uint64_t adj;             /* the section that ends right before "startxref", or HOLE */
  unsigned int low_count;
  pent_t low[LOW_MAX];      /* the objects that come first in the file, of its sections there */
} pend_t;

typedef struct
{
  uint64_t start;
  uint64_t end;
  uint64_t owner;
} pclaim_t;

struct pdf_ctx
{
  reader_t disk;
  const rebuild_range_t *ranges;
  unsigned int range_count;
  unsigned int block;
  uint64_t origin;
  uint64_t *heads;
  size_t head_count;
  size_t head_room;
  pobj_t *objs;
  size_t obj_count;
  size_t obj_room;
  pkey_t *keys;
  pend_t *ends;
  size_t end_count;
  size_t end_room;
  uint64_t *xrefs;
  size_t xref_count;
  size_t xref_room;
  pclaim_t *claims;
  size_t claim_count;
  size_t claim_room;
  uint64_t scanned_to;
  uint64_t budget;          /* left for all files */
  uint64_t spent;           /* by the file being rebuilt */
  int no_memory;
  int full;                 /* stopped cataloguing objects: too many */
  unsigned char ctxbuf[2 * CTX + 8];
  unsigned char *rbuf;
  unsigned char *zout;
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

static uint32_t res_of(const pdf_ctx_t *pc, const uint64_t x)
{
  return (uint32_t)mod_of((int64_t)(x - pc->origin), pc->block);
}

static int is_ws(const int c)
{
  return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || c == 0;
}

static int is_delim(const int c)
{
  return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{' || c == '}' || c == '/'
    || c == '%';
}

static int is_digit(const int c)
{
  return c >= '0' && c <= '9';
}

/* ---- the space: its ranges, and what files have claimed --------------------------------- */

static const rebuild_range_t *range_of(const pdf_ctx_t *pc, const uint64_t off)
{
  unsigned int a = 0;
  unsigned int b = pc->range_count;
  while(a < b)
  {
    const unsigned int m = (a + b) / 2;
    if(pc->ranges[m].end < off)
      a = m + 1;
    else
      b = m;
  }
  return a < pc->range_count && pc->ranges[a].start <= off ? &pc->ranges[a] : NULL;
}

static size_t claim_after(const pdf_ctx_t *pc, const uint64_t off)
{
  size_t a = 0;
  size_t b = pc->claim_count;
  while(a < b)
  {
    const size_t m = (a + b) / 2;
    if(pc->claims[m].end <= off)
      a = m + 1;
    else
      b = m;
  }
  return a;
}

/* How many bytes from off a file owned by owner may use. */
static uint64_t usable(const pdf_ctx_t *pc, const uint64_t off, const uint64_t owner)
{
  const rebuild_range_t *r = range_of(pc, off);
  uint64_t end;
  size_t k;
  if(r == NULL)
    return 0;
  end = r->end + 1;
  for(k = claim_after(pc, off); k < pc->claim_count && pc->claims[k].start < end; k++)
    if(pc->claims[k].owner != owner)
    {
      if(pc->claims[k].start <= off)
        return 0;
      end = pc->claims[k].start;
      break;
    }
  return end - off;
}

/* How many bytes before off (off itself usable) a file owned by owner may use. */
static uint64_t usable_before(const pdf_ctx_t *pc, const uint64_t off, const uint64_t owner)
{
  const rebuild_range_t *r = range_of(pc, off);
  uint64_t start;
  size_t k;
  if(r == NULL)
    return 0;
  start = r->start;
  for(k = claim_after(pc, start); k < pc->claim_count && pc->claims[k].start <= off; k++)
    if(pc->claims[k].owner != owner)
    {
      if(pc->claims[k].end > off)
        return 0;
      start = pc->claims[k].end;
    }
  return off - start;
}

static int is_claimed(const pdf_ctx_t *pc, const uint64_t off)
{
  const size_t k = claim_after(pc, off);
  return k < pc->claim_count && pc->claims[k].start <= off;
}

static int claim(pdf_ctx_t *pc, const uint64_t start, const uint64_t end, const uint64_t owner)
{
  size_t k;
  if(end <= start)
    return 0;
  if(grow((void **)&pc->claims, &pc->claim_room, pc->claim_count, sizeof(pclaim_t)) < 0)
    return -1;
  k = claim_after(pc, start);
  memmove(&pc->claims[k + 1], &pc->claims[k], (pc->claim_count - k) * sizeof(pclaim_t));
  pc->claims[k].start = start;
  pc->claims[k].end = end;
  pc->claims[k].owner = owner;
  pc->claim_count++;
  return 0;
}

static void unclaim(pdf_ctx_t *pc, const uint64_t owner)
{
  size_t i;
  size_t k = 0;
  for(i = 0; i < pc->claim_count; i++)
    if(pc->claims[i].owner != owner)
      pc->claims[k++] = pc->claims[i];
  pc->claim_count = k;
}

/* ---- watching the read of the space ---------------------------------------------------- */

/* The bytes around at inside its range: at's byte, with *before bytes before it and
   *after from it on; from the chunk when they're in it, else from the disk. */
static const unsigned char *around(pdf_ctx_t *pc, const unsigned char *p, const size_t n, const uint64_t offset,
    const uint64_t at, size_t *before, size_t *after)
{
  const rebuild_range_t *r = range_of(pc, at);
  uint64_t lo;
  uint64_t hi;
  int got;
  if(r == NULL)
    return NULL;
  lo = at - r->start < CTX ? r->start : at - CTX;
  hi = r->end + 1 - at < CTX ? r->end + 1 : at + CTX;
  if(lo >= offset && hi <= offset + n)
  {
    *before = (size_t)(at - lo);
    *after = (size_t)(hi - at);
    return p + (at - offset);
  }
  got = read_at(&pc->disk, pc->ctxbuf, (unsigned int)(hi - lo), lo);
  if(got <= (int)(at - lo))
    return NULL;
  *before = (size_t)(at - lo);
  *after = (size_t)got - (size_t)(at - lo);
  return pc->ctxbuf + (at - lo);
}

/* "12 0 obj" ending with the j at q. */
static void seen_obj(pdf_ctx_t *pc, const unsigned char *q, const size_t before, const size_t after, const uint64_t at)
{
  const long lim = -(long)before;
  long i = -3;
  uint64_t gen = 0;
  uint64_t num = 0;
  uint64_t mul = 1;
  int count = 0;
  if(before < 7 || after < 2 || q[-1] != 'b' || q[-2] != 'o' || (!is_ws(q[1]) && !is_delim(q[1])))
    return;
  while(i >= lim && (q[i] == ' ' || q[i] == '\t' || q[i] == '\r' || q[i] == '\n'))
  {
    i--;
    count++;
  }
  if(count == 0)
    return;
  count = 0;
  while(i >= lim && is_digit(q[i]) && count < 6)
  {
    gen += (uint64_t)(q[i] - '0') * mul;
    mul *= 10;
    i--;
    count++;
  }
  if(count == 0 || count > 5 || gen > 65535)
    return;
  count = 0;
  while(i >= lim && (q[i] == ' ' || q[i] == '\t' || q[i] == '\r' || q[i] == '\n'))
  {
    i--;
    count++;
  }
  if(count == 0)
    return;
  count = 0;
  mul = 1;
  while(i >= lim && is_digit(q[i]) && count < 11)
  {
    num += (uint64_t)(q[i] - '0') * mul;
    mul *= 10;
    i--;
    count++;
  }
  if(count == 0 || count > 10 || num > 0x7FFFFFFFu)
    return;
  if(i >= lim ? (!is_ws(q[i]) && !is_delim(q[i])) : before >= CTX)
    return;
  if(pc->obj_count >= OBJECTS_MAX)
  {
    pc->full = 1;
    return;
  }
  if(grow((void **)&pc->objs, &pc->obj_room, pc->obj_count, sizeof(pobj_t)) < 0)
  {
    pc->no_memory = 1;
    return;
  }
  pc->objs[pc->obj_count].at = at + (uint64_t)(i + 1);
  pc->objs[pc->obj_count].num = (uint32_t)num;
  pc->objs[pc->obj_count].gen = (uint32_t)gen;
  pc->obj_count++;
}

/* "xref" at q: a cross-reference section, or "startxref 1234 %%EOF". */
static void seen_xref(pdf_ctx_t *pc, const unsigned char *q, const size_t before, const size_t after, const uint64_t at)
{
  size_t j = 4;
  size_t k;
  uint64_t v = 0;
  int digits = 0;
  if(after < 6 || memcmp(q, "xref", 4) != 0)
    return;
  if(before >= 5 && memcmp(q - 5, "start", 5) == 0)
  {
    while(j < after && is_ws(q[j]) && q[j] != 0)
      j++;
    if(j == 4)
      return;
    while(j < after && is_digit(q[j]) && digits < 19)
    {
      v = v * 10 + (uint64_t)(q[j] - '0');
      j++;
      digits++;
    }
    if(digits == 0)
      return;
    k = j;
    while(j < after && is_ws(q[j]) && q[j] != 0)
      j++;
    if(j == k || j + 5 > after || memcmp(q + j, "%%EOF", 5) != 0)
      return;
    j += 5;
    if(j < after && q[j] == '\r')
      j++;
    if(j < after && q[j] == '\n')
      j++;
    if(grow((void **)&pc->ends, &pc->end_room, pc->end_count, sizeof(pend_t)) < 0)
    {
      pc->no_memory = 1;
      return;
    }
    memset(&pc->ends[pc->end_count], 0, sizeof(pend_t));
    pc->ends[pc->end_count].at = at - 5;
    pc->ends[pc->end_count].xref = v;
    pc->ends[pc->end_count].end = at + j;
    pc->end_count++;
    return;
  }
  if((before > 0 && q[-1] != '\n' && q[-1] != '\r') || !is_ws(q[4]))
    return;
  while(j < after && is_ws(q[j]))
    j++;
  if(j >= after || !is_digit(q[j]))
    return;
  if(grow((void **)&pc->xrefs, &pc->xref_room, pc->xref_count, sizeof(uint64_t)) < 0)
  {
    pc->no_memory = 1;
    return;
  }
  pc->xrefs[pc->xref_count++] = at;
}

void pdf_chunk(void *ctx, const unsigned char *p, const size_t n, const uint64_t offset, const uint64_t range_end)
{
  pdf_ctx_t *pc = (pdf_ctx_t *)ctx;
  const size_t from = offset < pc->scanned_to ? (size_t)(pc->scanned_to - offset) : 0;
  size_t i;
  uint64_t at;
  (void)range_end;
  if(pc->no_memory || from >= n)
  {
    if(offset + n > pc->scanned_to)
      pc->scanned_to = offset + n;
    return;
  }
  /* a file's header, at a block */
  at = offset + from;
  if(res_of(pc, at) != 0)
    at += pc->block - res_of(pc, at);
  for(; at < offset + n && !pc->no_memory; at += pc->block)
  {
    size_t before;
    size_t after;
    const unsigned char *q = at + 8 <= offset + n ? p + (at - offset) : around(pc, p, n, offset, at, &before, &after);
    if(q == NULL || (q != p + (at - offset) && after < 8))
      continue;
    if(memcmp(q, "%PDF-", 5) == 0 && is_digit(q[5]) && q[6] == '.')
    {
      if(grow((void **)&pc->heads, &pc->head_room, pc->head_count, sizeof(uint64_t)) < 0)
        pc->no_memory = 1;
      else
        pc->heads[pc->head_count++] = at;
    }
  }
  /* object headers: "12 0 obj" */
  for(i = from; i < n && !pc->no_memory;)
  {
    const unsigned char *f = memchr(p + i, 'j', n - i);
    const unsigned char *q;
    size_t before;
    size_t after;
    size_t k;
    if(f == NULL)
      break;
    k = (size_t)(f - p);
    i = k + 1;
    if(k >= 2 && (f[-1] != 'b' || f[-2] != 'o'))
      continue;
    q = around(pc, p, n, offset, offset + k, &before, &after);
    if(q != NULL)
      seen_obj(pc, q, before, after, offset + k);
  }
  /* cross-reference sections and ends */
  for(i = from; i < n && !pc->no_memory;)
  {
    const unsigned char *f = memchr(p + i, 'x', n - i);
    const unsigned char *q;
    size_t before;
    size_t after;
    size_t k;
    if(f == NULL)
      break;
    k = (size_t)(f - p);
    i = k + 1;
    if(k + 4 <= n && (f[1] != 'r' || f[2] != 'e' || f[3] != 'f'))
      continue;
    q = around(pc, p, n, offset, offset + k, &before, &after);
    if(q != NULL)
      seen_xref(pc, q, before, after, offset + k);
  }
  if(offset + n > pc->scanned_to)
    pc->scanned_to = offset + n;
}

static int by_u64(const void *a, const void *b)
{
  const uint64_t x = *(const uint64_t *)a;
  const uint64_t y = *(const uint64_t *)b;
  return x < y ? -1 : x > y;
}

static int by_obj_at(const void *a, const void *b)
{
  const pobj_t *x = (const pobj_t *)a;
  const pobj_t *y = (const pobj_t *)b;
  return x->at < y->at ? -1 : x->at > y->at;
}

static int by_end_at(const void *a, const void *b)
{
  const pend_t *x = (const pend_t *)a;
  const pend_t *y = (const pend_t *)b;
  return x->at < y->at ? -1 : x->at > y->at;
}

static int by_key(const void *a, const void *b)
{
  const pkey_t *x = (const pkey_t *)a;
  const pkey_t *y = (const pkey_t *)b;
  if(x->num != y->num)
    return x->num < y->num ? -1 : 1;
  if(x->gen != y->gen)
    return x->gen < y->gen ? -1 : 1;
  if(x->res != y->res)
    return x->res < y->res ? -1 : 1;
  return x->index < y->index ? -1 : x->index > y->index;
}

/* The first object at or after at, in disk order. */
static size_t obj_from(const pdf_ctx_t *pc, const uint64_t at)
{
  size_t a = 0;
  size_t b = pc->obj_count;
  while(a < b)
  {
    const size_t m = (a + b) / 2;
    if(pc->objs[m].at < at)
      a = m + 1;
    else
      b = m;
  }
  return a;
}

static size_t u64_from(const uint64_t *v, const size_t count, const uint64_t at)
{
  size_t a = 0;
  size_t b = count;
  while(a < b)
  {
    const size_t m = (a + b) / 2;
    if(v[m] < at)
      a = m + 1;
    else
      b = m;
  }
  return a;
}

/* ======================================================================================
   Reading PDF syntax from a buffer (cross-reference sections and their dictionaries).
   ====================================================================================== */

enum { T_EOF, T_INT, T_REAL, T_NAME, T_KEY, T_DICT, T_DEND, T_ARR, T_AEND, T_STR, T_BAD };

typedef struct
{
  const unsigned char *p;
  size_t n;
  size_t i;
} pscan_t;

typedef struct
{
  int type;
  int64_t v;
  size_t s;                 /* where its text starts (a name: after the slash) */
  size_t len;
} ptok_t;

static void skip_ws(pscan_t *b)
{
  while(b->i < b->n)
  {
    const int c = b->p[b->i];
    if(is_ws(c))
      b->i++;
    else if(c == '%')
    {
      while(b->i < b->n && b->p[b->i] != '\r' && b->p[b->i] != '\n')
        b->i++;
    }
    else
      break;
  }
}

static int next_tok(pscan_t *b, ptok_t *t)
{
  int c;
  skip_ws(b);
  t->v = 0;
  t->len = 0;
  t->s = b->i;
  if(b->i >= b->n)
    return t->type = T_EOF;
  c = b->p[b->i];
  if(c == '<' && b->i + 1 < b->n && b->p[b->i + 1] == '<')
  {
    b->i += 2;
    return t->type = T_DICT;
  }
  if(c == '>' && b->i + 1 < b->n && b->p[b->i + 1] == '>')
  {
    b->i += 2;
    return t->type = T_DEND;
  }
  if(c == '[' || c == ']')
  {
    b->i++;
    return t->type = c == '[' ? T_ARR : T_AEND;
  }
  if(c == '<')
  {
    b->i++;
    while(b->i < b->n && b->p[b->i] != '>')
      b->i++;
    if(b->i >= b->n)
      return t->type = T_BAD;
    b->i++;
    return t->type = T_STR;
  }
  if(c == '(')
  {
    int depth = 1;
    b->i++;
    while(b->i < b->n && depth > 0)
    {
      const int d = b->p[b->i];
      if(d == '\\')
        b->i++;
      else if(d == '(')
        depth++;
      else if(d == ')')
        depth--;
      b->i++;
    }
    return t->type = depth == 0 && b->i <= b->n ? T_STR : T_BAD;
  }
  if(c == '/')
  {
    b->i++;
    t->s = b->i;
    while(b->i < b->n && !is_ws(b->p[b->i]) && !is_delim(b->p[b->i]))
      b->i++;
    t->len = b->i - t->s;
    return t->type = T_NAME;
  }
  if(is_delim(c))
  {
    b->i++;
    return t->type = T_BAD;
  }
  while(b->i < b->n && !is_ws(b->p[b->i]) && !is_delim(b->p[b->i]))
    b->i++;
  t->len = b->i - t->s;
  {
    size_t k = 0;
    int neg = 0;
    int digits = 0;
    int dot = 0;
    int64_t v = 0;
    if(t->len > 0 && (b->p[t->s] == '-' || b->p[t->s] == '+'))
    {
      neg = b->p[t->s] == '-';
      k = 1;
    }
    for(; k < t->len; k++)
    {
      const int d = b->p[t->s + k];
      if(is_digit(d))
      {
        if(!dot && v < ((int64_t)1 << 58))
          v = v * 10 + (d - '0');
        digits++;
      }
      else if(d == '.' && !dot)
        dot = 1;
      else
        break;
    }
    if(k == t->len && (digits > 0 || dot))
    {
      t->v = neg ? -v : v;
      return t->type = dot ? T_REAL : T_INT;
    }
  }
  return t->type = T_KEY;
}

static int tok_is(const pscan_t *b, const ptok_t *t, const char *text)
{
  const size_t len = strlen(text);
  return t->len == len && memcmp(b->p + t->s, text, len) == 0;
}

/* Past one value: a dictionary, an array, a reference "12 0 R", or one token. */
static int skip_value(pscan_t *b)
{
  ptok_t t;
  int depth = 0;
  do
  {
    switch(next_tok(b, &t))
    {
      case T_DICT:
      case T_ARR:
        depth++;
        break;
      case T_DEND:
      case T_AEND:
        if(--depth < 0)
          return 0;
        break;
      case T_EOF:
      case T_BAD:
        return 0;
      case T_INT:
        if(depth == 0)
        {
          const size_t keep = b->i;
          ptok_t u;
          if(next_tok(b, &u) == T_INT && next_tok(b, &u) == T_KEY && tok_is(b, &u, "R"))
            return 1;
          b->i = keep;
        }
        break;
      default:
        break;
    }
  } while(depth > 0);
  return 1;
}

/* In the dictionary whose << ends at dict, where key's value starts: 1, or 0 when the
   key isn't there or the dictionary doesn't read right. */
static int dict_get(const pscan_t *b0, const size_t dict, const char *key, size_t *value)
{
  pscan_t b = *b0;
  ptok_t t;
  b.i = dict;
  for(;;)
  {
    next_tok(&b, &t);
    if(t.type != T_NAME)
      return 0;
    if(tok_is(&b, &t, key))
    {
      *value = b.i;
      return 1;
    }
    if(!skip_value(&b))
      return 0;
  }
}

/* A direct integer at value (not a reference). */
static int int_at(const pscan_t *b0, const size_t value, int64_t *v)
{
  pscan_t b = *b0;
  ptok_t t;
  ptok_t u;
  size_t keep;
  b.i = value;
  if(next_tok(&b, &t) != T_INT)
    return 0;
  keep = b.i;
  if(next_tok(&b, &u) == T_INT && next_tok(&b, &u) == T_KEY && tok_is(&b, &u, "R"))
    return 0;
  b.i = keep;
  *v = t.v;
  return 1;
}

static int dict_int(const pscan_t *b, const size_t dict, const char *key, int64_t *v)
{
  size_t value;
  return dict_get(b, dict, key, &value) && int_at(b, value, v);
}

/* ======================================================================================
   Cross-reference sections.
   ====================================================================================== */

typedef struct
{
  pent_t *v;
  size_t count;
  size_t room;
} pents_t;

static int add_ent(pents_t *e, const uint64_t x, const int64_t num, const int64_t gen, const uint32_t age)
{
  if(x == 0 || num <= 0 || num > 0x7FFFFFFF || gen < 0 || gen > 65535)
    return 0;
  if(e->count >= ENTRIES_MAX)
    return -1;
  if(grow((void **)&e->v, &e->room, e->count, sizeof(pent_t)) < 0)
    return -1;
  e->v[e->count].x = x;
  e->v[e->count].num = (uint32_t)num;
  e->v[e->count].gen = (uint32_t)gen;
  e->v[e->count].age = age;
  e->count++;
  return 0;
}

/* What a section says beyond its entries. */
typedef struct
{
  int64_t prev;             /* the older section's offset, or -1 */
  int64_t stm;              /* a hybrid file's cross-reference stream, or -1 */
  size_t end;               /* in the buffer, after it */
  int stream;               /* a cross-reference stream (an object), not a table */
  uint32_t num;             /* its object, when a stream */
  uint32_t gen;
} psect_info_t;

#define FAIL(b) return (b).i >= (b).n ? 2 : 0

/* A classic table ("xref", entries, "trailer" and its dictionary) at the start of p:
   1 read, 0 not, 2 cut short (read more), -1 out of memory. */
static int parse_table(const unsigned char *p, const size_t n, pents_t *e, const uint32_t age, psect_info_t *info)
{
  pscan_t b = { p, n, 0 };
  ptok_t t;
  size_t dict;
  int64_t v;
  if(next_tok(&b, &t) != T_KEY || !tok_is(&b, &t, "xref"))
    FAIL(b);
  for(;;)
  {
    int64_t first;
    int64_t count;
    int64_t j;
    next_tok(&b, &t);
    if(t.type == T_KEY && tok_is(&b, &t, "trailer"))
      break;
    if(t.type != T_INT)
      FAIL(b);
    first = t.v;
    if(next_tok(&b, &t) != T_INT)
      FAIL(b);
    count = t.v;
    if(first < 0 || count < 0 || count > (int64_t)ENTRIES_MAX)
      return 0;
    for(j = 0; j < count; j++)
    {
      int64_t off;
      int64_t gen;
      if(next_tok(&b, &t) != T_INT)
        FAIL(b);
      off = t.v;
      if(next_tok(&b, &t) != T_INT)
        FAIL(b);
      gen = t.v;
      if(next_tok(&b, &t) != T_KEY || t.len != 1 || (p[t.s] != 'n' && p[t.s] != 'f'))
        FAIL(b);
      if(p[t.s] == 'n' && off > 0 && add_ent(e, (uint64_t)off, first + j, gen, age) < 0)
        return -1;
    }
  }
  if(next_tok(&b, &t) != T_DICT)
    FAIL(b);
  dict = b.i;
  {
    pscan_t c = b;
    c.i = t.s;
    if(!skip_value(&c))
      FAIL(c);
  }
  info->prev = dict_int(&b, dict, "Prev", &v) && v > 0 ? v : -1;
  info->stm = dict_int(&b, dict, "XRefStm", &v) && v > 0 ? v : -1;
  b.i = t.s;
  if(!skip_value(&b))
    return 0;
  info->end = b.i;
  info->stream = 0;
  return 1;
}

static int paeth(const int a, const int b, const int c)
{
  const int p = a + b - c;
  const int pa = abs(p - a);
  const int pb = abs(p - b);
  const int pc = abs(p - c);
  return pa <= pb && pa <= pc ? a : (pb <= pc ? b : c);
}

/* A cross-reference stream (PDF 1.5's packed table, an object of its own) at the start
   of p: 1 read, 0 not, 2 cut short (read more), -1 out of memory. */
static int parse_stream(const unsigned char *p, const size_t n, pents_t *e, const uint32_t age, psect_info_t *info)
{
  pscan_t b = { p, n, 0 };
  ptok_t t;
  size_t dict;
  size_t value;
  int64_t num;
  int64_t gen;
  int64_t size;
  int64_t length;
  int64_t v;
  int64_t w[3];
  int64_t index[256];
  int index_count = 0;
  int64_t predictor = 1;
  int64_t columns = 1;
  int flate = 0;
  size_t data;
  unsigned char *out = NULL;
  size_t out_len = 0;
  size_t row;
  int k;
  int result = 0;
  if(next_tok(&b, &t) != T_INT)
    FAIL(b);
  num = t.v;
  if(next_tok(&b, &t) != T_INT)
    FAIL(b);
  gen = t.v;
  if(next_tok(&b, &t) != T_KEY || !tok_is(&b, &t, "obj") || next_tok(&b, &t) != T_DICT)
    FAIL(b);
  dict = b.i;
  {
    pscan_t c = b;
    c.i = dict - 2;
    if(!skip_value(&c))
      FAIL(c);
  }
  if(!dict_get(&b, dict, "Type", &value))
    return 0;
  {
    pscan_t c = b;
    c.i = value;
    if(next_tok(&c, &t) != T_NAME || !tok_is(&c, &t, "XRef"))
      return 0;
  }
  if(!dict_int(&b, dict, "Size", &size) || size <= 0 || size > (int64_t)ENTRIES_MAX
      || !dict_int(&b, dict, "Length", &length) || length <= 0 || !dict_get(&b, dict, "W", &value))
    return 0;
  {
    pscan_t c = b;
    c.i = value;
    if(next_tok(&c, &t) != T_ARR)
      return 0;
    for(k = 0; k < 3; k++)
    {
      if(next_tok(&c, &t) != T_INT || t.v < 0 || t.v > 8)
        return 0;
      w[k] = t.v;
    }
    if(next_tok(&c, &t) != T_AEND || w[1] == 0)
      return 0;
  }
  if(dict_get(&b, dict, "Index", &value))
  {
    pscan_t c = b;
    c.i = value;
    if(next_tok(&c, &t) != T_ARR)
      return 0;
    while(next_tok(&c, &t) == T_INT && index_count < 256)
      index[index_count++] = t.v;
    if(t.type != T_AEND || index_count % 2 != 0)
      return 0;
  }
  else
  {
    index[0] = 0;
    index[1] = size;
    index_count = 2;
  }
  if(dict_get(&b, dict, "Filter", &value))
  {
    pscan_t c = b;
    c.i = value;
    next_tok(&c, &t);
    if(t.type == T_ARR)
      next_tok(&c, &t);
    if(t.type != T_NAME || !tok_is(&c, &t, "FlateDecode"))
      return 0;
    flate = 1;
  }
  if(dict_get(&b, dict, "DecodeParms", &value))
  {
    pscan_t c = b;
    c.i = value;
    if(next_tok(&c, &t) == T_DICT)
    {
      if(dict_int(&c, c.i, "Predictor", &v))
        predictor = v;
      if(dict_int(&c, c.i, "Columns", &v))
        columns = v;
    }
  }
  info->prev = dict_int(&b, dict, "Prev", &v) && v > 0 ? v : -1;
  info->stm = -1;
  b.i = dict - 2;
  if(!skip_value(&b) || next_tok(&b, &t) != T_KEY || !tok_is(&b, &t, "stream"))
    return 0;
  data = b.i;
  if(data < n && p[data] == '\r')
    data++;
  if(data < n && p[data] == '\n')
    data++;
  if(data + (uint64_t)length > n)
    return 2;
  {
    const size_t rowsize = (size_t)(w[0] + w[1] + w[2]);
    size_t want = 0;
    for(k = 0; k < index_count; k += 2)
      want += (size_t)index[k + 1] * rowsize;
    if(predictor >= 10)
    {
      if(columns != (int64_t)rowsize)
        return 0;
      want += want / rowsize;
    }
    else if(predictor != 1)
      return 0;
    if(want == 0 || want > (size_t)ENTRIES_MAX * 25)
      return 0;
    out = malloc(want);
    if(out == NULL)
      return -1;
    if(flate)
    {
      z_stream z;
      int r;
      memset(&z, 0, sizeof(z));
      if(inflateInit(&z) != Z_OK)
      {
        free(out);
        return -1;
      }
      z.next_in = (Bytef *)(p + data);
      z.avail_in = (uInt)length;
      z.next_out = out;
      z.avail_out = (uInt)want;
      r = inflate(&z, Z_FINISH);
      out_len = want - z.avail_out;
      inflateEnd(&z);
      if(r != Z_STREAM_END || out_len != want)
        goto done;
    }
    else
    {
      if((size_t)length != want)
        goto done;
      memcpy(out, p + data, want);
      out_len = want;
    }
    if(predictor >= 10)
    {
      /* PNG's filters, a byte before every row saying which */
      const size_t stride = rowsize + 1;
      size_t r;
      size_t i;
      unsigned char *prev_row = NULL;
      for(r = 0; r * stride < out_len; r++)
      {
        unsigned char *cur = out + r * stride + 1;
        const int filter = cur[-1];
        for(i = 0; i < rowsize; i++)
        {
          const int a = i > 0 ? cur[i - 1] : 0;
          const int up = prev_row != NULL ? prev_row[i] : 0;
          const int c = i > 0 && prev_row != NULL ? prev_row[i - 1] : 0;
          switch(filter)
          {
            case 0: break;
            case 1: cur[i] = (unsigned char)(cur[i] + a); break;
            case 2: cur[i] = (unsigned char)(cur[i] + up); break;
            case 3: cur[i] = (unsigned char)(cur[i] + (a + up) / 2); break;
            case 4: cur[i] = (unsigned char)(cur[i] + paeth(a, up, c)); break;
            default: goto done;
          }
        }
        prev_row = cur;
      }
    }
    row = 0;
    for(k = 0; k < index_count; k += 2)
    {
      int64_t j;
      for(j = 0; j < index[k + 1]; j++, row++)
      {
        const unsigned char *f = predictor >= 10 ? out + row * (rowsize + 1) + 1 : out + row * rowsize;
        uint64_t field[3] = { 1, 0, 0 };
        int m;
        for(m = 0; m < 3; m++)
        {
          int q;
          if(w[m] == 0)
            continue;
          field[m] = 0;
          for(q = 0; q < w[m]; q++)
            field[m] = field[m] << 8 | *f++;
        }
        if(field[0] == 1 && add_ent(e, field[1], index[k] + j, (int64_t)field[2], age) < 0)
        {
          result = -1;
          goto done;
        }
      }
    }
  }
  b.i = data + (size_t)length;
  if(next_tok(&b, &t) != T_KEY || !tok_is(&b, &t, "endstream") || next_tok(&b, &t) != T_KEY || !tok_is(&b, &t, "endobj"))
    goto done;
  info->end = b.i;
  info->stream = 1;
  info->num = (uint32_t)num;
  info->gen = (uint32_t)gen;
  result = 1;
done:
  free(out);
  return result;
}

/* The section at d on the disk, read as far as limit: 1 read, 0 not, -1 out of memory. */
static int read_section(pdf_ctx_t *pc, const uint64_t d, const uint64_t limit, pents_t *e, const uint32_t age,
    psect_info_t *info)
{
  uint64_t most = limit > d ? limit - d : 0;
  uint64_t len = 256u << 10;
  const size_t before = e->count;
  if(most < 8)
    return 0;
  if(most > TAIL_MAX)
    most = TAIL_MAX;
  for(;;)
  {
    unsigned char *buf;
    int got;
    int r;
    if(len > most)
      len = most;
    buf = malloc((size_t)len);
    if(buf == NULL)
      return -1;
    got = read_at(&pc->disk, buf, (unsigned int)len, d);
    if(got < 8)
    {
      free(buf);
      return 0;
    }
    pc->spent += (uint64_t)got;
    r = buf[0] == 'x' ? parse_table(buf, (size_t)got, e, age, info) : parse_stream(buf, (size_t)got, e, age, info);
    free(buf);
    if(r != 2)
      return r;
    e->count = before;
    if(len >= most || (uint64_t)got < len)
      return 0;
    len *= 8;
  }
}

/* Whether "startxref" is where the section's end is followed by its file's end. */
static int ends_at(pdf_ctx_t *pc, const uint64_t d, const psect_info_t *info, const uint64_t at)
{
  unsigned char buf[64];
  uint64_t x = d + info->end;
  int got;
  if(x > at || at - x > sizeof(buf) - 9)
    return 0;
  got = read_at(&pc->disk, buf, (unsigned int)(at - x + 9), x);
  if(got < (int)(at - x + 9))
    return 0;
  {
    size_t i;
    for(i = 0; i < at - x; i++)
      if(!is_ws(buf[i]))
        return 0;
  }
  return memcmp(buf + (at - x), "startxref", 9) == 0;
}

/* ======================================================================================
   A file's table: its objects in file order, with what is known of where they lie.
   ====================================================================================== */

enum { A_START, A_OBJ, A_TABLE };

typedef struct
{
  uint64_t x;               /* in the file */
  uint64_t d;               /* on the disk, when known (HOLE when not) */
  uint32_t num;
  uint32_t gen;
  int kind;
} panchor_t;

typedef struct
{
  panchor_t *a;
  size_t count;
  size_t objects;           /* in its table */
  uint64_t size;            /* the file's */
  unsigned int score;       /* objects found where it says in the file's first piece */
} psource_t;

static void source_free(psource_t *s)
{
  free(s->a);
  memset(s, 0, sizeof(*s));
}

/* Whether the disk at d holds anchor a's start: "12 0 obj", "xref" or "%PDF-". */
static int header_at(pdf_ctx_t *pc, const uint64_t d, const panchor_t *a)
{
  unsigned char h[40];
  const int got = read_at(&pc->disk, h, sizeof(h), d);
  int i = 0;
  uint64_t num = 0;
  uint64_t gen = 0;
  if(a->kind == A_START)
    return got >= 8 && memcmp(h, "%PDF-", 5) == 0;
  if(a->kind == A_TABLE)
    return got >= 5 && memcmp(h, "xref", 4) == 0 && is_ws(h[4]);
  if(got < 8)
    return 0;
  while(i < got && is_digit(h[i]) && i < 10)
    num = num * 10 + (uint64_t)(h[i++] - '0');
  if(i == 0 || i >= got || (h[i] != ' ' && h[i] != '\t' && h[i] != '\r' && h[i] != '\n'))
    return 0;
  while(i < got && (h[i] == ' ' || h[i] == '\t' || h[i] == '\r' || h[i] == '\n'))
    i++;
  {
    const int g = i;
    while(i < got && is_digit(h[i]) && i - g < 5)
      gen = gen * 10 + (uint64_t)(h[i++] - '0');
    if(i == g)
      return 0;
  }
  if(i >= got || (h[i] != ' ' && h[i] != '\t' && h[i] != '\r' && h[i] != '\n'))
    return 0;
  while(i < got && (h[i] == ' ' || h[i] == '\t' || h[i] == '\r' || h[i] == '\n'))
    i++;
  return i + 4 <= got && memcmp(h + i, "obj", 3) == 0 && (is_ws(h[i + 3]) || is_delim(h[i + 3])) && num == a->num
    && gen == a->gen;
}

static int by_ent(const void *a, const void *b)
{
  const pent_t *x = (const pent_t *)a;
  const pent_t *y = (const pent_t *)b;
  if(x->num != y->num)
    return x->num < y->num ? -1 : 1;
  return x->age < y->age ? -1 : x->age > y->age;
}

static int by_anchor(const void *a, const void *b)
{
  const panchor_t *x = (const panchor_t *)a;
  const panchor_t *y = (const panchor_t *)b;
  if(x->x != y->x)
    return x->x < y->x ? -1 : 1;
  /* where both say the same place, the one whose disk is known first */
  return (x->d == HOLE) - (y->d == HOLE);
}

typedef struct
{
  uint64_t x;
  uint64_t d;
  psect_info_t info;
} psect_t;

/* Whether the catalogue has a section's start at d: "xref", or an object's header. */
static int section_at(const pdf_ctx_t *pc, const uint64_t d)
{
  const size_t a = u64_from(pc->xrefs, pc->xref_count, d);
  const size_t b = obj_from(pc, d);
  if(pc->full)
    return 1;
  return (a < pc->xref_count && pc->xrefs[a] == d) || (b < pc->obj_count && pc->objs[b].at == d);
}

/* Whether the catalogue has object num gen's header at d. */
static int object_at(const pdf_ctx_t *pc, const uint64_t d, const uint32_t num, const uint32_t gen)
{
  size_t i;
  if(pc->full)
    return 1;
  for(i = obj_from(pc, d); i < pc->obj_count && pc->objs[i].at == d; i++)
    if(pc->objs[i].num == num && pc->objs[i].gen == gen)
      return 1;
  return 0;
}

/* Whether entries from..count of e have their objects where they say in file s's first
   piece, one after another from the start, with none missing in the block of the last
   one there (a file breaks only between blocks). */
static int fits_first(const pdf_ctx_t *pc, const uint64_t s, const uint64_t first_len, const pents_t *e,
    const size_t from)
{
  pent_t low[LOW_MAX];
  unsigned int count = 0;
  unsigned int i;
  size_t k;
  uint64_t last = 0;
  int found = 0;
  for(k = from; k < e->count; k++)
  {
    unsigned int j = count;
    if(count == LOW_MAX && e->v[k].x >= low[LOW_MAX - 1].x)
      continue;
    if(j == LOW_MAX)
      j--;
    while(j > 0 && low[j - 1].x > e->v[k].x)
    {
      low[j] = low[j - 1];
      j--;
    }
    low[j] = e->v[k];
    if(count < LOW_MAX)
      count++;
  }
  for(i = 0; i < count && low[i].x + 16 <= first_len; i++)
  {
    if(object_at(pc, s + low[i].x, low[i].num, low[i].gen))
    {
      last = low[i].x;
      found = 1;
    }
    else if(low[i].x / pc->block == last / pc->block)
      return 0;
    else
      break;
  }
  return found;
}

/* Where on the disk the section at x in the file is, and its entries: where the
   sections already found put it (in the same piece), in the file's first piece, or a
   section the catalogue has at x's place in a block whose objects come first in the
   file's first piece (an older table, from before an update, in a piece of its own). */
static int locate(pdf_ctx_t *pc, const uint64_t s, const uint64_t first_len, const psect_t *found,
    const size_t found_count, const uint64_t run_lo, const uint64_t run_hi, const uint64_t x, pents_t *e,
    const uint32_t age, psect_t *out)
{
  uint64_t tries[3 + CANDS_MAX];
  int count = 0;
  int fixed;
  int i;
  size_t k;
  const uint32_t r = (uint32_t)(x % pc->block);
  for(k = 0; k < found_count && count < 2; k++)
    if(found[k].d >= run_lo && x <= found[k].x && found[k].d - (found[k].x - x) >= run_lo
        && found[k].x - x <= found[k].d)
      tries[count++] = found[k].d - (found[k].x - x);
  if(x < first_len)
    tries[count++] = s + x;
  fixed = count;
  /* the catalogue's, nearest the newest section first */
  if(!pc->full)
  {
    const uint64_t near = found_count > 0 ? found[0].d : s;
    for(k = 0; k < pc->xref_count && count < 3 + CANDS_MAX; k++)
      if(res_of(pc, pc->xrefs[k]) == r && usable(pc, pc->xrefs[k], s) > 0)
        tries[count++] = pc->xrefs[k];
    for(k = 0; k < pc->obj_count && count < 3 + CANDS_MAX; k++)
      if(res_of(pc, pc->objs[k].at) == r && usable(pc, pc->objs[k].at, s) > 0)
        tries[count++] = pc->objs[k].at;
    for(i = fixed + 1; i < count; i++)
    {
      const uint64_t t = tries[i];
      const uint64_t dt = t > near ? t - near : near - t;
      int j = i;
      while(j > fixed && (tries[j - 1] > near ? tries[j - 1] - near : near - tries[j - 1]) > dt)
      {
        tries[j] = tries[j - 1];
        j--;
      }
      tries[j] = t;
    }
  }
  for(i = 0; i < count; i++)
  {
    const size_t before = e->count;
    uint64_t limit;
    int got;
    int dup = 0;
    for(k = 0; k < (size_t)i; k++)
      if(tries[k] == tries[i])
        dup = 1;
    if(dup || !section_at(pc, tries[i]))
      continue;
    limit = tries[i] >= s && tries[i] < s + first_len ? s + first_len
      : i < fixed ? run_hi : tries[i] + usable(pc, tries[i], s);
    got = read_section(pc, tries[i], limit, e, age, &out->info);
    if(got < 0)
      return -1;
    if(got > 0 && (i < fixed || fits_first(pc, s, first_len, e, before)))
    {
      out->x = x;
      out->d = tries[i];
      return 1;
    }
    e->count = before;
  }
  return 0;
}

static void keep_low(pend_t *en, const pents_t *e, const size_t from)
{
  size_t i;
  for(i = from; i < e->count; i++)
  {
    unsigned int k = en->low_count;
    if(k == LOW_MAX && e->v[i].x >= en->low[LOW_MAX - 1].x)
      continue;
    if(k == LOW_MAX)
      k--;
    while(k > 0 && en->low[k - 1].x > e->v[i].x)
    {
      en->low[k] = en->low[k - 1];
      k--;
    }
    en->low[k] = e->v[i];
    if(en->low_count < LOW_MAX)
      en->low_count++;
  }
}

/* What an end record says once, whatever file it is tried for: the section that ends
   right before it, and the objects that come first among the sections of its chain that
   lie in the same piece. 0, or -1 out of memory. */
static int end_prepare(pdf_ctx_t *pc, pend_t *en)
{
  const rebuild_range_t *r = range_of(pc, en->at);
  pents_t e = { NULL, 0, 0 };
  psect_info_t info;
  uint64_t run_lo;
  size_t a;
  size_t b;
  int tried = 0;
  if(en->ready)
    return 0;
  en->ready = 1;
  en->adj = HOLE;
  en->low_count = 0;
  if(r == NULL)
    return 0;
  run_lo = en->at - r->start > TAIL_MAX ? en->at - TAIL_MAX : r->start;
  a = u64_from(pc->xrefs, pc->xref_count, en->at);
  b = obj_from(pc, en->at);
  while(tried < 8)
  {
    const uint64_t xa = a > 0 && pc->xrefs[a - 1] >= run_lo ? pc->xrefs[a - 1] : 0;
    const uint64_t xb = b > 0 && pc->objs[b - 1].at >= run_lo ? pc->objs[b - 1].at : 0;
    const uint64_t d = xa > xb ? xa : xb;
    int got;
    if(d == 0)
      break;
    if(d == xa)
      a--;
    else
      b--;
    tried++;
    got = read_section(pc, d, en->end, &e, 0, &info);
    if(got < 0)
    {
      free(e.v);
      return -1;
    }
    if(got > 0 && ends_at(pc, d, &info, en->at))
    {
      en->adj = d;
      break;
    }
    e.count = 0;
  }
  if(en->adj != HOLE)
  {
    /* the older sections it points to, where they'd be in the same piece */
    uint64_t x_adj = 0;
    int64_t prev = info.prev;
    uint64_t d_at = en->adj;
    int steps = 0;
    keep_low(en, &e, 0);
    /* the section's own place in the file isn't known yet: when "startxref" names it,
       that is it */
    if(res_of(pc, en->adj) == en->xref % pc->block)
      x_adj = en->xref;
    while(x_adj > 0 && prev > 0 && (uint64_t)prev < x_adj && steps < SECTIONS_MAX)
    {
      const uint64_t d = d_at - (x_adj - (uint64_t)prev);
      const size_t before = e.count;
      int got;
      if(d < run_lo || d > d_at || !section_at(pc, d))
        break;
      got = read_section(pc, d, d_at, &e, (uint32_t)steps + 1, &info);
      if(got < 0)
      {
        free(e.v);
        return -1;
      }
      if(got == 0)
        break;
      keep_low(en, &e, before);
      x_adj = (uint64_t)prev;
      d_at = d;
      prev = info.prev;
      steps++;
    }
  }
  DBG("pdf: end at %llu (xref %llu): section %llu, %u low objects, first %llu\n", (unsigned long long)en->at,
      (unsigned long long)en->xref, (unsigned long long)en->adj, en->low_count,
      (unsigned long long)(en->low_count > 0 ? en->low[0].x : 0));
  free(e.v);
  return 0;
}

/* Whether file s could end with end record en, by the catalogue alone: the section
   "startxref" names in its first piece, or the objects that come first in en's sections
   where they'd be in s's first piece. */
static int may_end(const pdf_ctx_t *pc, const uint64_t s, const pend_t *en, const uint64_t first_len,
    const int contiguous)
{
  unsigned int i;
  if(en->adj == HOLE || (contiguous && en->at <= s))
    return 0;
  uint64_t last = 0;
  int found = 0;
  if(en->xref < first_len && en->xref >= 8 && section_at(pc, s + en->xref))
    return 1;
  if(contiguous)
    return 0;
  /* in file order from the start: a file breaks only between blocks, so an object
     missing in the block of the last one there means the table is another file's */
  for(i = 0; i < en->low_count && en->low[i].x + 16 <= first_len; i++)
  {
    if(object_at(pc, s + en->low[i].x, en->low[i].num, en->low[i].gen))
    {
      last = en->low[i].x;
      found = 1;
    }
    else if(en->low[i].x / pc->block == last / pc->block)
      return 0;
    else
      break;
  }
  return found;
}

/* The table that file s ends with at end record en: its sections, and from them its
   objects. With contiguous, only as if the file lay in one piece from s. 1 made, 0
   not, -1 out of memory. */
static int make_source(pdf_ctx_t *pc, const uint64_t s, pend_t *en, const int contiguous, psource_t *src)
{
  pents_t e = { NULL, 0, 0 };
  psect_t sect[SECTIONS_MAX];
  size_t sect_count = 0;
  uint64_t first_len = usable(pc, s, s);
  uint64_t run_lo;
  uint64_t adj;
  int64_t next[SECTIONS_MAX * 2];
  size_t next_count = 0;
  size_t i;
  int result = 0;
  memset(src, 0, sizeof(*src));
  if(first_len > TAIL_MAX)
    first_len = TAIL_MAX;
  if(end_prepare(pc, en) < 0)
    return -1;
  if(!may_end(pc, s, en, first_len, contiguous))
    return 0;
  adj = en->adj;
  if(contiguous)
    run_lo = s;
  else
  {
    uint64_t before = usable_before(pc, en->at, s);
    if(before > TAIL_MAX)
      before = TAIL_MAX;
    run_lo = en->at - before;
  }
  if(adj < run_lo)
    return 0;
  /* the newest section, where "startxref" says, then each older one */
  next[next_count++] = (int64_t)en->xref;
  while(next_count > 0 && sect_count < SECTIONS_MAX)
  {
    const uint64_t x = (uint64_t)next[--next_count];
    psect_t *t = &sect[sect_count];
    int r;
    for(i = 0; i < sect_count && sect[i].x != x; i++)
      ;
    if(i < sect_count)
      continue;
    if(contiguous ? adj == s + x : res_of(pc, adj) == x % pc->block)
    {
      /* the section that ends the file, if it is this one */
      int used = 0;
      for(i = 0; i < sect_count; i++)
        if(sect[i].d == adj)
          used = 1;
      if(!used)
      {
        const size_t before = e.count;
        r = read_section(pc, adj, en->end, &e, (uint32_t)sect_count, &t->info);
        if(r < 0)
        {
          result = -1;
          goto done;
        }
        if(r > 0)
        {
          t->x = x;
          t->d = adj;
          sect_count++;
          goto chained;
        }
        e.count = before;
      }
    }
    r = locate(pc, s, first_len, sect, sect_count, run_lo, en->end, x, &e, (uint32_t)sect_count, t);
    if(r < 0)
    {
      result = -1;
      goto done;
    }
    if(r == 0)
      continue;
    if(contiguous && t->d != s + x)
      continue;
    sect_count++;
chained:
    if(t->info.prev > 0 && next_count < SECTIONS_MAX * 2)
      next[next_count++] = t->info.prev;
    if(t->info.stm > 0 && next_count < SECTIONS_MAX * 2)
      next[next_count++] = t->info.stm;
  }
  /* the end record's section must be one of them, to know the file's length */
  for(i = 0; i < sect_count && sect[i].d != adj; i++)
    ;
  DBG("pdf: %llu with end %llu: %zu sections, %zu entries%s\n", (unsigned long long)s, (unsigned long long)en->at,
      sect_count, e.count, i == sect_count ? ", not the end's own" : "");
  if(i == sect_count || e.count == 0)
    goto done;
  src->size = sect[i].x + (en->end - adj);
  /* each object once, as the newest section has it */
  qsort(e.v, e.count, sizeof(pent_t), by_ent);
  src->a = malloc((e.count + sect_count + 1) * sizeof(panchor_t));
  if(src->a == NULL)
  {
    result = -1;
    goto done;
  }
  src->a[0].x = 0;
  src->a[0].d = s;
  src->a[0].kind = A_START;
  src->a[0].num = src->a[0].gen = 0;
  src->count = 1;
  for(i = 0; i < e.count; i++)
  {
    if(i > 0 && e.v[i].num == e.v[i - 1].num)
      continue;
    if(e.v[i].x < 8 || e.v[i].x >= src->size)
      continue;
    src->a[src->count].x = e.v[i].x;
    src->a[src->count].d = HOLE;
    src->a[src->count].num = e.v[i].num;
    src->a[src->count].gen = e.v[i].gen;
    src->a[src->count].kind = A_OBJ;
    src->count++;
  }
  for(i = 0; i < sect_count; i++)
  {
    panchor_t *a = &src->a[src->count++];
    a->x = sect[i].x;
    a->d = sect[i].d;
    a->kind = sect[i].info.stream ? A_OBJ : A_TABLE;
    a->num = sect[i].info.num;
    a->gen = sect[i].info.gen;
  }
  qsort(src->a + 1, src->count - 1, sizeof(panchor_t), by_anchor);
  {
    size_t k = 1;
    for(i = 1; i < src->count; i++)
      if(src->a[i].x != src->a[k - 1].x)
        src->a[k++] = src->a[i];
    src->count = k;
  }
  src->objects = 0;
  for(i = 1; i < src->count; i++)
    if(src->a[i].kind == A_OBJ)
      src->objects++;
  /* objects where the table says in the first piece, one after another from the start;
     one missing in the block of the last one there: the table is another file's */
  {
    uint64_t last = 0;
    for(i = 1; i < src->count && src->a[i].x + 16 <= first_len && src->score < 256; i++)
    {
      if((src->a[i].d == HOLE || src->a[i].d == s + src->a[i].x) && header_at(pc, s + src->a[i].x, &src->a[i]))
      {
        src->score++;
        last = src->a[i].x;
      }
      else if(src->a[i].x / pc->block == last / pc->block)
      {
        src->score = 0;
        break;
      }
      else
        break;
    }
  }
  DBG("pdf: %llu with end %llu: %zu anchors, score %u\n", (unsigned long long)s, (unsigned long long)en->at,
      src->count, src->score);
  if(src->count < 2 || src->score == 0)
    goto done;
  result = 1;
done:
  free(e.v);
  if(result != 1)
    source_free(src);
  return result;
}

/* ======================================================================================
   Checking that a span of the file reads as PDF: syntax outside streams, and inside
   them what their filter allows (Flate unpacking to its Adler-32, JPEG's coding rules,
   hexadecimal and ASCII85 digits).
   ====================================================================================== */

enum { M_TOP, M_COMMENT, M_TOKEN, M_NAME, M_STRING, M_HEX, M_LT, M_GT, M_EOL, M_DATA };
enum { F_NONE, F_FLATE, F_DCT, F_HEX, F_A85 };
enum { K_INT = 1, K_OTHER };
enum { D_START, D_START2, D_MARKER, D_TYPE, D_LEN1, D_LEN2, D_SKIP, D_SCAN, D_SCAN_FF, D_END };

typedef struct
{
  uint64_t pos;             /* in the file: the next byte */
  uint64_t ok_to;           /* just after the last object read right to "endobj" */
  int mode;
  int in_obj;
  int after_stream;
  int last_dend;            /* the last token closed the object's dictionary */
  int depth;
  unsigned char open[32];
  int strdepth;
  int esc;
  unsigned char tok[32];
  int toklen;
  int prev1;
  int prev2;
  int key_filter;           /* the last name in the object's dictionary was /Filter */
  int filter;
  int filter_set;
  int match;                /* of "endstream" */
  int done;                 /* the stream's data has ended as its filter says */
  z_stream z;
  int zlive;
  int dct;
  uint32_t dct_left;
  int dct_marker;
  int hexdone;
  int err;
} plex_t;

static void lex_init(plex_t *L, const uint64_t pos)
{
  memset(L, 0, sizeof(*L));
  L->pos = pos;
  L->ok_to = pos;
}

static void lex_free(plex_t *L)
{
  if(L->zlive)
    inflateEnd(&L->z);
  L->zlive = 0;
}

static int lex_copy(plex_t *to, const plex_t *from)
{
  *to = *from;
  to->zlive = 0;
  if(from->zlive)
  {
    if(inflateCopy(&to->z, (z_streamp)&from->z) != Z_OK)
      return -1;
    to->zlive = 1;
  }
  return 0;
}

static int lex_clean(const plex_t *L)
{
  return !L->err && L->mode == M_TOP && !L->in_obj && L->depth == 0;
}

static int name_is(const plex_t *L, const char *name)
{
  const size_t len = strlen(name);
  return (size_t)L->toklen == len && memcmp(L->tok, name, len) == 0;
}

/* A name has ended. */
static void lex_name(plex_t *L)
{
  if(L->in_obj && L->depth == 1 && L->open[0] == '<')
  {
    if(L->key_filter)
    {
      if(!L->filter_set)
      {
        L->filter = name_is(L, "FlateDecode") || name_is(L, "Fl") ? F_FLATE
          : name_is(L, "DCTDecode") || name_is(L, "DCT") ? F_DCT
          : name_is(L, "ASCIIHexDecode") || name_is(L, "AHx") ? F_HEX
          : name_is(L, "ASCII85Decode") || name_is(L, "A85") ? F_A85 : F_NONE;
        L->filter_set = 1;
      }
      L->key_filter = 0;
    }
    else
      L->key_filter = name_is(L, "Filter");
  }
  else if(L->in_obj && L->depth == 2 && L->open[0] == '<' && L->open[1] == '[' && L->key_filter && !L->filter_set)
  {
    L->filter = name_is(L, "FlateDecode") || name_is(L, "Fl") ? F_FLATE
      : name_is(L, "DCTDecode") || name_is(L, "DCT") ? F_DCT : F_NONE;
    L->filter_set = 1;
  }
  L->prev2 = L->prev1;
  L->prev1 = K_OTHER;
  L->last_dend = 0;
}

/* A token of regular characters has ended: a number or a keyword. 0 when it's neither,
   or out of place. c is the byte that ended it. */
static int lex_token(plex_t *L, const int c)
{
  int i = 0;
  int digits = 0;
  int dot = 0;
  int kind = K_OTHER;
  if(L->toklen > 0 && (L->tok[0] == '+' || L->tok[0] == '-'))
    i = 1;
  for(; i < L->toklen; i++)
  {
    if(is_digit(L->tok[i]))
      digits++;
    else if(L->tok[i] == '.' && !dot)
      dot = 1;
    else
      break;
  }
  if(i == L->toklen && (digits > 0 || dot))
  {
    if(!dot)
      kind = K_INT;
  }
  else if(name_is(L, "obj"))
  {
    if(L->in_obj || L->depth != 0 || L->prev1 != K_INT || L->prev2 != K_INT)
      return 0;
    L->in_obj = 1;
    L->filter = F_NONE;
    L->filter_set = 0;
    L->key_filter = 0;
    L->after_stream = 0;
  }
  else if(name_is(L, "endobj"))
  {
    if(!L->in_obj || L->depth != 0)
      return 0;
    L->in_obj = 0;
    L->ok_to = L->pos;
  }
  else if(name_is(L, "R"))
  {
    if(L->prev1 != K_INT || L->prev2 != K_INT)
      return 0;
  }
  else if(name_is(L, "stream"))
  {
    if(!L->in_obj || L->depth != 0 || !L->last_dend)
      return 0;
    if(c == '\n')
      L->mode = M_DATA;
    else if(c == '\r')
      L->mode = M_EOL;
    else
      return 0;
    L->match = 0;
    L->done = 0;
    L->dct = D_START;
    L->hexdone = 0;
    L->prev1 = L->prev2 = K_OTHER;
    L->last_dend = 0;
    return 2;
  }
  else if(name_is(L, "endstream"))
  {
    if(!L->after_stream)
      return 0;
    L->after_stream = 0;
  }
  else if(name_is(L, "true") || name_is(L, "false") || name_is(L, "null"))
    ;
  else if(name_is(L, "xref") || name_is(L, "trailer") || name_is(L, "startxref") || name_is(L, "n") || name_is(L, "f"))
  {
    if(L->in_obj)
      return 0;
  }
  else
    return 0;
  if(L->key_filter && L->depth == 1)
    L->key_filter = 0;
  L->prev2 = L->prev1;
  L->prev1 = kind;
  L->last_dend = 0;
  return 1;
}

/* Bytes of stream data through the filter's check: 0 when they break its rules. */
static int filter_feed(plex_t *L, unsigned char *zout, const unsigned char *p, size_t n, size_t *bad)
{
  size_t i;
  *bad = 0;
  if(L->done)
  {
    /* after the data has ended, only the end of line before "endstream" */
    for(i = 0; i < n; i++)
      if(p[i] != '\r' && p[i] != '\n' && p[i] != ' ' && p[i] != '\t')
      {
        *bad = i;
        return 0;
      }
    return 1;
  }
  switch(L->filter)
  {
    case F_FLATE:
      if(!L->zlive)
      {
        memset(&L->z, 0, sizeof(L->z));
        if(inflateInit(&L->z) != Z_OK)
          return 0;
        L->zlive = 1;
      }
      L->z.next_in = (Bytef *)p;
      L->z.avail_in = (uInt)n;
      while(L->z.avail_in > 0)
      {
        int r;
        L->z.next_out = zout;
        L->z.avail_out = ZOUT;
        r = inflate(&L->z, Z_NO_FLUSH);
        if(r == Z_STREAM_END)
        {
          const size_t used = n - L->z.avail_in;
          inflateEnd(&L->z);
          L->zlive = 0;
          L->done = 1;
          if(filter_feed(L, zout, p + used, n - used, bad))
            return 1;
          *bad += used;
          return 0;
        }
        if(r != Z_OK && !(r == Z_BUF_ERROR && L->z.avail_in == 0))
        {
          *bad = n - L->z.avail_in;
          return 0;
        }
      }
      return 1;
    case F_DCT:
      for(i = 0; i < n; i++)
      {
        const int c = p[i];
        switch(L->dct)
        {
          case D_START:
            if(c != 0xFF)
              goto dct_bad;
            L->dct = D_START2;
            break;
          case D_START2:
            if(c != 0xD8)
              goto dct_bad;
            L->dct = D_MARKER;
            break;
          case D_MARKER:
            if(c != 0xFF)
              goto dct_bad;
            L->dct = D_TYPE;
            break;
          case D_TYPE:
            if(c == 0xFF)
              break;
            if(c == 0xD9)
            {
              L->dct = D_END;
              L->done = 1;
              if(filter_feed(L, zout, p + i + 1, n - i - 1, bad))
                return 1;
              *bad += i + 1;
              return 0;
            }
            if(c == 0x00 || c == 0xD8)
              goto dct_bad;
            if((c >= 0xD0 && c <= 0xD7) || c == 0x01)
            {
              L->dct = D_MARKER;
              break;
            }
            L->dct_marker = c;
            L->dct = D_LEN1;
            break;
          case D_LEN1:
            L->dct_left = (uint32_t)c << 8;
            L->dct = D_LEN2;
            break;
          case D_LEN2:
            L->dct_left |= (uint32_t)c;
            if(L->dct_left < 2)
              goto dct_bad;
            L->dct_left -= 2;
            L->dct = L->dct_left > 0 ? D_SKIP : (L->dct_marker == 0xDA ? D_SCAN : D_MARKER);
            break;
          case D_SKIP:
          {
            const size_t take = n - i < L->dct_left ? n - i : L->dct_left;
            L->dct_left -= (uint32_t)take;
            i += take - 1;
            if(L->dct_left == 0)
              L->dct = L->dct_marker == 0xDA ? D_SCAN : D_MARKER;
            break;
          }
          case D_SCAN:
          {
            const unsigned char *f = memchr(p + i, 0xFF, n - i);
            if(f == NULL)
              i = n - 1;
            else
            {
              i = (size_t)(f - p);
              L->dct = D_SCAN_FF;
            }
            break;
          }
          case D_SCAN_FF:
            if(c == 0x00 || (c >= 0xD0 && c <= 0xD7))
              L->dct = D_SCAN;
            else if(c == 0xFF)
              ;
            else if(c == 0xD9)
            {
              L->dct = D_END;
              L->done = 1;
              if(filter_feed(L, zout, p + i + 1, n - i - 1, bad))
                return 1;
              *bad += i + 1;
              return 0;
            }
            else if(c == 0xC4 || c == 0xDA || c == 0xDB || c == 0xDD)
            {
              /* progressive: more tables, then another scan */
              L->dct_marker = c;
              L->dct = D_LEN1;
            }
            else
              goto dct_bad;
            break;
          default:
            goto dct_bad;
        }
      }
      return 1;
dct_bad:
      *bad = i;
      return 0;
    case F_HEX:
      for(i = 0; i < n; i++)
      {
        const int c = p[i];
        if(c == '>')
        {
          L->done = 1;
          if(filter_feed(L, zout, p + i + 1, n - i - 1, bad))
            return 1;
          *bad += i + 1;
          return 0;
        }
        if(!is_ws(c) && !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
        {
          *bad = i;
          return 0;
        }
      }
      return 1;
    case F_A85:
      for(i = 0; i < n; i++)
      {
        const int c = p[i];
        if(L->hexdone)
        {
          if(c != '>')
          {
            *bad = i;
            return 0;
          }
          L->done = 1;
          if(filter_feed(L, zout, p + i + 1, n - i - 1, bad))
            return 1;
          *bad += i + 1;
          return 0;
        }
        if(c == '~')
          L->hexdone = 1;
        else if(!is_ws(c) && !(c >= '!' && c <= 'u') && c != 'z')
        {
          *bad = i;
          return 0;
        }
      }
      return 1;
    default:
      return 1;
  }
}

static const char endstream[] = "endstream";

/* The stream's data has ended at "endstream": 0 when its filter says it hadn't. */
static int stream_ended(plex_t *L)
{
  if(L->filter != F_NONE && !L->done)
    return 0;
  if(L->zlive)
    inflateEnd(&L->z);
  L->zlive = 0;
  L->after_stream = 1;
  L->mode = M_TOP;
  L->toklen = 9;
  memcpy(L->tok, endstream, 9);
  return 1;
}

/* Reads n bytes on: how many read right (n when all did). */
static size_t lex_feed(plex_t *L, unsigned char *zout, const unsigned char *p, const size_t n)
{
  size_t i = 0;
  while(i < n)
  {
    const int c = p[i];
    switch(L->mode)
    {
      case M_DATA:
      {
        /* stream data, up to "endstream"; what could be its start is held back */
        if(L->match == 0)
        {
          const unsigned char *f = memchr(p + i, 'e', n - i);
          const size_t run = f == NULL ? n - i : (size_t)(f - (p + i));
          size_t bad;
          if(run > 0)
          {
            if(!filter_feed(L, zout, p + i, run, &bad))
            {
              L->pos += bad;
              L->err = 1;
              return i + bad;
            }
            i += run;
            L->pos += run;
            continue;
          }
        }
        if(c == (unsigned char)endstream[L->match])
        {
          L->match++;
          i++;
          L->pos++;
          if(L->match == 9)
          {
            if(!stream_ended(L))
            {
              L->err = 1;
              return i - 1;
            }
            /* "endstream" read: the token's end comes with the next byte */
            L->mode = M_TOKEN;
          }
          continue;
        }
        if(L->match > 0)
        {
          size_t bad;
          const int held = L->match;
          L->match = 0;
          if(!filter_feed(L, zout, (const unsigned char *)endstream, (size_t)held, &bad))
          {
            L->err = 1;
            return i;
          }
          continue;
        }
        {
          size_t bad;
          if(!filter_feed(L, zout, p + i, 1, &bad))
          {
            L->err = 1;
            return i;
          }
          i++;
          L->pos++;
        }
        continue;
      }
      case M_EOL:
        L->mode = M_DATA;
        if(c == '\n')
        {
          i++;
          L->pos++;
        }
        continue;
      case M_COMMENT:
        if(c == '\r' || c == '\n')
        {
          L->mode = M_TOP;
          if(!L->in_obj && L->depth == 0)
            L->ok_to = L->pos + 1;
        }
        i++;
        L->pos++;
        continue;
      case M_STRING:
        if(L->esc)
          L->esc = 0;
        else if(c == '\\')
          L->esc = 1;
        else if(c == '(')
          L->strdepth++;
        else if(c == ')' && --L->strdepth == 0)
        {
          L->mode = M_TOP;
          L->prev2 = L->prev1;
          L->prev1 = K_OTHER;
          L->last_dend = 0;
        }
        i++;
        L->pos++;
        continue;
      case M_HEX:
        if(c == '>')
        {
          L->mode = M_TOP;
          L->prev2 = L->prev1;
          L->prev1 = K_OTHER;
          L->last_dend = 0;
        }
        else if(!(is_ws(c) && c != 0) && !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
        {
          L->err = 1;
          return i;
        }
        i++;
        L->pos++;
        continue;
      case M_LT:
        if(c == '<')
        {
          if(L->depth >= (int)sizeof(L->open))
          {
            L->err = 1;
            return i;
          }
          L->open[L->depth++] = '<';
          L->mode = M_TOP;
          L->prev1 = L->prev2 = K_OTHER;
          L->last_dend = 0;
          i++;
          L->pos++;
        }
        else
          L->mode = M_HEX;
        continue;
      case M_GT:
        if(c != '>' || L->depth == 0 || L->open[L->depth - 1] != '<')
        {
          L->err = 1;
          return i;
        }
        L->depth--;
        L->mode = M_TOP;
        L->prev1 = L->prev2 = K_OTHER;
        L->last_dend = L->depth == 0;
        if(L->depth < 1)
          L->key_filter = 0;
        i++;
        L->pos++;
        continue;
      case M_NAME:
        if(!is_ws(c) && !is_delim(c))
        {
          if(L->toklen < (int)sizeof(L->tok))
            L->tok[L->toklen] = (unsigned char)c;
          L->toklen++;
          i++;
          L->pos++;
          continue;
        }
        if(L->toklen > (int)sizeof(L->tok))
          L->toklen = (int)sizeof(L->tok);
        lex_name(L);
        L->mode = M_TOP;
        continue;
      case M_TOKEN:
        if(!is_ws(c) && !is_delim(c))
        {
          if(c < 0x21 || c > 0x7E || L->toklen >= (int)sizeof(L->tok))
          {
            L->err = 1;
            return i;
          }
          L->tok[L->toklen++] = (unsigned char)c;
          i++;
          L->pos++;
          continue;
        }
        {
          const int r = lex_token(L, c);
          if(r == 0)
          {
            L->err = 1;
            return i;
          }
          if(r == 2)
          {
            /* "stream" and its end of line */
            i++;
            L->pos++;
            continue;
          }
        }
        L->mode = M_TOP;
        continue;
      default:
        break;
    }
    /* between tokens */
    if(c == 0 || (c < 0x20 && !is_ws(c)) || c >= 0x7F)
    {
      L->err = 1;
      return i;
    }
    if(is_ws(c))
      ;
    else if(c == '%')
      L->mode = M_COMMENT;
    else if(c == '/')
    {
      L->mode = M_NAME;
      L->toklen = 0;
    }
    else if(c == '(')
    {
      L->mode = M_STRING;
      L->strdepth = 1;
      L->esc = 0;
    }
    else if(c == '<')
      L->mode = M_LT;
    else if(c == '>')
      L->mode = M_GT;
    else if(c == '[')
    {
      if(L->depth >= (int)sizeof(L->open))
      {
        L->err = 1;
        return i;
      }
      L->open[L->depth++] = '[';
      L->prev1 = L->prev2 = K_OTHER;
      L->last_dend = 0;
    }
    else if(c == ']')
    {
      if(L->depth == 0 || L->open[L->depth - 1] != '[')
      {
        L->err = 1;
        return i;
      }
      L->depth--;
      L->prev1 = L->prev2 = K_OTHER;
      L->last_dend = 0;
    }
    else if(c == ')' || c == '{' || c == '}')
    {
      L->err = 1;
      return i;
    }
    else
    {
      L->mode = M_TOKEN;
      L->toklen = 1;
      L->tok[0] = (unsigned char)c;
    }
    i++;
    L->pos++;
  }
  return n;
}

/* States kept as a span is read: at from, then every step bytes of the file (a multiple
   of the block), the latest size of them. */
typedef struct
{
  plex_t *v;
  unsigned int first;
  unsigned int count;
  unsigned int size;
  uint64_t from;
  uint64_t step;
} pring_t;

static int ring_init(pring_t *r, const unsigned int size, const uint64_t from, const uint64_t step)
{
  r->v = malloc(size * sizeof(plex_t));
  r->first = r->count = 0;
  r->size = size;
  r->from = from;
  r->step = step;
  return r->v == NULL ? -1 : 0;
}

static void ring_clear(pring_t *r)
{
  unsigned int i;
  for(i = 0; i < r->count; i++)
    lex_free(&r->v[(r->first + i) % r->size]);
  r->count = 0;
  r->first = 0;
}

static void ring_free(pring_t *r)
{
  ring_clear(r);
  free(r->v);
  r->v = NULL;
}

static int ring_keep(pring_t *r, const plex_t *L)
{
  plex_t *slot;
  if(L->pos < r->from || (L->pos - r->from) % r->step != 0)
    return 0;
  if(r->count == r->size)
  {
    lex_free(&r->v[r->first]);
    r->first = (r->first + 1) % r->size;
    r->count--;
  }
  slot = &r->v[(r->first + r->count) % r->size];
  if(lex_copy(slot, L) < 0)
    return -1;
  r->count++;
  return 0;
}

static const plex_t *ring_at(const pring_t *r, const uint64_t pos)
{
  unsigned int i;
  for(i = 0; i < r->count; i++)
    if(r->v[(r->first + i) % r->size].pos == pos)
      return &r->v[(r->first + i) % r->size];
  return NULL;
}

/* The latest state kept at or before pos. */
static const plex_t *ring_before(const pring_t *r, const uint64_t pos)
{
  const plex_t *best = NULL;
  unsigned int i;
  for(i = 0; i < r->count; i++)
  {
    const plex_t *v = &r->v[(r->first + i) % r->size];
    if(v->pos <= pos && (best == NULL || v->pos > best->pos))
      best = v;
  }
  return best;
}

/* Reads len bytes of the disk from at on, as the file from L->pos on: 1 when they read
   right, 0 not (L->pos where they went wrong), -1 out of memory. With ring, keeps the
   state at the blocks of the file it asks for. */
static int lex_run(pdf_ctx_t *pc, plex_t *L, uint64_t at, uint64_t len, pring_t *ring)
{
  while(len > 0)
  {
    const unsigned int want = len > READ_SIZE ? READ_SIZE : (unsigned int)len;
    const int got = read_at(&pc->disk, pc->rbuf, want, at);
    size_t off = 0;
    if(got <= 0)
    {
      L->err = 1;
      return 0;
    }
    if(pc->spent > FILE_BUDGET || pc->budget < pc->spent)
    {
      L->err = 1;
      return 0;
    }
    pc->spent += (uint64_t)got;
    while(off < (size_t)got)
    {
      size_t take = (size_t)got - off;
      size_t used;
      if(ring != NULL)
      {
        const uint64_t to_block = pc->block - L->pos % pc->block;
        if(L->pos % pc->block == 0 && ring_keep(ring, L) < 0)
          return -1;
        if(take > to_block)
          take = (size_t)to_block;
      }
      used = lex_feed(L, pc->zout, pc->rbuf + off, take);
      if(used < take || L->err)
      {
        L->err = 1;
        return 0;
      }
      off += take;
    }
    at += (uint64_t)got;
    len -= (uint64_t)got;
  }
  if(ring != NULL && L->pos % pc->block == 0 && ring_keep(ring, L) < 0)
    return -1;
  return 1;
}

/* ======================================================================================
   Following a file: each object where its table says, joining pieces where an object
   reads right across the break.
   ====================================================================================== */

typedef struct
{
  uint64_t from;            /* in the file */
  uint64_t at;              /* on the disk, or HOLE */
} pseg_t;

typedef struct
{
  pseg_t *v;
  size_t count;
  size_t room;
  unsigned int joins;
  unsigned int proven;      /* of them, inside a packed stream read on to its checksum */
  unsigned int holes;
  size_t placed;            /* objects placed */
  int complete;
} pmap_t;

static int map_add(pmap_t *m, const uint64_t from, const uint64_t at)
{
  if(m->count > 0 && m->v[m->count - 1].from == from)
  {
    m->v[m->count - 1].at = at;
    return 0;
  }
  if(grow((void **)&m->v, &m->room, m->count, sizeof(pseg_t)) < 0)
    return -1;
  m->v[m->count].from = from;
  m->v[m->count].at = at;
  m->count++;
  return 0;
}

/* Whether disk bytes start to end are in a piece the file already has. */
static int in_map(const pmap_t *m, const uint64_t start, const uint64_t end, const uint64_t open_end)
{
  size_t i;
  for(i = 0; i < m->count; i++)
  {
    const uint64_t len = i + 1 < m->count ? m->v[i + 1].from - m->v[i].from : open_end - m->v[i].from;
    if(m->v[i].at == HOLE)
      continue;
    if(start < m->v[i].at + len && m->v[i].at < end)
      return 1;
  }
  return 0;
}

/* Places on the disk where anchor a could start, for file owner. */
static size_t places_for(pdf_ctx_t *pc, const panchor_t *a, const uint64_t owner, uint64_t *v)
{
  size_t count = 0;
  const uint32_t r = (uint32_t)(a->x % pc->block);
  if(a->d != HOLE)
  {
    if(usable(pc, a->d, owner) > 0)
      v[count++] = a->d;
    return count;
  }
  if(a->kind == A_TABLE)
  {
    size_t i;
    for(i = 0; i < pc->xref_count && count < CANDS_MAX; i++)
      if(res_of(pc, pc->xrefs[i]) == r && usable(pc, pc->xrefs[i], owner) > 0)
        v[count++] = pc->xrefs[i];
    return count;
  }
  {
    pkey_t key = { a->num, a->gen, r, 0 };
    size_t lo = 0;
    size_t hi = pc->obj_count;
    while(lo < hi)
    {
      const size_t m = (lo + hi) / 2;
      if(by_key(&pc->keys[m], &key) < 0)
        lo = m + 1;
      else
        hi = m;
    }
    for(; lo < pc->obj_count && count < CANDS_MAX; lo++)
    {
      const pkey_t *k = &pc->keys[lo];
      const uint64_t at = pc->objs[k->index].at;
      if(k->num != a->num || k->gen != a->gen || k->res != r)
        break;
      if(usable(pc, at, owner) > 0)
        v[count++] = at;
    }
  }
  return count;
}

/* How many anchors after k sit where the table says if k is at p, all in one run. */
static unsigned int score_at(pdf_ctx_t *pc, const psource_t *src, const size_t k, const uint64_t p, const uint64_t owner)
{
  const uint64_t room = usable(pc, p, owner);
  unsigned int n = 0;
  size_t j;
  for(j = k + 1; j < src->count && n < SCORE_MAX; j++)
  {
    const uint64_t q = p + (src->a[j].x - src->a[k].x);
    if(src->a[j].x - src->a[k].x + 8 > room || (src->a[j].d != HOLE && src->a[j].d != q) || !header_at(pc, q, &src->a[j]))
      break;
    n++;
  }
  return n;
}

typedef struct
{
  uint64_t p;
  uint64_t b;
  unsigned int score;
  int proven;               /* the break is in a packed stream, read on to its Adler-32 */
} ppass_t;

/* Object prev is at dk[prev], and the file breaks before anchor k: the piece that
   carries it on, and where the break is. The old piece is read once, keeping states
   along it; each place anchor k could be is tried with every break its piece leaves
   room for, latest first, the state at each rebuilt from the nearest one kept (packed
   data can read on a long way past a break before it goes wrong). 1 joined (in m), 0
   not (*ok_to: where what read right from prev ends), -1 out of memory. */
static int find_join(pdf_ctx_t *pc, const uint64_t owner, const psource_t *src, const size_t prev, const size_t k,
    uint64_t *dk, pmap_t *m, uint64_t *ok_to)
{
  const panchor_t *ap = &src->a[prev];
  const panchor_t *ak = &src->a[k];
  const unsigned int block = pc->block;
  const uint64_t span = ak->x - ap->x;
  const uint64_t lo_b = (ap->x / block + 1) * block;
  uint64_t old_len = usable(pc, dk[prev], owner);
  uint64_t places[CANDS_MAX];
  uint64_t lowest[CANDS_MAX];
  size_t place_count;
  pring_t marks;
  pring_t near;
  ppass_t passes[8];
  unsigned int pass_count = 0;
  unsigned int tests = 0;
  uint64_t step;
  uint64_t f;
  uint64_t hi_b;
  uint64_t bottom = UINT64_MAX;
  uint64_t b;
  plex_t L;
  size_t i;
  int r;
  int result = 0;
  *ok_to = ap->x;
  if(old_len > span)
    old_len = span;
  if(lo_b >= ak->x)
    return 0;
  step = (uint64_t)block * 16;
  while((ak->x - lo_b) / step >= CHECKS_MAX)
    step *= 2;
  if(ring_init(&marks, CHECKS_MAX + 1, lo_b, step) < 0)
    return -1;
  if(ring_init(&near, (unsigned int)(step / block) + 1, 0, block) < 0)
  {
    ring_free(&marks);
    return -1;
  }
  lex_init(&L, ap->x);
  r = lex_run(pc, &L, dk[prev], old_len, &marks);
  f = r > 0 ? ap->x + old_len : L.pos;
  *ok_to = L.ok_to;
  lex_free(&L);
  if(r < 0)
  {
    result = -1;
    goto done;
  }
  place_count = places_for(pc, ak, owner, places);
  /* how far back each place's piece could start */
  for(i = 0; i < place_count; i++)
  {
    const uint64_t room = usable_before(pc, places[i], owner);
    uint64_t lo = room >= ak->x - lo_b ? lo_b : (ak->x - room + block - 1) / block * block;
    lowest[i] = lo;
    if(lo < bottom)
      bottom = lo;
  }
  hi_b = f / block * block;
  if(hi_b >= ak->x)
    hi_b = (ak->x - 1) / block * block;
  for(b = hi_b; place_count > 0 && b >= bottom && b >= lo_b && pass_count < 8 && tests < TESTS_MAX; b -= block)
  {
    const uint64_t need = ak->x - b;
    const plex_t *at_b = ring_at(&near, b);
    if(at_b == NULL)
    {
      /* the states from the nearest one kept before b, read again */
      const plex_t *mark = ring_before(&marks, b);
      plex_t R;
      if(mark == NULL)
        break;
      ring_clear(&near);
      near.from = mark->pos;
      if(lex_copy(&R, mark) < 0)
      {
        result = -1;
        goto done;
      }
      r = lex_run(pc, &R, dk[prev] + (mark->pos - ap->x), b + block <= f ? b + block - mark->pos : f - mark->pos, &near);
      lex_free(&R);
      if(r < 0)
      {
        result = -1;
        goto done;
      }
      at_b = ring_at(&near, b);
      if(at_b == NULL)
        continue;
    }
    for(i = 0; i < place_count && pass_count < 8; i++)
    {
      const uint64_t p = places[i];
      plex_t T;
      int ok;
      if(b < lowest[i] || in_map(m, p - need, p + 1, b))
        continue;
      if(lex_copy(&T, at_b) < 0)
      {
        result = -1;
        goto done;
      }
      tests++;
      ok = lex_run(pc, &T, p - need, need, NULL);
      if(ok > 0 && lex_clean(&T))
      {
        passes[pass_count].p = p;
        passes[pass_count].b = b;
        passes[pass_count].score = score_at(pc, src, k, p, owner);
        passes[pass_count].proven = at_b->mode == M_DATA && at_b->filter == F_FLATE && !at_b->done && at_b->zlive;
        pass_count++;
      }
      lex_free(&T);
      if(ok < 0)
      {
        result = -1;
        goto done;
      }
    }
    if(b < block)
      break;
  }
  if(pass_count > 0)
  {
    /* one proven by a checksum, then the place that carries on furthest, then the latest
       break */
    unsigned int best = 0;
    unsigned int j;
    for(j = 1; j < pass_count; j++)
      if(passes[j].proven > passes[best].proven
          || (passes[j].proven == passes[best].proven
            && (passes[j].score > passes[best].score
              || (passes[j].score == passes[best].score && passes[j].p == passes[best].p
                && passes[j].b > passes[best].b))))
        best = j;
    if(map_add(m, passes[best].b, passes[best].p - (ak->x - passes[best].b)) < 0)
    {
      result = -1;
      goto done;
    }
    m->joins++;
    if(passes[best].proven)
      m->proven++;
    dk[k] = passes[best].p;
    DBG("pdf: %llu: joined at %llu -> disk %llu (%u passed, %u tried)\n", (unsigned long long)owner,
        (unsigned long long)passes[best].b, (unsigned long long)(passes[best].p - (ak->x - passes[best].b)), pass_count,
        tests);
    result = 1;
  }
done:
  ring_free(&marks);
  ring_free(&near);
  return result;
}

/* After a gap: where anchor k is, by its own object reading right and the ones after
   it where the table says. 1 placed, 0 not, -1 out of memory. */
static int find_alone(pdf_ctx_t *pc, const uint64_t owner, const psource_t *src, const size_t k, uint64_t *dk,
    const pmap_t *m, const uint64_t open_end)
{
  const panchor_t *ak = &src->a[k];
  const uint64_t next = k + 1 < src->count ? src->a[k + 1].x : src->size;
  uint64_t places[CANDS_MAX];
  const size_t place_count = places_for(pc, ak, owner, places);
  uint64_t best = HOLE;
  unsigned int best_score = 0;
  size_t i;
  for(i = 0; i < place_count; i++)
  {
    const uint64_t p = places[i];
    unsigned int score;
    if(in_map(m, p, p + 1, open_end))
      continue;
    if(ak->kind == A_OBJ)
    {
      plex_t L;
      uint64_t len = usable(pc, p, owner);
      int r;
      if(len > next - ak->x)
        len = next - ak->x;
      lex_init(&L, ak->x);
      r = lex_run(pc, &L, p, len, NULL);
      lex_free(&L);
      if(r < 0)
        return -1;
      if(L.ok_to <= ak->x)
        continue;
    }
    score = score_at(pc, src, k, p, owner) + 1;
    if(score > best_score)
    {
      best = p;
      best_score = score;
    }
  }
  if(best == HOLE)
    return 0;
  dk[k] = best;
  return 1;
}

static int follow(pdf_ctx_t *pc, const uint64_t owner, const psource_t *src, pmap_t *m)
{
  uint64_t *dk = malloc(src->count * sizeof(uint64_t));
  size_t prev = 0;
  int prev_placed = 1;
  size_t k;
  int result = 0;
  memset(m, 0, sizeof(*m));
  if(dk == NULL || map_add(m, 0, owner) < 0)
  {
    free(dk);
    return -1;
  }
  dk[0] = owner;
  for(k = 1; k < src->count; k++)
  {
    const panchor_t *ak = &src->a[k];
    dk[k] = HOLE;
    if(prev_placed)
    {
      const uint64_t q = dk[prev] + (ak->x - src->a[prev].x);
      uint64_t ok_to;
      int r;
      if((ak->d == HOLE || ak->d == q) && usable(pc, dk[prev], owner) >= ak->x - src->a[prev].x + 8 && header_at(pc, q, ak))
      {
        dk[k] = q;
        prev = k;
        if(ak->kind == A_OBJ)
          m->placed++;
        continue;
      }
      r = find_join(pc, owner, src, prev, k, dk, m, &ok_to);
      if(r < 0)
      {
        result = -1;
        break;
      }
      if(r > 0)
      {
        prev = k;
        if(ak->kind == A_OBJ)
          m->placed++;
        continue;
      }
      /* left blank: from the end of the last object that read right */
      if(ok_to <= src->a[prev].x)
      {
        ok_to = src->a[prev].x;
        if(src->a[prev].kind == A_OBJ && dk[prev] != HOLE && prev > 0)
          m->placed--;
      }
      if(map_add(m, ok_to, HOLE) < 0)
      {
        result = -1;
        break;
      }
      m->holes++;
      prev_placed = 0;
    }
    {
      const int r = find_alone(pc, owner, src, k, dk, m, ak->x);
      if(r < 0)
      {
        result = -1;
        break;
      }
      if(r > 0)
      {
        if(map_add(m, ak->x, dk[k]) < 0)
        {
          result = -1;
          break;
        }
        prev = k;
        prev_placed = 1;
        if(ak->kind == A_OBJ)
          m->placed++;
      }
    }
  }
  m->complete = result == 0 && m->holes == 0 && prev_placed;
  free(dk);
  return result;
}

/* ======================================================================================
   Whole files, and the rest put back together.
   ====================================================================================== */

/* The length of the PDF at s when it lies whole: its table where it says, the objects
   tried where the table puts them. 0 when not whole; -1 out of memory. */
static int64_t whole_at(pdf_ctx_t *pc, const uint64_t s, const uint64_t next_head)
{
  const uint64_t room = usable(pc, s, s);
  size_t e = 0;
  int64_t best = 0;
  {
    size_t a = 0;
    size_t b = pc->end_count;
    while(a < b)
    {
      const size_t mid = (a + b) / 2;
      if(pc->ends[mid].at < s)
        a = mid + 1;
      else
        b = mid;
    }
    e = a;
  }
  for(; e < pc->end_count && pc->ends[e].end <= s + room; e++)
  {
    pend_t *en = &pc->ends[e];
    psource_t src;
    int r;
    if(best > 0 && en->at > next_head)
      break;
    r = make_source(pc, s, en, 1, &src);
    if(r < 0)
      return -1;
    if(r == 0)
      continue;
    {
      const size_t step = src.count > WHOLE_SAMPLE ? src.count / WHOLE_SAMPLE : 1;
      size_t i;
      int ok = src.size == en->end - s;
      for(i = 1; i < src.count && ok; i += step)
        ok = header_at(pc, s + src.a[i].x, &src.a[i]);
      if(ok && src.count > 1)
        ok = header_at(pc, s + src.a[src.count - 1].x, &src.a[src.count - 1]);
      if(ok)
        best = (int64_t)(en->end - s);
    }
    source_free(&src);
  }
  return best;
}

static int stopping(const rebuild_out_t *out)
{
  return out != NULL && out->stop != NULL && out->stop(out->ctx);
}

/* Days from 1970-01-01 to y-m-d (proleptic Gregorian). */
static int64_t days_from_civil(int64_t y, const unsigned int m, const unsigned int d)
{
  int64_t era;
  unsigned int yoe;
  unsigned int doy;
  unsigned int doe;
  y -= m <= 2;
  era = (y >= 0 ? y : y - 399) / 400;
  yoe = (unsigned int)(y - era * 400);
  doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (int64_t)doe - 719468;
}

static int digits_at(const unsigned char *p, const size_t n, const size_t i, const int count, int *v)
{
  int k;
  *v = 0;
  if(i + (size_t)count > n)
    return 0;
  for(k = 0; k < count; k++)
  {
    if(!is_digit(p[i + (size_t)k]))
      return 0;
    *v = *v * 10 + (p[i + (size_t)k] - '0');
  }
  return 1;
}

/* A date as PDF writes one, "D:20230405060708+02'00'", or XMP, "2023-04-05T06:07:08+02:00",
   at p[i]: the time, or 0. */
static time_t date_at(const unsigned char *p, const size_t n, size_t i, const int xmp)
{
  int y;
  int mo = 1;
  int d = 1;
  int h = 0;
  int mi = 0;
  int sec = 0;
  int zone = 0;
  int zoned = 0;
  if(!xmp && i + 2 <= n && p[i] == 'D' && p[i + 1] == ':')
    i += 2;
  if(!digits_at(p, n, i, 4, &y) || y < 1980 || y > 2100)
    return 0;
  i += 4;
  if(xmp)
  {
    if(i < n && p[i] == '-' && digits_at(p, n, i + 1, 2, &mo))
    {
      i += 3;
      if(i < n && p[i] == '-' && digits_at(p, n, i + 1, 2, &d))
      {
        i += 3;
        if(i < n && p[i] == 'T' && digits_at(p, n, i + 1, 2, &h) && i + 3 < n && p[i + 3] == ':'
            && digits_at(p, n, i + 4, 2, &mi))
        {
          i += 6;
          if(i < n && p[i] == ':' && digits_at(p, n, i + 1, 2, &sec))
            i += 3;
          while(i < n && (p[i] == '.' || is_digit(p[i])))
            i++;
        }
      }
    }
  }
  else if(digits_at(p, n, i, 2, &mo))
  {
    i += 2;
    if(digits_at(p, n, i, 2, &d))
    {
      i += 2;
      if(digits_at(p, n, i, 2, &h))
      {
        i += 2;
        if(digits_at(p, n, i, 2, &mi))
        {
          i += 2;
          if(digits_at(p, n, i, 2, &sec))
            i += 2;
        }
      }
    }
  }
  if(mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || sec > 60)
    return 0;
  if(i < n && p[i] == 'Z')
    zoned = 1;
  else if(i < n && (p[i] == '+' || p[i] == '-'))
  {
    int zh;
    int zm = 0;
    if(digits_at(p, n, i + 1, 2, &zh))
    {
      size_t j = i + 3;
      if(j < n && (p[j] == '\'' || p[j] == ':'))
        j++;
      digits_at(p, n, j, 2, &zm);
      zone = (zh * 60 + zm) * 60 * (p[i] == '-' ? -1 : 1);
      zoned = 1;
    }
  }
  if(zoned)
    return (time_t)(days_from_civil(y, (unsigned int)mo, (unsigned int)d) * 86400 + h * 3600 + mi * 60 + sec - zone);
  {
    /* no zone given: the computer's own, as PhotoRec takes it */
    struct tm tm;
    memset(&tm, 0, sizeof(tm));
    tm.tm_year = y - 1900;
    tm.tm_mon = mo - 1;
    tm.tm_mday = d;
    tm.tm_hour = h;
    tm.tm_min = mi;
    tm.tm_sec = sec;
    tm.tm_isdst = -1;
    return mktime(&tm);
  }
}

static const unsigned char *find_text(const unsigned char *p, const size_t n, const char *text)
{
  const size_t len = strlen(text);
  size_t i = 0;
  while(i + len <= n)
  {
    const unsigned char *f = memchr(p + i, text[0], n - i - len + 1);
    if(f == NULL)
      return NULL;
    if(memcmp(f, text, len) == 0)
      return f;
    i = (size_t)(f - p) + 1;
  }
  return NULL;
}

/* When the file was made, from its own words: /CreationDate in its information, or
   CreateDate in its XMP metadata, in its first or last megabyte. 0 when neither is there. */
static time_t pdf_time(pdf_ctx_t *pc, const rebuild_piece_t *pieces, const unsigned int count, const uint64_t size)
{
  const size_t most = 1u << 20;
  unsigned char *buf = malloc(2 * most);
  size_t n = 0;
  unsigned int part;
  time_t t = 0;
  if(buf == NULL)
    return 0;
  for(part = 0; part < 2; part++)
  {
    const uint64_t head = size < most ? size : most;
    const uint64_t from = part == 0 ? 0 : (size > most && size - most > head ? size - most : head);
    const uint64_t to = part == 0 ? head : size;
    uint64_t x = 0;
    unsigned int i;
    if(from >= to)
      break;
    for(i = 0; i < count && x < to; i++)
    {
      const uint64_t end = x + pieces[i].length;
      if(end > from)
      {
        const uint64_t a = x > from ? x : from;
        const uint64_t b = end < to ? end : to;
        if(pieces[i].offset == HOLE)
          memset(buf + n, ' ', (size_t)(b - a));
        else if(read_at(&pc->disk, buf + n, (unsigned int)(b - a), pieces[i].offset + (a - x)) != (int)(b - a))
          memset(buf + n, ' ', (size_t)(b - a));
        n += (size_t)(b - a);
      }
      x = end;
    }
  }
  {
    const unsigned char *f = find_text(buf, n, "/CreationDate");
    if(f != NULL)
    {
      size_t i = (size_t)(f - buf) + 13;
      while(i < n && is_ws(buf[i]))
        i++;
      if(i < n && buf[i] == '(')
        t = date_at(buf, n, i + 1, 0);
    }
    if(t == 0 && (f = find_text(buf, n, "CreateDate")) != NULL)
    {
      size_t i = (size_t)(f - buf) + 10;
      while(i < n && (is_ws(buf[i]) || buf[i] == '>' || buf[i] == '=' || buf[i] == '"' || buf[i] == '\''))
        i++;
      t = date_at(buf, n, i, 1);
    }
  }
  free(buf);
  return t;
}

/* Lists a file followed with its table (whole or with blanks), and claims its pieces. */
static int list_file(pdf_ctx_t *pc, const uint64_t owner, const psource_t *src, const pmap_t *m,
    const rebuild_out_t *out, rebuild_pdf_stats_t *stats, const int missed)
{
  rebuild_piece_t *pieces = malloc((m->count + 1) * sizeof(rebuild_piece_t));
  rebuild_file_t file;
  unsigned int count = 0;
  size_t i;
  if(pieces == NULL)
    return -1;
  unclaim(pc, owner);
  for(i = 0; i < m->count; i++)
  {
    const uint64_t end = i + 1 < m->count ? m->v[i + 1].from : src->size;
    if(end <= m->v[i].from)
      continue;
    if(count > 0 && ((pieces[count - 1].offset == HOLE && m->v[i].at == HOLE)
          || (pieces[count - 1].offset != HOLE && m->v[i].at != HOLE
            && pieces[count - 1].offset + pieces[count - 1].length == m->v[i].at)))
    {
      if(m->v[i].at != HOLE && claim(pc, m->v[i].at, m->v[i].at + (end - m->v[i].from), owner) < 0)
      {
        free(pieces);
        return -1;
      }
      pieces[count - 1].length += end - m->v[i].from;
      continue;
    }
    pieces[count].offset = m->v[i].at;
    pieces[count].length = end - m->v[i].from;
    if(m->v[i].at != HOLE && claim(pc, m->v[i].at, m->v[i].at + pieces[count].length, owner) < 0)
    {
      free(pieces);
      return -1;
    }
    count++;
  }
  memset(&file, 0, sizeof(file));
  file.ext = "pdf";
  file.header = "own";
  file.pieces = pieces;
  file.piece_count = count;
  file.size = src->size;
  file.proven = m->proven;
  file.likely = m->joins - m->proven;
  file.parts = (unsigned int)m->placed;
  file.parts_total = (unsigned int)src->objects;
  file.picture = m->complete ? 1.0 : 0;
  file.first_offset = owner;
  file.time = pdf_time(pc, pieces, count, src->size);
  stats->joins += m->joins;
  if(missed)
    stats->missed++;
  else if(m->complete)
    stats->files++;
  else
    stats->partial++;
  if(out != NULL && out->file != NULL)
    out->file(out->ctx, &file);
  free(pieces);
  return 0;
}

static int rebuild_one(pdf_ctx_t *pc, const uint64_t s, const rebuild_out_t *out, rebuild_pdf_stats_t *stats)
{
  psource_t srcs[SOURCES_MAX];
  size_t src_count = 0;
  size_t e;
  size_t i;
  pmap_t best;
  size_t best_src = 0;
  int have = 0;
  int result = 0;
  memset(&best, 0, sizeof(best));
  pc->spent = 0;
  for(e = 0; e < pc->end_count; e++)
  {
    pend_t *en = &pc->ends[e];
    psource_t got;
    int r;
    /* a file's pieces lie in any order: its end can be before its header */
    if(usable(pc, en->at, s) == 0)
      continue;
    r = make_source(pc, s, en, 0, &got);
    if(r < 0)
    {
      result = -1;
      goto done;
    }
    if(r == 0)
      continue;
    if(src_count < SOURCES_MAX)
      srcs[src_count++] = got;
    else
    {
      /* in place of the one that fits least, if this fits better */
      size_t worst = 0;
      for(i = 1; i < src_count; i++)
        if(srcs[i].score < srcs[worst].score
            || (srcs[i].score == srcs[worst].score && srcs[i].objects < srcs[worst].objects))
          worst = i;
      if(got.score > srcs[worst].score || (got.score == srcs[worst].score && got.objects > srcs[worst].objects))
      {
        source_free(&srcs[worst]);
        srcs[worst] = got;
      }
      else
        source_free(&got);
    }
  }
  DBG("pdf: %llu: %zu tables\n", (unsigned long long)s, src_count);
  /* the tables that fit the first piece furthest first, then those with the most objects
     (a linearized file's first page has a small one of its own), then the longest file (a
     version saved over an earlier one has the earlier one's table too) */
  for(i = 0; i < src_count; i++)
  {
    size_t j;
    for(j = i + 1; j < src_count; j++)
      if(srcs[j].score > srcs[i].score
          || (srcs[j].score == srcs[i].score
            && (srcs[j].objects > srcs[i].objects
              || (srcs[j].objects == srcs[i].objects && srcs[j].size > srcs[i].size))))
      {
        const psource_t t = srcs[i];
        srcs[i] = srcs[j];
        srcs[j] = t;
      }
  }
  for(i = 0; i < src_count && !(have && best.complete && srcs[best_src].score == srcs[0].score
        && srcs[best_src].objects == srcs[0].objects && srcs[best_src].size == srcs[0].size); i++)
  {
    pmap_t m;
    if(follow(pc, s, &srcs[i], &m) < 0)
    {
      free(m.v);
      result = -1;
      goto done;
    }
    DBG("pdf: %llu: table %zu (%zu objects): %zu placed, %u joins, %u blanks%s\n", (unsigned long long)s, i,
        srcs[i].objects, m.placed, m.joins, m.holes, m.complete ? ", complete" : "");
    if(!have || m.placed > best.placed
        || (m.placed == best.placed
          && (m.complete > best.complete || (m.complete == best.complete && srcs[i].size > srcs[best_src].size))))
    {
      free(best.v);
      best = m;
      best_src = i;
      have = 1;
    }
    else
      free(m.v);
  }
  if(have && (best.complete || best.placed >= 2))
  {
    if(best.complete && best.joins == 0)
    {
      stats->whole++;
      stats->broken--;
    }
    else
      result = list_file(pc, s, &srcs[best_src], &best, out, stats, 0);
  }
done:
  free(best.v);
  for(i = 0; i < src_count; i++)
    source_free(&srcs[i]);
  pc->budget = pc->budget > pc->spent ? pc->budget - pc->spent : 0;
  return result;
}

int pdf_finish(pdf_ctx_t *pc, const rebuild_out_t *out, rebuild_pdf_stats_t *stats)
{
  uint64_t *broken = NULL;
  size_t broken_count = 0;
  size_t broken_room = 0;
  uint64_t *missed = NULL;
  size_t missed_count = 0;
  size_t missed_room = 0;
  size_t i;
  int result = 0;
  qsort(pc->heads, pc->head_count, sizeof(uint64_t), by_u64);
  qsort(pc->objs, pc->obj_count, sizeof(pobj_t), by_obj_at);
  qsort(pc->ends, pc->end_count, sizeof(pend_t), by_end_at);
  qsort(pc->xrefs, pc->xref_count, sizeof(uint64_t), by_u64);
  pc->keys = malloc((pc->obj_count + 1) * sizeof(pkey_t));
  if(pc->keys == NULL)
    return -1;
  for(i = 0; i < pc->obj_count; i++)
  {
    pc->keys[i].num = pc->objs[i].num;
    pc->keys[i].gen = pc->objs[i].gen;
    pc->keys[i].res = res_of(pc, pc->objs[i].at);
    pc->keys[i].index = (uint32_t)i;
  }
  qsort(pc->keys, pc->obj_count, sizeof(pkey_t), by_key);
  DBG("pdf: %zu headers, %zu objects, %zu tables, %zu ends\n", pc->head_count, pc->obj_count, pc->xref_count,
      pc->end_count);
  /* 1. Each file from its header: whole, or not. */
  for(i = 0; i < pc->head_count; i++)
  {
    const uint64_t s = pc->heads[i];
    const uint64_t next_head = i + 1 < pc->head_count ? pc->heads[i + 1] : UINT64_MAX;
    int64_t len;
    if(is_claimed(pc, s))
      continue;
    stats->found++;
    pc->spent = 0;
    len = whole_at(pc, s, next_head);
    if(len < 0)
    {
      result = -1;
      goto done;
    }
    if(len > 0)
    {
      stats->whole++;
      if(claim(pc, s, s + (uint64_t)len, s) < 0)
      {
        result = -1;
        goto done;
      }
      if(out != NULL && out->listed != NULL && !out->listed(out->ctx, s))
      {
        if(grow((void **)&missed, &missed_room, missed_count + 1, sizeof(uint64_t)) < 0)
        {
          result = -1;
          goto done;
        }
        missed[missed_count++] = s;
        missed[missed_count++] = (uint64_t)len;
      }
      continue;
    }
    if(claim(pc, s, s + 8, s) < 0 || grow((void **)&broken, &broken_room, broken_count, sizeof(uint64_t)) < 0)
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
    if(rebuild_one(pc, broken[i], out, stats) < 0)
    {
      result = -1;
      break;
    }
    if(out != NULL && out->progress != NULL)
      out->progress(out->ctx, "pdfs", i + 1, broken_count);
  }
  /* 3. Whole ones the scan didn't list, as long as step 1 found them (a file saved over
     an earlier version has the earlier one's end inside it). */
  for(i = 0; i + 1 < missed_count && result == 0 && !stats->stopped; i += 2)
  {
    const uint64_t s = missed[i];
    const uint64_t len = missed[i + 1];
    size_t e;
    pc->spent = 0;
    for(e = 0; e < pc->end_count; e++)
    {
      psource_t src;
      pmap_t m;
      int r;
      if(pc->ends[e].end != s + len)
        continue;
      r = make_source(pc, s, &pc->ends[e], 1, &src);
      if(r < 0)
      {
        result = -1;
        break;
      }
      if(r == 0)
        continue;
      memset(&m, 0, sizeof(m));
      if(map_add(&m, 0, s) < 0)
        result = -1;
      else if(src.size == pc->ends[e].end - s && usable(pc, s, s) >= src.size)
      {
        size_t k;
        m.complete = 1;
        for(k = 1; k < src.count; k++)
          if(src.a[k].kind == A_OBJ)
            m.placed++;
        result = list_file(pc, s, &src, &m, out, stats, 1);
      }
      free(m.v);
      source_free(&src);
      if(m.complete || result < 0)
        break;
    }
  }
done:
  free(broken);
  free(missed);
  return result;
}

pdf_ctx_t *pdf_new(const reader_t *disk, const rebuild_range_t *ranges, const unsigned int range_count,
    const unsigned int block, const uint64_t origin)
{
  pdf_ctx_t *pc = calloc(1, sizeof(pdf_ctx_t));
  if(pc == NULL)
    return NULL;
  pc->disk = *disk;
  pc->ranges = ranges;
  pc->range_count = range_count;
  pc->block = block > 0 ? block : 512;
  pc->origin = origin;
  pc->budget = ALL_BUDGET;
  pc->rbuf = malloc(READ_SIZE);
  pc->zout = malloc(ZOUT);
  if(pc->rbuf == NULL || pc->zout == NULL)
  {
    pdf_free(pc);
    return NULL;
  }
  return pc;
}

int pdf_no_memory(const pdf_ctx_t *pc)
{
  return pc->no_memory;
}

void pdf_free(pdf_ctx_t *pc)
{
  if(pc == NULL)
    return;
  free(pc->heads);
  free(pc->objs);
  free(pc->keys);
  free(pc->ends);
  free(pc->xrefs);
  free(pc->claims);
  free(pc->rbuf);
  free(pc->zout);
  free(pc);
}
