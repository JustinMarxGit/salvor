/*
 * salvor-engine — Rebuild fragmented files: formats made of units that follow one another,
 * each with its length and its own check (PNG chunks, Ogg pages, FLAC frames, MP3 frames,
 * transport stream packets).
 * What the shared part (rebuild_chain.c) and each format's part share.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_REBUILD_CHAIN_H
#define SALVOR_REBUILD_CHAIN_H

#include <stdint.h>
#include <stddef.h>
#include "rebuild_int.h"

#define CHAIN_HOLE UINT64_MAX

enum { F_PNG = 0, F_OGG = 1, F_FLAC = 2, F_MP3 = 3, F_TS = 4, F_M2TS = 5, F_COUNT = 6 };

/* ---- the formats' states while a file is followed (plain data: copied to try a join) ---- */

typedef struct
{
  uint32_t width;
  uint32_t height;
  uint8_t depth;
  uint8_t colour;
  uint8_t interlace;
  uint8_t seen_ihdr;
  uint8_t seen_idat;
  uint8_t after_idat;       /* a chunk other than IDAT came after the IDATs */
  uint8_t ended;            /* IEND */
  uint32_t idat_len;        /* the first IDAT's length: the usual one */
  uint64_t idat_bytes;
  int64_t time;
} png_state_t;

#define OGG_STREAMS 8
typedef struct
{
  unsigned int count;
  unsigned int heads_done;  /* a page that isn't a stream's first has come */
  uint32_t serial[OGG_STREAMS];
  uint32_t seq[OGG_STREAMS];   /* the next page's number */
  uint8_t eos[OGG_STREAMS];
  /* past a gap in another stream: this one's pages may have gone too, so its next page
     can be numbered later, and its number can't be looked for */
  uint8_t loose[OGG_STREAMS];
  uint8_t codec[OGG_STREAMS];  /* OGG_VORBIS... */
  uint32_t rate[OGG_STREAMS];  /* granules a second */
  unsigned int main;        /* the stream whose time is shown */
  int64_t first;            /* its first and last granule positions */
  int64_t last;
} ogg_state_t;

typedef struct
{
  uint8_t in_meta;          /* still in the metadata blocks */
  uint8_t variable;         /* frames numbered by their first sample */
  uint8_t channels;
  uint8_t bps;
  uint32_t min_block;
  uint32_t max_block;
  uint32_t min_frame;
  uint32_t max_frame;
  uint32_t rate;
  uint64_t total;           /* samples in the file, 0: not known */
  uint32_t params;          /* what every frame header of this file has the same */
  uint64_t number;          /* the next frame's number (or its first sample) */
  uint64_t samples;         /* samples in the frames taken */
  uint64_t start;           /* the first sample of the frames taken after the last gap */
} flac_state_t;

typedef struct
{
  uint32_t params;          /* version, layer, rate, channels: the same in every frame */
  uint32_t rate;
  uint32_t samples;         /* a frame's samples */
  uint32_t bitrate;         /* while every frame so far has the same */
  uint8_t cbr;
  uint8_t tagged;           /* an ID3v2 tag before the frames */
  uint8_t ended;            /* an ID3v1 tag ("TAG") or the frame count reached */
  uint8_t lame;             /* the Xing frame has a LAME tag, with music_crc */
  uint16_t music_crc;
  uint64_t frames;          /* frames taken (the Xing frame not counted) */
  uint64_t frames_total;    /* from the Xing frame, 0: not known */
  uint64_t first_frame;     /* where the frames start in the file (after the Xing frame) */
  /* Layer III's bit reservoir: a frame's sound data starts main_data_begin bytes before
     its own, in the stream of the frames' data (their bytes after the side info) */
  uint8_t has_end;          /* data_end is known (a frame taken) */
  int64_t stream;           /* where the next frame's own data starts in that stream */
  int64_t data_end;         /* where the last frame's sound data ends in it */
} mp3_state_t;

