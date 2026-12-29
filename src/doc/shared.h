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
 * What the features built on a document's objects share: the walk of name and
 * number trees, and the state each feature keeps.
 */

#ifndef GHOTI_IO_GPDF_SRC_DOC_SHARED_H
#define GHOTI_IO_GPDF_SRC_DOC_SHARED_H

#include "doc.h"

#include <ghoti.io/pdf/structure.h>
#include <ghoti.io/pdf/form.h>
#include <ghoti.io/pdf/metadata.h>
#include <ghoti.io/pdf/attach.h>
#include <ghoti.io/pdf/layer.h>
#include <ghoti.io/pdf/macros.h>
#include <ghoti.io/pdf/outline.h>
#include <ghoti.io/pdf/page.h>
#include <ghoti.io/pdf/sanitize.h>

/* A node of the page tree, held by reference so that trimming leaves it. */
typedef struct gpdf_PageNode {
  GPDF_Ref ref;    /* Number 0 for one written inside its parent. */
  uint32_t parent; /* Index of its node; the root is its own. */
  uint32_t kid;    /* Its place in the parent's /Kids. */
  uint32_t depth;
} gpdf_PageNode;

typedef struct gpdf_Label {
  int64_t start; /* The first page of the range. */
  int64_t first; /* Its number. */
  char style;    /* D, R, r, A, a, or 0. */
  const char * prefix;
  size_t prefix_length;
} gpdf_Label;

typedef struct gpdf_Named {
  const uint8_t * name;
  size_t length;
  bool from_dictionary; /* /Dests, which names name; else the name tree. */
  GPDF_Destination destination;
} gpdf_Named;

typedef struct gpdf_File {
  GPDF_Attachment info;
  GPDF_Ref spec;            /* Number 0 for one written in place. */
  const GPDF_Object * key;  /* As the tree writes it, or NULL. */
} gpdf_File;

/* Marked content as a walk of the structure tree meets it. */
typedef struct gpdf_Placed {
  size_t page;
  size_t order;
  GPDF_MarkedContent content;
} gpdf_Placed;

/* Everything a feature has read and keeps; each part is read once. */
typedef struct gpdf_Features {
  GPDF_Arena * arena; /* What the lists below point into. */

  gpdf_PageNode * nodes;
  size_t node_count, node_capacity;
  uint32_t * pages; /* Node index of each page. */
  size_t page_count, page_capacity;
  struct gpdf_PageRef {
    uint32_t number;
    uint32_t page;
  } * by_ref; /* Sorted, for gpdf_doc_page_index(). */
  size_t by_ref_count;
  bool have_pages;

  gpdf_Label * labels;
  size_t label_count, label_capacity;
  bool have_labels;

  gpdf_Named * named;
  size_t named_count, named_capacity;
  bool have_named;

  GPDF_OutlineItem * outline;
  size_t outline_count, outline_capacity;
  bool have_outline;

  /* The structure tree's marked content, page by page, and where each page's
   * begins: NULL until read. */
  GPDF_MarkedContent * marked;
  size_t * marked_first;

  GPDF_Layer * layers;
  size_t layer_count, layer_capacity;
  /* For each group: the configuration's state, and for each event what its
   * usage recommends, as LAYER_ON, LAYER_OFF or 0. */
  struct gpdf_LayerStates {
    bool configured;
    uint8_t usage[GPDF_LAYER_EVENT_COUNT];
    uint8_t asked; /* A bit for each event an /AS entry names the group for. */
  } * states;
  size_t state_capacity;
  uint32_t * layer_order; /* Indices of `layers` by object number. */
  bool have_layers;

  gpdf_File * files;
  size_t file_count, file_capacity;
  bool have_files;

  GPDF_Action * actions;
  size_t action_count, action_capacity;
  bool have_actions;

  GPDF_XmpProperty * xmp;
  size_t xmp_count, xmp_capacity;
  bool have_xmp;

  struct GPDF_Field * fields;
  size_t field_count, field_capacity;
  bool have_fields;

  /* The annotations read of one page, NULL where not asked for yet. */
  struct GPDF_Annotation ** annotations;
  size_t annotation_page;
} gpdf_Features;

/*
 * Called for each `/AF` entry of the dictionaries the document reaches:
 * `dictionary` holds it, in the object `owner`, and `*value` is the entry.
 * Listing, it is left alone; changing, it may be replaced or dropped.
 */
typedef GPDF_Result (*gpdf_AssociateFn)(GPDF_Doc * doc, void * context,
    GPDF_Arena * arena, GPDF_Ref owner, const GPDF_Object * dictionary,
    const GPDF_Object ** value, bool * drop);

/* Go through everything the trailer's `/Root` leads to. */
GPDF_Result gpdf_doc_walk_associates(
    GPDF_Doc * doc, gpdf_AssociateFn fn, void * context, bool changes);

