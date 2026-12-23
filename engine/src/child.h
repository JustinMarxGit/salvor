/*
 * salvor-engine — threads, a lock, and the worker processes long jobs run in
 * (docs/protocol.md, "Jobs"). One file per platform: child_linux.c, child_windows.c.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_CHILD_H
#define SALVOR_CHILD_H

#include <stddef.h>

typedef struct salvor_mutex salvor_mutex_t;
/* A lock that never needs freeing: the engine keeps its few locks until it exits. */
salvor_mutex_t *mutex_new(void);
void mutex_lock(salvor_mutex_t *m);
void mutex_unlock(salvor_mutex_t *m);

typedef struct salvor_thread salvor_thread_t;
/* Runs fn(arg) on a new thread; NULL if it couldn't start. */
salvor_thread_t *thread_start(void (*fn)(void *), void *arg);
/* Waits for the thread to end and frees it. */
void thread_join(salvor_thread_t *t);

typedef struct child child_t;
/* Starts this program again with args (a NULL-terminated list, without the program
   itself) in its own process group. Its stdin and stdout are pipes to this process;
   its stderr is ours (the log, or nothing). NULL if it couldn't start. */
child_t *child_start(const char *const *args);
/* Writes to the child's stdin. 0 when everything was written; -1 once it has gone. */
int child_write(child_t *c, const char *data, size_t len);
/* The next line the child wrote to its stdout, malloc'd; NULL once it has closed it. */
char *child_read_line(child_t *c);
/* Waits for the child to exit: its exit code, or -1 when a signal ended it. */
int child_wait(child_t *c);
void child_free(child_t *c);

/* A worker's start: its own process group, so signals meant for the app or the
   engine (Ctrl+C in a terminal) never reach it, and writes to an engine that has
   gone fail rather than end it (SIGPIPE), so a scan always saves its session. */
void worker_detach(void);

/* Linux, when started through pkexec: from here on run as the user who asked
   (PKEXEC_UID), with their groups, so what a job writes belongs to them and a folder
   only they can reach works. Devices opened before this stay open. 0 when done or
   nothing to do; -1 with a message when the switch failed (the job must not go on). */
int drop_to_user(char *error, size_t size);

/* Runs fn(arg, error, size) as the user who asked, for a step that must make files of
   theirs while the rest of the job keeps admin rights (commit writes its backup file,
   then the drive). Linux through pkexec: in a process of its own that drops to
   PKEXEC_UID and exits, so this one never does; otherwise fn is just called. Returns
   fn's result: 0, or -1 with a message. */
int run_as_user(int (*fn)(void *arg, char *error, size_t size), void *arg, char *error, size_t size);

#endif
