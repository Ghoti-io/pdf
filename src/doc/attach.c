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
 * Embedded files (7.11), and the places that name them.
 */

#include "../object/internal.h"
#include "assemble.h"
#include "date.h"

#include <ghoti.io/pdf/attach.h>
#include <ghoti.io/pdf/edit.h>
#include <ghoti.io/pdf/text.h>
#include <ghoti.io/security/md5.h>

#include <stdlib.h>
#include <string.h>

#define TYPE(object) gpdf_object_type(object)

/* ---- Listing ----------------------------------------------------------- */

static GPDF_Result keep(
    GPDF_Doc * doc, const void * text, size_t length, const char ** out) {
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

/* A text string entry; NULL where there is none. */
static GPDF_Result text_entry(GPDF_Doc * doc, const GPDF_Object * dictionary,
    const char * key, const char ** out) {
  const GPDF_Object * value = NULL;
  size_t length = 0;
  GPDF_Result result = gpdf_doc_entry_of(doc, dictionary, key, &value);

  *out = NULL;
  return result == GPDF_OK && TYPE(value) == GPDF_OBJECT_STRING
      ? gpdf_doc_text(doc, value, out, &length)
      : result;
}

static GPDF_Result name_entry(GPDF_Doc * doc, const GPDF_Object * dictionary,
    const char * key, const char ** out) {
  const GPDF_Object * value = NULL;
  const uint8_t * bytes = NULL;
  size_t length = 0;
  GPDF_Result result = gpdf_doc_entry_of(doc, dictionary, key, &value);

  *out = NULL;
  return result == GPDF_OK &&
          gpdf_object_name(value, &bytes, &length) == GPDF_OK
      ? keep(doc, bytes, length, out)
      : result;
}

static GPDF_Result date_entry(GPDF_Doc * doc, const GPDF_Object * dictionary,
    const char * key, const char ** out) {
  const char * text = NULL;
  gpdf_Date date;
  char written[GPDF_DATE_BYTES];
  GPDF_Result result = text_entry(doc, dictionary, key, &text);

  *out = text;
  if (result == GPDF_OK && text &&
      gpdf_date_from_pdf(text, strlen(text), &date)) {
    gpdf_date_to_xmp(&date, written);
    result = keep(doc, written, strlen(written), out);
  }
  return result;
}

/* The stream of a file specification, and what refers to it. */
static GPDF_Result embedded(GPDF_Doc * doc, const GPDF_Object * spec,
    const GPDF_Object ** stream, GPDF_Ref * ref) {
  static const char * const KEYS[] = {"UF", "F", "Unix", "Mac", "DOS"};
  const GPDF_Object * files = NULL;
  GPDF_Result result = gpdf_doc_entry_of(doc, spec, "EF", &files);

  *stream = doc->null;
  ref->number = 0;
  ref->generation = 0;
  for (size_t i = 0; result == GPDF_OK && i < 5 && !ref->number; i++) {
    const GPDF_Object * written = gpdf_dictionary_find(files, KEYS[i]);
    const GPDF_Object * value = NULL;
    GPDF_Ref named = {0, 0};
    if (gpdf_object_reference(written, &named) != GPDF_OK) {
      continue;
    }
    result = gpdf_doc_reach(doc, written, &value);
    if (result == GPDF_OK && TYPE(value) == GPDF_OBJECT_STREAM) {
      *stream = value;
      *ref = named;
    }
  }
  return result;
}

static bool listed(const gpdf_Features * f, GPDF_Ref stream, GPDF_Ref spec) {
  for (size_t i = 0; i < f->file_count; i++) {
    if ((stream.number && f->files[i].info.stream.number == stream.number) ||
        (spec.number && f->files[i].spec.number == spec.number)) {
      return true;
    }
  }
  return false;
}

/* List what a file specification says, unless it is listed already. */
static GPDF_Result list(GPDF_Doc * doc, GPDF_AttachmentSource source,
    const GPDF_Object * written, const GPDF_Object * key, size_t page,
    GPDF_Ref owner) {
  gpdf_Features * f = doc->features;
  const GPDF_Object * spec = NULL;
  const GPDF_Object * stream = NULL;
  const GPDF_Object * parameters = NULL;
  const GPDF_Object * value = NULL;
  const uint8_t * bytes = NULL;
  size_t length = 0;
  int64_t size = 0;
  gpdf_File file = {0};
  GPDF_Attachment * info = &file.info;
  GPDF_Result result = gpdf_doc_reach(doc, written, &spec);

  (void)gpdf_object_reference(written, &file.spec);
  info->source = source;
  info->page = page;
  info->owner = owner;
  if (result != GPDF_OK) {
    return result;
  }
  /* A string is the name of a file elsewhere (7.11.2). */
  if (TYPE(spec) != GPDF_OBJECT_DICTIONARY &&
      TYPE(spec) != GPDF_OBJECT_STRING) {
    return gpdf_doc_fault(doc, GPDF_DIAG_TREE_BROKEN);
  }
  result = embedded(doc, spec, &stream, &info->stream);
  /* The tree names files; elsewhere the same one again adds nothing. */
  if (result != GPDF_OK ||
      (source != GPDF_ATTACHMENT_NAMED &&
          listed(f, info->stream, file.spec))) {
    return result;
  }
  if (TYPE(spec) == GPDF_OBJECT_STRING) {
    result = gpdf_doc_text(doc, spec, &info->name, &length);
  } else {
    result = text_entry(doc, spec, "UF", &info->name);
    if (result == GPDF_OK && !info->name) {
      result = text_entry(doc, spec, "F", &info->name);
    }
  }
  if (result == GPDF_OK && !info->name) {
    result = keep(doc, "", 0, &info->name);
  }
  if (result == GPDF_OK && key) {
    result = gpdf_doc_text(doc, key, &info->key, &length);
    if (result == GPDF_OK) {
      result = gpdf_object_copy(doc->features->arena, key, 0, &file.key);
    }
  }
  if (result == GPDF_OK) {
    result = text_entry(doc, spec, "Desc", &info->description);
  }
  if (result == GPDF_OK) {
    result = name_entry(doc, spec, "AFRelationship", &info->relationship);
  }
  if (result == GPDF_OK) {
    result = name_entry(doc, stream, "Subtype", &info->type);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, stream, "Params", &parameters);
  }
  if (result == GPDF_OK) {
    result = date_entry(doc, parameters, "CreationDate", &info->created);
  }
  if (result == GPDF_OK) {
    result = date_entry(doc, parameters, "ModDate", &info->modified);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, parameters, "Size", &value);
  }
  if (result == GPDF_OK && gpdf_object_integer(value, &size) == GPDF_OK &&
      size >= 0) {
    info->size = (uint64_t)size;
    info->has_size = true;
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, parameters, "CheckSum", &value);
  }
  if (result == GPDF_OK &&
      gpdf_object_string(value, &bytes, &length) == GPDF_OK &&
      length == sizeof info->checksum) {
    memcpy(info->checksum, bytes, length);
    info->has_checksum = true;
  }
  if (result == GPDF_OK && f->file_count >= doc->limits.max_objects) {
    return gpdf_doc_refuse(
        doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_ENTRIES, 0);
  }
  if (result == GPDF_OK) {
    result = gpdf_grow(
        doc, &f->files, &f->file_capacity, f->file_count, sizeof *f->files);
  }
  if (result == GPDF_OK) {
    f->files[f->file_count++] = file;
  }
  return result;
}

