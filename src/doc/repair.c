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
 * Repair: finding a damaged file's objects by reading all of it, and making a
 * trailer for what was found.
 *
 * The last definition of a number counts, and an object inside an object
 * stream is defined where its stream is.  A cross-reference section that can
 * still be read, and comes after that definition, deletes it when it lists the
 * number free at the next generation: that is what an update writes, and what
 * the free entries of a hybrid file or a table of nonsense do not.
 */

#include "doc.h"

#include "../crypt/secure.h"

#include "../object/internal.h"
#include "../object/lex.h"

#include <stdlib.h>
#include <string.h>

/* Bytes that failed or recovered parses may cost, for each byte of the file,
 * before the file is refused: each can read to the end of it. */
#define COST_PER_BYTE 4
#define COST_FLOOR 65536

/* A cross-reference section says that an object is gone. */
typedef struct Deletion {
  uint32_t number;
  uint16_t generation; /* The one the number would be used with next. */
  uint32_t order;      /* Where the section is, as for definitions. */
} Deletion;

typedef struct Scan {
  GPDF_Doc * doc;
  const uint8_t * data;
  size_t length;
  gpdf_Slot * found;
  size_t count;
  size_t capacity;
  uint32_t * streams; /* Indexes in `found` of object streams. */
  size_t stream_count;
  size_t stream_capacity;
  size_t trailer_capacity;
  Deletion * deletions;
  size_t deletion_count;
  size_t deletion_capacity;
  uint64_t xref_decoded;
  uint64_t cost;
  uint32_t order;
} Scan;

static void * grown(const GPDF_Allocator * a, void * items, size_t * capacity,
    size_t count, size_t size) {
  size_t next = *capacity ? *capacity * 2 : 16;
  void * moved;
  if (count < *capacity) {
    return items;
  }
  if (next > SIZE_MAX / size) {
    return NULL;
  }
  moved = a->realloc_fn(a->ctx, items, next * size);
  if (moved) {
    *capacity = next;
  }
  return moved;
}

static GPDF_Result charge(Scan * scan, size_t bytes) {
  scan->cost += bytes;
  if (scan->cost / COST_PER_BYTE > scan->length + COST_FLOOR) {
    return gpdf_doc_refuse(
        scan->doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_REPAIR, 0);
  }
  return GPDF_OK;
}

static GPDF_Result add(Scan * scan, const gpdf_Slot * slot) {
  GPDF_Doc * doc = scan->doc;
  gpdf_Slot * found;
  if (scan->count >= doc->limits.max_objects) {
    return gpdf_doc_refuse(
        doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_OBJECT_NUMBER, 0);
  }
  found = grown(doc->allocator, scan->found, &scan->capacity, scan->count,
      sizeof *found);
  if (!found) {
    return GPDF_ERR_OOM;
  }
  scan->found = found;
  found[scan->count++] = *slot;
  return GPDF_OK;
}

static GPDF_Result trailer_at(Scan * scan, uint64_t offset) {
  GPDF_Doc * doc = scan->doc;
  uint64_t * trailers = grown(doc->allocator, doc->trailers,
      &scan->trailer_capacity, doc->trailer_count, sizeof *trailers);
  if (!trailers) {
    return GPDF_ERR_OOM;
  }
  doc->trailers = trailers;
  trailers[doc->trailer_count++] = offset;
  return GPDF_OK;
}

static bool is_name(const GPDF_Object * object, const char * name) {
  return object && object->type == GPDF_OBJECT_NAME &&
      object->as.text.length == strlen(name) &&
      !memcmp(object->as.text.bytes, name, object->as.text.length);
}

/* The digits ending before `*at`, after white space; false if there are none. */
static bool number_before(
    const uint8_t * data, size_t * at, uint64_t * value) {
  size_t end = *at;
  size_t start;
  size_t i;
  while (end && gpdf_is_space(data[end - 1])) {
    end--;
  }
  if (end == *at) {
    return false;
  }
  start = end;
  while (start && data[start - 1] >= '0' && data[start - 1] <= '9') {
    start--;
  }
  if (start == end || end - start > 10) {
    return false;
  }
  *value = 0;
  for (i = start; i < end; i++) {
    *value = *value * 10 + (data[i] - '0');
  }
  *at = start;
  return true;
}

