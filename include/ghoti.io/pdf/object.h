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
 * @file object.h
 *
 * PDF objects (ISO 32000-1, 7.2 and 7.3): the model, the parser, a canonical
 * text form and a digest.
 *
 * Objects live in an arena and are immutable.  They are freed together, by
 * destroying the arena; there is no way to free one.  An array, dictionary or
 * stream points at its parts, so every part must live at least as long as the
 * whole: build a composite from objects of the same arena, or of one that
 * outlives it.
 *
 * What was written is kept.  An integer and a real stay distinct, a string and a
 * name keep their decoded bytes, a dictionary keeps every entry in order.  No
 * text decoding is applied.
 *
 * An arena is used from one thread at a time.  Objects that are no longer being
 * built may be read from several.
 */

#ifndef GHOTI_IO_GPDF_OBJECT_H
#define GHOTI_IO_GPDF_OBJECT_H

#include <ghoti.io/pdf/allocator.h>
#include <ghoti.io/pdf/core.h>
#include <ghoti.io/pdf/diag.h>
#include <ghoti.io/pdf/limits.h>
#include <ghoti.io/pdf/macros.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The kinds of object. */
typedef enum {
  GPDF_OBJECT_NULL = 0,   ///< `null`.
  GPDF_OBJECT_BOOLEAN,    ///< `true` or `false`.
  GPDF_OBJECT_INTEGER,    ///< A whole number written without a period.
  GPDF_OBJECT_REAL,       ///< A number written with a period.
  GPDF_OBJECT_STRING,     ///< Bytes, written `(...)` or `<...>`.
  GPDF_OBJECT_NAME,       ///< A name, written `/...`.
  GPDF_OBJECT_ARRAY,      ///< `[...]`.
  GPDF_OBJECT_DICTIONARY, ///< `<<...>>`.
  GPDF_OBJECT_STREAM,     ///< A dictionary and bytes.
  GPDF_OBJECT_REFERENCE,  ///< `number generation R`.
  GPDF_OBJECT_TYPE_COUNT  ///< Number of kinds; not itself one.
} GPDF_ObjectType;

/** The identity of an indirect object. */
typedef struct GPDF_Ref {
  uint32_t number;     ///< Object number.
  uint16_t generation; ///< Generation number.
} GPDF_Ref;

/** One object. */
typedef struct GPDF_Object GPDF_Object;

/** The owner of a set of objects. */
typedef struct GPDF_Arena GPDF_Arena;

/**
 * Create an arena.
 *
 * @param allocator The allocator, or NULL for the default.  It must outlive the
 *   arena.
 * @param out Receives the arena.
 * @return ::GPDF_OK, ::GPDF_ERR_INVALID or ::GPDF_ERR_OOM.
 */
GPDF_API GPDF_Result gpdf_arena_create(const GPDF_Allocator * allocator,
    GPDF_Arena ** out);

/** Free an arena and every object in it.  NULL is allowed. */
GPDF_API void gpdf_arena_destroy(GPDF_Arena * arena);

/** The bytes the arena has taken from its allocator. */
GPDF_API size_t gpdf_arena_bytes(const GPDF_Arena * arena);

/**
 * @name Making objects
 *
 * Each copies the bytes and the list of parts it is given, not the parts.  They
 * return ::GPDF_ERR_INVALID for a NULL arena, output, or part, and
 * ::GPDF_ERR_OOM when memory runs out.  The output is written only on success.
 * @{
 */
GPDF_API GPDF_Result gpdf_object_new_null(GPDF_Arena * arena,
    const GPDF_Object ** out);
GPDF_API GPDF_Result gpdf_object_new_boolean(GPDF_Arena * arena, bool value,
    const GPDF_Object ** out);
GPDF_API GPDF_Result gpdf_object_new_integer(GPDF_Arena * arena, int64_t value,
    const GPDF_Object ** out);
/** ::GPDF_ERR_INVALID for an infinity or a NaN, which PDF cannot write. */
GPDF_API GPDF_Result gpdf_object_new_real(GPDF_Arena * arena, double value,
    const GPDF_Object ** out);
/** `bytes` may be NULL only when `length` is 0. */
GPDF_API GPDF_Result gpdf_object_new_string(GPDF_Arena * arena,
    const void * bytes, size_t length, const GPDF_Object ** out);