static GPDF_Result named(GPDF_Doc * doc, void * context,
    const GPDF_Object * key, const GPDF_Object * value) {
  (void)context;
  return TYPE(key) == GPDF_OBJECT_STRING
      ? list(doc, GPDF_ATTACHMENT_NAMED, value, key, SIZE_MAX,
            (GPDF_Ref){0, 0})
      : gpdf_doc_fault(doc, GPDF_DIAG_TREE_BROKEN);
}

static GPDF_Result associated(GPDF_Doc * doc, const GPDF_Object * owner,
    GPDF_Ref ref, size_t page) {
  const GPDF_Object * files = NULL;
  GPDF_Result result = gpdf_doc_entry_of(doc, owner, "AF", &files);

  for (size_t i = 0; result == GPDF_OK && i < gpdf_array_count(files); i++) {
    result = list(doc, GPDF_ATTACHMENT_ASSOCIATED, gpdf_array_get(files, i),
        NULL, page, ref);
  }
  return result;
}

/* An `/AF` met anywhere else; the catalog's and the pages' are listed by then,
 * and listing them again adds nothing. */
static GPDF_Result anywhere(GPDF_Doc * doc, void * context,
    GPDF_Arena * arena, GPDF_Ref owner, const GPDF_Object * dictionary,
    const GPDF_Object ** value, bool * drop) {
  const GPDF_Object * files = NULL;
  GPDF_Result result = gpdf_doc_reach(doc, *value, &files);
  (void)context;
  (void)arena;
  (void)dictionary;
  (void)drop;

  for (size_t i = 0; result == GPDF_OK && i < gpdf_array_count(files); i++) {
    result = list(doc, GPDF_ATTACHMENT_ASSOCIATED, gpdf_array_get(files, i),
        NULL, SIZE_MAX, owner);
  }
  return result;
}

