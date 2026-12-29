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
 * @file content.c
 *
 * Reading content streams (content.h).
 */

#include "../object/internal.h"
#include "../object/lex.h"
#include "doc.h"

#include <ghoti.io/pdf/content.h>

#include <stdbool.h>
#include <string.h>

/** The longest operator kept; the standard's are at most three bytes. */
#define NAME_BYTES 16

struct GPDF_Content {
  const GPDF_Allocator * allocator;
  GPDF_Limits limits;
  GPDF_Diagnostics * diagnostics;
  GPDF_Arena * arena; /* The operands of the operator last given. */
  gpdf_Lexer lexer;
  const GPDF_Object * operands[GPDF_CONTENT_MAX_OPERANDS];
  size_t count;
  char name[NAME_BYTES + 1];
};

GPDF_Result gpdf_content_create(const GPDF_Allocator * allocator,
    const GPDF_Limits * limits, GPDF_Diagnostics * diagnostics,
    const void * data, size_t length, GPDF_Content ** out) {
  GPDF_Content * content;
  GPDF_Result result;
  if (!out || (!data && length)) {
    return GPDF_ERR_INVALID;
  }
  if (!allocator) {
    allocator = gpdf_allocator_default();
  }
  content = allocator->calloc_fn(allocator->ctx, 1, sizeof *content);
  if (!content) {
    return GPDF_ERR_OOM;
  }
  content->allocator = allocator;
  if (limits) {
    content->limits = *limits;
  }
  else {
    gpdf_limits_default(&content->limits);
  }
  content->diagnostics = diagnostics;
  result = gpdf_arena_create(allocator, &content->arena);
  if (result != GPDF_OK) {
    allocator->free_fn(allocator->ctx, content);
    return result;
  }
  gpdf_lexer_init(&content->lexer, data ? data : "", length, allocator,
      &content->limits);
  *out = content;
  return GPDF_OK;
}

void gpdf_content_destroy(GPDF_Content * content) {
  if (!content) {
    return;
  }
  gpdf_lexer_clear(&content->lexer);
  gpdf_arena_destroy(content->arena);
  content->allocator->free_fn(content->allocator->ctx, content);
}

static void report(GPDF_Content * content, GPDF_DiagnosticCode code,
    size_t offset) {
  gpdf_diagnostics_add(content->diagnostics, code, offset);
}

/* Keep an operand.  Past the most an operator can take, the oldest goes: what
 * belongs to the next operator is what stands last. */
static void keep(GPDF_Content * content, const GPDF_Object * object,
    size_t offset) {
  if (content->count == GPDF_CONTENT_MAX_OPERANDS) {
    report(content, GPDF_DIAG_CONTENT_OPERANDS, offset);
    memmove(content->operands, content->operands + 1,
        (content->count - 1) * sizeof content->operands[0]);
    content->count--;
  }
  content->operands[content->count++] = object;
}

/* An array or dictionary, read whole from where its first byte is. */
static GPDF_Result composite(GPDF_Content * content, size_t offset,
    const GPDF_Object ** out) {
  GPDF_ParseOptions options;
  GPDF_Parsed parsed;
  GPDF_Result result;
  memset(&options, 0, sizeof options);
  options.limits = &content->limits;
  options.diagnostics = content->diagnostics;
  result = gpdf_object_parse(content->arena, content->lexer.data + offset,
      content->lexer.length - offset, &options, &parsed);
  if (result == GPDF_OK) {
    content->lexer.position = offset + parsed.consumed;
    *out = parsed.object;
  }
  return result;
}

/*
 * The object a token starts, or NULL in `out` for a token that is an operator
 * or nothing an operand can be.
 */
