/*
 * salvor-engine — Repair: TestDisk's own boot sector tools, run on a staging disk.
 *
 * TestDisk's Advanced menu gives each partition its filesystem's boot sector screen
 * (fat32_boot_sector, fat1x_boot_sector, ntfs_boot_sector, exFAT_boot_sector) or, for
 * ext2/3/4 and HFS, its superblock screen (search_superblock, HFS_HFSP_boot_sector).
 * Each screen tests the boot sector and its backup, then offers what makes sense now
 * (ui_menu reports the letters). Repair runs the same functions with their /cmd words,
 * on the drive with the app's pending changes staged: what they write stays staged and
 * comes back as changes, which the app reviews and commits like a partition table.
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
#include "intrf.h"
#include "log.h"
#include "fnctdsk.h"
#include "guid_cmp.h"
#include "fat.h"
#include "ntfs.h"
#include "adv.h"
#include "fat32.h"
#include "fat1x.h"
#include "tntfs.h"
#include "texfat.h"
#include "thfs.h"
#include "ext2_sb.h"
#include "ext2_sbn.h"
#include "cJSON.h"
#include "protocol.h"
#include "hooks.h"
#include "child.h"
#include "changes.h"
#include "staging.h"
#include "sources.h"
#include "partitions.h"
#include "files.h"
#include "repair.h"

/* TestDisk's screen buffer (intrf.c): the text its screens show. */
extern char intr_buffer_screen[MAX_LINES][BUFFER_LINE_LENGTH + 1];
extern int intr_nbr_line;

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

static void finish_job(cJSON *msg)
{
  cJSON_AddStringToObject(msg, "event", "job_finished");
  hooks_flush();
  proto_send(&worker, msg);
}

static void failed(const char *code, const char *message)
{
  cJSON *msg = cJSON_CreateObject();
  cJSON_AddStringToObject(msg, "result", "failed");
  cJSON_AddStringToObject(msg, "code", code);
  cJSON_AddItemToObject(msg, "message", proto_text(message));
  finish_job(msg);
}

/* ---- what TestDisk offers a partition ------------------------------------------------ */

typedef enum { KIND_NONE = 0, KIND_FAT32, KIND_FAT1X, KIND_NTFS, KIND_EXFAT, KIND_HFS, KIND_EXT } kind_t;
static const char *const kind_names[] = { NULL, "fat32", "fat12_16", "ntfs", "exfat", "hfs", "ext" };

/* adv.c's is_hfs and is_hfsp (static there). */
static int is_hfs_partition(const partition_t *p)
{
  if(p->part_type_i386 == P_HFS || p->part_type_i386 == P_HFSP || p->part_type_mac == PMAC_HFS
     || guid_cmp(p->part_type_gpt, GPT_ENT_TYPE_MAC_HFS) == 0)
    return 1;
  return p->upart_type == UP_HFS || p->upart_type == UP_HFSP || p->upart_type == UP_HFSX;
}

/* adv.c's is_linux (static there): where TestDisk offers its superblock search. */
static int is_linux_partition(const partition_t *p)
{
  if(is_part_linux(p))
    return 1;
  switch(p->upart_type)
  {
    case UP_CRAMFS: case UP_EXT2: case UP_EXT3: case UP_EXT4: case UP_JFS:
    case UP_RFS: case UP_RFS2: case UP_RFS3: case UP_RFS4:
    case UP_XFS: case UP_XFS2: case UP_XFS3: case UP_XFS4: case UP_XFS5:
      return 1;
    default:
      return 0;
  }
}

/* The screen TestDisk's Advanced menu gives the partition, in its own order
   (adv_menu_boot_selected, then adv_menu_superblock_selected). */
static kind_t boot_kind(const partition_t *p)
{
  if(is_part_fat32(p))
    return KIND_FAT32;
  if(is_part_fat12(p) || is_part_fat16(p))
    return KIND_FAT1X;
  if(is_part_ntfs(p))
    return p->upart_type == UP_EXFAT ? KIND_EXFAT : KIND_NTFS;
  if(p->upart_type == UP_FAT32)
    return KIND_FAT32;
  if(p->upart_type == UP_FAT12 || p->upart_type == UP_FAT16)
    return KIND_FAT1X;
  if(p->upart_type == UP_NTFS)
    return KIND_NTFS;
  if(p->upart_type == UP_EXFAT)
    return KIND_EXFAT;
  if(is_linux_partition(p))
    return KIND_EXT;
  if(is_hfs_partition(p))
    return KIND_HFS;
  return KIND_NONE;
}

