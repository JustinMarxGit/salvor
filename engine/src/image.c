/*
 * salvor-engine — Create image: TestDisk's Image Creation (dimage.c), as a job.
 *
 * A partition, or the whole drive, is copied byte for byte to an image file, which
 * Salvor (or TestDisk, or PhotoRec) can open instead of the drive. A failing drive is
 * read once, while it still reads, and the recovery works from the copy. TestDisk's
 * disk_image reads 1 MiB at a time; where a read fails it skips 10 MiB, then fills the
 * skipped part in backwards from the next good read, as far as it reads. An existing
 * file is carried on from its end (TestDisk's "Append"), so a stopped image resumes.
 *
 * The drive is opened as it was opened (as root on Linux); the image file is created
 * after dropping to the user, so it's theirs, as Deep scan's files are.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifdef HAVE_CONFIG_H
#include <config.h>
#endif
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "types.h"
#include "common.h"
#include "log.h"
#include "fnctdsk.h"
#include "dimage.h"
#include "cJSON.h"
#include "protocol.h"
#include "hooks.h"
#include "child.h"
#include "partitions.h"
#include "sources.h"
#include "image.h"

#ifndef O_BINARY
#define O_BINARY 0
#endif

static proto_t worker;
static line_reader_t *control = NULL;

static const char *text_param(const cJSON *params, const char *name)
{
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(params, name);
  return cJSON_IsString(item) && item->valuestring[0] != '\0' ? item->valuestring : NULL;
}

int image_create_check(const cJSON *params, const char **error)
{
  const char *destination = text_param(params, "destination");
  const cJSON *partition = cJSON_GetObjectItemCaseSensitive(params, "partition");
  const cJSON *resume = cJSON_GetObjectItemCaseSensitive(params, "resume");
  const char *table = NULL;
  if(text_param(params, "path") == NULL)
  {
    *error = "The drive's path is missing.";
    return -1;
  }
  if(sources_table_param(params, &table, error) < 0 || sources_disk_param(params, error) < 0)
    return -1;
  if(destination == NULL)
  {
    *error = "destination is missing: the image file to write.";
    return -1;
  }
  if(partition != NULL && !cJSON_IsNull(partition) && !cJSON_IsObject(partition))
  {
    *error = "partition must be {start, size} for one in the table, a partition as check_partitions or a "
        "search gave it, or left out for the whole drive.";
    return -1;
  }
  if(resume != NULL && !cJSON_IsBool(resume))
  {
    *error = "resume must be true or false.";
    return -1;
  }
  if(cJSON_GetObjectItemCaseSensitive(params, "changes") != NULL)
  {
    *error = "An image is of what the drive holds: changes not written yet can't be part of it.";
    return -1;
  }
  return 0;
}

/* ---- the job ------------------------------------------------------------------------- */

static int stop_asked = 0;
static time_t started;
static int resume_wanted = 0;
static uint64_t total_bytes = 0;
static cJSON *messages = NULL;

/* Reads that came back short: disk_image keeps no count, so the drive's own reads are
   counted on the way past. */
static int (*drive_pread)(disk_t *disk, void *buffer, const unsigned int count, const uint64_t offset) = NULL;
static uint64_t read_errors = 0;

static int counting_pread(disk_t *disk, void *buffer, const unsigned int count, const uint64_t offset)
{
  const int got = drive_pread(disk, buffer, count, offset);
  if(got < 0 || (unsigned int)got != count)
    read_errors++;
  return got;
}

static void send_finished(cJSON *msg)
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
  send_finished(msg);
}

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
  return __atomic_load_n(&stop_asked, __ATOMIC_SEQ_CST) ? 1 : 0;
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
  cJSON_AddNumberToObject(msg, "done", (double)(done < total ? done : total));
  cJSON_AddNumberToObject(msg, "total", (double)total);
  cJSON_AddNumberToObject(msg, "read_errors", (double)read_errors);
  cJSON_AddNumberToObject(msg, "elapsed", (double)(now - started));
  hooks_flush();
  proto_send(&worker, msg);
}

/* "Append to existing file?": only reached for a file with something in it, which the
   worker has already checked is this image, begun. */
