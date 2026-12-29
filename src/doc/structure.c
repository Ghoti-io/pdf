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
 * The structure tree (14.7), read for the order it puts each page's marked
 * content in.
 */

#include <ghoti.io/pdf/structure.h>
#include <ghoti.io/pdf/page.h>

#include "shared.h"

#include "../object/internal.h"

#include <stdlib.h>
#include <string.h>

/* An element whose kids are being gone through. */
typedef struct {
  const GPDF_Object * kids; /* One, or an array of them as written. */
  size_t next, count;
  size_t page; /* The element's /Pg, or GPDF_NO_PAGE. */
} Open;

/* What one walk keeps. */
typedef struct {
  GPDF_Doc * doc;
  gpdf_Visited visited;
  Open * open;
  size_t open_count, open_capacity;
  gpdf_Placed * placed;
  size_t placed_count, placed_capacity;
  size_t pages;
  size_t elements;
} Walk;

/* The page a /Pg entry names, or `otherwise` for none that is a page. */
static GPDF_Result page_of(Walk * w, const GPDF_Object * dictionary,
    size_t otherwise, size_t * out) {
  GPDF_Ref ref;
  *out = otherwise;
  if (gpdf_object_reference(
          gpdf_dictionary_find(dictionary, "Pg"), &ref) != GPDF_OK) {
    return GPDF_OK;
  }
  size_t page = GPDF_NO_PAGE;
  const GPDF_Result result = gpdf_doc_page_index(w->doc, ref, &page);
  if (result == GPDF_OK && page != GPDF_NO_PAGE) {
    *out = page;
  }
  return result;
}

static GPDF_Result place(Walk * w, size_t page, GPDF_Ref stream,
    const GPDF_Object * mcid) {
  int64_t number = 0;
  if (page == GPDF_NO_PAGE || gpdf_object_integer(mcid, &number) != GPDF_OK ||
      number < 0 || number > INT32_MAX) {
    return GPDF_OK;
  }
  if (w->placed_count >= w->doc->limits.max_objects) {
    return GPDF_ERR_LIMIT;
  }
  const GPDF_Result result = gpdf_grow(w->doc, &w->placed,
      &w->placed_capacity, w->placed_count, sizeof *w->placed);
  if (result == GPDF_OK) {
    gpdf_Placed * p = &w->placed[w->placed_count];
    p->page = page;
    p->order = w->placed_count++;
    p->content.stream = stream;
    p->content.mcid = (int32_t)number;
  }
  return result;
}

/* Open a /K: its kids are gone through before what follows it. */
static GPDF_Result descend(
    Walk * w, const GPDF_Object * element, size_t page) {
  const GPDF_Object * written = gpdf_dictionary_find(element, "K");
  const GPDF_Object * kids = NULL;
  if (!written) {
    return GPDF_OK;
  }
  GPDF_Result result = gpdf_doc_reach(w->doc, written, &kids);
  if (result != GPDF_OK) {
    return result;
  }
  const bool many = gpdf_object_type(kids) == GPDF_OBJECT_ARRAY;
  result = gpdf_grow(w->doc, &w->open, &w->open_capacity, w->open_count,
      sizeof *w->open);
  if (result == GPDF_OK) {
    /* One kid is taken as written, so that an element that is its own kid is
     * known by its reference. */
    w->open[w->open_count++] = (Open){many ? kids : written, 0,
        many ? gpdf_array_count(kids) : 1, page};
  }
  return result;
}

static GPDF_Result kid_of(Walk * w, const GPDF_Object * kid, size_t page) {
  const GPDF_Ref none = {0, 0};
  if (gpdf_object_type(kid) == GPDF_OBJECT_INTEGER) {
    return place(w, page, none, kid);
  }
  if (gpdf_visited(&w->visited, kid)) {
    return gpdf_doc_fault(w->doc, GPDF_DIAG_TREE_CYCLE);
  }
  const GPDF_Object * node = NULL;
  GPDF_Result result = gpdf_doc_reach(w->doc, kid, &node);
  if (result != GPDF_OK ||
      gpdf_object_type(node) != GPDF_OBJECT_DICTIONARY) {
    return result;
  }
  const GPDF_Object * mcid = gpdf_dictionary_find(node, "MCID");
  if (!gpdf_dictionary_find(node, "S") && mcid) {
    /* A marked-content reference; an object reference has no /MCID. */
    GPDF_Ref stream = none;
    (void)gpdf_object_reference(
        gpdf_dictionary_find(node, "Stm"), &stream);
    size_t on = GPDF_NO_PAGE;
    result = page_of(w, node, page, &on);
    return result == GPDF_OK ? place(w, on, stream, mcid) : result;
  }
  if (++w->elements > w->doc->limits.max_objects) {
    return GPDF_ERR_LIMIT;
  }
  size_t own = GPDF_NO_PAGE;
  result = page_of(w, node, GPDF_NO_PAGE, &own);
  return result == GPDF_OK ? descend(w, node, own) : result;
}

