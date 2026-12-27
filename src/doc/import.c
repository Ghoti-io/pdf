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
 * @file import.c
 *
 * Pages copied from one document into another.  Every reference followed from
 * a page takes a new number in the destination, once, and is queued; the queue
 * is then copied.  What must not be followed (the pages not taken, the nodes of
 * the page tree, the catalog) is marked beforehand and becomes null.
 */

#include "../object/internal.h"
#include "import.h"

#include <ghoti.io/pdf/edit.h>

#include <string.h>

/* How often the source's cache is emptied before an import gives up. */
#define TRIMS 16u

GPDF_Result gpdf_import_reserve(gpdf_Import * im, GPDF_Ref * out) {
  return gpdf_doc_add(im->dst, im->dst->null, out);
}

GPDF_Result gpdf_import_carried(
    gpdf_Import * im, GPDF_Ref from, GPDF_Ref * to) {
  size_t slot = gpdf_doc_named(im->src, from);
  GPDF_Result result;

  to->number = 0;
  to->generation = 0;
  if (slot == im->src->slot_count || im->map[slot] == GPDF_EXCLUDED) {
    return GPDF_OK;
  }
  if (im->map[slot]) {
    to->number = im->map[slot];
    return GPDF_OK;
  }
  result = gpdf_grow(im->dst, &im->queue, &im->queue_capacity, im->queued,
      sizeof *im->queue);
  if (result == GPDF_OK) {
    result = gpdf_import_reserve(im, to);
  }
  if (result == GPDF_OK) {
    im->map[slot] = to->number;
    im->queue[im->queued].from = from;
    im->queue[im->queued++].to = *to;
  }
  return result;
}

GPDF_Result gpdf_import_make(
    gpdf_Import * im, const GPDF_Object * object, GPDF_Ref * out) {
  GPDF_Result result = gpdf_import_reserve(im, out);
  if (result == GPDF_OK) {
    result = gpdf_doc_set(im->dst, *out, object);
  }
  return result;
}

GPDF_Result gpdf_changes_add(gpdf_Changes * changes, const char * key,
    const GPDF_Object * value) {
  if (changes->count >= GPDF_CHANGES) {
    return GPDF_ERR_LIMIT;
  }
  changes->keys[changes->count] = key;
  changes->values[changes->count++] = value;
  return GPDF_OK;
}

static bool is_key(const GPDF_Object * key, const char * name) {
  return key->as.text.length == strlen(name) &&
      !memcmp(key->as.text.bytes, name, key->as.text.length);
}

/* Whether a reference is to what does not come. */
static bool dropped(gpdf_Import * im, const GPDF_Object * value) {
  size_t slot;
  if (value->type != GPDF_OBJECT_REFERENCE) {
    return false;
  }
  slot = gpdf_doc_named(im->src, value->as.ref);
  return slot == im->src->slot_count || im->map[slot] == GPDF_EXCLUDED;
}

