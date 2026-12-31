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
 * The document, between the reader of cross-reference sections (xref.c) and the
 * reader of objects (doc.c).
 */

#ifndef GHOTI_IO_GPDF_SRC_DOC_DOC_H
#define GHOTI_IO_GPDF_SRC_DOC_DOC_H

#include "source.h"

#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/macros.h>

/* How deep reading one object may go into reading others. */
#define GPDF_RESOLVE_DEPTH 32

typedef struct gpdf_Slot {
  uint32_t number;
  uint32_t order; /* When it was read; the first of a number counts. */
  uint16_t generation;
  uint8_t kind; /* GPDF_EntryKind */
  uint8_t loading;
  uint8_t failed; /* The GPDF_DiagnosticCode it could not be read for. */
  uint32_t index;
  uint64_t where; /* Offset as written, or object stream number. */
  const GPDF_Object * object; /* Once read. */
  const GPDF_Object * edit;   /* What an edit put here; in `edits`. */
  uint8_t edited;             /* GPDF_EDIT_* */
  uint8_t holds;              /* It is an object stream; see gpdf_doc_edit. */
} gpdf_Slot;

/* gpdf_Slot.edited */
#define GPDF_EDIT_NONE 0
#define GPDF_EDIT_SET 1     /* Replaced, or new. */
#define GPDF_EDIT_DELETED 2 /* `edit` is the null object. */

/* A decoded object stream. */
typedef struct gpdf_ObjectStream {
  uint32_t number;
  uint8_t * data;
  size_t length;
  size_t first;
  uint32_t count;
  uint32_t * numbers;
  uint32_t * offsets;
  struct gpdf_ObjectStream * next;
} gpdf_ObjectStream;

struct GPDF_Doc {
  const GPDF_Allocator * allocator;
  GPDF_Source * source;
  GPDF_Limits limits;
  GPDF_Diagnostics * diagnostics;
  GPDF_Diagnostic failure;

  unsigned major;
  unsigned minor;
  uint64_t base; /* Where offsets are counted from: the header. */

  GPDF_Arena * fixed; /* Trailers and cross-reference streams. */
  GPDF_Arena * cache; /* Objects read; emptied by gpdf_doc_trim(). */
  gpdf_Slot * slots;  /* Sorted by number once loaded. */
  size_t slot_count;
  size_t slot_capacity;
  gpdf_ObjectStream * streams;
  uint64_t stream_bytes; /* Held by `streams`. */
  uint64_t decoded_total;
  uint64_t reread; /* Bytes parsed and thrown away; see max_reread_bytes. */
  const GPDF_Object * trailer;
  const GPDF_Object * null;
  bool encrypted;
  struct gpdf_Security * security; /* How; NULL until it is read. */
  /* The password of the load, while it runs. */
  const char * password;
  size_t password_length;
  const GPDF_Credential * credential; /* Likewise, while loading. */
  unsigned depth;

  /* The highest number the file refers to, once an add has asked. */
  uint32_t referenced;
  bool have_referenced;

  bool strict;
  bool repaired;
  bool rebuilt; /* `slots` are what a scan found. */
  bool scanned;
  gpdf_Slot * found; /* By number; `where` of an offset is from the start. */
  size_t found_count;
  uint64_t * trailers; /* Where the scan found each, in file order. */
  size_t trailer_count;

  struct gpdf_Features * features; /* What was read by shared.h; or NULL. */

  uint64_t startxref; /* Where the newest section is, as written. */
  uint64_t * sections; /* Where each section read starts, the newest first. */
  size_t section_count;
  /* The trailer of the oldest section read; NULL for a repaired file. */
  const GPDF_Object * oldest_trailer;
  GPDF_Arena * edits; /* The change set's objects; or NULL. */
  bool changed;
  bool sanitized; /* What was taken out is in the loaded bytes still. */
  bool holders_marked;
  GPDF_Source * own_source; /* Of a document that was made, not loaded. */
  char * own_bytes;
};

/*
 * GPDF_OK unless what is inside needs a password: GPDF_ERR_MISMATCH then, or
 * GPDF_ERR_UNSUPPORTED for a handler not understood.
 */
GPDF_Result gpdf_doc_check_open(GPDF_Doc * doc);

/* GPDF_ERR_MISMATCH where embedded files are encrypted and no password has
 * opened them. */
GPDF_Result gpdf_doc_check_attachments(GPDF_Doc * doc);

/*
 * Read the encryption dictionary and try the load's password, if that has not
 * been done.  `value` is the trailer's `/Encrypt`, `id` its `/ID`.
 */
GPDF_Result gpdf_doc_secure(
    GPDF_Doc * doc, const GPDF_Object * value, const GPDF_Object * id);

/* The place of a number in `slots`, or `slot_count` when it has none. */
size_t gpdf_doc_slot(const GPDF_Doc * doc, uint32_t number);

/* The generation a reference to an object must give. */
static inline uint16_t gpdf_slot_generation(const gpdf_Slot * slot) {
  return slot->kind == GPDF_ENTRY_OFFSET ? slot->generation : 0;
}

/*
 * The highest object number at or below `most` that the trailer or any object
 * of the file refers to; 0 for none.  A change's references do not count: they
 * are the caller's own.  Every object is read, into a
 * cache of its own that is dropped again: what the caller holds stays, and
 * nothing is added to what is cached.  An object that cannot be read refers to
 * nothing.
 */
GPDF_Result gpdf_doc_referenced(GPDF_Doc * doc, uint32_t most, uint32_t * out);

/* The slot of what a reference names, the changes counted; `slot_count` for
 * nothing. */
size_t gpdf_doc_named(const GPDF_Doc * doc, GPDF_Ref ref);

/* Set `/Root` or `/Info` of the trailer, or with no reference remove it. */
GPDF_Result gpdf_doc_set_trailer(
    GPDF_Doc * doc, const char * key, const GPDF_Ref * ref);

/* Record why something was refused, and return `result`. */
GPDF_Result gpdf_doc_refuse(GPDF_Doc * doc, GPDF_Result result,
    GPDF_DiagnosticCode code, uint64_t offset);

/*
 * Parse the indirect object at a byte of the file, reading as much of the source
 * as it takes.  `resolve` follows an indirect `/Length`.  With `may_repair`, an
 * object that does not parse is read again, leniently.
 */
GPDF_Result gpdf_doc_parse_at(GPDF_Doc * doc, GPDF_Arena * arena,
    uint64_t offset, GPDF_LengthResolver resolve, bool may_repair,
    GPDF_Parsed * out);

/* Read the pairs at the start of a decoded object stream. */
GPDF_Result gpdf_doc_index_stream(
    GPDF_Doc * doc, gpdf_ObjectStream * stream, uint64_t offset);
void gpdf_doc_free_stream(GPDF_Doc * doc, gpdf_ObjectStream * stream);

/* Find every object by reading the whole file, once. */
GPDF_Result gpdf_doc_scan(GPDF_Doc * doc);

/* Take the slots from the scan, and make a trailer. */
GPDF_Result gpdf_doc_rebuild(GPDF_Doc * doc);

/* Read the chain of cross-reference sections into the slots and trailer. */
GPDF_Result gpdf_doc_read_xref(GPDF_Doc * doc);

#endif // GHOTI_IO_GPDF_SRC_DOC_DOC_H
