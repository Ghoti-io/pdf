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
 * @file save.c
 *
 * The full rewrite.  Two passes: the first follows references from the trailer
 * and numbers what it reaches, breadth first, and the second writes those
 * numbers in order.  Both write every object with the same function, the first
 * to nowhere, so that they cannot disagree about what is reached.
 */

#include "../filter/encode.h"
#include "../object/internal.h"
#include "doc.h"

#include <ghoti.io/pdf/encode.h>
#include <ghoti.io/pdf/save.h>
#include <ghoti.io/security/sha256.h>

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* The objects one object stream takes. */
#define PER_STREAM 100u
/* How often the cache is emptied before a save gives up on a full one. */
#define TRIMS 16u
/* What is gathered before `write` is called. */
#define CHUNK 65536u
/* Streams shorter than this are not worth compressing. */
#define WORTH_COMPRESSING 64u
/* A table gives an offset ten digits. */
#define TABLE_OFFSET_MAX 9999999999u

typedef struct Item {
  GPDF_Ref ref;
  const GPDF_Object * direct; /* `/Root` or `/Info` written in the trailer. */
} Item;

/* Where an object went. */
typedef struct Place {
  uint64_t at;     /* Its offset, or the number of its object stream. */
  uint32_t index;  /* Its place in that stream. */
  uint8_t in_stream;
} Place;

typedef struct Save {
  GPDF_Doc * doc;
  const GPDF_Allocator * allocator;
  GPDF_SaveOptions options;
  GPDF_Write write;
  void * context;

  Item * items; /* Object n is items[n - 1]. */
  size_t count;
  size_t capacity;
  uint32_t * numbers; /* The new number of each slot, or 0. */
  uint32_t root;
  uint32_t info;
  unsigned trims;
  bool signed_;
  bool streams; /* Object streams and a cross-reference stream. */

  gpdf_Text body;  /* The object being written. */
  gpdf_Text chunk; /* Waiting for `write`. */
  uint64_t offset; /* Bytes given to `chunk`. */
  GSEC_Sha256 sha;
  bool hashing;

  Place * places; /* By new number. */
  gpdf_Text pairs;  /* The object stream being filled. */
  gpdf_Text packed;
  uint32_t packed_count;
  uint32_t stream_count;
} Save;

/* ---- Reading, with the cache emptied when it fills ---------------------- */

static GPDF_Result read_object(
    Save * s, GPDF_Ref ref, const GPDF_Object ** out) {
  /* Emptied before it is full, so that a save reports no limit it got past. */
  if (s->trims < TRIMS &&
      gpdf_doc_cached_bytes(s->doc) >=
          s->doc->limits.max_cache_bytes / 4 * 3) {
    GPDF_Result result = gpdf_doc_trim(s->doc);
    if (result != GPDF_OK) {
      return result;
    }
    s->trims++;
  }
  return gpdf_doc_resolve(s->doc, ref, out);
}

/* The object numbered `n`, or the null object where it cannot be read. */
static GPDF_Result fetch(
    Save * s, size_t n, bool report, const GPDF_Object ** out) {
  Item item = s->items[n - 1];
  GPDF_Result result;

  if (item.direct) {
    *out = item.direct;
    return GPDF_OK;
  }
  result = read_object(s, item.ref, out);
  if (result == GPDF_ERR_CORRUPT && !s->doc->strict) {
    if (report) {
      gpdf_diagnostics_add(
          s->doc->diagnostics, GPDF_DIAG_SAVE_OBJECT_LOST, 0);
    }
    *out = s->doc->null;
    return GPDF_OK;
  }
  return result;
}

/* ---- Numbering ---------------------------------------------------------- */

static GPDF_Result add_item(
    Save * s, GPDF_Ref ref, const GPDF_Object * direct, uint32_t * number) {
  if (s->count == s->capacity) {
    size_t grown = s->capacity ? s->capacity * 2 : 64;
    Item * moved = s->allocator->realloc_fn(
        s->allocator->ctx, s->items, grown * sizeof *moved);
    if (!moved) {
      return GPDF_ERR_OOM;
    }
    s->items = moved;
    s->capacity = grown;
  }
  s->items[s->count].ref = ref;
  s->items[s->count].direct = direct;
  *number = (uint32_t)++s->count;
  return GPDF_OK;
}