static GPDF_Result annotations(
    GPDF_Doc * doc, const GPDF_Object * page, size_t index) {
  const GPDF_Object * list_of = NULL;
  GPDF_Result result = gpdf_doc_entry_of(doc, page, "Annots", &list_of);

  for (size_t i = 0; result == GPDF_OK && i < gpdf_array_count(list_of);
      i++) {
    const GPDF_Object * annotation = NULL;
    const GPDF_Object * spec;
    result = gpdf_doc_reach(doc, gpdf_array_get(list_of, i), &annotation);
    spec = gpdf_dictionary_find(annotation, "FS");
    if (result == GPDF_OK && spec &&
        gpdf_name_is(
            gpdf_dictionary_find(annotation, "Subtype"), "FileAttachment")) {
      GPDF_Ref owner = {0, 0};
      (void)gpdf_object_reference(gpdf_array_get(list_of, i), &owner);
      result =
          list(doc, GPDF_ATTACHMENT_ANNOTATION, spec, NULL, index, owner);
    }
  }
  return result;
}

static GPDF_Result collect(GPDF_Doc * doc) {
  gpdf_Features * f = NULL;
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * names = NULL;
  const GPDF_Object * tree = NULL;
  GPDF_Result result;

  {
    GPDF_Result open = gpdf_doc_check_open(doc);
    if (open != GPDF_OK) {
      return open;
    }
  }
  result = gpdf_doc_features(doc, &f);
  if (result != GPDF_OK || f->have_files) {
    return result;
  }
  result = gpdf_doc_page_tree(doc, &f);
  if (result == GPDF_OK) {
    result = gpdf_doc_catalog(doc, &catalog);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, catalog, "Names", &names);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, names, "EmbeddedFiles", &tree);
  }
  f->file_count = 0;
  if (result == GPDF_OK && TYPE(tree) == GPDF_OBJECT_DICTIONARY) {
    result = gpdf_doc_tree(doc, tree, "Names", named, NULL);
  }
  if (result == GPDF_OK) {
    GPDF_Ref root = {0, 0};
    (void)gpdf_object_reference(
        gpdf_dictionary_find(doc->trailer, "Root"), &root);
    result = associated(doc, catalog, root, SIZE_MAX);
  }
  /* All the associations before any annotation, as the header says. */
  for (size_t i = 0; result == GPDF_OK && i < f->page_count; i++) {
    gpdf_PageEntry page;
    result = gpdf_doc_page_entry(doc, f, i, &page);
    if (result == GPDF_OK) {
      result = associated(doc, page.dictionary, page.ref, i);
    }
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_walk_associates(doc, anywhere, NULL, false);
  }
  /* The walk reads the whole document, and the tree of pages with it. */
  if (result == GPDF_OK) {
    result = gpdf_doc_page_tree(doc, &f);
  }
  for (size_t i = 0; result == GPDF_OK && i < f->page_count; i++) {
    gpdf_PageEntry page;
    result = gpdf_doc_page_entry(doc, f, i, &page);
    if (result == GPDF_OK) {
      result = annotations(doc, page.dictionary, i);
    }
  }
  f->have_files = result == GPDF_OK;
  return result;
}

GPDF_Result gpdf_doc_attachment_count(GPDF_Doc * doc, size_t * out) {
  GPDF_Result result;
  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  result = collect(doc);
  if (result == GPDF_OK) {
    *out = doc->features->file_count;
  }
  return result;
}

GPDF_Result gpdf_doc_attachment(
    GPDF_Doc * doc, size_t index, GPDF_Attachment * out) {
  GPDF_Result result;
  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  result = collect(doc);
  if (result == GPDF_OK && index >= doc->features->file_count) {
    result = GPDF_ERR_INVALID;
  }
  if (result == GPDF_OK) {
    *out = doc->features->files[index].info;
  }
  return result;
}

