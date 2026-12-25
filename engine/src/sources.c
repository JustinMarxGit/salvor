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
#include "hdcache.h"
#include "geometry.h"
#include "fnctdsk.h"
#include "partauto.h"
#include "autoset.h"
#include "hidden.h"
#include "intrf.h"
#include "log.h"
#include "cJSON.h"
#include "platform.h"
#include "protocol.h"
#include "sources.h"
#include "imageformat.h"

extern const arch_fnct_t arch_none;
extern const arch_fnct_t arch_i386;
extern const arch_fnct_t arch_gpt;
extern const arch_fnct_t arch_humax;
extern const arch_fnct_t arch_mac;
extern const arch_fnct_t arch_sun;
extern const arch_fnct_t arch_xbox;

static const int read_only_mode = TESTDISK_O_RDONLY | TESTDISK_O_READAHEAD_8K;

/* ---- text ---------------------------------------------------------------------------- */

static void add_text(cJSON *obj, const char *key, const char *s)
{
  cJSON_AddItemToObject(obj, key, proto_text(s));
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

/* TestDisk's partition table types, in its own menu's order (chgarchn.c). */
static const struct { const char *id; const arch_fnct_t *arch; } tables[] = {
  { "intel", &arch_i386 }, { "gpt", &arch_gpt }, { "humax", &arch_humax }, { "mac", &arch_mac },
  { "none", &arch_none }, { "sun", &arch_sun }, { "xbox", &arch_xbox }, { NULL, NULL }
};

const char *sources_table_id(const arch_fnct_t *arch)
{
  unsigned int i;
  for(i = 0; tables[i].id != NULL; i++)
    if(arch == tables[i].arch)
      return tables[i].id;
  return "unknown";
}

const arch_fnct_t *sources_table_arch(const char *id)
{
  unsigned int i;
  for(i = 0; id != NULL && tables[i].id != NULL; i++)
    if(strcmp(id, tables[i].id) == 0)
      return tables[i].arch;
  return NULL;
}

int sources_table_param(const cJSON *params, const char **table, const char **error)
{
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(params, "table");
  *table = NULL;
  if(item == NULL || cJSON_IsNull(item))
    return 0;
  if(!cJSON_IsString(item) || sources_table_arch(item->valuestring) == NULL)
  {
    *error = "table must be intel, gpt, humax, mac, none, sun or xbox.";
    return -1;
  }
  *table = item->valuestring;
  return 0;
}

static void use_table(disk_t *disk, const char *table, const int safe)
{
  const arch_fnct_t *arch = sources_table_arch(table);
  if(arch == NULL)
    return;
  disk->arch = arch;
  autoset_unit(disk);
  if(!safe)
    hd_update_geometry(disk, 0);
  log_info("Partition table type (chosen): %s\n", arch->part_name);
}

void sources_use_table(disk_t *disk, const char *table)
{
  use_table(disk, table, 0);
}

/* ---- opening a drive with the app's choices for it ------------------------------------ */

typedef struct
{
  int safe;
  int direct;
  unsigned int cylinders, heads, sectors, sector_size;
} disk_options_t;

/* A whole number in 1..most, or 0 when left out; -1 when it's there but isn't one. */
static long long optional_count(const cJSON *obj, const char *name, const long long most)
{
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, name);
  if(item == NULL || cJSON_IsNull(item))
    return 0;
  if(!cJSON_IsNumber(item) || item->valuedouble < 1 || item->valuedouble > (double)most ||
      item->valuedouble != (double)(long long)item->valuedouble)
    return -1;
  return (long long)item->valuedouble;
}

static int optional_flag(const cJSON *obj, const char *name, int *flag)
{
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, name);
  *flag = 0;
  if(item == NULL || cJSON_IsNull(item))
    return 0;
  if(!cJSON_IsBool(item))
    return -1;
  *flag = cJSON_IsTrue(item);
  return 0;
}

