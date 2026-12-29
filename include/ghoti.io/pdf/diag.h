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
 * @file diag.h
 *
 * What was wrong with the input, and where.
 *
 * A diagnostic is a code and a byte offset.  Some report input the library
 * accepted although the specification does not allow it; the rest say why it
 * refused.  Nothing is dropped or repaired without one.
 *
 * A collector keeps the first `max` diagnostics and counts the rest.  The one
 * that explains a refusal is also returned with the refusal itself, so a full
 * collector never loses it.
 */

#ifndef GHOTI_IO_GPDF_DIAG_H
#define GHOTI_IO_GPDF_DIAG_H

#include <ghoti.io/pdf/allocator.h>
#include <ghoti.io/pdf/core.h>
#include <ghoti.io/pdf/macros.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Diagnostic codes. */
typedef enum {
  GPDF_DIAG_NONE = 0,          ///< Nothing to report.

  /* Accepted, although the specification does not allow it. */
  GPDF_DIAG_NAME_BAD_ESCAPE,   ///< `#` in a name without two hex digits; kept as written.
  GPDF_DIAG_NAME_NUL,          ///< A name holds `#00`; the zero byte is kept.
  GPDF_DIAG_DUPLICATE_KEY,     ///< A dictionary repeats a key; the last one is used.
  GPDF_DIAG_STREAM_CR,         ///< `stream` is followed by a carriage return alone.
  GPDF_DIAG_MISSING_ENDOBJ,    ///< An indirect object has no `endobj`.
  GPDF_DIAG_INTEGER_AS_REAL,   ///< An integer too large for 64 bits, read as a real.

  /* Accepted by gpdf_stream_decode(): the bytes are what could be recovered. */
  GPDF_DIAG_FILTER_TRUNCATED,  ///< The data ends before its filter says it does.
  GPDF_DIAG_FILTER_DAMAGED,    ///< The data is damaged part way; the rest is lost.

  GPDF_DIAG_FILTER_ABBREVIATION, ///< A filter goes by the short name an inline
                                 ///< image uses (8.9.7).

  /* Accepted by a document, though not written as specified. */
  GPDF_DIAG_HEADER_OFFSET,     ///< Bytes come before `%PDF-`.
  GPDF_DIAG_XREF_SHAPE,        ///< A cross-reference section is not as specified.
  GPDF_DIAG_XREF_BEYOND_SIZE,  ///< Objects at or above `/Size` are ignored.
  /* Repaired. */
  GPDF_DIAG_XREF_REBUILT,      ///< The cross-reference was rebuilt by scanning.
  GPDF_DIAG_OBJECT_RELOCATED,  ///< An object was found by scanning.
  GPDF_DIAG_OBJECT_MISSING,    ///< An entry's object is nowhere; it reads as null.
  GPDF_DIAG_STREAM_RECOVERED,  ///< A stream's end was taken from `endstream`.

  /* Pages and what else is built on the objects. */
  GPDF_DIAG_PAGE_TREE,         ///< A node of the page tree is not one.
  GPDF_DIAG_PAGE_COUNT,        ///< A `/Count` of the page tree is wrong.
  GPDF_DIAG_PAGE_BOX,          ///< A page box is missing or unusable.
  GPDF_DIAG_PAGE_ATTRIBUTE,    ///< `/Rotate` or `/UserUnit` is unusable.
  GPDF_DIAG_TREE_CYCLE,        ///< A tree returns to itself.
  GPDF_DIAG_TREE_BROKEN,       ///< An entry of a tree makes no sense.

  /* A document refused. */
  GPDF_DIAG_NOT_PDF,           ///< No `%PDF-` header.
  GPDF_DIAG_NO_STARTXREF,      ///< No `startxref` and offset at the end.
  GPDF_DIAG_XREF_BROKEN,       ///< The cross-reference chain cannot be read.
  GPDF_DIAG_XREF_LOOP,         ///< The chain returns to a section already read.
  GPDF_DIAG_OBJECT_MISPLACED,  ///< An entry does not lead to its object.
  GPDF_DIAG_OBJECT_STREAM,     ///< An object stream makes no sense.
  GPDF_DIAG_OBJECT_CYCLE,      ///< Reading an object needs the object itself.
  GPDF_DIAG_NO_CATALOG,        ///< `/Root` does not lead to a dictionary.
  GPDF_DIAG_ENCRYPTED,         ///< It is encrypted, and no password has opened it.

  /* Refused. */
  GPDF_DIAG_FILTER_DATA,       ///< Data its filter cannot decode.
  GPDF_DIAG_FILTER_PARAMETERS, ///< `/Filter` or `/DecodeParms` makes no sense.
  GPDF_DIAG_FILTER_UNKNOWN,    ///< A filter the library does not decode.
  GPDF_DIAG_FILTER_UNRESOLVED, ///< A reference in them could not be followed.
  GPDF_DIAG_EXTERNAL_STREAM,   ///< The data is in another file, which is not opened.
  GPDF_DIAG_UNEXPECTED_END,    ///< The input ends inside an object.
  GPDF_DIAG_UNEXPECTED_TOKEN,  ///< A delimiter or keyword where an object belongs.
  GPDF_DIAG_UNKNOWN_KEYWORD,   ///< A word that is not an object or a keyword.
  GPDF_DIAG_BAD_HEX_DIGIT,     ///< A hexadecimal string holds another character.
  GPDF_DIAG_KEY_NOT_NAME,      ///< A dictionary key is not a name.
  GPDF_DIAG_NUMBER_RANGE,      ///< A number outside what can be held.
  GPDF_DIAG_BAD_OBJECT_HEADER, ///< Not `number generation obj`.
  GPDF_DIAG_STREAM_KEYWORD,    ///< `stream` is not followed by an end of line.
  GPDF_DIAG_STREAM_LENGTH,     ///< `/Length` is absent, not a length, or past the end.
  GPDF_DIAG_STREAM_END,        ///< No `endstream` where `/Length` says it is.
  GPDF_DIAG_LENGTH_UNRESOLVED, ///< `/Length` is a reference that could not be followed.

  /* Refused because a limit of ::GPDF_Limits was exceeded. */
  GPDF_DIAG_LIMIT_INPUT,         ///< `max_file_bytes`.
  GPDF_DIAG_LIMIT_NESTING,       ///< `max_nesting`.
  GPDF_DIAG_LIMIT_STRING,        ///< `max_string_bytes`.
  GPDF_DIAG_LIMIT_NAME,          ///< `max_name_bytes`.
  GPDF_DIAG_LIMIT_ARRAY,         ///< `max_array_items`.
  GPDF_DIAG_LIMIT_DICT,          ///< `max_dict_entries`.
  GPDF_DIAG_LIMIT_STREAM,        ///< `max_stream_bytes`.
  GPDF_DIAG_LIMIT_OBJECT_NUMBER, ///< `max_objects`.
  GPDF_DIAG_LIMIT_FILTERS,       ///< `max_filters`.
  GPDF_DIAG_LIMIT_RATIO,         ///< `max_expansion_ratio`.
  GPDF_DIAG_LIMIT_TOTAL,         ///< `max_decoded_bytes`.

  GPDF_DIAG_LIMIT_XREF_SECTIONS, ///< `max_xref_sections`.
  GPDF_DIAG_LIMIT_REVISIONS,     ///< `max_revisions`.
  GPDF_DIAG_LIMIT_OBJECT_STREAM, ///< `max_object_stream_entries`.
  GPDF_DIAG_LIMIT_CACHE,         ///< `max_cache_bytes`.
  GPDF_DIAG_LIMIT_REPAIR,        ///< `max_repair_scan_bytes`.
  GPDF_DIAG_LIMIT_PAGES,         ///< `max_pages`.
  GPDF_DIAG_LIMIT_ENTRIES,       ///< `max_objects`, for the entries of a tree.

  GPDF_DIAG_SIGNED,              ///< A rewrite would break a signature.
  GPDF_DIAG_SAVE_OBJECT_LOST,    ///< Unreadable, and written as null.
  GPDF_DIAG_SAVE_REPAIRED,       ///< Repaired, so nothing can be appended.
  GPDF_DIAG_COLLISION,           ///< An import refused for a shared name.
  GPDF_DIAG_LIMIT_REREAD,        ///< `max_reread_bytes`.
  GPDF_DIAG_XMP,                 ///< The XMP metadata cannot be read.
  GPDF_DIAG_SAVE_SANITIZED,      ///< Sanitized, so nothing can be appended.
  GPDF_DIAG_XFA,                 ///< An XFA form, which is kept and not read.
  GPDF_DIAG_POSTSCRIPT,          ///< A PostScript XObject, which is not run.
  GPDF_DIAG_SECURITY_HANDLER,    ///< Encrypted in a way that is not understood.
  GPDF_DIAG_DECRYPT,             ///< A string or stream did not decrypt cleanly.
  GPDF_DIAG_PERMISSIONS,         ///< `/Perms` does not agree with `/P`.
  GPDF_DIAG_IMPORT_METADATA,     ///< Info and XMP of an import left behind.
  GPDF_DIAG_IMPORT_VIEWER,       ///< A viewer preference of one left behind.
  GPDF_DIAG_IMPORT_ACTION,       ///< An action or script of one left behind.
  GPDF_DIAG_IMPORT_OUTPUT_INTENT, ///< Its output intents left behind.
  GPDF_DIAG_IMPORT_XFA,          ///< An XFA form left behind or removed.
  GPDF_DIAG_IMPORT_THREAD,       ///< An article thread lost beads, or all.
  GPDF_DIAG_IMPORT_DECRYPTED,    ///< Pages of an encrypted file, now in clear.
  GPDF_DIAG_APPEARANCE_REMOVED,  ///< A stale appearance was taken out.
  GPDF_DIAG_SAVE_ENCRYPTION,     ///< Appending cannot change the encryption.
  GPDF_DIAG_SAVE_WEAK,           ///< Weak encryption is written only on request.
  GPDF_DIAG_SAVE_LINEARIZE,      ///< The document cannot be linearized.
  GPDF_DIAG_CONTENT_SYNTAX,      ///< Part of a content stream cannot be read.
  GPDF_DIAG_CONTENT_OPERANDS,    ///< Operands with no operator to take them.

  GPDF_DIAG_CODE_COUNT         ///< Number of codes; not itself one.
} GPDF_DiagnosticCode;