static const gpdf_Name * find_name(
    const gpdf_Names * names, const GPDF_Object * wanted) {
  size_t low = 0;
  size_t high = names->count;
  while (low < high) {
    size_t middle = low + (high - low) / 2;
    const GPDF_Object * name = names->items[middle].name;
    size_t n = name->as.text.length < wanted->as.text.length
        ? name->as.text.length
        : wanted->as.text.length;
    int order = n ? memcmp(name->as.text.bytes, wanted->as.text.bytes, n) : 0;
    if (!order) {
      order = (name->as.text.length > wanted->as.text.length) -
          (name->as.text.length < wanted->as.text.length);
    }
    if (!order) {
      return &names->items[middle];
    }
    if (order < 0) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  return NULL;
}

static GPDF_Result convert(gpdf_Import * im, const GPDF_Object * value,
    unsigned depth, bool prune, const GPDF_Object ** out);

GPDF_Result gpdf_import_destination(
    gpdf_Import * im, const GPDF_Object * value, const GPDF_Object ** out) {
  const GPDF_Object ** items;
  size_t count;
  int64_t page = 0;
  GPDF_Result result = gpdf_import_value(im, value, out);

  /* A page given by its number, which readers take in the same document. */
  if (result != GPDF_OK || gpdf_object_type(value) != GPDF_OBJECT_ARRAY ||
      gpdf_object_integer(gpdf_array_get(value, 0), &page) != GPDF_OK) {
    return result;
  }
  count = (*out)->as.array.count;
  items = im->dst->allocator->malloc_fn(
      im->dst->allocator->ctx, count * sizeof *items);
  if (!items) {
    return GPDF_ERR_OOM;
  }
  memcpy(items, (*out)->as.array.items, count * sizeof *items);
  items[0] = im->dst->null;
  if (page >= 0 && (uint64_t)page < im->source_pages &&
      im->page_numbers[page] > 1) {
    GPDF_Ref ref = {im->page_numbers[page], 0};
    result = gpdf_object_new_reference(im->dst->edits, ref, &items[0]);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_array(im->dst->edits, items, count, out);
  }
  im->dst->allocator->free_fn(im->dst->allocator->ctx, (void *)items);
  return result;
}

/*
 * One entry of a dictionary.  `*out` is NULL when the entry is to be left out:
 * a key of the parent tree that does not come, or a destination by a name that
 * names nothing that does.
 */
static GPDF_Result convert_entry(gpdf_Import * im,
    const GPDF_Object * dictionary, const GPDF_Object * key,
    const GPDF_Object * value, unsigned depth, bool prune,
    const GPDF_Object ** out) {
  bool destination = is_key(key, "Dest");

  if (im->renaming && is_key(key, "DA")) {
    const GPDF_Object * string = NULL;
    GPDF_Result result = gpdf_doc_reach(im->src, value, &string);
    if (result != GPDF_OK) {
      return result;
    }
    if (string->type == GPDF_OBJECT_STRING) {
      return gpdf_import_appearance(im, im->dst->edits, string, out);
    }
  }
  if (is_key(key, "StructParents") || is_key(key, "StructParent")) {
    int64_t old = 0;
    *out = NULL;
    if (gpdf_object_integer(value, &old) != GPDF_OK) {
      return GPDF_OK;
    }
    for (size_t i = 0; i < im->parent_count; i++) {
      if (im->parents[i].from == old) {
        im->parents[i].used = true;
        return gpdf_object_new_integer(
            im->dst->edits, im->parents[i].to, out);
      }
    }
    return GPDF_OK;
  }
  if (is_key(key, "D")) {
    const uint8_t * type = NULL;
    size_t length = 0;
    destination = gpdf_object_name(gpdf_dictionary_find(dictionary, "S"),
                      &type, &length) == GPDF_OK &&
        length == 4 && !memcmp(type, "GoTo", 4);
  }
  if (destination) {
    const GPDF_Object * named = NULL;
    GPDF_Result result = gpdf_doc_reach(im->src, value, &named);
    if (result != GPDF_OK) {
      return result;
    }
    if (named->type == GPDF_OBJECT_ARRAY) {
      return gpdf_import_destination(im, named, out);
    }
    if (named->type == GPDF_OBJECT_STRING || named->type == GPDF_OBJECT_NAME) {
      const gpdf_Name * name = find_name(
          &im->destinations[named->type == GPDF_OBJECT_NAME], named);
      *out = NULL;
      return name && name->to
          ? gpdf_object_copy(im->dst->edits, name->to, 0, out)
          : GPDF_OK;
    }
  }
  /* Lists of members lose those that do not come. */
  prune = prune || is_key(key, "Kids") || is_key(key, "CO") ||
      is_key(key, "Order") || is_key(key, "OCGs") || is_key(key, "Locked") ||
      is_key(key, "RBGroups");
  return convert(im, value, depth, prune, out);
}

/* A value of the source as one of the destination, in its change set. */
static GPDF_Result convert(gpdf_Import * im, const GPDF_Object * value,
    unsigned depth, bool prune, const GPDF_Object ** out) {
  GPDF_Arena * arena = im->dst->edits;
  const GPDF_Object ** parts = NULL;
  size_t count;
  GPDF_Ref ref;
  GPDF_Result result = GPDF_OK;

  switch (value->type) {
  case GPDF_OBJECT_REFERENCE:
    result = gpdf_import_carried(im, value->as.ref, &ref);
    if (result != GPDF_OK) {
      return result;
    }
    if (!ref.number) {
      *out = im->dst->null;
      return GPDF_OK;
    }
    return gpdf_object_new_reference(arena, ref, out);
  case GPDF_OBJECT_ARRAY:
  case GPDF_OBJECT_DICTIONARY:
    break;
  case GPDF_OBJECT_STREAM: {
    const GPDF_Object * dictionary = NULL;
    result = convert(
        im, value->as.stream.dictionary, depth, false, &dictionary);
    return result == GPDF_OK
        ? gpdf_object_new_stream(arena, dictionary, value->as.stream.bytes,
              value->as.stream.length, out)
        : result;
  }
  default:
    return gpdf_object_copy(arena, value, 0, out);
  }
  if (!depth) {
    return GPDF_ERR_LIMIT;
  }
  count = value->type == GPDF_OBJECT_ARRAY ? value->as.array.count
                                           : value->as.dictionary.count;
  parts = im->dst->allocator->malloc_fn(
      im->dst->allocator->ctx, (count ? count : 1) * 2 * sizeof *parts);
  if (!parts) {
    return GPDF_ERR_OOM;
  }
  if (value->type == GPDF_OBJECT_ARRAY) {
    size_t made = 0;
    for (size_t i = 0; result == GPDF_OK && i < count; i++) {
      const GPDF_Object * item = value->as.array.items[i];
      if (!prune || !dropped(im, item)) {
        result = convert(im, item, depth - 1, prune, &parts[made++]);
      }
    }
    if (result == GPDF_OK) {
      result = gpdf_object_new_array(arena, parts, made, out);
    }
  } else {
    size_t made = 0;
    for (size_t i = 0; result == GPDF_OK && i < count; i++) {
      const GPDF_Object * key = value->as.dictionary.keys[i];
      const GPDF_Object * entry = NULL;
      result = convert_entry(im, value, key, value->as.dictionary.values[i],
          depth - 1, prune, &entry);
      if (result == GPDF_OK && entry) {
        result = gpdf_object_copy(arena, key, 0, &parts[made]);
        parts[count + made] = entry;
        made++;
      }
    }
    if (result == GPDF_OK) {
      result = gpdf_object_new_dictionary(
          arena, parts, parts + count, made, out);
    }
  }
  im->dst->allocator->free_fn(im->dst->allocator->ctx, (void *)parts);
  return result;
}

GPDF_Result gpdf_import_value(
    gpdf_Import * im, const GPDF_Object * value, const GPDF_Object ** out) {
  return convert(im, value, im->dst->limits.max_nesting, false, out);
}

/* Put what a number of the destination is to hold. */
static void place(gpdf_Import * im, GPDF_Ref to, const GPDF_Object * object) {
  im->dst->slots[gpdf_doc_named(im->dst, to)].edit = object;
}

/* Copy everything queued, which queues what that refers to. */
static GPDF_Result drain(gpdf_Import * im) {
  while (im->done < im->queued) {
    gpdf_Queued next = im->queue[im->done++];
    const GPDF_Object * object = NULL;
    const GPDF_Object * copy = NULL;
    GPDF_Result result = GPDF_OK;

    /* Nothing read earlier is held here, so the cache may be emptied. */
    if (im->trims < TRIMS &&
        gpdf_doc_cached_bytes(im->src) >=
            im->src->limits.max_cache_bytes / 4 * 3) {
      result = gpdf_doc_trim(im->src);
      im->trims++;
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_resolve(im->src, next.from, &object);
      if (result == GPDF_ERR_CORRUPT && !im->src->strict) {
        object = im->src->null;
        result = GPDF_OK;
      }
    }
    if (result == GPDF_OK) {
      result = gpdf_import_value(im, object, &copy);
    }
    if (result != GPDF_OK) {
      return result;
    }
    place(im, next.to, copy);
  }
  return GPDF_OK;
}

/* One page: its own entries, what it inherited, and its new parent. */
static GPDF_Result copy_page(gpdf_Import * im,
    const gpdf_PageEntry * entry, const GPDF_Object * parent, GPDF_Ref to) {
  /* A thread's beads lead through pages that may not come. */
  const char * keys[GPDF_INHERITABLE + 2] = {"Parent", "B"};
  const GPDF_Object * values[GPDF_INHERITABLE + 2] = {NULL, NULL};
  const GPDF_Object * page = NULL;
  const GPDF_Object * copy = NULL;
  size_t count = 2;
  GPDF_Result result;

  for (int i = 0; i < GPDF_INHERITABLE; i++) {
    if (entry->value[i] && !entry->own[i]) {
      keys[count] = gpdf_inheritable[i];
      values[count++] = entry->value[i];
    }
  }
  result = gpdf_dictionary_with(
      im->src, im->scratch, entry->dictionary, keys, values, count, &page);
  if (result == GPDF_OK) {
    result = gpdf_import_value(im, page, &copy);
  }
  if (result == GPDF_OK) {
    result = gpdf_dictionary_with(
        im->dst, im->dst->edits, copy, keys, &parent, 1, &page);
  }
  if (result == GPDF_OK) {
    place(im, to, page);
  }
  return result;
}

/* The version of a document: the later of its header's and its catalog's. */
static GPDF_Result version_of(GPDF_Doc * doc, unsigned * out) {
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * value = NULL;
  GPDF_Result result = gpdf_doc_catalog(doc, &catalog);

  *out = doc->major * 10u + doc->minor;
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, catalog, "Version", &value);
  }
  if (result == GPDF_OK && value->type == GPDF_OBJECT_NAME &&
      value->as.text.length == 3) {
    const uint8_t * p = value->as.text.bytes;
    if (p[0] >= '0' && p[0] <= '9' && p[1] == '.' && p[2] >= '0' &&
        p[2] <= '9') {
      unsigned stated = (unsigned)(p[0] - '0') * 10u + (unsigned)(p[2] - '0');
      if (stated > *out) {
        *out = stated;
      }
    }
  }
  return result;
}

