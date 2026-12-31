/*
 * Copyright (C) 2026 Corey Pennycuff
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * This file is part of Ghoti.io PDF, free software under version 3 of the
 * GNU Lesser General Public License; see COPYING.LESSER.
 */

/*
 * PDF/A-2 and PDF/A-3: the rules asked of every object the trailer reaches (filters,
 * numbers, embedded files) and of the signatures.
 */

#include "pdfa_internal.h"
#include "shared.h"
#include <ghoti.io/certificate/cms.h>
#include <ghoti.io/pdf/filter.h>
#include <ghoti.io/pdf/metadata.h>
#include <ghoti.io/pdf/object.h>
#include <ghoti.io/pdf/signature.h>
#include <ghoti.io/pdf/source.h>
#include <string.h>

typedef struct {
  const GPDF_Object * object;
  GPDF_Ref at;
  bool direct; /* Written inside the object `at`. */
} Item;

typedef struct {
  GPDF_Doc * doc;
  GPDF_CheckReport * report;
  GPDF_Result result;
  unsigned nesting;
  int part;
  const uint8_t * associated; /* By object number, below `limit`. */
  Item * items;
  size_t count;
  size_t room;
  uint8_t * seen;
  uint32_t limit;
} Walk;

static void found(Walk * w, const char * clause, int test, GPDF_Ref at) {
  if (!gpdf_pdfa_found(w->report, clause, test, at, GPDF_NO_PAGE)) {
    w->result = GPDF_ERR_OOM;
  }
}

static bool stopped(Walk * w, GPDF_Result result) {
  if (result == GPDF_ERR_OOM || result == GPDF_ERR_IO) {
    w->result = result;
  }
  return result != GPDF_OK;
}

static void push(
    Walk * w, const GPDF_Object * object, GPDF_Ref at, bool direct) {
  if (!object || w->result != GPDF_OK) {
    return;
  }
  if (w->count == w->room) {
    const GPDF_Allocator * a = gpdf_doc_allocator(w->doc);
    const size_t room = w->room ? 2 * w->room : 64;
    Item * grown = a->realloc_fn(a->ctx, w->items, room * sizeof *grown);
    if (!grown) {
      w->result = GPDF_ERR_OOM;
      return;
    }
    w->items = grown;
    w->room = room;
  }
  w->items[w->count].object = object;
  w->items[w->count].at = at;
  w->items[w->count++].direct = direct;
}

static const GPDF_Object * entry(const GPDF_Object * object, const char * key) {
  return gpdf_dictionary_find(object, key);
}

static const GPDF_Object * get(
    Walk * w, const GPDF_Object * object, const char * key) {
  const GPDF_Object * out = NULL;
  if (!entry(object, key) ||
      stopped(w, gpdf_doc_get(w->doc, entry(object, key), &out))) {
    return NULL;
  }
  return out;
}

static bool is_name(const GPDF_Object * object, const char * expected) {
  const uint8_t * bytes = NULL;
  size_t length = 0;
  return gpdf_object_name(object, &bytes, &length) == GPDF_OK &&
      length == strlen(expected) && !memcmp(bytes, expected, length);
}

/* 6.1.7.2: a stream's filters. */
static void filters(Walk * w, const GPDF_Object * stream, GPDF_Ref at) {
  static const char * const standard[] = {"ASCIIHexDecode", "ASCII85Decode",
      "FlateDecode", "RunLengthDecode", "CCITTFaxDecode", "JBIG2Decode",
      "DCTDecode", "JPXDecode", "Crypt"};
  const GPDF_Object * chain = get(w, stream, "Filter");
  const GPDF_Object * parameters = get(w, stream, "DecodeParms");
  const bool many = gpdf_object_type(chain) == GPDF_OBJECT_ARRAY;
  const size_t count = many ? gpdf_array_count(chain) : chain ? 1 : 0;
  for (size_t i = 0; i < count; i++) {
    const GPDF_Object * one = chain;
    const GPDF_Object * its = parameters;
    bool known = false;
    if (many) {
      one = NULL;
      its = NULL;
      if (stopped(w,
              gpdf_doc_get(w->doc, gpdf_array_get(chain, i), &one))) {
        continue;
      }
      if (gpdf_array_get(parameters, i)) {
        (void)stopped(w,
            gpdf_doc_get(w->doc, gpdf_array_get(parameters, i), &its));
      }
    }
    for (size_t f = 0; f < sizeof standard / sizeof standard[0]; f++) {
      known = known || is_name(one, standard[f]);
    }
    if (is_name(one, "Crypt")) {
      const GPDF_Object * name = get(w, its, "Name");
      known = !name || is_name(name, "Identity");
    }
    /* Part 1 forbids LZW and no other. */
    if (w->part == 1) {
      known = !is_name(one, "LZWDecode");
    }
    if (!known) {
      found(w, "6.1.7.2", 1, at);
    }
  }
}

