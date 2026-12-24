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
 * @file object.c
 *
 * Making objects and reading them.
 */

#include "internal.h"

#include <stdlib.h>
#include <string.h>

int gpdf_bytes_compare(const uint8_t * a, size_t a_length, const uint8_t * b,
    size_t b_length) {
  size_t n = a_length < b_length ? a_length : b_length;
  int c = n ? memcmp(a, b, n) : 0;
  if (c) {
    return c;
  }
  return a_length < b_length ? -1 : a_length > b_length;
}

/** A new, zeroed object of a kind. */
static GPDF_Result make(GPDF_Arena * arena, GPDF_ObjectType type,
    const GPDF_Object ** out, GPDF_Object ** made) {
  GPDF_Object * object;
  if (!arena || !out) {
    return GPDF_ERR_INVALID;
  }
  object = gpdf_arena_alloc(arena, sizeof *object);
  if (!object) {
    return GPDF_ERR_OOM;
  }
  memset(object, 0, sizeof *object);
  object->type = type;
  *made = object;
  return GPDF_OK;
}

#define MAKE(kind)                                                             \
  GPDF_Object * object;                                                        \
  GPDF_Result result = make(arena, kind, out, &object);                        \
  if (result != GPDF_OK) {                                                     \
    return result;                                                             \
  }

GPDF_Result gpdf_object_new_null(GPDF_Arena * arena,
    const GPDF_Object ** out) {
  MAKE(GPDF_OBJECT_NULL);
  *out = object;
  return GPDF_OK;
}

GPDF_Result gpdf_object_new_boolean(GPDF_Arena * arena, bool value,
    const GPDF_Object ** out) {
  MAKE(GPDF_OBJECT_BOOLEAN);
  object->as.boolean = value;
  *out = object;
  return GPDF_OK;
}

GPDF_Result gpdf_object_new_integer(GPDF_Arena * arena, int64_t value,
    const GPDF_Object ** out) {
  MAKE(GPDF_OBJECT_INTEGER);
  object->as.integer = value;
  *out = object;
  return GPDF_OK;
}

GPDF_Result gpdf_object_new_real(GPDF_Arena * arena, double value,
    const GPDF_Object ** out) {
  /* False for an infinity and for a NaN. */
  if (!(value - value == 0.0)) {
    return GPDF_ERR_INVALID;
  }
  MAKE(GPDF_OBJECT_REAL);
  object->as.real = value;
  *out = object;
  return GPDF_OK;
}

static GPDF_Result new_text(GPDF_Arena * arena, GPDF_ObjectType type,
    const void * bytes, size_t length, const GPDF_Object ** out) {
  uint8_t * copy;
  if ((!bytes && length) || length == SIZE_MAX) {
    return GPDF_ERR_INVALID;
  }
  MAKE(type);
  copy = gpdf_arena_alloc(arena, length + 1);
  if (!copy) {
    return GPDF_ERR_OOM;
  }
  if (length) {
    memcpy(copy, bytes, length);
  }
  copy[length] = 0;
  object->as.text.bytes = copy;
  object->as.text.length = length;
  *out = object;
  return GPDF_OK;
}

GPDF_Result gpdf_object_new_string(GPDF_Arena * arena, const void * bytes,
    size_t length, const GPDF_Object ** out) {
  return new_text(arena, GPDF_OBJECT_STRING, bytes, length, out);
}

GPDF_Result gpdf_object_new_name(GPDF_Arena * arena, const void * bytes,
    size_t length, const GPDF_Object ** out) {
  return new_text(arena, GPDF_OBJECT_NAME, bytes, length, out);
}

GPDF_Result gpdf_object_new_reference(GPDF_Arena * arena, GPDF_Ref ref,
    const GPDF_Object ** out) {
  MAKE(GPDF_OBJECT_REFERENCE);
  object->as.ref = ref;
  *out = object;
  return GPDF_OK;
}

