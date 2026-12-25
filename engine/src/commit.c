/*
 * salvor-engine — commit and undo (commit.h). Everything else opens drives read-only;
 * TestDisk's own writes go to a staging disk (staging.h) and reach the app as changes.
 * The app sends them back here once the person has reviewed them and pressed Write.
 *
 * In order, and nothing is written unless every step before it worked:
 *   1. open the drive exclusively: refused while anything is using it;
 *   2. check each place still holds the old bytes the change was made against (or
 *      already the new ones, after a write that stopped part-way);
 *   3. commit only: save the old bytes in the backup file, as the person's user, and
 *      make sure it has reached its disk;
 *   4. write, sync, and read each change back from the drive;
 *   5. ask the system to read the partition table again.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif
#include "protocol.h"
#include "hooks.h"
#include "child.h"
#include "platform.h"
#include "changes.h"
#include "commit.h"
#include "reread.h"
#include "imageformat.h"

static proto_t worker;

static const char *text_param(const cJSON *params, const char *name)
{
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(params, name);
  return cJSON_IsString(item) && item->valuestring[0] != '\0' ? item->valuestring : NULL;
}

static int check(const cJSON *params, const int undo, const char **error)
{
  const cJSON *changes = cJSON_GetObjectItemCaseSensitive(params, "changes");
  const cJSON *drive = cJSON_GetObjectItemCaseSensitive(params, "drive");
  const cJSON *size = cJSON_GetObjectItemCaseSensitive(params, "size");
  if(text_param(params, "path") == NULL)
    *error = undo ? "undo needs the drive's path." : "commit needs the drive's path.";
  else if(!cJSON_IsArray(changes) || cJSON_GetArraySize(changes) == 0)
    *error = undo ? "undo needs the changes from a backup." : "commit needs the changes to write.";
  else if(!undo && text_param(params, "backup") == NULL)
    *error = "commit needs a backup file to save the old bytes in.";
  else if(drive != NULL && !cJSON_IsObject(drive))
    *error = "drive must be an object.";
  else if(size != NULL && (!cJSON_IsNumber(size) || size->valuedouble < 0))
    *error = "size must be a number.";
  else
  {
    /* The table's layout as the system should number it, after (and, for commit's
       backup, before): optional, checked here so a bad one writes nothing. */
    static char message[300];
    static const char *const names[] = { "layout", "layout_before" };
    size_t i;
    for(i = 0; i < (undo ? 1u : 2u); i++)
    {
      const cJSON *json = cJSON_GetObjectItemCaseSensitive(params, names[i]);
      layout_t layout;
      if(json == NULL)
        continue;
      if(layout_from_json(json, 0, &layout, message, sizeof(message)) < 0)
      {
        *error = message;
        return -1;
      }
      layout_free(&layout);
    }
    return 0;
  }
  return -1;
}

int commit_check(const cJSON *params, const char **error)
{
  return check(params, 0, error);
}

