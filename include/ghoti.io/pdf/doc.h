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
 * @file doc.h
 *
 * Reading a file (ISO 32000-1, 7.5): the header, the cross-reference tables and
 * streams of every revision, object streams, and the objects themselves.
 *
 * Loading reads the header, the end of the file, the chain of cross-reference
 * sections and the catalog.  Every other object is read when it is first asked
 * for, and kept.
 *
 * A damaged file is repaired unless GPDF_LoadOptions says `strict`.  Where the
 * chain of cross-reference sections cannot be read, or leads to no catalog, the
 * whole file is scanned for objects and a trailer is made for them: the last
 * definition of a number counts.  Where one entry does not lead to its object,
 * the object is looked for the same way, and is null if it is nowhere.  An
 * object that does not parse is read again leniently.  Every repair is reported
 * through gpdf_doc_diagnostics() and gpdf_doc_is_repaired().  A repair is a
 * guess: what it yields need not be what the writer of the file meant.
 *
 * An encrypted file is opened with the password given, or the empty one, and
 * then reads like any other; see crypt.h for one that neither opens.
 *
 * A document is used from one thread at a time.
 */

#ifndef GHOTI_IO_GPDF_DOC_H
#define GHOTI_IO_GPDF_DOC_H

#include <ghoti.io/pdf/allocator.h>
#include <ghoti.io/pdf/core.h>
#include <ghoti.io/pdf/crypt.h>
#include <ghoti.io/pdf/diag.h>
#include <ghoti.io/pdf/filter.h>
#include <ghoti.io/pdf/limits.h>
#include <ghoti.io/pdf/macros.h>
#include <ghoti.io/pdf/object.h>
#include <ghoti.io/pdf/source.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** A loaded document. */
typedef struct GPDF_Doc GPDF_Doc;

/** How to load.  All zero is the default. */
typedef struct GPDF_LoadOptions {
  const GPDF_Limits * limits; ///< NULL for gpdf_limits_default().
  /** Receives why a load failed, its offset a byte of the file; may be NULL. */
  GPDF_Diagnostic * failure;
  /** Refuse a damaged file instead of repairing it. */
  bool strict;
  /** The password of an encrypted file, in UTF-8; NULL for the empty one.  A
   * wrong one does not fail the load: the document is locked (crypt.h). */
  const char * password;
  size_t password_length; ///< Its length in bytes.
  /** What opens a public-key encrypted file (crypt.h); NULL for nothing.  One
   * that does not leaves the document locked. */
  const GPDF_Credential * credential;
} GPDF_LoadOptions;

/** What the cross-reference sections say of an object number. */
typedef enum {
  GPDF_ENTRY_FREE = 0,   ///< No object.
  GPDF_ENTRY_OFFSET,     ///< An object written in the file.
  GPDF_ENTRY_COMPRESSED, ///< An object inside an object stream.
  GPDF_ENTRY_KIND_COUNT  ///< Number of kinds; not itself one.
} GPDF_EntryKind;

/** One cross-reference entry, from the newest revision that has the number. */
typedef struct GPDF_Entry {
  GPDF_EntryKind kind;
  uint16_t generation; ///< 0 for a compressed object.
  uint64_t offset;     ///< The byte of the file, for ::GPDF_ENTRY_OFFSET.
  uint32_t stream;     ///< The object stream's number, for a compressed one.
  uint32_t index;      ///< Its place in that stream.
} GPDF_Entry;

/**
 * Load a document.
 *
 * @param allocator Allocates everything the document holds; NULL for the
 *   default.  It must outlive the document.
 * @param source The file.  It is borrowed and must outlive the document.
 * @param options How to load, or NULL for the default.
 * @param out Receives the document.
 * @return ::GPDF_OK; ::GPDF_ERR_FORMAT for bytes with no `%PDF-` header;
 *   ::GPDF_ERR_CORRUPT; ::GPDF_ERR_LIMIT; ::GPDF_ERR_OOM; ::GPDF_ERR_IO;
 *   ::GPDF_ERR_UNSUPPORTED for a cross-reference stream whose filter is not
 *   decoded; ::GPDF_ERR_INVALID.  A file with no header that repair can make
 *   nothing of is ::GPDF_ERR_FORMAT.
 */
GPDF_API GPDF_Result gpdf_doc_load(const GPDF_Allocator * allocator,
    GPDF_Source * source, const GPDF_LoadOptions * options, GPDF_Doc ** out);

