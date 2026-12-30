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
 * The fields of an interactive form (12.7).
 */

#include "../object/internal.h"
#include "assemble.h"
#include "doc.h"
#include "form.h"
#include "shared.h"

#include <ghoti.io/pdf/annotation.h>
#include <ghoti.io/pdf/edit.h>
#include <ghoti.io/pdf/form.h>
#include <ghoti.io/pdf/object.h>
#include <ghoti.io/pdf/text.h>

#include <stdio.h>
#include <string.h>

#define TYPE(o) gpdf_object_type(o)

/* What a field takes from the nodes above it, and the form for two. */
typedef struct Inherited {
  const GPDF_Object * type;
  const GPDF_Object * flags;
  const GPDF_Object * value;
  const GPDF_Object * fallback; /* /DV */
  const GPDF_Object * appearance; /* /DA */
  const GPDF_Object * quadding;
  const GPDF_Object * length; /* /MaxLen */
  const GPDF_Object * options;
} Inherited;

static const char * const INHERITED_KEYS[] = {
    "FT", "Ff", "V", "DV", "DA", "Q", "MaxLen", "Opt"};
#define INHERITED_COUNT (sizeof INHERITED_KEYS / sizeof INHERITED_KEYS[0])

typedef struct Walk {
  GPDF_Doc * doc;
  gpdf_Features * f;
  gpdf_Visited visited;
} Walk;

static void * keep_room(Walk * w, size_t count, size_t size) {
  size_t bytes = (count ? count : 1) * size;
  void * made = gpdf_arena_alloc(w->f->arena, bytes);
  if (made) {
    memset(made, 0, bytes);
  }
  return made;
}

static GPDF_Result form_of(GPDF_Doc * doc, const GPDF_Object ** out) {
  const GPDF_Object * catalog = NULL;
  GPDF_Result result = gpdf_doc_check_open(doc);

  if (result == GPDF_OK) {
    result = gpdf_doc_catalog(doc, &catalog);
  }
  return result == GPDF_OK
      ? gpdf_doc_entry_of(doc, catalog, "AcroForm", out)
      : result;
}

/* A string or name as text; `*out` is NULL for anything else. */
static GPDF_Result text_value(
    Walk * w, const GPDF_Object * value, const char ** out) {
  const uint8_t * bytes = NULL;
  size_t length = 0;
  GPDF_Decoded decoded = {0};
  GPDF_Result result = GPDF_OK;

  *out = NULL;
  if (TYPE(value) == GPDF_OBJECT_STRING) {
    return gpdf_doc_text(w->doc, value, out, &length);
  }
  if (gpdf_object_name(value, &bytes, &length) == GPDF_OK) {
    char * made = keep_room(w, length + 1, 1);
    if (!made) {
      return GPDF_ERR_OOM;
    }
    memcpy(made, bytes, length);
    *out = made;
  } else if (TYPE(value) == GPDF_OBJECT_STREAM) {
    /* A long text value may be a stream. */
    result = gpdf_doc_stream_decode(w->doc, value, &decoded);
    if (result == GPDF_OK) {
      char * text = NULL;
      size_t made = 0;
      result = gpdf_text_decode(
          w->doc->allocator, decoded.data, decoded.length, &text, &made);
      if (result == GPDF_OK) {
        char * kept = keep_room(w, made + 1, 1);
        if (kept) {
          memcpy(kept, text, made);
          *out = kept;
        } else {
          result = GPDF_ERR_OOM;
        }
        w->doc->allocator->free_fn(w->doc->allocator->ctx, text);
      }
      gpdf_decoded_clear(&decoded, w->doc->allocator);
    } else if (result == GPDF_ERR_CORRUPT ||
        result == GPDF_ERR_UNSUPPORTED) {
      result = gpdf_doc_fault(w->doc, GPDF_DIAG_TREE_BROKEN);
    }
  }
  return result;
}

static GPDF_Result text_entry(Walk * w, const GPDF_Object * dictionary,
    const char * key, const char ** out) {
  const GPDF_Object * value = NULL;
  GPDF_Result result =
      gpdf_doc_entry_of(w->doc, dictionary, key, &value);

  *out = NULL;
  return result == GPDF_OK && TYPE(value) == GPDF_OBJECT_STRING
      ? text_value(w, value, out)
      : result;
}

/* One value, or an array of them. */
static GPDF_Result values_of(Walk * w, const GPDF_Object * value,
    const char * const ** out, size_t * count) {
  size_t n = TYPE(value) == GPDF_OBJECT_ARRAY ? gpdf_array_count(value) : 1;
  const char ** made = keep_room(w, n, sizeof *made);
  size_t at = 0;
  GPDF_Result result = made ? GPDF_OK : GPDF_ERR_OOM;

  for (size_t i = 0; result == GPDF_OK && i < n; i++) {
    const GPDF_Object * item = value;
    if (TYPE(value) == GPDF_OBJECT_ARRAY) {
      result = gpdf_doc_item(w->doc, value, i, &item);
    }
    if (result == GPDF_OK) {
      result = text_value(w, item, &made[at]);
    }
    if (result == GPDF_OK && made[at]) {
      at++;
    }
  }
  *out = made;
  *count = at;
  return result;
}

static GPDF_Result options_of(
    Walk * w, const GPDF_Object * value, GPDF_Field * field) {
  size_t n = TYPE(value) == GPDF_OBJECT_ARRAY ? gpdf_array_count(value) : 0;
  GPDF_FieldOption * made = keep_room(w, n, sizeof *made);
  GPDF_Result result = made ? GPDF_OK : GPDF_ERR_OOM;

  for (size_t i = 0; result == GPDF_OK && i < n; i++) {
    const GPDF_Object * item = NULL;
    const GPDF_Object * exported = NULL;
    const GPDF_Object * label = NULL;
    result = gpdf_doc_item(w->doc, value, i, &item);
    if (result == GPDF_OK && TYPE(item) == GPDF_OBJECT_ARRAY &&
        gpdf_array_count(item) == 2) {
      result = gpdf_doc_item(w->doc, item, 0, &exported);
      if (result == GPDF_OK) {
        result = gpdf_doc_item(w->doc, item, 1, &label);
      }
    } else {
      exported = item;
      label = item;
    }
    if (result == GPDF_OK) {
      result = text_value(w, exported, &made[i].export_value);
    }
    if (result == GPDF_OK) {
      result = text_value(w, label, &made[i].label);
    }
    /* A place is kept for a broken one: a button's options go by place. */
    if (result == GPDF_OK && !made[i].export_value) {
      made[i].export_value = "";
    }
    if (result == GPDF_OK && !made[i].label) {
      made[i].label = made[i].export_value;
    }
  }
  field->options = made;
  field->option_count = n;
  return result;
}

