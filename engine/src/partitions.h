/*
 * salvor-engine — Partitions: TestDisk's Analyse (the table on the drive and its
 * check), Quick and Deeper Search, its rules for a partition list, and writing the
 * table, through the staging disk (docs/protocol.md, "Partitions").
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_PARTITIONS_H
#define SALVOR_PARTITIONS_H

#include <stddef.h>
#include "cJSON.h"

/* Each request's params: 0, or -1 with *error set. */
int partitions_search_check(const cJSON *params, const char **error);
int partitions_check_check(const cJSON *params, const char **error);
int partitions_stage_check(const cJSON *params, const char **error);

/* `salvor-engine job search-partitions`: Quick or Deeper Search, as a job; "stop",
   "skip" and "jump" on its control channel. */
int partitions_search_worker(void);
/* `salvor-engine job check-partitions`: the table on the drive, or a list the app
   sends, checked by TestDisk's rules for the table type; one "reply" event. */
int partitions_check_worker(void);
/* `salvor-engine job stage-partitions`: writes the table through a staging disk and
   replies with the changes; nothing reaches the drive. */
int partitions_stage_worker(void);

struct param_disk_struct;
struct partition_struct;
/* A partition as the engine lists it from a search or check: the Partition object,
   with "td", TestDisk's own fields, so it can come back exactly as it was. */
cJSON *partitions_entry(struct param_disk_struct *disk, const struct partition_struct *partition);
/* Fills partition (from partition_new) from an entry's "td" and "status". 0, or -1
   with a message. */
int partitions_read_entry(const struct param_disk_struct *disk, const cJSON *entry,
    struct partition_struct *partition, char *error, size_t size);

#endif
