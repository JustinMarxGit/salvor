/*
 * salvor-engine — Files: a partition's folders and files, read the way TestDisk's file
 * browser reads them (FAT, exFAT, NTFS, ext2/3/4), and copying them out.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_FILES_H
#define SALVOR_FILES_H

#include "cJSON.h"

/* list_dir's params (docs/protocol.md): 0, or -1 with *error set. */
int files_list_check(const cJSON *params, const char **error);
/* copy_files's params: 0, or -1 with *error set. */
int files_copy_check(const cJSON *params, const char **error);

/* TestDisk's Type: the filesystem a treat_as name stands for (fat12, fat16, fat32,
   exfat, ntfs, ext2, ext3, ext4), as an upart_type_t; UP_UNK (0) for any other. */
int files_treat_as_type(const char *name);

/* `salvor-engine job list-dir`: lists one folder and sends a "reply" event. */
int files_list_worker(void);
/* `salvor-engine job copy-files`: copies files and folders out, as a job. */
int files_copy_worker(void);

/* ntfs_deleted's params; `salvor-engine job ntfs-deleted`: NTFS's deleted files. */
int files_ntfs_deleted_check(const cJSON *params, const char **error);
int files_ntfs_deleted_worker(void);

/* save_file_list's params; `salvor-engine job file-list`: every file, in a CSV file. */
int files_save_list_check(const cJSON *params, const char **error);
int files_save_list_worker(void);

#endif
