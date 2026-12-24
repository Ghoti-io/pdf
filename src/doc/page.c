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
 * The page tree (7.7.3), page boundaries (14.11.2) and page labels (12.4.2).
 */

#include "shared.h"

#include "../object/internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- The tree ---------------------------------------------------------- */

/* The dictionary of a node, found again from its reference or its place. */
static GPDF_Result node_object(GPDF_Doc * doc, const gpdf_Features * f,
    uint32_t index, const GPDF_Object ** out) {
  uint32_t chain = 0;
  uint32_t at = index;
  const GPDF_Object * object = NULL;
  GPDF_Result result;

  /* Up to the nearest node with a reference, then down again. */
  while (!f->nodes[at].ref.number && f->nodes[at].parent != at) {
    at = f->nodes[at].parent;
    chain++;
  }
  if (f->nodes[at].ref.number) {
    result = gpdf_doc_resolve(doc, f->nodes[at].ref, &object);
  } else {
    const GPDF_Object * catalog = NULL;
    result = gpdf_doc_catalog(doc, &catalog);
    if (result == GPDF_OK) {
      result = gpdf_doc_entry_of(doc, catalog, "Pages", &object);
    }
  }
  while (result == GPDF_OK && chain) {
    uint32_t step = index;
    uint32_t i;
    const GPDF_Object * kids = NULL;
    for (i = 1; i < chain; i++) {
      step = f->nodes[step].parent;
    }
    result = gpdf_doc_entry_of(doc, object, "Kids", &kids);
    if (result == GPDF_OK) {
      result = gpdf_doc_item(doc, kids, f->nodes[step].kid, &object);
    }
    chain--;
  }
  if (result == GPDF_OK) {
    *out = object;
  }
  return result;
}

static GPDF_Result add_node(GPDF_Doc * doc, gpdf_Features * f,
    const gpdf_PageNode * node, bool leaf) {
  GPDF_Result result = gpdf_grow(doc, &f->nodes, &f->node_capacity,
      f->node_count, sizeof *f->nodes);
  if (result == GPDF_OK && leaf) {
    if (f->page_count >= doc->limits.max_pages) {
      return gpdf_doc_refuse(doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_PAGES, 0);
    }
    result = gpdf_grow(doc, &f->pages, &f->page_capacity,
        f->page_count, sizeof *f->pages);
    if (result == GPDF_OK) {
      f->pages[f->page_count++] = (uint32_t)f->node_count;
    }
  }
  if (result == GPDF_OK) {
    f->nodes[f->node_count++] = *node;
  }
  return result;
}

typedef struct Level {
  const GPDF_Object * kids;
  size_t next;
  uint32_t node;
  size_t pages_before;
  int64_t count; /* What /Count says, or -1. */
} Level;

typedef struct Walk {
  Level * stack;
  size_t capacity;
  size_t depth;
  gpdf_Visited visited;
} Walk;

/* A node with kids: go into it. */
static GPDF_Result enter(GPDF_Doc * doc, gpdf_Features * f, Walk * walk,
    const GPDF_Object * object, const GPDF_Object * kids, uint32_t node) {
  const GPDF_Object * count = NULL;
  int64_t stated = -1;
  GPDF_Result result;

  if (walk->depth >= doc->limits.max_nesting) {
    return gpdf_doc_refuse(doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_NESTING, 0);
  }
  result = gpdf_doc_entry_of(doc, object, "Count", &count);
  if (result == GPDF_OK) {
    result = gpdf_grow(doc, &walk->stack, &walk->capacity,
        walk->depth, sizeof *walk->stack);
  }
  if (result != GPDF_OK) {
    return result;
  }
  (void)gpdf_object_integer(count, &stated);
  walk->stack[walk->depth].kids = kids;
  walk->stack[walk->depth].next = 0;
  walk->stack[walk->depth].node = node;
  walk->stack[walk->depth].pages_before = f->page_count;
  walk->stack[walk->depth].count = stated;
  walk->depth++;
  return GPDF_OK;
}

