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
 * PDF/A-2's and PDF/A-3's rules about metadata (6.6): every metadata stream an object
 * reached from the trailer names is read as XMP, and its properties are held
 * to the predefined schemas and to the schemas the packet, or the catalog's,
 * describes.  What is accepted was established from veraPDF's verdicts.
 */

#include "pdfa_internal.h"
#include "date.h"
#include <ghoti.io/pdf/metadata.h>
#include "../object/internal.h"
#include <ghoti.io/markup/xml/xml_parse.h>
#include <ghoti.io/pdf/filter.h>
#include <ghoti.io/pdf/object.h>
#include <string.h>

#define RDF "http://www.w3.org/1999/02/22-rdf-syntax-ns#"
#define XMLNS "http://www.w3.org/XML/1998/namespace"
#define PDFAID "http://www.aiim.org/pdfa/ns/id/"
#define EXTENSION "http://www.aiim.org/pdfa/ns/extension/"
#define SCHEMA "http://www.aiim.org/pdfa/ns/schema#"
#define PROPERTY "http://www.aiim.org/pdfa/ns/property#"
#define TYPE "http://www.aiim.org/pdfa/ns/type#"
#define FIELD "http://www.aiim.org/pdfa/ns/field#"
#define OLD_DC "http://purl.org/dc/1.1/"
#define DC "http://purl.org/dc/elements/1.1/"
#define XAP "http://ns.adobe.com/xap/1.0/"
#define PDF "http://ns.adobe.com/pdf/1.3/"

/* Deeper than this and a packet or a type is not followed. */
#define MOST_NESTING 64

/* Names are searched for one by one, so a packet with more of them than this
 * in one place is too large to judge. */
#define MOST_NAMES 4096

/* ---- What a packet says ------------------------------------------------ */

typedef enum { SIMPLE, STRUCT, BAG, SEQ, ALT } Kind;

typedef struct Value Value;

/* A property of the packet, or a field of a structure. */
typedef struct Named {
  struct Named * next;
  const char * ns;
  const char * local;
  const char * prefix; /* As written, "" for none. */
  Value * value;
} Named;

struct Value {
  Kind kind;
  bool lang;         /* It has a language of its own. */
  bool named;        /* That language is not `x-default`. */
  const char * text; /* Of a simple value. */
  Named * fields;    /* Of a structure; or the items of an array. */
  Named * last;
  size_t count;
};

/* Reading one packet. */
typedef struct {
  GPDF_Arena * arena;
  const GPDF_Allocator * allocator;
  GPDF_Result result; /* Out of memory, or a limit. */
  bool bad;           /* It is not XMP. */
  bool large;         /* It is too large to judge. */
} Reader;

static void * room(Reader * r, size_t size) {
  void * made = gpdf_arena_alloc(r->arena, size);
  if (!made) {
    r->result = GPDF_ERR_OOM;
    return NULL;
  }
  memset(made, 0, size);
  return made;
}

static const char * copy(Reader * r, const char * text, size_t length) {
  char * made = room(r, length + 1);
  if (made && length) {
    memcpy(made, text, length);
  }
  return made ? made : "";
}

static Value * value(Reader * r, Kind kind) {
  Value * made = room(r, sizeof *made);
  if (made) {
    made->kind = kind;
    made->text = "";
  }
  return made;
}

/* Add to a structure, where a name may be said once, or to an array. */
static void append(Reader * r, Value * to, const char * ns, const char * local,
    const char * prefix, Value * what) {
  if (!to || !what) {
    return;
  }
  if (ns && !strcmp(ns, OLD_DC)) {
    ns = DC;
  }
  if (to->kind == STRUCT) {
    if (to->count == MOST_NAMES) {
      r->large = true;
      return;
    }
    for (const Named * had = to->fields; had; had = had->next) {
      if (!strcmp(had->local, local) && !strcmp(had->ns, ns)) {
        r->bad = true;
        return;
      }
    }
  }
  Named * named = room(r, sizeof *named);
  if (!named) {
    return;
  }
  if (ns) {
    named->ns = copy(r, ns, strlen(ns));
    named->local = copy(r, local, strlen(local));
    named->prefix = prefix ? copy(r, prefix, strlen(prefix)) : "";
  }
  named->value = what;
  if (to->last) {
    to->last->next = named;
  }
  else {
    to->fields = named;
  }
  to->last = named;
  to->count++;
}

static bool is(const GMARK_Tree_Node * node, const char * ns,
    const char * local) {
  const char * had = gmark_tree_element_local_name(node);
  const char * space = gmark_tree_element_namespace(node);
  return had && space && !strcmp(had, local) && !strcmp(space, ns);
}

static bool blank(const GMARK_Tree_Node * node) {
  size_t length = 0;
  const char * data = gmark_tree_node_data(node, &length);
  for (size_t i = 0; data && i < length; i++) {
    if (!strchr(" \t\r\n", data[i])) {
      return false;
    }
  }
  return true;
}

/* The one kind of child besides comments: elements, counted, and whether
 * there is text that is not space. */
static size_t children(const GMARK_Tree_Node * node,
    const GMARK_Tree_Node ** first, bool * text) {
  size_t count = 0;
  *first = NULL;
  *text = false;
  for (const GMARK_Tree_Node * at = gmark_tree_node_first_child(node); at;
      at = gmark_tree_node_next_sibling(at)) {
    const GMARK_Tree_Kind kind = gmark_tree_node_kind(at);
    if (kind == GMARK_TREE_KIND_ELEMENT) {
      if (!count++) {
        *first = at;
      }
    }
    else if (kind == GMARK_TREE_KIND_TEXT && !blank(at)) {
      *text = true;
    }
  }
  return count;
}

/* What the attributes of an element say. */
typedef struct {
  const char * resource; /* rdf:resource, or NULL. */
  bool parse_resource;   /* rdf:parseType="Resource". */
  bool lang;             /* xml:lang. */
  bool named;            /* An xml:lang other than x-default. */
  size_t properties;     /* Attributes of other namespaces. */
} Attributes;

/* Read them, adding the properties among them to `into`.  `rdf:value` is one
 * of those. */
static Attributes attributes(Reader * r, const GMARK_Tree_Node * node,
    Value * into) {
  Attributes out = {NULL, false, false, false, 0};
  const size_t count = gmark_tree_element_attribute_count(node);
  for (size_t i = 0; i < count && !r->bad; i++) {
    GMARK_Tree_Attribute a;
    if (gmark_tree_element_attribute_at(node, i, &a) != GMARK_TREE_OK) {
      continue;
    }
    if (a.ns && !strcmp(a.ns, GMARK_TREE_NS_XMLNS)) {
      continue;
    }
    if (a.ns && !strcmp(a.ns, XMLNS)) {
      if (!strcmp(a.local, "lang")) {
        out.lang = true;
        out.named = strcmp(a.value, "x-default") != 0;
      }
    }
    else if (a.ns && !strcmp(a.ns, RDF) && strcmp(a.local, "value")) {
      if (!strcmp(a.local, "resource")) {
        out.resource = a.value;
      }
      else if (!strcmp(a.local, "parseType")) {
        out.parse_resource = !strcmp(a.value, "Resource");
        r->bad = r->bad || !out.parse_resource;
      }
      else if (strcmp(a.local, "datatype") && strcmp(a.local, "about")) {
        r->bad = true;
      }
    }
    else if (!a.ns) {
      r->bad = true;
    }
    else {
      out.properties++;
      Value * made = value(r, SIMPLE);
      if (made) {
        made->text = copy(r, a.value, a.value_length);
      }
      append(r, into, a.ns, a.local, a.prefix, made);
    }
  }
  return out;
}

static Value * property_value(
    Reader * r, const GMARK_Tree_Node * node, int depth);

/* The element children of a structure. */
static void fields_of(
    Reader * r, const GMARK_Tree_Node * node, Value * into, int depth) {
  const GMARK_Tree_Node * first = NULL;
  bool text = false;
  (void)children(node, &first, &text);
  r->bad = r->bad || text;
  for (const GMARK_Tree_Node * at = first; at && !r->bad;
      at = gmark_tree_node_next_sibling(at)) {
    if (gmark_tree_node_kind(at) != GMARK_TREE_KIND_ELEMENT) {
      continue;
    }
    const char * ns = gmark_tree_element_namespace(at);
    if (!ns || is(at, RDF, "li") || is(at, RDF, "Description")) {
      r->bad = true;
      return;
    }
    append(r, into, ns, gmark_tree_element_local_name(at),
        gmark_tree_element_prefix(at), property_value(r, at, depth + 1));
  }
}

/* A structure with an `rdf:value` is that value; the rest qualifies it. */
static Value * unqualified(Value * made) {
  for (const Named * f = made ? made->fields : NULL; f; f = f->next) {
    if (!strcmp(f->local, "value") && !strcmp(f->ns, RDF)) {
      f->value->lang = f->value->lang || made->lang;
      return f->value;
    }
  }
  return made;
}

