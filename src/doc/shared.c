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
 * What the features built on a document's objects share.
 */

#include "shared.h"

#include "../object/internal.h"

#include <ghoti.io/pdf/text.h>
#include <string.h>

GPDF_Result gpdf_doc_features(GPDF_Doc * doc, gpdf_Features ** out) {
  if (!doc->features) {
    gpdf_Features * features = doc->allocator->calloc_fn(
        doc->allocator->ctx, 1, sizeof *features);
    GPDF_Result result;
    if (!features) {
      return GPDF_ERR_OOM;
    }
    result = gpdf_arena_create(doc->allocator, &features->arena);
    if (result != GPDF_OK) {
      doc->allocator->free_fn(doc->allocator->ctx, features);
      return result;
    }
    doc->features = features;
  }
  *out = doc->features;
  return GPDF_OK;
}

void gpdf_doc_features_free(GPDF_Doc * doc) {
  gpdf_Features * f = doc->features;
  if (!f) {
    return;
  }
  doc->allocator->free_fn(doc->allocator->ctx, f->nodes);
  doc->allocator->free_fn(doc->allocator->ctx, f->pages);
  doc->allocator->free_fn(doc->allocator->ctx, f->by_ref);
  doc->allocator->free_fn(doc->allocator->ctx, f->labels);
  doc->allocator->free_fn(doc->allocator->ctx, f->named);
  doc->allocator->free_fn(doc->allocator->ctx, f->outline);
  doc->allocator->free_fn(doc->allocator->ctx, f->marked);
  doc->allocator->free_fn(doc->allocator->ctx, f->marked_first);
  doc->allocator->free_fn(doc->allocator->ctx, f->layers);
  doc->allocator->free_fn(doc->allocator->ctx, f->layer_order);
  doc->allocator->free_fn(doc->allocator->ctx, f->states);
  doc->allocator->free_fn(doc->allocator->ctx, f->files);
  doc->allocator->free_fn(doc->allocator->ctx, f->actions);
  doc->allocator->free_fn(doc->allocator->ctx, f->xmp);
  doc->allocator->free_fn(doc->allocator->ctx, f->fields);
  gpdf_arena_destroy(f->arena);
  doc->allocator->free_fn(doc->allocator->ctx, f);
  doc->features = NULL;
}

bool gpdf_name_is(const GPDF_Object * object, const char * name) {
  const uint8_t * bytes = NULL;
  size_t length = 0;
  return gpdf_object_name(object, &bytes, &length) == GPDF_OK &&
      length == strlen(name) && !memcmp(bytes, name, length);
}

GPDF_Result gpdf_grow(GPDF_Doc * doc, void * items, size_t * capacity,
    size_t count, size_t size) {
  size_t wanted;
  void * held;
  void * grown;
  if (count < *capacity) {
    return GPDF_OK;
  }
  wanted = *capacity ? *capacity * 2 : 16;
  if (wanted > SIZE_MAX / size) {
    return GPDF_ERR_OOM;
  }
  /* The pointer is of the caller's type: copied, not reached through a
   * `void **`. */
  memcpy(&held, items, sizeof held);
  grown = doc->allocator->realloc_fn(doc->allocator->ctx, held, wanted * size);
  if (!grown) {
    return GPDF_ERR_OOM;
  }
  memcpy(items, &grown, sizeof grown);
  *capacity = wanted;
  return GPDF_OK;
}

GPDF_Result gpdf_doc_catalog(GPDF_Doc * doc, const GPDF_Object ** out) {
  return gpdf_doc_entry_of(doc, doc->trailer, "Root", out);
}

GPDF_Result gpdf_doc_entry_of(GPDF_Doc * doc, const GPDF_Object * dictionary,
    const char * key, const GPDF_Object ** out) {
  if (gpdf_object_type(dictionary) != GPDF_OBJECT_DICTIONARY &&
      gpdf_object_type(dictionary) != GPDF_OBJECT_STREAM) {
    *out = doc->null;
    return GPDF_OK;
  }
  return gpdf_doc_dictionary_get(doc, dictionary, key, out);
}

GPDF_Result gpdf_doc_item(GPDF_Doc * doc, const GPDF_Object * array,
    size_t index, const GPDF_Object ** out) {
  const GPDF_Object * item = gpdf_array_get(array, index);
  return gpdf_doc_get(doc, item ? item : doc->null, out);
}

GPDF_Result gpdf_doc_text(GPDF_Doc * doc, const GPDF_Object * string,
    const char ** out, size_t * length) {
  const uint8_t * bytes = NULL;
  size_t count = 0;
  char * text = NULL;
  char * kept;
  size_t made = 0;
  GPDF_Result result;

  /* What is no string is no text. */
  (void)gpdf_object_string(string, &bytes, &count);
  result = gpdf_text_decode(doc->allocator, bytes, count, &text, &made);
  if (result != GPDF_OK) {
    return result;
  }
  kept = gpdf_arena_alloc(doc->features->arena, made + 1);
  if (kept) {
    memcpy(kept, text, made + 1);
    *out = kept;
    *length = made;
  }
  doc->allocator->free_fn(doc->allocator->ctx, text);
  return kept ? GPDF_OK : GPDF_ERR_OOM;
}

