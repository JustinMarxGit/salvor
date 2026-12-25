/*
 * salvor-engine — the request loop behind `salvor-engine serve` (docs/protocol.md).
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifdef HAVE_CONFIG_H
#include <config.h>
#endif
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "types.h"
#include "common.h"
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
#include "platform.h"
#include "sources.h"
#include "files.h"
#include "deepscan.h"
#include "found.h"
#include "fixvideo.h"
#include "jobs.h"
#include "commit.h"
#include "partitions.h"
#include "repair.h"
#include "image.h"
#include "disktools.h"
#include "rebuild.h"
#include "serve.h"

static cJSON *hello_result(void)
{
  cJSON *result = cJSON_CreateObject();
  cJSON *core = NULL;
  cJSON *libraries = NULL;
  cJSON_AddNumberToObject(result, "protocol", SALVOR_PROTOCOL);
  cJSON_AddStringToObject(result, "build_id", SALVOR_BUILD_ID);
  cJSON_AddStringToObject(result, "version", SALVOR_VERSION);
  core = cJSON_AddObjectToObject(result, "core");
  cJSON_AddStringToObject(core, "version", VERSION);
  cJSON_AddStringToObject(core, "date", TESTDISKDATE);
  libraries = cJSON_AddObjectToObject(result, "libraries");
  cJSON_AddStringToObject(libraries, "ext2fs", td_ext2fs_version());
  cJSON_AddStringToObject(libraries, "ntfs", td_ntfs_version());
  cJSON_AddStringToObject(libraries, "ewf", td_ewf_version());
  cJSON_AddStringToObject(libraries, "jpeg", td_jpeg_version());
  cJSON_AddStringToObject(libraries, "zlib", td_zlib_version());
  cJSON_AddStringToObject(libraries, "archive", rebuild_rar_library());
  cJSON_AddStringToObject(result, "os", get_os());
  cJSON_AddStringToObject(result, "compiler", get_compiler());
  cJSON_AddStringToObject(result, "platform", platform_name());
  cJSON_AddBoolToObject(result, "admin", platform_is_admin());
  return result;
}

static cJSON *safety_result(const proto_t *p)
{
  cJSON *result = cJSON_CreateObject();
  cJSON_AddBoolToObject(result, "read_only", p->read_only);
  return result;
}

static const char *string_param(const cJSON *params, const char *name)
{
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(params, name);
  return cJSON_IsString(item) ? item->valuestring : NULL;
}

/* read_only, when given: 0, or -1 when it isn't a boolean. */
static int safety_param(proto_t *p, const cJSON *params)
{
  const cJSON *read_only = cJSON_GetObjectItemCaseSensitive(params, "read_only");
  if(read_only == NULL)
    return 0;
  if(!cJSON_IsBool(read_only))
    return -1;
  p->read_only = cJSON_IsTrue(read_only) ? 1 : 0;
  return 0;
}

static void hello(proto_t *p, const cJSON *id, const cJSON *params)
{
  const cJSON *protocol = cJSON_GetObjectItemCaseSensitive(params, "protocol");
  const char *build_id = string_param(params, "build_id");
  const char *token = string_param(params, "token");
  if(p->token != NULL && (token == NULL || strcmp(token, p->token) != 0))
  {
    proto_error(p, id, "bad_token", "This engine was started for another window.");
    p->quit = 1;
    return;
  }
  if(!cJSON_IsNumber(protocol) || protocol->valueint != SALVOR_PROTOCOL)
  {
    proto_error(p, id, "protocol_mismatch", "The app and the engine speak different protocol versions.");
    return;
  }
  if(build_id != NULL && strcmp(build_id, SALVOR_BUILD_ID) != 0)
  {
    proto_error(p, id, "build_mismatch",
        "Salvor was updated while it was open. Restart Salvor to use the new version.");
    return;
  }
  if(safety_param(p, params) < 0)
  {
    proto_error(p, id, "bad_params", "read_only must be true or false.");
    return;
  }
  p->greeted = 1;
  {
    cJSON *result = hello_result();
    cJSON_AddBoolToObject(result, "read_only", p->read_only);
    proto_reply(p, id, result);
  }
}

/* Read-only mode, a broker-wide flag the app sets with hello and set_safety: it holds
   in the engine, so no request can write while the person has it on. */