static Value * property_value(
    Reader * r, const GMARK_Tree_Node * node, int depth) {
  if (depth > MOST_NESTING) {
    r->bad = true;
    return NULL;
  }
  const GMARK_Tree_Node * first = NULL;
  bool text = false;
  const size_t elements = children(node, &first, &text);
  Value * fields = value(r, STRUCT);
  if (!fields) {
    return NULL;
  }
  const Attributes a = attributes(r, node, fields);
  fields->lang = a.lang;
  Value * made = NULL;
  if (a.parse_resource) {
    r->bad = r->bad || a.properties || a.resource;
    fields_of(r, node, fields, depth);
    made = unqualified(fields);
  }
  else if (a.resource) {
    r->bad = r->bad || elements || text;
    made = value(r, SIMPLE);
    if (made) {
      made->text = copy(r, a.resource, strlen(a.resource));
    }
  }
  else if (a.properties) {
    r->bad = r->bad || elements || text;
    made = unqualified(fields);
  }
  else if (elements) {
    r->bad = r->bad || elements > 1 || text;
    const Kind kind = is(first, RDF, "Bag") ? BAG
        : is(first, RDF, "Seq")             ? SEQ
        : is(first, RDF, "Alt")             ? ALT
                                            : STRUCT;
    if (kind == STRUCT) {
      Value * inner = value(r, STRUCT);
      if (inner && !r->bad) {
        (void)attributes(r, first, inner);
        fields_of(r, first, inner, depth + 1);
        inner->lang = a.lang;
      }
      made = unqualified(inner);
    }
    else {
      made = value(r, kind);
      const GMARK_Tree_Node * item = NULL;
      bool loose = false;
      (void)children(first, &item, &loose);
      r->bad = r->bad || loose;
      for (; made && item && !r->bad;
          item = gmark_tree_node_next_sibling(item)) {
        if (gmark_tree_node_kind(item) != GMARK_TREE_KIND_ELEMENT) {
          continue;
        }
        Value * one = property_value(r, item, depth + 1);
        append(r, made, NULL, NULL, NULL, one);
      }
    }
  }
  else {
    made = value(r, SIMPLE);
    char * content = NULL;
    size_t length = 0;
    const GMARK_Tree_Status status =
        gmark_tree_node_text_content(node, r->allocator, &content, &length);
    if (status != GMARK_TREE_OK) {
      r->result = status == GMARK_TREE_E_OOM ? GPDF_ERR_OOM : GPDF_ERR_LIMIT;
      return NULL;
    }
    if (made) {
      made->text = copy(r, content, length);
    }
    gmark_tree_string_free(r->allocator, content);
  }
  if (made) {
    made->lang = made->lang || a.lang;
    made->named = made->named || a.named;
  }
  return made;
}

/* The first `rdf:RDF` of the tree, or NULL. */
static const GMARK_Tree_Node * rdf_of(const GMARK_Tree_Node * root) {
  const GMARK_Tree_Node * at = gmark_tree_node_first_child(root);
  while (at && !is(at, RDF, "RDF")) {
    at = gmark_tree_node_next_in_order(
        root, at, false);
  }
  return at;
}

/* Every property of the descriptions under `rdf:RDF`. */
static Value * packet_of(Reader * r, const GMARK_Tree_Node * rdf) {
  /* Neither sections of raw text nor instructions belong in the data. */
  for (GMARK_Tree_Node * at = gmark_tree_node_first_child(rdf); at;
      at = gmark_tree_node_next_in_order(rdf, at, false)) {
    const GMARK_Tree_Kind kind = gmark_tree_node_kind(at);
    if (kind == GMARK_TREE_KIND_CDATA ||
        kind == GMARK_TREE_KIND_PROCESSING_INSTRUCTION) {
      r->bad = true;
      return NULL;
    }
  }
  Value * all = value(r, STRUCT);
  const GMARK_Tree_Node * first = NULL;
  bool text = false;
  const char * about = NULL;
  (void)children(rdf, &first, &text);
  r->bad = r->bad || text;
  for (const GMARK_Tree_Node * at = first; all && at && !r->bad;
      at = gmark_tree_node_next_sibling(at)) {
    if (gmark_tree_node_kind(at) != GMARK_TREE_KIND_ELEMENT) {
      continue;
    }
    if (!is(at, RDF, "Description")) {
      r->bad = true;
      break;
    }
    /* The attributes and the elements state properties alike; `about` names
     * what is described, and there is one such thing. */
    const size_t count = gmark_tree_element_attribute_count(at);
    for (size_t i = 0; i < count && !r->bad; i++) {
      GMARK_Tree_Attribute a;
      if (gmark_tree_element_attribute_at(at, i, &a) != GMARK_TREE_OK) {
        continue;
      }
      if ((!a.ns || !strcmp(a.ns, RDF)) && !strcmp(a.local, "about")) {
        if (a.value_length && about && strcmp(about, a.value)) {
          r->bad = true;
        }
        else if (a.value_length) {
          about = a.value;
        }
      }
      else if (a.ns && strcmp(a.ns, XMLNS) &&
          strcmp(a.ns, GMARK_TREE_NS_XMLNS)) {
        Value * made = value(r, SIMPLE);
        if (made) {
          made->text = copy(r, a.value, a.value_length);
        }
        append(r, all, a.ns, a.local, a.prefix, made);
      }
      else if (!a.ns) {
        r->bad = true;
      }
    }
    const GMARK_Tree_Node * property = NULL;
    (void)children(at, &property, &text);
    r->bad = r->bad || text;
    for (; property && !r->bad;
        property = gmark_tree_node_next_sibling(property)) {
      if (gmark_tree_node_kind(property) != GMARK_TREE_KIND_ELEMENT) {
        continue;
      }
      const char * ns = gmark_tree_element_namespace(property);
      if (!ns || is(property, RDF, "li") || is(property, RDF, "value") ||
          is(property, RDF, "Description")) {
        r->bad = true;
        break;
      }
      append(r, all, ns, gmark_tree_element_local_name(property),
          gmark_tree_element_prefix(property), property_value(r, property, 1));
    }
  }
  return all;
}

static const Named * field(
    const Value * of, const char * ns, const char * local) {
  for (const Named * f = of && of->kind == STRUCT ? of->fields : NULL; f;
      f = f->next) {
    if (!strcmp(f->local, local) && !strcmp(f->ns, ns)) {
      return f;
    }
  }
  return NULL;
}

/* ---- Value types ------------------------------------------------------- */

/* A type a schema description defines. */
typedef struct Custom {
  const struct Custom * next;
  const char * name; /* In lower case, without surrounding space. */
  const char * ns;
  const Value * fields; /* The `field` array, or NULL. */
} Custom;

/* A type named by a text: the arrays around it, and what is in them. */
typedef enum {
  T_NONE, /* No such type. */
  T_ANY,
  T_TEXT,
  T_BOOLEAN,
  T_INTEGER,
  T_REAL,
  T_DATE,
  T_MIME,
  T_GPS,
  T_LANG,
  T_STRUCT,
  T_CUSTOM
} Base;

typedef struct {
  Kind wraps[8];
  size_t depth;
  Base base;
  size_t structure;      /* Of STRUCTS. */
  const Custom * custom; /* For T_CUSTOM. */
} Type;

typedef struct {
  const char * name;
  const char * type;
} Member;

#define DIMENSIONS_NS "http://ns.adobe.com/xap/1.0/sType/Dimensions#"
#define THUMBNAIL_NS "http://ns.adobe.com/xap/1.0/g/img/"
#define EVENT_NS "http://ns.adobe.com/xap/1.0/sType/ResourceEvent#"
#define REF_NS "http://ns.adobe.com/xap/1.0/sType/ResourceRef#"
#define VERSION_NS "http://ns.adobe.com/xap/1.0/sType/Version#"
#define JOB_NS "http://ns.adobe.com/xap/1.0/sType/Job#"
#define FONT_NS "http://ns.adobe.com/xap/1.0/sType/Font#"
#define COLORANT_NS "http://ns.adobe.com/xap/1.0/g/"
#define DM_NS "http://ns.adobe.com/xmp/1.0/DynamicMedia/"
#define EXIF_NS "http://ns.adobe.com/exif/1.0/"

static const Member DIMENSIONS[] = {
    {"w", "real"}, {"h", "real"}, {"unit", "text"}, {0, 0}};
static const Member THUMBNAIL[] = {{"height", "integer"},
    {"width", "integer"}, {"format", "text"}, {"image", "text"}, {0, 0}};
static const Member EVENT[] = {{"action", "text"}, {"instanceID", "text"},
    {"parameters", "text"}, {"softwareAgent", "text"}, {"when", "date"},
    {0, 0}};
