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
 * @file carry.c
 *
 * What a document says about its pages, carried with them: the form (12.7),
 * named destinations (12.3.2.3), outline items (12.3.3), layers (8.11), the
 * structure tree (14.7) and embedded files (7.11.4).
 *
 * gpdf_carry_plan() reads both documents, settles every collision of names and
 * marks what must not be followed.  gpdf_carry_begin() builds what can be
 * built from the source as it is; gpdf_carry_finish() does what needs the
 * copies.  Trees of names and numbers are written as one node.
 */

#include "../object/internal.h"
#include "../object/lex.h"
#include "import.h"

#include <ghoti.io/pdf/edit.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Objects ----------------------------------------------------------- */

#define TYPE(object) gpdf_object_type(object)

static bool is_name(const GPDF_Object * object, const char * name) {
  const uint8_t * bytes = NULL;
  size_t length = 0;
  return gpdf_object_name(object, &bytes, &length) == GPDF_OK &&
      length == strlen(name) && !memcmp(bytes, name, length);
}

/* The order of two strings or names by their bytes. */
static int compare_text(const GPDF_Object * a, const GPDF_Object * b) {
  size_t x = a->as.text.length;
  size_t y = b->as.text.length;
  size_t n = x < y ? x : y;
  int order = n ? memcmp(a->as.text.bytes, b->as.text.bytes, n) : 0;
  return order ? order : (x > y) - (x < y);
}

static bool is_text(const GPDF_Object * object) {
  return TYPE(object) == GPDF_OBJECT_STRING || TYPE(object) == GPDF_OBJECT_NAME;
}

/* A string or name of either document that outlasts a trim of the source. */
static GPDF_Result keep(gpdf_Import * im, const GPDF_Object * value,
    const GPDF_Object ** out) {
  return gpdf_object_copy(im->scratch, value, 0, out);
}

/* The slot of the source a value refers to, or SIZE_MAX. */
static size_t slot_of(gpdf_Import * im, const GPDF_Object * value) {
  GPDF_Ref ref = {0, 0};
  size_t slot;
  if (gpdf_object_reference(value, &ref) != GPDF_OK) {
    return SIZE_MAX;
  }
  slot = gpdf_doc_named(im->src, ref);
  return slot == im->src->slot_count ? SIZE_MAX : slot;
}

/* A name's bytes as a key, in the scratch arena. */
static const char * terminated(gpdf_Import * im, const GPDF_Object * name) {
  char * made = gpdf_arena_alloc(im->scratch, name->as.text.length + 1);
  if (made) {
    if (name->as.text.length) {
      memcpy(made, name->as.text.bytes, name->as.text.length);
    }
    made[name->as.text.length] = 0;
  }
  return made;
}

static GPDF_Result number(gpdf_Import * im, int64_t value,
    const GPDF_Object ** out) {
  return gpdf_object_new_integer(im->dst->edits, value, out);
}

static GPDF_Result reference(gpdf_Import * im, GPDF_Ref ref,
    const GPDF_Object ** out) {
  return gpdf_object_new_reference(im->dst->edits, ref, out);
}

/* A dictionary in the destination's changes with keys set or removed. */
static GPDF_Result with(gpdf_Import * im, const GPDF_Object * dictionary,
    const char * const * keys, const GPDF_Object * const * values,
    size_t count, const GPDF_Object ** out) {
  return gpdf_dictionary_with(
      im->dst, im->dst->edits, dictionary, keys, values, count, out);
}

static GPDF_Result with_one(gpdf_Import * im, const GPDF_Object * dictionary,
    const char * key, const GPDF_Object * value, const GPDF_Object ** out) {
  return with(im, dictionary, &key, &value, 1, out);
}

/* Items gathered for an array of the destination. */
typedef struct List {
  const GPDF_Object ** items;
  size_t count;
  size_t capacity;
} List;

static GPDF_Result push(
    gpdf_Import * im, List * list, const GPDF_Object * item) {
  GPDF_Result result = gpdf_grow(
      im->dst, &list->items, &list->capacity, list->count, sizeof *list->items);
  if (result == GPDF_OK) {
    list->items[list->count++] = item;
  }
  return result;
}

static void list_free(gpdf_Import * im, List * list) {
  im->dst->allocator->free_fn(im->dst->allocator->ctx, (void *)list->items);
  memset(list, 0, sizeof *list);
}

/* The items of an array of the destination, or the one value that is there. */
static GPDF_Result push_had(
    gpdf_Import * im, List * list, const GPDF_Object * value) {
  const GPDF_Object * followed = NULL;
  GPDF_Result result = gpdf_doc_reach(im->dst, value, &followed);
  if (result != GPDF_OK) {
    return result;
  }
  if (TYPE(followed) != GPDF_OBJECT_ARRAY) {
    return TYPE(followed) == GPDF_OBJECT_NULL ? GPDF_OK
                                              : push(im, list, value);
  }
  for (size_t i = 0; result == GPDF_OK && i < gpdf_array_count(followed); i++) {
    result = push(im, list, gpdf_array_get(followed, i));
  }
  return result;
}

static GPDF_Result array_of(
    gpdf_Import * im, const List * list, const GPDF_Object ** out) {
  return gpdf_object_new_array(im->dst->edits, list->items, list->count, out);
}

/* ---- Names ------------------------------------------------------------- */

static GPDF_Result add_name(gpdf_Import * im, gpdf_Names * names,
    const GPDF_Object * name, const GPDF_Object * value) {
  GPDF_Result result = gpdf_grow(im->dst, &names->items, &names->capacity,
      names->count, sizeof *names->items);
  if (result == GPDF_OK) {
    gpdf_Name * item = &names->items[names->count];
    memset(item, 0, sizeof *item);
    item->value = value;
    result = keep(im, name, &item->name);
    if (result == GPDF_OK) {
      item->to = item->name;
      item->add = true;
      names->count++;
    }
  }
  return result;
}

static int compare_names(const void * a, const void * b) {
  return compare_text(
      ((const gpdf_Name *)a)->name, ((const gpdf_Name *)b)->name);
}

static void sort_names(gpdf_Names * names) {
  if (names->count) {
    qsort(names->items, names->count, sizeof *names->items, compare_names);
  }
}

static const gpdf_Name * find(
    const gpdf_Names * names, const GPDF_Object * wanted) {
  gpdf_Name key = {wanted, NULL, NULL, false};
  return names->count ? bsearch(&key, names->items, names->count,
             sizeof *names->items, compare_names)
                      : NULL;
}

/*
 * A name with `_n` at its end, or before its last dot where it is a file's; in
 * UTF-16 where the name is.
 */
static GPDF_Result suffixed(gpdf_Import * im, const GPDF_Object * name,
    unsigned n, bool file, const GPDF_Object ** out) {
  const uint8_t * bytes = name->as.text.bytes;
  size_t length = name->as.text.length;
  bool wide = length >= 2 && bytes[0] == 0xfe && bytes[1] == 0xff;
  char tail[16];
  size_t extra = (size_t)snprintf(tail, sizeof tail, "_%u", n);
  size_t at = length;
  uint8_t * made =
      im->dst->allocator->malloc_fn(im->dst->allocator->ctx, length + 32);
  GPDF_Result result;
  size_t size;

  if (!made) {
    return GPDF_ERR_OOM;
  }
  for (size_t i = length; file && !wide && i > 1; i--) {
    if (bytes[i - 1] == '.') {
      at = i - 1;
      break;
    }
  }
  if (at) {
    memcpy(made, bytes, at);
  }
  size = at;
  for (size_t i = 0; i < extra; i++) {
    if (wide) {
      made[size++] = 0;
    }
    made[size++] = (uint8_t)tail[i];
  }
  if (length > at) {
    memcpy(made + size, bytes + at, length - at);
    size += length - at;
  }
  result = TYPE(name) == GPDF_OBJECT_NAME
      ? gpdf_object_new_name(im->scratch, made, size, out)
      : gpdf_object_new_string(im->scratch, made, size, out);
  im->dst->allocator->free_fn(im->dst->allocator->ctx, made);
  return result;
}

static GPDF_Result refuse(gpdf_Import * im) {
  return gpdf_doc_refuse(
      im->dst, GPDF_ERR_INVALID, GPDF_DIAG_COLLISION, 0);
}

/*
 * A name neither document uses, made from `name`.  Those already given are
 * remembered in `given`, so that two cannot come to the same.
 */
static GPDF_Result fresh(gpdf_Import * im, const gpdf_Names * theirs,
    const gpdf_Names * ours, gpdf_Names * given, const GPDF_Object * name,
    bool file, const GPDF_Object ** out) {
  for (unsigned n = 2;; n++) {
    const GPDF_Object * candidate = NULL;
    GPDF_Result result = suffixed(im, name, n, file, &candidate);
    if (result != GPDF_OK) {
      return result;
    }
    if (n > im->dst->limits.max_objects) {
      return GPDF_ERR_LIMIT;
    }
    if (find(theirs, candidate) || find(ours, candidate)) {
      continue;
    }
    size_t k = 0;
    while (k < given->count && compare_text(given->items[k].name, candidate)) {
      k++;
    }
    if (k < given->count) {
      continue;
    }
    result = add_name(im, given, candidate, NULL);
    if (result == GPDF_OK) {
      *out = given->items[given->count - 1].name;
    }
    return result;
  }
}

/*
 * Settle each of the source's names against the destination's: both sorted.
 * A name the source does not add is left alone.
 */
static GPDF_Result settle(gpdf_Import * im, gpdf_Names * theirs,
    const gpdf_Names * ours, GPDF_Collision collision, bool file) {
  gpdf_Names given = {0};
  GPDF_Result result = GPDF_OK;

  for (size_t i = 0; result == GPDF_OK && i < theirs->count; i++) {
    gpdf_Name * name = &theirs->items[i];
    if (!name->add || !find(ours, name->name)) {
      continue;
    }
    if (collision == GPDF_COLLISION_REFUSE) {
      result = refuse(im);
    } else if (collision == GPDF_COLLISION_KEEP) {
      name->add = false;
    } else {
      result = fresh(im, theirs, ours, &given, name->name, file, &name->to);
    }
  }
  im->dst->allocator->free_fn(im->dst->allocator->ctx, given.items);
  return result;
}

static void names_free(gpdf_Import * im, gpdf_Names * names) {
  im->dst->allocator->free_fn(im->dst->allocator->ctx, names->items);
  memset(names, 0, sizeof *names);
}

typedef struct Gather {
  gpdf_Import * im;
  gpdf_Names * names;
} Gather;

static GPDF_Result gather_entry(GPDF_Doc * doc, void * context,
    const GPDF_Object * key, const GPDF_Object * value) {
  Gather * gather = context;
  (void)doc;
  return TYPE(key) == GPDF_OBJECT_STRING
      ? add_name(gather->im, gather->names, key, value)
      : GPDF_OK;
}

/* The entries of a name tree of a document's catalog, under /Names. */
static GPDF_Result tree_names(gpdf_Import * im, GPDF_Doc * doc,
    const char * tree, gpdf_Names * out) {
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * names = NULL;
  const GPDF_Object * root = NULL;
  Gather gather = {im, out};
  GPDF_Result result = gpdf_doc_catalog(doc, &catalog);

  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, catalog, "Names", &names);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, names, tree, &root);
  }
  if (result == GPDF_OK && TYPE(root) == GPDF_OBJECT_DICTIONARY) {
    result = gpdf_doc_tree(doc, root, "Names", gather_entry, &gather);
  }
  sort_names(out);
  return result;
}

/* The entries of a dictionary of names. */
static GPDF_Result dictionary_names(
    gpdf_Import * im, const GPDF_Object * dictionary, gpdf_Names * out) {
  GPDF_Result result = GPDF_OK;
  for (size_t i = 0;
      result == GPDF_OK && i < gpdf_dictionary_count(dictionary); i++) {
    result = add_name(im, out, gpdf_dictionary_key(dictionary, i),
        gpdf_dictionary_value(dictionary, i));
  }
  sort_names(out);
  return result;
}

typedef struct Pair {
  const GPDF_Object * key;
  const GPDF_Object * value;
} Pair;

static int compare_pairs(const void * a, const void * b) {
  return compare_text(((const Pair *)a)->key, ((const Pair *)b)->key);
}

/* What a name stands for, a destination by page number made one by page. */
static GPDF_Result named_value(gpdf_Import * im, const GPDF_Object * value,
    const GPDF_Object ** out) {
  const GPDF_Object * followed = NULL;
  int64_t page = 0;
  GPDF_Result result = gpdf_doc_reach(im->src, value, &followed);

  if (result == GPDF_OK && TYPE(followed) == GPDF_OBJECT_ARRAY &&
      gpdf_object_integer(gpdf_array_get(followed, 0), &page) == GPDF_OK) {
    return gpdf_import_destination(im, followed, out);
  }
  return result == GPDF_OK ? gpdf_import_value(im, value, out) : result;
}

/*
 * A name tree of the destination with the source's names added, as one node;
 * `*out` stays NULL when there is nothing to add.
 */
static GPDF_Result join_tree(gpdf_Import * im, const char * tree,
    const gpdf_Names * theirs, const GPDF_Object ** out) {
  gpdf_Names ours = {0};
  Pair * pairs = NULL;
  const GPDF_Object ** flat = NULL;
  const GPDF_Object * array = NULL;
  size_t adding = 0;
  size_t made = 0;
  GPDF_Result result;

  for (size_t i = 0; i < theirs->count; i++) {
    adding += theirs->items[i].add;
  }
  if (!adding) {
    return GPDF_OK;
  }
  result = tree_names(im, im->dst, tree, &ours);
  if (result == GPDF_OK) {
    pairs = im->dst->allocator->malloc_fn(
        im->dst->allocator->ctx, (ours.count + adding) * sizeof *pairs);
    flat = im->dst->allocator->malloc_fn(
        im->dst->allocator->ctx, (ours.count + adding) * 2 * sizeof *flat);
    result = pairs && flat ? GPDF_OK : GPDF_ERR_OOM;
  }
  for (size_t i = 0; result == GPDF_OK && i < ours.count; i++) {
    pairs[made].key = ours.items[i].name;
    pairs[made++].value = ours.items[i].value;
  }
  for (size_t i = 0; result == GPDF_OK && i < theirs->count; i++) {
    if (theirs->items[i].add) {
      pairs[made].key = theirs->items[i].to;
      result =
          named_value(im, theirs->items[i].value, &pairs[made++].value);
    }
  }
  if (result == GPDF_OK) {
    qsort(pairs, made, sizeof *pairs, compare_pairs);
    for (size_t i = 0; i < made; i++) {
      flat[2 * i] = pairs[i].key;
      flat[2 * i + 1] = pairs[i].value;
    }
    result = gpdf_object_new_array(im->dst->edits, flat, made * 2, &array);
  }
  if (result == GPDF_OK) {
    result = with_one(im, NULL, "Names", array, out);
  }
  im->dst->allocator->free_fn(im->dst->allocator->ctx, pairs);
  im->dst->allocator->free_fn(im->dst->allocator->ctx, (void *)flat);
  names_free(im, &ours);
  return result;
}

