/*
 * salvor-engine — Deep scan: PhotoRec's recovery, run as a job (docs/protocol.md,
 * "Deep scan"). The broker checks a request and starts `salvor-engine job deep-scan`;
 * this file is that worker. It sets PhotoRec up the way its scripted mode (/cmd)
 * does, then runs PhotoRec's own passes unchanged.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifdef HAVE_CONFIG_H
#include <config.h>
#endif
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include "types.h"
#include "common.h"
#include "list.h"
#include "filegen.h"
#include "hdaccess.h"
#include "hdcache.h"
#include "fnctdsk.h"
#include "autoset.h"
#include "partauto.h"
#include "photorec.h"
#include "phrecn.h"
#include "phcfg.h"
#include "sessionp.h"
#include "ext2grp.h"
#include "log.h"
#include "protocol.h"
#include "hooks.h"
#include "child.h"
#include "deepscan.h"
#include "found.h"
#include "rebuild.h"
#include "file_tiff.h"
#include "sources.h"

extern const arch_fnct_t arch_none;
extern file_enable_t array_file_enable[];
/* Defined in main.c; every PhotoRec pass checks it. */
extern int need_to_stop;

#define SCAN_MODE (TESTDISK_O_RDONLY | TESTDISK_O_READAHEAD_32K)

/* The sector map (docs/protocol.md, deep_scan's map_cells): at most this many parts. */
#define MAP_CELLS_MAX 4096

/* ---- list_formats -------------------------------------------------------------------- */

cJSON *formats_list(void)
{
  cJSON *result = cJSON_CreateObject();
  cJSON *formats = cJSON_AddArrayToObject(result, "formats");
  unsigned int i;
  for(i = 0; array_file_enable[i].file_hint != NULL; i++)
  {
    const file_hint_t *hint = array_file_enable[i].file_hint;
    cJSON *f = cJSON_CreateObject();
    cJSON_AddNumberToObject(f, "index", i);
    cJSON_AddItemToObject(f, "extension", proto_text(hint->extension));
    cJSON_AddItemToObject(f, "description", proto_text(hint->description));
    cJSON_AddBoolToObject(f, "default", hint->enable_by_default != 0);
    cJSON_AddItemToArray(formats, f);
  }
  return result;
}

static unsigned int format_count(void)
{
  unsigned int n = 0;
  while(array_file_enable[n].file_hint != NULL)
    n++;
  return n;
}

/* ---- the request ----------------------------------------------------------------------- */

static const char *text_param(const cJSON *params, const char *name)
{
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(params, name);
  return cJSON_IsString(item) && item->valuestring[0] != '\0' ? item->valuestring : NULL;
}

static int one_of(const cJSON *params, const char *name, const char *a, const char *b)
{
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(params, name);
  if(item == NULL)
    return 1;
  return cJSON_IsString(item) && (strcmp(item->valuestring, a) == 0 || strcmp(item->valuestring, b) == 0);
}

static int is_set(const cJSON *params, const char *name)
{
  return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(params, name));
}

static int is_text(const cJSON *params, const char *name, const char *value)
{
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(params, name);
  return cJSON_IsString(item) && strcmp(item->valuestring, value) == 0;
}

static int whole_number(const cJSON *item, const double most)
{
  return cJSON_IsNumber(item) && item->valuedouble >= 0 && item->valuedouble <= most &&
    item->valuedouble == (double)(uint64_t)item->valuedouble;
}

/* The expert settings (docs/protocol.md, deep_scan): what each needs. */
static int expert_check(const cJSON *params, const char **error)
{
  const cJSON *region = cJSON_GetObjectItemCaseSensitive(params, "region");
  const cJSON *partition = cJSON_GetObjectItemCaseSensitive(params, "partition");
  const cJSON *blocksize = cJSON_GetObjectItemCaseSensitive(params, "blocksize");
  const cJSON *offset = cJSON_GetObjectItemCaseSensitive(params, "block_offset");
  const cJSON *group = cJSON_GetObjectItemCaseSensitive(params, "ext_group");
  const cJSON *inode = cJSON_GetObjectItemCaseSensitive(params, "ext_inode");
  const cJSON *signatures = cJSON_GetObjectItemCaseSensitive(params, "signatures");
  const char *resume_from = text_param(params, "resume_from");
  const char *table;
  struct stat st;
  if(sources_table_param(params, &table, error) < 0 || sources_disk_param(params, error) < 0)
    return -1;
  if(region != NULL && !cJSON_IsNull(region))
  {
    if(!cJSON_IsObject(region) ||
        !whole_number(cJSON_GetObjectItemCaseSensitive(region, "start"), 9.0e15) ||
        !whole_number(cJSON_GetObjectItemCaseSensitive(region, "size"), 9.0e15) ||
        cJSON_GetObjectItemCaseSensitive(region, "size")->valuedouble < 1)
    {
      *error = "region must have a start (a sector) and a size (bytes).";
      return -1;
    }
    if(cJSON_IsObject(partition))
    {
      *error = "Give a partition or a region, not both.";
      return -1;
    }
    if(is_text(params, "space", "free"))
    {
      *error = "Free space only needs a filesystem: a region is searched whole.";
      return -1;
    }
  }
  if(blocksize != NULL)
  {
    const double b = cJSON_IsNumber(blocksize) ? blocksize->valuedouble : 0;
    if(!whole_number(blocksize, 1048576) || b < 1 || ((uint64_t)b & ((uint64_t)b - 1)) != 0)
    {
      *error = "blocksize must be a power of two, up to 1048576 bytes.";
      return -1;
    }
  }
  if(offset != NULL && !(blocksize != NULL && whole_number(offset, blocksize->valuedouble - 1)))
  {
    *error = "block_offset needs a blocksize, and must be smaller than it.";
    return -1;
  }
  if((group != NULL && !whole_number(group, 4294967295.0)) || (inode != NULL && !whole_number(inode, 4294967295.0)))
  {
    *error = "ext_group and ext_inode must be whole numbers.";
    return -1;
  }
  if(group != NULL && inode != NULL)
  {
    *error = "Give ext_group or ext_inode, not both.";
    return -1;
  }
  if((is_set(params, "unformat") || is_set(params, "leftover")) && !is_set(params, "expert"))
  {
    *error = "unformat and leftover are expert settings: they need expert.";
    return -1;
  }
  if(is_set(params, "leftover") && is_text(params, "save", "list"))
  {
    *error = "Leftover data is saved with every file (save: everything), not with a list.";
    return -1;
  }
  if(is_set(params, "rebuild") && !is_text(params, "save", "list"))
  {
    *error = "Rebuilt files are listed with the files found (save: list), not saved as they're found.";
    return -1;
  }
  {
    const cJSON *references = cJSON_GetObjectItemCaseSensitive(params, "references");
    const cJSON *ref;
    if(references != NULL && (!cJSON_IsArray(references) || cJSON_GetArraySize(references) > 64))
    {
      *error = "references must list at most 64 files.";
      return -1;
    }
    cJSON_ArrayForEach(ref, references)
      if(!cJSON_IsString(ref) || stat(ref->valuestring, &st) != 0 || !S_ISREG(st.st_mode))
      {
        *error = "A reference file isn't there any more.";
        return -1;
      }
  }
  if(signatures != NULL && !(cJSON_IsString(signatures) && strlen(signatures->valuestring) <= 65536))
  {
    *error = "signatures must be the text of a photorec.sig file, at most 64 KiB.";
    return -1;
  }
  if(resume_from != NULL)
  {
    if(stat(resume_from, &st) != 0 || !S_ISDIR(st.st_mode))
    {
      *error = "The folder of the search to carry on doesn't exist.";
      return -1;
    }
    if(is_text(params, "save", "list") && strcmp(resume_from, text_param(params, "destination")) != 0)
    {
      *error = "A list-mode search carries on in its own folder: resume_from must be the destination.";
      return -1;
    }
  }
  return 0;
}

/* PhotoRec's own log beside what a scan saves (TestDisk's /log, /logname, /nolog and its
   Create/Append/No Log question): "log" is append (the default), create or none;
   "log_name" a file name ending in .log, photorec.log unless given, with nothing
   Windows refuses in a name. Only a name: the
   log goes into the destination, never anywhere else, so never onto the source. */
static int log_check(const cJSON *params, const char **error)
{
  const cJSON *mode = cJSON_GetObjectItemCaseSensitive(params, "log");
  const cJSON *name = cJSON_GetObjectItemCaseSensitive(params, "log_name");
  if(mode != NULL && !(cJSON_IsString(mode) && (strcmp(mode->valuestring, "append") == 0 ||
          strcmp(mode->valuestring, "create") == 0 || strcmp(mode->valuestring, "none") == 0)))
  {
    *error = "log must be append, create or none.";
    return -1;
  }
  if(name != NULL)
  {
    const char *n = cJSON_IsString(name) ? name->valuestring : "";
    const size_t len = strlen(n);
    size_t i;
    int plain = len > 4 && len <= 100 && n[0] != '.' && strcmp(n + len - 4, ".log") == 0;
    for(i = 0; plain && i < len; i++)
      plain = (unsigned char)n[i] >= 0x20 && strchr("/\\:<>\"|?*", n[i]) == NULL;
    if(!plain)
    {
      *error = "log_name must be a file name ending in .log, without a folder.";
      return -1;
    }
  }
  return 0;
}

int deep_scan_check(const cJSON *params, const char **error)
{
  const cJSON *partition = cJSON_GetObjectItemCaseSensitive(params, "partition");
  const cJSON *paranoid = cJSON_GetObjectItemCaseSensitive(params, "paranoid");
  const cJSON *formats = cJSON_GetObjectItemCaseSensitive(params, "formats");
  const cJSON *map_cells = cJSON_GetObjectItemCaseSensitive(params, "map_cells");
  const char *destination = text_param(params, "destination");
  struct stat st;
  if(text_param(params, "path") == NULL)
  {
    *error = "deep_scan needs the path of a drive or image.";
    return -1;
  }
  if(destination == NULL)
  {
    *error = "deep_scan needs a destination folder.";
    return -1;
  }
  if(stat(destination, &st) != 0 || !S_ISDIR(st.st_mode))
  {
    *error = "The destination folder doesn't exist.";
    return -1;
  }
  if(partition != NULL && !cJSON_IsNull(partition) &&
      !(cJSON_IsObject(partition) &&
        cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(partition, "start")) &&
        cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(partition, "size"))))
  {
    *error = "partition must be null (the whole drive) or have a start and a size.";
    return -1;
  }
  if(!one_of(params, "space", "free", "whole") || !one_of(params, "filesystem", "ext", "other"))
  {
    *error = "space must be free or whole, and filesystem ext or other.";
    return -1;
  }
  if(!one_of(params, "save", "everything", "list"))
  {
    *error = "save must be everything or list.";
    return -1;
  }
  if(paranoid != NULL && !(cJSON_IsNumber(paranoid) && paranoid->valueint >= 0 && paranoid->valueint <= 2))
  {
    *error = "paranoid must be 0, 1 or 2.";
    return -1;
  }
  if(map_cells != NULL && !(cJSON_IsNumber(map_cells) && map_cells->valuedouble >= 0 &&
        map_cells->valuedouble <= MAP_CELLS_MAX && map_cells->valuedouble == (double)map_cells->valueint))
  {
    *error = "map_cells must be a whole number from 0 to 4096.";
    return -1;
  }
  if(log_check(params, error) < 0)
    return -1;
  if(formats != NULL)
  {
    const unsigned int count = format_count();
    const cJSON *f;
    if(!cJSON_IsArray(formats) || cJSON_GetArraySize(formats) == 0)
    {
      *error = "formats must list at least one format.";
      return -1;
    }
    cJSON_ArrayForEach(f, formats)
    {
      if(!cJSON_IsNumber(f) || f->valuedouble < 0 || f->valuedouble >= count)
      {
        *error = "formats lists a format this engine doesn't have.";
        return -1;
      }
    }
  }
  return expert_check(params, error);
}

/* ---- trim_check -------------------------------------------------------------------------- */

static partition_t *pick_partition(disk_t *disk, list_part_t *list_part, partition_t *whole,
    const cJSON *wanted);

#define TRIM_SAMPLES 64
#define TRIM_SAMPLE_SIZE 4096

/* What a drive returns where nothing is kept: zeros (or ones, on some flash). */
static int blank(const unsigned char *data, const unsigned int size)
{
  unsigned int i;
  for(i = 1; i < size; i++)
    if(data[i] != data[0])
      return 0;
  return data[0] == 0x00 || data[0] == 0xff;
}

/* Samples, spread evenly, of the space the partition's filesystem doesn't use: where
   deleted files were. All blank on an SSD usually means it has erased them (TRIM). */
