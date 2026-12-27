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
 * Carrying what belongs to a document as a whole into another: the document
 * information and XMP metadata, viewer preferences, the open action and other
 * actions, output intents and article threads.  There is one of most of these,
 * and the destination's stands.
 */

#include "../object/internal.h"
#include "import.h"
#include "shared.h"

#include <ghoti.io/pdf/edit.h>
#include <ghoti.io/pdf/macros.h>

#include <string.h>

static bool nothing(const GPDF_Object * value) {
  return !value || value->type == GPDF_OBJECT_NULL;
}

static void left(gpdf_Import * im, GPDF_DiagnosticCode code) {
  gpdf_diagnostics_add(im->dst->diagnostics, code, 0);
}

/* The entry of a catalog, followed. */
static GPDF_Result held(
    GPDF_Doc * doc, const char * key, const GPDF_Object ** out) {
  const GPDF_Object * catalog = NULL;
  GPDF_Result result = gpdf_doc_catalog(doc, &catalog);
  return result == GPDF_OK ? gpdf_doc_entry_of(doc, catalog, key, out)
                           : result;
}

/* The entry of a catalog as it is written, a reference where it is one. */
static GPDF_Result written(
    GPDF_Doc * doc, const char * key, const GPDF_Object ** out) {
  const GPDF_Object * catalog = NULL;
  GPDF_Result result = gpdf_doc_catalog(doc, &catalog);
  *out = result == GPDF_OK ? gpdf_dictionary_find(catalog, key) : NULL;
  return result;
}

/* ---- Metadata ---------------------------------------------------------- */

static GPDF_Result metadata(gpdf_Import * im) {
  const GPDF_Object * info = gpdf_dictionary_find(im->src->trailer, "Info");
  const GPDF_Object * had = gpdf_dictionary_find(im->dst->trailer, "Info");
  const GPDF_Object * xmp = NULL;
  const GPDF_Object * ours = NULL;
  const GPDF_Object * made = NULL;
  GPDF_Result result = written(im->src, "Metadata", &xmp);

  if (result == GPDF_OK) {
    result = written(im->dst, "Metadata", &ours);
  }
  if (result != GPDF_OK || (nothing(info) && nothing(xmp))) {
    return result;
  }
  if (!nothing(had) || !nothing(ours)) {
    left(im, GPDF_DIAG_IMPORT_METADATA);
    return GPDF_OK;
  }
  if (!nothing(info)) {
    GPDF_Ref ref = {0, 0};
    result = gpdf_import_value(im, info, &made);
    if (result == GPDF_OK &&
        gpdf_object_reference(made, &ref) != GPDF_OK && !nothing(made)) {
      result = gpdf_import_make(im, made, &ref);
    }
    if (result == GPDF_OK && ref.number) {
      result = gpdf_doc_set_info(im->dst, &ref);
    }
  }
  if (result == GPDF_OK && !nothing(xmp)) {
    result = gpdf_import_value(im, xmp, &made);
    if (result == GPDF_OK && !nothing(made)) {
      result = gpdf_changes_add(&im->catalog, "Metadata", made);
    }
  }
  return result;
}

/* ---- Viewer preferences ------------------------------------------------ */