static GPDF_Result operand(GPDF_Content * content, const gpdf_Token * token,
    const GPDF_Object ** out) {
  GPDF_Arena * arena = content->arena;
  *out = NULL;
  switch (token->type) {
  case GPDF_TOKEN_INTEGER:
    return gpdf_object_new_integer(arena, token->integer, out);
  case GPDF_TOKEN_REAL:
    return gpdf_object_new_real(arena, token->real, out);
  case GPDF_TOKEN_STRING:
    return gpdf_object_new_string(arena, token->bytes, token->length, out);
  case GPDF_TOKEN_NAME:
    return gpdf_object_new_name(arena, token->bytes, token->length, out);
  case GPDF_TOKEN_KEYWORD:
    if (gpdf_token_is(token, "true") || gpdf_token_is(token, "false")) {
      return gpdf_object_new_boolean(arena, token->bytes[0] == 't', out);
    }
    if (gpdf_token_is(token, "null")) {
      return gpdf_object_new_null(arena, out);
    }
    return GPDF_OK;
  case GPDF_TOKEN_ARRAY_OPEN:
  case GPDF_TOKEN_DICT_OPEN:
    return composite(content, token->offset, out);
  default:
    return GPDF_OK;
  }
}

/* The next token.  What cannot be read is passed over a byte at a time, so the
 * reader always advances. */
static GPDF_Result next_token(GPDF_Content * content, gpdf_Token * token) {
  for (;;) {
    size_t before = content->lexer.position;
    GPDF_Result result = gpdf_lex(&content->lexer, token);
    if (result == GPDF_OK) {
      return GPDF_OK;
    }
    if (result == GPDF_ERR_OOM) {
      return result;
    }
    report(content, GPDF_DIAG_CONTENT_SYNTAX, content->lexer.error_offset);
    content->lexer.position = (content->lexer.error_offset > before
        ? content->lexer.error_offset
        : before) + 1;
    if (content->lexer.position > content->lexer.length) {
      content->lexer.position = content->lexer.length;
    }
  }
}

/* Whether `EI` stands at `at` as a word of its own. */
static bool ends_image(const GPDF_Content * content, size_t at) {
  const uint8_t * data = content->lexer.data;
  size_t length = content->lexer.length;
  return at + 2 <= length && data[at] == 'E' && data[at + 1] == 'I' &&
      (at + 2 == length || !gpdf_is_regular(data[at + 2]));
}

/* A dictionary entry of an inline image, by either of its names. */
static const GPDF_Object * entry(const GPDF_Object * dictionary,
    const char * brief, const char * full) {
  const GPDF_Object * value = gpdf_dictionary_find(dictionary, brief);
  return value ? value : gpdf_dictionary_find(dictionary, full);
}

/*
 * The length of an unfiltered image's data, from its size and color space;
 * false when the dictionary does not say enough.
 */
static bool raw_length(const GPDF_Object * dictionary, uint64_t * out) {
  const GPDF_Object * space;
  const uint8_t * name = NULL;
  size_t name_length = 0;
  int64_t width = 0;
  int64_t height = 0;
  int64_t bits = 8;
  int64_t components = 0;
  bool mask = false;
  if (entry(dictionary, "F", "Filter") ||
      gpdf_object_integer(entry(dictionary, "W", "Width"), &width) != GPDF_OK ||
      gpdf_object_integer(entry(dictionary, "H", "Height"), &height) !=
          GPDF_OK ||
      width < 0 || height < 0 || width > 1000000 || height > 1000000) {
    return false;
  }
  if (gpdf_object_boolean(entry(dictionary, "IM", "ImageMask"), &mask) ==
          GPDF_OK &&
      mask) {
    bits = 1;
    components = 1;
  }
  else {
    space = entry(dictionary, "CS", "ColorSpace");
    if (gpdf_object_type(space) == GPDF_OBJECT_ARRAY) {
      components = 1; /* Indexed is the one array an inline image may use. */
    }
    else if (gpdf_object_name(space, &name, &name_length) == GPDF_OK) {
      const char * text = (const char *)name;
      if (!strcmp(text, "G") || !strcmp(text, "DeviceGray")) {
        components = 1;
      }
      else if (!strcmp(text, "RGB") || !strcmp(text, "DeviceRGB")) {
        components = 3;
      }
      else if (!strcmp(text, "CMYK") || !strcmp(text, "DeviceCMYK")) {
        components = 4;
      }
    }
    (void)gpdf_object_integer(
        entry(dictionary, "BPC", "BitsPerComponent"), &bits);
  }
  if (!components || bits < 1 || bits > 16) {
    return false;
  }
  *out = (uint64_t)((width * components * bits + 7) / 8) * (uint64_t)height;
  return true;
}

