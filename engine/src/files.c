/*
 * salvor-engine — Files (docs/protocol.md, "list_dir" and "copy_files"): a partition's
 * folders and files, read by TestDisk's own code for each filesystem (fat_dir.c,
 * exfat_dir.c, ntfs_dir.c with ntfs-3g, ext2_dir.c with libext2fs), and copying them
 * out. Each listing runs in a worker of its own (`salvor-engine job list-dir`), so a
 * damaged filesystem that trips the code up ends that listing, never the engine.
 * Copies are jobs (`salvor-engine job copy-files`) and write as the user.
 *
 * TestDisk's copy functions write over a file that's there already. So each file is
 * copied under a fixed name into a folder of Salvor's own inside the destination, then
 * moved to its real name, one that's free: "name (2).ext" when "name.ext" is taken.
 * Names are made safe for Windows and for FAT and NTFS drives on Linux too.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifdef HAVE_CONFIG_H
#include <config.h>
#endif
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef HAVE_UNISTD_H
#include <unistd.h>
#endif
#include <dirent.h>
#include <sys/stat.h>
#include "types.h"
#include "common.h"
#include "list.h"
#include "hdaccess.h"
#include "hdcache.h"
#include "fnctdsk.h"
#include "autoset.h"
#include "partauto.h"
#include "dir_common.h"
#include "dir.h"
#include "fat.h"
#include "ntfs.h"
#include "adv.h"
#include "fat_dir.h"
#include "exfat_dir.h"
#include "ntfs_dir.h"
#include "ext2_dir.h"
#include "ntfs_udl.h"
#include "log.h"
#include "protocol.h"
#include "hooks.h"
#include "child.h"
#include "platform.h"
#include "io_redir.h"
#include "changes.h"
#include "staging.h"
#include "partitions.h"
#include "sources.h"
#include "files.h"

extern const arch_fnct_t arch_none;

#define READ_MODE (TESTDISK_O_RDONLY | TESTDISK_O_READAHEAD_32K)
/* Folders inside folders, at most, when copying a folder: a damaged filesystem can
   point a folder at one of its own parents. */
#define MAX_DEPTH 64
/* Longest name kept: filesystems allow 255 bytes, and " (99)" may be added. */
#define NAME_MAX_BYTES 240
/* Failures listed in job_finished; the rest are only counted. */
#define MAX_FAILURES 100
/* An item of copy_files that NTFS undelete recovers (file_info_t.status, beside
   TestDisk's FILE_STATUS_* bits). */
#define ITEM_UNDELETE 0x10000

static proto_t worker;
static line_reader_t *control = NULL;
static int stop_requested = 0;

/* ---- params ---------------------------------------------------------------------------- */

static const char *text_param(const cJSON *params, const char *name)
{
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(params, name);
  return cJSON_IsString(item) && item->valuestring[0] != '\0' ? item->valuestring : NULL;
}

static int whole_number(const cJSON *item, const double most)
{
  return cJSON_IsNumber(item) && item->valuedouble >= 0 && item->valuedouble <= most &&
    item->valuedouble == (double)(uint64_t)item->valuedouble;
}

static int flag(const cJSON *params, const char *name)
{
  return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(params, name));
}

static int optional_bool(const cJSON *params, const char *name)
{
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(params, name);
  return item == NULL || cJSON_IsBool(item);
}

/* TestDisk's Type (adv.c): read the partition as this filesystem, whatever its boot
   sector says. Only how Salvor reads it changes; nothing is written. */
static upart_type_t treat_as_type(const char *name)
{
  static const struct { const char *name; upart_type_t type; } types[] = {
    { "fat12", UP_FAT12 }, { "fat16", UP_FAT16 }, { "fat32", UP_FAT32 }, { "exfat", UP_EXFAT },
    { "ntfs", UP_NTFS }, { "ext2", UP_EXT2 }, { "ext3", UP_EXT3 }, { "ext4", UP_EXT4 }
  };
  unsigned int i;
  for(i = 0; name != NULL && i < sizeof(types) / sizeof(types[0]); i++)
    if(strcmp(types[i].name, name) == 0)
      return types[i].type;
  return UP_UNK;
}

int files_treat_as_type(const char *name)
{
  return (int)treat_as_type(name);
}

/* What list_dir and copy_files both need: the drive, the partition, how to read it. */
static int source_check(const cJSON *params, const char **error)
{
  const cJSON *partition = cJSON_GetObjectItemCaseSensitive(params, "partition");
  const char *table;
  if(text_param(params, "path") == NULL)
  {
    *error = "Give the path of a drive or image.";
    return -1;
  }
  if(!cJSON_IsObject(partition) ||
      !whole_number(cJSON_GetObjectItemCaseSensitive(partition, "start"), 9.0e15) ||
      !whole_number(cJSON_GetObjectItemCaseSensitive(partition, "size"), 9.0e15))
  {
    *error = "partition must have a start (a sector) and a size (bytes), from open_source.";
    return -1;
  }
  if(sources_table_param(params, &table, error) < 0)
    return -1;
  if(cJSON_GetObjectItemCaseSensitive(params, "changes") != NULL &&
      !cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(params, "changes")))
  {
    *error = "changes must be a list.";
    return -1;
  }
  if(!optional_bool(params, "deleted") || !optional_bool(params, "streams") || !optional_bool(params, "system"))
  {
    *error = "deleted, streams and system must be true or false.";
    return -1;
  }
  if(cJSON_GetObjectItemCaseSensitive(params, "treat_as") != NULL &&
      !cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(params, "treat_as")) &&
      treat_as_type(text_param(params, "treat_as")) == UP_UNK)
  {
    *error = "treat_as must be fat12, fat16, fat32, exfat, ntfs, ext2, ext3 or ext4.";
    return -1;
  }
  return 0;
}

int files_list_check(const cJSON *params, const char **error)
{
  const cJSON *inode = cJSON_GetObjectItemCaseSensitive(params, "inode");
  if(source_check(params, error) < 0)
    return -1;
  if(inode != NULL && !whole_number(inode, 4294967295.0))
  {
    *error = "inode must be a folder's number, from list_dir.";
    return -1;
  }
  return 0;
}

