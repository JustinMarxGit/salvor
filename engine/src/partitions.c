/*
 * salvor-engine — Partitions (partitions.h). TestDisk's own code does the work: the
 * table's read_part and test_structure, search_part (exported by Salvor's fork, with
 * Stop, skip and jump through ui_hooks), init_structure, set_next_status, and the
 * table writers, which write to a staging disk here and never to the drive.
 *
 * A partition goes to the app with "td", every field of TestDisk's partition_t that
 * the writers or the file browsers read, and comes back with it, so a status the person
 * changed is the only difference from what TestDisk found.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifdef HAVE_CONFIG_H
#include <config.h>
#endif
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "types.h"
#include "common.h"
#include "partgpt.h"
#include "guid_cmp.h"
#include "parti386.h"
#include "hdaccess.h"
#include "hdcache.h"
#include "fnctdsk.h"
#include "partauto.h"
#include "autoset.h"
#include "godmode.h"
#include "analyse.h"
#include "intrf.h"
#include "log.h"
#include "cJSON.h"
#include "protocol.h"
#include "hooks.h"
#include "reread.h"
#include "child.h"
#include "changes.h"
#include "staging.h"
#include "sources.h"
#include "platform.h"
#include "partitions.h"

extern const arch_fnct_t arch_gpt;
extern const arch_fnct_t arch_humax;
extern const arch_fnct_t arch_i386;
extern const arch_fnct_t arch_none;
extern const arch_fnct_t arch_mac;
extern const arch_fnct_t arch_sun;
extern const arch_fnct_t arch_xbox;

/* TestDisk's screen buffer (intrf.c): what its interface shows under "Current
   partition structure", the table's own check. */
extern char intr_buffer_screen[MAX_LINES][BUFFER_LINE_LENGTH + 1];
extern int intr_nbr_line;
/* GPT's partition types and their names (partgpt.c), the list TestDisk offers. */
extern const struct systypes_gtp gpt_sys_types[];

#define READ_MODE (TESTDISK_O_RDONLY | TESTDISK_O_READAHEAD_8K)
#define MAX_PARTITIONS 1024

static proto_t worker;
static line_reader_t *control = NULL;

static const char *text_param(const cJSON *params, const char *name)
{
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(params, name);
  return cJSON_IsString(item) && item->valuestring[0] != '\0' ? item->valuestring : NULL;
}

static void reply(cJSON *result, const char *code, const char *message)
{
  cJSON *msg = cJSON_CreateObject();
  cJSON_AddStringToObject(msg, "event", "reply");
  if(result != NULL)
    cJSON_AddItemToObject(msg, "result", result);
  else
  {
    cJSON *error = cJSON_AddObjectToObject(msg, "error");
    cJSON_AddStringToObject(error, "code", code);
    cJSON_AddItemToObject(error, "message", proto_text(message));
  }
  hooks_flush();
  proto_send(&worker, msg);
}

/* ---- params ------------------------------------------------------------------------- */

static int common_check(const cJSON *params, const char **error)
{
  const char *table = NULL;
  const cJSON *changes = cJSON_GetObjectItemCaseSensitive(params, "changes");
  if(text_param(params, "path") == NULL)
  {
    *error = "The drive's path is missing.";
    return -1;
  }
  if(sources_table_param(params, &table, error) < 0 || sources_disk_param(params, error) < 0)
    return -1;
  if(changes != NULL && !cJSON_IsArray(changes))
  {
    *error = "changes must be a list.";
    return -1;
  }
  return 0;
}

static int list_check(const cJSON *list, const int needed, const char **error)
{
  if(list == NULL && !needed)
    return 0;
  if(!cJSON_IsArray(list) || cJSON_GetArraySize(list) > MAX_PARTITIONS)
  {
    *error = "partitions must be a list, as a search or check gave it.";
    return -1;
  }
  return 0;
}

int partitions_search_check(const cJSON *params, const char **error)
{
  const cJSON *depth = cJSON_GetObjectItemCaseSensitive(params, "depth");
  const cJSON *align = cJSON_GetObjectItemCaseSensitive(params, "align");
  const cJSON *dump = cJSON_GetObjectItemCaseSensitive(params, "dump");
  if(common_check(params, error) < 0)
    return -1;
  if(dump != NULL && !cJSON_IsBool(dump))
  {
    *error = "dump must be true or false.";
    return -1;
  }
  if(depth != NULL && (!cJSON_IsNumber(depth) || depth->valueint < 0 || depth->valueint > 2))
  {
    *error = "depth must be 0 (Quick Search), 1 or 2 (Deeper Search).";
    return -1;
  }
  if(align != NULL && !cJSON_IsBool(align))
  {
    *error = "align must be true or false.";
    return -1;
  }
  return 0;
}

int partitions_check_check(const cJSON *params, const char **error)
{
  const cJSON *headers = cJSON_GetObjectItemCaseSensitive(params, "headers");
  if(common_check(params, error) < 0)
    return -1;
  if(headers != NULL && !cJSON_IsNull(headers) &&
      (!cJSON_IsString(headers) || headers->valuestring[0] == '\0' ||
       cJSON_GetObjectItemCaseSensitive(params, "partitions") != NULL))
  {
    *error = "headers is the folder for header.log, with the table on the drive (no partitions).";
    return -1;
  }
  return list_check(cJSON_GetObjectItemCaseSensitive(params, "partitions"), 0, error);
}

int partitions_stage_check(const cJSON *params, const char **error)
{
  const cJSON *max_ext = cJSON_GetObjectItemCaseSensitive(params, "max_extended");
  if(common_check(params, error) < 0)
    return -1;
  if(max_ext != NULL && !cJSON_IsBool(max_ext))
  {
    *error = "max_extended must be true or false.";
    return -1;
  }
  return list_check(cJSON_GetObjectItemCaseSensitive(params, "partitions"), 1, error);
}

/* ---- a partition and back ------------------------------------------------------------ */

static void add_bytes(cJSON *o, const char *key, const void *data, const size_t size)
{
  char *text = base64_encode(data, size);
  cJSON_AddStringToObject(o, key, text != NULL ? text : "");
  free(text);
}

static cJSON *td_object(const partition_t *p)
{
  cJSON *td = cJSON_CreateObject();
  cJSON_AddNumberToObject(td, "offset", (double)p->part_offset);
  cJSON_AddNumberToObject(td, "size", (double)p->part_size);
  cJSON_AddNumberToObject(td, "sborg_offset", (double)p->sborg_offset);
  cJSON_AddNumberToObject(td, "sb_offset", (double)p->sb_offset);
  cJSON_AddNumberToObject(td, "sb_size", p->sb_size);
  cJSON_AddNumberToObject(td, "blocksize", p->blocksize);
  add_bytes(td, "uuid", &p->part_uuid, sizeof(p->part_uuid));
  add_bytes(td, "type_gpt", &p->part_type_gpt, sizeof(p->part_type_gpt));
  cJSON_AddNumberToObject(td, "type_humax", p->part_type_humax);
  cJSON_AddNumberToObject(td, "type_i386", p->part_type_i386);
  cJSON_AddNumberToObject(td, "type_mac", p->part_type_mac);
  cJSON_AddNumberToObject(td, "type_sun", p->part_type_sun);
  cJSON_AddNumberToObject(td, "type_xbox", p->part_type_xbox);
  cJSON_AddNumberToObject(td, "upart_type", p->upart_type);
  cJSON_AddNumberToObject(td, "order", p->order);
  cJSON_AddNumberToObject(td, "errcode", p->errcode);
  if(p->arch != NULL)
    cJSON_AddStringToObject(td, "arch", sources_table_id(p->arch));
  else
    cJSON_AddNullToObject(td, "arch");
  /* Raw bytes: a GPT name is written back from partname, and a label may be in any
     encoding. */
  add_bytes(td, "fsname", p->fsname, strnlen(p->fsname, sizeof(p->fsname)));
  add_bytes(td, "partname", p->partname, strnlen(p->partname, sizeof(p->partname)));
  add_bytes(td, "info", p->info, strnlen(p->info, sizeof(p->info)));
  return td;
}

/* ---- types --------------------------------------------------------------------------- */

/* A GPT type GUID as text. TestDisk keeps it in the table's byte order. */
static void guid_text(const efi_guid_t *g, char *out, const size_t size)
{
  snprintf(out, size, "%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X",
      (unsigned int)le32(g->time_low), (unsigned int)le16(g->time_mid),
      (unsigned int)le16(g->time_hi_and_version), g->clock_seq_hi_and_reserved, g->clock_seq_low,
      g->node[0], g->node[1], g->node[2], g->node[3], g->node[4], g->node[5]);
}