/*
 * After `BI`: the entries up to `ID`, then the data up to `EI`.  The data is
 * measured where the dictionary allows, and searched for otherwise.
 */
static GPDF_Result inline_image(GPDF_Content * content, GPDF_Operation * out) {
  const GPDF_Object * keys[GPDF_CONTENT_MAX_OPERANDS / 2];
  const GPDF_Object * values[GPDF_CONTENT_MAX_OPERANDS / 2];
  const GPDF_Object * dictionary;
  const uint8_t * data = content->lexer.data;
  size_t length = content->lexer.length;
  size_t count = 0;
  size_t start;
  size_t end;
  size_t after;
  uint64_t size = 0;
  int64_t stated = 0;
  gpdf_Token token;
  GPDF_Result result;

  for (;;) {
    const GPDF_Object * value = NULL;
    const GPDF_Object * key = NULL;
    result = next_token(content, &token);
    if (result != GPDF_OK) {
      return result;
    }
    if (token.type == GPDF_TOKEN_END) {
      report(content, GPDF_DIAG_CONTENT_SYNTAX, out->offset);
      return GPDF_OK;
    }
    if (token.type == GPDF_TOKEN_KEYWORD && gpdf_token_is(&token, "ID")) {
      break;
    }
    if (token.type != GPDF_TOKEN_NAME) {
      report(content, GPDF_DIAG_CONTENT_SYNTAX, token.offset);
      continue;
    }
    result = gpdf_object_new_name(
        content->arena, token.bytes, token.length, &key);
    if (result == GPDF_OK) {
      result = next_token(content, &token);
    }
    if (result == GPDF_OK) {
      result = operand(content, &token, &value);
      if (result != GPDF_OK && result != GPDF_ERR_OOM) {
        result = GPDF_OK;
      }
    }
    if (result != GPDF_OK) {
      return result;
    }
    if (!value) {
      report(content, GPDF_DIAG_CONTENT_SYNTAX, token.offset);
      if (token.type == GPDF_TOKEN_KEYWORD && gpdf_token_is(&token, "ID")) {
        break;
      }
    }
    else if (count < GPDF_CONTENT_MAX_OPERANDS / 2) {
      keys[count] = key;
      values[count] = value;
      count++;
    }
  }
  result = gpdf_object_new_dictionary(
      content->arena, keys, values, count, &dictionary);
  if (result != GPDF_OK) {
    return result;
  }

  /* One white-space byte, or a carriage return and line feed, follows ID. */
  start = content->lexer.position;
  if (start < length && data[start] == '\r' && start + 1 < length &&
      data[start + 1] == '\n') {
    start += 2;
  }
  else if (start < length && gpdf_is_space(data[start])) {
    start++;
  }

  end = length;
  after = length;
  if (gpdf_object_integer(entry(dictionary, "L", "Length"), &stated) ==
          GPDF_OK &&
      stated >= 0) {
    size = (uint64_t)stated;
  }
  else if (!raw_length(dictionary, &size)) {
    size = UINT64_MAX;
  }
  if (size <= length - start) {
    size_t at = start + (size_t)size;
    while (at < length && gpdf_is_space(data[at])) {
      at++;
    }
    if (ends_image(content, at)) {
      end = start + (size_t)size;
      after = at + 2;
    }
  }
  if (end == length && after == length) {
    size_t at;
    for (at = start; at + 2 <= length; at++) {
      if (ends_image(content, at) &&
          (at == start || gpdf_is_space(data[at - 1]))) {
        end = at > start ? at - 1 : at;
        after = at + 2;
        break;
      }
    }
    if (at + 2 > length) {
      report(content, GPDF_DIAG_CONTENT_SYNTAX, out->offset);
    }
  }
  content->lexer.position = after;
  content->operands[0] = dictionary;
  content->count = 1;
  memcpy(content->name, "BI", 3);
  out->name = content->name;
  out->name_length = 2;
  out->operands = content->operands;
  out->count = 1;
  out->image = data + start;
  out->image_length = end - start;
  return GPDF_OK;
}

