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
 * @file linearize.c
 *
 * The linearized rewrite (ISO 32000-1, Annex F).  The discovery of save.c has
 * numbered what the document leads to; here those objects are put in the
 * parts the annex names, numbered again for that order, written to memory,
 * and given out with the two cross-reference tables and the hint tables, whose
 * offsets are only known by then.
 */

#include "save_internal.h"
#include "shared.h"

#include <ghoti.io/security/sha256.h>

#include <stdio.h>
#include <string.h>

/* What an object is, beyond being one. */
#define IS_PAGE 1u
#define IS_NODE 2u     /* A node of the page tree that is not a page. */
#define IS_OPEN 4u     /* Needed to open the document (part 4). */
#define IS_OUTLINE 8u  /* Of the outline hierarchy. */
#define IS_PLACED 16u  /* Given its place. */
#define IS_NULL 32u    /* Holds `null`: written as that, and as no object. */
#define IS_ELSEWHERE 64u /* Reached by other than a page. */
/* A walk goes into none of these. */
#define BARRED (IS_PAGE | IS_NULL)
/* The outline hierarchy takes none of these. */
#define APART (BARRED | IS_OPEN | IS_OUTLINE)

/* Objects, by old number, in an order. */
typedef struct List {
  uint32_t * at;
  size_t count;
  size_t capacity;
} List;

typedef struct Linear {
  Save * s;
  size_t count; /* Objects, the dictionary and the hint stream apart. */

  /* By old number, `count + 1` of each. */
  uint8_t * flags;
  uint32_t * stamp;   /* The walk that last saw it. */
  uint32_t * users;   /* Pages after the first that use it. */
  uint32_t * place;   /* Its index in part 6 or part 8, plus 1. */
  uint32_t * number;  /* Its new number. */
  uint32_t * thumb;   /* A page's thumbnail. */
  uint32_t * parent;  /* A page's `/Parent`, which is not gone up by. */
  size_t * start;     /* Where its references begin in `edges`; count + 2. */
  size_t * body_at;   /* In `bodies`. */
  size_t * body_length;
  uint64_t * offset;  /* In the file, as if there were no hint stream. */

  uint32_t walk;

  uint32_t * page; /* The object of each page. */
  size_t page_count;
  List uses;       /* Each page's objects, one page after another, */
  size_t * page_uses; /* from here; page_count + 1. */

  List part4, part6, part7, part8, part9, outlines;
  size_t * page_objects; /* Of each page's own section. */

  gpdf_Text bodies;
} Linear;

static GPDF_Result push(Linear * l, List * list, uint32_t value) {
  if (list->count == list->capacity) {
    const GPDF_Allocator * a = l->s->allocator;
    size_t grown = list->capacity ? list->capacity * 2 : 64;
    uint32_t * moved =
        a->realloc_fn(a->ctx, list->at, grown * sizeof *moved);
    if (!moved) {
      return GPDF_ERR_OOM;
    }
    list->at = moved;
    list->capacity = grown;
  }
  list->at[list->count++] = value;
  return GPDF_OK;
}

static GPDF_Result refuse(Linear * l) {
  return gpdf_doc_refuse(
      l->s->doc, GPDF_ERR_UNSUPPORTED, GPDF_DIAG_SAVE_LINEARIZE, 0);
}

/* The number of what a reference names; 0 for none. */
static uint32_t numbered(const Linear * l, const GPDF_Object * value) {
  GPDF_Ref ref;
  size_t slot;
  if (!value || gpdf_object_reference(value, &ref) != GPDF_OK) {
    return 0;
  }
  slot = gpdf_doc_named(l->s->doc, ref);
  return slot == l->s->doc->slot_count ? 0 : l->s->numbers[slot];
}

/* ---- The page tree ------------------------------------------------------ */

/* `object`, a dictionary, without the inheritable keys and with `add`. */
static GPDF_Result rekeyed(Linear * l, const GPDF_Object * object,
    const GPDF_Object * const * add, const GPDF_Object ** out) {
  GPDF_Arena * arena = l->s->own;
  unsigned depth = l->s->doc->limits.max_nesting;
  const GPDF_Object ** keys;
  const GPDF_Object ** values;
  size_t count = object->as.dictionary.count;
  size_t kept = 0;
  GPDF_Result result = gpdf_object_copy(arena, object, depth, &object);

  if (result != GPDF_OK) {
    return result;
  }
  keys = gpdf_arena_alloc(
      arena, (count + GPDF_INHERITABLE) * sizeof *keys);
  values = gpdf_arena_alloc(
      arena, (count + GPDF_INHERITABLE) * sizeof *values);
  if (!keys || !values) {
    return GPDF_ERR_OOM;
  }
  for (size_t i = 0; i < count; i++) {
    const GPDF_Object * key = object->as.dictionary.keys[i];
    bool inherited = false;
    for (int k = 0; k < GPDF_INHERITABLE; k++) {
      size_t length = strlen(gpdf_inheritable[k]);
      inherited = inherited ||
          (key->as.text.length == length &&
              !memcmp(key->as.text.bytes, gpdf_inheritable[k], length));
    }
    if (!inherited) {
      keys[kept] = key;
      values[kept++] = object->as.dictionary.values[i];
    }
  }
  for (int k = 0; add && k < GPDF_INHERITABLE; k++) {
    if (!add[k]) {
      continue;
    }
    result = gpdf_object_new_name(arena, gpdf_inheritable[k],
        strlen(gpdf_inheritable[k]), &keys[kept]);
    if (result == GPDF_OK) {
      result = gpdf_object_copy(arena, add[k], depth, &values[kept++]);
    }
    if (result != GPDF_OK) {
      return result;
    }
  }
  return gpdf_object_new_dictionary(arena, keys, values, kept, out);
}

