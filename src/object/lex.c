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
 * @file lex.c
 *
 * Tokens (ISO 32000-1, 7.2, and the written forms of 7.3).
 */

#include "lex.h"

#include <ghoti.io/math/decimal.h>

#include <string.h>

bool gpdf_is_space(uint8_t c) {
  return c == 0x00 || c == 0x09 || c == 0x0A || c == 0x0C || c == 0x0D ||
      c == 0x20;
}

static bool is_delimiter(uint8_t c) {
  return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' ||
      c == '{' || c == '}' || c == '/' || c == '%';
}

bool gpdf_is_regular(uint8_t c) {
  return !gpdf_is_space(c) && !is_delimiter(c);
}

static int hex_value(uint8_t c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'A' && c <= 'F') {
    return c - 'A' + 10;
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  return -1;
}

void gpdf_lexer_init(gpdf_Lexer * lexer, const void * data, size_t length,
    const GPDF_Allocator * allocator, const GPDF_Limits * limits) {
  memset(lexer, 0, sizeof *lexer);
  lexer->data = data;
  lexer->length = length;
  lexer->allocator = allocator;
  lexer->limits = limits;
}

void gpdf_lexer_clear(gpdf_Lexer * lexer) {
  lexer->allocator->free_fn(lexer->allocator->ctx, lexer->scratch);
  lexer->scratch = NULL;
  lexer->scratch_capacity = 0;
}

void gpdf_lexer_skip(gpdf_Lexer * lexer) {
  while (lexer->position < lexer->length) {
    uint8_t c = lexer->data[lexer->position];
    if (gpdf_is_space(c)) {
      lexer->position++;
    } else if (c == '%') {
      /* A comment runs to the end of its line and counts as white space. */
      while (lexer->position < lexer->length &&
          lexer->data[lexer->position] != 0x0A &&
          lexer->data[lexer->position] != 0x0D) {
        lexer->position++;
      }
    } else {
      break;
    }
  }
}

static GPDF_Result fail(gpdf_Lexer * lexer, GPDF_Result result,
    GPDF_DiagnosticCode code, size_t offset) {
  lexer->error = code;
  lexer->error_offset = offset;
  return result;
}

/** Add a decoded byte to the scratch buffer, up to `max` of them. */
static GPDF_Result put(gpdf_Lexer * lexer, gpdf_Token * token, uint8_t byte,
    uint32_t max, GPDF_DiagnosticCode over) {
  if (token->length >= max) {
    return fail(lexer, GPDF_ERR_LIMIT, over, token->offset);
  }
  if (token->length == lexer->scratch_capacity) {
    size_t grown = lexer->scratch_capacity ? lexer->scratch_capacity * 2 : 64;
    uint8_t * scratch = lexer->allocator->realloc_fn(
        lexer->allocator->ctx, lexer->scratch, grown);
    if (!scratch) {
      return fail(lexer, GPDF_ERR_OOM, GPDF_DIAG_NONE, token->offset);
    }
    lexer->scratch = scratch;
    lexer->scratch_capacity = grown;
  }
  lexer->scratch[token->length++] = byte;
  return GPDF_OK;
}

#define PUT(byte, max, over)                                                   \
  do {                                                                         \
    GPDF_Result put_result = put(lexer, token, (uint8_t)(byte), max, over);    \
    if (put_result != GPDF_OK) {                                               \
      return put_result;                                                       \
    }                                                                          \
  } while (0)

#define PUT_STRING(byte)                                                       \
  PUT(byte, lexer->limits->max_string_bytes, GPDF_DIAG_LIMIT_STRING)

