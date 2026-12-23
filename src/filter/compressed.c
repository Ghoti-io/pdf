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
 * @file compressed.c
 *
 * FlateDecode and LZWDecode (7.4.4), through Ghoti.io Compress.  The output is
 * taken a buffer at a time, so a bomb is stopped at the cap and not after it.
 */

#include "filters.h"

#include <ghoti.io/compress/compress.h>
#include <ghoti.io/compress/deflate.h>
#include <ghoti.io/compress/lzw.h>
#include <ghoti.io/compress/options.h>
#include <ghoti.io/compress/registry.h>
#include <ghoti.io/compress/stream.h>
#include <ghoti.io/compress/zlib.h>

/** How much output room is offered at a time. */
#define STEP 16384u

static GPDF_Result from_compress(gcomp_status_t status) {
  switch (status) {
  case GCOMP_OK:
    return GPDF_OK;
  case GCOMP_ERR_MEMORY:
    return GPDF_ERR_OOM;
  case GCOMP_ERR_LIMIT:
    return GPDF_ERR_LIMIT;
  case GCOMP_ERR_CORRUPT:
    return GPDF_ERR_CORRUPT;
  default:
    return GPDF_ERR_INTERNAL;
  }
}

/**
 * Offer the decoder up to STEP bytes of room past what is held.  At the cap the
 * room is one byte that is not kept, to tell "exactly full" from "more".
 */
static GPDF_Result room(gpdf_Buffer * out, uint8_t * spare,
    gcomp_buffer_t * window) {
  size_t left = out->cap - out->length;
  GPDF_Result result;
  window->used = 0;
  if (!left) {
    window->data = spare;
    window->size = 1;
    return GPDF_OK;
  }
  window->size = left < STEP ? left : STEP;
  result = gpdf_buffer_reserve(out, window->size);
  if (result != GPDF_OK) {
    return result;
  }
  window->data = out->data + out->length;
  return GPDF_OK;
}

/** Keep what a call wrote into the window. */
static GPDF_Result kept(gpdf_Buffer * out, const uint8_t * spare,
    const gcomp_buffer_t * window) {
  if (window->data == spare) {
    return window->used ? GPDF_ERR_LIMIT : GPDF_OK;
  }
  out->length += window->used;
  return GPDF_OK;
}

static GPDF_Result run(gcomp_decoder_t * decoder, const uint8_t * data,
    size_t length, gpdf_Buffer * out) {
  gcomp_buffer_t input = {(void *)(uintptr_t)data, length, 0};
  gcomp_buffer_t window = {NULL, 0, 0};
  uint8_t spare = 0;
  gcomp_status_t status = GCOMP_OK;
  GPDF_Result result;
  bool finishing = false;

  /* Feed the input, and go on while the decoder fills what it is given. */
  do {
    size_t consumed = input.used;
    result = room(out, &spare, &window);
    if (result != GPDF_OK) {
      return result;
    }
    status = gcomp_decoder_update(decoder, &input, &window);
    result = kept(out, &spare, &window);
    if (result != GPDF_OK) {
      return result;
    }
    if (status != GCOMP_OK) {
      break;
    }
    if (input.used == consumed && !window.used) {
      break; /* No progress: the rest is not part of the stream. */
    }
  } while (input.used < input.size || window.used == window.size);

  if (status == GCOMP_OK) {
    finishing = true;
    do {
      result = room(out, &spare, &window);
      if (result != GPDF_OK) {
        return result;
      }
      status = gcomp_decoder_finish(decoder, &window);
      result = kept(out, &spare, &window);
      if (result != GPDF_OK) {
        return result;
      }
    } while (status == GCOMP_ERR_LIMIT && window.used);
  }

  if (status == GCOMP_ERR_UNSUPPORTED) {
    /* A zlib header asking for a preset dictionary, which a PDF cannot give. */
    return GPDF_ERR_CORRUPT;
  }
  result = from_compress(status);
  if (result == GPDF_ERR_CORRUPT && (out->length || input.used == length)) {
    /* It ends early, or went wrong after giving something: keep that. */
    out->note =
        finishing ? GPDF_DIAG_FILTER_TRUNCATED : GPDF_DIAG_FILTER_DAMAGED;
    return GPDF_OK;
  }
  return result;
}

static GPDF_Result inflate_with(const uint8_t * data, size_t length,
    const char * method, const bool * early_change, gpdf_Buffer * out) {
  gcomp_registry_t * registry = NULL;
  gcomp_options_t * options = NULL;
  gcomp_decoder_t * decoder = NULL;
  gcomp_status_t status;
  GPDF_Result result;

  status = gcomp_registry_create(
      (void *)(uintptr_t)out->allocator, &registry);
  if (status == GCOMP_OK) {
    if (early_change) {
      status = gcomp_method_lzw_register(registry);
    } else {
      status = gcomp_method_deflate_register(registry);
      if (status == GCOMP_OK) {
        status = gcomp_method_zlib_register(registry);
      }
    }
  }
  if (status == GCOMP_OK) {
    status = gcomp_options_create_with_allocator(out->allocator, &options);
  }
  /* The cap on the output is held here, so compress's own are off. */
  if (status == GCOMP_OK) {
    status = gcomp_options_set_uint64(options, "limits.max_output_bytes", 0);
  }
  if (status == GCOMP_OK) {
    status =
        gcomp_options_set_uint64(options, "limits.max_expansion_ratio", 0);
  }
  if (status == GCOMP_OK && early_change) {
    status = gcomp_options_set_string(options, "lzw.format", "tiff");
    if (status == GCOMP_OK) {
      status = gcomp_options_set_bool(
          options, "lzw.early_change", *early_change);
    }
  }
  if (status == GCOMP_OK) {
    status = gcomp_decoder_create(registry, method, options, &decoder);
  }
  result = status == GCOMP_OK ? run(decoder, data, length, out)
                              : from_compress(status);
  gcomp_decoder_destroy(decoder);
  gcomp_options_destroy(options);
  gcomp_registry_destroy(registry);
  return result;
}

GPDF_Result gpdf_decode_flate(const uint8_t * data, size_t length,
    gpdf_Buffer * out) {
  return inflate_with(data, length, "zlib", NULL, out);
}

GPDF_Result gpdf_decode_lzw(const uint8_t * data, size_t length,
    bool early_change, gpdf_Buffer * out) {
  return inflate_with(data, length, "lzw", &early_change, out);
}
