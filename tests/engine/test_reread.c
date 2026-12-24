/*
 * What the system is told after a write when it can't read the whole partition table
 * again (engine/src/reread.c): a drive's partitions as sysfs lists them, compared with
 * the new table, give the steps that bring the system into line. A fake sysfs folder
 * stands in for /sys/dev/block/MAJ:MIN.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include "reread.h"

#ifdef _WIN32
#include <direct.h>
#define make_dir(path) _mkdir(path)
#else
#define make_dir(path) mkdir(path, 0700)
#endif

static int failures = 0;

#define CHECK(cond, ...) do { if(!(cond)) { failures++; fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
  fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while(0)

#define MiB (1024ULL * 1024ULL)

static void write_file(const char *dir, const char *name, const char *file, const char *text)
{
  char path[1024];
  FILE *f;
  snprintf(path, sizeof(path), "%s/%s", dir, name);
  make_dir(path);
  snprintf(path, sizeof(path), "%s/%s/%s", dir, name, file);
  f = fopen(path, "w");
  if(f == NULL)
  {
    perror(path);
    exit(2);
  }
  fputs(text, f);
  fclose(f);
}

static void remove_tree(const char *dir)
{
  static const char *const names[] = { "sdz1", "sdz2", "sdz5", "queue", "holders" };
  static const char *const files[] = { "partition", "start", "size", "dev" };
  char path[1024];
  size_t i, j;
  for(i = 0; i < sizeof(names) / sizeof(names[0]); i++)
  {
    for(j = 0; j < sizeof(files) / sizeof(files[0]); j++)
    {
      snprintf(path, sizeof(path), "%s/%s/%s", dir, names[i], files[j]);
      remove(path);
    }
    snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
    rmdir(path);
  }
  rmdir(dir);
}

static layout_t parts(const layout_part_t *items, const size_t n)
{
  layout_t l = { NULL, 0 };
  size_t i;
  for(i = 0; i < n; i++)
    layout_add(&l, items[i].number, items[i].start, items[i].size, items[i].extended);
  return l;
}

static const char *kind_name(const reread_kind_t kind)
{
  return kind == REREAD_DELETE ? "delete" : kind == REREAD_RESIZE ? "resize" : "add";
}

/* The steps as text, "delete 1, add 1 at 1048576+2097152", to compare in one go. */
static void steps_text(const reread_step_t *steps, const size_t n, char *out, const size_t size)
{
  size_t i;
  out[0] = '\0';
  for(i = 0; i < n; i++)
  {
    char one[96];
    if(steps[i].kind == REREAD_DELETE)
      snprintf(one, sizeof(one), "%sdelete %u", i > 0 ? ", " : "", steps[i].number);
    else
      snprintf(one, sizeof(one), "%s%s %u at %llu+%llu", i > 0 ? ", " : "", kind_name(steps[i].kind), steps[i].number,
          (unsigned long long)steps[i].start, (unsigned long long)steps[i].size);
    strncat(out, one, size - strlen(out) - 1);
  }
}

static void plan_is(const layout_t *have, const layout_t *wanted, const unsigned sector, const char *expected,
    const int line)
{
  reread_step_t *steps = calloc(2 * (have->n + wanted->n) + 1, sizeof(*steps));
  char text[1024];
  const size_t n = reread_plan(have, wanted, sector, steps);
  steps_text(steps, n, text, sizeof(text));
  if(strcmp(text, expected) != 0)
  {
    failures++;
    fprintf(stderr, "FAIL line %d: steps \"%s\", expected \"%s\"\n", line, text, expected);
  }
  free(steps);
}
#define PLAN_IS(have, wanted, sector, expected) plan_is(have, wanted, sector, expected, __LINE__)

