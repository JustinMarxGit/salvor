/*
 * salvor-engine — Repair: TestDisk's boot sector tools (Org. BS, Backup BS, Rebuild BS,
 * Repair FAT, Init Root, Repair MFT), ext2/3/4 backup superblocks, MBR boot code and
 * clearing the partition table, run on a staging disk (docs/protocol.md, check_boot,
 * stage_repair, ext_superblocks).
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_REPAIR_H
#define SALVOR_REPAIR_H

#include "cJSON.h"

/* Request checks, run by the broker before a worker starts: 0, or -1 with a message. */
int repair_check_boot_check(const cJSON *params, const char **error);
int repair_stage_check(const cJSON *params, const char **error);
int repair_superblocks_check(const cJSON *params, const char **error);

/* Workers (salvor-engine job <kind>): read the request from the control line, reply or
   finish, and return the process's exit status. */
int repair_check_boot_worker(void);
int repair_stage_worker(void);
int repair_superblocks_worker(void);

#endif
