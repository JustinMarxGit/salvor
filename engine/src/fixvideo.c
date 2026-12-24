/*
 * salvor-engine — Fix a video file (docs/protocol.md, "fix_video"). A Matroska video (MKV,
 * WebM) that a recorder never finished writing, because it crashed, lost power or ran out
 * of space, has no Duration and no index (Cues): players can't show how long it is or skip
 * through it, and its last Cluster ends part-way. A browser's recording (MediaRecorder)
 * leaves the same gaps on purpose, with Clusters that don't say how long they are. This
 * worker reads the video, checks every Cluster (by its CRC-32 where it has one), passes
 * over what isn't video, and writes a copy with a Duration, a new index and every Cluster
 * that holds whole frames. A video whose own header is gone (a piece a deep scan found,
 * or a damaged start) can borrow one from a working video from the same camera or app.
 * The video itself is only read.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifdef HAVE_CONFIG_H
#include <config.h>
#endif
#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "types.h"
#include "common.h"
#include "log.h"
#include "protocol.h"
#include "hooks.h"
#include "child.h"
#include "platform.h"
#include "rebuild.h"
#include "ebml.h"
#include "fixvideo.h"
#include "fixvideo_int.h"

/* Info and Tracks are read whole: larger ones aren't taken as theirs. */
#define MAX_HEAD_ELEMENT (16u << 20)
#define MAX_TRACKS 128
#define NONE INT64_MIN

#define ID_TRACKENTRY 0xAEu
#define ID_TRACKNUMBER 0xD7u
#define ID_TRACKTYPE 0x83u
#define ID_CODECID 0x86u
#define ID_DEFAULTDURATION 0x23E383u
#define ID_BLOCK 0xA1u
#define ID_BLOCKDURATION 0x9Bu
#define ID_REFERENCEBLOCK 0xFBu
#define ID_CUEPOINT 0xBBu
#define ID_CUETIME 0xB3u
#define ID_CUETRACKPOSITIONS 0xB7u
#define ID_CUETRACK 0xF7u
#define ID_CUECLUSTERPOSITION 0xF1u
#define ID_CUERELATIVEPOSITION 0xF0u

static proto_t worker;
static line_reader_t *control = NULL;
static int stop_requested = 0;

static const char *text_param(const cJSON *params, const char *name)
{
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(params, name);
  return cJSON_IsString(item) && item->valuestring[0] != '\0' ? item->valuestring : NULL;
}

/* A name a file can have on Linux and on Windows (as found.c's: no separators or
   characters Windows refuses, not "." or "..", not ending in a dot or a space, not one
   of Windows' device names). */
