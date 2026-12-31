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

/* Shared by the checks of every standard. */

#ifndef GHOTI_IO_GPDF_SRC_DOC_CHECK_INTERNAL_H
#define GHOTI_IO_GPDF_SRC_DOC_CHECK_INTERNAL_H

#include "doc.h"
#include <ghoti.io/pdf/check.h>
#include <ghoti.io/pdf/macros.h>

/* An empty report of `level`'s standard; NULL when memory has run out. */
GPDF_CheckReport * gpdf_check_report_new(
    const GPDF_Allocator * allocator, GPDF_CheckLevel level);

/* Whether a finding was lost to memory running out. */
bool gpdf_check_report_oom(const GPDF_CheckReport * report);

/* gpdf_check() of PDF/A, for a document embedded `nesting` deep. */
GPDF_Result gpdf_pdfa_check_nested(GPDF_Doc * doc, GPDF_CheckLevel level,
    unsigned nesting, GPDF_CheckReport ** out);

/* gpdf_check() of PDF/UA-1. */
GPDF_Result gpdf_ua_check(GPDF_Doc * doc, GPDF_CheckReport ** out);

#endif // GHOTI_IO_GPDF_SRC_DOC_CHECK_INTERNAL_H
