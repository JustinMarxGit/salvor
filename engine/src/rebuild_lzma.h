/*
 * salvor-engine — LZMA and LZMA2 unpacking, for following 7z archives in pieces.
 *
 * Written from the LZMA specification. Its whole state is one struct, so it can be kept
 * at any symbol and unpacking tried again from there with another piece after it.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_REBUILD_LZMA_H
#define SALVOR_REBUILD_LZMA_H

#include <stddef.h>
#include <stdint.h>

/* Probabilities: fixed ones, then the literal coder's, 0x300 for each literal state
   (lc + lp at most 4, as LZMA2 has it; 7-Zip's LZMA uses 3). */
#define LZ_FIXED 1847u
#define LZ_PROBS (LZ_FIXED + (0x300u << 4))
/* The most input one symbol can read. */
#define LZ_SYMBOL_MAX 20u
/* Input read at a time. */
#define LZ_INBUF (64u << 10)
#define LZ_INFIRST (4u << 10)

typedef struct
{
  uint64_t out;             /* bytes unpacked so far */
  uint64_t in;              /* where in the packed stream the next byte is read */
  uint64_t since_reset;     /* bytes unpacked since the dictionary was emptied */
  uint64_t stored;          /* packed bytes read that were stored as they are (unchecked) */
  uint64_t left;            /* LZMA: bytes still to unpack (UINT64_MAX not known);
                               LZMA2: of the chunk being read */
  uint64_t chunk_end;       /* LZMA2: where the chunk's packed data ends */
  size_t rp;                /* where the next byte goes in the ring */
  uint32_t range;
  uint32_t code;
  uint32_t rep[4];
  uint32_t dict;            /* dictionary size */
  uint8_t state;
  uint8_t lc;
  uint8_t lp;
  uint8_t pb;
  uint8_t lzma2;
  uint8_t phase;            /* LZ_ */
  uint8_t need_dict;        /* LZMA2: the first chunk must empty the dictionary */
  uint8_t need_props;       /* LZMA2: an LZMA chunk must set lc, lp, pb first */
  uint16_t probs[LZ_PROBS];
} lz_state_t;

/* What was unpacked, the latest bytes: at least the dictionary, plus what a try can
   unpack past a kept state (which must find its dictionary still there). */
typedef struct
{
  unsigned char *buf;
  size_t size;
} lz_ring_t;

/* The packed stream: n bytes at stream position at into buf; the count read (fewer
   past what can be read), or -1. */
typedef int (*lz_read_t)(void *ctx, uint64_t at, unsigned char *buf, size_t n);

typedef struct
{
  lz_read_t read;
  void *ctx;
  uint64_t end;             /* where the packed stream ends */
  uint64_t buf_at;          /* what is read of it */
  size_t buf_len;
  size_t next;              /* how much the next read asks for */
  unsigned char buf[LZ_INBUF];
} lz_in_t;

/* Where unpacking is (phase). */
#define LZ_START 0          /* LZMA: the range coder's first bytes next */
#define LZ_HEADER 1         /* LZMA2: a chunk's header next */
#define LZ_PACKED 2         /* in LZMA data */
#define LZ_STORED 3         /* LZMA2: in an uncompressed chunk */
#define LZ_DONE 4           /* the stream has ended */

/* What lz_run stopped at. */
#define LZ_MORE 0           /* where it was asked to */
#define LZ_CHUNK 1          /* LZMA2: an LZMA chunk ended exactly where its header said */
#define LZ_END 2            /* the stream ended right */
#define LZ_BAD 3            /* the data isn't what LZMA makes */
#define LZ_READ 4           /* the packed stream couldn't be read */

/* LZMA: props as 7z keeps them (lc, lp and pb in one byte, then the dictionary size),
   with the size it unpacks to (UINT64_MAX when not known). 0, or -1 when they can't be. */
int lz_init_lzma(lz_state_t *s, const unsigned char props[5], uint64_t size);
/* LZMA2: its one byte of props (the dictionary size). */
int lz_init_lzma2(lz_state_t *s, unsigned int prop);
/* The dictionary size props give. */
uint32_t lz_dict_of(const lz_state_t *s);

/* Unpacks from s, into ring and reading from in, until the next symbol would start at
   or past stop_in, or the output reaches stop_out (both at a symbol), or an LZMA2
   chunk ends, or the stream ends or goes wrong. in's buffer is filled as needed. */
int lz_run(lz_state_t *s, lz_ring_t *ring, lz_in_t *in, uint64_t stop_in, uint64_t stop_out);

/* A state kept: copies what s uses. */
void lz_copy(lz_state_t *to, const lz_state_t *from);

/* The byte unpacked at out position at (which must still be in the ring). */
static inline unsigned char lz_byte(const lz_state_t *s, const lz_ring_t *r, const uint64_t at)
{
  const uint64_t back = s->out - at;
  return r->buf[s->rp >= back ? s->rp - back : s->rp + r->size - back];
}

/* The input read is no longer what the stream holds (its pieces changed). The next
   read is small (a try that goes wrong reads little), and each after it twice as big. */
static inline void lz_forget(lz_in_t *in)
{
  in->buf_len = 0;
  in->next = LZ_INFIRST;
}

#endif
