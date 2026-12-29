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
 * Set every field of the forms among some files that takes a value, save each,
 * and write down what was set, for check.py and check.mjs.  Usage: fill OUT-DIR
 * LIST, where LIST names one file to a line.  Writes OUT-DIR/N.pdf and
 * OUT-DIR/N.tsv: kind, name in hexadecimal, and the values in hexadecimal; for
 * a button with options, `=` and the export value the state stands for.
 */

#include <ghoti.io/pdf/pdf.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MOST_FIELDS 200

static GPDF_Result read_at(void * context, uint64_t offset, void * buffer,
    size_t size, size_t * got) {
  FILE * file = context;
  if (fseek(file, (long)offset, SEEK_SET) != 0) {
    return GPDF_ERR_IO;
  }
  *got = fread(buffer, 1, size, file);
  return ferror(file) ? GPDF_ERR_IO : GPDF_OK;
}

static void hex(FILE * out, const char * text) {
  for (; *text; text++) {
    fprintf(out, "%02x", (unsigned char)*text);
  }
}

/* Set a field to something of its own; 0 where it takes nothing. */
static int fill(GPDF_Doc * doc, size_t index, const GPDF_Field * f) {
  char text[32];
  const char * values[2];
  size_t count = 1;
  switch (f->type) {
  case GPDF_FIELD_TEXT:
    snprintf(text, sizeof text, "v%zu \xC3\xA9(", index);
    if (f->max_length && f->max_length < 8) {
      snprintf(text, sizeof text, "%.*s", (int)f->max_length, "vvvvvvvv");
    }
    values[0] = text;
    break;
  case GPDF_FIELD_CHECK_BOX:
  case GPDF_FIELD_RADIO:
    values[0] = NULL;
    for (size_t i = 0; i < f->widget_count; i++) {
      values[0] = f->widgets[i].on_state ? f->widgets[i].on_state : values[0];
    }
    break;
  case GPDF_FIELD_COMBO:
  case GPDF_FIELD_LIST:
    if (!f->option_count) {
      return 0;
    }
    values[0] = f->options[f->option_count - 1].export_value;
    if (f->flags & GPDF_FIELD_MULTI_SELECT && f->option_count > 1) {
      values[1] = values[0];
      values[0] = f->options[0].export_value;
      count = 2;
    }
    break;
  default:
    return 0;
  }
  return values[0] &&
      gpdf_doc_field_set(doc, index, values, count) == GPDF_OK;
}

static int one(const char * path, const char * directory, size_t number) {
  char name[4096];
  FILE * file = fopen(path, "rb");
  GPDF_Source * source = NULL;
  GPDF_Doc * doc = NULL;
  GPDF_SaveOptions options;
  uint8_t * saved = NULL;
  size_t length = 0;
  size_t count = 0;
  size_t set = 0;
  char * wanted = NULL;
  int done = 0;
  long size;

  if (!file) {
    fprintf(stderr, "fill: cannot open %s\n", path);
    exit(2);
  }
  size = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
  memset(&options, 0, sizeof options);
  options.mode = GPDF_SAVE_REWRITE;
  if (size >= 0 &&
      gpdf_source_create_callbacks(
          NULL, read_at, file, (uint64_t)size, &source) == GPDF_OK &&
      gpdf_doc_load(NULL, source, NULL, &doc) == GPDF_OK &&
      gpdf_doc_field_count(doc, &count) == GPDF_OK && count) {
    wanted = calloc(count < MOST_FIELDS ? count : MOST_FIELDS, 1);
    for (size_t i = 0; wanted && i < count && i < MOST_FIELDS; i++) {
      GPDF_Field f;
      if (gpdf_doc_field(doc, i, &f) == GPDF_OK && fill(doc, i, &f)) {
        wanted[i] = 1;
        set++;
      }
    }
    if (set &&
        gpdf_doc_save_to_memory(doc, &options, &saved, &length) == GPDF_OK) {
      snprintf(name, sizeof name, "%s/%zu.pdf", directory, number);
      FILE * out = fopen(name, "wb");
      done = out && fwrite(saved, 1, length, out) == length;
      done = out && !fclose(out) && done;
      snprintf(name, sizeof name, "%s/%zu.tsv", directory, number);
      FILE * tsv = done ? fopen(name, "w") : NULL;
      done = tsv != NULL;
      for (size_t i = 0; tsv && i < count && i < MOST_FIELDS; i++) {
        GPDF_Field f;
        if (!wanted[i] || gpdf_doc_field(doc, i, &f) != GPDF_OK) {
          continue;
        }
        fprintf(tsv, "%d\t", (int)f.type);
        hex(tsv, f.name);
        for (size_t v = 0; v < f.value_count; v++) {
          fputc('\t', tsv);
          hex(tsv, f.values[v]);
        }
        /* Some readers tell a button's value as its option's. */
        for (size_t i = 0; f.value_count == 1 && i < f.option_count &&
            i < f.widget_count; i++) {
          if ((f.type == GPDF_FIELD_CHECK_BOX ||
                  f.type == GPDF_FIELD_RADIO) &&
              f.widgets[i].on_state &&
              !strcmp(f.widgets[i].on_state, f.values[0])) {
            fputs("\t=", tsv);
            hex(tsv, f.options[i].export_value);
            break;
          }
        }
        fputc('\n', tsv);
      }
      done = tsv && !fclose(tsv) && done;
    }
  }
  free(saved);
  free(wanted);
  gpdf_doc_free(doc);
  gpdf_source_destroy(source);
  fclose(file);
  return done;
}

int main(int argc, char * argv[]) {
  char line[4096];
  char name[4096];
  size_t filled = 0;
  if (argc != 3) {
    fprintf(stderr, "usage: fill OUT-DIR LIST\n");
    return 2;
  }
  FILE * list = fopen(argv[2], "r");
  snprintf(name, sizeof name, "%s/files", argv[1]);
  FILE * files = fopen(name, "w");
  if (!list || !files) {
    fprintf(stderr, "fill: cannot open the list or the output\n");
    return 2;
  }
  while (fgets(line, sizeof line, list)) {
    line[strcspn(line, "\n")] = '\0';
    if (one(line, argv[1], filled)) {
      fprintf(files, "%zu\t%s\n", filled, line);
      filled++;
    }
  }
  fclose(list);
  printf("fill: %zu forms filled\n", filled);
  return fclose(files) == 0 ? 0 : 2;
}
