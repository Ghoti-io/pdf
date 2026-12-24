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
 * Destinations (12.3.2), named destinations and the outline (12.3.3).
 */

#include "shared.h"

#include "../object/internal.h"

#include <stdlib.h>
#include <string.h>

static bool name_is(const GPDF_Object * object, const char * name) {
  const uint8_t * bytes = NULL;
  size_t length = 0;
  return gpdf_object_name(object, &bytes, &length) == GPDF_OK &&
      length == strlen(name) && !memcmp(bytes, name, length);
}

/* ---- One destination --------------------------------------------------- */

static const struct {
  const char * name;
  GPDF_DestinationKind kind;
  unsigned numbers[4]; /* What follows the kind, in order. */
} KINDS[] = {
    {"XYZ", GPDF_DESTINATION_XYZ,
        {GPDF_DESTINATION_LEFT, GPDF_DESTINATION_TOP, GPDF_DESTINATION_ZOOM}},
    {"Fit", GPDF_DESTINATION_FIT, {0}},
    {"FitH", GPDF_DESTINATION_FITH, {GPDF_DESTINATION_TOP}},
    {"FitV", GPDF_DESTINATION_FITV, {GPDF_DESTINATION_LEFT}},
    {"FitR", GPDF_DESTINATION_FITR,
        {GPDF_DESTINATION_LEFT, GPDF_DESTINATION_BOTTOM,
            GPDF_DESTINATION_RIGHT, GPDF_DESTINATION_TOP}},
    {"FitB", GPDF_DESTINATION_FITB, {0}},
    {"FitBH", GPDF_DESTINATION_FITBH, {GPDF_DESTINATION_TOP}},
    {"FitBV", GPDF_DESTINATION_FITBV, {GPDF_DESTINATION_LEFT}},
};

static void no_destination(GPDF_Destination * out) {
  memset(out, 0, sizeof *out);
  out->page = GPDF_NO_PAGE;
}

/* `[page /Kind numbers...]`, or a dictionary whose /D is that. */
static GPDF_Result explicit_destination(
    GPDF_Doc * doc, const GPDF_Object * object, GPDF_Destination * out) {
  const GPDF_Object * page;
  const GPDF_Object * value = NULL;
  GPDF_Destination made;
  GPDF_Result result = GPDF_OK;
  int64_t number = 0;
  size_t i, k;

  no_destination(out);
  no_destination(&made);
  if (gpdf_object_type(object) == GPDF_OBJECT_DICTIONARY) {
    result = gpdf_doc_entry_of(doc, object, "D", &object);
  }
  if (result != GPDF_OK || gpdf_array_count(object) < 2) {
    return result;
  }
  result = gpdf_doc_item(doc, object, 1, &value);
  if (result != GPDF_OK) {
    return result;
  }
  for (k = 0; k < sizeof KINDS / sizeof KINDS[0]; k++) {
    if (name_is(value, KINDS[k].name)) {
      break;
    }
  }
  if (k == sizeof KINDS / sizeof KINDS[0]) {
    return GPDF_OK;
  }
  made.kind = KINDS[k].kind;
  for (i = 0; i < 4 && KINDS[k].numbers[i]; i++) {
    double n = 0;
    result = gpdf_doc_item(doc, object, 2 + i, &value);
    if (result != GPDF_OK) {
      return result;
    }
    if (gpdf_object_number(value, &n) != GPDF_OK) {
      continue;
    }
    made.given |= KINDS[k].numbers[i];
    switch (KINDS[k].numbers[i]) {
    case GPDF_DESTINATION_LEFT:
      made.left = n;
      break;
    case GPDF_DESTINATION_BOTTOM:
      made.bottom = n;
      break;
    case GPDF_DESTINATION_RIGHT:
      made.right = n;
      break;
    case GPDF_DESTINATION_TOP:
      made.top = n;
      break;
    default:
      /* A zoom of 0 means the same as none (12.3.2.2). */
      if (n == 0) {
        made.given &= ~GPDF_DESTINATION_ZOOM;
      }
      made.zoom = n;
      break;
    }
  }
  page = gpdf_array_get(object, 0);
  if (gpdf_object_reference(page, &made.page_ref) == GPDF_OK) {
    result = gpdf_doc_page_index(doc, made.page_ref, &made.page);
  } else if (gpdf_object_integer(page, &number) == GPDF_OK) {
    /* A page number, as a destination in another file has, is what some
     * writers give for this one. */
    size_t count = 0;
    result = gpdf_doc_page_count(doc, &count);
    if (result == GPDF_OK && number >= 0 && (uint64_t)number < count) {
      made.page = (size_t)number;
    }
  }
  if (result == GPDF_OK) {
    *out = made;
  }
  return result;
}

