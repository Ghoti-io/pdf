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
 * PDF/UA-2's rules about the structure tree.  An element's type is that of its
 * namespace, followed through role maps; Div, Part and NonStruct show what
 * they hold to what holds them.  Which type may hold which is a table, written
 * by tools/ua2/containment.py.
 */

#include "check_ua_tree.h"
#include "pdfa_internal.h"
#include <ghoti.io/pdf/page.h>
#include <stdlib.h>
#include <string.h>

#include "check_ua2_matrix.inc"

#define MOST_MAPPED 32
#define MOST_ABOVE 256

/* ---- Structure types and namespaces ------------------------------------ */

typedef enum { NS_DEFAULT, NS_SECOND, NS_MATHML, NS_OTHER } Kind;

typedef struct {
  const uint8_t * name;
  size_t length;
  const GPDF_Object * space; /* The namespace dictionary, or NULL. */
  Kind kind;
  const uint8_t * uri;
  size_t uri_length;
} Name;

static bool equals(const uint8_t * bytes, size_t length, const char * text) {
  return strlen(text) == length && !memcmp(bytes, text, length);
}

/* The namespace `space` names; the default one for none. */
static void enter(gpdf_Ua * ua, Name * n, const GPDF_Object * space) {
  n->space = NULL;
  n->kind = NS_DEFAULT;
  n->uri = NULL;
  n->uri_length = 0;
  if (gpdf_object_type(space) != GPDF_OBJECT_DICTIONARY) {
    return;
  }
  n->space = space;
  const GPDF_Object * uri = gpdf_ua_get(ua, space, "NS");
  if (gpdf_object_string(uri, &n->uri, &n->uri_length) != GPDF_OK) {
    return;
  }
  n->kind = equals(n->uri, n->uri_length, "http://iso.org/pdf/ssn")
      ? NS_DEFAULT
      : equals(n->uri, n->uri_length, "http://iso.org/pdf2/ssn") ? NS_SECOND
      : equals(n->uri, n->uri_length, "http://www.w3.org/1998/Math/MathML")
      ? NS_MATHML
      : NS_OTHER;
}

static bool same_space(const Name * a, const Name * b) {
  return a->kind == b->kind &&
      (a->kind != NS_OTHER ||
          (a->uri_length == b->uri_length &&
              !memcmp(a->uri, b->uri, a->uri_length)));
}

static bool same_text(const Name * a, const Name * b) {
  return a->length == b->length && !memcmp(a->name, b->name, a->length);
}

