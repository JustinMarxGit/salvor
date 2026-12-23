/*
 * salvor-engine — Save found files (docs/protocol.md, "recover_found"). A deep scan
 * in list mode (save: "list") keeps no files: it writes found.jsonl, one line per file
 * with where its data lies on the disk. This worker reads the files the person chose
 * from the disk again and saves them under the names they chose, in the folder they
 * chose. The broker checks a request and starts `salvor-engine job recover-found`.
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
#include <unistd.h>
#include "types.h"
#include "common.h"
#include "hdaccess.h"
#include "log.h"
#include "protocol.h"
#include "hooks.h"
#include "child.h"
#include "platform.h"
#include "found.h"

/* Read and written this much at a time. */
#define CHUNK (1024 * 1024)
/* A chunk the drive can't read whole is read again this much at a time, so a bad
   sector costs a piece of a file rather than a whole chunk. */
#define PIECE 4096
/* After this many bad pieces in a row, counted across a file's chunks, pieces aren't
   read any more: each next chunk is tried once, whole, until one reads. A failing
   drive can spend seconds on each read it can't do. */
#define BAD_PIECES_IN_A_ROW 16
/* Longer names are refused: filesystems allow 255 bytes, and Salvor may add " (2)". */
#define NAME_MAX_BYTES 240

typedef struct
{
  unsigned int id;
  const char *name;  /* the name asked for, or NULL for the one it was found with */
  cJSON *entry;      /* its line in found.jsonl, once read */
  uint64_t first;    /* where its data starts on the disk: files are saved in disk order */
} wanted_t;

typedef struct
{
  uint64_t done;
  uint64_t total;
  unsigned int files_done;
  unsigned int files;
  time_t start;
  time_t sent;
} progress_t;

static proto_t worker;
static line_reader_t *control = NULL;
static int stop_requested = 0;

static const char *text_param(const cJSON *params, const char *name)
{
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(params, name);
  return cJSON_IsString(item) && item->valuestring[0] != '\0' ? item->valuestring : NULL;
}

/* A name a file can have on Linux and on Windows: no folder separators or characters
   Windows refuses, no control characters, not "." or "..", not ending in a dot or a
   space (Windows drops them), and not one of Windows' device names (CON, NUL, COM1…). */
