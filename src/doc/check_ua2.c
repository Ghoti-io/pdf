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
 * PDF/UA-2's rules about the document as a whole: its metadata and catalog,
 * destinations and actions, annotations, form fields, optional content and
 * embedded files.  The structure tree is in check_ua2_tree.c; the pages'
 * content is read by check_ua_content.c, and what fonts are asked in the same
 * way as PDF/A-2 asks it comes from that check.
 */

#include "check_ua_internal.h"
#include "check_ua_tree.h"
#include "pdfa_internal.h"
#include <ghoti.io/pdf/page.h>
#include <ghoti.io/pdf/text.h>
#include <ghoti.io/markup/tree.h>
#include <ghoti.io/markup/xml.h>
#include <stdlib.h>
#include <string.h>

#define MOST_ABOVE 256

static GPDF_Ref catalog_ref(gpdf_Ua * ua) {
  GPDF_Ref ref = {0, 0};
  (void)gpdf_object_reference(
      gpdf_dictionary_find(gpdf_doc_trailer(ua->doc), "Root"), &ref);
  return ref;
}

static bool is_true(
    gpdf_Ua * ua, const GPDF_Object * dictionary, const char * key) {
  bool value = false;
  return gpdf_object_boolean(
             gpdf_ua_get(ua, dictionary, key), &value) == GPDF_OK &&
      value;
}

static bool has(
    gpdf_Ua * ua, const GPDF_Object * dictionary, const char * key) {
  return gpdf_ua_get(ua, dictionary, key) != NULL;
}

static bool is_text(
    gpdf_Ua * ua, const GPDF_Object * dictionary, const char * key) {
  return gpdf_object_type(gpdf_ua_get(ua, dictionary, key)) ==
      GPDF_OBJECT_STRING;
}

/* ---- Text --------------------------------------------------------------- */

/* A text string as UTF-8, the caller's; NULL for what is no string. */
static char * utf8(
    gpdf_Ua * ua, const GPDF_Object * string, size_t * length) {
  const uint8_t * bytes = NULL;
  size_t n = 0;
  char * out = NULL;
  *length = 0;
  if (gpdf_object_string(string, &bytes, &n) != GPDF_OK) {
    return NULL;
  }
  if (gpdf_ua_failed(ua,
          gpdf_text_decode(
              gpdf_doc_allocator(ua->doc), bytes, n, &out, length))) {
    return NULL;
  }
  return out;
}

/* The text of the XML a string holds, the caller's; NULL where the string is
 * none or is not XML. */
static char * rich_text(
    gpdf_Ua * ua, const GPDF_Object * string, size_t * length) {
  const GPDF_Allocator * a = gpdf_doc_allocator(ua->doc);
  size_t n = 0;
  char * written = utf8(ua, string, &n);
  char * out = NULL;
  *length = 0;
  if (!written) {
    return NULL;
  }
  GMARK_Tree_Document * xml = NULL;
  GMARK_XML_Parse_Options options = {0};
  options.allocator = a;
  const GMARK_XML_Status status =
      gmark_xml_parse((const uint8_t *)written, n, &options, &xml, NULL);
  if (status == GMARK_XML_E_OOM) {
    ua->result = GPDF_ERR_OOM;
  }
  else if (status == GMARK_XML_OK &&
      gmark_tree_node_text_content(gmark_tree_document_root(xml), a, &out,
          length) != GMARK_TREE_OK) {
    ua->result = GPDF_ERR_OOM;
    out = NULL;
  }
  gmark_tree_document_free(xml);
  a->free_fn(a->ctx, written);
  return out;
}

/* Whether a rich text entry says what a plain one does; an empty one says
 * what an empty one does. */
static bool same_said(gpdf_Ua * ua, const GPDF_Object * rich,
    const GPDF_Object * plain) {
  const GPDF_Allocator * a = gpdf_doc_allocator(ua->doc);
  const uint8_t * bytes = NULL;
  size_t n = 0, x = 0, y = 0;
  if (gpdf_object_string(rich, &bytes, &n) != GPDF_OK) {
    return false;
  }
  char * left = n ? rich_text(ua, rich, &x) : NULL;
  char * right = utf8(ua, plain, &y);
  const bool same = right && (left || !n) && x == y &&
      (!x || !memcmp(left, right, x));
  if (left) {
    gmark_tree_string_free(a, left);
  }
  a->free_fn(a->ctx, right);
  return same;
}

