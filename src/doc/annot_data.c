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
 * Annotations as FDF (12.7.7.3.4) and XFDF (Adobe's XFDF 3.0).
 *
 * An FDF annotation is the PDF dictionary itself, so it is copied with what it
 * refers to.  An XFDF one is XML, mapped to the dictionary by the tables below.
 * Both imports end in a list of dictionaries that place() puts on the pages.
 */

#include "../object/internal.h"
#include "assemble.h"
#include "doc.h"
#include "fdf.h"
#include "shared.h"

#include <ghoti.io/markup/tree/tree_document.h>
#include <ghoti.io/markup/xml/xml_parse.h>
#include <ghoti.io/markup/xml/xml_writer.h>
#include <ghoti.io/pdf/annotation.h>
#include <ghoti.io/pdf/edit.h>
#include <ghoti.io/pdf/form.h>
#include <ghoti.io/pdf/object.h>
#include <ghoti.io/pdf/text.h>

#include <string.h>

#define TYPE(o) gpdf_object_type(o)
#define RICH_HEAD "<?xml version=\"1.0\"?>"

/* The most numbers, or bytes of one token, an attribute is read as. */
#define TOKEN 64

/* ---- The mapping ------------------------------------------------------- */

typedef enum {
  AS_TEXT,
  AS_NAME,
  AS_NUMBER,
  AS_INTEGER,
  AS_NUMBERS, /* `count` of them, or with `count` 8 a multiple. */
  AS_COLOR,
  AS_YESNO,
  AS_FLAGS
} As;

static const struct Attribute {
  const char * xml;
  const char * key;
  As as;
  unsigned count;
} ATTRIBUTES[] = {{"rect", "Rect", AS_NUMBERS, 4},
    {"name", "NM", AS_TEXT, 0},
    {"title", "T", AS_TEXT, 0},
    {"date", "M", AS_TEXT, 0},
    {"flags", "F", AS_FLAGS, 0},
    {"color", "C", AS_COLOR, 0},
    {"creationdate", "CreationDate", AS_TEXT, 0},
    {"opacity", "CA", AS_NUMBER, 0},
    {"subject", "Subj", AS_TEXT, 0},
    {"icon", "Name", AS_NAME, 0},
    {"state", "State", AS_TEXT, 0},
    {"statemodel", "StateModel", AS_TEXT, 0},
    {"coords", "QuadPoints", AS_NUMBERS, 8},
    {"interior-color", "IC", AS_COLOR, 0},
    {"leaderLength", "LL", AS_NUMBER, 0},
    {"leaderExtend", "LLE", AS_NUMBER, 0},
    {"leader-offset", "LLO", AS_NUMBER, 0},
    {"caption", "Cap", AS_YESNO, 0},
    {"caption-style", "CP", AS_NAME, 0},
    {"fringe", "RD", AS_NUMBERS, 4},
    {"rotation", "Rotate", AS_INTEGER, 0},
    {"overlay-text", "OverlayText", AS_TEXT, 0},
    {"overlay-text-repeat", "Repeat", AS_YESNO, 0},
    {"open", "Open", AS_YESNO, 0}};

/* Child elements that are a text string. */
static const struct {
  const char * xml;
  const char * key;
} CHILDREN[] = {{"contents", "Contents"},
    {"defaultappearance", "DA"},
    {"defaultstyle", "DS"}};

/* Elements, their subtypes, and the key without which one is not made. */
static const struct {
  const char * xml;
  const char * subtype;
  const char * required;
} ELEMENTS[] = {{"text", "Text", NULL},
    {"highlight", "Highlight", "QuadPoints"},
    {"underline", "Underline", "QuadPoints"},
    {"strikeout", "StrikeOut", "QuadPoints"},
    {"squiggly", "Squiggly", "QuadPoints"},
    {"line", "Line", "L"},
    {"circle", "Circle", NULL},
    {"square", "Square", NULL},
    {"caret", "Caret", NULL},
    {"polygon", "Polygon", "Vertices"},
    {"polyline", "PolyLine", "Vertices"},
    {"stamp", "Stamp", NULL},
    {"ink", "Ink", "InkList"},
    {"freetext", "FreeText", NULL},
    {"fileattachment", "FileAttachment", "FS"},
    {"sound", "Sound", "Sound"},
    {"redact", "Redact", NULL},
    {"projection", "Projection", NULL}};

#define COUNT_OF(a) (sizeof(a) / sizeof(a)[0])

/* XFDF's name of each bit of `/F`, the lowest first. */
static const char * const FLAGS[] = {"invisible", "hidden", "print", "nozoom",
    "norotate", "noview", "readonly", "locked", "togglenoview"};

/* Intents whose name in XFDF is not the one in PDF. */
static const struct {
  const char * xml;
  const char * pdf;
} INTENTS[] = {{"polygon-dimension", "PolygonDimension"},
    {"polyline-dimension", "PolyLineDimension"}};

static const char * const QUADDING[] = {"left", "centered", "right"};

/* ---- Copying objects between FDF and the document ---------------------- */

typedef struct Copy {
  GPDF_Doc * doc;
  GPDF_Arena * arena;
  const gpdf_Fdf * fdf; /* The source of an import; NULL for an export. */
  uint32_t next;        /* The next number of an export. */
  struct Mapped {
    uint32_t from;
    GPDF_Ref to; /* Number 0 for what is not taken. */
  } * map;       /* Open addressing on `from`; 0 is a free slot. */
  size_t slots;
  size_t used;
  struct Queued {
    const GPDF_Object * object;
    GPDF_Ref to;
  } * queue;
  size_t queued;
  size_t capacity;
} Copy;

static struct Mapped * slot_of(struct Mapped * map, size_t slots,
    uint32_t from) {
  size_t at = (from * 2654435761u) & (slots - 1);
  while (map[at].from && map[at].from != from) {
    at = (at + 1) & (slots - 1);
  }
  return &map[at];
}

static GPDF_Result map_put(Copy * c, uint32_t from, GPDF_Ref to) {
  const GPDF_Allocator * a = c->doc->allocator;
  struct Mapped * slot;

  if (c->used * 2 >= c->slots) {
    size_t slots = c->slots ? c->slots * 2 : 64;
    struct Mapped * made;
    if (c->used >= GPDF_FDF_MOST_OBJECTS) {
      return GPDF_ERR_LIMIT;
    }
    made = a->malloc_fn(a->ctx, slots * sizeof *made);
    if (!made) {
      return GPDF_ERR_OOM;
    }
    memset(made, 0, slots * sizeof *made);
    for (size_t i = 0; i < c->slots; i++) {
      if (c->map[i].from) {
        *slot_of(made, slots, c->map[i].from) = c->map[i];
      }
    }
    a->free_fn(a->ctx, c->map);
    c->map = made;
    c->slots = slots;
  }
  slot = slot_of(c->map, c->slots, from);
  c->used += !slot->from;
  slot->from = from;
  slot->to = to;
  return GPDF_OK;
}

/* A number for a new object: the FDF's next, or one added to the document. */
static GPDF_Result reserve(Copy * c, GPDF_Ref * out) {
  const GPDF_Object * null = NULL;
  GPDF_Result result;

  if (!c->fdf) {
    out->number = c->next++;
    out->generation = 0;
    return GPDF_OK;
  }
  result = gpdf_object_new_null(c->arena, &null);
  return result == GPDF_OK ? gpdf_doc_add(c->doc, null, out) : result;
}

/* A page, or the tree of them, which an annotation must not bring along. */
static bool of_the_document(const GPDF_Object * object) {
  const uint8_t * name = NULL;
  size_t length = 0;
  if (gpdf_object_name(gpdf_dictionary_find(object, "Type"), &name, &length) !=
      GPDF_OK) {
    return false;
  }
  return !strcmp((const char *)name, "Page") ||
      !strcmp((const char *)name, "Pages") ||
      !strcmp((const char *)name, "Catalog");
}

/* What a reference of the source is in the destination; number 0 for null. */
static GPDF_Result carried(Copy * c, GPDF_Ref from, GPDF_Ref * to) {
  const GPDF_Object * object = NULL;
  GPDF_Result result = GPDF_OK;

  to->number = 0;
  to->generation = 0;
  if (!from.number) {
    return GPDF_OK;
  }
  if (c->slots) {
    const struct Mapped * slot = slot_of(c->map, c->slots, from.number);
    if (slot->from) {
      *to = slot->to;
      return GPDF_OK;
    }
  }
  if (c->fdf) {
    const GPDF_Object * reference = NULL;
    result = gpdf_object_new_reference(c->arena, from, &reference);
    object = gpdf_fdf_follow(c->fdf, reference);
  } else {
    result = gpdf_doc_resolve(c->doc, from, &object);
  }
  if (result == GPDF_OK && TYPE(object) != GPDF_OBJECT_NULL &&
      !of_the_document(object)) {
    result = reserve(c, to);
    if (result == GPDF_OK) {
      result = gpdf_grow(
          c->doc, &c->queue, &c->capacity, c->queued, sizeof *c->queue);
    }
    if (result == GPDF_OK) {
      c->queue[c->queued].object = object;
      c->queue[c->queued].to = *to;
      c->queued++;
    }
  }
  return result == GPDF_OK ? map_put(c, from.number, *to) : result;
}

static GPDF_Result convert(Copy * c, const GPDF_Object * value, size_t depth,
    const GPDF_Object ** out) {
  GPDF_Result result = GPDF_OK;

  if (depth >= c->doc->limits.max_nesting) {
    return GPDF_ERR_LIMIT;
  }
  if (TYPE(value) == GPDF_OBJECT_REFERENCE) {
    GPDF_Ref from = {0, 0};
    GPDF_Ref to;
    (void)gpdf_object_reference(value, &from);
    result = carried(c, from, &to);
    if (result != GPDF_OK) {
      return result;
    }
    return to.number ? gpdf_object_new_reference(c->arena, to, out)
                     : gpdf_object_new_null(c->arena, out);
  }
  if (TYPE(value) == GPDF_OBJECT_ARRAY ||
      TYPE(value) == GPDF_OBJECT_DICTIONARY) {
    bool array = TYPE(value) == GPDF_OBJECT_ARRAY;
    size_t n =
        array ? gpdf_array_count(value) : gpdf_dictionary_count(value);
    const GPDF_Object ** keys =
        gpdf_arena_alloc(c->arena, (n + 1) * sizeof *keys);
    const GPDF_Object ** values =
        gpdf_arena_alloc(c->arena, (n + 1) * sizeof *values);
    if (!keys || !values) {
      return GPDF_ERR_OOM;
    }
    for (size_t i = 0; result == GPDF_OK && i < n; i++) {
      keys[i] = array ? NULL : gpdf_dictionary_key(value, i);
      result = convert(c,
          array ? gpdf_array_get(value, i) : gpdf_dictionary_value(value, i),
          depth + 1, &values[i]);
    }
    if (result != GPDF_OK) {
      return result;
    }
    return array
        ? gpdf_object_new_array(c->arena, values, n, out)
        : gpdf_object_new_dictionary(c->arena, keys, values, n, out);
  }
  return gpdf_object_copy(c->arena, value, c->doc->limits.max_nesting, out);
}

/* An object of the queue, its references mapped. */
static GPDF_Result converted(
    Copy * c, const GPDF_Object * object, const GPDF_Object ** out) {
  const GPDF_Object * dictionary = NULL;
  const GPDF_Object * length = NULL;
  const uint8_t * data = NULL;
  size_t size = 0;
  static const char * const KEY[1] = {"Length"};
  GPDF_Result result;

  if (TYPE(object) != GPDF_OBJECT_STREAM) {
    return convert(c, object, 0, out);
  }
  result = gpdf_stream_data(object, &data, &size);
  if (result == GPDF_OK) {
    result = gpdf_object_new_integer(c->arena, (int64_t)size, &length);
  }
  if (result == GPDF_OK) {
    result = gpdf_dictionary_with(c->doc, c->arena,
        gpdf_stream_dictionary(object), KEY, &length, 1, &dictionary);
  }
  if (result == GPDF_OK) {
    result = convert(c, dictionary, 0, &dictionary);
  }
  return result == GPDF_OK
      ? gpdf_object_new_stream(c->arena, dictionary, data, size, out)
      : result;
}

/* ---- Writing ----------------------------------------------------------- */

typedef struct Writer {
  GPDF_Doc * doc;
  const GPDF_Allocator * allocator;
  GPDF_Arena * arena;
  gpdf_Buffer out;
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

static void escaped(Writer * w, const char * s, size_t length) {
  if (w->result == GPDF_OK) {
    w->result = gpdf_xml_escape(&w->out, s, length);
  }
}

static void dumped(Writer * w, const GPDF_Object * object) {
  char * made = NULL;
  size_t size = 0;
  if (w->result == GPDF_OK) {
    w->result = gpdf_object_dump(w->allocator, object, &made, &size);
  }
  if (w->result == GPDF_OK) {
    bytes(w, made, size);
    w->allocator->free_fn(w->allocator->ctx, made);
  }
}

static void indirect(Writer * w, uint32_t number, const GPDF_Object * object) {
  char head[32];
  const uint8_t * data = NULL;
  size_t size = 0;
  int made = snprintf(head, sizeof head, "%u 0 obj\n", (unsigned)number);

  bytes(w, head, (size_t)made);
  if (TYPE(object) == GPDF_OBJECT_STREAM) {
    dumped(w, gpdf_stream_dictionary(object));
    (void)gpdf_stream_data(object, &data, &size);
    text(w, "\nstream\n");
    bytes(w, data, size);
    text(w, "\nendstream");
  } else {
    dumped(w, object);
  }
  text(w, "\nendobj\n");
}

/* One annotation of the document that is to be written. */
typedef struct Found {
  size_t page;
  const GPDF_Object * written; /* The item of `/Annots`. */
  GPDF_Ref ref;
} Found;

static const char * const NOT_IN_FDF[] = {
    "Link", "Movie", "Widget", "PrinterMark", "Screen", "TrapNet"};

static bool name_is(const GPDF_Object * object, const char * name) {
  const uint8_t * data = NULL;
  size_t length = 0;
  return gpdf_object_name(object, &data, &length) == GPDF_OK &&
      length == strlen(name) && !memcmp(data, name, length);
}

static bool in_fdf(const GPDF_Object * subtype) {
  for (size_t i = 0; i < COUNT_OF(NOT_IN_FDF); i++) {
    if (name_is(subtype, NOT_IN_FDF[i])) {
      return false;
    }
  }
  return TYPE(subtype) == GPDF_OBJECT_NAME;
}

/* The dictionary of an annotation, without what names other things by place,
 * and without actions. */
static GPDF_Result stripped(GPDF_Doc * doc, GPDF_Arena * arena,
    const GPDF_Object * d, const GPDF_Object ** out) {
  static const char * const KEYS[] = {"P", "Page", "StructParent", "A", "AA",
      "PA", "Dest", "IRT", "Popup", "Parent"};
  const GPDF_Object * const none[COUNT_OF(KEYS)] = {0};
  return gpdf_dictionary_with(
      doc, arena, d, KEYS, none, COUNT_OF(KEYS), out);
}

static void write_fdf(Writer * w) {
  static const char * const LINKS[] = {"IRT", "Popup", "Parent"};
  Copy c = {0};
  Found * found = NULL;
  size_t found_count = 0;
  size_t capacity = 0;
  size_t pages = 0;
  uint32_t first = 2; /* 1 is the catalog. */

  c.doc = w->doc;
  c.arena = w->arena;
  w->result = gpdf_doc_page_count(w->doc, &pages);
  for (size_t page = 0; w->result == GPDF_OK && page < pages; page++) {
    size_t count = 0;
    w->result = gpdf_doc_annotation_count(w->doc, page, &count);
    for (size_t i = 0; w->result == GPDF_OK && i < count; i++) {
      GPDF_Annotation a;
      w->result = gpdf_doc_annotation(w->doc, page, i, &a);
      if (w->result != GPDF_OK ||
          !in_fdf(gpdf_dictionary_find(a.dictionary, "Subtype"))) {
        continue;
      }
      w->result = found_count >= GPDF_FDF_MOST_OBJECTS
          ? GPDF_ERR_LIMIT
          : gpdf_grow(
                w->doc, &found, &capacity, found_count, sizeof *found);
      if (w->result == GPDF_OK) {
        found[found_count].page = page;
        found[found_count].ref = a.ref;
        /* A copy: what is read lasts only until the next page's. */
        w->result = gpdf_object_copy(w->arena, a.dictionary,
            w->doc->limits.max_nesting, &found[found_count].written);
        found_count++;
      }
    }
  }
  /* The annotations take the first numbers, so that they can name each
   * other. */
  c.next = first + (uint32_t)found_count;
  for (size_t i = 0; w->result == GPDF_OK && i < found_count; i++) {
    if (found[i].ref.number) {
      GPDF_Ref to = {first + (uint32_t)i, 0};
      w->result = map_put(&c, found[i].ref.number, to);
    }
  }
  text(w, "%FDF-1.2\n%\xE2\xE3\xCF\xD3\n1 0 obj\n<</FDF<</Annots[");
  for (size_t i = 0; w->result == GPDF_OK && i < found_count; i++) {
    char item[32];
    int made = snprintf(
        item, sizeof item, "%u 0 R ", (unsigned)(first + (uint32_t)i));
    bytes(w, item, (size_t)made);
  }
  text(w, "]>>>>\nendobj\n");
  for (size_t i = 0; w->result == GPDF_OK && i < found_count; i++) {
    const char * keys[4] = {"Page", NULL, NULL, NULL};
    const GPDF_Object * values[4] = {0};
    const GPDF_Object * d = NULL;
    size_t count = 1;
    w->result = stripped(w->doc, w->arena, found[i].written, &d);
    if (w->result == GPDF_OK) {
      w->result = convert(&c, d, 0, &d);
    }
    if (w->result == GPDF_OK) {
      w->result = gpdf_object_new_integer(
          w->arena, (int64_t)found[i].page, &values[0]);
    }
    /* Only those that are written here can be named. */
    for (size_t k = 0; w->result == GPDF_OK && k < COUNT_OF(LINKS); k++) {
      GPDF_Ref from = {0, 0};
      const struct Mapped * slot;
      if (gpdf_object_reference(
              gpdf_dictionary_find(found[i].written, LINKS[k]), &from) !=
              GPDF_OK ||
          !from.number || !c.slots) {
        continue;
      }
      slot = slot_of(c.map, c.slots, from.number);
      if (slot->from && slot->to.number >= first &&
          slot->to.number < first + found_count) {
        keys[count] = LINKS[k];
        w->result =
            gpdf_object_new_reference(w->arena, slot->to, &values[count]);
        count++;
      }
    }
    if (w->result == GPDF_OK) {
      w->result =
          gpdf_dictionary_with(w->doc, w->arena, d, keys, values, count, &d);
    }
    if (w->result == GPDF_OK) {
      indirect(w, first + (uint32_t)i, d);
    }
  }
  for (size_t i = 0; w->result == GPDF_OK && i < c.queued; i++) {
    const GPDF_Object * made = NULL;
    GPDF_Ref to = c.queue[i].to;
    w->result = converted(&c, c.queue[i].object, &made);
    if (w->result == GPDF_OK) {
      indirect(w, to.number, made);
    }
  }
  text(w, "trailer\n<</Root 1 0 R>>\n%%EOF\n");
  w->allocator->free_fn(w->allocator->ctx, c.map);
  w->doc->allocator->free_fn(w->doc->allocator->ctx, c.queue);
  w->doc->allocator->free_fn(w->doc->allocator->ctx, found);
}

/* ---- Writing XFDF ------------------------------------------------------ */

/* A text string of a dictionary as UTF-8, or NULL; freed by the caller with
 * the document's allocator. */
static char * string_of(Writer * w, const GPDF_Object * d, const char * key,
    size_t * length) {
  const GPDF_Object * value = NULL;
  const uint8_t * data = NULL;
  char * out = NULL;
  size_t size = 0;

  *length = 0;
  if (w->result == GPDF_OK) {
    w->result = gpdf_doc_entry_of(w->doc, d, key, &value);
  }
  if (w->result == GPDF_OK &&
      gpdf_object_string(value, &data, &size) == GPDF_OK) {
    w->result =
        gpdf_text_decode(w->doc->allocator, data, size, &out, length);
  }
  return out;
}

static void release(Writer * w, void * data) {
  w->doc->allocator->free_fn(w->doc->allocator->ctx, data);
}

/* Numbers of an array, `,` between them or `;` between pairs. */
static bool numbers_out(
    Writer * w, const GPDF_Object * array, const char * between_pairs) {
  size_t n = gpdf_array_count(array);
  for (size_t i = 0; w->result == GPDF_OK && i < n; i++) {
    const GPDF_Object * value = NULL;
    double number = 0;
    w->result = gpdf_doc_item(w->doc, array, i, &value);
    if (w->result == GPDF_OK) {
      if (gpdf_object_number(value, &number) != GPDF_OK) {
        return false;
      }
      if (i) {
        text(w, i % 2 ? "," : between_pairs);
      }
      dumped(w, value);
    }
  }
  return true;
}

static void attribute(Writer * w, const char * name) {
  text(w, " ");
  text(w, name);
  text(w, "=\"");
}

static void text_attribute(
    Writer * w, const char * name, const char * value, size_t length) {
  attribute(w, name);
  escaped(w, value, length);
  text(w, "\"");
}

static void color_out(
    Writer * w, const char * name, const GPDF_Object * array) {
  static const char HEX[] = "0123456789ABCDEF";
  double value[4] = {0};
  double rgb[3];
  size_t n = gpdf_array_count(array);
  char out[8] = "#000000";

  if (n != 1 && n != 3 && n != 4) {
    return;
  }
  for (size_t i = 0; w->result == GPDF_OK && i < n; i++) {
    const GPDF_Object * item = NULL;
    w->result = gpdf_doc_item(w->doc, array, i, &item);
    if (w->result == GPDF_OK) {
      (void)gpdf_object_number(item, &value[i]);
    }
  }
  for (int i = 0; i < 3; i++) {
    double v = n == 1 ? value[0]
        : n == 3      ? value[i]
                      : 1 - (value[i] + value[3]);
    int byte;
    rgb[i] = v > 0 ? v < 1 ? v : 1 : 0;
    byte = (int)(rgb[i] * 255 + 0.5);
    out[1 + 2 * i] = HEX[byte >> 4];
    out[2 + 2 * i] = HEX[byte & 15];
  }
  text_attribute(w, name, out, 7);
}

static void flags_out(Writer * w, const GPDF_Object * value) {
  int64_t bits = 0;
  bool any = false;
  if (gpdf_object_integer(value, &bits) != GPDF_OK ||
      !(bits & ((1 << COUNT_OF(FLAGS)) - 1))) {
    return;
  }
  attribute(w, "flags");
  for (size_t i = 0; i < COUNT_OF(FLAGS); i++) {
    if (bits & (1 << i)) {
      text(w, any ? "," : "");
      text(w, FLAGS[i]);
      any = true;
    }
  }
  text(w, "\"");
}

static void name_attribute(
    Writer * w, const char * xml, const GPDF_Object * value) {
  const uint8_t * data = NULL;
  size_t length = 0;
  if (gpdf_object_name(value, &data, &length) == GPDF_OK) {
    text_attribute(w, xml, (const char *)data, length);
  }
}

static const GPDF_Object * entry(
    Writer * w, const GPDF_Object * d, const char * key) {
  const GPDF_Object * value = NULL;
  if (w->result == GPDF_OK) {
    w->result = gpdf_doc_entry_of(w->doc, d, key, &value);
  }
  return value;
}

/* The attributes the table has. */
static void common_out(Writer * w, const GPDF_Object * d) {
  for (size_t i = 0; w->result == GPDF_OK && i < COUNT_OF(ATTRIBUTES); i++) {
    const struct Attribute * a = &ATTRIBUTES[i];
    const GPDF_Object * value = entry(w, d, a->key);
    double number = 0;
    bool yes = false;
    if (TYPE(value) == GPDF_OBJECT_NULL) {
      continue;
    }
    switch (a->as) {
    case AS_TEXT: {
      size_t length = 0;
      char * made = string_of(w, d, a->key, &length);
      if (made) {
        text_attribute(w, a->xml, made, length);
      }
      release(w, made);
      break;
    }
    case AS_NAME:
      name_attribute(w, a->xml, value);
      break;
    case AS_NUMBER:
    case AS_INTEGER:
      if (gpdf_object_number(value, &number) == GPDF_OK) {
        attribute(w, a->xml);
        dumped(w, value);
        text(w, "\"");
      }
      break;
    case AS_NUMBERS:
      if (gpdf_array_count(value)) {
        attribute(w, a->xml);
        (void)numbers_out(w, value, ",");
        text(w, "\"");
      }
      break;
    case AS_COLOR:
      color_out(w, a->xml, value);
      break;
    case AS_YESNO:
      if (gpdf_object_boolean(value, &yes) == GPDF_OK) {
        text_attribute(w, a->xml, yes ? "yes" : "no", yes ? 3 : 2);
      }
      break;
    case AS_FLAGS:
      flags_out(w, value);
      break;
    }
  }
}

static void pair_out(Writer * w, const char * name, const GPDF_Object * array,
    size_t at) {
  const GPDF_Object * x = NULL;
  const GPDF_Object * y = NULL;
  double number = 0;
  if (w->result == GPDF_OK) {
    w->result = gpdf_doc_item(w->doc, array, at, &x);
  }
  if (w->result == GPDF_OK) {
    w->result = gpdf_doc_item(w->doc, array, at + 1, &y);
  }
  if (w->result == GPDF_OK && gpdf_object_number(x, &number) == GPDF_OK &&
      gpdf_object_number(y, &number) == GPDF_OK) {
    attribute(w, name);
    dumped(w, x);
    text(w, ",");
    dumped(w, y);
    text(w, "\"");
  }
}

/* What the table does not say: the line, its ends, borders, and the rest. */
static void special_out(Writer * w, const GPDF_Object * d,
    const char * subtype) {
  const GPDF_Object * value = entry(w, d, "L");
  const GPDF_Object * item = NULL;
  double number = 0;

  if (gpdf_array_count(value) == 4) {
    pair_out(w, "start", value, 0);
    pair_out(w, "end", value, 2);
  }
  value = entry(w, d, "CO");
  if (gpdf_array_count(value) == 2) {
    static const char * const NAMES[] = {
        "caption-offset-h", "caption-offset-v"};
    for (size_t i = 0; w->result == GPDF_OK && i < 2; i++) {
      w->result = gpdf_doc_item(w->doc, value, i, &item);
      if (w->result == GPDF_OK &&
          gpdf_object_number(item, &number) == GPDF_OK) {
        attribute(w, NAMES[i]);
        dumped(w, item);
        text(w, "\"");
      }
    }
  }
  value = entry(w, d, "LE");
  if (gpdf_array_count(value) == 2) {
    static const char * const NAMES[] = {"head", "tail"};
    for (size_t i = 0; w->result == GPDF_OK && i < 2; i++) {
      w->result = gpdf_doc_item(w->doc, value, i, &item);
      if (w->result == GPDF_OK) {
        name_attribute(w, NAMES[i], item);
      }
    }
  }
  value = entry(w, d, "BS");
  if (TYPE(value) == GPDF_OBJECT_DICTIONARY) {
    const GPDF_Object * width = entry(w, value, "W");
    const GPDF_Object * style = entry(w, value, "S");
    static const struct {
      const char * pdf;
      const char * xml;
    } STYLES[] = {{"S", "solid"}, {"D", "dash"}, {"B", "bevelled"},
        {"I", "inset"}, {"U", "underline"}};
    if (gpdf_object_number(width, &number) == GPDF_OK) {
      attribute(w, "width");
      dumped(w, width);
      text(w, "\"");
    }
    value = entry(w, value, "D");
    if (gpdf_array_count(value)) {
      attribute(w, "dashes");
      (void)numbers_out(w, value, ",");
      text(w, "\"");
    }
    for (size_t i = 0; i < COUNT_OF(STYLES); i++) {
      if (name_is(style, STYLES[i].pdf)) {
        value = entry(w, d, "BE");
        if (!name_is(entry(w, value, "S"), "C")) {
          text_attribute(
              w, "style", STYLES[i].xml, strlen(STYLES[i].xml));
        }
      }
    }
  }
  value = entry(w, d, "BE");
  if (name_is(entry(w, value, "S"), "C")) {
    const GPDF_Object * intensity = entry(w, value, "I");
    text_attribute(w, "style", "cloudy", 6);
    if (gpdf_object_number(intensity, &number) == GPDF_OK) {
      attribute(w, "intensity");
      dumped(w, intensity);
      text(w, "\"");
    }
  }
  value = entry(w, d, "Q");
  if (gpdf_object_number(value, &number) == GPDF_OK &&
      (number == 0 || number == 1 || number == 2)) {
    /* A redaction's is the number itself. */
    attribute(w, "justification");
    if (!strcmp(subtype, "Redact")) {
      dumped(w, value);
    } else {
      text(w, QUADDING[(int)number]);
    }
    text(w, "\"");
  }
  value = entry(w, d, "Sy");
  if (TYPE(value) == GPDF_OBJECT_NAME) {
    bool paragraph = name_is(value, "P");
    text_attribute(w, "symbol", paragraph ? "paragraph" : "none",
        paragraph ? 9 : 4);
  }
  value = entry(w, d, "IT");
  if (TYPE(value) == GPDF_OBJECT_NAME) {
    const char * xml = NULL;
    for (size_t i = 0; i < COUNT_OF(INTENTS); i++) {
      if (name_is(value, INTENTS[i].pdf)) {
        xml = INTENTS[i].xml;
      }
    }
    if (xml) {
      text_attribute(w, "intent", xml, strlen(xml));
    } else {
      name_attribute(w, "intent", value);
    }
  }
}

/* A rich text's element alone, written again from its tree; NULL for what is
 * not XML.  Freed with `gmark_xml_write_buffer_free()`. */
static char * element_alone(const GPDF_Allocator * allocator,
    const GMARK_Tree_Node * node, size_t * length) {
  GMARK_Tree_Document * made = NULL;
  GMARK_Tree_Node * copy = NULL;
  GMARK_XML_Write_Options options = gmark_xml_write_options_default();
  GMARK_Tree_Options tree = {0};
  char * out = NULL;

  options.xml_declaration = GMARK_XML_DECLARATION_NEVER;
  options.allocator = allocator;
  tree.allocator = allocator;
  if (gmark_tree_document_new(&tree, &made) == GMARK_TREE_OK &&
      gmark_tree_clone(made, node, true, &copy) == GMARK_TREE_OK &&
      gmark_tree_append_child(gmark_tree_document_root(made), copy) ==
          GMARK_TREE_OK &&
      gmark_xml_write_buffer(made, &options, &out, length, NULL) !=
          GMARK_XML_OK) {
    out = NULL;
  }
  gmark_tree_document_free(made);
  return out;
}

static void free_written(const GPDF_Allocator * allocator, char * data) {
  GMARK_XML_Write_Options options = gmark_xml_write_options_default();
  options.allocator = allocator;
  gmark_xml_write_buffer_free(NULL, &options, data);
}

static void rich_out(Writer * w, const GPDF_Object * d) {
  size_t length = 0;
  char * rich = string_of(w, d, "RC", &length);
  GMARK_XML_Parse_Options options = {0};
  GMARK_Tree_Document * xml = NULL;

  options.allocator = w->doc->allocator;
  if (rich &&
      gmark_xml_parse(rich, length, &options, &xml, NULL) == GMARK_XML_OK) {
    size_t size = 0;
    char * made = element_alone(
        w->doc->allocator, gmark_tree_document_element(xml), &size);
    if (made) {
      text(w, "<contents-richtext>");
      bytes(w, made, size);
      text(w, "</contents-richtext>");
      free_written(w->doc->allocator, made);
    }
    gmark_tree_document_free(xml);
  }
  release(w, rich);
}

static void data_out(Writer * w, const GPDF_Object * stream) {
  static const char HEX[] = "0123456789ABCDEF";
  GPDF_Decoded decoded = {0};
  char length[48];
  GPDF_Result result;

  if (TYPE(stream) != GPDF_OBJECT_STREAM || w->result != GPDF_OK) {
    return;
  }
  result = gpdf_doc_stream_decode(w->doc, stream, &decoded);
  if (result != GPDF_OK) {
    w->result = result;
    return;
  }
  snprintf(length, sizeof length, "%zu", decoded.length);
  text(w, "<data mode=\"raw\" encoding=\"hex\" length=\"");
  text(w, length);
  text(w, "\">");
  for (size_t i = 0; w->result == GPDF_OK && i < decoded.length; i++) {
    char two[2] = {HEX[decoded.data[i] >> 4], HEX[decoded.data[i] & 15]};
    bytes(w, two, 2);
  }
  text(w, "</data>");
  gpdf_decoded_clear(&decoded, w->doc->allocator);
}

/* A file attachment's name and data, or a sound's: attributes first. */
static const GPDF_Object * embedded_out(Writer * w, const GPDF_Object * d) {
  const GPDF_Object * spec = entry(w, d, "FS");
  const GPDF_Object * stream = NULL;
  const GPDF_Object * sound = entry(w, d, "Sound");

  if (TYPE(spec) == GPDF_OBJECT_DICTIONARY) {
    const GPDF_Object * ef = entry(w, spec, "EF");
    const GPDF_Object * params;
    size_t length = 0;
    char * name = string_of(w, spec, "UF", &length);
    if (!name) {
      name = string_of(w, spec, "F", &length);
    }
    if (name) {
      text_attribute(w, "file", name, length);
    }
    release(w, name);
    stream = entry(w, ef, "F");
    if (TYPE(stream) != GPDF_OBJECT_STREAM) {
      stream = entry(w, ef, "UF");
    }
    params = entry(w, gpdf_stream_dictionary(stream), "Params");
    if (params) {
      static const char * const KEYS[] = {"CreationDate", "ModDate"};
      static const char * const NAMES[] = {"creation", "modification"};
      for (size_t i = 0; i < 2; i++) {
        char * date = string_of(w, params, KEYS[i], &length);
        if (date) {
          text_attribute(w, NAMES[i], date, length);
        }
        release(w, date);
      }
    }
    name_attribute(
        w, "mimetype", entry(w, gpdf_stream_dictionary(stream), "Subtype"));
  }
  if (TYPE(sound) == GPDF_OBJECT_STREAM) {
    static const struct {
      const char * key;
      const char * xml;
    } NUMBERS[] = {{"R", "rate"}, {"B", "bits"}, {"C", "channels"}};
    const GPDF_Object * info = gpdf_stream_dictionary(sound);
    const GPDF_Object * encoding;
    double number = 0;
    stream = sound;
    for (size_t i = 0; i < COUNT_OF(NUMBERS); i++) {
      const GPDF_Object * value = entry(w, info, NUMBERS[i].key);
      if (gpdf_object_number(value, &number) == GPDF_OK) {
        attribute(w, NUMBERS[i].xml);
        dumped(w, value);
        text(w, "\"");
      }
    }
    encoding = entry(w, info, "E");
    if (TYPE(encoding) == GPDF_OBJECT_NAME) {
      const char * xml = name_is(encoding, "Signed") ? "signed"
          : name_is(encoding, "muLaw")               ? "mulaw"
          : name_is(encoding, "ALaw")                ? "alaw"
                                                     : "raw";
      text_attribute(w, "encoding", xml, strlen(xml));
    }
  }
  return stream;
}

static void xfdf_one(Writer * w, size_t page, const char * xml,
    const char * subtype, const GPDF_Object * d, const GPDF_Object * popup) {
  const GPDF_Object * stream;
  const GPDF_Object * value;
  char number[48];
  bool popup_element = !strcmp(xml, "popup");

  text(w, "<");
  text(w, xml);
  snprintf(number, sizeof number, "%zu", page);
  text_attribute(w, "page", number, strlen(number));
  common_out(w, d);
  special_out(w, d, subtype);
  stream = embedded_out(w, d);
  /* A reply names what it replies to. */
  value = entry(w, d, "IRT");
  if (TYPE(value) == GPDF_OBJECT_DICTIONARY) {
    size_t length = 0;
    char * name = string_of(w, value, "NM", &length);
    if (name) {
      text_attribute(w, "inreplyto", name, length);
      if (name_is(entry(w, d, "RT"), "Group")) {
        text_attribute(w, "replyType", "group", 5);
      }
    }
    release(w, name);
  }
  text(w, ">");
  if (!popup_element) {
    for (size_t i = 0; i < COUNT_OF(CHILDREN); i++) {
      size_t length = 0;
      char * made = string_of(w, d, CHILDREN[i].key, &length);
      if (made) {
        text(w, "<");
        text(w, CHILDREN[i].xml);
        text(w, ">");
        escaped(w, made, length);
        text(w, "</");
        text(w, CHILDREN[i].xml);
        text(w, ">");
      }
      release(w, made);
    }
    rich_out(w, d);
    value = entry(w, d, "Vertices");
    if (gpdf_array_count(value)) {
      text(w, "<vertices>");
      (void)numbers_out(w, value, ";");
      text(w, "</vertices>");
    }
    value = entry(w, d, "InkList");
    if (gpdf_array_count(value)) {
      text(w, "<inklist>");
      for (size_t i = 0; w->result == GPDF_OK && i < gpdf_array_count(value);
          i++) {
        const GPDF_Object * stroke = NULL;
        w->result = gpdf_doc_item(w->doc, value, i, &stroke);
        text(w, "<gesture>");
        (void)numbers_out(w, stroke, ";");
        text(w, "</gesture>");
      }
      text(w, "</inklist>");
    }
    data_out(w, stream);
    if (TYPE(popup) == GPDF_OBJECT_DICTIONARY) {
      xfdf_one(w, page, "popup", "Popup", popup, NULL);
    }
  }
  text(w, "</");
  text(w, xml);
  text(w, ">\n");
}

static void write_xfdf(Writer * w) {
  size_t pages = 0;

  text(w,
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
      "<xfdf xmlns=\"" GPDF_XFDF_NAMESPACE "\" xml:space=\"preserve\">\n"
      "<annots>\n");
  if (w->result == GPDF_OK) {
    w->result = gpdf_doc_page_count(w->doc, &pages);
  }
  for (size_t page = 0; w->result == GPDF_OK && page < pages; page++) {
    size_t count = 0;
    w->result = gpdf_doc_annotation_count(w->doc, page, &count);
    for (size_t i = 0; w->result == GPDF_OK && i < count; i++) {
      GPDF_Annotation a;
      w->result = gpdf_doc_annotation(w->doc, page, i, &a);
      for (size_t k = 0;
          w->result == GPDF_OK && a.subtype && k < COUNT_OF(ELEMENTS); k++) {
        if (!strcmp(a.subtype, ELEMENTS[k].subtype)) {
          const GPDF_Object * popup = entry(w, a.dictionary, "Popup");
          xfdf_one(w, page, ELEMENTS[k].xml, ELEMENTS[k].subtype,
              a.dictionary, popup);
        }
      }
    }
  }
  text(w, "</annots>\n</xfdf>\n");
}

GPDF_Result gpdf_doc_annotation_export(GPDF_Doc * doc, GPDF_FormFormat format,
    const GPDF_Allocator * allocator, GPDF_Decoded * out) {
  Writer w = {0};

  if (!doc || !out ||
      (format != GPDF_FORM_FDF && format != GPDF_FORM_XFDF)) {
    return GPDF_ERR_INVALID;
  }
  memset(out, 0, sizeof *out);
  if (!allocator) {
    allocator = gpdf_allocator_default();
  }
  w.result = gpdf_doc_check_open(doc);
  if (w.result != GPDF_OK) {
    return w.result;
  }
  w.doc = doc;
  w.allocator = allocator;
  w.out.allocator = allocator;
  w.out.cap = doc->limits.max_decoded_bytes > SIZE_MAX
      ? SIZE_MAX
      : (size_t)doc->limits.max_decoded_bytes;
  w.result = gpdf_arena_create(allocator, &w.arena);
  if (w.result == GPDF_OK && format == GPDF_FORM_FDF) {
    write_fdf(&w);
  } else if (w.result == GPDF_OK) {
    write_xfdf(&w);
  }
  gpdf_arena_destroy(w.arena);
  if (w.result == GPDF_OK) {
    out->data = w.out.data;
    out->length = w.out.length;
  } else {
    allocator->free_fn(allocator->ctx, w.out.data);
  }
  return w.result;
}

/* ---- Placing ----------------------------------------------------------- */

#define NONE SIZE_MAX

/* One annotation of the data. */
typedef struct Incoming {
  size_t page;
  const GPDF_Object * dictionary; /* Without what names another. */
  const char * name;              /* `/NM` in UTF-8, or NULL. */
  const char * reply_to;          /* The name of what it replies to, */
  size_t reply;                   /* or which of these it is. */
  size_t popup;
  size_t parent;
  GPDF_Ref ref;
  bool replaces;
} Incoming;

typedef struct Reader {
  GPDF_Doc * doc;
  GPDF_Arena * arena;
  GPDF_AnnotationImport * report;
  Incoming * items;
  size_t count;
  size_t capacity;
  size_t pages;
} Reader;

static GPDF_Result incoming(Reader * r, Incoming ** out) {
  GPDF_Result result = r->count >= GPDF_FDF_MOST_OBJECTS
      ? GPDF_ERR_LIMIT
      : gpdf_grow(
            r->doc, &r->items, &r->capacity, r->count, sizeof *r->items);
  if (result == GPDF_OK) {
    *out = &r->items[r->count++];
    memset(*out, 0, sizeof **out);
    (*out)->reply = NONE;
    (*out)->popup = NONE;
    (*out)->parent = NONE;
  }
  return result;
}

/* A string or name as UTF-8 in the reader's arena; NULL for another kind. */
static GPDF_Result utf8_of(
    Reader * r, const GPDF_Object * value, const char ** out) {
  const uint8_t * data = NULL;
  size_t length = 0;
  char * decoded = NULL;
  size_t size = 0;
  char * kept;

  *out = NULL;
  if (gpdf_object_string(value, &data, &length) != GPDF_OK) {
    return GPDF_OK;
  }
  if (gpdf_text_decode(
          r->doc->allocator, data, length, &decoded, &size) != GPDF_OK) {
    return GPDF_ERR_OOM;
  }
  kept = gpdf_arena_alloc(r->arena, size + 1);
  if (kept) {
    memcpy(kept, decoded, size);
    kept[size] = '\0';
    *out = kept;
  }
  r->doc->allocator->free_fn(r->doc->allocator->ctx, decoded);
  return kept ? GPDF_OK : GPDF_ERR_OOM;
}

/* The annotation of a page with a name, if it is an object and no widget. */
static GPDF_Result named_on(
    Reader * r, size_t page, const char * name, GPDF_Ref * out) {
  size_t count = 0;
  GPDF_Result result = gpdf_doc_annotation_count(r->doc, page, &count);

  out->number = 0;
  for (size_t i = 0; result == GPDF_OK && i < count && !out->number; i++) {
    GPDF_Annotation a;
    result = gpdf_doc_annotation(r->doc, page, i, &a);
    if (result == GPDF_OK && a.name && a.type != GPDF_ANNOT_WIDGET &&
        !strcmp(a.name, name)) {
      *out = a.ref;
    }
  }
  return result;
}

/* Set a key of an incoming annotation to a reference. */
static GPDF_Result link_to(
    Reader * r, Incoming * item, const char * key, GPDF_Ref ref) {
  const GPDF_Object * value = NULL;
  GPDF_Result result = gpdf_object_new_reference(r->arena, ref, &value);
  if (result == GPDF_OK) {
    result = gpdf_dictionary_with(r->doc, r->arena, item->dictionary, &key,
        &value, 1, &item->dictionary);
  }
  return result;
}

static GPDF_Result place(Reader * r) {
  GPDF_Result result = GPDF_OK;

  /* Every one has its number before any is written, to be named by. */
  for (size_t i = 0; result == GPDF_OK && i < r->count; i++) {
    Incoming * item = &r->items[i];
    if (item->name) {
      result = named_on(r, item->page, item->name, &item->ref);
    }
    for (size_t k = 0; result == GPDF_OK && item->ref.number && k < i; k++) {
      /* Two of one name: the second is another. */
      if (r->items[k].ref.number == item->ref.number) {
        item->ref.number = 0;
      }
    }
    item->replaces = item->ref.number != 0;
    if (result == GPDF_OK && !item->replaces) {
      const GPDF_Object * null = NULL;
      result = gpdf_object_new_null(r->arena, &null);
      if (result == GPDF_OK) {
        result = gpdf_doc_add(r->doc, null, &item->ref);
      }
    }
  }
  for (size_t i = 0; result == GPDF_OK && i < r->count; i++) {
    Incoming * item = &r->items[i];
    GPDF_Ref reply = {0, 0};
    if (item->reply != NONE) {
      reply = r->items[item->reply].ref;
    } else if (item->reply_to) {
      for (size_t k = 0; k < r->count; k++) {
        if (k != i && r->items[k].page == item->page && r->items[k].name &&
            !strcmp(r->items[k].name, item->reply_to)) {
          reply = r->items[k].ref;
        }
      }
      if (!reply.number) {
        result = named_on(r, item->page, item->reply_to, &reply);
      }
    }
    if (result == GPDF_OK && reply.number) {
      result = link_to(r, item, "IRT", reply);
    }
    if (result == GPDF_OK && item->popup != NONE) {
      result = link_to(r, item, "Popup", r->items[item->popup].ref);
    }
    if (result == GPDF_OK && item->parent != NONE) {
      result = link_to(r, item, "Parent", r->items[item->parent].ref);
    }
    /* What replaces one with a popup, and brings none, keeps it. */
    if (result == GPDF_OK && item->replaces && item->popup == NONE) {
      const GPDF_Object * had = NULL;
      GPDF_Ref popup = {0, 0};
      result = gpdf_doc_resolve(r->doc, item->ref, &had);
      if (result == GPDF_OK &&
          gpdf_object_reference(
              gpdf_dictionary_find(had, "Popup"), &popup) == GPDF_OK) {
        result = link_to(r, item, "Popup", popup);
      }
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_annotation_place(
          r->doc, item->page, item->ref, item->dictionary, !item->replaces);
    }
    if (result == GPDF_OK) {
      if (item->replaces) {
        r->report->replaced++;
      } else {
        r->report->added++;
      }
    }
  }
  return result;
}

/* ---- Reading FDF ------------------------------------------------------- */

static GPDF_Result read_fdf(Reader * r, const uint8_t * data, size_t length) {
  gpdf_Fdf fdf;
  Copy c = {0};
  const GPDF_Object * list;
  struct Source {
    GPDF_Ref ref;
    const GPDF_Object * object;
  } * sources = NULL;
  size_t capacity = 0;
  GPDF_Result result =
      gpdf_fdf_read(r->doc, r->arena, data, length, &fdf);
  size_t n;

  c.doc = r->doc;
  c.arena = r->arena;
  c.fdf = &fdf;
  list = result == GPDF_OK
      ? gpdf_fdf_follow(&fdf, gpdf_dictionary_find(fdf.fdf, "Annots"))
      : NULL;
  n = gpdf_array_count(list);
  /* Which are taken, and for which page. */
  for (size_t i = 0; result == GPDF_OK && i < n; i++) {
    const GPDF_Object * item = gpdf_array_get(list, i);
    const GPDF_Object * d = gpdf_fdf_follow(&fdf, item);
    int64_t page = -1;
    Incoming * made = NULL;
    if (TYPE(d) != GPDF_OBJECT_DICTIONARY ||
        !in_fdf(gpdf_fdf_follow(&fdf, gpdf_dictionary_find(d, "Subtype"))) ||
        gpdf_object_integer(
            gpdf_fdf_follow(&fdf, gpdf_dictionary_find(d, "Page")), &page) !=
            GPDF_OK) {
      r->report->refused++;
      continue;
    }
    if (page < 0 || (uint64_t)page >= r->pages) {
      r->report->no_page++;
      continue;
    }
    result = incoming(r, &made);
    if (result == GPDF_OK) {
      result = gpdf_grow(
          r->doc, &sources, &capacity, r->count - 1, sizeof *sources);
    }
    if (result == GPDF_OK) {
      made->page = (size_t)page;
      sources[r->count - 1].object = d;
      sources[r->count - 1].ref.number = 0;
      (void)gpdf_object_reference(item, &sources[r->count - 1].ref);
      result = utf8_of(r,
          gpdf_fdf_follow(&fdf, gpdf_dictionary_find(d, "NM")), &made->name);
    }
  }
  /* Their dictionaries, and what they refer to. */
  for (size_t i = 0; result == GPDF_OK && i < r->count; i++) {
    static const char * const KEYS[] = {"IRT", "Popup", "Parent"};
    const GPDF_Object * d = NULL;
    result = stripped(r->doc, r->arena, sources[i].object, &d);
    if (result == GPDF_OK) {
      result = convert(&c, d, 0, &r->items[i].dictionary);
    }
    for (size_t k = 0; result == GPDF_OK && k < COUNT_OF(KEYS); k++) {
      GPDF_Ref from = {0, 0};
      if (gpdf_object_reference(
              gpdf_dictionary_find(sources[i].object, KEYS[k]), &from) !=
              GPDF_OK ||
          !from.number) {
        continue;
      }
      for (size_t j = 0; j < r->count; j++) {
        if (j != i && sources[j].ref.number == from.number) {
          size_t * to = k == 0 ? &r->items[i].reply
              : k == 1         ? &r->items[i].popup
                               : &r->items[i].parent;
          *to = j;
          break;
        }
      }
    }
  }
  for (size_t i = 0; result == GPDF_OK && i < c.queued; i++) {
    const GPDF_Object * made = NULL;
    GPDF_Ref to = c.queue[i].to;
    result = converted(&c, c.queue[i].object, &made);
    if (result == GPDF_OK) {
      result = gpdf_doc_set(r->doc, to, made);
    }
  }
  if (result == GPDF_OK) {
    result = place(r);
  }
  r->doc->allocator->free_fn(r->doc->allocator->ctx, sources);
  r->doc->allocator->free_fn(r->doc->allocator->ctx, c.map);
  r->doc->allocator->free_fn(r->doc->allocator->ctx, c.queue);
  r->doc->allocator->free_fn(r->doc->allocator->ctx, fdf.objects);
  return result;
}

/* ---- Reading XFDF ------------------------------------------------------ */

/* The dictionary being built of one element. */
typedef struct Building {
  Reader * r;
  const char * keys[64];
  const GPDF_Object * values[64];
  size_t count;
  bool bad; /* A member was not of its form: the annotation is refused. */
  GPDF_Result result;
} Building;

static void put(Building * b, const char * key, const GPDF_Object * value) {
  if (b->result == GPDF_OK && value && b->count < COUNT_OF(b->keys)) {
    b->keys[b->count] = key;
    b->values[b->count] = value;
    b->count++;
  }
}

static const GPDF_Object * name_object(Building * b, const char * s,
    size_t length) {
  const GPDF_Object * out = NULL;
  if (b->result == GPDF_OK) {
    b->result = gpdf_object_new_name(b->r->arena, s, length, &out);
  }
  return out;
}

static const GPDF_Object * text_object(
    Building * b, const char * s, size_t length) {
  const GPDF_Object * out = NULL;
  if (b->result == GPDF_OK) {
    GPDF_Result result =
        gpdf_text_object(b->r->doc, b->r->arena, s, length, &out);
    if (result == GPDF_ERR_INVALID) {
      b->bad = true;
    } else {
      b->result = result;
    }
  }
  return out;
}

/* One number, of PDF's syntax. */
static const GPDF_Object * number_object(
    Building * b, const char * s, size_t length) {
  const GPDF_Object * out = NULL;
  GPDF_Parsed parsed;
  GPDF_ParseOptions options = {0};
  double value = 0;

  while (length && (*s == ' ' || *s == '\n' || *s == '\t' || *s == '\r')) {
    s++;
    length--;
  }
  while (length && (s[length - 1] == ' ' || s[length - 1] == '\n' ||
                       s[length - 1] == '\t' || s[length - 1] == '\r')) {
    length--;
  }
  options.limits = &b->r->doc->limits;
  if (b->result != GPDF_OK) {
    return NULL;
  }
  if (!length || length > TOKEN ||
      gpdf_object_parse(b->r->arena, s, length, &options, &parsed) !=
          GPDF_OK ||
      parsed.consumed != length ||
      gpdf_object_number(parsed.object, &value) != GPDF_OK) {
    b->bad = true;
    return out;
  }
  return parsed.object;
}

/* Numbers separated by `,` or `;`, as an array. */
static const GPDF_Object * numbers_object(
    Building * b, const char * s, size_t length, size_t * count) {
  const GPDF_Object ** items;
  const GPDF_Object * out = NULL;
  size_t n = length ? 1 : 0;
  size_t start = 0;
  size_t at = 0;

  for (size_t i = 0; i < length; i++) {
    n += s[i] == ',' || s[i] == ';';
  }
  *count = n;
  if (b->result != GPDF_OK) {
    return NULL;
  }
  items = gpdf_arena_alloc(b->r->arena, (n + 1) * sizeof *items);
  if (!items) {
    b->result = GPDF_ERR_OOM;
    return NULL;
  }
  for (size_t i = 0; n && i <= length; i++) {
    if (i == length || s[i] == ',' || s[i] == ';') {
      items[at++] = number_object(b, s + start, i - start);
      start = i + 1;
    }
  }
  if (b->result == GPDF_OK && !b->bad) {
    b->result = gpdf_object_new_array(b->r->arena, items, n, &out);
  }
  return out;
}

static const GPDF_Object * color_object(
    Building * b, const char * s, size_t length) {
  const GPDF_Object * items[3] = {0};
  const GPDF_Object * out = NULL;

  if (length != 7 || s[0] != '#') {
    b->bad = true;
    return NULL;
  }
  for (int i = 0; i < 3 && b->result == GPDF_OK; i++) {
    int value = 0;
    for (int k = 0; k < 2; k++) {
      char c = s[1 + 2 * i + k];
      int digit = c >= '0' && c <= '9' ? c - '0'
          : c >= 'a' && c <= 'f'       ? c - 'a' + 10
          : c >= 'A' && c <= 'F'       ? c - 'A' + 10
                                       : -1;
      if (digit < 0) {
        b->bad = true;
        return NULL;
      }
      value = value * 16 + digit;
    }
    b->result =
        gpdf_object_new_real(b->r->arena, value / 255.0, &items[i]);
  }
  if (b->result == GPDF_OK) {
    b->result = gpdf_object_new_array(b->r->arena, items, 3, &out);
  }
  return out;
}

static bool get(const GMARK_Tree_Node * node, const char * name,
    const char ** value, size_t * length) {
  GMARK_Tree_Attribute attribute;
  if (!gmark_tree_element_get_attribute(node, NULL, name, &attribute)) {
    return false;
  }
  *value = attribute.value;
  *length = attribute.value_length;
  return true;
}

static bool is(const char * s, size_t length, const char * word) {
  return length == strlen(word) && !memcmp(s, word, length);
}

static const GPDF_Object * boolean_object(Building * b, bool value) {
  const GPDF_Object * out = NULL;
  if (b->result == GPDF_OK) {
    b->result = gpdf_object_new_boolean(b->r->arena, value, &out);
  }
  return out;
}

static const GPDF_Object * integer_object(Building * b, int64_t value) {
  const GPDF_Object * out = NULL;
  if (b->result == GPDF_OK) {
    b->result = gpdf_object_new_integer(b->r->arena, value, &out);
  }
  return out;
}

static const GPDF_Object * dictionary_of(Building * b,
    const char * const * keys, const GPDF_Object * const * values,
    size_t count) {
  const GPDF_Object * out = NULL;
  if (b->result == GPDF_OK) {
    b->result = gpdf_dictionary_with(
        b->r->doc, b->r->arena, NULL, keys, values, count, &out);
  }
  return out;
}

static void common_in(Building * b, const GMARK_Tree_Node * node) {
  const char * s = NULL;
  size_t length = 0;

  for (size_t i = 0; i < COUNT_OF(ATTRIBUTES); i++) {
    const struct Attribute * a = &ATTRIBUTES[i];
    size_t count = 0;
    const GPDF_Object * value = NULL;
    int64_t bits = 0;
    if (!get(node, a->xml, &s, &length)) {
      continue;
    }
    switch (a->as) {
    case AS_TEXT:
      value = text_object(b, s, length);
      break;
    case AS_NAME:
      value = name_object(b, s, length);
      break;
    case AS_NUMBER:
      value = number_object(b, s, length);
      break;
    case AS_INTEGER:
      value = number_object(b, s, length);
      if (value && TYPE(value) != GPDF_OBJECT_INTEGER) {
        b->bad = true;
      }
      break;
    case AS_NUMBERS:
      value = numbers_object(b, s, length, &count);
      if (a->count == 8 ? !count || count % 8 : count != a->count) {
        b->bad = true;
      }
      break;
    case AS_COLOR:
      /* A redaction's is written as three numbers. */
      if (length && s[0] != '#') {
        value = numbers_object(b, s, length, &count);
        if (count != 3) {
          b->bad = true;
        }
      } else if (length) {
        value = color_object(b, s, length);
      }
      break;
    case AS_YESNO:
      value = boolean_object(
          b, is(s, length, "yes") || is(s, length, "true"));
      break;
    case AS_FLAGS:
      for (size_t start = 0, at = 0; at <= length; at++) {
        if (at < length && s[at] != ',') {
          continue;
        }
        for (size_t k = 0; k < COUNT_OF(FLAGS); k++) {
          if (is(s + start, at - start, FLAGS[k])) {
            bits |= 1 << k;
          }
        }
        start = at + 1;
      }
      value = integer_object(b, bits);
      break;
    }
    put(b, a->key, value);
  }
}

static void special_in(Building * b, const GMARK_Tree_Node * node) {
  const char * s = NULL;
  const char * t = NULL;
  size_t length = 0;
  size_t other = 0;
  size_t count = 0;

  if (get(node, "start", &s, &length) && get(node, "end", &t, &other)) {
    char joined[2 * TOKEN * 2 + 2];
    if (length + other + 1 < sizeof joined) {
      memcpy(joined, s, length);
      joined[length] = ',';
      memcpy(joined + length + 1, t, other);
      put(b, "L", numbers_object(b, joined, length + other + 1, &count));
    }
    b->bad |= count != 4;
  }
  {
    bool head = get(node, "head", &s, &length);
    bool tail = get(node, "tail", &t, &other);
    if (head || tail) {
      const GPDF_Object * items[2] = {
          name_object(b, head ? s : "None", head ? length : 4),
          name_object(b, tail ? t : "None", tail ? other : 4)};
      const GPDF_Object * array = NULL;
      if (b->result == GPDF_OK) {
        b->result = gpdf_object_new_array(b->r->arena, items, 2, &array);
      }
      put(b, "LE", array);
    }
  }
  {
    bool h = get(node, "caption-offset-h", &s, &length);
    bool v = get(node, "caption-offset-v", &t, &other);
    if (h || v) {
      const GPDF_Object * items[2] = {
          number_object(b, h ? s : "0", h ? length : 1),
          number_object(b, v ? t : "0", v ? other : 1)};
      const GPDF_Object * array = NULL;
      if (b->result == GPDF_OK && !b->bad) {
        b->result = gpdf_object_new_array(b->r->arena, items, 2, &array);
      }
      put(b, "CO", array);
    }
  }
  {
    static const char * const BS[] = {"W", "S", "D"};
    static const char * const BE[] = {"S", "I"};
    const GPDF_Object * border[3] = {0};
    const GPDF_Object * effect[2] = {0};
    bool cloudy = false;
    if (get(node, "width", &s, &length)) {
      border[0] = number_object(b, s, length);
    }
    if (get(node, "style", &s, &length)) {
      cloudy = is(s, length, "cloudy");
      border[1] = is(s, length, "solid") ? name_object(b, "S", 1)
          : is(s, length, "dash")        ? name_object(b, "D", 1)
          : is(s, length, "bevelled")    ? name_object(b, "B", 1)
          : is(s, length, "inset")       ? name_object(b, "I", 1)
          : is(s, length, "underline")   ? name_object(b, "U", 1)
                                         : NULL;
    }
    if (get(node, "dashes", &s, &length)) {
      border[2] = numbers_object(b, s, length, &count);
    }
    if (border[0] || border[1] || border[2]) {
      put(b, "BS", dictionary_of(b, BS, border, 3));
    }
    if (get(node, "intensity", &s, &length)) {
      effect[1] = number_object(b, s, length);
    }
    if (cloudy) {
      effect[0] = name_object(b, "C", 1);
      put(b, "BE", dictionary_of(b, BE, effect, 2));
    }
  }
  if (get(node, "justification", &s, &length)) {
    int quadding = -1;
    for (int i = 0; i < 3; i++) {
      char digit = (char)('0' + i);
      if (is(s, length, QUADDING[i]) || (length == 1 && *s == digit)) {
        quadding = i;
      }
    }
    b->bad |= quadding < 0;
    put(b, "Q", integer_object(b, quadding));
  }
  if (get(node, "symbol", &s, &length)) {
    bool paragraph = is(s, length, "paragraph");
    put(b, "Sy",
        name_object(b, paragraph ? "P" : "None", paragraph ? 1 : 4));
  }
  if (get(node, "intent", &s, &length)) {
    for (size_t i = 0; i < COUNT_OF(INTENTS); i++) {
      if (is(s, length, INTENTS[i].xml)) {
        s = INTENTS[i].pdf;
        length = strlen(s);
      }
    }
    put(b, "IT", name_object(b, s, length));
  }
}

static bool named(const GMARK_Tree_Node * node, const char * name) {
  const char * local = gmark_tree_element_local_name(node);
  return local && !strcmp(local, name);
}

/* The text of an element, in the reader's arena. */
static const char * content(
    Building * b, const GMARK_Tree_Node * node, size_t * length) {
  char * made = NULL;
  char * kept = NULL;
  *length = 0;
  if (b->result != GPDF_OK) {
    return "";
  }
  if (gmark_tree_node_text_content(
          node, b->r->doc->allocator, &made, length) != GMARK_TREE_OK) {
    b->result = GPDF_ERR_OOM;
    *length = 0;
    return "";
  }
  kept = gpdf_arena_alloc(b->r->arena, *length + 1);
  if (kept) {
    memcpy(kept, made, *length);
    kept[*length] = '\0';
  } else {
    b->result = GPDF_ERR_OOM;
    *length = 0;
  }
  gmark_tree_string_free(b->r->doc->allocator, made);
  return kept ? kept : "";
}

/* The bytes of a `data` element as a stream with `info`'s entries. */
static const GPDF_Object * stream_of(Building * b,
    const GMARK_Tree_Node * node, const char * const * keys,
    const GPDF_Object * const * values, size_t count) {
  const char * mode = "raw";
  const char * encoding = "hex";
  const char * filter = NULL;
  size_t mode_length = 3;
  size_t encoding_length = 3;
  size_t filter_length = 0;
  size_t length = 0;
  const char * in = content(b, node, &length);
  uint8_t * data;
  size_t size = 0;
  const char * all[8];
  const GPDF_Object * held[8];
  const GPDF_Object * dictionary;
  const GPDF_Object * out = NULL;

  (void)get(node, "mode", &mode, &mode_length);
  (void)get(node, "encoding", &encoding, &encoding_length);
  (void)get(node, "filter", &filter, &filter_length);
  if (b->result != GPDF_OK) {
    return NULL;
  }
  data = gpdf_arena_alloc(b->r->arena, length + 1);
  if (!data) {
    b->result = GPDF_ERR_OOM;
    return NULL;
  }
  if (is(encoding, encoding_length, "ascii")) {
    memcpy(data, in, length);
    size = length;
  } else {
    int half = -1;
    for (size_t i = 0; i < length; i++) {
      char c = in[i];
      int digit = c >= '0' && c <= '9' ? c - '0'
          : c >= 'a' && c <= 'f'       ? c - 'a' + 10
          : c >= 'A' && c <= 'F'       ? c - 'A' + 10
                                       : -1;
      if (digit < 0) {
        b->bad |= c != ' ' && c != '\n' && c != '\r' && c != '\t';
      } else if (half < 0) {
        half = digit;
      } else {
        data[size++] = (uint8_t)(half * 16 + digit);
        half = -1;
      }
    }
    b->bad |= half >= 0;
  }
  for (size_t i = 0; i < count && i < 6; i++) {
    all[i] = keys[i];
    held[i] = values[i];
  }
  all[count] = "Length";
  held[count] = integer_object(b, (int64_t)size);
  all[count + 1] = "Filter";
  held[count + 1] = is(mode, mode_length, "filtered") && filter
      ? name_object(b, filter, filter_length)
      : NULL;
  dictionary = dictionary_of(b, all, held, count + 2);
  if (b->result == GPDF_OK) {
    b->result = gpdf_object_new_stream(
        b->r->arena, dictionary, data, size, &out);
  }
  return out;
}

/* An object added to the document, as a reference to it. */
static const GPDF_Object * added(Building * b, const GPDF_Object * object) {
  GPDF_Ref ref = {0, 0};
  const GPDF_Object * out = NULL;
  if (b->result == GPDF_OK && object) {
    b->result = gpdf_doc_add(b->r->doc, object, &ref);
  }
  if (b->result == GPDF_OK && object) {
    b->result = gpdf_object_new_reference(b->r->arena, ref, &out);
  }
  return out;
}

/* A file attachment's `/FS`, or a sound's `/Sound`. */
static void data_in(Building * b, const GMARK_Tree_Node * node,
    const GMARK_Tree_Node * data, const char * subtype) {
  const char * s = NULL;
  size_t length = 0;

  if (!strcmp(subtype, "Sound")) {
    static const char * const KEYS[] = {"R", "B", "C", "E"};
    static const char * const NAMES[] = {"rate", "bits", "channels"};
    const GPDF_Object * values[4] = {0};
    for (int i = 0; i < 3; i++) {
      if (get(node, NAMES[i], &s, &length)) {
        values[i] = number_object(b, s, length);
      }
    }
    if (get(node, "encoding", &s, &length)) {
      values[3] = is(s, length, "signed") ? name_object(b, "Signed", 6)
          : is(s, length, "mulaw")        ? name_object(b, "muLaw", 5)
          : is(s, length, "alaw")         ? name_object(b, "ALaw", 4)
                                          : name_object(b, "Raw", 3);
    }
    b->bad |= !values[0];
    if (!b->bad) {
      put(b, "Sound", added(b, stream_of(b, data, KEYS, values, 4)));
    }
  } else if (!strcmp(subtype, "FileAttachment")) {
    static const char * const PARAMS[] = {"CreationDate", "ModDate"};
    static const char * const NAMES[] = {"creation", "modification"};
    static const char * const FILE_KEYS[] = {"Type", "Subtype", "Params"};
    static const char * const SPEC[] = {"Type", "F", "UF", "EF"};
    static const char * const EF[] = {"F"};
    const GPDF_Object * params[2] = {0};
    const GPDF_Object * file[3] = {0};
    const GPDF_Object * spec[4] = {0};
    const GPDF_Object * stream;
    for (int i = 0; i < 2; i++) {
      if (get(node, NAMES[i], &s, &length)) {
        params[i] = text_object(b, s, length);
      }
    }
    file[0] = name_object(b, "EmbeddedFile", 12);
    if (get(node, "mimetype", &s, &length)) {
      file[1] = name_object(b, s, length);
    }
    file[2] = dictionary_of(b, PARAMS, params, 2);
    if (b->bad) {
      return;
    }
    stream = added(b, stream_of(b, data, FILE_KEYS, file, 3));
    spec[0] = name_object(b, "Filespec", 8);
    if (get(node, "file", &s, &length)) {
      spec[1] = text_object(b, s, length);
      spec[2] = spec[1];
    }
    spec[3] = dictionary_of(b, EF, &stream, 1);
    put(b, "FS", added(b, dictionary_of(b, SPEC, spec, 4)));
  }
}

static void children_in(Building * b, const GMARK_Tree_Node * node,
    const char * subtype, const GMARK_Tree_Node ** popup) {
  for (const GMARK_Tree_Node * at = gmark_tree_node_first_child(node);
      at && b->result == GPDF_OK; at = gmark_tree_node_next_sibling(at)) {
    const char * s;
    size_t length = 0;
    size_t count = 0;
    for (size_t i = 0; i < COUNT_OF(CHILDREN); i++) {
      if (named(at, CHILDREN[i].xml)) {
        s = content(b, at, &length);
        put(b, CHILDREN[i].key, text_object(b, s, length));
      }
    }
    if (named(at, "vertices")) {
      const GPDF_Object * array;
      s = content(b, at, &length);
      array = numbers_object(b, s, length, &count);
      b->bad |= count % 2 != 0;
      put(b, "Vertices", array);
    } else if (named(at, "inklist")) {
      const GPDF_Object ** strokes = NULL;
      const GPDF_Object * array = NULL;
      size_t n = 0;
      size_t i = 0;
      for (const GMARK_Tree_Node * g = gmark_tree_node_first_child(at); g;
          g = gmark_tree_node_next_sibling(g)) {
        n += named(g, "gesture");
      }
      strokes = gpdf_arena_alloc(b->r->arena, (n + 1) * sizeof *strokes);
      if (!strokes) {
        b->result = GPDF_ERR_OOM;
        return;
      }
      for (const GMARK_Tree_Node * g = gmark_tree_node_first_child(at); g;
          g = gmark_tree_node_next_sibling(g)) {
        if (named(g, "gesture")) {
          s = content(b, g, &length);
          strokes[i++] = numbers_object(b, s, length, &count);
          b->bad |= count % 2 != 0;
        }
      }
      if (b->result == GPDF_OK && !b->bad && n) {
        b->result = gpdf_object_new_array(b->r->arena, strokes, n, &array);
      }
      put(b, "InkList", array);
    } else if (named(at, "contents-richtext")) {
      const GMARK_Tree_Node * body = gmark_tree_node_first_child(at);
      size_t size = 0;
      char * made;
      while (body && !gmark_tree_element_local_name(body)) {
        body = gmark_tree_node_next_sibling(body);
      }
      made = body ? element_alone(b->r->doc->allocator, body, &size) : NULL;
      if (made) {
        size_t head = strlen(RICH_HEAD);
        char * joined = gpdf_arena_alloc(b->r->arena, head + size + 1);
        if (joined) {
          memcpy(joined, RICH_HEAD, head);
          memcpy(joined + head, made, size);
          put(b, "RC", text_object(b, joined, head + size));
        } else {
          b->result = GPDF_ERR_OOM;
        }
        free_written(b->r->doc->allocator, made);
      }
    } else if (named(at, "data")) {
      data_in(b, node, at, subtype);
    } else if (named(at, "popup")) {
      *popup = at;
    }
  }
}

/* The page an element is for; `fallback` where it states none. */
static bool page_in(Reader * r, const GMARK_Tree_Node * node, size_t fallback,
    size_t * out) {
  const char * s = NULL;
  size_t length = 0;
  size_t page = 0;

  if (!get(node, "page", &s, &length)) {
    *out = fallback;
    return fallback != NONE;
  }
  for (size_t i = 0; i < length; i++) {
    if (s[i] < '0' || s[i] > '9' || page > r->pages) {
      return false;
    }
    page = page * 10 + (size_t)(s[i] - '0');
  }
  *out = page;
  return length > 0;
}

static bool has(const Building * b, const char * key) {
  for (size_t i = 0; i < b->count; i++) {
    if (!strcmp(b->keys[i], key)) {
      return true;
    }
  }
  return false;
}

/* One element as an incoming annotation; `parent` for a popup. */
static GPDF_Result element_in(Reader * r, const GMARK_Tree_Node * node,
    const char * subtype, const char * required, size_t parent) {
  Building b = {0};
  const GMARK_Tree_Node * popup = NULL;
  const GPDF_Object * dictionary;
  const char * s = NULL;
  size_t length = 0;
  size_t page = 0;
  Incoming * item = NULL;
  size_t index;

  b.r = r;
  if (!page_in(r, node, parent == NONE ? NONE : r->items[parent].page,
          &page)) {
    r->report->refused++;
    return GPDF_OK;
  }
  if (page >= r->pages) {
    r->report->no_page++;
    return GPDF_OK;
  }
  put(&b, "Subtype", name_object(&b, subtype, strlen(subtype)));
  common_in(&b, node);
  special_in(&b, node);
  children_in(&b, node, subtype, &popup);
  if (b.result == GPDF_OK &&
      (b.bad || !has(&b, "Rect") || (required && !has(&b, required)))) {
    r->report->refused++;
    return GPDF_OK;
  }
  dictionary = dictionary_of(&b, b.keys, b.values, b.count);
  if (b.result != GPDF_OK) {
    return b.result;
  }
  b.result = incoming(r, &item);
  if (b.result != GPDF_OK) {
    return b.result;
  }
  index = r->count - 1;
  item->page = page;
  item->dictionary = dictionary;
  item->parent = parent;
  if (parent != NONE) {
    r->items[parent].popup = index;
  }
  b.result = utf8_of(r, gpdf_dictionary_find(dictionary, "NM"), &item->name);
  if (b.result == GPDF_OK && get(node, "inreplyto", &s, &length)) {
    char * kept = gpdf_arena_alloc(r->arena, length + 1);
    static const char * const KEY = "RT";
    const GPDF_Object * type;
    if (!kept) {
      return GPDF_ERR_OOM;
    }
    memcpy(kept, s, length);
    kept[length] = '\0';
    item->reply_to = kept;
    if (get(node, "replyType", &s, &length) && is(s, length, "group")) {
      type = name_object(&b, "Group", 5);
      if (b.result == GPDF_OK) {
        b.result = gpdf_dictionary_with(r->doc, r->arena, item->dictionary,
            &KEY, &type, 1, &item->dictionary);
      }
    }
  }
  if (b.result == GPDF_OK && popup) {
    return element_in(r, popup, "Popup", NULL, index);
  }
  return b.result;
}

static GPDF_Result read_xfdf(Reader * r, const void * data, size_t length) {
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
    if (!named(at, "annots")) {
      continue;
    }
    for (const GMARK_Tree_Node * one = gmark_tree_node_first_child(at);
        result == GPDF_OK && one; one = gmark_tree_node_next_sibling(one)) {
      size_t k = 0;
      if (!gmark_tree_element_local_name(one)) {
        continue;
      }
      while (k < COUNT_OF(ELEMENTS) && !named(one, ELEMENTS[k].xml)) {
        k++;
      }
      if (k == COUNT_OF(ELEMENTS)) {
        r->report->refused++;
      } else {
        result = element_in(
            r, one, ELEMENTS[k].subtype, ELEMENTS[k].required, NONE);
      }
    }
  }
  if (result == GPDF_OK) {
    result = place(r);
  }
  gmark_tree_document_free(xml);
  return result;
}

GPDF_Result gpdf_doc_annotation_import(GPDF_Doc * doc, const void * data,
    size_t length, GPDF_AnnotationImport * report) {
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
  result = gpdf_doc_page_count(doc, &r.pages);
  if (result == GPDF_OK) {
    result = gpdf_arena_create(doc->allocator, &r.arena);
  }
  if (result != GPDF_OK) {
    return result;
  }
  at = gpdf_fdf_start(in, length);
  if (length - at >= 5 && !memcmp(in + at, "%FDF-", 5)) {
    result = read_fdf(&r, in, length);
  } else if (at < length && in[at] == '<') {
    result = read_xfdf(&r, data, length);
  } else {
    result = GPDF_ERR_FORMAT;
  }
  doc->allocator->free_fn(doc->allocator->ctx, r.items);
  gpdf_arena_destroy(r.arena);
  return result;
}