/* A menu letter and what Salvor calls it. */
static const struct
{
  char letter;
  const char *action;
} letters[] = {
  { 'D', "dump" },
  { 'O', "copy_to_backup" },
  { 'B', "copy_from_backup" },
  { 'R', "rebuild" },
  { 'C', "repair_fat" },
  { 'I', "init_root" },
  { 'M', "repair_mft" },
  { 'L', "list" },
};

static cJSON *actions_json(const char *options)
{
  cJSON *list = cJSON_CreateArray();
  size_t i;
  for(i = 0; i < sizeof(letters) / sizeof(letters[0]); i++)
    if(strchr(options, letters[i].letter) != NULL)
      cJSON_AddItemToArray(list, cJSON_CreateString(letters[i].action));
  return list;
}

/* The /cmd words for an action on a kind of partition, and the menu letter that must
   be offered for TestDisk to take them; NULL when the screen has no such action. */
static const char *command_for(const kind_t kind, const char *action, char *letter)
{
  static const struct
  {
    kind_t kind;
    const char *action;
    char letter;
    const char *command;
  } commands[] = {
    { KIND_FAT32, "copy_to_backup", 'O', "originalfat" },
    { KIND_FAT32, "copy_from_backup", 'B', "backupfat" },
    { KIND_FAT32, "rebuild", 'R', "rebuildbs,noconfirm,write" },
    { KIND_FAT32, "repair_fat", 'C', "repairfat" },
    { KIND_FAT1X, "rebuild", 'R', "rebuildbs,noconfirm,write" },
    { KIND_FAT1X, "repair_fat", 'C', "repairfat" },
    { KIND_FAT1X, "init_root", 'I', "initroot" },
    { KIND_NTFS, "copy_to_backup", 'O', "originalntfs" },
    { KIND_NTFS, "copy_from_backup", 'B', "backupntfs" },
    { KIND_NTFS, "rebuild", 'R', "rebuildbs,noconfirm,write" },
    { KIND_NTFS, "repair_mft", 'M', "repairmft" },
    { KIND_EXFAT, "copy_to_backup", 'O', "originalexFAT" },
    { KIND_EXFAT, "copy_from_backup", 'B', "backupexFAT" },
    { KIND_HFS, "copy_to_backup", 'O', "originalhfsp" },
    { KIND_HFS, "copy_from_backup", 'B', "backuphfsp" },
  };
  size_t i;
  for(i = 0; i < sizeof(commands) / sizeof(commands[0]); i++)
  {
    if(commands[i].kind == kind && strcmp(commands[i].action, action) == 0)
    {
      *letter = commands[i].letter;
      return commands[i].command;
    }
  }
  return NULL;
}

/* The options of the first menu shown (before any action) and of the last (after). */
static char options_before[32];
static char options_after[32];
static int menus_shown = 0;

static void on_menu(const char *site, const char *options)
{
  (void)site;
  if(menus_shown++ == 0)
    snprintf(options_before, sizeof(options_before), "%s", options);
  snprintf(options_after, sizeof(options_after), "%s", options);
}

/* Runs the partition's boot sector (or volume header) screen with command, which is
   "" just to look. Its last screen stays in TestDisk's screen buffer. */
static void run_screen(disk_t *disk, partition_t *p, const kind_t kind, const char *command, const unsigned int expert)
{
  char *cmd = strdup(command);
  char *current = cmd;
  options_before[0] = '\0';
  options_after[0] = '\0';
  menus_shown = 0;
  hooks_set_menu(on_menu);
  screen_buffer_reset();
  switch(kind)
  {
    case KIND_FAT32:
      fat32_boot_sector(disk, p, 0, 0, expert, &current);
      break;
    case KIND_FAT1X:
      fat1x_boot_sector(disk, p, 0, 0, expert, &current);
      break;
    case KIND_NTFS:
      ntfs_boot_sector(disk, p, 0, expert, &current);
      break;
    case KIND_EXFAT:
      exFAT_boot_sector(disk, p, &current);
      break;
    case KIND_HFS:
      HFS_HFSP_boot_sector(disk, p, 0, &current);
      break;
    default:
      break;
  }
  hooks_set_menu(NULL);
  free(cmd);
}

