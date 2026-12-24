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
 * @file limits.h
 *
 * Caps on what a file can ask the library to spend.
 *
 * A function that spends one of these holds to it and returns ::GPDF_ERR_LIMIT;
 * nothing is cut short to fit.  The object parser (object.h) and the filters
 * (filter.h) read the ones that apply to one object, and the document (doc.h)
 * those that apply to a file.  The rest wait for the parts of the library not
 * written yet.
 */

#ifndef GHOTI_IO_GPDF_LIMITS_H
#define GHOTI_IO_GPDF_LIMITS_H

#include <ghoti.io/pdf/macros.h>

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Caps on quantities a file can ask the library to spend.
 *
 * The numbers in a PDF are chosen by whoever wrote it. Fill the struct with
 * ::gpdf_limits_default and lower what the program does not need.
 */
typedef struct GPDF_Limits {
  /** Largest file read. */
  uint64_t max_file_bytes;
  /** Most indirect objects in one document. */
  uint32_t max_objects;
  /** Most cross-reference subsections and streams read. */
  uint32_t max_xref_sections;
  /** Most revisions followed through the chain of trailers. */
  uint32_t max_revisions;
  /** Deepest nesting of arrays and dictionaries, and of the page tree and other
   * trees. */
  uint32_t max_nesting;
  /** Longest string, after its escapes are decoded. */
  uint32_t max_string_bytes;
  /** Longest name, after its escapes are decoded. */
  uint32_t max_name_bytes;
  /** Most items in one array. */
  uint32_t max_array_items;
  /** Most entries in one dictionary. */
  uint32_t max_dict_entries;
  /** Longest filter chain on one stream. */
  uint32_t max_filters;
  /** Most bytes one stream may decode to, across its whole chain. */
  uint64_t max_stream_bytes;
  /** Most bytes all streams of one document may decode to. */
  uint64_t max_decoded_bytes;
  /** Most bytes of output for each byte of input, across a whole chain. */
  uint32_t max_expansion_ratio;
  /** Most objects in one object stream. */
  uint32_t max_object_stream_entries;
  /** Most pages in one document. */
  uint32_t max_pages;
  /**
   * Largest damaged file scanned for its objects.  A scan also gives up where
   * the objects that fail to parse cost several times the file's size.
   */
  uint64_t max_repair_scan_bytes;
  /**
   * The bytes that parsing objects may read and then throw away, on top of
   * twice the file's size: a read too small to hold its object, or an object
   * that does not parse.  gpdf_doc_trim() counts from zero again.  Past it an
   * object is still read where the first few kilobytes hold it, and is
   * ::GPDF_ERR_LIMIT where they do not.
   */
  uint64_t max_reread_bytes;
  /** Most bytes of parsed objects kept for reuse. */
  uint64_t max_cache_bytes;
  /** Largest signature value (CMS or certificate) read. */
  uint32_t max_signature_bytes;
  /** Most certificates taken from one document for verification. */
  uint32_t max_certificates;
  /** Most diagnostics kept for one document. */
  uint32_t max_diagnostics;
} GPDF_Limits;

/**
 * @brief Fill a caller's struct with the default limits.
 *
 * Every byte of the struct is written, so nothing of the caller's earlier
 * contents survives.
 *
 * @param limits The struct to fill; NULL does nothing.
 */
GPDF_API void gpdf_limits_default(GPDF_Limits * limits);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_LIMITS_H
