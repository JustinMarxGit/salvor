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

/* For a request whose work could trip over damaged data (list_dir): starts
   `salvor-engine job <kind>`, hands it params, and answers request id with what the
   worker sends in its "reply" event, {"result": ...} or {"error": {code, message}}.
   Its other events (log) go on as they are. If the worker ends without a reply, the
   answer is the error worker_failed with crashed as its message. Returns at once. */
void jobs_call(proto_t *p, const cJSON *id, const char *kind, const cJSON *params, const char *crashed);

/* Asks job n to stop. 0, or -1 when no such job is running. */
int jobs_stop(int n);
/* Sends job n a line on its control channel ("stop", or "skip" and "jump" for a
   partition search). 0, or -1 when no such job is running. */
int jobs_send(int n, const char *what);

/* Whether any job is still running. */
int jobs_running(void);

/* Stops every job and waits until each has finished: before the engine exits. */
void jobs_shutdown(void);

#endif
