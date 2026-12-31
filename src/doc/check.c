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

/* The report every standard's check fills, and the rules of each. */

#include "check_internal.h"
#include "pdfa_internal.h"
#include <string.h>

#define MOST_EACH 100

static const GPDF_CheckRule PDFA_RULES[] = {
#include "pdfa_rules.inc"
};
#define PDFA_COUNT (sizeof PDFA_RULES / sizeof PDFA_RULES[0])

static const GPDF_CheckRule UA_RULES[] = {
#include "check_ua_rules.inc"
};
#define UA_COUNT (sizeof UA_RULES / sizeof UA_RULES[0])

struct GPDF_CheckReport {
  GPDF_Allocator allocator;
  GPDF_CheckLevel level;
  GPDF_CheckFinding * findings;
  size_t count;
  size_t capacity;
  bool oom;
  uint8_t each[]; /* Findings kept of each rule of the level. */
};

/* The rules of a level's standard. */
static const GPDF_CheckRule * rules_of(GPDF_CheckLevel level, size_t * count) {
  if ((unsigned)level >= GPDF_CHECK_LEVEL_COUNT) {
    *count = 0;
    return NULL;
  }
  *count = level == GPDF_CHECK_PDFUA_1 ? UA_COUNT : PDFA_COUNT;
  return level == GPDF_CHECK_PDFUA_1 ? UA_RULES : PDFA_RULES;
}

size_t gpdf_check_rule_count(GPDF_CheckLevel level) {
  size_t count = 0;
  (void)rules_of(level, &count);
  return count;
}

const GPDF_CheckRule * gpdf_check_rule(GPDF_CheckLevel level, size_t index) {
  size_t count = 0;
  const GPDF_CheckRule * rules = rules_of(level, &count);
  return index < count ? &rules[index] : NULL;
}

GPDF_CheckReport * gpdf_check_report_new(
    const GPDF_Allocator * allocator, GPDF_CheckLevel level) {
  GPDF_CheckReport * report = allocator->calloc_fn(
      allocator->ctx, 1, sizeof *report + gpdf_check_rule_count(level));
  if (report) {
    report->allocator = *allocator;
    report->level = level;
  }
  return report;
}

bool gpdf_check_report_oom(const GPDF_CheckReport * report) {
  return report->oom;
}

void gpdf_check_report_destroy(GPDF_CheckReport * report) {
  if (report) {
    const GPDF_Allocator a = report->allocator;
    a.free_fn(a.ctx, report->findings);
    a.free_fn(a.ctx, report);
  }
}

size_t gpdf_check_finding_count(const GPDF_CheckReport * report) {
  return report ? report->count : 0;
}

GPDF_Result gpdf_check_finding(
    const GPDF_CheckReport * report, size_t index, GPDF_CheckFinding * out) {
  if (!report || !out || index >= report->count) {
    return GPDF_ERR_INVALID;
  }
  *out = report->findings[index];
  return GPDF_OK;
}

GPDF_Result gpdf_check_report_add(GPDF_CheckReport * report,
    const char * clause, int test, GPDF_Ref object, size_t page) {
  if (!report || !clause) {
    return GPDF_ERR_INVALID;
  }
  size_t count = 0;
  const GPDF_CheckRule * rules = rules_of(report->level, &count);
  size_t rule = 0;
  while (rule < count &&
      (rules[rule].test != test || strcmp(rules[rule].clause, clause))) {
    rule++;
  }
  if (rule == count) {
    return GPDF_ERR_INVALID;
  }
  if (report->each[rule] >= MOST_EACH) {
    return GPDF_OK;
  }
  for (size_t i = 0; i < report->count; i++) {
    const GPDF_CheckFinding * had = &report->findings[i];
    if (had->rule == &rules[rule] && had->object.number == object.number &&
        had->object.generation == object.generation && had->page == page) {
      return GPDF_OK;
    }
  }
  if (report->count == report->capacity) {
    const size_t capacity = report->capacity ? 2 * report->capacity : 16;
    GPDF_CheckFinding * grown = report->allocator.realloc_fn(
        report->allocator.ctx, report->findings, capacity * sizeof *grown);
    if (!grown) {
      report->oom = true;
      return GPDF_ERR_OOM;
    }
    report->findings = grown;
    report->capacity = capacity;
  }
  GPDF_CheckFinding * finding = &report->findings[report->count++];
  finding->rule = &rules[rule];
  finding->object = object;
  finding->page = page;
  report->each[rule]++;
  return GPDF_OK;
}

bool gpdf_pdfa_found(GPDF_CheckReport * report, const char * clause, int test,
    GPDF_Ref object, size_t page) {
  return gpdf_check_report_add(report, clause, test, object, page) == GPDF_OK;
}

GPDF_Result gpdf_check(
    GPDF_Doc * doc, GPDF_CheckLevel level, GPDF_CheckReport ** out) {
  return level == GPDF_CHECK_PDFUA_1
      ? gpdf_ua_check(doc, out)
      : gpdf_pdfa_check_nested(doc, level, 0, out);
}