/** Copy a list of parts, refusing a NULL among them. */
static GPDF_Result copy_parts(GPDF_Arena * arena,
    const GPDF_Object * const * parts, size_t count,
    const GPDF_Object * const ** out) {
  const GPDF_Object ** copy;
  *out = NULL;
  if (!count) {
    return GPDF_OK;
  }
  if (!parts || count > SIZE_MAX / sizeof *copy) {
    return GPDF_ERR_INVALID;
  }
  for (size_t i = 0; i < count; i++) {
    if (!parts[i]) {
      return GPDF_ERR_INVALID;
    }
  }
  copy = gpdf_arena_alloc(arena, count * sizeof *copy);
  if (!copy) {
    return GPDF_ERR_OOM;
  }
  memcpy(copy, parts, count * sizeof *copy);
  *out = copy;
  return GPDF_OK;
}

GPDF_Result gpdf_object_new_array(GPDF_Arena * arena,
    const GPDF_Object * const * items, size_t count,
    const GPDF_Object ** out) {
  MAKE(GPDF_OBJECT_ARRAY);
  result = copy_parts(arena, items, count, &object->as.array.items);
  if (result != GPDF_OK) {
    return result;
  }
  object->as.array.count = count;
  *out = object;
  return GPDF_OK;
}

static int compare_keys(const void * a, const void * b) {
  const gpdf_KeyIndex * x = a;
  const gpdf_KeyIndex * y = b;
  int c = gpdf_bytes_compare(x->bytes, x->length, y->bytes, y->length);
  if (c) {
    return c;
  }
  return x->index < y->index ? -1 : x->index > y->index;
}

GPDF_Result gpdf_object_new_dictionary(GPDF_Arena * arena,
    const GPDF_Object * const * keys, const GPDF_Object * const * values,
    size_t count, const GPDF_Object ** out) {
  gpdf_KeyIndex * order = NULL;
  MAKE(GPDF_OBJECT_DICTIONARY);
  result = copy_parts(arena, keys, count, &object->as.dictionary.keys);
  if (result == GPDF_OK) {
    result = copy_parts(arena, values, count, &object->as.dictionary.values);
  }
  if (result != GPDF_OK) {
    return result;
  }
  if (count) {
    if (count > SIZE_MAX / sizeof *order) {
      return GPDF_ERR_INVALID;
    }
    order = gpdf_arena_alloc(arena, count * sizeof *order);
    if (!order) {
      return GPDF_ERR_OOM;
    }
    for (size_t i = 0; i < count; i++) {
      if (keys[i]->type != GPDF_OBJECT_NAME) {
        return GPDF_ERR_INVALID;
      }
      order[i].bytes = keys[i]->as.text.bytes;
      order[i].length = keys[i]->as.text.length;
      order[i].index = i;
    }
    qsort(order, count, sizeof *order, compare_keys);
  }
  object->as.dictionary.order = order;
  object->as.dictionary.count = count;
  *out = object;
  return GPDF_OK;
}

GPDF_Result gpdf_object_new_stream(GPDF_Arena * arena,
    const GPDF_Object * dictionary, const void * data, size_t length,
    const GPDF_Object ** out) {
  uint8_t * copy;
  if (!dictionary || dictionary->type != GPDF_OBJECT_DICTIONARY ||
      (!data && length) || length == SIZE_MAX) {
    return GPDF_ERR_INVALID;
  }
  MAKE(GPDF_OBJECT_STREAM);
  copy = gpdf_arena_alloc(arena, length + 1);
  if (!copy) {
    return GPDF_ERR_OOM;
  }
  if (length) {
    memcpy(copy, data, length);
  }
  copy[length] = 0;
  object->as.stream.dictionary = dictionary;
  object->as.stream.bytes = copy;
  object->as.stream.length = length;
  *out = object;
  return GPDF_OK;
}

/* The parts of a list, copied. */
static GPDF_Result deep_parts(GPDF_Arena * arena,
    const GPDF_Object * const * parts, size_t count, unsigned depth,
    const GPDF_Object * const ** out) {
  const GPDF_Object ** copy = NULL;
  if (count) {
    copy = gpdf_arena_alloc(arena, count * sizeof *copy);
    if (!copy) {
      return GPDF_ERR_OOM;
    }
  }
  for (size_t i = 0; i < count; i++) {
    GPDF_Result result = gpdf_object_copy(arena, parts[i], depth, &copy[i]);
    if (result != GPDF_OK) {
      return result;
    }
  }
  *out = copy;
  return GPDF_OK;
}