/* The destination is of no earlier version than what goes into it. */
static GPDF_Result raise_version(gpdf_Import * im) {
  GPDF_Arena * arena = im->scratch;
  static const char * const VERSION[] = {"Version"};
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * name = NULL;
  const GPDF_Object * made = NULL;
  GPDF_Ref ref = {0, 0};
  unsigned from = 0;
  unsigned to = 0;
  char text[4];
  GPDF_Result result = version_of(im->src, &from);

  if (result == GPDF_OK) {
    result = version_of(im->dst, &to);
  }
  if (result != GPDF_OK || from <= to) {
    return result;
  }
  text[0] = (char)('0' + from / 10);
  text[1] = '.';
  text[2] = (char)('0' + from % 10);
  result = gpdf_catalog_ref(im->dst, &ref);
  if (result == GPDF_OK) {
    result = gpdf_doc_resolve(im->dst, ref, &catalog);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_name(arena, text, 3, &name);
  }
  if (result == GPDF_OK) {
    result = gpdf_dictionary_with(
        im->dst, arena, catalog, VERSION, &name, 1, &made);
  }
  return result == GPDF_OK ? gpdf_doc_set(im->dst, ref, made) : result;
}

static void exclude_value(gpdf_Import * im, const GPDF_Object * value) {
  GPDF_Ref ref = {0, 0};
  if (gpdf_object_reference(value, &ref) == GPDF_OK) {
    size_t slot = gpdf_doc_named(im->src, ref);
    if (slot < im->src->slot_count) {
      im->map[slot] = GPDF_EXCLUDED;
    }
  }
}