int files_copy_check(const cJSON *params, const char **error)
{
  const cJSON *items = cJSON_GetObjectItemCaseSensitive(params, "items");
  const char *destination = text_param(params, "destination");
  const cJSON *item;
  if(source_check(params, error) < 0)
    return -1;
  if(destination == NULL || !platform_is_folder(destination))
  {
    *error = "The destination folder doesn't exist.";
    return -1;
  }
  if(!optional_bool(params, "keep_folders"))
  {
    *error = "keep_folders must be true or false.";
    return -1;
  }
  if(!cJSON_IsArray(items) || cJSON_GetArraySize(items) == 0)
  {
    *error = "items must list at least one file or folder.";
    return -1;
  }
  cJSON_ArrayForEach(item, items)
  {
    const cJSON *kind = cJSON_GetObjectItemCaseSensitive(item, "kind");
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(item, "name");
    const cJSON *path = cJSON_GetObjectItemCaseSensitive(item, "path");
    if(!cJSON_IsObject(item) || !whole_number(cJSON_GetObjectItemCaseSensitive(item, "inode"), 4294967295.0) ||
        !cJSON_IsString(name) || name->valuestring[0] == '\0' ||
        !cJSON_IsString(path) || path->valuestring[0] != '/' ||
        !cJSON_IsString(kind) || (strcmp(kind->valuestring, "file") != 0 && strcmp(kind->valuestring, "folder") != 0) ||
        (cJSON_GetObjectItemCaseSensitive(item, "size") != NULL &&
         !whole_number(cJSON_GetObjectItemCaseSensitive(item, "size"), 9.0e18)))
    {
      *error = "Each item needs its inode, name, path (from the partition's root) and kind "
        "(file or folder), as list_dir gave them.";
      return -1;
    }
    if(!optional_bool(item, "undelete") || (flag(item, "undelete") && strcmp(kind->valuestring, "file") != 0))
    {
      *error = "undelete is true or false, and only for files from ntfs_deleted.";
      return -1;
    }
  }
  return 0;
}

/* ---- opening a partition's filesystem ---------------------------------------------- */

typedef struct
{
  disk_t *disk;
  list_part_t *list_part;
  partition_t *partition;
  dir_data_t dir;
  int open;
  int redirected; /* reads of the boot sector come from its backup (a partition found
                     through one, as TestDisk's P key does) */
  int forced;     /* read as the filesystem the request chose (treat_as) */
  const char *kind;  /* fat, exfat, ntfs or ext: whose code reads it */
} fs_t;

/* TestDisk's dir_partition_init (dirpart.c, where it's static), without ReiserFS:
   Salvor doesn't browse it (docs/feature-map.yaml, files.browse). */
static dir_partition_t dir_init(fs_t *fs, const int expert)
{
  disk_t *disk = fs->disk;
  const partition_t *partition = fs->partition;
  dir_data_t *dir = &fs->dir;
  dir_partition_t res;
  /* The table's partition type first, as TestDisk does; not when the person chose how
     to read it (Treat as…). */
  if(!fs->forced && is_part_fat(partition) && dir_partition_fat_init(disk, partition, dir, 0) == DIR_PART_OK)
  {
    fs->kind = "fat";
    return DIR_PART_OK;
  }
  if(!fs->forced && is_part_ntfs(partition))
  {
    if(dir_partition_ntfs_init(disk, partition, dir, 0, expert) == DIR_PART_OK)
    {
      fs->kind = "ntfs";
      return DIR_PART_OK;
    }
    if(dir_partition_exfat_init(disk, partition, dir, 0) == DIR_PART_OK)
    {
      fs->kind = "exfat";
      return DIR_PART_OK;
    }
  }
  if(!fs->forced && is_part_linux(partition) && dir_partition_ext2_init(disk, partition, dir, 0) == DIR_PART_OK)
  {
    fs->kind = "ext";
    return DIR_PART_OK;
  }
  switch(partition->upart_type)
  {
    case UP_FAT12:
    case UP_FAT16:
    case UP_FAT32:
      fs->kind = "fat";
      res = dir_partition_fat_init(disk, partition, dir, 0);
      break;
    case UP_EXT4:
    case UP_EXT3:
    case UP_EXT2:
      fs->kind = "ext";
      res = dir_partition_ext2_init(disk, partition, dir, 0);
      break;
    case UP_NTFS:
      fs->kind = "ntfs";
      res = dir_partition_ntfs_init(disk, partition, dir, 0, expert);
      break;
    case UP_EXFAT:
      fs->kind = "exfat";
      res = dir_partition_exfat_init(disk, partition, dir, 0);
      break;
    default:
      res = DIR_PART_ENOIMP;
      break;
  }
  if(res != DIR_PART_OK)
    fs->kind = NULL;
  return res;
}

static void fs_close(fs_t *fs)
{
  if(fs->open && fs->dir.close != NULL)
    fs->dir.close(&fs->dir);
  fs->open = 0;
  if(fs->redirected)
    io_redir_del_redir(fs->disk, fs->partition->part_offset + fs->partition->sborg_offset);
  fs->redirected = 0;
  part_free_list(fs->list_part);
  fs->list_part = NULL;
  if(fs->disk != NULL)
    fs->disk->clean(fs->disk);
  fs->disk = NULL;
}

/* Opens the drive and the partition's filesystem, read-only. 0, or -1 with *code and
   *message set (docs/protocol.md, list_dir's errors). */