/* Both documents' catalogs. */
static GPDF_Result entry_in(
    GPDF_Doc * doc, const char * key, const GPDF_Object ** out) {
  const GPDF_Object * catalog = NULL;
  GPDF_Result result = gpdf_doc_catalog(doc, &catalog);
  return result == GPDF_OK ? gpdf_doc_entry_of(doc, catalog, key, out)
                           : result;
}

/* ---- The form ---------------------------------------------------------- */

/* Whether a field has a widget that comes; marks those that have none. */
static GPDF_Result walk_field(
    gpdf_Import * im, const GPDF_Object * item, unsigned depth, bool * out) {
  size_t slot = slot_of(im, item);
  const GPDF_Object * field = NULL;
  const GPDF_Object * kids = NULL;
  GPDF_Result result;
  bool comes;

  *out = false;
  if (slot == SIZE_MAX || (im->flags[slot] & GPDF_AT_FIELD)) {
    return GPDF_OK;
  }
  if (depth >= im->src->limits.max_nesting) {
    return gpdf_doc_refuse(
        im->src, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_NESTING, 0);
  }
  im->flags[slot] |= GPDF_AT_FIELD;
  comes = im->whole || (im->flags[slot] & GPDF_AT_ON_PAGE);
  result = gpdf_doc_reach(im->src, item, &field);
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->src, field, "Kids", &kids);
  }
  for (size_t i = 0; result == GPDF_OK && i < gpdf_array_count(kids); i++) {
    bool kid = false;
    result = walk_field(im, gpdf_array_get(kids, i), depth + 1, &kid);
    comes = comes || kid;
  }
  if (result == GPDF_OK && !comes && !im->map[slot]) {
    im->map[slot] = GPDF_EXCLUDED;
  }
  *out = comes;
  return result;
}

static GPDF_Result field_names(
    gpdf_Import * im, const GPDF_Object * form, gpdf_Names * out) {
  const GPDF_Object * fields = NULL;
  GPDF_Result result = gpdf_doc_entry_of(im->dst, form, "Fields", &fields);

  for (size_t i = 0; result == GPDF_OK && i < gpdf_array_count(fields); i++) {
    const GPDF_Object * field = NULL;
    const GPDF_Object * name = NULL;
    result = gpdf_doc_item(im->dst, fields, i, &field);
    if (result == GPDF_OK) {
      result = gpdf_doc_entry_of(im->dst, field, "T", &name);
    }
    if (result == GPDF_OK && TYPE(name) == GPDF_OBJECT_STRING) {
      result = add_name(im, out, name, NULL);
    }
  }
  sort_names(out);
  return result;
}

/* The default appearance and quadding roots inherit from their form. */
static GPDF_Result form_default(gpdf_Import * im, const GPDF_Object * ours,
    const GPDF_Object * theirs, const char * key, const GPDF_Object ** out) {
  const GPDF_Object * a = NULL;
  const GPDF_Object * b = NULL;
  GPDF_Result result = gpdf_doc_entry_of(im->src, theirs, key, &a);

  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->dst, ours, key, &b);
  }
  *out = NULL;
  if (result != GPDF_OK || TYPE(a) == GPDF_OBJECT_NULL) {
    return result;
  }
  if (TYPE(a) == GPDF_OBJECT_STRING && TYPE(b) == GPDF_OBJECT_STRING &&
      !compare_text(a, b)) {
    return GPDF_OK;
  }
  return gpdf_object_copy(
      im->scratch, a, im->dst->limits.max_nesting, out);
}

/* ---- Names of the default resources ------------------------------------- */

static const char * const RESOURCES[GPDF_APPEARANCE_RESOURCES] = {
    "Font", "ExtGState", "ColorSpace", "Pattern"};

/*
 * Where both forms have a resource of one name and they differ, the source's
 * is given another, which its /DA strings are then written with.
 */
static GPDF_Result plan_resources(
    gpdf_Import * im, const GPDF_Object * ours, const GPDF_Object * theirs) {
  const GPDF_Object * a = NULL;
  const GPDF_Object * b = NULL;
  GPDF_Result result = gpdf_doc_entry_of(im->src, theirs, "DR", &a);

  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->dst, ours, "DR", &b);
  }
  for (int c = 0; result == GPDF_OK && c < GPDF_APPEARANCE_RESOURCES; c++) {
    const GPDF_Object * x = NULL;
    const GPDF_Object * y = NULL;
    gpdf_Names have = {0};
    gpdf_Names coming = {0};
    gpdf_Names given = {0};
    result = gpdf_doc_entry_of(im->src, a, RESOURCES[c], &x);
    if (result == GPDF_OK) {
      result = gpdf_doc_entry_of(im->dst, b, RESOURCES[c], &y);
    }
    if (result == GPDF_OK && TYPE(x) == GPDF_OBJECT_DICTIONARY &&
        TYPE(y) == GPDF_OBJECT_DICTIONARY) {
      result = dictionary_names(im, x, &coming);
      if (result == GPDF_OK) {
        result = dictionary_names(im, y, &have);
      }
    }
    for (size_t i = 0; result == GPDF_OK && i < coming.count; i++) {
      const char * key = terminated(im, coming.items[i].name);
      const GPDF_Object * other;
      const GPDF_Object * to = NULL;
      bool same = false;
      if (!key) {
        result = GPDF_ERR_OOM;
        break;
      }
      other = gpdf_dictionary_find(y, key);
      if (!other) {
        continue;
      }
      result = gpdf_import_equal(im, coming.items[i].value, other, &same);
      if (result == GPDF_OK && !same) {
        result = fresh(im, &coming, &have, &given, coming.items[i].name,
            false, &to);
        if (result == GPDF_OK) {
          result = add_name(
              im, &im->resources[c], coming.items[i].name, NULL);
        }
        if (result == GPDF_OK) {
          im->resources[c].items[im->resources[c].count - 1].to = to;
          im->renaming = true;
        }
      }
    }
    sort_names(&im->resources[c]);
    names_free(im, &have);
    names_free(im, &coming);
    im->dst->allocator->free_fn(im->dst->allocator->ctx, given.items);
  }
  return result;
}

/* A byte of a name as it is written, `#xx` where it has to be. */
static size_t write_name_byte(uint8_t * out, uint8_t c) {
  static const char HEX[] = "0123456789ABCDEF";
  if (c > 32 && c < 127 && c != '#' && gpdf_is_regular(c)) {
    out[0] = c;
    return 1;
  }
  out[0] = '#';
  out[1] = (uint8_t)HEX[c >> 4];
  out[2] = (uint8_t)HEX[c & 15];
  return 3;
}

/* The category an operator takes a resource's name from, or -1. */
static int category_of(const gpdf_Token * token) {
  static const struct {
    const char * word;
    int category;
  } OPERATORS[] = {{"Tf", 0}, {"gs", 1}, {"cs", 2}, {"CS", 2}, {"scn", 3},
      {"SCN", 3}};
  for (size_t i = 0; i < sizeof OPERATORS / sizeof OPERATORS[0]; i++) {
    if (gpdf_token_is(token, OPERATORS[i].word)) {
      return OPERATORS[i].category;
    }
  }
  return -1;
}

GPDF_Result gpdf_import_appearance(gpdf_Import * im, GPDF_Arena * arena,
    const GPDF_Object * value, const GPDF_Object ** out) {
  const GPDF_Allocator * a = im->dst->allocator;
  const uint8_t * bytes = value->as.text.bytes;
  size_t length = value->as.text.length;
  gpdf_Lexer lexer;
  gpdf_Token token;
  /* The last name since an operator: where it is, and what it says. */
  const GPDF_Object * name = NULL;
  size_t start = 0;
  size_t end = 0;
  uint8_t * made = NULL;
  size_t size = 0;
  size_t capacity = 0;
  size_t copied = 0;
  GPDF_Result result = GPDF_OK;

  gpdf_lexer_init(&lexer, bytes, length, a, &im->src->limits);
  while (result == GPDF_OK) {
    int category;
    /* What does not lex is left as it is, from there on. */
    result = gpdf_lex(&lexer, &token);
    if (result == GPDF_ERR_CORRUPT || result == GPDF_ERR_LIMIT) {
      result = GPDF_OK;
      break;
    }
    if (result != GPDF_OK || token.type == GPDF_TOKEN_END) {
      break;
    }
    if (token.type == GPDF_TOKEN_NAME) {
      start = token.offset;
      end = lexer.position;
      result = gpdf_object_new_name(
          im->scratch, token.bytes, token.length, &name);
      continue;
    }
    if (token.type != GPDF_TOKEN_KEYWORD) {
      continue;
    }
    category = category_of(&token);
    if (category >= 0 && name) {
      const gpdf_Name * renamed = find(&im->resources[category], name);
      if (renamed) {
        size_t n = renamed->to->as.text.length;
        size_t need = size + (start - copied) + 1 + 3 * n + (length - end);
        if (need > capacity) {
          uint8_t * more = a->realloc_fn(a->ctx, made, need * 2);
          if (!more) {
            result = GPDF_ERR_OOM;
            break;
          }
          made = more;
          capacity = need * 2;
        }
        memcpy(made + size, bytes + copied, start - copied);
        size += start - copied;
        made[size++] = '/';
        for (size_t i = 0; i < n; i++) {
          size += write_name_byte(made + size, renamed->to->as.text.bytes[i]);
        }
        copied = end;
      }
    }
    name = NULL;
  }
  gpdf_lexer_clear(&lexer);
  if (result == GPDF_OK && !made) {
    result = gpdf_object_new_string(arena, bytes, length, out);
  } else if (result == GPDF_OK) {
    memcpy(made + size, bytes + copied, length - copied);
    result = gpdf_object_new_string(
        arena, made, size + (length - copied), out);
  }
  a->free_fn(a->ctx, made);
  return result;
}

static GPDF_Result plan_form(gpdf_Import * im) {
  const GPDF_Object * theirs = NULL;
  const GPDF_Object * ours = NULL;
  const GPDF_Object * fields = NULL;
  const GPDF_Object * appearance = NULL;
  const GPDF_Object * quadding = NULL;
  gpdf_Names used = {0};
  gpdf_Names coming = {0};
  gpdf_Names given = {0};
  GPDF_Result result = entry_in(im->src, "AcroForm", &theirs);

  if (result == GPDF_OK) {
    result = entry_in(im->dst, "AcroForm", &ours);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->src, theirs, "Fields", &fields);
  }
  if (result == GPDF_OK && gpdf_array_count(fields)) {
    result = field_names(im, ours, &used);
  }
  for (size_t i = 0; result == GPDF_OK && i < gpdf_array_count(fields); i++) {
    const GPDF_Object * item = gpdf_array_get(fields, i);
    const GPDF_Object * field = NULL;
    const GPDF_Object * name = NULL;
    bool comes = false;
    result = walk_field(im, item, 0, &comes);
    if (result != GPDF_OK || !comes) {
      continue;
    }
    result = gpdf_grow(im->dst, &im->roots, &im->root_capacity,
        im->root_count, sizeof *im->roots);
    if (result == GPDF_OK) {
      (void)gpdf_object_reference(item, &im->roots[im->root_count++]);
      result = gpdf_doc_reach(im->src, item, &field);
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_entry_of(im->src, field, "T", &name);
    }
    if (result == GPDF_OK && TYPE(name) == GPDF_OBJECT_STRING) {
      result = add_name(im, &coming, name, field);
    }
  }
  sort_names(&coming);
  /* The names matter only where the form comes. */
  if (result == GPDF_OK &&
      (im->root_count ||
          (im->whole && TYPE(theirs) == GPDF_OBJECT_DICTIONARY))) {
    result = plan_resources(im, ours, theirs);
  }
  if (result == GPDF_OK && im->root_count) {
    result = form_default(im, ours, theirs, "DA", &appearance);
    if (result == GPDF_OK && im->renaming) {
      const GPDF_Object * given_ = NULL;
      result = gpdf_doc_entry_of(im->src, theirs, "DA", &given_);
      if (result == GPDF_OK && TYPE(given_) == GPDF_OBJECT_STRING) {
        result = gpdf_import_appearance(
            im, im->scratch, given_, &appearance);
      }
    }
    if (result == GPDF_OK) {
      result = form_default(im, ours, theirs, "Q", &quadding);
    }
  }
  /* A field's patch is found by the reference of the root it is for. */
  for (size_t i = 0; result == GPDF_OK && i < im->root_count; i++) {
    gpdf_FieldPatch patch = {im->roots[i], NULL, NULL, NULL};
    const GPDF_Object * field = NULL;
    const GPDF_Object * name = NULL;
    const GPDF_Object * item = NULL;
    /* The destination has no change set yet, so not reference(). */
    result = gpdf_object_new_reference(im->scratch, im->roots[i], &item);
    if (result == GPDF_OK) {
      result = gpdf_doc_reach(im->src, item, &field);
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_entry_of(im->src, field, "T", &name);
    }
    if (result == GPDF_OK && TYPE(name) == GPDF_OBJECT_STRING &&
        find(&used, name)) {
      if (im->options.fields == GPDF_COLLISION_REFUSE) {
        result = refuse(im);
      } else {
        result = fresh(
            im, &coming, &used, &given, name, false, &patch.name);
      }
    }
    if (result == GPDF_OK && !gpdf_dictionary_find(field, "DA")) {
      patch.appearance = appearance;
    }
    if (result == GPDF_OK && !gpdf_dictionary_find(field, "Q")) {
      patch.quadding = quadding;
    }
    if (result == GPDF_OK &&
        (patch.name || patch.appearance || patch.quadding)) {
      result = gpdf_grow(im->dst, &im->patches, &im->patch_capacity,
          im->patch_count, sizeof *im->patches);
      if (result == GPDF_OK) {
        im->patches[im->patch_count++] = patch;
      }
    }
  }
  names_free(im, &used);
  names_free(im, &coming);
  names_free(im, &given);
  return result;
}

/* The source's default resources added to the destination's. */
static GPDF_Result join_resources(gpdf_Import * im, const GPDF_Object * ours,
    const GPDF_Object * theirs, const GPDF_Object ** out) {
  const GPDF_Object * a = NULL;
  const GPDF_Object * b = NULL;
  GPDF_Result result = gpdf_doc_entry_of(im->dst, ours, "DR", &a);

  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->src, theirs, "DR", &b);
  }
  *out = NULL;
  if (result != GPDF_OK || TYPE(b) != GPDF_OBJECT_DICTIONARY) {
    return result;
  }
  *out = a;
  for (size_t i = 0;
      result == GPDF_OK && i < gpdf_dictionary_count(b); i++) {
    const GPDF_Object * key = gpdf_dictionary_key(b, i);
    const char * name = NULL;
    const GPDF_Object * had = NULL;
    const GPDF_Object * brought = NULL;
    const GPDF_Object * made = NULL;
    result = gpdf_doc_reach(im->src, gpdf_dictionary_value(b, i), &brought);
    if (result != GPDF_OK) {
      break;
    }
    name = terminated(im, key);
    if (!name) {
      result = GPDF_ERR_OOM;
      break;
    }
    result = gpdf_doc_entry_of(im->dst, *out, name, &had);
    if (result != GPDF_OK) {
      break;
    }
    if (TYPE(had) == GPDF_OBJECT_NULL) {
      result = gpdf_import_value(im, gpdf_dictionary_value(b, i), &made);
    } else if (TYPE(had) == GPDF_OBJECT_DICTIONARY &&
        TYPE(brought) == GPDF_OBJECT_DICTIONARY) {
      made = had;
      for (size_t k = 0;
          result == GPDF_OK && k < gpdf_dictionary_count(brought); k++) {
        const GPDF_Object * sub = gpdf_dictionary_key(brought, k);
        const GPDF_Object * value = NULL;
        const char * entry = terminated(im, sub);
        for (int c = 0; entry && c < GPDF_APPEARANCE_RESOURCES; c++) {
          const gpdf_Name * other = strcmp(name, RESOURCES[c])
              ? NULL
              : find(&im->resources[c], sub);
          if (other) {
            entry = terminated(im, other->to);
          }
        }
        if (!entry) {
          result = GPDF_ERR_OOM;
        } else if (!gpdf_dictionary_find(made, entry)) {
          result = gpdf_import_value(
              im, gpdf_dictionary_value(brought, k), &value);
          if (result == GPDF_OK) {
            result = with_one(im, made, entry, value, &made);
          }
        }
      }
    } else {
      continue;
    }
    if (result == GPDF_OK) {
      result = with_one(im, *out, name, made, out);
    }
  }
  return result;
}