static GPDF_Result deletion(
    Scan * scan, uint64_t number, uint64_t generation, uint32_t order) {
  const GPDF_Allocator * a = scan->doc->allocator;
  Deletion * items;
  /* Generation 65535 is for numbers never to be used, not for one deleted. */
  if (!number || number > scan->doc->limits.max_objects || !generation ||
      generation >= UINT16_MAX) {
    return GPDF_OK;
  }
  /* A section may repeat itself; the file's size bounds how often. */
  items = grown(a, scan->deletions, &scan->deletion_capacity,
      scan->deletion_count, sizeof *items);
  if (!items) {
    return GPDF_ERR_OOM;
  }
  scan->deletions = items;
  items[scan->deletion_count].number = (uint32_t)number;
  items[scan->deletion_count].generation = (uint16_t)generation;
  items[scan->deletion_count++].order = order;
  return GPDF_OK;
}

/* `xref` at byte `at`: note what the table lists as free, as far as it reads. */
static GPDF_Result keyword_xref(Scan * scan, size_t at, size_t * next) {
  GPDF_Doc * doc = scan->doc;
  const uint32_t order = scan->order++;
  gpdf_Lexer lexer;
  gpdf_Token token;
  GPDF_Result result = GPDF_OK;
  uint64_t number = 0;
  uint64_t left = 0;
  uint64_t first = 0;
  unsigned held = 0; /* Integers read of an entry or a subsection's start. */

  gpdf_lexer_init(&lexer, scan->data + at + 4, scan->length - at - 4,
      doc->allocator, &doc->limits);
  while (result == GPDF_OK) {
    /* Only what a table is made of is read, so that no `xref` costs more than
     * its own table: a string or a comment could run to the end of the file. */
    size_t start = at + 4 + lexer.position;
    GPDF_Result read;
    while (start < scan->length && gpdf_is_space(scan->data[start])) {
      start++;
    }
    if (start == scan->length ||
        !((scan->data[start] >= '0' && scan->data[start] <= '9') ||
            scan->data[start] == 'n' || scan->data[start] == 'f')) {
      break;
    }
    read = gpdf_lex(&lexer, &token);
    if (read == GPDF_ERR_OOM) {
      result = read;
    } else if (read != GPDF_OK) {
      break;
    } else if (token.type == GPDF_TOKEN_INTEGER && token.integer >= 0 &&
        held < 2) {
      if (!held++) {
        first = (uint64_t)token.integer;
      } else if (!left) {
        number = first;
        left = (uint64_t)token.integer;
        held = 0;
      } else {
        first = (uint64_t)token.integer; /* The generation. */
      }
    } else if (held == 2 && left &&
        (gpdf_token_is(&token, "n") || gpdf_token_is(&token, "f"))) {
      if (gpdf_token_is(&token, "f")) {
        result = deletion(scan, number, first, order);
      }
      number++;
      left--;
      held = 0;
    } else {
      break;
    }
    *next = at + 4 + lexer.position;
  }
  gpdf_lexer_clear(&lexer);
  return result;
}

