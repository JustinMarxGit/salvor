/*
 * The staging disk (engine/src/staging.c) on its own, over a drive held in memory:
 * writes never reach the drive, reads see them, and the changes it lists turn the
 * drive's bytes into what was written. A random run checks all of that against a
 * plain copy of the drive with the same writes made to it.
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
#include <time.h>
#include "staging.h"

static int failures = 0;

#define CHECK(cond, ...) do { if(!(cond)) { failures++; fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
  fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while(0)

typedef struct
{
  unsigned char *bytes;
  uint64_t size;
  uint64_t bad_from;  /* reads that reach [bad_from, bad_to) fail */
  uint64_t bad_to;
  unsigned writes;    /* writes that reached the drive: must stay 0 */
} memory_t;

static int memory_pread(disk_t *disk, void *buf, const unsigned int count, const uint64_t offset)
{
  memory_t *m = disk->data;
  if(offset + count > m->size)
    return -1;
  if(offset < m->bad_to && offset + count > m->bad_from)
    return -1;
  memcpy(buf, m->bytes + offset, count);
  return (int)count;
}

static int memory_pwrite(disk_t *disk, const void *buf, const unsigned int count, const uint64_t offset)
{
  memory_t *m = disk->data;
  (void)buf;
  (void)count;
  (void)offset;
  m->writes++;
  return -1;
}

static int memory_sync(disk_t *disk)
{
  (void)disk;
  return 0;
}

static void memory_clean(disk_t *disk)
{
  free(disk);
}

static const char *memory_description(disk_t *disk)
{
  (void)disk;
  return "memory";
}

static disk_t *memory_disk(memory_t *m, const unsigned sector)
{
  disk_t *disk = calloc(1, sizeof(*disk));
  disk->data = m;
  disk->pread = memory_pread;
  disk->pwrite = memory_pwrite;
  disk->sync = memory_sync;
  disk->clean = memory_clean;
  disk->description = memory_description;
  disk->description_short = memory_description;
  disk->sector_size = sector;
  disk->disk_size = m->size / sector * sector;
  disk->disk_real_size = m->size;
  disk->access_mode = TESTDISK_O_RDONLY;
  return disk;
}

static unsigned long long rng = 88172645463325252ull;
static unsigned long long next_random(void)
{
  rng ^= rng << 13;
  rng ^= rng >> 7;
  rng ^= rng << 17;
  return rng;
}

static void fill_random(unsigned char *buf, const size_t size)
{
  size_t i;
  for(i = 0; i < size; i++)
    buf[i] = (unsigned char)next_random();
}

/* The changes are sorted, whole sectors (but at the drive's end), apart, and made only
   of sectors that differ; their old bytes are the drive's, and applying them to a
   copy of the drive gives want. */
static void check_changes(const changes_t *c, const memory_t *m, const unsigned char *want,
    const unsigned sector, const char *what)
{
  unsigned char *copy = malloc(m->size);
  size_t i;
  memcpy(copy, m->bytes, m->size);
  for(i = 0; i < c->n; i++)
  {
    const change_t *ch = &c->items[i];
    uint64_t at;
    CHECK(ch->offset % sector == 0, "%s: change %zu starts mid-sector (%llu)", what, i, (unsigned long long)ch->offset);
    CHECK(ch->size % sector == 0 || ch->offset + ch->size == m->size, "%s: change %zu ends mid-sector", what, i);
    CHECK(ch->offset + ch->size <= m->size, "%s: change %zu goes past the end", what, i);
    if(i > 0)
      CHECK(c->items[i - 1].offset + c->items[i - 1].size < ch->offset, "%s: changes %zu and %zu touch", what, i - 1, i);
    CHECK(memcmp(ch->old, m->bytes + ch->offset, ch->size) == 0, "%s: change %zu's old bytes aren't the drive's", what, i);
    for(at = 0; at < ch->size; at += sector)
    {
      const size_t len = ch->size - at < sector ? (size_t)(ch->size - at) : sector;
      CHECK(memcmp(ch->old + at, ch->now + at, len) != 0, "%s: change %zu has a sector that doesn't change", what, i);
    }
    memcpy(copy + ch->offset, ch->now, ch->size);
  }
  CHECK(memcmp(copy, want, m->size) == 0, "%s: the changes don't give what was written", what);
  free(copy);
}

