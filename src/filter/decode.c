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
 * @file decode.c
 *
 * A stream's filter chain (7.3.8, Table 5 and 7.4).
 */

#include "filters.h"

#include <string.h>

GPDF_Result gpdf_buffer_reserve(gpdf_Buffer * buffer, size_t more) {
  size_t wanted;
  size_t grown;
  uint8_t * moved;
  if (more > buffer->cap - buffer->length) {
    return GPDF_ERR_LIMIT;
  }
  wanted = buffer->length + more + 1; /* Room for the closing zero byte. */
  if (wanted <= buffer->capacity) {
    return GPDF_OK;
  }
  grown = buffer->capacity ? buffer->capacity : 64;
  while (grown < wanted) {
    grown = grown > SIZE_MAX / 2 ? wanted : grown * 2;
  }
  moved = buffer->allocator->realloc_fn(
      buffer->allocator->ctx, buffer->data, grown);
  if (!moved) {
    return GPDF_ERR_OOM;
  }
  buffer->data = moved;
  buffer->capacity = grown;
  return GPDF_OK;
}

GPDF_Result gpdf_buffer_append(gpdf_Buffer * buffer, const void * bytes,
    size_t length) {
  GPDF_Result result = gpdf_buffer_reserve(buffer, length);
  if (result != GPDF_OK) {
    return result;
  }
  if (length) {
    memcpy(buffer->data + buffer->length, bytes, length);
    buffer->length += length;
  }
  return GPDF_OK;
}

typedef enum {
  STAGE_ASCII_HEX,
  STAGE_ASCII85,
  STAGE_LZW,
  STAGE_FLATE,
  STAGE_RUN_LENGTH,
  STAGE_CRYPT,
  STAGE_IMAGE
} Stage;

/* The second name is the one Table 94 gives inline images. */
static const struct {
  const char * name;
  const char * abbreviation;
  Stage stage;
  GPDF_ImageFilter image;
} filters[] = {
    {"ASCIIHexDecode", "AHx", STAGE_ASCII_HEX, GPDF_FILTER_NONE},
    {"ASCII85Decode", "A85", STAGE_ASCII85, GPDF_FILTER_NONE},
    {"LZWDecode", "LZW", STAGE_LZW, GPDF_FILTER_NONE},
    {"FlateDecode", "Fl", STAGE_FLATE, GPDF_FILTER_NONE},
    {"RunLengthDecode", "RL", STAGE_RUN_LENGTH, GPDF_FILTER_NONE},
    {"Crypt", NULL, STAGE_CRYPT, GPDF_FILTER_NONE},
    {"CCITTFaxDecode", "CCF", STAGE_IMAGE, GPDF_FILTER_CCITT_FAX},
    {"DCTDecode", "DCT", STAGE_IMAGE, GPDF_FILTER_DCT},
    {"JBIG2Decode", NULL, STAGE_IMAGE, GPDF_FILTER_JBIG2},
    {"JPXDecode", NULL, STAGE_IMAGE, GPDF_FILTER_JPX},
};

static bool is_name(const GPDF_Object * name, const char * text) {
  return text && name->as.text.length == strlen(text) &&
      !memcmp(name->as.text.bytes, text, name->as.text.length);
}

typedef struct Decoding {
  const GPDF_DecodeOptions * options;
  GPDF_Limits limits;
  const GPDF_Allocator * allocator;
  GPDF_Diagnostic failure;
} Decoding;

static void report(Decoding * d, GPDF_DiagnosticCode code, size_t index) {
  if (d->options) {
    gpdf_diagnostics_add(d->options->diagnostics, code, index);
  }
}

static GPDF_Result refuse(Decoding * d, GPDF_Result result,
    GPDF_DiagnosticCode code, size_t index) {
  d->failure.code = code;
  d->failure.offset = index;
  report(d, code, index);
  return result;
}

/**
 * The value an entry stands for: itself, or what a reference leads to.  NULL
 * for no entry and for the null object.
 */
static GPDF_Result follow(Decoding * d, const GPDF_Object * object,
    size_t index, const GPDF_Object ** out) {
  *out = NULL;
  if (object && object->type == GPDF_OBJECT_REFERENCE) {
    const GPDF_Object * target = NULL;
    GPDF_Result result;
    if (!d->options || !d->options->resolve) {
      return refuse(
          d, GPDF_ERR_UNSUPPORTED, GPDF_DIAG_FILTER_UNRESOLVED, index);
    }
    result = d->options->resolve(
        d->options->resolve_context, object->as.ref, &target);
    if (result != GPDF_OK) {
      return refuse(d, result, GPDF_DIAG_FILTER_UNRESOLVED, index);
    }
    object = target;
  }
  if (object && object->type != GPDF_OBJECT_NULL) {
    *out = object;
  }
  return GPDF_OK;
}