/* Note what a cross-reference stream lists as free. */
static GPDF_Result freed_by_stream(
    Scan * scan, const GPDF_Object * object, uint32_t order) {
  GPDF_Doc * doc = scan->doc;
  const GPDF_Object * dictionary = object->as.stream.dictionary;
  const GPDF_Object * w = gpdf_dictionary_find(dictionary, "W");
  const GPDF_Object * index = gpdf_dictionary_find(dictionary, "Index");
  const GPDF_Object * size = gpdf_dictionary_find(dictionary, "Size");
  GPDF_DecodeOptions options;
  GPDF_Decoded decoded;
  unsigned widths[3];
  size_t width = 0;
  size_t used = 0;
  size_t pairs = 1;
  GPDF_Result result;

  if (gpdf_array_count(w) != 3) {
    return GPDF_OK;
  }
  for (unsigned i = 0; i < 3; i++) {
    const GPDF_Object * one = gpdf_array_get(w, i);
    if (one->type != GPDF_OBJECT_INTEGER || one->as.integer < 0 ||
        one->as.integer > 8) {
      return GPDF_OK;
    }
    widths[i] = (unsigned)one->as.integer;
    width += widths[i];
  }
  if (index && index->type == GPDF_OBJECT_ARRAY) {
    pairs = gpdf_array_count(index) / 2;
  }
  memset(&options, 0, sizeof options);
  options.allocator = doc->allocator;
  options.limits = &doc->limits;
  options.decoded_total = &scan->xref_decoded;
  result = gpdf_stream_decode(object, &options, &decoded);
  if (result != GPDF_OK) {
    return result == GPDF_ERR_OOM ? result : GPDF_OK;
  }
  for (size_t pair = 0; result == GPDF_OK && width && pair < pairs; pair++) {
    const GPDF_Object * a = index && index->type == GPDF_OBJECT_ARRAY
        ? gpdf_array_get(index, pair * 2)
        : NULL;
    const GPDF_Object * b = a ? gpdf_array_get(index, pair * 2 + 1) : size;
    uint64_t first;
    uint64_t count;
    if ((a && (a->type != GPDF_OBJECT_INTEGER || a->as.integer < 0)) || !b ||
        b->type != GPDF_OBJECT_INTEGER || b->as.integer < 0) {
      break;
    }
    first = a ? (uint64_t)a->as.integer : 0;
    count = (uint64_t)b->as.integer;
    for (uint64_t n = 0;
         result == GPDF_OK && n < count && used + width <= decoded.length;
         n++) {
      uint64_t fields[3] = {widths[0] ? 0 : 1, 0, 0};
      for (unsigned i = 0; i < 3; i++) {
        for (unsigned k = 0; k < widths[i]; k++) {
          fields[i] = fields[i] << 8 | decoded.data[used++];
        }
      }
      if (!fields[0]) {
        result = deletion(scan, first + n, fields[2], order);
      }
    }
  }
  gpdf_decoded_clear(&decoded, doc->allocator);
  return result;
}

/* Take out what was deleted after its last definition. */
static void apply_deletions(Scan * scan) {
  for (size_t i = 0; i < scan->deletion_count; i++) {
    const Deletion * gone = &scan->deletions[i];
    size_t low = 0;
    size_t high = scan->count;
    while (low < high) {
      size_t middle = low + (high - low) / 2;
      if (scan->found[middle].number < gone->number) {
        low = middle + 1;
      } else {
        high = middle;
      }
    }
    if (low < scan->count && scan->found[low].number == gone->number) {
      gpdf_Slot * slot = &scan->found[low];
      const unsigned generation =
          slot->kind == GPDF_ENTRY_OFFSET ? slot->generation : 0;
      if (slot->kind != GPDF_ENTRY_FREE && slot->order < gone->order &&
          gone->generation == generation + 1) {
        slot->kind = GPDF_ENTRY_FREE;
        slot->generation = gone->generation;
      }
    }
  }
}

/*
 * `obj` at byte `at`: record the definition, and set `*next` to where the scan
 * goes on.
 */