/* The state of a button's widget that is not `Off`. */
static GPDF_Result on_state(
    Walk * w, const GPDF_Object * widget, const char ** out) {
  const GPDF_Object * ap = NULL;
  const GPDF_Object * normal = NULL;
  GPDF_Result result = gpdf_doc_entry_of(w->doc, widget, "AP", &ap);

  *out = NULL;
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(w->doc, ap, "N", &normal);
  }
  if (result != GPDF_OK || TYPE(normal) != GPDF_OBJECT_DICTIONARY) {
    return result;
  }
  for (size_t i = 0; i < gpdf_dictionary_count(normal); i++) {
    const GPDF_Object * key = gpdf_dictionary_key(normal, i);
    if (!gpdf_name_is(key, "Off")) {
      return text_value(w, key, out);
    }
  }
  return GPDF_OK;
}

static GPDF_FieldType type_of(const GPDF_Object * type, uint32_t flags) {
  if (gpdf_name_is(type, "Btn")) {
    return flags & GPDF_FIELD_IS_PUSH_BUTTON ? GPDF_FIELD_PUSH_BUTTON
        : flags & GPDF_FIELD_IS_RADIO        ? GPDF_FIELD_RADIO
                                             : GPDF_FIELD_CHECK_BOX;
  }
  if (gpdf_name_is(type, "Tx")) {
    return GPDF_FIELD_TEXT;
  }
  if (gpdf_name_is(type, "Ch")) {
    return flags & GPDF_FIELD_IS_COMBO ? GPDF_FIELD_COMBO : GPDF_FIELD_LIST;
  }
  return gpdf_name_is(type, "Sig") ? GPDF_FIELD_SIGNATURE
                                   : GPDF_FIELD_UNKNOWN;
}

/* Put a terminal field into the list. */
static GPDF_Result add_field(Walk * w, const GPDF_Object * written,
    const GPDF_Object * node, const char * name, const char * partial,
    const Inherited * in, const GPDF_Object * const * widgets, size_t count) {
  GPDF_Field * field;
  GPDF_FieldWidget * made;
  GPDF_Result result;
  int64_t number = 0;

  if (w->f->field_count >= w->doc->limits.max_objects) {
    return GPDF_ERR_LIMIT;
  }
  result = gpdf_grow(w->doc, &w->f->fields, &w->f->field_capacity,
      w->f->field_count, sizeof *w->f->fields);
  if (result != GPDF_OK) {
    return result;
  }
  field = &w->f->fields[w->f->field_count];
  memset(field, 0, sizeof *field);
  (void)gpdf_object_reference(written, &field->ref);
  field->name = name;
  field->partial_name = partial;
  field->dictionary = node;
  if (gpdf_object_integer(in->flags, &number) == GPDF_OK) {
    field->flags = (uint32_t)number;
  }
  field->type = type_of(in->type, field->flags);
  number = 0;
  if (gpdf_object_integer(in->quadding, &number) == GPDF_OK && number >= 0 &&
      number <= 2) {
    field->quadding = (int)number;
  }
  number = 0;
  if (gpdf_object_integer(in->length, &number) == GPDF_OK && number > 0 &&
      number <= UINT32_MAX) {
    field->max_length = (uint32_t)number;
  }
  result = text_entry(w, node, "TU", &field->alternate_name);
  if (result == GPDF_OK) {
    result = text_entry(w, node, "TM", &field->mapping_name);
  }
  if (result == GPDF_OK && TYPE(in->appearance) == GPDF_OBJECT_STRING) {
    result = text_value(w, in->appearance, &field->default_appearance);
  }
  if (result == GPDF_OK && field->type != GPDF_FIELD_SIGNATURE &&
      in->value) {
    result = values_of(w, in->value, &field->values, &field->value_count);
  }
  if (result == GPDF_OK && field->type != GPDF_FIELD_SIGNATURE &&
      in->fallback) {
    result =
        values_of(w, in->fallback, &field->defaults, &field->default_count);
  }
  if (result == GPDF_OK && in->options) {
    result = options_of(w, in->options, field);
  }
  made = keep_room(w, count, sizeof *made);
  if (result == GPDF_OK && !made) {
    result = GPDF_ERR_OOM;
  }
  for (size_t i = 0; result == GPDF_OK && i < count; i++) {
    const GPDF_Object * widget = NULL;
    result = gpdf_doc_reach(w->doc, widgets[i], &widget);
    (void)gpdf_object_reference(widgets[i], &made[i].ref);
    if (result == GPDF_OK && (field->type == GPDF_FIELD_CHECK_BOX ||
                                 field->type == GPDF_FIELD_RADIO)) {
      result = on_state(w, widget, &made[i].on_state);
    }
  }
  field->widgets = made;
  field->widget_count = count;
  if (result == GPDF_OK) {
    w->f->field_count++;
  }
  return result;
}