int undo_check(const cJSON *params, const char **error)
{
  return check(params, 1, error);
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

/* ---- The backup file ------------------------------------------------------------------ */

typedef struct
{
  const char *file;
  const char *device;
  uint64_t size;
  const cJSON *drive;
  const cJSON *layout_before;  /* the table as the system numbered it, for Undo */
  const changes_t *changes;
} backup_t;

static void now_utc(char *text, const size_t size)
{
  const time_t now = time(NULL);
  struct tm tm;
#ifdef _WIN32
  gmtime_s(&tm, &now);
#else
  gmtime_r(&now, &tm);
#endif
  strftime(text, size, "%Y-%m-%dT%H:%M:%SZ", &tm);
}

static int write_all(const int fd, const char *data, size_t size)
{
  while(size > 0)
  {
    const unsigned int chunk = size > (1u << 30) ? (1u << 30) : (unsigned int)size;
    const int n = (int)write(fd, data, chunk);
    if(n < 0 && errno == EINTR)
      continue;
    if(n <= 0)
      return -1;
    data += n;
    size -= (size_t)n;
  }
  return 0;
}

/* Run as the person's user (run_as_user): the file is theirs, and a folder only they
   can reach (a network share) works. */
static int write_backup(void *arg, char *error, size_t size)
{
  const backup_t *b = arg;
  cJSON *doc = cJSON_CreateObject();
  cJSON *list = changes_to_json(b->changes, 0);
  char made[32];
  char *text;
  int fd;
  int failed;
  now_utc(made, sizeof(made));
  if(doc == NULL || list == NULL)
  {
    cJSON_Delete(doc);
    cJSON_Delete(list);
    snprintf(error, size, "Out of memory.");
    return -1;
  }
  cJSON_AddNumberToObject(doc, "salvor_backup", 1);
  cJSON_AddStringToObject(doc, "made", made);
  cJSON_AddItemToObject(doc, "device", proto_text(b->device));
  cJSON_AddNumberToObject(doc, "size", (double)b->size);
  if(b->drive != NULL)
    cJSON_AddItemToObject(doc, "drive", cJSON_Duplicate(b->drive, 1));
  if(b->layout_before != NULL)
    cJSON_AddItemToObject(doc, "layout_before", cJSON_Duplicate(b->layout_before, 1));
  cJSON_AddItemToObject(doc, "changes", list);
  text = cJSON_PrintUnformatted(doc);
  cJSON_Delete(doc);
  if(text == NULL)
  {
    snprintf(error, size, "Out of memory.");
    return -1;
  }
  fd = platform_create_file(b->file);
  if(fd < 0)
  {
    const int e = errno;
    cJSON_free(text);
    snprintf(error, size, e == EEXIST ? "%s is already there." : "Salvor couldn't make %s: %s",
        b->file, strerror(e));
    return -1;
  }
  failed = write_all(fd, text, strlen(text)) < 0 || write_all(fd, "\n", 1) < 0;
#ifdef _WIN32
  failed = failed || _commit(fd) != 0;
#else
  failed = failed || fsync(fd) != 0;
#endif
  {
    const int e = errno;
    failed = close(fd) != 0 || failed;
    cJSON_free(text);
    if(failed)
    {
      snprintf(error, size, "Salvor couldn't write %s: %s", b->file, strerror(e != 0 ? e : EIO));
      platform_remove_file(b->file);
      return -1;
    }
  }
  return 0;
}

/* ---- Writing -------------------------------------------------------------------------- */

static cJSON *finish(platform_device_t *d, const uint64_t written, const size_t n, const size_t already,
    const char *backup, const layout_t *layout)
{
  cJSON *result = cJSON_CreateObject();
  char message[1000];
  platform_kept_t kept[64];
  size_t nkept = 0;
  size_t i;
  int reread;
  message[0] = '\0';
  reread = platform_device_reread(d, layout, kept, sizeof(kept) / sizeof(kept[0]), &nkept, message, sizeof(message));
  cJSON_AddNumberToObject(result, "written", (double)written);
  cJSON_AddNumberToObject(result, "changes", (double)n);
  cJSON_AddNumberToObject(result, "already", (double)already);
  if(backup != NULL)
    cJSON_AddStringToObject(result, "backup", backup);
  cJSON_AddStringToObject(result, "reread", reread == 2 ? "partly" : reread > 0 ? "done"
      : reread == 0 ? "not_needed" : "failed");
  if(reread < 0 || reread == 2)
    cJSON_AddItemToObject(result, "reread_message", proto_text(message));
  /* Partitions that keep their old place in the system, for the app to name. */
  if(nkept > 0)
  {
    cJSON *list = cJSON_AddArrayToObject(result, "reread_kept");
    for(i = 0; i < nkept; i++)
    {
      cJSON *one = cJSON_CreateObject();
      cJSON_AddNumberToObject(one, "number", kept[i].number);
      cJSON_AddItemToObject(one, "name", proto_text(kept[i].name));
      cJSON_AddItemToArray(list, one);
    }
  }
  return result;
}

static void apply(const cJSON *params, const int undo)
{
  const char *path = text_param(params, "path");
  const char *backup = undo ? NULL : text_param(params, "backup");
  const cJSON *expected = cJSON_GetObjectItemCaseSensitive(params, "size");
  changes_t changes;
  platform_device_t *d = NULL;
  unsigned char *buf = NULL;
  char *there = NULL;  /* per change: 1 when the drive already holds the new bytes */
  char error[1500];
  size_t biggest = 0;
  size_t already = 0;
  uint64_t written = 0;
  uint64_t size;
  int busy = 0;
  size_t i;
  if(changes_from_json(cJSON_GetObjectItemCaseSensitive(params, "changes"), &changes, error, sizeof(error)) < 0)
  {
    reply(NULL, "bad_params", error);
    return;
  }
  for(i = 0; i < changes.n; i++)
  {
    change_t *c = &changes.items[i];
    if(undo)
    {
      unsigned char *swap = c->old;
      c->old = c->now;
      c->now = swap;
    }
    if(c->size > biggest)
      biggest = c->size;
  }
  buf = malloc(biggest);
  there = calloc(changes.n, 1);
  if(buf == NULL || there == NULL)
  {
    reply(NULL, "bad_params", "Out of memory.");
    goto done;
  }
  /* An E01 is read through libewf; its own file holds compressed chunks, not the drive's
     sectors, so writing at a sector's offset would damage it. */
  if(image_is_ewf(path))
  {
    reply(NULL, "ewf_image", undo ?
        "This is an EnCase image (E01), which Salvor only reads, so there is nothing to undo in it. "
        "Nothing was written." :
        "This is an EnCase image (E01), which Salvor only reads. To repair what's in it, copy it to a "
        "plain image with Create image and open that copy. Nothing was written.");
    goto done;
  }
  /* 1. The drive, for this process alone. */
  d = platform_device_open(path, &busy, error, sizeof(error));
  if(d == NULL)
  {
    reply(NULL, busy == 2 ? "system_disk" : busy ? "in_use" : "open_failed", error);
    goto done;
  }
  size = platform_device_size(d);
  if(cJSON_IsNumber(expected) && (uint64_t)expected->valuedouble != size)
  {
    reply(NULL, "drive_changed", undo ?
        "This backup was made for a drive of another size: check it is the same drive. Nothing was written." :
        "The drive's size has changed since these changes were made. Nothing was written.");
    goto done;
  }
  if(changes.items[changes.n - 1].offset + changes.items[changes.n - 1].size > size)
  {
    reply(NULL, "bad_params", "A change lies past the end of the drive. Nothing was written.");
    goto done;
  }
  /* 2. Each place holds the old bytes, or already the new ones. */
  for(i = 0; i < changes.n; i++)
  {
    const change_t *c = &changes.items[i];
    if(platform_device_read(d, buf, c->size, c->offset) < 0)
    {
      snprintf(error, sizeof(error), "Salvor couldn't read the drive at byte %llu: %s. Nothing was written.",
          (unsigned long long)c->offset, platform_device_error(d, errno));
      reply(NULL, "read_failed", error);
      goto done;
    }
    if(memcmp(buf, c->old, c->size) == 0)
      continue;
    if(memcmp(buf, c->now, c->size) == 0)
    {
      there[i] = 1;
      already++;
      continue;
    }
    snprintf(error, sizeof(error), undo ?
        "The drive has changed since that write (at byte %llu): undoing it now would overwrite newer data. "
        "Nothing was written." :
        "The drive has changed since these changes were made (at byte %llu). Nothing was written: "
        "make the changes again.", (unsigned long long)c->offset);
    reply(NULL, "drive_changed", error);
    goto done;
  }
  /* 3. The backup, before any write. */
  if(backup != NULL)
  {
    backup_t b;
    char message[1200];
    b.file = backup;
    b.device = path;
    b.size = size;
    b.drive = cJSON_GetObjectItemCaseSensitive(params, "drive");
    b.layout_before = cJSON_GetObjectItemCaseSensitive(params, "layout_before");
    b.changes = &changes;
    if(run_as_user(write_backup, &b, message, sizeof(message)) < 0)
    {
      snprintf(error, sizeof(error), "Salvor couldn't save the backup, so nothing was written. %s", message);
      reply(NULL, "backup_failed", error);
      goto done;
    }
  }
  /* 4. Write, sync, read back. */
  for(i = 0; i < changes.n; i++)
  {
    const change_t *c = &changes.items[i];
    if(there[i])
      continue;
    if(platform_device_write(d, c->now, c->size, c->offset) < 0)
    {
      char why[300];
      snprintf(why, sizeof(why), "%s", platform_device_error(d, errno));
      (void)platform_device_sync(d);
      if(undo)
        snprintf(error, sizeof(error), "Undo stopped at byte %llu: %s. Part of it was written: try Undo again.",
            (unsigned long long)c->offset, why);
      else
        snprintf(error, sizeof(error), "Writing stopped at byte %llu: %s. Part of the changes reached the "
            "drive. Undo puts back what was there, from the backup %s.",
            (unsigned long long)c->offset, why, backup);
      reply(NULL, "write_failed", error);
      goto done;
    }
    written += c->size;
  }
  if(platform_device_sync(d) < 0)
  {
    snprintf(error, sizeof(error), "The drive didn't confirm the write: %s.%s%s", platform_device_error(d, errno),
        undo ? " Try Undo again." : " Undo puts back what was there, from the backup ", undo ? "" : backup);
    reply(NULL, "write_failed", error);
    goto done;
  }
  for(i = 0; i < changes.n; i++)
  {
    const change_t *c = &changes.items[i];
    if(platform_device_read(d, buf, c->size, c->offset) < 0 || memcmp(buf, c->now, c->size) != 0)
    {
      snprintf(error, sizeof(error), "After writing, the drive doesn't hold what was written at byte %llu: "
          "it may be failing.%s%s", (unsigned long long)c->offset,
          undo ? "" : " Undo puts back what was there, from the backup ", undo ? "" : backup);
      reply(NULL, "verify_failed", error);
      goto done;
    }
  }
  /* 5. The system's view of the drive: with the new table's layout, partitions that
     can't be re-read in one go are brought into line one at a time. */
  {
    layout_t layout;
    const cJSON *json = cJSON_GetObjectItemCaseSensitive(params, "layout");
    const int have_layout = json != NULL && layout_from_json(json, size, &layout, error, sizeof(error)) == 0;
    reply(finish(d, written, changes.n, already, backup, have_layout ? &layout : NULL), NULL, NULL);
    if(have_layout)
      layout_free(&layout);
  }
done:
  platform_device_close(d);
  free(buf);
  free(there);
  changes_free(&changes);
}

static int run(const int undo)
{
  line_reader_t *control;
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
  if(!cJSON_IsObject(request) || check(request, undo, &error) < 0)
    reply(NULL, "bad_params", error != NULL ? error : "The changes to write didn't arrive.");
  else
    apply(request, undo);
  cJSON_Delete(request);
  line_reader_free(control);
  return 0;
}

int commit_worker(void)
{
  return run(0);
}

int undo_worker(void)
{
  return run(1);
}
