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
 * What a document says about itself, one JSON file for each file of a list, for
 * compare.py to hold against another reader; and each file with everything
 * taken out, for that reader to look for what is left.
 *
 * usage: dump OUTPUT-DIRECTORY LIST
 *
 * Each file gives NUMBER.ours.json and, where it could be done, NUMBER.clean.pdf.
 * Strings are hexadecimal.
 */

#include <ghoti.io/pdf/pdf.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ENTRIES 3000

static void hex(FILE * out, const void * data, size_t length) {
  const uint8_t * bytes = data;
  fputc('"', out);
  for (size_t i = 0; i < length; i++) {
    fprintf(out, "%02x", bytes[i]);
  }
  fputc('"', out);
}

static void word(FILE * out, const char * text) {
  if (text) {
    hex(out, text, strlen(text));
  } else {
    fputs("null", out);
  }
}

static void record(FILE * out, const char * name, const GPDF_Metadata * m) {
  fprintf(out, ",\"%s\":[", name);
  for (int f = 0; f < GPDF_INFO_FIELD_COUNT; f++) {
    fputs(f ? "," : "", out);
    word(out, m->values[f]);
  }
  fputc(']', out);
}

static void described(FILE * out, GPDF_Doc * doc) {
  GPDF_Metadata info;
  GPDF_Metadata xmp;
  GPDF_MetadataComparison compared;
  size_t count = 0;
  GPDF_Result result = gpdf_doc_info(doc, &info);

  if (result == GPDF_OK) {
    record(out, "info", &info);
    result = gpdf_doc_xmp(doc, &xmp);
    fprintf(out, ",\"xmp_result\":\"%s\"", gpdf_result_string(result));
  }
  if (result == GPDF_OK) {
    record(out, "xmp", &xmp);
    result = gpdf_doc_metadata_compare(doc, &compared);
    if (result == GPDF_OK) {
      fprintf(out, ",\"differ\":%u,\"info_only\":%u,\"xmp_only\":%u",
          compared.differ, compared.info_only, compared.xmp_only);
    }
  }
  if (gpdf_doc_xmp_property_count(doc, &count) == GPDF_OK) {
    fputs(",\"properties\":[", out);
    for (size_t i = 0; i < count && i < ENTRIES; i++) {
      GPDF_XmpProperty p;
      if (gpdf_doc_xmp_property(doc, i, &p) != GPDF_OK) {
        exit(3);
      }
      fprintf(out, "%s[", i ? "," : "");
      word(out, p.ns);
      fputc(',', out);
      word(out, p.name);
      fprintf(out, ",%d,[", (int)p.form);
      for (size_t k = 0; k < p.item_count; k++) {
        fputs(k ? "," : "", out);
        word(out, p.items[k]);
      }
      fputs("]]", out);
    }
    fputc(']', out);
  }
  result = gpdf_doc_attachment_count(doc, &count);
  if (result == GPDF_OK) {
    fputs(",\"files\":[", out);
    for (size_t i = 0; i < count && i < ENTRIES; i++) {
      GPDF_Attachment file;
      GPDF_Decoded decoded = {0};
      if (gpdf_doc_attachment(doc, i, &file) != GPDF_OK) {
        exit(3);
      }
      fprintf(out, "%s[%d,", i ? "," : "", (int)file.source);
      word(out, file.key);
      fputc(',', out);
      word(out, file.name);
      if (file.stream.number &&
          gpdf_doc_attachment_data(doc, i, &decoded) == GPDF_OK) {
        fprintf(out, ",%zu]", decoded.length);
      } else {
        fputs(",null]", out);
      }
      gpdf_decoded_clear(&decoded, NULL);
    }
    fputc(']', out);
  }
  result = gpdf_doc_action_count(doc, &count);
  if (result == GPDF_OK) {
    fputs(",\"actions\":[", out);
    for (size_t i = 0; i < count && i < ENTRIES; i++) {
      GPDF_Action action;
      if (gpdf_doc_action(doc, i, &action) != GPDF_OK) {
        exit(3);
      }
      fprintf(out, "%s[%d,%d,", i ? "," : "", (int)action.kind,
          (int)action.trigger);
      word(out, action.event);
      fputc(',', out);
      word(out, action.target);
      fputc(']', out);
    }
    fputc(']', out);
  }
}