static GPDF_Result begin_form(gpdf_Import * im) {
  static const char * const KEYS[] = {
      "Fields", "DR", "CO", "SigFlags", "NeedAppearances", "XFA"};
  static const char * const RENDERING = "NeedsRendering";
  const GPDF_Object * values[6] = {0};
  const GPDF_Object * theirs = NULL;
  const GPDF_Object * ours = NULL;
  const GPDF_Object * had = NULL;
  const GPDF_Object * brought = NULL;
  const GPDF_Object * made = NULL;
  List list = {0};
  int64_t flags = 0;
  int64_t more = 0;
  bool needed = false;
  GPDF_Result result;

  result = entry_in(im->src, "AcroForm", &theirs);
  /* All the pages bring the form, whose widgets may be in no field. */
  if (result != GPDF_OK ||
      (!im->root_count &&
          !(im->whole && TYPE(theirs) == GPDF_OBJECT_DICTIONARY))) {
    return result;
  }
  if (result == GPDF_OK) {
    result = entry_in(im->dst, "AcroForm", &ours);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->dst, ours, "Fields", &had);
  }
  if (result == GPDF_OK) {
    result = push_had(im, &list, had);
  }
  for (size_t i = 0; result == GPDF_OK && i < im->root_count; i++) {
    GPDF_Ref to = {0, 0};
    const GPDF_Object * item = NULL;
    result = gpdf_import_carried(im, im->roots[i], &to);
    if (result == GPDF_OK && to.number) {
      result = reference(im, to, &item);
      if (result == GPDF_OK) {
        result = push(im, &list, item);
      }
    }
  }
  if (result == GPDF_OK) {
    result = array_of(im, &list, &values[0]);
  }
  if (result == GPDF_OK) {
    result = join_resources(im, ours, theirs, &values[1]);
  }
  /* The order of calculation: ours, then theirs. */
  list.count = 0;
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->dst, ours, "CO", &had);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->src, theirs, "CO", &brought);
  }
  if (result == GPDF_OK) {
    result = push_had(im, &list, had);
  }
  for (size_t i = 0; result == GPDF_OK && i < gpdf_array_count(brought); i++) {
    size_t slot = slot_of(im, gpdf_array_get(brought, i));
    if (slot != SIZE_MAX && im->map[slot] != GPDF_EXCLUDED &&
        (im->flags[slot] & GPDF_AT_FIELD)) {
      const GPDF_Object * item = NULL;
      result = gpdf_import_value(im, gpdf_array_get(brought, i), &item);
      if (result == GPDF_OK) {
        result = push(im, &list, item);
      }
    }
  }
  if (result == GPDF_OK && list.count) {
    result = array_of(im, &list, &values[2]);
  }
  list_free(im, &list);
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->dst, ours, "SigFlags", &had);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->src, theirs, "SigFlags", &brought);
  }
  (void)gpdf_object_integer(had, &flags);
  (void)gpdf_object_integer(brought, &more);
  if (result == GPDF_OK && (flags | more)) {
    result = number(im, flags | more, &values[3]);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->dst, ours, "NeedAppearances", &had);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->src, theirs, "NeedAppearances", &brought);
  }
  if (result == GPDF_OK &&
      ((gpdf_object_boolean(had, &needed) == GPDF_OK && needed) ||
          (gpdf_object_boolean(brought, &needed) == GPDF_OK && needed))) {
    result = gpdf_object_new_boolean(im->dst->edits, true, &values[4]);
  }
  /*
   * An XFA form describes a whole form and cannot be joined: it comes only
   * with all of a document that brings the only form, and one the destination
   * has goes, since it would hide the fields brought.
   */
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->src, theirs, "XFA", &brought);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->dst, ours, "XFA", &had);
  }
  if (result == GPDF_OK && TYPE(had) != GPDF_OBJECT_NULL) {
    gpdf_diagnostics_add(im->dst->diagnostics, GPDF_DIAG_IMPORT_XFA, 0);
  }
  if (result == GPDF_OK && TYPE(brought) != GPDF_OBJECT_NULL) {
    if (im->whole && TYPE(ours) != GPDF_OBJECT_DICTIONARY) {
      const GPDF_Object * catalog = NULL;
      const GPDF_Object * rendering = NULL;
      result = gpdf_import_value(im, brought, &values[5]);
      if (result == GPDF_OK) {
        result = gpdf_doc_catalog(im->src, &catalog);
      }
      if (result == GPDF_OK) {
        result =
            gpdf_doc_entry_of(im->src, catalog, RENDERING, &rendering);
      }
      if (result == GPDF_OK && TYPE(rendering) == GPDF_OBJECT_BOOLEAN) {
        result = gpdf_import_value(im, rendering, &rendering);
        if (result == GPDF_OK) {
          result = gpdf_changes_add(&im->catalog, RENDERING, rendering);
        }
      }
    } else {
      gpdf_diagnostics_add(im->dst->diagnostics, GPDF_DIAG_IMPORT_XFA, 0);
    }
  }
  if (result == GPDF_OK) {
    result = with(im, ours, KEYS, values, 6, &made);
  }
  return result == GPDF_OK
      ? gpdf_changes_add(&im->catalog, "AcroForm", made)
      : result;
}

/* The names and defaults of the root fields, once they are copied. */
static GPDF_Result finish_form(gpdf_Import * im) {
  static const char * const KEYS[] = {"T", "DA", "Q"};
  GPDF_Result result = GPDF_OK;

  for (size_t i = 0; result == GPDF_OK && i < im->patch_count; i++) {
    const gpdf_FieldPatch * patch = &im->patches[i];
    const char * keys[3];
    const GPDF_Object * values[3];
    const GPDF_Object * had[] = {
        patch->name, patch->appearance, patch->quadding};
    const GPDF_Object * field = NULL;
    const GPDF_Object * made = NULL;
    GPDF_Ref to = {0, 0};
    size_t count = 0;
    for (int k = 0; result == GPDF_OK && k < 3; k++) {
      if (had[k]) {
        keys[count] = KEYS[k];
        result = gpdf_object_copy(im->dst->edits, had[k],
            im->dst->limits.max_nesting, &values[count++]);
      }
    }
    if (result == GPDF_OK) {
      result = gpdf_import_carried(im, patch->from, &to);
    }
    if (result == GPDF_OK && to.number) {
      result = gpdf_doc_resolve(im->dst, to, &field);
      if (result == GPDF_OK) {
        result = with(im, field, keys, values, count, &made);
      }
      if (result == GPDF_OK) {
        result = gpdf_doc_set(im->dst, to, made);
      }
    }
  }
  return result;
}

/* Widgets of pages about to go, and fields left with none for that. */
typedef struct Prune {
  GPDF_Doc * doc;
  uint8_t * gone;   /* By slot: a widget of such a page, or pruned. */
  uint8_t * seen;
  GPDF_Arena * arena;
  GPDF_Ref * deleted;
  size_t count;
  size_t capacity;
} Prune;

/* A list of references without those pruned; NULL when none were. */
static GPDF_Result prune_list(
    Prune * p, const GPDF_Object * list, const GPDF_Object ** out);

static GPDF_Result prune_field(
    Prune * p, const GPDF_Object * item, unsigned depth, bool * out) {
  GPDF_Ref ref = {0, 0};
  const GPDF_Object * field = NULL;
  const GPDF_Object * kids = NULL;
  const GPDF_Object * made = NULL;
  GPDF_Result result;
  size_t slot;
  size_t left = 0;

  *out = false;
  if (gpdf_object_reference(item, &ref) != GPDF_OK) {
    return GPDF_OK;
  }
  slot = gpdf_doc_named(p->doc, ref);
  if (slot == p->doc->slot_count || p->seen[slot]) {
    *out = slot != p->doc->slot_count && p->gone[slot];
    return GPDF_OK;
  }
  if (depth >= p->doc->limits.max_nesting) {
    return gpdf_doc_refuse(
        p->doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_NESTING, 0);
  }
  p->seen[slot] = 1;
  result = gpdf_doc_reach(p->doc, item, &field);
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(p->doc, field, "Kids", &kids);
  }
  for (size_t i = 0; result == GPDF_OK && i < gpdf_array_count(kids); i++) {
    bool pruned = false;
    result = prune_field(p, gpdf_array_get(kids, i), depth + 1, &pruned);
    left += !pruned;
  }
  if (result != GPDF_OK) {
    return result;
  }
  if (gpdf_array_count(kids) && !left) {
    p->gone[slot] = 1;
  } else if (left < gpdf_array_count(kids)) {
    const GPDF_Object * list = NULL;
    result = prune_list(p, kids, &list);
    if (result == GPDF_OK) {
      result = gpdf_dictionary_with(p->doc, p->arena, field,
          (const char * const[]){"Kids"}, &list, 1, &made);
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_set(p->doc, ref, made);
    }
  }
  if (result == GPDF_OK && p->gone[slot]) {
    result = gpdf_grow(
        p->doc, &p->deleted, &p->capacity, p->count, sizeof *p->deleted);
    if (result == GPDF_OK) {
      p->deleted[p->count++] = ref;
    }
    *out = true;
  }
  return result;
}

static GPDF_Result prune_list(
    Prune * p, const GPDF_Object * list, const GPDF_Object ** out) {
  size_t count = gpdf_array_count(list);
  const GPDF_Object ** items = p->doc->allocator->malloc_fn(
      p->doc->allocator->ctx, (count ? count : 1) * sizeof *items);
  size_t left = 0;
  GPDF_Result result;

  if (!items) {
    return GPDF_ERR_OOM;
  }
  for (size_t i = 0; i < count; i++) {
    const GPDF_Object * item = gpdf_array_get(list, i);
    GPDF_Ref ref = {0, 0};
    size_t slot = p->doc->slot_count;
    if (gpdf_object_reference(item, &ref) == GPDF_OK) {
      slot = gpdf_doc_named(p->doc, ref);
    }
    if (slot == p->doc->slot_count || !p->gone[slot]) {
      items[left++] = item;
    }
  }
  result = gpdf_object_new_array(p->arena, items, left, out);
  p->doc->allocator->free_fn(p->doc->allocator->ctx, (void *)items);
  return result;
}

GPDF_Result gpdf_form_prune(
    GPDF_Doc * doc, const GPDF_Ref * pages, size_t count) {
  static const char * const KEYS[] = {"Fields", "CO"};
  static const char * const FORM[] = {"AcroForm"};
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * form = NULL;
  const GPDF_Object * fields = NULL;
  const GPDF_Object * order = NULL;
  const GPDF_Object * values[2] = {0};
  const GPDF_Object * made = NULL;
  Prune p = {doc, NULL, NULL, NULL, NULL, 0, 0};
  size_t slots;
  GPDF_Ref ref = {0, 0};
  GPDF_Result result = entry_in(doc, "AcroForm", &form);

  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, form, "Fields", &fields);
  }
  if (result != GPDF_OK || !gpdf_array_count(fields)) {
    return result;
  }
  result = gpdf_arena_create(doc->allocator, &p.arena);
  slots = doc->slot_count ? doc->slot_count : 1;
  if (result == GPDF_OK) {
    p.gone = doc->allocator->calloc_fn(doc->allocator->ctx, slots, 1);
    p.seen = doc->allocator->calloc_fn(doc->allocator->ctx, slots, 1);
    result = p.gone && p.seen ? GPDF_OK : GPDF_ERR_OOM;
  }
  for (size_t i = 0; result == GPDF_OK && i < count; i++) {
    const GPDF_Object * page = NULL;
    const GPDF_Object * annotations = NULL;
    result = gpdf_doc_resolve(doc, pages[i], &page);
    if (result == GPDF_OK) {
      result = gpdf_doc_entry_of(doc, page, "Annots", &annotations);
    }
    for (size_t k = 0; k < gpdf_array_count(annotations); k++) {
      GPDF_Ref widget = {0, 0};
      if (gpdf_object_reference(gpdf_array_get(annotations, k), &widget) ==
          GPDF_OK) {
        size_t slot = gpdf_doc_named(doc, widget);
        if (slot < doc->slot_count) {
          p.gone[slot] = 1;
        }
      }
    }
  }
  for (size_t i = 0; result == GPDF_OK && i < gpdf_array_count(fields); i++) {
    bool pruned = false;
    result = prune_field(&p, gpdf_array_get(fields, i), 0, &pruned);
  }
  if (result == GPDF_OK) {
    result = prune_list(&p, fields, &values[0]);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, form, "CO", &order);
  }
  if (result == GPDF_OK && gpdf_array_count(order)) {
    result = prune_list(&p, order, &values[1]);
  }
  if (result == GPDF_OK && p.count &&
      gpdf_array_count(values[0]) <= gpdf_array_count(fields)) {
    result = gpdf_dictionary_with(doc, p.arena, form, KEYS, values,
        values[1] ? 2 : 1, &made);
    if (result == GPDF_OK) {
      result = gpdf_catalog_ref(doc, &ref);
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_resolve(doc, ref, &catalog);
    }
    if (result == GPDF_OK) {
      result = gpdf_dictionary_with(
          doc, p.arena, catalog, FORM, &made, 1, &made);
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_set(doc, ref, made);
    }
  }
  for (size_t i = 0; result == GPDF_OK && i < p.count; i++) {
    if (gpdf_doc_named(doc, p.deleted[i]) != doc->slot_count) {
      result = gpdf_doc_delete(doc, p.deleted[i]);
    }
  }
  doc->allocator->free_fn(doc->allocator->ctx, p.gone);
  doc->allocator->free_fn(doc->allocator->ctx, p.seen);
  doc->allocator->free_fn(doc->allocator->ctx, p.deleted);
  gpdf_arena_destroy(p.arena);
  return result;
}

/* ---- Named destinations ------------------------------------------------ */