static GPDF_Result object_at(Scan * scan, size_t at, size_t * next) {
  GPDF_Doc * doc = scan->doc;
  GPDF_ParseOptions options;
  GPDF_Parsed parsed;
  GPDF_Arena * arena = NULL;
  GPDF_Diagnostics * found = NULL;
  gpdf_Slot slot;
  uint64_t number = 0;
  uint64_t generation = 0;
  size_t start = at;
  GPDF_Result result;

  if (!number_before(scan->data, &start, &generation) ||
      !number_before(scan->data, &start, &number) || !number ||
      generation > UINT16_MAX) {
    return GPDF_OK;
  }
  if (number > doc->limits.max_objects) {
    return gpdf_doc_refuse(
        doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_OBJECT_NUMBER, start);
  }
  memset(&slot, 0, sizeof slot);
  slot.number = (uint32_t)number;
  slot.generation = (uint16_t)generation;
  slot.kind = GPDF_ENTRY_OFFSET;
  slot.where = start;
  slot.order = scan->order++;
  result = add(scan, &slot);
  if (result != GPDF_OK) {
    return result;
  }

  /* Read it, to step over its stream's data and to see what it is. */
  result = gpdf_arena_create(doc->allocator, &arena);
  if (result == GPDF_OK) {
    result = gpdf_diagnostics_create(
        doc->allocator, doc->limits.max_diagnostics, &found);
  }
  if (result == GPDF_OK) {
    memset(&options, 0, sizeof options);
    options.limits = &doc->limits;
    options.diagnostics = found;
    result = gpdf_parse_flagged(arena, scan->data + start,
        scan->length - start, &options, GPDF_PARSE_REPAIR, true, &parsed);
    if (result == GPDF_OK) {
      size_t i;
      bool recovered = false;
      for (i = 0; i < gpdf_diagnostics_count(found); i++) {
        recovered = recovered ||
            gpdf_diagnostics_get(found, i)->code ==
                GPDF_DIAG_STREAM_RECOVERED;
      }
      /* A guessed end may have taken later objects in: look again. */
      if (recovered) {
        result = charge(scan, parsed.consumed);
      } else if (start + parsed.consumed > *next) {
        *next = start + parsed.consumed;
      }
      if (result == GPDF_OK &&
          parsed.object->type == GPDF_OBJECT_STREAM) {
        const GPDF_Object * type =
            gpdf_dictionary_find(parsed.object, "Type");
        if (is_name(type, "XRef")) {
          result = trailer_at(scan, start);
          if (result == GPDF_OK) {
            result = freed_by_stream(scan, parsed.object, slot.order);
          }
        } else if (is_name(type, "ObjStm")) {
          uint32_t * streams = grown(doc->allocator, scan->streams,
              &scan->stream_capacity, scan->stream_count, sizeof *streams);
          if (!streams) {
            result = GPDF_ERR_OOM;
          } else {
            scan->streams = streams;
            streams[scan->stream_count++] = (uint32_t)(scan->count - 1);
          }
        }
      }
    } else if (result != GPDF_ERR_OOM) {
      /* It stays on record, so that asking for it says what is wrong. */
      result = charge(scan, parsed.consumed + 1);
    }
  }
  gpdf_diagnostics_destroy(found);
  gpdf_arena_destroy(arena);
  return result;
}

/* `trailer` at byte `at`, if a dictionary follows it. */
static GPDF_Result keyword_trailer(Scan * scan, size_t at, size_t * next) {
  GPDF_Doc * doc = scan->doc;
  GPDF_ParseOptions options;
  GPDF_Parsed parsed;
  GPDF_Arena * arena = NULL;
  GPDF_Result result = gpdf_arena_create(doc->allocator, &arena);

  if (result != GPDF_OK) {
    return result;
  }
  memset(&options, 0, sizeof options);
  options.limits = &doc->limits;
  result = gpdf_parse_flagged(arena, scan->data + at + 7,
      scan->length - at - 7, &options, GPDF_PARSE_REPAIR, false, &parsed);
  if (result == GPDF_OK) {
    if (parsed.object->type == GPDF_OBJECT_DICTIONARY) {
      *next = at + 7 + parsed.consumed;
      result = trailer_at(scan, at);
    }
  } else if (result != GPDF_ERR_OOM) {
    result = charge(scan, parsed.consumed + 1);
  }
  gpdf_arena_destroy(arena);
  return result;
}

static GPDF_Result read_all(Scan * scan) {
  const uint8_t * data = scan->data;
  size_t length = scan->length;
  size_t at = 0;

  while (at < length) {
    size_t next = at + 1;
    GPDF_Result result = GPDF_OK;
    bool starts = !at || !gpdf_is_regular(data[at - 1]);
    if (length - at >= 3 && !memcmp(data + at, "obj", 3) &&
        (length - at == 3 || !gpdf_is_regular(data[at + 3]))) {
      result = object_at(scan, at, &next);
    } else if (starts && length - at >= 7 &&
        !memcmp(data + at, "trailer", 7) &&
        (length - at == 7 || !gpdf_is_regular(data[at + 7]))) {
      result = keyword_trailer(scan, at, &next);
    } else if (starts && length - at > 4 && !memcmp(data + at, "xref", 4) &&
        gpdf_is_space(data[at + 4])) {
      result = keyword_xref(scan, at, &next);
    }
    if (result != GPDF_OK) {
      return result;
    }
    at = next;
  }
  return GPDF_OK;
}

