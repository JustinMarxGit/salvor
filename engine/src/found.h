/*
 * salvor-engine — Save found files: what a list-mode deep scan found, saved under the
 * names the person chose, where they chose (docs/protocol.md, "recover_found").
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_FOUND_H
#define SALVOR_FOUND_H

#include <stdint.h>
#include <stdio.h>
#include "cJSON.h"

/* drive.json, beside a search's found.jsonl: the drive its files were found on, by
   its size and, when the drive gives them, its model and serial number. Another drive
   can take the same name (/dev/sdb, PhysicalDrive1) later, and reading it at the
   places the list gives would save someone else's data under the names they chose.
   found_note_drive writes the note at path: 0, or -1. found_same_drive says whether
   the drive matches the note at path: 1 when it does or there is no note to go by
   (the model and serial count only when both sides have them), 0 when it doesn't. */
/* A line of found.jsonl, of any length (a file in many pieces has many runs), to free;
   NULL at the end of the file. */
char *found_read_line(FILE *f);

int found_note_drive(const char *path, uint64_t size, const char *model, const char *serial);
int found_same_drive(const char *path, uint64_t size, const char *model, const char *serial);

/* Checks a recover_found request's params before a worker starts. 0, or -1 with a
   message for the app. */
int recover_found_check(const cJSON *params, const char **error);

/* `salvor-engine job recover-found`: the worker. Reads the request's params as one
   JSON line on stdin, saves the files, and writes job_progress and job_finished
   events to stdout. "stop" on stdin, or the end of it, stops it; files already saved
   stay, the one being written is removed. Each file saved is noted in saved.jsonl
   beside the list, unless the request is for a copy to look at ("copy": true). */
int recover_found_worker(void);

#endif
