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
 * The document, between the reader of cross-reference sections (xref.c) and the
 * reader of objects (doc.c).
 */

#ifndef GHOTI_IO_GPDF_SRC_DOC_DOC_H
#define GHOTI_IO_GPDF_SRC_DOC_DOC_H

#include "source.h"

#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/macros.h>

/* How deep reading one object may go into reading others. */
#define GPDF_RESOLVE_DEPTH 32

typedef struct gpdf_Slot {
  uint32_t number;
  uint32_t order; /* When it was read; the first of a number counts. */
  uint16_t generation;
  uint8_t kind; /* GPDF_EntryKind */
  uint8_t loading;
  uint32_t index;
  uint64_t where; /* Offset as written, or object stream number. */
  const GPDF_Object * object; /* Once read. */
} gpdf_Slot;

/* A decoded object stream. */
typedef struct gpdf_ObjectStream {
  uint32_t number;
  uint8_t * data;
  size_t length;
  size_t first;
  uint32_t count;
  uint32_t * numbers;
  uint32_t * offsets;
  struct gpdf_ObjectStream * next;
} gpdf_ObjectStream;

struct GPDF_Doc {
  const GPDF_Allocator * allocator;
  GPDF_Source * source;
  GPDF_Limits limits;
  GPDF_Diagnostics * diagnostics;
  GPDF_Diagnostic failure;

  unsigned major;
  unsigned minor;
  uint64_t base; /* Where offsets are counted from: the header. */

  GPDF_Arena * fixed; /* Trailers and cross-reference streams. */
  GPDF_Arena * cache; /* Objects read; emptied by gpdf_doc_trim(). */
  gpdf_Slot * slots;  /* Sorted by number once loaded. */
  size_t slot_count;
  size_t slot_capacity;
  gpdf_ObjectStream * streams;
  uint64_t stream_bytes; /* Held by `streams`. */
  uint64_t decoded_total;
  const GPDF_Object * trailer;
  const GPDF_Object * null;
  bool encrypted;
  unsigned depth;
};

/* Record why something was refused, and return `result`. */
GPDF_Result gpdf_doc_refuse(GPDF_Doc * doc, GPDF_Result result,
    GPDF_DiagnosticCode code, uint64_t offset);

/*
 * Parse the indirect object at a byte of the file, reading as much of the source
 * as it takes.  `resolve` follows an indirect `/Length`.
 */
GPDF_Result gpdf_doc_parse_at(GPDF_Doc * doc, GPDF_Arena * arena,
    uint64_t offset, GPDF_LengthResolver resolve, GPDF_Parsed * out);

/* Read the chain of cross-reference sections into the slots and trailer. */
GPDF_Result gpdf_doc_read_xref(GPDF_Doc * doc);

#endif // GHOTI_IO_GPDF_SRC_DOC_DOC_H
