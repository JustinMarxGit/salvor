/*
 * salvor-engine — what Fix a video file's two halves share: fixvideo.c (Matroska, and
 * the worker) and fixmp4.c (MP4 and MOV). Not for other files.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_FIXVIDEO_INT_H
#define SALVOR_FIXVIDEO_INT_H

#include <stdint.h>
#include <stdio.h>
#include <time.h>
#include "cJSON.h"

/* The video is read through a window this large. */
#define WINDOW (4u << 20)
/* The copy is written this much at a time. */
#define OUT_BUFFER (1u << 20)
/* Longer names are refused: filesystems allow 255 bytes, and Salvor may add " (2)". */
#define NAME_MAX_BYTES 240

/* A file read through a window. */
typedef struct
{
  FILE *f;
  uint64_t size;
  unsigned char *buf;
  uint64_t at;          /* where the window starts in the file */
  size_t len;           /* and how much of it is read */
  int error;            /* a read failed */
} src_t;

typedef struct
{
  const char *phase;
  uint64_t done;
  uint64_t total;
  time_t start;
  time_t sent;
} progress_t;

/* Bytes gathered in memory. */
typedef struct
{
  unsigned char *p;
  size_t n;
  size_t cap;
  int failed;
} mem_t;

/* The copy being written. */
typedef struct
{
  int fd;
  unsigned char *buf;
  size_t n;
  int error;                    /* errno of a write that failed, or 0 */
  progress_t *pr;
} out_t;

int fv_src_open(src_t *s, const char *path);
void fv_src_close(src_t *s);
/* The bytes at offset: as many as the window holds from there, at least 64 unless the
   file ends sooner. NULL past the end, or when the file can't be read there. */
const unsigned char *fv_peek(src_t *s, uint64_t offset, size_t *got);
/* len bytes from offset, in memory of their own (16 MiB at most); NULL if they can't be. */
unsigned char *fv_read_range(src_t *s, uint64_t from, uint64_t len);

void fv_finished(const char *result, const char *message, cJSON *details);
/* The details of a working video that can't be used: needs "other_reference", why
   ("unreadable", "not_whole", "other_format", or NULL when it was recorded another way),
   and the video's format when it's known. */
cJSON *fv_other_reference(const char *why, const char *format);
/* Whether a file starts the way an MP4 or MOV does: with a box. */
int fv_looks_like_mp4(src_t *s);
int fv_stopping(void);
void fv_send_progress(progress_t *pr, int always);

void fv_mem_put(mem_t *m, const void *data, size_t len);
void fv_out_flush(out_t *o);
void fv_out_put(out_t *o, const void *data, size_t len);
/* 0, or -1 when stopped or the file couldn't be read. */
int fv_out_copy(out_t *o, src_t *s, uint64_t from, uint64_t len);

int fv_usable_name(const char *name);
/* destination/name, or "name (2).ext" and so on when the name is taken; the file is
   created and opened. -1 with errno set when it couldn't be. */
int fv_create_unique(const char *destination, const char *name, char *path, size_t size);
const char *fv_base_name(const char *path);
/* "<name> (fixed).<ext>", the name cut to fit at a whole character. */
void fv_default_name(const char *file, const char *ext, char *out, size_t size);

/* MP4 and MOV (fixmp4.c), on a video whose first box is an MP4 one: the copy is made
   and the job finished (fv_finished) there. */
void fix_mp4(src_t *in, const char *file, const char *destination, const char *reference,
    const char *name);

#endif
