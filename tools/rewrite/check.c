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
 * Rewrite every file of a list and hold each rewrite to what it promises: it
 * loads strictly, its object graph is the original's, and saving it again, or
 * the original again, gives the same bytes.  The rewrites are left in a
 * directory, with a list of them beside a list of their originals, for other
 * readers to be asked.
 *
 * usage: check OUTPUT-DIRECTORY LIST
 */

#include "same.h"

#include <stdio.h>

typedef struct Variant {
  const char * name;
  GPDF_Structure structure;
  bool compress;
  const char * suffix; /* Of the file kept, or NULL to keep none. */
} Variant;

static const Variant VARIANTS[] = {
    {"table", GPDF_STRUCTURE_TABLE, false, ".table.pdf"},
    {"streams", GPDF_STRUCTURE_STREAMS, false, NULL},
    {"compressed", GPDF_STRUCTURE_STREAMS, true, ".pdf"},
};
#define VARIANT_COUNT (sizeof VARIANTS / sizeof VARIANTS[0])

static unsigned long files, unloaded, saved, lost, repaired_sources;
static unsigned long refused[GPDF_DIAG_CODE_COUNT], refusals, wrong;

static void fail(const char * path, const char * variant, const char * what) {
  printf("WRONG %s [%s]: %s\n", path, variant, what);
  wrong++;
}

typedef struct File {
  GPDF_Source * source;
  GPDF_Doc * doc;
} File;

static GPDF_Result load(
    File * f, const void * data, size_t size, bool strict) {
  GPDF_Limits limits;
  GPDF_LoadOptions options = {0};
  GPDF_Result result =
      gpdf_source_create_memory(NULL, data, size, &f->source);

  /* The comparison reads everything and empties nothing. */
  gpdf_limits_default(&limits);
  limits.max_cache_bytes = (uint64_t)1 << 32;
  options.limits = &limits;
  options.strict = strict;
  f->doc = NULL;
  return result == GPDF_OK
      ? gpdf_doc_load(NULL, f->source, &options, &f->doc)
      : result;
}

static void unload(File * f) {
  gpdf_doc_free(f->doc);
  gpdf_source_destroy(f->source);
}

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

static bool keep(const char * path, const uint8_t * data, size_t size) {
  FILE * file = fopen(path, "wb");
  bool ok = file && fwrite(data, 1, size, file) == size;
  return file && !fclose(file) && ok;
}