/* Whether a destination, written out, is on a page that is taken. */
static GPDF_Result on_taken(
    gpdf_Import * im, const GPDF_Object * value, bool * out) {
  const GPDF_Object * destination = NULL;
  const GPDF_Object * array = NULL;
  size_t slot;
  GPDF_Result result = gpdf_doc_reach(im->src, value, &destination);

  *out = false;
  if (result != GPDF_OK) {
    return result;
  }
  if (TYPE(destination) == GPDF_OBJECT_DICTIONARY) {
    result = gpdf_doc_entry_of(im->src, destination, "D", &array);
    destination = array;
  }
  int64_t page = 0;
  if (gpdf_object_integer(gpdf_array_get(destination, 0), &page) == GPDF_OK) {
    *out = page >= 0 && (uint64_t)page < im->source_pages &&
        im->page_numbers[page];
    return result;
  }
  slot = slot_of(im, gpdf_array_get(destination, 0));
  *out = slot != SIZE_MAX && (im->flags[slot] & GPDF_AT_TAKEN);
  return result;
}

static GPDF_Result plan_destinations(gpdf_Import * im) {
  GPDF_Result result = tree_names(im, im->src, "Dests", &im->destinations[0]);
  const GPDF_Object * dictionary = NULL;

  if (result == GPDF_OK) {
    result = entry_in(im->src, "Dests", &dictionary);
  }
  if (result == GPDF_OK) {
    result = dictionary_names(im, dictionary, &im->destinations[1]);
  }
  for (int kind = 0; result == GPDF_OK && kind < 2; kind++) {
    gpdf_Names * theirs = &im->destinations[kind];
    gpdf_Names ours = {0};
    for (size_t i = 0; result == GPDF_OK && i < theirs->count; i++) {
      bool comes = false;
      result = on_taken(im, theirs->items[i].value, &comes);
      if (!comes) {
        theirs->items[i].to = NULL;
        theirs->items[i].add = false;
      }
    }
    if (result == GPDF_OK && !kind) {
      result = tree_names(im, im->dst, "Dests", &ours);
    } else if (result == GPDF_OK) {
      result = entry_in(im->dst, "Dests", &dictionary);
      if (result == GPDF_OK) {
        result = dictionary_names(im, dictionary, &ours);
      }
    }
    if (result == GPDF_OK) {
      result =
          settle(im, theirs, &ours, im->options.destinations, false);
    }
    names_free(im, &ours);
  }
  return result;
}

static GPDF_Result begin_destinations(gpdf_Import * im) {
  const GPDF_Object * tree = NULL;
  const GPDF_Object * dictionary = NULL;
  bool added = false;
  GPDF_Result result = join_tree(im, "Dests", &im->destinations[0], &tree);

  if (result == GPDF_OK && tree) {
    result = gpdf_changes_add(&im->names, "Dests", tree);
  }
  if (result == GPDF_OK) {
    result = entry_in(im->dst, "Dests", &dictionary);
  }
  for (size_t i = 0;
      result == GPDF_OK && i < im->destinations[1].count; i++) {
    const gpdf_Name * name = &im->destinations[1].items[i];
    const GPDF_Object * value = NULL;
    const char * key;
    if (!name->add) {
      continue;
    }
    key = terminated(im, name->to);
    result = key ? named_value(im, name->value, &value) : GPDF_ERR_OOM;
    if (result == GPDF_OK) {
      result = with_one(im, dictionary, key, value, &dictionary);
      added = true;
    }
  }
  return result == GPDF_OK && added
      ? gpdf_changes_add(&im->catalog, "Dests", dictionary)
      : result;
}

/* ---- Embedded files ---------------------------------------------------- */

static GPDF_Result plan_attachments(gpdf_Import * im) {
  gpdf_Names ours = {0};
  GPDF_Result result;

  /* They belong to the document, so they come with all of it. */
  if (!im->whole) {
    return GPDF_OK;
  }
  result = tree_names(im, im->src, "EmbeddedFiles", &im->attachments);
  if (result == GPDF_OK) {
    result = tree_names(im, im->dst, "EmbeddedFiles", &ours);
  }
  if (result == GPDF_OK) {
    result = settle(
        im, &im->attachments, &ours, im->options.attachments, true);
  }
  names_free(im, &ours);
  return result;
}

static GPDF_Result begin_attachments(gpdf_Import * im) {
  const GPDF_Object * tree = NULL;
  const GPDF_Object * had = NULL;
  const GPDF_Object * brought = NULL;
  List list = {0};
  GPDF_Result result =
      join_tree(im, "EmbeddedFiles", &im->attachments, &tree);

  if (result == GPDF_OK && tree) {
    result = gpdf_changes_add(&im->names, "EmbeddedFiles", tree);
  }
  /* The document's associated files (ISO 32000-2, 14.13). */
  if (result == GPDF_OK && im->whole) {
    result = entry_in(im->src, "AF", &brought);
  }
  if (result == GPDF_OK && gpdf_array_count(brought)) {
    result = entry_in(im->dst, "AF", &had);
    if (result == GPDF_OK) {
      result = push_had(im, &list, had);
    }
    for (size_t i = 0;
        result == GPDF_OK && i < gpdf_array_count(brought); i++) {
      const GPDF_Object * item = NULL;
      result = gpdf_import_value(im, gpdf_array_get(brought, i), &item);
      if (result == GPDF_OK) {
        result = push(im, &list, item);
      }
    }
    if (result == GPDF_OK) {
      result = array_of(im, &list, &had);
    }
    if (result == GPDF_OK) {
      result = gpdf_changes_add(&im->catalog, "AF", had);
    }
    list_free(im, &list);
  }
  return result;
}

/* ---- Scripts ----------------------------------------------------------- */

/* The document's scripts come with all of it, and with the fields they may
 * compute. */
static GPDF_Result plan_scripts(gpdf_Import * im) {
  gpdf_Names ours = {0};
  GPDF_Result result = tree_names(im, im->src, "JavaScript", &im->scripts);

  if (result == GPDF_OK && !im->whole && !im->root_count) {
    if (im->scripts.count) {
      gpdf_diagnostics_add(im->dst->diagnostics, GPDF_DIAG_IMPORT_ACTION, 0);
    }
    for (size_t i = 0; i < im->scripts.count; i++) {
      im->scripts.items[i].add = false;
    }
    return result;
  }
  if (result == GPDF_OK) {
    result = tree_names(im, im->dst, "JavaScript", &ours);
  }
  if (result == GPDF_OK) {
    result = settle(im, &im->scripts, &ours, im->options.scripts, false);
  }
  names_free(im, &ours);
  return result;
}

static GPDF_Result begin_scripts(gpdf_Import * im) {
  const GPDF_Object * tree = NULL;
  GPDF_Result result = join_tree(im, "JavaScript", &im->scripts, &tree);

  if (result == GPDF_OK && tree) {
    result = gpdf_changes_add(&im->names, "JavaScript", tree);
  }
  return result;
}

/* ---- Outline items ----------------------------------------------------- */

/* One level of outline items made, and how many of them show. */
typedef struct Items {
  GPDF_Ref * refs;
  const GPDF_Object ** objects;
  size_t count;
  size_t capacity;
  size_t object_capacity;
  int64_t shown;
} Items;

static void items_free(gpdf_Import * im, Items * items) {
  im->dst->allocator->free_fn(im->dst->allocator->ctx, items->refs);
  im->dst->allocator->free_fn(
      im->dst->allocator->ctx, (void *)items->objects);
}

/* Whether what an item leads to comes. */
static GPDF_Result target(
    gpdf_Import * im, const GPDF_Object * item, bool * comes) {
  const GPDF_Object * value = gpdf_dictionary_find(item, "Dest");
  const GPDF_Object * action = NULL;
  const GPDF_Object * named = NULL;
  GPDF_Result result = GPDF_OK;

  *comes = false;
  if (!value) {
    result = gpdf_doc_entry_of(im->src, item, "A", &action);
    if (result != GPDF_OK) {
      return result;
    }
    if (!is_name(gpdf_dictionary_find(action, "S"), "GoTo")) {
      size_t slot = slot_of(im, gpdf_dictionary_find(item, "SE"));
      /*
       * Another action comes with all the pages; with some, an item that
       * names a structure element and nothing else comes with the element.
       */
      *comes = im->whole ||
          (TYPE(action) == GPDF_OBJECT_NULL && slot != SIZE_MAX &&
              (im->flags[slot] & GPDF_AT_KEPT));
      return GPDF_OK;
    }
    value = gpdf_dictionary_find(action, "D");
  }
  result = gpdf_doc_reach(im->src, value, &named);
  if (result != GPDF_OK) {
    return result;
  }
  if (is_text(named)) {
    const gpdf_Name * name = find(
        &im->destinations[TYPE(named) == GPDF_OBJECT_NAME], named);
    *comes = name && name->to;
    return GPDF_OK;
  }
  return on_taken(im, named, comes);
}

static GPDF_Result make_level(gpdf_Import * im, const GPDF_Object * first,
    GPDF_Ref parent, unsigned depth, Items * out);

/* One item and its children, added to the level when any of it comes. */
static GPDF_Result make_item(gpdf_Import * im, const GPDF_Object * item,
    GPDF_Ref parent, unsigned depth, Items * out) {
  static const char * const COPIED[] = {"Title", "C", "F"};
  static const char * const ACTIONS[] = {"Dest", "A"};
  const char * keys[10];
  const GPDF_Object * values[10];
  const GPDF_Object * made = NULL;
  const GPDF_Object * first = gpdf_dictionary_find(item, "First");
  const GPDF_Object * count = NULL;
  Items children = {0};
  GPDF_Ref ref = {0, 0};
  size_t filled = 0;
  bool comes = false;
  int64_t open = 0;
  GPDF_Result result = target(im, item, &comes);

  if (result == GPDF_OK) {
    result = gpdf_import_reserve(im, &ref);
  }
  if (result == GPDF_OK && first) {
    result = make_level(im, first, ref, depth + 1, &children);
  }
  /* All the pages bring every item, though one may lead nowhere. */
  if (result != GPDF_OK || (!comes && !children.count && !im->whole)) {
    /* The number taken for it is given back. */
    if (result == GPDF_OK) {
      result = gpdf_doc_delete(im->dst, ref);
    }
    items_free(im, &children);
    return result;
  }
  for (int i = 0; result == GPDF_OK && i < 3; i++) {
    const GPDF_Object * value = gpdf_dictionary_find(item, COPIED[i]);
    if (value) {
      keys[filled] = COPIED[i];
      result = gpdf_import_value(im, value, &values[filled++]);
    }
  }
  if (result == GPDF_OK) {
    size_t slot = slot_of(im, gpdf_dictionary_find(item, "SE"));
    if (slot != SIZE_MAX && (im->flags[slot] & GPDF_AT_KEPT)) {
      GPDF_Ref to = {im->map[slot], 0};
      keys[filled] = "SE";
      result = reference(im, to, &values[filled++]);
    }
  }
  /* A destination that does not come is not written as one that does. */
  for (int i = 0; result == GPDF_OK && comes && i < 2; i++) {
    const GPDF_Object * value = gpdf_dictionary_find(item, ACTIONS[i]);
    if (value) {
      const GPDF_Object * holder = NULL;
      const GPDF_Object * converted = NULL;
      result = gpdf_dictionary_with(im->src, im->scratch, NULL,
          &ACTIONS[i], &value, 1, &holder);
      if (result == GPDF_OK) {
        result = gpdf_import_value(im, holder, &converted);
      }
      if (result == GPDF_OK &&
          gpdf_dictionary_find(converted, ACTIONS[i])) {
        keys[filled] = ACTIONS[i];
        values[filled++] = gpdf_dictionary_find(converted, ACTIONS[i]);
      }
    }
  }
  if (result == GPDF_OK) {
    keys[filled] = "Parent";
    result = reference(im, parent, &values[filled++]);
  }
  if (result == GPDF_OK && children.count) {
    keys[filled] = "First";
    result = reference(im, children.refs[0], &values[filled++]);
    if (result == GPDF_OK) {
      keys[filled] = "Last";
      result = reference(
          im, children.refs[children.count - 1], &values[filled++]);
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_entry_of(im->src, item, "Count", &count);
    }
    (void)gpdf_object_integer(count, &open);
    if (result == GPDF_OK) {
      keys[filled] = "Count";
      result = number(im, open > 0 ? children.shown : -children.shown,
          &values[filled++]);
    }
  }
  if (result == GPDF_OK) {
    result = with(im, NULL, keys, values, filled, &made);
  }
  for (size_t i = 0; result == GPDF_OK && i < children.count; i++) {
    result = gpdf_doc_set(im->dst, children.refs[i], children.objects[i]);
  }
  if (result == GPDF_OK) {
    result = gpdf_grow(
        im->dst, &out->refs, &out->capacity, out->count, sizeof *out->refs);
  }
  if (result == GPDF_OK) {
    result = gpdf_grow(im->dst, &out->objects, &out->object_capacity,
        out->count, sizeof *out->objects);
  }
  if (result == GPDF_OK) {
    out->refs[out->count] = ref;
    out->objects[out->count++] = made;
    out->shown += 1 + (open > 0 ? children.shown : 0);
  }
  items_free(im, &children);
  return result;
}

/* Link the items of a level to their neighbours. */
static GPDF_Result link_items(gpdf_Import * im, Items * items) {
  GPDF_Result result = GPDF_OK;
  for (size_t i = 0; result == GPDF_OK && i < items->count; i++) {
    const GPDF_Object * other = NULL;
    if (i) {
      result = reference(im, items->refs[i - 1], &other);
      if (result == GPDF_OK) {
        result = with_one(
            im, items->objects[i], "Prev", other, &items->objects[i]);
      }
    }
    if (result == GPDF_OK && i + 1 < items->count) {
      result = reference(im, items->refs[i + 1], &other);
      if (result == GPDF_OK) {
        result = with_one(
            im, items->objects[i], "Next", other, &items->objects[i]);
      }
    }
  }
  return result;
}

static GPDF_Result make_level(gpdf_Import * im, const GPDF_Object * first,
    GPDF_Ref parent, unsigned depth, Items * out) {
  const GPDF_Object * item = first;
  GPDF_Result result = GPDF_OK;

  if (depth >= im->src->limits.max_nesting) {
    return gpdf_doc_refuse(
        im->src, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_NESTING, 0);
  }
  while (result == GPDF_OK) {
    size_t slot = slot_of(im, item);
    const GPDF_Object * object = NULL;
    if (slot == SIZE_MAX || (im->flags[slot] & GPDF_AT_OUTLINE)) {
      break;
    }
    im->flags[slot] |= GPDF_AT_OUTLINE;
    result = gpdf_doc_reach(im->src, item, &object);
    if (result != GPDF_OK ||
        TYPE(object) != GPDF_OBJECT_DICTIONARY) {
      break;
    }
    result = make_item(im, object, parent, depth, out);
    item = gpdf_dictionary_find(object, "Next");
  }
  return result == GPDF_OK ? link_items(im, out) : result;
}

