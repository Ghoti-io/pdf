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
 * @file assemble.c
 *
 * New documents, and the page tree rewritten.  A tree that is changed is made
 * one node, which every reader takes: it needs no search for where a page goes
 * and leaves nothing inherited to apply to a page it was not meant for.
 */

#include "../object/internal.h"
#include "assemble.h"

#include <ghoti.io/pdf/edit.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- A new document ---------------------------------------------------- */

GPDF_Result gpdf_doc_create(
    const GPDF_Allocator * allocator, GPDF_Doc ** out) {
  static const char * const OBJECTS[] = {
      "1 0 obj\n<</Type /Catalog /Pages 2 0 R>>\nendobj\n",
      "2 0 obj\n<</Type /Pages /Kids [] /Count 0>>\nendobj\n"};
  GPDF_LoadOptions options = {0};
  GPDF_Source * source = NULL;
  GPDF_Doc * doc = NULL;
  char text[256];
  size_t offsets[2];
  size_t length;
  size_t table;
  char * bytes;
  GPDF_Result result;

  if (!out) {
    return GPDF_ERR_INVALID;
  }
  if (!allocator) {
    allocator = gpdf_allocator_default();
  }
  length = (size_t)snprintf(text, sizeof text, "%%PDF-1.7\n");
  for (int i = 0; i < 2; i++) {
    offsets[i] = length;
    length += (size_t)snprintf(
        text + length, sizeof text - length, "%s", OBJECTS[i]);
  }
  table = length;
  length += (size_t)snprintf(text + length, sizeof text - length,
      "xref\n0 3\n0000000000 65535 f \n%010zu 00000 n \n%010zu 00000 n \n"
      "trailer\n<</Size 3/Root 1 0 R>>\nstartxref\n%zu\n%%%%EOF\n",
      offsets[0], offsets[1], table);
  bytes = allocator->malloc_fn(allocator->ctx, length);
  if (!bytes) {
    return GPDF_ERR_OOM;
  }
  memcpy(bytes, text, length);
  result = gpdf_source_create_memory(allocator, bytes, length, &source);
  options.strict = true;
  if (result == GPDF_OK) {
    result = gpdf_doc_load(allocator, source, &options, &doc);
  }
  if (result != GPDF_OK) {
    gpdf_source_destroy(source);
    allocator->free_fn(allocator->ctx, bytes);
    return result;
  }
  doc->strict = false;
  doc->own_source = source;
  doc->own_bytes = bytes;
  *out = doc;
  return GPDF_OK;
}

/* ---- Shared ------------------------------------------------------------ */

GPDF_Result gpdf_dictionary_with(GPDF_Doc * doc, GPDF_Arena * arena,
    const GPDF_Object * dictionary, const char * const * keys,
    const GPDF_Object * const * values, size_t count,
    const GPDF_Object ** out) {
  size_t have = gpdf_dictionary_count(dictionary);
  const GPDF_Object ** parts = doc->allocator->malloc_fn(
      doc->allocator->ctx, (have + count + 1) * 2 * sizeof *parts);
  const GPDF_Object ** items;
  size_t made = 0;
  GPDF_Result result = GPDF_OK;

  if (!parts) {
    return GPDF_ERR_OOM;
  }
  items = parts + have + count + 1;
  for (size_t i = 0; i < have; i++) {
    const GPDF_Object * key = gpdf_dictionary_key(dictionary, i);
    size_t k = 0;
    while (k < count &&
        !(key->as.text.length == strlen(keys[k]) &&
            !memcmp(key->as.text.bytes, keys[k], key->as.text.length))) {
      k++;
    }
    if (k == count) {
      parts[made] = key;
      items[made++] = gpdf_dictionary_value(dictionary, i);
    }
  }
  for (size_t k = 0; result == GPDF_OK && k < count; k++) {
    if (values[k]) {
      result = gpdf_object_new_name(
          arena, keys[k], strlen(keys[k]), &parts[made]);
      items[made++] = values[k];
    }
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_dictionary(arena, parts, items, made, out);
  }
  doc->allocator->free_fn(doc->allocator->ctx, (void *)parts);
  return result;
}