/** `bytes` is the name itself, without `/` and without `#` escapes. */
GPDF_API GPDF_Result gpdf_object_new_name(GPDF_Arena * arena,
    const void * bytes, size_t length, const GPDF_Object ** out);
GPDF_API GPDF_Result gpdf_object_new_reference(GPDF_Arena * arena, GPDF_Ref ref,
    const GPDF_Object ** out);
/** `items` may be NULL only when `count` is 0. */
GPDF_API GPDF_Result gpdf_object_new_array(GPDF_Arena * arena,
    const GPDF_Object * const * items, size_t count, const GPDF_Object ** out);
/** Every key must be a name.  Entries are kept in the order given. */
GPDF_API GPDF_Result gpdf_object_new_dictionary(GPDF_Arena * arena,
    const GPDF_Object * const * keys, const GPDF_Object * const * values,
    size_t count, const GPDF_Object ** out);
/** `data` is the bytes as they are stored, still encoded.  `/Length` is not
 * checked or changed. */
GPDF_API GPDF_Result gpdf_object_new_stream(GPDF_Arena * arena,
    const GPDF_Object * dictionary, const void * data, size_t length,
    const GPDF_Object ** out);
/** @} */

/** The kind of an object; ::GPDF_OBJECT_NULL for NULL. */
GPDF_API GPDF_ObjectType gpdf_object_type(const GPDF_Object * object);

/**
 * @name Reading values
 *
 * Each returns ::GPDF_ERR_INVALID, and writes nothing, for a NULL argument or an
 * object of another kind.
 * @{
 */
GPDF_API GPDF_Result gpdf_object_boolean(const GPDF_Object * object,
    bool * out);
GPDF_API GPDF_Result gpdf_object_integer(const GPDF_Object * object,
    int64_t * out);
/** An integer or a real, as the specification allows wherever a number is
 * wanted. */
GPDF_API GPDF_Result gpdf_object_number(const GPDF_Object * object,
    double * out);
/** The bytes are followed by a zero byte that is not counted. */
GPDF_API GPDF_Result gpdf_object_string(const GPDF_Object * object,
    const uint8_t ** bytes, size_t * length);
/** The bytes are followed by a zero byte that is not counted. */
GPDF_API GPDF_Result gpdf_object_name(const GPDF_Object * object,
    const uint8_t ** bytes, size_t * length);
GPDF_API GPDF_Result gpdf_object_reference(const GPDF_Object * object,
    GPDF_Ref * out);
/** @} */

/** The items of an array; 0 for anything else. */
GPDF_API size_t gpdf_array_count(const GPDF_Object * array);
/** An item of an array, or NULL past the last and for anything else. */
GPDF_API const GPDF_Object * gpdf_array_get(const GPDF_Object * array,
    size_t index);

/** The entries written in a dictionary, repeated keys and null values among
 * them; 0 for anything else. */
GPDF_API size_t gpdf_dictionary_count(const GPDF_Object * dictionary);
/** The key, a name, of an entry as written, or NULL. */
GPDF_API const GPDF_Object * gpdf_dictionary_key(
    const GPDF_Object * dictionary, size_t index);
/** The value of an entry as written, or NULL. */
GPDF_API const GPDF_Object * gpdf_dictionary_value(
    const GPDF_Object * dictionary, size_t index);
/**
 * The value of a key, or NULL when the dictionary has none.
 *
 * The last entry with the key counts.  A null value is the same as no entry
 * (7.3.7).  A reference is returned as it is, not followed.
 *
 * @param dictionary A dictionary, or a stream, whose dictionary is searched.
 * @param key The name, without `/`.
 */
GPDF_API const GPDF_Object * gpdf_dictionary_find(
    const GPDF_Object * dictionary, const char * key);
/** gpdf_dictionary_find() for a key given by length. */
GPDF_API const GPDF_Object * gpdf_dictionary_find_bytes(
    const GPDF_Object * dictionary, const void * key, size_t length);

/** The dictionary of a stream, or NULL. */
GPDF_API const GPDF_Object * gpdf_stream_dictionary(const GPDF_Object * stream);
/** The stored bytes of a stream. */
GPDF_API GPDF_Result gpdf_stream_data(const GPDF_Object * stream,
    const uint8_t ** bytes, size_t * length);