static void sysfs_is_read(void)
{
  const char *base = getenv("SALVOR_TEST_DIR");
  char dir[900];
  layout_t l;
  size_t i;
  snprintf(dir, sizeof(dir), "%s/salvor-reread-%ld", base != NULL ? base : ".", (long)getpid());
  make_dir(dir);
  /* Two partitions and a logical one, as sysfs has them: 512-byte units. */
  write_file(dir, "sdz1", "partition", "1\n");
  write_file(dir, "sdz1", "start", "2048\n");
  write_file(dir, "sdz1", "size", "131072\n");
  write_file(dir, "sdz2", "partition", "2\n");
  write_file(dir, "sdz2", "start", "133120\n");
  write_file(dir, "sdz2", "size", "2\n");
  write_file(dir, "sdz5", "partition", "5\n");
  write_file(dir, "sdz5", "start", "135168\n");
  write_file(dir, "sdz5", "size", "65536\n");
  /* Not partitions: no partition file, or a broken one. */
  write_file(dir, "queue", "dev", "8:0\n");
  write_file(dir, "holders", "partition", "x\n");
  CHECK(layout_from_sysfs(dir, &l) == 0, "the folder wasn't read");
  CHECK(l.n == 3, "%zu partitions read, expected 3", l.n);
  for(i = 0; i < l.n; i++)
  {
    const layout_part_t *p = &l.items[i];
    if(p->number == 1)
      CHECK(p->start == 2048ULL * 512 && p->size == 131072ULL * 512, "partition 1 read wrong");
    else if(p->number == 2)
      CHECK(p->start == 133120ULL * 512 && p->size == 1024, "partition 2 read wrong");
    else if(p->number == 5)
      CHECK(p->start == 135168ULL * 512 && p->size == 65536ULL * 512, "partition 5 read wrong");
    else
      CHECK(0, "partition %u isn't there", p->number);
  }
  layout_free(&l);
  remove_tree(dir);
  CHECK(layout_from_sysfs(dir, &l) == -1, "a folder that isn't there was read");
}

static void plans(void)
{
  const layout_part_t one[] = { { 1, 1 * MiB, 64 * MiB, 0 } };
  const layout_part_t two[] = { { 1, 1 * MiB, 64 * MiB, 0 }, { 2, 65 * MiB, 64 * MiB, 0 } };
  const layout_part_t moved[] = { { 1, 2 * MiB, 64 * MiB, 0 } };
  const layout_part_t grown[] = { { 1, 1 * MiB, 128 * MiB, 0 } };
  const layout_part_t none[] = { { 0, 0, 0, 0 } };
  /* An MBR with an extended partition and one logical, as the new table has it, and as
     the system keeps it (the extended one as a two-unit stub). */
  const layout_part_t ext_wanted[] = { { 1, 1 * MiB, 64 * MiB, 0 }, { 2, 65 * MiB, 128 * MiB, 1 },
                                       { 5, 66 * MiB, 32 * MiB, 0 } };
  const layout_part_t ext_have[] = { { 1, 1 * MiB, 64 * MiB, 0 }, { 2, 65 * MiB, 1024, 0 },
                                     { 5, 66 * MiB, 32 * MiB, 0 } };
  const layout_part_t ext_have_4k[] = { { 1, 1 * MiB, 64 * MiB, 0 }, { 2, 65 * MiB, 4096, 0 } };
  layout_t have, wanted;

  have = parts(one, 1);
  wanted = parts(one, 1);
  PLAN_IS(&have, &wanted, 512, "");
  layout_free(&wanted);

  wanted = parts(two, 2);
  PLAN_IS(&have, &wanted, 512, "add 2 at 68157440+67108864");
  layout_free(&wanted);

  wanted = parts(moved, 1);
  PLAN_IS(&have, &wanted, 512, "delete 1, add 1 at 2097152+67108864");
  layout_free(&wanted);

  wanted = parts(grown, 1);
  PLAN_IS(&have, &wanted, 512, "resize 1 at 1048576+134217728");
  layout_free(&wanted);

  /* Every partition gone from the table. */
  wanted = parts(none, 0);
  PLAN_IS(&have, &wanted, 512, "delete 1");
  layout_free(&wanted);
  layout_free(&have);

  /* Deletions, then resizes, then additions, whatever order they're listed in. */
  {
    const layout_part_t before[] = { { 2, 65 * MiB, 64 * MiB, 0 }, { 1, 1 * MiB, 32 * MiB, 0 }, { 3, 129 * MiB, 8 * MiB, 0 } };
    const layout_part_t after[] = { { 4, 140 * MiB, 8 * MiB, 0 }, { 1, 1 * MiB, 64 * MiB, 0 }, { 2, 70 * MiB, 8 * MiB, 0 } };
    have = parts(before, 3);
    wanted = parts(after, 3);
    PLAN_IS(&have, &wanted, 512, "delete 2, delete 3, resize 1 at 1048576+67108864, "
        "add 4 at 146800640+8388608, add 2 at 73400320+8388608");
    layout_free(&have);
    layout_free(&wanted);
  }

  /* The extended partition matches its stub: nothing to do. Added, it's added as one. */
  have = parts(ext_have, 3);
  wanted = parts(ext_wanted, 3);
  PLAN_IS(&have, &wanted, 512, "");
  layout_free(&have);
  have = parts(one, 1);
  PLAN_IS(&have, &wanted, 512, "add 2 at 68157440+1024, add 5 at 69206016+33554432");
  layout_free(&have);
  /* 4096-byte sectors: the stub is one sector. */
  have = parts(ext_have_4k, 2);
  PLAN_IS(&have, &wanted, 4096, "add 5 at 69206016+33554432");
  layout_free(&have);
  layout_free(&wanted);
}

