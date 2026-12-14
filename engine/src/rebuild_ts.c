/*
 * salvor-engine — Rebuild fragmented files: MPEG transport streams (rebuild_chain.c follows
 * them).
 *
 * TV recorders, camcorders (AVCHD, HDV), Blu-ray and many screen recorders write MPEG-TS:
 * 188-byte packets that each start with the sync byte 0x47, or in M2TS (.m2ts, .mts) 192-byte
 * ones whose first four bytes give the time the packet arrived (27 MHz). A packet names the
 * stream it belongs to (its PID) and counts that stream's packets, 0 to 15 (its continuity
 * counter); some carry the clock (PCR), and a frame's first packet the time it is decoded
 * (DTS) or shown (PTS). Only the tables (PAT, PMT) carry a checksum.
 *
 * A packet is shorter than a block, so a break shows at the first packet after it, and the
 * piece that carries the file on is one whose first packet lies exactly that far into its
 * first block. The read of the space follows runs of packets and catalogues the first packet
 * of each block where a run starts, or where the streams' counters show another file's
 * packets begin: its stream and counter, and its arrival time (M2TS) or the clock of the
 * first packet from it on that has one (TS). Two recordings from the same camera or app look alike to every check
 * but the counters and the times, so a join is taken only when the new piece's packets go
 * on counting several of the file's streams from where it left off, its times follow on
 * within the file's usual steps, and no other piece does as well.
 *
 * A transport stream has no end of its own: a file whose packets run on until they stop
 * inside a block, with nothing to carry them on, is taken as whole; one that stops at a
 * block boundary can have been cut short there (rebuild_chain.c).
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define _FILE_OFFSET_BITS 64
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rebuild_chain.h"

#ifdef CHAIN_DEBUG
#define DBG(...) fprintf(stderr, __VA_ARGS__)
#else
#define DBG(...) do { } while(0)
#endif

#define NULL_PID 0x1FFFu
#define ATS_MASK 0x3FFFFFFFu
#define PCR_WRAP ((int64_t)300 << 33)      /* 27 MHz */
#define PTS_MASK (((int64_t)1 << 33) - 1)  /* 90 kHz */
#define NO_TIME 0xFFFFFFFFu                /* a catalogued packet with no clock after it */
#define NO_KEY 0xFFFFFFu                   /* (its key's time) */
#define HEAD_PACKETS 64u                   /* packets looked at for a file's start */
#define LOOK_BYTES (1u << 20)              /* a new piece is looked into this far */
#define EVIDENCE 16u                       /* bits of evidence a join needs (see ts_landing) */
#define PENDING 64u                      /* catalogued packets waiting for a clock */
#define RECENT 8u                        /* blocks looked back on as a run is followed */
#define SCAN_PIDS 16u
#define CANDS 512u

enum { TS_KIND_TS = 0, TS_KIND_M2TS = 1, TS_KIND_TOD = 2, TS_KIND_M2T = 3 };

/* ---- packets --------------------------------------------------------------------------- */

typedef struct
{
  unsigned int pid;
  unsigned int cc;
  unsigned int afc;         /* adaptation field control: 1 payload, 2 adaptation field, 3 both */
  unsigned int pusi;        /* a PES packet or a table section starts in it */
  unsigned int disc;        /* the discontinuity indicator: its counter and clock may jump */
  unsigned int payload;     /* where its payload starts, in its 188 bytes */
  unsigned int sid;         /* the stream id of the PES packet starting in it, or 0 */
  int64_t pcr;              /* 27 MHz, -1: none */
  int64_t time;             /* its PES packet's DTS, or PTS, 90 kHz; -1: none */
  int64_t ats;              /* M2TS: its arrival time; -1: none */
  unsigned int damaged;     /* the receiver marked it (taken as a null packet) */
} tspkt_t;

/* A PTS or DTS: 33 bits over 5 bytes, after a 4-bit prefix, each part closed by a 1 bit. */
static int64_t pes_time(const unsigned char *q, const unsigned int prefix)
{
  if((q[0] >> 4) != prefix || !(q[0] & 1) || !(q[2] & 1) || !(q[4] & 1))
    return -1;
  return (int64_t)((uint64_t)((q[0] >> 1) & 7) << 30 | (uint64_t)q[1] << 22 | (uint64_t)(q[2] >> 1) << 15
      | (uint64_t)q[3] << 7 | (uint64_t)(q[4] >> 1));
}

static int pes_stream(const unsigned int sid)
{
  return sid == 0xBD || (sid >= 0xC0 && sid <= 0xEF) || sid == 0xFD;
}

/* The packet at p (size bytes): 0 when it isn't one. One the receiver marked as damaged
   (its transport error indicator set) is taken as a packet whose header can't be read:
   as a null packet, with nothing in it checked. */
