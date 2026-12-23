/*
 * salvor-engine — threads, a lock and worker processes on Linux.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <pthread.h>
#include <pwd.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include "protocol.h"
#include "child.h"

extern char **environ;

struct salvor_mutex
{
  pthread_mutex_t mutex;
};

salvor_mutex_t *mutex_new(void)
{
  salvor_mutex_t *m = malloc(sizeof(*m));
  if(m != NULL)
    pthread_mutex_init(&m->mutex, NULL);
  return m;
}

void mutex_lock(salvor_mutex_t *m)
{
  pthread_mutex_lock(&m->mutex);
}

void mutex_unlock(salvor_mutex_t *m)
{
  pthread_mutex_unlock(&m->mutex);
}

struct salvor_thread
{
  pthread_t thread;
  void (*fn)(void *);
  void *arg;
};

static void *thread_main(void *arg)
{
  salvor_thread_t *t = arg;
  t->fn(t->arg);
  return NULL;
}

salvor_thread_t *thread_start(void (*fn)(void *), void *arg)
{
  salvor_thread_t *t = malloc(sizeof(*t));
  if(t == NULL)
    return NULL;
  t->fn = fn;
  t->arg = arg;
  if(pthread_create(&t->thread, NULL, thread_main, t) != 0)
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
  pthread_join(t->thread, NULL);
  free(t);
}

struct child
{
  pid_t pid;
  int in_fd;
  line_reader_t *out;
};

child_t *child_start(const char *const *args)
{
  char self[PATH_MAX];
  const char *argv[16];
  int to_child[2] = { -1, -1 };
  int from_child[2] = { -1, -1 };
  posix_spawn_file_actions_t actions;
  ssize_t len;
  size_t n;
  pid_t pid;
  child_t *c;
  len = readlink("/proc/self/exe", self, sizeof(self) - 1);
  if(len <= 0)
    return NULL;
  self[len] = '\0';
  argv[0] = self;
  for(n = 0; args[n] != NULL && n + 2 < sizeof(argv) / sizeof(argv[0]); n++)
    argv[n + 1] = args[n];
  argv[n + 1] = NULL;
  /* Close-on-exec, so one worker never holds another's pipes open; the copies
     made for the child's stdin and stdout don't keep the flag. */
  if(pipe2(to_child, O_CLOEXEC) < 0)
    return NULL;
  if(pipe2(from_child, O_CLOEXEC) < 0)
  {
    close(to_child[0]);
    close(to_child[1]);
    return NULL;
  }
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_adddup2(&actions, to_child[0], 0);
  posix_spawn_file_actions_adddup2(&actions, from_child[1], 1);
  errno = posix_spawn(&pid, self, &actions, NULL, (char *const *)argv, environ);
  posix_spawn_file_actions_destroy(&actions);
  close(to_child[0]);
  close(from_child[1]);
  if(errno != 0)
  {
    close(to_child[1]);
    close(from_child[0]);
    return NULL;
  }
  c = calloc(1, sizeof(*c));
  if(c == NULL)
  {
    close(to_child[1]);
    close(from_child[0]);
    return NULL;
  }
  c->pid = pid;
  c->in_fd = to_child[1];
  c->out = line_reader_new(from_child[0]);
  if(c->out == NULL)
  {
    /* Without its stdin the worker reads the end of its input and stops. */
    close(from_child[0]);
    child_free(c);
    return NULL;
  }
  return c;
}

int child_write(child_t *c, const char *data, size_t len)
{
  while(len > 0)
  {
    const ssize_t n = write(c->in_fd, data, len);
    if(n < 0 && errno == EINTR)
      continue;
    if(n <= 0)
      return -1;
    data += n;
    len -= (size_t)n;
  }
  return 0;
}

char *child_read_line(child_t *c)
{
  return line_reader_next(c->out);
}

int child_wait(child_t *c)
{
  int status = 0;
  while(waitpid(c->pid, &status, 0) < 0)
  {
    if(errno != EINTR)
      return -1;
  }
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

void child_free(child_t *c)
{
  if(c == NULL)
    return;
  if(c->in_fd >= 0)
    close(c->in_fd);
  line_reader_free(c->out);
  free(c);
}

void worker_detach(void)
{
  /* Its own session: a signal for the app or the engine (Ctrl+C in a terminal,
     upstream's own kill(0, sig)) never reaches a scan, and a scan's never reaches
     them. A write to a parent that has gone fails instead of ending the scan
     before it saves its session. */
  setsid();
  signal(SIGPIPE, SIG_IGN);
}

int drop_to_user(char *error, size_t size)
{
  const char *uid_text = getenv("PKEXEC_UID");
  const struct passwd *pw;
  char *end = NULL;
  unsigned long value;
  uid_t uid;
  gid_t gid;
  if(geteuid() != 0 || uid_text == NULL || uid_text[0] == '\0')
    return 0;
  errno = 0;
  value = strtoul(uid_text, &end, 10);
  if(errno != 0 || end == uid_text || *end != '\0' || value == 0)
  {
    snprintf(error, size, "PKEXEC_UID isn't a user Salvor can switch to: %s", uid_text);
    return -1;
  }
  uid = (uid_t)value;
  pw = getpwuid(uid);
  gid = pw != NULL ? pw->pw_gid : (gid_t)uid;
  if((pw != NULL ? initgroups(pw->pw_name, gid) : setgroups(0, NULL)) != 0 ||
      setgid(gid) != 0 || setuid(uid) != 0)
  {
    snprintf(error, size, "Salvor couldn't switch to your user account: %s", strerror(errno));
    return -1;
  }
  /* Make sure there is no way back. */
  if(getuid() != uid || geteuid() != uid || setuid(0) == 0)
  {
    snprintf(error, size, "Salvor couldn't switch to your user account.");
    return -1;
  }
  return 0;
}

int run_as_user(int (*fn)(void *arg, char *error, size_t size), void *arg, char *error, size_t size)
{
  const char *uid_text = getenv("PKEXEC_UID");
  char *shared;
  pid_t pid;
  int status = 0;
  if(geteuid() != 0 || uid_text == NULL || uid_text[0] == '\0')
    return fn(arg, error, size);
  /* The child's message comes back through memory both processes see. */
  shared = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
  if(shared == MAP_FAILED)
  {
    snprintf(error, size, "Out of memory.");
    return -1;
  }
  shared[0] = '\0';
  pid = fork();
  if(pid < 0)
  {
    snprintf(error, size, "Salvor couldn't start a process as your user: %s", strerror(errno));
    munmap(shared, size);
    return -1;
  }
  if(pid == 0)
  {
    if(drop_to_user(shared, size) < 0)
      _exit(1);
    _exit(fn(arg, shared, size) == 0 ? 0 : 1);
  }
  while(waitpid(pid, &status, 0) < 0)
    if(errno != EINTR)
    {
      snprintf(error, size, "Salvor lost the process it started as your user: %s", strerror(errno));
      munmap(shared, size);
      return -1;
    }
  if(WIFEXITED(status) && WEXITSTATUS(status) == 0)
  {
    munmap(shared, size);
    return 0;
  }
  if(shared[0] != '\0')
    snprintf(error, size, "%s", shared);
  else
    snprintf(error, size, "The process Salvor started as your user stopped unexpectedly.");
  munmap(shared, size);
  return -1;
}