GPDF_Result gpdf_object_copy(GPDF_Arena * arena, const GPDF_Object * source,
    unsigned depth, const GPDF_Object ** out) {
  gpdf_KeyIndex * order;
  size_t count;
  MAKE(source->type);
  *object = *source;
  switch (source->type) {
  case GPDF_OBJECT_STRING:
  case GPDF_OBJECT_NAME:
    return new_text(
        arena, source->type, source->as.text.bytes, source->as.text.length, out);
  case GPDF_OBJECT_ARRAY:
    if (!depth) {
      return GPDF_ERR_LIMIT;
    }
    result = deep_parts(arena, source->as.array.items, source->as.array.count,
        depth - 1, &object->as.array.items);
    break;
  case GPDF_OBJECT_DICTIONARY:
    if (!depth) {
      return GPDF_ERR_LIMIT;
    }
    count = source->as.dictionary.count;
    result = deep_parts(arena, source->as.dictionary.keys, count, depth - 1,
        &object->as.dictionary.keys);
    if (result == GPDF_OK) {
      result = deep_parts(arena, source->as.dictionary.values, count,
          depth - 1, &object->as.dictionary.values);
    }
    if (result == GPDF_OK && count) {
      order = gpdf_arena_alloc(arena, count * sizeof *order);
      if (!order) {
        return GPDF_ERR_OOM;
      }
      /* The same order, over the bytes of the new keys. */
      for (size_t i = 0; i < count; i++) {
        order[i].index = source->as.dictionary.order[i].index;
        order[i].bytes =
            object->as.dictionary.keys[order[i].index]->as.text.bytes;
        order[i].length = source->as.dictionary.order[i].length;
      }
      object->as.dictionary.order = order;
    }
    break;
  case GPDF_OBJECT_STREAM: {
    const GPDF_Object * dictionary = NULL;
    result = gpdf_object_copy(
        arena, source->as.stream.dictionary, depth, &dictionary);
    return result == GPDF_OK
        ? gpdf_object_new_stream(arena, dictionary, source->as.stream.bytes,
              source->as.stream.length, out)
        : result;
  }
  default:
    break;
  }
  if (result == GPDF_OK) {
    *out = object;
  }
  return result;
}

GPDF_ObjectType gpdf_object_type(const GPDF_Object * object) {
  return object ? object->type : GPDF_OBJECT_NULL;
}

static bool is(const GPDF_Object * object, GPDF_ObjectType type) {
  return object && object->type == type;
}

GPDF_Result gpdf_object_boolean(const GPDF_Object * object, bool * out) {
  if (!out || !is(object, GPDF_OBJECT_BOOLEAN)) {
    return GPDF_ERR_INVALID;
  }
  *out = object->as.boolean;
  return GPDF_OK;
}

GPDF_Result gpdf_object_integer(const GPDF_Object * object, int64_t * out) {
  if (!out || !is(object, GPDF_OBJECT_INTEGER)) {
    return GPDF_ERR_INVALID;
  }
  *out = object->as.integer;
  return GPDF_OK;
}

GPDF_Result gpdf_object_number(const GPDF_Object * object, double * out) {
  if (out && is(object, GPDF_OBJECT_INTEGER)) {
    *out = (double)object->as.integer;
    return GPDF_OK;
  }
  if (out && is(object, GPDF_OBJECT_REAL)) {
    *out = object->as.real;
    return GPDF_OK;
  }
  return GPDF_ERR_INVALID;
}

static GPDF_Result text_of(const GPDF_Object * object, GPDF_ObjectType type,
    const uint8_t ** bytes, size_t * length) {
  if (!bytes || !length || !is(object, type)) {
    return GPDF_ERR_INVALID;
  }
  *bytes = object->as.text.bytes;
  *length = object->as.text.length;
  return GPDF_OK;
}

GPDF_Result gpdf_object_string(const GPDF_Object * object,
    const uint8_t ** bytes, size_t * length) {
  return text_of(object, GPDF_OBJECT_STRING, bytes, length);
}

