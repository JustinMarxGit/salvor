/*
 * salvor-engine — EBML, the byte format Matroska (MKV, WebM) is written in: element IDs
 * and sizes, read and written. Used by the rebuild of videos in pieces (rebuild.c) and
 * by Fix a video file (fixvideo.c).
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_EBML_H
#define SALVOR_EBML_H

#include <stddef.h>
#include <stdint.h>

/* A size: its value, its length, and whether it is "unknown" (all ones). */
static inline int ebml_size(const unsigned char *p, const size_t avail, uint64_t *value, unsigned int *len,
    int *unknown)
{
  unsigned int n = 1;
  unsigned int mask = 0x80;
  unsigned int i;
  uint64_t v;
  int ones;
  if(avail == 0 || p[0] == 0)
    return -1;
  while((p[0] & mask) == 0)
  {
    mask >>= 1;
    n++;
  }
  if(n > avail)
    return -1;
  v = p[0] & (mask - 1);
  ones = (v == (uint64_t)(mask - 1));
  for(i = 1; i < n; i++)
  {
    v = (v << 8) | p[i];
    if(p[i] != 0xFF)
      ones = 0;
  }
  *value = v;
  *len = n;
  if(unknown != NULL)
    *unknown = ones;
  return 0;
}

/* An element ID, marker bits kept, as the specification writes them (0x1A45DFA3). */
static inline int ebml_id(const unsigned char *p, const size_t avail, uint32_t *id, unsigned int *len)
{
  unsigned int n;
  unsigned int i;
  if(avail == 0)
    return -1;
  if(p[0] & 0x80)
    n = 1;
  else if(p[0] & 0x40)
    n = 2;
  else if(p[0] & 0x20)
    n = 3;
  else if(p[0] & 0x10)
    n = 4;
  else
    return -1;
  if(n > avail)
    return -1;
  *id = 0;
  for(i = 0; i < n; i++)
    *id = (*id << 8) | p[i];
  *len = n;
  return 0;
}

static inline uint64_t be_uint(const unsigned char *p, const unsigned int n)
{
  uint64_t v = 0;
  unsigned int i;
  for(i = 0; i < n; i++)
    v = (v << 8) | p[i];
  return v;
}

static inline void put_be(unsigned char *p, uint64_t v, const unsigned int n)
{
  unsigned int i;
  for(i = n; i-- > 0; )
  {
    p[i] = (unsigned char)(v & 0xFF);
    v >>= 8;
  }
}

#define ID_EBML 0x1A45DFA3u
#define ID_DOCTYPE 0x4282u
#define ID_SEGMENT 0x18538067u
#define ID_SEEKHEAD 0x114D9B74u
#define ID_SEEK 0x4DBBu
#define ID_SEEKID 0x53ABu
#define ID_SEEKPOSITION 0x53ACu
#define ID_INFO 0x1549A966u
#define ID_TIMESCALE 0x2AD7B1u
#define ID_DURATION 0x4489u
#define ID_DATE 0x4461u
#define ID_TRACKS 0x1654AE6Bu
#define ID_CUES 0x1C53BB6Bu
#define ID_TAGS 0x1254C367u
#define ID_CHAPTERS 0x1043A770u
#define ID_ATTACHMENTS 0x1941A469u
#define ID_CLUSTER 0x1F43B675u
#define ID_TIMESTAMP 0xE7u
#define ID_CRC 0xBFu
#define ID_SIMPLEBLOCK 0xA3u
#define ID_BLOCKGROUP 0xA0u
#define ID_VOID 0xECu

#endif