static void test_basics(void)
{
  memory_t m;
  unsigned char buf[2048];
  unsigned char patch[100];
  disk_t *staged;
  changes_t c;
  unsigned char *want;
  memset(&m, 0, sizeof(m));
  m.size = 1u << 20;
  m.bytes = malloc(m.size);
  fill_random(m.bytes, m.size);
  want = malloc(m.size);
  memcpy(want, m.bytes, m.size);
  staged = staging_new(memory_disk(&m, 512));
  CHECK(staged->access_mode & TESTDISK_O_RDWR, "the staged disk says it can't be written");

  /* Nothing staged: reads are the drive's, and there are no changes. */
  CHECK(staged->pread(staged, buf, sizeof(buf), 1000) == (int)sizeof(buf), "read failed");
  CHECK(memcmp(buf, m.bytes + 1000, sizeof(buf)) == 0, "unstaged read differs from the drive");
  CHECK(staging_changes(staged, &c) == 0 && c.n == 0, "changes listed before any write");
  changes_free(&c);

  /* Part of a sector. */
  fill_random(patch, sizeof(patch));
  CHECK(staged->pwrite(staged, patch, sizeof(patch), 700) == (int)sizeof(patch), "write failed");
  memcpy(want + 700, patch, sizeof(patch));
  CHECK(staged->pread(staged, buf, sizeof(buf), 0) == (int)sizeof(buf), "read failed");
  CHECK(memcmp(buf, want, sizeof(buf)) == 0, "read doesn't see the staged write");
  CHECK(m.writes == 0, "a write reached the drive");
  CHECK(staging_changes(staged, &c) == 0 && c.n == 1 && c.items[0].offset == 512 && c.items[0].size == 512,
      "one sector expected, at 512");
  check_changes(&c, &m, want, 512, "part of a sector");
  changes_free(&c);

  /* The same bytes as the drive: not a change. */
  CHECK(staged->pwrite(staged, m.bytes + 4096, 1024, 4096) == 1024, "write failed");
  CHECK(staging_changes(staged, &c) == 0 && c.n == 1, "writing the drive's own bytes made a change");
  changes_free(&c);

  /* Writing back what was there undoes the change. */
  CHECK(staged->pwrite(staged, m.bytes + 700, sizeof(patch), 700) == (int)sizeof(patch), "write failed");
  memcpy(want + 700, m.bytes + 700, sizeof(patch));
  CHECK(staging_changes(staged, &c) == 0 && c.n == 0, "a write put back is still listed");
  changes_free(&c);

  /* Two extents with a gap, then one write over both and the gap. */
  fill_random(buf, sizeof(buf));
  CHECK(staged->pwrite(staged, buf, 512, 10 * 512) == 512, "write failed");
  CHECK(staged->pwrite(staged, buf + 512, 512, 20 * 512) == 512, "write failed");
  memcpy(want + 10 * 512, buf, 512);
  memcpy(want + 20 * 512, buf + 512, 512);
  fill_random(buf, sizeof(buf));
  CHECK(staged->pwrite(staged, buf, 1500, 9 * 512 + 300) == 1500, "write failed");
  memcpy(want + 9 * 512 + 300, buf, 1500);
  fill_random(buf, sizeof(buf));
  CHECK(staged->pwrite(staged, buf, 2048, 19 * 512 + 7) == 2048, "write failed");
  memcpy(want + 19 * 512 + 7, buf, 2048);
  CHECK(staged->pread(staged, buf, sizeof(buf), 8 * 512) == (int)sizeof(buf), "read failed");
  CHECK(memcmp(buf, want + 8 * 512, sizeof(buf)) == 0, "merged writes read back wrong");
  CHECK(staged->pread(staged, buf, sizeof(buf), 18 * 512 + 3) == (int)sizeof(buf), "read failed");
  CHECK(memcmp(buf, want + 18 * 512 + 3, sizeof(buf)) == 0, "merged writes read back wrong");
  CHECK(staging_changes(staged, &c) == 0, "changes failed");
  check_changes(&c, &m, want, 512, "merged writes");
  changes_free(&c);

  /* Past the end: refused, as a drive would. */
  CHECK(staged->pwrite(staged, buf, 512, m.size - 100) < 0, "a write past the end was accepted");
  CHECK(m.writes == 0, "a write reached the drive");
  staged->clean(staged);
  free(want);
  free(m.bytes);
}

