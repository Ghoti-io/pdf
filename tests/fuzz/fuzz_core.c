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
 * The object parser, the filters and the document loader over arbitrary bytes.  The first byte picks the limits, so
 * that each bound is reached; the rest is parsed as a direct object and as an
 * indirect one.  Whatever is accepted is written out and read back, and the two
 * must be written alike.  The same bytes are then decoded as a stream's data,
 * through a chain the next byte picks, and what comes out is held to the
 * limits.
 *
 * And they are loaded as a file, once from memory and once through a function
 * that reads a few bytes at a time, and the second is asked for its objects in
 * the opposite order: the two must answer alike for every object, however
 * damaged the file.  So must they for the pages, labels, outline, named
 * destinations and layers, asked for in opposite orders.
 */

#include "../../tools/rewrite/change.h"
#include "../../tools/rewrite/same.h"

#include <ghoti.io/pdf/signature.h>
#include <ghoti.io/pdf/trust.h>
#include <ghoti.io/pdf/changes.h>
#include <ghoti.io/pdf/pdf.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define OUTCOMES 32
/* accepted, stream, corrupt, limit, unsupported; then decoding: whole,
 * corrupt, limit; then loading: loaded, corrupt, limit, repaired; then what
 * was built on a document: pages, an outline, layers, named destinations; then
 * saving: rewritten, refused; a change appended, not appended; and after what
 * those above list: an encrypted document opened, one written encrypted, annotations read, and
 * annotations changed. */
static int saw[OUTCOMES];

int LLVMFuzzerTestOneInput(const uint8_t * data, size_t size);
int gpdf_fuzz_unreached(void);

static GPDF_Result resolve(void * context, GPDF_Ref ref, uint64_t * length) {
  (void)context;
  *length = ref.number;
  return ref.generation ? GPDF_ERR_IO : GPDF_OK;
}

static GPDF_Result data_length(void * context, GPDF_Ref ref,
    uint64_t * length) {
  (void)ref;
  *length = *(size_t *)context;
  return GPDF_OK;
}

static char * dumped(const GPDF_Object * object, size_t * length) {
  char * text = NULL;
  if (gpdf_object_dump(NULL, object, &text, length) != GPDF_OK) {
    abort();
  }
  return text;
}

static void round_trip(const GPDF_Object * object) {
  const GPDF_Allocator * a = gpdf_allocator_default();
  GPDF_Arena * arena = NULL;
  GPDF_Limits limits;
  GPDF_ParseOptions options;
  GPDF_Parsed again;
  GPDF_Result result;
  uint8_t digest[2][GPDF_OBJECT_DIGEST_BYTES];
  size_t data_bytes = 0;
  size_t length = 0;
  size_t second_length = 0;
  char * text = dumped(object, &length);
  char * second;
  char * whole = text;
  size_t whole_length = length;
  int is_stream = gpdf_object_type(object) == GPDF_OBJECT_STREAM;

  gpdf_limits_default(&limits);
  limits.max_nesting = limits.max_string_bytes = limits.max_name_bytes =
      limits.max_array_items = limits.max_dict_entries = UINT32_MAX;
  memset(&options, 0, sizeof options);
  options.limits = &limits;
  if (is_stream) {
    const uint8_t * bytes = NULL;
    if (gpdf_stream_data(object, &bytes, &data_bytes) != GPDF_OK) {
      abort();
    }
    options.resolve_length = data_length;
    options.resolve_context = &data_bytes;
    whole_length = length + 8;
    whole = malloc(whole_length);
    if (!whole) {
      abort();
    }
    memcpy(whole, "1 0 obj ", 8);
    memcpy(whole + 8, text, length);
  }
  if (gpdf_arena_create(NULL, &arena) != GPDF_OK) {
    abort();
  }
  result = is_stream
      ? gpdf_indirect_object_parse(
            arena, whole, whole_length, &options, &again)
      : gpdf_object_parse(arena, whole, whole_length, &options, &again);
  if (result != GPDF_OK || again.consumed != whole_length) {
    abort();
  }
  second = dumped(again.object, &second_length);
  if (second_length != length || memcmp(second, text, length)) {
    abort();
  }
  if (gpdf_object_digest(NULL, object, digest[0]) != GPDF_OK ||
      gpdf_object_digest(NULL, again.object, digest[1]) != GPDF_OK ||
      memcmp(digest[0], digest[1], sizeof digest[0])) {
    abort();
  }
  if (is_stream) {
    free(whole);
  }
  a->free_fn(a->ctx, second);
  a->free_fn(a->ctx, text);
  gpdf_arena_destroy(arena);
}

static void one(const uint8_t * data, size_t size, const GPDF_Limits * limits,
    int indirect) {
  GPDF_Arena * arena = NULL;
  GPDF_Diagnostics * diagnostics = NULL;
  GPDF_ParseOptions options;
  GPDF_Parsed parsed;
  GPDF_Result result;

  if (gpdf_arena_create(NULL, &arena) != GPDF_OK ||
      gpdf_diagnostics_create(NULL, limits->max_diagnostics, &diagnostics) !=
          GPDF_OK) {
    abort();
  }
  memset(&options, 0, sizeof options);
  options.limits = limits;
  options.diagnostics = diagnostics;
  options.resolve_length = size && (data[size - 1] & 1) ? resolve : NULL;
  result = indirect
      ? gpdf_indirect_object_parse(arena, data, size, &options, &parsed)
      : gpdf_object_parse(arena, data, size, &options, &parsed);
  if (result == GPDF_OK) {
    if (!parsed.object || parsed.consumed > size ||
        parsed.failure.code != GPDF_DIAG_NONE) {
      abort();
    }
    saw[gpdf_object_type(parsed.object) == GPDF_OBJECT_STREAM] = 1;
    round_trip(parsed.object);
  } else {
    /* A refusal gives no object and says why. */
    if (parsed.object || parsed.failure.code == GPDF_DIAG_NONE ||
        parsed.failure.offset > size) {
      abort();
    }
    if (result == GPDF_ERR_CORRUPT) {
      saw[2] = 1;
    } else if (result == GPDF_ERR_LIMIT) {
      saw[3] = 1;
    } else if (result == GPDF_ERR_UNSUPPORTED) {
      saw[4] = 1;
    } else if (result != GPDF_ERR_IO) {
      abort();
    }
  }
  gpdf_diagnostics_destroy(diagnostics);
  gpdf_arena_destroy(arena);
}

