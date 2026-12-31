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
#include <ghoti.io/pdf/macros.h>
#include <ghoti.io/pdf/pdfa.h>

/* Add a finding; false once memory has run out. */
bool gpdf_pdfa_found(GPDF_PdfaReport * report, const char * clause, int test,
    GPDF_Ref object, size_t page);

/* gpdf_pdfa_check() of a document embedded `nesting` deep. */
GPDF_Result gpdf_pdfa_check_nested(GPDF_Doc * doc, GPDF_PdfaLevel level,
    unsigned nesting, GPDF_PdfaReport ** out);

/* The rules asked of every object the trailer reaches, of the signatures and
 * of embedded files. */
GPDF_Result gpdf_pdfa_check_objects(
    GPDF_Doc * doc, GPDF_PdfaReport * report, unsigned nesting);

/* The rules about how the file is written (6.1). */
GPDF_Result gpdf_pdfa_check_file(GPDF_Doc * doc, GPDF_PdfaReport * report);

/* The limits on the tokens of a content stream. */
GPDF_Result gpdf_pdfa_check_tokens(GPDF_Doc * doc, GPDF_PdfaReport * report,
    const uint8_t * data, size_t length, GPDF_Ref at, size_t page);

/* The metadata streams: XMP and its schemas (6.6), and the document's claim
 * to be PDF/A (6.6.4). */
GPDF_Result gpdf_pdfa_check_metadata(
    GPDF_Doc * doc, GPDF_PdfaReport * report, GPDF_PdfaLevel level);

#endif // GHOTI_IO_GPDF_SRC_DOC_PDFA_INTERNAL_H
