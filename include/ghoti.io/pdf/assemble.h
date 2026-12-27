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
 * @file assemble.h
 * Making documents from pages: a new document, pages taken from another, pages
 * removed and moved.
 *
 * Splitting is a new document with some of another's pages imported into it,
 * and merging is the same with all the pages of each in turn.
 *
 * These are changes like those of edit.h, and are saved the same way.  The
 * page tree of a document they change is rewritten as one node holding every
 * page, each with what it used to inherit written on it.
 *
 * Importing carries what the pages use and also what the document says about
 * them: form fields, named destinations, outline items, page labels, layers,
 * the structure tree, the article threads through them, and, when every page
 * is taken, the attachments.  Where a name of the source is already one of the
 * destination, GPDF_ImportOptions says what happens.
 *
 * What the document says of itself is one, so the destination's stands where it
 * has one, and a `GPDF_DIAG_IMPORT_*` diagnostic in the destination says that
 * the source's was left behind:
 *
 * - The document information and XMP metadata come together, when the
 *   destination has neither.
 * - Each viewer preference the destination lacks comes.  `/PrintPageRange`
 *   names pages by number, so it comes only with all of them into an empty
 *   document.
 * - An open action comes when the destination has none and it leads to a page
 *   taken; one that is not a jump comes only with all the pages, as do the
 *   document's other actions (`/AA`).
 * - Output intents come when the destination has none.
 * - An XFA form comes only with all of a document whose form is the only one;
 *   one the destination has goes when another form is brought.
 * - The document's scripts come with all the pages or with form fields.
 *
 * Nothing of an encrypted source is encrypted unless the destination is saved
 * so, which a diagnostic says too.
 *
 * After any result but ::GPDF_OK the destination may be partly changed: free
 * it rather than save it.  A collision refused by the options is found before
 * anything is changed.
 */

#ifndef GHOTI_IO_GPDF_ASSEMBLE_H
#define GHOTI_IO_GPDF_ASSEMBLE_H

#include <ghoti.io/pdf/allocator.h>
#include <ghoti.io/pdf/core.h>
#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/macros.h>

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** What happens to a name of the source that the destination already uses. */
typedef enum GPDF_Collision {
  GPDF_COLLISION_RENAME = 0, ///< The incoming one gets `_2`, `_3`, ...
  GPDF_COLLISION_KEEP,       ///< The destination's stands for both.
  GPDF_COLLISION_REFUSE,     ///< The import fails with ::GPDF_ERR_INVALID.
  GPDF_COLLISION_MODE_COUNT
} GPDF_Collision;

/** How to import.  All zero is the default. */
typedef struct GPDF_ImportOptions {
  /**
   * Root form fields of the same name, which a viewer would take for one
   * field.  ::GPDF_COLLISION_KEEP is not accepted.  In the default resources
   * of the form, a name both have for different things is renamed in the
   * source, with the `/DA` strings that use it.
   */
  GPDF_Collision fields;
  /**
   * Named destinations.  Links and outline items that come with the pages
   * follow a rename, or with ::GPDF_COLLISION_KEEP go where the destination's
   * name goes.
   */
  GPDF_Collision destinations;
  /** Names of embedded files.  KEEP leaves the incoming file behind. */
  GPDF_Collision attachments;
  /**
   * Of the structure tree: a role or class name that means something else in
   * the destination, or an element identifier it has.  KEEP takes the
   * destination's meaning, or drops the incoming identifier.
   */
  GPDF_Collision structure;
  /** Names of the document's scripts.  KEEP leaves the incoming one behind. */
  GPDF_Collision scripts;
  /**
   * Make layers of the same name one layer.  Otherwise they stay apart, which
   * the format allows.
   */
  bool join_layers;
} GPDF_ImportOptions;

/**
 * A new document with no pages.
 *
 * @param allocator For all of its memory, or NULL for the default.
 * @param out Receives it; free it with gpdf_doc_free().
 * @return ::GPDF_OK, ::GPDF_ERR_OOM or ::GPDF_ERR_INVALID.
 */
GPDF_API GPDF_Result gpdf_doc_create(const GPDF_Allocator * allocator,
    GPDF_Doc ** out);

/**
 * Copy pages of one document into another, with everything they use.
 *
 * What the pages share is copied once, so take all the pages wanted from one
 * document in one call.  A reference from them to a page that is not taken
 * becomes null.  The source is not changed, but it may be trimmed: use nothing
 * it gave before.
 *
 * @param destination Receives the pages.
 * @param at Where the first goes: an index of a page, or the page count to
 *   add them at the end.
 * @param source Another document, from which they come.
 * @param pages Their indices, in the order they are to have; NULL for all of
 *   them, and then `count` is 0.  A page may be listed twice.
 * @param count How many indices.
 * @param options May be NULL.
 * @return ::GPDF_OK; ::GPDF_ERR_INVALID for an index that is no page, the
 *   same document twice, an unknown option or a refused collision, the last
 *   with ::GPDF_DIAG_COLLISION in the destination; ::GPDF_ERR_MISMATCH for a locked document (crypt.h);
 *   ::GPDF_ERR_CORRUPT; ::GPDF_ERR_LIMIT; ::GPDF_ERR_OOM; ::GPDF_ERR_IO.
 */
GPDF_API GPDF_Result gpdf_doc_import_pages(GPDF_Doc * destination, size_t at,
    GPDF_Doc * source, const size_t * pages, size_t count,
    const GPDF_ImportOptions * options);

/**
 * Remove `count` pages from index `at`.  Their page objects are deleted and
 * their widgets leave the form; what else pointed at them points at nothing.
 *
 * @return As gpdf_doc_import_pages().
 */
GPDF_API GPDF_Result gpdf_doc_remove_pages(GPDF_Doc * doc, size_t at,
    size_t count);

/**
 * Move the page at index `from` so that it is at index `to` afterwards.
 *
 * @return As gpdf_doc_import_pages().
 */
GPDF_API GPDF_Result gpdf_doc_move_page(GPDF_Doc * doc, size_t from,
    size_t to);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_ASSEMBLE_H
