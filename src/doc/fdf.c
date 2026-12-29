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
 * The values of a form's fields as FDF (12.7.7) and XFDF (ISO 19444-1).
 *
 * Both name fields as a tree of partial names, so what is written is nested and
 * what is read is joined again with `.`.
 */

#include "../filter/filters.h"
#include "../object/internal.h"
#include "doc.h"
#include "fdf.h"
#include "shared.h"

#include <ghoti.io/markup/tree/tree_document.h>
#include <ghoti.io/markup/xml/xml_parse.h>
#include <ghoti.io/pdf/form.h>
#include <ghoti.io/pdf/object.h>
#include <ghoti.io/pdf/text.h>

#include <string.h>

#define TYPE(o) gpdf_object_type(o)

/* The most parts a name has, and objects an FDF holds. */
#define MOST_PARTS 64

/* ---- Writing ----------------------------------------------------------- */

typedef struct Writer {
  GPDF_Doc * doc;
  const GPDF_Allocator * allocator;
  GPDF_FormFormat format;
  gpdf_Buffer out;
  GPDF_Arena * arena;
  const char * open[MOST_PARTS]; /* The names written and not yet closed. */
  size_t open_length[MOST_PARTS];
  size_t depth;
  GPDF_Result result; /* The first failure. */
} Writer;

static void bytes(Writer * w, const void * data, size_t length) {
  if (w->result == GPDF_OK) {
    w->result = gpdf_buffer_append(&w->out, data, length);
  }
}

static void text(Writer * w, const char * s) {
  bytes(w, s, strlen(s));
}

/* Text as XML character data or an attribute's value. */
GPDF_Result gpdf_xml_escape(
    gpdf_Buffer * out, const char * s, size_t length) {
  GPDF_Result result = GPDF_OK;
  for (size_t i = 0; result == GPDF_OK && i < length; i++) {
    unsigned char c = (unsigned char)s[i];
    switch (c) {
    case '&':
      result = gpdf_buffer_append(out, "&amp;", 5);
      break;
    case '<':
      result = gpdf_buffer_append(out, "&lt;", 4);
      break;
    case '>':
      result = gpdf_buffer_append(out, "&gt;", 4);
      break;
    case '"':
      result = gpdf_buffer_append(out, "&quot;", 6);
      break;
    case '\t':
      result = gpdf_buffer_append(out, "&#9;", 4);
      break;
    case '\n':
      result = gpdf_buffer_append(out, "&#10;", 5);
      break;
    case '\r':
      result = gpdf_buffer_append(out, "&#13;", 5);
      break;
    default:
      /* What XML 1.0 cannot carry at all. */
      if (c < 0x20 ||
          (c == 0xEF && i + 2 < length && (unsigned char)s[i + 1] == 0xBF &&
              ((unsigned char)s[i + 2] & 0xFE) == 0xBE)) {
        return GPDF_ERR_UNSUPPORTED;
      }
      result = gpdf_buffer_append(out, &s[i], 1);
    }
  }
  return result;
}

static void escaped(Writer * w, const char * s, size_t length) {
  if (w->result == GPDF_OK) {
    w->result = gpdf_xml_escape(&w->out, s, length);
  }
}

/* A string or name object in PDF syntax. */
static void syntax(Writer * w, const char * s, size_t length, bool name) {
  const GPDF_Object * object = NULL;
  char * dumped = NULL;
  size_t size = 0;

  if (w->result != GPDF_OK) {
    return;
  }
  w->result = name
      ? gpdf_object_new_name(w->arena, s, length, &object)
      : gpdf_text_object(w->doc, w->arena, s, length, &object);
  if (w->result == GPDF_OK) {
    w->result = gpdf_object_dump(w->allocator, object, &dumped, &size);
  }
  if (w->result == GPDF_OK) {
    bytes(w, dumped, size);
    w->allocator->free_fn(w->allocator->ctx, dumped);
  }
}

static void close_to(Writer * w, size_t depth) {
  while (w->depth > depth) {
    w->depth--;
    text(w, w->format == GPDF_FORM_FDF ? "]>>\n" : "</field>\n");
  }
}

