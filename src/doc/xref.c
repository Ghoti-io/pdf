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
 * Cross-reference tables (7.5.4), trailers (7.5.5), incremental updates (7.5.6),
 * cross-reference streams and hybrid files (7.5.8).
 *
 * The chain is read from the newest revision to the oldest, and within one from
 * the table to the stream its `/XRefStm` names, so the first entry read for an
 * object number is the one that counts.
 */

#include "doc.h"

#include "../object/internal.h"
#include "../object/lex.h"

#include <stdlib.h>
#include <string.h>

/* How far from the end `startxref` is looked for. */
#define TAIL_BYTES 4096
#define FIRST_WINDOW 4096

typedef struct Chain {
  GPDF_Doc * doc;
  uint64_t * seen; /* Sections read, to find a loop. */
  size_t seen_count;
  size_t seen_capacity;
  uint32_t sections;
  uint32_t order;
} Chain;

static GPDF_Result broken(GPDF_Doc * doc, uint64_t offset) {
  return gpdf_doc_refuse(
      doc, GPDF_ERR_CORRUPT, GPDF_DIAG_XREF_BROKEN, offset);
}

static void * grown(GPDF_Doc * doc, void * items, size_t * capacity,
    size_t count, size_t size) {
  size_t next = *capacity ? *capacity * 2 : 16;
  void * moved;
  if (count < *capacity) {
    return items;
  }
  if (next > SIZE_MAX / size) {
    return NULL;
  }
  moved = doc->allocator->realloc_fn(doc->allocator->ctx, items, next * size);
  if (moved) {
    *capacity = next;
  }
  return moved;
}

/* A section or subsection starts: hold the count to its limit. */
static GPDF_Result section(Chain * chain, uint64_t offset) {
  if (++chain->sections > chain->doc->limits.max_xref_sections) {
    return gpdf_doc_refuse(chain->doc, GPDF_ERR_LIMIT,
        GPDF_DIAG_LIMIT_XREF_SECTIONS, offset);
  }
  return GPDF_OK;
}

static GPDF_Result add(Chain * chain, const gpdf_Slot * slot, uint64_t offset) {
  GPDF_Doc * doc = chain->doc;
  gpdf_Slot * slots;
  if (slot->number > doc->limits.max_objects ||
      doc->slot_count >= doc->limits.max_objects) {
    return gpdf_doc_refuse(
        doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_OBJECT_NUMBER, offset);
  }
  slots = grown(doc, doc->slots, &doc->slot_capacity, doc->slot_count,
      sizeof *slots);
  if (!slots) {
    return GPDF_ERR_OOM;
  }
  doc->slots = slots;
  slots[doc->slot_count] = *slot;
  slots[doc->slot_count].order = chain->order++;
  doc->slot_count++;
  return GPDF_OK;
}

/* A dictionary entry that must be a direct whole number, not negative. */
static bool integer_of(const GPDF_Object * dictionary, const char * key,
    uint64_t * out) {
  const GPDF_Object * entry = gpdf_dictionary_find(dictionary, key);
  if (!entry || entry->type != GPDF_OBJECT_INTEGER || entry->as.integer < 0) {
    return false;
  }
  *out = (uint64_t)entry->as.integer;
  return true;
}

/* ---- A table ----------------------------------------------------------- */

/* The free entries of a table, held until its `/XRefStm` has been read. */
typedef struct Freed {
  gpdf_Slot * items;
  size_t count;
  size_t capacity;
} Freed;

/*
 * Read one table and its trailer from a window that starts at `xref`.  Return
 * ::GPDF_ERR_CORRUPT for what may only be the window ending.
 */
