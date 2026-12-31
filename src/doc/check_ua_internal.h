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

/* Shared between the parts of the PDF/UA checks. */

#ifndef GHOTI_IO_GPDF_SRC_DOC_CHECK_UA_INTERNAL_H
#define GHOTI_IO_GPDF_SRC_DOC_CHECK_UA_INTERNAL_H

#include "check_internal.h"
#include "shared.h"
#include <ghoti.io/pdf/macros.h>

/* The standard structure types of ISO 32000-1, 14.8.4. */
typedef enum {
  UA_NONE = -1, /* Not one of them. */
  UA_DOCUMENT, UA_PART, UA_ART, UA_SECT, UA_DIV, UA_BLOCKQUOTE, UA_CAPTION,
  UA_TOC, UA_TOCI, UA_INDEX, UA_NONSTRUCT, UA_PRIVATE, UA_P, UA_H, UA_H1,
  UA_H2, UA_H3, UA_H4, UA_H5, UA_H6, UA_L, UA_LI, UA_LBL, UA_LBODY,
  UA_TABLE, UA_TR, UA_TH, UA_TD, UA_THEAD, UA_TBODY, UA_TFOOT, UA_SPAN,
  UA_QUOTE, UA_NOTE, UA_REFERENCE, UA_BIBENTRY, UA_CODE, UA_LINK, UA_ANNOT,
  UA_RUBY, UA_RB, UA_RT, UA_RP, UA_WARICHU, UA_WT, UA_WP, UA_FIGURE,
  UA_FORMULA, UA_FORM,
  UA_ROOT, /* The structure tree root, as a parent. */
  /* Types only PDF/UA-2's check gives: those of PDF 2.0, a numbered heading
   * past H6 and an element of MathML. */
  UA_EM, UA_FENOTE, UA_STRONG, UA_SUB, UA_TITLE, UA_ASIDE,
  UA_DOCUMENTFRAGMENT, UA_ARTIFACT, UA_HN, UA_MATHML, UA2_TYPES
} gpdf_UaType;

/* A structure type as the role map leaves it. */
typedef struct {
  gpdf_UaType type;
  bool circular; /* The mapping from it goes round. */
  bool remapped; /* A standard name on the way is mapped to another. */
} gpdf_UaRole;

/* What a piece of content or an annotation takes from its element. */
typedef struct {
  gpdf_UaType type;
  bool own_lang; /* It states a language. */
  bool lang;     /* It or an element above it does. */
  bool alt;  /* It has an Alt that is not empty. */
} gpdf_UaElement;

/* An entry of the parent tree. */
typedef struct {
  int64_t key;
  const GPDF_Object * value; /* As written. */
} gpdf_UaEntry;

typedef struct {
  GPDF_Doc * doc;
  GPDF_CheckReport * report;
  bool two; /* Checking PDF/UA-2, not PDF/UA-1. */
  GPDF_Result result; /* The first failure that ends the check. */
  const GPDF_Object * catalog;
  const GPDF_Object * root; /* The structure tree root, or NULL. */
  const GPDF_Object * role_map;
  bool catalog_lang; /* The catalog states a language. */
  gpdf_UaEntry * parents;
  size_t parent_count;
  size_t parent_capacity;
} gpdf_Ua;

/* Add a finding. */
void gpdf_ua_found(gpdf_Ua * ua, const char * clause, int test, GPDF_Ref at,
    size_t page);

/* Note a failure that ends the check; true when `result` is any failure. */
bool gpdf_ua_failed(gpdf_Ua * ua, GPDF_Result result);

/* What `object` refers to; NULL where there is nothing. */
const GPDF_Object * gpdf_ua_resolve(gpdf_Ua * ua, const GPDF_Object * object);

/* An entry of a dictionary or a stream's, followed; NULL where there is
 * none. */
const GPDF_Object * gpdf_ua_get(
    gpdf_Ua * ua, const GPDF_Object * object, const char * key);

/* The same entry as written. */
const GPDF_Object * gpdf_ua_entry(
    const GPDF_Object * object, const char * key);

/* Whether an entry is a text string that is not empty. */
bool gpdf_ua_text(gpdf_Ua * ua, const GPDF_Object * object, const char * key);

/* Check a Lang entry, if there is one, against the form of a language tag;
 * true when there is one. */
bool gpdf_ua_language(gpdf_Ua * ua, const GPDF_Object * dictionary,
    GPDF_Ref at, size_t page);

/* Whether a `/Lang` string is empty or a language tag, of RFC 1766's form
 * with `letters`, else of RFC 3066's. */
bool gpdf_language_ok(const GPDF_Object * lang, bool letters);

/* The standard type of that name, or UA_NONE. */
gpdf_UaType gpdf_ua_standard(const uint8_t * name, size_t length);

/* Every element of the structure tree, in document order. */
void gpdf_ua_each_element(gpdf_Ua * ua,
    void (*each)(gpdf_Ua * ua, const GPDF_Object * element, GPDF_Ref at,
        size_t page, void * context),
    void * context);

/* The standard type a structure type name stands for. */
gpdf_UaRole gpdf_ua_role(gpdf_Ua * ua, const GPDF_Object * name);

/* What an element, written or referred to, gives what it holds; false for
 * what is no element. */
bool gpdf_ua_element(
    gpdf_Ua * ua, const GPDF_Object * element, gpdf_UaElement * out);

/* The parent tree's entry for a key, as written, or NULL. */
const GPDF_Object * gpdf_ua_parent(gpdf_Ua * ua, int64_t key);

/* Ready `ua` for a check of `level`: the report, the findings it shares with
 * PDF/A-2, the catalog and the parent tree.  `ua->result` says whether to go
 * on; gpdf_ua_end() is owed whatever it says, and gives the report. */
void gpdf_ua_begin(gpdf_Ua * ua, GPDF_Doc * doc, GPDF_CheckLevel level);
GPDF_Result gpdf_ua_end(gpdf_Ua * ua, GPDF_CheckReport ** out);

typedef void (*gpdf_UaVisit)(
    gpdf_Ua * ua, const GPDF_Object * object, GPDF_Ref at);

/* Every action of the document, and every item of its outline. */
void gpdf_ua_each_action(
    gpdf_Ua * ua, gpdf_UaVisit action, gpdf_UaVisit item);

/* The rules about the structure tree itself. */
void gpdf_ua_check_tree(gpdf_Ua * ua);

/* The rules about what the pages draw. */
void gpdf_ua_check_content(gpdf_Ua * ua);

#endif // GHOTI_IO_GPDF_SRC_DOC_CHECK_UA_INTERNAL_H
