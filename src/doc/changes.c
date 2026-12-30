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
 * What later saves changed after a signature, object by object.
 *
 * First every object is found that is not as signed.  Then the rules walk the
 * catalog, the pages and the form, and claim the objects whose differences
 * they recognize, each with a verdict; an object claimed twice keeps the worse.
 * What the document still refers to and no rule claimed is unclassified.
 */

#include <ghoti.io/pdf/changes.h>
#include <ghoti.io/pdf/page.h>
#include <ghoti.io/pdf/signature.h>
#include <ghoti.io/pdf/source.h>

#include "shared.h"

#include <string.h>

#define DIGEST 32
#define DEPTH 64

enum { SAME = 0, CHANGED, ADDED, REMOVED };

typedef struct {
  GPDF_Doc * now;
  GPDF_Doc * was;
  uint32_t limit;
  uint8_t * state;   /* By object number: SAME and the rest. */
  uint8_t * verdict; /* The worst claimed; NONE for unclaimed. */
  uint8_t * kind;
  uint8_t * seen; /* Scratch of a walk. */
  int permits;
  /* Fields the signatures lock: each a /FieldMDP's or /Lock's parameters. */
  const GPDF_Object * locks[32];
  size_t lock_count;
  bool unread; /* A lock that could not be kept: everything is locked. */
} Changes;

/* A rule's verdict for what level `least` and above allows. */
static GPDF_ChangeVerdict from_level(const Changes * c, int least) {
  return c->permits >= least ? GPDF_CHANGES_PERMITTED
                             : GPDF_CHANGES_NOT_PERMITTED;
}

static bool is_name(const GPDF_Object * object, const char * name) {
  const uint8_t * bytes = NULL;
  size_t length = 0;
  return gpdf_object_name(object, &bytes, &length) == GPDF_OK &&
      length == strlen(name) && !memcmp(bytes, name, length);
}

static uint32_t number_of(const GPDF_Object * value) {
  GPDF_Ref ref = {0, 0};
  return gpdf_object_reference(value, &ref) == GPDF_OK ? ref.number : 0;
}

static uint8_t state_of(const Changes * c, uint32_t number) {
  return number < c->limit ? c->state[number] : SAME;
}

static void claim(Changes * c, uint32_t number, GPDF_ChangeKind kind,
    GPDF_ChangeVerdict verdict) {
  if (number && state_of(c, number) != SAME &&
      verdict > c->verdict[number]) {
    c->verdict[number] = (uint8_t)verdict;
    c->kind[number] = (uint8_t)kind;
  }
}

/* A value followed, in the document as it is or as it was. */
static GPDF_Result follow(
    GPDF_Doc * doc, const GPDF_Object * value, const GPDF_Object ** out) {
  *out = NULL;
  return value ? gpdf_doc_reach(doc, value, out) : GPDF_OK;
}

/* The dictionary of a value: a stream's is its own. */
static const GPDF_Object * dictionary_of(const GPDF_Object * object) {
  return gpdf_object_type(object) == GPDF_OBJECT_STREAM
      ? gpdf_stream_dictionary(object)
      : object;
}

/* How deep two values are compared part by part; deeper ones must be written
 * alike. */
enum { MOST_NESTED = 64 };

static GPDF_Result alike_to(Changes * c, const GPDF_Object * a,
    const GPDF_Object * b, unsigned depth, bool * out);

static GPDF_Result written_alike(Changes * c, const GPDF_Object * a,
    const GPDF_Object * b, bool * out) {
  uint8_t x[DIGEST], y[DIGEST];
  GPDF_Result result = gpdf_object_digest(c->now->allocator, a, x);
  if (result == GPDF_OK) {
    result = gpdf_object_digest(c->now->allocator, b, y);
  }
  *out = result == GPDF_OK && !memcmp(x, y, DIGEST);
  return result;
}

/* Whether a key says how a stream's data is stored. */
static bool is_storage(const uint8_t * key, size_t length) {
  static const char * const STORAGE[] = {
      "Length", "Filter", "DecodeParms", "DL"};
  for (size_t i = 0; i < sizeof STORAGE / sizeof *STORAGE; i++) {
    if (length == strlen(STORAGE[i]) && !memcmp(key, STORAGE[i], length)) {
      return true;
    }
  }
  return false;
}

/* Every entry of `a` must be alike in `b`. */
static GPDF_Result entries_within(Changes * c, const GPDF_Object * a,
    const GPDF_Object * b, bool stream, unsigned depth, bool * out) {
  GPDF_Result result = GPDF_OK;
  for (size_t i = 0;
      result == GPDF_OK && *out && i < gpdf_dictionary_count(a); i++) {
    const uint8_t * key = NULL;
    size_t length = 0;
    if (gpdf_object_name(gpdf_dictionary_key(a, i), &key, &length) !=
            GPDF_OK ||
        (stream && is_storage(key, length))) {
      continue;
    }
    result = alike_to(c, gpdf_dictionary_find_bytes(a, key, length),
        gpdf_dictionary_find_bytes(b, key, length), depth + 1, out);
  }
  return result;
}

/* Whether two streams decode to the same bytes, however each is stored.  One
 * that cannot be decoded to its end must be written as the other is. */
static GPDF_Result same_data(Changes * c, const GPDF_Object * a,
    const GPDF_Object * b, bool * out) {
  GPDF_Decoded x = {0}, y = {0};
  GPDF_Result first = gpdf_doc_stream_decode(c->was, a, &x);
  GPDF_Result second = gpdf_doc_stream_decode(c->now, b, &y);
  GPDF_Result result = GPDF_OK;
  if (first == GPDF_ERR_OOM || second == GPDF_ERR_OOM) {
    result = GPDF_ERR_OOM;
  } else if (first == GPDF_OK && second == GPDF_OK &&
      x.stopped == GPDF_FILTER_NONE && y.stopped == GPDF_FILTER_NONE) {
    *out = x.length == y.length &&
        (!x.length || !memcmp(x.data, y.data, x.length));
  } else {
    result = written_alike(c, a, b, out);
  }
  if (first == GPDF_OK) {
    gpdf_decoded_clear(&x, gpdf_doc_allocator(c->was));
  }
  if (second == GPDF_OK) {
    gpdf_decoded_clear(&y, gpdf_doc_allocator(c->now));
  }
  return result;
}