static const Member REF[] = {{"instanceID", "text"}, {"documentID", "text"},
    {"versionID", "text"}, {"renditionClass", "text"},
    {"renditionParams", "text"}, {"manager", "text"},
    {"managerVariant", "text"}, {"manageTo", "text"}, {"manageUI", "text"},
    {0, 0}};
static const Member VERSION[] = {{"comments", "text"},
    {"event", "resourceevent"}, {"modifyDate", "date"}, {"modifier", "text"},
    {"version", "text"}, {0, 0}};
static const Member JOB[] = {
    {"name", "text"}, {"id", "text"}, {"url", "text"}, {0, 0}};
static const Member FONT[] = {{"fontName", "text"}, {"fontFamily", "text"},
    {"fontFace", "text"}, {"fontType", "text"}, {"versionString", "text"},
    {"composite", "boolean"}, {"fontFileName", "text"},
    {"childFontFiles", "seq text"}, {0, 0}};
static const Member COLORANT[] = {{"swatchName", "text"}, {"mode", "text"},
    {"type", "text"}, {"cyan", "real"}, {"magenta", "real"},
    {"yellow", "real"}, {"black", "real"}, {"red", "integer"},
    {"green", "integer"}, {"blue", "integer"}, {"L", "real"},
    {"A", "integer"}, {"B", "integer"}, {0, 0}};
static const Member MARKER[] = {{"startTime", "*"}, {"duration", "*"},
    {"comment", "text"}, {"name", "text"}, {"location", "text"},
    {"target", "text"}, {"type", "text"}, {0, 0}};
static const Member MEDIA[] = {{"path", "text"}, {"track", "text"},
    {"startTime", "time"}, {"duration", "time"}, {"managed", "boolean"},
    {"webStatement", "text"}, {0, 0}};
static const Member PROJECT[] = {{"type", "text"}, {"path", "text"}, {0, 0}};
static const Member BEAT[] = {{"useFileBeatsMarker", "boolean"},
    {"riseInDecibel", "real"}, {"riseInTimeDuration", "time"}, {0, 0}};
static const Member RESAMPLE[] = {{"quality", "text"}, {0, 0}};
static const Member SCALE[] = {{"quality", "text"}, {"frameSize", "real"},
    {"frameOverlappingPercentage", "real"}, {0, 0}};
static const Member TIME[] = {
    {"value", "integer"}, {"scale", "text"}, {0, 0}};
static const Member TIMECODE[] = {
    {"timeValue", "text"}, {"timeFormat", "text"}, {0, 0}};
static const Member FLASH[] = {{"Fired", "boolean"}, {"Return", "text"},
    {"Mode", "text"}, {"Function", "boolean"}, {"RedEyeMode", "boolean"},
    {0, 0}};
static const Member OECF[] = {{"Columns", "integer"}, {"Rows", "integer"},
    {"Names", "seq text"}, {"Values", "seq text"}, {0, 0}};
static const Member CFA[] = {{"Columns", "integer"}, {"Rows", "integer"},
    {"Values", "seq integer"}, {0, 0}};
static const Member SETTINGS[] = {{"Columns", "integer"}, {"Rows", "integer"},
    {"Settings", "seq text"}, {0, 0}};

static const struct {
  const char * name;
  const char * ns;
  const Member * members;
} STRUCTS[] = {{"dimensions", DIMENSIONS_NS, DIMENSIONS},
    {"thumbnail", THUMBNAIL_NS, THUMBNAIL},
    {"resourceevent", EVENT_NS, EVENT}, {"resourceref", REF_NS, REF},
    {"version", VERSION_NS, VERSION}, {"job", JOB_NS, JOB},
    {"font", FONT_NS, FONT}, {"colorant", COLORANT_NS, COLORANT},
    {"marker", DM_NS, MARKER}, {"media", DM_NS, MEDIA},
    {"projectlink", DM_NS, PROJECT}, {"beatsplicestretch", DM_NS, BEAT},
    {"resamplestretch", DM_NS, RESAMPLE}, {"timescalestretch", DM_NS, SCALE},
    {"time", DM_NS, TIME}, {"timecode", DM_NS, TIMECODE},
    {"flash", EXIF_NS, FLASH}, {"oecf/sfr", EXIF_NS, OECF},
    {"cfapattern", EXIF_NS, CFA}, {"devicesettings", EXIF_NS, SETTINGS}};

static const struct {
  const char * name;
  Base base;
} SIMPLES[] = {{"text", T_TEXT}, {"propername", T_TEXT},
    {"agentname", T_TEXT}, {"uri", T_TEXT}, {"url", T_TEXT},
    {"renditionclass", T_TEXT}, {"locale", T_TEXT}, {"rational", T_TEXT},
    {"xpath", T_TEXT}, {"boolean", T_BOOLEAN}, {"integer", T_INTEGER},
    {"real", T_REAL}, {"date", T_DATE}, {"mimetype", T_MIME},
    {"gpscoordinate", T_GPS}, {"lang alt", T_LANG}};

/* A type's name in lower case without the space around it, in `out`; false
 * when it is too long to be one. */
static bool fold(const char * name, char out[128]) {
  while (*name && strchr(" \t\r\n", *name)) {
    name++;
  }
  size_t n = strlen(name);
  while (n && strchr(" \t\r\n", name[n - 1])) {
    n--;
  }
  if (n >= 128) {
    return false;
  }
  for (size_t i = 0; i < n; i++) {
    out[i] = name[i] >= 'A' && name[i] <= 'Z' ? (char)(name[i] + 32)
                                             : name[i];
  }
  out[n] = 0;
  return true;
}

static bool starts(const char * text, const char * prefix) {
  return !strncmp(text, prefix, strlen(prefix));
}

/* What a type's name means, among the types `custom` defines and the
 * predefined ones.  `T_ANY` is written "*". */
static Type type_of(const char * name, const Custom * custom) {
  Type out = {{SIMPLE}, 0, T_NONE, 0, NULL};
  char folded[128];
  if (!fold(name, folded)) {
    return out;
  }
  const char * at = folded;
  for (;;) {
    const Kind wrap = starts(at, "bag") ? BAG
        : starts(at, "seq")             ? SEQ
        : starts(at, "alt")             ? ALT
                                        : SIMPLE;
    if (wrap != SIMPLE && (at[3] == ' ' || !at[3])) {
      if (out.depth == sizeof out.wraps / sizeof out.wraps[0]) {
        return out;
      }
      out.wraps[out.depth++] = wrap;
      at += 3;
      if (!*at) {
        out.base = T_TEXT;
        return out;
      }
      at++;
      continue;
    }
    /* "Closed Choice of X", in the ways it is written, is X. */
    const char * choice = starts(at, "closed ") ? at + 7
        : starts(at, "open ")                   ? at + 5
                                                : at;
    if (starts(choice, "choice") && (choice[6] == ' ' || !choice[6])) {
      at = choice + 6;
      if (!*at) {
        out.base = T_TEXT;
        return out;
      }
      at += starts(at, " of ") ? 4 : 1;
      continue;
    }
    break;
  }
  if (!*at) {
    out.base = T_TEXT;
    return out;
  }
  if (!strcmp(at, "*")) {
    out.base = T_ANY;
    return out;
  }
  for (size_t i = 0; i < sizeof SIMPLES / sizeof SIMPLES[0]; i++) {
    if (!strcmp(at, SIMPLES[i].name)) {
      out.base = SIMPLES[i].base;
      return out;
    }
  }
  for (const Custom * c = custom; c; c = c->next) {
    if (!strcmp(at, c->name)) {
      out.base = T_CUSTOM;
      out.custom = c;
      return out;
    }
  }
  for (size_t i = 0; i < sizeof STRUCTS / sizeof STRUCTS[0]; i++) {
    if (!strcmp(at, STRUCTS[i].name)) {
      out.base = T_STRUCT;
      out.structure = i;
      return out;
    }
  }
  return out;
}

static size_t digits(const char ** at) {
  const char * from = *at;
  while (**at >= '0' && **at <= '9') {
    (*at)++;
  }
  return (size_t)(*at - from);
}

static bool is_integer(const char * s) {
  s += *s == '+' || *s == '-';
  return digits(&s) && !*s;
}

static bool is_real(const char * s) {
  s += *s == '+' || *s == '-';
  size_t n = digits(&s);
  if (*s == '.') {
    s++;
    n += digits(&s);
  }
  return n && !*s;
}