static bool is_type(const GPDF_Object * object, const char * wanted) {
  const GPDF_Object * type = gpdf_dictionary_find(object, "Type");
  const uint8_t * bytes = NULL;
  size_t length = 0;
  return gpdf_object_name(type, &bytes, &length) == GPDF_OK &&
      length == strlen(wanted) && !memcmp(bytes, wanted, length);
}

/* One kid of the node at the top of the stack. */
static GPDF_Result visit(GPDF_Doc * doc, gpdf_Features * f, Walk * walk) {
  Level * level = &walk->stack[walk->depth - 1];
  const GPDF_Object * item = gpdf_array_get(level->kids, level->next);
  const GPDF_Object * object = NULL;
  const GPDF_Object * kids = NULL;
  gpdf_PageNode node = {{0, 0}, level->node, (uint32_t)level->next,
      (uint32_t)walk->depth};
  GPDF_Result result;

  level->next++;
  (void)gpdf_object_reference(item, &node.ref);
  result = gpdf_doc_reach(doc, item, &object);
  if (result != GPDF_OK) {
    return result;
  }
  if (gpdf_object_type(object) != GPDF_OBJECT_DICTIONARY) {
    return gpdf_doc_fault(doc, GPDF_DIAG_PAGE_TREE);
  }
  result = gpdf_doc_entry_of(doc, object, "Kids", &kids);
  if (result != GPDF_OK) {
    return result;
  }
  if (gpdf_object_type(kids) != GPDF_OBJECT_ARRAY && !is_type(object, "Pages")) {
    return add_node(doc, f, &node, true);
  }
  /* A node is walked once, or a few could make pages without end.  A page may
   * be listed twice, and is then two pages. */
  if (gpdf_visited(&walk->visited, item)) {
    return gpdf_doc_fault(doc, GPDF_DIAG_TREE_CYCLE);
  }
  if (gpdf_object_type(kids) != GPDF_OBJECT_ARRAY) {
    return GPDF_OK;
  }
  result = add_node(doc, f, &node, false);
  return result != GPDF_OK
      ? result
      : enter(doc, f, walk, object, kids, (uint32_t)(f->node_count - 1));
}

static int compare_refs(const void * a, const void * b) {
  const struct gpdf_PageRef * x = a;
  const struct gpdf_PageRef * y = b;
  if (x->number != y->number) {
    return x->number < y->number ? -1 : 1;
  }
  return x->page < y->page ? -1 : x->page > y->page;
}

/* The pages by object number, for gpdf_doc_page_index(). */
static GPDF_Result index_pages(GPDF_Doc * doc, gpdf_Features * f) {
  size_t i;
  if (!f->page_count) {
    return GPDF_OK;
  }
  f->by_ref = doc->allocator->malloc_fn(
      doc->allocator->ctx, f->page_count * sizeof *f->by_ref);
  if (!f->by_ref) {
    return GPDF_ERR_OOM;
  }
  for (i = 0; i < f->page_count; i++) {
    if (f->nodes[f->pages[i]].ref.number) {
      f->by_ref[f->by_ref_count].number = f->nodes[f->pages[i]].ref.number;
      f->by_ref[f->by_ref_count++].page = (uint32_t)i;
    }
  }
  qsort(f->by_ref, f->by_ref_count, sizeof *f->by_ref, compare_refs);
  return GPDF_OK;
}