/* ---- Named destinations ------------------------------------------------ */

static GPDF_Result add_named(GPDF_Doc * doc, gpdf_Features * f,
    const GPDF_Object * name, const GPDF_Object * value,
    bool from_dictionary) {
  const GPDF_Object * object = NULL;
  const uint8_t * bytes = NULL;
  size_t length = 0;
  uint8_t * kept;
  gpdf_Named named;
  GPDF_Result result;

  memset(&named, 0, sizeof named);
  if (from_dictionary) {
    result = gpdf_object_name(name, &bytes, &length);
  } else {
    result = gpdf_object_string(name, &bytes, &length);
  }
  if (result != GPDF_OK) {
    return gpdf_doc_fault(doc, GPDF_DIAG_TREE_BROKEN);
  }
  result = gpdf_doc_get(doc, value ? value : doc->null, &object);
  if (result == GPDF_OK) {
    result = explicit_destination(doc, object, &named.destination);
  }
  if (result != GPDF_OK) {
    return result;
  }
  kept = gpdf_arena_alloc(f->arena, length + 1);
  if (!kept) {
    return GPDF_ERR_OOM;
  }
  memcpy(kept, bytes, length);
  kept[length] = 0;
  result = gpdf_grow(doc, &f->named, &f->named_capacity,
      f->named_count, sizeof *f->named);
  if (result != GPDF_OK) {
    return result;
  }
  named.name = kept;
  named.length = length;
  named.from_dictionary = from_dictionary;
  f->named[f->named_count++] = named;
  return GPDF_OK;
}

static GPDF_Result named_entry(GPDF_Doc * doc, void * context,
    const GPDF_Object * key, const GPDF_Object * value) {
  return add_named(doc, context, key, value, false);
}

static int compare_named(const void * a, const void * b) {
  const gpdf_Named * x = a;
  const gpdf_Named * y = b;
  int order =
      gpdf_bytes_compare(x->name, x->length, y->name, y->length);
  if (order) {
    return order;
  }
  if (x->from_dictionary != y->from_dictionary) {
    return x->from_dictionary ? 1 : -1;
  }
  /* Two of a name from one place are ordered by where they go. */
  return x->destination.page < y->destination.page
      ? -1
      : x->destination.page > y->destination.page;
}

static GPDF_Result named(GPDF_Doc * doc, gpdf_Features ** out) {
  gpdf_Features * f = NULL;
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * dictionary = NULL;
  const GPDF_Object * names = NULL;
  const GPDF_Object * tree = NULL;
  GPDF_Result result = gpdf_doc_features(doc, &f);
  size_t i;

  if (result != GPDF_OK) {
    return result;
  }
  *out = f;
  if (doc->encrypted) {
    return gpdf_doc_refuse(
        doc, GPDF_ERR_UNSUPPORTED, GPDF_DIAG_ENCRYPTED, 0);
  }
  if (f->have_named) {
    return GPDF_OK;
  }
  f->named_count = 0;
  result = gpdf_doc_catalog(doc, &catalog);
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, catalog, "Dests", &dictionary);
  }
  for (i = 0;
      result == GPDF_OK && i < gpdf_dictionary_count(dictionary); i++) {
    result = add_named(doc, f, gpdf_dictionary_key(dictionary, i),
        gpdf_dictionary_value(dictionary, i), true);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, catalog, "Names", &names);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, names, "Dests", &tree);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_tree(doc, tree, "Names", named_entry, f);
  }
  if (result == GPDF_OK) {
    if (f->named_count) {
      qsort(f->named, f->named_count, sizeof *f->named, compare_named);
    }
    f->have_named = true;
  }
  return result;
}

