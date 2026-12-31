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

/*
 * PDF/UA-1's rules about the structure tree: the types of its elements, what
 * may hold what, headings, tables, and the text its elements give.  The tree
 * is read once into a list in document order, and each rule asked of the
 * list.
 */

#include "check_ua_internal.h"
#include <ghoti.io/pdf/page.h>
#include <stdlib.h>
#include <string.h>

/* One element.  Elements are listed in document order, and `first` and
 * `next` give their children; 0 is none, for no element is its own child or
 * sibling and the first listed is neither. */
typedef struct {
  const GPDF_Object * dictionary;
  GPDF_Ref at; /* Its own reference, or that of the nearest element above. */
  size_t page;
  size_t parent; /* SIZE_MAX for a child of the root. */
  size_t first, last, next;
  gpdf_UaType type;
  bool lang;
} Element;

/* An element whose kids are being listed. */
typedef struct {
  const GPDF_Object * kids;
  size_t next, count;
  size_t element; /* SIZE_MAX for the root. */
} Open;

typedef struct {
  gpdf_Ua * ua;
  Element * elements;
  size_t count, capacity;
  Open * open;
  size_t open_count, open_capacity;
  size_t * scratch; /* Children gathered through grouping elements. */
  size_t scratch_count, scratch_capacity;
} Tree;

/* Div, Part and NonStruct group without saying what they group: what may
 * hold what is asked as if they were not there. */
static bool grouping(gpdf_UaType type) {
  return type == UA_DIV || type == UA_PART || type == UA_NONSTRUCT;
}

static bool grown(Tree * t, void * items, size_t * capacity, size_t count,
    size_t size) {
  return !gpdf_ua_failed(
      t->ua, gpdf_grow(t->ua->doc, items, capacity, count, size));
}

/* ---- Listing the elements ---------------------------------------------- */

static void descend(
    Tree * t, const GPDF_Object * element, size_t index) {
  const GPDF_Object * written = gpdf_ua_entry(element, "K");
  const GPDF_Object * kids = gpdf_ua_resolve(t->ua, written);
  /* A tree deeper than any other in a document may be is not followed: what
   * holds what is asked up the chain of elements. */
  if (kids && t->open_count >= t->ua->doc->limits.max_nesting) {
    t->ua->result = GPDF_ERR_LIMIT;
    return;
  }
  if (!kids ||
      !grown(t, &t->open, &t->open_capacity, t->open_count,
          sizeof *t->open)) {
    return;
  }
  const bool many = gpdf_object_type(kids) == GPDF_OBJECT_ARRAY;
  t->open[t->open_count++] = (Open){
      many ? kids : written, 0, many ? gpdf_array_count(kids) : 1, index};
}

/* A dictionary among an element's kids: an element, unless it refers to
 * content or to an object. */
static bool is_element(const GPDF_Object * node) {
  if (gpdf_object_type(node) != GPDF_OBJECT_DICTIONARY) {
    return false;
  }
  const GPDF_Object * type = gpdf_dictionary_find(node, "Type");
  if (gpdf_name_is(type, "MCR") || gpdf_name_is(type, "OBJR")) {
    return false;
  }
  return gpdf_dictionary_find(node, "S") ||
      (!gpdf_dictionary_find(node, "MCID") &&
          !gpdf_dictionary_find(node, "Obj"));
}

static void list_element(Tree * t, const GPDF_Object * node, GPDF_Ref ref,
    size_t parent) {
  if (t->count >= t->ua->doc->limits.max_objects) {
    t->ua->result = GPDF_ERR_LIMIT;
    return;
  }
  if (!grown(t, &t->elements, &t->capacity, t->count, sizeof *t->elements)) {
    return;
  }
  const size_t index = t->count++;
  Element * e = &t->elements[index];
  const Element * above = parent == SIZE_MAX ? NULL : &t->elements[parent];
  memset(e, 0, sizeof *e);
  e->dictionary = node;
  e->parent = parent;
  e->at = ref.number || !above ? ref : above->at;
  e->page = above ? above->page : GPDF_NO_PAGE;
  GPDF_Ref pg = {0, 0};
  if (gpdf_object_reference(gpdf_dictionary_find(node, "Pg"), &pg) ==
      GPDF_OK) {
    size_t page = GPDF_NO_PAGE;
    if (!gpdf_ua_failed(
            t->ua, gpdf_doc_page_index(t->ua->doc, pg, &page)) &&
        page != GPDF_NO_PAGE) {
      e->page = page;
    }
  }
  if (above) {
    Element * up = &t->elements[parent];
    if (up->last) {
      t->elements[up->last].next = index;
    }
    else {
      up->first = index;
    }
    up->last = index;
  }
  descend(t, node, index);
}

