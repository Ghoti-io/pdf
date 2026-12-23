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
 * @file lex.h
 *
 * Tokens (ISO 32000-1, 7.2).  The lexer reports nothing itself: a token carries
 * what was wrong with it, and whoever consumes the token says so.
 */

#ifndef GHOTI_IO_GPDF_SRC_OBJECT_LEX_H
#define GHOTI_IO_GPDF_SRC_OBJECT_LEX_H

#include "internal.h"

#include <ghoti.io/pdf/macros.h>

typedef enum {
  GPDF_TOKEN_END,
  GPDF_TOKEN_INTEGER,
  GPDF_TOKEN_REAL,
  GPDF_TOKEN_STRING,
  GPDF_TOKEN_NAME,
  GPDF_TOKEN_ARRAY_OPEN,
  GPDF_TOKEN_ARRAY_CLOSE,
  GPDF_TOKEN_DICT_OPEN,
  GPDF_TOKEN_DICT_CLOSE,
  GPDF_TOKEN_BRACE_OPEN,
  GPDF_TOKEN_BRACE_CLOSE,
  GPDF_TOKEN_KEYWORD
} gpdf_TokenType;

typedef struct gpdf_Token {
  gpdf_TokenType type;
  size_t offset;            /* Where it starts. */
  int64_t integer;          /* For an integer. */
  double real;              /* For a real. */
  const uint8_t * bytes;    /* Decoded string or name, or the keyword. */
  size_t length;
  GPDF_DiagnosticCode flaw; /* Accepted, but to be reported. */
} gpdf_Token;

typedef struct gpdf_Lexer {
  const uint8_t * data;
  size_t length;
  size_t position;
  const GPDF_Allocator * allocator;
  const GPDF_Limits * limits;
  uint8_t * scratch; /* Where strings and names are decoded. */
  size_t scratch_capacity;
  size_t error_offset; /* Set when gpdf_lex() fails. */
  GPDF_DiagnosticCode error;
} gpdf_Lexer;

/** Start on a buffer.  `limits` and `allocator` must not be NULL. */
void gpdf_lexer_init(gpdf_Lexer * lexer, const void * data, size_t length,
    const GPDF_Allocator * allocator, const GPDF_Limits * limits);

/** Free what the lexer allocated. */
void gpdf_lexer_clear(gpdf_Lexer * lexer);

/** Skip white space and comments. */
void gpdf_lexer_skip(gpdf_Lexer * lexer);

/**
 * Read the next token.  Its bytes last until the next call.  On failure
 * `lexer->error` and `lexer->error_offset` say why.
 */
GPDF_Result gpdf_lex(gpdf_Lexer * lexer, gpdf_Token * token);

/** Whether a token is the keyword given. */
bool gpdf_token_is(const gpdf_Token * token, const char * keyword);

/** The white-space characters of Table 1. */
bool gpdf_is_space(uint8_t c);

/** Neither white space nor a delimiter. */
bool gpdf_is_regular(uint8_t c);

#endif // GHOTI_IO_GPDF_SRC_OBJECT_LEX_H