static int fs_open(const cJSON *params, fs_t *fs, const char **code, const char **message)
{
  const cJSON *wanted = cJSON_GetObjectItemCaseSensitive(params, "partition");
  const uint64_t start = (uint64_t)cJSON_GetObjectItemCaseSensitive(wanted, "start")->valuedouble;
  const uint64_t size = (uint64_t)cJSON_GetObjectItemCaseSensitive(wanted, "size")->valuedouble;
  const list_part_t *element;
  memset(fs, 0, sizeof(*fs));
  fs->disk = file_test_availability(text_param(params, "path"), 0, READ_MODE);
  if(fs->disk == NULL)
  {
    *code = "open_failed";
    *message = "Salvor couldn't open the drive or image. Check that it's still connected and that "
      "Salvor has admin access.";
    return -1;
  }
  hd_update_geometry(fs->disk, 0);
  fs->disk = new_diskcache(fs->disk, READ_MODE);
  autodetect_arch(fs->disk, &arch_none);
  sources_use_table(fs->disk, text_param(params, "table"));
  autoset_unit(fs->disk);
  /* Pending changes (a table or boot sector not written yet): read as if they were. */
  {
    const cJSON *list = cJSON_GetObjectItemCaseSensitive(params, "changes");
    disk_t *staged = staging_new(fs->disk);
    static char failure[600];
    changes_t changes;
    int changed = 0;
    if(staged == NULL)
    {
      *code = "open_failed";
      *message = "Out of memory.";
      fs_close(fs);
      return -1;
    }
    fs->disk = staged;
    if(cJSON_GetArraySize(list) > 0)
    {
      if(changes_from_json(list, &changes, failure, sizeof(failure)) < 0)
      {
        *code = "bad_params";
        *message = failure;
        fs_close(fs);
        return -1;
      }
      if(staging_load(staged, &changes, &changed, failure, sizeof(failure)) < 0)
      {
        changes_free(&changes);
        *code = changed ? "drive_changed" : "open_failed";
        *message = failure;
        fs_close(fs);
        return -1;
      }
      changes_free(&changes);
    }
  }
  if(cJSON_GetObjectItemCaseSensitive(wanted, "td") != NULL)
  {
    /* A partition a search found, not in the table (yet): as the search gave it. */
    static char failure[600];
    int insert_error = 0;
    partition_t *part = partition_new(fs->disk->arch);
    if(partitions_read_entry(fs->disk, wanted, part, failure, sizeof(failure)) < 0)
    {
      free(part);
      *code = "bad_params";
      *message = failure;
      fs_close(fs);
      return -1;
    }
    fs->list_part = insert_new_partition(NULL, part, 1, &insert_error);
    fs->partition = part;
    if(part->sb_offset != 0 && part->sb_size != 0)
    {
      /* Reads of the boot sector come from its backup. Only for reading: while the
         redirect is in place the disk's pwrite gets io_redir's data, not the staging
         disk's, so nothing may write through fs->disk until fs_close removes it. */
      io_redir_add_redir(fs->disk, part->part_offset + part->sborg_offset, part->sb_size,
          part->part_offset + part->sb_offset, NULL);
      fs->redirected = 1;
    }
  }
  else
  {
    fs->list_part = fs->disk->arch->read_part(fs->disk, 0, 0);
    for(element = fs->list_part; element != NULL; element = element->next)
    {
      partition_t *part = element->part;
      if(part->part_offset == start * fs->disk->sector_size && part->part_size == size &&
          (fs->partition == NULL || fs->partition->upart_type == UP_UNK))
        fs->partition = part;
    }
  }
  if(fs->partition == NULL)
  {
    *code = "no_partition";
    *message = "That partition isn't on the drive any more. Open the drive again and choose it.";
    fs_close(fs);
    return -1;
  }
  fs->dir.local_dir = NULL;
  {
    const upart_type_t treat = treat_as_type(text_param(params, "treat_as"));
    if(treat != UP_UNK)
    {
      log_info("Read as (chosen): %s\n", text_param(params, "treat_as"));
      fs->partition->upart_type = treat;
    }
    fs->forced = treat != UP_UNK;
  }
  switch(dir_init(fs, flag(params, "system")))
  {
    case DIR_PART_OK:
      fs->open = 1;
      return 0;
    case DIR_PART_ENOSYS:
      *code = "not_built";
      *message = "This copy of Salvor can't read this filesystem's folders: it was built without "
        "the library it needs. Deep scan can still find files on it.";
      break;
    case DIR_PART_EIO:
      *code = "damaged";
      *message = fs->forced
        ? "Salvor can't read this partition as the filesystem you chose: it isn't one, or it's "
          "damaged. Try another, or let Salvor read it as it is. Deep scan can still find files on it."
        : "Salvor can't read this filesystem's folders: it seems damaged. Deep scan can "
          "still find files on it.";
      break;
    default:
      *code = "unsupported";
      *message = "Salvor can't show the files of this kind of partition: only FAT, exFAT, NTFS "
        "and ext2/3/4. Deep scan can still find files on it.";
      break;
  }
  fs_close(fs);
  return -1;
}

/* Which entries a listing shows: deleted ones (FAT, exFAT, ext), NTFS's data streams
   and its system files (TestDisk's h key, and Expert mode). */
static void set_listing(fs_t *fs, const cJSON *params)
{
  unsigned int param = fs->dir.param & (FLAG_LIST_MASK12 | FLAG_LIST_MASK16 | FLAG_LIST_PATHNAME);
  if(flag(params, "deleted") && (fs->dir.capabilities & CAPA_LIST_DELETED) != 0)
    param |= FLAG_LIST_DELETED;
  if(flag(params, "streams") && (fs->dir.capabilities & CAPA_LIST_ADS) != 0)
    param |= FLAG_LIST_ADS;
  if(flag(params, "system"))
    param |= FLAG_LIST_SYSTEM;
  fs->dir.param = param;
}

static int is_dot(const char *name)
{
  return strcmp(name, ".") == 0 || strcmp(name, "..") == 0;
}

static const char *kind_of(const unsigned int mode)
{
  if(LINUX_S_ISDIR(mode))
    return "folder";
  if(LINUX_S_ISREG(mode))
    return "file";
  if(LINUX_S_ISLNK(mode))
    return "link";
  return "other";
}

static cJSON *entry_json(const file_info_t *file)
{
  cJSON *entry = cJSON_CreateObject();
  cJSON_AddItemToObject(entry, "name", proto_text(file->name));
  cJSON_AddNumberToObject(entry, "inode", file->st_ino);
  cJSON_AddStringToObject(entry, "kind", kind_of(file->st_mode));
  cJSON_AddNumberToObject(entry, "size", (double)file->st_size);
  if(file->td_mtime > 0)
    cJSON_AddNumberToObject(entry, "time", (double)file->td_mtime);
  cJSON_AddNumberToObject(entry, "mode", file->st_mode);
  if((file->status & FILE_STATUS_DELETED) != 0)
    cJSON_AddTrueToObject(entry, "deleted");
  if((file->status & FILE_STATUS_ADS) != 0)
    cJSON_AddTrueToObject(entry, "stream");
  return entry;
}

/* ---- list_dir ------------------------------------------------------------------------ */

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

static void list(const cJSON *params)
{
  const cJSON *inode = cJSON_GetObjectItemCaseSensitive(params, "inode");
  const char *code = NULL;
  const char *message = NULL;
  char error[512];
  file_info_t dir_list;
  struct td_list_head *walker;
  unsigned long int folder;
  cJSON *result;
  cJSON *entries;
  cJSON *capabilities;
  fs_t fs;
  if(fs_open(params, &fs, &code, &message) < 0)
  {
    reply(NULL, code, message);
    return;
  }
  /* Listing writes nothing; it reads as the user all the same, once the drive is open. */
  if(drop_to_user(error, sizeof(error)) < 0)
  {
    reply(NULL, "open_failed", error);
    fs_close(&fs);
    return;
  }
  set_listing(&fs, params);
  folder = inode != NULL ? (unsigned long int)inode->valuedouble : fs.dir.current_inode;
  result = cJSON_CreateObject();
  cJSON_AddNumberToObject(result, "root", fs.dir.current_inode);
  cJSON_AddNumberToObject(result, "inode", folder);
  capabilities = cJSON_AddObjectToObject(result, "can_show");
  cJSON_AddBoolToObject(capabilities, "deleted", (fs.dir.capabilities & CAPA_LIST_DELETED) != 0);
  cJSON_AddBoolToObject(capabilities, "streams", (fs.dir.capabilities & CAPA_LIST_ADS) != 0);
  entries = cJSON_AddArrayToObject(result, "entries");
  TD_INIT_LIST_HEAD(&dir_list.list);
  if(fs.dir.get_dir(fs.disk, fs.partition, &fs.dir, folder, &dir_list) < 0)
  {
    delete_list_file(&dir_list);
    cJSON_Delete(result);
    reply(NULL, "damaged", "Salvor couldn't read this folder: that part of the filesystem seems damaged.");
    fs_close(&fs);
    return;
  }
  td_list_for_each(walker, &dir_list.list)
  {
    const file_info_t *file = td_list_entry_const(walker, const file_info_t, list);
    if(file->name != NULL && !is_dot(file->name))
      cJSON_AddItemToArray(entries, entry_json(file));
  }
  delete_list_file(&dir_list);
  fs_close(&fs);
  reply(result, NULL, NULL);
}

