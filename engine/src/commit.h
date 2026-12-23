/*
 * salvor-engine — commit and undo: the only code that writes to a drive
 * (docs/protocol.md, "commit" and "undo").
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_COMMIT_H
#define SALVOR_COMMIT_H

#include "cJSON.h"

/* commit's params (path, changes, backup) and undo's (path, changes): 0, or -1 with
   *error set. The changes themselves are read in the worker. */
int commit_check(const cJSON *params, const char **error);
int undo_check(const cJSON *params, const char **error);

/* `salvor-engine job commit`: checks the drive still holds each change's old bytes,
   saves them in the backup file, writes the new ones, reads them back, and asks the
   system to read the partition table again. Sends one "reply" event. */
int commit_worker(void);
/* `salvor-engine job undo`: the same, back the other way, from a backup's changes;
   no backup of its own (the one it comes from holds both). */
int undo_worker(void);

#endif
