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

static const gpdf_LevelRule PDFA_RULES[] = {
#include "pdfa_rules.inc"
};
#define PDFA_COUNT (sizeof PDFA_RULES / sizeof PDFA_RULES[0])

static const gpdf_LevelRule PDFA1_RULES[] = {
#include "pdfa1_rules.inc"
};
#define PDFA1_COUNT (sizeof PDFA1_RULES / sizeof PDFA1_RULES[0])

static const gpdf_LevelRule PDFA4_RULES[] = {
#include "pdfa4_rules.inc"
};
#define PDFA4_COUNT (sizeof PDFA4_RULES / sizeof PDFA4_RULES[0])

static const GPDF_CheckRule UA_RULES[] = {
#include "check_ua_rules.inc"
};
#define UA_COUNT (sizeof UA_RULES / sizeof UA_RULES[0])

static const GPDF_CheckRule UA2_OWN[] = {
#include "check_ua2_rules.inc"
};
#define UA2_OWN_COUNT (sizeof UA2_OWN / sizeof UA2_OWN[0])

/* The containment rules, which follow those in PDF/UA-2's list. */
static const GPDF_CheckRule UA2_PAIRS[] = {
#include "check_ua2_table.inc"
};
#define UA2_PAIR_COUNT (sizeof UA2_PAIRS / sizeof UA2_PAIRS[0])

/* The findings kept of one rule of the level's table: how many, and the
 * latest, as one past its place. */
typedef struct {
  uint32_t latest;
  uint8_t count;
} Kept;

struct GPDF_CheckReport {
  GPDF_Allocator allocator;
  GPDF_CheckLevel level;
  GPDF_CheckFinding * findings;
  uint32_t * before; /* For each finding, the one before of its rule. */
  size_t count;
  size_t capacity;
  bool oom;
  Kept kept[];
};

int gpdf_pdfa_part(GPDF_CheckLevel level) {
  switch (level) {
  case GPDF_CHECK_PDFA_1A:
  case GPDF_CHECK_PDFA_1B:
    return 1;
  case GPDF_CHECK_PDFA_2A:
  case GPDF_CHECK_PDFA_2B:
  case GPDF_CHECK_PDFA_2U:
    return 2;
  case GPDF_CHECK_PDFA_3A:
  case GPDF_CHECK_PDFA_3B:
  case GPDF_CHECK_PDFA_3U:
    return 3;
  case GPDF_CHECK_PDFA_4:
  case GPDF_CHECK_PDFA_4E:
  case GPDF_CHECK_PDFA_4F:
    return 4;
  default:
    return 0;
  }
}

char gpdf_pdfa_conformance(GPDF_CheckLevel level) {
  switch (level) {
  case GPDF_CHECK_PDFA_1A:
  case GPDF_CHECK_PDFA_2A:
  case GPDF_CHECK_PDFA_3A:
    return 'A';
  case GPDF_CHECK_PDFA_1B:
  case GPDF_CHECK_PDFA_2B:
  case GPDF_CHECK_PDFA_3B:
    return 'B';
  case GPDF_CHECK_PDFA_2U:
  case GPDF_CHECK_PDFA_3U:
    return 'U';
  case GPDF_CHECK_PDFA_4E:
    return 'E';
  case GPDF_CHECK_PDFA_4F:
    return 'F';
  default:
    return 0;
  }
}

/* The table a level's rules are in: how long, or 0 for no such level. */
static size_t table_size(GPDF_CheckLevel level) {
  if (level == GPDF_CHECK_PDFUA_1) {
    return UA_COUNT;
  }
  if (level == GPDF_CHECK_PDFUA_2) {
    return UA2_OWN_COUNT + UA2_PAIR_COUNT;
  }
  const int part = gpdf_pdfa_part(level);
  return !part     ? 0
      : part == 1 ? PDFA1_COUNT
      : part == 4 ? PDFA4_COUNT
                  : PDFA_COUNT;
}

/* A rule of that table, or NULL where the level does not ask it. */
static const GPDF_CheckRule * table_rule(GPDF_CheckLevel level, size_t at) {
  if (level == GPDF_CHECK_PDFUA_1) {
    return &UA_RULES[at];
  }
  if (level == GPDF_CHECK_PDFUA_2) {
    return at < UA2_OWN_COUNT ? &UA2_OWN[at] : &UA2_PAIRS[at - UA2_OWN_COUNT];
  }
  const int part = gpdf_pdfa_part(level);
  const gpdf_LevelRule * table = part == 1 ? PDFA1_RULES
      : part == 4                          ? PDFA4_RULES
                                           : PDFA_RULES;
  return table[at].levels & (1u << level) ? &table[at].rule : NULL;
}

