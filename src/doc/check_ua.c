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

/*
 * PDF/UA-1's rules about the document as a whole: what its catalog says, its
 * metadata, its annotations and form fields, the media and files it holds.
 * The structure tree and the pages' content are in files of their own.
 *
 * The rules about fonts, optional content and reference XObjects ask what
 * PDF/A-2's ask, and are taken from that check.
 */

#include "check_ua_internal.h"
#include "pdfa_internal.h"
#include <ghoti.io/pdf/filter.h>
#include <ghoti.io/pdf/page.h>
#include <ghoti.io/markup/tree.h>
#include <ghoti.io/markup/xml.h>
#include <stdlib.h>
#include <string.h>

/* How far a role map, a chain of parents or a chain of actions is followed. */
#define MOST_MAPPED 32
#define MOST_ABOVE 256

void gpdf_ua_found(gpdf_Ua * ua, const char * clause, int test, GPDF_Ref at,
    size_t page) {
  if (!gpdf_pdfa_found(ua->report, clause, test, at, page)) {
    ua->result = GPDF_ERR_OOM;
  }
}

bool gpdf_ua_failed(gpdf_Ua * ua, GPDF_Result result) {
  if (result == GPDF_ERR_OOM || result == GPDF_ERR_IO) {
    ua->result = result;
  }
  return result != GPDF_OK;
}

const GPDF_Object * gpdf_ua_resolve(
    gpdf_Ua * ua, const GPDF_Object * object) {
  const GPDF_Object * out = NULL;
  if (!object || ua->result != GPDF_OK ||
      gpdf_ua_failed(ua, gpdf_doc_get(ua->doc, object, &out))) {
    return NULL;
  }
  return gpdf_object_type(out) == GPDF_OBJECT_NULL ? NULL : out;
}

const GPDF_Object * gpdf_ua_entry(
    const GPDF_Object * object, const char * key) {
  if (gpdf_object_type(object) == GPDF_OBJECT_STREAM) {
    object = gpdf_stream_dictionary(object);
  }
  return gpdf_object_type(object) == GPDF_OBJECT_DICTIONARY
      ? gpdf_dictionary_find(object, key)
      : NULL;
}

const GPDF_Object * gpdf_ua_get(
    gpdf_Ua * ua, const GPDF_Object * object, const char * key) {
  return gpdf_ua_resolve(ua, gpdf_ua_entry(object, key));
}

/* The bytes of a text string past its byte order mark, and whether they are
 * UTF-16. */
static const uint8_t * text_of(
    const GPDF_Object * string, size_t * length, bool * wide) {
  const uint8_t * bytes = NULL;
  *wide = false;
  if (gpdf_object_string(string, &bytes, length) != GPDF_OK) {
    *length = 0;
    return NULL;
  }
  if (*length >= 2 && bytes[0] == 0xFE && bytes[1] == 0xFF) {
    *wide = true;
    *length -= 2;
    return bytes + 2;
  }
  if (*length >= 3 && !memcmp(bytes, "\xEF\xBB\xBF", 3)) {
    *length -= 3;
    return bytes + 3;
  }
  return bytes;
}

bool gpdf_ua_text(
    gpdf_Ua * ua, const GPDF_Object * object, const char * key) {
  size_t length = 0;
  bool wide = false;
  (void)text_of(gpdf_ua_get(ua, object, key), &length, &wide);
  return length != 0;
}

/* Whether a text has the form RFC 3066 gives a language tag: parts of one to
 * eight letters or digits joined by hyphens, the first of letters alone; or,
 * with `letters`, the form of RFC 1766, which has no digits. */
static bool language_tag(
    const uint8_t * s, size_t length, bool wide, bool letters) {
  const size_t step = wide ? 2 : 1;
  size_t part = 0;
  bool first = true;
  if (!length || length % step) {
    return false;
  }
  for (size_t i = 0; i < length; i += step) {
    const uint8_t c = s[i + step - 1];
    if (wide && s[i]) {
      return false;
    }
    if (c == '-') {
      if (!part) {
        return false;
      }
      part = 0;
      first = false;
    }
    else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (!first && !letters && c >= '0' && c <= '9')) {
      if (++part > 8) {
        return false;
      }
    }
    else {
      return false;
    }
  }
  return part != 0;
}

bool gpdf_language_ok(const GPDF_Object * lang, bool letters) {
  size_t length = 0;
  bool wide = false;
  const uint8_t * s = text_of(lang, &length, &wide);
  return !length || language_tag(s, length, wide, letters);
}

bool gpdf_ua_language(gpdf_Ua * ua, const GPDF_Object * dictionary,
    GPDF_Ref at, size_t page) {
  const GPDF_Object * lang = gpdf_ua_get(ua, dictionary, "Lang");
  size_t length = 0;
  bool wide = false;
  if (gpdf_object_type(lang) != GPDF_OBJECT_STRING) {
    return false;
  }
  const uint8_t * s = text_of(lang, &length, &wide);
  if (!language_tag(s, length, wide, false)) {
    gpdf_ua_found(
        ua, ua->two ? "8.4.4" : "7.2", ua->two ? 2 : 29, at, page);
  }
  if (ua->two && gpdf_pdfa_private_use(lang)) {
    gpdf_ua_found(ua, "8.6", 1, at, page);
  }
  return true;
}

/* ---- Structure types --------------------------------------------------- */