static void json(void)
{
  static const char *const bad[] = {
    "{}",
    "[{\"number\": 0, \"start\": 0, \"size\": 512}]",
    "[{\"number\": 257, \"start\": 0, \"size\": 512}]",
    "[{\"number\": 1, \"start\": -1, \"size\": 512}]",
    "[{\"number\": 1, \"start\": 0, \"size\": 0}]",
    "[{\"number\": 1, \"start\": 0.5, \"size\": 512}]",
    "[{\"number\": 1, \"start\": 0, \"size\": 512, \"extended\": 1}]",
    "[{\"number\": 1, \"start\": 0, \"size\": 512}, {\"number\": 1, \"start\": 1024, \"size\": 512}]",
    "[{\"number\": 1, \"start\": 1048064, \"size\": 1024}]",
  };
  const char *good = "[{\"number\": 1, \"start\": 1048576, \"size\": 67108864},"
                     " {\"number\": 2, \"start\": 68157440, \"size\": 1024, \"extended\": true}]";
  layout_t l;
  char error[300];
  size_t i;
  for(i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
  {
    cJSON *j = cJSON_Parse(bad[i]);
    CHECK(layout_from_json(j, 1048576, &l, error, sizeof(error)) == -1 && l.n == 0, "taken: %s", bad[i]);
    cJSON_Delete(j);
  }
  {
    cJSON *j = cJSON_Parse(good);
    cJSON *back;
    char *text;
    CHECK(layout_from_json(j, 0, &l, error, sizeof(error)) == 0, "refused: %s", error);
    CHECK(l.n == 2 && l.items[1].extended && !l.items[0].extended && l.items[1].start == 68157440ULL, "read wrong");
    back = layout_to_json(&l);
    text = cJSON_PrintUnformatted(back);
    CHECK(strcmp(text, "[{\"number\":1,\"start\":1048576,\"size\":67108864},"
                       "{\"number\":2,\"start\":68157440,\"size\":1024,\"extended\":true}]") == 0, "written as %s", text);
    cJSON_free(text);
    cJSON_Delete(back);
    cJSON_Delete(j);
    layout_free(&l);
  }
}

/* Names as Linux gives them, for the message that says which partitions kept their place. */
static void names(void)
{
  static const struct { const char *disk; unsigned number; const char *name; } cases[] = {
    { "sdb", 1, "sdb1" }, { "sdb", 5, "sdb5" }, { "vda", 12, "vda12" },
    { "nvme0n1", 1, "nvme0n1p1" }, { "mmcblk0", 2, "mmcblk0p2" }, { "loop7", 1, "loop7p1" },
  };
  size_t i;
  for(i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
  {
    char name[64];
    layout_partition_name(cases[i].disk, cases[i].number, name, sizeof(name));
    CHECK(strcmp(name, cases[i].name) == 0, "%s %u named %s, expected %s", cases[i].disk, cases[i].number, name,
          cases[i].name);
  }
}

int main(void)
{
  sysfs_is_read();
  plans();
  json();
  names();
  if(failures > 0)
  {
    fprintf(stderr, "%d failures\n", failures);
    return 1;
  }
  printf("reread: all checks passed\n");
  return 0;
}