/* ---- The document ------------------------------------------------------- */

static void metadata(gpdf_Ua * ua) {
  const GPDF_Ref at = catalog_ref(ua);
  const GPDF_Object * stream = gpdf_ua_get(ua, ua->catalog, "Metadata");
  if (gpdf_object_type(stream) != GPDF_OBJECT_STREAM ||
      !gpdf_name_is(gpdf_ua_get(ua, stream, "Type"), "Metadata") ||
      !gpdf_name_is(gpdf_ua_get(ua, stream, "Subtype"), "XML")) {
    gpdf_ua_found(ua, "8.11.1", 2, at, GPDF_NO_PAGE);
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
    if (!said.part_is_two) {
      gpdf_ua_found(ua, "5", 2, at, GPDF_NO_PAGE);
    }
    if (said.wrong_prefix[0]) {
      gpdf_ua_found(ua, "5", 3, at, GPDF_NO_PAGE);
    }
    if (said.wrong_rev_prefix) {
      gpdf_ua_found(ua, "5", 4, at, GPDF_NO_PAGE);
    }
    if (!said.revised) {
      gpdf_ua_found(ua, "5", 5, at, GPDF_NO_PAGE);
    }
  }
  if (!said.title) {
    gpdf_ua_found(ua, "8.11.1", 1, at, GPDF_NO_PAGE);
  }
}

/* The header says 2.0, or the catalog does. */
static void version(gpdf_Ua * ua) {
  gpdf_View view;
  if (gpdf_ua_failed(ua,
          gpdf_source_view(
              ua->doc->source, ua->doc->allocator, 0, 1100, &view))) {
    ua->result = ua->result == GPDF_OK ? GPDF_ERR_IO : ua->result;
    return;
  }
  const uint8_t * p = view.data;
  bool good = false;
  for (size_t i = 0; i + 8 <= view.length; i++) {
    if (!memcmp(p + i, "%PDF-", 5)) {
      good = !memcmp(p + i + 5, "2.0", 3);
      break;
    }
  }
  gpdf_view_release(&view, ua->doc->allocator);
  if (!good &&
      !gpdf_name_is(gpdf_ua_get(ua, ua->catalog, "Version"), "2.0")) {
    gpdf_ua_found(ua, "6.1", 1, (GPDF_Ref){0, 0}, GPDF_NO_PAGE);
  }
}

/* Every configuration of optional content has a name, where there are any
 * besides the default one; none says what to show on its own. */
static void layers(gpdf_Ua * ua) {
  const GPDF_Ref at = catalog_ref(ua);
  const GPDF_Object * properties =
      gpdf_ua_get(ua, ua->catalog, "OCProperties");
  const GPDF_Object * others = gpdf_ua_get(ua, properties, "Configs");
  const size_t count = gpdf_array_count(others);
  for (size_t i = 0; i <= count && ua->result == GPDF_OK; i++) {
    const GPDF_Object * one = i < count
        ? gpdf_ua_resolve(ua, gpdf_array_get(others, i))
        : gpdf_ua_get(ua, properties, "D");
    if (count && one && !gpdf_ua_text(ua, one, "Name")) {
      gpdf_ua_found(ua, "8.7", 1, at, GPDF_NO_PAGE);
    }
    if (gpdf_ua_entry(one, "AS")) {
      gpdf_ua_found(ua, "8.7", 2, at, GPDF_NO_PAGE);
    }
  }
}