static void list_elements(Tree * t) {
  gpdf_Visited visited;
  if (gpdf_ua_failed(t->ua, gpdf_visited_start(t->ua->doc, &visited))) {
    return;
  }
  descend(t, t->ua->root, SIZE_MAX);
  while (t->ua->result == GPDF_OK && t->open_count) {
    Open * top = &t->open[t->open_count - 1];
    if (top->next == top->count) {
      t->open_count--;
      continue;
    }
    const GPDF_Object * kid =
        gpdf_object_type(top->kids) == GPDF_OBJECT_ARRAY
        ? gpdf_array_get(top->kids, top->next)
        : top->kids;
    const size_t parent = top->element;
    top->next++;
    if (gpdf_visited(&visited, kid)) {
      continue;
    }
    const GPDF_Object * node = gpdf_ua_resolve(t->ua, kid);
    if (is_element(node)) {
      GPDF_Ref ref = {0, 0};
      (void)gpdf_object_reference(kid, &ref);
      list_element(t, node, ref, parent);
    }
  }
  gpdf_visited_end(t->ua->doc, &visited);
}

/* ---- What holds what --------------------------------------------------- */

/* The type of the element above, past grouping elements. */
static gpdf_UaType holder(const Tree * t, size_t index) {
  size_t at = t->elements[index].parent;
  while (at != SIZE_MAX && grouping(t->elements[at].type)) {
    at = t->elements[at].parent;
  }
  return at == SIZE_MAX ? UA_ROOT : t->elements[at].type;
}

static void add_scratch(Tree * t, size_t index) {
  if (grown(t, &t->scratch, &t->scratch_capacity, t->scratch_count,
          sizeof *t->scratch)) {
    t->scratch[t->scratch_count++] = index;
  }
}

/* Append to `scratch` the children of `index`, those of grouping elements in
 * their places. */
static void children(Tree * t, size_t index) {
  size_t at = t->elements[index].first;
  while (at) {
    if (grouping(t->elements[at].type) && t->elements[at].first) {
      at = t->elements[at].first;
      continue;
    }
    if (!grouping(t->elements[at].type)) {
      add_scratch(t, at);
    }
    while (at && !t->elements[at].next) {
      at = t->elements[at].parent == index ? 0 : t->elements[at].parent;
    }
    at = at ? t->elements[at].next : 0;
  }
}

static void found_at(
    Tree * t, size_t index, const char * clause, int test) {
  const Element * e = &t->elements[index];
  gpdf_ua_found(t->ua, clause, test, e->at, e->page);
}

/* What a standard type may be held by. */
static void held(Tree * t, size_t index) {
  const gpdf_UaType up = holder(t, index);
  switch (t->elements[index].type) {
  case UA_TR:
    if (up != UA_TABLE && up != UA_THEAD && up != UA_TBODY &&
        up != UA_TFOOT) {
      found_at(t, index, "7.2", 4);
    }
    break;
  case UA_THEAD:
    if (up != UA_TABLE) {
      found_at(t, index, "7.2", 5);
    }
    break;
  case UA_TBODY:
    if (up != UA_TABLE) {
      found_at(t, index, "7.2", 6);
    }
    break;
  case UA_TFOOT:
    if (up != UA_TABLE) {
      found_at(t, index, "7.2", 7);
    }
    break;
  case UA_TH:
    if (up != UA_TR) {
      found_at(t, index, "7.2", 8);
    }
    break;
  case UA_TD:
    if (up != UA_TR) {
      found_at(t, index, "7.2", 9);
    }
    break;
  case UA_LI:
    if (up != UA_L) {
      found_at(t, index, "7.2", 17);
    }
    break;
  case UA_LBODY:
    if (up != UA_LI) {
      found_at(t, index, "7.2", 18);
    }
    break;
  case UA_TOCI:
    if (up != UA_TOC) {
      found_at(t, index, "7.2", 26);
    }
    break;
  default:
    break;
  }
}

