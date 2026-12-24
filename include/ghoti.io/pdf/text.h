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
 * @file text.h
 *
 * Text strings (ISO 32000-1, 7.9.2): the strings of a document that are meant
 * to be shown to people.
 */

#ifndef GHOTI_IO_GPDF_TEXT_H
#define GHOTI_IO_GPDF_TEXT_H

#include <ghoti.io/pdf/allocator.h>
#include <ghoti.io/pdf/core.h>
#include <ghoti.io/pdf/macros.h>

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * A text string as UTF-8.
 *
 * The bytes are UTF-16BE where they begin with FE FF (and little-endian where
 * they begin with FF FE, which some writers do), UTF-8 where they begin
 * with EF BB BF, and PDFDocEncoding otherwise.  The mark is not part of the
 * text, nor is a UTF-16 language escape.  What has no character becomes U+FFFD.
 * A zero byte of the string is a zero byte of the result, so take the length.
 *
 * @param allocator Allocates the text; NULL for the default.
 * @param bytes The string; may be NULL only when `length` is 0.
 * @param length How many bytes.
 * @param out Receives the text, followed by a zero byte that is not counted.
 *   Free it with the allocator's `free_fn`.
 * @param out_length Receives its length; may be NULL.
 * @return ::GPDF_OK, ::GPDF_ERR_INVALID, ::GPDF_ERR_LIMIT or ::GPDF_ERR_OOM.
 */
GPDF_API GPDF_Result gpdf_text_decode(const GPDF_Allocator * allocator,
    const void * bytes, size_t length, char ** out, size_t * out_length);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_TEXT_H
