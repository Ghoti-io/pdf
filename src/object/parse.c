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
 * @file parse.c
 *
 * Objects from tokens (ISO 32000-1, 7.3).  Nesting is kept on a stack of our
 * own, so its depth is bounded by the limit and not by the C stack.
 */

#include "lex.h"

#include <string.h>

/** An array or dictionary not yet closed. */
typedef struct Frame {
  size_t start; /* Its first part on the value stack. */
  size_t offset;
  bool dictionary;
} Frame;

typedef struct Parser {
  gpdf_Lexer lexer;
  GPDF_Arena * arena;
  const GPDF_ParseOptions * options;
  GPDF_Limits limits;
  const GPDF_Allocator * allocator;
  const GPDF_Object ** values;
  size_t value_count;
  size_t value_capacity;
  Frame * frames;
  size_t frame_count;
  size_t frame_capacity;
  GPDF_Diagnostic failure;
  unsigned flags;
} Parser;

static void report(Parser * p, GPDF_DiagnosticCode code, size_t offset) {
  if (p->options) {
    gpdf_diagnostics_add(p->options->diagnostics, code, offset);
  }
}

static GPDF_Result refuse(Parser * p, GPDF_Result result,
    GPDF_DiagnosticCode code, size_t offset) {
  p->failure.code = code;
  p->failure.offset = offset;
  report(p, code, offset);
  return result;
}

static bool repairing(const Parser * p) {
  return p->flags & GPDF_PARSE_REPAIR;
}

/* A keyword that shapes the file, which repair never reads past. */
static bool structural(const gpdf_Token * token) {
  static const char * const words[] = {"obj", "endobj", "stream",
      "endstream", "xref", "trailer", "startxref"};
  for (size_t i = 0; i < sizeof words / sizeof *words; i++) {
    if (gpdf_token_is(token, words[i])) {
      return true;
    }
  }
  return false;
}

/* `59endobj`: give the number, and leave the keyword to be read next. */
static GPDF_Result unglue(Parser * p, gpdf_Token * token) {
  size_t digits;
  size_t length = p->lexer.length;
  GPDF_Result result;
  if (token->type != GPDF_TOKEN_KEYWORD || token->length <= 6 ||
      memcmp(token->bytes + token->length - 6, "endobj", 6)) {
    return GPDF_OK;
  }
  digits = token->length - 6;
  for (size_t i = 0; i < digits; i++) {
    if (!strchr("0123456789+-.", token->bytes[i])) {
      return GPDF_OK;
    }
  }
  report(p, GPDF_DIAG_UNEXPECTED_TOKEN, token->offset);
  p->lexer.position = token->offset;
  p->lexer.length = token->offset + digits;
  result = gpdf_lex(&p->lexer, token);
  p->lexer.length = length;
  return result;
}

/** Read a token and report what was wrong with it, if anything. */
static GPDF_Result take(Parser * p, gpdf_Token * token) {
  GPDF_Result result;
  for (;;) {
    result = gpdf_lex(&p->lexer, token);
    /* A `)` or `>` that closes nothing: the lexer is already past it. */
    if (result == GPDF_OK || !repairing(p) ||
        p->lexer.error != GPDF_DIAG_UNEXPECTED_TOKEN) {
      break;
    }
    report(p, p->lexer.error, p->lexer.error_offset);
  }
  if (result == GPDF_OK && repairing(p)) {
    result = unglue(p, token);
  }
  if (result != GPDF_OK) {
    if (p->lexer.error == GPDF_DIAG_NONE) {
      return result;
    }
    return refuse(p, result, p->lexer.error, p->lexer.error_offset);
  }
  if (token->flaw != GPDF_DIAG_NONE) {
    report(p, token->flaw, token->offset);
  }
  return GPDF_OK;
}

/**
 * A vector grown from `*capacity`, or NULL, which leaves the old one as it was.
 */