/*
 * Mark what is not followed: every page and node, the catalog and what it
 * holds that is carried by its parts.  Then mark the pages taken and their
 * annotations.
 */
static GPDF_Result mark(gpdf_Import * im, const gpdf_Features * f,
    const gpdf_PageEntry * entries, size_t count) {
  static const char * const HELD[] = {"AcroForm", "StructTreeRoot",
      "Outlines", "OCProperties", "Names", "Threads"};
  const GPDF_Object * catalog = NULL;
  GPDF_Result result = gpdf_doc_catalog(im->src, &catalog);

  for (size_t i = 0; i < f->node_count; i++) {
    if (f->nodes[i].ref.number) {
      size_t slot = gpdf_doc_named(im->src, f->nodes[i].ref);
      if (slot < im->src->slot_count) {
        im->map[slot] = GPDF_EXCLUDED;
      }
    }
  }
  exclude_value(im, gpdf_dictionary_find(im->src->trailer, "Root"));
  for (size_t i = 0; i < sizeof HELD / sizeof HELD[0]; i++) {
    exclude_value(im, gpdf_dictionary_find(catalog, HELD[i]));
  }
  for (size_t i = 0; result == GPDF_OK && i < count; i++) {
    const GPDF_Object * annotations = NULL;
    if (entries[i].ref.number) {
      size_t slot = gpdf_doc_named(im->src, entries[i].ref);
      if (slot < im->src->slot_count) {
        im->flags[slot] |= GPDF_AT_TAKEN;
      }
    }
    result = gpdf_doc_entry_of(
        im->src, entries[i].dictionary, "Annots", &annotations);
    for (size_t k = 0; k < gpdf_array_count(annotations); k++) {
      GPDF_Ref ref = {0, 0};
      if (gpdf_object_reference(gpdf_array_get(annotations, k), &ref) ==
          GPDF_OK) {
        size_t slot = gpdf_doc_named(im->src, ref);
        if (slot < im->src->slot_count) {
          im->flags[slot] |= GPDF_AT_ON_PAGE;
        }
      }
    }
  }
  return result;
}