static int usable_name(const char *name)
{
  static const char *const devices[] = { "con", "prn", "aux", "nul", "com1", "com2", "com3",
    "com4", "com5", "com6", "com7", "com8", "com9", "lpt1", "lpt2", "lpt3", "lpt4", "lpt5",
    "lpt6", "lpt7", "lpt8", "lpt9", NULL };
  const size_t n = strlen(name);
  char stem[8];
  size_t i;
  if(n == 0 || n > NAME_MAX_BYTES || strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
    return 0;
  if(name[n - 1] == '.' || name[n - 1] == ' ')
    return 0;
  for(i = 0; i < n; i++)
  {
    const unsigned char c = (unsigned char)name[i];
    if(c < 32 || c == 127 || strchr("/\\:*?\"<>|", c) != NULL)
      return 0;
  }
  for(i = 0; i < sizeof(stem) - 1 && name[i] != '\0' && name[i] != '.'; i++)
    stem[i] = (char)tolower((unsigned char)name[i]);
  stem[i] = '\0';
  if(name[i] == '\0' || name[i] == '.')
  {
    for(i = 0; devices[i] != NULL; i++)
      if(strcmp(stem, devices[i]) == 0)
        return 0;
  }
  return 1;
}

static int by_id(const void *a, const void *b)
{
  const unsigned int x = ((const wanted_t *)a)->id;
  const unsigned int y = ((const wanted_t *)b)->id;
  return x < y ? -1 : (x > y ? 1 : 0);
}

static int by_place(const void *a, const void *b)
{
  const uint64_t x = ((const wanted_t *)a)->first;
  const uint64_t y = ((const wanted_t *)b)->first;
  return x < y ? -1 : (x > y ? 1 : 0);
}

static int by_number(const void *a, const void *b)
{
  const unsigned int x = *(const unsigned int *)a;
  const unsigned int y = *(const unsigned int *)b;
  return x < y ? -1 : (x > y ? 1 : 0);
}

static unsigned int *sorted_ids(const cJSON *files, size_t *count)
{
  const cJSON *f;
  unsigned int *ids;
  size_t n = 0;
  *count = (size_t)cJSON_GetArraySize(files);
  ids = malloc(*count * sizeof(*ids));
  if(ids == NULL)
    return NULL;
  cJSON_ArrayForEach(f, files)
    ids[n++] = (unsigned int)cJSON_GetObjectItemCaseSensitive(f, "id")->valuedouble;
  qsort(ids, *count, sizeof(*ids), by_number);
  return ids;
}

int recover_found_check(const cJSON *params, const char **error)
{
  const cJSON *files = cJSON_GetObjectItemCaseSensitive(params, "files");
  const char *catalogue = text_param(params, "catalogue");
  const char *destination = text_param(params, "destination");
  const cJSON *f;
  unsigned int *ids;
  size_t count;
  size_t i;
  if(text_param(params, "path") == NULL)
  {
    *error = "recover_found needs the path of the drive or image the files were found on.";
    return -1;
  }
  if(catalogue == NULL || !platform_is_file(catalogue))
  {
    *error = "The list of found files isn't there any more.";
    return -1;
  }
  if(destination == NULL || !platform_is_folder(destination))
  {
    *error = "The folder to save in doesn't exist.";
    return -1;
  }
  if(!cJSON_IsArray(files) || cJSON_GetArraySize(files) == 0)
  {
    *error = "recover_found needs at least one file.";
    return -1;
  }
  cJSON_ArrayForEach(f, files)
  {
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(f, "id");
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(f, "name");
    if(!cJSON_IsObject(f) || !cJSON_IsNumber(id) || id->valuedouble < 1 ||
        id->valuedouble > 4000000000.0 || id->valuedouble != (double)(unsigned int)id->valuedouble)
    {
      *error = "Each file needs the number it has in the list of found files.";
      return -1;
    }
    if(name != NULL && !(cJSON_IsString(name) && usable_name(name->valuestring)))
    {
      *error = "A file can't have that name. Names can't be empty, contain / \\ : * ? \" < > | "
        "or end with a dot or a space.";
      return -1;
    }
  }
  ids = sorted_ids(files, &count);
  if(ids == NULL)
  {
    *error = "Out of memory.";
    return -1;
  }
  for(i = 1; i < count; i++)
  {
    if(ids[i] == ids[i - 1])
    {
      free(ids);
      *error = "A file is listed twice.";
      return -1;
    }
  }
  free(ids);
  return 0;
}

/* ---- which drive a list belongs to ---------------------------------------------------------- */

/* A small JSON file, or NULL. */
static cJSON *read_note(const char *path)
{
  char text[4096];
  size_t len;
  FILE *f = platform_open_to_read(path);
  if(f == NULL)
    return NULL;
  len = fread(text, 1, sizeof(text) - 1, f);
  fclose(f);
  text[len] = '\0';
  return cJSON_Parse(text);
}

int found_note_drive(const char *path, const uint64_t size, const char *model, const char *serial)
{
  cJSON *note = cJSON_CreateObject();
  char *text;
  FILE *f;
  int result = -1;
  cJSON_AddNumberToObject(note, "size", (double)size);
  if(model != NULL && model[0] != '\0')
    cJSON_AddItemToObject(note, "model", proto_text(model));
  if(serial != NULL && serial[0] != '\0')
    cJSON_AddItemToObject(note, "serial", proto_text(serial));
  text = cJSON_PrintUnformatted(note);
  cJSON_Delete(note);
  if(text == NULL)
    return -1;
  f = platform_open_to_write(path);
  if(f != NULL)
  {
    result = fputs(text, f) >= 0 && fputc('\n', f) != EOF ? 0 : -1;
    if(fclose(f) != 0)
      result = -1;
  }
  free(text);
  return result;
}

/* The note's text under key and the drive's own: different only when both have one. */
static int same_text(const cJSON *note, const char *key, const char *now)
{
  const cJSON *then = cJSON_GetObjectItemCaseSensitive(note, key);
  cJSON *mine;
  int same;
  if(!cJSON_IsString(then) || now == NULL || now[0] == '\0')
    return 1;
  mine = proto_text(now);
  same = cJSON_IsString(mine) && strcmp(mine->valuestring, then->valuestring) == 0;
  cJSON_Delete(mine);
  return same;
}

int found_same_drive(const char *path, const uint64_t size, const char *model, const char *serial)
{
  cJSON *note = read_note(path);
  const cJSON *then;
  int same;
  if(note == NULL)
    return 1;
  then = cJSON_GetObjectItemCaseSensitive(note, "size");
  same = (!cJSON_IsNumber(then) || (uint64_t)then->valuedouble == size)
    && same_text(note, "model", model) && same_text(note, "serial", serial);
  cJSON_Delete(note);
  return same;
}

/* The file called name in the folder that holds path. */
static void beside(const char *path, const char *name, char *out, const size_t size)
{
  size_t folder = strlen(path);
  while(folder > 0 && path[folder - 1] != '/' && path[folder - 1] != '\\')
    folder--;
  snprintf(out, size, "%.*s%s", (int)folder, path, name);
}

/* ---- the worker ------------------------------------------------------------------------ */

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

static void send_progress(progress_t *pr, const int always)
{
  const time_t now = time(NULL);
  cJSON *msg;
  if(!always && now == pr->sent)
    return;
  pr->sent = now;
  msg = cJSON_CreateObject();
  cJSON_AddStringToObject(msg, "event", "job_progress");
  cJSON_AddStringToObject(msg, "phase", "saving");
  cJSON_AddNumberToObject(msg, "done", (double)pr->done);
  cJSON_AddNumberToObject(msg, "total", (double)pr->total);
  cJSON_AddNumberToObject(msg, "files", pr->files_done);
  cJSON_AddNumberToObject(msg, "count", pr->files);
  cJSON_AddNumberToObject(msg, "elapsed", (double)(now - pr->start));
  if(pr->done > 0 && pr->done <= pr->total && now > pr->start)
    cJSON_AddNumberToObject(msg, "eta", (double)(pr->total - pr->done) * (double)(now - pr->start) / (double)pr->done);
  hooks_flush();
  proto_send(&worker, msg);
}

char *found_read_line(FILE *f)
{
  size_t size = 4096;
  size_t len = 0;
  char *line = malloc(size);
  int c;
  if(line == NULL)
    return NULL;
  while((c = fgetc(f)) != EOF && c != '\n')
  {
    if(len + 1 >= size)
    {
      char *bigger = realloc(line, size * 2);
      if(bigger == NULL)
      {
        free(line);
        return NULL;
      }
      line = bigger;
      size *= 2;
    }
    line[len++] = (char)c;
  }
  if(c == EOF && len == 0)
  {
    free(line);
    return NULL;
  }
  line[len] = '\0';
  return line;
}

/* Finds the wanted files' lines in found.jsonl. */
static void read_catalogue(FILE *f, wanted_t *wanted, const size_t count)
{
  char *line;
  while((line = found_read_line(f)) != NULL)
  {
    cJSON *entry = cJSON_Parse(line);
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(entry, "id");
    wanted_t key;
    wanted_t *match;
    free(line);
    if(!cJSON_IsNumber(id))
    {
      cJSON_Delete(entry);
      continue;
    }
    key.id = (unsigned int)id->valuedouble;
    match = bsearch(&key, wanted, count, sizeof(*wanted), by_id);
    if(match != NULL && match->entry == NULL && cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(entry, "runs"))
        && cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(entry, "size"))
        && cJSON_IsString(cJSON_GetObjectItemCaseSensitive(entry, "name")))
    {
      const cJSON *runs = cJSON_GetObjectItemCaseSensitive(entry, "runs");
      const cJSON *first = cJSON_GetArrayItem(runs, 0);
      match->entry = entry;
      match->first = cJSON_IsArray(first) && cJSON_GetArrayItem(first, 0)->valuedouble > 0
        ? (uint64_t)cJSON_GetArrayItem(first, 0)->valuedouble : 0;
    }
    else
      cJSON_Delete(entry);
  }
}