/* The slot of what a reference names, or `slot_count` for nothing. */
static size_t named(const Save * s, GPDF_Ref ref) {
  size_t slot = gpdf_doc_slot(s->doc, ref.number);
  const gpdf_Slot * found;

  if (slot == s->doc->slot_count) {
    return slot;
  }
  found = &s->doc->slots[slot];
  return found->kind == GPDF_ENTRY_FREE ||
          ref.generation !=
              (found->kind == GPDF_ENTRY_OFFSET ? found->generation : 0)
      ? s->doc->slot_count
      : slot;
}

/* The new number of what a reference names; 0 for nothing, which is null. */
static GPDF_Result reach(Save * s, GPDF_Ref ref, uint32_t * number) {
  size_t slot = named(s, ref);

  *number = 0;
  if (slot == s->doc->slot_count) {
    return GPDF_OK;
  }
  if (!s->numbers[slot]) {
    GPDF_Result result = add_item(s, ref, NULL, &s->numbers[slot]);
    if (result != GPDF_OK) {
      return result;
    }
  }
  *number = s->numbers[slot];
  return GPDF_OK;
}

/* ---- One object --------------------------------------------------------- */

static GPDF_Result emit_body(
    void * context, const void * bytes, size_t length) {
  Save * s = context;
  return gpdf_text_append(&s->body, bytes, length);
}

static GPDF_Result emit_reference(void * context, GPDF_Ref ref) {
  Save * s = context;
  uint32_t number;
  char text[24];
  GPDF_Result result = reach(s, ref, &number);
  if (result != GPDF_OK) {
    return result;
  }
  if (!number) {
    return emit_body(s, "null", 4);
  }
  return emit_body(s, text,
      (size_t)snprintf(text, sizeof text, "%lu 0 R", (unsigned long)number));
}

static GPDF_Result put_value(Save * s, const GPDF_Object * object) {
  return gpdf_write_object(
      s->allocator, object, emit_body, emit_reference, s);
}

static GPDF_Result put_format(Save * s, const char * format, ...) {
  char text[160];
  va_list arguments;
  int length;
  va_start(arguments, format);
  length = vsnprintf(text, sizeof text, format, arguments);
  va_end(arguments);
  return length < 0 || (size_t)length >= sizeof text
      ? GPDF_ERR_INTERNAL
      : emit_body(s, text, (size_t)length);
}

static bool name_is(const GPDF_Object * object, const char * name) {
  return object && object->type == GPDF_OBJECT_NAME &&
      object->as.text.length == strlen(name) &&
      !memcmp(object->as.text.bytes, name, object->as.text.length);
}

/* The value of a key as it will be written: NULL for one that will be null. */
static const GPDF_Object * written(
    const Save * s, const GPDF_Object * dictionary, const char * key) {
  const GPDF_Object * value = gpdf_dictionary_find(dictionary, key);
  return value && value->type == GPDF_OBJECT_REFERENCE &&
          named(s, value->as.ref) == s->doc->slot_count
      ? NULL
      : value;
}

/*
 * Whether a stream's data may be compressed here.  This must answer the same of
 * the file written, or rewriting that would give another.
 */
static bool unfiltered(const Save * s, const GPDF_Object * dictionary) {
  const GPDF_Object * filter = written(s, dictionary, "Filter");
  const GPDF_Object * type = written(s, dictionary, "Type");
  return (!filter || (filter->type == GPDF_OBJECT_ARRAY &&
                         !filter->as.array.count)) &&
      !written(s, dictionary, "F") &&
      /* A type held elsewhere may be `Metadata`. */
      !(type && type->type == GPDF_OBJECT_REFERENCE) &&
      !name_is(type, "Metadata");
}

/*
 * A stream: its dictionary with a `/Length` of its own, then its data.  With
 * `whole` false, only the dictionary, for numbering.
 */