/** An integer entry of a parameter dictionary, or `otherwise`. */
static GPDF_Result parameter(Decoding * d, const GPDF_Object * parameters,
    const char * key, int64_t otherwise, size_t index, int64_t * out) {
  const GPDF_Object * value;
  GPDF_Result result =
      follow(d, gpdf_dictionary_find(parameters, key), index, &value);
  if (result != GPDF_OK) {
    return result;
  }
  *out = otherwise;
  if (value) {
    if (value->type != GPDF_OBJECT_INTEGER || value->as.integer < 0) {
      return refuse(d, GPDF_ERR_CORRUPT, GPDF_DIAG_FILTER_PARAMETERS, index);
    }
    *out = value->as.integer;
  }
  return GPDF_OK;
}

/** Run one decoding stage, predictor included. */
static GPDF_Result stage(Decoding * d, Stage which,
    const GPDF_Object * parameters, const uint8_t * data, size_t length,
    size_t index, gpdf_Buffer * out) {
  gpdf_Predictor predictor = {1, 1, 8, 1};
  int64_t early = 1;
  GPDF_Result result = GPDF_OK;

  if (which == STAGE_LZW || which == STAGE_FLATE) {
    int64_t p = 1;
    int64_t colors = 1;
    int64_t bits = 8;
    int64_t columns = 1;
    result = parameter(d, parameters, "Predictor", 1, index, &p);
    if (result == GPDF_OK && p > 1) {
      result = parameter(d, parameters, "Colors", 1, index, &colors);
    }
    if (result == GPDF_OK && p > 1) {
      result = parameter(d, parameters, "BitsPerComponent", 8, index, &bits);
    }
    if (result == GPDF_OK && p > 1) {
      result = parameter(d, parameters, "Columns", 1, index, &columns);
    }
    if (result == GPDF_OK && which == STAGE_LZW) {
      result = parameter(d, parameters, "EarlyChange", 1, index, &early);
    }
    if (result != GPDF_OK) {
      return result;
    }
    if (p > UINT32_MAX || bits > UINT32_MAX || early > 1) {
      return refuse(d, GPDF_ERR_CORRUPT, GPDF_DIAG_FILTER_PARAMETERS, index);
    }
    predictor.predictor = (uint32_t)p;
    predictor.colors = (uint64_t)colors;
    predictor.bits = (uint32_t)bits;
    predictor.columns = (uint64_t)columns;
  }

  switch (which) {
  case STAGE_ASCII_HEX:
    result = gpdf_decode_ascii_hex(data, length, out);
    break;
  case STAGE_ASCII85:
    result = gpdf_decode_ascii85(data, length, out);
    break;
  case STAGE_RUN_LENGTH:
    result = gpdf_decode_run_length(data, length, out);
    break;
  case STAGE_FLATE:
    result = gpdf_decode_flate(data, length, out);
    break;
  case STAGE_LZW:
    result = gpdf_decode_lzw(data, length, early != 0, out);
    break;
  case STAGE_CRYPT:
  case STAGE_IMAGE:
    return GPDF_ERR_INTERNAL;
  }
  /* The text filters are damaged part way as the compressed ones are: what came
   * before is kept. */
  if (result == GPDF_ERR_CORRUPT && out->length &&
      (which == STAGE_ASCII_HEX || which == STAGE_ASCII85)) {
    out->note = GPDF_DIAG_FILTER_DAMAGED;
    result = GPDF_OK;
  }
  if (result == GPDF_ERR_CORRUPT) {
    return refuse(d, result, GPDF_DIAG_FILTER_DATA, index);
  }
  if (result == GPDF_OK) {
    GPDF_DiagnosticCode first = out->note;
    out->note = GPDF_DIAG_NONE;
    result = gpdf_unpredict(&predictor, out);
    if (result == GPDF_ERR_CORRUPT) {
      return refuse(d, result, GPDF_DIAG_FILTER_PARAMETERS, index);
    }
    if (first != GPDF_DIAG_NONE) {
      report(d, first, index);
    } else if (out->note != GPDF_DIAG_NONE) {
      report(d, out->note, index);
    }
  }
  if (result == GPDF_ERR_LIMIT) {
    return refuse(d, result, out->over, index);
  }
  return result;
}

