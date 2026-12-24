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
 * @file encode.h
 * The filters this library writes (ISO 32000-1, 7.4): Flate, ASCIIHex, ASCII85
 * and the PNG predictors.
 *
 * The same bytes give the same result.
 */

#ifndef GHOTI_IO_GPDF_ENCODE_H
#define GHOTI_IO_GPDF_ENCODE_H

#include <ghoti.io/pdf/allocator.h>
#include <ghoti.io/pdf/core.h>
#include <ghoti.io/pdf/macros.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** What to encode with. */
typedef enum {
  GPDF_ENCODE_FLATE = 0, ///< For `FlateDecode`.
  GPDF_ENCODE_ASCII_HEX, ///< For `ASCIIHexDecode`, end marker included.
  GPDF_ENCODE_ASCII85,   ///< For `ASCII85Decode`, end marker included.
  GPDF_ENCODE_COUNT      ///< Number of values; not itself one.
} GPDF_Encoding;

/**
 * Encode bytes.
 *
 * @param allocator Allocates the result; NULL for the default.
 * @param encoding What with.
 * @param data The bytes; may be NULL only when `length` is 0.
 * @param length How many.
 * @param out Receives the result; free it with the allocator's `free_fn`.
 * @param out_length Receives its length.
 * @return ::GPDF_OK, ::GPDF_ERR_INVALID, ::GPDF_ERR_LIMIT for a result too
 *   large to count, or ::GPDF_ERR_OOM.
 */
GPDF_API GPDF_Result gpdf_encode(const GPDF_Allocator * allocator,
    GPDF_Encoding encoding, const void * data, size_t length, uint8_t ** out,
    size_t * out_length);

/**
 * Apply the PNG predictors before Flate, as `/Predictor 15` says: each row has
 * a byte naming its filter, chosen row by row.
 *
 * @param allocator Allocates the result; NULL for the default.
 * @param colors `/Colors`, at least 1.
 * @param bits `/BitsPerComponent`: 1, 2, 4, 8 or 16.
 * @param columns `/Columns`, at least 1.
 * @param data The rows; may be NULL only when `length` is 0.
 * @param length A whole number of rows.
 * @param out Receives the result; free it with the allocator's `free_fn`.
 * @param out_length Receives its length.
 * @return ::GPDF_OK; ::GPDF_ERR_INVALID, among other things for a part of a
 *   row; ::GPDF_ERR_LIMIT; ::GPDF_ERR_OOM.
 */
GPDF_API GPDF_Result gpdf_encode_png_predictor(
    const GPDF_Allocator * allocator, uint32_t colors, uint32_t bits,
    uint32_t columns, const void * data, size_t length, uint8_t ** out,
    size_t * out_length);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_ENCODE_H
