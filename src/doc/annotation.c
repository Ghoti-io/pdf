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
 * The annotations of a page (12.5).
 */

#include "../object/internal.h"
#include "assemble.h"
#include "date.h"
#include "doc.h"
#include "fdf.h"

#include <ghoti.io/pdf/annotation.h>
#include <ghoti.io/pdf/edit.h>

#include <string.h>

#define TYPE(object) gpdf_object_type(object)

/* Each type's subtype, and the members it has beyond the common ones. */
#define QUADS GPDF_ANNOT_SET_QUADS
#define ENDINGS GPDF_ANNOT_SET_LINE_ENDINGS
#define TEXT_LOOK                                                             \
  (GPDF_ANNOT_SET_DEFAULT_APPEARANCE | GPDF_ANNOT_SET_QUADDING)

static const struct Kind {
  const char * name;
  uint32_t own;      /* Members of its own. */
  uint32_t required; /* Without which it is not made. */
  bool made;
} KINDS[GPDF_ANNOT_TYPE_COUNT] = {
    [GPDF_ANNOT_UNKNOWN] = {"", 0, 0, false},
    [GPDF_ANNOT_TEXT] = {"Text", GPDF_ANNOT_SET_OPEN, 0, true},
    [GPDF_ANNOT_LINK] = {"Link",
        GPDF_ANNOT_SET_DESTINATION | GPDF_ANNOT_SET_URI | QUADS, 0, true},
    [GPDF_ANNOT_FREE_TEXT] = {"FreeText", TEXT_LOOK,
        GPDF_ANNOT_SET_DEFAULT_APPEARANCE, true},
    [GPDF_ANNOT_LINE] = {"Line", GPDF_ANNOT_SET_LINE | ENDINGS,
        GPDF_ANNOT_SET_LINE, true},
    [GPDF_ANNOT_SQUARE] = {"Square", 0, 0, true},
    [GPDF_ANNOT_CIRCLE] = {"Circle", 0, 0, true},
    [GPDF_ANNOT_POLYGON] = {"Polygon", GPDF_ANNOT_SET_VERTICES,
        GPDF_ANNOT_SET_VERTICES, true},
    [GPDF_ANNOT_POLYLINE] = {"PolyLine", GPDF_ANNOT_SET_VERTICES | ENDINGS,
        GPDF_ANNOT_SET_VERTICES, true},
    [GPDF_ANNOT_HIGHLIGHT] = {"Highlight", QUADS, QUADS, true},
    [GPDF_ANNOT_UNDERLINE] = {"Underline", QUADS, QUADS, true},
    [GPDF_ANNOT_SQUIGGLY] = {"Squiggly", QUADS, QUADS, true},
    [GPDF_ANNOT_STRIKE_OUT] = {"StrikeOut", QUADS, QUADS, true},
    [GPDF_ANNOT_STAMP] = {"Stamp", 0, 0, true},
    [GPDF_ANNOT_CARET] = {"Caret", 0, 0, true},
    [GPDF_ANNOT_INK] = {"Ink", GPDF_ANNOT_SET_INK, GPDF_ANNOT_SET_INK, true},
    [GPDF_ANNOT_POPUP] = {"Popup",
        GPDF_ANNOT_SET_PARENT | GPDF_ANNOT_SET_OPEN, GPDF_ANNOT_SET_PARENT,
        true},
    [GPDF_ANNOT_FILE_ATTACHMENT] = {"FileAttachment", GPDF_ANNOT_SET_FILE,
        GPDF_ANNOT_SET_FILE, true},
    [GPDF_ANNOT_SOUND] = {"Sound", 0, 0, false},
    [GPDF_ANNOT_MOVIE] = {"Movie", 0, 0, false},
    [GPDF_ANNOT_WIDGET] = {"Widget", 0, 0, false},
    [GPDF_ANNOT_SCREEN] = {"Screen", 0, 0, false},
    [GPDF_ANNOT_PRINTER_MARK] = {"PrinterMark", 0, 0, false},
    [GPDF_ANNOT_TRAP_NET] = {"TrapNet", 0, 0, false},
    [GPDF_ANNOT_WATERMARK] = {"Watermark", 0, 0, false},
    [GPDF_ANNOT_3D] = {"3D", 0, 0, false},
    [GPDF_ANNOT_REDACT] = {"Redact", QUADS | TEXT_LOOK, 0, true},
    [GPDF_ANNOT_PROJECTION] = {"Projection", 0, 0, false},
    [GPDF_ANNOT_RICH_MEDIA] = {"RichMedia", 0, 0, false},
};

#define COMMON                                                                \
  (GPDF_ANNOT_SET_RECT | GPDF_ANNOT_SET_FLAGS | GPDF_ANNOT_SET_CONTENTS |     \
      GPDF_ANNOT_SET_NAME | GPDF_ANNOT_SET_TITLE | GPDF_ANNOT_SET_SUBJECT |   \
      GPDF_ANNOT_SET_MODIFIED | GPDF_ANNOT_SET_CREATED |                      \
      GPDF_ANNOT_SET_ICON | GPDF_ANNOT_SET_COLOR |                            \
      GPDF_ANNOT_SET_INTERIOR_COLOR | GPDF_ANNOT_SET_BORDER |                 \
      GPDF_ANNOT_SET_OPACITY | GPDF_ANNOT_SET_REPLY |                         \
      GPDF_ANNOT_SET_APPEARANCE)

/* What a new appearance is needed for. */
#define SEEN                                                                  \
  (GPDF_ANNOT_SET_ICON | GPDF_ANNOT_SET_COLOR |                               \
      GPDF_ANNOT_SET_INTERIOR_COLOR | GPDF_ANNOT_SET_BORDER |                 \
      GPDF_ANNOT_SET_OPACITY | GPDF_ANNOT_SET_QUADS |                         \
      GPDF_ANNOT_SET_VERTICES | GPDF_ANNOT_SET_LINE |                         \
      GPDF_ANNOT_SET_LINE_ENDINGS | GPDF_ANNOT_SET_INK |                      \
      GPDF_ANNOT_SET_DEFAULT_APPEARANCE | GPDF_ANNOT_SET_QUADDING)

/* ---- Reading ----------------------------------------------------------- */

static void * room(GPDF_Doc * doc, size_t count, size_t size) {
  size_t bytes = (count ? count : 1) * size;
  void * made = gpdf_arena_alloc(doc->features->arena, bytes);
  if (made) {
    memset(made, 0, bytes);
  }
  return made;
}

static GPDF_Result keep(
    GPDF_Doc * doc, const void * text, size_t length, const char ** out) {
  char * kept = room(doc, length + 1, 1);
  if (!kept) {
    return GPDF_ERR_OOM;
  }
  if (length) {
    memcpy(kept, text, length);
  }
  *out = kept;
  return GPDF_OK;
}