/* 0, or -1 when text isn't 8-4-4-4-12 hex digits. */
static int guid_parse(const char *text, efi_guid_t *g)
{
  unsigned int v[11];
  unsigned int i;
  if(strlen(text) != 36)
    return -1;
  for(i = 0; i < 36; i++)
    if(i == 8 || i == 13 || i == 18 || i == 23 ? text[i] != '-' : !isxdigit((unsigned char)text[i]))
      return -1;
  if(sscanf(text, "%8x-%4x-%4x-%2x%2x-%2x%2x%2x%2x%2x%2x", &v[0], &v[1], &v[2], &v[3], &v[4],
        &v[5], &v[6], &v[7], &v[8], &v[9], &v[10]) != 11)
    return -1;
  g->time_low = le32(v[0]);
  g->time_mid = le16((uint16_t)v[1]);
  g->time_hi_and_version = le16((uint16_t)v[2]);
  g->clock_seq_hi_and_reserved = (uint8_t)v[3];
  g->clock_seq_low = (uint8_t)v[4];
  for(i = 0; i < 6; i++)
    g->node[i] = (uint8_t)v[5 + i];
  return 0;
}

/* The filesystem TestDisk takes partitions of this code for, by name; NULL for a code
   it has no name for (its type list leaves those out). */
static const char *fs_type_name(const unsigned int code)
{
  partition_t p;
  memset(&p, 0, sizeof(p));
  p.arch = &arch_none;
  p.upart_type = (upart_type_t)code;
  return arch_none.get_partition_typename(&p);
}

cJSON *partitions_types(const cJSON *params, const char **error)
{
  const cJSON *table_param = cJSON_GetObjectItemCaseSensitive(params, "table");
  const arch_fnct_t *arch = cJSON_IsString(table_param) ? sources_table_arch(table_param->valuestring) : NULL;
  cJSON *result;
  cJSON *codes;
  cJSON *filesystems;
  unsigned int i;
  int any = 0;
  if(arch == NULL)
  {
    *error = "table must be one of TestDisk's table types (intel, gpt, humax, mac, none, sun, xbox).";
    return NULL;
  }
  result = cJSON_CreateObject();
  codes = cJSON_AddArrayToObject(result, "codes");
  if(arch == &arch_gpt)
  {
    for(i = 0; gpt_sys_types[i].name != NULL; i++)
    {
      cJSON *code = cJSON_CreateObject();
      char text[40];
      guid_text(&gpt_sys_types[i].part_type, text, sizeof(text));
      cJSON_AddStringToObject(code, "code", text);
      cJSON_AddStringToObject(code, "name", gpt_sys_types[i].name);
      cJSON_AddItemToArray(codes, code);
    }
    any = 1;
  }
  else if(arch->set_part_type != NULL)
  {
    /* As TestDisk's list: every code its table takes that it has a name for. */
    partition_t *p = partition_new(arch);
    for(i = 0; i <= 0xFF; i++)
    {
      const char *name;
      if(arch->set_part_type(p, i) == 0 && (name = arch->get_partition_typename(p)) != NULL)
      {
        cJSON *code = cJSON_CreateObject();
        cJSON_AddNumberToObject(code, "code", i);
        cJSON_AddStringToObject(code, "name", name);
        cJSON_AddItemToArray(codes, code);
      }
    }
    free(p);
    /* TestDisk lets a code be typed in for Intel tables, named or not. */
    any = (arch == &arch_i386);
  }
  cJSON_AddBoolToObject(result, "any_code", any);
  filesystems = cJSON_AddArrayToObject(result, "filesystems");
  for(i = 0; i <= 0xFF; i++)
  {
    const char *name = fs_type_name(i);
    if(name != NULL)
    {
      cJSON *fs = cJSON_CreateObject();
      cJSON_AddNumberToObject(fs, "code", i);
      cJSON_AddStringToObject(fs, "name", name);
      cJSON_AddItemToArray(filesystems, fs);
    }
  }
  return result;
}

/* TestDisk's T for one partition: type, the table's own code (a number, or a GPT type
   GUID), and fs, the filesystem TestDisk takes it for. Either may be NULL. 0, or -1
   with a message. */
static int set_types(partition_t *p, const cJSON *type, const cJSON *fs, char *error, size_t size)
{
  if(type != NULL)
  {
    if(p->arch == &arch_gpt)
    {
      efi_guid_t guid;
      if(!cJSON_IsString(type) || guid_parse(type->valuestring, &guid) < 0 ||
          guid_cmp(guid, GPT_ENT_TYPE_UNUSED) == 0)
      {
        snprintf(error, size, "A GPT partition's type is a type GUID (8-4-4-4-12 hex digits), not all zeros.");
        return -1;
      }
      p->part_type_gpt = guid;
    }
    else if(p->arch == NULL || p->arch->set_part_type == NULL)
    {
      snprintf(error, size, "Partitions in this kind of table have no type to choose.");
      return -1;
    }
    else if(!cJSON_IsNumber(type) || type->valuedouble < 0 || type->valuedouble > 255 ||
        type->valuedouble != (double)type->valueint || p->arch->set_part_type(p, (unsigned int)type->valueint) != 0)
    {
      snprintf(error, size, "TestDisk doesn't take that type here: 0 and the extended types are its own to set.");
      return -1;
    }
  }
  if(fs != NULL)
  {
    if(!cJSON_IsNumber(fs) || fs->valuedouble < 0 || fs->valuedouble > 255 ||
        fs->valuedouble != (double)fs->valueint || fs_type_name((unsigned int)fs->valueint) == NULL)
    {
      snprintf(error, size, "fs must be one of the filesystems partition_types lists.");
      return -1;
    }
    p->upart_type = (upart_type_t)fs->valueint;
  }
  return 0;
}

/* A GPT partition with no type GUID is an unused entry: TestDisk would leave it out of
   the table it writes. */
static int gpt_untyped(const disk_t *disk, const list_part_t *list_part)
{
  const list_part_t *element;
  if(disk->arch != &arch_gpt)
    return 0;
  for(element = list_part; element != NULL; element = element->next)
    if(element->part->status != STATUS_DELETED && guid_cmp(element->part->part_type_gpt, GPT_ENT_TYPE_UNUSED) == 0)
      return 1;
  return 0;
}

cJSON *partitions_entry(disk_t *disk, const partition_t *partition)
{
  int bitlocker = 0;
  cJSON *entry = sources_partition(disk, partition, &bitlocker);
  if(partition->arch == &arch_gpt)
  {
    char text[40];
    guid_text(&partition->part_type_gpt, text, sizeof(text));
    cJSON_AddStringToObject(entry, "type_code", text);
  }
  else if(partition->arch != NULL && partition->arch->get_part_type != NULL)
    cJSON_AddNumberToObject(entry, "type_code", partition->arch->get_part_type(partition));
  else
    cJSON_AddNullToObject(entry, "type_code");
  cJSON_AddNumberToObject(entry, "fs_code", partition->upart_type);
  /* Found through a backup boot sector: its own boot sector needs rebuilding once the
     table is written (TestDisk's use_backup). */
  cJSON_AddBoolToObject(entry, "backup_boot_sector", partition->sb_offset != 0);
  cJSON_AddItemToObject(entry, "td", td_object(partition));
  return entry;
}

static int read_number(const cJSON *td, const char *key, const double max, uint64_t *out)
{
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(td, key);
  if(!cJSON_IsNumber(item) || item->valuedouble < 0 || item->valuedouble > max ||
      item->valuedouble != (double)(uint64_t)item->valuedouble)
    return -1;
  *out = (uint64_t)item->valuedouble;
  return 0;
}

static int read_bytes(const cJSON *td, const char *key, void *dest, const size_t size, const int text)
{
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(td, key);
  unsigned char *data;
  size_t n = 0;
  if(!cJSON_IsString(item) || (data = base64_decode(item->valuestring, &n)) == NULL)
    return -1;
  if(text ? n >= size : n != size)
  {
    free(data);
    return -1;
  }
  memset(dest, 0, size);
  memcpy(dest, data, n);
  free(data);
  return 0;
}

