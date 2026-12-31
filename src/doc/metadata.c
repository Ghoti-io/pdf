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
 * The information dictionary (14.3.3), the XMP metadata stream (14.3.2) and
 * the viewer preferences (12.2).
 */

#include "../object/internal.h"
#include "assemble.h"
#include "date.h"

#include <ghoti.io/markup/xml/xml_parse.h>
#include <ghoti.io/markup/xml/xml_writer.h>
#include <ghoti.io/pdf/edit.h>
#include <ghoti.io/pdf/metadata.h>

#include <string.h>

#define RDF "http://www.w3.org/1999/02/22-rdf-syntax-ns#"
#define DC "http://purl.org/dc/elements/1.1/"
#define XAP "http://ns.adobe.com/xap/1.0/"
#define PDFNS "http://ns.adobe.com/pdf/1.3/"
#define XMLNS "http://www.w3.org/XML/1998/namespace"

typedef enum { PLAIN, ALTERNATIVE, SEQUENCE } Shape;

/* Each field, in both records. */
static const struct Field {
  const char * info;
  const char * ns;
  const char * prefix;
  const char * local;
  Shape shape;
  bool date;
} FIELDS[GPDF_INFO_FIELD_COUNT] = {
    [GPDF_INFO_TITLE] = {"Title", DC, "dc", "title", ALTERNATIVE, false},
    [GPDF_INFO_AUTHOR] = {"Author", DC, "dc", "creator", SEQUENCE, false},
    [GPDF_INFO_SUBJECT] = {"Subject", DC, "dc", "description", ALTERNATIVE,
        false},
    [GPDF_INFO_KEYWORDS] = {"Keywords", PDFNS, "pdf", "Keywords", PLAIN,
        false},
    [GPDF_INFO_CREATOR] = {"Creator", XAP, "xmp", "CreatorTool", PLAIN, false},
    [GPDF_INFO_PRODUCER] = {"Producer", PDFNS, "pdf", "Producer", PLAIN,
        false},
    [GPDF_INFO_CREATED] = {"CreationDate", XAP, "xmp", "CreateDate", PLAIN,
        true},
    [GPDF_INFO_MODIFIED] = {"ModDate", XAP, "xmp", "ModifyDate", PLAIN, true},
    [GPDF_INFO_TRAPPED] = {"Trapped", PDFNS, "pdf", "Trapped", PLAIN, false}};

#define ALL_FIELDS ((1u << GPDF_INFO_FIELD_COUNT) - 1)

/* A copy of text among the document's features, which a change forgets. */
static GPDF_Result keep(
    GPDF_Doc * doc, const char * text, size_t length, const char ** out) {
  char * kept = gpdf_arena_alloc(doc->features->arena, length + 1);
  if (!kept) {
    return GPDF_ERR_OOM;
  }
  if (length) {
    memcpy(kept, text, length);
  }
  kept[length] = 0;
  *out = kept;
  return GPDF_OK;
}

static GPDF_Result ready(GPDF_Doc * doc) {
  gpdf_Features * features = NULL;
  {
    GPDF_Result open = gpdf_doc_check_open(doc);
    if (open != GPDF_OK) {
      return open;
    }
  }
  return gpdf_doc_features(doc, &features);
}

/* ---- The information dictionary ---------------------------------------- */

static GPDF_Result info_dictionary(GPDF_Doc * doc, const GPDF_Object ** out) {
  return gpdf_doc_reach(
      doc, gpdf_dictionary_find(doc->trailer, "Info") ?
          gpdf_dictionary_find(doc->trailer, "Info") : doc->null, out);
}

GPDF_Result gpdf_doc_info(GPDF_Doc * doc, GPDF_Metadata * out) {
  GPDF_Metadata made = {{0}};
  const GPDF_Object * info = NULL;
  GPDF_Result result;

  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  result = ready(doc);
  if (result == GPDF_OK) {
    result = info_dictionary(doc, &info);
  }
  for (int f = 0; result == GPDF_OK && f < GPDF_INFO_FIELD_COUNT; f++) {
    const GPDF_Object * value = NULL;
    const uint8_t * bytes = NULL;
    const char * text = NULL;
    size_t length = 0;
    gpdf_Date date;
    char written[GPDF_DATE_BYTES];

    result = gpdf_doc_entry_of(doc, info, FIELDS[f].info, &value);
    if (result == GPDF_ERR_CORRUPT && !doc->strict) {
      result = GPDF_OK;
      continue;
    }
    if (result != GPDF_OK) {
      break;
    }
    /* `/Trapped` is a name (14.3.3), and some write a string. */
    if (f == GPDF_INFO_TRAPPED &&
        gpdf_object_name(value, &bytes, &length) == GPDF_OK) {
      result = keep(doc, (const char *)bytes, length, &made.values[f]);
      continue;
    }
    if (gpdf_object_type(value) != GPDF_OBJECT_STRING) {
      continue;
    }
    result = gpdf_doc_text(doc, value, &text, &length);
    if (result == GPDF_OK && FIELDS[f].date &&
        gpdf_date_from_pdf(text, length, &date)) {
      gpdf_date_to_xmp(&date, written);
      result = keep(doc, written, strlen(written), &made.values[f]);
    } else if (result == GPDF_OK) {
      made.values[f] = text;
    }
  }
  if (result == GPDF_OK) {
    *out = made;
  }
  return result;
}

/* ---- The XMP ----------------------------------------------------------- */

static GPDF_Result from_xml(GMARK_XML_Status status) {
  switch (status) {
  case GMARK_XML_OK:
    return GPDF_OK;
  case GMARK_XML_E_OOM:
    return GPDF_ERR_OOM;
  case GMARK_XML_E_LIMIT_INPUT:
  case GMARK_XML_E_LIMIT_DEPTH:
  case GMARK_XML_E_LIMIT_ATTRIBUTES:
  case GMARK_XML_E_LIMIT_VALUE:
  case GMARK_XML_E_LIMIT_NAME:
  case GMARK_XML_E_LIMIT_NODES:
  case GMARK_XML_E_LIMIT_NAMESPACES:
  case GMARK_XML_E_LIMIT_OUTPUT:
    return GPDF_ERR_LIMIT;
  default:
    return GPDF_ERR_CORRUPT;
  }
}