static GPDF_Result put_stream(
    Save * s, const GPDF_Object * stream, bool whole) {
  const GPDF_Object * dictionary = stream->as.stream.dictionary;
  const uint8_t * data = stream->as.stream.bytes;
  size_t length = stream->as.stream.length;
  uint8_t * compressed = NULL;
  GPDF_Result result = GPDF_OK;

  if (whole && s->options.compress_streams && unfiltered(s, dictionary) &&
      length >= WORTH_COMPRESSING) {
    size_t smaller = 0;
    result = gpdf_encode(s->allocator, GPDF_ENCODE_FLATE, data, length,
        &compressed, &smaller);
    /* The `/Filter` added is some twenty bytes. */
    if (result == GPDF_OK && smaller + 20 < length) {
      data = compressed;
      length = smaller;
    } else {
      s->allocator->free_fn(s->allocator->ctx, compressed);
      compressed = NULL;
    }
  }
  if (result == GPDF_OK) {
    result = emit_body(s, "<<", 2);
  }
  for (size_t i = 0; result == GPDF_OK && i < dictionary->as.dictionary.count;
       i++) {
    const GPDF_Object * key = dictionary->as.dictionary.keys[i];
    if (name_is(key, "Length") ||
        (compressed &&
            (name_is(key, "Filter") || name_is(key, "DecodeParms")))) {
      continue;
    }
    result = put_value(s, key);
    if (result == GPDF_OK) {
      result = emit_body(s, " ", 1);
    }
    if (result == GPDF_OK) {
      result = put_value(s, dictionary->as.dictionary.values[i]);
    }
  }
  if (result == GPDF_OK && compressed) {
    result = put_format(s, "/Filter /FlateDecode");
  }
  if (result == GPDF_OK) {
    result = put_format(s, "/Length %zu>>", length);
  }
  if (result == GPDF_OK && whole) {
    result = emit_body(s, "\nstream\n", 8);
    if (result == GPDF_OK) {
      result = emit_body(s, data, length);
    }
    if (result == GPDF_OK) {
      result = emit_body(s, "\nendstream", 10);
    }
  }
  s->allocator->free_fn(s->allocator->ctx, compressed);
  return result;
}

static GPDF_Result put_object(
    Save * s, const GPDF_Object * object, bool whole) {
  s->body.length = 0;
  return object->type == GPDF_OBJECT_STREAM ? put_stream(s, object, whole)
                                            : put_value(s, object);
}

/* A signature's value: what a rewrite breaks. */
static bool is_signature(const GPDF_Object * dictionary) {
  const GPDF_Object * contents =
      gpdf_dictionary_find(dictionary, "Contents");
  return contents && contents->type == GPDF_OBJECT_STRING &&
      gpdf_dictionary_find(dictionary, "ByteRange");
}

static bool holds_signature(const GPDF_Object * object) {
  const GPDF_Object * value;
  if (object->type != GPDF_OBJECT_DICTIONARY) {
    return false;
  }
  value = gpdf_dictionary_find(object, "V");
  return is_signature(object) ||
      (value && value->type == GPDF_OBJECT_DICTIONARY && is_signature(value));
}

/* Number everything `/Root` and `/Info` lead to. */
static GPDF_Result discover(Save * s) {
  static const char * const KEYS[] = {"Root", "Info"};
  uint32_t * numbers[] = {&s->root, &s->info};

  for (int k = 0; k < 2; k++) {
    const GPDF_Object * value =
        gpdf_dictionary_find(s->doc->trailer, KEYS[k]);
    GPDF_Result result = GPDF_OK;
    if (value && value->type == GPDF_OBJECT_REFERENCE) {
      result = reach(s, value->as.ref, numbers[k]);
    } else if (value && value->type == GPDF_OBJECT_DICTIONARY) {
      GPDF_Ref none = {0, 0};
      result = add_item(s, none, value, numbers[k]);
    }
    if (result != GPDF_OK) {
      return result;
    }
  }
  if (!s->root) {
    return gpdf_doc_refuse(
        s->doc, GPDF_ERR_CORRUPT, GPDF_DIAG_NO_CATALOG, 0);
  }
  for (size_t n = 1; n <= s->count; n++) {
    const GPDF_Object * object = NULL;
    GPDF_Result result = fetch(s, n, true, &object);
    if (result == GPDF_OK) {
      s->signed_ = s->signed_ || holds_signature(object);
      result = put_object(s, object, false);
    }
    if (result != GPDF_OK) {
      return result;
    }
  }
  return GPDF_OK;
}

/* ---- The file ----------------------------------------------------------- */

static GPDF_Result flush(Save * s) {
  GPDF_Result result = GPDF_OK;
  if (s->chunk.length) {
    result = s->write(s->context, s->chunk.bytes, s->chunk.length);
    s->chunk.length = 0;
  }
  return result;
}