int partitions_read_entry(const disk_t *disk, const cJSON *entry, partition_t *p, char *error, size_t size)
{
  const cJSON *td = cJSON_GetObjectItemCaseSensitive(entry, "td");
  const cJSON *status = cJSON_GetObjectItemCaseSensitive(entry, "status");
  const cJSON *arch = cJSON_GetObjectItemCaseSensitive(td, "arch");
  const double big = 9007199254740991.0;
  const uint64_t cylinder = (uint64_t)disk->geom.heads_per_cylinder * disk->geom.sectors_per_head * disk->sector_size;
  uint64_t v[14];
  status_type_t st;
  if(!cJSON_IsObject(td) ||
      read_number(td, "offset", big, &v[0]) < 0 || read_number(td, "size", big, &v[1]) < 0 ||
      read_number(td, "sborg_offset", big, &v[2]) < 0 || read_number(td, "sb_offset", big, &v[3]) < 0 ||
      read_number(td, "sb_size", 4294967295.0, &v[4]) < 0 || read_number(td, "blocksize", 4294967295.0, &v[5]) < 0 ||
      /* Type codes are a byte in every table TestDisk knows, and order is at most NO_ORDER:
         TestDisk's lines for a partition (aff_part_aux) have room for no more. */
      read_number(td, "type_humax", 255.0, &v[6]) < 0 || read_number(td, "type_i386", 255.0, &v[7]) < 0 ||
      read_number(td, "type_mac", 255.0, &v[8]) < 0 || read_number(td, "type_sun", 255.0, &v[9]) < 0 ||
      read_number(td, "type_xbox", 255.0, &v[10]) < 0 || read_number(td, "upart_type", 1000.0, &v[11]) < 0 ||
      read_number(td, "order", (double)NO_ORDER, &v[12]) < 0 || read_number(td, "errcode", 1000.0, &v[13]) < 0 ||
      read_bytes(td, "uuid", &p->part_uuid, sizeof(p->part_uuid), 0) < 0 ||
      read_bytes(td, "type_gpt", &p->part_type_gpt, sizeof(p->part_type_gpt), 0) < 0 ||
      read_bytes(td, "fsname", p->fsname, sizeof(p->fsname), 1) < 0 ||
      read_bytes(td, "partname", p->partname, sizeof(p->partname), 1) < 0 ||
      read_bytes(td, "info", p->info, sizeof(p->info), 1) < 0 ||
      !(cJSON_IsNull(arch) || cJSON_IsString(arch)))
  {
    snprintf(error, size, "A partition's details (td) are missing or not as a search or check gave them.");
    return -1;
  }
  if(!cJSON_IsString(status) || sources_status_from_id(status->valuestring, &st) < 0 ||
      st == STATUS_EXT || st == STATUS_EXT_IN_EXT)
  {
    snprintf(error, size, "A partition's status must be deleted, primary, bootable or logical: TestDisk "
        "makes the extended partitions itself when it writes the table.");
    return -1;
  }
  /* A deleted one isn't checked or written, so one the table on the drive lists past
     its end (a copy onto a smaller drive) can still be sent back as it came. */
  if(v[0] + v[1] < v[0] ||
      (st != STATUS_DELETED && (v[1] == 0 || v[0] + v[1] > disk->disk_real_size + cylinder)))
  {
    snprintf(error, size, "A partition lies outside the drive.");
    return -1;
  }
  p->part_offset = v[0];
  p->part_size = v[1];
  p->sborg_offset = v[2];
  p->sb_offset = v[3];
  p->sb_size = (unsigned int)v[4];
  p->blocksize = (unsigned int)v[5];
  p->part_type_humax = (unsigned int)v[6];
  p->part_type_i386 = (unsigned int)v[7];
  p->part_type_mac = (unsigned int)v[8];
  p->part_type_sun = (unsigned int)v[9];
  p->part_type_xbox = (unsigned int)v[10];
  p->upart_type = (upart_type_t)v[11];
  p->order = (unsigned int)v[12];
  p->errcode = (errcode_type_t)v[13];
  p->status = st;
  p->arch = cJSON_IsString(arch) ? sources_table_arch(arch->valuestring) : NULL;
  if(cJSON_IsString(arch) && p->arch == NULL && strcmp(arch->valuestring, "unknown") != 0)
  {
    snprintf(error, size, "A partition's table type isn't one TestDisk knows.");
    return -1;
  }
  return 0;
}

/* The app's list, as TestDisk's: in its order (by start, then size). NULL with a
   message on an error, or for an empty list (*error left empty). */
static list_part_t *list_from_json(disk_t *disk, const cJSON *list, char *error, size_t size)
{
  list_part_t *list_part = NULL;
  const cJSON *entry;
  error[0] = '\0';
  cJSON_ArrayForEach(entry, list)
  {
    const cJSON *set_type = cJSON_GetObjectItemCaseSensitive(entry, "set_type");
    const cJSON *set_fs = cJSON_GetObjectItemCaseSensitive(entry, "set_fs");
    int insert_error = 0;
    partition_t *p = partition_new(disk->arch);
    if(partitions_read_entry(disk, entry, p, error, size) < 0)
    {
      free(p);
      part_free_list(list_part);
      return NULL;
    }
    /* The list is for this table, as TestDisk's own partitions always are: its type
       names, and the type field written and changed, are this table's (a list read as
       Intel and written as GPT takes GPT types). */
    p->arch = disk->arch;
    if(set_types(p, set_type, set_fs, error, size) < 0)
    {
      free(p);
      part_free_list(list_part);
      return NULL;
    }
    /* TestDisk's T leaves the filesystem as it was. One it couldn't name (a GPT partition
       loaded from backup.log, which keeps no GPT type) is checked again under its new
       type, so what is there shows. */
    if(set_type != NULL && set_fs == NULL && p->upart_type == UP_UNK && disk->arch->check_part != NULL)
      disk->arch->check_part(disk, 0, p, 0);
    list_part = insert_new_partition(list_part, p, 1, &insert_error);
    if(insert_error)
      free(p);
  }
  return list_part;
}

/* The table on the drive as TestDisk reads it lists the extended partitions that hold
   logical ones; TestDisk's Write makes them again from the logical ones. A list to check
   or edit, like a search's, has only the partitions themselves. */
static list_part_t *without_extended(list_part_t *list_part)
{
  list_part_t *kept = NULL;
  list_part_t *element;
  for(element = list_part; element != NULL; element = element->next)
  {
    partition_t *p = element->part;
    int insert_error = 0;
    if(p->status == STATUS_EXT || p->status == STATUS_EXT_IN_EXT)
      free(p);
    else
    {
      kept = insert_new_partition(kept, p, 1, &insert_error);
      if(insert_error)
        free(p);
    }
  }
  part_free_list_only(list_part);
  return kept;
}

/* ---- the drive ----------------------------------------------------------------------- */

/* The drive with the app's pending changes staged on it (none: still staged, so
   anything TestDisk writes goes nowhere). NULL with *code and a message. */
disk_t *partitions_open_staged(const cJSON *params, const char **code, char *error, size_t size)
{
  const cJSON *list = cJSON_GetObjectItemCaseSensitive(params, "changes");
  disk_t *disk = sources_open_disk(params, READ_MODE, NULL, code, error, size);
  disk_t *staged;
  if(disk == NULL)
    return NULL;
  *code = "open_failed";
  staged = staging_new(disk);
  if(staged == NULL)
  {
    disk->clean(disk);
    snprintf(error, size, "Out of memory.");
    return NULL;
  }
  if(list != NULL && cJSON_GetArraySize(list) > 0)
  {
    changes_t changes;
    int changed = 0;
    if(changes_from_json(list, &changes, error, size) < 0)
    {
      *code = "bad_params";
      staged->clean(staged);
      return NULL;
    }
    if(staging_load(staged, &changes, &changed, error, size) < 0)
    {
      *code = changed ? "drive_changed" : "read_failed";
      changes_free(&changes);
      staged->clean(staged);
      return NULL;
    }
    changes_free(&changes);
  }
  return staged;
}

/* A partition the drive's table has, named by its first sector and size in bytes
   ({"start", "size"}, as list_dir takes it), as TestDisk reads the table. */
static int from_table(disk_t *disk, const cJSON *entry, partition_t *p, const char **code, char *error, size_t size)
{
  const cJSON *start = cJSON_GetObjectItemCaseSensitive(entry, "start");
  const cJSON *bytes = cJSON_GetObjectItemCaseSensitive(entry, "size");
  list_part_t *list;
  const list_part_t *element;
  int found = 0;
  if(!cJSON_IsNumber(start) || !cJSON_IsNumber(bytes) || start->valuedouble < 0 || bytes->valuedouble <= 0)
  {
    *code = "bad_params";
    snprintf(error, size, "partition must have start (a sector) and size (bytes), or TestDisk's record (td).");
    return -1;
  }
  list = disk->arch->read_part(disk, 0, 0);
  for(element = list; element != NULL && !found; element = element->next)
  {
    const partition_t *part = element->part;
    if(part->part_offset == (uint64_t)start->valuedouble * disk->sector_size && part->part_size == (uint64_t)bytes->valuedouble)
    {
      dup_partition_t(p, part);
      found = 1;
    }
  }
  part_free_list(list);
  if(!found)
  {
    *code = "no_partition";
    snprintf(error, size, "That partition isn't in the drive's table any more. Open the drive again and choose it.");
    return -1;
  }
  return 0;
}