cJSON *trim_check(const cJSON *params, const char **error)
{
  const char *path = text_param(params, "path");
  const cJSON *wanted = cJSON_GetObjectItemCaseSensitive(params, "partition");
  alloc_data_t space = { .list = TD_LIST_HEAD_INIT(space.list) };
  unsigned char data[TRIM_SAMPLE_SIZE];
  list_part_t *list_part;
  partition_t *whole;
  partition_t *partition;
  cJSON *result;
  disk_t *disk;
  const char *table;
  int insert_error = 0;
  if(sources_table_param(params, &table, error) < 0)
    return NULL;
  if(path == NULL || !cJSON_IsObject(wanted) ||
      !whole_number(cJSON_GetObjectItemCaseSensitive(wanted, "start"), 9.0e15) ||
      !whole_number(cJSON_GetObjectItemCaseSensitive(wanted, "size"), 9.0e15))
  {
    *error = "trim_check needs a path and a partition with a start and a size.";
    return NULL;
  }
  {
    static char problem[512];
    const char *code;
    disk = sources_open_disk(params, SCAN_MODE, &arch_none, &code, problem, sizeof(problem));
    if(disk == NULL)
    {
      *error = problem;
      return NULL;
    }
  }
  list_part = disk->arch->read_part(disk, 0, 0);
  whole = new_whole_disk(disk);
  list_part = insert_new_partition(list_part, whole, 0, &insert_error);
  if(insert_error > 0)
  {
    free(whole);
    whole = NULL;
  }
  partition = pick_partition(disk, list_part, whole, wanted);
  if(partition == NULL)
  {
    *error = "That partition isn't on the drive any more.";
    part_free_list(list_part);
    disk->clean(disk);
    return NULL;
  }
  result = cJSON_CreateObject();
  init_search_space(&space, disk, partition);
  if(remove_used_space(disk, partition, &space) == 0)
    cJSON_AddBoolToObject(result, "free_known", 0);
  else
  {
    const struct td_list_head *walker;
    uint64_t free_bytes = 0;
    unsigned int samples;
    unsigned int blanks = 0;
    unsigned int unreadable = 0;
    unsigned int i;
    td_list_for_each(walker, &space.list)
    {
      const alloc_data_t *part = td_list_entry_const(walker, const alloc_data_t, list);
      free_bytes += part->end - part->start + 1;
    }
    samples = free_bytes / TRIM_SAMPLE_SIZE < TRIM_SAMPLES ? (unsigned int)(free_bytes / TRIM_SAMPLE_SIZE) : TRIM_SAMPLES;
    for(i = 0; i < samples; i++)
    {
      /* The middle of each of samples equal shares of the free space. */
      uint64_t left = free_bytes / samples * i + free_bytes / samples / 2;
      td_list_for_each(walker, &space.list)
      {
        const alloc_data_t *part = td_list_entry_const(walker, const alloc_data_t, list);
        const uint64_t size = part->end - part->start + 1;
        if(left < size)
        {
          uint64_t at = (part->start + left) / disk->sector_size * disk->sector_size;
          unsigned int len;
          if(at < part->start)
            at = part->start;
          len = part->end - at + 1 < TRIM_SAMPLE_SIZE ? (unsigned int)(part->end - at + 1) : TRIM_SAMPLE_SIZE;
          if(disk->pread(disk, data, len, at) != (int)len)
            unreadable++;
          else if(blank(data, len))
            blanks++;
          break;
        }
        left -= size;
      }
    }
    cJSON_AddBoolToObject(result, "free_known", 1);
    cJSON_AddNumberToObject(result, "free", (double)free_bytes);
    cJSON_AddNumberToObject(result, "samples", samples);
    cJSON_AddNumberToObject(result, "blank", blanks);
    cJSON_AddNumberToObject(result, "unreadable", unreadable);
  }
  free_list_search_space(&space);
  part_free_list(list_part);
  disk->clean(disk);
  return result;
}

/* ---- the worker ------------------------------------------------------------------------ */

static proto_t worker;
/* What the engine sends: the request, then "stop". */
static line_reader_t *control = NULL;
static struct ph_param *scan = NULL;
static unsigned int scan_pass = 0;
static time_t pass_start = 0;

static void finished(const char *result, const char *message, cJSON *details)
{
  cJSON *msg = details != NULL ? details : cJSON_CreateObject();
  cJSON_AddStringToObject(msg, "event", "job_finished");
  cJSON_AddStringToObject(msg, "result", result);
  if(message != NULL)
    cJSON_AddItemToObject(msg, "message", proto_text(message));
  hooks_flush();
  proto_send(&worker, msg);
}

/* The phase a pass is in, from its ui_progress site and PhotoRec's status. */
static const char *phase_of(const char *site, const struct ph_param *params)
{
  if(strcmp(site, "photorec.blocksize") == 0)
    return "blocksize";
  if(strcmp(site, "photorec.bruteforce") == 0)
    return "bruteforce";
  if(strcmp(site, "photorec.unformat") == 0)
    return "unformat";
  if(strcmp(site, "photorec.search") == 0)
    return params->status == STATUS_EXT2_ON_SAVE_EVERYTHING ||
      params->status == STATUS_EXT2_OFF_SAVE_EVERYTHING ? "keep_corrupted" : "main";
  return NULL;
}

/* Files found so far by extension, from PhotoRec's own counts. */
static void add_counts(cJSON *types, const file_stat_t *stats)
{
  unsigned int i;
  if(stats == NULL)
    return;
  for(i = 0; stats[i].file_hint != NULL; i++)
  {
    const char *ext = stats[i].file_hint->extension;
    cJSON *count;
    if(stats[i].recovered == 0)
      continue;
    if(ext == NULL || ext[0] == '\0')
      ext = "unknown";
    count = cJSON_GetObjectItemCaseSensitive(types, ext);
    if(count != NULL)
      cJSON_SetNumberValue(count, count->valuedouble + stats[i].recovered);
    else
      cJSON_AddNumberToObject(types, ext, stats[i].recovered);
  }
}

/* ---- the sector map and the newest files ------------------------------------------------ */

/* The partition in map_cells equal parts. Each part shows the type of file (its extension
   as saved: PhotoRec's riff format saves a .wav or an .avi) with the most bytes saved from
   it; a part the scan doesn't search at all (free space only: in use by the filesystem)
   says so. */
#define MAP_SLOTS 4
#define MAP_TYPES_MAX 256
#define MAP_NOTHING (-1)
#define MAP_NOT_SEARCHED (-2)
#define NEWEST_FILES 5

struct map_cell
{
  int type[MAP_SLOTS];        /* an index into map_types */
  uint64_t bytes[MAP_SLOTS];  /* 0: the slot is free, and so is every one after it */
  int searched;
};

struct saved_file
{
  /* From the destination, e.g. recup_dir.1/f0002048.jpg; as long as PhotoRec's own. */
  char file[sizeof(((const file_recovery_t *)NULL)->filename)];
  uint64_t size;
  int format;
};

static struct map_cell *map = NULL;
static unsigned int map_cells = 0;
static uint64_t map_offset = 0;  /* where the partition starts on the disk */
static uint64_t map_size = 0;
static unsigned int map_shift = 0;  /* keeps size * map_cells inside 64 bits */
static int map_changed = 0;
static char map_types[MAP_TYPES_MAX][16];
static unsigned int map_type_count = 0;
/* Files saved so far by type, an index into map_types: what job_finished's "types" will
   say, while the scan runs. */
static unsigned int saved_counts[MAP_TYPES_MAX];
static struct saved_file newest[NEWEST_FILES];
static unsigned int newest_count = 0;
static int newest_changed = 0;
static const char *saved_under = NULL;

/* List mode (deep_scan's save: "list"): each file PhotoRec finishes is listed in
   found.jsonl in the search folder, with where it lies on the disk, and deleted, so a
   search needs room for one file at a time. recover_found (found.c) saves the files
   the person chooses from the list. */
static FILE *found_list = NULL;
static unsigned int found_count = 0;
static double found_bytes = 0;
static cJSON *found_types = NULL;
static unsigned int found_first = 0;  /* lines found.jsonl had before this scan */
static unsigned int found_replaced = 0;  /* of the lines since, PhotoRec's that rebuilt files replace */

static unsigned int cell_of(const uint64_t offset)
{
  const uint64_t cell = ((offset >> map_shift) * map_cells) / (map_size >> map_shift);
  return cell < map_cells ? (unsigned int)cell : map_cells - 1;
}

/* The first byte of a part: the smallest offset cell_of() puts in it. */
static uint64_t cell_start(const unsigned int cell)
{
  const uint64_t size = map_size >> map_shift;
  return (((uint64_t)cell * size + map_cells - 1) / map_cells) << map_shift;
}

static void cell_add(struct map_cell *cell, const int type, const uint64_t bytes)
{
  unsigned int i;
  unsigned int smallest = 0;
  for(i = 0; i < MAP_SLOTS; i++)
  {
    if(cell->bytes[i] == 0 || cell->type[i] == type)
    {
      cell->type[i] = type;
      cell->bytes[i] += bytes;
      return;
    }
    if(cell->bytes[i] < cell->bytes[smallest])
      smallest = i;
  }
  /* A fifth type in one part: it takes the smallest one's place if it has more. */
  if(bytes > cell->bytes[smallest])
  {
    cell->type[smallest] = type;
    cell->bytes[smallest] = bytes;
  }
}

static int cell_type(const struct map_cell *cell)
{
  unsigned int i;
  int type = cell->searched ? MAP_NOTHING : MAP_NOT_SEARCHED;
  uint64_t most = 0;
  for(i = 0; i < MAP_SLOTS; i++)
  {
    if(cell->bytes[i] > most)
    {
      most = cell->bytes[i];
      type = cell->type[i];
    }
  }
  return type;
}

/* Each part that bytes start to end (inclusive, counted from the start of the disk)
   touch: marks it searched, or adds the bytes in it to type's share. */
static void map_each_cell(uint64_t start, uint64_t end, const int type, const int searched)
{
  unsigned int c;
  unsigned int last;
  if(end < map_offset || start > end)
    return;
  start = start > map_offset ? start - map_offset : 0;
  end -= map_offset;
  if(start >= map_size)
    return;
  if(end >= map_size)
    end = map_size - 1;
  last = cell_of(end);
  for(c = cell_of(start); c <= last; c++)
  {
    const uint64_t first_byte = cell_start(c);
    const uint64_t next = c + 1 < map_cells ? cell_start(c + 1) : map_size;
    const uint64_t from = start > first_byte ? start : first_byte;
    const uint64_t to = end < next - 1 ? end : next - 1;
    if(from > to)
      continue;
    if(searched)
      map[c].searched = 1;
    else
      cell_add(&map[c], type, to - from + 1);
  }
}

static int format_index(const file_recovery_t *file_recovery)
{
  unsigned int i;
  if(file_recovery->file_stat == NULL)
    return -1;
  for(i = 0; array_file_enable[i].file_hint != NULL; i++)
    if(array_file_enable[i].file_hint == file_recovery->file_stat->file_hint)
      return (int)i;
  return -1;
}

/* A saved file's type, as count_saved() counts it: its extension in lower case, or
   "unknown". The index in map_types; -1 once the list is full. */
static int map_type(const char *name)
{
  const char *base = name;
  const char *dot;
  char ext[sizeof(map_types[0])];
  size_t i;
  unsigned int n;
  for(i = 0; name[i] != '\0'; i++)
    if(name[i] == '/' || name[i] == '\\')
      base = name + i + 1;
  dot = strrchr(base, '.');
  if(dot == NULL || dot[1] == '\0' || strlen(dot + 1) >= sizeof(ext))
    strcpy(ext, "unknown");
  else
  {
    for(i = 0; dot[1 + i] != '\0'; i++)
      ext[i] = (char)((dot[1 + i] >= 'A' && dot[1 + i] <= 'Z') ? dot[1 + i] - 'A' + 'a' : dot[1 + i]);
    ext[i] = '\0';
  }
  for(n = 0; n < map_type_count; n++)
    if(strcmp(map_types[n], ext) == 0)
      return (int)n;
  if(map_type_count == MAP_TYPES_MAX)
    return -1;
  strcpy(map_types[map_type_count], ext);
  return (int)map_type_count++;
}

static int exists(const char *path);

static void make_folder(const char *path)
{
#ifdef __MINGW32__
  mkdir(path);
#else
  mkdir(path, 0775);
#endif
}

/* A file's extension in lower case, as count_saved() counts it, or "unknown". */
static void extension_of(const char *name, char *ext, const size_t size)
{
  const char *base = name;
  const char *dot;
  size_t i;
  for(i = 0; name[i] != '\0'; i++)
    if(name[i] == '/' || name[i] == '\\')
      base = name + i + 1;
  dot = strrchr(base, '.');
  if(dot == NULL || dot[1] == '\0' || strlen(dot + 1) >= size)
  {
    snprintf(ext, size, "unknown");
    return;
  }
  for(i = 0; dot[1 + i] != '\0'; i++)
    ext[i] = (char)((dot[1 + i] >= 'A' && dot[1 + i] <= 'Z') ? dot[1 + i] - 'A' + 'a' : dot[1 + i]);
  ext[i] = '\0';
}