/* Looser than ISO 8601: numbers of any length in its places, or nothing. */
static bool is_date(const char * s) {
  if (!*s) {
    return true;
  }
  s += *s == '-';
  if (!digits(&s)) {
    return false;
  }
  int parts = 1;
  while (parts < 3 && *s == '-') {
    s++;
    if (!digits(&s)) {
      return false;
    }
    parts++;
  }
  if (parts < 3 || *s != 'T') {
    return !*s;
  }
  s++;
  if (!digits(&s)) {
    return false;
  }
  for (int i = 0; i < 2 && *s == ':'; i++) {
    s++;
    if (!digits(&s)) {
      return false;
    }
    if (i == 1 && *s == '.') {
      s++;
      if (!digits(&s)) {
        return false;
      }
    }
  }
  if (*s == 'Z') {
    s++;
  }
  else if (*s == '+' || *s == '-') {
    s++;
    if (!digits(&s)) {
      return false;
    }
    if (*s == ':') {
      s++;
      if (!digits(&s)) {
        return false;
      }
    }
  }
  return !*s;
}

static size_t token(const char ** at) {
  const char * from = *at;
  for (;; (*at)++) {
    const char c = **at;
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '+' ||
            c == '.')) {
      return (size_t)(*at - from);
    }
  }
}

static bool is_mime(const char * s) {
  if (!token(&s) || *s++ != '/') {
    return false;
  }
  return token(&s) && !*s;
}

/* "DDD,MM,SSk" or "DDD,MM.mmk". */
static bool is_gps(const char * s) {
  const size_t degrees = digits(&s);
  if (!degrees || degrees > 3 || *s++ != ',') {
    return false;
  }
  const size_t minutes = digits(&s);
  if (!minutes || minutes > 2 || (*s != ',' && *s != '.')) {
    return false;
  }
  const bool seconds = *s++ == ',';
  const size_t rest = digits(&s);
  if (!rest || (seconds && rest > 2)) {
    return false;
  }
  return *s && strchr("NSEW", *s) && !s[1];
}

static bool fits(const Value * v, const char * name, const Custom * custom,
    int depth);

static bool fits_type(const Value * v, const Type * type, size_t wrap,
    const Custom * custom, int depth) {
  if (!v || depth > MOST_NESTING) {
    return false;
  }
  if (wrap < type->depth) {
    if (v->kind != type->wraps[wrap]) {
      return false;
    }
    for (const Named * item = v->fields; item; item = item->next) {
      if (!fits_type(item->value, type, wrap + 1, custom, depth + 1)) {
        return false;
      }
    }
    return true;
  }
  switch (type->base) {
  case T_ANY:
    return true;
  case T_TEXT:
    return v->kind == SIMPLE;
  case T_BOOLEAN:
    return v->kind == SIMPLE &&
        (!strcmp(v->text, "True") || !strcmp(v->text, "False"));
  case T_INTEGER:
    return v->kind == SIMPLE && is_integer(v->text);
  case T_REAL:
    return v->kind == SIMPLE && is_real(v->text);
  case T_DATE:
    return v->kind == SIMPLE && is_date(v->text);
  case T_MIME:
    return v->kind == SIMPLE && is_mime(v->text);
  case T_GPS:
    return v->kind == SIMPLE && is_gps(v->text);
  case T_LANG: {
    bool lang = !v->count;
    for (const Named * item = v->fields; v->kind == ALT && item;
        item = item->next) {
      lang = lang || item->value->lang;
    }
    return v->kind == ALT && lang;
  }
  case T_STRUCT:
    if (v->kind != STRUCT) {
      return false;
    }
    for (const Named * f = v->fields; f; f = f->next) {
      const Member * m = STRUCTS[type->structure].members;
      while (m->name && strcmp(m->name, f->local)) {
        m++;
      }
      if (!m->name || strcmp(f->ns, STRUCTS[type->structure].ns) ||
          !fits(f->value, m->type, NULL, depth + 1)) {
        return false;
      }
    }
    return true;
  case T_CUSTOM: {
    /* A type with no fields is a text by another name. */
    const Value * fields = type->custom->fields;
    if (!fields || !fields->count) {
      return v->kind == SIMPLE;
    }
    if (v->kind != STRUCT) {
      return false;
    }
    for (const Named * f = v->fields; f; f = f->next) {
      const char * wanted = NULL;
      for (const Named * d = fields->fields; d; d = d->next) {
        const Named * name = field(d->value, FIELD, "name");
        const Named * of = field(d->value, FIELD, "valueType");
        if (name && of && name->value->kind == SIMPLE &&
            of->value->kind == SIMPLE &&
            !strcmp(name->value->text, f->local)) {
          wanted = of->value->text; /* The last to say so holds. */
        }
      }
      if (!wanted || strcmp(f->ns, type->custom->ns) ||
          !fits(f->value, wanted, custom, depth + 1)) {
        return false;
      }
    }
    return true;
  }
  case T_NONE:
    break;
  }
  return false;
}

static bool fits(const Value * v, const char * name, const Custom * custom,
    int depth) {
  const Type type = type_of(name, custom);
  return fits_type(v, &type, 0, custom, depth);
}

/* ---- Extension schemas ------------------------------------------------- */

/* A property a schema description defines. */
typedef struct Definition {
  struct Definition * next;
  const char * ns;
  const char * name;
  const char * type; /* NULL: of any value. */
  const Custom * custom;
} Definition;

/* A described schema and its value types.  Those of the catalog's packet serve
 * the descriptions of the same schema in other packets. */
typedef struct Schema {
  struct Schema * next; /* Ahead of earlier ones, which it replaces. */
  const char * ns;
  const Value * of; /* The description. */
  const Custom * custom;
} Schema;

/* One packet being checked. */
typedef struct {
  GPDF_CheckReport * report;
  GPDF_Ref at;
  Reader * reader;
  Definition * definitions; /* The first that fits a name holds. */
  Schema * schemas;
  const Schema * main; /* The catalog's, for the other packets. */
  bool first;          /* The part is 1. */
} Packet;

static void found(Packet * p, const char * clause, int test) {
  if (!gpdf_pdfa_found(p->report, clause, test, p->at, GPDF_NO_PAGE)) {
    p->reader->result = GPDF_ERR_OOM;
  }
}

/* A field of a description: simple, and with the prefix required of it. */
static const char * stated(const Value * of, const char * ns,
    const char * local, const char * prefix) {
  const Named * f = field(of, ns, local);
  return f && f->value->kind == SIMPLE && !strcmp(f->prefix, prefix)
      ? f->value->text
      : NULL;
}

/* The same, for its value whatever the prefix. */
static const char * said(const Value * of, const char * ns,
    const char * local) {
  const Named * f = field(of, ns, local);
  return f && f->value->kind == SIMPLE ? f->value->text : NULL;
}

/* The items of an array field, which is absent or a sequence with the prefix
 * required (6.6.2.3.3 test `test`). */
static const Named * listed(Packet * p, const Value * of, const char * ns,
    const char * local, const char * prefix, int test) {
  const Named * f = field(of, ns, local);
  if (!f) {
    return NULL;
  }
  if (f->value->kind != SEQ || strcmp(f->prefix, prefix)) {
    found(p, "6.6.2.3.3", test);
  }
  return f->value->kind >= BAG ? f->value->fields : NULL;
}

/* A description has the fields its table names and no others. */
static void only(Packet * p, const Value * of, const char * ns,
    const char * const * names) {
  for (const Named * f = of && of->kind == STRUCT ? of->fields : NULL; f;
      f = f->next) {
    const char * const * name = names;
    while (*name && strcmp(*name, f->local)) {
      name++;
    }
    if (!*name || strcmp(f->ns, ns)) {
      found(p, "6.6.2.3.2", 1);
    }
  }
}

/* Whether a type is one the 2004 specification does not have. */
static bool later_type(const Type * type) {
  static const char * const later[] = {"font", "colorant", "marker", "media",
      "projectlink", "beatsplicestretch", "resamplestretch",
      "timescalestretch", "time", "timecode"};
  for (size_t i = 0; type->base == T_STRUCT &&
      i < sizeof later / sizeof later[0]; i++) {
    if (!strcmp(STRUCTS[type->structure].name, later[i])) {
      return true;
    }
  }
  return false;
}

static bool defined(const char * type, const Custom * custom, bool first) {
  if (!type || !strcmp(type, "*")) {
    return false;
  }
  const Type meant = type_of(type, custom);
  return meant.base != T_NONE && !(first && later_type(&meant));
}

/* The value types a schema description declares, ahead of `inherited`. */
static const Custom * value_types(
    Reader * r, const Value * schema, const Custom * inherited) {
  const Custom * custom = inherited;
  const Named * list = field(schema, SCHEMA, "valueType");

  for (const Named * t = list && list->value->kind >= BAG ? list->value->fields
                                                         : NULL;
      t; t = t->next) {
    const char * name = said(t->value, TYPE, "type");
    const char * ns = said(t->value, TYPE, "namespaceURI");
    char folded[128];
    if (!name || !ns || !fold(name, folded)) {
      continue;
    }
    Custom * made = room(r, sizeof *made);
    if (!made) {
      break;
    }
    made->name = copy(r, folded, strlen(folded));
    made->ns = ns;
    const Named * fields = field(t->value, TYPE, "field");
    made->fields =
        fields && fields->value->kind >= BAG ? fields->value : NULL;
    made->next = custom;
    custom = made;
  }
  return custom;
}