static const char * const TYPES[] = {"Document", "Part", "Art", "Sect", "Div",
    "BlockQuote", "Caption", "TOC", "TOCI", "Index", "NonStruct", "Private",
    "P", "H", "H1", "H2", "H3", "H4", "H5", "H6", "L", "LI", "Lbl", "LBody",
    "Table", "TR", "TH", "TD", "THead", "TBody", "TFoot", "Span", "Quote",
    "Note", "Reference", "BibEntry", "Code", "Link", "Annot", "Ruby", "RB",
    "RT", "RP", "Warichu", "WT", "WP", "Figure", "Formula", "Form"};
_Static_assert(sizeof TYPES / sizeof TYPES[0] == UA_ROOT,
    "a name for each standard type");

gpdf_UaType gpdf_ua_standard(const uint8_t * name, size_t length) {
  for (int i = 0; i < UA_ROOT; i++) {
    if (strlen(TYPES[i]) == length && !memcmp(TYPES[i], name, length)) {
      return (gpdf_UaType)i;
    }
  }
  return UA_NONE;
}

/* The name the role map gives a name, or NULL. */
static const GPDF_Object * mapped(
    gpdf_Ua * ua, const uint8_t * name, size_t length) {
  const GPDF_Object * to = ua->role_map
      ? gpdf_ua_resolve(
            ua, gpdf_dictionary_find_bytes(ua->role_map, name, length))
      : NULL;
  return gpdf_object_type(to) == GPDF_OBJECT_NAME ? to : NULL;
}

gpdf_UaRole gpdf_ua_role(gpdf_Ua * ua, const GPDF_Object * name) {
  gpdf_UaRole role = {UA_NONE, false, false};
  const uint8_t * names[MOST_MAPPED + 1];
  size_t lengths[MOST_MAPPED + 1];
  if (gpdf_object_name(name, &names[0], &lengths[0]) != GPDF_OK) {
    return role;
  }
  const gpdf_UaType own = gpdf_ua_standard(names[0], lengths[0]);
  gpdf_UaType reached = UA_NONE;
  for (int i = 0; i < MOST_MAPPED; i++) {
    const GPDF_Object * to = mapped(ua, names[i], lengths[i]);
    if (!to) {
      break;
    }
    (void)gpdf_object_name(to, &names[i + 1], &lengths[i + 1]);
    /* A standard name anywhere on the way that is mapped on to another. */
    if (gpdf_ua_standard(names[i], lengths[i]) != UA_NONE &&
        (lengths[i + 1] != lengths[i] ||
            memcmp(names[i + 1], names[i], lengths[i]))) {
      role.remapped = true;
    }
    /* The first standard type on the way is what is meant. */
    if (reached == UA_NONE) {
      reached = gpdf_ua_standard(names[i + 1], lengths[i + 1]);
    }
    for (int k = 0; k <= i; k++) {
      if (lengths[k] == lengths[i + 1] &&
          !memcmp(names[k], names[i + 1], lengths[k])) {
        role.circular = true;
      }
    }
    if (role.circular) {
      break;
    }
  }
  role.type = reached != UA_NONE ? reached : own;
  return role;
}

bool gpdf_ua_element(
    gpdf_Ua * ua, const GPDF_Object * element, gpdf_UaElement * out) {
  const GPDF_Object * node = gpdf_ua_resolve(ua, element);
  if (gpdf_object_type(node) != GPDF_OBJECT_DICTIONARY ||
      !gpdf_dictionary_find(node, "S")) {
    return false;
  }
  out->type = gpdf_ua_role(ua, gpdf_ua_get(ua, node, "S")).type;
  out->alt = gpdf_ua_text(ua, node, "Alt");
  out->own_lang = gpdf_object_type(gpdf_ua_get(ua, node, "Lang")) ==
      GPDF_OBJECT_STRING;
  out->lang = false;
  for (int i = 0; node && i < MOST_ABOVE && !out->lang; i++) {
    out->lang = gpdf_object_type(gpdf_ua_get(ua, node, "Lang")) ==
        GPDF_OBJECT_STRING;
    node = gpdf_ua_get(ua, node, "P");
  }
  return true;
}

/* ---- The parent tree --------------------------------------------------- */

static GPDF_Result parent_entry(GPDF_Doc * doc, void * context,
    const GPDF_Object * key, const GPDF_Object * value) {
  gpdf_Ua * ua = context;
  int64_t number = 0;
  if (gpdf_object_integer(key, &number) != GPDF_OK) {
    return GPDF_OK;
  }
  const GPDF_Result result = gpdf_grow(doc, &ua->parents,
      &ua->parent_capacity, ua->parent_count, sizeof *ua->parents);
  if (result == GPDF_OK) {
    ua->parents[ua->parent_count++] = (gpdf_UaEntry){number, value};
  }
  return result;
}

static int by_key(const void * a, const void * b) {
  const gpdf_UaEntry * x = a;
  const gpdf_UaEntry * y = b;
  return x->key < y->key ? -1 : x->key > y->key;
}

const GPDF_Object * gpdf_ua_parent(gpdf_Ua * ua, int64_t key) {
  const gpdf_UaEntry wanted = {key, NULL};
  const gpdf_UaEntry * had = ua->parent_count
      ? bsearch(&wanted, ua->parents, ua->parent_count, sizeof wanted, by_key)
      : NULL;
  return had ? had->value : NULL;
}

/* ---- The catalog ------------------------------------------------------- */

static bool is_true(
    gpdf_Ua * ua, const GPDF_Object * dictionary, const char * key) {
  bool value = false;
  return gpdf_object_boolean(
             gpdf_ua_get(ua, dictionary, key), &value) == GPDF_OK &&
      value;
}

static GPDF_Ref catalog_ref(gpdf_Ua * ua) {
  GPDF_Ref ref = {0, 0};
  (void)gpdf_object_reference(
      gpdf_dictionary_find(gpdf_doc_trailer(ua->doc), "Root"), &ref);
  return ref;
}