static int ts_parse(const unsigned char *p, const unsigned int size, tspkt_t *k)
{
  const unsigned char *t = p + (size - 188);
  if(t[0] != 0x47)
    return 0;
  k->ats = size == 192 ? (int64_t)(chain_be32(p) & ATS_MASK) : -1;
  if(t[1] & 0x80)
  {
    memset(k, 0, sizeof(*k));
    k->damaged = 1;
    k->pid = NULL_PID;
    k->afc = 1;
    k->payload = 4;
    k->pcr = -1;
    k->time = -1;
    k->ats = size == 192 ? (int64_t)(chain_be32(p) & ATS_MASK) : -1;
    return 1;
  }
  k->damaged = 0;
  k->pid = (unsigned int)(t[1] & 0x1F) << 8 | t[2];
  k->pusi = (t[1] >> 6) & 1u;
  k->afc = (t[3] >> 4) & 3u;
  k->cc = t[3] & 15u;
  k->disc = 0;
  k->payload = 4;
  k->sid = 0;
  k->pcr = -1;
  k->time = -1;
  if(k->afc == 0)
    return 0;
  if(k->afc & 2)
  {
    const unsigned int len = t[4];
    if(k->afc == 2 ? len != 183 : len > 182)
      return 0;
    k->payload = 5 + len;
    if(len > 0)
    {
      k->disc = t[5] >> 7;
      if((t[5] & 0x10) && len >= 7)
        k->pcr = (int64_t)((uint64_t)t[6] << 25 | (uint64_t)t[7] << 17 | (uint64_t)t[8] << 9 | (uint64_t)t[9] << 1
            | (uint64_t)(t[10] >> 7)) * 300 + ((t[10] & 1) << 8 | t[11]);
    }
  }
  if(k->pusi && (k->afc & 1) && k->payload + 19 <= 188 && t[k->payload] == 0 && t[k->payload + 1] == 0
      && t[k->payload + 2] == 1 && pes_stream(t[k->payload + 3]))
  {
    const unsigned char *q = t + k->payload;
    const unsigned int flags = q[7] >> 6;
    k->sid = q[3];
    if((q[6] & 0xC0) == 0x80)
    {
      if(flags == 2 && q[8] >= 5)
        k->time = pes_time(q + 9, 2);
      else if(flags == 3 && q[8] >= 10 && pes_time(q + 9, 3) >= 0)
        k->time = pes_time(q + 14, 1);
    }
  }
  return 1;
}

/* The table section starting in the packet, whole in it and its CRC-32 right: its length
   and *s, else 0. t: the packet's 188 bytes. */
static unsigned int ts_section(const unsigned char *t, const tspkt_t *k, const unsigned char **s)
{
  unsigned int at = k->payload;
  unsigned int len;
  if(!k->pusi || !(k->afc & 1) || at >= 188)
    return 0;
  at += 1 + t[at];
  if(at + 3 > 188)
    return 0;
  len = 3 + ((unsigned int)(t[at + 1] & 0x0F) << 8 | t[at + 2]);
  if(len < 12 || at + len > 188 || !(t[at + 1] & 0x80) || chain_ogg_crc(0xFFFFFFFFu, t + at, len) != 0)
    return 0;
  *s = t + at;
  return len;
}

/* ---- the file's streams ------------------------------------------------------------------ */

static void ts_init(ts_state_t *st)
{
  unsigned int i;
  memset(st, 0, sizeof(*st));
  for(i = 0; i < TS_PIDS; i++)
  {
    st->cc[i] = 0xFF;
    st->time[i] = -1;
  }
  st->pcr_pid = NULL_PID;
  st->pcr = -1;
  st->ats = -1;
}

static int ts_find(const ts_state_t *st, const unsigned int pid)
{
  unsigned int i;
  for(i = 0; i < st->count; i++)
    if(st->pid[i] == pid)
      return (int)i;
  return -1;
}

static int ts_add(ts_state_t *st, const unsigned int pid)
{
  const int i = ts_find(st, pid);
  if(i >= 0 || st->count == TS_PIDS)
    return i;
  st->pid[st->count] = (uint16_t)pid;
  return st->count++;
}

/* Pictures or sound: their PES packets' times go up by a steady step. */
static int av_type(const unsigned int type)
{
  switch(type)
  {
    case 0x01: case 0x02: case 0x10: case 0x1B: case 0x24: case 0x42: case 0xD1: case 0xEA:
    case 0x03: case 0x04: case 0x0F: case 0x11: case 0x80: case 0x81: case 0x82: case 0x83:
    case 0x84: case 0x85: case 0x86: case 0x87: case 0xA1: case 0xA2:
      return 1;
    default:
      return 0;
  }
}

/* type: the stream's type in a PMT; -1 for a PMT's own stream (named by the PAT); -2 for
   the clock's */
static void ts_list(ts_state_t *st, const unsigned int pid, const int type)
{
  const int i = ts_add(st, pid);
  if(i < 0)
    return;
  if(type >= 0)
  {
    st->listed[i] = 1;
    st->timed[i] = av_type((unsigned int)type) ? 1 : 2;
  }
  else if(st->listed[i] == 0)
    st->listed[i] = type == -1 ? 2 : 1;
}

/* A stream of tables: the PAT, SDT and the like, or a PMT (written together, their
   counters go up together). */
static int ts_table(const ts_state_t *st, const int i)
{
  return st->pid[i] <= 0x1F || st->listed[i] == 2;
}

/* The PAT and PMTs: which streams are the file's. */
static void ts_tables(ts_state_t *st, const unsigned char *t, const tspkt_t *k, const int i)
{
  const unsigned char *s;
  const unsigned int len = ts_section(t, k, &s);
  unsigned int at;
  if(len == 0)
    return;
  if(k->pid == 0 && s[0] == 0x00)
  {
    for(at = 8; at + 4 <= len - 4; at += 4)
      ts_list(st, (unsigned int)(s[at + 2] & 0x1F) << 8 | s[at + 3], -1);
  }
  else if(s[0] == 0x02 && i >= 0 && st->listed[i] && k->pid > 0x1F)
  {
    const unsigned int info = (unsigned int)(s[10] & 0x0F) << 8 | s[11];
    unsigned int d;
    st->pcr_pid = (uint16_t)((unsigned int)(s[8] & 0x1F) << 8 | s[9]);
    if(st->pcr_pid != NULL_PID)
      ts_list(st, st->pcr_pid, -2);
    /* the registration: HDMV (AVCHD, Blu-ray), SDVS (JVC), TSHV (HDV) */
    for(d = 12; d + 2 <= 12 + info && d + 2 <= len - 4; d += 2u + s[d + 1])
      if(s[d] == 0x05 && s[d + 1] >= 4 && d + 6 <= len - 4)
      {
        if(memcmp(s + d + 2, "HDMV", 4) == 0 || memcmp(s + d + 2, "HDPR", 4) == 0)
          st->kind = TS_KIND_M2TS;
        else if(memcmp(s + d + 2, "SDVS", 4) == 0)
          st->kind = TS_KIND_TOD;
        else if(memcmp(s + d + 2, "TSHV", 4) == 0)
          st->kind = TS_KIND_M2T;
      }
    for(at = 12 + info; at + 5 <= len - 4; at += 5u + ((unsigned int)(s[at + 3] & 0x0F) << 8 | s[at + 4]))
      ts_list(st, (unsigned int)(s[at + 1] & 0x1F) << 8 | s[at + 2], s[at]);
    st->mapped = 1;
  }
}

