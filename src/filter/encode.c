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
 * @file encode.c
 *
 * The filters written: Flate through Ghoti.io Compress, the two ASCII forms,
 * and the PNG predictors.
 */

#include <ghoti.io/pdf/macros.h>

#include <ghoti.io/pdf/encode.h>

#include "encode.h"

#include <ghoti.io/compress/compress.h>
#include <ghoti.io/compress/deflate.h>
#include <ghoti.io/compress/options.h>
#include <ghoti.io/compress/registry.h>
#include <ghoti.io/compress/zlib.h>

#include <stdlib.h>
#include <string.h>

static GPDF_Result from_compress(gcomp_status_t status) {
  switch (status) {
  case GCOMP_OK:
    return GPDF_OK;
  case GCOMP_ERR_MEMORY:
    return GPDF_ERR_OOM;
  case GCOMP_ERR_LIMIT:
    return GPDF_ERR_LIMIT;
  default:
    return GPDF_ERR_INTERNAL;
  }
}

GPDF_Result gpdf_flate(const GPDF_Allocator * allocator, const uint8_t * data,
    size_t length, int level, uint8_t ** out, size_t * out_length) {
  gcomp_registry_t * registry = NULL;
  gcomp_options_t * options = NULL;
  uint8_t * bytes = NULL;
  size_t bound = 0;
  size_t written = 0;
  gcomp_status_t status =
      gcomp_registry_create((void *)(uintptr_t)allocator, &registry);

  if (status == GCOMP_OK) {
    status = gcomp_method_deflate_register(registry);
  }
  if (status == GCOMP_OK) {
    status = gcomp_method_zlib_register(registry);
  }
  if (status == GCOMP_OK) {
    status = gcomp_options_create_with_allocator(allocator, &options);
  }
  if (status == GCOMP_OK && level) {
    status = gcomp_options_set_int64(options, "deflate.level", level);
  }
  if (status == GCOMP_OK) {
    status =
        gcomp_encode_bound(registry, "zlib", options, length, &bound);
  }
  if (status == GCOMP_OK) {
    bytes = allocator->malloc_fn(allocator->ctx, bound ? bound : 1);
    status = bytes ? gcomp_encode_buffer(registry, "zlib", options, data,
                         length, bytes, bound, &written)
                   : GCOMP_ERR_MEMORY;
  }
  gcomp_options_destroy(options);
  gcomp_registry_destroy(registry);
  if (status != GCOMP_OK) {
    allocator->free_fn(allocator->ctx, bytes);
    return from_compress(status);
  }
  *out = bytes;
  *out_length = written;
  return GPDF_OK;
}

static GPDF_Result ascii_hex(const GPDF_Allocator * allocator,
    const uint8_t * data, size_t length, uint8_t ** out, size_t * out_length) {
  static const char digits[] = "0123456789ABCDEF";
  uint8_t * bytes;
  size_t at = 0;

  if (length > SIZE_MAX / 3) {
    return GPDF_ERR_LIMIT;
  }
  bytes = allocator->malloc_fn(allocator->ctx, length * 2 + length / 32 + 1);
  if (!bytes) {
    return GPDF_ERR_OOM;
  }
  for (size_t i = 0; i < length; i++) {
    if (i && i % 32 == 0) {
      bytes[at++] = '\n';
    }
    bytes[at++] = (uint8_t)digits[data[i] >> 4];
    bytes[at++] = (uint8_t)digits[data[i] & 15];
  }
  bytes[at++] = '>';
  *out = bytes;
  *out_length = at;
  return GPDF_OK;
}

/* Five digits to four bytes, a line broken every 75, and `z` for four zeros. */
static GPDF_Result ascii85(const GPDF_Allocator * allocator,
    const uint8_t * data, size_t length, uint8_t ** out, size_t * out_length) {
  uint8_t * bytes;
  size_t at = 0;
  size_t line = 0;

  if (length > SIZE_MAX / 2) {
    return GPDF_ERR_LIMIT;
  }
  /* 5 for 4, a break per 75, and the end. */
  bytes = allocator->malloc_fn(allocator->ctx, length + length / 2 + 16);
  if (!bytes) {
    return GPDF_ERR_OOM;
  }
  for (size_t i = 0; i < length; i += 4) {
    size_t have = length - i < 4 ? length - i : 4;
    uint32_t group = 0;
    char digits[5];
    size_t count = have + 1;
    for (size_t j = 0; j < 4; j++) {
      group = group << 8 | (j < have ? data[i + j] : 0u);
    }
    if (!group && have == 4) {
      digits[0] = 'z';
      count = 1;
    } else {
      for (int j = 4; j >= 0; j--) {
        digits[j] = (char)('!' + group % 85);
        group /= 85;
      }
    }
    if (line + count > 75) {
      bytes[at++] = '\n';
      line = 0;
    }
    memcpy(bytes + at, digits, count);
    at += count;
    line += count;
  }
  bytes[at++] = '~';
  bytes[at++] = '>';
  *out = bytes;
  *out_length = at;
  return GPDF_OK;
}

