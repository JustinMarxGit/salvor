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

/* One line without its end of line, malloc'd; NULL at end of input. */
char *proto_read_line(proto_t *p);

/* A JSON string for text from a disk or from TestDisk, which may be in any
   encoding: invalid UTF-8 becomes U+FFFD and trailing spaces go. NULL gives null. */
cJSON *proto_text(const char *s);

/* Each of these takes ownership of the cJSON passed in. */
void proto_send(proto_t *p, cJSON *msg);
void proto_reply(proto_t *p, const cJSON *id, cJSON *result);
void proto_error(proto_t *p, const cJSON *id, const char *code, const char *message);

#endif