/* The standard type a name is in its own namespace, or UA_NONE. */
static gpdf_UaType standard(const Name * n) {
  static const struct {
    const char * name;
    gpdf_UaType type;
    bool first, second; /* Of PDF 1.7's namespace, and of PDF 2.0's. */
  } types[] = {{"Document", UA_DOCUMENT, true, true},
      {"DocumentFragment", UA_DOCUMENTFRAGMENT, false, true},
      {"Part", UA_PART, true, true}, {"Art", UA_ART, true, false},
      {"Sect", UA_SECT, true, true}, {"Div", UA_DIV, true, true},
      {"BlockQuote", UA_BLOCKQUOTE, true, false},
      {"Aside", UA_ASIDE, false, true}, {"Caption", UA_CAPTION, true, true},
      {"TOC", UA_TOC, true, false}, {"TOCI", UA_TOCI, true, false},
      {"Index", UA_INDEX, true, false},
      {"NonStruct", UA_NONSTRUCT, true, true},
      {"Private", UA_PRIVATE, true, false}, {"Title", UA_TITLE, false, true},
      {"FENote", UA_FENOTE, false, true}, {"Sub", UA_SUB, false, true},
      {"P", UA_P, true, true}, {"H", UA_H, true, true},
      {"L", UA_L, true, true}, {"LI", UA_LI, true, true},
      {"Lbl", UA_LBL, true, true}, {"LBody", UA_LBODY, true, true},
      {"Table", UA_TABLE, true, true}, {"TR", UA_TR, true, true},
      {"TH", UA_TH, true, true}, {"TD", UA_TD, true, true},
      {"THead", UA_THEAD, true, true}, {"TBody", UA_TBODY, true, true},
      {"TFoot", UA_TFOOT, true, true}, {"Span", UA_SPAN, true, true},
      {"Em", UA_EM, false, true}, {"Strong", UA_STRONG, false, true},
      {"Quote", UA_QUOTE, true, false}, {"Note", UA_NOTE, true, false},
      {"Reference", UA_REFERENCE, true, false},
      {"BibEntry", UA_BIBENTRY, true, false}, {"Code", UA_CODE, true, false},
      {"Link", UA_LINK, true, true}, {"Annot", UA_ANNOT, true, true},
      {"Ruby", UA_RUBY, true, true}, {"RB", UA_RB, true, true},
      {"RT", UA_RT, true, true}, {"RP", UA_RP, true, true},
      {"Warichu", UA_WARICHU, true, true}, {"WT", UA_WT, true, true},
      {"WP", UA_WP, true, true}, {"Figure", UA_FIGURE, true, true},
      {"Formula", UA_FORMULA, true, true}, {"Form", UA_FORM, true, true},
      {"Artifact", UA_ARTIFACT, false, true}};
  if (n->kind == NS_MATHML) {
    return UA_MATHML;
  }
  if (n->kind == NS_OTHER) {
    return UA_NONE;
  }
  const bool second = n->kind == NS_SECOND;
  for (size_t i = 0; i < sizeof types / sizeof types[0]; i++) {
    if ((second ? types[i].second : types[i].first) &&
        equals(n->name, n->length, types[i].name)) {
      return types[i].type;
    }
  }
  /* Hn: any number past PDF 1.7's six in PDF 2.0, with no leading zero. */
  if (n->length >= 2 && n->name[0] == 'H' && n->name[1] != '0') {
    size_t i = 1;
    while (i < n->length && n->name[i] >= '0' && n->name[i] <= '9') {
      i++;
    }
    if (i == n->length) {
      if (n->length == 2 && n->name[1] <= '6') {
        return (gpdf_UaType)(UA_H1 + n->name[1] - '1');
      }
      return second ? UA_HN : UA_NONE;
    }
  }
  return UA_NONE;
}

/* What the role map of the structure tree, or of a namespace, gives a name;
 * false for nothing.  `declared` says it was the namespace's. */
static bool mapped(gpdf_Ua * ua, const Name * from, Name * to,
    bool * declared) {
  *declared = false;
  if (from->space) {
    const GPDF_Object * map = gpdf_ua_get(ua, from->space, "RoleMapNS");
    const GPDF_Object * value = gpdf_ua_resolve(ua,
        gpdf_object_type(map) == GPDF_OBJECT_DICTIONARY
            ? gpdf_dictionary_find_bytes(map, from->name, from->length)
            : NULL);
    if (value) {
      *declared = true;
      const GPDF_Object * space = NULL;
      if (gpdf_object_type(value) == GPDF_OBJECT_ARRAY) {
        if (gpdf_array_count(value) < 2) {
          return false;
        }
        space = gpdf_ua_resolve(ua, gpdf_array_get(value, 1));
        value = gpdf_ua_resolve(ua, gpdf_array_get(value, 0));
      }
      if (gpdf_object_name(value, &to->name, &to->length) != GPDF_OK) {
        return false;
      }
      enter(ua, to, space);
      return true;
    }
    if (from->kind != NS_DEFAULT) {
      return false;
    }
  }
  const GPDF_Object * value = gpdf_ua_resolve(ua,
      ua->role_map
          ? gpdf_dictionary_find_bytes(
                ua->role_map, from->name, from->length)
          : NULL);
  if (gpdf_object_name(value, &to->name, &to->length) != GPDF_OK) {
    return false;
  }
  enter(ua, to, NULL);
  return true;
}