static GPDF_Result begin_outlines(gpdf_Import * im) {
  const GPDF_Object * theirs = NULL;
  const GPDF_Object * ours = NULL;
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * entry = NULL;
  const GPDF_Object * value = NULL;
  const GPDF_Object * made = NULL;
  const GPDF_Object * last = NULL;
  Items top = {0};
  GPDF_Ref root = {0, 0};
  GPDF_Ref before = {0, 0};
  int64_t shown = 0;
  GPDF_Result result = entry_in(im->src, "Outlines", &theirs);

  if (result != GPDF_OK || !gpdf_dictionary_find(theirs, "First")) {
    return result;
  }
  result = gpdf_doc_catalog(im->dst, &catalog);
  entry = gpdf_dictionary_find(catalog, "Outlines");
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->dst, catalog, "Outlines", &ours);
  }
  if (result == GPDF_OK &&
      (gpdf_object_reference(entry, &root) != GPDF_OK ||
          TYPE(ours) != GPDF_OBJECT_DICTIONARY)) {
    result = gpdf_import_reserve(im, &root);
  }
  if (result == GPDF_OK) {
    result = make_level(
        im, gpdf_dictionary_find(theirs, "First"), root, 0, &top);
  }
  if (result != GPDF_OK || !top.count) {
    items_free(im, &top);
    return result;
  }
  if (TYPE(ours) == GPDF_OBJECT_DICTIONARY) {
    last = gpdf_dictionary_find(ours, "Last");
    result = gpdf_doc_entry_of(im->dst, ours, "Count", &value);
    (void)gpdf_object_integer(value, &shown);
  }
  if (result == GPDF_OK && gpdf_object_reference(last, &before) == GPDF_OK) {
    const GPDF_Object * item = NULL;
    const GPDF_Object * other = NULL;
    result = gpdf_doc_reach(im->dst, last, &item);
    if (result == GPDF_OK && TYPE(item) == GPDF_OBJECT_DICTIONARY) {
      result = reference(im, before, &other);
      if (result == GPDF_OK) {
        result = with_one(
            im, top.objects[0], "Prev", other, &top.objects[0]);
      }
      if (result == GPDF_OK) {
        result = reference(im, top.refs[0], &other);
      }
      if (result == GPDF_OK) {
        result = with_one(im, item, "Next", other, &item);
      }
      if (result == GPDF_OK) {
        result = gpdf_doc_set(im->dst, before, item);
      }
    } else {
      before.number = 0;
    }
  }
  for (size_t i = 0; result == GPDF_OK && i < top.count; i++) {
    result = gpdf_doc_set(im->dst, top.refs[i], top.objects[i]);
  }
  if (result == GPDF_OK) {
    static const char * const KEYS[] = {"First", "Last", "Count"};
    const GPDF_Object * values[3] = {0};
    result = before.number
        ? gpdf_object_copy(im->dst->edits,
              gpdf_dictionary_find(ours, "First"), 1, &values[0])
        : reference(im, top.refs[0], &values[0]);
    if (result == GPDF_OK) {
      result = reference(im, top.refs[top.count - 1], &values[1]);
    }
    if (result == GPDF_OK) {
      result = number(
          im, (shown > 0 ? shown : 0) + top.shown, &values[2]);
    }
    if (result == GPDF_OK) {
      result = with(im, ours, KEYS, values, 3, &made);
    }
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_set(im->dst, root, made);
  }
  if (result == GPDF_OK) {
    result = reference(im, root, &value);
  }
  if (result == GPDF_OK) {
    result = gpdf_changes_add(&im->catalog, "Outlines", value);
  }
  items_free(im, &top);
  return result;
}

/* ---- Layers ------------------------------------------------------------ */

static GPDF_Result group_name(GPDF_Doc * doc, const GPDF_Object * item,
    const GPDF_Object ** out) {
  const GPDF_Object * group = NULL;
  GPDF_Result result = gpdf_doc_reach(doc, item, &group);
  return result == GPDF_OK ? gpdf_doc_entry_of(doc, group, "Name", out)
                           : result;
}

/* With join_layers, a layer of the source is the destination's of its name. */
static GPDF_Result plan_layers(gpdf_Import * im) {
  const GPDF_Object * theirs = NULL;
  const GPDF_Object * ours = NULL;
  const GPDF_Object * groups = NULL;
  const GPDF_Object * had = NULL;
  gpdf_Names names = {0};
  GPDF_Result result;

  if (!im->options.join_layers) {
    return GPDF_OK;
  }
  result = entry_in(im->src, "OCProperties", &theirs);
  if (result == GPDF_OK) {
    result = entry_in(im->dst, "OCProperties", &ours);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->src, theirs, "OCGs", &groups);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->dst, ours, "OCGs", &had);
  }
  for (size_t i = 0; result == GPDF_OK && i < gpdf_array_count(had); i++) {
    const GPDF_Object * item = gpdf_array_get(had, i);
    const GPDF_Object * name = NULL;
    GPDF_Ref ref = {0, 0};
    if (gpdf_object_reference(item, &ref) != GPDF_OK || ref.generation) {
      continue;
    }
    result = group_name(im->dst, item, &name);
    if (result == GPDF_OK && TYPE(name) == GPDF_OBJECT_STRING) {
      result = add_name(im, &names, name, item);
    }
  }
  sort_names(&names);
  for (size_t i = 0; result == GPDF_OK && i < gpdf_array_count(groups); i++) {
    const GPDF_Object * name = NULL;
    size_t slot = slot_of(im, gpdf_array_get(groups, i));
    const gpdf_Name * found;
    if (slot == SIZE_MAX || im->map[slot]) {
      continue;
    }
    result = group_name(im->src, gpdf_array_get(groups, i), &name);
    if (result == GPDF_OK && TYPE(name) == GPDF_OBJECT_STRING &&
        (found = find(&names, name))) {
      GPDF_Ref ref = {0, 0};
      (void)gpdf_object_reference(found->value, &ref);
      im->map[slot] = ref.number;
      im->flags[slot] |= GPDF_AT_JOINED;
    }
  }
  names_free(im, &names);
  return result;
}

/* All the pages bring every layer, used or not. */
static GPDF_Result begin_layers(gpdf_Import * im) {
  const GPDF_Object * theirs = NULL;
  const GPDF_Object * groups = NULL;
  GPDF_Result result;

  if (!im->whole) {
    return GPDF_OK;
  }
  result = entry_in(im->src, "OCProperties", &theirs);
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->src, theirs, "OCGs", &groups);
  }
  for (size_t i = 0; result == GPDF_OK && i < gpdf_array_count(groups); i++) {
    GPDF_Ref ref = {0, 0};
    GPDF_Ref to = {0, 0};
    if (gpdf_object_reference(gpdf_array_get(groups, i), &ref) == GPDF_OK) {
      result = gpdf_import_carried(im, ref, &to);
    }
  }
  return result;
}

static bool lists(const GPDF_Object * list, const GPDF_Object * item) {
  GPDF_Ref wanted = {0, 0};
  (void)gpdf_object_reference(item, &wanted);
  for (size_t i = 0; i < gpdf_array_count(list); i++) {
    GPDF_Ref ref = {0, 0};
    if (gpdf_object_reference(gpdf_array_get(list, i), &ref) == GPDF_OK &&
        ref.number == wanted.number && ref.generation == wanted.generation) {
      return true;
    }
  }
  return false;
}

/* The source's list under a key of its configuration, after the destination's. */
static GPDF_Result join_setting(gpdf_Import * im, const GPDF_Object * ours,
    const GPDF_Object * theirs, const char * key, const GPDF_Object ** out) {
  const GPDF_Object * a = NULL;
  const GPDF_Object * b = NULL;
  const GPDF_Object * value = NULL;
  const GPDF_Object * converted = NULL;
  List list = {0};
  GPDF_Result result = gpdf_doc_entry_of(im->dst, ours, key, &a);

  *out = NULL;
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->src, theirs, key, &b);
  }
  if (result != GPDF_OK || !gpdf_array_count(b)) {
    return result;
  }
  /* As a dictionary's entry, so that what does not come is left out of it. */
  result = gpdf_dictionary_with(
      im->src, im->scratch, NULL, &key, &b, 1, &value);
  if (result == GPDF_OK) {
    result = gpdf_import_value(im, value, &converted);
  }
  if (result == GPDF_OK) {
    result = push_had(im, &list, a);
  }
  if (result == GPDF_OK) {
    result = push_had(im, &list, gpdf_dictionary_find(converted, key));
  }
  if (result == GPDF_OK && list.count) {
    result = array_of(im, &list, out);
  }
  list_free(im, &list);
  return result;
}

static GPDF_Result finish_layers(gpdf_Import * im) {
  static const char * const SETTINGS[] = {"Order", "Locked", "RBGroups", "AS"};
  const GPDF_Object * theirs = NULL;
  const GPDF_Object * ours = NULL;
  const GPDF_Object * groups = NULL;
  const GPDF_Object * had = NULL;
  const GPDF_Object * config = NULL;
  const GPDF_Object * source = NULL;
  const GPDF_Object * list[2] = {NULL, NULL}; /* The source's ON and OFF. */
  const GPDF_Object * base = NULL;
  const GPDF_Object * made = NULL;
  List all = {0};
  List on = {0};
  List off = {0};
  bool their_off;
  bool our_off;
  size_t added = 0;
  GPDF_Result result = entry_in(im->src, "OCProperties", &theirs);

  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->src, theirs, "OCGs", &groups);
  }
  if (result != GPDF_OK || !gpdf_array_count(groups)) {
    return result;
  }
  /* What has not been copied by now is not used. */
  for (size_t i = 0; i < gpdf_array_count(groups); i++) {
    size_t slot = slot_of(im, gpdf_array_get(groups, i));
    if (slot != SIZE_MAX && !im->map[slot]) {
      im->map[slot] = GPDF_EXCLUDED;
    }
  }
  result = entry_in(im->dst, "OCProperties", &ours);
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->dst, ours, "OCGs", &had);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->dst, ours, "D", &config);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->src, theirs, "D", &source);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->src, source, "ON", &list[0]);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->src, source, "OFF", &list[1]);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->src, source, "BaseState", &base);
  }
  their_off = is_name(base, "OFF");
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->dst, config, "BaseState", &base);
  }
  our_off = is_name(base, "OFF");
  if (result == GPDF_OK) {
    result = push_had(im, &all, had);
  }
  for (size_t i = 0; result == GPDF_OK && i < gpdf_array_count(groups); i++) {
    const GPDF_Object * item = gpdf_array_get(groups, i);
    size_t slot = slot_of(im, item);
    const GPDF_Object * copy = NULL;
    bool shown;
    if (slot == SIZE_MAX || im->map[slot] == GPDF_EXCLUDED ||
        (im->flags[slot] & GPDF_AT_JOINED)) {
      continue;
    }
    result = gpdf_import_value(im, item, &copy);
    if (result == GPDF_OK) {
      result = push(im, &all, copy);
      added++;
    }
    shown = their_off ? lists(list[0], item) : !lists(list[1], item);
    if (result == GPDF_OK && shown == our_off) {
      result = push(im, shown ? &on : &off, copy);
    }
  }
  if (result == GPDF_OK && added) {
    static const char * const STATES[] = {"ON", "OFF"};
    static const char * const PROPERTIES[] = {"OCGs", "D"};
    const GPDF_Object * values[2] = {NULL, NULL};
    const List * states[] = {&on, &off};
    for (int i = 0; result == GPDF_OK && i < 2; i++) {
      const GPDF_Object * now = NULL;
      List both = {0};
      if (!states[i]->count) {
        continue;
      }
      result = gpdf_doc_entry_of(im->dst, config, STATES[i], &now);
      if (result == GPDF_OK) {
        result = push_had(im, &both, now);
      }
      for (size_t k = 0; result == GPDF_OK && k < states[i]->count; k++) {
        result = push(im, &both, states[i]->items[k]);
      }
      if (result == GPDF_OK) {
        result = array_of(im, &both, &now);
      }
      if (result == GPDF_OK) {
        result = with_one(im, config, STATES[i], now, &config);
      }
      list_free(im, &both);
    }
    for (int i = 0; result == GPDF_OK && i < 4; i++) {
      const GPDF_Object * joined = NULL;
      result = join_setting(im, config, source, SETTINGS[i], &joined);
      if (result == GPDF_OK && joined) {
        result = with_one(im, config, SETTINGS[i], joined, &config);
      }
    }
    if (result == GPDF_OK) {
      result = array_of(im, &all, &values[0]);
    }
    if (result == GPDF_OK) {
      values[1] = config;
      if (TYPE(config) != GPDF_OBJECT_DICTIONARY) {
        result = with(im, NULL, NULL, NULL, 0, &values[1]);
      }
    }
    if (result == GPDF_OK) {
      result = with(im, ours, PROPERTIES, values, 2, &made);
    }
    if (result == GPDF_OK) {
      result = gpdf_changes_add(&im->catalog, "OCProperties", made);
    }
  }
  list_free(im, &all);
  list_free(im, &on);
  list_free(im, &off);
  return result;
}

/* ---- The structure tree ------------------------------------------------ */

/* The slot of an element's or a content item's page. */
static size_t page_slot(
    gpdf_Import * im, const GPDF_Object * item, size_t inherited) {
  const GPDF_Object * page = gpdf_dictionary_find(item, "Pg");
  return page ? slot_of(im, page) : inherited;
}

/* Whether the page a /Pg names is taken; `inherited` when it names none. */
static bool page_of(
    gpdf_Import * im, const GPDF_Object * item, bool inherited) {
  size_t slot;
  if (!gpdf_dictionary_find(item, "Pg")) {
    return inherited;
  }
  slot = page_slot(im, item, SIZE_MAX);
  return slot != SIZE_MAX && (im->flags[slot] & GPDF_AT_TAKEN);
}

/* Whether a marked-content or object reference is to what is taken. */
static bool content_taken(
    gpdf_Import * im, const GPDF_Object * content, bool page_taken) {
  size_t slot = slot_of(im, gpdf_dictionary_find(content, "Obj"));
  if (slot != SIZE_MAX && (im->flags[slot] & GPDF_AT_ON_PAGE)) {
    return true;
  }
  return page_of(im, content, page_taken);
}

/* The items of /K, which is one value or an array of them. */
static size_t kid_count(const GPDF_Object * kids) {
  if (TYPE(kids) == GPDF_OBJECT_ARRAY) {
    return gpdf_array_count(kids);
  }
  return TYPE(kids) == GPDF_OBJECT_NULL ? 0 : 1;
}

static const GPDF_Object * kid_at(const GPDF_Object * kids, size_t index) {
  return TYPE(kids) == GPDF_OBJECT_ARRAY ? gpdf_array_get(kids, index) : kids;
}

/* /K as written, or the array it refers to. */
static GPDF_Result kids_of(
    gpdf_Import * im, const GPDF_Object * element, const GPDF_Object ** out) {
  const GPDF_Object * value = gpdf_dictionary_find(element, "K");
  const GPDF_Object * followed = NULL;
  GPDF_Result result = gpdf_doc_entry_of(im->src, element, "K", &followed);

  *out = TYPE(followed) == GPDF_OBJECT_ARRAY ||
          TYPE(value) != GPDF_OBJECT_REFERENCE
      ? followed
      : value;
  return result;
}

