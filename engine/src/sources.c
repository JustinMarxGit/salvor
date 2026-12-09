/*
 * salvor-engine — drives, volumes and images: listing them and reading one.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Everything here opens devices read-only (TESTDISK_O_RDONLY) and only reads.
 */
#ifdef HAVE_CONFIG_H
#include <config.h>
#endif
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "types.h"
#include "common.h"
#include "hdaccess.h"
#include "fnctdsk.h"
#include "partauto.h"
#include "hidden.h"
#include "intrf.h"
#include "cJSON.h"
#include "platform.h"
#include "sources.h"

extern const arch_fnct_t arch_none;

static const int read_only_mode = TESTDISK_O_RDONLY | TESTDISK_O_READAHEAD_8K;

/* ---- text ---------------------------------------------------------------------------- */

/* Labels, models and names come from disks in any encoding; the protocol is UTF-8.
   Invalid bytes become U+FFFD and trailing spaces go. NULL stays null. */
static cJSON *text_item(const char *s)
{
  size_t len, i, o = 0;
  char *clean;
  cJSON *item;
  if(s == NULL)
    return cJSON_CreateNull();
  len = strlen(s);
  while(len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t'))
    len--;
  clean = malloc(len * 3 + 1);
  if(clean == NULL)
    return cJSON_CreateNull();
  for(i = 0; i < len;)
  {
    const unsigned char c = (unsigned char)s[i];
    unsigned int need = 0;
    unsigned char lo = 0x80, hi = 0xBF;
    if(c < 0x80)
    {
      clean[o++] = (char)c;
      i++;
      continue;
    }
    if(c >= 0xC2 && c <= 0xDF)
      need = 1;
    else if(c >= 0xE0 && c <= 0xEF)
    {
      need = 2;
      if(c == 0xE0)
        lo = 0xA0;
      else if(c == 0xED)
        hi = 0x9F;
    }
    else if(c >= 0xF0 && c <= 0xF4)
    {
      need = 3;
      if(c == 0xF0)
        lo = 0x90;
      else if(c == 0xF4)
        hi = 0x8F;
    }
    if(need > 0 && i + need < len + 1)
    {
      unsigned int k;
      int ok = 1;
      for(k = 1; k <= need && ok; k++)
      {
        const unsigned char cc = (unsigned char)s[i + k];
        if(i + k >= len)
          ok = 0;
        else if(k == 1)
          ok = cc >= lo && cc <= hi;
        else
          ok = cc >= 0x80 && cc <= 0xBF;
      }
      if(ok)
      {
        memcpy(&clean[o], &s[i], need + 1);
        o += need + 1;
        i += need + 1;
        continue;
      }
    }
    clean[o++] = (char)0xEF;
    clean[o++] = (char)0xBF;
    clean[o++] = (char)0xBD;
    i++;
  }
  clean[o] = '\0';
  item = cJSON_CreateString(clean);
  free(clean);
  return item;
}

static void add_text(cJSON *obj, const char *key, const char *s)
{
  cJSON_AddItemToObject(obj, key, text_item(s));
}

static void add_tristate(cJSON *obj, const char *key, int value)
{
  if(value < 0)
    cJSON_AddNullToObject(obj, key);
  else
    cJSON_AddBoolToObject(obj, key, value);
}

/* A growing text buffer for the drive report. */
typedef struct
{
  char *text;
  size_t len, cap;
} strbuf_t;

static void sb_printf(strbuf_t *sb, const char *fmt, ...)
{
  va_list ap;
  int n;
  for(;;)
  {
    if(sb->cap - sb->len < 256)
    {
      const size_t cap = sb->cap == 0 ? 4096 : sb->cap * 2;
      char *bigger = realloc(sb->text, cap);
      if(bigger == NULL)
        return;
      sb->text = bigger;
      sb->cap = cap;
    }
    va_start(ap, fmt);
    n = vsnprintf(sb->text + sb->len, sb->cap - sb->len, fmt, ap);
    va_end(ap);
    if(n < 0)
      return;
    if((size_t)n < sb->cap - sb->len)
    {
      sb->len += (size_t)n;
      return;
    }
    sb->cap = sb->len + (size_t)n + 256;  /* grow to fit and try again */
    {
      char *bigger = realloc(sb->text, sb->cap);
      if(bigger == NULL)
        return;
      sb->text = bigger;
    }
  }
}

/* ---- partition tables and filesystems ------------------------------------------------- */

static const char *table_id(const arch_fnct_t *arch)
{
  static const struct { const char *option, *id; } ids[] = {
    { "partition_i386", "intel" }, { "partition_gpt", "gpt" }, { "partition_none", "none" },
    { "partition_mac", "mac" }, { "partition_sun", "sun" }, { "partition_xbox", "xbox" },
    { "partition_humax", "humax" }, { NULL, NULL }
  };
  unsigned int i;
  if(arch == NULL || arch->part_name_option == NULL)
    return "unknown";
  for(i = 0; ids[i].option != NULL; i++)
    if(strcmp(arch->part_name_option, ids[i].option) == 0)
      return ids[i].id;
  return "unknown";
}

static const char *status_id(status_type_t status)
{
  switch(status)
  {
    case STATUS_DELETED: return "deleted";
    case STATUS_PRIM: return "primary";
    case STATUS_PRIM_BOOT: return "bootable";
    case STATUS_LOG: return "logical";
    case STATUS_EXT: return "extended";
    case STATUS_EXT_IN_EXT: return "extended_in_extended";
  }
  return "unknown";
}

/* "HFS+" → "hfsplus", "Linux SWAP" → "linuxswap": a stable key for colours. */
static void fs_key(const char *name, char *key, size_t size)
{
  size_t o = 0;
  for(; name != NULL && *name != '\0' && o + 5 < size; name++)
  {
    const char c = *name;
    if(c >= 'A' && c <= 'Z')
      key[o++] = (char)(c - 'A' + 'a');
    else if((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
      key[o++] = c;
    else if(c == '+')
    {
      memcpy(&key[o], "plus", 4);
      o += 4;
    }
  }
  key[o] = '\0';
}

static int is_bitlocker(disk_t *disk, const partition_t *partition)
{
  unsigned char *sector;
  int found = 0;
  if(disk->sector_size < 512 || partition->part_size < disk->sector_size)
    return 0;
  sector = malloc(disk->sector_size);
  if(sector == NULL)
    return 0;
  if(disk->pread(disk, sector, disk->sector_size, partition->part_offset) == (int)disk->sector_size)
    found = memcmp(sector + 3, "-FVE-FS-", 8) == 0;
  free(sector);
  return found;
}

static cJSON *partition_object(disk_t *disk, const partition_t *partition, int *bitlocker)
{
  cJSON *p = cJSON_CreateObject();
  const char *fs_name = arch_none.get_partition_typename(partition);
  const char *type_name = partition->arch != NULL && partition->arch->get_partition_typename != NULL ?
    partition->arch->get_partition_typename(partition) : NULL;
  const uint64_t sector = disk->sector_size;
  char key[64];
  fs_key(fs_name, key, sizeof(key));
  cJSON_AddNumberToObject(p, "index", partition->order);
  cJSON_AddStringToObject(p, "status", status_id(partition->status));
  cJSON_AddNumberToObject(p, "start", (double)(partition->part_offset / sector));
  cJSON_AddNumberToObject(p, "end", (double)((partition->part_offset + partition->part_size) / sector) - 1);
  cJSON_AddNumberToObject(p, "size", (double)partition->part_size);
  cJSON_AddStringToObject(p, "fs", fs_name != NULL ? key : "unknown");
  add_text(p, "fs_name", fs_name);
  add_text(p, "label", partition->fsname[0] != '\0' ? partition->fsname : NULL);
  add_text(p, "name", partition->partname[0] != '\0' ? partition->partname : NULL);
  add_text(p, "type", type_name);
  add_text(p, "info", partition->info[0] != '\0' ? partition->info : NULL);
  *bitlocker = is_bitlocker(disk, partition);
  cJSON_AddBoolToObject(p, "bitlocker", *bitlocker);
  return p;
}

/* ---- drives -------------------------------------------------------------------------- */

static void add_drive_fields(cJSON *obj, disk_t *disk, const device_extra_t *extra)
{
  add_text(obj, "path", disk->device);
  add_text(obj, "description", disk->description(disk));
  add_text(obj, "model", disk->model != NULL ? disk->model : (extra->model[0] ? extra->model : NULL));
  add_text(obj, "serial", disk->serial_no);
  add_text(obj, "firmware", disk->fw_rev != NULL ? disk->fw_rev : (extra->firmware[0] ? extra->firmware : NULL));
  cJSON_AddNumberToObject(obj, "size", (double)disk->disk_size);
  cJSON_AddNumberToObject(obj, "sector_size", disk->sector_size);
  cJSON_AddStringToObject(obj, "bus", extra->bus);
  add_tristate(obj, "removable", extra->removable);
  add_tristate(obj, "rotational", extra->rotational);
  add_tristate(obj, "trim", extra->trim);
  add_tristate(obj, "read_only", extra->read_only);
  cJSON_AddBoolToObject(obj, "system", extra->system);
  cJSON_AddBoolToObject(obj, "image", strcmp(extra->bus, "image") == 0);
}

static void add_table(cJSON *obj, disk_t *disk)
{
  cJSON *table = cJSON_AddObjectToObject(obj, "table");
  cJSON_AddStringToObject(table, "type", table_id(disk->arch));
  add_text(table, "name", disk->arch != NULL ? disk->arch->part_name : NULL);
  cJSON_AddBoolToObject(table, "detected", disk->arch_autodetected != NULL);
}

cJSON *sources_list(void)
{
  cJSON *result = cJSON_CreateObject();
  cJSON *drives = cJSON_AddArrayToObject(result, "drives");
  cJSON *volumes = cJSON_AddArrayToObject(result, "volumes");
  list_disk_t *list_disk = hd_parse(NULL, 0, read_only_mode | TESTDISK_O_ALL);
  const list_disk_t *element;
  hd_update_all_geometry(list_disk, 0);
  for(element = list_disk; element != NULL; element = element->next)
  {
    disk_t *disk = element->disk;
    device_extra_t extra;
    cJSON *obj = cJSON_CreateObject();
    platform_device_extra(disk->device, &extra);
    autodetect_arch(disk, NULL);
    add_drive_fields(obj, disk, &extra);
    add_table(obj, disk);
    cJSON_AddItemToArray(extra.volume ? volumes : drives, obj);
  }
  delete_list_disk(list_disk);
  return result;
}

/* ---- one source ---------------------------------------------------------------------- */

static void add_warning(cJSON *warnings, const char *code, const char *title, const char *text)
{
  cJSON *w = cJSON_CreateObject();
  cJSON_AddStringToObject(w, "code", code);
  cJSON_AddStringToObject(w, "title", title);
  cJSON_AddStringToObject(w, "text", text);
  cJSON_AddItemToArray(warnings, w);
}

static void add_warnings(cJSON *warnings, disk_t *disk, const device_extra_t *extra, int bitlocker,
    int hidden)
{
  if(extra->system)
    add_warning(warnings, "system_disk", "Your computer is running from this drive",
        "The operating system keeps writing to it, which can overwrite what you want back. "
        "Image it first, or start Salvor from a USB stick or a live USB.");
  if(disk->geom.sectors_per_head > 0 && disk->geom.heads_per_cylinder > 0 &&
      disk->geom.cylinders == (((1 << 28) - 1) / disk->geom.heads_per_cylinder / disk->geom.sectors_per_head))
    add_warning(warnings, "lba28_limit", "The drive reports exactly 137 GB",
        "That is the 28-bit LBA limit. If the drive is bigger, the computer or adapter is cutting "
        "it short: connect it another way before recovering.");
  if(hidden != 0)
    add_warning(warnings, "hidden_sectors", "Part of the drive is hidden (HPA/DCO)",
        "The drive reports less space than it has. Files in the hidden area can't be reached "
        "until the drive's Host Protected Area or Device Configuration Overlay is removed.");
  if(bitlocker)
    add_warning(warnings, "bitlocker", "A partition is encrypted with BitLocker",
        "Its contents can only be read once it's unlocked. Unlock it in Windows, then open the "
        "unlocked drive letter in Salvor.");
  if(extra->read_only == 1)
    add_warning(warnings, "read_only", "The drive is write-protected",
        "Salvor can read and recover from it, but can't repair it. On an SD card, check the lock "
        "switch on its side.");
  if(extra->trim == 1 && extra->rotational == 0)
    add_warning(warnings, "trim", "This SSD erases deleted data (TRIM)",
        "Files deleted from it are usually erased within minutes, so a deep scan may find little. "
        "Lost partitions and files that still exist aren't affected.");
}

static void add_report(cJSON *obj, disk_t *disk, const device_extra_t *extra, const list_part_t *list_part,
    int hidden)
{
  strbuf_t sb = { NULL, 0, 0 };
  const list_part_t *element;
  const int old_unit = disk->unit;
  disk->unit = UNIT_SECTOR;
  sb_printf(&sb, "%s\n", disk->description(disk));
  sb_printf(&sb, "Sector size: %u bytes\n", disk->sector_size);
  if(disk->model != NULL || extra->model[0] != '\0')
    sb_printf(&sb, "Model: %s\n", disk->model != NULL ? disk->model : extra->model);
  if(disk->serial_no != NULL)
    sb_printf(&sb, "Serial number: %s\n", disk->serial_no);
  if(disk->fw_rev != NULL || extra->firmware[0] != '\0')
    sb_printf(&sb, "Firmware: %s\n", disk->fw_rev != NULL ? disk->fw_rev : extra->firmware);
  sb_printf(&sb, "Connection: %s%s\n", extra->bus, extra->removable == 1 ? ", removable" : "");
  sb_printf(&sb, "Geometry: %llu cylinders, %u heads, %u sectors per track\n",
      (unsigned long long)disk->geom.cylinders, disk->geom.heads_per_cylinder, disk->geom.sectors_per_head);
  if(hidden != 0)
    sb_printf(&sb, "Hidden sectors: size %llu, user max %llu, native max %llu, DCO %llu\n",
        (unsigned long long)(disk->disk_size / disk->sector_size), (unsigned long long)disk->user_max,
        (unsigned long long)disk->native_max, (unsigned long long)disk->dco);
  sb_printf(&sb, "Partition table type (%s): %s\n",
      disk->arch_autodetected != NULL ? "auto" : "guessed",
      disk->arch != NULL ? disk->arch->part_name : "unknown");
  sb_printf(&sb, "\n     Partition               Start        End    Size in sectors\n");
  for(element = list_part; element != NULL; element = element->next)
    sb_printf(&sb, "%s\n", aff_part_aux(AFF_PART_ORDER | AFF_PART_STATUS, disk, element->part));
  if(list_part == NULL)
    sb_printf(&sb, "No partitions found in the table.\n");
  disk->unit = old_unit;
  add_text(obj, "report", sb.text != NULL ? sb.text : "");
  free(sb.text);
}

cJSON *sources_open(const char *path, const char **error)
{
  disk_t *disk = file_test_availability(path, 0, read_only_mode);
  cJSON *result;
  cJSON *source;
  cJSON *partitions;
  cJSON *warnings;
  device_extra_t extra;
  list_part_t *list_part;
  const list_part_t *element;
  int bitlocker = 0;
  int hidden;
  if(disk == NULL)
  {
    *error = "Salvor couldn't open it. Check that it's still connected and that Salvor has admin access.";
    return NULL;
  }
  hd_update_geometry(disk, 0);
  autodetect_arch(disk, NULL);
  platform_device_extra(disk->device, &extra);
  hidden = is_hpa_or_dco(disk);
  result = cJSON_CreateObject();
  source = cJSON_AddObjectToObject(result, "source");
  add_drive_fields(source, disk, &extra);
  cJSON_AddBoolToObject(source, "volume", extra.volume);
  {
    cJSON *geometry = cJSON_AddObjectToObject(result, "geometry");
    cJSON_AddNumberToObject(geometry, "cylinders", (double)disk->geom.cylinders);
    cJSON_AddNumberToObject(geometry, "heads", disk->geom.heads_per_cylinder);
    cJSON_AddNumberToObject(geometry, "sectors", disk->geom.sectors_per_head);
  }
  {
    cJSON *hpa = cJSON_AddObjectToObject(result, "hidden_sectors");
    cJSON_AddBoolToObject(hpa, "hpa", (hidden & 1) != 0);
    cJSON_AddBoolToObject(hpa, "dco", (hidden & 2) != 0);
    cJSON_AddNumberToObject(hpa, "user_max", (double)disk->user_max);
    cJSON_AddNumberToObject(hpa, "native_max", (double)disk->native_max);
    cJSON_AddNumberToObject(hpa, "dco_max", (double)disk->dco);
  }
  add_table(result, disk);
  list_part = disk->arch->read_part(disk, 0, 0);
  partitions = cJSON_AddArrayToObject(result, "partitions");
  for(element = list_part; element != NULL; element = element->next)
  {
    int encrypted = 0;
    cJSON_AddItemToArray(partitions, partition_object(disk, element->part, &encrypted));
    bitlocker |= encrypted;
  }
  warnings = cJSON_AddArrayToObject(result, "warnings");
  add_warnings(warnings, disk, &extra, bitlocker, hidden);
  add_report(result, disk, &extra, list_part, hidden);
  part_free_list(list_part);
  disk->clean(disk);
  return result;
}