/* The arrival times are a clock (not the jumps of a muxer that doesn't keep one). */
static int ats_clock(const ts_state_t *st)
{
  return st->ats >= 0 && st->packets >= 32 && st->ats_step <= 2700000u;
}

static uint64_t ats_limit(const ts_state_t *st)
{
  return st->ats_step * 8u > 270000u ? st->ats_step * 8u : 270000u;        /* 10 ms */
}

static uint64_t pcr_limit(const ts_state_t *st)
{
  return st->pcr_step * 8 > 27000000u ? st->pcr_step * 8 : 27000000u;     /* 1 s */
}

static uint64_t time_limit(const ts_state_t *st, const int i)
{
  return (uint64_t)st->step[i] * 8 > 180000u ? (uint64_t)st->step[i] * 8 : 180000u;   /* 2 s */
}

/* What a packet's check showed: each check applied (1: and within the step the file keeps
   to, so a sign of where it belongs; -1: only within reason). */
typedef struct
{
  int cc;
  int time;
  int pcr;
  int ats;
} tsev_t;

/* The packet, in the block that starts at blk in the file, can come next in the file: 0
   when it can't. A stream's counter that jumps inside a block, or after a packet marked
   damaged (which can have been the stream's), is damage in the recording, not a break (a
   break is only ever at a block boundary): the counter goes on from there. */
static int ts_check(const ts_state_t *st, const tspkt_t *k, const uint64_t blk, tsev_t *ev)
{
  const int i = ts_find(st, k->pid);
  memset(ev, 0, sizeof(*ev));
  /* a stream no table names, when the tables have been read */
  if(i < 0 && st->mapped && st->count < TS_PIDS && k->pid > 0x1F && k->pid != NULL_PID)
    return 0;
  if(i >= 0 && st->cc[i] != 0xFF && k->pid != NULL_PID && !k->disc)
  {
    if(k->cc == ((k->afc & 1) ? (st->cc[i] + 1u) & 15u : st->cc[i]))
      ev->cc = 1;
    else if(st->blk[i] != blk && st->hurt[i] == st->damaged)
      return 0;
  }
  if(k->ats >= 0 && ats_clock(st))
  {
    const uint64_t step = (uint64_t)(k->ats - st->ats) & ATS_MASK;
    if(step > ats_limit(st))
      return 0;
    ev->ats = step <= (uint64_t)st->ats_step * 4 ? 1 : -1;
  }
  if(k->pcr >= 0 && k->pid == st->pcr_pid && st->pcr >= 0 && !k->disc)
  {
    const uint64_t step = (uint64_t)(((k->pcr - st->pcr) % PCR_WRAP + PCR_WRAP) % PCR_WRAP);
    if(step == 0 || step > pcr_limit(st))
      return 0;
    ev->pcr = st->pcr_step > 0 && step <= st->pcr_step * 2 ? 1 : -1;
  }
  if(k->time >= 0 && i >= 0 && st->timed[i] == 1 && st->time[i] >= 0)
  {
    const uint64_t step = (uint64_t)((k->time - st->time[i]) & PTS_MASK);
    if(step == 0 || step > time_limit(st, i))
      return 0;
    ev->time = st->step[i] > 0 && step <= (uint64_t)st->step[i] * 2 ? 1 : -1;
  }
  return 1;
}

/* Takes the packet (t: its 188 bytes; blk: where its block starts in the file). */
static void ts_apply(ts_state_t *st, const tspkt_t *k, const unsigned char *t, const uint64_t blk)
{
  int i = ts_find(st, k->pid);
  if(i < 0 && k->pid != NULL_PID)
    i = ts_add(st, k->pid);
  if(k->pusi)
    ts_tables(st, t, k, i);
  if(i >= 0)
  {
    st->cc[i] = (uint8_t)k->cc;
    st->blk[i] = blk;
    st->hurt[i] = st->damaged;
    if(k->time >= 0)
    {
      if(st->timed[i] == 0 && k->sid >= 0xC0 && k->sid <= 0xEF)
        st->timed[i] = 1;
      if(st->timed[i] == 1)
      {
        if(st->time[i] >= 0)
        {
          const uint64_t step = (uint64_t)((k->time - st->time[i]) & PTS_MASK);
          if(step > st->step[i] && step <= time_limit(st, i))
            st->step[i] = (uint32_t)step;
        }
        st->time[i] = k->time;
      }
    }
  }
  if(k->pcr >= 0)
  {
    if(st->pcr_pid == NULL_PID)
      st->pcr_pid = (uint16_t)k->pid;
    if(k->pid == st->pcr_pid)
    {
      if(st->pcr >= 0 && !k->disc)
      {
        const uint64_t step = (uint64_t)(((k->pcr - st->pcr) % PCR_WRAP + PCR_WRAP) % PCR_WRAP);
        if(step <= pcr_limit(st))
        {
          if(step > st->pcr_step)
            st->pcr_step = step;
          st->pcr_span += (int64_t)step;     /* (the time it has, so far) */
        }
      }
      st->pcr = k->pcr;
    }
  }
  if(k->ats >= 0)
  {
    if(st->ats >= 0)
    {
      const uint32_t step = (uint32_t)((uint64_t)(k->ats - st->ats) & ATS_MASK);
      if(step > st->ats_step)
        st->ats_step = step;
    }
    st->ats = k->ats;
  }
  if(k->damaged)
    st->damaged++;
  st->packets++;
}