/* Find the pages, and give each what it inherited (F.3.10). */
static GPDF_Result push_down(Linear * l) {
  Save * s = l->s;
  const GPDF_Allocator * a = s->allocator;
  gpdf_Features * f = NULL;
  GPDF_Ref * nodes = NULL;
  size_t * kids = NULL; /* The kids the walk kept, for each node. */
  size_t node_count = 0;
  GPDF_Result result = gpdf_doc_page_tree(s->doc, &f);

  if (result != GPDF_OK) {
    return result;
  }
  if (!f->page_count) {
    return refuse(l);
  }
  l->page_count = f->page_count;
  l->page = a->calloc_fn(a->ctx, l->page_count, sizeof *l->page);
  l->page_uses = a->calloc_fn(a->ctx, l->page_count + 1, sizeof *l->page_uses);
  l->page_objects =
      a->calloc_fn(a->ctx, l->page_count, sizeof *l->page_objects);
  nodes = a->calloc_fn(a->ctx, f->node_count ? f->node_count : 1,
      sizeof *nodes);
  kids = a->calloc_fn(a->ctx, f->node_count ? f->node_count : 1,
      sizeof *kids);
  if (!l->page || !l->page_uses || !l->page_objects || !nodes || !kids) {
    a->free_fn(a->ctx, nodes);
    a->free_fn(a->ctx, kids);
    return GPDF_ERR_OOM;
  }
  /* A page where the root of the tree belongs is a damaged tree. */
  if (!f->pages[0]) {
    result = refuse(l);
  }
  for (size_t i = 0; result == GPDF_OK && i < l->page_count; i++) {
    gpdf_PageEntry entry;
    const GPDF_Object * add[GPDF_INHERITABLE];
    uint32_t n = 0;
    size_t slot;
    result = gpdf_doc_page_entry(s->doc, f, i, &entry);
    if (result != GPDF_OK) {
      break;
    }
    slot = gpdf_doc_named(s->doc, entry.ref);
    if (entry.ref.number && slot != s->doc->slot_count) {
      n = s->numbers[slot];
    }
    /* A page must be an object of its own, and one page only. */
    if (!n || (l->flags[n] & IS_PAGE)) {
      result = refuse(l);
      break;
    }
    l->page[i] = n;
    l->flags[n] |= IS_PAGE;
    for (int k = 0; k < GPDF_INHERITABLE; k++) {
      add[k] = entry.value[k];
    }
    result = rekeyed(l, entry.dictionary, add, &s->items[n - 1].direct);
  }
  /* Read the node numbers before fetching anything, which may let the page
   * tree go. */
  for (size_t i = 0; result == GPDF_OK && i < f->node_count; i++) {
    nodes[node_count++] = f->nodes[i].ref;
    if (i) {
      kids[f->nodes[i].parent]++;
    }
  }
  for (size_t i = 0; result == GPDF_OK && i < node_count; i++) {
    size_t slot = gpdf_doc_named(s->doc, nodes[i]);
    uint32_t n = nodes[i].number && slot != s->doc->slot_count
        ? s->numbers[slot]
        : 0;
    const GPDF_Object * object = NULL;
    if (!n || (l->flags[n] & (IS_PAGE | IS_NODE))) {
      continue;
    }
    l->flags[n] |= IS_NODE;
    result = gpdf_save_fetch(s, n, false, &object);
    if (result == GPDF_OK && object->type == GPDF_OBJECT_DICTIONARY) {
      result = rekeyed(l, object, NULL, &s->items[n - 1].direct);
      if (result == GPDF_OK) {
        /* A kid the walk passed over (a cycle, or no node at all) would be
         * counted by a reader that walks otherwise. */
        const GPDF_Object * array =
            gpdf_dictionary_find(s->items[n - 1].direct, "Kids");
        uint32_t named = numbered(l, array);
        if (named) {
          result = gpdf_save_fetch(s, named, false, &array);
        }
        if (result == GPDF_OK && array && array->type == GPDF_OBJECT_ARRAY &&
            array->as.array.count != kids[i]) {
          result = refuse(l);
        }
      }
    }
  }
  a->free_fn(a->ctx, nodes);
  a->free_fn(a->ctx, kids);
  return result;
}

/* ---- What refers to what ------------------------------------------------ */

/* A page, in the tree or not: nothing is walked into it. */
static bool is_page(const GPDF_Object * object) {
  const GPDF_Object * type = object->type == GPDF_OBJECT_DICTIONARY
      ? gpdf_dictionary_find(object, "Type")
      : NULL;
  return type && type->type == GPDF_OBJECT_NAME &&
      type->as.text.length == 4 && !memcmp(type->as.text.bytes, "Page", 4);
}

static GPDF_Result collect(Linear * l) {
  Save * s = l->s;
  GPDF_Result result = GPDF_OK;

  s->collected = 0;
  for (size_t n = 1; result == GPDF_OK && n <= l->count; n++) {
    const GPDF_Object * object = NULL;
    l->start[n] = s->collected;
    result = gpdf_save_fetch(s, n, false, &object);
    if (result == GPDF_OK && object->type == GPDF_OBJECT_NULL) {
      l->flags[n] |= IS_NULL;
    }
    if (result == GPDF_OK && is_page(object)) {
      l->flags[n] |= IS_PAGE;
    }
    if (result == GPDF_OK && (l->flags[n] & IS_PAGE)) {
      l->parent[n] = numbered(l, gpdf_dictionary_find(object, "Parent"));
    }
    if (result == GPDF_OK && (l->flags[n] & IS_PAGE)) {
      l->thumb[n] = numbered(l, gpdf_dictionary_find(object, "Thumb"));
    }
    if (result == GPDF_OK) {
      s->collecting = true;
      result = gpdf_save_put_object(s, object, false);
      s->collecting = false;
    }
  }
  l->start[l->count + 1] = s->collected;
  return result;
}

/* Append to `list` `from` and all it leads to that is not `apart`, breadth
 * first. */
static GPDF_Result reach_from(Linear * l, List * list, uint32_t from,
    unsigned apart) {
  size_t next = list->count;
  GPDF_Result result;

  if (l->stamp[from] == l->walk) {
    return GPDF_OK;
  }
  l->stamp[from] = l->walk;
  result = push(l, list, from);
  while (result == GPDF_OK && next < list->count) {
    uint32_t n = list->at[next++];
    for (size_t e = l->start[n]; result == GPDF_OK && e < l->start[n + 1];
         e++) {
      uint32_t to = l->s->edge[e];
      /* The catalog is not entered from below it (a signature's
       * transform names it). */
      if (l->stamp[to] == l->walk || (l->flags[to] & apart) ||
          to == l->s->root ||
          (to == l->parent[n] && to)) {
        continue;
      }
      l->stamp[to] = l->walk;
      result = push(l, list, to);
    }
  }
  return result;
}

/* Leave out what nothing leads to any more: what only a page tree node's
 * inherited entries named, once no page uses it. */