static GPDF_Result text_of(GPDF_Doc * doc, const GPDF_Object * dictionary,
    const char * key, const char ** out) {
  const GPDF_Object * value = NULL;
  size_t length = 0;
  GPDF_Result result = gpdf_doc_entry_of(doc, dictionary, key, &value);

  *out = NULL;
  return result == GPDF_OK && TYPE(value) == GPDF_OBJECT_STRING
      ? gpdf_doc_text(doc, value, out, &length)
      : result;
}

static GPDF_Result date_of(GPDF_Doc * doc, const GPDF_Object * dictionary,
    const char * key, const char ** out) {
  gpdf_Date date;
  char written[GPDF_DATE_BYTES];
  GPDF_Result result = text_of(doc, dictionary, key, out);

  if (result == GPDF_OK && *out &&
      gpdf_date_from_pdf(*out, strlen(*out), &date)) {
    gpdf_date_to_xmp(&date, written);
    result = keep(doc, written, strlen(written), out);
  }
  return result;
}

static GPDF_Result name_value(
    GPDF_Doc * doc, const GPDF_Object * value, const char ** out) {
  const uint8_t * bytes = NULL;
  size_t length = 0;
  return gpdf_object_name(value, &bytes, &length) == GPDF_OK
      ? keep(doc, bytes, length, out)
      : GPDF_OK;
}

static GPDF_Result name_of(GPDF_Doc * doc, const GPDF_Object * dictionary,
    const char * key, const char ** out) {
  const GPDF_Object * value = NULL;
  GPDF_Result result = gpdf_doc_entry_of(doc, dictionary, key, &value);

  *out = NULL;
  return result == GPDF_OK ? name_value(doc, value, out) : result;
}

/* A number entry, left alone where it is none. */
static GPDF_Result number_of(GPDF_Doc * doc, const GPDF_Object * dictionary,
    const char * key, double * out) {
  const GPDF_Object * value = NULL;
  double number = 0;
  GPDF_Result result = gpdf_doc_entry_of(doc, dictionary, key, &value);

  if (result == GPDF_OK && gpdf_object_number(value, &number) == GPDF_OK) {
    *out = number;
  }
  return result;
}

/* The numbers of an array; what is none among them is 0. */
static GPDF_Result numbers(GPDF_Doc * doc, const GPDF_Object * array,
    const double ** out, size_t * count) {
  size_t n = TYPE(array) == GPDF_OBJECT_ARRAY ? gpdf_array_count(array) : 0;
  double * made;
  GPDF_Result result = GPDF_OK;

  *out = NULL;
  *count = 0;
  if (!n) {
    return GPDF_OK;
  }
  made = room(doc, n, sizeof *made);
  if (!made) {
    return GPDF_ERR_OOM;
  }
  for (size_t i = 0; result == GPDF_OK && i < n; i++) {
    const GPDF_Object * value = NULL;
    result = gpdf_doc_item(doc, array, i, &value);
    if (result == GPDF_OK) {
      (void)gpdf_object_number(value, &made[i]);
    }
  }
  *out = made;
  *count = n;
  return result;
}

static GPDF_Result numbers_of(GPDF_Doc * doc, const GPDF_Object * dictionary,
    const char * key, const double ** out, size_t * count) {
  const GPDF_Object * array = NULL;
  GPDF_Result result = gpdf_doc_entry_of(doc, dictionary, key, &array);
  return result == GPDF_OK ? numbers(doc, array, out, count) : result;
}

static GPDF_Result color_of(GPDF_Doc * doc, const GPDF_Object * dictionary,
    const char * key, GPDF_AnnotationColor * out) {
  const double * values = NULL;
  size_t count = 0;
  GPDF_Result result = numbers_of(doc, dictionary, key, &values, &count);

  if (result == GPDF_OK && (count == 1 || count == 3 || count == 4)) {
    out->count = (unsigned)count;
    memcpy(out->value, values, count * sizeof *values);
  }
  return result;
}

static GPDF_Result border_of(
    GPDF_Doc * doc, const GPDF_Object * dictionary, GPDF_Annotation * out) {
  const GPDF_Object * style = NULL;
  const GPDF_Object * border = NULL;
  const char * name = NULL;
  GPDF_Result result = gpdf_doc_entry_of(doc, dictionary, "BS", &style);

  out->border_width = 1;
  out->border_style = 'S';
  if (result == GPDF_OK && TYPE(style) == GPDF_OBJECT_DICTIONARY) {
    result = number_of(doc, style, "W", &out->border_width);
    if (result == GPDF_OK) {
      result = name_of(doc, style, "S", &name);
    }
    if (result == GPDF_OK && name && name[0] && !name[1] &&
        strchr("SDBIU", name[0])) {
      out->border_style = name[0];
    }
    return result;
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, dictionary, "Border", &border);
  }
  if (result == GPDF_OK && gpdf_array_count(border) >= 3) {
    const GPDF_Object * width = NULL;
    result = gpdf_doc_item(doc, border, 2, &width);
    if (result == GPDF_OK) {
      (void)gpdf_object_number(width, &out->border_width);
    }
    if (result == GPDF_OK && gpdf_array_count(border) > 3) {
      out->border_style = 'D';
    }
  }
  return result;
}

static GPDF_Result ink_of(
    GPDF_Doc * doc, const GPDF_Object * dictionary, GPDF_Annotation * out) {
  const GPDF_Object * list = NULL;
  GPDF_AnnotationStroke * strokes;
  size_t count;
  GPDF_Result result = gpdf_doc_entry_of(doc, dictionary, "InkList", &list);

  count = TYPE(list) == GPDF_OBJECT_ARRAY ? gpdf_array_count(list) : 0;
  if (result != GPDF_OK || !count) {
    return result;
  }
  strokes = room(doc, count, sizeof *strokes);
  if (!strokes) {
    return GPDF_ERR_OOM;
  }
  for (size_t i = 0; result == GPDF_OK && i < count; i++) {
    const GPDF_Object * stroke = NULL;
    result = gpdf_doc_item(doc, list, i, &stroke);
    if (result == GPDF_OK) {
      result = numbers(doc, stroke, &strokes[i].points, &strokes[i].count);
    }
  }
  out->ink = strokes;
  out->ink_count = count;
  return result;
}

