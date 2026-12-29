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
 * @file structure.h
 *
 * The logical structure of a tagged document (ISO 32000-1, 14.7): the order
 * its structure tree puts each page's marked content in.
 *
 * The tree is read once, when first asked, and what is given lasts until
 * gpdf_doc_free().  All are ::GPDF_ERR_MISMATCH for a locked document
 * (crypt.h).
 */

#ifndef GHOTI_IO_GPDF_STRUCTURE_H
#define GHOTI_IO_GPDF_STRUCTURE_H

#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/macros.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** One marked-content sequence of a page. */
typedef struct GPDF_MarkedContent {
  /** The content stream it is in: a form XObject's, or number 0 for the
   * page's own content. */
  GPDF_Ref stream;
  int32_t mcid; ///< Its `/MCID` in that stream.
} GPDF_MarkedContent;

/**
 * The marked content the structure tree gives a page, in the tree's order.
 *
 * An element's content is on the page its own `/Pg` names, or the reference
 * that lists it.  Content a tree names twice is listed where first met.
 * Artifacts are not in the tree, and neither is anything of an untagged
 * document: the count is then 0.
 *
 * @param doc The document.
 * @param page The page, from 0.
 * @param items Receives the sequences; NULL when there are none.
 * @param count Receives their number.
 * @return ::GPDF_OK; ::GPDF_ERR_INVALID for no such page; ::GPDF_ERR_LIMIT
 *   for a tree of more elements or content than `max_objects`; or an error of
 *   reading the document.
 */
GPDF_API GPDF_Result gpdf_doc_page_structure(GPDF_Doc * doc, size_t page,
    const GPDF_MarkedContent ** items, size_t * count);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_STRUCTURE_H