static GPDF_Result prune(Linear * l) {
  const uint32_t from[] = {l->s->root, l->s->info, l->s->encrypt};
  List list = {0};
  GPDF_Result result = GPDF_OK;

  l->walk++;
  for (size_t i = 0; result == GPDF_OK && i < 3; i++) {
    if (from[i] && l->stamp[from[i]] != l->walk) {
      l->stamp[from[i]] = l->walk;
      result = push(l, &list, from[i]);
    }
  }
  for (size_t next = 0; result == GPDF_OK && next < list.count; next++) {
    uint32_t n = list.at[next];
    for (size_t e = l->start[n]; result == GPDF_OK && e < l->start[n + 1];
         e++) {
      uint32_t to = l->s->edge[e];
      if (l->stamp[to] != l->walk) {
        l->stamp[to] = l->walk;
        result = push(l, &list, to);
      }
    }
  }
  for (uint32_t n = 1; result == GPDF_OK && n <= l->count; n++) {
    if (l->stamp[n] != l->walk) {
      l->flags[n] |= IS_NULL;
    }
  }
  l->s->allocator->free_fn(l->s->allocator->ctx, list.at);
  return result;
}

/* ---- The outline hierarchy ---------------------------------------------- */

static GPDF_Result entry_of_item(Linear * l, uint32_t n, const char * key,
    uint32_t * out) {
  const GPDF_Object * object = NULL;
  GPDF_Result result = gpdf_save_fetch(l->s, n, false, &object);
  *out = result == GPDF_OK ? numbered(l, gpdf_dictionary_find(object, key)) : 0;
  return result;
}

static bool outline_free(const Linear * l, uint32_t n) {
  return n && !(l->flags[n] & APART);
}

/* The outline items in the order they are shown, what is under a closed one
 * after all that is open (F.3.10), and then whatever else they lead to. */
static GPDF_Result order_outlines(Linear * l, uint32_t root) {
  List stack = {0};
  List closed = {0};
  size_t next_closed = 0;
  GPDF_Result result = GPDF_OK;

  if (!outline_free(l, root)) {
    return GPDF_OK;
  }
  result = push(l, &stack, root);
  while (result == GPDF_OK && (stack.count || next_closed < closed.count)) {
    uint32_t n = stack.count ? stack.at[--stack.count]
                             : closed.at[next_closed++];
    uint32_t first = 0;
    uint32_t after = 0;
    const GPDF_Object * object = NULL;
    const GPDF_Object * count = NULL;
    if (!outline_free(l, n)) {
      continue;
    }
    l->flags[n] |= IS_OUTLINE;
    result = push(l, &l->outlines, n);
    if (result == GPDF_OK) {
      result = entry_of_item(l, n, "Next", &after);
    }
    if (result == GPDF_OK) {
      result = entry_of_item(l, n, "First", &first);
    }
    if (result == GPDF_OK) {
      result = gpdf_save_fetch(l->s, n, false, &object);
    }
    if (result == GPDF_OK && n != root) {
      count = gpdf_dictionary_find(object, "Count");
    }
    if (result == GPDF_OK && outline_free(l, after)) {
      result = push(l, &stack, after);
    }
    if (result == GPDF_OK && outline_free(l, first)) {
      bool shut = count && count->type == GPDF_OBJECT_INTEGER &&
          count->as.integer < 0;
      result = push(l, shut ? &closed : &stack, first);
    }
  }
  /* Destinations and actions written as objects of their own. */
  for (size_t i = 0; result == GPDF_OK && i < l->outlines.count; i++) {
    uint32_t n = l->outlines.at[i];
    for (size_t e = l->start[n]; result == GPDF_OK && e < l->start[n + 1];
         e++) {
      uint32_t to = l->s->edge[e];
      if (!(l->flags[to] & APART)) {
        l->flags[to] |= IS_OUTLINE;
        result = push(l, &l->outlines, to);
      }
    }
  }
  l->s->allocator->free_fn(l->s->allocator->ctx, stack.at);
  l->s->allocator->free_fn(l->s->allocator->ctx, closed.at);
  return result;
}

/* ---- Part 4 ------------------------------------------------------------- */

/* Add to part 4 `n` and all it leads to that is no page. */
static GPDF_Result open_with(Linear * l, uint32_t n) {
  size_t before = l->part4.count;
  GPDF_Result result;
  if (!n || (l->flags[n] & (BARRED | IS_OUTLINE))) {
    return GPDF_OK;
  }
  result = reach_from(l, &l->part4, n, BARRED | IS_OUTLINE);
  for (size_t i = before; result == GPDF_OK && i < l->part4.count; i++) {
    l->flags[l->part4.at[i]] |= IS_OPEN;
  }
  return result;
}

/* open_with() for each object `value` refers to, itself or in what it holds. */
static GPDF_Result open_value(Linear * l, const GPDF_Object * value) {
  Save * s = l->s;
  size_t from = s->collected;
  size_t to;
  GPDF_Result result;

  if (!value) {
    return GPDF_OK;
  }
  s->collecting = true;
  result = gpdf_save_put_object(s, value, false);
  s->collecting = false;
  to = s->collected;
  for (size_t e = from; result == GPDF_OK && e < to; e++) {
    result = open_with(l, s->edge[e]);
  }
  s->collected = from;
  return result;
}

/*
 * The catalog and what is needed to open the document (F.3.5); whether the
 * outlines are to be shown, and where they are.  Annex F puts an interactive
 * form's dictionary here and not what it refers to; qpdf's check counts all of
 * that here too, a page's widgets with it, and is followed.
 */
static GPDF_Result open_document(Linear * l, bool * show) {
  static const char * const KEYS[] = {
      "ViewerPreferences", "PageMode", "Threads", "OpenAction", "AcroForm"};
  Save * s = l->s;
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * mode = NULL;
  uint32_t outlines;
  GPDF_Result result = gpdf_save_fetch(s, s->root, false, &catalog);

  if (result != GPDF_OK) {
    return result;
  }
  outlines = numbered(l, gpdf_dictionary_find(catalog, "Outlines"));
  mode = gpdf_dictionary_find(catalog, "PageMode");
  if (mode && mode->type == GPDF_OBJECT_REFERENCE && numbered(l, mode)) {
    result = gpdf_save_fetch(s, numbered(l, mode), false, &mode);
  }
  *show = result == GPDF_OK && mode && mode->type == GPDF_OBJECT_NAME &&
      mode->as.text.length == 11 &&
      !memcmp(mode->as.text.bytes, "UseOutlines", 11);
  if (result != GPDF_OK) {
    return result;
  }
  /* The catalog by itself: what else it names is not for opening. */
  l->walk++;
  l->stamp[s->root] = l->walk;
  l->flags[s->root] |= IS_OPEN;
  result = push(l, &l->part4, s->root);
  /* What the outlines lead to is theirs, though opening may need it too:
   * qpdf counts it so. */
  if (result == GPDF_OK) {
    result = order_outlines(l, outlines);
  }
  for (size_t i = 0; result == GPDF_OK && i < 5; i++) {
    /* Fetched each time: walking the one before may have let it go. */
    result = gpdf_save_fetch(s, s->root, false, &catalog);
    if (result == GPDF_OK) {
      result = open_value(l, gpdf_dictionary_find(catalog, KEYS[i]));
    }
  }
  return result == GPDF_OK ? open_with(l, s->encrypt) : result;
}