/**
 * Follow a `/Length` that is a reference.
 *
 * Return ::GPDF_OK and set `*length`, or an error, which refuses the stream.
 */
typedef GPDF_Result (*GPDF_LengthResolver)(void * context, GPDF_Ref ref,
    uint64_t * length);

/** How to parse.  All zero is the default. */
typedef struct GPDF_ParseOptions {
  const GPDF_Limits * limits;      ///< NULL for gpdf_limits_default().
  GPDF_Diagnostics * diagnostics;  ///< Receives every diagnostic; may be NULL.
  GPDF_LengthResolver resolve_length; ///< For an indirect `/Length`; may be NULL.
  void * resolve_context;          ///< Passed to `resolve_length`.
} GPDF_ParseOptions;

/** What a parse gave. */
typedef struct GPDF_Parsed {
  const GPDF_Object * object; ///< The object, or NULL on failure.
  GPDF_Ref ref;               ///< Its identity, for an indirect object.
  size_t consumed;            ///< Bytes read, up to the end of the object.
  GPDF_Diagnostic failure;    ///< Why it failed; code ::GPDF_DIAG_NONE if not.
} GPDF_Parsed;

/**
 * Parse one direct object from the start of a buffer.
 *
 * White space and comments before it are skipped.  What follows it is left
 * alone: `consumed` says where it ends.  A stream cannot be parsed this way,
 * since every stream is an indirect object (7.3.8).
 *
 * On failure the arena may hold some parts already made; they go when it does.
 *
 * @param arena Receives the objects.
 * @param data The bytes; may be NULL only when `length` is 0.
 * @param length How many.
 * @param options How to parse, or NULL for the default.
 * @param out Receives the result; always written when `out` is not NULL.
 * @return ::GPDF_OK; ::GPDF_ERR_CORRUPT for bytes that are not an object;
 *   ::GPDF_ERR_LIMIT; ::GPDF_ERR_OOM; ::GPDF_ERR_INVALID.
 */
GPDF_API GPDF_Result gpdf_object_parse(GPDF_Arena * arena, const void * data,
    size_t length, const GPDF_ParseOptions * options, GPDF_Parsed * out);

/**
 * Parse one indirect object, `number generation obj ... endobj`, streams
 * included.
 *
 * As gpdf_object_parse(), and also ::GPDF_ERR_UNSUPPORTED for a stream whose
 * `/Length` is a reference when no resolver was given.
 */
GPDF_API GPDF_Result gpdf_indirect_object_parse(GPDF_Arena * arena,
    const void * data, size_t length, const GPDF_ParseOptions * options,
    GPDF_Parsed * out);

/**
 * Write an object in a canonical form of PDF syntax, for tests and for looking.
 *
 * Every byte of a string or name that is not printable ASCII is escaped, a real
 * is the shortest decimal that reads back as the same value and always has a
 * period, and entries keep their order.  Parsing the result of anything but a
 * stream gives an equal object.  A stream is written as its dictionary,
 * `stream`, its stored bytes and `endstream`.
 *
 * @param allocator Allocates the text; NULL for the default.
 * @param object What to write.
 * @param text Receives the text, followed by a zero byte that is not counted.
 *   Free it with the allocator's `free_fn`.
 * @param length Receives its length.
 */
GPDF_API GPDF_Result gpdf_object_dump(const GPDF_Allocator * allocator,
    const GPDF_Object * object, char ** text, size_t * length);

/** The bytes of a digest. */
#define GPDF_OBJECT_DIGEST_BYTES 32

/**
 * The SHA-256 of an object's canonical form.
 *
 * Two objects have the same digest when gpdf_object_dump() writes them alike, so
 * the order of dictionary entries counts, and references are not followed.
 *
 * @param allocator Holds the walk's own state; NULL for the default.
 * @param object What to digest.
 * @param digest Receives ::GPDF_OBJECT_DIGEST_BYTES bytes.
 */
GPDF_API GPDF_Result gpdf_object_digest(const GPDF_Allocator * allocator,
    const GPDF_Object * object, uint8_t * digest);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_OBJECT_H
