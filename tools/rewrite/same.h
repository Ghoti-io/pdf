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
 * @file same.h
 *
 * Whether two documents hold the same object graph under their `/Root` and
 * `/Info`, however the objects are numbered: what a full rewrite must keep.
 * A stream's `/Length` is not part of it.  Where one file has a filter and the
 * other had none, as after compressing, the data is compared decoded.
 *
 * Shared by the tests, the fuzzer and the check over the sample files.  It uses
 * only the public interface.
 */

#ifndef GHOTI_IO_GPDF_TOOLS_REWRITE_SAME_H
#define GHOTI_IO_GPDF_TOOLS_REWRITE_SAME_H

#include <ghoti.io/pdf/pdf.h>

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

typedef struct gpdf_Pair {
  const GPDF_Object * a;
  const GPDF_Object * b;
} gpdf_Pair;

typedef struct gpdf_Same {
  GPDF_Doc * a;
  GPDF_Doc * b;
  uint32_t * to_b; /* By number in `a`. */
  uint32_t * to_a; /* By number in `b`. */
  uint32_t a_limit;
  uint32_t b_limit;
  gpdf_Pair * stack;
  size_t depth;
  size_t capacity;
  const char * why; /* What differed, or NULL. */
  uint32_t at;      /* The object of `b` it was in. */
} gpdf_Same;

static inline bool gpdf_same_push(
    gpdf_Same * s, const GPDF_Object * a, const GPDF_Object * b) {
  if (s->depth == s->capacity) {
    size_t grown = s->capacity ? s->capacity * 2 : 64;
    gpdf_Pair * moved =
        (gpdf_Pair *)realloc(s->stack, grown * sizeof *moved);
    if (!moved) {
      s->why = "out of memory";
      return false;
    }
    s->stack = moved;
    s->capacity = grown;
  }
  s->stack[s->depth].a = a;
  s->stack[s->depth].b = b;
  s->depth++;
  return true;
}

static inline bool gpdf_same_bytes(
    const void * a, size_t a_length, const void * b, size_t b_length) {
  return a_length == b_length && (!a_length || !memcmp(a, b, a_length));
}

static inline bool gpdf_same_name(const GPDF_Object * name, const char * text) {
  const uint8_t * bytes = NULL;
  size_t length = 0;
  return gpdf_object_name(name, &bytes, &length) == GPDF_OK &&
      gpdf_same_bytes(bytes, length, text, strlen(text));
}

/* What a reference names; the null object where it cannot be read. */
static inline const GPDF_Object * gpdf_same_follow(
    GPDF_Doc * doc, const GPDF_Object * object) {
  GPDF_Ref ref;
  const GPDF_Object * found = NULL;
  if (gpdf_object_reference(object, &ref) != GPDF_OK) {
    return object;
  }
  return gpdf_doc_resolve(doc, ref, &found) == GPDF_OK ? found : NULL;
}

static inline bool gpdf_same_null(const GPDF_Object * object) {
  return !object || gpdf_object_type(object) == GPDF_OBJECT_NULL;
}

/* Whether a later entry has this one's key: a file is written without it. */
static inline bool gpdf_same_repeated(
    const GPDF_Object * dictionary, size_t i) {
  const uint8_t * one = NULL;
  size_t one_length = 0;
  size_t j;
  gpdf_object_name(gpdf_dictionary_key(dictionary, i), &one, &one_length);
  for (j = i + 1; j < gpdf_dictionary_count(dictionary); j++) {
    const uint8_t * other = NULL;
    size_t other_length = 0;
    gpdf_object_name(
        gpdf_dictionary_key(dictionary, j), &other, &other_length);
    if (one_length == other_length && !memcmp(one, other, one_length)) {
      return true;
    }
  }
  return false;
}

/* The next entry of a stream's dictionary that is compared. */
static inline size_t gpdf_same_entry(
    const GPDF_Object * dictionary, size_t i, bool stream, bool recoded) {
  for (; i < gpdf_dictionary_count(dictionary); i++) {
    const GPDF_Object * key = gpdf_dictionary_key(dictionary, i);
    if (!gpdf_same_repeated(dictionary, i) &&
        !(stream && gpdf_same_name(key, "Length")) &&
        !(recoded &&
            (gpdf_same_name(key, "Filter") ||
                gpdf_same_name(key, "DecodeParms")))) {
      break;
    }
  }
  return i;
}