/* List mode: one line in found.jsonl for a file PhotoRec has finished, then the file
   goes. Its byte runs are PhotoRec's own record of the blocks it used
   (file_recovery->location, as its DFXML report prints them): the data blocks, in
   order, the last one cut at the file's size. A JPEG's embedded thumbnail, which
   PhotoRec saves beside it as t<name>, is kept as previews/<id>.jpg. */
static void list_found(const file_recovery_t *file_recovery, const char *name)
{
  const char *base = name;
  const struct td_list_head *walker;
  uint64_t left = file_recovery->file_size;
  cJSON *entry = cJSON_CreateObject();
  cJSON *runs;
  cJSON *count;
  char ext[32];
  char *text;
  size_t i;
  const unsigned int id = ++found_count;
  for(i = 0; name[i] != '\0'; i++)
    if(name[i] == '/' || name[i] == '\\')
      base = name + i + 1;
  extension_of(base, ext, sizeof(ext));
  cJSON_AddNumberToObject(entry, "id", id);
  cJSON_AddItemToObject(entry, "name", proto_text(base));
  cJSON_AddItemToObject(entry, "ext", proto_text(ext));
  cJSON_AddNumberToObject(entry, "format", format_index(file_recovery));
  cJSON_AddNumberToObject(entry, "size", (double)file_recovery->file_size);
  if(file_recovery->time != 0 && file_recovery->time != (time_t)-1)
    cJSON_AddNumberToObject(entry, "time", (double)file_recovery->time);
  /* Kept by PhotoRec's "keep partly recovered files": b<name>. */
  if(base[0] == 'b')
    cJSON_AddBoolToObject(entry, "broken", 1);
  runs = cJSON_AddArrayToObject(entry, "runs");
  td_list_for_each(walker, &file_recovery->location.list)
  {
    const alloc_list_t *block = td_list_entry_const(walker, const alloc_list_t, list);
    uint64_t len;
    cJSON *run;
    if(block->data == 0 || left == 0)
      continue;
    len = block->end - block->start + 1;
    if(len > left)
      len = left;
    run = cJSON_CreateArray();
    cJSON_AddItemToArray(run, cJSON_CreateNumber((double)block->start));
    cJSON_AddItemToArray(run, cJSON_CreateNumber((double)len));
    cJSON_AddItemToArray(runs, run);
    left -= len;
  }
  if(left > 0)
    log_warning("%s: PhotoRec's blocks hold %llu bytes fewer than its size\n", base, (long long unsigned)left);
  if(base[0] == 'f' && strcmp(ext, "jpg") == 0)
  {
    char thumb[2048];
    char preview[64];
    snprintf(thumb, sizeof(thumb), "%.*st%s", (int)(base - name), name, base + 1);
    snprintf(preview, sizeof(preview), "previews/%u.jpg", id);
    if(exists(thumb) && rename(thumb, preview) == 0)
      cJSON_AddItemToObject(entry, "preview", proto_text(preview));
  }
  text = cJSON_PrintUnformatted(entry);
  if(text != NULL)
  {
    fputs(text, found_list);
    fputc('\n', found_list);
    fflush(found_list);
    free(text);
  }
  cJSON_Delete(entry);
  found_bytes += (double)file_recovery->file_size;
  count = cJSON_GetObjectItemCaseSensitive(found_types, ext);
  if(count != NULL)
    cJSON_SetNumberValue(count, count->valuedouble + 1);
  else
    cJSON_AddNumberToObject(found_types, ext, 1);
  if(unlink(file_recovery->filename) != 0)
    log_warning("%s: couldn't delete it after listing it: %s\n", base, strerror(errno));
}

/* PhotoRec has kept a file (photorec_set_file_saved_handler). */
static void on_file_saved(const file_recovery_t *file_recovery, const struct ph_param *params)
{
  const char *name = file_recovery->filename;
  const size_t under = saved_under != NULL ? strlen(saved_under) : 0;
  (void)params;
  if(under > 0 && strncmp(name, saved_under, under) == 0)
  {
    name += under;
    while(*name == '/' || *name == '\\')
      name++;
  }
  memmove(&newest[1], &newest[0], sizeof(newest[0]) * (NEWEST_FILES - 1));
  snprintf(newest[0].file, sizeof(newest[0].file), "%s", name);
  newest[0].size = file_recovery->file_size;
  newest[0].format = format_index(file_recovery);
  if(newest_count < NEWEST_FILES)
    newest_count++;
  newest_changed = 1;
  {
    const int type = map_type(name);
    const struct td_list_head *walker;
    if(type >= 0)
    {
      saved_counts[type]++;
      if(map != NULL)
      {
        td_list_for_each(walker, &file_recovery->location.list)
        {
          const alloc_list_t *block = td_list_entry_const(walker, const alloc_list_t, list);
          if(block->data > 0)
            map_each_cell(block->start, block->end, type, 0);
        }
        map_changed = 1;
      }
    }
  }
  if(found_list != NULL)
    list_found(file_recovery, name);
}

/* Before the scan: the parts and what the scan will search. */
static void map_start(const cJSON *request, const partition_t *partition,
    const alloc_data_t *list_search_space, const char *destination)
{
  const cJSON *cells = cJSON_GetObjectItemCaseSensitive(request, "map_cells");
  saved_under = destination;
  newest_count = 0;
  newest_changed = 0;
  map_type_count = 0;
  memset(saved_counts, 0, sizeof(saved_counts));
  map_cells = cJSON_IsNumber(cells) ? (unsigned int)cells->valueint : 0;
  map_offset = partition->part_offset;
  map_size = partition->part_size;
  for(map_shift = 0; (map_size >> map_shift) > UINT64_MAX / MAP_CELLS_MAX; map_shift++)
    ;
  map = map_cells > 0 && (map_size >> map_shift) > 0 ? calloc(map_cells, sizeof(*map)) : NULL;
  if(map == NULL)
  {
    map_cells = 0;
    return;
  }
  {
    const struct td_list_head *walker;
    td_list_for_each(walker, &list_search_space->list)
    {
      const alloc_data_t *space = td_list_entry_const(walker, const alloc_data_t, list);
      map_each_cell(space->start, space->end, MAP_NOTHING, 1);
    }
  }
  /* The first progress shows the parts the scan won't search. */
  map_changed = 1;
}

static void map_end(void)
{
  free(map);
  map = NULL;
  map_cells = 0;
  saved_under = NULL;
}

/* The map and the types its numbers stand for, as "map" and "map_types". */
static void add_map(cJSON *msg)
{
  cJSON *cells = cJSON_CreateArray();
  cJSON *types = cJSON_CreateArray();
  unsigned int i;
  for(i = 0; i < map_cells; i++)
    cJSON_AddItemToArray(cells, cJSON_CreateNumber(cell_type(&map[i])));
  for(i = 0; i < map_type_count; i++)
    cJSON_AddItemToArray(types, cJSON_CreateString(map_types[i]));
  cJSON_AddItemToObject(msg, "map", cells);
  cJSON_AddItemToObject(msg, "map_types", types);
}

/* Files saved so far by type, as "saved": {"jpg": 12, "wav": 1}. */
static cJSON *saved_json(void)
{
  cJSON *counts = cJSON_CreateObject();
  unsigned int i;
  for(i = 0; i < map_type_count; i++)
    if(saved_counts[i] > 0)
      cJSON_AddNumberToObject(counts, map_types[i], saved_counts[i]);
  return counts;
}

static cJSON *newest_json(void)
{
  cJSON *files = cJSON_CreateArray();
  unsigned int i;
  for(i = 0; i < newest_count; i++)
  {
    cJSON *f = cJSON_CreateObject();
    cJSON_AddItemToObject(f, "file", proto_text(newest[i].file));
    cJSON_AddNumberToObject(f, "size", (double)newest[i].size);
    if(newest[i].format >= 0)
      cJSON_AddNumberToObject(f, "format", newest[i].format);
    else
      cJSON_AddNullToObject(f, "format");
    cJSON_AddItemToArray(files, f);
  }
  return files;
}

static void on_progress(const char *site, uint64_t done, uint64_t total)
{
  const struct ph_param *params = scan;
  const time_t now = time(NULL);
  const char *phase;
  cJSON *msg;
  if(params == NULL || (phase = phase_of(site, params)) == NULL)
    return;
  if(params->pass != scan_pass || pass_start == 0)
  {
    scan_pass = params->pass;
    pass_start = now;
  }
  msg = cJSON_CreateObject();
  cJSON_AddStringToObject(msg, "event", "job_progress");
  cJSON_AddStringToObject(msg, "phase", phase);
  cJSON_AddNumberToObject(msg, "pass", params->pass);
  cJSON_AddNumberToObject(msg, "done", (double)done);
  cJSON_AddNumberToObject(msg, "total", (double)total);
  cJSON_AddNumberToObject(msg, "files", params->file_nbr);
  cJSON_AddNumberToObject(msg, "elapsed", (double)(now - params->real_start_time));
  /* Brute force goes back and forth, so only the passes that read straight
     through get an estimate. */
  if(done > 0 && done <= total && now > pass_start && strcmp(phase, "bruteforce") != 0)
    cJSON_AddNumberToObject(msg, "eta", (double)((total - done) * (double)(now - pass_start) / done));
  add_counts(cJSON_AddObjectToObject(msg, "types"), params->file_stats);
  /* Only when they have changed: the app keeps the last ones it was sent. */
  if(map != NULL && map_changed)
  {
    add_map(msg);
    map_changed = 0;
  }
  if(newest_changed)
  {
    cJSON_AddItemToObject(msg, "newest", newest_json());
    cJSON_AddItemToObject(msg, "saved", saved_json());
    newest_changed = 0;
  }
  hooks_flush();
  proto_send(&worker, msg);
}

static void watch_for_stop(void *arg)
{
  char *line;
  (void)arg;
  while((line = line_reader_next(control)) != NULL)
  {
    const int stop = strcmp(line, "stop") == 0;
    free(line);
    if(stop)
      break;
  }
  /* Stop, or the engine has gone: either way the scan ends and saves its session. What
     a stopped scan hasn't searched yet isn't leftover data. */
  hooks_set_answer("photorec.leftover", 0);
  __atomic_store_n(&need_to_stop, 1, __ATOMIC_SEQ_CST);
}

static int exists(const char *path)
{
  struct stat st;
  return stat(path, &st) == 0;
}

/* The folder number PhotoRec will start at: photorec_mkdir takes the first free one. */
static unsigned int first_free_folder(const char *recup_dir)
{
  unsigned int n;
  for(n = 1; n < 100000; n++)
  {
    char path[4200];
    snprintf(path, sizeof(path), "%s.%u", recup_dir, n);
    if(!exists(path))
      return n;
  }
  return n;
}

/* What the scan saved: files and bytes by extension, read from the folders
   themselves, so it counts what is really there (PhotoRec renames some files, e.g.
   a zip that is really a docx). */
static void count_saved(const char *recup_dir, unsigned int first, unsigned int last, cJSON *msg)
{
  cJSON *types = cJSON_CreateObject();
  double files = 0;
  double bytes = 0;
  unsigned int n;
  for(n = first; n <= last; n++)
  {
    char folder[4200];
    DIR *dir;
    const struct dirent *entry;
    snprintf(folder, sizeof(folder), "%s.%u", recup_dir, n);
    dir = opendir(folder);
    if(dir == NULL)
      continue;
    while((entry = readdir(dir)) != NULL)
    {
      char path[8400];
      char ext[32];
      const char *dot;
      size_t i;
      struct stat st;
      cJSON *count;
      if(entry->d_name[0] == '.' || strcmp(entry->d_name, "report.xml") == 0)
        continue;
      snprintf(path, sizeof(path), "%s/%s", folder, entry->d_name);
      if(stat(path, &st) != 0 || !S_ISREG(st.st_mode))
        continue;
      files++;
      bytes += (double)st.st_size;
      dot = strrchr(entry->d_name, '.');
      if(dot == NULL || dot[1] == '\0' || strlen(dot + 1) >= sizeof(ext))
        strcpy(ext, "unknown");
      else
      {
        for(i = 0; dot[1 + i] != '\0'; i++)
          ext[i] = (char)((dot[1 + i] >= 'A' && dot[1 + i] <= 'Z') ? dot[1 + i] - 'A' + 'a' : dot[1 + i]);
        ext[i] = '\0';
      }
      count = cJSON_GetObjectItemCaseSensitive(types, ext);
      if(count != NULL)
        cJSON_SetNumberValue(count, count->valuedouble + 1);
      else
        cJSON_AddNumberToObject(types, ext, 1);
    }
    closedir(dir);
  }
  cJSON_AddNumberToObject(msg, "files", files);
  cJSON_AddNumberToObject(msg, "bytes", bytes);
  cJSON_AddItemToObject(msg, "types", types);
}

/* After a list-mode scan: the recup_dir folders PhotoRec made hold only the
   thumbnails of JPEGs it didn't keep and its report (found.jsonl says the same), so
   they go. Anything else is left, and logged. */