static void catalog_rules(gpdf_Ua * ua) {
  const GPDF_Ref at = catalog_ref(ua);
  if (!is_true(ua, gpdf_ua_get(ua, ua->catalog, "MarkInfo"), "Marked")) {
    gpdf_ua_found(ua, "6.2", 1, at, GPDF_NO_PAGE);
  }
  if (!is_true(ua, gpdf_ua_get(ua, ua->catalog, "ViewerPreferences"),
          "DisplayDocTitle")) {
    gpdf_ua_found(ua, "8.11.2", 1, at, GPDF_NO_PAGE);
  }
  if (!ua->root) {
    gpdf_ua_found(ua, "8.2.1", 1, at, GPDF_NO_PAGE);
  }
  if (!ua->catalog_lang) {
    gpdf_ua_found(ua, "8.4.4", 1, at, GPDF_NO_PAGE);
  }
  (void)gpdf_ua_language(ua, ua->catalog, at, GPDF_NO_PAGE);
  metadata(ua);
  if (has(ua, gpdf_ua_get(ua, ua->catalog, "AcroForm"), "XFA")) {
    gpdf_ua_found(ua, "8.10.1", 3, at, GPDF_NO_PAGE);
  }
  layers(ua);
}

/* ---- Destinations ------------------------------------------------------- */

/* Whether a destination array leads to a structure element. */
static const GPDF_Object * element_of(
    gpdf_Ua * ua, const GPDF_Object * array) {
  if (!gpdf_array_count(array)) {
    return NULL;
  }
  const GPDF_Object * first =
      gpdf_ua_resolve(ua, gpdf_array_get(array, 0));
  return gpdf_object_type(first) == GPDF_OBJECT_DICTIONARY &&
          gpdf_dictionary_find(first, "S")
      ? first
      : NULL;
}

typedef struct {
  const uint8_t * name;
  size_t length;
  const GPDF_Object * found;
} Name;

static GPDF_Result named_entry(GPDF_Doc * doc, void * context,
    const GPDF_Object * key, const GPDF_Object * value) {
  (void)doc;
  Name * wanted = context;
  const uint8_t * bytes = NULL;
  size_t length = 0;
  if (!wanted->found &&
      gpdf_object_string(key, &bytes, &length) == GPDF_OK &&
      length == wanted->length &&
      !memcmp(bytes, wanted->name, length)) {
    wanted->found = value;
  }
  return GPDF_OK;
}

/* What a destination written as a name or a string stands for. */
static const GPDF_Object * named(
    gpdf_Ua * ua, const GPDF_Object * written) {
  const uint8_t * bytes = NULL;
  size_t length = 0;
  if (gpdf_object_name(written, &bytes, &length) == GPDF_OK) {
    return gpdf_ua_resolve(ua,
        gpdf_dictionary_find_bytes(
            gpdf_ua_get(ua, ua->catalog, "Dests"), bytes, length));
  }
  Name wanted = {NULL, 0, NULL};
  if (gpdf_object_string(written, &wanted.name, &wanted.length) != GPDF_OK ||
      !wanted.length) {
    return NULL;
  }
  const GPDF_Object * tree =
      gpdf_ua_get(ua, gpdf_ua_get(ua, ua->catalog, "Names"), "Dests");
  if (tree) {
    (void)gpdf_ua_failed(ua,
        gpdf_doc_tree(ua->doc, tree, "Names", named_entry, &wanted));
  }
  return gpdf_ua_resolve(ua, wanted.found);
}

/* The structure element a `Dest`, as written, leads to; NULL when it leads to
 * none. */
static const GPDF_Object * destination(
    gpdf_Ua * ua, const GPDF_Object * written) {
  const GPDF_Object * to = gpdf_ua_resolve(ua, written);
  if (gpdf_object_type(to) == GPDF_OBJECT_NAME ||
      gpdf_object_type(to) == GPDF_OBJECT_STRING) {
    to = named(ua, to);
    if (gpdf_object_type(to) == GPDF_OBJECT_DICTIONARY) {
      to = gpdf_ua_get(ua, to, "SD");
    }
  }
  return element_of(ua, to);
}

static void action(gpdf_Ua * ua, const GPDF_Object * node, GPDF_Ref at) {
  if (gpdf_name_is(gpdf_ua_get(ua, node, "S"), "GoTo") &&
      !destination(ua, gpdf_ua_entry(node, "SD"))) {
    gpdf_ua_found(ua, "8.8", 2, at, GPDF_NO_PAGE);
  }
}

