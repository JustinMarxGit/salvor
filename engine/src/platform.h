/*
 * salvor-engine — facts about drives that the TestDisk core doesn't collect.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_PLATFORM_H
#define SALVOR_PLATFORM_H

#include <stdio.h>
#include <time.h>

/* -1 means unknown in every int field. */
typedef struct
{
  char bus[16];       /* sata, nvme, usb, sd, scsi, sas, virtio, virtual, raid, loop, nbd, unknown */
  char firmware[64];  /* only when the core didn't find it */
  char model[128];    /* only when the core didn't find it */
  int removable;
  int rotational;     /* 0 for SSDs and flash */
  int trim;           /* the drive accepts TRIM, so deleted data may already be erased */
  int read_only;      /* write-protected: SD card lock switch, read-only device */
  int system;         /* holds the running operating system or its files */
  int volume;         /* a Windows drive letter rather than a physical drive */
} device_extra_t;

const char *platform_name(void);  /* "linux" or "windows" */
int platform_is_admin(void);
void platform_device_extra(const char *device, device_extra_t *extra);

/* Files that recover_found saves, by UTF-8 path, so names in any language work on
   Windows too. platform_create_file opens a new file for writing and fails with
   errno EEXIST if the name is taken; the result is a file descriptor, or -1. */
int platform_create_file(const char *path);
int platform_remove_file(const char *path);
/* Makes a folder; 0 when it was made, -1 with errno (EEXIST when something has that
   name already). */
int platform_make_folder(const char *path);
/* Removes an empty folder. */
int platform_remove_folder(const char *path);
/* Moves a file to a name in the same filesystem, replacing what has that name: only
   used for a name just reserved with platform_create_file. */
int platform_move_over(const char *from, const char *to);
/* The file's modified (and accessed) time. 0, or -1. */
int platform_set_file_time(int fd, time_t when);
/* By UTF-8 path: 1 if it is a folder (or a file), else 0; a file opened to read. */
int platform_is_folder(const char *path);
int platform_is_file(const char *path);
FILE *platform_open_to_read(const char *path);
/* Opened to write from the start ("wb"), or to add to the end ("ab"). */
FILE *platform_open_to_write(const char *path);
FILE *platform_open_to_append(const char *path);

#endif