/* The fields of the value types a schema description declares. */
static void check_value_types(
    Packet * p, const Value * schema, const Custom * custom) {
  static const char * const FIELDS_OF_TYPE[] = {
      "type", "namespaceURI", "prefix", "description", "field", NULL};
  static const char * const FIELDS_OF_FIELD[] = {
      "name", "valueType", "description", NULL};
  static const char * const NEEDED[] = {
      "type", "namespaceURI", "prefix", "description"};

  for (const Named * t =
           listed(p, schema, SCHEMA, "valueType", "pdfaSchema", 6);
      t; t = t->next) {
    only(p, t->value, TYPE, FIELDS_OF_TYPE);
    for (int i = 0; i < 4; i++) {
      if (!stated(t->value, TYPE, NEEDED[i], "pdfaType")) {
        found(p, "6.6.2.3.3", 11 + i);
      }
    }
    for (const Named * d =
             listed(p, t->value, TYPE, "field", "pdfaType", 15);
        d; d = d->next) {
      only(p, d->value, FIELD, FIELDS_OF_FIELD);
      if (!stated(d->value, FIELD, "name", "pdfaField")) {
        found(p, "6.6.2.3.3", 16);
      }
      if (!defined(stated(d->value, FIELD, "valueType", "pdfaField"),
              custom, p->first)) {
        found(p, "6.6.2.3.3", 17);
      }
      if (!stated(d->value, FIELD, "description", "pdfaField")) {
        found(p, "6.6.2.3.3", 18);
      }
    }
  }
}

static const Schema * described(const Schema * s, const char * ns) {
  while (s && ns && strcmp(s->ns, ns)) {
    s = s->next;
  }
  return ns ? s : NULL;
}

/* Read the schema descriptions of a packet, adding what they define. */
static void extensions(Packet * p, const Value * all) {
  static const char * const FIELDS_OF_SCHEMA[] = {
      "namespaceURI", "prefix", "schema", "property", "valueType", NULL};
  static const char * const FIELDS_OF_PROPERTY[] = {
      "name", "valueType", "category", "description", NULL};
  const Named * schemas = field(all, EXTENSION, "schemas");

  if (!schemas) {
    return;
  }
  if (schemas->value->kind != BAG ||
      strcmp(schemas->prefix, "pdfaExtension")) {
    found(p, "6.6.2.3.3", 1);
  }
  if (schemas->value->kind < BAG) {
    return;
  }
  /* A property may be of a type its schema declares further on, and of two
   * descriptions of one schema the later one is the one meant; so the types
   * come first. */
  size_t kept = 0;
  for (const Named * s = schemas->value->fields; s; s = s->next) {
    const char * ns = said(s->value, SCHEMA, "namespaceURI");
    if (!ns) {
      continue;
    }
    if (kept++ == MOST_NAMES) {
      p->reader->large = true;
      return;
    }
    const Schema * before = described(p->main, ns);
    Schema * made = room(p->reader, sizeof *made);
    if (!made) {
      return;
    }
    made->ns = ns;
    made->of = s->value;
    made->custom =
        value_types(p->reader, s->value, before ? before->custom : NULL);
    made->next = p->schemas;
    p->schemas = made;
  }
  size_t count = 0;
  for (const Named * s = schemas->value->fields; s; s = s->next) {
    const Value * v = s->value;
    only(p, v, SCHEMA, FIELDS_OF_SCHEMA);
    if (!stated(v, SCHEMA, "schema", "pdfaSchema")) {
      found(p, "6.6.2.3.3", 2);
    }
    if (!stated(v, SCHEMA, "namespaceURI", "pdfaSchema")) {
      found(p, "6.6.2.3.3", 3);
    }
    if (!stated(v, SCHEMA, "prefix", "pdfaSchema")) {
      found(p, "6.6.2.3.3", 4);
    }
    const char * ns = said(v, SCHEMA, "namespaceURI");
    const Schema * types = described(p->schemas, ns);
    /* A schema without a namespace keeps no types. */
    const Custom * custom = types ? types->custom : NULL;
    check_value_types(p, v, custom);
    /* This schema's definitions go ahead of earlier ones, in its order. */
    Definition * mine = NULL;
    Definition ** end = &mine;
    for (const Named * e =
             listed(p, v, SCHEMA, "property", "pdfaSchema", 5);
        e; e = e->next) {
      const Value * d = e->value;
      only(p, d, PROPERTY, FIELDS_OF_PROPERTY);
      const char * type = stated(d, PROPERTY, "valueType", "pdfaProperty");
      const char * category = stated(d, PROPERTY, "category", "pdfaProperty");
      if (!stated(d, PROPERTY, "name", "pdfaProperty")) {
        found(p, "6.6.2.3.3", 7);
      }
      if (!defined(type, custom, p->first)) {
        found(p, "6.6.2.3.3", 8);
      }
      if (!category ||
          (strcmp(category, "external") && strcmp(category, "internal"))) {
        found(p, "6.6.2.3.3", 9);
      }
      if (!stated(d, PROPERTY, "description", "pdfaProperty")) {
        found(p, "6.6.2.3.3", 10);
      }
      const char * name = said(d, PROPERTY, "name");
      const Named * written = field(d, PROPERTY, "valueType");
      /* A later description of a schema replaces an earlier one. */
      if (!types || types->of != v || !name || !written ||
          (written->value->kind == SIMPLE &&
              !defined(written->value->text, custom, p->first))) {
        continue;
      }
      if (count++ == MOST_NAMES) {
        p->reader->large = true;
        return;
      }
      Definition * made = room(p->reader, sizeof *made);
      if (!made) {
        return;
      }
      made->ns = ns;
      made->name = name;
      made->type =
          written->value->kind == SIMPLE ? written->value->text : NULL;
      made->custom = custom;
      *end = made;
      end = &made->next;
    }
    *end = p->definitions;
    p->definitions = mine;
  }
}

/* ---- The properties ---------------------------------------------------- */

static const struct Predefined {
  const char * ns;
  const char * name;
  const char * type;
} PREDEFINED[] = {
#include "pdfa_xmp_schemas.inc"
};

static const Definition * defines(
    const Definition * d, const Named * property) {
  while (d &&
      (strcmp(d->name, property->local) || strcmp(d->ns, property->ns))) {
    d = d->next;
  }
  return d;
}

/* Hold each property to its schema: the packet's own description, then the
 * catalog's (`main`), then the predefined ones. */
/* Whether part 1's XMP, that of 2004, has a property that the later
 * predefined schemas hold. */
static bool of_2004(const char * ns, const char * name) {
  static const char * const later[] = {
      "http://ns.adobe.com/camera-raw-settings/1.0/",
      "http://ns.adobe.com/exif/1.0/aux/",
      "http://ns.adobe.com/xmp/1.0/DynamicMedia/"};
  for (size_t i = 0; i < sizeof later / sizeof later[0]; i++) {
    if (!strcmp(ns, later[i])) {
      return false;
    }
  }
  if (!strcmp(ns, PDFAID)) {
    return strcmp(name, "corr");
  }
  if (!strcmp(ns, XAP)) {
    return strcmp(name, "Label") && strcmp(name, "Rating");
  }
  return strcmp(ns, "http://ns.adobe.com/xap/1.0/t/pg/") ||
      (strcmp(name, "Colorants") && strcmp(name, "Fonts") &&
          strcmp(name, "PlateNames"));
}

/* A GPS coordinate as part 1 has it: degrees and minutes, then the seconds
 * or the minutes' hundredths, two digits each, and a direction. */
static bool gps_2004(const char * s) {
  size_t n = 0;
  while (s[n] >= '0' && s[n] <= '9') {
    n++;
  }
  if (!n || s[n] != ',') {
    return false;
  }
  s += n + 1;
  return s[0] >= '0' && s[0] <= '9' && s[1] >= '0' && s[1] <= '9' &&
      (s[2] == ',' || s[2] == '.') && s[3] >= '0' && s[3] <= '9' &&
      s[4] >= '0' && s[4] <= '9' && s[5] && strchr("NSEW", s[5]) && !s[6];
}

/* What part 1 says of a property where the later schemas say otherwise; false
 * where they agree and the common check decides. */