static GPDF_Result walk_tree(GPDF_Doc * doc, gpdf_Features * f) {
  Walk walk;
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * root = NULL;
  const GPDF_Object * kids = NULL;
  const GPDF_Object * entry;
  gpdf_PageNode node = {{0, 0}, 0, 0, 0};
  GPDF_Result result;

  memset(&walk, 0, sizeof walk);
  result = gpdf_doc_catalog(doc, &catalog);
  if (result != GPDF_OK) {
    return result;
  }
  entry = gpdf_dictionary_find(catalog, "Pages");
  (void)gpdf_object_reference(entry, &node.ref);
  result = gpdf_doc_entry_of(doc, catalog, "Pages", &root);
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, root, "Kids", &kids);
  }
  if (result != GPDF_OK) {
    return result;
  }
  if (gpdf_object_type(kids) != GPDF_OBJECT_ARRAY) {
    result = gpdf_doc_fault(doc, GPDF_DIAG_PAGE_TREE);
    /* A page named where the tree belongs is the one page, and so is one
     * that `/Kids` names without an array around it. */
    if (result == GPDF_OK && is_type(root, "Page")) {
      result = add_node(doc, f, &node, true);
    } else if (result == GPDF_OK &&
        gpdf_object_type(kids) == GPDF_OBJECT_DICTIONARY &&
        !is_type(kids, "Pages") && !gpdf_dictionary_find(kids, "Kids")) {
      gpdf_PageNode kid = {{0, 0}, 0, 0, 1};
      if (gpdf_object_reference(gpdf_dictionary_find(root, "Kids"),
              &kid.ref) == GPDF_OK) {
        result = add_node(doc, f, &node, false);
        if (result == GPDF_OK) {
          result = add_node(doc, f, &kid, true);
        }
      }
    }
    return result != GPDF_OK ? result : index_pages(doc, f);
  }
  result = gpdf_visited_start(doc, &walk.visited);
  if (result == GPDF_OK) {
    (void)gpdf_visited(&walk.visited, entry);
    result = add_node(doc, f, &node, false);
  }
  if (result == GPDF_OK) {
    result = enter(doc, f, &walk, root, kids, 0);
  }
  while (result == GPDF_OK && walk.depth) {
    Level * level = &walk.stack[walk.depth - 1];
    if (level->next < gpdf_array_count(level->kids)) {
      result = visit(doc, f, &walk);
      continue;
    }
    if (level->count != (int64_t)(f->page_count - level->pages_before)) {
      /* Only a note even when strict: the kids say what the pages are. */
      gpdf_diagnostics_add(doc->diagnostics, GPDF_DIAG_PAGE_COUNT, 0);
    }
    walk.depth--;
  }
  doc->allocator->free_fn(doc->allocator->ctx, walk.stack);
  gpdf_visited_end(doc, &walk.visited);
  return result != GPDF_OK ? result : index_pages(doc, f);
}

/* Walk the tree if it has not been; a walk that fails leaves nothing. */
static GPDF_Result pages(GPDF_Doc * doc, gpdf_Features ** out) {
  gpdf_Features * f = NULL;
  GPDF_Result result = gpdf_doc_features(doc, &f);

  if (result == GPDF_OK && !f->have_pages) {
    f->node_count = 0;
    f->page_count = 0;
    f->by_ref_count = 0;
    doc->allocator->free_fn(doc->allocator->ctx, f->by_ref);
    f->by_ref = NULL;
    result = walk_tree(doc, f);
    f->have_pages = result == GPDF_OK;
    if (result != GPDF_OK) {
      f->page_count = 0;
    }
  }
  *out = f;
  return result;
}

GPDF_Result gpdf_doc_page_count(GPDF_Doc * doc, size_t * out) {
  gpdf_Features * f = NULL;
  GPDF_Result result;
  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  result = pages(doc, &f);
  if (result == GPDF_OK) {
    *out = f->page_count;
  }
  return result;
}