/* destination/name, or "name (2).ext" and so on when the name is taken; the file is
   created and opened. -1 with errno set when it couldn't be. */
static int create_unique(const char *destination, const char *name, char *path, const size_t size)
{
  const char *dot = strrchr(name, '.');
  const size_t stem = dot != NULL && dot != name ? (size_t)(dot - name) : strlen(name);
  const size_t len = strlen(destination);
  const char *sep = len > 0 && (destination[len - 1] == '/' || destination[len - 1] == '\\') ? "" : "/";
  unsigned int n;
  for(n = 1; n < 10000; n++)
  {
    int fd;
    if(n == 1)
      snprintf(path, size, "%s%s%s", destination, sep, name);
    else
      snprintf(path, size, "%s%s%.*s (%u)%s", destination, sep, (int)stem, name, n, name + stem);
    fd = platform_create_file(path);
    if(fd >= 0 || errno != EEXIST)
      return fd;
  }
  errno = EEXIST;
  return -1;
}

static int write_all(const int fd, const char *data, size_t len)
{
  while(len > 0)
  {
    const int n = (int)write(fd, data, (unsigned int)len);
    if(n <= 0)
      return -1;
    data += n;
    len -= (size_t)n;
  }
  return 0;
}

enum { SAVED, STOPPED, FAILED, NO_SPACE };