/* By number, and of one number the last definition first. */
static int latest_first(const void * a, const void * b) {
  const gpdf_Slot * x = a;
  const gpdf_Slot * y = b;
  if (x->number != y->number) {
    return x->number < y->number ? -1 : 1;
  }
  if (x->order != y->order) {
    return x->order > y->order ? -1 : 1;
  }
  return x->index > y->index ? -1 : x->index < y->index;
}

static void keep_latest(Scan * scan) {
  size_t kept = 0;
  size_t i;
  if (scan->count) {
    qsort(scan->found, scan->count, sizeof *scan->found, latest_first);
  }
  for (i = 0; i < scan->count; i++) {
    if (!kept || scan->found[kept - 1].number != scan->found[i].number) {
      scan->found[kept++] = scan->found[i];
    }
  }
  scan->count = kept;
}

/* Add what one object stream holds; a stream that cannot be read holds none. */
static GPDF_Result members(Scan * scan, const gpdf_Slot * holder,
    uint64_t * decoded_total) {
  GPDF_Doc * doc = scan->doc;
  GPDF_ParseOptions options;
  GPDF_DecodeOptions decode;
  GPDF_Decoded decoded;
  GPDF_Parsed parsed;
  GPDF_Arena * arena = NULL;
  gpdf_ObjectStream * stream = NULL;
  const GPDF_Object * n;
  const GPDF_Object * first;
  GPDF_Result result = gpdf_arena_create(doc->allocator, &arena);
  uint32_t i;

  if (result != GPDF_OK) {
    return result;
  }
  memset(&options, 0, sizeof options);
  options.limits = &doc->limits;
  result = gpdf_parse_flagged(arena, scan->data + holder->where,
      scan->length - (size_t)holder->where, &options, GPDF_PARSE_REPAIR, true,
      &parsed);
  if (result != GPDF_OK) {
    goto done;
  }
  if (doc->security) {
    bool sound = true;
    result = gpdf_security_open(doc->security, arena, parsed.ref,
        parsed.object, doc->limits.max_nesting, &parsed.object, &sound);
    if (result != GPDF_OK) {
      goto done;
    }
  }
  n = gpdf_dictionary_find(parsed.object, "N");
  first = gpdf_dictionary_find(parsed.object, "First");
  if (!n || n->type != GPDF_OBJECT_INTEGER || n->as.integer < 0 || !first ||
      first->type != GPDF_OBJECT_INTEGER || first->as.integer < 0) {
    goto done;
  }
  if ((uint64_t)n->as.integer > doc->limits.max_object_stream_entries) {
    result = gpdf_doc_refuse(
        doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_OBJECT_STREAM, holder->where);
    goto done;
  }
  memset(&decode, 0, sizeof decode);
  decode.allocator = doc->allocator;
  decode.limits = &doc->limits;
  decode.decoded_total = decoded_total;
  result = gpdf_stream_decode(parsed.object, &decode, &decoded);
  if (result != GPDF_OK) {
    if (result == GPDF_ERR_LIMIT) {
      doc->failure = decoded.failure;
    }
    goto done;
  }
  if (decoded.stopped != GPDF_FILTER_NONE ||
      (uint64_t)first->as.integer > decoded.length ||
      (uint64_t)n->as.integer > ((uint64_t)first->as.integer + 1) / 4) {
    gpdf_decoded_clear(&decoded, doc->allocator);
    goto done;
  }
  stream = doc->allocator->calloc_fn(doc->allocator->ctx, 1, sizeof *stream);
  if (!stream) {
    gpdf_decoded_clear(&decoded, doc->allocator);
    result = GPDF_ERR_OOM;
    goto done;
  }
  stream->data = decoded.data;
  stream->length = decoded.length;
  stream->first = (size_t)first->as.integer;
  stream->count = (uint32_t)n->as.integer;
  result = gpdf_doc_index_stream(doc, stream, holder->where);
  for (i = 0; result == GPDF_OK && i < stream->count; i++) {
    gpdf_Slot slot;
    if (!stream->numbers[i] || stream->numbers[i] == holder->number) {
      continue;
    }
    if (stream->numbers[i] > doc->limits.max_objects) {
      result = gpdf_doc_refuse(doc, GPDF_ERR_LIMIT,
          GPDF_DIAG_LIMIT_OBJECT_NUMBER, holder->where);
      break;
    }
    memset(&slot, 0, sizeof slot);
    slot.number = stream->numbers[i];
    slot.kind = GPDF_ENTRY_COMPRESSED;
    slot.where = holder->number;
    slot.index = i;
    slot.order = holder->order;
    result = add(scan, &slot);
  }
  gpdf_doc_free_stream(doc, stream);
done:
  gpdf_arena_destroy(arena);
  /* What one stream lacks is not the file's failure. */
  return result == GPDF_ERR_OOM || result == GPDF_ERR_LIMIT ? result : GPDF_OK;
}