static int disk_options(const cJSON *params, disk_options_t *o, const char **error)
{
  const cJSON *disk = cJSON_GetObjectItemCaseSensitive(params, "disk");
  const cJSON *geometry;
  long long n;
  memset(o, 0, sizeof(*o));
  if(disk == NULL || cJSON_IsNull(disk))
    return 0;
  if(!cJSON_IsObject(disk) || optional_flag(disk, "safe", &o->safe) < 0 ||
      optional_flag(disk, "direct", &o->direct) < 0)
  {
    *error = "disk must be an object; its safe and direct are true or false.";
    return -1;
  }
  geometry = cJSON_GetObjectItemCaseSensitive(disk, "geometry");
  if(geometry != NULL && !cJSON_IsNull(geometry))
  {
    if(!cJSON_IsObject(geometry))
    {
      *error = "disk.geometry must be an object with cylinders, heads and sectors.";
      return -1;
    }
    /* TestDisk's own limits (geometry.c): heads 1-255; cylinders and sectors above 0
       (Sun partitions can have more than 63 sectors). */
    if((n = optional_count(geometry, "cylinders", 0x7fffffff)) < 0)
    {
      *error = "disk.geometry.cylinders must be a whole number above 0.";
      return -1;
    }
    o->cylinders = (unsigned int)n;
    if((n = optional_count(geometry, "heads", 255)) < 0)
    {
      *error = "disk.geometry.heads must be a whole number from 1 to 255.";
      return -1;
    }
    o->heads = (unsigned int)n;
    if((n = optional_count(geometry, "sectors", 0x7fffffff)) < 0)
    {
      *error = "disk.geometry.sectors must be a whole number above 0.";
      return -1;
    }
    o->sectors = (unsigned int)n;
  }
  if((n = optional_count(disk, "sector_size", 8192)) < 0 ||
      (n != 0 && n != 256 && n != 512 && n != 1024 && n != 1536 && n != 2048 && n != 4096 && n != 8192))
  {
    *error = "disk.sector_size must be 256, 512, 1024, 1536, 2048, 4096 or 8192.";
    return -1;
  }
  o->sector_size = (unsigned int)n;
  return 0;
}

int sources_disk_param(const cJSON *params, const char **error)
{
  disk_options_t o;
  return disk_options(params, &o, error);
}

/* A geometry chosen for the drive, through TestDisk's own command (change_geometry_cli),
   so its rules hold: the sector size first, cylinders last so a number given wins over
   the one worked out from the size. */
static void use_geometry(disk_t *disk, const disk_options_t *o)
{
  char command[128];
  char *cursor = command;
  size_t used = 0;
  command[0] = '\0';
  if(o->sector_size > 0)
    used += (size_t)snprintf(command + used, sizeof(command) - used, "N,%u,", o->sector_size);
  if(o->heads > 0)
    used += (size_t)snprintf(command + used, sizeof(command) - used, "H,%u,", o->heads);
  if(o->sectors > 0)
    used += (size_t)snprintf(command + used, sizeof(command) - used, "S,%u,", o->sectors);
  if(o->cylinders > 0)
    used += (size_t)snprintf(command + used, sizeof(command) - used, "C,%u,", o->cylinders);
  if(used == 0)
    return;
  change_geometry_cli(disk, &cursor);
}

disk_t *sources_open_disk(const cJSON *params, int mode, const arch_fnct_t *fallback, const char **code,
    char *error, size_t size)
{
  const cJSON *path = cJSON_GetObjectItemCaseSensitive(params, "path");
  const char *table = NULL;
  const char *problem = NULL;
  disk_options_t o;
  disk_t *disk;
  *code = "bad_params";
  if(!cJSON_IsString(path) || path->valuestring[0] == '\0')
  {
    snprintf(error, size, "path is required.");
    return NULL;
  }
  if(sources_table_param(params, &table, &problem) < 0 || disk_options(params, &o, &problem) < 0)
  {
    snprintf(error, size, "%s", problem);
    return NULL;
  }
  if(o.direct)
    mode |= TESTDISK_O_DIRECT;
  *code = "open_failed";
  disk = file_test_availability(path->valuestring, 0, mode);
  if(disk == NULL && o.direct)
  {
    snprintf(error, size, "Salvor couldn't open the drive or image reading past the system's cache "
        "(disk.direct): the drive or the filesystem it's on may not allow it.");
    return NULL;
  }
  if(disk == NULL)
  {
    snprintf(error, size, "Salvor couldn't open the drive or image. Check that it's still connected and "
        "that Salvor has admin access.");
    return NULL;
  }
  /* /safe: no geometry guessed from the partition table (hd_update_geometry ends in
     autoset_geometry, which reads it from the MBR); what the system reports still counts. */
  if(!o.safe)
    hd_update_geometry(disk, 0);
  disk = new_diskcache(disk, mode);
  autodetect_arch(disk, fallback);
  use_table(disk, table, o.safe);
  use_geometry(disk, &o);
  autoset_unit(disk);
  if(o.safe || o.direct || o.sector_size > 0 || o.heads > 0 || o.sectors > 0 || o.cylinders > 0)
    log_info("Disk options: safe=%d direct=%d sector_size=%u geometry C=%u H=%u S=%u\n",
        o.safe, o.direct, disk->sector_size, (unsigned int)disk->geom.cylinders, disk->geom.heads_per_cylinder,
        disk->geom.sectors_per_head);
  return disk;
}

const char *sources_status_id(status_type_t status)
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

