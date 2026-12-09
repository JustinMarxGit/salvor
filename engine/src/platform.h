/*
 * salvor-engine — facts about drives that the TestDisk core doesn't collect.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_PLATFORM_H
#define SALVOR_PLATFORM_H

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

#endif