static const char * const chains[] = {
    "<</Filter /FlateDecode>>",
    "<</Filter /LZWDecode>>",
    "<</Filter /LZWDecode /DecodeParms <</EarlyChange 0>>>>",
    "<</Filter /ASCII85Decode>>",
    "<</Filter /ASCIIHexDecode>>",
    "<</Filter /RunLengthDecode>>",
    "<</Filter /FlateDecode /DecodeParms <</Predictor 12 /Columns 5>>>>",
    "<</Filter /FlateDecode /DecodeParms <</Predictor 2 /Colors 3 "
    "/BitsPerComponent 4 /Columns 5>>>>",
    "<</Filter /LZWDecode /DecodeParms <</Predictor 2 /BitsPerComponent 16 "
    "/Columns 3>>>>",
    "<</Filter [/ASCII85Decode /FlateDecode]>>",
    "<</Filter [/RunLengthDecode /RunLengthDecode /RunLengthDecode]>>",
    "<</Filter [/ASCIIHexDecode /DCTDecode]>>",
};

static void filtered(const uint8_t * data, size_t size) {
  GPDF_Arena * arena = NULL;
  GPDF_Parsed parsed;
  const GPDF_Object * stream = NULL;
  GPDF_Limits limits;
  GPDF_DecodeOptions options;
  GPDF_Decoded out;
  GPDF_Result result;
  uint64_t total = 0;
  const char * chain;

  if (!size) {
    return;
  }
  chain = chains[data[0] % (sizeof chains / sizeof *chains)];
  if (gpdf_arena_create(NULL, &arena) != GPDF_OK ||
      gpdf_object_parse(arena, chain, strlen(chain), NULL, &parsed) !=
          GPDF_OK ||
      gpdf_object_new_stream(
          arena, parsed.object, data + 1, size - 1, &stream) != GPDF_OK) {
    abort();
  }
  gpdf_limits_default(&limits);
  limits.max_stream_bytes = data[0] & 0x80 ? 64 : 1u << 20;
  limits.max_expansion_ratio = data[0] & 0x40 ? 4 : 2048;
  memset(&options, 0, sizeof options);
  options.limits = &limits;
  options.decoded_total = &total;
  result = gpdf_stream_decode(stream, &options, &out);
  if (result == GPDF_OK) {
    if (!out.data || out.data[out.length] || total != out.length ||
        out.length > limits.max_stream_bytes ||
        (!out.stopped &&
            out.length > (size - 1) * limits.max_expansion_ratio)) {
      abort();
    }
    saw[5] = 1;
  } else {
    if (out.data || out.length || total ||
        out.failure.code == GPDF_DIAG_NONE) {
      abort();
    }
    if (result == GPDF_ERR_CORRUPT) {
      saw[6] = 1;
    } else if (result == GPDF_ERR_LIMIT) {
      saw[7] = 1;
    } else {
      abort();
    }
  }
  gpdf_decoded_clear(&out, NULL);
  gpdf_arena_destroy(arena);
}

typedef struct {
  const uint8_t * data;
  size_t size;
} Bytes;

static GPDF_Result read_at(void * context, uint64_t offset, void * buffer,
    size_t size, size_t * got) {
  const Bytes * bytes = context;
  size_t n = bytes->size - (size_t)offset;
  n = n < size ? n : size;
  n = n < 509 ? n : 509;
  memcpy(buffer, bytes->data + offset, n);
  *got = n;
  return GPDF_OK;
}

#define COMPARED 256

/* How a file is loaded: with the password of the encrypted seeds. */
static void options_of(GPDF_LoadOptions * options, bool strict) {
  memset(options, 0, sizeof *options);
  options->strict = strict;
  options->password = "user pw";
  options->password_length = 7;
}

/* Randomness that is the same each time `*state` starts the same. */
static GPDF_Result counting(void * context, void * out, size_t n) {
  unsigned * state = context;
  uint8_t * bytes = out;
  for (size_t i = 0; i < n; i++) {
    *state = *state * 1103515245u + 12345u;
    bytes[i] = (uint8_t)(*state >> 16);
  }
  return GPDF_OK;
}

/* One object's answer: the result, and the text of what was given. */
static GPDF_Result ask(GPDF_Doc * doc, uint32_t n, char ** text) {
  GPDF_Entry entry;
  GPDF_Ref ref;
  const GPDF_Object * object = NULL;
  GPDF_Result result;
  size_t length = 0;

  *text = NULL;
  if (gpdf_doc_entry(doc, n, &entry) != GPDF_OK) {
    abort();
  }
  ref.number = n;
  ref.generation = entry.generation;
  result = gpdf_doc_resolve(doc, ref, &object);
  if (result == GPDF_OK) {
    *text = dumped(object, &length);
    if (gpdf_object_type(object) == GPDF_OBJECT_STREAM) {
      GPDF_Decoded decoded;
      (void)gpdf_doc_stream_decode(doc, object, &decoded);
      gpdf_decoded_clear(&decoded, NULL);
    }
  }
  return result;
}

static void compare(GPDF_Doc * one_doc, GPDF_Doc * other) {
  GPDF_Result results[COMPARED];
  char * texts[COMPARED];
  int limited = 0;
  uint32_t n;
  uint32_t end = gpdf_doc_object_limit(one_doc);

  if (end != gpdf_doc_object_limit(other)) {
    abort();
  }
  end = end < COMPARED ? end : COMPARED;
  for (n = 0; n < end; n++) {
    results[n] = ask(one_doc, n, &texts[n]);
    limited |= results[n] == GPDF_ERR_LIMIT;
  }
  for (n = end; n-- > 0;) {
    char * text = NULL;
    GPDF_Result result = ask(other, n, &text);
    limited |= result == GPDF_ERR_LIMIT;
    /* What a limit on the whole document stops depends on what came first. */
    if (!limited &&
        (result != results[n] || (text && strcmp(text, texts[n])))) {
      abort();
    }
    free(text);
    free(texts[n]);
  }
}

#define ASKED 64

/* What one feature says, as a number that differs when its answer does. */
static uint64_t mix(uint64_t sum, const void * bytes, size_t length) {
  const uint8_t * at = bytes;
  while (length--) {
    sum = (sum ^ *at++) * 1099511628211u;
  }
  return sum;
}

#define MIX(sum, value) sum = mix(sum, &(value), sizeof(value))

static uint64_t place(uint64_t sum, const GPDF_Destination * d) {
  MIX(sum, d->kind);
  MIX(sum, d->page);
  MIX(sum, d->given);
  return sum;
}

