/*
 * salvor-engine — what kind of image file a path is, before TestDisk opens it.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <stdio.h>
#include <string.h>
#include "platform.h"
#include "imageformat.h"

int image_is_ewf(const char *path)
{
  static const unsigned char evf[8] = {'E', 'V', 'F', 0x09, 0x0d, 0x0a, 0xff, 0x00};
  unsigned char head[13];   /* signature, fields_start, fields_segment (le16), fields_end */
  FILE *f = path != NULL ? platform_open_to_read(path) : NULL;
  size_t got;
  if(f == NULL)
    return 0;
  got = fread(head, 1, sizeof(head), f);
  fclose(f);
  return got == sizeof(head) && memcmp(head, evf, sizeof(evf)) == 0 && (head[9] | (head[10] << 8)) == 1;
}