static GPDF_Result table(Chain * chain, const gpdf_View * view, uint64_t at,
    Freed * freed, const GPDF_Object ** trailer) {
  GPDF_Doc * doc = chain->doc;
  gpdf_Lexer lexer;
  gpdf_Token token;
  GPDF_Result result;
  bool odd = false;
  size_t end = 0;

  gpdf_lexer_init(
      &lexer, view->data, view->length, doc->allocator, &doc->limits);
  result = gpdf_lex(&lexer, &token);
  if (result == GPDF_OK && !gpdf_token_is(&token, "xref")) {
    result = GPDF_ERR_CORRUPT;
  }
  while (result == GPDF_OK) {
    int64_t first;
    int64_t count;
    int64_t i;

    result = gpdf_lex(&lexer, &token);
    if (result != GPDF_OK || gpdf_token_is(&token, "trailer")) {
      break;
    }
    if (token.type != GPDF_TOKEN_INTEGER || token.integer < 0) {
      result = GPDF_ERR_CORRUPT;
      break;
    }
    first = token.integer;
    result = gpdf_lex(&lexer, &token);
    if (result != GPDF_OK) {
      break;
    }
    if (token.type != GPDF_TOKEN_INTEGER || token.integer < 0 ||
        first > UINT32_MAX || token.integer > UINT32_MAX) {
      result = GPDF_ERR_CORRUPT;
      break;
    }
    count = token.integer;
    result = section(chain, at + lexer.position);
    for (i = 0; result == GPDF_OK && i < count; i++) {
      gpdf_Slot slot;
      gpdf_Token where;
      gpdf_Token generation;
      size_t start;

      memset(&slot, 0, sizeof slot);
      gpdf_lexer_skip(&lexer);
      start = lexer.position;
      result = gpdf_lex(&lexer, &where);
      if (result == GPDF_OK) {
        result = gpdf_lex(&lexer, &generation);
      }
      if (result == GPDF_OK) {
        result = gpdf_lex(&lexer, &token);
      }
      if (result != GPDF_OK) {
        break;
      }
      /* A free entry's generation says nothing here, so one past 65535 is
       * only odd. */
      if (where.type != GPDF_TOKEN_INTEGER || where.integer < 0 ||
          generation.type != GPDF_TOKEN_INTEGER || generation.integer < 0 ||
          (!gpdf_token_is(&token, "n") && !gpdf_token_is(&token, "f")) ||
          (generation.integer > UINT16_MAX && where.integer &&
              gpdf_token_is(&token, "n"))) {
        result = GPDF_ERR_CORRUPT;
        break;
      }
      /* Twenty bytes, the last two the end of the line. */
      end = lexer.position;
      if (end - start != 18 || lexer.length - end < 2 ||
          !gpdf_is_space(lexer.data[end]) ||
          !gpdf_is_space(lexer.data[end + 1])) {
        odd = true;
      }
      /* A table said to start at 1 whose first entry is object 0's. */
      if (i == 0 && first == 1 && gpdf_token_is(&token, "f") &&
          where.integer == 0 && generation.integer == UINT16_MAX) {
        first = 0;
        odd = true;
      }
      slot.number = (uint32_t)(first + i);
      if (generation.integer > UINT16_MAX) {
        generation.integer = UINT16_MAX;
        odd = true;
      }
      slot.generation = (uint16_t)generation.integer;
      slot.where = (uint64_t)where.integer;
      slot.kind = GPDF_ENTRY_FREE;
      if (gpdf_token_is(&token, "n")) {
        if (where.integer && slot.number) {
          slot.kind = GPDF_ENTRY_OFFSET;
        } else {
          odd = true;
        }
      }
      if (first + i > UINT32_MAX) {
        result = GPDF_ERR_CORRUPT;
      } else if (slot.kind != GPDF_ENTRY_FREE) {
        result = add(chain, &slot, at + start);
      } else if (freed->count >= doc->limits.max_objects) {
        result = gpdf_doc_refuse(doc, GPDF_ERR_LIMIT,
            GPDF_DIAG_LIMIT_OBJECT_NUMBER, at + start);
      } else {
        gpdf_Slot * items = grown(
            doc, freed->items, &freed->capacity, freed->count, sizeof *items);
        if (!items) {
          result = GPDF_ERR_OOM;
        } else {
          freed->items = items;
          items[freed->count++] = slot;
        }
      }
    }
  }
  if (result == GPDF_OK) {
    GPDF_ParseOptions options;
    GPDF_Parsed parsed;
    memset(&options, 0, sizeof options);
    options.limits = &doc->limits;
    result = gpdf_object_parse(doc->fixed, view->data + lexer.position,
        view->length - lexer.position, &options, &parsed);
    if (result == GPDF_OK) {
      if (parsed.object->type != GPDF_OBJECT_DICTIONARY) {
        result = GPDF_ERR_CORRUPT;
      } else {
        *trailer = parsed.object;
      }
    }
  }
  gpdf_lexer_clear(&lexer);
  if (result == GPDF_OK && odd) {
    gpdf_diagnostics_add(doc->diagnostics, GPDF_DIAG_XREF_SHAPE, at);
  }
  return result;
}