/* A file's start: its first packet a PAT or SDT section, and every stream's first packet
   with a payload counted 0, as a muxer starting a file counts them (b: n bytes). */
static int ts_is_head(const unsigned char *b, const size_t n, const unsigned int size)
{
  uint16_t pids[TS_PIDS];
  unsigned int count = 0;
  const unsigned char *s;
  tspkt_t k;
  size_t j;
  if(n < 3 * (size_t)size || !ts_parse(b, size, &k) || !k.pusi || k.cc != 0 || (k.pid != 0 && k.pid != 0x11)
      || ts_section(b + size - 188, &k, &s) == 0 || s[0] != (k.pid == 0 ? 0x00 : 0x42))
    return 0;
  for(j = 0; j + size <= n && j < (size_t)HEAD_PACKETS * size; j += size)
  {
    unsigned int c;
    if(!ts_parse(b + j, size, &k))
      return 0;
    if(!(k.afc & 1) || k.pid == NULL_PID)
      continue;
    for(c = 0; c < count && pids[c] != k.pid; c++)
      ;
    if(c < count)
      continue;
    if(k.cc != 0)
      return 0;
    if(count < TS_PIDS)
      pids[count++] = (uint16_t)k.pid;
  }
  return count >= 3;
}

/* ---- the read of the space --------------------------------------------------------------- */

typedef struct
{
  uint64_t at;
  uint32_t info;
} tswait_t;

/* A block the run of packets followed went into: its first packet's place, stream and
   counter, and its time (M2TS: the packet's arrival; TS: the clock of the first packet from
   it on that has one). */
typedef struct
{
  uint64_t at;
  uint64_t blk;             /* where the block starts */
  uint32_t info;
  uint32_t key;
  uint8_t state;            /* 0: not shown to carry on the run; 1: shown; 2: catalogued */
} tsblk_t;

typedef struct
{
  uint64_t next;            /* the next packet's place on the run of packets followed */
  uint64_t seen_to;
  uint64_t retried;         /* the block last looked at again, where a run broke off in it */
  uint64_t pid_blk[SCAN_PIDS];   /* the run's streams: the block each one's last packet is in */
  uint32_t pid_hurt[SCAN_PIDS];  /* and the damaged packets before it */
  uint32_t damaged;              /* packets marked damaged on the run */
  uint16_t pid[SCAN_PIDS];
  uint8_t cc[SCAN_PIDS];
  uint32_t run;             /* runs found so far: each catalogued packet says which it is in */
  uint8_t pids;
  uint8_t following;        /* a run is followed (next says where it goes on) */
  uint8_t fresh;            /* the run was just found: its first block is where a piece starts */
  uint8_t recent;           /* blocks in rec */
  uint32_t count;           /* TS: catalogued packets waiting for a clock after them */
  tsblk_t rec[RECENT];
  tswait_t wait[PENDING];
} tsscan_t;

_Static_assert(sizeof(tsscan_t) <= CHAIN_SCAN_STATE, "the scan state is too big");

/* A catalogued packet's stream, counter, adaptation field and discontinuity, and the run of
   packets it is in (11 bits of the count; bit 31: no clock after it). */
#define RUN_MASK 0x7FFu
static uint32_t pack_info(const tspkt_t *k, const uint32_t run)
{
  return k->pid | k->cc << 13 | k->afc << 17 | k->disc << 19 | (run & RUN_MASK) << 20;
}

static uint32_t run_of(const uint32_t info)
{
  return (info >> 20) & RUN_MASK;
}

/* The catalogue's key for a packet: its place in its block (8 bits), then its time to 24
   bits (M2TS: the arrival time's top 24 of 30, 2.4 us steps; TS: the clock's at 45 kHz, top
   24 of 32, 5.7 ms steps), so the packets that can follow a file are looked up by both. */
static unsigned int time_shift(const unsigned int fmt)
{
  return fmt == F_M2TS ? 6u : 8u;
}

static void ts_catalogue(chain_ctx_t *cc, const unsigned int fmt, const uint64_t at, const uint32_t info, const uint32_t t)
{
  const uint32_t r = chain_res(cc, at) << 24;
  if(t == NO_TIME)
    chain_add_unit(cc, at, fmt, r | NO_KEY, info | 1u << 31);
  else
    chain_add_unit(cc, at, fmt, r | (t >> time_shift(fmt)), info);
}

/* A catalogued packet's time, in its key's steps, or NO_TIME. */
static uint32_t unit_time(const uint32_t key, const uint32_t info)
{
  return info >> 31 ? NO_TIME : key & NO_KEY;
}

static void ts_flush(chain_ctx_t *cc, tsscan_t *ms, const unsigned int fmt, const uint32_t t)
{
  uint32_t i;
  for(i = 0; i < ms->count; i++)
    ts_catalogue(cc, fmt, ms->wait[i].at, ms->wait[i].info, t);
  ms->count = 0;
}

/* A block where a piece can start: its first packet catalogued, with its time if that is
   known, else when the next clock comes (TS). */
static void ts_start(chain_ctx_t *cc, tsscan_t *ms, const unsigned int fmt, tsblk_t *b)
{
  if(b->state == 2)
    return;
  b->state = 2;
  if(fmt == F_M2TS || b->key != NO_TIME)
  {
    ts_catalogue(cc, fmt, b->at, b->info, b->key);
    return;
  }
  if(ms->count == PENDING)
    ts_flush(cc, ms, fmt, NO_TIME);
  ms->wait[ms->count].at = b->at;
  ms->wait[ms->count].info = b->info;
  ms->count++;
}

/* Keeps the last keep blocks looked back on. One let go that no counter showed to carry on
   the run before it is catalogued: a new file's streams can be ones the run had none of. */