static bool differs_2004(Packet * p, const Named * property) {
  const Value * v = property->value;
  bool right;
  if (!strcmp(property->ns, "http://ns.adobe.com/photoshop/1.0/") &&
      !strcmp(property->local, "SupplementalCategories")) {
    right = v->kind == SIMPLE;
  }
  else if (strcmp(property->ns, "http://ns.adobe.com/exif/1.0/")) {
    return false;
  }
  else if (!strcmp(property->local, "GPSMeasureMode")) {
    right = v->kind == SIMPLE && is_integer(v->text);
  }
  else if (!strcmp(property->local, "MakerNote")) {
    right = v->kind == SIMPLE;
  }
  else if (!strcmp(property->local, "GPSLatitude") ||
      !strcmp(property->local, "GPSLongitude") ||
      !strcmp(property->local, "GPSDestLatitude") ||
      !strcmp(property->local, "GPSDestLongitude")) {
    right = v->kind == SIMPLE && gps_2004(v->text);
  }
  else {
    return false;
  }
  if (!right) {
    found(p, "6.6.2.3.1", 2);
  }
  return true;
}

static void check_properties(Packet * p, const Value * all,
    const Definition * main, bool first) {
  for (const Named * property = all->fields; property;
      property = property->next) {
    if (!strcmp(property->ns, EXTENSION) &&
        !strcmp(property->local, "schemas")) {
      continue;
    }
    const Definition * d = defines(p->definitions, property);
    if (!d) {
      d = defines(main, property);
    }
    if (d) {
      if (d->type && !fits(property->value, d->type, d->custom, 0)) {
        found(p, "6.6.2.3.1", 2);
      }
      continue;
    }
    if (first && differs_2004(p, property)) {
      continue;
    }
    size_t i = 0;
    const size_t count = sizeof PREDEFINED / sizeof PREDEFINED[0];
    while (i < count &&
        (strcmp(PREDEFINED[i].name, property->local) ||
            strcmp(PREDEFINED[i].ns, property->ns))) {
      i++;
    }
    if (i == count ||
        (first && !of_2004(property->ns, property->local))) {
      found(p, "6.6.2.3.1", 1);
      found(p, "6.6.2.3.1", 2);
    }
    else if (!fits(property->value, PREDEFINED[i].type, NULL, 0)) {
      found(p, "6.6.2.3.1", 2);
    }
  }
}

/* The identification's schema is there with any of its properties. */
static bool identifies(const Value * all) {
  const Named * any = all ? all->fields : NULL;
  while (any && strcmp(any->ns, PDFAID)) {
    any = any->next;
  }
  return any != NULL;
}

/* The identification of the catalog's metadata (6.6.4); `all` is NULL when
 * it could not be read. */
static void identification(
    Packet * p, const Value * all, GPDF_CheckLevel level) {
  const Named * part = field(all, PDFAID, "part");
  const Named * conformance = field(all, PDFAID, "conformance");
  if (!identifies(all)) {
    found(p, "6.6.4", 1);
    return;
  }
  /* The part is a number, so "02" is 2. */
  bool right = false;
  if (part && part->value->kind == SIMPLE && is_integer(part->value->text)) {
    const char * digit = part->value->text;
    digit += *digit == '+';
    while (*digit == '0') {
      digit++;
    }
    right = digit[0] == '0' + gpdf_pdfa_part(level) && !digit[1];
  }
  if (!right) {
    found(p, "6.6.4", 2);
  }
  /* A higher level claims this one too: A does U and B, U does B. */
  const char * claimed = conformance && conformance->value->kind == SIMPLE
      ? conformance->value->text
      : NULL;
  const char asked = gpdf_pdfa_conformance(level);
  const bool enough = claimed &&
      (!strcmp(claimed, "A") ||
          (asked != 'A' && gpdf_pdfa_part(level) > 1 &&
              !strcmp(claimed, "U")) ||
          (asked == 'B' && !strcmp(claimed, "B")));
  if (!enough) {
    found(p, "6.6.4", 3);
  }
  if (part && strcmp(part->prefix, "pdfaid")) {
    found(p, "6.6.4", 4);
  }
  if (conformance && strcmp(conformance->prefix, "pdfaid")) {
    found(p, "6.6.4", 5);
  }
  static const char * const later[] = {"amd", "corr"};
  for (int i = 0; i < 2; i++) {
    const Named * named = field(all, PDFAID, later[i]);
    if (named && strcmp(named->prefix, "pdfaid")) {
      found(p, "6.6.4", 6 + i);
    }
  }
}

static void own(Packet * p, int test) {
  if (!gpdf_pdfa_own(p->report, "6.7.3", test, p->at, GPDF_NO_PAGE)) {
    p->reader->result = GPDF_ERR_OOM;
  }
}

/* Part 4's identification (6.7.3): the part, the year of its revision, and a
 * conformance only for levels e and f. */
static void identification4(
    Packet * p, const Value * all, GPDF_CheckLevel level) {
  const Named * part = field(all, PDFAID, "part");
  const Named * rev = field(all, PDFAID, "rev");
  const Named * conformance = field(all, PDFAID, "conformance");
  if (!identifies(all)) {
    own(p, 1);
    return;
  }
  if (!part || part->value->kind != SIMPLE ||
      strcmp(part->value->text, "4")) {
    own(p, 2);
  }
  const char asked[2] = {gpdf_pdfa_conformance(level), 0};
  if (asked[0] ? !conformance || conformance->value->kind != SIMPLE ||
              strcmp(conformance->value->text, asked)
               : conformance != NULL) {
    own(p, 3);
  }
  if (part && strcmp(part->prefix, "pdfaid")) {
    own(p, 4);
  }
  if (!rev || rev->value->kind != SIMPLE || strcmp(rev->value->text, "2020")) {
    own(p, 5);
  }
  if (rev && strcmp(rev->prefix, "pdfaid")) {
    own(p, 6);
  }
}

/* Whether the packet's header has a pseudo-attribute named `name`. */
static bool header_has(const char * data, size_t length, const char * name) {
  const size_t n = strlen(name);
  size_t i = 0;
  while (i < length) {
    while (i < length && strchr(" \t\r\n", data[i])) {
      i++;
    }
    const size_t from = i;
    while (i < length && data[i] != '=' && !strchr(" \t\r\n", data[i])) {
      i++;
    }
    if (i - from == n && !memcmp(data + from, name, n)) {
      return true;
    }
    while (i < length && data[i] != '"' && data[i] != '\'') {
      i++;
    }
    if (i < length) {
      const char quote = data[i++];
      while (i < length && data[i] != quote) {
        i++;
      }
      i += i < length;
    }
  }
  return false;
}

static void header(Packet * p, const GMARK_Tree_Node * root) {
  for (const GMARK_Tree_Node * at = gmark_tree_node_first_child(root); at;
      at = gmark_tree_node_next_sibling(at)) {
    const char * target = gmark_tree_pi_target(at);
    if (!target || strcmp(target, "xpacket")) {
      continue;
    }
    size_t length = 0;
    const char * data = gmark_tree_node_data(at, &length);
    if (data && header_has(data, length, "bytes")) {
      found(p, "6.6.2.1", 2);
    }
    if (data && header_has(data, length, "encoding")) {
      found(p, "6.6.2.1", 3);
    }
  }
}

static bool from_limit(GMARK_XML_Status status) {
  switch (status) {
  case GMARK_XML_E_LIMIT_INPUT:
  case GMARK_XML_E_LIMIT_DEPTH:
  case GMARK_XML_E_LIMIT_ATTRIBUTES:
  case GMARK_XML_E_LIMIT_VALUE:
  case GMARK_XML_E_LIMIT_NAME:
  case GMARK_XML_E_LIMIT_NODES:
  case GMARK_XML_E_LIMIT_NAMESPACES:
  case GMARK_XML_E_LIMIT_OUTPUT:
    return true;
  default:
    return false;
  }
}

/* UTF-16 or UTF-32, told by a mark or by where the zeros of "<" are. */
static bool wide(const uint8_t * p, size_t n) {
  if (n < 4) {
    return false;
  }
  return (p[0] == 0xFE && p[1] == 0xFF) || (p[0] == 0xFF && p[1] == 0xFE) ||
      (!p[0] && (p[1] == '<' || !p[1])) || (p[0] == '<' && !p[1]);
}

/* ---- The streams ------------------------------------------------------- */

typedef struct {
  GPDF_Doc * doc;
  GPDF_CheckReport * report;
  GPDF_CheckLevel level;
  Reader reader;
  GPDF_Arena * main_arena; /* Holds what the catalog's packet defines. */
  const Definition * main;
  const Schema * main_schemas;
} Metadata;

/* The text a property gives as its value: a simple one's own, the default or
 * first of alternatives, or the only item of an ordered array. */
static const char * stated_text(const Named * property, Kind kind) {
  if (!property || property->value->kind != kind) {
    return NULL;
  }
  const Value * v = property->value;
  if (kind == SEQ && v->count != 1) {
    return NULL;
  }
  if (kind != SIMPLE) {
    const Named * item = v->fields;
    for (const Named * at = item; at; at = at->next) {
      if (at->value->lang && !at->value->named) {
        item = at;
        break;
      }
    }
    v = item ? item->value : NULL;
  }
  return v && v->kind == SIMPLE ? v->text : NULL;
}