/* TestDisk's screen as lines, without the blank lines around it. */
static cJSON *screen_lines(void)
{
  cJSON *lines = cJSON_CreateArray();
  int first = 0;
  int last = intr_nbr_line;
  int i;
  if(last < MAX_LINES && intr_buffer_screen[last][0] != '\0')
    last++;
  if(last > MAX_LINES)
    last = MAX_LINES;
  while(first < last && intr_buffer_screen[first][0] == '\0')
    first++;
  while(last > first && intr_buffer_screen[last - 1][0] == '\0')
    last--;
  for(i = first; i < last; i++)
    cJSON_AddItemToArray(lines, proto_text(intr_buffer_screen[i]));
  return lines;
}

/* "ok" or "bad" from the lines under a heading ("Boot sector", "Backup boot record"…),
   up to the next blank line; NULL when the screen has no such heading. */
static const char *status_under(const cJSON *lines, const int backup)
{
  const cJSON *line;
  int under = 0;
  cJSON_ArrayForEach(line, lines)
  {
    const char *text = cJSON_IsString(line) ? line->valuestring : "";
    if(!under)
    {
      if(backup ? strncmp(text, "Backup ", 7) == 0
                : (strcmp(text, "Boot sector") == 0 || strcmp(text, "Volume header") == 0))
        under = 1;
      continue;
    }
    if(text[0] == '\0')
      return "bad";
    if(strstr(text, "Bad") != NULL)
      return "bad";
    if(strstr(text, "OK") != NULL || strstr(text, "Ok") != NULL)
      return "ok";
  }
  return under ? "bad" : NULL;
}

static cJSON *identical_json(const cJSON *lines)
{
  const cJSON *line;
  int differ = 0;
  cJSON_ArrayForEach(line, lines)
  {
    const char *text = cJSON_IsString(line) ? line->valuestring : "";
    if(strstr(text, "are identical") != NULL)
      return cJSON_CreateTrue();
    if(strstr(text, "not identical") != NULL)
      differ = 1;
  }
  return differ ? cJSON_CreateFalse() : cJSON_CreateNull();
}

/* Where each copy lies, as TestDisk's screens read them. */
static void boot_places(const disk_t *disk, const partition_t *p, const kind_t kind,
    uint64_t *main_at, uint64_t *backup_at, unsigned int *size)
{
  *main_at = p->part_offset;
  *backup_at = 0;
  *size = 0;
  switch(kind)
  {
    case KIND_FAT32:
      *size = 3 * disk->sector_size;
      *backup_at = p->part_offset + 6 * disk->sector_size;
      break;
    case KIND_FAT1X:
      *size = DEFAULT_SECTOR_SIZE;
      break;
    case KIND_NTFS:
      *size = NTFS_BOOT_SECTOR_SIZE;
      if(p->part_size > disk->sector_size)
        *backup_at = p->part_offset + p->part_size - disk->sector_size;
      break;
    case KIND_EXFAT:
      *size = 12 * disk->sector_size;
      *backup_at = p->part_offset + *size;
      break;
    case KIND_HFS:
      *size = 0x200;
      *main_at = p->part_offset + 0x400;
      if(p->part_size > 0x400)
        *backup_at = p->part_offset + p->part_size - 0x400;
      break;
    default:
      break;
  }
}

static cJSON *sector_json(disk_t *disk, const char *name, const uint64_t offset, const unsigned int size)
{
  cJSON *o = cJSON_CreateObject();
  unsigned char *buf = malloc(size);
  cJSON_AddStringToObject(o, "name", name);
  cJSON_AddNumberToObject(o, "offset", (double)offset);
  if(buf != NULL && disk->pread(disk, buf, size, offset) == (int)size)
  {
    char *text = base64_encode(buf, size);
    cJSON_AddStringToObject(o, "bytes", text != NULL ? text : "");
    free(text);
  }
  else
    cJSON_AddNullToObject(o, "bytes");
  free(buf);
  return o;
}