/* A table, with as large a window as it needs. */
static GPDF_Result read_table(Chain * chain, uint64_t at, Freed * freed,
    const GPDF_Object ** trailer) {
  GPDF_Doc * doc = chain->doc;
  uint64_t want = FIRST_WINDOW;
  for (;;) {
    gpdf_View view;
    size_t slots = doc->slot_count;
    uint32_t sections = chain->sections;
    size_t frees = freed->count;
    GPDF_Result result = gpdf_source_view(
        doc->source, doc->allocator, at, want, &view);
    if (result != GPDF_OK) {
      return result;
    }
    result = table(chain, &view, at, freed, trailer);
    gpdf_view_release(&view, doc->allocator);
    if (result != GPDF_ERR_CORRUPT) {
      return result;
    }
    if (view.at_end || want >= doc->source->size) {
      return broken(doc, at);
    }
    doc->slot_count = slots;
    chain->sections = sections;
    freed->count = frees;
    want *= 4;
  }
}

/* ---- A stream ---------------------------------------------------------- */

static uint64_t field(const uint8_t ** at, unsigned width) {
  uint64_t value = 0;
  while (width--) {
    value = value << 8 | *(*at)++;
  }
  return value;
}

static GPDF_Result entries(Chain * chain, const GPDF_Object * dictionary,
    const uint8_t * data, size_t length, uint64_t at) {
  GPDF_Doc * doc = chain->doc;
  const GPDF_Object * w = gpdf_dictionary_find(dictionary, "W");
  const GPDF_Object * index = gpdf_dictionary_find(dictionary, "Index");
  unsigned widths[3];
  unsigned width = 0;
  uint64_t size;
  size_t pairs;
  size_t pair;
  size_t used = 0;
  unsigned i;

  if (!integer_of(dictionary, "Size", &size) ||
      gpdf_array_count(w) != 3) {
    return broken(doc, at);
  }
  for (i = 0; i < 3; i++) {
    const GPDF_Object * one = gpdf_array_get(w, i);
    if (one->type != GPDF_OBJECT_INTEGER || one->as.integer < 0 ||
        one->as.integer > 8) {
      return broken(doc, at);
    }
    widths[i] = (unsigned)one->as.integer;
    width += widths[i];
  }
  if (!width) {
    return broken(doc, at);
  }
  if (index && index->type != GPDF_OBJECT_NULL &&
      (index->type != GPDF_OBJECT_ARRAY || gpdf_array_count(index) % 2)) {
    return broken(doc, at);
  }
  pairs = index && index->type == GPDF_OBJECT_ARRAY
      ? gpdf_array_count(index) / 2
      : 1;
  for (pair = 0; pair < pairs; pair++) {
    uint64_t first = 0;
    uint64_t count = size;
    uint64_t n;
    GPDF_Result result;

    if (index && index->type == GPDF_OBJECT_ARRAY) {
      const GPDF_Object * a = gpdf_array_get(index, pair * 2);
      const GPDF_Object * b = gpdf_array_get(index, pair * 2 + 1);
      if (a->type != GPDF_OBJECT_INTEGER || a->as.integer < 0 ||
          b->type != GPDF_OBJECT_INTEGER || b->as.integer < 0) {
        return broken(doc, at);
      }
      first = (uint64_t)a->as.integer;
      count = (uint64_t)b->as.integer;
    }
    if (first > UINT32_MAX || count > UINT32_MAX ||
        first + count > UINT32_MAX || count > (length - used) / width) {
      return broken(doc, at);
    }
    result = section(chain, at);
    if (result != GPDF_OK) {
      return result;
    }
    for (n = 0; n < count; n++) {
      const uint8_t * p = data + used;
      uint64_t type = widths[0] ? field(&p, widths[0]) : 1;
      uint64_t second = field(&p, widths[1]);
      uint64_t third = field(&p, widths[2]);
      gpdf_Slot slot;

      used += width;
      memset(&slot, 0, sizeof slot);
      slot.number = (uint32_t)(first + n);
      slot.kind = GPDF_ENTRY_FREE;
      if (type == 1 && slot.number && second) {
        if (third > UINT16_MAX) {
          return broken(doc, at);
        }
        slot.kind = GPDF_ENTRY_OFFSET;
        slot.where = second;
        slot.generation = (uint16_t)third;
      } else if (type == 2 && slot.number) {
        if (!second || second > UINT32_MAX || third > UINT32_MAX) {
          return broken(doc, at);
        }
        slot.kind = GPDF_ENTRY_COMPRESSED;
        slot.where = second;
        slot.index = (uint32_t)third;
      }
      result = add(chain, &slot, at);
      if (result != GPDF_OK) {
        return result;
      }
    }
  }
  if (used != length) {
    gpdf_diagnostics_add(doc->diagnostics, GPDF_DIAG_XREF_SHAPE, at);
  }
  return GPDF_OK;
}