static inline bool gpdf_same_dictionaries(gpdf_Same * s, const GPDF_Object * a,
    const GPDF_Object * b, bool stream, bool recoded) {
  size_t i = 0;
  size_t j = 0;
  for (;;) {
    const uint8_t * one = NULL;
    const uint8_t * other = NULL;
    size_t one_length = 0;
    size_t other_length = 0;
    i = gpdf_same_entry(a, i, stream, recoded);
    j = gpdf_same_entry(b, j, stream, recoded);
    if (i == gpdf_dictionary_count(a) || j == gpdf_dictionary_count(b)) {
      if (i != gpdf_dictionary_count(a) || j != gpdf_dictionary_count(b)) {
        s->why = "a dictionary's size";
        return false;
      }
      return true;
    }
    gpdf_object_name(gpdf_dictionary_key(a, i), &one, &one_length);
    gpdf_object_name(gpdf_dictionary_key(b, j), &other, &other_length);
    if (!gpdf_same_bytes(one, one_length, other, other_length)) {
      s->why = "a key";
      return false;
    }
    if (!gpdf_same_push(
            s, gpdf_dictionary_value(a, i), gpdf_dictionary_value(b, j))) {
      return false;
    }
    i++;
    j++;
  }
}

static inline bool gpdf_same_streams(
    gpdf_Same * s, const GPDF_Object * a, const GPDF_Object * b) {
  const GPDF_Object * da = gpdf_stream_dictionary(a);
  const GPDF_Object * db = gpdf_stream_dictionary(b);
  const uint8_t * one = NULL;
  const uint8_t * other = NULL;
  size_t one_length = 0;
  size_t other_length = 0;
  const GPDF_Object * filter = gpdf_dictionary_find(da, "Filter");
  const GPDF_Object * after = gpdf_dictionary_find(db, "Filter");
  /* No filter is one absent, naming nothing, or an empty list. */
  const GPDF_Object * before =
      filter ? gpdf_same_follow(s->a, filter) : NULL;
  bool recoded = (gpdf_same_null(before) ||
                     (gpdf_object_type(before) == GPDF_OBJECT_ARRAY &&
                         !gpdf_array_count(before))) &&
      gpdf_same_name(after, "FlateDecode");
  GPDF_Decoded decoded;

  memset(&decoded, 0, sizeof decoded);
  gpdf_stream_data(a, &one, &one_length);
  gpdf_stream_data(b, &other, &other_length);
  if (recoded) {
    if (gpdf_stream_decode(b, NULL, &decoded) != GPDF_OK) {
      s->why = "compressed data does not decode";
      return false;
    }
    other = decoded.data;
    other_length = decoded.length;
  }
  if (!gpdf_same_bytes(one, one_length, other, other_length)) {
    s->why = "stream data";
  }
  gpdf_decoded_clear(&decoded, NULL);
  return !s->why && gpdf_same_dictionaries(s, da, db, true, recoded);
}