GPDF_Result gpdf_doc_edit_catalog(GPDF_Doc * doc, GPDF_Arena * arena,
    const char * const * keys, const GPDF_Object * const * values,
    size_t count) {
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * made = NULL;
  GPDF_Ref ref = {0, 0};
  GPDF_Result result = gpdf_catalog_ref(doc, &ref);

  if (result == GPDF_OK) {
    result = gpdf_doc_resolve(doc, ref, &catalog);
  }
  if (result == GPDF_OK) {
    result = gpdf_dictionary_with(
        doc, arena, catalog, keys, values, count, &made);
  }
  return result == GPDF_OK ? gpdf_doc_set(doc, ref, made) : result;
}

GPDF_Result gpdf_catalog_ref(GPDF_Doc * doc, GPDF_Ref * out) {
  const GPDF_Object * root = gpdf_dictionary_find(doc->trailer, "Root");
  GPDF_Result result;

  if (gpdf_object_reference(root, out) == GPDF_OK) {
    return GPDF_OK;
  }
  if (gpdf_object_type(root) != GPDF_OBJECT_DICTIONARY) {
    return gpdf_doc_refuse(doc, GPDF_ERR_CORRUPT, GPDF_DIAG_NO_CATALOG, 0);
  }
  result = gpdf_doc_add(doc, root, out);
  return result == GPDF_OK ? gpdf_doc_set_trailer(doc, "Root", out) : result;
}

/* ---- A page written inside its parent ---------------------------------- */

#define MOST_INLINE 64

GPDF_Result gpdf_doc_page_own(
    GPDF_Doc * doc, size_t page, struct gpdf_Features ** held) {
  static const char * const KIDS[] = {"Kids"};
  gpdf_Features * f = NULL;
  GPDF_Arena * arena = NULL;
  const GPDF_Object * chain[MOST_INLINE + 1];
  uint32_t kid[MOST_INLINE];
  const GPDF_Object * value = NULL;
  GPDF_Ref anchor = {0, 0};
  GPDF_Ref made = {0, 0};
  uint32_t at;
  size_t depth = 0;
  GPDF_Result result = gpdf_doc_check_open(doc);

  *held = NULL;
  if (result == GPDF_OK) {
    result = gpdf_doc_page_tree(doc, &f);
  }
  if (result != GPDF_OK || page >= f->page_count) {
    return result == GPDF_OK ? GPDF_ERR_INVALID : result;
  }
  for (at = f->pages[page]; !f->nodes[at].ref.number; at = f->nodes[at].parent) {
    if (depth == MOST_INLINE || f->nodes[at].parent == at) {
      return GPDF_ERR_UNSUPPORTED;
    }
    kid[depth++] = f->nodes[at].kid;
  }
  if (!depth) {
    return GPDF_OK;
  }
  anchor = f->nodes[at].ref;
  *held = doc->features;
  doc->features = NULL;
  result = gpdf_doc_resolve(doc, anchor, &chain[0]);
  /* Down from the nearest object to the page. */
  for (size_t d = 0; result == GPDF_OK && d < depth; d++) {
    const GPDF_Object * kids = NULL;
    result = gpdf_doc_entry_of(doc, chain[d], "Kids", &kids);
    if (result == GPDF_OK) {
      chain[d + 1] = gpdf_array_get(kids, kid[depth - 1 - d]);
      if (gpdf_object_type(chain[d + 1]) != GPDF_OBJECT_DICTIONARY) {
        result = GPDF_ERR_CORRUPT;
      }
    }
  }
  if (result == GPDF_OK) {
    result = gpdf_arena_create(doc->allocator, &arena);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_add(doc, chain[depth], &made);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_reference(arena, made, &value);
  }
  /* And back up, each node naming the one remade below it. */
  for (size_t d = depth; result == GPDF_OK && d > 0; d--) {
    const GPDF_Object * kids = NULL;
    const GPDF_Object * array = NULL;
    const GPDF_Object ** items = NULL;
    size_t count = 0;
    result = gpdf_doc_entry_of(doc, chain[d - 1], "Kids", &kids);
    if (result == GPDF_OK) {
      count = gpdf_array_count(kids);
      items = gpdf_arena_alloc(arena, (count + 1) * sizeof *items);
      result = items ? GPDF_OK : GPDF_ERR_OOM;
    }
    if (result == GPDF_OK) {
      for (size_t i = 0; i < count; i++) {
        items[i] = i == kid[depth - d] ? value : gpdf_array_get(kids, i);
      }
      result = gpdf_object_new_array(arena, items, count, &array);
    }
    if (result == GPDF_OK) {
      result = gpdf_dictionary_with(
          doc, arena, chain[d - 1], KIDS, &array, 1, &value);
    }
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_set(doc, anchor, value);
  }
  gpdf_arena_destroy(arena);
  return result;
}

