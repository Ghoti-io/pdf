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
 * @file attach.h
 *
 * Files kept inside a file (ISO 32000-1, 7.11): those the document names
 * (`/EmbeddedFiles`), those associated with it or with a page (`/AF`,
 * ISO 32000-2, 14.13), and those of file attachment annotations (12.5.6.15).
 * A portfolio (12.3.5) is a document of such files, and they are listed as any
 * others.
 *
 * A file named in another file, not kept in this one, is listed with no
 * stream and is never opened.
 *
 * Texts are UTF-8 and dates are in the form of metadata.h.  What these give
 * lasts until the document is changed, saved or trimmed.  All are
 * ::GPDF_ERR_MISMATCH for a locked document, or locked attachments
 * (crypt.h).
 */

#ifndef GHOTI_IO_GPDF_ATTACH_H
#define GHOTI_IO_GPDF_ATTACH_H

#include <ghoti.io/pdf/core.h>
#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/filter.h>
#include <ghoti.io/pdf/macros.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Where an attachment was found.  One found in more places than one is listed
 * once, but every name the document has for it is listed. */
typedef enum {
  GPDF_ATTACHMENT_NAMED = 0, ///< In the `/EmbeddedFiles` name tree.
  /** In an `/AF`, of the catalog, a page, or anything else the document
   * reaches: an XObject, an annotation, a structure element. */
  GPDF_ATTACHMENT_ASSOCIATED,
  GPDF_ATTACHMENT_ANNOTATION, ///< Of a file attachment annotation.
  GPDF_ATTACHMENT_SOURCE_COUNT ///< Number of values; not itself one.
} GPDF_AttachmentSource;

/** One attachment.  A text the file does not state is NULL. */
typedef struct GPDF_Attachment {
  GPDF_AttachmentSource source;
  const char * key;         ///< Its name in the tree; NULL elsewhere.
  const char * name;        ///< The file name it states; "" where none.
  const char * description; ///< `/Desc`.
  const char * type;        ///< The media type, such as `text/plain`.
  const char * relationship; ///< `/AFRelationship`.
  const char * created;     ///< When the file was made.
  const char * modified;    ///< When it was last changed.
  uint64_t size;            ///< Its length as stated, where `has_size`.
  bool has_size;
  uint8_t checksum[16]; ///< The MD5 as stated, where `has_checksum`.
  bool has_checksum;
  size_t page;     ///< The page it is on, or SIZE_MAX for none.
  GPDF_Ref stream; ///< The stream that holds it; number 0 where none does.
  /** The first object found whose `/AF` names it, or the annotation that
   * holds it, where that is an object; number 0 otherwise. */
  GPDF_Ref owner;
} GPDF_Attachment;

/** How many attachments there are. */
GPDF_API GPDF_Result gpdf_doc_attachment_count(GPDF_Doc * doc, size_t * out);

/** The attachment at an index: the named ones first, then the associated (the
 * catalog's, then the pages', then any other), then the annotations by page. */
GPDF_API GPDF_Result gpdf_doc_attachment(GPDF_Doc * doc, size_t index,
    GPDF_Attachment * out);

/**
 * The bytes of an attachment, decoded as gpdf_doc_stream_decode() does.  The
 * stated size and checksum are not checked against them.
 *
 * @return ::GPDF_ERR_INVALID for an index past the last, or an attachment with
 *   no stream; otherwise as gpdf_doc_stream_decode().
 */
GPDF_API GPDF_Result gpdf_doc_attachment_data(GPDF_Doc * doc, size_t index,
    GPDF_Decoded * out);

/** A file to attach.  All but the name and the bytes may be NULL. */
typedef struct GPDF_AttachmentFile {
  const char * name; ///< Its name, also its key in the tree; not empty.
  const void * data; ///< The bytes; NULL only when `length` is 0.
  size_t length;
  const char * description;
  const char * type; ///< The media type.
  /** `/AFRelationship`, such as `Data` or `Source`.  With one, the file is
   * also associated with the document. */
  const char * relationship;
  const char * created;  ///< In the form of metadata.h.
  const char * modified; ///< The same.
} GPDF_AttachmentFile;

/**
 * Attach a file to the document, under its name.  Its size and checksum are
 * written with it.  The bytes are copied.
 *
 * @return ::GPDF_OK; ::GPDF_ERR_INVALID for no name, a name the document
 *   already has (::GPDF_DIAG_COLLISION), text that is not UTF-8 or a date not
 *   in the form; otherwise as gpdf_doc_set().
 */
GPDF_API GPDF_Result gpdf_doc_attach(GPDF_Doc * doc,
    const GPDF_AttachmentFile * file);

/**
 * Take an attachment out: its name, its associations, its annotations and,
 * where no other name holds them, its bytes.  An appended save keeps what was
 * there (save.h); a rewrite drops it.  A page written inside its parent, as no
 * page should be, is made an object of its own where an annotation must be
 * taken from it.
 *
 * @return ::GPDF_OK; ::GPDF_ERR_INVALID for an index past the last;
 *   ::GPDF_ERR_UNSUPPORTED where such a page cannot be made one; otherwise as
 *   gpdf_doc_set().
 */
GPDF_API GPDF_Result gpdf_doc_detach(GPDF_Doc * doc, size_t index);

/** Whether the document is a portfolio (`/Collection`). */
GPDF_API GPDF_Result gpdf_doc_is_portfolio(GPDF_Doc * doc, bool * out);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_ATTACH_H