/* Open the nodes above a name and the node of it, sharing those open. */
static void open_name(Writer * w, const char * name) {
  size_t level = 0;
  const char * at = name;

  for (;;) {
    const char * dot = strchr(at, '.');
    size_t length = dot ? (size_t)(dot - at) : strlen(at);
    /* The last part is a field's own node, never shared. */
    if (!dot || level >= w->depth || w->open_length[level] != length ||
        memcmp(w->open[level], at, length)) {
      break;
    }
    level++;
    at = dot + 1;
  }
  close_to(w, level);
  for (;;) {
    const char * dot = strchr(at, '.');
    size_t length = dot ? (size_t)(dot - at) : strlen(at);
    if (w->depth >= MOST_PARTS) {
      w->result = w->result == GPDF_OK ? GPDF_ERR_LIMIT : w->result;
      return;
    }
    if (w->format == GPDF_FORM_FDF) {
      text(w, "<</T");
      syntax(w, at, length, false);
      text(w, dot ? "/Kids[\n" : "");
    } else {
      text(w, "<field name=\"");
      escaped(w, at, length);
      text(w, "\">\n");
    }
    if (!dot) {
      return;
    }
    w->open[w->depth] = at;
    w->open_length[w->depth] = length;
    w->depth++;
    at = dot + 1;
  }
}

static void write_field(Writer * w, const GPDF_Field * field) {
  bool button = field->type == GPDF_FIELD_CHECK_BOX ||
      field->type == GPDF_FIELD_RADIO;

  open_name(w, field->name);
  if (w->format == GPDF_FORM_FDF) {
    if (field->value_count) {
      text(w, field->value_count > 1 ? "/V[" : "/V");
      for (size_t i = 0; i < field->value_count; i++) {
        syntax(w, field->values[i], strlen(field->values[i]), button);
      }
      text(w, field->value_count > 1 ? "]" : "");
    }
    text(w, ">>\n");
  } else {
    for (size_t i = 0; i < field->value_count; i++) {
      text(w, "<value>");
      escaped(w, field->values[i], strlen(field->values[i]));
      text(w, "</value>\n");
    }
    text(w, "</field>\n");
  }
}

GPDF_Result gpdf_doc_form_export(GPDF_Doc * doc, GPDF_FormFormat format,
    const GPDF_Allocator * allocator, GPDF_Decoded * out) {
  Writer w = {0};
  size_t count = 0;
  GPDF_Result result;

  if (!doc || !out ||
      (format != GPDF_FORM_FDF && format != GPDF_FORM_XFDF)) {
    return GPDF_ERR_INVALID;
  }
  memset(out, 0, sizeof *out);
  if (!allocator) {
    allocator = gpdf_allocator_default();
  }
  result = gpdf_doc_field_count(doc, &count);
  if (result != GPDF_OK) {
    return result;
  }
  w.doc = doc;
  w.allocator = allocator;
  w.format = format;
  w.out.allocator = allocator;
  w.out.cap = doc->limits.max_decoded_bytes > SIZE_MAX
      ? SIZE_MAX
      : (size_t)doc->limits.max_decoded_bytes;
  w.result = gpdf_arena_create(allocator, &w.arena);
  text(&w,
      format == GPDF_FORM_FDF
          ? "%FDF-1.2\n%\xE2\xE3\xCF\xD3\n1 0 obj\n<</FDF<</Fields[\n"
          : "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<xfdf xmlns=\"" GPDF_XFDF_NAMESPACE "\" xml:space=\"preserve\">\n"
            "<fields>\n");
  for (size_t i = 0; w.result == GPDF_OK && i < count; i++) {
    GPDF_Field field;
    w.result = gpdf_doc_field(doc, i, &field);
    if (w.result == GPDF_OK && !(field.flags & GPDF_FIELD_NO_EXPORT) &&
        field.type != GPDF_FIELD_SIGNATURE &&
        field.type != GPDF_FIELD_PUSH_BUTTON) {
      write_field(&w, &field);
    }
  }
  close_to(&w, 0);
  text(&w,
      format == GPDF_FORM_FDF
          ? "]>>>>\nendobj\ntrailer\n<</Root 1 0 R>>\n%%EOF\n"
          : "</fields>\n</xfdf>\n");
  gpdf_arena_destroy(w.arena);
  if (w.result == GPDF_OK) {
    out->data = w.out.data;
    out->length = w.out.length;
  } else {
    allocator->free_fn(allocator->ctx, w.out.data);
  }
  return w.result;
}