/* What an element of each type may hold, and in what order. */
static void holds(Tree * t, size_t index) {
  const gpdf_UaType type = t->elements[index].type;
  t->scratch_count = 0;
  children(t, index);
  size_t headers = 0;
  size_t heads = 0, foots = 0, bodies = 0, captions = 0;
  for (size_t i = 0; i < t->scratch_count; i++) {
    const gpdf_UaType kid = t->elements[t->scratch[i]].type;
    headers += kid == UA_H;
    heads += kid == UA_THEAD;
    foots += kid == UA_TFOOT;
    bodies += kid == UA_TBODY;
    if (kid == UA_CAPTION) {
      captions++;
      if (type == UA_TABLE && i && i + 1 < t->scratch_count) {
        found_at(t, index, "7.2", 16);
      }
      if (type == UA_TOC && i) {
        found_at(t, index, "7.2", 28);
      }
      if (type == UA_L && i) {
        found_at(t, index, "7.2", 40);
      }
    }
    switch (type) {
    case UA_TABLE:
      if (kid != UA_TR && kid != UA_THEAD && kid != UA_TBODY &&
          kid != UA_TFOOT && kid != UA_CAPTION) {
        found_at(t, index, "7.2", 3);
      }
      break;
    case UA_TR:
      if (kid != UA_TH && kid != UA_TD) {
        found_at(t, index, "7.2", 10);
      }
      break;
    case UA_L:
      if (kid != UA_L && kid != UA_LI && kid != UA_CAPTION) {
        found_at(t, index, "7.2", 19);
      }
      break;
    case UA_LI:
      if (kid != UA_LBL && kid != UA_LBODY) {
        found_at(t, index, "7.2", 20);
      }
      break;
    case UA_TOC:
      if (kid != UA_TOC && kid != UA_TOCI && kid != UA_CAPTION) {
        found_at(t, index, "7.2", 27);
      }
      break;
    case UA_THEAD:
    case UA_TBODY:
    case UA_TFOOT:
      if (kid != UA_TR) {
        found_at(t, index, "7.2",
            type == UA_THEAD ? 36 : type == UA_TBODY ? 37 : 38);
      }
      break;
    default:
      break;
    }
  }
  if (headers > 1) {
    found_at(t, index, "7.4.4", 1);
  }
  if (type == UA_TABLE) {
    if (heads > 1) {
      found_at(t, index, "7.2", 11);
    }
    if (foots > 1) {
      found_at(t, index, "7.2", 12);
    }
    if (foots && !bodies) {
      found_at(t, index, "7.2", 13);
    }
    if (heads && !bodies) {
      found_at(t, index, "7.2", 14);
    }
    if (captions > 1) {
      found_at(t, index, "7.2", 39);
    }
  }
}

/* ---- Attributes -------------------------------------------------------- */

/* An attribute of the owner Table: from `A`, or else from a class of `C`.
 * Both hold a dictionary or an array of them, with revision numbers between. */
static const GPDF_Object * of_owner(gpdf_Ua * ua, const GPDF_Object * list,
    const char * owner, const char * key) {
  const bool many = gpdf_object_type(list) == GPDF_OBJECT_ARRAY;
  const size_t count = many ? gpdf_array_count(list) : list != NULL;
  for (size_t i = 0; i < count; i++) {
    const GPDF_Object * one =
        many ? gpdf_ua_resolve(ua, gpdf_array_get(list, i)) : list;
    if (gpdf_name_is(gpdf_ua_get(ua, one, "O"), owner)) {
      const GPDF_Object * value = gpdf_ua_get(ua, one, key);
      if (value) {
        return value;
      }
    }
  }
  return NULL;
}