/* A property of a document's PDF/A identification, or NULL. */
static const char * identified(GPDF_Doc * doc, const char * name) {
  size_t count = 0;
  if (gpdf_doc_xmp_property_count(doc, &count) != GPDF_OK) {
    return NULL;
  }
  for (size_t i = 0; i < count; i++) {
    GPDF_XmpProperty p;
    if (gpdf_doc_xmp_property(doc, i, &p) == GPDF_OK && p.name && p.ns &&
        !strcmp(p.ns, "http://www.aiim.org/pdfa/ns/id/") &&
        !strcmp(p.name, name) && p.item_count == 1) {
      return p.items[0];
    }
  }
  return NULL;
}

/* The level a document embedded in one of `part` is checked at, by what it
 * claims; false where it claims nothing that may be embedded there. */
static bool claimed_level(GPDF_Doc * doc, int part, GPDF_CheckLevel * level) {
  const char * claimed = identified(doc, "part");
  const char * conformance = identified(doc, "conformance");
  if (claimed && !strcmp(claimed, "1")) {
    *level = conformance && !strcmp(conformance, "A") ? GPDF_CHECK_PDFA_1A
                                                      : GPDF_CHECK_PDFA_1B;
    return true;
  }
  if (claimed && !strcmp(claimed, "2")) {
    *level = conformance && !strcmp(conformance, "A") ? GPDF_CHECK_PDFA_2A
        : conformance && !strcmp(conformance, "U") ? GPDF_CHECK_PDFA_2U
                                                   : GPDF_CHECK_PDFA_2B;
    return true;
  }
  if (claimed && part == 4 && !strcmp(claimed, "4") && !conformance) {
    *level = GPDF_CHECK_PDFA_4;
    return true;
  }
  return false;
}

/* 6.8 of part 2 and 6.9 of part 4: an embedded file claims a part allowed
 * there and is checked at it. */
static bool conforming(Walk * w, const void * data, size_t length) {
  const GPDF_Allocator * a = gpdf_doc_allocator(w->doc);
  GPDF_Source * source = NULL;
  GPDF_Doc * inner = NULL;
  GPDF_CheckReport * report = NULL;
  bool good = false;
  GPDF_Result result = gpdf_source_create_memory(a, data, length, &source);
  if (result == GPDF_OK) {
    result = gpdf_doc_load(a, source, NULL, &inner);
  }
  if (result == GPDF_OK) {
    GPDF_CheckLevel level;
    if (claimed_level(inner, w->part, &level)) {
      /* Past the depth looked into, the claim is taken. */
      good = true;
      if (w->nesting < GPDF_PDFA_MOST_NESTING) {
        result = gpdf_pdfa_check_nested(inner, level, w->nesting + 1, &report);
        good = result == GPDF_OK && !gpdf_check_finding_count(report);
      }
    }
  }
  if (result == GPDF_ERR_OOM) {
    w->result = result;
  }
  gpdf_check_report_destroy(report);
  gpdf_doc_free(inner);
  gpdf_source_destroy(source);
  return good;
}

/* Whether a name is a MIME type: two tokens and a solidus between them. */
static bool mime(const GPDF_Object * name) {
  const uint8_t * bytes = NULL;
  size_t length = 0;
  size_t slash = 0;
  if (gpdf_object_name(name, &bytes, &length) != GPDF_OK) {
    return false;
  }
  for (size_t i = 0; i < length; i++) {
    const uint8_t c = bytes[i];
    if (c == '/' && !slash && i && i + 1 < length) {
      slash = i;
    }
    else if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '_' || c == '-' ||
                 c == '+' || c == '.')) {
      return false;
    }
  }
  return slash != 0;
}