int partitions_find(disk_t *disk, const cJSON *entry, partition_t *p, const char **code, char *error, size_t size)
{
  if(cJSON_GetObjectItemCaseSensitive(entry, "td") != NULL)
  {
    *code = "bad_params";
    return partitions_read_entry(disk, entry, p, error, size);
  }
  return from_table(disk, entry, p, code, error, size);
}

/* The statuses TestDisk lets this partition take in this table (its arrow keys cycle
   through them), starting with its own. */
static cJSON *statuses(const disk_t *disk, const partition_t *partition)
{
  cJSON *list = cJSON_CreateArray();
  partition_t copy;
  unsigned int i;
  memcpy(&copy, partition, sizeof(copy));
  cJSON_AddItemToArray(list, cJSON_CreateString(sources_status_id(copy.status)));
  if(disk->arch->set_next_status == NULL || (partition->arch != NULL && partition->arch != disk->arch))
    return list;
  for(i = 0; i < 8; i++)
  {
    const cJSON *seen;
    int again = 0;
    disk->arch->set_next_status(disk, &copy);
    cJSON_ArrayForEach(seen, list)
      if(strcmp(seen->valuestring, sources_status_id(copy.status)) == 0)
        again = 1;
    if(again)
      break;
    cJSON_AddItemToArray(list, cJSON_CreateString(sources_status_id(copy.status)));
  }
  return list;
}

static cJSON *list_json(disk_t *disk, const list_part_t *list_part, const int with_statuses)
{
  cJSON *out = cJSON_CreateArray();
  const list_part_t *element;
  for(element = list_part; element != NULL; element = element->next)
  {
    cJSON *entry = partitions_entry(disk, element->part);
    if(with_statuses)
      cJSON_AddItemToObject(entry, "statuses", statuses(disk, element->part));
    cJSON_AddItemToArray(out, entry);
  }
  return out;
}

/* What can be written: TestDisk writes Intel and GPT tables (its Humax, Mac, Sun and
   Xbox writers are still to do upstream), and explains why not for the others. NULL
   when it can. */
static const char *why_not_written(const disk_t *disk)
{
  if(disk->arch == &arch_mac)
    return "TestDisk doesn't write Mac partition maps. Use the partitions it found to copy the files "
      "off, or write the map with pdisk on a Mac.";
  if(disk->arch == &arch_sun || disk->arch == &arch_xbox || disk->arch == &arch_humax)
    return "TestDisk can't write this kind of partition table yet. Copy the files off the partitions "
      "it found instead.";
  if(disk->arch == &arch_none || disk->arch->write_part == NULL)
    return "With the table type None there is no table to write. Choose the drive's real table type "
      "(Overview → Change…) to write one.";
  return NULL;
}

static void add_structure(cJSON *result, disk_t *disk, const list_part_t *list_part)
{
  cJSON_AddBoolToObject(result, "valid", disk->arch->test_structure(list_part) == 0);
  cJSON_AddBoolToObject(result, "can_write", why_not_written(disk) == NULL);
  if(why_not_written(disk) != NULL)
    cJSON_AddStringToObject(result, "cannot_write", why_not_written(disk));
}

/* ---- search_partitions --------------------------------------------------------------- */

static int stop_asked = 0;  /* the app asked to stop (or went away) */
static int request = 0;     /* 2 skip, 3 jump: what the app asked for last, not yet taken */
static int stop_sent = 0;   /* the search has been told to stop */
static cJSON *found = NULL;          /* lines of partitions found so far */
static int found_sent = 0;           /* how many of them job_progress has sent */
static cJSON *found_parts = NULL;    /* the same finds as entries, for a plain list */
static int found_parts_sent = 0;
static const list_part_t *on_drive = NULL;  /* the table the search started from */
static cJSON *beyond_end = NULL;     /* lines of partitions that end past the drive */
static unsigned int depth = 0;
static time_t started;

static void watch_control(void *arg)
{
  char *line;
  (void)arg;
  while((line = line_reader_next(control)) != NULL)
  {
    const int what = strcmp(line, "stop") == 0 ? 1 : strcmp(line, "skip") == 0 ? 2 : strcmp(line, "jump") == 0 ? 3 : 0;
    free(line);
    if(what == 1)
      __atomic_store_n(&stop_asked, 1, __ATOMIC_SEQ_CST);
    else if(what != 0)
      __atomic_store_n(&request, what, __ATOMIC_SEQ_CST);
  }
  /* The engine has gone: stop. */
  __atomic_store_n(&stop_asked, 1, __ATOMIC_SEQ_CST);
}

/* Stop stays asked for, whatever comes after it; skip and jump are taken once. */
static int on_stop_requested(const char *site)
{
  (void)site;
  if(__atomic_load_n(&stop_asked, __ATOMIC_SEQ_CST))
  {
    __atomic_store_n(&stop_sent, 1, __ATOMIC_SEQ_CST);
    return 1;
  }
  return __atomic_exchange_n(&request, 0, __ATOMIC_SEQ_CST);
}

static void on_progress(const char *site, uint64_t done, uint64_t total)
{
  cJSON *msg = cJSON_CreateObject();
  (void)site;
  cJSON_AddStringToObject(msg, "event", "job_progress");
  cJSON_AddStringToObject(msg, "phase", depth == 0 ? "quick" : "deeper");
  cJSON_AddNumberToObject(msg, "done", (double)done);
  cJSON_AddNumberToObject(msg, "total", (double)total);
  cJSON_AddNumberToObject(msg, "elapsed", (double)(time(NULL) - started));
  {
    /* Only those found since the last progress: a long Deeper Search can find thousands. */
    cJSON *fresh = cJSON_AddArrayToObject(msg, "found");
    const int n = cJSON_GetArraySize(found);
    for(; found_sent < n; found_sent++)
      cJSON_AddItemToArray(fresh, cJSON_Duplicate(cJSON_GetArrayItem(found, found_sent), 1));
  }
  {
    cJSON *fresh = cJSON_AddArrayToObject(msg, "found_parts");
    const int n = cJSON_GetArraySize(found_parts);
    for(; found_parts_sent < n; found_parts_sent++)
      cJSON_AddItemToArray(fresh, cJSON_Duplicate(cJSON_GetArrayItem(found_parts, found_parts_sent), 1));
  }
  hooks_flush();
  proto_send(&worker, msg);
}

static int on_message(const char *site, const char *text)
{
  if(strcmp(site, "godmode.found") == 0)
  {
    cJSON_AddItemToArray(found, proto_text(text));
    return 1;
  }
  if(strcmp(site, "godmode.beyond_end") == 0)
  {
    cJSON_AddItemToArray(beyond_end, proto_text(text));
    return 1;
  }
  return 0;
}

/* A find as the results list shows it, without TestDisk's record (the results carry
   that), and whether the table on the drive lists it already. */
static void on_found(const char *site, const struct param_disk_struct *disk, const struct partition_struct *partition)
{
  cJSON *entry = partitions_entry((disk_t *)disk, partition);
  const list_part_t *element;
  int listed = 0;
  (void)site;
  cJSON_DeleteItemFromObjectCaseSensitive(entry, "td");
  for(element = on_drive; element != NULL && !listed; element = element->next)
    listed = element->part->part_offset == partition->part_offset && element->part->part_size == partition->part_size;
  cJSON_AddBoolToObject(entry, "in_table", listed);
  cJSON_AddItemToArray(found_parts, entry);
}

static void finish_job(cJSON *msg)
{
  cJSON_AddStringToObject(msg, "event", "job_finished");
  hooks_flush();
  proto_send(&worker, msg);
}

static void failed(const char *message)
{
  cJSON *msg = cJSON_CreateObject();
  cJSON_AddStringToObject(msg, "result", "failed");
  cJSON_AddStringToObject(msg, "message", message);
  finish_job(msg);
}