void gpdf_doc_page_owned(GPDF_Doc * doc, struct gpdf_Features * held) {
  gpdf_Features * now = doc->features;
  if (held) {
    doc->features = held;
    gpdf_doc_features_free(doc);
    doc->features = now;
  }
}

/* ---- Labels ------------------------------------------------------------ */

typedef struct Range {
  int64_t start;
  const GPDF_Object * value;
} Range;

typedef struct Ranges {
  GPDF_Doc * doc;
  Range * items;
  size_t count;
  size_t capacity;
} Ranges;

static GPDF_Result range_entry(GPDF_Doc * doc, void * context,
    const GPDF_Object * key, const GPDF_Object * value) {
  Ranges * r = context;
  const GPDF_Object * object = NULL;
  int64_t start = 0;
  GPDF_Result result;

  if (gpdf_object_integer(key, &start) != GPDF_OK || start < 0) {
    return GPDF_OK;
  }
  result = gpdf_doc_reach(doc, value, &object);
  if (result == GPDF_OK && gpdf_object_type(object) == GPDF_OBJECT_DICTIONARY) {
    result = gpdf_grow(
        doc, &r->items, &r->capacity, r->count, sizeof *r->items);
    if (result == GPDF_OK) {
      r->items[r->count].start = start;
      r->items[r->count++].value = object;
    }
  }
  return result;
}

static int compare_ranges(const void * a, const void * b) {
  const Range * x = a;
  const Range * y = b;
  return x->start < y->start ? -1 : x->start > y->start;
}

static GPDF_Result read_range(GPDF_Doc * doc, GPDF_Arena * arena,
    const GPDF_Object * value, gpdf_PageLabel * out) {
  const GPDF_Object * style = NULL;
  const GPDF_Object * prefix = NULL;
  const GPDF_Object * first = NULL;
  GPDF_Result result = gpdf_doc_entry_of(doc, value, "S", &style);

  memset(out, 0, sizeof *out);
  out->number = 1;
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, value, "P", &prefix);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, value, "St", &first);
  }
  if (result == GPDF_OK && gpdf_object_type(style) == GPDF_OBJECT_NAME) {
    result = gpdf_object_copy(arena, style, 0, &out->style);
  }
  if (result == GPDF_OK && gpdf_object_type(prefix) == GPDF_OBJECT_STRING) {
    result = gpdf_object_copy(arena, prefix, 0, &out->prefix);
  }
  if (result == GPDF_OK) {
    int64_t number = 1;
    if (gpdf_object_integer(first, &number) == GPDF_OK && number >= 1 &&
        number <= INT32_MAX) {
      out->number = number;
    }
  }
  return result;
}