/* A name is looked for in /Dests first and a string in the name tree. */
static const gpdf_Named * find_named(const gpdf_Features * f,
    const uint8_t * bytes, size_t length, bool is_name) {
  const gpdf_Named * other = NULL;
  size_t low = 0;
  size_t high = f->named_count;

  while (low < high) {
    size_t middle = low + (high - low) / 2;
    if (gpdf_bytes_compare(f->named[middle].name, f->named[middle].length,
            bytes, length) < 0) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  for (; low < f->named_count &&
      !gpdf_bytes_compare(
          f->named[low].name, f->named[low].length, bytes, length);
      low++) {
    if (f->named[low].from_dictionary == is_name) {
      return &f->named[low];
    }
    if (!other) {
      other = &f->named[low];
    }
  }
  return other;
}

GPDF_Result gpdf_doc_destination(
    GPDF_Doc * doc, const GPDF_Object * object, GPDF_Destination * out) {
  const uint8_t * bytes = NULL;
  size_t length = 0;
  GPDF_Result result;
  bool is_name;

  if (!doc || !object || !out) {
    return GPDF_ERR_INVALID;
  }
  no_destination(out);
  if (doc->encrypted) {
    return gpdf_doc_refuse(
        doc, GPDF_ERR_UNSUPPORTED, GPDF_DIAG_ENCRYPTED, 0);
  }
  result = gpdf_doc_get(doc, object, &object);
  if (result != GPDF_OK) {
    return result;
  }
  is_name = gpdf_object_name(object, &bytes, &length) == GPDF_OK;
  if (is_name || gpdf_object_string(object, &bytes, &length) == GPDF_OK) {
    gpdf_Features * f = NULL;
    const gpdf_Named * found;
    result = named(doc, &f);
    if (result != GPDF_OK) {
      return result;
    }
    found = find_named(f, bytes, length, is_name);
    if (found) {
      *out = found->destination;
    }
    return GPDF_OK;
  }
  return explicit_destination(doc, object, out);
}

GPDF_Result gpdf_doc_named_count(GPDF_Doc * doc, size_t * out) {
  gpdf_Features * f = NULL;
  GPDF_Result result;
  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  result = named(doc, &f);
  if (result == GPDF_OK) {
    *out = f->named_count;
  }
  return result;
}

GPDF_Result gpdf_doc_named_destination(GPDF_Doc * doc, size_t index,
    const uint8_t ** name, size_t * length, GPDF_Destination * destination) {
  gpdf_Features * f = NULL;
  GPDF_Result result;
  if (!doc || !name || !length || !destination) {
    return GPDF_ERR_INVALID;
  }
  result = named(doc, &f);
  if (result != GPDF_OK) {
    return result;
  }
  if (index >= f->named_count) {
    return GPDF_ERR_INVALID;
  }
  *name = f->named[index].name;
  *length = f->named[index].length;
  *destination = f->named[index].destination;
  return GPDF_OK;
}

/* ---- The outline ------------------------------------------------------- */

static GPDF_Result colour(
    GPDF_Doc * doc, const GPDF_Object * item, double * out) {
  const GPDF_Object * array = NULL;
  GPDF_Result result = gpdf_doc_entry_of(doc, item, "C", &array);
  size_t i;
  for (i = 0;
      result == GPDF_OK && gpdf_array_count(array) == 3 && i < 3; i++) {
    const GPDF_Object * value = NULL;
    double n = 0;
    result = gpdf_doc_item(doc, array, i, &value);
    if (result == GPDF_OK && gpdf_object_number(value, &n) == GPDF_OK) {
      out[i] = n < 0 ? 0 : n > 1 ? 1 : n;
    }
  }
  return result;
}

/* What an outline item does when chosen: its /Dest, or its action. */
static GPDF_Result act(GPDF_Doc * doc, gpdf_Features * f,
    const GPDF_Object * object, GPDF_OutlineItem * item) {
  const GPDF_Object * dest = gpdf_dictionary_find(object, "Dest");
  const GPDF_Object * action = NULL;
  const GPDF_Object * type = NULL;
  const GPDF_Object * uri = NULL;
  const uint8_t * bytes = NULL;
  size_t length = 0;
  uint8_t * kept;
  GPDF_Result result;

  if (dest) {
    return gpdf_doc_destination(doc, dest, &item->destination);
  }
  result = gpdf_doc_entry_of(doc, object, "A", &action);
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, action, "S", &type);
  }
  if (result != GPDF_OK ||
      gpdf_object_name(type, &bytes, &length) != GPDF_OK) {
    return result;
  }
  kept = gpdf_arena_alloc(f->arena, length + 1);
  if (!kept) {
    return GPDF_ERR_OOM;
  }
  memcpy(kept, bytes, length);
  kept[length] = 0;
  item->action = (const char *)kept;
  if (name_is(type, "GoTo")) {
    const GPDF_Object * where = gpdf_dictionary_find(action, "D");
    return where ? gpdf_doc_destination(doc, where, &item->destination)
                 : GPDF_OK;
  }
  if (!name_is(type, "URI")) {
    return GPDF_OK;
  }
  result = gpdf_doc_entry_of(doc, action, "URI", &uri);
  if (result != GPDF_OK ||
      gpdf_object_string(uri, &bytes, &length) != GPDF_OK) {
    return result;
  }
  kept = gpdf_arena_alloc(f->arena, length + 1);
  if (!kept) {
    return GPDF_ERR_OOM;
  }
  memcpy(kept, bytes, length);
  kept[length] = 0;
  item->uri = kept;
  item->uri_length = length;
  return GPDF_OK;
}