/* A node of the tree: `written` is the reference or dictionary above. */
static GPDF_Result walk(Walk * w, const GPDF_Object * written,
    const char * above, Inherited in, size_t depth) {
  const GPDF_Object * node = NULL;
  const GPDF_Object * kids = NULL;
  const char * partial = NULL;
  const char * name = above;
  const GPDF_Object ** widgets = NULL;
  size_t count = 0;
  size_t fields = 0;
  size_t n;
  GPDF_Result result;

  if (depth > w->doc->limits.max_nesting) {
    return GPDF_ERR_LIMIT;
  }
  if (gpdf_visited(&w->visited, written)) {
    return gpdf_doc_fault(w->doc, GPDF_DIAG_TREE_CYCLE);
  }
  result = gpdf_doc_reach(w->doc, written, &node);
  if (result != GPDF_OK) {
    return result;
  }
  if (TYPE(node) != GPDF_OBJECT_DICTIONARY) {
    return gpdf_doc_fault(w->doc, GPDF_DIAG_TREE_BROKEN);
  }
  {
    const GPDF_Object ** slots[INHERITED_COUNT] = {&in.type, &in.flags,
        &in.value, &in.fallback, &in.appearance, &in.quadding, &in.length,
        &in.options};
    for (size_t i = 0; result == GPDF_OK && i < INHERITED_COUNT; i++) {
      const GPDF_Object * value = NULL;
      result =
          gpdf_doc_entry_of(w->doc, node, INHERITED_KEYS[i], &value);
      if (result == GPDF_OK && TYPE(value) != GPDF_OBJECT_NULL) {
        *slots[i] = value;
      }
    }
  }
  if (result == GPDF_OK) {
    result = text_entry(w, node, "T", &partial);
  }
  if (result == GPDF_OK && partial) {
    if (above) {
      size_t a = strlen(above);
      size_t b = strlen(partial);
      char * joined;
      if (a + b + 2 > w->doc->limits.max_string_bytes) {
        return GPDF_ERR_LIMIT;
      }
      joined = keep_room(w, a + b + 2, 1);
      if (!joined) {
        return GPDF_ERR_OOM;
      }
      memcpy(joined, above, a);
      joined[a] = '.';
      memcpy(joined + a + 1, partial, b);
      name = joined;
    } else {
      name = partial;
    }
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(w->doc, node, "Kids", &kids);
  }
  n = result == GPDF_OK && TYPE(kids) == GPDF_OBJECT_ARRAY
      ? gpdf_array_count(kids)
      : 0;
  if (result == GPDF_OK) {
    widgets = keep_room(w, n + 1, sizeof *widgets);
    result = widgets ? GPDF_OK : GPDF_ERR_OOM;
  }
  /* A kid with a name is a field; one without is a widget of this one.  A
   * widget that repeats this one's name, with nothing below it, is a widget
   * too: some writers name every one. */
  for (size_t i = 0; result == GPDF_OK && i < n; i++) {
    const GPDF_Object * kid = NULL;
    result = gpdf_doc_reach(w->doc, gpdf_array_get(kids, i), &kid);
    if (result != GPDF_OK) {
      break;
    }
    bool repeats = false;
    if (partial && gpdf_dictionary_find(kid, "T") &&
        !gpdf_dictionary_find(kid, "Kids") &&
        gpdf_name_is(gpdf_dictionary_find(kid, "Subtype"), "Widget")) {
      const char * own = NULL;
      result = text_entry(w, kid, "T", &own);
      if (result != GPDF_OK) {
        break;
      }
      repeats = own && !strcmp(own, partial);
    }
    if (gpdf_dictionary_find(kid, "T") && !repeats) {
      fields++;
      result = walk(
          w, gpdf_array_get(kids, i), name, in, depth + 1);
    } else if (TYPE(kid) == GPDF_OBJECT_DICTIONARY) {
      widgets[count++] = gpdf_array_get(kids, i);
    }
  }
  if (result != GPDF_OK || fields) {
    return result;
  }
  /* A field and its one widget written as one object. */
  if (!count) {
    const GPDF_Object * subtype = NULL;
    result = gpdf_doc_entry_of(w->doc, node, "Subtype", &subtype);
    if (result == GPDF_OK && gpdf_name_is(subtype, "Widget")) {
      widgets[count++] = written;
    }
  }
  if (result == GPDF_OK && name) {
    result = add_field(
        w, written, node, name, partial, &in, widgets, count);
  }
  return result;
}

static GPDF_Result fields_of(GPDF_Doc * doc, gpdf_Features ** out) {
  const GPDF_Object * form = NULL;
  const GPDF_Object * fields = NULL;
  Inherited in = {0};
  Walk w = {doc, NULL, {0}};
  GPDF_Result result = form_of(doc, &form);

  if (result == GPDF_OK) {
    result = gpdf_doc_features(doc, &w.f);
  }
  if (result != GPDF_OK) {
    return result;
  }
  *out = w.f;
  if (w.f->have_fields) {
    return GPDF_OK;
  }
  w.f->field_count = 0;
  result = gpdf_doc_entry_of(doc, form, "Fields", &fields);
  if (result == GPDF_OK) {
    const GPDF_Object * value = NULL;
    result = gpdf_doc_entry_of(doc, form, "DA", &value);
    if (result == GPDF_OK && TYPE(value) == GPDF_OBJECT_STRING) {
      in.appearance = value;
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_entry_of(doc, form, "Q", &value);
      if (result == GPDF_OK && TYPE(value) == GPDF_OBJECT_INTEGER) {
        in.quadding = value;
      }
    }
  }
  if (result == GPDF_OK) {
    result = gpdf_visited_start(doc, &w.visited);
  }
  if (result == GPDF_OK) {
    for (size_t i = 0;
        result == GPDF_OK && TYPE(fields) == GPDF_OBJECT_ARRAY &&
        i < gpdf_array_count(fields);
        i++) {
      result = walk(&w, gpdf_array_get(fields, i), NULL, in, 0);
    }
    gpdf_visited_end(doc, &w.visited);
  }
  w.f->have_fields = result == GPDF_OK;
  return result;
}

GPDF_Result gpdf_doc_form_info(GPDF_Doc * doc, GPDF_FormInfo * out) {
  const GPDF_Object * form = NULL;
  const GPDF_Object * value = NULL;
  GPDF_Result result;
  int64_t flags = 0;
  bool need = false;

  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  memset(out, 0, sizeof *out);
  result = form_of(doc, &form);
  out->present = result == GPDF_OK && TYPE(form) == GPDF_OBJECT_DICTIONARY;
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, form, "NeedAppearances", &value);
  }
  if (result == GPDF_OK && gpdf_object_boolean(value, &need) == GPDF_OK) {
    out->need_appearances = need;
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, form, "XFA", &value);
    out->xfa = result == GPDF_OK && TYPE(value) != GPDF_OBJECT_NULL;
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, form, "SigFlags", &value);
  }
  if (result == GPDF_OK && gpdf_object_integer(value, &flags) == GPDF_OK) {
    out->signature_flags = (uint32_t)flags;
  }
  return result;
}