/* Whether the information dictionary's date and the XMP's are one instant:
 * the one with its `D:`, the other a whole date or a time to the second. */
static bool same_instant(const GPDF_Object * written, const char * ours,
    const char * theirs) {
  const uint8_t * bytes = NULL;
  size_t length = 0;
  if (gpdf_object_string(written, &bytes, &length) != GPDF_OK ||
      (length && bytes[0] >= '0' && bytes[0] <= '9')) {
    return false;
  }
  char whole[GPDF_DATE_BYTES + 4];
  size_t n = strlen(theirs);
  if (n >= GPDF_DATE_BYTES) {
    return false;
  }
  memcpy(whole, theirs, n + 1);
  /* An offset may be written with its hours only. */
  if (n > 13 && (whole[n - 3] == '+' || whole[n - 3] == '-') &&
      whole[n - 6] != 'T') {
    memcpy(whole + n, ":00", 4);
    n += 3;
  }
  /* A fraction of a second that is not zero makes it another instant. */
  const char * dot = strchr(whole, '.');
  for (const char * at = dot ? dot + 1 : ""; *at >= '0' && *at <= '9'; at++) {
    if (*at != '0') {
      return false;
    }
  }
  gpdf_Date a, b;
  return gpdf_date_from_xmp(ours, strlen(ours), &a) &&
      gpdf_date_from_xmp(whole, n, &b) && (b.parts == 3 || b.parts >= 5) &&
      gpdf_date_instant(&a) == gpdf_date_instant(&b);
}

/* 6.7.3 of part 1: what the information dictionary says, the XMP says too. */
static void information(Packet * p, const Value * all, GPDF_Doc * doc) {
  static const struct {
    GPDF_InfoField field;
    const char * key;
    const char * ns;
    const char * name;
    Kind kind;
    int test;
  } pairs[] = {
      {GPDF_INFO_CREATED, "CreationDate", XAP, "CreateDate", SIMPLE, 1},
      {GPDF_INFO_TITLE, "Title", DC, "title", ALT, 2},
      {GPDF_INFO_AUTHOR, "Author", DC, "creator", SEQ, 3},
      {GPDF_INFO_SUBJECT, "Subject", DC, "description", ALT, 4},
      {GPDF_INFO_KEYWORDS, "Keywords", PDF, "Keywords", SIMPLE, 5},
      {GPDF_INFO_CREATOR, "Creator", XAP, "CreatorTool", SIMPLE, 6},
      {GPDF_INFO_PRODUCER, "Producer", PDF, "Producer", SIMPLE, 7},
      {GPDF_INFO_MODIFIED, "ModDate", XAP, "ModifyDate", SIMPLE, 8},
  };
  GPDF_Metadata info = {{0}};
  const GPDF_Object * dictionary = NULL;
  const GPDF_Object * written =
      gpdf_dictionary_find(gpdf_doc_trailer(doc), "Info");
  GPDF_Result result = gpdf_doc_info(doc, &info);
  if (result == GPDF_OK && written) {
    result = gpdf_doc_get(doc, written, &dictionary);
  }
  if (result == GPDF_ERR_OOM || result == GPDF_ERR_IO) {
    p->reader->result = result;
  }
  if (result != GPDF_OK) {
    return;
  }
  for (size_t i = 0; i < sizeof pairs / sizeof pairs[0]; i++) {
    const GPDF_Object * value =
        gpdf_dictionary_find(dictionary, pairs[i].key);
    if (value) {
      const GPDF_Object * reached = NULL;
      if (gpdf_doc_get(doc, value, &reached) != GPDF_OK) {
        continue;
      }
      value = reached;
    }
    if (!value || gpdf_object_type(value) == GPDF_OBJECT_NULL) {
      continue;
    }
    const char * ours = info.values[pairs[i].field];
    const char * theirs = stated_text(
        field(all, pairs[i].ns, pairs[i].name), pairs[i].kind);
    bool agree = ours && theirs && !strcmp(ours, theirs);
    if (ours && theirs && (pairs[i].test == 1 || pairs[i].test == 8)) {
      agree = same_instant(value, ours, theirs);
    }
    if (!agree &&
        !gpdf_pdfa_own(
            p->report, "6.7.3", pairs[i].test, p->at, GPDF_NO_PAGE)) {
      p->reader->result = GPDF_ERR_OOM;
    }
  }
}

/* Check one metadata stream; `catalog` for the document's own. */
static void check_stream(Metadata * m, const GPDF_Object * stream,
    GPDF_Ref at, bool catalog) {
  Reader * r = &m->reader;
  Packet p = {m->report, at, r, NULL, NULL, m->main_schemas,
      gpdf_pdfa_part(m->level) == 1};
  GPDF_Decoded decoded;
  memset(&decoded, 0, sizeof decoded);
  const GPDF_Result read = gpdf_doc_stream_decode(m->doc, stream, &decoded);
  if (read == GPDF_ERR_OOM || read == GPDF_ERR_IO) {
    r->result = read;
  }
  else if (read == GPDF_OK || read == GPDF_ERR_CORRUPT) {
    GMARK_Tree_Document * xml = NULL;
    GMARK_XML_Parse_Options options = {0};
    options.allocator = r->allocator;
    GMARK_XML_Status status = GMARK_XML_E_SYNTAX;
    if (read == GPDF_OK) {
      status = gmark_xml_parse(
          decoded.data, decoded.length, &options, &xml, NULL);
    }
    r->bad = false;
    r->large = false;
    const Value * all = NULL;
    const GMARK_Tree_Node * rdf = NULL;
    if (status == GMARK_XML_E_OOM) {
      r->result = GPDF_ERR_OOM;
    }
    else if (status == GMARK_XML_OK) {
      const GMARK_Tree_Node * root = gmark_tree_document_root(xml);
      rdf = rdf_of(root);
      header(&p, root);
      /* XMP has no document type declaration. */
      r->bad = gmark_tree_document_doctype(xml) != NULL;
      all = rdf && !r->bad ? packet_of(r, rdf) : NULL;
    }
    else if (from_limit(status)) {
      /* Too large to judge. */
      gmark_tree_document_free(xml);
      gpdf_decoded_clear(&decoded, gpdf_doc_allocator(m->doc));
      return;
    }
    else {
      r->bad = true;
    }
    if (r->result == GPDF_OK) {
      if (r->bad) {
        found(&p, "6.6.2.1", 4);
        all = NULL;
      }
      if (r->bad || !rdf ||
          (read == GPDF_OK && wide(decoded.data, decoded.length))) {
        found(&p, "6.6.2.1", 5);
      }
      if (r->large) {
        all = NULL;
      }
      const bool four = gpdf_pdfa_part(m->level) == 4;
      /* Part 4 asks nothing of the schemas a packet uses. */
      if (all && !four) {
        extensions(&p, all);
        check_properties(
            &p, all, m->main, gpdf_pdfa_part(m->level) == 1);
      }
      if (catalog && !r->large) {
        (four ? identification4 : identification)(&p, all, m->level);
        if (all && gpdf_pdfa_part(m->level) == 1) {
          information(&p, all, m->doc);
        }
        m->main = p.definitions;
        m->main_schemas = p.schemas;
      }
    }
    gmark_tree_document_free(xml);
  }
  gpdf_decoded_clear(&decoded, gpdf_doc_allocator(m->doc));
}

static bool is_name_of(const GPDF_Object * object, const char * name) {
  const uint8_t * bytes = NULL;
  size_t length = 0;
  return gpdf_object_name(object, &bytes, &length) == GPDF_OK &&
      length == strlen(name) && !memcmp(bytes, name, length);
}

/* ---- Every object reached from the trailer ----------------------------- */

typedef struct {
  const GPDF_Object ** items;
  size_t count;
  size_t capacity;
} Stack;

static bool push(Metadata * m, Stack * s, const GPDF_Object * object) {
  if (s->count == s->capacity) {
    const size_t capacity = s->capacity ? 2 * s->capacity : 64;
    const GPDF_Object ** grown = m->reader.allocator->realloc_fn(
        m->reader.allocator->ctx, (void *)s->items,
        capacity * sizeof *grown);
    if (!grown) {
      m->reader.result = GPDF_ERR_OOM;
      return false;
    }
    s->items = grown;
    s->capacity = capacity;
  }
  s->items[s->count++] = object;
  return true;
}

/* What `object` refers to, or NULL; a failure that ends the check is kept. */
static const GPDF_Object * resolved(Metadata * m, const GPDF_Object * object) {
  const GPDF_Object * out = NULL;
  if (!object) {
    return NULL;
  }
  const GPDF_Result result = gpdf_doc_get(m->doc, object, &out);
  if (result == GPDF_ERR_OOM || result == GPDF_ERR_IO) {
    m->reader.result = result;
  }
  return result == GPDF_OK ? out : NULL;
}

