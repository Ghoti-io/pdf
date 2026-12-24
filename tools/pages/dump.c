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
 * Write what the library says of each file's pages, labels, outline, named
 * destinations and layers, for compare.py to hold against other readers.
 *
 * usage: dump OUTPUT-DIRECTORY LIST
 *
 * Each file of the list gives NUMBER.ours.json.  Strings are hexadecimal.
 */

#include <ghoti.io/pdf/pdf.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* What of a file is compared; the other readers are held to the same. */
#define PAGES 500
#define ENTRIES 3000

static void hex(FILE * out, const void * data, size_t length) {
  const uint8_t * bytes = data;
  fputc('"', out);
  for (size_t i = 0; i < length; i++) {
    fprintf(out, "%02x", bytes[i]);
  }
  fputc('"', out);
}

static void page_number(FILE * out, size_t page) {
  if (page == GPDF_NO_PAGE) {
    fputs("null", out);
  } else {
    fprintf(out, "%zu", page);
  }
}

static void pages(FILE * out, GPDF_Doc * doc) {
  size_t count = 0;
  GPDF_Result result = gpdf_doc_page_count(doc, &count);

  if (result != GPDF_OK) {
    fprintf(out, ",\"pages_error\":\"%s\"", gpdf_result_string(result));
    return;
  }
  fprintf(out, ",\"count\":%zu,\"page\":[", count);
  for (size_t i = 0; i < count && i < PAGES; i++) {
    GPDF_Page page;
    fputs(i ? "," : "", out);
    if (gpdf_doc_page(doc, i, &page) != GPDF_OK) {
      fputs("null", out);
      continue;
    }
    fprintf(out, "[[%.9g,%.9g,%.9g,%.9g],%d,%.9g]", page.crop.left,
        page.crop.bottom, page.crop.right, page.crop.top, page.rotate,
        page.user_unit);
  }
  fputs("],\"labels\":[", out);
  for (size_t i = 0; i < count && i < PAGES; i++) {
    char * label = NULL;
    size_t length = 0;
    fputs(i ? "," : "", out);
    if (gpdf_doc_page_label(doc, i, &label, &length) != GPDF_OK) {
      fputs("null", out);
      continue;
    }
    hex(out, label, length);
    free(label);
  }
  fputc(']', out);
}

static void outline(FILE * out, GPDF_Doc * doc) {
  size_t count = 0;
  GPDF_Result result = gpdf_doc_outline_count(doc, &count);

  if (result != GPDF_OK) {
    fprintf(out, ",\"outline_error\":\"%s\"", gpdf_result_string(result));
    return;
  }
  fputs(",\"outline\":[", out);
  for (size_t i = 0; i < count && i < ENTRIES; i++) {
    const GPDF_OutlineItem * item = NULL;
    (void)gpdf_doc_outline_item(doc, i, &item);
    fprintf(out, "%s[%u,", i ? "," : "", item->level);
    hex(out, item->title, item->title_length);
    fputc(',', out);
    page_number(out, item->destination.page);
    fputc(']', out);
  }
  fputc(']', out);
}

static void named(FILE * out, GPDF_Doc * doc) {
  size_t count = 0;
  GPDF_Result result = gpdf_doc_named_count(doc, &count);

  if (result != GPDF_OK) {
    fprintf(out, ",\"named_error\":\"%s\"", gpdf_result_string(result));
    return;
  }
  fputs(",\"named\":[", out);
  for (size_t i = 0; i < count && i < ENTRIES; i++) {
    const uint8_t * name = NULL;
    size_t length = 0;
    GPDF_Destination destination;
    char * text = NULL;
    size_t made = 0;
    (void)gpdf_doc_named_destination(doc, i, &name, &length, &destination);
    fputs(i ? ",[" : "[", out);
    hex(out, name, length);
    fputc(',', out);
    if (gpdf_text_decode(NULL, name, length, &text, &made) == GPDF_OK) {
      hex(out, text, made);
      free(text);
    } else {
      fputs("null", out);
    }
    fputc(',', out);
    page_number(out, destination.page);
    fprintf(out, ",%d]", (int)destination.kind);
  }
  fputc(']', out);
}

static void layers(FILE * out, GPDF_Doc * doc) {
  size_t count = 0;
  GPDF_Result result = gpdf_doc_layer_count(doc, &count);

  if (result != GPDF_OK) {
    fprintf(out, ",\"layers_error\":\"%s\"", gpdf_result_string(result));
    return;
  }
  fputs(",\"layers\":[", out);
  for (size_t i = 0; i < count && i < ENTRIES; i++) {
    GPDF_Layer layer;
    (void)gpdf_doc_layer(doc, i, &layer);
    fprintf(out, "%s[\"%uR", i ? "," : "", layer.ref.number);
    if (layer.ref.generation) {
      fprintf(out, "%u", layer.ref.generation);
    }
    fputs("\",", out);
    hex(out, layer.name, layer.name_length);
    fprintf(out, ",%s]", layer.on ? "true" : "false");
  }
  fputc(']', out);
}

static void one(const char * path, const char * result_path) {
  FILE * in = fopen(path, "rb");
  FILE * out = fopen(result_path, "w");
  GPDF_Source * source = NULL;
  GPDF_Doc * doc = NULL;
  uint8_t * data = NULL;
  long size = 0;

  if (in && !fseek(in, 0, SEEK_END) && (size = ftell(in)) >= 0 &&
      !fseek(in, 0, SEEK_SET)) {
    data = malloc((size_t)size + 1);
    if (data && fread(data, 1, (size_t)size, in) != (size_t)size) {
      free(data);
      data = NULL;
    }
  }
  if (out && data &&
      gpdf_source_create_memory(NULL, data, (size_t)size, &source) ==
          GPDF_OK &&
      gpdf_doc_load(NULL, source, NULL, &doc) == GPDF_OK) {
    fprintf(out, "{\"encrypted\":%s",
        gpdf_doc_is_encrypted(doc) ? "true" : "false");
    pages(out, doc);
    outline(out, doc);
    named(out, doc);
    layers(out, doc);
    fprintf(out, ",\"repaired\":%s}\n",
        gpdf_doc_is_repaired(doc) ? "true" : "false");
  } else if (out) {
    fputs("{\"refused\":true}\n", out);
  }
  gpdf_doc_free(doc);
  gpdf_source_destroy(source);
  free(data);
  if (in) {
    fclose(in);
  }
  if (out) {
    fclose(out);
  }
}

int main(int argc, char ** argv) {
  char path[4096];
  char result[4096];
  FILE * list;
  unsigned number = 0;

  if (argc != 3 || !(list = fopen(argv[2], "r"))) {
    fputs("usage: dump OUTPUT-DIRECTORY LIST\n", stderr);
    return 2;
  }
  while (fgets(path, sizeof path, list)) {
    path[strcspn(path, "\n")] = 0;
    snprintf(result, sizeof result, "%s/%u.ours.json", argv[1], number++);
    one(path, result);
  }
  fclose(list);
  return 0;
}