static GPDF_Result out(Save * s, const void * bytes, size_t length) {
  GPDF_Result result = GPDF_OK;
  if (s->hashing && gsec_sha256_update(&s->sha, bytes, length) != GSEC_OK) {
    return GPDF_ERR_INTERNAL;
  }
  s->offset += length;
  if (length >= CHUNK) {
    result = flush(s);
    return result == GPDF_OK ? s->write(s->context, bytes, length) : result;
  }
  result = gpdf_text_append(&s->chunk, bytes, length);
  if (result == GPDF_OK && s->chunk.length >= CHUNK) {
    result = flush(s);
  }
  return result;
}

static GPDF_Result out_format(Save * s, const char * format, ...) {
  char text[96];
  va_list arguments;
  int length;
  va_start(arguments, format);
  length = vsnprintf(text, sizeof text, format, arguments);
  va_end(arguments);
  return length < 0 || (size_t)length >= sizeof text
      ? GPDF_ERR_INTERNAL
      : out(s, text, (size_t)length);
}

/* `number 0 obj`, the body, `endobj`. */
static GPDF_Result out_object(Save * s, uint32_t number) {
  GPDF_Result result;
  s->places[number].at = s->offset;
  result = out_format(s, "%lu 0 obj\n", (unsigned long)number);
  if (result == GPDF_OK) {
    result = out(s, s->body.bytes, s->body.length);
  }
  if (result == GPDF_OK) {
    result = out(s, "\nendobj\n", 8);
  }
  return result;
}

/* Write `data` as a Flate stream object, after `dictionary` in `body`. */
static GPDF_Result out_packed(
    Save * s, uint32_t number, const uint8_t * data, size_t length) {
  uint8_t * compressed = NULL;
  size_t size = 0;
  GPDF_Result result = gpdf_encode(s->allocator, GPDF_ENCODE_FLATE, data,
      length, &compressed, &size);
  if (result == GPDF_OK) {
    result = put_format(s, "/Filter /FlateDecode/Length %zu>>\nstream\n", size);
  }
  if (result == GPDF_OK) {
    result = emit_body(s, compressed, size);
  }
  if (result == GPDF_OK) {
    result = emit_body(s, "\nendstream", 10);
  }
  if (result == GPDF_OK) {
    result = out_object(s, number);
  }
  s->allocator->free_fn(s->allocator->ctx, compressed);
  return result;
}

/* Write the object stream being filled, if it holds anything. */
static GPDF_Result out_object_stream(Save * s) {
  uint32_t number = (uint32_t)s->count + s->stream_count + 1u;
  size_t first = s->pairs.length;
  GPDF_Result result;

  if (!s->packed_count) {
    return GPDF_OK;
  }
  result = gpdf_text_append(&s->pairs, s->packed.bytes, s->packed.length);
  s->body.length = 0;
  if (result == GPDF_OK) {
    result = put_format(s, "<</Type /ObjStm/N %lu/First %zu",
        (unsigned long)s->packed_count, first);
  }
  if (result == GPDF_OK) {
    result = out_packed(
        s, number, (const uint8_t *)s->pairs.bytes, s->pairs.length);
  }
  s->pairs.length = 0;
  s->packed.length = 0;
  s->packed_count = 0;
  s->stream_count++;
  return result;
}

/* Put the object in `body` into the object stream being filled. */
static GPDF_Result pack(Save * s, uint32_t number) {
  char pair[48];
  int length = snprintf(pair, sizeof pair, "%lu %zu ", (unsigned long)number,
      s->packed.length);
  GPDF_Result result = gpdf_text_append(&s->pairs, pair, (size_t)length);

  s->places[number].in_stream = 1;
  s->places[number].at = (uint32_t)s->count + s->stream_count + 1u;
  s->places[number].index = s->packed_count++;
  if (result == GPDF_OK) {
    result = gpdf_text_append(&s->packed, s->body.bytes, s->body.length);
  }
  if (result == GPDF_OK) {
    result = gpdf_text_append(&s->packed, "\n", 1);
  }
  if (result == GPDF_OK && s->packed_count == PER_STREAM) {
    result = out_object_stream(s);
  }
  return result;
}