GPDF_Result gpdf_pages_labels(GPDF_Doc * doc, GPDF_Arena * arena,
    gpdf_PageLabel * labels, size_t count, bool * labelled) {
  static const uint8_t DECIMAL = 'D';
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * tree = NULL;
  const GPDF_Object * decimal = NULL;
  gpdf_PageLabel now;
  Ranges r = {doc, NULL, 0, 0};
  size_t next = 0;
  int64_t start = 0;
  GPDF_Result result = gpdf_doc_catalog(doc, &catalog);

  *labelled = false;
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, catalog, "PageLabels", &tree);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_name(arena, &DECIMAL, 1, &decimal);
  }
  if (result == GPDF_OK && gpdf_object_type(tree) == GPDF_OBJECT_DICTIONARY) {
    result = gpdf_doc_tree(doc, tree, "Nums", range_entry, &r);
  }
  if (r.count) {
    qsort(r.items, r.count, sizeof *r.items, compare_ranges);
    *labelled = true;
  }
  memset(&now, 0, sizeof now);
  now.style = decimal;
  now.number = 1;
  for (size_t i = 0; result == GPDF_OK && i < count; i++) {
    while (result == GPDF_OK && next < r.count &&
        r.items[next].start <= (int64_t)i) {
      start = r.items[next].start;
      result = read_range(doc, arena, r.items[next].value, &now);
      next++;
    }
    labels[i] = now;
    labels[i].number = now.number + ((int64_t)i - start);
  }
  doc->allocator->free_fn(doc->allocator->ctx, r.items);
  return result;
}

static bool same_text(const GPDF_Object * a, const GPDF_Object * b) {
  return (!a && !b) ||
      (a && b && a->as.text.length == b->as.text.length &&
          (!a->as.text.length ||
              !memcmp(a->as.text.bytes, b->as.text.bytes, a->as.text.length)));
}

/* The number tree of a list of labels: one range where they run on. */
static GPDF_Result write_labels(GPDF_Doc * doc, GPDF_Arena * arena,
    const gpdf_Pages * pages, const GPDF_Object ** out) {
  static const char * const KEYS[] = {"S", "P", "St"};
  static const char * const NUMS[] = {"Nums"};
  const GPDF_Object ** items = doc->allocator->malloc_fn(
      doc->allocator->ctx, (pages->count * 2 + 1) * sizeof *items);
  const GPDF_Object * array = NULL;
  size_t made = 0;
  GPDF_Result result = items ? GPDF_OK : GPDF_ERR_OOM;

  for (size_t i = 0; result == GPDF_OK && i < pages->count; i++) {
    const gpdf_PageLabel * label = &pages->labels[i];
    const gpdf_PageLabel * before = i ? &pages->labels[i - 1] : NULL;
    const GPDF_Object * values[3] = {label->style, label->prefix, NULL};
    if (before && same_text(before->style, label->style) &&
        same_text(before->prefix, label->prefix) &&
        (!label->style || before->number + 1 == label->number)) {
      continue;
    }
    if (label->style && label->number != 1) {
      result = gpdf_object_new_integer(arena, label->number, &values[2]);
    }
    if (result == GPDF_OK) {
      result = gpdf_object_new_integer(arena, (int64_t)i, &items[made++]);
    }
    if (result == GPDF_OK) {
      result = gpdf_dictionary_with(
          doc, arena, NULL, KEYS, values, 3, &items[made++]);
    }
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_array(arena, items, made, &array);
  }
  if (result == GPDF_OK) {
    result = gpdf_dictionary_with(doc, arena, NULL, NUMS, &array, 1, out);
  }
  doc->allocator->free_fn(doc->allocator->ctx, (void *)items);
  return result;
}

/* ---- The tree ---------------------------------------------------------- */