GPDF_Result gpdf_doc_field_count(GPDF_Doc * doc, size_t * out) {
  gpdf_Features * f = NULL;
  GPDF_Result result;

  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  *out = 0;
  result = fields_of(doc, &f);
  if (result == GPDF_OK) {
    *out = f->field_count;
  }
  return result;
}

GPDF_Result gpdf_doc_field(GPDF_Doc * doc, size_t index, GPDF_Field * out) {
  gpdf_Features * f = NULL;
  GPDF_Result result;

  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  result = fields_of(doc, &f);
  if (result == GPDF_OK && index >= f->field_count) {
    result = GPDF_ERR_INVALID;
  }
  if (result == GPDF_OK) {
    *out = f->fields[index];
  }
  return result;
}

GPDF_Result gpdf_doc_field_find(
    GPDF_Doc * doc, const char * name, size_t * out) {
  gpdf_Features * f = NULL;
  GPDF_Result result;

  if (!doc || !name || !out) {
    return GPDF_ERR_INVALID;
  }
  *out = SIZE_MAX;
  result = fields_of(doc, &f);
  for (size_t i = 0; result == GPDF_OK && i < f->field_count; i++) {
    if (!strcmp(f->fields[i].name, name)) {
      *out = i;
      break;
    }
  }
  return result;
}

/* ---- Setting ----------------------------------------------------------- */

/* Replace some entries of the object a reference names. */
static GPDF_Result change(GPDF_Doc * doc, GPDF_Arena * arena, GPDF_Ref ref,
    const char * const * keys, const GPDF_Object * const * values,
    size_t count) {
  const GPDF_Object * object = NULL;
  const GPDF_Object * made = NULL;
  GPDF_Result result = gpdf_doc_resolve(doc, ref, &object);

  if (result == GPDF_OK) {
    result = gpdf_dictionary_with(
        doc, arena, object, keys, values, count, &made);
  }
  return result == GPDF_OK ? gpdf_doc_set(doc, ref, made) : result;
}

GPDF_Result gpdf_doc_form_change(GPDF_Doc * doc, GPDF_Arena * arena,
    const char * const * keys, const GPDF_Object * const * values,
    size_t count) {
  static const char * const FORM[] = {"AcroForm"};
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * form = NULL;
  const GPDF_Object * made = NULL;
  GPDF_Ref ref = {0, 0};
  GPDF_Result result = gpdf_doc_catalog(doc, &catalog);

  if (result != GPDF_OK) {
    return result;
  }
  if (gpdf_object_reference(
          gpdf_dictionary_find(catalog, "AcroForm"), &ref) == GPDF_OK) {
    return change(doc, arena, ref, keys, values, count);
  }
  result = gpdf_doc_entry_of(doc, catalog, "AcroForm", &form);
  if (result == GPDF_OK) {
    result = gpdf_dictionary_with(doc, arena,
        TYPE(form) == GPDF_OBJECT_DICTIONARY ? form : NULL, keys, values,
        count, &made);
  }
  return result == GPDF_OK
      ? gpdf_doc_edit_catalog(doc, arena, FORM, &made, 1)
      : result;
}

/* What a field was, copied out: a change forgets the list. */
typedef struct Target {
  GPDF_Ref ref;
  GPDF_FieldType type;
  uint32_t flags;
  GPDF_Ref * widgets;
  const char ** states;
  size_t widget_count;
  const char ** exports;
  size_t option_count;
  uint32_t max_length;
} Target;

static const char * copy_text(GPDF_Arena * arena, const char * text) {
  char * made;
  size_t length;
  if (!text) {
    return NULL;
  }
  length = strlen(text) + 1;
  made = gpdf_arena_alloc(arena, length);
  if (made) {
    memcpy(made, text, length);
  }
  return made;
}

static GPDF_Result target_of(GPDF_Arena * arena, const GPDF_Field * field,
    Target * t) {
  t->ref = field->ref;
  t->type = field->type;
  t->flags = field->flags;
  t->max_length = field->max_length;
  t->widget_count = field->widget_count;
  t->option_count = field->option_count;
  t->widgets = gpdf_arena_alloc(
      arena, (t->widget_count + 1) * sizeof *t->widgets);
  t->states =
      gpdf_arena_alloc(arena, (t->widget_count + 1) * sizeof *t->states);
  t->exports =
      gpdf_arena_alloc(arena, (t->option_count + 1) * sizeof *t->exports);
  if (!t->widgets || !t->states || !t->exports) {
    return GPDF_ERR_OOM;
  }
  for (size_t i = 0; i < t->widget_count; i++) {
    t->widgets[i] = field->widgets[i].ref;
    t->states[i] = copy_text(arena, field->widgets[i].on_state);
    if (field->widgets[i].on_state && !t->states[i]) {
      return GPDF_ERR_OOM;
    }
  }
  for (size_t i = 0; i < t->option_count; i++) {
    t->exports[i] = copy_text(arena, field->options[i].export_value);
    if (!t->exports[i]) {
      return GPDF_ERR_OOM;
    }
  }
  return GPDF_OK;
}

/* The code points of UTF-8. */
static size_t characters(const char * text) {
  size_t n = 0;
  for (; *text; text++) {
    n += ((unsigned char)*text & 0xC0) != 0x80;
  }
  return n;
}