static GPDF_Result pages(GPDF_Doc * doc, uint64_t * sum) {
  size_t count = 0;
  GPDF_Result result = gpdf_doc_page_count(doc, &count);
  if (result != GPDF_OK) {
    return result;
  }
  saw[12] |= count != 0;
  MIX(*sum, count);
  for (size_t i = 0; i < count && i < ASKED; i++) {
    GPDF_Page page;
    char * label = NULL;
    size_t length = 0;
    GPDF_Result got = gpdf_doc_page(doc, i, &page);
    MIX(*sum, got);
    if (got == GPDF_OK) {
      MIX(*sum, page.media);
      MIX(*sum, page.crop);
      MIX(*sum, page.art);
      MIX(*sum, page.rotate);
    } else if (got == GPDF_ERR_LIMIT) {
      return got;
    }
    got = gpdf_doc_page_label(doc, i, &label, &length);
    if (got == GPDF_OK) {
      *sum = mix(*sum, label, length);
      free(label);
    } else if (got == GPDF_ERR_LIMIT) {
      return got;
    }
  }
  return GPDF_OK;
}

static GPDF_Result structure(GPDF_Doc * doc, uint64_t * sum) {
  size_t pages = 0;
  GPDF_Result result = gpdf_doc_page_count(doc, &pages);
  for (size_t p = 0; result == GPDF_OK && p < pages && p < ASKED; p++) {
    const GPDF_MarkedContent * items = NULL;
    size_t count = 0;
    result = gpdf_doc_page_structure(doc, p, &items, &count);
    for (size_t i = 0; result == GPDF_OK && i < count && i < ASKED; i++) {
      MIX(*sum, items[i].mcid);
      MIX(*sum, items[i].stream.number);
    }
  }
  return result;
}

static GPDF_Result outline(GPDF_Doc * doc, uint64_t * sum) {
  GPDF_Result result = structure(doc, sum);
  if (result != GPDF_OK) {
    return result;
  }
  size_t count = 0;
  result = gpdf_doc_outline_count(doc, &count);
  if (result != GPDF_OK) {
    return result;
  }
  saw[13] |= count != 0;
  MIX(*sum, count);
  for (size_t i = 0; i < count && i < ASKED; i++) {
    const GPDF_OutlineItem * item = NULL;
    if (gpdf_doc_outline_item(doc, i, &item) != GPDF_OK) {
      abort();
    }
    MIX(*sum, item->level);
    *sum = mix(*sum, item->title, item->title_length);
    *sum = place(*sum, &item->destination);
  }
  return GPDF_OK;
}

static GPDF_Result names(GPDF_Doc * doc, uint64_t * sum) {
  size_t count = 0;
  GPDF_Result result = gpdf_doc_named_count(doc, &count);
  if (result != GPDF_OK) {
    return result;
  }
  saw[15] |= count != 0;
  MIX(*sum, count);
  for (size_t i = 0; i < count && i < ASKED; i++) {
    const uint8_t * name = NULL;
    size_t length = 0;
    GPDF_Destination destination;
    if (gpdf_doc_named_destination(doc, i, &name, &length, &destination) !=
        GPDF_OK) {
      abort();
    }
    *sum = mix(*sum, name, length);
    *sum = place(*sum, &destination);
  }
  return GPDF_OK;
}

static GPDF_Result layers(GPDF_Doc * doc, uint64_t * sum) {
  size_t count = 0;
  GPDF_Result result = gpdf_doc_layer_count(doc, &count);
  if (result != GPDF_OK) {
    return result;
  }
  saw[14] |= count != 0;
  MIX(*sum, count);
  for (int event = 0; event < GPDF_LAYER_EVENT_COUNT; event++) {
    if (gpdf_doc_layers_apply(doc, (GPDF_LayerEvent)event) != GPDF_OK) {
      abort();
    }
    for (size_t i = 0; i < count && i < ASKED; i++) {
      GPDF_Layer layer;
      if (gpdf_doc_layer(doc, i, &layer) != GPDF_OK) {
        abort();
      }
      *sum = mix(*sum, layer.name, layer.name_length);
      MIX(*sum, layer.on);
    }
  }
  /* Every object with a small number, taken for what marks content. */
  for (uint32_t n = 1; n < ASKED; n++) {
    GPDF_Ref ref = {n, 0};
    const GPDF_Object * object = NULL;
    bool visible = false;
    GPDF_Result got = gpdf_doc_resolve(doc, ref, &object);
    if (got == GPDF_OK) {
      got = gpdf_doc_content_visible(doc, object, &visible);
    }
    if (got == GPDF_ERR_LIMIT) {
      return got;
    }
    MIX(*sum, visible);
  }
  return GPDF_OK;
}

static uint64_t text_mix(uint64_t sum, const char * text) {
  return text ? mix(sum, text, strlen(text) + 1) : mix(sum, "\1", 1);
}

static GPDF_Result metadata(GPDF_Doc * doc, uint64_t * sum) {
  GPDF_Metadata records[2];
  GPDF_ViewerPreferences viewer;
  GPDF_MetadataComparison compared;
  GPDF_Result result = gpdf_doc_info(doc, &records[0]);
  GPDF_Result xmp;

  if (result != GPDF_OK) {
    return result;
  }
  xmp = gpdf_doc_xmp(doc, &records[1]);
  if (xmp != GPDF_OK) {
    return xmp == GPDF_ERR_CORRUPT ? GPDF_OK : xmp;
  }
  saw[22] = 1;
  for (int r = 0; r < 2; r++) {
    for (int f = 0; f < GPDF_INFO_FIELD_COUNT; f++) {
      *sum = text_mix(*sum, records[r].values[f]);
    }
  }
  result = gpdf_doc_metadata_compare(doc, &compared);
  if (result == GPDF_OK) {
    MIX(*sum, compared.differ);
    result = gpdf_doc_viewer_preferences(doc, &viewer);
  }
  if (result == GPDF_OK) {
    MIX(*sum, viewer.flags);
    *sum = text_mix(*sum, viewer.page_mode);
  }
  if (result == GPDF_OK) {
    size_t count = 0;
    result = gpdf_doc_xmp_property_count(doc, &count);
    for (size_t i = 0; result == GPDF_OK && i < count && i < ASKED; i++) {
      GPDF_XmpProperty property;
      result = gpdf_doc_xmp_property(doc, i, &property);
      if (result != GPDF_OK) {
        return result;
      }
      *sum = text_mix(*sum, property.ns);
      *sum = text_mix(*sum, property.name);
      for (size_t k = 0; k < property.item_count && k < ASKED; k++) {
        *sum = text_mix(*sum, property.items[k]);
        *sum = text_mix(*sum, property.languages[k]);
      }
    }
  }
  return result;
}

static GPDF_Result attachments(GPDF_Doc * doc, uint64_t * sum) {
  size_t count = 0;
  GPDF_Result result = gpdf_doc_attachment_count(doc, &count);
  if (result != GPDF_OK) {
    return result;
  }
  saw[23] |= count != 0;
  MIX(*sum, count);
  for (size_t i = 0; i < count && i < ASKED; i++) {
    GPDF_Attachment file;
    if (gpdf_doc_attachment(doc, i, &file) != GPDF_OK) {
      abort();
    }
    *sum = text_mix(*sum, file.name);
    *sum = text_mix(*sum, file.created);
    MIX(*sum, file.stream.number);
  }
  return GPDF_OK;
}