/* The node the pages are to hang from, a new one where there is none to use. */
static GPDF_Result tree_root(
    GPDF_Doc * doc, GPDF_Arena * arena, GPDF_Ref * out) {
  static const char * const PAGES[] = {"Pages"};
  static const char * const TYPE[] = {"Type"};
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * node = NULL;
  const GPDF_Object * value = NULL;
  const GPDF_Object * name = NULL;
  GPDF_Ref ref = {0, 0};
  GPDF_Result result = gpdf_catalog_ref(doc, &ref);

  if (result == GPDF_OK) {
    result = gpdf_doc_resolve(doc, ref, &catalog);
  }
  if (result != GPDF_OK) {
    return result;
  }
  value = gpdf_dictionary_find(catalog, "Pages");
  if (gpdf_object_reference(value, out) == GPDF_OK) {
    result = gpdf_doc_resolve(doc, *out, &node);
    if (result != GPDF_OK) {
      return result;
    }
    /* A page named where the tree belongs is not made the tree. */
    if (gpdf_object_type(node) == GPDF_OBJECT_DICTIONARY &&
        gpdf_dictionary_find(node, "Kids")) {
      return GPDF_OK;
    }
  }
  result = gpdf_object_new_name(arena, "Pages", 5, &name);
  if (result == GPDF_OK) {
    result = gpdf_dictionary_with(doc, arena, NULL, TYPE, &name, 1, &node);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_add(doc, node, out);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_reference(arena, *out, &value);
  }
  if (result == GPDF_OK) {
    result = gpdf_dictionary_with(
        doc, arena, catalog, PAGES, &value, 1, &node);
  }
  return result == GPDF_OK ? gpdf_doc_set(doc, ref, node) : result;
}

/* A page with its attributes and its parent written on it, or as it is. */
static GPDF_Result page_alone(GPDF_Doc * doc, GPDF_Arena * arena,
    const gpdf_PageEntry * entry, const GPDF_Object * parent,
    GPDF_Ref * ref) {
  const char * keys[GPDF_INHERITABLE + 1];
  const GPDF_Object * values[GPDF_INHERITABLE + 1];
  const GPDF_Object * page = NULL;
  const GPDF_Object * now;
  GPDF_Ref had = {0, 0};
  size_t count = 0;
  GPDF_Result result;

  for (int i = 0; i < GPDF_INHERITABLE; i++) {
    if (entry->value[i] && !entry->own[i]) {
      keys[count] = gpdf_inheritable[i];
      values[count++] = entry->value[i];
    }
  }
  now = gpdf_dictionary_find(entry->dictionary, "Parent");
  if (!count && ref->number &&
      gpdf_object_reference(now, &had) == GPDF_OK &&
      had.number == parent->as.ref.number &&
      had.generation == parent->as.ref.generation) {
    return GPDF_OK;
  }
  keys[count] = "Parent";
  values[count++] = parent;
  result = gpdf_dictionary_with(
      doc, arena, entry->dictionary, keys, values, count, &page);
  if (result != GPDF_OK) {
    return result;
  }
  return ref->number ? gpdf_doc_set(doc, *ref, page)
                     : gpdf_doc_add(doc, page, ref);
}