GPDF_Result gpdf_content_next(GPDF_Content * content, GPDF_Operation * out) {
  if (!content || !out) {
    return GPDF_ERR_INVALID;
  }
  memset(out, 0, sizeof *out);
  content->count = 0;
  gpdf_arena_reset(content->arena);
  for (;;) {
    const GPDF_Object * object = NULL;
    gpdf_Token token;
    GPDF_Result result = next_token(content, &token);
    if (result != GPDF_OK) {
      return result;
    }
    if (token.type == GPDF_TOKEN_END) {
      if (content->count) {
        report(content, GPDF_DIAG_CONTENT_OPERANDS, token.offset);
        content->count = 0;
      }
      return GPDF_OK;
    }
    result = operand(content, &token, &object);
    if (result == GPDF_ERR_OOM) {
      return result;
    }
    if (result != GPDF_OK) {
      /* A damaged array or dictionary: go on past its opening. */
      report(content, GPDF_DIAG_CONTENT_SYNTAX, token.offset);
      continue;
    }
    if (object) {
      keep(content, object, token.offset);
      continue;
    }
    if (token.type != GPDF_TOKEN_KEYWORD) {
      report(content, GPDF_DIAG_CONTENT_SYNTAX, token.offset);
      continue;
    }
    out->offset = token.offset;
    if (gpdf_token_is(&token, "BI")) {
      content->count = 0;
      return inline_image(content, out);
    }
    /* A word too long to be an operator keeps its first bytes, and its full
     * length says it is none. */
    size_t copy = token.length < NAME_BYTES ? token.length : NAME_BYTES;
    memcpy(content->name, token.bytes, copy);
    content->name[copy] = '\0';
    out->name = content->name;
    out->name_length = token.length;
    out->operands = content->operands;
    out->count = content->count;
    return GPDF_OK;
  }
}

/* Append a stream's decoded bytes and a line feed.  The decoder holds what a
 * document gives out to `max_decoded_bytes`, a stream named twice included. */
static GPDF_Result join(
    GPDF_Doc * doc, gpdf_Text * text, const GPDF_Object * stream) {
  GPDF_Decoded decoded;
  GPDF_Result result = gpdf_doc_stream_decode(doc, stream, &decoded);
  if (result == GPDF_OK) {
    result = gpdf_text_append(text, decoded.data, decoded.length);
  }
  if (result == GPDF_OK) {
    result = gpdf_text_append(text, "\n", 1);
  }
  gpdf_decoded_clear(&decoded, doc->allocator);
  return result;
}

GPDF_Result gpdf_doc_page_content(GPDF_Doc * doc, const GPDF_Page * page,
    const GPDF_Allocator * allocator, GPDF_Decoded * out) {
  const GPDF_Object * contents = NULL;
  gpdf_Text text;
  GPDF_Result result;
  size_t count;
  size_t i;

  if (!doc || !page || !out) {
    return GPDF_ERR_INVALID;
  }
  memset(out, 0, sizeof *out);
  memset(&text, 0, sizeof text);
  text.allocator = allocator ? allocator : gpdf_allocator_default();
  result = gpdf_text_append(&text, "", 0);
  if (result == GPDF_OK) {
    result = gpdf_doc_dictionary_get(
        doc, page->dictionary, "Contents", &contents);
  }
  count = gpdf_object_type(contents) == GPDF_OBJECT_ARRAY
      ? gpdf_array_count(contents)
      : 1;
  for (i = 0; i < count && result == GPDF_OK; i++) {
    const GPDF_Object * stream = contents;
    if (gpdf_object_type(contents) == GPDF_OBJECT_ARRAY) {
      result = gpdf_doc_get(doc, gpdf_array_get(contents, i), &stream);
    }
    if (result != GPDF_OK) {
      break;
    }
    if (gpdf_object_type(stream) == GPDF_OBJECT_STREAM) {
      result = join(doc, &text, stream);
    }
    else if (gpdf_object_type(stream) != GPDF_OBJECT_NULL) {
      gpdf_diagnostics_add(doc->diagnostics, GPDF_DIAG_CONTENT_SYNTAX, 0);
    }
  }
  if (result != GPDF_OK) {
    text.allocator->free_fn(text.allocator->ctx, text.bytes);
    return result;
  }
  out->data = (uint8_t *)text.bytes;
  out->length = text.length;
  return GPDF_OK;
}
