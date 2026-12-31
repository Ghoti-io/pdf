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
 * Checking a document against a standard: PDF/A-2 (ISO 19005-2), levels A, B
 * and U; PDF/A-3 (ISO 19005-3), levels A, B and U; PDF/A-4 (ISO 19005-4) and
 * its levels e and f; PDF/UA-1 (ISO 14289-1); and PDF/UA-2 (ISO 14289-2),
 * with what ISO/TS 32005 says of which structure element may hold which.
 *
 * The report names the clause of each thing found wrong.  It never says that a
 * document conforms: it says which rules were looked at, by
 * gpdf_check_rule(), and what broke them.  The rules about font programs need
 * glyphs read, which this library does not do; a library that does may add
 * what it finds with gpdf_check_report_add().  PDF/UA also asks things only a
 * person can judge, such as whether the reading order is the logical one; they
 * are listed as ::GPDF_CHECK_HUMAN and never reported.
 */

#ifndef GHOTI_IO_GPDF_CHECK_H
#define GHOTI_IO_GPDF_CHECK_H

#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/macros.h>
#include <ghoti.io/pdf/page.h>

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** What is checked against. */
typedef enum {
  GPDF_CHECK_PDFA_2B = 0, ///< PDF/A-2b.
  GPDF_CHECK_PDFA_2U,     ///< PDF/A-2u.
  GPDF_CHECK_PDFUA_1,     ///< PDF/UA-1.
  GPDF_CHECK_PDFA_3A,     ///< PDF/A-3a.
  GPDF_CHECK_PDFA_3B,     ///< PDF/A-3b.
  GPDF_CHECK_PDFA_3U,     ///< PDF/A-3u.
  GPDF_CHECK_PDFA_2A,     ///< PDF/A-2a.
  GPDF_CHECK_PDFA_4,      ///< PDF/A-4.
  GPDF_CHECK_PDFA_4E,     ///< PDF/A-4e.
  GPDF_CHECK_PDFA_4F,     ///< PDF/A-4f.
  GPDF_CHECK_PDFA_1A,     ///< PDF/A-1a.
  GPDF_CHECK_PDFA_1B,     ///< PDF/A-1b.
  GPDF_CHECK_PDFUA_2,     ///< PDF/UA-2.
  GPDF_CHECK_LEVEL_COUNT
} GPDF_CheckLevel;

/** Who looks at a rule. */
typedef enum {
  GPDF_CHECK_CHECKED = 0, ///< gpdf_check() does.
  GPDF_CHECK_GLYPHS,      ///< It needs font programs read; added by others.
  GPDF_CHECK_NOT_CHECKED, ///< Nothing here does.
  GPDF_CHECK_HUMAN        ///< Only a person can judge it.
} GPDF_CheckCoverage;

/** One requirement of a standard. */
typedef struct GPDF_CheckRule {
  const char * clause; ///< Such as "6.2.4.3".
  int test;            ///< Which requirement of the clause.
  const char * text;   ///< What it asks, in brief.
  GPDF_CheckCoverage coverage;
} GPDF_CheckRule;

/** How many rules a level asks; 0 for no such level. */
GPDF_API size_t gpdf_check_rule_count(GPDF_CheckLevel level);

/** A rule a level asks by its place, in the order of the clauses; NULL past
 * the last.  A lower level's list is without the rules of a higher one. */
GPDF_API const GPDF_CheckRule * gpdf_check_rule(
    GPDF_CheckLevel level, size_t index);

/** One thing found against a rule. */
typedef struct GPDF_CheckFinding {
  const GPDF_CheckRule * rule;
  GPDF_Ref object; ///< Where it is; number 0 for the file or the trailer.
  size_t page;     ///< The page it was found on, or ::GPDF_NO_PAGE.
} GPDF_CheckFinding;

/** What a check found. */
typedef struct GPDF_CheckReport GPDF_CheckReport;

/**
 * Check a document.  It is read, not changed.
 *
 * @param doc The document, loaded from a file: the rules about how a file is
 *   written are about the bytes it was loaded from, not about any change made
 *   since.
 * @param level The level.
 * @param out The report, to be destroyed with gpdf_check_report_destroy().  At
 *   most 100 findings of each rule are kept.
 * @return ::GPDF_OK, whatever was found; ::GPDF_ERR_INVALID; ::GPDF_ERR_OOM;
 *   ::GPDF_ERR_IO; ::GPDF_ERR_MISMATCH for a locked document;
 *   ::GPDF_ERR_LIMIT for a structure tree nested past the document's limit.
 *   A part of the document that cannot be read is passed over.
 */
GPDF_API GPDF_Result gpdf_check(
    GPDF_Doc * doc, GPDF_CheckLevel level, GPDF_CheckReport ** out);

/** Free a report.  NULL is allowed. */
GPDF_API void gpdf_check_report_destroy(GPDF_CheckReport * report);

/** How many findings a report holds. */
GPDF_API size_t gpdf_check_finding_count(const GPDF_CheckReport * report);

/** A finding by its place.  ::GPDF_ERR_INVALID past the last. */
GPDF_API GPDF_Result gpdf_check_finding(
    const GPDF_CheckReport * report, size_t index, GPDF_CheckFinding * out);

/**
 * Add a finding, for a rule checked outside this library.
 *
 * @param report The report.
 * @param clause The rule's clause.
 * @param test Its number within the clause.
 * @param object Where, or a zero reference.
 * @param page On which page, or ::GPDF_NO_PAGE.
 * @return ::GPDF_OK, also for a finding past the 100 of its rule or already
 *   there; ::GPDF_ERR_INVALID for no rule the report's level asks;
 *   ::GPDF_ERR_OOM.
 */
GPDF_API GPDF_Result gpdf_check_report_add(GPDF_CheckReport * report,
    const char * clause, int test, GPDF_Ref object, size_t page);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_CHECK_H