int files_list_worker(void)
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
  if(!cJSON_IsObject(request) || files_list_check(request, &error) < 0)
    reply(NULL, "bad_params", error != NULL ? error : "The folder to list didn't arrive.");
  else
    list(request);
  cJSON_Delete(request);
  return 0;
}

/* ---- copy_files ---------------------------------------------------------------------- */

typedef struct
{
  fs_t fs;
  const char *destination;
  char staging[4200];        /* Salvor's own folder inside the destination */
  int keep_folders;
  /* Counted first, then copied. */
  int counting;
  unsigned int files;
  unsigned int files_done;
  uint64_t bytes;
  uint64_t bytes_done;
  char current[DIR_NAME_LEN * 2]; /* what is being counted or copied; "" for nothing */
  time_t sent;
  /* How it went. */
  unsigned int copied;
  unsigned int partial;
  unsigned int failures;
  cJSON *failed;
  const char *end;           /* NULL while all is well, or no_space / cannot_write */
  char end_message[600];
} copy_t;

static int stopping(void)
{
  return __atomic_load_n(&stop_requested, __ATOMIC_SEQ_CST);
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
  __atomic_store_n(&stop_requested, 1, __ATOMIC_SEQ_CST);
}

static void send_progress(copy_t *c, const int always)
{
  const time_t now = time(NULL);
  cJSON *msg;
  if(!always && now == c->sent)
    return;
  c->sent = now;
  msg = cJSON_CreateObject();
  cJSON_AddStringToObject(msg, "event", "job_progress");
  cJSON_AddStringToObject(msg, "phase", c->counting ? "counting" : "copying");
  cJSON_AddNumberToObject(msg, "files", c->files);
  cJSON_AddNumberToObject(msg, "bytes", (double)c->bytes);
  cJSON_AddNumberToObject(msg, "files_done", c->files_done);
  cJSON_AddNumberToObject(msg, "bytes_done", (double)c->bytes_done);
  if(c->current[0] != '\0')
    cJSON_AddItemToObject(msg, "current", proto_text(c->current));
  hooks_flush();
  proto_send(&worker, msg);
}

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

static void note_failure(copy_t *c, const char *path, const char *reason)
{
  c->failures++;
  if(cJSON_GetArraySize(c->failed) < MAX_FAILURES)
  {
    cJSON *f = cJSON_CreateObject();
    cJSON_AddItemToObject(f, "path", proto_text(path));
    cJSON_AddStringToObject(f, "reason", reason);
    cJSON_AddItemToArray(c->failed, f);
  }
}

/* One name from the partition, as a name a file can have on Linux and Windows, on any
   filesystem: characters Windows refuses become _, so do control characters; no name
   ends in a dot or a space; Windows' device names (CON, NUL, COM1…) get a _ in front;
   long names are cut at a whole character. */
static void local_name(const char *in, char *out, const size_t size)
{
  static const char *const devices[] = { "con", "prn", "aux", "nul", "com1", "com2", "com3",
    "com4", "com5", "com6", "com7", "com8", "com9", "lpt1", "lpt2", "lpt3", "lpt4", "lpt5",
    "lpt6", "lpt7", "lpt8", "lpt9", NULL };
  const size_t most = size - 2 < NAME_MAX_BYTES ? size - 2 : NAME_MAX_BYTES;
  char stem[8];
  size_t n = 0;
  size_t i;
  for(i = 0; in[i] != '\0' && n < most; i++)
  {
    const unsigned char ch = (unsigned char)in[i];
    out[n++] = ch < 32 || ch == 127 || strchr("/\\:*?\"<>|", ch) != NULL ? '_' : (char)ch;
  }
  /* Cut at a whole UTF-8 character. */
  if(in[i] != '\0')
    while(n > 0 && ((unsigned char)out[n - 1] & 0xC0) == 0x80)
      n--;
  if(n > 0 && ((unsigned char)out[n - 1] & 0xC0) == 0xC0 && in[i] != '\0')
    n--;
  out[n] = '\0';
  while(n > 0 && (out[n - 1] == '.' || out[n - 1] == ' '))
    out[--n] = '\0';
  if(n == 0)
  {
    snprintf(out, size, "_");
    return;
  }
  for(i = 0; i < sizeof(stem) - 1 && out[i] != '\0' && out[i] != '.'; i++)
    stem[i] = (char)tolower((unsigned char)out[i]);
  stem[i] = '\0';
  if(out[i] == '\0' || out[i] == '.')
  {
    unsigned int d;
    for(d = 0; devices[d] != NULL; d++)
      if(strcmp(stem, devices[d]) == 0 && n + 1 < size)
      {
        memmove(out + 1, out, n + 1);
        out[0] = '_';
        break;
      }
  }
}

static void join(char *out, const size_t size, const char *folder, const char *name)
{
  const size_t len = strlen(folder);
  snprintf(out, size, "%s%s%s", folder, len > 0 && (folder[len - 1] == '/' || folder[len - 1] == '\\') ? "" : "/", name);
}

/* The folder for name inside folder: made, or the one there already. A file with that
   name gets the folder a free name beside it. 0 with *out set, or -1. */
static int make_folder(const char *folder, const char *name, char *out, const size_t size)
{
  unsigned int n;
  for(n = 1; n < 1000; n++)
  {
    char numbered[NAME_MAX_BYTES + 16];
    if(n == 1)
      snprintf(numbered, sizeof(numbered), "%s", name);
    else
      snprintf(numbered, sizeof(numbered), "%s (%u)", name, n);
    join(out, size, folder, numbered);
    if(platform_make_folder(out) == 0 || platform_is_folder(out))
      return 0;
    if(errno != EEXIST)
      return -1;
  }
  return -1;
}

/* Reserves a free name for a file in folder, "name (2).ext" when name is taken. */
static int reserve_name(const char *folder, const char *name, char *out, const size_t size)
{
  const char *dot = strrchr(name, '.');
  const size_t stem = dot != NULL && dot != name ? (size_t)(dot - name) : strlen(name);
  unsigned int n;
  for(n = 1; n < 10000; n++)
  {
    char numbered[NAME_MAX_BYTES + 16];
    int fd;
    if(n == 1)
      snprintf(numbered, sizeof(numbered), "%s", name);
    else
      snprintf(numbered, sizeof(numbered), "%.*s (%u)%s", (int)stem, name, n, name + stem);
    join(out, size, folder, numbered);
    fd = platform_create_file(out);
    if(fd >= 0)
    {
      close(fd);
      return 0;
    }
    if(errno != EEXIST)
      return -1;
  }
  errno = EEXIST;
  return -1;
}

static const char *copy_problem(const copy_file_t result)
{
  switch(result)
  {
    case CP_STAT_FAILED:
    case CP_OPEN_FAILED: return "unreadable";
    case CP_READ_FAILED: return "partly_read";
    case CP_CREATE_FAILED: return "cannot_write";
    case CP_NOSPACE: return "no_space";
    case CP_CLOSE_FAILED: return "cannot_write";
    case CP_NOMEM: return "out_of_memory";
    default: return "failed";
  }
}