/* The drive gave only got bytes (or none, -1) of a chunk: the rest is read again a
   piece at a time, and what can't be read is zeros. *bad counts the bad pieces in a
   row, across the file's chunks. Returns how many bytes are zeros. */
static unsigned int read_around(disk_t *disk, char *buffer, const unsigned int count, const uint64_t offset,
    const int got, unsigned int *bad)
{
  const unsigned int piece = disk->sector_size > PIECE ? disk->sector_size : PIECE;
  unsigned int at = got > 0 ? (unsigned int)got : 0;
  unsigned int missing = 0;
  while(at < count)
  {
    const unsigned int n = count - at > piece ? piece : count - at;
    int done = -1;
    if(*bad < BAD_PIECES_IN_A_ROW && !stopping() && offset + at + n <= disk->disk_size)
      done = disk->pread(disk, buffer + at, n, offset + at);
    if(done < (int)n)
    {
      if(done < 0)
        done = 0;
      memset(buffer + at + done, 0, n - (unsigned int)done);
      missing += n - (unsigned int)done;
      if(*bad < BAD_PIECES_IN_A_ROW)
        (*bad)++;
    }
    else
      *bad = 0;
    at += n;
  }
  return missing;
}

/* Bytes of a rebuilt file that aren't on the disk (deep_scan's rebuild, a file in the
   search folder's rebuilt/): "head" in its line, a video's new header, written before its
   runs; "tail", a document's new table of contents, written after them. Its length, or
   -1. */
static int64_t write_extra(const int fd, const char *catalogue, const char *kind, const char *extra, char *buffer)
{
  char path[4400];
  char expected[64];
  char format[32];
  int64_t total = 0;
  unsigned int id;
  FILE *f;
  size_t n;
  /* Only the name the scan gives it, so a list can't point anywhere else. */
  snprintf(format, sizeof(format), "rebuilt/%%u.%s", kind);
  if(sscanf(extra, format, &id) != 1)
    return -1;
  snprintf(expected, sizeof(expected), "rebuilt/%u.%s", id, kind);
  if(strcmp(extra, expected) != 0)
    return -1;
  beside(catalogue, extra, path, sizeof(path));
  f = platform_open_to_read(path);
  if(f == NULL)
    return -1;
  while((n = fread(buffer, 1, CHUNK, f)) > 0)
  {
    if(write_all(fd, buffer, n) < 0)
    {
      fclose(f);
      return -1;
    }
    total += (int64_t)n;
  }
  fclose(f);
  return total;
}

/* Saves one file. Parts the disk can't read are written as zeros, and *damaged is
   set. On FAILED and NO_SPACE, *why says why; a file not saved whole is removed. */
