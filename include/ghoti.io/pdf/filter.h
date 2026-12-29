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
 * @file filter.h
 *
 * Decoding a stream (ISO 32000-1, 7.4).
 *
 * FlateDecode, LZWDecode, ASCII85Decode, ASCIIHexDecode and RunLengthDecode are
 * undone, with the TIFF and PNG predictors.  An image filter (CCITTFaxDecode,
 * DCTDecode, JBIG2Decode, JPXDecode) is not: decoding stops in front of it, and
 * the bytes are handed over still encoded.  Writing is encode.h.
 *
 * Data that ends early or is damaged part way gives the bytes recovered, and a
 * diagnostic says so.  A limit is different: it gives no bytes at all, because
 * what a bomb had produced when it was stopped is not the stream.
 *
 * In the diagnostics of this file the offset is the position of the filter in
 * the stream's chain, from 0, not a byte of the input.
 */

#ifndef GHOTI_IO_GPDF_FILTER_H
#define GHOTI_IO_GPDF_FILTER_H

#include <ghoti.io/pdf/allocator.h>
#include <ghoti.io/pdf/core.h>
#include <ghoti.io/pdf/diag.h>
#include <ghoti.io/pdf/limits.h>
#include <ghoti.io/pdf/macros.h>
#include <ghoti.io/pdf/object.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The filters this library names. */
typedef enum {
  GPDF_FILTER_NONE = 0,   ///< No filter.
  GPDF_FILTER_CCITT_FAX,  ///< `CCITTFaxDecode`.
  GPDF_FILTER_DCT,        ///< `DCTDecode`.
  GPDF_FILTER_JBIG2,      ///< `JBIG2Decode`.
  GPDF_FILTER_JPX,        ///< `JPXDecode`.
  GPDF_FILTER_KIND_COUNT  ///< Number of values; not itself one.
} GPDF_ImageFilter;

/**
 * Follow a reference found in `/Filter` or `/DecodeParms`.
 *
 * Return ::GPDF_OK and set `*out`, which must stay valid until the decoding
 * returns, or an error, which refuses the stream.
 */
typedef GPDF_Result (*GPDF_ObjectResolver)(void * context, GPDF_Ref ref,
    const GPDF_Object ** out);

/** How to decode.  All zero is the default. */
typedef struct GPDF_DecodeOptions {
  const GPDF_Allocator * allocator; ///< NULL for the default.
  const GPDF_Limits * limits;       ///< NULL for gpdf_limits_default().
  GPDF_Diagnostics * diagnostics;   ///< Receives every diagnostic; may be NULL.
  GPDF_ObjectResolver resolve;      ///< For indirect values; may be NULL.
  void * resolve_context;           ///< Passed to `resolve`.
  /**
   * A running count of decoded bytes, held to `max_decoded_bytes` across the
   * calls that share it; NULL to hold each call to it alone.
   */
  uint64_t * decoded_total;
} GPDF_DecodeOptions;

/** What a decoding gave. */
typedef struct GPDF_Decoded {
  uint8_t * data; ///< The bytes, followed by a zero byte not counted.
  size_t length;  ///< How many.
  /** The image filter the bytes are still encoded with, or
   * ::GPDF_FILTER_NONE. */
  GPDF_ImageFilter stopped;
  /** That filter's position in the chain. */
  size_t stopped_index;
  /** That filter's `/DecodeParms` dictionary, or NULL. */
  const GPDF_Object * parameters;
  GPDF_Diagnostic failure; ///< Why it failed; code ::GPDF_DIAG_NONE if not.
} GPDF_Decoded;

/**
 * Decode a stream's bytes through its filters.
 *
 * The chain is bounded as a whole: in length by `max_filters`, and at every
 * step by `max_stream_bytes`, by `max_expansion_ratio` times the stored length,
 * and by what `max_decoded_bytes` has left.
 *
 * @param stream A stream object.
 * @param options How to decode, or NULL for the default.
 * @param out Receives the result; always written when it is not NULL.  Release
 *   it with gpdf_decoded_clear().
 * @return ::GPDF_OK; ::GPDF_ERR_CORRUPT for a chain or parameters that make no
 *   sense, or data of which nothing could be decoded; ::GPDF_ERR_UNSUPPORTED for
 *   a filter not known, an external stream, or a named crypt filter;
 *   ::GPDF_ERR_LIMIT; ::GPDF_ERR_OOM; ::GPDF_ERR_INVALID.
 */
GPDF_API GPDF_Result gpdf_stream_decode(const GPDF_Object * stream,
    const GPDF_DecodeOptions * options, GPDF_Decoded * out);

/**
 * Decode an inline image's bytes (8.9.7): as gpdf_stream_decode(), with the
 * filters taken from `/F` or `/Filter` and their parameters from `/DP` or
 * `/DecodeParms`.
 *
 * @param dictionary The image's dictionary, as the content reader gives it.
 * @param data The bytes between `ID` and `EI`; NULL only with no length.
 */
GPDF_API GPDF_Result gpdf_inline_image_decode(const GPDF_Object * dictionary,
    const void * data, size_t length, const GPDF_DecodeOptions * options,
    GPDF_Decoded * out);

/**
 * Free the bytes of a result and zero it.
 *
 * @param decoded The result; NULL is allowed.
 * @param allocator The one in the options that decoded it; NULL for the
 *   default.
 */
GPDF_API void gpdf_decoded_clear(GPDF_Decoded * decoded,
    const GPDF_Allocator * allocator);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_FILTER_H
