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
 * Checking a document against PDF/A-2 (ISO 19005-2), levels B and U.
 *
 * The report names the clause of each thing found wrong.  It never says that a
 * document conforms: it says which rules were looked at, by
 * gpdf_pdfa_rule(), and what broke them.  The rules about font programs need
 * glyphs read, which this library does not do; a library that does may add
 * what it finds with gpdf_pdfa_report_add().
 */

#ifndef GHOTI_IO_GPDF_PDFA_H
#define GHOTI_IO_GPDF_PDFA_H

#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/macros.h>
#include <ghoti.io/pdf/page.h>

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The level checked against. */
typedef enum {
  GPDF_PDFA_2B = 0, ///< PDF/A-2b.
  GPDF_PDFA_2U,     ///< PDF/A-2u.
  GPDF_PDFA_LEVEL_COUNT
} GPDF_PdfaLevel;

/** Who looks at a rule. */
typedef enum {
  GPDF_PDFA_CHECKED = 0, ///< gpdf_pdfa_check() does.
  GPDF_PDFA_GLYPHS,      ///< It needs font programs read; added by others.
  GPDF_PDFA_NOT_CHECKED  ///< Nothing here does.
} GPDF_PdfaCoverage;

/** One requirement of the standard. */
typedef struct GPDF_PdfaRule {
  const char * clause; ///< Such as "6.2.4.3".
  int test;            ///< Which requirement of the clause, from 1.
  const char * text;   ///< What it asks, in brief.
  GPDF_PdfaCoverage coverage;
} GPDF_PdfaRule;

/** How many rules there are. */
GPDF_API size_t gpdf_pdfa_rule_count(void);

/** A rule by its place, in the order of the clauses; NULL past the last. */
GPDF_API const GPDF_PdfaRule * gpdf_pdfa_rule(size_t index);

/** One thing found against a rule. */
typedef struct GPDF_PdfaFinding {
  const GPDF_PdfaRule * rule;
  GPDF_Ref object; ///< Where it is; number 0 for the file or the trailer.
  size_t page;     ///< The page it was found on, or ::GPDF_NO_PAGE.
} GPDF_PdfaFinding;

/** What a check found. */
typedef struct GPDF_PdfaReport GPDF_PdfaReport;

/**
 * Check a document.  It is read, not changed.
 *
 * @param doc The document, loaded from a file: the rules about how a file is
 *   written are about the bytes it was loaded from, not about any change made
 *   since.
 * @param level The level.
 * @param out The report, to be destroyed with gpdf_pdfa_report_destroy().  At
 *   most 100 findings of each rule are kept.
 * @return ::GPDF_OK, whatever was found; ::GPDF_ERR_INVALID; ::GPDF_ERR_OOM;
 *   ::GPDF_ERR_IO; ::GPDF_ERR_MISMATCH for a locked document.  A part of the
 *   document that cannot be read is passed over.
 */
GPDF_API GPDF_Result gpdf_pdfa_check(
    GPDF_Doc * doc, GPDF_PdfaLevel level, GPDF_PdfaReport ** out);

/** Free a report.  NULL is allowed. */
GPDF_API void gpdf_pdfa_report_destroy(GPDF_PdfaReport * report);

/** How many findings a report holds. */
GPDF_API size_t gpdf_pdfa_finding_count(const GPDF_PdfaReport * report);

/** A finding by its place.  ::GPDF_ERR_INVALID past the last. */
GPDF_API GPDF_Result gpdf_pdfa_finding(
    const GPDF_PdfaReport * report, size_t index, GPDF_PdfaFinding * out);

/**
 * Add a finding, for a rule checked outside this library.
 *
 * @param report The report.
 * @param clause The rule's clause.
 * @param test Its number within the clause.
 * @param object Where, or a zero reference.
 * @param page On which page, or ::GPDF_NO_PAGE.
 * @return ::GPDF_OK, also for a finding past the 100 of its rule or already
 *   there; ::GPDF_ERR_INVALID for no such rule; ::GPDF_ERR_OOM.
 */
GPDF_API GPDF_Result gpdf_pdfa_report_add(GPDF_PdfaReport * report,
    const char * clause, int test, GPDF_Ref object, size_t page);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_PDFA_H
