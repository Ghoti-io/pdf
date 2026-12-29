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
 * @file
 *
 * What page removal, moving and importing share.
 */

#ifndef GHOTI_IO_GPDF_SRC_DOC_ASSEMBLE_H
#define GHOTI_IO_GPDF_SRC_DOC_ASSEMBLE_H

#include "shared.h"

#include <ghoti.io/pdf/assemble.h>
#include <ghoti.io/pdf/macros.h>

/* How a page is labelled (12.4.2); no style and no prefix is no label. */
typedef struct gpdf_PageLabel {
  const GPDF_Object * style;  /* A name, or NULL. */
  const GPDF_Object * prefix; /* A string, or NULL. */
  int64_t number;
} gpdf_PageLabel;

/* The pages of a document being rearranged, all under `root`. */
typedef struct gpdf_Pages {
  GPDF_Ref root;
  GPDF_Ref * refs;
  gpdf_PageLabel * labels;
  size_t count;
  bool labelled; /* Whether the document labels its pages at all. */
} gpdf_Pages;

/*
 * The label of each page of a document, copied into `arena`; decimal numbers
 * by place where it labels none.
 */
GPDF_Result gpdf_pages_labels(GPDF_Doc * doc, GPDF_Arena * arena,
    gpdf_PageLabel * labels, size_t count, bool * labelled);

/*
 * Give every page of a document a reference, what it inherits, and the root as
 * its parent, and list them.  gpdf_pages_write() then makes the tree of the
 * list; until then the old tree stands.  The labels are copied into `arena`.
 */
GPDF_Result gpdf_pages_take(
    GPDF_Doc * doc, GPDF_Arena * arena, gpdf_Pages * out);
GPDF_Result gpdf_pages_write(GPDF_Doc * doc, const gpdf_Pages * pages);

/*
 * Take out of a document's form the widgets of pages that are about to go, and
 * the fields that have none left because of it.
 */
GPDF_Result gpdf_form_prune(
    GPDF_Doc * doc, const GPDF_Ref * pages, size_t count);

/* The reference of the catalog, giving it one if it is in the trailer. */
GPDF_Result gpdf_catalog_ref(GPDF_Doc * doc, GPDF_Ref * out);

/*
 * A copy of a dictionary without the keys in `drop` and with those in `keys`,
 * which replace any of the same name; a NULL value only removes.  The parts are
 * shared, not copied.
 */
GPDF_Result gpdf_dictionary_with(GPDF_Doc * doc, GPDF_Arena * arena,
    const GPDF_Object * dictionary, const char * const * keys,
    const GPDF_Object * const * values, size_t count,
    const GPDF_Object ** out);

/*
 * Make a page written inside its parent an object of its own, so that it can be
 * referred to and changed; nothing for one that is an object.  What was read
 * before the change is kept in `*held`, so that what a caller got from it
 * stays good until gpdf_doc_page_owned().
 */
GPDF_Result gpdf_doc_page_own(
    GPDF_Doc * doc, size_t page, struct gpdf_Features ** held);

/* Forget what gpdf_doc_page_own() kept; NULL is nothing. */
void gpdf_doc_page_owned(GPDF_Doc * doc, struct gpdf_Features * held);

#endif // GHOTI_IO_GPDF_SRC_DOC_ASSEMBLE_H