/* An element comes when it, or one below it, has content that does. */
static GPDF_Result walk_element(gpdf_Import * im, const GPDF_Object * item,
    size_t parent, size_t page, unsigned depth, bool * out) {
  size_t slot = slot_of(im, item);
  const GPDF_Object * element = NULL;
  const GPDF_Object * kids = NULL;
  const GPDF_Object * id = NULL;
  size_t at;
  bool comes = im->whole;
  GPDF_Result result;

  *out = false;
  if (slot == SIZE_MAX || (im->flags[slot] & GPDF_AT_ELEMENT)) {
    return GPDF_OK;
  }
  if (depth >= im->src->limits.max_nesting) {
    return gpdf_doc_refuse(
        im->src, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_NESTING, 0);
  }
  result = gpdf_doc_reach(im->src, item, &element);
  if (result != GPDF_OK || !gpdf_dictionary_find(element, "S")) {
    return result;
  }
  im->flags[slot] |= GPDF_AT_ELEMENT;
  page = page_slot(im, element, page);
  const bool page_taken =
      page != SIZE_MAX && (im->flags[page] & GPDF_AT_TAKEN);
  at = im->element_count;
  result = gpdf_grow(im->dst, &im->elements, &im->element_capacity,
      im->element_count, sizeof *im->elements);
  if (result == GPDF_OK) {
    gpdf_Element * made = &im->elements[im->element_count++];
    memset(made, 0, sizeof *made);
    (void)gpdf_object_reference(item, &made->from);
    made->parent = parent;
    made->page_taken = page_taken;
    made->page = page;
    result = kids_of(im, element, &kids);
  }
  for (size_t i = 0; result == GPDF_OK && i < kid_count(kids); i++) {
    const GPDF_Object * kid = kid_at(kids, i);
    const GPDF_Object * followed = NULL;
    bool below = false;
    if (TYPE(kid) == GPDF_OBJECT_INTEGER) {
      comes = comes || page_taken;
      continue;
    }
    result = gpdf_doc_reach(im->src, kid, &followed);
    if (result != GPDF_OK) {
      break;
    }
    if (gpdf_dictionary_find(followed, "S")) {
      result = walk_element(im, kid, at, page, depth + 1, &below);
      comes = comes || below;
    } else if (TYPE(followed) == GPDF_OBJECT_DICTIONARY) {
      comes = comes || content_taken(im, followed, page_taken);
    }
  }
  if (result == GPDF_OK && comes) {
    const GPDF_Object * type = gpdf_dictionary_find(element, "S");
    im->flags[slot] |= GPDF_AT_KEPT;
    if (TYPE(type) == GPDF_OBJECT_NAME) {
      result = add_name(im, &im->used, type, NULL);
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_entry_of(im->src, element, "ID", &id);
    }
    if (result == GPDF_OK && TYPE(id) == GPDF_OBJECT_STRING) {
      result = keep(im, id, &im->elements[at].id);
      if (result == GPDF_OK) {
        result = add_name(im, &im->identifiers, id, NULL);
      }
    }
  } else if (result == GPDF_OK) {
    /* Nothing below it was kept, so it is the last. */
    im->element_count = at;
    im->map[slot] = GPDF_EXCLUDED;
  }
  *out = comes;
  return result;
}

/* Whether a value of the source says what one of the destination says. */
static GPDF_Result equal(gpdf_Import * im, const GPDF_Object * a,
    const GPDF_Object * b, unsigned depth, size_t * steps, bool * out);

/* An entry of a stream's dictionary that says how its bytes are written. */
static bool of_writing(const char * name) {
  return !strcmp(name, "Length") || !strcmp(name, "Filter") ||
      !strcmp(name, "DecodeParms");
}

/*
 * Whether two dictionaries say the same: of two streams' dictionaries, leaving
 * aside how the bytes are written.
 */
static GPDF_Result equal_entries(gpdf_Import * im, const GPDF_Object * x,
    const GPDF_Object * y, bool streams, unsigned depth, size_t * steps,
    bool * out) {
  GPDF_Result result = GPDF_OK;
  size_t mine = 0;
  size_t others = 0;

  *out = true;
  for (size_t i = 0;
      result == GPDF_OK && *out && i < gpdf_dictionary_count(x); i++) {
    const char * name = terminated(im, gpdf_dictionary_key(x, i));
    const GPDF_Object * other;
    if (!name) {
      return GPDF_ERR_OOM;
    }
    if (streams && of_writing(name)) {
      continue;
    }
    mine++;
    other = gpdf_dictionary_find(y, name);
    *out = other != NULL;
    if (other) {
      result = equal(
          im, gpdf_dictionary_value(x, i), other, depth, steps, out);
    }
  }
  for (size_t i = 0;
      result == GPDF_OK && *out && i < gpdf_dictionary_count(y); i++) {
    const char * name = terminated(im, gpdf_dictionary_key(y, i));
    if (!name) {
      return GPDF_ERR_OOM;
    }
    others += !(streams && of_writing(name));
  }
  if (*out) {
    *out = mine == others;
  }
  return result;
}

/* Whether two streams hold the same: as written, or else decoded. */
static GPDF_Result equal_streams(gpdf_Import * im, const GPDF_Object * x,
    const GPDF_Object * y, unsigned depth, size_t * steps, bool * out) {
  GPDF_Decoded p = {0};
  GPDF_Decoded q = {0};
  GPDF_Result result = equal_entries(im, gpdf_stream_dictionary(x),
      gpdf_stream_dictionary(y), true, depth, steps, out);
  bool written = true;

  if (result != GPDF_OK || !*out) {
    return result;
  }
  for (int i = 0; result == GPDF_OK && written && i < 2; i++) {
    const char * name = i ? "DecodeParms" : "Filter";
    const GPDF_Object * a =
        gpdf_dictionary_find(gpdf_stream_dictionary(x), name);
    const GPDF_Object * b =
        gpdf_dictionary_find(gpdf_stream_dictionary(y), name);
    written = !a == !b;
    if (written && a) {
      result = equal(im, a, b, depth, steps, &written);
    }
  }
  if (result != GPDF_OK) {
    return result;
  }
  if (written && x->as.stream.length == y->as.stream.length &&
      (!x->as.stream.length ||
          !memcmp(x->as.stream.bytes, y->as.stream.bytes,
              x->as.stream.length))) {
    return GPDF_OK;
  }
  result = gpdf_doc_stream_decode(im->src, x, &p);
  if (result == GPDF_OK) {
    result = gpdf_doc_stream_decode(im->dst, y, &q);
  }
  /* Bytes an image filter still holds are not the image's. */
  *out = result == GPDF_OK && p.stopped == GPDF_FILTER_NONE &&
      q.stopped == GPDF_FILTER_NONE && p.length == q.length &&
      (!p.length || !memcmp(p.data, q.data, p.length));
  gpdf_decoded_clear(&p, im->src->allocator);
  gpdf_decoded_clear(&q, im->dst->allocator);
  /* What cannot be decoded is not known to be the same. */
  return result == GPDF_ERR_OOM ? result : GPDF_OK;
}

static GPDF_Result equal(gpdf_Import * im, const GPDF_Object * a,
    const GPDF_Object * b, unsigned depth, size_t * steps, bool * out) {
  const GPDF_Object * x = NULL;
  const GPDF_Object * y = NULL;
  GPDF_Result result = gpdf_doc_reach(im->src, a, &x);
  size_t count;

  *out = false;
  if (result == GPDF_OK) {
    result = gpdf_doc_reach(im->dst, b, &y);
  }
  /* The steps bound what a value that leads back to itself can cost. */
  if (result != GPDF_OK || !depth || !*steps || TYPE(x) != TYPE(y)) {
    return result;
  }
  --*steps;
  switch (TYPE(x)) {
  case GPDF_OBJECT_NULL:
    *out = true;
    return GPDF_OK;
  case GPDF_OBJECT_BOOLEAN:
    *out = x->as.boolean == y->as.boolean;
    return GPDF_OK;
  case GPDF_OBJECT_INTEGER:
  case GPDF_OBJECT_REAL: {
    double p = 0;
    double q = 0;
    (void)gpdf_object_number(x, &p);
    (void)gpdf_object_number(y, &q);
    *out = !(p < q) && !(q < p);
    return GPDF_OK;
  }
  case GPDF_OBJECT_STRING:
  case GPDF_OBJECT_NAME:
    *out = !compare_text(x, y);
    return GPDF_OK;
  case GPDF_OBJECT_ARRAY:
    count = gpdf_array_count(x);
    if (count != gpdf_array_count(y)) {
      return GPDF_OK;
    }
    *out = true;
    for (size_t i = 0; result == GPDF_OK && *out && i < count; i++) {
      result = equal(im, gpdf_array_get(x, i), gpdf_array_get(y, i),
          depth - 1, steps, out);
    }
    return result;
  case GPDF_OBJECT_DICTIONARY:
    return equal_entries(im, x, y, false, depth - 1, steps, out);
  case GPDF_OBJECT_STREAM:
    return equal_streams(im, x, y, depth - 1, steps, out);
  default:
    return GPDF_OK;
  }
}

GPDF_Result gpdf_import_equal(gpdf_Import * im, const GPDF_Object * a,
    const GPDF_Object * b, bool * out) {
  size_t steps = im->dst->limits.max_objects;
  return equal(im, a, b, im->dst->limits.max_nesting, &steps, out);
}

/* The types of a destination's elements. */
static GPDF_Result used_types(
    gpdf_Import * im, const GPDF_Object * root, gpdf_Names * out) {
  List stack = {0};
  size_t seen = 0;
  gpdf_Visited visited;
  GPDF_Result result = gpdf_visited_start(im->dst, &visited);
  const GPDF_Object * node = root;

  while (result == GPDF_OK) {
    const GPDF_Object * type = gpdf_dictionary_find(node, "S");
    const GPDF_Object * value = gpdf_dictionary_find(node, "K");
    const GPDF_Object * kids = NULL;
    if (TYPE(type) == GPDF_OBJECT_NAME) {
      result = add_name(im, out, type, NULL);
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_entry_of(im->dst, node, "K", &kids);
    }
    if (TYPE(kids) != GPDF_OBJECT_ARRAY) {
      kids = value;
    }
    for (size_t i = 0; result == GPDF_OK && i < kid_count(kids); i++) {
      const GPDF_Object * kid = kid_at(kids, i);
      if (!gpdf_visited(&visited, kid) &&
          ++seen <= im->dst->limits.max_objects) {
        result = push(im, &stack, kid);
      }
    }
    if (result != GPDF_OK || !stack.count) {
      break;
    }
    result = gpdf_doc_reach(im->dst, stack.items[--stack.count], &node);
  }
  list_free(im, &stack);
  gpdf_visited_end(im->dst, &visited);
  sort_names(out);
  return result;
}

/* Drop the repeats of sorted names. */
static void unique_names(gpdf_Names * names) {
  size_t kept = 0;
  for (size_t i = 0; i < names->count; i++) {
    if (!kept ||
        compare_text(names->items[kept - 1].name, names->items[i].name)) {
      names->items[kept++] = names->items[i];
    }
  }
  names->count = kept;
}

static bool means_itself(
    const GPDF_Object * value, const GPDF_Object * name) {
  return TYPE(value) == GPDF_OBJECT_NAME && !compare_text(value, name);
}

/*
 * A role with no mapping means itself.  Where one document uses a name so and
 * the other maps it, the source's is renamed, lest either change its meaning.
 */
static GPDF_Result unmapped_roles(gpdf_Import * im, const GPDF_Object * ours,
    const GPDF_Object * theirs_map, const GPDF_Object * ours_map) {
  gpdf_Names used = {0};
  gpdf_Names mapped = {0};
  gpdf_Names theirs = {0};
  gpdf_Names given = {0};
  GPDF_Result result = used_types(im, ours, &used);

  if (result == GPDF_OK) {
    result = dictionary_names(im, ours_map, &mapped);
  }
  if (result == GPDF_OK) {
    result = dictionary_names(im, theirs_map, &theirs);
  }
  unique_names(&used);
  sort_names(&im->used);
  unique_names(&im->used);
  /* The destination's unmapped name, which the source maps to another. */
  for (size_t i = 0; result == GPDF_OK && i < im->roles.count; i++) {
    gpdf_Name * name = &im->roles.items[i];
    if (!name->add || find(&mapped, name->name) || !find(&used, name->name) ||
        means_itself(name->value, name->name)) {
      continue;
    }
    if (im->options.structure == GPDF_COLLISION_KEEP) {
      name->add = false;
    } else if (im->options.structure == GPDF_COLLISION_REFUSE) {
      result = refuse(im);
    } else {
      result = fresh(
          im, &theirs, &mapped, &given, name->name, false, &name->to);
    }
  }
  /* The source's unmapped name, which the destination maps. */
  for (size_t i = 0; result == GPDF_OK && i < im->used.count; i++) {
    const GPDF_Object * type = im->used.items[i].name;
    const GPDF_Object * to = NULL;
    const gpdf_Name * mine = find(&mapped, type);
    if (!mine || find(&theirs, type) ||
        im->options.structure == GPDF_COLLISION_KEEP ||
        means_itself(mine->value, type)) {
      continue;
    }
    if (im->options.structure == GPDF_COLLISION_REFUSE) {
      result = refuse(im);
    } else {
      result = fresh(im, &theirs, &mapped, &given, type, false, &to);
      if (result == GPDF_OK) {
        result = add_name(im, &im->roles, type, NULL);
      }
      if (result == GPDF_OK) {
        gpdf_Name * made = &im->roles.items[im->roles.count - 1];
        made->to = to;
        made->add = false;
        sort_names(&im->roles);
      }
    }
  }
  names_free(im, &used);
  names_free(im, &mapped);
  names_free(im, &theirs);
  names_free(im, &given);
  return result;
}

/* A role map or class map of the source against the destination's. */
static GPDF_Result plan_map(gpdf_Import * im, const GPDF_Object * theirs,
    const GPDF_Object * ours, gpdf_Names * out) {
  gpdf_Names had = {0};
  gpdf_Names given = {0};
  GPDF_Result result = dictionary_names(im, theirs, out);

  if (result == GPDF_OK) {
    result = dictionary_names(im, ours, &had);
  }
  for (size_t i = 0; result == GPDF_OK && i < out->count; i++) {
    gpdf_Name * name = &out->items[i];
    const gpdf_Name * mine = find(&had, name->name);
    bool same = false;
    if (!mine) {
      continue;
    }
    size_t steps = im->dst->limits.max_objects;
    result = equal(im, name->value, mine->value, 32, &steps, &same);
    if (result != GPDF_OK || same ||
        im->options.structure == GPDF_COLLISION_KEEP) {
      name->add = false;
    } else if (im->options.structure == GPDF_COLLISION_REFUSE) {
      result = refuse(im);
    } else {
      result = fresh(im, out, &had, &given, name->name, false, &name->to);
    }
  }
  names_free(im, &had);
  names_free(im, &given);
  return result;
}

typedef struct Keys {
  gpdf_Import * im;
  int64_t past; /* One past the greatest. */
} Keys;