GPDF_Result gpdf_encode(const GPDF_Allocator * allocator,
    GPDF_Encoding encoding, const void * data, size_t length, uint8_t ** out,
    size_t * out_length) {
  if (!out || !out_length || (!data && length)) {
    return GPDF_ERR_INVALID;
  }
  if (!allocator) {
    allocator = gpdf_allocator_default();
  }
  switch (encoding) {
  case GPDF_ENCODE_FLATE:
    return gpdf_flate(allocator, data ? data : (const void *)"", length, 0,
        out, out_length);
  case GPDF_ENCODE_ASCII_HEX:
    return ascii_hex(allocator, data, length, out, out_length);
  case GPDF_ENCODE_ASCII85:
    return ascii85(allocator, data, length, out, out_length);
  case GPDF_ENCODE_COUNT:
    break;
  }
  return GPDF_ERR_INVALID;
}

static uint8_t paeth(uint8_t left, uint8_t up, uint8_t corner) {
  int p = left + up - corner;
  int a = abs(p - left);
  int b = abs(p - up);
  int c = abs(p - corner);
  return a <= b && a <= c ? left : b <= c ? up : corner;
}

/* One row under one filter, and how far from zero its bytes are. */
static uint64_t filter_row(unsigned filter, const uint8_t * row,
    const uint8_t * above, size_t width, size_t back, uint8_t * out) {
  uint64_t score = 0;
  for (size_t i = 0; i < width; i++) {
    uint8_t left = i >= back ? row[i - back] : 0;
    uint8_t up = above ? above[i] : 0;
    uint8_t corner = above && i >= back ? above[i - back] : 0;
    uint8_t guess = filter == 0 ? 0
        : filter == 1          ? left
        : filter == 2          ? up
        : filter == 3          ? (uint8_t)((left + up) / 2)
                               : paeth(left, up, corner);
    uint8_t value = (uint8_t)(row[i] - guess);
    out[i] = value;
    score += value < 128 ? value : 256u - value;
  }
  return score;
}

GPDF_Result gpdf_predict_png(const GPDF_Allocator * allocator,
    const uint8_t * data, size_t rows, size_t width, size_t back, int filter,
    uint8_t * out) {
  uint8_t * trial = NULL;

  if (filter < 0) {
    trial = allocator->malloc_fn(allocator->ctx, width);
    if (!trial) {
      return GPDF_ERR_OOM;
    }
  }
  for (size_t r = 0; r < rows; r++) {
    const uint8_t * row = data + r * width;
    const uint8_t * above = r ? row - width : NULL;
    uint8_t * to = out + r * (width + 1);
    if (filter >= 0) {
      to[0] = (uint8_t)filter;
      filter_row((unsigned)filter, row, above, width, back, to + 1);
    } else {
      uint64_t best = UINT64_MAX;
      for (unsigned f = 0; f < 5; f++) {
        uint64_t score = filter_row(f, row, above, width, back, trial);
        if (score < best) {
          best = score;
          to[0] = (uint8_t)f;
          memcpy(to + 1, trial, width);
        }
      }
    }
  }
  allocator->free_fn(allocator->ctx, trial);
  return GPDF_OK;
}

GPDF_Result gpdf_encode_png_predictor(const GPDF_Allocator * allocator,
    uint32_t colors, uint32_t bits, uint32_t columns, const void * data,
    size_t length, uint8_t ** out, size_t * out_length) {
  uint64_t samples;
  uint64_t width;
  size_t back;
  size_t rows;
  uint8_t * bytes;
  GPDF_Result result;

  if (!out || !out_length || (!data && length) || !colors || !columns ||
      (bits != 1 && bits != 2 && bits != 4 && bits != 8 && bits != 16)) {
    return GPDF_ERR_INVALID;
  }
  if (!allocator) {
    allocator = gpdf_allocator_default();
  }
  samples = (uint64_t)colors * columns;
  if (samples > (UINT64_MAX - 7) / bits ||
      (samples * bits + 7) / 8 >= SIZE_MAX / 2 || length > SIZE_MAX / 2) {
    return GPDF_ERR_LIMIT;
  }
  width = (samples * bits + 7) / 8;
  if (length % width) {
    return GPDF_ERR_INVALID;
  }
  rows = length / (size_t)width;
  back = (size_t)(((uint64_t)colors * bits + 7) / 8);
  bytes = allocator->malloc_fn(allocator->ctx, length + rows + 1);
  if (!bytes) {
    return GPDF_ERR_OOM;
  }
  result = gpdf_predict_png(
      allocator, data, rows, (size_t)width, back, -1, bytes);
  if (result != GPDF_OK) {
    allocator->free_fn(allocator->ctx, bytes);
    return result;
  }
  *out = bytes;
  *out_length = length + rows;
  return GPDF_OK;
}
