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
 * What the exchange of field values (fdf.c) and of annotations (annot_data.c)
 * share of FDF and XFDF.
 */

#ifndef GHOTI_IO_GPDF_SRC_DOC_FDF_H
#define GHOTI_IO_GPDF_SRC_DOC_FDF_H

#include "../filter/filters.h"

#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/macros.h>

/* The most objects an FDF holds. */
#define GPDF_FDF_MOST_OBJECTS 65536
#define GPDF_XFDF_NAMESPACE "http://ns.adobe.com/xfdf/"

/* The objects of an FDF file, and its `/FDF` dictionary. */
typedef struct gpdf_Fdf {
  struct gpdf_FdfObject {
    GPDF_Ref ref;
    const GPDF_Object * object;
  } * objects; /* Freed with the document's allocator. */
  size_t count;
  const GPDF_Object * fdf;
} gpdf_Fdf;

/*
 * Parse an FDF file into `arena`.  Its streams point into `data`.  The objects
 * are to be freed also after a failure.
 */
GPDF_Result gpdf_fdf_read(GPDF_Doc * doc, GPDF_Arena * arena,
    const uint8_t * data, size_t length, gpdf_Fdf * out);

/* A value, or what it refers to in the file, or NULL. */
const GPDF_Object * gpdf_fdf_follow(
    const gpdf_Fdf * fdf, const GPDF_Object * value);

/* Where the data begins, past a byte order mark and space. */
size_t gpdf_fdf_start(const uint8_t * data, size_t length);

/* Text as XML character data or an attribute's value; ::GPDF_ERR_UNSUPPORTED
 * for a character XML cannot carry. */
GPDF_Result gpdf_xml_escape(
    gpdf_Buffer * out, const char * s, size_t length);

/*
 * Make `dictionary` the object `ref` and an annotation of a page, with `/Type`
 * and `/P` set.  With `append` it is put after the page's others; without, it
 * is one of them already.  In annotation.c.
 */
GPDF_Result gpdf_doc_annotation_place(GPDF_Doc * doc, size_t page,
    GPDF_Ref ref, const GPDF_Object * dictionary, bool append);

#endif // GHOTI_IO_GPDF_SRC_DOC_FDF_H
