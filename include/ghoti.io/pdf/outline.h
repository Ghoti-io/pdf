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
 * @file outline.h
 *
 * Destinations (ISO 32000-1, 12.3.2), named destinations, and the outline, or
 * bookmarks (12.3.3).
 *
 * The outline and the named destinations are read when first asked for, and
 * copied: what these functions give lasts until gpdf_doc_free(), whatever is
 * trimmed.  Nothing an outline points at is opened or run.
 *
 * All are ::GPDF_ERR_MISMATCH for a locked document (crypt.h).
 */

#ifndef GHOTI_IO_GPDF_OUTLINE_H
#define GHOTI_IO_GPDF_OUTLINE_H

#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/macros.h>
#include <ghoti.io/pdf/page.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** How a destination fits the page into the window. */
typedef enum {
  GPDF_DESTINATION_NONE = 0, ///< There is no destination.
  GPDF_DESTINATION_XYZ,      ///< `left`, `top` and `zoom`.
  GPDF_DESTINATION_FIT,      ///< The page.
  GPDF_DESTINATION_FITH,     ///< The width, at `top`.
  GPDF_DESTINATION_FITV,     ///< The height, at `left`.
  GPDF_DESTINATION_FITR,     ///< The rectangle of the four sides.
  GPDF_DESTINATION_FITB,     ///< The bounding box of the content.
  GPDF_DESTINATION_FITBH,    ///< Its width, at `top`.
  GPDF_DESTINATION_FITBV,    ///< Its height, at `left`.
  GPDF_DESTINATION_KIND_COUNT ///< Number of kinds; not itself one.
} GPDF_DestinationKind;

#define GPDF_DESTINATION_LEFT 1u   ///< `left` is given.
#define GPDF_DESTINATION_BOTTOM 2u ///< `bottom` is given.
#define GPDF_DESTINATION_RIGHT 4u  ///< `right` is given.
#define GPDF_DESTINATION_TOP 8u    ///< `top` is given.
#define GPDF_DESTINATION_ZOOM 16u  ///< `zoom` is given.

/** A place in the document. */
typedef struct GPDF_Destination {
  GPDF_DestinationKind kind;
  size_t page;       ///< ::GPDF_NO_PAGE when it names none of the pages.
  GPDF_Ref page_ref; ///< What it names; number 0 when not a reference.
  unsigned given;    ///< Which of the numbers below the file states.
  double left;
  double bottom;
  double right;
  double top;
  double zoom;
} GPDF_Destination;

/**
 * Read a destination: an array, the name or string of a named one, or a
 * dictionary with `/D`.  What leads nowhere gives ::GPDF_DESTINATION_NONE.
 */
GPDF_API GPDF_Result gpdf_doc_destination(GPDF_Doc * doc,
    const GPDF_Object * object, GPDF_Destination * out);

/** How many named destinations there are. */
GPDF_API GPDF_Result gpdf_doc_named_count(GPDF_Doc * doc, size_t * out);

/**
 * A named destination, in the order of the bytes of the names.
 *
 * @param doc The document.
 * @param index Which, from 0.
 * @param name Receives the name's bytes, followed by a zero byte.
 * @param length Receives their number.
 * @param destination Receives where it goes.
 */
GPDF_API GPDF_Result gpdf_doc_named_destination(GPDF_Doc * doc, size_t index,
    const uint8_t ** name, size_t * length, GPDF_Destination * destination);

/** One entry of the outline. */
typedef struct GPDF_OutlineItem {
  uint32_t level;     ///< 0 at the top.
  const char * title; ///< UTF-8, followed by a zero byte.
  size_t title_length;
  /** From `/Dest`, or from a `GoTo` action. */
  GPDF_Destination destination;
  const char * action; ///< The type of its action, such as `URI`, or NULL.
  const uint8_t * uri; ///< For a `URI` action, its bytes; else NULL.
  size_t uri_length;
  bool open;   ///< Its children are shown.
  bool italic;
  bool bold;
  double color[3]; ///< Red, green and blue of the title, 0 to 1.
  GPDF_Ref ref;    ///< Number 0 for an item written inside another.
} GPDF_OutlineItem;

/**
 * How many outline entries there are.  They are in reading order, each before
 * its children.
 */
GPDF_API GPDF_Result gpdf_doc_outline_count(GPDF_Doc * doc, size_t * out);

/** An outline entry, or ::GPDF_ERR_INVALID past the last. */
GPDF_API GPDF_Result gpdf_doc_outline_item(GPDF_Doc * doc, size_t index,
    const GPDF_OutlineItem ** out);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_OUTLINE_H
