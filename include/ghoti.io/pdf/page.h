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
 * @file page.h
 *
 * Pages (ISO 32000-1, 7.7.3 and 14.11.2) and their labels (12.4.2).
 *
 * The page tree is walked when a page is first asked for.  A tree that returns
 * to itself, a kid that is no dictionary and a wrong `/Count` are reported
 * through gpdf_doc_diagnostics(); the pages are those the walk finds.  With
 * `strict`, the first two are ::GPDF_ERR_CORRUPT.
 */

#ifndef GHOTI_IO_GPDF_PAGE_H
#define GHOTI_IO_GPDF_PAGE_H

#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/macros.h>

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** No page. */
#define GPDF_NO_PAGE ((size_t)-1)

/** A rectangle in default user space, `left <= right` and `bottom <= top`. */
typedef struct GPDF_Rect {
  double left;
  double bottom;
  double right;
  double top;
} GPDF_Rect;

/** One page, with what it inherits filled in. */
typedef struct GPDF_Page {
  GPDF_Ref ref; ///< Number 0 for a page written inside its parent.
  /** The page dictionary.  It and `resources` last until gpdf_doc_trim(). */
  const GPDF_Object * dictionary;
  /** `/Resources`, its own or inherited; the null object when there is none. */
  const GPDF_Object * resources;
  GPDF_Rect media; ///< US Letter where the file gives none that can be used.
  GPDF_Rect crop;  ///< Within `media`; `media` by default.
  GPDF_Rect bleed; ///< Within `media`; `crop` by default.
  GPDF_Rect trim;  ///< Within `media`; `crop` by default.
  GPDF_Rect art;   ///< Within `media`; `crop` by default.
  int rotate;      ///< Degrees clockwise when shown: 0, 90, 180 or 270.
  double user_unit; ///< Size of a unit, in 1/72 inch.
} GPDF_Page;

/**
 * How many pages the document has.
 *
 * @return ::GPDF_OK; ::GPDF_ERR_CORRUPT; ::GPDF_ERR_LIMIT past `max_pages` or
 *   `max_nesting`; ::GPDF_ERR_UNSUPPORTED; ::GPDF_ERR_OOM; ::GPDF_ERR_IO;
 *   ::GPDF_ERR_INVALID.
 */
GPDF_API GPDF_Result gpdf_doc_page_count(GPDF_Doc * doc, size_t * out);

/** The page at an index from 0.  ::GPDF_ERR_INVALID past the last. */
GPDF_API GPDF_Result gpdf_doc_page(GPDF_Doc * doc, size_t index,
    GPDF_Page * out);

/** Which page a reference names: the first that is it, or ::GPDF_NO_PAGE. */
GPDF_API GPDF_Result gpdf_doc_page_index(GPDF_Doc * doc, GPDF_Ref ref,
    size_t * out);

/**
 * What a viewer calls a page, as UTF-8: by `/PageLabels`, or the number of the
 * page counted from 1 where the document labels none.
 *
 * @param doc The document.
 * @param index The page, from 0.
 * @param out Receives the label, followed by a zero byte.  Free it with the
 *   `free_fn` of the allocator the document was loaded with.
 * @param length Receives its length; may be NULL.
 */
GPDF_API GPDF_Result gpdf_doc_page_label(GPDF_Doc * doc, size_t index,
    char ** out, size_t * length);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_PAGE_H