/* Whether two values mean the same: the order of a dictionary's entries, how
 * a number or string is spelled and how a stream is compressed do not count.
 * What they refer to is compared as an object of its own.  An absent value and
 * the null object are alike. */
static GPDF_Result alike_to(Changes * c, const GPDF_Object * a,
    const GPDF_Object * b, unsigned depth, bool * out) {
  if (!a || !b) {
    const GPDF_Object * other = a ? a : b;
    *out = !other || gpdf_object_type(other) == GPDF_OBJECT_NULL;
    return GPDF_OK;
  }
  const GPDF_ObjectType type = gpdf_object_type(a);
  double m = 0, n = 0;
  if (type != gpdf_object_type(b)) {
    /* 200 and 200.0 are one number. */
    *out = gpdf_object_number(a, &m) == GPDF_OK &&
        gpdf_object_number(b, &n) == GPDF_OK && m == n;
    return GPDF_OK;
  }
  if (depth >= MOST_NESTED) {
    return written_alike(c, a, b, out);
  }
  GPDF_Result result = GPDF_OK;
  *out = true;
  switch (type) {
  case GPDF_OBJECT_ARRAY:
    *out = gpdf_array_count(a) == gpdf_array_count(b);
    for (size_t i = 0;
        result == GPDF_OK && *out && i < gpdf_array_count(a); i++) {
      result = alike_to(
          c, gpdf_array_get(a, i), gpdf_array_get(b, i), depth + 1, out);
    }
    return result;
  case GPDF_OBJECT_DICTIONARY:
  case GPDF_OBJECT_STREAM: {
    const bool stream = type == GPDF_OBJECT_STREAM;
    const GPDF_Object * m_entries = stream ? gpdf_stream_dictionary(a) : a;
    const GPDF_Object * n_entries = stream ? gpdf_stream_dictionary(b) : b;
    result = entries_within(c, m_entries, n_entries, stream, depth, out);
    if (result == GPDF_OK && *out) {
      result = entries_within(c, n_entries, m_entries, stream, depth, out);
    }
    if (result == GPDF_OK && *out && stream) {
      result = same_data(c, a, b, out);
    }
    return result;
  }
  default:
    return written_alike(c, a, b, out);
  }
}

static GPDF_Result alike(Changes * c, const GPDF_Object * a,
    const GPDF_Object * b, bool * out) {
  return alike_to(c, a, b, 0, out);
}

/* Which objects are not as signed. */
static GPDF_Result compare(Changes * c) {
  GPDF_Result result = GPDF_OK;
  for (uint32_t n = 1; result == GPDF_OK && n < c->limit; n++) {
    GPDF_Entry a = {0}, b = {0};
    const bool have_a = gpdf_doc_entry(c->was, n, &a) == GPDF_OK &&
        a.kind != GPDF_ENTRY_FREE;
    const bool have_b = gpdf_doc_entry(c->now, n, &b) == GPDF_OK &&
        b.kind != GPDF_ENTRY_FREE;
    if (!have_a && !have_b) {
      continue;
    }
    if (have_a && have_b && a.kind == GPDF_ENTRY_OFFSET &&
        b.kind == GPDF_ENTRY_OFFSET && a.offset == b.offset &&
        a.generation == b.generation) {
      continue; /* The same bytes of the file. */
    }
    const GPDF_Object * x = NULL;
    const GPDF_Object * y = NULL;
    if (have_a) {
      result = gpdf_doc_resolve(c->was, (GPDF_Ref){n, a.generation}, &x);
    }
    if (result == GPDF_OK && have_b) {
      result = gpdf_doc_resolve(c->now, (GPDF_Ref){n, b.generation}, &y);
    }
    if (result != GPDF_OK) {
      break;
    }
    /* What holds objects and the table is not of the document. */
    const GPDF_Object * type =
        gpdf_dictionary_find(dictionary_of(y ? y : x), "Type");
    if (is_name(type, "ObjStm") || is_name(type, "XRef")) {
      continue;
    }
    if (!have_a || !have_b) {
      c->state[n] = have_b ? ADDED : REMOVED;
    } else if (a.generation != b.generation) {
      c->state[n] = CHANGED;
    } else {
      bool same = false;
      result = alike(c, x, y, &same);
      c->state[n] = same ? SAME : CHANGED;
    }
  }
  return result;
}

/* Walk from a value through the document as it is, claiming what is not as
 * signed: new objects only, or with `altered` also those written again.  Pages
 * and what leads back up are not entered. */
static GPDF_Result cover(Changes * c, const GPDF_Object * value,
    GPDF_ChangeKind kind, GPDF_ChangeVerdict verdict, bool altered,
    unsigned depth) {
  const uint32_t number = number_of(value);
  GPDF_Result result = GPDF_OK;
  if (depth > DEPTH) {
    return GPDF_OK; /* Left unclaimed. */
  }
  if (number) {
    if (number >= c->limit || c->seen[number]) {
      return GPDF_OK;
    }
    c->seen[number] = 1;
    if (!altered && c->state[number] != ADDED) {
      return GPDF_OK;
    }
  }
  const GPDF_Object * object = NULL;
  result = follow(c->now, value, &object);
  if (result != GPDF_OK) {
    return result;
  }
  const GPDF_Object * dictionary = dictionary_of(object);
  const GPDF_Object * type = gpdf_dictionary_find(dictionary, "Type");
  if (number && (is_name(type, "Page") || is_name(type, "Pages"))) {
    return GPDF_OK;
  }
  claim(c, number, kind, verdict);
  for (size_t i = 0;
      result == GPDF_OK && i < gpdf_array_count(dictionary); i++) {
    result = cover(c, gpdf_array_get(dictionary, i), kind, verdict, altered,
        depth + 1);
  }
  for (size_t i = 0;
      result == GPDF_OK && i < gpdf_dictionary_count(dictionary); i++) {
    const GPDF_Object * key = gpdf_dictionary_key(dictionary, i);
    if (!is_name(key, "Parent") && !is_name(key, "P")) {
      result = cover(c, gpdf_dictionary_value(dictionary, i), kind, verdict,
          altered, depth + 1);
    }
  }
  return result;
}

