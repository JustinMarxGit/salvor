/*
 * salvor-engine — facts about drives that the TestDisk core doesn't collect.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_PLATFORM_H
#define SALVOR_PLATFORM_H

#include <stddef.h>
#include <stdint.h>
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

/* A drive or image opened to write: only commit and undo open one. */
typedef struct platform_device platform_device_t;
/* Opens path to read and write, and only if nothing else is using it. A drive is
   opened exclusively (Linux O_EXCL), which fails while any of its partitions is
   mounted or held by swap, RAID, LVM or an encrypted volume; an image file is locked.
   On Windows a drive's volumes (or the volume, for \\.\X:) are locked and dismounted
   until it is closed, and the drive Windows runs from is refused.
   NULL with a message; *busy is 1 when something is using it, 2 when Windows runs
   from it. */
platform_device_t *platform_device_open(const char *path, int *busy, char *error, size_t size);
uint64_t platform_device_size(const platform_device_t *d);
/* All of size bytes at offset. 0, or -1 with errno. */
int platform_device_read(platform_device_t *d, void *buf, size_t size, uint64_t offset);
int platform_device_write(platform_device_t *d, const void *buf, size_t size, uint64_t offset);
/* Makes what was written reach the drive, and drops what the system kept of it, so
   reads after this come from the drive itself. 0, or -1 with errno. */
int platform_device_sync(platform_device_t *d);
/* Why the last read, write or sync on d failed, in the system's own words where it has
   them (Windows), else strerror(e). Valid until the next call on d. */
const char *platform_device_error(platform_device_t *d, int e);
/* After a write: asks the system to read the drive's partition table again. 1 when
   it did, 0 when there's nothing to re-read (an image, or a partition rather than a
   whole drive), -1 with a message when it couldn't. When something holds a partition
   open, Linux can't read the whole table: with the new table's layout (NULL: none
   sent), the system's partitions are then brought into line one at a time, and 2
   with a message says some couldn't be, being in use. Those that keep their old
   place are listed in kept (at most max, *nkept of them): their number and their name
   as the system gives it (sdb1). */
struct layout_s;
typedef struct
{
  unsigned number;
  char name[64];
} platform_kept_t;
int platform_device_reread(platform_device_t *d, const struct layout_s *layout, platform_kept_t *kept,
    size_t max, size_t *nkept, char *error, size_t size);
void platform_device_close(platform_device_t *d);

#endif