/* ---- The parts ---------------------------------------------------------- */

/* 0 for any other, 1 for an image, 2 for an embedded font program: the order
 * in which a page's objects are wanted last (F.3.7). */
static GPDF_Result weight(Linear * l, uint32_t n, int * out) {
  const GPDF_Object * object = NULL;
  const GPDF_Object * dictionary;
  const GPDF_Object * type;
  GPDF_Result result = gpdf_save_fetch(l->s, n, false, &object);

  *out = 0;
  if (result != GPDF_OK || object->type != GPDF_OBJECT_STREAM) {
    return result;
  }
  dictionary = object->as.stream.dictionary;
  type = gpdf_dictionary_find(dictionary, "Subtype");
  if (type && type->type == GPDF_OBJECT_NAME && type->as.text.length == 5 &&
      !memcmp(type->as.text.bytes, "Image", 5)) {
    *out = 1;
  } else if (gpdf_dictionary_find(dictionary, "Length1") ||
      (type && type->type == GPDF_OBJECT_NAME && type->as.text.length >= 5 &&
          memcmp(type->as.text.bytes, "Image", 5) &&
          (type->as.text.bytes[type->as.text.length - 1] == 'C' ||
              !memcmp(type->as.text.bytes, "OpenType",
                  type->as.text.length < 8 ? type->as.text.length : 8)))) {
    *out = 2;
  }
  return GPDF_OK;
}

static GPDF_Result place(Linear * l, List * part, uint32_t n) {
  l->flags[n] |= IS_PLACED;
  return push(l, part, n);
}

/* Mark what the catalog and the information dictionary lead to without going
 * through a page or the outlines. */
static GPDF_Result mark_elsewhere(Linear * l) {
  const uint32_t from[] = {l->s->root, l->s->info};
  List list = {0};
  GPDF_Result result = GPDF_OK;

  l->walk++;
  for (size_t i = 0; result == GPDF_OK && i < 2; i++) {
    if (from[i] && !(l->flags[from[i]] & IS_NULL)) {
      result = reach_from(l, &list, from[i], BARRED | IS_OUTLINE);
    }
  }
  for (size_t i = 0; i < list.count; i++) {
    l->flags[list.at[i]] |= IS_ELSEWHERE;
  }
  l->s->allocator->free_fn(l->s->allocator->ctx, list.at);
  return result;
}

static GPDF_Result divide(Linear * l, bool show) {
  size_t cap = l->count > (1u << 17) ? l->count * 8 : (size_t)1 << 20;
  GPDF_Result result = GPDF_OK;

  for (size_t i = 0; result == GPDF_OK && i < l->page_count; i++) {
    l->page_uses[i] = l->uses.count;
    /* What the thumbnail uses is the thumbnail's, not the page's: walk it
     * first, so that the page's own walk passes by. */
    l->walk++;
    if (l->thumb[l->page[i]] &&
        !(l->flags[l->thumb[l->page[i]]] & BARRED)) {
      List thumb = {0};
      result = reach_from(l, &thumb, l->thumb[l->page[i]], BARRED);
      l->s->allocator->free_fn(l->s->allocator->ctx, thumb.at);
    }
    if (result == GPDF_OK) {
      result = reach_from(l, &l->uses, l->page[i], BARRED);
    }
    if (result == GPDF_OK && l->uses.count > cap) {
      /* Pages that share much cost the product of the two. */
      return gpdf_doc_refuse(
          l->s->doc, GPDF_ERR_LIMIT, GPDF_DIAG_SAVE_LINEARIZE, 0);
    }
  }
  if (result != GPDF_OK) {
    return result;
  }
  l->page_uses[l->page_count] = l->uses.count;

  for (size_t i = 0; result == GPDF_OK && i < l->part4.count; i++) {
    l->flags[l->part4.at[i]] |= IS_PLACED;
  }
  /* Part 6: the first page, its images and then its fonts last. */
  for (int w = 0; result == GPDF_OK && w < 3; w++) {
    for (size_t i = 0; result == GPDF_OK && i < l->page_uses[1]; i++) {
      uint32_t n = l->uses.at[i];
      int of = 0;
      result = i ? weight(l, n, &of) : GPDF_OK;
      /* What part 4 or the outlines have is theirs. */
      if (result == GPDF_OK && of == w &&
          !(l->flags[n] & (IS_PLACED | IS_OUTLINE))) {
        result = place(l, &l->part6, n);
        l->place[n] = (uint32_t)l->part6.count;
      }
    }
  }
  for (size_t i = 0; result == GPDF_OK && show && i < l->outlines.count; i++) {
    result = place(l, &l->part6, l->outlines.at[i]);
    l->place[l->outlines.at[i]] = (uint32_t)l->part6.count;
  }
  l->page_objects[0] = l->part6.count;

  for (size_t i = 1; i < l->page_count; i++) {
    for (size_t u = l->page_uses[i] + 1; u < l->page_uses[i + 1]; u++) {
      l->users[l->uses.at[u]]++;
    }
  }
  /* Part 7: each later page and what only it uses. */
  for (size_t i = 1; result == GPDF_OK && i < l->page_count; i++) {
    size_t before = l->part7.count;
    for (size_t u = l->page_uses[i];
         result == GPDF_OK && u < l->page_uses[i + 1]; u++) {
      uint32_t n = l->uses.at[u];
      if (u == l->page_uses[i] ||
          (!(l->flags[n] & (IS_PLACED | IS_OUTLINE | IS_ELSEWHERE)) &&
              l->users[n] == 1)) {
        result = place(l, &l->part7, n);
      }
    }
    l->page_objects[i] = l->part7.count - before;
  }
  /* Part 8: what more than one of them use. */
  for (size_t u = l->page_uses[1]; result == GPDF_OK && u < l->uses.count;
       u++) {
    uint32_t n = l->uses.at[u];
    if (!(l->flags[n] & (IS_PLACED | IS_OUTLINE)) && l->users[n] > 1) {
      result = place(l, &l->part8, n);
      l->place[n] = (uint32_t)l->part8.count;
    }
  }
  /* Part 9: the rest, the outlines together at its head. */
  for (size_t i = 0; result == GPDF_OK && !show && i < l->outlines.count; i++) {
    result = place(l, &l->part9, l->outlines.at[i]);
  }
  for (uint32_t n = 1; result == GPDF_OK && n <= l->count; n++) {
    if (!(l->flags[n] & (IS_PLACED | IS_NULL))) {
      result = place(l, &l->part9, n);
    }
  }
  return result;
}