/* The chosen pages of the source as its tree has them, and what is marked. */
static GPDF_Result read_pages(gpdf_Import * im, const size_t * chosen,
    size_t count, size_t from, gpdf_PageEntry * entries) {
  gpdf_Features * f = NULL;
  uint8_t * had = im->dst->allocator->calloc_fn(
      im->dst->allocator->ctx, from ? from : 1, 1);
  size_t distinct = 0;
  GPDF_Result result = had ? gpdf_doc_page_tree(im->src, &f) : GPDF_ERR_OOM;

  if (result == GPDF_OK) {
    size_t slots = im->src->slot_count ? im->src->slot_count : 1;
    im->map = im->dst->allocator->calloc_fn(
        im->dst->allocator->ctx, slots, sizeof *im->map);
    im->flags =
        im->dst->allocator->calloc_fn(im->dst->allocator->ctx, slots, 1);
    im->page_numbers = im->dst->allocator->calloc_fn(
        im->dst->allocator->ctx, from ? from : 1, sizeof *im->page_numbers);
    im->source_pages = from;
    result = im->map && im->flags && im->page_numbers ? GPDF_OK
                                                      : GPDF_ERR_OOM;
  }
  for (size_t i = 0; result == GPDF_OK && i < count; i++) {
    size_t page = chosen ? chosen[i] : i;
    distinct += !had[page];
    had[page] = 1;
    im->page_numbers[page] = 1;
    result = gpdf_doc_page_entry(im->src, f, page, &entries[i]);
  }
  im->whole = distinct == from;
  if (result == GPDF_OK) {
    result = mark(im, f, entries, count);
  }
  im->dst->allocator->free_fn(im->dst->allocator->ctx, had);
  return result;
}

/* Copy the chosen pages; `to` receives their new references. */
static GPDF_Result copy_pages(gpdf_Import * im,
    const gpdf_PageEntry * entries, const size_t * chosen, size_t count,
    GPDF_Ref root,
    GPDF_Ref * to) {
  const GPDF_Object * parent = NULL;
  GPDF_Result result = GPDF_OK;

  for (size_t i = 0; result == GPDF_OK && i < count; i++) {
    size_t page = chosen ? chosen[i] : i;
    result = gpdf_import_reserve(im, &to[i]);
    if (result == GPDF_OK && im->page_numbers[page] == 1) {
      im->page_numbers[page] = to[i].number;
    }
    /* What refers to a page taken twice refers to the first of the two. */
    if (result == GPDF_OK && entries[i].ref.number) {
      size_t slot = gpdf_doc_named(im->src, entries[i].ref);
      if (slot < im->src->slot_count && im->map[slot] == GPDF_EXCLUDED) {
        im->map[slot] = to[i].number;
      }
    }
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_reference(im->dst->edits, root, &parent);
  }
  /* What says things about the pages is read before anything is copied. */
  if (result == GPDF_OK) {
    result = gpdf_carry_begin(im);
  }
  for (size_t i = 0; result == GPDF_OK && i < count; i++) {
    result = copy_page(im, &entries[i], parent, to[i]);
  }
  if (result == GPDF_OK) {
    result = drain(im);
  }
  if (result == GPDF_OK) {
    result = gpdf_carry_finish(im);
  }
  if (result == GPDF_OK) {
    result = drain(im);
  }
  return result;
}

