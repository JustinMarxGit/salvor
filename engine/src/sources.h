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

struct param_disk_struct;

/* Partition table, partitions, warnings and the drive report for one drive,
   volume or image file. table is a table type id to use instead of the one TestDisk
   works out, or NULL. NULL with *error set when it can't be opened. */
cJSON *sources_open(const char *path, const char *table, const char **error);

/* The "table" param of open_source, deep_scan and trim_check: left out or null for the
   type TestDisk works out, else intel, gpt, humax, mac, none, sun or xbox (TestDisk's
   own list). 0 with *table set (NULL when none was given), or -1 with *error set. */
int sources_table_param(const cJSON *params, const char **table, const char **error);

/* Uses a table type chosen by id on an open disk, once autodetect_arch has run, as
   TestDisk's own menu does (chgarch.c). NULL keeps the type worked out. */
void sources_use_table(struct param_disk_struct *disk, const char *table);

#endif