static void ts_retire(chain_ctx_t *cc, tsscan_t *ms, const unsigned int fmt, const unsigned int keep)
{
  unsigned int i;
  unsigned int d;
  if(ms->recent <= keep)
    return;
  d = ms->recent - keep;
  for(i = 0; i < d; i++)
    if(ms->rec[i].state == 0)
      ts_start(cc, ms, fmt, &ms->rec[i]);
  memmove(ms->rec, ms->rec + d, keep * sizeof(tsblk_t));
  ms->recent = (uint8_t)keep;
}

/* The run followed ends. */
static void ts_end_run(chain_ctx_t *cc, tsscan_t *ms, const unsigned int fmt)
{
  ts_retire(cc, ms, fmt, 0);
  ts_flush(cc, ms, fmt, NO_TIME);
  ms->following = 0;
  ms->pids = 0;
}

/* A packet on the run (in the block at blk), its counter checked against its stream's last
   one. With a block boundary between them, one that doesn't follow on shows a piece starts at
   one of the boundaries, and one that does, that none does (a counter that jumps inside a
   block, or after a packet marked damaged, is damage in the recording). */
static void ts_count(chain_ctx_t *cc, tsscan_t *ms, const unsigned int fmt, const tspkt_t *k, const uint64_t blk)
{
  unsigned int i;
  unsigned int r;
  if(k->damaged)
    ms->damaged++;
  if(k->pid == NULL_PID)
    return;
  for(i = 0; i < ms->pids && ms->pid[i] != k->pid; i++)
    ;
  if(i < ms->pids && !k->disc && ms->pid_blk[i] != blk && ms->pid_hurt[i] == ms->damaged)
  {
    const int on = k->cc == ((k->afc & 1) ? (ms->cc[i] + 1u) & 15u : ms->cc[i]);
    if(!on)
      ms->run++;
    for(r = 0; r < ms->recent; r++)
      if(ms->rec[r].blk > ms->pid_blk[i] && ms->rec[r].blk <= blk)
      {
        if(on)
        {
          if(ms->rec[r].state == 0)
            ms->rec[r].state = 1;
        }
        else if(ms->rec[r].state != 2)
        {
          /* the break is at one of them: they and the blocks after them are a new run */
          ms->rec[r].info = (ms->rec[r].info & ~(RUN_MASK << 20)) | (ms->run & RUN_MASK) << 20;
          ts_start(cc, ms, fmt, &ms->rec[r]);
        }
      }
    if(!on)
    {
      /* another file's packets: its streams are counted afresh */
      ms->pids = 0;
      i = 0;
    }
  }
  if(i == ms->pids)
  {
    if(ms->pids == SCAN_PIDS)
      return;
    ms->pids++;
  }
  ms->pid[i] = (uint16_t)k->pid;
  ms->cc[i] = (uint8_t)k->cc;
  ms->pid_blk[i] = blk;
  ms->pid_hurt[i] = ms->damaged;
}

/* Where packets start in the block at a (all those starting in it check out): its first
   one's place, or -1. */
static int64_t ts_grid(const unsigned char *p, const size_t n, const uint64_t offset, const uint64_t a,
    const unsigned int block, const unsigned int size)
{
  const unsigned int h = size - 188;
  unsigned int r;
  for(r = 0; r < size; r++)
  {
    uint64_t q;
    unsigned int good = 0;
    tspkt_t k;
    if(a + r + size > offset + n)
      break;
    if(p[a + r + h - offset] != 0x47)
      continue;
    for(q = a + r; q < a + block && q + size <= offset + n; q += size)
    {
      if(!ts_parse(p + (q - offset), size, &k))
        break;
      good++;
    }
    if(good >= 2 && (q >= a + block || q + size > offset + n))
      return (int64_t)(a + r);
  }
  return -1;
}

/* Runs of packets are followed through the space, and the first packet of each block where
   a run starts, or where its counters show another file's packets begin, is catalogued: a
   piece that carries a file on starts at one of them. */
static void ts_scan(chain_ctx_t *cc, const unsigned char *p, const size_t n, const uint64_t offset, const size_t from,
    const size_t limit, const unsigned int fmt, const unsigned int size)
{
  tsscan_t *ms = (tsscan_t *)chain_scan_state(cc, fmt);
  const unsigned int block = chain_block(cc);
  const uint64_t end = offset + limit;
  uint64_t pos = offset + from;
  if(pos != ms->seen_to)
    ts_end_run(cc, ms, fmt);     /* a gap in the read */
  while(pos < end)
  {
    if(ms->following && ms->next >= pos)
    {
      const uint64_t q = ms->next;
      const unsigned char *b = p + (q - offset);
      const uint64_t blk = q - chain_res(cc, q);
      tspkt_t k;
      if(q >= end)
        break;
      if(q + size > offset + n || !ts_parse(b, size, &k))
      {
        /* the run breaks off: another piece can start where the block q is in does, so the
           block is looked at again (once) */
        ts_end_run(cc, ms, fmt);
        pos = blk >= offset && blk + 1 != ms->retried ? blk : q + 1;
        ms->retried = blk + 1;
        continue;
      }
      if(chain_res(cc, q) < size)
      {
        /* the first packet in its block */
        tsblk_t *e;
        if(chain_res(cc, q) == 0 && ts_is_head(b, (size_t)(offset + n - q), size))
          chain_add_head(cc, q, fmt);
        ts_retire(cc, ms, fmt, RECENT - 1);
        e = &ms->rec[ms->recent++];
        e->at = q;
        e->blk = blk;
        e->info = pack_info(&k, ms->run);
        e->key = size == 192 ? (uint32_t)k.ats : NO_TIME;
        e->state = 0;
        if(ms->fresh)
        {
          ms->fresh = 0;
          ts_start(cc, ms, fmt, e);
        }
      }
      ts_count(cc, ms, fmt, &k, blk);
      if(k.pcr >= 0 && size == 188)
      {
        const uint32_t key = (uint32_t)((uint64_t)k.pcr / 600);
        unsigned int r;
        for(r = 0; r < ms->recent; r++)
          if(ms->rec[r].key == NO_TIME)
            ms->rec[r].key = key;
        ts_flush(cc, ms, fmt, key);
      }
      ms->next = q + size;
      pos = q + size;
      continue;
    }
    {
      /* a run of packets starting in the next block */
      const uint64_t a = chain_res(cc, pos) == 0 ? pos : pos + (block - chain_res(cc, pos));
      int64_t q;
      if(ms->following)
        ts_end_run(cc, ms, fmt);
      if(a >= end)
        break;
      q = ts_grid(p, n, offset, a, block, size);
      if(q < 0)
      {
        pos = a + block;
        continue;
      }
      ms->next = (uint64_t)q;
      ms->following = 1;
      ms->fresh = 1;
      ms->run++;
      pos = (uint64_t)q;
    }
  }
  ms->seen_to = end;
}