static GPDF_Result set_button(GPDF_Doc * doc, GPDF_Arena * arena,
    const Target * t, const char * wanted) {
  static const char * const VALUE[] = {"V"};
  static const char * const STATE[] = {"AS"};
  const GPDF_Object * value = NULL;
  const GPDF_Object * off = NULL;
  const char * state = NULL;
  GPDF_Result result = GPDF_OK;

  if (!strcmp(wanted, "Off")) {
    state = "Off";
  }
  /* An option names the widget at its place. */
  for (size_t i = 0;
      !state && i < t->option_count && i < t->widget_count; i++) {
    if (!strcmp(t->exports[i], wanted)) {
      state = t->states[i];
    }
  }
  for (size_t i = 0; !state && i < t->widget_count; i++) {
    if (t->states[i] && !strcmp(t->states[i], wanted)) {
      state = t->states[i];
    }
  }
  if (!state) {
    return GPDF_ERR_INVALID;
  }
  result = gpdf_object_new_name(arena, state, strlen(state), &value);
  if (result == GPDF_OK) {
    result = gpdf_object_new_name(arena, "Off", 3, &off);
  }
  if (result == GPDF_OK) {
    result = change(doc, arena, t->ref, VALUE, &value, 1);
  }
  for (size_t i = 0; result == GPDF_OK && i < t->widget_count; i++) {
    const GPDF_Object * shown =
        t->states[i] && !strcmp(t->states[i], state) ? value : off;
    if (t->widgets[i].number) {
      result = change(doc, arena, t->widgets[i], STATE, &shown, 1);
    }
  }
  return result;
}

/* A text or choice value, and the stale drawings of it. */
static GPDF_Result set_text(GPDF_Doc * doc, GPDF_Arena * arena,
    const Target * t, const char * const * values, size_t count) {
  static const char * const KEYS[] = {"V", "I", "RV"};
  static const char * const STALE[] = {"AP"};
  static const char * const NEED[] = {"NeedAppearances"};
  const GPDF_Object * made[3] = {NULL, NULL, NULL};
  const GPDF_Object * nothing = NULL;
  const GPDF_Object * yes = NULL;
  const GPDF_Object ** items = gpdf_arena_alloc(
      arena, (count + 1) * sizeof *items);
  GPDF_Result result = items ? GPDF_OK : GPDF_ERR_OOM;

  for (size_t i = 0; result == GPDF_OK && i < count; i++) {
    result = gpdf_text_object(
        doc, arena, values[i], strlen(values[i]), &items[i]);
  }
  if (result == GPDF_OK && count == 1) {
    made[0] = items[0];
  } else if (result == GPDF_OK && count > 1) {
    result = gpdf_object_new_array(arena, items, count, &made[0]);
  }
  /* A list says which of its options are chosen, in their order. */
  if (result == GPDF_OK && t->type == GPDF_FIELD_LIST && count) {
    const GPDF_Object ** chosen = gpdf_arena_alloc(
        arena, (t->option_count + 1) * sizeof *chosen);
    size_t n = 0;
    result = chosen ? GPDF_OK : GPDF_ERR_OOM;
    for (size_t i = 0; result == GPDF_OK && i < t->option_count; i++) {
      for (size_t j = 0; j < count; j++) {
        if (!strcmp(t->exports[i], values[j])) {
          result =
              gpdf_object_new_integer(arena, (int64_t)i, &chosen[n++]);
          break;
        }
      }
    }
    if (result == GPDF_OK) {
      result = gpdf_object_new_array(arena, chosen, n, &made[1]);
    }
  }
  if (result == GPDF_OK) {
    result = change(doc, arena, t->ref, KEYS, made, 3);
  }
  for (size_t i = 0; result == GPDF_OK && i < t->widget_count; i++) {
    if (t->widgets[i].number) {
      result = change(doc, arena, t->widgets[i], STALE, &nothing, 1);
    }
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_boolean(arena, true, &yes);
  }
  return result == GPDF_OK
      ? gpdf_doc_form_change(doc, arena, NEED, &yes, 1)
      : result;
}

GPDF_Result gpdf_doc_field_set(GPDF_Doc * doc, size_t index,
    const char * const * values, size_t count) {
  GPDF_Field field;
  Target t = {0};
  GPDF_Arena * arena = NULL;
  const char ** kept = NULL;
  GPDF_Result result;

  if (!doc || (count && !values)) {
    return GPDF_ERR_INVALID;
  }
  for (size_t i = 0; i < count; i++) {
    if (!values[i]) {
      return GPDF_ERR_INVALID;
    }
  }
  result = gpdf_doc_field(doc, index, &field);
  if (result != GPDF_OK) {
    return result;
  }
  if (!field.ref.number || field.type == GPDF_FIELD_UNKNOWN ||
      field.type == GPDF_FIELD_PUSH_BUTTON ||
      field.type == GPDF_FIELD_SIGNATURE) {
    return GPDF_ERR_UNSUPPORTED;
  }
  if (count > 1 && !(field.type == GPDF_FIELD_LIST &&
                       field.flags & GPDF_FIELD_MULTI_SELECT)) {
    return GPDF_ERR_INVALID;
  }
  result = gpdf_arena_create(doc->allocator, &arena);
  if (result == GPDF_OK) {
    result = target_of(arena, &field, &t);
  }
  /* The values may be the field's own, which a change forgets. */
  if (result == GPDF_OK) {
    kept = gpdf_arena_alloc(arena, (count + 1) * sizeof *kept);
    result = kept ? GPDF_OK : GPDF_ERR_OOM;
  }
  for (size_t i = 0; result == GPDF_OK && i < count; i++) {
    kept[i] = copy_text(arena, values[i]);
    result = kept[i] ? GPDF_OK : GPDF_ERR_OOM;
  }
  if (result == GPDF_OK && t.type == GPDF_FIELD_TEXT && count &&
      t.max_length && characters(kept[0]) > t.max_length) {
    result = GPDF_ERR_INVALID;
  }
  if (result == GPDF_OK &&
      (t.type == GPDF_FIELD_LIST ||
          (t.type == GPDF_FIELD_COMBO && !(t.flags & GPDF_FIELD_EDITABLE)))) {
    for (size_t j = 0; result == GPDF_OK && j < count; j++) {
      result = GPDF_ERR_INVALID;
      for (size_t i = 0; i < t.option_count; i++) {
        if (!strcmp(t.exports[i], kept[j])) {
          result = GPDF_OK;
        }
      }
    }
  }
  if (result == GPDF_OK &&
      (t.type == GPDF_FIELD_CHECK_BOX || t.type == GPDF_FIELD_RADIO)) {
    result = set_button(doc, arena, &t, count ? kept[0] : "Off");
  } else if (result == GPDF_OK) {
    result = set_text(doc, arena, &t, kept, count);
  }
  gpdf_arena_destroy(arena);
  return result;
}

