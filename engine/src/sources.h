/*
 * salvor-engine — drives, volumes and images: listing them and reading one.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_SOURCES_H
#define SALVOR_SOURCES_H

#include "cJSON.h"

/* {"drives": [...], "volumes": [...]}. Every device is opened read-only. */
cJSON *sources_list(void);

/* Partition table, partitions, warnings and the drive report for one drive,
   volume or image file. NULL with *error set when it can't be opened. */
cJSON *sources_open(const char *path, const char **error);

#endif