static cJSON *sectors_json(disk_t *disk, const partition_t *p, const kind_t kind)
{
  cJSON *list = cJSON_CreateArray();
  uint64_t main_at;
  uint64_t backup_at;
  unsigned int size;
  boot_places(disk, p, kind, &main_at, &backup_at, &size);
  if(size == 0)
    return list;
  cJSON_AddItemToArray(list, sector_json(disk, "boot", main_at, size));
  if(backup_at != 0)
    cJSON_AddItemToArray(list, sector_json(disk, "backup", backup_at, size));
  return list;
}

/* The state of a partition's boot sector screen, as it is now on disk. */
static void add_state(cJSON *result, disk_t *disk, const partition_t *p, const kind_t kind, const char *options)
{
  cJSON *lines = screen_lines();
  const char *main_status = status_under(lines, 0);
  const char *backup_status = status_under(lines, 1);
  if(main_status != NULL)
    cJSON_AddStringToObject(result, "boot", main_status);
  else
    cJSON_AddNullToObject(result, "boot");
  if(backup_status != NULL)
    cJSON_AddStringToObject(result, "backup", backup_status);
  else
    cJSON_AddNullToObject(result, "backup");
  cJSON_AddItemToObject(result, "identical", identical_json(lines));
  /* Without it TestDisk offers less (FAT32's Backup BS needs to know it's FAT32): the
     boot sector that says is the damaged one. treat_as tells it. */
  cJSON_AddBoolToObject(result, "fs_known", p->upart_type != UP_UNK);
  cJSON_AddItemToObject(result, "actions", actions_json(options));
  cJSON_AddStringToObject(result, "options", options);
  cJSON_AddItemToObject(result, "lines", lines);
  cJSON_AddItemToObject(result, "sectors", sectors_json(disk, p, kind));
}

/* ---- params --------------------------------------------------------------------------- */

static int common_check(const cJSON *params, const int needs_partition, const char **error)
{
  const char *table = NULL;
  const cJSON *changes = cJSON_GetObjectItemCaseSensitive(params, "changes");
  const cJSON *partition = cJSON_GetObjectItemCaseSensitive(params, "partition");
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
  if(cJSON_GetObjectItemCaseSensitive(params, "treat_as") != NULL &&
      !cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(params, "treat_as")) &&
      files_treat_as_type(text_param(params, "treat_as")) == UP_UNK)
  {
    *error = "treat_as must be fat12, fat16, fat32, exfat, ntfs, ext2, ext3 or ext4.";
    return -1;
  }
  if(needs_partition && !cJSON_IsObject(partition))
  {
    *error = "partition must be {start, size} for one in the table, or a partition as check_partitions or a search gave it.";
    return -1;
  }
  return 0;
}

int repair_check_boot_check(const cJSON *params, const char **error)
{
  return common_check(params, 1, error);
}

int repair_superblocks_check(const cJSON *params, const char **error)
{
  return common_check(params, 1, error);
}

static int disk_action(const char *action)
{
  return strcmp(action, "mbr_code") == 0 || strcmp(action, "delete_table") == 0;
}

int repair_stage_check(const cJSON *params, const char **error)
{
  const char *action = text_param(params, "action");
  const cJSON *answers = cJSON_GetObjectItemCaseSensitive(params, "answers");
  if(action == NULL)
  {
    *error = "action is missing.";
    return -1;
  }
  if(answers != NULL && !cJSON_IsObject(answers))
  {
    *error = "answers must be an object: a question's site, then true or false.";
    return -1;
  }
  {
    const cJSON *nums = cJSON_GetObjectItemCaseSensitive(params, "numbers");
    const cJSON *n;
    if(nums != NULL && (!cJSON_IsObject(nums) || strcmp(action, "rebuild") != 0))
    {
      *error = "numbers is for rebuild only: an object, a setting's site, then a number.";
      return -1;
    }
    cJSON_ArrayForEach(n, nums)
    {
      if(!cJSON_IsNumber(n) || n->valuedouble < 0)
      {
        *error = "numbers must each be a whole number, 0 or more.";
        return -1;
      }
    }
  }
  return common_check(params, !disk_action(action), error);
}

/* ---- worker plumbing ----------------------------------------------------------------- */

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
      failed("bad_params", error != NULL ? error : "The request didn't arrive.");
    else
      reply(NULL, "bad_params", error != NULL ? error : "The request didn't arrive.");
    cJSON_Delete(request_json);
    return NULL;
  }
  return request_json;
}

