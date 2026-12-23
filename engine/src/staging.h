/*
 * salvor-engine — the staging disk: TestDisk's own code writes to it as to any drive,
 * but nothing reaches the drive. Writes are kept as changes, reads see them, and the
 * changes go back to the app to review and commit (docs/protocol.md, "Changes").
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_STAGING_H
#define SALVOR_STAGING_H

#include <stddef.h>
#include "types.h"
#include "common.h"
#include "changes.h"

/* Wraps disk (opened read-only): from here on use the result in its place. Its
   clean() frees disk too. NULL when out of memory. */
disk_t *staging_new(disk_t *disk);

/* Stages changes the app kept from earlier, after checking the drive still holds each
   one's old bytes. 0, or -1 with a message: *changed is set when the drive no longer
   holds what these changes were made against. */
int staging_load(disk_t *staged, const changes_t *changes, int *changed, char *error, size_t size);

/* What has been staged: only the sectors whose bytes differ from the drive's, a run of
   them per change. 0, or -1 when out of memory. Free with changes_free. */
int staging_changes(disk_t *staged, changes_t *out);

#endif