static GPDF_Result actions(GPDF_Doc * doc, uint64_t * sum) {
  size_t count = 0;
  GPDF_Result result = gpdf_doc_action_count(doc, &count);
  if (result != GPDF_OK) {
    return result;
  }
  saw[24] |= count != 0;
  MIX(*sum, count);
  for (size_t i = 0; i < count && i < ASKED; i++) {
    GPDF_Action action;
    if (gpdf_doc_action(doc, i, &action) != GPDF_OK) {
      abort();
    }
    MIX(*sum, action.kind);
    *sum = text_mix(*sum, action.target);
  }
  return GPDF_OK;
}

static GPDF_Result annotations(GPDF_Doc * doc, uint64_t * sum) {
  size_t pages_ = 0;
  GPDF_Result result = gpdf_doc_page_count(doc, &pages_);
  for (size_t p = 0; result == GPDF_OK && p < pages_ && p < 8; p++) {
    size_t count = 0;
    result = gpdf_doc_annotation_count(doc, p, &count);
    for (size_t i = 0; result == GPDF_OK && i < count && i < ASKED; i++) {
      GPDF_Annotation a;
      result = gpdf_doc_annotation(doc, p, i, &a);
      if (result != GPDF_OK) {
        break;
      }
      saw[28] = 1;
      MIX(*sum, a.type);
      MIX(*sum, a.ref.number);
      MIX(*sum, a.rect.left);
      MIX(*sum, a.quad_count);
      MIX(*sum, a.ink_count);
      MIX(*sum, a.destination.page);
      *sum = text_mix(*sum, a.contents);
      *sum = text_mix(*sum, a.modified);
      *sum = text_mix(*sum, a.file_name);
      for (size_t k = 0; k < a.ink_count && k < ASKED; k++) {
        MIX(*sum, a.ink[k].count);
      }
    }
  }
  return result;
}

/* Every signature checked, and every revision's length asked for. */
static void walk_signatures(GPDF_Doc * doc) {
  size_t count = 0;
  size_t i;
  uint64_t length = 0;
  if (gpdf_doc_signature_count(doc, &count) != GPDF_OK) {
    return;
  }
  for (i = 0; i < count && i < 8; i++) {
    GPDF_SignatureReport report;
    if (gpdf_doc_signature_verify(doc, i, &report) == GPDF_OK) {
      gpdf_signature_report_clear(doc, &report);
    }
    /* With no anchor nothing is trusted, and the file's evidence is still
     * gathered. */
    GCERT_TrustStore * anchors = NULL;
    if (gcert_trust_new(NULL, NULL, &anchors) == GCERT_OK) {
      GPDF_TrustOptions options = {anchors, 0, NULL, 0, NULL, true, NULL, 0};
      GPDF_TrustReport trust;
      if (gpdf_doc_signature_trust(doc, i, &options, &trust) == GPDF_OK) {
        if (trust.trust == GPDF_TRUST_TRUSTED) {
          abort();
        }
        gpdf_trust_report_clear(&trust);
      }
      gcert_trust_free(anchors);
    }
    GPDF_ChangeReport changes;
    if (gpdf_doc_signature_changes(doc, i, NULL, 0, &changes) == GPDF_OK) {
      gpdf_change_report_clear(doc, &changes);
    }
  }
  if (gpdf_doc_revision_count(doc, &count) != GPDF_OK) {
    return;
  }
  for (i = 0; i < count && i < 8; i++) {
    (void)gpdf_doc_revision_length(doc, i, &length);
  }
}

static GPDF_Result fields(GPDF_Doc * doc, uint64_t * sum) {
  size_t count = 0;
  GPDF_Result result = gpdf_doc_field_count(doc, &count);
  for (size_t i = 0; result == GPDF_OK && i < count && i < ASKED; i++) {
    GPDF_Field f;
    result = gpdf_doc_field(doc, i, &f);
    if (result != GPDF_OK) {
      break;
    }
    saw[30] = 1;
    MIX(*sum, f.type);
    MIX(*sum, f.flags);
    MIX(*sum, f.widget_count);
    MIX(*sum, f.option_count);
    *sum = text_mix(*sum, f.name);
    for (size_t k = 0; k < f.value_count && k < ASKED; k++) {
      *sum = text_mix(*sum, f.values[k]);
    }
  }
  return result;
}

/* The bytes as data for a form with a field of each kind that takes one. */
static void imported(const uint8_t * data, size_t size) {
  static const char FORM[] =
      "%PDF-1.7\n1 0 obj <</Type /Catalog /Pages 2 0 R /AcroForm <</Fields "
      "[3 0 R 4 0 R 5 0 R]>>>> endobj\n2 0 obj <</Type /Pages /Kids [] "
      "/Count 0>> endobj\n3 0 obj <</T (a) /FT /Tx /MaxLen 9>> endobj\n"
      "4 0 obj <</T (b) /FT /Btn /Subtype /Widget /AP <</N <</Yes null "
      "/Off null>>>>>> endobj\n5 0 obj <</T (c) /FT /Ch /Ff 2097152 /Opt "
      "[(x) (y)]>> endobj\ntrailer <</Root 1 0 R>>\n";
  GPDF_Source * source = NULL;
  GPDF_Doc * doc = NULL;
  GPDF_FormImport report;

  if (gpdf_source_create_memory(NULL, FORM, sizeof FORM - 1, &source) !=
          GPDF_OK ||
      gpdf_doc_load(NULL, source, NULL, &doc) != GPDF_OK) {
    abort();
  }
  if (gpdf_doc_form_import(doc, data, size, &report) == GPDF_OK &&
      report.set) {
    /* What was taken is written, and reads back the same. */
    for (int f = GPDF_FORM_FDF; f <= GPDF_FORM_XFDF; f++) {
      GPDF_Decoded out;
      GPDF_Result result =
          gpdf_doc_form_export(doc, (GPDF_FormFormat)f, NULL, &out);
      if (result == GPDF_ERR_UNSUPPORTED && f == GPDF_FORM_XFDF) {
        continue;
      }
      if (result != GPDF_OK ||
          gpdf_doc_form_import(doc, out.data, out.length, &report) !=
              GPDF_OK ||
          report.refused || report.unknown) {
        abort();
      }
      saw[31] = 1;
      gpdf_decoded_clear(&out, NULL);
    }
  }
  gpdf_doc_free(doc);
  gpdf_source_destroy(source);
}

