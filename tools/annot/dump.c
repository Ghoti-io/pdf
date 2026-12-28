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
 * The annotations of each file of a list, one JSON file each, for compare.py to
 * hold against other readers; and each file with one annotation of every type
 * the library makes added to its first page, for them to read.
 *
 * usage: dump OUTPUT-DIRECTORY LIST
 *
 * Each file gives NUMBER.ours.json and, where it could be done, NUMBER.made.pdf.
 * Strings are hexadecimal.
 */

#include <ghoti.io/pdf/pdf.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PAGES 200
#define ENTRIES 1000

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

static void numbers(FILE * out, const double * values, size_t count) {
  fputc('[', out);
  for (size_t i = 0; i < count && i < ENTRIES; i++) {
    fprintf(out, "%s%.9g", i ? "," : "", values[i]);
  }
  fputc(']', out);
}

static void annotation(FILE * out, const GPDF_Annotation * a) {
  const double rect[4] = {
      a->rect.left, a->rect.bottom, a->rect.right, a->rect.top};
  fprintf(out, "{\"ref\":%u,\"subtype\":", a->ref.number);
  word(out, a->subtype);
  fputs(",\"rect\":", out);
  numbers(out, rect, 4);
  fprintf(out, ",\"flags\":%u,\"contents\":", (unsigned)a->flags);
  word(out, a->contents);
  fputs(",\"title\":", out);
  word(out, a->title);
  fputs(",\"color\":", out);
  numbers(out, a->color.value, a->color.count);
  fputs(",\"quads\":", out);
  numbers(out, a->quads, a->quad_count);
  fputs(",\"vertices\":", out);
  numbers(out, a->vertices, a->vertex_count);
  fputs(",\"line\":", out);
  numbers(out, a->line, a->has_line ? 4 : 0);
  fputs(",\"ink\":[", out);
  for (size_t i = 0; i < a->ink_count && i < ENTRIES; i++) {
    fputs(i ? "," : "", out);
    numbers(out, a->ink[i].points, a->ink[i].count);
  }
  fputs("],\"uri\":", out);
  if (a->uri) {
    hex(out, a->uri, a->uri_length);
  } else {
    fputs("null", out);
  }
  fprintf(out, ",\"reply\":%u,\"file\":", a->in_reply_to.number);
  word(out, a->file_name);
  fputc('}', out);
}

static void listed(
    FILE * out, GPDF_Doc * doc, const char * key, size_t most) {
  size_t pages = 0;
  if (gpdf_doc_page_count(doc, &pages) != GPDF_OK) {
    return;
  }
  fprintf(out, ",\"%s\":[", key);
  for (size_t p = 0; p < pages && p < PAGES; p++) {
    size_t count = 0;
    fputs(p ? "," : "", out);
    if (gpdf_doc_annotation_count(doc, p, &count) != GPDF_OK) {
      fputs("null", out);
      continue;
    }
    fputc('[', out);
    for (size_t i = 0; i < count && i < most; i++) {
      GPDF_Annotation a;
      fputs(i ? "," : "", out);
      if (gpdf_doc_annotation(doc, p, i, &a) == GPDF_OK) {
        annotation(out, &a);
      } else {
        fputs("null", out);
      }
    }
    fputc(']', out);
  }
  fputc(']', out);
}

/* Add one of each to the first page.  A widget and the types that are not made
 * are left out. */