static void search(const cJSON *params)
{
  const cJSON *depth_param = cJSON_GetObjectItemCaseSensitive(params, "depth");
  const cJSON *align_param = cJSON_GetObjectItemCaseSensitive(params, "align");
  /* TestDisk's Dump: each boot sector and superblock the search tests goes to the
     log in hex, and the log lines are kept (hooks_keep_log). */
  const int dump = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(params, "dump")) ? 1 : 0;
  char error[600];
  char *cmd = NULL;
  const char *code = NULL;
  /* With the pending changes: the search sees the drive as it will be. */
  disk_t *disk = partitions_open_staged(params, &code, error, sizeof(error));
  list_part_t *current;
  list_part_t *list_part;
  cJSON *msg;
  unsigned int heads;
  if(disk == NULL)
  {
    msg = cJSON_CreateObject();
    cJSON_AddStringToObject(msg, "result", "failed");
    cJSON_AddStringToObject(msg, "code", code);
    cJSON_AddItemToObject(msg, "message", proto_text(error));
    finish_job(msg);
    return;
  }
  depth = cJSON_IsNumber(depth_param) ? (unsigned int)depth_param->valueint : 0;
  found = cJSON_CreateArray();
  found_parts = cJSON_CreateArray();
  beyond_end = cJSON_CreateArray();
  started = time(NULL);
  hooks_set_progress(on_progress);
  hooks_set_stop(on_stop_requested);
  hooks_set_messages(on_message);
  hooks_set_found(on_found);
  /* As TestDisk's Analyse: the table on the drive first, whose partitions are the
     places Quick Search looks first. */
  current = disk->arch->read_part(disk, 0, 0);
  on_drive = current;
  hooks_keep_log(dump);
  if(dump)
    log_info("Dump: the sectors the search tests follow, in hex.\n");
  list_part = search_part(disk, current, 0, dump, (int)depth, &cmd);
  hooks_flush();
  hooks_keep_log(0);
  hooks_set_progress(NULL);
  hooks_set_stop(NULL);
  hooks_set_messages(NULL);
  hooks_set_found(NULL);
  on_drive = NULL;
  /* Then as interface_recovery: the geometry the partitions suggest, their ends
     aligned (TestDisk's Align option, on unless asked), and the statuses it proposes. */
  heads = list_part != NULL ? get_geometry_from_list_part(disk, list_part, 0) : disk->geom.heads_per_cylinder;
  align_structure(list_part, disk, cJSON_IsFalse(align_param) ? 0 : 1);
  disk->arch->init_structure(disk, list_part, 0);
  msg = cJSON_CreateObject();
  cJSON_AddStringToObject(msg, "result", __atomic_load_n(&stop_sent, __ATOMIC_SEQ_CST) ? "stopped" : "completed");
  cJSON_AddNumberToObject(msg, "depth", depth);
  cJSON_AddNumberToObject(msg, "elapsed", (double)(time(NULL) - started));
  cJSON_AddItemToObject(msg, "partitions", list_json(disk, list_part, 1));
  add_structure(msg, disk, list_part);
  cJSON_AddItemToObject(msg, "found", found);
  cJSON_AddItemToObject(msg, "found_parts", found_parts);
  cJSON_AddItemToObject(msg, "beyond_end", beyond_end);
  found = found_parts = beyond_end = NULL;
  if(heads != disk->geom.heads_per_cylinder &&
      (strcmp(sources_table_id(disk->arch), "intel") == 0 || strcmp(sources_table_id(disk->arch), "sun") == 0))
  {
    cJSON *geometry = cJSON_AddObjectToObject(msg, "geometry");
    cJSON_AddNumberToObject(geometry, "heads", disk->geom.heads_per_cylinder);
    cJSON_AddNumberToObject(geometry, "suggested_heads", heads);
  }
  finish_job(msg);
  part_free_list(list_part);
  part_free_list(current);
  disk->clean(disk);
}

/* ---- the workers --------------------------------------------------------------------- */

static cJSON *start_worker(int (*check)(const cJSON *, const char **), const int as_job)
{
  char *line;
  cJSON *request_json;
  const char *error = NULL;
  int control_fd = -1;
  memset(&worker, 0, sizeof(worker));
  worker_detach();
  if(proto_open_worker(&worker, &control_fd) < 0 || (control = line_reader_new(control_fd)) == NULL)
    return NULL;
  worker.greeted = 1;
  hooks_install(&worker);
  line = line_reader_next(control);
  request_json = line != NULL ? cJSON_Parse(line) : NULL;
  free(line);
  if(!cJSON_IsObject(request_json) || check(request_json, &error) < 0)
  {
    if(as_job)
      failed(error != NULL ? error : "The search's settings didn't arrive.");
    else
      reply(NULL, "bad_params", error != NULL ? error : "The request didn't arrive.");
    cJSON_Delete(request_json);
    return NULL;
  }
  return request_json;
}

int partitions_search_worker(void)
{
  cJSON *params = start_worker(partitions_search_check, 1);
  if(params == NULL)
    return worker.out != NULL ? 0 : 3;
  static salvor_thread_t *volatile watcher;   /* runs until the worker ends */
  watcher = thread_start(watch_control, NULL);
  if(watcher == NULL)
    failed("Salvor couldn't watch for Stop.");
  else
    search(params);
  cJSON_Delete(params);
  return 0;
}

int partitions_check_worker(void)
{
  cJSON *params = start_worker(partitions_check_check, 0);
  const cJSON *given;
  const char *code = NULL;
  char error[600];
  disk_t *disk;
  list_part_t *list_part;
  cJSON *result;
  if(params == NULL)
    return worker.out != NULL ? 0 : 3;
  given = cJSON_GetObjectItemCaseSensitive(params, "partitions");
  disk = partitions_open_staged(params, &code, error, sizeof(error));
  if(disk == NULL)
  {
    reply(NULL, code, error);
    cJSON_Delete(params);
    return 0;
  }
  result = cJSON_CreateObject();
  if(given != NULL)
  {
    list_part = list_from_json(disk, given, error, sizeof(error));
    if(list_part == NULL && error[0] != '\0')
    {
      reply(NULL, "bad_params", error);
      cJSON_Delete(result);
      disk->clean(disk);
      cJSON_Delete(params);
      return 0;
    }
  }
  else
  {
    /* TestDisk's Analyse: the table on the drive, and what reading it found wrong. With
       headers (TestDisk's /saveheader), each partition's description and first 256
       sectors are added to header.log in that folder, as the user. */
    const char *headers = text_param(params, "headers");
    cJSON *messages = cJSON_AddArrayToObject(result, "messages");
    int i;
    error[0] = '\0';
    if(headers != NULL && (drop_to_user(error, sizeof(error)) < 0 || chdir(headers) != 0))
    {
      if(error[0] == '\0')
        snprintf(error, sizeof(error), "Salvor can't save header.log in %s: choose a folder you can write to.", headers);
      reply(NULL, "cannot_write", error);
      cJSON_Delete(result);
      disk->clean(disk);
      cJSON_Delete(params);
      return 0;
    }
    screen_buffer_reset();
    list_part = disk->arch->read_part(disk, 0, headers != NULL);
    if(headers != NULL)
    {
      char where[4096];
      snprintf(where, sizeof(where), "%s/header.log", headers);
      cJSON_AddStringToObject(result, "headers", where);
    }
    list_part = without_extended(list_part);
    if(intr_nbr_line < MAX_LINES && intr_buffer_screen[intr_nbr_line][0] != '\0')
      intr_nbr_line++;
    for(i = 0; i < intr_nbr_line && i < MAX_LINES; i++)
      if(intr_buffer_screen[i][0] != '\0')
        cJSON_AddItemToArray(messages, proto_text(intr_buffer_screen[i]));
    screen_buffer_reset();
  }
  cJSON_AddItemToObject(result, "partitions", list_json(disk, list_part, 1));
  add_structure(result, disk, list_part);
  reply(result, NULL, NULL);
  part_free_list(list_part);
  disk->clean(disk);
  cJSON_Delete(params);
  return 0;
}

/* The table on disk (with its staged changes) as the system numbers its partitions:
   TestDisk reads it as Linux does (MBR slots 1 to 4, logical partitions from 5 in the
   order of their chain, GPT entries from 1). The links of the logical chain aren't
   partitions to the system and are left out. */
static cJSON *system_layout(disk_t *disk)
{
  list_part_t *list;
  const list_part_t *element;
  layout_t layout = { NULL, 0 };
  cJSON *json;
  screen_buffer_reset();
  list = disk->arch->read_part(disk, 0, 0);
  screen_buffer_reset();
  for(element = list; element != NULL; element = element->next)
  {
    const partition_t *part = element->part;
    if(part->status == STATUS_EXT_IN_EXT || part->status == STATUS_DELETED
       || part->order < 1 || part->order > LAYOUT_MAX || part->part_size == 0)
      continue;
    layout_add(&layout, part->order, part->part_offset, part->part_size, part->status == STATUS_EXT);
  }
  part_free_list(list);
  json = layout_to_json(&layout);
  layout_free(&layout);
  return json;
}