static void metadata(gpdf_Ua * ua) {
  const GPDF_Ref at = catalog_ref(ua);
  const GPDF_Object * stream = gpdf_ua_get(ua, ua->catalog, "Metadata");
  if (gpdf_object_type(stream) != GPDF_OBJECT_STREAM ||
      !gpdf_name_is(gpdf_ua_get(ua, stream, "Type"), "Metadata") ||
      !gpdf_name_is(gpdf_ua_get(ua, stream, "Subtype"), "XML")) {
    gpdf_ua_found(ua, "7.1", 8, at, GPDF_NO_PAGE);
    return;
  }
  gpdf_XmpUa said;
  if (gpdf_ua_failed(ua, gpdf_pdfa_xmp_ua(ua->doc, stream, &said))) {
    return;
  }
  if (!said.identified) {
    gpdf_ua_found(ua, "5", 1, at, GPDF_NO_PAGE);
  }
  else {
    if (!said.part_is_one) {
      gpdf_ua_found(ua, "5", 2, at, GPDF_NO_PAGE);
    }
    for (int i = 0; i < 3; i++) {
      if (said.wrong_prefix[i]) {
        gpdf_ua_found(ua, "5", 3 + i, at, GPDF_NO_PAGE);
      }
    }
  }
  if (!said.title) {
    gpdf_ua_found(ua, "7.1", 9, at, GPDF_NO_PAGE);
  }
  if (said.default_only && !ua->catalog_lang) {
    gpdf_ua_found(ua, "7.2", 33, at, GPDF_NO_PAGE);
  }
}

/* 7.15: whether an XFA form's configuration asks for dynamic rendering. */
static bool dynamic(gpdf_Ua * ua, const uint8_t * data, size_t length) {
  GMARK_Tree_Document * xml = NULL;
  GMARK_XML_Parse_Options options = {0};
  options.allocator = gpdf_doc_allocator(ua->doc);
  const GMARK_XML_Status status =
      gmark_xml_parse(data, length, &options, &xml, NULL);
  bool found = false;
  if (status == GMARK_XML_E_OOM) {
    ua->result = GPDF_ERR_OOM;
  }
  else if (status == GMARK_XML_OK) {
    const GMARK_Tree_Node * root = gmark_tree_document_root(xml);
    for (const GMARK_Tree_Node * at = gmark_tree_node_first_child(root);
        at && !found; at = gmark_tree_node_next_in_order(root, at, false)) {
      const char * name = gmark_tree_element_local_name(at);
      const GMARK_Tree_Node * up = gmark_tree_node_parent(at);
      const char * above = up ? gmark_tree_element_local_name(up) : NULL;
      if (!name || !above || strcmp(name, "dynamicRender") ||
          strcmp(above, "acrobat7")) {
        continue;
      }
      char * text = NULL;
      size_t n = 0;
      if (gmark_tree_node_text_content(at, gpdf_doc_allocator(ua->doc), &text,
              &n) == GMARK_TREE_OK) {
        found = n == 8 && !memcmp(text, "required", 8);
        gmark_tree_string_free(gpdf_doc_allocator(ua->doc), text);
      }
    }
  }
  gmark_tree_document_free(xml);
  return found;
}

/* The XFA of the form is one stream, or an array naming the packets of one
 * document. */
static void xfa(gpdf_Ua * ua, const GPDF_Object * form) {
  const GPDF_Object * held = gpdf_ua_get(ua, form, "XFA");
  const bool many = gpdf_object_type(held) == GPDF_OBJECT_ARRAY;
  const size_t count = many ? gpdf_array_count(held) / 2 : held != NULL;
  const GPDF_Allocator * a = gpdf_doc_allocator(ua->doc);
  uint8_t * all = NULL;
  size_t length = 0;
  for (size_t i = 0; i < count && ua->result == GPDF_OK; i++) {
    const GPDF_Object * stream = many
        ? gpdf_ua_resolve(ua, gpdf_array_get(held, 2 * i + 1))
        : held;
    GPDF_Decoded decoded;
    memset(&decoded, 0, sizeof decoded);
    if (gpdf_object_type(stream) == GPDF_OBJECT_STREAM &&
        !gpdf_ua_failed(
            ua, gpdf_doc_stream_decode(ua->doc, stream, &decoded)) &&
        decoded.length && decoded.length < SIZE_MAX - length) {
      uint8_t * grown = a->realloc_fn(a->ctx, all, length + decoded.length);
      if (!grown) {
        ua->result = GPDF_ERR_OOM;
      }
      else {
        all = grown;
        memcpy(all + length, decoded.data, decoded.length);
        length += decoded.length;
      }
    }
    gpdf_decoded_clear(&decoded, a);
  }
  if (length && ua->result == GPDF_OK && dynamic(ua, all, length)) {
    gpdf_ua_found(ua, "7.15", 1, catalog_ref(ua), GPDF_NO_PAGE);
  }
  a->free_fn(a->ctx, all);
}

/* 7.2: a field's TU is read aloud; its language is the catalog's, or that the
 * field's own element states. */
static void field_language(
    gpdf_Ua * ua, const GPDF_Object * field, GPDF_Ref at) {
  if (ua->catalog_lang ||
      gpdf_object_type(gpdf_ua_get(ua, field, "TU")) != GPDF_OBJECT_STRING) {
    return;
  }
  int64_t key = 0;
  gpdf_UaElement element;
  if (gpdf_object_integer(
          gpdf_ua_get(ua, field, "StructParent"), &key) == GPDF_OK &&
      gpdf_ua_element(ua, gpdf_ua_parent(ua, key), &element) &&
      element.own_lang) {
    return;
  }
  gpdf_ua_found(ua, "7.2", 25, at, GPDF_NO_PAGE);
}