static GPDF_Result from_tree(GMARK_Tree_Status status) {
  if (status == GMARK_TREE_OK) {
    return GPDF_OK;
  }
  return status == GMARK_TREE_E_OOM ? GPDF_ERR_OOM
      : status == GMARK_TREE_E_LIMIT ? GPDF_ERR_LIMIT
                                     : GPDF_ERR_INVALID;
}

static GPDF_Result parse(GPDF_Doc * doc, const void * data, size_t length,
    GMARK_Tree_Document ** out) {
  GMARK_XML_Parse_Options options = {0};
  GPDF_Result result;

  /* All zero is no document type definition and nothing external. */
  options.allocator = doc->allocator;
  result = from_xml(gmark_xml_parse(data, length, &options, out, NULL));
  if (result == GPDF_ERR_CORRUPT) {
    gpdf_diagnostics_add(doc->diagnostics, GPDF_DIAG_XMP, 0);
  }
  return result;
}

/* The document's XMP as a tree; NULL when it has none. */
static GPDF_Result load(GPDF_Doc * doc, GMARK_Tree_Document ** out) {
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * stream = NULL;
  GPDF_Decoded decoded = {0};
  GPDF_Result result = gpdf_doc_catalog(doc, &catalog);

  *out = NULL;
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, catalog, "Metadata", &stream);
  }
  if (result == GPDF_ERR_CORRUPT && !doc->strict) {
    return GPDF_OK;
  }
  if (result != GPDF_OK ||
      gpdf_object_type(stream) != GPDF_OBJECT_STREAM) {
    return result;
  }
  result = gpdf_doc_stream_decode(doc, stream, &decoded);
  if (result == GPDF_OK) {
    result = parse(doc, decoded.data, decoded.length, out);
  }
  gpdf_decoded_clear(&decoded, doc->allocator);
  return result;
}

static bool is_element(
    const GMARK_Tree_Node * node, const char * ns, const char * local) {
  const char * had = gmark_tree_element_local_name(node);
  const char * space = gmark_tree_element_namespace(node);
  return had && space && !strcmp(had, local) && !strcmp(space, ns);
}

/* The next `rdf:Description` of the resource itself after `node`, or from the
 * start for NULL. */
static GMARK_Tree_Node * description(
    const GMARK_Tree_Node * root, const GMARK_Tree_Node * node) {
  GMARK_Tree_Node * at =
      gmark_tree_node_next_in_order(root, node ? node : root, node != NULL);
  while (at) {
    const GMARK_Tree_Node * parent = gmark_tree_node_parent(at);
    if (is_element(at, RDF, "Description") && parent &&
        is_element(parent, RDF, "RDF")) {
      return at;
    }
    at = gmark_tree_node_next_in_order(root, at, false);
  }
  return NULL;
}

/* The element children of a node. */
static GMARK_Tree_Node * element_after(
    const GMARK_Tree_Node * parent, const GMARK_Tree_Node * after) {
  GMARK_Tree_Node * at = after ? gmark_tree_node_next_sibling(after)
                               : gmark_tree_node_first_child(parent);
  while (at && !gmark_tree_element_local_name(at)) {
    at = gmark_tree_node_next_sibling(at);
  }
  return at;
}

static GPDF_Result text_of(
    GPDF_Doc * doc, const GMARK_Tree_Node * node, const char ** out) {
  char * text = NULL;
  size_t length = 0;
  GPDF_Result result = from_tree(
      gmark_tree_node_text_content(node, doc->allocator, &text, &length));
  if (result == GPDF_OK) {
    result = keep(doc, text, strlen(text), out);
    gmark_tree_string_free(doc->allocator, text);
  }
  return result;
}

/* The items of a sequence joined, or the default of the alternatives. */
static GPDF_Result container_text(GPDF_Doc * doc,
    const GMARK_Tree_Node * container, bool alternatives, const char ** out) {
  GMARK_Tree_Node * item = NULL;
  GMARK_Tree_Node * first = NULL;
  const char * joined = NULL;
  GPDF_Result result = GPDF_OK;

  while (result == GPDF_OK &&
      (item = element_after(container, item)) != NULL) {
    GMARK_Tree_Attribute language;
    const char * text = NULL;
    if (!is_element(item, RDF, "li")) {
      continue;
    }
    if (alternatives) {
      if (!first) {
        first = item;
      }
      if (gmark_tree_element_get_attribute(item, XMLNS, "lang", &language) &&
          !strcmp(language.value, "x-default")) {
        first = item;
        break;
      }
      continue;
    }
    result = text_of(doc, item, &text);
    if (result == GPDF_OK && joined) {
      size_t a = strlen(joined);
      size_t b = strlen(text);
      char * made = gpdf_arena_alloc(doc->features->arena, a + b + 3);
      if (!made) {
        return GPDF_ERR_OOM;
      }
      memcpy(made, joined, a);
      memcpy(made + a, ", ", 2);
      memcpy(made + a + 2, text, b + 1);
      joined = made;
    } else if (result == GPDF_OK) {
      joined = text;
    }
  }
  if (result == GPDF_OK && alternatives && first) {
    result = text_of(doc, first, &joined);
  }
  if (result == GPDF_OK) {
    *out = joined;
  }
  return result;
}

/* A property written as an element. */
static GPDF_Result element_text(
    GPDF_Doc * doc, const GMARK_Tree_Node * property, const char ** out) {
  GMARK_Tree_Node * inner = element_after(property, NULL);
  if (inner &&
      (is_element(inner, RDF, "Alt") || is_element(inner, RDF, "Seq") ||
          is_element(inner, RDF, "Bag"))) {
    return container_text(doc, inner, is_element(inner, RDF, "Alt"), out);
  }
  return text_of(doc, property, out);
}