/* The bytes as annotations for a document of two pages that has one. */
static void annotations_in(const uint8_t * data, size_t size) {
  static const char PAGES[] =
      "%PDF-1.7\n1 0 obj <</Type /Catalog /Pages 2 0 R>> endobj\n2 0 obj "
      "<</Type /Pages /Kids [3 0 R 4 0 R] /Count 2>> endobj\n3 0 obj <</Type "
      "/Page /Parent 2 0 R /Annots [5 0 R]>> endobj\n4 0 obj <</Type /Page "
      "/Parent 2 0 R>> endobj\n5 0 obj <</Type /Annot /Subtype /Text /NM (n) "
      "/Rect [0 0 1 1]>> endobj\ntrailer <</Root 1 0 R>>\n";
  GPDF_Source * source = NULL;
  GPDF_Doc * doc = NULL;
  GPDF_AnnotationImport report;

  if (gpdf_source_create_memory(NULL, PAGES, sizeof PAGES - 1, &source) !=
          GPDF_OK ||
      gpdf_doc_load(NULL, source, NULL, &doc) != GPDF_OK) {
    abort();
  }
  if (gpdf_doc_annotation_import(doc, data, size, &report) == GPDF_OK &&
      (report.added || report.replaced)) {
    /* What was taken can be written, and what is written can be taken. */
    for (int f = GPDF_FORM_FDF; f <= GPDF_FORM_XFDF; f++) {
      GPDF_Decoded out = {0};
      GPDF_Result result =
          gpdf_doc_annotation_export(doc, (GPDF_FormFormat)f, NULL, &out);
      if (result == GPDF_OK) {
        result = gpdf_doc_annotation_import(doc, out.data, out.length, &report);
        gpdf_decoded_clear(&out, NULL);
        if (result == GPDF_OK) {
          saw[31] = 1;
          continue;
        }
      }
      if (result != GPDF_ERR_UNSUPPORTED && result != GPDF_ERR_LIMIT &&
          result != GPDF_ERR_CORRUPT) {
        abort();
      }
    }
  }
  gpdf_doc_free(doc);
  gpdf_source_destroy(source);
}

/* Both documents say the same, whichever order they are asked in. */
static void features(GPDF_Doc * one_doc, GPDF_Doc * other) {
  static GPDF_Result (*const ASK[])(GPDF_Doc *, uint64_t *) = {
      pages, outline, names, layers, metadata, attachments, actions,
      annotations, fields};
  enum { ASKS = sizeof ASK / sizeof *ASK };
  uint64_t sums[2][ASKS] = {{0}};
  GPDF_Result results[2][ASKS];
  int i;

  for (i = 0; i < ASKS; i++) {
    results[0][i] = ASK[i](one_doc, &sums[0][i]);
    results[1][ASKS - 1 - i] = ASK[ASKS - 1 - i](other, &sums[1][ASKS - 1 - i]);
  }
  for (i = 0; i < ASKS; i++) {
    if (results[0][i] == GPDF_ERR_LIMIT || results[1][i] == GPDF_ERR_LIMIT) {
      return;
    }
  }
  for (i = 0; i < ASKS; i++) {
    if (results[0][i] != results[1][i] ||
        (results[0][i] == GPDF_OK && sums[0][i] != sums[1][i])) {
      abort();
    }
  }
}

static bool may_refuse(GPDF_Result result) {
  return result == GPDF_ERR_UNSUPPORTED || result == GPDF_ERR_LIMIT ||
      result == GPDF_ERR_CORRUPT || result == GPDF_ERR_MISMATCH;
}

/*
 * A rewrite loads strictly, holds the same objects as what it was made from,
 * and rewrites to itself.
 */
static void rewritten(const uint8_t * data, size_t size, GPDF_Doc * doc,
    bool strict, uint8_t flags, const GPDF_Limits * limits) {
  GPDF_SaveOptions save;
  GPDF_LoadOptions options;
  GPDF_Source * one_source = NULL;
  GPDF_Source * two_source = NULL;
  GPDF_Doc * original = NULL;
  GPDF_Doc * reloaded = NULL;
  uint8_t * out = NULL;
  uint8_t * again = NULL;
  size_t length = 0;
  size_t again_length = 0;
  GPDF_Result result;

  memset(&save, 0, sizeof save);
  save.mode = GPDF_SAVE_REWRITE;
  save.structure = (GPDF_Structure)(flags % GPDF_STRUCTURE_COUNT);
  save.compress_streams = (flags & 0x04) == 0;
  save.break_signatures = (flags & 0x02) != 0;
  GPDF_EncryptOptions encrypt;
  unsigned state = 1;
  memset(&encrypt, 0, sizeof encrypt);
  encrypt.user_password = "user pw";
  encrypt.user_password_length = 7;
  encrypt.leave_metadata = (flags & 0x20) != 0;
  encrypt.attachments_only = (flags & 0x40) != 0;
  save.encryption = (GPDF_EncryptionMode)(size % GPDF_ENCRYPTION_COUNT);
  save.encrypt = &encrypt;
  save.keep_weak_encryption = (flags & 0x10) == 0;
  save.random = counting;
  save.random_context = &state;
  if (flags & 0x80) {
    save.linearize = true;
    save.structure = GPDF_STRUCTURE_AUTO;
  }
  result = gpdf_doc_save_to_memory(doc, &save, &out, &length);
  if (result != GPDF_OK) {
    saw[17] = 1;
    if (!may_refuse(result)) {
      abort();
    }
    return;
  }
  if (save.encryption == GPDF_ENCRYPTION_SET) {
    saw[27] = 1;
  }
  saw[16] = 1;
  memset(&options, 0, sizeof options);
  if (gpdf_source_create_memory(NULL, out, length, &two_source) != GPDF_OK ||
      gpdf_source_create_memory(NULL, data, size, &one_source) != GPDF_OK) {
    abort();
  }
  options_of(&options, true);
  result = gpdf_doc_load(NULL, two_source, &options, &reloaded);
  options.strict = strict;
  /* What is read, and whether it is repaired, can turn on the limits, so the
   * original is read under the ones `doc` was, but for the cache's: the
   * comparison cannot trim, and would fill a small one. */
  GPDF_Limits reading = *limits;
  GPDF_Limits defaults;
  gpdf_limits_default(&defaults);
  reading.max_cache_bytes = defaults.max_cache_bytes;
  options.limits = &reading;
  if (result != GPDF_OK ||
      gpdf_doc_load(NULL, one_source, &options, &original) != GPDF_OK) {
    abort();
  }
  /* New encryption says in the catalog that it is there, so those two
   * differ by that. */
  /* Linearized, inherited entries move to the pages, so the graphs differ. */
  if ((save.encryption != GPDF_ENCRYPTION_SET && !save.linearize &&
          gpdf_same_graph(original, reloaded, NULL)) ||
      gpdf_doc_is_repaired(reloaded)) {
    abort();
  }
  state = 1;
  if (gpdf_doc_save_to_memory(reloaded, &save, &again, &again_length) !=
          GPDF_OK ||
      !gpdf_same_bytes(out, length, again, again_length)) {
    abort();
  }
  free(out);
  free(again);
  gpdf_doc_free(original);
  gpdf_doc_free(reloaded);
  gpdf_source_destroy(one_source);
  gpdf_source_destroy(two_source);
}

