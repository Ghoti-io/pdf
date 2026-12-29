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
 * @file diag.c
 *
 * The diagnostic collector and the codes' descriptions.
 */

#include "../object/internal.h"

struct GPDF_Diagnostics {
  const GPDF_Allocator * allocator;
  GPDF_Diagnostic * items;
  size_t count;
  size_t capacity;
  size_t dropped;
  uint32_t max;
};

GPDF_Result gpdf_diagnostics_create(const GPDF_Allocator * allocator,
    uint32_t max, GPDF_Diagnostics ** out) {
  GPDF_Diagnostics * d;
  if (!out) {
    return GPDF_ERR_INVALID;
  }
  if (!allocator) {
    allocator = gpdf_allocator_default();
  }
  d = allocator->calloc_fn(allocator->ctx, 1, sizeof *d);
  if (!d) {
    return GPDF_ERR_OOM;
  }
  d->allocator = allocator;
  d->max = max;
  *out = d;
  return GPDF_OK;
}

void gpdf_diagnostics_destroy(GPDF_Diagnostics * diagnostics) {
  const GPDF_Allocator * a;
  if (!diagnostics) {
    return;
  }
  a = diagnostics->allocator;
  a->free_fn(a->ctx, diagnostics->items);
  a->free_fn(a->ctx, diagnostics);
}

size_t gpdf_diagnostics_count(const GPDF_Diagnostics * diagnostics) {
  return diagnostics ? diagnostics->count : 0;
}

size_t gpdf_diagnostics_dropped(const GPDF_Diagnostics * diagnostics) {
  return diagnostics ? diagnostics->dropped : 0;
}

const GPDF_Diagnostic * gpdf_diagnostics_get(
    const GPDF_Diagnostics * diagnostics, size_t index) {
  if (!diagnostics || index >= diagnostics->count) {
    return NULL;
  }
  return &diagnostics->items[index];
}

void gpdf_diagnostics_add(GPDF_Diagnostics * d, GPDF_DiagnosticCode code,
    uint64_t offset) {
  if (!d) {
    return;
  }
  if (d->count >= d->max) {
    d->dropped++;
    return;
  }
  if (d->count == d->capacity) {
    size_t grown = d->capacity ? d->capacity * 2 : 8;
    GPDF_Diagnostic * items = d->allocator->realloc_fn(
        d->allocator->ctx, d->items, grown * sizeof *items);
    if (!items) {
      d->dropped++;
      return;
    }
    d->items = items;
    d->capacity = grown;
  }
  d->items[d->count].code = code;
  d->items[d->count].offset = offset;
  d->count++;
}

