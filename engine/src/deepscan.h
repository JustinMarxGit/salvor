/*
 * salvor-engine — Deep scan: PhotoRec's recovery, run as a job (docs/protocol.md).
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_DEEPSCAN_H
#define SALVOR_DEEPSCAN_H

#include "cJSON.h"

/* Every file format PhotoRec can recover, in its own order: list_formats. */
cJSON *formats_list(void);

/* Checks a deep_scan request's params before a worker starts. 0, or -1 with a
   message for the app. */
int deep_scan_check(const cJSON *params, const char **error);

/* trim_check: samples of a partition's free space, to tell whether deleted files are
   likely to have been erased (docs/protocol.md). NULL with *error when it can't. */
cJSON *trim_check(const cJSON *params, const char **error);

/* `salvor-engine job deep-scan`: the worker. Reads the request's params as one JSON
   line on stdin, scans, and writes job_progress and job_finished events (and log
   lines) to stdout. "stop" on stdin, or the end of it, stops the scan; a stopped
   scan saves its session (photorec.ses) in the destination. */
int deep_scan_worker(void);

#endif