/* The drive (with its pending changes) and the partition the request names: one from
   the table ({"start", "size"}), or one check_partitions or a search gave (with td). On
   failure, sends the reply or finishes the job, and returns NULL. */
static disk_t *open_with_partition(const cJSON *params, partition_t **out, const int as_job)
{
  const cJSON *entry = cJSON_GetObjectItemCaseSensitive(params, "partition");
  const char *code = NULL;
  char error[600];
  disk_t *disk = partitions_open_staged(params, &code, error, sizeof(error));
  partition_t *p;
  *out = NULL;
  if(disk == NULL)
  {
    if(as_job)
      failed(code, error);
    else
      reply(NULL, code, error);
    return NULL;
  }
  if(entry == NULL)
    return disk;
  p = partition_new(disk->arch);
  code = "bad_params";
  if(p == NULL)
    snprintf(error, sizeof(error), "Out of memory.");
  if(p == NULL || partitions_find(disk, entry, p, &code, error, sizeof(error)) < 0)
  {
    if(as_job)
      failed(code, error);
    else
      reply(NULL, code, error);
    free(p);
    disk->clean(disk);
    return NULL;
  }
  {
    /* TestDisk's Type: what the partition holds, when its boot sector no longer says. */
    const int treat = files_treat_as_type(text_param(params, "treat_as"));
    if(treat != UP_UNK)
    {
      log_info("Treat as (chosen): %s\n", text_param(params, "treat_as"));
      p->upart_type = (upart_type_t)treat;
    }
  }
  *out = p;
  return disk;
}

/* ---- check_boot ---------------------------------------------------------------------- */

int repair_check_boot_worker(void)
{
  cJSON *params = start_worker(repair_check_boot_check, 0);
  partition_t *p;
  disk_t *disk;
  kind_t kind;
  cJSON *result;
  if(params == NULL)
    return worker.out != NULL ? 0 : 3;
  disk = open_with_partition(params, &p, 0);
  if(disk == NULL)
  {
    cJSON_Delete(params);
    return 0;
  }
  kind = boot_kind(p);
  result = cJSON_CreateObject();
  if(kind == KIND_NONE)
    cJSON_AddNullToObject(result, "kind");
  else
    cJSON_AddStringToObject(result, "kind", kind_names[kind]);
  if(kind != KIND_NONE && kind != KIND_EXT)
  {
    run_screen(disk, p, kind, "", cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(params, "expert")) ? 1 : 0);
    add_state(result, disk, p, kind, options_before);
  }
  reply(result, NULL, NULL);
  free(p);
  disk->clean(disk);
  cJSON_Delete(params);
  return 0;
}

/* ---- stage_repair (a job: Rebuild BS can search a whole partition) -------------------- */

static int stop_asked = 0;
static int stop_seen = 0;
static time_t started;
static const cJSON *answers = NULL;
static cJSON *asked = NULL;
static cJSON *messages = NULL;
/* Rebuild's Expert settings: the numbers asked for ({site: number}), what TestDisk
   asked and used, and where it found FATs. */
static const cJSON *numbers = NULL;
static cJSON *numbers_asked = NULL;
static cJSON *fat_locations = NULL;

static void watch_control(void *arg)
{
  char *line;
  (void)arg;
  while((line = line_reader_next(control)) != NULL)
  {
    const int stop = strcmp(line, "stop") == 0;
    free(line);
    if(stop)
      __atomic_store_n(&stop_asked, 1, __ATOMIC_SEQ_CST);
  }
  __atomic_store_n(&stop_asked, 1, __ATOMIC_SEQ_CST);
}

static int on_stop_requested(const char *site)
{
  (void)site;
  if(!__atomic_load_n(&stop_asked, __ATOMIC_SEQ_CST))
    return 0;
  stop_seen = 1;
  return 1;
}

static void on_progress(const char *site, uint64_t done, uint64_t total)
{
  static time_t last = 0;
  const time_t now = time(NULL);
  cJSON *msg;
  if(now == last)
    return;
  last = now;
  msg = cJSON_CreateObject();
  cJSON_AddStringToObject(msg, "event", "job_progress");
  cJSON_AddStringToObject(msg, "phase", site);
  cJSON_AddNumberToObject(msg, "done", (double)done);
  cJSON_AddNumberToObject(msg, "total", (double)total);
  cJSON_AddNumberToObject(msg, "elapsed", (double)(now - started));
  hooks_flush();
  proto_send(&worker, msg);
}