/* A drive whose size isn't whole sectors: the last part sector is a change of its own. */
static void test_odd_end(void)
{
  memory_t m;
  unsigned char buf[600];
  disk_t *staged;
  changes_t c;
  unsigned char *want;
  memset(&m, 0, sizeof(m));
  m.size = 64 * 512 + 100;
  m.bytes = malloc(m.size);
  fill_random(m.bytes, m.size);
  want = malloc(m.size);
  memcpy(want, m.bytes, m.size);
  staged = staging_new(memory_disk(&m, 512));
  fill_random(buf, sizeof(buf));
  CHECK(staged->pwrite(staged, buf, 150, m.size - 150) == 150, "write at the end failed");
  memcpy(want + m.size - 150, buf, 150);
  CHECK(staged->pread(staged, buf, 300, m.size - 300) == 300, "read at the end failed");
  CHECK(memcmp(buf, want + m.size - 300, 300) == 0, "read at the end differs");
  CHECK(staging_changes(staged, &c) == 0 && c.n == 1, "one change expected");
  check_changes(&c, &m, want, 512, "odd end");
  changes_free(&c);
  staged->clean(staged);
  free(want);
  free(m.bytes);
}

/* Sectors the drive can't read can't be staged (there would be no old bytes to check
   or keep), but once staged they read even if the drive stops reading them. */
static void test_unreadable(void)
{
  memory_t m;
  unsigned char buf[1024];
  unsigned char patch[1024];
  disk_t *staged;
  memset(&m, 0, sizeof(m));
  m.size = 1u << 16;
  m.bytes = malloc(m.size);
  fill_random(m.bytes, m.size);
  fill_random(patch, sizeof(patch));
  staged = staging_new(memory_disk(&m, 512));
  m.bad_from = 4096;
  m.bad_to = 4096 + 1024;
  CHECK(staged->pwrite(staged, patch, 100, 4096 + 10) < 0, "a write over sectors that can't be read was staged");
  CHECK(staged->pwrite(staged, patch, 1024, 4096) < 0, "whole sectors that can't be read were staged");
  m.bad_from = m.bad_to = 0;
  CHECK(staged->pwrite(staged, patch, 1024, 4096) == 1024, "write failed");
  m.bad_from = 4096;
  m.bad_to = 4096 + 1024;
  CHECK(staged->pread(staged, buf, 1024, 4096) == 1024, "a staged part doesn't read");
  CHECK(memcmp(buf, patch, 1024) == 0, "a staged part reads back wrong");
  CHECK(staged->pread(staged, buf, 1024, 4096 - 512) < 0, "a read with a part that can't be read worked");
  staged->clean(staged);
  free(m.bytes);
}

/* A long run of writes one sector after another (a FAT being written): one change, and
   fast, because each write adds an extent rather than copying the run so far. */
static void test_long_run(void)
{
  memory_t m;
  unsigned char sector[512];
  disk_t *staged;
  changes_t c;
  unsigned char *want;
  clock_t start;
  double seconds;
  uint64_t at;
  memset(&m, 0, sizeof(m));
  m.size = 16u << 20;
  m.bytes = calloc(1, m.size);
  want = calloc(1, m.size);
  staged = staging_new(memory_disk(&m, 512));
  start = clock();
  for(at = 1u << 20; at < (9u << 20); at += 512)
  {
    memset(sector, (int)(at >> 9) | 1, sizeof(sector));
    CHECK(staged->pwrite(staged, sector, 512, at) == 512, "write failed at %llu", (unsigned long long)at);
    memcpy(want + at, sector, 512);
  }
  seconds = (double)(clock() - start) / CLOCKS_PER_SEC;
  CHECK(seconds < 5.0, "16384 writes took %.1f s", seconds);
  CHECK(staging_changes(staged, &c) == 0 && c.n == 1 && c.items[0].size == (8u << 20), "one 8 MiB change expected");
  check_changes(&c, &m, want, 512, "long run");
  changes_free(&c);
  staged->clean(staged);
  free(want);
  free(m.bytes);
}

/* Changes listed by one staged disk, loaded into another: the same reads. Against a
   drive that has changed since, refused. */