static GPDF_Result claim_tree(Changes * c, const GPDF_Object * value,
    GPDF_ChangeKind kind, GPDF_ChangeVerdict verdict, bool altered) {
  memset(c->seen, 0, c->limit);
  return cover(c, value, kind, verdict, altered, 0);
}

/* Whether anything a value leads to was written again or added. */
static GPDF_Result differs_within(
    Changes * c, const GPDF_Object * value, unsigned depth, bool * out) {
  const uint32_t number = number_of(value);
  if (depth > DEPTH || *out) {
    return GPDF_OK;
  }
  if (number) {
    if (number >= c->limit || c->seen[number]) {
      return GPDF_OK;
    }
    c->seen[number] = 1;
    *out = c->state[number] != SAME;
  }
  const GPDF_Object * object = NULL;
  GPDF_Result result = follow(c->now, value, &object);
  const GPDF_Object * dictionary = dictionary_of(object);
  for (size_t i = 0;
      result == GPDF_OK && i < gpdf_array_count(dictionary); i++) {
    result =
        differs_within(c, gpdf_array_get(dictionary, i), depth + 1, out);
  }
  for (size_t i = 0;
      result == GPDF_OK && i < gpdf_dictionary_count(dictionary); i++) {
    const GPDF_Object * key = gpdf_dictionary_key(dictionary, i);
    if (!is_name(key, "Parent") && !is_name(key, "P")) {
      result = differs_within(
          c, gpdf_dictionary_value(dictionary, i), depth + 1, out);
    }
  }
  return result;
}

/* The union of two dictionaries' keys, one at a time: `index` runs over the
 * first's entries and then those only the second has. */
static bool next_key(const GPDF_Object * a, const GPDF_Object * b,
    size_t * index, const GPDF_Object ** key, const GPDF_Object ** x,
    const GPDF_Object ** y) {
  const size_t first = gpdf_dictionary_count(a);
  const uint8_t * bytes = NULL;
  size_t length = 0;
  while (*index < first + gpdf_dictionary_count(b)) {
    const size_t i = (*index)++;
    *key = i < first ? gpdf_dictionary_key(a, i)
                     : gpdf_dictionary_key(b, i - first);
    if (gpdf_object_name(*key, &bytes, &length) != GPDF_OK) {
      continue;
    }
    if (i >= first && gpdf_dictionary_find_bytes(a, bytes, length)) {
      continue;
    }
    *x = gpdf_dictionary_find_bytes(a, bytes, length);
    *y = gpdf_dictionary_find_bytes(b, bytes, length);
    return true;
  }
  return false;
}

/* Whether an entry differs: as written, or in the object it names. */
static GPDF_Result differs(Changes * c, const GPDF_Object * x,
    const GPDF_Object * y, bool * out) {
  bool same = false;
  GPDF_Result result = alike(c, x, y, &same);
  *out = !same || state_of(c, number_of(y)) != SAME;
  return result;
}

/* ---- The pages --------------------------------------------------------- */

/* Nothing a page draws with may be written again. */
static GPDF_Result page_content(Changes * c, size_t pages) {
  GPDF_Result result = GPDF_OK;
  memset(c->seen, 0, c->limit);
  for (size_t i = 0; result == GPDF_OK && i < pages; i++) {
    GPDF_Page page;
    result = gpdf_doc_page(c->now, i, &page);
    if (result == GPDF_OK) {
      const GPDF_Object * contents =
          gpdf_dictionary_find(page.dictionary, "Contents");
      result = cover(c, contents, GPDF_CHANGE_PAGE,
          GPDF_CHANGES_NOT_PERMITTED, true, 0);
      if (result == GPDF_OK) {
        result = cover(c, page.resources, GPDF_CHANGE_PAGE,
            GPDF_CHANGES_NOT_PERMITTED, true, 0);
      }
    }
  }
  /* The tree's nodes hold what pages inherit. */
  for (uint32_t n = 1; result == GPDF_OK && n < c->limit; n++) {
    if (c->state[n] == CHANGED) {
      const GPDF_Object * object = NULL;
      result = gpdf_doc_resolve(c->now, (GPDF_Ref){n, 0}, &object);
      if (result == GPDF_OK &&
          is_name(gpdf_dictionary_find(object, "Type"), "Pages")) {
        claim(c, n, GPDF_CHANGE_PAGE, GPDF_CHANGES_NOT_PERMITTED);
      }
    }
  }
  return result;
}

static bool is_widget(const GPDF_Object * annotation) {
  return is_name(gpdf_dictionary_find(annotation, "Subtype"), "Widget");
}

/* A field's `key`, its own or a parent's. */
static GPDF_Result inherited(GPDF_Doc * doc, const GPDF_Object * field,
    const char * key, const GPDF_Object ** out) {
  GPDF_Result result = GPDF_OK;
  *out = NULL;
  for (unsigned i = 0; result == GPDF_OK && field && !*out && i < DEPTH; i++) {
    *out = gpdf_dictionary_find(field, key);
    if (!*out) {
      const GPDF_Object * parent = gpdf_dictionary_find(field, "Parent");
      field = NULL;
      if (parent) {
        result = follow(doc, parent, &field);
      }
    }
  }
  return result;
}

static size_t index_of(const GPDF_Object * array, uint32_t number) {
  for (size_t i = 0; i < gpdf_array_count(array); i++) {
    if (number_of(gpdf_array_get(array, i)) == number) {
      return i;
    }
  }
  return SIZE_MAX;
}

/* Whether two arrays of references keep what they share in one order; false
 * too where an item is not a reference and the arrays are not alike. */
static GPDF_Result same_order(Changes * c, const GPDF_Object * was,
    const GPDF_Object * now, bool * out) {
  size_t last = 0;
  bool direct = false;
  *out = true;
  for (size_t i = 0; i < gpdf_array_count(was); i++) {
    direct |= !number_of(gpdf_array_get(was, i));
  }
  for (size_t i = 0; i < gpdf_array_count(now); i++) {
    const uint32_t n = number_of(gpdf_array_get(now, i));
    direct |= !n;
    const size_t at = n ? index_of(was, n) : SIZE_MAX;
    if (at != SIZE_MAX) {
      *out = *out && at >= last;
      last = at + 1;
    }
  }
  if (direct) {
    return alike(c, was, now, out);
  }
  return GPDF_OK;
}