static GPDF_Result read_stream(
    Chain * chain, uint64_t at, const GPDF_Object ** trailer) {
  GPDF_Doc * doc = chain->doc;
  GPDF_Parsed parsed;
  GPDF_DecodeOptions options;
  GPDF_Decoded decoded;
  const GPDF_Object * type;
  GPDF_Result result =
      gpdf_doc_parse_at(doc, doc->fixed, at, NULL, !doc->strict, &parsed);

  /* Its length is direct, so one that needs another object's is not it. */
  if (result == GPDF_ERR_UNSUPPORTED) {
    return broken(doc, at);
  }
  if (result != GPDF_OK) {
    return result;
  }
  if (parsed.object->type != GPDF_OBJECT_STREAM) {
    return broken(doc, at);
  }
  type = gpdf_dictionary_find(parsed.object, "Type");
  if (!type || type->type != GPDF_OBJECT_NAME || type->as.text.length != 4 ||
      memcmp(type->as.text.bytes, "XRef", 4)) {
    return broken(doc, at);
  }
  memset(&options, 0, sizeof options);
  options.allocator = doc->allocator;
  options.limits = &doc->limits;
  options.diagnostics = NULL;
  options.decoded_total = &doc->decoded_total;
  result = gpdf_stream_decode(parsed.object, &options, &decoded);
  if (result != GPDF_OK) {
    return result == GPDF_ERR_OOM
        ? result
        : gpdf_doc_refuse(doc, result, decoded.failure.code, at);
  }
  if (decoded.stopped != GPDF_FILTER_NONE) {
    result = broken(doc, at);
  } else {
    result = entries(chain, parsed.object->as.stream.dictionary,
        decoded.data, decoded.length, at);
  }
  gpdf_decoded_clear(&decoded, doc->allocator);
  if (result == GPDF_OK) {
    *trailer = parsed.object->as.stream.dictionary;
  }
  return result;
}

/* ---- The chain --------------------------------------------------------- */

/* Whether a byte of the file starts `xref`, or an indirect object. */
static GPDF_Result starts_section(
    GPDF_Doc * doc, uint64_t at, int * kind) {
  gpdf_View view;
  gpdf_Lexer lexer;
  gpdf_Token token;
  GPDF_Result result =
      gpdf_source_view(doc->source, doc->allocator, at, 64, &view);

  *kind = 0;
  if (result != GPDF_OK) {
    return result;
  }
  gpdf_lexer_init(&lexer, view.data, view.length, doc->allocator, &doc->limits);
  result = gpdf_lex(&lexer, &token);
  if (result == GPDF_OK && gpdf_token_is(&token, "xref")) {
    *kind = 1;
  } else if (result == GPDF_OK && token.type == GPDF_TOKEN_INTEGER) {
    result = gpdf_lex(&lexer, &token);
    if (result == GPDF_OK && token.type == GPDF_TOKEN_INTEGER) {
      result = gpdf_lex(&lexer, &token);
      if (result == GPDF_OK && gpdf_token_is(&token, "obj")) {
        *kind = 2;
      }
    }
  }
  gpdf_lexer_clear(&lexer);
  gpdf_view_release(&view, doc->allocator);
  return result == GPDF_ERR_OOM ? result : GPDF_OK;
}

