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
 * @file edit.c
 *
 * The change set: each slot may hold a replacement for what the file has, and
 * new objects take slots after the last, which keeps the slots in order.
 */

#include "../object/internal.h"
#include "doc.h"
#include "shared.h"

#include <ghoti.io/pdf/edit.h>

#include <string.h>

/* The largest object number a reader need take (ISO 32000-1, Annex C). */
#define NUMBER_MAX 8388607u

static void changed(GPDF_Doc * doc) {
  doc->changed = true;
  gpdf_doc_features_free(doc);
}

static GPDF_Result ready(GPDF_Doc * doc) {
  {
    GPDF_Result open = gpdf_doc_check_open(doc);
    if (open != GPDF_OK) {
      return open;
    }
  }
  return doc->edits ? GPDF_OK : gpdf_arena_create(doc->allocator, &doc->edits);
}

/* Note which slots hold other objects: see detach(). */
static void mark_holders(GPDF_Doc * doc) {
  if (doc->holders_marked) {
    return;
  }
  for (size_t i = 0; i < doc->slot_count; i++) {
    if (doc->slots[i].kind == GPDF_ENTRY_COMPRESSED &&
        doc->slots[i].where <= UINT32_MAX) {
      size_t holder = gpdf_doc_slot(doc, (uint32_t)doc->slots[i].where);
      if (holder < doc->slot_count) {
        doc->slots[holder].holds = 1;
      }
    }
  }
  doc->holders_marked = true;
}

/* The slot of an object that may be changed. */
static GPDF_Result target(GPDF_Doc * doc, GPDF_Ref ref, size_t * out) {
  GPDF_Result result = ready(doc);
  if (result != GPDF_OK) {
    return result;
  }
  mark_holders(doc);
  *out = gpdf_doc_named(doc, ref);
  return *out == doc->slot_count ? GPDF_ERR_INVALID : GPDF_OK;
}

/*
 * An object stream may be changed like any other object.  The objects the file
 * keeps in it are read from it, so they are first made changes themselves,
 * each as it is, and no longer depend on it.
 */
static GPDF_Result detach(GPDF_Doc * doc, size_t at) {
  const uint32_t holder = doc->slots[at].number;
  GPDF_Result result = GPDF_OK;

  if (!doc->slots[at].holds) {
    return GPDF_OK;
  }
  for (size_t i = 0; result == GPDF_OK && i < doc->slot_count; i++) {
    const GPDF_Object * object = NULL;
    const GPDF_Object * copy = NULL;
    GPDF_Ref member = {doc->slots[i].number, 0};

    if (doc->slots[i].kind != GPDF_ENTRY_COMPRESSED ||
        doc->slots[i].where != holder || doc->slots[i].edited) {
      continue;
    }
    result = gpdf_doc_resolve(doc, member, &object);
    if (result == GPDF_OK) {
      result = gpdf_object_copy(
          doc->edits, object, doc->limits.max_nesting, &copy);
    }
    if (result == GPDF_OK) {
      doc->slots[i].edit = copy;
      doc->slots[i].edited = GPDF_EDIT_SET;
      changed(doc);
    }
  }
  if (result == GPDF_OK) {
    doc->slots[at].holds = 0;
  }
  return result;
}

GPDF_Result gpdf_doc_set(
    GPDF_Doc * doc, GPDF_Ref ref, const GPDF_Object * object) {
  const GPDF_Object * copy = NULL;
  size_t at;
  GPDF_Result result;

  if (!doc || !object) {
    return GPDF_ERR_INVALID;
  }
  result = target(doc, ref, &at);
  if (result == GPDF_OK) {
    result = gpdf_object_copy(
        doc->edits, object, doc->limits.max_nesting, &copy);
  }
  if (result == GPDF_OK) {
    result = detach(doc, at);
  }
  if (result == GPDF_OK) {
    doc->slots[at].edit = copy;
    doc->slots[at].edited = GPDF_EDIT_SET;
    changed(doc);
  }
  return result;
}