/* ---- Reading ----------------------------------------------------------- */

typedef struct Reader {
  GPDF_Doc * doc;
  GPDF_Arena * arena;
  GPDF_FormImport * report;
  char name[1024];
  size_t length;
  size_t seen; /* Nodes, to bound a tree that returns to itself. */
  gpdf_Fdf fdf;
} Reader;

/* Give one field what the data says. */
static GPDF_Result apply(
    Reader * r, const char * const * values, size_t count) {
  size_t index = SIZE_MAX;
  GPDF_Result result = gpdf_doc_field_find(r->doc, r->name, &index);

  if (result != GPDF_OK) {
    return result;
  }
  if (index == SIZE_MAX) {
    r->report->unknown++;
    return GPDF_OK;
  }
  result = gpdf_doc_field_set(r->doc, index, values, count);
  if (result == GPDF_ERR_INVALID || result == GPDF_ERR_UNSUPPORTED) {
    r->report->refused++;
    return GPDF_OK;
  }
  if (result == GPDF_OK) {
    r->report->set++;
  }
  return result;
}

/* Add a part to the name; false when it does not fit. */
static bool deeper(Reader * r, const char * part, size_t length) {
  size_t dot = r->length ? 1 : 0;
  if (length >= sizeof r->name - r->length - dot - 1) {
    return false;
  }
  if (dot) {
    r->name[r->length] = '.';
  }
  memcpy(r->name + r->length + dot, part, length);
  r->length += dot + length;
  r->name[r->length] = '\0';
  return true;
}

const GPDF_Object * gpdf_fdf_follow(
    const gpdf_Fdf * fdf, const GPDF_Object * value) {
  GPDF_Ref ref = {0, 0};
  if (gpdf_object_reference(value, &ref) != GPDF_OK) {
    return value;
  }
  /* The last of a number is the one that counts. */
  for (size_t i = fdf->count; i > 0; i--) {
    if (fdf->objects[i - 1].ref.number == ref.number) {
      return fdf->objects[i - 1].object;
    }
  }
  return NULL;
}

static const GPDF_Object * followed(
    const Reader * r, const GPDF_Object * value) {
  return gpdf_fdf_follow(&r->fdf, value);
}

/* A string or name of FDF as UTF-8 in the reader's arena. */
static GPDF_Result fdf_text(
    Reader * r, const GPDF_Object * value, const char ** out) {
  const uint8_t * data = NULL;
  size_t length = 0;
  char * decoded = NULL;
  size_t size = 0;
  char * kept;
  GPDF_Result result = GPDF_OK;

  *out = NULL;
  if (gpdf_object_string(value, &data, &length) == GPDF_OK) {
    result = gpdf_text_decode(
        r->doc->allocator, data, length, &decoded, &size);
    if (result != GPDF_OK) {
      return result;
    }
    data = (const uint8_t *)decoded;
    length = size;
  } else if (gpdf_object_name(value, &data, &length) != GPDF_OK) {
    return GPDF_OK;
  }
  kept = gpdf_arena_alloc(r->arena, length + 1);
  if (kept) {
    memcpy(kept, data, length);
    kept[length] = '\0';
    *out = kept;
  } else {
    result = GPDF_ERR_OOM;
  }
  r->doc->allocator->free_fn(r->doc->allocator->ctx, decoded);
  return result;
}