/* ---- Making ------------------------------------------------------------ */

/* What one field or widget dictionary is made of. */
#define MOST_ENTRIES 10
typedef struct Made {
  GPDF_Arena * arena;
  const GPDF_Object * keys[MOST_ENTRIES];
  const GPDF_Object * values[MOST_ENTRIES];
  size_t count;
  GPDF_Result result;
} Made;

static const GPDF_Object * a_name(Made * m, const char * name) {
  const GPDF_Object * made = NULL;
  if (m->result == GPDF_OK) {
    m->result = gpdf_object_new_name(m->arena, name, strlen(name), &made);
  }
  return made;
}

static const GPDF_Object * an_integer(Made * m, int64_t value) {
  const GPDF_Object * made = NULL;
  if (m->result == GPDF_OK) {
    m->result = gpdf_object_new_integer(m->arena, value, &made);
  }
  return made;
}

static const GPDF_Object * a_reference(Made * m, GPDF_Ref ref) {
  const GPDF_Object * made = NULL;
  if (m->result == GPDF_OK) {
    m->result = gpdf_object_new_reference(m->arena, ref, &made);
  }
  return made;
}

static const GPDF_Object * a_text(
    GPDF_Doc * doc, Made * m, const char * text) {
  const GPDF_Object * made = NULL;
  if (m->result == GPDF_OK) {
    m->result =
        gpdf_text_object(doc, m->arena, text, strlen(text), &made);
  }
  return made;
}

static const GPDF_Object * an_array(
    Made * m, const GPDF_Object * const * items, size_t count) {
  const GPDF_Object * made = NULL;
  if (m->result == GPDF_OK) {
    m->result = gpdf_object_new_array(m->arena, items, count, &made);
  }
  return made;
}

static void entry(Made * m, const char * key, const GPDF_Object * value) {
  if (m->result == GPDF_OK && m->count < MOST_ENTRIES) {
    m->keys[m->count] = a_name(m, key);
    m->values[m->count] = value;
    m->count++;
  }
}

static const GPDF_Object * a_dictionary(Made * m) {
  const GPDF_Object * made = NULL;
  if (m->result == GPDF_OK) {
    m->result = gpdf_object_new_dictionary(
        m->arena, m->keys, m->values, m->count, &made);
  }
  m->count = 0;
  return made;
}

/* A button's appearance: a filled square, or nothing. */
static GPDF_Result appearance(GPDF_Doc * doc, GPDF_Arena * arena,
    double width, double height, bool on, GPDF_Ref * out) {
  Made m = {arena, {0}, {0}, 0, GPDF_OK};
  const GPDF_Object * box[4];
  const GPDF_Object * dictionary;
  const GPDF_Object * stream = NULL;
  char content[160];
  int length = 0;

  if (on) {
    /* In thousandths of a unit, so that no locale writes a comma. */
    long long x = (long long)(width * 200);
    long long y = (long long)(height * 200);
    long long w = (long long)(width * 600);
    long long h = (long long)(height * 600);
    length = snprintf(content, sizeof content,
        "q 0 g %lld.%03lld %lld.%03lld %lld.%03lld %lld.%03lld re f Q",
        x / 1000, x % 1000, y / 1000, y % 1000, w / 1000, w % 1000,
        h / 1000, h % 1000);
  }
  box[0] = an_integer(&m, 0);
  box[1] = an_integer(&m, 0);
  if (m.result == GPDF_OK) {
    m.result = gpdf_object_new_real(arena, width, &box[2]);
  }
  if (m.result == GPDF_OK) {
    m.result = gpdf_object_new_real(arena, height, &box[3]);
  }
  entry(&m, "Type", a_name(&m, "XObject"));
  entry(&m, "Subtype", a_name(&m, "Form"));
  entry(&m, "BBox", an_array(&m, box, 4));
  entry(&m, "Length", an_integer(&m, length));
  dictionary = a_dictionary(&m);
  if (m.result == GPDF_OK) {
    m.result = gpdf_object_new_stream(
        arena, dictionary, content, (size_t)length, &stream);
  }
  return m.result == GPDF_OK ? gpdf_doc_add(doc, stream, out) : m.result;
}

/* A copy of the references of an array, with room for `more`. */
static GPDF_Result extended(GPDF_Doc * doc, GPDF_Arena * arena,
    const GPDF_Object * array, size_t more, const GPDF_Object *** out,
    size_t * count) {
  const GPDF_Object ** items;
  GPDF_Result result = GPDF_OK;

  *count = TYPE(array) == GPDF_OBJECT_ARRAY ? gpdf_array_count(array) : 0;
  items = gpdf_arena_alloc(arena, (*count + more + 1) * sizeof *items);
  if (!items) {
    return GPDF_ERR_OOM;
  }
  for (size_t i = 0; result == GPDF_OK && i < *count; i++) {
    result = gpdf_object_copy(arena, gpdf_array_get(array, i),
        doc->limits.max_nesting, &items[i]);
  }
  *out = items;
  return result;
}