/* Change a document, append the change, and read it back. */
static void appended(
    const uint8_t * data, size_t size, bool strict, uint8_t flags) {
  GPDF_SaveOptions save;
  GPDF_LoadOptions options;
  GPDF_Source * one_source = NULL;
  GPDF_Source * two_source = NULL;
  GPDF_Doc * changed = NULL;
  GPDF_Doc * reloaded = NULL;
  GPDF_Ref ref = {0, 0};
  uint8_t * out = NULL;
  uint8_t * again = NULL;
  size_t length = 0;
  size_t again_length = 0;
  GPDF_Result result;

  unsigned state = 1;
  options_of(&options, strict);
  if (gpdf_source_create_memory(NULL, data, size, &one_source) != GPDF_OK ||
      gpdf_doc_load(NULL, one_source, &options, &changed) != GPDF_OK) {
    abort();
  }
  result = gpdf_change(changed);
  /* One object more deleted, chosen by the input, but never the catalog. */
  if (result == GPDF_OK && size) {
    GPDF_Ref root = {0, 0};
    gpdf_object_reference(
        gpdf_dictionary_find(gpdf_doc_trailer(changed), "Root"), &root);
    ref.number = data[size / 2] % 16u;
    if (ref.number != root.number) {
      result = gpdf_doc_delete(changed, ref);
      result = result == GPDF_ERR_INVALID ? GPDF_OK : result;
    }
  }
  memset(&save, 0, sizeof save);
  save.mode = GPDF_SAVE_APPEND;
  save.compress_streams = (flags & 0x04) == 0;
  save.keep_weak_encryption = (flags & 0x10) == 0;
  save.random = counting;
  save.random_context = &state;
  if (result == GPDF_OK) {
    result = gpdf_doc_save_to_memory(changed, &save, &out, &length);
  }
  if (result != GPDF_OK) {
    saw[19] = 1;
    if (!may_refuse(result)) {
      abort();
    }
  } else {
    saw[18] = 1;
    state = 1;
    if (length <= size || memcmp(out, data, size) ||
        gpdf_doc_save_to_memory(changed, &save, &again, &again_length) !=
            GPDF_OK ||
        !gpdf_same_bytes(out, length, again, again_length) ||
        gpdf_source_create_memory(NULL, out, length, &two_source) !=
            GPDF_OK) {
      abort();
    }
    options.strict = false;
    if (gpdf_doc_load(NULL, two_source, &options, &reloaded) != GPDF_OK ||
        gpdf_same_graph(changed, reloaded, NULL) ||
        gpdf_doc_is_repaired(reloaded)) {
      abort();
    }
  }
  free(out);
  free(again);
  gpdf_doc_free(changed);
  gpdf_doc_free(reloaded);
  gpdf_source_destroy(one_source);
  gpdf_source_destroy(two_source);
}

static void open_for_change(const uint8_t * data, size_t size, bool strict,
    GPDF_Source ** source, GPDF_Doc ** doc) {
  GPDF_LoadOptions options;
  options_of(&options, strict);
  if (gpdf_source_create_memory(NULL, data, size, source) != GPDF_OK ||
      gpdf_doc_load(NULL, *source, &options, doc) != GPDF_OK) {
    abort();
  }
}

/* What was made holds `pages` pages and is a file without fault. */
static void sound(GPDF_Doc * doc, size_t pages) {
  GPDF_SaveOptions save;
  GPDF_LoadOptions options;
  GPDF_Source * source = NULL;
  GPDF_Doc * back = NULL;
  uint8_t * out = NULL;
  size_t length = 0;
  size_t count = 0;
  GPDF_Result result;

  memset(&save, 0, sizeof save);
  save.mode = GPDF_SAVE_REWRITE;
  memset(&options, 0, sizeof options);
  options.strict = true;
  result = gpdf_doc_save_to_memory(doc, &save, &out, &length);
  if (result != GPDF_OK) {
    if (!may_refuse(result)) {
      abort();
    }
    return;
  }
  if (gpdf_source_create_memory(NULL, out, length, &source) != GPDF_OK ||
      gpdf_doc_load(NULL, source, &options, &back) != GPDF_OK ||
      gpdf_doc_is_repaired(back)) {
    abort();
  }
  result = gpdf_doc_page_count(back, &count);
  if (result == GPDF_OK ? count != pages : !may_refuse(result)) {
    abort();
  }
  gpdf_doc_free(back);
  gpdf_source_destroy(source);
  free(out);
}

/* Import, move and remove pages, with options the input chooses. */
static void assembled(
    const uint8_t * data, size_t size, bool strict, uint8_t flags) {
  GPDF_Source * sources[3] = {0};
  GPDF_Doc * docs[3] = {0};
  GPDF_Doc * made = NULL;
  GPDF_ImportOptions options;
  const uint8_t choice = size ? data[size / 3] : 0;
  size_t pages = 0;
  size_t chosen[2];
  GPDF_Result result;

  memset(&options, 0, sizeof options);
  options.destinations = (GPDF_Collision)(choice % 3u);
  options.attachments = (GPDF_Collision)((choice >> 2) % 3u);
  options.structure = (GPDF_Collision)((choice >> 4) % 3u);
  options.fields =
      choice & 0x40 ? GPDF_COLLISION_REFUSE : GPDF_COLLISION_RENAME;
  options.join_layers = (choice & 0x80) != 0;
  for (int i = 0; i < 3; i++) {
    open_for_change(data, size, strict, &sources[i], &docs[i]);
  }
  result = gpdf_doc_page_count(docs[0], &pages);
  if (result != GPDF_OK || !pages || pages > 64 ||
      gpdf_doc_is_locked(docs[0])) {
    goto done;
  }
  chosen[0] = flags % pages;
  chosen[1] = choice % pages;

  /* All of it into a new document, then two of its pages again. */
  if (gpdf_doc_create(NULL, &made) != GPDF_OK) {
    abort();
  }
  result = gpdf_doc_import_pages(made, 0, docs[0], NULL, 0, &options);
  if (result == GPDF_OK) {
    result =
        gpdf_doc_import_pages(made, pages / 2, docs[1], chosen, 2, &options);
  }
  if (result == GPDF_OK) {
    saw[20] = 1;
    sound(made, pages + 2);
  } else if (!may_refuse(result) && result != GPDF_ERR_INVALID) {
    abort();
  }

  /* Into the document itself as loaded, and its pages moved about. */
  result = gpdf_doc_import_pages(docs[2], pages, docs[1], chosen, 1, &options);
  if (result == GPDF_OK) {
    result = gpdf_doc_move_page(docs[2], pages, chosen[0]);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_remove_pages(docs[2], chosen[1], 1);
  }
  if (result == GPDF_OK) {
    saw[21] = 1;
    sound(docs[2], pages);
  } else if (!may_refuse(result) && result != GPDF_ERR_INVALID) {
    abort();
  }

done:
  gpdf_doc_free(made);
  for (int i = 0; i < 3; i++) {
    gpdf_doc_free(docs[i]);
    gpdf_source_destroy(sources[i]);
  }
}

