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
 * @file internal.h
 *
 * The layout of objects and arenas, shared by the files of this directory.
 */

#ifndef GHOTI_IO_GPDF_SRC_OBJECT_INTERNAL_H
#define GHOTI_IO_GPDF_SRC_OBJECT_INTERNAL_H

#include <ghoti.io/pdf/macros.h>
#include <ghoti.io/pdf/object.h>

/** A dictionary entry's key and place, in key order, for lookup. */
typedef struct gpdf_KeyIndex {
  const uint8_t * bytes;
  size_t length;
  size_t index;
} gpdf_KeyIndex;

struct GPDF_Object {
  GPDF_ObjectType type;
  union {
    bool boolean;
    int64_t integer;
    double real;
    GPDF_Ref ref;
    struct {
      const uint8_t * bytes;
      size_t length;
    } text; /* String and name. */
    struct {
      const GPDF_Object * const * items;
      size_t count;
    } array;
    struct {
      const GPDF_Object * const * keys;
      const GPDF_Object * const * values;
      const gpdf_KeyIndex * order;
      size_t count;
    } dictionary;
    struct {
      const GPDF_Object * dictionary;
      const uint8_t * bytes;
      size_t length;
    } stream;
  } as;
};

/** Bytes from the arena, aligned for any type, or NULL. */
void * gpdf_arena_alloc(GPDF_Arena * arena, size_t size);

/** The allocator an arena uses. */
const GPDF_Allocator * gpdf_arena_allocator(const GPDF_Arena * arena);

/** Order two byte strings. */
int gpdf_bytes_compare(const uint8_t * a, size_t a_length, const uint8_t * b,
    size_t b_length);

/** Report a diagnostic; `diagnostics` may be NULL. */
void gpdf_diagnostics_add(GPDF_Diagnostics * diagnostics,
    GPDF_DiagnosticCode code, uint64_t offset);

#endif // GHOTI_IO_GPDF_SRC_OBJECT_INTERNAL_H