static void * grown(Parser * p, void * items, size_t * capacity, size_t size) {
  size_t next = *capacity ? *capacity * 2 : 16;
  void * moved;
  if (next > SIZE_MAX / size) {
    return NULL;
  }
  moved = p->allocator->realloc_fn(p->allocator->ctx, items, next * size);
  if (moved) {
    *capacity = next;
  }
  return moved;
}

/**
 * Whether the integer just read begins `number generation R`, and if so read the
 * rest of it.  Otherwise the position is left where it was.
 */
static GPDF_Result reference(Parser * p, const gpdf_Token * first,
    GPDF_Ref * ref, bool * found) {
  size_t resume = p->lexer.position;
  gpdf_Token second;
  gpdf_Token third;
  GPDF_Result result;
  *found = false;
  if (first->integer < 0) {
    return GPDF_OK;
  }
  /* Only a digit can start a generation; anything else is left unread. */
  gpdf_lexer_skip(&p->lexer);
  if (p->lexer.position >= p->lexer.length ||
      p->lexer.data[p->lexer.position] < '0' ||
      p->lexer.data[p->lexer.position] > '9') {
    p->lexer.position = resume;
    return GPDF_OK;
  }
  result = gpdf_lex(&p->lexer, &second);
  if (result == GPDF_OK && second.type == GPDF_TOKEN_INTEGER) {
    result = gpdf_lex(&p->lexer, &third);
  }
  if (result == GPDF_ERR_OOM) {
    return result;
  }
  if (result != GPDF_OK || second.type != GPDF_TOKEN_INTEGER ||
      !gpdf_token_is(&third, "R")) {
    /* What is wrong with a token is said when it is reached for good. */
    p->lexer.position = resume;
    return GPDF_OK;
  }
  if (first->integer > (int64_t)UINT32_MAX || second.integer > UINT16_MAX) {
    return refuse(p, GPDF_ERR_CORRUPT, GPDF_DIAG_NUMBER_RANGE, first->offset);
  }
  ref->number = (uint32_t)first->integer;
  ref->generation = (uint16_t)second.integer;
  *found = true;
  return GPDF_OK;
}

/** Make the array or dictionary on top of the stack. */
static GPDF_Result close_frame(Parser * p, const GPDF_Object ** out) {
  Frame frame = p->frames[--p->frame_count];
  size_t count = p->value_count - frame.start;
  /* There is no value stack until something has been put on it. */
  const GPDF_Object ** parts = count ? p->values + frame.start : NULL;
  const GPDF_Object ** split = NULL;
  GPDF_Result result;
  size_t entries;

  p->value_count = frame.start;
  if (!frame.dictionary) {
    return gpdf_object_new_array(p->arena, parts, count, out);
  }
  if (count % 2) {
    /* A key with no value. */
    if (!repairing(p)) {
      return refuse(
          p, GPDF_ERR_CORRUPT, GPDF_DIAG_UNEXPECTED_TOKEN, frame.offset);
    }
    report(p, GPDF_DIAG_UNEXPECTED_TOKEN, frame.offset);
    count--;
  }
  entries = count / 2;
  if (entries) {
    split = p->allocator->malloc_fn(p->allocator->ctx, count * sizeof *split);
    if (!split) {
      return GPDF_ERR_OOM;
    }
    for (size_t i = 0; i < entries; i++) {
      split[i] = parts[2 * i];
      split[entries + i] = parts[2 * i + 1];
    }
  }
  result = gpdf_object_new_dictionary(
      p->arena, split, split ? split + entries : NULL, entries, out);
  p->allocator->free_fn(p->allocator->ctx, (void *)split);
  if (result == GPDF_OK) {
    const gpdf_KeyIndex * order = (*out)->as.dictionary.order;
    for (size_t i = 1; i < entries; i++) {
      if (!gpdf_bytes_compare(order[i - 1].bytes, order[i - 1].length,
              order[i].bytes, order[i].length)) {
        report(p, GPDF_DIAG_DUPLICATE_KEY, frame.offset);
      }
    }
  }
  return result;
}