static GPDF_Result viewer(gpdf_Import * im) {
  const GPDF_Object * theirs = NULL;
  const GPDF_Object * ours = NULL;
  const GPDF_Object * made = NULL;
  bool added = false;
  GPDF_Result result = held(im->src, "ViewerPreferences", &theirs);

  if (result == GPDF_OK) {
    result = held(im->dst, "ViewerPreferences", &ours);
  }
  made = ours && ours->type == GPDF_OBJECT_DICTIONARY ? ours : NULL;
  for (size_t i = 0;
      result == GPDF_OK && i < gpdf_dictionary_count(theirs); i++) {
    const GPDF_Object * name = gpdf_dictionary_key(theirs, i);
    const GPDF_Object * value = gpdf_dictionary_value(theirs, i);
    const GPDF_Object * had;
    char key[64];
    if (name->as.text.length >= sizeof key ||
        (name->as.text.length &&
            memchr(name->as.text.bytes, 0, name->as.text.length))) {
      left(im, GPDF_DIAG_IMPORT_VIEWER);
      continue;
    }
    memcpy(key, name->as.text.bytes, name->as.text.length);
    key[name->as.text.length] = 0;
    had = gpdf_dictionary_find(made, key);
    if (had) {
      bool same = false;
      result = gpdf_import_equal(im, value, had, &same);
      if (result == GPDF_OK && !same) {
        left(im, GPDF_DIAG_IMPORT_VIEWER);
      }
    } else if (!strcmp(key, "PrintPageRange") && !(im->whole && im->empty)) {
      left(im, GPDF_DIAG_IMPORT_VIEWER);
    } else {
      const char * const keys[1] = {key};
      const GPDF_Object * copy = NULL;
      result = gpdf_import_value(im, value, &copy);
      if (result == GPDF_OK) {
        result = gpdf_dictionary_with(
            im->dst, im->dst->edits, made, keys, &copy, 1, &made);
        added = true;
      }
    }
  }
  return result == GPDF_OK && added
      ? gpdf_changes_add(&im->catalog, "ViewerPreferences", made)
      : result;
}

/* ---- Actions ----------------------------------------------------------- */

/* Whether a destination written as an array names a page that is taken. */
static bool leads_to_taken(gpdf_Import * im, const GPDF_Object * array) {
  GPDF_Ref page = {0, 0};
  int64_t number = 0;
  size_t slot;
  if (gpdf_object_integer(gpdf_array_get(array, 0), &number) == GPDF_OK) {
    return number >= 0 && (uint64_t)number < im->source_pages &&
        im->page_numbers[number] > 1;
  }
  if (gpdf_object_reference(gpdf_array_get(array, 0), &page) != GPDF_OK) {
    return false;
  }
  slot = gpdf_doc_named(im->src, page);
  return slot < im->src->slot_count && (im->flags[slot] & GPDF_AT_TAKEN);
}

/* What the open action of the source is in the destination, or nothing. */
static GPDF_Result open_value(
    gpdf_Import * im, const GPDF_Object * theirs, const GPDF_Object ** out) {
  const GPDF_Object * target = NULL;
  const uint8_t * type = NULL;
  size_t length = 0;
  GPDF_Result result;

  *out = NULL;
  if (theirs->type == GPDF_OBJECT_ARRAY) {
    return leads_to_taken(im, theirs)
        ? gpdf_import_destination(im, theirs, out)
        : GPDF_OK;
  }
  if (theirs->type != GPDF_OBJECT_DICTIONARY) {
    return GPDF_OK;
  }
  if (gpdf_object_name(gpdf_dictionary_find(theirs, "S"), &type, &length) !=
          GPDF_OK ||
      length != 4 || memcmp(type, "GoTo", 4)) {
    return im->whole ? gpdf_import_value(im, theirs, out) : GPDF_OK;
  }
  result = gpdf_doc_entry_of(im->src, theirs, "D", &target);
  if (result != GPDF_OK ||
      (target->type == GPDF_OBJECT_ARRAY && !leads_to_taken(im, target))) {
    return result;
  }
  result = gpdf_import_value(im, theirs, out);
  /* A name that names nothing that comes is dropped from the action. */
  if (result == GPDF_OK && !gpdf_dictionary_find(*out, "D")) {
    *out = NULL;
  }
  return result;
}