static GPDF_Result fdf_node(
    Reader * r, const GPDF_Object * node, size_t depth) {
  const GPDF_Object * partial;
  const GPDF_Object * kids;
  const GPDF_Object * value;
  const char * part = NULL;
  size_t length = r->length;
  GPDF_Result result = GPDF_OK;

  node = followed(r, node);
  if (depth >= MOST_PARTS || ++r->seen > GPDF_FDF_MOST_OBJECTS) {
    return GPDF_ERR_LIMIT;
  }
  partial = followed(r, gpdf_dictionary_find(node, "T"));
  if (partial) {
    result = fdf_text(r, partial, &part);
  }
  if (result != GPDF_OK || !part) {
    return result;
  }
  if (!deeper(r, part, strlen(part))) {
    return GPDF_ERR_LIMIT;
  }
  kids = followed(r, gpdf_dictionary_find(node, "Kids"));
  value = followed(r, gpdf_dictionary_find(node, "V"));
  if (TYPE(kids) == GPDF_OBJECT_ARRAY) {
    for (size_t i = 0; result == GPDF_OK && i < gpdf_array_count(kids); i++) {
      result = fdf_node(r, gpdf_array_get(kids, i), depth + 1);
    }
  } else if (value) {
    size_t n =
        TYPE(value) == GPDF_OBJECT_ARRAY ? gpdf_array_count(value) : 1;
    const char ** values =
        gpdf_arena_alloc(r->arena, (n + 1) * sizeof *values);
    size_t at = 0;
    result = values ? GPDF_OK : GPDF_ERR_OOM;
    for (size_t i = 0; result == GPDF_OK && i < n; i++) {
      result = fdf_text(r,
          TYPE(value) == GPDF_OBJECT_ARRAY
              ? followed(r, gpdf_array_get(value, i))
              : value,
          &values[at]);
      if (result == GPDF_OK && values[at]) {
        at++;
      }
    }
    if (result == GPDF_OK) {
      result = apply(r, values, at);
    }
  }
  r->length = length;
  r->name[length] = '\0';
  return result;
}

static bool blank(uint8_t c) {
  return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || !c;
}

GPDF_Result gpdf_fdf_read(GPDF_Doc * doc, GPDF_Arena * arena,
    const uint8_t * data, size_t length, gpdf_Fdf * out) {
  GPDF_ParseOptions options = {0};
  const GPDF_Object * fdf = NULL;
  size_t capacity = 0;
  GPDF_Result result = GPDF_OK;

  memset(out, 0, sizeof *out);
  options.limits = &doc->limits;
  for (size_t i = 1; result == GPDF_OK && i < length; i++) {
    GPDF_Parsed parsed;
    if (data[i] < '0' || data[i] > '9' || !blank(data[i - 1])) {
      continue;
    }
    result = gpdf_indirect_object_parse(
        arena, data + i, length - i, &options, &parsed);
    if (result == GPDF_ERR_CORRUPT || result == GPDF_ERR_UNSUPPORTED) {
      result = GPDF_OK;
      continue;
    }
    if (result == GPDF_OK) {
      if (out->count >= GPDF_FDF_MOST_OBJECTS) {
        result = GPDF_ERR_LIMIT;
      } else {
        result = gpdf_grow(
            doc, &out->objects, &capacity, out->count, sizeof *out->objects);
      }
    }
    if (result == GPDF_OK) {
      out->objects[out->count].ref = parsed.ref;
      out->objects[out->count].object = parsed.object;
      out->count++;
      i += parsed.consumed ? parsed.consumed - 1 : 0;
    }
  }
  for (size_t i = 0; result == GPDF_OK && i < out->count; i++) {
    const GPDF_Object * value =
        gpdf_dictionary_find(out->objects[i].object, "FDF");
    fdf = value ? gpdf_fdf_follow(out, value) : fdf;
  }
  if (result == GPDF_OK && !fdf) {
    result = GPDF_ERR_CORRUPT;
  }
  out->fdf = fdf;
  return result;
}

static GPDF_Result import_fdf(Reader * r, const uint8_t * data,
    size_t length) {
  const GPDF_Object * fields;
  GPDF_Result result =
      gpdf_fdf_read(r->doc, r->arena, data, length, &r->fdf);

  fields = result == GPDF_OK
      ? followed(r, gpdf_dictionary_find(r->fdf.fdf, "Fields"))
      : NULL;
  for (size_t i = 0; result == GPDF_OK && TYPE(fields) == GPDF_OBJECT_ARRAY &&
      i < gpdf_array_count(fields);
      i++) {
    result = fdf_node(r, gpdf_array_get(fields, i), 0);
  }
  return result;
}

static bool named(const GMARK_Tree_Node * node, const char * name) {
  const char * local = gmark_tree_element_local_name(node);
  return local && !strcmp(local, name);
}