static GPDF_Result out_objects(Save * s) {
  for (size_t n = 1; n <= s->count; n++) {
    const GPDF_Object * object = NULL;
    GPDF_Result result = fetch(s, n, false, &object);
    if (result == GPDF_OK) {
      result = put_object(s, object, true);
    }
    if (result == GPDF_OK) {
      /* Streams go by themselves (7.5.7), and so, to be safe, does an object
       * that is only a reference.  One that named nothing is now `null`, and is
       * placed as that, or the next rewrite would differ. */
      bool alone = object->type == GPDF_OBJECT_STREAM ||
          (object->type == GPDF_OBJECT_REFERENCE &&
              !(s->body.length == 4 && !memcmp(s->body.bytes, "null", 4)));
      result = s->streams && !alone
          ? pack(s, (uint32_t)n)
          : out_object(s, (uint32_t)n);
    }
    if (result != GPDF_OK) {
      return result;
    }
  }
  return out_object_stream(s);
}

/* ---- The end of the file ------------------------------------------------ */

typedef struct Id {
  const uint8_t * first;
  size_t first_length;
  const uint8_t * second;
  size_t second_length;
  uint8_t * own; /* A copy of the file's first string. */
  uint8_t made[GSEC_SHA256_DIGEST_LEN];
} Id;

/* Copy the file's own identifier, before anything empties the cache. */
static GPDF_Result original_id(Save * s, Id * id) {
  const GPDF_Object * value = gpdf_dictionary_find(s->doc->trailer, "ID");
  const GPDF_Object * first = NULL;
  GPDF_Result result = GPDF_OK;

  if (value && value->type == GPDF_OBJECT_REFERENCE) {
    result = read_object(s, value->as.ref, &value);
  }
  if (result == GPDF_OK && value) {
    first = gpdf_array_get(value, 0);
    if (first && first->type == GPDF_OBJECT_REFERENCE) {
      result = read_object(s, first->as.ref, &first);
    }
  }
  if (result == GPDF_ERR_CORRUPT && !s->doc->strict) {
    return GPDF_OK; /* A file without an identifier. */
  }
  if (result == GPDF_OK && first && first->type == GPDF_OBJECT_STRING &&
      first->as.text.length) {
    id->own = s->allocator->malloc_fn(
        s->allocator->ctx, first->as.text.length);
    if (!id->own) {
      return GPDF_ERR_OOM;
    }
    memcpy(id->own, first->as.text.bytes, first->as.text.length);
    id->first = id->own;
    id->first_length = first->as.text.length;
  }
  return result;
}

/* `/Size`, `/Root`, `/Info` and `/ID`, shared by both endings. */
static GPDF_Result put_trailer(Save * s, const Id * id, size_t size) {
  GPDF_Object string;
  GPDF_Result result = put_format(s, "/Size %zu/Root %lu 0 R", size,
      (unsigned long)s->root);
  if (result == GPDF_OK && s->info) {
    result = put_format(s, "/Info %lu 0 R", (unsigned long)s->info);
  }
  if (result == GPDF_OK) {
    result = emit_body(s, "/ID [", 5);
  }
  string.type = GPDF_OBJECT_STRING;
  string.as.text.bytes = id->first;
  string.as.text.length = id->first_length;
  if (result == GPDF_OK) {
    result = put_value(s, &string);
  }
  string.as.text.bytes = id->second;
  string.as.text.length = id->second_length;
  if (result == GPDF_OK) {
    result = put_value(s, &string);
  }
  if (result == GPDF_OK) {
    result = emit_body(s, "]", 1);
  }
  return result;
}

static GPDF_Result out_table(Save * s, const Id * id) {
  size_t size = s->count + 1;
  uint64_t start = s->offset;
  GPDF_Result result = out_format(s, "xref\n0 %zu\n0000000000 65535 f \n", size);

  if (start > TABLE_OFFSET_MAX) {
    return GPDF_ERR_LIMIT;
  }
  for (size_t n = 1; result == GPDF_OK && n < size; n++) {
    result = out_format(
        s, "%010llu 00000 n \n", (unsigned long long)s->places[n].at);
  }
  s->body.length = 0;
  if (result == GPDF_OK) {
    result = emit_body(s, "trailer\n<<", 10);
  }
  if (result == GPDF_OK) {
    result = put_trailer(s, id, size);
  }
  if (result == GPDF_OK) {
    result = put_format(
        s, ">>\nstartxref\n%llu\n%%%%EOF\n", (unsigned long long)start);
  }
  if (result == GPDF_OK) {
    result = out(s, s->body.bytes, s->body.length);
  }
  return result;
}