static GPDF_Result actions(gpdf_Import * im) {
  const GPDF_Object * theirs = NULL;
  const GPDF_Object * ours = NULL;
  const GPDF_Object * made = NULL;
  GPDF_Result result = held(im->src, "OpenAction", &theirs);

  if (result == GPDF_OK) {
    result = held(im->dst, "OpenAction", &ours);
  }
  if (result == GPDF_OK && !nothing(theirs)) {
    if (nothing(ours)) {
      result = open_value(im, theirs, &made);
    }
    if (result == GPDF_OK && made) {
      result = gpdf_changes_add(&im->catalog, "OpenAction", made);
    } else if (result == GPDF_OK) {
      left(im, GPDF_DIAG_IMPORT_ACTION);
    }
  }
  if (result == GPDF_OK) {
    result = held(im->src, "AA", &theirs);
  }
  if (result == GPDF_OK) {
    result = held(im->dst, "AA", &ours);
  }
  if (result == GPDF_OK && !nothing(theirs)) {
    if (nothing(ours) && im->whole) {
      result = gpdf_import_value(im, theirs, &made);
      if (result == GPDF_OK) {
        result = gpdf_changes_add(&im->catalog, "AA", made);
      }
    } else {
      left(im, GPDF_DIAG_IMPORT_ACTION);
    }
  }
  return result;
}

static GPDF_Result output_intents(gpdf_Import * im) {
  const GPDF_Object * theirs = NULL;
  const GPDF_Object * ours = NULL;
  const GPDF_Object * made = NULL;
  GPDF_Result result = held(im->src, "OutputIntents", &theirs);

  if (result == GPDF_OK) {
    result = held(im->dst, "OutputIntents", &ours);
  }
  if (result != GPDF_OK || !gpdf_array_count(theirs)) {
    return result;
  }
  if (!nothing(ours)) {
    left(im, GPDF_DIAG_IMPORT_OUTPUT_INTENT);
    return GPDF_OK;
  }
  result = gpdf_import_value(im, theirs, &made);
  return result == GPDF_OK
      ? gpdf_changes_add(&im->catalog, "OutputIntents", made)
      : result;
}

/* ---- Article threads --------------------------------------------------- */

/* A bead of the source that comes, and its page in the destination. */
typedef struct Coming {
  const GPDF_Object * rectangle; /* A copy in the destination. */
  uint32_t page;
} Coming;

static GPDF_Result entry_dictionary(gpdf_Import * im, const char * const * keys,
    const GPDF_Object * const * values, size_t count,
    const GPDF_Object ** out) {
  return gpdf_dictionary_with(
      im->dst, im->dst->edits, NULL, keys, values, count, out);
}

/* The beads of a thread that are on pages taken; `lost` if any are not. */
static GPDF_Result gather_beads(gpdf_Import * im, const GPDF_Object * thread,
    Coming ** beads, size_t * count, size_t * capacity, bool * lost) {
  const GPDF_Object * next = gpdf_dictionary_find(thread, "F");
  GPDF_Ref first = {0, 0};
  GPDF_Result result = GPDF_OK;
  size_t walked = 0;

  (void)gpdf_object_reference(next, &first);
  while (result == GPDF_OK && !nothing(next)) {
    const GPDF_Object * bead = NULL;
    const GPDF_Object * rectangle = NULL;
    GPDF_Ref page = {0, 0};
    GPDF_Ref here = {0, 0};
    size_t slot;
    /* A chain that does not return to its first bead ends at the bound. */
    if (walked++ >= im->src->limits.max_pages) {
      *lost = true;
      break;
    }
    result = gpdf_doc_reach(im->src, next, &bead);
    if (result != GPDF_OK || bead->type != GPDF_OBJECT_DICTIONARY) {
      break;
    }
    (void)gpdf_object_reference(gpdf_dictionary_find(bead, "P"), &page);
    slot = gpdf_doc_named(im->src, page);
    if (page.number && slot < im->src->slot_count &&
        (im->flags[slot] & GPDF_AT_TAKEN)) {
      result = gpdf_doc_entry_of(im->src, bead, "R", &rectangle);
      if (result == GPDF_OK) {
        result = gpdf_grow(
            im->dst, beads, capacity, *count, sizeof **beads);
      }
      if (result == GPDF_OK) {
        (*beads)[*count].page = im->map[slot];
        result = gpdf_import_value(
            im, rectangle, &(*beads)[*count].rectangle);
        (*count)++;
      }
    } else {
      *lost = true;
    }
    next = gpdf_dictionary_find(bead, "N");
    if (gpdf_object_reference(next, &here) == GPDF_OK &&
        here.number == first.number) {
      break;
    }
  }
  return result;
}