static void outline_item(
    gpdf_Ua * ua, const GPDF_Object * item, GPDF_Ref at) {
  if (gpdf_pdfa_private_use(gpdf_ua_get(ua, item, "Title"))) {
    gpdf_ua_found(ua, "8.6", 1, at, GPDF_NO_PAGE);
  }
  const GPDF_Object * to = gpdf_ua_entry(item, "Dest");
  if (to && !destination(ua, to)) {
    gpdf_ua_found(ua, "8.8", 1, at, GPDF_NO_PAGE);
  }
}

static void actions(gpdf_Ua * ua) {
  const GPDF_Object * open = gpdf_ua_get(ua, ua->catalog, "OpenAction");
  if (gpdf_object_type(open) == GPDF_OBJECT_ARRAY && !element_of(ua, open)) {
    gpdf_ua_found(ua, "8.8", 1, catalog_ref(ua), GPDF_NO_PAGE);
  }
  gpdf_ua_each_action(ua, action, outline_item);
}

/* ---- Fields ------------------------------------------------------------- */

/* An entry of a field, or of the nearest field above that has it. */
static const GPDF_Object * inherited(
    gpdf_Ua * ua, const GPDF_Object * field, const char * key) {
  for (int i = 0; field && i < MOST_ABOVE; i++) {
    const GPDF_Object * value = gpdf_ua_get(ua, field, key);
    if (value) {
      return value;
    }
    field = gpdf_ua_get(ua, field, "Parent");
  }
  return NULL;
}

/* A text field whose value is also given as rich text says the same twice. */
static void rich_value(
    gpdf_Ua * ua, const GPDF_Object * field, GPDF_Ref at) {
  const GPDF_Object * rich = gpdf_ua_get(ua, field, "RV");
  if (!rich || !gpdf_name_is(inherited(ua, field, "FT"), "Tx")) {
    return;
  }
  if (!same_said(ua, rich, inherited(ua, field, "V"))) {
    gpdf_ua_found(ua, "8.10.3.3", 1, at, GPDF_NO_PAGE);
  }
}

static void fields(gpdf_Ua * ua, const GPDF_Object * list, int depth,
    gpdf_Visited * visited) {
  for (size_t i = 0; i < gpdf_array_count(list) && depth < 32 &&
      ua->result == GPDF_OK;
      i++) {
    const GPDF_Object * written = gpdf_array_get(list, i);
    if (gpdf_visited(visited, written)) {
      continue;
    }
    const GPDF_Object * field = gpdf_ua_resolve(ua, written);
    GPDF_Ref at = {0, 0};
    (void)gpdf_object_reference(written, &at);
    rich_value(ua, field, at);
    fields(ua, gpdf_ua_get(ua, field, "Kids"), depth + 1, visited);
  }
}

/* ---- Annotations -------------------------------------------------------- */

/* A link annotation of an element, and where it goes within the document. */
typedef struct {
  const GPDF_Object * element;
  const GPDF_Object * to;
  GPDF_Ref at;
  size_t page;
} Link;

typedef struct {
  gpdf_Ua * ua;
  Link * links;
  size_t count, capacity;
} Annotations;

/* The element an annotation is held in, and whether it or one above it is an
 * artifact. */
typedef struct {
  const GPDF_Object * element; /* NULL for none. */
  gpdf_UaType type;
  bool artifact;
} Holder;

static Holder holder(gpdf_Ua * ua, const GPDF_Object * annotation) {
  Holder held = {NULL, UA_NONE, false};
  int64_t key = 0;
  if (gpdf_object_integer(
          gpdf_ua_get(ua, annotation, "StructParent"), &key) != GPDF_OK) {
    return held;
  }
  const GPDF_Object * node = gpdf_ua_resolve(ua, gpdf_ua_parent(ua, key));
  if (gpdf_object_type(node) != GPDF_OBJECT_DICTIONARY ||
      !gpdf_dictionary_find(node, "S")) {
    return held;
  }
  held.element = node;
  held.type = gpdf_ua2_role(ua, node).type;
  for (int i = 0; node && i < MOST_ABOVE && !held.artifact; i++) {
    held.artifact = gpdf_dictionary_find(node, "S") &&
        gpdf_ua2_role(ua, node).type == UA_ARTIFACT;
    node = gpdf_ua_get(ua, node, "P");
  }
  return held;
}