/** Read one direct object. */
static GPDF_Result value(Parser * p, const GPDF_Object ** out) {
  for (;;) {
    gpdf_Token token;
    const GPDF_Object * object = NULL;
    Frame * frame = p->frame_count ? &p->frames[p->frame_count - 1] : NULL;
    bool key_wanted;
    GPDF_Result result = take(p, &token);
    if (result != GPDF_OK) {
      return result;
    }
    key_wanted = frame && frame->dictionary &&
        (p->value_count - frame->start) % 2 == 0;

    if (token.type == GPDF_TOKEN_END) {
      return refuse(
          p, GPDF_ERR_CORRUPT, GPDF_DIAG_UNEXPECTED_END, token.offset);
    }
    if (token.type == GPDF_TOKEN_ARRAY_CLOSE ||
        token.type == GPDF_TOKEN_DICT_CLOSE) {
      if (!frame ||
          frame->dictionary != (token.type == GPDF_TOKEN_DICT_CLOSE)) {
        if (repairing(p)) {
          report(p, GPDF_DIAG_UNEXPECTED_TOKEN, token.offset);
          continue;
        }
        return refuse(
            p, GPDF_ERR_CORRUPT, GPDF_DIAG_UNEXPECTED_TOKEN, token.offset);
      }
      result = close_frame(p, &object);
    } else {
      if (key_wanted && token.type != GPDF_TOKEN_NAME) {
        if (repairing(p) &&
            (token.type == GPDF_TOKEN_INTEGER ||
                token.type == GPDF_TOKEN_REAL ||
                token.type == GPDF_TOKEN_STRING ||
                (token.type == GPDF_TOKEN_KEYWORD && !structural(&token)))) {
          report(p, GPDF_DIAG_KEY_NOT_NAME, token.offset);
          continue;
        }
        return refuse(
            p, GPDF_ERR_CORRUPT, GPDF_DIAG_KEY_NOT_NAME, token.offset);
      }
      /* Room in the open container, before anything more is made. */
      if (frame) {
        size_t held = p->value_count - frame->start;
        if (!frame->dictionary && held >= p->limits.max_array_items) {
          return refuse(
              p, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_ARRAY, token.offset);
        }
        if (key_wanted && held / 2 >= p->limits.max_dict_entries) {
          return refuse(
              p, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_DICT, token.offset);
        }
      }
      switch (token.type) {
      case GPDF_TOKEN_ARRAY_OPEN:
      case GPDF_TOKEN_DICT_OPEN:
        if (p->frame_count >= p->limits.max_nesting) {
          return refuse(
              p, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_NESTING, token.offset);
        }
        if (p->frame_count == p->frame_capacity) {
          Frame * moved =
              grown(p, p->frames, &p->frame_capacity, sizeof *moved);
          if (!moved) {
            return GPDF_ERR_OOM;
          }
          p->frames = moved;
        }
        p->frames[p->frame_count].start = p->value_count;
        p->frames[p->frame_count].offset = token.offset;
        p->frames[p->frame_count].dictionary =
            token.type == GPDF_TOKEN_DICT_OPEN;
        p->frame_count++;
        continue;
      case GPDF_TOKEN_INTEGER: {
        GPDF_Ref ref = {0, 0};
        bool found = false;
        result = reference(p, &token, &ref, &found);
        if (result != GPDF_OK) {
          return result;
        }
        result = found
            ? gpdf_object_new_reference(p->arena, ref, &object)
            : gpdf_object_new_integer(p->arena, token.integer, &object);
        break;
      }
      case GPDF_TOKEN_REAL:
        result = gpdf_object_new_real(p->arena, token.real, &object);
        break;
      case GPDF_TOKEN_STRING:
        result = gpdf_object_new_string(
            p->arena, token.bytes, token.length, &object);
        break;
      case GPDF_TOKEN_NAME:
        result = gpdf_object_new_name(
            p->arena, token.bytes, token.length, &object);
        break;
      case GPDF_TOKEN_KEYWORD:
        if (gpdf_token_is(&token, "true") || gpdf_token_is(&token, "false")) {
          result = gpdf_object_new_boolean(
              p->arena, token.bytes[0] == 't', &object);
        } else if (gpdf_token_is(&token, "null")) {
          result = gpdf_object_new_null(p->arena, &object);
        } else if (repairing(p) && !frame &&
            gpdf_token_is(&token, "endobj")) {
          /* `obj endobj`: the keyword is left to be read again. */
          report(p, GPDF_DIAG_UNEXPECTED_TOKEN, token.offset);
          p->lexer.position = token.offset;
          result = gpdf_object_new_null(p->arena, &object);
        } else if (repairing(p) && !structural(&token)) {
          report(p, GPDF_DIAG_UNKNOWN_KEYWORD, token.offset);
          result = gpdf_object_new_null(p->arena, &object);
        } else {
          return refuse(
              p, GPDF_ERR_CORRUPT, GPDF_DIAG_UNKNOWN_KEYWORD, token.offset);
        }
        break;
      default: /* `{` and `}` are no part of an object. */
        return refuse(
            p, GPDF_ERR_CORRUPT, GPDF_DIAG_UNEXPECTED_TOKEN, token.offset);
      }
    }
    if (result != GPDF_OK) {
      return result;
    }
    if (!p->frame_count) {
      *out = object;
      return GPDF_OK;
    }
    if (p->value_count == p->value_capacity) {
      const GPDF_Object ** moved = grown(
          p, (void *)p->values, &p->value_capacity, sizeof *moved);
      if (!moved) {
        return GPDF_ERR_OOM;
      }
      p->values = moved;
    }
    p->values[p->value_count++] = object;
  }
}

