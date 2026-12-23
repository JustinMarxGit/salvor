/*
 * salvor-engine — the staging disk (staging.h). Modelled on TestDisk's disk cache
 * (hdcache.c), which wraps a disk's pread and pwrite the same way.
 *
 * Writes are kept whole sectors at a time in a list of extents, by offset, none
 * overlapping: a write over earlier ones is merged with them, and one inside an extent
 * changes it in place. Extents that only touch stay apart, so a long run of writes one
 * sector after another (a FAT being written) adds an extent each time instead of
 * copying an ever larger one; they are joined when the changes are listed. Each extent
 * holds the drive's bytes (old) beside the staged ones (now), so the changes can be
 * listed without reading the drive again.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifdef HAVE_CONFIG_H
#include <config.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "staging.h"

typedef struct
{
  disk_t *disk;   /* the drive, read-only */
  changes_t ext;  /* the extents */
  uint64_t bytes; /* in all of them */
} staging_t;

/* Staged bytes are kept in memory: a write that would take more fails, as a write to
   a drive can. Far more than any one change TestDisk makes (a large FAT is 8 MiB);
   what can be committed at once is less again (CHANGES_MAX_BYTES). */
#define STAGING_MAX_BYTES (64u * 1024u * 1024u)

static uint64_t end_of(const change_t *c)
{
  return c->offset + c->size;
}

/* The first extent that ends after offset. */
static size_t first_from(const changes_t *ext, const uint64_t offset)
{
  size_t lo = 0;
  size_t hi = ext->n;
  while(lo < hi)
  {
    const size_t mid = lo + (hi - lo) / 2;
    const uint64_t end = end_of(&ext->items[mid]);
    if(end <= offset)
      lo = mid + 1;
    else
      hi = mid;
  }
  return lo;
}

static int read_drive(disk_t *disk, unsigned char *buf, const uint64_t from, const uint64_t to)
{
  const unsigned int count = (unsigned int)(to - from);
  if(count == 0)
    return 0;
  return disk->pread(disk, buf, count, from) == (int)count ? 0 : -1;
}

static int staging_pread(disk_t *staged, void *buf, const unsigned int count, const uint64_t offset)
{
  staging_t *s = staged->data;
  const uint64_t end = offset + count;
  int ret = s->disk->pread(s->disk, buf, count, offset);
  uint64_t covered = offset;  /* how far the extents cover the read without a gap */
  size_t i;
  for(i = first_from(&s->ext, offset); i < s->ext.n && s->ext.items[i].offset < end; i++)
  {
    const change_t *c = &s->ext.items[i];
    const uint64_t from = c->offset > offset ? c->offset : offset;
    const uint64_t to = end_of(c) < end ? end_of(c) : end;
    memcpy((unsigned char *)buf + (from - offset), c->now + (from - c->offset), (size_t)(to - from));
    if(c->offset <= covered)
      covered = to;
  }
  /* A part the drive can't read still reads when it has all been staged. */
  if(ret != (int)count && covered >= end)
    ret = (int)count;
  return ret;
}

