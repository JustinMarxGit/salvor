/*
 * salvor-engine — what kind of image file a path is, before TestDisk opens it.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_IMAGEFORMAT_H
#define SALVOR_IMAGEFORMAT_H

/* 1 when path is the first file of an EnCase image (.E01), by TestDisk's own test
   (hdaccess.c): the EVF signature and segment number 1. TestDisk reads such a file
   through libewf; Salvor treats it as read-only and never writes to it. */
int image_is_ewf(const char *path);

#endif