/* Number the parts: the later ones from 1, then the parameter dictionary,
 * part 4, part 6 and the hint stream. */
static void renumber(Linear * l) {
  const List * later[] = {&l->part7, &l->part8, &l->part9};
  const List * first[] = {&l->part4, &l->part6};
  uint32_t next = 1;

  for (int p = 0; p < 3; p++) {
    for (size_t i = 0; i < later[p]->count; i++) {
      l->number[later[p]->at[i]] = next++;
    }
  }
  next++; /* The parameter dictionary. */
  for (int p = 0; p < 2; p++) {
    for (size_t i = 0; i < first[p]->count; i++) {
      l->number[first[p]->at[i]] = next++;
    }
  }
}

/* ---- The objects -------------------------------------------------------- */

static GPDF_Result render(Linear * l) {
  Save * s = l->s;
  const List * parts[] = {
      &l->part4, &l->part6, &l->part7, &l->part8, &l->part9};
  uint32_t encrypt = s->encrypt;
  size_t slots = s->doc->slot_count;
  GPDF_Result result = GPDF_OK;

  /* References are written with the new numbers from here on. */
  for (size_t slot = 0; slot < slots; slot++) {
    if (s->numbers[slot]) {
      uint32_t number = l->number[s->numbers[slot]];
      s->numbers[slot] = number ? number : NOT_WRITTEN;
    }
  }
  /* What was not numbered holds `null`, and is written as that. */
  s->root = l->number[s->root];
  s->info = s->info ? l->number[s->info] : 0;
  s->encrypt = s->encrypt ? l->number[s->encrypt] : 0;

  for (int p = 0; result == GPDF_OK && p < 5; p++) {
    for (size_t i = 0; result == GPDF_OK && i < parts[p]->count; i++) {
      uint32_t n = parts[p]->at[i];
      const GPDF_Object * object = NULL;
      result = gpdf_save_fetch(s, n, true, &object);
      if (result == GPDF_OK) {
        s->hide = s->secure && n != encrypt;
        s->hidden.number = l->number[n];
        s->hidden.generation = 0;
        result = gpdf_save_put_object(s, object, true);
        s->hide = false;
      }
      if (result == GPDF_OK) {
        l->body_at[n] = l->bodies.length;
        l->body_length[n] = s->body.length;
        result = gpdf_text_append(&l->bodies, s->body.bytes, s->body.length);
      }
      if (result == GPDF_OK &&
          gsec_sha256_update(&s->sha, s->body.bytes, s->body.length) !=
              GSEC_OK) {
        result = GPDF_ERR_INTERNAL;
      }
    }
  }
  return result;
}

static size_t digits(uint64_t value) {
  size_t count = 1;
  while (value >= 10) {
    value /= 10;
    count++;
  }
  return count;
}

/* `n 0 obj`, the body and `endobj`. */
static uint64_t object_length(const Linear * l, uint32_t n) {
  return digits(l->number[n]) + 7 + l->body_length[n] + 8;
}

static void lay(Linear * l, const List * part, uint64_t * at) {
  for (size_t i = 0; i < part->count; i++) {
    l->offset[part->at[i]] = *at;
    *at += object_length(l, part->at[i]);
  }
}

/* ---- The hint tables (F.4) ---------------------------------------------- */

typedef struct Bits {
  gpdf_Text * text;
  unsigned held;
  uint8_t byte;
  GPDF_Result result;
} Bits;

static void put_bits(Bits * b, uint64_t value, unsigned width) {
  while (width--) {
    b->byte = (uint8_t)((b->byte << 1) | ((value >> width) & 1u));
    if (++b->held == 8) {
      if (b->result == GPDF_OK) {
        b->result = gpdf_text_append(b->text, &b->byte, 1);
      }
      b->held = 0;
      b->byte = 0;
    }
  }
}

/* Each item of the per-page and per-group entries begins a byte. */
static void align(Bits * b) {
  if (b->held) {
    put_bits(b, 0, 8 - b->held);
  }
}

static unsigned width_of(uint64_t value) {
  unsigned width = 0;
  while (value) {
    value >>= 1;
    width++;
  }
  return width;
}

typedef struct Range {
  uint64_t least;
  uint64_t most;
} Range;

static void span(Range * range, uint64_t value, bool first) {
  if (first || value < range->least) {
    range->least = value;
  }
  if (first || value > range->most) {
    range->most = value;
  }
}

/* The content stream of a page, where it is one object in the page's own
 * section: its offset from the page and its length; else 0 and the page's. */
static GPDF_Result content_of(Linear * l, size_t page, size_t from,
    const List * part, size_t objects, uint64_t length, uint64_t * at,
    uint64_t * size) {
  const GPDF_Object * object = NULL;
  uint32_t content;
  GPDF_Result result =
      gpdf_save_fetch(l->s, l->page[page], false, &object);

  *at = 0;
  *size = length;
  if (result != GPDF_OK) {
    return result;
  }
  /* The numbers are the new ones by now, so the reference is looked up. */
  content = 0;
  {
    GPDF_Ref ref;
    const GPDF_Object * value = gpdf_dictionary_find(object, "Contents");
    size_t slot;
    if (value && gpdf_object_reference(value, &ref) == GPDF_OK) {
      slot = gpdf_doc_named(l->s->doc, ref);
      content = slot == l->s->doc->slot_count ? 0 : l->s->numbers[slot];
    }
  }
  for (size_t i = from; content && i < from + objects; i++) {
    uint32_t n = part->at[i];
    if (l->number[n] == content && i != from) {
      *at = l->offset[n] - l->offset[part->at[from]];
      *size = object_length(l, n);
    }
  }
  return GPDF_OK;
}

typedef struct PageHint {
  uint64_t objects, length, shared, content_at, content_length;
} PageHint;

/* A shared object's identifier: its place in part 6, or after all of part 6
 * its place in part 8. */
static uint32_t shared_id(const Linear * l, uint32_t n) {
  uint32_t at = l->place[n] - 1;
  bool later = at < l->part8.count && l->part8.at[at] == n;
  return at + (later ? (uint32_t)l->part6.count : 0u);
}

