/*
 * salvor-engine — Rebuild fragmented files: one read of the space for every format.
 *
 * Matroska's catalogue reads the space (rebuild.c); the other formats watch that read
 * and catalogue what they need from the same chunks, then each joins its own files.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define _FILE_OFFSET_BITS 64
#include <stdint.h>
#include <string.h>
#include "rebuild_int.h"

typedef struct
{
  jpeg_ctx_t *jpeg;
  zip_ctx_t *zip;
  pdf_ctx_t *pdf;
  movie_ctx_t *movie;
  chain_ctx_t *chain;
  sqlite_ctx_t *sqlite;
  sevenz_ctx_t *sevenz;
  rar_ctx_t *rar;
} watchers_t;

static void watch_chunk(void *ctx, const unsigned char *p, const size_t n, const uint64_t offset, const uint64_t range_end)
{
  watchers_t *w = (watchers_t *)ctx;
  if(w->jpeg != NULL)
    jpeg_chunk(w->jpeg, p, n, offset, range_end);
  if(w->zip != NULL)
    zip_chunk(w->zip, p, n, offset, range_end);
  if(w->pdf != NULL)
    pdf_chunk(w->pdf, p, n, offset, range_end);
  if(w->movie != NULL)
    movie_chunk(w->movie, p, n, offset, range_end);
  if(w->chain != NULL)
    chain_chunk(w->chain, p, n, offset, range_end);
  if(w->sqlite != NULL)
    sqlite_chunk(w->sqlite, p, n, offset, range_end);
  if(w->sevenz != NULL)
    sevenz_chunk(w->sevenz, p, n, offset, range_end);
  if(w->rar != NULL)
    rar_chunk(w->rar, p, n, offset, range_end);
}

int rebuild_files(rebuild_read_t read, void *source, uint64_t source_size,
    const rebuild_range_t *ranges, unsigned int range_count, unsigned int block, uint64_t origin,
    const unsigned int piece_block, const uint64_t piece_origin,
    const char *const *references, const unsigned int formats, const rebuild_out_t *out,
    rebuild_results_t *results)
{
  const reader_t disk = { read, source, source_size };
  const unsigned int pblock = piece_block > 0 ? piece_block : (block > 0 ? block : 512);
  const uint64_t porigin = piece_block > 0 ? piece_origin : origin;
  watchers_t w = { NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL };
  const unsigned int chains = formats & (REBUILD_PNG | REBUILD_OGG | REBUILD_FLAC | REBUILD_MP3 | REBUILD_TS | REBUILD_M2TS);
  const unsigned int sound = REBUILD_OGG | REBUILD_FLAC | REBUILD_MP3;
  const unsigned int recording = REBUILD_TS | REBUILD_M2TS;
  rebuild_watch_t watch;
  int result;
  memset(results, 0, sizeof(*results));
  if(block == 0)
    block = 512;
  if(formats & REBUILD_JPEG)
  {
    w.jpeg = jpeg_new(&disk, ranges, range_count, pblock, porigin);
    if(w.jpeg == NULL)
      results->photos.out_of_memory = 1;
  }
  if(formats & (REBUILD_ZIP | REBUILD_GZIP))
  {
    w.zip = zip_new(&disk, ranges, range_count, pblock, porigin, formats & (REBUILD_ZIP | REBUILD_GZIP));
    if(w.zip == NULL)
    {
      results->documents.out_of_memory = (formats & REBUILD_ZIP) != 0;
      results->archives.out_of_memory = (formats & REBUILD_GZIP) != 0;
    }
  }
  if(formats & REBUILD_PDF)
  {
    w.pdf = pdf_new(&disk, ranges, range_count, pblock, porigin);
    if(w.pdf == NULL)
      results->pdfs.out_of_memory = 1;
  }
  if(formats & (REBUILD_MP4 | REBUILD_AVI))
  {
    w.movie = movie_new(&disk, ranges, range_count, pblock, porigin, formats & (REBUILD_MP4 | REBUILD_AVI));
    if(w.movie == NULL)
      results->movies.out_of_memory = 1;
  }
  if(chains != 0)
  {
    w.chain = chain_new(&disk, ranges, range_count, pblock, porigin, chains);
    if(w.chain == NULL)
    {
      results->pngs.out_of_memory = (chains & REBUILD_PNG) != 0;
      results->sounds.out_of_memory = (chains & sound) != 0;
      results->recordings.out_of_memory = (chains & recording) != 0;
    }
  }
  if(formats & REBUILD_SQLITE)
  {
    w.sqlite = sqlite_new(&disk, ranges, range_count, pblock, porigin);
    if(w.sqlite == NULL)
      results->databases.out_of_memory = 1;
  }
  if(formats & REBUILD_7Z)
  {
    w.sevenz = sevenz_new(&disk, ranges, range_count, pblock, porigin);
    if(w.sevenz == NULL)
      results->sevenz.out_of_memory = 1;
  }
  if(formats & REBUILD_RAR)
  {
    w.rar = rar_new(&disk, ranges, range_count, pblock, porigin);
    if(w.rar == NULL)
      results->rars.out_of_memory = 1;
  }
  watch.chunk = watch_chunk;
  watch.ctx = &w;
  result = rebuild_matroska_with(read, source, source_size, ranges, range_count, block, origin, references,
      (formats & REBUILD_MATROSKA) != 0,
      w.jpeg != NULL || w.zip != NULL || w.pdf != NULL || w.movie != NULL || w.chain != NULL || w.sqlite != NULL
      || w.sevenz != NULL || w.rar != NULL ? &watch : NULL, out,
      &results->videos);
  if(w.jpeg != NULL)
  {
    if(jpeg_no_memory(w.jpeg))
      results->photos.out_of_memory = 1;
    else if(results->videos.stopped)
      results->photos.stopped = 1;
    else if(jpeg_finish(w.jpeg, out, &results->photos) < 0)
      results->photos.out_of_memory = 1;
    jpeg_free(w.jpeg);
  }
  if(w.zip != NULL)
  {
    const int zip = (formats & REBUILD_ZIP) != 0;
    const int gzip = (formats & REBUILD_GZIP) != 0;
    if(zip_no_memory(w.zip))
    {
      results->documents.out_of_memory = zip;
      results->archives.out_of_memory = gzip;
    }
    else if(results->videos.stopped || results->photos.stopped)
    {
      results->documents.stopped = zip;
      results->archives.stopped = gzip;
    }
    else if(zip_finish(w.zip, out, &results->documents, &results->archives) < 0)
    {
      results->documents.out_of_memory = zip;
      results->archives.out_of_memory = gzip;
    }
    zip_free(w.zip);
  }
  if(w.pdf != NULL)
  {
    if(pdf_no_memory(w.pdf))
      results->pdfs.out_of_memory = 1;
    else if(results->videos.stopped || results->photos.stopped || results->documents.stopped)
      results->pdfs.stopped = 1;
    else if(pdf_finish(w.pdf, out, &results->pdfs) < 0)
      results->pdfs.out_of_memory = 1;
    pdf_free(w.pdf);
  }
  if(w.movie != NULL)
  {
    if(movie_no_memory(w.movie))
      results->movies.out_of_memory = 1;
    else if(results->videos.stopped || results->photos.stopped || results->documents.stopped || results->pdfs.stopped)
      results->movies.stopped = 1;
    else if(movie_finish(w.movie, out, &results->movies) < 0)
      results->movies.out_of_memory = 1;
    movie_free(w.movie);
  }
  if(w.chain != NULL)
  {
    const int stopped = results->videos.stopped || results->photos.stopped || results->documents.stopped
      || results->pdfs.stopped || results->movies.stopped;
    if(chain_no_memory(w.chain))
    {
      results->pngs.out_of_memory = (chains & REBUILD_PNG) != 0;
      results->sounds.out_of_memory = (chains & sound) != 0;
      results->recordings.out_of_memory = (chains & recording) != 0;
    }
    else if(stopped)
    {
      results->pngs.stopped = 1;
      results->sounds.stopped = 1;
      results->recordings.stopped = 1;
    }
    else if(chain_finish(w.chain, out, &results->pngs, &results->sounds, &results->recordings) < 0)
    {
      results->pngs.out_of_memory = (chains & REBUILD_PNG) != 0;
      results->sounds.out_of_memory = (chains & sound) != 0;
      results->recordings.out_of_memory = (chains & recording) != 0;
    }
    chain_free(w.chain);
  }
  if(w.sqlite != NULL)
  {
    const int stopped = results->videos.stopped || results->photos.stopped || results->documents.stopped
      || results->pdfs.stopped || results->movies.stopped || results->pngs.stopped || results->sounds.stopped
      || results->recordings.stopped || results->archives.stopped;
    if(sqlite_no_memory(w.sqlite))
      results->databases.out_of_memory = 1;
    else if(stopped)
      results->databases.stopped = 1;
    else if(sqlite_finish(w.sqlite, out, &results->databases) < 0)
      results->databases.out_of_memory = 1;
    sqlite_free(w.sqlite);
  }
  if(w.sevenz != NULL)
  {
    const int stopped = results->videos.stopped || results->photos.stopped || results->documents.stopped
      || results->pdfs.stopped || results->movies.stopped || results->pngs.stopped || results->sounds.stopped
      || results->recordings.stopped || results->archives.stopped || results->databases.stopped;
    if(sevenz_no_memory(w.sevenz))
      results->sevenz.out_of_memory = 1;
    else if(stopped)
      results->sevenz.stopped = 1;
    else if(sevenz_finish(w.sevenz, out, &results->sevenz) < 0)
      results->sevenz.out_of_memory = 1;
    sevenz_free(w.sevenz);
  }
  if(w.rar != NULL)
  {
    const int stopped = results->videos.stopped || results->photos.stopped || results->documents.stopped
      || results->pdfs.stopped || results->movies.stopped || results->pngs.stopped || results->sounds.stopped
      || results->recordings.stopped || results->archives.stopped || results->databases.stopped
      || results->sevenz.stopped;
    if(rar_no_memory(w.rar))
      results->rars.out_of_memory = 1;
    else if(stopped)
      results->rars.stopped = 1;
    else if(rar_finish(w.rar, out, &results->rars) < 0)
      results->rars.out_of_memory = 1;
    rar_free(w.rar);
  }
  return result;
}