GPDF_Result gpdf_doc_page_index(GPDF_Doc * doc, GPDF_Ref ref, size_t * out) {
  gpdf_Features * f = NULL;
  GPDF_Result result;
  size_t low = 0;
  size_t high;

  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  result = pages(doc, &f);
  if (result != GPDF_OK) {
    return result;
  }
  high = f->by_ref_count;
  while (low < high) {
    size_t middle = low + (high - low) / 2;
    if (f->by_ref[middle].number < ref.number) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  *out = GPDF_NO_PAGE;
  if (low < f->by_ref_count && f->by_ref[low].number == ref.number &&
      f->nodes[f->pages[f->by_ref[low].page]].ref.generation ==
          ref.generation) {
    *out = f->by_ref[low].page;
  }
  return GPDF_OK;
}

/* ---- A page ------------------------------------------------------------ */

/* An attribute of a node or of the nearest node above that has it (7.7.3.4). */
static GPDF_Result inherited(GPDF_Doc * doc, const gpdf_Features * f,
    uint32_t node, const char * key, const GPDF_Object ** out) {
  for (;;) {
    const GPDF_Object * object = NULL;
    GPDF_Result result = node_object(doc, f, node, &object);
    if (result == GPDF_OK) {
      result = gpdf_doc_entry_of(doc, object, key, out);
    }
    if (result != GPDF_OK || gpdf_object_type(*out) != GPDF_OBJECT_NULL ||
        f->nodes[node].parent == node) {
      return result;
    }
    node = f->nodes[node].parent;
  }
}

static double lesser(double a, double b) {
  return a < b ? a : b;
}

static double greater(double a, double b) {
  return a > b ? a : b;
}

/* A box of four numbers within `media`, or `fallback`. */
static GPDF_Result box(GPDF_Doc * doc, const GPDF_Object * array,
    const GPDF_Rect * media, const GPDF_Rect * fallback, GPDF_Rect * out) {
  double n[4];
  GPDF_Rect rect;
  bool usable = gpdf_array_count(array) == 4;
  size_t i;

  for (i = 0; usable && i < 4; i++) {
    const GPDF_Object * item = NULL;
    GPDF_Result result = gpdf_doc_item(doc, array, i, &item);
    if (result != GPDF_OK) {
      return result;
    }
    usable = gpdf_object_number(item, &n[i]) == GPDF_OK;
  }
  if (usable) {
    rect.left = lesser(n[0], n[2]);
    rect.right = greater(n[0], n[2]);
    rect.bottom = lesser(n[1], n[3]);
    rect.top = greater(n[1], n[3]);
    if (media) {
      rect.left = greater(rect.left, media->left);
      rect.right = lesser(rect.right, media->right);
      rect.bottom = greater(rect.bottom, media->bottom);
      rect.top = lesser(rect.top, media->top);
    }
    usable = rect.left < rect.right && rect.bottom < rect.top;
  }
  if (!usable && gpdf_object_type(array) != GPDF_OBJECT_NULL) {
    gpdf_diagnostics_add(doc->diagnostics, GPDF_DIAG_PAGE_BOX, 0);
  }
  *out = usable ? rect : *fallback;
  return GPDF_OK;
}

static int quarter_turns(GPDF_Doc * doc, const GPDF_Object * value) {
  double number = 0;
  if (gpdf_object_type(value) == GPDF_OBJECT_NULL) {
    return 0;
  }
  if (gpdf_object_number(value, &number) == GPDF_OK && number >= -1e9 &&
      number <= 1e9 && number == (double)(int64_t)number &&
      (int64_t)number % 90 == 0) {
    return (int)((((int64_t)number % 360) + 360) % 360);
  }
  gpdf_diagnostics_add(doc->diagnostics, GPDF_DIAG_PAGE_ATTRIBUTE, 0);
  return 0;
}

GPDF_Result gpdf_doc_page(GPDF_Doc * doc, size_t index, GPDF_Page * out) {
  static const GPDF_Rect LETTER = {0, 0, 612, 792};
  static const char * const OWN[] = {"BleedBox", "TrimBox", "ArtBox"};
  gpdf_Features * f = NULL;
  const GPDF_Object * value = NULL;
  GPDF_Page page;
  GPDF_Result result;
  uint32_t node;
  double unit = 1;
  size_t i;

  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  result = pages(doc, &f);
  if (result != GPDF_OK) {
    return result;
  }
  if (index >= f->page_count) {
    return GPDF_ERR_INVALID;
  }
  node = f->pages[index];
  memset(&page, 0, sizeof page);
  page.ref = f->nodes[node].ref;
  result = node_object(doc, f, node, &page.dictionary);
  if (result == GPDF_OK) {
    result = inherited(doc, f, node, "Resources", &page.resources);
  }
  if (result == GPDF_OK) {
    result = inherited(doc, f, node, "MediaBox", &value);
  }
  if (result == GPDF_OK) {
    if (gpdf_object_type(value) == GPDF_OBJECT_NULL) {
      gpdf_diagnostics_add(doc->diagnostics, GPDF_DIAG_PAGE_BOX, 0);
    }
    result = box(doc, value, NULL, &LETTER, &page.media);
  }
  if (result == GPDF_OK) {
    result = inherited(doc, f, node, "CropBox", &value);
  }
  if (result == GPDF_OK) {
    result = box(doc, value, &page.media, &page.media, &page.crop);
  }
  for (i = 0; result == GPDF_OK && i < 3; i++) {
    GPDF_Rect * boxes[] = {&page.bleed, &page.trim, &page.art};
    result = gpdf_doc_entry_of(doc, page.dictionary, OWN[i], &value);
    if (result == GPDF_OK) {
      result = box(doc, value, &page.media, &page.crop, boxes[i]);
    }
  }
  if (result == GPDF_OK) {
    result = inherited(doc, f, node, "Rotate", &value);
  }
  if (result == GPDF_OK) {
    page.rotate = quarter_turns(doc, value);
    result = gpdf_doc_entry_of(doc, page.dictionary, "UserUnit", &value);
  }
  if (result != GPDF_OK) {
    return result;
  }
  page.user_unit = 1;
  if (gpdf_object_type(value) != GPDF_OBJECT_NULL) {
    if (gpdf_object_number(value, &unit) == GPDF_OK && unit > 0) {
      page.user_unit = unit;
    } else {
      gpdf_diagnostics_add(doc->diagnostics, GPDF_DIAG_PAGE_ATTRIBUTE, 0);
    }
  }
  *out = page;
  return GPDF_OK;
}

/* ---- A page to be moved ------------------------------------------------ */

const char * const gpdf_inheritable[GPDF_INHERITABLE] = {
    "Resources", "MediaBox", "CropBox", "Rotate"};

GPDF_Result gpdf_doc_page_tree(GPDF_Doc * doc, gpdf_Features ** out) {
  return pages(doc, out);
}

GPDF_Result gpdf_doc_page_entry(GPDF_Doc * doc, const gpdf_Features * f,
    size_t index, gpdf_PageEntry * out) {
  uint32_t node = f->pages[index];
  GPDF_Result result;

  memset(out, 0, sizeof *out);
  out->ref = f->nodes[node].ref;
  result = node_object(doc, f, node, &out->dictionary);
  for (int i = 0; result == GPDF_OK && i < GPDF_INHERITABLE; i++) {
    uint32_t at = node;
    for (;;) {
      const GPDF_Object * object = NULL;
      result = node_object(doc, f, at, &object);
      if (result != GPDF_OK) {
        break;
      }
      out->value[i] = gpdf_dictionary_find(object, gpdf_inheritable[i]);
      if (out->value[i] || f->nodes[at].parent == at) {
        out->own[i] = out->value[i] && at == node;
        break;
      }
      at = f->nodes[at].parent;
    }
  }
  return result;
}

/* ---- Labels ------------------------------------------------------------ */

static GPDF_Result label_entry(GPDF_Doc * doc, void * context,
    const GPDF_Object * key, const GPDF_Object * value) {
  gpdf_Features * f = context;
  const GPDF_Object * object = NULL;
  const GPDF_Object * style = NULL;
  const GPDF_Object * prefix = NULL;
  const GPDF_Object * first = NULL;
  const uint8_t * bytes = NULL;
  size_t length = 0;
  gpdf_Label label;
  GPDF_Result result;

  memset(&label, 0, sizeof label);
  if (gpdf_object_integer(key, &label.start) != GPDF_OK || label.start < 0) {
    return gpdf_doc_fault(doc, GPDF_DIAG_TREE_BROKEN);
  }
  result = gpdf_doc_get(doc, value ? value : doc->null, &object);
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, object, "S", &style);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, object, "P", &prefix);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, object, "St", &first);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_text(doc, prefix, &label.prefix, &label.prefix_length);
  }
  if (result == GPDF_OK) {
    result = gpdf_grow(doc, &f->labels, &f->label_capacity,
        f->label_count, sizeof *f->labels);
  }
  if (result != GPDF_OK) {
    return result;
  }
  if (gpdf_object_name(style, &bytes, &length) == GPDF_OK && length == 1 &&
      bytes[0] && strchr("DRrAa", bytes[0])) {
    label.style = (char)bytes[0];
  }
  if (gpdf_object_integer(first, &label.first) != GPDF_OK || label.first < 1 ||
      label.first > INT32_MAX) {
    label.first = 1;
  }
  f->labels[f->label_count++] = label;
  return GPDF_OK;
}