int fv_usable_name(const char *name)
{
  static const char *const devices[] = { "con", "prn", "aux", "nul", "com1", "com2", "com3",
    "com4", "com5", "com6", "com7", "com8", "com9", "lpt1", "lpt2", "lpt3", "lpt4", "lpt5",
    "lpt6", "lpt7", "lpt8", "lpt9", NULL };
  const size_t n = strlen(name);
  char stem[8];
  size_t i;
  if(n == 0 || n > NAME_MAX_BYTES || strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
    return 0;
  if(name[n - 1] == '.' || name[n - 1] == ' ')
    return 0;
  for(i = 0; i < n; i++)
  {
    const unsigned char c = (unsigned char)name[i];
    if(c < 32 || c == 127 || strchr("/\\:*?\"<>|", c) != NULL)
      return 0;
  }
  for(i = 0; i < sizeof(stem) - 1 && name[i] != '\0' && name[i] != '.'; i++)
    stem[i] = (char)tolower((unsigned char)name[i]);
  stem[i] = '\0';
  if(name[i] == '\0' || name[i] == '.')
  {
    for(i = 0; devices[i] != NULL; i++)
      if(strcmp(stem, devices[i]) == 0)
        return 0;
  }
  return 1;
}

int fix_video_check(const cJSON *params, const char **error)
{
  const char *file = text_param(params, "file");
  const char *destination = text_param(params, "destination");
  const char *reference = text_param(params, "reference");
  const cJSON *name = cJSON_GetObjectItemCaseSensitive(params, "name");
  if(file == NULL)
  {
    *error = "fix_video needs the video file to fix.";
    return -1;
  }
  if(!platform_is_file(file))
  {
    *error = "The video file isn't there any more.";
    return -1;
  }
  if(destination == NULL || !platform_is_folder(destination))
  {
    *error = "The folder to save in doesn't exist.";
    return -1;
  }
  if(cJSON_GetObjectItemCaseSensitive(params, "reference") != NULL && (reference == NULL || !platform_is_file(reference)))
  {
    *error = "The working video to borrow from isn't there any more.";
    return -1;
  }
  if(name != NULL && !(cJSON_IsString(name) && fv_usable_name(name->valuestring)))
  {
    *error = "A file can't have that name. Names can't be empty, contain / \\ : * ? \" < > | "
      "or end with a dot or a space.";
    return -1;
  }
  return 0;
}

/* ---- reading the video ------------------------------------------------------------------ */


static int seek_to(FILE *f, const uint64_t offset)
{
#ifdef _WIN32
  return _fseeki64(f, (long long)offset, SEEK_SET);
#else
  return fseeko(f, (off_t)offset, SEEK_SET);
#endif
}

int fv_src_open(src_t *s, const char *path)
{
  memset(s, 0, sizeof(*s));
  if((s->f = platform_open_to_read(path)) == NULL)
    return -1;
#ifdef _WIN32
  if(_fseeki64(s->f, 0, SEEK_END) == 0)
    s->size = (uint64_t)_ftelli64(s->f);
#else
  if(fseeko(s->f, 0, SEEK_END) == 0)
    s->size = (uint64_t)ftello(s->f);
#endif
  if((s->buf = malloc(WINDOW)) == NULL)
  {
    fclose(s->f);
    s->f = NULL;
    return -1;
  }
  return 0;
}

void fv_src_close(src_t *s)
{
  if(s->f != NULL)
    fclose(s->f);
  free(s->buf);
  memset(s, 0, sizeof(*s));
}

/* The bytes at offset: as many as the window holds from there, at least 64 unless the
   file ends sooner. NULL past the end, or when the file can't be read there. */
const unsigned char *fv_peek(src_t *s, const uint64_t offset, size_t *got)
{
  const uint64_t window_end = s->at + s->len;
  *got = 0;
  if(offset >= s->size)
    return NULL;
  if(offset < s->at || offset >= window_end || (window_end - offset < 64 && window_end < s->size))
  {
    const uint64_t left = s->size - offset;
    const size_t want = left < WINDOW ? (size_t)left : WINDOW;
    s->at = offset;
    s->len = 0;
    if(seek_to(s->f, offset) != 0)
    {
      s->error = 1;
      return NULL;
    }
    s->len = fread(s->buf, 1, want, s->f);
    if(s->len < want)
      s->error = 1;
    if(s->len == 0)
      return NULL;
  }
  *got = (size_t)(s->at + s->len - offset);
  return s->buf + (offset - s->at);
}

typedef struct
{
  uint32_t id;
  uint64_t size;
  unsigned int head;    /* the ID's and the size's bytes */
  int unknown;          /* the size is "unknown" */
} elem_t;

/* The element starting at at, read no further than end. */
static int read_elem(src_t *s, const uint64_t at, const uint64_t end, elem_t *e)
{
  size_t got;
  unsigned int il;
  unsigned int sl;
  const unsigned char *p = at < end ? fv_peek(s, at, &got) : NULL;
  if(p == NULL)
    return -1;
  if(got > end - at)
    got = (size_t)(end - at);
  if(ebml_id(p, got, &e->id, &il) < 0 || ebml_size(p + il, got - il, &e->size, &sl, &e->unknown) < 0)
    return -1;
  e->head = il + sl;
  return 0;
}

/* The same, in bytes already read: the element must fit in them, and have a size. */
static int mem_elem(const unsigned char *p, const size_t avail, elem_t *e)
{
  unsigned int il;
  unsigned int sl;
  if(ebml_id(p, avail, &e->id, &il) < 0 || ebml_size(p + il, avail - il, &e->size, &sl, &e->unknown) < 0 ||
      e->unknown)
    return -1;
  e->head = il + sl;
  return e->size <= avail - e->head ? 0 : -1;
}

static int read_uint(src_t *s, const uint64_t at, const uint64_t size, uint64_t *v)
{
  size_t got;
  const unsigned char *p;
  *v = 0;
  if(size == 0)
    return 0;
  if(size > 8 || (p = fv_peek(s, at, &got)) == NULL || got < size)
    return -1;
  *v = be_uint(p, (unsigned int)size);
  return 0;
}

unsigned char *fv_read_range(src_t *s, const uint64_t from, const uint64_t len)
{
  unsigned char *out;
  uint64_t done = 0;
  if(len > MAX_HEAD_ELEMENT || (out = malloc(len > 0 ? (size_t)len : 1)) == NULL)
    return NULL;
  while(done < len)
  {
    size_t got;
    const unsigned char *p = fv_peek(s, from + done, &got);
    size_t n;
    if(p == NULL)
    {
      free(out);
      return NULL;
    }
    n = got < len - done ? got : (size_t)(len - done);
    memcpy(out + done, p, n);
    done += n;
  }
  return out;
}

static int crc_range(src_t *s, uint64_t from, const uint64_t to, uint32_t *crc)
{
  uint32_t c = 0;
  while(from < to)
  {
    size_t got;
    const unsigned char *p = fv_peek(s, from, &got);
    size_t n;
    if(p == NULL)
      return -1;
    n = got < to - from ? got : (size_t)(to - from);
    c = rebuild_crc32(c, p, n);
    from += n;
  }
  *crc = c;
  return 0;
}

/* ---- the header ------------------------------------------------------------------------- */

typedef struct
{
  uint64_t number;
  unsigned int type;            /* 1 video, 2 audio, 17 subtitles… */
  char codec[48];
  uint64_t default_duration;    /* nanoseconds, or 0 */
  /* What the check finds, in timestamp units. */
  uint64_t blocks;
  int64_t last;                 /* the last block's time */
  int64_t latest;               /* the latest time a block starts (B-frames come out of order) */
  int64_t latest_end;           /* the latest time a block that says how long it lasts ends */
  int64_t gap;                  /* between its last two blocks */
} track_t;

typedef struct
{
  src_t *src;
  uint64_t at;
  uint64_t len;                 /* the whole element; 0 when it isn't there */
  unsigned int head;
} span_t;

typedef struct
{
  span_t ebml;                  /* the EBML header */
  char doctype[16];
  span_t info, tracks, chapters, attachments, tags;
  int has_segment;
  uint64_t seg_data;            /* where the Segment's children start */
  uint64_t seg_end;             /* and end: the Segment's end, or the file's */
  int seg_whole;                /* the Segment says how long it is, and the file holds it */
  uint64_t first;               /* where the header ends: Clusters are looked for from here */
  int cues;                     /* a whole index was there */
  uint64_t timescale;           /* nanoseconds a timestamp counts */
  double duration;              /* Info's Duration, in timestamp units, or 0 */
  unsigned char *info_kept;     /* Info's children, but Duration, CRC-32 and Void */
  size_t info_kept_len;
  track_t track[MAX_TRACKS];
  unsigned int track_count;
} head_t;

enum { HEAD_WHOLE = 0, HEAD_BROKEN = -1, HEAD_NONE = -2 };

static track_t *find_track(head_t *h, const uint64_t number)
{
  unsigned int i;
  for(i = 0; i < h->track_count; i++)
    if(h->track[i].number == number)
      return &h->track[i];
  return NULL;
}

static double be_float(const unsigned char *p, const uint64_t size)
{
  if(size == 8)
  {
    const uint64_t bits = be_uint(p, 8);
    double d;
    memcpy(&d, &bits, 8);
    return d;
  }
  if(size == 4)
  {
    const uint32_t bits = (uint32_t)be_uint(p, 4);
    float f;
    memcpy(&f, &bits, 4);
    return f;
  }
  return 0;
}

/* Info: its timestamp scale and Duration, and the children kept for the copy. A
   borrowed one loses what names the other file: its date, title and IDs. */
static int parse_info(head_t *h, const unsigned char *p, const size_t len, const int borrowed)
{
  size_t at = 0;
  h->timescale = 1000000;
  if((h->info_kept = malloc(len > 0 ? len : 1)) == NULL)
    return -1;
  while(at < len)
  {
    elem_t e;
    const unsigned char *v;
    int keep = 1;
    if(mem_elem(p + at, len - at, &e) < 0)
      return -1;
    v = p + at + e.head;
    switch(e.id)
    {
      case ID_TIMESCALE:
        if(e.size >= 1 && e.size <= 8 && be_uint(v, (unsigned int)e.size) > 0)
          h->timescale = be_uint(v, (unsigned int)e.size);
        break;
      case ID_DURATION:
        keep = 0;
        h->duration = be_float(v, e.size);
        if(!(h->duration > 0 && h->duration < 1e18))
          h->duration = 0;
        break;
      case ID_CRC:
      case ID_VOID:
        keep = 0;
        break;
      case ID_DATE:
      case 0x73A4u:   /* SegmentUID */
      case 0x3CB923u: /* PrevUID */
      case 0x3EB923u: /* NextUID */
      case 0x7BA9u:   /* Title */
      case 0x7384u:   /* SegmentFilename */
      case 0x3C83ABu: /* PrevFilename */
      case 0x3E83BBu: /* NextFilename */
      case 0x4444u:   /* SegmentFamily */
        keep = !borrowed;
        break;
    }
    if(keep)
    {
      memcpy(h->info_kept + h->info_kept_len, p + at, e.head + (size_t)e.size);
      h->info_kept_len += e.head + (size_t)e.size;
    }
    at += e.head + (size_t)e.size;
  }
  return 0;
}

static int parse_tracks(head_t *h, const unsigned char *p, const size_t len)
{
  size_t at = 0;
  while(at < len)
  {
    elem_t e;
    if(mem_elem(p + at, len - at, &e) < 0)
      return -1;
    if(e.id == ID_TRACKENTRY && h->track_count < MAX_TRACKS)
    {
      track_t *t = &h->track[h->track_count];
      size_t c = at + e.head;
      const size_t end = c + (size_t)e.size;
      memset(t, 0, sizeof(*t));
      while(c < end)
      {
        elem_t f;
        const unsigned char *v;
        if(mem_elem(p + c, end - c, &f) < 0)
          return -1;
        v = p + c + f.head;
        if(f.id == ID_TRACKNUMBER && f.size >= 1 && f.size <= 8)
          t->number = be_uint(v, (unsigned int)f.size);
        else if(f.id == ID_TRACKTYPE && f.size >= 1 && f.size <= 8)
          t->type = (unsigned int)be_uint(v, (unsigned int)f.size);
        else if(f.id == ID_DEFAULTDURATION && f.size >= 1 && f.size <= 8)
          t->default_duration = be_uint(v, (unsigned int)f.size);
        else if(f.id == ID_CODECID)
        {
          size_t i;
          const size_t n = f.size < sizeof(t->codec) - 1 ? (size_t)f.size : sizeof(t->codec) - 1;
          for(i = 0; i < n && v[i] != '\0'; i++)
            t->codec[i] = v[i] >= 32 && v[i] < 127 ? (char)v[i] : '?';
          t->codec[i] = '\0';
        }
        c += f.head + (size_t)f.size;
      }
      t->last = t->latest = t->latest_end = NONE;
      if(t->number > 0 && find_track(h, t->number) == NULL)
        h->track_count++;
    }
    at += e.head + (size_t)e.size;
  }
  return h->track_count > 0 ? 0 : -1;
}

/* The EBML header, the Segment and everything before its first Cluster. HEAD_WHOLE when
   Info and Tracks are there and read; HEAD_BROKEN when the file starts as Matroska but
   they aren't (h->first says where Clusters are looked for); HEAD_NONE when it doesn't. */
static int parse_head(src_t *s, head_t *h, const int borrowed)
{
  elem_t e;
  uint64_t pos;
  unsigned char *bytes;
  h->timescale = 1000000;
  h->seg_end = s->size;
  if(read_elem(s, 0, s->size, &e) < 0 || e.id != ID_EBML || e.unknown || e.size > 4096 ||
      e.size > s->size - e.head)
    return HEAD_NONE;
  h->ebml.src = s;
  h->ebml.at = 0;
  h->ebml.len = e.head + e.size;
  h->ebml.head = e.head;
  if((bytes = fv_read_range(s, e.head, e.size)) != NULL)
  {
    size_t at = 0;
    elem_t d;
    while(at < e.size && mem_elem(bytes + at, (size_t)e.size - at, &d) == 0)
    {
      if(d.id == ID_DOCTYPE)
      {
        size_t i;
        for(i = 0; i < d.size && i < sizeof(h->doctype) - 1 && bytes[at + d.head + i] != '\0'; i++)
          h->doctype[i] = (char)tolower(bytes[at + d.head + i]);
        h->doctype[i] = '\0';
      }
      at += d.head + (size_t)d.size;
    }
    free(bytes);
  }
  pos = h->ebml.len;
  while(read_elem(s, pos, s->size, &e) == 0 && e.id == ID_VOID && !e.unknown && e.size <= s->size - pos - e.head)
    pos += e.head + e.size;
  h->first = pos;
  if(read_elem(s, pos, s->size, &e) < 0 || e.id != ID_SEGMENT)
    return HEAD_BROKEN;
  h->has_segment = 1;
  h->seg_data = pos + e.head;
  if(!e.unknown && e.size <= s->size - h->seg_data)
  {
    h->seg_end = h->seg_data + e.size;
    h->seg_whole = 1;
  }
  pos = h->seg_data;
  while(pos < h->seg_end)
  {
    span_t *span = NULL;
    if(read_elem(s, pos, h->seg_end, &e) < 0 || e.id == ID_CLUSTER || e.unknown || e.size > h->seg_end - pos - e.head)
      break;
    switch(e.id)
    {
      case ID_INFO: span = &h->info; break;
      case ID_TRACKS: span = &h->tracks; break;
      case ID_CHAPTERS: span = &h->chapters; break;
      case ID_ATTACHMENTS: span = &h->attachments; break;
      case ID_TAGS: span = &h->tags; break;
      case ID_CUES: h->cues = 1; break;
    }
    if(span != NULL && span->len == 0)
    {
      span->src = s;
      span->at = pos;
      span->len = e.head + e.size;
      span->head = e.head;
    }
    pos += e.head + e.size;
  }
  h->first = pos;
  if(borrowed)
  {
    /* They describe the other video. */
    memset(&h->chapters, 0, sizeof(h->chapters));
    memset(&h->attachments, 0, sizeof(h->attachments));
    memset(&h->tags, 0, sizeof(h->tags));
  }
  if(h->info.len == 0 || h->tracks.len == 0)
    return HEAD_BROKEN;
  bytes = fv_read_range(s, h->info.at + h->info.head, h->info.len - h->info.head);
  if(bytes == NULL || parse_info(h, bytes, (size_t)(h->info.len - h->info.head), borrowed) < 0)
  {
    free(bytes);
    return HEAD_BROKEN;
  }
  free(bytes);
  bytes = fv_read_range(s, h->tracks.at + h->tracks.head, h->tracks.len - h->tracks.head);
  if(bytes == NULL || parse_tracks(h, bytes, (size_t)(h->tracks.len - h->tracks.head)) < 0)
  {
    free(bytes);
    h->track_count = 0;
    return HEAD_BROKEN;
  }
  free(bytes);
  return HEAD_WHOLE;
}

/* An MP4 or MOV file starts with a box: its size, then its type. */
int fv_looks_like_mp4(src_t *s)
{
  static const char *const types[] = { "ftyp", "moov", "mdat", "free", "wide", "skip", "pnot", NULL };
  size_t got;
  unsigned int i;
  const unsigned char *p = fv_peek(s, 0, &got);
  if(p == NULL || got < 8)
    return 0;
  for(i = 0; types[i] != NULL; i++)
    if(memcmp(p + 4, types[i], 4) == 0)
      return 1;
  return 0;
}

/* A file without a header that holds Matroska Clusters: a Cluster's ID, a size, then a
   timestamp or a CRC-32, near its start. */
static int has_clusters(src_t *s)
{
  size_t got;
  size_t i;
  const unsigned char *p = fv_peek(s, 0, &got);
  for(i = 0; p != NULL && i + 6 <= got; i++)
  {
    uint64_t size;
    unsigned int sl;
    if(p[i] == 0x1F && p[i + 1] == 0x43 && p[i + 2] == 0xB6 && p[i + 3] == 0x75 &&
        ebml_size(p + i + 4, got - i - 4, &size, &sl, NULL) == 0 && i + 4 + sl < got &&
        (p[i + 4 + sl] == ID_TIMESTAMP || p[i + 4 + sl] == ID_CRC))
      return 1;
  }
  return 0;
}

/* ---- the check -------------------------------------------------------------------------- */

typedef struct
{
  uint64_t offset;              /* the block's element, in the file */
  uint64_t track;
  int16_t time;                 /* from its Cluster's timestamp */
  int key;
  unsigned int frames;
  int64_t duration;             /* in timestamp units, or -1 when it doesn't say */
} block_t;

typedef struct
{
  uint64_t at;                  /* the Cluster element, in the file */
  uint64_t data;                /* where its children start */
  uint64_t from;                /* what is copied: the whole element (from == at), or for */
  uint64_t len;                 /* one written anew, its children from here */
  int rewrite;
  int64_t time;
  uint64_t out_at;              /* where it goes in the copy's Segment */
} keep_t;

typedef struct
{
  int64_t time;
  uint64_t track;
  size_t cluster;               /* in keeps */
  uint64_t offset;              /* the block, in the file */
} cue_t;

typedef struct
{
  uint64_t from;                /* passed over in the file */
  uint64_t to;
  int64_t before;               /* the latest time kept before it, or NONE */
  int64_t after;                /* the first time after it */
} skip_t;


typedef struct
{
  src_t *src;
  head_t *use;                  /* Info and Tracks: the video's own, or borrowed */
  head_t *own;                  /* the video's */
  uint64_t start;
  uint64_t end;
  int find_first;               /* the header isn't whole: what follows it may not be elements */
  uint64_t cue_track;
  int cue_video;
  int64_t second;               /* a second, in timestamp units */
  keep_t *keeps;
  size_t keep_count, keep_cap;
  cue_t *cues;
  size_t cue_count, cue_cap;
  skip_t *skips;
  size_t skip_count, skip_cap;
  int64_t *damaged;             /* Clusters kept whose CRC-32 doesn't match: their times */
  size_t damaged_count, damaged_cap;
  block_t *blocks;              /* the Cluster being read */
  size_t block_count, block_cap;
  int64_t last_cluster;         /* the last Cluster kept: its timestamp */
  int64_t last_cue;
  int64_t latest;               /* the latest time a block kept starts */
  int cut;                      /* the video ends part-way through a Cluster, or with what isn't video */
  uint64_t cut_bytes;
  int rewrote;                  /* a Cluster is written anew: it had no size, or lost its end */
  int no_memory;
  progress_t pr;
} scan_t;

static void *more(void *items, size_t *cap, const size_t size)
{
  const size_t n = *cap > 0 ? *cap * 2 : 64;
  void *bigger = realloc(items, n * size);
  if(bigger != NULL)
    *cap = n;
  return bigger;
}

static int is_level1(const uint32_t id)
{
  return id == ID_CLUSTER || id == ID_CUES || id == ID_TAGS || id == ID_INFO || id == ID_TRACKS ||
    id == ID_CHAPTERS || id == ID_ATTACHMENTS || id == ID_SEEKHEAD;
}

static int is_cluster_child(const uint32_t id)
{
  switch(id)
  {
    case ID_TIMESTAMP:
    case 0x5854u:   /* SilentTracks */
    case 0xA7u:     /* Position */
    case 0xABu:     /* PrevSize */
    case ID_SIMPLEBLOCK:
    case ID_BLOCKGROUP:
    case 0xAFu:     /* EncryptedBlock */
    case ID_CRC:
    case ID_VOID:
      return 1;
  }
  return 0;
}

/* A block's own header, at at (len bytes): its track, which must be one of the video's,
   its time, and whether it is a keyframe. */
static int block_head(src_t *s, const uint64_t at, const uint64_t len, head_t *h, block_t *b, const int simple)
{
  size_t got;
  uint64_t track;
  unsigned int tl;
  int unknown;
  unsigned char flags;
  const unsigned char *p = fv_peek(s, at, &got);
  if(p == NULL)
    return -1;
  if(got > len)
    got = (size_t)len;
  if(ebml_size(p, got, &track, &tl, &unknown) < 0 || unknown || tl + 3 > got || find_track(h, track) == NULL)
    return -1;
  b->track = track;
  b->time = (int16_t)(((unsigned int)p[tl] << 8) | p[tl + 1]);
  flags = p[tl + 2];
  b->key = simple ? (flags & 0x80) != 0 : 1;
  b->frames = 1;
  if(flags & 0x06)
  {
    if(tl + 4 > got)
      return -1;
    b->frames = p[tl + 3] + 1u;
  }
  b->duration = -1;
  return 0;
}

static int block_group(src_t *s, uint64_t at, const uint64_t end, head_t *h, block_t *b)
{
  int have_block = 0;
  int referenced = 0;
  uint64_t duration = 0;
  int have_duration = 0;
  while(at < end)
  {
    elem_t e;
    if(read_elem(s, at, end, &e) < 0 || e.unknown || e.size > end - at - e.head)
      return -1;
    if(e.id == ID_BLOCK)
    {
      if(have_block || block_head(s, at + e.head, e.size, h, b, 0) < 0)
        return -1;
      have_block = 1;
    }
    else if(e.id == ID_BLOCKDURATION)
    {
      if(read_uint(s, at + e.head, e.size, &duration) < 0)
        return -1;
      have_duration = 1;
    }
    else if(e.id == ID_REFERENCEBLOCK)
      referenced = 1;
    at += e.head + e.size;
  }
  if(!have_block)
    return -1;
  b->key = !referenced;
  b->duration = have_duration && duration < (uint64_t)INT64_MAX / 4 ? (int64_t)duration : -1;
  return 0;
}

enum { CL_NOT, CL_WHOLE, CL_DAMAGED, CL_CUT, CL_BROKEN };

typedef struct
{
  int state;
  uint64_t at;
  uint64_t data;
  uint64_t end;                 /* where reading goes on: the Cluster's end, or where it broke */
  uint64_t keep_to;             /* its children kept end here */
  unsigned int crc_len;         /* its CRC-32 element, the first of its children, or 0 */
  int unknown;                  /* it doesn't say how long it is */
  int64_t time;
} cluster_t;

/* The Cluster at pos, read no further than limit; its blocks in sc->blocks.
   CL_WHOLE: every child read, and its CRC-32 matches. CL_DAMAGED: every child read, but
   its CRC-32 doesn't match. CL_CUT: the file ends part-way, and the children before that
   are kept. CL_BROKEN: what follows a child isn't one, so that child may run into it and
   only the children before it are kept. CL_NOT: no Cluster. */
static void parse_cluster(scan_t *sc, const uint64_t pos, const uint64_t limit, cluster_t *c)
{
  src_t *s = sc->src;
  elem_t e;
  uint64_t at;
  uint64_t end;
  uint64_t last = 0;
  uint32_t crc = 0;
  int have_time = 0;
  int may_be_cut;
  int oversized = 0;
  memset(c, 0, sizeof(*c));
  c->at = pos;
  c->state = CL_NOT;
  sc->block_count = 0;
  if(read_elem(s, pos, limit, &e) < 0 || e.id != ID_CLUSTER)
    return;
  c->data = at = pos + e.head;
  c->unknown = e.unknown;
  if(e.unknown || e.size > limit - at)
  {
    end = limit;
    oversized = !e.unknown;
    may_be_cut = limit >= s->size;
  }
  else
  {
    end = at + e.size;
    may_be_cut = 0;
  }
  last = at;
  while(at < end)
  {
    block_t b;
    uint64_t child_end;
    int bad = 0;
    if(read_elem(s, at, end, &e) < 0)
    {
      c->state = may_be_cut && end - at < 16 ? CL_CUT : CL_BROKEN;
      break;
    }
    if(is_level1(e.id) && c->unknown && have_time)
    {
      /* A Cluster that doesn't say how long it is ends where the next one, or the index,
         starts (which may not say how long it is either). */
      end = at;
      break;
    }
    if(e.unknown || !is_cluster_child(e.id))
    {
      c->state = CL_BROKEN;
      break;
    }
    if(e.size > end - at - e.head)
    {
      c->state = may_be_cut ? CL_CUT : CL_BROKEN;
      break;
    }
    child_end = at + e.head + e.size;
    if(e.id == ID_CRC)
    {
      size_t got;
      const unsigned char *p;
      if(at != c->data || e.size != 4 || (p = fv_peek(s, at + e.head, &got)) == NULL || got < 4)
        bad = 1;
      else
      {
        crc = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
        c->crc_len = e.head + 4;
      }
    }
    else if(e.id == ID_TIMESTAMP)
    {
      uint64_t v;
      if(have_time || read_uint(s, at + e.head, e.size, &v) < 0 || v > (uint64_t)INT64_MAX / 4)
        bad = 1;
      else
      {
        c->time = (int64_t)v;
        have_time = 1;
      }
    }
    else if(e.id == ID_SIMPLEBLOCK || e.id == ID_BLOCKGROUP)
    {
      memset(&b, 0, sizeof(b));
      b.offset = at;
      if(!have_time ||
          (e.id == ID_SIMPLEBLOCK ? block_head(s, at + e.head, e.size, sc->use, &b, 1) :
           block_group(s, at + e.head, child_end, sc->use, &b)) < 0)
        bad = 1;
      else
      {
        if(sc->block_count == sc->block_cap)
        {
          block_t *bigger = more(sc->blocks, &sc->block_cap, sizeof(*bigger));
          if(bigger == NULL)
          {
            sc->no_memory = 1;
            return;
          }
          sc->blocks = bigger;
        }
        sc->blocks[sc->block_count++] = b;
      }
    }
    if(bad)
    {
      c->state = CL_BROKEN;
      break;
    }
    last = at;
    at = child_end;
  }
  if(!have_time)
  {
    c->state = CL_NOT;
    sc->block_count = 0;
    return;
  }
  switch(c->state)
  {
    case CL_NOT:      /* read to its end */
      c->end = c->keep_to = end;
      if(oversized)
        c->state = CL_CUT;
      else if(c->crc_len > 0)
      {
        uint32_t got;
        if(crc_range(s, c->data + c->crc_len, end, &got) < 0)
          c->state = CL_CUT;
        else
          c->state = got == crc ? CL_WHOLE : CL_DAMAGED;
      }
      else
        c->state = CL_WHOLE;
      break;
    case CL_CUT:
      c->keep_to = at;
      c->end = limit;
      break;
    default:          /* CL_BROKEN */
      c->keep_to = last;
      c->end = at;
      while(sc->block_count > 0 && sc->blocks[sc->block_count - 1].offset >= last)
        sc->block_count--;
      break;
  }
}

/* The blocks of a Cluster read: counted, and the Cluster kept. 1 when it is, 0 when it
   has no block to keep, -1 when it comes before the last one kept (a Cluster of another
   recording, in what isn't this video's) or there's no memory. */
static int commit(scan_t *sc, const cluster_t *c)
{
  keep_t *k;
  size_t i;
  int cued = 0;
  if(sc->block_count == 0)
    return 0;
  if(sc->last_cluster != NONE && c->time < sc->last_cluster)
    return -1;
  if(sc->keep_count == sc->keep_cap)
  {
    keep_t *bigger = more(sc->keeps, &sc->keep_cap, sizeof(*bigger));
    if(bigger == NULL)
    {
      sc->no_memory = 1;
      return -1;
    }
    sc->keeps = bigger;
  }
  k = &sc->keeps[sc->keep_count];
  memset(k, 0, sizeof(*k));
  k->at = c->at;
  k->data = c->data;
  k->time = c->time;
  k->rewrite = c->unknown || !(c->state == CL_WHOLE || c->state == CL_DAMAGED);
  if(k->rewrite)
  {
    k->from = c->data + c->crc_len;
    k->len = c->keep_to - k->from;
    sc->rewrote = 1;
  }
  else
  {
    k->from = c->at;
    k->len = c->end - c->at;
  }
  if(c->state == CL_DAMAGED)
  {
    if(sc->damaged_count == sc->damaged_cap)
    {
      int64_t *bigger = more(sc->damaged, &sc->damaged_cap, sizeof(*bigger));
      if(bigger == NULL)
      {
        sc->no_memory = 1;
        return -1;
      }
      sc->damaged = bigger;
    }
    sc->damaged[sc->damaged_count++] = c->time;
  }
  for(i = 0; i < sc->block_count; i++)
  {
    const block_t *b = &sc->blocks[i];
    track_t *t = find_track(sc->use, b->track);
    const int64_t time = c->time + b->time;
    int64_t duration = b->duration;
    if(t == NULL)
      continue;
    if(duration < 0 && t->default_duration > 0)
      duration = (int64_t)(t->default_duration / sc->use->timescale) * b->frames;
    if(t->last != NONE && time > t->last)
      t->gap = time - t->last;
    t->last = time;
    if(t->latest == NONE || time > t->latest)
      t->latest = time;
    if(duration >= 0 && (t->latest_end == NONE || time + duration > t->latest_end))
      t->latest_end = time + duration;
    t->blocks++;
    if(sc->latest == NONE || time > sc->latest)
      sc->latest = time;
    if(b->track == sc->cue_track && (b->key || !sc->cue_video) &&
        (!cued || time - sc->last_cue >= sc->second))
    {
      if(sc->cue_count == sc->cue_cap)
      {
        cue_t *bigger = more(sc->cues, &sc->cue_cap, sizeof(*bigger));
        if(bigger == NULL)
        {
          sc->no_memory = 1;
          return -1;
        }
        sc->cues = bigger;
      }
      sc->cues[sc->cue_count].time = time;
      sc->cues[sc->cue_count].track = b->track;
      sc->cues[sc->cue_count].cluster = sc->keep_count;
      sc->cues[sc->cue_count].offset = b->offset;
      sc->cue_count++;
      sc->last_cue = time;
      cued = 1;
    }
  }
  sc->last_cluster = c->time;
  sc->keep_count++;
  return 1;
}

/* ---- the worker ------------------------------------------------------------------------ */

cJSON *fv_other_reference(const char *why, const char *format)
{
  cJSON *d = cJSON_CreateObject();
  cJSON_AddStringToObject(d, "needs", "other_reference");
  if(why != NULL)
    cJSON_AddStringToObject(d, "why", why);
  if(format != NULL)
    cJSON_AddStringToObject(d, "format", format);
  return d;
}

void fv_finished(const char *result, const char *message, cJSON *details)
{
  cJSON *msg = details != NULL ? details : cJSON_CreateObject();
  cJSON_AddStringToObject(msg, "event", "job_finished");
  cJSON_AddStringToObject(msg, "result", result);
  if(message != NULL)
    cJSON_AddItemToObject(msg, "message", proto_text(message));
  hooks_flush();
  proto_send(&worker, msg);
}

int fv_stopping(void)
{
  return __atomic_load_n(&stop_requested, __ATOMIC_SEQ_CST);
}

static void watch_for_stop(void *arg)
{
  char *line;
  (void)arg;
  while((line = line_reader_next(control)) != NULL)
  {
    const int stop = strcmp(line, "stop") == 0;
    free(line);
    if(stop)
      break;
  }
  __atomic_store_n(&stop_requested, 1, __ATOMIC_SEQ_CST);
}

void fv_send_progress(progress_t *pr, const int always)
{
  const time_t now = time(NULL);
  cJSON *msg;
  if(!always && now == pr->sent)
    return;
  pr->sent = now;
  msg = cJSON_CreateObject();
  cJSON_AddStringToObject(msg, "event", "job_progress");
  cJSON_AddStringToObject(msg, "phase", pr->phase);
  cJSON_AddNumberToObject(msg, "done", (double)pr->done);
  cJSON_AddNumberToObject(msg, "total", (double)pr->total);
  cJSON_AddNumberToObject(msg, "elapsed", (double)(now - pr->start));
  hooks_flush();
  proto_send(&worker, msg);
}

static void note_skip(scan_t *sc, const uint64_t from, const uint64_t to, const int64_t after)
{
  if(to <= from)
    return;
  if(to >= sc->end)
  {
    /* Nothing that is video follows: the video ends there. */
    sc->cut = 1;
    sc->cut_bytes += to - from;
    return;
  }
  if(sc->skip_count == sc->skip_cap)
  {
    skip_t *bigger = more(sc->skips, &sc->skip_cap, sizeof(*bigger));
    if(bigger == NULL)
    {
      sc->no_memory = 1;
      return;
    }
    sc->skips = bigger;
  }
  sc->skips[sc->skip_count].from = from;
  sc->skips[sc->skip_count].to = to;
  sc->skips[sc->skip_count].before = sc->latest;
  sc->skips[sc->skip_count].after = after;
  sc->skip_count++;
}

/* The next Cluster at or after at that reads whole (or runs whole to the end of the
   file) and comes after the last one kept; what lies between skip_from and it is passed
   over. sc->end when there is none. */
static uint64_t resync(scan_t *sc, const uint64_t skip_from, uint64_t at)
{
  src_t *s = sc->src;
  while(at + 4 <= sc->end && !fv_stopping() && !sc->no_memory)
  {
    size_t got;
    size_t n;
    size_t i = 0;
    const unsigned char *p = fv_peek(s, at, &got);
    if(p == NULL)
      break;
    n = got < sc->end - at ? got : (size_t)(sc->end - at);
    if(n < 4)
      break;
    while(i + 4 <= n)
    {
      const unsigned char *q = memchr(p + i, 0x1F, n - 3 - i);
      if(q == NULL)
        break;
      i = (size_t)(q - p);
      if(q[1] == 0x43 && q[2] == 0xB6 && q[3] == 0x75)
      {
        cluster_t c;
        const uint64_t found = at + i;
        parse_cluster(sc, found, sc->end, &c);
        if((c.state == CL_WHOLE || c.state == CL_CUT) && sc->block_count > 0 &&
            (sc->last_cluster == NONE || c.time >= sc->last_cluster))
        {
          note_skip(sc, skip_from, found, c.time);
          return found;
        }
        /* Reading it moved the window. */
        if((p = fv_peek(s, at, &got)) == NULL)
          break;
        n = got < sc->end - at ? got : (size_t)(sc->end - at);
      }
      i++;
    }
    if(p == NULL)
      break;
    at += n - 3;
    sc->pr.done = at;
    fv_send_progress(&sc->pr, 0);
  }
  note_skip(sc, skip_from, sc->end, NONE);
  return sc->end;
}

static void walk(scan_t *sc)
{
  src_t *s = sc->src;
  uint64_t pos = sc->start;
  if(sc->find_first)
    pos = resync(sc, pos, pos);
  while(pos < sc->end && !fv_stopping() && !sc->no_memory)
  {
    elem_t e;
    sc->pr.done = pos;
    fv_send_progress(&sc->pr, 0);
    if(read_elem(s, pos, sc->end, &e) == 0)
    {
      if(e.id == ID_CLUSTER)
      {
        cluster_t c;
        int kept = -1;
        parse_cluster(sc, pos, sc->end, &c);
        if(sc->no_memory)
          return;
        if(c.state != CL_NOT)
          kept = commit(sc, &c);
        if(kept >= 0 && c.state == CL_CUT)
        {
          sc->cut = 1;
          sc->cut_bytes += sc->end - (kept > 0 ? c.keep_to : pos);
          return;
        }
        if(kept > 0 && c.state == CL_BROKEN)
        {
          pos = resync(sc, c.keep_to, c.keep_to);
          continue;
        }
        if(kept >= 0 && c.state != CL_BROKEN)
        {
          pos = c.end;
          continue;
        }
      }
      else if(!e.unknown && e.size <= sc->end - pos - e.head && (is_level1(e.id) || e.id == ID_VOID))
      {
        /* The index and the like, at the end of a video that was finished: the index is
           made anew, the rest kept. */
        span_t *span = NULL;
        if(e.id == ID_CUES)
          sc->own->cues = 1;
        else if(e.id == ID_CHAPTERS)
          span = &sc->own->chapters;
        else if(e.id == ID_ATTACHMENTS)
          span = &sc->own->attachments;
        else if(e.id == ID_TAGS)
          span = &sc->own->tags;
        if(span != NULL && span->len == 0)
        {
          span->src = s;
          span->at = pos;
          span->len = e.head + e.size;
          span->head = e.head;
        }
        pos += e.head + e.size;
        continue;
      }
    }
    pos = resync(sc, pos, pos + 1);
  }
}

/* ---- writing the copy ------------------------------------------------------------------- */


void fv_mem_put(mem_t *m, const void *data, const size_t len)
{
  if(m->failed)
    return;
  if(m->n + len > m->cap)
  {
    size_t cap = m->cap > 0 ? m->cap : 4096;
    unsigned char *bigger;
    while(cap < m->n + len)
      cap *= 2;
    if((bigger = realloc(m->p, cap)) == NULL)
    {
      m->failed = 1;
      return;
    }
    m->p = bigger;
    m->cap = cap;
  }
  memcpy(m->p + m->n, data, len);
  m->n += len;
}

static unsigned int id_len(const uint32_t id)
{
  return id >= 0x1000000u ? 4 : id >= 0x10000u ? 3 : id >= 0x100u ? 2 : 1;
}

static unsigned int size_len(const uint64_t v)
{
  unsigned int n = 1;
  while(n < 8 && v >= ((uint64_t)1 << (7 * n)) - 1)
    n++;
  return n;
}

static void mem_head(mem_t *m, const uint32_t id, const uint64_t size)
{
  unsigned char b[12];
  const unsigned int il = id_len(id);
  const unsigned int sl = size_len(size);
  put_be(b, id, il);
  put_be(b + il, size, sl);
  b[il] |= (unsigned char)(0x80 >> (sl - 1));
  fv_mem_put(m, b, il + sl);
}

static unsigned int uint_len(const uint64_t v)
{
  unsigned int n = 1;
  while(n < 8 && v >> (8 * n) != 0)
    n++;
  return n;
}

static void mem_uint(mem_t *m, const uint32_t id, const uint64_t v)
{
  unsigned char b[8];
  const unsigned int n = uint_len(v);
  mem_head(m, id, n);
  put_be(b, v, n);
  fv_mem_put(m, b, n);
}

static uint64_t uint_element_len(const uint32_t id, const uint64_t v)
{
  return id_len(id) + 1 + uint_len(v);
}


void fv_out_flush(out_t *o)
{
  const unsigned char *p = o->buf;
  size_t left = o->n;
  while(left > 0 && o->error == 0)
  {
    const int n = (int)write(o->fd, p, (unsigned int)left);
    if(n <= 0)
      o->error = n < 0 && errno != 0 ? errno : EIO;
    else
    {
      p += n;
      left -= (size_t)n;
    }
  }
  o->pr->done += o->n;
  o->n = 0;
  fv_send_progress(o->pr, 0);
}

void fv_out_put(out_t *o, const void *data, size_t len)
{
  const unsigned char *p = (const unsigned char *)data;
  while(len > 0 && o->error == 0)
  {
    const size_t n = len < OUT_BUFFER - o->n ? len : OUT_BUFFER - o->n;
    memcpy(o->buf + o->n, p, n);
    o->n += n;
    p += n;
    len -= n;
    if(o->n == OUT_BUFFER)
      fv_out_flush(o);
  }
}

/* 0, or -1 when stopped or the file couldn't be read. */
int fv_out_copy(out_t *o, src_t *s, uint64_t from, uint64_t len)
{
  while(len > 0 && o->error == 0)
  {
    size_t got;
    const unsigned char *p = fv_peek(s, from, &got);
    size_t n;
    if(p == NULL || fv_stopping())
      return -1;
    n = got < len ? got : (size_t)len;
    if(n > OUT_BUFFER)
      n = OUT_BUFFER;
    fv_out_put(o, p, n);
    from += n;
    len -= n;
  }
  return 0;
}

/* destination/name, or "name (2).ext" and so on when the name is taken; the file is
   created and opened. -1 with errno set when it couldn't be. */
int fv_create_unique(const char *destination, const char *name, char *path, const size_t size)
{
  const char *dot = strrchr(name, '.');
  const size_t stem = dot != NULL && dot != name ? (size_t)(dot - name) : strlen(name);
  const size_t len = strlen(destination);
  const char *sep = len > 0 && (destination[len - 1] == '/' || destination[len - 1] == '\\') ? "" : "/";
  unsigned int n;
  for(n = 1; n < 10000; n++)
  {
    int fd;
    if(n == 1)
      snprintf(path, size, "%s%s%s", destination, sep, name);
    else
      snprintf(path, size, "%s%s%.*s (%u)%s", destination, sep, (int)stem, name, n, name + stem);
    fd = platform_create_file(path);
    if(fd >= 0 || errno != EEXIST)
      return fd;
  }
  errno = EEXIST;
  return -1;
}

const char *fv_base_name(const char *path)
{
  const char *slash = strrchr(path, '/');
  const char *back = strrchr(path, '\\');
  if(back != NULL && (slash == NULL || back > slash))
    slash = back;
  return slash != NULL ? slash + 1 : path;
}

/* What the copy is: the video's own extension when it is one Matroska uses, otherwise
   what its header says it is. */
static const char *pick_ext(const char *file, const head_t *use)
{
  static const char *const known[] = { "mkv", "webm", "mka", "mk3d", NULL };
  const char *dot = strrchr(fv_base_name(file), '.');
  unsigned int i;
  if(dot != NULL && strlen(dot + 1) <= 4)
  {
    char ext[5];
    size_t k;
    for(k = 0; dot[1 + k] != '\0'; k++)
      ext[k] = (char)tolower((unsigned char)dot[1 + k]);
    ext[k] = '\0';
    for(i = 0; known[i] != NULL; i++)
      if(strcmp(ext, known[i]) == 0)
        return known[i];
  }
  return strcmp(use->doctype, "webm") == 0 ? "webm" : "mkv";
}

/* "<name> (fixed).<ext>", the name cut to fit at a whole character. */
void fv_default_name(const char *file, const char *ext, char *out, const size_t size)
{
  const char *base = fv_base_name(file);
  const char *dot = strrchr(base, '.');
  size_t stem = dot != NULL && dot != base ? (size_t)(dot - base) : strlen(base);
  if(stem > 200)
  {
    stem = 200;
    while(stem > 0 && ((unsigned char)base[stem] & 0xC0) == 0x80)
      stem--;
  }
  if(stem == 0)
    snprintf(out, size, "video (fixed).%s", ext);
  else
    snprintf(out, size, "%.*s (fixed).%s", (int)stem, base, ext);
  if(!fv_usable_name(out))
    snprintf(out, size, "video (fixed).%s", ext);
}

static double seconds(const scan_t *sc, const int64_t t)
{
  return (double)t * (double)sc->use->timescale / 1e9;
}

static int64_t duration_of(const scan_t *sc)
{
  int64_t end = 0;
  unsigned int i;
  for(i = 0; i < sc->use->track_count; i++)
  {
    const track_t *t = &sc->use->track[i];
    int64_t e = t->latest_end != NONE ? t->latest_end : 0;
    if(t->latest != NONE)
    {
      const int64_t step = t->default_duration > 0 ? (int64_t)(t->default_duration / sc->use->timescale) : t->gap;
      if(t->latest + step > e)
        e = t->latest + step;
    }
    if(e > end)
      end = e;
  }
  return end;
}

static const char *track_kind(const unsigned int type)
{
  switch(type)
  {
    case 1: return "video";
    case 2: return "audio";
    case 17: return "subtitles";
    default: return "other";
  }
}

static cJSON *describe(const scan_t *sc, const char *format, const int64_t duration, const int borrowed)
{
  cJSON *d = cJSON_CreateObject();
  cJSON *tracks = cJSON_AddArrayToObject(d, "tracks");
  unsigned int i;
  cJSON_AddStringToObject(d, "format", format);
  cJSON_AddNumberToObject(d, "duration", seconds(sc, duration));
  if(sc->own->duration > 0 && !borrowed)
    cJSON_AddNumberToObject(d, "duration_before", seconds(sc, (int64_t)sc->own->duration));
  else
    cJSON_AddNullToObject(d, "duration_before");
  cJSON_AddStringToObject(d, "header", borrowed ? "borrowed" : "own");
  cJSON_AddNumberToObject(d, "clusters", (double)sc->keep_count);
  for(i = 0; i < sc->use->track_count; i++)
  {
    const track_t *t = &sc->use->track[i];
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "number", (double)t->number);
    cJSON_AddStringToObject(o, "type", track_kind(t->type));
    cJSON_AddStringToObject(o, "codec", t->codec);
    cJSON_AddNumberToObject(o, "blocks", (double)t->blocks);
    cJSON_AddItemToArray(tracks, o);
  }
  return d;
}