/* The first statement of a field, as an attribute or an element. */
static GPDF_Result property(GPDF_Doc * doc, const GMARK_Tree_Node * root,
    int f, const char ** out) {
  GMARK_Tree_Node * at = NULL;

  while ((at = description(root, at)) != NULL) {
    GMARK_Tree_Attribute attribute;
    GMARK_Tree_Node * child = NULL;
    if (gmark_tree_element_get_attribute(
            at, FIELDS[f].ns, FIELDS[f].local, &attribute)) {
      return keep(doc, attribute.value, strlen(attribute.value), out);
    }
    while ((child = element_after(at, child)) != NULL) {
      if (is_element(child, FIELDS[f].ns, FIELDS[f].local)) {
        return element_text(doc, child, out);
      }
    }
  }
  return GPDF_OK;
}

GPDF_Result gpdf_doc_xmp(GPDF_Doc * doc, GPDF_Metadata * out) {
  GPDF_Metadata made = {{0}};
  GMARK_Tree_Document * xml = NULL;
  GPDF_Result result;

  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  result = ready(doc);
  if (result == GPDF_OK) {
    result = load(doc, &xml);
  }
  for (int f = 0; result == GPDF_OK && xml && f < GPDF_INFO_FIELD_COUNT; f++) {
    result = property(
        doc, gmark_tree_document_root(xml), f, &made.values[f]);
  }
  gmark_tree_document_free(xml);
  if (result == GPDF_OK) {
    *out = made;
  }
  return result;
}

/* ---- Every property ---------------------------------------------------- */

/* Whether an attribute states a property, not something about the XML. */
static bool states_property(const GMARK_Tree_Attribute * a) {
  return a->ns && strcmp(a->ns, RDF) && strcmp(a->ns, XMLNS) &&
      strcmp(a->ns, GMARK_TREE_NS_XMLNS);
}

/* Whether an element holds fields: it has element children, is marked as a
 * resource, or states them as attributes. */
static bool is_structure(const GMARK_Tree_Node * node) {
  size_t count = gmark_tree_element_attribute_count(node);
  if (element_after(node, NULL)) {
    return true;
  }
  for (size_t i = 0; i < count; i++) {
    GMARK_Tree_Attribute a;
    if (gmark_tree_element_attribute_at(node, i, &a) == GMARK_TREE_OK &&
        (states_property(&a) ||
            (a.ns && !strcmp(a.ns, RDF) && !strcmp(a.local, "parseType")))) {
      return true;
    }
  }
  return false;
}

/* The text of an element, or the URI it names; NULL for a structure. */
static GPDF_Result value_of(
    GPDF_Doc * doc, const GMARK_Tree_Node * node, const char ** out) {
  GMARK_Tree_Attribute resource;
  *out = NULL;
  if (gmark_tree_element_get_attribute(node, RDF, "resource", &resource)) {
    return keep(doc, resource.value, strlen(resource.value), out);
  }
  return is_structure(node) ? GPDF_OK : text_of(doc, node, out);
}

static GPDF_Result add_property(GPDF_Doc * doc, const char * ns,
    const char * name, GPDF_XmpProperty made) {
  gpdf_Features * f = doc->features;
  GPDF_Result result = keep(doc, ns, strlen(ns), &made.ns);

  if (result == GPDF_OK) {
    result = keep(doc, name, strlen(name), &made.name);
  }
  if (result == GPDF_OK) {
    result = gpdf_grow(
        doc, &f->xmp, &f->xmp_capacity, f->xmp_count, sizeof *f->xmp);
  }
  if (result == GPDF_OK) {
    f->xmp[f->xmp_count++] = made;
  }
  return result;
}

/* Room for the items of a property, and their languages. */
static GPDF_Result items_for(
    GPDF_Doc * doc, size_t count, const char *** items) {
  *items = gpdf_arena_alloc(
      doc->features->arena, (count ? count : 1) * 2 * sizeof **items);
  if (!*items) {
    return GPDF_ERR_OOM;
  }
  memset((void *)*items, 0, (count ? count : 1) * 2 * sizeof **items);
  return GPDF_OK;
}

/* A property written as an element. */
static GPDF_Result element_property(
    GPDF_Doc * doc, const GMARK_Tree_Node * property) {
  const GMARK_Tree_Node * inner = element_after(property, NULL);
  GPDF_XmpProperty made = {0};
  const char ** items = NULL;
  GPDF_Result result = GPDF_OK;
  size_t count = 0;

  made.form = inner && is_element(inner, RDF, "Alt") ? GPDF_XMP_ALT
      : inner && is_element(inner, RDF, "Seq")       ? GPDF_XMP_SEQ
      : inner && is_element(inner, RDF, "Bag")       ? GPDF_XMP_BAG
                                                     : GPDF_XMP_TEXT;
  if (made.form == GPDF_XMP_TEXT) {
    const char * value = NULL;
    result = value_of(doc, property, &value);
    if (result == GPDF_OK && !value) {
      made.form = GPDF_XMP_STRUCT;
    } else if (result == GPDF_OK) {
      result = items_for(doc, 1, &items);
      if (result == GPDF_OK) {
        items[0] = value;
        made.item_count = 1;
        made.items = items;
        made.languages = items + 1;
      }
    }
  } else {
    GMARK_Tree_Node * item = NULL;
    size_t i = 0;
    while ((item = element_after(inner, item)) != NULL) {
      count += is_element(item, RDF, "li");
    }
    result = items_for(doc, count, &items);
    while (result == GPDF_OK && (item = element_after(inner, item)) != NULL) {
      GMARK_Tree_Attribute language;
      if (!is_element(item, RDF, "li")) {
        continue;
      }
      result = value_of(doc, item, &items[i]);
      if (result == GPDF_OK &&
          gmark_tree_element_get_attribute(item, XMLNS, "lang", &language)) {
        result = keep(
            doc, language.value, strlen(language.value), &items[count + i]);
      }
      i++;
    }
    made.item_count = count;
    made.items = items;
    made.languages = items ? items + (count ? count : 1) : NULL;
  }
  return result == GPDF_OK
      ? add_property(doc, gmark_tree_element_namespace(property),
            gmark_tree_element_local_name(property), made)
      : result;
}