static GPDF_Result raise(GPDF_ChangeVerdict * to, GPDF_ChangeVerdict with) {
  *to = with > *to ? with : *to;
  return GPDF_OK;
}

/* One page's annotations.  `worst` takes what is said of the list. */
static GPDF_Result annotations(Changes * c, const GPDF_Object * was,
    const GPDF_Object * now, GPDF_ChangeVerdict * worst) {
  bool ordered = true;
  GPDF_Result result = same_order(c, was, now, &ordered);
  if (!ordered) {
    raise(worst, GPDF_CHANGES_UNCLASSIFIED);
  }
  for (size_t i = 0; result == GPDF_OK && i < gpdf_array_count(now); i++) {
    const GPDF_Object * item = gpdf_array_get(now, i);
    const uint32_t n = number_of(item);
    const GPDF_Object * annotation = NULL;
    const GPDF_Object * type = NULL;
    if (!n) {
      continue;
    }
    result = follow(c->now, item, &annotation);
    if (result != GPDF_OK) {
      break;
    }
    if (index_of(was, n) == SIZE_MAX) {
      GPDF_ChangeKind kind = GPDF_CHANGE_ANNOTATION;
      GPDF_ChangeVerdict verdict = from_level(c, 3);
      if (is_widget(annotation)) {
        /* A widget arrives only with a new signature field, which the form's
         * rules judge. */
        result = inherited(c->now, annotation, "FT", &type);
        kind = GPDF_CHANGE_SIGNATURE;
        verdict = is_name(type, "Sig") && state_of(c, n) == ADDED
            ? GPDF_CHANGES_PERMITTED
            : GPDF_CHANGES_UNCLASSIFIED;
      }
      raise(worst, verdict);
      claim(c, n, kind, verdict);
      if (result == GPDF_OK && kind == GPDF_CHANGE_ANNOTATION) {
        result = claim_tree(c, item, kind, verdict, false);
      }
    } else if (!is_widget(annotation)) {
      bool within = false;
      memset(c->seen, 0, c->limit);
      result = differs_within(c, item, 0, &within);
      if (result == GPDF_OK && within) {
        raise(worst, from_level(c, 3));
        result = claim_tree(
            c, item, GPDF_CHANGE_ANNOTATION, from_level(c, 3), true);
      }
    }
  }
  for (size_t i = 0; result == GPDF_OK && i < gpdf_array_count(was); i++) {
    const uint32_t n = number_of(gpdf_array_get(was, i));
    if (!n || index_of(now, n) != SIZE_MAX) {
      continue;
    }
    const GPDF_Object * annotation = NULL;
    result = follow(c->was, gpdf_array_get(was, i), &annotation);
    const GPDF_ChangeVerdict verdict = is_widget(annotation)
        ? GPDF_CHANGES_NOT_PERMITTED
        : from_level(c, 3);
    raise(worst, verdict);
    claim(c, n, GPDF_CHANGE_ANNOTATION, verdict);
  }
  return result;
}

static GPDF_Result pages(Changes * c, uint32_t root) {
  size_t before = 0, after = 0;
  GPDF_Result result = gpdf_doc_page_count(c->was, &before);
  if (result == GPDF_OK) {
    result = gpdf_doc_page_count(c->now, &after);
  }
  bool moved = before != after;
  for (size_t i = 0; result == GPDF_OK && !moved && i < after; i++) {
    GPDF_Page a, b;
    result = gpdf_doc_page(c->was, i, &a);
    if (result == GPDF_OK) {
      result = gpdf_doc_page(c->now, i, &b);
    }
    if (result != GPDF_OK) {
      break;
    }
    if (a.ref.number != b.ref.number) {
      moved = true;
      break;
    }
    GPDF_ChangeVerdict worst = GPDF_CHANGES_NONE;
    GPDF_ChangeKind kind = GPDF_CHANGE_ANNOTATION;
    const GPDF_Object * list_a = NULL;
    const GPDF_Object * list_b = NULL;
    size_t index = 0;
    const GPDF_Object * key;
    const GPDF_Object * x;
    const GPDF_Object * y;
    while (result == GPDF_OK &&
        next_key(a.dictionary, b.dictionary, &index, &key, &x, &y)) {
      bool same = false;
      if (is_name(key, "Annots") || is_name(key, "Parent")) {
        continue;
      }
      result = alike(c, x, y, &same);
      if (result == GPDF_OK && !same) {
        raise(&worst, GPDF_CHANGES_NOT_PERMITTED);
        kind = GPDF_CHANGE_PAGE;
      }
    }
    const GPDF_Object * written =
        gpdf_dictionary_find(b.dictionary, "Annots");
    if (result == GPDF_OK) {
      result = follow(c->was,
          gpdf_dictionary_find(a.dictionary, "Annots"), &list_a);
    }
    if (result == GPDF_OK) {
      result = follow(c->now, written, &list_b);
    }
    GPDF_ChangeVerdict list = GPDF_CHANGES_NONE;
    if (result == GPDF_OK) {
      result = annotations(c, list_a, list_b, &list);
    }
    raise(&worst, list);
    /* Written again with nothing of note: a save touched it. */
    raise(&worst, GPDF_CHANGES_PERMITTED);
    claim(c, b.ref.number, kind, worst);
    claim(c, number_of(written), kind,
        list > GPDF_CHANGES_PERMITTED ? list : GPDF_CHANGES_PERMITTED);
  }
  if (moved) {
    claim(c, root, GPDF_CHANGE_PAGE, GPDF_CHANGES_NOT_PERMITTED);
    for (uint32_t n = 1; n < c->limit; n++) {
      if (c->state[n] == REMOVED) {
        claim(c, n, GPDF_CHANGE_PAGE, GPDF_CHANGES_NOT_PERMITTED);
      }
    }
  }
  return result;
}

/* ---- The form ---------------------------------------------------------- */

