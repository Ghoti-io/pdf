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

#include <stdbool.h>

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

/** Where written text goes. */
typedef GPDF_Result (*gpdf_Emit)(void * context, const void * bytes,
    size_t length);

/** Whether a later entry of the dictionary has this entry's key. */
bool gpdf_dictionary_superseded(
    const GPDF_Object * dictionary, size_t index);

/** Write what stands where a reference does. */
typedef GPDF_Result (*gpdf_EmitReference)(void * context, GPDF_Ref ref);

/**
 * The canonical text of an object.  With `reference`, the text is for a file:
 * only the last entry of a repeated key is written (7.3.7 allows one),
 * references are its to write, and a string of mostly unprintable bytes is written in hexadecimal.
 */
GPDF_Result gpdf_write_object(const GPDF_Allocator * allocator,
    const GPDF_Object * object, gpdf_Emit emit, gpdf_EmitReference reference,
    void * context);

/** Text that grows, always followed by a zero byte once it holds anything. */
typedef struct gpdf_Text {
  const GPDF_Allocator * allocator;
  char * bytes;
  size_t length;
  size_t capacity;
} gpdf_Text;

/** A ::gpdf_Emit whose context is a gpdf_Text. */
GPDF_Result gpdf_text_append(void * context, const void * bytes,
    size_t length);

/**
 * A copy of an object and everything in it.  ::GPDF_ERR_LIMIT past `depth`
 * arrays and dictionaries inside one another.
 */
GPDF_Result gpdf_object_copy(GPDF_Arena * arena, const GPDF_Object * object,
    unsigned depth, const GPDF_Object ** out);

/** Bytes from the arena, aligned for any type, or NULL. */
void * gpdf_arena_alloc(GPDF_Arena * arena, size_t size);

/** Free every object in an arena and keep the arena. */
void gpdf_arena_reset(GPDF_Arena * arena);

/** The allocator an arena uses. */
const GPDF_Allocator * gpdf_arena_allocator(const GPDF_Arena * arena);

/** Order two byte strings. */
int gpdf_bytes_compare(const uint8_t * a, size_t a_length, const uint8_t * b,
    size_t b_length);

/** Report a diagnostic; `diagnostics` may be NULL. */
void gpdf_diagnostics_add(GPDF_Diagnostics * diagnostics,
    GPDF_DiagnosticCode code, uint64_t offset);

/* How gpdf_parse_flagged() may bend. */
#define GPDF_PARSE_REPAIR 1u  /* Read past what is wrong, and report it. */
#define GPDF_PARSE_PARTIAL 2u /* The bytes given are not all there are. */

/**
 * gpdf_object_parse() and gpdf_indirect_object_parse() with flags.  Under
 * ::GPDF_PARSE_PARTIAL a stream is never cut short to fit what was given.
 * With any flag, a failure sets `consumed` to how far it read.
 */
GPDF_Result gpdf_parse_flagged(GPDF_Arena * arena, const void * data,
    size_t length, const GPDF_ParseOptions * options, unsigned flags,
    bool indirect, GPDF_Parsed * out);

#endif // GHOTI_IO_GPDF_SRC_OBJECT_INTERNAL_H
