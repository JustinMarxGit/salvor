/*
 * salvor-engine — threads, a lock and worker processes on Windows.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>
#include "protocol.h"
#include "child.h"

struct salvor_mutex
{
  CRITICAL_SECTION section;
};

salvor_mutex_t *mutex_new(void)
{
  salvor_mutex_t *m = malloc(sizeof(*m));
  if(m != NULL)
    InitializeCriticalSection(&m->section);
  return m;
}

void mutex_lock(salvor_mutex_t *m)
{
  EnterCriticalSection(&m->section);
}

void mutex_unlock(salvor_mutex_t *m)
{
  LeaveCriticalSection(&m->section);
}

struct salvor_thread
{
  HANDLE thread;
  void (*fn)(void *);
  void *arg;
};

static unsigned __stdcall thread_main(void *arg)
{
  salvor_thread_t *t = arg;
  t->fn(t->arg);
  return 0;
}

salvor_thread_t *thread_start(void (*fn)(void *), void *arg)
{
  salvor_thread_t *t = malloc(sizeof(*t));
  if(t == NULL)
    return NULL;
  t->fn = fn;
  t->arg = arg;
  /* _beginthreadex, not CreateThread, so the C runtime is set up for the thread. */
  t->thread = (HANDLE)_beginthreadex(NULL, 0, thread_main, t, 0, NULL);
  if(t->thread == NULL)
  {
    free(t);
    return NULL;
  }
  return t;
}

void thread_join(salvor_thread_t *t)
{
  if(t == NULL)
    return;
  WaitForSingleObject(t->thread, INFINITE);
  CloseHandle(t->thread);
  free(t);
}

struct child
{
  HANDLE process;
  HANDLE in;
  line_reader_t *out;
};

/* An inheritable copy of our stderr for the child, or of NUL when there is none. */
static HANDLE inheritable_stderr(void)
{
  SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
  const HANDLE err = (HANDLE)_get_osfhandle(2);
  HANDLE copy = NULL;
  if(err != INVALID_HANDLE_VALUE && err != (HANDLE)-2 &&
      DuplicateHandle(GetCurrentProcess(), err, GetCurrentProcess(), &copy, 0, TRUE, DUPLICATE_SAME_ACCESS))
    return copy;
  return CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
}

child_t *child_start(const char *const *args)
{
  wchar_t self[32768];
  wchar_t command[34000];
  SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
  HANDLE in_read = NULL, in_write = NULL, out_read = NULL, out_write = NULL, err = NULL;
  HANDLE handles[3];
  LPPROC_THREAD_ATTRIBUTE_LIST attributes = NULL;
  SIZE_T attributes_size = 0;
  STARTUPINFOEXW si;
  PROCESS_INFORMATION pi;
  child_t *c = NULL;
  size_t i;
  int fd;
  const DWORD len = GetModuleFileNameW(NULL, self, sizeof(self) / sizeof(self[0]));
  if(len == 0 || len >= sizeof(self) / sizeof(self[0]))
    return NULL;
  {
    /* "program" arg arg: the arguments are Salvor's own ASCII words (job,
       deep-scan), so they need no quoting. */
    const size_t room = sizeof(command) / sizeof(command[0]) - 1;
    size_t used = 0;
    command[used++] = L'"';
    for(i = 0; self[i] != L'\0' && used < room; i++)
      command[used++] = self[i];
    if(used < room)
      command[used++] = L'"';
    for(i = 0; args[i] != NULL; i++)
    {
      const char *s;
      if(used < room)
        command[used++] = L' ';
      for(s = args[i]; *s != '\0' && used < room; s++)
        command[used++] = (wchar_t)(unsigned char)*s;
    }
    command[used] = L'\0';
  }
  if(!CreatePipe(&in_read, &in_write, &sa, 0) || !CreatePipe(&out_read, &out_write, &sa, 0))
    goto fail;
  /* Only the child's ends are inherited. */
  SetHandleInformation(in_write, HANDLE_FLAG_INHERIT, 0);
  SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0);
  err = inheritable_stderr();
  if(err == INVALID_HANDLE_VALUE || err == NULL)
    goto fail;
  /* And only these three: never the pipe to the app, nor another worker's. */
  handles[0] = in_read;
  handles[1] = out_write;
  handles[2] = err;
  InitializeProcThreadAttributeList(NULL, 1, 0, &attributes_size);
  attributes = malloc(attributes_size);
  if(attributes == NULL || !InitializeProcThreadAttributeList(attributes, 1, 0, &attributes_size))
    goto fail;
  if(!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof(handles), NULL, NULL))
  {
    DeleteProcThreadAttributeList(attributes);
    goto fail;
  }
  memset(&si, 0, sizeof(si));
  si.StartupInfo.cb = sizeof(si);
  si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  si.StartupInfo.hStdInput = in_read;
  si.StartupInfo.hStdOutput = out_write;
  si.StartupInfo.hStdError = err;
  si.lpAttributeList = attributes;
  if(!CreateProcessW(self, command, NULL, NULL, TRUE,
        EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP,
        NULL, NULL, &si.StartupInfo, &pi))
  {
    DeleteProcThreadAttributeList(attributes);
    goto fail;
  }
  DeleteProcThreadAttributeList(attributes);
  free(attributes);
  attributes = NULL;
  CloseHandle(pi.hThread);
  CloseHandle(in_read);
  CloseHandle(out_write);
  CloseHandle(err);
  c = calloc(1, sizeof(*c));
  fd = _open_osfhandle((intptr_t)out_read, _O_RDONLY | _O_BINARY);
  if(c != NULL && fd >= 0)
    c->out = line_reader_new(fd);
  if(c == NULL || c->out == NULL)
  {
    /* The worker started; without its stdin it reads the end of its input and stops. */
    CloseHandle(in_write);
    if(fd >= 0)
      _close(fd);
    else
      CloseHandle(out_read);
    CloseHandle(pi.hProcess);
    free(c);
    return NULL;
  }
  c->process = pi.hProcess;
  c->in = in_write;
  return c;
fail:
  free(attributes);
  if(in_read != NULL) CloseHandle(in_read);
  if(in_write != NULL) CloseHandle(in_write);
  if(out_read != NULL) CloseHandle(out_read);
  if(out_write != NULL) CloseHandle(out_write);
  if(err != NULL && err != INVALID_HANDLE_VALUE) CloseHandle(err);
  return NULL;
}

int child_write(child_t *c, const char *data, size_t len)
{
  while(len > 0)
  {
    DWORD written = 0;
    if(!WriteFile(c->in, data, (DWORD)len, &written, NULL) || written == 0)
      return -1;
    data += written;
    len -= written;
  }
  return 0;
}

char *child_read_line(child_t *c)
{
  return line_reader_next(c->out);
}

int child_wait(child_t *c)
{
  DWORD code = 0;
  WaitForSingleObject(c->process, INFINITE);
  if(!GetExitCodeProcess(c->process, &code))
    return -1;
  return (int)code;
}

void child_free(child_t *c)
{
  if(c == NULL)
    return;
  CloseHandle(c->in);
  line_reader_free(c->out);
  CloseHandle(c->process);
  free(c);
}

void worker_detach(void)
{
  /* CREATE_NEW_PROCESS_GROUP already keeps Ctrl+C away; writes to a pipe whose
     reader has gone fail with an error on Windows, they don't end the process. */
}

int drop_to_user(char *error, size_t size)
{
  (void)error;
  (void)size;
  return 0;
}

int run_as_user(int (*fn)(void *arg, char *error, size_t size), void *arg, char *error, size_t size)
{
  return fn(arg, error, size);
}