static GPDF_Result page_table(Linear * l, Bits * b, uint32_t * most_shared_id,
    PageHint * pages) {
  Range objects = {0, 0}, length = {0, 0}, at = {0, 0}, size = {0, 0};
  uint64_t most_shared = 0;
  size_t from = 0;

  *most_shared_id = 0;
  for (size_t i = 0; i < l->page_count; i++) {
    PageHint * p = &pages[i];
    const List * part = i ? &l->part7 : &l->part6;
    size_t start = i ? from : 0;
    GPDF_Result result;
    p->objects = l->page_objects[i];
    p->length = 0;
    p->shared = 0;
    for (size_t o = start; o < start + p->objects; o++) {
      p->length += object_length(l, part->at[o]);
    }
    result = content_of(l, i, start, part, p->objects, p->length,
        &p->content_at, &p->content_length);
    if (result != GPDF_OK) {
      return result;
    }
    for (size_t u = l->page_uses[i] + 1; i && u < l->page_uses[i + 1]; u++) {
      uint32_t n = l->uses.at[u];
      uint32_t id;
      if (!l->place[n]) {
        continue;
      }
      id = shared_id(l, n);
      p->shared++;
      if (id > *most_shared_id) {
        *most_shared_id = id;
      }
    }
    if (i) {
      from += p->objects;
    }
    span(&objects, p->objects, !i);
    span(&length, p->length, !i);
    span(&at, p->content_at, !i);
    span(&size, p->content_length, !i);
    if (p->shared > most_shared) {
      most_shared = p->shared;
    }
  }
  put_bits(b, objects.least, 32);
  put_bits(b, l->offset[l->page[0]], 32);
  put_bits(b, width_of(objects.most - objects.least), 16);
  put_bits(b, length.least, 32);
  put_bits(b, width_of(length.most - length.least), 16);
  put_bits(b, at.least, 32);
  put_bits(b, width_of(at.most - at.least), 16);
  put_bits(b, size.least, 32);
  put_bits(b, width_of(size.most - size.least), 16);
  put_bits(b, width_of(most_shared), 16);
  put_bits(b, width_of(*most_shared_id), 16);
  put_bits(b, 0, 16); /* No position within a page's content is given. */
  put_bits(b, 1, 16);

  for (size_t i = 0; i < l->page_count; i++) {
    put_bits(b, pages[i].objects - objects.least,
        width_of(objects.most - objects.least));
  }
  align(b);
  for (size_t i = 0; i < l->page_count; i++) {
    put_bits(b, pages[i].length - length.least,
        width_of(length.most - length.least));
  }
  align(b);
  for (size_t i = 0; i < l->page_count; i++) {
    put_bits(b, pages[i].shared, width_of(most_shared));
  }
  align(b);
  for (size_t i = 1; i < l->page_count; i++) {
    for (size_t u = l->page_uses[i] + 1; u < l->page_uses[i + 1]; u++) {
      uint32_t n = l->uses.at[u];
      if (l->place[n]) {
        put_bits(b, shared_id(l, n), width_of(*most_shared_id));
      }
    }
  }
  align(b);
  for (size_t i = 0; i < l->page_count; i++) {
    put_bits(b, pages[i].content_at - at.least, width_of(at.most - at.least));
  }
  align(b);
  for (size_t i = 0; i < l->page_count; i++) {
    put_bits(b, pages[i].content_length - size.least,
        width_of(size.most - size.least));
  }
  align(b);
  return b->result;
}

static void shared_table(Linear * l, Bits * b) {
  const List * parts[] = {&l->part6, &l->part8};
  Range length = {0, 0};
  size_t total = l->part6.count + l->part8.count;

  for (int p = 0; p < 2; p++) {
    for (size_t i = 0; i < parts[p]->count; i++) {
      span(&length, object_length(l, parts[p]->at[i]), !p && !i);
    }
  }
  put_bits(b, l->part8.count ? l->number[l->part8.at[0]] : 0, 32);
  put_bits(b, l->part8.count ? l->offset[l->part8.at[0]] : 0, 32);
  put_bits(b, l->part6.count, 32);
  put_bits(b, total, 32);
  put_bits(b, 0, 16); /* One object to a group. */
  put_bits(b, length.least, 32);
  put_bits(b, width_of(length.most - length.least), 16);
  for (int p = 0; p < 2; p++) {
    for (size_t i = 0; i < parts[p]->count; i++) {
      put_bits(b, object_length(l, parts[p]->at[i]) - length.least,
          width_of(length.most - length.least));
    }
  }
  align(b);
  for (size_t i = 0; i < total; i++) {
    put_bits(b, 0, 1); /* No signature. */
  }
  align(b);
}

/* The whole hint stream object, into `out`, as object `number`. */
static GPDF_Result hints(Linear * l, uint32_t number, gpdf_Text * out) {
  Save * s = l->s;
  const GPDF_Allocator * a = s->allocator;
  gpdf_Text tables = {0};
  Bits bits = {&tables, 0, 0, GPDF_OK};
  PageHint * pages = a->calloc_fn(a->ctx, l->page_count, sizeof *pages);
  uint32_t most = 0;
  size_t shared_at = 0;
  size_t outline_at = 0;
  const uint8_t * data = NULL;
  uint8_t * hidden = NULL;
  size_t length = 0;
  GPDF_Result result;

  tables.allocator = a;
  if (!pages) {
    return GPDF_ERR_OOM;
  }
  result = page_table(l, &bits, &most, pages);
  if (result == GPDF_OK) {
    shared_at = tables.length;
    shared_table(l, &bits);
    result = bits.result;
  }
  if (result == GPDF_OK && l->outlines.count) {
    uint64_t total = 0;
    for (size_t i = 0; i < l->outlines.count; i++) {
      total += object_length(l, l->outlines.at[i]);
    }
    outline_at = tables.length;
    put_bits(&bits, l->number[l->outlines.at[0]], 32);
    put_bits(&bits, l->offset[l->outlines.at[0]], 32);
    put_bits(&bits, l->outlines.count, 32);
    put_bits(&bits, total, 32);
    result = bits.result;
  }
  data = (const uint8_t *)tables.bytes;
  length = tables.length;
  if (result == GPDF_OK && s->secure) {
    s->hidden.number = number;
    s->hidden.generation = 0;
    result = gpdf_save_encrypt(
        s, s->secure->streams, &data, &length, &hidden);
  }
  if (result == GPDF_OK) {
    s->body.length = 0;
    result = gpdf_save_body_format(
        s, "%lu 0 obj\n<</S %zu", (unsigned long)number, shared_at);
  }
  if (result == GPDF_OK && outline_at) {
    result = gpdf_save_body_format(s, "/O %zu", outline_at);
  }
  if (result == GPDF_OK) {
    result = gpdf_save_body_format(s, "/Length %zu>>\nstream\n", length);
  }
  if (result == GPDF_OK) {
    result = gpdf_save_body(s, data, length);
  }
  if (result == GPDF_OK) {
    result = gpdf_save_body(s, "\nendstream\nendobj\n", 18);
  }
  if (result == GPDF_OK) {
    result = gpdf_text_append(out, s->body.bytes, s->body.length);
  }
  a->free_fn(a->ctx, hidden);
  a->free_fn(a->ctx, tables.bytes);
  a->free_fn(a->ctx, pages);
  return result;
}