static const GPDF_Object * attribute(gpdf_Ua * ua,
    const GPDF_Object * element, const char * owner, const char * key) {
  const GPDF_Object * value =
      of_owner(ua, gpdf_ua_get(ua, element, "A"), owner, key);
  if (value) {
    return value;
  }
  const GPDF_Object * classes = gpdf_ua_get(ua, ua->root, "ClassMap");
  const GPDF_Object * names = gpdf_ua_get(ua, element, "C");
  const bool many = gpdf_object_type(names) == GPDF_OBJECT_ARRAY;
  const size_t count = many ? gpdf_array_count(names) : names != NULL;
  for (size_t i = 0; i < count && classes; i++) {
    const GPDF_Object * name =
        many ? gpdf_ua_resolve(ua, gpdf_array_get(names, i)) : names;
    const uint8_t * bytes = NULL;
    size_t length = 0;
    if (gpdf_object_name(name, &bytes, &length) == GPDF_OK) {
      value = of_owner(ua,
          gpdf_ua_resolve(
              ua, gpdf_dictionary_find_bytes(classes, bytes, length)),
          owner, key);
      if (value) {
        return value;
      }
    }
  }
  return NULL;
}

/* ---- Tables ------------------------------------------------------------ */

#define MOST_SPAN 1000
#define MOST_CELLS (1u << 20)

typedef struct {
  size_t element;
  size_t row;
  size_t rows, columns; /* Spans. */
} Cell;

typedef struct {
  Cell * cells;
  size_t count, capacity;
  size_t rows; /* Rows written. */
  uint8_t * filled; /* Which rows have a cell of their own. */
  size_t filled_capacity;
} Table;

static size_t span(Tree * t, size_t element, const char * key) {
  int64_t value = 1;
  const GPDF_Object * entry = attribute(
      t->ua, t->elements[element].dictionary, "Table", key);
  if (gpdf_object_integer(entry, &value) != GPDF_OK) {
    return 1;
  }
  return value < 0 ? 0
      : value > MOST_SPAN ? MOST_SPAN
                          : (size_t)value;
}

static void add_row(Tree * t, Table * table, size_t row) {
  const size_t mark = t->scratch_count;
  children(t, row);
  if (!grown(t, &table->filled, &table->filled_capacity, table->rows, 1)) {
    return;
  }
  table->filled[table->rows] = 0;
  const size_t end = t->scratch_count;
  for (size_t i = mark; i < end && t->ua->result == GPDF_OK; i++) {
    const size_t cell = t->scratch[i];
    const gpdf_UaType type = t->elements[cell].type;
    if (type != UA_TH && type != UA_TD) {
      continue;
    }
    if (!grown(t, &table->cells, &table->capacity, table->count,
            sizeof *table->cells)) {
      return;
    }
    table->cells[table->count++] = (Cell){cell, table->rows,
        span(t, cell, "RowSpan"), span(t, cell, "ColSpan")};
    table->filled[table->rows] = 1;
  }
  t->scratch_count = mark;
  table->rows++;
}

/* The rows of a table, in the order written, and their cells. */
static void gather(Tree * t, Table * table, size_t index) {
  t->scratch_count = 0;
  children(t, index);
  const size_t end = t->scratch_count;
  for (size_t i = 0; i < end && t->ua->result == GPDF_OK; i++) {
    const size_t kid = t->scratch[i];
    const gpdf_UaType type = t->elements[kid].type;
    if (type == UA_TR) {
      add_row(t, table, kid);
    }
    else if (type == UA_THEAD || type == UA_TBODY || type == UA_TFOOT) {
      const size_t mark = t->scratch_count;
      children(t, kid);
      const size_t past = t->scratch_count;
      for (size_t k = mark; k < past && t->ua->result == GPDF_OK; k++) {
        if (t->elements[t->scratch[k]].type == UA_TR) {
          add_row(t, table, t->scratch[k]);
        }
      }
      t->scratch_count = mark;
    }
  }
}

/* How the cells lie, each taking the first free place of its row.  One
 * finding per table, in this order: a column that goes further down than the
 * first; a row wider than the first; cells that overlap; a row narrower.  True
 * when the cells make a rectangle. */
