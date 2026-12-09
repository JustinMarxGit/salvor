/*
 * salvor-engine — the request loop behind `salvor-engine serve`.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef SALVOR_SERVE_H
#define SALVOR_SERVE_H

#include "protocol.h"

/* Answers requests until the GUI sends shutdown or closes its end. */
int serve(proto_t *p);

#endif