static bool markup(gpdf_Ua * ua, const GPDF_Object * subtype) {
  static const char * const names[] = {"Text", "FreeText", "Line", "Square",
      "Circle", "Polygon", "PolyLine", "Highlight", "Underline", "Squiggly",
      "StrikeOut", "Stamp", "Caret", "Ink", "FileAttachment", "Redact"};
  (void)ua;
  for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
    if (gpdf_name_is(subtype, names[i])) {
      return true;
    }
  }
  return false;
}

/* Whether the Contents and the Alt, both there, are the same text. */
static bool same_text(gpdf_Ua * ua, const GPDF_Object * contents,
    const GPDF_Object * alt) {
  const GPDF_Allocator * a = gpdf_doc_allocator(ua->doc);
  size_t x = 0, y = 0;
  char * left = utf8(ua, contents, &x);
  char * right = utf8(ua, alt, &y);
  const bool same =
      left && right && x == y && (!x || !memcmp(left, right, x));
  a->free_fn(a->ctx, left);
  a->free_fn(a->ctx, right);
  return same;
}

/* A widget of a field has a label, or says what it is for. */
static void widget(gpdf_Ua * ua, const GPDF_Object * a, const Holder * held,
    GPDF_Ref at, size_t page) {
  if (held->type != UA_FORM) {
    gpdf_ua_found(ua, "8.10.1", 1, at, page);
  }
  if (has(ua, a, "Contents")) {
    return;
  }
  /* A label is a Lbl among what the widget's element holds, with something in
   * it. */
  const GPDF_Object * kids = gpdf_ua_get(ua, held->element, "K");
  const bool many = gpdf_object_type(kids) == GPDF_OBJECT_ARRAY;
  const size_t count = many ? gpdf_array_count(kids) : kids != NULL;
  bool labeled = false;
  for (size_t i = 0; i < count && !labeled && ua->result == GPDF_OK; i++) {
    const GPDF_Object * kid =
        many ? gpdf_ua_resolve(ua, gpdf_array_get(kids, i)) : kids;
    if (gpdf_object_type(kid) != GPDF_OBJECT_DICTIONARY ||
        !gpdf_dictionary_find(kid, "S") ||
        gpdf_ua2_role(ua, kid).type != UA_LBL) {
      continue;
    }
    const GPDF_Object * inside = gpdf_ua_get(ua, kid, "K");
    labeled = inside &&
        (gpdf_object_type(inside) != GPDF_OBJECT_ARRAY ||
            gpdf_array_count(inside));
  }
  if (!labeled) {
    gpdf_ua_found(ua, "8.10.2.3", 1, at, page);
    if (has(ua, a, "AA")) {
      gpdf_ua_found(ua, "8.10.2.3", 2, at, page);
    }
  }
}