static void fields(gpdf_Ua * ua, const GPDF_Object * list, int depth,
    gpdf_Visited * visited) {
  for (size_t i = 0;
      i < gpdf_array_count(list) && depth < MOST_MAPPED &&
      ua->result == GPDF_OK;
      i++) {
    const GPDF_Object * written = gpdf_array_get(list, i);
    if (gpdf_visited(visited, written)) {
      continue;
    }
    const GPDF_Object * field = gpdf_ua_resolve(ua, written);
    GPDF_Ref at = {0, 0};
    (void)gpdf_object_reference(written, &at);
    /* A kid without a name of its own is a widget of the field above. */
    if (!depth || gpdf_ua_entry(field, "T")) {
      field_language(ua, field, at);
    }
    fields(ua, gpdf_ua_get(ua, field, "Kids"), depth + 1, visited);
  }
}

static void catalog_rules(gpdf_Ua * ua) {
  const GPDF_Ref at = catalog_ref(ua);
  const GPDF_Object * info = gpdf_ua_get(ua, ua->catalog, "MarkInfo");
  if (!is_true(ua, info, "Marked")) {
    gpdf_ua_found(ua, "6.2", 1, at, GPDF_NO_PAGE);
  }
  if (is_true(ua, info, "Suspects")) {
    gpdf_ua_found(ua, "7.1", 4, at, GPDF_NO_PAGE);
  }
  if (!is_true(ua, gpdf_ua_get(ua, ua->catalog, "ViewerPreferences"),
          "DisplayDocTitle")) {
    gpdf_ua_found(ua, "7.1", 10, at, GPDF_NO_PAGE);
  }
  if (!ua->root) {
    gpdf_ua_found(ua, "7.1", 11, at, GPDF_NO_PAGE);
  }
  if (!ua->catalog_lang &&
      gpdf_ua_get(ua, gpdf_ua_get(ua, ua->catalog, "Outlines"), "First")) {
    gpdf_ua_found(ua, "7.2", 2, at, GPDF_NO_PAGE);
  }
  (void)gpdf_ua_language(ua, ua->catalog, at, GPDF_NO_PAGE);
  metadata(ua);
  const GPDF_Object * form = gpdf_ua_get(ua, ua->catalog, "AcroForm");
  xfa(ua, form);
  gpdf_Visited visited;
  if (!gpdf_ua_failed(ua, gpdf_visited_start(ua->doc, &visited))) {
    fields(ua, gpdf_ua_get(ua, form, "Fields"), 0, &visited);
    gpdf_visited_end(ua->doc, &visited);
  }
  if (gpdf_doc_is_encrypted(ua->doc)) {
    int64_t permissions = 0;
    const GPDF_Object * encrypt = gpdf_ua_resolve(
        ua, gpdf_dictionary_find(gpdf_doc_trailer(ua->doc), "Encrypt"));
    /* Bit 10: text and graphics may be read out. */
    if (gpdf_object_integer(
            gpdf_ua_get(ua, encrypt, "P"), &permissions) != GPDF_OK ||
        !(permissions & 512)) {
      gpdf_ua_found(ua, "7.16", 1, (GPDF_Ref){0, 0}, GPDF_NO_PAGE);
    }
  }
}

/* ---- Actions and media ------------------------------------------------- */

typedef struct {
  const GPDF_Object * object; /* As written. */
  GPDF_Ref at;
} Waiting;

typedef struct {
  gpdf_Ua * ua;
  gpdf_Visited visited;
  Waiting * items;
  size_t count, capacity;
  /* What PDF/UA-2's check asks of each action and each outline item. */
  gpdf_UaVisit action, item;
} Queue;

static void push(Queue * q, const GPDF_Object * object, GPDF_Ref at) {
  if (object && q->ua->result == GPDF_OK &&
      !gpdf_ua_failed(q->ua,
          gpdf_grow(q->ua->doc, &q->items, &q->capacity, q->count,
              sizeof *q->items))) {
    q->items[q->count++] = (Waiting){object, at};
  }
}

/* 7.18.6.2: what a media clip says of its data. */
static void clip(gpdf_Ua * ua, const GPDF_Object * data, GPDF_Ref at) {
  if (!gpdf_name_is(gpdf_ua_get(ua, data, "S"), "MCD")) {
    return;
  }
  if (gpdf_object_type(gpdf_ua_get(ua, data, "CT")) != GPDF_OBJECT_STRING) {
    gpdf_ua_found(ua, "7.18.6.2", 1, at, GPDF_NO_PAGE);
  }
  /* Pairs of a language, which may be empty, and a text, which may not. */
  const GPDF_Object * alt = gpdf_ua_get(ua, data, "Alt");
  const size_t count = gpdf_array_count(alt);
  bool good =
      gpdf_object_type(alt) == GPDF_OBJECT_ARRAY && !(count % 2);
  for (size_t i = 0; good && i < count; i++) {
    const GPDF_Object * one = gpdf_ua_resolve(ua, gpdf_array_get(alt, i));
    size_t length = 0;
    bool wide = false;
    (void)text_of(one, &length, &wide);
    good = gpdf_object_type(one) == GPDF_OBJECT_STRING &&
        (!(i % 2) || length);
  }
  if (!good) {
    gpdf_ua_found(ua, "7.18.6.2", 2, at, GPDF_NO_PAGE);
  }
}

/* An action or a rendition: its media clips are checked, and what follows it
 * queued. */
