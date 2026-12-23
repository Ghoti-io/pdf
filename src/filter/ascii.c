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
 * @file ascii.c
 *
 * ASCIIHexDecode, ASCII85Decode and RunLengthDecode (7.4.2, 7.4.3, 7.4.5).
 */

#include "../object/lex.h"
#include "filters.h"

#include <string.h>

GPDF_Result gpdf_decode_ascii_hex(const uint8_t * data, size_t length,
    gpdf_Buffer * out) {
  int high = -1;
  for (size_t i = 0; i <= length; i++) {
    uint8_t c = i < length ? data[i] : '>';
    int digit;
    if (gpdf_is_space(c)) {
      continue;
    }
    if (c == '>') {
      if (i == length) {
        out->note = GPDF_DIAG_FILTER_TRUNCATED;
      }
      break;
    }
    if (c >= '0' && c <= '9') {
      digit = c - '0';
    } else if (c >= 'A' && c <= 'F') {
      digit = c - 'A' + 10;
    } else if (c >= 'a' && c <= 'f') {
      digit = c - 'a' + 10;
    } else {
      return GPDF_ERR_CORRUPT;
    }
    if (high < 0) {
      high = digit;
    } else {
      uint8_t byte = (uint8_t)(high << 4 | digit);
      GPDF_Result result = gpdf_buffer_append(out, &byte, 1);
      if (result != GPDF_OK) {
        return result;
      }
      high = -1;
    }
  }
  if (high >= 0) {
    uint8_t byte = (uint8_t)(high << 4); /* A missing last digit is 0. */
    return gpdf_buffer_append(out, &byte, 1);
  }
  return GPDF_OK;
}

/** Write the first `count` bytes of a group's value. */
static GPDF_Result group(gpdf_Buffer * out, uint64_t value, size_t count) {
  uint8_t bytes[4];
  if (value > UINT32_MAX) {
    return GPDF_ERR_CORRUPT;
  }
  bytes[0] = (uint8_t)(value >> 24);
  bytes[1] = (uint8_t)(value >> 16);
  bytes[2] = (uint8_t)(value >> 8);
  bytes[3] = (uint8_t)value;
  return gpdf_buffer_append(out, bytes, count);
}

GPDF_Result gpdf_decode_ascii85(const uint8_t * data, size_t length,
    gpdf_Buffer * out) {
  uint64_t value = 0;
  size_t digits = 0;
  size_t i = 0;
  bool ended = false;
  GPDF_Result result;
  for (; i < length && !ended; i++) {
    uint8_t c = data[i];
    if (gpdf_is_space(c)) {
      continue;
    }
    if (c >= '!' && c <= 'u') {
      value = value * 85 + (uint64_t)(c - '!');
      if (++digits == 5) {
        result = group(out, value, 4);
        if (result != GPDF_OK) {
          return result;
        }
        value = 0;
        digits = 0;
      }
    } else if (c == 'z' && !digits) {
      result = group(out, 0, 4);
      if (result != GPDF_OK) {
        return result;
      }
    } else if (c == '~') {
      /* The end marker is `~>`; white space may split it. */
      while (i + 1 < length && gpdf_is_space(data[i + 1])) {
        i++;
      }
      if (i + 1 < length && data[i + 1] != '>') {
        return GPDF_ERR_CORRUPT;
      }
      ended = i + 1 < length;
      break;
    } else {
      return GPDF_ERR_CORRUPT;
    }
  }
  if (!ended) {
    out->note = GPDF_DIAG_FILTER_TRUNCATED;
  }
  if (digits == 1) {
    return GPDF_ERR_CORRUPT; /* A final group of one character is impossible. */
  }
  if (digits) {
    /* The encoder dropped the last digits of a padded group; the largest digit
     * in their place rounds back to the bytes it had. */
    for (size_t k = digits; k < 5; k++) {
      value = value * 85 + 84;
    }
    return group(out, value, digits - 1);
  }
  return GPDF_OK;
}

GPDF_Result gpdf_decode_run_length(const uint8_t * data, size_t length,
    gpdf_Buffer * out) {
  size_t i = 0;
  while (i < length) {
    unsigned run = data[i++];
    GPDF_Result result;
    if (run == 128) {
      return GPDF_OK;
    }
    if (run < 128) {
      size_t wanted = run + 1u;
      size_t got = length - i < wanted ? length - i : wanted;
      result = gpdf_buffer_append(out, data + i, got);
      i += got;
    } else {
      uint8_t repeated[128];
      if (i == length) {
        break;
      }
      memset(repeated, data[i++], sizeof repeated);
      result = gpdf_buffer_append(out, repeated, 257u - run);
    }
    if (result != GPDF_OK) {
      return result;
    }
  }
  out->note = GPDF_DIAG_FILTER_TRUNCATED;
  return GPDF_OK;
}
