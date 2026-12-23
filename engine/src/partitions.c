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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "types.h"
#include "common.h"
#include "hdaccess.h"
#include "hdcache.h"
#include "fnctdsk.h"
#include "partauto.h"
#include "autoset.h"
#include "godmode.h"
#include "intrf.h"
#include "log.h"
#include "cJSON.h"
#include "protocol.h"
#include "hooks.h"
#include "child.h"
#include "changes.h"
#include "staging.h"
#include "sources.h"
#include "partitions.h"

extern const arch_fnct_t arch_humax;
extern const arch_fnct_t arch_none;
extern const arch_fnct_t arch_mac;
extern const arch_fnct_t arch_sun;
extern const arch_fnct_t arch_xbox;

/* TestDisk's screen buffer (intrf.c): what its interface shows under "Current
   partition structure", the table's own check. */
extern char intr_buffer_screen[MAX_LINES][BUFFER_LINE_LENGTH + 1];
extern int intr_nbr_line;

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
  if(sources_table_param(params, &table, error) < 0)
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
  if(common_check(params, error) < 0)
    return -1;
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
  if(common_check(params, error) < 0)
    return -1;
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

cJSON *partitions_entry(disk_t *disk, const partition_t *partition)
{
  int bitlocker = 0;
  cJSON *entry = sources_partition(disk, partition, &bitlocker);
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
static list_part_t *list_from_json(const disk_t *disk, const cJSON *list, char *error, size_t size)
{
  list_part_t *list_part = NULL;
  const cJSON *entry;
  error[0] = '\0';
  cJSON_ArrayForEach(entry, list)
  {
    int insert_error = 0;
    partition_t *p = partition_new(disk->arch);
    if(partitions_read_entry(disk, entry, p, error, size) < 0)
    {
      free(p);
      part_free_list(list_part);
      return NULL;
    }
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

static disk_t *open_disk(const cJSON *params, char *error, size_t size)
{
  disk_t *disk = file_test_availability(text_param(params, "path"), 0, READ_MODE);
  if(disk == NULL)
  {
    snprintf(error, size, "Salvor couldn't open the drive or image. Check that it's still connected and "
        "that Salvor has admin access.");
    return NULL;
  }
  hd_update_geometry(disk, 0);
  disk = new_diskcache(disk, READ_MODE);
  autodetect_arch(disk, NULL);
  sources_use_table(disk, text_param(params, "table"));
  autoset_unit(disk);
  return disk;
}

/* The drive with the app's pending changes staged on it (none: still staged, so
   anything TestDisk writes goes nowhere). NULL with *code and a message. */
static disk_t *open_staged(const cJSON *params, const char **code, char *error, size_t size)
{
  const cJSON *list = cJSON_GetObjectItemCaseSensitive(params, "changes");
  disk_t *disk = open_disk(params, error, size);
  disk_t *staged;
  *code = "open_failed";
  if(disk == NULL)
    return NULL;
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
  char error[600];
  char *cmd = NULL;
  const char *code = NULL;
  /* With the pending changes: the search sees the drive as it will be. */
  disk_t *disk = open_staged(params, &code, error, sizeof(error));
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
  beyond_end = cJSON_CreateArray();
  started = time(NULL);
  hooks_set_progress(on_progress);
  hooks_set_stop(on_stop_requested);
  hooks_set_messages(on_message);
  /* As TestDisk's Analyse: the table on the drive first, whose partitions are the
     places Quick Search looks first. */
  current = disk->arch->read_part(disk, 0, 0);
  list_part = search_part(disk, current, 0, 0, (int)depth, &cmd);
  hooks_set_progress(NULL);
  hooks_set_stop(NULL);
  hooks_set_messages(NULL);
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
  cJSON_AddItemToObject(msg, "beyond_end", beyond_end);
  found = beyond_end = NULL;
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
  disk = open_staged(params, &code, error, sizeof(error));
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
    /* TestDisk's Analyse: the table on the drive, and what reading it found wrong. */
    cJSON *messages = cJSON_AddArrayToObject(result, "messages");
    int i;
    screen_buffer_reset();
    list_part = disk->arch->read_part(disk, 0, 0);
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
  if(params == NULL)
    return worker.out != NULL ? 0 : 3;
  max_ext = cJSON_GetObjectItemCaseSensitive(params, "max_extended");
  disk = open_staged(params, &code, error, sizeof(error));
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
  else if(disk->arch->test_structure(list_part) != 0)
    reply(NULL, "invalid_structure", "These partitions can't all be in one partition table: some overlap, "
        "or there are too many primary partitions. Change their status (Deleted for those you don't want) "
        "and try again.");
  else
  {
    to_write = partitions_to_write(disk, list_part, cJSON_IsTrue(max_ext), 0, &can_ask_minmax_ext);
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
  }
  part_free_list(list_part);
  disk->clean(disk);
  cJSON_Delete(params);
  return 0;
}