static GPDF_Result add_item(GPDF_Doc * doc, gpdf_Features * f,
    const GPDF_Object * object, uint32_t level, GPDF_Ref ref) {
  const GPDF_Object * value = NULL;
  GPDF_OutlineItem item;
  GPDF_Result result;
  int64_t number = 0;

  if (f->outline_count >= doc->limits.max_objects) {
    return gpdf_doc_refuse(doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_ENTRIES, 0);
  }
  memset(&item, 0, sizeof item);
  item.level = level;
  item.ref = ref;
  item.destination.page = GPDF_NO_PAGE;
  result = gpdf_doc_entry_of(doc, object, "Title", &value);
  if (result == GPDF_OK) {
    result = gpdf_doc_text(doc, value, &item.title, &item.title_length);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, object, "Count", &value);
  }
  if (result == GPDF_OK) {
    item.open = gpdf_object_integer(value, &number) == GPDF_OK && number > 0;
    result = gpdf_doc_entry_of(doc, object, "F", &value);
  }
  if (result == GPDF_OK) {
    number = 0;
    (void)gpdf_object_integer(value, &number);
    item.italic = (number & 1) != 0;
    item.bold = (number & 2) != 0;
    result = colour(doc, object, item.color);
  }
  if (result == GPDF_OK) {
    result = act(doc, f, object, &item);
  }
  if (result == GPDF_OK) {
    result = gpdf_grow(doc, &f->outline, &f->outline_capacity,
        f->outline_count, sizeof *f->outline);
  }
  if (result == GPDF_OK) {
    f->outline[f->outline_count++] = item;
  }
  return result;
}