GPDF_Result gpdf_doc_add(
    GPDF_Doc * doc, const GPDF_Object * object, GPDF_Ref * out) {
  const GPDF_Object * copy = NULL;
  const GPDF_Object * stated;
  uint64_t number;
  int64_t size = 0;
  gpdf_Slot * slot;
  GPDF_Result result;

  if (!doc || !object || !out) {
    return GPDF_ERR_INVALID;
  }
  result = ready(doc);
  if (result != GPDF_OK) {
    return result;
  }
  number = doc->slot_count
      ? (uint64_t)doc->slots[doc->slot_count - 1].number + 1
      : 1;
  /* A `/Size` above every entry is kept to, where it is believable. */
  stated = gpdf_dictionary_find(doc->trailer, "Size");
  if (stated && gpdf_object_integer(stated, &size) == GPDF_OK && size > 0 &&
      (uint64_t)size > number && size <= NUMBER_MAX) {
    number = (uint64_t)size;
  }
  if (number > NUMBER_MAX || doc->slot_count >= doc->limits.max_objects) {
    return GPDF_ERR_LIMIT;
  }
  /* And above what anything refers to, or the new object would be what was
   * missing there.  A reference at the very top is not worth refusing for. */
  if (!doc->have_referenced) {
    result = gpdf_doc_referenced(doc, NUMBER_MAX / 2, &doc->referenced);
    if (result != GPDF_OK) {
      return result;
    }
    doc->have_referenced = true;
  }
  if (number <= doc->referenced) {
    number = (uint64_t)doc->referenced + 1;
  }
  result =
      gpdf_object_copy(doc->edits, object, doc->limits.max_nesting, &copy);
  if (result != GPDF_OK) {
    return result;
  }
  if (doc->slot_count == doc->slot_capacity) {
    size_t grown = doc->slot_capacity ? doc->slot_capacity * 2 : 16;
    gpdf_Slot * moved = doc->allocator->realloc_fn(
        doc->allocator->ctx, doc->slots, grown * sizeof *moved);
    if (!moved) {
      return GPDF_ERR_OOM;
    }
    doc->slots = moved;
    doc->slot_capacity = grown;
  }
  slot = &doc->slots[doc->slot_count++];
  memset(slot, 0, sizeof *slot);
  slot->number = (uint32_t)number;
  slot->kind = GPDF_ENTRY_FREE; /* The file has nothing here. */
  slot->edit = copy;
  slot->edited = GPDF_EDIT_SET;
  out->number = slot->number;
  out->generation = 0;
  changed(doc);
  return GPDF_OK;
}

GPDF_Result gpdf_doc_delete(GPDF_Doc * doc, GPDF_Ref ref) {
  size_t at;
  GPDF_Result result;

  if (!doc) {
    return GPDF_ERR_INVALID;
  }
  result = target(doc, ref, &at);
  if (result == GPDF_OK) {
    result = detach(doc, at);
  }
  if (result == GPDF_OK) {
    doc->slots[at].edit = doc->null;
    doc->slots[at].edited = GPDF_EDIT_DELETED;
    changed(doc);
  }
  return result;
}

GPDF_Result gpdf_doc_set_trailer(
    GPDF_Doc * doc, const char * key, const GPDF_Ref * ref) {
  const GPDF_Object ** keys;
  const GPDF_Object ** values;
  const GPDF_Object * trailer = NULL;
  size_t count;
  size_t kept = 0;
  GPDF_Result result;

  result = ready(doc);
  if (result == GPDF_OK && ref &&
      gpdf_doc_named(doc, *ref) == doc->slot_count) {
    result = GPDF_ERR_INVALID;
  }
  if (result != GPDF_OK) {
    return result;
  }
  count = gpdf_dictionary_count(doc->trailer);
  keys = doc->allocator->malloc_fn(
      doc->allocator->ctx, (count + 1) * 2 * sizeof *keys);
  if (!keys) {
    return GPDF_ERR_OOM;
  }
  values = keys + count + 1;
  for (size_t i = 0; i < count; i++) {
    const uint8_t * name = NULL;
    size_t length = 0;
    keys[kept] = gpdf_dictionary_key(doc->trailer, i);
    values[kept] = gpdf_dictionary_value(doc->trailer, i);
    gpdf_object_name(keys[kept], &name, &length);
    kept += !(length == strlen(key) && !memcmp(name, key, length));
  }
  if (ref) {
    result = gpdf_object_new_name(doc->edits, key, strlen(key), &keys[kept]);
    if (result == GPDF_OK) {
      result = gpdf_object_new_reference(doc->edits, *ref, &values[kept]);
    }
    kept++;
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_dictionary(
        doc->edits, keys, values, kept, &trailer);
  }
  doc->allocator->free_fn(doc->allocator->ctx, (void *)keys);
  if (result == GPDF_OK) {
    doc->trailer = trailer;
    changed(doc);
  }
  return result;
}

GPDF_Result gpdf_doc_set_info(GPDF_Doc * doc, const GPDF_Ref * info) {
  return doc ? gpdf_doc_set_trailer(doc, "Info", info) : GPDF_ERR_INVALID;
}

GPDF_Result gpdf_doc_set_header_version(
    GPDF_Doc * doc, unsigned major, unsigned minor) {
  if (!doc || !((major == 1 && minor <= 7) || (major == 2 && !minor))) {
    return GPDF_ERR_INVALID;
  }
  changed(doc);
  doc->major = major;
  doc->minor = minor;
  return GPDF_OK;
}

bool gpdf_doc_is_changed(const GPDF_Doc * doc) {
  return doc && doc->changed;
}