static GPDF_Result link_of(
    GPDF_Doc * doc, const GPDF_Object * dictionary, GPDF_Annotation * out) {
  const GPDF_Object * value = gpdf_dictionary_find(dictionary, "Dest");
  const GPDF_Object * action = NULL;
  const GPDF_Object * type = NULL;
  const GPDF_Object * uri = NULL;
  GPDF_Result result = GPDF_OK;

  if (value) {
    result = gpdf_doc_destination(doc, value, &out->destination);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, dictionary, "A", &action);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, action, "S", &type);
  }
  if (result == GPDF_OK) {
    result = name_value(doc, type, &out->action);
  }
  if (result != GPDF_OK || !out->action) {
    return result;
  }
  if (!strcmp(out->action, "GoTo") && !value) {
    value = gpdf_dictionary_find(action, "D");
    if (value) {
      result = gpdf_doc_destination(doc, value, &out->destination);
    }
  } else if (!strcmp(out->action, "URI")) {
    result = gpdf_doc_entry_of(doc, action, "URI", &uri);
    if (result == GPDF_OK) {
      const uint8_t * bytes = NULL;
      size_t length = 0;
      if (gpdf_object_string(uri, &bytes, &length) == GPDF_OK) {
        const char * kept = NULL;
        result = keep(doc, bytes, length, &kept);
        out->uri = (const uint8_t *)kept;
        out->uri_length = length;
      }
    }
  }
  return result;
}

static GPDF_Result endings_of(
    GPDF_Doc * doc, const GPDF_Object * dictionary, GPDF_Annotation * out) {
  const GPDF_Object * value = NULL;
  GPDF_Result result = gpdf_doc_entry_of(doc, dictionary, "LE", &value);

  if (result == GPDF_OK && TYPE(value) == GPDF_OBJECT_ARRAY) {
    for (size_t i = 0; result == GPDF_OK && i < 2; i++) {
      const GPDF_Object * item = NULL;
      if (i < gpdf_array_count(value)) {
        result = gpdf_doc_item(doc, value, i, &item);
        if (result == GPDF_OK) {
          result = name_value(doc, item, &out->line_endings[i]);
        }
      }
    }
  } else if (result == GPDF_OK) {
    /* A free text's is one name, for the end of its callout. */
    result = name_value(doc, value, &out->line_endings[0]);
  }
  return result;
}

static GPDF_Result file_of(
    GPDF_Doc * doc, const GPDF_Object * dictionary, GPDF_Annotation * out) {
  const GPDF_Object * spec = NULL;
  size_t length = 0;
  GPDF_Result result = gpdf_doc_entry_of(doc, dictionary, "FS", &spec);

  if (result != GPDF_OK) {
    return result;
  }
  if (TYPE(spec) == GPDF_OBJECT_STRING) {
    return gpdf_doc_text(doc, spec, &out->file_name, &length);
  }
  result = text_of(doc, spec, "UF", &out->file_name);
  if (result == GPDF_OK && !out->file_name) {
    result = text_of(doc, spec, "F", &out->file_name);
  }
  return result;
}

static void reference_of(
    const GPDF_Object * dictionary, const char * key, GPDF_Ref * out) {
  (void)gpdf_object_reference(gpdf_dictionary_find(dictionary, key), out);
}

/* What one annotation says. */
static GPDF_Result read_one(GPDF_Doc * doc, const GPDF_Object * written,
    GPDF_Annotation * out) {
  const GPDF_Object * d = NULL;
  const GPDF_Object * value = NULL;
  const double * values = NULL;
  size_t count = 0;
  double number = 0;
  GPDF_Result result = gpdf_doc_reach(doc, written, &d);

  memset(out, 0, sizeof *out);
  out->opacity = 1;
  (void)gpdf_object_reference(written, &out->ref);
  if (result != GPDF_OK) {
    return result;
  }
  out->dictionary = d;
  result = name_of(doc, d, "Subtype", &out->subtype);
  for (int t = 1; out->subtype && t < GPDF_ANNOT_TYPE_COUNT; t++) {
    if (!strcmp(out->subtype, KINDS[t].name)) {
      out->type = (GPDF_AnnotationType)t;
    }
  }
  if (result == GPDF_OK) {
    result = numbers_of(doc, d, "Rect", &values, &count);
  }
  if (result == GPDF_OK && count == 4) {
    out->rect.left = values[0] < values[2] ? values[0] : values[2];
    out->rect.right = values[0] < values[2] ? values[2] : values[0];
    out->rect.bottom = values[1] < values[3] ? values[1] : values[3];
    out->rect.top = values[1] < values[3] ? values[3] : values[1];
  }
  if (result == GPDF_OK) {
    result = number_of(doc, d, "F", &number);
    out->flags = number >= 0 && number <= (double)UINT32_MAX
        ? (uint32_t)number
        : 0;
  }
  if (result == GPDF_OK) {
    result = text_of(doc, d, "Contents", &out->contents);
  }
  if (result == GPDF_OK) {
    result = text_of(doc, d, "NM", &out->name);
  }
  if (result == GPDF_OK) {
    result = text_of(doc, d, "T", &out->title);
  }
  if (result == GPDF_OK) {
    result = text_of(doc, d, "Subj", &out->subject);
  }
  if (result == GPDF_OK) {
    result = date_of(doc, d, "M", &out->modified);
  }
  if (result == GPDF_OK) {
    result = date_of(doc, d, "CreationDate", &out->created);
  }
  if (result == GPDF_OK) {
    result = name_of(doc, d, "Name", &out->icon);
  }
  if (result == GPDF_OK) {
    result = color_of(doc, d, "C", &out->color);
  }
  if (result == GPDF_OK) {
    result = color_of(doc, d, "IC", &out->interior_color);
  }
  if (result == GPDF_OK) {
    result = border_of(doc, d, out);
  }
  if (result == GPDF_OK) {
    result = number_of(doc, d, "CA", &out->opacity);
  }
  reference_of(d, "IRT", &out->in_reply_to);
  reference_of(d, "Popup", &out->popup);
  reference_of(d, "Parent", &out->parent);
  if (result == GPDF_OK) {
    result = name_of(doc, d, "RT", &out->reply_type);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, d, "Open", &value);
  }
  if (result == GPDF_OK) {
    (void)gpdf_object_boolean(value, &out->open);
    result = gpdf_doc_entry_of(doc, d, "AP", &value);
  }
  if (result == GPDF_OK) {
    out->has_appearance = gpdf_dictionary_find(value, "N") != NULL;
    result = name_of(doc, d, "AS", &out->appearance_state);
  }
  if (result == GPDF_OK) {
    result = numbers_of(doc, d, "QuadPoints", &out->quads, &out->quad_count);
  }
  if (result == GPDF_OK) {
    result =
        numbers_of(doc, d, "Vertices", &out->vertices, &out->vertex_count);
  }
  if (result == GPDF_OK) {
    result = numbers_of(doc, d, "L", &values, &count);
  }
  if (result == GPDF_OK && count == 4) {
    out->has_line = true;
    memcpy(out->line, values, sizeof out->line);
  }
  if (result == GPDF_OK) {
    result = endings_of(doc, d, out);
  }
  if (result == GPDF_OK) {
    result = ink_of(doc, d, out);
  }
  out->destination.page = GPDF_NO_PAGE;
  if (result == GPDF_OK) {
    result = link_of(doc, d, out);
  }
  if (result == GPDF_OK) {
    result = text_of(doc, d, "DA", &out->default_appearance);
  }
  if (result == GPDF_OK) {
    number = 0;
    result = number_of(doc, d, "Q", &number);
    out->quadding = number >= 0 && number <= 2 ? (int)number : 0;
  }
  if (result == GPDF_OK && out->type == GPDF_ANNOT_FILE_ATTACHMENT) {
    result = file_of(doc, d, out);
  }
  return result;
}

