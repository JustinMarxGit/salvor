/*
 * salvor-engine — Create image (TestDisk's Image Creation), as a job.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_IMAGE_H
#define SALVOR_IMAGE_H

#include "cJSON.h"

/* create_image's params: path, table, partition (or none for the whole drive),
   destination (the image file), resume. 0, or -1 with a message. */
int image_create_check(const cJSON *params, const char **error);
/* `salvor-engine job create-image`: the params as one line on the control pipe. */
int image_create_worker(void);

#endif