static void ts_scan188(chain_ctx_t *cc, const unsigned char *p, const size_t n, const uint64_t offset, const size_t from,
    const size_t limit)
{
  ts_scan(cc, p, n, offset, from, limit, F_TS, 188);
}

static void ts_scan192(chain_ctx_t *cc, const unsigned char *p, const size_t n, const uint64_t offset, const size_t from,
    const size_t limit)
{
  ts_scan(cc, p, n, offset, from, limit, F_M2TS, 192);
}

static void ts_scan_end188(chain_ctx_t *cc)
{
  ts_end_run(cc, (tsscan_t *)chain_scan_state(cc, F_TS), F_TS);
}

static void ts_scan_end192(chain_ctx_t *cc)
{
  ts_end_run(cc, (tsscan_t *)chain_scan_state(cc, F_M2TS), F_M2TS);
}

/* ---- following a file -------------------------------------------------------------------- */

static unsigned int ts_size(const cwalk_t *w)
{
  return (unsigned int)w->fmt->min_unit;
}

static int ts_begin(cwalk_t *w, uint64_t *first)
{
  const unsigned int size = ts_size(w);
  unsigned char b[HEAD_PACKETS * 192];
  size_t n = 0;
  while(n < (size_t)HEAD_PACKETS * size && walk_read(w, n, b + n, size))
    n += size;
  if(!ts_is_head(b, n, size))
    return 0;
  ts_init(&w->st.ts);
  *first = 0;
  return 1;
}

/* At the first packet of a piece joined on (from: where the piece starts in the file): what
   its packets show of its place. Each sign counts: a stream's counter going on from where
   the file left it, 4 bits (1 in 16 by chance; the streams of tables count once, as their
   counters go up together); the first time on a stream, or the clock, within the file's
   usual step, 4; the first packet's arrival time within it (M2TS), 8. EVIDENCE of them, a
   time among them, and it is the file's (P_FORM): another recording from the same camera
   has the same streams, and only the times tell it apart. A packet in the piece's first
   block that can't come next shows it isn't (P_NOT); past that block, the piece may have
   ended. */
static int ts_landing(cwalk_t *w, const uint64_t y, const uint64_t from)
{
  const unsigned int size = ts_size(w);
  const uint64_t first_end = from + chain_block(w->cc);
  ts_state_t st = w->st.ts;
  uint32_t counted = 0;
  uint32_t timed = 0;
  int tables = 0;
  int pcr_seen = 0;
  int time_shown = 0;
  unsigned int bits = 0;
  uint64_t z;
  for(z = y; z < y + LOOK_BYTES; z += size)
  {
    unsigned char p[192];
    tspkt_t k;
    tsev_t ev;
    int i;
    if(!walk_read(w, z, p, size))
      break;
    if(!ts_parse(p, size, &k) || !ts_check(&st, &k, z - walk_res(w, z), &ev))
    {
      DBG("ts: landing at %llu: packet %llu %s (%u bits; pid %x cc %u afc %u pcr %lld time %lld)\n", (unsigned long long)y,
          (unsigned long long)((z - y) / size), z + size <= first_end ? "can't come next" : "ends it", bits,
          ts_parse(p, size, &k) ? k.pid : 0xFFFFu, k.cc, k.afc, (long long)k.pcr, (long long)k.time);
      return z + size <= first_end ? P_NOT : P_NONE;
    }
    i = ts_find(&st, k.pid);
#ifdef CHAIN_DEBUG
    if(getenv("TS_TRACE") != NULL && y == strtoull(getenv("TS_TRACE"), NULL, 10) && (ev.cc || ev.time || ev.pcr || ev.ats))
      DBG("ts:   packet %llu pid %x cc %d time %d pcr %d ats %d\n", (unsigned long long)((z - y) / size), k.pid, ev.cc, ev.time,
          ev.pcr, ev.ats);
#endif
    if(ev.cc && i >= 0 && !(counted & (1u << i)))
    {
      counted |= 1u << i;
      if(!ts_table(&st, i))
        bits += 4;
      else if(!tables)
      {
        tables = 1;
        bits += 4;
      }
    }
    if(ev.time != 0 && i >= 0 && !(timed & (1u << i)))
    {
      timed |= 1u << i;
      if(ev.time > 0 && !time_shown)
      {
        time_shown = 1;
        bits += 4;
      }
    }
    if(ev.pcr != 0 && !pcr_seen)
    {
      pcr_seen = 1;
      if(ev.pcr > 0 && !time_shown)
      {
        time_shown = 1;
        bits += 4;
      }
    }
    if(z == y && ev.ats > 0)
    {
      time_shown = 1;
      bits += 8;
    }
    if(bits >= EVIDENCE && time_shown)
    {
      DBG("ts: landing at %llu: follows on (%u bits in %llu packets)\n", (unsigned long long)y, bits,
          (unsigned long long)((z - y) / size + 1));
      return P_FORM;
    }
    ts_apply(&st, &k, p + (size - 188), z - walk_res(w, z));
  }
  DBG("ts: landing at %llu: %u bits%s in %llu packets\n", (unsigned long long)y, bits, time_shown ? "" : ", no time",
      (unsigned long long)((z - y) / size));
  return P_NONE;
}

