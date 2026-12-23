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
 * The entry points that exist take no input from a file, so this drives them
 * with bytes: a result code, and limits filled over whatever was there.
 */

#include <ghoti.io/pdf/pdf.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static int saw_known;
static int saw_unknown;

int LLVMFuzzerTestOneInput(const uint8_t * data, size_t size);
int gpdf_fuzz_unreached(void);

int LLVMFuzzerTestOneInput(const uint8_t * data, size_t size) {
  if (size < 1) {
    return 0;
  }
  GPDF_Result result = (GPDF_Result)(data[0] % (2 * GPDF_RESULT_COUNT));
  const char * text = gpdf_result_string(result);
  if (!text) {
    abort();
  }
  if (result < GPDF_RESULT_COUNT) {
    saw_known = 1;
  }
  else {
    saw_unknown = 1;
  }
  GPDF_Limits limits;
  size_t n = size - 1 < sizeof limits ? size - 1 : sizeof limits;
  memset(&limits, 0, sizeof limits);
  memcpy(&limits, data + 1, n);
  gpdf_limits_default(&limits);
  if (limits.max_objects == 0) {
    abort();
  }
  return 0;
}

/* The number of outcomes the inputs so far never reached. */
int gpdf_fuzz_unreached(void) {
  return !saw_known + !saw_unknown;
}