static int compare_labels(const void * a, const void * b) {
  const gpdf_Label * x = a;
  const gpdf_Label * y = b;
  return x->start < y->start ? -1 : x->start > y->start;
}

static GPDF_Result labels(GPDF_Doc * doc, gpdf_Features * f) {
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * tree = NULL;
  GPDF_Result result;

  if (f->have_labels) {
    return GPDF_OK;
  }
  f->label_count = 0;
  result = gpdf_doc_catalog(doc, &catalog);
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, catalog, "PageLabels", &tree);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_tree(doc, tree, "Nums", label_entry, f);
  }
  if (result == GPDF_OK) {
    if (f->label_count) {
      qsort(f->labels, f->label_count, sizeof *f->labels, compare_labels);
    }
    f->have_labels = true;
  }
  return result;
}

/* The longest number written in letters or numerals; past it, digits. */
#define LABEL_REPEATS 1024

/* Write `n` in a style into `out`, which has room for LABEL_REPEATS + 32. */
static size_t numbered(char style, int64_t n, char * out) {
  static const struct {
    int value;
    const char * text;
  } ROMAN[] = {{1000, "m"}, {900, "cm"}, {500, "d"}, {400, "cd"}, {100, "c"},
      {90, "xc"}, {50, "l"}, {40, "xl"}, {10, "x"}, {9, "ix"}, {5, "v"},
      {4, "iv"}, {1, "i"}};
  size_t made = 0;
  size_t i;

  if ((style == 'R' || style == 'r') && n / 1000 < LABEL_REPEATS) {
    for (i = 0; i < sizeof ROMAN / sizeof ROMAN[0]; i++) {
      while (n >= ROMAN[i].value) {
        const char * p;
        for (p = ROMAN[i].text; *p; p++) {
          out[made++] = (char)(style == 'R' ? *p - 'a' + 'A' : *p);
        }
        n -= ROMAN[i].value;
      }
    }
    return made;
  }
  if ((style == 'A' || style == 'a') && (n - 1) / 26 < LABEL_REPEATS) {
    char letter = (char)(style + (n - 1) % 26);
    for (i = 0; i <= (size_t)((n - 1) / 26); i++) {
      out[made++] = letter;
    }
    return made;
  }
  return (size_t)snprintf(out, 32, "%lld", (long long)n);
}