static GPDF_Result out_xref_stream(Save * s, const Id * id) {
  uint32_t number = (uint32_t)s->count + s->stream_count + 1u;
  size_t size = (size_t)number + 1;
  uint64_t start = s->offset;
  size_t wide = 1; /* Bytes for the middle field. */
  size_t width;
  uint8_t * rows;
  uint8_t * predicted;
  GPDF_Result result;

  while (wide < 8 && start >> (8 * wide)) {
    wide++;
  }
  width = 1 + wide + 2;
  rows = s->allocator->calloc_fn(s->allocator->ctx, size, width);
  predicted = s->allocator->calloc_fn(s->allocator->ctx, size, width + 1);
  result = rows && predicted ? GPDF_OK : GPDF_ERR_OOM;
  if (result == GPDF_OK) {
    s->places[number].at = start;
    for (size_t n = 0; n < size; n++) {
      uint8_t * row = rows + n * width;
      const Place * place = &s->places[n];
      uint64_t middle = n ? place->at : 0;
      uint32_t last = !n ? 65535u : place->in_stream ? place->index : 0;
      row[0] = !n ? 0 : place->in_stream ? 2 : 1;
      for (size_t i = 0; i < wide; i++) {
        row[1 + i] = (uint8_t)(middle >> (8 * (wide - 1 - i)));
      }
      row[1 + wide] = (uint8_t)(last >> 8);
      row[2 + wide] = (uint8_t)last;
    }
    result = gpdf_predict_png(
        s->allocator, rows, size, width, 1, 2 /* Up */, predicted);
  }
  s->body.length = 0;
  if (result == GPDF_OK) {
    result = put_format(s, "<</Type /XRef/W [1 %zu 2]", wide);
  }
  if (result == GPDF_OK) {
    result = put_trailer(s, id, size);
  }
  if (result == GPDF_OK) {
    result = put_format(s, "/DecodeParms <</Columns %zu/Predictor 12>>", width);
  }
  if (result == GPDF_OK) {
    result = out_packed(s, number, predicted, size * (width + 1));
  }
  if (result == GPDF_OK) {
    result = out_format(
        s, "startxref\n%llu\n%%%%EOF\n", (unsigned long long)start);
  }
  s->allocator->free_fn(s->allocator->ctx, rows);
  s->allocator->free_fn(s->allocator->ctx, predicted);
  return result;
}

/* ---- Saving ------------------------------------------------------------- */

/* The later of the header's version and the catalog's, as `M.m`. */
static GPDF_Result version(Save * s, unsigned * out_version) {
  const GPDF_Object * root = NULL;
  const GPDF_Object * value = NULL;
  GPDF_Result result = fetch(s, s->root, false, &root);

  *out_version = s->doc->major * 10u + s->doc->minor;
  if (result == GPDF_OK) {
    value = gpdf_dictionary_find(root, "Version");
    if (value && value->type == GPDF_OBJECT_REFERENCE) {
      result = read_object(s, value->as.ref, &value);
      if (result == GPDF_ERR_CORRUPT && !s->doc->strict) {
        value = NULL;
        result = GPDF_OK;
      }
    }
  }
  if (result == GPDF_OK && value && value->type == GPDF_OBJECT_NAME &&
      value->as.text.length == 3) {
    const uint8_t * p = value->as.text.bytes;
    if (p[0] >= '0' && p[0] <= '9' && p[1] == '.' && p[2] >= '0' &&
        p[2] <= '9') {
      unsigned stated = (unsigned)(p[0] - '0') * 10u + (unsigned)(p[2] - '0');
      if (stated > *out_version) {
        *out_version = stated;
      }
    }
  }
  return result;
}

