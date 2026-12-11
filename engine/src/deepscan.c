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
#include "log.h"
#include "protocol.h"
#include "hooks.h"
#include "child.h"
#include "deepscan.h"

extern const arch_fnct_t arch_none;
extern file_enable_t array_file_enable[];
/* Defined in main.c; every PhotoRec pass checks it. */
extern int need_to_stop;

#define SCAN_MODE (TESTDISK_O_RDONLY | TESTDISK_O_READAHEAD_32K)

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

int deep_scan_check(const cJSON *params, const char **error)
{
  const cJSON *partition = cJSON_GetObjectItemCaseSensitive(params, "partition");
  const cJSON *paranoid = cJSON_GetObjectItemCaseSensitive(params, "paranoid");
  const cJSON *formats = cJSON_GetObjectItemCaseSensitive(params, "formats");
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
  if(paranoid != NULL && !(cJSON_IsNumber(paranoid) && paranoid->valueint >= 0 && paranoid->valueint <= 2))
  {
    *error = "paranoid must be 0, 1 or 2.";
    return -1;
  }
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
  return 0;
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
  /* Stop, or the engine has gone: either way the scan ends and saves its session. */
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
   destination), and reports how it ended. */
static void scan_disk(const cJSON *request, disk_t *disk, const char *destination)
{
  const cJSON *formats = cJSON_GetObjectItemCaseSensitive(request, "formats");
  const cJSON *paranoid = cJSON_GetObjectItemCaseSensitive(request, "paranoid");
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
  partition = pick_partition(disk, list_part, whole, cJSON_GetObjectItemCaseSensitive(request, "partition"));
  recup_dir = malloc(strlen(destination) + 1 + strlen(DEFAULT_RECUP_DIR) + 1);
  if(partition == NULL || recup_dir == NULL)
  {
    finished("failed", partition == NULL ? "That partition isn't on the drive any more. Open the drive "
        "again and choose what to scan." : "Out of memory.", NULL);
    free(recup_dir);
    part_free_list(list_part);
    return;
  }
  sprintf(recup_dir, "%s/%s", destination, DEFAULT_RECUP_DIR);

  memset(&options, 0, sizeof(options));
  options.paranoid = paranoid != NULL ? paranoid->valueint : 1;
  options.keep_corrupted_file = is_set(request, "keep_corrupted");
  options.mode_ext2 = is_text(request, "filesystem", "ext");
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
  first_folder = first_free_folder(recup_dir);
  scan = &params;
  hooks_set_progress(on_progress);

  status = photorec(&params, &options, &list_search_space);

  hooks_set_progress(NULL);
  scan = NULL;
  log_info("Deep scan ended: %s\n", result_name(status));
  details = cJSON_CreateObject();
  cJSON_AddItemToObject(details, "destination", proto_text(destination));
  cJSON_AddNumberToObject(details, "first_folder", first_folder);
  cJSON_AddNumberToObject(details, "last_folder", params.dir_num);
  cJSON_AddNumberToObject(details, "elapsed", (double)(time(NULL) - params.real_start_time));
  cJSON_AddBoolToObject(details, "session_saved", exists("photorec.ses"));
  count_saved(recup_dir, first_folder, params.dir_num, details);
  if(status == PSTATUS_ENOSPC)
    message = "The destination is full. Free some space, or choose another folder, and scan again.";
  else if(status == PSTATUS_EACCES)
    message = "Salvor couldn't create a file in the destination folder. On Windows, antivirus "
      "software that checks every new file can cause this.";
  finished(result_name(status), message, details);
  part_free_list(list_part);
  free(recup_dir);
}

static void run(const cJSON *request)
{
  const char *path = text_param(request, "path");
  const char *destination = text_param(request, "destination");
  char error[512];
  disk_t *disk;
  FILE *log_copy;
  FILE *probe;

  disk = file_test_availability(path, 0, SCAN_MODE);
  if(disk == NULL)
  {
    finished("failed", "Salvor couldn't open the drive or image. Check that it's still connected "
        "and that Salvor has admin access.", NULL);
    return;
  }
  hd_update_geometry(disk, 0);
  disk = new_diskcache(disk, SCAN_MODE);
  autodetect_arch(disk, &arch_none);
  autoset_unit(disk);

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
  /* PhotoRec's log, beside what it saves, as PhotoRec itself keeps photorec.log. */
  log_copy = fopen("photorec.log", "a");
  if(log_copy != NULL)
    hooks_copy_log(log_copy);
  scan_disk(request, disk, destination);
  hooks_copy_log(NULL);
  if(log_copy != NULL)
    fclose(log_copy);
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
  if(thread_start(watch_for_stop, NULL) == NULL)
  {
    finished("failed", "Salvor couldn't start the scan.", NULL);
    cJSON_Delete(request);
    return 1;
  }
  run(request);
  cJSON_Delete(request);
  return 0;
}