static int save_one(disk_t *disk, const char *catalogue, const char *destination, const wanted_t *w, char *buffer,
    progress_t *pr, char *path, const size_t path_size, int *damaged, const char **why)
{
  const cJSON *entry = w->entry;
  const char *name = w->name != NULL ? w->name : cJSON_GetObjectItemCaseSensitive(entry, "name")->valuestring;
  const cJSON *runs = cJSON_GetObjectItemCaseSensitive(entry, "runs");
  const cJSON *when = cJSON_GetObjectItemCaseSensitive(entry, "time");
  const cJSON *head = cJSON_GetObjectItemCaseSensitive(entry, "head");
  const cJSON *tail = cJSON_GetObjectItemCaseSensitive(entry, "tail");
  const cJSON *run;
  uint64_t left = (uint64_t)cJSON_GetObjectItemCaseSensitive(entry, "size")->valuedouble;
  uint64_t tail_size = 0;
  unsigned int bad = 0;
  int fd;
  *damaged = 0;
  if(!usable_name(name))
  {
    *why = "A file can't have that name.";
    return FAILED;
  }
  fd = create_unique(destination, name, path, path_size);
  if(fd < 0)
  {
    const int e = errno;
    *why = strerror(e);
    return e == ENOSPC ? NO_SPACE : FAILED;
  }
  if(cJSON_IsString(head))
  {
    int64_t written;
    errno = 0;
    written = write_extra(fd, catalogue, "head", head->valuestring, buffer);
    if(written < 0 || (uint64_t)written > left)
    {
      const int e = errno;
      close(fd);
      platform_remove_file(path);
      if(e == ENOSPC)
      {
        *why = strerror(e);
        return NO_SPACE;
      }
      *why = "The new header made for this video is missing from the search folder.";
      return FAILED;
    }
    left -= (uint64_t)written;
    pr->done += (uint64_t)written;
  }
  /* the tail's length comes off what the runs give */
  if(cJSON_IsString(tail))
  {
    char path_tail[4400];
    FILE *f;
    beside(catalogue, tail->valuestring, path_tail, sizeof(path_tail));
    f = platform_open_to_read(path_tail);
    if(f != NULL)
    {
      if(fseek(f, 0, SEEK_END) == 0)
      {
        const long n = ftell(f);
        if(n > 0 && (uint64_t)n <= left)
          tail_size = (uint64_t)n;
      }
      fclose(f);
    }
    if(tail_size == 0)
    {
      close(fd);
      platform_remove_file(path);
      *why = "The new table of contents made for this document is missing from the search folder.";
      return FAILED;
    }
    left -= tail_size;
  }
  cJSON_ArrayForEach(run, runs)
  {
    uint64_t offset;
    uint64_t len;
    int blank;
    if(left == 0)
      break;
    if(!cJSON_IsArray(run) || !cJSON_IsNumber(cJSON_GetArrayItem(run, 0)) || !cJSON_IsNumber(cJSON_GetArrayItem(run, 1)))
      continue;
    /* [-1, length]: a part of a rebuilt file that wasn't found, written as spaces */
    blank = cJSON_GetArrayItem(run, 0)->valuedouble < 0;
    offset = blank ? 0 : (uint64_t)cJSON_GetArrayItem(run, 0)->valuedouble;
    len = (uint64_t)cJSON_GetArrayItem(run, 1)->valuedouble;
    if(len > left)
      len = left;
    while(len > 0)
    {
      const unsigned int count = len > CHUNK ? CHUNK : (unsigned int)len;
      int got = -1;
      if(stopping())
      {
        close(fd);
        platform_remove_file(path);
        return STOPPED;
      }
      if(blank)
      {
        memset(buffer, ' ', count);
        got = (int)count;
      }
      else if(offset + count <= disk->disk_size)
        got = disk->pread(disk, buffer, count, offset);
      if(blank)
        ;
      else if(got == (int)count)
        bad = 0;
      else
      {
        const unsigned int missing = read_around(disk, buffer, count, offset, got, &bad);
        if(missing > 0)
        {
          *damaged = 1;
          log_warning("%s: couldn't read %u of the %u bytes at %llu\n", name, missing, count,
              (long long unsigned)offset);
        }
      }
      if(write_all(fd, buffer, count) < 0)
      {
        const int e = errno;
        close(fd);
        platform_remove_file(path);
        *why = strerror(e);
        return e == ENOSPC ? NO_SPACE : FAILED;
      }
      offset += count;
      len -= count;
      left -= count;
      pr->done += count;
      send_progress(pr, 0);
    }
  }
  if(tail_size > 0)
  {
    int64_t written;
    errno = 0;
    written = write_extra(fd, catalogue, "tail", tail->valuestring, buffer);
    if(written != (int64_t)tail_size)
    {
      const int e = errno;
      close(fd);
      platform_remove_file(path);
      if(e == ENOSPC)
      {
        *why = strerror(e);
        return NO_SPACE;
      }
      *why = "The new table of contents made for this document is missing from the search folder.";
      return FAILED;
    }
    pr->done += tail_size;
  }
  if(left > 0)
  {
    /* The list's runs hold less than the file's size. */
    *damaged = 1;
    pr->done += left;
    log_warning("%s: %llu bytes weren't listed\n", name, (long long unsigned)left);
  }
  if(cJSON_IsNumber(when) && when->valuedouble > 0)
    platform_set_file_time(fd, (time_t)when->valuedouble);
  if(close(fd) != 0)
  {
    const int e = errno;
    platform_remove_file(path);
    *why = strerror(e);
    return e == ENOSPC ? NO_SPACE : FAILED;
  }
  return SAVED;
}

