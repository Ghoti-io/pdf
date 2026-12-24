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
 * @file assemble.c
 *
 * Merge each file of a list with the one before it, and split each off at its
 * middle, and hold each result to what it promises: it is made, it loads
 * strictly, its pages have the boxes and rotation of those they came from, and
 * making it again gives the same bytes.  The results are left in a directory
 * with a plan of what each is made of, for other readers to be asked.
 *
 * usage: assemble OUTPUT-DIRECTORY LIST
 */

#include <ghoti.io/pdf/pdf.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned long sources, merged, split, refused, wrong;
static unsigned long reasons[GPDF_DIAG_CODE_COUNT];

typedef struct File {
  char path[4096];
  unsigned number; /* Its line in `sources`. */
  GPDF_Source * source;
  GPDF_Doc * doc;
  uint8_t * data;
  size_t size;
  size_t pages;
} File;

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

static void unload(File * f) {
  gpdf_doc_free(f->doc);
  gpdf_source_destroy(f->source);
  f->doc = NULL;
  f->source = NULL;
}

/* Loaded anew: an import may empty a source's cache, not change it. */
static bool load(File * f) {
  unload(f);
  return gpdf_source_create_memory(NULL, f->data, f->size, &f->source) ==
      GPDF_OK &&
      gpdf_doc_load(NULL, f->source, NULL, &f->doc) == GPDF_OK &&
      !gpdf_doc_is_encrypted(f->doc) &&
      gpdf_doc_page_count(f->doc, &f->pages) == GPDF_OK && f->pages;
}

typedef struct Slice {
  File * file;
  size_t first;
  size_t count;
} Slice;

/* The document of some slices, or NULL with the reason counted. */
static uint8_t * make(
    const Slice * slices, size_t n, const char * what, size_t * length) {
  GPDF_Doc * made = NULL;
  uint8_t * out = NULL;
  size_t at = 0;
  GPDF_Result result = gpdf_doc_create(NULL, &made);

  for (size_t i = 0; result == GPDF_OK && i < n; i++) {
    size_t * chosen = malloc(slices[i].count * sizeof *chosen);
    for (size_t k = 0; chosen && k < slices[i].count; k++) {
      chosen[k] = slices[i].first + k;
    }
    result = chosen ? gpdf_doc_import_pages(made, at, slices[i].file->doc,
                          chosen, slices[i].count, NULL)
                    : GPDF_ERR_OOM;
    free(chosen);
    at += slices[i].count;
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_save_to_memory(made, NULL, &out, length);
  }
  if (result != GPDF_OK) {
    const GPDF_Diagnostics * all = gpdf_doc_diagnostics(made);
    size_t count = gpdf_diagnostics_count(all);
    GPDF_DiagnosticCode code = count
        ? gpdf_diagnostics_get(all, count - 1)->code
        : GPDF_DIAG_NONE;
    printf("REFUSED %s [%s]: %s: %s\n", slices[n - 1].file->path, what,
        gpdf_result_string(result), gpdf_diagnostic_string(code));
    reasons[code]++;
    refused++;
  }
  gpdf_doc_free(made);
  return out;
}

static bool same_page(const GPDF_Page * a, const GPDF_Page * b) {
  return !memcmp(&a->media, &b->media, sizeof a->media) &&
      !memcmp(&a->crop, &b->crop, sizeof a->crop) &&
      a->rotate == b->rotate && a->user_unit >= b->user_unit &&
      a->user_unit <= b->user_unit;
}

static void check(const uint8_t * out, size_t length, const Slice * slices,
    size_t n, const char * what) {
  GPDF_Source * source = NULL;
  GPDF_Doc * doc = NULL;
  GPDF_LoadOptions options = {0};
  const char * path = slices[n - 1].file->path;
  const char * why = NULL;
  size_t total = 0;
  size_t pages = 0;
  size_t at = 0;

  options.strict = true;
  for (size_t i = 0; i < n; i++) {
    total += slices[i].count;
  }
  if (gpdf_source_create_memory(NULL, out, length, &source) != GPDF_OK ||
      gpdf_doc_load(NULL, source, &options, &doc) != GPDF_OK) {
    why = "does not load strictly";
  } else if (gpdf_doc_page_count(doc, &pages) != GPDF_OK || pages != total) {
    why = "has another count of pages";
  }
  for (size_t i = 0; !why && i < n; i++) {
    for (size_t k = 0; !why && k < slices[i].count; k++) {
      GPDF_Page a;
      GPDF_Page b;
      if (gpdf_doc_page(slices[i].file->doc, slices[i].first + k, &a) !=
              GPDF_OK ||
          gpdf_doc_page(doc, at, &b) != GPDF_OK || !same_page(&a, &b)) {
        why = "has a page unlike its source";
      }
      at++;
    }
  }
  if (why) {
    printf("WRONG %s [%s]: %s\n", path, what, why);
    wrong++;
  }
  gpdf_doc_free(doc);
  gpdf_source_destroy(source);
}