/* What was staged is only written after Review, so TestDisk's confirmations are
   answered yes unless the request says otherwise; each goes back to the app. The
   ones that are a real choice rather than a confirmation are answered no unless the
   request says yes: a new FAT32 root folder made from the folders found, and which copy
   of the MFT to keep when TestDisk can't tell. */
static int no_unless_asked(const char *site)
{
  return strcmp(site, "fat.new_root_cluster") == 0 || strcmp(site, "fat.new_root_cluster.write") == 0
    || strcmp(site, "ntfs_fix.choose_mirror") == 0 || strcmp(site, "ntfs_fix.choose_mft") == 0;
}

static int on_ask(const char *site, const char *question)
{
  const cJSON *given = answers != NULL ? cJSON_GetObjectItemCaseSensitive(answers, site) : NULL;
  const int answer = cJSON_IsBool(given) ? cJSON_IsTrue(given) : !no_unless_asked(site);
  cJSON *o = cJSON_CreateObject();
  cJSON_AddStringToObject(o, "site", site);
  cJSON_AddItemToObject(o, "question", proto_text(question));
  cJSON_AddBoolToObject(o, "answer", answer);
  cJSON_AddItemToArray(asked, o);
  log_info("%s: %s %s\n", site, question, answer ? "Yes" : "No");
  return answer;
}

/* Rebuild in Expert mode: each number TestDisk would ask for is the request's, when it
   names that site and the number is within TestDisk's limits, else TestDisk's own. */
static uint64_t on_number(const char *site, const char *question, uint64_t value, uint64_t min, uint64_t max)
{
  const cJSON *given = numbers != NULL ? cJSON_GetObjectItemCaseSensitive(numbers, site) : NULL;
  uint64_t used = value;
  char text[256];
  size_t len;
  cJSON *o;
  if(cJSON_IsNumber(given) && given->valuedouble >= 0 && given->valuedouble < 9007199254740992.0)
  {
    const uint64_t n = (uint64_t)given->valuedouble;
    if(min == max || (n >= min && n <= max))
      used = n;
  }
  snprintf(text, sizeof(text), "%s", question);
  len = strlen(text);
  while(len > 0 && text[len - 1] == ' ')
    text[--len] = '\0';
  o = cJSON_CreateObject();
  cJSON_AddStringToObject(o, "site", site);
  cJSON_AddItemToObject(o, "question", proto_text(text[0] == ' ' ? text + 1 : text));
  cJSON_AddNumberToObject(o, "found", (double)value);
  cJSON_AddNumberToObject(o, "used", (double)used);
  if(min != max)
  {
    cJSON_AddNumberToObject(o, "min", (double)min);
    cJSON_AddNumberToObject(o, "max", (double)max);
  }
  cJSON_AddItemToArray(numbers_asked, o);
  log_info("%s: %s %llu%s\n", site, text, (unsigned long long)used, used != value ? " (as asked)" : "");
  return used;
}

/* fat.locations: TestDisk's list of places a FAT may start, a line each,
   " FAT sector score", as its Expert screen shows them. */
static void read_fat_locations(const char *text)
{
  const char *line = text;
  while(*line != '\0')
  {
    unsigned int fat, score;
    unsigned long sector;
    if(sscanf(line, " %u %lu %u", &fat, &sector, &score) == 3)
    {
      cJSON *o = cJSON_CreateObject();
      cJSON_AddNumberToObject(o, "fat", fat);
      cJSON_AddNumberToObject(o, "sector", (double)sector);
      cJSON_AddNumberToObject(o, "score", score);
      cJSON_AddItemToArray(fat_locations, o);
    }
    line = strchr(line, '\n');
    if(line == NULL)
      break;
    line++;
  }
}

static int on_message(const char *site, const char *text)
{
  if(strcmp(site, "fat.locations") == 0)
    read_fat_locations(text);
  else
    cJSON_AddItemToArray(messages, proto_text(text));
  return 1;
}