/*
 * Attaching, setting and taking out: what is written loads strictly, and holds
 * nothing of what was to go.
 */
static void sanitized(
    const uint8_t * data, size_t size, bool strict, uint8_t flags) {
  GPDF_Source * source = NULL;
  GPDF_Source * written = NULL;
  GPDF_Doc * doc = NULL;
  GPDF_Doc * back = NULL;
  GPDF_AttachmentFile file;
  GPDF_Metadata values;
  GPDF_SaveOptions save;
  GPDF_LoadOptions options;
  uint8_t * out = NULL;
  size_t length = 0;
  size_t count = 0;
  GPDF_Result result;
  const uint32_t classes =
      flags & 0x02 ? GPDF_SANITIZE_ALL : 1u + size % GPDF_SANITIZE_ALL;

  open_for_change(data, size, strict, &source, &doc);
  memset(&file, 0, sizeof file);
  file.name = "added";
  file.data = data;
  file.length = size < 16 ? size : 16;
  memset(&values, 0, sizeof values);
  values.values[GPDF_INFO_TITLE] = "title";
  result = gpdf_doc_attach(doc, &file);
  if (result == GPDF_OK) {
    result = gpdf_doc_set_metadata(doc, &values, 1u << GPDF_INFO_TITLE);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_attachment_count(doc, &count);
  }
  if (result == GPDF_OK && count) {
    result = gpdf_doc_detach(doc, size % count);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_sanitize(doc, classes);
  }
  if (result != GPDF_OK) {
    /* A name the document has already is invalid. */
    if (!may_refuse(result) && result != GPDF_ERR_INVALID) {
      abort();
    }
    goto done;
  }
  memset(&save, 0, sizeof save);
  save.mode = GPDF_SAVE_REWRITE;
  save.break_signatures = true;
  save.keep_weak_encryption = (flags & 0x10) == 0;
  result = gpdf_doc_save_to_memory(doc, &save, &out, &length);
  if (result != GPDF_OK) {
    if (!may_refuse(result)) {
      abort();
    }
    goto done;
  }
  options_of(&options, true);
  if (gpdf_source_create_memory(NULL, out, length, &written) != GPDF_OK ||
      gpdf_doc_load(NULL, written, &options, &back) != GPDF_OK ||
      gpdf_doc_is_repaired(back)) {
    abort();
  }
  saw[25] = 1;
  if (classes == GPDF_SANITIZE_ALL) {
    result = gpdf_doc_action_count(back, &count);
    for (size_t i = 0; result == GPDF_OK && i < count; i++) {
      GPDF_Action action;
      if (gpdf_doc_action(back, i, &action) != GPDF_OK ||
          action.kind != GPDF_ACTION_INTERNAL) {
        abort();
      }
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_attachment_count(back, &count);
      if (result == GPDF_OK && count) {
        abort();
      }
    }
  }

done:
  free(out);
  gpdf_doc_free(back);
  gpdf_source_destroy(written);
  gpdf_doc_free(doc);
  gpdf_source_destroy(source);
}

/* Add, change and remove annotations: what is written loads strictly. */
static void annotated(
    const uint8_t * data, size_t size, bool strict, uint8_t flags) {
  GPDF_Source * source = NULL;
  GPDF_Doc * doc = NULL;
  GPDF_Annotation a;
  size_t pages_ = 0;
  size_t count = 0;
  size_t page = 0;
  size_t index = 0;
  GPDF_Result result;

  open_for_change(data, size, strict, &source, &doc);
  result = gpdf_doc_page_count(doc, &pages_);
  if (result != GPDF_OK || !pages_ || pages_ > 64 || gpdf_doc_is_locked(doc)) {
    goto done;
  }
  page = flags % pages_;
  memset(&a, 0, sizeof a);
  a.type = GPDF_ANNOT_LINK;
  a.rect.right = a.rect.top = 1;
  a.destination.kind = (GPDF_DestinationKind)(1 + size % 8);
  a.destination.page = size % pages_;
  a.destination.given = flags;
  result = gpdf_doc_annotation_add(doc, page, &a,
      GPDF_ANNOT_SET_RECT | GPDF_ANNOT_SET_DESTINATION, &index);
  if (result == GPDF_OK) {
    result = gpdf_doc_annotation_count(doc, page, &count);
  }
  if (result == GPDF_OK) {
    /* Adding takes a number nothing refers to: the tree is the same one. */
    size_t after = 0;
    if (gpdf_doc_page_count(doc, &after) != GPDF_OK || after != pages_ ||
        !count) {
      abort();
    }
    /* The first one there, whatever it is. */
    a.title = "title";
    a.color.count = 1;
    result = gpdf_doc_annotation_set(doc, page, size % count, &a,
        GPDF_ANNOT_SET_TITLE | GPDF_ANNOT_SET_COLOR);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_annotation_remove(doc, page, flags % count);
  }
  if (result == GPDF_OK) {
    saw[29] = 1;
    sound(doc, pages_);
  } else if (!may_refuse(result) && result != GPDF_ERR_INVALID) {
    abort();
  }

done:
  gpdf_doc_free(doc);
  gpdf_source_destroy(source);
}

