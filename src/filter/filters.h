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
 * @file filters.h
 *
 * One stage of a filter chain: bytes in, a bounded buffer out.
 */

#ifndef GHOTI_IO_GPDF_SRC_FILTER_FILTERS_H
#define GHOTI_IO_GPDF_SRC_FILTER_FILTERS_H

#include "../object/internal.h"

#include <ghoti.io/pdf/filter.h>
#include <ghoti.io/pdf/macros.h>

/** The output of a stage.  It never holds more than `cap` bytes. */
typedef struct gpdf_Buffer {
  const GPDF_Allocator * allocator;
  uint8_t * data;
  size_t length;
  size_t capacity;
  size_t cap;
  GPDF_DiagnosticCode over; /* Why `cap` is what it is. */
  GPDF_DiagnosticCode note; /* Accepted, but to be reported. */
} gpdf_Buffer;

/** Make room for `more` bytes; ::GPDF_ERR_LIMIT when `cap` forbids them. */
GPDF_Result gpdf_buffer_reserve(gpdf_Buffer * buffer, size_t more);

/** Append bytes. */
GPDF_Result gpdf_buffer_append(gpdf_Buffer * buffer, const void * bytes,
    size_t length);

/*
 * Each stage returns ::GPDF_OK, perhaps with `out->note` set, or
 * ::GPDF_ERR_CORRUPT, ::GPDF_ERR_LIMIT or ::GPDF_ERR_OOM.
 */
GPDF_Result gpdf_decode_ascii_hex(const uint8_t * data, size_t length,
    gpdf_Buffer * out);
GPDF_Result gpdf_decode_ascii85(const uint8_t * data, size_t length,
    gpdf_Buffer * out);
GPDF_Result gpdf_decode_run_length(const uint8_t * data, size_t length,
    gpdf_Buffer * out);
GPDF_Result gpdf_decode_flate(const uint8_t * data, size_t length,
    gpdf_Buffer * out);
GPDF_Result gpdf_decode_lzw(const uint8_t * data, size_t length,
    bool early_change, gpdf_Buffer * out);

/** The predictor parameters of Table 8. */
typedef struct gpdf_Predictor {
  uint32_t predictor;
  uint64_t colors;
  uint32_t bits;
  uint64_t columns;
} gpdf_Predictor;

/** Undo a predictor, in place. */
GPDF_Result gpdf_unpredict(const gpdf_Predictor * predictor,
    gpdf_Buffer * buffer);

#endif // GHOTI_IO_GPDF_SRC_FILTER_FILTERS_H
