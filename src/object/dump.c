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
 * @file dump.c
 *
 * The canonical text of an object, and its digest.  Both are one walk, which
 * keeps its own stack so that a deep object cannot exhaust the C stack.
 */

#include "lex.h"

#include <ghoti.io/math/decimal.h>
#include <ghoti.io/security/sha256.h>

#include <stdio.h>
#include <string.h>

typedef gpdf_Emit Emit;

#define EMIT(bytes, length)                                                    \
  do {                                                                         \
    GPDF_Result emit_result = emit(context, bytes, length);                    \
    if (emit_result != GPDF_OK) {                                              \
      return emit_result;                                                      \
    }                                                                          \
  } while (0)

#define EMIT_TEXT(text) EMIT(text, sizeof(text) - 1)

static const char hex_digits[] = "0123456789ABCDEF";

static GPDF_Result emit_name(Emit emit, void * context,
    const GPDF_Object * name) {
  EMIT_TEXT("/");
  for (size_t i = 0; i < name->as.text.length; i++) {
    uint8_t c = name->as.text.bytes[i];
    if (c >= 0x21 && c <= 0x7E && c != '#' && gpdf_is_regular(c)) {
      EMIT(&c, 1);
    } else {
      char escaped[3] = {'#', hex_digits[c >> 4], hex_digits[c & 15]};
      EMIT(escaped, 3);
    }
  }
  return GPDF_OK;
}

static GPDF_Result emit_string(Emit emit, void * context,
    const GPDF_Object * string) {
  EMIT_TEXT("(");
  for (size_t i = 0; i < string->as.text.length; i++) {
    uint8_t c = string->as.text.bytes[i];
    if (c == '(' || c == ')' || c == '\\') {
      char escaped[2] = {'\\', (char)c};
      EMIT(escaped, 2);
    } else if (c >= 0x20 && c <= 0x7E) {
      EMIT(&c, 1);
    } else {
      char escaped[4] = {'\\', (char)('0' + (c >> 6)),
          (char)('0' + ((c >> 3) & 7)), (char)('0' + (c & 7))};
      EMIT(escaped, 4);
    }
  }
  EMIT_TEXT(")");
  return GPDF_OK;
}

static GPDF_Result emit_hex_string(Emit emit, void * context,
    const GPDF_Object * string) {
  EMIT_TEXT("<");
  for (size_t i = 0; i < string->as.text.length; i++) {
    uint8_t c = string->as.text.bytes[i];
    char pair[2] = {hex_digits[c >> 4], hex_digits[c & 15]};
    EMIT(pair, 2);
  }
  EMIT_TEXT(">");
  return GPDF_OK;
}

/** Whether more than one byte in four would need an escape. */
static bool mostly_binary(const GPDF_Object * string) {
  size_t odd = 0;
  for (size_t i = 0; i < string->as.text.length; i++) {
    uint8_t c = string->as.text.bytes[i];
    odd += c < 0x20 || c > 0x7E;
  }
  return odd > string->as.text.length / 4;
}

static GPDF_Result emit_zeros(Emit emit, void * context, int count) {
  for (int i = 0; i < count; i++) {
    EMIT_TEXT("0");
  }
  return GPDF_OK;
}

/** The shortest decimal that reads back, without an exponent, with a period. */
static GPDF_Result emit_real(Emit emit, void * context, double value) {
  GMATH_Decimal d;
  int length;
  int point;
  GPDF_Result result;
  if (gmath_decimal_shortest(value, &d) != GMATH_OK) {
    return GPDF_ERR_INTERNAL;
  }
  length = (int)d.length;
  point = length + d.exponent; /* Digits before the period. */
  if (d.negative) {
    EMIT_TEXT("-");
  }
  if (point <= 0) {
    EMIT_TEXT("0.");
    result = emit_zeros(emit, context, -point);
    if (result != GPDF_OK) {
      return result;
    }
    EMIT(d.digits, d.length);
  } else if (point >= length) {
    EMIT(d.digits, d.length);
    result = emit_zeros(emit, context, point - length);
    if (result != GPDF_OK) {
      return result;
    }
    EMIT_TEXT(".0");
  } else {
    EMIT(d.digits, (size_t)point);
    EMIT_TEXT(".");
    EMIT(d.digits + point, (size_t)(length - point));
  }
  return GPDF_OK;
}