static int ts_unit(cwalk_t *w, const uint64_t x, cunit_t *u)
{
  const unsigned int size = ts_size(w);
  unsigned char p[192];
  unsigned char q[192];
  tspkt_t k;
  tspkt_t after;
  tsev_t ev;
  memset(u, 0, sizeof(*u));
  u->proof = P_NONE;
  if(!walk_read(w, x, p, size))
  {
    /* it runs on past what can be read: its own header, if that is there */
    u->status = U_SHORT;
    if(walk_read(w, x, p, size - 184) && p[size - 188] == 0x47)
    {
      u->hdr = size - 184;
      u->len = size;
    }
    return U_SHORT;
  }
  if(!ts_parse(p, size, &k) || (k.damaged && !(walk_read(w, x + size, q, size) && ts_parse(q, size, &after))))
  {
    /* (a damaged packet, as nothing in it is checked, only with another after it) */
    const ts_state_t *st = &w->st.ts;
    u->status = U_BAD;
    u->link = P_NOT;
    /* a packet since a block boundary that showed nothing of the file, with none after it
       (a null packet, say, from an M2TS recording's stuffing), only chanced to be there */
    if(st->open_from > 0 && !st->edge_counted && st->edge_packets < 2)
      u->broke = st->open_from;
    return U_BAD;
  }
  if(!ts_check(&w->st.ts, &k, x - walk_res(w, x), &ev))
  {
    /* (where a piece starts, a packet catalogued there that can't come next) */
    u->status = U_BAD;
    u->link = P_NOT;
    u->broke = w->st.ts.open_from > 0 ? w->st.ts.open_from : x - walk_res(w, x);
    return U_BAD;
  }
  u->hdr = size - 184;
  u->len = size;
  u->sure = size - 184;
  u->status = U_OK;
  {
    const uint64_t from = walk_piece_from(w, x);
    if(from > 0 && x - from < size)
      u->link = ts_landing(w, x, from);
  }
  return U_OK;
}

static void ts_take(cwalk_t *w, const uint64_t x, const cunit_t *u)
{
  const unsigned int size = ts_size(w);
  ts_state_t *st = &w->st.ts;
  unsigned char p[192];
  tspkt_t k;
  tsev_t ev;
  (void)u;
  if(!walk_read(w, x, p, size) || !ts_parse(p, size, &k))
    return;
  ts_check(st, &k, x - walk_res(w, x), &ev);
  /* a block boundary crossed: open until a counter and a time after it follow on */
  if(x > 0 && walk_res(w, x) < size && st->open_from == 0)
  {
    st->open_from = x - walk_res(w, x);
    st->open_counted = 0;
    st->open_tables = 0;
    st->open_time = 0;
  }
  if(x > 0 && walk_res(w, x) < size)
  {
    st->edge_packets = 0;
    st->edge_counted = 0;
  }
  st->edge_packets++;
  if(ev.cc)
    st->edge_counted = 1;
  if(st->open_from > 0)
  {
    const int i = ts_find(st, k.pid);
    if(ev.cc && i >= 0)
    {
      if(ts_table(st, i))
        st->open_tables = 1;
      else
        st->open_counted |= 1u << i;
    }
    if(ev.time > 0 || ev.pcr > 0 || ev.ats > 0)
      st->open_time = 1;
    if(st->open_time && (st->open_counted != 0 || st->open_tables))
      st->open_from = 0;
  }
  ts_apply(st, &k, p + (size - 188), x - walk_res(w, x));
}

/* A packet catalogued (key, info) can be the one due next. */
static int ts_may_follow(const ts_state_t *st, const uint32_t t, const uint32_t info, const unsigned int size)
{
  const unsigned int pid = info & 0x1FFFu;
  const unsigned int cc = (info >> 13) & 15u;
  const unsigned int afc = (info >> 17) & 3u;
  const unsigned int disc = (info >> 19) & 1u;
  const int i = ts_find(st, pid);
  if(i < 0 && st->mapped && st->count < TS_PIDS && pid > 0x1F && pid != NULL_PID)
    return 0;
  if(i >= 0 && st->cc[i] != 0xFF && pid != NULL_PID && !disc && cc != ((afc & 1) ? (st->cc[i] + 1u) & 15u : st->cc[i]))
    return 0;
  /* (times in the key's steps: within the limit, give or take a step) */
  if(size == 192)
  {
    if(ats_clock(st) && ((t - ((uint32_t)st->ats >> 6)) & NO_KEY) > (ats_limit(st) >> 6) + 1)
      return 0;
  }
  else if(t != NO_TIME && st->pcr >= 0)
  {
    /* the clock of the first packet from it on that has one: the file's next */
    const uint32_t step = (t - ((uint32_t)((uint64_t)st->pcr / 600) >> 8)) & NO_KEY;
    if(step > (uint32_t)(pcr_limit(st) / 600 >> 8) + 1)
      return 0;
  }
  return 1;
}

/* The packets catalogued at place r in a block whose times can follow the file's (st): up
   to 3 ranges of keys, from[i] to to[i]. */