/**
 * The length of a stream, from its dictionary.  Nothing is reported: on failure
 * `*why` says what was wrong.
 */
static GPDF_Result stream_length(Parser * p, const GPDF_Object * dictionary,
    uint64_t * length, GPDF_DiagnosticCode * why) {
  const GPDF_Object * entry = gpdf_dictionary_find(dictionary, "Length");
  if (entry && entry->type == GPDF_OBJECT_REFERENCE) {
    *why = GPDF_DIAG_LENGTH_UNRESOLVED;
    if (!p->options || !p->options->resolve_length) {
      return GPDF_ERR_UNSUPPORTED;
    }
    return p->options->resolve_length(
        p->options->resolve_context, entry->as.ref, length);
  }
  if (!entry || entry->type != GPDF_OBJECT_INTEGER || entry->as.integer < 0) {
    *why = GPDF_DIAG_STREAM_LENGTH;
    return GPDF_ERR_CORRUPT;
  }
  *length = (uint64_t)entry->as.integer;
  return GPDF_OK;
}

/* Whether `endstream` comes at a byte, white space allowed before it. */
static bool ends_at(const gpdf_Lexer * lexer, size_t * position) {
  size_t at = *position;
  while (at < lexer->length && gpdf_is_space(lexer->data[at])) {
    at++;
  }
  *position = at;
  if (lexer->length - at < 9 || memcmp(lexer->data + at, "endstream", 9) ||
      (lexer->length - at > 9 && gpdf_is_regular(lexer->data[at + 9]))) {
    return false;
  }
  *position = at + 9;
  return true;
}

/* The data runs to the first `endstream`, less the end of line before it. */
static GPDF_Result recover(Parser * p, const GPDF_Object * dictionary,
    size_t start, size_t offset, const GPDF_Object ** out) {
  const uint8_t * data = p->lexer.data;
  size_t at = start;
  size_t end;

  while (p->lexer.length - at >= 9 && memcmp(data + at, "endstream", 9)) {
    at++;
  }
  if (p->lexer.length - at < 9) {
    return refuse(p, GPDF_ERR_CORRUPT,
        p->flags & GPDF_PARSE_PARTIAL ? GPDF_DIAG_UNEXPECTED_END
                                      : GPDF_DIAG_STREAM_END,
        p->lexer.length);
  }
  end = at;
  if (end > start && data[end - 1] == 0x0A) {
    end--;
  }
  if (end > start && data[end - 1] == 0x0D) {
    end--;
  }
  if (end - start > p->limits.max_stream_bytes) {
    return refuse(p, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_STREAM, offset);
  }
  report(p, GPDF_DIAG_STREAM_RECOVERED, offset);
  p->lexer.position = at + 9;
  return gpdf_object_new_stream(
      p->arena, dictionary, data + start, end - start, out);
}

