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
 * @file arena.c
 *
 * A chunked allocator: everything in it is freed at once.
 */

#include "internal.h"

#include <stddef.h>
#include <stdint.h>

/** The payload of an ordinary chunk.  A larger request gets its own. */
#define CHUNK_BYTES 4096u

typedef struct Chunk {
  struct Chunk * next;
  size_t used;
  size_t capacity;
  max_align_t data[];
} Chunk;

struct GPDF_Arena {
  const GPDF_Allocator * allocator;
  Chunk * chunks;
  size_t bytes;
};

GPDF_Result gpdf_arena_create(const GPDF_Allocator * allocator,
    GPDF_Arena ** out) {
  GPDF_Arena * arena;
  if (!out) {
    return GPDF_ERR_INVALID;
  }
  if (!allocator) {
    allocator = gpdf_allocator_default();
  }
  arena = allocator->calloc_fn(allocator->ctx, 1, sizeof *arena);
  if (!arena) {
    return GPDF_ERR_OOM;
  }
  arena->allocator = allocator;
  arena->bytes = sizeof *arena;
  *out = arena;
  return GPDF_OK;
}

void gpdf_arena_destroy(GPDF_Arena * arena) {
  const GPDF_Allocator * a;
  Chunk * chunk;
  if (!arena) {
    return;
  }
  a = arena->allocator;
  chunk = arena->chunks;
  while (chunk) {
    Chunk * next = chunk->next;
    a->free_fn(a->ctx, chunk);
    chunk = next;
  }
  a->free_fn(a->ctx, arena);
}

void gpdf_arena_reset(GPDF_Arena * arena) {
  const GPDF_Allocator * a = arena->allocator;
  Chunk * chunk = arena->chunks;
  while (chunk) {
    Chunk * next = chunk->next;
    a->free_fn(a->ctx, chunk);
    chunk = next;
  }
  arena->chunks = NULL;
  arena->bytes = sizeof *arena;
}

size_t gpdf_arena_bytes(const GPDF_Arena * arena) {
  return arena ? arena->bytes : 0;
}

const GPDF_Allocator * gpdf_arena_allocator(const GPDF_Arena * arena) {
  return arena->allocator;
}

void * gpdf_arena_alloc(GPDF_Arena * arena, size_t size) {
  const size_t align = _Alignof(max_align_t);
  Chunk * head = arena->chunks;
  Chunk * chunk;
  size_t capacity;
  void * out;
  if (size > SIZE_MAX - sizeof(Chunk) - align) {
    return NULL;
  }
  size = (size + align - 1) / align * align;
  if (head && size <= head->capacity - head->used) {
    out = (unsigned char *)head->data + head->used;
    head->used += size;
    return out;
  }
  capacity = size > CHUNK_BYTES / 4 ? size : CHUNK_BYTES;
  chunk = arena->allocator->malloc_fn(
      arena->allocator->ctx, sizeof *chunk + capacity);
  if (!chunk) {
    return NULL;
  }
  chunk->capacity = capacity;
  chunk->used = size;
  arena->bytes += sizeof *chunk + capacity;
  /* A chunk made for one large request goes behind the head, whose free room is
   * still wanted. */
  if (head && capacity == size) {
    chunk->next = head->next;
    head->next = chunk;
  } else {
    chunk->next = head;
    arena->chunks = chunk;
  }
  return chunk->data;
}
