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

/* Private use areas: U+E000 to U+F8FF and planes 15 and 16. */
static bool private_use(uint32_t code) {
  return (code >= 0xE000 && code <= 0xF8FF) ||
      (code >= 0xF0000 && (code & 0xFFFF) < 0xFFFE);
}

bool gpdf_pdfa_private_use(const GPDF_Object * text) {
  const uint8_t * p = NULL;
  size_t n = 0;
  if (gpdf_object_string(text, &p, &n) != GPDF_OK) {
    return false;
  }
  if (n >= 2 && p[0] == 0xFE && p[1] == 0xFF) {
    for (size_t i = 2; i + 1 < n; i += 2) {
      uint32_t code = (uint32_t)p[i] << 8 | p[i + 1];
      if (code >= 0xD800 && code <= 0xDBFF && i + 3 < n &&
          p[i + 2] >= 0xDC && p[i + 2] <= 0xDF) {
        code = 0x10000 + ((code - 0xD800) << 10) +
            (((uint32_t)p[i + 2] << 8 | p[i + 3]) - 0xDC00);
        i += 2;
      }
      if (private_use(code)) {
        return true;
      }
    }
  }
  else if (n >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) {
    for (size_t i = 3; i < n; i++) {
      /* The lead bytes of U+E000 to U+F8FF, and of planes 15 and 16. */
      if (((p[i] == 0xEE ||
               (p[i] == 0xEF && i + 1 < n && p[i + 1] <= 0xA3)) &&
              i + 2 < n) ||
          (p[i] == 0xF3 && i + 3 < n && p[i + 1] >= 0xB0) ||
          (p[i] == 0xF4 && i + 3 < n)) {
        return true;
      }
    }
  }
  /* PDFDocEncoding has no private use. */
  return false;
}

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

/* Whether a name is a standard structure type; part 1's are those of PDF
 * 1.4, fewer than PDF 1.7's. */
static bool standard_type(
    const gpdf_Ua * ua, const uint8_t * name, size_t length) {
  static const char * const later[] = {"Annot", "THead", "TBody", "TFoot",
      "Ruby", "RB", "RT", "RP", "Warichu", "WT", "WP"};
  if (gpdf_ua_standard(name, length) == UA_NONE) {
    return false;
  }
  if (gpdf_pdfa_part(gpdf_check_report_level(ua->report)) != 1) {
    return true;
  }
  for (size_t i = 0; i < sizeof later / sizeof later[0]; i++) {
    if (strlen(later[i]) == length && !memcmp(later[i], name, length)) {
      return false;
    }
  }
  return true;
}

/* The role map's rules for one element's type.  The map is followed until it
 * ends, returns to a name, or leads to a standard type.  Part 1 does not look
 * for a circle from a type that is standard itself. */
static void role(gpdf_Ua * ua, const GPDF_Object * name, GPDF_Ref at,
    size_t page) {
  const uint8_t * names[MOST_MAPPED + 1];
  size_t lengths[MOST_MAPPED + 1];
  if (gpdf_object_name(name, &names[0], &lengths[0]) != GPDF_OK) {
    return;
  }
  const bool own = standard_type(ua, names[0], lengths[0]);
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
    const bool standard = standard_type(ua, names[end], lengths[end]);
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
    if (standard_type(ua, next, size)) {
      break;
    }
  }
  const bool reached = standard_type(ua, names[end], lengths[end]);
  if (circular &&
      !(own && gpdf_pdfa_part(gpdf_check_report_level(ua->report)) == 1)) {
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
      !gpdf_language_ok(lang,
          gpdf_pdfa_part(gpdf_check_report_level(ua->report)) == 1)) {
    gpdf_ua_found(ua, "6.7.4", 1, at, page);
  }
}

static void element(gpdf_Ua * ua, const GPDF_Object * dictionary, GPDF_Ref at,
    size_t page, void * context) {
  const Elements * e = context;
  role(ua, gpdf_ua_get(ua, dictionary, "S"), at, page);
  language(ua, dictionary, at, page);
  if (gpdf_pdfa_part(gpdf_check_report_level(ua->report)) == 4 &&
      gpdf_pdfa_private_use(gpdf_ua_get(ua, dictionary, "ActualText")) &&
      !gpdf_pdfa_own(ua->report, "6.2.10.8", 1, at, page)) {
    ua->result = GPDF_ERR_OOM;
  }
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

typedef struct {
  void (*each)(void * context, const GPDF_Object * name, GPDF_Ref at);
  void * context;
} Names;

static void element_type(gpdf_Ua * ua, const GPDF_Object * dictionary,
    GPDF_Ref at, size_t page, void * context) {
  const Names * n = context;
  (void)page;
  n->each(n->context, gpdf_ua_get(ua, dictionary, "S"), at);
}

GPDF_Result gpdf_pdfa_tree_names(GPDF_Doc * doc,
    void (*each)(void * context, const GPDF_Object * name, GPDF_Ref at),
    void * context) {
  gpdf_Ua ua;
  memset(&ua, 0, sizeof ua);
  ua.doc = doc;
  ua.result = GPDF_OK;
  const GPDF_Object * catalog = gpdf_ua_resolve(
      &ua, gpdf_dictionary_find(gpdf_doc_trailer(doc), "Root"));
  const GPDF_Object * root = gpdf_ua_get(&ua, catalog, "StructTreeRoot");
  if (gpdf_object_type(root) != GPDF_OBJECT_DICTIONARY) {
    return ua.result;
  }
  ua.root = root;
  GPDF_Ref at = {0, 0};
  (void)gpdf_object_reference(
      gpdf_dictionary_find(catalog, "StructTreeRoot"), &at);
  const GPDF_Object * roles = gpdf_ua_get(&ua, root, "RoleMap");
  for (size_t i = 0; i < gpdf_dictionary_count(roles); i++) {
    each(context, gpdf_dictionary_key(roles, i), at);
    each(context, gpdf_ua_resolve(&ua, gpdf_dictionary_value(roles, i)), at);
  }
  Names n = {each, context};
  gpdf_ua_each_element(&ua, element_type, &n);
  return ua.result;
}
