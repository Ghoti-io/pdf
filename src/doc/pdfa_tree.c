/*
 * Copyright (C) 2026 Corey Pennycuff
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * This file is part of Ghoti.io PDF, free software under version 3 of the
 * GNU Lesser General Public License; see COPYING.LESSER.
 */

/*
 * What PDF/A asks of a document at level A (6.7): that it says it is tagged,
 * that it has a structure tree whose types are standard ones or role mapped to
 * them, and that the languages it states are language tags.  The tree is read
 * as the PDF/UA check reads it, which also finds the files its elements name
 * as associated.
 */

#include "check_ua_internal.h"
#include "pdfa_internal.h"
#include <string.h>

/* How far a role map is followed. */
#define MOST_MAPPED 32

void gpdf_pdfa_associate(
    const GPDF_Object * files, uint8_t * associated, uint32_t limit) {
  if (gpdf_object_type(files) != GPDF_OBJECT_ARRAY) {
    return;
  }
  for (size_t i = 0; i < gpdf_array_count(files); i++) {
    GPDF_Ref ref = {0, 0};
    if (gpdf_object_reference(gpdf_array_get(files, i), &ref) == GPDF_OK &&
        ref.number < limit) {
      associated[ref.number] = 1;
    }
  }
}

/* The role map's rules for one element's type.  The map is followed until it
 * ends, returns to a name, or leads a type that is not standard to one that
 * is. */
static void role(gpdf_Ua * ua, const GPDF_Object * name, GPDF_Ref at,
    size_t page) {
  const uint8_t * names[MOST_MAPPED + 1];
  size_t lengths[MOST_MAPPED + 1];
  if (gpdf_object_name(name, &names[0], &lengths[0]) != GPDF_OK) {
    return;
  }
  const bool own = gpdf_ua_standard(names[0], lengths[0]) != UA_NONE;
  bool circular = false;
  int end = 0;
  while (end < MOST_MAPPED && ua->role_map) {
    const GPDF_Object * to = gpdf_ua_resolve(ua,
        gpdf_dictionary_find_bytes(ua->role_map, names[end], lengths[end]));
    const uint8_t * next = NULL;
    size_t size = 0;
    if (gpdf_object_name(to, &next, &size) != GPDF_OK) {
      break;
    }
    const bool standard = gpdf_ua_standard(names[end], lengths[end]) != UA_NONE;
    /* A standard type mapped to itself is left as it is. */
    if (standard && size == lengths[end] && !memcmp(next, names[end], size)) {
      break;
    }
    for (int k = 0; k <= end; k++) {
      circular = circular ||
          (lengths[k] == size && !memcmp(names[k], next, size));
    }
    if (circular) {
      break;
    }
    names[++end] = next;
    lengths[end] = size;
    if (!own && gpdf_ua_standard(next, size) != UA_NONE) {
      break;
    }
  }
  const bool reached = gpdf_ua_standard(names[end], lengths[end]) != UA_NONE;
  if (circular) {
    gpdf_ua_found(ua, "6.7.3.4", 2, at, page);
  }
  if (!own && !reached && !circular) {
    gpdf_ua_found(ua, "6.7.3.4", 1, at, page);
  }
  if (own && !reached) {
    gpdf_ua_found(ua, "6.7.3.4", 3, at, page);
  }
}

typedef struct {
  uint8_t * associated;
  uint32_t limit;
} Elements;

static void language(gpdf_Ua * ua, const GPDF_Object * dictionary,
    GPDF_Ref at, size_t page) {
  const GPDF_Object * lang = gpdf_ua_get(ua, dictionary, "Lang");
  if (gpdf_object_type(lang) == GPDF_OBJECT_STRING &&
      !gpdf_language_ok(lang, false)) {
    gpdf_ua_found(ua, "6.7.4", 1, at, page);
  }
}

static void element(gpdf_Ua * ua, const GPDF_Object * dictionary, GPDF_Ref at,
    size_t page, void * context) {
  const Elements * e = context;
  role(ua, gpdf_ua_get(ua, dictionary, "S"), at, page);
  language(ua, dictionary, at, page);
  gpdf_pdfa_associate(
      gpdf_ua_get(ua, dictionary, "AF"), e->associated, e->limit);
}

GPDF_Result gpdf_pdfa_check_tree(GPDF_Doc * doc, GPDF_CheckReport * report,
    uint8_t * associated, uint32_t limit) {
  gpdf_Ua ua;
  memset(&ua, 0, sizeof ua);
  ua.doc = doc;
  ua.report = report;
  ua.result = GPDF_OK;
  const GPDF_Object * written =
      gpdf_dictionary_find(gpdf_doc_trailer(doc), "Root");
  GPDF_Ref at = {0, 0};
  (void)gpdf_object_reference(written, &at);
  ua.catalog = gpdf_ua_resolve(&ua, written);
  const GPDF_Object * root = gpdf_ua_get(&ua, ua.catalog, "StructTreeRoot");
  ua.root = gpdf_object_type(root) == GPDF_OBJECT_DICTIONARY ? root : NULL;
  ua.role_map = gpdf_ua_get(&ua, ua.root, "RoleMap");
  bool marked = false;
  (void)gpdf_object_boolean(
      gpdf_ua_get(&ua, gpdf_ua_get(&ua, ua.catalog, "MarkInfo"), "Marked"),
      &marked);
  if (!marked) {
    gpdf_ua_found(&ua, "6.7.2.2", 1, at, GPDF_NO_PAGE);
  }
  if (!ua.root) {
    gpdf_ua_found(&ua, "6.7.3.3", 1, at, GPDF_NO_PAGE);
  }
  language(&ua, ua.catalog, at, GPDF_NO_PAGE);
  Elements e = {associated, limit};
  if (ua.result == GPDF_OK) {
    gpdf_ua_each_element(&ua, element, &e);
  }
  return ua.result;
}
