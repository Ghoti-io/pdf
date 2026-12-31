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
 * Loading a document and reading its objects, those in object streams (7.5.7)
 * among them.
 */

#include "doc.h"
#include "shared.h"

#include "../crypt/secure.h"
#include "../object/internal.h"
#include "../object/lex.h"

#include <ghoti.io/security/secret.h>

#include <string.h>

/* The header is looked for this far into the file. */
#define HEADER_BYTES 1024
#define FIRST_WINDOW 4096

GPDF_Result gpdf_doc_refuse(GPDF_Doc * doc, GPDF_Result result,
    GPDF_DiagnosticCode code, uint64_t offset) {
  doc->failure.code = code;
  doc->failure.offset = offset;
  gpdf_diagnostics_add(doc->diagnostics, code, offset);
  return result;
}

static bool unclosed(const GPDF_Diagnostics * found) {
  size_t i;
  for (i = 0; i < gpdf_diagnostics_count(found); i++) {
    if (gpdf_diagnostics_get(found, i)->code == GPDF_DIAG_MISSING_ENDOBJ) {
      return true;
    }
  }
  return false;
}

/*
 * Whether a refusal could be the window's doing.  Anything else is refused
 * again at any size, and reading it again costs most where it is nested: a
 * `/Length` that fails is followed once more at every level of its chain.
 */
static bool may_be_cut(const GPDF_Diagnostic * failure, size_t length) {
  switch (failure->code) {
  case GPDF_DIAG_UNEXPECTED_END:
  case GPDF_DIAG_STREAM_LENGTH:
  case GPDF_DIAG_STREAM_END:
    return true;
  case GPDF_DIAG_LENGTH_UNRESOLVED:
    return false;
  default:
    return failure->offset + 64 >= length;
  }
}

/* Whether what has been read for nothing is past what is allowed. */
static bool reread_spent(const GPDF_Doc * doc) {
  return doc->reread > doc->limits.max_reread_bytes &&
      (doc->reread - doc->limits.max_reread_bytes) / 2 > doc->source->size;
}

GPDF_Result gpdf_doc_parse_at(GPDF_Doc * doc, GPDF_Arena * arena,
    uint64_t offset, GPDF_LengthResolver resolve, bool may_repair,
    GPDF_Parsed * out) {
  uint64_t want = FIRST_WINDOW;
  unsigned flags = 0;

  for (;;) {
    gpdf_View view;
    GPDF_Diagnostics * found = NULL;
    GPDF_ParseOptions options;
    GPDF_Result result = gpdf_source_view(
        doc->source, doc->allocator, offset, want, &view);
    size_t i;

    if (result != GPDF_OK) {
      return result;
    }
    result = gpdf_diagnostics_create(
        doc->allocator, doc->limits.max_diagnostics, &found);
    if (result != GPDF_OK) {
      gpdf_view_release(&view, doc->allocator);
      return result;
    }
    memset(&options, 0, sizeof options);
    options.limits = &doc->limits;
    options.diagnostics = found;
    options.resolve_length = resolve;
    options.resolve_context = doc;
    result = gpdf_parse_flagged(arena, view.data, view.length, &options,
        flags | (view.at_end ? 0 : GPDF_PARSE_PARTIAL), true, out);
    /* What stops within a few bytes of the window's end may have been cut; so
     * may an object with no `endobj`, however far before it the value ends. */
    if (!view.at_end &&
        ((result == GPDF_ERR_CORRUPT &&
             may_be_cut(&out->failure, view.length)) ||
            (result == GPDF_OK &&
                (view.length - out->consumed < 16 || unclosed(found))))) {
      doc->reread += view.length;
      gpdf_diagnostics_destroy(found);
      gpdf_view_release(&view, doc->allocator);
      if (reread_spent(doc)) {
        return gpdf_doc_refuse(
            doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_REREAD, offset);
      }
      want *= 4;
      continue;
    }
    if (may_repair && !flags &&
        (result == GPDF_ERR_CORRUPT || result == GPDF_ERR_UNSUPPORTED)) {
      doc->reread += view.length;
      gpdf_diagnostics_destroy(found);
      gpdf_view_release(&view, doc->allocator);
      flags = GPDF_PARSE_REPAIR;
      want = FIRST_WINDOW;
      continue;
    }
    for (i = 0; i < gpdf_diagnostics_count(found); i++) {
      const GPDF_Diagnostic * one = gpdf_diagnostics_get(found, i);
      gpdf_diagnostics_add(doc->diagnostics, one->code, offset + one->offset);
    }
    if (result != GPDF_OK && result != GPDF_ERR_OOM) {
      doc->reread += view.length;
      doc->failure.code = out->failure.code;
      doc->failure.offset = offset + out->failure.offset;
    }
    if (result == GPDF_OK && flags) {
      doc->repaired = true;
    }
    gpdf_diagnostics_destroy(found);
    gpdf_view_release(&view, doc->allocator);
    return result;
  }
}

/* ---- Objects ----------------------------------------------------------- */