int partitions_stage_worker(void)
{
  cJSON *params = start_worker(partitions_stage_check, 0);
  const cJSON *max_ext;
  const char *code = NULL;
  char error[600];
  disk_t *disk;
  list_part_t *list_part;
  list_part_t *to_write;
  changes_t changes;
  int can_ask_minmax_ext = 0;
  cJSON *result;
  cJSON *list;
  cJSON *before = NULL;
  if(params == NULL)
    return worker.out != NULL ? 0 : 3;
  max_ext = cJSON_GetObjectItemCaseSensitive(params, "max_extended");
  disk = partitions_open_staged(params, &code, error, sizeof(error));
  if(disk == NULL)
  {
    reply(NULL, code, error);
    cJSON_Delete(params);
    return 0;
  }
  list_part = list_from_json(disk, cJSON_GetObjectItemCaseSensitive(params, "partitions"), error, sizeof(error));
  if(list_part == NULL && error[0] != '\0')
    reply(NULL, "bad_params", error);
  else if(why_not_written(disk) != NULL)
    reply(NULL, "unsupported", why_not_written(disk));
  else if(gpt_untyped(disk, list_part))
    reply(NULL, "no_type", "A partition to write has no type, so it would be left out of the table. Choose "
        "its type (Change type) first.");
  else if(disk->arch->test_structure(list_part) != 0)
    reply(NULL, "invalid_structure", "These partitions can't all be in one partition table: some overlap, "
        "or there are too many primary partitions. Change their status (Deleted for those you don't want) "
        "and try again.");
  else
  {
    to_write = partitions_to_write(disk, list_part, cJSON_IsTrue(max_ext), 0, &can_ask_minmax_ext);
    before = system_layout(disk);
    /* 0: write, not just log what would be written (godmode.c's RW). */
    if(disk->arch->write_part(disk, to_write, 0, 0) != 0)
      reply(NULL, "write_failed", "TestDisk couldn't make the new partition table: see the log for why.");
    else if(staging_changes(disk, &changes) < 0)
      reply(NULL, "write_failed", "Out of memory.");
    else if(changes_bytes(&changes) > CHANGES_MAX_BYTES)
    {
      reply(NULL, "write_failed", "The new partition table is larger than Salvor can write at once.");
      changes_free(&changes);
    }
    else
    {
      const list_part_t *element;
      cJSON *table_lines;
      result = cJSON_CreateObject();
      list = changes_to_json(&changes, 0);
      cJSON_AddItemToObject(result, "changes", list);
      cJSON_AddNumberToObject(result, "bytes", (double)changes_bytes(&changes));
      cJSON_AddItemToObject(result, "table", list_json(disk, to_write, 0));
      /* What the system should know of the drive after the write, and before it (for
         Undo): commit brings it into line partition by partition if it must. */
      cJSON_AddItemToObject(result, "layout", system_layout(disk));
      cJSON_AddItemToObject(result, "layout_before", before);
      before = NULL;
      table_lines = cJSON_AddArrayToObject(result, "lines");
      for(element = to_write; element != NULL; element = element->next)
        cJSON_AddItemToArray(table_lines,
            proto_text(aff_part_aux(AFF_PART_ORDER | AFF_PART_STATUS, disk, element->part)));
      {
        cJSON *ext = cJSON_AddObjectToObject(result, "extended");
        cJSON_AddBoolToObject(ext, "can_choose", can_ask_minmax_ext);
        cJSON_AddBoolToObject(ext, "max", cJSON_IsTrue(max_ext));
      }
      reply(result, NULL, NULL);
      changes_free(&changes);
    }
    part_free_list(to_write);
    cJSON_Delete(before);
  }
  part_free_list(list_part);
  disk->clean(disk);
  cJSON_Delete(params);
  return 0;
}

/* ---- add_partition ------------------------------------------------------------------- */

static int sector_param(const cJSON *params, const char *name, uint64_t *out)
{
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(params, name);
  if(!cJSON_IsNumber(item) || item->valuedouble < 0 || item->valuedouble > 9007199254740991.0 ||
      item->valuedouble != (double)(uint64_t)item->valuedouble)
    return -1;
  *out = (uint64_t)item->valuedouble;
  return 0;
}

int partitions_add_check(const cJSON *params, const char **error)
{
  uint64_t n;
  if(common_check(params, error) < 0)
    return -1;
  if(sector_param(params, "start", &n) < 0 || sector_param(params, "end", &n) < 0)
  {
    *error = "start and end must be sector numbers.";
    return -1;
  }
  return list_check(cJSON_GetObjectItemCaseSensitive(params, "partitions"), 0, error);
}

/* The status TestDisk gives a partition added by hand (add_partition_i386_cli and the
   others): logical where it can be, else bootable, else primary, as long as the list
   stays valid; deleted when it can't be any of them. */
static void added_status(const disk_t *disk, list_part_t *list_part, partition_t *p)
{
  p->status = STATUS_DELETED;
  if(disk->arch->test_structure(list_part) != 0)
    return;
  if(disk->arch == &arch_i386 && parti386_can_be_ext(disk, p) != 0)
  {
    p->status = STATUS_LOG;
    if(disk->arch->test_structure(list_part) == 0)
      return;
  }
  if(disk->arch == &arch_i386)
  {
    p->status = STATUS_PRIM_BOOT;
    if(disk->arch->test_structure(list_part) == 0)
      return;
  }
  p->status = STATUS_PRIM;
  if(disk->arch->test_structure(list_part) == 0)
    return;
  p->status = STATUS_DELETED;
}

int partitions_add_worker(void)
{
  cJSON *params = start_worker(partitions_add_check, 0);
  const cJSON *type;
  const char *code = NULL;
  char error[600];
  disk_t *disk;
  list_part_t *list_part;
  list_part_t *element;
  partition_t *p;
  uint64_t start = 0;
  uint64_t end = 0;
  int insert_error = 0;
  int index = 0;
  cJSON *result;
  if(params == NULL)
    return worker.out != NULL ? 0 : 3;
  disk = partitions_open_staged(params, &code, error, sizeof(error));
  if(disk == NULL)
  {
    reply(NULL, code, error);
    cJSON_Delete(params);
    return 0;
  }
  sector_param(params, "start", &start);
  sector_param(params, "end", &end);
  type = cJSON_GetObjectItemCaseSensitive(params, "type");
  list_part = list_from_json(disk, cJSON_GetObjectItemCaseSensitive(params, "partitions"), error, sizeof(error));
  if(list_part == NULL && error[0] != '\0')
  {
    reply(NULL, "bad_params", error);
    disk->clean(disk);
    cJSON_Delete(params);
    return 0;
  }
  p = partition_new(disk->arch);
  if(start < 1 || end < start || end >= disk->disk_size / disk->sector_size)
    snprintf(error, sizeof(error), "The partition must start after the drive's first sector and end on the drive.");
  else if(disk->arch == &arch_none)
    snprintf(error, sizeof(error), "With the table type None the whole drive is one partition: there is no "
        "table to add to.");
  else if(type == NULL && (disk->arch == &arch_gpt || disk->arch->set_part_type != NULL))
    snprintf(error, sizeof(error), "A partition added by hand needs its type.");
  else
  {
    p->part_offset = start * disk->sector_size;
    p->part_size = (end - start + 1) * disk->sector_size;
    if(set_types(p, type, NULL, error, sizeof(error)) == 0)
    {
      /* As TestDisk does for a partition it loads: what is there, and its name. */
      if(disk->arch->check_part != NULL)
        disk->arch->check_part(disk, 0, p, 0);
      if(set_types(p, NULL, cJSON_GetObjectItemCaseSensitive(params, "fs"), error, sizeof(error)) == 0)
        error[0] = '\0';
    }
  }
  if(error[0] != '\0')
  {
    reply(NULL, "bad_params", error);
    free(p);
    part_free_list(list_part);
    disk->clean(disk);
    cJSON_Delete(params);
    return 0;
  }
  p->status = STATUS_DELETED;
  list_part = insert_new_partition(list_part, p, 0, &insert_error);
  if(insert_error)
  {
    reply(NULL, "already_listed", "That partition is already in the list.");
    free(p);
  }
  else
  {
    added_status(disk, list_part, p);
    result = cJSON_CreateObject();
    cJSON_AddItemToObject(result, "partitions", list_json(disk, list_part, 1));
    for(element = list_part; element != NULL && element->part != p; element = element->next)
      index++;
    cJSON_AddNumberToObject(result, "added", index);
    add_structure(result, disk, list_part);
    reply(result, NULL, NULL);
  }
  part_free_list(list_part);
  disk->clean(disk);
  cJSON_Delete(params);
  return 0;
}