/* Write what the carrying set on the catalog. */
static GPDF_Result write_catalog(gpdf_Import * im) {
  static const char * const NAMES[] = {"Names"};
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * made = NULL;
  GPDF_Ref ref = {0, 0};
  GPDF_Result result;

  if (!im->catalog.count && !im->names.count) {
    return GPDF_OK;
  }
  result = gpdf_catalog_ref(im->dst, &ref);
  if (result == GPDF_OK) {
    result = gpdf_doc_resolve(im->dst, ref, &catalog);
  }
  if (result == GPDF_OK && im->names.count) {
    const GPDF_Object * names = NULL;
    result = gpdf_doc_entry_of(im->dst, catalog, "Names", &names);
    if (result == GPDF_OK) {
      result = gpdf_dictionary_with(im->dst, im->scratch, names,
          im->names.keys, im->names.values, im->names.count, &names);
    }
    if (result == GPDF_OK) {
      result = gpdf_dictionary_with(
          im->dst, im->scratch, catalog, NAMES, &names, 1, &catalog);
    }
  }
  if (result == GPDF_OK) {
    result = gpdf_dictionary_with(im->dst, im->scratch, catalog,
        im->catalog.keys, im->catalog.values, im->catalog.count, &made);
  }
  return result == GPDF_OK ? gpdf_doc_set(im->dst, ref, made) : result;
}

/* The labels of the chosen pages of the source. */
static GPDF_Result source_labels(gpdf_Import * im, const size_t * chosen,
    size_t count, size_t from, gpdf_PageLabel * out, bool * labelled) {
  gpdf_PageLabel * all = im->dst->allocator->malloc_fn(
      im->dst->allocator->ctx, (from ? from : 1) * sizeof *all);
  GPDF_Result result = all
      ? gpdf_pages_labels(im->src, im->scratch, all, from, labelled)
      : GPDF_ERR_OOM;

  for (size_t i = 0; result == GPDF_OK && i < count; i++) {
    out[i] = all[chosen ? chosen[i] : i];
  }
  im->dst->allocator->free_fn(im->dst->allocator->ctx, all);
  return result;
}

static bool options_known(const GPDF_ImportOptions * o) {
  return (o->fields == GPDF_COLLISION_RENAME ||
             o->fields == GPDF_COLLISION_REFUSE) &&
      (unsigned)o->destinations < GPDF_COLLISION_MODE_COUNT &&
      (unsigned)o->attachments < GPDF_COLLISION_MODE_COUNT &&
      (unsigned)o->scripts < GPDF_COLLISION_MODE_COUNT &&
      (unsigned)o->structure < GPDF_COLLISION_MODE_COUNT;
}