static GPDF_Result xfdf_field(
    Reader * r, const GMARK_Tree_Node * node, size_t depth) {
  GMARK_Tree_Attribute name;
  size_t length = r->length;
  const char * values[MOST_PARTS * 4];
  char * texts[MOST_PARTS * 4];
  size_t count = 0;
  bool parent = false;
  GPDF_Result result = GPDF_OK;

  if (depth >= MOST_PARTS || ++r->seen > GPDF_FDF_MOST_OBJECTS) {
    return GPDF_ERR_LIMIT;
  }
  if (!gmark_tree_element_get_attribute(node, NULL, "name", &name)) {
    return GPDF_OK;
  }
  if (!deeper(r, name.value, name.value_length)) {
    return GPDF_ERR_LIMIT;
  }
  for (const GMARK_Tree_Node * at = gmark_tree_node_first_child(node);
      result == GPDF_OK && at; at = gmark_tree_node_next_sibling(at)) {
    if (named(at, "field")) {
      parent = true;
      result = xfdf_field(r, at, depth + 1);
    } else if (named(at, "value")) {
      size_t size = 0;
      if (count >= sizeof values / sizeof values[0]) {
        result = GPDF_ERR_LIMIT;
      } else if (gmark_tree_node_text_content(at, r->doc->allocator,
                     &texts[count], &size) != GMARK_TREE_OK) {
        result = GPDF_ERR_OOM;
      } else {
        values[count] = texts[count];
        count++;
      }
    }
  }
  if (result == GPDF_OK && !parent && count) {
    result = apply(r, values, count);
  }
  for (size_t i = 0; i < count; i++) {
    gmark_tree_string_free(r->doc->allocator, texts[i]);
  }
  r->length = length;
  r->name[length] = '\0';
  return result;
}

static GPDF_Result import_xfdf(Reader * r, const void * data, size_t length) {
  GMARK_XML_Parse_Options options = {0};
  GMARK_Tree_Document * xml = NULL;
  const GMARK_Tree_Node * root;
  GMARK_XML_Status status;
  GPDF_Result result = GPDF_OK;

  /* All zero is no document type definition and nothing external. */
  options.allocator = r->doc->allocator;
  status = gmark_xml_parse(data, length, &options, &xml, NULL);
  if (status != GMARK_XML_OK) {
    return status == GMARK_XML_E_OOM ? GPDF_ERR_OOM : GPDF_ERR_CORRUPT;
  }
  root = gmark_tree_document_element(xml);
  if (!root || !named(root, "xfdf")) {
    result = GPDF_ERR_FORMAT;
  }
  for (const GMARK_Tree_Node * at =
           result == GPDF_OK ? gmark_tree_node_first_child(root) : NULL;
      result == GPDF_OK && at; at = gmark_tree_node_next_sibling(at)) {
    if (!named(at, "fields")) {
      continue;
    }
    for (const GMARK_Tree_Node * field = gmark_tree_node_first_child(at);
        result == GPDF_OK && field;
        field = gmark_tree_node_next_sibling(field)) {
      if (named(field, "field")) {
        result = xfdf_field(r, field, 0);
      }
    }
  }
  gmark_tree_document_free(xml);
  return result;
}

size_t gpdf_fdf_start(const uint8_t * data, size_t length) {
  size_t at = 0;
  /* A byte order mark and space may come first. */
  if (length >= 3 && !memcmp(data, "\xEF\xBB\xBF", 3)) {
    at = 3;
  }
  while (at < length && blank(data[at])) {
    at++;
  }
  return at;
}

GPDF_Result gpdf_doc_form_import(GPDF_Doc * doc, const void * data,
    size_t length, GPDF_FormImport * report) {
  const uint8_t * in = data;
  Reader r = {0};
  size_t at;
  GPDF_Result result;

  if (!doc || !report || (!data && length)) {
    return GPDF_ERR_INVALID;
  }
  memset(report, 0, sizeof *report);
  result = gpdf_doc_check_open(doc);
  if (result != GPDF_OK) {
    return result;
  }
  if (length > doc->limits.max_decoded_bytes) {
    return GPDF_ERR_LIMIT;
  }
  r.doc = doc;
  r.report = report;
  result = gpdf_arena_create(doc->allocator, &r.arena);
  if (result != GPDF_OK) {
    return result;
  }
  at = gpdf_fdf_start(in, length);
  if (length - at >= 5 && !memcmp(in + at, "%FDF-", 5)) {
    result = import_fdf(&r, in, length);
  } else if (at < length && in[at] == '<') {
    result = import_xfdf(&r, data, length);
  } else {
    result = GPDF_ERR_FORMAT;
  }
  doc->allocator->free_fn(doc->allocator->ctx, r.fdf.objects);
  gpdf_arena_destroy(r.arena);
  return result;
}
