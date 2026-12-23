/*
 * salvor-engine — a list of changes to a drive: for each place, the bytes there now
 * and the bytes to put there. Staged writes come back to the app as one, the app sends
 * them back with commit, and a backup file holds one (docs/protocol.md, "Changes").
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_CHANGES_H
#define SALVOR_CHANGES_H

#include <stddef.h>
#include <stdint.h>
#include "cJSON.h"

/* At most this many bytes in one list (each change's new bytes, added up): a list is
   sent as one line, its old and new bytes in base64, and a line is at most 16 MiB. */
#define CHANGES_MAX_BYTES (5u * 1024u * 1024u)

typedef struct
{
  uint64_t offset;
  size_t size;
  unsigned char *old;  /* what the drive held before */
  unsigned char *now;  /* what is to be written there */
} change_t;

typedef struct
{
  change_t *items;     /* by offset; none overlap */
  size_t n;
  size_t cap;
} changes_t;

void changes_free(changes_t *c);

/* Reads [{offset, old, new}] (old and new in base64, the same length), sorted by
   offset. 0, or -1 with a message: not a list, a change with no bytes, two that
   overlap, or more than CHANGES_MAX_BYTES in all. */
int changes_from_json(const cJSON *list, changes_t *out, char *error, size_t size);

/* [{offset, old, new}], by offset. Swapped, old and new change places (to undo). */
cJSON *changes_to_json(const changes_t *c, int swapped);

/* Bytes in all: what commit writes. */
uint64_t changes_bytes(const changes_t *c);

/* Base64 (RFC 4648, with padding). The encoder's result is malloc'd and ends in '\0';
   the decoder's is malloc'd, its size in *size, or NULL when the text isn't base64. */
char *base64_encode(const unsigned char *data, size_t size);
unsigned char *base64_decode(const char *text, size_t *size);

#endif