GPDF_Result gpdf_doc_import_pages(GPDF_Doc * destination, size_t at,
    GPDF_Doc * source, const size_t * pages, size_t count,
    const GPDF_ImportOptions * options) {
  gpdf_Import im;
  gpdf_Pages had;
  gpdf_PageEntry * entries = NULL;
  gpdf_PageLabel * brought = NULL;
  bool brought_labelled = false;
  GPDF_Ref * joined = NULL;
  gpdf_PageLabel * labels = NULL;
  size_t have = 0;
  size_t from = 0;
  GPDF_Result result;

  if (!destination || !source || destination == source || (!pages && count) ||
      (options && !options_known(options))) {
    return GPDF_ERR_INVALID;
  }
  {
    GPDF_Result open = gpdf_doc_check_open(destination);
    if (open != GPDF_OK) {
      return open;
    }
  }
  {
    GPDF_Result open = gpdf_doc_check_open(source);
    if (open != GPDF_OK) {
      return open;
    }
  }
  result = gpdf_doc_page_count(destination, &have);
  if (result == GPDF_OK) {
    result = gpdf_doc_page_count(source, &from);
  }
  if (result != GPDF_OK) {
    return result;
  }
  if (at > have) {
    return GPDF_ERR_INVALID;
  }
  if (!pages) {
    count = from;
  }
  for (size_t i = 0; pages && i < count; i++) {
    if (pages[i] >= from) {
      return GPDF_ERR_INVALID;
    }
  }
  if (!count) {
    return GPDF_OK;
  }
  if (count > destination->limits.max_pages ||
      have > destination->limits.max_pages - count) {
    return gpdf_doc_refuse(
        destination, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_PAGES, 0);
  }
  memset(&im, 0, sizeof im);
  memset(&had, 0, sizeof had);
  im.dst = destination;
  im.src = source;
  im.empty = !have;
  if (options) {
    im.options = *options;
  }
  result = gpdf_arena_create(destination->allocator, &im.scratch);
  if (result == GPDF_OK) {
    entries = destination->allocator->calloc_fn(
        destination->allocator->ctx, count, sizeof *entries);
    brought = destination->allocator->calloc_fn(
        destination->allocator->ctx, count, sizeof *brought);
    result = entries && brought ? GPDF_OK : GPDF_ERR_OOM;
  }
  if (result == GPDF_OK) {
    result = read_pages(&im, pages, count, from, entries);
  }
  if (result == GPDF_OK) {
    result = source_labels(
        &im, pages, count, from, brought, &brought_labelled);
  }
  if (result == GPDF_OK) {
    result = gpdf_carry_plan(&im);
  }
  /* From here on the destination changes. */
  if (result == GPDF_OK) {
    result = gpdf_pages_take(destination, im.scratch, &had);
  }
  if (result == GPDF_OK) {
    joined = destination->allocator->calloc_fn(
        destination->allocator->ctx, had.count + count, sizeof *joined);
    labels = destination->allocator->calloc_fn(
        destination->allocator->ctx, had.count + count, sizeof *labels);
    result = joined && labels ? GPDF_OK : GPDF_ERR_OOM;
  }
  if (result == GPDF_OK) {
    result = copy_pages(&im, entries, pages, count, had.root, joined + at);
  }
  if (result == GPDF_OK) {
    gpdf_Pages all = {had.root, joined, labels, had.count + count,
        had.labelled || brought_labelled};
    memcpy(joined, had.refs, at * sizeof *joined);
    memcpy(joined + at + count, had.refs + at,
        (had.count - at) * sizeof *joined);
    memcpy(labels, had.labels, at * sizeof *labels);
    memcpy(labels + at, brought, count * sizeof *labels);
    memcpy(labels + at + count, had.labels + at,
        (had.count - at) * sizeof *labels);
    result = gpdf_pages_write(destination, &all);
  }
  if (result == GPDF_OK) {
    result = write_catalog(&im);
  }
  if (result == GPDF_OK) {
    result = raise_version(&im);
  }
  destination->allocator->free_fn(destination->allocator->ctx, im.map);
  destination->allocator->free_fn(
      destination->allocator->ctx, im.page_numbers);
  destination->allocator->free_fn(destination->allocator->ctx, im.flags);
  destination->allocator->free_fn(destination->allocator->ctx, im.queue);
  destination->allocator->free_fn(destination->allocator->ctx, had.refs);
  destination->allocator->free_fn(destination->allocator->ctx, had.labels);
  destination->allocator->free_fn(destination->allocator->ctx, entries);
  destination->allocator->free_fn(destination->allocator->ctx, brought);
  destination->allocator->free_fn(destination->allocator->ctx, joined);
  destination->allocator->free_fn(destination->allocator->ctx, labels);
  gpdf_carry_free(&im);
  gpdf_arena_destroy(im.scratch);
  return result;
}