static copy_file_t copy_staged(copy_t *c, const file_info_t *file, const char *path, const char *folder);

/* Copies one file into folder (a folder on this computer). Counted as done whatever
   happens, so progress only goes forward. */
static void copy_one(copy_t *c, const file_info_t *file, const char *path, const char *folder)
{
  copy_file_t result;
  snprintf(c->current, sizeof(c->current), "%s", path);
  send_progress(c, 0);
  result = copy_staged(c, file, path, folder);
  if(result == CP_OK)
    c->copied++;
  else if(result == CP_READ_FAILED)
    c->partial++;
  c->files_done++;
  c->bytes_done += file->st_size;
  send_progress(c, 0);
}

static copy_file_t undelete_staged(copy_t *c, const file_info_t *file, const char *path, const char *folder);

static copy_file_t copy_staged(copy_t *c, const file_info_t *file, const char *path, const char *folder)
{
  char staged[4300];
  char target[4400];
  char name[NAME_MAX_BYTES + 8];
  const char *stream = (file->status & FILE_STATUS_ADS) != 0 ? strrchr(file->name, ':') : NULL;
  copy_file_t result;
  if((file->status & ITEM_UNDELETE) != 0)
    return undelete_staged(c, file, path, folder);
  /* TestDisk writes it to local_dir + current_directory: Salvor's folder and a fixed
     name, with an NTFS data stream's name after a colon, which is how ntfs_copy knows
     which stream to read. */
#ifdef _WIN32
  stream = NULL;
#endif
  snprintf(c->fs.dir.current_directory, sizeof(c->fs.dir.current_directory), "/f%s", stream != NULL ? stream : "");
  c->fs.dir.local_dir = c->staging;
  join(staged, sizeof(staged), c->staging, c->fs.dir.current_directory + 1);
  result = c->fs.dir.copy_file(c->fs.disk, c->fs.partition, &c->fs.dir, file);
  c->fs.dir.local_dir = NULL;
  if(result != CP_OK && result != CP_READ_FAILED)
  {
    platform_remove_file(staged);
    note_failure(c, path, copy_problem(result));
    if(result == CP_NOSPACE)
    {
      c->end = "no_space";
      snprintf(c->end_message, sizeof(c->end_message), "The destination is full.");
    }
    else if(result == CP_CREATE_FAILED || result == CP_CLOSE_FAILED)
    {
      c->end = "cannot_write";
      snprintf(c->end_message, sizeof(c->end_message), "Salvor can't write to the destination folder.");
    }
    return result;
  }
  local_name(file->name, name, sizeof(name));
  if(reserve_name(folder, name, target, sizeof(target)) < 0 || platform_move_over(staged, target) < 0)
  {
    platform_remove_file(staged);
    note_failure(c, path, "cannot_write");
    c->end = "cannot_write";
    snprintf(c->end_message, sizeof(c->end_message), "Salvor can't write to the destination folder.");
    return CP_CREATE_FAILED;
  }
  /* What could be read is kept, as TestDisk keeps it, and the file is listed. */
  if(result == CP_READ_FAILED)
    note_failure(c, path, "partly_read");
  return result;
}

/* Moves every file NTFS undelete wrote under from (it may make one folder, named after
   the file's parent) into target, each with a free name; *moved counts them. */
static int move_out(const char *from, const char *target, const unsigned int depth, unsigned int *moved)
{
  DIR *d = opendir(from);
  struct dirent *e;
  int res = 0;
  if(d == NULL)
    return -1;
  while((e = readdir(d)) != NULL)
  {
    char inner[4400];
    struct stat st;
    if(is_dot(e->d_name))
      continue;
    join(inner, sizeof(inner), from, e->d_name);
    if(stat(inner, &st) < 0)
      continue;
    if(S_ISDIR(st.st_mode))
    {
      if(depth >= 2 || move_out(inner, target, depth + 1, moved) < 0)
        res = -1;
      platform_remove_folder(inner);
    }
    else
    {
      char name[NAME_MAX_BYTES + 8];
      char final[4400];
      local_name(e->d_name, name, sizeof(name));
      if(reserve_name(target, name, final, sizeof(final)) < 0 || platform_move_over(inner, final) < 0)
      {
        platform_remove_file(inner);
        res = -1;
      }
      else
        (*moved)++;
    }
  }
  closedir(d);
  return res;
}

/* A deleted NTFS file (ntfs_deleted), recovered by TestDisk's NTFS undelete into a
   folder of Salvor's own, then moved into folder: the file, and each of its named data
   streams as "name_stream". */
static copy_file_t undelete_staged(copy_t *c, const file_info_t *file, const char *path, const char *folder)
{
  char staged[4300];
  unsigned int moved = 0;
  int res;
  join(staged, sizeof(staged), c->staging, "u");
  if(platform_make_folder(staged) < 0 && !platform_is_folder(staged))
  {
    note_failure(c, path, "cannot_write");
    c->end = "cannot_write";
    snprintf(c->end_message, sizeof(c->end_message), "Salvor can't write to the destination folder.");
    return CP_CREATE_FAILED;
  }
  res = ntfs_udl_undelete(&c->fs.dir, file->st_ino, staged);
  if(move_out(staged, folder, 0, &moved) < 0)
  {
    note_failure(c, path, "cannot_write");
    c->end = "cannot_write";
    snprintf(c->end_message, sizeof(c->end_message), "Salvor can't write to the destination folder.");
    return CP_CREATE_FAILED;
  }
  if(res == -2)
  {
    note_failure(c, path, "not_built");
    return CP_OPEN_FAILED;
  }
  if(res < 0 || moved == 0)
  {
    note_failure(c, path, "unreadable");
    return CP_OPEN_FAILED;
  }
  return CP_OK;
}

static void walk(copy_t *c, const file_info_t *file, const char *path, const char *folder,
    unsigned long int *parents, const unsigned int depth);

/* A folder's contents, into folder; parents are the folders it's inside, so a folder
   that points back at one of them is skipped. */
static void walk_folder(copy_t *c, const unsigned long int inode, const char *path, const char *folder,
    unsigned long int *parents, const unsigned int depth)
{
  file_info_t dir_list;
  struct td_list_head *walker;
  unsigned int i;
  if(depth >= MAX_DEPTH)
  {
    if(!c->counting)
      note_failure(c, path, "too_deep");
    return;
  }
  for(i = 0; i < depth; i++)
    if(parents[i] == inode)
      return;
  parents[depth] = inode;
  TD_INIT_LIST_HEAD(&dir_list.list);
  if(c->fs.dir.get_dir(c->fs.disk, c->fs.partition, &c->fs.dir, inode, &dir_list) < 0)
  {
    if(!c->counting)
      note_failure(c, path, "unreadable");
    delete_list_file(&dir_list);
    return;
  }
  td_list_for_each(walker, &dir_list.list)
  {
    const file_info_t *child = td_list_entry_const(walker, const file_info_t, list);
    char child_path[DIR_NAME_LEN * 2];
    if(child->name == NULL || is_dot(child->name))
      continue;
    if(stopping() || c->end != NULL)
      break;
    snprintf(child_path, sizeof(child_path), "%s%s%s", path, strcmp(path, "/") == 0 ? "" : "/", child->name);
    walk(c, child, child_path, folder, parents, depth + 1);
  }
  delete_list_file(&dir_list);
}