static void act(Queue * q, Waiting item) {
  gpdf_Ua * ua = q->ua;
  if (gpdf_visited(&q->visited, item.object)) {
    return;
  }
  const GPDF_Object * node = gpdf_ua_resolve(ua, item.object);
  (void)gpdf_object_reference(item.object, &item.at);
  if (gpdf_object_type(node) == GPDF_OBJECT_ARRAY) {
    for (size_t i = 0; i < gpdf_array_count(node); i++) {
      push(q, gpdf_array_get(node, i), item.at);
    }
    return;
  }
  const GPDF_Object * kind = gpdf_ua_get(ua, node, "S");
  if (q->action) {
    q->action(ua, node, item.at);
  }
  if (gpdf_name_is(kind, "Rendition")) {
    push(q, gpdf_ua_entry(node, "R"), item.at);
  }
  else if (gpdf_name_is(kind, "SR")) {
    push(q, gpdf_ua_entry(node, "R"), item.at);
  }
  else if (gpdf_name_is(kind, "MR") && !ua->two) {
    clip(ua, gpdf_ua_get(ua, node, "C"), item.at);
  }
  push(q, gpdf_ua_entry(node, "Next"), item.at);
}

/* The actions of a dictionary's `A` and `AA`. */
static void actions_of(
    Queue * q, const GPDF_Object * dictionary, GPDF_Ref at) {
  push(q, gpdf_ua_entry(dictionary, "A"), at);
  const GPDF_Object * more = gpdf_ua_get(q->ua, dictionary, "AA");
  for (size_t i = 0; i < gpdf_dictionary_count(more); i++) {
    push(q, gpdf_dictionary_value(more, i), at);
  }
}

static void run(Queue * q) {
  while (q->count && q->ua->result == GPDF_OK) {
    act(q, q->items[--q->count]);
  }
}

/* The actions of the outline, however its entries are linked. */
static void outline(Queue * q) {
  gpdf_Ua * ua = q->ua;
  Queue items = {ua, {NULL, 0}, NULL, 0, 0, NULL, NULL};
  if (gpdf_ua_failed(ua, gpdf_visited_start(ua->doc, &items.visited))) {
    return;
  }
  const GPDF_Ref none = {0, 0};
  push(&items,
      gpdf_ua_entry(gpdf_ua_get(ua, ua->catalog, "Outlines"), "First"), none);
  while (items.count && ua->result == GPDF_OK) {
    const Waiting one = items.items[--items.count];
    if (gpdf_visited(&items.visited, one.object)) {
      continue;
    }
    const GPDF_Object * item = gpdf_ua_resolve(ua, one.object);
    if (q->item) {
      GPDF_Ref at = {0, 0};
      (void)gpdf_object_reference(one.object, &at);
      q->item(ua, item, at);
    }
    push(q, gpdf_ua_entry(item, "A"), none);
    push(&items, gpdf_ua_entry(item, "Next"), none);
    push(&items, gpdf_ua_entry(item, "First"), none);
  }
  gpdf_visited_end(ua->doc, &items.visited);
  ua->doc->allocator->free_fn(ua->doc->allocator->ctx, items.items);
}

/* ---- Annotations ------------------------------------------------------- */

/* Whether an annotation lies wholly off the visible page. */
static bool outside(
    gpdf_Ua * ua, const GPDF_Object * annotation, GPDF_Rect crop) {
  const GPDF_Object * rect = gpdf_ua_get(ua, annotation, "Rect");
  double r[4] = {0};
  if (gpdf_array_count(rect) != 4) {
    return false;
  }
  for (size_t i = 0; i < 4; i++) {
    if (gpdf_object_number(
            gpdf_ua_resolve(ua, gpdf_array_get(rect, i)), &r[i]) != GPDF_OK) {
      return false;
    }
  }
  const double left = r[0] < r[2] ? r[0] : r[2];
  const double right = r[0] < r[2] ? r[2] : r[0];
  const double bottom = r[1] < r[3] ? r[1] : r[3];
  const double top = r[1] < r[3] ? r[3] : r[1];
  return right <= crop.left || left >= crop.right || top <= crop.bottom ||
      bottom >= crop.top;
}

static void annotation(
    gpdf_Ua * ua, const GPDF_Object * written, const GPDF_Page * page,
    size_t index) {
  const GPDF_Object * a = gpdf_ua_resolve(ua, written);
  if (gpdf_object_type(a) != GPDF_OBJECT_DICTIONARY) {
    return;
  }
  GPDF_Ref at = page->ref;
  (void)gpdf_object_reference(written, &at);
  const GPDF_Object * subtype = gpdf_ua_get(ua, a, "Subtype");
  const bool widget = gpdf_name_is(subtype, "Widget");
  const bool link = gpdf_name_is(subtype, "Link");
  const bool printer = gpdf_name_is(subtype, "PrinterMark");
  int64_t flags = 0;
  (void)gpdf_object_integer(gpdf_ua_get(ua, a, "F"), &flags);
  /* A hidden annotation, or one off the page, is not part of what is read. */
  const bool seen = !(flags & 2) && !outside(ua, a, page->crop);
  int64_t key = 0;
  gpdf_UaElement element = {UA_NONE, false, false, false};
  const bool held =
      gpdf_object_integer(
          gpdf_ua_get(ua, a, "StructParent"), &key) == GPDF_OK &&
      gpdf_ua_element(ua, gpdf_ua_parent(ua, key), &element);
  if (gpdf_name_is(subtype, "TrapNet")) {
    gpdf_ua_found(ua, "7.18.2", 1, at, index);
  }
  if (printer && held) {
    gpdf_ua_found(ua, "7.18.8", 1, at, index);
  }
  if (gpdf_object_type(gpdf_ua_get(ua, a, "Contents")) ==
          GPDF_OBJECT_STRING &&
      !element.own_lang && !ua->catalog_lang) {
    gpdf_ua_found(ua, "7.2", 24, at, index);
  }
  if (!seen) {
    return;
  }
  const bool contents = gpdf_ua_text(ua, a, "Contents");
  if (!widget && !link && !printer && element.type != UA_ANNOT) {
    gpdf_ua_found(ua, "7.18.1", 1, at, index);
  }
  if (!widget && !contents && !element.alt) {
    gpdf_ua_found(ua, "7.18.1", 2, at, index);
  }
  if (widget) {
    /* The TU is the field's: the widget's when it has a name of its own or
     * no field above it. */
    const GPDF_Object * field = gpdf_ua_entry(a, "T")
        ? a
        : gpdf_ua_get(ua, a, "Parent");
    if (!gpdf_ua_text(ua, field ? field : a, "TU") && !element.alt) {
      gpdf_ua_found(ua, "7.18.1", 3, at, index);
    }
    if (element.type != UA_FORM) {
      gpdf_ua_found(ua, "7.18.4", 1, at, index);
    }
  }
  if (link) {
    if (element.type != UA_LINK) {
      gpdf_ua_found(ua, "7.18.5", 1, at, index);
    }
    if (!contents) {
      gpdf_ua_found(ua, "7.18.5", 2, at, index);
    }
  }
}