static void run(const cJSON *request)
{
  const char *path = text_param(request, "path");
  const char *catalogue = text_param(request, "catalogue");
  const char *destination = text_param(request, "destination");
  const cJSON *files = cJSON_GetObjectItemCaseSensitive(request, "files");
  const size_t dest_len = strlen(destination);
  const char *result = "completed";
  const char *message = NULL;
  cJSON *details;
  cJSON *saved;
  cJSON *failed;
  wanted_t *wanted;
  progress_t pr;
  char error[512];
  char note[4400];
  char *buffer;
  disk_t *disk;
  FILE *list;
  FILE *saved_list = NULL;
  const cJSON *f;
  size_t count = 0;
  size_t i;
  double saved_bytes = 0;
  unsigned int saved_count = 0;

  disk = file_test_availability(path, 0, TESTDISK_O_RDONLY);
  if(disk == NULL)
  {
    finished("failed", "Salvor couldn't open the drive or image. Check that it's still connected "
        "and that Salvor has admin access.", NULL);
    return;
  }
  /* The drive stays open as it was opened; the list is read, and the files written,
     as the user. */
  if(drop_to_user(error, sizeof(error)) < 0)
  {
    finished("failed", error, NULL);
    disk->clean(disk);
    return;
  }
  beside(catalogue, "drive.json", note, sizeof(note));
  if(!found_same_drive(note, disk->disk_size, disk->model, disk->serial_no))
  {
    finished("failed", "This isn't the drive these files were found on: its size, model or serial number is "
        "different. Connect the drive that was searched, choose it, and save the files from there.", NULL);
    disk->clean(disk);
    return;
  }
  /* What was saved, beside the list, so the app can show it later. Not for a copy to
     look at. */
  if(!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(request, "copy")))
  {
    beside(catalogue, "saved.jsonl", note, sizeof(note));
    saved_list = platform_open_to_append(note);
    if(saved_list == NULL)
      log_warning("Couldn't note the files saved in %s: %s\n", note, strerror(errno));
  }
  list = platform_open_to_read(catalogue);
  wanted = calloc((size_t)cJSON_GetArraySize(files), sizeof(*wanted));
  buffer = malloc(CHUNK);
  if(list == NULL || wanted == NULL || buffer == NULL)
  {
    finished("failed", list == NULL ? "Salvor couldn't read its list of found files." : "Out of memory.", NULL);
    if(saved_list != NULL)
      fclose(saved_list);
    if(list != NULL)
      fclose(list);
    free(wanted);
    free(buffer);
    disk->clean(disk);
    return;
  }
  cJSON_ArrayForEach(f, files)
  {
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(f, "name");
    wanted[count].id = (unsigned int)cJSON_GetObjectItemCaseSensitive(f, "id")->valuedouble;
    wanted[count].name = cJSON_IsString(name) ? name->valuestring : NULL;
    count++;
  }
  qsort(wanted, count, sizeof(*wanted), by_id);
  read_catalogue(list, wanted, count);
  fclose(list);
  /* In the order they lie on the disk, which a spinning disk reads fastest. */
  qsort(wanted, count, sizeof(*wanted), by_place);

  memset(&pr, 0, sizeof(pr));
  pr.start = time(NULL);
  pr.files = (unsigned int)count;
  for(i = 0; i < count; i++)
    if(wanted[i].entry != NULL)
      pr.total += (uint64_t)cJSON_GetObjectItemCaseSensitive(wanted[i].entry, "size")->valuedouble;
  send_progress(&pr, 1);

  details = cJSON_CreateObject();
  saved = cJSON_AddArrayToObject(details, "saved");
  failed = cJSON_AddArrayToObject(details, "failed");
  for(i = 0; i < count; i++)
  {
    const wanted_t *w = &wanted[i];
    char out[4400];
    int damaged = 0;
    const char *why = NULL;
    int status;
    if(stopping())
    {
      result = "stopped";
      break;
    }
    if(w->entry == NULL)
    {
      cJSON *item = cJSON_CreateObject();
      cJSON_AddNumberToObject(item, "id", w->id);
      cJSON_AddStringToObject(item, "message", "It isn't in the list of found files.");
      cJSON_AddItemToArray(failed, item);
      continue;
    }
    status = save_one(disk, catalogue, destination, w, buffer, &pr, out, sizeof(out), &damaged, &why);
    if(status == STOPPED)
    {
      result = "stopped";
      break;
    }
    if(status == SAVED)
    {
      cJSON *item = cJSON_CreateObject();
      const char *base = out + dest_len;
      while(*base == '/' || *base == '\\')
        base++;
      cJSON_AddNumberToObject(item, "id", w->id);
      cJSON_AddItemToObject(item, "name", proto_text(base));
      if(damaged)
        cJSON_AddBoolToObject(item, "damaged", 1);
      if(saved_list != NULL)
      {
        /* The same, with where it went. */
        cJSON *line = cJSON_Duplicate(item, 1);
        char *text;
        cJSON_AddItemToObject(line, "folder", proto_text(destination));
        text = cJSON_PrintUnformatted(line);
        if(text != NULL)
        {
          fputs(text, saved_list);
          fputc('\n', saved_list);
          fflush(saved_list);
          free(text);
        }
        cJSON_Delete(line);
      }
      cJSON_AddItemToArray(saved, item);
      saved_count++;
      saved_bytes += cJSON_GetObjectItemCaseSensitive(w->entry, "size")->valuedouble;
    }
    else
    {
      cJSON *item = cJSON_CreateObject();
      cJSON_AddNumberToObject(item, "id", w->id);
      cJSON_AddItemToObject(item, "message", proto_text(why != NULL ? why : "It couldn't be saved."));
      cJSON_AddItemToArray(failed, item);
      if(status == NO_SPACE)
      {
        result = "no_space";
        message = "The folder's drive is full. Free some space, or choose another folder, and save the rest.";
        break;
      }
    }
    pr.files_done++;
    send_progress(&pr, 0);
  }
  send_progress(&pr, 1);
  if(saved_list != NULL)
    fclose(saved_list);
  cJSON_AddItemToObject(details, "destination", proto_text(destination));
  cJSON_AddNumberToObject(details, "files", saved_count);
  cJSON_AddNumberToObject(details, "bytes", saved_bytes);
  log_info("Saved %u of %u found files in %s: %s\n", saved_count, (unsigned int)count, destination, result);
  finished(result, message, details);
  for(i = 0; i < count; i++)
    cJSON_Delete(wanted[i].entry);
  free(wanted);
  free(buffer);
  disk->clean(disk);
}

int recover_found_worker(void)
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
  if(!cJSON_IsObject(request) || recover_found_check(request, &error) < 0)
  {
    finished("failed", error != NULL ? error : "The files to save didn't arrive.", NULL);
    cJSON_Delete(request);
    return 1;
  }
  static salvor_thread_t *volatile watcher;   /* runs until the worker ends */
  watcher = thread_start(watch_for_stop, NULL);
  if(watcher == NULL)
  {
    finished("failed", "Salvor couldn't start saving the files.", NULL);
    cJSON_Delete(request);
    return 1;
  }
  run(request);
  cJSON_Delete(request);
  return 0;
}