static void one(const char * path, const char * directory, unsigned number,
    FILE * originals, FILE * rewritten) {
  size_t size = 0;
  uint8_t * data = slurp(path, &size);
  size_t v;

  if (!data) {
    fail(path, "read", "cannot be read");
    return;
  }
  files++;
  for (v = 0; v < VARIANT_COUNT; v++) {
    const Variant * variant = &VARIANTS[v];
    GPDF_SaveOptions options = {0};
    File a = {0};
    uint8_t * out = NULL;
    size_t length = 0;
    GPDF_Result result = load(&a, data, size, false);

    if (result != GPDF_OK) {
      unloaded += !v;
      unload(&a);
      break;
    }
    options.structure = variant->structure;
    options.compress_streams = variant->compress;
    result = gpdf_doc_save_to_memory(a.doc, &options, &out, &length);
    if (result != GPDF_OK) {
      if (!v) {
        const GPDF_Diagnostics * all = gpdf_doc_diagnostics(a.doc);
        size_t count = gpdf_diagnostics_count(all);
        GPDF_DiagnosticCode code = count
            ? gpdf_diagnostics_get(all, count - 1)->code
            : GPDF_DIAG_NONE;
        printf("REFUSED %s: %s: %s\n", path, gpdf_result_string(result),
            gpdf_diagnostic_string(code));
        refused[code]++;
        refusals++;
      }
      unload(&a);
      if (!v) {
        break;
      }
      fail(path, variant->name, "saved one way and not another");
      continue;
    }
    if (!v) {
      const GPDF_Diagnostics * all = gpdf_doc_diagnostics(a.doc);
      size_t i;
      saved++;
      repaired_sources += gpdf_doc_is_repaired(a.doc);
      for (i = 0; i < gpdf_diagnostics_count(all); i++) {
        if (gpdf_diagnostics_get(all, i)->code ==
            GPDF_DIAG_SAVE_OBJECT_LOST) {
          printf("LOST %s\n", path);
          lost++;
          break;
        }
      }
    }
    {
      File b = {0};
      File fresh = {0};
      uint32_t at = 0;
      uint8_t * again = NULL;
      size_t again_length = 0;

      if (gpdf_doc_save_to_memory(
              a.doc, &options, &again, &again_length) != GPDF_OK ||
          !gpdf_same_bytes(out, length, again, again_length)) {
        fail(path, variant->name, "saved twice, two files");
      }
      free(again);
      again = NULL;
      if (load(&b, out, length, true) != GPDF_OK) {
        fail(path, variant->name, "the rewrite does not load strictly");
      } else {
        if (load(&fresh, data, size, false) != GPDF_OK) {
          fail(path, variant->name, "the original does not load twice");
        } else {
          const char * why = gpdf_same_graph(fresh.doc, b.doc, &at);
          if (why) {
            char text[128];
            snprintf(text, sizeof text, "%s, at %u", why, at);
            fail(path, variant->name, text);
          }
        }
        unload(&fresh);
        if (gpdf_doc_is_repaired(b.doc)) {
          fail(path, variant->name, "the rewrite needed repair");
        }
        if (gpdf_doc_save_to_memory(
                b.doc, &options, &again, &again_length) != GPDF_OK ||
            !gpdf_same_bytes(out, length, again, again_length)) {
          fail(path, variant->name, "a rewrite of the rewrite differs");
        }
        free(again);
      }
      unload(&b);
    }
    if (variant->suffix) {
      char name[4096];
      snprintf(name, sizeof name, "%s/%u%s", directory, number,
          variant->suffix);
      if (!keep(name, out, length)) {
        fail(path, variant->name, "cannot be kept");
      } else if (variant->compress) {
        fprintf(originals, "%s\n", path);
        fprintf(rewritten, "%s\n", name);
      }
    }
    free(out);
    unload(&a);
  }
  free(data);
}

int main(int argc, char * argv[]) {
  char path[4096];
  char name[4096];
  unsigned number = 0;
  FILE * list;
  FILE * originals;
  FILE * rewritten;
  size_t i;

  if (argc != 3 || !(list = fopen(argv[2], "r"))) {
    fprintf(stderr, "usage: check OUTPUT-DIRECTORY LIST\n");
    return 2;
  }
  snprintf(name, sizeof name, "%s/originals", argv[1]);
  originals = fopen(name, "w");
  snprintf(name, sizeof name, "%s/rewritten", argv[1]);
  rewritten = fopen(name, "w");
  if (!originals || !rewritten) {
    fprintf(stderr, "check: cannot write to %s\n", argv[1]);
    return 2;
  }
  while (fgets(path, sizeof path, list)) {
    path[strcspn(path, "\n")] = 0;
    one(path, argv[1], number++, originals, rewritten);
    fflush(stdout);
  }
  fclose(list);
  if (fclose(originals) || fclose(rewritten)) {
    return 2;
  }
  printf("files %lu, not loaded %lu, rewritten %lu, refused %lu\n", files,
      unloaded, saved, refusals);
  for (i = 0; i < GPDF_DIAG_CODE_COUNT; i++) {
    if (refused[i]) {
      printf("  refused, %s: %lu\n",
          gpdf_diagnostic_string((GPDF_DiagnosticCode)i), refused[i]);
    }
  }
  printf("from repaired files %lu, with an object lost %lu, wrong %lu\n",
      repaired_sources, lost, wrong);
  return files && !wrong ? 0 : 1;
}