typedef struct
{
  uint32_t id;
  uint64_t pos;
} seek_t;

static void run(const cJSON *request)
{
  const char *file = text_param(request, "file");
  const char *destination = text_param(request, "destination");
  const char *reference = text_param(request, "reference");
  const char *name = text_param(request, "name");
  src_t in;
  src_t ref;
  head_t own;
  head_t lent;
  head_t *use = NULL;
  scan_t sc;
  int own_state;
  int64_t duration;
  int fine;
  const char *format;
  char error[512];
  char out_name[NAME_MAX_BYTES + 16];
  char path[4400];
  cJSON *details;
  cJSON *changes;
  mem_t front;
  mem_t cues;
  seek_t seeks[6];
  unsigned int seek_count = 0;
  uint64_t pos;
  uint64_t info_size;
  uint64_t segment_size;
  uint64_t total;
  unsigned char segment_head[12];
  unsigned char duration_bytes[11];
  size_t i;
  out_t out;
  int fd;
  int stopped = 0;
  double bits_source;
  uint64_t bits;

  memset(&in, 0, sizeof(in));
  memset(&ref, 0, sizeof(ref));
  memset(&own, 0, sizeof(own));
  memset(&lent, 0, sizeof(lent));
  memset(&sc, 0, sizeof(sc));
  memset(&front, 0, sizeof(front));
  memset(&cues, 0, sizeof(cues));
  memset(&out, 0, sizeof(out));

  /* Nothing here needs admin rights: the video is read, and the copy written, as the
     user. */
  if(drop_to_user(error, sizeof(error)) < 0)
  {
    fv_finished("failed", error, NULL);
    return;
  }
  if(fv_src_open(&in, file) < 0)
  {
    fv_finished("failed", "Salvor couldn't open the video file.", NULL);
    return;
  }
  if(in.size == 0)
  {
    fv_finished("failed", "This file is empty: there's nothing in it to fix.", NULL);
    goto done;
  }
  if(fv_looks_like_mp4(&in))
  {
    fix_mp4(&in, file, destination, reference, name);
    goto done;
  }
  own_state = parse_head(&in, &own, 0);
  if(own_state == HEAD_NONE && !has_clusters(&in))
  {
    fv_finished("failed", "This isn't an MKV or WebM video, or no part of one is left in it.", NULL);
    goto done;
  }
  if(own_state == HEAD_WHOLE)
    use = &own;
  else if(reference != NULL)
  {
    if(fv_src_open(&ref, reference) < 0)
    {
      fv_finished("failed", "Salvor couldn't open the working video. The drive it's on may have been unplugged.",
          fv_other_reference("unreadable", NULL));
      goto done;
    }
    if(parse_head(&ref, &lent, 1) != HEAD_WHOLE)
    {
      if(fv_looks_like_mp4(&ref))
        fv_finished("failed", "The working video is an MP4 or MOV video, not an MKV or WebM one like this video. "
            "Choose one made by the same camera or app.", fv_other_reference("other_format", NULL));
      else
        fv_finished("failed", "The working video's start is missing or damaged too, so it has none to lend. "
            "Choose one made by the same camera or app that plays from the beginning.",
            fv_other_reference("not_whole", NULL));
      goto done;
    }
    use = &lent;
  }
  else
  {
    details = cJSON_CreateObject();
    cJSON_AddStringToObject(details, "needs", "reference");
    fv_finished("failed", own_state == HEAD_NONE ?
        "The start of this video, which says what is in it, is missing. A working video from the same "
        "camera or app can lend its start." :
        "The start of this video, which says what is in it, is damaged. A working video from the same "
        "camera or app can lend its start.", details);
    goto done;
  }

  /* The check: every Cluster, from the end of the header to the end of the Segment. */
  sc.src = &in;
  sc.use = use;
  sc.own = &own;
  sc.start = own_state == HEAD_NONE ? 0 : own.first;
  sc.end = own.has_segment ? own.seg_end : in.size;
  sc.find_first = own_state != HEAD_WHOLE;
  sc.second = (int64_t)(1000000000u / use->timescale);
  if(sc.second < 1)
    sc.second = 1;
  sc.last_cluster = sc.latest = sc.last_cue = NONE;
  for(i = 0; i < use->track_count && sc.cue_track == 0; i++)
    if(use->track[i].type == 1)
    {
      sc.cue_track = use->track[i].number;
      sc.cue_video = 1;
    }
  for(i = 0; i < use->track_count && sc.cue_track == 0; i++)
    if(use->track[i].type == 2)
      sc.cue_track = use->track[i].number;
  if(sc.cue_track == 0)
    sc.cue_track = use->track[0].number;
  sc.pr.phase = "checking";
  sc.pr.total = in.size;
  sc.pr.start = time(NULL);
  fv_send_progress(&sc.pr, 1);
  walk(&sc);
  if(fv_stopping())
  {
    fv_finished("stopped", "Stopped. Nothing was written.", NULL);
    goto done;
  }
  if(sc.no_memory)
  {
    fv_finished("failed", "Salvor ran out of memory while checking the video.", NULL);
    goto done;
  }
  if(in.error)
  {
    fv_finished("failed", "Salvor couldn't read all of the video file. The drive it's on may be failing: copy "
        "the file to another drive and try again.", NULL);
    goto done;
  }
  if(sc.keep_count == 0)
  {
    /* A working video recorded another way: the app offers to choose another. */
    details = use == &lent ? fv_other_reference(NULL, pick_ext(file, use)) : NULL;
    fv_finished("failed", use == &lent ?
        "None of this video matches the working video. Choose another made by the same camera or app, "
        "with the same settings." :
        "Salvor found no part of this video that can be played.", details);
    goto done;
  }
  duration = duration_of(&sc);
  format = pick_ext(file, use);
  details = describe(&sc, format, duration, use == &lent);
  {
    const double before = own.duration;
    const int duration_ok = before > 0 && (double)duration - before <= (double)sc.second &&
      before - (double)duration <= (double)sc.second;
    fine = use == &own && own.cues && duration_ok && !sc.cut && !sc.rewrote && sc.skip_count == 0 &&
      sc.damaged_count == 0;
    changes = cJSON_AddArrayToObject(details, "changes");
    if(use == &lent)
      cJSON_AddItemToArray(changes, cJSON_CreateString("header"));
    if(!duration_ok)
      cJSON_AddItemToArray(changes, cJSON_CreateString("duration"));
    if(!own.cues)
      cJSON_AddItemToArray(changes, cJSON_CreateString("index"));
    if(sc.rewrote || !own.seg_whole)
      cJSON_AddItemToArray(changes, cJSON_CreateString("sizes"));
    if(sc.cut)
      cJSON_AddItemToArray(changes, cJSON_CreateString("cut"));
    if(sc.skip_count > 0)
      cJSON_AddItemToArray(changes, cJSON_CreateString("skipped"));
    if(sc.damaged_count > 0)
      cJSON_AddItemToArray(changes, cJSON_CreateString("damaged"));
  }
  if(sc.cut)
  {
    cJSON *cut = cJSON_AddObjectToObject(details, "cut");
    cJSON_AddNumberToObject(cut, "after", seconds(&sc, duration));
    cJSON_AddNumberToObject(cut, "bytes", (double)sc.cut_bytes);
  }
  {
    cJSON *skipped = cJSON_AddArrayToObject(details, "skipped");
    cJSON *damaged = cJSON_AddArrayToObject(details, "damaged");
    for(i = 0; i < sc.skip_count; i++)
    {
      cJSON *o = cJSON_CreateObject();
      if(sc.skips[i].before != NONE)
        cJSON_AddNumberToObject(o, "from", seconds(&sc, sc.skips[i].before));
      else
        cJSON_AddNullToObject(o, "from");
      cJSON_AddNumberToObject(o, "to", seconds(&sc, sc.skips[i].after));
      cJSON_AddNumberToObject(o, "bytes", (double)(sc.skips[i].to - sc.skips[i].from));
      cJSON_AddItemToArray(skipped, o);
    }
    for(i = 0; i < sc.damaged_count; i++)
      cJSON_AddItemToArray(damaged, cJSON_CreateNumber(seconds(&sc, sc.damaged[i])));
  }
  cJSON_AddBoolToObject(details, "fine", fine);
  if(fine)
  {
    log_info("Fix a video: %s plays as it is (%.1f s, %u Clusters)\n", file, seconds(&sc, duration),
        (unsigned int)sc.keep_count);
    fv_finished("completed", NULL, details);
    goto done;
  }

  /* The copy: the EBML header, then a Segment of known size holding a SeekHead, Info
     with the Duration, Tracks, the video's own Chapters, Attachments and Tags, every
     Cluster kept, and the new index. Every place is known before a byte is written. */
  info_size = use->info_kept_len + 11;
  seeks[seek_count++].id = ID_INFO;
  seeks[seek_count++].id = ID_TRACKS;
  if(own.chapters.len > 0)
    seeks[seek_count++].id = ID_CHAPTERS;
  if(own.attachments.len > 0)
    seeks[seek_count++].id = ID_ATTACHMENTS;
  if(own.tags.len > 0)
    seeks[seek_count++].id = ID_TAGS;
  seeks[seek_count++].id = ID_CUES;
  /* Each Seek: SeekID (4 bytes) and SeekPosition (8 bytes, so the size is fixed). */
  pos = 4 + 1 + seek_count * 21u;
  for(i = 0; i < seek_count; i++)
  {
    seeks[i].pos = pos;
    switch(seeks[i].id)
    {
      case ID_INFO: pos += id_len(ID_INFO) + size_len(info_size) + info_size; break;
      case ID_TRACKS: pos += use->tracks.len; break;
      case ID_CHAPTERS: pos += own.chapters.len; break;
      case ID_ATTACHMENTS: pos += own.attachments.len; break;
      case ID_TAGS: pos += own.tags.len; break;
      default: break;
    }
    if(seeks[i].id == ID_CUES)
      seeks[i].pos = 0;   /* after the Clusters */
  }
  for(i = 0; i < sc.keep_count; i++)
  {
    keep_t *k = &sc.keeps[i];
    k->out_at = pos;
    pos += k->rewrite ? 4 + 8 + k->len : k->len;
  }
  seeks[seek_count - 1].pos = pos;
  {
    mem_t points;
    memset(&points, 0, sizeof(points));
    for(i = 0; i < sc.cue_count; i++)
    {
      const cue_t *q = &sc.cues[i];
      const keep_t *k = &sc.keeps[q->cluster];
      const uint64_t relative = q->offset - (k->rewrite ? k->from : k->data);
      const uint64_t positions = uint_element_len(ID_CUETRACK, q->track) +
        uint_element_len(ID_CUECLUSTERPOSITION, k->out_at) + uint_element_len(ID_CUERELATIVEPOSITION, relative);
      const uint64_t time = q->time > 0 ? (uint64_t)q->time : 0;
      mem_head(&points, ID_CUEPOINT, uint_element_len(ID_CUETIME, time) + id_len(ID_CUETRACKPOSITIONS) +
          size_len(positions) + positions);
      mem_uint(&points, ID_CUETIME, time);
      mem_head(&points, ID_CUETRACKPOSITIONS, positions);
      mem_uint(&points, ID_CUETRACK, q->track);
      mem_uint(&points, ID_CUECLUSTERPOSITION, k->out_at);
      mem_uint(&points, ID_CUERELATIVEPOSITION, relative);
    }
    if(points.n > 0)
    {
      mem_head(&cues, ID_CUES, points.n);
      fv_mem_put(&cues, points.p, points.n);
    }
    if(points.failed)
      cues.failed = 1;
    free(points.p);
  }
  if(cues.n == 0)
    seek_count--;     /* no index after all: a video without keyframes in its first track */
  segment_size = pos + cues.n;
  /* The SeekHead keeps its size when an entry goes: what it loses becomes a Void. */
  mem_head(&front, ID_SEEKHEAD, seek_count * 21u);
  for(i = 0; i < seek_count; i++)
  {
    unsigned char b[21];
    b[0] = 0x4D; b[1] = 0xBB; b[2] = 0x80 | 18;
    b[3] = 0x53; b[4] = 0xAB; b[5] = 0x84;
    put_be(b + 6, seeks[i].id, 4);
    b[10] = 0x53; b[11] = 0xAC; b[12] = 0x88;
    put_be(b + 13, seeks[i].pos, 8);
    fv_mem_put(&front, b, sizeof(b));
  }
  if(cues.n == 0)
  {
    /* A Void of 21 bytes: its ID, an 8-byte size, 12 bytes of nothing. */
    unsigned char v[21];
    memset(v, 0, sizeof(v));
    v[0] = ID_VOID;
    v[1] = 0x01;
    put_be(v + 2, 12, 7);
    fv_mem_put(&front, v, sizeof(v));
  }
  mem_head(&front, ID_INFO, info_size);
  fv_mem_put(&front, use->info_kept, use->info_kept_len);
  bits_source = (double)duration;
  memcpy(&bits, &bits_source, 8);
  duration_bytes[0] = 0x44;
  duration_bytes[1] = 0x89;
  duration_bytes[2] = 0x88;
  put_be(duration_bytes + 3, bits, 8);
  fv_mem_put(&front, duration_bytes, sizeof(duration_bytes));
  if(front.failed || cues.failed)
  {
    cJSON_Delete(details);
    fv_finished("failed", "Salvor ran out of memory while making the fixed copy.", NULL);
    goto done;
  }
  put_be(segment_head, ID_SEGMENT, 4);
  segment_head[4] = 0x01;
  put_be(segment_head + 5, segment_size, 7);
  total = use->ebml.len + sizeof(segment_head) + segment_size;

  if(name == NULL)
    fv_default_name(file, format, out_name, sizeof(out_name));
  else
    snprintf(out_name, sizeof(out_name), "%s", name);
  fd = fv_create_unique(destination, out_name, path, sizeof(path));
  if(fd < 0)
  {
    snprintf(error, sizeof(error), "Salvor couldn't make the fixed copy in that folder: %s.", strerror(errno));
    cJSON_Delete(details);
    fv_finished("failed", error, NULL);
    goto done;
  }
  if((out.buf = malloc(OUT_BUFFER)) == NULL)
  {
    close(fd);
    platform_remove_file(path);
    cJSON_Delete(details);
    fv_finished("failed", "Salvor ran out of memory while making the fixed copy.", NULL);
    goto done;
  }
  out.fd = fd;
  sc.pr.phase = "writing";
  sc.pr.done = 0;
  sc.pr.total = total;
  out.pr = &sc.pr;
  fv_send_progress(&sc.pr, 1);
  if(fv_out_copy(&out, use->ebml.src, use->ebml.at, use->ebml.len) < 0)
    stopped = 1;
  fv_out_put(&out, segment_head, sizeof(segment_head));
  fv_out_put(&out, front.p, front.n);
  if(!stopped && fv_out_copy(&out, use->tracks.src, use->tracks.at, use->tracks.len) < 0)
    stopped = 1;
  if(!stopped && own.chapters.len > 0 && fv_out_copy(&out, own.chapters.src, own.chapters.at, own.chapters.len) < 0)
    stopped = 1;
  if(!stopped && own.attachments.len > 0 &&
      fv_out_copy(&out, own.attachments.src, own.attachments.at, own.attachments.len) < 0)
    stopped = 1;
  if(!stopped && own.tags.len > 0 && fv_out_copy(&out, own.tags.src, own.tags.at, own.tags.len) < 0)
    stopped = 1;
  for(i = 0; i < sc.keep_count && !stopped && out.error == 0; i++)
  {
    const keep_t *k = &sc.keeps[i];
    if(k->rewrite)
    {
      unsigned char b[12];
      put_be(b, ID_CLUSTER, 4);
      b[4] = 0x01;
      put_be(b + 5, k->len, 7);
      fv_out_put(&out, b, sizeof(b));
    }
    if(fv_out_copy(&out, &in, k->from, k->len) < 0)
      stopped = 1;
  }
  if(!stopped)
    fv_out_put(&out, cues.p, cues.n);
  if(!stopped)
    fv_out_flush(&out);
  if(close(fd) != 0 && out.error == 0 && !stopped)
    out.error = errno != 0 ? errno : EIO;
  if(stopped || out.error != 0)
  {
    platform_remove_file(path);
    cJSON_Delete(details);
    if(fv_stopping())
      fv_finished("stopped", "Stopped. The fixed copy wasn't kept.", NULL);
    else if(out.error == ENOSPC)
      fv_finished("failed", "The drive you're saving to is full. The fixed copy wasn't kept.", NULL);
    else if(out.error != 0)
    {
      snprintf(error, sizeof(error), "Salvor couldn't write the fixed copy: %s. It wasn't kept.", strerror(out.error));
      fv_finished("failed", error, NULL);
    }
    else
      fv_finished("failed", "Salvor couldn't read all of the video file. The drive it's on may be failing: copy "
          "the file to another drive and try again.", NULL);
    goto done;
  }
  cJSON_AddStringToObject(details, "path", path);
  cJSON_AddStringToObject(details, "name", fv_base_name(path));
  cJSON_AddNumberToObject(details, "size", (double)total);
  cJSON_AddNumberToObject(details, "index", (double)sc.cue_count);
  log_info("Fix a video: %s -> %s, %.1f s, %u Clusters, %u index points, %u passed over%s\n", file, path,
      seconds(&sc, duration), (unsigned int)sc.keep_count, (unsigned int)sc.cue_count,
      (unsigned int)sc.skip_count, sc.cut ? ", cut at the end" : "");
  fv_finished("completed", NULL, details);

done:
  free(out.buf);
  free(front.p);
  free(cues.p);
  free(sc.keeps);
  free(sc.cues);
  free(sc.skips);
  free(sc.damaged);
  free(sc.blocks);
  free(own.info_kept);
  free(lent.info_kept);
  fv_src_close(&in);
  fv_src_close(&ref);
}

int fix_video_worker(void)
{
  char *line;
  cJSON *request;
  const char *error = NULL;
  int control_fd = -1;
  static salvor_thread_t *volatile watcher;   /* runs until the worker ends */
  memset(&worker, 0, sizeof(worker));
  worker_detach();
  if(proto_open_worker(&worker, &control_fd) < 0 || (control = line_reader_new(control_fd)) == NULL)
    return 3;
  worker.greeted = 1;
  hooks_install(&worker);
  line = line_reader_next(control);
  request = line != NULL ? cJSON_Parse(line) : NULL;
  free(line);
  if(!cJSON_IsObject(request) || fix_video_check(request, &error) < 0)
  {
    fv_finished("failed", error != NULL ? error : "The video to fix didn't arrive.", NULL);
    cJSON_Delete(request);
    return 1;
  }
  watcher = thread_start(watch_for_stop, NULL);
  if(watcher == NULL)
  {
    fv_finished("failed", "Salvor couldn't start fixing the video.", NULL);
    cJSON_Delete(request);
    return 1;
  }
  run(request);
  cJSON_Delete(request);
  return 0;
}