gpdf_Ua2Role gpdf_ua2_role(gpdf_Ua * ua, const GPDF_Object * element) {
  gpdf_Ua2Role role = {UA_NONE, false, false, false, false, false};
  Name names[MOST_MAPPED + 1];
  if (gpdf_object_name(gpdf_ua_get(ua, element, "S"), &names[0].name,
          &names[0].length) != GPDF_OK) {
    role.nonstandard = true;
    return role;
  }
  enter(ua, &names[0], gpdf_ua_get(ua, element, "NS"));
  const gpdf_UaType own = standard(&names[0]);
  gpdf_UaType reached = UA_NONE;
  bool reached_second = false;
  bool leaves = false; /* The first step is to no standard type. */
  for (int i = 0; i < MOST_MAPPED; i++) {
    bool declared = false;
    if (!mapped(ua, &names[i], &names[i + 1], &declared)) {
      break;
    }
    const bool stays = same_space(&names[i], &names[i + 1]) &&
        !same_text(&names[i], &names[i + 1]);
    /* A namespace's role map that leads back to it, at once or through
     * another, under a different name. */
    for (int k = 0; declared && k <= i; k++) {
      role.same = role.same ||
          (names[k].space && same_space(&names[k], &names[i + 1]) &&
              !same_text(&names[k], &names[i + 1]));
    }
    bool seen = false;
    for (int k = 0; k <= i && !seen; k++) {
      seen = same_text(&names[k], &names[i + 1]) &&
          same_space(&names[k], &names[i + 1]);
    }
    const gpdf_UaType to = standard(&names[i + 1]);
    if (!i) {
      leaves = to == UA_NONE;
    }
    /* The first standard type on the way is what is meant. */
    if (reached == UA_NONE && to != UA_NONE && !seen) {
      reached = to;
      reached_second = names[i + 1].kind == NS_SECOND;
    }
    if (seen) {
      /* A circle closed within a namespace, reached from an element with a
       * namespace of its own, is told as that and not as a circle. */
      role.circular = !(stays && names[0].space);
      break;
    }
  }
  role.remapped = own != UA_NONE && leaves && reached == UA_NONE;
  /* A standard name mapped away from the standard ones is no type at all,
   * which is all that is said of it. */
  role.type = reached != UA_NONE ? reached : role.remapped ? UA_NONE : own;
  role.second = reached != UA_NONE ? reached_second
                                   : names[0].kind == NS_SECOND;
  role.nonstandard =
      role.type == UA_NONE && !role.circular && !role.remapped;
  return role;
}

/* ---- What holds what --------------------------------------------------- */

static void found_at(
    gpdf_UaTree * t, size_t index, const char * clause, int test) {
  const gpdf_UaNode * e = &t->elements[index];
  gpdf_ua_found(t->ua, clause, test, e->at, e->page);
}

/* A rule of the containment table. */
static void found_pair(
    gpdf_UaTree * t, size_t index, uint16_t rule) {
  const bool root = index == SIZE_MAX;
  const GPDF_Ref none = {0, 0};
  if (!gpdf_check_found_ua2(t->ua->report, (size_t)rule - 1,
          root ? none : t->elements[index].at,
          root ? GPDF_NO_PAGE : t->elements[index].page)) {
    t->ua->result = GPDF_ERR_OOM;
  }
}

static bool inline_type(gpdf_UaType type) {
  return type == UA_SPAN || type == UA_EM || type == UA_STRONG ||
      type == UA_SUB || type == UA_RUBY || type == UA_RB ||
      type == UA_RT || type == UA_RP || type == UA_WARICHU ||
      type == UA_WT || type == UA_WP;
}

/* What an element, or the root, holds: each kid, those of grouping elements
 * also in their places. */
typedef struct {
  uint32_t count[UA2_COLUMNS];
  bool content;
  bool inlined;
} Held;

static void count_kid(
    gpdf_UaTree * t, Held * held, size_t parent, unsigned column, size_t at) {
  const gpdf_UaNode * kid = &t->elements[at];
  const unsigned c = COLUMN[kid->type < UA2_TYPES && kid->type >= 0
          ? kid->type
          : UA_ROOT];
  if (kid->type >= 0 && c) {
    held->count[c]++;
    if (CELLS[column][c].never && held->count[c] == 1) {
      found_pair(t, parent, CELLS[column][c].never);
    }
  }
  held->inlined = held->inlined || inline_type(kid->type);
  held->content = held->content ||
      (gpdf_ua_grouping(kid->type) && kid->content);
}

/* Count the kids of `parent`, SIZE_MAX for the root, and report what its
 * column of the table refuses. */