static cJSON *changes_json(disk_t *disk, size_t *bytes, int *too_large)
{
  changes_t changes;
  cJSON *json;
  *too_large = 0;
  *bytes = 0;
  if(staging_changes(disk, &changes) < 0)
    return NULL;
  *bytes = changes_bytes(&changes);
  if(*bytes > CHANGES_MAX_BYTES)
  {
    *too_large = 1;
    changes_free(&changes);
    return NULL;
  }
  json = changes_to_json(&changes, 0);
  changes_free(&changes);
  return json;
}

static void stage(const cJSON *params)
{
  const char *action = text_param(params, "action");
  const unsigned int expert = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(params, "expert")) ? 1 : 0;
  partition_t *p = NULL;
  disk_t *disk = open_with_partition(params, &p, 1);
  kind_t kind = KIND_NONE;
  cJSON *before;
  cJSON *after;
  cJSON *msg;
  size_t bytes = 0;
  int too_large = 0;
  if(disk == NULL)
    return;
  before = changes_json(disk, &bytes, &too_large);
  asked = cJSON_CreateArray();
  messages = cJSON_CreateArray();
  answers = cJSON_GetObjectItemCaseSensitive(params, "answers");
  /* numbers (even {}) runs Rebuild in Expert mode, with TestDisk's questions for its
     settings answered from it. */
  numbers = cJSON_GetObjectItemCaseSensitive(params, "numbers");
  numbers_asked = cJSON_CreateArray();
  fat_locations = cJSON_CreateArray();
  if(numbers != NULL)
    hooks_set_number(on_number);
  hooks_set_ask(on_ask);
  hooks_set_messages(on_message);
  hooks_set_progress(on_progress);
  hooks_set_stop(on_stop_requested);
  msg = cJSON_CreateObject();
  if(disk_action(action))
  {
    /* Disk tools: MBR boot code (TestDisk's MBR Code) and Delete. */
    const int code = strcmp(action, "mbr_code") == 0;
    if(code ? disk->arch->write_MBR_code == NULL : disk->arch->erase_list_part == NULL)
    {
      cJSON_Delete(msg);
      msg = NULL;
      failed("not_offered", code ? "TestDisk writes boot code only to an MBR (Intel) partition table."
          : "TestDisk can't clear this kind of partition table.");
    }
    else if((code ? disk->arch->write_MBR_code(disk) : disk->arch->erase_list_part(disk)) != 0)
    {
      cJSON_Delete(msg);
      msg = NULL;
      failed("write_failed", code ? "TestDisk couldn't make the new boot code: see the log for why."
          : "TestDisk couldn't clear the partition table: see the log for why.");
    }
  }
  else
  {
    char letter = 0;
    const char *command;
    kind = boot_kind(p);
    command = kind != KIND_NONE ? command_for(kind, action, &letter) : NULL;
    if(command == NULL)
    {
      cJSON_Delete(msg);
      msg = NULL;
      failed("not_offered", "TestDisk has no such repair for this partition's filesystem.");
    }
    else
    {
      run_screen(disk, p, kind, command, strcmp(action, "rebuild") == 0 ? (numbers != NULL ? 1 : 0) : expert);
      if(strchr(options_before, letter) == NULL)
      {
        cJSON_Delete(msg);
        msg = NULL;
        failed("not_offered", "TestDisk doesn't offer that for this partition now: check the partition "
            "again to see what it offers.");
      }
    }
  }
  hooks_set_ask(NULL);
  hooks_set_messages(NULL);
  hooks_set_progress(NULL);
  hooks_set_stop(NULL);
  hooks_set_number(NULL);
  if(msg != NULL && stop_seen)
  {
    cJSON_AddStringToObject(msg, "result", "stopped");
    cJSON_AddItemToObject(msg, "message", proto_text("Stopped. Nothing was changed."));
  }
  else if(msg != NULL)
  {
    after = changes_json(disk, &bytes, &too_large);
    if(after == NULL)
    {
      cJSON_Delete(msg);
      msg = NULL;
      failed("too_large", too_large ? "The repair changes more of the drive than Salvor can write at once."
          : "Out of memory.");
    }
    else
    {
      char *a = before != NULL ? cJSON_PrintUnformatted(before) : NULL;
      char *b = cJSON_PrintUnformatted(after);
      cJSON_AddStringToObject(msg, "result", "completed");
      cJSON_AddBoolToObject(msg, "changed", a == NULL || b == NULL || strcmp(a, b) != 0);
      free(a);
      free(b);
      cJSON_AddItemToObject(msg, "changes", after);
      cJSON_AddNumberToObject(msg, "bytes", (double)bytes);
      if(kind != KIND_NONE && kind != KIND_EXT)
      {
        /* The screen as TestDisk showed it after the action: the state it left. */
        cJSON *state = cJSON_AddObjectToObject(msg, "after");
        cJSON_AddStringToObject(state, "kind", kind_names[kind]);
        add_state(state, disk, p, kind, options_after);
      }
    }
  }
  if(msg != NULL)
  {
    cJSON_AddItemToObject(msg, "asked", asked);
    cJSON_AddItemToObject(msg, "messages", messages);
    asked = NULL;
    messages = NULL;
    if(numbers != NULL)
    {
      cJSON_AddItemToObject(msg, "numbers", numbers_asked);
      numbers_asked = NULL;
      if(cJSON_GetArraySize(fat_locations) > 0)
      {
        cJSON_AddItemToObject(msg, "fat_locations", fat_locations);
        fat_locations = NULL;
      }
    }
    finish_job(msg);
  }
  cJSON_Delete(asked);
  cJSON_Delete(messages);
  cJSON_Delete(numbers_asked);
  cJSON_Delete(fat_locations);
  numbers_asked = NULL;
  fat_locations = NULL;
  numbers = NULL;
  cJSON_Delete(before);
  asked = NULL;
  messages = NULL;
  free(p);
  disk->clean(disk);
}

