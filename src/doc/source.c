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
 * Sources of bytes.
 */

#include "source.h"

#include <string.h>

static GPDF_Result create(const GPDF_Allocator * allocator, uint64_t size,
    GPDF_Source ** out) {
  GPDF_Source * source;
  if (!allocator) {
    allocator = gpdf_allocator_default();
  }
  source = allocator->calloc_fn(allocator->ctx, 1, sizeof *source);
  if (!source) {
    return GPDF_ERR_OOM;
  }
  source->allocator = allocator;
  source->size = size;
  *out = source;
  return GPDF_OK;
}

GPDF_Result gpdf_source_create_memory(const GPDF_Allocator * allocator,
    const void * data, size_t size, GPDF_Source ** out) {
  GPDF_Result result;
  if (!out || (!data && size)) {
    return GPDF_ERR_INVALID;
  }
  result = create(allocator, size, out);
  if (result == GPDF_OK) {
    (*out)->data = data;
  }
  return result;
}

static GPDF_Result read_part(void * context, uint64_t offset, void * buffer,
    size_t size, size_t * got) {
  const GPDF_Source * whole = context;
  if (whole->data) {
    memcpy(buffer, whole->data + offset, size);
    *got = size;
    return GPDF_OK;
  }
  return whole->read_at(whole->context, offset, buffer, size, got);
}

GPDF_Result gpdf_source_create_slice(const GPDF_Allocator * allocator,
    GPDF_Source * source, uint64_t length, GPDF_Source ** out) {
  GPDF_Result result;
  if (!out || !source || length > source->size) {
    return GPDF_ERR_INVALID;
  }
  result = create(allocator, length, out);
  if (result == GPDF_OK) {
    if (source->data) {
      (*out)->data = source->data;
    } else {
      (*out)->read_at = read_part;
      (*out)->context = source;
    }
  }
  return result;
}

GPDF_Result gpdf_source_create_callbacks(const GPDF_Allocator * allocator,
    GPDF_ReadAt read_at, void * context, uint64_t size, GPDF_Source ** out) {
  GPDF_Result result;
  if (!out || !read_at) {
    return GPDF_ERR_INVALID;
  }
  result = create(allocator, size, out);
  if (result == GPDF_OK) {
    (*out)->read_at = read_at;
    (*out)->context = context;
  }
  return result;
}

uint64_t gpdf_source_size(const GPDF_Source * source) {
  return source ? source->size : 0;
}

void gpdf_source_destroy(GPDF_Source * source) {
  if (source) {
    source->allocator->free_fn(source->allocator->ctx, source);
  }
}

GPDF_Result gpdf_source_view(GPDF_Source * source,
    const GPDF_Allocator * allocator, uint64_t offset, uint64_t want,
    gpdf_View * view) {
  uint64_t left = offset < source->size ? source->size - offset : 0;
  size_t length;
  uint8_t * buffer;
  size_t done = 0;

  memset(view, 0, sizeof *view);
  view->at_end = want >= left;
  if (want > left) {
    want = left;
  }
  if (want >= SIZE_MAX) {
    return GPDF_ERR_LIMIT;
  }
  length = (size_t)want;
  view->length = length;
  if (!source->read_at) {
    view->data = length ? source->data + offset : (const uint8_t *)"";
    return GPDF_OK;
  }
  buffer = allocator->malloc_fn(allocator->ctx, length + 1);
  if (!buffer) {
    return GPDF_ERR_OOM;
  }
  while (done < length) {
    size_t got = 0;
    GPDF_Result result = source->read_at(source->context, offset + done,
        buffer + done, length - done, &got);
    if (result == GPDF_OK && (!got || got > length - done)) {
      result = GPDF_ERR_IO;
    }
    if (result != GPDF_OK) {
      allocator->free_fn(allocator->ctx, buffer);
      return result;
    }
    done += got;
  }
  buffer[length] = 0;
  view->owned = buffer;
  view->data = buffer;
  return GPDF_OK;
}

void gpdf_view_release(gpdf_View * view, const GPDF_Allocator * allocator) {
  if (view->owned) {
    allocator->free_fn(allocator->ctx, view->owned);
  }
  memset(view, 0, sizeof *view);
}