/* Each page's annotations and additional actions. */
static void pages(gpdf_Ua * ua, Queue * q) {
  size_t count = 0;
  if (gpdf_ua_failed(ua, gpdf_doc_page_count(ua->doc, &count))) {
    return;
  }
  for (size_t i = 0; i < count && ua->result == GPDF_OK; i++) {
    GPDF_Page page;
    if (gpdf_ua_failed(ua, gpdf_doc_page(ua->doc, i, &page))) {
      continue;
    }
    const GPDF_Object * list = gpdf_ua_get(ua, page.dictionary, "Annots");
    if (gpdf_array_count(list) &&
        !gpdf_name_is(gpdf_ua_get(ua, page.dictionary, "Tabs"), "S")) {
      gpdf_ua_found(ua, "7.18.3", 1, page.ref, i);
    }
    actions_of(q, page.dictionary, page.ref);
    for (size_t k = 0; k < gpdf_array_count(list); k++) {
      annotation(ua, gpdf_array_get(list, k), &page, i);
      actions_of(q, gpdf_ua_resolve(ua, gpdf_array_get(list, k)), page.ref);
    }
  }
}

static void annotations_and_actions(gpdf_Ua * ua) {
  Queue q = {ua, {NULL, 0}, NULL, 0, 0, NULL, NULL};
  if (gpdf_ua_failed(ua, gpdf_visited_start(ua->doc, &q.visited))) {
    return;
  }
  const GPDF_Ref at = catalog_ref(ua);
  push(&q, gpdf_ua_entry(ua->catalog, "OpenAction"), at);
  actions_of(&q, ua->catalog, at);
  outline(&q);
  pages(ua, &q);
  run(&q);
  gpdf_visited_end(ua->doc, &q.visited);
  ua->doc->allocator->free_fn(ua->doc->allocator->ctx, q.items);
}

/* The actions of a dictionary's `A`, and of those entries of its `AA` that
 * are triggers of what it is. */
static void triggered(Queue * q, const GPDF_Object * dictionary, GPDF_Ref at,
    const char * const * triggers) {
  push(q, gpdf_ua_entry(dictionary, "A"), at);
  const GPDF_Object * more = gpdf_ua_get(q->ua, dictionary, "AA");
  for (; *triggers; triggers++) {
    push(q, gpdf_ua_entry(more, *triggers), at);
  }
}

/* The catalog's triggers are closing, saving and printing; a page's, opening
 * and closing it; an annotation's, what the pointer, the focus and the page
 * do; a field's, what is typed, shown, checked and computed. */
static const char * const CATALOG_TRIGGERS[] = {
    "WC", "WS", "DS", "WP", "DP", NULL};
static const char * const PAGE_TRIGGERS[] = {"O", "C", NULL};
static const char * const ANNOTATION_TRIGGERS[] = {
    "E", "X", "D", "U", "Fo", "Bl", "PO", "PC", "PV", "PI", NULL};
static const char * const FIELD_TRIGGERS[] = {"K", "F", "V", "C", NULL};

/* The additional actions of the form's fields. */
static void field_actions(Queue * q) {
  gpdf_Ua * ua = q->ua;
  Queue fields = {ua, {NULL, 0}, NULL, 0, 0, NULL, NULL};
  if (gpdf_ua_failed(ua, gpdf_visited_start(ua->doc, &fields.visited))) {
    return;
  }
  const GPDF_Ref none = {0, 0};
  push(&fields,
      gpdf_ua_entry(gpdf_ua_get(ua, ua->catalog, "AcroForm"), "Fields"), none);
  while (fields.count && ua->result == GPDF_OK) {
    const Waiting one = fields.items[--fields.count];
    if (gpdf_visited(&fields.visited, one.object)) {
      continue;
    }
    GPDF_Ref at = one.at;
    (void)gpdf_object_reference(one.object, &at);
    const GPDF_Object * node = gpdf_ua_resolve(ua, one.object);
    if (gpdf_object_type(node) == GPDF_OBJECT_ARRAY) {
      for (size_t i = 0; i < gpdf_array_count(node); i++) {
        push(&fields, gpdf_array_get(node, i), at);
      }
    }
    else {
      triggered(q, node, at, FIELD_TRIGGERS);
      push(&fields, gpdf_ua_entry(node, "Kids"), at);
    }
  }
  gpdf_visited_end(ua->doc, &fields.visited);
  ua->doc->allocator->free_fn(ua->doc->allocator->ctx, fields.items);
}