static GPDF_Result properties(GPDF_Doc * doc, const GMARK_Tree_Node * root) {
  GMARK_Tree_Node * at = NULL;
  GPDF_Result result = GPDF_OK;

  while (result == GPDF_OK && (at = description(root, at)) != NULL) {
    size_t count = gmark_tree_element_attribute_count(at);
    GMARK_Tree_Node * child = NULL;
    for (size_t i = 0; result == GPDF_OK && i < count; i++) {
      GMARK_Tree_Attribute a;
      GPDF_XmpProperty made = {0};
      const char ** items = NULL;
      if (gmark_tree_element_attribute_at(at, i, &a) != GMARK_TREE_OK ||
          !states_property(&a)) {
        continue;
      }
      result = items_for(doc, 1, &items);
      if (result == GPDF_OK) {
        result = keep(doc, a.value, strlen(a.value), &items[0]);
      }
      if (result == GPDF_OK) {
        made.item_count = 1;
        made.items = items;
        made.languages = items + 1;
        result = add_property(doc, a.ns, a.local, made);
      }
    }
    while (result == GPDF_OK && (child = element_after(at, child)) != NULL) {
      if (gmark_tree_element_namespace(child)) {
        result = element_property(doc, child);
      }
    }
  }
  return result;
}

static GPDF_Result collect_properties(GPDF_Doc * doc) {
  GMARK_Tree_Document * xml = NULL;
  GPDF_Result result = ready(doc);

  if (result != GPDF_OK || doc->features->have_xmp) {
    return result;
  }
  doc->features->xmp_count = 0;
  result = load(doc, &xml);
  if (result == GPDF_OK && xml) {
    result = properties(doc, gmark_tree_document_root(xml));
  }
  gmark_tree_document_free(xml);
  if (result == GPDF_OK) {
    doc->features->have_xmp = true;
  }
  return result;
}

GPDF_Result gpdf_doc_xmp_property_count(GPDF_Doc * doc, size_t * out) {
  GPDF_Result result;
  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  result = collect_properties(doc);
  if (result == GPDF_OK) {
    *out = doc->features->xmp_count;
  }
  return result;
}

GPDF_Result gpdf_doc_xmp_property(
    GPDF_Doc * doc, size_t index, GPDF_XmpProperty * out) {
  GPDF_Result result;
  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  result = collect_properties(doc);
  if (result == GPDF_OK && index >= doc->features->xmp_count) {
    result = GPDF_ERR_INVALID;
  }
  if (result == GPDF_OK) {
    *out = doc->features->xmp[index];
  }
  return result;
}

/* A date of the information dictionary as precise as it is written there: XMP
 * has no form for an hour alone, so the text read of one says more. */
static GPDF_Result stated_date(
    GPDF_Doc * doc, const char * key, gpdf_Date * out, bool * read) {
  const GPDF_Object * info = NULL;
  const GPDF_Object * value = NULL;
  const char * text = NULL;
  size_t length = 0;
  GPDF_Result result = info_dictionary(doc, &info);

  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, info, key, &value);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_text(doc, value, &text, &length);
  }
  *read = result == GPDF_OK && gpdf_date_from_pdf(text, length, out);
  return result;
}

GPDF_Result gpdf_doc_metadata_compare(
    GPDF_Doc * doc, GPDF_MetadataComparison * out) {
  GPDF_MetadataComparison made = {0, 0, 0};
  GPDF_Metadata info;
  GPDF_Metadata xmp;
  GPDF_Result result;

  if (!out) {
    return GPDF_ERR_INVALID;
  }
  result = gpdf_doc_info(doc, &info);
  if (result == GPDF_OK) {
    result = gpdf_doc_xmp(doc, &xmp);
  }
  for (int f = 0; result == GPDF_OK && f < GPDF_INFO_FIELD_COUNT; f++) {
    const char * a = info.values[f];
    const char * b = xmp.values[f];
    gpdf_Date x;
    gpdf_Date y;
    bool same;

    if (!a || !b) {
      made.info_only |= a ? 1u << f : 0;
      made.xmp_only |= b ? 1u << f : 0;
      continue;
    }
    same = !strcmp(a, b);
    if (!same && FIELDS[f].date && gpdf_date_from_xmp(b, strlen(b), &y)) {
      bool read = false;
      result = stated_date(doc, FIELDS[f].info, &x, &read);
      same = read && gpdf_date_same(&x, &y);
    }
    made.differ |= same ? 0 : 1u << f;
  }
  if (result == GPDF_OK) {
    *out = made;
  }
  return result;
}

/* ---- Writing both ------------------------------------------------------ */

static const char EMPTY_PACKET[] =
    "<?xpacket begin=\"\xEF\xBB\xBF\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>\n"
    "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\">\n"
    " <rdf:RDF xmlns:rdf=\"" RDF "\">\n"
    "  <rdf:Description rdf:about=\"\"/>\n"
    " </rdf:RDF>\n"
    "</x:xmpmeta>\n"
    "<?xpacket end=\"w\"?>";

/* Take every statement of a field out of the tree. */
static GPDF_Result forget(GMARK_Tree_Node * root, int f) {
  GMARK_Tree_Node * at = NULL;
  while ((at = description(root, at)) != NULL) {
    GMARK_Tree_Node * child = element_after(at, NULL);
    (void)gmark_tree_element_remove_attribute(
        at, FIELDS[f].ns, FIELDS[f].local);
    while (child) {
      GMARK_Tree_Node * next = element_after(at, child);
      if (is_element(child, FIELDS[f].ns, FIELDS[f].local)) {
        GPDF_Result result = from_tree(gmark_tree_remove(child));
        if (result != GPDF_OK) {
          return result;
        }
      }
      child = next;
    }
  }
  return GPDF_OK;
}