/*
 * Whether an object or a trailer starts in these bytes.  After the last
 * `startxref` there should be neither: one there means the newest revision's end is damaged or cut
 * off, and the `startxref` found is an older revision's.
 */
static bool more_follows(const uint8_t * data, size_t length) {
  size_t i;
  for (i = 1; i + 7 <= length; i++) {
    if (!memcmp(data + i, "trailer", 7) && gpdf_is_space(data[i - 1])) {
      return true;
    }
  }
  for (i = 4; i + 3 <= length; i++) {
    if (!memcmp(data + i, "obj", 3) && gpdf_is_space(data[i - 1]) &&
        data[i - 2] >= '0' && data[i - 2] <= '9' &&
        (i + 3 == length || !gpdf_is_regular(data[i + 3]))) {
      size_t at = i - 2;
      while (at && data[at - 1] >= '0' && data[at - 1] <= '9') {
        at--;
      }
      if (at >= 2 && gpdf_is_space(data[at - 1]) && data[at - 2] >= '0' &&
          data[at - 2] <= '9') {
        return true;
      }
    }
  }
  return false;
}

/* The offset after the last `startxref`. */
static GPDF_Result start(GPDF_Doc * doc, uint64_t * out) {
  uint64_t size = doc->source->size;
  uint64_t from = size > TAIL_BYTES ? size - TAIL_BYTES : 0;
  gpdf_View view;
  GPDF_Result result = gpdf_source_view(
      doc->source, doc->allocator, from, TAIL_BYTES, &view);
  size_t i;

  if (result != GPDF_OK) {
    return result;
  }
  result = GPDF_ERR_CORRUPT;
  for (i = view.length >= 9 ? view.length - 9 + 1 : 0; i-- > 0;) {
    if (!memcmp(view.data + i, "startxref", 9)) {
      gpdf_Lexer lexer;
      gpdf_Token token;
      gpdf_lexer_init(&lexer, view.data + i + 9, view.length - i - 9,
          doc->allocator, &doc->limits);
      result = gpdf_lex(&lexer, &token);
      if (result == GPDF_OK) {
        if (token.type == GPDF_TOKEN_INTEGER && token.integer >= 0) {
          *out = (uint64_t)token.integer;
        } else {
          result = GPDF_ERR_CORRUPT;
        }
      }
      gpdf_lexer_clear(&lexer);
      if (result == GPDF_OK && !doc->strict &&
          more_follows(view.data + i + 9, view.length - i - 9)) {
        result = GPDF_ERR_CORRUPT;
      }
      break;
    }
  }
  gpdf_view_release(&view, doc->allocator);
  if (result == GPDF_ERR_CORRUPT) {
    return gpdf_doc_refuse(doc, result, GPDF_DIAG_NO_STARTXREF, from);
  }
  return result;
}

static GPDF_Result visit(Chain * chain, uint64_t at) {
  GPDF_Doc * doc = chain->doc;
  uint64_t * seen;
  size_t i;
  for (i = 0; i < chain->seen_count; i++) {
    if (chain->seen[i] == at) {
      return gpdf_doc_refuse(doc, GPDF_ERR_CORRUPT, GPDF_DIAG_XREF_LOOP, at);
    }
  }
  seen = grown(doc, chain->seen, &chain->seen_capacity, chain->seen_count,
      sizeof *seen);
  if (!seen) {
    return GPDF_ERR_OOM;
  }
  chain->seen = seen;
  seen[chain->seen_count++] = at;
  return GPDF_OK;
}

