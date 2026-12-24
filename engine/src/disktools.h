/*
 * salvor-engine — Disk tools: the sector viewer (TestDisk's hidden Editor).
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_DISKTOOLS_H
#define SALVOR_DISKTOOLS_H

#include <stddef.h>
#include "cJSON.h"

/* read_sectors: count sectors (1 to 64) from lba, or from a cylinder, head and sector,
   read as the drive holds them with any pending changes on top (docs/protocol.md). With
   log, TestDisk's hex dump of them goes to the log too, as its Editor's Dump does. NULL
   with *code (bad_params, open_failed, out_of_range, read_failed) and a message. */
cJSON *disktools_read_sectors(const cJSON *params, const char **code, char *error, size_t size);

#endif