/* The MIME types of the streams an EF dictionary names. */
static void mime_types(Walk * w, const GPDF_Object * files, GPDF_Ref at) {
  static const char * const keys[] = {"F", "UF", "Unix", "DOS", "Mac"};
  for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
    const GPDF_Object * stream = get(w, files, keys[i]);
    if (gpdf_object_type(stream) == GPDF_OBJECT_STREAM &&
        !mime(get(w, gpdf_stream_dictionary(stream), "Subtype"))) {
      found(w, "6.8", 1, at);
    }
  }
}

/* PDF/A-3's rules about a file specification: it states its relationship and
 * an AF entry names it.  One written inside another object cannot be named. */
static void specified(Walk * w, const GPDF_Object * specification,
    GPDF_Ref at, bool direct) {
  if (gpdf_object_type(get(w, specification, "AFRelationship")) !=
      GPDF_OBJECT_NAME) {
    found(w, "6.8", 3, at);
  }
  if (direct || at.number >= w->limit || !w->associated[at.number]) {
    found(w, "6.8", 4, at);
  }
}

/* A dictionary that says it is a file specification. */
static bool is_specification(Walk * w, const GPDF_Object * object) {
  return gpdf_object_type(object) == GPDF_OBJECT_DICTIONARY &&
      is_name(get(w, object, "Type"), "Filespec");
}

/* A dictionary that embeds a file: one that says it is a file specification,
 * or whose EF holds a stream.  A name `EF` alone is not enough, as a resource
 * may be called that. */
static bool embeds(Walk * w, const GPDF_Object * object) {
  if (!entry(object, "EF")) {
    return false;
  }
  const GPDF_Object * files = get(w, object, "EF");
  return is_specification(w, object) ||
      gpdf_object_type(get(w, files, "F")) == GPDF_OBJECT_STREAM ||
      gpdf_object_type(get(w, files, "UF")) == GPDF_OBJECT_STREAM;
}

/* 6.8: a file specification with an embedded file. */
static void embedded(Walk * w, const GPDF_Object * specification,
    GPDF_Ref at) {
  if (!embeds(w, specification)) {
    return;
  }
  const GPDF_Object * files = get(w, specification, "EF");
  if (!entry(specification, "F") || !entry(specification, "UF")) {
    found(w, "6.8", 2, at);
  }
  mime_types(w, files, at);
  /* Part 4 asks the relationship of the files that are embedded. */
  if (w->part == 4 &&
      gpdf_object_type(get(w, specification, "AFRelationship")) !=
          GPDF_OBJECT_NAME) {
    found(w, "6.8", 3, at);
  }
  /* Parts 2 and 4 ask what an embedded file is. */
  if (w->part == 3) {
    return;
  }
  const GPDF_Object * stream = get(w, files, "UF");
  if (!stream) {
    stream = get(w, files, "F");
  }
  if (gpdf_object_type(stream) != GPDF_OBJECT_STREAM) {
    return;
  }
  GPDF_Decoded data;
  memset(&data, 0, sizeof data);
  const bool read =
      !stopped(w, gpdf_doc_stream_decode(w->doc, stream, &data));
  if (w->result == GPDF_OK && !(read && conforming(w, data.data, data.length))) {
    found(w, "6.8", 5, at);
  }
  gpdf_decoded_clear(&data, gpdf_doc_allocator(w->doc));
}

/* Part 1's limits on arrays and dictionaries, and its ban on embedding. */
static void first_part(Walk * w, const GPDF_Object * object, GPDF_Ref at) {
  bool fine = true;
  if (gpdf_object_type(object) == GPDF_OBJECT_ARRAY) {
    if (gpdf_array_count(object) > 8191) {
      fine = gpdf_pdfa_own(w->report, "6.1.12", 5, at, GPDF_NO_PAGE);
    }
  }
  else {
    size_t entries = 0;
    for (size_t i = 0; i < gpdf_dictionary_count(object); i++) {
      entries += gpdf_object_type(gpdf_dictionary_value(object, i)) !=
          GPDF_OBJECT_NULL;
    }
    if (entries > 4095) {
      fine = gpdf_pdfa_own(w->report, "6.1.12", 6, at, GPDF_NO_PAGE);
    }
    if (embeds(w, object)) {
      fine = gpdf_pdfa_own(w->report, "6.1.11", 1, at, GPDF_NO_PAGE) && fine;
    }
  }
  if (!fine) {
    w->result = GPDF_ERR_OOM;
  }
}