static void walk(copy_t *c, const file_info_t *file, const char *path, const char *folder,
    unsigned long int *parents, const unsigned int depth)
{
  if(LINUX_S_ISDIR(file->st_mode))
  {
    char name[NAME_MAX_BYTES + 8];
    char inside[4400];
    if(c->counting)
    {
      snprintf(c->current, sizeof(c->current), "%s", path);
      send_progress(c, 0);
      walk_folder(c, file->st_ino, path, folder, parents, depth);
      return;
    }
    local_name(file->name, name, sizeof(name));
    if(make_folder(folder, name, inside, sizeof(inside)) < 0)
    {
      note_failure(c, path, "cannot_write");
      c->end = "cannot_write";
      snprintf(c->end_message, sizeof(c->end_message), "Salvor can't write to the destination folder.");
      return;
    }
    walk_folder(c, file->st_ino, path, inside, parents, depth);
  }
  else if(LINUX_S_ISREG(file->st_mode))
  {
    if(c->counting)
    {
      c->files++;
      c->bytes += file->st_size;
      return;
    }
    copy_one(c, file, path, folder);
  }
  /* Links and devices aren't copied, as in TestDisk. */
}

/* Where an item goes: its folders from the partition's root recreated in the
   destination (TestDisk's way), or straight into it. */
static int item_folder(copy_t *c, const char *path, char *out, const size_t size)
{
  char part[DIR_NAME_LEN];
  const char *p = path;
  snprintf(out, size, "%s", c->destination);
  if(!c->keep_folders)
    return 0;
  for(;;)
  {
    const char *slash;
    size_t len;
    char name[NAME_MAX_BYTES + 8];
    char made[4400];
    while(*p == '/')
      p++;
    slash = strchr(p, '/');
    if(slash == NULL)
      return 0;      /* the last part is the item itself */
    len = (size_t)(slash - p);
    if(len >= sizeof(part))
      len = sizeof(part) - 1;
    memcpy(part, p, len);
    part[len] = '\0';
    local_name(part, name, sizeof(name));
    join(made, sizeof(made), out, name);
    if(platform_make_folder(made) < 0 && !platform_is_folder(made))
      return -1;
    snprintf(out, size, "%s", made);
    p = slash;
  }
}

static void item_info(const cJSON *item, file_info_t *file)
{
  const cJSON *size = cJSON_GetObjectItemCaseSensitive(item, "size");
  const cJSON *when = cJSON_GetObjectItemCaseSensitive(item, "time");
  const cJSON *mode = cJSON_GetObjectItemCaseSensitive(item, "mode");
  const int folder = strcmp(cJSON_GetObjectItemCaseSensitive(item, "kind")->valuestring, "folder") == 0;
  memset(file, 0, sizeof(*file));
  file->name = cJSON_GetObjectItemCaseSensitive(item, "name")->valuestring;
  file->st_ino = (uint32_t)cJSON_GetObjectItemCaseSensitive(item, "inode")->valuedouble;
  file->st_size = cJSON_IsNumber(size) ? (uint64_t)size->valuedouble : 0;
  file->td_mtime = file->td_atime = file->td_ctime = cJSON_IsNumber(when) ? (time_t)when->valuedouble : 0;
  /* The kind decides; the rest of the mode (ext's permissions) is kept when given. */
  file->st_mode = (cJSON_IsNumber(mode) ? (uint32_t)mode->valuedouble & ~LINUX_S_IFMT : LINUX_S_IRUGO | LINUX_S_IWUSR) |
    (folder ? LINUX_S_IFDIR : LINUX_S_IFREG);
  if(flag(item, "deleted"))
    file->status |= FILE_STATUS_DELETED;
  if(flag(item, "stream"))
    file->status |= FILE_STATUS_ADS;
  if(flag(item, "undelete"))
    file->status |= ITEM_UNDELETE;
}

static void copy_run(const cJSON *request)
{
  const cJSON *items = cJSON_GetObjectItemCaseSensitive(request, "items");
  const char *code = NULL;
  const char *message = NULL;
  unsigned long int parents[MAX_DEPTH + 1];
  const cJSON *item;
  char error[512];
  cJSON *details;
  copy_t c;
  memset(&c, 0, sizeof(c));
  c.destination = text_param(request, "destination");
  c.keep_folders = !cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(request, "keep_folders"));
  if(fs_open(request, &c.fs, &code, &message) < 0)
  {
    finished("failed", message, NULL);
    return;
  }
  /* The drive stays open as it was opened; everything is written as the user. */
  if(drop_to_user(error, sizeof(error)) < 0)
  {
    finished("failed", error, NULL);
    fs_close(&c.fs);
    return;
  }
  set_listing(&c.fs, request);
  snprintf(c.staging, sizeof(c.staging), "%s%s.salvor-copying-%ld", c.destination,
      c.destination[strlen(c.destination) - 1] == '/' || c.destination[strlen(c.destination) - 1] == '\\' ? "" : "/",
      (long)getpid());
  if(platform_make_folder(c.staging) < 0 && !platform_is_folder(c.staging))
  {
    finished("cannot_write", "Salvor can't write to the destination folder.", NULL);
    fs_close(&c.fs);
    return;
  }
  c.failed = cJSON_CreateArray();
  /* Count first, so progress can say how far along it is. */
  c.counting = 1;
  cJSON_ArrayForEach(item, items)
  {
    file_info_t file;
    if(stopping())
      break;
    item_info(item, &file);
    walk(&c, &file, cJSON_GetObjectItemCaseSensitive(item, "path")->valuestring, c.destination, parents, 0);
  }
  c.counting = 0;
  c.current[0] = '\0';
  send_progress(&c, 1);
  cJSON_ArrayForEach(item, items)
  {
    file_info_t file;
    char folder[4400];
    const char *path = cJSON_GetObjectItemCaseSensitive(item, "path")->valuestring;
    if(stopping() || c.end != NULL)
      break;
    item_info(item, &file);
    if(item_folder(&c, path, folder, sizeof(folder)) < 0)
    {
      note_failure(&c, path, "cannot_write");
      c.end = "cannot_write";
      snprintf(c.end_message, sizeof(c.end_message), "Salvor can't write to the destination folder.");
      break;
    }
    walk(&c, &file, path, folder, parents, 0);
  }
  c.current[0] = '\0';
  send_progress(&c, 1);
  {
    char staged[4300];
    join(staged, sizeof(staged), c.staging, "f");
    platform_remove_file(staged);
    join(staged, sizeof(staged), c.staging, "u");
    platform_remove_folder(staged);
    platform_remove_folder(c.staging);
  }
  fs_close(&c.fs);
  details = cJSON_CreateObject();
  cJSON_AddNumberToObject(details, "copied", c.copied);
  cJSON_AddNumberToObject(details, "partial", c.partial);
  cJSON_AddNumberToObject(details, "failures", c.failures);
  cJSON_AddNumberToObject(details, "files", c.files);
  cJSON_AddNumberToObject(details, "bytes", (double)c.bytes_done);
  cJSON_AddItemToObject(details, "destination", proto_text(c.destination));
  cJSON_AddItemToObject(details, "failed", c.failed);
  if(c.end != NULL)
    finished(c.end, c.end_message, details);
  else
    finished(stopping() ? "stopped" : "completed", NULL, details);
}