GPDF_Result gpdf_pages_take(
    GPDF_Doc * doc, GPDF_Arena * labels, gpdf_Pages * out) {
  GPDF_Arena * arena = NULL;
  gpdf_PageEntry * entries = NULL;
  const GPDF_Object * parent = NULL;
  gpdf_Features * f = NULL;
  size_t count = 0;
  GPDF_Result result = gpdf_arena_create(doc->allocator, &arena);

  memset(out, 0, sizeof *out);
  if (result == GPDF_OK) {
    result = gpdf_doc_page_tree(doc, &f);
  }
  if (result == GPDF_OK) {
    count = f->page_count;
    entries = doc->allocator->calloc_fn(
        doc->allocator->ctx, count ? count : 1, sizeof *entries);
    out->refs = doc->allocator->calloc_fn(
        doc->allocator->ctx, count ? count : 1, sizeof *out->refs);
    out->labels = doc->allocator->calloc_fn(
        doc->allocator->ctx, count ? count : 1, sizeof *out->labels);
    result = entries && out->refs && out->labels ? GPDF_OK : GPDF_ERR_OOM;
  }
  if (result == GPDF_OK) {
    result = gpdf_pages_labels(
        doc, labels, out->labels, count, &out->labelled);
  }
  /* All are read before any is changed: a change forgets the tree. */
  for (size_t i = 0; result == GPDF_OK && i < count; i++) {
    result = gpdf_doc_page_entry(doc, f, i, &entries[i]);
  }
  if (result == GPDF_OK) {
    result = tree_root(doc, arena, &out->root);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_reference(arena, out->root, &parent);
  }
  for (size_t i = 0; result == GPDF_OK && i < count; i++) {
    out->refs[i] = entries[i].ref;
    result = page_alone(doc, arena, &entries[i], parent, &out->refs[i]);
  }
  out->count = count;
  doc->allocator->free_fn(doc->allocator->ctx, entries);
  gpdf_arena_destroy(arena);
  return result;
}

GPDF_Result gpdf_pages_write(GPDF_Doc * doc, const gpdf_Pages * pages) {
  const char * keys[] = {"Type", "Kids", "Count", "Parent",
      gpdf_inheritable[0], gpdf_inheritable[1], gpdf_inheritable[2],
      gpdf_inheritable[3]};
  const GPDF_Object * values[sizeof keys / sizeof keys[0]] = {0};
  const GPDF_Object ** kids = NULL;
  const GPDF_Object * node = NULL;
  const GPDF_Object * made = NULL;
  GPDF_Arena * arena = NULL;
  GPDF_Result result = gpdf_arena_create(doc->allocator, &arena);

  if (result == GPDF_OK) {
    kids = doc->allocator->malloc_fn(doc->allocator->ctx,
        (pages->count ? pages->count : 1) * sizeof *kids);
    result = kids ? GPDF_OK : GPDF_ERR_OOM;
  }
  for (size_t i = 0; result == GPDF_OK && i < pages->count; i++) {
    result = gpdf_object_new_reference(arena, pages->refs[i], &kids[i]);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_name(arena, "Pages", 5, &values[0]);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_array(arena, kids, pages->count, &values[1]);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_integer(arena, (int64_t)pages->count, &values[2]);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_resolve(doc, pages->root, &node);
  }
  if (result == GPDF_OK) {
    result = gpdf_dictionary_with(doc, arena, node, keys, values,
        sizeof keys / sizeof keys[0], &made);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_set(doc, pages->root, made);
  }
  if (result == GPDF_OK && pages->labelled) {
    static const char * const LABELS[] = {"PageLabels"};
    const GPDF_Object * catalog = NULL;
    const GPDF_Object * tree = NULL;
    GPDF_Ref ref = {0, 0};
    result = write_labels(doc, arena, pages, &tree);
    if (result == GPDF_OK) {
      result = gpdf_catalog_ref(doc, &ref);
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_resolve(doc, ref, &catalog);
    }
    if (result == GPDF_OK) {
      result = gpdf_dictionary_with(
          doc, arena, catalog, LABELS, &tree, 1, &made);
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_set(doc, ref, made);
    }
  }
  doc->allocator->free_fn(doc->allocator->ctx, (void *)kids);
  gpdf_arena_destroy(arena);
  return result;
}

/* ---- Removing and moving ----------------------------------------------- */

static GPDF_Result page_count(GPDF_Doc * doc, size_t * out) {
  if (!doc) {
    return GPDF_ERR_INVALID;
  }
  {
    GPDF_Result open = gpdf_doc_check_open(doc);
    if (open != GPDF_OK) {
      return open;
    }
  }
  return gpdf_doc_page_count(doc, out);
}

