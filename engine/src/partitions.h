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
int partitions_add_check(const cJSON *params, const char **error);
int partitions_save_check(const cJSON *params, const char **error);
int partitions_load_check(const cJSON *params, const char **error);

/* partition_types: the types a table's partitions can have, and the filesystems
   TestDisk can take a partition for (TestDisk's T). NULL with *error for a table
   TestDisk doesn't know. Needs no drive. */
cJSON *partitions_types(const cJSON *params, const char **error);

/* `salvor-engine job search-partitions`: Quick or Deeper Search, as a job; "stop",
   "skip" and "jump" on its control channel. */
int partitions_search_worker(void);
/* `salvor-engine job check-partitions`: the table on the drive, or a list the app
   sends, checked by TestDisk's rules for the table type; one "reply" event. */
int partitions_check_worker(void);
/* `salvor-engine job stage-partitions`: writes the table through a staging disk and
   replies with the changes; nothing reaches the drive. */
int partitions_stage_worker(void);
/* `salvor-engine job add-partition`: a partition added by hand (TestDisk's A), checked
   and given the status TestDisk would give it; replies with the new list. */
int partitions_add_worker(void);
/* look_at_offset: a partition at a first sector the person gives (TestDisk's addpart),
   what it holds found as TestDisk finds it on a drive with no table; nothing written.
   `salvor-engine job look-at-offset` replies {found, partition}. */
int partitions_offset_check(const cJSON *params, const char **error);
int partitions_offset_worker(void);
/* `salvor-engine job save-partitions`: adds a list to a backup.log (TestDisk's
   Backup), as the person's user. */
int partitions_save_worker(void);
/* `salvor-engine job load-partitions`: the lists in a backup.log, or one of them merged
   into a list (TestDisk's Load backup). */
int partitions_load_worker(void);

struct param_disk_struct;
struct partition_struct;
/* A partition as the engine lists it from a search or check: the Partition object,
   with "td", TestDisk's own fields, so it can come back exactly as it was. */
cJSON *partitions_entry(struct param_disk_struct *disk, const struct partition_struct *partition);
/* Fills partition (from partition_new) from an entry's "td" and "status". 0, or -1
   with a message. */
int partitions_read_entry(const struct param_disk_struct *disk, const cJSON *entry,
    struct partition_struct *partition, char *error, size_t size);
/* The partition a request names, into partition (from partition_new): one the drive's
   table has, by its first sector and size in bytes ({"start", "size"}), or one a check
   or a search gave (with "td"). 0, or -1 with *code (bad_params, no_partition) and a
   message. */
int partitions_find(struct param_disk_struct *disk, const cJSON *entry, struct partition_struct *partition,
    const char **code, char *error, size_t size);
/* Opens params' "path" read-only (its "table" type, if given) with params' "changes"
   staged on it: anything TestDisk writes to the result stays staged. NULL with *code
   (open_failed, bad_params, drive_changed, read_failed) and a message. */
struct param_disk_struct *partitions_open_staged(const cJSON *params, const char **code, char *error, size_t size);

#endif
