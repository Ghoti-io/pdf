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
 * @file changes.h
 *
 * What the saves made after a signature changed (ISO 32000-1, 12.8.2: DocMDP
 * and FieldMDP).
 *
 * The document as signed is read beside the document as it is, and every
 * object that differs is put to the rules of what a later save may do.  A
 * change is permitted only where a rule recognizes it: one that no rule
 * recognizes is unclassified, never permitted.
 *
 * Under no certification a later save may fill fields, sign and annotate,
 * which is also what a certification of level 3 allows; level 2 leaves out
 * annotating, and level 1 allows only evidence for the signatures (the
 * `/DSS`), document time-stamps and metadata.  At no level may a page's
 * content, resources, size or place change.
 */

#ifndef GHOTI_IO_GPDF_CHANGES_H
#define GHOTI_IO_GPDF_CHANGES_H

#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/macros.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** What is said of a change, and of them all: the worst, in this order. */
typedef enum GPDF_ChangeVerdict {
  GPDF_CHANGES_NONE = 0,     ///< Nothing changed.
  GPDF_CHANGES_PERMITTED,    ///< A rule recognizes and allows it.
  GPDF_CHANGES_UNCLASSIFIED, ///< No rule recognizes it.
  GPDF_CHANGES_NOT_PERMITTED ///< A rule recognizes and forbids it.
} GPDF_ChangeVerdict;

/** What sort of change an object's is. */
typedef enum GPDF_ChangeKind {
  GPDF_CHANGE_OTHER = 0,  ///< None of those below.
  GPDF_CHANGE_EVIDENCE,   ///< The `/DSS`.
  GPDF_CHANGE_METADATA,   ///< Information, XMP, version and extensions.
  GPDF_CHANGE_SIGNATURE,  ///< Signing, or adding a signature field.
  GPDF_CHANGE_FORM,       ///< Filling a field.
  GPDF_CHANGE_ANNOTATION, ///< Adding, removing or altering an annotation.
  GPDF_CHANGE_PAGE        ///< Pages or what is on them.
} GPDF_ChangeKind;

/** One object that differs. */
typedef struct GPDF_Change {
  uint32_t object; ///< Its number.
  GPDF_ChangeKind kind;
  GPDF_ChangeVerdict verdict;
} GPDF_Change;

/** What ::gpdf_doc_signature_changes found. */
typedef struct GPDF_ChangeReport {
  GPDF_ChangeVerdict verdict;
  int permits;          ///< The level judged by: 1, 2 or 3.
  GPDF_Change * changes; ///< In the order of the numbers; the report's own.
  size_t count;
} GPDF_ChangeReport;

/**
 * Judge what was saved after one signature, the `index`th as signature.h
 * numbers them.  ::GPDF_OK whenever the report was made; release it with
 * ::gpdf_change_report_clear.
 *
 * Where the signature does not say soundly what it covers, or the file as
 * signed cannot be read, the verdict is unclassified with no changes listed.
 *
 * @param password For an encrypted document, one that opens it, `length`
 *   bytes; NULL for the empty one.
 */
GPDF_API GPDF_Result gpdf_doc_signature_changes(GPDF_Doc * doc, size_t index,
    const char * password, size_t length, GPDF_ChangeReport * out);

/** Release what a report of `doc` holds.  NULL is allowed. */
GPDF_API void gpdf_change_report_clear(
    GPDF_Doc * doc, GPDF_ChangeReport * report);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_CHANGES_H