static void tidy_search_folder(const char *recup_dir, unsigned int first, unsigned int last)
{
  unsigned int n;
  for(n = first; n <= last; n++)
  {
    char folder[4200];
    DIR *dir;
    const struct dirent *entry;
    snprintf(folder, sizeof(folder), "%s.%u", recup_dir, n);
    dir = opendir(folder);
    if(dir == NULL)
      continue;
    while((entry = readdir(dir)) != NULL)
    {
      char path[8400];
      if(entry->d_name[0] == '.')
        continue;
      snprintf(path, sizeof(path), "%s/%s", folder, entry->d_name);
      if(entry->d_name[0] == 't' || strcmp(entry->d_name, "report.xml") == 0)
        unlink(path);
      else
        log_warning("%s was saved but not listed\n", path);
    }
    closedir(dir);
    rmdir(folder);
  }
}

/* ---- expert settings and carrying on ------------------------------------------------------ */

/* region: {"start": sector, "size": bytes}, searched as if it were a partition (PhotoRec's
   hidden A key). NULL when it isn't on the drive. */
static partition_t *make_region(const disk_t *disk, const cJSON *region)
{
  const uint64_t start = (uint64_t)cJSON_GetObjectItemCaseSensitive(region, "start")->valuedouble * disk->sector_size;
  const uint64_t size = (uint64_t)cJSON_GetObjectItemCaseSensitive(region, "size")->valuedouble /
    disk->sector_size * disk->sector_size;
  partition_t *part;
  if(size == 0 || start >= disk->disk_size || size > disk->disk_size - start)
    return NULL;
  part = partition_new(disk->arch);
  part->part_offset = start;
  part->part_size = size;
  part->upart_type = UP_UNK;
  part->order = NO_ORDER;
  return part;
}

/* A block size chosen by hand, with its offset: the search starts at the first byte at
   that offset, and PhotoRec lines up every other part of the search on the same blocks
   (update_blocksize), as it does after its expert menu. */
static void start_at_offset(alloc_data_t *space, const unsigned int blocksize, const uint64_t offset)
{
  while(!td_list_empty(&space->list))
  {
    alloc_data_t *first = td_list_first_entry(&space->list, alloc_data_t, list);
    const uint64_t aligned = first->start + (offset % blocksize + blocksize - first->start % blocksize) % blocksize;
    if(aligned <= first->end)
    {
      first->start = aligned;
      return;
    }
    td_list_del(&first->list);
    free(first);
  }
}

/* Carrying on: what PhotoRec saved in folder's photorec.ses (sessionp.c) when the search
   stopped, and every few minutes before: the space still to search, now in bytes, the
   block size it had found, and the pass it had reached ("status=..." for photorec()).
   The drive must be the one the session names, unless drive.json beside it already
   said so. Returns what's wrong, or NULL. */
static const char *load_session(const char *folder, const char *destination, const disk_t *disk,
    const partition_t *partition, const int drive_known, alloc_data_t *space,
    unsigned int *blocksize, char *status, const size_t status_size)
{
  char *device = NULL;
  char *cmd = NULL;
  const char *problem = NULL;
  struct td_list_head *walker;
  if(chdir(folder) != 0)
    return "Salvor can't open the folder of the search to carry on.";
  /* session_load writes an empty session where there is none. */
  if(!exists("photorec.ses"))
    problem = "There's no stopped search to carry on in that folder.";
  else
    session_load(&device, &cmd, space);
  if(chdir(destination) != 0 && problem == NULL)
    problem = "Salvor can't save files in the destination folder.";
  if(problem == NULL && (device == NULL || cmd == NULL || td_list_empty(&space->list)))
    problem = "The notes of the stopped search (photorec.ses) are empty or damaged. Start a new search.";
  if(problem == NULL && !drive_known && strcmp(device, disk->device) != 0)
    problem = "That stopped search was of another drive.";
  if(problem == NULL)
  {
    td_list_for_each(walker, &space->list)
    {
      alloc_data_t *part = td_list_entry(walker, alloc_data_t, list);
      part->start *= disk->sector_size;
      part->end = part->end * disk->sector_size + disk->sector_size - 1;
      if(part->start < partition->part_offset || part->end >= partition->part_offset + partition->part_size)
        problem = "That stopped search was of another part of the drive.";
    }
  }
  if(problem == NULL)
  {
    const char *b = strstr(cmd, "blocksize,");
    const char *st = strstr(cmd, "status=");
    size_t len = 0;
    *blocksize = b != NULL ? (unsigned int)strtoul(b + strlen("blocksize,"), NULL, 10) : 0;
    if(st != NULL)
      while(st[len] != '\0' && st[len] != ',')
        len++;
    snprintf(status, status_size, "%.*s", (int)len, st != NULL ? st : "");
    log_info("Carrying on: %s %s\n", device, cmd);
  }
  free(device);
  free(cmd);
  if(problem != NULL)
    free_list_search_space(space);
  return problem;
}

static void set_env(const char *name, const char *value)
{
#ifdef __MINGW32__
  char text[4200];
  snprintf(text, sizeof(text), "%s=%s", name, value != NULL ? value : "");
  _putenv(text);
#else
  if(value != NULL)
    setenv(name, value, 1);
  else
    unsetenv(name);
#endif
}

/* PhotoRec's "own custom signatures" (file_sig.c) come from the request only, never
   from root's or anyone's .photorec.sig: they go into a folder of their own in the
   destination, which PhotoRec is told is home. */
#define SIG_FOLDER ".salvor-signatures"
#ifdef __MINGW32__
#define SIG_FILE SIG_FOLDER "\\photorec.sig"
#else
#define SIG_FILE SIG_FOLDER "/.photorec.sig"
#endif

static int use_signatures(const char *text, const char *destination)
{
  char home[4200];
  FILE *f;
  set_env("HOME", NULL);
  set_env("USERPROFILE", NULL);
  set_env("HOMEPATH", NULL);
  if(text == NULL)
    return 0;
  snprintf(home, sizeof(home), "%s/%s", destination, SIG_FOLDER);
  make_folder(SIG_FOLDER);
#ifdef __MINGW32__
  set_env("USERPROFILE", home);
#else
  set_env("HOME", home);
#endif
  f = fopen(SIG_FILE, "wb");
  if(f == NULL)
    return -1;
  fputs(text, f);
  return fclose(f);
}

static void drop_signatures(void)
{
  remove(SIG_FILE);
  rmdir(SIG_FOLDER);
}

/* From PhotoRec's own list for the disk (its partitions, then the whole disk): the
   one the app chose, by where it starts and its size, or the whole disk. A drive
   with a filesystem and no partition table has both at the same place; a chosen
   partition is then the filesystem, so that "free space only" can read it. */
static partition_t *pick_partition(disk_t *disk, list_part_t *list_part, partition_t *whole,
    const cJSON *wanted)
{
  const list_part_t *element;
  partition_t *found = NULL;
  if(!cJSON_IsObject(wanted))
    return whole;
  {
    const uint64_t start = (uint64_t)cJSON_GetObjectItemCaseSensitive(wanted, "start")->valuedouble;
    const uint64_t size = (uint64_t)cJSON_GetObjectItemCaseSensitive(wanted, "size")->valuedouble;
    for(element = list_part; element != NULL; element = element->next)
    {
      partition_t *part = element->part;
      if(part->part_offset != start * disk->sector_size || part->part_size != size)
        continue;
      if(found == NULL || (found == whole && part->upart_type != UP_UNK))
        found = part;
    }
  }
  return found;
}

/* ---- Rebuild (deep_scan's rebuild: true, in list mode) ------------------------------------
   After PhotoRec's pass, Matroska videos and JPEG photos in pieces are put back together
   (rebuild.c, rebuild_jpeg.c, docs/research/rebuild-fragmented-files.md) and listed in
   found.jsonl like PhotoRec's files. A rebuilt video's new header is kept in
   rebuilt/<id>.head and written first when it is saved; its runs follow. A rebuilt file
   that starts where a file PhotoRec listed starts takes that one's place ("replaces"):
   PhotoRec's has only the first piece, and whatever followed it on the disk. */

/* A file PhotoRec listed: where it starts on the disk. */
typedef struct
{
  uint64_t start;
  unsigned int id;
  double size;
  int format;
  char ext[16];
} listed_t;

typedef struct
{
  disk_t *disk;
  time_t start;
  time_t sent;
  const char *phase;
  int mkv_format;
  int jpg_format;
  int zip_format;
  int pdf_format;
  int mov_format;
  int riff_format;
  int png_format;
  int ogg_format;
  int flac_format;
  int mp3_format;
  int ts_format;
  int m2ts_format;
  int gz_format;
  int sqlite_format;
  int sevenz_format;
  int rar_format;
  listed_t *listed;          /* by start */
  size_t listed_count;
  unsigned int replaced;     /* PhotoRec's files a rebuilt one took the place of */
  unsigned int left_out;     /* photos joined to nothing that PhotoRec had listed already */
} rebuild_ctx_t;

static int by_listed_start(const void *a, const void *b)
{
  const listed_t *x = (const listed_t *)a;
  const listed_t *y = (const listed_t *)b;
  return x->start < y->start ? -1 : x->start > y->start;
}

/* The files PhotoRec listed in found.jsonl (this search's and, when it carried on from
   another, that one's), by where they start. */
static void read_listed(rebuild_ctx_t *rc)
{
  FILE *f = fopen("found.jsonl", "r");
  char *line;
  size_t have = 0;
  if(f == NULL)
    return;
  while((line = found_read_line(f)) != NULL)
  {
    cJSON *entry = cJSON_Parse(line);
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(entry, "id");
    const cJSON *runs = cJSON_GetObjectItemCaseSensitive(entry, "runs");
    const cJSON *first = cJSON_GetArrayItem(runs, 0);
    const cJSON *ext = cJSON_GetObjectItemCaseSensitive(entry, "ext");
    if(cJSON_IsNumber(id) && cJSON_IsArray(first) && cJSON_IsNumber(cJSON_GetArrayItem(first, 0))
        && cJSON_GetObjectItemCaseSensitive(entry, "rebuilt") == NULL)
    {
      if(rc->listed_count == have)
      {
        const size_t more = have ? have * 2 : 1024;
        listed_t *v = realloc(rc->listed, more * sizeof(*v));
        if(v == NULL)
        {
          cJSON_Delete(entry);
          free(line);
          break;
        }
        rc->listed = v;
        have = more;
      }
      rc->listed[rc->listed_count].start = (uint64_t)cJSON_GetArrayItem(first, 0)->valuedouble;
      rc->listed[rc->listed_count].id = (unsigned int)id->valuedouble;
      rc->listed[rc->listed_count].size = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(entry, "size"));
      rc->listed[rc->listed_count].format = (int)cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(entry, "format"));
      snprintf(rc->listed[rc->listed_count].ext, sizeof(rc->listed[0].ext), "%s",
          cJSON_IsString(ext) ? ext->valuestring : "");
      rc->listed_count++;
    }
    cJSON_Delete(entry);
    free(line);
  }
  fclose(f);
  if(rc->listed_count > 0)
    qsort(rc->listed, rc->listed_count, sizeof(*rc->listed), by_listed_start);
}

static const listed_t *listed_at(const rebuild_ctx_t *rc, const uint64_t start)
{
  const listed_t key = { .start = start };
  if(rc->listed_count == 0)
    return NULL;
  return bsearch(&key, rc->listed, rc->listed_count, sizeof(*rc->listed), by_listed_start);
}

/* When a photo was taken, from the Exif block in its header at offset, or 0. */
static time_t photo_time(disk_t *disk, const uint64_t offset)
{
  enum { LOOK = 1 << 16 };
  unsigned char *buf = malloc(LOOK);
  time_t when = 0;
  int n;
  unsigned int i = 2;
  if(buf == NULL)
    return 0;
  n = disk->pread(disk, buf, LOOK, offset);
  while(n > 0 && i + 4 <= (unsigned int)n && buf[i] == 0xFF && buf[i + 1] != 0xDA)
  {
    const unsigned int len = (unsigned int)buf[i + 2] << 8 | buf[i + 3];
    if(buf[i + 1] == 0xE1 && len >= 16 && i + 10 < (unsigned int)n && memcmp(&buf[i + 4], "Exif\0\0", 6) == 0)
    {
      const unsigned int end = i + 2 + len < (unsigned int)n ? i + 2 + len : (unsigned int)n;
      when = get_date_from_tiff_header(&buf[i + 10], end - (i + 10));
      break;
    }
    if(len < 2)
      break;
    i += 2 + len;
  }
  free(buf);
  return when;
}

static int disk_read(void *source, void *buffer, unsigned int n, uint64_t offset)
{
  disk_t *disk = (disk_t *)source;
  return disk->pread(disk, buffer, n, offset);
}

static int rebuild_stop(void *ctx)
{
  (void)ctx;
  return __atomic_load_n(&need_to_stop, __ATOMIC_SEQ_CST) != 0;
}

