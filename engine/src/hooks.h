/*
 * salvor-engine — TestDisk's log lines, messages and questions, sent to the app as
 * events (docs/protocol.md, "Events").
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_HOOKS_H
#define SALVOR_HOOKS_H

#include "protocol.h"

/* From now on TestDisk's log lines and messages go to p as events, once the app
   has said hello, and every question TestDisk would ask is answered No. */
void hooks_install(proto_t *p);

/* The answer to the question at site (a ui_ask site, e.g. photorec.leftover), given
   by the request before the job started, in place of No. */
void hooks_set_answer(const char *site, int answer);

/* Sends the start of a log line that hasn't ended yet. */
void hooks_flush(void);

/* A job's progress (ui_progress sites, e.g. photorec.search); NULL for none.
   Needs "types.h" (uint64_t) first. */
/* A request's own answers to TestDisk's questions, in place of the defaults (NULL:
   back to them). Repair answers yes, since what it stages is only written after
   Review, and records each question for the app. */
void hooks_set_ask(int (*ask)(const char *site, const char *question));

/* The choices each TestDisk menu offers as it is shown (ui_menu); NULL: none. */
void hooks_set_menu(void (*menu)(const char *site, const char *options));

void hooks_set_progress(void (*progress)(const char *site, uint64_t done, uint64_t total));
/* The numbers TestDisk would ask for in Expert mode (ui_number: a rebuilt boot
   sector's cluster size, FAT or MFT location...): return the one to use. NULL:
   TestDisk's own value. */
void hooks_set_number(uint64_t (*number)(const char *site, const char *question, uint64_t value,
    uint64_t min, uint64_t max));
/* Set by a job whose TestDisk code checks ui_stop_requested; NULL: never stop. */
void hooks_set_stop(int (*stop_requested)(const char *site));

/* Messages (ui_message) go to take first, without the end of line: when it returns
   non-zero it has dealt with the message, else it goes to the app as a message event.
   NULL: all go to the app. */
void hooks_set_messages(int (*take)(const char *site, const char *text));

/* A partition a search has just found (ui_partition_found); NULL: ignored. */
struct param_disk_struct;
struct partition_struct;
void hooks_set_found(void (*found)(const char *site, const struct param_disk_struct *disk,
    const struct partition_struct *partition));

/* Marks log lines "keep" (non-zero) or not: the app keeps them in its log even
   without debug detail. A search with Dump asks for it, for the sectors it dumps. */
void hooks_keep_log(int keep);
/* The program log lines come from ("testdisk", the default, "photorec", "salvor"), sent
   with each line. */
void hooks_set_tool(const char *tool);

/* Also writes every log line to f, until called again (NULL stops). */
void hooks_copy_log(FILE *f);

#endif
