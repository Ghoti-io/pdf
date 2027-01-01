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
 * Both ways of saving.  Appending copies the source, then writes the changed
 * slots under their own numbers and a cross-reference section for them.
 *
 * The full rewrite takes two passes: the first follows references from the trailer
 * and numbers what it reaches, breadth first, and the second writes those
 * numbers in order.  Both write every object with the same function, the first
 * to nowhere, so that they cannot disagree about what is reached.
 */

#include "../crypt/secure.h"
#include "../filter/encode.h"
#include "../object/internal.h"
#include "doc.h"
#include "save_internal.h"

#include <ghoti.io/pdf/encode.h>
#include <ghoti.io/pdf/save.h>
#include <ghoti.io/security/sha256.h>

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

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
GPDF_Result gpdf_save_fetch(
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

/* The new number of what a reference names; 0 for nothing, which is null. */
static GPDF_Result reach(Save * s, GPDF_Ref ref, uint32_t * number) {
  size_t slot = gpdf_doc_named(s->doc, ref);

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

GPDF_Result gpdf_save_body(
    void * context, const void * bytes, size_t length) {
  Save * s = context;
  return gpdf_text_append(&s->body, bytes, length);
}

static GPDF_Result emit_reference(void * context, GPDF_Ref ref) {
  Save * s = context;
  uint32_t number;
  char text[32];
  GPDF_Result result;
  if (s->append) {
    return gpdf_save_body(s, text,
        (size_t)snprintf(text, sizeof text, "%lu %u R",
            (unsigned long)ref.number, (unsigned)ref.generation));
  }
  result = reach(s, ref, &number);
  if (result != GPDF_OK) {
    return result;
  }
  if (number == NOT_WRITTEN) {
    number = 0;
  }
  if (number && s->collecting) {
    if (s->collected == s->edge_capacity) {
      size_t grown = s->edge_capacity ? s->edge_capacity * 2 : 256;
      uint32_t * moved = s->allocator->realloc_fn(
          s->allocator->ctx, s->edge, grown * sizeof *moved);
      if (!moved) {
        return GPDF_ERR_OOM;
      }
      s->edge = moved;
      s->edge_capacity = grown;
    }
    s->edge[s->collected++] = number;
  }
  if (!number) {
    return gpdf_save_body(s, "null", 4);
  }
  return gpdf_save_body(s, text,
      (size_t)snprintf(text, sizeof text, "%lu 0 R", (unsigned long)number));
}

static GPDF_Result put_value(Save * s, const GPDF_Object * object) {
  return gpdf_write_object(
      s->allocator, object, gpdf_save_body, emit_reference, s);
}

GPDF_Result gpdf_save_body_format(Save * s, const char * format, ...) {
  char text[160];
  va_list arguments;
  int length;
  va_start(arguments, format);
  length = vsnprintf(text, sizeof text, format, arguments);
  va_end(arguments);
  return length < 0 || (size_t)length >= sizeof text
      ? GPDF_ERR_INTERNAL
      : gpdf_save_body(s, text, (size_t)length);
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
          gpdf_doc_named(s->doc, value->as.ref) == s->doc->slot_count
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

/* `*data` encrypted for the object being written, into `*made`. */
GPDF_Result gpdf_save_encrypt(Save * s, GPDF_CryptMethod method,
    const uint8_t ** data, size_t * length, uint8_t ** made) {
  size_t room = gpdf_crypt_encrypted_size(method, *length);
  GPDF_Result result;

  if (method == GPDF_CRYPT_NONE) {
    return GPDF_OK;
  }
  if (room == SIZE_MAX) {
    return GPDF_ERR_LIMIT;
  }
  *made = s->allocator->malloc_fn(s->allocator->ctx, room ? room : 1);
  if (!*made) {
    return GPDF_ERR_OOM;
  }
  result = gpdf_crypt_encrypt(method, s->secure->key,
      s->secure->secrets.key_length, s->hidden.number, s->hidden.generation,
      *data, *length,
      s->options.random ? s->options.random : gpdf_security_random,
      s->options.random_context, *made, length);
  *data = *made;
  return result;
}

/*
 * Whether a stream's bytes are still enciphered, there being no key: an
 * attachment of a document whose attachments alone are locked.
 */
static bool carried(const Save * s, const GPDF_Object * dictionary) {
  return s->secure && !s->secure->unlocked &&
      gpdf_security_stream_method(s->secure, dictionary) != GPDF_CRYPT_NONE;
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
  uint8_t * hidden = NULL;
  GPDF_Result result = GPDF_OK;
  const bool as_read = carried(s, dictionary);

  if (whole && !as_read && s->options.compress_streams &&
      unfiltered(s, dictionary) &&
      length >= WORTH_COMPRESSING) {
    size_t smaller = 0;
    result = gpdf_flate(s->allocator, data, length,
        s->options.compression_level, &compressed, &smaller);
    /* The `/Filter` added is some twenty bytes. */
    if (result == GPDF_OK && smaller + 20 < length) {
      data = compressed;
      length = smaller;
    } else {
      s->allocator->free_fn(s->allocator->ctx, compressed);
      compressed = NULL;
    }
  }
  if (result == GPDF_OK && whole && s->hide && !as_read) {
    result = gpdf_save_encrypt(s,
        gpdf_security_stream_method(s->secure, dictionary), &data, &length,
        &hidden);
  }
  if (result == GPDF_OK) {
    result = gpdf_save_body(s, "<<", 2);
  }
  for (size_t i = 0; result == GPDF_OK && i < dictionary->as.dictionary.count;
       i++) {
    const GPDF_Object * key = dictionary->as.dictionary.keys[i];
    if (name_is(key, "Length") || gpdf_dictionary_superseded(dictionary, i) ||
        (compressed &&
            (name_is(key, "Filter") || name_is(key, "DecodeParms")))) {
      continue;
    }
    result = put_value(s, key);
    if (result == GPDF_OK) {
      result = gpdf_save_body(s, " ", 1);
    }
    if (result == GPDF_OK) {
      result = put_value(s, dictionary->as.dictionary.values[i]);
    }
  }
  if (result == GPDF_OK && compressed) {
    result = gpdf_save_body_format(s, "/Filter /FlateDecode");
  }
  if (result == GPDF_OK) {
    result = gpdf_save_body_format(s, "/Length %zu>>", length);
  }
  if (result == GPDF_OK && whole) {
    result = gpdf_save_body(s, "\nstream\n", 8);
    if (result == GPDF_OK) {
      result = gpdf_save_body(s, data, length);
    }
    if (result == GPDF_OK) {
      result = gpdf_save_body(s, "\nendstream", 10);
    }
  }
  s->allocator->free_fn(s->allocator->ctx, compressed);
  s->allocator->free_fn(s->allocator->ctx, hidden);
  return result;
}

GPDF_Result gpdf_save_put_object(
    Save * s, const GPDF_Object * object, bool whole) {
  GPDF_Arena * scratch = NULL;
  GPDF_Result result = GPDF_OK;

  s->body.length = 0;
  if (whole && s->hide) {
    result = gpdf_arena_create(s->allocator, &scratch);
    if (result == GPDF_OK) {
      result = gpdf_security_close(s->secure, scratch, s->hidden, object,
          s->doc->limits.max_nesting, s->options.random,
          s->options.random_context, &object);
    }
  }
  if (result == GPDF_OK) {
    result = object->type == GPDF_OBJECT_STREAM ? put_stream(s, object, whole)
                                                : put_value(s, object);
  }
  gpdf_arena_destroy(scratch);
  return result;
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
    GPDF_Result result = gpdf_save_fetch(s, n, false, &object);
    if (result == GPDF_OK) {
      s->signed_ = s->signed_ || holds_signature(object);
      result = gpdf_save_put_object(s, object, false);
    }
    if (result != GPDF_OK) {
      return result;
    }
  }
  return GPDF_OK;
}

/* ---- The file ----------------------------------------------------------- */

GPDF_Result gpdf_save_flush(Save * s) {
  GPDF_Result result = GPDF_OK;
  if (s->chunk.length) {
    result = s->write(s->context, s->chunk.bytes, s->chunk.length);
    s->chunk.length = 0;
  }
  return result;
}

GPDF_Result gpdf_save_out(Save * s, const void * bytes, size_t length) {
  GPDF_Result result = GPDF_OK;
  if (s->hashing && gsec_sha256_update(&s->sha, bytes, length) != GSEC_OK) {
    return GPDF_ERR_INTERNAL;
  }
  s->offset += length;
  if (length >= CHUNK) {
    result = gpdf_save_flush(s);
    return result == GPDF_OK ? s->write(s->context, bytes, length) : result;
  }
  result = gpdf_text_append(&s->chunk, bytes, length);
  if (result == GPDF_OK && s->chunk.length >= CHUNK) {
    result = gpdf_save_flush(s);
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
      : gpdf_save_out(s, text, (size_t)length);
}

/* `number 0 obj`, the body, `endobj`. */
static GPDF_Result out_object(Save * s, uint32_t number) {
  GPDF_Result result;
  s->places[number].at = s->offset;
  result = out_format(s, "%lu 0 obj\n", (unsigned long)number);
  if (result == GPDF_OK) {
    result = gpdf_save_out(s, s->body.bytes, s->body.length);
  }
  if (result == GPDF_OK) {
    result = gpdf_save_out(s, "\nendobj\n", 8);
  }
  return result;
}

/* Finish the Flate stream whose dictionary `body` has begun, encrypting it if
 * `s->hide` says so. */
static GPDF_Result finish_packed(
    Save * s, const uint8_t * data, size_t length) {
  uint8_t * compressed = NULL;
  uint8_t * hidden = NULL;
  const uint8_t * stored = NULL;
  size_t size = 0;
  GPDF_Result result = gpdf_flate(s->allocator, data, length,
      s->options.compression_level, &compressed, &size);
  stored = compressed;
  if (result == GPDF_OK && s->hide) {
    result =
        gpdf_save_encrypt(s, s->secure->streams, &stored, &size, &hidden);
  }
  if (result == GPDF_OK) {
    result = gpdf_save_body_format(s, "/Filter /FlateDecode/Length %zu>>\nstream\n", size);
  }
  if (result == GPDF_OK) {
    result = gpdf_save_body(s, stored, size);
  }
  if (result == GPDF_OK) {
    result = gpdf_save_body(s, "\nendstream", 10);
  }
  s->allocator->free_fn(s->allocator->ctx, compressed);
  s->allocator->free_fn(s->allocator->ctx, hidden);
  return result;
}

/* Write `data` as a Flate stream object, after `dictionary` in `body`. */
static GPDF_Result out_packed(
    Save * s, uint32_t number, const uint8_t * data, size_t length) {
  GPDF_Result result = finish_packed(s, data, length);
  return result == GPDF_OK ? out_object(s, number) : result;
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
    result = gpdf_save_body_format(s, "<</Type /ObjStm/N %lu/First %zu",
        (unsigned long)s->packed_count, first);
  }
  if (result == GPDF_OK) {
    /* The stream is encrypted, and not the objects in it (7.5.7). */
    s->hide = s->secure != NULL;
    s->hidden.number = number;
    s->hidden.generation = 0;
    result = out_packed(
        s, number, (const uint8_t *)s->pairs.bytes, s->pairs.length);
    s->hide = false;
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
    GPDF_Result result = gpdf_save_fetch(s, n, true, &object);
    if (result == GPDF_OK) {
      /* What goes into an object stream is encrypted with it, and the
       * encryption dictionary not at all. */
      s->hide = s->secure && n != s->encrypt &&
          (!s->streams || object->type == GPDF_OBJECT_STREAM ||
              object->type == GPDF_OBJECT_REFERENCE);
      s->hidden.number = (uint32_t)n;
      s->hidden.generation = 0;
      result = gpdf_save_put_object(s, object, true);
      s->hide = false;
    }
    if (result == GPDF_OK) {
      /* Streams go by themselves (7.5.7), and so, to be safe, does an object
       * that is only a reference.  One that named nothing is now `null`, and is
       * placed as that, or the next rewrite would differ. */
      bool alone = object->type == GPDF_OBJECT_STREAM ||
          (object->type == GPDF_OBJECT_REFERENCE &&
              !(s->body.length == 4 && !memcmp(s->body.bytes, "null", 4)));
      result = s->streams && !alone && n != s->encrypt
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

static GPDF_Result put_id(Save * s, const Id * id) {
  GPDF_Object string;
  GPDF_Result result = gpdf_save_body(s, "/ID [", 5);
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
    result = gpdf_save_body(s, "]", 1);
  }
  return result;
}

/* `/Size`, `/Root`, `/Info` and `/ID`, shared by both endings. */
GPDF_Result gpdf_save_put_trailer(Save * s, const Id * id, size_t size) {
  GPDF_Result result = gpdf_save_body_format(s, "/Size %zu/Root %lu 0 R", size,
      (unsigned long)s->root);
  if (result == GPDF_OK && s->info) {
    result = gpdf_save_body_format(s, "/Info %lu 0 R", (unsigned long)s->info);
  }
  if (result == GPDF_OK && s->encrypt) {
    result = gpdf_save_body_format(s, "/Encrypt %lu 0 R", (unsigned long)s->encrypt);
  }
  return result == GPDF_OK ? put_id(s, id) : result;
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
    result = gpdf_save_body(s, "trailer\n<<", 10);
  }
  if (result == GPDF_OK) {
    result = gpdf_save_put_trailer(s, id, size);
  }
  if (result == GPDF_OK) {
    result = gpdf_save_body_format(
        s, ">>\nstartxref\n%llu\n%%%%EOF\n", (unsigned long long)start);
  }
  if (result == GPDF_OK) {
    result = gpdf_save_out(s, s->body.bytes, s->body.length);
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
    result = gpdf_save_body_format(s, "<</Type /XRef/W [1 %zu 2]", wide);
  }
  if (result == GPDF_OK) {
    result = gpdf_save_put_trailer(s, id, size);
  }
  if (result == GPDF_OK) {
    result = gpdf_save_body_format(s, "/DecodeParms <</Columns %zu/Predictor 12>>", width);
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

/* The second string given or made; a file without a first takes it too. */
void gpdf_save_choose_id(const Save * s, Id * id) {
  id->second = s->options.id ? s->options.id : id->made;
  id->second_length = s->options.id ? s->options.id_length : 16;
  if (!id->first && s->secure && s->secure->secrets.version < 5) {
    /* The key was made with a first string of nothing, which stays. */
    id->first = (const uint8_t *)"";
    id->first_length = 0;
  } else if (!id->first) {
    id->first = id->second;
    id->first_length = id->second_length;
  }
}

/* ---- Appending ---------------------------------------------------------- */

/* One entry of the section appended. */
typedef struct Entry {
  uint32_t number;
  uint16_t generation; /* For a free one, what its number would take next. */
  uint8_t used;
  uint64_t field; /* The offset, or the next free number. */
} Entry;

/*
 * Read every object, so that a repair any of them needs is known before
 * anything is written.  One that cannot be read stays as it is in the file.
 */
static GPDF_Result read_all(Save * s) {
  for (size_t i = 0; i < s->doc->slot_count; i++) {
    const gpdf_Slot * slot = &s->doc->slots[i];
    GPDF_Ref ref = {slot->number, gpdf_slot_generation(slot)};
    const GPDF_Object * object = NULL;
    GPDF_Result result;
    if (slot->kind == GPDF_ENTRY_FREE || slot->edited) {
      continue;
    }
    result = read_object(s, ref, &object);
    if (result != GPDF_OK &&
        !(result == GPDF_ERR_CORRUPT && !s->doc->strict)) {
      return result;
    }
  }
  return GPDF_OK;
}

static GPDF_Result out_source(Save * s) {
  GPDF_Source * source = s->doc->source;
  uint8_t last = '\n';

  for (uint64_t at = 0; at < source->size;) {
    gpdf_View view;
    GPDF_Result result =
        gpdf_source_view(source, s->allocator, at, CHUNK, &view);
    if (result != GPDF_OK) {
      return result;
    }
    if (view.length) {
      last = view.data[view.length - 1];
      at += view.length;
      result = gpdf_save_out(s, view.data, view.length);
    } else {
      result = GPDF_ERR_IO;
    }
    gpdf_view_release(&view, s->allocator);
    if (result != GPDF_OK) {
      return result;
    }
  }
  return last == '\n' || last == '\r' ? GPDF_OK : gpdf_save_out(s, "\n", 1);
}

/* The changed objects, and an entry for each. */
static GPDF_Result out_changes(Save * s, Entry * entries, size_t * count) {
  Entry * previous_free = &entries[0];
  size_t made = 1; /* The first is object 0, kept for the free list. */

  for (size_t i = 0; i < s->doc->slot_count; i++) {
    const gpdf_Slot * slot = &s->doc->slots[i];
    Entry * entry;
    GPDF_Result result;
    if (!slot->edited || !slot->number) {
      continue;
    }
    entry = &entries[made++];
    entry->number = slot->number;
    entry->generation = gpdf_slot_generation(slot);
    if (slot->edited == GPDF_EDIT_DELETED) {
      /* One the file never had was never used. */
      if (slot->kind != GPDF_ENTRY_FREE && entry->generation < UINT16_MAX) {
        entry->generation++;
      }
      previous_free->field = slot->number;
      previous_free = entry;
      continue;
    }
    entry->used = 1;
    entry->field = s->offset - s->doc->base;
    s->hide = s->secure && entry->number != s->doc->security->number;
    s->hidden.number = entry->number;
    s->hidden.generation = entry->generation;
    result = gpdf_save_put_object(s, slot->edit, true);
    s->hide = false;
    if (result == GPDF_OK) {
      result = out_format(s, "%lu %u obj\n", (unsigned long)entry->number,
          (unsigned)entry->generation);
    }
    if (result == GPDF_OK) {
      result = gpdf_save_out(s, s->body.bytes, s->body.length);
    }
    if (result == GPDF_OK) {
      result = gpdf_save_out(s, "\nendobj\n", 8);
    }
    if (result != GPDF_OK) {
      return result;
    }
  }
  /* Object 0 is written only when something was freed. */
  entries[0].generation = UINT16_MAX;
  if (previous_free == &entries[0]) {
    memmove(entries, entries + 1, (made - 1) * sizeof *entries);
    made--;
  }
  *count = made;
  return GPDF_OK;
}

/* The end of the run of consecutive numbers that starts at `from`. */
static size_t run(const Entry * entries, size_t count, size_t from) {
  size_t end = from + 1;
  while (end < count && entries[end].number == entries[end - 1].number + 1) {
    end++;
  }
  return end;
}

/* The trailer as the document has it, with this section's own keys. */
static GPDF_Result put_kept_trailer(Save * s, const Id * id, uint64_t size) {
  /* What describes one section, and not the document. */
  static const char * const OWN[] = {"Size", "Prev", "ID", "XRefStm", "Type",
      "W", "Index", "Length", "Filter", "DecodeParms", "DL"};
  const GPDF_Object * trailer = s->doc->trailer;
  GPDF_Result result = gpdf_save_body_format(s, "/Size %llu/Prev %llu",
      (unsigned long long)size, (unsigned long long)s->doc->startxref);

  for (size_t i = 0;
       result == GPDF_OK && i < gpdf_dictionary_count(trailer); i++) {
    const GPDF_Object * key = gpdf_dictionary_key(trailer, i);
    size_t k = 0;
    while (k < sizeof OWN / sizeof OWN[0] && !name_is(key, OWN[k])) {
      k++;
    }
    if (k < sizeof OWN / sizeof OWN[0]) {
      continue;
    }
    result = put_value(s, key);
    if (result == GPDF_OK) {
      result = gpdf_save_body(s, " ", 1);
    }
    if (result == GPDF_OK) {
      result = put_value(s, gpdf_dictionary_value(trailer, i));
    }
  }
  return result == GPDF_OK ? put_id(s, id) : result;
}

/* One more than any number used, and no less than the file's `/Size`. */
static uint64_t unused(const Save * s) {
  const GPDF_Object * stated =
      gpdf_dictionary_find(s->doc->trailer, "Size");
  uint64_t number = s->doc->slot_count
      ? (uint64_t)s->doc->slots[s->doc->slot_count - 1].number + 1
      : 1;
  int64_t size = 0;
  if (stated && gpdf_object_integer(stated, &size) == GPDF_OK && size > 0 &&
      (uint64_t)size > number && size <= UINT32_MAX) {
    number = (uint64_t)size;
  }
  return number;
}

static GPDF_Result out_appended_table(
    Save * s, const Id * id, const Entry * entries, size_t count) {
  uint64_t start = s->offset - s->doc->base;
  GPDF_Result result = gpdf_save_out(s, "xref\n", 5);

  if (start > TABLE_OFFSET_MAX) {
    return GPDF_ERR_LIMIT;
  }
  for (size_t i = 0; result == GPDF_OK && i < count;) {
    size_t end = run(entries, count, i);
    result = out_format(
        s, "%lu %zu\n", (unsigned long)entries[i].number, end - i);
    for (; result == GPDF_OK && i < end; i++) {
      result = out_format(s, "%010llu %05u %c \n",
          (unsigned long long)entries[i].field,
          (unsigned)entries[i].generation, entries[i].used ? 'n' : 'f');
    }
  }
  s->body.length = 0;
  if (result == GPDF_OK) {
    result = gpdf_save_body(s, "trailer\n<<", 10);
  }
  if (result == GPDF_OK) {
    result = put_kept_trailer(s, id, unused(s));
  }
  if (result == GPDF_OK) {
    result = gpdf_save_body_format(
        s, ">>\nstartxref\n%llu\n%%%%EOF\n", (unsigned long long)start);
  }
  if (result == GPDF_OK) {
    result = gpdf_save_out(s, s->body.bytes, s->body.length);
  }
  return result;
}

/* `entries` has room for one more: the stream lists itself. */
static GPDF_Result out_appended_stream(
    Save * s, const Id * id, Entry * entries, size_t count) {
  uint64_t start = s->offset - s->doc->base;
  uint64_t number = unused(s);
  size_t wide = 1;
  size_t width;
  uint8_t * rows = NULL;
  uint8_t * predicted = NULL;
  GPDF_Result result;

  if (number >= UINT32_MAX) {
    return GPDF_ERR_LIMIT;
  }
  entries[count].number = (uint32_t)number;
  entries[count].generation = 0;
  entries[count].used = 1;
  entries[count].field = start;
  count++;
  while (wide < 8 && start >> (8 * wide)) {
    wide++;
  }
  width = 1 + wide + 2;
  rows = s->allocator->calloc_fn(s->allocator->ctx, count, width);
  predicted = s->allocator->calloc_fn(s->allocator->ctx, count, width + 1);
  result = rows && predicted ? GPDF_OK : GPDF_ERR_OOM;
  if (result == GPDF_OK) {
    for (size_t n = 0; n < count; n++) {
      uint8_t * row = rows + n * width;
      row[0] = entries[n].used;
      for (size_t i = 0; i < wide; i++) {
        row[1 + i] = (uint8_t)(entries[n].field >> (8 * (wide - 1 - i)));
      }
      row[1 + wide] = (uint8_t)(entries[n].generation >> 8);
      row[2 + wide] = (uint8_t)entries[n].generation;
    }
    result = gpdf_predict_png(
        s->allocator, rows, count, width, 1, 2 /* Up */, predicted);
  }
  s->body.length = 0;
  if (result == GPDF_OK) {
    result = gpdf_save_body_format(s, "<</Type /XRef/W [1 %zu 2]/Index [", wide);
  }
  for (size_t i = 0; result == GPDF_OK && i < count;) {
    size_t end = run(entries, count, i);
    result = gpdf_save_body_format(s, "%s%lu %zu", i ? " " : "",
        (unsigned long)entries[i].number, end - i);
    i = end;
  }
  if (result == GPDF_OK) {
    result = gpdf_save_body(s, "]", 1);
  }
  if (result == GPDF_OK) {
    result = put_kept_trailer(s, id, number + 1);
  }
  if (result == GPDF_OK) {
    result = gpdf_save_body_format(s, "/DecodeParms <</Columns %zu/Predictor 12>>", width);
  }
  if (result == GPDF_OK) {
    result = finish_packed(s, predicted, count * (width + 1));
  }
  if (result == GPDF_OK) {
    result = out_format(s, "%lu 0 obj\n", (unsigned long)number);
  }
  if (result == GPDF_OK) {
    result = gpdf_save_out(s, s->body.bytes, s->body.length);
  }
  if (result == GPDF_OK) {
    result = out_format(s, "\nendobj\nstartxref\n%llu\n%%%%EOF\n",
        (unsigned long long)start);
  }
  s->allocator->free_fn(s->allocator->ctx, rows);
  s->allocator->free_fn(s->allocator->ctx, predicted);
  return result;
}

static GPDF_Result append(Save * s, Id * id) {
  const GPDF_Object * type =
      gpdf_dictionary_find(s->doc->trailer, "Type");
  bool stream = name_is(type, "XRef");
  Entry * entries;
  size_t changes = 2; /* Object 0, and a cross-reference stream. */
  size_t count = 0;
  GPDF_Result result = GPDF_OK;

  s->append = true;
  if (!s->doc->repaired) {
    result = read_all(s);
  }
  if (result == GPDF_OK && s->doc->repaired) {
    result = gpdf_doc_refuse(
        s->doc, GPDF_ERR_UNSUPPORTED, GPDF_DIAG_SAVE_REPAIRED, 0);
  }
  if (result != GPDF_OK) {
    return result;
  }
  if (!s->doc->changed) {
    result = out_source(s);
    return result == GPDF_OK ? gpdf_save_flush(s) : result;
  }
  result = original_id(s, id);
  if (result == GPDF_OK && !stream &&
      s->doc->source->size > TABLE_OFFSET_MAX) {
    result = GPDF_ERR_LIMIT;
  }
  if (result != GPDF_OK) {
    return result;
  }
  for (size_t i = 0; i < s->doc->slot_count; i++) {
    changes += s->doc->slots[i].edited != GPDF_EDIT_NONE;
  }
  entries = s->allocator->calloc_fn(
      s->allocator->ctx, changes, sizeof *entries);
  if (!entries) {
    return GPDF_ERR_OOM;
  }
  if (gsec_sha256_init(&s->sha) != GSEC_OK) {
    result = GPDF_ERR_INTERNAL;
  }
  s->hashing = true;
  if (result == GPDF_OK) {
    result = out_source(s);
  }
  if (result == GPDF_OK) {
    result = out_changes(s, entries, &count);
  }
  s->hashing = false;
  if (result == GPDF_OK && gsec_sha256_final(&s->sha, id->made) != GSEC_OK) {
    result = GPDF_ERR_INTERNAL;
  }
  if (result == GPDF_OK) {
    gpdf_save_choose_id(s, id);
    result = stream ? out_appended_stream(s, id, entries, count)
                    : out_appended_table(s, id, entries, count);
  }
  s->allocator->free_fn(s->allocator->ctx, entries);
  return result == GPDF_OK ? gpdf_save_flush(s) : result;
}

/* ---- Saving ------------------------------------------------------------- */

/* The later of the header's version and the catalog's, as `M.m`. */
static GPDF_Result version(Save * s, unsigned * out_version) {
  const GPDF_Object * root = NULL;
  const GPDF_Object * value = NULL;
  GPDF_Result result = gpdf_save_fetch(s, s->root, false, &root);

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

/* The handler the output is encrypted with, if it is. */
static GPDF_Result choose_security(Save * s) {
  if (s->options.encryption == GPDF_ENCRYPTION_SET) {
    return gpdf_security_make(s->allocator, s->own, s->options.encrypt,
        s->options.random, s->options.random_context, &s->secure);
  }
  if (s->options.encryption == GPDF_ENCRYPTION_KEEP && s->doc->encrypted) {
    return gpdf_security_copy(s->allocator, s->own, s->doc->security,
        s->doc->limits.max_nesting, &s->secure);
  }
  return GPDF_OK;
}

/* Whether keeping the document's encryption needs to be asked for. */
static GPDF_Result check_weak(Save * s) {
  if (s->options.encryption == GPDF_ENCRYPTION_KEEP && s->doc->encrypted &&
      gpdf_security_weak(s->doc->security) &&
      !s->options.keep_weak_encryption) {
    return gpdf_doc_refuse(
        s->doc, GPDF_ERR_UNSUPPORTED, GPDF_DIAG_SAVE_WEAK, 0);
  }
  return GPDF_OK;
}

static GPDF_Result appending(Save * s, Id * id) {
  GPDF_Result result = GPDF_OK;
  if (s->options.encryption != GPDF_ENCRYPTION_KEEP) {
    return gpdf_doc_refuse(
        s->doc, GPDF_ERR_UNSUPPORTED, GPDF_DIAG_SAVE_ENCRYPTION, 0);
  }
  if (s->doc->changed) {
    result = check_weak(s);
    if (result == GPDF_OK) {
      result = choose_security(s);
    }
  }
  return result == GPDF_OK ? append(s, id) : result;
}

/*
 * Say in the catalog that the file uses revision 6, as a reader of a version
 * before 2.0 needs to be told: `/Extensions /ADBE` of extension level 8.
 */
static GPDF_Result declare_extension(Save * s) {
  const GPDF_Object * root = NULL;
  const GPDF_Object * made = NULL;
  const GPDF_Object * keys[2] = {NULL};
  const GPDF_Object * values[2] = {NULL};
  const GPDF_Object * name = NULL;
  const GPDF_Object ** all = NULL;
  size_t count;
  size_t kept = 0;
  GPDF_Result result = gpdf_save_fetch(s, s->root, false, &root);

  if (result != GPDF_OK || root->type != GPDF_OBJECT_DICTIONARY) {
    return result;
  }
  result = gpdf_object_copy(s->own, root, s->doc->limits.max_nesting, &root);
  if (result == GPDF_OK) {
    result = gpdf_object_new_name(s->own, "BaseVersion", 11, &keys[0]);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_name(s->own, "1.7", 3, &values[0]);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_name(s->own, "ExtensionLevel", 14, &keys[1]);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_integer(s->own, 8, &values[1]);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_dictionary(s->own, keys, values, 2, &made);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_name(s->own, "ADBE", 4, &name);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_dictionary(s->own, &name, &made, 1, &made);
  }
  if (result != GPDF_OK) {
    return result;
  }
  count = root->as.dictionary.count;
  all = gpdf_arena_alloc(s->own, (count + 1) * 2 * sizeof *all);
  if (!all) {
    return GPDF_ERR_OOM;
  }
  for (size_t i = 0; i < count; i++) {
    if (name_is(root->as.dictionary.keys[i], "Extensions")) {
      continue;
    }
    all[kept] = root->as.dictionary.keys[i];
    all[count + 1 + kept] = root->as.dictionary.values[i];
    kept++;
  }
  result = gpdf_object_new_name(s->own, "Extensions", 10, &all[kept]);
  if (result == GPDF_OK) {
    all[count + 1 + kept] = made;
    result = gpdf_object_new_dictionary(
        s->own, all, all + count + 1, kept + 1, &root);
  }
  if (result == GPDF_OK) {
    s->items[s->root - 1].direct = root;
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
  if (s->options.mode == GPDF_SAVE_APPEND) {
    if (s->doc->sanitized) {
      return gpdf_doc_refuse(
          s->doc, GPDF_ERR_UNSUPPORTED, GPDF_DIAG_SAVE_SANITIZED, 0);
    }
    return appending(s, id);
  }
  result = discover(s);
  if (result == GPDF_OK && s->signed_ && !s->options.break_signatures) {
    if (s->options.mode == GPDF_SAVE_AUTO && !s->doc->sanitized &&
        !s->options.linearize &&
        s->options.encryption == GPDF_ENCRYPTION_KEEP) {
      return appending(s, id);
    }
    result =
        gpdf_doc_refuse(s->doc, GPDF_ERR_UNSUPPORTED, GPDF_DIAG_SIGNED, 0);
  }
  if (result == GPDF_OK) {
    result = check_weak(s);
  }
  if (result == GPDF_OK) {
    result = choose_security(s);
  }
  if (result == GPDF_OK) {
    result = version(s, &stated);
  }
  if (result == GPDF_OK && s->options.encryption == GPDF_ENCRYPTION_SET &&
      stated < 20) {
    stated = stated < 17 ? 17 : stated;
    result = declare_extension(s);
  }
  if (result == GPDF_OK) {
    result = original_id(s, id);
  }
  if (result != GPDF_OK) {
    return result;
  }
  s->streams = s->options.structure == GPDF_STRUCTURE_STREAMS ||
      (s->options.structure == GPDF_STRUCTURE_AUTO && stated >= 15 &&
          !s->options.linearize);
  if (s->streams && stated < 15) {
    stated = 15;
  }
  if (s->secure) {
    GPDF_Ref none = {0, 0};
    result = add_item(s, none, s->secure->dictionary, &s->encrypt);
    if (result != GPDF_OK) {
      return result;
    }
  }
  if (s->options.linearize) {
    return gpdf_save_linearized(s, id, stated);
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
  gpdf_save_choose_id(s, id);
  result = s->streams ? out_xref_stream(s, id) : out_table(s, id);
  return result == GPDF_OK ? gpdf_save_flush(s) : result;
}

/*
 * Attachments alone may be locked.  Their enciphered bytes can be written as
 * they are while the encryption is kept and, before revision 5, where the key
 * goes by the object's number, the numbers are too.  A stream to be enciphered
 * anew cannot be.
 */
static GPDF_Result check_locked(
    GPDF_Doc * doc, const GPDF_SaveOptions * options) {
  bool can;
  if (!doc->encrypted || doc->security->unlocked) {
    return GPDF_OK;
  }
  can = !options ||
      (options->encryption == GPDF_ENCRYPTION_KEEP &&
          (!options->linearize || doc->security->secrets.version >= 5));
  for (size_t i = 0; can && i < doc->slot_count; i++) {
    const gpdf_Slot * slot = &doc->slots[i];
    can = slot->edited == GPDF_EDIT_NONE ||
        slot->edited == GPDF_EDIT_DELETED ||
        slot->edit->type != GPDF_OBJECT_STREAM ||
        gpdf_security_stream_method(doc->security,
            slot->edit->as.stream.dictionary) == GPDF_CRYPT_NONE;
  }
  return can ? GPDF_OK
             : gpdf_doc_refuse(
                   doc, GPDF_ERR_MISMATCH, GPDF_DIAG_ENCRYPTED, 0);
}

GPDF_Result gpdf_doc_save(GPDF_Doc * doc, const GPDF_SaveOptions * options,
    GPDF_Write write, void * context) {
  Save s;
  Id id;
  GPDF_Result result;

  if (!doc || !write ||
      (options &&
          (options->mode < GPDF_SAVE_AUTO ||
              options->mode >= GPDF_SAVE_MODE_COUNT ||
              options->structure < GPDF_STRUCTURE_AUTO ||
              options->structure >= GPDF_STRUCTURE_COUNT ||
              options->compression_level < 0 ||
              options->compression_level > 9 ||
              (options->id && !options->id_length) ||
              (options->linearize &&
                  (options->mode == GPDF_SAVE_APPEND ||
                      options->structure == GPDF_STRUCTURE_STREAMS)) ||
              options->encryption < GPDF_ENCRYPTION_KEEP ||
              options->encryption >= GPDF_ENCRYPTION_COUNT ||
              (options->encryption == GPDF_ENCRYPTION_SET &&
                  !options->encrypt)))) {
    return GPDF_ERR_INVALID;
  }
  result = gpdf_doc_check_open(doc);
  if (result != GPDF_OK) {
    return result;
  }
  result = check_locked(doc, options);
  if (result != GPDF_OK) {
    return result;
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
    result = gpdf_arena_create(doc->allocator, &s.own);
  }
  if (result == GPDF_OK) {
    result = save(&s, &id);
  }
  gpdf_security_free(s.allocator, s.secure);
  gpdf_arena_destroy(s.own);
  s.allocator->free_fn(s.allocator->ctx, id.own);
  s.allocator->free_fn(s.allocator->ctx, s.items);
  s.allocator->free_fn(s.allocator->ctx, s.edge);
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