static int on_ask(const char *site, const char *question)
{
  log_info("%s: %s %s\n", site, question, resume_wanted ? "Yes" : "No");
  return resume_wanted;
}

static int on_message(const char *site, const char *text)
{
  (void)site;
  cJSON_AddItemToArray(messages, proto_text(text));
  return 1;
}

static int all_zeros(const unsigned char *data, size_t size)
{
  size_t i;
  for(i = 0; i < size; i++)
  {
    if(data[i] != 0)
      return 0;
  }
  return 1;
}

/* A file to carry on: its start must be the partition's start, or it's another image
   (or not an image) and carrying on would mix two drives in one file. A start that was
   unreadable (zeros in the image) can't be compared, so it's allowed. */
static int same_start(disk_t *disk, const partition_t *p, const char *file, char *error, size_t size)
{
  unsigned char ours[4096];
  unsigned char theirs[4096];
  size_t want = sizeof(ours);
  ssize_t got;
  const int fd = open(file, O_RDONLY | O_BINARY);
  if(fd < 0)
  {
    snprintf(error, size, "Salvor can't read the image file to carry it on: %s.", strerror(errno));
    return -1;
  }
  if(want > p->part_size)
    want = (size_t)p->part_size;
  got = read(fd, theirs, want);
  close(fd);
  if(got <= 0)
    return 0;
  if(all_zeros(theirs, (size_t)got))
    return 0;
  if(disk->pread(disk, ours, (unsigned int)got, p->part_offset) != got)
    return 0;
  if(memcmp(ours, theirs, (size_t)got) != 0)
  {
    snprintf(error, size, "That file isn't the start of an image of this %s: its first bytes are different. "
        "Choose another name for a new image.", p->part_offset == 0 && p->part_size == disk->disk_size ? "drive" : "partition");
    return -1;
  }
  return 0;
}