static void rebuild_progress(void *ctx, const char *phase, uint64_t done, uint64_t total)
{
  rebuild_ctx_t *rc = (rebuild_ctx_t *)ctx;
  const time_t now = time(NULL);
  cJSON *msg;
  if(now == rc->sent && rc->phase != NULL && strcmp(rc->phase, phase) == 0)
    return;
  if(rc->phase == NULL || strcmp(rc->phase, phase) != 0)
    rc->start = now;
  rc->sent = now;
  rc->phase = phase;
  msg = cJSON_CreateObject();
  cJSON_AddStringToObject(msg, "event", "job_progress");
  cJSON_AddStringToObject(msg, "phase", phase);
  cJSON_AddNumberToObject(msg, "done", (double)done);
  cJSON_AddNumberToObject(msg, "total", (double)total);
  cJSON_AddNumberToObject(msg, "files", found_count - found_first - found_replaced);
  cJSON_AddNumberToObject(msg, "elapsed", (double)(now - rc->start));
  if(done > 0 && done <= total && now > rc->start)
    cJSON_AddNumberToObject(msg, "eta", (double)((total - done) * (double)(now - rc->start) / done));
  /* What the search has listed so far, as PhotoRec's own progress gives it. */
  if(found_types != NULL)
    cJSON_AddItemToObject(msg, "types", cJSON_Duplicate(found_types, 1));
  hooks_flush();
  proto_send(&worker, msg);
}

/* Bytes a rebuilt file needs that aren't on the disk (a video's new header, a document's
   new table of contents), kept as rebuilt/<id>.<kind> in the search folder; name gets
   its path, or "" when there are none. 0 when they couldn't be written. */
static int keep_extra(const unsigned int id, const char *kind, const unsigned char *bytes, const size_t size,
    char *name, const size_t name_size)
{
  FILE *f;
  name[0] = '\0';
  if(size == 0)
    return 1;
  snprintf(name, name_size, "rebuilt/%u.%s", id, kind);
  f = fopen(name, "wb");
  if(f == NULL || fwrite(bytes, 1, size, f) != size)
  {
    log_warning("Rebuild: couldn't write %s: %s\n", name, strerror(errno));
    if(f != NULL)
    {
      fclose(f);
      remove(name);
    }
    name[0] = '\0';
    return 0;
  }
  if(fclose(f) != 0)
  {
    remove(name);
    name[0] = '\0';
    return 0;
  }
  return 1;
}

/* The size of the file PhotoRec listed that starts at offset (at least 1), or 0. */
static uint64_t rebuild_listed(void *ctx, uint64_t offset)
{
  const listed_t *l = listed_at((const rebuild_ctx_t *)ctx, offset);
  if(l == NULL)
    return 0;
  return l->size >= 1 ? (uint64_t)l->size : 1;
}

static void rebuild_file(void *ctx, const rebuild_file_t *file)
{
  rebuild_ctx_t *rc = (rebuild_ctx_t *)ctx;
  const unsigned int id = found_count + 1;
  const int photo = strcmp(file->ext, "jpg") == 0;
  const int pdf = strcmp(file->ext, "pdf") == 0;
  const int avi = strcmp(file->ext, "avi") == 0;
  const int movie = avi || strcmp(file->ext, "mp4") == 0 || strcmp(file->ext, "mov") == 0
    || strcmp(file->ext, "3gp") == 0 || strcmp(file->ext, "3g2") == 0;
  const int png = strcmp(file->ext, "png") == 0;
  const int ogg = strcmp(file->ext, "ogg") == 0 || strcmp(file->ext, "opus") == 0 || strcmp(file->ext, "ogv") == 0;
  const int flac = strcmp(file->ext, "flac") == 0;
  const int mp3 = strcmp(file->ext, "mp3") == 0;
  const int sound = ogg || flac || mp3;
  /* transport streams: 192-byte packets are .m2ts or .tod */
  const int m2ts = strcmp(file->ext, "m2ts") == 0 || strcmp(file->ext, "tod") == 0;
  const int ts = m2ts || strcmp(file->ext, "ts") == 0 || strcmp(file->ext, "m2t") == 0;
  const int archive = strcmp(file->ext, "gz") == 0 || strcmp(file->ext, "tar.gz") == 0
    || strcmp(file->ext, "xml.gz") == 0;
  const int database = strcmp(file->ext, "sqlite") == 0;
  const int sevenz = strcmp(file->ext, "7z") == 0;
  const int rar = strcmp(file->ext, "rar") == 0;
  const int document = file->parts > 0 && !pdf && !movie && !png && !sound && !ts && !archive && !database && !sevenz
    && !rar;
  const listed_t *listed = listed_at(rc, file->first_offset);
  /* a gzip file PhotoRec named after what it unpacks to (a GnuCash book, an Ableton Live
     set, a BAM file...) keeps that name; a tar archive is .tar.gz whichever tar wrote it */
  const char *ext = archive && listed != NULL && listed->format == rc->gz_format && strcmp(file->ext, "tar.gz") != 0
    && listed->ext[0] != '\0' && strcmp(listed->ext, "gz") != 0 && strcmp(listed->ext, "unknown") != 0
    ? listed->ext : file->ext;
  time_t when = file->time;
  cJSON *entry;
  cJSON *runs;
  cJSON *info;
  cJSON *count;
  char head[64];
  char tail[64];
  char name[64];
  char *text;
  unsigned int i;
  /* A photo joined to nothing is only what PhotoRec has listed already, if it has. */
  if(photo && file->likely == 0 && listed != NULL)
  {
    rc->left_out++;
    return;
  }
  if(!keep_extra(id, "head", file->head, file->head_size, head, sizeof(head))
      || !keep_extra(id, "tail", file->tail, file->tail_size, tail, sizeof(tail)))
  {
    if(head[0] != '\0')
      remove(head);
    return;
  }
  if(photo && when == 0)
    when = photo_time(rc->disk, file->first_offset);
  found_count = id;
  /* PhotoRec's way of naming what it finds, from the sector the file starts at. */
  snprintf(name, sizeof(name), "r%llu.%s", (long long unsigned)(file->first_offset / rc->disk->sector_size), ext);
  entry = cJSON_CreateObject();
  cJSON_AddNumberToObject(entry, "id", id);
  cJSON_AddStringToObject(entry, "name", name);
  cJSON_AddStringToObject(entry, "ext", ext);
  cJSON_AddNumberToObject(entry, "format",
      photo ? rc->jpg_format : pdf ? rc->pdf_format : avi ? rc->riff_format : movie ? rc->mov_format
      : png ? rc->png_format : ogg ? rc->ogg_format : flac ? rc->flac_format : mp3 ? rc->mp3_format
      : m2ts ? rc->m2ts_format : ts ? rc->ts_format : archive ? rc->gz_format : database ? rc->sqlite_format
      : sevenz ? rc->sevenz_format : rar ? rc->rar_format : document ? rc->zip_format : rc->mkv_format);
  cJSON_AddNumberToObject(entry, "size", (double)file->size);
  if(when > 0)
    cJSON_AddNumberToObject(entry, "time", (double)when);
  if(head[0] != '\0')
    cJSON_AddStringToObject(entry, "head", head);
  if(tail[0] != '\0')
    cJSON_AddStringToObject(entry, "tail", tail);
  if(listed != NULL)
    cJSON_AddNumberToObject(entry, "replaces", listed->id);
  runs = cJSON_AddArrayToObject(entry, "runs");
  for(i = 0; i < file->piece_count; i++)
  {
    /* a blank: [-1, length], written as spaces */
    cJSON *run = cJSON_CreateArray();
    cJSON_AddItemToArray(run, cJSON_CreateNumber(file->pieces[i].offset == REBUILD_BLANK ? -1.0
          : (double)file->pieces[i].offset));
    cJSON_AddItemToArray(run, cJSON_CreateNumber((double)file->pieces[i].length));
    cJSON_AddItemToArray(runs, run);
  }
  info = cJSON_AddObjectToObject(entry, "rebuilt");
  cJSON_AddStringToObject(info, "header", file->header);
  {
    /* pieces on the disk: blanks aren't */
    unsigned int pieces = 0;
    for(i = 0; i < file->piece_count; i++)
      if(file->pieces[i].offset != REBUILD_BLANK)
        pieces++;
    cJSON_AddNumberToObject(info, "pieces", pieces);
  }
  cJSON_AddNumberToObject(info, "proven", file->proven);
  cJSON_AddNumberToObject(info, "likely", file->likely);
  if(photo || png)
    cJSON_AddNumberToObject(info, "picture", file->picture);
  else if(sound || ts)
  {
    /* (a recording runs "to its end" when it stops inside a block, not cut off at one) */
    cJSON_AddNumberToObject(info, "start", file->start);
    cJSON_AddNumberToObject(info, "end", file->end);
    if(file->duration > 0)
      cJSON_AddNumberToObject(info, "duration", file->duration);
    cJSON_AddBoolToObject(info, "to_end", file->picture >= 1.0);
    if(file->gaps > 0)
      cJSON_AddNumberToObject(info, "gaps", file->gaps);
  }
  else if(archive)
    cJSON_AddBoolToObject(info, "to_end", file->picture >= 1.0);
  else if(sevenz)
  {
    /* every file in it checked by its CRC-32, and how many were */
    uint64_t blank = 0;
    for(i = 0; i < file->piece_count; i++)
      if(file->pieces[i].offset == REBUILD_BLANK)
        blank += file->pieces[i].length;
    cJSON_AddBoolToObject(info, "to_end", file->picture >= 1.0);
    cJSON_AddNumberToObject(info, "entries", file->parts);
    cJSON_AddNumberToObject(info, "entries_total", file->parts_total);
    if(blank > 0)
      cJSON_AddNumberToObject(info, "blank", (double)blank);
  }
  else if(rar)
  {
    /* the files it keeps, and how many it had when it runs to its end (a RAR archive
       says nowhere how many files it holds) */
    cJSON_AddBoolToObject(info, "to_end", file->picture >= 1.0);
    cJSON_AddNumberToObject(info, "entries", file->parts);
    if(file->picture >= 1.0)
      cJSON_AddNumberToObject(info, "entries_total", file->parts_total);
    /* of those, files nothing could check (the last part of one split over volumes, one
       with only a BLAKE2 hash, an encrypted one): kept as they lie */
    cJSON_AddNumberToObject(info, "unchecked", file->unchecked);
  }
  else if(pdf || movie || database)
  {
    uint64_t blank = 0;
    for(i = 0; i < file->piece_count; i++)
      if(file->pieces[i].offset == REBUILD_BLANK)
        blank += file->pieces[i].length;
    cJSON_AddNumberToObject(info, pdf ? "objects" : movie ? "frames" : "pages", file->parts);
    cJSON_AddNumberToObject(info, pdf ? "objects_total" : movie ? "frames_total" : "pages_total", file->parts_total);
    if(blank > 0)
      cJSON_AddNumberToObject(info, "blank", (double)blank);
    /* a database whose pages all agree: each what the page naming it says, every page
       named, each index as long as its table */
    if(database)
      cJSON_AddBoolToObject(info, "consistent", file->picture >= 1.0);
  }
  else if(document)
  {
    cJSON_AddNumberToObject(info, "entries", file->parts);
    if(file->parts_total > 0)
      cJSON_AddNumberToObject(info, "entries_total", file->parts_total);
  }
  else
  {
    cJSON_AddNumberToObject(info, "start", file->start);
    cJSON_AddNumberToObject(info, "end", file->end);
    if(file->duration > 0)
      cJSON_AddNumberToObject(info, "duration", file->duration);
  }
  text = cJSON_PrintUnformatted(entry);
  if(text != NULL)
  {
    fputs(text, found_list);
    fputc('\n', found_list);
    fflush(found_list);
    free(text);
  }
  cJSON_Delete(entry);
  found_bytes += (double)file->size;
  count = cJSON_GetObjectItemCaseSensitive(found_types, ext);
  if(count != NULL)
    cJSON_SetNumberValue(count, count->valuedouble + 1);
  else
    cJSON_AddNumberToObject(found_types, ext, 1);
  if(listed != NULL)
  {
    /* the one it replaces isn't counted any more */
    rc->replaced++;
    found_replaced++;
    found_bytes -= listed->size;
    count = cJSON_GetObjectItemCaseSensitive(found_types, listed->ext);
    if(count != NULL && count->valuedouble >= 1)
      cJSON_SetNumberValue(count, count->valuedouble - 1);
  }
}

static int format_named(const char *ext)
{
  int i;
  for(i = 0; array_file_enable[i].file_hint != NULL; i++)
    if(strcmp(array_file_enable[i].file_hint->extension, ext) == 0)
      return i;
  return -1;
}

/* The space the scan searched, read again for pieces of the videos and photos it looked
   for. Its blocks are the filesystem's when PhotoRec can read its free space (every free
   range starts on one), else PhotoRec's own block size counted from the partition's
   start. */