/* The `/Annots` array of a page, followed. */
static GPDF_Result list_of(GPDF_Doc * doc, size_t page,
    gpdf_PageEntry * entry, const GPDF_Object ** list) {
  gpdf_Features * f = NULL;
  GPDF_Result result = gpdf_doc_check_open(doc);

  if (result == GPDF_OK) {
    result = gpdf_doc_page_tree(doc, &f);
  }
  if (result == GPDF_OK && page >= f->page_count) {
    result = GPDF_ERR_INVALID;
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_page_entry(doc, f, page, entry);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, entry->dictionary, "Annots", list);
  }
  return result;
}

GPDF_Result gpdf_doc_annotation_count(
    GPDF_Doc * doc, size_t page, size_t * out) {
  gpdf_PageEntry entry;
  const GPDF_Object * list = NULL;
  GPDF_Result result;

  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  result = list_of(doc, page, &entry, &list);
  if (result == GPDF_OK) {
    *out = TYPE(list) == GPDF_OBJECT_ARRAY ? gpdf_array_count(list) : 0;
  }
  return result;
}

GPDF_Result gpdf_doc_annotation(
    GPDF_Doc * doc, size_t page, size_t index, GPDF_Annotation * out) {
  gpdf_PageEntry entry;
  const GPDF_Object * list = NULL;
  gpdf_Features * f;
  GPDF_Result result;
  size_t count;

  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  result = list_of(doc, page, &entry, &list);
  if (result != GPDF_OK) {
    return result;
  }
  count = TYPE(list) == GPDF_OBJECT_ARRAY ? gpdf_array_count(list) : 0;
  if (index >= count) {
    return GPDF_ERR_INVALID;
  }
  /* One page's are remembered, so that asking again takes no more memory. */
  f = doc->features;
  if (!f->annotations || f->annotation_page != page) {
    GPDF_Annotation ** read = room(doc, count, sizeof *read);
    if (!read) {
      return GPDF_ERR_OOM;
    }
    f->annotations = read;
    f->annotation_page = page;
  }
  if (!f->annotations[index]) {
    GPDF_Annotation * made = room(doc, 1, sizeof *made);
    if (!made) {
      return GPDF_ERR_OOM;
    }
    result = read_one(doc, gpdf_array_get(list, index), made);
    if (result != GPDF_OK) {
      return result;
    }
    f->annotations[index] = made;
  }
  *out = *f->annotations[index];
  return GPDF_OK;
}

/* ---- Writing ----------------------------------------------------------- */

#define ENTRIES 40

typedef struct Change {
  GPDF_Doc * doc;
  GPDF_Arena * arena;
  const char * keys[ENTRIES];
  const GPDF_Object * values[ENTRIES];
  size_t count;
  GPDF_Result result; /* The first failure. */
} Change;

/* Set a key, or with NULL remove it. */
static void put(Change * c, const char * key, const GPDF_Object * value) {
  if (c->result == GPDF_OK) {
    c->keys[c->count] = key;
    c->values[c->count++] = value;
  }
}

static void failed(Change * c, GPDF_Result result) {
  if (c->result == GPDF_OK) {
    c->result = result;
  }
}

static const GPDF_Object * name_object(Change * c, const char * name) {
  const GPDF_Object * made = NULL;
  failed(c, gpdf_object_new_name(c->arena, name, strlen(name), &made));
  return made;
}

static const GPDF_Object * reference_object(Change * c, GPDF_Ref ref) {
  const GPDF_Object * made = NULL;
  failed(c, gpdf_object_new_reference(c->arena, ref, &made));
  return made;
}

static const GPDF_Object * real_object(Change * c, double value) {
  const GPDF_Object * made = NULL;
  if (!(value - value == 0.0)) { /* An infinity or a NaN. */
    failed(c, GPDF_ERR_INVALID);
  } else if (value > -1e15 && value < 1e15 &&
      value == (double)(int64_t)value) {
    failed(c, gpdf_object_new_integer(c->arena, (int64_t)value, &made));
  } else {
    failed(c, gpdf_object_new_real(c->arena, value, &made));
  }
  return made;
}

static const GPDF_Object * array_object(
    Change * c, const GPDF_Object * const * items, size_t count) {
  const GPDF_Object * made = NULL;
  failed(c, gpdf_object_new_array(c->arena, items, count, &made));
  return made;
}

static const GPDF_Object * numbers_object(
    Change * c, const double * values, size_t count) {
  const GPDF_Object ** items;
  const GPDF_Object * made = NULL;

  if (count && !values) {
    failed(c, GPDF_ERR_INVALID);
    return NULL;
  }
  items = gpdf_arena_alloc(c->arena, (count ? count : 1) * sizeof *items);
  if (!items) {
    failed(c, GPDF_ERR_OOM);
    return NULL;
  }
  for (size_t i = 0; c->result == GPDF_OK && i < count; i++) {
    items[i] = real_object(c, values[i]);
  }
  if (c->result == GPDF_OK) {
    made = array_object(c, items, count);
  }
  return made;
}

static const GPDF_Object * dictionary_object(Change * c,
    const char * const * keys, const GPDF_Object * const * values,
    size_t count) {
  const GPDF_Object * made = NULL;
  if (c->result == GPDF_OK) {
    failed(c, gpdf_dictionary_with(
        c->doc, c->arena, NULL, keys, values, count, &made));
  }
  return made;
}

static void put_text(Change * c, const char * key, const char * text) {
  const GPDF_Object * made = NULL;
  if (text) {
    failed(c, gpdf_text_object(c->doc, c->arena, text, strlen(text), &made));
  }
  put(c, key, made);
}

static void put_date(Change * c, const char * key, const char * text) {
  gpdf_Date date;
  char written[GPDF_DATE_BYTES];
  if (!text) {
    put(c, key, NULL);
  } else if (!gpdf_date_from_xmp(text, strlen(text), &date)) {
    failed(c, GPDF_ERR_INVALID);
  } else {
    gpdf_date_to_pdf(&date, written);
    put_text(c, key, written);
  }
}