GPDF_Result gpdf_doc_attachment_data(
    GPDF_Doc * doc, size_t index, GPDF_Decoded * out) {
  GPDF_Attachment file;
  const GPDF_Object * stream = NULL;
  GPDF_Result result;

  if (!out) {
    return GPDF_ERR_INVALID;
  }
  result = gpdf_doc_attachment(doc, index, &file);
  if (result == GPDF_OK && !file.stream.number) {
    result = GPDF_ERR_INVALID;
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_check_attachments(doc);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_resolve(doc, file.stream, &stream);
  }
  return result == GPDF_OK ? gpdf_doc_stream_decode(doc, stream, out)
                           : result;
}

GPDF_Result gpdf_doc_is_portfolio(GPDF_Doc * doc, bool * out) {
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * collection = NULL;
  GPDF_Result result;

  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  {
    GPDF_Result open = gpdf_doc_check_open(doc);
    if (open != GPDF_OK) {
      return open;
    }
  }
  result = gpdf_doc_catalog(doc, &catalog);
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, catalog, "Collection", &collection);
  }
  if (result == GPDF_OK) {
    *out = TYPE(collection) == GPDF_OBJECT_DICTIONARY;
  }
  return result;
}

/* ---- The name tree ----------------------------------------------------- */

typedef struct Pair {
  const GPDF_Object * key;
  const GPDF_Object * value;
} Pair;

typedef struct Pairs {
  Pair * items;
  size_t count;
  size_t capacity;
} Pairs;

static int compare_pairs(const void * a, const void * b) {
  const GPDF_Object * x = ((const Pair *)a)->key;
  const GPDF_Object * y = ((const Pair *)b)->key;
  size_t n = x->as.text.length < y->as.text.length ? x->as.text.length
                                                   : y->as.text.length;
  int order = n ? memcmp(x->as.text.bytes, y->as.text.bytes, n) : 0;
  return order ? order
               : (x->as.text.length > y->as.text.length) -
          (x->as.text.length < y->as.text.length);
}

static GPDF_Result add_pair(GPDF_Doc * doc, Pairs * pairs,
    const GPDF_Object * key, const GPDF_Object * value) {
  GPDF_Result result = gpdf_grow(doc, &pairs->items, &pairs->capacity,
      pairs->count, sizeof *pairs->items);
  if (result == GPDF_OK) {
    pairs->items[pairs->count].key = key;
    pairs->items[pairs->count++].value = value;
  }
  return result;
}

static GPDF_Result gather(GPDF_Doc * doc, void * context,
    const GPDF_Object * key, const GPDF_Object * value) {
  return TYPE(key) == GPDF_OBJECT_STRING ? add_pair(doc, context, key, value)
                                         : GPDF_OK;
}

/* The tree as it is, and the dictionary of the catalog that holds it. */
static GPDF_Result read_tree(
    GPDF_Doc * doc, const GPDF_Object ** names, Pairs * pairs) {
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * tree = NULL;
  GPDF_Result result = gpdf_doc_catalog(doc, &catalog);

  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, catalog, "Names", names);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, *names, "EmbeddedFiles", &tree);
  }
  if (result == GPDF_OK && TYPE(tree) == GPDF_OBJECT_DICTIONARY) {
    result = gpdf_doc_tree(doc, tree, "Names", gather, pairs);
  }
  return result;
}

/* Write the pairs as a tree of one node; with none, take the tree away. */
static GPDF_Result write_tree(GPDF_Doc * doc, GPDF_Arena * arena,
    const GPDF_Object * names, Pairs * pairs) {
  static const char * const TREE[1] = {"EmbeddedFiles"};
  static const char * const NAMES[1] = {"Names"};
  const GPDF_Object ** flat = NULL;
  const GPDF_Object * node = NULL;
  const GPDF_Object * holder = NULL;
  GPDF_Result result = GPDF_OK;

  if (pairs->count) {
    const GPDF_Object * array = NULL;
    qsort(pairs->items, pairs->count, sizeof *pairs->items, compare_pairs);
    flat = doc->allocator->malloc_fn(
        doc->allocator->ctx, pairs->count * 2 * sizeof *flat);
    if (!flat) {
      return GPDF_ERR_OOM;
    }
    for (size_t i = 0; i < pairs->count; i++) {
      flat[2 * i] = pairs->items[i].key;
      flat[2 * i + 1] = pairs->items[i].value;
    }
    result = gpdf_object_new_array(arena, flat, pairs->count * 2, &array);
    if (result == GPDF_OK) {
      result =
          gpdf_dictionary_with(doc, arena, NULL, NAMES, &array, 1, &node);
    }
    doc->allocator->free_fn(doc->allocator->ctx, (void *)flat);
  }
  if (result == GPDF_OK) {
    result =
        gpdf_dictionary_with(doc, arena, names, TREE, &node, 1, &holder);
  }
  if (result == GPDF_OK) {
    static const char * const KEY[1] = {"Names"};
    result = gpdf_doc_edit_catalog(doc, arena, KEY, &holder, 1);
  }
  return result;
}

