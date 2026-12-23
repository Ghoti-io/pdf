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
 * @file predictor.c
 *
 * Undoing the TIFF and PNG predictors (7.4.4.4).  Both work in place: a row is
 * only ever rebuilt from bytes already rebuilt.
 */

#include "filters.h"

#include <string.h>

/** The PNG Paeth predictor (RFC 2083, 6.6). */
static uint8_t paeth(int left, int up, int corner) {
  int estimate = left + up - corner;
  int a = estimate > left ? estimate - left : left - estimate;
  int b = estimate > up ? estimate - up : up - estimate;
  int c = estimate > corner ? estimate - corner : corner - estimate;
  if (a <= b && a <= c) {
    return (uint8_t)left;
  }
  return (uint8_t)(b <= c ? up : corner);
}

/**
 * The PNG predictors.  Each row has its own tag byte, which goes, so the rows
 * close up over the tags as they are rebuilt.
 */
static void png_rows(gpdf_Buffer * buffer, size_t row, size_t pixel) {
  uint8_t * data = buffer->data;
  size_t read = 0;
  size_t written = 0;
  const uint8_t * above = NULL;
  while (read < buffer->length) {
    uint8_t tag = data[read++];
    size_t n = buffer->length - read < row ? buffer->length - read : row;
    uint8_t * here = data + written;
    if (tag > 4) {
      buffer->note = GPDF_DIAG_FILTER_DAMAGED;
      break;
    }
    if (n < row) {
      buffer->note = GPDF_DIAG_FILTER_TRUNCATED;
    }
    memmove(here, data + read, n);
    read += n;
    for (size_t i = 0; i < n; i++) {
      int left = i >= pixel ? here[i - pixel] : 0;
      int up = above ? above[i] : 0;
      int corner = above && i >= pixel ? above[i - pixel] : 0;
      int add = 0;
      switch (tag) {
      case 1:
        add = left;
        break;
      case 2:
        add = up;
        break;
      case 3:
        add = (left + up) / 2;
        break;
      case 4:
        add = paeth(left, up, corner);
        break;
      default:
        break;
      }
      here[i] = (uint8_t)(here[i] + add);
    }
    above = here;
    written += n;
  }
  buffer->length = written;
}

/** Component number `index` of a row, `bits` wide, high-order first. */
static unsigned get(const uint8_t * row, size_t index, unsigned bits) {
  size_t bit = index * bits;
  if (bits == 16) {
    return (unsigned)row[bit / 8] << 8 | row[bit / 8 + 1];
  }
  return (row[bit / 8] >> (8 - bits - bit % 8)) & ((1u << bits) - 1);
}

static void put(uint8_t * row, size_t index, unsigned bits, unsigned value) {
  size_t bit = index * bits;
  if (bits == 16) {
    row[bit / 8] = (uint8_t)(value >> 8);
    row[bit / 8 + 1] = (uint8_t)value;
  } else {
    unsigned shift = (unsigned)(8 - bits - bit % 8);
    unsigned mask = ((1u << bits) - 1) << shift;
    row[bit / 8] =
        (uint8_t)((row[bit / 8] & ~mask) | ((value << shift) & mask));
  }
}

/** TIFF Predictor 2: each component is a difference from the one on its left. */
static void tiff_rows(gpdf_Buffer * buffer, size_t row, size_t colors,
    size_t components, unsigned bits) {
  for (size_t at = 0; at < buffer->length; at += row) {
    uint8_t * here = buffer->data + at;
    size_t n = buffer->length - at < row ? buffer->length - at : row;
    size_t present = n * 8 / bits;
    if (n < row) {
      buffer->note = GPDF_DIAG_FILTER_TRUNCATED;
    }
    if (present > components) {
      present = components; /* The rest of the last byte is padding. */
    }
    for (size_t i = colors; i < present; i++) {
      put(here, i, bits, get(here, i, bits) + get(here, i - colors, bits));
    }
  }
}

GPDF_Result gpdf_unpredict(const gpdf_Predictor * p, gpdf_Buffer * buffer) {
  uint64_t components;
  uint64_t row;
  if (p->predictor == 1) {
    return GPDF_OK;
  }
  if ((p->predictor != 2 && (p->predictor < 10 || p->predictor > 15)) ||
      !p->colors || !p->columns ||
      (p->bits != 1 && p->bits != 2 && p->bits != 4 && p->bits != 8 &&
          p->bits != 16)) {
    return GPDF_ERR_CORRUPT;
  }
  /* The sizes below must not overflow.  A row wider than the data is no
   * matter: both work in place, on what there is. */
  if (p->colors > UINT32_MAX || p->columns > UINT32_MAX ||
      p->colors * p->columns > UINT64_MAX / 32) {
    return GPDF_ERR_LIMIT;
  }
  components = p->colors * p->columns;
  row = (components * p->bits + 7) / 8;
  if (row > SIZE_MAX / 2) {
    return GPDF_ERR_LIMIT;
  }
  if (p->predictor == 2) {
    tiff_rows(buffer, (size_t)row, (size_t)p->colors, (size_t)components,
        p->bits);
  } else {
    png_rows(buffer, (size_t)row, (size_t)((p->colors * p->bits + 7) / 8));
  }
  return GPDF_OK;
}