static GPDF_Result append(GMARK_Tree_Document * xml, GMARK_Tree_Node * parent,
    const char * ns, const char * prefix, const char * local,
    GMARK_Tree_Node ** out) {
  GPDF_Result result = from_tree(
      gmark_tree_create_element(xml, ns, prefix, local, out));
  return result == GPDF_OK
      ? from_tree(gmark_tree_append_child(parent, *out))
      : result;
}

/* State a field on a description. */
static GPDF_Result state(GMARK_Tree_Document * xml, GMARK_Tree_Node * on,
    int f, const char * value) {
  GMARK_Tree_Node * holder = NULL;
  GMARK_Tree_Node * text = NULL;
  GPDF_Result result = append(
      xml, on, FIELDS[f].ns, FIELDS[f].prefix, FIELDS[f].local, &holder);

  if (result == GPDF_OK && FIELDS[f].shape != PLAIN) {
    result = append(xml, holder, RDF, "rdf",
        FIELDS[f].shape == ALTERNATIVE ? "Alt" : "Seq", &holder);
    if (result == GPDF_OK) {
      result = append(xml, holder, RDF, "rdf", "li", &holder);
    }
    if (result == GPDF_OK && FIELDS[f].shape == ALTERNATIVE) {
      result = from_tree(gmark_tree_element_set_attribute(
          holder, XMLNS, "xml", "lang", "x-default", 9));
    }
  }
  if (result == GPDF_OK) {
    result = from_tree(
        gmark_tree_create_text(xml, value, strlen(value), &text));
  }
  return result == GPDF_OK
      ? from_tree(gmark_tree_append_child(holder, text))
      : result;
}

/* The packet with the fields changed, as bytes of the document's allocator
 * (released with gmark_xml_write_buffer_free()). */
static GPDF_Result rewritten(GPDF_Doc * doc, const GPDF_Metadata * values,
    uint32_t fields, GMARK_Tree_Document ** xml, char ** out, size_t * length) {
  GMARK_XML_Write_Options options = gmark_xml_write_options_default();
  GMARK_Tree_Node * root;
  GMARK_Tree_Node * on;
  GPDF_Result result = load(doc, xml);

  if (result == GPDF_OK && *xml &&
      !description(gmark_tree_document_root(*xml), NULL)) {
    gmark_tree_document_free(*xml);
    *xml = NULL;
  }
  /* One that cannot be read is replaced: it says nothing to keep. */
  if (result == GPDF_ERR_CORRUPT) {
    result = GPDF_OK;
  }
  if (result == GPDF_OK && !*xml) {
    result = parse(doc, EMPTY_PACKET, sizeof EMPTY_PACKET - 1, xml);
  }
  if (result != GPDF_OK) {
    return result;
  }
  root = gmark_tree_document_root(*xml);
  on = description(root, NULL);
  for (int f = 0; result == GPDF_OK && f < GPDF_INFO_FIELD_COUNT; f++) {
    if (!(fields & 1u << f)) {
      continue;
    }
    result = forget(root, f);
    if (result == GPDF_OK && values->values[f]) {
      result = state(*xml, on, f, values->values[f]);
    }
  }
  if (result != GPDF_OK) {
    return result;
  }
  options.allocator = doc->allocator;
  options.declare_namespaces = true;
  options.xml_declaration = GMARK_XML_DECLARATION_NEVER;
  return from_xml(
      gmark_xml_write_buffer(*xml, &options, out, length, NULL));
}

/* What a caller gives, checked and copied into `arena`, since a change forgets
 * what gpdf_doc_info() gave. */
static GPDF_Result accept(GPDF_Arena * arena, const GPDF_Metadata * values,
    uint32_t fields, GPDF_Metadata * out) {
  for (int f = 0; f < GPDF_INFO_FIELD_COUNT; f++) {
    const char * value = fields & 1u << f ? values->values[f] : NULL;
    gpdf_Date date;
    char * kept;

    out->values[f] = NULL;
    if (!value) {
      continue;
    }
    if (FIELDS[f].date && !gpdf_date_from_xmp(value, strlen(value), &date)) {
      return GPDF_ERR_INVALID;
    }
    if (f == GPDF_INFO_TRAPPED && strcmp(value, "True") &&
        strcmp(value, "False") && strcmp(value, "Unknown")) {
      return GPDF_ERR_INVALID;
    }
    /* XML 1.0 has no control characters but tab and the ends of lines. */
    for (const char * c = value; *c; c++) {
      if ((unsigned char)*c < 0x20 && *c != '\t' && *c != '\n' && *c != '\r') {
        return GPDF_ERR_INVALID;
      }
    }
    kept = gpdf_arena_alloc(arena, strlen(value) + 1);
    if (!kept) {
      return GPDF_ERR_OOM;
    }
    memcpy(kept, value, strlen(value) + 1);
    out->values[f] = kept;
  }
  return GPDF_OK;
}

/* A field as the information dictionary writes it. */
static GPDF_Result info_value(GPDF_Doc * doc, GPDF_Arena * arena, int f,
    const char * value, const GPDF_Object ** out) {
  char written[GPDF_DATE_BYTES];
  gpdf_Date date;

  if (f == GPDF_INFO_TRAPPED) {
    return gpdf_object_new_name(arena, value, strlen(value), out);
  }
  if (FIELDS[f].date) {
    (void)gpdf_date_from_xmp(value, strlen(value), &date);
    gpdf_date_to_pdf(&date, written);
    value = written;
  }
  return gpdf_text_object(doc, arena, value, strlen(value), out);
}

/* Make `packet` the catalog's metadata stream, left unfiltered for those that
 * do not read PDF. */