GPDF_Result gpdf_doc_remove_pages(GPDF_Doc * doc, size_t at, size_t count) {
  gpdf_Pages pages;
  GPDF_Arena * arena = NULL;
  GPDF_Ref * gone = NULL;
  size_t have = 0;
  GPDF_Result result = page_count(doc, &have);

  if (result != GPDF_OK) {
    return result;
  }
  if (at > have || count > have - at) {
    return GPDF_ERR_INVALID;
  }
  if (!count) {
    return GPDF_OK;
  }
  result = gpdf_arena_create(doc->allocator, &arena);
  if (result != GPDF_OK) {
    return result;
  }
  result = gpdf_pages_take(doc, arena, &pages);
  if (result == GPDF_OK) {
    gone = doc->allocator->malloc_fn(
        doc->allocator->ctx, count * sizeof *gone);
    result = gone ? GPDF_OK : GPDF_ERR_OOM;
  }
  if (result == GPDF_OK) {
    memcpy(gone, pages.refs + at, count * sizeof *gone);
    memmove(pages.refs + at, pages.refs + at + count,
        (pages.count - at - count) * sizeof *pages.refs);
    memmove(pages.labels + at, pages.labels + at + count,
        (pages.count - at - count) * sizeof *pages.labels);
    pages.count -= count;
    result = gpdf_pages_write(doc, &pages);
  }
  if (result == GPDF_OK) {
    /* A page listed twice may still be a page. */
    size_t left = 0;
    for (size_t i = 0; i < count; i++) {
      size_t k = 0;
      while (k < pages.count && pages.refs[k].number != gone[i].number) {
        k++;
      }
      if (k == pages.count) {
        gone[left++] = gone[i];
      }
    }
    result = gpdf_form_prune(doc, gone, left);
    for (size_t i = 0; result == GPDF_OK && i < left; i++) {
      /* It may have been listed twice among those removed. */
      if (gpdf_doc_named(doc, gone[i]) != doc->slot_count) {
        result = gpdf_doc_delete(doc, gone[i]);
      }
    }
  }
  doc->allocator->free_fn(doc->allocator->ctx, gone);
  doc->allocator->free_fn(doc->allocator->ctx, pages.refs);
  doc->allocator->free_fn(doc->allocator->ctx, pages.labels);
  gpdf_arena_destroy(arena);
  return result;
}

GPDF_Result gpdf_doc_move_page(GPDF_Doc * doc, size_t from, size_t to) {
  gpdf_Pages pages;
  GPDF_Arena * arena = NULL;
  gpdf_PageLabel label;
  GPDF_Ref moved;
  size_t have = 0;
  GPDF_Result result = page_count(doc, &have);

  if (result != GPDF_OK) {
    return result;
  }
  if (from >= have || to >= have) {
    return GPDF_ERR_INVALID;
  }
  if (from == to) {
    return GPDF_OK;
  }
  result = gpdf_arena_create(doc->allocator, &arena);
  if (result != GPDF_OK) {
    return result;
  }
  result = gpdf_pages_take(doc, arena, &pages);
  if (result == GPDF_OK) {
    moved = pages.refs[from];
    label = pages.labels[from];
    if (from < to) {
      memmove(pages.refs + from, pages.refs + from + 1,
          (to - from) * sizeof *pages.refs);
      memmove(pages.labels + from, pages.labels + from + 1,
          (to - from) * sizeof *pages.labels);
    } else {
      memmove(pages.refs + to + 1, pages.refs + to,
          (from - to) * sizeof *pages.refs);
      memmove(pages.labels + to + 1, pages.labels + to,
          (from - to) * sizeof *pages.labels);
    }
    pages.refs[to] = moved;
    pages.labels[to] = label;
    result = gpdf_pages_write(doc, &pages);
  }
  doc->allocator->free_fn(doc->allocator->ctx, pages.refs);
  doc->allocator->free_fn(doc->allocator->ctx, pages.labels);
  gpdf_arena_destroy(arena);
  return result;
}
