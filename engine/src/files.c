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
#include "log.h"
#include "protocol.h"
#include "hooks.h"
#include "child.h"
#include "platform.h"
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
  if(!optional_bool(params, "deleted") || !optional_bool(params, "streams") || !optional_bool(params, "system"))
  {
    *error = "deleted, streams and system must be true or false.";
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
} fs_t;

/* TestDisk's dir_partition_init (dirpart.c, where it's static), without ReiserFS:
   Salvor doesn't browse it (docs/feature-map.yaml, files.browse). */
static dir_partition_t dir_init(disk_t *disk, const partition_t *partition, const int expert, dir_data_t *dir)
{
  if(is_part_fat(partition) && dir_partition_fat_init(disk, partition, dir, 0) == DIR_PART_OK)
    return DIR_PART_OK;
  if(is_part_ntfs(partition))
  {
    if(dir_partition_ntfs_init(disk, partition, dir, 0, expert) == DIR_PART_OK)
      return DIR_PART_OK;
    if(dir_partition_exfat_init(disk, partition, dir, 0) == DIR_PART_OK)
      return DIR_PART_OK;
  }
  if(is_part_linux(partition) && dir_partition_ext2_init(disk, partition, dir, 0) == DIR_PART_OK)
    return DIR_PART_OK;
  switch(partition->upart_type)
  {
    case UP_FAT12:
    case UP_FAT16:
    case UP_FAT32:
      return dir_partition_fat_init(disk, partition, dir, 0);
    case UP_EXT4:
    case UP_EXT3:
    case UP_EXT2:
      return dir_partition_ext2_init(disk, partition, dir, 0);
    case UP_NTFS:
      return dir_partition_ntfs_init(disk, partition, dir, 0, expert);
    case UP_EXFAT:
      return dir_partition_exfat_init(disk, partition, dir, 0);
    default:
      return DIR_PART_ENOIMP;
  }
}

static void fs_close(fs_t *fs)
{
  if(fs->open && fs->dir.close != NULL)
    fs->dir.close(&fs->dir);
  fs->open = 0;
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
  fs->list_part = fs->disk->arch->read_part(fs->disk, 0, 0);
  for(element = fs->list_part; element != NULL; element = element->next)
  {
    partition_t *part = element->part;
    if(part->part_offset == start * fs->disk->sector_size && part->part_size == size &&
        (fs->partition == NULL || fs->partition->upart_type == UP_UNK))
      fs->partition = part;
  }
  if(fs->partition == NULL)
  {
    *code = "no_partition";
    *message = "That partition isn't on the drive any more. Open the drive again and choose it.";
    fs_close(fs);
    return -1;
  }
  fs->dir.local_dir = NULL;
  switch(dir_init(fs->disk, fs->partition, flag(params, "system"), &fs->dir))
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
      *message = "Salvor can't read this filesystem's folders: it seems damaged. Deep scan can "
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
  const char *current;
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
  if(c->current != NULL)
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
  c->current = path;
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

static copy_file_t copy_staged(copy_t *c, const file_info_t *file, const char *path, const char *folder)
{
  char staged[4300];
  char target[4400];
  char name[NAME_MAX_BYTES + 8];
  const char *stream = (file->status & FILE_STATUS_ADS) != 0 ? strrchr(file->name, ':') : NULL;
  copy_file_t result;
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
      c->current = path;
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
  c.current = NULL;
  send_progress(&c, 1);
  {
    char staged[4300];
    join(staged, sizeof(staged), c.staging, "f");
    platform_remove_file(staged);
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

int files_copy_worker(void)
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
  if(!cJSON_IsObject(request) || files_copy_check(request, &error) < 0)
  {
    finished("failed", error != NULL ? error : "The files to copy didn't arrive.", NULL);
    cJSON_Delete(request);
    return 1;
  }
  if(thread_start(watch_for_stop, NULL) == NULL)
  {
    finished("failed", "Salvor couldn't start copying.", NULL);
    cJSON_Delete(request);
    return 1;
  }
  copy_run(request);
  cJSON_Delete(request);
  return 0;
}
