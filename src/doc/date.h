/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io PDF.
 *
 * Ghoti.io PDF is free software: you can redistribute it and/or modify it under
 * the terms of the GNU Lesser General Public License version 3 as published by
 * the Free Software Foundation.
 *
 * Ghoti.io PDF is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public License for more
 * details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file
 *
 * Dates as a file writes them (ISO 32000-1, 7.9.4) and as XMP does (ISO 8601).
 */

#ifndef GHOTI_IO_GPDF_SRC_DOC_DATE_H
#define GHOTI_IO_GPDF_SRC_DOC_DATE_H

#include <ghoti.io/pdf/macros.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Room for either form, with its zero byte. */
#define GPDF_DATE_BYTES 32

typedef struct gpdf_Date {
  /* Year, month, day, hour, minute, second; those not stated are the least. */
  int value[6];
  int parts;   /* How many of them are stated, at least 1. */
  bool zoned;  /* Whether an offset from UTC is stated. */
  int offset;  /* In minutes. */
} gpdf_Date;

/* Each takes the whole of the text or fails. */
bool gpdf_date_from_pdf(const char * text, size_t length, gpdf_Date * out);
bool gpdf_date_from_xmp(const char * text, size_t length, gpdf_Date * out);

void gpdf_date_to_pdf(const gpdf_Date * date, char out[GPDF_DATE_BYTES]);
void gpdf_date_to_xmp(const gpdf_Date * date, char out[GPDF_DATE_BYTES]);

/* Seconds from an epoch; what is not stated counts as the least, and no
 * offset as UTC. */
int64_t gpdf_date_instant(const gpdf_Date * date);

/* Whether two dates name one instant, to what the less precise states.  An
 * offset counts where both state one and a time of day. */
bool gpdf_date_same(const gpdf_Date * a, const gpdf_Date * b);

#endif // GHOTI_IO_GPDF_SRC_DOC_DATE_H