/* Hang a widget on its page. */
static GPDF_Result place(
    GPDF_Doc * doc, GPDF_Arena * arena, size_t page, GPDF_Ref widget) {
  static const char * const ANNOTS[] = {"Annots"};
  static const char * const PARENT[] = {"P"};
  struct gpdf_Features * held = NULL;
  gpdf_Features * f = NULL;
  gpdf_PageEntry entry_;
  const GPDF_Object * list = NULL;
  const GPDF_Object * value = NULL;
  const GPDF_Object ** items = NULL;
  size_t count = 0;
  GPDF_Result result = gpdf_doc_page_own(doc, page, &held);

  if (result == GPDF_OK) {
    result = gpdf_doc_page_tree(doc, &f);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_page_entry(doc, f, page, &entry_);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, entry_.dictionary, "Annots", &list);
  }
  if (result == GPDF_OK) {
    result = extended(doc, arena, list, 1, &items, &count);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_reference(arena, widget, &items[count]);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_array(arena, items, count + 1, &value);
  }
  if (result == GPDF_OK) {
    GPDF_Ref ref = entry_.ref;
    result = change(doc, arena, ref, ANNOTS, &value, 1);
    if (result == GPDF_OK) {
      result = gpdf_object_new_reference(arena, ref, &value);
    }
    if (result == GPDF_OK) {
      result = change(doc, arena, widget, PARENT, &value, 1);
    }
  }
  gpdf_doc_page_owned(doc, held);
  return result;
}

static GPDF_Result check_new(GPDF_Doc * doc, const GPDF_NewField * spec) {
  size_t pages = 0;
  size_t index = SIZE_MAX;
  GPDF_Result result;

  const bool signature = spec->type == GPDF_FIELD_SIGNATURE;

  if (spec->type == GPDF_FIELD_PUSH_BUTTON) {
    return GPDF_ERR_UNSUPPORTED;
  }
  if ((!signature && spec->type != GPDF_FIELD_TEXT &&
          spec->type != GPDF_FIELD_CHECK_BOX &&
          spec->type != GPDF_FIELD_RADIO && spec->type != GPDF_FIELD_COMBO &&
          spec->type != GPDF_FIELD_LIST) ||
      !spec->name || !spec->name[0] || strchr(spec->name, '.') ||
      !spec->widgets || !spec->widget_count ||
      (signature && spec->widget_count != 1) ||
      (spec->option_count && !spec->options)) {
    return GPDF_ERR_INVALID;
  }
  result = gpdf_doc_page_count(doc, &pages);
  for (size_t i = 0; result == GPDF_OK && i < spec->widget_count; i++) {
    const GPDF_NewWidget * w = &spec->widgets[i];
    double width = w->rect.right - w->rect.left;
    double height = w->rect.top - w->rect.bottom;
    /* A signature's widget may have no size, and is then not shown. */
    if (w->page >= pages || !(width > 0 || (signature && width == 0)) ||
        !(height > 0 || (signature && height == 0)) || !(width < 1e9) ||
        !(height < 1e9) || !(w->rect.left - w->rect.left == 0) ||
        !(w->rect.bottom - w->rect.bottom == 0) ||
        (w->export_value &&
            (!w->export_value[0] || !strcmp(w->export_value, "Off"))) ||
        (spec->type == GPDF_FIELD_RADIO && !w->export_value)) {
      result = GPDF_ERR_INVALID;
    }
  }
  for (size_t i = 0; result == GPDF_OK && i < spec->option_count; i++) {
    if (!spec->options[i]) {
      result = GPDF_ERR_INVALID;
    }
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_field_find(doc, spec->name, &index);
  }
  if (result == GPDF_OK && index != SIZE_MAX) {
    result = GPDF_ERR_INVALID;
  }
  return result;
}

/* The font `Helv` names, for a form that names none. */
static GPDF_Result resources(GPDF_Doc * doc, GPDF_Arena * arena) {
  static const char * const DR[] = {"DR"};
  Made m = {arena, {0}, {0}, 0, GPDF_OK};
  const GPDF_Object * form = NULL;
  const GPDF_Object * had = NULL;
  const GPDF_Object * made;
  GPDF_Ref font = {0, 0};
  GPDF_Result result = form_of(doc, &form);

  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, form, "DR", &had);
  }
  if (result != GPDF_OK || TYPE(had) != GPDF_OBJECT_NULL) {
    return result;
  }
  entry(&m, "Type", a_name(&m, "Font"));
  entry(&m, "Subtype", a_name(&m, "Type1"));
  entry(&m, "BaseFont", a_name(&m, "Helvetica"));
  entry(&m, "Encoding", a_name(&m, "WinAnsiEncoding"));
  made = a_dictionary(&m);
  if (m.result == GPDF_OK) {
    m.result = gpdf_doc_add(doc, made, &font);
  }
  entry(&m, "Helv", a_reference(&m, font));
  made = a_dictionary(&m);
  entry(&m, "Font", made);
  made = a_dictionary(&m);
  return m.result == GPDF_OK
      ? gpdf_doc_form_change(doc, arena, DR, &made, 1)
      : m.result;
}