static GPDF_Result secure_found(Scan * scan);

GPDF_Result gpdf_doc_scan(GPDF_Doc * doc) {
  Scan scan;
  gpdf_View view;
  GPDF_Result result;
  uint64_t decoded_total = 0;
  gpdf_Slot * holders = NULL;
  size_t holder_count = 0;
  size_t i;

  if (doc->scanned) {
    return GPDF_OK;
  }
  if (doc->source->size > doc->limits.max_repair_scan_bytes) {
    return gpdf_doc_refuse(doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_REPAIR, 0);
  }
  result = gpdf_source_view(
      doc->source, doc->allocator, 0, doc->source->size, &view);
  if (result != GPDF_OK) {
    return result;
  }
  memset(&scan, 0, sizeof scan);
  scan.doc = doc;
  scan.data = view.data;
  scan.length = view.length;
  doc->trailer_count = 0;

  result = read_all(&scan);
  /* The object streams that still stand, copied: adding moves the array. */
  if (result == GPDF_OK && scan.stream_count) {
    holders = doc->allocator->malloc_fn(
        doc->allocator->ctx, scan.stream_count * sizeof *holders);
    if (!holders) {
      result = GPDF_ERR_OOM;
    } else {
      for (i = 0; i < scan.stream_count; i++) {
        holders[i] = scan.found[scan.streams[i]];
      }
      holder_count = scan.stream_count;
    }
  }
  if (result == GPDF_OK) {
    keep_latest(&scan);
  }
  /* The object streams of an encrypted file need its key, so the trailers
   * found are asked for it first. */
  if (result == GPDF_OK && holder_count) {
    result = secure_found(&scan);
  }
  for (i = 0; result == GPDF_OK && i < holder_count; i++) {
    size_t low = 0;
    size_t high = scan.count;
    while (low < high) {
      size_t middle = low + (high - low) / 2;
      if (scan.found[middle].number < holders[i].number) {
        low = middle + 1;
      } else {
        high = middle;
      }
    }
    if (low < scan.count && scan.found[low].number == holders[i].number &&
        scan.found[low].kind == GPDF_ENTRY_OFFSET &&
        scan.found[low].where == holders[i].where) {
      size_t before = scan.count;
      result = members(&scan, &holders[i], &decoded_total);
      /* Keep the array sorted by number for the next look. */
      if (result == GPDF_OK && scan.count != before) {
        keep_latest(&scan);
      }
    }
  }
  /* Reading the security handler can follow a reference that sets off a scan
   * inside this one.  Its result is the same file's, and stands. */
  if (result == GPDF_OK && !doc->scanned) {
    apply_deletions(&scan);
    doc->found = scan.found;
    doc->found_count = scan.count;
    doc->scanned = true;
  } else {
    doc->allocator->free_fn(doc->allocator->ctx, scan.found);
    if (!doc->scanned) {
      doc->trailer_count = 0;
    }
  }
  doc->allocator->free_fn(doc->allocator->ctx, holders);
  doc->allocator->free_fn(doc->allocator->ctx, scan.streams);
  doc->allocator->free_fn(doc->allocator->ctx, scan.deletions);
  gpdf_view_release(&view, doc->allocator);
  return result;
}

