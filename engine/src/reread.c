/*
 * salvor-engine — the partitions the system should know after a write, and the steps
 * that bring it there one at a time (reread.h).
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "reread.h"

int layout_add(layout_t *layout, const unsigned number, const uint64_t start, const uint64_t size,
    const int extended)
{
  layout_part_t *more;
  if(layout->n >= LAYOUT_MAX)
    return -1;
  more = realloc(layout->items, (layout->n + 1) * sizeof(*more));
  if(more == NULL)
    return -1;
  layout->items = more;
  more[layout->n].number = number;
  more[layout->n].start = start;
  more[layout->n].size = size;
  more[layout->n].extended = extended;
  layout->n++;
  return 0;
}

void layout_free(layout_t *layout)
{
  free(layout->items);
  layout->items = NULL;
  layout->n = 0;
}

/* A whole number of bytes that a double holds exactly (below 2^53). */
static int whole(const cJSON *item, uint64_t *out)
{
  if(!cJSON_IsNumber(item) || item->valuedouble < 0 || item->valuedouble > 9007199254740992.0
     || item->valuedouble != (double)(uint64_t)item->valuedouble)
    return -1;
  *out = (uint64_t)item->valuedouble;
  return 0;
}

int layout_from_json(const cJSON *json, const uint64_t device_size, layout_t *out, char *error, const size_t size)
{
  const cJSON *item;
  out->items = NULL;
  out->n = 0;
  if(!cJSON_IsArray(json) || cJSON_GetArraySize(json) > LAYOUT_MAX)
  {
    snprintf(error, size, "layout must be a list of at most %d partitions, as stage_partitions gave it.", LAYOUT_MAX);
    return -1;
  }
  cJSON_ArrayForEach(item, json)
  {
    uint64_t number, start, length;
    size_t i;
    const cJSON *extended = cJSON_GetObjectItemCaseSensitive(item, "extended");
    if(whole(cJSON_GetObjectItemCaseSensitive(item, "number"), &number) < 0 || number < 1 || number > LAYOUT_MAX
       || whole(cJSON_GetObjectItemCaseSensitive(item, "start"), &start) < 0
       || whole(cJSON_GetObjectItemCaseSensitive(item, "size"), &length) < 0 || length == 0
       || (extended != NULL && !cJSON_IsBool(extended)))
    {
      snprintf(error, size, "Each partition in layout needs a number (1 to %d), a start and a size in bytes.", LAYOUT_MAX);
      layout_free(out);
      return -1;
    }
    if(device_size > 0 && (start >= device_size || length > device_size - start))
    {
      snprintf(error, size, "Partition %u in layout lies past the end of the drive.", (unsigned)number);
      layout_free(out);
      return -1;
    }
    for(i = 0; i < out->n; i++)
      if(out->items[i].number == number)
      {
        snprintf(error, size, "layout has partition %u twice.", (unsigned)number);
        layout_free(out);
        return -1;
      }
    if(layout_add(out, (unsigned)number, start, length, cJSON_IsTrue(extended)) < 0)
    {
      snprintf(error, size, "Out of memory.");
      layout_free(out);
      return -1;
    }
  }
  return 0;
}

cJSON *layout_to_json(const layout_t *layout)
{
  cJSON *list = cJSON_CreateArray();
  size_t i;
  for(i = 0; i < layout->n; i++)
  {
    cJSON *part = cJSON_CreateObject();
    cJSON_AddNumberToObject(part, "number", layout->items[i].number);
    cJSON_AddNumberToObject(part, "start", (double)layout->items[i].start);
    cJSON_AddNumberToObject(part, "size", (double)layout->items[i].size);
    if(layout->items[i].extended)
      cJSON_AddBoolToObject(part, "extended", 1);
    cJSON_AddItemToArray(list, part);
  }
  return list;
}

/* A number from a one-line sysfs file; 0, or -1. */
static int read_number(const char *dir, const char *name, const char *file, uint64_t *out)
{
  char path[1024];
  char text[64];
  FILE *f;
  char *end;
  if(snprintf(path, sizeof(path), "%s/%s/%s", dir, name, file) >= (int)sizeof(path))
    return -1;
  f = fopen(path, "r");
  if(f == NULL)
    return -1;
  if(fgets(text, sizeof(text), f) == NULL)
  {
    fclose(f);
    return -1;
  }
  fclose(f);
  *out = strtoull(text, &end, 10);
  return end != text && (*end == '\n' || *end == '\0') ? 0 : -1;
}

int layout_from_sysfs(const char *dir, layout_t *out)
{
  DIR *d = opendir(dir);
  struct dirent *entry;
  out->items = NULL;
  out->n = 0;
  if(d == NULL)
    return -1;
  while((entry = readdir(d)) != NULL)
  {
    uint64_t number, start, length;
    if(entry->d_name[0] == '.')
      continue;
    if(read_number(dir, entry->d_name, "partition", &number) < 0
       || read_number(dir, entry->d_name, "start", &start) < 0
       || read_number(dir, entry->d_name, "size", &length) < 0
       || number < 1 || number > LAYOUT_MAX)
      continue;
    /* The system counts in 512-byte units whatever the drive's sector size. */
    if(layout_add(out, (unsigned)number, start * 512, length * 512, 0) < 0)
    {
      closedir(d);
      layout_free(out);
      return -1;
    }
  }
  closedir(d);
  return 0;
}

void layout_partition_name(const char *disk, const unsigned number, char *out, const size_t size)
{
  const size_t n = strlen(disk);
  snprintf(out, size, "%s%s%u", disk, n > 0 && disk[n - 1] >= '0' && disk[n - 1] <= '9' ? "p" : "", number);
}

uint64_t layout_system_size(const layout_part_t *part, const unsigned sector_size)
{
  uint64_t stub;
  if(!part->extended)
    return part->size;
  stub = sector_size > 1024 ? sector_size : 1024;
  return part->size < stub ? part->size : stub;
}

static const layout_part_t *numbered(const layout_t *layout, const unsigned number)
{
  size_t i;
  for(i = 0; i < layout->n; i++)
    if(layout->items[i].number == number)
      return &layout->items[i];
  return NULL;
}

size_t reread_plan(const layout_t *have, const layout_t *wanted, const unsigned sector_size, reread_step_t *steps)
{
  size_t n = 0;
  size_t i;
  int pass;
  /* Deletions, then resizes, then additions. */
  for(pass = 0; pass < 3; pass++)
  {
    for(i = 0; i < have->n; i++)
    {
      const layout_part_t *h = &have->items[i];
      const layout_part_t *w = numbered(wanted, h->number);
      if(pass == 0 && (w == NULL || w->start != h->start))
      {
        steps[n].kind = REREAD_DELETE;
        steps[n].number = h->number;
        steps[n].start = h->start;
        steps[n].size = h->size;
        n++;
      }
      else if(pass == 1 && w != NULL && w->start == h->start && layout_system_size(w, sector_size) != h->size)
      {
        steps[n].kind = REREAD_RESIZE;
        steps[n].number = w->number;
        steps[n].start = w->start;
        steps[n].size = layout_system_size(w, sector_size);
        n++;
      }
    }
    if(pass != 2)
      continue;
    for(i = 0; i < wanted->n; i++)
    {
      const layout_part_t *w = &wanted->items[i];
      const layout_part_t *h = numbered(have, w->number);
      if(h == NULL || h->start != w->start)
      {
        steps[n].kind = REREAD_ADD;
        steps[n].number = w->number;
        steps[n].start = w->start;
        steps[n].size = layout_system_size(w, sector_size);
        n++;
      }
    }
  }
  return n;
}