/* ---- look_at_offset: a partition at a place the person gives ------------------------- */

/* TestDisk's /cmd addpart, for Files and Repair: a partition at a chosen first sector,
   not written anywhere. What it holds is found as TestDisk finds a filesystem at the
   start of a drive with no table (read_part_none), at that offset instead. */
int partitions_offset_check(const cJSON *params, const char **error)
{
  uint64_t n;
  const cJSON *size = cJSON_GetObjectItemCaseSensitive(params, "size");
  if(common_check(params, error) < 0)
    return -1;
  if(sector_param(params, "start", &n) < 0)
  {
    *error = "start must be a sector number.";
    return -1;
  }
  if(size != NULL && !cJSON_IsNull(size) && (sector_param(params, "size", &n) < 0 || n == 0))
  {
    *error = "size, when given, must be a number of bytes above 0.";
    return -1;
  }
  return 0;
}

/* Whether a filesystem starts at p->part_offset; sets its type, size and name. The tests
   and buffers are read_part_none's, in its order. */
static int filesystem_at(disk_t *disk, partition_t *p)
{
  unsigned char *buffer = (unsigned char *)MALLOC(16 * DEFAULT_SECTOR_SIZE);
  const uint64_t at = p->part_offset;
  int res = 0;
  if(disk->pread(disk, buffer, 16 * DEFAULT_SECTOR_SIZE, at) == 16 * DEFAULT_SECTOR_SIZE)
  {
    res = search_type_2(buffer, disk, p, 0, 0);
    if(res <= 0)
      res = search_type_1(buffer, disk, p, 0, 0);
    if(res <= 0)
      res = search_type_0(buffer, disk, p, 0, 0);
    if(res <= 0)
      res = search_type_8(buffer, disk, p, 0, 0);
  }
  if(res <= 0 && disk->pread(disk, buffer, 3 * DEFAULT_SECTOR_SIZE, at + 16 * 512) == 3 * DEFAULT_SECTOR_SIZE)
    res = search_type_16(buffer, disk, p, 0, 0);
  if(res <= 0 && disk->pread(disk, buffer, 3 * DEFAULT_SECTOR_SIZE, at + 63 * 512) == 3 * DEFAULT_SECTOR_SIZE)
    res = search_type_64(buffer, disk, p, 0, 0);
  if(res <= 0 && disk->pread(disk, buffer, 11 * DEFAULT_SECTOR_SIZE, at + 126 * 512) == 11 * DEFAULT_SECTOR_SIZE)
    res = search_type_128(buffer, disk, p, 0, 0);
  if(res <= 0)
    res = search_type_2048(buffer, disk, p, 0, 0);
  free(buffer);
  /* the tests move the offset while they look; the partition starts where it was asked */
  p->part_offset = at;
  return res > 0;
}

int partitions_offset_worker(void)
{
  cJSON *params = start_worker(partitions_offset_check, 0);
  const char *code = NULL;
  char error[600];
  disk_t *disk;
  partition_t *p;
  uint64_t start = 0;
  uint64_t size = 0;
  int found;
  cJSON *result;
  if(params == NULL)
    return worker.out != NULL ? 0 : 3;
  disk = partitions_open_staged(params, &code, error, sizeof(error));
  if(disk == NULL)
  {
    reply(NULL, code, error);
    cJSON_Delete(params);
    return 0;
  }
  sector_param(params, "start", &start);
  sector_param(params, "size", &size);
  if(start >= disk->disk_size / disk->sector_size ||
      (size > 0 && size > disk->disk_size - start * disk->sector_size))
  {
    reply(NULL, "bad_params", "The partition must start and end on the drive.");
    disk->clean(disk);
    cJSON_Delete(params);
    return 0;
  }
  p = partition_new(disk->arch);
  p->part_offset = start * disk->sector_size;
  p->part_size = size > 0 ? size : disk->disk_size - p->part_offset;
  found = filesystem_at(disk, p);
  if(!found)
  {
    /* nothing recognised: the place as given, for Treat as... in Files and Repair */
    partition_reset(p, disk->arch);
    p->part_offset = start * disk->sector_size;
    p->part_size = size > 0 ? size : disk->disk_size - p->part_offset;
  }
  else if(p->part_offset + p->part_size > disk->disk_size)
    p->part_size = disk->disk_size - p->part_offset;
  p->status = STATUS_DELETED;
  log_info("Look at an offset: sector %llu, %s\n", (long long unsigned)start,
      found ? "a filesystem found" : "nothing recognised");
  result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "found", found);
  cJSON_AddItemToObject(result, "partition", partitions_entry(disk, p));
  reply(result, NULL, NULL);
  free(p);
  disk->clean(disk);
  cJSON_Delete(params);
  return 0;
}

/* ---- save_partitions and load_partitions: TestDisk's backup.log ------------------------ */

int partitions_save_check(const cJSON *params, const char **error)
{
  if(common_check(params, error) < 0)
    return -1;
  if(text_param(params, "file") == NULL)
  {
    *error = "file, the backup.log to add to, is missing.";
    return -1;
  }
  return list_check(cJSON_GetObjectItemCaseSensitive(params, "partitions"), 1, error);
}

int partitions_load_check(const cJSON *params, const char **error)
{
  const cJSON *choose = cJSON_GetObjectItemCaseSensitive(params, "choose");
  if(common_check(params, error) < 0)
    return -1;
  if(text_param(params, "file") == NULL)
  {
    *error = "file, the backup.log to read, is missing.";
    return -1;
  }
  if(choose != NULL && (!cJSON_IsNumber(choose) || choose->valuedouble < 0 || choose->valuedouble > 100000 ||
        choose->valuedouble != (double)choose->valueint))
  {
    *error = "choose must be a backup's number in the file, from 0.";
    return -1;
  }
  return list_check(cJSON_GetObjectItemCaseSensitive(params, "partitions"), 0, error);
}

typedef struct
{
  const char *file;
  const char *text;
} append_t;

/* Run as the person's user (run_as_user), like commit's backup: the file is theirs. */
static int append_text(void *arg, char *error, size_t size)
{
  const append_t *a = arg;
  FILE *f = platform_open_to_append(a->file);
  int failed;
  if(f == NULL)
  {
    snprintf(error, size, "Salvor couldn't open %s to add to it: %s.", a->file, strerror(errno));
    return -1;
  }
  failed = fputs(a->text, f) < 0 || fflush(f) != 0;
  if(fclose(f) != 0)
    failed = 1;
  if(failed)
  {
    snprintf(error, size, "Salvor couldn't write to %s: %s.", a->file, strerror(errno));
    return -1;
  }
  return 0;
}

static void append_line(char **text, size_t *used, size_t *cap, const char *line)
{
  const size_t n = strlen(line);
  if(*text == NULL)
    return;
  if(*used + n + 1 > *cap)
  {
    char *bigger;
    *cap = (*used + n + 1) * 2;
    bigger = realloc(*text, *cap);
    if(bigger == NULL)
    {
      free(*text);
      *text = NULL;
      return;
    }
    *text = bigger;
  }
  memcpy(*text + *used, line, n + 1);
  *used += n;
}