/** An object that holds nothing further. */
static GPDF_Result emit_leaf(Emit emit, void * context,
    const GPDF_Object * object) {
  char text[48];
  int n;
  switch (object->type) {
  case GPDF_OBJECT_NULL:
    EMIT_TEXT("null");
    return GPDF_OK;
  case GPDF_OBJECT_BOOLEAN:
    if (object->as.boolean) {
      EMIT_TEXT("true");
    } else {
      EMIT_TEXT("false");
    }
    return GPDF_OK;
  case GPDF_OBJECT_INTEGER:
    n = snprintf(text, sizeof text, "%lld", (long long)object->as.integer);
    EMIT(text, (size_t)n);
    return GPDF_OK;
  case GPDF_OBJECT_REFERENCE:
    n = snprintf(text, sizeof text, "%lu %u R",
        (unsigned long)object->as.ref.number,
        (unsigned)object->as.ref.generation);
    EMIT(text, (size_t)n);
    return GPDF_OK;
  case GPDF_OBJECT_REAL:
    return emit_real(emit, context, object->as.real);
  case GPDF_OBJECT_STRING:
    return emit_string(emit, context, object);
  case GPDF_OBJECT_NAME:
    return emit_name(emit, context, object);
  case GPDF_OBJECT_ARRAY:
  case GPDF_OBJECT_DICTIONARY:
  case GPDF_OBJECT_STREAM:
  case GPDF_OBJECT_TYPE_COUNT:
    break;
  }
  return GPDF_ERR_INTERNAL;
}

/** A container being written. */
typedef struct Step {
  const GPDF_Object * object;
  size_t next; /* The part to write next. */
  bool wrote;  /* A dictionary entry has been written. */
} Step;

typedef struct Walk {
  const GPDF_Allocator * allocator;
  gpdf_EmitReference reference; /* NULL to write them as they are. */
  Step * steps;
  size_t depth;
  size_t capacity;
} Walk;

/** Write what comes before an object's parts, and remember it has some. */
static GPDF_Result enter(Walk * walk, Emit emit, void * context,
    const GPDF_Object * object) {
  if (object->type != GPDF_OBJECT_ARRAY &&
      object->type != GPDF_OBJECT_DICTIONARY &&
      object->type != GPDF_OBJECT_STREAM) {
    if (walk->reference && object->type == GPDF_OBJECT_REFERENCE) {
      return walk->reference(context, object->as.ref);
    }
    if (walk->reference && object->type == GPDF_OBJECT_STRING &&
        mostly_binary(object)) {
      return emit_hex_string(emit, context, object);
    }
    return emit_leaf(emit, context, object);
  }
  if (walk->depth == walk->capacity) {
    size_t grown = walk->capacity ? walk->capacity * 2 : 16;
    Step * moved = walk->allocator->realloc_fn(
        walk->allocator->ctx, walk->steps, grown * sizeof *moved);
    if (!moved) {
      return GPDF_ERR_OOM;
    }
    walk->steps = moved;
    walk->capacity = grown;
  }
  walk->steps[walk->depth].object = object;
  walk->steps[walk->depth].next = 0;
  walk->steps[walk->depth].wrote = false;
  walk->depth++;
  if (object->type == GPDF_OBJECT_ARRAY) {
    EMIT_TEXT("[");
  } else if (object->type == GPDF_OBJECT_DICTIONARY) {
    EMIT_TEXT("<<");
  }
  return GPDF_OK;
}