static void read_only_refused(proto_t *p, const cJSON *id)
{
  proto_error(p, id, "read_only", "Read-only mode is on, so Salvor writes nothing to drives. "
      "Turn it off in Settings, under Safety, to write.");
}

static void handle(proto_t *p, const cJSON *id, const char *method, const cJSON *params)
{
  if(strcmp(method, "hello") == 0)
  {
    hello(p, id, params);
    return;
  }
  if(!p->greeted)
  {
    proto_error(p, id, "not_greeted", "Send hello first.");
    return;
  }
  if(strcmp(method, "list_sources") == 0)
    proto_reply(p, id, sources_list());
  else if(strcmp(method, "open_source") == 0)
  {
    const char *path = string_param(params, "path");
    const char *code = NULL;
    char error[512];
    cJSON *result;
    if(path == NULL || path[0] == '\0')
    {
      proto_error(p, id, "bad_params", "open_source needs a path.");
      return;
    }
    result = sources_open(params, &code, error, sizeof(error));
    if(result != NULL)
      proto_reply(p, id, result);
    else
      proto_error(p, id, code, error);
  }
  else if(strcmp(method, "list_formats") == 0)
    proto_reply(p, id, formats_list());
  else if(strcmp(method, "trim_check") == 0)
  {
    const char *error = NULL;
    const char *table;
    cJSON *result;
    if(params != NULL && (sources_table_param(params, &table, &error) < 0 || sources_disk_param(params, &error) < 0))
    {
      proto_error(p, id, "bad_params", error);
      return;
    }
    result = params != NULL ? trim_check(params, &error) : NULL;
    if(result != NULL)
      proto_reply(p, id, result);
    else
      proto_error(p, id, error != NULL && strncmp(error, "trim_check needs", 16) == 0 ? "bad_params" : "open_failed",
          error != NULL ? error : "trim_check needs params.");
  }
  else if(strcmp(method, "deep_scan") == 0)
  {
    const char *error = NULL;
    if(params == NULL || deep_scan_check(params, &error) < 0)
      proto_error(p, id, "bad_params", error != NULL ? error : "deep_scan needs params.");
    else
      jobs_start(p, id, "deep-scan", params);
  }
  else if(strcmp(method, "recover_found") == 0)
  {
    const char *error = NULL;
    if(params == NULL || recover_found_check(params, &error) < 0)
      proto_error(p, id, "bad_params", error != NULL ? error : "recover_found needs params.");
    else
      jobs_start(p, id, "recover-found", params);
  }
  else if(strcmp(method, "fix_video") == 0)
  {
    const char *error = NULL;
    if(params == NULL || fix_video_check(params, &error) < 0)
      proto_error(p, id, "bad_params", error != NULL ? error : "fix_video needs params.");
    else
      jobs_start(p, id, "fix-video", params);
  }
  else if(strcmp(method, "list_dir") == 0)
  {
    const char *error = NULL;
    if(params == NULL || files_list_check(params, &error) < 0)
      proto_error(p, id, "bad_params", error != NULL ? error : "list_dir needs params.");
    else
      jobs_call(p, id, "list-dir", params, "Salvor stopped while reading this folder: that part of the "
          "filesystem may be damaged. Deep scan can still find files on it.");
  }
  else if(strcmp(method, "copy_files") == 0)
  {
    const char *error = NULL;
    if(params == NULL || files_copy_check(params, &error) < 0)
      proto_error(p, id, "bad_params", error != NULL ? error : "copy_files needs params.");
    else
      jobs_start(p, id, "copy-files", params);
  }
  else if(strcmp(method, "ntfs_deleted") == 0)
  {
    const char *error = NULL;
    if(params == NULL || files_ntfs_deleted_check(params, &error) < 0)
      proto_error(p, id, "bad_params", error != NULL ? error : "ntfs_deleted needs params.");
    else
      jobs_start(p, id, "ntfs-deleted", params);
  }
  else if(strcmp(method, "save_file_list") == 0)
  {
    const char *error = NULL;
    if(params == NULL || files_save_list_check(params, &error) < 0)
      proto_error(p, id, "bad_params", error != NULL ? error : "save_file_list needs params.");
    else
      jobs_start(p, id, "file-list", params);
  }
  else if(strcmp(method, "search_partitions") == 0)
  {
    const char *error = NULL;
    if(params == NULL || partitions_search_check(params, &error) < 0)
      proto_error(p, id, "bad_params", error != NULL ? error : "search_partitions needs params.");
    else
      jobs_start(p, id, "search-partitions", params);
  }
  else if(strcmp(method, "check_partitions") == 0)
  {
    const char *error = NULL;
    if(params == NULL || partitions_check_check(params, &error) < 0)
      proto_error(p, id, "bad_params", error != NULL ? error : "check_partitions needs params.");
    else
      jobs_call(p, id, "check-partitions", params, "Salvor stopped while reading the partition table: it "
          "may be damaged. Search for partitions instead.");
  }
  else if(strcmp(method, "stage_partitions") == 0)
  {
    const char *error = NULL;
    if(params == NULL || partitions_stage_check(params, &error) < 0)
      proto_error(p, id, "bad_params", error != NULL ? error : "stage_partitions needs params.");
    else
      jobs_call(p, id, "stage-partitions", params, "Salvor stopped while making the new partition table. "
          "Nothing was written.");
  }
  else if(strcmp(method, "check_boot") == 0)
  {
    const char *error = NULL;
    if(params == NULL || repair_check_boot_check(params, &error) < 0)
      proto_error(p, id, "bad_params", error != NULL ? error : "check_boot needs params.");
    else
      jobs_call(p, id, "check-boot", params, "Salvor stopped while reading the partition's boot sector: it "
          "may be badly damaged. Try Rebuild, or a Deep scan.");
  }
  else if(strcmp(method, "stage_repair") == 0)
  {
    const char *error = NULL;
    if(params == NULL || repair_stage_check(params, &error) < 0)
      proto_error(p, id, "bad_params", error != NULL ? error : "stage_repair needs params.");
    else
      jobs_start(p, id, "stage-repair", params);
  }
  else if(strcmp(method, "create_image") == 0)
  {
    const char *error = NULL;
    if(params == NULL || image_create_check(params, &error) < 0)
      proto_error(p, id, "bad_params", error != NULL ? error : "create_image needs params.");
    else
      jobs_start(p, id, "create-image", params);
  }
  else if(strcmp(method, "ext_superblocks") == 0)
  {
    const char *error = NULL;
    if(params == NULL || repair_superblocks_check(params, &error) < 0)
      proto_error(p, id, "bad_params", error != NULL ? error : "ext_superblocks needs params.");
    else
      jobs_call(p, id, "ext-superblocks", params, "Salvor stopped while looking for backup superblocks.");
  }
  else if(strcmp(method, "partition_types") == 0)
  {
    const char *error = NULL;
    cJSON *result = params != NULL ? partitions_types(params, &error) : NULL;
    if(result == NULL)
      proto_error(p, id, "bad_params", error != NULL ? error : "partition_types needs params.");
    else
      proto_reply(p, id, result);
  }
  else if(strcmp(method, "add_partition") == 0)
  {
    const char *error = NULL;
    if(params == NULL || partitions_add_check(params, &error) < 0)
      proto_error(p, id, "bad_params", error != NULL ? error : "add_partition needs params.");
    else
      jobs_call(p, id, "add-partition", params, "Salvor stopped while looking at the new partition: what "
          "is there may be damaged. The list is as it was.");
  }
  else if(strcmp(method, "look_at_offset") == 0)
  {
    const char *error = NULL;
    if(params == NULL || partitions_offset_check(params, &error) < 0)
      proto_error(p, id, "bad_params", error != NULL ? error : "look_at_offset needs params.");
    else
      jobs_call(p, id, "look-at-offset", params, "Salvor stopped while looking at that place on the drive: "
          "what is there may be damaged.");
  }
  else if(strcmp(method, "read_sectors") == 0)
  {
    const char *code = "bad_params";
    char error[512];
    cJSON *result = params != NULL ? disktools_read_sectors(params, &code, error, sizeof(error)) : NULL;
    if(result != NULL)
      proto_reply(p, id, result);
    else
      proto_error(p, id, code, params != NULL ? error : "read_sectors needs params.");
  }
  else if(strcmp(method, "save_partitions") == 0)
  {
    const char *error = NULL;
    if(params == NULL || partitions_save_check(params, &error) < 0)
      proto_error(p, id, "bad_params", error != NULL ? error : "save_partitions needs params.");
    else
      jobs_call(p, id, "save-partitions", params, "Salvor stopped while saving the partition list.");
  }
  else if(strcmp(method, "load_partitions") == 0)
  {
    const char *error = NULL;
    if(params == NULL || partitions_load_check(params, &error) < 0)
      proto_error(p, id, "bad_params", error != NULL ? error : "load_partitions needs params.");
    else
      jobs_call(p, id, "load-partitions", params, "Salvor stopped while reading the saved partition lists.");
  }
  else if(strcmp(method, "set_safety") == 0)
  {
    if(params == NULL || cJSON_GetObjectItemCaseSensitive(params, "read_only") == NULL
       || safety_param(p, params) < 0)
      proto_error(p, id, "bad_params", "set_safety needs read_only, true or false.");
    else
      proto_reply(p, id, safety_result(p));
  }
  else if(strcmp(method, "commit") == 0)
  {
    const char *error = NULL;
    if(p->read_only)
      read_only_refused(p, id);
    else if(params == NULL || commit_check(params, &error) < 0)
      proto_error(p, id, "bad_params", error != NULL ? error : "commit needs params.");
    else
      jobs_call(p, id, "commit", params, "The process writing to the drive stopped unexpectedly. Some of the "
          "changes may have reached the drive: the backup file can put back what was there.");
  }
  else if(strcmp(method, "undo") == 0)
  {
    const char *error = NULL;
    if(p->read_only)
      read_only_refused(p, id);
    else if(params == NULL || undo_check(params, &error) < 0)
      proto_error(p, id, "bad_params", error != NULL ? error : "undo needs params.");
    else
      jobs_call(p, id, "undo", params, "The process putting the old bytes back stopped unexpectedly. "
          "Try Undo again.");
  }
  else if(strcmp(method, "job_stop") == 0)
  {
    const cJSON *job = cJSON_GetObjectItemCaseSensitive(params, "job");
    if(!cJSON_IsNumber(job) || jobs_stop(job->valueint) < 0)
      proto_error(p, id, "unknown_job", "No job with that number is running.");
    else
      proto_reply(p, id, NULL);
  }
  else if(strcmp(method, "job_control") == 0)
  {
    const cJSON *job = cJSON_GetObjectItemCaseSensitive(params, "job");
    const char *action = string_param(params, "action");
    if(action == NULL || (strcmp(action, "skip") != 0 && strcmp(action, "jump") != 0))
      proto_error(p, id, "bad_params", "action must be skip or jump.");
    else if(!cJSON_IsNumber(job) || jobs_send(job->valueint, action) < 0)
      proto_error(p, id, "unknown_job", "No job with that number is running.");
    else
      proto_reply(p, id, NULL);
  }
  else if(strcmp(method, "shutdown") == 0)
  {
    proto_reply(p, id, NULL);
    p->quit = 1;
  }
  else
    proto_error(p, id, "unknown_method", method);
}