GPDF_Result gpdf_doc_field_add(
    GPDF_Doc * doc, const GPDF_NewField * spec, size_t * index) {
  static const char * const KIDS[] = {"Kids"};
  static const char * const FIELDS[] = {"Fields"};
  GPDF_Arena * arena = NULL;
  Made m = {NULL, {0}, {0}, 0, GPDF_OK};
  const GPDF_Object ** kids = NULL;
  const GPDF_Object ** items = NULL;
  const GPDF_Object * made = NULL;
  const GPDF_Object * form = NULL;
  const GPDF_Object * list = NULL;
  GPDF_Ref field = {0, 0};
  size_t count = 0;
  uint32_t flags;
  bool button;
  GPDF_Result result;

  if (!doc || !spec) {
    return GPDF_ERR_INVALID;
  }
  result = check_new(doc, spec);
  if (result == GPDF_OK) {
    result = gpdf_arena_create(doc->allocator, &arena);
  }
  if (result != GPDF_OK) {
    return result;
  }
  button = spec->type == GPDF_FIELD_CHECK_BOX ||
      spec->type == GPDF_FIELD_RADIO;
  flags = spec->flags &
      ~(GPDF_FIELD_IS_RADIO | GPDF_FIELD_IS_PUSH_BUTTON |
          GPDF_FIELD_IS_COMBO);
  flags |= spec->type == GPDF_FIELD_RADIO ? GPDF_FIELD_IS_RADIO
      : spec->type == GPDF_FIELD_COMBO    ? GPDF_FIELD_IS_COMBO
                                          : 0;
  if (spec->type != GPDF_FIELD_CHECK_BOX && spec->type != GPDF_FIELD_RADIO &&
      spec->type != GPDF_FIELD_LIST && spec->type != GPDF_FIELD_COMBO) {
    flags &= ~GPDF_FIELD_MULTI_SELECT;
  }
  m.arena = arena;
  entry(&m, "T", a_text(doc, &m, spec->name));
  entry(&m, "FT",
      a_name(&m,
          button ? "Btn"
              : spec->type == GPDF_FIELD_TEXT      ? "Tx"
              : spec->type == GPDF_FIELD_SIGNATURE ? "Sig"
                                                   : "Ch"));
  entry(&m, "Ff", an_integer(&m, flags));
  if (spec->alternate_name) {
    entry(&m, "TU", a_text(doc, &m, spec->alternate_name));
  }
  if (!button && spec->type != GPDF_FIELD_SIGNATURE) {
    entry(&m, "DA",
        a_text(doc, &m,
            spec->default_appearance ? spec->default_appearance
                                     : "/Helv 0 Tf 0 g"));
  }
  if (spec->type == GPDF_FIELD_TEXT && spec->max_length) {
    entry(&m, "MaxLen", an_integer(&m, spec->max_length));
  }
  if (spec->type == GPDF_FIELD_COMBO || spec->type == GPDF_FIELD_LIST) {
    const GPDF_Object ** options = gpdf_arena_alloc(
        arena, (spec->option_count + 1) * sizeof *options);
    if (!options) {
      m.result = GPDF_ERR_OOM;
    }
    for (size_t i = 0; m.result == GPDF_OK && i < spec->option_count; i++) {
      options[i] = a_text(doc, &m, spec->options[i]);
    }
    entry(&m, "Opt", an_array(&m, options, spec->option_count));
  }
  /* A signature's field is its own widget: readers look for one object. */
  const bool merged = spec->type == GPDF_FIELD_SIGNATURE;
  if (merged) {
    const GPDF_NewWidget * w = &spec->widgets[0];
    const GPDF_Object * rect[4] = {NULL, NULL, NULL, NULL};
    const double sides[4] = {
        w->rect.left, w->rect.bottom, w->rect.right, w->rect.top};
    for (int side = 0; m.result == GPDF_OK && side < 4; side++) {
      m.result = gpdf_object_new_real(arena, sides[side], &rect[side]);
    }
    entry(&m, "Type", a_name(&m, "Annot"));
    entry(&m, "Subtype", a_name(&m, "Widget"));
    entry(&m, "Rect", an_array(&m, rect, 4));
    entry(&m, "F", an_integer(&m, 4));
  }
  made = a_dictionary(&m);
  result = m.result;
  if (result == GPDF_OK) {
    result = gpdf_doc_add(doc, made, &field);
  }
  if (result == GPDF_OK && merged) {
    result = place(doc, arena, spec->widgets[0].page, field);
  }
  kids = gpdf_arena_alloc(
      arena, (spec->widget_count + 1) * sizeof *kids);
  if (result == GPDF_OK && !kids) {
    result = GPDF_ERR_OOM;
  }
  for (size_t i = 0; result == GPDF_OK && !merged && i < spec->widget_count;
       i++) {
    const GPDF_NewWidget * w = &spec->widgets[i];
    const GPDF_Object * rect[4] = {NULL, NULL, NULL, NULL};
    const double sides[4] = {
        w->rect.left, w->rect.bottom, w->rect.right, w->rect.top};
    const GPDF_Object * states = NULL;
    GPDF_Ref widget = {0, 0};
    for (int side = 0; result == GPDF_OK && side < 4; side++) {
      result = gpdf_object_new_real(arena, sides[side], &rect[side]);
    }
    if (result == GPDF_OK && button) {
      GPDF_Ref on = {0, 0};
      GPDF_Ref off = {0, 0};
      result = appearance(doc, arena, sides[2] - sides[0],
          sides[3] - sides[1], true, &on);
      if (result == GPDF_OK) {
        result = appearance(doc, arena, sides[2] - sides[0],
            sides[3] - sides[1], false, &off);
      }
      if (result == GPDF_OK) {
        entry(&m, w->export_value ? w->export_value : "Yes",
            a_reference(&m, on));
        entry(&m, "Off", a_reference(&m, off));
        states = a_dictionary(&m);
        entry(&m, "N", states);
        states = a_dictionary(&m);
      }
    }
    if (result == GPDF_OK) {
      entry(&m, "Type", a_name(&m, "Annot"));
      entry(&m, "Subtype", a_name(&m, "Widget"));
      entry(&m, "Parent", a_reference(&m, field));
      entry(&m, "Rect", an_array(&m, rect, 4));
      entry(&m, "F", an_integer(&m, 4));
      if (button) {
        entry(&m, "AP", states);
        entry(&m, "AS", a_name(&m, "Off"));
      }
      made = a_dictionary(&m);
      result = m.result;
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_add(doc, made, &widget);
    }
    if (result == GPDF_OK) {
      result = gpdf_object_new_reference(arena, widget, &kids[i]);
    }
    if (result == GPDF_OK) {
      result = place(doc, arena, w->page, widget);
    }
  }
  if (result == GPDF_OK && !merged) {
    result =
        gpdf_object_new_array(arena, kids, spec->widget_count, &made);
  }
  if (result == GPDF_OK && !merged) {
    result = change(doc, arena, field, KIDS, &made, 1);
  }
  if (result == GPDF_OK && !button && spec->type != GPDF_FIELD_SIGNATURE) {
    result = resources(doc, arena);
  }
  if (result == GPDF_OK) {
    result = form_of(doc, &form);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, form, "Fields", &list);
  }
  if (result == GPDF_OK) {
    result = extended(doc, arena, list, 1, &items, &count);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_reference(arena, field, &items[count]);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_array(arena, items, count + 1, &made);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_form_change(doc, arena, FIELDS, &made, 1);
  }
  gpdf_arena_destroy(arena);
  if (result == GPDF_OK && index) {
    result = gpdf_doc_field_find(doc, spec->name, index);
  }
  return result;
}