static GPDF_Result source_key(GPDF_Doc * doc, void * context,
    const GPDF_Object * key, const GPDF_Object * value) {
  gpdf_Import * im = context;
  int64_t number_of = 0;
  GPDF_Result result = GPDF_OK;
  (void)doc;
  (void)value;
  if (gpdf_object_integer(key, &number_of) == GPDF_OK) {
    result = gpdf_grow(im->dst, &im->parents, &im->parent_capacity,
        im->parent_count, sizeof *im->parents);
    if (result == GPDF_OK) {
      gpdf_ParentKey * made = &im->parents[im->parent_count++];
      made->from = number_of;
      made->to = 0;
      made->used = false;
    }
  }
  return result;
}

static GPDF_Result greatest_key(GPDF_Doc * doc, void * context,
    const GPDF_Object * key, const GPDF_Object * value) {
  Keys * keys = context;
  int64_t number_of = 0;
  (void)doc;
  (void)value;
  if (gpdf_object_integer(key, &number_of) == GPDF_OK &&
      number_of >= keys->past && number_of < INT32_MAX) {
    keys->past = number_of + 1;
  }
  return GPDF_OK;
}

static GPDF_Result plan_tags(gpdf_Import * im) {
  const GPDF_Object * theirs = NULL;
  const GPDF_Object * ours = NULL;
  const GPDF_Object * kids = NULL;
  const GPDF_Object * tree = NULL;
  const GPDF_Object * a = NULL;
  const GPDF_Object * b = NULL;
  gpdf_Names had = {0};
  Keys keys = {im, 0};
  GPDF_Result result = entry_in(im->src, "StructTreeRoot", &theirs);

  if (result != GPDF_OK || TYPE(theirs) != GPDF_OBJECT_DICTIONARY) {
    return result;
  }
  result = kids_of(im, theirs, &kids);
  for (size_t i = 0; result == GPDF_OK && i < kid_count(kids); i++) {
    bool comes = false;
    result =
        walk_element(im, kid_at(kids, i), SIZE_MAX, SIZE_MAX, 0, &comes);
  }
  if (result != GPDF_OK || !im->element_count) {
    return result;
  }
  im->tagged = true;
  sort_names(&im->identifiers);
  result = entry_in(im->dst, "StructTreeRoot", &ours);
  /* Identifiers. */
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->dst, ours, "IDTree", &tree);
  }
  if (result == GPDF_OK && TYPE(tree) == GPDF_OBJECT_DICTIONARY) {
    Gather gather = {im, &had};
    result = gpdf_doc_tree(im->dst, tree, "Names", gather_entry, &gather);
    sort_names(&had);
  }
  if (result == GPDF_OK) {
    result = settle(
        im, &im->identifiers, &had, im->options.structure, false);
  }
  names_free(im, &had);
  /* What a dropped identifier named has none. */
  for (size_t i = 0; i < im->identifiers.count; i++) {
    if (!im->identifiers.items[i].add) {
      im->identifiers.items[i].to = NULL;
    }
  }
  for (int i = 0; result == GPDF_OK && i < 2; i++) {
    const char * key = i ? "ClassMap" : "RoleMap";
    result = gpdf_doc_entry_of(im->src, theirs, key, &a);
    if (result == GPDF_OK) {
      result = gpdf_doc_entry_of(im->dst, ours, key, &b);
    }
    if (result == GPDF_OK) {
      result = plan_map(im, a, b, i ? &im->classes : &im->roles);
    }
    if (result == GPDF_OK && !i) {
      result = unmapped_roles(im, ours, a, b);
    }
  }
  /* The parent tree's keys, numbered after the destination's. */
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->dst, ours, "ParentTreeNextKey", &b);
  }
  if (result == GPDF_OK) {
    int64_t next = 0;
    if (gpdf_object_integer(b, &next) == GPDF_OK && next > 0 &&
        next < INT32_MAX) {
      keys.past = next;
    }
    result = gpdf_doc_entry_of(im->dst, ours, "ParentTree", &b);
  }
  if (result == GPDF_OK && TYPE(b) == GPDF_OBJECT_DICTIONARY) {
    result = gpdf_doc_tree(im->dst, b, "Nums", greatest_key, &keys);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->src, theirs, "ParentTree", &a);
  }
  if (result == GPDF_OK && TYPE(a) == GPDF_OBJECT_DICTIONARY) {
    result = gpdf_doc_tree(im->src, a, "Nums", source_key, im);
  }
  for (size_t i = 0; i < im->parent_count; i++) {
    im->parents[i].to = keys.past + (int64_t)i;
  }
  im->next_key = keys.past + (int64_t)im->parent_count;
  return result;
}

/* A role or a class as the destination is to know it. */
static GPDF_Result renamed(gpdf_Import * im, const gpdf_Names * names,
    const GPDF_Object * value, const GPDF_Object ** out) {
  const gpdf_Name * name =
      TYPE(value) == GPDF_OBJECT_NAME ? find(names, value) : NULL;
  return gpdf_object_copy(
      im->dst->edits, name && name->to ? name->to : value, 1, out);
}

/* Note that an element owns marked content of a page. */
static GPDF_Result note_marked(gpdf_Import * im, const gpdf_Element * made,
    size_t page, const GPDF_Object * mcid) {
  int64_t number_of = 0;
  GPDF_Result result = GPDF_OK;

  if (page != SIZE_MAX && gpdf_object_integer(mcid, &number_of) == GPDF_OK &&
      number_of >= 0 && number_of < (int64_t)im->dst->limits.max_objects) {
    result = gpdf_grow(im->dst, &im->marked, &im->marked_capacity,
        im->marked_count, sizeof *im->marked);
    if (result == GPDF_OK) {
      gpdf_Marked * item = &im->marked[im->marked_count++];
      item->page = page;
      item->mcid = number_of;
      item->element = made->to;
    }
  }
  return result;
}

/* /C is a class, or classes each with a revision number after it. */
static GPDF_Result renamed_classes(gpdf_Import * im,
    const GPDF_Object * value, const GPDF_Object ** out) {
  List list = {0};
  GPDF_Result result = GPDF_OK;

  if (TYPE(value) != GPDF_OBJECT_ARRAY) {
    return renamed(im, &im->classes, value, out);
  }
  for (size_t i = 0; result == GPDF_OK && i < gpdf_array_count(value); i++) {
    const GPDF_Object * item = NULL;
    result = renamed(im, &im->classes, gpdf_array_get(value, i), &item);
    if (result == GPDF_OK) {
      result = push(im, &list, item);
    }
  }
  if (result == GPDF_OK) {
    result = array_of(im, &list, out);
  }
  list_free(im, &list);
  return result;
}

static GPDF_Result element_kids(gpdf_Import * im, const gpdf_Element * made,
    const GPDF_Object * element, const GPDF_Object ** out) {
  const GPDF_Object * kids = NULL;
  List list = {0};
  GPDF_Result result = kids_of(im, element, &kids);

  *out = NULL;
  for (size_t i = 0; result == GPDF_OK && i < kid_count(kids); i++) {
    const GPDF_Object * kid = kid_at(kids, i);
    const GPDF_Object * followed = NULL;
    const GPDF_Object * item = NULL;
    size_t slot = slot_of(im, kid);
    if (TYPE(kid) == GPDF_OBJECT_INTEGER) {
      if (made->page_taken) {
        result = gpdf_object_copy(im->dst->edits, kid, 0, &item);
        if (result == GPDF_OK) {
          result = note_marked(im, made, made->page, kid);
        }
      }
    } else if (slot != SIZE_MAX && (im->flags[slot] & GPDF_AT_ELEMENT)) {
      if (im->flags[slot] & GPDF_AT_KEPT) {
        GPDF_Ref to = {im->map[slot], 0};
        result = reference(im, to, &item);
      }
    } else {
      result = gpdf_doc_reach(im->src, kid, &followed);
      if (result == GPDF_OK &&
          TYPE(followed) == GPDF_OBJECT_DICTIONARY &&
          !gpdf_dictionary_find(followed, "S") &&
          content_taken(im, followed, made->page_taken)) {
        result = gpdf_import_value(im, kid, &item);
        /* Content of a form's own stream is not the page's. */
        if (result == GPDF_OK && !gpdf_dictionary_find(followed, "Stm")) {
          result = note_marked(im, made, page_slot(im, followed, made->page),
              gpdf_dictionary_find(followed, "MCID"));
        }
      }
    }
    if (result == GPDF_OK && item) {
      result = push(im, &list, item);
    }
  }
  if (result == GPDF_OK && list.count) {
    result = array_of(im, &list, out);
  }
  list_free(im, &list);
  return result;
}

/* One element as the destination is to have it. */
static GPDF_Result build_element(gpdf_Import * im, size_t index,
    const GPDF_Object * language) {
  static const char * const REBUILT[] = {"P", "K", "S", "C", "ID"};
  static const GPDF_Object * const NONE[5] = {0};
  const gpdf_Element * made = &im->elements[index];
  const char * keys[7] = {"P", "K", "S", "C", "ID", "Pg", "Lang"};
  const GPDF_Object * values[7] = {0};
  const GPDF_Object * element = NULL;
  const GPDF_Object * item = NULL;
  const GPDF_Object * rest = NULL;
  const GPDF_Object * converted = NULL;
  const GPDF_Object * built = NULL;
  size_t count = 5;
  GPDF_Result result = reference(im, made->from, &item);

  if (result == GPDF_OK) {
    result = gpdf_doc_reach(im->src, item, &element);
  }
  if (result == GPDF_OK) {
    result = gpdf_dictionary_with(
        im->src, im->scratch, element, REBUILT, NONE, 5, &rest);
  }
  if (result == GPDF_OK) {
    result = gpdf_import_value(im, rest, &converted);
  }
  if (result == GPDF_OK) {
    result = reference(im,
        made->parent == SIZE_MAX ? im->structure
                                 : im->elements[made->parent].to,
        &values[0]);
  }
  if (result == GPDF_OK) {
    result = element_kids(im, made, element, &values[1]);
  }
  if (result == GPDF_OK) {
    result = renamed(
        im, &im->roles, gpdf_dictionary_find(element, "S"), &values[2]);
  }
  if (result == GPDF_OK && gpdf_dictionary_find(element, "C")) {
    result = renamed_classes(
        im, gpdf_dictionary_find(element, "C"), &values[3]);
  }
  if (result == GPDF_OK && made->id) {
    const gpdf_Name * name = find(&im->identifiers, made->id);
    if (name && name->to) {
      result = gpdf_object_copy(im->dst->edits, name->to, 0, &values[4]);
    }
  }
  /* A page that does not come is not named. */
  if (result == GPDF_OK &&
      TYPE(gpdf_dictionary_find(converted, "Pg")) == GPDF_OBJECT_NULL) {
    count = 6;
  }
  if (result == GPDF_OK && made->parent == SIZE_MAX && language &&
      !gpdf_dictionary_find(element, "Lang")) {
    keys[count] = "Lang";
    values[count++] = language;
  }
  if (result == GPDF_OK) {
    result = with(im, converted, keys, values, count, &built);
  }
  return result == GPDF_OK ? gpdf_doc_set(im->dst, made->to, built) : result;
}

/* A role map or class map of the destination with the source's added. */
static GPDF_Result join_map(gpdf_Import * im, const GPDF_Object * ours,
    const char * key, const gpdf_Names * theirs, bool values_are_roles) {
  const GPDF_Object * map = NULL;
  bool added = false;
  GPDF_Result result = gpdf_doc_entry_of(im->dst, ours, key, &map);

  for (size_t i = 0; result == GPDF_OK && i < theirs->count; i++) {
    const gpdf_Name * name = &theirs->items[i];
    const GPDF_Object * value = NULL;
    const char * entry;
    if (!name->add) {
      continue;
    }
    entry = terminated(im, name->to);
    if (!entry) {
      return GPDF_ERR_OOM;
    }
    /* A role may stand for another role of the same map. */
    result = values_are_roles && TYPE(name->value) == GPDF_OBJECT_NAME
        ? renamed(im, theirs, name->value, &value)
        : gpdf_import_value(im, name->value, &value);
    if (result == GPDF_OK) {
      result = with_one(im, map, entry, value, &map);
      added = true;
    }
  }
  if (result == GPDF_OK && added) {
    result = gpdf_changes_add(&im->root, key, map);
  }
  return result;
}

static GPDF_Result join_identifiers(
    gpdf_Import * im, const GPDF_Object * ours) {
  const GPDF_Object * tree = NULL;
  const GPDF_Object * array = NULL;
  const GPDF_Object * made = NULL;
  gpdf_Names had = {0};
  Pair * pairs = NULL;
  const GPDF_Object ** flat = NULL;
  size_t most = im->element_count;
  size_t count = 0;
  bool added = false;
  GPDF_Result result = gpdf_doc_entry_of(im->dst, ours, "IDTree", &tree);

  if (result == GPDF_OK && TYPE(tree) == GPDF_OBJECT_DICTIONARY) {
    Gather gather = {im, &had};
    result = gpdf_doc_tree(im->dst, tree, "Names", gather_entry, &gather);
  }
  if (result == GPDF_OK) {
    pairs = im->dst->allocator->malloc_fn(
        im->dst->allocator->ctx, (had.count + most) * sizeof *pairs);
    flat = im->dst->allocator->malloc_fn(
        im->dst->allocator->ctx, (had.count + most) * 2 * sizeof *flat);
    result = pairs && flat ? GPDF_OK : GPDF_ERR_OOM;
  }
  for (size_t i = 0; result == GPDF_OK && i < had.count; i++) {
    pairs[count].key = had.items[i].name;
    pairs[count++].value = had.items[i].value;
  }
  for (size_t i = 0; result == GPDF_OK && i < im->element_count; i++) {
    const gpdf_Name * name = im->elements[i].id
        ? find(&im->identifiers, im->elements[i].id)
        : NULL;
    if (name && name->to) {
      pairs[count].key = name->to;
      result = reference(im, im->elements[i].to, &pairs[count++].value);
      added = true;
    }
  }
  if (result == GPDF_OK && added) {
    qsort(pairs, count, sizeof *pairs, compare_pairs);
    for (size_t i = 0; i < count; i++) {
      flat[2 * i] = pairs[i].key;
      flat[2 * i + 1] = pairs[i].value;
    }
    result = gpdf_object_new_array(im->dst->edits, flat, count * 2, &array);
    if (result == GPDF_OK) {
      result = with_one(im, NULL, "Names", array, &made);
    }
    if (result == GPDF_OK) {
      result = gpdf_changes_add(&im->root, "IDTree", made);
    }
  }
  im->dst->allocator->free_fn(im->dst->allocator->ctx, pairs);
  im->dst->allocator->free_fn(im->dst->allocator->ctx, (void *)flat);
  names_free(im, &had);
  return result;
}

