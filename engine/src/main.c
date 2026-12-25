/*
 * salvor-engine — entry point.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 *   salvor-engine serve [--log FILE]
 *       answers the GUI's JSON Lines requests on stdin/stdout (docs/protocol.md)
 *   salvor-engine serve --pipe NAME --gui-pid PID --token TOKEN [--log FILE]
 *       the same over a named pipe: the elevated broker on Windows
 *   salvor-engine job deep-scan  a worker the engine starts for a deep scan; it
 *                                talks to the engine, never to a person
 *   salvor-engine job recover-found  the same for saving files a deep scan listed
 *   salvor-engine job fix-video      the same for fixing a video file
 *   salvor-engine job list-dir   the same for listing one folder of a partition
 *   salvor-engine job copy-files  the same for copying files out of a partition
 *   salvor-engine job ntfs-deleted  the same for finding an NTFS partition's deleted files
 *   salvor-engine job file-list  the same for saving a list of every file on a partition
 *   salvor-engine job search-partitions  the same for TestDisk's Quick or Deeper Search
 *   salvor-engine job check-partitions   the same for reading and checking a partition list
 *   salvor-engine job stage-partitions   the same for making a new table on a staging disk
 *   salvor-engine job add-partition      the same for a partition added by hand
 *   salvor-engine job look-at-offset     the same for a partition at a place given by hand
 *   salvor-engine job save-partitions    the same for adding a list to a backup.log
 *   salvor-engine job load-partitions    the same for reading the lists in a backup.log
 *   salvor-engine job commit     the same for writing reviewed changes to a drive (the
 *                                only writer), with a backup first
 *   salvor-engine job undo       the same for putting a backup's old bytes back
 *   salvor-engine fidentify [--check] [--time] [--json] [+ext] [folder|file]...
 *                                PhotoRec's fidentify: what each file is, by what's
 *                                inside it (--json: a JSON object per file)
 *   salvor-engine --version      versions of the engine, core and libraries
 *   salvor-engine --list-disks   one JSON object per line for each disk the
 *                                core can open read-only
 */
#ifdef HAVE_CONFIG_H
#include <config.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "types.h"
#include "common.h"
#include "hdaccess.h"
#include "fnctdsk.h"
#include "misc.h"
#include "ewf.h"
#include "dir.h"
#include "filegen.h"
#include "ext2_dir.h"
#include "ntfs_dir.h"
#include "file_jpg.h"
#include "file_gz.h"
#include "protocol.h"
#include "hooks.h"
#include "deepscan.h"
#include "found.h"
#include "fixvideo.h"
#include "files.h"
#include "commit.h"
#include "partitions.h"
#include "repair.h"
#include "image.h"
#include "serve.h"
#include "rebuild.h"

/* PhotoRec's and TestDisk's stop flag. Upstream defines it beside main() in phmain.c
   and testdisk.c; the engine builds those with NEED_TO_STOP_DEFINED_ELSEWHERE, for
   salvor-engine testdisk and photorec, and defines it here once. */
int need_to_stop = 0;

static void json_string(FILE *out, const char *s)
{
  if(s == NULL)
  {
    fputs("null", out);
    return;
  }
  fputc('"', out);
  for(; *s != '\0'; s++)
  {
    const unsigned char c = (unsigned char)*s;
    switch(c)
    {
      case '"':  fputs("\\\"", out); break;
      case '\\': fputs("\\\\", out); break;
      case '\n': fputs("\\n", out); break;
      case '\r': fputs("\\r", out); break;
      case '\t': fputs("\\t", out); break;
      default:
        if(c < 0x20)
          fprintf(out, "\\u%04x", c);
        else
          fputc(c, out);
    }
  }
  fputc('"', out);
}

static int print_version(void)
{
  printf("salvor-engine %s\n", SALVOR_VERSION);
  printf("TestDisk/PhotoRec core %s, %s\n", VERSION, TESTDISKDATE);
  printf("ext2fs %s, ntfs %s, ewf %s, jpeg %s, zlib %s, archive %s\n",
      td_ext2fs_version(), td_ntfs_version(), td_ewf_version(),
      td_jpeg_version(), td_zlib_version(), rebuild_rar_library());
  printf("%s, %s\n", get_os(), get_compiler());
  return 0;
}