/** After the keyword `stream`: the bytes and `endstream` (7.3.8). */
static GPDF_Result stream(Parser * p, const GPDF_Object * dictionary,
    size_t offset, const GPDF_Object ** out) {
  gpdf_Lexer * lexer = &p->lexer;
  const uint8_t * data = lexer->data;
  GPDF_DiagnosticCode why = GPDF_DIAG_NONE;
  uint64_t length = 0;
  size_t start;
  size_t after;
  GPDF_Result result;

  if (repairing(p)) {
    size_t at = lexer->position;
    while (at < lexer->length && (data[at] == ' ' || data[at] == '\t')) {
      at++;
    }
    if (at != lexer->position) {
      report(p, GPDF_DIAG_STREAM_KEYWORD, offset);
      lexer->position = at;
    }
  }
  if (lexer->position < lexer->length && data[lexer->position] == 0x0A) {
    lexer->position++;
  } else if (lexer->position < lexer->length && data[lexer->position] == 0x0D) {
    lexer->position++;
    if (lexer->position < lexer->length && data[lexer->position] == 0x0A) {
      lexer->position++;
    } else {
      report(p, GPDF_DIAG_STREAM_CR, offset);
    }
  } else if (repairing(p)) {
    report(p, GPDF_DIAG_STREAM_KEYWORD, offset);
  } else {
    return refuse(p, GPDF_ERR_CORRUPT, GPDF_DIAG_STREAM_KEYWORD, offset);
  }
  start = lexer->position;
  result = stream_length(p, dictionary, &length, &why);
  if (result != GPDF_OK) {
    if (repairing(p) &&
        (result == GPDF_ERR_CORRUPT || result == GPDF_ERR_UNSUPPORTED)) {
      return recover(p, dictionary, start, offset, out);
    }
    return refuse(p, result, why, offset);
  }
  if (length > lexer->length - start) {
    if (repairing(p) && !(p->flags & GPDF_PARSE_PARTIAL)) {
      return recover(p, dictionary, start, offset, out);
    }
    return refuse(p, GPDF_ERR_CORRUPT, GPDF_DIAG_STREAM_LENGTH, offset);
  }
  if (length > p->limits.max_stream_bytes) {
    return refuse(p, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_STREAM, offset);
  }
  after = start + (size_t)length;
  if (!ends_at(lexer, &after)) {
    /* A window can end just where `endstream` would be. */
    if (repairing(p) &&
        !((p->flags & GPDF_PARSE_PARTIAL) && lexer->length - after < 10)) {
      return recover(p, dictionary, start, offset, out);
    }
    return refuse(p, GPDF_ERR_CORRUPT, GPDF_DIAG_STREAM_END, after);
  }
  lexer->position = after;
  return gpdf_object_new_stream(
      p->arena, dictionary, data + start, (size_t)length, out);
}