/* The keys a rebuilt trailer takes from the trailers found. */
static const char * const keys[] = {"Root", "Info", "Encrypt", "ID"};
#define KEYS (sizeof keys / sizeof *keys)

/* Take from each trailer in file order, so that a later one wins. */
static GPDF_Result gather(GPDF_Doc * doc, const GPDF_Object ** values) {
  size_t i;
  size_t k;
  for (i = 0; i < doc->trailer_count; i++) {
    gpdf_View view;
    GPDF_ParseOptions options;
    GPDF_Parsed parsed;
    uint64_t at = doc->trailers[i];
    /* A trailer ends before the next begins, so all of them are read once. */
    uint64_t end = i + 1 < doc->trailer_count && doc->trailers[i + 1] > at
        ? doc->trailers[i + 1]
        : doc->source->size;
    bool indirect;
    GPDF_Result result = gpdf_source_view(
        doc->source, doc->allocator, at, end - at, &view);

    if (result != GPDF_OK) {
      return result;
    }
    indirect = view.length < 7 || memcmp(view.data, "trailer", 7);
    memset(&options, 0, sizeof options);
    options.limits = &doc->limits;
    result = gpdf_parse_flagged(doc->fixed, view.data + (indirect ? 0 : 7),
        view.length - (indirect ? 0 : 7), &options, GPDF_PARSE_REPAIR,
        indirect, &parsed);
    gpdf_view_release(&view, doc->allocator);
    if (result == GPDF_ERR_OOM) {
      return result;
    }
    if (result != GPDF_OK) {
      continue;
    }
    for (k = 0; k < KEYS; k++) {
      const GPDF_Object * value =
          gpdf_dictionary_find(parsed.object, keys[k]);
      if (value && value->type != GPDF_OBJECT_NULL) {
        values[k] = value;
      }
    }
  }
  return GPDF_OK;
}

/* Read the encryption the trailers name, if any and if not read already. */
static GPDF_Result secure_found(Scan * scan) {
  GPDF_Doc * doc = scan->doc;
  const GPDF_Object * values[KEYS] = {NULL};
  const GPDF_Object * encrypt;
  GPDF_Result result;
  size_t i;

  if (doc->security) {
    return GPDF_OK;
  }
  result = gather(doc, values);
  encrypt = values[2];
  if (result != GPDF_OK || !encrypt) {
    return result;
  }
  if (encrypt->type == GPDF_OBJECT_REFERENCE) {
    /* The slots are not the scan's yet: read it from where it was found. */
    for (i = 0; i < scan->count; i++) {
      const gpdf_Slot * slot = &scan->found[i];
      if (slot->number == encrypt->as.ref.number &&
          slot->kind == GPDF_ENTRY_OFFSET) {
        GPDF_Parsed parsed;
        result = gpdf_doc_parse_at(
            doc, doc->fixed, slot->where, NULL, true, &parsed);
        if (result == GPDF_ERR_OOM || result == GPDF_ERR_IO ||
            result == GPDF_ERR_LIMIT) {
          return result;
        }
        if (result != GPDF_OK) {
          return GPDF_OK;
        }
        result = gpdf_doc_secure(doc, parsed.object, values[3]);
        if (result == GPDF_OK) {
          doc->security->number = slot->number;
        }
        return result;
      }
    }
    return GPDF_OK;
  }
  return gpdf_doc_secure(doc, encrypt, values[3]);
}

static GPDF_Result build(
    GPDF_Doc * doc, const GPDF_Object * const * values) {
  const GPDF_Object * names[KEYS + 1];
  const GPDF_Object * kept[KEYS + 1];
  uint64_t size =
      doc->slot_count ? (uint64_t)doc->slots[doc->slot_count - 1].number + 1 : 0;
  size_t count = 0;
  size_t k;
  GPDF_Result result =
      gpdf_object_new_name(doc->fixed, "Size", 4, &names[0]);

  if (result == GPDF_OK) {
    result = gpdf_object_new_integer(doc->fixed, (int64_t)size, &kept[0]);
  }
  count = 1;
  for (k = 0; result == GPDF_OK && k < KEYS; k++) {
    if (values[k]) {
      result = gpdf_object_new_name(
          doc->fixed, keys[k], strlen(keys[k]), &names[count]);
      kept[count++] = values[k];
    }
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_dictionary(
        doc->fixed, names, kept, count, &doc->trailer);
  }
  return result;
}