size_t gpdf_check_rule_count(GPDF_CheckLevel level) {
  size_t count = 0;
  for (size_t i = 0; i < table_size(level); i++) {
    count += table_rule(level, i) != NULL;
  }
  return count;
}

const GPDF_CheckRule * gpdf_check_rule(GPDF_CheckLevel level, size_t index) {
  for (size_t i = 0; i < table_size(level); i++) {
    const GPDF_CheckRule * rule = table_rule(level, i);
    if (rule && !index--) {
      return rule;
    }
  }
  return NULL;
}

GPDF_CheckLevel gpdf_check_report_level(const GPDF_CheckReport * report) {
  return report->level;
}

GPDF_CheckReport * gpdf_check_report_new(
    const GPDF_Allocator * allocator, GPDF_CheckLevel level) {
  GPDF_CheckReport * report = allocator->calloc_fn(
      allocator->ctx, 1,
      sizeof *report + table_size(level) * sizeof report->kept[0]);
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
    a.free_fn(a.ctx, report->before);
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

/* Keep a finding of the rule at `rule` of the level's table. */
static GPDF_Result keep(GPDF_CheckReport * report, size_t rule,
    const GPDF_CheckRule * asked, GPDF_Ref object, size_t page) {
  Kept * kept = &report->kept[rule];
  if (kept->count >= MOST_EACH) {
    return GPDF_OK;
  }
  for (uint32_t i = kept->latest; i; i = report->before[i - 1]) {
    const GPDF_CheckFinding * had = &report->findings[i - 1];
    if (had->object.number == object.number &&
        had->object.generation == object.generation && had->page == page) {
      return GPDF_OK;
    }
  }
  if (report->count == report->capacity) {
    const size_t capacity = report->capacity ? 2 * report->capacity : 16;
    GPDF_CheckFinding * grown = report->allocator.realloc_fn(
        report->allocator.ctx, report->findings, capacity * sizeof *grown);
    if (grown) {
      report->findings = grown;
    }
    uint32_t * before = report->allocator.realloc_fn(
        report->allocator.ctx, report->before, capacity * sizeof *before);
    if (before) {
      report->before = before;
    }
    if (!grown || !before) {
      report->oom = true;
      return GPDF_ERR_OOM;
    }
    report->capacity = capacity;
  }
  GPDF_CheckFinding * finding = &report->findings[report->count];
  finding->rule = asked;
  finding->object = object;
  finding->page = page;
  report->before[report->count] = kept->latest;
  kept->latest = (uint32_t)++report->count;
  kept->count++;
  return GPDF_OK;
}

GPDF_Result gpdf_check_report_add(GPDF_CheckReport * report,
    const char * clause, int test, GPDF_Ref object, size_t page) {
  if (!report || !clause) {
    return GPDF_ERR_INVALID;
  }
  const size_t count = table_size(report->level);
  for (size_t rule = 0; rule < count; rule++) {
    const GPDF_CheckRule * asked = table_rule(report->level, rule);
    if (asked && asked->test == test && !strcmp(asked->clause, clause)) {
      return keep(report, rule, asked, object, page);
    }
  }
  return GPDF_ERR_INVALID;
}

bool gpdf_check_found_ua2(
    GPDF_CheckReport * report, size_t pair, GPDF_Ref object, size_t page) {
  return pair >= UA2_PAIR_COUNT ||
      keep(report, UA2_OWN_COUNT + pair, &UA2_PAIRS[pair], object, page) !=
      GPDF_ERR_OOM;
}

bool gpdf_pdfa_found(GPDF_CheckReport * report, const char * clause, int test,
    GPDF_Ref object, size_t page) {
  /* A rule the part or the level does not ask is dropped. */
  return !gpdf_pdfa_translate(gpdf_pdfa_part(report->level), &clause, &test) ||
      gpdf_pdfa_own(report, clause, test, object, page);
}

bool gpdf_pdfa_own(GPDF_CheckReport * report, const char * clause, int test,
    GPDF_Ref object, size_t page) {
  return gpdf_check_report_add(report, clause, test, object, page) !=
      GPDF_ERR_OOM;
}

GPDF_Result gpdf_check(
    GPDF_Doc * doc, GPDF_CheckLevel level, GPDF_CheckReport ** out) {
  return level == GPDF_CHECK_PDFUA_1 ? gpdf_ua_check(doc, out)
      : level == GPDF_CHECK_PDFUA_2  ? gpdf_ua2_check(doc, out)
                                     : gpdf_pdfa_check_nested(doc, level, 0, out);
}
