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

#ifndef GHOTI_IO_GPDF_SRC_DOC_FORM_H
#define GHOTI_IO_GPDF_SRC_DOC_FORM_H

#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/macros.h>
#include <ghoti.io/pdf/object.h>

/* Set or, with a NULL value, remove entries of `/AcroForm`, which is made
 * where there is none. */
GPDF_Result gpdf_doc_form_change(GPDF_Doc * doc, GPDF_Arena * arena,
    const char * const * keys, const GPDF_Object * const * values,
    size_t count);

#endif // GHOTI_IO_GPDF_SRC_DOC_FORM_H