static GPDF_Result save(Save * s, Id * id) {
  unsigned stated = 0;
  GPDF_Result result;

  s->numbers = s->allocator->calloc_fn(s->allocator->ctx,
      s->doc->slot_count ? s->doc->slot_count : 1, sizeof *s->numbers);
  if (!s->numbers) {
    return GPDF_ERR_OOM;
  }
  result = discover(s);
  if (result == GPDF_OK && s->signed_ && !s->options.break_signatures) {
    result =
        gpdf_doc_refuse(s->doc, GPDF_ERR_UNSUPPORTED, GPDF_DIAG_SIGNED, 0);
    gpdf_diagnostics_add(s->doc->diagnostics, GPDF_DIAG_SIGNED, 0);
  }
  if (result == GPDF_OK) {
    result = version(s, &stated);
  }
  if (result == GPDF_OK) {
    result = original_id(s, id);
  }
  if (result != GPDF_OK) {
    return result;
  }
  s->streams = s->options.structure == GPDF_STRUCTURE_STREAMS ||
      (s->options.structure == GPDF_STRUCTURE_AUTO && stated >= 15);
  if (s->streams && stated < 15) {
    stated = 15;
  }
  /* Object 0, the objects, their object streams, and the table. */
  s->places = s->allocator->calloc_fn(s->allocator->ctx,
      s->count + s->count / PER_STREAM + 4, sizeof *s->places);
  if (!s->places) {
    return GPDF_ERR_OOM;
  }
  if (gsec_sha256_init(&s->sha) != GSEC_OK) {
    return GPDF_ERR_INTERNAL;
  }
  s->hashing = true;
  result = out_format(s, "%%PDF-%u.%u\n%%\xE2\xE3\xCF\xD3\n",
      stated / 10, stated % 10);
  if (result == GPDF_OK) {
    result = out_objects(s);
  }
  if (result != GPDF_OK) {
    return result;
  }
  s->hashing = false;
  if (gsec_sha256_final(&s->sha, id->made) != GSEC_OK) {
    return GPDF_ERR_INTERNAL;
  }
  id->second = s->options.id ? s->options.id : id->made;
  id->second_length = s->options.id ? s->options.id_length : 16;
  if (!id->first) {
    id->first = id->second;
    id->first_length = id->second_length;
  }
  result = s->streams ? out_xref_stream(s, id) : out_table(s, id);
  return result == GPDF_OK ? flush(s) : result;
}

GPDF_Result gpdf_doc_save(GPDF_Doc * doc, const GPDF_SaveOptions * options,
    GPDF_Write write, void * context) {
  Save s;
  Id id;
  GPDF_Result result;

  if (!doc || !write ||
      (options &&
          (options->structure < GPDF_STRUCTURE_AUTO ||
              options->structure >= GPDF_STRUCTURE_COUNT ||
              (options->id && !options->id_length)))) {
    return GPDF_ERR_INVALID;
  }
  if (doc->encrypted) {
    return gpdf_doc_refuse(
        doc, GPDF_ERR_UNSUPPORTED, GPDF_DIAG_ENCRYPTED, 0);
  }
  memset(&s, 0, sizeof s);
  memset(&id, 0, sizeof id);
  s.doc = doc;
  s.allocator = doc->allocator;
  if (options) {
    s.options = *options;
  }
  s.write = write;
  s.context = context;
  s.body.allocator = s.chunk.allocator = s.pairs.allocator =
      s.packed.allocator = doc->allocator;

  result = gpdf_doc_trim(doc);
  if (result == GPDF_OK) {
    result = save(&s, &id);
  }
  s.allocator->free_fn(s.allocator->ctx, id.own);
  s.allocator->free_fn(s.allocator->ctx, s.items);
  s.allocator->free_fn(s.allocator->ctx, s.numbers);
  s.allocator->free_fn(s.allocator->ctx, s.places);
  s.allocator->free_fn(s.allocator->ctx, s.body.bytes);
  s.allocator->free_fn(s.allocator->ctx, s.chunk.bytes);
  s.allocator->free_fn(s.allocator->ctx, s.pairs.bytes);
  s.allocator->free_fn(s.allocator->ctx, s.packed.bytes);
  return result;
}

GPDF_Result gpdf_doc_save_to_memory(GPDF_Doc * doc,
    const GPDF_SaveOptions * options, uint8_t ** out_bytes,
    size_t * out_length) {
  gpdf_Text text = {0};
  GPDF_Result result;

  if (!doc || !out_bytes || !out_length) {
    return GPDF_ERR_INVALID;
  }
  text.allocator = doc->allocator;
  result = gpdf_doc_save(doc, options, gpdf_text_append, &text);
  if (result != GPDF_OK) {
    doc->allocator->free_fn(doc->allocator->ctx, text.bytes);
    return result;
  }
  *out_bytes = (uint8_t *)text.bytes;
  *out_length = text.length;
  return GPDF_OK;
}