/* ---- The file ----------------------------------------------------------- */

/* A file's offsets are ten digits in a table and 32 bits in a hint. */
#define LINEAR_MAX 0xFFFFFFFFu

typedef struct Plan {
  uint32_t first;     /* The parameter dictionary's number. */
  uint32_t total;     /* The largest number. */
  uint64_t hint_at;
  uint64_t hint_length;
  uint64_t main_at;
  uint64_t end_of_first;
  uint64_t length;
  uint64_t main_table; /* `/T`. */
} Plan;

/* Where an offset laid without the hint stream really is. */
static uint64_t real(const Plan * plan, uint64_t at) {
  return at >= plan->hint_at ? at + plan->hint_length : at;
}

/* The parameter dictionary, the same length whatever it says. */
static int parameters(const Linear * l, const Plan * plan, char * out,
    size_t room) {
  return snprintf(out, room,
      "%lu 0 obj\n<</Linearized 1/L %-10llu/H [%-10llu %-10llu]/O %-10lu"
      "/E %-10llu/N %-10zu/T %-10llu>>\nendobj\n",
      (unsigned long)plan->first, (unsigned long long)plan->length,
      (unsigned long long)plan->hint_at,
      (unsigned long long)plan->hint_length,
      (unsigned long)l->number[l->page[0]],
      (unsigned long long)plan->end_of_first, l->page_count,
      (unsigned long long)plan->main_table);
}

/* The first page's table and trailer, the same length whatever it says, into
 * `out`. */
static GPDF_Result first_table(Linear * l, const Id * id, const Plan * plan,
    uint64_t parameters_at, gpdf_Text * out) {
  const List * parts[] = {&l->part4, &l->part6};
  Save * s = l->s;
  char line[48];
  int length = snprintf(line, sizeof line, "xref\n%lu %lu\n",
      (unsigned long)plan->first,
      (unsigned long)(plan->total - plan->first + 1));
  GPDF_Result result = gpdf_text_append(out, line, (size_t)length);

  for (size_t i = 0; result == GPDF_OK && i < 1; i++) {
    length = snprintf(line, sizeof line, "%010llu 00000 n \n",
        (unsigned long long)parameters_at);
    result = gpdf_text_append(out, line, (size_t)length);
  }
  for (int p = 0; result == GPDF_OK && p < 2; p++) {
    for (size_t i = 0; result == GPDF_OK && i < parts[p]->count; i++) {
      length = snprintf(line, sizeof line, "%010llu 00000 n \n",
          (unsigned long long)real(plan, l->offset[parts[p]->at[i]]));
      result = gpdf_text_append(out, line, (size_t)length);
    }
  }
  if (result == GPDF_OK) {
    length = snprintf(line, sizeof line, "%010llu 00000 n \n",
        (unsigned long long)plan->hint_at);
    result = gpdf_text_append(out, line, (size_t)length);
  }
  s->body.length = 0;
  if (result == GPDF_OK) {
    result = gpdf_save_body(s, "trailer\n<<", 10);
  }
  if (result == GPDF_OK) {
    result = gpdf_save_put_trailer(s, id, (size_t)plan->total + 1);
  }
  if (result == GPDF_OK) {
    result = gpdf_save_body_format(s,
        "/Prev %-10llu>>\nstartxref\n0\n%%%%EOF\n",
        (unsigned long long)plan->main_at);
  }
  return result == GPDF_OK
      ? gpdf_text_append(out, s->body.bytes, s->body.length)
      : result;
}

static GPDF_Result out_part(Linear * l, const List * part) {
  GPDF_Result result = GPDF_OK;
  for (size_t i = 0; result == GPDF_OK && i < part->count; i++) {
    uint32_t n = part->at[i];
    char line[32];
    int length = snprintf(
        line, sizeof line, "%lu 0 obj\n", (unsigned long)l->number[n]);
    result = gpdf_save_out(l->s, line, (size_t)length);
    if (result == GPDF_OK) {
      result = gpdf_save_out(
          l->s, l->bodies.bytes + l->body_at[n], l->body_length[n]);
    }
    if (result == GPDF_OK) {
      result = gpdf_save_out(l->s, "\nendobj\n", 8);
    }
  }
  return result;
}