static cJSON *rebuild_found(const cJSON *request, disk_t *disk, partition_t *partition,
    const struct ph_param *params, int *stopped)
{
  const cJSON *refs = cJSON_GetObjectItemCaseSensitive(request, "references");
  alloc_data_t free_space = { .list = TD_LIST_HEAD_INIT(free_space.list) };
  alloc_data_t whole = { .list = TD_LIST_HEAD_INIT(whole.list) };
  const alloc_data_t *space;
  const struct td_list_head *walker;
  rebuild_range_t *ranges;
  const char **references = NULL;
  rebuild_results_t results;
  const rebuild_stats_t *stats = &results.videos;
  const rebuild_jpeg_stats_t *photos = &results.photos;
  const rebuild_zip_stats_t *docs = &results.documents;
  const rebuild_pdf_stats_t *pdfs = &results.pdfs;
  const rebuild_movie_stats_t *movies = &results.movies;
  const rebuild_chain_stats_t *pngs = &results.pngs;
  const rebuild_chain_stats_t *sounds = &results.sounds;
  const rebuild_chain_stats_t *recordings = &results.recordings;
  const rebuild_chain_stats_t *archives = &results.archives;
  const rebuild_chain_stats_t *databases = &results.databases;
  const rebuild_chain_stats_t *sevenz = &results.sevenz;
  const rebuild_chain_stats_t *rars = &results.rars;
  rebuild_ctx_t rc;
  rebuild_out_t out;
  unsigned int formats = 0;
  unsigned int count = 0;
  unsigned int fs_block;
  unsigned int block;
  uint64_t origin = partition->part_offset;
  unsigned int photo_block = 0;
  cJSON *result;
  int failed;
  unsigned int i;
  init_search_space(&free_space, disk, partition);
  fs_block = remove_used_space(disk, partition, &free_space);
  if(fs_block > 0)
  {
    block = fs_block;
    if(!td_list_empty(&free_space.list))
      origin = td_list_first_entry(&free_space.list, alloc_data_t, list)->start;
  }
  else
  {
    /* Not PhotoRec's own guess: from a few files it can come out larger than the
       blocks really are, and joins would be looked for in the wrong places. */
    const cJSON *chosen = cJSON_GetObjectItemCaseSensitive(request, "blocksize");
    const cJSON *offset = cJSON_GetObjectItemCaseSensitive(request, "block_offset");
    block = cJSON_IsNumber(chosen) ? (unsigned int)chosen->valuedouble : disk->sector_size;
    if(cJSON_IsNumber(offset))
      origin += (uint64_t)offset->valuedouble;
    /* A photo is judged a block at a time, and a sector holds too little of one. Its
       pieces lie at the drive's blocks: PhotoRec's guess of them is used for photos, up
       to 4 KiB (a multiple of it is the size of nearly every filesystem's blocks). The
       guess can be too big when it was made from few files, never too small. */
    if(!cJSON_IsNumber(chosen) && params->blocksize > block)
      photo_block = params->blocksize < 4096 ? params->blocksize : 4096;
  }
  if(params->carve_free_space_only && fs_block > 0)
    space = &free_space;
  else
  {
    init_search_space(&whole, disk, partition);
    space = &whole;
  }
  td_list_for_each(walker, &space->list)
    count++;
  ranges = malloc((count + 1) * sizeof(*ranges));
  if(cJSON_IsArray(refs) && cJSON_GetArraySize(refs) > 0)
    references = calloc((size_t)cJSON_GetArraySize(refs) + 1, sizeof(*references));
  if(ranges == NULL || (cJSON_IsArray(refs) && cJSON_GetArraySize(refs) > 0 && references == NULL))
  {
    free(ranges);
    free(references);
    free_list_search_space(&free_space);
    free_list_search_space(&whole);
    return NULL;
  }
  count = 0;
  td_list_for_each(walker, &space->list)
  {
    const alloc_data_t *range = td_list_entry_const(walker, const alloc_data_t, list);
    ranges[count].start = range->start;
    ranges[count].end = range->end;
    count++;
  }
  if(references != NULL)
  {
    const cJSON *ref;
    i = 0;
    cJSON_ArrayForEach(ref, refs)
      references[i++] = ref->valuestring;
  }
  memset(&rc, 0, sizeof(rc));
  rc.disk = disk;
  rc.start = time(NULL);
  rc.mkv_format = format_named("mkv");
  rc.jpg_format = format_named("jpg");
  rc.zip_format = format_named("zip");
  rc.pdf_format = format_named("pdf");
  rc.mov_format = format_named("mov");
  rc.riff_format = format_named("riff");
  rc.png_format = format_named("png");
  rc.ogg_format = format_named("ogg");
  rc.flac_format = format_named("flac");
  rc.mp3_format = format_named("mp3");
  rc.ts_format = format_named("ts");
  rc.m2ts_format = format_named("m2ts");
  rc.gz_format = format_named("gz");
  rc.sqlite_format = format_named("sqlite");
  rc.sevenz_format = format_named("7z");
  rc.rar_format = format_named("rar");
  /* The formats the scan looked for that can be rebuilt. */
  if(rc.mkv_format >= 0 && array_file_enable[rc.mkv_format].enable)
    formats |= REBUILD_MATROSKA;
  if(rc.jpg_format >= 0 && array_file_enable[rc.jpg_format].enable)
    formats |= REBUILD_JPEG;
  if(rc.zip_format >= 0 && array_file_enable[rc.zip_format].enable)
    formats |= REBUILD_ZIP;
  if(rc.pdf_format >= 0 && array_file_enable[rc.pdf_format].enable)
    formats |= REBUILD_PDF;
  if(rc.mov_format >= 0 && array_file_enable[rc.mov_format].enable)
    formats |= REBUILD_MP4;
  if(rc.riff_format >= 0 && array_file_enable[rc.riff_format].enable)
    formats |= REBUILD_AVI;
  if(rc.png_format >= 0 && array_file_enable[rc.png_format].enable)
    formats |= REBUILD_PNG;
  if(rc.ogg_format >= 0 && array_file_enable[rc.ogg_format].enable)
    formats |= REBUILD_OGG;
  if(rc.flac_format >= 0 && array_file_enable[rc.flac_format].enable)
    formats |= REBUILD_FLAC;
  if(rc.mp3_format >= 0 && array_file_enable[rc.mp3_format].enable)
    formats |= REBUILD_MP3;
  if(rc.ts_format >= 0 && array_file_enable[rc.ts_format].enable)
    formats |= REBUILD_TS;
  if(rc.m2ts_format >= 0 && array_file_enable[rc.m2ts_format].enable)
    formats |= REBUILD_M2TS;
  if(rc.gz_format >= 0 && array_file_enable[rc.gz_format].enable)
    formats |= REBUILD_GZIP;
  if(rc.sqlite_format >= 0 && array_file_enable[rc.sqlite_format].enable)
    formats |= REBUILD_SQLITE;
  if(rc.sevenz_format >= 0 && array_file_enable[rc.sevenz_format].enable)
    formats |= REBUILD_7Z;
  if(rc.rar_format >= 0 && array_file_enable[rc.rar_format].enable)
    formats |= REBUILD_RAR;
  memset(&results, 0, sizeof(results));
  failed = 0;
  if(formats != 0)
  {
    read_listed(&rc);
    out.file = rebuild_file;
    out.progress = rebuild_progress;
    out.stop = rebuild_stop;
    out.listed = rebuild_listed;
    out.ctx = &rc;
    make_folder("rebuilt");
    log_info("Rebuild:%s%s%s%s%s%s%s%s%s%s%s%s%s%s%s%s in %u ranges, %u-byte blocks from %llu\n",
        (formats & REBUILD_MATROSKA) ? " Matroska videos" : "", (formats & REBUILD_JPEG) ? " JPEG photos" : "",
        (formats & REBUILD_ZIP) ? " ZIP-based documents" : "", (formats & REBUILD_PDF) ? " PDFs" : "",
        (formats & REBUILD_MP4) ? " MP4/MOV videos" : "", (formats & REBUILD_AVI) ? " AVI videos" : "",
        (formats & REBUILD_PNG) ? " PNG pictures" : "", (formats & REBUILD_OGG) ? " Ogg files" : "",
        (formats & REBUILD_FLAC) ? " FLAC files" : "", (formats & REBUILD_MP3) ? " MP3 files" : "",
        (formats & REBUILD_TS) ? " TS recordings" : "", (formats & REBUILD_M2TS) ? " M2TS recordings" : "",
        (formats & REBUILD_GZIP) ? " gzip files" : "", (formats & REBUILD_SQLITE) ? " SQLite databases" : "",
        (formats & REBUILD_7Z) ? " 7z archives" : "", (formats & REBUILD_RAR) ? " RAR archives" : "", count,
        block, (long long unsigned)origin);
    {
      /* PhotoRec's files start at its blocks: where they are, from the first */
      const uint64_t photo_origin = photo_block > 0 && rc.listed_count > 0 ? rc.listed[0].start % photo_block : origin;
      if(photo_block > 0 && (formats & ~REBUILD_MATROSKA))
        log_info("Rebuild: photos, documents, MP4/AVI videos, pictures, sound, recordings, archives and databases at %u-byte blocks from %llu, as "
            "PhotoRec found its files\n",
            photo_block, (long long unsigned)photo_origin);
      failed = rebuild_files(disk_read, disk, disk->disk_size, ranges, count, block, origin, photo_block, photo_origin,
          references, formats, &out, &results) < 0;
    }
  }
  if(formats & REBUILD_MATROSKA)
    log_info("Rebuild: %llu whole Clusters, %llu cut, %u headers, %u runs; joins %u proven, %u likely, "
        "%u runs end with nothing proven to follow; %u files, %u pieces on their own, %u short pieces left out, "
        "%u without a header to use, %u copies of reference files%s%s\n",
        (long long unsigned)stats->clusters, (long long unsigned)stats->cut, stats->headers, stats->runs, stats->proven,
        stats->likely, stats->unjoined, stats->files, stats->pieces, stats->short_pieces, stats->headerless, stats->copies,
        stats->stopped ? ", stopped" : "", failed ? ", out of memory" : "");
  if(formats & REBUILD_JPEG)
    log_info("Rebuild: %u photo headers, %u whole, %u broken off, %u not baseline; %u rebuilt to the end, %u in part "
        "(%u joins), %u joined to nothing and listed by PhotoRec already; %u pieces of coded data%s%s\n",
        photos->headers, photos->whole, photos->broken, photos->unsupported, photos->files, photos->partial, photos->joins,
        rc.left_out, photos->orphans, photos->stopped ? ", stopped" : "", photos->out_of_memory ? ", out of memory" : "");
  if(formats & REBUILD_ZIP)
    log_info("Rebuild: %u ZIP-based files, %u whole (%u of them not listed by PhotoRec, listed here), %u in pieces or "
        "cut short, %u that can't be checked; %u rebuilt to the end, %u in part (%u joins)%s%s\n", docs->starts,
        docs->whole, docs->missed, docs->broken, docs->unsupported, docs->files, docs->partial, docs->joins,
        docs->stopped ? ", stopped" : "", docs->out_of_memory ? ", out of memory" : "");
  if(formats & REBUILD_PDF)
    log_info("Rebuild: %u PDFs, %u whole (%u of them not listed by PhotoRec, listed here), %u in pieces or cut short; "
        "%u rebuilt with every object, %u with some left blank (%u joins)%s%s\n", pdfs->found, pdfs->whole, pdfs->missed,
        pdfs->broken, pdfs->files, pdfs->partial, pdfs->joins, pdfs->stopped ? ", stopped" : "",
        pdfs->out_of_memory ? ", out of memory" : "");
  if(formats & (REBUILD_MP4 | REBUILD_AVI))
    log_info("Rebuild: %u MP4/MOV/AVI videos, %u whole (%u of them not listed by PhotoRec, listed here), %u in pieces "
        "or cut short; %u rebuilt with every frame, %u with some left blank (%u joins)%s%s\n", movies->found,
        movies->whole, movies->missed, movies->broken, movies->files, movies->partial, movies->joins,
        movies->stopped ? ", stopped" : "", movies->out_of_memory ? ", out of memory" : "");
  if(formats & REBUILD_PNG)
    log_info("Rebuild: %u PNG pictures, %u whole (%u of them not listed by PhotoRec, listed here), %u in pieces or "
        "cut short; %u rebuilt to the end, %u in part (%u joins, %u proven)%s%s\n", pngs->found, pngs->whole,
        pngs->missed, pngs->broken, pngs->files, pngs->partial, pngs->joins, pngs->proven,
        pngs->stopped ? ", stopped" : "", pngs->out_of_memory ? ", out of memory" : "");
  if(formats & (REBUILD_OGG | REBUILD_FLAC | REBUILD_MP3))
    log_info("Rebuild: %u Ogg/FLAC/MP3 files, %u whole (%u of them not listed by PhotoRec, listed here), %u in pieces "
        "or cut short; %u rebuilt to the end, %u in part or with gaps (%u joins, %u proven, %u gaps)%s%s\n",
        sounds->found, sounds->whole, sounds->missed, sounds->broken, sounds->files, sounds->partial, sounds->joins,
        sounds->proven, sounds->gaps, sounds->stopped ? ", stopped" : "", sounds->out_of_memory ? ", out of memory" : "");
  if(formats & (REBUILD_TS | REBUILD_M2TS))
    log_info("Rebuild: %u TS/M2TS recordings, %u whole (%u of them not listed by PhotoRec, listed here), %u in pieces "
        "or cut short; %u rebuilt to the end, %u in part (%u joins)%s%s\n",
        recordings->found, recordings->whole, recordings->missed, recordings->broken, recordings->files,
        recordings->partial, recordings->joins, recordings->stopped ? ", stopped" : "",
        recordings->out_of_memory ? ", out of memory" : "");
  if(formats & REBUILD_GZIP)
    log_info("Rebuild: %u gzip files, %u whole (%u of them not listed by PhotoRec, listed here), %u in pieces or "
        "cut short; %u rebuilt to the end, %u in part (%u joins, %u proven)%s%s\n",
        archives->found, archives->whole, archives->missed, archives->broken, archives->files, archives->partial,
        archives->joins, archives->proven, archives->stopped ? ", stopped" : "",
        archives->out_of_memory ? ", out of memory" : "");
  if(formats & REBUILD_SQLITE)
    log_info("Rebuild: %u SQLite databases, %u whole (%u of them not listed by PhotoRec, listed here), %u in pieces or "
        "cut short; %u rebuilt with every page, %u with some left blank (%u joins)%s%s\n",
        databases->found, databases->whole, databases->missed, databases->broken, databases->files,
        databases->partial, databases->joins, databases->stopped ? ", stopped" : "",
        databases->out_of_memory ? ", out of memory" : "");
  if(formats & REBUILD_7Z)
    log_info("Rebuild: %u 7z archives, %u whole (%u of them not listed by PhotoRec, listed here), %u in pieces or "
        "cut short; %u rebuilt with every file checked, %u in part (%u joins, %u proven)%s%s\n",
        sevenz->found, sevenz->whole, sevenz->missed, sevenz->broken, sevenz->files, sevenz->partial,
        sevenz->joins, sevenz->proven, sevenz->stopped ? ", stopped" : "",
        sevenz->out_of_memory ? ", out of memory" : "");
  if(formats & REBUILD_RAR)
    log_info("Rebuild: %u RAR archives, %u whole (%u of them not listed by PhotoRec, listed here), %u in pieces or "
        "cut short; %u rebuilt to their end, %u in part (%u joins, each proven by a file's CRC-32)%s%s; libarchive: "
        "%s\n",
        rars->found, rars->whole, rars->missed, rars->broken, rars->files, rars->partial, rars->joins,
        rars->stopped ? ", stopped" : "", rars->out_of_memory ? ", out of memory" : "", rebuild_rar_library());
  free(ranges);
  free(references);
  free(rc.listed);
  free_list_search_space(&free_space);
  free_list_search_space(&whole);
  *stopped = stats->stopped || photos->stopped || docs->stopped || pdfs->stopped || movies->stopped || pngs->stopped
    || sounds->stopped || recordings->stopped || archives->stopped || databases->stopped || sevenz->stopped
    || rars->stopped;
  result = cJSON_CreateObject();
  if(formats & REBUILD_MATROSKA)
  {
    cJSON *videos = cJSON_AddObjectToObject(result, "videos");
    cJSON_AddNumberToObject(videos, "files", stats->files);
    cJSON_AddNumberToObject(videos, "pieces", stats->pieces);
    cJSON_AddNumberToObject(videos, "proven", stats->proven);
    cJSON_AddNumberToObject(videos, "likely", stats->likely);
    cJSON_AddNumberToObject(videos, "unjoined", stats->unjoined);
    cJSON_AddNumberToObject(videos, "headerless", stats->headerless);
    cJSON_AddNumberToObject(videos, "copies", stats->copies);
    cJSON_AddNumberToObject(videos, "clusters", (double)stats->clusters);
    cJSON_AddNumberToObject(videos, "headers", stats->headers);
    if(failed)
      cJSON_AddBoolToObject(videos, "out_of_memory", 1);
  }
  if(formats & REBUILD_JPEG)
  {
    cJSON *list = cJSON_AddObjectToObject(result, "photos");
    cJSON_AddNumberToObject(list, "headers", photos->headers);
    cJSON_AddNumberToObject(list, "broken", photos->broken);
    cJSON_AddNumberToObject(list, "files", photos->files);
    cJSON_AddNumberToObject(list, "partial", photos->partial - rc.left_out);
    cJSON_AddNumberToObject(list, "joins", photos->joins);
    cJSON_AddNumberToObject(list, "unsupported", photos->unsupported);
    if(photos->out_of_memory)
      cJSON_AddBoolToObject(list, "out_of_memory", 1);
  }
  if(formats & REBUILD_ZIP)
  {
    cJSON *list = cJSON_AddObjectToObject(result, "documents");
    cJSON_AddNumberToObject(list, "found", docs->starts);
    cJSON_AddNumberToObject(list, "broken", docs->broken);
    cJSON_AddNumberToObject(list, "files", docs->files);
    cJSON_AddNumberToObject(list, "partial", docs->partial);
    cJSON_AddNumberToObject(list, "joins", docs->joins);
    cJSON_AddNumberToObject(list, "unsupported", docs->unsupported);
    cJSON_AddNumberToObject(list, "missed", docs->missed);
    if(docs->out_of_memory)
      cJSON_AddBoolToObject(list, "out_of_memory", 1);
  }
  if(formats & REBUILD_PDF)
  {
    cJSON *list = cJSON_AddObjectToObject(result, "pdfs");
    cJSON_AddNumberToObject(list, "found", pdfs->found);
    cJSON_AddNumberToObject(list, "broken", pdfs->broken);
    cJSON_AddNumberToObject(list, "files", pdfs->files);
    cJSON_AddNumberToObject(list, "partial", pdfs->partial);
    cJSON_AddNumberToObject(list, "joins", pdfs->joins);
    cJSON_AddNumberToObject(list, "missed", pdfs->missed);
    if(pdfs->out_of_memory)
      cJSON_AddBoolToObject(list, "out_of_memory", 1);
  }
  if(formats & (REBUILD_MP4 | REBUILD_AVI))
  {
    cJSON *list = cJSON_AddObjectToObject(result, "movies");
    cJSON_AddNumberToObject(list, "found", movies->found);
    cJSON_AddNumberToObject(list, "broken", movies->broken);
    cJSON_AddNumberToObject(list, "files", movies->files);
    cJSON_AddNumberToObject(list, "partial", movies->partial);
    cJSON_AddNumberToObject(list, "joins", movies->joins);
    cJSON_AddNumberToObject(list, "missed", movies->missed);
    if(movies->out_of_memory)
      cJSON_AddBoolToObject(list, "out_of_memory", 1);
  }
  {
    unsigned int g;
    static const char *const names[7] = { "pngs", "sounds", "recordings", "archives", "databases", "7z", "rar" };
    const unsigned int flags[7] = { REBUILD_PNG, REBUILD_OGG | REBUILD_FLAC | REBUILD_MP3, REBUILD_TS | REBUILD_M2TS,
      REBUILD_GZIP, REBUILD_SQLITE, REBUILD_7Z, REBUILD_RAR };
    for(g = 0; g < 7; g++)
    {
      const rebuild_chain_stats_t *z = g == 0 ? pngs : g == 1 ? sounds : g == 2 ? recordings : g == 3 ? archives
        : g == 4 ? databases : g == 5 ? sevenz : rars;
      cJSON *list;
      if(!(formats & flags[g]))
        continue;
      list = cJSON_AddObjectToObject(result, names[g]);
      cJSON_AddNumberToObject(list, "found", z->found);
      cJSON_AddNumberToObject(list, "broken", z->broken);
      cJSON_AddNumberToObject(list, "files", z->files);
      cJSON_AddNumberToObject(list, "partial", z->partial);
      cJSON_AddNumberToObject(list, "joins", z->joins);
      cJSON_AddNumberToObject(list, "proven", z->proven);
      cJSON_AddNumberToObject(list, "missed", z->missed);
      if(g == 1)
        cJSON_AddNumberToObject(list, "gaps", z->gaps);
      if(g == 6)
        cJSON_AddNumberToObject(list, "unchecked", z->unchecked);
      if(z->out_of_memory)
        cJSON_AddBoolToObject(list, "out_of_memory", 1);
    }
  }
  return result;
}