/* Whether `name`, or a field above it, is among `fields`. */
static GPDF_Result listed(Changes * c, const GPDF_Object * fields,
    const char * name, size_t length, bool * out) {
  GPDF_Result result = GPDF_OK;
  *out = false;
  for (size_t i = 0;
      result == GPDF_OK && !*out && i < gpdf_array_count(fields); i++) {
    const GPDF_Object * item = NULL;
    const char * text = NULL;
    size_t size = 0;
    result = gpdf_doc_item(c->was, fields, i, &item);
    if (result == GPDF_OK &&
        gpdf_object_type(item) == GPDF_OBJECT_STRING) {
      const uint8_t * bytes = NULL;
      result = gpdf_object_string(item, &bytes, &size);
      text = (const char *)bytes;
      *out = text && size <= length && !memcmp(text, name, size) &&
          (size == length || name[size] == '.');
    }
  }
  return result;
}

static GPDF_Result locked(
    Changes * c, const char * name, size_t length, bool * out) {
  GPDF_Result result = GPDF_OK;
  *out = c->unread;
  for (size_t i = 0; result == GPDF_OK && !*out && i < c->lock_count; i++) {
    const GPDF_Object * action = NULL;
    const GPDF_Object * fields = NULL;
    bool among = false;
    result = gpdf_doc_entry_of(c->was, c->locks[i], "Action", &action);
    if (result == GPDF_OK) {
      result = gpdf_doc_entry_of(c->was, c->locks[i], "Fields", &fields);
    }
    if (result == GPDF_OK) {
      result = listed(c, fields, name, length, &among);
    }
    *out = is_name(action, "Include")   ? among
        : is_name(action, "Exclude") ? !among
                                     : true;
  }
  return result;
}

static GPDF_Result keep_lock(Changes * c, const GPDF_Object * parameters) {
  if (gpdf_object_type(parameters) != GPDF_OBJECT_DICTIONARY) {
    return GPDF_OK;
  }
  if (c->lock_count == sizeof c->locks / sizeof c->locks[0]) {
    c->unread = true;
  } else {
    c->locks[c->lock_count++] = parameters;
  }
  return GPDF_OK;
}

/* The level and the locks the signatures of the document as signed set. */
static GPDF_Result rules(Changes * c) {
  size_t count = 0;
  GPDF_Result result = gpdf_doc_signature_count(c->was, &count);
  c->permits = 3;
  for (size_t i = 0; result == GPDF_OK && i < count; i++) {
    GPDF_Signature s;
    GPDF_Field field;
    const GPDF_Object * references = NULL;
    result = gpdf_doc_signature(c->was, i, &s);
    if (result != GPDF_OK) {
      break;
    }
    if (s.permits && s.permits < c->permits) {
      c->permits = s.permits;
    }
    result =
        gpdf_doc_entry_of(c->was, s.dictionary, "Reference", &references);
    for (size_t k = 0;
        result == GPDF_OK && k < gpdf_array_count(references); k++) {
      const GPDF_Object * reference = NULL;
      const GPDF_Object * method = NULL;
      const GPDF_Object * parameters = NULL;
      result = gpdf_doc_item(c->was, references, k, &reference);
      if (result == GPDF_OK) {
        result = gpdf_doc_entry_of(
            c->was, reference, "TransformMethod", &method);
      }
      if (result == GPDF_OK && is_name(method, "FieldMDP")) {
        result = gpdf_doc_entry_of(
            c->was, reference, "TransformParams", &parameters);
        if (result == GPDF_OK) {
          result = keep_lock(c, parameters);
        }
      }
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_field(c->was, s.field, &field);
    }
    if (result == GPDF_OK) {
      const GPDF_Object * lock = NULL;
      result = gpdf_doc_entry_of(c->was, field.dictionary, "Lock", &lock);
      if (result == GPDF_OK) {
        result = keep_lock(c, lock);
      }
    }
  }
  return result;
}

/* Whether a signature's value is a document time-stamp, which every level
 * allows. */
static bool is_time_stamp(const GPDF_Object * value) {
  return is_name(gpdf_dictionary_find(value, "Type"), "DocTimeStamp") ||
      is_name(gpdf_dictionary_find(value, "SubFilter"), "ETSI.RFC3161");
}

/* One field or widget that was in the form as signed. */
static GPDF_Result field(Changes * c, uint32_t n,
    const GPDF_Object * was, const GPDF_Object * now, const char * name,
    size_t length) {
  const GPDF_Object * type = NULL;
  const GPDF_Object * signed_value = NULL;
  const GPDF_Object * value = NULL;
  bool fixed = false;
  GPDF_Result result = inherited(c->was, was, "FT", &type);
  const bool signature = is_name(type, "Sig");
  if (result == GPDF_OK) {
    result = inherited(c->was, was, "V", &signed_value);
  }
  if (result == GPDF_OK) {
    result = locked(c, name, length, &fixed);
  }
  if (result != GPDF_OK) {
    return result;
  }
  /* A signature once made is never altered, nor is a locked field. */
  fixed |= signature && signed_value;
  GPDF_ChangeKind kind =
      signature ? GPDF_CHANGE_SIGNATURE : GPDF_CHANGE_FORM;
  GPDF_ChangeVerdict worst = GPDF_CHANGES_NONE;
  size_t index = 0;
  const GPDF_Object * key;
  const GPDF_Object * x;
  const GPDF_Object * y;
  while (result == GPDF_OK && next_key(was, now, &index, &key, &x, &y)) {
    bool changed = false;
    result = differs(c, x, y, &changed);
    const bool appearance = is_name(key, "AP") || is_name(key, "AS") ||
        is_name(key, "M");
    if (result == GPDF_OK && is_name(key, "AP") && !changed) {
      memset(c->seen, 0, c->limit);
      result = differs_within(c, y, 0, &changed);
    }
    if (result != GPDF_OK || !changed || is_name(key, "Parent") ||
        is_name(key, "Kids")) {
      /* Kids are fields of their own; a changed list of them is below. */
      if (result == GPDF_OK && changed && is_name(key, "Kids")) {
        bool same = false;
        result = alike(c, x, y, &same);
        raise(&worst,
            same ? GPDF_CHANGES_PERMITTED : GPDF_CHANGES_UNCLASSIFIED);
        claim(c, number_of(y), kind, worst);
      }
      continue;
    }
    if (is_name(key, "V")) {
      int least = 2;
      result = follow(c->now, y, &value);
      if (result == GPDF_OK && signature && is_time_stamp(value)) {
        least = 1;
      }
      const GPDF_ChangeVerdict verdict =
          fixed ? GPDF_CHANGES_NOT_PERMITTED : from_level(c, least);
      raise(&worst, verdict);
      if (result == GPDF_OK) {
        result = claim_tree(c, y, kind, verdict, !signature);
        claim(c, number_of(y), kind, verdict);
      }
    } else if (appearance) {
      const GPDF_ChangeVerdict verdict =
          fixed ? GPDF_CHANGES_NOT_PERMITTED : from_level(c, 2);
      raise(&worst, verdict);
      if (result == GPDF_OK) {
        result = claim_tree(c, y, kind, verdict, true);
      }
    } else {
      raise(&worst, GPDF_CHANGES_UNCLASSIFIED);
    }
  }
  raise(&worst, GPDF_CHANGES_PERMITTED);
  claim(c, n, kind, worst);
  return result;
}