/** After `(`: a literal string (7.3.4.2). */
static GPDF_Result literal_string(gpdf_Lexer * lexer, gpdf_Token * token) {
  size_t depth = 1;
  token->type = GPDF_TOKEN_STRING;
  while (lexer->position < lexer->length) {
    uint8_t c = lexer->data[lexer->position++];
    if (c == '(') {
      depth++;
    } else if (c == ')') {
      if (!--depth) {
        return GPDF_OK;
      }
    } else if (c == 0x0D) {
      /* An end of line in a string is one line feed, however it is written. */
      if (lexer->position < lexer->length &&
          lexer->data[lexer->position] == 0x0A) {
        lexer->position++;
      }
      c = 0x0A;
    } else if (c == '\\') {
      if (lexer->position >= lexer->length) {
        break;
      }
      c = lexer->data[lexer->position++];
      switch (c) {
      case 'n':
        c = 0x0A;
        break;
      case 'r':
        c = 0x0D;
        break;
      case 't':
        c = 0x09;
        break;
      case 'b':
        c = 0x08;
        break;
      case 'f':
        c = 0x0C;
        break;
      case 0x0D:
        /* A reverse solidus at the end of a line joins the lines. */
        if (lexer->position < lexer->length &&
            lexer->data[lexer->position] == 0x0A) {
          lexer->position++;
        }
        continue;
      case 0x0A:
        continue;
      default:
        if (c >= '0' && c <= '7') {
          unsigned value = c - '0';
          for (int i = 0; i < 2 && lexer->position < lexer->length &&
              lexer->data[lexer->position] >= '0' &&
              lexer->data[lexer->position] <= '7';
              i++) {
            value = value * 8 + (lexer->data[lexer->position++] - '0');
          }
          c = (uint8_t)(value & 0xFF); /* High-order overflow is ignored. */
        }
        /* Before any other character the reverse solidus is ignored. */
        break;
      }
    }
    PUT_STRING(c);
  }
  return fail(
      lexer, GPDF_ERR_CORRUPT, GPDF_DIAG_UNEXPECTED_END, token->offset);
}

/** After `<`: a hexadecimal string (7.3.4.3). */
static GPDF_Result hex_string(gpdf_Lexer * lexer, gpdf_Token * token) {
  int high = -1;
  token->type = GPDF_TOKEN_STRING;
  while (lexer->position < lexer->length) {
    size_t at = lexer->position;
    uint8_t c = lexer->data[lexer->position++];
    int digit;
    if (gpdf_is_space(c)) {
      continue;
    }
    if (c == '>') {
      if (high >= 0) {
        PUT_STRING(high << 4); /* A missing last digit is 0. */
      }
      return GPDF_OK;
    }
    digit = hex_value(c);
    if (digit < 0) {
      return fail(lexer, GPDF_ERR_CORRUPT, GPDF_DIAG_BAD_HEX_DIGIT, at);
    }
    if (high < 0) {
      high = digit;
    } else {
      PUT_STRING(high << 4 | digit);
      high = -1;
    }
  }
  return fail(
      lexer, GPDF_ERR_CORRUPT, GPDF_DIAG_UNEXPECTED_END, token->offset);
}

/** After `/`: a name (7.3.5). */
static GPDF_Result name(gpdf_Lexer * lexer, gpdf_Token * token) {
  token->type = GPDF_TOKEN_NAME;
  while (lexer->position < lexer->length &&
      gpdf_is_regular(lexer->data[lexer->position])) {
    uint8_t c = lexer->data[lexer->position++];
    if (c == '#') {
      int high = lexer->position < lexer->length
          ? hex_value(lexer->data[lexer->position])
          : -1;
      int low = lexer->position + 1 < lexer->length
          ? hex_value(lexer->data[lexer->position + 1])
          : -1;
      if (high < 0 || low < 0) {
        token->flaw = GPDF_DIAG_NAME_BAD_ESCAPE;
      } else {
        lexer->position += 2;
        c = (uint8_t)(high << 4 | low);
        if (!c) {
          token->flaw = GPDF_DIAG_NAME_NUL;
        }
      }
    }
    PUT(c, lexer->limits->max_name_bytes, GPDF_DIAG_LIMIT_NAME);
  }
  return GPDF_OK;
}

/**
 * A run of regular characters: an integer, a real (7.3.3), or a keyword.  There
 * is no exponent and no other radix.
 */