#define TS_PIDS 16
typedef struct
{
  /* the streams (PIDs) followed: each one's last continuity counter (0xFF: none yet), its
     kind from the PMT, and the time of its last PES packet (90 kHz, -1: none yet) */
  uint16_t pid[TS_PIDS];
  uint8_t cc[TS_PIDS];
  uint8_t listed[TS_PIDS];  /* named by a PMT (1) or the PAT (2: a PMT's own) */
  uint8_t timed[TS_PIDS];   /* sound or pictures: its PES packets' times go up steadily */
  int64_t time[TS_PIDS];
  uint32_t step[TS_PIDS];   /* the longest step between two of those times */
  uint64_t blk[TS_PIDS];    /* where the block its last packet is in starts, in the file */
  uint32_t hurt[TS_PIDS];   /* damaged packets (any stream's) before its last packet */
  uint32_t damaged;         /* packets the receiver marked damaged, so far */
  uint8_t count;
  uint8_t mapped;           /* a PMT has been read: streams no table names aren't this file's */
  uint8_t kind;             /* TS_KIND_... from the PMT's registration */
  uint16_t pcr_pid;         /* 0x1FFF: not known yet */
  int64_t pcr;              /* the last clock reference (PCR), 27 MHz; -1: none yet */
  int64_t pcr_span;         /* the time from the first to the last, 27 MHz */
  uint64_t pcr_step;        /* the longest step between two of them */
  int64_t ats;              /* M2TS: the last packet's arrival time, 27 MHz; -1: none yet */
  uint32_t ats_step;        /* the longest step between two packets' arrival times */
  uint64_t packets;
  /* the first block boundary the file isn't yet shown to run on across (0: none): until a
     stream's counter and a time after it follow on, the packets since may only have chanced
     to check out */
  uint64_t open_from;
  uint32_t open_counted;    /* streams whose counter has followed on since */
  uint8_t open_tables;
  uint8_t open_time;
  /* since the last block boundary crossed: packets taken, and whether a counter followed on */
  uint32_t edge_packets;
  uint8_t edge_counted;
} ts_state_t;

typedef union
{
  png_state_t png;
  ogg_state_t ogg;
  flac_state_t flac;
  mp3_state_t mp3;
  ts_state_t ts;
} cstate_t;

/* ---- following a file ---------------------------------------------------------------- */

typedef struct
{
  uint64_t from;            /* in the file */
  uint64_t at;              /* on the disk */
  uint64_t sure_from;       /* claimed from here in the file... */
  uint64_t sure;            /* ...up to here (CHAIN_HOLE: to the next piece) */
} cseg_t;

struct cfmt;

typedef struct
{
  chain_ctx_t *cc;
  const struct cfmt *fmt;
  uint64_t s;               /* the file's header on the disk; its claims' owner */
  cseg_t *v;                /* the file: from v[i].from it is on the disk at v[i].at */
  size_t count;
  size_t room;
  cstate_t st;
  uint64_t budget;          /* bytes it may still check */
  int jumped;               /* units were lost before the next one: it may skip ahead */
  /* the last unit not checked all through (or where the next starts): a break can lie from
     known on, and the file is walked again from there */
  uint64_t from;
  uint64_t known;
  cstate_t st_from;
} cwalk_t;

/* What a format says of the unit at a place in the file. */
enum { U_OK = 0, U_BAD = 1, U_SHORT = 2 };
/* What a unit's check proves: a checksum over all of it; its form only; nothing inside. */
enum { P_SUM = 2, P_FORM = 1, P_NONE = 0, P_NOT = -1 };

enum { SKIP_NONE = 0, SKIP_KEYED = 1, SKIP_TO_END = 2 };

typedef struct
{
  int status;
  uint64_t len;             /* its bytes: when it checks out, or when its header (its own,
                               this file's) was read */
  unsigned int hdr;         /* bytes from its start that give its length: 0 when its header
                               isn't this file's */
  uint64_t sure;            /* bytes from its start its check covers (len: all of it) */
  int proof;                /* what its check proves of a break inside it */
  int link;                 /* what its check proves of its place: that it follows the unit
                               before it (P_FORM), that it can't (P_NOT), or nothing (P_NONE).
                               Only P_NOT turns a unit away where a piece starts: a unit that
                               doesn't check out there may run on into another break */
  int last;                 /* the file ends with it */
  /* a unit of the kind, but not the file's next: the file broke before it, at a block
     boundary from this offset in the file on (units after a break can check out by
     chance), so a file cut short here ends there; 0 when it doesn't show that */
  uint64_t broke;
} cunit_t;

/* A place on the disk where a unit of the file can be, and how far after x (the unit that
   didn't check out) it lies in the file: from lo to hi bytes (0 and 0: the unit at x
   itself); after_cut: right after the unit at x, lo and hi its length. */
typedef struct
{
  uint64_t at;
  uint64_t lo;
  uint64_t hi;
  int after_cut;
} ccand_t;