static int list_disks(void)
{
  const int verbose = 0;
  const int testdisk_mode = TESTDISK_O_RDONLY | TESTDISK_O_READAHEAD_8K;
  list_disk_t *list_disk = hd_parse(NULL, verbose, testdisk_mode);
  const list_disk_t *element;
  hd_update_all_geometry(list_disk, verbose);
  for(element = list_disk; element != NULL; element = element->next)
  {
    disk_t *disk = element->disk;
    fputs("{\"device\":", stdout);
    json_string(stdout, disk->device);
    fputs(",\"description\":", stdout);
    json_string(stdout, disk->description(disk));
    fputs(",\"model\":", stdout);
    json_string(stdout, disk->model);
    fputs(",\"serial\":", stdout);
    json_string(stdout, disk->serial_no);
    printf(",\"size\":%llu,\"sector_size\":%u}\n",
        (unsigned long long)disk->disk_size, disk->sector_size);
  }
  delete_list_disk(list_disk);
  return 0;
}

static int usage(const char *argv0)
{
  fprintf(stderr,
      "usage: %s serve [--log FILE]\n"
      "       %s serve --pipe NAME --gui-pid PID --token TOKEN [--log FILE]   (Windows)\n"
      "       %s fidentify [--check] [--time] [--json] [+ext] [folder|file]...\n"
      "       %s testdisk [TestDisk's options: /list, /log, /cmd DEVICE COMMANDS, ...]\n"
      "       %s photorec [PhotoRec's options: /log, /d FOLDER, /cmd DEVICE COMMANDS, ...]\n"
      "       %s --version | --list-disks\n", argv0, argv0, argv0, argv0, argv0, argv0);
  return 2;
}

static int run_serve(int argc, char **argv)
{
  proto_t p;
  const char *log_path = NULL;
  const char *pipe_name = NULL;
  unsigned long gui_pid = 0;
  int i;
  memset(&p, 0, sizeof(p));
  for(i = 2; i < argc; i++)
  {
    if(strcmp(argv[i], "--log") == 0 && i + 1 < argc)
      log_path = argv[++i];
    else if(strcmp(argv[i], "--pipe") == 0 && i + 1 < argc)
      pipe_name = argv[++i];
    else if(strcmp(argv[i], "--gui-pid") == 0 && i + 1 < argc)
      gui_pid = strtoul(argv[++i], NULL, 10);
    else if(strcmp(argv[i], "--token") == 0 && i + 1 < argc)
      p.token = argv[++i];
    else
      return usage(argv[0]);
  }
  if(pipe_name != NULL)
  {
#ifdef _WIN32
    if(gui_pid == 0 || p.token == NULL || proto_open_pipe(&p, pipe_name, gui_pid, log_path) < 0)
      return 3;
#else
    (void)gui_pid;
    return usage(argv[0]);
#endif
  }
  else if(proto_open_stdio(&p, log_path) < 0)
    return 3;
  return serve(&p);
}

/* Upstream's fidentify.c, testdisk.c and phmain.c, built with their main() renamed
   (engine/CMakeLists.txt): TestDisk's, PhotoRec's and fidentify's own command lines. */
int fidentify_main(int argc, char **argv);
int testdisk_main(int argc, char **argv);
int photorec_main(int argc, char **argv);