static void holds(gpdf_UaTree * t, size_t parent) {
  const bool root = parent == SIZE_MAX;
  const gpdf_UaType type = root ? UA_ROOT : t->elements[parent].type;
  /* An element of no standard type has no column. */
  const unsigned column = type >= 0 ? COLUMN[type] : 0;
  if (!column) {
    return;
  }
  Held held;
  memset(&held, 0, sizeof held);
  held.content = root ? t->root_content : t->elements[parent].content;
  size_t at = root ? (t->count ? 0 : SIZE_MAX)
                   : (t->elements[parent].first ? t->elements[parent].first
                                                : SIZE_MAX);
  while (at != SIZE_MAX) {
    const gpdf_UaNode * kid = &t->elements[at];
    count_kid(t, &held, parent, column, at);
    if (gpdf_ua_grouping(kid->type) && kid->first) {
      at = kid->first;
      continue;
    }
    while (at != SIZE_MAX && !t->elements[at].next) {
      /* The root's kids are not chained to each other. */
      const size_t up = t->elements[at].parent;
      if (up == parent) {
        break;
      }
      at = up;
    }
    if (at != SIZE_MAX && t->elements[at].next) {
      at = t->elements[at].next;
    }
    else if (root && at != SIZE_MAX) {
      for (at++; at < t->count && t->elements[at].parent != SIZE_MAX; at++) {
      }
      at = at < t->count ? at : SIZE_MAX;
    }
    else {
      at = SIZE_MAX;
    }
  }
  const bool mixed = held.content || held.inlined;
  for (unsigned c = 1; c < UA2_COLUMNS; c++) {
    if (mixed && CELLS[column][c].inlined) {
      if (held.count[c]) {
        found_pair(t, parent, CELLS[column][c].inlined);
      }
    }
    else if (CELLS[column][c].once && held.count[c] > 1) {
      found_pair(t, parent, CELLS[column][c].once);
    }
    /* The root holds exactly one Document. */
    if (root && CELLS[column][c].once && !held.count[c]) {
      found_pair(t, parent, CELLS[column][c].once);
    }
  }
  if (held.content && CONTENT[column]) {
    found_pair(t, parent, CONTENT[column]);
  }
  if (!root && t->elements[parent].type == UA_LI && held.content) {
    found_at(t, parent, "8.2.5.25", 2);
  }
}

/* The kids of an element with those of grouping elements in their places, and
 * without the ones of no type, into `scratch` from `mark`. */
static size_t listed(gpdf_UaTree * t, size_t index) {
  const size_t mark = t->scratch_count;
  gpdf_ua_children(t, index);
  size_t kept = mark;
  for (size_t i = mark; i < t->scratch_count; i++) {
    if (t->elements[t->scratch[i]].type != UA_NONE) {
      t->scratch[kept++] = t->scratch[i];
    }
  }
  t->scratch_count = kept;
  return mark;
}

/* The root holds one Document, of PDF 2.0's namespace. */
static void root_document(gpdf_UaTree * t) {
  size_t count = 0, only = SIZE_MAX;
  bool alone = true;
  for (size_t i = 0; i < t->count && t->ua->result == GPDF_OK; i++) {
    if (t->elements[i].parent != SIZE_MAX) {
      continue;
    }
    size_t at = i;
    /* A grouping element shows its kids; an empty one shows none. */
    t->scratch_count = 0;
    if (gpdf_ua_grouping(t->elements[i].type)) {
      gpdf_ua_children(t, i);
    }
    else {
      gpdf_ua_scratch(t, at);
    }
    for (size_t k = 0; k < t->scratch_count; k++) {
      if (t->elements[t->scratch[k]].type != UA_NONE) {
        count++;
        only = t->scratch[k];
        alone = alone && t->elements[only].type == UA_DOCUMENT;
      }
    }
  }
  const GPDF_Ref none = {0, 0};
  if (count != 1 || !alone) {
    gpdf_ua_found(t->ua, "8.2.5.2", 1, none, GPDF_NO_PAGE);
  }
  else if (!gpdf_ua2_role(t->ua, t->elements[only].dictionary).second) {
    found_at(t, only, "8.2.5.2", 2);
  }
}

/* A caption is the first or the last of what its element holds; Ruby and
 * Warichu hold their parts in one order. */