/* Write a thread of the destination holding the beads gathered. */
static GPDF_Result make_thread(gpdf_Import * im, const GPDF_Object * theirs,
    const Coming * beads, size_t count, const GPDF_Object ** out) {
  static const char * const THREAD[] = {"Type", "F", "I"};
  static const char * const BEAD[] = {"Type", "T", "V", "N", "P", "R"};
  const GPDF_Object * values[6] = {0};
  const GPDF_Object * made = NULL;
  const GPDF_Object * type = NULL;
  const GPDF_Object * information = NULL;
  GPDF_Ref thread = {0, 0};
  GPDF_Ref * refs = NULL;
  const GPDF_Allocator * a = im->dst->allocator;
  GPDF_Result result = gpdf_import_reserve(im, &thread);

  if (result == GPDF_OK) {
    refs = a->calloc_fn(a->ctx, count, sizeof *refs);
    result = refs ? GPDF_OK : GPDF_ERR_OOM;
  }
  for (size_t i = 0; result == GPDF_OK && i < count; i++) {
    result = gpdf_import_reserve(im, &refs[i]);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_name(im->dst->edits, "Bead", 4, &type);
  }
  for (size_t i = 0; result == GPDF_OK && i < count; i++) {
    GPDF_Ref page = {beads[i].page, 0};
    values[0] = type;
    values[5] = beads[i].rectangle;
    result = gpdf_object_new_reference(im->dst->edits, thread, &values[1]);
    if (result == GPDF_OK) {
      result = gpdf_object_new_reference(
          im->dst->edits, refs[(i + count - 1) % count], &values[2]);
    }
    if (result == GPDF_OK) {
      result = gpdf_object_new_reference(
          im->dst->edits, refs[(i + 1) % count], &values[3]);
    }
    if (result == GPDF_OK) {
      result = gpdf_object_new_reference(im->dst->edits, page, &values[4]);
    }
    if (result == GPDF_OK) {
      result = entry_dictionary(im, BEAD, values, 6, &made);
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_set(im->dst, refs[i], made);
    }
    if (result == GPDF_OK) {
      result = gpdf_grow(im->dst, &im->beads, &im->bead_capacity,
          im->bead_count, sizeof *im->beads);
    }
    if (result == GPDF_OK) {
      im->beads[im->bead_count].page = beads[i].page;
      im->beads[im->bead_count++].bead = refs[i];
    }
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_name(im->dst->edits, "Thread", 6, &values[0]);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_reference(im->dst->edits, refs[0], &values[1]);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(im->src, theirs, "I", &information);
  }
  values[2] = NULL;
  if (result == GPDF_OK && !nothing(information)) {
    result = gpdf_import_value(im, information, &values[2]);
  }
  if (result == GPDF_OK) {
    result = entry_dictionary(im, THREAD, values, 3, &made);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_set(im->dst, thread, made);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_reference(im->dst->edits, thread, out);
  }
  a->free_fn(a->ctx, refs);
  return result;
}