static void result_of(const Slice * slices, size_t n, const char * what,
    const char * directory, unsigned * number, FILE * plan,
    unsigned long * made) {
  size_t length = 0;
  size_t again_length = 0;
  uint8_t * out = make(slices, n, what, &length);
  uint8_t * again = NULL;
  char name[4096];
  FILE * file;

  if (!out) {
    return;
  }
  /* The sources loaded anew, and the same again. */
  for (size_t i = 0; i < n; i++) {
    (void)load(slices[i].file);
  }
  again = make(slices, n, what, &again_length);
  if (!again || again_length != length || memcmp(out, again, length)) {
    printf("WRONG %s [%s]: made twice, two files\n", slices[n - 1].file->path,
        what);
    wrong++;
  }
  check(out, length, slices, n, what);
  snprintf(name, sizeof name, "%s/%u.pdf", directory, *number);
  file = fopen(name, "wb");
  if (file && fwrite(out, 1, length, file) == length && !fclose(file)) {
    fprintf(plan, "%s", name);
    for (size_t i = 0; i < n; i++) {
      fprintf(plan, "\t%u:%zu:%zu:%zu", slices[i].file->number,
          slices[i].first, slices[i].count, slices[i].file->pages);
    }
    fputc('\n', plan);
    (*number)++;
    (*made)++;
  } else {
    printf("WRONG %s [%s]: cannot be kept\n", slices[n - 1].file->path, what);
    wrong++;
  }
  free(out);
  free(again);
}

int main(int argc, char * argv[]) {
  static File files[2];
  unsigned current = 0;
  unsigned number = 0;
  bool have = false;
  char path[4096];
  char name[4096];
  FILE * list;
  FILE * originals;
  FILE * plan;

  if (argc != 3 || !(list = fopen(argv[2], "r"))) {
    fprintf(stderr, "usage: assemble OUTPUT-DIRECTORY LIST\n");
    return 2;
  }
  snprintf(name, sizeof name, "%s/originals", argv[1]);
  originals = fopen(name, "w");
  snprintf(name, sizeof name, "%s/plan", argv[1]);
  plan = fopen(name, "w");
  if (!originals || !plan) {
    fprintf(stderr, "assemble: cannot write to %s\n", argv[1]);
    return 2;
  }
  while (fgets(path, sizeof path, list)) {
    File * f = &files[current];
    path[strcspn(path, "\n")] = 0;
    unload(f);
    free(f->data);
    snprintf(f->path, sizeof f->path, "%s", path);
    f->data = slurp(path, &f->size);
    if (!f->data || !load(f)) {
      continue;
    }
    f->number = (unsigned)sources++;
    fprintf(originals, "%s\n", path);
    if (have) {
      File * before = &files[!current];
      Slice both[2] = {
          {before, 0, before->pages}, {f, 0, f->pages}};
      if (load(before) && load(f)) {
        result_of(both, 2, "merge", argv[1], &number, plan, &merged);
      }
    }
    if (f->pages > 1 && load(f)) {
      Slice half = {f, f->pages / 2, f->pages - f->pages / 2};
      result_of(&half, 1, "split", argv[1], &number, plan, &split);
    }
    fflush(stdout);
    have = true;
    current = !current;
  }
  fclose(list);
  for (size_t i = 0; i < 2; i++) {
    unload(&files[i]);
    free(files[i].data);
  }
  if (fclose(originals) || fclose(plan)) {
    return 2;
  }
  printf("sources %lu, merged %lu, split %lu, refused %lu, wrong %lu\n",
      sources, merged, split, refused, wrong);
  for (size_t i = 0; i < GPDF_DIAG_CODE_COUNT; i++) {
    if (reasons[i]) {
      printf("  refused, %s: %lu\n",
          gpdf_diagnostic_string((GPDF_DiagnosticCode)i), reasons[i]);
    }
  }
  return sources && !wrong ? 0 : 1;
}