static const char *result_name(const int status)
{
  switch(status)
  {
    case PSTATUS_OK:     return "completed";
    case PSTATUS_STOP:   return "stopped";
    case PSTATUS_ENOSPC: return "no_space";
    case PSTATUS_EACCES: return "cannot_write";
    default:             return "failed";
  }
}

/* Scans the disk as the request says, writing into the current folder (the
   destination), and reports how it ended. drive_known: a drive note (drive.json) beside
   the session to carry on from has said this is its drive. */
static void scan_disk(const cJSON *request, disk_t *disk, const char *destination, const int drive_known)
{
  const cJSON *formats = cJSON_GetObjectItemCaseSensitive(request, "formats");
  const cJSON *paranoid = cJSON_GetObjectItemCaseSensitive(request, "paranoid");
  const cJSON *region = cJSON_GetObjectItemCaseSensitive(request, "region");
  const cJSON *user_blocksize = cJSON_GetObjectItemCaseSensitive(request, "blocksize");
  const cJSON *user_offset = cJSON_GetObjectItemCaseSensitive(request, "block_offset");
  const cJSON *ext_group = cJSON_GetObjectItemCaseSensitive(request, "ext_group");
  const cJSON *ext_inode = cJSON_GetObjectItemCaseSensitive(request, "ext_inode");
  const cJSON *signatures = cJSON_GetObjectItemCaseSensitive(request, "signatures");
  const char *resume_from = text_param(request, "resume_from");
  partition_t *own_region = NULL;
  char status_text[64] = "";
  alloc_data_t list_search_space = { .list = TD_LIST_HEAD_INIT(list_search_space.list) };
  struct ph_options options;
  struct ph_param params;
  char *recup_dir;
  list_part_t *list_part;
  partition_t *whole;
  partition_t *partition;
  unsigned int first_folder;
  int insert_error = 0;
  int status;
  cJSON *details;
  cJSON *rebuilt = NULL;
  const char *message = NULL;

  list_part = disk->arch->read_part(disk, 0, 0);
  whole = new_whole_disk(disk);
  list_part = insert_new_partition(list_part, whole, 0, &insert_error);
  if(insert_error > 0)
  {
    /* A partition already covers the whole disk exactly. */
    const list_part_t *element;
    free(whole);
    whole = NULL;
    for(element = list_part; element != NULL && whole == NULL; element = element->next)
      if(element->part->part_offset == 0 && element->part->part_size == disk->disk_size)
        whole = element->part;
  }
  if(cJSON_IsObject(region))
    partition = own_region = make_region(disk, region);
  else
    partition = pick_partition(disk, list_part, whole, cJSON_GetObjectItemCaseSensitive(request, "partition"));
  recup_dir = malloc(strlen(destination) + 1 + strlen(DEFAULT_RECUP_DIR) + 1);
  if(partition == NULL || recup_dir == NULL)
  {
    finished("failed", recup_dir == NULL ? "Out of memory." : own_region == NULL && cJSON_IsObject(region) ?
        "The region you marked isn't inside the drive." : "That partition isn't on the drive any more. "
        "Open the drive again and choose what to scan.", NULL);
    free(recup_dir);
    part_free_list(list_part);
    return;
  }
  sprintf(recup_dir, "%s/%s", destination, DEFAULT_RECUP_DIR);

  memset(&options, 0, sizeof(options));
  options.paranoid = paranoid != NULL ? paranoid->valueint : 1;
  options.keep_corrupted_file = is_set(request, "keep_corrupted");
  options.mode_ext2 = is_text(request, "filesystem", "ext") || ext_group != NULL || ext_inode != NULL;
  options.expert = is_set(request, "expert");
  options.lowmem = is_set(request, "lowmem");
  options.verbose = 0;
  options.list_file_format = array_file_enable;
  /* PhotoRec's defaults; ~/.photorec.cfg is never read (as root it would be root's). */
  reset_array_file_enable(options.list_file_format);
  if(cJSON_IsArray(formats))
  {
    const cJSON *f;
    unsigned int i;
    for(i = 0; array_file_enable[i].file_hint != NULL; i++)
      array_file_enable[i].enable = 0;
    cJSON_ArrayForEach(f, formats)
      array_file_enable[f->valueint].enable = 1;
  }

  memset(&params, 0, sizeof(params));
  params.disk = disk;
  params.partition = partition;
  params.recup_dir = recup_dir;
  params.carve_free_space_only = is_text(request, "space", "free");
  params.blocksize = 0;
  log_info("Deep scan: %s, into %s\n", params.carve_free_space_only ? "free space only" : "the whole partition",
      destination);
  hooks_set_answer("photorec.unformat", is_set(request, "unformat"));
  hooks_set_answer("photorec.leftover", is_set(request, "leftover"));
  if(resume_from != NULL)
  {
    const char *problem = load_session(resume_from, destination, disk, partition, drive_known,
        &list_search_space, &params.blocksize, status_text, sizeof(status_text));
    if(problem != NULL)
    {
      finished("failed", problem, NULL);
      free(own_region);
      free(recup_dir);
      part_free_list(list_part);
      return;
    }
    /* photorec() reads the pass to carry on with from here (phrecn.c). */
    params.cmd_run = status_text;
  }
  else if(ext_group != NULL || ext_inode != NULL)
  {
    /* As PhotoRec's scripted mode does (phcli.c): the group's number, which
       ext2_fix_group turns into where that group lies. */
    alloc_data_t *group = (alloc_data_t *)MALLOC(sizeof(*group));
    group->start = group->end = (uint64_t)(ext_group != NULL ? ext_group : ext_inode)->valuedouble;
    group->file_stat = NULL;
    group->data = 1;
    td_list_add_tail(&group->list, &list_search_space.list);
    params.blocksize = ext_group != NULL ? ext2_fix_group(&list_search_space, disk, partition) :
      ext2_fix_inode(&list_search_space, disk, partition);
    if(params.blocksize == 0)
    {
      finished("failed", ext_group != NULL ? "This isn't an ext2, ext3 or ext4 filesystem, or it has no "
          "block group with that number." : "This isn't an ext2, ext3 or ext4 filesystem, or it has no "
          "inode with that number.", NULL);
      free_list_search_space(&list_search_space);
      free(own_region);
      free(recup_dir);
      part_free_list(list_part);
      return;
    }
    if(params.carve_free_space_only)
      params.blocksize = remove_used_space(disk, partition, &list_search_space);
  }
  else
  {
    init_search_space(&list_search_space, disk, partition);
    if(params.carve_free_space_only)
    {
      /* As PhotoRec's scripted mode does; 0 means PhotoRec can't read this
         filesystem's free space, and everything is searched. */
      params.blocksize = remove_used_space(disk, partition, &list_search_space);
      if(params.blocksize == 0)
        log_warning("Free space only: PhotoRec can't read this filesystem's free space, "
            "so the whole partition is searched.\n");
    }
  }
  if(user_blocksize != NULL && resume_from == NULL)
  {
    const unsigned int blocksize = (unsigned int)user_blocksize->valuedouble;
    const uint64_t offset = user_offset != NULL ? (uint64_t)user_offset->valuedouble : 0;
    if(blocksize < disk->sector_size || offset % disk->sector_size != 0)
    {
      char problem[200];
      snprintf(problem, sizeof(problem), "This drive's sectors are %u bytes: the block size can't be smaller, "
          "and the offset must be a whole number of sectors.", disk->sector_size);
      finished("failed", problem, NULL);
      free_list_search_space(&list_search_space);
      free(own_region);
      free(recup_dir);
      part_free_list(list_part);
      return;
    }
    params.blocksize = blocksize;
    start_at_offset(&list_search_space, blocksize, offset);
    log_info("Block size %u, offset %llu, as chosen\n", blocksize, (long long unsigned)offset);
  }
  if(use_signatures(cJSON_IsString(signatures) ? signatures->valuestring : NULL, destination) < 0)
    log_warning("Couldn't write the custom signatures: %s\n", strerror(errno));
  first_folder = first_free_folder(recup_dir);
  if(resume_from != NULL)
  {
    /* The map shows the whole search, not just what is left of it. */
    alloc_data_t all = { .list = TD_LIST_HEAD_INIT(all.list) };
    init_search_space(&all, disk, partition);
    if(params.carve_free_space_only)
      remove_used_space(disk, partition, &all);
    map_start(request, partition, &all, destination);
    free_list_search_space(&all);
  }
  else
    map_start(request, partition, &list_search_space, destination);
  scan = &params;
  hooks_set_progress(on_progress);
  photorec_set_file_saved_handler(on_file_saved);

  status = photorec(&params, &options, &list_search_space);

  photorec_set_file_saved_handler(NULL);
  hooks_set_progress(NULL);
  scan = NULL;
  if(found_list != NULL && is_set(request, "rebuild") && status == PSTATUS_OK)
  {
    int stopped = 0;
    rebuilt = rebuild_found(request, disk, partition, &params, &stopped);
    if(stopped)
      status = PSTATUS_STOP;
  }
  drop_signatures();
  log_info("Deep scan ended: %s\n", result_name(status));
  /* Carried on in another folder (the first one filled up): the session there is
     out of date now. */
  if(resume_from != NULL && strcmp(resume_from, destination) != 0)
  {
    char old_session[4200];
    snprintf(old_session, sizeof(old_session), "%s/photorec.ses", resume_from);
    remove(old_session);
  }
  details = cJSON_CreateObject();
  cJSON_AddItemToObject(details, "destination", proto_text(destination));
  cJSON_AddNumberToObject(details, "first_folder", first_folder);
  cJSON_AddNumberToObject(details, "last_folder", params.dir_num);
  cJSON_AddNumberToObject(details, "elapsed", (double)(time(NULL) - params.real_start_time));
  cJSON_AddBoolToObject(details, "session_saved", exists("photorec.ses"));
  if(is_set(request, "leftover") && exists("image_remaining.dd"))
  {
    struct stat st;
    cJSON *leftover = cJSON_AddObjectToObject(details, "leftover");
    cJSON_AddStringToObject(leftover, "file", "image_remaining.dd");
    cJSON_AddNumberToObject(leftover, "bytes", stat("image_remaining.dd", &st) == 0 ? (double)st.st_size : 0);
  }
  if(found_list != NULL)
  {
    cJSON_AddNumberToObject(details, "files", found_count - found_first - found_replaced);
    cJSON_AddNumberToObject(details, "bytes", found_bytes);
    cJSON_AddItemToObject(details, "types", found_types);
    found_types = NULL;
    cJSON_AddStringToObject(details, "catalogue", "found.jsonl");
    if(rebuilt != NULL)
      cJSON_AddItemToObject(details, "rebuilt", rebuilt);
    tidy_search_folder(recup_dir, first_folder, params.dir_num);
  }
  else
    count_saved(recup_dir, first_folder, params.dir_num, details);
  if(map != NULL)
    add_map(details);
  cJSON_AddItemToObject(details, "newest", newest_json());
  cJSON_AddItemToObject(details, "saved", saved_json());
  map_end();
  if(status == PSTATUS_ENOSPC)
    message = found_list != NULL
      ? "The drive with Salvor's search folder is full. A search needs room there for the largest file it finds; free some space and search again."
      : "The destination is full. Free some space, or choose another folder, and scan again.";
  else if(status == PSTATUS_EACCES)
    message = "Salvor couldn't create a file in the destination folder. On Windows, antivirus "
      "software that checks every new file can cause this.";
  finished(result_name(status), message, details);
  part_free_list(list_part);
  free(own_region);
  free(recup_dir);
}