static GPDF_Result threads(gpdf_Import * im) {
  const GPDF_Allocator * a = im->dst->allocator;
  const GPDF_Object * theirs = NULL;
  const GPDF_Object * ours = NULL;
  const GPDF_Object ** items = NULL;
  const GPDF_Object * made = NULL;
  Coming * beads = NULL;
  size_t capacity = 0;
  size_t count;
  size_t kept = 0;
  size_t had;
  GPDF_Result result = held(im->src, "Threads", &theirs);

  if (result == GPDF_OK) {
    result = held(im->dst, "Threads", &ours);
  }
  count = gpdf_array_count(theirs);
  if (result != GPDF_OK || !count) {
    return result;
  }
  had = gpdf_array_count(ours);
  items = a->malloc_fn(a->ctx, (had + count) * sizeof *items);
  if (!items) {
    return GPDF_ERR_OOM;
  }
  for (size_t i = 0; i < had; i++) {
    items[kept++] = gpdf_array_get(ours, i);
  }
  for (size_t i = 0; result == GPDF_OK && i < count; i++) {
    const GPDF_Object * thread = NULL;
    size_t found = 0;
    bool lost = false;
    result = gpdf_doc_reach(im->src, gpdf_array_get(theirs, i), &thread);
    if (result == GPDF_OK) {
      result =
          gather_beads(im, thread, &beads, &found, &capacity, &lost);
    }
    if (result == GPDF_OK && (lost || !found)) {
      left(im, GPDF_DIAG_IMPORT_THREAD);
    }
    if (result == GPDF_OK && found) {
      result = make_thread(im, thread, beads, found, &items[kept]);
      kept += result == GPDF_OK;
    }
  }
  if (result == GPDF_OK && kept > had) {
    result = gpdf_object_new_array(im->dst->edits, items, kept, &made);
    if (result == GPDF_OK) {
      result = gpdf_changes_add(&im->catalog, "Threads", made);
    }
  }
  a->free_fn(a->ctx, beads);
  a->free_fn(a->ctx, (void *)items);
  return result;
}

/* ------------------------------------------------------------------------ */

GPDF_Result gpdf_carry_document_begin(gpdf_Import * im) {
  GPDF_Result result;

  if (gpdf_doc_is_encrypted(im->src)) {
    left(im, GPDF_DIAG_IMPORT_DECRYPTED);
  }
  result = metadata(im);
  if (result == GPDF_OK) {
    result = viewer(im);
  }
  if (result == GPDF_OK) {
    result = actions(im);
  }
  if (result == GPDF_OK) {
    result = output_intents(im);
  }
  if (result == GPDF_OK) {
    result = threads(im);
  }
  return result;
}

/* Each page's /B lists the beads on it. */
GPDF_Result gpdf_carry_document_finish(gpdf_Import * im) {
  static const char * const KEY[1] = {"B"};
  const GPDF_Allocator * a = im->dst->allocator;
  const GPDF_Object ** items = NULL;
  GPDF_Result result = GPDF_OK;

  if (!im->bead_count) {
    return GPDF_OK;
  }
  items = a->malloc_fn(a->ctx, im->bead_count * sizeof *items);
  if (!items) {
    return GPDF_ERR_OOM;
  }
  for (size_t i = 0; result == GPDF_OK && i < im->bead_count; i++) {
    GPDF_Ref page = {im->beads[i].page, 0};
    const GPDF_Object * object = NULL;
    const GPDF_Object * list = NULL;
    size_t count = 0;
    size_t k = 0;
    while (k < i && im->beads[k].page != page.number) {
      k++;
    }
    if (k < i) {
      continue; /* Written with the page's first bead. */
    }
    for (k = i; result == GPDF_OK && k < im->bead_count; k++) {
      if (im->beads[k].page == page.number) {
        result = gpdf_object_new_reference(
            im->dst->edits, im->beads[k].bead, &items[count++]);
      }
    }
    if (result == GPDF_OK) {
      result = gpdf_object_new_array(im->dst->edits, items, count, &list);
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_resolve(im->dst, page, &object);
    }
    if (result == GPDF_OK) {
      result = gpdf_dictionary_with(
          im->dst, im->dst->edits, object, KEY, &list, 1, &object);
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_set(im->dst, page, object);
    }
  }
  a->free_fn(a->ctx, (void *)items);
  return result;
}
