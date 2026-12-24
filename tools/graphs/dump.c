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
 * Write every object of each file of a list, as gpdf_doc_load() and
 * gpdf_doc_resolve() give it, for compare.py to hold against another reader.
 *
 * usage: dump OUTPUT-DIRECTORY LIST
 *
 * Each file gives NUMBER.graph: its path, then why it was refused, or whether it
 * is encrypted, one line for each object and one for the trailer.  Values are
 * JSON with strings and names as hexadecimal.
 */

#include <ghoti.io/pdf/pdf.h>
#include <stdio.h>
#include <string.h>

static void hex(FILE * out, const uint8_t * bytes, size_t length) {
  for (size_t i = 0; i < length; i++) {
    fprintf(out, "%02x", bytes[i]);
  }
}

static void value(FILE * out, const GPDF_Object * object) {
  const uint8_t * bytes = NULL;
  size_t length = 0;
  bool boolean = false;
  int64_t integer = 0;
  double real = 0;
  GPDF_Ref ref = {0, 0};

  switch (gpdf_object_type(object)) {
  case GPDF_OBJECT_BOOLEAN:
    (void)gpdf_object_boolean(object, &boolean);
    fputs(boolean ? "true" : "false", out);
    break;
  case GPDF_OBJECT_INTEGER:
    (void)gpdf_object_integer(object, &integer);
    fprintf(out, "%lld", (long long)integer);
    break;
  case GPDF_OBJECT_REAL:
    (void)gpdf_object_number(object, &real);
    fprintf(out, "{\"r\":\"%.17g\"}", real);
    break;
  case GPDF_OBJECT_STRING:
    (void)gpdf_object_string(object, &bytes, &length);
    fputs("{\"s\":\"", out);
    hex(out, bytes, length);
    fputs("\"}", out);
    break;
  case GPDF_OBJECT_NAME:
    (void)gpdf_object_name(object, &bytes, &length);
    fputs("{\"N\":\"", out);
    hex(out, bytes, length);
    fputs("\"}", out);
    break;
  case GPDF_OBJECT_REFERENCE:
    (void)gpdf_object_reference(object, &ref);
    fprintf(out, "{\"R\":\"%u %u\"}", ref.number, ref.generation);
    break;
  case GPDF_OBJECT_ARRAY:
    fputc('[', out);
    for (size_t i = 0; i < gpdf_array_count(object); i++) {
      if (i) {
        fputc(',', out);
      }
      value(out, gpdf_array_get(object, i));
    }
    fputc(']', out);
    break;
  case GPDF_OBJECT_DICTIONARY:
  case GPDF_OBJECT_STREAM: {
    bool stream = gpdf_object_type(object) == GPDF_OBJECT_STREAM;
    const GPDF_Object * dictionary =
        stream ? gpdf_stream_dictionary(object) : object;
    fputs(stream ? "{\"S\":{\"D\":[" : "{\"D\":[", out);
    for (size_t i = 0; i < gpdf_dictionary_count(dictionary); i++) {
      (void)gpdf_object_name(
          gpdf_dictionary_key(dictionary, i), &bytes, &length);
      fputs(i ? ",[\"" : "[\"", out);
      hex(out, bytes, length);
      fputs("\",", out);
      value(out, gpdf_dictionary_value(dictionary, i));
      fputc(']', out);
    }
    fputs("]}", out);
    if (stream) {
      (void)gpdf_stream_data(object, &bytes, &length);
      fputs(",\"data\":\"", out);
      hex(out, bytes, length);
      fputs("\"}", out);
    }
    break;
  }
  default:
    fputs("null", out);
    break;
  }
}

static GPDF_Result read_at(void * context, uint64_t offset, void * buffer,
    size_t size, size_t * got) {
  FILE * file = context;
  if (fseek(file, (long)offset, SEEK_SET)) {
    return GPDF_ERR_IO;
  }
  *got = fread(buffer, 1, size, file);
  return ferror(file) ? GPDF_ERR_IO : GPDF_OK;
}

static void objects(FILE * out, GPDF_Doc * doc) {
  fprintf(out, "E %d\n", gpdf_doc_is_encrypted(doc));
  for (uint32_t n = 1; n < gpdf_doc_object_limit(doc); n++) {
    GPDF_Entry entry;
    GPDF_Ref ref;
    const GPDF_Object * object = NULL;
    GPDF_Result result;

    if (gpdf_doc_entry(doc, n, &entry) != GPDF_OK ||
        entry.kind == GPDF_ENTRY_FREE) {
      continue;
    }
    ref.number = n;
    ref.generation = entry.generation;
    result = gpdf_doc_resolve(doc, ref, &object);
    if (result == GPDF_ERR_LIMIT && gpdf_doc_trim(doc) == GPDF_OK) {
      result = gpdf_doc_resolve(doc, ref, &object);
    }
    if (result != GPDF_OK) {
      const GPDF_Diagnostics * all = gpdf_doc_diagnostics(doc);
      size_t count = gpdf_diagnostics_count(all);
      fprintf(out, "X %u %u %s: %s\n", n, ref.generation,
          gpdf_result_string(result),
          count ? gpdf_diagnostic_string(
                      gpdf_diagnostics_get(all, count - 1)->code)
                : "");
    } else {
      fprintf(out, "O %u %u ", n, ref.generation);
      value(out, object);
      fputc('\n', out);
    }
  }
  fputs("T ", out);
  value(out, gpdf_doc_trailer(doc));
  fprintf(out, "\nP %d\n", gpdf_doc_is_repaired(doc));
}

static int one(const char * path, FILE * out) {
  FILE * file = fopen(path, "rb");
  GPDF_Source * source = NULL;
  GPDF_Doc * doc = NULL;
  GPDF_Diagnostic failure = {GPDF_DIAG_NONE, 0};
  GPDF_LoadOptions options = {0};
  GPDF_Result result;
  long size;

  if (!file) {
    return 1;
  }
  if (fseek(file, 0, SEEK_END) || (size = ftell(file)) < 0) {
    fclose(file);
    return 1;
  }
  fprintf(out, "%s\n", path);
  options.failure = &failure;
  result = gpdf_source_create_callbacks(
      NULL, read_at, file, (uint64_t)size, &source);
  if (result == GPDF_OK) {
    result = gpdf_doc_load(NULL, source, &options, &doc);
  }
  if (result != GPDF_OK) {
    fprintf(out, "L %s: %s @%llu\n", gpdf_result_string(result),
        gpdf_diagnostic_string(failure.code),
        (unsigned long long)failure.offset);
  } else {
    objects(out, doc);
  }
  gpdf_doc_free(doc);
  gpdf_source_destroy(source);
  fclose(file);
  return 0;
}

int main(int argc, char * argv[]) {
  char path[4096];
  char name[4096];
  unsigned count = 0;
  FILE * list;

  if (argc != 3 || !(list = fopen(argv[2], "r"))) {
    fprintf(stderr, "usage: dump OUTPUT-DIRECTORY LIST\n");
    return 2;
  }
  while (fgets(path, sizeof path, list)) {
    FILE * out;
    path[strcspn(path, "\n")] = 0;
    snprintf(name, sizeof name, "%s/%u.graph", argv[1], count++);
    out = fopen(name, "w");
    if (!out || one(path, out) || fclose(out)) {
      fprintf(stderr, "dump: %s failed\n", path);
      fclose(list);
      return 2;
    }
  }
  fclose(list);
  return count ? 0 : 2;
}