/* What one kind of annotation is asked. */
static void of_kind(Annotations * all, const GPDF_Object * a,
    const Holder * held, GPDF_Ref at, size_t page) {
  gpdf_Ua * ua = all->ua;
  const GPDF_Object * subtype = gpdf_ua_get(ua, a, "Subtype");
  const bool read = held->element && !held->artifact;
  const bool contents = has(ua, a, "Contents");
  static const struct {
    const char * subtype;
    const char * clause;
    int test;
  } described[] = {{"Ink", "8.9.2.4.8", 1}, {"Screen", "8.9.2.4.12", 1},
      {"3D", "8.9.2.4.19", 1}, {"RichMedia", "8.9.2.4.19", 2}},
    refused[] = {{"Sound", "8.9.2.4.11", 1}, {"Movie", "8.9.2.4.11", 2},
        {"TrapNet", "8.9.2.4.15", 1}};
  for (size_t i = 0; i < sizeof described / sizeof described[0]; i++) {
    if (!contents && gpdf_name_is(subtype, described[i].subtype)) {
      gpdf_ua_found(ua, described[i].clause, described[i].test, at, page);
    }
  }
  for (size_t i = 0; i < sizeof refused / sizeof refused[0]; i++) {
    if (gpdf_name_is(subtype, refused[i].subtype)) {
      gpdf_ua_found(ua, refused[i].clause, refused[i].test, at, page);
    }
  }
  if (gpdf_name_is(subtype, "Stamp") && !contents && !has(ua, a, "Name")) {
    gpdf_ua_found(ua, "8.9.2.4.7", 1, at, page);
  }
  if (gpdf_name_is(subtype, "Popup") && held->element) {
    gpdf_ua_found(ua, "8.9.2.4.9", 1, at, page);
  }
  if (gpdf_name_is(subtype, "FileAttachment")) {
    const GPDF_Object * file = gpdf_ua_get(ua, a, "FS");
    if (file && !gpdf_ua_entry(file, "AFRelationship")) {
      gpdf_ua_found(ua, "8.9.2.4.10", 1, at, page);
    }
  }
  if (!read) {
    return;
  }
  if (gpdf_name_is(subtype, "PrinterMark")) {
    gpdf_ua_found(ua, "8.9.2.4.14", 1, at, page);
  }
  if (gpdf_name_is(subtype, "Watermark") && held->type != UA_ANNOT) {
    gpdf_ua_found(ua, "8.9.2.4.16", 1, at, page);
  }
  if (markup(ua, subtype) && held->type != UA_ANNOT) {
    gpdf_ua_found(ua, "8.9.2.3", 1, at, page);
  }
  if (gpdf_name_is(subtype, "Widget")) {
    const GPDF_Object * rect = gpdf_ua_get(ua, a, "Rect");
    double r[4] = {0};
    bool numbers = gpdf_array_count(rect) == 4;
    for (size_t i = 0; numbers && i < 4; i++) {
      numbers = gpdf_object_number(
                    gpdf_ua_resolve(ua, gpdf_array_get(rect, i)), &r[i]) ==
          GPDF_OK;
    }
    if (numbers && r[0] == r[2] && r[1] == r[3]) {
      gpdf_ua_found(ua, "8.9.2.4.13", 1, at, page);
    }
    if (inherited(ua, a, "FT")) {
      widget(ua, a, held, at, page);
    }
  }
  if (gpdf_name_is(subtype, "Link")) {
    if (held->type != UA_LINK && held->type != UA_REFERENCE) {
      gpdf_ua_found(ua, "8.2.5.20", 1, at, page);
    }
  }
}

static void annotation(Annotations * all, const GPDF_Object * written,
    const GPDF_Page * page, size_t index) {
  gpdf_Ua * ua = all->ua;
  const GPDF_Object * a = gpdf_ua_resolve(ua, written);
  if (gpdf_object_type(a) != GPDF_OBJECT_DICTIONARY) {
    return;
  }
  GPDF_Ref at = page->ref;
  (void)gpdf_object_reference(written, &at);
  const GPDF_Object * subtype = gpdf_ua_get(ua, a, "Subtype");
  const Holder held = holder(ua, a);
  int64_t flags = 0;
  (void)gpdf_object_integer(gpdf_ua_get(ua, a, "F"), &flags);
  if ((flags & 1) && held.element && !held.artifact) {
    gpdf_ua_found(ua, "8.9.2.2", 1, at, index);
  }
  if ((flags & 32) && !(flags & 256) && held.element && !held.artifact) {
    gpdf_ua_found(ua, "8.9.2.2", 2, at, index);
  }
  of_kind(all, a, &held, at, index);
  const GPDF_Object * contents = gpdf_ua_get(ua, a, "Contents");
  const GPDF_Object * rich = gpdf_ua_get(ua, a, "RC");
  if (rich && contents && markup(ua, subtype) &&
      !same_said(ua, rich, contents)) {
    gpdf_ua_found(ua, "8.9.2.3", 2, at, index);
  }
  const GPDF_Object * alt = gpdf_ua_get(ua, held.element, "Alt");
  if (contents && alt && !same_text(ua, contents, alt)) {
    gpdf_ua_found(ua, "8.9.4.2", 1, at, index);
  }
  if (gpdf_name_is(subtype, "Link")) {
    const GPDF_Object * to = gpdf_ua_entry(a, "Dest");
    if (to && !destination(ua, to)) {
      gpdf_ua_found(ua, "8.8", 1, at, index);
    }
    const GPDF_Object * go = gpdf_ua_get(ua, a, "A");
    const GPDF_Object * structure = to
        ? destination(ua, to)
        : gpdf_name_is(gpdf_ua_get(ua, go, "S"), "GoTo")
        ? destination(ua, gpdf_ua_entry(go, "SD"))
        : NULL;
    if (structure && held.element &&
        !gpdf_ua_failed(ua,
            gpdf_grow(ua->doc, &all->links, &all->capacity, all->count,
                sizeof *all->links))) {
      all->links[all->count++] = (Link){held.element, structure, at, index};
    }
  }
}