static GPDF_Result walk_outline(GPDF_Doc * doc, gpdf_Features * f) {
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * root = NULL;
  const GPDF_Object * next;
  const GPDF_Object ** stack = NULL; /* The `/Next` of each item gone into. */
  size_t capacity = 0;
  size_t depth = 0;
  gpdf_Visited visited;
  GPDF_Result result;

  result = gpdf_doc_catalog(doc, &catalog);
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, catalog, "Outlines", &root);
  }
  if (result != GPDF_OK) {
    return result;
  }
  result = gpdf_visited_start(doc, &visited);
  if (result != GPDF_OK) {
    return result;
  }
  next = gpdf_dictionary_find(root, "First");
  while (result == GPDF_OK) {
    const GPDF_Object * object = NULL;
    const GPDF_Object * first;
    const GPDF_Object * after;
    GPDF_Ref ref = {0, 0};

    if (!next) {
      if (!depth) {
        break;
      }
      next = stack[--depth];
      continue;
    }
    (void)gpdf_object_reference(next, &ref);
    if (gpdf_visited(&visited, next)) {
      result = gpdf_doc_fault(doc, GPDF_DIAG_TREE_CYCLE);
      next = NULL;
      continue;
    }
    result = gpdf_doc_reach(doc, next, &object);
    if (result != GPDF_OK) {
      break;
    }
    if (gpdf_object_type(object) != GPDF_OBJECT_DICTIONARY) {
      result = gpdf_doc_fault(doc, GPDF_DIAG_TREE_BROKEN);
      next = NULL;
      continue;
    }
    result = add_item(doc, f, object, (uint32_t)depth, ref);
    if (result != GPDF_OK) {
      break;
    }
    first = gpdf_dictionary_find(object, "First");
    after = gpdf_dictionary_find(object, "Next");
    if (!first) {
      next = after;
    } else if (depth >= doc->limits.max_nesting) {
      result = gpdf_doc_refuse(
          doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_NESTING, 0);
    } else {
      result = gpdf_grow(
          doc, &stack, &capacity, depth, sizeof *stack);
      if (result == GPDF_OK) {
        stack[depth++] = after;
        next = first;
      }
    }
  }
  doc->allocator->free_fn(doc->allocator->ctx, (void *)stack);
  gpdf_visited_end(doc, &visited);
  return result;
}

static GPDF_Result outline(GPDF_Doc * doc, gpdf_Features ** out) {
  gpdf_Features * f = NULL;
  GPDF_Result result = gpdf_doc_features(doc, &f);

  if (result != GPDF_OK) {
    return result;
  }
  *out = f;
  if (doc->encrypted) {
    return gpdf_doc_refuse(
        doc, GPDF_ERR_UNSUPPORTED, GPDF_DIAG_ENCRYPTED, 0);
  }
  if (f->have_outline) {
    return GPDF_OK;
  }
  f->outline_count = 0;
  result = walk_outline(doc, f);
  f->have_outline = result == GPDF_OK;
  return result;
}

GPDF_Result gpdf_doc_outline_count(GPDF_Doc * doc, size_t * out) {
  gpdf_Features * f = NULL;
  GPDF_Result result;
  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  result = outline(doc, &f);
  if (result == GPDF_OK) {
    *out = f->outline_count;
  }
  return result;
}

GPDF_Result gpdf_doc_outline_item(
    GPDF_Doc * doc, size_t index, const GPDF_OutlineItem ** out) {
  gpdf_Features * f = NULL;
  GPDF_Result result;
  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  result = outline(doc, &f);
  if (result != GPDF_OK) {
    return result;
  }
  if (index >= f->outline_count) {
    return GPDF_ERR_INVALID;
  }
  *out = &f->outline[index];
  return GPDF_OK;
}