static gpdf_Slot * find(const GPDF_Doc * doc, uint32_t number) {
  size_t low = 0;
  size_t high = doc->slot_count;
  while (low < high) {
    size_t middle = low + (high - low) / 2;
    if (doc->slots[middle].number < number) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  return low < doc->slot_count && doc->slots[low].number == number
      ? &doc->slots[low]
      : NULL;
}

size_t gpdf_doc_slot(const GPDF_Doc * doc, uint32_t number) {
  const gpdf_Slot * slot = find(doc, number);
  return slot ? (size_t)(slot - doc->slots) : doc->slot_count;
}

size_t gpdf_doc_named(const GPDF_Doc * doc, GPDF_Ref ref) {
  const gpdf_Slot * slot = find(doc, ref.number);
  return !slot || slot->edited == GPDF_EDIT_DELETED ||
          (!slot->edited && slot->kind == GPDF_ENTRY_FREE) ||
          ref.generation != gpdf_slot_generation(slot)
      ? doc->slot_count
      : (size_t)(slot - doc->slots);
}

/* What the file holds, whatever the changes: what reading it goes by. */
static GPDF_Result resolve_file(
    GPDF_Doc * doc, GPDF_Ref ref, const GPDF_Object ** out);

const GPDF_Allocator * gpdf_doc_allocator(const GPDF_Doc * doc) {
  return doc ? doc->allocator : NULL;
}

uint64_t gpdf_doc_cached_bytes(const GPDF_Doc * doc) {
  return doc ? gpdf_arena_bytes(doc->cache) + doc->stream_bytes : 0;
}

/* An indirect `/Length`. */
static GPDF_Result resolve_length(
    void * context, GPDF_Ref ref, uint64_t * length) {
  const GPDF_Object * object = NULL;
  GPDF_Result result = resolve_file(context, ref, &object);
  if (result != GPDF_OK) {
    return result;
  }
  if (object->type != GPDF_OBJECT_INTEGER || object->as.integer < 0) {
    return GPDF_ERR_CORRUPT;
  }
  *length = (uint64_t)object->as.integer;
  return GPDF_OK;
}

static GPDF_Result resolve_value(
    void * context, GPDF_Ref ref, const GPDF_Object ** out) {
  return gpdf_doc_resolve(context, ref, out);
}

static GPDF_Result resolve_file_value(
    void * context, GPDF_Ref ref, const GPDF_Object ** out) {
  return resolve_file(context, ref, out);
}

static GPDF_Result decode(GPDF_Doc * doc, const GPDF_Object * stream,
    GPDF_ObjectResolver resolve, GPDF_Decoded * out);

/* The object `number generation` written at a byte of the file. */
static GPDF_Result at_offset(GPDF_Doc * doc, uint32_t number,
    uint16_t generation, uint64_t where, const GPDF_Object ** out) {
  GPDF_Parsed parsed;
  GPDF_Result result;

  if (where >= doc->source->size) {
    return gpdf_doc_refuse(
        doc, GPDF_ERR_CORRUPT, GPDF_DIAG_OBJECT_MISPLACED, where);
  }
  result = gpdf_doc_parse_at(
      doc, doc->cache, where, resolve_length, !doc->strict, &parsed);
  if (result != GPDF_OK) {
    return result;
  }
  if (parsed.ref.number != number || parsed.ref.generation != generation) {
    return gpdf_doc_refuse(
        doc, GPDF_ERR_CORRUPT, GPDF_DIAG_OBJECT_MISPLACED, where);
  }
  *out = parsed.object;
  if (doc->security) {
    bool sound = true;
    result = gpdf_security_open(doc->security, doc->cache, parsed.ref,
        parsed.object, doc->limits.max_nesting, out, &sound);
    if (result == GPDF_OK && !sound) {
      if (doc->strict) {
        return gpdf_doc_refuse(
            doc, GPDF_ERR_CORRUPT, GPDF_DIAG_DECRYPT, where);
      }
      gpdf_diagnostics_add(doc->diagnostics, GPDF_DIAG_DECRYPT, where);
    }
  }
  return result;
}

GPDF_Result gpdf_doc_check_open(GPDF_Doc * doc) {
  bool unknown;
  if (!doc->encrypted ||
      (doc->security && !gpdf_security_locked(doc->security))) {
    return GPDF_OK;
  }
  unknown = !doc->security || doc->security->usable != GPDF_OK;
  return gpdf_doc_refuse(doc,
      unknown ? GPDF_ERR_UNSUPPORTED : GPDF_ERR_MISMATCH,
      GPDF_DIAG_ENCRYPTED, 0);
}

GPDF_Result gpdf_doc_check_attachments(GPDF_Doc * doc) {
  if (!doc->security || doc->security->unlocked ||
      doc->security->attachments == GPDF_CRYPT_NONE) {
    return GPDF_OK;
  }
  return gpdf_doc_refuse(doc, GPDF_ERR_MISMATCH, GPDF_DIAG_ENCRYPTED, 0);
}

GPDF_Result gpdf_doc_secure(
    GPDF_Doc * doc, const GPDF_Object * value, const GPDF_Object * id) {
  GPDF_Result result;
  if (doc->security) {
    return GPDF_OK;
  }
  result = gpdf_security_read(doc, value, id);
  if (result != GPDF_OK || doc->security->usable != GPDF_OK) {
    return result;
  }
  if (doc->security->public_key) {
    result = doc->credential
        ? gpdf_security_try_credential(doc, doc->credential)
        : GPDF_OK;
    /* A CMS algorithm not done leaves it locked as a wrong key does;
     * gpdf_doc_authenticate_credential() says which. */
    return result == GPDF_ERR_MISMATCH || result == GPDF_ERR_UNSUPPORTED
        ? GPDF_OK
        : result;
  }
  result = gpdf_security_try(doc, doc->password, doc->password_length);
  /* A wrong password leaves the document locked, which is not a failure. */
  return result == GPDF_ERR_MISMATCH ? GPDF_OK : result;
}

void gpdf_doc_free_stream(GPDF_Doc * doc, gpdf_ObjectStream * stream) {
  const GPDF_Allocator * a = doc->allocator;
  a->free_fn(a->ctx, stream->data);
  a->free_fn(a->ctx, stream->numbers);
  a->free_fn(a->ctx, stream->offsets);
  a->free_fn(a->ctx, stream);
}

static GPDF_Result bad_stream(GPDF_Doc * doc, uint64_t offset) {
  return gpdf_doc_refuse(
      doc, GPDF_ERR_CORRUPT, GPDF_DIAG_OBJECT_STREAM, offset);
}

GPDF_Result gpdf_doc_index_stream(
    GPDF_Doc * doc, gpdf_ObjectStream * stream, uint64_t offset) {
  const GPDF_Allocator * a = doc->allocator;
  gpdf_Lexer lexer;
  gpdf_Token token;
  GPDF_Result result = GPDF_OK;
  uint32_t i;

  stream->numbers = a->calloc_fn(
      a->ctx, stream->count ? stream->count : 1, sizeof *stream->numbers);
  stream->offsets = a->calloc_fn(
      a->ctx, stream->count ? stream->count : 1, sizeof *stream->offsets);
  if (!stream->numbers || !stream->offsets) {
    return GPDF_ERR_OOM;
  }
  gpdf_lexer_init(&lexer, stream->data, stream->first, a, &doc->limits);
  for (i = 0; result == GPDF_OK && i < stream->count * 2u; i++) {
    result = gpdf_lex(&lexer, &token);
    if (result != GPDF_OK) {
      break;
    }
    if (token.type != GPDF_TOKEN_INTEGER || token.integer < 0 ||
        token.integer > UINT32_MAX) {
      result = GPDF_ERR_CORRUPT;
    } else if (i % 2) {
      stream->offsets[i / 2] = (uint32_t)token.integer;
    } else {
      stream->numbers[i / 2] = (uint32_t)token.integer;
    }
  }
  gpdf_lexer_clear(&lexer);
  if (result != GPDF_OK && result != GPDF_ERR_OOM) {
    return bad_stream(doc, offset);
  }
  return result;
}

/* The object stream of a number, decoded once. */
static GPDF_Result object_stream(
    GPDF_Doc * doc, uint32_t number, gpdf_ObjectStream ** out) {
  gpdf_ObjectStream * stream;
  const GPDF_Object * object = NULL;
  const GPDF_Object * type;
  const GPDF_Object * n;
  const GPDF_Object * first;
  GPDF_Decoded decoded;
  GPDF_Ref ref = {number, 0};
  gpdf_Slot * slot;
  uint64_t offset;
  GPDF_Result result;

  for (stream = doc->streams; stream; stream = stream->next) {
    if (stream->number == number) {
      *out = stream;
      return GPDF_OK;
    }
  }
  slot = find(doc, number);
  /* An object stream is never inside another. */
  if (!slot || slot->kind != GPDF_ENTRY_OFFSET) {
    return bad_stream(doc, 0);
  }
  offset = doc->base + slot->where;
  result = resolve_file(doc, ref, &object);
  if (result != GPDF_OK) {
    return result;
  }
  type = gpdf_dictionary_find(object, "Type");
  n = gpdf_dictionary_find(object, "N");
  first = gpdf_dictionary_find(object, "First");
  if (object->type != GPDF_OBJECT_STREAM || !type ||
      type->type != GPDF_OBJECT_NAME || type->as.text.length != 6 ||
      memcmp(type->as.text.bytes, "ObjStm", 6) || !n ||
      n->type != GPDF_OBJECT_INTEGER || n->as.integer < 0 || !first ||
      first->type != GPDF_OBJECT_INTEGER || first->as.integer < 0) {
    return bad_stream(doc, offset);
  }
  if ((uint64_t)n->as.integer > doc->limits.max_object_stream_entries) {
    return gpdf_doc_refuse(
        doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_OBJECT_STREAM, offset);
  }
  /* The stream being decoded is needed by nothing its decoding reads. */
  slot = find(doc, number);
  slot->loading = 1;
  result = decode(doc, object, resolve_file_value, &decoded);
  slot->loading = 0;
  if (result != GPDF_OK) {
    return result;
  }
  if (decoded.stopped != GPDF_FILTER_NONE ||
      (uint64_t)first->as.integer > decoded.length ||
      /* Each pair takes at least four bytes, the last three. */
      (uint64_t)n->as.integer > ((uint64_t)first->as.integer + 1) / 4) {
    gpdf_decoded_clear(&decoded, doc->allocator);
    return bad_stream(doc, offset);
  }
  stream = doc->allocator->calloc_fn(doc->allocator->ctx, 1, sizeof *stream);
  if (!stream) {
    gpdf_decoded_clear(&decoded, doc->allocator);
    return GPDF_ERR_OOM;
  }
  stream->number = number;
  stream->data = decoded.data;
  stream->length = decoded.length;
  stream->first = (size_t)first->as.integer;
  stream->count = (uint32_t)n->as.integer;
  result = gpdf_doc_index_stream(doc, stream, offset);
  if (result != GPDF_OK) {
    gpdf_doc_free_stream(doc, stream);
    return result;
  }
  stream->next = doc->streams;
  doc->streams = stream;
  doc->stream_bytes += sizeof *stream + stream->length +
      (uint64_t)stream->count * 8;
  *out = stream;
  return GPDF_OK;
}

static GPDF_Result compressed(GPDF_Doc * doc, uint32_t number,
    uint32_t holder, uint32_t index, const GPDF_Object ** out) {
  gpdf_ObjectStream * stream = NULL;
  GPDF_ParseOptions options;
  GPDF_Parsed parsed;
  GPDF_Result result;
  size_t at;

  result = gpdf_doc_check_open(doc);
  if (result == GPDF_OK) {
    result = object_stream(doc, holder, &stream);
  }
  if (result != GPDF_OK) {
    return result;
  }
  if (index >= stream->count || stream->numbers[index] != number) {
    uint32_t i;
    for (i = 0; i < stream->count && stream->numbers[i] != number; i++) {
    }
    if (i == stream->count) {
      return bad_stream(doc, 0);
    }
    gpdf_diagnostics_add(doc->diagnostics, GPDF_DIAG_XREF_SHAPE, 0);
    index = i;
  }
  if (stream->offsets[index] >= stream->length - stream->first) {
    return bad_stream(doc, 0);
  }
  at = stream->first + stream->offsets[index];
  memset(&options, 0, sizeof options);
  options.limits = &doc->limits;
  result = gpdf_object_parse(doc->cache, stream->data + at,
      stream->length - at, &options, &parsed);
  if (result == GPDF_ERR_CORRUPT && !doc->strict) {
    options.diagnostics = doc->diagnostics;
    result = gpdf_parse_flagged(doc->cache, stream->data + at,
        stream->length - at, &options, GPDF_PARSE_REPAIR, false, &parsed);
    doc->repaired = doc->repaired || result == GPDF_OK;
  }
  if (result == GPDF_ERR_OOM) {
    return result;
  }
  if (result != GPDF_OK) {
    return gpdf_doc_refuse(doc, result, parsed.failure.code, 0);
  }
  *out = parsed.object;
  return GPDF_OK;
}

/* Read an object from where an entry puts it, `base` bytes on. */
static GPDF_Result from_slot(GPDF_Doc * doc, const gpdf_Slot * slot,
    uint64_t base, const GPDF_Object ** out) {
  if (slot->kind == GPDF_ENTRY_COMPRESSED) {
    return compressed(
        doc, slot->number, (uint32_t)slot->where, slot->index, out);
  }
  return at_offset(doc, slot->number, slot->generation,
      slot->where > UINT64_MAX - base ? UINT64_MAX : slot->where + base, out);
}

/*
 * The entry did not lead to its object: take what the scan found instead.  This
 * depends on the file alone, so no answer depends on what was asked before.
 */
static GPDF_Result relocate(GPDF_Doc * doc, const gpdf_Slot * slot,
    GPDF_Ref ref, const GPDF_Object ** out) {
  GPDF_Diagnostic failure = doc->failure;
  size_t low = 0;
  size_t high;
  const gpdf_Slot * found;
  GPDF_Result result = gpdf_doc_scan(doc);

  if (result != GPDF_OK) {
    return result;
  }
  high = doc->found_count;
  while (low < high) {
    size_t middle = low + (high - low) / 2;
    if (doc->found[middle].number < ref.number) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  found = low < doc->found_count && doc->found[low].number == ref.number
      ? &doc->found[low]
      : NULL;
  if (!found || found->kind == GPDF_ENTRY_FREE ||
      ref.generation !=
          (found->kind == GPDF_ENTRY_OFFSET ? found->generation : 0)) {
    gpdf_diagnostics_add(
        doc->diagnostics, GPDF_DIAG_OBJECT_MISSING, failure.offset);
    doc->repaired = true;
    *out = doc->null;
    return GPDF_OK;
  }
  /* The same place again would fail the same way. */
  if (found->kind == slot->kind && found->index == slot->index &&
      found->where ==
          slot->where +
              (slot->kind == GPDF_ENTRY_OFFSET ? doc->base : 0)) {
    doc->failure = failure;
    return GPDF_ERR_CORRUPT;
  }
  result = from_slot(doc, found, 0, out);
  if (result == GPDF_OK) {
    gpdf_diagnostics_add(
        doc->diagnostics, GPDF_DIAG_OBJECT_RELOCATED, failure.offset);
    doc->repaired = true;
  }
  return result;
}

static GPDF_Result resolve_file(
    GPDF_Doc * doc, GPDF_Ref ref, const GPDF_Object ** out) {
  gpdf_Slot * slot;
  const GPDF_Object * object = NULL;
  GPDF_Result result;

  slot = find(doc, ref.number);
  if (!slot || slot->kind == GPDF_ENTRY_FREE ||
      ref.generation != (slot->kind == GPDF_ENTRY_OFFSET ? slot->generation
                                                         : 0)) {
    *out = doc->null;
    return GPDF_OK;
  }
  if (slot->object) {
    *out = slot->object;
    return GPDF_OK;
  }
  if (slot->loading || doc->depth >= GPDF_RESOLVE_DEPTH) {
    return gpdf_doc_refuse(
        doc, GPDF_ERR_CORRUPT, GPDF_DIAG_OBJECT_CYCLE, 0);
  }
  if (gpdf_doc_cached_bytes(doc) >= doc->limits.max_cache_bytes) {
    return gpdf_doc_refuse(doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_CACHE, 0);
  }
  slot->loading = 1;
  doc->depth++;
  if (slot->failed != GPDF_DIAG_NONE) {
    doc->failure.code = (GPDF_DiagnosticCode)slot->failed;
    doc->failure.offset = 0;
    result = GPDF_ERR_CORRUPT;
  } else {
    result = from_slot(doc, slot, doc->base, &object);
    if (result == GPDF_ERR_CORRUPT && !doc->strict && !doc->rebuilt &&
        doc->failure.code != GPDF_DIAG_OBJECT_CYCLE) {
      result = relocate(doc, slot, ref, &object);
    }
    /* Repairing tries more than one way, so a failure is not tried twice. */
    if (result == GPDF_ERR_CORRUPT && !doc->strict &&
        doc->failure.code != GPDF_DIAG_OBJECT_CYCLE) {
      slot->failed = (uint8_t)doc->failure.code;
    }
  }
  doc->depth--;
  slot->loading = 0;
  if (result == GPDF_OK) {
    slot->object = object;
    *out = object;
  }
  return result;
}

GPDF_Result gpdf_doc_resolve(
    GPDF_Doc * doc, GPDF_Ref ref, const GPDF_Object ** out) {
  size_t at;
  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  at = gpdf_doc_named(doc, ref);
  if (at == doc->slot_count) {
    *out = doc->null;
    return GPDF_OK;
  }
  if (doc->slots[at].edited) {
    *out = doc->slots[at].edit;
    return GPDF_OK;
  }
  return resolve_file(doc, ref, out);
}

GPDF_Result gpdf_doc_get(
    GPDF_Doc * doc, const GPDF_Object * object, const GPDF_Object ** out) {
  unsigned hops;
  if (!doc || !object || !out) {
    return GPDF_ERR_INVALID;
  }
  for (hops = 0; object->type == GPDF_OBJECT_REFERENCE; hops++) {
    GPDF_Result result;
    if (hops == GPDF_RESOLVE_DEPTH) {
      return gpdf_doc_refuse(
          doc, GPDF_ERR_CORRUPT, GPDF_DIAG_OBJECT_CYCLE, 0);
    }
    result = gpdf_doc_resolve(doc, object->as.ref, &object);
    if (result != GPDF_OK) {
      return result;
    }
  }
  *out = object;
  return GPDF_OK;
}

GPDF_Result gpdf_doc_dictionary_get(GPDF_Doc * doc,
    const GPDF_Object * dictionary, const char * key,
    const GPDF_Object ** out) {
  const GPDF_Object * value;
  if (!doc || !dictionary || !key || !out) {
    return GPDF_ERR_INVALID;
  }
  value = gpdf_dictionary_find(dictionary, key);
  return gpdf_doc_get(doc, value ? value : doc->null, out);
}

static bool is_name(const GPDF_Object * object, const char * name) {
  const uint8_t * bytes = NULL;
  size_t length = 0;
  return gpdf_object_name(object, &bytes, &length) == GPDF_OK &&
      length == strlen(name) && !memcmp(bytes, name, length);
}

static GPDF_Result decode(GPDF_Doc * doc, const GPDF_Object * stream,
    GPDF_ObjectResolver resolve, GPDF_Decoded * out) {
  GPDF_DecodeOptions options;
  GPDF_Result result;

  if (out) {
    memset(out, 0, sizeof *out);
  }
  if (!doc || !stream || !out || stream->type != GPDF_OBJECT_STREAM) {
    return GPDF_ERR_INVALID;
  }
  result = gpdf_doc_check_open(doc);
  if (result == GPDF_OK &&
      is_name(gpdf_dictionary_find(stream, "Type"), "EmbeddedFile")) {
    result = gpdf_doc_check_attachments(doc);
  }
  if (result != GPDF_OK) {
    out->failure.code = GPDF_DIAG_ENCRYPTED;
    return result;
  }
  memset(&options, 0, sizeof options);
  options.allocator = doc->allocator;
  options.limits = &doc->limits;
  options.diagnostics = doc->diagnostics;
  options.resolve = resolve;
  options.resolve_context = doc;
  options.decoded_total = &doc->decoded_total;
  result = gpdf_stream_decode(stream, &options, out);
  if (result != GPDF_OK) {
    doc->failure = out->failure;
  }
  return result;
}

GPDF_Result gpdf_doc_stream_decode(
    GPDF_Doc * doc, const GPDF_Object * stream, GPDF_Decoded * out) {
  return decode(doc, stream, resolve_value, out);
}

/* ---- The document ------------------------------------------------------ */

static void referred(const GPDF_Object * object, uint32_t most, size_t depth,
    uint32_t * highest) {
  GPDF_Ref ref = {0, 0};
  size_t i;

  if (!object || !depth) {
    return;
  }
  switch (object->type) {
  case GPDF_OBJECT_REFERENCE:
    if (gpdf_object_reference(object, &ref) == GPDF_OK && ref.number <= most &&
        ref.number > *highest) {
      *highest = ref.number;
    }
    break;
  case GPDF_OBJECT_ARRAY:
    for (i = 0; i < gpdf_array_count(object); i++) {
      referred(gpdf_array_get(object, i), most, depth - 1, highest);
    }
    break;
  case GPDF_OBJECT_DICTIONARY:
    for (i = 0; i < gpdf_dictionary_count(object); i++) {
      referred(gpdf_dictionary_value(object, i), most, depth - 1, highest);
    }
    break;
  case GPDF_OBJECT_STREAM:
    referred(gpdf_stream_dictionary(object), most, depth, highest);
    break;
  default:
    break;
  }
}

/* Drop what was read since `had` was taken. */
static void unread(
    GPDF_Doc * doc, const uint8_t * had, const gpdf_ObjectStream * streams) {
  size_t i;
  while (doc->streams != streams) {
    gpdf_ObjectStream * next = doc->streams->next;
    gpdf_doc_free_stream(doc, doc->streams);
    doc->streams = next;
  }
  doc->stream_bytes = 0;
  for (i = 0; i < doc->slot_count; i++) {
    if (!had[i]) {
      doc->slots[i].object = NULL;
    }
  }
  gpdf_arena_destroy(doc->cache);
  doc->cache = NULL;
}

GPDF_Result gpdf_doc_referenced(
    GPDF_Doc * doc, uint32_t most, uint32_t * out) {
  const size_t depth = (size_t)doc->limits.max_nesting + 2;
  GPDF_Arena * kept = doc->cache;
  const gpdf_ObjectStream * streams = doc->streams;
  const uint64_t stream_bytes = doc->stream_bytes;
  const uint64_t decoded_total = doc->decoded_total;
  const uint64_t reread = doc->reread;
  const bool repaired = doc->repaired;
  uint8_t * had;
  uint32_t highest = 0;
  GPDF_Result result;
  size_t i;

  had = doc->allocator->calloc_fn(
      doc->allocator->ctx, doc->slot_count ? doc->slot_count : 1, 1);
  if (!had) {
    return GPDF_ERR_OOM;
  }
  referred(doc->trailer, most, depth, &highest);
  for (i = 0; i < doc->slot_count; i++) {
    had[i] = doc->slots[i].object != NULL;
    referred(doc->slots[i].object, most, depth, &highest);
  }
  doc->cache = NULL;
  doc->stream_bytes = 0;
  result = gpdf_arena_create(doc->allocator, &doc->cache);
  for (i = 0; result == GPDF_OK && i < doc->slot_count; i++) {
    const gpdf_Slot * slot = &doc->slots[i];
    const GPDF_Object * object = NULL;
    GPDF_Ref ref;
    if (slot->kind == GPDF_ENTRY_FREE || had[i]) {
      continue;
    }
    ref.number = slot->number;
    ref.generation = gpdf_slot_generation(slot);
    result = resolve_file(doc, ref, &object);
    if (result == GPDF_OK) {
      referred(object, most, depth, &highest);
    } else if (result != GPDF_ERR_IO && result != GPDF_ERR_OOM) {
      result = GPDF_OK; /* What cannot be read refers to nothing. */
    }
    if (result == GPDF_OK &&
        gpdf_doc_cached_bytes(doc) >= doc->limits.max_cache_bytes / 4) {
      unread(doc, had, streams);
      doc->decoded_total = decoded_total;
      result = gpdf_arena_create(doc->allocator, &doc->cache);
    }
  }
  unread(doc, had, streams);
  doc->cache = kept;
  doc->stream_bytes = stream_bytes;
  doc->decoded_total = decoded_total;
  doc->reread = reread;
  doc->repaired = repaired;
  doc->allocator->free_fn(doc->allocator->ctx, had);
  *out = highest;
  return result;
}

static void forget(GPDF_Doc * doc) {
  size_t i;
  while (doc->streams) {
    gpdf_ObjectStream * next = doc->streams->next;
    gpdf_doc_free_stream(doc, doc->streams);
    doc->streams = next;
  }
  doc->stream_bytes = 0;
  for (i = 0; i < doc->slot_count; i++) {
    doc->slots[i].object = NULL;
    doc->slots[i].failed = 0;
  }
  gpdf_arena_destroy(doc->cache);
  doc->cache = NULL;
}

GPDF_Result gpdf_doc_trim(GPDF_Doc * doc) {
  GPDF_Arena * fresh = NULL;
  GPDF_Result result;
  if (!doc || doc->depth) {
    return GPDF_ERR_INVALID;
  }
  result = gpdf_arena_create(doc->allocator, &fresh);
  if (result != GPDF_OK) {
    return result;
  }
  forget(doc);
  doc->cache = fresh;
  doc->decoded_total = 0;
  doc->reread = 0;
  return GPDF_OK;
}

void gpdf_doc_free(GPDF_Doc * doc) {
  if (!doc) {
    return;
  }
  forget(doc);
  gpdf_doc_features_free(doc);
  gpdf_security_free(doc->allocator, doc->security);
  gpdf_arena_destroy(doc->edits);
  gpdf_source_destroy(doc->own_source);
  doc->allocator->free_fn(doc->allocator->ctx, doc->own_bytes);
  gpdf_arena_destroy(doc->fixed);
  gpdf_diagnostics_destroy(doc->diagnostics);
  doc->allocator->free_fn(doc->allocator->ctx, doc->sections);
  doc->allocator->free_fn(doc->allocator->ctx, doc->slots);
  doc->allocator->free_fn(doc->allocator->ctx, doc->found);
  doc->allocator->free_fn(doc->allocator->ctx, doc->trailers);
  doc->allocator->free_fn(doc->allocator->ctx, doc);
}

/* `%PDF-M.m` near the start of the file. */
static GPDF_Result header(GPDF_Doc * doc) {
  gpdf_View view;
  GPDF_Result result = gpdf_source_view(
      doc->source, doc->allocator, 0, HEADER_BYTES, &view);
  size_t i;

  if (result != GPDF_OK) {
    return result;
  }
  result = GPDF_ERR_FORMAT;
  for (i = 0; i + 8 <= view.length; i++) {
    const uint8_t * p = view.data + i;
    if (!memcmp(p, "%PDF-", 5) && p[5] >= '0' && p[5] <= '9' && p[6] == '.' &&
        p[7] >= '0' && p[7] <= '9') {
      doc->major = (unsigned)(p[5] - '0');
      doc->minor = (unsigned)(p[7] - '0');
      doc->base = i;
      result = GPDF_OK;
      break;
    }
  }
  gpdf_view_release(&view, doc->allocator);
  if (result != GPDF_OK) {
    return gpdf_doc_refuse(doc, result, GPDF_DIAG_NOT_PDF, 0);
  }
  if (doc->base) {
    gpdf_diagnostics_add(doc->diagnostics, GPDF_DIAG_HEADER_OFFSET, doc->base);
  }
  return GPDF_OK;
}

static GPDF_Result catalog(GPDF_Doc * doc) {
  const GPDF_Object * encrypt =
      gpdf_dictionary_find(doc->trailer, "Encrypt");
  const GPDF_Object * root = gpdf_dictionary_find(doc->trailer, "Root");
  const GPDF_Object * object = NULL;
  GPDF_Result result;

  doc->encrypted = encrypt && encrypt->type != GPDF_OBJECT_NULL;
  if (doc->encrypted) {
    result = gpdf_doc_secure(
        doc, encrypt, gpdf_dictionary_find(doc->trailer, "ID"));
    if (result != GPDF_OK) {
      return result;
    }
  }
  /* The catalog written in the trailer itself, where a reference belongs. */
  if (root && root->type == GPDF_OBJECT_DICTIONARY && !doc->strict) {
    doc->repaired = true;
    return GPDF_OK;
  }
  if (!root || root->type != GPDF_OBJECT_REFERENCE) {
    return gpdf_doc_refuse(doc, GPDF_ERR_CORRUPT, GPDF_DIAG_NO_CATALOG, 0);
  }
  result = gpdf_doc_resolve(doc, root->as.ref, &object);
  /* A catalog in an encrypted object stream cannot be looked at. */
  if ((result == GPDF_ERR_MISMATCH || result == GPDF_ERR_UNSUPPORTED) &&
      doc->encrypted && gpdf_security_locked(doc->security)) {
    return GPDF_OK;
  }
  if (result == GPDF_OK && object->type != GPDF_OBJECT_DICTIONARY) {
    return gpdf_doc_refuse(doc, GPDF_ERR_CORRUPT, GPDF_DIAG_NO_CATALOG, 0);
  }
  /* A wrong offset can lead `/Root` to another dictionary altogether, which a
   * repair looks past.  Strictly read, a catalog is what `/Root` says is one. */
  if (result == GPDF_OK && !doc->strict && !doc->rebuilt &&
      !gpdf_dictionary_find(object, "Pages") &&
      !is_name(gpdf_dictionary_find(object, "Type"), "Catalog")) {
    return gpdf_doc_refuse(doc, GPDF_ERR_CORRUPT, GPDF_DIAG_NO_CATALOG, 0);
  }
  return result;
}

/* The catalog of the chain read, or else of a scan of the file. */
static GPDF_Result settle(GPDF_Doc * doc, GPDF_Result result) {
  if (result == GPDF_OK) {
    result = catalog(doc);
  }
  /* A chain that cannot be read, or that leads to no catalog. */
  if (result == GPDF_ERR_CORRUPT && !doc->strict) {
    result = gpdf_doc_trim(doc);
    if (result == GPDF_OK) {
      result = gpdf_doc_rebuild(doc);
    }
    if (result == GPDF_OK) {
      result = catalog(doc);
    }
  }
  return result;
}

static bool credential_usable(const GPDF_Credential * c) {
  return c->certificate && c->certificate_length &&
      (c->key != NULL) != (c->private_key != NULL) &&
      (!c->private_key || c->private_key_length);
}

GPDF_Result gpdf_doc_load(const GPDF_Allocator * allocator,
    GPDF_Source * source, const GPDF_LoadOptions * options, GPDF_Doc ** out) {
  GPDF_Doc * doc;
  GPDF_Result result;
  bool headerless = false;

  if (options && options->failure) {
    memset(options->failure, 0, sizeof *options->failure);
  }
  if (!source || !out) {
    return GPDF_ERR_INVALID;
  }
  if (!allocator) {
    allocator = gpdf_allocator_default();
  }
  doc = allocator->calloc_fn(allocator->ctx, 1, sizeof *doc);
  if (!doc) {
    return GPDF_ERR_OOM;
  }
  doc->allocator = allocator;
  doc->source = source;
  if (options && !options->password && options->password_length) {
    allocator->free_fn(allocator->ctx, doc);
    return GPDF_ERR_INVALID;
  }
  if (options && options->credential &&
      !credential_usable(options->credential)) {
    allocator->free_fn(allocator->ctx, doc);
    return GPDF_ERR_INVALID;
  }
  doc->strict = options && options->strict;
  if (options && options->limits) {
    doc->limits = *options->limits;
  } else {
    gpdf_limits_default(&doc->limits);
  }
  result = gpdf_diagnostics_create(
      allocator, doc->limits.max_diagnostics, &doc->diagnostics);
  if (result == GPDF_OK) {
    result = gpdf_arena_create(allocator, &doc->fixed);
  }
  if (result == GPDF_OK) {
    result = gpdf_arena_create(allocator, &doc->cache);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_null(doc->fixed, &doc->null);
  }
  if (result == GPDF_OK && source->size > doc->limits.max_file_bytes) {
    result = gpdf_doc_refuse(doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_INPUT, 0);
  }
  if (result == GPDF_OK) {
    result = header(doc);
    /* Without one, only what repair can make a document of is one. */
    if (result == GPDF_ERR_FORMAT && !doc->strict) {
      headerless = true;
      result = GPDF_OK;
    }
  }
  if (result == GPDF_OK) {
    if (options) {
      doc->password = options->password;
      doc->password_length = options->password_length;
      doc->credential = options->credential;
    }
    result = settle(doc, gpdf_doc_read_xref(doc));
    doc->password = NULL;
    doc->password_length = 0;
    doc->credential = NULL;
  }
  if (headerless) {
    if (result == GPDF_OK) {
      doc->repaired = true;
    } else if (result != GPDF_ERR_OOM && result != GPDF_ERR_IO) {
      doc->failure.code = GPDF_DIAG_NOT_PDF;
      doc->failure.offset = 0;
      result = GPDF_ERR_FORMAT;
    }
  }
  if (result != GPDF_OK) {
    if (options && options->failure && result != GPDF_ERR_OOM) {
      *options->failure = doc->failure;
    }
    gpdf_doc_free(doc);
    return result;
  }
  *out = doc;
  return GPDF_OK;
}

const GPDF_Diagnostics * gpdf_doc_diagnostics(const GPDF_Doc * doc) {
  return doc ? doc->diagnostics : NULL;
}

GPDF_Result gpdf_doc_header_version(
    const GPDF_Doc * doc, unsigned * major, unsigned * minor) {
  if (!doc || !major || !minor) {
    return GPDF_ERR_INVALID;
  }
  *major = doc->major;
  *minor = doc->minor;
  return GPDF_OK;
}

const GPDF_Object * gpdf_doc_trailer(const GPDF_Doc * doc) {
  return doc ? doc->trailer : NULL;
}

bool gpdf_doc_is_repaired(const GPDF_Doc * doc) {
  return doc && doc->repaired;
}

bool gpdf_doc_is_encrypted(const GPDF_Doc * doc) {
  return doc && doc->encrypted;
}

bool gpdf_doc_is_locked(const GPDF_Doc * doc) {
  return doc && doc->encrypted &&
      (!doc->security || gpdf_security_locked(doc->security));
}

GPDF_Result gpdf_doc_encryption(
    const GPDF_Doc * doc, GPDF_Encryption * out) {
  const gpdf_Security * s;
  if (!doc || !out || !doc->encrypted) {
    return GPDF_ERR_INVALID;
  }
  s = doc->security;
  if (!s || s->usable != GPDF_OK) {
    return GPDF_ERR_UNSUPPORTED;
  }
  memset(out, 0, sizeof *out);
  out->version = s->secrets.version;
  out->revision = s->secrets.revision;
  out->public_key = s->public_key;
  out->key_bits = (unsigned)s->secrets.key_length * 8;
  out->streams = s->streams;
  out->strings = s->strings;
  out->attachments = s->attachments;
  out->permissions = s->secrets.p & GPDF_PERMIT_ALL;
  out->encrypt_metadata = s->secrets.encrypt_metadata;
  out->unlocked = s->unlocked;
  out->owner = s->owner;
  out->weak = gpdf_security_weak(s);
  return GPDF_OK;
}

static GPDF_Result unlocked(GPDF_Doc * doc);

GPDF_Result gpdf_doc_authenticate(
    GPDF_Doc * doc, const char * password, size_t length) {
  GPDF_Result result;

  if (!doc || !doc->encrypted || (!password && length) || doc->changed ||
      doc->depth) {
    return GPDF_ERR_INVALID;
  }
  if (!doc->security) {
    return GPDF_ERR_UNSUPPORTED;
  }
  if (doc->security->public_key) {
    return doc->security->usable != GPDF_OK ? doc->security->usable
                                            : GPDF_ERR_MISMATCH;
  }
  result = gpdf_security_try(doc, password, length);
  return result == GPDF_OK ? unlocked(doc) : result;
}

GPDF_Result gpdf_doc_authenticate_credential(
    GPDF_Doc * doc, const GPDF_Credential * credential) {
  GPDF_Result result;

  if (!doc || !doc->encrypted || !credential ||
      !credential_usable(credential) || doc->changed || doc->depth) {
    return GPDF_ERR_INVALID;
  }
  if (!doc->security) {
    return GPDF_ERR_UNSUPPORTED;
  }
  if (doc->security->usable != GPDF_OK) {
    return doc->security->usable;
  }
  if (!doc->security->public_key) {
    return GPDF_ERR_MISMATCH;
  }
  result = gpdf_security_try_credential(doc, credential);
  return result == GPDF_OK ? unlocked(doc) : result;
}

/* Read again what was read without the key. */
static GPDF_Result unlocked(GPDF_Doc * doc) {
  GPDF_Result result;
  /* What was read before may be ciphertext, or have been found wanting. */
  result = gpdf_doc_trim(doc);
  if (result != GPDF_OK) {
    return result;
  }
  gpdf_doc_features_free(doc);
  doc->features = NULL;
  /* A scan made without the key could not see into the object streams. */
  doc->allocator->free_fn(doc->allocator->ctx, doc->found);
  doc->found = NULL;
  doc->found_count = 0;
  doc->scanned = false;
  if (doc->rebuilt) {
    result = gpdf_doc_rebuild(doc);
  }
  return settle(doc, result);
}

uint32_t gpdf_doc_object_limit(const GPDF_Doc * doc) {
  return doc && doc->slot_count ? doc->slots[doc->slot_count - 1].number + 1
                                : 0;
}

GPDF_Result gpdf_doc_entry(
    const GPDF_Doc * doc, uint32_t number, GPDF_Entry * out) {
  const gpdf_Slot * slot;
  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  memset(out, 0, sizeof *out);
  slot = find(doc, number);
  if (!slot || slot->kind == GPDF_ENTRY_FREE) {
    return GPDF_OK;
  }
  out->kind = (GPDF_EntryKind)slot->kind;
  if (slot->kind == GPDF_ENTRY_OFFSET) {
    out->generation = slot->generation;
    out->offset = doc->base + slot->where;
  } else {
    out->stream = (uint32_t)slot->where;
    out->index = slot->index;
  }
  return GPDF_OK;
}
