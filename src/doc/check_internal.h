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

/* A rule of PDF/A and the levels that ask it, a bit for each. */
typedef struct {
  GPDF_CheckRule rule;
  unsigned levels;
} gpdf_LevelRule;

#define GPDF_AT(level) (1u << GPDF_CHECK_PDFA_##level)
#define LEVELS_1A (GPDF_AT(1A))
#define LEVELS_1 (GPDF_AT(1A) | GPDF_AT(1B))
#define LEVELS_2 (GPDF_AT(2A) | GPDF_AT(2B) | GPDF_AT(2U))
#define LEVELS_3 (GPDF_AT(3A) | GPDF_AT(3B) | GPDF_AT(3U))
#define LEVELS_23 (LEVELS_2 | LEVELS_3)
#define LEVELS_4 (GPDF_AT(4))
#define LEVELS_4E (GPDF_AT(4E))
#define LEVELS_4F (GPDF_AT(4F))
#define LEVELS_4ALL (LEVELS_4 | LEVELS_4E | LEVELS_4F)
#define LEVELS_A (GPDF_AT(2A) | GPDF_AT(3A))
#define LEVELS_U (LEVELS_A | GPDF_AT(2U) | GPDF_AT(3U))

/* A level of PDF/A's part, 1 to 4, and its conformance: 'A', 'B', 'U', 'E',
 * 'F' or 0 for none. */
int gpdf_pdfa_part(GPDF_CheckLevel level);
char gpdf_pdfa_conformance(GPDF_CheckLevel level);

/* The level a report is of. */
GPDF_CheckLevel gpdf_check_report_level(const GPDF_CheckReport * report);

/* An empty report of `level`'s standard; NULL when memory has run out. */
GPDF_CheckReport * gpdf_check_report_new(
    const GPDF_Allocator * allocator, GPDF_CheckLevel level);

/* Whether a finding was lost to memory running out. */
bool gpdf_check_report_oom(const GPDF_CheckReport * report);

/* gpdf_check() of PDF/A, for a document embedded `nesting` deep. */
GPDF_Result gpdf_pdfa_check_nested(GPDF_Doc * doc, GPDF_CheckLevel level,
    unsigned nesting, GPDF_CheckReport ** out);

/* gpdf_check() of PDF/UA-1 and of PDF/UA-2. */
GPDF_Result gpdf_ua_check(GPDF_Doc * doc, GPDF_CheckReport ** out);
GPDF_Result gpdf_ua2_check(GPDF_Doc * doc, GPDF_CheckReport ** out);

/* Add a finding of the containment rule at `pair` of PDF/UA-2's table to a
 * report of that level; false when memory has run out. */
bool gpdf_check_found_ua2(
    GPDF_CheckReport * report, size_t pair, GPDF_Ref object, size_t page);

#endif // GHOTI_IO_GPDF_SRC_DOC_CHECK_INTERNAL_H