static void order(gpdf_UaTree * t, size_t index) {
  t->scratch_count = 0;
  const size_t mark = listed(t, index);
  const size_t count = t->scratch_count - mark;
  const size_t * kids = t->scratch ? t->scratch + mark : NULL;
  for (size_t i = 1; i + 1 < count; i++) {
    if (t->elements[kids[i]].type == UA_CAPTION) {
      found_at(t, index, "8.2.5.27", 1);
      break;
    }
  }
  const gpdf_UaType type = t->elements[index].type;
  if (type == UA_RUBY) {
    const bool two = count == 2 && t->elements[kids[0]].type == UA_RB &&
        t->elements[kids[1]].type == UA_RT;
    const bool four = count == 4 && t->elements[kids[0]].type == UA_RB &&
        t->elements[kids[1]].type == UA_RP &&
        t->elements[kids[2]].type == UA_RT &&
        t->elements[kids[3]].type == UA_RP;
    if (!two && !four) {
      found_at(t, index, "8.2.5.23", 1);
    }
  }
  if (type == UA_WARICHU &&
      !(count == 3 && t->elements[kids[0]].type == UA_WP &&
          t->elements[kids[1]].type == UA_WT &&
          t->elements[kids[2]].type == UA_WP)) {
    found_at(t, index, "8.2.5.24", 1);
  }
}

/* A list whose items are labeled says how it numbers them. */
static void list(gpdf_UaTree * t, size_t index) {
  t->scratch_count = 0;
  (void)listed(t, index);
  const size_t items = t->scratch_count;
  bool labeled = false;
  for (size_t i = 0; i < items && !labeled; i++) {
    const size_t item = t->scratch[i];
    if (t->elements[item].type != UA_LI) {
      continue;
    }
    const size_t mark = listed(t, item);
    for (size_t k = mark; k < t->scratch_count; k++) {
      labeled = labeled || t->elements[t->scratch[k]].type == UA_LBL;
    }
    t->scratch_count = mark;
  }
  const GPDF_Object * numbering = gpdf_ua_attribute(
      t->ua, t->elements[index].dictionary, "List", "ListNumbering");
  if (labeled &&
      (gpdf_object_type(numbering) != GPDF_OBJECT_NAME ||
          gpdf_name_is(numbering, "None"))) {
    found_at(t, index, "8.2.5.25", 1);
  }
}

/* ---- Tables ------------------------------------------------------------ */

typedef struct {
  const uint8_t * bytes;
  size_t length;
} Id;

static int by_bytes(const void * a, const void * b) {
  const Id * x = a;
  const Id * y = b;
  const size_t n = x->length < y->length ? x->length : y->length;
  const int c = n ? memcmp(x->bytes, y->bytes, n) : 0;
  return c ? c : x->length < y->length ? -1 : x->length > y->length;
}

#define HEADS_COLUMN 1u
#define HEADS_ROW 2u

/* What a TH heads: as its Scope says, or else as its place does. */
static unsigned scope(
    gpdf_UaTree * t, const gpdf_UaCell * c, bool * unscoped) {
  const GPDF_Object * value = gpdf_ua_attribute(
      t->ua, t->elements[c->element].dictionary, "Table", "Scope");
  if (gpdf_object_type(value) == GPDF_OBJECT_NAME) {
    return gpdf_name_is(value, "Column") ? HEADS_COLUMN
        : gpdf_name_is(value, "Row")     ? HEADS_ROW
        : gpdf_name_is(value, "Both")    ? HEADS_COLUMN | HEADS_ROW
                                         : 0;
  }
  *unscoped = true;
  return !c->row && c->column ? HEADS_COLUMN
      : c->row && !c->column  ? HEADS_ROW
                              : HEADS_COLUMN | HEADS_ROW;
}

/* Which cells head each TD, where a TH does not say what it heads: a TD is
 * connected by naming IDs of TH cells, all of them known, or by a TH above it
 * that heads its column or one to its left that heads its row.  The first cell
 * of the table needs none. */