static int by_page(const void * a, const void * b) {
  const gpdf_Placed * x = a;
  const gpdf_Placed * y = b;
  if (x->page != y->page) {
    return x->page < y->page ? -1 : 1;
  }
  return x->order < y->order ? -1 : x->order > y->order;
}

static int by_content(const void * a, const void * b) {
  const gpdf_Placed * x = a;
  const gpdf_Placed * y = b;
  if (x->page != y->page) {
    return x->page < y->page ? -1 : 1;
  }
  if (x->content.stream.number != y->content.stream.number) {
    return x->content.stream.number < y->content.stream.number ? -1 : 1;
  }
  if (x->content.mcid != y->content.mcid) {
    return x->content.mcid < y->content.mcid ? -1 : 1;
  }
  return x->order < y->order ? -1 : x->order > y->order;
}

/* Put what was placed into the features, page by page, each once. */
static GPDF_Result keep(Walk * w, gpdf_Features * f) {
  const GPDF_Allocator * a = w->doc->allocator;
  size_t kept = 0;
  if (w->placed_count) {
    qsort(w->placed, w->placed_count, sizeof *w->placed, by_content);
    for (size_t i = 0; i < w->placed_count; i++) {
      const gpdf_Placed * p = &w->placed[i];
      if (!kept || w->placed[kept - 1].page != p->page ||
          w->placed[kept - 1].content.stream.number !=
              p->content.stream.number ||
          w->placed[kept - 1].content.mcid != p->content.mcid) {
        w->placed[kept++] = *p;
      }
    }
    qsort(w->placed, kept, sizeof *w->placed, by_page);
  }
  size_t * first = a->calloc_fn(a->ctx, w->pages + 1, sizeof *first);
  GPDF_MarkedContent * marked =
      a->malloc_fn(a->ctx, (kept ? kept : 1) * sizeof *marked);
  if (!first || !marked) {
    a->free_fn(a->ctx, first);
    a->free_fn(a->ctx, marked);
    return GPDF_ERR_OOM;
  }
  for (size_t i = 0; i < kept; i++) {
    marked[i] = w->placed[i].content;
    first[w->placed[i].page + 1]++;
  }
  for (size_t i = 0; i < w->pages; i++) {
    first[i + 1] += first[i];
  }
  f->marked = marked;
  f->marked_first = first;
  return GPDF_OK;
}

static GPDF_Result structure(GPDF_Doc * doc, gpdf_Features ** out) {
  GPDF_Result result = gpdf_doc_features(doc, out);
  if (result != GPDF_OK || (*out)->marked_first) {
    return result;
  }
  Walk w = {0};
  w.doc = doc;
  result = gpdf_doc_page_count(doc, &w.pages);
  if (result == GPDF_OK) {
    result = gpdf_visited_start(doc, &w.visited);
  }
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * root = NULL;
  if (result == GPDF_OK) {
    result = gpdf_doc_catalog(doc, &catalog);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, catalog, "StructTreeRoot", &root);
  }
  if (result == GPDF_OK) {
    result = descend(&w, root, GPDF_NO_PAGE);
  }
  while (result == GPDF_OK && w.open_count) {
    Open * top = &w.open[w.open_count - 1];
    if (top->next == top->count) {
      w.open_count--;
      continue;
    }
    const GPDF_Object * kid =
        gpdf_object_type(top->kids) == GPDF_OBJECT_ARRAY
        ? gpdf_array_get(top->kids, top->next)
        : top->kids;
    const size_t page = top->page;
    top->next++;
    result = kid_of(&w, kid, page);
  }
  if (result == GPDF_OK) {
    result = keep(&w, *out);
  }
  gpdf_visited_end(doc, &w.visited);
  doc->allocator->free_fn(doc->allocator->ctx, w.open);
  doc->allocator->free_fn(doc->allocator->ctx, w.placed);
  return result;
}

GPDF_Result gpdf_doc_page_structure(GPDF_Doc * doc, size_t page,
    const GPDF_MarkedContent ** items, size_t * count) {
  gpdf_Features * f = NULL;
  if (!doc || !items || !count) {
    return GPDF_ERR_INVALID;
  }
  size_t pages = 0;
  GPDF_Result result = gpdf_doc_page_count(doc, &pages);
  if (result == GPDF_OK && page >= pages) {
    result = GPDF_ERR_INVALID;
  }
  if (result == GPDF_OK) {
    result = structure(doc, &f);
  }
  if (result == GPDF_OK) {
    const size_t first = f->marked_first[page];
    *count = f->marked_first[page + 1] - first;
    *items = *count ? f->marked + first : NULL;
  }
  return result;
}