static GPDF_Result store_packet(GPDF_Doc * doc, GPDF_Arena * arena,
    const char * packet, size_t length) {
  const GPDF_Object * made = NULL;
  const GPDF_Object * stream = NULL;
  const GPDF_Object * reference = NULL;
  GPDF_Ref metadata = {0, 0};
  const GPDF_Object * parts[4];
  GPDF_Result result = gpdf_object_new_name(arena, "Type", 4, &parts[0]);
  if (result == GPDF_OK) {
    result = gpdf_object_new_name(arena, "Metadata", 8, &parts[1]);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_name(arena, "Subtype", 7, &parts[2]);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_name(arena, "XML", 3, &parts[3]);
  }
  if (result == GPDF_OK) {
    const GPDF_Object * names[2] = {parts[0], parts[2]};
    const GPDF_Object * of[2] = {parts[1], parts[3]};
    result = gpdf_object_new_dictionary(arena, names, of, 2, &made);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_stream(arena, made, packet, length, &stream);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_add(doc, stream, &metadata);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_reference(arena, metadata, &reference);
  }
  if (result == GPDF_OK) {
    static const char * const KEY[1] = {"Metadata"};
    result = gpdf_doc_edit_catalog(doc, arena, KEY, &reference, 1);
  }
  return result;
}

GPDF_Result gpdf_doc_set_metadata(
    GPDF_Doc * doc, const GPDF_Metadata * values, uint32_t fields) {
  GPDF_Metadata wanted;
  GPDF_Arena * arena = NULL;
  GMARK_Tree_Document * xml = NULL;
  char * packet = NULL;
  size_t length = 0;
  const char * keys[GPDF_INFO_FIELD_COUNT];
  const GPDF_Object * items[GPDF_INFO_FIELD_COUNT];
  const GPDF_Object * info = NULL;
  const GPDF_Object * made = NULL;
  GPDF_Ref ref = {0, 0};
  size_t count = 0;
  GPDF_Result result;

  if (!doc || !values || !fields || fields > ALL_FIELDS) {
    return GPDF_ERR_INVALID;
  }
  result = ready(doc);
  if (result == GPDF_OK) {
    result = gpdf_arena_create(doc->allocator, &arena);
  }
  if (result == GPDF_OK) {
    result = accept(arena, values, fields, &wanted);
  }
  /* Everything is made before anything is changed. */
  for (int f = 0; result == GPDF_OK && f < GPDF_INFO_FIELD_COUNT; f++) {
    if (!(fields & 1u << f)) {
      continue;
    }
    keys[count] = FIELDS[f].info;
    items[count] = NULL;
    if (wanted.values[f]) {
      result = info_value(doc, arena, f, wanted.values[f], &items[count]);
    }
    count++;
  }
  if (result == GPDF_OK) {
    result = rewritten(doc, &wanted, fields, &xml, &packet, &length);
  }
  if (result == GPDF_OK) {
    result = info_dictionary(doc, &info);
  }
  if (result == GPDF_OK) {
    result = gpdf_dictionary_with(
        doc, arena, info, keys, items, count, &made);
  }
  if (result == GPDF_OK) {
    const GPDF_Object * had = gpdf_dictionary_find(doc->trailer, "Info");
    if (had && gpdf_object_reference(had, &ref) == GPDF_OK &&
        gpdf_object_type(info) == GPDF_OBJECT_DICTIONARY) {
      result = gpdf_doc_set(doc, ref, made);
    } else {
      result = gpdf_doc_add(doc, made, &ref);
      if (result == GPDF_OK) {
        result = gpdf_doc_set_info(doc, &ref);
      }
    }
  }
  if (result == GPDF_OK) {
    result = store_packet(doc, arena, packet, length);
  }
  if (packet) {
    GMARK_XML_Write_Options options = gmark_xml_write_options_default();
    options.allocator = doc->allocator;
    gmark_xml_write_buffer_free(xml, &options, packet);
  }
  gmark_tree_document_free(xml);
  gpdf_arena_destroy(arena);
  return result;
}

/* ---- The PDF/A and PDF/UA identifications ------------------------------ */

#define PDFAID "http://www.aiim.org/pdfa/ns/id/"
#define PDFUAID "http://www.aiim.org/pdfua/ns/id/"
#define PDFAEXTENSION "http://www.aiim.org/pdfa/ns/extension/"
#define PDFASCHEMA "http://www.aiim.org/pdfa/ns/schema#"
#define PDFAPROPERTY "http://www.aiim.org/pdfa/ns/property#"

/* State one plain property of the identification, in place of any. */
static GPDF_Result identify(GMARK_Tree_Document * xml, GMARK_Tree_Node * root,
    const char * ns, const char * prefix, const char * local,
    const char * value) {
  GMARK_Tree_Node * at = NULL;
  GMARK_Tree_Node * holder = NULL;
  GMARK_Tree_Node * text = NULL;
  while ((at = description(root, at)) != NULL) {
    GMARK_Tree_Node * child = element_after(at, NULL);
    (void)gmark_tree_element_remove_attribute(at, ns, local);
    while (child) {
      GMARK_Tree_Node * next = element_after(at, child);
      if (is_element(child, ns, local)) {
        GPDF_Result result = from_tree(gmark_tree_remove(child));
        if (result != GPDF_OK) {
          return result;
        }
      }
      child = next;
    }
  }
  if (!value) {
    return GPDF_OK;
  }
  GPDF_Result result =
      append(xml, description(root, NULL), ns, prefix, local, &holder);
  if (result == GPDF_OK) {
    result = from_tree(
        gmark_tree_create_text(xml, value, strlen(value), &text));
  }
  return result == GPDF_OK
      ? from_tree(gmark_tree_append_child(holder, text))
      : result;
}

/* The start of an element's text, at most `size - 1` bytes of it. */
static GPDF_Result says(const GPDF_Allocator * allocator,
    const GMARK_Tree_Node * node, char * out, size_t size) {
  char * text = NULL;
  size_t length = 0;
  const GPDF_Result result = from_tree(
      gmark_tree_node_text_content(node, allocator, &text, &length));
  out[0] = 0;
  if (result == GPDF_OK) {
    snprintf(out, size, "%s", text);
    gmark_tree_string_free(allocator, text);
  }
  return result;
}