static void headers(gpdf_UaTree * t, const gpdf_UaTable * table) {
  size_t wide = 0, high = 0;
  for (size_t i = 0; i < table->count; i++) {
    const gpdf_UaCell * c = &table->cells[i];
    wide = c->column + c->columns > wide ? c->column + c->columns : wide;
    high = c->row + c->rows > high ? c->row + c->rows : high;
  }
  if (!wide || !high || wide > GPDF_UA_MOST_CELLS ||
      high > GPDF_UA_MOST_CELLS) {
    return;
  }
  const GPDF_Allocator * a = t->ua->doc->allocator;
  /* The first row under a column's header, and the first column after a
   * row's. */
  size_t * under = a->malloc_fn(a->ctx, (wide + high) * sizeof *under);
  if (!under) {
    t->ua->result = GPDF_ERR_OOM;
    return;
  }
  size_t * after = under + wide;
  for (size_t i = 0; i < wide + high; i++) {
    under[i] = SIZE_MAX;
  }
  Id * ids = NULL;
  size_t count = 0, capacity = 0;
  bool unscoped = false;
  for (size_t i = 0; i < table->count && t->ua->result == GPDF_OK; i++) {
    const gpdf_UaCell * c = &table->cells[i];
    if (t->elements[c->element].type != UA_TH) {
      continue;
    }
    const unsigned heads = scope(t, c, &unscoped);
    for (size_t k = c->column;
        (heads & HEADS_COLUMN) && k < c->column + c->columns; k++) {
      under[k] = c->row < under[k] ? c->row : under[k];
    }
    for (size_t r = c->row; (heads & HEADS_ROW) && r < c->row + c->rows;
        r++) {
      after[r] = c->column < after[r] ? c->column : after[r];
    }
    Id id = {NULL, 0};
    id.bytes = gpdf_ua_string(t->ua,
        gpdf_ua_entry(t->elements[c->element].dictionary, "ID"), &id.length);
    if (id.bytes &&
        gpdf_ua_grown(t, &ids, &capacity, count, sizeof *ids)) {
      ids[count++] = id;
    }
  }
  if (count) {
    qsort(ids, count, sizeof *ids, by_bytes);
  }
  for (size_t i = 0;
      unscoped && i < table->count && t->ua->result == GPDF_OK; i++) {
    const gpdf_UaCell * c = &table->cells[i];
    if (t->elements[c->element].type != UA_TD || (!c->row && !c->column)) {
      continue;
    }
    const GPDF_Object * named = gpdf_ua_attribute(
        t->ua, t->elements[c->element].dictionary, "Table", "Headers");
    size_t known = 0, unknown = 0;
    for (size_t k = 0; k < gpdf_array_count(named); k++) {
      Id wanted = {NULL, 0};
      wanted.bytes = gpdf_ua_string(
          t->ua, gpdf_array_get(named, k), &wanted.length);
      if (!wanted.bytes) {
        continue;
      }
      if (count &&
          bsearch(&wanted, ids, count, sizeof *ids, by_bytes)) {
        known++;
      }
      else {
        unknown++;
      }
    }
    bool connected = known && !unknown;
    for (size_t k = c->column; !connected && k < c->column + c->columns; k++) {
      connected = under[k] < c->row;
    }
    for (size_t r = c->row; !connected && r < c->row + c->rows; r++) {
      connected = after[r] < c->column;
    }
    if (!connected) {
      found_at(t, c->element, "8.2.5.26", unknown ? 6 : 5);
      break;
    }
  }
  a->free_fn(a->ctx, ids);
  a->free_fn(a->ctx, under);
}

/* A table's shape, one finding; then, of one that is a rectangle, its
 * headers. */
static void table(gpdf_UaTree * t, size_t index) {
  static const int tests[] = {[GPDF_UA_LONGER] = 3, [GPDF_UA_TALLER] = 2,
      [GPDF_UA_OVERLAP] = 1, [GPDF_UA_SHORTER] = 4};
  gpdf_UaTable table;
  memset(&table, 0, sizeof table);
  t->scratch_count = 0;
  gpdf_ua_gather(t, &table, index);
  if (t->ua->result == GPDF_OK) {
    const gpdf_UaShape shape = gpdf_ua_geometry(t, &table, true);
    if (shape.flaw != GPDF_UA_SQUARE) {
      found_at(t, index, "8.2.5.26", tests[shape.flaw]);
    }
    else if (shape.laid) {
      headers(t, &table);
    }
  }
  gpdf_ua_table_end(t, &table);
}

/* ---- References between elements --------------------------------------- */

typedef struct {
  uint32_t from, to;
  size_t element; /* Of `from`. */
} Pair;

static int by_pair(const void * a, const void * b) {
  const Pair * x = a;
  const Pair * y = b;
  if (x->from != y->from) {
    return x->from < y->from ? -1 : 1;
  }
  return x->to < y->to ? -1 : x->to > y->to;
}

