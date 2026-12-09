/*
 * salvor-engine — JSON Lines transport (docs/protocol.md).
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif
#include "protocol.h"

/* Requests are small; anything this long is a broken peer, not a request. */
#define PROTO_MAX_LINE (16u * 1024u * 1024u)

#ifdef _WIN32
#define DEV_NULL "NUL"
#define td_dup _dup
#define td_dup2 _dup2
#define td_open _open
#define td_close _close
#else
#define DEV_NULL "/dev/null"
#define td_dup dup
#define td_dup2 dup2
#define td_open open
#define td_close close
#endif

/* Points fd 0 at the null device and fds 1 and 2 at the log (or the null
   device), so stray output from the core never mixes with protocol lines. */
static int redirect_std(const char *log_path)
{
  int null_fd = td_open(DEV_NULL, O_RDWR);
  int out_fd = null_fd;
  if(null_fd < 0)
    return -1;
  if(log_path != NULL)
  {
#ifdef _WIN32
    out_fd = td_open(log_path, _O_WRONLY | _O_CREAT | _O_APPEND | _O_BINARY, 0600);
#else
    out_fd = td_open(log_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
#endif
    if(out_fd < 0)
      out_fd = null_fd;
  }
  fflush(stdout);
  fflush(stderr);
  if(td_dup2(null_fd, 0) < 0 || td_dup2(out_fd, 1) < 0 || td_dup2(out_fd, 2) < 0)
    return -1;
  if(out_fd != null_fd)
    td_close(out_fd);
  td_close(null_fd);
  return 0;
}

static int keep_private(int fd)
{
#ifdef _WIN32
  _setmode(fd, _O_BINARY);
#else
  if(fcntl(fd, F_SETFD, FD_CLOEXEC) < 0)
    return -1;
#endif
  return 0;
}

int proto_open_stdio(proto_t *p, const char *log_path)
{
  const int in_fd = td_dup(0);
  const int out_fd = td_dup(1);
  if(in_fd < 0 || out_fd < 0 || keep_private(in_fd) < 0 || keep_private(out_fd) < 0)
    return -1;
  if(redirect_std(log_path) < 0)
    return -1;
  p->in = fdopen(in_fd, "rb");
  p->out = fdopen(out_fd, "wb");
  return (p->in != NULL && p->out != NULL) ? 0 : -1;
}

#ifdef _WIN32
int proto_open_pipe(proto_t *p, const char *pipe_name, unsigned long gui_pid, const char *log_path)
{
  HANDLE pipe = INVALID_HANDLE_VALUE;
  int tries;
  int in_fd, out_fd;
  for(tries = 0; tries < 50 && pipe == INVALID_HANDLE_VALUE; tries++)
  {
    ULONG server_pid = 0;
    pipe = CreateFileA(pipe_name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
        SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
    if(pipe == INVALID_HANDLE_VALUE)
    {
      if(GetLastError() != ERROR_PIPE_BUSY)
        return -1;
      WaitNamedPipeA(pipe_name, 200);
      continue;
    }
    if(!GetNamedPipeServerProcessId(pipe, &server_pid) || server_pid != gui_pid)
    {
      CloseHandle(pipe);
      pipe = INVALID_HANDLE_VALUE;
      Sleep(100);
    }
  }
  if(pipe == INVALID_HANDLE_VALUE)
    return -1;
  in_fd = _open_osfhandle((intptr_t)pipe, _O_BINARY);
  if(in_fd < 0)
  {
    CloseHandle(pipe);
    return -1;
  }
  out_fd = _dup(in_fd);
  if(out_fd < 0 || redirect_std(log_path) < 0)
    return -1;
  p->in = fdopen(in_fd, "rb");
  p->out = fdopen(out_fd, "wb");
  return (p->in != NULL && p->out != NULL) ? 0 : -1;
}
#endif

char *proto_read_line(proto_t *p)
{
  size_t len = 0;
  size_t cap = 1024;
  char *line = malloc(cap);
  int c;
  if(line == NULL)
    return NULL;
  while((c = fgetc(p->in)) != EOF && c != '\n')
  {
    if(len + 1 >= cap)
    {
      char *bigger;
      if(cap >= PROTO_MAX_LINE)
      {
        free(line);
        return NULL;
      }
      cap *= 2;
      bigger = realloc(line, cap);
      if(bigger == NULL)
      {
        free(line);
        return NULL;
      }
      line = bigger;
    }
    line[len++] = (char)c;
  }
  if(c == EOF && len == 0)
  {
    free(line);
    return NULL;
  }
  if(len > 0 && line[len - 1] == '\r')
    len--;
  line[len] = '\0';
  return line;
}

void proto_send(proto_t *p, cJSON *msg)
{
  char *text = cJSON_PrintUnformatted(msg);
  cJSON_Delete(msg);
  if(text == NULL)
    return;
  fputs(text, p->out);
  fputc('\n', p->out);
  fflush(p->out);
  cJSON_free(text);
}

static cJSON *with_id(const cJSON *id)
{
  cJSON *msg = cJSON_CreateObject();
  cJSON_AddItemToObject(msg, "id", id != NULL ? cJSON_Duplicate(id, 1) : cJSON_CreateNull());
  return msg;
}

void proto_reply(proto_t *p, const cJSON *id, cJSON *result)
{
  cJSON *msg = with_id(id);
  cJSON_AddItemToObject(msg, "result", result != NULL ? result : cJSON_CreateObject());
  proto_send(p, msg);
}

void proto_error(proto_t *p, const cJSON *id, const char *code, const char *message)
{
  cJSON *msg = with_id(id);
  cJSON *error = cJSON_AddObjectToObject(msg, "error");
  cJSON_AddStringToObject(error, "code", code);
  cJSON_AddStringToObject(error, "message", message);
  proto_send(p, msg);
}