/* What a plain property says, as an element or an attribute; "" if none. */
static GPDF_Result plain(const GPDF_Allocator * allocator,
    const GMARK_Tree_Node * root, const char * ns, const char * local,
    char * out, size_t size) {
  GMARK_Tree_Node * at = NULL;
  out[0] = 0;
  while ((at = description(root, at)) != NULL) {
    GMARK_Tree_Attribute attribute;
    if (gmark_tree_element_get_attribute(at, ns, local, &attribute)) {
      snprintf(out, size, "%s", attribute.value);
      return GPDF_OK;
    }
    for (GMARK_Tree_Node * child = element_after(at, NULL); child;
        child = element_after(at, child)) {
      if (!is_element(child, ns, local)) {
        continue;
      }
      return says(allocator, child, out, size);
    }
  }
  return GPDF_OK;
}

/* A field of a structure, in text. */
static GPDF_Result field_of(GMARK_Tree_Document * xml, GMARK_Tree_Node * in,
    const char * ns, const char * prefix, const char * local,
    const char * value) {
  GMARK_Tree_Node * holder = NULL;
  GMARK_Tree_Node * text = NULL;
  GPDF_Result result = append(xml, in, ns, prefix, local, &holder);
  if (result == GPDF_OK) {
    result = from_tree(
        gmark_tree_create_text(xml, value, strlen(value), &text));
  }
  return result == GPDF_OK
      ? from_tree(gmark_tree_append_child(holder, text))
      : result;
}

/* A structure as an item of a list. */
static GPDF_Result item_of(GMARK_Tree_Document * xml, GMARK_Tree_Node * list,
    GMARK_Tree_Node ** out) {
  GPDF_Result result = append(xml, list, RDF, "rdf", "li", out);
  return result == GPDF_OK
      ? from_tree(gmark_tree_element_set_attribute(
            *out, RDF, "rdf", "parseType", "Resource", 8))
      : result;
}

/* PDF/A-1 to -3 take a property of a schema they do not know only if the
 * metadata describes it, and they do not know PDF/UA's: describe it where the
 * packet claims both. */
static GPDF_Result describe_pdfua(const GPDF_Allocator * allocator,
    GMARK_Tree_Document * xml, GMARK_Tree_Node * root) {
  char archive[4];
  char universal[4];
  GPDF_Result result =
      plain(allocator, root, PDFAID, "part", archive, sizeof archive);
  if (result == GPDF_OK) {
    result =
        plain(allocator, root, PDFUAID, "part", universal, sizeof universal);
  }
  if (result != GPDF_OK || !universal[0] ||
      (strcmp(archive, "1") && strcmp(archive, "2") &&
          strcmp(archive, "3"))) {
    return result;
  }
  GMARK_Tree_Node * bag = NULL;
  GMARK_Tree_Node * at = NULL;
  while (!bag && (at = description(root, at)) != NULL) {
    for (GMARK_Tree_Node * child = element_after(at, NULL); !bag && child;
        child = element_after(at, child)) {
      if (is_element(child, PDFAEXTENSION, "schemas")) {
        bag = element_after(child, NULL);
      }
    }
  }
  for (GMARK_Tree_Node * li = bag ? element_after(bag, NULL) : NULL; li;
      li = element_after(bag, li)) {
    for (GMARK_Tree_Node * f = element_after(li, NULL); f;
        f = element_after(li, f)) {
      if (is_element(f, PDFASCHEMA, "namespaceURI")) {
        char space[sizeof PDFUAID + 1];
        result = says(allocator, f, space, sizeof space);
        if (result != GPDF_OK || !strcmp(space, PDFUAID)) {
          return result;
        }
      }
    }
  }
  if (!bag) {
    GMARK_Tree_Node * holder = NULL;
    result = append(xml, description(root, NULL), PDFAEXTENSION,
        "pdfaExtension", "schemas", &holder);
    if (result == GPDF_OK) {
      result = append(xml, holder, RDF, "rdf", "Bag", &bag);
    }
  }
  GMARK_Tree_Node * schema = NULL;
  GMARK_Tree_Node * properties = NULL;
  GMARK_Tree_Node * property = NULL;
  if (result == GPDF_OK) {
    result = item_of(xml, bag, &schema);
  }
  if (result == GPDF_OK) {
    result = field_of(xml, schema, PDFASCHEMA, "pdfaSchema", "schema",
        "PDF/UA identification schema");
  }
  if (result == GPDF_OK) {
    result = field_of(
        xml, schema, PDFASCHEMA, "pdfaSchema", "namespaceURI", PDFUAID);
  }
  if (result == GPDF_OK) {
    result = field_of(
        xml, schema, PDFASCHEMA, "pdfaSchema", "prefix", "pdfuaid");
  }
  if (result == GPDF_OK) {
    result = append(
        xml, schema, PDFASCHEMA, "pdfaSchema", "property", &properties);
  }
  if (result == GPDF_OK) {
    result = append(xml, properties, RDF, "rdf", "Seq", &properties);
  }
  if (result == GPDF_OK) {
    result = item_of(xml, properties, &property);
  }
  static const char * const fields[4][2] = {{"name", "part"},
      {"valueType", "Integer"}, {"category", "internal"},
      {"description", "The part of ISO 14289 the document follows"}};
  for (int i = 0; result == GPDF_OK && i < 4; i++) {
    result = field_of(xml, property, PDFAPROPERTY, "pdfaProperty",
        fields[i][0], fields[i][1]);
  }
  return result;
}