/* A job's worker: its params on the first line, "stop" (or the engine going) later. */
static int job_worker(int (*check)(const cJSON *, const char **), void (*run)(const cJSON *),
    const char *missing)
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
  if(!cJSON_IsObject(request) || check(request, &error) < 0)
  {
    finished("failed", error != NULL ? error : missing, NULL);
    cJSON_Delete(request);
    return 1;
  }
  static salvor_thread_t *volatile watcher;   /* runs until the worker ends */
  watcher = thread_start(watch_for_stop, NULL);
  if(watcher == NULL)
  {
    finished("failed", "Salvor couldn't start the job.", NULL);
    cJSON_Delete(request);
    return 1;
  }
  run(request);
  cJSON_Delete(request);
  return 0;
}

int files_copy_worker(void)
{
  return job_worker(files_copy_check, copy_run, "The files to copy didn't arrive.");
}

/* ---- ntfs_deleted -------------------------------------------------------------------- */

int files_ntfs_deleted_check(const cJSON *params, const char **error)
{
  return source_check(params, error);
}

static time_t scan_sent;

static void scan_progress(const char *site, uint64_t done, uint64_t total)
{
  const time_t now = time(NULL);
  cJSON *msg;
  (void)site;
  if(now == scan_sent)
    return;
  scan_sent = now;
  msg = cJSON_CreateObject();
  cJSON_AddStringToObject(msg, "event", "job_progress");
  cJSON_AddStringToObject(msg, "phase", "scanning");
  cJSON_AddNumberToObject(msg, "done", (double)done);
  cJSON_AddNumberToObject(msg, "total", (double)total);
  hooks_flush();
  proto_send(&worker, msg);
}

static int scan_stop(const char *site)
{
  (void)site;
  return stopping();
}

static int by_inode(const void *a, const void *b)
{
  const file_info_t *x = *(const file_info_t *const *)a;
  const file_info_t *y = *(const file_info_t *const *)b;
  if(x->st_ino != y->st_ino)
    return x->st_ino < y->st_ino ? -1 : 1;
  return strcmp(x->name, y->name);
}

/* TestDisk names a found file "parent/name" (the parent folder's name, when known)
   and its named streams "parent/name:stream". */
static cJSON *deleted_entry(const file_info_t *const *group, const unsigned int count)
{
  const file_info_t *first = group[0];
  cJSON *entry = cJSON_CreateObject();
  const char *slash;
  const char *colon;
  char name[DIR_NAME_LEN];
  unsigned int i;
  for(i = 0; i < count; i++)
  {
    const char *base = strrchr(group[i]->name, '/');
    if(strchr(base != NULL ? base : group[i]->name, ':') == NULL)
    {
      first = group[i];
      break;
    }
  }
  slash = strrchr(first->name, '/');
  colon = strchr(slash != NULL ? slash : first->name, ':');
  snprintf(name, sizeof(name), "%.*s", (int)(colon != NULL ? (size_t)(colon - (slash != NULL ? slash + 1 : first->name)) :
        strlen(slash != NULL ? slash + 1 : first->name)), slash != NULL ? slash + 1 : first->name);
  cJSON_AddNumberToObject(entry, "inode", first->st_ino);
  cJSON_AddItemToObject(entry, "name", proto_text(name));
  if(slash != NULL)
  {
    char parent[DIR_NAME_LEN];
    snprintf(parent, sizeof(parent), "%.*s", (int)(slash - first->name), first->name);
    cJSON_AddItemToObject(entry, "folder", proto_text(parent));
  }
  cJSON_AddStringToObject(entry, "kind", LINUX_S_ISDIR(first->st_mode) ? "folder" : "file");
  cJSON_AddNumberToObject(entry, "size", (double)first->st_size);
  if(first->td_mtime > 0)
    cJSON_AddNumberToObject(entry, "time", (double)first->td_mtime);
  if(count > 1)
    cJSON_AddNumberToObject(entry, "streams", count - 1);
  return entry;
}

static void ntfs_deleted_run(const cJSON *request)
{
  const char *code = NULL;
  const char *message = NULL;
  file_info_t dir_list;
  struct td_list_head *walker;
  const file_info_t **all = NULL;
  unsigned int count = 0;
  unsigned int i;
  cJSON *details;
  cJSON *entries;
  fs_t fs;
  int res;
  if(fs_open(request, &fs, &code, &message) < 0)
  {
    finished("failed", message, NULL);
    return;
  }
  if(fs.kind == NULL || strcmp(fs.kind, "ntfs") != 0)
  {
    finished("failed", "Finding deleted files this way only works on NTFS. On FAT, exFAT and ext, "
        "the Files tab shows deleted files itself (Show deleted files).", NULL);
    fs_close(&fs);
    return;
  }
  hooks_set_progress(scan_progress);
  hooks_set_stop(scan_stop);
  TD_INIT_LIST_HEAD(&dir_list.list);
  res = ntfs_udl_scan(&fs.dir, &dir_list);
  hooks_set_progress(NULL);
  hooks_set_stop(NULL);
  if(res < 0)
  {
    finished("failed", res == -2 ? "This copy of Salvor was built without NTFS support." :
        "Salvor couldn't read this NTFS partition's file records.", NULL);
    delete_list_file(&dir_list);
    fs_close(&fs);
    return;
  }
  td_list_for_each(walker, &dir_list.list)
    count++;
  all = count > 0 ? malloc(count * sizeof(*all)) : NULL;
  i = 0;
  if(all != NULL)
    td_list_for_each(walker, &dir_list.list)
      all[i++] = td_list_entry_const(walker, const file_info_t, list);
  else
    count = 0;
  qsort(all, count, sizeof(*all), by_inode);
  details = cJSON_CreateObject();
  entries = cJSON_AddArrayToObject(details, "entries");
  for(i = 0; i < count;)
  {
    unsigned int n = 1;
    while(i + n < count && all[i + n]->st_ino == all[i]->st_ino)
      n++;
    cJSON_AddItemToArray(entries, deleted_entry(&all[i], n));
    i += n;
  }
  cJSON_AddNumberToObject(details, "count", cJSON_GetArraySize(entries));
  free(all);
  delete_list_file(&dir_list);
  fs_close(&fs);
  finished(stopping() ? "stopped" : "completed", NULL, details);
}