/* One revision: a table and perhaps the stream it names, or a stream. */
static GPDF_Result revision(
    Chain * chain, uint64_t offset, const GPDF_Object ** trailer) {
  GPDF_Doc * doc = chain->doc;
  uint64_t at;
  int kind = 0;
  GPDF_Result result;
  Freed freed = {NULL, 0, 0};
  size_t i;

  if (offset >= doc->source->size - doc->base) {
    return broken(doc, offset);
  }
  at = doc->base + offset;
  result = visit(chain, at);
  if (result == GPDF_OK) {
    result = starts_section(doc, at, &kind);
  }
  if (result != GPDF_OK) {
    return result;
  }
  if (kind == 2) {
    return read_stream(chain, at, trailer);
  }
  if (kind != 1) {
    return broken(doc, at);
  }
  result = read_table(chain, at, &freed, trailer);
  if (result == GPDF_OK) {
    uint64_t hidden;
    if (integer_of(*trailer, "XRefStm", &hidden)) {
      const GPDF_Object * ignored = NULL;
      if (hidden >= doc->source->size - doc->base) {
        result = broken(doc, at);
      } else {
        result = visit(chain, doc->base + hidden);
        if (result == GPDF_OK) {
          result = read_stream(chain, doc->base + hidden, &ignored);
        }
      }
    }
  }
  for (i = 0; result == GPDF_OK && i < freed.count; i++) {
    result = add(chain, &freed.items[i], at);
  }
  doc->allocator->free_fn(doc->allocator->ctx, freed.items);
  return result;
}

static int compare_slots(const void * a, const void * b) {
  const gpdf_Slot * x = a;
  const gpdf_Slot * y = b;
  if (x->number != y->number) {
    return x->number < y->number ? -1 : 1;
  }
  return x->order < y->order ? -1 : x->order > y->order;
}

/*
 * Keep the first entry of each number.  One at or above the trailer's `/Size`
 * is ignored (7.5.5) when strict; otherwise it is the `/Size` that is taken to
 * be wrong, as other readers take it.
 */
static void settle(GPDF_Doc * doc, uint64_t size) {
  size_t kept = 0;
  size_t i;
  bool beyond = false;
  if (doc->slot_count) {
    qsort(doc->slots, doc->slot_count, sizeof *doc->slots, compare_slots);
  }
  for (i = 0; i < doc->slot_count; i++) {
    if (kept && doc->slots[kept - 1].number == doc->slots[i].number) {
      continue;
    }
    if (doc->slots[i].number >= size) {
      if (doc->slots[i].kind == GPDF_ENTRY_FREE) {
        continue;
      }
      beyond = true;
      if (doc->strict) {
        continue;
      }
      doc->repaired = true;
    }
    doc->slots[kept++] = doc->slots[i];
  }
  doc->slot_count = kept;
  if (beyond) {
    gpdf_diagnostics_add(doc->diagnostics, GPDF_DIAG_XREF_BEYOND_SIZE, 0);
  }
}

GPDF_Result gpdf_doc_read_xref(GPDF_Doc * doc) {
  Chain chain;
  uint64_t offset = 0;
  uint64_t size = 0;
  uint32_t revisions = 0;
  GPDF_Result result = start(doc, &offset);

  memset(&chain, 0, sizeof chain);
  chain.doc = doc;

  /* Bytes before the header: offsets are counted from the header, unless only
   * counting from the start of the file finds a section. */
  if (result == GPDF_OK && doc->base) {
    int kind = 0;
    if (offset < doc->source->size - doc->base) {
      result = starts_section(doc, doc->base + offset, &kind);
    }
    if (result == GPDF_OK && !kind) {
      result = starts_section(doc, offset, &kind);
      if (result == GPDF_OK && kind) {
        doc->base = 0;
      }
    }
  }
  doc->startxref = offset;
  while (result == GPDF_OK) {
    const GPDF_Object * trailer = NULL;
    const GPDF_Object * previous;
    if (++revisions > doc->limits.max_revisions) {
      result = gpdf_doc_refuse(
          doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_REVISIONS, offset);
      break;
    }
    result = revision(&chain, offset, &trailer);
    if (result != GPDF_OK) {
      break;
    }
    if (!doc->trailer) {
      doc->trailer = trailer;
      if (!integer_of(trailer, "Size", &size)) {
        result = broken(doc, doc->base + offset);
        break;
      }
    }
    doc->oldest_trailer = trailer;
    previous = gpdf_dictionary_find(trailer, "Prev");
    if (!previous) {
      break;
    }
    if (!integer_of(trailer, "Prev", &offset)) {
      result = broken(doc, doc->base + offset);
    }
  }
  if (result == GPDF_OK) {
    settle(doc, size);
    doc->sections = chain.seen;
    doc->section_count = chain.seen_count;
    chain.seen = NULL;
  }
  doc->allocator->free_fn(doc->allocator->ctx, chain.seen);
  return result;
}