/** Read `number generation obj value [stream] endobj`. */
static GPDF_Result indirect(Parser * p, GPDF_Ref * ref,
    const GPDF_Object ** out, size_t * end) {
  gpdf_Token number;
  gpdf_Token generation;
  gpdf_Token keyword;
  GPDF_Result result = take(p, &number);
  if (result == GPDF_OK) {
    result = take(p, &generation);
  }
  if (result == GPDF_OK) {
    result = take(p, &keyword);
  }
  if (result != GPDF_OK) {
    return result;
  }
  if (number.type != GPDF_TOKEN_INTEGER || number.integer <= 0 ||
      generation.type != GPDF_TOKEN_INTEGER || generation.integer < 0 ||
      generation.integer > UINT16_MAX || !gpdf_token_is(&keyword, "obj")) {
    return refuse(
        p, GPDF_ERR_CORRUPT, GPDF_DIAG_BAD_OBJECT_HEADER, number.offset);
  }
  if ((uint64_t)number.integer > p->limits.max_objects) {
    return refuse(
        p, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_OBJECT_NUMBER, number.offset);
  }
  ref->number = (uint32_t)number.integer;
  ref->generation = (uint16_t)generation.integer;

  result = value(p, out);
  if (result != GPDF_OK) {
    return result;
  }
  /* What follows the value need not be a token at all: only `stream` and
   * `endobj` are looked for, and anything else is left where it is. */
  *end = p->lexer.position;
  result = gpdf_lex(&p->lexer, &keyword);
  if (result == GPDF_ERR_OOM) {
    return result;
  }
  if (result == GPDF_OK && gpdf_token_is(&keyword, "stream") &&
      (*out)->type == GPDF_OBJECT_DICTIONARY) {
    result = stream(p, *out, keyword.offset, out);
    if (result != GPDF_OK) {
      return result;
    }
    *end = p->lexer.position;
    result = gpdf_lex(&p->lexer, &keyword);
    if (result == GPDF_ERR_OOM) {
      return result;
    }
  }
  if (result == GPDF_OK && gpdf_token_is(&keyword, "endobj")) {
    *end = p->lexer.position;
  } else {
    report(p, GPDF_DIAG_MISSING_ENDOBJ, *end);
  }
  return GPDF_OK;
}

GPDF_Result gpdf_parse_flagged(GPDF_Arena * arena, const void * data,
    size_t length, const GPDF_ParseOptions * options, unsigned flags,
    bool is_indirect, GPDF_Parsed * out) {
  Parser p;
  GPDF_Result result;
  const GPDF_Object * object = NULL;
  GPDF_Ref ref = {0, 0};
  size_t end = 0;

  if (out) {
    memset(out, 0, sizeof *out);
  }
  if (!arena || !out || (!data && length)) {
    return GPDF_ERR_INVALID;
  }
  memset(&p, 0, sizeof p);
  p.arena = arena;
  p.options = options;
  p.flags = flags;
  p.allocator = gpdf_arena_allocator(arena);
  if (options && options->limits) {
    p.limits = *options->limits;
  } else {
    gpdf_limits_default(&p.limits);
  }
  gpdf_lexer_init(&p.lexer, data, length, p.allocator, &p.limits);

  if (length > p.limits.max_file_bytes) {
    result = refuse(&p, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_INPUT, 0);
  } else if (is_indirect) {
    result = indirect(&p, &ref, &object, &end);
  } else {
    result = value(&p, &object);
    end = p.lexer.position;
  }

  p.allocator->free_fn(p.allocator->ctx, (void *)p.values);
  p.allocator->free_fn(p.allocator->ctx, p.frames);
  gpdf_lexer_clear(&p.lexer);

  if (result != GPDF_OK) {
    out->failure = p.failure;
    /* What a repair spent on it, for the scan to count. */
    out->consumed = flags ? p.lexer.position : 0;
    return result;
  }
  out->object = object;
  out->ref = ref;
  out->consumed = end;
  return GPDF_OK;
}

GPDF_Result gpdf_object_parse(GPDF_Arena * arena, const void * data,
    size_t length, const GPDF_ParseOptions * options, GPDF_Parsed * out) {
  return gpdf_parse_flagged(arena, data, length, options, 0, false, out);
}

GPDF_Result gpdf_indirect_object_parse(GPDF_Arena * arena, const void * data,
    size_t length, const GPDF_ParseOptions * options, GPDF_Parsed * out) {
  return gpdf_parse_flagged(arena, data, length, options, 0, true, out);
}
