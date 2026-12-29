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
 * @file content.h
 *
 * The operators of a content stream (ISO 32000-1 7.8.2): a page's drawing, a
 * form, a pattern cell or an appearance, taken one operator at a time.
 */

#ifndef GHOTI_IO_GPDF_CONTENT_H
#define GHOTI_IO_GPDF_CONTENT_H

#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/macros.h>
#include <ghoti.io/pdf/page.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The most operands one operator may have; no operator of the standard
 * takes more than 33. */
#define GPDF_CONTENT_MAX_OPERANDS 64

/** A content stream being read. */
typedef struct GPDF_Content GPDF_Content;

/** One operator and what stands before it. */
typedef struct GPDF_Operation {
  /** The operator, followed by a zero byte; NULL at the end of the stream. */
  const char * name;
  size_t name_length; ///< Its length, which a zero byte inside would not show.
  /** The operands, in the order written. */
  const GPDF_Object * const * operands;
  size_t count;  ///< How many.
  size_t offset; ///< Where the operator starts in the data.
  /**
   * For an inline image, reported as the operator `BI` with its dictionary as
   * the one operand: the bytes between `ID` and `EI`, still encoded, within
   * the data given to gpdf_content_create().  NULL for every other operator.
   */
  const uint8_t * image;
  size_t image_length; ///< How many bytes of image data.
} GPDF_Operation;

/**
 * The bytes of a page's content: its streams decoded and joined, each followed
 * by a line feed.  A page with no content gives none.  An entry that is no
 * stream is passed over and reported.
 *
 * @param doc The document.
 * @param page A page of it.
 * @param allocator What the bytes are allocated with; NULL for the default.
 * @param out The bytes, to be freed with gpdf_decoded_clear() and
 *        `allocator`.
 * @return ::GPDF_OK; ::GPDF_ERR_INVALID for a NULL argument; the error of a
 *         stream that could not be read or decoded; ::GPDF_ERR_LIMIT past
 *         `max_decoded_bytes`.
 */
GPDF_API GPDF_Result gpdf_doc_page_content(GPDF_Doc * doc,
    const GPDF_Page * page, const GPDF_Allocator * allocator,
    GPDF_Decoded * out);

/**
 * Start reading content.
 *
 * @param allocator NULL for the default.
 * @param limits NULL for gpdf_limits_default().
 * @param diagnostics Receives what is wrong with the content; may be NULL.
 * @param data The content, which must outlast the reader.
 * @param length Its length.
 * @param out The reader, to be destroyed with gpdf_content_destroy().
 */
GPDF_API GPDF_Result gpdf_content_create(const GPDF_Allocator * allocator,
    const GPDF_Limits * limits, GPDF_Diagnostics * diagnostics,
    const void * data, size_t length, GPDF_Content ** out);

/** Free a reader.  NULL is allowed. */
GPDF_API void gpdf_content_destroy(GPDF_Content * content);

/**
 * The next operator.  Its name and operands last until the next call.
 *
 * What cannot be read is passed over and reported, and an operator whose
 * operands were damaged comes with the ones that could be read, so a caller
 * checks the number and the types of what it is given.  Operands with no
 * operator after them are dropped.
 *
 * @return ::GPDF_OK, with `name` NULL at the end; ::GPDF_ERR_INVALID for a
 *         NULL argument; ::GPDF_ERR_OOM.
 */
GPDF_API GPDF_Result gpdf_content_next(
    GPDF_Content * content, GPDF_Operation * out);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_CONTENT_H