/* The fields of the form as signed, and their kids. */
static GPDF_Result fields(Changes * c, const GPDF_Object * list,
    const char * above, size_t above_length, unsigned depth) {
  char name[512];
  GPDF_Result result = GPDF_OK;
  for (size_t i = 0;
      result == GPDF_OK && depth < DEPTH && i < gpdf_array_count(list);
      i++) {
    const uint32_t n = number_of(gpdf_array_get(list, i));
    const GPDF_Object * was = NULL;
    const GPDF_Object * now = NULL;
    const GPDF_Object * part = NULL;
    const GPDF_Object * kids = NULL;
    const uint8_t * bytes = NULL;
    size_t length = 0;
    size_t total = above_length;
    result = follow(c->was, gpdf_array_get(list, i), &was);
    if (result == GPDF_OK && n) {
      result = gpdf_doc_resolve(c->now, (GPDF_Ref){n, 0}, &now);
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_entry_of(c->was, was, "T", &part);
    }
    if (result != GPDF_OK) {
      break;
    }
    memcpy(name, above, above_length);
    if (gpdf_object_string(part, &bytes, &length) == GPDF_OK &&
        total + length + 1 < sizeof name) {
      if (total) {
        name[total++] = '.';
      }
      memcpy(name + total, bytes, length);
      total += length;
    }
    if (n) {
      result = field(c, n, was, now, name, total);
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_entry_of(c->was, was, "Kids", &kids);
    }
    if (result == GPDF_OK) {
      result = fields(c, kids, name, total, depth + 1);
    }
  }
  return result;
}

/* Resources added to the form's default ones, none replaced. */
static GPDF_Result resources(Changes * c, const GPDF_Object * was,
    const GPDF_Object * now, unsigned depth, GPDF_ChangeVerdict * worst) {
  GPDF_Result result = GPDF_OK;
  size_t index = 0;
  const GPDF_Object * key;
  const GPDF_Object * x;
  const GPDF_Object * y;
  while (result == GPDF_OK && next_key(was, now, &index, &key, &x, &y)) {
    bool changed = false;
    result = differs(c, x, y, &changed);
    if (result != GPDF_OK || !changed) {
      continue;
    }
    if (!x) {
      raise(worst, from_level(c, 2));
      result = claim_tree(
          c, y, GPDF_CHANGE_FORM, from_level(c, 2), false);
    } else if (y && depth == 0) {
      /* A category of resources: its names. */
      const GPDF_Object * a = NULL;
      const GPDF_Object * b = NULL;
      result = follow(c->was, x, &a);
      if (result == GPDF_OK) {
        result = follow(c->now, y, &b);
      }
      if (result == GPDF_OK &&
          gpdf_object_type(b) == GPDF_OBJECT_DICTIONARY) {
        result = resources(c, a, b, 1, worst);
        claim(c, number_of(y), GPDF_CHANGE_FORM, from_level(c, 2));
      } else if (result == GPDF_OK) {
        bool same = false;
        result = alike(c, a, b, &same);
        if (!same) {
          raise(worst, GPDF_CHANGES_UNCLASSIFIED);
        }
      }
    } else {
      raise(worst, GPDF_CHANGES_UNCLASSIFIED);
    }
  }
  return result;
}