static bool geometry(Tree * t, const Table * table, size_t index) {
  size_t high = table->rows, wide = 0, first = 0;
  for (size_t i = 0; i < table->count; i++) {
    const Cell * c = &table->cells[i];
    high = c->row + c->rows > high ? c->row + c->rows : high;
    wide += c->columns;
    first += c->row ? 0 : c->columns;
    if (wide > MOST_CELLS) {
      return false;
    }
  }
  /* Nothing is said of a table too large to lay out. */
  if (!high || !wide || high > MOST_CELLS / wide) {
    return !wide;
  }
  const GPDF_Allocator * a = t->ua->doc->allocator;
  uint8_t * grid = a->calloc_fn(a->ctx, high * wide, 1);
  if (!grid) {
    t->ua->result = GPDF_ERR_OOM;
    return false;
  }
  bool overlap = false;
  size_t row = 0, column = 0;
  for (size_t i = 0; i < table->count; i++) {
    const Cell * c = &table->cells[i];
    if (c->row != row) {
      row = c->row;
      column = 0;
    }
    while (column < wide && grid[row * wide + column]) {
      column++;
    }
    for (size_t r = row; r < row + c->rows; r++) {
      for (size_t k = column; k < column + c->columns && k < wide; k++) {
        overlap = overlap || grid[r * wide + k];
        grid[r * wide + k] = 1;
      }
    }
    column += c->columns;
  }
  bool longer = false, shorter = false, taller = false;
  for (size_t r = 0; r < high; r++) {
    size_t width = 0;
    for (size_t k = 0; k < wide; k++) {
      width += grid[r * wide + k];
    }
    /* A row written with no cell has no width, whatever hangs into it. */
    if (r < table->rows && !table->filled[r]) {
      width = 0;
    }
    longer = longer || width > first;
    shorter = shorter || width < first;
  }
  size_t depth = 0;
  for (size_t k = 0; k < first && k < wide; k++) {
    size_t down = high;
    while (down && !grid[(down - 1) * wide + k]) {
      down--;
    }
    if (!k) {
      depth = down;
    }
    taller = taller || down > depth;
  }
  a->free_fn(a->ctx, grid);
  if (taller) {
    found_at(t, index, "7.2", 41);
  }
  else if (longer) {
    found_at(t, index, "7.2", 42);
  }
  else if (overlap) {
    found_at(t, index, "7.2", 15);
  }
  else if (shorter) {
    found_at(t, index, "7.2", 43);
  }
  return !(taller || longer || overlap || shorter);
}

/* A text string's bytes, or NULL. */
static const uint8_t * string_of(
    gpdf_Ua * ua, const GPDF_Object * object, size_t * length) {
  const uint8_t * bytes = NULL;
  *length = 0;
  return gpdf_object_string(
             gpdf_ua_resolve(ua, object), &bytes, length) == GPDF_OK
      ? bytes
      : NULL;
}

/* A byte string and the element it stands for. */
typedef struct {
  const uint8_t * bytes;
  size_t length;
  size_t element;
} Id;

static int by_bytes(const void * a, const void * b) {
  const Id * x = a;
  const Id * y = b;
  const size_t n = x->length < y->length ? x->length : y->length;
  const int order = n ? memcmp(x->bytes, y->bytes, n) : 0;
  if (order) {
    return order;
  }
  return x->length < y->length ? -1 : x->length > y->length;
}

/* By the bytes, then by place in the document. */
static int by_id(const void * a, const void * b) {
  const Id * x = a;
  const Id * y = b;
  const int order = by_bytes(a, b);
  if (order) {
    return order;
  }
  return x->element < y->element ? -1 : x->element > y->element;
}

/* 7.5: where a TH does not say what it heads, each TD says which cells head
 * it, by the IDs of the table's TH cells. */