/* Whether `/Root` leads to a catalog, or at least to a dictionary. */
static GPDF_Result root_of(GPDF_Doc * doc, const GPDF_Object * root,
    bool * dictionary, bool * catalog) {
  const GPDF_Object * object = NULL;
  GPDF_Result result;
  *dictionary = *catalog = false;
  if (!root || root->type != GPDF_OBJECT_REFERENCE) {
    return GPDF_OK;
  }
  result = gpdf_doc_resolve(doc, root->as.ref, &object);
  if (result == GPDF_ERR_OOM || result == GPDF_ERR_IO ||
      result == GPDF_ERR_LIMIT) {
    return result;
  }
  if (result == GPDF_OK && object->type == GPDF_OBJECT_DICTIONARY) {
    const GPDF_Object * type = gpdf_dictionary_find(object, "Type");
    const GPDF_Object * pages = gpdf_dictionary_find(object, "Pages");
    *dictionary = true;
    *catalog = is_name(type, "Catalog");
    /* One that says no type, and has the page tree, is one too. */
    if (!type && pages && pages->type == GPDF_OBJECT_REFERENCE) {
      result = gpdf_doc_resolve(doc, pages->as.ref, &pages);
      if (result == GPDF_ERR_OOM || result == GPDF_ERR_IO ||
          result == GPDF_ERR_LIMIT) {
        return result;
      }
      *catalog = result == GPDF_OK && pages->type == GPDF_OBJECT_DICTIONARY &&
          is_name(gpdf_dictionary_find(pages, "Type"), "Pages");
    }
  }
  return GPDF_OK;
}

GPDF_Result gpdf_doc_rebuild(GPDF_Doc * doc) {
  const GPDF_Object * values[KEYS] = {NULL};
  bool dictionary = false;
  bool catalog = false;
  GPDF_Result result = gpdf_doc_scan(doc);
  gpdf_Slot * slots;
  size_t i;

  if (result != GPDF_OK) {
    return result;
  }
  slots = doc->allocator->malloc_fn(doc->allocator->ctx,
      (doc->found_count ? doc->found_count : 1) * sizeof *slots);
  if (!slots) {
    return GPDF_ERR_OOM;
  }
  if (doc->found_count) {
    memcpy(slots, doc->found, doc->found_count * sizeof *slots);
  }
  doc->allocator->free_fn(doc->allocator->ctx, doc->slots);
  doc->slots = slots;
  doc->slot_count = doc->slot_capacity = doc->found_count;
  doc->base = 0; /* What was found is placed from the file's start. */
  doc->rebuilt = true;
  doc->repaired = true;
  doc->trailer = NULL;
  gpdf_diagnostics_add(doc->diagnostics, GPDF_DIAG_XREF_REBUILT, 0);

  result = gather(doc, values);
  if (result == GPDF_OK) {
    result = build(doc, values);
  }
  if (result != GPDF_OK) {
    return result;
  }
  /* The catalog decides whether this is encrypted only once it is found. */
  doc->encrypted = values[2] != NULL;
  if (doc->encrypted) {
    result = gpdf_doc_secure(doc, values[2], values[3]);
    if (result != GPDF_OK) {
      return result;
    }
  }
  result = root_of(doc, values[0], &dictionary, &catalog);
  for (i = doc->slot_count; result == GPDF_OK && !catalog && i-- > 0;) {
    GPDF_Ref ref = {doc->slots[i].number,
        doc->slots[i].kind == GPDF_ENTRY_OFFSET ? doc->slots[i].generation
                                                : 0};
    const GPDF_Object * reference = NULL;
    bool is_dictionary = false;
    result = gpdf_object_new_reference(doc->fixed, ref, &reference);
    if (result == GPDF_OK) {
      result = root_of(doc, reference, &is_dictionary, &catalog);
    }
    if (result == GPDF_OK && catalog) {
      values[0] = reference;
      result = build(doc, values);
    }
  }
  return result;
}