void gpdf_ua_each_action(
    gpdf_Ua * ua, gpdf_UaVisit action, gpdf_UaVisit item) {
  Queue q = {ua, {NULL, 0}, NULL, 0, 0, action, item};
  if (gpdf_ua_failed(ua, gpdf_visited_start(ua->doc, &q.visited))) {
    return;
  }
  const GPDF_Ref at = catalog_ref(ua);
  push(&q, gpdf_ua_entry(ua->catalog, "OpenAction"), at);
  triggered(&q, ua->catalog, at, CATALOG_TRIGGERS);
  outline(&q);
  field_actions(&q);
  size_t count = 0;
  (void)gpdf_ua_failed(ua, gpdf_doc_page_count(ua->doc, &count));
  for (size_t i = 0; i < count && ua->result == GPDF_OK; i++) {
    GPDF_Page page;
    if (gpdf_ua_failed(ua, gpdf_doc_page(ua->doc, i, &page))) {
      continue;
    }
    triggered(&q, page.dictionary, page.ref, PAGE_TRIGGERS);
    const GPDF_Object * list = gpdf_ua_get(ua, page.dictionary, "Annots");
    for (size_t k = 0; k < gpdf_array_count(list); k++) {
      triggered(&q, gpdf_ua_resolve(ua, gpdf_array_get(list, k)), page.ref,
          ANNOTATION_TRIGGERS);
    }
  }
  run(&q);
  gpdf_visited_end(ua->doc, &q.visited);
  ua->doc->allocator->free_fn(ua->doc->allocator->ctx, q.items);
}

/* ---- Embedded files ---------------------------------------------------- */

/* 7.11: every object the trailer reaches, for file specifications that hold a
 * file. */
static void embedded_files(gpdf_Ua * ua) {
  Queue q = {ua, {NULL, 0}, NULL, 0, 0, NULL, NULL};
  if (gpdf_ua_failed(ua, gpdf_visited_start(ua->doc, &q.visited))) {
    return;
  }
  const GPDF_Ref none = {0, 0};
  push(&q, gpdf_doc_trailer(ua->doc), none);
  while (q.count && ua->result == GPDF_OK) {
    Waiting item = q.items[--q.count];
    if (gpdf_visited(&q.visited, item.object)) {
      continue;
    }
    (void)gpdf_object_reference(item.object, &item.at);
    const GPDF_Object * node = gpdf_ua_resolve(ua, item.object);
    if (gpdf_object_type(node) == GPDF_OBJECT_STREAM) {
      node = gpdf_stream_dictionary(node);
    }
    if (gpdf_object_type(node) == GPDF_OBJECT_ARRAY) {
      for (size_t i = 0; i < gpdf_array_count(node); i++) {
        push(&q, gpdf_array_get(node, i), item.at);
      }
    }
    else if (gpdf_object_type(node) == GPDF_OBJECT_DICTIONARY) {
      if (gpdf_dictionary_find(node, "EF") &&
          (!gpdf_ua_text(ua, node, "F") || !gpdf_ua_text(ua, node, "UF"))) {
        gpdf_ua_found(ua, "7.11", 1, item.at, GPDF_NO_PAGE);
      }
      for (size_t i = 0; i < gpdf_dictionary_count(node); i++) {
        push(&q, gpdf_dictionary_value(node, i), item.at);
      }
    }
  }
  gpdf_visited_end(ua->doc, &q.visited);
  ua->doc->allocator->free_fn(ua->doc->allocator->ctx, q.items);
}

/* ---- The header -------------------------------------------------------- */

/* 6.1: the header starts a line, names a version 1.0 to 1.7 and ends the
 * line.  Bytes on earlier lines do not matter. */
static void header(gpdf_Ua * ua) {
  gpdf_View view;
  if (gpdf_ua_failed(ua,
          gpdf_source_view(
              ua->doc->source, ua->doc->allocator, 0, 1100, &view))) {
    ua->result = ua->result == GPDF_OK ? GPDF_ERR_IO : ua->result;
    return;
  }
  const uint8_t * p = view.data;
  bool good = false;
  for (size_t i = 0; i + 9 <= view.length; i++) {
    if (!memcmp(p + i, "%PDF-", 5)) {
      good = (!i || p[i - 1] == '\n' || p[i - 1] == '\r') &&
          !memcmp(p + i + 5, "1.", 2) && p[i + 7] >= '0' && p[i + 7] <= '7' &&
          (p[i + 8] == '\n' || p[i + 8] == '\r');
      break;
    }
  }
  gpdf_view_release(&view, ua->doc->allocator);
  if (!good) {
    gpdf_ua_found(ua, "6.1", 1, (GPDF_Ref){0, 0}, GPDF_NO_PAGE);
  }
}

/* ---- What PDF/A-2 asks in the same way --------------------------------- */

/* A rule of PDF/A-2, and what it is in PDF/UA-1 and in PDF/UA-2; a test of
 * 0 for one the standard does not have. */