static GPDF_Result add_each(GPDF_Doc * doc) {
  static const double POINTS[] = {20, 30, 60, 30, 20, 20, 60, 20};
  static const GPDF_AnnotationStroke STROKES[] = {
      {POINTS, 4}, {POINTS + 4, 4}};
  static const uint8_t URI[] = "http://example.invalid/";
  static const GPDF_AttachmentFile FILE_ = {
      "note.txt", "data", 4, NULL, NULL, NULL, NULL, NULL};
  GPDF_Ref note = {0, 0};

  for (int t = GPDF_ANNOT_TEXT; t <= GPDF_ANNOT_FILE_ATTACHMENT; t++) {
    GPDF_Annotation a = {0};
    uint32_t fields = GPDF_ANNOT_SET_RECT | GPDF_ANNOT_SET_CONTENTS |
        GPDF_ANNOT_SET_TITLE;
    size_t index = 0;
    GPDF_Result result;

    a.type = (GPDF_AnnotationType)t;
    a.rect.left = 15;
    a.rect.bottom = 10;
    a.rect.right = 75;
    a.rect.top = 40;
    a.contents = "made \xC3\xA9";
    a.title = "dump";
    a.color.count = 3;
    a.color.value[0] = 1;
    if (t != GPDF_ANNOT_POPUP) {
      fields |= GPDF_ANNOT_SET_COLOR;
    }
    switch (t) {
    case GPDF_ANNOT_LINK:
      a.uri = URI;
      a.uri_length = sizeof URI - 1;
      fields |= GPDF_ANNOT_SET_URI;
      break;
    case GPDF_ANNOT_FREE_TEXT:
      a.default_appearance = "/Helv 9 Tf 0 g";
      fields |= GPDF_ANNOT_SET_DEFAULT_APPEARANCE;
      break;
    case GPDF_ANNOT_LINE:
      memcpy(a.line, POINTS, sizeof a.line);
      fields |= GPDF_ANNOT_SET_LINE;
      break;
    case GPDF_ANNOT_POLYGON:
    case GPDF_ANNOT_POLYLINE:
      a.vertices = POINTS;
      a.vertex_count = 6;
      fields |= GPDF_ANNOT_SET_VERTICES;
      break;
    case GPDF_ANNOT_HIGHLIGHT:
    case GPDF_ANNOT_UNDERLINE:
    case GPDF_ANNOT_SQUIGGLY:
    case GPDF_ANNOT_STRIKE_OUT:
      a.quads = POINTS;
      a.quad_count = 8;
      fields |= GPDF_ANNOT_SET_QUADS;
      break;
    case GPDF_ANNOT_INK:
      a.ink = STROKES;
      a.ink_count = 2;
      fields |= GPDF_ANNOT_SET_INK;
      break;
    case GPDF_ANNOT_POPUP:
      a.parent = note;
      fields |= GPDF_ANNOT_SET_PARENT;
      break;
    case GPDF_ANNOT_FILE_ATTACHMENT:
      a.file = &FILE_;
      fields |= GPDF_ANNOT_SET_FILE;
      break;
    default:
      break;
    }
    result = gpdf_doc_annotation_add(doc, 0, &a, fields, &index);
    if (result == GPDF_OK && t == GPDF_ANNOT_TEXT) {
      GPDF_Annotation read;
      result = gpdf_doc_annotation(doc, 0, index, &read);
      note = read.ref;
    }
    if (result != GPDF_OK) {
      return result;
    }
  }
  return GPDF_OK;
}

static void made(FILE * out, GPDF_Doc * doc, const char * path) {
  GPDF_SaveOptions save = {0};
  GPDF_Source * source = NULL;
  GPDF_Doc * back = NULL;
  uint8_t * data = NULL;
  size_t length = 0;
  GPDF_Result result = add_each(doc);

  save.mode = GPDF_SAVE_AUTO;
  if (result == GPDF_OK) {
    result = gpdf_doc_save_to_memory(doc, &save, &data, &length);
  }
  fprintf(out, ",\"add\":\"%s\"", gpdf_result_string(result));
  if (result != GPDF_OK) {
    return;
  }
  if (gpdf_source_create_memory(NULL, data, length, &source) != GPDF_OK) {
    exit(3);
  }
  if (gpdf_doc_load(NULL, source, NULL, &back) == GPDF_OK) {
    FILE * file = fopen(path, "wb");
    if (!file || fwrite(data, 1, length, file) != length || fclose(file)) {
      exit(3);
    }
    /* The added ones are the last, so all of them. */
    listed(out, back, "made", SIZE_MAX);
  }
  gpdf_doc_free(back);
  gpdf_source_destroy(source);
  free(data);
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
      size_t count = 0;
      listed(out, doc, "pages", ENTRIES);
      snprintf(name, sizeof name, "%s/%zu.made.pdf", argv[1], number);
      if (gpdf_doc_page_count(doc, &count) == GPDF_OK && count) {
        made(out, doc, name);
      }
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