static GPDF_Result chain(Decoding * d, const GPDF_Object * dictionary,
    const uint8_t * data, size_t length, bool inline_image,
    GPDF_Decoded * out) {
  const uint64_t stored = length;
  const GPDF_Object * filter;
  const GPDF_Object * all_parameters;
  uint64_t cap = d->limits.max_stream_bytes;
  uint64_t left = d->limits.max_decoded_bytes;
  uint64_t ratio;
  GPDF_DiagnosticCode over = GPDF_DIAG_LIMIT_STREAM;
  gpdf_Buffer held = {0};
  size_t count;
  GPDF_Result result;

  /* `/F` names a file in a stream, and is `/Filter` in an inline image. */
  const GPDF_Object * short_filter = gpdf_dictionary_find(dictionary, "F");
  const GPDF_Object * named = gpdf_dictionary_find(dictionary, "Filter");
  const GPDF_Object * with = gpdf_dictionary_find(dictionary, "DecodeParms");
  if (inline_image) {
    named = named ? named : short_filter;
    with = with ? with : gpdf_dictionary_find(dictionary, "DP");
  } else if (short_filter) {
    return refuse(
        d, GPDF_ERR_UNSUPPORTED, GPDF_DIAG_EXTERNAL_STREAM, 0);
  }
  result = follow(d, named, 0, &filter);
  if (result == GPDF_OK) {
    result = follow(d, with, 0, &all_parameters);
  }
  if (result != GPDF_OK) {
    return result;
  }
  if (filter && filter->type != GPDF_OBJECT_NAME &&
      filter->type != GPDF_OBJECT_ARRAY) {
    return refuse(d, GPDF_ERR_CORRUPT, GPDF_DIAG_FILTER_PARAMETERS, 0);
  }
  count = !filter ? 0
      : filter->type == GPDF_OBJECT_ARRAY ? filter->as.array.count
                                          : 1;
  if (count > d->limits.max_filters) {
    return refuse(d, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_FILTERS, 0);
  }

  /* The tightest of the three bounds on a stage's output. */
  if (d->options && d->options->decoded_total) {
    left = *d->options->decoded_total < left
        ? left - *d->options->decoded_total
        : 0;
  }
  if (left < cap) {
    cap = left;
    over = GPDF_DIAG_LIMIT_TOTAL;
  }
  ratio = d->limits.max_expansion_ratio;
  if (count && stored <= UINT64_MAX / (ratio ? ratio : 1) &&
      stored * ratio < cap) {
    cap = stored * ratio;
    over = GPDF_DIAG_LIMIT_RATIO;
  }
  if (cap > SIZE_MAX - 1) {
    cap = SIZE_MAX - 1;
  }

  for (size_t i = 0; i < count; i++) {
    const GPDF_Object * name;
    const GPDF_Object * parameters = NULL;
    gpdf_Buffer next = {0};
    size_t k;

    result = follow(d,
        filter->type == GPDF_OBJECT_ARRAY ? filter->as.array.items[i] : filter,
        i, &name);
    if (result == GPDF_OK && all_parameters) {
      /* An array runs beside the filters; a lone dictionary is for a lone
       * filter. */
      const GPDF_Object * one = all_parameters->type == GPDF_OBJECT_ARRAY
          ? gpdf_array_get(all_parameters, i)
          : count == 1 ? all_parameters : NULL;
      result = follow(d, one, i, &parameters);
    }
    if (result != GPDF_OK) {
      goto done;
    }
    if (!name || name->type != GPDF_OBJECT_NAME ||
        (parameters && parameters->type != GPDF_OBJECT_DICTIONARY)) {
      result = refuse(d, GPDF_ERR_CORRUPT, GPDF_DIAG_FILTER_PARAMETERS, i);
      goto done;
    }
    for (k = 0; k < GPDF_ARRAY_SIZE(filters); k++) {
      if (is_name(name, filters[k].name)) {
        break;
      }
      if (is_name(name, filters[k].abbreviation)) {
        if (!inline_image) {
          report(d, GPDF_DIAG_FILTER_ABBREVIATION, i);
        }
        break;
      }
    }
    if (k == GPDF_ARRAY_SIZE(filters)) {
      result = refuse(d, GPDF_ERR_UNSUPPORTED, GPDF_DIAG_FILTER_UNKNOWN, i);
      goto done;
    }
    if (filters[k].stage == STAGE_IMAGE) {
      out->stopped = filters[k].image;
      out->stopped_index = i;
      out->parameters = parameters;
      break;
    }
    if (filters[k].stage == STAGE_CRYPT) {
      /* The identity crypt filter changes nothing; any other needs the
       * security handler. */
      const GPDF_Object * which;
      result = follow(
          d, gpdf_dictionary_find(parameters, "Name"), i, &which);
      if (result != GPDF_OK) {
        goto done;
      }
      if (which &&
          (which->type != GPDF_OBJECT_NAME || which->as.text.length != 8 ||
              memcmp(which->as.text.bytes, "Identity", 8))) {
        result =
            refuse(d, GPDF_ERR_UNSUPPORTED, GPDF_DIAG_FILTER_UNKNOWN, i);
        goto done;
      }
      continue;
    }
    next.allocator = d->allocator;
    next.cap = (size_t)cap;
    next.over = over;
    result = stage(d, filters[k].stage, parameters, data, length, i, &next);
    if (result != GPDF_OK) {
      d->allocator->free_fn(d->allocator->ctx, next.data);
      goto done;
    }
    d->allocator->free_fn(d->allocator->ctx, held.data);
    held = next;
    data = held.data ? held.data : (const uint8_t *)"";
    length = held.length;
  }

  /* No stage ran: the stored bytes are the result, and still count. */
  if (!held.allocator) {
    held.allocator = d->allocator;
    held.cap = length;
    if (length > left) {
      result = refuse(d, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_TOTAL, 0);
      goto done;
    }
    if (length > d->limits.max_stream_bytes) {
      result = refuse(d, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_STREAM, 0);
      goto done;
    }
    result = gpdf_buffer_append(&held, data, length);
  } else {
    result = GPDF_OK;
  }
  if (result == GPDF_OK) {
    result = gpdf_buffer_reserve(&held, 0);
  }
  if (result == GPDF_OK) {
    held.data[held.length] = 0;
    out->data = held.data;
    out->length = held.length;
    held.data = NULL;
    if (d->options && d->options->decoded_total) {
      *d->options->decoded_total += out->length;
    }
  }
done:
  d->allocator->free_fn(d->allocator->ctx, held.data);
  return result;
}