static void put_name(Change * c, const char * key, const char * name) {
  put(c, key, name && *name ? name_object(c, name) : NULL);
}

static void put_numbers(
    Change * c, const char * key, const double * values, size_t count) {
  put(c, key, count ? numbers_object(c, values, count) : NULL);
}

static void put_color(
    Change * c, const char * key, const GPDF_AnnotationColor * color) {
  if (color->count != 0 && color->count != 1 && color->count != 3 &&
      color->count != 4) {
    failed(c, GPDF_ERR_INVALID);
    return;
  }
  for (unsigned i = 0; i < color->count; i++) {
    if (!(color->value[i] >= 0 && color->value[i] <= 1)) {
      failed(c, GPDF_ERR_INVALID);
    }
  }
  /* An empty array is transparent, which is not the same as no entry. */
  put(c, key, numbers_object(c, color->value, color->count));
}

static void put_ink(Change * c, const GPDF_Annotation * a) {
  const GPDF_Object ** strokes;
  if (!a->ink_count) {
    put(c, "InkList", NULL);
    return;
  }
  if (!a->ink) {
    failed(c, GPDF_ERR_INVALID);
    return;
  }
  strokes = gpdf_arena_alloc(c->arena, a->ink_count * sizeof *strokes);
  if (!strokes) {
    failed(c, GPDF_ERR_OOM);
    return;
  }
  for (size_t i = 0; c->result == GPDF_OK && i < a->ink_count; i++) {
    if (a->ink[i].count % 2) {
      failed(c, GPDF_ERR_INVALID);
    }
    strokes[i] = numbers_object(c, a->ink[i].points, a->ink[i].count);
  }
  if (c->result == GPDF_OK) {
    put(c, "InkList", array_object(c, strokes, a->ink_count));
  }
}

/* A destination as an array naming the page. */
static void put_destination(Change * c, const GPDF_Destination * d) {
  static const struct {
    const char * name;
    unsigned count;
    unsigned sides[4];
  } FITS[GPDF_DESTINATION_KIND_COUNT] = {
      [GPDF_DESTINATION_XYZ] = {"XYZ", 3,
          {GPDF_DESTINATION_LEFT, GPDF_DESTINATION_TOP,
              GPDF_DESTINATION_ZOOM}},
      [GPDF_DESTINATION_FIT] = {"Fit", 0, {0}},
      [GPDF_DESTINATION_FITH] = {"FitH", 1, {GPDF_DESTINATION_TOP}},
      [GPDF_DESTINATION_FITV] = {"FitV", 1, {GPDF_DESTINATION_LEFT}},
      [GPDF_DESTINATION_FITR] = {"FitR", 4,
          {GPDF_DESTINATION_LEFT, GPDF_DESTINATION_BOTTOM,
              GPDF_DESTINATION_RIGHT, GPDF_DESTINATION_TOP}},
      [GPDF_DESTINATION_FITB] = {"FitB", 0, {0}},
      [GPDF_DESTINATION_FITBH] = {"FitBH", 1, {GPDF_DESTINATION_TOP}},
      [GPDF_DESTINATION_FITBV] = {"FitBV", 1, {GPDF_DESTINATION_LEFT}}};
  const GPDF_Object * items[6] = {0};
  gpdf_Features * f = NULL;
  gpdf_PageEntry page;
  size_t count = 2;

  if (d->kind == GPDF_DESTINATION_NONE) {
    put(c, "Dest", NULL);
    return;
  }
  if ((unsigned)d->kind >= GPDF_DESTINATION_KIND_COUNT) {
    failed(c, GPDF_ERR_INVALID);
    return;
  }
  failed(c, gpdf_doc_page_tree(c->doc, &f));
  if (c->result == GPDF_OK && d->page >= f->page_count) {
    failed(c, GPDF_ERR_INVALID);
  }
  if (c->result == GPDF_OK) {
    failed(c, gpdf_doc_page_entry(c->doc, f, d->page, &page));
  }
  if (c->result == GPDF_OK && !page.ref.number) {
    failed(c, GPDF_ERR_UNSUPPORTED);
  }
  if (c->result != GPDF_OK) {
    return;
  }
  items[0] = reference_object(c, page.ref);
  items[1] = name_object(c, FITS[d->kind].name);
  for (unsigned i = 0; i < FITS[d->kind].count; i++) {
    unsigned side = FITS[d->kind].sides[i];
    double value = side == GPDF_DESTINATION_LEFT ? d->left
        : side == GPDF_DESTINATION_BOTTOM        ? d->bottom
        : side == GPDF_DESTINATION_RIGHT         ? d->right
        : side == GPDF_DESTINATION_TOP           ? d->top
                                                 : d->zoom;
    if (d->given & side) {
      items[count] = real_object(c, value);
    } else {
      failed(c, gpdf_object_new_null(c->arena, &items[count]));
    }
    count++;
  }
  if (c->result == GPDF_OK) {
    put(c, "Dest", array_object(c, items, count));
  }
}

static void put_uri(Change * c, const uint8_t * uri, size_t length) {
  static const char * const KEYS[] = {"S", "URI"};
  const GPDF_Object * values[2] = {0};
  if (!length) {
    put(c, "A", NULL);
    return;
  }
  if (!uri) {
    failed(c, GPDF_ERR_INVALID);
    return;
  }
  values[0] = name_object(c, "URI");
  failed(c, gpdf_object_new_string(c->arena, uri, length, &values[1]));
  put(c, "A", dictionary_object(c, KEYS, values, 2));
}

static void put_appearance(Change * c, GPDF_Ref ref) {
  static const char * const KEYS[] = {"N"};
  const GPDF_Object * value;
  const GPDF_Object * form = NULL;
  if (!ref.number) {
    put(c, "AP", NULL);
    put(c, "AS", NULL);
    return;
  }
  if (c->result == GPDF_OK) {
    failed(c, gpdf_doc_resolve(c->doc, ref, &form));
  }
  if (c->result == GPDF_OK && TYPE(form) != GPDF_OBJECT_STREAM) {
    failed(c, GPDF_ERR_INVALID);
  }
  value = reference_object(c, ref);
  put(c, "AP", dictionary_object(c, KEYS, &value, 1));
  put(c, "AS", NULL);
}