GPDF_Result gpdf_visited_start(GPDF_Doc * doc, gpdf_Visited * visited) {
  visited->limit = gpdf_doc_object_limit(doc);
  visited->bits = doc->allocator->calloc_fn(
      doc->allocator->ctx, visited->limit / 8 + 1, 1);
  return visited->bits ? GPDF_OK : GPDF_ERR_OOM;
}

void gpdf_visited_end(GPDF_Doc * doc, gpdf_Visited * visited) {
  doc->allocator->free_fn(doc->allocator->ctx, visited->bits);
  visited->bits = NULL;
}

bool gpdf_visited(gpdf_Visited * visited, const GPDF_Object * value) {
  GPDF_Ref ref;
  uint8_t bit;
  bool met;
  /* A number past every entry names the null object, which leads nowhere. */
  if (gpdf_object_reference(value, &ref) != GPDF_OK ||
      ref.number >= visited->limit) {
    return false;
  }
  bit = (uint8_t)(1u << (ref.number % 8));
  met = (visited->bits[ref.number / 8] & bit) != 0;
  visited->bits[ref.number / 8] |= bit;
  return met;
}

GPDF_Result gpdf_doc_reach(GPDF_Doc * doc, const GPDF_Object * value,
    const GPDF_Object ** out) {
  GPDF_Result result = gpdf_doc_get(doc, value, out);
  /* Repairing, what cannot be read is passed over; the reading reported it. */
  if (result == GPDF_ERR_CORRUPT && !doc->strict) {
    *out = doc->null;
    return GPDF_OK;
  }
  return result;
}

GPDF_Result gpdf_doc_fault(GPDF_Doc * doc, GPDF_DiagnosticCode code) {
  if (doc->strict) {
    return gpdf_doc_refuse(doc, GPDF_ERR_CORRUPT, code, 0);
  }
  gpdf_diagnostics_add(doc->diagnostics, code, 0);
  return GPDF_OK;
}

/* One node being walked, and how far along its kids. */
typedef struct Level {
  const GPDF_Object * kids;
  size_t next;
} Level;

GPDF_Result gpdf_doc_tree(GPDF_Doc * doc, const GPDF_Object * root,
    const char * leaves, gpdf_TreeEntry entry, void * context) {
  Level * stack = NULL;
  size_t capacity = 0;
  size_t depth = 0;
  size_t seen = 0;
  gpdf_Visited visited;
  const GPDF_Object * node = root;
  GPDF_Result result = gpdf_visited_start(doc, &visited);

  while (result == GPDF_OK) {
    if (gpdf_object_type(node) == GPDF_OBJECT_DICTIONARY) {
      const GPDF_Object * pairs = NULL;
      const GPDF_Object * kids = NULL;
      size_t i;
      result = gpdf_doc_entry_of(doc, node, leaves, &pairs);
      for (i = 0; result == GPDF_OK && i + 1 < gpdf_array_count(pairs); i += 2) {
        const GPDF_Object * key = NULL;
        if (++seen > doc->limits.max_objects) {
          result = gpdf_doc_refuse(
              doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_ENTRIES, 0);
          break;
        }
        result = gpdf_doc_item(doc, pairs, i, &key);
        if (result == GPDF_OK) {
          result = entry(doc, context, key, gpdf_array_get(pairs, i + 1));
        }
      }
      if (result == GPDF_OK) {
        result = gpdf_doc_entry_of(doc, node, "Kids", &kids);
      }
      if (result == GPDF_OK && gpdf_array_count(kids)) {
        if (depth >= doc->limits.max_nesting) {
          result = gpdf_doc_refuse(
              doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_NESTING, 0);
        } else {
          result = gpdf_grow(
              doc, &stack, &capacity, depth, sizeof *stack);
          if (result == GPDF_OK) {
            stack[depth].kids = kids;
            stack[depth].next = 0;
            depth++;
          }
        }
      }
    }
    if (result != GPDF_OK) {
      break;
    }
    /* The next node not yet walked. */
    node = NULL;
    while (depth && !node) {
      Level * level = &stack[depth - 1];
      const GPDF_Object * kid;
      if (level->next >= gpdf_array_count(level->kids)) {
        depth--;
        continue;
      }
      kid = gpdf_array_get(level->kids, level->next++);
      if (gpdf_visited(&visited, kid)) {
        result = gpdf_doc_fault(doc, GPDF_DIAG_TREE_CYCLE);
        if (result != GPDF_OK) {
          break;
        }
        continue;
      }
      result = gpdf_doc_reach(doc, kid, &node);
      if (result != GPDF_OK) {
        break;
      }
    }
    if (!node) {
      break;
    }
  }
  doc->allocator->free_fn(doc->allocator->ctx, stack);
  gpdf_visited_end(doc, &visited);
  return result;
}