/* Compare two values, leaving their parts on the stack. */
static inline bool gpdf_same_values(
    gpdf_Same * s, const GPDF_Object * a, const GPDF_Object * b) {
  GPDF_Ref ra;
  GPDF_Ref rb;
  bool a_ref = gpdf_object_reference(a, &ra) == GPDF_OK;
  bool b_ref = gpdf_object_reference(b, &rb) == GPDF_OK;

  if (a_ref && b_ref) {
    if (ra.number >= s->a_limit) {
      a = gpdf_same_follow(s->a, a); /* Names nothing. */
    } else if (s->to_b[ra.number]) {
      if (s->to_b[ra.number] != rb.number) {
        s->why = "one object became two";
      }
      return !s->why;
    } else if (rb.number >= s->b_limit || s->to_a[rb.number]) {
      s->why = "two objects became one";
      return false;
    } else {
      s->to_b[ra.number] = rb.number;
      s->to_a[rb.number] = ra.number;
      s->at = rb.number;
    }
  }
  a = a ? gpdf_same_follow(s->a, a) : NULL;
  b = gpdf_same_follow(s->b, b);
  /* An object that is a reference to nothing is written as null. */
  if (a && gpdf_object_type(a) == GPDF_OBJECT_REFERENCE &&
      gpdf_same_null(b) && gpdf_same_null(gpdf_same_follow(s->a, a))) {
    a = NULL;
  }
  if (gpdf_same_null(a) || gpdf_same_null(b)) {
    if (gpdf_same_null(a) != gpdf_same_null(b)) {
      s->why = "null on one side";
    }
    return !s->why;
  }
  if (gpdf_object_type(a) != gpdf_object_type(b)) {
    s->why = "a type";
    return false;
  }
  switch (gpdf_object_type(a)) {
  case GPDF_OBJECT_ARRAY: {
    size_t i;
    if (gpdf_array_count(a) != gpdf_array_count(b)) {
      s->why = "an array's size";
      return false;
    }
    for (i = 0; i < gpdf_array_count(a); i++) {
      if (!gpdf_same_push(s, gpdf_array_get(a, i), gpdf_array_get(b, i))) {
        return false;
      }
    }
    return true;
  }
  case GPDF_OBJECT_DICTIONARY:
    return gpdf_same_dictionaries(s, a, b, false, false);
  case GPDF_OBJECT_STREAM:
    return gpdf_same_streams(s, a, b);
  case GPDF_OBJECT_REFERENCE:
    /* An object that is itself a reference. */
    return gpdf_same_push(s, a, b);
  default: {
    char * one = NULL;
    char * other = NULL;
    size_t one_length = 0;
    size_t other_length = 0;
    if (gpdf_object_dump(NULL, a, &one, &one_length) != GPDF_OK ||
        gpdf_object_dump(NULL, b, &other, &other_length) != GPDF_OK ||
        !gpdf_same_bytes(one, one_length, other, other_length)) {
      s->why = "a value";
    }
    free(one);
    free(other);
    return !s->why;
  }
  }
}

/*
 * NULL when the graphs are the same, else what differed, with `*at` the object
 * of `b` last entered.  Neither document may trim or be saved meanwhile.
 */
static inline const char * gpdf_same_graph(
    GPDF_Doc * a, GPDF_Doc * b, uint32_t * at) {
  static const char * const KEYS[] = {"Root", "Info"};
  gpdf_Same s;
  int k;

  memset(&s, 0, sizeof s);
  s.a = a;
  s.b = b;
  s.a_limit = gpdf_doc_object_limit(a);
  s.b_limit = gpdf_doc_object_limit(b);
  s.to_b = (uint32_t *)calloc(s.a_limit ? s.a_limit : 1, sizeof *s.to_b);
  s.to_a = (uint32_t *)calloc(s.b_limit ? s.b_limit : 1, sizeof *s.to_a);
  if (!s.to_b || !s.to_a) {
    s.why = "out of memory";
  }
  for (k = 0; !s.why && k < 2; k++) {
    const GPDF_Object * va =
        gpdf_dictionary_find(gpdf_doc_trailer(a), KEYS[k]);
    const GPDF_Object * vb =
        gpdf_dictionary_find(gpdf_doc_trailer(b), KEYS[k]);
    GPDF_Ref ra;
    /* An `/Info` that is neither is not kept. */
    if (k && va && gpdf_object_type(va) != GPDF_OBJECT_REFERENCE &&
        gpdf_object_type(va) != GPDF_OBJECT_DICTIONARY) {
      va = NULL;
    }
    /* Nor is one that names nothing. */
    if (va && !vb && gpdf_object_reference(va, &ra) == GPDF_OK &&
        gpdf_same_null(gpdf_same_follow(a, va))) {
      va = NULL;
    }
    if (!va != !vb) {
      s.why = "a trailer entry";
    } else if (va) {
      gpdf_same_push(&s, va, vb);
    }
    while (!s.why && s.depth) {
      gpdf_Pair pair = s.stack[--s.depth];
      gpdf_same_values(&s, pair.a, pair.b);
    }
  }
  if (at) {
    *at = s.at;
  }
  free(s.stack);
  free(s.to_b);
  free(s.to_a);
  return s.why;
}

#endif // GHOTI_IO_GPDF_TOOLS_REWRITE_SAME_H