/* ---- Attaching --------------------------------------------------------- */

typedef struct Entries {
  const char * keys[8];
  const GPDF_Object * values[8];
  size_t count;
  GPDF_Arena * arena;
  GPDF_Doc * doc;
  GPDF_Result result; /* The first failure. */
} Entries;

static void put(Entries * e, const char * key, GPDF_Result made,
    const GPDF_Object * value) {
  if (e->result == GPDF_OK) {
    e->result = made;
  }
  if (e->result == GPDF_OK) {
    e->keys[e->count] = key;
    e->values[e->count++] = value;
  }
}

static void put_name(Entries * e, const char * key, const char * name) {
  const GPDF_Object * value = NULL;
  if (name) {
    GPDF_Result made =
        gpdf_object_new_name(e->arena, name, strlen(name), &value);
    put(e, key, made, value);
  }
}

static void put_text(Entries * e, const char * key, const char * text) {
  const GPDF_Object * value = NULL;
  if (text) {
    GPDF_Result made =
        gpdf_text_object(e->doc, e->arena, text, strlen(text), &value);
    put(e, key, made, value);
  }
}

static void put_date(Entries * e, const char * key, const char * text) {
  gpdf_Date date;
  char written[GPDF_DATE_BYTES];
  if (!text) {
    return;
  }
  if (!gpdf_date_from_xmp(text, strlen(text), &date)) {
    put(e, key, GPDF_ERR_INVALID, NULL);
    return;
  }
  gpdf_date_to_pdf(&date, written);
  put_text(e, key, written);
}

static const GPDF_Object * made(Entries * e) {
  const GPDF_Object * dictionary = NULL;
  if (e->result == GPDF_OK) {
    e->result = gpdf_dictionary_with(e->doc, e->arena, NULL, e->keys,
        e->values, e->count, &dictionary);
  }
  return dictionary;
}

/* Add the file specification to the document's `/AF`. */
static GPDF_Result associate(
    GPDF_Doc * doc, GPDF_Arena * arena, const GPDF_Object * reference) {
  static const char * const KEY[1] = {"AF"};
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * had = NULL;
  const GPDF_Object ** items = NULL;
  const GPDF_Object * array = NULL;
  size_t count = 0;
  GPDF_Result result = gpdf_doc_catalog(doc, &catalog);

  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, catalog, "AF", &had);
  }
  if (result != GPDF_OK) {
    return result;
  }
  count = gpdf_array_count(had);
  items = doc->allocator->malloc_fn(
      doc->allocator->ctx, (count + 1) * sizeof *items);
  if (!items) {
    return GPDF_ERR_OOM;
  }
  for (size_t i = 0; i < count; i++) {
    items[i] = gpdf_array_get(had, i);
  }
  items[count] = reference;
  result = gpdf_object_new_array(arena, items, count + 1, &array);
  doc->allocator->free_fn(doc->allocator->ctx, (void *)items);
  return result == GPDF_OK
      ? gpdf_doc_edit_catalog(doc, arena, KEY, &array, 1)
      : result;
}