static GPDF_Result write_file(Linear * l, Id * id, unsigned version) {
  const List * later[] = {&l->part7, &l->part8, &l->part9};
  Save * s = l->s;
  const GPDF_Allocator * a = s->allocator;
  Plan plan;
  gpdf_Text hint = {0};
  gpdf_Text table = {0};
  gpdf_Text main = {0};
  char header[32];
  char dictionary[256];
  uint64_t at;
  uint64_t parameters_at;
  int header_length;
  int dictionary_length;
  uint32_t second = 0; /* Objects of the main table. */
  GPDF_Result result;

  hint.allocator = table.allocator = main.allocator = a;
  memset(&plan, 0, sizeof plan);
  for (int p = 0; p < 3; p++) {
    second += (uint32_t)later[p]->count;
  }
  plan.first = second + 1;
  plan.total = plan.first + (uint32_t)(l->part4.count + l->part6.count) + 1;
  header_length = snprintf(header, sizeof header, "%%PDF-%u.%u\n%%\xE2\xE3\xCF\xD3\n",
      version / 10, version % 10);
  dictionary_length = parameters(l, &plan, dictionary, sizeof dictionary);
  if (dictionary_length < 0 || (size_t)dictionary_length >= sizeof dictionary) {
    return GPDF_ERR_INTERNAL;
  }
  parameters_at = (uint64_t)header_length;
  result = first_table(l, id, &plan, parameters_at, &table);

  /* Everything as if the hint stream were not there (F.4). */
  at = parameters_at + (uint64_t)dictionary_length + table.length;
  lay(l, &l->part4, &at);
  plan.hint_at = at;
  lay(l, &l->part6, &at);
  plan.end_of_first = at;
  for (int p = 0; p < 3; p++) {
    lay(l, later[p], &at);
  }
  plan.main_at = at;
  if (result == GPDF_OK && at > LINEAR_MAX / 2) {
    result = GPDF_ERR_LIMIT;
  }
  if (result == GPDF_OK) {
    result = hints(l, plan.total, &hint);
  }
  if (result == GPDF_OK) {
    char line[48];
    int length;
    plan.hint_length = hint.length;
    plan.end_of_first += hint.length;
    plan.main_at += hint.length;
    length = snprintf(line, sizeof line, "xref\n0 %lu",
        (unsigned long)plan.first);
    /* `/T` is the white space before the first entry. */
    plan.main_table = plan.main_at + (uint64_t)length;
    result = gpdf_text_append(&main, line, (size_t)length);
    if (result == GPDF_OK) {
      result = gpdf_text_append(&main, "\n0000000000 65535 f \n", 21);
    }
  }
  for (int p = 0; result == GPDF_OK && p < 3; p++) {
    for (size_t i = 0; result == GPDF_OK && i < later[p]->count; i++) {
      char line[32];
      int length = snprintf(line, sizeof line, "%010llu 00000 n \n",
          (unsigned long long)real(&plan, l->offset[later[p]->at[i]]));
      result = gpdf_text_append(&main, line, (size_t)length);
    }
  }
  if (result == GPDF_OK) {
    char line[96];
    int length = snprintf(line, sizeof line,
        "trailer\n<</Size %lu>>\nstartxref\n%llu\n%%%%EOF\n",
        (unsigned long)plan.first,
        (unsigned long long)(parameters_at + (uint64_t)dictionary_length));
    result = gpdf_text_append(&main, line, (size_t)length);
  }
  if (result == GPDF_OK) {
    plan.length = plan.main_at + main.length;
    table.length = 0;
    result = first_table(l, id, &plan, parameters_at, &table);
  }
  if (result == GPDF_OK) {
    (void)parameters(l, &plan, dictionary, sizeof dictionary);
    result = gpdf_save_out(s, header, (size_t)header_length);
  }
  if (result == GPDF_OK) {
    result = gpdf_save_out(s, dictionary, (size_t)dictionary_length);
  }
  if (result == GPDF_OK) {
    result = gpdf_save_out(s, table.bytes, table.length);
  }
  if (result == GPDF_OK) {
    result = out_part(l, &l->part4);
  }
  if (result == GPDF_OK) {
    result = gpdf_save_out(s, hint.bytes, hint.length);
  }
  if (result == GPDF_OK) {
    result = out_part(l, &l->part6);
  }
  for (int p = 0; result == GPDF_OK && p < 3; p++) {
    result = out_part(l, later[p]);
  }
  if (result == GPDF_OK) {
    result = gpdf_save_out(s, main.bytes, main.length);
  }
  a->free_fn(a->ctx, hint.bytes);
  a->free_fn(a->ctx, table.bytes);
  a->free_fn(a->ctx, main.bytes);
  return result == GPDF_OK ? gpdf_save_flush(s) : result;
}

GPDF_Result gpdf_save_linearized(Save * s, Id * id, unsigned version) {
  const GPDF_Allocator * a = s->allocator;
  Linear l;
  size_t n;
  bool show = false;
  GPDF_Result result = GPDF_OK;

  memset(&l, 0, sizeof l);
  l.s = s;
  l.count = s->count;
  l.bodies.allocator = a;
  n = l.count + 2;
  l.flags = a->calloc_fn(a->ctx, n, sizeof *l.flags);
  l.stamp = a->calloc_fn(a->ctx, n, sizeof *l.stamp);
  l.users = a->calloc_fn(a->ctx, n, sizeof *l.users);
  l.place = a->calloc_fn(a->ctx, n, sizeof *l.place);
  l.number = a->calloc_fn(a->ctx, n, sizeof *l.number);
  l.thumb = a->calloc_fn(a->ctx, n, sizeof *l.thumb);
  l.parent = a->calloc_fn(a->ctx, n, sizeof *l.parent);
  l.start = a->calloc_fn(a->ctx, n, sizeof *l.start);
  l.body_at = a->calloc_fn(a->ctx, n, sizeof *l.body_at);
  l.body_length = a->calloc_fn(a->ctx, n, sizeof *l.body_length);
  l.offset = a->calloc_fn(a->ctx, n, sizeof *l.offset);
  if (!l.flags || !l.stamp || !l.users || !l.place || !l.number || !l.thumb || !l.parent ||
      !l.start || !l.body_at || !l.body_length || !l.offset) {
    result = GPDF_ERR_OOM;
  }
  if (result == GPDF_OK) {
    result = push_down(&l);
  }
  if (result == GPDF_OK) {
    result = collect(&l);
  }
  if (result == GPDF_OK) {
    result = prune(&l);
  }
  if (result == GPDF_OK) {
    result = open_document(&l, &show);
  }
  if (result == GPDF_OK) {
    result = mark_elsewhere(&l);
  }
  if (result == GPDF_OK) {
    result = divide(&l, show);
  }
  if (result == GPDF_OK) {
    renumber(&l);
    if (gsec_sha256_init(&s->sha) != GSEC_OK) {
      result = GPDF_ERR_INTERNAL;
    }
  }
  if (result == GPDF_OK) {
    result = render(&l);
  }
  if (result == GPDF_OK && gsec_sha256_final(&s->sha, id->made) != GSEC_OK) {
    result = GPDF_ERR_INTERNAL;
  }
  if (result == GPDF_OK) {
    gpdf_save_choose_id(s, id);
    result = write_file(&l, id, version);
  }
  a->free_fn(a->ctx, l.flags);
  a->free_fn(a->ctx, l.stamp);
  a->free_fn(a->ctx, l.users);
  a->free_fn(a->ctx, l.place);
  a->free_fn(a->ctx, l.number);
  a->free_fn(a->ctx, l.thumb);
  a->free_fn(a->ctx, l.parent);
  a->free_fn(a->ctx, l.start);
  a->free_fn(a->ctx, l.body_at);
  a->free_fn(a->ctx, l.body_length);
  a->free_fn(a->ctx, l.offset);
  a->free_fn(a->ctx, l.page);
  a->free_fn(a->ctx, l.page_uses);
  a->free_fn(a->ctx, l.page_objects);
  {
    List * lists[] = {&l.uses, &l.part4, &l.part6, &l.part7, &l.part8,
        &l.part9, &l.outlines};
    for (size_t i = 0; i < sizeof lists / sizeof *lists; i++) {
      a->free_fn(a->ctx, lists[i]->at);
    }
  }
  a->free_fn(a->ctx, l.bodies.bytes);
  return result;
}