static int by_element(const void * a, const void * b) {
  const Link * x = a;
  const Link * y = b;
  if (x->element != y->element) {
    return (uintptr_t)x->element < (uintptr_t)y->element ? -1 : 1;
  }
  return x->page < y->page ? -1 : x->page > y->page;
}

/* Each page's annotations. */
static void pages(gpdf_Ua * ua) {
  Annotations all = {ua, NULL, 0, 0};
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
    const GPDF_Object * tabs = gpdf_ua_get(ua, page.dictionary, "Tabs");
    if (gpdf_array_count(list) && !gpdf_name_is(tabs, "A") &&
        !gpdf_name_is(tabs, "W") && !gpdf_name_is(tabs, "S")) {
      gpdf_ua_found(ua, "8.9.3.3", 1, page.ref, i);
    }
    for (size_t k = 0; k < gpdf_array_count(list); k++) {
      annotation(&all, gpdf_array_get(list, k), &page, i);
    }
  }
  if (all.count) {
    qsort(all.links, all.count, sizeof *all.links, by_element);
  }
  for (size_t i = 1; i < all.count && ua->result == GPDF_OK; i++) {
    if (all.links[i].element == all.links[i - 1].element &&
        all.links[i].to != all.links[i - 1].to) {
      gpdf_ua_found(
          ua, "8.2.5.20", 2, all.links[i].at, all.links[i].page);
    }
  }
  ua->doc->allocator->free_fn(ua->doc->allocator->ctx, all.links);
}

/* ---- Embedded files ------------------------------------------------------ */

static GPDF_Result embedded_file(GPDF_Doc * doc, void * context,
    const GPDF_Object * key, const GPDF_Object * value) {
  (void)doc;
  (void)key;
  gpdf_Ua * ua = context;
  const GPDF_Object * spec = gpdf_ua_resolve(ua, value);
  GPDF_Ref at = {0, 0};
  (void)gpdf_object_reference(value, &at);
  if (gpdf_object_type(spec) == GPDF_OBJECT_DICTIONARY &&
      !is_text(ua, spec, "Desc")) {
    gpdf_ua_found(ua, "8.14.1", 1, at, GPDF_NO_PAGE);
  }
  return ua->result;
}

GPDF_Result gpdf_ua2_check(GPDF_Doc * doc, GPDF_CheckReport ** out) {
  if (out) {
    *out = NULL;
  }
  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  gpdf_Ua ua;
  gpdf_ua_begin(&ua, doc, GPDF_CHECK_PDFUA_2);
  if (ua.result == GPDF_OK) {
    version(&ua);
  }
  if (ua.result == GPDF_OK) {
    catalog_rules(&ua);
  }
  if (ua.result == GPDF_OK) {
    gpdf_ua2_check_tree(&ua);
  }
  if (ua.result == GPDF_OK) {
    gpdf_ua_check_content(&ua);
  }
  if (ua.result == GPDF_OK) {
    actions(&ua);
  }
  if (ua.result == GPDF_OK) {
    pages(&ua);
  }
  gpdf_Visited visited;
  if (ua.result == GPDF_OK &&
      !gpdf_ua_failed(&ua, gpdf_visited_start(doc, &visited))) {
    fields(&ua,
        gpdf_ua_get(&ua, gpdf_ua_get(&ua, ua.catalog, "AcroForm"), "Fields"),
        0, &visited);
    gpdf_visited_end(doc, &visited);
  }
  const GPDF_Object * files = ua.result == GPDF_OK
      ? gpdf_ua_get(
            &ua, gpdf_ua_get(&ua, ua.catalog, "Names"), "EmbeddedFiles")
      : NULL;
  if (files) {
    (void)gpdf_ua_failed(
        &ua, gpdf_doc_tree(doc, files, "Names", embedded_file, &ua));
  }
  return gpdf_ua_end(&ua, out);
}