GPDF_Result gpdf_object_name(const GPDF_Object * object,
    const uint8_t ** bytes, size_t * length) {
  return text_of(object, GPDF_OBJECT_NAME, bytes, length);
}

GPDF_Result gpdf_object_reference(const GPDF_Object * object, GPDF_Ref * out) {
  if (!out || !is(object, GPDF_OBJECT_REFERENCE)) {
    return GPDF_ERR_INVALID;
  }
  *out = object->as.ref;
  return GPDF_OK;
}

size_t gpdf_array_count(const GPDF_Object * array) {
  return is(array, GPDF_OBJECT_ARRAY) ? array->as.array.count : 0;
}

const GPDF_Object * gpdf_array_get(const GPDF_Object * array, size_t index) {
  if (index >= gpdf_array_count(array)) {
    return NULL;
  }
  return array->as.array.items[index];
}

size_t gpdf_dictionary_count(const GPDF_Object * dictionary) {
  return is(dictionary, GPDF_OBJECT_DICTIONARY)
      ? dictionary->as.dictionary.count
      : 0;
}

const GPDF_Object * gpdf_dictionary_key(const GPDF_Object * dictionary,
    size_t index) {
  if (index >= gpdf_dictionary_count(dictionary)) {
    return NULL;
  }
  return dictionary->as.dictionary.keys[index];
}

const GPDF_Object * gpdf_dictionary_value(const GPDF_Object * dictionary,
    size_t index) {
  if (index >= gpdf_dictionary_count(dictionary)) {
    return NULL;
  }
  return dictionary->as.dictionary.values[index];
}

/* The last entry of a dictionary with a key, or its count for none. */
static size_t last_with(
    const GPDF_Object * dictionary, const void * key, size_t length) {
  const gpdf_KeyIndex * order = dictionary->as.dictionary.order;
  size_t low = 0;
  size_t high = dictionary->as.dictionary.count;
  /* The first entry above the key: the one before it is the last with it. */
  while (low < high) {
    size_t mid = low + (high - low) / 2;
    if (gpdf_bytes_compare(order[mid].bytes, order[mid].length, key, length) <=
        0) {
      low = mid + 1;
    } else {
      high = mid;
    }
  }
  if (!low ||
      gpdf_bytes_compare(
          order[low - 1].bytes, order[low - 1].length, key, length)) {
    return dictionary->as.dictionary.count;
  }
  return order[low - 1].index;
}

bool gpdf_dictionary_superseded(
    const GPDF_Object * dictionary, size_t index) {
  const GPDF_Object * key = dictionary->as.dictionary.keys[index];
  return last_with(dictionary, key->as.text.bytes, key->as.text.length) != index;
}

const GPDF_Object * gpdf_dictionary_find_bytes(const GPDF_Object * dictionary,
    const void * key, size_t length) {
  const GPDF_Object * value;
  size_t at;
  if (is(dictionary, GPDF_OBJECT_STREAM)) {
    dictionary = dictionary->as.stream.dictionary;
  }
  if (!is(dictionary, GPDF_OBJECT_DICTIONARY) || (!key && length)) {
    return NULL;
  }
  at = last_with(dictionary, key, length);
  if (at == dictionary->as.dictionary.count) {
    return NULL;
  }
  value = dictionary->as.dictionary.values[at];
  return value->type == GPDF_OBJECT_NULL ? NULL : value;
}

const GPDF_Object * gpdf_dictionary_find(const GPDF_Object * dictionary,
    const char * key) {
  return key ? gpdf_dictionary_find_bytes(dictionary, key, strlen(key)) : NULL;
}

const GPDF_Object * gpdf_stream_dictionary(const GPDF_Object * stream) {
  return is(stream, GPDF_OBJECT_STREAM) ? stream->as.stream.dictionary : NULL;
}

GPDF_Result gpdf_stream_data(const GPDF_Object * stream,
    const uint8_t ** bytes, size_t * length) {
  if (!bytes || !length || !is(stream, GPDF_OBJECT_STREAM)) {
    return GPDF_ERR_INVALID;
  }
  *bytes = stream->as.stream.bytes;
  *length = stream->as.stream.length;
  return GPDF_OK;
}