/* The members asked for, as entries.  `had` is what is there now. */
static void entries(
    Change * c, const GPDF_Annotation * a, uint32_t fields) {
  if (fields & GPDF_ANNOT_SET_RECT) {
    const double values[4] = {
        a->rect.left, a->rect.bottom, a->rect.right, a->rect.top};
    if (!(a->rect.left <= a->rect.right && a->rect.bottom <= a->rect.top)) {
      failed(c, GPDF_ERR_INVALID);
    }
    put(c, "Rect", numbers_object(c, values, 4));
  }
  if (fields & GPDF_ANNOT_SET_FLAGS) {
    put(c, "F", real_object(c, a->flags));
  }
  if (fields & GPDF_ANNOT_SET_CONTENTS) {
    put_text(c, "Contents", a->contents);
    /* The rich text says the old thing. */
    put(c, "RC", NULL);
  }
  if (fields & GPDF_ANNOT_SET_NAME) {
    put_text(c, "NM", a->name);
  }
  if (fields & GPDF_ANNOT_SET_TITLE) {
    put_text(c, "T", a->title);
  }
  if (fields & GPDF_ANNOT_SET_SUBJECT) {
    put_text(c, "Subj", a->subject);
  }
  if (fields & GPDF_ANNOT_SET_MODIFIED) {
    put_date(c, "M", a->modified);
  }
  if (fields & GPDF_ANNOT_SET_CREATED) {
    put_date(c, "CreationDate", a->created);
  }
  if (fields & GPDF_ANNOT_SET_ICON) {
    put_name(c, "Name", a->icon);
  }
  if (fields & GPDF_ANNOT_SET_COLOR) {
    put_color(c, "C", &a->color);
  }
  if (fields & GPDF_ANNOT_SET_INTERIOR_COLOR) {
    put_color(c, "IC", &a->interior_color);
  }
  if (fields & GPDF_ANNOT_SET_BORDER) {
    static const char * const KEYS[] = {"W", "S"};
    const char style[2] = {a->border_style ? a->border_style : 'S', 0};
    const GPDF_Object * values[2];
    if (!(a->border_width >= 0) || !strchr("SDBIU", style[0])) {
      failed(c, GPDF_ERR_INVALID);
    }
    values[0] = real_object(c, a->border_width);
    values[1] = name_object(c, style);
    put(c, "BS", dictionary_object(c, KEYS, values, 2));
    put(c, "Border", NULL);
  }
  if (fields & GPDF_ANNOT_SET_OPACITY) {
    if (!(a->opacity >= 0 && a->opacity <= 1)) {
      failed(c, GPDF_ERR_INVALID);
    }
    put(c, "CA", real_object(c, a->opacity));
  }
  if (fields & GPDF_ANNOT_SET_REPLY) {
    put(c, "IRT",
        a->in_reply_to.number ? reference_object(c, a->in_reply_to) : NULL);
    put_name(c, "RT", a->in_reply_to.number ? a->reply_type : NULL);
  }
  if (fields & GPDF_ANNOT_SET_OPEN) {
    const GPDF_Object * value = NULL;
    failed(c, gpdf_object_new_boolean(c->arena, a->open, &value));
    put(c, "Open", value);
  }
  if (fields & GPDF_ANNOT_SET_QUADS) {
    if (a->quad_count % 8) {
      failed(c, GPDF_ERR_INVALID);
    }
    put_numbers(c, "QuadPoints", a->quads, a->quad_count);
  }
  if (fields & GPDF_ANNOT_SET_VERTICES) {
    if (a->vertex_count % 2) {
      failed(c, GPDF_ERR_INVALID);
    }
    put_numbers(c, "Vertices", a->vertices, a->vertex_count);
  }
  if (fields & GPDF_ANNOT_SET_LINE) {
    put_numbers(c, "L", a->line, 4);
  }
  if (fields & GPDF_ANNOT_SET_LINE_ENDINGS) {
    const GPDF_Object * items[2];
    if (!a->line_endings[0] && !a->line_endings[1]) {
      put(c, "LE", NULL);
    } else {
      for (int i = 0; i < 2; i++) {
        items[i] = name_object(
            c, a->line_endings[i] ? a->line_endings[i] : "None");
      }
      put(c, "LE", array_object(c, items, 2));
    }
  }
  if (fields & GPDF_ANNOT_SET_INK) {
    put_ink(c, a);
  }
  if (fields & GPDF_ANNOT_SET_DESTINATION) {
    put_destination(c, &a->destination);
    if (!(fields & GPDF_ANNOT_SET_URI)) {
      put(c, "A", NULL);
    }
  }
  if (fields & GPDF_ANNOT_SET_URI) {
    put_uri(c, a->uri, a->uri_length);
    if (!(fields & GPDF_ANNOT_SET_DESTINATION)) {
      put(c, "Dest", NULL);
    }
  }
  if (fields & GPDF_ANNOT_SET_DEFAULT_APPEARANCE) {
    put_text(c, "DA", a->default_appearance);
    put(c, "DS", NULL);
  }
  if (fields & GPDF_ANNOT_SET_QUADDING) {
    if (a->quadding < 0 || a->quadding > 2) {
      failed(c, GPDF_ERR_INVALID);
    }
    put(c, "Q", real_object(c, a->quadding));
  }
  if (fields & GPDF_ANNOT_SET_APPEARANCE) {
    put_appearance(c, a->appearance);
  }
}

/* Put a new `/Annots` array on a page that is an object. */
static GPDF_Result write_list(GPDF_Doc * doc, GPDF_Arena * arena,
    GPDF_Ref page, const GPDF_Object * const * items, size_t count) {
  static const char * const KEY[1] = {"Annots"};
  const GPDF_Object * object = NULL;
  const GPDF_Object * array = NULL;
  GPDF_Result result = GPDF_OK;

  if (count) {
    result = gpdf_object_new_array(arena, items, count, &array);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_resolve(doc, page, &object);
  }
  if (result == GPDF_OK) {
    result =
        gpdf_dictionary_with(doc, arena, object, KEY, &array, 1, &object);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_set(doc, page, object);
  }
  return result;
}

/* A copy in `arena` of a page's list, with room for one more. */
static GPDF_Result copy_list(GPDF_Arena * arena, const GPDF_Object * list,
    size_t depth,
    const GPDF_Object *** out, size_t * count) {
  const GPDF_Object ** items;
  GPDF_Result result = GPDF_OK;

  *count = TYPE(list) == GPDF_OBJECT_ARRAY ? gpdf_array_count(list) : 0;
  items = gpdf_arena_alloc(arena, (*count + 2) * sizeof *items);
  if (!items) {
    return GPDF_ERR_OOM;
  }
  for (size_t i = 0; result == GPDF_OK && i < *count; i++) {
    result =
        gpdf_object_copy(
        arena, gpdf_array_get(list, i), depth, &items[i]);
  }
  *out = items;
  return result;
}

/* A destination names its page by reference.  One past the end is left for
 * the destination's own check. */
static GPDF_Result own_target(
    GPDF_Doc * doc, size_t page, struct gpdf_Features ** held) {
  size_t count = 0;
  GPDF_Result result = gpdf_doc_page_count(doc, &count);
  return result == GPDF_OK && page < count
      ? gpdf_doc_page_own(doc, page, held)
      : result;
}