int partitions_save_worker(void)
{
  cJSON *params = start_worker(partitions_save_check, 0);
  const char *code = NULL;
  char error[600];
  char line[600];
  disk_t *disk;
  list_part_t *list_part;
  const list_part_t *element;
  char *text;
  size_t used = 0;
  size_t cap = 4096;
  int count = 0;
  if(params == NULL)
    return worker.out != NULL ? 0 : 3;
  disk = partitions_open_staged(params, &code, error, sizeof(error));
  if(disk == NULL)
  {
    reply(NULL, code, error);
    cJSON_Delete(params);
    return 0;
  }
  list_part = list_from_json(disk, cJSON_GetObjectItemCaseSensitive(params, "partitions"), error, sizeof(error));
  if(list_part == NULL && error[0] != '\0')
  {
    reply(NULL, "bad_params", error);
    disk->clean(disk);
    cJSON_Delete(params);
    return 0;
  }
  /* partition_save's own lines (savehdr.c), so TestDisk loads the file too. */
  text = malloc(cap);
  if(text != NULL)
    text[0] = '\0';
  snprintf(line, sizeof(line), "#%lu %s\n", (unsigned long int)time(NULL), disk->description(disk));
  append_line(&text, &used, &cap, line);
  for(element = list_part; element != NULL; element = element->next)
  {
    const partition_t *part = element->part;
    char status = 'D';
    switch(part->status)
    {
      case STATUS_PRIM:       status = 'P'; break;
      case STATUS_PRIM_BOOT:  status = '*'; break;
      case STATUS_EXT:        status = 'E'; break;
      case STATUS_EXT_IN_EXT: status = 'X'; break;
      case STATUS_LOG:        status = 'L'; break;
      default:                status = 'D'; break;
    }
    /* 64-bit numbers: TestDisk's unsigned long is 32 bits on Windows. */
    snprintf(line, sizeof(line), "%2u : start=%9" PRIu64 ", size=%9" PRIu64 ", Id=%02X, %c\n",
        (part->order < 100 ? part->order : 0),
        (uint64_t)(part->part_offset / disk->sector_size),
        (uint64_t)(part->part_size / disk->sector_size),
        (disk->arch->get_part_type != NULL ? disk->arch->get_part_type(part) : 0),
        status);
    append_line(&text, &used, &cap, line);
    count++;
  }
  if(text == NULL)
    reply(NULL, "write_failed", "Out of memory.");
  else
  {
    append_t a;
    a.file = text_param(params, "file");
    a.text = text;
    if(run_as_user(append_text, &a, error, sizeof(error)) < 0)
      reply(NULL, "write_failed", error);
    else
    {
      cJSON *result = cJSON_CreateObject();
      cJSON_AddItemToObject(result, "file", proto_text(a.file));
      cJSON_AddNumberToObject(result, "partitions", count);
      reply(result, NULL, NULL);
    }
  }
  free(text);
  part_free_list(list_part);
  disk->clean(disk);
  cJSON_Delete(params);
  return 0;
}

#define BACKUP_FILE_MAX (1024 * 1024)
#define BACKUPS_MAX 1000

typedef struct
{
  time_t made;
  char description[128];
  list_part_t *list_part;
} backup_t;

/* partition_load's reading (savehdr.c), from a file by path and all of it: TestDisk
   reads only the first 5 KiB, so saves added later were lost. The backups found, or -1
   with a message. */
static int read_backups(disk_t *disk, const char *path, backup_t *backups, int max, char *error, size_t size)
{
  FILE *f = platform_open_to_read(path);
  char *buffer;
  char *pos;
  char *end;
  size_t length;
  int n = 0;
  if(f == NULL)
  {
    snprintf(error, size, "Salvor couldn't open %s: %s.", path, strerror(errno));
    return -1;
  }
  buffer = malloc(BACKUP_FILE_MAX + 1);
  if(buffer == NULL)
  {
    fclose(f);
    snprintf(error, size, "Out of memory.");
    return -1;
  }
  length = fread(buffer, 1, BACKUP_FILE_MAX + 1, f);
  fclose(f);
  if(length > BACKUP_FILE_MAX)
  {
    free(buffer);
    snprintf(error, size, "%s is larger than a partition backup can be (1 MiB).", path);
    return -1;
  }
  buffer[length] = '\0';
  end = buffer + length;
  for(pos = buffer; pos < end; pos++)
    if(*pos == '\n' || *pos == '\r')
      *pos = '\0';
  pos = buffer;
  while(pos < end)
  {
    if(*pos == '#')
    {
      char *after;
      if(n == max)
        break;
      memset(&backups[n], 0, sizeof(backups[n]));
      backups[n].made = (time_t)strtoll(pos + 1, &after, 10);
      if(*after != '\0')
        after++;
      snprintf(backups[n].description, sizeof(backups[n].description), "%s", after);
      n++;
    }
    else if(n > 0 && *pos != '\0')
    {
      partition_t *p = partition_new(disk->arch);
      unsigned int part_type;
      uint64_t part_size;
      uint64_t part_offset;
      char status;
      int insert_error = 0;
      /* TestDisk reads at most 10 digits: sectors past that (drives over 5 TB) are read
         whole here. */
      if(sscanf(pos, "%2u : start=%20" SCNu64 ", size=%20" SCNu64 ", Id=%02X, %c", &p->order, &part_offset,
            &part_size, &part_type, &status) != 5 || part_offset > UINT64_MAX / disk->sector_size ||
          part_size > UINT64_MAX / disk->sector_size)
      {
        /* As TestDisk: a line it can't read ends the reading. */
        free(p);
        break;
      }
      p->part_offset = part_offset * disk->sector_size;
      p->part_size = part_size * disk->sector_size;
      if(p->order > NO_ORDER)
        p->order = NO_ORDER;
      if(disk->arch->set_part_type != NULL)
        disk->arch->set_part_type(p, part_type);
      switch(status)
      {
        case 'P': p->status = STATUS_PRIM; break;
        case '*': p->status = STATUS_PRIM_BOOT; break;
        case 'L': p->status = STATUS_LOG; break;
        default:  p->status = STATUS_DELETED; break;
      }
      backups[n - 1].list_part = insert_new_partition(backups[n - 1].list_part, p, 0, &insert_error);
      if(insert_error)
        free(p);
    }
    pos += strlen(pos) + 1;
  }
  free(buffer);
  return n;
}

static void made_text(const time_t made, char *out, const size_t size)
{
  const struct tm *tm = gmtime(&made);
  if(tm == NULL || strftime(out, size, "%Y-%m-%dT%H:%M:%SZ", tm) == 0)
    out[0] = '\0';
}

int partitions_load_worker(void)
{
  cJSON *params = start_worker(partitions_load_check, 0);
  const cJSON *choose;
  const char *code = NULL;
  char error[600];
  disk_t *disk;
  backup_t *backups;
  list_part_t *list_part = NULL;
  int count;
  int i;
  if(params == NULL)
    return worker.out != NULL ? 0 : 3;
  choose = cJSON_GetObjectItemCaseSensitive(params, "choose");
  disk = partitions_open_staged(params, &code, error, sizeof(error));
  if(disk == NULL)
  {
    reply(NULL, code, error);
    cJSON_Delete(params);
    return 0;
  }
  backups = calloc(BACKUPS_MAX, sizeof(*backups));
  count = backups != NULL ? read_backups(disk, text_param(params, "file"), backups, BACKUPS_MAX, error, sizeof(error)) : -1;
  if(backups == NULL)
    reply(NULL, "read_failed", "Out of memory.");
  else if(count < 0)
    reply(NULL, "read_failed", error);
  else if(choose != NULL && choose->valueint >= count)
    reply(NULL, "bad_params", "The file has no backup with that number.");
  else if(choose != NULL &&
      (list_part = list_from_json(disk, cJSON_GetObjectItemCaseSensitive(params, "partitions"), error,
        sizeof(error))) == NULL && error[0] != '\0')
    reply(NULL, "bad_params", error);
  else
  {
    cJSON *result = cJSON_CreateObject();
    /* As interface_load: what is in each partition now, and its name. */
    for(i = 0; i < count; i++)
    {
      list_part_t *element;
      if(choose != NULL && i != choose->valueint)
        continue;
      if(disk->arch->check_part != NULL)
        for(element = backups[i].list_part; element != NULL; element = element->next)
          disk->arch->check_part(disk, 0, element->part, 0);
    }
    if(choose == NULL)
    {
      cJSON *list = cJSON_AddArrayToObject(result, "backups");
      for(i = 0; i < count; i++)
      {
        cJSON *backup = cJSON_CreateObject();
        char made[32];
        made_text(backups[i].made, made, sizeof(made));
        if(made[0] != '\0')
          cJSON_AddStringToObject(backup, "made", made);
        else
          cJSON_AddNullToObject(backup, "made");
        cJSON_AddItemToObject(backup, "description", proto_text(backups[i].description));
        cJSON_AddItemToObject(backup, "partitions", list_json(disk, backups[i].list_part, 1));
        cJSON_AddItemToArray(list, backup);
      }
    }
    else
    {
      /* merge_partition_list (tload.c): those the list doesn't have yet. */
      const list_part_t *element;
      for(element = backups[choose->valueint].list_part; element != NULL; element = element->next)
      {
        int insert_error = 0;
        partition_t *copy = partition_new(NULL);
        dup_partition_t(copy, element->part);
        list_part = insert_new_partition(list_part, copy, 0, &insert_error);
        if(insert_error)
          free(copy);
      }
      cJSON_AddItemToObject(result, "partitions", list_json(disk, list_part, 1));
      add_structure(result, disk, list_part);
    }
    reply(result, NULL, NULL);
  }
  if(backups != NULL)
    for(i = 0; i < count; i++)
      part_free_list(backups[i].list_part);
  free(backups);
  part_free_list(list_part);
  disk->clean(disk);
  cJSON_Delete(params);
  return 0;
}
