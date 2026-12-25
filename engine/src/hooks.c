/*
 * salvor-engine — TestDisk's log lines, messages and questions, sent to the app as
 * events (docs/protocol.md, "Events").
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifdef HAVE_CONFIG_H
#include <config.h>
#endif
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "types.h"
#include "common.h"
#include "log.h"
#include "ui_hooks.h"
#include "protocol.h"
#include "hooks.h"

static proto_t *events_to = NULL;
/* A job's own copy of the log (photorec.log beside what a deep scan saves). */
static FILE *log_copy = NULL;

/* TestDisk often writes one line in several calls; a line goes out when it ends. */
static char line[4096];
static size_t line_len = 0;
static unsigned int line_level = 0;

static int severity(const unsigned int level)
{
  if(level & (LOG_LEVEL_ERROR | LOG_LEVEL_PERROR | LOG_LEVEL_CRITICAL))
    return 3;
  if(level & LOG_LEVEL_WARNING)
    return 2;
  if(level & (LOG_LEVEL_DEBUG | LOG_LEVEL_TRACE))
    return 0;
  return 1;
}

static const char *const level_names[] = { "debug", "info", "warning", "error" };

static void send_event(const char *event, const char *key, const char *value, const char *text)
{
  cJSON *msg;
  if(events_to == NULL || !events_to->greeted)
    return;
  msg = cJSON_CreateObject();
  cJSON_AddStringToObject(msg, "event", event);
  cJSON_AddStringToObject(msg, key, value);
  cJSON_AddItemToObject(msg, "text", proto_text(text));
  proto_send(events_to, msg);
}

static int keep_log = 0;
/* Which program the lines come from, so the app can keep TestDisk's in testdisk.log. */
static const char *log_tool = "testdisk";

void hooks_keep_log(const int keep)
{
  keep_log = keep;
}

void hooks_set_tool(const char *tool)
{
  log_tool = tool;
}

void hooks_flush(void)
{
  if(line_len == 0)
    return;
  line[line_len] = '\0';
  if(log_copy != NULL)
  {
    fputs(line, log_copy);
    fputc('\n', log_copy);
  }
  if(events_to != NULL && events_to->greeted)
  {
    cJSON *msg = cJSON_CreateObject();
    cJSON_AddStringToObject(msg, "event", "log");
    cJSON_AddStringToObject(msg, "level", level_names[severity(line_level)]);
    cJSON_AddStringToObject(msg, "tool", log_tool);
    cJSON_AddItemToObject(msg, "text", proto_text(line));
    if(keep_log)
      cJSON_AddBoolToObject(msg, "keep", 1);
    proto_send(events_to, msg);
  }
  line_len = 0;
  line_level = 0;
}

static void on_log(const unsigned int level, const char *format, va_list ap)
{
  char text[4096];
  const char *s = text;
  if(vsnprintf(text, sizeof(text), format, ap) < 0)
    return;
  /* A line takes the most serious level of its parts. */
  if(line_len == 0 || severity(level) > severity(line_level))
    line_level = level;
  for(; *s != '\0'; s++)
  {
    if(*s == '\n')
      hooks_flush();
    else if(*s != '\r')
    {
      if(line_len == sizeof(line) - 1)
        hooks_flush();
      if(line_len == 0)
        line_level = level;
      line[line_len++] = *s;
    }
  }
}

static int (*take_message)(const char *site, const char *text) = NULL;

static void on_message(const char *site, const char *text)
{
  char trimmed[4096];
  size_t len;
  snprintf(trimmed, sizeof(trimmed), "%s", text);
  len = strlen(trimmed);
  while(len > 0 && (trimmed[len - 1] == '\n' || trimmed[len - 1] == '\r'))
    trimmed[--len] = '\0';
  if(take_message != NULL && take_message(site, trimmed))
    return;
  send_event("message", "site", site, trimmed);
}

/* Answers a job gave before it started (hooks_set_answer), by site. */
#define ANSWERS_MAX 8
static struct
{
  char site[48];
  int answer;
} answers[ANSWERS_MAX];
static unsigned int answer_count = 0;

/* Questions arrive in the app with the jobs that ask them (milestone M4 and on).
   Until then nothing is confirmed on the user's behalf: the answer is No, unless the
   request already said (hooks_set_answer). */
static int (*ask_handler)(const char *site, const char *question) = NULL;

void hooks_set_ask(int (*ask)(const char *site, const char *question))
{
  ask_handler = ask;
}

static int on_ask(const char *site, const char *question)
{
  unsigned int i;
  if(ask_handler != NULL)
    return ask_handler(site, question);
  for(i = 0; i < answer_count; i++)
  {
    if(strcmp(answers[i].site, site) == 0)
    {
      log_info("%s: %s %s\n", site, question, answers[i].answer ? "Yes, as asked" : "No, as asked");
      return answers[i].answer;
    }
  }
  log_warning("Salvor answered No to a question it can't show yet (%s): %s\n", site, question);
  return 0;
}

void hooks_set_answer(const char *site, const int answer)
{
  unsigned int i;
  for(i = 0; i < answer_count; i++)
    if(strcmp(answers[i].site, site) == 0)
      break;
  if(i == ANSWERS_MAX || strlen(site) >= sizeof(answers[0].site))
    return;
  snprintf(answers[i].site, sizeof(answers[i].site), "%s", site);
  answers[i].answer = answer != 0;
  if(i == answer_count)
    answer_count++;
}

static struct ui_hooks engine_hooks = {
  on_ask,   /* ask */
  NULL,     /* progress: set by the job that reports it (hooks_set_progress) */
  NULL,     /* stop_requested: PhotoRec stops through need_to_stop; others set it (hooks_set_stop) */
  on_message,
  NULL,     /* partition_found: set by the partition search (hooks_set_found) */
  NULL,     /* menu: set by Repair (hooks_set_menu) */
  NULL      /* number: set by Repair's rebuild settings (hooks_set_number); without it,
               TestDisk's own value */
};

void hooks_set_menu(void (*menu)(const char *site, const char *options))
{
  engine_hooks.menu = menu;
}

void hooks_set_number(uint64_t (*number)(const char *site, const char *question, uint64_t value,
    uint64_t min, uint64_t max))
{
  engine_hooks.number = number;
}

void hooks_install(proto_t *p)
{
  events_to = p;
  ui_hooks_set(&engine_hooks);
  log_set_handler(on_log);
}

void hooks_set_progress(void (*progress)(const char *site, uint64_t done, uint64_t total))
{
  engine_hooks.progress = progress;
}

void hooks_set_stop(int (*stop_requested)(const char *site))
{
  engine_hooks.stop_requested = stop_requested;
}

void hooks_set_found(void (*found)(const char *site, const struct param_disk_struct *disk,
    const struct partition_struct *partition))
{
  engine_hooks.partition_found = found;
}

void hooks_set_messages(int (*take)(const char *site, const char *text))
{
  take_message = take;
}

void hooks_copy_log(FILE *f)
{
  hooks_flush();
  if(log_copy != NULL)
    fflush(log_copy);
  log_copy = f;
}
