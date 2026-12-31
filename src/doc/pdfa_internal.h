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

/* Shared between the two halves of the PDF/A check. */

#ifndef GHOTI_IO_GPDF_SRC_DOC_PDFA_INTERNAL_H
#define GHOTI_IO_GPDF_SRC_DOC_PDFA_INTERNAL_H

#include "doc.h"
#include "check_internal.h"
#include <ghoti.io/pdf/macros.h>

/* Add a finding; false once memory has run out. */
bool gpdf_pdfa_found(GPDF_CheckReport * report, const char * clause, int test,
    GPDF_Ref object, size_t page);

/* Add a finding under the numbers of the report's own part, without
 * translating them; false once memory has run out. */
bool gpdf_pdfa_own(GPDF_CheckReport * report, const char * clause, int test,
    GPDF_Ref object, size_t page);

/* Turn a rule numbered as PDF/A-2's into the same rule of `part`; false where
 * the part does not ask it. */
bool gpdf_pdfa_translate(int part, const char ** clause, int * test);

/* How deep documents embedded in documents are read. */
#define GPDF_PDFA_MOST_NESTING 2

/* Whether a text string holds a code point of a private use area. */
bool gpdf_pdfa_private_use(const GPDF_Object * text);

/* What a metadata stream says of PDF/UA. */
typedef struct {
  bool identified;      /* It has a property of the pdfuaid schema. */
  bool part_is_one;     /* pdfuaid:part is 1. */
  bool wrong_prefix[3]; /* Of part, amd and corr. */
  bool title;           /* It has a dc:title, as alternatives by language. */
  bool default_only;    /* A property's only value is marked `x-default`. */
  bool part_is_two;
  bool revised;          /* pdfuaid:rev is 2024. */
  bool wrong_rev_prefix;
} gpdf_XmpUa;

/* Read what the metadata stream `stream` says; a packet that cannot be read
 * says nothing. */
GPDF_Result gpdf_pdfa_xmp_ua(
    GPDF_Doc * doc, const GPDF_Object * stream, gpdf_XmpUa * out);

/* The rules asked of every object the trailer reaches, of the signatures and
 * of embedded files.  `associated` marks, by object number below `limit`, the
 * file specifications some AF entry names. */
GPDF_Result gpdf_pdfa_check_objects(GPDF_Doc * doc, GPDF_CheckReport * report,
    unsigned nesting, const uint8_t * associated, uint32_t limit);

/* Mark in `associated` the file specifications the array `files`, an AF
 * entry, refers to. */
void gpdf_pdfa_associate(
    const GPDF_Object * files, uint8_t * associated, uint32_t limit);

/* What the structure tree says: level A's rules about it (6.7), and the
 * associated files of its elements. */
GPDF_Result gpdf_pdfa_check_tree(GPDF_Doc * doc, GPDF_CheckReport * report,
    uint8_t * associated, uint32_t limit);

/* The rules about how the file is written (6.1). */
/* Every name part 2 and later read as text in the structure tree: the role
 * map's and the types of the elements. */
GPDF_Result gpdf_pdfa_tree_names(GPDF_Doc * doc,
    void (*each)(void * context, const GPDF_Object * name, GPDF_Ref at),
    void * context);

GPDF_Result gpdf_pdfa_check_file(GPDF_Doc * doc, GPDF_CheckReport * report);

/* The limits on the tokens of a content stream. */
GPDF_Result gpdf_pdfa_check_tokens(GPDF_Doc * doc, GPDF_CheckReport * report,
    const uint8_t * data, size_t length, GPDF_Ref at, size_t page);

/* The metadata streams: XMP and its schemas (6.6), and the document's claim
 * to be PDF/A (6.6.4). */
GPDF_Result gpdf_pdfa_check_metadata(
    GPDF_Doc * doc, GPDF_CheckReport * report, GPDF_CheckLevel level);

#endif // GHOTI_IO_GPDF_SRC_DOC_PDFA_INTERNAL_H