int repair_stage_worker(void)
{
  cJSON *params = start_worker(repair_stage_check, 1);
  static salvor_thread_t *volatile watcher;   /* runs until the worker ends */
  if(params == NULL)
    return worker.out != NULL ? 0 : 3;
  started = time(NULL);
  watcher = thread_start(watch_control, NULL);
  if(watcher == NULL)
    failed("failed", "Salvor couldn't watch for Stop.");
  else
    stage(params);
  cJSON_Delete(params);
  return 0;
}

/* ---- ext_superblocks ------------------------------------------------------------------ */

int repair_superblocks_worker(void)
{
  cJSON *params = start_worker(repair_superblocks_check, 0);
  partition_t *p;
  disk_t *disk;
  list_part_t *found;
  const list_part_t *element;
  cJSON *result;
  cJSON *list;
  if(params == NULL)
    return worker.out != NULL ? 0 : 3;
  disk = open_with_partition(params, &p, 0);
  if(disk == NULL)
  {
    cJSON_Delete(params);
    return 0;
  }
  if(boot_kind(p) != KIND_EXT)
  {
    reply(NULL, "not_offered", "TestDisk looks for backup superblocks only in Linux partitions.");
    free(p);
    disk->clean(disk);
    cJSON_Delete(params);
    return 0;
  }
  found = search_superblock(disk, p, 0, 0);
  result = cJSON_CreateObject();
  list = cJSON_AddArrayToObject(result, "superblocks");
  for(element = found; element != NULL; element = element->next)
  {
    const partition_t *sb = element->part;
    cJSON *o;
    if(sb->blocksize == 0)
      continue;
    o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "superblock", (double)(sb->sb_offset / sb->blocksize));
    cJSON_AddNumberToObject(o, "blocksize", sb->blocksize);
    cJSON_AddNumberToObject(o, "offset", (double)sb->sb_offset);
    cJSON_AddItemToObject(o, "label", proto_text(sb->fsname));
    cJSON_AddItemToArray(list, o);
  }
  if(found != NULL)
  {
    const partition_t *first = found->part;
    char fsck[16];
    char *empty = strdup("");
    char *current = empty;
    snprintf(fsck, sizeof(fsck), "fsck.ext%u", first->upart_type == UP_EXT2 ? 2 : first->upart_type == UP_EXT3 ? 3 : 4);
    cJSON_AddStringToObject(result, "fsck", fsck);
    /* TestDisk's own screen, with its advice. */
    interface_superblock(disk, found, &current);
    free(empty);
    cJSON_AddItemToObject(result, "lines", screen_lines());
  }
  else
  {
    cJSON_AddNullToObject(result, "fsck");
    cJSON_AddItemToObject(result, "lines", cJSON_CreateArray());
  }
  reply(result, NULL, NULL);
  part_free_list(found);
  free(p);
  disk->clean(disk);
  cJSON_Delete(params);
  return 0;
}