static void headers(Tree * t, const Table * table) {
  bool unscoped = false;
  Id * ids = NULL;
  size_t count = 0, capacity = 0;
  for (size_t i = 0; i < table->count; i++) {
    const size_t cell = table->cells[i].element;
    if (t->elements[cell].type != UA_TH) {
      continue;
    }
    const GPDF_Object * d = t->elements[cell].dictionary;
    unscoped = unscoped ||
        gpdf_object_type(attribute(t->ua, d, "Table", "Scope")) !=
            GPDF_OBJECT_NAME;
    Id id = {NULL, 0, cell};
    id.bytes = string_of(t->ua, gpdf_ua_entry(d, "ID"), &id.length);
    if (id.bytes &&
        grown(t, &ids, &capacity, count, sizeof *ids)) {
      ids[count++] = id;
    }
  }
  if (count) {
    qsort(ids, count, sizeof *ids, by_bytes);
  }
  for (size_t i = 0; unscoped && i < table->count; i++) {
    const size_t cell = table->cells[i].element;
    if (t->elements[cell].type != UA_TD) {
      continue;
    }
    const GPDF_Object * list = attribute(
        t->ua, t->elements[cell].dictionary, "Table", "Headers");
    size_t named = 0;
    int test = 0;
    for (size_t k = 0; !test && k < gpdf_array_count(list); k++) {
      Id wanted = {NULL, 0, 0};
      wanted.bytes =
          string_of(t->ua, gpdf_array_get(list, k), &wanted.length);
      if (!wanted.bytes) {
        continue;
      }
      named++;
      if (!count ||
          !bsearch(&wanted, ids, count, sizeof *ids, by_bytes)) {
        test = 2;
      }
    }
    if (!test && !named) {
      test = 1;
    }
    if (test) {
      found_at(t, cell, "7.5", test);
      break;
    }
  }
  t->ua->doc->allocator->free_fn(t->ua->doc->allocator->ctx, ids);
}

static void check_table(Tree * t, size_t index) {
  Table table;
  memset(&table, 0, sizeof table);
  gather(t, &table, index);
  /* Which cell heads which is asked only of a table that has a shape. */
  if (t->ua->result == GPDF_OK && geometry(t, &table, index)) {
    headers(t, &table);
  }
  const GPDF_Allocator * a = t->ua->doc->allocator;
  a->free_fn(a->ctx, table.cells);
  a->free_fn(a->ctx, table.filled);
}

/* ---- Each element ------------------------------------------------------ */

/* What an element says of itself: its type, its parent, its language and the
 * text it gives in place of its content. */
static void own_entries(Tree * t, size_t index) {
  Element * e = &t->elements[index];
  const GPDF_Object * d = e->dictionary;
  if (!gpdf_dictionary_find(d, "P")) {
    found_at(t, index, "7.1", 12);
  }
  const gpdf_UaRole role = gpdf_ua_role(t->ua, gpdf_ua_get(t->ua, d, "S"));
  if (role.circular) {
    found_at(t, index, "7.1", 6);
  }
  if (role.remapped) {
    found_at(t, index, "7.1", 7);
  }
  if (role.type == UA_NONE && !role.circular && !role.remapped) {
    found_at(t, index, "7.1", 5);
  }
  /* Elements are listed above before below, so the parent's is settled. */
  e->lang = gpdf_ua_language(t->ua, d, e->at, e->page) ||
      (e->parent != SIZE_MAX && t->elements[e->parent].lang);
  static const char * const texts[] = {"ActualText", "Alt", "E"};
  for (int i = 0; i < 3; i++) {
    if (gpdf_object_type(gpdf_ua_get(t->ua, d, texts[i])) ==
            GPDF_OBJECT_STRING &&
        !e->lang && !t->ua->catalog_lang) {
      found_at(t, index, "7.2", 21 + i);
    }
  }
}

/* 7.18.4: a Form element without a Role holds one reference to its widget. */
static void form_element(Tree * t, size_t index) {
  const GPDF_Object * d = t->elements[index].dictionary;
  if (attribute(t->ua, d, "PrintField", "Role")) {
    return;
  }
  const GPDF_Object * kids = gpdf_ua_get(t->ua, d, "K");
  if (gpdf_object_type(kids) == GPDF_OBJECT_ARRAY) {
    kids = gpdf_array_count(kids) == 1
        ? gpdf_ua_resolve(t->ua, gpdf_array_get(kids, 0))
        : NULL;
  }
  if (!gpdf_name_is(gpdf_ua_get(t->ua, kids, "Type"), "OBJR")) {
    found_at(t, index, "7.18.4", 2);
  }
}

