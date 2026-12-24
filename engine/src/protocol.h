/*
 * salvor-engine — JSON Lines transport (docs/protocol.md).
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_PROTOCOL_H
#define SALVOR_PROTOCOL_H

#include <stdio.h>
#include "cJSON.h"

/* Raised when a message changes in a way an older GUI can't read. */
#define SALVOR_PROTOCOL 1

typedef struct proto proto_t;
struct proto
{
  FILE *in;
  FILE *out;
  /* When set (the elevated Windows broker), hello must carry this token. */
  const char *token;
  int greeted;
  int quit;
  /* Read-only mode (Settings → Safety): commit and undo are refused while set. */
  int read_only;
};

/* Takes the protocol off stdin/stdout: the TestDisk core prints in places, and
   none of that may reach the GUI as a protocol line. Afterwards fd 0 reads
   nothing and fds 1 and 2 go to log_path, or are discarded when it is NULL. */
int proto_open_stdio(proto_t *p, const char *log_path);

#ifdef _WIN32
/* Connects to the named pipe the GUI created (the elevated broker), and only
   to an instance that process gui_pid serves: another process of the same user
   could open a second instance under the same name. */
int proto_open_pipe(proto_t *p, const char *pipe_name, unsigned long gui_pid, const char *log_path);
#endif

/* A worker's side of the pipes its broker started it with (child.h): events go
   out on p (stdout); what the broker sends comes in on *control (stdin), read with
   a line_reader. Stray output from the core goes to stderr, which is the broker's
   log; fd 0 then reads nothing. */
int proto_open_worker(proto_t *p, int *control);

/* One line without its end of line, malloc'd; NULL at end of input. */
char *proto_read_line(proto_t *p);

/* Lines from a pipe, read without C stdio. A thread waiting in stdio holds its
   stream's lock, and fflush(NULL), which the core calls (log_flush() with no log
   file), takes every stream's lock: it would wait for that thread forever. */
typedef struct line_reader line_reader_t;
line_reader_t *line_reader_new(int fd);
/* One line without its end of line, malloc'd; NULL at the end. */
char *line_reader_next(line_reader_t *r);
/* Closes the fd too. */
void line_reader_free(line_reader_t *r);

/* A JSON string for text from a disk or from TestDisk, which may be in any
   encoding: invalid UTF-8 becomes U+FFFD and trailing spaces go. NULL gives null. */
cJSON *proto_text(const char *s);

/* Each of these takes ownership of the cJSON passed in. Any thread may send: each
   message goes out whole, as one line. */
void proto_send(proto_t *p, cJSON *msg);
void proto_reply(proto_t *p, const cJSON *id, cJSON *result);
void proto_error(proto_t *p, const cJSON *id, const char *code, const char *message);

#endif