/** Free a document and every object it gave.  NULL is allowed. */
GPDF_API void gpdf_doc_free(GPDF_Doc * doc);

/** What has been reported of this document so far; NULL for NULL.  Offsets are
 * bytes of the file. */
GPDF_API const GPDF_Diagnostics * gpdf_doc_diagnostics(const GPDF_Doc * doc);

/**
 * Whether anything had to be repaired so far.  Objects are read on demand, so a
 * damaged one is only known once it has been asked for.  False for NULL.
 */
GPDF_API bool gpdf_doc_is_repaired(const GPDF_Doc * doc);

/** The version the header states, such as 1 and 7. */
GPDF_API GPDF_Result gpdf_doc_header_version(const GPDF_Doc * doc,
    unsigned * major, unsigned * minor);

/** The newest trailer: a dictionary, or a cross-reference stream's. */
GPDF_API const GPDF_Object * gpdf_doc_trailer(const GPDF_Doc * doc);

/** Whether the trailer has an `/Encrypt` entry. */
GPDF_API bool gpdf_doc_is_encrypted(const GPDF_Doc * doc);

/** One more than the largest object number with an entry. */
GPDF_API uint32_t gpdf_doc_object_limit(const GPDF_Doc * doc);

/**
 * The entry for an object number; ::GPDF_ENTRY_FREE when there is none.
 *
 * This is what the file says, for looking into the file.  Changes made with
 * edit.h do not show: gpdf_doc_resolve() gives an object as it now is, and
 * gpdf_doc_object_limit() counts what was added.
 */
GPDF_API GPDF_Result gpdf_doc_entry(const GPDF_Doc * doc, uint32_t number,
    GPDF_Entry * out);

/**
 * The object a reference names.
 *
 * A reference to an object that is free, absent or of another generation gives
 * the null object (7.3.10).  The object is as written: if it is itself a
 * reference, or holds some, they are not followed.
 *
 * The object lasts until gpdf_doc_trim() or gpdf_doc_free().
 *
 * @return ::GPDF_OK; ::GPDF_ERR_CORRUPT when the entry does not lead to the
 *   object, the object cannot be parsed, or reading it needs itself;
 *   ::GPDF_ERR_LIMIT, among other things when what is kept has reached
 *   `max_cache_bytes`; ::GPDF_ERR_UNSUPPORTED; ::GPDF_ERR_OOM; ::GPDF_ERR_IO;
 *   ::GPDF_ERR_INVALID.
 */
GPDF_API GPDF_Result gpdf_doc_resolve(GPDF_Doc * doc, GPDF_Ref ref,
    const GPDF_Object ** out);

/**
 * An object with references followed: `object` itself unless it is a reference.
 * A chain of references that returns to itself is ::GPDF_ERR_CORRUPT.
 */
GPDF_API GPDF_Result gpdf_doc_get(GPDF_Doc * doc, const GPDF_Object * object,
    const GPDF_Object ** out);

/**
 * The value of a key of a dictionary or stream, references followed.  The null
 * object when there is no such entry.
 */
GPDF_API GPDF_Result gpdf_doc_dictionary_get(GPDF_Doc * doc,
    const GPDF_Object * dictionary, const char * key, const GPDF_Object ** out);

/**
 * gpdf_stream_decode() for a stream of this document: references in its filter
 * entries are followed, and the document's decoded total is held to
 * `max_decoded_bytes`.  Release the result with gpdf_decoded_clear() and the
 * allocator the document was loaded with.
 */
GPDF_API GPDF_Result gpdf_doc_stream_decode(GPDF_Doc * doc,
    const GPDF_Object * stream, GPDF_Decoded * out);

/**
 * What the document allocates with, which releases what it gives: the
 * allocator it was loaded or created with, or the default one.  NULL for no
 * document.
 */
GPDF_API const GPDF_Allocator * gpdf_doc_allocator(const GPDF_Doc * doc);

/** The bytes kept for objects read, which `max_cache_bytes` bounds: at most one
 * object over it. */
GPDF_API uint64_t gpdf_doc_cached_bytes(const GPDF_Doc * doc);

/**
 * Forget every object read, and count decoded bytes from zero again.
 *
 * Every object this document has given, except the trailer, is gone: use none
 * of them again.  For a caller walking a file larger than the cache.
 */
GPDF_API GPDF_Result gpdf_doc_trim(GPDF_Doc * doc);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_DOC_H
