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
 * @file edit.h
 * Changing a document.
 *
 * The file a document was loaded from is never written to.  A change is kept
 * beside it: gpdf_doc_resolve() and everything built on it see the document
 * with its changes, and gpdf_doc_save() writes it so.  gpdf_doc_entry() still
 * says where the file has an object, and nothing for one that was added.
 *
 * An object given to these functions is copied, with all that is in it, so it
 * may come from any arena, or from the document itself.  References in it are
 * read as references into this document.  A stream's data is its stored bytes,
 * as its `/Filter` says; its `/Length` is set when it is saved.
 *
 * A change forgets what was read about pages, outlines, names, labels and
 * layers: use nothing those gave before it.  Objects stay until
 * gpdf_doc_trim(), gpdf_doc_save() or gpdf_doc_free(), and the changes
 * themselves until the document is freed.
 *
 * A locked document (crypt.h) cannot be changed.
 */

#ifndef GHOTI_IO_GPDF_EDIT_H
#define GHOTI_IO_GPDF_EDIT_H

#include <ghoti.io/pdf/core.h>
#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/macros.h>

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Replace the object a reference names.
 *
 * An object stream other objects are kept in may be replaced like any other:
 * those objects are first copied into the change set, so they stay.
 *
 * @return ::GPDF_OK; ::GPDF_ERR_INVALID for a reference that names nothing;
 *   an error of gpdf_doc_resolve() when such an object cannot be read;
 *   ::GPDF_ERR_MISMATCH for a locked document; ::GPDF_ERR_LIMIT for an
 *   object nested past `max_nesting`; ::GPDF_ERR_OOM.
 */
GPDF_API GPDF_Result gpdf_doc_set(GPDF_Doc * doc, GPDF_Ref ref,
    const GPDF_Object * object);

/**
 * Add an object, with a number not used before.
 *
 * The number is above every entry of the file, its `/Size`, and every number
 * the file refers to, so that a reference to a missing object is not made to
 * mean the new one.  To know that last, the first add reads every object of the
 * file once; nothing of that is kept.
 *
 * @param out Receives the reference that names it.
 * @return As gpdf_doc_set(), and ::GPDF_ERR_LIMIT when no number is left.
 */
GPDF_API GPDF_Result gpdf_doc_add(GPDF_Doc * doc, const GPDF_Object * object,
    GPDF_Ref * out);

/**
 * Delete the object a reference names.  References to it then name nothing,
 * which reads as null.
 *
 * @return As gpdf_doc_set().
 */
GPDF_API GPDF_Result gpdf_doc_delete(GPDF_Doc * doc, GPDF_Ref ref);

/**
 * Make an object the information dictionary, the trailer's `/Info`.  The
 * trailer gpdf_doc_trailer() gives afterwards says so.
 *
 * @param info The object, or NULL for none.
 * @return As gpdf_doc_set().
 */
GPDF_API GPDF_Result gpdf_doc_set_info(GPDF_Doc * doc, const GPDF_Ref * info);

/**
 * State the version in the file's header, which gpdf_doc_header_version()
 * gives and a rewrite writes.  A rewrite states a later version where the
 * catalog's `/Version` or the way it is saved asks for one; appending keeps
 * the header as it was.  gpdf_doc_create() makes a document of 1.7.
 *
 * @param doc The document.
 * @param major 1 or 2.
 * @param minor 0 to 7, and 0 with a `major` of 2.
 * @return ::GPDF_OK; ::GPDF_ERR_INVALID for any other version.
 */
GPDF_API GPDF_Result gpdf_doc_set_header_version(
    GPDF_Doc * doc, unsigned major, unsigned minor);

/** Whether anything has been changed since the document was loaded. */
GPDF_API bool gpdf_doc_is_changed(const GPDF_Doc * doc);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_EDIT_H