static const struct {
  const char * from;
  int from_test;
  const char * to[2];
  int to_test[2];
} SHARED[] = {
    {"6.2.9", 2, {"7.20", ""}, {1, 0}},
    {"6.9", 1, {"7.10", ""}, {1, 0}},
    {"6.9", 4, {"7.10", ""}, {2, 0}},
    {"6.2.11.3.1", 1, {"7.21.3.1", "8.4.5.3.1"}, {1, 1}},
    {"6.2.11.3.2", 1, {"7.21.3.2", "8.4.5.3.2"}, {1, 1}},
    {"6.2.11.3.3", 1, {"7.21.3.3", "8.4.5.4"}, {1, 1}},
    {"6.2.11.3.3", 2, {"7.21.3.3", "8.4.5.4"}, {2, 2}},
    {"6.2.11.3.3", 3, {"7.21.3.3", "8.4.5.4"}, {3, 3}},
    {"6.2.11.6", 2, {"7.21.6", "8.4.5.7"}, {2, 2}},
    {"6.2.11.6", 3, {"7.21.6", "8.4.5.7"}, {3, 3}},
};

/* A CMap used by another and only named is not embedded either: the second
 * thing to say of it. */
static void named_cmap(gpdf_Ua * ua, GPDF_Ref at, size_t page) {
  const GPDF_Object * font = NULL;
  if (at.number &&
      !gpdf_ua_failed(ua, gpdf_doc_resolve(ua->doc, at, &font)) &&
      gpdf_object_type(gpdf_ua_get(
          ua, gpdf_ua_get(ua, font, "Encoding"), "UseCMap")) ==
          GPDF_OBJECT_NAME) {
    gpdf_ua_found(ua, ua->two ? "8.4.5.4" : "7.21.3.3", 1, at, page);
  }
}

static void shared_rules(gpdf_Ua * ua) {
  GPDF_CheckReport * report = NULL;
  /* Nested as deep as can be, so embedded documents are not read again. */
  const GPDF_Result result = gpdf_pdfa_check_nested(
      ua->doc, GPDF_CHECK_PDFA_2B, GPDF_PDFA_MOST_NESTING, &report);
  if (result != GPDF_OK) {
    ua->result = result;
    return;
  }
  const int which = ua->two;
  for (size_t i = 0; i < gpdf_check_finding_count(report); i++) {
    GPDF_CheckFinding f;
    (void)gpdf_check_finding(report, i, &f);
    for (size_t k = 0; k < sizeof SHARED / sizeof SHARED[0]; k++) {
      if (f.rule->test == SHARED[k].from_test && SHARED[k].to_test[which] &&
          !strcmp(f.rule->clause, SHARED[k].from)) {
        gpdf_ua_found(ua, SHARED[k].to[which], SHARED[k].to_test[which],
            f.object, f.page);
        if (!strcmp(f.rule->clause, "6.2.11.3.3") && f.rule->test == 3) {
          named_cmap(ua, f.object, f.page);
        }
      }
    }
  }
  gpdf_check_report_destroy(report);
}

void gpdf_ua_begin(gpdf_Ua * ua, GPDF_Doc * doc, GPDF_CheckLevel level) {
  memset(ua, 0, sizeof *ua);
  ua->doc = doc;
  ua->two = level == GPDF_CHECK_PDFUA_2;
  ua->result = gpdf_doc_check_open(doc);
  if (ua->result != GPDF_OK) {
    return;
  }
  ua->report = gpdf_check_report_new(gpdf_doc_allocator(doc), level);
  if (!ua->report) {
    ua->result = GPDF_ERR_OOM;
    return;
  }
  shared_rules(ua);
  if (ua->result != GPDF_OK) {
    return;
  }
  ua->catalog = gpdf_ua_resolve(
      ua, gpdf_dictionary_find(gpdf_doc_trailer(doc), "Root"));
  const GPDF_Object * root = gpdf_ua_get(ua, ua->catalog, "StructTreeRoot");
  ua->root = gpdf_object_type(root) == GPDF_OBJECT_DICTIONARY ? root : NULL;
  ua->role_map = gpdf_ua_get(ua, ua->root, "RoleMap");
  ua->catalog_lang = gpdf_object_type(gpdf_ua_get(ua, ua->catalog, "Lang")) ==
      GPDF_OBJECT_STRING;
  const GPDF_Object * parents = gpdf_ua_get(ua, ua->root, "ParentTree");
  if (parents) {
    (void)gpdf_ua_failed(
        ua, gpdf_doc_tree(doc, parents, "Nums", parent_entry, ua));
  }
  if (ua->parent_count) {
    qsort(ua->parents, ua->parent_count, sizeof *ua->parents, by_key);
  }
}

GPDF_Result gpdf_ua_end(gpdf_Ua * ua, GPDF_CheckReport ** out) {
  GPDF_Result result = ua->result;
  if (ua->report) {
    const GPDF_Allocator * a = gpdf_doc_allocator(ua->doc);
    a->free_fn(a->ctx, ua->parents);
    if (gpdf_check_report_oom(ua->report)) {
      result = GPDF_ERR_OOM;
    }
  }
  if (result == GPDF_OK) {
    *out = ua->report;
  }
  else {
    gpdf_check_report_destroy(ua->report);
  }
  return result;
}

GPDF_Result gpdf_ua_check(GPDF_Doc * doc, GPDF_CheckReport ** out) {
  if (out) {
    *out = NULL;
  }
  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  gpdf_Ua ua;
  gpdf_ua_begin(&ua, doc, GPDF_CHECK_PDFUA_1);
  if (ua.result == GPDF_OK) {
    header(&ua);
  }
  if (ua.result == GPDF_OK) {
    catalog_rules(&ua);
  }
  if (ua.result == GPDF_OK) {
    gpdf_ua_check_tree(&ua);
  }
  if (ua.result == GPDF_OK) {
    gpdf_ua_check_content(&ua);
  }
  if (ua.result == GPDF_OK) {
    annotations_and_actions(&ua);
  }
  if (ua.result == GPDF_OK) {
    embedded_files(&ua);
  }
  return gpdf_ua_end(&ua, out);
}