static int staging_pwrite(disk_t *staged, const void *buf, const unsigned int count, const uint64_t offset)
{
  staging_t *s = staged->data;
  const uint64_t sector = s->disk->sector_size > 0 ? s->disk->sector_size : 512;
  const uint64_t limit = s->disk->disk_real_size > 0 ? s->disk->disk_real_size : s->disk->disk_size;
  uint64_t lo = offset / sector * sector;
  uint64_t hi = (offset + count + sector - 1) / sector * sector;
  uint64_t pos;
  size_t first;
  size_t last;
  size_t k;
  uint64_t replaced = 0;
  change_t merged;
  if(count == 0)
    return 0;
  if(offset + count > limit)
    return -1;
  if(hi > limit)
    hi = limit;
  first = first_from(&s->ext, lo);
  last = first;
  while(last < s->ext.n && s->ext.items[last].offset < hi)
    last++;
  /* Inside one extent: changed in place. */
  if(last - first == 1 && s->ext.items[first].offset <= offset && offset + count <= end_of(&s->ext.items[first]))
  {
    change_t *c = &s->ext.items[first];
    memcpy(c->now + (offset - c->offset), buf, count);
    staged->write_used = 1;
    return (int)count;
  }
  /* Extents first..last-1 overlap [lo, hi): they become one. */
  if(first < last)
  {
    if(s->ext.items[first].offset < lo)
      lo = s->ext.items[first].offset;
    if(end_of(&s->ext.items[last - 1]) > hi)
      hi = end_of(&s->ext.items[last - 1]);
  }
  for(k = first; k < last; k++)
    replaced += s->ext.items[k].size;
  if(s->bytes - replaced + (hi - lo) > STAGING_MAX_BYTES)
    return -1;
  merged.offset = lo;
  merged.size = (size_t)(hi - lo);
  merged.old = malloc(merged.size);
  merged.now = malloc(merged.size);
  if(merged.old == NULL || merged.now == NULL)
  {
    free(merged.old);
    free(merged.now);
    return -1;
  }
  pos = lo;
  for(k = first; k <= last; k++)
  {
    const uint64_t next = k < last ? s->ext.items[k].offset : hi;
    if(pos < next)
    {
      if(read_drive(s->disk, merged.old + (pos - lo), pos, next) < 0)
      {
        free(merged.old);
        free(merged.now);
        return -1;
      }
      memcpy(merged.now + (pos - lo), merged.old + (pos - lo), (size_t)(next - pos));
    }
    if(k < last)
    {
      const change_t *c = &s->ext.items[k];
      memcpy(merged.old + (c->offset - lo), c->old, c->size);
      memcpy(merged.now + (c->offset - lo), c->now, c->size);
      pos = end_of(c);
    }
  }
  memcpy(merged.now + (offset - lo), buf, count);
  /* Replace first..last-1 with the merged extent. */
  for(k = first; k < last; k++)
  {
    free(s->ext.items[k].old);
    free(s->ext.items[k].now);
  }
  if(first == last)
  {
    if(s->ext.n == s->ext.cap)
    {
      const size_t cap = s->ext.cap > 0 ? s->ext.cap * 2 : 16;
      change_t *bigger = realloc(s->ext.items, cap * sizeof(change_t));
      if(bigger == NULL)
      {
        free(merged.old);
        free(merged.now);
        return -1;
      }
      s->ext.items = bigger;
      s->ext.cap = cap;
    }
    memmove(&s->ext.items[first + 1], &s->ext.items[first], (s->ext.n - first) * sizeof(change_t));
    s->ext.n++;
  }
  else if(last - first > 1)
  {
    memmove(&s->ext.items[first + 1], &s->ext.items[last], (s->ext.n - last) * sizeof(change_t));
    s->ext.n -= last - first - 1;
  }
  s->ext.items[first] = merged;
  s->bytes = s->bytes - replaced + merged.size;
  staged->write_used = 1;
  return (int)count;
}

static int staging_sync(disk_t *staged)
{
  (void)staged;
  return 0;
}

static const char *staging_description(disk_t *staged)
{
  staging_t *s = staged->data;
  s->disk->geom = staged->geom;
  s->disk->disk_size = staged->disk_size;
  return s->disk->description(s->disk);
}

static const char *staging_description_short(disk_t *staged)
{
  staging_t *s = staged->data;
  return s->disk->description_short(s->disk);
}

static void staging_clean(disk_t *staged)
{
  staging_t *s = staged->data;
  if(s != NULL)
  {
    s->disk->clean(s->disk);
    changes_free(&s->ext);
    free(s);
    staged->data = NULL;
  }
  free(staged);
}

disk_t *staging_new(disk_t *disk)
{
  staging_t *s = calloc(1, sizeof(*s));
  disk_t *staged = malloc(sizeof(*staged));
  if(s == NULL || staged == NULL)
  {
    free(s);
    free(staged);
    return NULL;
  }
  memcpy(staged, disk, sizeof(*staged));
  s->disk = disk;
  staged->data = s;
  staged->pread = &staging_pread;
  staged->pwrite = &staging_pwrite;
  staged->sync = &staging_sync;
  staged->clean = &staging_clean;
  staged->description = &staging_description;
  staged->description_short = &staging_description_short;
  staged->rbuffer = NULL;
  staged->wbuffer = NULL;
  staged->rbuffer_size = 0;
  staged->wbuffer_size = 0;
  staged->write_used = 0;
  /* TestDisk's own code checks this before it offers to write. */
  staged->access_mode = disk->access_mode | TESTDISK_O_RDWR;
  return staged;
}