int serve(proto_t *p)
{
  char *line;
#ifndef _WIN32
  /* A write to a worker or an app that has gone must fail, not end the engine. */
  signal(SIGPIPE, SIG_IGN);
#endif
  hooks_install(p);
  while(!p->quit && (line = proto_read_line(p)) != NULL)
  {
    cJSON *request = cJSON_Parse(line);
    const cJSON *id;
    const cJSON *method;
    const cJSON *params;
    free(line);
    if(!cJSON_IsObject(request))
    {
      proto_error(p, NULL, "bad_request", "Each line must be one JSON object.");
      cJSON_Delete(request);
      continue;
    }
    id = cJSON_GetObjectItemCaseSensitive(request, "id");
    method = cJSON_GetObjectItemCaseSensitive(request, "method");
    params = cJSON_GetObjectItemCaseSensitive(request, "params");
    if(!cJSON_IsString(method))
      proto_error(p, id, "bad_request", "A request needs a method.");
    else
      handle(p, id, method->valuestring, cJSON_IsObject(params) ? params : NULL);
    hooks_flush();
    cJSON_Delete(request);
  }
  /* The app has gone or asked the engine to exit: running jobs stop, save what
     they can (a deep scan its session), and only then does the engine exit. */
  jobs_shutdown();
  return 0;
}