static void loaded(const uint8_t * data, size_t size, uint8_t flags) {
  Bytes bytes = {data, size};
  GPDF_Source * memory = NULL;
  GPDF_Source * callbacks = NULL;
  GPDF_Doc * from_memory = NULL;
  GPDF_Doc * from_callbacks = NULL;
  GPDF_Limits limits;
  GPDF_LoadOptions options;
  GPDF_Diagnostic failure;
  GPDF_Result first;
  GPDF_Result second;

  gpdf_limits_default(&limits);
  /* Small enough that a mutated count cannot make one input slow. */
  limits.max_objects = 1u << 16;
  limits.max_stream_bytes = 1u << 20;
  limits.max_decoded_bytes = 1u << 22;
  limits.max_cache_bytes = 1u << 22;
  if (flags & 0x08) {
    limits.max_objects = 9;
    limits.max_cache_bytes = 8192;
  }
  if (flags & 0x40) {
    limits.max_revisions = 1;
    limits.max_xref_sections = 2;
    limits.max_object_stream_entries = 2;
    limits.max_reread_bytes = 0;
  }
  if (flags & 0x10) {
    limits.max_file_bytes = 32;
  }
  if (flags & 0x20) {
    limits.max_repair_scan_bytes = 256;
  }
  if (flags & 0x04) {
    limits.max_pages = 1;
    limits.max_nesting = 3;
  }
  options_of(&options, (flags & 0x80) != 0);
  options.limits = &limits;
  options.failure = &failure;
  if (gpdf_source_create_memory(NULL, data, size, &memory) != GPDF_OK ||
      gpdf_source_create_callbacks(NULL, read_at, &bytes, size, &callbacks) !=
          GPDF_OK) {
    abort();
  }
  first = gpdf_doc_load(NULL, memory, &options, &from_memory);
  if (first != GPDF_OK && failure.code == GPDF_DIAG_NONE) {
    abort();
  }
  second = gpdf_doc_load(NULL, callbacks, &options, &from_callbacks);
  if (first != second) {
    abort();
  }
  if (first == GPDF_OK) {
    saw[8] = 1;
    saw[26] |= gpdf_doc_is_encrypted(from_memory) &&
        !gpdf_doc_is_locked(from_memory);
    compare(from_memory, from_callbacks);
    /* What the reads above left in the cache differs, so afresh. */
    if (gpdf_doc_trim(from_memory) != GPDF_OK ||
        gpdf_doc_trim(from_callbacks) != GPDF_OK) {
      abort();
    }
    features(from_memory, from_callbacks);
    walk_signatures(from_memory);
    saw[11] |= gpdf_doc_is_repaired(from_memory);
    rewritten(data, size, from_memory, options.strict, flags, &limits);
    appended(data, size, options.strict, flags);
    assembled(data, size, options.strict, flags);
    sanitized(data, size, options.strict, flags);
    annotated(data, size, options.strict, flags);
  } else if (first == GPDF_ERR_CORRUPT) {
    saw[9] = 1;
  } else if (first == GPDF_ERR_LIMIT) {
    saw[10] = 1;
  } else if (first != GPDF_ERR_FORMAT && first != GPDF_ERR_UNSUPPORTED) {
    abort();
  }
  gpdf_doc_free(from_memory);
  gpdf_doc_free(from_callbacks);
  gpdf_source_destroy(memory);
  gpdf_source_destroy(callbacks);
}

/* What is encoded decodes to what it was. */
static void encoded(const uint8_t * data, size_t size) {
  static const char * const FILTERS[] = {
      "<</Filter /FlateDecode>>",
      "<</Filter /ASCIIHexDecode>>",
      "<</Filter /ASCII85Decode>>",
  };
  int encoding;

  if (size > 4096) {
    return;
  }
  for (encoding = 0; encoding < GPDF_ENCODE_COUNT; encoding++) {
    GPDF_Arena * arena = NULL;
    GPDF_Parsed parsed;
    const GPDF_Object * stream = NULL;
    GPDF_Decoded decoded;
    uint8_t * out = NULL;
    size_t length = 0;

    if (gpdf_encode(NULL, (GPDF_Encoding)encoding, data, size, &out,
            &length) != GPDF_OK ||
        gpdf_arena_create(NULL, &arena) != GPDF_OK ||
        gpdf_object_parse(arena, FILTERS[encoding], strlen(FILTERS[encoding]),
            NULL, &parsed) != GPDF_OK ||
        gpdf_object_new_stream(
            arena, parsed.object, out, length, &stream) != GPDF_OK) {
      abort();
    }
    /* The default expansion ratio is far above what these reach. */
    if (gpdf_stream_decode(stream, NULL, &decoded) == GPDF_OK) {
      if (!gpdf_same_bytes(data, size, decoded.data, decoded.length)) {
        abort();
      }
      gpdf_decoded_clear(&decoded, NULL);
    } else if (size) {
      abort();
    }
    gpdf_arena_destroy(arena);
    free(out);
  }
}

/* The bytes read as a content stream: every operator, and each operand written
 * out.  The reader must come to an end. */
static void operators(
    const uint8_t * data, size_t size, const GPDF_Limits * limits) {
  GPDF_Content * content = NULL;
  size_t given = 0;
  if (gpdf_content_create(NULL, limits, NULL, data, size, &content) !=
      GPDF_OK) {
    abort();
  }
  for (;;) {
    GPDF_Operation operation;
    if (gpdf_content_next(content, &operation) != GPDF_OK) {
      abort();
    }
    if (!operation.name) {
      break;
    }
    /* Each operator takes at least one byte. */
    if (++given > size || operation.offset >= size ||
        operation.count > GPDF_CONTENT_MAX_OPERANDS ||
        (operation.image &&
            (operation.image < data ||
                operation.image_length > (size_t)(data + size - operation.image)))) {
      abort();
    }
    for (size_t i = 0; i < operation.count; i++) {
      size_t length = 0;
      char * text = NULL;
      if (gpdf_object_dump(NULL, operation.operands[i], &text, &length) !=
          GPDF_OK) {
        abort();
      }
      free(text);
    }
  }
  gpdf_content_destroy(content);
}

int LLVMFuzzerTestOneInput(const uint8_t * data, size_t size) {
  GPDF_Limits limits;
  if (size < 1) {
    return 0;
  }
  gpdf_limits_default(&limits);
  if (data[0] & 0x01) {
    limits.max_nesting = data[0] >> 6;
  }
  if (data[0] & 0x02) {
    limits.max_string_bytes = 4;
    limits.max_name_bytes = 4;
  }
  if (data[0] & 0x04) {
    limits.max_array_items = 3;
    limits.max_dict_entries = 2;
  }
  if (data[0] & 0x08) {
    limits.max_stream_bytes = 4;
    limits.max_objects = 9;
  }
  if (data[0] & 0x10) {
    limits.max_file_bytes = 32;
  }
  if (data[0] & 0x20) {
    limits.max_diagnostics = 1;
  }
  one(data + 1, size - 1, &limits, 0);
  one(data + 1, size - 1, &limits, 1);
  filtered(data + 1, size - 1);
  operators(data + 1, size - 1, &limits);
  imported(data + 1, size - 1);
  annotations_in(data + 1, size - 1);
  encoded(data + 1, size - 1);
  loaded(data + 1, size - 1, data[0]);
  return 0;
}

/* The number of outcomes the inputs so far never reached. */
int gpdf_fuzz_unreached(void) {
  int missing = 0;
  for (int i = 0; i < OUTCOMES; i++) {
    missing += !saw[i];
  }
  return missing;
}