static unsigned int ts_ranges(const ts_state_t *st, const unsigned int fmt, const uint32_t r, uint32_t *from, uint32_t *to)
{
  const unsigned int s = time_shift(fmt);
  const uint32_t base = r << 24;
  uint32_t c0;
  uint32_t c1;
  unsigned int n = 0;
  if(fmt == F_M2TS ? !ats_clock(st) : st->pcr < 0)
  {
    from[0] = base;
    to[0] = base | NO_KEY;
    return 1;
  }
  if(fmt == F_M2TS)
  {
    const uint32_t t = (uint32_t)st->ats;
    c0 = t >> s;
    c1 = (uint32_t)((t + ats_limit(st)) & ATS_MASK) >> s;
  }
  else
  {
    const uint32_t t = (uint32_t)((uint64_t)st->pcr / 600);
    c0 = t >> s;
    c1 = (uint32_t)(t + pcr_limit(st) / 600) >> s;
  }
  if(c0 <= c1)
  {
    from[n] = base | c0;
    to[n++] = base | c1;
    if(c1 != NO_KEY && fmt == F_TS)
    {
      /* and those with no clock after them */
      from[n] = base | NO_KEY;
      to[n++] = base | NO_KEY;
    }
  }
  else
  {
    from[n] = base | c0;
    to[n++] = base | NO_KEY;
    from[n] = base;
    to[n++] = base | c1;
  }
  return n;
}

static size_t ts_next(cwalk_t *w, const uint64_t x, const uint64_t len, ccand_t *v, size_t max, const int skipping)
{
  const unsigned int size = ts_size(w);
  const unsigned int fmt = size == 192 ? F_M2TS : F_TS;
  ts_state_t after = w->st.ts;
  const ts_state_t *st = &w->st.ts;
  uint32_t v_info[CANDS];
  size_t n = 0;
  size_t looked = 0;
  unsigned int pass;
  (void)len;
  if(skipping)
    return 0;
  if(max > CANDS)
    max = CANDS;
  /* the packet due at x, the first in its block; or the one after it, when the break cuts
     the packet at x (its header, there, counted) */
  for(pass = 0; pass < 2; pass++)
  {
    uint32_t from[3];
    uint32_t to[3];
    unsigned int ranges;
    unsigned int g;
    size_t lo;
    size_t hi;
    size_t k;
    if(pass == 1)
    {
      unsigned char h[8];
      const unsigned char *t = h + (size - 188);
      int i;
      if(!walk_read(w, x, h, size - 184) || t[0] != 0x47)
        break;
      i = ts_find(&after, (unsigned int)(t[1] & 0x1F) << 8 | t[2]);
      if(i >= 0 && !(t[1] & 0x80))
        after.cc[i] = t[3] & 15u;
      st = &after;
    }
    ranges = ts_ranges(st, fmt, walk_res(w, x + pass * size), from, to);
    for(g = 0; g < ranges; g++)
    {
      chain_lookup_range(w->cc, fmt, from[g], to[g], &lo, &hi);
      looked += hi - lo;
      for(k = lo; k < hi && n < max; k++)
      {
        uint32_t key;
        uint32_t info;
        const uint64_t at = chain_unit_at(w->cc, fmt, k, &key, &info);
        const uint32_t t = unit_time(key, info);
        size_t e;
#ifdef CHAIN_DEBUG
        if(getenv("TS_AT") != NULL && at == strtoull(getenv("TS_AT"), NULL, 10))
        {
          const int i = ts_find(st, info & 0x1FFF);
          DBG("ts: candidate %llu time %u info pid %x cc %u afc %u: may follow %d, claimed %d; file cc %u pcr %lld (%u)\n",
              (unsigned long long)at, t, info & 0x1FFF, (info >> 13) & 15, (info >> 17) & 3, ts_may_follow(st, t, info, size),
              chain_claimed(w->cc, at, w->s), i >= 0 ? st->cc[i] : 99, (long long)st->pcr, (unsigned int)(st->pcr / 600));
        }
#endif
        if(!ts_may_follow(st, t, info, size) || chain_claimed(w->cc, at, w->s))
          continue;
        /* two in one run of packets that may follow: the first is where the file goes on
           (the run between them is its own), not the other (packets come back to the same
           place in a block, every few blocks, and past stuffing alone, with the same
           counters) */
        for(e = 0; e < n; e++)
          if(v[e].after_cut == (int)pass && run_of(v_info[e]) == run_of(info)
              && (at > v[e].at ? at - v[e].at : v[e].at - at) <= LOOK_BYTES)
            break;
        if(e < n)
        {
          if(at < v[e].at)
          {
            v[e].at = at;
            v_info[e] = info;
          }
          continue;
        }
        v_info[n] = info;
        v[n].at = at;
        v[n].lo = pass * size;
        v[n].hi = v[n].lo;
        v[n].after_cut = (int)pass;
        n++;
      }
    }
  }
  DBG("ts: %llu: at %llu: %zu catalogued in time, %zu may follow\n", (unsigned long long)w->s, (unsigned long long)x,
      looked, n);
  (void)looked;
  return n;
}

static int ts_complete(const cwalk_t *w)
{
  (void)w;
  return 0;
}

/* PhotoRec's names, except that 192-byte packets are always .m2ts (or .tod), never .ts:
   players take a .ts to have 188-byte ones. */
static const char *ts_ext(const cwalk_t *w)
{
  const ts_state_t *st = &w->st.ts;
  if(ts_size(w) == 192)
    return st->kind == TS_KIND_TOD ? "tod" : "m2ts";
  return st->kind == TS_KIND_M2T ? "m2t" : "ts";
}

static void ts_describe(cwalk_t *w, const uint64_t end, const int complete, rebuild_file_t *f)
{
  (void)end;
  (void)complete;
  f->start = 0;
  f->end = (double)w->st.ts.pcr_span / 27e6;
}

const cfmt_t chain_ts = {
  "ts", REBUILD_TS, 1, SKIP_NONE, 188, 188,
  ts_scan188, ts_begin, ts_unit, ts_take, ts_next, ts_complete, ts_ext, NULL, ts_describe, P_FORM, 1, ts_scan_end188
};

const cfmt_t chain_m2ts = {
  "m2ts", REBUILD_M2TS, 1, SKIP_NONE, 192, 192,
  ts_scan192, ts_begin, ts_unit, ts_take, ts_next, ts_complete, ts_ext, NULL, ts_describe, P_FORM, 1, ts_scan_end192
};
