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
 * @file change.h
 *
 * A small change that touches no page, for the check over the sample files and
 * the fuzzer to append.  It uses only the public interface.
 */

#ifndef GHOTI_IO_GPDF_TOOLS_REWRITE_CHANGE_H
#define GHOTI_IO_GPDF_TOOLS_REWRITE_CHANGE_H

#include <ghoti.io/pdf/pdf.h>

#include <stdlib.h>

/*
 * A new information dictionary in place of the old, and a new key in the
 * catalog: what touches no page.
 */
static inline GPDF_Result gpdf_change(GPDF_Doc * doc) {
  GPDF_Arena * arena = NULL;
  const GPDF_Object * trailer = gpdf_doc_trailer(doc);
  const GPDF_Object * root = gpdf_dictionary_find(trailer, "Root");
  const GPDF_Object * old = gpdf_dictionary_find(trailer, "Info");
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * value = NULL;
  const GPDF_Object * info = NULL;
  const GPDF_Object ** parts = NULL;
  GPDF_Ref ref = {0, 0};
  GPDF_Ref added = {0, 0};
  size_t count = 0;
  size_t i;
  GPDF_Result result = gpdf_arena_create(NULL, &arena);

  if (result == GPDF_OK &&
      gpdf_object_reference(old, &ref) == GPDF_OK &&
      !(gpdf_object_reference(root, &added) == GPDF_OK &&
          added.number == ref.number)) {
    result = gpdf_doc_delete(doc, ref);
    /* One that names nothing, or keeps others, stays. */
    if (result == GPDF_ERR_INVALID) {
      result = GPDF_OK;
    }
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_dictionary(arena, NULL, NULL, 0, &info);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_add(doc, info, &added);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_set_info(doc, &added);
  }
  if (result == GPDF_OK &&
      gpdf_object_reference(root, &ref) == GPDF_OK) {
    result = gpdf_doc_resolve(doc, ref, &catalog);
    if (result == GPDF_OK) {
      count = gpdf_dictionary_count(catalog);
      parts = (const GPDF_Object **)malloc((count + 1) * 2 * sizeof *parts);
      result = parts ? GPDF_OK : GPDF_ERR_OOM;
    }
    for (i = 0; result == GPDF_OK && i < count; i++) {
      parts[i] = gpdf_dictionary_key(catalog, i);
      parts[count + 1 + i] = gpdf_dictionary_value(catalog, i);
    }
    if (result == GPDF_OK) {
      result = gpdf_object_new_name(arena, "Appended", 8, &parts[count]);
    }
    if (result == GPDF_OK) {
      result = gpdf_object_new_boolean(arena, true, &value);
    }
    if (result == GPDF_OK) {
      parts[2 * count + 1] = value;
      result = gpdf_object_new_dictionary(
          arena, parts, parts + count + 1, count + 1, &catalog);
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_set(doc, ref, catalog);
    }
    free((void *)parts);
  }
  gpdf_arena_destroy(arena);
  return result;
}

#endif // GHOTI_IO_GPDF_TOOLS_REWRITE_CHANGE_H
