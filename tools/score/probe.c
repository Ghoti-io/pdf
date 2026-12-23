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
 * read. Anything else is a crash. Opening is gpdf_doc_load(); the reason for a
 * refusal is written to standard output.
 */

#include <ghoti.io/pdf/pdf.h>
#include <stdio.h>

static GPDF_Result read_at(void * context, uint64_t offset, void * buffer,
    size_t size, size_t * got) {
  FILE * file = context;
  if (fseek(file, (long)offset, SEEK_SET)) {
    return GPDF_ERR_IO;
  }
  *got = fread(buffer, 1, size, file);
  return ferror(file) ? GPDF_ERR_IO : GPDF_OK;
}

static GPDF_Result try_open(FILE * file, GPDF_Diagnostic * failure) {
  GPDF_Source * source = NULL;
  GPDF_Doc * doc = NULL;
  GPDF_LoadOptions options = {0};
  GPDF_Result result;
  long size;

  if (fseek(file, 0, SEEK_END) || (size = ftell(file)) < 0) {
    return GPDF_ERR_IO;
  }
  result = gpdf_source_create_callbacks(
      NULL, read_at, file, (uint64_t)size, &source);
  if (result == GPDF_OK) {
    options.failure = failure;
    result = gpdf_doc_load(NULL, source, &options, &doc);
  }
  gpdf_doc_free(doc);
  gpdf_source_destroy(source);
  return result;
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
  GPDF_Diagnostic failure = {GPDF_DIAG_NONE, 0};
  GPDF_Result result = try_open(file, &failure);
  fclose(file);
  if (result == GPDF_ERR_IO) {
    return 2;
  }
  if (result != GPDF_OK) {
    printf("%s: %s\n", gpdf_result_string(result),
        gpdf_diagnostic_string(failure.code));
    return 1;
  }
  return 0;
}