static GPDF_Result decode(const GPDF_Object * dictionary,
    const uint8_t * data, size_t length, bool inline_image,
    const GPDF_DecodeOptions * options, GPDF_Decoded * out) {
  Decoding d = {0};
  GPDF_Result result;
  d.options = options;
  d.allocator = options && options->allocator ? options->allocator
                                              : gpdf_allocator_default();
  if (options && options->limits) {
    d.limits = *options->limits;
  } else {
    gpdf_limits_default(&d.limits);
  }
  result = chain(&d, dictionary, data, length, inline_image, out);
  if (result != GPDF_OK) {
    memset(out, 0, sizeof *out);
    out->failure = d.failure;
  }
  return result;
}

GPDF_Result gpdf_stream_decode(const GPDF_Object * stream,
    const GPDF_DecodeOptions * options, GPDF_Decoded * out) {
  if (out) {
    memset(out, 0, sizeof *out);
  }
  if (!out || !stream || stream->type != GPDF_OBJECT_STREAM) {
    return GPDF_ERR_INVALID;
  }
  return decode(stream->as.stream.dictionary, stream->as.stream.bytes,
      stream->as.stream.length, false, options, out);
}

GPDF_Result gpdf_inline_image_decode(const GPDF_Object * dictionary,
    const void * data, size_t length, const GPDF_DecodeOptions * options,
    GPDF_Decoded * out) {
  if (out) {
    memset(out, 0, sizeof *out);
  }
  if (!out || !dictionary || dictionary->type != GPDF_OBJECT_DICTIONARY ||
      (!data && length)) {
    return GPDF_ERR_INVALID;
  }
  return decode(dictionary, data ? data : (const void *)"", length, true,
      options, out);
}

void gpdf_decoded_clear(GPDF_Decoded * decoded,
    const GPDF_Allocator * allocator) {
  if (!decoded) {
    return;
  }
  if (!allocator) {
    allocator = gpdf_allocator_default();
  }
  allocator->free_fn(allocator->ctx, decoded->data);
  memset(decoded, 0, sizeof *decoded);
}