static void check_elements(Tree * t) {
  const GPDF_Allocator * a = t->ua->doc->allocator;
  Id * ids = NULL;
  size_t id_count = 0, id_capacity = 0;
  int level = 0;
  size_t numbered = SIZE_MAX, unnumbered = SIZE_MAX;
  for (size_t i = 0; i < t->count && t->ua->result == GPDF_OK; i++) {
    own_entries(t, i);
  }
  for (size_t i = 0; i < t->count && t->ua->result == GPDF_OK; i++) {
    const gpdf_UaType type = t->elements[i].type;
    const GPDF_Object * d = t->elements[i].dictionary;
    held(t, i);
    holds(t, i);
    if (type >= UA_H1 && type <= UA_H6) {
      const int here = (int)type - (int)UA_H1 + 1;
      if (here > level + 1) {
        found_at(t, i, "7.4.2", 1);
      }
      level = here;
      numbered = numbered == SIZE_MAX ? i : numbered;
    }
    else if (type == UA_H) {
      unnumbered = unnumbered == SIZE_MAX ? i : unnumbered;
    }
    else if (type == UA_FIGURE || type == UA_FORMULA) {
      if (!gpdf_ua_text(t->ua, d, "Alt") &&
          gpdf_object_type(gpdf_ua_get(t->ua, d, "ActualText")) !=
              GPDF_OBJECT_STRING) {
        found_at(t, i, type == UA_FIGURE ? "7.3" : "7.7", 1);
      }
    }
    else if (type == UA_TABLE) {
      check_table(t, i);
    }
    else if (type == UA_FORM) {
      form_element(t, i);
    }
    else if (type == UA_NOTE) {
      size_t length = 0;
      const uint8_t * id =
          string_of(t->ua, gpdf_ua_entry(d, "ID"), &length);
      if (!id || !length) {
        found_at(t, i, "7.9", 1);
      }
      else if (grown(t, &ids, &id_capacity, id_count, sizeof *ids)) {
        ids[id_count++] = (Id){id, length, i};
      }
    }
  }
  if (numbered != SIZE_MAX && unnumbered != SIZE_MAX) {
    found_at(t, unnumbered, "7.4.4", 2);
    found_at(t, numbered, "7.4.4", 3);
  }
  if (id_count) {
    qsort(ids, id_count, sizeof *ids, by_id);
  }
  for (size_t i = 1; i < id_count; i++) {
    if (ids[i].length == ids[i - 1].length &&
        !memcmp(ids[i].bytes, ids[i - 1].bytes, ids[i].length)) {
      found_at(t, ids[i].element, "7.9", 2);
    }
  }
  a->free_fn(a->ctx, ids);
}

void gpdf_ua_each_element(gpdf_Ua * ua,
    void (*each)(gpdf_Ua * ua, const GPDF_Object * element, GPDF_Ref at,
        size_t page, void * context),
    void * context) {
  if (!ua->root) {
    return;
  }
  Tree t;
  memset(&t, 0, sizeof t);
  t.ua = ua;
  list_elements(&t);
  for (size_t i = 0; i < t.count && ua->result == GPDF_OK; i++) {
    each(ua, t.elements[i].dictionary, t.elements[i].at, t.elements[i].page,
        context);
  }
  const GPDF_Allocator * a = ua->doc->allocator;
  a->free_fn(a->ctx, t.elements);
  a->free_fn(a->ctx, t.open);
  a->free_fn(a->ctx, t.scratch);
}

void gpdf_ua_check_tree(gpdf_Ua * ua) {
  if (!ua->root) {
    return;
  }
  Tree t;
  memset(&t, 0, sizeof t);
  t.ua = ua;
  list_elements(&t);
  /* The types first: every rule about one element asks its neighbors'. */
  for (size_t i = 0; i < t.count && ua->result == GPDF_OK; i++) {
    t.elements[i].type =
        gpdf_ua_role(ua,
            gpdf_ua_get(ua, t.elements[i].dictionary, "S"))
            .type;
  }
  if (ua->result == GPDF_OK) {
    check_elements(&t);
  }
  const GPDF_Allocator * a = ua->doc->allocator;
  a->free_fn(a->ctx, t.elements);
  a->free_fn(a->ctx, t.open);
  a->free_fn(a->ctx, t.scratch);
}