GPDF_Result gpdf_doc_file_specification(
    GPDF_Doc * doc, const GPDF_AttachmentFile * file, GPDF_Ref * out) {
  GPDF_Arena * arena = NULL;
  Entries parameters = {.doc = doc};
  Entries stream = {.doc = doc};
  Entries spec = {.doc = doc};
  Entries ef = {.doc = doc};
  const GPDF_Object * value = NULL;
  const GPDF_Object * object = NULL;
  const GPDF_Object * reference = NULL;
  uint8_t checksum[16];
  GPDF_Ref data_ref = {0, 0};
  GPDF_Result result;

  if (!file->name || !*file->name || (!file->data && file->length)) {
    return GPDF_ERR_INVALID;
  }
  if (file->length > doc->limits.max_stream_bytes) {
    return gpdf_doc_refuse(doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_STREAM, 0);
  }
  result = gpdf_arena_create(doc->allocator, &arena);
  parameters.arena = stream.arena = spec.arena = ef.arena = arena;
  /* Everything is made before anything is changed. */
  if (result == GPDF_OK &&
      gsec_md5(file->data ? file->data : "", file->length, checksum) !=
          GSEC_OK) {
    result = GPDF_ERR_INVALID;
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_integer(arena, (int64_t)file->length, &value);
    put(&parameters, "Size", result, value);
    result = gpdf_object_new_string(arena, checksum, sizeof checksum, &value);
    put(&parameters, "CheckSum", result, value);
    put_date(&parameters, "CreationDate", file->created);
    put_date(&parameters, "ModDate", file->modified);
    put_name(&stream, "Type", "EmbeddedFile");
    put_name(&stream, "Subtype", file->type);
    value = made(&parameters);
    put(&stream, "Params", parameters.result, value);
    put_name(&spec, "Type", "Filespec");
    put_text(&spec, "F", file->name);
    put_text(&spec, "UF", file->name);
    put_text(&spec, "Desc", file->description);
    put_name(&spec, "AFRelationship", file->relationship);
    value = made(&stream);
    result = stream.result != GPDF_OK ? stream.result : spec.result;
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_stream(
        arena, value, file->data, file->length, &object);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_add(doc, object, &data_ref);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_reference(arena, data_ref, &reference);
    put(&ef, "F", result, reference);
    put(&ef, "UF", result, reference);
    value = made(&ef);
    put(&spec, "EF", ef.result, value);
    object = made(&spec);
    result = spec.result;
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_add(doc, object, out);
  }
  gpdf_arena_destroy(arena);
  return result;
}

GPDF_Result gpdf_doc_attach(GPDF_Doc * doc, const GPDF_AttachmentFile * file) {
  GPDF_Arena * arena = NULL;
  Pairs pairs = {0};
  const GPDF_Object * names = NULL;
  const GPDF_Object * key = NULL;
  const GPDF_Object * reference = NULL;
  GPDF_Ref spec_ref = {0, 0};
  GPDF_Result result;

  if (!doc || !file || !file->name || !*file->name ||
      (!file->data && file->length)) {
    return GPDF_ERR_INVALID;
  }
  {
    GPDF_Result open = gpdf_doc_check_open(doc);
    if (open != GPDF_OK) {
      return open;
    }
  }
  if (file->length > doc->limits.max_stream_bytes) {
    return gpdf_doc_refuse(doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_STREAM, 0);
  }
  result = gpdf_arena_create(doc->allocator, &arena);
  if (result == GPDF_OK) {
    result = gpdf_text_object(
        doc, arena, file->name, strlen(file->name), &key);
  }
  if (result == GPDF_OK) {
    result = read_tree(doc, &names, &pairs);
  }
  /* By text: one name can be written in two ways. */
  for (size_t i = 0; result == GPDF_OK && i < pairs.count; i++) {
    char * text = NULL;
    size_t length = 0;
    const uint8_t * bytes = NULL;
    size_t count = 0;
    (void)gpdf_object_string(pairs.items[i].key, &bytes, &count);
    result =
        gpdf_text_decode(doc->allocator, bytes, count, &text, &length);
    if (result == GPDF_OK) {
      if (length == strlen(file->name) && !memcmp(text, file->name, length)) {
        gpdf_diagnostics_add(doc->diagnostics, GPDF_DIAG_COLLISION, 0);
        result = GPDF_ERR_INVALID;
      }
      doc->allocator->free_fn(doc->allocator->ctx, text);
    }
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_file_specification(doc, file, &spec_ref);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_reference(arena, spec_ref, &reference);
  }
  if (result == GPDF_OK) {
    result = add_pair(doc, &pairs, key, reference);
  }
  if (result == GPDF_OK) {
    result = write_tree(doc, arena, names, &pairs);
  }
  if (result == GPDF_OK && file->relationship) {
    result = associate(doc, arena, reference);
  }
  doc->allocator->free_fn(doc->allocator->ctx, pairs.items);
  gpdf_arena_destroy(arena);
  return result;
}

/* ---- Detaching --------------------------------------------------------- */

/* What is being taken out. */
typedef struct Gone {
  GPDF_Ref stream; /* Its bytes, or number 0. */
  GPDF_Ref spec;   /* Its specification where it has no bytes. */
  bool shared;     /* Another name of the tree holds the same. */
} Gone;