static void run(const cJSON *params)
{
  const cJSON *entry = cJSON_GetObjectItemCaseSensitive(params, "partition");
  const char *destination = text_param(params, "destination");
  const char *path = text_param(params, "path");
  const char *code = NULL;
  char error[700];
  struct stat st;
  struct stat source_st;
  uint64_t existing = 0;
  partition_t *p;
  disk_t *disk = partitions_open_staged(params, &code, error, sizeof(error));
  cJSON *msg;
  int res;
  if(disk == NULL)
  {
    failed(code, error);
    return;
  }
  p = partition_new(disk->arch);
  if(p == NULL)
  {
    failed("failed", "Out of memory.");
    disk->clean(disk);
    return;
  }
  if(entry != NULL && !cJSON_IsNull(entry))
  {
    if(partitions_find(disk, entry, p, &code, error, sizeof(error)) < 0)
    {
      failed(code, error);
      free(p);
      disk->clean(disk);
      return;
    }
  }
  else
  {
    /* The whole drive: TestDisk's way is table type None, one partition over all of it. */
    p->part_offset = 0;
    p->part_size = disk->disk_size;
  }
  total_bytes = p->part_size;

  /* The source stays open as it was opened; the image is written as the user. */
  if(drop_to_user(error, sizeof(error)) < 0)
  {
    failed("failed", error);
    free(p);
    disk->clean(disk);
    return;
  }
  if(stat(destination, &st) == 0)
  {
    if(S_ISDIR(st.st_mode))
    {
      failed("bad_params", "destination is a folder: it must be the image file to write.");
      free(p);
      disk->clean(disk);
      return;
    }
    /* An image file imaged onto itself. (Windows has no inode numbers: st_ino is 0.) */
    if(stat(path, &source_st) == 0 && st.st_ino != 0 && st.st_dev == source_st.st_dev && st.st_ino == source_st.st_ino)
    {
      failed("same_file", "The image can't be written over what it's an image of.");
      free(p);
      disk->clean(disk);
      return;
    }
    existing = (uint64_t)st.st_size;
    if(existing > 0 && !resume_wanted)
    {
      failed("exists", "There's a file with that name already. Carry it on, if it's this image stopped "
          "part way, or choose another name.");
      free(p);
      disk->clean(disk);
      return;
    }
    if(existing >= p->part_size)
    {
      failed("exists", "That file is as large as the image would be already: there's nothing left to copy.");
      free(p);
      disk->clean(disk);
      return;
    }
    if(existing > 0 && same_start(disk, p, destination, error, sizeof(error)) < 0)
    {
      failed("not_this_image", error);
      free(p);
      disk->clean(disk);
      return;
    }
  }
  else if(errno != ENOENT)
  {
    snprintf(error, sizeof(error), "Salvor can't use that file: %s.", strerror(errno));
    failed("cannot_write", error);
    free(p);
    disk->clean(disk);
    return;
  }

  {
    /* Opened once here, as the user, so a folder that can't be written says why;
       disk_image then opens it again itself. */
    const int fd = open(destination, O_CREAT | O_RDWR | O_BINARY, 0644);
    if(fd < 0)
    {
      snprintf(error, sizeof(error), "Salvor can't write the image file there: %s.", strerror(errno));
      failed("cannot_write", error);
      free(p);
      disk->clean(disk);
      return;
    }
    close(fd);
  }
  messages = cJSON_CreateArray();
  drive_pread = disk->pread;
  disk->pread = counting_pread;
  hooks_set_ask(on_ask);
  hooks_set_messages(on_message);
  hooks_set_progress(on_progress);
  hooks_set_stop(on_stop_requested);
  log_info("Create image: %s, %llu bytes from byte %llu, to %s%s\n", path, (unsigned long long)p->part_size,
      (unsigned long long)p->part_offset, destination, existing > 0 ? " (carried on)" : "");
  res = disk_image(disk, p, destination);
  hooks_set_ask(NULL);
  hooks_set_messages(NULL);
  hooks_set_progress(NULL);
  hooks_set_stop(NULL);
  disk->pread = drive_pread;

  msg = cJSON_CreateObject();
  if(res == -1)
  {
    cJSON_AddStringToObject(msg, "result", "failed");
    cJSON_AddStringToObject(msg, "code", "cannot_write");
    cJSON_AddItemToObject(msg, "message", proto_text("Salvor can't write the image file there: see the log for why."));
  }
  else if(res == -2)
  {
    cJSON_AddStringToObject(msg, "result", "failed");
    cJSON_AddStringToObject(msg, "code", "no_space");
    cJSON_AddItemToObject(msg, "message", proto_text("The image's drive is full. What was copied is kept: "
        "free some space, or move the file, and carry it on."));
  }
  else
    cJSON_AddStringToObject(msg, "result", __atomic_load_n(&stop_asked, __ATOMIC_SEQ_CST) ? "stopped" : "completed");
  if(stat(destination, &st) == 0)
    cJSON_AddNumberToObject(msg, "bytes", (double)st.st_size);
  cJSON_AddNumberToObject(msg, "total", (double)total_bytes);
  cJSON_AddNumberToObject(msg, "carried_on_from", (double)existing);
  cJSON_AddNumberToObject(msg, "read_errors", (double)read_errors);
  cJSON_AddNumberToObject(msg, "elapsed", (double)(time(NULL) - started));
  cJSON_AddItemToObject(msg, "messages", messages);
  messages = NULL;
  send_finished(msg);
  free(p);
  disk->clean(disk);
}

int image_create_worker(void)
{
  static salvor_thread_t *volatile watcher;   /* runs until the worker ends */
  char *line;
  cJSON *params;
  const char *error = NULL;
  int control_fd = -1;
  memset(&worker, 0, sizeof(worker));
  worker_detach();
  if(proto_open_worker(&worker, &control_fd) < 0 || (control = line_reader_new(control_fd)) == NULL)
    return 3;
  worker.greeted = 1;
  hooks_install(&worker);
  line = line_reader_next(control);
  params = line != NULL ? cJSON_Parse(line) : NULL;
  free(line);
  if(!cJSON_IsObject(params) || image_create_check(params, &error) < 0)
  {
    failed("bad_params", error != NULL ? error : "The request didn't arrive.");
    cJSON_Delete(params);
    return 0;
  }
  started = time(NULL);
  resume_wanted = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(params, "resume")) ? 1 : 0;
  watcher = thread_start(watch_control, NULL);
  if(watcher == NULL)
    failed("failed", "Salvor couldn't watch for Stop.");
  else
    run(params);
  cJSON_Delete(params);
  return 0;
}