static GPDF_Result form(Changes * c, const GPDF_Object * catalog_was,
    const GPDF_Object * catalog_now, GPDF_ChangeVerdict * said) {
  const GPDF_Object * written =
      gpdf_dictionary_find(catalog_now, "AcroForm");
  const GPDF_Object * was = NULL;
  const GPDF_Object * now = NULL;
  const GPDF_Object * list_was = NULL;
  const GPDF_Object * list_now = NULL;
  GPDF_Result result =
      gpdf_doc_entry_of(c->was, catalog_was, "AcroForm", &was);
  if (result == GPDF_OK) {
    result = follow(c->now, written, &now);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(c->was, was, "Fields", &list_was);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(c->now, now, "Fields", &list_now);
  }
  if (result == GPDF_OK) {
    result = fields(c, list_was, "", 0, 0);
  }
  if (result != GPDF_OK) {
    return result;
  }
  GPDF_ChangeVerdict worst = GPDF_CHANGES_NONE;
  bool ordered = true;
  result = same_order(c, list_was, list_now, &ordered);
  if (!ordered) {
    raise(&worst, GPDF_CHANGES_UNCLASSIFIED);
  }
  for (size_t i = 0;
      result == GPDF_OK && i < gpdf_array_count(list_was); i++) {
    const uint32_t n = number_of(gpdf_array_get(list_was, i));
    if (n && index_of(list_now, n) == SIZE_MAX) {
      raise(&worst, GPDF_CHANGES_NOT_PERMITTED);
      claim(c, n, GPDF_CHANGE_FORM, GPDF_CHANGES_NOT_PERMITTED);
    }
  }
  for (size_t i = 0;
      result == GPDF_OK && i < gpdf_array_count(list_now); i++) {
    const GPDF_Object * item = gpdf_array_get(list_now, i);
    const uint32_t n = number_of(item);
    const GPDF_Object * added = NULL;
    const GPDF_Object * type = NULL;
    const GPDF_Object * value = NULL;
    if (!n || index_of(list_was, n) != SIZE_MAX) {
      continue;
    }
    result = follow(c->now, item, &added);
    if (result == GPDF_OK) {
      result = inherited(c->now, added, "FT", &type);
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_entry_of(c->now, added, "V", &value);
    }
    if (result != GPDF_OK) {
      break;
    }
    const GPDF_ChangeVerdict verdict =
        !is_name(type, "Sig") || state_of(c, n) != ADDED
        ? GPDF_CHANGES_UNCLASSIFIED
        : from_level(c, is_time_stamp(value) ? 1 : 2);
    raise(&worst, verdict);
    claim(c, n, GPDF_CHANGE_SIGNATURE, verdict);
    result = claim_tree(c, item, GPDF_CHANGE_SIGNATURE, verdict, false);
  }
  size_t index = 0;
  const GPDF_Object * key;
  const GPDF_Object * x;
  const GPDF_Object * y;
  while (result == GPDF_OK && next_key(was, now, &index, &key, &x, &y)) {
    bool changed = false;
    if (is_name(key, "Fields")) {
      claim(c, number_of(y), GPDF_CHANGE_SIGNATURE,
          worst > GPDF_CHANGES_PERMITTED ? worst : GPDF_CHANGES_PERMITTED);
      continue;
    }
    result = differs(c, x, y, &changed);
    if (result != GPDF_OK || !changed || is_name(key, "SigFlags")) {
      claim(c, number_of(y), GPDF_CHANGE_SIGNATURE, GPDF_CHANGES_PERMITTED);
      continue;
    }
    if (is_name(key, "DR")) {
      const GPDF_Object * a = NULL;
      const GPDF_Object * b = NULL;
      result = follow(c->was, x, &a);
      if (result == GPDF_OK) {
        result = follow(c->now, y, &b);
      }
      GPDF_ChangeVerdict said_of = GPDF_CHANGES_PERMITTED;
      if (result == GPDF_OK) {
        result = resources(c, a, b, 0, &said_of);
      }
      claim(c, number_of(y), GPDF_CHANGE_FORM, said_of);
      raise(&worst, said_of);
    } else {
      raise(&worst, GPDF_CHANGES_UNCLASSIFIED);
    }
  }
  claim(c, number_of(written), GPDF_CHANGE_SIGNATURE,
      worst > GPDF_CHANGES_PERMITTED ? worst : GPDF_CHANGES_PERMITTED);
  raise(said, worst);
  return result;
}

/* ---- The whole --------------------------------------------------------- */

static GPDF_Result judge(Changes * c) {
  const GPDF_Object * trailer = gpdf_doc_trailer(c->now);
  const GPDF_Object * root = gpdf_dictionary_find(trailer, "Root");
  const uint32_t number = number_of(root);
  const GPDF_Object * was = NULL;
  const GPDF_Object * now = NULL;
  size_t count = 0;
  GPDF_Result result = rules(c);
  if (result == GPDF_OK) {
    result = gpdf_doc_page_count(c->now, &count);
  }
  if (result == GPDF_OK) {
    result = page_content(c, count);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_catalog(c->was, &was);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_catalog(c->now, &now);
  }
  if (result != GPDF_OK) {
    return result;
  }
  GPDF_ChangeVerdict worst = GPDF_CHANGES_NONE;
  GPDF_ChangeKind kind = GPDF_CHANGE_OTHER;
  if (number != number_of(gpdf_dictionary_find(
                    gpdf_doc_trailer(c->was), "Root"))) {
    raise(&worst, GPDF_CHANGES_UNCLASSIFIED);
  }
  result = claim_tree(c, gpdf_dictionary_find(trailer, "Info"),
      GPDF_CHANGE_METADATA, GPDF_CHANGES_PERMITTED, true);
  if (result == GPDF_OK) {
    result = pages(c, number);
  }
  if (result == GPDF_OK) {
    result = form(c, was, now, &worst);
  }
  size_t index = 0;
  const GPDF_Object * key;
  const GPDF_Object * x;
  const GPDF_Object * y;
  while (result == GPDF_OK && next_key(was, now, &index, &key, &x, &y)) {
    bool changed = false;
    if (is_name(key, "AcroForm")) {
      continue;
    }
    result = differs(c, x, y, &changed);
    if (result != GPDF_OK) {
      break;
    }
    if (is_name(key, "DSS")) {
      /* Evidence may be added to at every level, not taken away. */
      memset(c->seen, 0, c->limit);
      result = differs_within(c, y, 0, &changed);
      if (result == GPDF_OK && changed) {
        const GPDF_ChangeVerdict verdict =
            y ? GPDF_CHANGES_PERMITTED : GPDF_CHANGES_NOT_PERMITTED;
        raise(&worst, verdict);
        result =
            claim_tree(c, y, GPDF_CHANGE_EVIDENCE, verdict, true);
      }
    } else if (is_name(key, "Metadata") || is_name(key, "Version") ||
        is_name(key, "Extensions")) {
      if (result == GPDF_OK && changed) {
        raise(&worst, GPDF_CHANGES_PERMITTED);
        result = claim_tree(
            c, y, GPDF_CHANGE_METADATA, GPDF_CHANGES_PERMITTED, true);
      }
    } else if (!is_name(key, "Pages")) {
      bool same = false;
      result = alike(c, x, y, &same);
      if (!same) {
        raise(&worst, GPDF_CHANGES_UNCLASSIFIED);
      }
    }
  }
  raise(&worst, GPDF_CHANGES_PERMITTED);
  claim(c, number, kind, worst);
  /* A difference in a dictionary that was not itself an object written again
   * would be a difference in one that is, so nothing is lost here. */
  return result;
}