int files_ntfs_deleted_worker(void)
{
  return job_worker(files_ntfs_deleted_check, ntfs_deleted_run, "The partition to search didn't arrive.");
}

/* ---- save_file_list ------------------------------------------------------------------ */

static int parent_folder(const char *file, char *out, const size_t size)
{
  const char *slash = strrchr(file, '/');
#ifdef _WIN32
  const char *back = strrchr(file, '\\');
  if(back != NULL && (slash == NULL || back > slash))
    slash = back;
#endif
  if(slash == NULL)
    return -1;
  snprintf(out, size, "%.*s", (int)(slash == file ? 1 : slash - file), file);
  return 0;
}

int files_save_list_check(const cJSON *params, const char **error)
{
  const char *file = text_param(params, "file");
  char folder[4200];
  if(source_check(params, error) < 0)
    return -1;
  if(file == NULL || parent_folder(file, folder, sizeof(folder)) < 0 || !platform_is_folder(folder) ||
      platform_is_folder(file))
  {
    *error = "file must be the full path of the list to write, in a folder that exists.";
    return -1;
  }
  return 0;
}

typedef struct
{
  fs_t fs;
  FILE *out;
  unsigned int files;
  unsigned int folders;
  unsigned int unreadable;
  const char *current;
  time_t sent;
  int write_error;
} listing_t;

static void listing_progress(listing_t *l, const int always)
{
  const time_t now = time(NULL);
  cJSON *msg;
  if(!always && now == l->sent)
    return;
  l->sent = now;
  msg = cJSON_CreateObject();
  cJSON_AddStringToObject(msg, "event", "job_progress");
  cJSON_AddStringToObject(msg, "phase", "listing");
  cJSON_AddNumberToObject(msg, "files", l->files);
  cJSON_AddNumberToObject(msg, "folders", l->folders);
  if(l->current != NULL)
    cJSON_AddItemToObject(msg, "current", proto_text(l->current));
  hooks_flush();
  proto_send(&worker, msg);
}

/* One field of a CSV line, in quotes, with quotes in it doubled. */
static void csv_text(FILE *out, const char *text)
{
  fputc('"', out);
  for(; *text != '\0'; text++)
  {
    if(*text == '"')
      fputc('"', out);
    fputc(*text, out);
  }
  fputc('"', out);
}

static void listing_row(listing_t *l, const file_info_t *file, const char *path)
{
  const char *kind = (file->status & FILE_STATUS_ADS) != 0 ? "stream" : kind_of(file->st_mode);
  char when[40] = "";
  if(file->td_mtime > 0)
  {
    const time_t t = file->td_mtime;
    const struct tm *tm = localtime(&t);
    if(tm != NULL)
      strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", tm);
  }
  csv_text(l->out, path);
  if(LINUX_S_ISDIR(file->st_mode))
    fprintf(l->out, ",,%s,%s,%s\r\n", when, kind, (file->status & FILE_STATUS_DELETED) != 0 ? "yes" : "");
  else
    fprintf(l->out, ",%llu,%s,%s,%s\r\n", (unsigned long long)file->st_size, when, kind,
        (file->status & FILE_STATUS_DELETED) != 0 ? "yes" : "");
  if(ferror(l->out))
    l->write_error = errno != 0 ? errno : EIO;
}

static void listing_walk(listing_t *l, const unsigned long int inode, const char *path,
    unsigned long int *parents, const unsigned int depth)
{
  file_info_t dir_list;
  struct td_list_head *walker;
  unsigned int i;
  if(depth >= MAX_DEPTH)
    return;
  for(i = 0; i < depth; i++)
    if(parents[i] == inode)
      return;
  parents[depth] = inode;
  TD_INIT_LIST_HEAD(&dir_list.list);
  if(l->fs.dir.get_dir(l->fs.disk, l->fs.partition, &l->fs.dir, inode, &dir_list) < 0)
  {
    l->unreadable++;
    delete_list_file(&dir_list);
    return;
  }
  td_list_for_each(walker, &dir_list.list)
  {
    const file_info_t *child = td_list_entry_const(walker, const file_info_t, list);
    char child_path[DIR_NAME_LEN * 2];
    if(child->name == NULL || is_dot(child->name))
      continue;
    if(stopping() || l->write_error != 0)
      break;
    snprintf(child_path, sizeof(child_path), "%s%s%s", path, strcmp(path, "/") == 0 ? "" : "/", child->name);
    listing_row(l, child, child_path);
    if(LINUX_S_ISDIR(child->st_mode) && (child->status & FILE_STATUS_ADS) == 0)
    {
      l->folders++;
      l->current = child_path;
      listing_progress(l, 0);
      listing_walk(l, child->st_ino, child_path, parents, depth + 1);
      l->current = NULL;
    }
    else
      l->files++;
  }
  delete_list_file(&dir_list);
}

static void save_list_run(const cJSON *request)
{
  const char *code = NULL;
  const char *message = NULL;
  const char *file = text_param(request, "file");
  unsigned long int parents[MAX_DEPTH + 1];
  char error[512];
  cJSON *details;
  listing_t l;
  memset(&l, 0, sizeof(l));
  if(fs_open(request, &l.fs, &code, &message) < 0)
  {
    finished("failed", message, NULL);
    return;
  }
  if(drop_to_user(error, sizeof(error)) < 0)
  {
    finished("failed", error, NULL);
    fs_close(&l.fs);
    return;
  }
  set_listing(&l.fs, request);
  l.out = platform_open_to_write(file);
  if(l.out == NULL)
  {
    finished("cannot_write", "Salvor can't write the list there.", NULL);
    fs_close(&l.fs);
    return;
  }
  /* UTF-8, marked as such for spreadsheet programs. */
  fputs("\xEF\xBB\xBF" "Path,Size,Modified,Kind,Deleted\r\n", l.out);
  listing_progress(&l, 1);
  listing_walk(&l, l.fs.dir.current_inode, "/", parents, 0);
  if(fclose(l.out) != 0 && l.write_error == 0)
    l.write_error = errno != 0 ? errno : EIO;
  fs_close(&l.fs);
  listing_progress(&l, 1);
  details = cJSON_CreateObject();
  cJSON_AddNumberToObject(details, "files", l.files);
  cJSON_AddNumberToObject(details, "folders", l.folders);
  cJSON_AddNumberToObject(details, "unreadable", l.unreadable);
  cJSON_AddItemToObject(details, "file", proto_text(file));
  if(l.write_error == ENOSPC)
    finished("no_space", "The drive the list is on is full.", details);
  else if(l.write_error != 0)
    finished("cannot_write", "Salvor couldn't write all of the list.", details);
  else
    finished(stopping() ? "stopped" : "completed", NULL, details);
}

int files_save_list_worker(void)
{
  return job_worker(files_save_list_check, save_list_run, "The partition to list didn't arrive.");
}
