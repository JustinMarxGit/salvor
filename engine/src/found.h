/*
 * salvor-engine — Save found files: what a list-mode deep scan found, saved under the
 * names the person chose, where they chose (docs/protocol.md, "recover_found").
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_FOUND_H
#define SALVOR_FOUND_H

#include "cJSON.h"

/* Checks a recover_found request's params before a worker starts. 0, or -1 with a
   message for the app. */
int recover_found_check(const cJSON *params, const char **error);

/* `salvor-engine job recover-found`: the worker. Reads the request's params as one
   JSON line on stdin, saves the files, and writes job_progress and job_finished
   events to stdout. "stop" on stdin, or the end of it, stops it; files already saved
   stay, the one being written is removed. */
int recover_found_worker(void);

#endif