/* What the document as it is refers to, from its trailer: a bit a number. */
static GPDF_Result referred(
    Changes * c, const GPDF_Object * from, uint8_t * bits) {
  const GPDF_Allocator * a = c->now->allocator;
  const size_t room = (size_t)c->limit + 1;
  uint32_t * queue = a->malloc_fn(a->ctx, room * sizeof *queue);
  const GPDF_Object * direct[DEPTH * 8];
  size_t head = 0, tail = 0, stacked = 0;
  GPDF_Result result = queue ? GPDF_OK : GPDF_ERR_OOM;
  if (result == GPDF_OK) {
    direct[stacked++] = from;
  }
  while (result == GPDF_OK && (stacked || head < tail)) {
    const GPDF_Object * value = NULL;
    if (stacked) {
      value = direct[--stacked];
    } else {
      result =
          gpdf_doc_resolve(c->now, (GPDF_Ref){queue[head++], 0}, &value);
      if (result != GPDF_OK) {
        break;
      }
    }
    /* Values written inside one another are gone through in place; the parse
     * bounds how deep they nest. */
    const GPDF_Object * dictionary = dictionary_of(value);
    const size_t items = gpdf_array_count(dictionary);
    const size_t total = items + gpdf_dictionary_count(dictionary);
    for (size_t i = 0; result == GPDF_OK && i < total; i++) {
      const GPDF_Object * inner = i < items
          ? gpdf_array_get(dictionary, i)
          : gpdf_dictionary_value(dictionary, i - items);
      const uint32_t n = number_of(inner);
      if (n) {
        if (n < c->limit && !bits[n]) {
          bits[n] = 1;
          queue[tail++] = n;
        }
      } else if (gpdf_object_type(inner) == GPDF_OBJECT_ARRAY ||
          gpdf_object_type(inner) == GPDF_OBJECT_DICTIONARY) {
        if (stacked == sizeof direct / sizeof direct[0]) {
          result = GPDF_ERR_LIMIT;
        } else {
          direct[stacked++] = inner;
        }
      }
    }
  }
  a->free_fn(a->ctx, queue);
  return result;
}

static GPDF_Result report(Changes * c, GPDF_ChangeReport * out) {
  const GPDF_Allocator * a = c->now->allocator;
  uint8_t * bits = a->calloc_fn(a->ctx, (size_t)c->limit + 1, 1);
  GPDF_Result result = bits ? GPDF_OK : GPDF_ERR_OOM;
  if (result == GPDF_OK) {
    result = referred(c, gpdf_doc_trailer(c->now), bits);
  }
  if (result == GPDF_OK) {
    out->changes = a->calloc_fn(a->ctx, c->limit, sizeof *out->changes);
    result = out->changes ? GPDF_OK : GPDF_ERR_OOM;
  }
  for (uint32_t n = 1; result == GPDF_OK && n < c->limit; n++) {
    if (c->state[n] == SAME || (!c->verdict[n] && !bits[n])) {
      continue; /* As signed, or nothing leads to it. */
    }
    GPDF_Change * change = &out->changes[out->count++];
    change->object = n;
    change->kind = (GPDF_ChangeKind)c->kind[n];
    change->verdict = c->verdict[n]
        ? (GPDF_ChangeVerdict)c->verdict[n]
        : GPDF_CHANGES_UNCLASSIFIED;
    raise(&out->verdict, change->verdict);
  }
  a->free_fn(a->ctx, bits);
  return result;
}

GPDF_Result gpdf_doc_signature_changes(GPDF_Doc * doc, size_t index,
    const char * password, size_t length, GPDF_ChangeReport * out) {
  if (out) {
    memset(out, 0, sizeof *out);
  }
  if (!doc || !out || (length && !password)) {
    return GPDF_ERR_INVALID;
  }
  GPDF_SignatureReport signature;
  GPDF_Result result = gpdf_doc_signature_verify(doc, index, &signature);
  if (result != GPDF_OK) {
    return result;
  }
  const uint32_t unsound = signature.problems &
      (GPDF_SIGNATURE_BYTE_RANGE | GPDF_SIGNATURE_GAP |
          GPDF_SIGNATURE_REPAIRED);
  const uint64_t covered = signature.covered;
  const bool whole = signature.whole_file;
  gpdf_signature_report_clear(doc, &signature);
  out->permits = 3;
  if (unsound) {
    out->verdict = GPDF_CHANGES_UNCLASSIFIED;
    return GPDF_OK;
  }

  const GPDF_Allocator * a = doc->allocator;
  Changes c = {0};
  GPDF_Source * slice = NULL;
  GPDF_LoadOptions options = {0};
  options.limits = &doc->limits;
  options.password = password;
  options.password_length = length;
  c.now = doc;
  result = gpdf_source_create_slice(a, doc->source, covered, &slice);
  if (result == GPDF_OK) {
    result = gpdf_doc_load(a, slice, &options, &c.was);
  }
  if (result == GPDF_OK && gpdf_doc_is_repaired(c.was)) {
    result = GPDF_ERR_FORMAT;
  }
  if (result == GPDF_OK) {
    const uint32_t x = gpdf_doc_object_limit(c.was);
    const uint32_t y = gpdf_doc_object_limit(doc);
    c.limit = x > y ? x : y;
    c.state = a->calloc_fn(a->ctx, (size_t)c.limit + 1, 4);
    result = c.state ? GPDF_OK : GPDF_ERR_OOM;
  }
  if (result == GPDF_OK) {
    c.verdict = c.state + c.limit;
    c.kind = c.verdict + c.limit;
    c.seen = c.kind + c.limit;
    result = whole ? rules(&c) : compare(&c);
  }
  if (result == GPDF_OK && !whole) {
    result = judge(&c);
  }
  if (result == GPDF_OK && !whole) {
    result = report(&c, out);
  }
  if (result == GPDF_OK) {
    out->permits = c.permits;
  }
  a->free_fn(a->ctx, c.state);
  gpdf_doc_free(c.was);
  gpdf_source_destroy(slice);
  /* A file that cannot be read as signed, or as it is, cannot be judged. */
  if (result == GPDF_ERR_FORMAT || result == GPDF_ERR_CORRUPT ||
      result == GPDF_ERR_MISMATCH) {
    gpdf_change_report_clear(doc, out);
    out->permits = 3;
    out->verdict = GPDF_CHANGES_UNCLASSIFIED;
    return GPDF_OK;
  }
  if (result != GPDF_OK) {
    gpdf_change_report_clear(doc, out);
  }
  return result;
}

void gpdf_change_report_clear(GPDF_Doc * doc, GPDF_ChangeReport * report) {
  if (doc && report) {
    doc->allocator->free_fn(doc->allocator->ctx, report->changes);
    memset(report, 0, sizeof *report);
  }
}