static GPDF_Result is_gone(GPDF_Doc * doc, const GPDF_Object * written,
    const Gone * gone, bool * out) {
  const GPDF_Object * spec = NULL;
  const GPDF_Object * stream = NULL;
  GPDF_Ref ref = {0, 0};
  GPDF_Ref held = {0, 0};
  GPDF_Result result = gpdf_doc_reach(doc, written, &spec);

  (void)gpdf_object_reference(written, &ref);
  if (result == GPDF_OK) {
    result = embedded(doc, spec, &stream, &held);
  }
  *out = (ref.number && ref.number == gone->spec.number) ||
      (!gone->shared && held.number && held.number == gone->stream.number);
  return result;
}

/*
 * The array under `key` of a dictionary without the items that hold what is
 * gone.  `*changed` says whether any was taken out, and `*out` is then the
 * array, or NULL where nothing is left of it.  An item's specification is itself for `/AF`, and its `/FS`
 * for an annotation.
 */
static GPDF_Result without(GPDF_Doc * doc, GPDF_Arena * arena,
    const GPDF_Object * owner, const char * key, const Gone * gone,
    bool * changed, const GPDF_Object ** out) {
  bool annotations_of = !strcmp(key, "Annots");
  const GPDF_Object * had = NULL;
  const GPDF_Object ** items = NULL;
  size_t count;
  size_t kept = 0;
  GPDF_Result result = gpdf_doc_entry_of(doc, owner, key, &had);

  *out = NULL;
  *changed = false;
  count = gpdf_array_count(had);
  if (result != GPDF_OK || !count) {
    return result;
  }
  items = doc->allocator->malloc_fn(
      doc->allocator->ctx, count * sizeof *items);
  if (!items) {
    return GPDF_ERR_OOM;
  }
  for (size_t i = 0; result == GPDF_OK && i < count; i++) {
    const GPDF_Object * item = gpdf_array_get(had, i);
    const GPDF_Object * spec = item;
    bool drop = false;
    if (annotations_of) {
      const GPDF_Object * annotation = NULL;
      result = gpdf_doc_reach(doc, item, &annotation);
      spec = gpdf_name_is(gpdf_dictionary_find(annotation, "Subtype"),
                 "FileAttachment")
          ? gpdf_dictionary_find(annotation, "FS")
          : NULL;
    }
    if (result == GPDF_OK && spec) {
      result = is_gone(doc, spec, gone, &drop);
    }
    if (result == GPDF_OK && !drop) {
      items[kept++] = item;
    }
  }
  *changed = result == GPDF_OK && kept < count;
  if (*changed && kept) {
    result = gpdf_object_new_array(arena, items, kept, out);
  }
  doc->allocator->free_fn(doc->allocator->ctx, (void *)items);
  return result;
}

/* An `/AF` met anywhere, without what is gone. */
static GPDF_Result disassociate(GPDF_Doc * doc, void * context,
    GPDF_Arena * arena, GPDF_Ref owner, const GPDF_Object * dictionary,
    const GPDF_Object ** value, bool * drop) {
  const GPDF_Object * out = NULL;
  bool changed = false;
  GPDF_Result result =
      without(doc, arena, dictionary, "AF", context, &changed, &out);
  (void)owner;

  if (result == GPDF_OK && changed) {
    *drop = !out;
    if (out) {
      *value = out;
    }
  }
  return result;
}

/* Give each inline page holding what is going an object of its own, so that
 * it can be changed. */
static GPDF_Result own_inline(
    GPDF_Doc * doc, GPDF_Arena * arena, const Gone * gone) {
  size_t count = 1;
  GPDF_Result result = GPDF_OK;

  for (size_t i = 0; result == GPDF_OK && i < count; i++) {
    gpdf_Features * f = NULL;
    gpdf_Features * held = NULL;
    gpdf_PageEntry page;
    const GPDF_Object * array = NULL;
    bool taken = false;
    /* Each page made an object forgets the walk of the tree. */
    result = gpdf_doc_page_tree(doc, &f);
    if (result != GPDF_OK || i >= f->page_count) {
      break;
    }
    count = f->page_count;
    result = gpdf_doc_page_entry(doc, f, i, &page);
    if (result == GPDF_OK && !page.ref.number) {
      result =
          without(doc, arena, page.dictionary, "Annots", gone, &taken, &array);
      if (result == GPDF_OK && taken) {
        result = gpdf_doc_page_own(doc, i, &held);
        gpdf_doc_page_owned(doc, held);
      }
    }
  }
  return result;
}

