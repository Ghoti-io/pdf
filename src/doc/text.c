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
 * Text strings (7.9.2, and Annex D for PDFDocEncoding).
 */

#include <ghoti.io/pdf/macros.h>
#include "shared.h"

#include <ghoti.io/pdf/text.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define REPLACEMENT 0xFFFDu

/* PDFDocEncoding where it differs from Latin-1: 0x18 to 0x1F. */
static const uint16_t LOW[] = {
    0x02D8, 0x02C7, 0x02C6, 0x02D9, 0x02DD, 0x02DB, 0x02DA, 0x02DC};

/* And 0x80 to 0xA0. */
static const uint16_t HIGH[] = {0x2022, 0x2020, 0x2021, 0x2026, 0x2014, 0x2013,
    0x0192, 0x2044, 0x2039, 0x203A, 0x2212, 0x2030, 0x201E, 0x201C, 0x201D,
    0x2018, 0x2019, 0x201A, 0x2122, 0xFB01, 0xFB02, 0x0141, 0x0152, 0x0160,
    0x0178, 0x017D, 0x0131, 0x0142, 0x0153, 0x0161, 0x017E, REPLACEMENT,
    0x20AC};

static size_t put(char * out, uint32_t c) {
  if (c < 0x80) {
    out[0] = (char)c;
    return 1;
  }
  if (c < 0x800) {
    out[0] = (char)(0xC0 | (c >> 6));
    out[1] = (char)(0x80 | (c & 0x3F));
    return 2;
  }
  if (c < 0x10000) {
    out[0] = (char)(0xE0 | (c >> 12));
    out[1] = (char)(0x80 | ((c >> 6) & 0x3F));
    out[2] = (char)(0x80 | (c & 0x3F));
    return 3;
  }
  out[0] = (char)(0xF0 | (c >> 18));
  out[1] = (char)(0x80 | ((c >> 12) & 0x3F));
  out[2] = (char)(0x80 | ((c >> 6) & 0x3F));
  out[3] = (char)(0x80 | (c & 0x3F));
  return 4;
}

/* The unit at `i`, its bytes the other way round where the mark says so. */
static uint32_t unit(const uint8_t * bytes, size_t i) {
  return bytes[0] == 0xFE ? (uint32_t)bytes[i] << 8 | bytes[i + 1]
                          : (uint32_t)bytes[i + 1] << 8 | bytes[i];
}

static size_t utf16(const uint8_t * bytes, size_t length, char * out) {
  size_t made = 0;
  size_t i = 2;
  bool escape = false;

  while (i + 1 < length) {
    uint32_t c = unit(bytes, i);
    i += 2;
    /* A language escape: everything from one U+001B to the next (7.9.2.2). */
    if (c == 0x1B) {
      escape = !escape;
      continue;
    }
    if (escape) {
      continue;
    }
    if (c >= 0xD800 && c < 0xE000) {
      if (c < 0xDC00 && i + 1 < length && unit(bytes, i) >= 0xDC00 &&
          unit(bytes, i) < 0xE000) {
        c = 0x10000 + ((c - 0xD800) << 10) + (unit(bytes, i) - 0xDC00);
        i += 2;
      } else {
        c = REPLACEMENT;
      }
    }
    made += put(out + made, c);
  }
  if (i < length && !escape) {
    made += put(out + made, REPLACEMENT);
  }
  return made;
}

/* UTF-8 as it is, but for what is not UTF-8. */
static size_t utf8(const uint8_t * bytes, size_t length, char * out) {
  size_t made = 0;
  size_t i = 3;

  while (i < length) {
    uint32_t c = bytes[i++];
    unsigned more = 0;
    uint32_t least = 0;
    unsigned n;
    if (c >= 0xF0 && c < 0xF5) {
      c &= 0x07;
      more = 3;
      least = 0x10000;
    } else if (c >= 0xE0 && c < 0xF0) {
      c &= 0x0F;
      more = 2;
      least = 0x800;
    } else if (c >= 0xC2 && c < 0xE0) {
      c &= 0x1F;
      more = 1;
      least = 0x80;
    } else if (c >= 0x80) {
      c = REPLACEMENT;
    }
    for (n = 0; n < more && i < length && (bytes[i] & 0xC0) == 0x80; n++) {
      c = c << 6 | (bytes[i++] & 0x3F);
    }
    if (n < more || c < least || c > 0x10FFFF ||
        (c >= 0xD800 && c < 0xE000)) {
      c = REPLACEMENT;
    }
    made += put(out + made, c);
  }
  return made;
}

static size_t pdfdoc(const uint8_t * bytes, size_t length, char * out) {
  size_t made = 0;
  size_t i;

  for (i = 0; i < length; i++) {
    uint32_t c = bytes[i];
    if (c >= 0x18 && c <= 0x1F) {
      c = LOW[c - 0x18];
    } else if (c >= 0x80 && c <= 0xA0) {
      c = HIGH[c - 0x80];
    } else if (c == 0x7F || c == 0xAD) {
      c = REPLACEMENT;
    }
    made += put(out + made, c);
  }
  return made;
}