/* A file specification holding a file, as an object of its own, in no tree. */
GPDF_Result gpdf_doc_file_specification(
    GPDF_Doc * doc, const GPDF_AttachmentFile * file, GPDF_Ref * out);

/* The document's features, made on first use. */
GPDF_Result gpdf_doc_features(GPDF_Doc * doc, gpdf_Features ** out);
void gpdf_doc_features_free(GPDF_Doc * doc);

/* Room for one more item in an array; `items` is the address of the pointer to
 * it. */
GPDF_Result gpdf_grow(GPDF_Doc * doc, void * items, size_t * capacity,
    size_t count, size_t size);

/* The attributes a page may take from the nodes above it (7.7.3.4). */
#define GPDF_INHERITABLE 4
extern const char * const gpdf_inheritable[GPDF_INHERITABLE];

/* A page as the tree has it, for hanging it somewhere else. */
typedef struct gpdf_PageEntry {
  GPDF_Ref ref; /* Number 0 for one written inside its parent. */
  const GPDF_Object * dictionary;
  /* Each inheritable attribute as written, on the page or above; or NULL. */
  const GPDF_Object * value[GPDF_INHERITABLE];
  bool own[GPDF_INHERITABLE];
} gpdf_PageEntry;

/* The walked page tree. */
GPDF_Result gpdf_doc_page_tree(GPDF_Doc * doc, gpdf_Features ** out);

/* The page at an index of the walked tree.  Nothing may be trimmed or changed
 * while what it points to is used. */
GPDF_Result gpdf_doc_page_entry(GPDF_Doc * doc, const gpdf_Features * f,
    size_t index, gpdf_PageEntry * out);

/* The catalog; the null object when there is none to be had. */
GPDF_Result gpdf_doc_catalog(GPDF_Doc * doc, const GPDF_Object ** out);

/* A key of a dictionary, followed; the null object for no dictionary. */
GPDF_Result gpdf_doc_entry_of(GPDF_Doc * doc, const GPDF_Object * dictionary,
    const char * key, const GPDF_Object ** out);

/* An item of an array, followed. */
GPDF_Result gpdf_doc_item(GPDF_Doc * doc, const GPDF_Object * array,
    size_t index, const GPDF_Object ** out);

/* A string of a document as UTF-8 in the features' arena. */
GPDF_Result gpdf_doc_text(GPDF_Doc * doc, const GPDF_Object * string,
    const char ** out, size_t * length);

/* Objects already met in a walk of a tree. */
typedef struct gpdf_Visited {
  uint8_t * bits;
  uint32_t limit;
} gpdf_Visited;

GPDF_Result gpdf_visited_start(GPDF_Doc * doc, gpdf_Visited * visited);
void gpdf_visited_end(GPDF_Doc * doc, gpdf_Visited * visited);
/* Whether the object `value` refers to was met before, noting that it is now.
 * False for what is no reference. */
bool gpdf_visited(gpdf_Visited * visited, const GPDF_Object * value);

/* gpdf_doc_get() for a node of a tree: unless `strict`, one that cannot be
 * read is the null object. */
GPDF_Result gpdf_doc_reach(GPDF_Doc * doc, const GPDF_Object * value,
    const GPDF_Object ** out);

/* Report something wrong in a tree: with `strict` it is refused. */
GPDF_Result gpdf_doc_fault(GPDF_Doc * doc, GPDF_DiagnosticCode code);

typedef GPDF_Result (*gpdf_TreeEntry)(
    GPDF_Doc * doc, void * context, const GPDF_Object * key,
    const GPDF_Object * value);

/* Give every entry of a name tree (`leaves` is "Names") or number tree
 * ("Nums") to `entry`. */
GPDF_Result gpdf_doc_tree(GPDF_Doc * doc, const GPDF_Object * root,
    const char * leaves, gpdf_TreeEntry entry, void * context);

/* Whether an object is the name `name`. */
bool gpdf_name_is(const GPDF_Object * object, const char * name);

/* UTF-8 as a text string (7.9.2) in `arena`; ::GPDF_ERR_INVALID for what is not
 * UTF-8. */
GPDF_Result gpdf_text_object(GPDF_Doc * doc, GPDF_Arena * arena,
    const char * text, size_t length, const GPDF_Object ** out);

/* Set or, with a NULL value, remove entries of the catalog in the change set. */
GPDF_Result gpdf_doc_edit_catalog(GPDF_Doc * doc, GPDF_Arena * arena,
    const char * const * keys, const GPDF_Object * const * values,
    size_t count);

/* UTF-8 in PDFDocEncoding, `out` having room for `length` bytes; false for a
 * character it does not have. */
bool gpdf_text_to_pdfdoc(const uint8_t * bytes, size_t length, uint8_t * out,
    size_t * out_length);

#endif // GHOTI_IO_GPDF_SRC_DOC_SHARED_H