typedef struct {
  uint32_t number;
  size_t element;
} Numbered;

static int by_number(const void * a, const void * b) {
  const Numbered * x = a;
  const Numbered * y = b;
  return x->number < y->number ? -1 : x->number > y->number;
}

/* A footnote or endnote and what refers to it refer to each other. */
static void references(gpdf_UaTree * t) {
  const GPDF_Allocator * a = t->ua->doc->allocator;
  Pair * pairs = NULL;
  size_t count = 0, capacity = 0;
  Numbered * notes = NULL;
  size_t note_count = 0, note_capacity = 0;
  for (size_t i = 0; i < t->count && t->ua->result == GPDF_OK; i++) {
    const gpdf_UaNode * e = &t->elements[i];
    if (e->type == UA_FENOTE && e->own.number &&
        gpdf_ua_grown(
            t, &notes, &note_capacity, note_count, sizeof *notes)) {
      notes[note_count++] = (Numbered){e->own.number, i};
    }
    const GPDF_Object * ref = gpdf_ua_get(t->ua, e->dictionary, "Ref");
    for (size_t k = 0; k < gpdf_array_count(ref); k++) {
      GPDF_Ref to = {0, 0};
      if (gpdf_object_reference(gpdf_array_get(ref, k), &to) == GPDF_OK &&
          gpdf_ua_grown(t, &pairs, &capacity, count, sizeof *pairs)) {
        pairs[count++] = (Pair){e->own.number, to.number, i};
      }
    }
  }
  if (count) {
    qsort(pairs, count, sizeof *pairs, by_pair);
  }
  if (note_count) {
    qsort(notes, note_count, sizeof *notes, by_number);
  }
  for (size_t i = 0; i < count && t->ua->result == GPDF_OK; i++) {
    const Pair back = {pairs[i].to, pairs[i].from, 0};
    if (pairs[i].from &&
        bsearch(&back, pairs, count, sizeof *pairs, by_pair)) {
      continue;
    }
    if (t->elements[pairs[i].element].type == UA_FENOTE) {
      found_at(t, pairs[i].element, "8.2.5.14", 3);
    }
    const Numbered wanted = {pairs[i].to, 0};
    const Numbered * note = note_count
        ? bsearch(&wanted, notes, note_count, sizeof *notes, by_number)
        : NULL;
    if (note) {
      found_at(t, note->element, "8.2.5.14", 2);
    }
  }
  a->free_fn(a->ctx, pairs);
  a->free_fn(a->ctx, notes);
}

/* ---- Each element ------------------------------------------------------ */

/* What an element says of itself. */
static void own_entries(gpdf_UaTree * t, size_t index) {
  gpdf_UaNode * e = &t->elements[index];
  const GPDF_Object * d = e->dictionary;
  if (!gpdf_dictionary_find(d, "P")) {
    found_at(t, index, "8.2.1", 2);
  }
  const gpdf_Ua2Role role = gpdf_ua2_role(t->ua, d);
  e->type = role.type;
  if (role.nonstandard) {
    found_at(t, index, "8.2.4", 1);
  }
  if (role.circular) {
    found_at(t, index, "8.2.4", 2);
  }
  if (role.same) {
    found_at(t, index, "8.2.4", 3);
  }
  if (role.remapped) {
    found_at(t, index, "8.2.4", 4);
  }
  (void)gpdf_ua_language(t->ua, d, e->at, e->page);
  static const char * const texts[] = {"ActualText", "Alt"};
  for (int i = 0; i < 2; i++) {
    if (gpdf_pdfa_private_use(gpdf_ua_get(t->ua, d, texts[i]))) {
      found_at(t, index, "8.4.3", 2 + i);
    }
  }
}

/* A Form element holds at most one widget. */
static void form_element(gpdf_UaTree * t, size_t index) {
  const GPDF_Object * kids =
      gpdf_ua_get(t->ua, t->elements[index].dictionary, "K");
  const bool many = gpdf_object_type(kids) == GPDF_OBJECT_ARRAY;
  const size_t count = many ? gpdf_array_count(kids) : kids != NULL;
  size_t widgets = 0;
  for (size_t i = 0; i < count && widgets < 2; i++) {
    const GPDF_Object * kid = many
        ? gpdf_ua_resolve(t->ua, gpdf_array_get(kids, i))
        : kids;
    widgets += gpdf_name_is(gpdf_ua_get(t->ua, kid, "Type"), "OBJR") &&
        gpdf_name_is(
            gpdf_ua_get(t->ua, gpdf_ua_get(t->ua, kid, "Obj"), "Subtype"),
            "Widget");
  }
  if (widgets > 1) {
    found_at(t, index, "8.10.1", 2);
  }
}