static uint32_t next_character(
    const uint8_t * bytes, size_t length, size_t * at);

bool gpdf_text_to_pdfdoc(const uint8_t * bytes, size_t length, uint8_t * out,
    size_t * out_length) {
  size_t made = 0;
  size_t i = 0;

  while (i < length) {
    uint32_t c = next_character(bytes, length, &i);
    uint32_t code;
    for (code = 0; code < 256; code++) {
      uint8_t one = (uint8_t)code;
      char written[4];
      char wanted[4];
      size_t n = put(wanted, c);
      if (c != UINT32_MAX && c != REPLACEMENT &&
          pdfdoc(&one, 1, written) == n && !memcmp(written, wanted, n)) {
        break;
      }
    }
    if (code == 256) {
      return false;
    }
    out[made++] = (uint8_t)code;
  }
  *out_length = made;
  return true;
}

/* The next character of UTF-8 at `*at`, or UINT32_MAX for what is none. */
static uint32_t next_character(
    const uint8_t * bytes, size_t length, size_t * at) {
  uint32_t c = bytes[(*at)++];
  unsigned more = 0;
  uint32_t least = 0;

  if (c < 0x80) {
    return c;
  }
  if (c >= 0xC2 && c < 0xE0) {
    c &= 0x1F;
    more = 1;
    least = 0x80;
  } else if (c >= 0xE0 && c < 0xF0) {
    c &= 0x0F;
    more = 2;
    least = 0x800;
  } else if (c >= 0xF0 && c < 0xF5) {
    c &= 0x07;
    more = 3;
    least = 0x10000;
  } else {
    return UINT32_MAX;
  }
  for (; more; more--) {
    if (*at >= length || (bytes[*at] & 0xC0) != 0x80) {
      return UINT32_MAX;
    }
    c = c << 6 | (bytes[(*at)++] & 0x3F);
  }
  return c < least || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)
      ? UINT32_MAX
      : c;
}

/*
 * Printable ASCII is the same bytes in PDFDocEncoding; anything else is written
 * as UTF-16BE, which every reader takes.
 */
GPDF_Result gpdf_text_object(GPDF_Doc * doc, GPDF_Arena * arena,
    const char * text, size_t length, const GPDF_Object ** out) {
  const uint8_t * bytes = (const uint8_t *)text;
  uint8_t * made;
  size_t used = 2;
  size_t i = 0;
  bool plain = true;
  GPDF_Result result;

  while (i < length) {
    uint32_t c = next_character(bytes, length, &i);
    if (c == UINT32_MAX) {
      return GPDF_ERR_INVALID;
    }
    plain = plain &&
        ((c >= 0x20 && c < 0x7F) || c == '\t' || c == '\n' || c == '\r');
  }
  if (plain) {
    return gpdf_object_new_string(arena, text, length, out);
  }
  if (length > (SIZE_MAX - 2) / 2) {
    return GPDF_ERR_LIMIT;
  }
  /* No byte of UTF-8 becomes more than two of UTF-16. */
  made = doc->allocator->malloc_fn(doc->allocator->ctx, length * 2 + 2);
  if (!made) {
    return GPDF_ERR_OOM;
  }
  made[0] = 0xFE;
  made[1] = 0xFF;
  for (i = 0; i < length;) {
    uint32_t c = next_character(bytes, length, &i);
    if (c >= 0x10000) {
      uint32_t high = 0xD800 + ((c - 0x10000) >> 10);
      made[used++] = (uint8_t)(high >> 8);
      made[used++] = (uint8_t)high;
      c = 0xDC00 + ((c - 0x10000) & 0x3FF);
    }
    made[used++] = (uint8_t)(c >> 8);
    made[used++] = (uint8_t)c;
  }
  result = gpdf_object_new_string(arena, made, used, out);
  doc->allocator->free_fn(doc->allocator->ctx, made);
  return result;
}

GPDF_Result gpdf_text_decode(const GPDF_Allocator * allocator,
    const void * bytes, size_t length, char ** out, size_t * out_length) {
  const uint8_t * data = bytes;
  char * text;
  size_t made;

  if (!out || (!data && length)) {
    return GPDF_ERR_INVALID;
  }
  if (!allocator) {
    allocator = gpdf_allocator_default();
  }
  /* No byte becomes more than three. */
  if (length > (SIZE_MAX - 1) / 3) {
    return GPDF_ERR_LIMIT;
  }
  text = allocator->malloc_fn(allocator->ctx, length * 3 + 1);
  if (!text) {
    return GPDF_ERR_OOM;
  }
  if (length >= 2 &&
      ((data[0] == 0xFE && data[1] == 0xFF) ||
          (data[0] == 0xFF && data[1] == 0xFE))) {
    made = utf16(data, length, text);
  } else if (length >= 3 && data[0] == 0xEF && data[1] == 0xBB &&
      data[2] == 0xBF) {
    made = utf8(data, length, text);
  } else {
    made = pdfdoc(data, length, text);
  }
  text[made] = 0;
  *out = text;
  if (out_length) {
    *out_length = made;
  }
  return GPDF_OK;
}
