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
 * Looking at part of a source.
 */

#ifndef GHOTI_IO_GPDF_SRC_DOC_SOURCE_H
#define GHOTI_IO_GPDF_SRC_DOC_SOURCE_H

#include <ghoti.io/pdf/macros.h>
#include <ghoti.io/pdf/source.h>

#include <stdbool.h>

struct GPDF_Source {
  const GPDF_Allocator * allocator;
  uint64_t size;
  const uint8_t * data; /* A memory source. */
  GPDF_ReadAt read_at;  /* Any other. */
  void * context;
};

/* Part of a source: borrowed from a memory source, else a copy. */
typedef struct gpdf_View {
  const uint8_t * data;
  size_t length;
  bool at_end; /* It reaches the end of the source. */
  uint8_t * owned;
} gpdf_View;

/* Up to `want` bytes at `offset`. */
GPDF_Result gpdf_source_view(GPDF_Source * source,
    const GPDF_Allocator * allocator, uint64_t offset, uint64_t want,
    gpdf_View * view);

void gpdf_view_release(gpdf_View * view, const GPDF_Allocator * allocator);

#endif // GHOTI_IO_GPDF_SRC_DOC_SOURCE_H
