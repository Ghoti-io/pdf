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

/*
 * The check is written in PDF/A-2's numbering.  Parts 1 and 4 ask much of the
 * same under other numbers; this says which.  A rule with no row here is one the
 * part does not ask.  What such a part asks and part 2 does not is
 * reported under its own numbers, and does not pass through here.
 */

#include "pdfa_internal.h"
#include <string.h>

/* Part 2's requirements `first` to `last` of `from` are those of `to`, the
 * number moved by `move`. */
typedef struct {
  const char * from;
  int first;
  int last;
  const char * to;
  int move;
} Row;

static const Row PART_4[] = {
    {"6.1.2", 1, 2, "6.1.2", 0},
    {"6.1.3", 1, 3, "6.1.3", 0},
    {"6.1.4", 2, 2, "6.1.4", -1},
    {"6.1.6", 1, 2, "6.1.5", 0},
    {"6.1.7.1", 1, 1, "6.1.6.1", 0},
    {"6.1.7.1", 3, 3, "6.1.6.1", -1},
    {"6.1.7.2", 1, 1, "6.1.6.2", 0},
    {"6.1.8", 1, 1, "6.1.7", 0},
    {"6.1.9", 1, 1, "6.1.8", 0},
    {"6.1.10", 1, 1, "6.1.9", 0},
    {"6.1.12", 1, 1, "6.1.11", 0},
    {"6.2.2", 1, 2, "6.2.2", 0},
    {"6.2.3", 1, 3, "6.2.3", 0},
    {"6.2.4.2", 1, 2, "6.2.4.2", 0},
    {"6.2.4.3", 2, 4, "6.2.4.3", 0},
    {"6.2.4.4", 1, 2, "6.2.4.4", 0},
    {"6.2.5", 1, 6, "6.2.5", 0},
    {"6.2.8", 1, 5, "6.2.7.1", 0},
    {"6.2.8.3", 1, 5, "6.2.7.3", 0},
    {"6.2.9", 1, 1, "6.2.8.1", 0},
    {"6.2.9", 2, 2, "6.2.8.2", -1},
    {"6.2.10", 1, 2, "6.2.9", 0},
    {"6.2.11.2", 1, 7, "6.2.10.2", 0},
    {"6.2.11.3.1", 1, 1, "6.2.10.3.1", 0},
    {"6.2.11.3.2", 1, 1, "6.2.10.3.2", 0},
    {"6.2.11.3.3", 1, 3, "6.2.10.3.3", 0},
    {"6.2.11.4.1", 1, 2, "6.2.10.4.1", 0},
    {"6.2.11.5", 1, 1, "6.2.10.5", 0},
    {"6.2.11.6", 1, 4, "6.2.10.6", 0},
    {"6.2.11.7.2", 2, 2, "6.2.10.7", -1},
    {"6.2.11.8", 1, 1, "6.2.10.9", 0},
    {"6.3.1", 1, 1, "6.3.1", 0},
    {"6.3.2", 1, 2, "6.3.2", 0},
    {"6.3.3", 1, 4, "6.3.3", 0},
    {"6.4.1", 1, 1, "6.4.1", 0},
    {"6.4.1", 3, 3, "6.4.1", -1},
    {"6.4.2", 1, 2, "6.4.2", 0},
    {"6.5.1", 1, 2, "6.6.1", 0},
    {"6.6.2.1", 1, 5, "6.7.2.1", 0},
    {"6.8", 1, 2, "6.9", 0},
    {"6.8", 3, 3, "6.9", 1},
    {"6.8", 5, 5, "6.9", -2},
    {"6.9", 1, 3, "6.10", 0},
    {"6.10", 1, 2, "6.11", 0},
    {"6.11", 1, 1, "6.12", 0},
};

static const Row PART_1[] = {
    {"6.1.2", 1, 2, "6.1.2", 0},
    {"6.1.3", 1, 3, "6.1.3", 0},
    {"6.1.4", 1, 2, "6.1.4", 0},
    {"6.1.6", 1, 2, "6.1.6", 0},
    {"6.1.7.1", 1, 3, "6.1.7", 0},
    {"6.1.7.2", 1, 1, "6.1.10", 0},
    {"6.1.9", 1, 1, "6.1.8", 0},
    {"6.1.10", 1, 1, "6.1.10", 1},
    {"6.1.13", 1, 4, "6.1.12", 0},
    {"6.1.13", 7, 10, "6.1.12", 0},
    {"6.2.2", 1, 1, "6.2.10", 0},
    {"6.2.3", 1, 2, "6.2.2", 0},
    {"6.2.4.2", 1, 1, "6.2.3.2", 0},
    {"6.2.4.3", 2, 4, "6.2.3.3", -1},
    {"6.2.5", 1, 2, "6.2.8", 0},
    {"6.2.6", 1, 1, "6.2.9", 0},
    {"6.2.8", 1, 5, "6.2.4", 0},
    {"6.2.9", 2, 2, "6.2.6", -1},
    {"6.2.9", 3, 3, "6.2.7", -2},
    {"6.2.11.2", 1, 7, "6.3.2", 0},
    {"6.2.11.3.1", 1, 1, "6.3.3.1", 0},
    {"6.2.11.3.2", 1, 1, "6.3.3.2", 0},
    {"6.2.11.3.3", 1, 2, "6.3.3.3", 0},
    {"6.2.11.4.1", 1, 1, "6.3.4", 0},
    {"6.2.11.4.1", 2, 2, "6.3.5", -1},
    {"6.2.11.4.2", 1, 2, "6.3.5", 1},
    {"6.2.11.5", 1, 1, "6.3.6", 0},
    {"6.2.11.6", 2, 4, "6.3.7", -1},
    {"6.2.11.7.2", 1, 1, "6.3.8", 0},
    {"6.3.1", 1, 1, "6.5.2", 0},
    {"6.3.3", 2, 4, "6.5.3", 2},
    {"6.4.1", 3, 3, "6.9", -2},
    {"6.5.1", 1, 2, "6.6.1", 0},
    {"6.5.2", 1, 1, "6.6.2", 2},
    {"6.6.2.1", 1, 1, "6.7.2", 0},
    {"6.6.2.1", 2, 3, "6.7.5", -1},
    {"6.6.2.1", 4, 4, "6.7.9", -3},
    {"6.6.2.3.1", 1, 2, "6.7.9", 1},
    {"6.6.2.3.2", 1, 1, "6.7.8", 0},
    {"6.6.2.3.3", 1, 18, "6.7.8", 1},
    {"6.6.4", 1, 6, "6.7.11", 0},
    {"6.7.2.2", 1, 1, "6.8.2.2", 0},
    {"6.7.3.3", 1, 1, "6.8.3.3", 0},
    {"6.7.3.4", 1, 2, "6.8.3.4", 0},
    {"6.7.4", 1, 1, "6.8.4", 0},
};

bool gpdf_pdfa_translate(int part, const char ** clause, int * test) {
  /* PDF/UA's rules come this way too, under their own numbers. */
  if (part != 1 && part != 4) {
    return true;
  }
  const Row * rows = part == 4 ? PART_4 : PART_1;
  const size_t count = part == 4 ? sizeof PART_4 / sizeof PART_4[0]
                                 : sizeof PART_1 / sizeof PART_1[0];
  for (size_t i = 0; i < count; i++) {
    const Row * row = &rows[i];
    if (*test >= row->first && *test <= row->last &&
        !strcmp(*clause, row->from)) {
      *clause = row->to;
      *test += row->move;
      return true;
    }
  }
  return false;
}