const char * gpdf_diagnostic_string(GPDF_DiagnosticCode code) {
  switch (code) {
  case GPDF_DIAG_NONE:
    return "Nothing to report";
  case GPDF_DIAG_NAME_BAD_ESCAPE:
    return "A name has '#' without two hexadecimal digits";
  case GPDF_DIAG_NAME_NUL:
    return "A name holds a zero byte";
  case GPDF_DIAG_DUPLICATE_KEY:
    return "A dictionary repeats a key";
  case GPDF_DIAG_STREAM_CR:
    return "'stream' is followed by a carriage return alone";
  case GPDF_DIAG_MISSING_ENDOBJ:
    return "An indirect object has no 'endobj'";
  case GPDF_DIAG_INTEGER_AS_REAL:
    return "An integer is too large and was read as a real";
  case GPDF_DIAG_UNEXPECTED_END:
    return "The input ends inside an object";
  case GPDF_DIAG_UNEXPECTED_TOKEN:
    return "A token stands where an object belongs";
  case GPDF_DIAG_UNKNOWN_KEYWORD:
    return "An unknown word";
  case GPDF_DIAG_BAD_HEX_DIGIT:
    return "A hexadecimal string holds another character";
  case GPDF_DIAG_KEY_NOT_NAME:
    return "A dictionary key is not a name";
  case GPDF_DIAG_NUMBER_RANGE:
    return "A number is out of range";
  case GPDF_DIAG_BAD_OBJECT_HEADER:
    return "Not an indirect object header";
  case GPDF_DIAG_STREAM_KEYWORD:
    return "'stream' is not followed by an end of line";
  case GPDF_DIAG_STREAM_LENGTH:
    return "A stream's length is missing or wrong";
  case GPDF_DIAG_STREAM_END:
    return "No 'endstream' where the length says";
  case GPDF_DIAG_LENGTH_UNRESOLVED:
    return "A stream's indirect length could not be followed";
  case GPDF_DIAG_LIMIT_INPUT:
    return "The input is larger than the limit";
  case GPDF_DIAG_LIMIT_NESTING:
    return "Objects are nested deeper than the limit";
  case GPDF_DIAG_LIMIT_STRING:
    return "A string is longer than the limit";
  case GPDF_DIAG_LIMIT_NAME:
    return "A name is longer than the limit";
  case GPDF_DIAG_LIMIT_ARRAY:
    return "An array has more items than the limit";
  case GPDF_DIAG_LIMIT_DICT:
    return "A dictionary has more entries than the limit";
  case GPDF_DIAG_LIMIT_STREAM:
    return "A stream is longer than the limit";
  case GPDF_DIAG_LIMIT_OBJECT_NUMBER:
    return "An object number is above the limit";
  case GPDF_DIAG_FILTER_TRUNCATED:
    return "Encoded data ends early";
  case GPDF_DIAG_FILTER_DAMAGED:
    return "Encoded data is damaged part way";
  case GPDF_DIAG_FILTER_ABBREVIATION:
    return "A filter is named by an inline image's abbreviation";
  case GPDF_DIAG_HEADER_OFFSET:
    return "Bytes come before the file header";
  case GPDF_DIAG_XREF_SHAPE:
    return "A cross-reference section is not written as specified";
  case GPDF_DIAG_XREF_REBUILT:
    return "the cross-reference was rebuilt by scanning";
  case GPDF_DIAG_OBJECT_RELOCATED:
    return "an object was found by scanning";
  case GPDF_DIAG_OBJECT_MISSING:
    return "an entry's object is nowhere in the file";
  case GPDF_DIAG_STREAM_RECOVERED:
    return "a stream's end was taken from endstream";
  case GPDF_DIAG_PAGE_TREE:
    return "a node of the page tree is not one";
  case GPDF_DIAG_PAGE_COUNT:
    return "a page tree's count is wrong";
  case GPDF_DIAG_PAGE_BOX:
    return "a page box is missing or unusable";
  case GPDF_DIAG_PAGE_ATTRIBUTE:
    return "a page's rotation or unit is unusable";
  case GPDF_DIAG_TREE_CYCLE:
    return "a tree returns to itself";
  case GPDF_DIAG_TREE_BROKEN:
    return "an entry of a tree makes no sense";
  case GPDF_DIAG_LIMIT_PAGES:
    return "max_pages exceeded";
  case GPDF_DIAG_LIMIT_ENTRIES:
    return "a tree has more entries than max_objects";
  case GPDF_DIAG_LIMIT_REPAIR:
    return "max_repair_scan_bytes exceeded";
  case GPDF_DIAG_XREF_BEYOND_SIZE:
    return "Objects at or above the trailer Size are ignored";
  case GPDF_DIAG_NOT_PDF:
    return "No PDF header";
  case GPDF_DIAG_NO_STARTXREF:
    return "No startxref at the end of the file";
  case GPDF_DIAG_XREF_BROKEN:
    return "The cross-reference chain cannot be read";
  case GPDF_DIAG_XREF_LOOP:
    return "The cross-reference chain loops";
  case GPDF_DIAG_OBJECT_MISPLACED:
    return "A cross-reference entry does not lead to its object";
  case GPDF_DIAG_OBJECT_STREAM:
    return "An object stream cannot be read";
  case GPDF_DIAG_OBJECT_CYCLE:
    return "Reading an object needs the object itself";
  case GPDF_DIAG_NO_CATALOG:
    return "The document has no catalog";
  case GPDF_DIAG_ENCRYPTED:
    return "The document is encrypted";
  case GPDF_DIAG_SECURITY_HANDLER:
    return "The encryption is of a kind not understood";
  case GPDF_DIAG_DECRYPT:
    return "A string or stream did not decrypt cleanly";
  case GPDF_DIAG_PERMISSIONS:
    return "The stated permissions have been altered";
  case GPDF_DIAG_IMPORT_METADATA:
    return "An import's document information and XMP were left behind";
  case GPDF_DIAG_IMPORT_VIEWER:
    return "A viewer preference of an import was left behind";
  case GPDF_DIAG_IMPORT_ACTION:
    return "An action or script of an import was left behind";
  case GPDF_DIAG_IMPORT_OUTPUT_INTENT:
    return "An import's output intents were left behind";
  case GPDF_DIAG_IMPORT_XFA:
    return "An XFA form was left behind or removed by an import";
  case GPDF_DIAG_IMPORT_THREAD:
    return "An article thread lost beads in an import";
  case GPDF_DIAG_IMPORT_DECRYPTED:
    return "Pages of an encrypted file were imported in clear";
  case GPDF_DIAG_APPEARANCE_REMOVED:
    return "A stale appearance was removed from an annotation";
  case GPDF_DIAG_SAVE_ENCRYPTION:
    return "An incremental save cannot change the encryption";
  case GPDF_DIAG_SAVE_WEAK:
    return "Weak encryption is not written unless asked for";
  case GPDF_DIAG_SAVE_LINEARIZE:
    return "The document cannot be linearized";
  case GPDF_DIAG_CONTENT_SYNTAX:
    return "Part of a content stream cannot be read";
  case GPDF_DIAG_CONTENT_OPERANDS:
    return "A content stream has operands no operator takes";
  case GPDF_DIAG_LIMIT_XREF_SECTIONS:
    return "Too many cross-reference sections";
  case GPDF_DIAG_LIMIT_REVISIONS:
    return "Too many revisions";
  case GPDF_DIAG_LIMIT_OBJECT_STREAM:
    return "Too many objects in an object stream";
  case GPDF_DIAG_LIMIT_CACHE:
    return "The cache of objects is full";
  case GPDF_DIAG_FILTER_DATA:
    return "Data its filter cannot decode";
  case GPDF_DIAG_FILTER_PARAMETERS:
    return "The filter or its parameters make no sense";
  case GPDF_DIAG_FILTER_UNKNOWN:
    return "A filter that is not decoded";
  case GPDF_DIAG_FILTER_UNRESOLVED:
    return "A filter entry could not be followed";
  case GPDF_DIAG_EXTERNAL_STREAM:
    return "A stream's data is in another file";
  case GPDF_DIAG_LIMIT_FILTERS:
    return "A filter chain is longer than the limit";
  case GPDF_DIAG_LIMIT_RATIO:
    return "A stream expands more than the limit";
  case GPDF_DIAG_LIMIT_TOTAL:
    return "The decoded bytes exceed the limit";
  case GPDF_DIAG_SIGNED:
    return "a rewrite would break a signature";
  case GPDF_DIAG_SAVE_OBJECT_LOST:
    return "an object that cannot be read was written as null";
  case GPDF_DIAG_SAVE_REPAIRED:
    return "a repaired document cannot be appended to";
  case GPDF_DIAG_LIMIT_REREAD:
    return "max_reread_bytes exceeded";
  case GPDF_DIAG_XMP:
    return "the XMP metadata cannot be read";
  case GPDF_DIAG_SAVE_SANITIZED:
    return "sanitized, so it cannot be appended to";
  case GPDF_DIAG_XFA:
    return "an XFA form, which is kept and not read";
  case GPDF_DIAG_POSTSCRIPT:
    return "a PostScript XObject, which is not run";
  case GPDF_DIAG_COLLISION:
    return "a name is in both documents, and the options refuse it";
  case GPDF_DIAG_CODE_COUNT:
    break;
  }
  return "Unknown diagnostic";
}
