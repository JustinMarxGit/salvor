/*
 * salvor-engine — Fix a video file (docs/protocol.md, "fix_video"): a copy of an MKV or
 * WebM video that won't play, or can't be skipped through, made so that it can.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_FIXVIDEO_H
#define SALVOR_FIXVIDEO_H

#include "cJSON.h"

/* Checks a fix_video request's params before a worker starts. 0, or -1 with a message
   for the app. */
int fix_video_check(const cJSON *params, const char **error);

/* `salvor-engine job fix-video`: the worker. Reads the request's params as one JSON line
   on stdin, checks the video, writes the fixed copy, and writes job_progress and
   job_finished events to stdout. "stop" on stdin, or the end of it, stops it, and a
   copy being written is removed. The video itself is only read. */
int fix_video_worker(void);

#endif
