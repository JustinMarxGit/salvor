/*
 * salvor-engine — Disk tools: the sector viewer (TestDisk's hidden Editor, E on its
 * disk menu): sectors by their number or their place in the geometry, as bytes the app
 * shows, and TestDisk's own hex dump of them in the log. Read-only.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <config.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "types.h"
#include "common.h"
#include "fnctdsk.h"
#include "log.h"
#include "cJSON.h"
#include "changes.h"
#include "partitions.h"
#include "disktools.h"

#define MOST_SECTORS 64

/* A whole number in 0..most from obj[name]: 0 with *out set, -1 when it isn't one. */
static int count_param(const cJSON *obj, const char *name, const double most, uint64_t *out)
{
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, name);
  if(!cJSON_IsNumber(item) || item->valuedouble < 0 || item->valuedouble > most ||
      item->valuedouble != (double)(uint64_t)item->valuedouble)
    return -1;
  *out = (uint64_t)item->valuedouble;
  return 0;
}

cJSON *disktools_read_sectors(const cJSON *params, const char **code, char *error, size_t size)
{
  const cJSON *lba_item = cJSON_GetObjectItemCaseSensitive(params, "lba");
  const cJSON *chs_item = cJSON_GetObjectItemCaseSensitive(params, "chs");
  const cJSON *count_item = cJSON_GetObjectItemCaseSensitive(params, "count");
  const cJSON *log_item = cJSON_GetObjectItemCaseSensitive(params, "log");
  uint64_t lba = 0;
  uint64_t count = 1;
  uint64_t total;
  uint64_t real;
  CHS_t chs = { 0, 0, 0 };
  disk_t *disk;
  unsigned char *buffer;
  char *text;
  cJSON *result;
  cJSON *place;
  *code = "bad_params";
  if(!cJSON_IsString(cJSON_GetObjectItemCaseSensitive(params, "path")))
  {
    snprintf(error, size, "path is required.");
    return NULL;
  }
  if((lba_item != NULL) == (chs_item != NULL))
  {
    snprintf(error, size, "Give lba, or chs as {cylinder, head, sector}, not both.");
    return NULL;
  }
  if(lba_item != NULL && count_param(params, "lba", 9007199254740991.0, &lba) < 0)
  {
    snprintf(error, size, "lba must be a sector number.");
    return NULL;
  }
  if(chs_item != NULL)
  {
    uint64_t c, h, s;
    if(!cJSON_IsObject(chs_item) || count_param(chs_item, "cylinder", 4294967295.0, &c) < 0 ||
        count_param(chs_item, "head", 255, &h) < 0 || count_param(chs_item, "sector", 4294967295.0, &s) < 0 || s < 1)
    {
      snprintf(error, size, "chs must be {cylinder, head, sector}: whole numbers, the sector from 1.");
      return NULL;
    }
    chs.cylinder = (unsigned long int)c;
    chs.head = (unsigned int)h;
    chs.sector = (unsigned int)s;
  }
  if(count_item != NULL && (count_param(params, "count", MOST_SECTORS, &count) < 0 || count < 1))
  {
    snprintf(error, size, "count must be from 1 to %d.", MOST_SECTORS);
    return NULL;
  }
  if(log_item != NULL && !cJSON_IsBool(log_item))
  {
    snprintf(error, size, "log must be true or false.");
    return NULL;
  }
  disk = partitions_open_staged(params, code, error, size);
  if(disk == NULL)
    return NULL;
  total = disk->disk_size / disk->sector_size;
  /* After a geometry change TestDisk counts whole cylinders, which can be past what the
     drive or image really holds (disk_real_size). */
  real = disk->disk_real_size > 0 && disk->disk_real_size / disk->sector_size < total ?
    disk->disk_real_size / disk->sector_size : total;
  if(chs_item != NULL)
  {
    if(chs.head >= disk->geom.heads_per_cylinder || chs.sector > disk->geom.sectors_per_head ||
        chs.cylinder >= disk->geom.cylinders)
    {
      *code = "out_of_range";
      snprintf(error, size, "The drive's geometry has %lu cylinders, %u heads and %u sectors per track: "
          "that place isn't on it.", (unsigned long)disk->geom.cylinders, disk->geom.heads_per_cylinder,
          disk->geom.sectors_per_head);
      disk->clean(disk);
      return NULL;
    }
    lba = CHS2offset(disk, &chs) / disk->sector_size;
  }
  if(lba >= total)
  {
    *code = "out_of_range";
    snprintf(error, size, "The drive has %llu sectors: the last is %llu.", (long long unsigned)total,
        (long long unsigned)(total > 0 ? total - 1 : 0));
    disk->clean(disk);
    return NULL;
  }
  if(count > total - lba)
    count = total - lba;
  buffer = (unsigned char *)MALLOC(count * disk->sector_size);
  if((uint64_t)disk->pread(disk, buffer, count * disk->sector_size, lba * disk->sector_size) !=
      count * disk->sector_size)
  {
    *code = "read_failed";
    if(lba >= real)
      snprintf(error, size, "Sector %llu is past the drive's real end: it holds %llu sectors of this size. "
          "TestDisk counts whole cylinders, which can come to more.", (long long unsigned)lba,
          (long long unsigned)real);
    else
      snprintf(error, size, "The drive didn't return sector %llu: it may have a bad area there.",
          (long long unsigned)lba);
    free(buffer);
    disk->clean(disk);
    return NULL;
  }
  result = cJSON_CreateObject();
  cJSON_AddNumberToObject(result, "lba", (double)lba);
  cJSON_AddNumberToObject(result, "count", (double)count);
  cJSON_AddNumberToObject(result, "sector_size", disk->sector_size);
  cJSON_AddNumberToObject(result, "sectors", (double)total);
  cJSON_AddNumberToObject(result, "real_sectors", (double)real);
  place = cJSON_AddObjectToObject(result, "chs");
  cJSON_AddNumberToObject(place, "cylinder", offset2cylinder(disk, lba * disk->sector_size));
  cJSON_AddNumberToObject(place, "head", offset2head(disk, lba * disk->sector_size));
  cJSON_AddNumberToObject(place, "sector", offset2sector(disk, lba * disk->sector_size));
  text = base64_encode(buffer, count * disk->sector_size);
  cJSON_AddStringToObject(result, "data", text != NULL ? text : "");
  free(text);
  if(cJSON_IsTrue(log_item))
  {
    log_info("Sector %llu (CHS %u/%u/%u), %llu sector(s) of %u bytes:\n", (long long unsigned)lba,
        offset2cylinder(disk, lba * disk->sector_size), offset2head(disk, lba * disk->sector_size),
        offset2sector(disk, lba * disk->sector_size), (long long unsigned)count, disk->sector_size);
    dump_log(buffer, (unsigned int)(count * disk->sector_size));
  }
  free(buffer);
  disk->clean(disk);
  return result;
}