GPDF_Result gpdf_doc_annotation_add(GPDF_Doc * doc, size_t page,
    const GPDF_Annotation * a, uint32_t fields, size_t * index) {
  GPDF_Arena * arena = NULL;
  gpdf_PageEntry entry;
  const GPDF_Object * list = NULL;
  const GPDF_Object ** items = NULL;
  const GPDF_Object * made = NULL;
  GPDF_Ref ref = {0, 0};
  size_t count = 0;
  size_t parent = SIZE_MAX;
  struct gpdf_Features * held = NULL;
  struct gpdf_Features * held_target = NULL;
  Change c = {0};
  GPDF_Result result;

  if (!doc || !a || (unsigned)a->type >= GPDF_ANNOT_TYPE_COUNT) {
    return GPDF_ERR_INVALID;
  }
  if (!KINDS[a->type].made) {
    return GPDF_ERR_UNSUPPORTED;
  }
  if (fields & ~(COMMON | KINDS[a->type].own) ||
      (KINDS[a->type].required & ~fields) || !(fields & GPDF_ANNOT_SET_RECT) ||
      (a->type == GPDF_ANNOT_LINK &&
          !(fields &
              (GPDF_ANNOT_SET_DESTINATION | GPDF_ANNOT_SET_URI)))) {
    return GPDF_ERR_INVALID;
  }
  result = gpdf_doc_page_own(doc, page, &held);
  if (result == GPDF_OK && fields & GPDF_ANNOT_SET_DESTINATION &&
      a->destination.kind != GPDF_DESTINATION_NONE) {
    result = own_target(doc, a->destination.page, &held_target);
  }
  if (result == GPDF_OK) {
    result = list_of(doc, page, &entry, &list);
  }
  if (result == GPDF_OK) {
    result = gpdf_arena_create(doc->allocator, &arena);
  }
  if (result == GPDF_OK) {
    result = copy_list(arena, list, doc->limits.max_nesting, &items, &count);
  }
  /* A popup's parent is an annotation of the same page that is an object. */
  if (result == GPDF_OK && fields & GPDF_ANNOT_SET_PARENT) {
    for (size_t i = 0; i < count; i++) {
      GPDF_Ref had = {0, 0};
      if (gpdf_object_reference(items[i], &had) == GPDF_OK &&
          had.number == a->parent.number &&
          had.generation == a->parent.generation) {
        parent = i;
      }
    }
    if (parent == SIZE_MAX || !a->parent.number) {
      result = GPDF_ERR_INVALID;
    }
  }
  c.doc = doc;
  c.arena = arena;
  c.result = result;
  if (result == GPDF_OK) {
    put(&c, "Type", name_object(&c, "Annot"));
    put(&c, "Subtype", name_object(&c, KINDS[a->type].name));
    put(&c, "P", reference_object(&c, entry.ref));
    if (!(fields & GPDF_ANNOT_SET_FLAGS)) {
      put(&c, "F", real_object(&c, 4));
    }
    if (fields & GPDF_ANNOT_SET_PARENT) {
      put(&c, "Parent", reference_object(&c, a->parent));
    }
    entries(&c, a, fields);
  }
  if (c.result == GPDF_OK && fields & GPDF_ANNOT_SET_FILE) {
    GPDF_Ref spec = {0, 0};
    failed(&c, a->file ? gpdf_doc_file_specification(doc, a->file, &spec)
                       : GPDF_ERR_INVALID);
    if (c.result == GPDF_OK) {
      put(&c, "FS", reference_object(&c, spec));
    }
  }
  result = c.result;
  if (result == GPDF_OK) {
    made = dictionary_object(&c, c.keys, c.values, c.count);
    result = c.result;
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_add(doc, made, &ref);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_reference(arena, ref, &items[count]);
  }
  if (result == GPDF_OK) {
    result = write_list(doc, arena, entry.ref, items, count + 1);
  }
  if (result == GPDF_OK && parent != SIZE_MAX) {
    static const char * const KEY[1] = {"Popup"};
    const GPDF_Object * value = NULL;
    const GPDF_Object * object = NULL;
    result = gpdf_object_new_reference(arena, ref, &value);
    if (result == GPDF_OK) {
      result = gpdf_doc_resolve(doc, a->parent, &object);
    }
    if (result == GPDF_OK) {
      result = gpdf_dictionary_with(
          doc, arena, object, KEY, &value, 1, &object);
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_set(doc, a->parent, object);
    }
  }
  if (result == GPDF_OK && index) {
    *index = count;
  }
  gpdf_arena_destroy(arena);
  gpdf_doc_page_owned(doc, held_target);
  gpdf_doc_page_owned(doc, held);
  return result;
}

GPDF_Result gpdf_doc_annotation_place(GPDF_Doc * doc, size_t page,
    GPDF_Ref ref, const GPDF_Object * dictionary, bool append) {
  static const char * const KEYS[] = {"Type", "P"};
  GPDF_Arena * arena = NULL;
  gpdf_PageEntry entry;
  const GPDF_Object * list = NULL;
  const GPDF_Object ** items = NULL;
  const GPDF_Object * values[2] = {0};
  const GPDF_Object * made = NULL;
  size_t count = 0;
  struct gpdf_Features * held = NULL;
  GPDF_Result result = gpdf_doc_page_own(doc, page, &held);

  if (result == GPDF_OK) {
    result = list_of(doc, page, &entry, &list);
  }
  if (result == GPDF_OK) {
    result = gpdf_arena_create(doc->allocator, &arena);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_name(arena, "Annot", 5, &values[0]);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_reference(arena, entry.ref, &values[1]);
  }
  if (result == GPDF_OK) {
    result = gpdf_dictionary_with(
        doc, arena, dictionary, KEYS, values, 2, &made);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_set(doc, ref, made);
  }
  if (result == GPDF_OK && append) {
    result = copy_list(arena, list, doc->limits.max_nesting, &items, &count);
    if (result == GPDF_OK) {
      result = gpdf_object_new_reference(arena, ref, &items[count]);
    }
    if (result == GPDF_OK) {
      result = write_list(doc, arena, entry.ref, items, count + 1);
    }
  }
  gpdf_arena_destroy(arena);
  gpdf_doc_page_owned(doc, held);
  return result;
}