static void test_load(void)
{
  memory_t m;
  unsigned char buf[4096];
  disk_t *a;
  disk_t *b;
  changes_t c;
  changes_t c2;
  cJSON *json;
  char error[300];
  int changed = 0;
  int i;
  memset(&m, 0, sizeof(m));
  m.size = 1u << 20;
  m.bytes = malloc(m.size);
  fill_random(m.bytes, m.size);
  a = staging_new(memory_disk(&m, 512));
  for(i = 0; i < 40; i++)
  {
    const unsigned size = (unsigned)(next_random() % 3000) + 1;
    const uint64_t at = next_random() % (m.size - size);
    fill_random(buf, size);
    CHECK(a->pwrite(a, buf, size, at) == (int)size, "write failed");
  }
  CHECK(staging_changes(a, &c) == 0 && c.n > 0, "no changes");
  /* Through JSON and back, as they travel to the app and back. */
  json = changes_to_json(&c, 0);
  changes_free(&c);
  CHECK(changes_from_json(json, &c, error, sizeof(error)) == 0, "changes_from_json: %s", error);
  cJSON_Delete(json);
  b = staging_new(memory_disk(&m, 512));
  CHECK(staging_load(b, &c, &changed, error, sizeof(error)) == 0 && !changed, "load failed: %s", error);
  for(i = 0; i < 64; i++)
  {
    unsigned char other[4096];
    const uint64_t at = (uint64_t)i * (m.size / 64);
    CHECK(a->pread(a, buf, sizeof(buf), at) == (int)sizeof(buf) && b->pread(b, other, sizeof(other), at) == (int)sizeof(other),
        "read failed");
    CHECK(memcmp(buf, other, sizeof(buf)) == 0, "loaded changes read differently at %llu", (unsigned long long)at);
  }
  CHECK(staging_changes(b, &c2) == 0 && c2.n == c.n, "loaded changes list differently");
  changes_free(&c2);
  b->clean(b);
  /* The drive changes under the first change: refused, and said so. */
  m.bytes[c.items[0].offset] ^= 0xff;
  b = staging_new(memory_disk(&m, 512));
  CHECK(staging_load(b, &c, &changed, error, sizeof(error)) < 0 && changed, "a changed drive was accepted");
  b->clean(b);
  changes_free(&c);
  a->clean(a);
  free(m.bytes);
}

/* Random writes and reads, against a plain copy with the same writes. */
static void test_random(const unsigned sector, const unsigned rounds)
{
  memory_t m;
  unsigned char *buf = malloc(16384);
  unsigned char *other = malloc(16384);
  unsigned char *want;
  disk_t *staged;
  changes_t c;
  unsigned r;
  memset(&m, 0, sizeof(m));
  m.size = 512u * 1024 + (sector == 512 ? 0 : 7);
  m.bytes = malloc(m.size);
  fill_random(m.bytes, m.size);
  /* Some sectors written with what they hold already, so some writes change nothing. */
  want = malloc(m.size);
  memcpy(want, m.bytes, m.size);
  staged = staging_new(memory_disk(&m, sector));
  for(r = 0; r < rounds; r++)
  {
    const unsigned size = (unsigned)(next_random() % (next_random() % 4 == 0 ? 16384 : 600)) + 1;
    const uint64_t at = next_random() % (m.size - size + 1);
    switch(next_random() % 4)
    {
      case 0:  /* the drive's own bytes, or what is staged there already */
        memcpy(buf, (next_random() & 1) ? m.bytes + at : want + at, size);
        break;
      case 1:  /* what was there before, put back */
        memcpy(buf, m.bytes + at, size);
        break;
      default:
        fill_random(buf, size);
    }
    CHECK(staged->pwrite(staged, buf, size, at) == (int)size, "round %u: write of %u at %llu failed",
        r, size, (unsigned long long)at);
    memcpy(want + at, buf, size);
    {
      const unsigned rsize = (unsigned)(next_random() % 16384) + 1;
      const uint64_t rat = next_random() % (m.size - rsize + 1);
      CHECK(staged->pread(staged, other, rsize, rat) == (int)rsize, "round %u: read failed", r);
      CHECK(memcmp(other, want + rat, rsize) == 0, "round %u: read of %u at %llu differs", r, rsize,
          (unsigned long long)rat);
    }
    if(r % 97 == 0 || r + 1 == rounds)
    {
      CHECK(staging_changes(staged, &c) == 0, "changes failed");
      check_changes(&c, &m, want, sector, "random");
      changes_free(&c);
    }
  }
  CHECK(m.writes == 0, "a write reached the drive");
  staged->clean(staged);
  free(want);
  free(buf);
  free(other);
  free(m.bytes);
}