GPDF_Result gpdf_doc_detach(GPDF_Doc * doc, size_t index) {
  GPDF_Arena * arena = NULL;
  gpdf_File file;
  Gone gone = {{0, 0}, {0, 0}, false};
  Pairs pairs = {0};
  const GPDF_Object * names = NULL;
  const GPDF_Object * array = NULL;
  GPDF_Ref * refs = NULL;
  size_t page_count = 0;
  size_t kept = 0;
  bool taken = false;
  GPDF_Result result;

  if (!doc) {
    return GPDF_ERR_INVALID;
  }
  result = collect(doc);
  if (result == GPDF_OK && index >= doc->features->file_count) {
    result = GPDF_ERR_INVALID;
  }
  if (result != GPDF_OK) {
    return result;
  }
  file = doc->features->files[index];
  gone.stream = file.info.stream;
  gone.spec = file.spec;
  for (size_t i = 0; i < doc->features->file_count; i++) {
    const gpdf_File * other = &doc->features->files[i];
    gone.shared = gone.shared ||
        (i != index && other->info.source == GPDF_ATTACHMENT_NAMED &&
            gone.stream.number &&
            other->info.stream.number == gone.stream.number);
  }
  result = gpdf_arena_create(doc->allocator, &arena);
  /* The key outlives the features, which the first change forgets. */
  if (result == GPDF_OK && file.key) {
    result = gpdf_object_copy(arena, file.key, 0, &file.key);
  }
  /* First: a page that cannot be made an object refuses the whole. */
  if (result == GPDF_OK) {
    result = own_inline(doc, arena, &gone);
  }
  if (result == GPDF_OK) {
    result = read_tree(doc, &names, &pairs);
  }
  for (size_t i = 0; result == GPDF_OK && i < pairs.count; i++) {
    bool drop = false;
    result = is_gone(doc, pairs.items[i].value, &gone, &drop);
    if (file.key) {
      drop = drop || !compare_pairs(&pairs.items[i], &(Pair){file.key, NULL});
    }
    if (result == GPDF_OK && !drop) {
      pairs.items[kept++] = pairs.items[i];
    }
  }
  if (result == GPDF_OK && kept < pairs.count) {
    pairs.count = kept;
    result = write_tree(doc, arena, names, &pairs);
  }
  /* Before the pages are read: a page written inside its parent can lose an
   * association this way, though not an annotation. */
  if (result == GPDF_OK) {
    result = gpdf_doc_walk_associates(doc, disassociate, &gone, true);
  }
  /* The pages, listed first: each change forgets the walk of the tree. */
  if (result == GPDF_OK) {
    gpdf_Features * f = NULL;
    result = gpdf_doc_page_tree(doc, &f);
    if (result == GPDF_OK) {
      page_count = f->page_count;
      refs = doc->allocator->malloc_fn(
          doc->allocator->ctx, (page_count + 1) * sizeof *refs);
      result = refs ? GPDF_OK : GPDF_ERR_OOM;
    }
    for (size_t i = 0; result == GPDF_OK && i < page_count; i++) {
      gpdf_PageEntry page;
      result = gpdf_doc_page_entry(doc, f, i, &page);
      refs[i] = result == GPDF_OK ? page.ref : (GPDF_Ref){0, 0};
    }
  }
  for (size_t i = 0; result == GPDF_OK && i < page_count; i++) {
    static const char * const KEYS[1] = {"Annots"};
    for (int once = 0; result == GPDF_OK && !once; once++) {
      const GPDF_Object * page = NULL;
      const GPDF_Object * changed = NULL;
      /* A page written inside its parent has no object to change. */
      if (!refs[i].number) {
        continue;
      }
      result = gpdf_doc_resolve(doc, refs[i], &page);
      if (result == GPDF_OK) {
        result = without(doc, arena, page, KEYS[0], &gone, &taken, &array);
      }
      if (result == GPDF_OK && taken) {
        result = gpdf_dictionary_with(
            doc, arena, page, KEYS, &array, 1, &changed);
        if (result == GPDF_OK) {
          result = gpdf_doc_set(doc, refs[i], changed);
        }
      }
    }
  }
  if (result == GPDF_OK && !gone.shared && gone.stream.number) {
    result = gpdf_doc_delete(doc, gone.stream);
  }
  if (result == GPDF_OK && gone.spec.number) {
    result = gpdf_doc_delete(doc, gone.spec);
  }
  doc->allocator->free_fn(doc->allocator->ctx, refs);
  doc->allocator->free_fn(doc->allocator->ctx, pairs.items);
  gpdf_arena_destroy(arena);
  return result;
}