int sources_status_from_id(const char *id, status_type_t *status)
{
  static const status_type_t all[] = { STATUS_DELETED, STATUS_PRIM, STATUS_PRIM_BOOT, STATUS_LOG, STATUS_EXT,
    STATUS_EXT_IN_EXT };
  unsigned int i;
  for(i = 0; id != NULL && i < sizeof(all) / sizeof(all[0]); i++)
    if(strcmp(id, sources_status_id(all[i])) == 0)
    {
      *status = all[i];
      return 0;
    }
  return -1;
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

cJSON *sources_partition(disk_t *disk, const partition_t *partition, int *bitlocker)
{
  cJSON *p = cJSON_CreateObject();
  const char *fs_name = arch_none.get_partition_typename(partition);
  const char *type_name = partition->arch != NULL && partition->arch->get_partition_typename != NULL ?
    partition->arch->get_partition_typename(partition) : NULL;
  const uint64_t sector = disk->sector_size;
  char key[64];
  fs_key(fs_name, key, sizeof(key));
  /* 0 for a partition with no number in the table: the whole drive, when it has none. */
  cJSON_AddNumberToObject(p, "index", partition->order == NO_ORDER ? 0 : partition->order);
  cJSON_AddStringToObject(p, "status", sources_status_id(partition->status));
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

/* The type in use; whether TestDisk found a table, and which; whether the person chose
   the type in use. */
static void add_table(cJSON *obj, disk_t *disk, int chosen)
{
  cJSON *table = cJSON_AddObjectToObject(obj, "table");
  cJSON_AddStringToObject(table, "type", sources_table_id(disk->arch));
  add_text(table, "name", disk->arch != NULL ? disk->arch->part_name : NULL);
  cJSON_AddBoolToObject(table, "detected", disk->arch_autodetected != NULL);
  if(disk->arch_autodetected != NULL)
    cJSON_AddStringToObject(table, "detected_type", sources_table_id(disk->arch_autodetected));
  else
    cJSON_AddNullToObject(table, "detected_type");
  cJSON_AddBoolToObject(table, "chosen", chosen);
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
    add_table(obj, disk, 0);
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
    int hidden, int ewf)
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
  if(ewf)
    add_warning(warnings, "ewf", "Salvor only reads this EnCase image (E01)",
        "An EnCase (E01) file is a sealed copy of a drive, made by forensic tools: Salvor reads "
        "it but never changes it. You can still look for lost partitions, copy files "
        "out and run a deep scan. To repair what's in it, copy it to a plain image file (.img) "
        "with Create image, then open that copy.");
  else if(extra->read_only == 1)
    add_warning(warnings, "read_only", "The drive is write-protected",
        "Salvor can read and recover from it, but can't repair it. On an SD card, check the lock "
        "switch on its side.");
  if(extra->trim == 1 && extra->rotational == 0)
    add_warning(warnings, "trim", "This SSD erases deleted data (TRIM)",
        "Files deleted from it are usually erased within minutes, so a deep scan may find little. "
        "Lost partitions and files that still exist aren't affected.");
}

static void add_report(cJSON *obj, disk_t *disk, const device_extra_t *extra, const list_part_t *list_part,
    int hidden, int chosen)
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
  if(chosen)
    sb_printf(&sb, "Partition table type (chosen): %s, detected: %s\n",
        disk->arch != NULL ? disk->arch->part_name : "unknown",
        disk->arch_autodetected != NULL ? disk->arch_autodetected->part_name : "none found");
  else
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

cJSON *sources_open(const cJSON *params, const char **code, char *error, size_t size)
{
  disk_t *disk = sources_open_disk(params, read_only_mode, NULL, code, error, size);
  const int chosen = cJSON_IsString(cJSON_GetObjectItemCaseSensitive(params, "table"));
  cJSON *result;
  cJSON *source;
  cJSON *partitions;
  cJSON *warnings;
  device_extra_t extra;
  list_part_t *list_part;
  const list_part_t *element;
  int bitlocker = 0;
  int hidden;
  int ewf;
  if(disk == NULL)
    return NULL;
  platform_device_extra(disk->device, &extra);
  ewf = image_is_ewf(disk->device);
  if(ewf)
    extra.read_only = 1;
  hidden = is_hpa_or_dco(disk);
  result = cJSON_CreateObject();
  source = cJSON_AddObjectToObject(result, "source");
  add_drive_fields(source, disk, &extra);
  cJSON_AddBoolToObject(source, "volume", extra.volume);
  cJSON_AddBoolToObject(source, "ewf", ewf);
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
  add_table(result, disk, chosen);
  list_part = disk->arch->read_part(disk, 0, 0);
  partitions = cJSON_AddArrayToObject(result, "partitions");
  for(element = list_part; element != NULL; element = element->next)
  {
    int encrypted = 0;
    cJSON_AddItemToArray(partitions, sources_partition(disk, element->part, &encrypted));
    bitlocker |= encrypted;
  }
  warnings = cJSON_AddArrayToObject(result, "warnings");
  add_warnings(warnings, disk, &extra, bitlocker, hidden, ewf);
  add_report(result, disk, &extra, list_part, hidden, chosen);
  part_free_list(list_part);
  disk->clean(disk);
  return result;
}