static void visit(Walk * w, Item item) {
  const GPDF_Object * object = item.object;
  GPDF_ObjectType type = gpdf_object_type(object);
  if (type == GPDF_OBJECT_REFERENCE) {
    GPDF_Ref ref = {0, 0};
    const GPDF_Object * target = NULL;
    if (gpdf_object_reference(object, &ref) != GPDF_OK ||
        ref.number >= w->limit || w->seen[ref.number]) {
      return;
    }
    w->seen[ref.number] = 1;
    if (!stopped(w, gpdf_doc_get(w->doc, object, &target))) {
      push(w, target, ref, false);
    }
    return;
  }
  if (type == GPDF_OBJECT_REAL) {
    double value = 0;
    if (gpdf_object_number(object, &value) == GPDF_OK) {
      const double size = value < 0 ? -value : value;
      if (w->part == 1 && size > 32767.0) {
        found(w, "6.1.13", 2, item.at);
      }
      if (size > 3.403e38) {
        found(w, "6.1.13", 2, item.at);
      }
      if (size > 0 && size < 1.175e-38) {
        found(w, "6.1.13", 5, item.at);
      }
    }
  }
  else if (type == GPDF_OBJECT_ARRAY) {
    if (w->part == 1) {
      first_part(w, object, item.at);
    }
    for (size_t i = 0; i < gpdf_array_count(object); i++) {
      push(w, gpdf_array_get(object, i), item.at, true);
    }
  }
  else if (type == GPDF_OBJECT_DICTIONARY || type == GPDF_OBJECT_STREAM) {
    if (type == GPDF_OBJECT_STREAM) {
      filters(w, object, item.at);
    }
    if (w->part == 1) {
      first_part(w, object, item.at);
    }
    else {
      embedded(w, object, item.at);
      /* Those with objects of their own are all looked at, reached or not. */
      if (item.direct && is_specification(w, object)) {
        specified(w, object, item.at, true);
      }
    }
    for (size_t i = 0; i < gpdf_dictionary_count(object); i++) {
      push(w, gpdf_dictionary_value(object, i), item.at, true);
    }
  }
}

/* 6.4.3: the message a signature holds, or for the one format that is not a
 * message, its certificate beside it. */
static void message(Walk * w, size_t index) {
  const GPDF_Ref none = {0, 0};
  GPDF_Signature signature;
  const uint8_t * bytes = NULL;
  size_t length = 0;
  GCERT_Cms * cms = NULL;
  if (stopped(w, gpdf_doc_signature(w->doc, index, &signature))) {
    return;
  }
  if (signature.format == GPDF_SIGNATURE_X509_RSA_SHA1) {
    if (!entry(signature.dictionary, "Cert")) {
      found(w, "6.4.3", 2, none);
    }
    return;
  }
  const GPDF_Object * contents = get(w, signature.dictionary, "Contents");
  if (gpdf_object_string(contents, &bytes, &length) != GPDF_OK) {
    found(w, "6.4.3", 2, none);
    return;
  }
  const GCERT_Result made = gcert_cms_parse(gpdf_doc_allocator(w->doc), bytes,
      length, GCERT_CMS_ZERO_PADDED, NULL, &cms);
  if (made == GCERT_ERR_OOM) {
    w->result = GPDF_ERR_OOM;
    return;
  }
  if (made != GCERT_OK) {
    found(w, "6.4.3", 2, none);
    return;
  }
  const GCERT_CmsSignedData * data = gcert_cms_signed_data(cms);
  if (!data->certificate_count) {
    found(w, "6.4.3", 2, none);
  }
  if (data->signer_count != 1) {
    found(w, "6.4.3", 3, none);
  }
  gcert_cms_free(cms);
}

