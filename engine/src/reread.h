/*
 * salvor-engine — what the system should know of a drive's partitions after a write,
 * and the steps that bring what it knows into line one partition at a time (Linux's
 * BLKPG, as `partx -u` does) when it can't read the whole table again.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_REREAD_H
#define SALVOR_REREAD_H

#include <stddef.h>
#include <stdint.h>
#include "cJSON.h"

/* One partition as the system numbers it: MBR slots 1 to 4 and logical partitions
   from 5 in the order of their chain, GPT entries from 1. start and size in bytes;
   extended marks an MBR extended partition, which the system keeps as a stub. */
typedef struct
{
  unsigned number;
  uint64_t start;
  uint64_t size;
  int extended;
} layout_part_t;

typedef struct layout_s
{
  layout_part_t *items;
  size_t n;
} layout_t;

#define LAYOUT_MAX 256

/* A layout sent with commit or undo ([{number, start, size, extended}]), each inside
   a drive of device_size bytes (0: not checked). 0, or -1 with a message. */
int layout_from_json(const cJSON *json, uint64_t device_size, layout_t *out, char *error, size_t size);
cJSON *layout_to_json(const layout_t *layout);
int layout_add(layout_t *layout, unsigned number, uint64_t start, uint64_t size, int extended);
void layout_free(layout_t *layout);

/* The partitions the system has for a drive, from its folder in sysfs
   (/sys/dev/block/MAJ:MIN): each subfolder with a "partition" file, its "start" and
   "size" counted in 512-byte units. 0, or -1 when the folder can't be read. */
int layout_from_sysfs(const char *dir, layout_t *out);

typedef enum { REREAD_DELETE, REREAD_RESIZE, REREAD_ADD } reread_kind_t;
typedef struct
{
  reread_kind_t kind;
  unsigned number;
  uint64_t start;
  uint64_t size;
} reread_step_t;

/* The size the system gives an extended partition: a stub of at most two 512-byte
   units, or one sector where sectors are larger (Linux's msdos.c). */
uint64_t layout_system_size(const layout_part_t *part, unsigned sector_size);

/* A partition's name as Linux gives it, from the drive's: sdb and 1 make sdb1, and a
   name ending in a digit takes a "p" (nvme0n1p1, mmcblk0p1, loop0p1). */
void layout_partition_name(const char *disk, unsigned number, char *out, size_t size);

/* The steps that turn what the system has (have) into wanted: deletions first, then
   resizes, then additions, so no step overlaps a partition that is about to go. steps
   must hold 2 * (have->n + wanted->n). Returns how many. */
size_t reread_plan(const layout_t *have, const layout_t *wanted, unsigned sector_size, reread_step_t *steps);

#endif