int staging_load(disk_t *staged, const changes_t *changes, int *changed, char *error, size_t size)
{
  staging_t *s = staged->data;
  size_t i;
  *changed = 0;
  for(i = 0; i < changes->n; i++)
  {
    const change_t *c = &changes->items[i];
    unsigned char *now = malloc(c->size);
    int same;
    if(now == NULL)
    {
      snprintf(error, size, "Out of memory.");
      return -1;
    }
    if(read_drive(s->disk, now, c->offset, c->offset + c->size) < 0)
    {
      free(now);
      snprintf(error, size, "Salvor couldn't read the drive at byte %llu.", (unsigned long long)c->offset);
      return -1;
    }
    same = memcmp(now, c->old, c->size) == 0;
    free(now);
    if(!same)
    {
      *changed = 1;
      snprintf(error, size, "The drive has changed since these changes were made (at byte %llu). "
          "They were dropped; make them again.", (unsigned long long)c->offset);
      return -1;
    }
    if(staging_pwrite(staged, c->now, (unsigned int)c->size, c->offset) != (int)c->size)
    {
      snprintf(error, size, "Salvor couldn't stage the change at byte %llu.", (unsigned long long)c->offset);
      return -1;
    }
  }
  return 0;
}

typedef struct
{
  uint64_t from;
  uint64_t to;
} run_t;

/* Fills a change for [from, to) from the extents, which cover all of it. */
static int fill_change(const changes_t *ext, change_t *d, const uint64_t from, const uint64_t to)
{
  size_t i;
  d->offset = from;
  d->size = (size_t)(to - from);
  d->old = malloc(d->size);
  d->now = malloc(d->size);
  if(d->old == NULL || d->now == NULL)
    return -1;
  for(i = first_from(ext, from); i < ext->n && ext->items[i].offset < to; i++)
  {
    const change_t *c = &ext->items[i];
    const uint64_t a = c->offset > from ? c->offset : from;
    const uint64_t b = end_of(c) < to ? end_of(c) : to;
    memcpy(d->old + (a - from), c->old + (a - c->offset), (size_t)(b - a));
    memcpy(d->now + (a - from), c->now + (a - c->offset), (size_t)(b - a));
  }
  return 0;
}

int staging_changes(disk_t *staged, changes_t *out)
{
  staging_t *s = staged->data;
  const uint64_t sector = s->disk->sector_size > 0 ? s->disk->sector_size : 512;
  run_t *runs = NULL;
  size_t n = 0;
  size_t cap = 0;
  size_t i;
  memset(out, 0, sizeof(*out));
  /* The sectors that differ, in runs: a run goes on across extents that touch. */
  for(i = 0; i < s->ext.n; i++)
  {
    const change_t *c = &s->ext.items[i];
    uint64_t at;
    for(at = c->offset; at < end_of(c); at += sector)
    {
      const uint64_t next = at + sector < end_of(c) ? at + sector : end_of(c);
      if(memcmp(c->old + (at - c->offset), c->now + (at - c->offset), (size_t)(next - at)) == 0)
        continue;
      if(n > 0 && runs[n - 1].to == at)
      {
        runs[n - 1].to = next;
        continue;
      }
      if(n == cap)
      {
        run_t *bigger;
        cap = cap > 0 ? cap * 2 : 16;
        bigger = realloc(runs, cap * sizeof(run_t));
        if(bigger == NULL)
        {
          free(runs);
          return -1;
        }
        runs = bigger;
      }
      runs[n].from = at;
      runs[n].to = next;
      n++;
    }
  }
  if(n > 0)
  {
    out->items = calloc(n, sizeof(change_t));
    if(out->items == NULL)
    {
      free(runs);
      return -1;
    }
    out->cap = n;
  }
  for(i = 0; i < n; i++)
  {
    out->n++;
    if(fill_change(&s->ext, &out->items[i], runs[i].from, runs[i].to) < 0)
    {
      free(runs);
      changes_free(out);
      return -1;
    }
  }
  free(runs);
  return 0;
}
