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
 * @file check.c
 *
 * Save each file of a list as a linearized file, and hold each result to what
 * it promises: it loads strictly, its pages have the boxes and rotation of the
 * source's, and saving it again gives the same bytes. The results are left in
 * a directory for qpdf to check.
 *
 * usage: check OUTPUT-DIRECTORY LIST
 */

#include <ghoti.io/pdf/pdf.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned long sources, made, refused, wrong;
static FILE * originals;
static FILE * rewritten;

static uint8_t * slurp(const char * path, size_t * size) {
  FILE * file = fopen(path, "rb");
  uint8_t * data = NULL;
  long length;
  if (file && !fseek(file, 0, SEEK_END) && (length = ftell(file)) >= 0 &&
      !fseek(file, 0, SEEK_SET)) {
    data = malloc(length ? (size_t)length : 1);
    if (data && fread(data, 1, (size_t)length, file) != (size_t)length) {
      free(data);
      data = NULL;
    }
    *size = (size_t)length;
  }
  if (file) {
    fclose(file);
  }
  return data;
}

typedef struct Loaded {
  GPDF_Source * source;
  GPDF_Doc * doc;
} Loaded;

static void unload(Loaded * l) {
  gpdf_doc_free(l->doc);
  gpdf_source_destroy(l->source);
  memset(l, 0, sizeof *l);
}

static bool load(Loaded * l, const uint8_t * data, size_t size, bool strict) {
  GPDF_LoadOptions options = {0};
  options.strict = strict;
  return gpdf_source_create_memory(NULL, data, size, &l->source) == GPDF_OK &&
      gpdf_doc_load(NULL, l->source, &options, &l->doc) == GPDF_OK;
}

static GPDF_Result linearize(GPDF_Doc * doc, uint8_t ** out, size_t * length) {
  GPDF_SaveOptions options = {0};
  options.mode = GPDF_SAVE_REWRITE;
  options.linearize = true;
  options.break_signatures = true;
  return gpdf_doc_save_to_memory(doc, &options, out, length);
}

static const char * reason(const GPDF_Doc * doc) {
  const GPDF_Diagnostics * all = gpdf_doc_diagnostics(doc);
  size_t count = gpdf_diagnostics_count(all);
  return gpdf_diagnostic_string(count
          ? gpdf_diagnostics_get(all, count - 1)->code
          : GPDF_DIAG_NONE);
}

static const char * compare(GPDF_Doc * a, GPDF_Doc * b) {
  size_t pages = 0;
  size_t other = 0;
  if (gpdf_doc_page_count(a, &pages) != GPDF_OK ||
      gpdf_doc_page_count(b, &other) != GPDF_OK || pages != other) {
    return "has another count of pages";
  }
  for (size_t i = 0; i < pages; i++) {
    GPDF_Page x;
    GPDF_Page y;
    if (gpdf_doc_page(a, i, &x) != GPDF_OK ||
        gpdf_doc_page(b, i, &y) != GPDF_OK ||
        memcmp(&x.media, &y.media, sizeof x.media) ||
        memcmp(&x.crop, &y.crop, sizeof x.crop) || x.rotate != y.rotate) {
      return "has a page unlike its source";
    }
  }
  return NULL;
}

static void one(const char * directory, const char * path, unsigned number) {
  Loaded from = {0};
  Loaded back = {0};
  size_t size = 0;
  uint8_t * data = slurp(path, &size);
  uint8_t * out = NULL;
  uint8_t * again = NULL;
  size_t length = 0;
  size_t second = 0;
  const char * why = NULL;
  GPDF_Result result;

  if (!data || !load(&from, data, size, false)) {
    printf("UNOPENED %s\n", path);
    goto done;
  }
  sources++;
  result = linearize(from.doc, &out, &length);
  if (result != GPDF_OK) {
    printf("REFUSED %s: %s: %s\n", path, gpdf_result_string(result),
        reason(from.doc));
    refused++;
    goto done;
  }
  made++;
  if (!load(&back, out, length, !gpdf_doc_is_encrypted(from.doc))) {
    why = "does not load";
  } else if (!gpdf_doc_is_encrypted(from.doc)) {
    why = compare(from.doc, back.doc);
    if (!why && (linearize(back.doc, &again, &second) != GPDF_OK ||
            second != length || memcmp(again, out, length))) {
      why = "linearized again is not the same";
    }
  }
  if (why) {
    printf("WRONG %s (%u): %s\n", path, number, why);
    wrong++;
  }
  {
    char name[4096];
    FILE * file;
    snprintf(name, sizeof name, "%s/%u.pdf", directory, number);
    file = fopen(name, "wb");
    if (!file || fwrite(out, 1, length, file) != length || fclose(file)) {
      fprintf(stderr, "cannot write %s\n", name);
      exit(2);
    }
    fprintf(originals, "%s\n", path);
    fprintf(rewritten, "%s\n", name);
  }
done:
  free(out);
  free(again);
  free(data);
  unload(&back);
  unload(&from);
}

int main(int argc, char * argv[]) {
  char path[4096];
  unsigned number = 0;
  FILE * list;
  if (argc != 3 || !(list = fopen(argv[2], "r"))) {
    fprintf(stderr, "usage: check OUTPUT-DIRECTORY LIST\n");
    return 2;
  }
  snprintf(path, sizeof path, "%s/originals", argv[1]);
  originals = fopen(path, "w");
  snprintf(path, sizeof path, "%s/rewritten", argv[1]);
  rewritten = fopen(path, "w");
  if (!originals || !rewritten) {
    fprintf(stderr, "check: cannot write to %s\n", argv[1]);
    return 2;
  }
  while (fgets(path, sizeof path, list)) {
    path[strcspn(path, "\n")] = 0;
    one(argv[1], path, ++number);
  }
  fclose(list);
  if (fclose(originals) || fclose(rewritten)) {
    fprintf(stderr, "check: cannot write to %s\n", argv[1]);
    return 2;
  }
  printf("linearize: %lu opened, %lu linearized, %lu refused, %lu wrong\n",
      sources, made, refused, wrong);
  return wrong ? 1 : 0;
}