/* Put each of `count` properties of one schema into the metadata. */
static GPDF_Result claim(GPDF_Doc * doc, const char * ns, const char * prefix,
    const char * const * locals, const char * const * values, size_t count) {
  GPDF_Metadata none = {{0}};
  GPDF_Arena * arena = NULL;
  GMARK_Tree_Document * xml = NULL;
  char * packet = NULL;
  size_t length = 0;
  GPDF_Result result = ready(doc);
  if (result == GPDF_OK) {
    result = gpdf_arena_create(doc->allocator, &arena);
  }
  if (result == GPDF_OK) {
    /* The packet as it is, or an empty one. */
    result = rewritten(doc, &none, 0, &xml, &packet, &length);
  }
  if (packet) {
    GMARK_XML_Write_Options options = gmark_xml_write_options_default();
    options.allocator = doc->allocator;
    gmark_xml_write_buffer_free(xml, &options, packet);
    packet = NULL;
  }
  if (result == GPDF_OK) {
    GMARK_Tree_Node * root = gmark_tree_document_root(xml);
    for (size_t i = 0; result == GPDF_OK && i < count; i++) {
      result = identify(xml, root, ns, prefix, locals[i], values[i]);
    }
    if (result == GPDF_OK) {
      result = describe_pdfua(doc->allocator, xml, root);
    }
  }
  GMARK_XML_Write_Options options = gmark_xml_write_options_default();
  options.allocator = doc->allocator;
  options.declare_namespaces = true;
  options.xml_declaration = GMARK_XML_DECLARATION_NEVER;
  if (result == GPDF_OK) {
    result = from_xml(
        gmark_xml_write_buffer(xml, &options, &packet, &length, NULL));
  }
  if (result == GPDF_OK) {
    result = store_packet(doc, arena, packet, length);
  }
  if (packet) {
    gmark_xml_write_buffer_free(xml, &options, packet);
  }
  gmark_tree_document_free(xml);
  gpdf_arena_destroy(arena);
  return result;
}

GPDF_Result gpdf_doc_set_pdfa(GPDF_Doc * doc, int part, char conformance) {
  const bool early = part >= 1 && part <= 3 &&
      (conformance == 'A' || conformance == 'B' ||
          (conformance == 'U' && part > 1));
  const bool fourth = part == 4 &&
      (!conformance || conformance == 'E' || conformance == 'F');
  if (!doc || (!early && !fourth)) {
    return GPDF_ERR_INVALID;
  }
  const char number[2] = {(char)('0' + part), 0};
  const char level[2] = {conformance, 0};
  /* Part 4 states the year of its revision, and a conformance only for its
   * levels e and f; the other parts have no such year. */
  const char * const locals[] = {"part", "conformance", "rev"};
  const char * const values[] = {
      number, conformance ? level : NULL, fourth ? "2020" : NULL};
  return claim(doc, PDFAID, "pdfaid", locals, values, 3);
}

GPDF_Result gpdf_doc_set_pdfua(GPDF_Doc * doc, int part) {
  if (!doc || (part != 1 && part != 2)) {
    return GPDF_ERR_INVALID;
  }
  /* Part 2 states the year of its revision; part 1 has none. */
  const char * const locals[] = {"part", "rev"};
  const char * const values[] = {
      part == 2 ? "2" : "1", part == 2 ? "2024" : NULL};
  return claim(doc, PDFUAID, "pdfuaid", locals, values, 2);
}

/* ---- Viewer preferences ------------------------------------------------ */

/* A name entry of a dictionary; NULL where it is none. */
static GPDF_Result name_entry(GPDF_Doc * doc, const GPDF_Object * dictionary,
    const char * key, const char ** out) {
  const GPDF_Object * value = NULL;
  const uint8_t * bytes = NULL;
  size_t length = 0;
  GPDF_Result result = gpdf_doc_entry_of(doc, dictionary, key, &value);

  *out = NULL;
  if (result == GPDF_OK &&
      gpdf_object_name(value, &bytes, &length) == GPDF_OK) {
    result = keep(doc, (const char *)bytes, length, out);
  }
  return result;
}

GPDF_Result gpdf_doc_viewer_preferences(
    GPDF_Doc * doc, GPDF_ViewerPreferences * out) {
  static const struct {
    const char * key;
    uint32_t flag;
  } FLAGS[] = {{"HideToolbar", GPDF_VIEW_HIDE_TOOLBAR},
      {"HideMenubar", GPDF_VIEW_HIDE_MENUBAR},
      {"HideWindowUI", GPDF_VIEW_HIDE_WINDOW_UI},
      {"FitWindow", GPDF_VIEW_FIT_WINDOW},
      {"CenterWindow", GPDF_VIEW_CENTER_WINDOW},
      {"DisplayDocTitle", GPDF_VIEW_DISPLAY_TITLE},
      {"PickTrayByPDFSize", GPDF_VIEW_PICK_TRAY}};
  GPDF_ViewerPreferences made = {0};
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * preferences = NULL;
  const GPDF_Object * value = NULL;
  int64_t copies = 0;
  GPDF_Result result;

  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  result = ready(doc);
  if (result == GPDF_OK) {
    result = gpdf_doc_catalog(doc, &catalog);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(
        doc, catalog, "ViewerPreferences", &preferences);
  }
  if (result == GPDF_OK) {
    result = name_entry(doc, catalog, "PageLayout", &made.page_layout);
  }
  if (result == GPDF_OK) {
    result = name_entry(doc, catalog, "PageMode", &made.page_mode);
  }
  for (size_t i = 0;
      result == GPDF_OK && i < sizeof FLAGS / sizeof *FLAGS; i++) {
    bool set = false;
    result = gpdf_doc_entry_of(doc, preferences, FLAGS[i].key, &value);
    if (result == GPDF_OK &&
        gpdf_object_boolean(value, &set) == GPDF_OK && set) {
      made.flags |= FLAGS[i].flag;
    }
  }
  if (result == GPDF_OK) {
    result = name_entry(doc, preferences, "NonFullScreenPageMode",
        &made.non_full_screen_mode);
  }
  if (result == GPDF_OK) {
    result = name_entry(doc, preferences, "Direction", &made.direction);
  }
  if (result == GPDF_OK) {
    result = name_entry(doc, preferences, "PrintScaling", &made.print_scaling);
  }
  if (result == GPDF_OK) {
    result = name_entry(doc, preferences, "Duplex", &made.duplex);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, preferences, "NumCopies", &value);
  }
  if (result == GPDF_OK &&
      gpdf_object_integer(value, &copies) == GPDF_OK && copies > 0 &&
      copies <= UINT32_MAX) {
    made.copies = (uint32_t)copies;
  }
  if (result == GPDF_OK) {
    *out = made;
  }
  return result;
}