/* The XMP packet as it is, for another XML parser. */
static void packet(GPDF_Doc * doc, const char * path) {
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * stream = NULL;
  GPDF_Decoded decoded = {0};

  if (gpdf_doc_dictionary_get(
          doc, gpdf_doc_trailer(doc), "Root", &catalog) == GPDF_OK &&
      gpdf_doc_dictionary_get(doc, catalog, "Metadata", &stream) == GPDF_OK &&
      gpdf_doc_stream_decode(doc, stream, &decoded) == GPDF_OK) {
    FILE * file = fopen(path, "wb");
    if (!file ||
        fwrite(decoded.data, 1, decoded.length, file) != decoded.length ||
        fclose(file)) {
      exit(3);
    }
  }
  gpdf_decoded_clear(&decoded, NULL);
}

/* Take everything out, write the file, and say whether it holds. */
static void cleaned(FILE * out, GPDF_Doc * doc, const char * path) {
  GPDF_SaveOptions save = {0};
  GPDF_LoadOptions strict = {0};
  GPDF_Source * source = NULL;
  GPDF_Doc * back = NULL;
  uint8_t * data = NULL;
  size_t length = 0;
  size_t actions = 0;
  size_t files = 0;
  size_t external = 0;
  GPDF_Result result = gpdf_doc_sanitize(doc, GPDF_SANITIZE_ALL);

  save.mode = GPDF_SAVE_REWRITE;
  save.break_signatures = true;
  if (result == GPDF_OK) {
    result = gpdf_doc_save_to_memory(doc, &save, &data, &length);
  }
  fprintf(out, ",\"sanitize\":\"%s\"", gpdf_result_string(result));
  if (result != GPDF_OK) {
    return;
  }
  strict.strict = true;
  if (gpdf_source_create_memory(NULL, data, length, &source) != GPDF_OK) {
    exit(3);
  }
  result = gpdf_doc_load(NULL, source, &strict, &back);
  fprintf(out, ",\"reload\":\"%s\"", gpdf_result_string(result));
  if (result == GPDF_OK) {
    FILE * file = fopen(path, "wb");
    if (!file || fwrite(data, 1, length, file) != length || fclose(file)) {
      exit(3);
    }
    /* Counted with a document that reads past what was broken before. */
    gpdf_doc_free(back);
    back = NULL;
    result = gpdf_doc_load(NULL, source, NULL, &back);
    if (result == GPDF_OK) {
      result = gpdf_doc_action_count(back, &actions);
    }
    for (size_t i = 0; result == GPDF_OK && i < actions; i++) {
      GPDF_Action action;
      result = gpdf_doc_action(back, i, &action);
      external += result == GPDF_OK && action.kind != GPDF_ACTION_INTERNAL;
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_attachment_count(back, &files);
    }
    fprintf(out, ",\"counted\":\"%s\",\"left\":%zu",
        gpdf_result_string(result), external + files);
  }
  gpdf_doc_free(back);
  gpdf_source_destroy(source);
  free(data);
}

/* A whole file, or NULL. */
static uint8_t * bytes_of(const char * path, size_t * length) {
  FILE * in = fopen(path, "rb");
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
  if (in) {
    fclose(in);
  }
  *length = (size_t)size;
  return data;
}

int main(int argc, char ** argv) {
  char path[4096];
  char name[4096];
  FILE * list;

  if (argc != 3 || !(list = fopen(argv[2], "r"))) {
    fprintf(stderr, "usage: dump OUTPUT-DIRECTORY LIST\n");
    return 2;
  }
  for (size_t number = 0; fgets(path, sizeof path, list); number++) {
    GPDF_Source * source = NULL;
    GPDF_Doc * doc = NULL;
    GPDF_Result result = GPDF_ERR_IO;
    FILE * out;
    uint8_t * data;
    size_t length = 0;

    path[strcspn(path, "\n")] = 0;
    snprintf(name, sizeof name, "%s/%zu.ours.json", argv[1], number);
    out = fopen(name, "w");
    if (!out) {
      return 2;
    }
    data = bytes_of(path, &length);
    if (data) {
      result = gpdf_source_create_memory(NULL, data, length, &source);
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_load(NULL, source, NULL, &doc);
    }
    fprintf(out, "{\"result\":\"%s\"", gpdf_result_string(result));
    if (result == GPDF_OK && !gpdf_doc_is_encrypted(doc)) {
      described(out, doc);
      snprintf(name, sizeof name, "%s/%zu.xmp", argv[1], number);
      packet(doc, name);
      snprintf(name, sizeof name, "%s/%zu.clean.pdf", argv[1], number);
      cleaned(out, doc, name);
    }
    fputs("}\n", out);
    fclose(out);
    gpdf_doc_free(doc);
    gpdf_source_destroy(source);
    free(data);
  }
  fclose(list);
  return 0;
}