/** Write up to the next part of the innermost container, or close it. */
static GPDF_Result advance(Walk * walk, Emit emit, void * context,
    const GPDF_Object ** part) {
  Step * step = &walk->steps[walk->depth - 1];
  const GPDF_Object * holder = step->object;
  *part = NULL;
  if (holder->type == GPDF_OBJECT_ARRAY) {
    if (step->next == holder->as.array.count) {
      walk->depth--;
      EMIT_TEXT("]");
    } else {
      if (step->next) {
        EMIT_TEXT(" ");
      }
      *part = holder->as.array.items[step->next++];
    }
  } else if (holder->type == GPDF_OBJECT_DICTIONARY) {
    while (walk->reference && step->next < holder->as.dictionary.count &&
        gpdf_dictionary_superseded(holder, step->next)) {
      step->next++;
    }
    if (step->next == holder->as.dictionary.count) {
      walk->depth--;
      EMIT_TEXT(">>");
    } else {
      GPDF_Result result;
      if (step->wrote) {
        EMIT_TEXT(" ");
      }
      step->wrote = true;
      result =
          emit_name(emit, context, holder->as.dictionary.keys[step->next]);
      if (result != GPDF_OK) {
        return result;
      }
      EMIT_TEXT(" ");
      *part = holder->as.dictionary.values[step->next++];
    }
  } else if (!step->next) {
    step->next = 1;
    *part = holder->as.stream.dictionary;
  } else {
    walk->depth--;
    EMIT_TEXT("\nstream\n");
    EMIT(holder->as.stream.bytes, holder->as.stream.length);
    EMIT_TEXT("\nendstream");
  }
  return GPDF_OK;
}

GPDF_Result gpdf_write_object(const GPDF_Allocator * allocator,
    const GPDF_Object * root, gpdf_Emit emit, gpdf_EmitReference reference,
    void * context) {
  Walk walk = {allocator, reference, NULL, 0, 0};
  const GPDF_Object * object = root;
  GPDF_Result result = enter(&walk, emit, context, object);
  while (result == GPDF_OK && walk.depth) {
    result = advance(&walk, emit, context, &object);
    if (result == GPDF_OK && object) {
      result = enter(&walk, emit, context, object);
    }
  }
  allocator->free_fn(allocator->ctx, walk.steps);
  return result;
}

GPDF_Result gpdf_text_append(void * context, const void * bytes, size_t length) {
  gpdf_Text * text = context;
  if (length >= text->capacity - text->length) {
    size_t grown = text->capacity ? text->capacity : 64;
    char * moved;
    while (length >= grown - text->length) {
      if (grown > SIZE_MAX / 2) {
        return GPDF_ERR_OOM;
      }
      grown *= 2;
    }
    moved = text->allocator->realloc_fn(
        text->allocator->ctx, text->bytes, grown);
    if (!moved) {
      return GPDF_ERR_OOM;
    }
    text->bytes = moved;
    text->capacity = grown;
  }
  if (length) {
    memcpy(text->bytes + text->length, bytes, length);
  }
  text->length += length;
  text->bytes[text->length] = 0;
  return GPDF_OK;
}

GPDF_Result gpdf_object_dump(const GPDF_Allocator * allocator,
    const GPDF_Object * object, char ** text, size_t * length) {
  gpdf_Text out = {0};
  GPDF_Result result;
  if (!object || !text || !length) {
    return GPDF_ERR_INVALID;
  }
  out.allocator = allocator ? allocator : gpdf_allocator_default();
  result = gpdf_write_object(
      out.allocator, object, gpdf_text_append, NULL, &out);
  if (result != GPDF_OK) {
    out.allocator->free_fn(out.allocator->ctx, out.bytes);
    return result;
  }
  *text = out.bytes;
  *length = out.length;
  return GPDF_OK;
}

static GPDF_Result to_digest(void * context, const void * bytes,
    size_t length) {
  return gsec_sha256_update(context, bytes, length) == GSEC_OK
      ? GPDF_OK
      : GPDF_ERR_INTERNAL;
}

GPDF_Result gpdf_object_digest(const GPDF_Allocator * allocator,
    const GPDF_Object * object, uint8_t * digest) {
  GSEC_Sha256 sha;
  GPDF_Result result;
  if (!object || !digest) {
    return GPDF_ERR_INVALID;
  }
  if (gsec_sha256_init(&sha) != GSEC_OK) {
    return GPDF_ERR_INTERNAL;
  }
  result = gpdf_write_object(
      allocator ? allocator : gpdf_allocator_default(), object, to_digest, NULL,
      &sha);
  if (result != GPDF_OK) {
    return result;
  }
  return gsec_sha256_final(&sha, digest) == GSEC_OK ? GPDF_OK
                                                    : GPDF_ERR_INTERNAL;
}