int main(int argc, char **argv)
{
  const char *argv0 = argc > 0 ? argv[0] : "salvor-engine";
  if(argc >= 2 && strcmp(argv[1], "serve") == 0)
    return run_serve(argc, argv);
  /* Log lines say which program made them: PhotoRec's go to photorec.log, TestDisk's to
     testdisk.log (the app keeps it), Fix a video file's are Salvor's own. */
  if(argc == 3 && strcmp(argv[1], "job") == 0 && strcmp(argv[2], "deep-scan") == 0)
  {
    hooks_set_tool("photorec");
    return deep_scan_worker();
  }
  if(argc == 3 && strcmp(argv[1], "job") == 0 && strcmp(argv[2], "recover-found") == 0)
  {
    hooks_set_tool("photorec");
    return recover_found_worker();
  }
  if(argc == 3 && strcmp(argv[1], "job") == 0 && strcmp(argv[2], "fix-video") == 0)
  {
    hooks_set_tool("salvor");
    return fix_video_worker();
  }
  if(argc == 3 && strcmp(argv[1], "job") == 0 && strcmp(argv[2], "list-dir") == 0)
    return files_list_worker();
  if(argc == 3 && strcmp(argv[1], "job") == 0 && strcmp(argv[2], "copy-files") == 0)
    return files_copy_worker();
  if(argc == 3 && strcmp(argv[1], "job") == 0 && strcmp(argv[2], "ntfs-deleted") == 0)
    return files_ntfs_deleted_worker();
  if(argc == 3 && strcmp(argv[1], "job") == 0 && strcmp(argv[2], "file-list") == 0)
    return files_save_list_worker();
  if(argc == 3 && strcmp(argv[1], "job") == 0 && strcmp(argv[2], "search-partitions") == 0)
    return partitions_search_worker();
  if(argc == 3 && strcmp(argv[1], "job") == 0 && strcmp(argv[2], "add-partition") == 0)
    return partitions_add_worker();
  if(argc == 3 && strcmp(argv[1], "job") == 0 && strcmp(argv[2], "look-at-offset") == 0)
    return partitions_offset_worker();
  if(argc == 3 && strcmp(argv[1], "job") == 0 && strcmp(argv[2], "save-partitions") == 0)
    return partitions_save_worker();
  if(argc == 3 && strcmp(argv[1], "job") == 0 && strcmp(argv[2], "load-partitions") == 0)
    return partitions_load_worker();
  if(argc == 3 && strcmp(argv[1], "job") == 0 && strcmp(argv[2], "check-partitions") == 0)
    return partitions_check_worker();
  if(argc == 3 && strcmp(argv[1], "job") == 0 && strcmp(argv[2], "stage-partitions") == 0)
    return partitions_stage_worker();
  if(argc == 3 && strcmp(argv[1], "job") == 0 && strcmp(argv[2], "check-boot") == 0)
    return repair_check_boot_worker();
  if(argc == 3 && strcmp(argv[1], "job") == 0 && strcmp(argv[2], "stage-repair") == 0)
    return repair_stage_worker();
  if(argc == 3 && strcmp(argv[1], "job") == 0 && strcmp(argv[2], "create-image") == 0)
    return image_create_worker();
  if(argc == 3 && strcmp(argv[1], "job") == 0 && strcmp(argv[2], "ext-superblocks") == 0)
    return repair_superblocks_worker();
  if(argc == 3 && strcmp(argv[1], "job") == 0 && strcmp(argv[2], "commit") == 0)
    return commit_worker();
  if(argc == 3 && strcmp(argv[1], "job") == 0 && strcmp(argv[2], "undo") == 0)
    return undo_worker();
  if(argc >= 2 && strcmp(argv[1], "fidentify") == 0)
  {
    /* Each line as soon as it's known: the app shows them as they come. (--json
       flushes each line itself; Windows has no line buffering.) */
#ifndef _WIN32
    setvbuf(stdout, NULL, _IOLBF, 0);
#endif
    return fidentify_main(argc - 1, argv + 1);
  }
  /* TestDisk's and PhotoRec's command lines, as built without a terminal interface:
     /list, /cmd <device> <commands>, /log, ... Questions are answered as TestDisk does
     without one (noconfirm where its commands take it); no hooks are set. */
  if(argc >= 2 && strcmp(argv[1], "testdisk") == 0)
    return testdisk_main(argc - 1, argv + 1);
  if(argc >= 2 && strcmp(argv[1], "photorec") == 0)
    return photorec_main(argc - 1, argv + 1);
  if(argc == 2 && strcmp(argv[1], "--version") == 0)
    return print_version();
  if(argc == 2 && strcmp(argv[1], "--list-disks") == 0)
    return list_disks();
  return usage(argv0);
}