GPDF_Result gpdf_doc_annotation_set(GPDF_Doc * doc, size_t page, size_t index,
    const GPDF_Annotation * a, uint32_t fields) {
  GPDF_Arena * arena = NULL;
  gpdf_PageEntry entry;
  const GPDF_Object * list = NULL;
  const GPDF_Object ** items = NULL;
  const GPDF_Object * made = NULL;
  const GPDF_Object * had = NULL;
  GPDF_Annotation was;
  GPDF_Ref ref = {0, 0};
  size_t count = 0;
  struct gpdf_Features * held = NULL;
  struct gpdf_Features * held_target = NULL;
  Change c = {0};
  GPDF_Result result;

  if (!doc || !a || !fields) {
    return GPDF_ERR_INVALID;
  }
  result = gpdf_doc_annotation(doc, page, index, &was);
  if (result == GPDF_OK &&
      (fields & ~(COMMON | KINDS[was.type].own) ||
          fields & (GPDF_ANNOT_SET_FILE | GPDF_ANNOT_SET_PARENT))) {
    result = GPDF_ERR_INVALID;
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_page_own(doc, page, &held);
  }
  if (result == GPDF_OK && fields & GPDF_ANNOT_SET_DESTINATION &&
      a->destination.kind != GPDF_DESTINATION_NONE) {
    result = own_target(doc, a->destination.page, &held_target);
  }
  if (result == GPDF_OK) {
    result = list_of(doc, page, &entry, &list);
  }
  if (result == GPDF_OK) {
    result = gpdf_arena_create(doc->allocator, &arena);
  }
  if (result == GPDF_OK) {
    result = copy_list(arena, list, doc->limits.max_nesting, &items, &count);
  }
  if (result == GPDF_OK) {
    (void)gpdf_object_reference(items[index], &ref);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_reach(doc, items[index], &had);
  }
  if (result == GPDF_OK && TYPE(had) != GPDF_OBJECT_DICTIONARY) {
    result = GPDF_ERR_INVALID;
  }
  c.doc = doc;
  c.arena = arena;
  c.result = result;
  if (result == GPDF_OK) {
    entries(&c, a, fields);
    if (fields & SEEN && !(fields & GPDF_ANNOT_SET_APPEARANCE) &&
        was.has_appearance) {
      put(&c, "AP", NULL);
      put(&c, "AS", NULL);
    } else if (fields & GPDF_ANNOT_SET_CONTENTS &&
        was.type == GPDF_ANNOT_FREE_TEXT && was.has_appearance &&
        !(fields & GPDF_ANNOT_SET_APPEARANCE)) {
      put(&c, "AP", NULL);
    }
  }
  result = c.result;
  if (result == GPDF_OK) {
    result = gpdf_doc_reach(doc, items[index], &had);
  }
  if (result == GPDF_OK) {
    result = gpdf_dictionary_with(
        doc, arena, had, c.keys, c.values, c.count, &made);
  }
  if (result == GPDF_OK) {
    const bool stale = was.has_appearance &&
        !gpdf_dictionary_find(made, "AP") &&
        !(fields & GPDF_ANNOT_SET_APPEARANCE);
    if (ref.number) {
      result = gpdf_doc_set(doc, ref, made);
    } else {
      items[index] = made;
      result = write_list(doc, arena, entry.ref, items, count);
    }
    if (result == GPDF_OK && stale) {
      gpdf_diagnostics_add(
          doc->diagnostics, GPDF_DIAG_APPEARANCE_REMOVED, 0);
    }
  }
  gpdf_arena_destroy(arena);
  gpdf_doc_page_owned(doc, held_target);
  gpdf_doc_page_owned(doc, held);
  return result;
}

GPDF_Result gpdf_doc_annotation_remove(
    GPDF_Doc * doc, size_t page, size_t index) {
  GPDF_Arena * arena = NULL;
  gpdf_PageEntry entry;
  const GPDF_Object * list = NULL;
  const GPDF_Object ** items = NULL;
  GPDF_Annotation was;
  GPDF_Ref ref = {0, 0};
  GPDF_Ref popup = {0, 0};
  size_t count = 0;
  size_t kept = 0;
  struct gpdf_Features * held = NULL;
  GPDF_Result result;

  if (!doc) {
    return GPDF_ERR_INVALID;
  }
  result = gpdf_doc_annotation(doc, page, index, &was);
  if (result == GPDF_OK && was.type == GPDF_ANNOT_WIDGET) {
    result = GPDF_ERR_UNSUPPORTED;
  }
  if (result == GPDF_OK) {
    ref = was.ref;
    popup = was.popup;
    result = gpdf_doc_page_own(doc, page, &held);
  }
  if (result == GPDF_OK) {
    result = list_of(doc, page, &entry, &list);
  }
  if (result == GPDF_OK) {
    result = gpdf_arena_create(doc->allocator, &arena);
  }
  if (result == GPDF_OK) {
    result = copy_list(arena, list, doc->limits.max_nesting, &items, &count);
  }
  /* What stays: not it, not its popup; and what named them says so no more. */
  for (size_t i = 0; result == GPDF_OK && i < count; i++) {
    static const char * const KEYS[] = {"IRT", "RT", "Popup", "Parent"};
    const GPDF_Object * none[4] = {NULL, NULL, NULL, NULL};
    const char * drop[4];
    const GPDF_Object * d = NULL;
    GPDF_Ref here = {0, 0};
    GPDF_Ref named = {0, 0};
    size_t dropped = 0;
    (void)gpdf_object_reference(items[i], &here);
    if (i == index || (here.number && here.number == popup.number)) {
      continue;
    }
    result = gpdf_doc_reach(doc, items[i], &d);
    if (result != GPDF_OK) {
      break;
    }
    if (ref.number &&
        gpdf_object_reference(gpdf_dictionary_find(d, "IRT"), &named) ==
            GPDF_OK &&
        named.number == ref.number) {
      drop[dropped++] = KEYS[0];
      drop[dropped++] = KEYS[1];
    }
    for (int k = 2; ref.number && k < 4; k++) {
      if (gpdf_object_reference(
              gpdf_dictionary_find(d, KEYS[k]), &named) == GPDF_OK &&
          named.number == ref.number) {
        drop[dropped++] = KEYS[k];
      }
    }
    items[kept] = items[i];
    if (dropped) {
      const GPDF_Object * changed = NULL;
      result = gpdf_dictionary_with(
          doc, arena, d, drop, none, dropped, &changed);
      if (result == GPDF_OK && here.number) {
        result = gpdf_doc_set(doc, here, changed);
      } else if (result == GPDF_OK) {
        items[kept] = changed;
      }
    }
    kept++;
  }
  if (result == GPDF_OK) {
    result = write_list(doc, arena, entry.ref, items, kept);
  }
  if (result == GPDF_OK && ref.number) {
    result = gpdf_doc_delete(doc, ref);
  }
  if (result == GPDF_OK && popup.number && popup.number != ref.number) {
    result = gpdf_doc_delete(doc, popup);
  }
  gpdf_arena_destroy(arena);
  gpdf_doc_page_owned(doc, held);
  return result;
}