/* Check the stream a `/Metadata` entry names, once. */
static void named_stream(
    Metadata * m, const GPDF_Object * entry, uint8_t * seen, uint32_t limit) {
  GPDF_Ref ref = {0, 0};
  if (!entry || gpdf_object_reference(entry, &ref) != GPDF_OK ||
      ref.number >= limit || (seen[ref.number] & 2)) {
    return;
  }
  const GPDF_Object * stream = resolved(m, entry);
  if (gpdf_object_type(stream) != GPDF_OBJECT_STREAM) {
    return;
  }
  const GPDF_Object * d = gpdf_stream_dictionary(stream);
  if (!is_name_of(resolved(m, gpdf_dictionary_find(d, "Type")), "Metadata") ||
      !is_name_of(resolved(m, gpdf_dictionary_find(d, "Subtype")), "XML")) {
    return;
  }
  seen[ref.number] |= 2;
  check_stream(m, stream, ref, false);
  gpdf_arena_destroy(m->reader.arena);
  m->reader.arena = NULL;
  const GPDF_Result made =
      gpdf_arena_create(m->reader.allocator, &m->reader.arena);
  if (made != GPDF_OK) {
    m->reader.result = made;
  }
}

static void walk(Metadata * m, uint8_t * seen, uint32_t limit) {
  Stack stack = {NULL, 0, 0};
  (void)push(m, &stack, gpdf_doc_trailer(m->doc));
  while (stack.count && m->reader.result == GPDF_OK) {
    const GPDF_Object * object = stack.items[--stack.count];
    GPDF_Ref ref = {0, 0};
    if (gpdf_object_reference(object, &ref) == GPDF_OK) {
      if (ref.number >= limit || (seen[ref.number] & 1)) {
        continue;
      }
      seen[ref.number] |= 1;
      object = resolved(m, object);
    }
    if (gpdf_object_type(object) == GPDF_OBJECT_STREAM) {
      object = gpdf_stream_dictionary(object);
    }
    if (gpdf_object_type(object) == GPDF_OBJECT_ARRAY) {
      for (size_t i = gpdf_array_count(object); i--;) {
        if (!push(m, &stack, gpdf_array_get(object, i))) {
          break;
        }
      }
    }
    else if (gpdf_object_type(object) == GPDF_OBJECT_DICTIONARY) {
      named_stream(
          m, gpdf_dictionary_find(object, "Metadata"), seen, limit);
      for (size_t i = gpdf_dictionary_count(object); i--;) {
        if (!push(m, &stack, gpdf_dictionary_value(object, i))) {
          break;
        }
      }
    }
  }
  m->reader.allocator->free_fn(
      m->reader.allocator->ctx, (void *)stack.items);
}

GPDF_Result gpdf_pdfa_check_metadata(
    GPDF_Doc * doc, GPDF_CheckReport * report, GPDF_CheckLevel level) {
  Metadata m = {doc, report, level,
      {NULL, gpdf_doc_allocator(doc), GPDF_OK, false, false}, NULL, NULL, NULL};
  const uint32_t limit = gpdf_doc_object_limit(doc);
  uint8_t * seen = m.reader.allocator->calloc_fn(
      m.reader.allocator->ctx, limit ? limit : 1, sizeof *seen);
  if (!seen) {
    return GPDF_ERR_OOM;
  }
  m.reader.result = gpdf_arena_create(m.reader.allocator, &m.reader.arena);

  /* The document's own first: its schema descriptions serve the others. */
  const GPDF_Object * root =
      gpdf_dictionary_find(gpdf_doc_trailer(doc), "Root");
  const GPDF_Object * catalog = resolved(&m, root);
  const GPDF_Object * entry = gpdf_dictionary_find(catalog, "Metadata");
  const GPDF_Object * stream = resolved(&m, entry);
  GPDF_Ref at = {0, 0};
  (void)gpdf_object_reference(root, &at);
  if (m.reader.result == GPDF_OK) {
    const GPDF_Object * d = gpdf_object_type(stream) == GPDF_OBJECT_STREAM
        ? gpdf_stream_dictionary(stream)
        : NULL;
    if (!d ||
        !is_name_of(
            resolved(&m, gpdf_dictionary_find(d, "Type")), "Metadata") ||
        !is_name_of(
            resolved(&m, gpdf_dictionary_find(d, "Subtype")), "XML")) {
      /* Without a metadata stream there is nothing to identify. */
      Packet p = {report, at, &m.reader, NULL, NULL, NULL, false};
      found(&p, "6.6.2.1", 1);
    }
    else {
      GPDF_Ref ref = {0, 0};
      if (gpdf_object_reference(entry, &ref) == GPDF_OK && ref.number < limit) {
        seen[ref.number] |= 2;
      }
      check_stream(&m, stream, ref, true);
      m.main_arena = m.reader.arena;
      m.reader.arena = NULL;
      if (m.reader.result == GPDF_OK) {
        m.reader.result =
            gpdf_arena_create(m.reader.allocator, &m.reader.arena);
      }
    }
  }
  if (m.reader.result == GPDF_OK) {
    walk(&m, seen, limit);
  }
  gpdf_arena_destroy(m.reader.arena);
  gpdf_arena_destroy(m.main_arena);
  m.reader.allocator->free_fn(m.reader.allocator->ctx, seen);
  return m.reader.result;
}

/* ---- What PDF/UA asks of the catalog's metadata ------------------------ */

#define PDFUAID "http://www.aiim.org/pdfua/ns/id/"

static void ua_facts(const Value * all, gpdf_XmpUa * out) {
  for (const Named * p = all ? all->fields : NULL; p; p = p->next) {
    out->identified = out->identified || !strcmp(p->ns, PDFUAID);
  }
  const Named * part = field(all, PDFUAID, "part");
  /* The part is a number, so "01" is 1. */
  if (part && part->value->kind == SIMPLE && is_integer(part->value->text)) {
    const char * digit = part->value->text;
    digit += *digit == '+';
    while (*digit == '0') {
      digit++;
    }
    out->part_is_one = !strcmp(digit, "1");
    out->part_is_two = !strcmp(digit, "2");
  }
  const Named * rev = field(all, PDFUAID, "rev");
  out->revised = rev && rev->value->kind == SIMPLE &&
      !strcmp(rev->value->text, "2024");
  out->wrong_rev_prefix = rev && strcmp(rev->prefix, "pdfuaid");
  static const char * const names[] = {"part", "amd", "corr"};
  for (int i = 0; i < 3; i++) {
    const Named * named = field(all, PDFUAID, names[i]);
    out->wrong_prefix[i] = named && strcmp(named->prefix, "pdfuaid");
  }
  const Named * title = field(all, DC, "title");
  if (title && title->value->kind == ALT) {
    for (const Named * item = title->value->fields; item; item = item->next) {
      out->title = out->title || item->value->lang;
    }
  }
  for (const Named * p = all ? all->fields : NULL; p; p = p->next) {
    const Value * v = p->value;
    if ((v->kind == BAG || v->kind == SEQ || v->kind == ALT) && v->count == 1 &&
        v->fields->value->lang && !v->fields->value->named) {
      out->default_only = true;
    }
  }
}

GPDF_Result gpdf_pdfa_xmp_ua(
    GPDF_Doc * doc, const GPDF_Object * stream, gpdf_XmpUa * out) {
  memset(out, 0, sizeof *out);
  Reader r = {NULL, gpdf_doc_allocator(doc), GPDF_OK, false, false};
  GPDF_Result result = gpdf_arena_create(r.allocator, &r.arena);
  if (result != GPDF_OK) {
    return result;
  }
  GPDF_Decoded decoded;
  memset(&decoded, 0, sizeof decoded);
  const GPDF_Result read = gpdf_doc_stream_decode(doc, stream, &decoded);
  if (read == GPDF_ERR_OOM || read == GPDF_ERR_IO) {
    r.result = read;
  }
  else if (read == GPDF_OK) {
    GMARK_Tree_Document * xml = NULL;
    GMARK_XML_Parse_Options options = {0};
    options.allocator = r.allocator;
    const GMARK_XML_Status status = gmark_xml_parse(
        decoded.data, decoded.length, &options, &xml, NULL);
    if (status == GMARK_XML_E_OOM) {
      r.result = GPDF_ERR_OOM;
    }
    else if (status == GMARK_XML_OK &&
        !gmark_tree_document_doctype(xml)) {
      const GMARK_Tree_Node * rdf =
          rdf_of(gmark_tree_document_root(xml));
      const Value * all = rdf ? packet_of(&r, rdf) : NULL;
      if (r.result == GPDF_OK && !r.bad && !r.large) {
        ua_facts(all, out);
      }
    }
    gmark_tree_document_free(xml);
  }
  gpdf_decoded_clear(&decoded, gpdf_doc_allocator(doc));
  gpdf_arena_destroy(r.arena);
  return r.result;
}
