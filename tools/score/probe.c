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
 * Try to open one file with the library, for the corpus score.
 *
 * The exit status is the verdict: 0 opened, 1 refused, 2 the file could not be
 * read. Anything else is a crash. The library has no reader yet, so every file
 * that can be read is refused; the function that opens a document replaces
 * try_open().
 */

#include <ghoti.io/pdf/pdf.h>
#include <stdio.h>

static GPDF_Result try_open(FILE * file) {
  (void)file;
  return GPDF_ERR_UNSUPPORTED;
}

int main(int argc, char * argv[]) {
  if (argc != 2) {
    fprintf(stderr, "usage: probe FILE\n");
    return 2;
  }
  FILE * file = fopen(argv[1], "rb");
  if (!file) {
    fprintf(stderr, "probe: cannot open %s\n", argv[1]);
    return 2;
  }
  GPDF_Result result = try_open(file);
  fclose(file);
  if (result != GPDF_OK) {
    printf("%s\n", gpdf_result_string(result));
    return 1;
  }
  return 0;
}