static GPDF_Result begin_tags(gpdf_Import * im) {
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * ours = NULL;
  const GPDF_Object * had = NULL;
  const GPDF_Object * made = NULL;
  const GPDF_Object * a = NULL;
  const GPDF_Object * b = NULL;
  const GPDF_Object * language = NULL;
  List list = {0};
  GPDF_Result result;

  if (!im->tagged) {
    return GPDF_OK;
  }
  result = gpdf_doc_catalog(im->dst, &catalog);
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->dst, catalog, "StructTreeRoot", &ours);
  }
  if (result == GPDF_OK &&
      (gpdf_object_reference(
           gpdf_dictionary_find(catalog, "StructTreeRoot"),
           &im->structure) != GPDF_OK ||
          TYPE(ours) != GPDF_OBJECT_DICTIONARY)) {
    result = gpdf_import_reserve(im, &im->structure);
    if (result == GPDF_OK && TYPE(ours) != GPDF_OBJECT_DICTIONARY) {
      const GPDF_Object * type = NULL;
      result = gpdf_object_new_name(
          im->dst->edits, "StructTreeRoot", 14, &type);
      if (result == GPDF_OK) {
        result = with_one(im, NULL, "Type", type, &ours);
      }
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_set(im->dst, im->structure, ours);
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_resolve(im->dst, im->structure, &ours);
    }
  }
  for (size_t i = 0; result == GPDF_OK && i < im->element_count; i++) {
    size_t slot;
    result = gpdf_import_reserve(im, &im->elements[i].to);
    slot = gpdf_doc_named(im->src, im->elements[i].from);
    if (result == GPDF_OK && slot < im->src->slot_count) {
      im->map[slot] = im->elements[i].to.number;
    }
  }
  /* A language of the source that is not the destination's goes with it. */
  if (result == GPDF_OK) {
    result = entry_in(im->src, "Lang", &a);
  }
  if (result == GPDF_OK) {
    result = entry_in(im->dst, "Lang", &b);
  }
  if (result == GPDF_OK && TYPE(a) == GPDF_OBJECT_STRING &&
      (TYPE(b) != GPDF_OBJECT_STRING || compare_text(a, b))) {
    result = gpdf_object_copy(im->dst->edits, a, 0, &language);
  }
  for (size_t i = 0; result == GPDF_OK && i < im->element_count; i++) {
    result = build_element(im, i, language);
  }
  /* The root's kids: its own, then the source's. */
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->dst, ours, "K", &had);
  }
  if (result == GPDF_OK) {
    result = TYPE(had) == GPDF_OBJECT_ARRAY
        ? push_had(im, &list, had)
        : TYPE(had) == GPDF_OBJECT_NULL
            ? GPDF_OK
            : push(im, &list, gpdf_dictionary_find(ours, "K"));
  }
  for (size_t i = 0; result == GPDF_OK && i < im->element_count; i++) {
    if (im->elements[i].parent == SIZE_MAX) {
      const GPDF_Object * item = NULL;
      result = reference(im, im->elements[i].to, &item);
      if (result == GPDF_OK) {
        result = push(im, &list, item);
      }
    }
  }
  if (result == GPDF_OK) {
    result = array_of(im, &list, &made);
  }
  list_free(im, &list);
  if (result == GPDF_OK) {
    result = gpdf_changes_add(&im->root, "K", made);
  }
  if (result == GPDF_OK) {
    result = join_map(im, ours, "RoleMap", &im->roles, true);
  }
  if (result == GPDF_OK) {
    result = join_map(im, ours, "ClassMap", &im->classes, false);
  }
  if (result == GPDF_OK) {
    result = join_identifiers(im, ours);
  }
  return result;
}

typedef struct Parents {
  gpdf_Import * im;
  Pair * pairs;
  size_t count;
  size_t capacity;
  bool source;
} Parents;

static int compare_marked(const void * a, const void * b) {
  const gpdf_Marked * x = a;
  const gpdf_Marked * y = b;
  if (x->page != y->page) {
    return x->page < y->page ? -1 : 1;
  }
  return x->mcid < y->mcid ? -1 : x->mcid > y->mcid;
}

/*
 * A source need not tie its pages to the parent tree; a reader of the result,
 * which has one, looks there.  Such a page is given its entry from the marked
 * content the elements name.
 */
static GPDF_Result synthesize_parents(gpdf_Import * im, Parents * p) {
  GPDF_Result result = GPDF_OK;
  size_t start = 0;

  if (im->marked_count) {
    qsort(im->marked, im->marked_count, sizeof *im->marked, compare_marked);
  }
  while (result == GPDF_OK && start < im->marked_count) {
    const size_t slot = im->marked[start].page;
    size_t end = start;
    size_t length;
    const GPDF_Object * page = NULL;
    const GPDF_Object * made = NULL;
    const GPDF_Object ** items = NULL;
    const GPDF_Object * key = NULL;
    const GPDF_Object * array = NULL;
    GPDF_Ref to = {0, 0};

    while (end < im->marked_count && im->marked[end].page == slot) {
      end++;
    }
    length = (size_t)im->marked[end - 1].mcid + 1;
    if (slot < im->src->slot_count && (im->flags[slot] & GPDF_AT_TAKEN)) {
      to.number = im->map[slot];
    }
    if (to.number) {
      result = gpdf_doc_resolve(im->dst, to, &page);
    }
    if (result == GPDF_OK && to.number &&
        !gpdf_dictionary_find(page, "StructParents")) {
      items = im->dst->allocator->malloc_fn(
          im->dst->allocator->ctx, length * sizeof *items);
      result = items ? GPDF_OK : GPDF_ERR_OOM;
      for (size_t i = 0; result == GPDF_OK && i < length; i++) {
        items[i] = im->dst->null;
      }
      for (size_t i = start; result == GPDF_OK && i < end; i++) {
        result = reference(
            im, im->marked[i].element, &items[im->marked[i].mcid]);
      }
      if (result == GPDF_OK) {
        result = gpdf_object_new_array(im->dst->edits, items, length, &array);
      }
      im->dst->allocator->free_fn(im->dst->allocator->ctx, (void *)items);
      if (result == GPDF_OK) {
        result = number(im, im->next_key++, &key);
      }
      if (result == GPDF_OK) {
        result = with_one(im, page, "StructParents", key, &made);
      }
      if (result == GPDF_OK) {
        result = gpdf_doc_set(im->dst, to, made);
      }
      if (result == GPDF_OK) {
        result = gpdf_grow(
            im->dst, &p->pairs, &p->capacity, p->count, sizeof *p->pairs);
      }
      if (result == GPDF_OK) {
        p->pairs[p->count].key = key;
        p->pairs[p->count++].value = array;
      }
    }
    start = end;
  }
  return result;
}

/* One element the parent tree names, or null for one that did not come. */
static GPDF_Result parent_of(gpdf_Import * im, const GPDF_Object * item,
    const GPDF_Object ** out) {
  size_t slot = slot_of(im, item);
  if (slot != SIZE_MAX && (im->flags[slot] & GPDF_AT_KEPT)) {
    GPDF_Ref to = {im->map[slot], 0};
    return reference(im, to, out);
  }
  *out = im->dst->null;
  return GPDF_OK;
}

static GPDF_Result parent_entry(GPDF_Doc * doc, void * context,
    const GPDF_Object * key, const GPDF_Object * value) {
  Parents * p = context;
  gpdf_Import * im = p->im;
  const GPDF_Object * new_key = NULL;
  const GPDF_Object * new_value = NULL;
  int64_t old = 0;
  GPDF_Result result = GPDF_OK;
  (void)doc;

  if (gpdf_object_integer(key, &old) != GPDF_OK) {
    return GPDF_OK;
  }
  if (!p->source) {
    result = gpdf_object_copy(im->dst->edits, key, 0, &new_key);
    if (result == GPDF_OK) {
      result = gpdf_object_copy(
          im->dst->edits, value, im->dst->limits.max_nesting, &new_value);
    }
  } else {
    const GPDF_Object * followed = NULL;
    size_t at = 0;
    while (at < im->parent_count &&
        !(im->parents[at].from == old && im->parents[at].used)) {
      at++;
    }
    if (at == im->parent_count) {
      return GPDF_OK;
    }
    im->parents[at].used = false; /* A key twice is written once. */
    result = number(im, im->parents[at].to, &new_key);
    if (result == GPDF_OK) {
      result = gpdf_doc_reach(im->src, value, &followed);
    }
    if (result == GPDF_OK && TYPE(followed) == GPDF_OBJECT_ARRAY) {
      List list = {0};
      for (size_t i = 0;
          result == GPDF_OK && i < gpdf_array_count(followed); i++) {
        const GPDF_Object * item = NULL;
        result = parent_of(im, gpdf_array_get(followed, i), &item);
        if (result == GPDF_OK) {
          result = push(im, &list, item);
        }
      }
      if (result == GPDF_OK) {
        result = array_of(im, &list, &new_value);
      }
      list_free(im, &list);
    } else if (result == GPDF_OK) {
      result = parent_of(im, value, &new_value);
    }
  }
  if (result == GPDF_OK) {
    result = gpdf_grow(
        im->dst, &p->pairs, &p->capacity, p->count, sizeof *p->pairs);
  }
  if (result == GPDF_OK) {
    p->pairs[p->count].key = new_key;
    p->pairs[p->count++].value = new_value;
  }
  return result;
}

static int compare_keys(const void * a, const void * b) {
  int64_t x = 0;
  int64_t y = 0;
  (void)gpdf_object_integer(((const Pair *)a)->key, &x);
  (void)gpdf_object_integer(((const Pair *)b)->key, &y);
  return (x > y) - (x < y);
}

/* The parent tree, now that it is known which keys came, and the root. */
static GPDF_Result finish_tags(gpdf_Import * im) {
  static const char * const MARKED[] = {"Marked"};
  const GPDF_Object * theirs = NULL;
  const GPDF_Object * root = NULL;
  const GPDF_Object * tree = NULL;
  const GPDF_Object * array = NULL;
  const GPDF_Object * value = NULL;
  const GPDF_Object * made = NULL;
  const GPDF_Object * info = NULL;
  const GPDF_Object * ours = NULL;
  Parents p = {im, NULL, 0, 0, false};
  const GPDF_Object ** flat = NULL;
  bool marked = false;
  GPDF_Result result;

  if (!im->tagged) {
    return GPDF_OK;
  }
  result = gpdf_doc_resolve(im->dst, im->structure, &root);
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->dst, root, "ParentTree", &tree);
  }
  if (result == GPDF_OK && TYPE(tree) == GPDF_OBJECT_DICTIONARY) {
    result = gpdf_doc_tree(im->dst, tree, "Nums", parent_entry, &p);
  }
  if (result == GPDF_OK) {
    result = entry_in(im->src, "StructTreeRoot", &theirs);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->src, theirs, "ParentTree", &tree);
  }
  p.source = true;
  if (result == GPDF_OK && TYPE(tree) == GPDF_OBJECT_DICTIONARY) {
    result = gpdf_doc_tree(im->src, tree, "Nums", parent_entry, &p);
  }
  if (result == GPDF_OK) {
    result = synthesize_parents(im, &p);
  }
  if (result == GPDF_OK) {
    flat = im->dst->allocator->malloc_fn(
        im->dst->allocator->ctx, (p.count * 2 + 1) * sizeof *flat);
    result = flat ? GPDF_OK : GPDF_ERR_OOM;
  }
  if (result == GPDF_OK) {
    if (p.count) {
      qsort(p.pairs, p.count, sizeof *p.pairs, compare_keys);
    }
    for (size_t i = 0; i < p.count; i++) {
      flat[2 * i] = p.pairs[i].key;
      flat[2 * i + 1] = p.pairs[i].value;
    }
    result =
        gpdf_object_new_array(im->dst->edits, flat, p.count * 2, &array);
  }
  if (result == GPDF_OK) {
    result = with_one(im, NULL, "Nums", array, &made);
  }
  if (result == GPDF_OK) {
    result = gpdf_changes_add(&im->root, "ParentTree", made);
  }
  if (result == GPDF_OK) {
    result = number(im, im->next_key, &value);
  }
  if (result == GPDF_OK) {
    result = gpdf_changes_add(&im->root, "ParentTreeNextKey", value);
  }
  if (result == GPDF_OK) {
    result = with(
        im, root, im->root.keys, im->root.values, im->root.count, &made);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_set(im->dst, im->structure, made);
  }
  if (result == GPDF_OK) {
    result = reference(im, im->structure, &value);
  }
  if (result == GPDF_OK) {
    result = gpdf_changes_add(&im->catalog, "StructTreeRoot", value);
  }
  /*
   * A source that is marked as tagged marks the result, though pages of the
   * destination may have no tags: readers show none of an unmarked file's.
   */
  if (result == GPDF_OK) {
    result = entry_in(im->src, "MarkInfo", &info);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->src, info, "Marked", &value);
  }
  if (result == GPDF_OK) {
    (void)gpdf_object_boolean(value, &marked);
    result = entry_in(im->dst, "MarkInfo", &ours);
  }
  if (result == GPDF_OK && marked) {
    result = gpdf_object_new_boolean(im->dst->edits, true, &value);
    if (result == GPDF_OK) {
      result = with(im, ours, MARKED, &value, 1, &made);
    }
    if (result == GPDF_OK) {
      result = gpdf_changes_add(&im->catalog, "MarkInfo", made);
    }
  }
  im->dst->allocator->free_fn(im->dst->allocator->ctx, p.pairs);
  im->dst->allocator->free_fn(im->dst->allocator->ctx, (void *)flat);
  return result;
}

/* ---- The three steps --------------------------------------------------- */

typedef GPDF_Result (*Step)(gpdf_Import * im);

static GPDF_Result run(gpdf_Import * im, const Step * steps, size_t count) {
  GPDF_Result result = GPDF_OK;
  for (size_t i = 0; result == GPDF_OK && i < count; i++) {
    result = steps[i](im);
  }
  return result;
}

GPDF_Result gpdf_carry_plan(gpdf_Import * im) {
  static const Step STEPS[] = {plan_form, plan_destinations,
      plan_attachments, plan_scripts, plan_layers, plan_tags};
  return run(im, STEPS, sizeof STEPS / sizeof STEPS[0]);
}

GPDF_Result gpdf_carry_begin(gpdf_Import * im) {
  static const Step STEPS[] = {begin_tags, begin_form, begin_destinations,
      begin_attachments, begin_scripts, begin_outlines, begin_layers,
      gpdf_carry_document_begin};
  return run(im, STEPS, sizeof STEPS / sizeof STEPS[0]);
}

GPDF_Result gpdf_carry_finish(gpdf_Import * im) {
  static const Step STEPS[] = {finish_form, finish_layers, finish_tags,
      gpdf_carry_document_finish};
  return run(im, STEPS, sizeof STEPS / sizeof STEPS[0]);
}

void gpdf_carry_free(gpdf_Import * im) {
  const GPDF_Allocator * allocator = im->dst->allocator;
  allocator->free_fn(allocator->ctx, im->roots);
  allocator->free_fn(allocator->ctx, im->patches);
  allocator->free_fn(allocator->ctx, im->elements);
  allocator->free_fn(allocator->ctx, im->parents);
  allocator->free_fn(allocator->ctx, im->marked);
  names_free(im, &im->used);
  names_free(im, &im->destinations[0]);
  names_free(im, &im->destinations[1]);
  names_free(im, &im->attachments);
  names_free(im, &im->roles);
  names_free(im, &im->classes);
  names_free(im, &im->identifiers);
  names_free(im, &im->scripts);
  for (int c = 0; c < GPDF_APPEARANCE_RESOURCES; c++) {
    names_free(im, &im->resources[c]);
  }
  allocator->free_fn(allocator->ctx, im->beads);
}
