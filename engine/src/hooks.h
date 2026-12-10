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

/* Sends the start of a log line that hasn't ended yet. */
void hooks_flush(void);

#endif