static unsigned int count_lines(const char *path)
{
  FILE *f = fopen(path, "rb");
  unsigned int lines = 0;
  int c;
  if(f == NULL)
    return 0;
  while((c = fgetc(f)) != EOF)
    if(c == '\n')
      lines++;
  fclose(f);
  return lines;
}

static void run(const cJSON *request)
{
  const char *destination = text_param(request, "destination");
  uint64_t drive_size;
  char drive_model[256];
  char drive_serial[256];
  char error[512];
  int drive_known = 0;
  disk_t *disk;
  FILE *log_copy;
  FILE *probe;

  {
    /* With the table type (Overview → Change…) and the disk options chosen for the drive
       (Disk tools), so partitions are the ones the app listed. Checked by
       deep_scan_check. */
    const char *code;
    disk = sources_open_disk(request, SCAN_MODE, &arch_none, &code, error, sizeof(error));
    if(disk == NULL)
    {
      finished("failed", error, NULL);
      return;
    }
  }
  /* Which drive this is, as recover_found will see it when it opens it again: its real
     size, whatever geometry was chosen for it. */
  drive_size = disk->disk_real_size;
  snprintf(drive_model, sizeof(drive_model), "%s", disk->model != NULL ? disk->model : "");
  snprintf(drive_serial, sizeof(drive_serial), "%s", disk->serial_no != NULL ? disk->serial_no : "");

  /* The source stays open as it was opened; everything written from here on is
     written as the user. */
  if(drop_to_user(error, sizeof(error)) < 0)
  {
    finished("failed", error, NULL);
    disk->clean(disk);
    return;
  }
  if(chdir(destination) != 0 || (probe = fopen(".salvor-write-check", "wb")) == NULL)
  {
    snprintf(error, sizeof(error), "Salvor can't save files in the destination folder: %s.", strerror(errno));
    finished("cannot_write", error, NULL);
    disk->clean(disk);
    return;
  }
  fclose(probe);
  remove(".salvor-write-check");
  {
    /* Carrying on: the drive must be the one searched. Its note says so even when
       the drive has come back at another path (/dev/sdc, not /dev/sdb). */
    const char *resume_from = text_param(request, "resume_from");
    if(resume_from != NULL)
    {
      char note[4200];
      snprintf(note, sizeof(note), "%s/drive.json", resume_from);
      if(exists(note))
      {
        if(!found_same_drive(note, drive_size, drive_model, drive_serial))
        {
          finished("failed", "That stopped search was of another drive.", NULL);
          disk->clean(disk);
          return;
        }
        drive_known = 1;
      }
    }
  }
  if(is_text(request, "save", "list"))
  {
    /* A list from an earlier search in this folder is added to, not replaced; but
       only a list of this drive's files, which recover_found reads from one drive. */
    if(!found_same_drive("drive.json", drive_size, drive_model, drive_serial))
    {
      finished("failed", "This folder holds the list of a search of another drive. Choose an empty folder "
          "for this search.", NULL);
      disk->clean(disk);
      return;
    }
    found_count = count_lines("found.jsonl");
    found_first = found_count;
    found_replaced = 0;
    found_bytes = 0;
    found_types = cJSON_CreateObject();
    make_folder("previews");
    found_list = fopen("found.jsonl", "ab");
    if(found_list == NULL)
    {
      snprintf(error, sizeof(error), "Salvor can't write its list of found files: %s.", strerror(errno));
      finished("cannot_write", error, NULL);
      cJSON_Delete(found_types);
      found_types = NULL;
      disk->clean(disk);
      return;
    }
  }
  /* Which drive this is, for recover_found and for carrying on later. */
  if(found_note_drive("drive.json", drive_size, drive_model, drive_serial) < 0)
    log_warning("Couldn't note which drive this is in drive.json: %s\n", strerror(errno));
  /* PhotoRec's log, beside what it saves, as PhotoRec itself keeps photorec.log (log_check).
     A scan that carries on adds to its log whatever the setting: a new one would lose
     the first part. */
  {
    const char *mode = text_param(request, "log");
    const char *name = text_param(request, "log_name");
    const int create = mode != NULL && strcmp(mode, "create") == 0 && text_param(request, "resume_from") == NULL;
    log_copy = mode != NULL && strcmp(mode, "none") == 0 ? NULL
             : fopen(name != NULL ? name : "photorec.log", create ? "w" : "a");
  }
  if(log_copy != NULL)
    hooks_copy_log(log_copy);
  scan_disk(request, disk, destination, drive_known);
  hooks_copy_log(NULL);
  if(log_copy != NULL)
    fclose(log_copy);
  if(found_list != NULL)
  {
    fclose(found_list);
    found_list = NULL;
  }
  cJSON_Delete(found_types);
  found_types = NULL;
  disk->clean(disk);
}

int deep_scan_worker(void)
{
  char *line;
  cJSON *request;
  const char *error = NULL;
  int control_fd = -1;
  memset(&worker, 0, sizeof(worker));
  worker_detach();
  if(proto_open_worker(&worker, &control_fd) < 0 || (control = line_reader_new(control_fd)) == NULL)
    return 3;
  worker.greeted = 1;
  hooks_install(&worker);
  line = line_reader_next(control);
  request = line != NULL ? cJSON_Parse(line) : NULL;
  free(line);
  if(!cJSON_IsObject(request) || deep_scan_check(request, &error) < 0)
  {
    finished("failed", error != NULL ? error : "The scan's settings didn't arrive.", NULL);
    cJSON_Delete(request);
    return 1;
  }
  static salvor_thread_t *volatile watcher;   /* runs until the worker ends */
  watcher = thread_start(watch_for_stop, NULL);
  if(watcher == NULL)
  {
    finished("failed", "Salvor couldn't start the scan.", NULL);
    cJSON_Delete(request);
    return 1;
  }
  run(request);
  cJSON_Delete(request);
  return 0;
}
