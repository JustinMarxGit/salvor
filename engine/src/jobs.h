/*
 * salvor-engine — long jobs (a deep scan), each in a worker process of its own
 * (docs/protocol.md, "Jobs").
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_JOBS_H
#define SALVOR_JOBS_H

#include "protocol.h"

/* Starts `salvor-engine job <kind>`, hands it params, and answers request id with
   {"job": n}. From then on the worker's events reach the app with "job": n, ending
   with one job_finished. On failure, answers with an error instead. */
void jobs_start(proto_t *p, const cJSON *id, const char *kind, const cJSON *params);

/* Asks job n to stop. 0, or -1 when no such job is running. */
int jobs_stop(int n);

/* Whether any job is still running. */
int jobs_running(void);

/* Stops every job and waits until each has finished: before the engine exits. */
void jobs_shutdown(void);

#endif