static void signatures(Walk * w) {
  size_t count = 0;
  uint64_t furthest = 0;
  bool whole = true;
  if (stopped(w, gpdf_doc_signature_count(w->doc, &count))) {
    return;
  }
  for (size_t i = 0; i < count && w->result == GPDF_OK; i++) {
    const GPDF_Ref none = {0, 0};
    GPDF_SignatureReport report;
    if (stopped(w, gpdf_doc_signature_verify(w->doc, i, &report))) {
      continue;
    }
    if (report.problems &
        (GPDF_SIGNATURE_BYTE_RANGE | GPDF_SIGNATURE_GAP)) {
      found(w, "6.4.3", 1, none);
    }
    /* A later signature's bytes follow an earlier one's: the last one must
     * reach the end. */
    else if (report.covered >= furthest) {
      furthest = report.covered;
      whole = report.whole_file;
    }
    gpdf_signature_report_clear(w->doc, &report);
    message(w, i);
  }
  if (!whole) {
    const GPDF_Ref none = {0, 0};
    found(w, "6.4.3", 1, none);
  }
}

/* A value of the name tree of embedded files. */
static GPDF_Result named_file(GPDF_Doc * doc, void * context,
    const GPDF_Object * key, const GPDF_Object * value) {
  Walk * w = context;
  GPDF_Ref ref = {0, 0};
  const GPDF_Object * specification = NULL;
  (void)doc;
  (void)key;
  if (gpdf_object_reference(value, &ref) == GPDF_OK &&
      !stopped(w, gpdf_doc_get(w->doc, value, &specification)) &&
      gpdf_object_type(specification) == GPDF_OBJECT_DICTIONARY) {
    specified(w, specification, ref, false);
  }
  return w->result;
}

/* The file specifications of PDF/A-3: those the name tree of embedded files
 * holds, and every object that says it is one, whether or not anything refers
 * to it. */
static void specifications(Walk * w) {
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * root =
      gpdf_dictionary_find(gpdf_doc_trailer(w->doc), "Root");
  if (root && !stopped(w, gpdf_doc_get(w->doc, root, &catalog))) {
    const GPDF_Object * tree = get(w, get(w, catalog, "Names"),
        "EmbeddedFiles");
    if (tree) {
      (void)stopped(
          w, gpdf_doc_tree(w->doc, tree, "Names", named_file, w));
    }
  }
  for (size_t i = 0; i < w->doc->slot_count && w->result == GPDF_OK; i++) {
    const GPDF_Ref ref = {
        w->doc->slots[i].number, w->doc->slots[i].generation};
    const GPDF_Object * object = NULL;
    GPDF_Entry held;
    if (gpdf_doc_entry(w->doc, ref.number, &held) == GPDF_OK &&
        held.kind != GPDF_ENTRY_FREE &&
        !stopped(w, gpdf_doc_resolve(w->doc, ref, &object)) &&
        is_specification(w, object)) {
      specified(w, object, ref, false);
    }
  }
}

GPDF_Result gpdf_pdfa_check_objects(GPDF_Doc * doc, GPDF_CheckReport * report,
    unsigned nesting, const uint8_t * associated, uint32_t limit) {
  const GPDF_Allocator * a = gpdf_doc_allocator(doc);
  Walk w = {doc, report, GPDF_OK, nesting,
      gpdf_pdfa_part(gpdf_check_report_level(report)), associated, NULL, 0, 0,
      NULL, limit};
  const GPDF_Ref none = {0, 0};
  w.seen = a->calloc_fn(a->ctx, w.limit ? w.limit : 1, 1);
  if (!w.seen) {
    return GPDF_ERR_OOM;
  }
  push(&w, gpdf_doc_trailer(doc), none, false);
  while (w.count && w.result == GPDF_OK) {
    visit(&w, w.items[--w.count]);
  }
  if (w.result == GPDF_OK) {
    signatures(&w);
  }
  if (w.result == GPDF_OK && w.part == 3) {
    specifications(&w);
  }
  a->free_fn(a->ctx, w.items);
  a->free_fn(a->ctx, w.seen);
  return w.result;
}