static void element(gpdf_UaTree * t, size_t index, const bool * refers,
    const bool * mathematical) {
  const gpdf_UaType type = t->elements[index].type;
  const GPDF_Object * d = t->elements[index].dictionary;
  holds(t, index);
  order(t, index);
  if (type == UA_H) {
    found_at(t, index, "8.2.5.12", 1);
  }
  else if (type == UA_NOTE) {
    found_at(t, index, "8.2.5.14", 1);
  }
  else if (type == UA_FENOTE) {
    const GPDF_Object * kind =
        gpdf_ua_attribute(t->ua, d, "FENote", "NoteType");
    if (gpdf_object_type(kind) == GPDF_OBJECT_NAME &&
        !gpdf_name_is(kind, "Footnote") && !gpdf_name_is(kind, "Endnote") &&
        !gpdf_name_is(kind, "None")) {
      found_at(t, index, "8.2.5.14", 4);
    }
  }
  else if (type == UA_FIGURE) {
    if (gpdf_object_type(gpdf_ua_get(t->ua, d, "Alt")) !=
            GPDF_OBJECT_STRING &&
        gpdf_object_type(gpdf_ua_get(t->ua, d, "ActualText")) !=
            GPDF_OBJECT_STRING) {
      found_at(t, index, "8.2.5.28.2", 1);
    }
  }
  else if (type == UA_L) {
    list(t, index);
  }
  else if (type == UA_TABLE) {
    table(t, index);
  }
  else if (type == UA_FORM) {
    form_element(t, index);
  }
  else if (type == UA_TOCI && !refers[index]) {
    found_at(t, index, "8.2.5.8", 1);
  }
  else if (type == UA_MATHML && !mathematical[index]) {
    found_at(t, index, "8.2.5.29", 1);
  }
}

static void check_elements(gpdf_UaTree * t) {
  const GPDF_Allocator * a = t->ua->doc->allocator;
  for (size_t i = 0; i < t->count && t->ua->result == GPDF_OK; i++) {
    own_entries(t, i);
  }
  /* For each element: whether it or one below it has a Ref, and whether a
   * formula or an element of MathML is above it. */
  bool * refers = t->count
      ? a->calloc_fn(a->ctx, t->count, 2 * sizeof *refers)
      : NULL;
  if (t->count && !refers) {
    t->ua->result = GPDF_ERR_OOM;
    return;
  }
  bool * mathematical = refers ? refers + t->count : NULL;
  for (size_t i = t->count; i-- > 0 && t->ua->result == GPDF_OK;) {
    refers[i] = refers[i] ||
        gpdf_ua_get(t->ua, t->elements[i].dictionary, "Ref");
    const size_t up = t->elements[i].parent;
    if (up != SIZE_MAX) {
      refers[up] = refers[up] || refers[i];
    }
  }
  for (size_t i = 0; i < t->count; i++) {
    const size_t up = t->elements[i].parent;
    mathematical[i] = up != SIZE_MAX &&
        (mathematical[up] || t->elements[up].type == UA_FORMULA ||
            t->elements[up].type == UA_MATHML);
  }
  holds(t, SIZE_MAX);
  root_document(t);
  for (size_t i = 0; i < t->count && t->ua->result == GPDF_OK; i++) {
    element(t, i, refers, mathematical);
  }
  if (t->ua->result == GPDF_OK) {
    references(t);
  }
  a->free_fn(a->ctx, refers);
}

void gpdf_ua2_check_tree(gpdf_Ua * ua) {
  if (!ua->root) {
    return;
  }
  gpdf_UaTree t;
  memset(&t, 0, sizeof t);
  t.ua = ua;
  gpdf_ua_list(&t);
  if (ua->result == GPDF_OK) {
    check_elements(&t);
  }
  gpdf_ua_tree_end(&t);
}