static GPDF_Result word(gpdf_Lexer * lexer, gpdf_Token * token) {
  const uint8_t * text = lexer->data + token->offset;
  size_t length;
  size_t i = 0;
  size_t digits = 0;
  size_t periods = 0;
  bool overflow = false;
  uint64_t magnitude = 0;
  bool negative;

  while (lexer->position < lexer->length &&
      gpdf_is_regular(lexer->data[lexer->position])) {
    lexer->position++;
  }
  length = lexer->position - token->offset;
  token->type = GPDF_TOKEN_KEYWORD;
  token->bytes = text;
  token->length = length;

  negative = text[0] == '-';
  if (text[0] == '+' || text[0] == '-') {
    i = 1;
  }
  for (; i < length; i++) {
    if (text[i] >= '0' && text[i] <= '9') {
      unsigned digit = text[i] - '0';
      digits++;
      if (magnitude > (UINT64_MAX - digit) / 10) {
        overflow = true;
      } else {
        magnitude = magnitude * 10 + digit;
      }
    } else if (text[i] == '.') {
      periods++;
    } else {
      return GPDF_OK; /* A keyword. */
    }
  }
  if (!digits || periods > 1) {
    return GPDF_OK;
  }
  if (!periods &&
      (overflow || magnitude > (uint64_t)INT64_MAX + (negative ? 1u : 0u))) {
    token->flaw = GPDF_DIAG_INTEGER_AS_REAL;
    periods = 1;
  }
  if (!periods) {
    token->type = GPDF_TOKEN_INTEGER;
    token->integer = negative && magnitude
        ? -(int64_t)(magnitude - 1) - 1
        : (int64_t)magnitude;
    return GPDF_OK;
  }
  token->type = GPDF_TOKEN_REAL;
  if (gmath_decimal_parse(
          (const char *)text, length, &token->real, NULL, NULL) != GMATH_OK) {
    return fail(lexer, GPDF_ERR_INTERNAL, GPDF_DIAG_NONE, token->offset);
  }
  if (!(token->real - token->real == 0.0)) {
    return fail(
        lexer, GPDF_ERR_CORRUPT, GPDF_DIAG_NUMBER_RANGE, token->offset);
  }
  return GPDF_OK;
}

GPDF_Result gpdf_lex(gpdf_Lexer * lexer, gpdf_Token * token) {
  GPDF_Result result;
  uint8_t c;
  uint8_t next;

  gpdf_lexer_skip(lexer);
  memset(token, 0, sizeof *token);
  token->offset = lexer->position;
  if (lexer->position >= lexer->length) {
    token->type = GPDF_TOKEN_END;
    return GPDF_OK;
  }
  c = lexer->data[lexer->position];
  if (gpdf_is_regular(c)) {
    return word(lexer, token);
  }
  lexer->position++;
  next = lexer->position < lexer->length ? lexer->data[lexer->position] : 0;
  switch (c) {
  case '(':
    result = literal_string(lexer, token);
    break;
  case '/':
    result = name(lexer, token);
    break;
  case '<':
    if (next == '<') {
      lexer->position++;
      token->type = GPDF_TOKEN_DICT_OPEN;
      return GPDF_OK;
    }
    result = hex_string(lexer, token);
    break;
  case '>':
    if (next == '>') {
      lexer->position++;
      token->type = GPDF_TOKEN_DICT_CLOSE;
      return GPDF_OK;
    }
    return fail(lexer, GPDF_ERR_CORRUPT, GPDF_DIAG_UNEXPECTED_TOKEN,
        token->offset);
  case '[':
    token->type = GPDF_TOKEN_ARRAY_OPEN;
    return GPDF_OK;
  case ']':
    token->type = GPDF_TOKEN_ARRAY_CLOSE;
    return GPDF_OK;
  case '{':
    token->type = GPDF_TOKEN_BRACE_OPEN;
    return GPDF_OK;
  case '}':
    token->type = GPDF_TOKEN_BRACE_CLOSE;
    return GPDF_OK;
  default: /* A `)` that closes nothing. */
    return fail(lexer, GPDF_ERR_CORRUPT, GPDF_DIAG_UNEXPECTED_TOKEN,
        token->offset);
  }
  /* Set here: an empty string or name has no scratch buffer to point into. */
  token->bytes = token->length ? lexer->scratch : (const uint8_t *)"";
  return result;
}

bool gpdf_token_is(const gpdf_Token * token, const char * keyword) {
  return token->type == GPDF_TOKEN_KEYWORD &&
      token->length == strlen(keyword) &&
      !memcmp(token->bytes, keyword, token->length);
}