/** One diagnostic. */
typedef struct GPDF_Diagnostic {
  GPDF_DiagnosticCode code; ///< What.
  uint64_t offset;          ///< The byte of the input it was found at.
} GPDF_Diagnostic;

/** A collection of diagnostics. */
typedef struct GPDF_Diagnostics GPDF_Diagnostics;

/**
 * Create an empty collector.
 *
 * @param allocator The allocator, or NULL for the default.  It must outlive the
 *   collector.
 * @param max The most diagnostics kept, as in ::GPDF_Limits `max_diagnostics`.
 * @param out Receives the collector.
 * @return ::GPDF_OK, ::GPDF_ERR_INVALID or ::GPDF_ERR_OOM.
 */
GPDF_API GPDF_Result gpdf_diagnostics_create(const GPDF_Allocator * allocator,
    uint32_t max, GPDF_Diagnostics ** out);

/** Free a collector.  NULL is allowed. */
GPDF_API void gpdf_diagnostics_destroy(GPDF_Diagnostics * diagnostics);

/** How many diagnostics are held. */
GPDF_API size_t gpdf_diagnostics_count(const GPDF_Diagnostics * diagnostics);

/** How many were reported and not held, for the cap or for want of memory. */
GPDF_API size_t gpdf_diagnostics_dropped(const GPDF_Diagnostics * diagnostics);

/** The diagnostic at an index, or NULL past the last. */
GPDF_API const GPDF_Diagnostic * gpdf_diagnostics_get(
    const GPDF_Diagnostics * diagnostics, size_t index);

/** A short description of a code; never NULL. */
GPDF_API const char * gpdf_diagnostic_string(GPDF_DiagnosticCode code);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_DIAG_H