GPDF_Result gpdf_doc_page_label(
    GPDF_Doc * doc, size_t index, char ** out, size_t * length) {
  gpdf_Features * f = NULL;
  const gpdf_Label * label = NULL;
  char number[LABEL_REPEATS + 32];
  size_t digits = 0;
  char * text;
  size_t made = 0;
  size_t low = 0;
  size_t high;
  GPDF_Result result;

  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  result = pages(doc, &f);
  if (result != GPDF_OK) {
    return result;
  }
  if (index >= f->page_count) {
    return GPDF_ERR_INVALID;
  }
  if (doc->encrypted) {
    return gpdf_doc_refuse(
        doc, GPDF_ERR_UNSUPPORTED, GPDF_DIAG_ENCRYPTED, 0);
  }
  result = labels(doc, f);
  if (result != GPDF_OK) {
    return result;
  }
  /* The last range that begins at or before the page. */
  high = f->label_count;
  while (low < high) {
    size_t middle = low + (high - low) / 2;
    if (f->labels[middle].start <= (int64_t)index) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  if (low) {
    label = &f->labels[low - 1];
    if (label->style) {
      digits = numbered(label->style,
          label->first + ((int64_t)index - label->start), number);
    }
    made = label->prefix_length;
  } else {
    digits = numbered('D', (int64_t)index + 1, number);
  }
  text = doc->allocator->malloc_fn(doc->allocator->ctx, made + digits + 1);
  if (!text) {
    return GPDF_ERR_OOM;
  }
  if (made) {
    memcpy(text, label->prefix, made);
  }
  memcpy(text + made, number, digits);
  text[made + digits] = 0;
  *out = text;
  if (length) {
    *length = made + digits;
  }
  return GPDF_OK;
}