typedef struct cfmt
{
  const char *name;
  unsigned int flag;        /* REBUILD_PNG... */
  int keyed;                /* units looked up by key (1) or by their place in a block (0) */
  /* after a lost piece, carries on from the next unit found: SKIP_KEYED when a unit names
     its file (an Ogg page its stream's serial number); SKIP_TO_END when it doesn't, and
     past one gap only, kept only when the file then runs exactly to its end */
  int skips;
  uint64_t min_unit;        /* the shortest and longest unit a join is looked for across */
  uint64_t max_unit;
  /* the read of the space: units starting from p + from to p + limit, with the bytes up to
     p + n there to read them by (p is at offset on the disk) */
  void (*scan)(chain_ctx_t *cc, const unsigned char *p, size_t n, uint64_t offset, size_t from, size_t limit);
  /* the file whose header is at w->s: sets w->st, and *first to where its first unit is;
     0 when it isn't one this can follow */
  int (*begin)(cwalk_t *w, uint64_t *first);
  int (*unit)(cwalk_t *w, uint64_t x, cunit_t *u);
  void (*take)(cwalk_t *w, uint64_t x, const cunit_t *u);
  /* where the units from x on can be, the one at x cut short (len: its length, read from
     its own piece, or 0); skipping: after a lost piece, any later one */
  size_t (*next)(cwalk_t *w, uint64_t x, uint64_t len, ccand_t *v, size_t max, int skipping);
  int (*complete)(const cwalk_t *w);
  /* listing: the file's name extension, a few bytes to end a file cut short with (at
     most 64), and what else is known of it (times, how much of the picture) */
  const char *(*ext)(const cwalk_t *w);
  size_t (*tail)(const cwalk_t *w, unsigned char *out);
  void (*describe)(cwalk_t *w, uint64_t end, int complete, rebuild_file_t *f);
  /* a join is taken only where the unit it lands on shows at least this much of its place
     (cunit_t.link): P_FORM for a format whose units can't be told from another file's of
     the same kind without what follows them */
  int need_link;
  /* the file has no end of its own: it ends where its units stop, and one that does with
     nothing to join is taken as whole */
  int open_end;
  /* the read of the space is over: what the scan still holds goes into the catalogue */
  void (*scan_end)(chain_ctx_t *cc);
} cfmt_t;

extern const cfmt_t chain_png;
extern const cfmt_t chain_ogg;
extern const cfmt_t chain_flac;
extern const cfmt_t chain_mp3;
extern const cfmt_t chain_ts;
extern const cfmt_t chain_m2ts;

/* ---- what the formats use ------------------------------------------------------------ */

/* found while the space is read */
void chain_add_head(chain_ctx_t *cc, uint64_t at, unsigned int fmt);
void chain_add_unit(chain_ctx_t *cc, uint64_t at, unsigned int fmt, uint32_t key, uint32_t len);
unsigned int chain_block(const chain_ctx_t *cc);
/* a place's offset in its block */
uint32_t chain_res(const chain_ctx_t *cc, uint64_t at);
/* the format's scan state (MP3's frame chains), kept between chunks: CHAIN_SCAN_STATE bytes,
   zeroed at the start */
#define CHAIN_SCAN_STATE 2048u
void *chain_scan_state(chain_ctx_t *cc, unsigned int fmt);

/* units catalogued with this key (keyed formats) or at this place in a block: their range
   in the format's index, then each one */
void chain_lookup(const chain_ctx_t *cc, unsigned int fmt, uint32_t which, size_t *lo, size_t *hi);
/* keyed formats: the units with keys from from to to */
void chain_lookup_range(const chain_ctx_t *cc, unsigned int fmt, uint32_t from, uint32_t to, size_t *lo, size_t *hi);
uint64_t chain_unit_at(const chain_ctx_t *cc, unsigned int fmt, size_t k, uint32_t *key, uint32_t *len);
int chain_claimed(const chain_ctx_t *cc, uint64_t at, uint64_t owner);
/* n bytes on the disk at d that a file owned by owner may use: 0 when they aren't */
int chain_read(chain_ctx_t *cc, uint64_t d, void *out, size_t n, uint64_t owner);

/* n bytes of the file at y, read through what it has been put together from: 0 when they
   aren't all there (a gap, another file's, past the space) */
int walk_read(cwalk_t *w, uint64_t y, void *out, size_t n);
/* the bytes of the file from y, n of them, to feed: 0 when they aren't all there */
int walk_feed(cwalk_t *w, uint64_t y, uint64_t n, void (*feed)(void *ctx, const unsigned char *p, size_t n), void *ctx);
/* up to n bytes of the file from y into a buffer of the walk's own; the count there */
size_t walk_get(cwalk_t *w, uint64_t y, size_t n, const unsigned char **p);
/* the place on the disk of file offset y, or CHAIN_HOLE */
uint64_t walk_disk(const cwalk_t *w, uint64_t y);
/* file offset y's place in its block, in the piece y is in (as if that piece went on) */
uint32_t walk_res(const cwalk_t *w, uint64_t y);
/* where in the file the piece y is in starts */
uint64_t walk_piece_from(const cwalk_t *w, uint64_t y);

/* checksums */
uint32_t chain_ogg_crc(uint32_t crc, const unsigned char *p, size_t n);
uint16_t chain_crc16(uint16_t crc, const unsigned char *p, size_t n);       /* FLAC: 0x8005, MSB first */
uint16_t chain_crc16_arc(uint16_t crc, const unsigned char *p, size_t n);   /* LAME: 0x8005, LSB first */
uint8_t chain_crc8(const unsigned char *p, size_t n);                       /* FLAC: 0x07 */

static inline uint32_t chain_be32(const unsigned char *p)
{
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static inline uint32_t chain_le32(const unsigned char *p)
{
  return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}

#endif