static void test_base64(void)
{
  unsigned char data[200];
  size_t n;
  static const char *bad[] = { "A", "AB=C", "A===", "====", "AB*D", "ABC=D===", NULL };
  int i;
  for(n = 0; n < sizeof(data); n++)
  {
    char *text;
    unsigned char *back;
    size_t size = 0;
    fill_random(data, n);
    text = base64_encode(data, n);
    CHECK(text != NULL && strlen(text) == (n + 2) / 3 * 4, "base64 length for %zu bytes", n);
    back = base64_decode(text, &size);
    CHECK(back != NULL && size == n && memcmp(back, data, n) == 0, "base64 round trip of %zu bytes", n);
    free(text);
    free(back);
  }
  {
    size_t size = 0;
    unsigned char *back = base64_decode("TWFu", &size);
    CHECK(back != NULL && size == 3 && memcmp(back, "Man", 3) == 0, "base64 of Man");
    free(back);
    back = base64_decode("TWE=", &size);
    CHECK(back != NULL && size == 2 && memcmp(back, "Ma", 2) == 0, "base64 of Ma");
    free(back);
  }
  for(i = 0; bad[i] != NULL; i++)
  {
    size_t size = 0;
    unsigned char *back = base64_decode(bad[i], &size);
    CHECK(back == NULL, "\"%s\" was taken as base64", bad[i]);
    free(back);
  }
}

static void test_json(void)
{
  static const struct { const char *json; const char *why; } bad[] = {
    { "{}", "not a list" },
    { "[{\"offset\":0,\"old\":\"AA==\"}]", "no new" },
    { "[{\"offset\":-512,\"old\":\"AA==\",\"new\":\"AQ==\"}]", "negative offset" },
    { "[{\"offset\":1.5,\"old\":\"AA==\",\"new\":\"AQ==\"}]", "offset not whole" },
    { "[{\"offset\":0,\"old\":\"AAA=\",\"new\":\"AQ==\"}]", "lengths differ" },
    { "[{\"offset\":0,\"old\":\"\",\"new\":\"\"}]", "empty" },
    { "[{\"offset\":0,\"old\":\"A*==\",\"new\":\"AQ==\"}]", "not base64" },
    { "[{\"offset\":0,\"old\":\"AAA=\",\"new\":\"AQE=\"},{\"offset\":1,\"old\":\"AA==\",\"new\":\"AQ==\"}]", "overlap" },
    { NULL, NULL } };
  changes_t c;
  char error[300];
  cJSON *json;
  int i;
  for(i = 0; bad[i].json != NULL; i++)
  {
    json = cJSON_Parse(bad[i].json);
    CHECK(changes_from_json(json, &c, error, sizeof(error)) < 0, "accepted: %s", bad[i].why);
    cJSON_Delete(json);
  }
  /* Out of order comes back sorted; swapped trades old and new. */
  json = cJSON_Parse("[{\"offset\":4096,\"old\":\"AAA=\",\"new\":\"AQE=\"},{\"offset\":1,\"old\":\"AA==\",\"new\":\"AQ==\"}]");
  CHECK(changes_from_json(json, &c, error, sizeof(error)) == 0 && c.n == 2 && c.items[0].offset == 1 &&
      c.items[1].offset == 4096 && c.items[1].size == 2 && changes_bytes(&c) == 3, "two changes, sorted");
  cJSON_Delete(json);
  json = changes_to_json(&c, 1);
  {
    const cJSON *first = cJSON_GetArrayItem(json, 0);
    CHECK(strcmp(cJSON_GetObjectItem(first, "old")->valuestring, "AQ==") == 0 &&
        strcmp(cJSON_GetObjectItem(first, "new")->valuestring, "AA==") == 0, "swapped");
  }
  cJSON_Delete(json);
  changes_free(&c);
}

int main(void)
{
  test_base64();
  test_json();
  test_basics();
  test_odd_end();
  test_unreadable();
  test_long_run();
  test_load();
  test_random(512, 3000);
  test_random(4096, 1500);
  if(failures > 0)
  {
    fprintf(stderr, "%d checks failed\n", failures);
    return 1;
  }
  printf("staging: all checks passed\n");
  return 0;
}
